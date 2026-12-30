#include "../src/core/http.hpp"
#include "../src/core/stremio.hpp"
#include <cstdio>
#include <cstring>
using namespace stremio;
static int fails = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)
static json::Value J(const char *s) { json::Value v; CHECK(json::parse(s, v)); return v; }
int main(int argc, char **argv) {
    CHECK(subtitleUtf8("\xEF\xBB\xBFhi") == "hi" && subtitleUtf8("\xC3\xB1") == "\xC3\xB1" && subtitleUtf8("a\xF1o \x93") == "a\xC3\xB1o \xE2\x80\x9C");
    CHECK(subtitleUtf8(std::string("\xFF\xFE\xF1\0\x3D\xD8\x00\xDE", 8)) == "\xC3\xB1\xF0\x9F\x98\x80" && subtitleUtf8(std::string("\xFE\xFF\0\xF1", 4)) == "\xC3\xB1");
    { std::string t, e; CHECK(!fetchSubtitleText("http://127.0.0.1:9/x", t, e) && !e.empty()); }
    json::Value v;
    CHECK(json::parse(R"({"a":[1,2.5,"\u00e9\ud83c\udfac"],"b":null})", v));
    CHECK(v["a"].items()[2].str() == "\xC3\xA9\xF0\x9F\x8E\xAC"); CHECK(v["x"]["y"].isNull());
    json::Value w; CHECK(json::parse(v.dump(), w) && w.dump() == v.dump());
    for (auto bad : {"{", "[1,]", "{\"a\"}", "\"x", "tru", "1 2", ""}) CHECK(!json::parse(bad, v));

    CHECK(normalizeManifestUrl(" stremio://a.b/cfg/manifest.json ") == "https://a.b/cfg/manifest.json");
    CHECK(normalizeManifestUrl("a.b/x/configure") == "https://a.b/x/manifest.json");
    CHECK(normalizeManifestUrl("http://a.b/manifest.json?k=1") == "http://a.b/manifest.json?k=1");

    Addon a;
    CHECK(parseAddon("https://a.b/c/manifest.json", J(R"({"id":"x","name":"X","types":["movie"],"idPrefixes":["tt"],"resources":["catalog",{"name":"stream","types":["series"],"idPrefixes":["kitsu:"]},{"name":"meta","types":["tv"]}],
      "catalogs":[{"type":"movie","id":"s","extra":[{"name":"search","isRequired":true}]},{"type":"movie","id":"old","extraSupported":["genre","skip"],"extraRequired":["genre"],"genres":["Drama"]}]})"), a));
    CHECK(a.supports("stream", "series", "kitsu:1:2")); CHECK(!a.supports("stream", "series", "tt1")); CHECK(!a.supports("stream", "movie", "kitsu:1"));
    CHECK(a.supports("meta", "tv", "anything"));
    CHECK(!a.catalogs[0].usableWith({})); CHECK(a.catalogs[0].usableWith({{"search", "q"}})); CHECK(!a.catalogs[0].usableWith({{"search", "q"}, {"genre", "z"}}));
    CHECK(a.catalogs[1].find("genre")->options.size() == 1); CHECK(!a.catalogs[1].usableWith({}));
    CHECK(a.resourceUrl("catalog", "movie", "s", {{"search", "a b&c"}, {"skip", "100"}}) == "https://a.b/c/catalog/movie/s/search=a%20b%26c&skip=100.json");
    CHECK(a.resourceUrl("stream", "series", "tt1:1:2") == "https://a.b/c/stream/series/tt1%3A1%3A2.json");

    auto s = parseStream(J(R"({"infoHash":"ABCDEF0123456789ABCDEF0123456789ABCDEF01","fileIdx":2,"sources":["tracker:udp://t:1","dht:abc"],"title":"T"})"), "A");
    CHECK(s.kind == Stream::Torrent && s.fileIdx == 2 && s.trackers.size() == 1 && s.dhtNodes.size() == 1 && s.infoHash[0] == 'a');
    s = parseStream(J(R"({"url":"https://x/y.mkv","behaviorHints":{"proxyHeaders":{"request":{"Referer":"https://r"}}},"subtitles":[{"lang":"eng","url":"u"}]})"), "A");
    CHECK(s.kind == Stream::Url && s.headers.size() == 1 && s.subtitles.size() == 1);
    CHECK(parseStream(J(R"({"ytId":"q"})"), "A").kind == Stream::YouTube); CHECK(parseStream(J(R"({"externalUrl":"q"})"), "A").kind == Stream::External);
    CHECK(parseStream(J(R"({"nzbUrl":"q"})"), "A").kind == Stream::Usenet); CHECK(parseStream(J(R"({"url":"magnet:?xt=q"})"), "A").kind == Stream::Torrent);
    auto m = parseMeta(J(R"({"id":"tt","type":"series","name":"N","videos":[{"id":"s0","season":0,"episode":1},{"id":"b","season":1,"episode":2},{"id":"a","season":1,"number":1}]})"));
    CHECK(m.videos[0].id == "a" && m.videos[2].id == "s0");

    if (argc > 1 && !strcmp(argv[1], "--live")) {
        http::init(); std::string err; Addon c, o;
        CHECK(fetchAddon("v3-cinemeta.strem.io", c, err)); CHECK(fetchAddon("https://opensubtitles-v3.strem.io/manifest.json", o, err));
        auto cat = fetchCatalog(c, c.catalogs[0], {}, err); printf("live catalog: %zu %s\n", cat.size(), err.c_str()); CHECK(!cat.empty());
        cat = fetchCatalog(c, c.catalogs[0], {{"search", "sintel"}}, err); CHECK(!cat.empty());
        Meta mm; CHECK(fetchMeta({c}, "movie", "tt1727587", mm, err)); printf("live meta: %s (%s)\n", mm.name.c_str(), mm.releaseInfo.c_str());
        { std::string t, e; auto l = fetchSubtitles(o, "movie", "tt0133093", Stream()); CHECK(!l.empty() && fetchSubtitleText(l[0].url, t, e) && t.find("-->") != std::string::npos); }
        printf("live subtitles: %zu\n", fetchSubtitles(o, "movie", "tt1727587", Stream()).size());
        size_t n = 0; for (auto &k : c.addonCatalogs) if (k.id == "community") { n = fetchAddonCatalog(c, k, err).size(); break; }
        printf("live community addons: %zu %s\n", n, err.c_str()); CHECK(n > 0);
        LinkCode lc; CHECK(Account::createLink(lc, err)); Account ac; printf("link code issued: %d, poll before approval: %d\n", !lc.code.empty(), ac.pollLink(lc, err));
        CHECK(!ac.login("nobody@example.invalid", "wrong", err)); printf("bad login says: %s\n", err.c_str());
        std::vector<Addon> l; ac.authKey = "invalid"; CHECK(!ac.pullAddons(l, err)); printf("bad session says: %s\n", err.c_str());
    }
    printf(fails ? "%d FAILED\n" : "core tests passed\n", fails); return fails != 0;
}
