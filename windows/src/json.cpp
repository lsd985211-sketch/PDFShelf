#include "json.h"
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <iomanip>

namespace {
struct Parser {
    const std::string &s;
    size_t p = 0;
    explicit Parser(const std::string &src) : s(src) {}
    [[noreturn]] void fail(const char *m) { throw std::runtime_error(std::string("json: ") + m); }
    void ws() { while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n')) ++p; }
    char peek() { ws(); return p < s.size() ? s[p] : '\0'; }
    bool lit(const char *w) {
        size_t n = strlen(w);
        if (s.compare(p, n, w) == 0) { p += n; return true; }
        return false;
    }
    static void put_utf8(std::string &out, uint32_t cp) {
        if (cp <= 0x7f) out.push_back((char)cp);
        else if (cp <= 0x7ff) { out.push_back((char)(0xc0 | (cp >> 6))); out.push_back((char)(0x80 | (cp & 63))); }
        else if (cp <= 0xffff) { out.push_back((char)(0xe0 | (cp >> 12))); out.push_back((char)(0x80 | ((cp >> 6) & 63))); out.push_back((char)(0x80 | (cp & 63))); }
        else { out.push_back((char)(0xf0 | (cp >> 18))); out.push_back((char)(0x80 | ((cp >> 12) & 63))); out.push_back((char)(0x80 | ((cp >> 6) & 63))); out.push_back((char)(0x80 | (cp & 63))); }
    }
    std::string str() {
        if (s[p] != '"') fail("expected string");
        ++p;
        std::string out;
        while (p < s.size()) {
            unsigned char c = (unsigned char)s[p++];
            if (c == '"') return out;
            if (c != '\\') { out.push_back((char)c); continue; }
            if (p >= s.size()) fail("bad escape");
            char e = s[p++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (p + 4 > s.size()) fail("bad unicode");
                    auto hex4 = [&]() {
                        uint32_t v = 0;
                        for (int k = 0; k < 4; ++k) {
                            char h = s[p++];
                            v <<= 4;
                            if (h >= '0' && h <= '9') v |= (uint32_t)(h - '0');
                            else if (h >= 'a' && h <= 'f') v |= (uint32_t)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') v |= (uint32_t)(h - 'A' + 10);
                            else fail("bad hex");
                        }
                        return v;
                    };
                    uint32_t cp = hex4();
                    if (cp >= 0xd800 && cp <= 0xdbff && p + 6 <= s.size() && s[p] == '\\' && s[p + 1] == 'u') {
                        p += 2;
                        uint32_t lo = hex4();
                        cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                    }
                    put_utf8(out, cp);
                    break;
                }
                default: fail("bad escape");
            }
        }
        fail("unterminated string");
    }
    J number() {
        size_t start = p;
        bool flt = false;
        if (s[p] == '-') ++p;
        while (p < s.size() && s[p] >= '0' && s[p] <= '9') ++p;
        if (p < s.size() && s[p] == '.') { flt = true; ++p; while (p < s.size() && s[p] >= '0' && s[p] <= '9') ++p; }
        if (p < s.size() && (s[p] == 'e' || s[p] == 'E')) {
            flt = true; ++p;
            if (p < s.size() && (s[p] == '+' || s[p] == '-')) ++p;
            while (p < s.size() && s[p] >= '0' && s[p] <= '9') ++p;
        }
        std::string t = s.substr(start, p - start);
        if (t.empty() || t == "-") fail("bad number");
        if (!flt) {
            errno = 0;
            char *end = nullptr;
            long long v = strtoll(t.c_str(), &end, 10);
            if (errno == 0 && end && *end == 0) return J(v);
        }
        double dv = strtod(t.c_str(), nullptr);
        if (!std::isfinite(dv)) fail("non-finite number");
        return J(dv);
    }
    J value() {
        char c = peek();
        if (c == '{') {
            ++p;
            J out = J::obj();
            if (peek() == '}') { ++p; return out; }
            while (true) {
                ws();
                std::string k = str();
                if (peek() != ':') fail("expected colon");
                ++p;
                J v = value();
                bool replaced = false;
                for (auto &kv : out.o) if (kv.first == k) { kv.second = v; replaced = true; break; }
                if (!replaced) out.o.emplace_back(k, std::move(v));
                char n = peek();
                if (n == ',') { ++p; continue; }
                if (n == '}') { ++p; return out; }
                fail("expected , or }");
            }
        }
        if (c == '[') {
            ++p;
            J out = J::arr();
            if (peek() == ']') { ++p; return out; }
            while (true) {
                out.a.push_back(value());
                char n = peek();
                if (n == ',') { ++p; continue; }
                if (n == ']') { ++p; return out; }
                fail("expected , or ]");
            }
        }
        if (c == '"') return J(str());
        if (c == 't') { if (lit("true")) return J(true); fail("bad literal"); }
        if (c == 'f') { if (lit("false")) return J(false); fail("bad literal"); }
        if (c == 'n') { if (lit("null")) return J(); fail("bad literal"); }
        if (c == '-' || (c >= '0' && c <= '9')) return number();
        fail("unexpected character");
    }
};

std::string quote_str(const std::string &in, bool ascii) {
    std::string out;
    out.reserve(in.size() + 2);
    out.push_back('"');
    for (size_t i = 0; i < in.size();) {
        unsigned char c = (unsigned char)in[i];
        if (c == '"') { out += "\\\""; ++i; }
        else if (c == '\\') { out += "\\\\"; ++i; }
        else if (c == '\b') { out += "\\b"; ++i; }
        else if (c == '\f') { out += "\\f"; ++i; }
        else if (c == '\n') { out += "\\n"; ++i; }
        else if (c == '\r') { out += "\\r"; ++i; }
        else if (c == '\t') { out += "\\t"; ++i; }
        else if (c < 0x20) { char buf[8]; snprintf(buf, sizeof(buf), "\\u%04x", c); out += buf; ++i; }
        else if (c < 0x80) { out.push_back((char)c); ++i; }
        else if (!ascii) { out.push_back((char)c); ++i; }
        else {
            uint32_t cp = 0; int extra = 0;
            if ((c & 0xe0) == 0xc0) { cp = c & 0x1f; extra = 1; }
            else if ((c & 0xf0) == 0xe0) { cp = c & 0x0f; extra = 2; }
            else if ((c & 0xf8) == 0xf0) { cp = c & 0x07; extra = 3; }
            else { cp = 0xfffd; }
            if (i + extra >= in.size()) { cp = 0xfffd; extra = 0; }
            else for (int k = 0; k < extra; ++k) cp = (cp << 6) | ((unsigned char)in[i + 1 + k] & 0x3f);
            i += 1 + extra;
            char buf[16];
            if (cp <= 0xffff) { snprintf(buf, sizeof(buf), "\\u%04x", cp); out += buf; }
            else {
                cp -= 0x10000;
                snprintf(buf, sizeof(buf), "\\u%04x\\u%04x", 0xd800 + (cp >> 10), 0xdc00 + (cp & 0x3ff));
                out += buf;
            }
        }
    }
    out.push_back('"');
    return out;
}

void dump_to(const J &v, std::string &out, int indent, bool ascii, int depth) {
    auto nl = [&](int d) {
        if (indent < 0) return;
        out.push_back('\n');
        out.append((size_t)indent * d, ' ');
    };
    switch (v.t) {
        case J::Null: out += "null"; break;
        case J::Bool: out += v.b ? "true" : "false"; break;
        case J::Int: out += std::to_string(v.i); break;
        case J::Double: {
            if (!std::isfinite(v.d)) { out += "null"; break; }
            char buf[64];
            snprintf(buf, sizeof(buf), "%.17g", v.d);
            std::string n = buf;
            if (n.find('.') == std::string::npos && n.find('e') == std::string::npos && n.find('E') == std::string::npos) n += ".0";
            out += n;
            break;
        }
        case J::Str: out += quote_str(v.s, ascii); break;
        case J::Arr: {
            if (v.a.empty()) { out += "[]"; break; }
            out.push_back('[');
            for (size_t k = 0; k < v.a.size(); ++k) {
                if (k) out += indent >= 0 ? "," : ",";
                nl(depth + 1);
                dump_to(v.a[k], out, indent, ascii, depth + 1);
            }
            nl(depth);
            out.push_back(']');
            break;
        }
        case J::Obj: {
            if (v.o.empty()) { out += "{}"; break; }
            out.push_back('{');
            for (size_t k = 0; k < v.o.size(); ++k) {
                if (k) out.push_back(',');
                nl(depth + 1);
                out += quote_str(v.o[k].first, ascii);
                out += indent >= 0 ? ": " : ":";
                dump_to(v.o[k].second, out, indent, ascii, depth + 1);
            }
            nl(depth);
            out.push_back('}');
            break;
        }
    }
}
}

J J::parse(const std::string &text, size_t *used) {
    Parser ps(text);
    J v = ps.value();
    ps.ws();
    if (used) *used = ps.p;
    else if (ps.p != text.size()) throw std::runtime_error("json: trailing data");
    return v;
}

std::string J::dump(int indent, bool ascii) const {
    std::string out;
    dump_to(*this, out, indent, ascii, 0);
    return out;
}
