#include "archive.hpp"
#include <algorithm>
#include <archive.h>
#include <archive_entry.h>
#include <cstring>
#include <regex>
namespace media {
static std::string lower(std::string s) { for (auto &c : s) c = char(tolower((unsigned char)c)); return s; }
static std::string ext(const std::string &n) { auto d = n.rfind('.'); return d == std::string::npos ? "" : lower(n.substr(d + 1)); }
static bool digits(const std::string &s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return isdigit(c); }); }
bool isVideo(const std::string &n) { static const char *v[] = {"mkv", "mp4", "avi", "m4v", "mov", "ts", "m2ts", "mts", "wmv", "webm", "mpg", "mpeg", "flv", "vob", "ogm", "ogv", "divx", "3gp"}; std::string e = ext(n); return std::any_of(std::begin(v), std::end(v), [&](const char *x) { return e == x; }); }
bool matches(const std::string &name, const std::string &p) {
    auto end = p.rfind('/');
    if (p.size() > 2 && p[0] == '/' && end > 0 && p.size() < 300) {
        try { auto f = std::regex::ECMAScript; if (p.find('i', end) != std::string::npos) f |= std::regex::icase; return std::regex_search(name.substr(0, 400), std::regex(p.substr(1, end - 1), f)); } catch (const std::exception &) { return false; }
    }
    return !p.empty() && lower(name).find(lower(p)) != std::string::npos;
}
int choose(const std::vector<Entry> &l, const Wish &w) {
    for (auto &p : w.must) for (size_t i = 0; i < l.size(); i++) if (matches(l[i].name, p)) return int(i);
    if (w.idx >= 0 && size_t(w.idx) < l.size() && isVideo(l[size_t(w.idx)].name)) return w.idx;
    if (!w.filename.empty()) for (size_t i = 0; i < l.size(); i++) if (l[i].name.size() >= w.filename.size() && l[i].name.compare(l[i].name.size() - w.filename.size(), std::string::npos, w.filename) == 0) return int(i);
    int best = -1; for (size_t i = 0; i < l.size(); i++) if (isVideo(l[i].name) && (best < 0 || l[i].size > l[size_t(best)].size)) best = int(i);
    return best;
}
static size_t partAt(const std::string &n) { auto p = n.rfind(".part"); return p != std::string::npos && n.size() > p + 9 && ext(n) == "rar" && digits(n.substr(p + 5, n.size() - p - 9)) ? p : std::string::npos; } // x.partNN.rar
std::string volumeBase(const std::string &name) {
    std::string n = lower(name), e = ext(n); auto p = partAt(n); if (p != std::string::npos) return n.substr(0, p);
    if (n.size() <= e.size() + 1) return "";
    std::string b = n.substr(0, n.size() - e.size() - 1); bool old = e.size() == 3 && ((e[0] >= 'r' && e[0] <= 'z') || e[0] == 'z') && digits(e.substr(1));
    if (e == "rar" || e == "zip" || e == "7z" || e == "tar" || e == "tgz" || old) return b;
    if (digits(e) && e.size() >= 2 && e.size() <= 4) { std::string i = ext(b); return i == "7z" || i == "zip" || i == "rar" || i == "tar" ? b.substr(0, b.size() - i.size() - 1) : b; }
    return "";
}
std::string volumeKey(const std::string &name) {
    std::string n = lower(name), e = ext(n); char k[32]; auto p = partAt(n); long num = 0;
    if (p != std::string::npos) num = atol(n.c_str() + p + 5);
    else if (digits(e)) num = atol(e.c_str());
    else if (e.size() == 3 && digits(e.substr(1)) && e[0] == 'z') num = atol(e.c_str() + 1);                 // x.z01 ... x.zip
    else if (e.size() == 3 && digits(e.substr(1)) && e[0] >= 'r') num = (e[0] - 'r') * 100 + atol(e.c_str() + 1) + 1; // x.rar, x.r00 ... x.r99, x.s00
    else if (e == "zip") num = 1000000;
    snprintf(k, sizeof k, "%010ld", num); return volumeBase(name) + "/" + k;
}
// ---- the volumes as one long file
bool Volumes::reach(size_t i) { while (starts.size() <= i) { if (starts.size() > order.size()) return false; int64_t s = sizeVol(int(starts.size()) - 1); if (s < 0) return false; starts.push_back(starts.back() + s); } return true; }
bool Volumes::locate(int64_t at, int &i, int64_t &off) {
    size_t k = size_t(std::upper_bound(starts.begin(), starts.end(), at) - starts.begin()) - 1;
    for (; k < order.size(); k++) { if (!reach(k + 1)) return false; if (at < starts[k + 1]) { i = int(k); off = at - starts[k]; return true; } }
    return false;
}
int64_t Volumes::total() { return reach(order.size()) ? starts[order.size()] : -1; }
int64_t Volumes::read(int64_t at, void *p, size_t n) {
    size_t got = 0; while (got < n) { int i; int64_t off; if (!locate(at + int64_t(got), i, off)) break; int64_t r = readVol(i, off, static_cast<char *>(p) + got, size_t(std::min<int64_t>(int64_t(n - got), starts[size_t(i) + 1] - at - int64_t(got)))); if (r <= 0) return got ? int64_t(got) : r; got += size_t(r); }
    return int64_t(got);
}
static std::vector<Piece> span(Volumes &v, int64_t at, int64_t len) { // a run of the long file, as pieces
    std::vector<Piece> o; int64_t f = 0; while (f < len) { int i; int64_t off; if (!v.locate(at + f, i, off)) return {}; int64_t n = std::min(len - f, v.sizeVol(i) - off); o.push_back({f, v.order[size_t(i)], off, n}); f += n; }
    return o;
}
Kind sniff(const std::string &h) {
    if (h.compare(0, 6, "Rar!\x1a\x07") == 0) return Kind::Rar;
    if (h.compare(0, 4, "PK\3\4") == 0 || h.compare(0, 4, "PK\7\10") == 0 || h.compare(0, 4, "PK\5\6") == 0) return Kind::Zip;
    if (h.size() > 262 && h.compare(257, 5, "ustar") == 0) return Kind::Tar;
    if (h.compare(0, 6, "7z\xBC\xAF\x27\x1C") == 0 || h.compare(0, 3, "\x1f\x8b\x08") == 0) return Kind::Other;
    return Kind::None;
}
static uint64_t le(const std::string &b, size_t p, int n) { uint64_t v = 0; for (int i = n; i-- > 0;) v = v << 8 | (p + size_t(i) < b.size() ? uint8_t(b[p + size_t(i)]) : 0); return v; }
// ---- RAR 4 and 5. Only headers are parsed; stored files are then read in place.
struct RarFile { std::string name; int64_t packed = 0, size = 0, off = 0; bool before = false, after = false, stored = true, locked = false, dir = false; };
struct RarVol { std::vector<RarFile> files; int64_t number = -1; bool five = false, end = false; };
static bool rarHeaders(Volumes &v, int i, RarVol &o, std::string &err) {
    auto get = [&](int64_t off, size_t n) { std::string s(n, 0); int64_t r = v.readVol(i, off, &s[0], n); s.resize(r > 0 ? size_t(r) : 0); return s; };
    std::string h = get(0, 8); if (h.compare(0, 6, "Rar!\x1a\x07")) { err = h.empty() ? "" : "Part " + std::to_string(i + 1) + " of the RAR archive is damaged"; return false; }
    o = RarVol(); o.five = h[6] == 1; int64_t p = o.five ? 8 : 7;
    for (int guard = 0; guard < 20000; guard++) {
        if (o.five) {
            std::string b = get(p, 24); if (b.size() < 7) { o.end = true; return true; }
            size_t q = 4; auto vint = [&](const std::string &s, size_t &k) { uint64_t x = 0; for (int sh = 0; k < s.size() && sh < 63; sh += 7) { uint8_t c = uint8_t(s[k++]); x |= uint64_t(c & 127) << sh; if (!(c & 128)) break; } return x; };
            uint64_t hs = vint(b, q); if (!hs || hs > (2u << 20)) { err = "The RAR archive is damaged"; return false; }
            int64_t body = p + int64_t(q); b = get(body, size_t(hs)); if (b.size() < hs) { err = "The RAR archive is cut short"; return false; }
            q = 0; uint64_t type = vint(b, q), fl = vint(b, q), extra = fl & 1 ? vint(b, q) : 0, data = fl & 2 ? vint(b, q) : 0; int64_t at = body + int64_t(hs);
            if (type == 4) { err = "This RAR archive needs a password"; return false; }
            if (type == 1) { uint64_t af = vint(b, q); o.number = af & 2 ? int64_t(vint(b, q)) : 0; }
            if (type == 2) {
                RarFile f; uint64_t ff = vint(b, q); f.size = int64_t(vint(b, q)); vint(b, q); if (ff & 2) q += 4; if (ff & 4) q += 4; uint64_t comp = vint(b, q); vint(b, q); size_t nl = size_t(vint(b, q)); if (q < b.size()) f.name = b.substr(q, nl);
                f.packed = int64_t(data); f.off = at; f.dir = ff & 1; f.stored = !(comp >> 7 & 7); f.before = fl & 8; f.after = fl & 16;
                if (extra && extra <= hs) for (size_t x = size_t(hs - extra); x < b.size();) { size_t s0 = x; uint64_t rs = vint(b, x); size_t nx = x + size_t(rs); if (!rs || nx <= s0) break; if (vint(b, x) == 1) f.locked = true; x = nx; }
                o.files.push_back(f); if (f.after) return true; // nothing else fits behind a file that continues
            }
            if (type == 5) { o.end = true; return true; }
            if (data > uint64_t(1) << 50) { err = "The RAR archive is damaged"; return false; }
            p = at + int64_t(data);
        } else {
            std::string b = get(p, 7); if (b.size() < 7) { o.end = true; return true; }
            uint8_t type = uint8_t(b[2]); unsigned fl = unsigned(le(b, 3, 2)); size_t hs = size_t(le(b, 5, 2)); if (hs < 7) { err = "The RAR archive is damaged"; return false; }
            b = get(p, hs); if (b.size() < hs) { err = "The RAR archive is cut short"; return false; }
            int64_t data = (fl & 0x8000) || type == 0x74 || type == 0x7a ? int64_t(le(b, 7, 4)) : 0;
            if (type == 0x73 && (fl & 0x80)) { err = "This RAR archive needs a password"; return false; }
            if (type == 0x74) {
                RarFile f; f.size = int64_t(le(b, 11, 4)); size_t nl = size_t(le(b, 26, 2)), q = 32; if (fl & 0x100) { data |= int64_t(le(b, 32, 4)) << 32; f.size |= int64_t(le(b, 36, 4)) << 32; q = 40; }
                if (q < b.size()) f.name = b.substr(q, nl);
                f.name = f.name.substr(0, f.name.find('\0')); std::replace(f.name.begin(), f.name.end(), '\\', '/');
                f.packed = data; f.off = p + int64_t(hs); f.stored = uint8_t(b[25]) == 0x30; f.dir = (fl & 0xe0) == 0xe0; f.locked = fl & 4; f.before = fl & 1; f.after = fl & 2;
                o.files.push_back(f); if (f.after) return true;
            }
            if (type == 0x7b) { o.end = true; return true; }
            if (data < 0) { err = "The RAR archive is damaged"; return false; }
            p += int64_t(hs) + data;
        }
    }
    err = "The RAR archive has too many files"; return false;
}
static int vlen(int64_t n) { int k = 1; while (n >>= 7) k++; return k; }
bool readRar(Volumes &v, const Wish &w, std::vector<Entry> &out, int &chosen, std::string &err, const std::function<void(const std::string &)> &step) {
    out.clear(); chosen = -1; RarVol r; const int n = v.count(); auto say = [&](int i) { if (n > 1) step("Reading archive part " + std::to_string(i + 1) + " of " + std::to_string(n)); };
    if (!rarHeaders(v, 0, r, err)) return false;
    if (n > 1 && (r.number > 0 || (!r.files.empty() && r.files[0].before))) { // scrambled names: put the parts in order by their own numbers
        std::vector<std::pair<int64_t, int>> num; int first = -1;
        for (int i = 0; i < n; i++) { say(i); std::vector<Id> next; for (int k = i + 1; k < n && k < i + 12; k++) next.push_back({v.order[size_t(k)], 0}); v.b->ahead(next); RarVol x; if (!rarHeaders(v, i, x, err)) return false; num.push_back({x.five ? x.number : -1, v.order[size_t(i)]}); if (!x.files.empty() && !x.files[0].before) first = i; }
        if (r.five) std::stable_sort(num.begin(), num.end(), [](auto &a, auto &b) { return a.first < b.first; });
        else if (first > 0) std::rotate(num.begin(), num.begin() + first, num.end()); // RAR 4 has no numbers: assume the list only starts at the wrong place
        else { err = "The first part of the RAR archive is missing"; return false; }
        for (int i = 0; i < n; i++) v.order[size_t(i)] = num[size_t(i)].second;
        if (!rarHeaders(v, 0, r, err)) return false;
        if (!r.files.empty() && r.files[0].before) { err = "The first part of the RAR archive is missing"; return false; }
    }
    int64_t around = std::max<int64_t>(0, v.b->knownSize(v.order[0])) * n; int i = 0; size_t k = 0;
    for (;;) {
        if (k >= r.files.size()) { if (++i >= n) break; say(i); if (!rarHeaders(v, i, r, err)) { if (out.empty() || err.empty()) return false; break; } k = 0; while (k < r.files.size() && r.files[k].before) k++; if (r.files.empty() && r.end) continue; if (k >= r.files.size()) continue; }
        const RarFile f = r.files[k++]; if (f.dir) continue;
        Entry e; e.name = f.name; e.size = f.size; e.plain = f.stored; e.locked = f.locked; e.pieces.push_back({0, v.order[size_t(i)], f.off, f.packed}); int64_t have = f.packed; bool more = f.after;
        out.push_back(e); // decide early when it's obvious, so a long archive needs only a few parts to start
        bool sure = isVideo(e.name) && (w.must.empty() ? w.idx < 0 ? e.size * 2 > around : w.idx == int(out.size()) - 1 : std::any_of(w.must.begin(), w.must.end(), [&](const std::string &p) { return matches(e.name, p); }));
        Entry &x = out.back();
        if (sure && !e.plain) { chosen = int(out.size()) - 1; return true; }
        if (more) {
            auto step1 = [&](int j, RarFile &g, RarVol &rv) { say(j); if (!rarHeaders(v, j, rv, err)) return false; if (rv.files.empty() || !rv.files[0].before) { err = "Part " + std::to_string(j + 1) + " of the RAR archive is missing"; return false; } g = rv.files[0]; return true; };
            RarFile g; RarVol rv; int j = i + 1; if (j >= n) { err = "The RAR archive is missing its last parts"; if (sure || w.any() == false) return false; break; }
            if (!step1(j, g, rv)) return false;
            x.pieces.push_back({have, v.order[size_t(j)], g.off, g.packed}); have += g.packed; more = g.after;
            if (more && f.stored) { // parts in the middle are all alike, so work them out and check with the last one
                auto pieces = x.pieces; int64_t h = have; int q = j + 1;
                for (; q < n; q++) { int d = rv.five ? vlen(q) - vlen(j) : 0; if (x.size - h <= g.packed - d) break; pieces.push_back({h, v.order[size_t(q)], g.off + d, g.packed - d}); h += g.packed - d; }
                RarFile z; RarVol zv; if (q < n && step1(q, z, zv) && !z.after && z.packed == x.size - h) { pieces.push_back({h, v.order[size_t(q)], z.off, z.packed}); x.pieces = pieces; have = x.size; more = false; j = q; rv = zv; } else err.clear();
            }
            while (more) { std::vector<Id> next; for (int a = j + 1; a < n && a < j + 9; a++) next.push_back({v.order[size_t(a)], 0}); v.b->ahead(next); if (++j >= n) { err = "The RAR archive is missing its last parts"; return false; } if (!step1(j, g, rv)) return false; x.pieces.push_back({have, v.order[size_t(j)], g.off, g.packed}); have += g.packed; more = g.after; }
            i = j; r = rv; k = 1;
        }
        if (x.plain && !x.locked && have != x.size) { err = "The RAR archive is damaged"; return false; }
        x.complete = true; if (sure) { chosen = int(out.size()) - 1; return true; }
    }
    chosen = choose(out, w); if (chosen >= 0 && !out[size_t(chosen)].complete) { err = "The RAR archive is missing its last parts"; return false; }
    return true;
}
// ---- ZIP
bool readZip(Volumes &v, std::vector<Entry> &out, std::string &err) {
    out.clear(); int64_t total = v.total(); if (total < 22) { err = "The ZIP archive could not be read"; return false; }
    auto get = [&](int64_t at, size_t n) { std::string s(n, 0); int64_t r = v.read(at, &s[0], n); s.resize(r > 0 ? size_t(r) : 0); return s; };
    int64_t from = std::max<int64_t>(0, total - 65557 - 20); std::string t = get(from, size_t(total - from)); auto e = t.rfind("PK\5\6"); if (e == std::string::npos || e + 22 > t.size()) { err = "The ZIP archive is cut short"; return false; }
    std::vector<int64_t> disk{0}; for (int i = 0; i + 1 < v.count(); i++) disk.push_back(disk.back() + v.sizeVol(i));
    auto place = [&](uint64_t d, uint64_t off) { return d < disk.size() ? disk[size_t(d)] + int64_t(off) : int64_t(off); };
    uint64_t cdDisk = le(t, e + 6, 2), n = le(t, e + 10, 2), cs = le(t, e + 12, 4), co = le(t, e + 16, 4);
    if ((n == 0xffff || cs == 0xffffffff || co == 0xffffffff || cdDisk == 0xffff) && e >= 20 && t.compare(e - 20, 4, "PK\6\7") == 0) {
        std::string z = get(place(le(t, e - 16, 4), le(t, e - 12, 8)), 56); if (z.compare(0, 4, "PK\6\6")) { err = "The ZIP archive is damaged"; return false; }
        cdDisk = le(z, 20, 4); n = le(z, 32, 8); cs = le(z, 40, 8); co = le(z, 48, 8);
    }
    if (cs > (64u << 20)) { err = "The ZIP archive has too many files"; return false; }
    std::string c = get(place(cdDisk, co), size_t(cs)); if (c.size() < cs) { err = "The ZIP archive is damaged"; return false; }
    for (size_t p = 0; p + 46 <= c.size() && c.compare(p, 4, "PK\1\2") == 0 && n--;) {
        size_t nl = size_t(le(c, p + 28, 2)), xl = size_t(le(c, p + 30, 2)), kl = size_t(le(c, p + 32, 2)); uint64_t pack = le(c, p + 20, 4), size = le(c, p + 24, 4), d = le(c, p + 34, 2), off = le(c, p + 42, 4); unsigned fl = unsigned(le(c, p + 8, 2)), method = unsigned(le(c, p + 10, 2));
        for (size_t x = p + 46 + nl, xe = std::min(c.size(), x + xl); x + 4 <= xe;) { size_t l = size_t(le(c, x + 2, 2)), q = x + 4; if (le(c, x, 2) == 1) { if (size == 0xffffffff) { size = le(c, q, 8); q += 8; } if (pack == 0xffffffff) { pack = le(c, q, 8); q += 8; } if (off == 0xffffffff) { off = le(c, q, 8); q += 8; } if (d == 0xffff) d = le(c, q, 4); } x += 4 + l; }
        Entry en; en.name = c.substr(p + 46, nl); en.size = int64_t(size); en.plain = method == 0; en.locked = fl & 1; en.complete = true; int64_t at = place(d, off);
        if (en.plain && pack != size && !en.locked) { err = "The ZIP archive is damaged"; return false; }
        if (en.name.empty() || en.name.back() != '/') { en.pieces.push_back({at, 0, 0, 0}); out.push_back(std::move(en)); } // the exact start needs the local header: see zipPieces
        p += 46 + nl + xl + kl;
    }
    if (out.empty()) err = "The ZIP archive is empty";
    return !out.empty();
}
bool zipPieces(Volumes &v, Entry &e) {
    std::string h(30, 0); int64_t at = e.pieces.empty() ? -1 : e.pieces[0].at; if (at < 0 || v.read(at, &h[0], 30) != 30 || h.compare(0, 4, "PK\3\4")) return false;
    e.pieces = span(v, at + 30 + int64_t(le(h, 26, 2)) + int64_t(le(h, 28, 2)), e.size); return !e.pieces.empty();
}
// ---- TAR
bool readTar(Volumes &v, std::vector<Entry> &out, std::string &err) {
    out.clear(); int64_t p = 0; std::string longName; int64_t paxSize = -1;
    auto num = [](const std::string &h, size_t o, size_t n) { int64_t x = 0; if (uint8_t(h[o]) & 128) { for (size_t i = 1; i < n; i++) x = x << 8 | uint8_t(h[o + i]); return x; } for (size_t i = 0; i < n; i++) if (h[o + i] >= '0' && h[o + i] <= '7') x = x * 8 + (h[o + i] - '0'); return x; };
    for (int guard = 0; guard < 20000; guard++) {
        std::string h(512, 0); if (v.read(p, &h[0], 512) != 512 || !h[0]) break;
        int64_t size = num(h, 124, 12); char t = h[156]; p += 512; if (size < 0) break;
        if (t == 'L' || t == 'x') { if (size > 1 << 20) break; std::string b(size_t(size), 0); if (v.read(p, &b[0], b.size()) != size) break; if (t == 'L') longName = b.c_str(); else for (size_t q = 0; q < b.size();) { size_t l = size_t(atol(b.c_str() + q)), s = b.find(' ', q); if (!l || s == std::string::npos) break; std::string r = b.substr(s + 1, q + l - s - 2); if (r.compare(0, 5, "path=") == 0) longName = r.substr(5); if (r.compare(0, 5, "size=") == 0) paxSize = atoll(r.c_str() + 5); q += l; } }
        else if (t == '0' || !t) { Entry e; std::string pre = h.substr(345, 155).c_str(); e.name = !longName.empty() ? longName : (pre.empty() ? "" : pre + "/") + std::string(h.substr(0, 100).c_str()); if (paxSize >= 0) size = paxSize; e.size = size; e.complete = true; e.pieces.push_back({p, 0, 0, 0}); out.push_back(e); longName.clear(); paxSize = -1; }
        p += (size + 511) / 512 * 512;
    }
    if (out.empty()) err = "The TAR archive could not be read";
    return !out.empty();
}
bool tarPieces(Volumes &v, Entry &e) { e.pieces = span(v, e.pieces[0].at, e.size); return !e.pieces.empty(); }
// ---- everything else, through libarchive
struct Calls {
    static la_ssize_t read(struct archive *, void *u, const void **b) {
        auto *s = static_cast<Unpacker *>(u); int i; int64_t off; if (!s->v->locate(s->pos, i, off)) return s->v->total() >= 0 && s->pos >= s->v->total() ? 0 : -1;
        int vol = s->v->order[size_t(i)]; s->hold = s->v->b->at(vol, off, s->v->cancel); if (!s->hold) return -1;
        std::vector<Id> next; int64_t bs = s->v->b->blockSize(vol), room = int64_t(s->v->b->aheadBytes()); int idx = int(off / bs);
        for (int k = i; k < s->v->count() && room > 0 && next.size() < 64; k++) { int x = s->v->order[size_t(k)]; int64_t z = s->v->b->knownSize(x); int cnt = z < 0 ? 1 : int((z + bs - 1) / bs); for (int j = k == i ? idx + 1 : 0; j < cnt && room > 0 && next.size() < 64; j++) { next.push_back({x, j}); room -= bs; } }
        s->v->b->ahead(next); size_t skip = size_t(off - s->hold->at), n = s->hold->data.size() - skip; *b = s->hold->data.data() + skip; s->pos += int64_t(n); return la_ssize_t(n);
    }
    static la_int64_t skip(struct archive *, void *u, la_int64_t n) { static_cast<Unpacker *>(u)->pos += n; return n; }
    static la_int64_t seek(struct archive *, void *u, la_int64_t o, int w) { auto *s = static_cast<Unpacker *>(u); int64_t t = w == SEEK_END ? s->v->total() : 0; if (t < 0) return ARCHIVE_FATAL; return s->pos = (w == SEEK_SET ? 0 : w == SEEK_CUR ? s->pos : t) + o; }
};
Unpacker::Unpacker(std::shared_ptr<Volumes> x) : v(std::move(x)) {}
Unpacker::~Unpacker() { if (a) archive_read_free(static_cast<struct archive *>(a)); }
bool Unpacker::begin() {
    if (a) archive_read_free(static_cast<struct archive *>(a));
    auto *r = archive_read_new(); a = r; pos = 0; if (!r) return false;
    archive_read_support_filter_gzip(r); archive_read_support_filter_xz(r); archive_read_support_format_zip(r); archive_read_support_format_7zip(r); archive_read_support_format_tar(r); archive_read_support_format_rar(r); archive_read_support_format_rar5(r);
    archive_read_set_read_callback(r, Calls::read); archive_read_set_skip_callback(r, Calls::skip); archive_read_set_seek_callback(r, Calls::seek); archive_read_set_callback_data(r, this);
    if (archive_read_open1(r) == ARCHIVE_OK) return true;
    error = archive_error_string(r) ? archive_error_string(r) : ""; return false;
}
static std::string entryName(struct archive_entry *e) { const char *n = archive_entry_pathname_utf8(e); if (!n) n = archive_entry_pathname(e); return n ? n : ""; }
bool Unpacker::open(const Wish &w, std::string &err) {
    auto bad = [&] { const char *m = a ? archive_error_string(static_cast<struct archive *>(a)) : nullptr; err = v->cancel ? "" : !v->b->failure().empty() ? v->b->failure() : std::string("This archive could not be unpacked") + (m ? std::string(": ") + m : ""); return false; };
    if (!begin()) return bad();
    std::vector<Entry> l; struct archive_entry *e; int r; bool sure = false; int64_t whole = v->b->knownSize(v->order[0]) * v->count();
    auto next = [&] { return archive_read_next_header(static_cast<struct archive *>(a), &e); };
    while ((r = next()) == ARCHIVE_OK || r == ARCHIVE_WARN) {
        if (archive_entry_filetype(e) != AE_IFREG) continue;
        Entry x; x.name = entryName(e); x.size = archive_entry_size(e); x.locked = archive_entry_is_encrypted(e); l.push_back(x);
        if (isVideo(x.name) && (w.must.empty() ? w.idx < 0 ? x.size * 2 > whole : w.idx == int(l.size()) - 1 : std::any_of(w.must.begin(), w.must.end(), [&](auto &p) { return matches(x.name, p); }))) { sure = true; break; }
    }
    if (!sure && r != ARCHIVE_EOF) return bad();
    int c = sure ? int(l.size()) - 1 : choose(l, w); if (c < 0) { err = "There is no video in this archive"; return false; }
    if (l[size_t(c)].locked) { err = "This archive needs a password"; return false; }
    if (!sure) { if (!begin()) return bad(); for (int i = -1; i < c;) { r = next(); if (r != ARCHIVE_OK && r != ARCHIVE_WARN) return bad(); if (archive_entry_filetype(e) == AE_IFREG) i++; } }
    name = l[size_t(c)].name; size = left = l[size_t(c)].size; return true;
}
int64_t Unpacker::read(void *p, size_t n) {
    auto *r = static_cast<struct archive *>(a); int warned = 0; la_ssize_t k;
    do k = archive_read_data(r, p, n); while ((k == ARCHIVE_WARN || k == ARCHIVE_RETRY) && ++warned < 5);
    if (k < 0) { error = archive_error_string(r) ? archive_error_string(r) : "damaged data"; return -1; }
    return k;
}
}
