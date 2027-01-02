// Reader popovers. Geometry and line breaks are fixed before the first paint.
static std::vector<std::wstring> note_lines(HDC dc, std::wstring text, int width) {
    std::vector<std::wstring> lines;
    if (text.empty()) return lines;
    auto old = SelectObject(dc,ui_font(15));
    size_t start=0;
    while (start<text.size()) {
        size_t end=text.find_first_of(L"\r\n",start);
        if (end==std::wstring::npos) end=text.size();
        if (start==end) lines.emplace_back();
        while (start<end) {
            SIZE measured{}; int fit=0;
            GetTextExtentExPointW(dc,text.data()+start,(int)std::min<size_t>(end-start,512),width,&fit,nullptr,&measured);
            size_t cut=start+std::max(1,fit);
            if (cut<end && IS_HIGH_SURROGATE(text[cut-1]) && IS_LOW_SURROGATE(text[cut])) {
                if (cut==start+1) ++cut; else --cut;
            }
            if (cut<end && iswalnum(text[cut]) && text[cut]<128) {
                auto word=cut;
                while (word>start && text[word-1]<128 && iswalnum(text[word-1])) --word;
                if (word>start && word+15>=cut) cut=word;
            }
            lines.push_back(text.substr(start,cut-start));
            start=cut;
        }
        start=end+1;
        if (start<text.size() && text[end]==L'\r' && text[start]==L'\n') ++start;
    }
    SelectObject(dc,old);
    return lines;
}

const Img &ReaderWindow::photoThumb(const Note &note, int i) {
    auto &hash=note.photos[i].hash;
    auto it=photoThumbs.find(hash);
    if (it!=photoThumbs.end()) return it->second;
    Img im;
    try {
        auto data=store().photo_pair(note.id,hash,true);
        wic_decode_preview(data.second,420,320,im);
    } catch (...) {}
    if (photoThumbs.size()>=24) photoThumbs.erase(photoThumbs.begin());
    return photoThumbs.emplace(hash,std::move(im)).first->second;
}

void ReaderWindow::layoutCard(PreviewCard &c) {
    int n=(int)c.photos.size(), pad=uipx(10), gap=uipx(8), line=uipx(23);
    int above=c.y, below=c.y;
    for (const auto &part:c.full.parts) {
        int p=part.page-1;
        if (p<0 || p>=count) continue;
        for (const auto &b:part.boxes) {
            int t=(int)(edges[p]-y+b[1]*heights[p]), bot=(int)(edges[p]-y+b[3]*heights[p]);
            if (bot>=0 && t<viewH) { above=std::min(above,t); below=std::max(below,bot); }
        }
    }
    const int freeTop=above-gap-pad, freeBottom=viewH-below-gap-pad;
    int room=std::max(freeTop,freeBottom);
    if (room<uipx(n ? 220 : 125)) room=viewH-2*pad;
    int cw=uipx(c.autoCard ? 330 : n>1 ? 480 : n ? 402 : 374);
    double aspect=1;
    if (n==1) {
        auto &im=photoThumb(c.full,0);
        if (!im.empty()) aspect=(double)im.w/im.h;
        if (!c.autoCard) cw=uipx(aspect>1.18 ? 510 : c.text.empty() ? 346 : 402);
    }
    if (!c.url.empty()) cw=std::max(cw,uipx(354));
    cw=std::min(cw,viewW-2*pad);
    HDC dc=GetDC(hwnd);
    c.lines=note_lines(dc,c.text,cw-2*pad-uipx(10));
    ReleaseDC(hwnd,dc);
    int content=std::min(room, c.autoCard ? uipx(280) : std::min(uipx(640),viewH*3/4))-uipx(40)-2*pad;
    int sep=n && !c.lines.empty() ? gap : 0;
    int lineBudget=n ? (content-sep)*2/5 : content;
    c.visible=std::min((int)c.lines.size(),std::max(1,lineBudget/line));
    int cols=std::min(n,2), rows=(n+1)/2, photosH=0;
    int cellW=(cw-2*pad-(cols-1)*gap)/std::max(1,cols);
    if (n) {
        int cap=c.autoCard ? uipx(174) : uipx(rows==1 && n==2 ? 290 : 434);
        photosH=std::max(1,std::min(content-c.visible*line-sep,cap));
        if (n==1) photosH=std::min(photosH,std::max(uipx(46),(int)std::lround(cellW/aspect)));
    }
    int ch=uipx(40)+2*pad+c.visible*line+sep+photosH;
    int left=std::clamp(c.x-cw/2,pad,std::max(pad,viewW-cw-pad));
    int top=freeBottom>=ch || freeBottom>=freeTop ? below+gap : above-gap-ch;
    top=std::clamp(top,pad,std::max(pad,viewH-ch-pad));
    c.rect={left,top,left+cw,top+ch};
    c.body={left+pad,top+uipx(40)+pad,left+cw-pad,top+uipx(40)+pad+c.visible*line};
    c.btnClose={left+cw-uipx(40),top+2,left+cw-2,top+uipx(38)};
    int cellH=rows ? (photosH-(rows-1)*gap)/rows : 0;
    for (int i=0;i<n;++i) {
        int a=left+pad+(i%cols)*(cellW+gap);
        if (n==3 && i==2) a=left+(cw-cellW)/2;
        int b=c.body.bottom+sep+(i/cols)*(cellH+gap);
        RECT r{a,b,a+cellW,b+cellH};
        c.photoRects.push_back(r);
        auto pic=std::make_shared<PreviewCard::Picture>();
        c.pictures.push_back(pic);
        auto &thumb=photoThumb(c.full,i);
        if (!thumb.empty()) pic->image=img_thumbnail(thumb,cellW,cellH,false);
        bool animated=c.photos[i].frames>1 || c.photos[i].ext=="gif";
        if (c.autoCard && !animated && !pic->image.empty()) { pic->ready=true; continue; }
        // Closed or replaced cards don't own any pending work. Use the reader's
        // low priority queue. Only live cards can request a subsequent frame.
        std::weak_ptr<PreviewCard::Picture> target=pic;
        runBg(2,[this,target,id=c.noteId,hash=c.photos[i].hash,r,cellW,cellH,animated](PdfDoc &) {
            if (target.expired() || !alive->load()) return;
            Img image;
            std::shared_ptr<PhotoFrames> motion;
            try {
                NoteStore st(profile,key,count);
                auto raw=st.photo_pair(id,hash,false);
                if (target.expired()) return;
                if (animated) {
                    auto stream=std::make_shared<PhotoFrames>();
                    if (wic_decode_photo(raw.second,*stream,nullptr,true)) {
                        image=img_thumbnail(stream->at(0),cellW,cellH,false);
                        if (stream->count()>1) motion=std::move(stream);
                    }
                } else wic_decode_preview(raw.second,cellW,cellH,image);
            } catch (...) {}
            if (target.expired() || !alive->load()) return;
            auto fn=new std::function<void()>([this,target,r,motion,image=std::move(image)]() mutable {
                if (auto p=target.lock()) {
                    p->failed=image.empty();
                    if (!p->failed) p->image=std::move(image);
                    p->ready=true;
                    if (motion) {
                        p->motion=motion;
                        p->due=time_now_s()+motion->delays_ms[0]/1000.;
                        schedulePictures();
                    }
                    InvalidateRect(hwnd,motion ? nullptr : &r,FALSE);
                }
            });
            if (!PostMessageW(hwnd,BM_BG_TASK,0,(LPARAM)fn)) delete fn;
        });
    }
}

// One deadline timer across all popovers. No polling when idle, no frame
// backlog during rendering, and no decode behind the modal original viewer.
void ReaderWindow::schedulePictures() {
    cancelTimer(TM_PICTURE);
    if (closed || hidden || photoViewer || !IsWindowEnabled(hwnd)) return;
    double now=time_now_s(), next=0;
    for (auto &c:cards) for (size_t i=0;i<c.pictures.size();++i) {
        auto &p=*c.pictures[i];
        if (!p.motion || p.pending) continue;
        if (p.due>now) { if (!next || p.due<next) next=p.due; continue; }
        p.pending=true;
        RECT r=c.photoRects[i];
        std::weak_ptr<PreviewCard::Picture> target=c.pictures[i];
        int index=(p.index+1)%p.motion->count();
        runBg(3,[this,target,r,index,stream=p.motion](PdfDoc &) {
            if (target.expired() || !alive->load()) return;
            Img image;
            try { image=img_thumbnail(stream->at(index),r.right-r.left,r.bottom-r.top,false); } catch (...) {}
            if (target.expired() || !alive->load()) return;
            auto fn=new std::function<void()>([this,target,r,index,image=std::move(image)]() mutable {
                if (auto pic=target.lock()) {
                    pic->pending=false;
                    if (image.empty()) { pic->motion.reset(); pic->failed=true; }
                    else {
                        pic->image=std::move(image); pic->index=index;
                        double interval=pic->motion->delays_ms[index]/1000.;
                        pic->due=std::max(pic->due+interval,time_now_s()+0.010);
                    }
                    InvalidateRect(hwnd,&r,FALSE);
                    schedulePictures();
                }
            });
            if (!PostMessageW(hwnd,BM_BG_TASK,0,(LPARAM)fn)) delete fn;
        });
    }
    if (next) later(TM_PICTURE,std::max(1,(int)std::ceil((next-now)*1000)),[this](){schedulePictures();});
}

void ReaderWindow::paintCards(HDC dc) {
    for (auto &c:cards) {
        int l=c.rect.left, t=c.rect.top, r=c.rect.right, h=uipx(40);
        COLORREF accent=note_color_ref(c.full.color);
        int edge=uipx(2);
        if (!RectVisible(dc,&c.rect)) continue;
        fill_round(dc,{l+edge,t+edge,r+edge,c.rect.bottom+edge},uipx(7),RGB(78,94,105));
        fill_round(dc,c.rect,uipx(6),RGB(0,114,111));
        fill_rect(dc,{l+2,t+h,r-2,c.rect.bottom-2},C_DARK);
        fill_rect(dc,{l+2,t+2,r-2,t+h},C_FIELD);
        auto label=[&](RECT b,const wchar_t *s,COLORREF col=C_FG) {
            draw_text(dc,ui_font(14),s,b,col,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        };
        fill_rect(dc,{l+2,t+2,l+uipx(6),t+h},accent);
        // Point toward the selected passage, including cards placed above it.
        int tx=std::clamp(c.x,l+uipx(12),std::max(l+uipx(12),r-uipx(12)));
        bool below=t>c.y;
        int base=below?t:c.rect.bottom;
        for (int j=0;j<uipx(8);++j) {
            int width=uipx(8)-j, yy=base+(below?-j:j);
            fill_rect(dc,{tx-width,yy,tx+width,yy+1},RGB(0,114,111));
        }
        int editLeft=l+uipx(12);
        if (c.hits.size()>1) {
            c.btnNext={l+uipx(6),t+2,l+uipx(72),t+h-2};
            label(c.btnNext,L"下一条",C_MINT);
            editLeft=c.btnNext.right+uipx(2);
        }
        c.btnStar={c.btnClose.left-uipx(42),t+uipx(2),c.btnClose.left-uipx(6),t+h-uipx(2)};
        c.btnEdit={editLeft,t+uipx(5),editLeft+uipx(44),t+h-uipx(5)};
        fill_round(dc,c.btnEdit,uipx(5),RGB(42,82,77));
        label(c.btnEdit,L"编辑",C_MINT);
        draw_text(dc,ui_font(21,false,L"Segoe UI Symbol"),c.full.starred ? L"★" : L"☆",c.btnStar,
                  c.full.starred ? RGB(255,211,94) : C_FG,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        int start=c.btnEdit.right+uipx(2),end=c.btnStar.left;
        if (!c.url.empty()) {
            int mid=(start+end)/2;
            label(c.btnUrl={start,t+2,mid,t+h-2},L"打开网址",C_MINT);
            label(c.btnCopyUrl={mid,t+2,end,t+h-2},L"复制网址",C_MINT);
        } else {
            bool animated=std::any_of(c.pictures.begin(),c.pictures.end(),[](auto &p){return bool(p->motion);});
            auto hint=animated ? L"动图 · 点图放大" : c.autoCard ? L"点击展开" : !c.photos.empty() ? L"点图放大" : c.overflow() ? L"滚动阅读" : L"第 "+std::to_wstring(c.full.first)+L" 页";
            label({start,t+2,end,t+h-2},hint.c_str(),C_SUB);
        }
        draw_text(dc,ui_font(20),L"×",c.btnClose,C_FG,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        int line=uipx(23);
        for (int i=0;i<c.visible;++i) {
            int y0=c.body.top+i*line;
            draw_text(dc,ui_font(15),c.lines[c.firstLine+i],{c.body.left,y0,c.body.right-uipx(7),y0+line},C_FG,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        }
        if (c.overflow()) {
            int len=c.visible*line, thumb=std::max(uipx(12),len*c.visible/(int)c.lines.size());
            int y0=c.body.top+MulDiv(len-thumb,c.firstLine,c.overflow());
            fill_rect(dc,{c.body.right-uipx(4),c.body.top,c.body.right,c.body.bottom},C_BORDER);
            fill_rect(dc,{c.body.right-uipx(4),y0,c.body.right,y0+thumb},C_MINT);
        }
        for (size_t i=0;i<c.pictures.size();++i) {
            auto &pic=*c.pictures[i]; auto &im=pic.image;
            RECT b=c.photoRects[i];
            if (!RectVisible(dc,&b)) continue;
            fill_round(dc,b,uipx(5),C_FIELD);
            if (!im.empty()) {
                double k=std::min({(b.right-b.left)/(double)im.w,(b.bottom-b.top)/(double)im.h,2.0});
                int w=std::max(1,(int)std::lround(im.w*k)),h1=std::max(1,(int)std::lround(im.h*k));
                int xx=(b.left+b.right-w)/2, yy=(b.top+b.bottom-h1)/2;
                draw_image(dc,im,{xx,yy,xx+w,yy+h1},true);
            }
            if (pic.failed || im.empty()) {
                RECT warn{b.left,std::max<LONG>(b.top,b.bottom-uipx(26)),b.right,b.bottom};
                fill_rect(dc,warn,C_FIELD);
                label(warn,!pic.ready ? L"加载中…" : im.empty() ? L"无法预览" : L"仅缩略图",C_SUB);
            }
        }
    }
}

