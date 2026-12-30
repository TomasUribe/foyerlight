#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>
namespace bt {
struct Ben {
    enum Type { None, Int, Str, List, Dict } t = None;
    int64_t i = 0;
    std::string s;
    std::vector<Ben> l;
    std::map<std::string, Ben> d;
    const Ben &operator[](const char *k) const { static const Ben none; auto it = d.find(k); return it == d.end() ? none : it->second; }
};
// Parses one value starting at pos and moves pos past it. False on malformed input.
inline bool bdecode(const std::string &in, size_t &pos, Ben &out, int depth = 0) {
    if (depth > 32 || pos >= in.size()) return false;
    char c = in[pos];
    if (c == 'i') {
        size_t e = in.find('e', pos); if (e == std::string::npos || e == pos + 1 || e - pos > 21) return false;
        bool neg = in[pos + 1] == '-'; uint64_t v = 0;
        for (size_t k = pos + 1 + neg; k < e; k++) { if (in[k] < '0' || in[k] > '9') return false; v = v * 10 + uint64_t(in[k] - '0'); }
        out.t = Ben::Int; out.i = neg ? -int64_t(v) : int64_t(v); pos = e + 1; return true;
    }
    if (c == 'l' || c == 'd') {
        out.t = c == 'l' ? Ben::List : Ben::Dict; pos++;
        while (pos < in.size() && in[pos] != 'e') {
            Ben k, v;
            if (c == 'd' && (!bdecode(in, pos, k, depth + 1) || k.t != Ben::Str)) return false;
            if (!bdecode(in, pos, v, depth + 1)) return false;
            if (c == 'd') out.d[k.s] = std::move(v); else out.l.push_back(std::move(v));
        }
        if (pos >= in.size()) return false;
        pos++; return true;
    }
    if (c < '0' || c > '9') return false;
    size_t n = 0;
    while (pos < in.size() && in[pos] >= '0' && in[pos] <= '9') { n = n * 10 + size_t(in[pos++] - '0'); if (n > in.size()) return false; }
    if (pos >= in.size() || in[pos++] != ':' || n > in.size() - pos) return false;
    out.t = Ben::Str; out.s = in.substr(pos, n); pos += n; return true;
}
inline std::string bstr(const std::string &s) { return std::to_string(s.size()) + ":" + s; }
}
