// Message Stream Encryption (also called PE): the obfuscated handshake many BitTorrent peers insist on.
// It hides the protocol from traffic shaping. It is not real security: it doesn't authenticate peers or hide your IP.
#pragma once
#include "sha1.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <utility>
namespace bt {
class Rc4 {
public:
    explicit Rc4(const std::string &key) {
        for (int k = 0; k < 256; k++) s[size_t(k)] = uint8_t(k);
        for (int k = 0, x = 0; k < 256; k++) { x = (x + s[size_t(k)] + uint8_t(key[size_t(k) % key.size()])) & 255; std::swap(s[size_t(k)], s[size_t(x)]); }
        std::string skip(1024, 0); run(&skip[0], skip.size());
    }
    void run(char *p, size_t n) { while (n--) { i = uint8_t(i + 1); j = uint8_t(j + s[i]); std::swap(s[i], s[j]); *p = char(uint8_t(*p) ^ s[uint8_t(s[i] + s[j])]); p++; } }
    std::string run(std::string t) { run(&t[0], t.size()); return t; }
private:
    std::array<uint8_t, 256> s; uint8_t i = 0, j = 0;
};
// base^exp mod the protocol's fixed 768-bit prime (Montgomery form). Numbers are big-endian strings; the result has 96 bytes.
inline std::string mseModPow(const std::string &base, const std::string &exp) {
    constexpr int N = 24; using Num = std::array<uint32_t, N>; // little-endian limbs
    static const uint32_t be[N] = {0xFFFFFFFF, 0xFFFFFFFF, 0xC90FDAA2, 0x2168C234, 0xC4C6628B, 0x80DC1CD1, 0x29024E08, 0x8A67CC74, 0x020BBEA6, 0x3B139B22, 0x514A0879, 0x8E3404DD,
                                   0xEF9519B3, 0xCD3A431B, 0x302B0A6D, 0xF25F1437, 0x4FE1356D, 0x6D51C245, 0xE485B576, 0x625E7EC6, 0xF44C42E9, 0xA63A3621, 0x00000000, 0x00090563};
    Num p; for (int k = 0; k < N; k++) p[size_t(k)] = be[N - 1 - k];
    uint32_t inv = 1; for (int k = 0; k < 5; k++) inv *= 2 - p[0] * inv;
    const uint32_t n0 = 0 - inv;
    auto geq = [&](const Num &a) { for (size_t k = N; k-- > 0;) if (a[k] != p[k]) return a[k] > p[k]; return true; };
    auto sub = [&](Num &a) { uint64_t b = 0; for (size_t k = 0; k < N; k++) { uint64_t d = uint64_t(a[k]) - p[k] - b; a[k] = uint32_t(d); b = d >> 63; } };
    auto mul = [&](const Num &a, const Num &b) {
        uint32_t t[N + 2] = {};
        for (size_t x = 0; x < N; x++) {
            uint64_t c = 0; for (size_t y = 0; y < N; y++) { c += uint64_t(a[x]) * b[y] + t[y]; t[y] = uint32_t(c); c >>= 32; }
            c += t[N]; t[N] = uint32_t(c); t[N + 1] = uint32_t(c >> 32);
            uint32_t q = t[0] * n0; c = (uint64_t(q) * p[0] + t[0]) >> 32;
            for (size_t y = 1; y < N; y++) { c += uint64_t(q) * p[y] + t[y]; t[y - 1] = uint32_t(c); c >>= 32; }
            c += t[N]; t[N - 1] = uint32_t(c); t[N] = t[N + 1] + uint32_t(c >> 32);
        }
        Num r; for (size_t k = 0; k < N; k++) r[k] = t[k];
        if (t[N] || geq(r)) sub(r);
        return r;
    };
    Num rr{}; rr[0] = 1; // 2^(2*768) mod p by doubling
    for (int k = 0; k < 2 * 32 * N; k++) { uint32_t c = 0; for (auto &w : rr) { uint32_t n = w >> 31; w = w << 1 | c; c = n; } if (c || geq(rr)) sub(rr); }
    Num b{}; for (size_t k = 0; k < base.size() && k < 96; k++) b[k / 4] |= uint32_t(uint8_t(base[base.size() - 1 - k])) << (8 * (k % 4));
    if (geq(b)) sub(b);
    Num one{}; one[0] = 1; Num acc = mul(one, rr); b = mul(b, rr);
    for (unsigned char c : exp) for (int k = 7; k >= 0; k--) { acc = mul(acc, acc); if (c >> k & 1) acc = mul(acc, b); }
    acc = mul(acc, one); std::string o(96, 0); for (size_t k = 0; k < 96; k++) o[95 - k] = char(acc[k / 4] >> (8 * (k % 4)));
    return o;
}
class Mse {
public:
    enum State { Working, Done, Failed };
    std::string out;  // bytes to put on the wire as they are
    State state = Working;
    // hash: the torrent's info hash, which both sides must already know
    Mse(bool initiator, std::string hash, std::mt19937 &r) : init(initiator), skey(std::move(hash)), rng(r) {
        while (priv.size() < 20) priv += char(rng());
        out = mseModPow("\x02", priv) + pad();
    }
    // Consumes `raw`. Once Done, decrypted peer data is appended to `plain`.
    // `first` is what the initiator wants to say first (its BitTorrent handshake); it is taken when the keys are ready.
    void feed(std::string &raw, std::string &plain, std::string &first) {
        while (state == Working && (init ? stepOut(raw, first) : stepIn(raw, plain))) {}
        if (state == Done && !raw.empty()) { if (rc) rx->run(&raw[0], raw.size()); plain += raw; raw.clear(); }
    }
    std::string seal(std::string s) { if (rc) tx->run(&s[0], s.size()); return s; }
    bool encrypted() const { return state == Done && rc; }
private:
    bool init, rc = true; std::string skey, priv, S, mark; std::mt19937 &rng; int stage = 0; size_t want = 0; int choice = 0; std::unique_ptr<Rc4> tx, rx;
    std::string pad() { std::string s(rng() % 512, 0); for (auto &c : s) c = char(rng()); return s; }
    static std::string h(const std::string &s) { return sha1(s.data(), s.size()); }
    static int u16(const std::string &s, size_t p) { return uint8_t(s[p]) << 8 | uint8_t(s[p + 1]); }
    std::string who() const { std::string a = h("req2" + skey), b = h("req3" + S); for (size_t k = 0; k < 20; k++) a[k] = char(a[k] ^ b[k]); return a; }
    bool fail() { state = Failed; return false; }
    void keys(const std::string &raw) {
        S = mseModPow(raw.substr(0, 96), priv); std::string a = h("keyA" + S + skey), b = h("keyB" + S + skey);
        tx = std::make_unique<Rc4>(init ? a : b); rx = std::make_unique<Rc4>(init ? b : a);
    }
    bool sync(std::string &raw, size_t limit) { // skip the other side's random padding
        size_t p = raw.find(mark); if (p == std::string::npos) return raw.size() > limit ? fail() : false;
        raw.erase(0, p + mark.size()); stage++; return true;
    }
    std::string take(std::string &raw, size_t n) { std::string s = rx->run(raw.substr(0, n)); raw.erase(0, n); return s; }
    bool stepOut(std::string &raw, std::string &first) {
        if (stage == 0) {
            if (raw.size() < 96) return false;
            keys(raw); raw.erase(0, 96);
            std::string ia = first.substr(0, 65535); first.erase(0, ia.size());
            out += h("req1" + S) + who() + tx->run(std::string(8, 0) + std::string("\0\0\0\x03\0\0", 6) + char(ia.size() >> 8) + char(ia.size()) + ia); // offers plaintext or RC4, no padding
            mark = rx->run(std::string(8, 0)); stage = 1; return true;
        }
        if (stage == 1) return sync(raw, 512 + 8);
        if (stage == 2) {
            if (raw.size() < 6) return false;
            std::string s = take(raw, 6); choice = uint8_t(s[3]); want = size_t(u16(s, 4));
            if (s.compare(0, 3, std::string(3, 0)) || (choice != 1 && choice != 2) || want > 512) return fail();
            stage = 3; return true;
        }
        if (raw.size() < want) return false;
        take(raw, want); rc = choice == 2; state = Done; return false;
    }
    bool stepIn(std::string &raw, std::string &plain) {
        if (stage == 0) { if (raw.size() < 96) return false; keys(raw); raw.erase(0, 96); mark = h("req1" + S); stage = 1; return true; }
        if (stage == 1) return sync(raw, 512 + 20);
        if (stage == 2) {
            if (raw.size() < 34) return false;
            if (raw.compare(0, 20, who())) return fail();
            raw.erase(0, 20); std::string s = take(raw, 14); int offer = uint8_t(s[11]); want = size_t(u16(s, 12)) + 2;
            if (s.compare(0, 8, std::string(8, 0)) || !(offer & 3) || want > 514) return fail();
            choice = offer & 2 ? 2 : 1; stage = 3; return true;
        }
        if (stage == 3) { if (raw.size() < want) return false; std::string s = take(raw, want); want = size_t(u16(s, s.size() - 2)); stage = 4; return true; }
        if (raw.size() < want) return false;
        plain += take(raw, want); out += tx->run(std::string(8, 0) + std::string(3, 0) + char(choice) + std::string(2, 0)); rc = choice == 2; state = Done; return false;
    }
};
}
