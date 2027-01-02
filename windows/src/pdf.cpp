#include "pdf.h"
#include "util.h"
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <set>
#include <map>
#include <regex>
#include <mutex>

// Separate documents still share process-wide codec state, notably OpenJPEG.
// All threads, including export and cover inspection, must use the same locks.
fz_context *new_pdf_context() {
    static std::mutex locks[FZ_LOCK_MAX];
    static fz_locks_context callbacks{
        nullptr,
        [](void *, int i) { locks[i].lock(); },
        [](void *, int i) { locks[i].unlock(); }
    };
    return fz_new_context(nullptr, &callbacks, 32u << 20);
}


static double clamp01(double v, double lo = 0.0, double hi = 1.0) { return v < lo ? lo : v > hi ? hi : v; }
static double median_vec(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}
static double py_round4(double v) { return std::round(v * 10000.0) / 10000.0; }

// ---------------- UTF / normalization ----------------
std::string pdf_utf8_cp(int cp) {
    std::string s;
    if (cp < 0 || cp > 0x10ffff) cp = 0xfffd;
    if (cp <= 0x7f) s.push_back((char)cp);
    else if (cp <= 0x7ff) { s.push_back((char)(0xc0 | (cp >> 6))); s.push_back((char)(0x80 | (cp & 63))); }
    else if (cp <= 0xffff) { s.push_back((char)(0xe0 | (cp >> 12))); s.push_back((char)(0x80 | ((cp >> 6) & 63))); s.push_back((char)(0x80 | (cp & 63))); }
    else { s.push_back((char)(0xf0 | (cp >> 18))); s.push_back((char)(0x80 | ((cp >> 12) & 63))); s.push_back((char)(0x80 | ((cp >> 6) & 63))); s.push_back((char)(0x80 | (cp & 63))); }
    return s;
}
std::vector<int> pdf_utf32(const std::string &s) {
    std::vector<int> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        int cp = 0xfffd;
        if (c < 0x80) { cp = c; ++i; }
        else if ((c & 0xe0) == 0xc0 && i + 1 < s.size()) { cp = ((c & 0x1f) << 6) | ((unsigned char)s[i + 1] & 0x3f); i += 2; }
        else if ((c & 0xf0) == 0xe0 && i + 2 < s.size()) { cp = ((c & 0x0f) << 12) | (((unsigned char)s[i + 1] & 0x3f) << 6) | ((unsigned char)s[i + 2] & 0x3f); i += 3; }
        else if ((c & 0xf8) == 0xf0 && i + 3 < s.size()) { cp = ((c & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3f) << 12) | (((unsigned char)s[i + 2] & 0x3f) << 6) | ((unsigned char)s[i + 3] & 0x3f); i += 4; }
        else ++i;
        out.push_back(cp);
    }
    return out;
}
std::string pdf_utf8(const std::vector<int> &cps) {
    std::string out;
    for (int cp : cps) out += pdf_utf8_cp(cp);
    return out;
}
static bool is_space_cp(int c) {
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v' || c == 0xa0 || c == 0x3000 || c == 0x2009 || c == 0x202f || c == 0x200b) return true;
    if (c < 0x80) return false;
    return c == 0x85 || c == 0xfeff || c == 0x1680 || c == 0x2028 || c == 0x2029 || (c >= 0x2000 && c <= 0x200a) || c == 0x205f;
}
// Compatibility decomposition subset used by NFKC for the characters appearing in textbook text.
// Returns the normalized lower-case code points (without whitespace removal).
static void nfkc_map(int cp, std::vector<int> &out) {
    if (cp >= 0xff01 && cp <= 0xff5e) cp -= 0xfee0; // fullwidth ASCII
    if (cp == 0x3000 || cp == 0xa0) { out.push_back(' '); return; }
    if (cp==0x2010 || cp==0x2011) cp=0x2d;
    if (cp==0xb5) cp=0x3bc;
    if (cp>=0x391 && cp<=0x3ab && cp!=0x3a2) cp+=32;
    if (cp==0x3c2) cp=0x3c3;
    switch (cp) {
        case 0x2070: out.push_back('0'); return;
        case 0x00b9: out.push_back('1'); return;
        case 0x00b2: out.push_back('2'); return;
        case 0x00b3: out.push_back('3'); return;
        case 0x2074: out.push_back('4'); return; case 0x2075: out.push_back('5'); return;
        case 0x2076: out.push_back('6'); return; case 0x2077: out.push_back('7'); return;
        case 0x2078: out.push_back('8'); return; case 0x2079: out.push_back('9'); return;
        case 0x207a: out.push_back('+'); return; case 0x207b: out.push_back(0x2212); return;
        case 0x207c: out.push_back('='); return; case 0x207d: out.push_back('('); return; case 0x207e: out.push_back(')'); return;
        case 0x207f: out.push_back('n'); return;
        case 0x2080: out.push_back('0'); return; case 0x2081: out.push_back('1'); return;
        case 0x2082: out.push_back('2'); return; case 0x2083: out.push_back('3'); return;
        case 0x2084: out.push_back('4'); return; case 0x2085: out.push_back('5'); return;
        case 0x2086: out.push_back('6'); return; case 0x2087: out.push_back('7'); return;
        case 0x2088: out.push_back('8'); return; case 0x2089: out.push_back('9'); return;
        case 0x208a: out.push_back('+'); return; case 0x208b: out.push_back(0x2212); return;
        case 0x208c: out.push_back('='); return; case 0x208d: out.push_back('('); return; case 0x208e: out.push_back(')'); return;
        case 0xfb01: out.push_back('f'); out.push_back('i'); return;
        case 0xfb02: out.push_back('f'); out.push_back('l'); return;
        case 0x02c6: out.push_back('^'); return;
        default: break;
    }
    if (cp >= 0x30 && cp <= 0x39) { out.push_back(cp); return; }
    if (cp >= 0x41 && cp <= 0x5a) { out.push_back(cp + 32); return; }
    if (cp < 0x80) { out.push_back(cp); return; }
    // Latin-1 supplement lowercase
    if (cp >= 0xc0 && cp <= 0xde && cp != 0xd7) { out.push_back(cp + 32); return; }
    out.push_back(cp);
}
// One transformation for queries and page text. Each output code unit maps
// to its original UTF-16 offset, including extra carets inserted for exponents.
static void search_key(const std::wstring &text,std::wstring &key,std::vector<int> *source) {
    std::vector<int> mapped;
    key.reserve(text.size());
    if (source) source->reserve(text.size());
    bool raised=false;
    for (int i=0;i<(int)text.size();++i) {
        int c=text[i];
        if (c=='\n' && source) {
            key+=L'\n'; source->push_back(i); raised=false; continue;
        }
        bool super=c==0xb9 || c==0xb2 || c==0xb3 || c==0x2070 || (c>=0x2074 && c<=0x207b);
        if (super && !raised && !key.empty() && key.back()!=L'^' && key.back()!=L'\n') {
            key+=L'^'; if (source) source->push_back(i);
        }
        raised=super;
        if (c>=0x300 && c<=0x36f && !key.empty()) {
            wchar_t pair[]={key.back(),(wchar_t)c}, merged[4];
            if (FoldStringW(MAP_PRECOMPOSED,pair,2,merged,4)==1) {
                key.back()=merged[0]; continue;
            }
        }
        mapped.clear(); nfkc_map(c,mapped);
        for (int cp:mapped) if (!is_space_cp(cp)) {
            key+=wchar_t(cp==0x2212?'-':cp);
            if (source) source->push_back(i);
        }
    }
}
static std::string norm_impl(const std::string &text, bool) {
    std::wstring key;
    search_key(to_wide(text),key,nullptr);
    return to_utf8(key);
}
std::string pdf_norm_text(const std::string &text) { return norm_impl(text, false); }
std::string pdf_keyword(const std::string &text) { return norm_impl(text, true); }
std::string pdf_normal_char(const std::string &c) { return norm_impl(c, false); }

// ---------------- line boxes / pick / select ----------------
std::vector<std::array<double, 4>> pdf_line_boxes4(const std::vector<std::array<double, 4>> &boxes) {
    std::vector<std::array<double, 4>> runs;
    for (auto &bx : boxes) {
        double x = bx[0], y = bx[1], r = bx[2], b = bx[3];
        if (!runs.empty()) {
            auto &last = runs.back();
            double l = last[0], t = last[1], a = last[2], h = last[3];
            double small = std::min(h - t, b - y), big = std::max(h - t, b - y);
            double gap = std::max(x - a, l - r);
            if (small > 0 && std::min(h, b) - std::max(t, y) >= small * 0.48 &&
                std::abs(y + b - t - h) <= big * 1.12 && gap <= big * 0.50) {
                last = {std::min(l, x), std::min(t, y), std::max(a, r), std::max(h, b)};
                continue;
            }
        }
        runs.push_back({x, y, r, b});
    }
    return runs;
}
bool pdf_pick(const std::vector<PdfLine> &lines, double x, double y, bool strict, int &line_out, int &char_out) {
    if (lines.empty()) return false;
    size_t best = 0;
    double bestd = 1e300;
    for (size_t n = 0; n < lines.size(); ++n) {
        const auto &l = lines[n];
        double dx = std::max({l.x - x, 0.0, x - l.r});
        double dy = std::max({l.y - y, 0.0, y - l.y - l.size});
        double d = dx * dx + dy * dy * 5;
        if (d < bestd) { bestd = d; best = n; }
    }
    const auto &l = lines[best];
    if (l.chars.empty()) return false;
    size_t bk = 0;
    double bkd = 1e300;
    for (size_t n = 0; n < l.chars.size(); ++n) {
        const auto &ch = l.chars[n];
        double cx = (ch.x + ch.r) / 2, cy = (ch.y + ch.b) / 2;
        double d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
        if (d < bkd) { bkd = d; bk = n; }
    }
    const auto &ch = l.chars[bk];
    if (strict) {
        bool space = ch.ch == " " || (ch.ch.size() == 1 && is_space_cp((unsigned char)ch.ch[0]));
        if (space || !(ch.x - 0.001 <= x && x <= ch.r + 0.001 && ch.y - 0.001 <= y && y <= ch.b + 0.001)) return false;
    }
    line_out = (int)best;
    char_out = (int)bk;
    return true;
}
PdfSelection pdf_select(const std::vector<std::span<const PdfLine>> &mono, std::pair<int, std::pair<int, int>> start,
                        std::pair<int, std::pair<int, int>> end, bool skipTables) {
    auto A = std::make_tuple(start.first, start.second.first, start.second.second);
    auto B = std::make_tuple(end.first, end.second.first, end.second.second);
    int p, s, k, q, t, u;
    if (B < A) { std::tie(p, s, k) = B; std::tie(q, t, u) = A; }
    else { std::tie(p, s, k) = A; std::tie(q, t, u) = B; }
    PdfSelection out;
    for (int i = p; i <= q; ++i) {
        if (i < 0 || i >= (int)mono.size()) continue;
        std::vector<std::array<double, 4>> page_boxes;
        const auto &lines = mono[i];
        // Keep a table explicitly touched at either end, in either direction.
        // The same decision controls both the quote and its highlight geometry.
        const int firstTable = i==p && s>=0 && s<(int)lines.size() ? lines[s].table : 0;
        const int lastTable = i==q && t>=0 && t<(int)lines.size() ? lines[t].table : 0;
        const int last=i==q?std::min(t,(int)lines.size()-1):(int)lines.size()-1;
        for (int j=i==p?std::max(0,s):0;j<=last;++j) {
            const auto &l = lines[j];
            if (skipTables && l.table && l.table!=firstTable && l.table!=lastTable) continue;
            if (l.skip && !((i == p && j == s) || (i == q && j == t))) continue;
            int from = (i == p && j == s) ? k : 0;
            int to = (i == q && j == t) ? u : (int)l.chars.size() - 1;
            if (from < 0) from = 0;
            if (to >= (int)l.chars.size()) to = (int)l.chars.size() - 1;
            if (from > to) continue;
            std::string text;
            text.reserve(3*(to-from+1));
            std::vector<std::array<double, 4>> boxes;
            boxes.reserve(to-from+1);
            for (int n = from; n <= to; ++n) {
                text += l.chars[n].ch;
                boxes.push_back({l.chars[n].x, l.chars[n].y, l.chars[n].r, l.chars[n].b});
            }
            // Ignore selections containing only whitespace.
            size_t a = 0, b = text.size();
            while (a < b && (unsigned char)text[a] <= ' ') ++a;
            while (b > a && (unsigned char)text[b - 1] <= ' ') --b;
            if (b<=a) continue;
            if (!out.quote.empty()) out.quote+='\n';
            out.quote.append(text,a,b-a);
            auto runs = pdf_line_boxes4(boxes);
            page_boxes.insert(page_boxes.end(), runs.begin(), runs.end());
        }
        if (!page_boxes.empty()) out.parts.emplace_back(i+1,std::move(page_boxes));
    }
    return out;
}

// ---------------- MuPDF helpers ----------------
namespace {
struct MErr { int code = 0; std::string msg; };
}

struct PdfDoc::Impl {
    fz_context *ctx = nullptr;
    fz_document *doc = nullptr;
    std::vector<PdfPageSize> sizes;
    struct Cache { int page = -1; fz_display_list *dl = nullptr; };
    Cache cache[3];
    bool opened = false;

    Impl() = default;
    ~Impl() { close(); }
    void close() {
        for (auto &c : cache) { if (c.dl) { fz_drop_display_list(ctx, c.dl); c = {}; } }
        if (doc) { fz_drop_document(ctx, doc); doc = nullptr; }
        if (ctx) { fz_drop_context(ctx); ctx = nullptr; }
        opened = false;
        sizes.clear();
    }
    [[noreturn]] void throw_err(const std::string &prefix) {
        std::string msg = prefix + ": " + (ctx ? fz_caught_message(ctx) : "error");
        throw std::runtime_error(msg);
    }
    fz_page *load_page(int i) {
        fz_page *pg = nullptr;
        int err = 0; char msg[256] = {0};
        fz_var(pg);
        fz_try(ctx) { pg = fz_load_page(ctx, doc, i); }
        fz_catch(ctx) { err = fz_caught(ctx); snprintf(msg, sizeof(msg), "%s", fz_caught_message(ctx)); }
        if (err || !pg) throw std::runtime_error(std::string("PDF 页面读取失败: ") + msg);
        return pg;
    }
    fz_display_list *display(int i) {
        int k = 0;
        while (k < 3 && !(cache[k].dl && cache[k].page == i)) ++k;
        if (k == 3) {
            if (i % 8 == 0) fz_shrink_store(ctx, 70);
            k = 2;
            if (cache[k].dl) { fz_drop_display_list(ctx, cache[k].dl); cache[k] = {}; }
            fz_page *pg = load_page(i);
            fz_display_list *dl = nullptr;
            int err = 0; char msg[256] = {0};
            fz_var(dl);
            fz_try(ctx) { dl = fz_new_display_list_from_page(ctx, pg); }
            fz_catch(ctx) { err = fz_caught(ctx); snprintf(msg, sizeof(msg), "%s", fz_caught_message(ctx)); }
            fz_drop_page(ctx, pg);
            if (err || !dl) throw std::runtime_error(std::string("PDF 页面解析失败: ") + msg);
            cache[k].page = i;
            cache[k].dl = dl;
        }
        Cache c = cache[k];
        while (k > 0) { cache[k] = cache[k - 1]; --k; }
        cache[0] = c;
        return cache[0].dl;
    }
    fz_stext_page *stext(int page, bool images) {
        fz_page *pg = load_page(page);
        fz_stext_page *tp = nullptr;
        int err = 0; char msg[256] = {0};
        fz_var(tp);
        fz_try(ctx) {
            fz_stext_options opts{};
            fz_init_stext_options(ctx, &opts);
            opts.flags = images ? FZ_STEXT_PRESERVE_IMAGES | FZ_STEXT_COLLECT_VECTORS | FZ_STEXT_LAZY_VECTORS : 0;
            tp = fz_new_stext_page_from_page(ctx, pg, &opts);
        }
        fz_catch(ctx) { err = fz_caught(ctx); snprintf(msg, sizeof(msg), "%s", fz_caught_message(ctx)); }
        fz_drop_page(ctx, pg);
        if (err || !tp) throw std::runtime_error(std::string("PDF 文字提取失败: ") + msg);
        return tp;
    }
    int page_rotation(int page) {
        // Read the PDF page's /Rotate (inherited) through the low-level PDF API.
        int rot = 0;
        pdf_document *pdoc = nullptr;
        int err = 0;
        fz_var(pdoc);
        fz_try(ctx) { pdoc = pdf_specifics(ctx, doc); }
        fz_catch(ctx) { err = 1; }
        if (err || !pdoc) return 0;
        fz_try(ctx) {
            pdf_obj *po = pdf_lookup_page_obj(ctx, pdoc, page);
            if (po) {
                pdf_obj *r = pdf_dict_get_inheritable(ctx, po, PDF_NAME(Rotate));
                if (r) rot = pdf_to_int(ctx, r);
            }
        }
        fz_catch(ctx) { rot = 0; }
        rot = ((rot % 360) + 360) % 360;
        return rot;
    }
};

PdfDoc::PdfDoc() : impl(std::make_unique<Impl>()) {}
PdfDoc::~PdfDoc() = default;

void PdfDoc::open(const std::filesystem::path &path, std::span<const PdfPageSize> knownSizes) {
    impl->close();
    if (!impl->ctx) {
        impl->ctx = new_pdf_context();
        if (!impl->ctx) throw std::runtime_error("无法初始化 MuPDF");
        fz_register_document_handlers(impl->ctx);
    }
    std::string u8 = utf8(path);
    fz_document *doc = nullptr;
    int err = 0; char msg[256] = {0};
    fz_var(doc);
    fz_try(impl->ctx) { doc = fz_open_document(impl->ctx, u8.c_str()); }
    fz_catch(impl->ctx) { err = fz_caught(impl->ctx); snprintf(msg, sizeof(msg), "%s", fz_caught_message(impl->ctx)); }
    if (err || !doc) throw std::runtime_error(std::string("无法打开 PDF: ") + msg);
    impl->doc = doc;
    int needspw = 0;
    fz_try(impl->ctx) { needspw = fz_needs_password(impl->ctx, doc); }
    fz_catch(impl->ctx) { impl->close(); throw std::runtime_error("无法读取 PDF"); }
    if (needspw) { impl->close(); throw std::runtime_error("这份 PDF 需要密码，请选择已解锁的文件。"); }
    int n = 0;
    fz_try(impl->ctx) { n = fz_count_pages(impl->ctx, doc); }
    fz_catch(impl->ctx) { impl->close(); throw std::runtime_error("PDF 没有可显示的页面"); }
    if (n < 1) { impl->close(); throw std::runtime_error("PDF 没有可显示的页面"); }
    if (n > 20000) { impl->close(); throw std::runtime_error("PDF 页数过多"); }
    // A worker opening the same verified file can reuse its immutable
    // page geometry without parsing the entire book on the first gesture.
    if (!knownSizes.empty() && knownSizes.size()==size_t(n)) {
        impl->sizes.assign(knownSizes.begin(),knownSizes.end());
        impl->opened = true;
        return;
    }
    impl->sizes.clear();
    impl->sizes.reserve(n);
    for (int i = 0; i < n; ++i) {
        fz_page *pg = impl->load_page(i);
        fz_rect b{};
        int e = 0;
        fz_try(impl->ctx) { b = fz_bound_page(impl->ctx, pg); }
        fz_catch(impl->ctx) { e = 1; }
        int rot = impl->page_rotation(i);
        fz_drop_page(impl->ctx, pg);
        if (e) { impl->close(); throw std::runtime_error("PDF 页面尺寸读取失败"); }
        PdfPageSize ps;
        ps.w = b.x1 - b.x0; ps.h = b.y1 - b.y0;
        if (!(ps.w >= 1 && ps.h >= 1 && ps.w < 200000 && ps.h < 200000)) { impl->close(); throw std::runtime_error("PDF 页面尺寸异常"); }
        ps.rot = rot;
        impl->sizes.push_back(ps);
    }
    impl->opened = true;
}
void PdfDoc::close() { impl->close(); }
bool PdfDoc::is_open() const { return impl->opened && impl->doc; }
int PdfDoc::count() const { return (int)impl->sizes.size(); }
const std::vector<PdfPageSize> &PdfDoc::pages() const { return impl->sizes; }
void PdfDoc::shrink_store(int percent) { if (impl->ctx) fz_shrink_store(impl->ctx, percent); }
void PdfDoc::empty_store() { if (impl->ctx) fz_empty_store(impl->ctx); }

static bool is_digit_str(const std::string &s) {
    if (s.empty()) return false;
    for (char c : s) if (c < '0' || c > '9') return false;
    return true;
}

#include "table_selection.inc"

static std::vector<PdfLine> build_lines(fz_context *ctx, fz_stext_page *tp, double pw, double ph, bool rotated) {
    struct RawChar { std::string ch; double x, y, r, b; };
    auto norm_rect = [&](fz_rect q) -> std::array<double, 4> {
        double x = clamp01((q.x0) / pw), y = clamp01((q.y0) / ph), r = clamp01((q.x1) / pw), b = clamp01((q.y1) / ph);
        return {x, y, r, b};
    };
    std::vector<std::vector<RawChar>> parts;
    for (fz_stext_block *blk = tp->first_block; blk; blk = blk->next) {
        if (blk->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (fz_stext_line *ln = blk->u.t.first_line; ln; ln = ln->next) {
            std::vector<RawChar> part;
            for (fz_stext_char *ch = ln->first_char; ch; ch = ch->next) {
                fz_rect q = fz_rect_from_quad(ch->quad);
                auto b = norm_rect(q);
                if (b[0] < b[2] && b[1] < b[3]) part.push_back({pdf_utf8_cp(ch->c), b[0], b[1], b[2], b[3]});
            }
            if (!part.empty()) parts.push_back(std::move(part));
        }
    }
    struct LineBuf { std::vector<RawChar> chars; };
    std::vector<LineBuf> lines;
    for (auto &part : parts) {
        bool merged = false;
        if (!lines.empty()) {
            auto &prev = lines.back().chars.back();
            std::vector<std::array<double, 4>> two = {{prev.x, prev.y, prev.r, prev.b}, {part[0].x, part[0].y, part[0].r, part[0].b}};
            if (pdf_line_boxes4(two).size() == 1) {
                for (auto &c : part) lines.back().chars.push_back(c);
                merged = true;
            }
        }
        if (!merged) lines.push_back({part});
    }
    // metrics
    const char *sup_from = "0123456789+-−()";
    const char *sup_to = "⁰¹²³⁴⁵⁶⁷⁸⁹⁺⁻⁻⁽⁾";
    const char *sub_to = "₀₁₂₃₄₅₆₇₈₉₊₋₋₍₎";
    std::vector<int> sup_to_cp, sub_to_cp;
    for (const char *p = sup_to; *p; ) { int cp; unsigned char c = (unsigned char)*p; if (c < 0x80) { cp = c; ++p; } else { int n = (c & 0xe0) == 0xc0 ? 2 : 3; std::string t(p, n); auto v = pdf_utf32(t); cp = v.empty() ? 0 : v[0]; p += n; } sup_to_cp.push_back(cp); }
    for (const char *p = sub_to; *p; ) { int cp; unsigned char c = (unsigned char)*p; if (c < 0x80) { cp = c; ++p; } else { int n = (c & 0xe0) == 0xc0 ? 2 : 3; std::string t(p, n); auto v = pdf_utf32(t); cp = v.empty() ? 0 : v[0]; p += n; } sub_to_cp.push_back(cp); }
    std::vector<int> from_cp = pdf_utf32(sup_from);

    std::vector<PdfLine> result;
    for (auto &lb : lines) {
        auto &chars = lb.chars;
        if (chars.empty()) continue;
        double typical = 0, baseline = 0;
        bool rotate_ok = !rotated;
        if (rotate_ok && chars.size() >= 3) {
            std::vector<double> hs, bs;
            for (auto &c : chars) { hs.push_back(c.b - c.y); bs.push_back(c.b); }
            typical = median_vec(hs);
            baseline = median_vec(bs);
            for (size_t j = 0; j < chars.size(); ++j) {
                auto &ch = chars[j];
                if (!j) continue;
                auto v = pdf_utf32(ch.ch);
                if (v.size() != 1) continue;
                int idx = -1;
                for (size_t q = 0; q < from_cp.size(); ++q) if (from_cp[q] == v[0]) { idx = (int)q; break; }
                if (idx < 0) continue;
                double hh = ch.b - ch.y;
                if (!(0.37 * typical < hh && hh < 0.81 * typical)) continue;
                double rise = (baseline - ch.b) / typical;
                if (0.24 < rise && rise < 0.97) { if (idx < (int)sup_to_cp.size()) ch.ch = pdf_utf8_cp(sup_to_cp[idx]); }
                else if (-0.65 < rise && rise < -0.055) { if (idx < (int)sub_to_cp.size()) ch.ch = pdf_utf8_cp(sub_to_cp[idx]); }
            }
        }
        PdfLine line;
        std::string text;
        std::vector<double> hs;
        double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
        for (auto &c : chars) {
            text += c.ch;
            hs.push_back(c.b - c.y);
            x0 = std::min(x0, c.x); y0 = std::min(y0, c.y); x1 = std::max(x1, c.r); y1 = std::max(y1, c.b);
            line.chars.push_back({c.ch, c.x, c.y, c.r, c.b});
        }
        line.text = text;
        line.x = x0; line.y = y0; line.r = x1; line.b = y1;
        line.size = median_vec(hs);
        line.skip = false;
        result.push_back(std::move(line));
    }
    if (rotated) return result;
    // body font size (most common rounded size among long lines, weighted by characters)
    std::map<double, int> body;
    for (auto &l : result) if ((int)pdf_utf32(l.text).size() > 10) body[py_round4(l.size)] += (int)pdf_utf32(l.text).size();
    double main_size = 0; int main_n = -1;
    for (auto &kv : body) if (kv.second > main_n) { main_n = kv.second; main_size = kv.first; }
    // dual column check
    std::vector<PdfLine *> left, right;
    for (auto &l : result) {
        if ((int)pdf_utf32(l.text).size() > 8 && l.x < 0.28 && l.r > 0.35 && l.r < 0.54) left.push_back(&l);
        if ((int)pdf_utf32(l.text).size() > 8 && l.x > 0.46 && l.x < 0.68 && l.r > 0.72) right.push_back(&l);
    }
    bool dual = false;
    if (std::min(left.size(), right.size()) >= 4) {
        double maxlr = 0, minrx = 2;
        for (auto *l : left) maxlr = std::max(maxlr, l->r);
        for (auto *l : right) minrx = std::min(minrx, l->x);
        dual = maxlr <= minrx + 0.012;
    }
    std::stable_sort(result.begin(), result.end(), [&](const PdfLine &a, const PdfLine &b) {
        int ca = (int)(dual && a.x >= 0.48), cb = (int)(dual && b.x >= 0.48);
        if (ca != cb) return ca < cb;
        if (a.y != b.y) return a.y < b.y;
        return a.x < b.x;
    });
    auto trim_text = [](const std::string &s) {
        auto cps = pdf_utf32(s);
        size_t a = 0, b = cps.size();
        while (a < b && is_space_cp(cps[a])) ++a;
        while (b > a && is_space_cp(cps[b - 1])) --b;
        return pdf_utf8(std::vector<int>(cps.begin() + a, cps.begin() + b));
    };
    auto is_margin = [&](const PdfLine &l) {
        std::string t = trim_text(l.text);
        if (l.y > 0.93 && is_digit_str(t)) return true;
        if (l.y < 0.05) {
            auto cps = pdf_utf32(l.text);
            // ^第.{1,8}[章篇]
            if (cps.size() >= 3 && cps[0] == 0x7b2c) {
                for (size_t n = 1; n <= 8 && 1 + n < cps.size(); ++n) {
                    if (cps[1 + n] == 0x7ae0 || cps[1 + n] == 0x7bc7) return true;
                }
            }
        }
        return false;
    };
    auto is_caption = [&](const PdfLine &l) {
        auto cps = pdf_utf32(l.text);
        size_t i = 0;
        auto skipws = [&] { while (i < cps.size() && is_space_cp(cps[i])) ++i; };
        skipws();
        if (i >= cps.size() || cps[i] != 0x56fe) return false; // 图
        ++i; skipws();
        size_t d0 = i; while (i < cps.size() && cps[i] >= '0' && cps[i] <= '9') ++i;
        if (i == d0) return false;
        skipws();
        if (i >= cps.size()) return false;
        int sep = cps[i];
        if (!(sep == '-' || sep == 0xff0d || sep == 0x2013 || sep == 0x2014 || sep == '.' || sep == 0xff0e)) return false;
        ++i; skipws();
        size_t d1 = i; while (i < cps.size() && cps[i] >= '0' && cps[i] <= '9') ++i;
        if (i == d1) return false;
        if (i < cps.size() && cps[i] >= '0' && cps[i] <= '9') return false;
        // (?!\s*(所示|显示|表明|中[的为可]|可见))
        size_t j = i; while (j < cps.size() && is_space_cp(cps[j])) ++j;
        auto starts = [&](const std::vector<int> &pat) {
            if (j + pat.size() > cps.size()) return false;
            for (size_t k = 0; k < pat.size(); ++k) if (cps[j + k] != pat[k]) return false;
            return true;
        };
        const std::vector<std::vector<int>> words = {{0x6240,0x793a},{0x663e,0x793a},{0x8868,0x660e},{0x4e2d,0x7684},{0x4e2d,0x4e3a},{0x4e2d,0x53ef},{0x53ef,0x89c1}};
        for (auto &w : words) if (starts(w)) return false;
        return true;
    };
    bool have_caption = false;
    PdfLine caption{};
    for (auto &l : result) {
        bool margin = is_margin(l);
        std::string t = trim_text(l.text);
        bool cap = is_caption(l) && (l.size < main_size * 0.96 || (l.x > 0.19 && (int)pdf_utf32(t).size() < 46));
        if (cap) { caption = l; have_caption = true; }
        else if (have_caption && !(0 < l.y - caption.y && l.y - caption.y < 1.95 * caption.size && l.size < main_size * 0.96 && std::abs(l.x - caption.x) < 0.38)) {
            have_caption = false;
        }
        if (have_caption) { caption = l; }
        l.skip = margin || have_caption;
    }
    table_selection::mark(result, tp, pw, ph);
    return result;
}

PdfLayer PdfDoc::layer(int page) {
    if (page < 0 || page >= count()) throw std::runtime_error("页码超出范围");
    fz_stext_page *tp = impl->stext(page, true);
    double pw = impl->sizes[page].w, ph = impl->sizes[page].h;
    PdfLayer out;
    out.lines = build_lines(impl->ctx, tp, pw, ph, impl->sizes[page].rot != 0);
    // image blocks
    for (fz_stext_block *blk = tp->first_block; blk; blk = blk->next) {
        if (blk->type != FZ_STEXT_BLOCK_IMAGE) continue;
        double a = clamp01(blk->bbox.x0 / pw), b = clamp01(blk->bbox.y0 / ph);
        double x = clamp01(blk->bbox.x1 / pw), y = clamp01(blk->bbox.y1 / ph);
        double area = (x - a) * (y - b);
        auto *image = blk->u.i.image;
        if (area > 0 && area < 0.92)
            out.images.push_back({a, b, x, y, image ? double(image->w) * image->h : 0.0});
    }
    fz_drop_stext_page(impl->ctx, tp);
    // links
    fz_page *pg = impl->load_page(page);
    fz_link *links = nullptr;
    int err = 0; char msg[256] = {0};
    fz_var(links);
    fz_try(impl->ctx) { links = fz_load_links(impl->ctx, pg); }
    fz_catch(impl->ctx) { err = fz_caught(impl->ctx); snprintf(msg, sizeof(msg), "%s", fz_caught_message(impl->ctx)); }
    if (!err && links) {
        for (fz_link *lk = links; lk; lk = lk->next) {
            if (lk->rect.x1 <= lk->rect.x0 || lk->rect.y1 <= lk->rect.y0) continue;
            PdfLink pl;
            pl.a = clamp01(lk->rect.x0 / pw); pl.b = clamp01(lk->rect.y0 / ph);
            pl.x = clamp01(lk->rect.x1 / pw); pl.y = clamp01(lk->rect.y1 / ph);
            pl.page = -1;
            if (lk->uri && *lk->uri) {
                float xp = 0, yp = 0;
                fz_location loc = fz_make_location(-1, -1);
                int e = 0;
                fz_try(impl->ctx) { loc = fz_resolve_link(impl->ctx, impl->doc, lk->uri, &xp, &yp); }
                fz_catch(impl->ctx) { e = 1; }
                if (!e && loc.page >= 0 && loc.page < count()) {
                    pl.page = loc.page;
                    if (yp > 0) pl.yfrac = clamp01(yp / impl->sizes[loc.page].h, 0, 0.999);
                    if (pl.yfrac < 0) pl.yfrac = 0;
                } else {
                    std::string u = lk->uri;
                    if (u.compare(0, 7, "http://") && u.compare(0, 8, "https://")) u.clear();
                    pl.uri = u;
                }
            }
            out.links.push_back(pl);
        }
        fz_drop_link(impl->ctx, links);
    } else if (links) fz_drop_link(impl->ctx, links);
    fz_drop_page(impl->ctx, pg);
    return out;
}

std::vector<PdfTocRow> PdfDoc::outline() {
    std::vector<PdfTocRow> out;
    fz_outline *root = nullptr;
    int err = 0; char msg[256] = {0};
    fz_var(root);
    fz_try(impl->ctx) { root = fz_load_outline(impl->ctx, impl->doc); }
    fz_catch(impl->ctx) { err = fz_caught(impl->ctx); snprintf(msg, sizeof(msg), "%s", fz_caught_message(impl->ctx)); }
    if (err) throw std::runtime_error(std::string("目录读取失败: ") + msg);
    if (!root) return out;
    auto collapse = [](const std::string &title) {
        auto cps = pdf_utf32(title);
        std::string s;
        bool inws = false;
        for (int cp : cps) {
            if (is_space_cp(cp)) { if (!inws && !s.empty()) s.push_back(' '); inws = true; }
            else { s += pdf_utf8_cp(cp); inws = false; }
        }
        return trim_text(s);
    };
    struct Node { fz_outline *o; int level; };
    std::vector<Node> stack;
    stack.push_back({root, 1});
    while (!stack.empty()) {
        Node n = stack.back(); stack.pop_back();
        fz_outline *o = n.o;
        PdfTocRow r; r.level = n.level;
        std::string label = o->title ? collapse(o->title) : "";
        int page = o->page.page; // 0-based
        if (page >= 0 && page < count()) {
            r.page = page + 1;
            r.pos = page + (o->y > 0 ? clamp01(o->y / impl->sizes[page].h, 0, 0.999) : 0);
            r.hasPos = true;
        }
        if (label.empty()) label = r.hasPos ? ("第 " + std::to_string(r.page) + " 页") : "未命名章节";
        r.title = label;
        out.push_back(r);
        // Push next first so down is processed before next at the same level.
        if (o->next) stack.push_back({o->next, n.level});
        if (o->down) stack.push_back({o->down, n.level + 1});
    }
    fz_drop_outline(impl->ctx, root);
    return out;
}

bool PdfDoc::has_page_labels() {
    bool has = false;
    pdf_document *pdoc = nullptr;
    int err = 0;
    fz_var(pdoc);
    fz_try(impl->ctx) { pdoc = pdf_specifics(impl->ctx, impl->doc); }
    fz_catch(impl->ctx) { err = 1; }
    if (err || !pdoc) return false;
    fz_try(impl->ctx) {
        pdf_obj *root = pdf_dict_get(impl->ctx, pdf_trailer(impl->ctx, pdoc), PDF_NAME(Root));
        pdf_obj *pl = root ? pdf_dict_get(impl->ctx, root, PDF_NAME(PageLabels)) : nullptr;
        has = pl != nullptr;
    }
    fz_catch(impl->ctx) { has = false; }
    return has;
}
std::string PdfDoc::page_label_raw(int page) {
    if (page < 0 || page >= count()) return {};
    if (!has_page_labels()) return {};
    fz_page *pg = impl->load_page(page);
    char buf[512] = {0};
    int err = 0; std::string msg;
    fz_try(impl->ctx) { const char *p = fz_page_label(impl->ctx, pg, buf, (int)sizeof(buf)); if (p && p != buf) snprintf(buf, sizeof(buf), "%s", p); }
    fz_catch(impl->ctx) { err = 1; msg = fz_caught_message(impl->ctx); }
    fz_drop_page(impl->ctx, pg);
    if (err) return {};
    return buf;
}

// Extract text words near top/bottom margins for printed page inference.
std::vector<int> PdfDoc::folio_numbers(int page) {
    std::vector<int> out;
    if (page < 0 || page >= count()) return out;
    if (impl->sizes[page].rot != 0) return out;
    fz_stext_page *tp = impl->stext(page, false);
    double pw = impl->sizes[page].w, ph = impl->sizes[page].h;
    // build words from characters separated by spaces
    struct Word { std::vector<int> cps; double x, y, r, b; };
    std::vector<Word> words;
    for (fz_stext_block *blk = tp->first_block; blk; blk = blk->next) {
        if (blk->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (fz_stext_line *ln = blk->u.t.first_line; ln; ln = ln->next) {
            Word cur{};
            auto flush = [&] {
                if (!cur.cps.empty()) { words.push_back(cur); cur = Word{}; }
            };
            for (fz_stext_char *ch = ln->first_char; ch; ch = ch->next) {
                if (ch->c == ' ' || ch->c == 0xa0 || ch->c == 0x3000 || ch->c == '\t') { flush(); continue; }
                fz_rect q = fz_rect_from_quad(ch->quad);
                double x = q.x0 / pw, y = q.y0 / ph, r = q.x1 / pw, b = q.y1 / ph;
                if (cur.cps.empty()) { cur.x = x; cur.y = y; cur.r = r; cur.b = b; }
                else { cur.x = std::min(cur.x, x); cur.y = std::min(cur.y, y); cur.r = std::max(cur.r, r); cur.b = std::max(cur.b, b); }
                cur.cps.push_back(ch->c);
            }
            flush();
        }
    }
    fz_drop_stext_page(impl->ctx, tp);
    // decode utf8 lines and trim set " ·-—–.()（）[]【】第页 "
    static const std::vector<std::vector<int>> trims = {{' '},{0xb7},{'-'},{0x2014},{0x2013},{'.'},{'('},{')'},{0xff08},{0xff09},{'['},{']'},{0x3010},{0x3011},{0x7b2c},{0x9875}};
    for (auto &w : words) {
        double x0 = w.x * pw, x1 = w.r * pw, y0 = w.y * ph, y1 = w.b * ph;
        (void)x0; (void)x1;
        if (!(y1 <= ph * 0.10 || y0 >= ph * 0.90)) continue;
        // trim
        size_t a = 0, b = w.cps.size();
        auto is_trim = [&](int cp) {
            for (auto &t : trims) if (t.size() == 1 && t[0] == cp) return true;
            return false;
        };
        while (a < b && (is_space_cp(w.cps[a]) || is_trim(w.cps[a]))) ++a;
        while (b > a && (is_space_cp(w.cps[b - 1]) || is_trim(w.cps[b - 1]))) --b;
        if (b - a == 0 || b - a > 6) continue;
        int n = 0; bool digits = true;
        for (size_t i = a; i < b; ++i) {
            if (w.cps[i] < '0' || w.cps[i] > '9') { digits = false; break; }
            n = n * 10 + (w.cps[i] - '0');
        }
        if (digits && n >= 1) out.push_back(n);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

SearchTerms split_terms(const std::wstring &query, bool body) {
    SearchTerms out;
    std::wstring word;
    auto flush=[&] {
        if (word.empty()) return;
        auto term=body ? to_wide(pdf_keyword(to_utf8(word))) : lower_wide(word);
        if (!term.empty() && std::find(out.begin(),out.end(),term)==out.end()) out.push_back(std::move(term));
        word.clear();
    };
    for (auto c:query) { if (is_space_cp(c)) flush(); else word+=c; }
    flush();
    return out;
}
bool contains_terms(const std::wstring &text,const SearchTerms &terms) {
    for (const auto &t:terms) if (text.find(t)==std::wstring::npos) return false;
    return true;
}

// Keep layout breaks distinct from wrapped lines. In particular, a new block
// alone is not a paragraph break in PDFs produced by many textbook publishers.
std::string PdfDoc::search_text(int page,std::vector<std::array<double,4>> *geometry,SearchLayout *layout) {
    if (page<0 || page>=count()) return {};
    auto tp=impl->stext(page,false);
    double pw=impl->sizes[page].w,ph=impl->sizes[page].h;
    std::string raw;
    fz_stext_line *prev=nullptr;
    int last=0;
    auto latin=[](int c){return (c>='A' && c<='Z') || (c>='a' && c<='z') || (c>='0' && c<='9');};
    for (auto blk=tp->first_block;blk;blk=blk->next) {
        if (blk->type!=FZ_STEXT_BLOCK_TEXT) continue;
        for (auto ln=blk->u.t.first_line;ln;ln=ln->next) {
            if (!ln->first_char) continue;
            if (prev && !raw.empty()) {
                auto a=prev->bbox,b=ln->bbox;
                float h=std::max(1.f,a.y1-a.y0);
                bool separate=b.y0-a.y1>h*.85 || b.y1<a.y0-h || b.x0>a.x1+h ||
                    (std::abs(b.y0-a.y0)>h*.5 && (b.y1-b.y0>h*1.35 || b.y1-b.y0<h*.72));
                // Drop a discretionary hyphen only at a natural wrapped line.
                if (!separate && last=='-' && raw.size()>1 && raw.back()=='-' &&
                    raw[raw.size()-2]>='a' && raw[raw.size()-2]<='z' &&
                    ln->first_char->c>='a' && ln->first_char->c<='z' && b.y0>a.y0+h*.45) {
                    raw.pop_back();
                    if (geometry) geometry->pop_back();
                }
                if (separate || (latin(last) && latin(ln->first_char->c))) {
                    raw+=separate?'\n':' ';
                    if (geometry) geometry->push_back({});
                }
            }
            if (layout && geometry && prev && !geometry->empty()) {
                const auto a=prev->bbox,b=ln->bbox;
                const float h=std::max(1.f,a.y1-a.y0);
                if (b.y0-a.y0>h*.55f && b.y0-a.y1<h*1.6f) {
                    int at=(int)geometry->size();
                    layout->starts.push_back(at);
                    if (prev->first_char->size>ln->first_char->size*1.09f ||
                        (prev->first_char->font!=ln->first_char->font && b.x0>a.x0+h*.7f))
                        layout->smaller.push_back(at);
                }
            }
            for (auto ch=ln->first_char;ch;ch=ch->next) {
                int cp=ch->c;
                if (cp<=0 || cp>0x10ffff || (cp>=0xd800 && cp<=0xdfff)) continue;
                last=cp;
                if (is_space_cp(cp)) {
                    if (raw.empty() || raw.back()==' ' || raw.back()=='\n') continue;
                    cp=' ';
                }
                raw+=pdf_utf8_cp(cp);
                if (geometry) {
                    auto q=fz_rect_from_quad(ch->quad);
                    std::array<double,4> box={clamp01(q.x0/pw),clamp01(q.y0/ph),clamp01(q.x1/pw),clamp01(q.y1/ph)};
                    geometry->push_back(box);
                    if (cp>0xffff) geometry->push_back(box);
                }
            }
            prev=ln;
        }
    }
    fz_drop_stext_page(impl->ctx,tp);
    return raw;
}
static bool sentence_stop(const std::wstring &s,int i) {
    wchar_t c=s[i];
    if (wcschr(L"。！？!?\n",c)) return true;
    if (c==L'…') return i+1==(int)s.size() || (i && s[i-1]==L'…');
    if (c!=L'.' && c!=L'．') return false;
    int n=(int)s.size(), j=i+1;
    if (j<n && s[j]<128 && iswalnum(s[j])) return false;
    while (j<n && s[j]==L' ') ++j;
    if (j==n || s[j]==L'\n') return true;
    if (i>0 && s[i-1]>=L'0' && s[i-1]<=L'9' && s[j]>=L'0' && s[j]<=L'9') return false;
    int a=i;
    while (a>0 && ((s[a-1]>=L'a' && s[a-1]<=L'z') || (s[a-1]>=L'A' && s[a-1]<=L'Z'))) --a;
    auto w=lower_wide(s.substr(a,i-a));
    return !((w.size()==1 && ((a>0 && s[a-1]==L'.') || (s[a]>=L'A' && s[a]<=L'Z' && s[j]>=L'A' && s[j]<=L'Z'))) ||
             w==L"dr" || w==L"mr" || w==L"mrs" || w==L"prof" ||
             w==L"fig" || w==L"vs" || w==L"no" || w==L"eq" || w==L"al");
}
void SearchPage::prepare(const std::string &raw) {
    text=to_wide(raw);
    key.clear(); source.clear(); ends.clear();
    search_key(text,key,&source);
    for (int i=0;i<(int)text.size();++i) {
        if ((ends.empty() || i>=ends.back()) && sentence_stop(text,i)) {
            int b=i+1;
            while (b<(int)text.size() && wcschr(L"。！？!?….”’」』）》】\"'",text[b])) ++b;
            if (ends.empty() || b>ends.back()) ends.push_back(b);
        }
    }
    if (ends.empty() || ends.back()!=(int)text.size()) ends.push_back((int)text.size());
}
std::vector<SearchSentence> SearchPage::find(const SearchTerms &terms,SearchScope scope,std::vector<int> *counts) const {
    if (counts) counts->clear();
    std::vector<SearchSentence> result;
    if (terms.empty() || (scope!=SearchScope::Any && !contains_terms(key,terms))) return result;
    if (counts) counts->resize(terms.size());
    struct Occurrence { int start,end,term; };
    std::vector<Occurrence> found;
    for (int k=0;k<(int)terms.size();++k) {
        const auto &t=terms[k];
        if (t.empty()) return {};
        for (size_t i=0;(i=key.find(t,i))!=std::wstring::npos;i+=t.size()) {
            int end=source[i+t.size()-1]+1;
            while (end<(int)text.size() && text[end]>=0x300 && text[end]<=0x36f) ++end;
            found.push_back({source[i],end,k});
            if (counts) ++(*counts)[k];
        }
    }
    if (terms.size()>1) std::sort(found.begin(),found.end(),[](auto a,auto b){return a.start<b.start;});
    std::vector<int> seen(terms.size(),-1);
    auto boundary=ends.begin();
    for (size_t i=0;i<found.size();) {
        while (*boundary<=found[i].start) ++boundary;
        int a=boundary==ends.begin()?0:boundary[-1];
        while (a<*boundary && is_space_cp(text[a])) ++a;
        SearchSentence row;
        row.begin=a;
        int distinct=0;
        do {
            auto m=found[i++];
            // Explicit punctuation in a single phrase may span a sentence end.
            while (*boundary<m.end) ++boundary;
            if (scope==SearchScope::Page && m.term<64) row.termMask|=1ULL<<m.term;
            if (seen[m.term]!=a) { ++distinct; seen[m.term]=a; }
            if (!row.marks.empty() && m.start<row.marks.back().second)
                row.marks.back().second=std::max(row.marks.back().second,m.end);
            else row.marks.push_back({m.start,m.end});
        } while (i<found.size() && found[i].start<*boundary);
        row.end=*boundary;
        while (row.end>a && is_space_cp(text[row.end-1])) --row.end;
        if (scope!=SearchScope::Sentence || distinct==(int)terms.size()) result.push_back(std::move(row));
    }
    return result;
}
std::string PdfDoc::page_text_norm(int page) { return pdf_norm_text(search_text(page)); }
std::vector<std::vector<std::array<double,4>>> PdfDoc::search_geometry(int page,const std::vector<SearchSentence> &sentences,bool individual,SearchLayout *layout,const std::wstring *expected) {
    std::vector<std::array<double,4>> glyphs;
    auto raw=search_text(page,&glyphs,layout);
    if (expected && to_wide(raw)!=*expected) {
        if (layout) *layout={};
        return {};
    }
    std::vector<std::vector<std::array<double,4>>> result;
    for (auto &s:sentences) {
        if (!individual) result.emplace_back();
        for (auto [a,b]:s.marks) {
            if (a<0 || b>(int)glyphs.size()) return {};
            std::vector<std::array<double,4>> part;
            for (int i=a;i<b;++i) if (glyphs[i][2]>glyphs[i][0]) part.push_back(glyphs[i]);
            auto boxes=pdf_line_boxes4(part);
            if (individual) result.emplace_back();
            result.back().insert(result.back().end(),boxes.begin(),boxes.end());
        }
    }
    return result;
}
std::vector<std::vector<std::array<double,4>>> PdfDoc::search_boxes(int page,const std::string &query) {
    auto terms=split_terms(to_wide(query),true);
    SearchPage p; p.prepare(search_text(page));
    return search_geometry(page,p.find(terms,SearchScope::Any),terms.size()==1);
}

bool PdfDoc::has_text_layer(int page) {
    if (page < 0 || page >= count()) return false;
    fz_stext_page *tp = impl->stext(page, false);
    bool has = false;
    for (fz_stext_block *blk = tp->first_block; blk && !has; blk = blk->next) {
        if (blk->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (fz_stext_line *ln = blk->u.t.first_line; ln && !has; ln = ln->next)
            for (fz_stext_char *ch = ln->first_char; ch; ch = ch->next)
                if (!is_space_cp(ch->c)) { has = true; break; }
    }
    fz_drop_stext_page(impl->ctx, tp);
    return has;
}

// ---------------- rendering ----------------
Raster PdfDoc::render_view(const std::vector<ViewBand> &bands, int viewW, int viewH, int pageWidthPx, int xoff,
                           bool low, const Raster *prior, long long dy, double viewY, double priorY, int previewWidth) {
    Raster out;
    if (!impl->doc || viewW < 1 || viewH < 1) return out;
    if (viewW > 16384 || viewH > 16384 || 1LL * viewW * viewH > 18000000)
        throw std::runtime_error("Unsupported viewport");
    out.w = low ? std::clamp(previewWidth, 1, viewW) : viewW;
    out.h = std::max(1, (int)std::lround((double)viewH * out.w / viewW));
    out.stride = (out.w * 3 + 3) & ~3;
    size_t bytes = (size_t)out.stride * out.h;
    out.px.assign(bytes, (uint8_t)38);
    // Copy the overlap even when entering or leaving the larger scrolling
    // buffer. The exposed pixels can be on either side of the previous view.
    int first = 0, last = 0;
    if (!low && prior && !prior->empty() && prior->w == out.w && prior->stride == out.stride &&
        dy > -out.h && dy < prior->h) {
        first = std::max(0,-(int)dy);
        int src = std::max(0,(int)dy);
        last = first + std::min(prior->h-src,out.h-first);
        memcpy(out.px.data()+(size_t)first*out.stride,prior->px.data()+(size_t)src*out.stride,
               (size_t)(last-first)*out.stride);
    }
    (void)viewY; (void)priorY;
    for (int part = 0; part < 2; ++part) {
        int top = part ? last : 0, bottom = part ? out.h : first;
        if (top >= bottom) continue;
        double scale = (double)out.w / viewW;
        int left = std::max(0, (int)std::lround(xoff * scale));
        int right = std::min(out.w, (int)std::lround((xoff + pageWidthPx) * scale));
        if (left < right) {
            for (auto &b : bands) {
                if (b.page < 0 || b.page >= count()) continue;
                int bt = std::max(top, (int)std::lround(b.top * scale));
                int bb = std::min(bottom, (int)std::lround((b.top + b.height) * scale));
                if (bt >= bb) continue;
                fz_display_list *dl = impl->display(b.page);
                double z = scale * pageWidthPx / impl->sizes[b.page].w;
                fz_matrix m = { (float)z, 0, 0, (float)z, (float)(xoff * scale - left), (float)(b.top * scale - bt) };
                int w = right - left, h = bb - bt;
                uint8_t *ptr = out.px.data() + (size_t)bt * out.stride + left * 3;
                for (int j = 0; j < h; ++j) memset(ptr + (size_t)j * out.stride, 255, (size_t)w * 3);
                fz_pixmap *pix = nullptr; fz_device *dev = nullptr;
                int err = 0; char msg[256] = {0};
                fz_var(pix); fz_var(dev);
                fz_try(impl->ctx) {
                    pix = fz_new_pixmap_with_data(impl->ctx, fz_device_bgr(impl->ctx), w, h, nullptr, 0, out.stride, ptr);
                    dev = fz_new_draw_device(impl->ctx, fz_matrix{1, 0, 0, 1, 0, 0}, pix);
                    fz_run_display_list(impl->ctx, dl, dev, m, fz_rect{0, 0, (float)w, (float)h}, nullptr);
                    fz_close_device(impl->ctx, dev);
                }
                fz_catch(impl->ctx) { err = fz_caught(impl->ctx); snprintf(msg, sizeof(msg), "%s", fz_caught_message(impl->ctx)); }
                if (dev) fz_drop_device(impl->ctx, dev);
                if (pix) fz_drop_pixmap(impl->ctx, pix);
                if (err) throw std::runtime_error(std::string("PDF 绘制失败: ") + msg);
            }
        }
    }
    return out;
}

Img PdfDoc::render_crop(int page, double x0, double y0, double x1, double y1, double outWidth) {
    if (page < 0 || page >= count()) throw std::runtime_error("页码超出范围");
    x0 = clamp01(x0); y0 = clamp01(y0); x1 = clamp01(x1); y1 = clamp01(y1);
    if (!(x1 > x0 && y1 > y0)) throw std::runtime_error("请选择有效区域");
    double pw = impl->sizes[page].w, ph = impl->sizes[page].h;
    double z = outWidth / pw;
    int w = std::max(1, (int)std::lround((x1 - x0) * pw * z));
    int h = std::max(1, (int)std::lround((y1 - y0) * ph * z));
    if ((long long)w * h > 16000000LL || w > 30000 || h > 30000) throw std::runtime_error("请缩小区域或降低缩放比例。");
    fz_display_list *dl = impl->display(page);
    fz_pixmap *pix = nullptr; fz_device *dev = nullptr;
    int err = 0; char msg[256] = {0};
    fz_var(pix); fz_var(dev);
    fz_try(impl->ctx) {
        pix = fz_new_pixmap_with_bbox(impl->ctx, fz_device_rgb(impl->ctx), fz_make_irect(0, 0, w, h), nullptr, 0);
        fz_clear_pixmap_with_value(impl->ctx, pix, 255);
        dev = fz_new_draw_device(impl->ctx, fz_matrix{1, 0, 0, 1, 0, 0}, pix);
        fz_matrix m = {(float)z, 0, 0, (float)z, (float)(-x0 * pw * z), (float)(-y0 * ph * z)};
        fz_run_display_list(impl->ctx, dl, dev, m, fz_rect{0, 0, (float)w, (float)h}, nullptr);
        fz_close_device(impl->ctx, dev);
    }
    fz_catch(impl->ctx) { err = fz_caught(impl->ctx); snprintf(msg, sizeof(msg), "%s", fz_caught_message(impl->ctx)); }
    if (dev) fz_drop_device(impl->ctx, dev);
    if (err || !pix) { if (pix) fz_drop_pixmap(impl->ctx, pix); throw std::runtime_error(std::string("PDF 绘制失败: ") + msg); }
    Img im;
    im.w = w; im.h = h;
    im.px.resize((size_t)w * h * 4);
    int stride = fz_pixmap_stride(impl->ctx, pix);
    int n = fz_pixmap_components(impl->ctx, pix);
    const unsigned char *samples = fz_pixmap_samples(impl->ctx, pix);
    for (int yy = 0; yy < h; ++yy) {
        const unsigned char *row = samples + (size_t)yy * stride;
        uint8_t *dst = im.px.data() + (size_t)yy * w * 4;
        for (int xx = 0; xx < w; ++xx) {
            if (n >= 3) { dst[xx * 4 + 0] = row[xx * n + 0]; dst[xx * 4 + 1] = row[xx * n + 1]; dst[xx * 4 + 2] = row[xx * n + 2]; }
            else { dst[xx * 4 + 0] = dst[xx * 4 + 1] = dst[xx * 4 + 2] = row[xx * n]; }
            dst[xx * 4 + 3] = (n >= 4) ? row[xx * n + 3] : 255;
        }
    }
    fz_drop_pixmap(impl->ctx, pix);
    return im;
}
Img PdfDoc::render_page_width(int page, int outWidth) { return render_crop(page, 0, 0, 1, 1, outWidth); }
Img PdfDoc::render_cover() {
    if (!count()) return {};
    double pw = impl->sizes[0].w, ph = impl->sizes[0].h;
    double scale = std::min(1440.0 / pw, 2304.0 / ph);
    return render_crop(0, 0, 0, 1, 1, pw * scale);
}
