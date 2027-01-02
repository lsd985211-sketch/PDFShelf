// Minimal ordered JSON value used for the PDF Shelf data files.
#pragma once
#include <string>
#include <vector>
#include <utility>
#include <cmath>
#include <cstdint>
#include <stdexcept>

struct J {
    enum Type { Null, Bool, Int, Double, Str, Arr, Obj };
    Type t = Null;
    bool b = false;
    long long i = 0;
    double d = 0;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;

    J() = default;
    J(std::nullptr_t) : t(Null) {}
    J(bool v) : t(Bool), b(v) {}
    J(int v) : t(Int), i(v) {}
    J(long v) : t(Int), i(v) {}
    J(long long v) : t(Int), i(v) {}
    J(unsigned v) : t(Int), i((long long)v) {}
    J(double v) : t(Double), d(v) {}
    J(const char *v) : t(Str), s(v ? v : "") {}
    J(const std::string &v) : t(Str), s(v) {}
    static J arr() { J v; v.t = Arr; return v; }
    static J obj() { J v; v.t = Obj; return v; }

    bool isNull() const { return t == Null; }
    bool isBool() const { return t == Bool; }
    bool isInt() const { return t == Int; }
    bool isNum() const { return t == Int || t == Double; }
    bool isStr() const { return t == Str; }
    bool isArr() const { return t == Arr; }
    bool isObj() const { return t == Obj; }
    double num(double def = 0) const { return t == Int ? (double)i : t == Double ? d : def; }
    long long integer(long long def = 0) const { return t == Int ? i : t == Double ? (long long)d : def; }
    std::string str(const std::string &def = "") const { return t == Str ? s : def; }
    bool truthy() const { return !(t == Null || (t == Bool && !b)); }

    // Object access (non-const inserts for convenience on newly created objects).
    J &operator[](const std::string &k) {
        if (t != Obj) { t = Obj; o.clear(); }
        for (auto &p : o) if (p.first == k) return p.second;
        o.emplace_back(k, J());
        return o.back().second;
    }
    J &operator[](const char *k) { return (*this)[std::string(k)]; }
    const J *get(const std::string &k) const {
        if (t != Obj) return nullptr;
        for (auto &p : o) if (p.first == k) return &p.second;
        return nullptr;
    }
    const J *get(const char *k) const { return get(std::string(k)); }
    bool has(const std::string &k) const { return get(k) != nullptr; }
    const J &at(const std::string &k) const {
        const J *p = get(k);
        if (!p) throw std::runtime_error("missing json key: " + k);
        return *p;
    }
    void erase(const std::string &k) {
        if (t != Obj) return;
        for (size_t n = 0; n < o.size(); ++n) if (o[n].first == k) { o.erase(o.begin() + n); return; }
    }
    void push(const J &v) { if (t != Arr) { t = Arr; a.clear(); } a.push_back(v); }
    size_t size() const { return t == Arr ? a.size() : t == Obj ? o.size() : 0; }

    static J parse(const std::string &text, size_t *used = nullptr);
    std::string dump(int indent = -1, bool ensure_ascii = false) const;
};

// Parser helpers live in json.cpp.
