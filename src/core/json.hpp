// Small JSON value, parser and writer. Lookups on missing keys return null, never throw.
#pragma once
#include <map>
#include <string>
#include <vector>
namespace json {
class Value {
public:
    enum Type { Null, Bool, Number, String, Array, Object };
    Value() = default;
    Value(bool b) : t(Bool), b(b) {}
    Value(int n) : t(Number), n(n) {}
    Value(long n) : t(Number), n(double(n)) {}
    Value(long long n) : t(Number), n(double(n)) {}
    Value(double n) : t(Number), n(n) {}
    Value(const char *s) : t(String), s(s) {}
    Value(std::string s) : t(String), s(std::move(s)) {}
    static Value array() { Value v; v.t = Array; return v; }
    static Value object() { Value v; v.t = Object; return v; }
    Type type() const { return t; }
    bool isNull() const { return t == Null; }
    bool isString() const { return t == String; }
    bool isArray() const { return t == Array; }
    bool isObject() const { return t == Object; }
    std::string str(const std::string &def = "") const; // numbers are converted
    double num(double def = 0) const;                    // numeric strings are converted
    bool boolean(bool def = false) const { return t == Bool ? b : def; }
    const std::vector<Value> &items() const { return a; }
    const std::map<std::string, Value> &members() const { return o; }
    const Value &operator[](const std::string &k) const;
    const Value &operator[](const char *k) const { return (*this)[std::string(k)]; }
    void set(const std::string &k, Value v) { t = Object; o[k] = std::move(v); }
    void push(Value v) { t = Array; a.push_back(std::move(v)); }
    std::string dump() const;
private:
    Type t = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Value> a;
    std::map<std::string, Value> o;
};
// Returns false on malformed input; out is then null.
bool parse(const std::string &text, Value &out);
}
