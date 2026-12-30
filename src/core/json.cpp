#include "json.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace json {
static const Value kNull;
const Value &Value::operator[](const std::string &k) const {
    auto it = o.find(k);
    return it == o.end() ? kNull : it->second;
}
static std::string numText(double n) {
    char buf[40];
    if (!std::isfinite(n)) return "null";
    if (n == std::floor(n) && std::fabs(n) < 9e15) snprintf(buf, sizeof buf, "%lld", (long long)n);
    else snprintf(buf, sizeof buf, "%.15g", n);
    return buf;
}
std::string Value::str(const std::string &def) const {
    if (t == String) return s;
    if (t == Number) return numText(n);
    return def;
}
double Value::num(double def) const {
    if (t == Number) return n;
    if (t == String && !s.empty()) { char *e; double v = strtod(s.c_str(), &e); if (e != s.c_str()) return v; }
    return def;
}
static void quote(const std::string &s, std::string &out) {
    out += '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
        else if (c == '\n') out += "\\n";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); out += b; }
        else out += char(c);
    }
    out += '"';
}
static void write(const Value &v, std::string &out) {
    switch (v.type()) {
    case Value::Null: out += "null"; break;
    case Value::Bool: out += v.boolean() ? "true" : "false"; break;
    case Value::Number: out += numText(v.num()); break;
    case Value::String: quote(v.str(), out); break;
    case Value::Array: {
        out += '['; bool f = true;
        for (auto &i : v.items()) { if (!f) out += ','; f = false; write(i, out); }
        out += ']'; break;
    }
    case Value::Object: {
        out += '{'; bool f = true;
        for (auto &m : v.members()) { if (!f) out += ','; f = false; quote(m.first, out); out += ':'; write(m.second, out); }
        out += '}'; break;
    }
    }
}
std::string Value::dump() const { std::string s; write(*this, s); return s; }

struct Parser {
    const char *p, *e;
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r')) p++; }
    bool lit(const char *w) { size_t n = strlen(w); if (size_t(e - p) < n || memcmp(p, w, n)) return false; p += n; return true; }
    bool hex4(unsigned &u) {
        if (e - p < 4) return false;
        u = 0;
        for (int i = 0; i < 4; i++) {
            char c = *p++; u <<= 4;
            if (c >= '0' && c <= '9') u |= c - '0';
            else if ((c | 32) >= 'a' && (c | 32) <= 'f') u |= (c | 32) - 'a' + 10;
            else return false;
        }
        return true;
    }
    static void utf8(unsigned u, std::string &s) {
        if (u < 0x80) s += char(u);
        else if (u < 0x800) { s += char(0xC0 | u >> 6); s += char(0x80 | (u & 63)); }
        else if (u < 0x10000) { s += char(0xE0 | u >> 12); s += char(0x80 | (u >> 6 & 63)); s += char(0x80 | (u & 63)); }
        else { s += char(0xF0 | u >> 18); s += char(0x80 | (u >> 12 & 63)); s += char(0x80 | (u >> 6 & 63)); s += char(0x80 | (u & 63)); }
    }
    bool string(std::string &s) {
        if (p >= e || *p != '"') return false;
        p++;
        while (p < e && *p != '"') {
            if (*p != '\\') { s += *p++; continue; }
            if (++p >= e) return false;
            char c = *p++;
            switch (c) {
            case 'n': s += '\n'; break; case 't': s += '\t'; break; case 'r': s += '\r'; break;
            case 'b': s += '\b'; break; case 'f': s += '\f'; break;
            case '"': case '\\': case '/': s += c; break;
            case 'u': {
                unsigned u; if (!hex4(u)) return false;
                if (u >= 0xD800 && u < 0xDC00) {
                    unsigned lo; const char *save = p;
                    if (lit("\\u") && hex4(lo) && lo >= 0xDC00 && lo < 0xE000) u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    else { p = save; u = 0xFFFD; }
                } else if (u >= 0xDC00 && u < 0xE000) u = 0xFFFD;
                utf8(u, s); break;
            }
            default: return false;
            }
        }
        if (p >= e) return false;
        p++; return true;
    }
    bool value(Value &v, int depth) {
        if (depth > 64) return false;
        ws(); if (p >= e) return false;
        if (*p == '{') {
            p++; v = Value::object(); ws();
            if (p < e && *p == '}') { p++; return true; }
            for (;;) {
                std::string k; Value c; ws();
                if (!string(k)) return false;
                ws(); if (p >= e || *p++ != ':') return false;
                if (!value(c, depth + 1)) return false;
                v.set(k, std::move(c)); ws();
                if (p >= e) return false;
                if (*p == ',') { p++; continue; }
                return *p++ == '}';
            }
        }
        if (*p == '[') {
            p++; v = Value::array(); ws();
            if (p < e && *p == ']') { p++; return true; }
            for (;;) {
                Value c; if (!value(c, depth + 1)) return false;
                v.push(std::move(c)); ws();
                if (p >= e) return false;
                if (*p == ',') { p++; continue; }
                return *p++ == ']';
            }
        }
        if (*p == '"') { std::string s; if (!string(s)) return false; v = Value(std::move(s)); return true; }
        if (lit("true")) { v = Value(true); return true; }
        if (lit("false")) { v = Value(false); return true; }
        if (lit("null")) { v = Value(); return true; }
        const char *b = p;
        while (p < e && strchr("+-0123456789.eE", *p) && *p) p++;
        if (b == p) return false;
        std::string t(b, p); char *end; double d = strtod(t.c_str(), &end);
        if (*end) return false;
        v = Value(d); return true;
    }
};
bool parse(const std::string &text, Value &out) {
    Parser p{text.data(), text.data() + text.size()};
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) p.p += 3;
    if (p.value(out, 0)) { p.ws(); if (p.p == p.e) return true; }
    out = Value(); return false;
}
}
