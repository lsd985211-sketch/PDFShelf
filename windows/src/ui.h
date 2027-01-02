#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include <map>
#include <cstdint>
#include "util.h"
#include "img.h"

// The reader and shelf each own a UI thread. Paint native menus, edit fields
// and transient dialogs on that thread using the active window's palette.
inline thread_local bool uiEye = false;
inline thread_local COLORREF C_DARK=RGB(32,39,48), C_FIELD=RGB(19,24,30), C_FG=RGB(236,240,245),
    C_SUB=RGB(173,189,203), C_MINT=RGB(145,219,200), C_BORDER=RGB(67,77,88);
inline void set_paper_theme(bool eye) {
    uiEye = eye;
    C_DARK = eye ? RGB(35,63,53) : RGB(32,39,48);
    C_FIELD = eye ? RGB(22,46,39) : RGB(19,24,30);
    C_FG = eye ? RGB(228,242,220) : RGB(236,240,245);
    C_SUB = eye ? RGB(179,205,184) : RGB(173,189,203);
    C_MINT = eye ? RGB(160,231,178) : RGB(145,219,200);
    C_BORDER = eye ? RGB(74,105,87) : RGB(67,77,88);
}
constexpr COLORREF C_TEAL = RGB(19, 116, 104);
constexpr COLORREF C_LIGHT = RGB(238, 245, 244);
constexpr COLORREF C_PAPER = RGB(247, 248, 244);
constexpr COLORREF C_INK = RGB(22, 46, 43);
constexpr COLORREF C_GREEN = RGB(22, 89, 77);
constexpr COLORREF C_SUB2 = RGB(86, 107, 101);
constexpr COLORREF C_MINT2 = RGB(227, 239, 232);
constexpr COLORREF C_ACCENT = RGB(145, 219, 200);

// Custom controls use the same client coordinates as their click handlers.
// Leave child EDIT controls and nonclient resize/caption cursors to Windows.
inline int button_at(const std::vector<std::pair<RECT,int>> &buttons, POINT pt) {
    for (const auto &[r,id] : buttons) if (PtInRect(&r,pt)) return id;
    return 0;
}
template<class HitTest>
bool set_client_cursor(HWND h, WPARAM w, LPARAM l, HitTest hit) {
    if ((HWND)w != h || LOWORD(l) != HTCLIENT) return false;
    POINT pt{};
#ifdef PDFSHELF_TEST
    if (auto pos = GetPropW(h, L"PDFShelf.TestPointer")) {
        pt = {(short)LOWORD((INT_PTR)pos), (short)HIWORD((INT_PTR)pos)};
    } else
#endif
    if (!GetCursorPos(&pt) || !ScreenToClient(h,&pt)) return false;
    SetCursor(LoadCursorW(nullptr, hit(pt)));
    return true;
}
#ifdef PDFSHELF_TEST
// A private desktop has no physical pointer. Exercise WM_SETCURSOR there.
inline LRESULT probe_cursor(HWND h, LPARAM pos) {
    SetPropW(h,L"PDFShelf.TestPointer",(HANDLE)pos);
    LRESULT ok = SendMessageW(h,WM_SETCURSOR,(WPARAM)h,MAKELPARAM(HTCLIENT,WM_MOUSEMOVE));
    RemovePropW(h,L"PDFShelf.TestPointer");
    if (ok) for (auto id : {IDC_HAND,IDC_ARROW,IDC_CROSS,IDC_IBEAM,IDC_SIZEALL})
        if (GetCursor() == LoadCursorW(nullptr,id)) return (INT_PTR)id;
    return 0;
}
#endif

double ui_scale();
int uipx(int v);
HFONT ui_font(int pxLogical, bool bold = false, const wchar_t *family = L"Microsoft YaHei UI");
int text_width(HDC dc, HFONT f, const std::wstring &s);
std::wstring u16(const std::string &s);
std::string u8(const std::wstring &s);
std::wstring fit_text(HDC dc, HFONT f, const std::wstring &s, int maxw, bool tail = false);
void fill_rect(HDC dc, RECT r, COLORREF c);
void frame_rect(HDC dc, RECT r, COLORREF c, int thick = 1);
void fill_round(HDC dc, RECT r, int radius, COLORREF c);
void round_box(HDC dc, RECT r, int radius, COLORREF fill, COLORREF border, bool hasBorder = true);
void draw_text(HDC dc, HFONT f, const std::wstring &s, RECT r, COLORREF c, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
void draw_line(HDC dc, int x1, int y1, int x2, int y2, COLORREF c, int width = 1);
void fill_ellipse(HDC dc, RECT r, COLORREF c);
void draw_ellipse(HDC dc, RECT r, COLORREF c, int width = 1);
void draw_image(HDC dc, const Img &im, RECT dst, bool alphaBlend = false);
std::wstring hexw(unsigned cp);

struct BackBuffer {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HBITMAP old = nullptr;
    HDC ref = nullptr;
    int w = 0, h = 0;
    ~BackBuffer() { release(); }
    void *pixels = nullptr; // optional top-down BGRX buffer
    void ensure(HDC refdc, int width, int height, bool writable = false);
    void release();
};

struct EditField {
    HWND hwnd = nullptr;
    HWND parent = nullptr;
    WNDPROC oldproc = nullptr;
    int id = 0;
    int fontPx = 14;
    bool multiline = false;
    bool numericOnly = false;
    bool visibleIfEmpty = false;
    bool focused = false;
    std::wstring placeholder;
    COLORREF bg = C_FIELD, fg = C_FG;
    HFONT font = nullptr;
    std::function<void()> onChanged, onEnter, onCancel, onFocusChanged;
    std::function<bool()> onPasteImage;
    std::function<bool(WPARAM, LPARAM)> onKeyExtra;
    void create(HWND parent, int id, int pxLogical, bool multi, COLORREF bg, COLORREF fg);
    void destroy();
    void place(int x, int y, int w, int h);
    void show(bool v);
    bool shown() const { return hwnd && IsWindowVisible(hwnd); }
    void setText(const std::wstring &s);
    std::wstring text() const;
    void focus();
    void selectAll();
    void setSelEnd();
    void updateVisibility();
    static LRESULT CALLBACK subproc(HWND, UINT, WPARAM, LPARAM);
};
EditField *find_edit(HWND edit);
bool edit_ctlcolor(WPARAM w, LPARAM l, LRESULT &res);
void notify_edit_change(LPARAM edit);
HBRUSH brush_for(COLORREF c);

struct MenuItem {
    int id = 0;
    std::wstring label;
    bool checked = false;
    bool disabled = false;
    bool separator = false;
    std::vector<MenuItem> sub;
};
int popup_menu(HWND owner, int screen_x, int screen_y, const std::vector<MenuItem> &items);

void msg_info(HWND h, const std::wstring &text, const std::wstring &title = L"PDF 书架");
void msg_warn(HWND h, const std::wstring &text, const std::wstring &title = L"PDF 书架");
void msg_error(HWND h, const std::wstring &text, const std::wstring &title = L"PDF 书架");
bool msg_yesno(HWND h, const std::wstring &text, const std::wstring &title = L"PDF 书架", const wchar_t *yes=L"确定", const wchar_t *no=L"取消");
int msg_yesnocancel(HWND h, const std::wstring &text, const std::wstring &title = L"PDF 书架");
std::wstring ask_text(HWND h, const std::wstring &title, const std::wstring &prompt, const std::wstring &initial);

std::vector<fs::path> dlg_open_files(HWND h, const wchar_t *filter, const fs::path &initialDir = {}, bool multi = false,
                                     const wchar_t *title = nullptr);
std::optional<fs::path> dlg_save_file(HWND h, const wchar_t *filter, const std::wstring &defaultName,
                                      const fs::path &initialDir = {}, const wchar_t *title = nullptr,
                                      const wchar_t *defaultExt = nullptr);
std::optional<fs::path> dlg_pick_folder(HWND h, const std::wstring &title, const fs::path &initial = {});

bool clipboard_set_text(HWND owner, const std::wstring &s);
std::wstring clipboard_get_text(HWND owner);
bool clipboard_set_png_and_dib(HWND owner, const std::string &png, const Img &rgba,
                               const std::wstring &customFmt = L"", const std::string &customData = {},
                               const std::wstring &extraFmt = L"", const std::string &extraData = {});
bool clipboard_has_format(HWND owner, const wchar_t *fmt);
std::string clipboard_get_format(HWND owner, const wchar_t *fmt);
std::string photo_from_clipboard(HWND owner, std::string &ext, std::string &hash64, std::vector<std::pair<std::wstring, std::string>> &extra);

HICON load_icon_file(const wchar_t *file, int size = 0);
void enable_dpi();
std::wstring get_window_text_w(HWND h);
void set_window_title(HWND h, const std::wstring &title);
void center_window(HWND h, int w, int hgt, bool parentCenter = false);
void set_timer_once(HWND h, UINT_PTR id, int ms);
void kill_timer_id(HWND h, UINT_PTR id);

COLORREF note_color_ref(const std::string &name);
std::string color_hex(const std::string &name);
