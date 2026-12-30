// uTP (BEP 29): reliable, ordered streams over UDP that back off when the line gets busy (LEDBAT).
// One object is one connection. It does no I/O itself: packets go in, tick() hands packets out.
#pragma once
#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
namespace bt {
class Utp {
public:
    enum State { Connecting, Connected, Closed };
    enum Type { Data, Fin, Ack, Reset, Syn };
    using Send = std::function<bool(const std::string &)>; // false: the socket is full, try later
    static constexpr size_t kPayload = 1200, kWindow = 512 << 10, kQueue = 128 << 10;
    State state = Connecting; bool eof = false; std::string in; // in: ordered bytes for the owner to take
    uint16_t recvId = 0, sendId = 0;

    static bool looksLike(const std::string &b) { return b.size() >= 20 && (b[0] & 15) == 1 && uint8_t(b[0]) >> 4 <= Syn; }
    static Type type(const std::string &b) { return Type(uint8_t(b[0]) >> 4); }
    static uint16_t id(const std::string &b) { return r16(b, 2); }
    static std::string reset(const std::string &to) { std::string o(20, 0); o[0] = char(Reset << 4 | 1); o[2] = to[2]; o[3] = to[3]; o[18] = to[16]; o[19] = to[17]; return o; }

    explicit Utp(uint16_t connId) : recvId(connId), sendId(uint16_t(connId + 1)), seq(2) {}
    Utp(const std::string &syn, uint16_t firstSeq) : state(Connected), recvId(uint16_t(id(syn) + 1)), sendId(id(syn)), seq(firstSeq), ack(r16(syn, 16)), greet(true) {}

    size_t write(const char *p, size_t n) { n = std::min(n, kQueue - std::min(kQueue, queued())); q.append(p, n); return n; }
    size_t queued() const { return q.size() - qpos; }

    void packet(const std::string &b, double t) {
        if (state == Closed || !looksLike(b)) return;
        Type ty = type(b); uint8_t ext = uint8_t(b[1]); size_t pos = 20; std::string sack;
        while (ext) {
            if (pos + 2 > b.size()) return;
            uint8_t next = uint8_t(b[pos]); size_t len = uint8_t(b[pos + 1]); if (pos + 2 + len > b.size()) return;
            if (ext == 1) sack = b.substr(pos + 2, len);
            ext = next; pos += 2 + len;
        }
        if (ty == Reset) { state = Closed; return; }
        if (ty == Syn) { greet = true; return; } // our reply was lost
        uint16_t sq = r16(b, 16), ak = r16(b, 18);
        if (state == Connecting) {
            if (ty != Ack || ak != 1) return;
            state = Connected; ack = uint16_t(sq - 1); if (tries == 1) sample(t - synAt); tries = 0;
        }
        theirDiff = us(t) - r32(b, 4); peerWnd = r32(b, 12);
        acks(ak, sack, r32(b, 8), ty, t);
        if (ty == Ack) return;
        needAck = true; int d = int16_t(sq - ack); if (d <= 0 || d > 2000) return;
        if (ty == Fin) { finSeq = sq; fin = true; }
        std::string body = ty == Data ? b.substr(pos) : std::string();
        if (d > 1) { if (held + body.size() <= kWindow && !ooo.count(sq)) { held += body.size(); ooo.emplace(sq, std::move(body)); } return; }
        in += body; ack = sq;
        for (auto i = ooo.find(uint16_t(ack + 1)); i != ooo.end(); i = ooo.find(uint16_t(ack + 1))) { in += i->second; held -= i->second.size(); ack = i->first; ooo.erase(i); }
        if (fin && ack == finSeq) eof = true;
    }
    void tick(double t, const Send &tx) {
        if (state == Closed) return;
        if (state == Connecting) {
            if (t < rtoAt) return;
            if (tries >= 3) { state = Closed; return; }
            if (tx(head(Syn, recvId, 1, t))) { synAt = t; rtoAt = t + 1 + tries; tries++; }
            return;
        }
        if (greet) { if (!tx(head(Ack, sendId, first, t))) return; greet = false; lastTx = t; }
        size_t fly = 0; bool waiting = false; for (auto &p : out) if (!p.acked) { waiting = true; if (!p.lost) fly += p.body.size(); }
        if (waiting && t > rtoAt) {
            if (out.front().tries > 7) { state = Closed; return; }
            for (auto &p : out) if (!p.acked) p.lost = true;
            fly = 0; cwnd = kPayload * 2; slow = false; rto = std::min(rto * 2, 8.0); rtoAt = t + rto; dups = 0;
        }
        bool full = false, sentData = false;
        for (auto &p : out) {
            if (!p.lost || p.acked) continue;
            if (fly && fly + p.body.size() > size_t(cwnd)) { full = true; break; }
            if (!tx(head(Data, sendId, p.seq, t) + p.body)) { full = true; break; }
            p.lost = false; p.tries++; p.at = t; fly += p.body.size(); sentData = true;
        }
        while (!full && queued() && out.size() < 1000) {
            size_t n = std::min(kPayload, queued()); if (fly + n > std::min<size_t>(size_t(cwnd), peerWnd) && (fly || t - lastTx < 1)) break; // a closed window still gets a probe now and then
            Packet p; p.seq = seq; p.body = q.substr(qpos, n); p.at = t; if (!tx(head(Data, sendId, seq, t) + p.body)) break;
            if (out.empty()) rtoAt = t + rto;
            out.push_back(std::move(p)); seq++; qpos += n; fly += n; sentData = true; lastTx = t;
        }
        if (qpos == q.size()) { q.clear(); qpos = 0; } else if (qpos > 65536) { q.erase(0, qpos); qpos = 0; }
        if (sentData) lastTx = t;
        if ((needAck && (!sentData || !ooo.empty())) || t - lastTx > 25) { if (tx(head(Ack, sendId, seq, t, true))) { needAck = false; lastTx = t; } }
        else if (sentData) needAck = false;
    }
    void close(double t, const Send &tx) { if (state == Connected) tx(head(Fin, sendId, seq, t)); state = Closed; }
    double roundTrip() const { return srtt; }
private:
    struct Packet { uint16_t seq = 0; std::string body; double at = 0; int tries = 1; bool acked = false, lost = false; };
    uint16_t seq, first = seq, ack = 0, finSeq = 0; bool needAck = false, greet = false, fin = false; // greet: the caller still needs our answer to its SYN
    int tries = 0, dups = 0;
    std::deque<Packet> out; std::string q; size_t qpos = 0; std::map<uint16_t, std::string> ooo; size_t held = 0;
    double synAt = 0, rtoAt = 0, rto = 1, srtt = 0, var = 0, lastTx = 0, lastCut = 0, cwnd = kPayload * 4; bool slow = true;
    uint32_t theirDiff = 0, peerWnd = 65536, base[2] = {0, 0}; bool hasBase[2] = {false, false}; double baseAt = 0;

    static uint16_t r16(const std::string &b, size_t p) { return uint16_t(uint8_t(b[p]) << 8 | uint8_t(b[p + 1])); }
    static uint32_t r32(const std::string &b, size_t p) { return uint32_t(r16(b, p)) << 16 | r16(b, p + 2); }
    static uint32_t us(double t) { return uint32_t(uint64_t(t * 1e6)); }
    std::string head(Type ty, uint16_t cid, uint16_t s, double t, bool withSack = false) const {
        std::string o; auto p16 = [&](uint16_t v) { o += char(v >> 8); o += char(v); }; auto p32 = [&](uint32_t v) { p16(uint16_t(v >> 16)); p16(uint16_t(v)); };
        bool sk = withSack && !ooo.empty(); o += char(ty << 4 | 1); o += char(sk ? 1 : 0); p16(cid); p32(us(t)); p32(theirDiff); p32(uint32_t(kWindow - held)); p16(s); p16(ack);
        if (sk) {
            std::string m(128, 0); size_t last = 0; // bit 0 stands for ack + 2
            for (auto &x : ooo) { int d = int16_t(x.first - ack) - 2; if (d >= 0 && d < 1024) { m[size_t(d / 8)] = char(m[size_t(d / 8)] | 1 << (d % 8)); last = std::max(last, size_t(d / 8)); } }
            m.resize((last / 4 + 1) * 4); o += '\0'; o += char(m.size()); o += m;
        }
        return o;
    }
    void sample(double r) { if (!srtt) { srtt = r; var = r / 2; } else { double e = r - srtt; var += ((e < 0 ? -e : e) - var) / 4; srtt += e / 8; } rto = std::clamp(srtt + 4 * var, 0.5, 8.0); }
    void cut(double t) { slow = false; if (t < lastCut + std::max(srtt, .05)) return; lastCut = t; cwnd = std::max(cwnd / 2, double(kPayload * 2)); }
    void acks(uint16_t ak, const std::string &sack, uint32_t delay, Type ty, double t) {
        if (out.empty() || int16_t(ak - uint16_t(out.front().seq - 1)) < 0 || int16_t(ak - uint16_t(seq - 1)) > 0) return;
        size_t got = 0; bool moved = false;
        auto take = [&](Packet &p) { if (p.acked) return; p.acked = true; got += p.body.size(); if (p.tries == 1) sample(t - p.at); };
        while (!out.empty() && int16_t(ak - out.front().seq) >= 0) { take(out.front()); out.pop_front(); moved = true; }
        if (!sack.empty() && !out.empty()) {
            int off = int16_t(uint16_t(ak + 2) - out.front().seq); // out is contiguous, so a sequence number is an index
            for (int i = 0; i < int(sack.size()) * 8; i++) if (sack[size_t(i / 8)] >> (i % 8) & 1) { int k = off + i; if (k >= 0 && k < int(out.size())) take(out[size_t(k)]); }
            int after = 0; bool any = false;
            for (size_t i = out.size(); i-- > 0;) { auto &p = out[i]; if (p.acked) after++; else if (after >= 3 && !p.lost && (p.tries == 1 || t - p.at > std::max(srtt, .05) * 1.5)) p.lost = any = true; }
            if (any) cut(t);
        }
        if (moved) { dups = 0; rtoAt = t + rto; }
        else if (ty == Ack && !out.empty() && ++dups == 3 && !out.front().lost) { out.front().lost = true; cut(t); }
        if (!got) return;
        if (delay) { // queueing delay = this packet's one-way delay above the lowest seen in the last minute or two
            if (t > baseAt) { base[1] = base[0]; hasBase[1] = hasBase[0]; hasBase[0] = false; baseAt = t + 60; }
            if (!hasBase[0] || int32_t(delay - base[0]) < 0) { base[0] = delay; hasBase[0] = true; }
            uint32_t low = base[0]; if (hasBase[1] && int32_t(base[1] - low) < 0) low = base[1];
            double off = std::max(-1.0, (0.1 - double(delay - low) / 1e6) / 0.1);
            if (off < .5) slow = false;
            cwnd += slow ? double(got) : off * double(got) / cwnd * 3000;
        } else if (slow) cwnd += double(got);
        cwnd = std::clamp(cwnd, double(kPayload * 2), 1048576.0);
    }
};
}
