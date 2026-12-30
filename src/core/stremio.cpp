#include "stremio.hpp"
#include "http.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <cstring>
namespace stremio {
using json::Value;
#if defined(FOYERLIGHT_TEST) // emulator builds talk to tests/account.py
static std::string server(const char *) { return "http://127.0.0.1:7991/"; }
#elif defined(__SWITCH__)
static std::string server(const char *real) { return real; }
#else
static std::string server(const char *real) { auto *t = getenv("FOYERLIGHT_ACCOUNT_SERVER"); return t ? t : real; }
#endif
static const std::string kApi = server("https://api.strem.io/api/"), kLink = server("https://link.stremio.com/api/v2/");

static bool starts(const std::string &s, const char *p) { return s.compare(0, strlen(p), p) == 0; }
static std::vector<std::string> strings(const Value &v) {
    std::vector<std::string> o;
    for (auto &i : v.items()) if (i.isString() || i.type() == Value::Number) o.push_back(i.str());
    return o;
}
static bool has(const std::vector<std::string> &v, const std::string &s) { return std::find(v.begin(), v.end(), s) != v.end(); }

const ExtraProp *Catalog::find(const std::string &n) const {
    for (auto &e : extra) if (e.name == n) return &e;
    return nullptr;
}
bool Catalog::usableWith(const Extra &given) const {
    for (auto &e : extra) if (e.required && std::none_of(given.begin(), given.end(), [&](auto &g) { return g.first == e.name; })) return false;
    for (auto &g : given) if (!find(g.first)) return false;
    return true;
}
bool Addon::supports(const std::string &r, const std::string &type, const std::string &id) const {
    for (auto &x : resources) {
        if (x.name != r || !has(x.types, type)) continue;
        if (!x.hasPrefixes) return true;
        for (auto &p : x.idPrefixes) if (id.compare(0, p.size(), p) == 0) return true;
    }
    return false;
}
static std::string baseOf(const std::string &url) { return url.substr(0, url.rfind("/manifest.json")); }
static std::string queryOf(const std::string &url) { auto q = url.find('?'); return q == std::string::npos ? "" : url.substr(q); }
std::string Addon::resourceUrl(const std::string &r, const std::string &type, const std::string &id, const Extra &extra) const {
    std::string u = baseOf(url) + "/" + r + "/" + http::escape(type) + "/" + http::escape(id);
    if (!extra.empty()) {
        u += '/';
        for (size_t i = 0; i < extra.size(); i++) { if (i) u += '&'; u += http::escape(extra[i].first) + "=" + http::escape(extra[i].second); }
    }
    return u + ".json" + queryOf(url);
}
std::string Addon::configureUrl() const { return baseOf(url) + "/configure"; }

std::string normalizeManifestUrl(std::string u) {
    while (!u.empty() && isspace((unsigned char)u.front())) u.erase(0, 1);
    while (!u.empty() && isspace((unsigned char)u.back())) u.pop_back();
    if (u.empty()) return u;
    if (starts(u, "stremio://")) u = "https://" + u.substr(10);
    else if (u.find("://") == std::string::npos) u = "https://" + u;
    std::string q; auto p = u.find_first_of("?#");
    if (p != std::string::npos) { if (u[p] == '?') q = u.substr(p, u.find('#', p) - p); u.resize(p); }
    if (u.size() < 14 || u.compare(u.size() - 14, 14, "/manifest.json")) {
        while (!u.empty() && u.back() == '/') u.pop_back();
        if (u.size() > 10 && u.compare(u.size() - 10, 10, "/configure") == 0) u.resize(u.size() - 10);
        u += "/manifest.json";
    }
    return u + q;
}
static std::vector<Catalog> parseCatalogs(const Value &v) {
    std::vector<Catalog> out;
    for (auto &c : v.items()) {
        Catalog k; k.type = c["type"].str(); k.id = c["id"].str(); k.name = c["name"].str(k.id);
        if (c["extra"].isArray()) {
            for (auto &e : c["extra"].items()) k.extra.push_back({e["name"].str(), e["isRequired"].boolean(), strings(e["options"])});
        } else { // older manifests
            auto req = strings(c["extraRequired"]);
            for (auto &s : strings(c["extraSupported"])) k.extra.push_back({s, has(req, s), s == "genre" ? strings(c["genres"]) : std::vector<std::string>{}});
            for (auto &s : req) if (!k.find(s)) k.extra.push_back({s, true, s == "genre" ? strings(c["genres"]) : std::vector<std::string>{}});
        }
        if (!k.type.empty() && !k.id.empty()) out.push_back(std::move(k));
    }
    return out;
}
bool parseAddon(const std::string &url, const Value &m, Addon &a) {
    if (!m["id"].isString() || !m["name"].isString()) return false;
    a.url = url; a.id = m["id"].str(); a.name = m["name"].str(); a.version = m["version"].str();
    a.description = m["description"].str(); a.logo = m["logo"].str(m["icon"].str());
    a.resources.clear();
    auto types = strings(m["types"]);
    for (auto &r : m["resources"].items()) {
        Resource x; const Value *pfx = &m["idPrefixes"];
        if (r.isString()) { x.name = r.str(); x.types = types; }
        else {
            x.name = r["name"].str(); x.types = r["types"].isArray() ? strings(r["types"]) : types;
            if (r["idPrefixes"].isArray()) pfx = &r["idPrefixes"];
            else if (r["types"].isArray()) pfx = &r["idPrefixes"]; // full form without prefixes: any id
        }
        x.hasPrefixes = pfx->isArray() && !pfx->items().empty();
        x.idPrefixes = strings(*pfx);
        a.resources.push_back(std::move(x));
    }
    a.catalogs = parseCatalogs(m["catalogs"]);
    a.addonCatalogs = parseCatalogs(m["addonCatalogs"]);
    a.configurable = m["behaviorHints"]["configurable"].boolean();
    a.configurationRequired = m["behaviorHints"]["configurationRequired"].boolean();
    if (!a.descriptor.isObject()) {
        a.descriptor.set("transportUrl", url); a.descriptor.set("transportName", "http");
        a.descriptor.set("manifest", m); a.descriptor.set("flags", Value::object());
    }
    return true;
}
bool parseDescriptor(const Value &d, Addon &a) {
    std::string u = d["transportUrl"].str();
    if (!starts(u, "http://") && !starts(u, "https://")) return false;
    if (u.find("/manifest.json") == std::string::npos) return false; // pre-2018 transport
    a.descriptor = d; a.protectedAddon = d["flags"]["protected"].boolean();
    return parseAddon(u, d["manifest"], a);
}
static std::string lower(std::string s) { for (auto &c : s) c = char(tolower((unsigned char)c)); return s; }
Stream parseStream(const Value &v, const std::string &addon) {
    Stream s; s.raw = v; s.addon = addon;
    s.name = v["name"].str(addon);
    s.title = v["description"].str(v["title"].str());
    const Value &h = v["behaviorHints"];
    s.bingeGroup = h["bingeGroup"].str(); s.filename = h["filename"].str();
    for (auto &m : h["proxyHeaders"]["request"].members()) s.headers.push_back({m.first, m.second.str()});
    for (auto &x : v["subtitles"].items()) if (x["url"].isString()) s.subtitles.push_back({x["lang"].str("und"), x["url"].str()});
    auto addSource = [&](const std::string &src) {
        if (starts(src, "tracker:")) s.trackers.push_back(src.substr(8));
        else if (starts(src, "dht:")) s.dhtNodes.push_back(src.substr(4));
        else if (starts(src, "udp://") || starts(src, "http")) s.trackers.push_back(src);
    };
    for (auto &x : strings(v["sources"])) addSource(x);
    for (auto &x : strings(v["announce"])) addSource(x);
    std::string url = v["url"].str();
    if (v["infoHash"].isString()) {
        s.kind = Stream::Torrent; s.infoHash = lower(v["infoHash"].str());
        s.fileIdx = int(v["fileIdx"].num(-1));
        const Value &must = v["fileMustInclude"];
        s.fileMustInclude = must.isArray() && !must.items().empty() ? must.items()[0].str() : must.str();
    } else if (starts(lower(url), "magnet:")) { s.kind = Stream::Torrent; s.url = url; }
    else if (!url.empty()) { s.kind = Stream::Url; s.url = url; }
    else if (v["ytId"].isString()) { s.kind = Stream::YouTube; s.ytId = v["ytId"].str(); }
    else if (v["externalUrl"].isString()) { s.kind = Stream::External; s.url = v["externalUrl"].str(); }
    else if (v["nzbUrl"].isString()) { s.kind = Stream::Usenet; s.url = v["nzbUrl"].str(); s.servers = strings(v["servers"]); }
    else if (v["ftpUrl"].isString()) { s.kind = Stream::Url; s.url = v["ftpUrl"].str(); }
    else for (auto k : {"rarUrls", "zipUrls", "7zipUrls", "tgzUrls", "tarUrls"}) if (v[k].isArray() && !v[k].items().empty()) {
        s.kind = Stream::Archive; s.parts.clear();
        for (auto &x : v[k].items()) { // {url, bytes}, [url, bytes] and a bare address are all in use
            std::string u = x.isString() ? x.str() : x.isArray() ? x.items().empty() ? "" : x.items()[0].str() : x["url"].str(); double n = x.isArray() ? x.items().size() > 1 ? x.items()[1].num(-1) : -1 : x["bytes"].num(-1);
            if (!u.empty()) s.parts.push_back({u, (long long)n});
        }
    }
    if (s.kind == Stream::Archive || s.kind == Stream::Usenet) { s.fileIdx = int(v["fileIdx"].num(-1)); const Value &must = v["fileMustInclude"]; s.mustInclude = must.isArray() ? strings(must) : must.str().empty() ? std::vector<std::string>{} : std::vector<std::string>{must.str()}; }
    return s;
}
Meta parseMeta(const Value &v) {
    Meta m; m.id = v["id"].str(v["imdb_id"].str()); m.type = v["type"].str(); m.name = v["name"].str();
    m.poster = v["poster"].str(); m.posterShape = v["posterShape"].str("poster"); m.background = v["background"].str(); m.logo = v["logo"].str();
    m.description = v["description"].str(); m.releaseInfo = v["releaseInfo"].str(v["year"].str());
    m.runtime = v["runtime"].str(); m.rating = v["imdbRating"].str();
    m.genres = strings(v["genres"].isArray() ? v["genres"] : v["genre"]);
    m.defaultVideoId = v["behaviorHints"]["defaultVideoId"].str();
    for (auto &x : v["videos"].items()) {
        Video d; d.id = x["id"].str(); d.title = x["title"].str(x["name"].str()); d.released = x["released"].str(x["firstAired"].str()).substr(0, 10);
        d.overview = x["overview"].str(x["description"].str()); d.thumbnail = x["thumbnail"].str();
        d.season = int(x["season"].num()); d.episode = int(x["episode"].num(x["number"].num()));
        for (auto &s : x["streams"].items()) d.streams.push_back(parseStream(s, m.name));
        if (!d.id.empty()) m.videos.push_back(std::move(d));
    }
    std::stable_sort(m.videos.begin(), m.videos.end(), [](const Video &a, const Video &b) {
        int sa = a.season ? a.season : 1 << 20, sb = b.season ? b.season : 1 << 20; // specials last
        return sa != sb ? sa < sb : a.episode < b.episode;
    });
    return m;
}
static bool getJson(const std::string &url, Value &v, std::string &err) {
    auto r = http::get(url);
    if (!r.ok()) { err = r.status ? "HTTP " + std::to_string(r.status) : r.error; return false; }
    if (!json::parse(r.body, v)) { err = "The addon sent an invalid reply"; return false; }
    return true;
}
bool fetchAddon(const std::string &url, Addon &out, std::string &err) {
    std::string u = normalizeManifestUrl(url); Value v;
    if (u.empty()) { err = "Empty address"; return false; }
    if (!getJson(u, v, err)) return false;
    out = Addon();
    if (!parseAddon(u, v, out)) { err = "That address is not a Stremio addon"; return false; }
    return true;
}
std::vector<Meta> fetchCatalog(const Addon &a, const Catalog &c, const Extra &e, std::string &err) {
    std::vector<Meta> out; Value v;
    if (getJson(a.resourceUrl("catalog", c.type, c.id, e), v, err))
        for (auto &m : v["metas"].items()) { auto x = parseMeta(m); if (x.type.empty()) x.type = c.type; if (!x.id.empty()) out.push_back(std::move(x)); }
    return out;
}
std::vector<Addon> fetchAddonCatalog(const Addon &a, const Catalog &c, std::string &err) {
    std::vector<Addon> out; Value v;
    if (getJson(a.resourceUrl("addon_catalog", c.type, c.id), v, err))
        for (auto &d : v["addons"].items()) { Addon x; if (parseDescriptor(d, x)) out.push_back(std::move(x)); }
    return out;
}
bool fetchMeta(const std::vector<Addon> &addons, const std::string &type, const std::string &id, Meta &out, std::string &err) {
    err = "No installed addon has details for this title";
    for (auto &a : addons) {
        if (!a.supports("meta", type, id)) continue;
        Value v; if (!getJson(a.resourceUrl("meta", type, id), v, err)) continue;
        if (!v["meta"].isObject()) continue;
        out = parseMeta(v["meta"]); if (out.id.empty()) out.id = id; if (out.type.empty()) out.type = type;
        err.clear(); return true;
    }
    return false;
}
std::vector<Stream> fetchStreams(const Addon &a, const std::string &type, const std::string &id, std::string &err) {
    std::vector<Stream> out; Value v;
    if (getJson(a.resourceUrl("stream", type, id), v, err)) for (auto &s : v["streams"].items()) out.push_back(parseStream(s, a.name));
    return out;
}
std::vector<Subtitle> fetchSubtitles(const Addon &a, const std::string &type, const std::string &id, const Stream &s) {
    Extra e; const Value &h = s.raw["behaviorHints"];
    if (h["videoHash"].isString()) e.push_back({"videoHash", h["videoHash"].str()});
    if (h["videoSize"].type() == Value::Number) e.push_back({"videoSize", h["videoSize"].str()});
    if (!s.filename.empty()) e.push_back({"filename", s.filename});
    std::vector<Subtitle> out; Value v; std::string err;
    if (getJson(a.resourceUrl("subtitles", type, id, e), v, err))
        for (auto &x : v["subtitles"].items()) if (x["url"].isString()) out.push_back({x["id"].str(), x["url"].str(), x["lang"].str("und")});
    return out;
}

static void putUtf8(std::string &o, uint32_t c) {
    if (c < 0x80) o += char(c); else if (c < 0x800) { o += char(0xC0 | c >> 6); o += char(0x80 | (c & 63)); }
    else if (c < 0x10000) { o += char(0xE0 | c >> 12); o += char(0x80 | (c >> 6 & 63)); o += char(0x80 | (c & 63)); }
    else { o += char(0xF0 | c >> 18); o += char(0x80 | (c >> 12 & 63)); o += char(0x80 | (c >> 6 & 63)); o += char(0x80 | (c & 63)); }
}
static bool isUtf8(const std::string &s) {
    for (size_t i = 0; i < s.size();) { unsigned char c = (unsigned char)s[i]; size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        if (!n || i + n > s.size()) return false; for (size_t k = 1; k < n; k++) if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false; i += n; }
    return true;
}
std::string subtitleUtf8(const std::string &s) {
    auto u = [&](size_t i) { return uint32_t((unsigned char)s[i]); }; std::string o;
    if (s.size() >= 2 && ((u(0) == 0xFF && u(1) == 0xFE) || (u(0) == 0xFE && u(1) == 0xFF))) {
        size_t hi = u(0) == 0xFF ? 1 : 0; auto at = [&](size_t i) { return u(i + hi) << 8 | u(i + 1 - hi); };
        for (size_t i = 2; i + 1 < s.size(); i += 2) { uint32_t c = at(i); if (c >= 0xD800 && c < 0xDC00 && i + 3 < s.size()) { uint32_t d = at(i + 2); if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i += 2; } } putUtf8(o, c >= 0xD800 && c < 0xE000 ? 0xFFFD : c); }
        return o;
    }
    if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) return s.substr(3);
    if (isUtf8(s)) return s;
    static const uint16_t win[32] = {0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};
    for (unsigned char c : s) putUtf8(o, c >= 0x80 && c < 0xA0 ? win[c - 0x80] : c); // Windows-1252, the usual one for old files
    return o;
}
bool fetchSubtitleText(const std::string &url, std::string &out, std::string &err) {
    auto r = http::get(url, 25, 8u << 20); if (!r.status) { err = r.error; return false; }
    if (!r.ok()) { err = "HTTP " + std::to_string(r.status); return false; }
    out = subtitleUtf8(r.body); auto p = out.find_first_not_of(" \t\r\n"); std::string head = p == std::string::npos ? "" : out.substr(p, 9); for (auto &c : head) c = char(tolower((unsigned char)c));
    if (head.empty() || head.compare(0, 5, "<html") == 0 || head == "<!doctype" || out.find('\0') != std::string::npos) { err = "not a subtitle file"; return false; }
    return true;
}

// ---- account -------------------------------------------------------------
bool Account::call(const std::string &method, Value body, Value &result, std::string &err) {
    auto r = http::postJson(kApi + method, body.dump()); Value v;
    if (!r.status) { err = r.error; return false; }
    if (!json::parse(r.body, v)) { err = "Stremio replied with HTTP " + std::to_string(r.status); return false; }
    if (v["error"].isObject()) { err = v["error"]["message"].str("Stremio refused the request"); return false; }
    result = v["result"]; return true;
}
bool Account::login(const std::string &mail, const std::string &pw, std::string &err) {
    Value b, r; b.set("type", "Login"); b.set("email", mail); b.set("password", pw); b.set("facebook", false);
    if (!call("login", b, r, err)) return false;
    if (!r["authKey"].isString()) { err = "Stremio sent no session key"; return false; }
    authKey = r["authKey"].str(); email = r["user"]["email"].str(mail); return true;
}
bool Account::createLink(LinkCode &out, std::string &err) {
    Value v; if (!getJson(kLink + "create?type=Create", v, err)) return false;
    out.code = v["result"]["code"].str(); out.link = v["result"]["link"].str();
    if (out.code.empty()) { err = "Stremio sent no link code"; return false; }
    return true;
}
int Account::pollLink(const LinkCode &c, std::string &err) {
    auto r = http::get(kLink + "read?type=Read&code=" + http::escape(c.code)); Value v;
    if (!r.status) return 0; // network hiccup: keep waiting
    if (!json::parse(r.body, v)) { err = "Unexpected reply from Stremio"; return -1; }
    std::string key = v["result"]["authKey"].str();
    if (key.empty()) return 0; // not approved yet; the caller limits how long it waits
    authKey = key;
    Value b, u; b.set("type", "GetUser"); b.set("authKey", authKey); std::string ignored;
    if (call("getUser", b, u, ignored)) email = u["email"].str();
    return 1;
}
void Account::logout() {
    Value b, r; std::string e; b.set("type", "Logout"); b.set("authKey", authKey); call("logout", b, r, e);
    authKey.clear(); email.clear();
}
bool Account::pullAddons(std::vector<Addon> &out, std::string &err) {
    Value b, r; b.set("type", "AddonCollectionGet"); b.set("authKey", authKey); b.set("update", true);
    if (!call("addonCollectionGet", b, r, err)) return false;
    if (!r["addons"].isArray()) { err = "Stremio sent no addon list"; return false; }
    out.clear();
    for (auto &d : r["addons"].items()) {
        Addon a;
        bool ok = parseDescriptor(d, a);
        if (!ok && d["transportUrl"].str().find("/manifest.json") != std::string::npos) { // the stored manifest is missing or damaged: ask the addon itself
            Addon fresh; std::string e; if (fetchAddon(d["transportUrl"].str(), fresh, e)) { Value n = d; n.set("manifest", fresh.descriptor["manifest"]); a = Addon(); ok = parseDescriptor(n, a); }
        }
        if (!ok) { a = Addon(); a.descriptor = d; a.name = d["manifest"]["name"].str("Unsupported addon"); } // keep it so a push never drops it
        out.push_back(std::move(a));
    }
    return true;
}
bool Account::pushAddons(const std::vector<Addon> &addons, std::string &err) {
    Value b, r, l = Value::array(); for (auto &a : addons) l.push(a.descriptor);
    b.set("type", "AddonCollectionSet"); b.set("authKey", authKey); b.set("addons", l);
    return call("addonCollectionSet", b, r, err);
}
bool Account::pullLibrary(std::vector<LibraryItem> &out, std::string &err) {
    Value b, r; b.set("authKey", authKey); b.set("collection", "libraryItem"); b.set("ids", Value::array()); b.set("all", true);
    if (!call("datastoreGet", b, r, err)) return false;
    out.clear();
    for (auto &d : r.items()) {
        LibraryItem i; i.raw = d; i.id = d["_id"].str(); i.type = d["type"].str(); i.name = d["name"].str();
        i.poster = d["poster"].str(); i.posterShape = d["posterShape"].str("poster");
        i.removed = d["removed"].boolean(); i.temp = d["temp"].boolean();
        i.videoId = d["state"]["video_id"].str(); i.positionMs = d["state"]["timeOffset"].num(); i.durationMs = d["state"]["duration"].num();
        if (!i.id.empty()) out.push_back(std::move(i));
    }
    std::sort(out.begin(), out.end(), [](const LibraryItem &a, const LibraryItem &b) { return a.raw["_mtime"].str() > b.raw["_mtime"].str(); });
    return true;
}
bool Account::pushLibraryItem(const LibraryItem &i, std::string &err) {
    Value d = i.raw.isObject() ? i.raw : Value::object(), st = d["state"].isObject() ? d["state"] : Value::object();
    std::string now = isoNow();
    if (!d["_ctime"].isString()) d.set("_ctime", now);
    d.set("_id", i.id); d.set("type", i.type); d.set("name", i.name);
    d.set("poster", i.poster.empty() ? Value() : Value(i.poster)); d.set("posterShape", i.posterShape.empty() ? "poster" : i.posterShape);
    d.set("removed", i.removed); d.set("temp", i.temp); d.set("_mtime", now);
    if (!d["behaviorHints"].isObject()) d.set("behaviorHints", Value::object());
    const std::pair<const char *, Value> defs[] = {{"timeWatched", 0}, {"overallTimeWatched", 0}, {"timesWatched", 0}, {"flaggedWatched", 0}, {"watched", ""}, {"noNotif", false}};
    for (auto &f : defs) if (st[f.first].isNull()) st.set(f.first, f.second);
    st.set("lastWatched", now); st.set("video_id", i.videoId);
    st.set("timeOffset", (long long)i.positionMs); st.set("duration", (long long)i.durationMs);
    d.set("state", st);
    Value b, r, ch = Value::array(); ch.push(d);
    b.set("authKey", authKey); b.set("collection", "libraryItem"); b.set("changes", ch);
    return call("datastorePut", b, r, err);
}
std::string isoNow() {
    time_t t = time(nullptr); struct tm g; gmtime_r(&t, &g); char b[32];
    strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%S.000Z", &g); return b;
}
}
