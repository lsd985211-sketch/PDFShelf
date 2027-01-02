#pragma once
#include <string>
#include <span>
#include <vector>
#include <array>
#include <memory>
#include <filesystem>
#include "img.h"

struct PdfPageSize {
    double w = 0, h = 0;
    int rot = 0;
};

struct PdfChar {
    std::string ch;   // UTF-8 (after superscript/subscript replacement for line models)
    double x = 0, y = 0, r = 0, b = 0;
};

struct PdfLine {
    std::string text;
    std::vector<PdfChar> chars;
    double x = 0, y = 0, r = 0, b = 0;
    double size = 0;
    bool skip = false; // margin line
    int caption = 0; // page-local group, including continuation lines
    int table = 0; // nonzero page-local group, including its title
};

struct PdfImageBox { double a = 0, b = 0, x = 0, y = 0, sourcePixels = 0; };
struct PdfLink { double a = 0, b = 0, x = 0, y = 0; int page = -1; double yfrac = -1; std::string uri; };

struct PdfLayer {
    std::vector<PdfLine> lines;
    std::vector<PdfImageBox> images;
    std::vector<PdfLink> links;
};

struct PdfTocRow {
    int level = 1;
    std::string title;
    int page = 0;       // 1-based PDF page if destination resolves, else 0
    double pos = 0;     // 0-based page position (page-1 + fraction)
    bool hasPos = false;
};

struct ViewBand { int page = 0; int top = 0; int height = 0; };
struct Raster {
    int w = 0, h = 0, stride = 0, bpp = 24;
    std::vector<uint8_t> px; // BGR top-down, stride padded to 4
    bool empty() const { return w <= 0 || h <= 0 || px.empty(); }
};

enum class SearchScope { Any, Sentence, Page };
using SearchTerms = std::vector<std::wstring>;
SearchTerms split_terms(const std::wstring &query, bool body=false);
bool contains_terms(const std::wstring &lowerText, const SearchTerms &terms);
using TextSpan = std::pair<int,int>; // half-open UTF-16 range in the original page
struct SearchLayout {
    std::vector<int> starts, smaller; // UTF-16 offsets, never inserted in the index
};
struct SearchSentence {
    int begin=0, end=0;
    std::vector<TextSpan> marks;
    unsigned long long termMask=0; // page-card grouping only
};
struct SearchPage {
    std::wstring text, key;
    std::vector<int> source;
    std::vector<int> ends;
    void prepare(const std::string &raw);
    std::vector<SearchSentence> find(const SearchTerms &terms, SearchScope scope, std::vector<int> *counts=nullptr) const;
};

// Text search/selection helpers (also exposed for unit tests).
std::string pdf_norm_text(const std::string &text);      // NFKC + lower + no whitespace + minus sign
std::string pdf_keyword(const std::string &text);
std::vector<int> pdf_utf32(const std::string &utf8);
std::string pdf_utf8(const std::vector<int> &cps);
std::string pdf_utf8_cp(int cp);
// [x0,y0,x1,y1] boxes => line runs [x0,y0,x1,y1]
std::vector<std::array<double, 4>> pdf_line_boxes4(const std::vector<std::array<double, 4>> &boxes);
bool pdf_pick(const std::vector<PdfLine> &lines, double x, double y, bool strict, int &line_out, int &char_out);
struct PdfSelection {
    std::vector<std::pair<int, std::vector<std::array<double, 4>>>> parts; // page (1-based), boxes
    std::string quote;
};
PdfSelection pdf_select(const std::vector<std::span<const PdfLine>> &mono, std::pair<int, std::pair<int, int>> start,
                        std::pair<int, std::pair<int, int>> end, bool skipTables = false);
std::string pdf_normal_char(const std::string &c); // NFKC lower no whitespace

class PdfDoc {
public:
    PdfDoc();
    ~PdfDoc();
    PdfDoc(const PdfDoc &) = delete;
    PdfDoc &operator=(const PdfDoc &) = delete;
    void open(const std::filesystem::path &path, std::span<const PdfPageSize> knownSizes = {});
    void close();
    bool is_open() const;
    int count() const;
    const std::vector<PdfPageSize> &pages() const;

    PdfLayer layer(int page);                 // 0-based
    std::vector<PdfTocRow> outline();
    bool has_page_labels();
    std::string page_label_raw(int page);     // fz_page_label result ("" if none)
    std::vector<int> folio_numbers(int page); // numeric print page candidates near margins
    std::string page_text_norm(int page);
    std::string search_text(int page, std::vector<std::array<double,4>> *geometry=nullptr, SearchLayout *layout=nullptr);
    std::vector<std::vector<std::array<double,4>>> search_geometry(int page, const std::vector<SearchSentence> &sentences, bool individual, SearchLayout *layout=nullptr, const std::wstring *expected=nullptr);
    std::vector<std::vector<std::array<double, 4>>> search_boxes(int page, const std::string &query);
    bool has_text_layer(int page);

    Raster render_view(const std::vector<ViewBand> &bands, int viewW, int viewH, int pageWidthPx, int xoff,
                       bool low, const Raster *prior, long long dy, double viewY, double priorY, int previewWidth = 640);
    Img render_crop(int page, double x0, double y0, double x1, double y1, double outWidth);
    Img render_page_width(int page, int outWidth);
    Img render_cover();
    void shrink_store(int percent = 70);
    void empty_store();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

struct fz_context;
fz_context *new_pdf_context();
