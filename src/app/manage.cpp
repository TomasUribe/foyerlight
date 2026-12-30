// Option picker, add-on management, settings, account sign-in and the video player screen.
#include "app.hpp"
#include "../core/http.hpp"
#include <algorithm>
#include <cmath>
static float ease(float a, float b) { return std::fabs(b - a) < .5f ? b : a + (b - a) * std::min(1.f, app.dt * 13); }
struct Picker : Screen {
    std::string title; std::vector<Option> o; int sel; float scroll = 0;
    Picker(std::string t, std::vector<Option> v, int s) : title(std::move(t)), o(std::move(v)), sel(s) {}
    bool overlay() const override { return true; }
    void go(int i) { auto f = o[size_t(i)].act; app.pop(); if (f) f(); }
    void input(In &in) override { if (in.b) { app.pop(); return; } int n = int(o.size()); if (!n) return; if (in.up) sel = (sel + n - 1) % n; if (in.down) sel = (sel + 1) % n; if (in.l) sel = std::max(0, sel - 8); if (in.r) sel = std::min(n - 1, sel + 8); if (in.a) go(sel); }
    std::vector<std::pair<std::string, std::string>> hints() override { return {{"A", "Choose"}, {"B", "Close"}}; }
    void draw() override {
        float vis = std::min(9.f, float(o.size())), h = 130 + vis * 76, y = 540 - h / 2; gfx::rect({560, y, 800, h}, PANEL, 26); gfx::text(title, 604, y + 34, 34, INK, true, gfx::Left, 710);
        scroll = ease(scroll, std::max(0.f, std::min(float(sel) - 4, float(o.size()) - vis)) * 76); Rect c{560, y + 96, 800, vis * 76 + 8}; gfx::clip(&c);
        for (size_t i = 0; i < o.size(); i++) { float ry = y + 100 + float(i) * 76 - scroll; if (ry < y + 20 || ry > y + h) continue; bool f = int(i) == sel; Rect r{584, ry, 752, 68}; if (f) gfx::rect(r, AMBER, 16); float dw = o[i].detail.empty() ? 0 : std::min(300.f, gfx::measure(o[i].detail, 22)); if (o[i].on) gfx::rect({602, ry + 28, 12, 12}, f ? DARK : AMBER, 6); gfx::text(o[i].label, 630, ry + 19, 28, f ? DARK : INK, o[i].on, gfx::Left, 670 - dw); if (dw > 0) gfx::text(o[i].detail, 1312, ry + 23, 22, f ? DARK.fade(.75f) : DIM, false, gfx::Right, 300); app.hot(r, [this, i] { go(int(i)); }); }
        gfx::clip(nullptr);
    }
};
ScreenP makePicker(const std::string &t, std::vector<Option> o, int s) { return std::make_shared<Picker>(t, std::move(o), s); }

static std::string whatItDoes(const Addon &a) { std::string s; auto add = [&](const char *r, const char *n) { for (auto &x : a.resources) if (x.name == r) { s += (s.empty() ? "" : ", ") + std::string(n); return; } }; add("catalog", "catalogs"); add("meta", "details"); add("stream", "streams"); add("subtitles", "subtitles"); add("addon_catalog", "addon lists"); if (!s.empty()) s[0] = char(toupper(s[0])); return s; }
static void addonRow(const Addon &a, Rect r, bool f, bool installed) {
    gfx::rect(r, f ? PANEL2 : PANEL, 18); if (f) gfx::outline(r, AMBER, 4, 18); Rect l{r.x + 20, r.y + 20, 84, 84}; gfx::rect(l, PANEL2, 16); if (!app.images.draw(a.logo, l, 12, 1, true)) gfx::text(a.name.substr(0, 1), l.x + 42, l.y + 20, 40, AMBER, true, gfx::Center);
    gfx::text(a.name, r.x + 128, r.y + 18, 28, INK, true, gfx::Left, 900); gfx::text(a.description, r.x + 128, r.y + 56, 23, DIM, false, gfx::Left, r.w - 170); gfx::text(whatItDoes(a) + (a.version.empty() ? "" : "   v" + a.version), r.x + 128, r.y + 88, 20, TEAL, false, gfx::Left, 900); if (installed) gfx::text("Installed", r.x + r.w - 28, r.y + 20, 22, AMBER, false, gfx::Right);
}
static void configure(const Addon &a) { std::string e; if (!platform::openWeb(a.configureUrl(), e)) app.toast(e); }
struct Community : Screen {
    std::vector<Addon> list; bool loading = true; std::string err; size_t sel = 0; float scroll = 0;
    void shown() override { auto l = app.store.addons; auto out = std::make_shared<std::vector<Addon>>(); auto e = std::make_shared<std::string>();
        app.jobs.run(life, [=] { std::vector<std::string> seen; for (auto &a : l) { std::vector<std::string> ids; for (auto &c : a.addonCatalogs) { if (std::find(ids.begin(), ids.end(), c.id) != ids.end()) continue; bool all = c.type == "all"; for (auto &o : a.addonCatalogs) all |= o.id == c.id && o.type == "all" && c.type != "all" ? false : false; if (!all && std::any_of(a.addonCatalogs.begin(), a.addonCatalogs.end(), [&](const Catalog &o) { return o.id == c.id && o.type == "all"; })) continue; if (all) ids.push_back(c.id); for (auto &x : fetchAddonCatalog(a, c, *e)) if (std::find(seen.begin(), seen.end(), x.url) == seen.end()) { seen.push_back(x.url); out->push_back(x); } } } }, [=] { list = *out; err = *e; loading = false; }); }
    bool have(const Addon &a) { for (auto &x : app.store.addons) if (x.url == a.url || (x.id == a.id && !a.id.empty())) return true; return false; }
    void go() { Addon a = list[sel]; std::vector<Option> o; if (have(a)) o.push_back({"Already installed", "", nullptr}); else if (!a.configurationRequired) o.push_back({"Install", "", [a] { app.installAddon(a); }}); if (a.configurable || a.configurationRequired) o.push_back({"Open setup page", "in the browser", [a] { configure(a); }}); app.push(makePicker(a.name, o)); }
    void input(In &in) override { if (in.b) { app.pop(); return; } if (list.empty()) return; if (in.up && sel) sel--; if (in.down && sel + 1 < list.size()) sel++; if (in.l) sel = sel > 6 ? sel - 6 : 0; if (in.r) sel = std::min(list.size() - 1, sel + 6); if (in.a) go(); }
    std::vector<std::pair<std::string, std::string>> hints() override { return {{"L R", "Page"}, {"A", "Install"}, {"B", "Back"}}; }
    void draw() override { gfx::text("Community addons", 120, 54, 44, INK, true); gfx::text("Made by third parties, not by Stremio or Foyerlight", 120, 112, 25, DIM); if (loading) spinner(960, 540, 40); else if (list.empty()) gfx::text(err.empty() ? "No list available" : "Could not load the list: " + err, 960, 520, 30, DIM, false, gfx::Center);
        scroll = ease(scroll, std::max(0.f, float(sel) * 138 - 276)); Rect c{100, 162, 1720, 850}; gfx::clip(&c); for (size_t i = 0; i < list.size(); i++) { float y = 170 + float(i) * 138 - scroll; if (y < 20 || y > 1010) continue; Rect r{120, y, 1680, 126}; addonRow(list[i], r, i == sel, have(list[i])); app.hot(r, [this, i] { sel = i; go(); }); } gfx::clip(nullptr); }
};
struct Addons : Screen {
    int sel = -2; float scroll = 0; bool busy = false; // -2 and -1 are the two buttons
    void add() { std::string u; if (!platform::keyboard("Addon address (ends in manifest.json)", "https://", false, u)) return; busy = true; auto a = std::make_shared<Addon>(); auto e = std::make_shared<std::string>(); auto ok = std::make_shared<bool>(false);
        app.jobs.run(life, [=] { *ok = fetchAddon(u, *a, *e); }, [=] { busy = false; if (!*ok) app.toast("Could not add it: " + *e); else if (a->configurationRequired) { app.toast(a->name + " needs setting up first"); configure(*a); } else app.installAddon(*a); }); }
    void go() { if (sel == -2) { add(); return; } if (sel == -1) { app.push(std::make_shared<Community>()); return; } if (sel >= int(app.store.addons.size())) return; Addon a = app.store.addons[size_t(sel)]; std::vector<Option> o; if (a.configurable) o.push_back({"Open setup page", "in the browser", [a] { configure(a); }}); if (sel > 0) o.push_back({"Move up", "asked earlier", [a] { app.moveAddon(a.url, -1); }}); o.push_back({"Move down", "asked later", [a] { app.moveAddon(a.url, 1); }}); if (!a.protectedAddon && !a.url.empty()) o.push_back({"Remove", "", [a] { app.push(makePicker("Remove " + a.name + "?", {{"Keep it", "", nullptr}, {"Remove", app.store.account.loggedIn() ? "from your account too" : "", [a] { app.removeAddon(a.url); }}})); }}); app.push(makePicker(a.name, o)); }
    void input(In &in) override { int n = int(app.store.addons.size()); if (sel >= n) sel = n - 1; if (in.left) { if (sel == -1) sel = -2; else app.leaveToRail(); } if (in.right && sel == -2) sel = -1; if (in.down) { if (sel < 0) { if (n) sel = 0; } else if (sel + 1 < n) sel++; } if (in.up) { if (sel == 0) sel = -2; else if (sel > 0) sel--; } if (in.a) go(); }
    std::vector<std::pair<std::string, std::string>> hints() override { return {{"A", sel < 0 ? "Open" : "Manage"}}; }
    void draw() override {
        gfx::text("Addons", 172, 56, 46, INK, true); const char *b[2] = {"Add by address", "Browse community"}; bool foc = !app.railFocused();
        for (int i = 0; i < 2; i++) { Rect r{172 + float(i) * 330, 132, 312, 66}; bool f = foc && sel == i - 2; gfx::rect(r, f ? AMBER : PANEL2, 33); gfx::text(b[i], r.x + 156, r.y + 18, 27, f ? DARK : INK, true, gfx::Center); app.hot(r, [this, i] { sel = i - 2; go(); }); }
        if (busy) spinner(880, 165, 22); if (!app.store.account.loggedIn()) gfx::text("Sign in under Settings to use the addons from your Stremio account", 1860, 152, 24, DIM, false, gfx::Right);
        scroll = ease(scroll, std::max(0.f, float(sel) * 138 - 276)); Rect c{150, 222, 1740, 790}; gfx::clip(&c); auto &l = app.store.addons; for (size_t i = 0; i < l.size(); i++) { float y = 230 + float(i) * 138 - scroll; if (y < 80 || y > 1010) continue; Rect r{172, y, 1690, 126}; addonRow(l[i], r, foc && sel == int(i), false); app.hot(r, [this, i] { sel = int(i); go(); }); } gfx::clip(nullptr);
    }
};
ScreenP makeAddons() { return std::make_shared<Addons>(); }

struct SignIn : Screen {
    LinkCode code; std::string err; float next = 0, left = 300; bool asking = false, done = false;
    void shown() override { auto c = std::make_shared<LinkCode>(); auto e = std::make_shared<std::string>(); err.clear(); left = 300; app.jobs.run(life, [=] { Account::createLink(*c, *e); }, [=] { code = *c; err = *e; next = app.time + 3; }); }
    void password() { std::string mail, pw; if (!platform::keyboard("Stremio email", "", false, mail) || !platform::keyboard("Stremio password", "", true, pw)) return; asking = true; auto a = std::make_shared<Account>(); auto e = std::make_shared<std::string>(); auto ok = std::make_shared<bool>(false); app.jobs.run(life, [=] { *ok = a->login(mail, pw, *e); }, [=] { asking = false; if (*ok) finish(*a); else app.toast("Could not sign in: " + *e); }); }
    void finish(const Account &a) { if (done) return; done = true; app.store.account = a; app.signedIn(); app.toast(a.email.empty() ? "Signed in" : "Signed in as " + a.email); app.pop(); }
    void input(In &in) override { if (in.b) app.pop(); else if (in.y && !asking) password(); else if (in.a && (left <= 0 || !err.empty())) { code = LinkCode(); shown(); } }
    std::vector<std::pair<std::string, std::string>> hints() override { return {{"Y", "Use email and password"}, {"B", "Cancel"}}; }
    void draw() override {
        gfx::text("Sign in to Stremio", 960, 130, 52, INK, true, gfx::Center);
        if (!err.empty()) { gfx::text("Could not reach Stremio: " + err, 960, 480, 30, RED, false, gfx::Center, 1500); gfx::text("Press A to try again", 960, 540, 28, DIM, false, gfx::Center); return; }
        if (code.code.empty() || asking) { spinner(960, 540, 44); return; } left -= app.dt; if (left <= 0) { gfx::text("This code has expired. Press A for a new one.", 960, 520, 32, INK, false, gfx::Center); return; }
        Rect q{300, 290, 470, 470}; gfx::rect(q, rgb(0xFFFFFF), 24); if (!app.images.draw("https://link.stremio.com/qr?data=" + http::escape(code.link), {330, 320, 410, 410})) spinner(535, 525, 30);
        gfx::text("On your phone or computer", 880, 300, 34, INK, true); gfx::text("1.  Scan the code, or open", 880, 372, 30, DIM); gfx::text(code.link, 930, 418, 34, AMBER, true, gfx::Left, 850); gfx::text("2.  Sign in to Stremio there and approve", 880, 484, 30, DIM); gfx::text("3.  Check that the code matches", 880, 540, 30, DIM);
        float x = 880; for (char ch : code.code) { gfx::rect({x, 604, 92, 116}, PANEL2, 16); gfx::text(std::string(1, ch), x + 46, 624, 64, AMBER, true, gfx::Center); x += 106; }
        gfx::text("Waiting for approval, " + clockText(left) + " left", 960, 840, 26, DIM, false, gfx::Center);
        if (app.time > next && !done) { next = 1e9f; auto a = std::make_shared<Account>(); auto e = std::make_shared<std::string>(); auto r = std::make_shared<int>(0); LinkCode c = code; app.jobs.run(life, [=] { *r = a->pollLink(c, *e); }, [=] { next = app.time + 3; if (*r > 0) finish(*a); }); }
    }
};
static const std::pair<const char *, const char *> LANGS[] = {{"eng", "English"}, {"spa", "Español"}, {"por", "Português"}, {"pob", "Português (Brasil)"}, {"fre", "Français"}, {"ger", "Deutsch"}, {"ita", "Italiano"}, {"dut", "Nederlands"}, {"pol", "Polski"}, {"rus", "Русский"}, {"tur", "Türkçe"}, {"jpn", "日本語"}, {"kor", "한국어"}, {"chi", "中文"}, {"cat", "Català"}, {"swe", "Svenska"}, {"dan", "Dansk"}, {"nor", "Norsk"}, {"fin", "Suomi"}, {"cze", "Čeština"}, {"hun", "Magyar"}, {"rum", "Română"}, {"gre", "Ελληνικά"}, {"ukr", "Українська"}};
static std::string canon(std::string l) { for (auto &c : l) c = char(tolower(c)); static const std::pair<const char *, const char *> alt[] = {{"en", "eng"}, {"es", "spa"}, {"pt", "por"}, {"pt-br", "pob"}, {"fr", "fre"}, {"fra", "fre"}, {"de", "ger"}, {"deu", "ger"}, {"it", "ita"}, {"nl", "dut"}, {"nld", "dut"}, {"pl", "pol"}, {"ru", "rus"}, {"tr", "tur"}, {"ja", "jpn"}, {"ko", "kor"}, {"zh", "chi"}, {"zho", "chi"}, {"ca", "cat"}, {"sv", "swe"}, {"da", "dan"}, {"no", "nor"}, {"fi", "fin"}, {"cs", "cze"}, {"ces", "cze"}, {"hu", "hun"}, {"ro", "rum"}, {"ron", "rum"}, {"el", "gre"}, {"ell", "gre"}, {"uk", "ukr"}, {"english", "eng"}, {"spanish", "spa"}}; for (auto &a : alt) if (l == a.first) return a.second; return l; }
static std::string langName(const std::string &l) { std::string c = canon(l); for (auto &x : LANGS) if (c == x.first) return x.second; return l.empty() ? "Unknown" : l; }
struct SettingsScreen : Screen {
    int sel = 0; struct Row { std::string name, value, help; std::function<void()> act; };
    std::vector<Row> rows() {
        auto &s = app.store.set; auto &acc = app.store.account; auto saved = [] { app.store.save(); app.toast("Saved. Player settings apply the next time Foyerlight starts."); };
        auto lang = [saved](std::string &t, const char *title, const char *none) { std::vector<Option> o{{none, "", [&t, saved] { t.clear(); saved(); }, t.empty()}}; int at = 0; for (auto &l : LANGS) { std::string c = l.first; if (c == t) at = int(o.size()); o.push_back({l.second, "", [&t, c, saved] { t = c; saved(); }, c == t}); } app.push(makePicker(title, o, at)); };
        return {{"Stremio account", acc.loggedIn() ? (acc.email.empty() ? "Signed in" : acc.email) : "Not signed in", acc.loggedIn() ? "Addons, library and progress sync with your account" : "Sign in to bring over your addons and library", [&acc] { if (acc.loggedIn()) app.push(makePicker("Stremio account", {{"Sync now", "", [] { app.syncDown(false); }}, {"Sign out", "", [] { app.signOut(); }}})); else app.push(std::make_shared<SignIn>()); }},
            {"Subtitle language", s.subLang.empty() ? "Off" : langName(s.subLang), "Loaded automatically when a match is found", [&s, lang] { lang(s.subLang, "Subtitle language", "Off"); }},
            {"Audio language", s.audioLang.empty() ? "Original" : langName(s.audioLang), "Preferred when a video has several", [&s, lang] { lang(s.audioLang, "Audio language", "Original"); }},
            {"Subtitle size", s.subSize < 40 ? "Small" : s.subSize < 50 ? "Medium" : "Large", "", [&s, saved] { s.subSize = s.subSize < 40 ? 44 : s.subSize < 50 ? 56 : 34; saved(); }},
            {"Hardware decoding", s.hwdec ? "On" : "Off", "Turn off if a video shows a wrong or frozen picture", [&s, saved] { s.hwdec = !s.hwdec; saved(); }},
            {"Motion blending", s.blend ? "On" : "Off", "Softens the uneven steps of 24 and 25 fps films in camera pans. Applies after a restart.", [&s, saved] { s.blend = !s.blend; saved(); }},
            {"Share while watching torrents", s.upload ? "On" : "Off", "Uploads pieces to other viewers, up to 256 KB per second. Other peers can see your IP address either way.", [&s, saved] { s.upload = !s.upload; saved(); }},
            {"Torrent connections", std::to_string(s.peers), "Fewer can help on slow Wi-Fi", [&s, saved] { s.peers = s.peers >= 60 ? 20 : s.peers + 20; saved(); }},
            {"Streaming server", s.server.empty() ? "This console" : s.server, "Optional. Let a computer running Stremio handle torrents and YouTube, like 192.168.1.20:11470", [&s] { std::string u; if (platform::keyboard("Streaming server address (empty for this console)", s.server, false, u)) { if (!u.empty() && u.find("://") == std::string::npos) u = "http://" + u; s.server = u; app.store.save(); } }},
            {"Usenet server", usenetName(s.usenet), "Your news provider, for Usenet streams. The login is saved on the SD card without encryption.", [&s] { if (s.usenet.empty()) askUsenet(); else app.push(makePicker("Usenet server", {{"Change", "", [] { askUsenet(); }}, {"Remove", "", [&s] { s.usenet.clear(); app.store.save(); app.toast("Usenet server removed"); }}})); }}};
    }
    static std::string usenetName(const std::string &u) { if (u.empty()) return "Not set"; auto a = u.rfind('@'), p = u.find("://"); std::string h = u.substr(a == std::string::npos ? p + 3 : a + 1); return h.substr(0, h.find_first_of(":/")); }
    static void askUsenet() {
        std::string h, u, p, n; if (!platform::keyboard("News server address, like news.example.com", "", false, h) || h.empty()) return;
        bool plain = h.compare(0, 7, "nntp://") == 0; if (h.find("://") != std::string::npos) h = h.substr(h.find("://") + 3); h = h.substr(0, h.find('/')); auto c = h.rfind(':'); std::string port = c == std::string::npos ? "" : h.substr(c + 1); if (c != std::string::npos) h.resize(c); if (port == "119") plain = true; if (port.empty()) port = plain ? "119" : "563";
        if (!platform::keyboard("Username", "", false, u) || !platform::keyboard("Password", "", true, p)) return; if (!platform::keyboard("Connections your plan allows, up to 8", "8", false, n)) n = "8";
        app.store.set.usenet = std::string(plain ? "nntp://" : "nntps://") + http::escape(u) + ":" + http::escape(p) + "@" + h + ":" + port + "/" + std::to_string(std::clamp(atoi(n.c_str()), 1, 8)); app.store.save(); app.toast("Usenet server saved");
    }
    void input(In &in) override { auto r = rows(); int n = int(r.size()); if (in.left) app.leaveToRail(); if (in.up && sel) sel--; if (in.down && sel < n - 1) sel++; if (in.a) r[size_t(sel)].act(); }
    std::vector<std::pair<std::string, std::string>> hints() override { return {{"A", "Change"}}; }
    void draw() override { gfx::text("Settings", 172, 56, 46, INK, true); auto r = rows(); for (size_t i = 0; i < r.size(); i++) { Rect q{172, 138 + float(i) * 84, 1690, 77}; bool f = int(i) == sel && !app.railFocused(); gfx::rect(q, f ? PANEL2 : PANEL, 18); if (f) gfx::outline(q, AMBER, 4, 18); gfx::text(r[i].name, 204, q.y + (r[i].help.empty() ? 22.f : 8.f), 28, INK, true); gfx::text(r[i].help, 204, q.y + 45, 21, DIM, false, gfx::Left, 1180); gfx::text(r[i].value, 1830, q.y + 23, 27, AMBER, false, gfx::Right, 460); auto a = r[i].act; app.hot(q, [this, i, a] { sel = int(i); a(); }); } gfx::text("Foyerlight 0.3.0. An independent player for Stremio addons, not made by Stremio.", 172, 992, 22, DIM); }
};
ScreenP makeSettings() { return std::make_shared<SettingsScreen>(); }

struct PlayerScreen : Screen {
    Stream s; std::string url; Meta m; std::string vid, title, err; float idle = 0, lastSave = 0; bool begun = false, left = false, finding = false, subsTried = false; std::vector<Subtitle> subs; std::deque<Subtitle> tryNext; int subJob = 0; bool subAsked = false; int nextState = 0; std::shared_ptr<Stream> nextPick = std::make_shared<Stream>();
    PlayerScreen(const Stream &a, std::string u, const Meta &b, std::string v, std::string t) : s(a), url(std::move(u)), m(b), vid(std::move(v)), title(std::move(t)) {}
    ~PlayerScreen() override { platform::keepAwake(false); }
    bool video() const override { return true; }
    void shown() override {
        if (begun) return; begun = true; platform::keepAwake(true); double at = 0; auto *i = app.store.find(m.id); if (i && i->videoId == vid && (i->durationMs <= 0 || i->positionMs < i->durationMs * .95)) at = i->positionMs / 1000;
        app.player.play(s, url, at, err); lastSave = app.time;
        for (auto &x : s.subtitles) subs.push_back({"", x.second, x.first});
        std::string t = m.type, v = vid; Stream st = s;
        for (auto &a : app.store.addons) if (a.supports("subtitles", t, v)) { auto out = std::make_shared<std::vector<Subtitle>>(); // each on its own, so a slow addon doesn't hold up the others
            app.jobs.run(life, [=] { *out = fetchSubtitles(a, t, v, st); }, [=] { fprintf(stderr, "subtitles: %zu found\n", out->size()); subs.insert(subs.end(), out->begin(), out->end()); }); }
    }
    // The app downloads subtitle files itself and hands mpv the text. Without a choice by the user, a broken file leads to the next match.
    void loadSubtitle(const Subtitle &x, bool asked) {
        if (asked) tryNext.clear(); subAsked = asked; int job = ++subJob; auto text = std::make_shared<std::string>(), e = std::make_shared<std::string>(); auto ok = std::make_shared<bool>(false);
        app.jobs.run(life, [=] { *ok = fetchSubtitleText(x.url, *text, *e); }, [=] {
            if (left || job != subJob) return; // something else was chosen meanwhile
            if (*ok) app.player.addSubtitle(*text, langName(x.lang), x.lang); else { fprintf(stderr, "subtitles: %s\n", e->c_str()); subtitleFailed(); } });
    }
    void subtitleFailed() { if (!tryNext.empty()) { Subtitle n = tryNext.front(); tryNext.pop_front(); loadSubtitle(n, false); } else app.toast(subAsked ? "These subtitles could not be loaded. Try another one." : "Subtitles could not be loaded. Press X to pick others."); }
    const Video *next() { for (size_t i = 0; i + 1 < m.videos.size(); i++) if (m.videos[i].id == vid && m.videos[i + 1].season) return &m.videos[i + 1]; return nullptr; }
    void save(bool push) {
        auto &p = app.player; if (!p.started || p.dur < 60 || p.pos < 5) return; auto *i = app.store.find(m.id); LibraryItem x; if (i) x = *i; else { x.removed = x.temp = true; }
        x.id = m.id; x.type = m.type; x.name = m.name; if (!m.poster.empty()) x.poster = m.poster; x.posterShape = m.posterShape; x.videoId = vid; x.positionMs = std::floor(p.pos * 1000); x.durationMs = std::floor(p.dur * 1000);
        if (p.pos > p.dur * .93) { if (auto *n = next()) { x.videoId = n->id; x.positionMs = 1; x.durationMs = 0; } else x.positionMs = 0; }
        app.saveLibraryItem(x, push); lastSave = app.time;
    }
    void leave() { if (left) return; left = true; save(true); app.frames.report(); app.player.forget(); app.player.stop(); platform::keepAwake(false); app.pop(); }
    static void sameRelease(const std::vector<Addon> &l, const std::string &from, const std::string &grp, const std::string &ty, const std::string &id, Stream &pick) { std::string e; if (!grp.empty()) for (auto &a : l) if (a.name == from && a.supports("stream", ty, id)) for (auto &x : fetchStreams(a, ty, id, e)) if (x.bingeGroup == grp && pick.kind == Stream::Unknown) pick = x; }
    void lookAhead() { // near the end: find the next episode, and start loading it once this one is complete
        auto &p = app.player; const Video *n = next(); if (!n || !p.started || p.dur < 60) return;
        if (!nextState && p.dur - p.pos < 180) { nextState = 1; auto l = app.store.addons; auto pick = nextPick; std::string ty = m.type, from = s.addon, grp = s.bingeGroup, id = n->id; app.jobs.run(life, [=] { sameRelease(l, from, grp, ty, id, *pick); }, [=] { nextState = 2; }); }
        if (nextState == 2 && nextPick->kind != Stream::Unknown && p.cached > p.dur - 3 && p.dur - p.pos < 90 && app.store.set.server.empty() && (s.infoHash.empty() || s.infoHash != nextPick->infoHash)) { nextState = 3; p.prepare(*nextPick); }
    }
    void playNext() { // same addon and release group when possible, otherwise let the user pick
        const Video *n = next(); if (!n || finding) return; finding = true; save(true); Video v = *n; std::string t = "S" + std::to_string(v.season) + " E" + std::to_string(v.episode) + "  " + v.title; auto l = app.store.addons; auto pick = std::make_shared<Stream>(); if (nextState > 1) *pick = *nextPick; std::string ty = m.type, from = s.addon, grp = s.bingeGroup;
        app.jobs.run(life, [=] { if (pick->kind == Stream::Unknown) sameRelease(l, from, grp, ty, v.id, *pick); }, [=] { left = true; app.frames.report(); app.player.stop(); app.pop(); if (pick->kind != Stream::Unknown) app.play(*pick, m, v.id, t); else app.openStreams(m, v.id, t); });
    }
    void trackMenu(const std::string &type) {
        std::vector<Option> o; bool sub = type == "sub"; int n = 0; bool any = false; for (auto &t : app.player.tracks) if (t.type == type) any |= t.selected; if (sub) o.push_back({"Off", "", [this] { subJob++; tryNext.clear(); app.player.setTrack("sub", 0); }, !any});
        for (auto &t : app.player.tracks) if (t.type == type) { int id = t.id; n++; o.push_back({t.title.empty() ? t.lang.empty() ? "Track " + std::to_string(n) : langName(t.lang) : t.title, t.title.empty() ? "" : langName(t.lang), [this, sub, type, id] { if (sub) { subJob++; tryNext.clear(); } app.player.setTrack(type, id); }, t.selected}); }
        if (sub) { std::string want = app.store.set.subLang; std::vector<Subtitle> l = subs; std::stable_sort(l.begin(), l.end(), [&](const Subtitle &a, const Subtitle &b) { bool x = canon(a.lang) == want, y = canon(b.lang) == want; return x != y ? x : langName(a.lang) < langName(b.lang); }); std::string prev; int k = 0; for (auto &x : l) { std::string nm = langName(x.lang); k = nm == prev ? k + 1 : 1; prev = nm; if (k > 8) continue; o.push_back({nm, "Addon " + std::to_string(k), [this, x, nm] { loadSubtitle(x, true); app.toast("Loading " + nm + " subtitles"); }}); }
            if (any) { double d = app.player.subDelay; o.push_back({"Show subtitles earlier", "0.5 s", [d] { app.player.setSubDelay(d - .5); }}); o.push_back({"Show subtitles later", "0.5 s", [d] { app.player.setSubDelay(d + .5); }}); } }
        if (o.empty()) { app.toast("This video has a single audio track"); return; } app.push(makePicker(sub ? "Subtitles" : "Audio", o));
    }
    void input(In &in) override {
        if (left) return; auto &p = app.player; bool was = idle < 4; if (in.any()) idle = 0; if (in.b) { if (p.started && was && !p.paused && !in.tap && p.pos > 0 && idle == 0 && hud > .5f && !p.failed) { idle = 9; return; } leave(); return; } if (!err.empty() || p.failed || !p.started) return;
        if (!p.canSeek() && (in.left || in.right || in.l || in.r)) { app.toast("This archive is compressed, so it can only be played from start to end"); in.left = in.right = in.l = in.r = false; }
        if (in.a) p.togglePause(); if (in.left) p.seekTo(p.pos - 10); if (in.right) p.seekTo(std::min(p.pos + 10, p.dur - 2)); if (in.l) p.seekTo(p.pos - 60); if (in.r) p.seekTo(std::min(p.pos + 60, p.dur - 2)); if (in.x) trackMenu("sub"); if (in.y) trackMenu("audio"); if (in.zr) playNext();
    }
    float hud = 1;
    void draw() override {
        auto &p = app.player; idle += app.dt; if (left) return; bool bad = !err.empty() || p.failed;
        if (bad) { gfx::rect({0, 0, 1920, 1080}, BG); gfx::text("This stream could not be played", 960, 450, 42, INK, true, gfx::Center); gfx::text(err.empty() ? p.error : err, 960, 520, 27, DIM, false, gfx::Center, 1500); gfx::text("Press B and try another one", 960, 570, 27, DIM, false, gfx::Center); return; }
        if (!p.started) {
            gfx::rect({0, 0, 1920, 1080}, BG); if (!m.background.empty()) app.images.draw(m.background, {0, 0, 1920, 1080}, 0, .3f); gfx::text(m.name, 960, 370, 48, INK, true, gfx::Center, 1500); gfx::text(title, 960, 440, 28, AMBER, false, gfx::Center, 1500); spinner(960, 570, 40);
            std::string l = "Opening the stream"; if (p.archive() || p.straight()) { auto t = p.archiveStatus(); l = t.step + (t.ready && t.rate > 1000 ? " at " + sizeText(t.rate) + "/s" : ""); } if (p.torrent()) { auto t = p.torrentStats(); l = !t.connected ? "Looking for peers, " + std::to_string(t.known) + " found" : !t.metadata ? "Reading the torrent from " + std::to_string(t.connected) + " peers" : "Buffering from " + std::to_string(t.connected) + " peers at " + sizeText(t.downRate) + "/s"; } gfx::text(l, 960, 660, 28, DIM, false, gfx::Center); gfx::text("B  Cancel", 1880, 1032, 24, DIM, false, gfx::Right); return;
        }
        if (!subsTried && !subs.empty() && !app.store.set.subLang.empty() && !p.tracks.empty()) { subsTried = true; bool has = false; for (auto &t : p.tracks) has |= t.type == "sub" && canon(t.lang) == app.store.set.subLang; if (!has) { for (auto &x : subs) if (canon(x.lang) == app.store.set.subLang && tryNext.size() < 4) tryNext.push_back(x); if (tryNext.empty()) subsTried = false; else { Subtitle x = tryNext.front(); tryNext.pop_front(); loadSubtitle(x, false); } } }
        if (p.subFailed) { p.subFailed = false; subtitleFailed(); }
        if (app.time - lastSave > 60) save(false);
        lookAhead();
        if (p.ended && !finding) { if (next()) playNext(); else leave(); return; }
        if (p.buffering || finding) spinner(960, 520, 46);
        p.liftSubtitles(idle < 4 || p.paused);
        hud += ((idle < 4 || p.paused ? 1.f : 0.f) - hud) * std::min(1.f, app.dt * 9); if (hud < .02f) { app.hot({0, 0, 1920, 1080}, [this] { idle = 0; }); return; } float k = hud;
        gfx::gradient({0, 0, 1920, 220}, BG.fade(.85f * k), BG.fade(.85f * k), BG.fade(0), BG.fade(0)); gfx::gradient({0, 760, 1920, 320}, BG.fade(0), BG.fade(0), BG.fade(.95f * k), BG.fade(.95f * k));
        gfx::text(m.name, 90, 56, 38, INK.fade(k), true, gfx::Left, 1200); gfx::text(title, 90, 108, 26, AMBER.fade(k), false, gfx::Left, 1200);
        if (p.torrent()) { auto t = p.torrentStats(); gfx::text(std::to_string(t.connected) + " peers   ↓ " + sizeText(t.downRate) + "/s   ↑ " + sizeText(t.upRate) + "/s", 1830, 62, 24, DIM.fade(k), false, gfx::Right); }
        if (p.archive()) { auto t = p.archiveStatus(); gfx::text((t.missing ? std::to_string(t.missing) + " missing parts   " : "") + "↓ " + sizeText(t.rate) + "/s", 1830, 62, 24, DIM.fade(k), false, gfx::Right); }
        if (!p.codec.empty()) gfx::text(p.decoder.empty() || p.decoder == "no" ? "Software decoding" : "Hardware decoding", 1830, 98, 20, DIM.fade(k), false, gfx::Right);
        float x = 90, w = 1740, y = 900, f = p.dur > 0 ? float(std::clamp(p.pos / p.dur, 0.0, 1.0)) : 0, c = p.dur > 0 ? float(std::clamp(p.cached / p.dur, 0.0, 1.0)) : 0; gfx::rect({x, y, w, 10}, INK.fade(.2f * k), 5); gfx::rect({x, y, w * std::max(f, c), 10}, INK.fade(.3f * k), 5); gfx::rect({x, y, w * f, 10}, AMBER.fade(k), 5); gfx::rect({x + w * f - 13, y - 8, 26, 26}, AMBER.fade(k), 13);
        gfx::text(clockText(p.pos), x, y + 34, 30, INK.fade(k), true); gfx::text("-" + clockText(p.dur - p.pos), x + w, y + 34, 30, DIM.fade(k), false, gfx::Right);
        std::string h = std::string("A  ") + (p.paused ? "Play" : "Pause") + "      ◀ ▶  10 s      L R  1 min      X  Subtitles      Y  Audio" + (next() ? "      ZR  Next episode" : "") + "      B  Back"; gfx::text(h, 960, 1010, 23, DIM.fade(k), false, gfx::Center);
        app.hot({0, 0, 1920, 840}, [this] { app.player.togglePause(); idle = 0; }); app.hot({60, 860, 1800, 90}, [] {}); 
    }
};
ScreenP makePlayer(const Stream &s, const std::string &u, const Meta &m, const std::string &v, const std::string &t) { return std::make_shared<PlayerScreen>(s, u, m, v, t); }
