#include "photo_viewer.h"
#include <windowsx.h>
#include <cstdint>
#include "img.h"
#include "util.h"
#include "ui.h"
#include <cmath>
#include <vector>
#include <map>
#include <algorithm>

struct PhotoViewer::Impl {
    HWND owner = nullptr;
    HWND hwnd = nullptr;
    PhotoFrames frames;
    std::string raw, ext;
    int index = 0;
    int photoIndex = 0, photoCount = 1;
    PhotoViewer::LoadPhoto loadPhoto;
    void changePhoto(int step);
    bool playing = true;
    int rotation = 0;
    bool fit = true;
    double scale = 1.0;
    double panx = 0, pany = 0;
    int W = 0, H = 0;
    BackBuffer bb;
    std::wstring title;
    std::function<void()> onClosed;
    std::map<int, Img> rotCache; // index -> rotated image
    int rotCached = 0, fittedRotation = -1;
    Img fitted;
    std::vector<std::pair<RECT, int>> buttons;
    bool full = false;
    RECT oldRect{};
    UINT_PTR animTimer = 1;
    int dragX = 0, dragY = 0;
    bool dragging = false;
    double startPanX = 0, startPanY = 0;
    const Img *img() {
        if (frames.frames.empty()) return nullptr;
        if (index < 0) index = 0;
        if (index >= (int)frames.count()) index = 0;
        const Img *source;
        try { source=&frames.at(index); }
        catch (...) { playing=false; restartTimer(); return nullptr; }
        if (rotation == 0) return source;
        if (rotCached != rotation) { rotCache.clear(); rotCached = rotation; }
        auto it = rotCache.find(index);
        if (it == rotCache.end()) {
            rotCache.clear();
            Img im = img_rotate90(*source, rotation);
            it = rotCache.emplace(index, std::move(im)).first;
        }
        return &it->second;
    }
    double fitScale() {
        const Img *im = img(); if (!im || im->empty()) return 1;
        int bw = std::max(1, W - uipx(24)), bh = std::max(1, H - uipx(112));
        return std::min((double)bw / im->w, (double)bh / im->h);
    }
    void layoutButtons(HDC dc);
    void paint(HDC dc);
    void nextFrame();
    ULONGLONG due=0;
    void restartTimer(bool follow=false);
    void copyImage();
    std::wstring status;
    void notify(std::wstring text) {
        status=std::move(text);
        SetTimer(hwnd,2,2400,nullptr);
        InvalidateRect(hwnd,nullptr,FALSE);
    }
    void saveAs(bool original=false);
};

static const wchar_t *PV_CLASS = L"PDFShelf.PhotoViewer";
static LRESULT CALLBACK pv_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        auto *cs = (CREATESTRUCTW *)l;
        PhotoViewer *pv = (PhotoViewer *)cs->lpCreateParams;
        pv->hwnd = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)pv);
        return DefWindowProcW(h, msg, w, l);
    }
    PhotoViewer *pv = (PhotoViewer *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!pv) return DefWindowProcW(h, msg, w, l);
    return pv->handle(msg, w, l);
}

PhotoViewer *PhotoViewer::open(HWND owner, const std::string &raw, const std::string &ext, const std::wstring &title, std::function<void()> onClosed) {
    PhotoFrames pf;
    std::string err;
    if (!wic_decode_photo(raw, pf, &err, true) || !img_photo_compatible(pf, &err)) {
        if (owner) msg_error(owner, L"无法打开配图\n" + u16(err.empty() ? "图片损坏或格式不受支持" : err));
        return nullptr;
    }
    return create(owner, std::move(pf), raw, ext, L"查看配图 · " + title, std::move(onClosed));
}

PhotoViewer *PhotoViewer::openIllustration(HWND owner, Img image, int page, std::function<void()> onClosed) {
    if (image.empty()) return nullptr;
    // Keep the rendered pixels. Encode only on copy/save, never on the opening path.
    PhotoFrames pf;
    pf.frames.push_back(std::move(image));
    pf.delays_ms.push_back(0);
    pf.ext = "png";
    pf.format = "PNG";
    return create(owner, std::move(pf), {}, "png", L"查看插图 · 第 " + std::to_wstring(page) + L" 页", std::move(onClosed));
}

PhotoViewer *PhotoViewer::create(HWND owner, PhotoFrames pf, const std::string &raw, const std::string &ext,
                                  const std::wstring &title, std::function<void()> onClosed) {
    auto *pv = new PhotoViewer();
    pv->impl = new Impl();
    pv->impl->owner = owner;
    pv->impl->frames = std::move(pf);
    pv->impl->raw = raw;
    pv->impl->ext = ext.empty() ? pv->impl->frames.ext : ext;
    pv->impl->title = title;
    pv->impl->onClosed = std::move(onClosed);
    static bool reg = false;
    if (!reg) {
        reg = true;
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS; wc.lpfnWndProc = pv_proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = PV_CLASS;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hbrBackground = nullptr;
        RegisterClassW(&wc);
    }
    MONITORINFO monitor{sizeof(MONITORINFO)};
    GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&monitor);
    RECT work=monitor.rcWork;
    int aw=work.right-work.left, ah=work.bottom-work.top;
    int ww=std::min(uipx(1040),aw-uipx(44)), wh=std::min(uipx(800),ah-uipx(44));
    int x=work.left+(aw-ww)/2, y=work.top+(ah-wh)/2;
    HWND created = CreateWindowExW(0, PV_CLASS, title.c_str(), WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
                    x, y, ww, wh, owner, nullptr, GetModuleHandleW(nullptr), pv);
    if (!created) { delete pv; return nullptr; }
    pv->impl->hwnd = pv->hwnd;
    pv->impl->restartTimer();
    return pv;
}
PhotoViewer::~PhotoViewer() { delete impl; impl = nullptr; }

void PhotoViewer::gallery(int pos,int count,LoadPhoto load) {
    if (count<2 || pos<0 || pos>=count) return;
    impl->photoIndex=pos; impl->photoCount=count; impl->loadPhoto=std::move(load);
    InvalidateRect(hwnd,nullptr,FALSE);
}
void PhotoViewer::Impl::changePhoto(int step) {
    if (!loadPhoto) return;
    int next=(photoIndex+photoCount+step)%photoCount;
    try {
        std::string bytes=loadPhoto(next);
        PhotoFrames other;
        if (!wic_decode_photo(bytes,other,nullptr,true) || !img_photo_compatible(other))
            throw std::runtime_error("image");
        raw=std::move(bytes); frames=std::move(other); ext=frames.ext;
        rotCache.clear(); fitted={}; fittedRotation=-1;
        status.clear(); index=rotation=0; panx=pany=0; playing=fit=true;
        photoIndex=next; restartTimer();
        InvalidateRect(hwnd,nullptr,FALSE);
    } catch (...) {
        msg_error(hwnd,L"无法读取这张配图，已保留当前图片。");
    }
}

void PhotoViewer::Impl::restartTimer(bool follow) {
    if (!hwnd) return;
    KillTimer(hwnd, animTimer);
    if (playing && !IsIconic(hwnd) && frames.count() > 1 && !frames.delays_ms.empty()) {
        int delay = std::max(20, frames.delays_ms[std::min<size_t>(index, frames.delays_ms.size() - 1)]);
        ULONGLONG now=GetTickCount64();
        due=follow ? std::max(now+10,due+delay) : now+delay;
        SetTimer(hwnd, animTimer, (UINT)(due-now), nullptr);
    }
}
void PhotoViewer::Impl::nextFrame() {
    if (frames.frames.empty()) return;
    index = (index + 1) % (int)frames.count();
    restartTimer(true);
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
}
void PhotoViewer::Impl::layoutButtons(HDC dc) {
    buttons.clear();
    struct B { const wchar_t *t; int id; };
    std::vector<B> bs = {{L"−", 1}, {L"＋", 2}, {L"适合窗口", 3}, {L"100%", 4}, {L"旋转", 5}, {L"‹ 上一帧", 6}, {L"播放/暂停", 7}, {L"下一帧 ›", 8}, {L"复制", 9}, {L"另存为", 10}, {L"关闭", 11}};
    if (frames.count()==1) bs.erase(bs.begin()+5,bs.begin()+8);
    if (photoCount>1) {
        bs.insert(bs.begin()+5,{{L"上一张",12},{L"下一张",13}});
    }
    HFONT f = ui_font(13);
    int total = 0; std::vector<int> ws;
    for (auto &b : bs) { int bw = text_width(dc, f, b.t) + uipx(16); ws.push_back(bw); total += bw + uipx(4); }
    if (total+uipx(16)>W) {
        for (int id : {6,8,1,2,4,9,10,5,7}) {
            if (total+uipx(16)<=W) break;
            for (size_t i=0;i<bs.size();++i) if (bs[i].id==id) {
                total-=ws[i]+uipx(4); ws.erase(ws.begin()+i); bs.erase(bs.begin()+i); break;
            }
        }
    }
    int x = std::max(uipx(8), (W - total) / 2), y = H - uipx(48);
    for (size_t i = 0; i < bs.size(); ++i) {
        buttons.push_back({{x, y, x + ws[i], y + uipx(32)}, bs[i].id});
        x += ws[i] + uipx(4);
    }
}
void PhotoViewer::Impl::paint(HDC dc) {
    fill_rect(dc, {0, 0, W, H}, RGB(18, 22, 27));
    const Img *im = img();
    const Img *original = im;
    if (im && !im->empty()) {
        double sc = fit ? fitScale() : scale;
        int dw = std::max(1, (int)std::lround(im->w * sc)), dh = std::max(1, (int)std::lround(im->h * sc));
        int dx = (W - dw) / 2 + (int)std::lround(panx), dy = (H - uipx(20) - dh) / 2 + (int)std::lround(pany);
        if (fit && sc<1 && frames.count()==1) {
            if (fittedRotation!=rotation || fitted.w!=dw || fitted.h!=dh) {
                try { fitted=img_resize(*im,dw,dh,false); fittedRotation=rotation; }
                catch (...) { fitted={}; }
            }
            if (!fitted.empty()) im=&fitted;
        }
        draw_image(dc, *im, {dx, dy, dx + dw, dy + dh}, true);
    } else {
        draw_text(dc, ui_font(14), L"图片加载失败", {0, 0, W, H}, C_FG, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    // top info
    double sc = fit ? fitScale() : scale;
    std::wstring info = photoCount>1 ? L"配图 " + std::to_wstring(photoIndex+1) + L" / " + std::to_wstring(photoCount) + L"    " : L"";
    if (original) info+=std::to_wstring(original->w)+L" × "+std::to_wstring(original->h)+L"    ";
    if (frames.count()>1) info+=L"第 " + std::to_wstring(index + 1) + L" / " + std::to_wstring(frames.count()) + L" 帧    ";
    info +=
        (fit ? (L"适应窗口 " + std::to_wstring((int)std::lround(sc * 100)) + L"%") : (std::to_wstring((int)std::lround(scale * 100)) + L"%")) +
        (rotation ? (L"    旋转 " + std::to_wstring(rotation * 90) + L"°") : L"") +
        (frames.count() > 1 ? (playing ? L"    播放中" : L"    已暂停") : L"");
    if (rotation) info+=L"    右键可另存原图";
    if (!status.empty()) info=status;
    fill_rect(dc, {0, 0, W, uipx(34)}, RGB(27, 33, 40));
    draw_text(dc, ui_font(13), info, {uipx(14), 0, W - uipx(14), uipx(34)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    // bottom bar
    fill_rect(dc, {0, H - uipx(54), W, H}, RGB(27, 33, 40));
    layoutButtons(dc);
    for (auto &b : buttons) {
        fill_round(dc, b.first, uipx(6), RGB(41, 50, 60));
        std::wstring t;
        switch (b.second) {
            case 1: t = L"−"; break; case 2: t = L"＋"; break; case 3: t = L"适合窗口"; break; case 4: t = L"100%"; break;
            case 5: t = L"旋转"; break; case 6: t = L"‹ 上一帧"; break; case 7: t = L"播放/暂停"; break; case 8: t = L"下一帧 ›"; break;
            case 12: t=L"上一张"; break; case 13: t=L"下一张"; break;
            case 9: t = L"复制"; break; case 10: t = L"另存为"; break; case 11: t = L"关闭"; break;
        }
        draw_text(dc, ui_font(13), t, b.first, C_FG, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
}
void PhotoViewer::Impl::copyImage() {
    if (frames.frames.empty()) return;
    const Img *im = img(); if (!im || im->empty()) return;
    std::string png;
    if (!wic_encode_png(*im, png)) { msg_error(hwnd, L"复制失败"); return; }
    if (raw.empty() || rotation) {
        if (!clipboard_set_png_and_dib(hwnd, png, *im)) msg_error(hwnd, L"复制失败");
        else notify(L"图片已复制");
        return;
    }
    std::string tag;
    uint32_t sz = (uint32_t)raw.size();
    tag.append((const char *)&sz, 4);
    auto dig = hex_decode(sha256_hex(raw));
    tag.append((const char *)dig.data(), 32);
    tag += ext;
    tag.push_back('\0');
    std::string mime = ext == "jpg" ? "image/jpeg" : ext == "png" ? "image/png" : ext == "gif" ? "image/gif" : ext == "webp" ? "image/webp" : ext == "avif" ? "image/avif" : ext == "bmp" ? "image/bmp" : ext == "ico" ? "image/x-icon" : "image/tiff";
    if (clipboard_set_png_and_dib(hwnd, png, *im, L"PDFShelf.Photo.v1", tag, u16(mime), raw)) notify(L"图片已复制");
    else msg_error(hwnd,L"复制失败");
}
void PhotoViewer::Impl::saveAs(bool original) {
    const bool illustration = raw.empty();
    if (illustration && frames.frames.empty()) return;
    const bool rotated=rotation!=0 && !original;
    const wchar_t *filter = original ? L"原格式\0*.*\0\0" :
        (rotated || illustration) ? L"PNG 图片\0*.png\0JPEG 图片\0*.jpg;*.jpeg\0\0" :
        L"原格式\0*.*\0PNG 图片\0*.png\0JPEG 图片\0*.jpg;*.jpeg\0\0";
    std::wstring name=illustration ? L"插图" : L"配图-"+std::to_wstring(photoIndex+1);
    name+=rotated ? L"-旋转.png" : L"."+u16(ext);
    const wchar_t *title=original ? L"另存原图" : rotated ? (frames.count()>1 ? L"另存旋转后的当前帧" : L"另存当前方向") :
        illustration ? L"另存插图" : L"另存配图";
    int savedFrame=index;
    std::wstring defaultExt=rotated ? L"png" : u16(ext);
    auto p=dlg_save_file(hwnd,filter,name,{},title,defaultExt.c_str());
    if (!p) return;
    if (p->extension().empty()) *p+=rotated ? L".png" : L"."+u16(ext);
    auto normalize=[](std::wstring e) {
        if (e==L".jpeg") return std::wstring(L".jpg");
        if (e==L".tiff") return std::wstring(L".tif");
        return e;
    };
    auto e=normalize(lower_wide(p->extension().wstring()));
    bool same=e==normalize(lower_wide(L"."+u16(ext)));
    if (original && !same) { msg_error(hwnd,L"请保留原图后缀 ."+u16(ext)); return; }
    if (file_exists(*p)) { msg_error(hwnd, L"文件已存在，请换一个文件名，以保留原文件"); return; }
    std::string data;
    if (!rotated && same) {
        if (illustration) {
            if (!wic_encode_png(frames.frames.front(), data)) { msg_error(hwnd, L"另存失败"); return; }
        } else data = raw;
    } else {
        std::swap(index,savedFrame);
        const Img *im = img();
        std::swap(index,savedFrame);
        if (!im) { msg_error(hwnd,L"无法读取当前帧"); return; }
        if (e == L".png") { if (!wic_encode_png(*im, data)) { msg_error(hwnd, L"另存失败"); return; } }
        else if (e == L".jpg") { if (!wic_encode_jpeg(*im, 92, data)) { msg_error(hwnd, L"另存失败"); return; } }
        else { msg_error(hwnd, L"该格式暂不支持转换，请选择 PNG 或 JPEG，或保留原格式。"); return; }
    }
    try { write_file(*p, data); notify(L"已保存 · "+p->filename().wstring()); }
    catch (const std::exception &ex) { msg_error(hwnd, u16(ex.what())); }
}

LRESULT PhotoViewer::handle(UINT msg, WPARAM w, LPARAM l) {
    if (!impl) return DefWindowProcW(hwnd, msg, w, l);
    Impl &m = *impl;
    switch (msg) {
#ifdef PDFSHELF_TEST
        case WM_APP + 92: return probe_cursor(hwnd,l);
#endif
        case WM_SETCURSOR:
            if (set_client_cursor(hwnd,w,l,[&](POINT pt) { return button_at(m.buttons,pt) ? IDC_HAND : IDC_ARROW; })) return TRUE;
            break;
        case WM_ERASEBKGND: return 1;
#ifdef PDFSHELF_TEST
        case WM_APP + 91:
            if (w==152) return m.img() ? MAKELONG(m.img()->w,m.img()->h) : 0;
            if (w==153) return !m.fit && (m.panx || m.pany);
            return w==151 ? m.index : m.photoIndex+1;
#endif
        case WM_GETMINMAXINFO: ((MINMAXINFO *)l)->ptMinTrackSize={uipx(400),uipx(280)}; return 0;
        case WM_SIZE: if (m.hwnd) m.restartTimer(); m.W = LOWORD(l); m.H = HIWORD(l); if (m.bb.dc) m.bb.release(); InvalidateRect(hwnd, nullptr, FALSE); return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
            m.bb.ensure(hdc, std::max(1, m.W), std::max(1, m.H));
            m.paint(m.bb.dc);
            BitBlt(hdc, 0, 0, m.W, m.H, m.bb.dc, 0, 0, SRCCOPY);
            EndPaint(hwnd, &ps); return 0;
        }
        case WM_CONTEXTMENU: {
            POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            if (pt.x==-1 && pt.y==-1) { pt={m.W/2,m.H/2}; ClientToScreen(hwnd,&pt); }
            int cmd=popup_menu(hwnd,pt.x,pt.y,{{1,L"复制图片"},{2,m.rotation ? L"另存当前方向…" : L"另存为…"},{3,L"另存原图…"}});
            if (cmd==1) m.copyImage();
            else if (cmd==2 || cmd==3) m.saveAs(cmd==3);
            return 0;
        }
        case WM_TIMER:
            if (w==2) { KillTimer(hwnd,2); m.status.clear(); InvalidateRect(hwnd,nullptr,FALSE); return 0; }
            if (w == m.animTimer) { if (m.playing && !IsIconic(hwnd)) m.nextFrame(); return 0; }
            break;
        case WM_LBUTTONDOWN: {
            int mx = GET_X_LPARAM(l), my = GET_Y_LPARAM(l);
            {
                switch (button_at(m.buttons,{mx,my})) {
                    case 1: { double cur = m.fit ? m.fitScale() : m.scale; m.fit = false; m.scale = std::max(0.05, cur / 1.15); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
                    case 2: { double cur = m.fit ? m.fitScale() : m.scale; m.fit = false; m.scale = std::min(8.0, cur * 1.15); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
                    case 3: m.fit = true; m.panx = m.pany = 0; InvalidateRect(hwnd, nullptr, FALSE); return 0;
                    case 4: { m.fit = false; m.scale = 1.0; m.panx = m.pany = 0; InvalidateRect(hwnd, nullptr, FALSE); return 0; }
                    case 5: m.rotation = (m.rotation + 1) % 4; m.panx = m.pany = 0; InvalidateRect(hwnd, nullptr, FALSE); return 0;
                    case 6: m.playing=false; if (m.index > 0) m.index--; else m.index = (int)m.frames.count() - 1; m.restartTimer(); InvalidateRect(hwnd, nullptr, FALSE); return 0;
                    case 7: m.playing = !m.playing; m.restartTimer(); InvalidateRect(hwnd, nullptr, FALSE); return 0;
                    case 8: m.playing=false; m.index = (m.index + 1) % (int)m.frames.count(); m.restartTimer(); InvalidateRect(hwnd, nullptr, FALSE); return 0;
                    case 12: m.changePhoto(-1); return 0;
                    case 13: m.changePhoto(1); return 0;
                    case 9: m.copyImage(); return 0;
                    case 10: m.saveAs(); return 0;
                    case 11: PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0;
                }
            }
            m.dragging = true; m.dragX = mx; m.dragY = my; m.startPanX = m.panx; m.startPanY = m.pany; SetCapture(hwnd);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (m.dragging) { m.panx = m.startPanX + (GET_X_LPARAM(l) - m.dragX); m.pany = m.startPanY + (GET_Y_LPARAM(l) - m.dragY); InvalidateRect(hwnd, nullptr, FALSE); }
            return 0;
        case WM_LBUTTONUP: if (m.dragging) { m.dragging = false; ReleaseCapture(); } return 0;
        case WM_LBUTTONDBLCLK: if (m.fit) { m.fit = false; m.scale = 1.0; } else { m.fit = true; m.panx = m.pany = 0; } InvalidateRect(hwnd, nullptr, FALSE); return 0;
        case WM_MOUSEWHEEL: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; ScreenToClient(hwnd, &pt);
            double cur = m.fit ? m.fitScale() : m.scale;
            double factor = GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1.12 : 1 / 1.12;
            double ns = std::max(0.05, std::min(8.0, cur * factor));
            double ratio=ns/cur;
            double offX=pt.x-m.W/2.0, offY=pt.y-(m.H-uipx(20))/2.0;
            m.panx=offX+(m.panx-offX)*ratio;
            m.pany=offY+(m.pany-offY)*ratio;
            m.fit = false; m.scale = ns; InvalidateRect(hwnd, nullptr, FALSE); return 0;
        }
        case WM_KEYDOWN: {
            switch (w) {
                case VK_ESCAPE: case 'Q': PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0;
                case VK_LEFT: if (m.photoCount>1) { m.changePhoto(-1); return 0; } m.playing=false; if (m.index > 0) m.index--; else m.index = (int)m.frames.count() - 1; m.restartTimer(); InvalidateRect(hwnd, nullptr, FALSE); return 0;
                case VK_RIGHT: if (m.photoCount>1) { m.changePhoto(1); return 0; } m.playing=false; m.index = (m.index + 1) % (int)m.frames.count(); m.restartTimer(); InvalidateRect(hwnd, nullptr, FALSE); return 0;
                case VK_SPACE: m.playing = !m.playing; m.restartTimer(); InvalidateRect(hwnd, nullptr, FALSE); return 0;
                case 'R': m.rotation = (m.rotation + 1) % 4; m.panx = m.pany = 0; InvalidateRect(hwnd, nullptr, FALSE); return 0;
                case 'F': case VK_F11: {
                    if (!m.full) { GetWindowRect(hwnd, &m.oldRect); LONG_PTR s = GetWindowLongPtrW(hwnd, GWL_STYLE); SetWindowLongPtrW(hwnd, GWL_STYLE, (s & ~WS_OVERLAPPEDWINDOW) | WS_POPUP | WS_VISIBLE);
                        SetWindowPos(hwnd, HWND_TOP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), SWP_FRAMECHANGED); }
                    else { SetWindowLongPtrW(hwnd, GWL_STYLE, (GetWindowLongPtrW(hwnd, GWL_STYLE) & ~WS_POPUP) | WS_OVERLAPPEDWINDOW | WS_VISIBLE); SetWindowPos(hwnd, HWND_TOP, m.oldRect.left, m.oldRect.top, m.oldRect.right - m.oldRect.left, m.oldRect.bottom - m.oldRect.top, SWP_FRAMECHANGED); }
                    m.full = !m.full; return 0;
                }
                case VK_OEM_PLUS: case VK_ADD: { double cur = m.fit ? m.fitScale() : m.scale; m.fit = false; m.scale = std::min(8.0, cur * 1.15); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
                case VK_OEM_MINUS: case VK_SUBTRACT: { double cur = m.fit ? m.fitScale() : m.scale; m.fit = false; m.scale = std::max(0.05, cur / 1.15); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
                case 'C': if (GetKeyState(VK_CONTROL) < 0) { m.copyImage(); return 0; } break;
                case 'S': if (GetKeyState(VK_CONTROL) < 0) { m.saveAs(GetKeyState(VK_SHIFT)<0); return 0; } break;
            }
            return 0;
        }
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
        case WM_NCDESTROY: {
            KillTimer(hwnd, m.animTimer);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            LRESULT result = DefWindowProcW(hwnd, msg, w, l);
            // Until CreateWindowExW succeeds, create() still owns this object.
            if (m.hwnd) {
                if (m.onClosed) m.onClosed();
                delete this;
            }
            return result;
        }
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
