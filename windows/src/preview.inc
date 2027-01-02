// One PDFium owner per reader process. Only the preview thread touches this API.
// ABI: PDFium 161.0.8216.0 (x64), pypdfium2_raw 5.16.1. Load the local DLL
// on demand so normal reading, startup and maintenance do not pay its cost.
class PreviewEngine {
    HMODULE lib = nullptr;
    void *doc = nullptr;
    void *page = nullptr;
    int loaded = -1, decoded = 0;
    bool initialized = false;
    std::atomic<bool> &recycling;
    // Two bounded buffers for fine movements and reversals. Fast jumps
    // draw only the visible bands. Idle cleanup releases both buffers.
    struct CachedPage {
        std::vector<uint8_t> pixels;
        int page = -1, w = 0, h = 0;
        bool matches(int i,int width,int height) const {
            return page == i && width == w && height == h;
        }
    } current, previous;
    void (*init)() = nullptr;
    void (*destroy)() = nullptr;
    void *(*openDoc)(const char *, const char *) = nullptr;
    void (*closeDoc)(void *) = nullptr;
    int (*pageCount)(void *) = nullptr;
    void *(*openPage)(void *, int) = nullptr;
    void (*closePage)(void *) = nullptr;
    float (*width)(void *) = nullptr;
    float (*height)(void *) = nullptr;
    void *(*bitmap)(int,int,int,void *,int) = nullptr;
    void (*dropBitmap)(void *) = nullptr;
    void (*draw)(void *,void *,int,int,int,int,int,int) = nullptr;
    int (*objects)(void *) = nullptr, (*children)(void *) = nullptr;
    void *(*object)(void *,int) = nullptr, *(*child)(void *,unsigned long) = nullptr;
    int (*type)(void *) = nullptr, (*filters)(void *) = nullptr;
    unsigned long (*filter)(void *,int,void *,unsigned long) = nullptr;
    int (*sizeOfImage)(void *,unsigned *,unsigned *) = nullptr;
    int scanWidth = 0;
    bool jpegScan = false;
    std::span<const PdfPageSize> geometry;
    std::unique_ptr<PdfDoc> scans;
    // For full-page JPEG scans the normal reader can rasterize a rotated
    // image much faster. Use a private document on this worker, so it can
    // prefetch without making the final sharp render wait. The page geometry
    // is shared with the reader, so the first gesture does not parse the book
    // again.
    bool cacheScan(const fs::path &path, int i, int w, int h) {
        if (!jpegScan) return false;
        try {
            if (!scans) {
                auto doc=std::make_unique<PdfDoc>();
                doc->open(path,geometry);
                scans=std::move(doc);
            }
            auto img=scans->render_view({{i,0,h}},w,h,w,0,false,nullptr,0,0,0);
            if (img.w!=w || img.h!=h || img.bpp!=24 || img.empty()) return false;
            for (int j=0;j<h;++j) {
                auto src=img.px.data()+(size_t)j*img.stride;
                auto dst=current.pixels.data()+(size_t)j*w*4;
                for (int k=0;k<w;++k,src+=3,dst+=4) memcpy(dst,src,3);
            }
            return true;
        } catch (...) { return false; }
    }
    // Look only at the leading objects of a newly opened preview page.
    // Bound both recursion and total visits even for deeply nested forms.
    int scan(void *owner, int depth, int &budget) {
        int n = depth ? children(owner) : objects(owner);
        for (int i=0; i<n && budget>0; ++i) {
            --budget;
            void *obj = depth ? child(owner,i) : object(owner,i);
            if (!obj) continue;
            int kind = type(obj);
            if (kind == 5 && depth < 2) {
                if (int width = scan(obj,depth+1,budget)) return width;
            } else if (kind == 3) {
                unsigned w=0,h=0;
                if (!sizeOfImage(obj,&w,&h) || w<1024 || h<900) continue;
                char name[24]{};
                int last = filters(obj)-1;
                if (last>=0 && filter(obj,last,name,sizeof(name))==10) {
                    if (!memcmp(name,"JPXDecode",10)) return (int)std::min(2048u,w/2);
                    // Avoid a second document and an extra full-page RGB
                    // conversion for upright JPEGs. Keep the rotated fast path.
                    if (!depth && n<=3 && !memcmp(name,"DCTDecode",10) &&
                        (w>h)!=(width(page)>height(page))) jpegScan = true;
                }
            }
        }
        return 0;
    }
    // For a large JPEG 2000 scan, ask PDFium for its next lower decode
    // resolution during scrubbing only. Expand backwards in the same band.
    void renderBand(uint8_t *data,int stride,int bw,int bh,int x,int y,int pw,int ph,bool thumbnail=false) {
        int target = scanWidth ? std::max(480,scanWidth*9/10) : pw;
        // Preserve text at high zoom and during slow inspection.
        bool reduce = !thumbnail && pw > target && pw <= scanWidth*3 && bw>1 && bh>1;
        auto scaled = [&](int v) { return reduce ? (int)std::lround((double)v*target/pw) : v; };
        int sw=std::max(1,scaled(bw)), sh=std::max(1,scaled(bh));
        void *bm = bitmap(sw,sh,3,data,stride);
        if (!bm) throw std::bad_alloc();
        draw(bm,page,scaled(x),scaled(y),scaled(pw),std::max(1,scaled(ph)),0,0x01|0x200|(thumbnail || pw<=300 || pw>=1450?0:0x2000));
        dropBitmap(bm);
        if (reduce) {
            for (int j=bh-1; j>=0; --j) {
                auto *dst = reinterpret_cast<uint32_t *>(data+(size_t)j*stride);
                auto *src = reinterpret_cast<uint32_t *>(data+(size_t)((long long)j*sh/bh)*stride);
                // The preview raster is bounded to 16384 pixels per dimension.
                int64_t step = ((int64_t)sw<<24)/bw;
                for (int i=bw-1; i>=0; --i) dst[i]=src[(i*step)>>24];
            }
        }
    }
    bool start() {
        if (lib) return initialized;
        auto path = to_path(exe_path()).parent_path() / L"pdfium.dll";
        lib = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) return false;
#define BIND(field, name) field = reinterpret_cast<decltype(field)>(GetProcAddress(lib, #name)); if (!field) return false
        BIND(init, FPDF_InitLibrary);
        BIND(destroy, FPDF_DestroyLibrary);
        BIND(openDoc, FPDF_LoadDocument);
        BIND(closeDoc, FPDF_CloseDocument);
        BIND(pageCount, FPDF_GetPageCount);
        BIND(openPage, FPDF_LoadPage);
        BIND(closePage, FPDF_ClosePage);
        BIND(width, FPDF_GetPageWidthF);
        BIND(height, FPDF_GetPageHeightF);
        BIND(bitmap, FPDFBitmap_CreateEx);
        BIND(dropBitmap, FPDFBitmap_Destroy);
        BIND(draw, FPDF_RenderPageBitmap);
        BIND(objects, FPDFPage_CountObjects);
        BIND(object, FPDFPage_GetObject);
        BIND(children, FPDFFormObj_CountObjects);
        BIND(child, FPDFFormObj_GetObject);
        BIND(type, FPDFPageObj_GetType);
        BIND(filters, FPDFImageObj_GetImageFilterCount);
        BIND(filter, FPDFImageObj_GetImageFilter);
        BIND(sizeOfImage, FPDFImageObj_GetImagePixelSize);
#undef BIND
        init();
        return initialized = true;
    }
public:
    PreviewEngine(std::atomic<bool> &busy, std::span<const PdfPageSize> sizes):recycling(busy),geometry(sizes) {}
    int decodedCount() const {return decoded;}
    void release(bool keepPixels = false) {
        recycling=true;
        if (page) closePage(page);
        if (doc) closeDoc(doc);
        page = doc = nullptr;
        loaded = -1;
        decoded = 0;
        if (!keepPixels) { current = {}; previous = {}; }
        recycling=false;
    }
    void sleep() {
        release();
        scans.reset();
        if (initialized) destroy();
        initialized = false;
        if (lib) FreeLibrary(lib);
        lib = nullptr;
    }
    ~PreviewEngine() { sleep(); }
    bool render(const fs::path &pdf, int count, const RenderRequest &req, Raster &out, bool ahead = false) {
        if (!initialized && !start()) return false;
        out.w = std::min(req.viewW, req.previewWidth);
        const double k = (double)out.w / req.viewW;
        auto px = [k](int v) { return (int)std::lround(v * k); };
        out.h = std::max(1, px(req.viewH));
        if (out.w < 1 || out.h > 16384 || 1LL*out.w*out.h > 4500000) return false;
        out.stride = out.w * 4;
        out.bpp = 32;
        if (!ahead) out.px.assign((size_t)out.stride * out.h, 38);
        const int x = px(req.xoff), pw = px(req.pageWidth);
        const int left = std::max(0, x), right = std::min(out.w, x + pw);
        for (auto &band : req.bands) {
            int y = px(band.top), ph = px(band.height);
            int top = std::max(0, y), bottom = std::min(out.h, y + ph);
            if (left >= right || top >= bottom) continue;
            bool cacheable = req.cachePage && 1LL * pw * ph <= 5400000 && ph <= 4096 && pw <= 2200;
            if (ahead && !cacheable) return false;
            auto *ptr = ahead ? nullptr : out.px.data() + (size_t)top * out.stride + left * 4;
            auto copyBand = [&]() {
                if (ahead) return;
                const auto *src = current.pixels.data() + ((size_t)(top-y) * pw + left-x)*4;
                for (int i = 0; i < bottom-top; ++i)
                    memcpy(ptr+(size_t)i*out.stride,src+(size_t)i*pw*4,(right-left)*4);
            };
            if (previous.matches(band.page,pw,ph)) std::swap(current,previous);
            if (current.matches(band.page,pw,ph)) {
                copyBand();
                continue;
            }
            if (loaded != band.page) {
                // Reopen only on a real miss. The two copied pages have no
                // PDFium references and still cover subsequent small moves.
                if (req.thumbnail && decoded>=8) release(true);
                if (!doc) {
                    doc = openDoc(utf8(pdf).c_str(), nullptr);
                    if (!doc || pageCount(doc) != count) { release(); return false; }
                }
                if (page) closePage(page);
                loaded = -1;
                page = openPage(doc, band.page);
                if (!page) return false;
                loaded = band.page;
                ++decoded;
                int budget = 16;
                jpegScan = false;
                scanWidth = scan(page,0,budget);
            }
            const double w = width(page), h = height(page);
            if (!(w > 0 && h > 0) || std::abs(w * band.height / (h * req.pageWidth) - 1) > (req.thumbnail ? .5/ph+.5/pw+.003 : .003)) return false;
            if (cacheable) {
                std::swap(current,previous);
                current.page = -1;
                current.pixels.assign((size_t)pw*ph*4,255);
                if (!cacheScan(pdf,band.page,pw,ph))
                    renderBand(current.pixels.data(),pw*4,pw,ph,0,0,pw,ph);
                current.page = band.page; current.w = pw; current.h = ph;
                copyBand();
                continue;
            }
            for (int i = 0; i < bottom - top; ++i)
                memset(ptr + (size_t)i * out.stride, 255, (right - left) * 4);
            // BGRx, annotations, bounded image cache. Negative origin clips the
            // page to the visible band, even when zoomed and panned.
            renderBand(ptr,out.stride,right-left,bottom-top,x-left,y-top,pw,ph,req.thumbnail);
        }
        return true;
    }
};

void ReaderWindow::previewLoop() {
    PreviewEngine engine(previewRecycling,sizes);
    long long handled = 0;
    bool active = false;
    for (;;) {
        RenderRequest req;
        bool tile=false;
        {
            std::unique_lock lock(renderMu);
            auto pending = [&] { return renderStop || !thumbSlot.bands.empty() || (renderLatest.scrub && renderLatest.seq != handled) || releasePreview.seq > handled; };
            // Recycle at a natural pause rather than inside a visible page
            // draw. During a very long gesture cap PDFium's retained resources.
            bool pause=engine.decodedCount()>=36;
            if (active && !renderCv.wait_for(lock, std::chrono::milliseconds(pause?180:1100), pending)) {
                lock.unlock();
                if (pause) engine.release(true);
                else { engine.sleep(); active=false; }
                continue;
            }
            if (!active) renderCv.wait(lock, pending);
            if (renderStop) return;
            if (renderLatest.scrub && renderLatest.seq!=handled) {
                req=renderLatest; handled=req.seq;
            } else if (releasePreview.seq > handled) {
                req=releasePreview; handled=req.seq;
            } else {
                tile=true; req=std::move(thumbSlot); thumbSlot={};
            }
        }
        if (tile) {
            active=true;
            auto m=std::make_unique<CropMsg>();
            m->key=req.bands[0].page; m->generation=(int)req.seq;
            try {
                Raster raster;
                if (file_stamp(pdf).same_revision(atOpen) && engine.render(pdf,count,req,raster)) {
                    m->img.w=raster.w; m->img.h=raster.h; m->img.px=std::move(raster.px);
                }
            } catch (...) {}
            m->retry=m->img.empty();
            if (alive->load() && PostMessageW(hwnd,BM_CROP,0,(LPARAM)m.get())) m.release();
            continue;
        }
        try {
            active = true;
            auto start = std::chrono::steady_clock::now();
            auto raster = std::make_shared<Raster>();
            if (req.span.delta) {
                req.viewH+=std::abs(req.span.delta);
                req.y-=std::max(0,req.span.delta);
                req.bands=std::move(req.spanBands);
            }
            if (file_stamp(pdf).same_revision(atOpen) && engine.render(pdf, count, req, *raster)) {
                auto cost = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                if (!renderStop && alive->load()) {
                    auto *fm = new FrameMsg();
                    fm->top=req.y; fm->cost=cost; fm->seq=req.seq; fm->span=req.span;
                    fm->pageWidth=req.pageWidth; fm->left=req.xoff;
                    fm->buffered=req.span.delta!=0;
                    fm->low = true; fm->preview=true; fm->raster = std::move(raster);
                    if (!PostMessageW(hwnd, BM_FRAME, 0, (LPARAM)fm)) delete fm;
                }
                if (engine.decodedCount()>=(req.previewWidth<=1120 ? 144 : 96)) {
                    engine.release(true);
                    continue;
                }
                // Only speculate one page, after dispatching the visible frame.
                if (!req.assist && req.nextBand.page >= 0 && cost < .018 && !renderStop) {
                    {
                        std::lock_guard lock(renderMu);
                        if (renderLatest.seq != handled) continue;
                    }
                    req.bands = {req.nextBand};
                    Raster unused;
                    engine.render(pdf,count,req,unused,true);
                }
                continue;
            }
        } catch (...) {}
        // Unsupported document or missing library: use the normal MuPDF worker.
        std::lock_guard lock(renderMu);
        usePreview = false;
        if (!thumbSlot.bands.empty()) {
            auto m=std::make_unique<CropMsg>();
            m->key=thumbSlot.bands[0].page; m->generation=(int)thumbSlot.seq; m->retry=true;
            thumbSlot={};
            if (alive->load() && PostMessageW(hwnd,BM_CROP,0,(LPARAM)m.get())) m.release();
        }
        renderLatest.scrub = false;
        renderCv.notify_one();
        return;
    }
}
