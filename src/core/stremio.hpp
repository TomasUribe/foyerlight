// The Stremio addon protocol (manifest, catalog, meta, stream, subtitles, addon_catalog)
// and the account API (device link, password login, addon collection, library).
#pragma once
#include "json.hpp"
#include <atomic>
#include <string>
#include <utility>
#include <vector>
namespace stremio {
using Extra = std::vector<std::pair<std::string, std::string>>;

struct ExtraProp { std::string name; bool required = false; std::vector<std::string> options; };
struct Catalog {
    std::string type, id, name;
    std::vector<ExtraProp> extra;
    const ExtraProp *find(const std::string &n) const;
    bool usableWith(const Extra &given) const; // every required prop given, every given prop supported
};
struct Resource { std::string name; std::vector<std::string> types, idPrefixes; bool hasPrefixes = false; };
struct Addon {
    std::string url;   // transport URL, ends in /manifest.json
    std::string id, name, version, description, logo;
    std::vector<Resource> resources;
    std::vector<Catalog> catalogs, addonCatalogs;
    bool configurable = false, configurationRequired = false, protectedAddon = false;
    json::Value descriptor; // {transportUrl, transportName, manifest, flags}, kept verbatim for syncing
    bool supports(const std::string &resource, const std::string &type, const std::string &id) const;
    std::string resourceUrl(const std::string &resource, const std::string &type, const std::string &id, const Extra &extra = {}) const;
    std::string configureUrl() const;
};
struct Stream {
    enum Kind { Url, Torrent, YouTube, External, Archive, Usenet, Unknown };
    Kind kind = Unknown;
    std::string url;          // Url / External target
    std::string infoHash;     // 40 lowercase hex characters
    int fileIdx = -1;
    std::string fileMustInclude, filename, ytId;
    std::vector<std::string> trackers, dhtNodes, mustInclude, servers;  // servers: nntp(s) addresses for Usenet
    std::vector<std::pair<std::string, long long>> parts;               // Archive: address and size (-1 unknown) of each volume
    std::string name, title, addon, bingeGroup;
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<std::pair<std::string, std::string>> subtitles; // lang, url
    json::Value raw;
};
struct Video { std::string id, title, released, overview, thumbnail; int season = 0, episode = 0; std::vector<Stream> streams; };
struct Meta {
    std::string id, type, name, poster, posterShape, background, logo, description, releaseInfo, runtime, rating, defaultVideoId;
    std::vector<std::string> genres;
    std::vector<Video> videos;
};
struct Subtitle { std::string id, url, lang; };
struct LibraryItem { std::string id, type, name, poster, posterShape, videoId; double positionMs = 0, durationMs = 0; bool removed = false, temp = false; json::Value raw; };

std::string normalizeManifestUrl(std::string url); // accepts stremio://, missing /manifest.json, stray spaces
bool parseAddon(const std::string &url, const json::Value &manifest, Addon &out);
bool parseDescriptor(const json::Value &descriptor, Addon &out);
Stream parseStream(const json::Value &v, const std::string &addonName);
Meta parseMeta(const json::Value &v);

bool fetchAddon(const std::string &url, Addon &out, std::string &err);
std::vector<Meta> fetchCatalog(const Addon &, const Catalog &, const Extra &, std::string &err);
std::vector<Addon> fetchAddonCatalog(const Addon &, const Catalog &, std::string &err);
bool fetchMeta(const std::vector<Addon> &, const std::string &type, const std::string &id, Meta &out, std::string &err);
std::vector<Stream> fetchStreams(const Addon &, const std::string &type, const std::string &videoId, std::string &err);
std::vector<Subtitle> fetchSubtitles(const Addon &, const std::string &type, const std::string &videoId, const Stream &);
bool fetchSubtitleText(const std::string &url, std::string &utf8, std::string &err);
std::string subtitleUtf8(const std::string &raw); // UTF-16 and Western European files become UTF-8

struct LinkCode { std::string code, link; };
class Account {
public:
    std::string authKey, email;
    bool loggedIn() const { return !authKey.empty(); }
    bool login(const std::string &mail, const std::string &password, std::string &err);
    static bool createLink(LinkCode &out, std::string &err);
    // 1 = approved (authKey set), 0 = still waiting, -1 = failed or expired
    int pollLink(const LinkCode &code, std::string &err);
    void logout();
    bool pullAddons(std::vector<Addon> &out, std::string &err);
    bool pushAddons(const std::vector<Addon> &addons, std::string &err);
    bool pullLibrary(std::vector<LibraryItem> &out, std::string &err);
    bool pushLibraryItem(const LibraryItem &item, std::string &err);
private:
    bool call(const std::string &method, json::Value body, json::Value &result, std::string &err);
};
std::string isoNow();
}
