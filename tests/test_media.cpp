// usage: test_media STREAM_JSON EXPECTED_FILE|- [NEWS_SERVER] ; reads the stream whole and at random places, and compares. "-": it must fail, and says why.
#include "../src/core/http.hpp"
#include "../src/core/threads.hpp"
#include "../src/media/archive.hpp"
#include "../src/media/session.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
int main(int argc, char **argv) {
    http::init(); int rc = 0; auto t0 = std::chrono::steady_clock::now(); auto el = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    if (argc < 3) { // names, patterns and hostile input
        using namespace media; auto ck = [&](bool b, const char *w) { if (!b) { printf("FAIL %s\n", w); rc = 1; } };
        ck(volumeKey("A.rar") < volumeKey("a.r00") && volumeKey("a.r00") < volumeKey("a.r01") && volumeKey("a.r99") < volumeKey("a.s00") && volumeKey("a.part2.rar") < volumeKey("a.part10.rar") && volumeKey("a.7z.002") < volumeKey("a.7z.010") && volumeKey("a.z01") < volumeKey("a.zip"), "volume order");
        ck(volumeBase("X.part01.rar") == "x" && volumeBase("x.r05") == "x" && volumeBase("x.7z.001") == "x" && volumeBase("x.mkv").empty() && volumeBase("x.mkv.001") == "x.mkv", "volume names");
        ck(matches("a/B.MKV", "/.mkv$|.mp4$/i") && !matches("a/b.txt", "/.mkv$|.mp4$/i") && matches("Show.S01E02.mkv", "s01e02") && !matches("x", "/((/"), "patterns");
        NewsServer n; ck(parseNewsServer("nntps://me%40x.y:p%3Aw@news.a.b:563/20", n) && n.user == "me@x.y" && n.pass == "p:w" && n.host == "news.a.b" && n.connections == 20 && n.tls, "server address"); ck(!parseNewsServer("nntp://a%0d%0aQUIT:b@c", n) && !parseNewsServer("http://x", n), "bad server address");
        std::mt19937 g(3); std::vector<NzbFile> f; for (int i = 0; i < 20000; i++) { std::string s; static const char *w[] = {"<file subject=\"", "<segment", "number=\"", "\">", "</segment>", "</file>", "9", "a", "<", "&quot;", "=ybegin ", "=ypart begin=", "size=", "\r\n", "=yend", "="}; for (unsigned k = g() % 30; k--;) s += w[g() % 16]; parseNzb(s, f); Block b; int64_t z; std::string nm; decodeYenc(s, b, z, nm); }
        struct Mem : Blocks { std::string d; Mem(std::string x) : Blocks(1 << 26), d(std::move(x)) {} int volumes() const override { return 2; } std::string name(int) const override { return "x"; } int64_t blockSize(int) override { return 4096; } int64_t knownSize(int) override { return int64_t(d.size()); } Result fetch(int, Id i, Block &o) override { o.at = i.idx * 4096; if (size_t(o.at) < d.size()) o.data = d.substr(size_t(o.at), 4096); return Ok; } };
        Flag no{false};
        for (auto name : {"r4.part01.rar", "r5.part01.rar", "stored.zip", "a.tar", "packed.zip", "a.7z"}) { std::ifstream in(std::string(argc > 1 ? argv[1] : ".") + "/" + name, std::ios::binary); std::string good{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()}; ck(!good.empty(), name); if (good.size() > 60000 && good.compare(0, 2, "PK")) good.resize(60000);
            for (int i = 0; i < 250; i++) { std::string bad = good; if (bad.size() > 400) for (unsigned k = 1 + g() % 8; k--;) { size_t span = g() % 2 ? 300 : bad.size(); size_t at = g() % span; if (!bad.compare(0, 2, "PK") && g() % 2) at = bad.size() - 1 - g() % 300; bad[at] = char(g()); } if (g() % 4 == 0) bad.resize(g() % bad.size());
                auto m = std::make_shared<Mem>(bad); m->start(1); auto v = std::make_shared<Volumes>(m, std::vector<int>{0, 1}, no); std::vector<Entry> l; int c; std::string e; std::string h = bad.substr(0, 512);
                if (sniff(h) == Kind::Rar) readRar(*v, Wish(), l, c, e, [](const std::string &) {}); else if (sniff(h) == Kind::Zip) readZip(*v, l, e); else if (sniff(h) == Kind::Tar) readTar(*v, l, e);
                if (i < 60) { Unpacker u(v); std::string b(5000, 0); if (u.open(Wish(), e)) for (int k = 0; k < 40 && u.read(&b[0], b.size()) > 0; k++) {} }
                m->stop(); if (i % 50 == 0) work::reap(); } }
        work::wait(3000); printf(rc ? "parser tests FAILED\n" : "parser tests passed\n"); return rc;
    }
    json::Value v; if (!json::parse(argv[1], v)) return 2; auto s = stremio::parseStream(v, "test"); std::vector<std::string> servers; if (argc > 3) servers.push_back(argv[3]);
    std::atomic<bool> cancel{false}; media::Session m(s, servers, 24u << 20); bool want = strcmp(argv[2], "-") != 0;
    if (!m.open(cancel)) { auto st = m.status(); m.abort(); work::wait(3000); printf("%s: %s (%.1fs)\n", want ? "FAIL did not open" : "refused as it should", st.error.c_str(), el()); return want; }
    auto same = [](const char *a, const char *g, size_t n) { if (!getenv("GAPS")) return !memcmp(a, g, n); for (size_t i = 0; i < n; i++) if (a[i] != g[i] && a[i]) return false; return true; }; // only zeros may differ
    double opened = el(); std::vector<char> b(200000); std::string got; int64_t n;
    if (!want) { while ((n = m.read(int64_t(got.size()), b.data(), b.size(), cancel)) > 0) got.append(b.data(), size_t(n)); auto st = m.status(); m.abort(); work::wait(3000); printf("%s: %s\n", n < 0 ? "stopped as it should" : "FAIL no error", st.error.c_str()); return n >= 0; }
    std::ifstream f(argv[2], std::ios::binary); std::string good{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()}; if (m.size() != int64_t(good.size())) { printf("FAIL size %lld\n", (long long)m.size()); rc = 1; }
    if (m.seekable()) { std::mt19937 g(1); for (int i = 0; i < 60 && !rc; i++) { int64_t o = int64_t(g() % good.size()); size_t k = 1 + g() % 90000, h = 0; while (h < k && (n = m.read(o + int64_t(h), b.data() + h, k - h, cancel)) > 0) h += size_t(n); if (h != std::min(k, good.size() - size_t(o)) || !same(b.data(), good.data() + o, h)) { printf("FAIL random read at %lld\n", (long long)o); rc = 1; } } }
    double rnd = el(); while (!rc && (n = m.read(int64_t(got.size()), b.data(), b.size(), cancel)) > 0) got.append(b.data(), size_t(n));
    if (!rc && got != good) { size_t d = 0, z = 0; if (got.size() == good.size()) for (size_t i = 0; i < got.size(); i++) if (got[i] != good[i]) { d++; z += !got[i]; } if (getenv("GAPS") && d && d == z) printf("(%zu KB of gaps) ", d >> 10); else { printf("FAIL content, %zu of %zu bytes, %zu differ: %s\n", got.size(), good.size(), d, m.status().error.c_str()); rc = 1; } }
    m.abort(); work::wait(3000); if (!rc) printf("ok %s, %s, opened %.2fs, seeks %.2fs, all %.2fs\n", m.name().c_str(), m.seekable() ? "seekable" : "front to back", opened, rnd - opened, el()); return rc;
}
