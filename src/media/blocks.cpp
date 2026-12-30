#include "blocks.hpp"
#include "../core/http.hpp"
#include "../core/threads.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
namespace media {
static auto in(int ms) { return std::chrono::system_clock::now() + std::chrono::milliseconds(ms); }
void Blocks::start(int n) { alive = n; auto self = shared_from_this(); for (int i = 0; i < n; i++) work::spawn([self, i] { self->run(i); self->leave(i); }); }
void Blocks::fail(const std::string &w, bool fatal) { std::lock_guard<std::mutex> g(m); if (why.empty() || fatal) why = w; if (fatal) dead = true; cv.notify_all(); }
std::string Blocks::failure() { std::lock_guard<std::mutex> g(m); return why; }
void Blocks::run(int w) {
    std::unique_lock<std::mutex> l(m);
    while (!stopping && !dead) {
        Id id{-1, 0}; auto want = [&](Id i) { return !cache.count(i) && !inflight.count(i) && !bad.count(i); };
        while (!urgent.empty() && id.vol < 0) { if (want(urgent.front())) id = urgent.front(); urgent.pop_front(); }
        for (size_t i = 0; i < next.size() && id.vol < 0; i++) if (want(next[i])) id = next[i];
        if (id.vol < 0) { cv.wait_until(l, in(200)); continue; }
        inflight.insert(id); l.unlock();
        auto b = std::make_shared<Block>(); Result r = Bad;
        try { r = fetch(w, id, *b); } catch (const std::exception &e) { fprintf(stderr, "stream worker: %s\n", e.what()); }
        l.lock(); inflight.erase(id);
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
        cv.wait_until(l, in(100));
    }
    return nullptr;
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
    std::vector<Part> parts; std::vector<std::pair<std::string, std::string>> headers; std::vector<std::unique_ptr<http::Ranger>> lines; std::vector<std::atomic<int64_t>> sizes;
    HttpBlocks(std::vector<Part> p, std::vector<std::pair<std::string, std::string>> h, size_t c) : Blocks(c), parts(std::move(p)), headers(std::move(h)), lines(16), sizes(parts.size()) { for (auto &s : sizes) s = -1; }
    int volumes() const override { return int(parts.size()); }
    std::string name(int v) const override { std::string u = parts[size_t(v)].url; u = u.substr(0, u.find_first_of("?#")); return http::unescape(u.substr(u.rfind('/') + 1)); }
    int64_t blockSize(int) override { return BS; }
    int64_t knownSize(int v) override { return sizes[size_t(v)]; }
    void leave(int w) override { lines[size_t(w)].reset(); }
    Result fetch(int w, Id id, Block &out) override {
        auto &line = lines[size_t(w)]; if (!line) line = std::make_unique<http::Ranger>();
        std::string err; out.at = int64_t(id.idx) * BS;
        for (int i = 0; i < 6 && !stopping; i++) {
            int64_t total = -1; out.data.clear(); long st = line->get(parts[size_t(id.vol)].url, headers, out.at, BS, stopping, out.data, total, err);
            if (total >= 0) sizes[size_t(id.vol)] = total;
            if (st == 206 || (st == 200 && !id.idx && total >= 0 && int64_t(out.data.size()) == total)) { received += int64_t(out.data.size()); return Ok; }
            if (st == 416) { out.data.clear(); return Ok; }
            if (st == 200) { fail("The host of this file doesn't allow reading it in pieces", true); return Bad; }
            if (st >= 400 && st < 500 && st != 408 && st != 429) { fail("The host answered with error " + std::to_string(st), true); return Bad; }
            if (st) err = "The host answered with error " + std::to_string(st);
            for (int k = 0; k < 5 * (i + 1) && !stopping; k++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        fail(err, false); return Bad;
    }
};
std::shared_ptr<Blocks> httpBlocks(std::vector<Part> p, std::vector<std::pair<std::string, std::string>> h, size_t c) { return std::make_shared<HttpBlocks>(std::move(p), std::move(h), c); }
}
