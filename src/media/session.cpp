#include "session.hpp"
#include "../core/http.hpp"
#include "archive.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
namespace media {
bool zipPieces(Volumes &, Entry &); bool tarPieces(Volumes &, Entry &);
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
struct Session::Impl {
    stremio::Stream s; std::vector<std::string> servers; size_t cache; std::shared_ptr<Blocks> blocks; std::shared_ptr<Volumes> vols; std::unique_ptr<Unpacker> unpack;
    Flag gone{false}; std::vector<Piece> pieces; int64_t size = 0, unpacked = 0, lastAhead = -1, jumpAt = 0, nextAt = 0; std::string name; bool news = false; int holes = 0;
    std::shared_ptr<Blocks> shown; // the same as blocks, guarded by m for other threads
    void show() { std::lock_guard<std::mutex> g(m); shown = blocks; if (gone) blocks->stop(); }
    std::mutex opening; std::mutex m; Status st; double at = now(); int64_t seen = 0;
    void step(const std::string &t) { std::lock_guard<std::mutex> g(m); st.step = t; }
    bool fail(std::string e) { std::string b = blocks ? blocks->failure() : ""; if (e.empty()) e = b.empty() ? "The stream could not be read" : b; std::lock_guard<std::mutex> g(m); st.failed = true; st.error = e; fprintf(stderr, "stream: %s\n", e.c_str()); return false; }
    bool nzb(const Flag &cancel, std::vector<int> &order, Wish &w) {
        news = true; std::vector<NewsServer> l; for (auto &u : servers) { NewsServer n; if (parseNewsServer(u, n)) l.push_back(n); }
        if (l.empty()) return fail("Usenet streams need a news server. Add yours in Settings.");
        step("Getting the Usenet index"); auto r = http::get(s.url, 60, 96u << 20, &cancel); if (cancel) return false;
        if (!r.ok()) return fail(r.status ? "The NZB file could not be downloaded, error " + std::to_string(r.status) : "The NZB file could not be downloaded: " + r.error);
        std::vector<NzbFile> all, f; if (!parseNzb(r.body, all)) return fail("The NZB file is not valid");
        for (auto &x : all) { std::string n = x.name; for (auto &c : n) c = char(tolower((unsigned char)c)); auto ends = [&](const char *e) { size_t k = strlen(e); return n.size() >= k && n.compare(n.size() - k, k, e) == 0; }; bool junk = false; for (auto e : {".par2", ".nfo", ".sfv", ".nzb", ".srr", ".srs", ".txt", ".jpg", ".png", ".url"}) junk |= ends(e); if (!junk) f.push_back(x); }
        if (f.empty()) return fail("There is no video in this NZB file");
        int64_t total = 0, big = 0; for (auto &x : f) { total += x.bytes; big = std::max(big, x.bytes); }
        // A video posted as it is, then a set of archive parts, then files with meaningless names.
        std::vector<Entry> e; for (auto &x : f) { Entry y; y.name = x.name; y.size = x.bytes; e.push_back(y); }
        int c = choose(e, w), asked = -1; for (auto &p : w.must) for (size_t i = 0; i < e.size() && asked < 0; i++) if (isVideo(e[i].name) && matches(e[i].name, p)) asked = int(i);
        if (asked >= 0) order = {asked}; else if (c >= 0 && isVideo(e[size_t(c)].name) && (e[size_t(c)].size * 2 > total || (w.idx == c))) order = {c};
        else {
            std::map<std::string, std::pair<int64_t, std::vector<int>>> sets; for (size_t i = 0; i < f.size(); i++) { std::string b = volumeBase(f[i].name); if (!b.empty()) { sets[b].first += f[i].bytes; sets[b].second.push_back(int(i)); } }
            auto best = std::max_element(sets.begin(), sets.end(), [](auto &a, auto &b) { return a.second.first < b.second.first; });
            if (best != sets.end() && best->second.first * 3 > total) { order = best->second.second; std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return volumeKey(f[size_t(a)].name) < volumeKey(f[size_t(b)].name); }); }
            else for (size_t i = 0; i < f.size(); i++) if (f[i].bytes * 2 > big || (f[i].bytes * 50 > big && i + 1 == f.size())) order.push_back(int(i));
        }
        std::vector<NzbFile> use; for (int i : order) use.push_back(f[size_t(i)]); order.clear(); for (size_t i = 0; i < use.size(); i++) order.push_back(int(i));
        step("Connecting to the news server"); blocks = newsBlocks(std::move(use), std::move(l), cache); show(); return true;
    }
    bool open(const Flag &cancel) {
        if (s.kind == stremio::Stream::Url) { // a plain link, read over a few connections at once
            step("Opening the stream"); blocks = httpBlocks({{s.url, -1}}, s.headers, cache, true); blocks->start(4); show();
            char h[512]; int64_t r = blocks->some(0, 0, h, sizeof h, cancel); if (cancel || gone) return false;
            std::string t(h, size_t(std::max<int64_t>(r, 0))); size_t b = t.find_first_not_of("\xEF\xBB\xBF \r\n\t"); size = blocks->knownSize(0);
            if (r <= 0 || size < (4 << 20) || b == std::string::npos || t[b] == '#' || t[b] == '<' || t[b] == '{' || t[b] == '[') { blocks->stop(); return fail(r <= 0 ? "" : "This stream is not a plain video file"); } // playlists, pages and hosts without ranges are for FFmpeg
            pieces.push_back({0, 0, 0, size}); name = blocks->name(0); return done();
        }
        std::vector<int> order; Wish w; w.idx = s.fileIdx; w.must = s.mustInclude; w.filename = s.filename;
        if (s.kind == stremio::Stream::Usenet) { if (!nzb(cancel, order, w)) return false; }
        else {
            std::vector<Part> p; for (auto &x : s.parts) p.push_back({x.first, x.second}); if (p.empty()) return fail("This stream has no archive address");
            for (auto &x : p) if (x.url.compare(0, 4, "http")) return fail("Only http and https archive addresses are supported");
            step("Opening the archive"); blocks = httpBlocks(p, s.headers, cache); blocks->start(p.size() > 1 ? 4 : 3); show(); for (size_t i = 0; i < p.size(); i++) order.push_back(int(i));
            std::string base = volumeBase(blocks->name(0)); bool same = !base.empty(); for (int i : order) same &= volumeBase(blocks->name(i)) == base; // only re-sort when the names clearly belong together
            if (same) std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return volumeKey(blocks->name(a)) < volumeKey(blocks->name(b)); });
        }
        vols = std::make_shared<Volumes>(blocks, order, gone); // `gone` is set when this session is dropped
        std::string head(512, 0); int64_t r = vols->readVol(0, 0, &head[0], 512); if (cancel || gone) return false; if (r <= 0) { if (news && blocks->failure().empty()) return fail("The start of this file is no longer on your news server"); return fail(""); } head.resize(size_t(r));
        Kind k = sniff(head); std::vector<Entry> l; std::string err; int c = -1;
        if (k == Kind::Rar) { if (!readRar(*vols, w, l, c, err, [this](const std::string &t) { step(t); })) return fail(err); }
        else if (k == Kind::Zip) { if (!readZip(*vols, l, err)) return fail(err); c = choose(l, w); }
        else if (k == Kind::Tar) { if (!readTar(*vols, l, err)) return fail(err); c = choose(l, w); }
        else if (k == Kind::None) {
            if (!news) return fail("This is not an archive Foyerlight can read");
            int64_t t = vols->total(); if (t <= 0) return fail(""); name = blocks->name(order[0]); size = t; int64_t f = 0; for (int i : vols->order) { int64_t z = blocks->knownSize(i); pieces.push_back({f, i, 0, z}); f += z; }
            return done();
        }
        if (k != Kind::Other) {
            if (c < 0) return fail("There is no video in this archive");
            Entry &e = l[size_t(c)]; if (e.locked) return fail("This archive needs a password");
            if (e.plain) { if (k == Kind::Zip && !zipPieces(*vols, e)) return fail("The ZIP archive is damaged"); if (k == Kind::Tar && !tarPieces(*vols, e)) return fail("The TAR archive is damaged"); name = e.name; size = e.size; pieces = e.pieces; return done(); }
        }
        step("Unpacking the archive"); unpack = std::make_unique<Unpacker>(vols); if (!unpack->open(w, err)) return fail(err);
        name = unpack->name; size = unpack->size; return done();
    }
    bool done() { fprintf(stderr, "stream: %d part(s), %s, %lld MB\n", vols ? vols->count() : 1, unpack ? "compressed" : "read in place", (long long)(size >> 20)); std::lock_guard<std::mutex> g(m); st.ready = true; st.step = "Buffering"; return true; }
    void plan(size_t i, int64_t off) { // tell the workers what comes next
        if (off != nextAt) jumpAt = off;
        if (lastAhead >= 0 && off >= lastAhead && off < lastAhead + (1 << 20)) return;
        lastAhead = off; std::vector<Id> next; int64_t room = int64_t(blocks->aheadBytes());
        if (blocks->live() && !news) room = std::min(room, (2 << 20) + 2 * (off - jumpAt)); // right after a jump, what is needed now must not share the line with much else
        for (; i < pieces.size() && room > 0 && next.size() < 400; i++) { auto &p = pieces[i]; int64_t bs = blocks->blockSize(p.vol), a = p.off + std::max<int64_t>(0, off - p.at), e = p.off + p.len; for (int64_t b = a / bs; b * bs < e && room > 0 && next.size() < 400; b++) { next.push_back({p.vol, int(b)}); room -= bs; } }
        blocks->ahead(next);
    }
    int64_t read(int64_t off, void *buf, size_t n, const Flag &cancel) {
        if (off >= size || !n) return 0;
        if (unpack) { if (off != unpacked) return -1; int64_t r = unpack->read(buf, n); if (r > 0) unpacked += r; else if (r < 0 && !cancel) fail("The archive could not be unpacked: " + unpack->error); return r; }
        size_t i = size_t(std::upper_bound(pieces.begin(), pieces.end(), off, [](int64_t o, const Piece &p) { return o < p.at; }) - pieces.begin()) - 1; auto &p = pieces[i]; int64_t in = off - p.at; if (in >= p.len) return 0;
        plan(i, off); n = size_t(std::min<int64_t>(int64_t(n), p.len - in));
        if (blocks->live()) { int64_t r = blocks->some(p.vol, p.off + in, buf, n, cancel); if (r > 0) nextAt = off + r; else if (!cancel && !gone) { fail(r ? "" : "The host sent less than it promised"); r = -1; } return r; }
        auto b = blocks->at(p.vol, p.off + in, cancel);
        if (b) { holes = 0; size_t skip = size_t(p.off + in - b->at); n = std::min(n, b->data.size() - skip); memcpy(buf, b->data.data() + skip, n); return int64_t(n); }
        if (cancel || gone) return -1;
        if (!news || !blocks->failure().empty()) { fail(""); return -1; }
        int64_t bs = blocks->blockSize(p.vol), rest = bs - (p.off + in) % bs; n = size_t(std::min<int64_t>(int64_t(n), rest)); // a part is gone from Usenet: leave a gap, players cope with a short one
        if (lastHole != std::make_pair(p.vol, (p.off + in) / bs)) { lastHole = {p.vol, (p.off + in) / bs}; if (++holes > 12) { fail("Too much of this file is missing on your news server"); return -1; } }
        memset(buf, 0, n); return int64_t(n);
    }
    std::pair<int, int64_t> lastHole{-1, -1};
};
Session::Session(const stremio::Stream &s, const std::vector<std::string> &n, size_t c) : d(std::make_unique<Impl>()) { d->s = s; d->servers = s.servers; d->servers.insert(d->servers.end(), n.begin(), n.end()); d->cache = c; d->st.step = "Opening the stream"; }
Session::~Session() { abort(); }
void Session::abort() { std::lock_guard<std::mutex> g(d->m); d->gone = true; if (d->shown) d->shown->stop(); }
bool Session::open(const std::atomic<bool> &c) { std::lock_guard<std::mutex> o(d->opening); { std::lock_guard<std::mutex> g(d->m); if (d->st.ready || d->st.failed) return d->st.ready; } return d->open(c); } // may already be open, or on its way on another thread
int64_t Session::size() const { return d->size; }
bool Session::seekable() const { return !d->unpack; }
std::string Session::name() const { return d->name; }
int64_t Session::read(int64_t o, void *b, size_t n, const std::atomic<bool> &c) { return d->read(o, b, n, c); }
Status Session::status() {
    std::lock_guard<std::mutex> g(d->m); double t = now();
    if (t - d->at > 1) { auto b = d->shown; if (b) { int64_t r = b->received; d->st.rate += (double(r - d->seen) / (t - d->at) - d->st.rate) * .6; d->seen = r; d->st.missing = b->missing; } d->at = t; }
    return d->st;
}
}
