// Usenet: NZB files, NNTP connections (plain or TLS, through curl) and yEnc decoding.
#include "blocks.hpp"
#include "../core/http.hpp"
#include <algorithm>
#include <chrono>
#include <curl/curl.h>
#include <cstring>
#include <poll.h>
#include <thread>
#include <zlib.h>
namespace media {
static std::string xmlText(std::string s) {
    static const std::pair<const char *, const char *> e[] = {{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&#34;", "\""}, {"&#39;", "'"}, {"&amp;", "&"}};
    for (auto &x : e) for (size_t p = 0; (p = s.find(x.first, p)) != std::string::npos; p++) s.replace(p, strlen(x.first), x.second);
    return s;
}
static std::string attr(const std::string &tag, const char *name) {
    std::string k = std::string(name) + "="; size_t p = 0;
    while ((p = tag.find(k, p)) != std::string::npos) { if (p && isspace((unsigned char)tag[p - 1]) && p + k.size() < tag.size()) { char q = tag[p + k.size()]; size_t a = p + k.size() + 1, b = tag.find(q, a); return (q == '"' || q == '\'') && b != std::string::npos ? xmlText(tag.substr(a, b - a)) : ""; } p++; }
    return "";
}
static std::string nameIn(const std::string &s) { // the usual form is: [01/20] - "file.part01.rar" yEnc (1/137)
    auto a = s.find('"'), b = s.rfind('"'); if (a != std::string::npos && b > a + 1) return s.substr(a + 1, b - a - 1);
    size_t end = s.find(" yEnc"); std::string t = s.substr(0, end); while (!t.empty() && t.back() == ' ') t.pop_back();
    auto sp = t.rfind(' '); return sp == std::string::npos ? t : t.substr(sp + 1);
}
bool parseNzb(const std::string &x, std::vector<NzbFile> &out) {
    out.clear(); size_t p = 0;
    while ((p = x.find("<file", p)) != std::string::npos) {
        size_t te = x.find('>', p), end = x.find("</file>", p); if (te == std::string::npos) break;
        end = std::min(end, x.size()); NzbFile f; f.subject = attr(x.substr(p, te - p), "subject"); f.name = nameIn(f.subject); std::vector<std::pair<int, std::string>> seg;
        for (size_t s = te; (s = x.find("<segment", s)) < end;) {
            size_t a = x.find('>', s), b = a == std::string::npos ? a : x.find('<', a); if (b == std::string::npos) break;
            if (x[s + 8] != 's') { std::string tag = x.substr(s, a - s), id = xmlText(x.substr(a + 1, b - a - 1)); id.erase(std::remove_if(id.begin(), id.end(), [](unsigned char c) { return c <= ' ' || c == '<' || c == '>'; }), id.end()); // ids go into a command line
                if (!id.empty()) { seg.push_back({atoi(attr(tag, "number").c_str()), id}); f.bytes += atoll(attr(tag, "bytes").c_str()); } }
            s = b;
        }
        std::stable_sort(seg.begin(), seg.end(), [](auto &a, auto &b) { return a.first < b.first; });
        int last = 0; for (auto &s : seg) { if (s.first == last && last) continue; while (last + 1 < s.first && last < 100000) { f.ids.push_back(""); last++; } f.ids.push_back(s.second); last = s.first; } // "": listed as missing
        if (!f.ids.empty()) out.push_back(std::move(f));
        p = end;
    }
    return !out.empty();
}
bool parseNewsServer(const std::string &u, NewsServer &o) {
    o = NewsServer(); size_t p;
    if (u.compare(0, 8, "nntps://") == 0) p = 8; else if (u.compare(0, 7, "nntp://") == 0) { p = 7; o.tls = false; o.port = 119; } else return false;
    std::string r = u.substr(p); auto at = r.rfind('@');
    if (at != std::string::npos) { std::string c = r.substr(0, at); auto k = c.find(':'); o.user = http::unescape(c.substr(0, k)); if (k != std::string::npos) o.pass = http::unescape(c.substr(k + 1)); r = r.substr(at + 1); }
    auto s = r.find('/'); if (s != std::string::npos) { int n = atoi(r.c_str() + s + 1); if (n > 0) o.connections = n; r.resize(s); }
    auto k = r.rfind(':'); if (k != std::string::npos) { o.port = atoi(r.c_str() + k + 1); r.resize(k); }
    for (auto *f : {&o.user, &o.pass, &r}) if (f->find_first_of("\r\n") != std::string::npos) return false;
    o.host = r; return !r.empty() && o.port > 0 && o.port < 65536;
}
bool decodeYenc(const std::string &a, Block &out, int64_t &fileSize, std::string &name) {
    auto num = [](const std::string &l, const char *k) -> int64_t { auto p = l.find(k); return p == std::string::npos ? -1 : atoll(l.c_str() + p + strlen(k)); };
    size_t p = 0; bool started = false, ended = false; uint32_t want = 0; bool hasCrc = false, part = false; int64_t begin = 1, stop = -1; out.data.clear(); out.data.reserve(a.size());
    while (p < a.size()) {
        size_t e = a.find('\n', p); if (e == std::string::npos) e = a.size(); size_t s = p, t = e; p = e + 1; if (t > s && a[t - 1] == '\r') t--;
        if (t - s > 1 && a[s] == '.' && a[s + 1] == '.') s++; // dot-stuffing
        if (t - s >= 2 && a[s] == '=' && a[s + 1] == 'y') {
            std::string l = a.substr(s, t - s);
            if (l.compare(0, 8, "=ybegin ") == 0) { started = true; part = num(l, " part=") >= 0; fileSize = num(l, " size="); auto n = l.find(" name="); if (n != std::string::npos) name = l.substr(n + 6); }
            else if (l.compare(0, 7, "=ypart ") == 0) { part = true; begin = num(l, " begin="); stop = num(l, " end="); }
            else if (l.compare(0, 6, "=yend ") == 0) { ended = true; auto c = l.find(part ? " pcrc32=" : " crc32="); if (c != std::string::npos) { want = uint32_t(strtoul(l.c_str() + l.find('=', c) + 1, nullptr, 16)); hasCrc = true; } break; }
            continue;
        }
        if (!started) continue;
        for (size_t i = s; i < t; i++) { unsigned char c = (unsigned char)a[i]; if (c == '=' && i + 1 < t) c = (unsigned char)(a[++i] - 64); out.data += char(c - 42); }
    }
    out.at = begin - 1;
    if (!started || !ended || begin < 1 || fileSize < 0 || (stop >= 0 && int64_t(out.data.size()) != stop - begin + 1)) return false;
    return !hasCrc || uint32_t(crc32(0, reinterpret_cast<const Bytef *>(out.data.data()), uInt(out.data.size()))) == want;
}
struct Server : NewsServer { std::atomic<int> good{0}, failed{0}; std::atomic<bool> dead{false}, proven{false}; };
struct Line { // one NNTP connection
    CURL *h = nullptr; curl_socket_t fd = CURL_SOCKET_BAD; std::string in; const Flag &stop; char msg[CURL_ERROR_SIZE] = "";
    explicit Line(const Flag &s) : stop(s) {}
    ~Line() { if (h) curl_easy_cleanup(h); }
    static int progress(void *u, curl_off_t, curl_off_t, curl_off_t, curl_off_t) { return static_cast<Line *>(u)->stop; }
    bool ready(short ev, int &left) { pollfd p{fd, ev, 0}; int r = poll(&p, 1, 100); if (r == 0) left -= 100; return !stop && left > 0 && r >= 0; }
    bool more() {
        char b[32768]; int left = 20000;
        for (;;) { size_t n = 0; CURLcode r = curl_easy_recv(h, b, sizeof b, &n); if (r == CURLE_OK) { if (!n) return false; in.append(b, n); return true; } if (r != CURLE_AGAIN || !ready(POLLIN, left)) return false; }
    }
    bool line(std::string &o) { size_t e; while ((e = in.find("\r\n")) == std::string::npos) if (in.size() > 65536 || !more()) return false; o = in.substr(0, e); in.erase(0, e + 2); return true; }
    bool say(const std::string &c, std::string &reply) { std::string s = c + "\r\n"; size_t p = 0; int left = 20000; while (p < s.size()) { size_t n = 0; CURLcode r = curl_easy_send(h, s.data() + p, s.size() - p, &n); if (r == CURLE_OK) p += n; else if (r != CURLE_AGAIN || !ready(POLLOUT, left)) return false; } return line(reply); }
    bool open(const Server &s, std::string &err, bool &refused) {
        refused = false; h = curl_easy_init(); if (!h) { err = "Could not start a connection"; return false; }
        std::string u = (s.tls ? "https://" : "http://") + s.host + ":" + std::to_string(s.port);
        curl_easy_setopt(h, CURLOPT_URL, u.c_str()); curl_easy_setopt(h, CURLOPT_CONNECT_ONLY, 1L); curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L); curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 12L); curl_easy_setopt(h, CURLOPT_PROXY, "");
        curl_easy_setopt(h, CURLOPT_SSL_ENABLE_ALPN, 0L); curl_easy_setopt(h, CURLOPT_ERRORBUFFER, msg); curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L); curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, progress); curl_easy_setopt(h, CURLOPT_XFERINFODATA, this); http::trust(h);
        CURLcode r = curl_easy_perform(h); if (r != CURLE_OK) { err = "Could not reach the news server: " + std::string(curl_easy_strerror(r)); return false; }
        curl_easy_getinfo(h, CURLINFO_ACTIVESOCKET, &fd); std::string l;
        if (fd == CURL_SOCKET_BAD || !line(l)) { err = "The news server did not answer"; return false; }
        if (l.compare(0, 3, "200") && l.compare(0, 3, "201")) { err = "The news server said: " + l.substr(0, 120); return false; }
        if (s.user.empty()) return true;
        if (!say("AUTHINFO USER " + s.user, l)) { err = "The news server closed the connection"; return false; }
        if (l.compare(0, 3, "381") == 0 && !say("AUTHINFO PASS " + s.pass, l)) { err = "The news server closed the connection"; return false; }
        if (l.compare(0, 3, "281")) { refused = l.compare(0, 3, "481") == 0 || l.compare(0, 3, "482") == 0; err = "The news server refused the login: " + l.substr(0, 120); return false; }
        return true;
    }
    int body(const std::string &id, std::string &out) { // 1 got it, 0 the server doesn't have it, -1 the connection is unusable
        std::string l; if (!say("BODY <" + id + ">", l)) return -1;
        if (l.compare(0, 2, "42") == 0 || l.compare(0, 3, "430") == 0 || l.compare(0, 3, "451") == 0) return 0;
        if (l.compare(0, 3, "222")) return -1;
        size_t from = 0;
        for (;;) {
            if (in.compare(0, 3, ".\r\n") == 0) { out.clear(); in.erase(0, 3); return 1; }
            size_t e = in.find("\r\n.\r\n", from); if (e != std::string::npos) { out.assign(in, 0, e + 2); in.erase(0, e + 5); return 1; }
            from = in.size() > 4 ? in.size() - 4 : 0; if (in.size() > (16u << 20) || !more()) return -1;
        }
    }
};
struct NewsBlocks : Blocks {
    std::vector<NzbFile> files; std::vector<std::unique_ptr<Server>> servers; std::vector<std::map<size_t, std::unique_ptr<Line>>> lines; std::vector<std::atomic<int64_t>> sizes, steps; std::atomic<int64_t> step{0}; std::vector<size_t> home;
    NewsBlocks(std::vector<NzbFile> f, std::vector<NewsServer> s, size_t c) : Blocks(c), files(std::move(f)), sizes(files.size()), steps(files.size()) {
        for (auto &x : sizes) x = -1;
        for (auto &x : steps) x = 0;
        for (auto &x : s) { auto n = std::make_unique<Server>(); static_cast<NewsServer &>(*n) = x; servers.push_back(std::move(n)); }
        for (int k = 0; home.size() < 8; k++) { bool any = false; for (size_t i = 0; i < servers.size() && home.size() < 8; i++) if (k < servers[i]->connections) { home.push_back(i); any = true; } if (!any) break; }
        lines.resize(home.size());
    }
    int volumes() const override { return int(files.size()); }
    std::string name(int v) const override { return files[size_t(v)].name; }
    int64_t blockSize(int v) override { int64_t s = steps[size_t(v)]; if (!s) s = step; return s ? s : 716800; }
    int64_t knownSize(int v) override { return sizes[size_t(v)]; }
    void leave(int w) override { lines[size_t(w)].clear(); }
    Result fetch(int w, Id id, Block &out) override {
        auto &f = files[size_t(id.vol)]; if (id.idx < 0 || size_t(id.idx) >= f.ids.size()) return Bad;
        const std::string &art = f.ids[size_t(id.idx)]; bool gone = art.empty(), usable = gone, damaged = false; std::string err;
        for (size_t k = 0; k < servers.size() && !gone && !stopping; k++) { // this worker's own server first, then the others
            size_t si = (home[size_t(w)] + k) % servers.size(); auto &s = *servers[si]; if (s.dead) continue;
            int waits = 0; for (int tries = 0; tries < 3 && !stopping && !s.dead; tries++) {
                auto &l = lines[size_t(w)][si];
                if (!l) {
                    l = std::make_unique<Line>(stopping); bool refused; if (stopping) return Bad;
                    if (!l->open(s, err, refused)) { l.reset(); fprintf(stderr, "usenet %s: %s\n", s.host.c_str(), err.c_str());
                        if (s.good > 0) break; // others are connected: the account's connection limit, most likely
                        if (!s.proven && (refused || ++s.failed >= 3)) s.dead = true;
                        if (s.proven && ++waits < 30) tries--; // it worked before: the network dropped, so keep trying for a while
                        for (int z = 0; z < (s.proven ? 10 : 5) && !stopping; z++) std::this_thread::sleep_for(std::chrono::milliseconds(100)); 
                        continue; }
                    s.good++; s.proven = true;
                }
                std::string raw; int r = l->body(art, raw);
                if (r < 0) { l.reset(); s.good--; continue; }
                usable = true; if (r == 0) break;
                received += int64_t(raw.size()); int64_t total = -1; std::string nm;
                if (!decodeYenc(raw, out, total, nm)) { damaged = true; break; }
                if (id.idx == 0 && f.ids.size() > 1) { steps[size_t(id.vol)] = int64_t(out.data.size()); step = int64_t(out.data.size()); }
                else if (id.idx > 0 && out.at > 0 && out.at % id.idx == 0) steps[size_t(id.vol)] = out.at / id.idx;
                sizes[size_t(id.vol)] = total; return Ok;
            }
        }
        if (stopping) return Bad;
        if (!usable) { bool any = false; for (auto &s : servers) any |= !s->dead; if (!any) { fail(err.empty() ? "No news server could be reached" : err, true); return Bad; } if (!err.empty()) fail(err, false); return GiveUp; }
        missing++; fprintf(stderr, "usenet: part %d of file %d is %s\n", id.idx + 1, id.vol + 1, damaged ? "damaged" : "gone"); return Bad;
    }
    int workers() const { return int(home.size()); }
};
std::shared_ptr<Blocks> newsBlocks(std::vector<NzbFile> f, std::vector<NewsServer> s, size_t c) { auto b = std::make_shared<NewsBlocks>(std::move(f), std::move(s), c); b->start(b->workers()); return b; }
}
