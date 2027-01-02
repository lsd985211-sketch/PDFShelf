#include "ui.h"
#include "notes.h"
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include "pdf.h"

using Microsoft::WRL::ComPtr;

double ui_scale() {
    static double s = 0;
    if (s == 0) {
        UINT dpi = 96;
        typedef UINT(WINAPI *GetDpiForSystemFn)(void);
        static GetDpiForSystemFn fn = nullptr;
        static bool tried = false;
        if (!tried) { tried = true; HMODULE u = GetModuleHandleW(L"user32.dll"); if (u) fn = (GetDpiForSystemFn)GetProcAddress(u, "GetDpiForSystem"); }
        if (fn) dpi = fn();
        s = dpi / 96.0;
        if (s < 1) s = 1;
    }
    return s;
}
int uipx(int v) { return (int)std::lround(v * ui_scale()); }
void enable_dpi() {
    typedef BOOL(WINAPI *SetDpiAwarenessFn)(DPI_AWARENESS_CONTEXT);
    typedef BOOL(WINAPI *SetProcessDpiAwareFn)(void);
    HMODULE u = GetModuleHandleW(L"user32.dll");
    if (u) {
        auto fn = (SetDpiAwarenessFn)GetProcAddress(u, "SetProcessDpiAwarenessContext");
        if (fn && fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
        auto f2 = (SetProcessDpiAwareFn)GetProcAddress(u, "SetProcessDPIAware");
        if (f2) { f2(); return; }
    }
}
std::wstring u16(const std::string &s) { return to_wide(s); }
std::string u8(const std::wstring &s) { return to_utf8(s); }

HFONT ui_font(int pxLogical, bool bold, const wchar_t *family) {
    struct Key { std::wstring fam; int px; bool bold; };
    static std::map<std::wstring, HFONT> cache;
    int px = std::max(1, uipx(pxLogical));
    std::wstring key = std::wstring(family) + L"|" + std::to_wstring(px) + (bold ? L"|b" : L"|n");
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    HFONT f = CreateFontW(-px, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                          DEFAULT_PITCH | FF_DONTCARE, family);
    cache[key] = f;
    return f;
}
int text_width(HDC dc, HFONT f, const std::wstring &s) {
    HFONT old = (HFONT)SelectObject(dc, f);
    SIZE sz{}; GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &sz);
    SelectObject(dc, old);
    return sz.cx;
}
std::wstring fit_text(HDC dc, HFONT f, const std::wstring &s, int maxw, bool tail) {
    if (maxw <= 0 || text_width(dc, f, s) <= maxw) return s;
    size_t lo = 0, hi = s.size();
    while (hi - lo > 1) {
        size_t mid = (lo + hi) / 2;
        std::wstring cand = tail ? (L"…" + s.substr(s.size() - mid)) : (s.substr(0, mid) + L"…");
        if (text_width(dc, f, cand) <= maxw) lo = mid; else hi = mid;
    }
    if (tail && lo) return L"…" + s.substr(s.size() - lo);
    return s.substr(0, lo) + L"…";
}

HBRUSH brush_for(COLORREF c) {
    static std::map<COLORREF, HBRUSH> cache;
    auto it = cache.find(c);
    if (it != cache.end()) return it->second;
    HBRUSH b = CreateSolidBrush(c);
    cache[c] = b;
    return b;
}
void fill_rect(HDC dc, RECT r, COLORREF c) { SetDCBrushColor(dc, c); FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH)); }
void frame_rect(HDC dc, RECT r, COLORREF c, int thick) {
    for (int k = 0; k < thick; ++k) {
        RECT t = r;
        InflateRect(&t, -k, -k);
        SetDCBrushColor(dc, c);
        FrameRect(dc, &t, (HBRUSH)GetStockObject(DC_BRUSH));
    }
}
void fill_round(HDC dc, RECT r, int radius, COLORREF c) {
    HRGN rgn = CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, radius, radius);
    HBRUSH b = CreateSolidBrush(c);
    FillRgn(dc, rgn, b);
    DeleteObject(b); DeleteObject(rgn);
}
void round_box(HDC dc, RECT r, int radius, COLORREF fill, COLORREF border, bool hasBorder) {
    HRGN rgn = CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, radius, radius);
    if (fill != CLR_INVALID) { HBRUSH b = CreateSolidBrush(fill); FillRgn(dc, rgn, b); DeleteObject(b); }
    if (hasBorder) { HBRUSH b = CreateSolidBrush(border); FrameRgn(dc, rgn, b, 1, 1); DeleteObject(b); }
    DeleteObject(rgn);
}
void draw_text(HDC dc, HFONT f, const std::wstring &s, RECT r, COLORREF c, UINT flags) {
    HFONT old = (HFONT)SelectObject(dc, f);
    int oldbk = SetBkMode(dc, TRANSPARENT);
    COLORREF oldc = SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, flags);
    SetTextColor(dc, oldc); SetBkMode(dc, oldbk); SelectObject(dc, old);
}
void draw_line(HDC dc, int x1, int y1, int x2, int y2, COLORREF c, int width) {
    HPEN p = CreatePen(PS_SOLID, width, c); HPEN op = (HPEN)SelectObject(dc, p);
    MoveToEx(dc, x1, y1, nullptr); LineTo(dc, x2, y2);
    SelectObject(dc, op); DeleteObject(p);
}
void fill_ellipse(HDC dc, RECT r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c); HBRUSH ob = (HBRUSH)SelectObject(dc, b); HPEN op = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, r.left, r.top, r.right, r.bottom);
    SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(b);
}
void draw_ellipse(HDC dc, RECT r, COLORREF c, int width) {
    HPEN p = CreatePen(PS_SOLID, width, c); HPEN op = (HPEN)SelectObject(dc, p); HBRUSH ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
    Ellipse(dc, r.left, r.top, r.right, r.bottom);
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(p);
}
void draw_image(HDC dc, const Img &im, RECT dst, bool alphaBlend) {
    if (im.empty()) return;
    int dw = dst.right - dst.left, dh = dst.bottom - dst.top;
    if (dw <= 0 || dh <= 0) return;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = 40; bmi.bmiHeader.biWidth = im.w; bmi.bmiHeader.biHeight = -im.h;
    bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
    if (!alphaBlend) {
        std::vector<uint8_t> buf((size_t)im.w * im.h * 4);
        for (size_t i = 0; i < (size_t)im.w * im.h; ++i) {
            buf[i * 4 + 0] = im.px[i * 4 + 2]; buf[i * 4 + 1] = im.px[i * 4 + 1];
            buf[i * 4 + 2] = im.px[i * 4 + 0]; buf[i * 4 + 3] = 255;
        }
        StretchDIBits(dc, dst.left, dst.top, dw, dh, 0, 0, im.w, im.h, buf.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        return;
    }
    HDC mem = CreateCompatibleDC(dc);
    void *bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(mem); return; }
    HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
    uint8_t *b = (uint8_t *)bits;
    for (size_t i = 0; i < (size_t)im.w * im.h; ++i) {
        unsigned a = im.px[i * 4 + 3];
        b[i * 4 + 0] = (uint8_t)(im.px[i * 4 + 2] * a / 255);
        b[i * 4 + 1] = (uint8_t)(im.px[i * 4 + 1] * a / 255);
        b[i * 4 + 2] = (uint8_t)(im.px[i * 4 + 0] * a / 255);
        b[i * 4 + 3] = (uint8_t)a;
    }
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    AlphaBlend(dc, dst.left, dst.top, dw, dh, mem, 0, 0, im.w, im.h, bf);
    SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem);
}
std::wstring hexw(unsigned cp) { std::wstring w; if (cp <= 0xffff) w.push_back((wchar_t)cp); else { cp -= 0x10000; w.push_back((wchar_t)(0xd800 + (cp >> 10))); w.push_back((wchar_t)(0xdc00 + (cp & 0x3ff))); } return w; }

void BackBuffer::ensure(HDC refdc, int width, int height, bool writable) {
    if (width <= 0) width = 1;
    if (height <= 0) height = 1;
    if (dc && w == width && h == height) return;
    release();
    ref = refdc; w = width; h = height;
    dc = CreateCompatibleDC(nullptr);
    if (writable) {
        BITMAPINFO info{};
        auto &b=info.bmiHeader;
        b.biSize=sizeof(b); b.biWidth=w; b.biHeight=-h;
        b.biPlanes=1; b.biBitCount=32; b.biCompression=BI_RGB;
        bmp=CreateDIBSection(refdc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    }
    if (!bmp) { pixels=nullptr; bmp=CreateCompatibleBitmap(refdc,w,h); }
    old = (HBITMAP)SelectObject(dc, bmp);
    SelectClipRgn(dc, nullptr);
}
void BackBuffer::release() {
    if (dc) {
        if (old) SelectObject(dc, old);
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
    }
    pixels = nullptr; dc = nullptr; bmp = nullptr; old = nullptr; w = h = 0; ref = nullptr;
}

// ---------------- EditField ----------------
static std::map<HWND, EditField*> &edit_map() { static std::map<HWND, EditField*> m; return m; }
EditField *find_edit(HWND edit) {
    auto it = edit_map().find(edit);
    return it == edit_map().end() ? nullptr : it->second;
}
bool edit_ctlcolor(WPARAM w, LPARAM l, LRESULT &res) {
    EditField *ef = find_edit((HWND)l);
    if (!ef) return false;
    HDC dc = (HDC)w;
    SetTextColor(dc, ef->fg);
    SetBkColor(dc, ef->bg);
    res = (LRESULT)brush_for(ef->bg);
    return true;
}
void notify_edit_change(LPARAM edit) {
    EditField *ef = find_edit((HWND)edit);
    if (ef && ef->onChanged) ef->onChanged();
}
void EditField::create(HWND par, int cid, int pxl, bool multi, COLORREF background, COLORREF foreground) {
    if (hwnd) destroy();
    onChanged = {}; onCancel = {}; onEnter = {}; onFocusChanged = {}; onKeyExtra = {}; onPasteImage = {};
    focused = false;
    parent = par; id = cid; fontPx = pxl; multiline = multi; bg = background; fg = foreground;
    DWORD style = WS_CHILD | (multi ? (ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | WS_VSCROLL) : ES_AUTOHSCROLL);
    if (cid == 201 || cid == 202 || cid == 204) style |= ES_CENTER;
    hwnd = CreateWindowExW(0, L"EDIT", L"", style, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)cid, GetModuleHandleW(nullptr), nullptr);
    font = ui_font(pxl, false);
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)font, TRUE);
    edit_map()[hwnd] = this;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)this);
    oldproc = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)&EditField::subproc);
    if (multi) {
        int m = uipx(6);
        SendMessageW(hwnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(m, m));
    }
    ShowWindow(hwnd, SW_HIDE);
}
void EditField::destroy() {
    if (hwnd) {
        edit_map().erase(hwnd);
        DestroyWindow(hwnd);
        hwnd = nullptr;
    }
}
void EditField::place(int x, int y, int w, int h) {
    if (!hwnd) return;
    // A single-line Win32 EDIT draws against its top edge. Center its actual
    // font line inside the field, leaving the padded background to the parent.
    if (!multiline && font) {
        HDC dc = GetDC(hwnd);
        auto old = SelectObject(dc, font);
        TEXTMETRICW tm{};
        if (GetTextMetricsW(dc, &tm) && tm.tmHeight > 0 && tm.tmHeight < h) {
            y += (h - tm.tmHeight + 1) / 2;
            h = tm.tmHeight;
        }
        SelectObject(dc, old); ReleaseDC(hwnd, dc);
    }
    w = std::max(1, w); h = std::max(1, h);
    if (parent) {
        // Smooth scrolling re-lays out the toolbar every frame; moving a focused
        // edit (or re-showing it) restarts its caret blink. Skip unchanged geometry.
        RECT cur{}; POINT tl{};
        if (GetWindowRect(hwnd, &cur)) {
            tl.x = cur.left; tl.y = cur.top;
            ScreenToClient(parent, &tl);
            if (tl.x == x && tl.y == y && cur.right - cur.left == w && cur.bottom - cur.top == h) return;
        }
    }
    MoveWindow(hwnd, x, y, w, h, TRUE);
}
void EditField::show(bool v) {
    if (!hwnd || shown() == v) return;
    ShowWindow(hwnd, v ? SW_SHOW : SW_HIDE);
}
void EditField::setText(const std::wstring &s) {
    if (!hwnd || text() == s) return;
    SetWindowTextW(hwnd, s.c_str());
}
std::wstring EditField::text() const {
    if (!hwnd) return {};
    int n = GetWindowTextLengthW(hwnd);
    std::wstring s((size_t)n + 1, L'\0');
    n = GetWindowTextW(hwnd, &s[0], n + 1);
    s.resize(n);
    return s;
}
void EditField::focus() {
    if (!hwnd) return;
    show(true);
    SetFocus(hwnd);
}
void EditField::selectAll() { if (hwnd) SendMessageW(hwnd, EM_SETSEL, 0, -1); }
void EditField::setSelEnd() { if (hwnd) { int n = GetWindowTextLengthW(hwnd); SendMessageW(hwnd, EM_SETSEL, n, n); } }
void EditField::updateVisibility() {
    if (!hwnd) return;
    bool has = GetWindowTextLengthW(hwnd) > 0;
    bool want = focused || has || visibleIfEmpty;
    if ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VISIBLE) != 0) {
        if (!want) ShowWindow(hwnd, SW_HIDE);
    } else {
        if (want) ShowWindow(hwnd, SW_SHOW);
    }
}
// A plain Win32 EDIT disables Paste when the clipboard only contains an
// image. Only the note editor opts in. Inspect formats, never decode on menu open.
static constexpr const wchar_t *photoFormats[]={
    L"image/gif",L"GIF",L"image/webp",L"image/png",L"PNG",L"image/jpeg",L"JFIF"
};
static bool clipboard_has_photo() {
    if (IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_DIBV5) ||
        IsClipboardFormatAvailable(CF_HDROP)) return true;
    for (auto fmt:photoFormats)
        if (IsClipboardFormatAvailable(RegisterClipboardFormatW(fmt))) return true;
    return false;
}
static void photo_edit_menu(HWND edit,LPARAM where) {
    SetFocus(edit);
    POINT pt{(short)LOWORD(where),(short)HIWORD(where)};
    if (where==-1) {
        if (!GetCaretPos(&pt)) pt={0,0};
        pt.y+=uipx(20);
        ClientToScreen(edit,&pt);
    }
    DWORD start=0,end=0;
    SendMessageW(edit,EM_GETSEL,(WPARAM)&start,(LPARAM)&end);
    bool empty=start==end;
    std::vector<MenuItem> items={
        {WM_UNDO,L"撤销\tCtrl+Z",false,!SendMessageW(edit,EM_CANUNDO,0,0)},
        {0,L"",false,false,true},
        {WM_CUT,L"剪切\tCtrl+X",false,empty},
        {WM_COPY,L"复制\tCtrl+C",false,empty},
        {WM_PASTE,L"粘贴\tCtrl+V"},
        {WM_CLEAR,L"删除\tDel",false,empty},
        {0,L"",false,false,true},
        {EM_SETSEL,L"全选\tCtrl+A",false,GetWindowTextLengthW(edit)==0}
    };
    int cmd=popup_menu(GetParent(edit),pt.x,pt.y,items);
    if (!cmd || !IsWindow(edit)) return;
    if (cmd==EM_SETSEL) SendMessageW(edit,EM_SETSEL,0,-1);
    else SendMessageW(edit,cmd,0,0);
}
LRESULT CALLBACK EditField::subproc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    EditField *ef = (EditField*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!ef) return DefWindowProcW(h, msg, w, l);
    switch (msg) {
        case WM_CONTEXTMENU:
            if (ef->onPasteImage && clipboard_has_photo()) {
                photo_edit_menu(h,l); return 0;
            }
            break;
        case WM_PASTE:
            if (ef->onPasteImage && ef->onPasteImage()) return 0;
            break;
        case WM_KEYDOWN: {
            if (ef->onPasteImage && w==VK_INSERT && GetKeyState(VK_SHIFT)<0 && ef->onPasteImage()) return 0;
            if (ef->onKeyExtra && ef->onKeyExtra(w, l)) return 0;
            if (w == VK_RETURN) {
                if (!ef->multiline || (GetKeyState(VK_CONTROL) < 0)) {
                    if (ef->onEnter) { ef->onEnter(); return 0; }
                }
            } else if (w == VK_ESCAPE) {
                if (ef->onCancel) { ef->onCancel(); return 0; }
            }
            break;
        }
        case WM_CHAR: {
            // TranslateMessage posts Ctrl+V as WM_CHAR even when keydown was handled.
            if (w==22 && ef->onPasteImage && ef->onPasteImage()) return 0;
            // TranslateMessage may already have queued the character for a
            // handled shortcut. Do not feed it to the native edit a second time.
            if (w==27 || w=='\t' || ((w=='\r' || w=='\n') && (!ef->multiline || GetKeyState(VK_CONTROL)<0))) return 0;
            if (w==1) { SendMessageW(h,EM_SETSEL,0,-1); return 0; }
            if (w==26 && !SendMessageW(h,EM_CANUNDO,0,0)) return 0;
            if (w==8) {
                DWORD start=0,end=0;
                SendMessageW(h,EM_GETSEL,(WPARAM)&start,(LPARAM)&end);
                if (!start && !end) return 0;
            }
            if (w<32 && w!=3 && w!=8 && w!=10 && w!=13 && w!=22 && w!=24 && w!=26) return 0;
            if (ef->numericOnly && w >= 32 && (w < '0' || w > '9')) return 0;
            break;
        }
        case WM_SETFOCUS: {
            ef->focused = true;
            ef->updateVisibility();
            if (ef->onFocusChanged) ef->onFocusChanged();
            break;
        }
        case WM_KILLFOCUS: {
            ef->focused = false;
            ef->updateVisibility();
            if (ef->onFocusChanged) ef->onFocusChanged();
            break;
        }
        case WM_NCDESTROY: {
            LRESULT r = CallWindowProcW(ef->oldproc, h, msg, w, l);
            return r;
        }
    }
    return CallWindowProcW(ef->oldproc, h, msg, w, l);
}

// ---------------- menus / dialogs ----------------
// Keep native popup navigation, submenus and keyboard handling. Item data
// points into the caller's menu tree only for the synchronous TrackPopupMenu.
static LRESULT CALLBACK menu_proc(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (msg == WM_MEASUREITEM && w == 0 && l) {
        auto *m = reinterpret_cast<MEASUREITEMSTRUCT *>(l);
        if (m->CtlType == ODT_MENU && m->itemData) {
            const auto &it = *reinterpret_cast<const MenuItem *>(m->itemData);
            auto split = it.label.find(L'\t');
            HDC dc = GetDC(h);
            int width = text_width(dc,ui_font(16),it.label.substr(0,split)) + uipx(58);
            if (split != std::wstring::npos) width += uipx(26)+text_width(dc,ui_font(14),it.label.substr(split+1));
            ReleaseDC(h,dc);
            m->itemWidth = width;
            m->itemHeight = uipx(38);
            return TRUE;
        }
    }
    if (msg == WM_DRAWITEM && w == 0 && l) {
        auto *d = reinterpret_cast<DRAWITEMSTRUCT *>(l);
        if (d->CtlType == ODT_MENU && d->itemData) {
            const auto &it = *reinterpret_cast<const MenuItem *>(d->itemData);
            auto split = it.label.find(L'\t');
            bool hot = (d->itemState & ODS_SELECTED) != 0;
            auto fg = GetSysColor(it.disabled ? COLOR_GRAYTEXT : hot ? COLOR_HIGHLIGHTTEXT : COLOR_MENUTEXT);
            RECT r = d->rcItem;
            if (uiEye) {
                fill_rect(d->hDC,r,hot ? RGB(179,215,184) : RGB(223,239,219));
                fg = it.disabled ? RGB(99,119,105) : hot ? C_GREEN : C_INK;
            } else fill_rect(d->hDC,r,GetSysColor(hot ? COLOR_HIGHLIGHT : COLOR_MENU));
            if (it.checked) {
                int x = r.left + uipx(9), y = (r.top + r.bottom)/2;
                draw_line(d->hDC,x,y,x+uipx(4),y+uipx(4),fg,uipx(2));
                draw_line(d->hDC,x+uipx(4),y+uipx(4),x+uipx(12),y-uipx(5),fg,uipx(2));
            }
            r.left += uipx(30); r.right -= uipx(22);
            draw_text(d->hDC,ui_font(16),it.label.substr(0,split),r,fg);
            if (split != std::wstring::npos)
                draw_text(d->hDC,ui_font(14),it.label.substr(split+1),r,fg,DT_RIGHT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
            return TRUE;
        }
    }
    return DefSubclassProc(h,msg,w,l);
}

static HMENU build_menu(const std::vector<MenuItem> &items, bool custom) {
    HMENU m = CreatePopupMenu();
    if (custom && uiEye) {
        MENUINFO info{sizeof(info)};
        info.fMask = MIM_BACKGROUND;
        info.hbrBack = brush_for(RGB(223,239,219));
        SetMenuInfo(m,&info);
    }
    for (auto &it : items) {
        if (it.separator) { AppendMenuW(m,MF_SEPARATOR,0,nullptr); continue; }
        UINT flags = (it.checked ? MF_CHECKED : 0) | (it.disabled ? MF_GRAYED : 0);
        UINT_PTR id = it.id;
        if (!it.sub.empty()) { flags |= MF_POPUP; id = (UINT_PTR)build_menu(it.sub,custom); }
        if (!AppendMenuW(m,flags,id,it.label.c_str()) || !custom) continue;
        MENUITEMINFOW mi{sizeof(mi)};
        mi.fMask = MIIM_FTYPE | MIIM_DATA;
        mi.fType = MFT_OWNERDRAW;
        mi.dwItemData = reinterpret_cast<ULONG_PTR>(&it);
        SetMenuItemInfoW(m,GetMenuItemCount(m)-1,TRUE,&mi);
    }
    return m;
}
int popup_menu(HWND owner, int sx, int sy, const std::vector<MenuItem> &items) {
    bool custom = SetWindowSubclass(owner,menu_proc,1,0) != FALSE;
    HMENU m = build_menu(items,custom);
    int cmd = 0;
    if (m) {
        SetForegroundWindow(owner);
        cmd = TrackPopupMenuEx(m,TPM_RETURNCMD|TPM_LEFTALIGN|TPM_TOPALIGN|TPM_RIGHTBUTTON,sx,sy,owner,nullptr);
        PostMessageW(owner,WM_NULL,0,0);
        DestroyMenu(m); // recursively destroys all submenus
    }
    if (custom) RemoveWindowSubclass(owner,menu_proc,1);
    return cmd;
}

// Native dialog manager: modal focus, keyboard navigation and accessibility,
// without the alert sound that MessageBox associates with its icons.
namespace {
struct Notice {
    const std::wstring &text, &title;
    const wchar_t *yes=nullptr, *no=nullptr;
    bool cancel=false;
};
INT_PTR CALLBACK noticeProc(HWND dlg,UINT msg,WPARAM w,LPARAM l) {
    if (uiEye && (msg==WM_CTLCOLORDLG || msg==WM_CTLCOLORSTATIC || msg==WM_CTLCOLOREDIT)) {
        SetTextColor((HDC)w, C_INK);
        SetBkColor((HDC)w, RGB(223,239,219));
        return (INT_PTR)brush_for(RGB(223,239,219));
    }
    if (msg==WM_INITDIALOG) {
        const auto &n=*reinterpret_cast<const Notice*>(l);
        SetWindowTextW(dlg,n.title.c_str());
        HFONT font=ui_font(15);
        MONITORINFO m{sizeof(m)};
        GetMonitorInfoW(MonitorFromWindow(GetWindow(dlg,GW_OWNER),MONITOR_DEFAULTTONEAREST),&m);
        RECT area=m.rcWork, anchor=area;
        if (auto owner=GetWindow(dlg,GW_OWNER)) GetWindowRect(owner,&anchor);
        int pad=uipx(20), gap=uipx(10), bh=uipx(34);
        int width=std::min(uipx(460),int(area.right-area.left)-uipx(32));
        int textW=width-2*pad;
        HDC dc=GetDC(dlg);
        auto old=SelectObject(dc,font);
        RECT measured{0,0,textW,0};
        DrawTextW(dc,n.text.c_str(),-1,&measured,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
        SelectObject(dc,old); ReleaseDC(dlg,dc);
        bool longText=measured.bottom>uipx(160) || measured.right>textW;
        int textH=longText ? uipx(180) : std::max(uipx(32),int(measured.bottom)+uipx(6));
        int buttonY=pad+textH+uipx(14);
        RECT rc{0,0,width,buttonY+bh+pad};
        AdjustWindowRectEx(&rc,GetWindowLongW(dlg,GWL_STYLE),FALSE,GetWindowLongW(dlg,GWL_EXSTYLE));
        int ww=rc.right-rc.left,hh=rc.bottom-rc.top;
        int x=std::max<int>(area.left,std::min<int>(area.right-ww,(anchor.left+anchor.right-ww)/2));
        int y=std::max<int>(area.top,std::min<int>(area.bottom-hh,(anchor.top+anchor.bottom-hh)/2));
        SetWindowPos(dlg,nullptr,x,y,ww,hh,SWP_NOZORDER|SWP_NOACTIVATE);
        const DWORD visible=WS_CHILD|WS_VISIBLE;
        std::wstring body=n.text;
        if (longText) for (size_t i=0;i<body.size();++i)
            if (body[i]==L'\n' && (!i || body[i-1]!=L'\r')) body.insert(i++,1,L'\r');
        HWND text=CreateWindowExW(0,longText?L"EDIT":L"STATIC",body.c_str(),
            visible|(longText ? ES_READONLY|ES_MULTILINE|WS_VSCROLL|WS_TABSTOP : SS_NOPREFIX),
            pad,pad,textW,textH,dlg,(HMENU)101,GetModuleHandleW(nullptr),nullptr);
        SendMessageW(text,WM_SETFONT,(WPARAM)font,TRUE);
        int def=n.cancel ? IDCANCEL : n.no ? IDNO : IDOK;
        int right=width-pad;
        auto button=[&](int id,const wchar_t *caption) {
            int bw=std::min(uipx(112),(textW-2*gap)/3);
            HWND b=CreateWindowExW(0,L"BUTTON",caption,visible|WS_TABSTOP|(id==def ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON),
                    right-bw,buttonY,bw,bh,dlg,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
            SendMessageW(b,WM_SETFONT,(WPARAM)font,TRUE);
            right-=bw+gap;
        };
        if (n.cancel) button(IDCANCEL,L"继续阅读");
        if (n.no) button(IDNO,n.no);
        button(n.yes?IDYES:IDOK,n.yes?n.yes:L"知道了");
        SendMessageW(dlg,DM_SETDEFID,def,0);
        SetFocus(GetDlgItem(dlg,def));
        return FALSE;
    }
    if (msg==WM_CLOSE) { EndDialog(dlg,IDCANCEL); return TRUE; }
    if (msg==WM_COMMAND && HIWORD(w)==BN_CLICKED) {
        int id=LOWORD(w);
        if (id==IDCANCEL || ((id==IDOK || id==IDYES || id==IDNO) && GetDlgItem(dlg,id))) {
            EndDialog(dlg,id); return TRUE;
        }
    }
    return FALSE;
}
int notice(HWND owner,const Notice &data) {
    struct alignas(4) Template { DLGTEMPLATE dlg; WORD menu,cls,title; } t{};
    t.dlg.style=WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME;
    INT_PTR result=DialogBoxIndirectParamW(GetModuleHandleW(nullptr),&t.dlg,owner,noticeProc,(LPARAM)&data);
    if (result!=-1) return (int)result;
    // Never approve a destructive operation if dialog creation fails.
    MessageBoxW(owner,data.text.c_str(),data.title.c_str(),MB_OK|MB_ICONERROR);
    return IDCANCEL;
}
}
void msg_info(HWND h,const std::wstring &text,const std::wstring &title) { notice(h,{text,title}); }
void msg_warn(HWND h,const std::wstring &text,const std::wstring &title) { notice(h,{text,title}); }
void msg_error(HWND h,const std::wstring &text,const std::wstring &title) { notice(h,{text,title}); }
bool msg_yesno(HWND h,const std::wstring &text,const std::wstring &title,const wchar_t *yes,const wchar_t *no) {
    return notice(h,{text,title,yes,no})==IDYES;
}
int msg_yesnocancel(HWND h,const std::wstring &text,const std::wstring &title) {
    return notice(h,{text,title,L"保存当前位置",L"保留原位",true});
}

// Simple modal text prompt built from standard controls.
namespace {
// Re-enable the owner before destroying the active popup. Otherwise Windows
// can activate a different application before WM_NCDESTROY runs.
static void finish_prompt(HWND h) {
    HWND owner=GetWindow(h,GW_OWNER);
    bool active=GetActiveWindow()==h;
    if (owner) EnableWindow(owner,TRUE);
    if (active && owner) SetActiveWindow(owner);
    DestroyWindow(h);
    if (active && owner && GetActiveWindow()==owner) SetFocus(owner);
}
struct PromptState { std::wstring prompt, initial, result; bool ok = false; };
std::map<HWND, PromptState*> prompt_map;
LRESULT CALLBACK prompt_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto it = prompt_map.find(h);
    PromptState *ps = it == prompt_map.end() ? nullptr : it->second;
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW*)l;
            ps = (PromptState*)cs->lpCreateParams;
            prompt_map[h] = ps;
            CreateWindowExW(0, L"STATIC", ps->prompt.c_str(), WS_CHILD | WS_VISIBLE, 16, 14, 360, 22, h, nullptr, nullptr, nullptr);
            HWND ed = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", ps->initial.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 16, 44, 360, 26, h, (HMENU)100, nullptr, nullptr);
            SendMessageW(ed, WM_SETFONT, (WPARAM)ui_font(14), TRUE);
            CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE, 216, 86, 76, 28, h, (HMENU)IDCANCEL, nullptr, nullptr);
            CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 300, 86, 76, 28, h, (HMENU)IDOK, nullptr, nullptr);
            SendMessageW(h, DM_SETDEFID, IDOK, 0);
            SetFocus(ed);
            SendMessageW(ed, EM_SETSEL, 0, -1);
            return 0;
        }
        case WM_COMMAND: {
            if (LOWORD(w) == IDOK) {
                wchar_t buf[1024];
                GetDlgItemTextW(h, 100, buf, 1024);
                ps->result = buf; ps->ok = true;
                finish_prompt(h);
            } else if (LOWORD(w) == IDCANCEL) {
                finish_prompt(h);
            }
            return 0;
        }
        case WM_CLOSE: finish_prompt(h); return 0;
        case WM_NCDESTROY: prompt_map.erase(h); break;
    }
    return DefWindowProcW(h, msg, w, l);
}
}
std::wstring ask_text(HWND h, const std::wstring &title, const std::wstring &prompt, const std::wstring &initial) {
    static bool reg = false;
    if (!reg) {
        reg = true;
        WNDCLASSW wc{}; wc.lpfnWndProc = prompt_proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"PDFShelf.Prompt"; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        RegisterClassW(&wc);
    }
    PromptState ps; ps.prompt = prompt; ps.initial = initial;
    EnableWindow(h, FALSE);
    HWND w = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PDFShelf.Prompt", title.c_str(), WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                             CW_USEDEFAULT, CW_USEDEFAULT, 410, 160, h, nullptr, GetModuleHandleW(nullptr), &ps);
    if (!w) { EnableWindow(h, TRUE); return {}; }
    RECT pr{}; if (h) GetWindowRect(h, &pr);
    RECT wr{}; GetWindowRect(w, &wr);
    int x = h ? (pr.left + pr.right) / 2 - (wr.right - wr.left) / 2 : CW_USEDEFAULT;
    int y = h ? (pr.top + pr.bottom) / 2 - (wr.bottom - wr.top) / 2 : CW_USEDEFAULT;
    SetWindowPos(w, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    SetActiveWindow(w);
    SetFocus(GetDlgItem(w,100));
    MSG msg{};
    while (IsWindow(w)) {
        int status=GetMessageW(&msg,nullptr,0,0);
        if (status<=0) {
            if (IsWindow(w)) finish_prompt(w);
            if (!status) PostQuitMessage((int)msg.wParam);
            break;
        }
        if (!IsDialogMessageW(w, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    return ps.ok ? ps.result : std::wstring();
}

static bool parse_multi_open(HWND h, const wchar_t *filter, const fs::path &initialDir, bool multi, const wchar_t *title, std::vector<fs::path> &out) {
    std::vector<wchar_t> buf(32768, 0);
    std::wstring init = initialDir.empty() ? L"" : initialDir.wstring();
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = h; ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf.data(); ofn.nMaxFile = (DWORD)buf.size();
    ofn.lpstrInitialDir = initialDir.empty() ? nullptr : init.c_str();
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | (multi ? OFN_ALLOWMULTISELECT : 0);
    if (!GetOpenFileNameW(&ofn)) return false;
    out.clear();
    if (!multi) { out.emplace_back(buf.data()); return true; }
    std::wstring first = buf.data();
    const wchar_t *p = buf.data() + first.size() + 1;
    if (!*p) { out.emplace_back(first); return true; }
    while (*p) {
        std::wstring name = p;
        out.emplace_back(fs::path(first) / name);
        p += name.size() + 1;
    }
    return true;
}
std::vector<fs::path> dlg_open_files(HWND h, const wchar_t *filter, const fs::path &initialDir, bool multi, const wchar_t *title) {
    std::vector<fs::path> out;
    parse_multi_open(h, filter, initialDir, multi, title, out);
    return out;
}
std::optional<fs::path> dlg_save_file(HWND h, const wchar_t *filter, const std::wstring &defaultName, const fs::path &initialDir, const wchar_t *title, const wchar_t *defaultExt) {
    std::vector<wchar_t> buf(4096, 0);
    size_t n = std::min<size_t>(defaultName.size(), buf.size() - 1);
    memcpy(buf.data(), defaultName.c_str(), n * sizeof(wchar_t));
    std::wstring init = initialDir.empty() ? L"" : initialDir.wstring();
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = h; ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf.data(); ofn.nMaxFile = (DWORD)buf.size();
    ofn.lpstrInitialDir = initialDir.empty() ? nullptr : init.c_str();
    ofn.lpstrTitle = title;
    ofn.lpstrDefExt = defaultExt;
    ofn.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return std::nullopt;
    return fs::path(buf.data());
}
std::optional<fs::path> dlg_pick_folder(HWND h, const std::wstring &title, const fs::path &initial) {
    ComPtr<IFileOpenDialog> dlg;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0; dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dlg->SetTitle(title.c_str());
        if (!initial.empty()) {
            ComPtr<IShellItem> item;
            if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&item)))) dlg->SetFolder(item.Get());
        }
        if (FAILED(dlg->Show(h))) return std::nullopt;
        ComPtr<IShellItem> item;
        if (FAILED(dlg->GetResult(&item))) return std::nullopt;
        PWSTR p = nullptr;
        if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) || !p) return std::nullopt;
        fs::path out(p); CoTaskMemFree(p);
        return out;
    }
    return std::nullopt;
}

// ---------------- clipboard ----------------
bool clipboard_set_text(HWND owner, const std::wstring &s) {
    if (s.empty()) return false;
    size_t bytes=(s.size()+1)*sizeof(wchar_t);
    HGLOBAL block=GlobalAlloc(GMEM_MOVEABLE,bytes);
    if (!block) return false;
    void *p=GlobalLock(block);
    if (!p) { GlobalFree(block); return false; }
    memcpy(p,s.c_str(),bytes);
    GlobalUnlock(block);
    for (int attempt=0;attempt<6;++attempt) {
        if (!OpenClipboard(owner)) { sleep_ms(15); continue; }
        bool ok=EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,block);
        CloseClipboard();
        if (ok) return true;
        break;
    }
    GlobalFree(block);
    return false;
}
std::wstring clipboard_get_text(HWND owner) {
    std::wstring out;
    if (!OpenClipboard(owner)) return out;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t *p = (const wchar_t *)GlobalLock(h);
        if (p) { out = p; GlobalUnlock(h); }
    }
    CloseClipboard();
    return out;
}
bool clipboard_has_format(HWND owner, const wchar_t *fmt) {
    UINT f = RegisterClipboardFormatW(fmt);
    if (!OpenClipboard(owner)) return false;
    bool has = IsClipboardFormatAvailable(f) != 0;
    CloseClipboard();
    return has;
}
std::string clipboard_get_format(HWND owner, const wchar_t *fmt) {
    UINT f = RegisterClipboardFormatW(fmt);
    std::string out;
    if (!OpenClipboard(owner)) return out;
    HANDLE h = GetClipboardData(f);
    if (h) {
        SIZE_T n = GlobalSize(h);
        void *p = GlobalLock(h);
        if (p && n) out.assign((const char *)p, n);
        if (p) GlobalUnlock(h);
    }
    CloseClipboard();
    return out;
}
static HGLOBAL make_hglobal(const void *data, size_t n) {
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n ? n : 1);
    if (!h) return nullptr;
    void *p = GlobalLock(h);
    if (p && n) memcpy(p, data, n);
    if (p) GlobalUnlock(h);
    return h;
}
bool clipboard_set_png_and_dib(HWND owner, const std::string &png, const Img &rgba,
                               const std::wstring &customFmt, const std::string &customData,
                               const std::wstring &extraFmt, const std::string &extraData) {
    // 24-bit bottom-up DIB
    int w = rgba.w, h = rgba.h;
    if (w <= 0 || h <= 0) return false;
    int stride = ((w * 3 + 3) & ~3);
    size_t dibSize = 40 + (size_t)stride * h;
    std::string dib(dibSize, '\0');
    BITMAPINFOHEADER bi{};
    bi.biSize = 40; bi.biWidth = w; bi.biHeight = h; bi.biPlanes = 1; bi.biBitCount = 24; bi.biCompression = BI_RGB; bi.biSizeImage = (DWORD)(stride * h);
    memcpy(&dib[0], &bi, 40);
    for (int y = 0; y < h; ++y) {
        uint8_t *dst = (uint8_t *)&dib[40 + (size_t)(h - 1 - y) * stride];
        const uint8_t *src = &rgba.px[(size_t)y * w * 4];
        for (int x = 0; x < w; ++x) { dst[x * 3 + 0] = src[x * 4 + 2]; dst[x * 3 + 1] = src[x * 4 + 1]; dst[x * 3 + 2] = src[x * 4 + 0]; }
    }
    for (int attempt = 0; attempt < 6; ++attempt) {
        if (!OpenClipboard(owner)) { sleep_ms(30); continue; }
        EmptyClipboard();
        SetClipboardData(CF_DIB, make_hglobal(dib.data(), dib.size()));
        UINT pf = RegisterClipboardFormatW(L"PNG");
        SetClipboardData(pf, make_hglobal(png.data(), png.size()));
        if (!customFmt.empty()) {
            UINT cf = RegisterClipboardFormatW(customFmt.c_str());
            SetClipboardData(cf, make_hglobal(customData.data(), customData.size()));
        }
        if (!extraFmt.empty()) {
            UINT ef = RegisterClipboardFormatW(extraFmt.c_str());
            SetClipboardData(ef, make_hglobal(extraData.data(), extraData.size()));
        }
        bool ok = IsClipboardFormatAvailable(CF_DIB) != 0;
        CloseClipboard();
        return ok;
    }
    return false;
}
std::string photo_from_clipboard(HWND owner, std::string &ext, std::string &hash64, std::vector<std::pair<std::wstring, std::string>> &extra) {
    // 1) our compact tag PDFShelf.Photo.v1
    UINT marker = RegisterClipboardFormatW(L"PDFShelf.Photo.v1");
    if (IsClipboardFormatAvailable(marker) && OpenClipboard(owner)) {
        bool fgok = GetForegroundWindow() == owner || GetForegroundWindow() == GetParent(owner);
        std::string tag, raw;
        if (fgok) {
            HANDLE h = GetClipboardData(marker);
            if (h) {
                SIZE_T n = GlobalSize(h); void *p = GlobalLock(h);
                if (p && n && n<=128) tag.assign((const char *)p, n);
                if (p) GlobalUnlock(h);
            }
            if (tag.size() >= 37) {
                uint32_t size = (unsigned char)tag[0] | ((unsigned char)tag[1] << 8) | ((unsigned char)tag[2] << 16) | ((unsigned char)tag[3] << 24);
                std::string ex;
                for (size_t i = 36; i < tag.size() && i < 44 && tag[i]; ++i) ex.push_back(tag[i]);
                static const std::vector<std::string> exts = {"jpg", "png", "gif", "webp", "avif", "bmp", "ico", "tif"};
                bool validExt = std::find(exts.begin(), exts.end(), ex) != exts.end();
                if (validExt && size > 0 && size <= 12u * 1024 * 1024) {
                    std::string mime = ex == "jpg" ? "image/jpeg" : ex == "png" ? "image/png" : ex == "gif" ? "image/gif" :
                                       ex == "webp" ? "image/webp" : ex == "avif" ? "image/avif" : ex == "bmp" ? "image/bmp" :
                                       ex == "ico" ? "image/x-icon" : "image/tiff";
                    UINT mf = RegisterClipboardFormatW(to_wide(mime).c_str());
                    HANDLE mh = GetClipboardData(mf);
                    if (mh) {
                        SIZE_T mn = GlobalSize(mh); void *mp = GlobalLock(mh);
                        if (mp && mn >= size) raw.assign((const char *)mp, size);
                        if (mp) GlobalUnlock(mh);
                    }
                    if (raw.size() == size) {
                        std::string dig = sha256_hex(raw);
                        if (hex_encode(reinterpret_cast<const unsigned char *>(tag.data() + 4), 32) == dig) {
                            ext = ex; hash64 = dig;
                            CloseClipboard();
                            return raw;
                        }
                    }
                }
            }
        }
        CloseClipboard();
    }
    // Native formats precede the flattened PNG/DIB supplied by some senders.
    for (auto name : photoFormats) {
        UINT fmt=RegisterClipboardFormatW(name);
        if (!IsClipboardFormatAvailable(fmt) || !OpenClipboard(owner)) continue;
        std::string bytes;
        if (HANDLE h=GetClipboardData(fmt)) {
            SIZE_T n=GlobalSize(h);
            if (n && n<=12u*1024*1024) if (void *p=GlobalLock(h)) {
                bytes.assign((const char*)p,n); GlobalUnlock(h);
            }
        }
        CloseClipboard();
        if (!bytes.empty()) {
            PhotoFrames f;
            if (wic_decode_photo(bytes,f,nullptr,false)) { ext=f.ext; hash64=sha256_hex(bytes); return bytes; }
        }
    }
    // 3) CF_DIB -> PNG
    std::string dib;
    if (OpenClipboard(owner)) {
        UINT format=IsClipboardFormatAvailable(CF_DIBV5) ? CF_DIBV5 : CF_DIB;
        if (IsClipboardFormatAvailable(format)) {
            HANDLE h = GetClipboardData(format);
            if (h) { SIZE_T n = GlobalSize(h); void *p = GlobalLock(h); if (p && n && n<=PHOTO_MAX_PIXELS*4+4096) dib.assign((const char *)p, n); if (p) GlobalUnlock(h); }
        }
        CloseClipboard();
    }
    if (dib.size() >= 40) {
        BITMAPINFOHEADER *bi = (BITMAPINFOHEADER *)&dib[0];
        size_t off = bi->biSize;
        int w = bi->biWidth, h = bi->biHeight;
        if (h==INT_MIN) return {};
        bool topdown = h < 0; h = std::abs(h);
        if (w > 0 && w <= PHOTO_MAX_DIM && h > 0 && h <= PHOTO_MAX_DIM && 1LL*w*h<=PHOTO_MAX_PIXELS) {
            int bpp = bi->biBitCount;
            if ((off==40 || off==108 || off==124) && off<=dib.size() && (bpp==24 || bpp==32)
                && (bi->biCompression==BI_RGB || bi->biCompression==BI_BITFIELDS)) {
                bool alpha=false;
                if (bi->biCompression==BI_BITFIELDS) {
                    if (dib.size()<52) return {};
                    DWORD masks[4]={};
                    memcpy(masks,dib.data()+40,off>=108?16:12);
                    if (masks[0]!=0xff0000 || masks[1]!=0xff00 || masks[2]!=0xff) return {};
                    if (off==40) off+=12;
                    alpha=masks[3]==0xff000000;
                }
                off+=(size_t)bi->biClrUsed*4;
                int bytespp = bpp / 8;
                int srcstride = ((w * bytespp + 3) & ~3);
                if (off + (size_t)srcstride * h <= dib.size()) {
                    Img im; im.w = w; im.h = h; im.px.resize((size_t)w * h * 4);
                    for (int y = 0; y < h; ++y) {
                        int sy = topdown ? y : (h - 1 - y);
                        const uint8_t *src = (const uint8_t *)&dib[off + (size_t)sy * srcstride];
                        uint8_t *dst = &im.px[(size_t)y * w * 4];
                        for (int x = 0; x < w; ++x) {
                            dst[x * 4 + 0] = src[x * bytespp + 2]; dst[x * 4 + 1] = src[x * bytespp + 1]; dst[x * 4 + 2] = src[x * bytespp + 0];
                            dst[x * 4 + 3] = alpha && bpp == 32 ? src[x * 4 + 3] : 255;
                        }
                    }
                    std::string png;
                    if (wic_encode_png(im, png)) { ext = "png"; hash64 = sha256_hex(png); return png; }
                }
            }
        }
    }
    return {};
}

HICON load_icon_file(const wchar_t *file, int size) {
    return (HICON)LoadImageW(nullptr, file, IMAGE_ICON, size, size, LR_LOADFROMFILE);
}
void set_window_title(HWND h, const std::wstring &title) { SetWindowTextW(h, title.c_str()); }
void center_window(HWND h, int w, int hgt, bool parentCenter) {
    HWND parent = GetWindow(h, GW_OWNER);
    RECT ref;
    if (parentCenter && parent && IsWindow(parent)) GetWindowRect(parent, &ref);
    else { ref.left = 0; ref.top = 0; ref.right = GetSystemMetrics(SM_CXSCREEN); ref.bottom = GetSystemMetrics(SM_CYSCREEN); }
    int x = ref.left + ((ref.right - ref.left) - w) / 2;
    int y = ref.top + ((ref.bottom - ref.top) - hgt) / 2 - (parentCenter ? 0 : 32);
    SetWindowPos(h, nullptr, std::max(0, x), std::max(0, y), w, hgt, SWP_NOZORDER);
}
void set_timer_once(HWND h, UINT_PTR id, int ms) { SetTimer(h, id, (UINT)ms, nullptr); }
void kill_timer_id(HWND h, UINT_PTR id) { KillTimer(h, id); }
COLORREF note_color_ref(const std::string &name) {
    double rgb[3] = {1, 0, 0};
    note_color_rgb(name, rgb);
    return RGB((int)std::lround(rgb[0] * 255), (int)std::lround(rgb[1] * 255), (int)std::lround(rgb[2] * 255));
}
std::string color_hex(const std::string &name) {
    COLORREF c = note_color_ref(name);
    char buf[16]; snprintf(buf, sizeof(buf), "#%02x%02x%02x", GetRValue(c), GetGValue(c), GetBValue(c));
    return buf;
}
