#include "app.hpp"
#include "../core/http.hpp"
#include <SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
App app;
// ---- background work
void Jobs::start(int n) {
    for (int i = 0; i < n; i++) threads.emplace_back([this] {
        for (;;) { Job j; { std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return quit || !todo.empty(); }); if (quit) return; j = std::move(todo.front()); todo.pop_front(); }
            if (j.alive.expired()) continue;
            j.work(); std::lock_guard<std::mutex> g(m); ready.push_back(std::move(j)); }
    });
}
void Jobs::stop() { { std::lock_guard<std::mutex> g(m); quit = true; } cv.notify_all(); for (auto &t : threads) t.join(); threads.clear(); }
void Jobs::run(std::weak_ptr<void> a, std::function<void()> w, std::function<void()> d) { { std::lock_guard<std::mutex> g(m); todo.push_back({std::move(a), std::move(w), std::move(d)}); } cv.notify_one(); }
void Jobs::drain() { std::deque<Job> r; { std::lock_guard<std::mutex> g(m); r.swap(ready); } for (auto &j : r) if (auto k = j.alive.lock()) if (j.done) j.done(); }
// ---- images
void Images::start() {
    for (int i = 0; i < 3; i++) threads.emplace_back([this] {
        for (;;) { Want w; { std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return quit || !wants.empty(); }); if (quit) return; w = wants.back(); wants.pop_back(); } // newest first: that is what is on screen
            Pixels p; auto r = http::get(w.url, 15, 8u << 20); if (!r.ok() || !decodeImage(r.body, w.w, w.h, p)) p = Pixels();
            std::lock_guard<std::mutex> g(m); decoded.push_back({w.url, std::move(p)}); }
    });
}
void Images::stop() { { std::lock_guard<std::mutex> g(m); quit = true; } cv.notify_all(); for (auto &t : threads) t.join(); threads.clear(); }
bool Images::draw(const std::string &url, Rect r, float rad, float alpha, bool whole) {
    if (url.compare(0, 4, "http")) return false;
    auto it = items.find(url); if (it == items.end()) { it = items.emplace(url, Item()).first; { std::lock_guard<std::mutex> g(m); wants.push_back({url, int(r.w), int(r.h)}); } cv.notify_one(); }
    Item &i = it->second; i.used = frame; if (!i.tex) return false;
    i.shown = std::min(1.f, i.shown + app.dt * 5);
    if (whole) { float k = std::min(r.w / float(i.w), r.h / float(i.h)), w = float(i.w) * k, h = float(i.h) * k; r = {r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w, h}; }
    gfx::image(i.tex, i.w, i.h, r, rad, alpha * i.shown); return i.shown >= 1;
}
void Images::upload() {
    frame++;
    for (int n = 0; n < 2; n++) { std::pair<std::string, Pixels> d; { std::lock_guard<std::mutex> g(m); if (decoded.empty()) break; d = std::move(decoded.front()); decoded.pop_front(); }
        auto &i = items[d.first]; if (d.second.w) { i.tex = gfx::makeTexture(d.second); i.w = d.second.w; i.h = d.second.h; } else i.failed = true; }
    if (items.size() > 260) { std::vector<std::pair<uint64_t, std::string>> old; for (auto &i : items) if ((i.second.tex || i.second.failed) && i.second.used + 60 < frame) old.push_back({i.second.used, i.first});
        std::sort(old.begin(), old.end()); for (size_t k = 0; k < old.size() && k < 80; k++) { if (items[old[k].second].tex) gfx::freeTexture(items[old[k].second].tex); items.erase(old[k].second); } }
}
// ---- saved state
static json::Value readFile(const std::string &n) {
    std::string p = platform::dataDir() + n, t = p + ".part"; json::Value v, w;
    auto get = [](const std::string &path, json::Value &o) { std::ifstream f(path, std::ios::binary); std::string s{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()}; return !s.empty() && json::parse(s, o); };
    if (get(p, v)) { remove(t.c_str()); return v; }
    if (get(t, w)) { remove(p.c_str()); rename(t.c_str(), p.c_str()); return w; } // power was cut between the two steps of writeFile
    remove(t.c_str()); return json::Value();
}
static bool writeFile(const std::string &n, const std::string &v) { // write aside, then swap, so a power cut cannot leave half a file
    std::string p = platform::dataDir() + n, t = p + ".part"; { std::ofstream f(t, std::ios::binary); f << v; f.close(); if (!f.good()) { fprintf(stderr, "could not write %s\n", t.c_str()); return false; } } remove(p.c_str()); return rename(t.c_str(), p.c_str()) == 0;
}
void Saver::start() {
    thread = std::thread([this] { for (;;) { std::pair<std::string, std::string> f; { std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return quit || !todo.empty(); }); if (todo.empty()) return; f = std::move(todo.front()); todo.pop_front(); }
        size_t h = std::hash<std::string>()(f.second); auto it = last.find(f.first); if (it != last.end() && it->second == h) continue; // unchanged
        if (f.second.empty()) remove((platform::dataDir() + f.first).c_str()); else if (!writeFile(f.first, f.second)) continue;
        last[f.first] = h; } });
}
void Saver::stop() { { std::lock_guard<std::mutex> g(m); quit = true; } cv.notify_all(); if (thread.joinable()) thread.join(); }
void Saver::put(const std::string &n, std::string t) { { std::lock_guard<std::mutex> g(m); todo.erase(std::remove_if(todo.begin(), todo.end(), [&](const std::pair<std::string, std::string> &x) { return x.first == n; }), todo.end()); todo.push_back({n, std::move(t)}); } cv.notify_one(); }
static LibraryItem itemFrom(const json::Value &d) { LibraryItem i; i.raw = d; i.id = d["_id"].str(); i.type = d["type"].str(); i.name = d["name"].str(); i.poster = d["poster"].str(); i.posterShape = d["posterShape"].str("poster"); i.removed = d["removed"].boolean(); i.temp = d["temp"].boolean(); i.videoId = d["state"]["video_id"].str(); i.positionMs = d["state"]["timeOffset"].num(); i.durationMs = d["state"]["duration"].num(); return i; }
static json::Value itemJson(const LibraryItem &i) { json::Value d = i.raw.isObject() ? i.raw : json::Value::object(), st = d["state"].isObject() ? d["state"] : json::Value::object(); d.set("_id", i.id); d.set("type", i.type); d.set("name", i.name); d.set("poster", i.poster); d.set("posterShape", i.posterShape); d.set("removed", i.removed); d.set("temp", i.temp); st.set("video_id", i.videoId); st.set("timeOffset", i.positionMs); st.set("duration", i.durationMs); d.set("state", st); return d; }
void Store::load() {
    auto s = readFile("settings.json"); set.upload = s["upload"].boolean(true); set.hwdec = s["hwdec"].boolean(true); set.blend = s["blend"].boolean(false); bt::addKnownNodes(bt::fromHex(readFile("network.json")["dht"].str())); set.peers = int(s["peers"].num(40)); set.subSize = int(s["subSize"].num(44)); set.subLang = s["subLang"].str("eng"); set.audioLang = s["audioLang"].str(); set.server = s["server"].str(); set.usenet = s["usenet"].str();
    auto a = readFile("account.json"); account.authKey = a["authKey"].str(); account.email = a["email"].str();
    auto saved = readFile("addons.json"), shelf = readFile("library.json"); // named: a range-for would not keep a temporary alive
    for (auto &d : saved.items()) { Addon x; if (parseDescriptor(d, x)) addons.push_back(x); else { x = Addon(); x.descriptor = d; x.name = d["manifest"]["name"].str("Unsupported addon"); addons.push_back(x); } }
    for (auto &d : shelf.items()) library.push_back(itemFrom(d));
    auto now = readFile("resume.json"); if (now.isObject() && !now["_id"].str().empty()) { // the video that was playing when the app last stopped without saving everything
        LibraryItem x = itemFrom(now); auto *o = find(x.id); if (!o || o->raw["_mtime"].str() <= x.raw["_mtime"].str()) { if (o) library.erase(library.begin() + (o - library.data())); library.insert(library.begin(), x); } }
}
void Store::save() {
    json::Value s, a, l = json::Value::array(), b = json::Value::array(); s.set("upload", set.upload); s.set("hwdec", set.hwdec); s.set("blend", set.blend); s.set("peers", set.peers); s.set("subSize", set.subSize); s.set("subLang", set.subLang); s.set("audioLang", set.audioLang); s.set("server", set.server); s.set("usenet", set.usenet);
    a.set("authKey", account.authKey); a.set("email", account.email); for (auto &x : addons) l.push(x.descriptor);
    for (auto &i : library) b.push(itemJson(i));
    saver.put("settings.json", s.dump()); saver.put("account.json", a.dump()); saver.put("addons.json", l.dump()); saver.put("library.json", b.dump()); saver.put("resume.json", "");
}
void Store::saveNetwork() { std::string h; char b[3]; for (unsigned char c : bt::knownNodes()) { snprintf(b, sizeof b, "%02x", c); h += b; } if (h.empty()) return; json::Value v; v.set("dht", h); saver.put("network.json", v.dump()); } // public DHT contacts only, nothing about what was watched
void Store::saveProgress(const LibraryItem &i) { saver.put("resume.json", itemJson(i).dump()); }
// ---- slow frames
void FrameLog::mark(int k) { uint64_t n = SDL_GetPerformanceCounter(); if (at) ms[k] += float(double(n - at) * 1000 / double(SDL_GetPerformanceFrequency())); at = n; }
void FrameLog::next(const Player &p) {
    float all = 0; for (float x : ms) all += x;
    if (p.active && p.started && !p.paused && !p.buffering) { frames++;
        if (all > 45) { slowCount++; if (slow.size() < 60) { Slow x{p.pos, {}}; std::copy(ms, ms + 5, x.ms); slow.push_back(x); } }
        if (p.dropped > seen && drops.size() < 200) drops.push_back(p.pos); }
    seen = p.dropped; std::fill(ms, ms + 5, 0.f);
}
void FrameLog::report() {
    fprintf(stderr, "playback: %u screen refreshes, %u slow; %s\n", frames, slowCount, app.player.timing().c_str());
    for (auto &x : slow) fprintf(stderr, "  slow at %s: events %.0f, video %.0f, interface %.0f, screen %.0f, input %.0f ms\n", clockText(x.pos).c_str(), x.ms[0], x.ms[1], x.ms[2], x.ms[3], x.ms[4]);
    std::string l; for (double d : drops) l += " " + clockText(d); if (!l.empty()) fprintf(stderr, "  skipped frames at%s\n", l.c_str());
    slow.clear(); drops.clear(); frames = slowCount = 0;
}
LibraryItem *Store::find(const std::string &id) { for (auto &i : library) if (i.id == id) return &i; return nullptr; }
// ---- helpers
std::string clockText(double s) { int t = int(std::max(0.0, s)); char b[24]; if (t >= 3600) snprintf(b, sizeof b, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60); else snprintf(b, sizeof b, "%d:%02d", t / 60, t % 60); return b; }
std::string sizeText(double n) { char b[24]; if (n >= 1e9) snprintf(b, sizeof b, "%.1f GB", n / 1e9); else if (n >= 1e6) snprintf(b, sizeof b, "%.1f MB", n / 1e6); else snprintf(b, sizeof b, "%.0f KB", n / 1e3); return b; }
std::string typeName(const std::string &t) { if (t == "movie") return "Movies"; if (t == "series") return "Series"; if (t == "channel") return "Channels"; if (t == "tv") return "TV"; std::string s = t; if (!s.empty()) s[0] = char(toupper(s[0])); return s; }
void spinner(float x, float y, float r) { for (int i = 0; i < 8; i++) { float a = float(i) * 0.7854f, k = std::fmod(app.time * 1.4f - float(i) / 8 + 8, 1.f); gfx::rect({x + std::cos(a) * r - r * .16f, y + std::sin(a) * r - r * .16f, r * .32f, r * .32f}, AMBER.fade(1 - k * .85f), r * .16f); } }
// ---- app
bool App::init(std::string &err) {
    http::init(); store.load(); store.saver.start(); jobs.start(4); images.start(); bool small = platform::limitedMemory();
    PlayerOptions o{small ? size_t(64) << 20 : size_t(384) << 20, small ? size_t(24) << 20 : size_t(192) << 20, store.set.upload, small ? std::min(20, store.set.peers) : store.set.peers, store.set.subLang, store.set.audioLang, store.set.subSize, store.set.hwdec, store.set.blend, small};
    if (!player.init(o, err)) return false;
    rebuildTabs();
    if (store.addons.empty()) firstAddons();
    if (store.account.loggedIn()) syncDown(true);
    if (small) toast("Limited memory mode. For video, open Foyerlight by holding R while starting a game.");
    return true;
}
void App::firstAddons() {
    if (fetchingFirst) return; fetchingFirst = true; auto l = std::make_shared<std::vector<Addon>>();
    jobs.run(life, [l] { std::string e; for (auto u : {"https://v3-cinemeta.strem.io/manifest.json", "https://opensubtitles-v3.strem.io/manifest.json"}) { Addon a; if (fetchAddon(u, a, e)) l->push_back(a); } },
        [this, l] { fetchingFirst = false; if (store.addons.empty() && !l->empty()) { store.addons = *l; store.save(); addonRevision++; } });
}
void App::rebuildTabs() { tabs = {makeHome(), makeDiscover(), makeLibrary(), makeSearch(), makeAddons(), makeSettings()}; }
void App::shutdown() { stack.clear(); pending.clear(); tabs.clear(); player.shutdown(); bt::waitForSessions(1500); jobs.stop(); images.stop(); store.save(); store.saveNetwork(); store.saver.stop(); }
void App::openDetail(const Meta &m) { push(makeDetail(m)); }
void App::openStreams(const Meta &m, const std::string &v, const std::string &t) { push(makeStreams(m, v, t)); }
void App::play(const Stream &s, const Meta &m, const std::string &vid, const std::string &title) {
    std::string url, srv = store.set.server, err; while (!srv.empty() && srv.back() == '/') srv.pop_back();
    auto web = [&](const std::string &u) { if (!platform::openWeb(u, err)) toast(err); };
    switch (s.kind) {
    case Stream::Url: break;
    case Stream::Torrent: if (!srv.empty() && !s.infoHash.empty()) { url = srv + "/" + s.infoHash + "/" + std::to_string(s.fileIdx); for (size_t i = 0; i < s.trackers.size(); i++) url += (i ? "&tr=" : "?tr=") + http::escape("tracker:" + s.trackers[i]); } break;
    case Stream::YouTube: if (srv.empty()) { web("https://www.youtube.com/watch?v=" + http::escape(s.ytId)); return; } url = srv + "/yt/" + http::escape(s.ytId); break;
    case Stream::External: {
        if (s.url.compare(0, 18, "stremio:///detail/") == 0) { std::string r = s.url.substr(18); auto p = r.find('/'); if (p != std::string::npos) { Meta d; d.type = r.substr(0, p); d.id = r.substr(p + 1); d.id = d.id.substr(0, d.id.find('/')); openDetail(d); } return; }
        if (s.url.compare(0, 4, "http")) { toast("This link needs another app and can't open on the Switch"); return; }
        web(s.url); return; }
    case Stream::Archive: break;
    case Stream::Usenet: if (s.servers.empty() && store.set.usenet.empty()) { toast("Usenet streams need a news server. Add yours in Settings."); return; } break;
    default: toast("This addon sent a stream type Foyerlight doesn't know"); return;
    }
    player.newsServers.clear(); if (!store.set.usenet.empty()) player.newsServers.push_back(store.set.usenet);
    push(makePlayer(s, url, m, vid, title));
}
// Signed in: fetch the account's list, change that, and save it back, so edits made on other devices survive.
void App::editAddons(std::function<void(std::vector<Addon> &)> edit) {
    edit(store.addons); store.save(); addonRevision++; if (!store.account.loggedIn()) return;
    edits++; editing++; auto err = std::make_shared<std::string>(); auto l = std::make_shared<std::vector<Addon>>(); auto ok = std::make_shared<bool>(false); Account acc = store.account; auto gate = accountGate;
    // One read-change-write at a time: two overlapping ones would make the second undo the first on the account.
    jobs.run(life, [=]() mutable { std::lock_guard<std::mutex> g(*gate); if (acc.pullAddons(*l, *err)) { edit(*l); *ok = acc.pushAddons(*l, *err); } }, [=] {
        editing--; if (store.account.authKey != acc.authKey) return;
        if (!*ok) toast("Changed here, but not on your Stremio account: " + *err); else if (!editing) { store.addons = *l; store.save(); addonRevision++; } });
}
void App::installAddon(const Addon &a) {
    editAddons([a](std::vector<Addon> &l) { for (auto &x : l) if (x.url == a.url) { x = a; return; } l.push_back(a); }); toast(a.name + " installed");
}
void App::removeAddon(const std::string &u) { editAddons([u](std::vector<Addon> &l) { l.erase(std::remove_if(l.begin(), l.end(), [&](const Addon &a) { return a.url == u && !a.protectedAddon; }), l.end()); }); }
void App::moveAddon(const std::string &u, int by) { editAddons([u, by](std::vector<Addon> &l) { for (size_t i = 0; i < l.size(); i++) if (l[i].url == u) { long j = long(i) + by; if (j >= 0 && j < long(l.size())) std::swap(l[i], l[size_t(j)]); return; } }); }
// The account's lists replace the ones here. A failed attempt is repeated until it works, and a good one is refreshed now and then.
void App::syncDown(bool quiet) {
    if (!store.account.loggedIn()) return;
    struct Res { std::vector<Addon> a; std::vector<LibraryItem> l; std::string ea, el; bool okA = false, okL = false; }; auto r = std::make_shared<Res>(); Account acc = store.account; auto gate = accountGate;
    syncAt = 1e9f; syncLoud |= !quiet; int before = edits; std::string began = isoNow();
    jobs.run(life, [=]() mutable { { std::lock_guard<std::mutex> g(*gate); r->okA = acc.pullAddons(r->a, r->ea); } r->okL = acc.pullLibrary(r->l, r->el); }, [=] {
        if (store.account.authKey != acc.authKey) return;
        bool settled = before == edits && !editing; // an addon changed here meanwhile: this answer is already old
        if (r->okA && settled) {
            auto same = [&] { if (r->a.size() != store.addons.size()) return false; for (size_t i = 0; i < r->a.size(); i++) if (r->a[i].descriptor.dump() != store.addons[i].descriptor.dump()) return false; return true; };
            if (!same()) { store.addons = r->a; addonRevision++; }
        }
        if (r->okL) { // keep progress saved here that the account's answer doesn't have yet
            for (auto &x : store.library) { std::string m = x.raw["_mtime"].str(); auto f = std::find_if(r->l.begin(), r->l.end(), [&](const LibraryItem &y) { return y.id == x.id; });
                if (f == r->l.end() ? m >= began : m > f->raw["_mtime"].str()) { if (f != r->l.end()) r->l.erase(f); r->l.insert(r->l.begin(), x); } }
            store.library = r->l; libraryRevision++;
        }
        store.save();
        if (r->ea == "Session does not exist" || r->el == "Session does not exist") { store.account = Account(); store.save(); toast("Your Stremio session expired. Sign in again in Settings."); return; }
        if (r->okA && r->okL && settled) {
            size_t odd = 0; for (auto &x : r->a) odd += x.url.empty(); fprintf(stderr, "sync: %zu addons (%zu unusable), %zu library items\n", r->a.size(), odd, r->l.size());
            if (syncLoud) toast("Synced " + std::to_string(r->a.size()) + " addons and your library" + (odd ? ". " + std::to_string(odd) + " can't run on the Switch" : "")); syncLoud = false; syncTries = 0; syncAt = time + 600; return;
        }
        static const float waits[] = {3, 10, 30, 60}; syncAt = time + (r->okA && r->okL ? 1 : waits[std::min(syncTries, 3)]); if (r->okA && r->okL) return;
        std::string e = r->okA ? r->el : r->ea; fprintf(stderr, "sync failed: %s\n", e.c_str());
        if (!syncTries++) { syncLoud = true; toast(std::string("Could not get your ") + (r->okA ? "library" : "addons") + " from Stremio yet. Trying again."); } });
}
void App::signedIn() { store.save(); syncTries = 0; syncDown(false); }
void App::signOut() { auto acc = std::make_shared<Account>(store.account); jobs.run(life, [acc] { acc->logout(); }, nullptr); store.account = Account(); store.library.clear(); store.save(); libraryRevision++; toast("Signed out. Your addons stay on this console."); }
void App::saveLibraryItem(LibraryItem i, bool push) {
    json::Value raw = i.raw.isObject() ? i.raw : json::Value::object(); raw.set("_mtime", isoNow()); i.raw = raw;
    auto &l = store.library; l.erase(std::remove_if(l.begin(), l.end(), [&](const LibraryItem &x) { return x.id == i.id; }), l.end()); l.insert(l.begin(), i); if (push) store.save(); else store.saveProgress(i); libraryRevision++;
    if (push && store.account.loggedIn()) { Account acc = store.account; jobs.run(life, [=]() mutable { std::string e; if (!acc.pushLibraryItem(i, e)) fprintf(stderr, "library sync: %s\n", e.c_str()); }, nullptr); }
}
static void icon(int k, float x, float y, Color c) { // simple glyphs drawn from primitives, centred on x,y
    auto R = [&](float dx, float dy, float w, float h, float r = 0) { gfx::rect({x + dx, y + dy, w, h}, c, r); }; auto O = [&](float dx, float dy, float w, float h, float r) { gfx::outline({x + dx, y + dy, w, h}, c, 4, r); };
    switch (k) {
    case 0: O(-16, -14, 32, 22, 4); R(-10, 13, 20, 4, 2); break;                                                     // screen
    case 1: R(-16, -16, 14, 14, 3); R(2, -16, 14, 14, 3); R(-16, 2, 14, 14, 3); O(4, 4, 10, 10, 3); break;            // tiles
    case 2: R(-16, -15, 6, 30, 2); R(-6, -15, 6, 30, 2); O(6, -13, 9, 26, 3); break;                                  // shelf
    case 3: O(-16, -16, 22, 22, 11); for (int i = 0; i < 6; i++) R(4 + float(i) * 2, 4 + float(i) * 2, 5, 5, 2); break; // lens
    case 4: O(-15, -9, 24, 24, 4); R(-8, -17, 9, 9, 4); R(8, -2, 9, 9, 4); break;                                    // piece
    default: for (int i = 0; i < 3; i++) { R(-16, -12 + float(i) * 11, 32, 3, 1); R(i == 1 ? 4.f : -10.f, -15 + float(i) * 11, 9, 9, 4); } // sliders
    }
}
void App::drawRail() {
    static const char *names[] = {"Home", "Discover", "Library", "Search", "Addons", "Settings"};
    float w = rail ? 300 : 120; if (rail) gfx::gradient({300, 0, 160, 1080}, BG.fade(.9f), BG.fade(0), BG.fade(.9f), BG.fade(0));
    gfx::rect({0, 0, w, 1080}, rgb(0x0F161D, rail ? .98f : 1));
    for (int i = 0; i < 5; i++) gfx::rect({36 + float(i) * 11, 62, 6, 6}, AMBER.fade(.35f + .65f * (.5f + .5f * std::sin(time * 2.2f - float(i) * .8f))), 3); // foyerlight bulbs
    for (int i = 0; i < 6; i++) { float y = 250 + float(i) * 96; bool cur = i == tab, foc = rail && i == railSel; Rect r{18, y, w - 36, 76};
        if (foc) gfx::rect(r, AMBER, 18); else if (cur) gfx::rect(r, PANEL2, 18);
        Color c = foc ? DARK : cur ? AMBER : DIM; icon(i, 60, y + 38, c); if (rail) gfx::text(names[i], 108, y + 22, 28, foc ? DARK : INK, cur);
        hot({0, y, w, 96}, [this, i] { tab = railSel = i; rail = false; stack.clear(); tabs[size_t(i)]->shown(); }); }
}
void App::drawHints(Screen &s) {
    float x = 1880; auto h = s.hints(); gfx::gradient({0, 1000, 1920, 80}, BG.fade(0), BG.fade(0), BG, BG);
    for (size_t i = h.size(); i-- > 0;) { float w = gfx::measure(h[i].second, 24); x -= w; gfx::text(h[i].second, x, 1032, 24, DIM); float bw = std::max(34.f, gfx::measure(h[i].first, 20, true) + 20); x -= bw + 10; gfx::outline({x, 1029, bw, 34}, DIM, 2, 17); gfx::text(h[i].first, x + bw / 2, 1036, 20, INK, true, gfx::Center); x -= 34; }
}
void App::frame(In &in, int w, int h) {
    if (time >= syncAt && store.account.loggedIn() && (stack.empty() || !stack.back()->video())) syncDown(true);
    jobs.drain(); player.pump(); frames.mark(0); Screen *top = stack.empty() ? tabs[size_t(tab)].get() : stack.back().get();
    if (in.tap) { for (size_t i = hots.size(); i-- > 0;) if (hots[i].r.has(in.tx, in.ty)) { auto f = hots[i].f; f(); break; } }
    else if (rail) { if (in.up) railSel = (railSel + 5) % 6; if (in.down) railSel = (railSel + 1) % 6; if (in.right || in.b || in.a) { if (!in.b && railSel != tab) { tab = railSel; tabs[size_t(tab)]->shown(); } railSel = tab; rail = false; } }
    else top->input(in);
    if (popping) { popping = false; if (!stack.empty()) stack.pop_back(); }
    for (auto &p : pending) { stack.push_back(std::move(p)); stack.back()->shown(); } pending.clear();
    hots.clear(); images.upload();
    size_t from = stack.size(); while (from > 0 && stack[from - 1]->overlay()) from--;
    Screen *base = from ? stack[from - 1].get() : tabs[size_t(tab)].get(); bool video = base->video();
    frames.mark(2); if (video) player.render(w, h); frames.mark(1);
    gfx::begin(w, h, !video); hotOn = from == stack.size(); base->draw();
    if (!from) drawRail();
    hotOn = true; for (size_t i = from; i < stack.size(); i++) { gfx::rect({0, 0, 1920, 1080}, BG.fade(.72f)); stack[i]->draw(); }
    Screen *cur = stack.empty() ? tabs[size_t(tab)].get() : stack.back().get(); if (!cur->video()) drawHints(*cur);
    if (time < noteUntil) { float k = std::min(1.f, (noteUntil - time) * 3), tw = std::min(1500.f, gfx::measure(note, 28)); gfx::rect({960 - tw / 2 - 36, 920, tw + 72, 72}, PANEL2.fade(k), 20); gfx::rect({960 - tw / 2 - 36, 936, 6, 40}, AMBER.fade(k), 3); gfx::text(note, 960, 940, 28, INK.fade(k), false, gfx::Center, 1500); }
    gfx::end(); frames.mark(2);
}
