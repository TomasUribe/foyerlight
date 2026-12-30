#include "blocks.hpp"
#include "../core/http.hpp"
#include "../core/threads.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
namespace media {
static auto in_(int ms) { return std::chrono::system_clock::now() + std::chrono::milliseconds(ms); }
void Blocks::start(int n) { alive = n; auto self = shared_from_this(); for (int i = 0; i < n; i++) work::spawn([self, i] { self->run(i); self->leave(i); }); }
void Blocks::fail(const std::string &w, bool fatal) { std::lock_guard<std::mutex> g(m); if (why.empty() || fatal) why = w; if (fatal) dead = true; cv.notify_all(); }
std::string Blocks::failure() { std::lock_guard<std::mutex> g(m); return why; }
void Blocks::run(int w) {
    std::unique_lock<std::mutex> l(m);
    while (!stopping && !dead) {
        Id id{-1, 0}; auto want = [&](Id i) { return !cache.count(i) && !inflight.count(i) && !bad.count(i); };
        while (!urgent.empty() && id.vol < 0) { if (want(urgent.front())) id = urgent.front(); urgent.pop_front(); }
        for (size_t i = 0; i < next.size() && id.vol < 0; i++) if (want(next[i])) id = next[i];
        if (id.vol < 0) { cv.wait_until(l, in_(200)); continue; }
        inflight.insert(id); l.unlock();
        auto b = std::make_shared<Block>(); Result r = Bad;
        try { r = fetch(w, id, *b); } catch (const std::exception &e) { fprintf(stderr, "stream worker: %s\n", e.what()); }
        l.lock(); inflight.erase(id); partial.erase(id);
        if (r == Ok) {
            total += b->data.size(); cache[id] = {b, ++clock};
            while (total > limit) { // drop what was used longest ago, but not what is about to be needed
                auto old = cache.end(); for (auto i = cache.begin(); i != cache.end(); ++i) if (!(i->first.vol == id.vol && i->first.idx == id.idx) && !nextSet.count(i->first) && (old == cache.end() || i->second.used < old->second.used)) old = i;
                if (old == cache.end()) break;
                total -= old->second.b->data.size(); cache.erase(old);
            }
        } else if (r == Bad) { if (!stopping) bad.insert(id); }
        else { urgent.push_front(id); if (--alive == 0) dead = true; cv.notify_all(); return; }
        cv.notify_all();
    }
}
BlockP Blocks::get(Id id, const Flag &cancel) {
    std::unique_lock<std::mutex> l(m); bool asked = false;
    while (!cancel && !stopping) {
        auto i = cache.find(id); if (i != cache.end()) { i->second.used = ++clock; return i->second.b; }
        if (dead || bad.count(id)) return nullptr;
        if (!inflight.count(id) && (!asked || std::none_of(urgent.begin(), urgent.end(), [&](Id u) { return u.vol == id.vol && u.idx == id.idx; }))) { urgent.push_back(id); asked = true; cv.notify_all(); }
        cv.wait_until(l, in_(100));
    }
    return nullptr;
}
size_t Blocks::arrived(Id id, const char *d, size_t n) { std::lock_guard<std::mutex> g(m); auto &p = partial[id]; if (p.capacity() < 4096) p.reserve(size_t(blockSize(id.vol))); p.append(d, n); cv.notify_all(); return p.size(); }
int64_t Blocks::some(int v, int64_t off, void *buf, size_t n, const Flag &cancel) {
    int64_t bs = blockSize(v); Id id{v, int(off / bs)}; size_t in = size_t(off % bs); std::unique_lock<std::mutex> l(m);
    while (!cancel && !stopping) {
        const std::string *d = nullptr; bool whole = false; auto c = cache.find(id); if (c != cache.end()) { c->second.used = ++clock; d = &c->second.b->data; whole = true; } else { auto p = partial.find(id); if (p != partial.end()) d = &p->second; }
        if (d && d->size() > in) { n = std::min(n, d->size() - in); memcpy(buf, d->data() + in, n); return int64_t(n); }
        if (whole) return 0;
        if (dead || bad.count(id)) return -1;
        if (!inflight.count(id) && std::none_of(urgent.begin(), urgent.end(), [&](Id u) { return u.vol == id.vol && u.idx == id.idx; })) { urgent.push_front(id); cv.notify_all(); }
        cv.wait_until(l, in_(100));
    }
    return -1;
}
void Blocks::ahead(const std::vector<Id> &ids) { std::lock_guard<std::mutex> g(m); next = ids; nextSet = std::set<Id>(ids.begin(), ids.end()); cv.notify_all(); }
BlockP Blocks::at(int v, int64_t off, const Flag &cancel) {
    if (knownSize(v) < 0 && off > 0 && !get({v, 0}, cancel)) return nullptr;
    int idx = int(off / blockSize(v));
    for (int tries = 0; tries < 6; tries++) { // block sizes are a good guess for Usenet posts, so check and correct
        int64_t s = knownSize(v); if (s >= 0 && off >= s) return nullptr;
        auto b = get({v, idx}, cancel); if (!b) return nullptr;
        if (off < b->at) idx--; else if (off >= b->at + int64_t(b->data.size())) { if (b->data.empty()) return nullptr; idx++; } else return b;
        if (idx < 0) return nullptr;
    }
    return nullptr;
}
int64_t Blocks::size(int v, const Flag &cancel) { if (knownSize(v) < 0) get({v, 0}, cancel); return knownSize(v); }
int64_t Blocks::read(int v, int64_t off, void *buf, size_t n, const Flag &cancel) {
    size_t got = 0;
    while (got < n) {
        auto b = at(v, off + int64_t(got), cancel);
        if (!b) { int64_t s = knownSize(v); if (s >= 0 && off + int64_t(got) >= s) break; return got ? int64_t(got) : -1; }
        size_t skip = size_t(off + int64_t(got) - b->at), k = std::min(n - got, b->data.size() - skip); memcpy(static_cast<char *>(buf) + got, b->data.data() + skip, k); got += k;
    }
    return int64_t(got);
}
// ---- plain web links
struct HttpBlocks : Blocks {
    static constexpr int64_t BS = 1 << 20;
    std::vector<Part> parts; std::vector<std::pair<std::string, std::string>> headers; std::vector<std::unique_ptr<http::Ranger>> lines; std::vector<std::atomic<int64_t>> sizes; bool direct;
    std::mutex um; std::vector<std::string> real; std::atomic<int> good{0}; // real: where the addon's address redirects to, so it is asked only once
    HttpBlocks(std::vector<Part> p, std::vector<std::pair<std::string, std::string>> h, size_t c, bool one) : Blocks(c), parts(std::move(p)), headers(std::move(h)), lines(16), sizes(parts.size()), direct(one), real(parts.size()) { for (auto &s : sizes) s = -1; }
    int volumes() const override { return int(parts.size()); }
    std::string name(int v) const override { std::string u = parts[size_t(v)].url; u = u.substr(0, u.find_first_of("?#")); return http::unescape(u.substr(u.rfind('/') + 1)); }
    int64_t blockSize(int) override { return BS; }
    int64_t knownSize(int v) override { return sizes[size_t(v)]; }
    bool live() const override { return true; }
    void leave(int w) override { lines[size_t(w)].reset(); }
    Result fetch(int w, Id id, Block &out) override {
        auto &line = lines[size_t(w)]; if (!line) line = std::make_unique<http::Ranger>(); size_t v = size_t(id.vol);
        std::string err; out.at = int64_t(id.idx) * BS; int64_t end = out.at + BS; bool any = good > 0; const int tries = direct && !any ? 2 : 6;
        for (int i = 0; i < tries && !stopping; i++) {
            std::string u; { std::lock_guard<std::mutex> g(um); u = real[v]; } bool jumped = !u.empty(); if (!jumped) u = parts[v].url;
            int64_t total = -1, from = out.at + int64_t(out.data.size()); if (sizes[v] >= 0) end = std::min<int64_t>(end, sizes[v]); if (from >= end && sizes[v] >= 0) { good++; return Ok; }
            bool cut = false; // a server that ignores the range would send the wrong bytes for any block but the first
            long st = line->get(u, headers, from, end - from, stopping, [&](const char *d, size_t n) { if (from && line->status() != 206) { cut = true; return false; } if (line->whole >= 0) sizes[v] = line->whole; out.data.append(d, n); arrived(id, d, n); received += int64_t(n); return true; }, total, err);
            if (total >= 0) sizes[v] = total;
            bool all = int64_t(out.data.size()) == (total >= 0 ? std::min(BS, total - out.at) : BS);
            if ((st == 206 && !cut && all) || (st == 200 && !id.idx && total >= 0 && int64_t(out.data.size()) == total)) { good++; if (!jumped && line->landed != u) { std::lock_guard<std::mutex> g(um); real[v] = line->landed; } return Ok; }
            if (st == 416) { out.data.clear(); return Ok; }
            if (st == 200) { fail("The host of this file doesn't allow reading it in pieces", true); return Bad; }
            if (st >= 400 && jumped) { std::lock_guard<std::mutex> g(um); real[v].clear(); if (i < 2) continue; } // the final address may have expired: ask the addon's again
            if (st >= 400 && w > 0 && any && (st == 403 || st == 429 || st == 503 || st == 509)) { fprintf(stderr, "stream: connection %d refused with %ld, going on with fewer\n", w + 1, st); return GiveUp; }
            if (st >= 400 && st < 500 && st != 408 && st != 429) { fail("The host answered with error " + std::to_string(st), true); return Bad; }
            if (int64_t(out.data.size()) > from - out.at) i = 0; // broke off, but it moved forward: that is not a failed try
            if (st >= 400) err = "The host answered with error " + std::to_string(st); else if (err.empty()) err = "The host closed the connection early";
            for (int k = 0; k < (i ? 5 * i : 1) && !stopping; k++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        fail(err, direct && !any); return Bad;
    }
};
std::shared_ptr<Blocks> httpBlocks(std::vector<Part> p, std::vector<std::pair<std::string, std::string>> h, size_t c, bool direct) { return std::make_shared<HttpBlocks>(std::move(p), std::move(h), c, direct); }
}
