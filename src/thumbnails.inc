// The UI owns layout and the bounded cache. A single background request
// uses the preview thread; unsupported pages fall back to the document worker.
void ReaderWindow::filterThumbs(std::wstring s) {
    thumbStop();
    auto &t = thumbsState;
    auto fields=split_terms(s);
    s.clear();
    for (auto &f:fields) { if (!s.empty()) s+=L' '; s+=f; }
    for (auto &c:s) if (c>=L'０' && c<=L'９') c-=L'０'-L'0';
    t.shown=-1;
    t.query = s;
    t.matches.clear();
    t.reading = currentPage();
    t.selected = t.reading;
    if (!s.empty()) {
        bool printed = s.starts_with(L"印刷");
        if (printed) s.erase(0,2);
        while (s.starts_with(L" ")) s.erase(0,1);
        if (s.starts_with(L"第")) s.erase(0,1);
        if (s.ends_with(L"页")) s.pop_back();
        auto terms=split_terms(s);
        int exact=-1;
        for (int i=0;i<count;++i) {
            if (printed && (i>=(int)labels.size() || !labels[i])) continue;
            auto n=std::to_wstring(printed?labels[i]:i+1);
            if (!contains_terms(n,terms)) continue;
            if (terms.size()==1 && n==terms[0] && exact<0) exact=(int)t.matches.size();
            t.matches.push_back(i);
        }
        t.selected=t.matches.empty()?-1:std::max(0,exact);
    }
    t.reveal=t.center=true;
    panelScroll=0;
    InvalidateRect(hwnd,&panelRect,FALSE);
}
void ReaderWindow::thumbActivate(int k) {
    auto &t=thumbsState;
    if (k<0 || k>=t.total(count)) return;
    int p=t.page(k);
    shutBar();
    if (p!=currentPage()) go(p,nullptr,true,"缩略图");
}
void ReaderWindow::thumbKey(WPARAM w) {
    thumbStop();
    auto &t=thumbsState;
    int n=t.total(count);
    if (!n) return;
    int k=t.selected, cols=t.columns;
    int step=std::max(1,(int)(t.grid.bottom-t.grid.top)/t.row)*cols;
    switch(w) {
        case VK_RETURN: case VK_SPACE: thumbActivate(k); return;
        case VK_LEFT: --k; break;
        case VK_RIGHT: ++k; break;
        case VK_UP: k-=cols; break;
        case VK_DOWN: k+=cols; break;
        case VK_PRIOR: k-=step; break;
        case VK_NEXT: k+=step; break;
        case VK_HOME: k=0; break;
        case VK_END: k=n-1; break;
        default: return;
    }
    t.selected=std::clamp(k,0,n-1);
    t.reveal=true; t.center=false;
    InvalidateRect(hwnd,&panelRect,FALSE);
}
void ReaderWindow::thumbResize(int delta) {
    thumbStop();
    auto &t=thumbsState;
    if (!delta) {
        panelInput.setText(L"");
        filterThumbs(L"");
    } else {
        t.columns=std::clamp(t.columns+delta,1,4);
        t.center=t.reveal=true;
    }
    SetFocus(hwnd);
    InvalidateRect(hwnd,&panelRect,FALSE);
}
void ReaderWindow::thumbStop() {
    if (thumbsState.gliding) cancelTimer(TM_WHEEL);
    thumbsState.gliding=false;
    thumbsState.velocity=0;
    thumbsState.direction=0;
    thumbsState.lastMove=0;
    thumbsState.tracking=false;
    cancelTimer(TM_PANEL_SCROLL);
}
void ReaderWindow::thumbWheel(int delta) {
    if (panelScrolling || !delta) return;
    auto &t=thumbsState;
    // Keep wheel distance independent of the new full-page tile height.
    const double step=-delta/120.*std::min(t.row*.6,(double)uipx(106));
    if (!t.gliding || (t.goal-panelScroll)*step<0) {
        cancelTimer(TM_WHEEL);
        t.goal=panelScroll; t.velocity=0;
        t.gliding=false;
    }
    t.goal=std::clamp(t.goal+step,0.,(double)t.maxScroll);
    if (!t.gliding && t.goal!=panelScroll) {
        t.tick=time_now_s()-.012;
        t.gliding=true;
        thumbTick();
    }
}
void ReaderWindow::thumbTick() {
    auto &t=thumbsState;
    if (!t.gliding || panel!=PanelKind::Thumbs || hidden) { thumbStop(); return; }
    double now=time_now_s(), dt=now-t.tick;
    t.tick=now;
    t.goal=std::clamp(t.goal,0.,(double)t.maxScroll);
    // Analytic critically damped motion. Carry velocity between adjacent
    // wheel ticks, but reset it on reversal. Never replay missed frames.
    constexpr double omega=52;
    double error=panelScroll-t.goal;
    double c=t.velocity+omega*error, fade=std::exp(-omega*dt);
    double tail=(error+c*dt)*fade;
    t.velocity=(t.velocity-c*omega*dt)*fade;
    if (std::abs(tail)<1.75 || error*tail<=0) {
        thumbScroll(t.goal); t.gliding=false; t.velocity=0; return;
    }
    thumbScroll(t.goal+tail);
    if (wheelTimer.arm(.012-(time_now_s()-now))) timers[TM_WHEEL]=[this](){thumbTick();};
    else later(TM_WHEEL,12,[this](){thumbTick();});
}
void ReaderWindow::thumbScroll(double offset) {
    auto &t=thumbsState;
    bool fullTile=t.columns==1 && t.grid.bottom-t.grid.top==t.row;
    if (panelScrolling && fullTile) offset=std::round(offset/t.row)*t.row;
    offset=std::clamp(offset,0.,(double)t.maxScroll);
    if (offset!=panelScroll) {
        int dir=offset>panelScroll?1:-1;
        if (panelScrolling && t.columns==1) {
            // Only defer the sharp pass. Even uninterrupted input must
            // continue to deliver intermediate pages, including on reversal.
            double now=time_now_s();
            if (dir!=t.direction) t.pendingDirection=0;
            t.tracking=true;
            if (std::abs(offset-panelScroll)>t.row || now-t.lastMove<.075)
                later(TM_PANEL_SCROLL,105,[this](){
                    if (panel==PanelKind::Thumbs) InvalidateRect(hwnd,&thumbsState.grid,FALSE);
                });
            t.lastMove=now;
        }
        t.direction=dir;
    }
    panelScroll=offset;
    t.reveal=t.center=false;
    // Keep Enter and resizing anchored to a page actually on screen.
    int n=t.total(count);
    if (n) {
        int top=t.selected/t.columns*t.row;
        int room=t.grid.bottom-t.grid.top;
        if (t.columns==1 || top+t.row<=panelScroll || top>=panelScroll+room)
            t.selected=std::min(n-1,((int)panelScroll+room/2)/t.row*t.columns+t.selected%t.columns);
    }
    RECT region=t.grid; region.right=t.track.right;
    InvalidateRect(hwnd,&region,FALSE);
}
int ReaderWindow::thumbAt(int mx,int my) const {
    auto &t=thumbsState;
    if (!PtInRect(&t.grid,{mx,my})) return -1;
    int col=((mx-t.grid.left+1)*t.columns-1)/(t.grid.right-t.grid.left);
    int k=((my-t.grid.top+(int)panelScroll)/t.row)*t.columns+col;
    return k<t.total(count)?k:-1;
}
void ReaderWindow::thumbRender(int page) {
    auto &t=thumbsState;
    if (page<0 || t.pending>=0 || hidden || closed) return;
    t.pending=page;
    t.pendingDirection=panelScrolling ? t.direction : 0;
    t.pendingDraft=false;
    if (!t.fallback && usePreview) {
        if (!previewThread.joinable()) {
            try { previewThread=std::thread([this](){previewLoop();}); }
            catch (...) { usePreview=false; }
        }
        std::lock_guard lock(renderMu);
        auto size=sizes[page];
        double ratio=std::min(t.targetW/size.w,t.targetH/size.h);
        if (panelScrolling && timers.count(TM_PANEL_SCROLL)) {
            double quick=std::min(224./size.w,320./size.h);
            t.pendingDraft=quick<ratio;
            ratio=std::min(ratio,quick);
        }
        double w=size.w*ratio, h=size.h*ratio;
        if (usePreview && w>=1 && h>=1) {
            thumbSlot={};
            thumbSlot.thumbnail=true;
            thumbSlot.seq=t.generation;
            thumbSlot.pageWidth=thumbSlot.viewW=thumbSlot.previewWidth=(int)std::lround(w);
            thumbSlot.viewH=(int)std::lround(h);
            thumbSlot.bands={{page,0,thumbSlot.viewH}};
            renderCv.notify_all();
            return;
        }
    }
    t.pendingDraft=false;
    runBg(2,[this,page,generation=t.generation,mw=t.targetW,mh=t.targetH](PdfDoc &doc) {
        auto m=std::make_unique<CropMsg>();
        m->key=page; m->generation=generation;
        try {
            auto size=doc.pages().at(page);
            double width=std::min((double)mw,mh*size.w/size.h);
            m->img=doc.render_crop(page,0,0,1,1,width);
            auto &px=m->img.px;
            for (size_t i=0;i<px.size();i+=4) std::swap(px[i],px[i+2]);
        } catch (...) {}
        if (alive->load() && PostMessageW(hwnd,BM_CROP,0,(LPARAM)m.get())) m.release();
    });
}
void ReaderWindow::thumbResult(CropMsg &m) {
    auto &t=thumbsState;
    t.pending=-1;
    if (closed || hidden || panel!=PanelKind::Thumbs) return;
    if (m.generation==t.generation) {
        if (m.retry) t.fallback=true;
        else if (m.img.empty()) t.failed.insert(m.key);
        else {
            auto &tile=t.images[m.key];
            t.bytes-=tile.bgra.px.size();
            t.bytes+=m.img.px.size();
            tile={std::move(m.img),++t.clock,t.pendingDraft};
            // Accept a late frame only if it is on the way to the current
            // target and belongs to the same uninterrupted direction.
            if (panelScrolling && t.tracking && t.pendingDirection && t.pendingDirection==t.direction &&
                t.selected>=0 && t.selected<t.total(count) &&
                (t.shown<0 || (m.key-t.shown)*t.direction>0) &&
                (t.page(t.selected)-m.key)*t.direction>=0)
                t.shown=m.key;
            while (t.images.size()>(t.columns==1 ? 4u : 48u) || t.bytes>(t.columns==1 ? 6u : 8u)*1024*1024) {
                auto victim=std::min_element(t.images.begin(),t.images.end(),
                    [](const auto &a,const auto &b){return a.second.used<b.second.used;});
                t.bytes-=victim->second.bgra.px.size();
                t.images.erase(victim);
            }
        }
    }
    // Repaint the changed cell only. A queued scroll invalidation takes
    // precedence. Re-evaluate geometry on paint, even for off-screen results.
    RECT dirty{t.grid.left,t.grid.top,t.grid.left+1,t.grid.top+1};
    int cols=t.columns;
    if (m.generation==t.generation && !t.reveal) {
        for (int i=t.first;i<std::min(t.end,t.total(count));++i) {
            if (t.page(i)!=m.key) continue;
            int x=t.grid.left, w=t.grid.right-x, j=i%cols;
            int y=t.grid.top+i/cols*t.row-(int)panelScroll;
            dirty={x+w*j/cols,std::max(y,(int)t.grid.top),x+w*(j+1)/cols,std::min(y+t.row,(int)t.grid.bottom)};
            break;
        }
    }
    if ((t.tracking && m.key==t.shown) || (panelScrolling && t.columns==1)) dirty=t.grid;
    InvalidateRect(hwnd,&dirty,FALSE);
}
void ReaderWindow::paintThumbs(HDC dc) {
    auto &t=thumbsState;
    auto pr=panelRect;
    const int cols=t.columns, n=t.total(count), current=currentPage();
    const int left=pr.left+uipx(10), right=pr.right-uipx(20), width=right-left;
    const int top=pr.top+uipx(154), bottom=pr.bottom-uipx(8), room=bottom-top;
    if (room<=0 || width<=0) return;
    if (current!=t.reading) {
        t.reading=current;
        if (t.query.empty()) { t.selected=current; t.reveal=t.center=true; }
    }
    const int cy=pr.top+uipx(110), dim=uipx(38);
    int edge=pr.right-uipx(12);
    t.controls[0]={edge-2*dim-uipx(4),cy,edge-dim-uipx(4),cy+dim};
    t.controls[1]={edge-dim,cy,edge,cy+dim};
    t.controls[2]={left,cy,left+uipx(116),cy+dim};
    constexpr UINT center=DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS;
    for (int i=0;i<3;++i) {
        RECT r=t.controls[i];
        bool active=i==2 || (i==0?cols<4:cols>1);
        auto label=i==2 ? L"当前页  "+std::to_wstring(current+1) : std::wstring(i?L"+":L"−");
        bool hot=active && PtInRect(&r,{lastMx,lastMy});
        fill_round(dc,r,uipx(7),hot?RGB(57,78,79):C_FIELD);
        draw_text(dc,ui_font(i==2?14:21,true),label,r,active?(i==2?C_MINT:C_FG):RGB(100,108,118),center);
        if (active) panelHits.push_back({r,[this,i](){thumbResize(i==2?0:i?-1:1);}});
    }
    draw_text(dc,ui_font(14),std::to_wstring(cols)+L" 列   ·   "+std::to_wstring(n)+(t.query.empty()?L" 页":L" 项"),
              {t.controls[2].right,cy,t.controls[0].left,cy+dim},C_SUB,center);
    t.grid={left,top,right,bottom};
    t.track={right,top,pr.right-uipx(2),bottom};
    int iw=std::max(1,width/cols-uipx(18)), ih=std::min(iw*13/10,std::max(uipx(56),room-uipx(40)));
    t.row=std::max(ih+uipx(40), (room+9)/10);
    if (cols==1) {
        // Use the available height. In short windows let the preview
        // scroll vertically rather than shrinking it to a small icon.
        t.row=std::max(room,uipx(348));
        ih=t.row-uipx(48);
    }
    // Bound the raster dimensions even at very high DPI. Keep all visible
    // thumbnails resident to avoid re-render loops on unusually tall displays.
    int visible=std::max(1,(room+t.row-1)/t.row+1)*cols;
    int limit=std::min(300,(int)std::sqrt(2000000./(visible+cols)));
    int mw=std::min(iw,limit), mh=std::min(ih,limit);
    if (cols==1) {
        // Native pixels at normal DPI. Allow both neighbours at high DPI.
        double scale=std::min(1.,std::sqrt(380000./(1.*iw*ih)));
        mw=std::max(1,(int)(iw*scale)); mh=std::max(1,(int)(ih*scale));
    }
    if (t.targetW!=mw || t.targetH!=mh) {
        t.targetW=mw; t.targetH=mh; t.clear(); t.reveal=t.center=true;
    }
    int rows=(n+cols-1)/cols;
    t.maxScroll=std::max(0,rows*t.row-room);
    if (t.reveal && t.selected>=0) {
        int y0=t.selected/cols*t.row;
        if (t.center) panelScroll=y0-std::max(0,(room/t.row-1)/2)*t.row;
        else panelScroll=std::clamp(panelScroll,(double)y0+std::min(t.row,room)-room,(double)y0);
    }
    t.center=t.reveal=false;
    panelScroll=std::clamp(panelScroll,0.,(double)t.maxScroll);
    int offset=(int)panelScroll;
#ifdef PDFSHELF_TEST
    if (offset!=t.lastOffset) {
        double now=time_now_s();
        if (t.lastTick) t.maxGap=std::max(t.maxGap,now-t.lastTick);
        t.lastTick=now; ++t.frames; t.lastOffset=offset;
    }
#endif
    t.first=(offset/t.row)*cols;
    t.end=std::min(n,((offset+room+t.row-1)/t.row)*cols);
    if (!n) {
        draw_text(dc,ui_font(15),t.query.starts_with(L"印刷") && !labelsReady ? L"正在识别印刷页码…" : L"没有匹配的页码",t.grid,C_SUB,center);
        return;
    }
    if (t.maxScroll>0) {
        int h=std::min(room-1,std::max(uipx(32),room*room/(t.maxScroll+room)));
        panelScale=(double)t.maxScroll/(room-h);
        int ty=top+(int)std::lround(panelScroll/panelScale);
        t.grip={right,ty,t.track.right,ty+h};
        int x0=right+uipx(6);
        fill_round(dc,{x0,top,x0+uipx(5),bottom},uipx(2),C_FIELD);
        fill_round(dc,{x0-uipx(1),ty,x0+uipx(6),ty+h},uipx(3),panelScrolling?C_MINT:C_SUB);
    }
    const bool quick=panelScrolling && timers.count(TM_PANEL_SCROLL);
    // A short window normally shows a slice of one or two pages. While
    // scrubbing fast, fit the selected page without changing the hit map.
    const bool compact=cols==1 && room<t.row && quick && t.selected>=0 && t.selected<n;
    if (compact) ih=std::max(1,room-uipx(48));
    int request=-1, best=INT_MAX;
    int hover=thumbAt(lastMx,lastMy);
    int saved=SaveDC(dc); IntersectClipRect(dc,left,top,right,bottom);
    for (int k=t.first;k<t.end;++k) {
        if (compact && k!=t.selected) continue;
        const int target=t.page(k), col=k%cols;
        int p=target;
        int x0=left+width*col/cols, x1=left+width*(col+1)/cols;
        int y0=compact ? top : top+(k/cols)*t.row-offset;
        RECT cell{x0+uipx(2),y0+uipx(2),x1-uipx(2),y0+t.row-uipx(2)};
        bool focus=k==t.selected;
        auto it=t.images.find(target);
        bool failed=t.failed.count(target);
        if (!failed && (it==t.images.end() || (it->second.draft && !quick))) {
            int score=focus?0:1+std::abs(y0+t.row/2-(top+room/2));
            if (score<best) {best=score;request=target;}
        }
        if (compact || (cols==1 && room==t.row && t.end==t.first+1)) {
            if (it!=t.images.end()) t.tracking=false;
            else if (t.tracking && !failed && t.images.count(t.shown)) {
                p=t.shown;
                it=t.images.find(p);
            }
        }
        if (cols==1 && focus && it!=t.images.end()) t.shown=p;
        bool here=p==current;
        if (it!=t.images.end()) it->second.used=++t.clock;
        if (!RectVisible(dc,&cell)) continue;
        if (cols>1 && (here || focus || hover==k))
            round_box(dc,cell,uipx(8),here?RGB(41,73,70):RGB(49,60,72),focus?C_MINT:here?RGB(75,133,121):RGB(74,88,98));
        auto size=sizes[p];
        double ratio=std::min(iw/size.w,ih/size.h);
        int w=std::max(1,(int)std::lround(size.w*ratio)), h=std::max(1,(int)std::lround(size.h*ratio));
        int ix=(x0+x1-w)/2, iy=y0+uipx(cols==1?12:8)+(ih-h)/2;
        RECT img{ix,iy,ix+w,iy+h};
        if (cols==1 && (here || focus || hover==k)) {
            RECT frame{ix-uipx(6),iy-uipx(6),ix+w+uipx(6),iy+h+uipx(36)};
            round_box(dc,frame,uipx(8),here?RGB(38,61,61):RGB(43,53,63),focus?C_MINT:RGB(75,105,101));
        }
        if (it!=t.images.end()) {
            auto &im=it->second.bgra;
            BITMAPINFO bmi{}; auto &hdr=bmi.bmiHeader;
            hdr.biSize=sizeof(hdr); hdr.biWidth=im.w; hdr.biHeight=-im.h;
            hdr.biPlanes=1; hdr.biBitCount=32; hdr.biCompression=BI_RGB;
            StretchDIBits(dc,ix,iy,w,h,0,0,im.w,im.h,im.px.data(),&bmi,DIB_RGB_COLORS,SRCCOPY);
        } else {
            fill_round(dc,img,uipx(3),C_FIELD);
            draw_text(dc,ui_font(13),failed?L"预览失败":L"…",img,C_SUB,center);
        }
        auto label=std::to_wstring(p+1);
        if (p<(int)labels.size() && labels[p] && cols<=3)
            label+=L"  ·  印 "+std::to_wstring(labels[p]);
        if (cols==1) {
            label=L"PDF  "+std::to_wstring(p+1);
            if (p!=target) label+=L"    →    "+std::to_wstring(target+1);
            else if (p<(int)labels.size() && labels[p]) label+=L"     ·     印刷页  "+std::to_wstring(labels[p]);
        }
        RECT caption=cols==1 ? RECT{x0,iy+h,x1,iy+h+uipx(36)}
                             : RECT{x0,y0+ih+uipx(9),x1,y0+t.row-uipx(3)};
        draw_text(dc,ui_font(cols==1?15:13,here||focus),label,caption,here||focus?C_MINT:C_SUB,center);
    }
    RestoreDC(dc,saved);
    // Warm just the next page in the direction of travel. At the initial
    // position cover both directions. Never fetch beyond a fast track drag.
    if (cols==1 && request<0 && !panelScrolling && !t.fallback && t.query.empty()) {
        auto warm=[&](int k) {
            if (k<0 || k>=n || request>=0) return;
            int p=t.page(k);
            if (!t.images.count(p) && !t.failed.count(p)) request=p;
        };
        if (t.direction>=0) warm(t.end);
        if (t.direction<=0) warm(t.first-1);
    } else if (cols>1 && request<0 && t.direction && !panelScrolling && !t.gliding && t.end-t.first+cols<=48) {
        for (int i=0;i<cols;++i) {
            int k=t.direction>0?t.end+i:t.first-1-i;
            if (k<0 || k>=n) break;
            int page=t.page(k);
            if (!t.images.count(page) && !t.failed.count(page)) { request=page; break; }
        }
    }
    thumbRender(request);
}
