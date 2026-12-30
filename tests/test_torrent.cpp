#include "../src/core/http.hpp"
#include "../src/torrent/bencode.hpp"
#include "../src/torrent/mse.hpp"
#include "../src/torrent/sha1.hpp"
#include "../src/torrent/torrent.hpp"
#include "../src/torrent/utp.hpp"
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <thread>
using namespace bt;
static int fails = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d %s\n", __LINE__, #x); fails++; } } while (0)
static std::string hex(const std::string &s) { std::string o; char b[3]; for (unsigned char c : s) { snprintf(b, 3, "%02x", c); o += b; } return o; }
struct Seeder { FILE *f; std::string hash, sum; int port; Seeder(const char *args) { std::string c = std::string("exec python3 -I tests/seeder.py ") + args; f = popen(c.c_str(), "r"); char h[64], s[64]; if (fscanf(f, "%63s %d %63s", h, &port, s) != 3) abort(); hash = h; sum = s; } };
int main(int argc, char **argv) {
    std::atomic<bool> cancel{false}; setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc > 1) { // live: magnet, seconds, optional output file
        http::init(); Magnet m; if (!parseMagnet(argv[1], m)) return 2;
        Request r; r.hash = m.hash; r.trackers = m.trackers; Config lc; if (argc > 4) lc.encryption = Config::Encryption(atoi(argv[4])); if (argc > 5) lc.utp = Config::Encryption(atoi(argv[5])); if (argc > 6) lc.tcp = atoi(argv[6]); lc.port = 0; if (argc > 7) { r.peers.push_back(argv[7]); lc.dht = false; } Session s(r, lc);
        std::thread([&] { std::this_thread::sleep_for(std::chrono::seconds(atoi(argv[2]))); cancel = true; }).detach();
        auto t0 = std::chrono::steady_clock::now(); auto el = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        if (!s.waitReady(cancel)) { auto x = s.stats(); printf("tcp ok %d, tcp failed %d, closed before handshake %d\n", x.tcpOk, x.tcpFail, x.closedEarly); printf("no metadata; known %d connected %d %s\n", x.known, x.connected, x.error.c_str()); return 1; }
        printf("metadata after %.1fs: %s, %.1f MB\n", el(), s.fileName().c_str(), double(s.size()) / 1e6);
        FILE *o = argc > 3 ? fopen(argv[3], "wb") : nullptr; std::vector<char> b(65536); int64_t off = 0, n;
        n = s.read(s.size() - 1000, b.data(), 1000, cancel); printf("tail read %lld after %.1fs\n", (long long)n, el());
        while (off < (40 << 20) && (n = s.read(off, b.data(), b.size(), cancel)) > 0) { if (!off) printf("first byte after %.1fs\n", el()); if (o) fwrite(b.data(), 1, size_t(n), o); off += n; }
        auto x = s.stats(); printf("tcp ok %d, tcp failed %d, closed before handshake %d\n", x.tcpOk, x.tcpFail, x.closedEarly); printf("uTP ok %d, uTP failed %d\n", x.utpOk, x.utpFail); printf("peers now: %d encrypted, %d uTP\n", x.encrypted, x.utp); printf("read %.1f MB in %.1fs, %d peers, %d unchoked, %d known, uploaded %.1f MB\n", double(off) / 1e6, el(), x.connected, x.unchoked, x.known, double(x.uploaded) / 1e6);
        if (o) fclose(o);
        return off > 0 ? 0 : 1;
    }
    CHECK(hex(sha1("abc", 3)) == "a9993e364706816aba3e25717850c26c9cd0d89d"); CHECK(hex(sha1(std::string(1000000, 'a').data(), 1000000)) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
    for (auto bad : {"", "i", "ie", "i1", "5:ab", "l", "d1:a", "di1ei2ee", "99999999999999999999:a"}) { Ben v; size_t p = 0; CHECK(!bdecode(bad, p, v)); }
    Magnet m; CHECK(parseMagnet("magnet:?xt=urn:btih:ABCDEF0123456789ABCDEF0123456789ABCDEF01&tr=udp%3A%2F%2Fx%3A1&dn=a+b", m) && m.trackers[0] == "udp://x:1" && m.name == "a b");
    Magnet m2; CHECK(parseMagnet("magnet:?xt=urn:btih:VPG66AJDIVTYTK6N54ASGRLHRGV433YB", m2) && m2.hash == m.hash);
    CHECK(!parseMagnet("magnet:?xt=urn:btih:zz", m2));

    Seeder a(""), b("--fast"), c("--corrupt");
    auto req = [&](std::initializer_list<int> ports) { Request r; r.hash = fromHex(a.hash); for (int p : ports) r.peers.push_back("127.0.0.1:" + std::to_string(p)); return r; };
    Config cf; cf.dht = cf.remember = false; cf.port = 0; cf.cacheBytes = 1 << 20; // far smaller than the file
    auto whole = [&](Session &s) { auto t0 = std::chrono::steady_clock::now(); std::string out, buf(50000, 0); int64_t n; while ((n = s.read(int64_t(out.size()), &buf[0], buf.size(), cancel)) > 0) out.append(buf, 0, size_t(n)); printf("read %zu bytes in %.1fs\n", out.size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()); return hex(sha1(out.data(), out.size())); };
    { Session s(req({a.port}), cf); CHECK(s.waitReady(cancel)); CHECK(s.fileName() == "t/v/film.mkv" && s.size() == 9000001 && s.files().size() == 2);
      char x[10]; CHECK(s.read(9000000, x, 10, cancel) == 1); CHECK(s.read(9000001, x, 10, cancel) == 0); CHECK(whole(s) == a.sum); }
    { auto r = req({b.port, c.port}); Session s(r, cf); CHECK(s.waitReady(cancel)); CHECK(whole(s) == a.sum); } // survives a corrupt peer
    { // the handshake alone, delivered one byte at a time, in both roles
        std::mt19937 g(5); for (int round = 0; round < 40; round++) {
            std::string key(20, 'k'), ra, rb, pa, pb, hi = "hello from a", none; Mse A(true, key, g), B(false, round == 39 ? std::string(20, 'x') : key, g);
            for (int i = 0; i < 6000 && (!A.out.empty() || !B.out.empty()); i++) { if (!A.out.empty()) { rb += A.out[0]; A.out.erase(0, 1); } if (!B.out.empty()) { ra += B.out[0]; B.out.erase(0, 1); } B.feed(rb, pb, none); A.feed(ra, pa, hi); }
            if (round == 39) { CHECK(B.state == Mse::Failed); break; } // wrong torrent
            CHECK(A.encrypted() && B.encrypted() && pb == "hello from a"); rb = A.seal("more"); ra = B.seal("reply"); CHECK(rb != "more"); B.feed(rb, pb, none); A.feed(ra, pa, hi); CHECK(pb == "hello from amore" && pa == "reply");
        }
    }
    for (double loss : {0.0, 0.02, 0.10}) { // uTP alone over a simulated line: 30 ms each way, jitter, reordering, loss, wrapping sequence numbers
        std::mt19937 g(9); auto rnd = [&] { return double(g() % 100000) / 100000; }; using Line = std::multimap<double, std::string>; Line ab, ba; double t = 4290; // the 32-bit clock wraps at 4294.97 s
        auto tx = [&](Line &l) { return Utp::Send([&](const std::string &p) { if (rnd() >= loss) l.emplace(t + .03 + rnd() * .004, p); return true; }); };
        Utp A(65535); std::unique_ptr<Utp> B; std::string sa, sb, ra, rb; for (int i = 0; i < 1500000; i++) sa += char(g()); for (int i = 0; i < 400000; i++) sb += char(g());
        size_t pa = 0, pb = 0; double t0 = t;
        for (; t < t0 + 400 && (rb.size() < sa.size() || ra.size() < sb.size()) && A.state != Utp::Closed; t += .002) {
            while (!ab.empty() && ab.begin()->first <= t) { auto p = ab.begin()->second; ab.erase(ab.begin()); if (!B && Utp::type(p) == Utp::Syn) B = std::make_unique<Utp>(p, 65000); else if (B) B->packet(p, t); }
            while (!ba.empty() && ba.begin()->first <= t) { auto p = ba.begin()->second; ba.erase(ba.begin()); A.packet(p, t); }
            if (A.state == Utp::Connected) pa += A.write(&sa[pa], sa.size() - pa);
            A.tick(t, tx(ab)); ra += A.in; A.in.clear();
            if (B) { pb += B->write(&sb[pb], sb.size() - pb); B->tick(t, tx(ba)); rb += B->in; B->in.clear(); }
        }
        CHECK(rb == sa && ra == sb); printf("uTP line with %.0f%% loss: 1.9 MB in %.1f simulated seconds\n", loss * 100, t - t0);
        if (B) { A.close(t, [&](const std::string &p) { B->packet(p, t); return true; }); CHECK(A.state == Utp::Closed); if (!loss) CHECK(B->eof); }
        Utp C(7); std::string junk; for (int i = 0; i < 20000; i++) { junk.assign(20 + g() % 60, 0); for (auto &c : junk) c = char(g()); junk[0] = char((g() % 5) << 4 | 1); junk[1] = char(g() % 3); C.packet(junk, t); if (C.state == Utp::Closed) C = Utp(7); C.tick(t += .01, [](const std::string &) { return true; }); } // hostile packets
    }
    { Seeder u("--utp"), ul("--utp --lossy"), ue("--utp --encrypted"); // reached through the TCP-then-uTP fallback
      for (auto *x : {&u, &ul}) { Session s(req({x->port}), cf); CHECK(s.waitReady(cancel)); CHECK(whole(s) == a.sum); CHECK(s.stats().utp == 1); }
      { Session s(req({ue.port}), cf); CHECK(s.waitReady(cancel)); CHECK(s.stats().utp == 1 && s.stats().encrypted == 1); }
      { Config k = cf; k.utp = Config::Never; Session s(req({u.port}), k); std::this_thread::sleep_for(std::chrono::seconds(2)); CHECK(!s.stats().connected); } }
    Seeder e("--encrypted"), n("--negotiate-plain");
    for (auto mode : {Config::First, Config::Fallback}) for (int port : {a.port, e.port, n.port}) { // every seeder must work whichever mode is tried first
        Config k = cf; k.cacheBytes = 16 << 20; k.encryption = mode; Session s(req({port}), k); std::atomic<bool> late{false}; bool up = false;
        for (int i = 0; i < 80 && !up; i++) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); up = s.stats().metadata; }
        CHECK(up); if (up) CHECK(s.stats().encrypted == (port != a.port)); std::vector<char> b(300000); size_t got = 0; if (up) { int64_t x; while (got < b.size() && (x = s.read(int64_t(got), &b[got], b.size() - got, late)) > 0) got += size_t(x); } CHECK(got == b.size());
    }
    { Config k = cf; k.encryption = Config::Never; Session s(req({e.port}), k); std::this_thread::sleep_for(std::chrono::seconds(2)); CHECK(!s.stats().connected); }
    { // leeching from another Foyerlight session exercises the upload side
        Config big = cf; big.cacheBytes = 64 << 20; big.uploadLimit = 50 << 20; big.port = uint16_t(40000 + getpid() % 20000); Session s(req({a.port}), big); CHECK(s.waitReady(cancel)); CHECK(whole(s) == a.sum);
        auto r = req({big.port}); r.fileIdx = 1; Config lc = cf; lc.encryption = Config::First; Session l(r, lc); std::this_thread::sleep_for(std::chrono::seconds(2)); CHECK(l.stats().connected == 1); CHECK(l.stats().encrypted == 1); CHECK(!l.stats().metadata); lc.tcp = false; Session v(r, lc); std::this_thread::sleep_for(std::chrono::seconds(2)); CHECK(v.stats().connected == 1 && v.stats().utp == 1 && v.stats().encrypted == 1); } // the same port answers uTP
    waitForSessions(3000); { Config k = cf; k.remember = true; Session s(req({}), k); CHECK(s.stats().metadata); CHECK(whole(s) == a.sum); } // file list and peers are known from the sessions above
    { Request r = req({}); r.hash = "short"; Session s(r, cf); CHECK(!s.waitReady(cancel) && s.stats().failed); }
    waitForSessions(3000);
    printf(fails ? "%d FAILED\n" : "torrent tests passed\n", fails); fflush(stdout);
    if (system("pkill -P $PPID -f tests/seeder.py")) {}
    return fails != 0;
}
