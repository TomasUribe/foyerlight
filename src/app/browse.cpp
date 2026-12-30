// Browsing: home rows, discover grid, library, search, title details and stream lists.
#include "app.hpp"
#include <algorithm>
#include <cmath>
static float ease(float a, float b) { return std::fabs(b - a) < .5f ? b : a + (b - a) * std::min(1.f, app.dt * 13); }
static void empty(const std::string &t, const std::string &sub, float y = 440) { gfx::text(t, 1040, y, 36, INK, true, gfx::Center, 1500); gfx::text(sub, 1040, y + 60, 26, DIM, false, gfx::Center, 1500); }
static void card(const Meta &m, Rect r, bool foc, float progress = 0) {
    if (foc) { r.x -= 6; r.y -= 9; r.w += 12; r.h += 18; }
    gfx::rect(r, PANEL2, 14);
    if (!app.images.draw(m.poster, r, 14)) gfx::paragraph(m.name, r.x + 16, r.y + r.h / 2 - 30, 24, DIM, r.w - 32, 4);
    if (progress > 0) { gfx::rect({r.x + 12, r.y + r.h - 20, r.w - 24, 8}, BG.fade(.8f), 4); gfx::rect({r.x + 12, r.y + r.h - 20, (r.w - 24) * std::min(1.f, progress), 8}, AMBER, 4); }
    if (foc) gfx::outline(r, AMBER, 5, 14);
}
static Meta fromLibrary(const LibraryItem &i) { Meta m; m.id = i.id; m.type = i.type; m.name = i.name; m.poster = i.poster; m.posterShape = i.posterShape; return m; }
static float cardW(const Meta &m, float h) { return m.posterShape == "landscape" ? h * 1.6f : m.posterShape == "square" ? h : h * .675f; }

struct RowsScreen : Screen { // horizontal shelves with a feature area on top
    struct Row { std::string title, note; std::vector<Meta> items; std::vector<float> progress; std::function<std::vector<Meta>(std::string &)> load; size_t sel = 0; float scroll = 0; int state = 0; };
    std::vector<Row> rows; size_t cur = 0; float yoff = 0;
    void fetch(size_t i) {
        Row &r = rows[i]; if (r.state || !r.load) return; r.state = 1; auto out = std::make_shared<std::vector<Meta>>(); auto err = std::make_shared<std::string>(); auto f = r.load; std::string t = r.title;
        app.jobs.run(life, [=] { *out = f(*err); }, [=] { if (i >= rows.size() || rows[i].title != t) return; rows[i].items = *out; rows[i].state = 2; rows[i].note = err->empty() ? "Nothing here right now" : "Could not load: " + *err; });
    }
    Meta *focused() { return cur < rows.size() && rows[cur].sel < rows[cur].items.size() ? &rows[cur].items[rows[cur].sel] : nullptr; }
    bool rowsInput(In &in) { // false when up is pressed on the first row
        if (rows.empty()) { if (in.left) app.leaveToRail(); return !in.up; }
        Row &r = rows[cur];
        if (in.up) { if (!cur) return false; cur--; } if (in.down && cur + 1 < rows.size()) cur++;
        if (in.left) { if (r.sel) r.sel--; else app.leaveToRail(); } if (in.right && r.sel + 1 < r.items.size()) r.sel++;
        if (in.a) if (auto *m = focused()) app.openDetail(*m);
        return true;
    }
    void drawRows(float top) {
        yoff = ease(yoff, float(cur) * 420);
        Rect c{120, top, 1800, 1080 - top}; gfx::clip(&c);
        for (size_t i = 0; i < rows.size(); i++) {
            float y = top + float(i) * 420 - yoff; if (y > 1080 || y < top - 420) continue;
            Row &r = rows[i]; fetch(i); bool rf = i == cur && !app.railFocused(); gfx::text(r.title, 172, y + 14, 28, i == cur ? INK : DIM, true, gfx::Left, 1500);
            float x = 172, H = 296, fx = 0, fw = 0; for (size_t k = 0; k < r.items.size(); k++) { float w = cardW(r.items[k], H); if (k == r.sel) { fx = x; fw = w; } x += w + 24; }
            float want = std::max(0.f, std::min(fx - 172 - 420, x - 24 - 1868)); if (fx - want + fw > 1868) want = fx + fw - 1868; r.scroll = ease(r.scroll, want);
            x = 172 - r.scroll;
            for (size_t k = 0; k < r.items.size(); k++) { float w = cardW(r.items[k], H); if (x + w > 110 && x < 1920) { Rect q{x, y + 66, w, H}; card(r.items[k], q, rf && k == r.sel, k < r.progress.size() ? r.progress[k] : 0); app.hot(q, [this, i, k] { cur = i; rows[i].sel = k; app.openDetail(rows[i].items[k]); }); } x += w + 24; }
            if (r.state == 1) for (int k = 0; k < 8; k++) gfx::rect({172 + float(k) * 224, y + 66, 200, H}, PANEL.fade(.6f + .3f * std::sin(app.time * 3 - float(k) * .5f)), 14);
            if (r.state == 2 && r.items.empty()) gfx::text(r.note, 172, y + 90, 26, DIM, false, gfx::Left, 1600);
        }
        gfx::clip(nullptr);
    }
};
struct Home : RowsScreen {
    int ar = -1, lr = -1; Meta hero; float heroT = 0; std::string want;
    void build() {
        std::string keep = cur < rows.size() ? rows[cur].title : ""; std::vector<Row> old; old.swap(rows); bool addonsSame = ar == app.addonRevision; ar = app.addonRevision; lr = app.libraryRevision;
        if (!addonsSame) { hero = Meta(); want.clear(); }
        Row c; c.title = "Continue watching"; c.state = 2; for (auto &i : app.store.library) if (i.positionMs > 0 && (!i.removed || i.temp)) { c.items.push_back(fromLibrary(i)); c.progress.push_back(i.durationMs > 0 ? float(i.positionMs / i.durationMs) : .02f); if (c.items.size() == 30) break; }
        if (!c.items.empty()) rows.push_back(std::move(c));
        if (addonsSame) { for (auto &o : old) if (o.title != "Continue watching") rows.push_back(std::move(o)); }
        else for (auto &a : app.store.addons) for (auto &k : a.catalogs) if (k.usableWith({})) { Row r; r.title = k.name + "  ·  " + typeName(k.type) + (a.name == "Cinemeta" ? "" : "  ·  " + a.name); r.load = [a, k](std::string &e) { return fetchCatalog(a, k, {}, e); }; rows.push_back(std::move(r)); }
        cur = 0; for (size_t i = 0; i < rows.size(); i++) if (rows[i].title == keep) cur = i;
    }
    void sync() { if (ar != app.addonRevision || lr != app.libraryRevision) build(); }
    void input(In &in) override { sync(); if (in.a && app.store.addons.empty()) app.firstAddons(); rowsInput(in); if (in.x) app.syncDown(false); }
    std::vector<std::pair<std::string, std::string>> hints() override { std::vector<std::pair<std::string, std::string>> h{{"A", "Open"}}; if (app.store.account.loggedIn()) h.push_back({"X", "Sync"}); h.push_back({"+", "Exit"}); return h; }
    void draw() override {
        sync();
        if (auto *m = focused()) { if (want != m->id) { want = m->id; heroT = 0; } heroT += app.dt; if (heroT > .25f && hero.id != m->id) hero = *m; }
        if (!hero.id.empty()) {
            if (!hero.background.empty()) app.images.draw(hero.background, {820, 0, 1100, 560}, 0, .85f);
            gfx::gradient({820, 0, 620, 560}, BG, BG.fade(0), BG, BG.fade(0)); gfx::gradient({820, 260, 1100, 300}, BG.fade(0), BG.fade(0), BG, BG);
            gfx::text(hero.name, 172, 110, 60, INK, true, gfx::Left, 980);
            std::string l = hero.releaseInfo; if (!hero.rating.empty()) l += (l.empty() ? "" : "   ") + std::string("★ ") + hero.rating; for (size_t i = 0; i < hero.genres.size() && i < 3; i++) l += (l.empty() ? "" : "   ") + hero.genres[i];
            gfx::text(l, 172, 196, 26, AMBER, false, gfx::Left, 980); gfx::paragraph(hero.description, 172, 250, 26, DIM, 860, 4);
        }
        if (rows.empty()) { if (app.store.addons.empty() && !app.fetchingFirst) empty("Can't reach Stremio", "Check the console's internet connection, then press A to try again"); else if (app.store.addons.empty()) { spinner(1040, 420, 34); empty("Getting your first addons", "Foyerlight starts with the catalog and subtitle addons Stremio uses by default", 500); } else empty("No catalogs yet", "Install an addon with a catalog from the Addons tab"); return; }
        drawRows(470);
    }
};
ScreenP makeHome() { return std::make_shared<Home>(); }

struct Search : RowsScreen {
    std::string q; bool box = true;
    void run() {
        rows.clear(); cur = 0; yoff = 0; std::string t = q;
        for (auto &a : app.store.addons) for (auto &k : a.catalogs) if (k.find("search") && k.usableWith({{"search", t}})) { Row r; r.title = k.name + "  ·  " + typeName(k.type) + "  ·  " + a.name; r.load = [a, k, t](std::string &e) { return fetchCatalog(a, k, {{"search", t}}, e); }; rows.push_back(std::move(r)); }
        if (!rows.empty()) box = false;
    }
    void ask() { std::string t; if (platform::keyboard("Search movies, series and channels", q, false, t) && !t.empty()) { q = t; run(); } }
    void input(In &in) override { if (in.y) { ask(); return; } if (box) { if (in.a) ask(); if (in.left) app.leaveToRail(); if (in.down && !rows.empty()) box = false; } else if (!rowsInput(in)) box = true; }
    std::vector<std::pair<std::string, std::string>> hints() override { return {{"A", box ? "Type" : "Open"}, {"Y", "New search"}}; }
    void draw() override {
        for (size_t i = 0; i < rows.size(); i++) fetch(i); // all of them, so empty shelves can sink out of the way
        std::stable_partition(rows.begin(), rows.end(), [](const Row &) { return true; });
        Rect b{172, 70, 1200, 84}; gfx::rect(b, PANEL2, 42); if (box && !app.railFocused()) gfx::outline(b, AMBER, 4, 42); gfx::text(q.empty() ? "Search movies, series and channels" : q, 212, 94, 32, q.empty() ? DIM : INK, false, gfx::Left, 1120); app.hot(b, [this] { ask(); });
        if (rows.empty()) empty(q.empty() ? "What do you feel like watching?" : "None of your addons can search", q.empty() ? "Search looks through every installed addon at once" : "Install an addon with a searchable catalog"); else drawRows(210);
    }
};
ScreenP makeSearch() { return std::make_shared<Search>(); }

struct Grid : Screen {
    std::vector<Meta> items; std::vector<float> progress; size_t sel = 0; float scroll = 0; bool top = true;
    static constexpr int C = 8; static constexpr float CW = 192, CH = 284, GX = 212, GY = 348;
    virtual void nearEnd() {}
    bool gridInput(In &in) { // false when leaving through the top
        if (items.empty()) { if (in.left) app.leaveToRail(); return !in.up; }
        if (in.up) { if (sel < C) return false; sel -= C; } if (in.down) { if (sel + C < items.size()) sel += C; else if (sel / C < (items.size() - 1) / C) sel = items.size() - 1; }
        if (in.left) { if (sel % C) sel--; else app.leaveToRail(); } if (in.right && sel + 1 < items.size() && sel % C != C - 1) sel++;
        if (in.a) app.openDetail(items[sel]);
        return true;
    }
    void drawGrid(float y0) {
        float want = std::max(0.f, float(sel / C) * GY - 120); if (top) want = 0; scroll = ease(scroll, want); Rect c{120, y0 - 14, 1800, 1094 - y0}; gfx::clip(&c);
        for (size_t i = 0; i < items.size(); i++) { float x = 172 + float(i % C) * GX, y = y0 + float(i / C) * GY - scroll; if (y > 1080 || y < y0 - GY) continue; Rect r{x, y, CW, CH}; bool f = !top && i == sel && !app.railFocused(); card(items[i], r, f, i < progress.size() ? progress[i] : 0); gfx::text(items[i].name, x, y + CH + 12, 22, f ? INK : DIM, false, gfx::Left, CW); app.hot(r, [this, i] { sel = i; top = false; app.openDetail(items[i]); }); }
        gfx::clip(nullptr); if (!items.empty() && sel + C * 3 > items.size()) nearEnd();
    }
};
static float pill(const std::string &label, const std::string &value, float x, float y, bool foc, std::function<void()> f) {
    float lw = gfx::measure(label, 22), vw = std::min(420.f, gfx::measure(value, 26, true)), w = lw + vw + 74; Rect r{x, y, w, 60}; gfx::rect(r, foc ? AMBER : PANEL2, 30); gfx::text(label, x + 26, y + 19, 22, foc ? DARK.fade(.75f) : DIM); gfx::text(value, x + 40 + lw, y + 16, 26, foc ? DARK : INK, true, gfx::Left, 420); app.hot(r, std::move(f)); return w + 18;
}
struct Discover : Grid {
    int ar = -1, col = 0; std::string type, genre, err; struct Src { Addon a; Catalog c; }; std::vector<Src> src; size_t cat = 0; int gen = 0; bool loading = false, done = false;
    std::vector<std::string> types() { std::vector<std::string> t; for (auto &s : src) if (std::find(t.begin(), t.end(), s.c.type) == t.end()) t.push_back(s.c.type); return t; }
    void rebuild() { ar = app.addonRevision; src.clear(); for (auto &a : app.store.addons) for (auto &c : a.catalogs) { bool ok = true; for (auto &e : c.extra) if (e.required && (e.name != "genre" || e.options.empty())) ok = false; if (ok) src.push_back({a, c}); } if (!src.empty()) pick(0); }
    void pick(size_t i) { cat = i; type = src[i].c.type; auto *g = src[i].c.find("genre"); genre = g && g->required && !g->options.empty() ? g->options[0] : ""; reset(); }
    void reset() { items.clear(); sel = 0; done = loading = false; gen++; err.clear(); more(); }
    void nearEnd() override { more(); }
    void more() {
        if (loading || done || cat >= src.size()) return;
        Extra e; if (!genre.empty()) e.push_back({"genre", genre}); if (!items.empty()) { if (!src[cat].c.find("skip")) { done = true; return; } e.push_back({"skip", std::to_string(items.size())}); }
        loading = true; int g = gen; auto s = src[cat]; auto out = std::make_shared<std::vector<Meta>>(); auto er = std::make_shared<std::string>();
        app.jobs.run(life, [=] { *out = fetchCatalog(s.a, s.c, e, *er); }, [=] { if (g != gen) return; loading = false; size_t before = items.size(); for (auto &m : *out) if (std::none_of(items.begin(), items.end(), [&](const Meta &x) { return x.id == m.id; })) items.push_back(m); if (items.size() == before) done = true; err = *er; });
    }
    void choose(int c) {
        col = c; std::vector<Option> o; int at = 0;
        if (c == 0) for (auto &t : types()) { if (t == type) at = int(o.size()); o.push_back({typeName(t), "", [this, t] { for (size_t i = 0; i < src.size(); i++) if (src[i].c.type == t) { pick(i); return; } }, t == type}); }
        else if (c == 1) for (size_t i = 0; i < src.size(); i++) { if (src[i].c.type != type) continue; if (i == cat) at = int(o.size()); o.push_back({src[i].c.name, src[i].a.name, [this, i] { pick(i); }, i == cat}); }
        else { auto *g = src[cat].c.find("genre"); if (!g) return; if (!g->required) o.push_back({"Any", "", [this] { genre.clear(); reset(); }, genre.empty()}); for (auto &v : g->options) { if (v == genre) at = int(o.size()); o.push_back({v, "", [this, v] { genre = v; reset(); }, v == genre}); } }
        app.push(makePicker(c == 0 ? "Type" : c == 1 ? "Catalog" : "Genre", o, at));
    }
    void input(In &in) override {
        if (src.empty()) { if (in.left) app.leaveToRail(); return; }
        if (top) { int n = src[cat].c.find("genre") ? 3 : 2; if (in.left) { if (col) col--; else app.leaveToRail(); } if (in.right && col < n - 1) col++; if (in.a) choose(col); if (in.down && !items.empty()) top = false; } else if (!gridInput(in)) top = true;
    }
    std::vector<std::pair<std::string, std::string>> hints() override { return {{"A", top ? "Change" : "Open"}}; }
    void draw() override {
        if (ar != app.addonRevision) rebuild(); if (src.empty()) { empty("No catalogs yet", "Install an addon with a catalog from the Addons tab"); return; }
        bool f = top && !app.railFocused(); float x = 172; x += pill("Type", typeName(type), x, 64, f && col == 0, [this] { choose(0); }); x += pill("Catalog", src[cat].c.name, x, 64, f && col == 1, [this] { choose(1); }); if (src[cat].c.find("genre")) pill("Genre", genre.empty() ? "Any" : genre, x, 64, f && col == 2, [this] { choose(2); });
        drawGrid(172); if (items.empty()) { if (loading) spinner(1040, 520, 40); else empty(err.empty() ? "This catalog is empty" : "Could not load this catalog", err); }
    }
};
ScreenP makeDiscover() { return std::make_shared<Discover>(); }
struct Library : Grid {
    int lr = -1; std::string type;
    void rebuild() { lr = app.libraryRevision; items.clear(); progress.clear(); for (auto &i : app.store.library) if (!i.removed && (type.empty() || i.type == type)) { items.push_back(fromLibrary(i)); progress.push_back(i.durationMs > 0 && i.positionMs > 0 ? float(i.positionMs / i.durationMs) : 0); } if (sel >= items.size()) sel = 0; }
    void choose() { std::vector<Option> o{{"Everything", "", [this] { type.clear(); rebuild(); }, type.empty()}}; std::vector<std::string> t; for (auto &i : app.store.library) if (!i.removed && std::find(t.begin(), t.end(), i.type) == t.end()) t.push_back(i.type); for (auto &v : t) o.push_back({typeName(v), "", [this, v] { type = v; rebuild(); }, v == type}); app.push(makePicker("Show", o)); }
    void input(In &in) override { if (top) { if (in.a) choose(); if (in.left) app.leaveToRail(); if (in.down && !items.empty()) top = false; } else if (!gridInput(in)) top = true; if (in.x) app.syncDown(false); }
    std::vector<std::pair<std::string, std::string>> hints() override { std::vector<std::pair<std::string, std::string>> h{{"A", top ? "Change" : "Open"}}; if (app.store.account.loggedIn()) h.push_back({"X", "Sync"}); return h; }
    void draw() override { if (lr != app.libraryRevision) rebuild(); pill("Show", type.empty() ? "Everything" : typeName(type), 172, 64, top && !app.railFocused(), [this] { choose(); }); drawGrid(172); if (items.empty()) empty("Your library is empty", app.store.account.loggedIn() ? "Add titles from their page, here or in any Stremio app" : "Add titles from their page, or sign in under Settings to bring yours over"); }
};
ScreenP makeLibrary() { return std::make_shared<Library>(); }

struct Detail : Screen {
    Meta m; bool loading = true; std::string err; int btn = 0; bool list = false; size_t sel = 0; int season = 0; float scroll = 0; std::vector<int> seasons; std::vector<size_t> eps;
    explicit Detail(const Meta &x) : m(x) {}
    void shown() override {
        auto out = std::make_shared<Meta>(); auto e = std::make_shared<std::string>(); auto ok = std::make_shared<bool>(false); auto l = app.store.addons; std::string t = m.type, id = m.id;
        app.jobs.run(life, [=] { *ok = fetchMeta(l, t, id, *out, *e); }, [=] { loading = false; if (*ok) { if (out->poster.empty()) out->poster = m.poster; m = *out; } else err = *e; setup(); });
    }
    void setup() { seasons.clear(); for (auto &v : m.videos) if (std::find(seasons.begin(), seasons.end(), v.season) == seasons.end()) seasons.push_back(v.season); std::string at = watching(); season = seasons.empty() ? 0 : seasons[0]; for (auto &v : m.videos) if (v.id == at) season = v.season; fill(); for (size_t i = 0; i < eps.size(); i++) if (m.videos[eps[i]].id == at) sel = i; list = m.videos.size() > 1; }
    void fill() { eps.clear(); sel = 0; for (size_t i = 0; i < m.videos.size(); i++) if (m.videos[i].season == season) eps.push_back(i); }
    std::string watching() { auto *i = app.store.find(m.id); return i ? i->videoId : ""; }
    std::string single() { return !m.defaultVideoId.empty() ? m.defaultVideoId : m.videos.size() == 1 ? m.videos[0].id : m.id; }
    bool saved() { auto *i = app.store.find(m.id); return i && !i->removed; }
    void toggle() { auto *i = app.store.find(m.id); LibraryItem x; if (i) x = *i; x.id = m.id; x.type = m.type; x.name = m.name; x.poster = m.poster; x.posterShape = m.posterShape; x.removed = i && !i->removed; x.temp = false; app.saveLibraryItem(x, true); app.toast(x.removed ? "Removed from your library" : "Added to your library"); }
    void open(size_t i) { auto &v = m.videos[eps[i]]; std::string t = v.season || v.episode ? "S" + std::to_string(v.season) + " E" + std::to_string(v.episode) + "  " + v.title : v.title; app.openStreams(m, v.id, t); }
    void watch() { if (m.videos.size() > 1) { if (!eps.empty()) open(sel); } else app.openStreams(m, single(), ""); }
    void step(int d) { for (size_t i = 0; i < seasons.size(); i++) if (seasons[i] == season) { long j = long(i) + d; if (j >= 0 && j < long(seasons.size())) { season = seasons[size_t(j)]; fill(); scroll = 0; } return; } }
    void input(In &in) override {
        if (in.b) { app.pop(); return; } if (in.x) toggle(); if (in.l) step(-1); if (in.r) step(1);
        if (list && !eps.empty()) { if (in.up && sel) sel--; if (in.down && sel + 1 < eps.size()) sel++; if (in.left) list = false; if (in.a) open(sel); }
        else { if (in.up || in.down) btn ^= 1; if (in.right && m.videos.size() > 1) list = true; if (in.a) { if (btn) toggle(); else watch(); } }
    }
    std::vector<std::pair<std::string, std::string>> hints() override { std::vector<std::pair<std::string, std::string>> h{{"A", "Open"}, {"X", saved() ? "Remove from library" : "Add to library"}, {"B", "Back"}}; if (seasons.size() > 1) h.insert(h.begin(), {"L R", "Season"}); return h; }
    void draw() override {
        if (!m.background.empty()) app.images.draw(m.background, {0, 0, 1920, 1080}, 0, .45f); gfx::gradient({0, 0, 1920, 1080}, BG.fade(.92f), BG.fade(.55f), BG, BG.fade(.9f));
        float y = 100; app.images.draw(m.poster, {100, y, 236, 350}, 16); gfx::text(m.name, 372, y, 50, INK, true, gfx::Left, m.videos.size() > 1 ? 580 : 1300);
        std::string l = m.releaseInfo; if (!m.runtime.empty()) l += (l.empty() ? "" : "   ") + m.runtime; if (!m.rating.empty()) l += (l.empty() ? "" : "   ") + std::string("★ ") + m.rating; float w = m.videos.size() > 1 ? 580.f : 1300.f;
        gfx::text(l, 372, y + 76, 26, AMBER, false, gfx::Left, w); std::string g; for (size_t i = 0; i < m.genres.size() && i < 4; i++) g += (i ? ", " : "") + m.genres[i]; gfx::text(g, 372, y + 118, 26, DIM, false, gfx::Left, w);
        const std::string labels[2] = {watching().empty() || !app.store.find(m.id)->positionMs ? "Find streams" : "Continue", saved() ? "Remove from library" : "Add to library"};
        for (int i = 0; i < 2; i++) { Rect r{372, y + 190 + float(i) * 82, 360, 66}; bool f = !list && btn == i; gfx::rect(r, f ? AMBER : PANEL2, 33); gfx::text(labels[i], r.x + 180, r.y + 17, 28, f ? DARK : INK, true, gfx::Center, 330); app.hot(r, [this, i] { if (i) toggle(); else watch(); }); }
        gfx::paragraph(m.description.empty() && !err.empty() ? err : m.description, 100, y + 396, 27, INK.fade(.85f), m.videos.size() > 1 ? 850.f : 1300.f, 12);
        if (loading) spinner(1420, 480, 36);
        if (m.videos.size() < 2) return;
        std::string st = season ? "Season " + std::to_string(season) : m.type == "series" ? "Specials" : "Videos"; gfx::text(st, 1030, 60, 34, INK, true); if (seasons.size() > 1) gfx::text(std::to_string(seasons.size()) + " seasons", 1820, 66, 24, DIM, false, gfx::Right);
        scroll = ease(scroll, std::max(0.f, float(sel) * 130 - 390)); Rect c{1000, 116, 920, 890}; gfx::clip(&c); std::string at = watching();
        for (size_t i = 0; i < eps.size(); i++) { float ey = 124 + float(i) * 130 - scroll; if (ey < 0 || ey > 1010) continue; auto &v = m.videos[eps[i]]; Rect r{1020, ey, 810, 118}; bool f = list && i == sel; gfx::rect(r, f ? PANEL2 : PANEL.fade(.75f), 16);
            float tx = 1044; if (!v.thumbnail.empty()) { Rect t{1032, ey + 10, 174, 98}; gfx::rect(t, PANEL2, 10); app.images.draw(v.thumbnail, t, 10); tx = 1228; }
            gfx::text((v.episode ? std::to_string(v.episode) + ".  " : "") + v.title, tx, ey + 24, 27, INK, f, gfx::Left, 1806 - tx); gfx::text((v.id == at ? "Watching   " : "") + v.released, tx, ey + 66, 22, v.id == at ? AMBER : DIM, false, gfx::Left, 1806 - tx); if (f) gfx::outline(r, AMBER, 4, 16); app.hot(r, [this, i] { sel = i; list = true; open(i); }); }
        gfx::clip(nullptr);
    }
};
ScreenP makeDetail(const Meta &m) { return std::make_shared<Detail>(m); }

struct Streams : Screen {
    Meta m; std::string vid, title; struct Src { std::string name, err; std::vector<Stream> s; bool done = false; }; std::vector<Src> src; int filter = -1; size_t sel = 0; float scroll = 0; std::vector<std::pair<size_t, size_t>> view;
    Streams(const Meta &x, std::string v, std::string t) : m(x), vid(std::move(v)), title(std::move(t)) {}
    void shown() override {
        if (!src.empty()) return;
        for (auto &v : m.videos) if (v.id == vid && !v.streams.empty()) { Src s; s.name = m.name; s.s = v.streams; s.done = true; src.push_back(s); }
        for (auto &a : app.store.addons) { if (!a.supports("stream", m.type, vid)) continue; size_t i = src.size(); Src s; s.name = a.name; src.push_back(s); auto out = std::make_shared<std::vector<Stream>>(); auto e = std::make_shared<std::string>(); std::string t = m.type, id = vid; Addon ad = a;
            app.jobs.run(life, [=] { *out = fetchStreams(ad, t, id, *e); }, [=] { src[i].s = *out; src[i].err = *e; src[i].done = true; rebuild(); }); }
        rebuild();
    }
    void rebuild() { view.clear(); for (size_t i = 0; i < src.size(); i++) if (filter < 0 || filter == int(i)) for (size_t k = 0; k < src[i].s.size(); k++) view.push_back({i, k}); if (sel >= view.size()) sel = 0; }
    const Stream &at(size_t i) { return src[view[i].first].s[view[i].second]; }
    void go(size_t i) { app.play(at(i), m, vid, title); }
    void cycle(int d) { int n = int(src.size()) + 1; filter = (filter + 1 + d + n) % n - 1; sel = 0; scroll = 0; rebuild(); }
    void input(In &in) override { if (in.b) { app.pop(); return; } if (in.up && sel) sel--; if (in.down && sel + 1 < view.size()) sel++; if (!src.empty()) { if (in.l || in.left) cycle(-1); if (in.r || in.right) cycle(1); } if (in.a && sel < view.size()) go(sel); }
    std::vector<std::pair<std::string, std::string>> hints() override { return {{"L R", "Addon"}, {"A", "Play"}, {"B", "Back"}}; }
    void draw() override {
        if (!m.background.empty()) app.images.draw(m.background, {0, 0, 1920, 1080}, 0, .22f);
        gfx::text(m.name, 120, 48, 42, INK, true, gfx::Left, 1680); if (!title.empty()) gfx::text(title, 120, 104, 27, AMBER, false, gfx::Left, 1680);
        float x = 120; Rect pc{100, 144, 1720, 70}; gfx::clip(&pc);
        for (int i = std::max(-1, filter - 4); i < int(src.size()); i++) { std::string n = i < 0 ? "All addons" : src[size_t(i)].name; if (i >= 0) n += src[size_t(i)].done ? "  " + std::to_string(src[size_t(i)].s.size()) : "  …"; float w = gfx::measure(n, 24) + 44; Rect r{x, 152, w, 50}; gfx::rect(r, i == filter ? AMBER : PANEL2, 25); gfx::text(n, x + 22, 163, 24, i == filter ? DARK : INK); app.hot(r, [this, i] { filter = i; sel = 0; rebuild(); }); x += w + 14; }
        gfx::clip(nullptr); bool busy = false; for (auto &s : src) busy |= !s.done;
        if (view.empty()) { if (busy) spinner(960, 560, 40); else if (src.empty()) { gfx::text("None of your addons provide streams for this", 960, 500, 34, INK, true, gfx::Center); gfx::text("Add a stream addon in the Addons tab, or sign in to bring over the ones you use", 960, 556, 26, DIM, false, gfx::Center); } else { gfx::text("No streams found", 960, 500, 34, INK, true, gfx::Center); std::string e; for (auto &s : src) if (!s.err.empty()) e = s.name + ": " + s.err; gfx::text(e, 960, 556, 26, DIM, false, gfx::Center, 1500); } return; }
        const float RH = 158; scroll = ease(scroll, std::max(0.f, float(sel) * RH - 330)); Rect c{100, 222, 1740, 790}; gfx::clip(&c);
        for (size_t i = 0; i < view.size(); i++) { float y = 230 + float(i) * RH - scroll; if (y < 60 || y > 1010) continue; const Stream &s = at(i); Rect r{120, y, 1680, RH - 12}; bool f = i == sel; gfx::rect(r, f ? PANEL2 : PANEL.fade(.85f), 16); if (f) gfx::outline(r, AMBER, 4, 16);
            static const std::pair<const char *, Color> kinds[] = {{"Direct", TEAL}, {"Torrent", AMBER}, {"YouTube", RED}, {"Web page", DIM}, {"Archive", TEAL}, {"Usenet", TEAL}, {"Unknown", DIM}}; auto &k = kinds[s.kind];
            gfx::paragraph(s.name, 148, y + 18, 26, INK, 330, 2, 34); gfx::rect({148, y + 103, 10, 10}, k.second, 5); gfx::text(std::string(k.first) + "   " + s.addon, 168, y + 94, 21, DIM, false, gfx::Left, 310);
            gfx::paragraph(s.title.empty() ? s.filename : s.title, 510, y + 16, 23, INK.fade(.85f), 1250, 4, 30); app.hot(r, [this, i] { sel = i; go(i); }); }
        gfx::clip(nullptr);
    }
};
ScreenP makeStreams(const Meta &m, const std::string &v, const std::string &t) { return std::make_shared<Streams>(m, v, t); }
