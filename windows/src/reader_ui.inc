// Included by reader.cpp after ReaderWindow declaration.
// Window creation, painting, toolbar, panels and input handling.

static LRESULT CALLBACK reader_proc(HWND h, UINT msg, WPARAM w, LPARAM l);

static COLORREF blend_color(COLORREF a, COLORREF b, double t) {
    return RGB((int)std::lround(GetRValue(a) * (1 - t) + GetRValue(b) * t),
               (int)std::lround(GetGValue(a) * (1 - t) + GetGValue(b) * t),
               (int)std::lround(GetBValue(a) * (1 - t) + GetBValue(b) * t));
}
static std::vector<std::wstring> wrap_lines(HDC dc, HFONT f, const std::wstring &text, int maxw) {
    std::vector<std::wstring> out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find(L'\n', pos);
        std::wstring para = text.substr(pos, nl == std::wstring::npos ? std::wstring::npos : nl - pos);
        pos = nl == std::wstring::npos ? text.size() + 1 : nl + 1;
        if (para.empty()) { out.push_back(L""); continue; }
        // Measure a whole run in one GDI call. Measuring every prefix
        // repeatedly was the largest cost when 60 result cards changed.
        for (size_t at=0; at<para.size();) {
            int fit=0, count=(int)std::min<size_t>(para.size()-at,4096);
            SIZE bounds{};
            auto old=SelectObject(dc,f);
            BOOL ok=GetTextExtentExPointW(dc,para.data()+at,count,std::max(1,maxw),&fit,nullptr,&bounds);
            SelectObject(dc,old);
            if (!ok) {
                fit=1;
                while (fit<count && text_width(dc,f,para.substr(at,fit+1))<=maxw) ++fit;
            }
            fit=std::clamp(fit,1,count);
            if (at+fit<para.size() && IS_HIGH_SURROGATE(para[at+fit-1]) &&
                IS_LOW_SURROGATE(para[at+fit])) fit+=(fit==1?1:-1);
            out.emplace_back(para,at,fit);
            at+=fit;
        }
    }
    return out;
}
static std::wstring page_kind_name(const std::string &k) { return k == "area" ? L"区域" : k == "line" ? L"下划线" : L"高亮"; }

void ReaderWindow::drawIcon(HDC dc, int kind, RECT r, COLORREF c) {
    int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    int w = r.right - r.left, h = r.bottom - r.top;
    int th = std::max(1, uipx(2));
    if (kind == 1) { // nav / page icon
        RECT b = {r.left + w * 2 / 10, r.top + h * 2 / 10, r.right - w * 2 / 10, r.bottom - h * 2 / 10};
        frame_rect(dc, b, c, th);
        draw_line(dc, b.left + w / 8, b.top + h / 4, b.right - w / 8, b.top + h / 4, c, th);
    } else if (kind == 2) { // note
        RECT b = {r.left + w * 2 / 10, r.top + h * 2 / 10, r.right - w * 2 / 10, r.bottom - h * 2 / 10};
        frame_rect(dc, b, c, th);
        draw_line(dc, b.left + w / 10, b.top + h / 3, b.right - w / 10, b.top + h / 3, c, th);
    } else if (kind == 3) { // hide arrow
        draw_line(dc, r.left + w / 4, r.bottom - h / 3, cx, r.top + h / 3, c, th);
        draw_line(dc, cx, r.top + h / 3, r.right - w / 4, r.bottom - h / 3, c, th);
    } else if (kind == 4) { // exit
        draw_line(dc, r.left + w / 4, r.top + h / 4, r.right - w / 4, r.top + h / 4, c, th);
        draw_line(dc, r.left + w / 4, r.top + h / 4, r.left + w / 4, r.bottom - h / 4, c, th);
        draw_line(dc, r.left + w / 4, r.bottom - h / 4, r.right - w / 4, r.bottom - h / 4, c, th);
        draw_line(dc, cx, cy, r.right - w / 4, cy, c, th);
    } else if (kind == 5) { // search
        RECT e = {r.left + w / 5, r.top + h / 5, r.right - w / 3, r.bottom - h / 3};
        draw_ellipse(dc, e, c, th);
        draw_line(dc, r.right - w * 35 / 100, r.bottom - h * 35 / 100, r.right - w / 5, r.bottom - h / 5, c, th);
    }
}

// Measure and place with the same rectangles. Small windows wrap at a group
// boundary so navigation, printed page, search and exit stay reachable.
void ReaderWindow::computeBarLayout(HDC dc) {
    const int pad = uipx(8), gap = uipx(3), row = uipx(46), top = barAtEdge ? 0 : uipx(8);
    const bool history = !originValid && (!readingPath.past.empty() || !readingPath.future.empty());
    const bool printed = labelsReady && !labels.empty();
    int pages = 0;
    bool contiguous = true;
    for (int v : labels) if (v && v != ++pages) contiguous = false;
    auto arrange = [&](int left, bool wrap) {
        barButtons.clear(); barLabels.clear(); pageInputRect = {}; printInputRect = {};
        int x = left + pad, y = top + uipx(5), widest = 0;
        auto item = [&](int id, std::wstring text, int w = 0, int style = 0) {
            if (!w) w = text_width(dc, ui_font(style ? 15 : 17), text) + uipx(style ? 6 : (wrap && originValid ? 10 : 22));
            RECT r{x, y, x+w, y+uipx(42)};
            if (id) barButtons.push_back({r,id});
            if (!text.empty()) barLabels.push_back({r,style,text});
            x += w + gap;
            widest = std::max(widest, x - left + pad - gap);
            return r;
        };
        item(1,L"导航");
        std::wstring nc = cachedNoteCount > 999 ? L"999+" : std::to_wstring(cachedNoteCount);
        item(2,cachedNoteCount ? L"批注 "+nc : L"批注");
        if (history && (!wrap || viewW >= uipx(640))) { item(4,L"",uipx(42)); item(5,L"",uipx(42)); }
        int split = x;
        if (wrap) { x = left + pad; y += row; }
        item(6,L"",uipx(42));
        item(0,L"PDF",0,1);
        pageInputRect = item(0,L"",uipx(62));
        item(0,L"/ "+std::to_wstring(count),0,2);
        if (printed) {
            x += uipx(6);
            item(0,L"印刷页",0,1);
            printInputRect = item(0,L"",uipx(62));
            if (contiguous && pages) item(0,L"/ "+std::to_wstring(pages),0,2);
        }
        item(7,L"",uipx(42));
        if (wrap) { x = split; y -= row; }
        item(8,(z == 100 ? L"适宽" : std::to_wstring(z)+L"%")+std::wstring(L" ▾"),uipx(86));
        item(9,originValid ? L"继续搜索" : L"搜索");
        if (originValid) item(32,L"结束搜索");
        item(10,L"更多");
        item(11,L"",uipx(42));
        item(12,L"退出");
        barRect = {left,top,left+widest,top+uipx(52)+(wrap ? row : 0)};
        return widest;
    };
    int width = arrange(0,false);
    bool wrap = width > viewW - uipx(8);
    if (wrap) width = arrange(0,true);
    arrange(std::max(0,(viewW-width)/2),wrap);
    // Late page labels can shift the toolbar under repeated mouse clicks.
    // Keep an open pop-up still unless the window, DPI or row count changes.
    if (zoomOpen && (zoomViewWidth!=viewW || zoomRect.top!=barRect.bottom+uipx(4) ||
        zoomRect.bottom-zoomRect.top!=2*uipx(6)+uipx(44))) placeZoom();
}

void ReaderWindow::computeFindLayout(HDC dc) {
    const int pad = uipx(8), gap = uipx(4), top = uipx(8);
    const bool multi = hits.size() > 1;
    const bool decisions = originValid && (std::abs(origin.p-position()) >= .0008 || std::abs(origin.u-u) >= .001 || origin.z != z);
    std::wstring total = L"/ "+std::to_wstring(hits.size());
    if (noText && !searchKey.empty()) total=L"无文字层";
    else if (searchKey.size()>1 && !searching) total+=searchScope==SearchScope::Any ? L" · 任一" :
        searchScope==SearchScope::Page ? L" · 同页" : L" · 同句";
    if (searching) total += L" · "+std::to_wstring(scanned*100/std::max(1,count))+L"%";
    else if (hits.size() == 1) total += L" · 第 "+std::to_wstring(hits[0].first+1)+L" 页";
    if (!searching) total+=panel==PanelKind::Results?L"  ▴":L"  ▾";
    auto arrange = [&](int left, bool wrap) {
        findButtons.clear(); findLabels.clear(); rankRect = {};
        int x = left + pad, y = top + uipx(5), widest = 0;
        auto item = [&](int id, std::wstring text, int w = 0) {
            if (!w) w = text_width(dc,ui_font(17),text)+uipx(18);
            RECT r{x,y,x+w,y+uipx(42)};
            if (id>0) findButtons.push_back({r,id});
            if (!text.empty()) findLabels.push_back({r,id,text});
            x += w+gap;
            widest = std::max(widest,x-left+pad-gap);
            return r;
        };
        item(31,L"主菜单");
        keywordRect = item(0,L"",uipx(wrap ? 126 : 244));
        if (multi) rankRect = item(0,L"",uipx(70));
        // Stable slots for the count, progress and search decisions. Neither a
        // page jump nor an extra digit may move the next/previous hit targets.
        item(20,total,multi ? uipx(wrap ? 136 : 160) : 0);
        if (!hits.empty() && originValid) {
            item(21,multi ? L"↑" : L"前往",uipx(multi ? 42 : 60));
            if (multi) item(22,L"↓",uipx(42));
        }
        if (wrap) { x=left+pad; y+=uipx(46); }
        if (originValid && (!hits.empty() || decisions)) {
            item(decisions ? 23 : -23,L"返回原位");
            item(decisions ? 24 : -24,L"从这里读");
        }
        item(32,L"结束搜索");
        item(25,L"更多");
        item(26,L"",uipx(42));
        item(27,L"退出");
        findBarRect = {left,top,left+widest,top+uipx(wrap ? 98 : 52)};
        return widest;
    };
    int width = arrange(0,false);
    bool wrap = width > viewW-uipx(8);
    if (wrap) width = arrange(0,true);
    arrange(std::max(0,(viewW-width)/2),wrap);
}



void ReaderWindow::layoutInputs() {
    HDC dc = GetDC(hwnd);
    bool normalBar = barShown && barMode == BarMode::Normal;
    if (normalBar) computeBarLayout(dc);
    if (barShown && barMode == BarMode::Find) computeFindLayout(dc);
    if (pageInput.hwnd) {
        pageInput.visibleIfEmpty = true;
        if (normalBar) { pageInput.place(pageInputRect.left + 2, pageInputRect.top + 1, pageInputRect.right - pageInputRect.left - 4, pageInputRect.bottom - pageInputRect.top - 2); pageInput.show(true); }
        else pageInput.show(false);
    }
    if (printInput.hwnd) {
        printInput.visibleIfEmpty = true;
        bool showP = normalBar && labelsReady && !labels.empty() && printInputRect.right > printInputRect.left;
        if (showP) { printInput.place(printInputRect.left + 2, printInputRect.top + 1, printInputRect.right - printInputRect.left - 4, printInputRect.bottom - printInputRect.top - 2); printInput.show(true); }
        else printInput.show(false);
    }
    if (keywordInput.hwnd) {
        if (barShown && barMode == BarMode::Find && keywordRect.right > keywordRect.left) { keywordInput.place(keywordRect.left + 4, keywordRect.top + 1, keywordRect.right - keywordRect.left - 8, keywordRect.bottom - keywordRect.top - 2); keywordInput.show(true); keywordInput.visibleIfEmpty = true; }
        else { keywordInput.show(false); keywordInput.visibleIfEmpty = false; }
    }
    if (rankInput.hwnd) {
        bool showR = barShown && barMode == BarMode::Find && originValid && hits.size() > 1 && rankRect.right > rankRect.left;
        rankInput.visibleIfEmpty = true;
        if (showR) { rankInput.place(rankRect.left + 2, rankRect.top + 1, rankRect.right - rankRect.left - 4, rankRect.bottom - rankRect.top - 2); rankInput.show(true); }
        else rankInput.show(false);
    }
    if (panelInputMode != 0 && panelInput.hwnd && panel != PanelKind::None) {
        refreshPanelGeometry();
        int x, y, w, h;
        if (panel == PanelKind::Notes) {
            x = panelRect.left + uipx(12); y = panelRect.top + uipx(82); w = std::max(uipx(80), (int)(panelRect.right - panelRect.left) - uipx(32)); h = uipx(28);
        } else {
            x = panelRect.left + uipx(52); y = panelRect.top + uipx(76); w = std::max(uipx(80), (int)(panelRect.right - panelRect.left) - uipx(64)); h = uipx(28);
        }
        panelInputRect = {x, y, x + w, y + h};
        panelInput.visibleIfEmpty = false;
        panelInput.place(x + 3, y + 1, w - 6, h - 2);
        panelInput.updateVisibility();
    }
    ReleaseDC(hwnd, dc);
}

void ReaderWindow::syncInputs() {
    int pg = currentPage();
    if (pageInput.hwnd && !pageInput.focused) pageInput.setText(std::to_wstring(pg + 1));
    if (printInput.hwnd && !printInput.focused) {
        if (!labelsReady || labels.empty()) printInput.setText(L"");
        else printInput.setText(pg < (int)labels.size() && labels[pg] ? std::to_wstring(labels[pg]) : L"—");
    }
    if (rankInput.hwnd && !rankInput.focused) rankInput.setText(chosenHit >= 0 ? std::to_wstring(chosenHit + 1) : L"");
    if (titlePage != pg) {
        titlePage = pg;
        std::wstring title = bookTitle + L" · 第 " + std::to_wstring(pg + 1) + L" 页";
        SetWindowTextW(hwnd, title.c_str());
    }
    if (barShown || panelInputMode) layoutInputs();
}

// The maximized caption and the client edge form one hover target. Observe
// nonclient movement without changing Windows hit tests, capture or clicks.
bool ReaderWindow::canRevealBar() const {
    const bool reading = (!barShown && !originValid && barMode == BarMode::Normal) ||
                         (barShown && originValid && barMode == BarMode::Resume);
    return ready && reading && !hidden && !closed && !switching &&
           panel == PanelKind::None && cards.empty() &&
           !cropMode && !selection.active && !draggingSlider && !panelScrolling &&
           drag.mode == DragMode::None && !GetCapture() && IsWindowEnabled(hwnd) &&
           !(GetKeyState(VK_LBUTTON) & 0x8000) && !(GetKeyState(VK_RBUTTON) & 0x8000) &&
           !(GetKeyState(VK_MBUTTON) & 0x8000);
}

void ReaderWindow::cancelBarReveal() {
    if (hotTop) cancelTimer(TM_TOP_EDGE);
    hotTop = edgeFast = false;
}

void ReaderWindow::trackBarPointer(int mx, int my, int hit) {
    const bool caption = hit == HTCAPTION && !full && IsZoomed(hwnd) && my < 0;
    const bool client = hit == HTCLIENT && my >= 0;
    const bool across = mx >= 0 && mx < viewW;
    if (barShown && barMode != BarMode::Resume) {
        if (barPinned || barMode != BarMode::Normal) return;
        RECT keep = barRect;
        InflateRect(&keep, uipx(8), uipx(8));
        bool inside = caption || (client && ((across && my <= uipx(14)) ||
                      PtInRect(&keep, {mx,my}) || (zoomOpen && PtInRect(&zoomRect,{mx,my}))));
        if (inside != overBar) {
            overBar = inside;
            if (inside) cancelTimer(TM_HIDE_BAR);
            else scheduleBarHide();
        }
        return;
    }
    // Give a fast stroke enough room to turn back towards the buttons.
    // Only promote a pending dwell once, when the pointer reaches the edge.
    int limit = hotTop ? (edgeFast ? 36 : 22) : 12;
    if (!across || !(caption || (client && my <= uipx(limit))) || !canRevealBar()) {
        cancelBarReveal();
        return;
    }
    bool fast = caption || my <= uipx(2);
    if (hotTop && (edgeFast || !fast)) return;
    hotTop = true;
    edgeFast = fast;
    later(TM_TOP_EDGE, fast ? 18 : 48, [this]() {
        bool open = hotTop && canRevealBar();
        hotTop = edgeFast = false;
        if (open) mainMenu(false);
    });
}

void ReaderWindow::leaveBarRegion(bool nonclient) {
    if (nonclient) trackingCaption = false;
    else trackingMouse = false;
    if (!nonclient && !hoverNote.empty()) { hoverNote.clear(); invalidate(); }
    if (!barShown && !hotTop) return;
    // WM_MOUSELEAVE may arrive after the next WM_NCMOUSEMOVE (or vice
    // versa). Check the destination once, including native EDIT children.
    POINT pt{};
    int hit = HTNOWHERE;
#ifdef PDFSHELF_TEST
    if (testLeaveHit >= 0) {
        hit = testLeaveHit;
        pt = testLeavePoint;
    } else
#endif
    if (GetCursorPos(&pt)) {
        HWND under = WindowFromPoint(pt);
        if (under == hwnd || (under && IsChild(hwnd, under))) {
            hit = under == hwnd ? (int)SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(pt.x,pt.y)) : HTCLIENT;
            ScreenToClient(hwnd, &pt);
        }
    }
    if (!nonclient && barShown && drag.mode == DragMode::None) {
        lastMx = hit == HTCLIENT ? pt.x : -1;
        lastMy = hit == HTCLIENT ? pt.y : -1;
        InvalidateRect(hwnd, barMode == BarMode::Find ? &findBarRect :
                       barMode == BarMode::Resume ? &resumeBarRect : &barRect, FALSE);
    }
    trackBarPointer(pt.x, pt.y, hit);
}

// Opening navigation changes the active tools, never the reading position.
// Keep the query, hit index, background scan and original Stop intact.
void ReaderWindow::mainMenu(bool pinned) {
    if (closed || hidden || draggingSlider || drag.mode != DragMode::None) return;
    wantedHit = -1; // A late text-layer result must not steal focus or jump.
    if (pinned) SetFocus(hwnd);
    // A temporary tool switch preserves an explicitly browsed list only
    // while the paper stays put. Closing the list itself always reanchors.
    if (panel==PanelKind::Results) preserveResults=!resultsState.follow;
    hidePanel();
    zoomOpen = false;
    bool switchingTools = barMode != BarMode::Normal;
    barMode = BarMode::Normal;
    showBar(pinned);
    if (switchingTools) invalidate(); // also remove the bottom search strip
}

// Edit controls consume keydown themselves. Scope these accelerators to the
// reader, leaving note drafts, prompts, the shelf and IME input alone.
void ReaderWindow::bindReaderKeys(EditField &input) {
    input.onKeyExtra = [this, prior = std::move(input.onKeyExtra)](WPARAM w, LPARAM l) {
        bool ctrl = GetKeyState(VK_CONTROL) < 0;
        if (ctrl && w=='W' && GetKeyState(VK_MENU)>=0) {
            if (!(l & (1LL<<30))) PostMessageW(hwnd,WM_CLOSE,0,0);
            return true;
        }
        if (GetKeyState(VK_MENU) >= 0 &&
            ((!ctrl && (w == VK_TAB || w == VK_F6)) || (ctrl && (w == 'F' || w == 'G')))) {
            if (!(l & (1LL << 30))) keyDown(w);
            return true;
        }
        return prior && prior(w,l);
    };
}

void ReaderWindow::showBar(bool pinned) {
    cancelBarReveal(); cancelTimer(TM_TAP); cancelTimer(TM_HIDE_BAR);
    closeCards();
    // Pinning a visible edge toolbar changes its lifetime, not its position.
    // Moving the native page edits before the parent paints causes a split frame.
    if (!barShown || !pinned || barMode != BarMode::Normal) barAtEdge = !pinned;
    barShown = true;
    barPinned = pinned;
    overBar = !pinned;
    bool clearHighlight = !hoverNote.empty();
    hoverNote.clear();
    layoutInputs();
    InvalidateRect(hwnd, pinned || clearHighlight ? nullptr : &barRect, FALSE);
}
void ReaderWindow::scheduleBarHide() {
    if (!barShown || barPinned || overBar || heldButton || panel != PanelKind::None || barMode != BarMode::Normal) return;
    later(TM_HIDE_BAR, 720, [this]() {
        if (!barShown || barPinned || overBar || panel != PanelKind::None || barMode != BarMode::Normal ||
            heldButton || pageInput.focused || printInput.focused || closed) return;
        if (originValid) { minimizeSearch(); return; }
        RECT dirty = barRect;
        if (zoomOpen) UnionRect(&dirty, &barRect, &zoomRect);
        zoomOpen = false;
        barShown = false;
        layoutInputs();
        InvalidateRect(hwnd, &dirty, FALSE);
    });
}
void ReaderWindow::shutBar() {
    zoomOpen = false;
    cancelTimer(TM_HIDE_BAR); cancelBarReveal(); cancelTimer(TM_TAP);
    // Never leave a live search without its return/commit controls.
    if (originValid) { minimizeSearch(); return; }
    overBar = false; barPinned = false; barShown = false;
    if (barMode == BarMode::Find) barMode = BarMode::Normal;
    hidePanel();
    layoutInputs();
    SetFocus(hwnd);
    invalidate();
}
void ReaderWindow::moreMenu() {
    POINT anchor{viewW/2,uipx(66)};
    bool find = barMode == BarMode::Find;
    for (auto &[r,id] : find ? findButtons : barButtons)
        if (id == (find ? 25 : 10)) anchor = {r.left,r.bottom+uipx(6)};
    ClientToScreen(hwnd,&anchor);
    int sx = anchor.x, sy = anchor.y;
    std::vector<MenuItem> items;
    items.push_back({500, full ? L"切换到最大化" : L"切换到全屏"});
    items.push_back({510, prefs.eyeCare ? L"本书切换到普通模式" : L"本书切换到护眼模式"});
    if (prefs.customEyeCare) items.push_back({512, L"本书恢复跟随书架"});
    items.push_back({501, L"框选区域"});
    items.push_back({502, L"添加书签\tCtrl+B"});
    items.push_back({503, showInk ? L"隐藏批注" : L"显示批注"});
    if (!hiddenNotes.empty()) items.push_back({511,L"显示全部批注"});
    if (!undo.empty()) items.push_back({504, L"撤销批注\tCtrl+Z"});
    items.push_back({505, L"适合整页"});
    items.push_back({506, L"记住缩放和横向位置", prefs.remember});
    items.push_back({507, L"首次读到时弹出批注", prefs.autoPopup});
    items.push_back({0, L"", false, false, true});
    items.push_back({508, L"返回书架"});
    items.push_back({509, L"退出阅读器"});
    int cmd = popup_menu(hwnd, sx, sy, items);
    switch (cmd) {
        case 500: toggleFull(); break;
        case 510:
        case 512: {
            try {
                if (cmd == 512) {
                    write_book_eye(key, std::nullopt);
                    prefs.eyeCare = read_preferences("").eyeCare;
                } else {
                    write_book_eye(key, !prefs.eyeCare);
                    prefs.eyeCare = !prefs.eyeCare;
                }
                prefs.customEyeCare = cmd == 510;
                set_paper_theme(prefs.eyeCare);
                for (auto *field : {&pageInput,&printInput,&keywordInput,&rankInput,&panelInput}) {
                    field->bg=C_FIELD; field->fg=C_FG;
                    if (field->hwnd) InvalidateRect(field->hwnd,nullptr,TRUE);
                }
            } catch (...) { say(L"无法保存本书显示模式，已保留原设置"); break; }
            surfaceFrame.reset();
            if (!prefs.eyeCare) std::vector<uint8_t>().swap(paperPixels);
            break;
        }
        case 501: beginArea(); break;
        case 502: bookmarkHere(); break;
        case 503: toggleInk(!showInk); break;
        case 511: hiddenNotes.clear(); toggleInk(true); break;
        case 504: undoNote(); break;
        case 505: fitPage(); break;
        case 506: {
            prefs.remember = !prefs.remember;
            try { write_preference(&Preferences::remember,prefs.remember); } catch (...) {}
            if (prefs.remember && !originValid) { dirty = true; later(TM_SAVE, 300, [this]() { save(); }); }
            say(prefs.remember ? L"下次打开将恢复缩放和横向位置" : L"下次打开将按窗口宽度显示");
            break;
        }
        case 507: {
            prefs.autoPopup = !prefs.autoPopup;
            try { write_preference(&Preferences::autoPopup,prefs.autoPopup); } catch (...) {}
            if (prefs.autoPopup) { seenNotes.clear(); toggleInk(true, false); }
            later(TM_AUTO, 0, [this]() { autoNotes(); });
            say(prefs.autoPopup ? L"已开启 · 收起工具栏后，首次读到笔记或配图时弹出" : L"已关闭自动弹出 · 仍可点击批注查看");
            break;
        }
        case 508: goShelf = true; onClose(); break;
        case 509: onClose(); break;
    }
    invalidate();
}
void ReaderWindow::placeZoom() {
    zoomViewWidth = viewW;
    int center = viewW/2;
    for (auto &[r,id] : barButtons) if (id == 8) center = (r.left+r.right)/2;
    const int pad=uipx(6), gap=uipx(4), key=uipx(48), value=uipx(68), fit=uipx(72);
    const int width=2*pad + 2*key + value + fit + 3*gap;
    int x=std::clamp(center-width/2, pad, std::max(pad,viewW-width-pad));
    int y=barRect.bottom+uipx(4);
    zoomRect={x,y,x+width,y+2*pad+uipx(44)};
    x+=pad; y+=pad;
    zoomBtns[0]={x,y,x+key,y+uipx(44)};
    x+=key+value+gap*2;
    zoomBtns[1]={x,y,x+key,y+uipx(44)};
    x+=key+gap;
    zoomBtns[2]={x,y,x+fit,y+uipx(44)};
}
void ReaderWindow::zoomMenu() {
    if (zoomOpen) zoomOpen=false;
    else {
        hidePanel();
        cancelTimer(TM_HIDE_BAR);
        zoomOpen=true;
        placeZoom();
    }
    invalidate();
}
void ReaderWindow::paintZoom(HDC dc) {
    round_box(dc,zoomRect,uipx(14),C_DARK,RGB(75,90,99));
    const UINT flags=DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX;
    RECT value{zoomBtns[0].right,zoomBtns[0].top,zoomBtns[1].left,zoomBtns[0].bottom};
    draw_text(dc,ui_font(18),std::to_wstring(z)+L"%",value,C_FG,flags);
    for (int i=0;i<3;i++) {
        auto r=zoomBtns[i];
        bool disabled=!zoomEnabled(i);
        bool hot=!disabled && PtInRect(&r,{lastMx,lastMy});
        fill_round(dc,r,uipx(9),hot ? RGB(65,95,95) : C_FIELD);
        if (i==2) { draw_text(dc,ui_font(17),L"适宽",r,C_MINT,flags); continue; }
        int x=(r.left+r.right)/2,y=(r.top+r.bottom)/2,a=uipx(9);
        COLORREF fg=disabled ? RGB(116,130,139) : C_FG;
        draw_line(dc,x-a,y,x+a,y,fg,uipx(2));
        if (i) draw_line(dc,x,y-a,x,y+a,fg,uipx(2));
    }
}

void ReaderWindow::beginArea() {
    cancelTimer(TM_WHEEL);
    shutBar();
    closeCards();
    selection.active = false; hoverNote.clear(); drag = DragState{};
    cropMode = true;
    SetCursor(LoadCursorW(nullptr, IDC_CROSS));
    say(L"拖动框选文字或图片，靠近上下边缘可跨页 · Esc 取消");
    invalidate();
}

// ---------------- paint ----------------
void ReaderWindow::tintRows(int first,int end) {
    auto start=size_t(first)*front->stride;
    std::memcpy(paperPixels.data()+start,front->px.data()+start,size_t(end-first)*front->stride);
    const int step=front->bpp/8;
    for (int row=first;row<end;++row) {
        auto *px=paperPixels.data()+size_t(row)*front->stride;
        for (int col=0;col<front->w;++col,px+=step) {
            int light=std::min({px[0],px[1],px[2]})-159;
            if (light<=0) continue;
            px[0]-=light*3/8;
            px[1]-=light/6;
            px[2]-=light/3;
        }
    }
}

bool ReaderWindow::prepareSurface(HDC dc,const uint8_t *pixels,const BITMAPINFO &bmi) {
    if (1LL*front->w*front->h>6000000 || hidden || fastDrag) return false;
    if (surfaceFrame.lock()==front) return true;
    scrollSurface.ensure(dc,front->w,front->h);
    if (!scrollSurface.dc || !scrollSurface.bmp ||
        StretchDIBits(scrollSurface.dc,0,0,front->w,front->h,0,0,front->w,front->h,
                      pixels,&bmi,DIB_RGB_COLORS,SRCCOPY)!=front->h) return false;
    surfaceFrame=front;
    later(TM_COOL,1400,[this](){ surfaceFrame.reset(); scrollSurface.release(); });
    return true;
}

bool ReaderWindow::paintZoomPreview(HDC dc,const uint8_t *pixels,const BITMAPINFO &bmi) {
    const auto &p=zoomPreview;
    if (!p.visible || p.seq!=renderReqSeq || p.seq<=frontSeq || hidden || switching ||
        frontLow || fastDrag || sliderActive || drag.mode!=DragMode::None ||
        selection.active || cropMode || hasPageOverlay() || p.height<=0 || bufferWidth<=0)
        return false;
    // Map each axis from the immutable raster, including its scroll margins.
    // Require full coverage; otherwise leave the ordinary paint path intact.
    double sx=double(pageWidth)/bufferWidth, sy=double(heights[p.page])/p.height;
    int dx=(int)std::lround(x-bufferLeft*sx);
    int dy=(int)std::lround(edges[p.page]-y+p.offset*sy);
    int w=(int)std::lround(front->w*sx), h=(int)std::lround(front->h*sy);
    if (dx>0 || dy>0 || dx+w<viewW || dy+h<viewH) return false;
    int saved=SaveDC(dc);
    if (!saved) return false;
    IntersectClipRect(dc,0,0,viewW,viewH);
    SetStretchBltMode(dc,COLORONCOLOR);
    bool painted=prepareSurface(dc,pixels,bmi) &&
        StretchBlt(dc,dx,dy,w,h,scrollSurface.dc,0,0,front->w,front->h,SRCCOPY);
    if (!painted)
        painted=StretchDIBits(dc,dx,dy,w,h,0,0,front->w,front->h,pixels,&bmi,DIB_RGB_COLORS,SRCCOPY)>0;
    RestoreDC(dc,saved);
    zoomPreview.painted=painted;
#ifdef PDFSHELF_TEST
    if (painted && lastZoomWidth!=pageWidth) { ++zoomPaints; lastZoomWidth=pageWidth; }
#endif
    return painted;
}

void ReaderWindow::paintPage(HDC dc) {
    if (!front || front->empty()) fill_rect(dc, {0, 0, viewW, viewH}, RGB(38, 38, 38));
    if (front && !front->empty()) {
        // Derive the paper colour from the original just once per tile.
        // Preserve dark strokes and saturated figures, including on scanned PDFs.
        const auto *pixels = front->px.data();
        if (prefs.eyeCare && (front->bpp==24 || front->bpp==32)) {
            if (paperPixels.empty()) {
                paperPixels.resize(front->px.size());
                tintRows(0,front->h);
            }
            pixels=paperPixels.data();
        }
        BITMAPINFO bmi{};
        auto &b = bmi.bmiHeader;
        b.biSize = sizeof(b); b.biWidth = front->w; b.biHeight = -front->h; b.biPlanes = 1; b.biBitCount = front->bpp; b.biCompression = BI_RGB;
        if (zoomPreview.visible && paintZoomPreview(dc,pixels,bmi)) return;
        int dstW = viewW, dstH = viewH;
        if (frontLow && buffered && front->w<dstW) {
            // Crop the original contiguous preview, then scale just this
            // viewport. Never stretch a margin into the visible page.
            const double k=double(front->w)/dstW;
            int rows=std::clamp((int)std::lround(dstH*k),1,front->h);
            int first=std::clamp((int)std::lround(sourceY*k),0,front->h-rows);
            b.biHeight=-rows;
            StretchDIBits(dc,0,0,dstW,dstH,0,0,front->w,rows,
                          pixels+(size_t)first*front->stride,&bmi,DIB_RGB_COLORS,SRCCOPY);
            return;
        }
        bool liveSelection=drag.mode==DragMode::Text || drag.mode==DragMode::Area;
        if ((buffered || (liveSelection && front->w==dstW && front->h==dstH)) &&
            sourceX + dstW <= front->w && sourceY + dstH <= front->h) {
            // Convert the current tile to a compatible bitmap once per frame,
            // then copy the viewport at device speed as the pointer moves.
            if (prepareSurface(dc,pixels,bmi) &&
                BitBlt(dc,0,0,dstW,dstH,scrollSurface.dc,sourceX,sourceY,SRCCOPY)) return;
            b.biHeight = -dstH;
            StretchDIBits(dc, -sourceX, 0, front->w, dstH, 0, 0, front->w, dstH,
                          pixels+(size_t)sourceY*front->stride, &bmi, DIB_RGB_COLORS, SRCCOPY);
        } else {
            StretchDIBits(dc, 0, 0, dstW, dstH, 0, 0, front->w, front->h, pixels, &bmi, DIB_RGB_COLORS, SRCCOPY);
        }
    } else if (!ready) {
        std::wstring t = L"正在打开  ·  " + bookTitle;
        draw_text(dc, ui_font(20), t, {0, 0, viewW, viewH}, RGB(100, 80, 65), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
}

// Cache a premultiplied badge at native DPI. The five tips share the
// circle's exact center and radius, independent of font and baseline metrics.
static void rasterStarBadge(unsigned char *pixels,int side) {
    constexpr int samples=6, count=samples*samples;
    constexpr double pi=3.14159265358979323846;
    const double radius=side*0.5;
    double vx[10],vy[10];
    for(int i=0;i<10;++i) {
        const double a=pi*i/5, r=radius*(i%2 ? .34 : .73);
        vx[i]=r*std::sin(a);
        vy[i]=-r*std::cos(a);
    }
    for(int y=0;y<side;++y) for(int x=0;x<side;++x) {
        int red=0,green=0,blue=0,alpha=0;
        for(int sy=0;sy<samples;++sy) for(int sx=0;sx<samples;++sx) {
            double dx=x+(sx+.5)/samples-radius,dy=y+(sy+.5)/samples-radius;
            double d2=dx*dx+dy*dy;
            if(d2>radius*radius) continue;
            bool inside=false;
            for(int i=0,j=9;i<10;j=i++) {
                if((vy[i]>dy)!=(vy[j]>dy) &&
                   dx<vx[i]+(dy-vy[i])*(vx[j]-vx[i])/(vy[j]-vy[i])) inside=!inside;
            }
            alpha+=255;
            if(inside) { red+=255; green+=215; blue+=72; }
            else if(d2>radius*radius*.81) { red+=255; green+=191; blue+=51; }
            else { red+=53; green+=42; blue+=20; }
        }
        for(int v:{blue,green,red,alpha}) *pixels++=(unsigned char)((v+count/2)/count);
    }
}
struct StarBadge {
    HBITMAP bitmap=nullptr;
    explicit StarBadge(int side) {
        BITMAPINFO info{};
        auto &h=info.bmiHeader;
        h.biSize=sizeof(h); h.biWidth=side; h.biHeight=-side;
        h.biPlanes=1; h.biBitCount=32; h.biCompression=BI_RGB;
        void *bits=nullptr;
        bitmap=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        if(bitmap) rasterStarBadge(static_cast<unsigned char *>(bits),side);
    }
    ~StarBadge() { if(bitmap) DeleteObject(bitmap); }
};
void ReaderWindow::paintOverlay(HDC dc) {
    if (edges.empty()) return;
    int first = index(y), last = index(y + viewH - 1);
    // Blend into the actual page. An opaque approximation over white erases glyphs.
    HDC tint = CreateCompatibleDC(dc);
    HBITMAP swatch = CreateCompatibleBitmap(dc, 1, 1);
    auto oldSwatch = SelectObject(tint, swatch);
    COLORREF tintColor = CLR_INVALID;
    auto blend = [&](RECT r, COLORREF c, int alpha) {
        RECT bounds{0,0,viewW,viewH};
        if (!IntersectRect(&r, &r, &bounds) || !RectVisible(dc,&r)) return;
        if (c!=tintColor && SetPixelV(tint, 0, 0, c)) tintColor=c;
        AlphaBlend(dc, r.left, r.top, r.right-r.left, r.bottom-r.top,
                   tint, 0, 0, 1, 1, {AC_SRC_OVER, 0, (BYTE)alpha, 0});
    };
    // Rank positions against existing text geometry, never scan or render
    // pixels for a badge. The first clear upper-right position wins.
    auto placeStar=[&](int page,const std::string &id,RECT firstBox,RECT lastBox) {
        // One clickable badge per note in the viewport. The next visible
        // fragment takes over only when the preceding one scrolls out.
        if (std::any_of(starHits.begin(),starHits.end(),[&](auto &hit){return hit.id==id;})) return;
        const int side=uipx(19), gap=uipx(2);
        RECT best{};
        int bestCost=INT_MAX;
        auto layer=layers.find(page);
        auto candidate=[&](int left,int top) {
            if (!bestCost || left<1 || top<1 || left+side>=viewW || top+side>=viewH) return;
            RECT r{left,top,left+side,top+side};
            int cost=0;
            auto overlap=[&](RECT b) {
                RECT cut{};
                return IntersectRect(&cut,&b,&r) ? (int)((cut.right-cut.left)*(cut.bottom-cut.top)) : 0;
            };
            for (auto &other:starHits) if (overlap(other.rect)) cost+=side*side*8;
            for (auto &card:cards) if (overlap(card.rect)) cost+=side*side*6;
            if (layer!=layers.end()) {
                for (auto &line:layer->second.lines) {
                    auto bounds=boxRect(page,{line.x,line.y,line.r,line.b});
                    if (!overlap(bounds)) continue;
                    for (auto &ch:line.chars) {
                        if (ch.ch==" ") continue;
                        cost+=overlap(boxRect(page,{ch.x,ch.y,ch.r,ch.b}));
                    }
                    if (cost>=bestCost) return;
                }
            }
            if (cost<bestCost) { best=r; bestCost=cost; }
        };
        int right=firstBox.right, top=firstBox.top, end=lastBox.right, bottom=lastBox.bottom;
        candidate(right+gap,top-side/2);
        candidate(right-side/2,top-side-gap);
        candidate(right+gap,top);
        candidate(right-side,top-side-gap);
        candidate(end+gap,bottom-side/2);
        candidate(end-side/2,bottom+gap);
        candidate(end+gap,bottom-side);
        candidate(end-side,bottom+gap);
        candidate(firstBox.left-side-gap,top);
        candidate(lastBox.left-side-gap,bottom-side);
        if (bestCost==INT_MAX) {
            // A zoomed region may extend beyond every edge of the viewport.
            int left=std::clamp(right-side,1,std::max(1,viewW-side-1));
            int y0=std::clamp(top,1,std::max(1,viewH-side-1));
            best={left,y0,left+side,y0+side};
        }
        starHits.push_back({best,id});
    };
    // annotations
    if (showInk) {
        // Multiply only the visible saved marks. The paper takes the tint and
        // black strokes stay black even where multiple selections overlap.
        RECT clip{}, bounds{0,0,std::min(viewW,bb.w),std::min(viewH,bb.h)};
        bool synced=false;
        for (int p=first;p<=last;++p) {
            auto it=pageNotes.find(p);
            if (it==pageNotes.end()) continue;
            for (const auto &n:it->second) {
                if ((!n.filled && n.kind!="highlight") || hiddenNotes.count(n.id)) continue;
                COLORREF color=note_color_ref(n.color);
                int alpha=n.filled ? (prefs.eyeCare ? 69 : 60) : (prefs.eyeCare ? 99 : 85);
                auto factor=[&](int channel){return 256-((255-channel)*alpha+127)/255;};
                int b=factor(GetBValue(color)),g=factor(GetGValue(color)),r=factor(GetRValue(color));
                for (const auto &box:n.boxes) {
                    RECT rc=boxRect(p,box);
                    if (!bb.pixels || dc!=bb.dc) { blend(rc,color,alpha); continue; }
                    if (!synced) {
                        GdiFlush();
                        GetClipBox(dc,&clip);
                        IntersectRect(&clip,&clip,&bounds);
                        synced=true;
                    }
                    if (!IntersectRect(&rc,&rc,&clip)) continue;
                    for (int row=rc.top;row<rc.bottom;++row) {
                        auto *pixel=static_cast<uint8_t*>(bb.pixels)+4*(size_t(row)*bb.w+rc.left);
                        for (int col=rc.left;col<rc.right;++col,pixel+=4) {
                            pixel[0]=(pixel[0]*b+128)>>8;
                            pixel[1]=(pixel[1]*g+128)>>8;
                            pixel[2]=(pixel[2]*r+128)>>8;
                        }
                    }
                }
            }
        }
        // Draw borders and underlines after all fills.
        for (int p = first; p <= last; ++p) {
            auto it = pageNotes.find(p);
            if (it == pageNotes.end()) continue;
            for (auto &n : it->second) {
                if (hiddenNotes.count(n.id)) continue;
                COLORREF c = note_color_ref(n.color);
                if (prefs.eyeCare && n.kind=="line")
                    c=RGB(GetRValue(c)*3/4,GetGValue(c)*3/4,GetBValue(c)*3/4);
                RECT firstBox{},lastBox{};
                for (auto &bx : n.boxes) {
                    RECT r = boxRect(p, bx);
                    if (r.bottom <= 0 || r.top >= viewH) continue;
                    if (n.starred && r.right>0 && r.left<viewW) {
                        if (IsRectEmpty(&firstBox)) firstBox=r;
                        lastBox=r;
                    }
                    if (n.kind == "line") {
                        int th = underlineThickness(r);
                        fill_rect(dc, {r.left, r.bottom - 1, r.right, r.bottom + th}, c);
                    } else if (n.kind == "area") {
                        frame_rect(dc, r, c, uipx(1));
                        RECT r2 = {r.left + uipx(1), r.top + uipx(1), r.right - uipx(1), r.bottom - uipx(1)};
                        frame_rect(dc, r2, c, uipx(1));
                    }
                    if (!cards.empty() && !cards.back().autoCard && n.id==cards.back().noteId) {
                        RECT active{r.left-uipx(3),r.top-uipx(3),r.right+uipx(3),r.bottom+uipx(3)};
                        frame_rect(dc,active,RGB(0,115,112),uipx(2));
                    } else if (n.id == hoverNote || n.id == focusNote) {
                        RECT hr = {r.left - uipx(2), r.top - uipx(2), r.right + uipx(2), r.bottom + uipx(3)};
                        frame_rect(dc, hr, RGB(128, 115, 39), uipx(1));
                    }
                }
                if (n.starred && !IsRectEmpty(&firstBox)) {
                    // Anchor to the visible underline, even at high zoom.
                    if (n.kind=="line") firstBox.top=firstBox.bottom-1;
                    placeStar(p,n.id,firstBox,lastBox);
                }
            }
        }
    }
    // selection
    if (selection.active && !selection.parts.empty()) {
        for (auto &part : selection.parts) {
            int p = part.first - 1;
            if (p < first || p > last) continue;
            for (auto &bx : part.second) {
                RECT r = boxRect(p, bx);
                if (selection.kind == "area") {
                    blend(r, RGB(255, 145, 57), 40);
                    frame_rect(dc, r, RGB(200, 114, 24), uipx(1));
                } else {
                    blend(r, RGB(255, 145, 57), 86);
                }
            }
        }
    }
    // search hits
    if (originValid && !hitPages.empty()) {
        for (int p = first; p <= last; ++p) {
            auto it = hitPages.find(p);
            if (it == hitPages.end() || !searchRanges.count(p)) continue;
            int base = searchRanges[p].first;
            for (int j = 0; j < (int)it->second.size(); ++j) {
                COLORREF c = (base + j == chosenHit) ? RGB(18, 137, 255) : RGB(57, 234, 255);
                int alpha = (base + j == chosenHit) ? 145 : 87;
                for (auto &bx : it->second[j]) {
                    RECT r = boxRect(p, bx);
                    blend(r, c, alpha);
                }
            }
        }
    }
    if (!starHits.empty()) {
        const int side=uipx(19);
        static const StarBadge badge(side); // UI scale is constant for the process.
        if (badge.bitmap) {
            SelectObject(tint,badge.bitmap);
            for (auto &star:starHits)
                AlphaBlend(dc,star.rect.left,star.rect.top,side,side,tint,0,0,side,side,
                           {AC_SRC_OVER,0,255,AC_SRC_ALPHA});
        }
    }
    SelectObject(tint, oldSwatch); DeleteObject(swatch); DeleteDC(tint);
}
void ReaderWindow::paintScrollbar(HDC dc) {
    fill_rect(dc, {viewW, 0, W, H}, RGB(29, 36, 43));
    if (extent <= 0) return;
    int th = thumbHeight();
    long long maxY = std::max(1LL, extent - viewH - 8);
    int ty = (int)((double)std::max(0LL, std::min(y, maxY)) / (double)maxY * (H - th));
    fill_round(dc, {viewW + uipx(5), ty, W - uipx(5), ty + th}, uipx(5), RGB(89, 171, 166));
    if (badgeShown) {
        std::wstring bt = badgeText;
        HDC mdc = dc;
        HFONT f = ui_font(13);
        int bw = text_width(mdc, f, bt) + uipx(24), bh = uipx(32);
        int bx = viewW - bw - uipx(8), by = (int)badgeY - bh / 2;
        fill_round(dc, {bx, by, bx + bw, by + bh}, uipx(6), C_DARK);
        draw_text(dc, f, bt, {bx, by, bx + bw, by + bh}, C_FG, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
}

void ReaderWindow::paintTip(HDC dc) {
    if (!tipText.empty()) {
        HFONT f = ui_font(14);
        int tw = std::min(viewW - uipx(40), text_width(dc, f, tipText) + uipx(34));
        int th = uipx(38);
        int x = (viewW - tw) / 2, y = (int)(viewH * 0.88) - th;
        fill_round(dc, {x, y, x + tw, y + th}, uipx(8), C_DARK);
        draw_text(dc, f, tipText, {x + uipx(8), y, x + tw - uipx(8), y + th}, C_LIGHT, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
}

#include "note_preview.inc"

#include "search_cards.inc"

bool ReaderWindow::holdSelectionBar() const {
    if (IsRectEmpty(&selBarRect)) return false;
    RECT avoid=selBarRect;
    InflateRect(&avoid,uipx(15),uipx(15));
    return !PtInRect(&avoid,{lastMx,lastMy});
}

// Compare line runs from both ends so forward and reverse drags only
// repaint the changed lines. Scrolling and palette moves repaint separately.
void ReaderWindow::invalidateSelectionChange(const decltype(SelectionState::parts) &next) {
    if (!selection.active || next.empty() || !holdSelectionBar()) { invalidate(); return; }
    RECT dirty{},view{0,0,viewW,viewH};
    auto include=[&](int i,const auto &boxes,size_t a,size_t b) {
        for (;a<b;++a) {
            auto &v=boxes[a];
            RECT r{(int)(x+v[0]*pageWidth)-3,(int)(edges[i]-y+v[1]*heights[i])-3,
                   (int)(x+v[2]*pageWidth)+3,(int)(edges[i]-y+v[3]*heights[i])+3};
            if (IntersectRect(&r,&r,&view)) UnionRect(&dirty,&dirty,&r);
        }
    };
    auto old=selection.parts.cbegin(),cur=next.cbegin();
    for (int i=index(y);i<=index(y+viewH-1);++i) {
        while (old!=selection.parts.cend() && old->first<i+1) ++old;
        while (cur!=next.cend() && cur->first<i+1) ++cur;
        bool had=old!=selection.parts.cend() && old->first==i+1;
        bool has=cur!=next.cend() && cur->first==i+1;
        size_t a=0,b=had?old->second.size():0,d=has?cur->second.size():0;
        while (a<b && a<d && old->second[a]==cur->second[a]) ++a;
        while (a<b && a<d && old->second[b-1]==cur->second[d-1]) { --b; --d; }
        if (had) include(i,old->second,a,b);
        if (has) include(i,cur->second,a,d);
    }
    if (!IsRectEmpty(&dirty)) InvalidateRect(hwnd,&dirty,FALSE);
}

void ReaderWindow::paintSelectionBar(HDC dc) {
    selButtons.clear();
    bool moving=drag.mode==DragMode::Text || drag.mode==DragMode::Area;
    if (!selection.active || selection.parts.empty() || cards.size()) { selBarRect = {}; return; }
    // Color and style select draft properties. Only the two actions on
    // the right of the divider can lead to a new note.
    struct Item { int id; const wchar_t *label; int width=0; };
    static constexpr const char *colors[] = {"gold","mint","sky","rose"};
    bool area=selection.isArea();
    std::vector<Item> items={{10,L""},{11,L""},{12,L""},{13,L""},
        {area ? 25 : 27,L"高亮"},{area ? 26 : 21,area ? L"仅边框" : L"下划线"},
        {28,L"仅标记"},{22,L"写批注…"},{23,L"复制"}};
    if (area) items.push_back({20,L"另存"});
    else if (!selection.quote.empty()) items.push_back({24,L"搜索"});
    const int inset=uipx(6), spacing=uipx(3), row=uipx(36);
    HFONT f=ui_font(15);
    int options=0, actions=0;
    bool afterDivider=false;
    for (auto &item:items) {
        if (item.id==28) afterDivider=true;
        item.width=item.id<20 ? uipx(30) : text_width(dc,f,item.label)+uipx(16);
        if (afterDivider) actions+=item.width+spacing;
        else options+=item.width+spacing;
    }
    int divider=uipx(12);
    bool wrap=options+actions-spacing+divider+2*inset>viewW-uipx(10);
    int w=(wrap ? std::max(options,actions) : options+actions+divider)-spacing+2*inset;
    int h=row*(wrap ? 2 : 1)+uipx(8);
    // While the mouse is captured the palette is a preview, never a target.
    // Keep it still until the pointer approaches it. Leave a generous buffer
    // on the trailing side so a small correction does not flip it back.
    bool hold=moving && holdSelectionBar();
    if (moving) {
        selBarX=std::clamp(lastMx,0,viewW);
        selBarY=std::clamp(lastMy,0,viewH);
    }
    int left = std::max(uipx(5), std::min(viewW - w - uipx(5), selBarX - w / 2));
    const int pad=uipx(5), gap=uipx(14), bottom=viewH-pad-h;
    // Anchor on the release side, including reverse and multi-page selections.
    int low=selBarY,high=selBarY;
    if (!hold) for (auto &[pg,boxes]:selection.parts) for (auto &box:boxes) {
        int p=pg-1;
        int a=(int)(edges[p]-y+heights[p]*box[1]), b=(int)(edges[p]-y+heights[p]*box[3]);
        if (b<0 || a>viewH) continue;
        low=std::min(low,a); high=std::max(high,b);
    }
    int above=low-gap-h, below=high+gap;
    bool up=selBarY-low<high-selBarY;
    int top=(up && above>=pad) || below>bottom ? above : below;
    if (top<pad || top>bottom || std::abs(top-selBarY)>uipx(180)) {
        // A viewport-sized selection has no free vertical side. Stay near
        // the release point, on the opposite side of the cursor if needed.
        top=selBarY+gap;
        if ((up && selBarY-gap-h>=pad) || top>bottom) top=selBarY-gap-h;
    }
    if (moving) {
        if (hold) { left=selBarRect.left; top=selBarRect.top; }
        else {
            int buffer=uipx(38);
            bool preferAbove=IsRectEmpty(&selBarRect) ? (lastMy>=drag.y) : (lastMy<=(selBarRect.top+selBarRect.bottom)/2);
            int before=selBarY-buffer-h,after=selBarY+buffer;
            top=(preferAbove && before>=pad) || after>bottom ? before:after;
            // Place outside the selection whenever the edge is close enough.
            if (top==before && above>=pad && before-above<uipx(100)) top=std::min(top,above);
            if (top==after && below<=bottom && below-after<uipx(100)) top=std::max(top,below);
        }
    }
    top=std::clamp(top,pad,std::max(pad,bottom));
    selBarRect = {left, top, left + w, top + h};
    fill_round(dc, {left - 1, top - 1, left + w + 1, top + h + 1}, uipx(8), RGB(55, 65, 76));
    fill_round(dc, selBarRect, uipx(8), C_DARK);
    int x=left+inset, y0=top+uipx(4);
    for (const auto &item:items) {
        int id=item.id;
        if (id==28) {
            if (wrap) { y0+=row; x=left+inset; }
            else {
                int mid=x+(divider-spacing)/2;
                fill_rect(dc,{mid,y0+uipx(6),mid+uipx(1),y0+row-uipx(6)},C_BORDER);
                x+=divider;
            }
        }
        RECT r{x,y0+uipx(2),x+item.width,y0+row-uipx(2)};
        if (id>=10 && id<=13) {
            const char *name=colors[id-10];
            RECT dot=r;
            InflateRect(&dot,-uipx(5),-(int)((r.bottom-r.top-item.width+2*uipx(5))/2));
            fill_ellipse(dc,dot,note_color_ref(name));
            if (selection.color==name) {
                InflateRect(&dot,uipx(3),uipx(3));
                draw_ellipse(dc,dot,C_FG,uipx(2));
            }
        } else {
            COLORREF fg=C_FG;
            bool style=id==21 || id==25 || id==26 || id==27;
            if (style && selection.isHighlight()==(id==25 || id==27)) {
                fill_round(dc,r,uipx(6),RGB(52,70,82));
                int cy=r.bottom-uipx(4);
                fill_rect(dc,{r.left+uipx(9),cy,r.right-uipx(9),cy+uipx(2)},note_color_ref(selection.color));
            } else if (id==28) {
                fill_round(dc,r,uipx(6),markPressed ? RGB(113,192,177) : C_MINT);
                fg=C_DARK;
            } else if (id==22) fg=C_MINT;
            draw_text(dc,f,item.label,r,fg,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        }
        if (!moving) selButtons.push_back({r,id});
        x+=item.width+spacing;
    }
}

void ReaderWindow::paintBar(HDC dc) {
    if (!barShown) return;
    if (barMode == BarMode::Normal || barMode == BarMode::Find) {
        const bool find = barMode == BarMode::Find;
        auto &buttons = find ? findButtons : barButtons;
        auto &labels = find ? findLabels : barLabels;
        round_box(dc, find ? findBarRect : barRect, uipx(16), C_DARK, C_BORDER);
        for (auto r : {find ? keywordRect : pageInputRect, find ? rankRect : printInputRect})
            if (r.right > r.left) fill_round(dc, r, uipx(8), C_FIELD);
        const UINT center = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
        for (auto &[r,id] : buttons) {
            if (id==31 || (id==9 && originValid)) fill_round(dc,r,uipx(8),RGB(37,85,76));
            if (barEnabled(id) && PtInRect(&r,{lastMx,lastMy})) fill_round(dc,r,uipx(8),RGB(63,78,90));
            if (id == 11 || id == 26) drawIcon(dc,3,r,C_FG);
            if (id == 4 || id == 5) {
                bool available = barEnabled(id);
                draw_text(dc,ui_font(23,false,L"Segoe UI Symbol"),id == 4 ? L"↶" : L"↷",r,
                          available ? C_FG : RGB(115,129,139),center);
            }
            if (id == 6 || id == 7) {
                int x = (r.left+r.right)/2, y = (r.top+r.bottom)/2;
                int dx = uipx(4)*(id == 6 ? 1 : -1);
                for (int d : {-1,1}) draw_line(dc,x-dx,y,x+dx,y+d*uipx(8),C_FG,uipx(2));
            }
        }
        for (auto &[r,id,text] : labels) {
            COLORREF color = id < 0 ? RGB(141,155,165) : id == 1 || id == 23 ? C_MINT : id == 2 || id == 20 ? C_SUB :
                             id == 31 || text == L"继续搜索" ? C_MINT :
                             text == L"结束搜索" ? RGB(255,222,149) :
                             text == L"退出" ? RGB(255,208,198) : C_FG;
            int size = id == 1 || id == 2 ? 15 : text == L"↑" || text == L"↓" ? 22 : 17;
            draw_text(dc,ui_font(size),text,r,color,center);
        }
    } else if (barMode == BarMode::Resume) {
        resumeButtons.clear(); resumeLabels.clear();
        HFONT f = ui_font(16);
        struct B { int id; std::wstring t; };
        std::vector<B> bs = {{31, L"主菜单"}, {30, L"继续搜索"}, {23, L"返回原位"}, {24, L"从这里读"}, {32,L"结束搜索"}};
        int w = uipx(12);
        std::vector<int> widths;
        for (auto &b : bs) { int bw = text_width(dc, f, b.t) + uipx(20); widths.push_back(bw); w += bw + uipx(4); }
        int left = (viewW - w) / 2, top = viewH - uipx(64), h = uipx(50);
        resumeBarRect = {left, top, left + w, top + h};
        round_box(dc, resumeBarRect, uipx(18), C_DARK, RGB(61, 70, 80));
        int x = left + uipx(6);
        for (size_t i = 0; i < bs.size(); ++i) {
            RECT r = {x, top + uipx(4), x + widths[i], top + h - uipx(4)};
            resumeButtons.push_back({r, bs[i].id});
            resumeLabels.push_back({r, 0, bs[i].t});
            if (bs[i].id == 31) fill_round(dc,r,uipx(9),RGB(37,85,76));
            if (PtInRect(&r,{lastMx,lastMy})) fill_round(dc,r,uipx(9),RGB(63,78,90));
            draw_text(dc, f, bs[i].t, r, bs[i].id == 31 || bs[i].id == 23 ? C_MINT : bs[i].id==32 ? RGB(255,222,149) : C_FG, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            x += widths[i] + uipx(4);
        }
    }
}

double &ReaderWindow::listOffset() {
    if (panel == PanelKind::Notes) return notesPanelScroll;
    if (panel == PanelKind::Results) return resultsState.scroll;
    if (panel == PanelKind::History) return historyState.scroll;
    return panelScroll;
}

void ReaderWindow::scrollList(double to) {
    if (panel==PanelKind::Results) resultsState.browse();
    double &offset = listOffset();
    int old = (int)offset;
    offset = std::clamp(to, 0.0, (double)panelMax);
    if ((int)offset != old) {
        if (panel==PanelKind::Results) alignResultToView(offset>old);
        RECT dirty{panelRect.left + 2, panelTrack.top, panelRect.right - 2, panelTrack.bottom};
        InvalidateRect(hwnd, &dirty, FALSE);
    }
}

// Use the same viewport for drawing, hit testing and dragging. Resolve all
// pending navigation before deriving any row coordinates or click targets.
void ReaderWindow::layoutList(int top, int bottom, int content, int selected, int rowHeight) {
    int h = std::max(1, bottom - top);
    panelMax = std::max(0, content - h);
    double &offset = listOffset();
    if (revealPanelRow && selected >= 0 && rowHeight) {
        double y0 = (double)selected * rowHeight;
        offset = std::clamp(offset, y0 - std::max(0, h - rowHeight), y0);
    }
    revealPanelRow = false;
    offset = std::clamp(offset, 0.0, (double)panelMax);
    panelTrack = {panelRect.right - uipx(12), top, panelRect.right, bottom};
    panelGrip = {};
    if (!panelMax || h < 2) return;
    int thumb = std::min(h - 1, std::max(uipx(24), (int)((double)h*h/content)));
    panelScale = (double)panelMax / (h - thumb);
    int y0 = top + (int)std::lround(offset / panelScale);
    panelGrip = {panelTrack.left, y0, panelTrack.right, y0 + thumb};
}

static std::string areaKey(const Note &note,RECT r) {
    return note.id+note.rev+std::to_string(r.right-r.left)+"x"+std::to_string(r.bottom-r.top);
}
void ReaderWindow::drawArea(HDC dc,const Note &note,RECT r) {
    int w=r.right-r.left,h=r.bottom-r.top;
    if (w<=0 || h<=0) return;
    auto key=areaKey(note,r);
    auto &slot=areaThumbs[key];
    if (!slot) {
        slot=std::make_shared<AreaThumb>();
        std::weak_ptr<AreaThumb> weak=slot;
        runBg(2,[this,weak,id=note.id,w,h](PdfDoc &doc) {
            if (weak.expired() || !alive->load()) return;
            Img image;
            try {
                auto full=store().read_one(id);
                double span=0,height=0;
                for (auto &part:full.parts) for (auto &b:part.boxes) {
                    auto sz=doc.pages().at(part.page-1);
                    span=std::max(span,b[2]-b[0]);
                    height+=(b[3]-b[1])*sz.h/sz.w;
                }
                if (!(span>0 && height>0)) throw std::runtime_error("区域无效");
                double scale=std::min({w/span,h/height,10000.0});
                std::vector<Img> slices;
                for (auto &part:full.parts) for (auto &b:part.boxes) {
                    if (weak.expired() || !alive->load()) return;
                    auto im=doc.render_crop(part.page-1,b[0],b[1],b[2],b[3],scale);
                    image.w=std::max(image.w,im.w); image.h+=im.h;
                    if (image.h>h+64 || image.w>w+1) throw std::runtime_error("区域过大");
                    slices.push_back(std::move(im));
                }
                image.px.assign((size_t)image.w*image.h*4,255);
                int y=0;
                for (auto &im:slices) for (int j=0;j<im.h;++j,++y)
                    memcpy(image.px.data()+(size_t)y*image.w*4,im.px.data()+(size_t)j*im.w*4,im.w*4);
            } catch (...) { image={}; }
            if (weak.expired() || !alive->load()) return;
            auto fn=new std::function<void()>([this,weak,image=std::move(image)]() mutable {
                if (auto p=weak.lock()) {
                    p->image=std::move(image); p->ready=true;
                    if (panel==PanelKind::Notes) InvalidateRect(hwnd,&panelRect,FALSE);
                }
            });
            if (!PostMessageW(hwnd,BM_BG_TASK,0,(LPARAM)fn)) delete fn;
        });
    }
    fill_round(dc,r,uipx(5),RGB(47,59,68));
    auto &im=slot->image;
    if (im.empty()) draw_text(dc,ui_font(13),slot->ready ? L"无法预览 · 点击定位原文" : L"正在加载区域…",r,C_SUB,DT_CENTER|DT_SINGLELINE|DT_VCENTER);
    else {
        int x=r.left+(w-im.w)/2, y=r.top+(h-im.h)/2;
        draw_image(dc,im,{x,y,x+im.w,y+im.h},false);
    }
}

void ReaderWindow::layoutNoteRows(HDC dc, int width) {
    if (noteRows.size() == notesPanelItems.size() && noteRowWidth == width && noteRowDpi == uipx(96)) return;
#ifdef PDFSHELF_TEST
    ++noteLayouts;
#endif
    noteRows.clear();
    noteRowWidth = width;
    noteRowDpi = uipx(96);
    auto clipped = [](const std::wstring &s, size_t limit) {
        size_t end = std::min(s.size(), limit);
        int lines = 1;
        for (size_t i = 0; i < end; ++i)
            if (s[i] == L'\n' && ++lines > 4) { end = i; break; }
        if (end && end < s.size() && IS_HIGH_SURROGATE(s[end-1])) --end;
        return s.substr(0, end);
    };
    int y0 = 0;
    for (const auto &v : notesPanelItems) {
        bool memo = !trim_text(v.note).empty();
        auto title = u16(memo ? v.note : v.photos.empty() ? v.quote : "图片批注");
        auto quote = (memo || !v.photos.empty()) ? u16(v.quote) : L"";
        auto brief = clipped(title, 76), excerpt = clipped(quote, 65);
        NoteRow row{};
        row.top = y0;
        row.expanded = notesExpanded.count(v.id) > 0;
        row.hasMore = brief.size() < title.size() || excerpt.size() < quote.size();
        if (brief.size() < title.size()) brief += L"…";
        if (excerpt.size() < quote.size()) excerpt += L"…";
        row.title = wrap_lines(dc, ui_font(15,true), row.expanded ? title : brief, width-uipx(40));
        if (!quote.empty()) row.quote = wrap_lines(dc, ui_font(14), row.expanded ? quote : excerpt, width);
        row.height = uipx(48) + (int)row.title.size()*uipx(23) + (int)row.quote.size()*uipx(22);
        if (!v.photos.empty()) {
            row.photoSlot = std::min(uipx(90), (width+uipx(6))/(int)v.photos.size()-uipx(6));
            row.height += row.photoSlot + uipx(8);
        }
        if (v.kind == "area") row.height += uipx(144);
        y0 += row.height + uipx(8);
        noteRows.push_back(std::move(row));
    }
}

void ReaderWindow::paintPanel(HDC dc) {
    if (panel == PanelKind::None) return;
    refreshPanelGeometry();
    RECT pr = panelRect;
    panelTrack = panelGrip = {};
    panelMax = 0;
#ifdef PDFSHELF_TEST
    ++panelPaints;
#endif
    round_box(dc, pr, uipx(16), C_DARK, C_BORDER);
    int left = pr.left + uipx(10), right = pr.right - uipx(10);
    HFONT f13 = ui_font(15), f14 = ui_font(16), f12 = ui_font(14), f16b = ui_font(18, true);
    std::wstring title;
    switch (panel) {
        case PanelKind::Outline: title = L"章节目录"; break;
        case PanelKind::Thumbs: title = L"页面缩略图"; break;
        case PanelKind::Marks: title = L"本书书签"; break;
        case PanelKind::Notes: title = L"本书批注"; break;
        case PanelKind::Results: title = L"搜索结果"; break;
        case PanelKind::History: title = L"本书跳转记录"; break;
        default: break;
    }
    draw_text(dc, f16b, title, {pr.left + uipx(16), pr.top + uipx(6), right - uipx(30), pr.top + uipx(36)}, C_FG, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    RECT closeR = {right - uipx(38), pr.top + uipx(2), right, pr.top + uipx(40)};
    draw_text(dc, f14, L"✕", closeR, C_FG, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    panelHits.push_back({closeR, [this]() { hidePanel(); }});
    // tabs for nav panels
    int bodyTop = pr.top + uipx(40);
    if (panel == PanelKind::Outline || panel == PanelKind::Thumbs || panel == PanelKind::Marks) {
        struct T { const wchar_t *name; PanelKind k; };
        T tabs[] = {{L"目录", PanelKind::Outline}, {L"缩略图", PanelKind::Thumbs}, {L"书签", PanelKind::Marks}};
        int tx = pr.left + uipx(14);
        for (auto &t : tabs) {
            int tw = text_width(dc, f14, t.name) + uipx(26);
            RECT tr = {tx, bodyTop, tx + tw, bodyTop + uipx(34)};
            bool active = panel == t.k;
            if (active) fill_round(dc, {tr.left, tr.bottom - uipx(2), tr.right, tr.bottom}, uipx(1), C_MINT);
            draw_text(dc, f14, t.name, tr, active ? C_MINT : C_SUB, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            PanelKind target = t.k;
            panelHits.push_back({tr, [this, target]() { showPanel(target); }});
            tx += tw + uipx(4);
        }
        bodyTop += uipx(34);
    }
    // filter/search box (drawn behind child edit or placeholder)
    if (panel == PanelKind::Outline || panel == PanelKind::Thumbs || panel == PanelKind::Marks || panel == PanelKind::Notes) {
        RECT fr;
        if (panel == PanelKind::Notes) fr = {pr.left + uipx(12), pr.top + uipx(82), right - uipx(10), pr.top + uipx(110)};
        else fr = {pr.left + uipx(52), pr.top + uipx(76), right - uipx(12), pr.top + uipx(104)};
        panelInputRect = fr;
        draw_text(dc, f13, panel == PanelKind::Notes ? L"" : L"筛选", {pr.left + uipx(14), fr.top, fr.left - uipx(4), fr.bottom}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        round_box(dc, fr, uipx(4), C_FIELD, C_BORDER);
        if (panelInputMode && panelInput.hwnd && !panelInput.shown()) {
            std::wstring ph = panel == PanelKind::Notes ? L"搜索摘录和批注，空格分隔多个词" : panel == PanelKind::Thumbs ? L"PDF 页码或“印刷 12”" : L"输入关键词，空格分隔多个词";
            draw_text(dc, f13, ph, {fr.left + uipx(6), fr.top, fr.right - uipx(4), fr.bottom}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
    }
    if (panel == PanelKind::Outline) {
        int cy = pr.top + uipx(110);
        struct C { const wchar_t *label; int id; };
        C ctrls[] = {{L"全部折叠", 10}, {L"全部展开", 11}, {L"当前章节", 12}};
        outlineButtons.clear();
        int gap=uipx(6), cx=pr.left+uipx(12);
        int cw=(pr.right-cx-uipx(12)-gap*2)/3;
        bool branches=std::any_of(outline.filteredRows.begin(),outline.filteredRows.end(),
                                  [this](int i){return outline.expandable(i);});
        for (auto &c : ctrls) {
            RECT cr={cx,cy,cx+cw,cy+uipx(40)};
            int id=c.id;
            bool active=id==12 ? !outline.rows.empty() : branches;
            bool hot=active && PtInRect(&cr,{lastMx,lastMy});
            fill_round(dc,cr,uipx(8),hot ? RGB(61,92,94) : C_FIELD);
            draw_text(dc,f13,c.label,cr,active ? (id==12 ? C_MINT : C_FG) : RGB(132,146,157),
                      DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
            outlineButtons.push_back(cr);
            if (active) panelHits.push_back({cr, [this,id]() {
                if (id==12) {
                    if (!outline.filter.empty()) {
                        outline.filter.clear();
                        panelInput.setText(L"");
                        recompute_outline_filter(outline,outline.filter);
                    }
                    outline.focus=(int)outline_locate(outline,position());
                    for (int i=outline.parent[outline.focus];i>=0;i=outline.parent[i]) outline.folded.erase(i);
                } else {
                    auto &folds=outline.folds();
                    folds.clear();
                    if (id==10) for (int i : outline.filteredRows) if (outline.expandable(i)) folds.insert(i);
                }
                outline.rebuild();
                outline.centerFocus=outline.revealFocus=true;
                invalidate();
            }});
            cx+=cw+gap;
        }
        int footerH = uipx(34), footerY = pr.bottom - footerH;
        fill_round(dc, {pr.left + 1, footerY, pr.right - 1, pr.bottom - 1}, uipx(12), C_FIELD);
        std::wstring foot = !outline.loaded ? L"正在读取目录…" : (!outline.filteredRows.empty() ? (L"第 " + std::to_wstring(outline.rows[outline.focus].page) + L" 页  ·  " + u16(outline.rows[outline.focus].title)) : L"没有匹配的章节");
        if (outline.error) foot = L"目录读取失败，请关闭后重试";
        draw_text(dc, f12, foot, {pr.left + uipx(16), footerY, right - uipx(6), pr.bottom}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        int listTop = cy + uipx(48), listBottom = footerY - uipx(4);
        int rowH = uipx(42);
        if (outline.loaded && !outline.rows.empty()) {
            const auto &visRows=outline.visible;
            if (outline.revealFocus) {
                auto it=std::lower_bound(visRows.begin(),visRows.end(),outline.focus);
                if (it!=visRows.end() && *it==outline.focus) {
                    int top=(int)(it-visRows.begin())*rowH;
                    int room=std::max(0,listBottom-listTop-rowH);
                    if (outline.centerFocus) panelScroll=top-(room/(3*rowH))*rowH;
                    else panelScroll=std::clamp(panelScroll,(double)top-room,(double)top);
                }
                outline.centerFocus=outline.revealFocus=false;
            }
            int totalH = (int)visRows.size() * rowH;
            layoutList(listTop, listBottom, totalH);
            SaveDC(dc);
            IntersectClipRect(dc, pr.left + 2, listTop, pr.right - 2, listBottom);
            for (int k = (int)panelScroll/rowH; k < (int)visRows.size(); ++k) {
                int top = listTop + k * rowH - (int)panelScroll;
                if (top >= listBottom) break;
                int idx = visRows[k];
                const auto &r = outline.rows[idx];
                bool focus = idx == outline.focus;
                bool folded = outline.folds().count(idx) > 0;
                bool branch = outline.expandable(idx);
                if (focus) fill_round(dc, {pr.left+uipx(6),top,pr.right-uipx(13),top+rowH},uipx(8),RGB(48,79,75));
                int ax=left+std::clamp(r.level-1,0,5)*uipx(16);
                if (branch) {
                    RECT ar={ax,std::max(top,listTop),ax+uipx(40),std::min(top+rowH,listBottom)};
                    int x=ax+uipx(20), y=top+rowH/2;
                    bool hot=PtInRect(&ar,{lastMx,lastMy});
                    int a=uipx(hot ? 18 : 15);
                    fill_round(dc,{x-a,y-a,x+a,y+a},uipx(8),hot ? RGB(69,106,105) : C_FIELD);
                    int dx=uipx(6),dy=uipx(3);
                    for (int sign : {-1,1}) {
                        if (folded) draw_line(dc,x+dy,y,x-dy,y+sign*dx,C_MINT,uipx(2));
                        else draw_line(dc,x,y+dy,x+sign*dx,y-dy,C_MINT,uipx(2));
                    }
                    outlineButtons.push_back(ar);
                    panelHits.push_back({ar,[this,idx]() { toggleOutlineRow(idx); }});
                }
                int tx0 = ax + uipx(44);
                int pageW = uipx(46);
                RECT tr = {tx0, top, pr.right - uipx(12) - pageW, top + rowH};
                draw_text(dc, f13, u16(r.title), tr, focus ? C_MINT : C_FG, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                RECT prt = {pr.right - uipx(10) - pageW, top, pr.right - uipx(10), top + rowH};
                if (r.page) draw_text(dc, f12, std::to_wstring(r.page), prt, C_SUB, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                panelHits.push_back({{branch ? tx0 : pr.left+4, std::max(top,listTop), pr.right-uipx(12), std::min(top+rowH,listBottom)}, [this, idx]() {
                    outline.focus = idx;
                    if (outline.rows[idx].hasPos) { hidePanel(); go(outline.rows[idx].pos, nullptr, true, "目录"); }
                    else toggleOutlineRow(idx);
                }});
            }
            RestoreDC(dc, -1);
        } else {
            draw_text(dc, f13, outline.error ? L"目录读取失败，请关闭后重试" : L"正在读取目录…", {pr.left + uipx(14), listTop + uipx(20), pr.right - uipx(14), listTop + uipx(56)}, C_SUB, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    } else if (panel == PanelKind::Marks) {
        int listTop = pr.top + uipx(112), listBottom = pr.bottom - uipx(48), rowH = uipx(38);
        layoutList(listTop, listBottom, (int)marksState.items.size() * rowH, marksState.selected, rowH);
        SaveDC(dc); IntersectClipRect(dc, pr.left + 2, listTop, pr.right - 2, listBottom);
        for (int i = 0; i < (int)marksState.items.size(); ++i) {
            int top = listTop + i * rowH - (int)panelScroll;
            if (top + rowH < listTop || top > listBottom) continue;
            const auto &m = marksState.items[i];
            bool focus = i == marksState.selected;
            if (focus) fill_rect(dc, {pr.left + 4, top, pr.right - 4, top + rowH}, RGB(55, 85, 79));
            std::wstring name = u16(m.name);
            draw_text(dc, f13, name, {pr.left + uipx(14), top, pr.right - uipx(62), top + rowH}, focus ? C_MINT : C_FG, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            draw_text(dc, f12, std::to_wstring((int)m.p + 1), {pr.right - uipx(48), top, pr.right - uipx(10), top + rowH}, C_SUB, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            Bookmark bm = m;
            panelHits.push_back({{pr.left + 4, std::max(top,listTop), pr.right - 4, std::min(top + rowH,listBottom)}, [this, bm]() {
                hidePanel(); shutBar();
                Stop v{bm.p, bm.u, bm.z, "书签"};
                go(v.p, &v, true, "书签");
            }});
        }
        RestoreDC(dc, -1);
        if (marksState.items.empty()) draw_text(dc, f13, L"本书还没有书签，点击“添加当前位置”保存。", {pr.left + uipx(14), listTop + uipx(20), pr.right - uipx(14), listTop + uipx(56)}, C_SUB, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        RECT addR = {pr.left + uipx(14), pr.bottom - uipx(40), pr.left + uipx(154), pr.bottom - uipx(4)};
        fill_round(dc, addR, uipx(6), RGB(37, 85, 76));
        draw_text(dc, f13, L"添加当前位置", addR, C_MINT, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        panelHits.push_back({addR, [this]() { bookmarkHere(); }});
    } else if (panel == PanelKind::Thumbs) {
        paintThumbs(dc);
    } else if (panel == PanelKind::Results) {
        paintResults(dc);
    } else if (panel == PanelKind::History) {
        int listTop = pr.top + uipx(44), listBottom = pr.bottom - uipx(10), rowH = uipx(38);
        layoutList(listTop, listBottom, (int)historyState.stops.size() * rowH);
        SaveDC(dc); IntersectClipRect(dc, pr.left + 2, listTop, pr.right - 2, listBottom);
        for (int i = 0; i < (int)historyState.stops.size(); ++i) {
            int top = listTop + i * rowH - (int)historyState.scroll;
            if (top + rowH < listTop || top > listBottom) continue;
            auto &s = historyState.stops[i];
            int d = i - historyState.current;
            bool focus = d == 0;
            if (focus) fill_rect(dc, {pr.left + 4, top, pr.right - 4, top + rowH}, RGB(55, 85, 79));
            int n = (int)s.p + 1;
            int label = (labels.size() >= (size_t)n) ? labels[n - 1] : 0;
            std::wstring page = L"PDF " + std::to_wstring(n) + (label ? (L"  ·  印刷 " + std::to_wstring(label)) : L"");
            std::wstring side = d == 0 ? L"当前" : ((d < 0 ? L"后退" : L"前进") + std::to_wstring(std::abs(d)));
            std::wstring line = L"  " + side + L"    " + page + L"    " + std::to_wstring((int)std::lround(s.p * 100) % 100) + L"% 处    " + u16(s.reason) + L"   ×" + std::to_wstring(s.z / 100.0).substr(0, 3);
            draw_text(dc, f13, line, {pr.left + uipx(8), top, pr.right - uipx(8), top + rowH}, focus ? C_MINT : C_FG, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            int dist = d;
            panelHits.push_back({{pr.left + 4, std::max(top,listTop), pr.right - 4, std::min(top + rowH,listBottom)}, [this, dist, target=s]() {
                hidePanel();
                if (dist && originValid) {
                    // Preview the selected stop without consuming the user's history.
                    minimizeSearch();
                    go(target.p, &target, false);
                } else if (dist) back(dist > 0, std::abs(dist));
            }});
        }
        RestoreDC(dc, -1);
    } else if (panel == PanelKind::Notes) {
        // Top bar: visibility + count
        draw_text(dc, f13, showInk ? L"隐藏批注" : L"显示批注", {pr.right - uipx(146), pr.top + uipx(3), pr.right - uipx(50), pr.top + uipx(39)}, C_MINT, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        panelHits.push_back({{pr.right - uipx(146), pr.top + uipx(3), pr.right - uipx(50), pr.top + uipx(39)}, [this]() { toggleInk(!showInk); }});
        // count + filter
        draw_text(dc, f12, notesPanelLoaded ? std::to_wstring(notesPanelTotal) + L" 条" : L"加载中…", {pr.left + uipx(14), pr.top + uipx(54), pr.left + uipx(120), pr.top + uipx(78)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        RECT filtR = {pr.right - uipx(90), pr.top + uipx(42), pr.right - uipx(12), pr.top + uipx(80)};
        draw_text(dc, f13, notesPanelKindFilter=="star" ? L"★ 重点 ▾" : (!notesPanelKindFilter.empty() || !notesPanelColorFilter.empty()) ? L"筛选 •" : L"筛选", filtR, C_MINT, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        panelHits.push_back({filtR, [this, filtR]() {
            RECT wr; GetWindowRect(hwnd, &wr);
            std::vector<MenuItem> items = {{400, L"全部"}, {407,L"★ 重点",notesPanelKindFilter=="star"}, {401, L"有笔记"}, {402, L"链接"}, {403, L"图片"}, {404, L"高亮"}, {405, L"下划线"}, {406, L"区域"}, {0, L"", false, false, true}};
            items.insert(items.end(), {{420,L"所有颜色",notesPanelColorFilter.empty()}, {421,L"金黄",notesPanelColorFilter=="gold"},
                {422,L"薄荷绿",notesPanelColorFilter=="mint"}, {423,L"天蓝",notesPanelColorFilter=="sky"}, {424,L"玫红",notesPanelColorFilter=="rose"}});
            int cmd = popup_menu(hwnd, wr.left + filtR.right, wr.top + filtR.bottom, items);
            if (cmd >= 420 && cmd <= 424) {
                static const char *colors[]={"","gold","mint","sky","rose"};
                notesPanelColorFilter=colors[cmd-420];
                refreshNotesPanel(); invalidate();
            }
            if (cmd >= 400 && cmd <= 407) {
                if (cmd == 400) notesPanelColorFilter.clear();
                notesPanelKindFilter = cmd == 400 ? "" : cmd == 401 ? "memo" : cmd == 402 ? "url" : cmd == 403 ? "photos" : cmd == 404 ? "highlight" : cmd == 405 ? "line" : cmd==407 ? "star" : "area";
                refreshNotesPanel(); invalidate();
            }
        }});
        // footer buttons
        int footY = pr.bottom - uipx(40);
        fill_rect(dc, {pr.left + 8, footY - uipx(4), pr.right - 8, footY - uipx(3)}, RGB(57, 69, 77));
        int bx = pr.left + uipx(12);
        auto footBtn = [&](const std::wstring &t, std::function<void()> fn) {
            int w = text_width(dc, f13, t) + uipx(14);
            RECT r = {bx, footY, bx + w, footY + uipx(34)};
            draw_text(dc, f13, t, r, C_MINT, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            panelHits.push_back({r, std::move(fn)});
            bx += w + uipx(2);
        };
        if (!undo.empty()) footBtn(L"撤销", [this]() { undoNote(); });
        if (exporting) {
            footBtn(L"取消导出", [this]() { if (exportCancel) exportCancel->store(true); });
        } else {
            footBtn(L"导出全书批注", [this, pr]() {
                RECT wr; GetWindowRect(hwnd, &wr);
                std::vector<MenuItem> items = {{410, L"Markdown (.md)"}, {411, L"PDF (.pdf)"}};
                int cmd = popup_menu(hwnd, wr.left + pr.left + uipx(120), wr.top + pr.bottom - uipx(48), items);
                if (cmd == 410) startExport(".md");
                else if (cmd == 411) startExport(".pdf");
            });
        }
        int listTop = pr.top + uipx(116), listBottom = footY - uipx(8);
        if (notesPanelStart > 0) {
            RECT r = {pr.left + uipx(12), listTop, pr.right - uipx(12), listTop + uipx(24)};
            draw_text(dc, f13, L"  ↑ 前面还有 " + std::to_wstring(notesPanelStart) + L" 条", r, C_MINT, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            panelHits.push_back({r, [this]() { refreshNotesPanel(std::max(0, notesPanelStart - 60)); invalidate(); }});
        }
        if (notesPanelStart > 0) listTop += uipx(28);
        int remaining = notesPanelTotal - notesPanelStart - (int)notesPanelItems.size();
        if (remaining > 0) {
            RECT r = {pr.left + uipx(12), listBottom - uipx(24), pr.right - uipx(12), listBottom};
            draw_text(dc, f13, L"  ↓ 后面还有 " + std::to_wstring(remaining) + L" 条", r, C_MINT, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            panelHits.push_back({r, [this]() { refreshNotesPanel(notesPanelStart + (int)notesPanelItems.size()); invalidate(); }});
            listBottom -= uipx(28);
        }
        int tx = pr.left + uipx(14), tw = pr.right - pr.left - uipx(38);
        HFONT mf = ui_font(15,true);
        layoutNoteRows(dc, tw);
        if (centerPanelNote) {
            for (size_t i = 0; i < noteRows.size(); ++i)
                if (notesPanelItems[i].id == notesPanelAnchor) notesPanelScroll = noteRows[i].top - uipx(30);
            centerPanelNote = false;
        }
        int content = noteRows.empty() ? 0 : noteRows.back().top + noteRows.back().height + uipx(8);
        layoutList(listTop, listBottom, content);
        SaveDC(dc);
        IntersectClipRect(dc, pr.left + 2, listTop, pr.right - 2, listBottom);
        std::set<std::string> visibleAreas;
        size_t firstListHit = panelHits.size();
        for (int i = 0; i < (int)noteRows.size(); ++i) {
            const auto &v = notesPanelItems[i];
            const auto &row = noteRows[i];
            int cardTop = listTop + row.top - (int)notesPanelScroll;
            if (cardTop >= listBottom) break;
            if (cardTop + row.height > listTop) {
                int cardH = row.height, photoSlot = row.photoSlot;
                bool expanded = row.expanded, hasMore = row.hasMore;
                if (v.id == notesPanelAnchor) fill_rect(dc, {pr.left + 4, cardTop, pr.right - 4, cardTop + cardH}, RGB(40, 67, 62));
                int yy = cardTop + uipx(6);
                for (auto &ln : row.title) { draw_text(dc, mf, ln, {tx, yy, tx + tw-uipx(40), yy + uipx(23)}, C_FG, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS); yy += uipx(23); }
                RECT star{tx+tw-uipx(36),cardTop,tx+tw,cardTop+uipx(34)};
                draw_text(dc,ui_font(21,false,L"Segoe UI Symbol"),v.starred ? L"★" : L"☆",star,v.starred ? RGB(255,211,94) : C_SUB,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
                if (v.kind=="area") {
                    if (row.title.empty()) {
                        draw_text(dc,f13,L"区域批注",{tx,yy,tx+tw-uipx(40),yy+uipx(23)},C_FG,DT_LEFT|DT_VCENTER|DT_SINGLELINE);
                        yy+=uipx(23);
                    }
                    int bottom=cardTop+uipx(142)+(int)row.title.size()*uipx(23);
                    RECT region{tx,yy+uipx(6),tx+tw,bottom};
                    if (region.bottom>listTop && region.top<listBottom) {
                        visibleAreas.insert(areaKey(v,region));
                        drawArea(dc,v,region);
                    }
                    yy=bottom+uipx(8);
                }
                if (!row.quote.empty()) {
                    for (auto &ln : row.quote) { draw_text(dc, f12, ln, {tx, yy, tx + tw, yy + uipx(22)}, RGB(195, 207, 211), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS); yy += uipx(22); }
                    yy += uipx(3);
                }
                RECT body{tx, std::max(listTop,cardTop), tx + tw, std::min(listBottom,yy)};
                panelHits.push_back({body,[this,i]() { notePanelAction(1,i); }});
                if (!v.photos.empty()) {
                    drawPhotos(dc, v, tx, yy, photoSlot); yy += photoSlot + uipx(8);
                }
                panelHits.push_back({star,[this,i]() {
                    if (i<(int)notesPanelItems.size()) toggleStar(notesPanelItems[i]);
                }});
                int metaY = yy;
                RECT dotR = {tx, metaY + uipx(11), tx + uipx(12), metaY + uipx(23)};
                fill_ellipse(dc, dotR, note_color_ref(v.color));
                int label = (v.first > 0 && labels.size() >= (size_t)v.first) ? labels[v.first - 1] : 0;
                std::wstring pgt = L"PDF " + std::to_wstring(v.first) + (v.last != v.first ? L"–" + std::to_wstring(v.last) : L"");
                if (label && v.last > 0 && labels.size() >= (size_t)v.last && labels[v.last - 1]) pgt = L"印刷 " + std::to_wstring(label) + (v.last != v.first ? L"–" + std::to_wstring(labels[v.last - 1]) : L"") + L" · " + pgt;
                if (hiddenNotes.count(v.id)) pgt=L"已隐藏 · "+pgt;
                draw_text(dc, f12, pgt + L" · " + (v.filled ? L"区域高亮" : page_kind_name(v.kind)), {tx + uipx(16), metaY, pr.right-uipx(hasMore ? 192 : 150), metaY + uipx(34)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                int lx = pr.right - uipx(hasMore ? 190 : 148);
                auto smallAction = [&](const std::wstring &t, std::function<void()> fn) -> int {
                    int w = text_width(dc, f12, t) + uipx(12);
                    RECT r = {lx, metaY, lx + w, metaY + uipx(34)};
                    draw_text(dc, f12, t, r, C_MINT, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    panelHits.push_back({r, std::move(fn)});
                    lx += w + uipx(4);
                    return w;
                };
                smallAction(L"定位原文", [this, i]() { notePanelAction(1, i); });
                if (hasMore) smallAction(expanded ? L"收起" : L"展开", [this, i]() { notePanelAction(2, i); });
                smallAction(L"更多", [this, i, lx, metaY]() {
                    if (i >= 0 && i < (int)notesPanelItems.size()) {
                        POINT pt{lx, metaY + uipx(34)};
                        ClientToScreen(hwnd, &pt);
                        notesMoreMenu(notesPanelItems[i], pt.x, pt.y);
                    }
                });
            }
        }
        bool trimAreas=areaThumbs.size()>12;
        std::erase_if(areaThumbs,[&](auto &v){
            return (!v.second->ready || trimAreas) && !visibleAreas.count(v.first);
        });
        for (size_t k=firstListHit; k<panelHits.size(); ++k) {
            RECT &r = panelHits[k].first;
            r.top = std::max<LONG>(r.top,listTop);
            r.bottom = std::min<LONG>(r.bottom,listBottom);
        }
        if (notesPanelItems.empty()) {
            bool filtered = !notesPanelFilter.empty() || !notesPanelKindFilter.empty() || !notesPanelColorFilter.empty();
            auto message = !notesPanelLoaded ? L"正在读取批注…" : notesPanelError ? L"批注读取失败，请关闭面板后重试。" :
                           filtered ? L"没有符合条件的批注。" : L"选中文字即可高亮或写批注。";
            draw_text(dc, f13, message, {tx, listTop + uipx(20), tx + tw, listTop + uipx(56)}, C_SUB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        RestoreDC(dc, -1);
    }
    if (!IsRectEmpty(&panelGrip))
        fill_round(dc, {pr.right-uipx(8), panelGrip.top, pr.right-uipx(3), panelGrip.bottom}, uipx(2), RGB(110,126,136));
}

void ReaderWindow::paint(HDC dc) {
    starHits.clear();
    paintPage(dc);
    if (!fastDrag && !frontLow && (frontSeq == renderReqSeq || coversView()) && hasPageOverlay()) paintOverlay(dc);
    paintScrollbar(dc);
    if (panel != PanelKind::None) { panelHits.clear(); paintPanel(dc); }
    paintCards(dc);
    paintSelectionBar(dc);
    if (barShown) paintBar(dc);
    if (barShown && barMode==BarMode::Normal && zoomOpen) paintZoom(dc);
    paintTip(dc);
}

// ---------------- input ----------------
int ReaderWindow::barHit(int mx, int my) { return button_at(barButtons,{mx,my}); }
int ReaderWindow::findHit(int mx, int my) { return button_at(findButtons,{mx,my}); }
int ReaderWindow::resumeHit(int mx, int my) { return button_at(resumeButtons,{mx,my}); }

enum class CardAction { None, Close, Next, Star, Edit, Photo, Url, CopyUrl, Expand };
static CardAction card_action(const PreviewCard &c, POINT pt, int &photo) {
    if (PtInRect(&c.btnClose,pt)) return CardAction::Close;
    if (c.hits.size()>1 && PtInRect(&c.btnNext,pt)) return CardAction::Next;
    if (PtInRect(&c.btnStar,pt)) return CardAction::Star;
    if (PtInRect(&c.btnEdit,pt)) return CardAction::Edit;
    for (int k=0; k<(int)c.photoRects.size() && k<(int)c.photos.size(); ++k)
        if (PtInRect(&c.photoRects[k],pt)) { photo=k; return CardAction::Photo; }
    if (!c.url.empty() && PtInRect(&c.btnUrl,pt)) return CardAction::Url;
    if (!c.url.empty() && PtInRect(&c.btnCopyUrl,pt)) return CardAction::CopyUrl;
    return c.autoCard ? CardAction::Expand : CardAction::None;
}
int ReaderWindow::panelActionAt(POINT pt) const {
    for (int i=(int)panelHits.size()-1; i>=0; --i)
        if (PtInRect(&panelHits[i].first,pt)) return i;
    return -1;
}

// Follow mouseDown order. A blank part of an overlay consumes the hit too.
// Only nullptr allows the page beneath to supply a cursor or hover highlight.
LPCWSTR ReaderWindow::overlayCursor(POINT pt) {
    if (pt.x >= viewW) return extent > 0 && H > thumbHeight() ? IDC_HAND : IDC_ARROW;
    if (barShown) {
        if (barMode == BarMode::Normal && zoomOpen && PtInRect(&zoomRect,pt)) {
            for (int i=0;i<3;++i)
                if (PtInRect(&zoomBtns[i],pt) && zoomEnabled(i)) return IDC_HAND;
            return IDC_ARROW;
        }
        if (barMode == BarMode::Normal && PtInRect(&barRect,pt)) {
            int id=barHit(pt.x,pt.y);
            return id && barEnabled(id) ? IDC_HAND : IDC_ARROW;
        }
        if (barMode == BarMode::Find && PtInRect(&findBarRect,pt))
            return findHit(pt.x,pt.y) ? IDC_HAND : IDC_ARROW;
        if (barMode == BarMode::Resume && PtInRect(&resumeBarRect,pt))
            return resumeHit(pt.x,pt.y) ? IDC_HAND : IDC_ARROW;
    }
    for (auto it=cards.rbegin();it!=cards.rend();++it) {
        if (!PtInRect(&it->rect,pt)) continue;
        int photo=-1;
        return card_action(*it,pt,photo)!=CardAction::None ? IDC_HAND : IDC_ARROW;
    }
    if (selection.active && cards.empty() && PtInRect(&selBarRect,pt))
        return button_at(selButtons,pt) ? IDC_HAND : IDC_ARROW;
    if (panel!=PanelKind::None && PtInRect(&panelRect,pt)) {
        if (panelInputMode && PtInRect(&panelInputRect,pt)) return IDC_IBEAM;
        if (panel==PanelKind::Thumbs) {
            const auto &t=thumbsState;
            if (t.maxScroll>0 && PtInRect(&t.track,pt)) return IDC_HAND;
            if (PtInRect(&t.grid,pt)) return thumbAt(pt.x,pt.y)>=0 ? IDC_HAND : IDC_ARROW;
        }
        if (!IsRectEmpty(&panelGrip) && PtInRect(&panelTrack,pt)) return IDC_HAND;
        return panelActionAt(pt)>=0 ? IDC_HAND : IDC_ARROW;
    }
    return nullptr;
}
LPCWSTR ReaderWindow::cursorAt(POINT pt) {
    if (drag.mode==DragMode::Text) return IDC_IBEAM;
    if (drag.mode==DragMode::Area) return IDC_CROSS;
    if (drag.mode==DragMode::Pan) return IDC_SIZEALL;
    if (panelScrolling || draggingSlider) return IDC_HAND;
    auto hover=[&](const std::string &id) {
        if (id!=hoverNote) { hoverNote=id; invalidate(); }
    };
    if (auto cursor=overlayCursor(pt)) { hover({}); return cursor; }
    if (cropMode) { hover({}); return IDC_CROSS; }
    if (panel!=PanelKind::None || (barShown && (barMode==BarMode::Normal || (barMode==BarMode::Find && originValid))) ||
        edges.empty() || !count || pageWidth<=0) { hover({}); return IDC_ARROW; }
    if (auto id=starAt(pt)) { hover(*id); return IDC_HAND; }
    int p=index(y+pt.y);
    if (p<0 || p>=(int)heights.size() || p>=(int)edges.size() || heights[p]<=0) { hover({}); return IDC_ARROW; }
    double u=(pt.x-x)/(double)pageWidth, v=(y+pt.y-edges[p])/(double)heights[p];
    if (auto n=noteAt(pt)) { hover(n->id); return IDC_HAND; }
    hover({});
    auto layer=layers.find(p);
    if (layer==layers.end()) return IDC_ARROW;
    for (const auto &lk:layer->second.links)
        if (lk.a<=u && u<=lk.x && lk.b<=v && v<=lk.y) return IDC_HAND;
    if (!selection.active && cards.empty() && GetKeyState(VK_SHIFT)>=0 &&
        GetKeyState(VK_CONTROL)>=0 && GetKeyState(VK_MENU)>=0 && GetKeyState(VK_MBUTTON)>=0 &&
        illustrationAt(p,u,v,true)) return IDC_HAND;
    int line,ch;
    return GetKeyState(VK_MBUTTON)>=0 && GetKeyState(VK_SHIFT)>=0 &&
           pdf_pick(layer->second.lines,u,v,true,line,ch) ? IDC_IBEAM : IDC_ARROW;
}
bool ReaderWindow::cardsMouseDown(int mx, int my) {
    for (int i = (int)cards.size() - 1; i >= 0; --i) {
        auto &c = cards[i];
        if (!PtInRect(&c.rect, {mx, my})) continue;
        int k=-1;
        auto action=card_action(c,{mx,my},k);
        if (action==CardAction::Close) {
            cards.erase(cards.begin()+i);
            invalidate();
            if (cards.empty()) later(TM_AUTO,120,[this]() { autoNotes(); });
            return true;
        }
        if (action==CardAction::Next) {
            int next = (c.idx+1) % (int)c.hits.size();
            openNotePreview(c.hits[next],c.x,c.y,false,c.hits);
            return true;
        }
        if (action==CardAction::Star) { toggleStar(c.full); return true; }
        if (action==CardAction::Edit) { Note n = c.full; closeCards(); editNoteDraft(n, false, SelectionState{}); return true; }
        if (action==CardAction::Photo) {
            Note n = c.full;
            if (c.autoCard) openNotePreview(n.id,c.x,c.y,false);
            showPhoto(n,k); return true;
        }
        if (action==CardAction::Url) { openUrl(c.url); return true; }
        if (action==CardAction::CopyUrl) { copyText(c.url,L"网址已复制"); return true; }
        if (action==CardAction::Expand) { auto id = c.noteId; openNotePreview(id,c.x,c.y,false); }
        return true;
    }
    return false;
}
bool ReaderWindow::selectionBarHit(int mx, int my) {
    if (selBarRect.right <= selBarRect.left) return false;
    if (!PtInRect(&selBarRect, {mx, my})) return false;
    if (int id=button_at(selButtons,{mx,my})) {
        if (id >= 10 && id <= 13) {
            selection.color = id == 10 ? "gold" : id == 11 ? "mint" : id == 12 ? "sky" : "rose";
            InvalidateRect(hwnd,&selBarRect,FALSE);
            return true;
        }
        if (id==21 || id==25 || id==26 || id==27) {
            selection.chooseStyle(id==25 || id==27);
            InvalidateRect(hwnd,&selBarRect,FALSE);
            return true;
        }
        if (id==28) {
            markPressed=true;
            SetCapture(hwnd);
            InvalidateRect(hwnd,&selBarRect,FALSE);
            return true;
        }
        if (id == 20) { copySelection(true); return true; }
        if (id == 22) { SelectionState sel = selection; editNoteDraft(Note{}, true, sel); return true; }
        if (id == 23) { copySelection(false); return true; }
        if (id == 24) { searchSelection(); return true; }
    }
    return true;
}
// Check both the original command and the current geometry. A layout
// change must never transfer a hold to a different command.
bool ReaderWindow::canRepeat(int id) {
    if (!barShown || closed || hidden || !IsWindowEnabled(hwnd)) return false;
    POINT pt{lastMx,lastMy};
    if (id==ZoomOut || id==ZoomIn)
        return barMode==BarMode::Normal && zoomOpen && zoomEnabled(id-ZoomOut) &&
               PtInRect(&zoomBtns[id-ZoomOut],pt);
    if (id==SmallerTiles || id==LargerTiles)
        return panel==PanelKind::Thumbs && PtInRect(&thumbsState.controls[id-SmallerTiles],pt) &&
               (id==SmallerTiles ? thumbsState.columns<4 : thumbsState.columns>1);
    if (id==21 || id==22)
        return barMode==BarMode::Find && originValid && hits.size()>1 && findHit(pt.x,pt.y)==id;
    if (barMode!=BarMode::Normal || barHit(pt.x,pt.y)!=id) return false;
    if (id==4 || id==5) return !originValid && barEnabled(id);
    return (id==6 && currentPage()>0) || (id==7 && currentPage()+1<count);
}
void ReaderWindow::pressButton(int id, bool hold) {
    if (!canRepeat(id)) return;
    if (hold) {
        SetCapture(hwnd);
        if (GetCapture()==hwnd) {
            heldButton=id;
            cancelTimer(TM_HIDE_BAR);
        }
    }
    switch (id) {
        case ZoomOut: case ZoomIn:
            zoomBy(id==ZoomOut?-10:10);
            InvalidateRect(hwnd,&zoomRect,FALSE);
            break;
        case SmallerTiles: case LargerTiles: thumbResize(id==SmallerTiles?1:-1); break;
        case 4: case 5: back(id==5); break;
        case 6: case 7: turn(id==6?-1:1); break;
        case 21: case 22: stepHit(id==21?-1:1); break;
    }
    if (heldButton==id && canRepeat(id)) {
        const bool paging=id==6 || id==7;
        int interval=paging ? pagePeriodMs : (id==ZoomOut || id==ZoomIn) ? 65 : 105;
        later(TM_BUTTON_REPEAT,hold ? (paging ? holdDelayMs : 360) : interval,[this](){repeatButton();});
    }
}
void ReaderWindow::repeatButton() {
    if (!heldButton) return;
    if (GetCapture()!=hwnd || !canRepeat(heldButton)) { stopButton(); return; }
    if ((heldButton==6 || heldButton==7) && !pageReady(time_now_s())) {
        later(TM_BUTTON_REPEAT,32,[this](){repeatButton();});
        return;
    }
    pressButton(heldButton,false);
}
void ReaderWindow::stopButton() {
    if (!heldButton) return;
    heldButton=0;
    cancelTimer(TM_BUTTON_REPEAT);
    if (GetCapture()==hwnd) ReleaseCapture();
    scheduleBarHide();
}
bool ReaderWindow::panelMouseDown(int mx, int my, bool middle) {
    if (panel == PanelKind::None) return false;
    if (!PtInRect(&panelRect, {mx, my})) return false;
    // A click can arrive before WM_PAINT after scrolling, filtering or
    // changing groups. Resolve it against the current rows and actions.
    if (GetUpdateRect(hwnd, nullptr, FALSE)) UpdateWindow(hwnd);
    if (panelInputMode && PtInRect(&panelInputRect,{mx,my})) {
        panelInput.focus(); invalidate(); return true;
    }
    if (panel == PanelKind::Thumbs) {
        auto &t=thumbsState;
        for (int i=0;i<2;++i) if (PtInRect(&t.controls[i],{mx,my})) {
            pressButton(SmallerTiles+i,!middle);
            return true;
        }
        if (PtInRect(&t.track,{mx,my}) && t.maxScroll>0) {
            panelScrolling=true;
            if (!PtInRect(&t.grip,{mx,my}))
                thumbScroll((my-t.grid.top-(t.grip.bottom-t.grip.top)/2)*panelScale);
            panelDragY=my; panelDragScroll=panelScroll; SetCapture(hwnd);
            return true;
        }
        if (PtInRect(&t.grid,{mx,my})) {
            int k=thumbAt(mx,my);
            if (k>=0) thumbActivate(k);
            return true;
        }
    }
    if (!IsRectEmpty(&panelGrip) && PtInRect(&panelTrack, {mx,my})) {
        if (panel==PanelKind::Results) resultsState.browse();
        if (!PtInRect(&panelGrip, {mx,my}))
            scrollList((my - panelTrack.top - (panelGrip.bottom-panelGrip.top)/2) * panelScale);
        panelScrolling = true;
        panelDragY = my;
        panelDragScroll = listOffset();
        SetCapture(hwnd);
        return true;
    }
    if (int i=panelActionAt({mx,my}); i>=0) {
        auto fn=panelHits[i].second; // callback may clear panelHits
        fn();
    }
    return true;
}
void ReaderWindow::panelMouseWheel(int delta) {
    if (panel==PanelKind::Thumbs) {
        thumbWheel(delta);
        return;
    }
    // Only static lists interrupt the shared wheel timer here. thumbWheel
    // keeps the next frame scheduled while accumulating same-direction input.
    cancelTimer(TM_WHEEL);
    double step = uipx(panel == PanelKind::Outline ? 42 : 54);
    scrollList(listOffset() - delta * step / WHEEL_DELTA);
}
void ReaderWindow::keyDownInPanel(WPARAM w) {
    if (panel == PanelKind::Thumbs) { thumbKey(w); return; }
    if (panel == PanelKind::Outline) {
        const auto &rows=outline.visible;
        if (rows.empty()) return;
        int k=outline.focus;
        auto it=std::lower_bound(rows.begin(),rows.end(),k);
        if (it==rows.end() || *it!=k) return;
        bool branch=outline.expandable(k), folded=outline.folds().count(k)>0;
        if (w==VK_DOWN && it+1!=rows.end()) outline.focus=*(it+1);
        else if (w==VK_UP && it!=rows.begin()) outline.focus=*(it-1);
        else if (w==VK_RETURN) {
            if (outline.rows[k].hasPos) { hidePanel(); go(outline.rows[k].pos,nullptr,true,"目录"); }
            else toggleOutlineRow(k);
            return;
        } else if (w==VK_RIGHT && branch) {
            if (folded) toggleOutlineRow(k);
            else if (it+1!=rows.end()) outline.focus=*(it+1);
        } else if (w==VK_LEFT) {
            if (branch && !folded) toggleOutlineRow(k);
            else if (outline.parent[k]>=0) outline.focus=outline.parent[k];
        } else if (w==VK_SPACE) toggleOutlineRow(k);
        else if (w==VK_ESCAPE) hidePanel();
        if (outline.focus!=k) { outline.revealFocus=true; invalidate(); }
    } else if (panel == PanelKind::Marks) {
        if (marksState.items.empty()) return;
        if (w == VK_DOWN || w == VK_UP) {
            revealPanelRow = true;
            marksState.selected = std::max(0, std::min((int)marksState.items.size() - 1, marksState.selected + (w == VK_DOWN ? 1 : -1)));
            invalidate();
        } else if (w == VK_RETURN) {
            int i = marksState.selected;
            if (i >= 0 && i < (int)marksState.items.size()) {
                Bookmark bm = marksState.items[i];
                hidePanel(); Stop v{bm.p, bm.u, bm.z, "书签"}; go(v.p, &v, true, "书签");
            }
        } else if (w == VK_ESCAPE) hidePanel();
    } else if (panel == PanelKind::Results) {
        navigateResults(w);
    } else if (panel == PanelKind::History) {
        if (w == VK_ESCAPE) hidePanel();
    } else if (panel == PanelKind::Notes) {
        if (w == VK_ESCAPE) hidePanel();
        else if (w == VK_DOWN || w == VK_UP) scrollList(notesPanelScroll + (w == VK_DOWN ? 1 : -1)*uipx(40));
        else if (w == VK_HOME || w == VK_END) scrollList(w == VK_HOME ? 0 : panelMax);
        else if (w == VK_PRIOR || w == VK_NEXT) {
            int step = std::max<int>(1, panelTrack.bottom - panelTrack.top - uipx(24));
            scrollList(notesPanelScroll + (w == VK_NEXT ? step : -step));
        }
    }
}

void ReaderWindow::mouseDown(int mx, int my, bool middle, WPARAM w) {
    stopButton();
    lastMx = mx; lastMy = my;
    if (!ready && !front) return;
    cancelBarReveal();
    thumbStop();
    cancelTimer(TM_WHEEL);
    SetFocus(hwnd);
    // The track remains live even when a panel or toolbar is open.
    if (mx >= viewW && !middle && extent > 0) {
        if (originValid) minimizeSearch();
        else if (barShown || panel != PanelKind::None) shutBar();
        int th = thumbHeight();
        if (H <= th) return;
        double preciseTop = (double)y / std::max(1LL, extent - viewH - 8) * (H - th);
        int ty = (int)preciseTop;
        bool grabbed = my >= ty && my < ty + th;
        thumbOffset = grabbed ? my - ty : th / 2;
        // One track pixel may span a whole viewport in a long book.
        // Preserve the exact anchor across reversals, tapering to zero at
        // the ends so that the first and last pixels remain reachable.
        thumbRemainder = grabbed ? preciseTop - ty : 0;
        thumbAnchor = ty;
        drag.mode = DragMode::Slider;
        previewTime = time_now_s();
        draggingSlider = true;
        drag.y = my;
        SetCapture(hwnd);
        if (!grabbed) sliderMoveTo((double)(my - thumbOffset) / (H - th));
        return;
    }
    if (zoomOpen && barShown && barMode==BarMode::Normal) {
        POINT pt{mx,my};
        if (PtInRect(&zoomRect,pt)) {
            for (int i=0;i<3;++i) if (PtInRect(&zoomBtns[i],pt)) {
                if (i==2) {
                    zoomOpen=false; overBar=false; scheduleBarHide();
                    zoomBy(100-z); invalidate();
                } else pressButton(ZoomOut+i,!middle);
                break;
            }
            return;
        }
        if (barHit(mx,my)!=8) { zoomOpen=false; invalidate(); }
    }
    // toolbar first
    if (barShown && barMode == BarMode::Normal && PtInRect(&barRect, {mx, my})) {
        // A return click can precede WM_MOUSEMOVE and beat a pending hide.
        trackBarPointer(mx,my,HTCLIENT);
        int hit = barHit(mx, my);
        if (hit) {
            switch (hit) {
                case 1: showPanel(panel == PanelKind::Outline || panel == PanelKind::Thumbs || panel == PanelKind::Marks ? panel : (lastNav == L"缩略图" ? PanelKind::Thumbs : lastNav == L"书签" ? PanelKind::Marks : PanelKind::Outline)); break;
                case 2: showPanel(PanelKind::Notes); break;
                case 4: case 5: case 6: case 7: pressButton(hit,!middle); break;
                case 8: zoomMenu(); break;
                case 9: openSearch(); break;
                case 32: finishSearch(SearchExit::Cancel); break;
                case 10: moreMenu(); break;
                case 11: shutBar(); break;
                case 12: onClose(); break;
            }
        }
        return;
    }
    if (barShown && barMode == BarMode::Find && PtInRect(&findBarRect, {mx, my})) {
        int hit = findHit(mx, my);
        if (hit) {
            switch (hit) {
                case 20: showPanel(PanelKind::Results); break;
                case 21: case 22:
                    if (hits.size()==1) stepHit(1);
                    else pressButton(hit,!middle);
                    break;
                case 23: finishSearch(SearchExit::Return); break;
                case 24: finishSearch(SearchExit::ReadHere); break;
                case 32: finishSearch(SearchExit::Cancel); break;
                case 25: moreMenu(); break;
                case 26: minimizeSearch(); break;
                case 31: mainMenu(); break;
                case 27: onClose(); break;
            }
        }
        return;
    }
    if (barShown && barMode == BarMode::Resume && PtInRect(&resumeBarRect, {mx, my})) {
        int hit = resumeHit(mx, my);
        if (hit == 31) mainMenu();
        else if (hit == 30) openSearch();
        else if (hit == 23) finishSearch(SearchExit::Return);
        else if (hit == 24) finishSearch(SearchExit::ReadHere);
        else if (hit == 32) finishSearch(SearchExit::Cancel);
        return;
    }
    if (!cards.empty() && cardsMouseDown(mx, my)) return;
    bool dismissing=!cards.empty() || selection.active;
    if (!cards.empty()) closeCards();
    if (selection.active && GetUpdateRect(hwnd,nullptr,FALSE)) UpdateWindow(hwnd);
    if (selection.active && PtInRect(&selBarRect, {mx, my})) {
        if (!middle) selectionBarHit(mx,my);
        return;
    }
    if (panel != PanelKind::None) {
        if (PtInRect(&panelRect, {mx, my})) { panelMouseDown(mx, my, middle); return; }
        // shutBar also closes the panel and preserves search navigation.
        shutBar();
        return;
    }
    if (barShown) {
        // paper click dismisses a pinned/visible toolbar
        if (barMode == BarMode::Normal) { shutBar(); return; }
        if (barMode == BarMode::Find && originValid) {
            Stop st = currentState();
            bool same = std::abs(origin.p - st.p) < 0.0008 && std::abs(origin.u - st.u) < 0.001 && origin.z == st.z;
            if (!same || !searchTerm.empty()) minimizeSearch();
            else finishSearch(SearchExit::Return);
            return;
        }
    }
    if (selection.active) { selection.active = false; selBarRect={}; selButtons.clear(); invalidate(); }
    if (!middle && !(w & MK_SHIFT)) if (auto id=starAt({mx,my})) {
        auto note=*id;
        openNotePreview(note,mx,my,false);
        return;
    }
    Stop st = currentState();
    (void)st;
    int p = index(y + my);
    double uu = (mx - x) / (double)pageWidth;
    double vv = (y + my - edges[p]) / (double)heights[p];
    drag = DragState{};
    selBarRect={}; selButtons.clear();
    drag.x = mx; drag.y = my; drag.sx = x; drag.sy = (double)y; drag.began = GetTickCount64();
    drag.middle = middle;
    bool shift = (w & MK_SHIFT) != 0;
    int sl = 0, sc = 0;
    bool textStart = false;
    if (!cropMode && !middle && !shift) {
        auto it = layers.find(p);
        if (it != layers.end()) textStart = pdf_pick(it->second.lines, uu, vv, true, sl, sc);
    }
    if (cropMode) drag.mode = DragMode::Area;
    else if (textStart) { drag.mode = DragMode::Text; drag.textStart = true; drag.startPage = p; drag.startLine = sl; drag.startChar = sc; }
    else drag.mode = DragMode::Pan;
    drag.startPage = p; drag.startLine = sl; drag.startChar = sc; drag.startU = uu; drag.startV = vv;
    drag.dismissed = dismissing || middle || shift;
    drag.plainLeft = !drag.dismissed && !cropMode && !(w & (MK_CONTROL | MK_MBUTTON | MK_RBUTTON)) &&
                     GetKeyState(VK_MENU)>=0;
    if (cropMode || textStart)
        selection.color=annotationColors.initial(cropMode,cropMode?"sky":"gold");
    SetCapture(hwnd);
    if (drag.mode==DragMode::Text) {
        drag.includeTables = (w & MK_CONTROL) != 0;
        lastMx=mx; lastMy=my;
        later(TM_TEXT_HOLD,400,[this]() {
            if (drag.mode!=DragMode::Text || drag.moved || GetCapture()!=hwnd) return;
            drag.moved=true;
            mouseMove(lastMx,lastMy);
        });
    }
    // Prepare the existing bounded scroll buffer during a stationary hold.
    // Quick clicks, text selection and an already covered view cost nothing.
    if (drag.mode == DragMode::Pan && !coversView() && ready && !restoring) {
        later(TM_AHEAD, 110, [this]() {
            if (drag.mode == DragMode::Pan && !drag.moved && !coversView() &&
                GetCapture() == hwnd && !hidden && !switching && !restoring)
                request(false, -1, true);
        });
    }
}
void ReaderWindow::mouseDblClick(int mx, int my) { mouseDown(mx, my, false, 0); }

void ReaderWindow::panTo(int mx, int my) {
    if (drag.mode != DragMode::Pan || !drag.moved || hidden || closed) return;
    lastPanTime = time_now_s();
    const int dx = mx - drag.x, dy = my - drag.y;
    if (pageWidth > viewW) moveTo((long long)drag.sy - dy, (int)drag.sx + dx);
    else moveTo((long long)drag.sy - dy);
}

void ReaderWindow::selectionEdge(int my) {
    const int margin=uipx(24);
    drag.edgeStep=std::clamp(my<margin ? my-margin : std::max(0,my-viewH+margin),-uipx(42),uipx(42));
    if (!drag.edgeStep) {
        if (timers.count(TM_EDGE)) cancelTimer(TM_EDGE);
        return;
    }
    // High-rate pointer reports update the step without postponing the tick.
    if (timers.count(TM_EDGE)) return;
    later(TM_EDGE,15,[this]() {
        if (drag.mode!=DragMode::Text && drag.mode!=DragMode::Area) return;
        int step=(drag.edgeStep+(drag.edgeStep>0?1:-1))/2;
        long long target=std::clamp(y+step,0LL,std::max(0LL,extent-viewH-8));
        if (target==y) return;
        moveTo(target);
        mouseMove(lastMx,lastMy);
    });
}

void ReaderWindow::mouseMove(int mx, int my) {
    if (barShown && drag.mode == DragMode::None) {
        auto hover = [&](const RECT &r) {
            if (PtInRect(&r,{mx,my}) != PtInRect(&r,{lastMx,lastMy})) InvalidateRect(hwnd,&r,FALSE);
        };
        if (zoomOpen) for (auto &r : zoomBtns) hover(r);
        if (panel == PanelKind::Outline) for (auto &r : outlineButtons) hover(r);
        if (panel == PanelKind::Thumbs) {
            for (auto &r : thumbsState.controls) hover(r);
            if (thumbAt(mx,my)!=thumbAt(lastMx,lastMy)) InvalidateRect(hwnd,&thumbsState.grid,FALSE);
        }
        const auto &buttons = barMode == BarMode::Find ? findButtons :
                              barMode == BarMode::Resume ? resumeButtons : barButtons;
        for (const auto &button : buttons) hover(button.first);
    }
    lastMx = mx; lastMy = my;
    if (heldButton && !canRepeat(heldButton)) stopButton();
    if (drag.mode == DragMode::Slider) {
        if (my == drag.y) return;
        drag.y = my;
        int th = thumbHeight();
        int travel = std::max(1, H - th), pos = my - thumbOffset;
        double weight = pos==thumbAnchor ? 1.0 : pos<thumbAnchor ?
            (double)pos/std::max(1,thumbAnchor) : (double)(travel-pos)/std::max(1,travel-thumbAnchor);
        double f = (pos + thumbRemainder*std::clamp(weight,0.,1.))/travel;
        sliderMoveTo(std::max(0.0, std::min(1.0, f)));
        return;
    }
    if (panelScrolling) {
        int delta = my - (int)panelDragY;
        if (panel==PanelKind::Thumbs) { thumbScroll(panelDragScroll + delta * panelScale); return; }
        scrollList(panelDragScroll + delta * panelScale);
        return;
    }
    if (!trackingMouse) {
        TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd, 0};
        trackingMouse = TrackMouseEvent(&t) != FALSE;
    }
    trackBarPointer(mx, my, HTCLIENT);
    if (drag.mode == DragMode::Pan) {
        if (!drag.moved) {
            int dx = mx - drag.x, dy = my - drag.y;
            if (dx * dx + dy * dy < 16) return;
            drag.moved = true;
            cancelTimer(TM_AHEAD);
            SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));
            // Refresh the sampling budget only when crossing displays or
            // after a display mode change. Do not query it per mouse event.
            HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            if (monitor != panMonitor) {
                panMonitor = monitor;
                MONITORINFOEXW info{}; info.cbSize = sizeof(info);
                DEVMODEW mode{}; mode.dmSize = sizeof(mode);
                int hz = 60;
                if (GetMonitorInfoW(monitor, &info) &&
                    EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode))
                    hz = (int)mode.dmDisplayFrequency;
                panInterval = 1.0 / (2 * std::clamp(hz, 60, 120));
            }
            panTo(mx, my);
            return;
        }
        // Show the first delta immediately, then sample the latest absolute
        // position. Never enqueue a frame for each high-rate mouse report.
        if (panTimer.armed) return;
        double wait = lastPanTime + panInterval - time_now_s();
        if (wait >= .001 && panTimer.arm(wait)) return;
        panTo(mx, my);
        return;
    }
    if (drag.mode == DragMode::Text || drag.mode == DragMode::Area) {
        if (!drag.moved) {
            int dx = mx - drag.x, dy = my - drag.y;
            if (dx * dx + dy * dy < 16) return;
            drag.moved = true;
        }
        int p = index(y + my);
        double uu = (mx - x) / (double)pageWidth;
        double vv = (y + my - edges[p]) / (double)heights[p];
        if (std::abs(p-drag.startPage)>=100) { cancelTimer(TM_EDGE); return; }
        selectionEdge(my);
        decltype(selection.parts) next;
        if (drag.mode == DragMode::Area) {
            double x1 = std::max(0.0, std::min(1.0, std::min((double)drag.startU, uu)));
            double x2 = std::max(0.0, std::min(1.0, std::max((double)drag.startU, uu)));
            int p1 = std::min(drag.startPage, p), p2 = std::max(drag.startPage, p);
            double start = std::clamp((double)drag.startV, 0.0, 1.0);
            double end = std::clamp(vv, 0.0, 1.0);
            if (p < drag.startPage || (p == drag.startPage && end < start)) std::swap(start, end);
            for (int n = p1; n <= p2; ++n) {
                double t = n == p1 ? start : 0.0;
                double b = n == p2 ? end : 1.0;
                if (x1 < x2 && t < b) next.push_back({n + 1, {{{x1, t, x2, b}}}});
            }
            selection.kind = "area"; selection.areaFilled = true; selection.quote.clear();
        } else {
            auto it = layers.find(p);
            int el = 0, ec = 0;
            if (it != layers.end() && pdf_pick(it->second.lines, uu, vv, false, el, ec)) {
                if (drag.endPage==p && drag.endLine==el && drag.endChar==ec) {
                    if (selection.active && !holdSelectionBar()) invalidate();
                    return;
                }
                int p1 = std::min(drag.startPage, p), p2 = std::max(drag.startPage, p);
                bool all = true;
                for (int n = p1; n <= p2; ++n) if (!layers.count(n)) { all = false; break; }
                if (all) {
                    drag.endPage=p; drag.endLine=el; drag.endChar=ec;
                    std::vector<std::span<const PdfLine>> mono;
                    for (int n = p1; n <= p2; ++n) mono.push_back(layers[n].lines);
                    std::pair<int, std::pair<int, int>> a{drag.startPage - p1, {drag.startLine, drag.startChar}};
                    std::pair<int, std::pair<int, int>> b{p - p1, {el, ec}};
                    PdfSelection ps = pdf_select(mono, a, b, !drag.includeTables);
                    // adjust page numbers because pdf_select uses base 0
                    for (auto &part : ps.parts) part.first += p1;
                    next = std::move(ps.parts);
                    selection.quote = std::move(ps.quote);
                    selection.kind = "highlight";
                } else return;
            } else return;
        }
        invalidateSelectionChange(next);
        selection.parts=std::move(next);
        selection.active=!selection.parts.empty();
        // Under sustained input WM_PAINT may stay behind mouse messages.
        double now=time_now_s();
        if (now-drag.lastSelectionPaint>=1./120 && GetUpdateRect(hwnd,nullptr,FALSE)) {
            drag.lastSelectionPaint=now;
            UpdateWindow(hwnd);
        }
        return;
    }
}

void ReaderWindow::mouseUp(int mx, int my, bool leftRelease) {
    cancelTimer(TM_EDGE);
    if (drag.mode == DragMode::Slider || draggingSlider) {
        if (my != drag.y) mouseMove(mx, my);
        drag.mode = DragMode::None;
        sliderDone();
        if (GetCapture() == hwnd) ReleaseCapture();
        return;
    }
    if (panelScrolling) {
        if (panel==PanelKind::Thumbs) {
            thumbScroll(panelDragScroll+(my-(int)panelDragY)*panelScale);
            cancelTimer(TM_PANEL_SCROLL);
            InvalidateRect(hwnd,&panelRect,FALSE);
        } else scrollList(panelDragScroll + (my-panelDragY)*panelScale);
        panelScrolling = false; ReleaseCapture(); return;
    }
    if (drag.mode == DragMode::Pan && drag.moved &&
        (panTimer.armed || mx != lastMx || my != lastMy)) {
        panTimer.cancel();
        lastMx = mx; lastMy = my;
        panTo(mx, my);
    }
    if ((drag.mode==DragMode::Text || drag.mode==DragMode::Area) &&
        (mx!=lastMx || my!=lastMy)) mouseMove(mx,my);
    if (drag.mode == DragMode::None) { ReleaseCapture(); return; }
    DragMode mode = drag.mode;
    bool moved = drag.moved;
    bool dismissed = drag.dismissed;
    const bool clickImage = leftRelease && drag.plainLeft && GetCapture()==hwnd &&
                            std::hypot(mx-drag.x,my-drag.y)<4 && mx>=0 && mx<viewW && my>=0 && my<viewH;
    drag.mode = DragMode::None;
    cancelTimer(TM_EDGE);
    ReleaseCapture();
    if (mode == DragMode::Pan && (moved || dismissed)) return;
    if (moved) {
        if (selection.active && !selection.parts.empty()) {
            cropMode = false;
            selBarRect={}; selButtons.clear();
            selBarX = std::max(0, std::min(viewW, mx));
            selBarY = std::max(0, std::min(viewH, my));
            invalidate();
        } else if (mode == DragMode::Area) {
            say(L"请拖出有宽度和高度的区域，或按 Esc 取消");
        } else {
            later(TM_AUTO, 650, [this]() { autoNotes(); });
        }
        return;
    }
    if (cropMode) { say(L"请按住左键拖动框选 · Esc 取消"); return; }
    // simple click: note preview? link?
    int p = index(y + my);
    double uu = (mx - x) / (double)pageWidth, vv = (y + my - edges[p]) / (double)heights[p];
    std::vector<std::string> hits;
    if (auto n=noteAt({mx,my},&hits)) {
        openNotePreview(n->id,mx,my,false,std::move(hits));
        return;
    }
    if (dismissed) return; // A light dismiss must not follow a link or pin the bar.
    auto lit = layers.find(p);
    if (lit != layers.end()) {
        for (auto &lk : lit->second.links) if (lk.a <= uu && uu <= lk.x && lk.b <= vv && vv <= lk.y) {
            if (lk.page >= 0 && lk.page < count) {
                double target = lk.page + (lk.yfrac > 0 ? lk.yfrac : 0);
                go(target, nullptr, true, "链接");
            } else if (!lk.uri.empty()) openUrl(lk.uri);
            return;
        }
    }
    if (GetTickCount64() - drag.began <= 420) {
        // An image can have a selectable text overlay. Resolve a short click
        // only after drag, crop, dismissal, annotation and link handling.
        if (clickImage && p==drag.startPage && drag.sx==x && drag.sy==y) {
            const auto *box=illustrationAt(p,uu,vv,true);
            if (box && box==illustrationAt(p,drag.startU,drag.startV,true)) {
                openIllustration(p,*box);
                return;
            }
        }
        later(TM_TAP, 240, [this]() {
            if (drag.mode == DragMode::None && !originValid && panel == PanelKind::None && cards.empty() && !selection.active && !cropMode && barMode == BarMode::Normal) {
                showBar(true);
            }
        });
    }
}

void ReaderWindow::mouseWheel(int delta, int sx, int sy, WPARAM w) {
    POINT pt{sx, sy}; ScreenToClient(hwnd, &pt);
    if (draggingSlider || panelScrolling) return;
    if (zoomOpen && PtInRect(&zoomRect,pt)) return;
    if (panel != PanelKind::None && PtInRect(&panelRect, pt)) {
        panelMouseWheel(delta);
        return;
    }
    if (barShown && (PtInRect(barMode == BarMode::Normal ? &barRect : barMode == BarMode::Find ? &findBarRect : &resumeBarRect, pt))) return;
    if (!cards.empty()) {
        for (auto &c : cards) if (!c.autoCard && !(w & MK_CONTROL) && c.overflow() && PtInRect(&c.rect,pt)) {
            c.wheelRest -= delta * 3;
            c.firstLine = std::clamp(c.firstLine + c.wheelRest / WHEEL_DELTA,0,c.overflow());
            c.wheelRest %= WHEEL_DELTA;
            InvalidateRect(hwnd,&c.rect,FALSE);
            return;
        }
        closeCards();
    }
    // Wheel scrolling works on the paper, so release the toolbar page-number
    // inputs: otherwise their caret keeps blinking and syncInputs() skips them,
    // leaving the displayed page number frozen while scrolling.
    if (pageInput.focused || printInput.focused) SetFocus(hwnd);
    thumbStop();
    wheel(delta, (w & MK_CONTROL) != 0, pt.x, pt.y);
}

void ReaderWindow::keyDown(WPARAM w, bool repeat) {
    if (edges.empty()) return;
    bool ctrl = GetKeyState(VK_CONTROL) < 0;
    bool alt = GetKeyState(VK_MENU) < 0;
    bool shift = GetKeyState(VK_SHIFT) < 0;
    if (draggingSlider) {
        if (w == VK_ESCAPE) {
            drag.mode = DragMode::None;
            sliderDone();
            if (GetCapture() == hwnd) ReleaseCapture();
        }
        return;
    }
    if (!ctrl && !alt && !cards.empty() && !cards.back().autoCard && cards.back().overflow()) {
        auto &c = cards.back();
        int next = c.firstLine;
        if (w == VK_DOWN || w == VK_UP) next += w == VK_DOWN ? 1 : -1;
        else if (w == VK_NEXT || w == VK_PRIOR) next += w == VK_NEXT ? c.visible : -c.visible;
        else if (w == VK_HOME || w == VK_END) next = w == VK_HOME ? 0 : c.overflow();
        else next = INT_MAX;
        if (next != INT_MAX) {
            c.firstLine = std::clamp(next,0,c.overflow());
            InvalidateRect(hwnd,&c.rect,FALSE); return;
        }
    }
    if (w == VK_ESCAPE) {
        if (zoomOpen) { zoomOpen=false; overBar=PtInRect(&barRect,{lastMx,lastMy}); scheduleBarHide(); invalidate(); return; }
        if (!cards.empty()) { closeCards(); selection.active = false; invalidate(); }
        else if (panel != PanelKind::None) hidePanel();
        else if (cropMode || selection.active || drag.mode==DragMode::Text) {
            cropMode = false; cancelTimer(TM_EDGE); cancelTimer(TM_TEXT_HOLD); drag.mode = DragMode::None;
            if (GetCapture()==hwnd) ReleaseCapture();
            selection.active = false; invalidate();
        } else if (barShown && barMode == BarMode::Normal) shutBar();
        else if (originValid) finishSearch(SearchExit::Return);
        else if (full) toggleFull();
        return;
    }
    if (!alt && !ctrl && (w == VK_TAB || w == VK_F6)) { mainMenu(); return; }
    if (originValid && barMode != BarMode::Normal && panel == PanelKind::None && (w == VK_UP || w == VK_DOWN)) { stepHit(w == VK_UP ? -1 : 1); return; }
    if ((panel == PanelKind::Thumbs || panel == PanelKind::Notes || panel==PanelKind::Results) && !alt && !ctrl &&
        (w==VK_HOME || w==VK_END || w==VK_PRIOR || w==VK_NEXT)) { keyDownInPanel(w); return; }
    if (panel != PanelKind::None && !alt && !ctrl &&
        (w == VK_UP || w == VK_DOWN || w == VK_LEFT || w == VK_RIGHT || w == VK_SPACE || w == VK_RETURN)) {
        keyDownInPanel(w); return;
    }
    if (w == VK_F12) { showPanel(PanelKind::Outline); return; }
    if (ctrl && (w == 'G' || w == 'g')) {
        if (shift && (!labelsReady || labels.empty())) { say(L"本书暂无可用的印刷页码"); return; }
        mainMenu();
        auto &field = shift ? printInput : pageInput;
        field.focus(); field.selectAll();
        return;
    }
    if (ctrl && (w == 'F' || w == 'f')) { openSearch(); return; }
    if (alt && (w == VK_LEFT || w == VK_RIGHT)) { back(w == VK_RIGHT); return; }
    if (w == VK_BACK) { back(shift); return; }
    if (ctrl && w=='W') { onClose(); return; }
    if (ctrl && w=='C') {
        if (!cards.empty() && !cards.back().autoCard) {
            const auto &note=cards.back().full;
            if (!note.note.empty()) copyText(note.note,L"批注已复制");
            else if (!note.quote.empty()) copyText(note.quote,L"摘录已复制");
            else say(L"请打开图片后复制");
        } else if (selection.active) copySelection(false);
        return;
    }
    if (ctrl && shift && (w == 'A' || w == 'a')) { showPanel(PanelKind::Notes); return; }
    if (ctrl && (w == 'A' || w == 'a')) {
        int p = currentPage();
        auto it = layers.find(p);
        if (it != layers.end() && !it->second.lines.empty()) {
            std::vector<std::span<const PdfLine>> mono{it->second.lines};
            int last = (int)it->second.lines.size() - 1;
            auto ps = pdf_select(mono, {0, {0, 0}}, {0, {last, 100000}});
            for (auto &part : ps.parts) part.first += p;
            selection.parts = std::move(ps.parts); selection.quote = std::move(ps.quote); selection.kind = "highlight";
            selection.color = annotationColors.initial(false,"gold"); selection.active = !selection.parts.empty();
            selBarX = viewW / 2; selBarY = viewH / 2;
            invalidate();
        }
        return;
    }
    if (ctrl && (w == 'B' || w == 'b')) { bookmarkHere(); return; }
    if (ctrl && w=='Z') {
        if (selection.active || cropMode) {
            say(L"当前选区尚未保存，按 Esc 取消选择"); return;
        }
        undoNote(); return;
    }
    if (ctrl && (w == 'H' || w == 'h')) { if (shift) { goShelf = true; onClose(); } else { if (panel == PanelKind::History) hidePanel(); else showPanel(PanelKind::History); } return; }
    if (ctrl && (w == '0' || w == VK_NUMPAD0)) { layout(viewW, viewH, 100, std::nullopt); return; }
    if (ctrl && (w == VK_OEM_PLUS || w == VK_ADD || w == VK_OEM_MINUS || w == VK_SUBTRACT)) { zoomBy((w == VK_OEM_PLUS || w == VK_ADD) ? 10 : -10); return; }
    if (w == VK_SPACE || w == VK_F11) { if (!ctrl) toggleFull(); return; }
    // Route panels, search, edits and history first. Bit 30 distinguishes
    // typematic events from deliberate taps, including quick reversals.
    if (w==VK_PRIOR || w==VK_NEXT || (!ctrl && (w==VK_LEFT || w==VK_RIGHT))) {
        const double now=time_now_s();
        if (repeat && (w!=pagingKey || now<nextKeyPage || !pageReady(now))) return;
        pagingKey=w;
        nextKeyPage=now+(repeat ? pagePeriodMs : holdDelayMs)*.001;
    }
    if (w == VK_LEFT || w == VK_RIGHT) {
        if (ctrl) return;
        turn(w == VK_RIGHT ? 1 : -1); return;
    }
    if (w == VK_PRIOR || w == VK_NEXT || w == VK_UP || w == VK_DOWN) {
        if (w == VK_PRIOR || w == VK_NEXT) { if (originValid) minimizeSearch(); else shutBar(); }
        cancelTimer(TM_WHEEL);
        long long dy = (w == VK_UP || w == VK_DOWN) ? (w == VK_DOWN ? 60 : -60) : (long long)(viewH * 0.9) * ((w == VK_PRIOR) ? -1 : 1);
        moveTo(y + dy);
        return;
    }
    if (w == VK_HOME) { go(0, nullptr, true, "首页"); return; }
    if (w == VK_END) { go(count - 0.0001, nullptr, true, "末页"); return; }
    if (w == VK_DELETE) return;
    if (panel != PanelKind::None) keyDownInPanel(w);
}

void ReaderWindow::onTimer(UINT_PTR id) {
    KillTimer(hwnd, id);
    auto it = timers.find(id);
    if (it == timers.end()) return;
    auto fn = std::move(it->second);
    timers.erase(it);
    if (fn) fn();
}

static LRESULT CALLBACK reader_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    ReaderWindow *rw = (ReaderWindow *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)l;
        rw = (ReaderWindow *)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)rw);
        rw->hwnd = h;
        return DefWindowProcW(h, msg, w, l);
    }
    if (!rw) return DefWindowProcW(h, msg, w, l);
    switch (msg) {
#ifdef PDFSHELF_TEST
        case WM_APP + 92: return probe_cursor(h,l);
#endif
        case WM_SETCURSOR:
            if (set_client_cursor(h,w,l,[&](POINT pt) { return rw->cursorAt(pt); })) return TRUE;
            break;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps; HDC hdc = BeginPaint(h, &ps);
            int pw = std::max(1, rw->W), ph = std::max(1, rw->H);
            // With no overlay the page and scrollbar occupy disjoint areas.
            // Avoid a second full-screen copy while panning the plain page.
            bool direct = rw->coversView() && !rw->fastDrag && !rw->badgeShown && !rw->barShown &&
                          rw->cards.empty() && rw->tipText.empty() && rw->panel == PanelKind::None &&
                          !rw->hasPageOverlay() && !rw->switching && rw->viewH == ph;
            if (direct) {
                rw->starHits.clear();
                rw->paintPage(hdc);
                rw->paintScrollbar(hdc);
            } else {
                rw->bb.ensure(hdc, pw, ph, true);
                int saved = SaveDC(rw->bb.dc);
                auto r = ps.rcPaint;
                IntersectClipRect(rw->bb.dc, r.left, r.top, r.right, r.bottom);
                auto pr=rw->panelRect;
                // Each card has an opaque background. A picture tick need not
                // upload the page, re-tint highlights or rebuild hit targets.
                bool pictureOnly=!rw->barShown && !rw->selection.active && rw->tipText.empty() &&
                    std::any_of(rw->cards.begin(),rw->cards.end(),[&](auto &card) {
                        auto b=card.rect;
                        return r.left>b.left && r.top>b.top && r.right<b.right && r.bottom<b.bottom;
                    });
                if (pictureOnly) rw->paintCards(rw->bb.dc);
                else if (rw->panel!=PanelKind::None && r.left>=pr.left && r.right<=pr.right &&
                    r.top>=pr.top && r.bottom<=pr.bottom && rw->cards.empty() && !rw->zoomOpen &&
                    rw->tipText.empty() && !rw->selection.active) {
                    rw->panelHits.clear();
                    rw->paintPanel(rw->bb.dc);
                } else rw->paint(rw->bb.dc);
                RestoreDC(rw->bb.dc, saved);
                BitBlt(hdc,r.left,r.top,r.right-r.left,r.bottom-r.top,rw->bb.dc,r.left,r.top,SRCCOPY);
            }
#ifdef PDFSHELF_TEST
            if (!rw->frontLow && rw->front && (rw->frontSeq == rw->renderReqSeq || rw->coversView())) {
                int px = rw->bufferLeft - rw->sourceX;
                long long py = rw->frontTop + rw->sourceY;
                if (rw->seenY!=py || rw->seenX!=px || rw->seenWidth!=rw->bufferWidth) {
                    double now = time_now_s();
                    if (rw->lastPositionTime) rw->longestGap=std::max(rw->longestGap,now-rw->lastPositionTime);
                    rw->lastPositionTime=now; ++rw->positions;
                    rw->seenX=px; rw->seenY=py; rw->seenWidth=rw->bufferWidth;
                }
            }
            if (rw->paintedSeq != rw->frontSeq || rw->paintedX != rw->sourceX || rw->paintedY != rw->sourceY) {
                rw->paintedTop = rw->frontTop + rw->sourceY;
                rw->paintedX = rw->sourceX; rw->paintedY = rw->sourceY;
                rw->paintedSeq = rw->frontSeq; ++rw->paintedFrames;
            }
#endif
            EndPaint(h, &ps);
            // Timers, Escape or a click can replace the control under a
            // stationary pointer. Never change a child or another window's cursor.
            if (rw->trackingMouse && !GetCapture() && GetForegroundWindow()==h &&
                PtInRect(&ps.rcPaint,{rw->lastMx,rw->lastMy})) {
                POINT pt{};
                if (GetCursorPos(&pt) && WindowFromPoint(pt)==h && ScreenToClient(h,&pt) &&
                    PtInRect(&ps.rcPaint,pt))
                    SetCursor(LoadCursorW(nullptr,rw->cursorAt(pt)));
            }
            return 0;
        }
        case WM_PRINTCLIENT: case WM_PRINT:
            rw->bb.ensure((HDC)w,rw->W,rw->H,true);
            rw->paint(rw->bb.dc);
            BitBlt((HDC)w,0,0,rw->W,rw->H,rw->bb.dc,0,0,SRCCOPY);
            return 0;
        case WM_SIZE:
            rw->stopButton();
            rw->onSize(LOWORD(l), HIWORD(l));
            if (rw->bb.dc) { /* resized on next paint */ }
            return 0;
        case WM_GETMINMAXINFO: ((MINMAXINFO *)l)->ptMinTrackSize = {uipx(600), uipx(420)}; return 0;
        case WM_CTLCOLOREDIT: { LRESULT r; if (edit_ctlcolor(w, l, r)) return r; break; }
        case WM_COMMAND: {
            if (HIWORD(w) == EN_CHANGE) { notify_edit_change(l); return 0; }
            break;
        }
        case WM_MOUSEMOVE: rw->mouseMove(GET_X_LPARAM(l), GET_Y_LPARAM(l)); return 0;
        case WM_NCMOUSEMOVE: {
            if (!rw->full && IsZoomed(h)) {
                if (!rw->trackingCaption) {
                    TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE | TME_NONCLIENT, h, 0};
                    rw->trackingCaption = TrackMouseEvent(&t) != FALSE;
                }
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ScreenToClient(h, &pt);
                rw->trackBarPointer(pt.x, pt.y, (int)w);
            }
            break; // DefWindowProc owns the system buttons and title bar.
        }
        case WM_MOUSELEAVE: rw->leaveBarRegion(false); return 0;
        case WM_NCMOUSELEAVE: rw->leaveBarRegion(true); break;
        case WM_ENABLE:
            if (!w) rw->stopButton();
            if (w) rw->schedulePictures(); else rw->cancelTimer(TM_PICTURE);
            break;
        case WM_ACTIVATE:
            if (LOWORD(w) != WA_INACTIVE) break;
            rw->overBar = false;
            rw->scheduleBarHide();
            [[fallthrough]];
        case WM_KILLFOCUS: rw->zoomRemainder=0; [[fallthrough]];
        case WM_CANCELMODE: case WM_ENTERSIZEMOVE: case WM_NCLBUTTONDOWN:
        case WM_NCRBUTTONDOWN: case WM_NCLBUTTONDBLCLK:
            rw->pagingKey=0;
            rw->stopButton();
            rw->cancelBarReveal();
            if (rw->draggingSlider && GetCapture()==h) ReleaseCapture();
            break;
        case WM_LBUTTONDOWN: {
            rw->pagingKey=0;
            const auto before = rw->barMode;
            rw->mouseDown(GET_X_LPARAM(l), GET_Y_LPARAM(l), false, w);
            rw->changedToolsOnClick = before != rw->barMode;
            return 0;
        }
        case WM_LBUTTONDBLCLK:
            // Ignore the second press on a replacement toolbar, but keep
            // consecutive previous/next-result presses fully responsive.
            if (!rw->changedToolsOnClick) rw->mouseDblClick(GET_X_LPARAM(l), GET_Y_LPARAM(l));
            return 0;
        case WM_MBUTTONDOWN: rw->mouseDown(GET_X_LPARAM(l), GET_Y_LPARAM(l), true, w); return 0;
        case WM_LBUTTONUP: case WM_MBUTTONUP: {
            if (rw->heldButton) {
                rw->trackBarPointer(GET_X_LPARAM(l),GET_Y_LPARAM(l),HTCLIENT);
                rw->stopButton();
                return 0;
            }
            if (rw->markPressed) {
                bool commit = msg==WM_LBUTTONUP && GetCapture()==h && rw->selection.active &&
                    button_at(rw->selButtons,{GET_X_LPARAM(l),GET_Y_LPARAM(l)})==28;
                rw->markPressed=false;
                if (GetCapture()==h) ReleaseCapture();
                InvalidateRect(h,&rw->selBarRect,FALSE);
                if (commit) rw->addSelectionNote();
                return 0;
            }
            bool pan = rw->drag.mode == DragMode::Pan && rw->drag.moved;
            rw->mouseUp(GET_X_LPARAM(l), GET_Y_LPARAM(l),
                        msg==WM_LBUTTONUP && !(w & (MK_SHIFT | MK_CONTROL | MK_MBUTTON | MK_RBUTTON)));
            if (pan && IsWindow(h)) {
                POINT pt{};
                if (GetCursorPos(&pt) && WindowFromPoint(pt)==h && ScreenToClient(h,&pt)) {
                    RECT client{}; GetClientRect(h,&client);
                    if (PtInRect(&client,pt)) SetCursor(LoadCursorW(nullptr,rw->cursorAt(pt)));
                }
            }
            return 0;
        }
        case WM_DISPLAYCHANGE:
            rw->panMonitor = nullptr;
            break;
        case WM_CAPTURECHANGED:
            rw->stopButton();
            if (rw->markPressed) { rw->markPressed=false; InvalidateRect(h,&rw->selBarRect,FALSE); }
            rw->panTimer.cancel();
            rw->cancelTimer(TM_AHEAD);
            rw->cancelTimer(TM_TEXT_HOLD);
            if (rw->draggingSlider) rw->sliderDone();
            if (rw->drag.mode==DragMode::Text || rw->drag.mode==DragMode::Area) {
                rw->cancelTimer(TM_EDGE);
                rw->invalidate();
            }
            rw->drag.mode = DragMode::None;
            if (rw->panelScrolling && rw->panel==PanelKind::Thumbs) {
                rw->cancelTimer(TM_PANEL_SCROLL);
                InvalidateRect(h,&rw->panelRect,FALSE);
            }
            rw->panelScrolling = false;
            return 0;
        case WM_RBUTTONDOWN: {
            rw->stopButton();
            rw->cancelBarReveal();
            int mx=GET_X_LPARAM(l),my=GET_Y_LPARAM(l);
            // Finish capture before Windows transfers it to the popup.
            if (rw->drag.mode==DragMode::Text || rw->drag.mode==DragMode::Area) {
                if (!rw->drag.moved && rw->drag.mode==DragMode::Text) {
                    rw->drag.moved=true;
                    rw->mouseMove(mx,my);
                }
                rw->mouseUp(mx,my);
            }
            rw->contextMenu(mx,my);
            return 0;
        }
        case WM_XBUTTONDOWN: rw->stopButton(); if (HIWORD(w) == XBUTTON1) rw->back(false); else if (HIWORD(w) == XBUTTON2) rw->back(true); return 0;
        case WM_MOUSEWHEEL: rw->pagingKey=0; rw->stopButton(); rw->mouseWheel(GET_WHEEL_DELTA_WPARAM(w), GET_X_LPARAM(l), GET_Y_LPARAM(l), w); return 0;
        case WM_KEYUP:
            if (rw->pagingKey==w) rw->pagingKey=0;
            if (w==VK_CONTROL || w==VK_LCONTROL || w==VK_RCONTROL) rw->zoomRemainder=0;
            // Windows supplies autorepeat. Key-up only requests the sharp
            // landing page, never another turn or a second repeat timer.
            if (w==VK_LEFT || w==VK_RIGHT) rw->finishTurn(w==VK_RIGHT?1:-1);
            break;
        case WM_SYSKEYDOWN:
            if (w != VK_LEFT && w != VK_RIGHT) break;
            [[fallthrough]];
        case WM_KEYDOWN:
            rw->stopButton();
            if (w!=rw->pagingKey) rw->pagingKey=0;
            // A held Esc dismissing a dialog must not repeat into reader exit.
            if ((l & (1LL<<30)) && (w==VK_ESCAPE || w==VK_TAB || w==VK_F6 || (w=='B' && GetKeyState(VK_CONTROL)<0))) return 0;
            rw->keyDown(w,(l & (1LL<<30))!=0); return 0;
        case WM_TIMER: {
            if (w == TM_OPEN_VISIT) {
                KillTimer(h, TM_OPEN_VISIT);
                if (!rw->closed && rw->ready) {
                    auto v = read_visit_pending(rw->key);
                    if (v) {
                        remove_file(profile_dir() / to_wide("visit-" + rw->key + ".json"));
                        auto marks = bookmarks_for(rw->key, rw->count);
                        auto it = std::find_if(marks.begin(), marks.end(), [&](const Bookmark &b) { return u16(b.id) == u16(*v); });
                        if (it != marks.end()) { rw->hidePanel(); Stop s{it->p, it->u, it->z, "书签"}; rw->go(s.p, &s, true, "书签"); }
                    }
                }
                if (!rw->closed) SetTimer(h, TM_OPEN_VISIT, 900, nullptr);
                return 0;
            }
            rw->onTimer(w);
            return 0;
        }
        case BM_FRAME: { std::unique_ptr<FrameMsg> m((FrameMsg *)l); rw->onFrame(std::move(m)); return 0; }
        case BM_LAYER: { std::unique_ptr<LayerMsg> m((LayerMsg *)l); rw->onLayer(std::move(m)); return 0; }
        case BM_OUTLINE: { std::unique_ptr<OutlineMsg> m((OutlineMsg *)l); rw->outlineLoadDone(std::move(m)); return 0; }
        case BM_LABELS: {
            std::unique_ptr<LabelsMsg> m((LabelsMsg *)l);
            rw->labelsReady = true;
            if (m->ok) { rw->labels = m->data.labels; rw->labelsSig = m->signature; }
            if (rw->panel==PanelKind::Thumbs && rw->thumbsState.query.starts_with(L"印刷"))
                rw->filterThumbs(rw->thumbsState.query);
            rw->syncInputs(); rw->invalidate();
            return 0;
        }
        case BM_SEARCH: { std::unique_ptr<SearchDoneMsg> m((SearchDoneMsg *)l); rw->onSearchDone(std::move(m)); return 0; }
        case BM_BOXES: { std::unique_ptr<BoxesMsg> m((BoxesMsg *)l); rw->onBoxes(std::move(m)); return 0; }
        case BM_BG_TASK: {
            std::unique_ptr<std::function<void()>> fn((std::function<void()> *)l);
            if (fn && *fn) (*fn)();
            return 0;
        }
        case BM_CROP: {
            std::unique_ptr<CropMsg> m((CropMsg *)l);
            rw->thumbResult(*m);
            return 0;
        }
#ifdef PDFSHELF_TEST
        case WM_APP + 91: { // internal diagnostic probe (used by regression scripts)
            switch (w) {
                case 1: return rw->currentPage();
                case 2: return (LRESULT)rw->panel;
                case 3: return (LRESULT)rw->barMode;
                case 4: return rw->barShown ? 1 : 0;
                case 5: return (LRESULT)rw->hits.size();
                case 6: return rw->chosenHit;
                case 7: return rw->selection.active ? 1 : 0;
                case 8: return (LRESULT)rw->selection.quote.size();
                case 9: return (LRESULT)rw->layers.size();
                case 10: return rw->count;
                case 11: return rw->z;
                case 12: return (LRESULT)rw->y;
                case 13: return rw->frontLow ? 1 : 0;
                case 14: return rw->ready ? 1 : 0;
                case 15: return (LRESULT)rw->undo.size();
                case 16: return rw->exporting ? 1 : 0;
                case 17: return (LRESULT)rw->searchPages.size();
                case 18: return (LRESULT)rw->cards.size();
                case 19: return (LRESULT)rw->pageNotes.size();
                case 20: return (LRESULT)rw->notesPanelItems.size();
                case 21: return (LRESULT)rw->outline.rows.size();
                case 22: return rw->full ? 1 : 0;
                case 23: return (LRESULT)rw->hits.size();
                case 24: return rw->searching ? 1 : 0;
                case 25: rw->openSearch(); return 1;
                case 26: rw->showPanel(PanelKind::Results); return 1;
                case 27: rw->beginArea(); return 1;
                case 28: return rw->selection.parts.size();
                case 29: return rw->selection.active ? rw->selection.parts.front().first : 0;
                case 40: rw->goShelf = true; rw->onClose(); return 1;
                case 41: rw->showPanel(PanelKind::Notes); return 1;
                case 42: rw->undoNote(); return 1;
                case 43: rw->showPanel(PanelKind::Marks); return 1;
                case 44: rw->bookmarkHere(); return 1;
                case 45: rw->editNoteDraft({}, true, rw->selection); return 1;
                case 46: rw->addSelectionNote(); return 1;
                case 47: rw->showPanel(PanelKind::Thumbs); return 1;
                case 48: return rw->thumbsState.images.size();
                case 189: return rw->thumbsState.shown+1;
                case 190: {
                    auto &t=rw->thumbsState;
                    return t.images.count((int)l) && t.images.at((int)l).draft;
                }
                case 191: return rw->heldButton;
                case 83: return rw->thumbsState.selected;
                case 84: return rw->thumbsState.total(rw->count);
                case 85: return rw->thumbsState.bytes;
                case 86: return rw->thumbsState.pending+1;
                case 87: return rw->thumbsState.first;
                case 88: return rw->thumbsState.end;
                case 89: return rw->thumbsState.columns;
                case 90: {
                    auto &t=rw->thumbsState;
                    RECT r=l==3?t.grid:l==4?t.track:l==5?rw->panelRect:l==6?t.grip:t.controls[std::clamp((int)l,0,2)];
                    return MAKELONG(r.left,r.top);
                }
                case 91: {
                    auto &t=rw->thumbsState;
                    RECT r=l==3?t.grid:l==4?t.track:l==5?rw->panelRect:l==6?t.grip:t.controls[std::clamp((int)l,0,2)];
                    return MAKELONG(r.right,r.bottom);
                }
                case 92: return rw->thumbsState.failed.size();
                case 93: return rw->thumbsState.row;
                case 94: return (int)rw->panelScroll;
                case 95: return rw->thumbsState.images.count((int)l);
                case 96: return rw->thumbsState.generation;
                case 97: rw->thumbsState.lastTick=time_now_s(); rw->thumbsState.maxGap=0; return rw->thumbsState.frames;
                case 98: return rw->thumbsState.frames;
                case 99: return (LRESULT)std::lround(rw->thumbsState.maxGap*10000);
                case 100: return rw->thumbsState.fallback;
                case 101: return rw->thumbsState.gliding;
                case 103: rw->go(l/10000.0); return 1;
                case 104: case 105: case 106: case 107: case 108: case 109: case 110: case 111: case 112: case 113: {
                    if (rw->cards.empty()) return -1;
                    auto &c = rw->cards.back();
                    if (w==106) return c.firstLine;
                    if (w==107) return c.overflow();
                    if (w==108) return c.lines.size();
                    if (w==109) return c.autoCard;
                    if (w==110) return c.pictures.size();
                    if (w==111) return l>=0 && l<(int)c.pictures.size() && c.pictures[l]->ready;
                    if (w==112) return l>=0 && l<(int)c.pictures.size() && c.pictures[l]->failed;
                    if (w==113) return MAKELONG(c.btnEdit.left+5,c.btnEdit.top+5);
                    if (l>(int)c.photoRects.size()) return -1;
                    RECT r = l ? c.photoRects[l-1] : c.rect;
                    return w==104 ? MAKELONG(r.left,r.top) : MAKELONG(r.right,r.bottom);
                }
                case 114: rw->prefs.autoPopup = l!=0; rw->seenNotes.clear(); rw->closeCards(); return 1;
                case 115: {
                    int p = rw->index(rw->y);
                    auto it = rw->pageNotes.find(p);
                    if (it==rw->pageNotes.end() || it->second.empty()) return 0;
                    auto &b = it->second.front().boxes.front();
                    return MAKELONG((int)(rw->x+(b[0]+b[2])*.5*rw->pageWidth),(int)(rw->edges[p]-rw->y+(b[1]+b[3])*.5*rw->heights[p]));
                }
                case 116: rw->autoNotes(); return 1;
                case 102: {
                    auto &images=rw->thumbsState.images;
                    auto it=images.find((int)l);
                    if (it==images.end()) return 0;
                    return MAKELONG(it->second.bgra.w,it->second.bgra.h);
                }
                case 49: return rw->marksState.items.size();
                case 50: return rw->x;
                case 51: return rw->pageWidth;
                case 52: return rw->heights[rw->index(rw->y)] - (rw->y - rw->edges[rw->index(rw->y)]);
                case 53: return rw->selection.active ? (LRESULT)(rw->selection.parts.front().second.front()[1]*10000) : -1;
                case 54: return rw->selection.active ? (LRESULT)(rw->selection.parts.back().second.back()[3]*10000) : -1;
                case 69: return MulDiv((int)rw->paintedTop, 1000000, (int)std::max(1LL, rw->extent - rw->viewH - 8));
                case 70: return rw->outline.folded.size();
                case 71: return rw->cards.empty() ? 0 : rw->cards.back().hits.size();
                case 72: return rw->cards.empty() ? -1 : rw->cards.back().idx;
                case 73: return rw->cards.empty() ? 0 : MAKELONG(rw->cards.back().btnNext.left+10,rw->cards.back().btnNext.top+10);
                case 74: { std::lock_guard lock(rw->renderMu); return rw->usePreview; }
                case 75: return rw->positions;
                case 76: rw->longestGap=0; rw->lastPositionTime=time_now_s(); return rw->positions;
                case 77: return (LRESULT)std::lround(rw->longestGap*10000);
                case 78: if (rw->zoomOpen && l>=0 && l<3) {
                    auto r=rw->zoomBtns[l];return MAKELONG((r.left+r.right)/2,(r.top+r.bottom)/2);
                } return 0;
                case 79: if (l>=0 && l<(int)rw->outlineButtons.size()) {
                    auto r=rw->outlineButtons[l];return MAKELONG((r.left+r.right)/2,(r.top+r.bottom)/2);
                } return 0;
                case 80: return rw->outline.visible.size();
                case 81: return rw->outline.focus;
                case 82: return rw->outline.filterFolded.size();
                case 60: return rw->paintedFrames;
                case 61: return rw->paintedSeq == rw->renderReqSeq && !rw->frontLow;
                case 62: return rw->sliderActive;
                case 63: return rw->layerPending.size() + rw->notePending.size();
                case 64: return rw->viewW;
                case 65: return rw->front ? rw->front->w : 0;
                case 66: return rw->barRect.right;
                case 67: case 68: {
                    for (const auto &b : w == 67 ? rw->barButtons : rw->findButtons)
                        if (b.second == l) return MAKELONG((b.first.left + b.first.right)/2, (b.first.top + b.first.bottom)/2);
                    return 0;
                }
                case 55: rw->go((double)l); return 1;
                case 30: return rw->findBarRect.left;
                case 31: return rw->findBarRect.right;
                case 32: return rw->findBarRect.top;
                case 33: return rw->findBarRect.bottom;
                case 34: return (LRESULT)rw->findButtons.size();
                case 35: return (LRESULT)rw->barShown;
                case 118: { // selection bar button center, l = button id
                    for (const auto &b : rw->selButtons)
                        if (b.second == (int)l) return MAKELONG((b.first.left + b.first.right) / 2, (b.first.top + b.first.bottom) / 2);
                    return 0;
                }
                case 120: case 121: { // on-screen rect of selection part l (area: single box)
                    if (l < 0 || l >= (int)rw->selection.parts.size()) return -1;
                    auto &pt = rw->selection.parts[(int)l];
                    if (pt.second.empty()) return -1;
                    auto &b = pt.second[0];
                    int p = pt.first - 1;
                    int left = (int)std::lround(rw->x + b[0] * rw->pageWidth);
                    int right = (int)std::lround(rw->x + b[2] * rw->pageWidth);
                    int top = (int)std::lround(rw->edges[p] - rw->y + b[1] * rw->heights[p]);
                    int bot = (int)std::lround(rw->edges[p] - rw->y + b[3] * rw->heights[p]);
                    return w == 120 ? MAKELONG(left, top) : MAKELONG(right, bot);
                }
                case 124: case 125: { // normalized box (x10000) of selection part l
                    if (l < 0 || l >= (int)rw->selection.parts.size() || rw->selection.parts[(int)l].second.empty()) return -1;
                    auto &b = rw->selection.parts[(int)l].second[0];
                    return w == 124 ? MAKELONG((int)std::lround(b[0] * 10000), (int)std::lround(b[1] * 10000))
                                    : MAKELONG((int)std::lround(b[2] * 10000), (int)std::lround(b[3] * 10000));
                }
                case 126: return (rw->pageInput.focused ? 1 : 0) | (rw->printInput.focused ? 2 : 0);
                case 128: return (int)rw->listOffset();
                case 129: return rw->panelMax;
                case 130: return rw->noteLayouts;
                case 131: return rw->panelPaints;
                case 132: return MAKELONG(rw->panelTrack.left+2, rw->panelTrack.top);
                case 133: return rw->panelTrack.bottom;
                case 134: return (rw->panelGrip.top+rw->panelGrip.bottom)/2;
                case 135: return rw->notesPanelStart;
                case 136: return rw->notesExpanded.size();
                case 137: return rw->panelScrolling;
                case 138: return rw->marksState.selected;
                case 139: return rw->resultsState.selected;
                case 140: return rw->resultsState.offset;
                case 142: return rw->panelRect.right;
                case 143: return rw->noteRows.size();
                case 144: return uipx((int)l);
                case 145:
                    rw->testLeaveHit = (int)HIWORD(l);
                    rw->testLeavePoint = {rw->viewW/2, (short)LOWORD(l)};
                    return 1;
                case 146: return rw->hotTop;
                case 147: return rw->overBar;
                case 148: return rw->barPinned;
                case 157: return rw->originValid;
                case 158: return rw->coversView();
                case 159: return rw->paintedTop;
                case 202: return rw->zoomPaints;
                case 206: return rw->hitPages.size();
                case 207: return rw->bgFirst;
                case 208: return rw->layers.size();
                case 209: return rw->pageNotes.size();
                case 203: return rw->front ? (LRESULT)std::hash<std::string_view>{}(std::string_view((const char*)rw->front->px.data(),rw->front->px.size())) : 0;
                case 210: return rw->notesPanelLoaded;
                case 211: return rw->noText;
                case 212: return rw->resumeBusy;
                case 213: return rw->notesPanelTotal;
                case 214: rw->testScrubPressure=l!=0; return 1;
                case 215: return rw->cacheScrub;
                case 204: return rw->layers.count(rw->currentPage()) && rw->pageNotes.count(rw->currentPage());
                case 205: return rw->paperPixels.empty() ? 0 : (LRESULT)std::hash<std::string_view>{}(std::string_view((const char*)rw->paperPixels.data(),rw->paperPixels.size()));
                case 160:
                    for (auto &b:rw->resumeButtons) if (b.second==l)
                        return MAKELONG((b.first.left+b.first.right)/2,(b.first.top+b.first.bottom)/2);
                    return 0;
                case 155: case 156: {
                    if (l<0 || l>=(int)rw->starHits.size()) return 0;
                    const auto r=rw->starHits[l].rect;
                    return w==155 ? MAKELONG(r.left,r.top) : MAKELONG(r.right,r.bottom);
                }
                case 150: return rw->cards.empty()?0:MAKELONG(rw->cards.back().btnStar.left+5,rw->cards.back().btnStar.top+5);
                case 151: return rw->cards.empty() || rw->cards.back().pictures.empty() ? 0 : rw->cards.back().pictures.front()->index;
                case 152: return std::count_if(rw->areaThumbs.begin(),rw->areaThumbs.end(),[](auto &x){return !x.second->image.empty();});
                case 154: {
                    size_t bytes=0;
                    for(auto &entry:rw->undo) for(auto &raw:entry.raws) bytes+=raw.second.size();
                    return bytes;
                }
                case 153: rw->notesPanelKindFilter=l?"star":""; rw->refreshNotesPanel(); rw->invalidate(); return 1;
                case 161: case 162: case 163: case 164: {
                    auto &st=rw->resultsState;
                    for (auto &r:st.rows) if (r.first<=st.selected && st.selected<=r.last) {
                        if (w==161) return r.top;
                        if (w==162) return r.height;
                        if (w==163) return r.lines.size();
                        auto [page,k]=rw->hits[r.first];
                        return rw->searchPages[page].sentences[k].marks.size();
                    }
                    return -1;
                }
                case 165: return (int)rw->searchScope;
                case 172: return rw->searchRanges.count((int)l) ? rw->searchPages.at((int)l).sentences.size() : 0;
                case 176: case 177: case 178: case 179: case 180: {
                    auto &rows=rw->resultsState.rows;
                    for (auto &r:rows) if (r.first<=l && l<=r.last) {
                        if (w==176) return rows[r.groupStart].first+1;
                        if (w==177) return rows[r.groupEnd].last+1;
                        if (w==178) return r.contextStart>=0;
                        if (w==179) return r.omitted;
                        return rw->panelTrack.top+r.top+r.bodyTop+uipx(10)-(int)rw->resultsState.scroll;
                    }
                    return 0;
                }
                case 181: case 182: case 183: case 184: case 185: case 186: case 187: {
                    auto &st=rw->resultsState;
                    for (auto &r:st.rows) if (r.first<=l && l<=r.last) {
                        if (w==181) return r.headingLines;
                        if (w==182) return r.prefix.size();
                        if (w==183) return r.isolated;
                        if (w==184) return r.clippedContext;
                        if (w==185) return st.rows[r.groupStart].top-(int)st.scroll;
                        if (w==186) return st.rows[r.groupEnd].top+st.rows[r.groupEnd].height-(int)st.scroll;
                        return r.focusLine;
                    }
                    return -1;
                }
                case 188: {
                    auto &st=rw->resultsState;
                    if (st.rows.empty() || l<0 || l>=(int)st.rows.front().links.size()) return 0;
                    auto &link=st.rows.front().links[l];
                    return MAKELONG(rw->panelRect.left+uipx(12)+uipx(13)+link.x+link.w/2,rw->panelTrack.top-(int)st.scroll+uipx(39)+link.line*uipx(23));
                }
                case 173: return rw->searchKey.size();
                case 174: return rw->showInk;
                case 175: {
                    ExportResult res; std::string err;
                    return export_notes(rw->store().snapshot(),rw->pdf,rw->profile/(l ? L"test.md" : L"test.pdf"),
                        {},true,[]{return true;},[]{return false;},res,err);
                }
                case 166: return rw->outline.shown.size();
                case 167: return rw->marksState.items.size();
                case 168: return rw->thumbsState.matches.size();
                case 169: {
                    auto it=rw->hitPages.find((int)l);
                    if (it==rw->hitPages.end() || it->second.empty()) return 0;
                    return it->second.front().size();
                }
                case 170: return MAKELONG(rw->selBarRect.left,rw->selBarRect.top);
                case 171: return MAKELONG(rw->selBarRect.right,rw->selBarRect.bottom);
                case 127: rw->pageInput.focus(); return rw->pageInput.focused ? 1 : 0;
            }
            return 0;
        }
#endif
        case WM_CLOSE: rw->stopButton(); rw->onClose(); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

void ReaderWindow::setup() {
    static bool reg = false;
    if (!reg) {
        reg = true;
        WNDCLASSW wc{};
        wc.lpfnWndProc = reader_proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"PDFShelf.Reader";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hbrBackground = nullptr;
        wc.hIcon = load_icon_file((to_path(exe_dir()) / L"assets" / L"pdf-reader.ico").c_str());
        RegisterClassW(&wc);
    }
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY), &mi);
    // Start in the final mode so the first layout uses the actual client area.
    full = !prefs.openMaximized;
    RECT r = full ? mi.rcMonitor : mi.rcWork;
    if (!full) InflateRect(&r, -(r.right - r.left) / 12, -(r.bottom - r.top) / 12);
    DWORD style = WS_VISIBLE | WS_CLIPCHILDREN | (full ? WS_POPUP : WS_OVERLAPPEDWINDOW | WS_MAXIMIZE);
    hwnd = CreateWindowExW(0, L"PDFShelf.Reader", bookTitle.c_str(), style,
        r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd) throw std::runtime_error("无法创建阅读窗口");
    // WS_VISIBLE consumes the shell's startup show command. A normal .lnk
    // can override WS_MAXIMIZE. Resolve this once, before measuring the page.
    if (!full && !IsZoomed(hwnd) && !IsIconic(hwnd)) ShowWindow(hwnd, SW_MAXIMIZE);
    HICON ico = load_icon_file((to_path(exe_dir()) / L"assets" / L"pdf-reader.ico").c_str());
    if (ico) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)ico);
    SetPropW(hwnd, to_wide(instanceTag).c_str(), (HANDLE)1);
    SetPropW(hwnd, L"CellBookViewer.ReaderOwner", (HANDLE)(ULONG_PTR)GetCurrentProcessId());
    SetPropW(hwnd, L"CellBookViewer.ReaderWindow", (HANDLE)1);
    RECT cr; GetClientRect(hwnd, &cr); W = cr.right; H = cr.bottom;
    viewW = std::max(1, W - uipx(22)); viewH = H;
    // child edits
    pageInput.create(hwnd, 201, 17, false, C_FIELD, C_FG);
    pageInput.numericOnly = true; pageInput.visibleIfEmpty = true;
    pageInput.onEnter = [this]() {
        int n = 0;
        if (!parse_uint(pageInput.text(), n)) { say(L"请输入页码"); return; }
        if (n >= 1 && n <= count) {
            if (originValid) minimizeSearch(); else shutBar();
            go(n - 1);
        } else say(L"页码超出范围");
        syncInputs();
    };
    pageInput.onCancel = [this]() { syncInputs(); SetFocus(hwnd); };
    pageInput.onFocusChanged = [this]() {
        if (pageInput.focused) pageInput.selectAll();
        else scheduleBarHide();
    };
    printInput.create(hwnd, 202, 17, false, C_FIELD, C_FG);
    printInput.numericOnly = true; printInput.visibleIfEmpty = true;
    printInput.onEnter = [this]() {
        int n = 0;
        if (!parse_uint(printInput.text(), n)) { say(L"请输入印刷页码"); return; }
        if (!labelsReady || labels.empty()) { say(L"本书暂无可用的印刷页码"); return; }
        std::vector<int> idx;
        for (int i = 0; i < (int)labels.size(); ++i) if (labels[i] == n) idx.push_back(i);
        if (idx.size() != 1) { say(L"印刷页码无法唯一定位，请用 PDF 页码。"); return; }
        if (originValid) minimizeSearch(); else shutBar();
        go(idx[0]);
        syncInputs();
    };
    printInput.onFocusChanged = [this]() { if (!printInput.focused) scheduleBarHide(); };
    printInput.onCancel = [this]() { syncInputs(); SetFocus(hwnd); };
    keywordInput.create(hwnd, 203, 17, false, C_FIELD, C_FG);
    keywordInput.onChanged = [this]() {
        searchTerm = str8(keywordInput.text());
        auto normalized = split_terms(keywordInput.text(),true);
        if (normalized == searchKey || !originValid) return;
        // A one-term query has no scope. Do not silently carry a hidden
        // restriction into the next multi-term query.
        if (normalized.size()<2 || searchKey.size()<2) searchScope=SearchScope::Any;
        searchKey = std::move(normalized);
        startSearchScan();
    };
    auto stepKey = [this](WPARAM vk, LPARAM) {
        if (vk != VK_UP && vk != VK_DOWN) return false;
        stepHit(vk == VK_UP ? -1 : 1); return true;
    };
    keywordInput.onKeyExtra = stepKey;
    keywordInput.onEnter = [this]() { /* keyword Enter intentionally does not jump */ };
    keywordInput.onCancel = [this]() { if (barMode == BarMode::Find) finishSearch(SearchExit::Return); };
    rankInput.create(hwnd, 204, 17, false, C_FIELD, C_FG);
    rankInput.onKeyExtra = stepKey;
    rankInput.numericOnly = true; rankInput.visibleIfEmpty = false;
    rankInput.onEnter = [this]() {
        int n = 0;
        if (!parse_uint(rankInput.text(), n)) { say(L"请输入结果序号"); return; }
        chooseHit(n - 1, true);
    };
    rankInput.onCancel = [this]() { SetFocus(hwnd); };
    for (auto input : {&keywordInput, &rankInput, &pageInput, &printInput}) bindReaderKeys(*input);
    // start threads
    syncNoteCount();
    startThreads();
    // initial layout at saved position
    double resumeU = u;
    layout(viewW, viewH, z, std::nullopt);
    long long sy = pixel(initialPos);
    moveTo(sy, (int)std::llround((double)viewW / 2.0 - (double)pageWidth * resumeU), false);
    if (resumeBusy) later(TM_RESUME,80,[this]{retryResume();});
    if (initialVisit) { dirty = true; later(TM_SAVE, 750, [this]() { save(); }); }
    if (!labelsReady) startLabels();
    syncInputs();
    // pending visits polling
    SetTimer(hwnd, TM_OPEN_VISIT, 900, nullptr);
    invalidate();
}
void ReaderWindow::runMessageLoop() {
    MSG msg{};
    for (;;) {
        // A sent message can arm or cancel the timer too. Recheck after
        // PeekMessage even if it only dispatched synchronous messages.
        HANDLE handles[3];
        DWORD n = 0;
        if (scrubTimer.armed) handles[n++] = scrubTimer.handle;
        const DWORD panIndex=n;
        if (panTimer.armed) handles[n++] = panTimer.handle;
        if (wheelTimer.armed) handles[n++] = wheelTimer.handle;
        DWORD wake = MsgWaitForMultipleObjectsEx(n, n ? handles : nullptr,
                                                INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (n && wake==WAIT_OBJECT_0 && scrubTimer.armed) {
            scrubTimer.armed=false;
            onTimer(TM_SCRUB_STEP);
        } else if (n && wake == WAIT_OBJECT_0+panIndex && panTimer.armed) {
            panTimer.armed = false;
            panTo(lastMx, lastMy);
            // WM_PAINT otherwise waits for the input queue to drain.
            if (coversView() && !hidden && !closed) UpdateWindow(hwnd);
        } else if (n && wake == WAIT_OBJECT_0 + n - 1 && wheelTimer.armed) {
            wheelTimer.armed = false;
            onTimer(TM_WHEEL);
        } else if (wake == WAIT_FAILED) {
            if (scrubTimer.armed) {
                scrubTimer.cancel();
                onTimer(TM_SCRUB_STEP);
            }
            if (panTimer.armed) {
                panTimer.cancel();
                panTo(lastMx, lastMy);
            }
            if (wheelTimer.armed) {
                wheelTimer.cancel();
                later(TM_WHEEL, 12, [this]() { if (thumbsState.gliding) thumbTick(); else wheelTick(); });
            }
            if (GetMessageW(&msg, nullptr, 0, 0) <= 0) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}
