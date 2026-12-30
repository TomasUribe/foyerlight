#include "torrent.hpp"
#include "bencode.hpp"
#include "mse.hpp"
#include "sha1.hpp"
#include "utp.hpp"
#include "../core/http.hpp"
#include "../core/threads.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <random>
#include <set>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
namespace bt {
static const int kBlock = 16384;
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static uint32_t rd32(const void *v) { auto p = static_cast<const uint8_t *>(v); return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
static std::string be32(uint32_t v) { return {char(v >> 24), char(v >> 16), char(v >> 8), char(v)}; }
static std::string be16(uint16_t v) { return {char(v >> 8), char(v)}; }
static std::string lower(std::string s) { for (auto &c : s) c = char(tolower((unsigned char)c)); return s; }

std::string fromHex(const std::string &h) {
    std::string o; if (h.size() % 2) return o;
    auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
    for (size_t i = 0; i < h.size(); i += 2) { int a = v(h[i]), b = v(h[i + 1]); if (a < 0 || b < 0) return ""; o += char(a << 4 | b); }
    return o;
}
static std::string unescape(const std::string &s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) { auto b = fromHex(s.substr(i + 1, 2)); if (!b.empty()) { o += b; i += 2; continue; } }
        o += s[i] == '+' ? ' ' : s[i];
    }
    return o;
}
bool parseMagnet(const std::string &uri, Magnet &m) {
    m = Magnet(); if (lower(uri.substr(0, 8)) != "magnet:?") return false;
    size_t p = 8;
    while (p < uri.size()) {
        size_t e = std::min(uri.find('&', p), uri.size()), q = uri.find('=', p);
        if (q < e) {
            std::string k = uri.substr(p, q - p), v = unescape(uri.substr(q + 1, e - q - 1));
            if (k.compare(0, 2, "xt") == 0 && lower(v.substr(0, 9)) == "urn:btih:") {
                v = v.substr(9);
                if (v.size() == 40) m.hash = fromHex(v);
                else if (v.size() == 32) { // base32
                    std::string o; uint32_t acc = 0; int bits = 0;
                    for (char c : v) {
                        c = char(toupper((unsigned char)c)); int x = c >= 'A' && c <= 'Z' ? c - 'A' : c >= '2' && c <= '7' ? c - '2' + 26 : -1;
                        if (x < 0) return false;
                        acc = acc << 5 | uint32_t(x); bits += 5; if (bits >= 8) { bits -= 8; o += char(acc >> bits); }
                    }
                    m.hash = o;
                }
            } else if (k.compare(0, 2, "tr") == 0) m.trackers.push_back(v);
            else if (k == "dn") m.name = v;
        }
        p = e + 1;
    }
    return m.hash.size() == 20;
}

struct Addr {
    uint32_t ip = 0; uint16_t port = 0; // host order
    bool operator<(const Addr &o) const { return ip != o.ip ? ip < o.ip : port < o.port; }
    sockaddr_in sa() const { sockaddr_in s{}; s.sin_family = AF_INET; s.sin_port = htons(port); s.sin_addr.s_addr = htonl(ip); return s; }
};
static Addr compact(const char *p) { return {rd32(p), uint16_t(uint8_t(p[4]) << 8 | uint8_t(p[5]))}; }
static bool parseIp(const std::string &s, Addr &a) {
    auto c = s.rfind(':'); if (c == std::string::npos) return false;
    in_addr ia; if (inet_pton(AF_INET, s.substr(0, c).c_str(), &ia) != 1) return false;
    a.ip = ntohl(ia.s_addr); a.port = uint16_t(atoi(s.c_str() + c + 1)); return a.port != 0;
}
static bool nonblock(int fd) { int f = fcntl(fd, F_GETFL, 0); return f >= 0 && fcntl(fd, F_SETFL, f | O_NONBLOCK) == 0; }
// What stays useful between streams, in memory only: DHT contacts, looked-up names, and the file lists and peers of the last few torrents.
struct Memory { std::mutex m; std::deque<Addr> nodes; std::map<std::string, uint32_t> names; struct Seen { std::string info; std::vector<Addr> peers; }; std::deque<std::pair<std::string, Seen>> seen; };
static Memory &memory() { static auto *x = new Memory; return *x; }
std::string knownNodes() { auto &k = memory(); std::lock_guard<std::mutex> g(k.m); std::string o; for (auto &a : k.nodes) o += be32(a.ip) + be16(a.port); return o; }
static void remember(Memory &k, const Addr &a) { for (auto &n : k.nodes) if (n.ip == a.ip && n.port == a.port) return; k.nodes.push_front(a); if (k.nodes.size() > 120) k.nodes.pop_back(); }
void addKnownNodes(const std::string &s) { auto &k = memory(); std::lock_guard<std::mutex> g(k.m); for (size_t i = 0; i + 6 <= s.size() && i < 720; i += 6) { Addr a = compact(&s[i]); if (a.ip && a.port) remember(k, a); } }
static bool resolve(const std::string &host, uint16_t port, Addr &a) {
    auto &mem = memory(); { std::lock_guard<std::mutex> g(mem.m); auto i = mem.names.find(host); if (i != mem.names.end()) { a = {i->second, port}; return true; } }
    addrinfo h{}, *r = nullptr; h.ai_family = AF_INET; h.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), nullptr, &h, &r) || !r) return false;
    a.ip = ntohl(reinterpret_cast<sockaddr_in *>(r->ai_addr)->sin_addr.s_addr); a.port = port; freeaddrinfo(r); { std::lock_guard<std::mutex> g(mem.m); if (mem.names.size() < 200) mem.names[host] = a.ip; } return true;
}

struct Rate { // smoothed bytes per second
    double v = 0, acc = 0, last = now();
    void add(size_t n) { acc += double(n); }
    void tick(double t) { double dt = t - last; if (dt < 0.5) return; double k = std::min(1.0, dt / 3); v += (acc / dt - v) * k; acc = 0; last = t; }
};
struct Block { int piece, idx; double at; };
struct Peer {
    int fd = -1; std::unique_ptr<Utp> utp; // one of the two carries the connection
    Addr a; bool connecting = true, handshaken = false, incoming = false;
    std::string in, out;                 // plain protocol data
    std::string raw, wire; size_t sent = 0; std::unique_ptr<Mse> mse; // what is on the socket when encryption is in use
    bool pending() const { return sent < wire.size() || (mse ? !mse->out.empty() || (mse->state == Mse::Done && !out.empty()) : !out.empty()); }
    std::vector<bool> have; int haveCount = 0; std::string pendingBits; std::vector<int> pendingHaves; bool pendingAll = false;
    bool choked = true, interested = false, choking = true, peerInterested = false, fast = false, ext = false;
    int utMeta = 0, utPex = 0; int64_t metaSize = 0; double metaAsk = 0; bool metaRefused = false, look = false; int blocks = 0; double patience = 3.3; // look: check now whether it has something for us
    std::deque<Block> inflight; std::deque<std::pair<int, std::pair<int, int>>> uploads;
    Rate down; double since = now(), lastRecv = now(), lastSend = now(), lastBlock = now(); int bad = 0; bool dead = false;
    bool has(int p) const { return size_t(p) < have.size() && have[size_t(p)]; }
};
struct Active { std::vector<uint8_t> data, got; std::vector<uint8_t> reqs; std::vector<double> asked; int left = 0; std::set<Addr> from; };
struct Known { int fails = 0; double retry = 0; bool connected = false, banned = false, encrypt = false, other = false, utp = false, otherWay = false; }; // other, otherWay: the second encryption mode / transport was tried too
struct UdpTracker { std::string host; uint16_t port = 0; Addr a; bool resolved = false; int stage = 0, tries = 0; uint32_t tid = 0; std::string cid; double next = 0; };
struct Node { std::string id; Addr a; double asked = 0; int tries = 0; bool replied = false; };

struct Session::Impl {
    mutable std::mutex sm; Stats snap; // a copy for the interface, so it never waits for network work
    Request rq; Config cf;
    mutable std::mutex m; std::condition_variable cv;
    std::atomic<bool> stop{false};
    std::mt19937 rng{std::random_device{}()};
    std::string selfId, nodeId; uint16_t port = 0; int udp = -1, lst = -1;
    std::vector<std::unique_ptr<Peer>> peers; std::map<Addr, Known> known;
    // metadata
    bool ready = false, failed = false; std::string error; std::string metaBuf; std::vector<bool> metaGot; int64_t metaSize = 0;
    std::vector<File> files; int fileSel = -1; int64_t pieceLen = 0, total = 0; std::string hashes; int nPieces = 0;
    // cache
    std::map<int, std::vector<uint8_t>> cache; std::map<int, Active> active; int cur = 0; bool posted = false;
    bool loggedEncrypted = false, loggedUtp = false; int utpOk = 0, utpFail = 0, resets = 0; int64_t downloaded = 0, uploaded = 0; int tcpFail = 0, tcpOk = 0, closedEarly = 0; Rate down, up; double upTokens = 0, tokTime = now();
    std::vector<UdpTracker> uts; std::vector<Node> nodes; std::set<Addr> nodeSeen; double dhtRound = 0, dhtNext = 0, connectNext = 0, readyAt = 0, unchokedAt = 0, born = now(); int firstPiece = 0; bool waiting = false; // waiting: the player is out of data
    std::vector<std::string> httpTr;

    Impl(Request r, Config c) : rq(std::move(r)), cf(c) {
        selfId = "-FL0300-"; while (selfId.size() < 20) selfId += char('0' + rng() % 10);
        while (nodeId.size() < 20) nodeId += char(rng());
    }
    // ---- piece helpers
    int64_t pieceSize(int p) const { return p == nPieces - 1 ? total - int64_t(p) * pieceLen : pieceLen; }
    int blocks(int p) const { return int((pieceSize(p) + kBlock - 1) / kBlock); }
    int blockLen(int p, int b) const { return int(std::min<int64_t>(kBlock, pieceSize(p) - int64_t(b) * kBlock)); }
    int lastPiece() const { auto &f = files[size_t(fileSel)]; return int((f.offset + std::max<int64_t>(f.size, 1) - 1) / pieceLen); }
    int window() const { return int(std::max<int64_t>(2, int64_t(cf.cacheBytes) * 3 / 4 / pieceLen)); }
    int maxHeld() const { return int(std::max<int64_t>(3, int64_t(cf.cacheBytes) / pieceLen)); }
    int winEnd() const { return std::min(lastPiece(), cur + window() - 1); }

    void send(Peer &p, uint8_t id, const std::string &body = "") { p.out += be32(uint32_t(body.size() + 1)); p.out += char(id); p.out += body; }
    void sendReq(Peer &p, uint8_t id, int piece, int b) { send(p, id, be32(uint32_t(piece)) + be32(uint32_t(b * kBlock)) + be32(uint32_t(blockLen(piece, b)))); }

    bool addPeer(Addr a) {
        if (!a.ip || !a.port || a.ip >> 28 >= 14 || known.size() > 2000) return false;
        Known k; k.encrypt = cf.encryption == Config::First; k.utp = !cf.tcp || cf.utp == Config::First; return known.insert({a, k}).second;
    }
    void addCompact(const std::string &s) { for (size_t i = 0; i + 6 <= s.size(); i += 6) addPeer(compact(&s[i])); }
    void unqueue(const Block &b) { auto it = active.find(b.piece); if (it != active.end() && it->second.reqs[size_t(b.idx)]) it->second.reqs[size_t(b.idx)]--; }
    void releaseAll(Peer &p) { for (auto &b : p.inflight) unqueue(b); p.inflight.clear(); }

    // ---- metadata
    bool loadInfo(const std::string &raw) {
        Ben i; size_t pos = 0;
        if (!bdecode(raw, pos, i) || i.t != Ben::Dict) return false;
        pieceLen = i["piece length"].i; hashes = i["pieces"].s;
        if (pieceLen < 1024 || pieceLen > (64 << 20) || hashes.empty() || hashes.size() % 20) return false;
        std::string root = i["name"].s;
        if (i["files"].t == Ben::List) {
            for (auto &f : i["files"].l) {
                File x; x.path = root; for (auto &c : f["path"].l) x.path += "/" + c.s;
                x.offset = total; x.size = f["length"].i; if (x.size < 0 || x.size > (int64_t(1) << 50)) return false;
                total += x.size; files.push_back(x);
            }
        } else { File x; x.path = root; x.size = total = i["length"].i; files.push_back(x); }
        nPieces = int(hashes.size() / 20);
        if (total <= 0 || files.empty() || (total + pieceLen - 1) / pieceLen != nPieces) return false;
        fileSel = chooseFile(); if (fileSel < 0 || files[size_t(fileSel)].size <= 0) return false;
        firstPiece = cur = int(files[size_t(fileSel)].offset / pieceLen); readyAt = now(); return true;
    }
    // The start and the end of the file (where many files keep their index) stay wanted while the player opens it.
    int tail() const { return std::max(firstPiece, lastPiece() - (pieceLen < (1 << 20) ? 1 : 0)); }
    bool hot(int p) const { return now() - readyAt < 45 && maxHeld() > 6 && (p == firstPiece || (p >= tail() && p <= lastPiece())); }
    bool hungry() const { int n = 0; for (auto &p : peers) n += p->handshaken && !p->choked; return n < 8; }
    void keep() { // for the next stream
        auto &k = memory(); std::lock_guard<std::mutex> g(k.m); for (auto &n : nodes) if (n.replied) remember(k, n.a);
        if (!ready || metaBuf.size() > (1 << 20)) return;
        for (size_t i = 0; i < k.seen.size(); i++) if (k.seen[i].first == rq.hash) { k.seen.erase(k.seen.begin() + long(i)); break; }
        Memory::Seen s; s.info = metaBuf; for (auto &p : peers) if (p->handshaken && !p->incoming && s.peers.size() < 60) s.peers.push_back(p->a); k.seen.push_front({rq.hash, s}); if (k.seen.size() > 6) k.seen.pop_back();
    }
    int chooseFile() const {
        if (rq.fileIdx >= 0 && size_t(rq.fileIdx) < files.size()) return rq.fileIdx;
        auto find = [&](std::string n) { n = lower(n); int hit = -1; if (!n.empty()) for (size_t i = 0; i < files.size(); i++) if (lower(files[i].path).find(n) != std::string::npos && (hit < 0 || files[i].size > files[size_t(hit)].size)) hit = int(i); return hit; };
        int h = find(rq.filename); if (h < 0) h = find(rq.mustInclude); if (h >= 0) return h;
        int best = -1; bool bestVid = false;
        for (size_t i = 0; i < files.size(); i++) {
            std::string e = lower(files[i].path); auto dot = e.rfind('.'); e = dot == std::string::npos ? "" : e.substr(dot);
            bool vid = false; for (auto x : {".mkv", ".mp4", ".avi", ".mov", ".webm", ".m4v", ".ts", ".m2ts", ".wmv", ".flv", ".mpg", ".mp3", ".flac"}) vid |= e == x;
            if (best < 0 || (vid && !bestVid) || (vid == bestVid && files[i].size > files[size_t(best)].size)) { best = int(i); bestVid = vid; }
        }
        return best;
    }
    void applyHaves(Peer &p) { // once metadata is known, turn stored have messages into a bitfield
        p.have.assign(size_t(nPieces), p.pendingAll);
        for (size_t i = 0; i < size_t(nPieces) && i / 8 < p.pendingBits.size(); i++) if (p.pendingBits[i / 8] >> (7 - i % 8) & 1) p.have[i] = true;
        for (int i : p.pendingHaves) if (i >= 0 && i < nPieces) p.have[size_t(i)] = true;
        p.pendingBits.clear(); p.pendingHaves.clear();
        p.haveCount = int(std::count(p.have.begin(), p.have.end(), true)); p.look = true;
    }
    void askMeta(Peer &p, double t) {
        if (ready || !p.utMeta || p.metaRefused || p.metaSize <= 0 || p.metaSize > (16 << 20)) return;
        if (!metaSize) { metaSize = p.metaSize; metaBuf.assign(size_t(metaSize), 0); metaGot.assign(size_t((metaSize + kBlock - 1) / kBlock), false); }
        if (p.metaSize != metaSize || t - p.metaAsk < 3) return;
        std::vector<int> need; for (size_t i = 0; i < metaGot.size(); i++) if (!metaGot[i]) need.push_back(int(i));
        if (need.empty()) return;
        p.metaAsk = t; size_t from = rng() % need.size(); // several at once, each peer from another place
        for (size_t i = 0; i < need.size() && i < 8; i++) send(p, 20, std::string(1, char(p.utMeta)) + "d8:msg_typei0e5:piecei" + std::to_string(need[(from + i) % need.size()]) + "ee");
    }
    void onExtended(Peer &p, const std::string &b, double t) {
        if (b.empty()) return;
        std::string body = b.substr(1); Ben d; size_t pos = 0; if (!bdecode(body, pos, d)) return;
        if (b[0] == 0) {
            if (d["m"]["ut_metadata"].t == Ben::Int) p.utMeta = int(d["m"]["ut_metadata"].i & 255);
            if (d["m"]["ut_pex"].t == Ben::Int) p.utPex = int(d["m"]["ut_pex"].i & 255);
            p.metaSize = d["metadata_size"].i; askMeta(p, t);
        } else if (b[0] == 1 && !ready) { // ut_metadata
            int k = int(d["piece"].i);
            if (d["msg_type"].i == 2) { p.metaRefused = true; return; }
            if (d["msg_type"].i != 1 || k < 0 || size_t(k) >= metaGot.size() || p.metaSize != metaSize) return;
            size_t want = size_t(std::min<int64_t>(kBlock, metaSize - int64_t(k) * kBlock));
            if (body.size() - pos != want) { p.metaRefused = true; return; }
            memcpy(&metaBuf[size_t(k) * kBlock], &body[pos], want); metaGot[size_t(k)] = true;
            if (std::count(metaGot.begin(), metaGot.end(), false) == 0) {
                if (sha1(metaBuf.data(), metaBuf.size()) != rq.hash) { metaSize = 0; metaGot.clear(); p.metaRefused = true; return; }
                if (!loadInfo(metaBuf)) { failed = true; error = "This torrent has no playable v1 file list"; }
                else { ready = true; keep(); for (auto &q : peers) if (q->handshaken) applyHaves(*q); }
                cv.notify_all();
            } else { bool more = false; for (size_t i = 0; i < metaGot.size() && !more; i++) more = !metaGot[i]; if (more && metaGot.size() > 8) p.metaAsk = std::min(p.metaAsk, t - 2.8); }
        } else if (b[0] == 2) addCompact(d["added"].s); // ut_pex
    }

    // ---- downloading
    void dropPiece(int piece) { // forget a partial piece and cancel what is on the wire for it
        for (auto &p : peers) for (size_t i = 0; i < p->inflight.size();) {
            if (p->inflight[i].piece == piece) { sendReq(*p, 8, piece, p->inflight[i].idx); p->inflight.erase(p->inflight.begin() + long(i)); } else i++;
        }
        active.erase(piece);
    }
    bool makeRoom(int forPiece) {
        while (int(cache.size() + active.size()) >= maxHeld()) {
            int worst = -1, dist = 0;
            auto consider = [&](int q) { if (hot(q)) return; int x = q < cur ? (cur - q) * 2 : q > winEnd() ? q - winEnd() + 1 : 0; if (x > dist) { dist = x; worst = q; } };
            for (auto &c : cache) consider(c.first);
            for (auto &c : active) consider(c.first);
            if (worst < 0 || worst == forPiece) return false;
            if (active.count(worst)) dropPiece(worst); else cache.erase(worst);
        }
        return true;
    }
    void moved() { // read position jumped: stop fetching what is no longer wanted
        std::vector<int> gone; for (auto &a : active) if ((a.first < cur || a.first > winEnd()) && !hot(a.first)) gone.push_back(a.first);
        for (int g : gone) dropPiece(g);
    }
    void fill(Peer &p, double t) {
        if (!ready || p.choked || !p.interested) return;
        size_t depth = size_t(std::clamp(p.down.v * 2.5 / kBlock, 8.0, 200.0)); if (p.blocks < 64) depth = std::max(depth, size_t(8 + p.blocks)); // grows with every block at first, before there is a rate to go by
        if (t - p.lastBlock > 8 && !p.inflight.empty()) depth = 1; // stalled peer
        if (p.inflight.size() >= depth) return;
        double best = 0; for (auto &q : peers) best = std::max(best, q->down.v);
        int end = winEnd(), first = cur;
        while (first <= end && cache.count(first)) first++;
        bool slow = best > 200e3 && p.down.v < best / 8;
        const double late = waiting ? .7 : 2; const int soon = first + int(std::max<int64_t>(2, (4 << 20) / pieceLen)); // what plays in the next seconds is asked of a second peer when the first is slow
        auto take = [&](int q) { // false when this peer has enough to do
            if (!p.has(q) || cache.count(q)) return true;
            auto it = active.find(q);
            if (it == active.end()) {
                if (!makeRoom(q)) return true;
                Active a; size_t n = size_t(blocks(q)); a.data.resize(size_t(pieceSize(q))); a.got.assign(n, 0); a.reqs.assign(n, 0); a.asked.assign(n, 0); a.left = int(n);
                it = active.emplace(q, std::move(a)).first;
            }
            Active &a = it->second; bool urgent = q < soon || hot(q);
            for (size_t b = 0; b < a.got.size(); b++) {
                if (a.got[b]) continue;
                if (a.reqs[b]) { // duplicate an overdue block of an urgent piece
                    if (!urgent || slow || a.reqs[b] > 2 || t - a.asked[b] < late) continue;
                    if (std::any_of(p.inflight.begin(), p.inflight.end(), [&](const Block &x) { return x.piece == q && x.idx == int(b); })) continue;
                }
                a.reqs[b]++; a.asked[b] = t; if (p.inflight.empty()) p.lastBlock = t;
                p.inflight.push_back({q, int(b), t}); sendReq(p, 6, q, int(b));
                if (p.inflight.size() >= depth) return false;
            }
            return true;
        };
        if (!slow) {
            if (first <= end && !take(first)) return;
            if (now() - readyAt < 45) for (int q = tail(); q <= lastPiece(); q++) if (hot(q) && !take(q)) return;
        }
        for (int pass = 0; pass < (slow ? 2 : 1); pass++) for (int q = first; q <= end; q++) { // slow peers work further ahead first
            if (slow && (q >= first + 3) != (pass == 0)) continue;
            if (!take(q)) return;
        }
    }
    void onPiece(Peer &p, const std::string &b, double t) {
        if (b.size() < 8 || !ready) return;
        int q = int(rd32(&b[0])), off = int(rd32(&b[4])); size_t n = b.size() - 8;
        if (off < 0 || off % kBlock) return;
        int idx = off / kBlock; p.blocks++; p.down.add(n); down.add(n); p.lastBlock = t;
        auto f = std::find_if(p.inflight.begin(), p.inflight.end(), [&](const Block &x) { return x.piece == q && x.idx == idx; });
        if (f == p.inflight.end()) return; // cancelled or never asked for
        unqueue(*f); p.inflight.erase(f);
        auto it = active.find(q); if (it == active.end()) return;
        Active &a = it->second;
        if (int(n) != blockLen(q, idx)) { p.dead = true; return; }
        if (a.got[size_t(idx)]) return;
        memcpy(&a.data[size_t(off)], &b[8], n); a.got[size_t(idx)] = 1; a.left--; a.from.insert(p.a); downloaded += int64_t(n);
        for (auto &o : peers) if (o.get() != &p && a.reqs[size_t(idx)]) for (size_t i = 0; i < o->inflight.size(); i++)
            if (o->inflight[i].piece == q && o->inflight[i].idx == idx) { sendReq(*o, 8, q, idx); unqueue(o->inflight[i]); o->inflight.erase(o->inflight.begin() + long(i)); break; }
        if (a.left) return;
        if (sha1(a.data.data(), a.data.size()) == hashes.substr(size_t(q) * 20, 20)) {
            cache[q] = std::move(a.data); active.erase(it);
            for (auto &o : peers) if (o->handshaken && !o->has(q)) send(*o, 4, be32(uint32_t(q)));
        } else {
            auto from = a.from; active.erase(it);
            for (auto &o : peers) if (from.count(o->a) && (from.size() == 1 || ++o->bad >= 3)) { o->dead = true; known[o->a].banned = true; }
        }
        cv.notify_all();
    }

    // ---- peer wire
    void hello(Peer &p) {
        std::string r(8, 0); r[5] = 0x10; r[7] = 0x04;
        p.out += char(19); p.out += "BitTorrent protocol"; p.out += r; p.out += rq.hash; p.out += selfId;
    }
    void afterHandshake(Peer &p) {
        p.handshaken = true; if (p.mse && !loggedEncrypted) { loggedEncrypted = true; fprintf(stderr, "torrent: first encrypted peer connected (%s)\n", p.mse->encrypted() ? "RC4" : "plain after handshake"); }
        if (p.utp && !loggedUtp) { loggedUtp = true; fprintf(stderr, "torrent: first uTP peer connected\n"); }
        if (ready) p.have.assign(size_t(nPieces), false);
        if (ready && !cache.empty()) {
            std::string bits(size_t(nPieces + 7) / 8, 0); for (auto &c : cache) bits[size_t(c.first / 8)] = char(bits[size_t(c.first / 8)] | (0x80 >> (c.first % 8)));
            send(p, 5, bits);
        } else if (p.fast) send(p, 15);
        if (!ready) { p.interested = true; send(p, 2); } // so it can let us in while the file list is still on its way
        if (p.ext) send(p, 20, std::string(1, 0) + "d1:md11:ut_metadatai1e6:ut_pexi2ee1:pi" + std::to_string(port) + "e4:reqqi250e1:v10:Foyerlighte");
    }
    void message(Peer &p, uint8_t id, const std::string &b, double t) {
        auto idx = [&] { return b.size() >= 4 ? int(rd32(&b[0])) : -1; };
        switch (id) {
        case 0: p.choked = true; if (!p.fast) releaseAll(p); break;
        case 1: p.choked = false; if (!unchokedAt) unchokedAt = t; break;
        case 2: p.peerInterested = true; break;
        case 3: p.peerInterested = false; break;
        case 4: if (!ready) { if (p.pendingHaves.size() < 200000) p.pendingHaves.push_back(idx()); } else if (idx() >= 0 && idx() < nPieces && !p.has(idx())) { p.have[size_t(idx())] = true; p.haveCount++; } break;
        case 5: p.pendingBits = b; if (ready) applyHaves(p); break;
        case 14: p.pendingAll = true; if (ready) applyHaves(p); break;
        case 6: if (b.size() == 12 && ready) {
            int q = idx(), off = int(rd32(&b[4])), n = int(rd32(&b[8]));
            if (!p.choking && cache.count(q) && off >= 0 && n > 0 && n <= 131072 && int64_t(off) + n <= pieceSize(q) && p.uploads.size() < 256) p.uploads.push_back({q, {off, n}});
            else if (p.fast) send(p, 16, b);
        } break;
        case 7: onPiece(p, b, t); break;
        case 8: if (b.size() == 12) { std::pair<int, std::pair<int, int>> k{idx(), {int(rd32(&b[4])), int(rd32(&b[8]))}}; auto f = std::find(p.uploads.begin(), p.uploads.end(), k); if (f != p.uploads.end()) { p.uploads.erase(f); if (p.fast) send(p, 16, b); } } break;
        case 16: if (b.size() == 12) { int q = idx(), k = int(rd32(&b[4])) / kBlock; auto f = std::find_if(p.inflight.begin(), p.inflight.end(), [&](const Block &x) { return x.piece == q && x.idx == k; });
            if (f != p.inflight.end()) { unqueue(*f); p.inflight.erase(f); if (ready && !p.choked && p.has(q)) { p.have[size_t(q)] = false; p.haveCount--; } } } break;
        case 20: onExtended(p, b, t); break;
        default: break;
        }
    }
    void parse(Peer &p, double t) {
        size_t pos = 0;
        while (!p.dead) {
            size_t left = p.in.size() - pos;
            if (!p.handshaken) {
                if (left < 68) break;
                if (p.in[pos] != 19 || p.in.compare(pos + 1, 19, "BitTorrent protocol") || p.in.compare(pos + 28, 20, rq.hash) || p.in.compare(pos + 48, 20, selfId) == 0) { p.dead = true; known[p.a].banned = true; break; }
                p.ext = p.in[pos + 25] & 0x10; p.fast = p.in[pos + 27] & 0x04; pos += 68;
                if (p.incoming) hello(p);
                afterHandshake(p); continue;
            }
            if (left < 4) break;
            uint32_t n = rd32(&p.in[pos]); if (n > (2u << 20)) { p.dead = true; break; }
            if (left < 4 + size_t(n)) break;
            if (n) message(p, uint8_t(p.in[pos + 4]), p.in.substr(pos + 5, n - 1), t);
            pos += 4 + n;
        }
        p.in.erase(0, pos);
    }
    void received(Peer &p, double t) {
        static const std::string plainHello = std::string(1, char(19)) + "BitTorrent protocol";
        if (!p.mse && p.incoming && !p.handshaken && cf.encryption != Config::Never && p.raw.compare(0, 20, plainHello, 0, std::min<size_t>(p.raw.size(), 20)))
            p.mse = std::make_unique<Mse>(false, rq.hash, rng);
        if (p.mse) { p.mse->feed(p.raw, p.in, p.out); if (p.mse->state == Mse::Failed) { p.dead = true; return; } }
        else { p.in += p.raw; p.raw.clear(); }
        parse(p, t);
    }
    void onReadable(Peer &p, double t) {
        static thread_local std::vector<char> buf(65536);
        for (int i = 0; i < 8; i++) {
            ssize_t n = recv(p.fd, buf.data(), buf.size(), 0);
            if (n > 0) { p.raw.append(buf.data(), size_t(n)); p.lastRecv = t; if (size_t(n) < buf.size()) break; }
            else { if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) p.dead = true; break; }
        }
        bool closed = p.dead; p.dead = false; received(p, t); p.dead |= closed;
    }
    void flush(Peer &p, double t) {
        if (p.mse && !p.mse->out.empty()) { p.wire += p.mse->out; p.mse->out.clear(); }
        if (!p.out.empty() && (!p.mse || p.mse->state == Mse::Done)) { p.wire += p.mse ? p.mse->seal(std::move(p.out)) : std::move(p.out); p.out.clear(); }
        if (p.utp && p.utp->state == Utp::Connected && p.sent < p.wire.size()) { size_t n = p.utp->write(p.wire.data() + p.sent, p.wire.size() - p.sent); p.sent += n; if (n) p.lastSend = t; }
        while (!p.utp && p.sent < p.wire.size()) {
            ssize_t n = ::send(p.fd, p.wire.data() + p.sent, p.wire.size() - p.sent, MSG_NOSIGNAL);
            if (n > 0) { p.sent += size_t(n); p.lastSend = t; }
            else { if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) p.dead = true; break; }
        }
        if (p.sent == p.wire.size()) { p.wire.clear(); p.sent = 0; }
        else if (p.sent > 65536) { p.wire.erase(0, p.sent); p.sent = 0; }
    }
    void serve(Peer &p) {
        while (!p.uploads.empty() && upTokens > 0 && p.out.size() + p.wire.size() - p.sent < 262144) {
            auto r = p.uploads.front(); p.uploads.pop_front(); auto c = cache.find(r.first); int off = r.second.first, n = r.second.second;
            if (c == cache.end()) { if (p.fast) send(p, 16, be32(uint32_t(r.first)) + be32(uint32_t(off)) + be32(uint32_t(n))); continue; }
            send(p, 7, be32(uint32_t(r.first)) + be32(uint32_t(off)) + std::string(reinterpret_cast<char *>(&c->second[size_t(off)]), size_t(n)));
            upTokens -= n; uploaded += n; up.add(size_t(n));
        }
    }
    Utp::Send toPeer(const Addr &a) { return [this, a](const std::string &b) { return sendUdp(a, b); }; }
    void connectMore(double t) {
        const int maxHalf = 48, maxHalfUtp = hungry() ? 300 : 32; // uTP attempts cost no socket
        const bool rush = hungry(); int half = 0, halfUtp = 0, tcp = 0, good = 0; std::set<Addr> have;
        for (auto &p : peers) { (p->utp ? halfUtp : half) += !p->handshaken; tcp += !p->utp; good += p->handshaken; have.insert(p->a); }
        std::vector<std::pair<const Addr, Known> *> order; for (auto &k : known) order.push_back(&k);
        std::shuffle(order.begin(), order.end(), rng);
        std::stable_sort(order.begin(), order.end(), [](auto *a, auto *b) { return a->second.fails < b->second.fails; });
        for (auto *kp : order) {
            auto &k = *kp; if (good >= cf.maxPeers || int(peers.size()) >= cf.maxPeers + maxHalf + maxHalfUtp) return;
            if (k.second.connected || k.second.banned || k.second.retry > t || k.second.fails > 4 || have.count(k.first)) continue;
            bool tcpFull = half >= maxHalf || tcp >= cf.maxPeers + maxHalf;
            if (!k.second.otherWay && cf.tcp && cf.utp != Config::Never && (k.second.utp ? halfUtp >= maxHalfUtp && !tcpFull : tcpFull && halfUtp < maxHalfUtp)) k.second.utp = !k.second.utp; // start with whichever transport has room
            auto p = std::make_unique<Peer>(); p->a = k.first;
            if (k.second.utp) {
                if (halfUtp >= maxHalfUtp) continue;
                p->utp = std::make_unique<Utp>(uint16_t(rng())); halfUtp++;
            } else {
                if (tcpFull) continue;
                int fd = socket(AF_INET, SOCK_STREAM, 0); if (fd < 0) { half = maxHalf; continue; }
                if (!nonblock(fd)) { close(fd); half = maxHalf; continue; }
                int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
                auto sa = k.first.sa(); int r = connect(fd, reinterpret_cast<sockaddr *>(&sa), sizeof sa);
                if (r < 0 && errno != EINPROGRESS) { close(fd); tcpFail++; unreachable(k.second, t); continue; }
                p->fd = fd; half++; tcp++;
            }
            k.second.connected = true; k.second.retry = t + 30;
            if (rush && !k.second.fails) p->patience = 1.6; // most addresses are dead, and live ones answer quickly; the rest get longer the second time
            hello(*p); if (cf.encryption != Config::Never && k.second.encrypt) p->mse = std::make_unique<Mse>(true, rq.hash, rng);
            peers.push_back(std::move(p));
        }
    }
    void unreachable(Known &k, double t) { // no answer at all: try the other transport straight away, then wait
        k.connected = false; bool both = cf.tcp && cf.utp != Config::Never;
        if (both) k.utp = !k.utp;
        if (both && !k.otherWay) { k.otherWay = true; k.retry = t; return; }
        k.otherWay = false; k.fails++; k.retry = t + (k.fails == 1 && hungry() ? 4 : 20 + 30 * k.fails);
    }
    void onUtp(const Addr &from, const std::string &b, double t) {
        auto ty = Utp::type(b); uint16_t id = Utp::id(b);
        for (auto &p : peers) {
            if (!p->utp || p->dead || p->a.ip != from.ip || p->a.port != from.port) continue;
            if (ty == Utp::Syn ? p->incoming && p->utp->sendId == id : p->utp->recvId == id || (ty == Utp::Reset && p->utp->sendId == id)) { p->utp->packet(b, t); p->lastRecv = t; return; }
        }
        if (ty == Utp::Reset) return;
        int good = 0; bool twice = false; for (auto &p : peers) { good += p->handshaken; twice |= p->handshaken && p->a.ip == from.ip && p->a.port == from.port; }
        if (ty == Utp::Syn && cf.utp != Config::Never && !twice && good < cf.maxPeers && int(peers.size()) < cf.maxPeers + 48) {
            auto p = std::make_unique<Peer>(); p->utp = std::make_unique<Utp>(b, uint16_t(rng())); p->a = from; p->incoming = true; p->connecting = false; peers.push_back(std::move(p));
        } else if (resets < 50) { resets++; sendUdp(from, Utp::reset(b)); }
    }
    void pumpUtp(Peer &p, double t) { // hand over what arrived since the last round
        if (p.connecting && p.utp->state == Utp::Connected) { p.connecting = false; utpOk++; }
        if (!p.utp->in.empty()) { p.raw += p.utp->in; p.utp->in.clear(); received(p, t); }
        if (p.utp->eof || p.utp->state == Utp::Closed) p.dead = true;
    }
    void unchoke() {
        std::vector<Peer *> v; for (auto &p : peers) if (p->handshaken && p->peerInterested) v.push_back(p.get());
        std::shuffle(v.begin(), v.end(), rng); // the last slot goes to a random peer
        if (v.size() > 5) std::partial_sort(v.begin(), v.begin() + 4, v.end(), [](Peer *a, Peer *b) { return a->down.v > b->down.v; });
        std::set<Peer *> ok; if (cf.upload) for (size_t i = 0; i < v.size() && i < 5; i++) ok.insert(v[i]);
        for (auto &p : peers) if (p->handshaken) { bool c = !ok.count(p.get()); if (c != p->choking) { p->choking = c; send(*p, c ? 0 : 1); if (c) p->uploads.clear(); } }
    }

    // ---- UDP: trackers and DHT
    bool sendUdp(const Addr &a, const std::string &s) { auto sa = a.sa(); return sendto(udp, s.data(), s.size(), 0, reinterpret_cast<sockaddr *>(&sa), sizeof sa) >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != ENOBUFS); }
    void trackers(double t) {
        for (auto &u : uts) {
            if (!u.resolved || u.next > t) continue;
            if (u.stage && ++u.tries > 3) { u.stage = 0; u.tries = 0; u.next = t + 120; continue; }
            u.tid = rng(); u.next = t + 5 * (1 << u.tries);
            if (u.stage != 2) { u.stage = 1; sendUdp(u.a, be32(0x417) + be32(0x27101980) + be32(0) + be32(u.tid)); }
            else sendUdp(u.a, u.cid + be32(1) + be32(u.tid) + rq.hash + selfId + std::string(8, 0) + be32(0x7fffffff) + be32(0xffffffff) + std::string(8, 0) + be32(downloaded ? 0 : 2) + be32(0) + be32(rng()) + be32(100) + be16(port));
        }
    }
    void addNode(const std::string &id, Addr a) {
        if (!a.ip || !a.port || nodeSeen.size() > 4000 || !nodeSeen.insert(a).second) return;
        nodes.push_back({id, a, 0, 0, false});
    }
    void dht(double t) {
        if (!cf.dht) return;
        if (t > dhtRound) { // fresh lookup, seeded by the nodes that answered last time
            std::vector<Node> keep; nodeSeen.clear(); for (auto &n : nodes) if ((n.replied || n.id.empty()) && keep.size() < 60 && nodeSeen.insert(n.a).second) keep.push_back({n.id, n.a, 0, 0, false});
            nodes = keep; dhtRound = t + (nodes.size() < 8 ? 15 : 90);
        }
        auto dist = [&](const Node &n) { std::string d = n.id.empty() ? std::string(20, 0) : n.id; for (size_t i = 0; i < 20; i++) d[i] = char(d[i] ^ rq.hash[i]); return d; };
        std::sort(nodes.begin(), nodes.end(), [&](const Node &a, const Node &b) { if (a.id.empty() != b.id.empty()) return a.id.empty(); auto x = dist(a), y = dist(b); return memcmp(x.data(), y.data(), 20) < 0; });
        int sent = 0, seen = 0;
        for (auto &n : nodes) {
            if (!n.id.empty() && ++seen > 48) break;
            if (n.replied || n.tries >= 2 || t - n.asked < 2) continue;
            n.asked = t; n.tries++;
            sendUdp(n.a, "d1:ad2:id20:" + nodeId + "9:info_hash20:" + rq.hash + "e1:q9:get_peers2:roi1e1:t2:gp1:y1:qe");
            if (++sent >= 24) break;
        }
        if (nodes.size() > 400) nodes.resize(400);
    }
    void onUdp(double t) {
        char b[4096]; sockaddr_in sa; socklen_t sl;
        for (int i = 0; i < 512; i++) {
            sl = sizeof sa; ssize_t n = recvfrom(udp, b, sizeof b, 0, reinterpret_cast<sockaddr *>(&sa), &sl);
            if (n <= 0) return;
            Addr from{ntohl(sa.sin_addr.s_addr), ntohs(sa.sin_port)}; std::string s(b, size_t(n));
            if (Utp::looksLike(s)) { onUtp(from, s, t); continue; }
            if (s[0] == 'd') {
                Ben v; size_t pos = 0; if (!bdecode(s, pos, v) || v["y"].s != "r") continue;
                const Ben &r = v["r"]; if (r["id"].s.size() != 20) continue;
                for (auto &x : nodes) if (x.a.ip == from.ip && x.a.port == from.port) { x.replied = true; dhtNext = std::min(dhtNext, t + (hungry() ? .1 : 2)); if (x.id.empty()) x.id = r["id"].s; }
                for (auto &x : r["values"].l) if (x.s.size() == 6) addPeer(compact(&x.s[0]));
                const std::string &ns = r["nodes"].s; for (size_t k = 0; k + 26 <= ns.size(); k += 26) addNode(ns.substr(k, 20), compact(&ns[k + 20]));
            } else if (n >= 8) for (auto &u : uts) {
                if (!u.resolved || u.a.ip != from.ip || u.a.port != from.port || rd32(&s[4]) != u.tid) continue;
                uint32_t act = rd32(&s[0]);
                if (act == 0 && n >= 16 && u.stage == 1) { u.cid = s.substr(8, 8); u.stage = 2; u.tries = 0; u.next = 0; trackers(t); }
                else if (act == 1 && n >= 20 && u.stage == 2) { addCompact(s.substr(20)); u.stage = 0; u.tries = 0; u.next = t + std::clamp<double>(rd32(&s[8]), 120, 1800); }
                else if (act == 3) { u.stage = 0; u.tries = 0; u.next = t + 300; }
            }
        }
    }
    void publish() {
        Stats s; s.metadata = ready; s.failed = failed; s.error = error; s.known = int(known.size()); s.tcpOk = tcpOk; s.tcpFail = tcpFail; s.closedEarly = closedEarly; s.utpOk = utpOk; s.utpFail = utpFail;
        for (auto &p : peers) { s.connected += p->handshaken; s.unchoked += p->handshaken && !p->choked; s.encrypted += p->handshaken && p->mse; s.utp += p->handshaken && p->utp; }
        s.downRate = down.v; s.upRate = up.v; s.downloaded = downloaded; s.uploaded = uploaded;
        if (ready) { s.fileName = files[size_t(fileSel)].path; s.fileSize = files[size_t(fileSel)].size; for (int p = cur; cache.count(p); p++) s.bufferedAhead += pieceSize(p); }
        std::lock_guard<std::mutex> g(sm); snap = std::move(s);
    }
    void loop() {
        double tick = 0, choke = 0;
        while (!stop) {
            std::vector<pollfd> pf; pf.push_back({udp, POLLIN, 0}); if (lst >= 0) pf.push_back({lst, POLLIN, 0});
            size_t base = pf.size();
            std::vector<Peer *> polled; // uTP peers all share the UDP socket
            { std::lock_guard<std::mutex> g(m); for (auto &p : peers) if (!p->utp) polled.push_back(p.get()), pf.push_back({p->fd, short(p->connecting ? POLLOUT : POLLIN | (p->pending() ? POLLOUT : 0)), 0}); }
            int pr = poll(pf.data(), nfds_t(pf.size()), 50);
            if (pr < 0 && errno != EINTR) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            std::lock_guard<std::mutex> g(m); double t = now();
            if (pf[0].revents & POLLIN) onUdp(t);
            if (lst >= 0 && pf[1].revents & POLLIN) {
                sockaddr_in sa; socklen_t sl = sizeof sa; int fd = accept(lst, reinterpret_cast<sockaddr *>(&sa), &sl);
                if (fd >= 0) {
                    if (int(peers.size()) >= cf.maxPeers || !nonblock(fd)) close(fd);
                    else { auto p = std::make_unique<Peer>(); p->fd = fd; p->a = {ntohl(sa.sin_addr.s_addr), ntohs(sa.sin_port)}; p->incoming = true; p->connecting = false; peers.push_back(std::move(p)); }
                }
            }
            for (size_t i = 0; i < polled.size(); i++) {
                Peer &p = *polled[i]; short e = pf[base + i].revents; if (!e || p.dead) continue;
                if (p.connecting) { int er = 0; socklen_t l = sizeof er; getsockopt(p.fd, SOL_SOCKET, SO_ERROR, &er, &l); if (er || !(e & POLLOUT)) { p.dead = true; continue; } p.connecting = false; p.lastRecv = t; tcpOk++; }
                else if (e & (POLLIN | POLLHUP | POLLERR)) onReadable(p, t);
            }
            for (size_t i = 0; i < peers.size(); i++) if (peers[i]->utp && !peers[i]->dead) pumpUtp(*peers[i], t);
            if (posted) { posted = false; moved(); }
            bool second = t > tick; if (second) tick = t + 1;
            if (second) { resets = 0; down.tick(t); up.tick(t); }
            trackers(t); if (t >= dhtNext) { dhtNext = t + (hungry() ? .4 : 1.5); dht(t); }
            if (t >= connectNext) { connectNext = t + (hungry() ? .2 : 1); connectMore(t); }
            upTokens = std::min(double(cf.uploadLimit), upTokens + (t - tokTime) * double(cf.uploadLimit)); tokTime = t;
            if (t > choke) { choke = t + 10; unchoke(); }
            publish();
            for (auto &pp : peers) {
                Peer &p = *pp; if (p.dead) continue;
                if (p.connecting && t - p.since > p.patience) { p.dead = true; continue; }
                if (second) {
                    p.down.tick(t);
                    if ((!p.handshaken && t - p.since > 9) || t - p.lastRecv > 130) { p.dead = true; continue; }
                    if (p.handshaken && t - p.lastSend > 90) p.out += be32(0);
                    askMeta(p, t);
                }
                if (second || p.look) {
                    p.look = false;
                    if (ready && p.handshaken) {
                        // Look past the window: dropping interest whenever it fills would cost a choke round trip.
                        bool want = false; for (int q = cur, e = lastPiece(); q <= e && !want; q++) want = p.has(q) && !cache.count(q);
                        if (want != p.interested) { p.interested = want; send(p, want ? 2 : 3); }
                    }
                }
                if (second) {
                    if (!p.inflight.empty() && t - p.lastBlock > 20) { releaseAll(p); if (t - p.lastBlock > 40 && peers.size() > 10) p.dead = true; }
                    // Make room for new peers when full: drop ones that have done nothing for a while.
                    if (int(peers.size()) >= cf.maxPeers && t - p.since > 60 && p.down.v < 1000 && rng() % 20 == 0) p.dead = true;
                }
                if (!p.connecting) { fill(p, t); serve(p); if (p.pending()) flush(p, t); }
                if (p.utp) { p.utp->tick(now(), toPeer(p.a)); if (p.utp->state == Utp::Closed) p.dead = true; }
            }
            for (size_t i = 0; i < peers.size();) {
                Peer &p = *peers[i]; if (!p.dead) { i++; continue; }
                releaseAll(p); if (p.utp) p.utp->close(t, toPeer(p.a)); else close(p.fd);
                if (p.connecting) (p.utp ? utpFail : tcpFail)++; else if (!p.handshaken) closedEarly++;
                auto k = known.find(p.a);
                if (k != known.end()) {
                    Known &n = k->second;
                    if (p.connecting) unreachable(n, t);
                    else if (cf.encryption != Config::Never && !p.handshaken && !n.other) { n.connected = false; n.other = true; n.encrypt = !n.encrypt; n.retry = t + 0.05; } // reachable but hung up: try the other mode soon
                    else { n.connected = false; n.fails = p.handshaken ? 0 : n.fails + 1; n.retry = t + 20 + 30 * n.fails; }
                }
                peers.erase(peers.begin() + long(i));
            }
        }
        { std::lock_guard<std::mutex> g(m); keep(); }
        for (auto &p : peers) if (p->utp) p->utp->close(now(), toPeer(p->a)); else close(p->fd);
        peers.clear(); close(udp); if (lst >= 0) close(lst);
    }
    bool begin() {
        udp = socket(AF_INET, SOCK_DGRAM, 0); lst = socket(AF_INET, SOCK_STREAM, 0);
        if (udp < 0) { failed = true; error = "No network socket available"; return false; }
        int one = 1; if (lst >= 0) setsockopt(lst, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        auto bindTo = [&](int fd, uint16_t pt) { Addr a{0, pt}; auto sa = a.sa(); return bind(fd, reinterpret_cast<sockaddr *>(&sa), sizeof sa) == 0; };
        if (!cf.tcp && lst >= 0) { close(lst); lst = -1; }
        if (lst >= 0 && ((!bindTo(lst, cf.port) && !bindTo(lst, 0)) || listen(lst, 8) || !nonblock(lst))) { close(lst); lst = -1; }
        port = cf.port ? cf.port : 6881;
        if (lst >= 0) { sockaddr_in sa; socklen_t sl = sizeof sa; if (!getsockname(lst, reinterpret_cast<sockaddr *>(&sa), &sl)) port = ntohs(sa.sin_port); }
        if (!bindTo(udp, lst < 0 ? cf.port : port)) bindTo(udp, 0);
        if (lst < 0) { sockaddr_in sa; socklen_t sl = sizeof sa; if (!getsockname(udp, reinterpret_cast<sockaddr *>(&sa), &sl)) port = ntohs(sa.sin_port); }
        nonblock(udp); int room = 1 << 20; setsockopt(udp, SOL_SOCKET, SO_RCVBUF, &room, sizeof room); // best effort: uTP data arrives in bursts
        std::set<std::string> seen;
        for (auto &tr : rq.trackers) {
            if (!seen.insert(tr).second) continue;
            if (tr.compare(0, 6, "udp://") == 0) {
                std::string h = tr.substr(6); h = h.substr(0, h.find('/')); auto c = h.rfind(':'); if (c == std::string::npos || uts.size() >= 24) continue;
                UdpTracker u; u.host = h.substr(0, c); u.port = uint16_t(atoi(h.c_str() + c + 1)); uts.push_back(u);
            } else if (tr.compare(0, 4, "http") == 0 && httpTr.size() < 5) httpTr.push_back(tr);
        }
        for (auto &p : rq.peers) { Addr a; if (parseIp(p, a)) addPeer(a); }
        auto &k = memory(); std::lock_guard<std::mutex> g(k.m); if (cf.dht) { for (auto &a : k.nodes) addNode("", a); }
        for (auto &s : k.seen) if (cf.remember && s.first == rq.hash) { for (auto &a : s.second.peers) addPeer(a); metaBuf = s.second.info; if (loadInfo(metaBuf)) ready = true; else { files.clear(); total = 0; metaBuf.clear(); } break; }
        return true;
    }
    // Name lookups and HTTP announces block, so they get a thread that shares ownership of this object.
    void helper(const std::shared_ptr<Impl> &self) {
        std::vector<std::pair<std::string, uint16_t>> boot;
        if (cf.dht) boot = {{"router.bittorrent.com", 6881}, {"dht.transmissionbt.com", 6881}, {"router.utorrent.com", 6881}, {"dht.libtorrent.org", 25401}};
        struct Job { std::string host; uint16_t port; int ut; }; auto todo = std::make_shared<std::deque<Job>>();
        for (size_t i = 0; i < std::max(boot.size(), uts.size()); i++) { if (i < uts.size()) todo->push_back({uts[i].host, uts[i].port, int(i)}); if (i < boot.size()) todo->push_back({boot[i].first, boot[i].second, -1}); }
        for (int n = 0; n < 4; n++) work::spawn([self, todo] { // one dead name must not hold up the others
            for (;;) {
                Job j; { std::lock_guard<std::mutex> g(self->m); if (self->stop || todo->empty()) return; j = todo->front(); todo->pop_front(); }
                Addr a; if (!resolve(j.host, j.port, a)) continue;
                std::lock_guard<std::mutex> g(self->m); if (j.ut < 0) { self->addNode("", a); self->dhtNext = 0; } else { self->uts[size_t(j.ut)].a = a; self->uts[size_t(j.ut)].resolved = true; }
            } });
        for (auto &tr : httpTr) work::spawn([self, tr] { try { self->announce(tr); } catch (const std::exception &e) { fprintf(stderr, "tracker: %s\n", e.what()); } });
    }
    void announce(const std::string &tr) {
        while (!stop) {
            std::string h; for (unsigned char c : rq.hash) { char b[4]; snprintf(b, sizeof b, "%%%02X", c); h += b; }
            auto r = http::get(tr + (tr.find('?') == std::string::npos ? "?" : "&") + "info_hash=" + h + "&peer_id=" + selfId + "&port=" + std::to_string(port) + "&uploaded=0&downloaded=0&left=1000000&compact=1&numwant=200&event=started", 12, 1 << 20, &stop);
            Ben v; size_t pos = 0;
            if (r.ok() && bdecode(r.body, pos, v)) { std::lock_guard<std::mutex> g(m); addCompact(v["peers"].s); for (auto &p : v["peers"].l) { Addr a; if (parseIp(p["ip"].s + ":" + std::to_string(p["port"].i), a)) addPeer(a); } }
            for (int i = 0; i < 3000 && !stop; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
};
Session::Session(Request r, Config c) : d(std::make_shared<Impl>(std::move(r), c)) {
    bool ok = false;
    if (d->rq.hash.size() != 20) { d->failed = true; d->error = "Invalid torrent hash"; } else ok = d->begin();
    d->publish(); if (!ok) return;
    auto s = d; // both threads share ownership, so closing a stream never waits for the network
    work::spawn([s] {
        try { s->loop(); return; } catch (const std::exception &e) { fprintf(stderr, "torrent engine stopped: %s\n", e.what()); }
        { std::lock_guard<std::mutex> g(s->m); s->failed = true; s->error = "The torrent engine hit an error"; s->stop = true; s->publish(); } s->cv.notify_all();
    });
    work::spawn([s] { try { s->helper(s); } catch (const std::exception &e) { fprintf(stderr, "tracker lookup stopped: %s\n", e.what()); } });
}
Session::~Session() { d->stop = true; d->cv.notify_all(); }
void waitForSessions(int ms) { work::wait(ms); }
bool Session::waitReady(const std::atomic<bool> &cancel) {
    std::unique_lock<std::mutex> l(d->m);
    while (!d->ready && !d->failed && !cancel && !d->stop) d->cv.wait_until(l, std::chrono::system_clock::now() + std::chrono::milliseconds(100));
    return d->ready && !d->failed;
}
std::vector<File> Session::files() const { std::lock_guard<std::mutex> g(d->m); return d->files; }
int64_t Session::size() const { std::lock_guard<std::mutex> g(d->m); return d->ready ? d->files[size_t(d->fileSel)].size : 0; }
std::string Session::fileName() const { std::lock_guard<std::mutex> g(d->m); return d->ready ? d->files[size_t(d->fileSel)].path : ""; }
int64_t Session::read(int64_t off, void *buf, size_t n, const std::atomic<bool> &cancel) {
    std::unique_lock<std::mutex> l(d->m);
    if (!d->ready || off < 0) return -1;
    const File &f = d->files[size_t(d->fileSel)]; if (off >= f.size) return 0;
    int64_t abs = f.offset + off; int p = int(abs / d->pieceLen);
    if (p != d->cur) { bool jump = p != d->cur + 1; d->cur = p; if (jump) d->posted = true; }
    for (;;) {
        auto it = d->cache.find(p);
        if (it != d->cache.end()) {
            d->waiting = false; int64_t in = abs - int64_t(p) * d->pieceLen; size_t k = size_t(std::min({int64_t(n), int64_t(it->second.size()) - in, f.size - off}));
            memcpy(buf, &it->second[size_t(in)], k); return int64_t(k);
        }
        if (cancel || d->stop) return -1;
        d->waiting = true; d->cv.wait_until(l, std::chrono::system_clock::now() + std::chrono::milliseconds(100));
    }
}
Stats Session::stats() const { std::lock_guard<std::mutex> g(d->sm); return d->snap; }
}
