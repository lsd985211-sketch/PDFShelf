// Included by reader.cpp. Annotation editor, photo integration, copying, export and context menus.

struct NoteDraft {
    bool starred=false;
    bool filled=false;
    std::string kind, color, note;
    std::vector<PhotoInput> photos;
    bool photosChanged = false;
};
struct NoteEditorParams {
    HWND owner = nullptr;
    bool isNew = true;
    std::string kind = "highlight", color = "gold", quote, note;
    bool starred=false;
    bool filled=false;
    bool areaOnly = false;
    std::vector<PhotoMeta> existing;
    fs::path dbPath;
    std::string noteId;
    std::function<bool(const NoteDraft &, std::string &err)> save;
};

struct EdPhoto {
    bool existing = false;
    std::string hash, ext, raw;
    int bytes = 0;
    Img thumb;
};

struct NoteEditorUI {
    HWND owner = nullptr, hwnd = nullptr;
    BackBuffer bb;
    int W = 0, H = 0;
    EditField input;
    NoteEditorParams params;
    std::vector<EdPhoto> photos;
    bool photosChanged = false;
    std::string kind, color;
    bool starred=false, filled=false, done=false, saved=false;
    std::wstring initialText;
    bool changed() const {
        if (kind!=params.kind || color!=params.color || starred!=params.starred || filled!=params.filled ||
            input.text()!=initialText || photos.size()!=params.existing.size()) return true;
        for (size_t i=0;i<photos.size();++i)
            if (photos[i].hash!=params.existing[i].hash) return true;
        return false;
    }
    std::wstring errorText;
    std::wstring quote;
    std::vector<std::pair<RECT, int>> hits; // ids: 1..4 colors, 10 highlight, 11 line, 20 add, 21..24 photo, 31..34 remove, 40 cancel, 41 save
    PhotoViewer *viewer = nullptr;
    static constexpr const wchar_t *CLS = L"PDFShelf.NoteEditor";

    ~NoteEditorUI() { input.destroy(); }

    static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_NCCREATE) {
            auto *cs = (CREATESTRUCTW *)l;
            auto *ui = (NoteEditorUI *)cs->lpCreateParams;
            ui->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)ui);
            return DefWindowProcW(h,msg,w,l);
        }
        NoteEditorUI *ui = (NoteEditorUI *)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (!ui) return DefWindowProcW(h, msg, w, l);
        switch (msg) {
#ifdef PDFSHELF_TEST
            case WM_APP + 92: return probe_cursor(h,l);
#endif
            case WM_SETCURSOR:
                if (set_client_cursor(h,w,l,[&](POINT pt) { return button_at(ui->hits,pt) ? IDC_HAND : IDC_ARROW; })) return TRUE;
                break;
            case WM_ERASEBKGND: return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps; HDC hdc = BeginPaint(h, &ps);
                ui->bb.ensure(hdc, std::max(1, ui->W), std::max(1, ui->H));
                ui->paint(ui->bb.dc);
                BitBlt(hdc, 0, 0, ui->W, ui->H, ui->bb.dc, 0, 0, SRCCOPY);
                EndPaint(h, &ps); return 0;
            }
            case WM_SIZE: ui->W = LOWORD(l); ui->H = HIWORD(l); if (ui->bb.dc) ui->bb.release(); ui->layout(); InvalidateRect(h, nullptr, FALSE); return 0;
            case WM_CTLCOLOREDIT: { LRESULT r; if (edit_ctlcolor(w, l, r)) return r; break; }
            case WM_COMMAND: if (HIWORD(w) == EN_CHANGE) { notify_edit_change(l); return 0; } break;
            case WM_LBUTTONDOWN: {
                int hit=button_at(ui->hits,{GET_X_LPARAM(l),GET_Y_LPARAM(l)});
                if ((hit>=1 && hit<=4) || (hit>=10 && hit<=14)) {
                    if (hit<=4) ui->color=hit==1 ? "gold" : hit==2 ? "mint" : hit==3 ? "sky" : "rose";
                    else if (hit<=11) ui->kind=hit==10 ? "highlight" : "line";
                    else if (hit==12) ui->starred=!ui->starred;
                    else ui->filled=hit==13;
                    ui->errorText.clear();
                    if (GetFocus()!=ui->input.hwnd) ui->input.focus();
                    InvalidateRect(h,nullptr,FALSE);
                }
                else if (hit == 20) { ui->addFiles(); ui->input.focus(); }
                else if (hit >= 21 && hit <= 24) { int i = hit - 21; if (i < (int)ui->photos.size()) ui->viewPhoto(i); }
                else if (hit >= 31 && hit <= 34) { int i = hit - 31; if (i < (int)ui->photos.size()) ui->removePhoto(i); }
                else if (hit == 40) ui->cancel();
                else if (hit == 41) ui->save();
                return 0;
            }
            case WM_KEYDOWN:
                if (w == VK_ESCAPE) { ui->cancel(); return 0; }
                if (w == VK_RETURN && (GetKeyState(VK_CONTROL) < 0)) { ui->save(); return 0; }
                if (w == 'V' && (GetKeyState(VK_CONTROL) < 0)) {
                    ui->input.focus(); SendMessageW(ui->input.hwnd,WM_PASTE,0,0); return 0;
                }
                return 0;
            case WM_PASTE:
                ui->input.focus(); SendMessageW(ui->input.hwnd,WM_PASTE,0,0); return 0;
            case WM_CLOSE: ui->cancel(); return 0;
            case WM_NCDESTROY: ui->done = true; return DefWindowProcW(h,msg,w,l);
        }
        return DefWindowProcW(h, msg, w, l);
    }

    bool open() {
        static bool reg = false;
        if (!reg) {
            reg = true;
            WNDCLASSW wc{};
            wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = CLS;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hbrBackground = nullptr;
            RegisterClassW(&wc);
        }
        starred=params.starred; filled=params.filled;
        quote = u16(params.quote);
        if (params.isNew) {
            kind = params.areaOnly ? "area" : params.kind;
            color = params.color.empty() ? "gold" : params.color;
        } else {
            kind = params.kind; color = params.color;
        }
        // load existing photo thumbnails
        for (auto &pm : params.existing) {
            EdPhoto ep; ep.existing = true; ep.hash = pm.hash; ep.ext = pm.ext; ep.bytes = pm.size;
            try {
                auto pr = NoteStore::photo_data(params.dbPath, params.noteId, pm.hash, true);
                wic_decode_preview(pr.second,uipx(64)-4,uipx(64)-4,ep.thumb);
            } catch (...) {}
            photos.push_back(std::move(ep));
        }
        int ww = uipx(456);
        int hh = uipx(params.quote.empty() ? 520 : 604);
        RECT orc{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        if (owner) GetWindowRect(owner, &orc);
        hh = std::min(hh, (int)(GetSystemMetrics(SM_CYSCREEN) - 60));
        int x = orc.left + ((orc.right - orc.left) - ww) / 2;
        int y = (int)orc.top + std::max(10, (int)((orc.bottom - orc.top) - hh) / 2);
        EnableWindow(owner, FALSE);
        hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, CLS, params.isNew ? L"添加批注" : L"编辑批注",
                               WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE | WS_CLIPCHILDREN, x, y, ww, hh, owner, nullptr, GetModuleHandleW(nullptr), this);
        if (!hwnd) { EnableWindow(owner, TRUE); return false; }
        RECT cr; GetClientRect(hwnd, &cr); W = cr.right; H = cr.bottom;
        input.create(hwnd, 501, 14, true, C_FIELD, C_FG);
        input.setText(u16(params.note));
        initialText=input.text();
        input.onChanged = [this]() { errorText.clear(); };
        input.onPasteImage = [this]() { return pastePhoto(); };
        input.onEnter = [this]() { save(); };
        input.onCancel = [this]() { cancel(); };
        input.onFocusChanged = [this]() { InvalidateRect(hwnd, nullptr, FALSE); };
        layout();
        if (!params.note.empty()) input.setSelEnd();
        input.focus();
        InvalidateRect(hwnd, nullptr, FALSE);
        MSG msg{};
        while (!done && IsWindow(hwnd) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (IsWindow(hwnd)) DestroyWindow(hwnd);
        if (viewer && viewer->hwnd) DestroyWindow(viewer->hwnd);
        EnableWindow(owner, TRUE);
        if (owner) SetForegroundWindow(owner);
        return saved;
    }

    int inputHeight() const {
        return std::clamp(H-uipx(quote.empty()?322:418),uipx(48),uipx(132));
    }
    void layout() {
        RECT cr; if (hwnd) GetClientRect(hwnd, &cr), W = cr.right, H = cr.bottom;
        int pad = uipx(18), y = uipx(14);
        int quoteH = quote.empty() ? 0 : uipx(92);
        y += uipx(30); // color row
        y += uipx(40); // style row
        y += quoteH ? quoteH + uipx(10) : uipx(6);
        y += uipx(22) * 2; // caption spacing and label
        int boxTop = y, boxH = inputHeight();
        if (input.hwnd) {
            input.visibleIfEmpty = true;
            input.place(pad + 6, boxTop + 5, W - pad * 2 - 12, boxH - 10);
            input.show(true);
        }
    }

    void paint(HDC dc) {
        fill_rect(dc, {0, 0, W, H}, C_DARK);
        hits.clear();
        int pad = uipx(18), y = uipx(14);
        HFONT f13 = ui_font(13), f14 = ui_font(14), f15b = ui_font(15, true), f12 = ui_font(12);
        // color row
        draw_text(dc, f13, L"颜色", {pad, y, pad + uipx(40), y + uipx(26)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        const char *colors[4] = {"gold", "mint", "sky", "rose"};
        for (int i = 0; i < 4; ++i) {
            RECT r = {pad + uipx(48) + i * uipx(38), y + uipx(2), pad + uipx(48) + i * uipx(38) + uipx(22), y + uipx(24)};
            fill_ellipse(dc, r, note_color_ref(colors[i]));
            if (color == colors[i]) { draw_ellipse(dc, {r.left - uipx(3), r.top - uipx(3), r.right + uipx(3), r.bottom + uipx(3)}, C_FG, uipx(2)); }
            hits.push_back({r, i + 1});
        }
        y += uipx(30);
        RECT star{W-pad-uipx(100),uipx(12),W-pad,uipx(42)};
        fill_round(dc,star,uipx(6),starred ? RGB(96,72,31) : C_FIELD);
        draw_text(dc,f14,starred ? L"★ 已加星" : L"☆ 加星",star,starred ? RGB(255,211,94) : C_FG,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        hits.push_back({star,12});
        // style row
        draw_text(dc, f13, L"样式", {pad, y, pad + uipx(40), y + uipx(28)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        bool high = params.areaOnly ? filled : kind=="highlight";
        RECT r1 = {pad + uipx(48), y, pad + uipx(130), y + uipx(28)};
        RECT r2 = {pad + uipx(138), y, pad + uipx(214), y + uipx(28)};
        fill_round(dc, r1, uipx(6), high ? C_MINT : C_FIELD);
        fill_round(dc, r2, uipx(6), high ? C_FIELD : C_MINT);
        draw_text(dc, f14, params.areaOnly ? L"区域高亮" : L"高亮", r1, high ? C_DARK : C_FG, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        draw_text(dc, f14, params.areaOnly ? L"仅边框" : L"下划线", r2, high ? C_FG : C_DARK, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        hits.push_back({r1, params.areaOnly ? 13 : 10});
        hits.push_back({r2, params.areaOnly ? 14 : 11});
        y += uipx(40);
        if (!quote.empty()) {
            RECT qb = {pad, y, W - pad, y + uipx(92)};
            round_box(dc, qb, uipx(6), C_FIELD, RGB(67, 77, 88));
            SaveDC(dc); IntersectClipRect(dc, qb.left + uipx(8), qb.top + uipx(4), qb.right - uipx(8), qb.bottom - uipx(4));
            auto ql = wrap_lines(dc, f13, quote, qb.right - qb.left - uipx(18));
            int yy = qb.top + uipx(6);
            for (int i = 0; i < (int)ql.size() && i < 4; ++i) {
                draw_text(dc, f13, ql[i], {qb.left + uipx(9), yy, qb.right - uipx(9), yy + uipx(20)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                yy += uipx(19);
            }
            RestoreDC(dc, -1);
            y += uipx(92) + uipx(10);
        } else {
            draw_text(dc, f13, L"区域批注会在页面框选位置上显示。", {pad, y, W - pad, y + uipx(24)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            y += uipx(6);
        }
        y += uipx(22);
        draw_text(dc, f13, L"批注", {pad, y, W - pad, y + uipx(22)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        y += uipx(22);
        int boxTop = y, boxH = inputHeight();
        round_box(dc, {pad, boxTop, W - pad, boxTop + boxH}, uipx(6), C_FIELD, RGB(67, 77, 88));
        if (!input.focused && input.text().empty()) {
            draw_text(dc, f14, L"写下批注… 右键或 Ctrl+V 粘贴图片", {pad + uipx(10), boxTop + uipx(6), W - pad - uipx(10), boxTop + uipx(32)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        y = boxTop + boxH + uipx(10);
        // photo tray
        draw_text(dc, f12, L"配图 · 最多 4 张，可在输入框右键粘贴", {pad, y, W - pad, y + uipx(20)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        y += uipx(24);
        int slot=uipx(64), gap=uipx(8);
        for (int i = 0; i < 4; ++i) {
            RECT sr = {pad + i * (slot + gap), y, pad + i * (slot + gap) + slot, y + slot};
            if (i < (int)photos.size()) {
                fill_round(dc, sr, uipx(4), RGB(239, 243, 245));
                if (!photos[i].thumb.empty()) {
                    const Img &th = photos[i].thumb;
                    int ix = sr.left + (slot - th.w) / 2, iy = sr.top + (slot - th.h) / 2;
                    draw_image(dc, th, {ix, iy, ix + th.w, iy + th.h},true);
                } else draw_text(dc, f12, L"查看原图", sr, C_DARK, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                RECT rm = {sr.right - uipx(19), sr.top + uipx(1), sr.right - uipx(1), sr.top + uipx(19)};
                fill_ellipse(dc, rm, RGB(120, 52, 44));
                draw_text(dc, f12, L"×", rm, RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                hits.push_back({rm, 31 + i}); hits.push_back({sr, 21 + i});
            } else if (i == (int)photos.size() && photos.size() < 4) {
                fill_round(dc, sr, uipx(4), RGB(37, 46, 56));
                frame_rect(dc, sr, RGB(86, 100, 112), 1);
                draw_text(dc, f12, L"＋ 添加图片", sr, C_MINT, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                hits.push_back({sr, 20});
            } else {
                fill_round(dc, sr, uipx(4), RGB(27, 34, 42));
            }
        }
        y += slot + uipx(10);
        if (!errorText.empty()) {
            draw_text(dc, f13, errorText, {pad, y, W - pad, y + uipx(22)}, RGB(255, 145, 130), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
        y += uipx(24);
        int bh = uipx(34);
        RECT cr = {W - pad - uipx(78), H - uipx(14) - bh, W - pad, H - uipx(14)};
        RECT cn = {cr.left - uipx(10) - uipx(78), cr.top, cr.left - uipx(10), cr.bottom};
        fill_round(dc, cn, uipx(6), RGB(52, 62, 73));
        fill_round(dc, cr, uipx(6), C_MINT);
        draw_text(dc, f15b, L"取消", cn, C_FG, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        draw_text(dc, f15b, L"保存", cr, C_DARK, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        hits.push_back({cn, 40}); hits.push_back({cr, 41});
    }

    void addPhotoItem(const PreparedPhoto &pp) {
        if (photos.size() >= 4) { errorText = L"最多添加 4 张图片"; InvalidateRect(hwnd, nullptr, FALSE); return; }
        for (auto &p : photos) if (p.hash == pp.hash) { errorText = L"这张图片已经在配图里了"; InvalidateRect(hwnd, nullptr, FALSE); return; }
        long long total = pp.size; for (auto &p : photos) total += p.existing ? p.bytes : p.raw.size();
        if (total > 12 * 1024 * 1024) { errorText = L"配图总大小不能超过 12MB"; InvalidateRect(hwnd, nullptr, FALSE); return; }
        EdPhoto ep; ep.existing = false; ep.hash = pp.hash; ep.ext = pp.ext; ep.raw = pp.raw;
        wic_decode_preview(pp.thumb,uipx(64)-4,uipx(64)-4,ep.thumb);
        photos.push_back(std::move(ep));
        photosChanged = true; errorText.clear();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void addFiles() {
        if (photos.size() >= 4) { errorText = L"最多添加 4 张图片"; InvalidateRect(hwnd, nullptr, FALSE); return; }
        auto files = dlg_open_files(hwnd, L"图片\0*.png;*.jpg;*.jpeg;*.gif;*.webp;*.avif;*.bmp;*.ico;*.tif;*.tiff\0所有文件\0*.*\0\0", {}, true, L"添加配图（最多 4 张）");
        addFiles(files);
    }
    void addFiles(const std::vector<fs::path> &files) {
        for (auto &f : files) {
            if (photos.size() >= 4) break;
            std::error_code ec;
            if (!file_exists(f) || fs::file_size(f,ec)>12u*1024*1024 || ec) {
                errorText=L"图片不可读或大于 12 MB"; continue;
            }
            std::string raw;
            if (!read_file(f, raw)) { errorText = L"无法读取图片"; continue; }
            PreparedPhoto pp; std::string err;
            if (!prepare_photo(raw, pp, &err, false)) { errorText = u16("未添加 " + utf8(f.filename()) + "：" + (err.empty() ? "图片格式不受支持" : err)); continue; }
            addPhotoItem(pp);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    bool pastePhoto() {
        if (IsClipboardFormatAvailable(CF_HDROP) && OpenClipboard(hwnd)) {
            std::vector<fs::path> files;
            HDROP drop=(HDROP)GetClipboardData(CF_HDROP);
            if (drop) {
                UINT n=DragQueryFileW(drop,0xffffffff,nullptr,0);
                for (UINT i=0;i<n && i<4;++i) {
                    wchar_t path[32768];
                    if (DragQueryFileW(drop,i,path,32768)) files.emplace_back(path);
                }
            }
            CloseClipboard();
            if (!files.empty()) {
                if (photos.size()>=4) { errorText=L"最多添加 4 张图片"; InvalidateRect(hwnd,nullptr,FALSE); }
                else addFiles(files);
                return true;
            }
        }
        std::string ext, hash;
        std::vector<std::pair<std::wstring, std::string>> extra;
        std::string raw = photo_from_clipboard(hwnd, ext, hash, extra);
        if (raw.empty()) {
            if (!IsClipboardFormatAvailable(CF_UNICODETEXT) &&
                (IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_DIBV5) ||
                 IsClipboardFormatAvailable(RegisterClipboardFormatW(L"PNG")))) {
                errorText=L"无法读取剪贴板图片，请重新复制或直接添加原文件";
                InvalidateRect(hwnd,nullptr,FALSE);
                return true;
            }
            return false;
        }
        PreparedPhoto pp; std::string err;
        if (photos.size() >= 4) errorText = L"最多添加 4 张图片";
        else if (!prepare_photo(raw, pp, &err, false)) errorText = u16("粘贴的图片无法使用：" + (err.empty() ? "格式不支持" : err));
        else addPhotoItem(pp);
        InvalidateRect(hwnd, nullptr, FALSE);
        return true;
    }
    void removePhoto(int i) {
        if (i < 0 || i >= (int)photos.size()) return;
        photos.erase(photos.begin() + i);
        photosChanged = true;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void viewPhoto(int i) {
        if (i < 0 || i >= (int)photos.size()) return;
        std::string raw = photos[i].raw, ext = photos[i].ext;
        if (raw.empty() && photos[i].existing) {
            try { auto pr = NoteStore::photo_data(params.dbPath, params.noteId, photos[i].hash, false); raw = pr.second; } catch (...) {}
        }
        if (raw.empty()) { errorText = L"无法读取这张配图"; InvalidateRect(hwnd, nullptr, FALSE); return; }
        viewer = PhotoViewer::open(hwnd, raw, ext, L"批注配图", [this]() {
            viewer = nullptr;
            if (hwnd) { EnableWindow(hwnd, TRUE); SetForegroundWindow(hwnd); input.focus(); }
        });
        if (viewer) {
            viewer->gallery(i,(int)photos.size(),[this](int j) {
                const auto &p=photos.at(j);
                return p.existing ? NoteStore::photo_data(params.dbPath,params.noteId,p.hash,false).second : p.raw;
            });
            EnableWindow(hwnd, FALSE);
        }
    }
    void cancel() {
        if (viewer) { SetForegroundWindow(viewer->hwnd); return; }
        if (changed() && !msg_yesno(hwnd,L"放弃这次修改？未保存的内容将丢失。",L"未保存的批注",L"放弃修改",L"继续编辑")) {
            input.focus(); return;
        }
        done = true;
        if (IsWindow(hwnd)) DestroyWindow(hwnd);
    }
    bool save() {
        if (viewer) return false;
        if (!params.isNew && !changed()) { done=true; DestroyWindow(hwnd); return true; }
        std::string note = str8(input.text());
        // keep text (including newlines) untouched
        NoteDraft d;
        d.filled=filled; d.starred=starred; d.kind = kind; d.color = color; d.note = note; d.photosChanged = photosChanged;
        for (auto &p : photos) {
            if (p.existing) { PhotoInput pi; pi.existing = true; pi.hash = p.hash; d.photos.push_back(pi); }
            else { PhotoInput pi; pi.raw = p.raw; d.photos.push_back(pi); }
        }
        std::string err;
        bool ok = false;
        try { ok = params.save(d, err); } catch (const std::exception &e) { err = e.what(); ok = false; }
        if (!ok) {
            errorText = u16(err.empty() ? "保存失败，请重试" : err);
            InvalidateRect(hwnd, nullptr, FALSE);
            return false;
        }
        saved = true; done = true;
        if (IsWindow(hwnd)) DestroyWindow(hwnd);
        return true;
    }
};

void ReaderWindow::editNoteDraft(const Note &n, bool isNew, const SelectionState &sel) {
    NoteEditorParams p;
    p.owner = hwnd;
    p.isNew = isNew;
    p.dbPath = store().path;
    if (isNew) {
        if (!sel.active || sel.parts.empty()) return;
        p.areaOnly = sel.kind == "area";
        p.filled = p.areaOnly && sel.areaFilled;
        p.kind = p.areaOnly ? "area" : (sel.kind == "line" ? "line" : "highlight");
        p.color = sel.color.empty() ? annotationColors.initial(p.areaOnly,p.areaOnly?"rose":"gold") : sel.color;
        p.quote = sel.quote;
        p.note = "";
    } else {
        p.filled=n.filled; p.starred=n.starred; p.kind = n.kind; p.color = n.color; p.quote = n.quote; p.note = n.note;
        p.areaOnly = n.kind == "area"; p.existing = n.photos; p.noteId = n.id;
    }
    p.save = [this, isNew, n, sel](const NoteDraft &d, std::string &err) -> bool {
        try {
            if (!file_stamp(pdf).same_revision(atOpen)) { err = "原书已变化，请重新打开"; return false; }
            NoteStore st = store();
            if (isNew) {
                NotePayload np;
                np.filled=d.filled; np.starred=d.starred; np.kind = d.kind; np.color = d.color; np.quote = sel.quote; np.note = d.note; np.prefix = ""; np.suffix = "";
                for (auto &part : sel.parts) np.parts.push_back({part.first, part.second});
                std::vector<PhotoInput> media;
                for (auto &pi : d.photos) if (!pi.existing && !pi.raw.empty()) media.push_back(pi);
                Note added = st.add_note(np, media, false);
                showInk=true;
                UndoEntry ue; ue.op = 1; ue.note = added; ue.rev = added.rev;
                undo.push_back(std::move(ue));
                while (undo.size() > 20) undo.erase(undo.begin());
                selection.active = false;
                seenNotes.insert(added.id);
                closeCards();
                invalidateNotes();
                if (annotationColors.remember(added.kind=="area",added.color))
                    say(L"批注已保存 · Ctrl+Z 撤销");
                else say(L"批注已保存，颜色偏好未能写入");
            } else {
                Note old = n;
                // Unchanged attachments remain in SQLite. Undo keeps only bytes
                // that the edit will actually remove, in original slot order.
                UndoEntry ue; ue.op = d.photosChanged ? 3 : 4; ue.note = old; ue.rev = n.rev;
                if (d.photosChanged) for (auto &pm : old.photos) {
                    bool kept=std::any_of(d.photos.begin(),d.photos.end(),[&](auto &p){return p.existing && p.hash==pm.hash;});
                    ue.raws.emplace_back(pm.hash,kept ? std::string() : st.photo_pair(old.id,pm.hash,false).second);
                }
                std::vector<PhotoInput> media;
                if (d.photosChanged) {
                    for (auto &pi : d.photos) media.push_back(pi);
                }
                Note res = st.edit_note(n.id, n.rev, d.kind, d.color, d.note, media, d.photosChanged,d.starred,d.filled);
                showInk=true;
                hiddenNotes.erase(res.id);
                ue.note.id = res.id; ue.rev = res.rev;
                undo.push_back(std::move(ue));
                while (undo.size() > 20) undo.erase(undo.begin());
                closeCards();
                invalidateNotes();
                say(L"批注已更新");
            }
            return true;
        } catch (const std::exception &e) {
            std::string msg = e.what();
            if (msg == "Conflict") err = "这条批注已被其他窗口或备份恢复改变，请关闭编辑框后重试";
            else if (msg == "image") err = "配图无法使用";
            else err = msg;
            return false;
        }
    };
    NoteEditorUI ui;
    ui.owner = hwnd;
    ui.params = p;
    ui.open();
    invalidate();
}

void ReaderWindow::notesMoreMenu(const Note &n, int sx, int sy) {
    std::vector<MenuItem> items;
    items.push_back({800, L"编辑批注"});
    items.push_back({806,n.starred ? L"取消重点" : L"★ 标为重点"});
    items.push_back({807,hiddenNotes.count(n.id) ? L"显示此条批注" : L"隐藏此条批注"});
    if (!n.quote.empty()) items.push_back({801, L"复制摘录"});
    if (!n.note.empty()) items.push_back({802, L"复制批注"});
    if (!n.url.empty()) { items.push_back({803, L"打开网址"}); items.push_back({804, L"复制网址"}); }
    items.push_back({0, L"", false, false, true});
    items.push_back({805, L"删除批注"});
    // The popup runs a nested message loop. Keep the displayed row by value.
    Note displayed = n;
    int cmd = popup_menu(hwnd, sx, sy, items);
    if (cmd==807) { toggleNoteVisibility(displayed.id); return; }
    if (cmd==806) { toggleStar(displayed); return; }
    if (cmd == 800 || cmd == 805) {
        try {
            // A list row has no geometry. Load the complete revision for undo
            // and reject stale UI before opening the editor or confirmation.
            Note full = store().read_one(displayed.id);
            if (full.rev != displayed.rev) throw std::runtime_error("Conflict");
            if (cmd == 800) editNoteDraft(full, false, SelectionState{});
            else deleteNote(full);
        } catch (const std::exception &e) {
            reloadVisibleNotes();
            if (std::string(e.what()) == "Conflict") say(L"批注已变更，列表已刷新，请重新选择。");
            else errorMsg(e);
        }
        return;
    }
    switch (cmd) {
        case 801: copyText(displayed.quote,L"摘录已复制"); break;
        case 802: copyText(displayed.note,L"批注已复制"); break;
        case 803: openUrl(displayed.url); break;
        case 804: copyText(displayed.url,L"网址已复制"); break;
    }
}

static std::string saveImgDialog(ReaderWindow *rw, const Img &img, const std::wstring &defaultName) {
    auto dest = dlg_save_file(rw->hwnd, L"PNG 图片\0*.png\0JPEG 图片\0*.jpg;*.jpeg\0\0", defaultName, {}, L"另存图片");
    if (!dest) return "";
    if (file_exists(*dest)) return "文件已存在，请换一个文件名，以保留原文件";
    std::wstring ext = lower_wide(dest->extension().wstring());
    std::string data;
    if (ext == L".jpg" || ext == L".jpeg") { if (!wic_encode_jpeg(img, 92, data)) return "导出失败"; }
    else { if (!wic_encode_png(img, data)) return "导出失败"; }
    try { write_file(*dest, data); } catch (const std::exception &e) { return e.what(); }
    return "已保存：" + utf8(*dest);
}

void ReaderWindow::copySelection(bool save) {
    if (!selection.active || selection.parts.empty()) return;
    if (selection.kind == "area") {
        struct AreaPiece { int page; std::array<double, 4> box; };
        std::vector<AreaPiece> pieces;
        for (auto &part : selection.parts) {
            if (part.second.empty()) continue;
            pieces.push_back({part.first - 1, part.second[0]});
        }
        if (pieces.empty()) return;
        int pw = pageWidth;
        auto imgPtr = std::make_shared<Img>();
        auto errPtr = std::make_shared<std::string>();
        HWND h = hwnd;
        runBg(1, [this, h, pieces, pw, imgPtr, errPtr, save](PdfDoc &doc) {
            try {
                // Stack every selected page slice top to bottom at the displayed page
                // scale (book_notes.py page_engine.crop), using full page width as the
                // render width so the crop is not shrunk by its own width fraction.
                std::vector<Img> parts;
                int outW = 0, outH = 0;
                for (auto &pc : pieces) {
                    Img im = doc.render_crop(pc.page, pc.box[0], pc.box[1], pc.box[2], pc.box[3], pw);
                    outW = std::max(outW, im.w);
                    outH += im.h;
                    if ((long long)outW * outH > 16000000LL || outW > 30000 || outH > 30000)
                        throw std::runtime_error("请缩小区域或降低缩放比例。");
                    parts.push_back(std::move(im));
                }
                Img out;
                out.w = outW; out.h = outH;
                out.px.assign((size_t)outW * outH * 4, 255);
                int yy = 0;
                for (auto &im : parts) {
                    for (int y = 0; y < im.h; ++y)
                        memcpy(&out.px[(size_t)(yy + y) * outW * 4], &im.px[(size_t)y * im.w * 4], (size_t)im.w * 4);
                    yy += im.h;
                }
                *imgPtr = std::move(out);
            } catch (const std::exception &e) { *errPtr = e.what(); }
            if (!alive->load()) return;
            auto fn = new std::function<void()>([this, imgPtr, errPtr, save]() {
                if (imgPtr->empty()) { say(errPtr->empty() ? L"图片渲染失败，请重试" : u16(*errPtr)); return; }
                if (save) {
                    std::string r = saveImgDialog(this, *imgPtr, L"区域批注.png");
                    if (!r.empty()) say(u16(r), 3200);
                } else {
                    std::string png;
                    if (wic_encode_png(*imgPtr, png) && clipboard_set_png_and_dib(hwnd, png, *imgPtr)) say(L"区域图片已复制");
                    else say(L"复制失败，请检查剪贴板权限");
                }
            });
            if (!PostMessageW(h, BM_BG_TASK, 0, (LPARAM)fn)) delete fn;
        });
        return;
    }
    if (save) { say(L"文字摘录请使用“复制”；“另存”只用于区域图片"); return; }
    if (selection.quote.empty()) { say(L"没有可复制的文字"); return; }
    copyText(selection.quote,L"已复制所选文字");
}

void ReaderWindow::searchSelection() {
    if (!selection.active || selection.kind=="area" || selection.quote.empty()) return;
    auto query=u16(selection.quote);
    for (auto &ch:query) if (ch==L'\r' || ch==L'\n' || ch==L'\t') ch=L' ';
    selection.active=false;
    selBarRect={}; selButtons.clear();
    openSearch();
    if (searchScope!=SearchScope::Any) {
        searchScope=SearchScope::Any;
        searchKey.clear();
    }
    keywordInput.setText(query);
    keywordInput.onChanged(); // identical text can skip EN_CHANGE
    showPanel(PanelKind::Results);
    keywordInput.focus();
    keywordInput.selectAll();
}

// Use page-relative coordinates at every zoom. The explicit context menu
// also accepts decorative fragments and large background images.
const PdfImageBox *ReaderWindow::illustrationAt(int p, double u, double v, bool direct) const {
    auto layer = layers.find(p);
    if (layer == layers.end()) return nullptr;
    const PdfImageBox *best = nullptr;
    double bestArea = 2.0;
    for (const auto &box : layer->second.images) {
        if (u < box.a || u > box.x || v < box.b || v > box.y) continue;
        double w = box.x - box.a, h = box.y - box.b, area = w*h;
        if (direct && (w < .04 || h < .025 || area < .003 || area >= .78 ||
                       (w > .93 && h > .72))) continue;
        if (area < bestArea) { best = &box; bestArea = area; }
    }
    return best;
}

void ReaderWindow::openIllustration(int p, PdfImageBox box) {
    cancelTimer(TM_TAP);
    cancelBarReveal();
    if (!openingIllustration.expired() || photoViewer) return;
    auto img = std::make_shared<Img>();
    openingIllustration = img;
    runBg(1, [this, h=hwnd, p, b=box, pw=pageWidth, img](PdfDoc &doc) {
        try {
            // Keep page transforms, clipping and labels, with enough pixels
            // for the source image even when the reader is zoomed out.
            auto size = doc.pages().at(p);
            double w = b.x-b.a, ht = (b.y-b.b)*size.h/size.w;
            double pixels = std::min(8000000.0, std::max(b.sourcePixels, w*ht*pw*pw));
            double width = std::min(std::sqrt(pixels/(w*ht)), 30000.0/std::max(w,ht));
            *img = doc.render_crop(p, b.a, b.b, b.x, b.y, width);
        } catch (...) {}
        if (!alive->load()) return;
        auto fn = new std::function<void()>([this, img, p]() {
            if (closed || hidden || switching || photoViewer || !IsWindowEnabled(hwnd)) return;
            if (img->empty()) { say(L"插图渲染失败，请重试"); return; }
            photoViewer = PhotoViewer::openIllustration(hwnd, std::move(*img), p+1, [this]() { viewerClosed(); });
            if (photoViewer) EnableWindow(hwnd, FALSE);
            else say(L"无法打开插图");
        });
        if (!PostMessageW(h, BM_BG_TASK, 0, (LPARAM)fn)) delete fn;
    });
}

void ReaderWindow::contextMenu(int mx, int my) {
    if (edges.empty()) return;
    if (panel != PanelKind::None && PtInRect(&panelRect, {mx, my})) {
        int top = panelRect.top + uipx(112);
        if (panel != PanelKind::Marks || my < top || my >= panelRect.bottom - uipx(48)) return;
        int i = (my - top + (int)panelScroll) / uipx(38);
        if (i < 0 || i >= (int)marksState.items.size()) return;
        auto bm = marksState.items[i];
        POINT pt{mx,my}; ClientToScreen(hwnd, &pt);
        int cmd = popup_menu(hwnd, pt.x, pt.y, {{1,L"重命名书签…"}, {2,L"删除书签…"}});
        if (!cmd) return;
        std::string name;
        if (cmd == 1) {
            name = trim_text(str8(ask_text(hwnd, L"重命名书签", L"书签名称", u16(bm.name))));
            if (name.empty() || name == bm.name) return;
        } else if (!msg_yesno(hwnd, L"删除书签“" + u16(bm.name) + L"”？")) return;
        try {
            change_mark(cmd == 1 ? MarkOp::Rename : MarkOp::Remove, bm.id, name, bm.p, bm.z, bm.u,
                        to_path(bm.path), bm.label, key, count, &bm);
            refreshMarks(); invalidate();
        } catch (const std::exception &e) { errorMsg(e); }
        return;
    }
    // A visible card (including a cycled one) owns its context menu.
    std::string hitNote;
    bool hitStar=false;
    for (auto it=cards.rbegin();it!=cards.rend();++it) {
        if (!PtInRect(&it->rect,{mx,my})) continue;
        hitNote=it->noteId; hitStar=it->full.starred;
        break;
    }
    const bool onCard = !hitNote.empty();
    closeCards();
    int p=index(y+my);
    auto onSelection=[&]() {
        if (!selection.active || selection.parts.empty()) return false;
        if (PtInRect(&selBarRect,{mx,my})) return true;
        int gap=uipx(6);
        if (std::abs(mx-selBarX)<=gap && std::abs(my-selBarY)<=gap) return true;
        for (auto &[pg,boxes]:selection.parts) if (pg==p+1)
            for (auto &b:boxes) if (mx>=x+b[0]*pageWidth-gap && mx<=x+b[2]*pageWidth+gap &&
                y+my>=edges[p]+b[1]*heights[p]-gap && y+my<=edges[p]+b[3]*heights[p]+gap) return true;
        return false;
    };
    if (hitNote.empty() && onSelection()) {
        bool area=selection.kind=="area";
        std::vector<MenuItem> selected;
        if (!area && !selection.quote.empty()) selected.push_back({701,L"搜索所选文字"});
        selected.push_back({700,area ? L"复制所选区域" : L"复制所选文字"});
        if (area) {
            selected.push_back({702,L"另存所选区域…"});
            selected.push_back({706,L"区域高亮",selection.isHighlight()});
            selected.push_back({707,L"仅边框",!selection.isHighlight()});
        }
        else {
            selected.push_back({703,L"高亮",selection.isHighlight()});
            selected.push_back({704,L"下划线",!selection.isHighlight()});
        }
        selected.push_back({708,L"仅标记"});
        selected.push_back({705,L"写批注…"});
        POINT pt{mx,my}; ClientToScreen(hwnd,&pt);
        switch (int cmd=popup_menu(hwnd,pt.x,pt.y,selected)) {
            case 700: copySelection(false); break;
            case 701: searchSelection(); break;
            case 702: copySelection(true); break;
            case 703: case 704: case 706: case 707:
                selection.chooseStyle(cmd==703 || cmd==706);
                invalidate();
                break;
            case 708: addSelectionNote(); break;
            case 705: { auto sel=selection; editNoteDraft(Note{},true,sel); break; }
        }
        return;
    }
    double uu = (mx - x) / (double)pageWidth, vv = (y + my - edges[p]) / (double)heights[p];
    if (hitNote.empty()) {
        if (auto id=starAt({mx,my})) { hitNote=*id; hitStar=true; }
        else if (auto n=noteAt({mx,my})) { hitNote=n->id; hitStar=n->starred; }
    }
    const auto *image = illustrationAt(p, uu, vv, false);
    const bool hasImg = image != nullptr;
    // A popup runs a nested message loop, so never carry a layer pointer across it.
    const PdfImageBox hitImg = image ? *image : PdfImageBox{};
    std::vector<MenuItem> items;
    std::optional<Note> clicked;
    if (!hitNote.empty()) {
        try { clicked=store().read_one(hitNote); }
        catch (const std::exception &e) { errorMsg(e); return; }
        items.push_back({710, L"编辑批注"});
        items.push_back({714,hitStar ? L"取消重点" : L"★ 标为重点"});
        if (!clicked->quote.empty()) items.push_back({711,L"复制摘录"});
        if (!clicked->note.empty()) items.push_back({715,L"复制批注"});
        items.push_back({712, L"隐藏此条批注"});
        items.push_back({713, L"删除批注"});
        items.push_back({0, L"", false, false, true});
    }
    if (hasImg && !onCard) {
        items.push_back({723, L"打开图片"});
        if (!hitNote.empty()) items.push_back({0, L"", false, false, true});
    }
    if (hasImg && hitNote.empty()) {
        items.push_back({720, L"复制插图"});
        items.push_back({721, L"另存插图…"});
        items.push_back({722, L"添加区域批注"});
        items.push_back({0, L"", false, false, true});
    }
    if (hitNote.empty()) {
        items.push_back({730, L"复制整页"});
        items.push_back({731, L"另存整页…"});
        items.push_back({0, L"", false, false, true});
    }
    items.push_back({740, L"框选区域"});
    items.push_back({741, L"添加书签"});
    items.push_back({742, L"适合整页"});
    POINT pt{mx, my}; ClientToScreen(hwnd, &pt);
    int cmd = popup_menu(hwnd, pt.x, pt.y, items);
    try {
        NoteStore st = store();
        if (cmd == 710) editNoteDraft(*clicked, false, SelectionState{});
        else if (cmd == 714) toggleStar(*clicked);
        else if (cmd == 711) copyText(clicked->quote,L"摘录已复制");
        else if (cmd == 715) copyText(clicked->note,L"批注已复制");
        else if (cmd == 712) toggleNoteVisibility(hitNote);
        else if (cmd == 713) deleteNote(*clicked);
        else if (cmd == 723 && hasImg) openIllustration(p, hitImg);
        else if (cmd == 720 || cmd == 721) {
            PdfImageBox b = hitImg;
            bool save = cmd == 721;
            int pw = pageWidth;
            auto imgPtr = std::make_shared<Img>();
            HWND h = hwnd;
            runBg(1, [this, h, p, b, pw, imgPtr, save](PdfDoc &doc) {
                try { *imgPtr = doc.render_crop(p, b.a, b.b, b.x, b.y, pw); } catch (...) {}
                if (!alive->load()) return;
                auto fn = new std::function<void()>([this, imgPtr, save]() {
                    if (imgPtr->empty()) { say(L"图片渲染失败，请重试"); return; }
                    if (save) { std::string r = saveImgDialog(this, *imgPtr, L"插图.png"); if (!r.empty()) say(u16(r), 3200); }
                    else {
                        std::string png;
                        if (wic_encode_png(*imgPtr, png) && clipboard_set_png_and_dib(hwnd, png, *imgPtr)) say(L"插图已复制");
                        else say(L"复制失败，请检查剪贴板权限");
                    }
                });
                if (!PostMessageW(h, BM_BG_TASK, 0, (LPARAM)fn)) delete fn;
            });
        } else if (cmd == 722) {
            selection.active = true; selection.kind = "area"; selection.areaFilled = true;
            selection.color = annotationColors.initial(true,"rose"); selection.quote.clear();
            selection.parts = {{p + 1, {{hitImg.a, hitImg.b, hitImg.x, hitImg.y}}}};
            selBarX = mx; selBarY = my;
            editNoteDraft(Note{}, true, selection);
        } else if (cmd == 730 || cmd == 731) {
            bool save = cmd == 731;
            auto imgPtr = std::make_shared<Img>();
            HWND h = hwnd;
            runBg(1, [this, h, p, imgPtr, save](PdfDoc &doc) {
                try { *imgPtr = doc.render_page_width(p, pageWidth); } catch (...) {}
                if (!alive->load()) return;
                auto fn = new std::function<void()>([this, imgPtr, save]() {
                    if (imgPtr->empty()) { say(L"页面渲染失败，请重试"); return; }
                    if (save) { std::string r = saveImgDialog(this, *imgPtr, L"第" + std::to_wstring(currentPage() + 1) + L"页.png"); if (!r.empty()) say(u16(r), 3200); }
                    else {
                        std::string png;
                        if (wic_encode_png(*imgPtr, png) && clipboard_set_png_and_dib(hwnd, png, *imgPtr)) say(L"整页已复制");
                        else say(L"复制失败，请检查剪贴板权限");
                    }
                });
                if (!PostMessageW(h, BM_BG_TASK, 0, (LPARAM)fn)) delete fn;
            });
        } else if (cmd == 740) beginArea();
        else if (cmd == 741) bookmarkHere();
        else if (cmd == 742) fitPage();
    } catch (const std::exception &e) { errorMsg(e); }
}

void ReaderWindow::startExport(const std::string &ext) {
    if (exporting) return;
    if (originValid) { say(L"请先完成或结束搜索再导出"); return; }
    std::wstring title = pdf.stem().wstring();
    std::wstring defName = title + L"-批注" + u16(ext);
    const wchar_t *filter = ext == ".md" ? L"Markdown 文件\0*.md\0\0" : L"PDF 文件\0*.pdf\0\0";
    auto dest = dlg_save_file(hwnd, filter, defName, pdf.parent_path(), ext == ".md" ? L"导出全书批注为 Markdown" : L"导出全书批注为 PDF");
    if (!dest) return;
    if (file_exists(*dest)) { msg_error(hwnd, L"文件已存在，请换一个文件名，以保留原文件"); return; }
    try {
        NoteStore st = store();
        auto snap = st.snapshot();
        if (snap.empty()) { say(L"这本书还没有批注，无需导出"); return; }
        exporting = true;
        exportCancel = std::make_shared<std::atomic<bool>>(false);
        exportMessage = "正在准备导出…";
        invalidate();
        auto cancel = exportCancel;
        std::vector<int> labelsCopy = labels;
        bool area = areaImages;
        fs::path pdfCopy = pdf, destCopy = *dest;
        Stamp stamp = atOpen;
        HWND h = hwnd;
        if (exportThread.joinable()) exportThread.join();
        exportThread = std::thread([this, h, snap, pdfCopy, destCopy, labelsCopy, area, cancel, stamp, ext]() {
            ExportResult res; std::string err;
            bool ok = export_notes(snap, pdfCopy, destCopy, labelsCopy, area,
                                   [cancel, stamp, pdfCopy]() { return !cancel->load() && file_stamp(pdfCopy).same_revision(stamp); },
                                   [cancel]() { return cancel->load(); }, res, err);
            auto fn = new std::function<void()>([this, ok, res, err, destCopy]() {
                exporting = false;
                if (ok) {
                    std::string msg = "已导出 " + std::to_string(res.written) + " 条批注到 " + utf8(destCopy.filename());
                    if (res.skipped) msg += " · " + std::to_string(res.skipped) + " 张区域图未生成，已保留坐标";
                    exportMessage = msg;
                    say(u16(msg), 4200);
                } else if (err == "__CANCELLED__") { exportMessage = "导出已取消"; say(L"导出已取消"); }
                else if (err == "__EXISTS__") { exportMessage = "导出未完成"; msg_error(hwnd, L"导出未完成：目标文件或配图目录已存在，请换一个文件名。"); }
                else if (err == "__CONFLICT__") { exportMessage = "导出未完成"; msg_error(hwnd, L"导出未完成：阅读数据或原书在导出期间发生变化，请重试。"); }
                else { exportMessage = "导出未完成"; msg_error(hwnd, L"导出未完成：" + u16(err.empty() ? "未知错误" : err)); }
                invalidate();
            });
            if (!PostMessageW(h, BM_BG_TASK, 0, (LPARAM)fn)) delete fn;
        });
    } catch (const std::exception &e) {
        exporting = false;
        msg_error(hwnd, L"导出失败：" + u16(e.what()));
    }
}

void ReaderWindow::drawPhotos(HDC dc, const Note &note, int x, int y, int slot) {
    for (int i=0;i<(int)note.photos.size();++i) {
        int left=x+i*(slot+uipx(6));
        RECT r{left,y,left+slot,y+slot};
        fill_round(dc,r,uipx(4),RGB(239,243,245));
        const Img &im=photoThumb(note,i);
        if (!im.empty()) {
            const std::string key=note.photos[i].hash+":"+std::to_string(slot);
            auto it=photoThumbs.find(key);
            if (it==photoThumbs.end()) {
                auto small=img_thumbnail(im,slot-4,slot-4,false);
                if (photoThumbs.size()>=24) photoThumbs.erase(photoThumbs.begin());
                it=photoThumbs.emplace(key,std::move(small)).first;
            }
            const Img &tile=it->second;
            int ix=left+(slot-tile.w)/2,iy=y+(slot-tile.h)/2;
            draw_image(dc,tile,{ix,iy,ix+tile.w,iy+tile.h},true);
        } else draw_text(dc,ui_font(12),L"查看原图",r,C_DARK,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        panelHits.push_back({r,[this,note,i](){showPhoto(note,i);}});
    }
}

void ReaderWindow::viewerClosed() {
    photoViewer = nullptr;
    if (hwnd) { EnableWindow(hwnd, TRUE); SetForegroundWindow(hwnd); }
}

void ReaderWindow::showPhoto(const Note &note, int index) {
    if (photoViewer || index < 0 || index >= (int)note.photos.size()) return;
    std::string raw;
    try {
        NoteStore st = store();
        raw = st.photo_pair(note.id, note.photos[index].hash, false).second;
    } catch (...) {}
    if (raw.empty()) { say(L"无法读取这张配图"); return; }
    std::wstring title = L"第 " + std::to_wstring(note.first) + L" 页 · 批注配图";
    photoViewer = PhotoViewer::open(hwnd, raw, note.photos[index].ext, title, [this]() { viewerClosed(); });
    if (photoViewer) {
        photoViewer->gallery(index,(int)note.photos.size(),[path=store().path,id=note.id,photos=note.photos](int j) {
            return NoteStore::photo_data(path,id,photos.at(j).hash,false).second;
        });
        EnableWindow(hwnd, FALSE);
    }
}
