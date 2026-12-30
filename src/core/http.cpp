#include "http.hpp"
#include <curl/curl.h>
#include <chrono>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace http {
static const char *kAgent = "Foyerlight/0.3";
void init() { curl_global_init(CURL_GLOBAL_DEFAULT); }
struct Ctx { Response *r; size_t max; const std::atomic<bool> *cancel; };
static size_t onData(char *d, size_t s, size_t n, void *u) {
    auto *c = static_cast<Ctx *>(u);
    if (c->r->body.size() + s * n > c->max) return 0;
    c->r->body.append(d, s * n); return s * n;
}
static int onProgress(void *u, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto *c = static_cast<Ctx *>(u);
    return c->cancel && c->cancel->load();
}
// Connections stay open for a while: another request to the same server then skips the name lookup and the TLS handshake.
struct Idle { std::string host; CURL *h; std::chrono::steady_clock::time_point since; };
static std::mutex idleGate; static std::vector<Idle> idle;
static std::string hostOf(const std::string &u) { auto a = u.find("://"); a = a == std::string::npos ? 0 : a + 3; return u.substr(0, u.find('/', a)); }
static CURL *take(const std::string &host) {
    std::vector<CURL *> old; CURL *h = nullptr; auto now = std::chrono::steady_clock::now();
    { std::lock_guard<std::mutex> g(idleGate); for (size_t i = idle.size(); i--;) { if (now - idle[i].since > std::chrono::seconds(45)) old.push_back(idle[i].h); else if (!h && idle[i].host == host) h = idle[i].h; else continue; idle.erase(idle.begin() + long(i)); } }
    for (auto o : old) curl_easy_cleanup(o);
    return h ? h : curl_easy_init();
}
static void giveBack(const std::string &host, CURL *h) {
    curl_easy_reset(h); CURL *old = nullptr; { std::lock_guard<std::mutex> g(idleGate); idle.push_back({host, h, std::chrono::steady_clock::now()}); if (idle.size() > 8) { old = idle.front().h; idle.erase(idle.begin()); } } if (old) curl_easy_cleanup(old);
}
static Response run(const std::string &url, const std::string *post, long timeout, size_t max, const std::atomic<bool> *cancel) {
    Response r; Ctx c{&r, max, cancel};
    std::string host = hostOf(url); CURL *h = take(host);
    if (!h) { r.error = "curl init failed"; return r; }
    char err[CURL_ERROR_SIZE] = "";
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_USERAGENT, kAgent);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 8L);
    curl_easy_setopt(h, CURLOPT_PROTOCOLS, long(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS, long(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT, timeout);
    curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &c);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, onProgress);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, &c);
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, err);
    curl_slist *hdr = nullptr;
    if (post) {
        hdr = curl_slist_append(hdr, "Content-Type: application/json");
        curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE, long(post->size()));
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, post->c_str());
        curl_easy_setopt(h, CURLOPT_HTTPHEADER, hdr);
    }
    CURLcode rc = curl_easy_perform(h);
    if (rc == CURLE_OK) curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &r.status);
    else {
        r.error = err[0] ? err : curl_easy_strerror(rc);
        if (rc != CURLE_ABORTED_BY_CALLBACK) { // log the host only: addon addresses can contain private keys
            auto a = url.find("://"); a = a == std::string::npos ? 0 : a + 3; fprintf(stderr, "http %s: %s (%d)\n", url.substr(a, url.find('/', a) - a).c_str(), curl_easy_strerror(rc), int(rc));
        }
    }
    curl_slist_free_all(hdr); if (rc == CURLE_OK) giveBack(host, h); else curl_easy_cleanup(h);
    return r;
}
Response get(const std::string &url, long t, size_t max, const std::atomic<bool> *cancel) { return run(url, nullptr, t, max, cancel); }
Response postJson(const std::string &url, const std::string &body, long t) { return run(url, &body, t, 16u << 20, nullptr); }
std::string escape(const std::string &s) {
    std::string o; char b[4];
    for (unsigned char c : s) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || strchr("-_.!~*'()", c)) o += char(c);
        else { snprintf(b, sizeof b, "%%%02X", c); o += b; }
    }
    return o;
}
std::string unescape(const std::string &s) {
    std::string o; auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
    for (size_t i = 0; i < s.size(); i++) { if (s[i] == '%' && i + 2 < s.size() && v(s[i + 1]) >= 0 && v(s[i + 2]) >= 0) { o += char(v(s[i + 1]) << 4 | v(s[i + 2])); i += 2; } else o += s[i]; }
    return o;
}
void trust(void *h) {
#ifndef __SWITCH__
    if (auto *f = getenv("FOYERLIGHT_CA")) curl_easy_setopt(static_cast<CURL *>(h), CURLOPT_CAINFO, f);
#else
    (void)h;
#endif
}
struct Piece { const Sink *out; Ranger *me; CURL *h; size_t max; int64_t total; const std::atomic<bool> *cancel; };
Ranger::~Ranger() { if (h) curl_easy_cleanup(static_cast<CURL *>(h)); }
long Ranger::status() const { long s = 0; if (h) curl_easy_getinfo(static_cast<CURL *>(h), CURLINFO_RESPONSE_CODE, &s); return s; }
long Ranger::get(const std::string &url, const std::vector<std::pair<std::string, std::string>> &headers, int64_t off, int64_t len, const std::atomic<bool> &cancel, const Sink &out, int64_t &total, std::string &err) {
    if (!h) h = curl_easy_init();
    if (!h) { err = "curl init failed"; return 0; }
    CURL *c = static_cast<CURL *>(h); curl_easy_reset(c); trust(c); whole = -1; Piece p{&out, this, c, size_t(len), -1, &cancel}; char msg[CURL_ERROR_SIZE] = ""; curl_slist *l = nullptr; bool agent = false;
    for (auto &x : headers) { std::string n = x.first; for (auto &k : n) k = char(tolower((unsigned char)k)); if (n == "range") continue; agent |= n == "user-agent"; l = curl_slist_append(l, (x.first + ": " + x.second).c_str()); }
    std::string range = std::to_string(off) + "-" + std::to_string(off + len - 1); if (!agent) curl_easy_setopt(c, CURLOPT_USERAGENT, kAgent);
    curl_easy_setopt(c, CURLOPT_URL, url.c_str()); curl_easy_setopt(c, CURLOPT_RANGE, range.c_str()); curl_easy_setopt(c, CURLOPT_HTTPHEADER, l); curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L); curl_easy_setopt(c, CURLOPT_MAXREDIRS, 8L);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, long(CURLPROTO_HTTP | CURLPROTO_HTTPS)); curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, long(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L); curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 131072L); curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 12L); curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1000L); curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 20L); curl_easy_setopt(c, CURLOPT_ERRORBUFFER, msg);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &p); curl_easy_setopt(c, CURLOPT_HEADERDATA, &p); curl_easy_setopt(c, CURLOPT_XFERINFODATA, &p); curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, +[](char *d, size_t s, size_t n, void *u) -> size_t { auto *q = static_cast<Piece *>(u); long st = 0; curl_easy_getinfo(q->h, CURLINFO_RESPONSE_CODE, &st); if (st != 200 && st != 206) return s * n; if (s * n > q->max) return 0; q->max -= s * n; if (st == 206) q->me->whole = q->total; return (*q->out)(d, s * n) ? s * n : 0; });
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, +[](char *d, size_t s, size_t n, void *u) -> size_t {
        auto *q = static_cast<Piece *>(u); std::string t(d, s * n); for (auto &k : t) k = char(tolower((unsigned char)k));
        if (t.compare(0, 5, "http/") == 0) q->total = -1; // a new answer after a redirect
        else if (t.compare(0, 14, "content-range:") == 0) { auto z = t.find('/'); if (z != std::string::npos && z + 1 < t.size() && isdigit((unsigned char)t[z + 1])) q->total = atoll(t.c_str() + z + 1); }
        else if (t.compare(0, 15, "content-length:") == 0 && q->total < 0) q->total = -2 - atoll(t.c_str() + 15); // only the whole size if the answer turns out to be the whole file
        return s * n; });
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, +[](void *u, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int { return static_cast<Piece *>(u)->cancel->load(); });
    CURLcode rc = curl_easy_perform(c); long st = 0; curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &st); char *eff = nullptr; if (curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &eff) == CURLE_OK && eff) landed = eff; curl_slist_free_all(l); curl_easy_setopt(c, CURLOPT_HTTPHEADER, nullptr); curl_easy_setopt(c, CURLOPT_ERRORBUFFER, nullptr);
    total = p.total >= 0 ? p.total : st == 200 && p.total <= -2 ? -2 - p.total : -1;
    if (rc == CURLE_OK || (rc == CURLE_WRITE_ERROR && st == 200)) return st; // 200 with too much data: the server ignored the range
    err = curl_easy_strerror(rc); return 0;
}
}
