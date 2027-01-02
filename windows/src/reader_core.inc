// Included by reader.cpp after ReaderWindow declaration.
// Core view, rendering, background work, search, labels and persistence.

void ReaderWindow::later(UINT id, int ms, std::function<void()> fn) {
    timers.erase(id);
    KillTimer(hwnd, id);
    if (!fn || closed) return;
    timers[id] = std::move(fn);
    SetTimer(hwnd, id, (UINT)std::max(1, ms), nullptr);
}

static double time_now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static std::wstring wstr(const std::string &s) { return to_wide(s); }
static std::string str8(const std::wstring &s) { return to_utf8(s); }
static bool parse_uint(const std::wstring &s, int &out) {
    std::wstring t = s;
    while (!t.empty() && t.front() <= L' ') t.erase(t.begin());
    while (!t.empty() && t.back() <= L' ') t.pop_back();
    if (t.empty() || t.size() > 7) return false;
    long long v = 0;
    for (wchar_t c : t) { if (c < L'0' || c > L'9') return false; v = v * 10 + (c - L'0'); }
    out = (int)v;
    return true;
}

std::vector<ViewBand> ReaderWindow::bandsFor(long long top, int span) const {
    if (!span) span = viewH;
    std::vector<ViewBand> bands;
    if (!count || edges.empty() || viewH <= 0) return bands;
    int i = index(top);
    for (; i < count && edges[i] < top + span && (int)bands.size() < 40; ++i) {
        ViewBand b; b.page = i; b.top = (int)(edges[i] - top); b.height = heights[i];
        bands.push_back(b);
    }
    return bands;
}

void ReaderWindow::layout(int w, int h, std::optional<int> newZ, std::optional<std::pair<int, int>> anchor) {
    if (!count || w < 1 || h < 1) return;
    double p = position();
    if (anchor && !edges.empty()) {
        int ax = anchor->first, ay = anchor->second;
        p = position(y + ay);
        u = (ax - x) / (double)pageWidth;
    }
    const auto previousTop=y;
    const bool changedView=viewW!=w || viewH!=h || (newZ && *newZ!=z);
    viewW = w; viewH = h;
    if (newZ) z = std::max(40, std::min(300, *newZ));
    pageWidth = std::max(16, std::min(30000, (int)std::lround((viewW - 16.0) * z / 100.0)));
    heights.resize(count);
    edges.resize(count + 1);
    edges[0] = 0;
    for (int i = 0; i < count; ++i) {
        double hh = (double)pageWidth * sizes[i].h / sizes[i].w;
        heights[i] = std::max(1, std::min(10000000, (int)std::lround(hh)));
        edges[i + 1] = edges[i] + heights[i] + 8;
    }
    extent = edges[count];
    if (count >= 2) extent = std::max(extent, edges[count - 1] + viewH + 8);
    long long targetY = pixel(p) - (anchor ? anchor->second : 0);
    long long xx = std::llround((anchor ? anchor->first : viewW / 2.0) - pageWidth * u);
    moveTo(targetY, (int)xx, newZ.has_value() && ready, !ready);
    if (originValid && changedView && previousTop==y && resultsState.follow) readingPositionChanged();
    if (!ready) invalidate();
    if (!barShown) layoutInputs();
}

void ReaderWindow::applySize() {
    if (hidden || closed || !hwnd) return;
    int w = std::max(1, W - uipx(22)), h = H;
    if (w < 30 || h < 30) return;
    switching = false;
    if (w != viewW || h != viewH) layout(w, h, std::nullopt, std::nullopt);
    else request(false, -1);
}

void ReaderWindow::moveTo(long long ny, std::optional<int> nx, bool persist, bool defer) {
    if (edges.empty()) return;
    if (draggingSlider) {
        drag.mode = DragMode::None;
        if (GetCapture() == hwnd) ReleaseCapture();
    }
    if (sliderActive) sliderDone();
    const int oldX = x;
    if (nx) x = *nx;
    if (pageWidth > viewW) x = (int)std::lround(std::max((double)(viewW - pageWidth), std::min(0.0, (double)x)));
    else x = (viewW - pageWidth) / 2;
    long long maxY = std::max(0LL, extent - viewH - 8);
    if (ny < 0) ny = 0;
    if (ny > maxY) ny = maxY;
    // A drag clamped at the page edge has no new pixels or progress to save.
    if (drag.mode == DragMode::Pan && drag.moved && oldX == x && ny == y && coversView() && !defer) return;
    starHits.clear();
    if (ny != y) direction = ny > y ? 1 : -1;
    const auto previousY=y;
    y = ny;
    if (originValid && y!=previousY) readingPositionChanged();
    // A finished selection belongs to the paper. Never leave a detached
    // action bar on another page. Live edge drags still span multiple pages.
    if (selection.active && drag.mode==DragMode::None) {
        bool visible=false;
        for (const auto &[pg,boxes]:selection.parts) {
            int i=pg-1;
            if (i<0 || i>=count || edges[i+1]<=y || edges[i]>=y+viewH) continue;
            for (const auto &b:boxes) {
                if (x+b[2]*pageWidth<=0 || x+b[0]*pageWidth>=viewW ||
                    edges[i]+b[3]*heights[i]<=y || edges[i]+b[1]*heights[i]>=y+viewH) continue;
                visible=true; break;
            }
            if (visible) break;
        }
        if (!visible) {
            selection.active=false;
            if (markPressed && GetCapture()==hwnd) ReleaseCapture();
        } else {
            selBarX=std::clamp(selBarX+x-oldX,0,viewW);
            selBarY=(int)std::clamp<long long>(selBarY+previousY-y,0,viewH);
        }
        selBarRect={}; selButtons.clear(); invalidate();
    }
    u = pageWidth > viewW ? (viewW / 2.0 - x) / pageWidth : 0.5;
    hoverNote.clear();
    closeCards();
    predict = -1;
    lastMove = time_now_s();
    if (persist && !originValid) {
        dirty = true;
        later(TM_SAVE, 750, [this]() { save(); });
    }
    cancelTimer(TM_TURN);
    // Search protects the saved position, not the display cache. A pan
    // or wheel gesture can reuse the same pixels in either reading mode.
    if (!defer) request(false, -1, ready && !restoring);
    if (titlePage != currentPage() || (barShown && barMode != BarMode::Resume)) syncInputs();
    later(TM_AUTO, 680, [this]() { autoNotes(); });
}

void ReaderWindow::go(double p, const Stop *v, bool remember, const std::string &why, double offset, std::optional<double> center) {
    if (!count || edges.empty()) return;
    cancelTimer(TM_WHEEL);
    sliderDone();
    const bool continuingTurn=timers.count(TM_TURN)!=0;
    Stop before = currentState();
    selection.active = false;
    cropMode = false;
    SetFocus(hwnd);
    if (v) {
        if (v->z != z) layout(viewW, viewH, v->z, std::nullopt);
        u = v->u;
    }
    if (center && pageWidth > viewW) u = std::max(0.0, std::min(1.0, *center));
    if (p < 0) p = 0; if (p >= count) p = count - 0.0001;
    long long targetY = pixel(p) - (long long)offset;
    long long targetX = std::llround((double)viewW / 2.0 - (double)pageWidth * u);
    moveTo(targetY, (int)targetX, !originValid, true);
    if (remember && !originValid) {
        readingPath.record(before, currentState(), why);
    }
    double tnow = time_now_s();
    double elapsed = tnow - savedLastTurn;
    bool discrete = !remember && !v && !originValid && !restoring && ready;
    savedLastTurn = discrete ? tnow : 0;
    double distance = std::abs(position() - before.p);
    int step = currentPage() - (int)before.p;
    if (discrete && std::abs(step) == 1 && std::abs(position() - currentPage()) < 0.001) {
        int future = currentPage() + step;
        // One adjacent step makes a one-frame prediction useful immediately,
        // especially on scanned pages. Never speculate during key repeat.
        if (elapsed>=.1 && future>=0 && future<count && 1LL*viewW*viewH<=4500000 && !pressure.low())
            predict = future;
        turnStep = step;
    } else {
        turnStep = 0;
    }
    bool rapid = discrete && elapsed < 0.075 && distance > 0.45;
    if (rapid && predict < 0) {
        // Like a slider reversal, start a fresh sequence on a direction
        // change. A decode slower than the key repeat must still be visible.
        int dir=position()>before.p ? 1 : -1;
        if (!continuingTurn || dir!=rapidTurnDir) turnFloor=renderReqSeq+1;
        rapidTurnDir=dir;
        request(true, -1);
        later(TM_TURN, 75, [this]() { request(false, predict); });
    } else {
        request(false, predict);
    }
    if (labels.empty() && !labelsReady) startLabels();
    invalidate();
}

void ReaderWindow::finishTurn(int dir) {
    if (dir!=rapidTurnDir || !timers.count(TM_TURN)) return;
    cancelTimer(TM_TURN);
    request(false,predict);
}
void ReaderWindow::turn(int step) {
    int i = currentPage() + step;
    if (i < 0 || i >= count) return;
    // Paging updates the document, not the main toolbar's lifetime.
    // Keep both pinned and hover modes, even during an active search.
    if (barShown && barMode==BarMode::Normal) {
        zoomOpen=false;
        hidePanel();
    } else if (originValid) minimizeSearch();
    else if (panel!=PanelKind::None) hidePanel();
    go(i, nullptr, false);
}

void ReaderWindow::back(bool forward, int steps) {
    if (drag.mode != DragMode::None) return;
    if (originValid) {
        if (!forward) finishSearch(SearchExit::Return);
        else say(L"请先选择“从这里读”或“返回原位”");
        return;
    }
    sliderDone();
    Stop cur = currentState();
    Stop t = cur;
    auto res = readingPath.travel(t, forward, steps);
    if (res) go(res->p, &*res, false);
    else say(forward ? L"没有可前进的位置" : L"没有可后退的位置");
}

void ReaderWindow::zoomBy(int delta) {
    int next = std::clamp(z + delta, 40, 300);
    if (z != next) layout(viewW, viewH, next, std::nullopt);
}

void ReaderWindow::fitPage() {
    int i = currentPage();
    if (i < 0 || i >= count) return;
    double pw = sizes[i].w, ph = sizes[i].h;
    double target = std::min(100.0, 100.0 * viewH * pw / (viewW - 16.0) / ph);
    shutBar();
    layout(viewW, viewH, (int)std::lround(target), std::nullopt);
    go(i, nullptr, false);
    if (heights[i] <= viewH + 2) say(L"整页显示 · " + std::to_wstring(z) + L"%");
    else say(L"已缩至 " + std::to_wstring(z) + L"% · 页面较长，请滚动阅读");
}

void ReaderWindow::wheelZoom(int next, int sx, int sy) {
    // Snapshot the original page-relative coordinates once. Never stretch
    // a preview of a preview. A fast sharp result wins without extra painting.
    ZoomPreview preview;
    if (ready && !restoring && !sliderActive && !fastDrag && !switching &&
        front && !frontLow && bufferWidth>0 && !selection.active &&
        drag.mode==DragMode::None && !cropMode && !hasPageOverlay()) {
        if (zoomPreview.seq && zoomPreview.seq==renderReqSeq) preview=zoomPreview;
        else if (frontSeq==renderReqSeq || coversView()) {
            int i=index(y);
            if (y+viewH<=edges[i]+heights[i])
                preview={frontSeq,i,heights[i],bufferTop-edges[i],false};
        }
    }
    continuingZoom=preview.painted && frontSeq<renderReqSeq;
    layout(viewW,viewH,next,std::make_pair(sx,sy));
    continuingZoom=false;
    zoomPreview={};
    if (!preview.seq || frontSeq==renderReqSeq || pageWidth<=bufferWidth ||
        y<edges[preview.page] || y+viewH>edges[preview.page]+heights[preview.page]) return;
    preview.seq=renderReqSeq;
    zoomPreview=preview;
    if (preview.visible) invalidate();
    else if (!timers.count(TM_LOWRES)) later(TM_LOWRES,36,[this]() {
        if (!hidden && !closed && zoomPreview.seq==renderReqSeq && frontSeq<renderReqSeq) {
            zoomPreview.visible=true;
            invalidate();
        }
    });
}
void ReaderWindow::wheel(int delta, bool ctrl, int sx, int sy) {
    if (edges.empty() || hidden || !delta) return;
    cancelTimer(TM_TAP);
    // top edge hover not needed when wheel
    if (ctrl) {
        cancelTimer(TM_WHEEL);
        zoomRemainder+=delta;
        int ticks=zoomRemainder/WHEEL_DELTA;
        zoomRemainder%=WHEEL_DELTA;
        if (ticks) wheelZoom(z + ticks*10,sx,sy);
        return;
    }
    zoomRemainder = 0;
    double step = -delta * std::min(150.0, viewH * 0.18) / 120.0;
    // A reversal cancels the remaining travel from previous wheel events.
    if (timers.count(TM_WHEEL) && (wheelGoal - y) * step < 0) cancelTimer(TM_WHEEL);
    long long base = timers.count(TM_WHEEL) ? wheelGoal : y;
    wheelGoal = std::clamp(base + std::llround(step), 0LL, std::max(0LL, extent - viewH - 8));
    if (wheelGoal==y) {
        if (timers.count(TM_WHEEL)) cancelTimer(TM_WHEEL);
        return;
    }
    if (!timers.count(TM_WHEEL)) {
        wheelTime = time_now_s() - 0.013;
        wheelTick();
    }
}

void ReaderWindow::wheelTick() {
    double t = time_now_s();
    double d = (double)(wheelGoal - y);
    auto step = std::llround(d * (1 - std::pow(0.01, (t - wheelTime) / 0.132)));
    wheelTime = t;
    if (!d) return;
    if (std::abs(d) <= 2 || !step || std::abs(step)>=std::abs(d)) { moveTo(wheelGoal); return; }
    moveTo(y + step);
    // Account for time already spent on this step. Never catch up by
    // replaying missed ticks. wheelTick integrates actual elapsed time.
    if (wheelTimer.arm(.012 - (time_now_s() - wheelTime))) {
        timers[TM_WHEEL] = [this]() { wheelTick(); };
    } else {
        later(TM_WHEEL, 12, [this]() { wheelTick(); });
    }
}

void ReaderWindow::advanceScrub(long long seq,ScrubSpan span) {
    if (frontSeq!=seq || !fastDrag || !sliderActive || renderReqSeq!=seq) return;
    double elapsed=time_now_s()-span.start;
    double f=std::clamp((elapsed+.008)/span.duration,0.,1.);
    sourceY=std::max(0,-span.delta)+(int)std::lround(span.delta*f);
    invalidate();
    if (f<1) {
        auto next=[this,seq,span](){ advanceScrub(seq,span); };
        if (scrubTimer.arm(std::min(.011,span.duration*(1-f)))) timers[TM_SCRUB_STEP]=next;
        else later(TM_SCRUB_STEP,12,next);
    }
}

void ReaderWindow::choosePreview(long long ny, double now, double interval, bool continuing) {
    // Estimate motion in pages per second, with a screen-distance floor
    // for tall pages at high zoom. Smooth by elapsed time, not report count.
    const double screens=std::abs(double(ny-y))/viewH;
    const double travel=std::max(std::abs(position(ny)-position()),screens*.40);
    const double dt=(!continuing && screens>1.25) ? std::min(interval,.016) : interval;
    const double rate=travel/dt;
    if (!continuing) {
        previewRate=travel/std::max(.008,dt);
        previewTier=0;
    } else {
        double weight=1-std::exp(-dt/.023);
        previewRate+=(rate-previewRate)*weight;
    }
    // A single track jump must not keep the following fine moves blurry.
    previewRate=std::min(previewRate,200.);
    // Keep resolution stable around every boundary (two page cache keys).
    constexpr double slower[]={16,32,60,105}, faster[]={20,40,76,130};
    while (previewTier<4 && previewRate>faster[previewTier]) ++previewTier;
    while (previewTier>0 && previewRate<slower[previewTier-1]) --previewTier;
    int tier=previewTier;
    // An assist frame may win the race and hide a slow preview decode.
    // Count a missed position too. Keep the tier across changes of page
    // aspect ratio, so alternating portrait/landscape pages reuse the cache.
    if (continuing && frontSeq<renderReqSeq && now-lastPreview>.068)
        previewBusyUntil=now+.55;
    const bool busy=now<previewBusyUntil;
    if (busy && tier<4) ++tier;
    // Bound portrait / high-DPI previews too. Oversized preview rasters
    // otherwise cause the preview worker to shut down for the whole book.
    // Drop at most one tier under load. A slower drag then retains at
    // least the resolution of the next faster tier under light load.
    constexpr int caps[]={2560,1408,1280,1088,896};
    constexpr double scale[]={1.,.82,.69,.57,.48};
    const int budget=(int)std::sqrt(4490000.*viewW/viewH);
    previewWidth=std::max(1,std::min({caps[tier],budget,
        std::max(640,(int)std::lround(viewW*scale[tier])),viewW}));
    conserveScrub=pressure.low();
#ifdef PDFSHELF_TEST
    conserveScrub=conserveScrub || testScrubPressure;
#endif
    // A small contiguous viewport can still animate without holding two
    // full-page rasters or starting a second simultaneous decode.
    if (conserveScrub) previewWidth=std::min(previewWidth,1120);
    cacheScrub=previewTier<=1 && travel<.85 && !conserveScrub;
}

void ReaderWindow::sliderMoveTo(double frac) {
    if (edges.empty()) return;
    long long maxY = std::max(0LL, extent - viewH - 8);
    long long ny = (long long)std::llround(std::max(0.0, std::min(1.0, frac)) * (double)maxY);
    if (ny == y) return;
    const auto now = time_now_s();
    int dir = ny > y ? 1 : -1;
    cancelTimer(TM_SCRUB_STEP);
    bool continuing=fastDrag && dir==direction;
    if (!continuing) {
        previewFloor = renderReqSeq + 1;
        previewRate = 0;
        lastPreview = now;
    }
    if (!sliderActive) {
        previewBusyUntil=lastSlowPreview=0;
        if (!previewThread.joinable() && usePreview) {
            try { previewThread = std::thread([this]() { previewLoop(); }); }
            catch (...) { usePreview = false; }
        }
        sliderActive = true;
        invalidate();
        cancelTimer(TM_WHEEL);
        cancelTimer(TM_SETTLE);
        cancelTimer(TM_TURN);
        cancelTimer(TM_AHEAD);
        predict = -1;
        sliderStart = currentState();
        selection.active = false;
        closeCards();
        hoverNote.clear();
        cancelTimer(TM_SAVE);
        cancelTimer(TM_AUTO);
    }
    const double interval=std::clamp(now-previewTime,.001,.15);
    choosePreview(ny,now,interval,continuing);
    previewTime=now;
    bool fine=previewTier==0;
    scrubSpan={};
    long long dy=ny-y;
    const long long oldY=y;
    const double oldBadge=badgeY;
    const bool hadBadge=badgeShown;
    // Span coordinates stay in document pixels even on a scaled preview.
    if (fine && interval>=.023 && std::abs(dy)<=viewH*1.6 &&
        (viewH+std::abs(dy))*previewWidth*double(previewWidth)/viewW<=(conserveScrub ? 1800000 : 4490000) &&
        front && bufferTop+sourceY==y && bufferWidth==pageWidth && bufferLeft==x) {
        scrubSpan={(int)dy,now,std::clamp(interval*.82,.024,.050)};
    }
    direction = dir;
    y = ny;
    if (originValid) readingPositionChanged();
    fastDrag = true;
    request(true, -1);
    int p = currentPage();
    badgeText = L"PDF  " + std::to_wstring(p + 1) + L" / " + std::to_wstring(count);
    if (p < (int)labels.size() && labels[p]) badgeText += L"    印刷页  " + std::to_wstring(labels[p]);
    badgeShown = true;
    badgeY = std::max(35.0, std::min((double)H - 35, (double)H * (double)y / (double)std::max(1LL, extent)));
    // Repaint the page when the worker delivers pixels, not at mouse polling rate.
    // Only the thumb and its label move until a new raster is ready.
    const int th=thumbHeight(), margin=uipx(22);
    const double track=(H-th)/double(std::max(1LL,maxY));
    const int a=(int)(std::min(oldY,y)*track);
    const int b=(int)(std::max(oldY,y)*track)+th;
    const int lowBadge=(int)(hadBadge ? std::min(oldBadge,badgeY) : badgeY);
    const int highBadge=(int)(hadBadge ? std::max(oldBadge,badgeY) : badgeY);
    RECT strip{std::max(0,viewW-uipx(320)),std::min(a-1,lowBadge-margin),W,std::max(b+1,highBadge+margin)};
    InvalidateRect(hwnd, &strip, FALSE);
    later(TM_SLIDER, fine ? 108 : 78, [this]() {
        if (sliderActive && fastDrag) {
            fastDrag = false;
            request(false, -1, false, true);
        }
    });
}

void ReaderWindow::sliderDone() {
    cancelTimer(TM_SCRUB_STEP);
    if (frontLow && buffered && frontSeq==renderReqSeq && front && y>=bufferTop)
        sourceY=(int)(y-bufferTop);
    draggingSlider = false;
    if (!sliderActive) {
        badgeShown = false;
        return;
    }
    sliderActive = false;
    if (fastDrag) {
        fastDrag = false;
        request(false, -1, false, true);
    }
    badgeShown = false;
    cancelTimer(TM_SLIDER);
    syncInputs();
    invalidate();
    if (!originValid) {
        double moved = std::abs((double)y - (double)pixel(sliderStart.p));
        if (moved > viewH * 0.85) readingPath.record(sliderStart, currentState(), "滚动条");
        dirty = true;
        later(TM_SAVE, 420, [this]() { save(); });
    }
    later(TM_AUTO, 600, [this]() { autoNotes(); });
}

// ---------------- rendering threads ----------------
// Keep each worker's document private. Only immutable geometry is reusable,
// and only while the file still matches the copy identified at startup.
void ReaderWindow::openWorker(PdfDoc &doc) const {
    auto same=[&] {
        auto st=file_stamp(pdf);
        return st.same_revision(atOpen);
    };
    if (!stamp_valid(atOpen)) { doc.open(pdf); return; }
    if (!same()) throw std::runtime_error("原书已变化，请重新打开");
    doc.open(pdf,sizes);
    if (doc.count()!=count || !same()) {
        doc.close();
        throw std::runtime_error("原书已变化，请重新打开");
    }
}
void ReaderWindow::renderLoop() {
    PdfDoc doc;
    bool opened = false;
    std::shared_ptr<Raster> prior;
    long long priorY = 0;
    int priorPageWidth = 0, priorXoff = 0, priorViewW = 0;
    std::shared_ptr<Raster> ahead;
    long long aheadY = 0;
    int aheadPageWidth = 0, aheadXoff = 0, aheadViewW = 0, aheadViewH = 0;
    long long handled = 0;
    using Clock = std::chrono::steady_clock;
    Clock::time_point batchLimit{};
    while (true) {
        RenderRequest req;
        {
            std::unique_lock<std::mutex> lk(renderMu);
            renderCv.wait(lk, [&] { return renderStop || trimRender || ((!renderLatest.scrub || renderLatest.assist) && renderLatest.seq != handled); });
            if (renderStop) break;
            if (trimRender) {
                trimRender=false;
                lk.unlock();
                ahead.reset();
                prior.reset();
                if (opened) doc.empty_store();
                continue;
            }
            // Only coalesce an expensive, ongoing wheel gesture already
            // showing a preview. Other requests and shutdown wake us at once.
            const auto due=std::min(batchLimit,renderLatest.zoomDeadline);
            if (due>Clock::now() && renderCv.wait_until(lk,due,[&,seq=renderLatest.seq] {
                return renderStop || trimRender || renderLatest.seq!=seq;
            })) continue;
            req = renderLatest;
            handled = req.seq;
            if (req.assist) req.previewWidth=std::min(req.previewWidth,896);
        }
        try {
            if (!opened) { openWorker(doc); opened = true; }
            bool reuseAhead = !req.low && ahead && aheadY == req.y && aheadPageWidth == req.pageWidth && aheadXoff == req.xoff &&
                              aheadViewW == req.viewW && aheadViewH == req.viewH;
            std::shared_ptr<Raster> ras;
            auto renderBegin=time_now_s();
            double cost = 0;
            std::weak_ptr<Raster> copiedFrom;
            if (req.low) {
                const auto start = std::chrono::steady_clock::now();
                ras = std::make_shared<Raster>(doc.render_view(req.bands, req.viewW, req.viewH, req.pageWidth, req.xoff, true, nullptr, 0, 0, 0, req.previewWidth));
                cost = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            } else if (reuseAhead) {
                ras = ahead; ahead.reset();
            } else {
                const Raster *p = nullptr;
                long long dy = 0;
                if (prior && priorPageWidth == req.pageWidth && priorXoff == req.xoff && priorViewW == req.viewW) {
                    p = prior.get(); dy = req.y - priorY;
                    copiedFrom=prior;
                }
                ras = std::make_shared<Raster>(doc.render_view(req.bands, req.viewW, req.viewH, req.pageWidth, req.xoff, false, p, dy, (double)req.y, (double)priorY));
            }
            if (!req.low) {
                cost=time_now_s()-renderBegin;
                prior = ras; priorY = req.y; priorPageWidth = req.pageWidth; priorXoff = req.xoff; priorViewW = req.viewW;
                if (ahead && !reuseAhead) ahead.reset();
            }
            batchLimit=(!req.low && cost>.065) ?
                Clock::now()+std::chrono::milliseconds(220) : Clock::time_point{};
            if (!renderStop && alive->load()) {
                auto *fm = new FrameMsg();
                fm->copiedFrom=copiedFrom;
                fm->buffered = req.buffered; fm->left = req.xoff; fm->pageWidth = req.pageWidth;
                fm->top = req.y; fm->cost = cost; fm->seq = req.seq; fm->low = req.low; fm->raster = ras;
                if (!PostMessageW(hwnd, BM_FRAME, 0, (LPARAM)fm)) delete fm;
            }
            // pre-render the predicted next screen if nothing newer arrived
            if (!req.low && req.predictPage >= 0 && !req.predictBands.empty() && !renderStop) {
                bool newer = false;
                {
                    std::lock_guard<std::mutex> lk(renderMu);
                    newer = renderLatest.seq != handled || renderStop;
                }
                if (!newer && !pressure.low()) {
                    auto ar = std::make_shared<Raster>(doc.render_view(req.predictBands, req.viewW, req.viewH, req.pageWidth, req.xoff, false, nullptr, 0, 0, 0));
                    ahead = ar; aheadY = req.predictY; aheadPageWidth = req.pageWidth; aheadXoff = req.xoff; aheadViewW = req.viewW; aheadViewH = req.viewH;
                }
            }
        } catch (const std::exception &e) {
            lastLayerError = e.what();
        }
    }
}

void ReaderWindow::bgLoop() {
    trim_cache(key);
    PdfDoc doc;
    bool opened = false;
    long long seq = 0;
    while (true) {
        BgJob job;
        {
            std::unique_lock<std::mutex> lk(bgMu);
            bgCv.wait(lk, [&] { return bgStop || !bgQueue.empty(); });
            if (bgStop) break;
            std::pop_heap(bgQueue.begin(), bgQueue.end(), BgCmp{});
            job=std::move(bgQueue.back()); bgQueue.pop_back();
        }
        try {
            if (!opened) { openWorker(doc); opened = true; }
            job.fn(doc);
        } catch (...) {
            // retry once with a fresh document next time
            opened = false;
            try { doc.close(); } catch (...) {}
        }
    }
}
void ReaderWindow::runBg(int prio, std::function<void(PdfDoc &)> fn, ViewRead read, int page) {
    if (bgStop) return;
    {
        std::lock_guard<std::mutex> lk(bgMu);
        bgQueue.push_back({prio, ++bgCounter, std::move(fn),read,page});
        std::push_heap(bgQueue.begin(),bgQueue.end(),BgCmp{});
    }
    bgCv.notify_one();
}
void ReaderWindow::request(bool low, int predictPage, bool moving, bool settleSlider) {
    if (!count || hidden || closed || edges.empty()) return;
    deferSamplesUntil.store(GetTickCount64()+160,std::memory_order_relaxed);
    RenderRequest r;
    r.seq = renderReqSeq + 1;
    if (continuingZoom && pageWidth>bufferWidth && !low &&
        y>=edges[zoomPreview.page] && y+viewH<=edges[zoomPreview.page]+heights[zoomPreview.page])
        r.zoomDeadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(40);
    r.viewW = viewW; r.viewH = viewH; r.pageWidth = pageWidth; r.xoff = (int)std::llround((double)x);
    r.y = y; r.low = low;
    if (fastDrag && low) r.previewWidth = previewWidth;
    // Quantized, full-resolution margins. Move the visible rectangle immediately
    // within the existing pixels while the next strip is filled off the UI thread.
    if (moving && !low && viewW >= 240 && viewH >= 180 && viewW <= 16000 && viewH <= 15600 && 1LL*(viewW+384)*(viewH+640) <= 15000000) {
        int step = std::clamp(viewH/3,96,320);
        int guard = step/2;
        int extraX = std::min(384,std::max(0,pageWidth-viewW));
        r.xoff = extraX ? -std::clamp(((-x+96)/192)*192-192,0,pageWidth-viewW-extraX) : x;
        r.viewW += extraX;
        // Anchor the grid to this page. At its start a forward gesture
        // should never have to parse the previous page merely for a margin.
        long long start = edges[index(y)];
        long long tile = start + (y-start+guard)/step*step-step;
        bool firstStrip = direction>0 && y-start<guard/2;
        // Carry a half-step behind and ahead of the viewport. At the top,
        // start with a short strip and reuse it in the first regular block.
        r.y = std::max(direction>0 ? start : 0LL,tile);
        r.viewH += firstStrip ? guard : 2*step;
        r.buffered = true;
        // Skip the very short starter strip when the first paint was
        // expensive. Never grow beyond the normal two-step budget or load
        // an extra page for the sake of this optimization.
        if (firstStrip && slowPage==index(y) && r.y+viewH+2*step<=start+heights[slowPage])
            r.viewH=viewH+2*step;
        if (coversView()) {
            useBuffer();
            // Keep the current pixels across a page boundary if they
            // already contain the entire short strip in the new request.
            bool same = bufferTop == r.y && front->h == r.viewH;
            bool stripCovered = firstStrip && bufferTop+front->h >= r.y+r.viewH;
            if ((same || stripCovered) && bufferLeft == r.xoff && front->w == r.viewW) {
                frontSeq = ++renderReqSeq;
                ensureLayers();
                return;
            }
        }
    }
    // Pointer events within a single tile share the pending high-resolution
    // render. Acceptance of that frame uses the latest viewport coordinates.
    if (r.buffered) {
        bool pending;
        {
            std::lock_guard lock(renderMu);
            const auto &p = renderLatest;
            pending = p.buffered && p.seq == renderReqSeq && p.seq > frontSeq &&
                      p.pageWidth == r.pageWidth && p.viewW == r.viewW && p.viewH == r.viewH &&
                      p.xoff == r.xoff && p.y == r.y;
        }
        if (pending) { ensureLayers(); return; }
    }
    renderReqSeq = r.seq;
    r.bands = bandsFor(r.y,r.viewH);
    r.cachePage=fastDrag && low && cacheScrub;
    if (fastDrag && low && scrubSpan.delta) {
        r.span=scrubSpan;
        r.spanBands=bandsFor(y-std::max(0,r.span.delta),viewH+std::abs(r.span.delta));
    }
    if (r.cachePage && r.bands.size()==1 && previewRate<24) {
        int next = r.bands.front().page + direction;
        if (next >= 0 && next < count)
            r.nextBand = {next,0,heights[next]};
    }
    if (predictPage >= 0 && predictPage < count && 1LL * viewW * viewH < 4500000) {
        r.predictPage = predictPage;
        r.predictY = std::min(edges[predictPage], extent - viewH - 8);
        if (r.predictY < 0) r.predictY = edges[predictPage];
        r.predictBands = bandsFor(r.predictY);
    }
    {
        std::lock_guard<std::mutex> lk(renderMu);
        r.scrub = fastDrag && low && usePreview;
        // A complex page can occupy PDFium for several input intervals.
        // Let the otherwise idle renderer cover a newer position only then.
        r.assist=r.scrub && !conserveScrub && (previewRecycling || (previewTime-lastPreview>.050 && frontSeq+1<r.seq)) &&
                 std::thread::hardware_concurrency()>=4;
        // Retain just the final exact preview while the sharp pass starts.
        // A new request cancels it. The preview worker deduplicates by seq.
        releasePreview = {};
        if (settleSlider && renderLatest.scrub && renderLatest.seq+1==r.seq &&
            renderLatest.seq>frontSeq && renderLatest.y==y && renderLatest.xoff==x &&
            renderLatest.pageWidth==pageWidth && renderLatest.viewW==viewW && renderLatest.viewH==viewH)
            releasePreview = std::move(renderLatest);
        renderLatest = r;
    }
    renderCv.notify_all();
    ensureLayers();
}

// Only the UI owns pending sets. Remove only queued reads, never in-flight
// work, explicit commands, search results, or pages needed for a selection.
void ReaderWindow::updateViewReads(int first, int last) {
    if (first==bgFirst && last==bgLast && bgNotes==noteGeneration) return;
    bool changed=bgNotes!=noteGeneration;
    bgFirst=first; bgLast=last; bgNotes=noteGeneration;
    std::lock_guard lock(bgMu);
    std::erase_if(bgQueue,[&](const BgJob &job) {
        int i=job.page;
        if (job.read==ViewRead::Notes) {
            if (!changed && i>=first-1 && i<=last+1) return false;
            notePending.erase(i);
            return true;
        }
        if (job.read!=ViewRead::Layer) return false;
        if (i>=first && i<=last) return false;
        if (drag.mode==DragMode::Text && i>=std::min(first,drag.startPage) &&
            i<=std::max(last,drag.startPage)) return false;
        if (i>=first-1 && i<=last+1) return false;
        layerPending.erase(i);
        return true;
    });
    for (auto &job : bgQueue) if (job.read==ViewRead::Layer)
        job.prio=(job.page>=first && job.page<=last) ? 0 : 2;
    std::make_heap(bgQueue.begin(),bgQueue.end(),BgCmp{});
}
void ReaderWindow::requestLayer(int page) {
    if (page < 0 || page >= count || layers.count(page) || layerPending.count(page) || layerFailed.count(page)) return;
    layerPending.insert(page);
    runBg(page>=bgFirst && page<=bgLast ? 0 : 2, [this, page](PdfDoc &doc) {
        auto *m = new LayerMsg(); m->page = page;
        try { m->layer = doc.layer(page); m->ok = true; } catch (...) { m->ok = false; }
        if (!alive->load()) { delete m; return; }
        if (!PostMessageW(hwnd, BM_LAYER, 0, (LPARAM)m)) delete m;
    },ViewRead::Layer,page);
}
void ReaderWindow::ensureLayers() {
    if (fastDrag || edges.empty() || hidden || closed) return;
    int first = index(y), last = index(y + viewH - 1);
    updateViewReads(first,last);
    for (int i=first;i<=last;++i) requestLayer(i);
    // trim caches far away
    for (auto it = layers.begin(); it != layers.end();) {
        bool selecting = drag.mode == DragMode::Text && it->first >= std::min(first, drag.startPage)
                         && it->first <= std::max(last, drag.startPage);
        if (!selecting && (it->first < first - 3 || it->first > last + 3)) it = layers.erase(it); else ++it;
    }
    for (auto it = pageNotes.begin(); it != pageNotes.end();) {
        if (it->first < first - 3 || it->first > last + 3) pageNotes.erase(it++); else ++it;
    }
    std::erase_if(noteFailures,[&](const auto &item){return item.first<first || item.first>last;});
    // page notes
    for (int i = first; i <= last; ++i) {
        if (originValid) requestBoxes(i);
        if (pageNotes.count(i) || notePending.count(i)) continue;
        if (noteFailures.count(i) && (timers.count(TM_RETRY_NOTES) || noteFailures.at(i)>10)) continue;
        notePending.insert(i);
        runBg(1, [this, i, generation = noteGeneration](PdfDoc &) {
            std::vector<PageNote> notes;
            bool ok=true;
            try { NoteStore st(profile, key, count); notes = st.read_page(i + 1); } catch (...) { ok=false; }
            if (!alive->load()) return;
            auto fn = new std::function<void()>([this, i, generation, ok, notes = std::move(notes)]() {
                if (generation != noteGeneration) return;
                notePending.erase(i);
                if (!ok) {
                    if (hidden || edges.empty() || i<index(y) || i>index(y+viewH-1)) return;
                    int tries=++noteFailures[i];
                    if (tries<=10) later(TM_RETRY_NOTES,std::min(450,60*tries),[this]{ensureLayers();});
                    else say(L"此页批注暂时无法读取，打开批注面板可重试");
                    return;
                }
                noteFailures.erase(i);
                pageNotes[i] = std::move(notes);
                if (!closed && !timers.count(TM_AUTO)) later(TM_AUTO, 120, [this]() { autoNotes(); });
                if (!closed && showInk && !pageNotes[i].empty() && !edges.empty() &&
                    i>=index(y) && i<=index(y+viewH-1)) invalidate();
            });
            if (!PostMessageW(hwnd, BM_BG_TASK, 0, (LPARAM)fn)) delete fn;
        },ViewRead::Notes,i);
    }
    if (frontSeq!=renderReqSeq && !coversView() && drag.mode!=DragMode::Text) return;
    if (slowPage==first && drag.mode!=DragMode::Text && time_now_s()-lastMove<.28) {
        if (!timers.count(TM_SETTLE)) later(TM_SETTLE,300,[this](){ ensureLayers(); });
        return;
    }
    if (pressure.low()) return;
    requestLayer(direction>0 ? last+1 : first-1);
    requestLayer(direction>0 ? first-1 : last+1);
}
void ReaderWindow::onLayer(std::unique_ptr<LayerMsg> msg) {
    if (msg->page < 0 || msg->page >= count) return;
    layerPending.erase(msg->page);
    if (msg->ok) layers[msg->page] = std::move(msg->layer);
    else layerFailed.insert(msg->page);
    if (closed || edges.empty() || msg->page<index(y) || msg->page>index(y+viewH-1)) return;
    if (msg->ok && drag.mode==DragMode::Text && drag.moved) mouseMove(lastMx,lastMy);
    invalidate();
}
void ReaderWindow::onFrame(std::unique_ptr<FrameMsg> msg) {
    if (closed || !msg->raster) return;
    // A completed preview remains useful while a newer position is being rendered.
    // A reversal cancels old motion. On release only the exact destination may arrive.
    if (msg->seq <= frontSeq) return;
    if (fastDrag) {
        if (!msg->low || msg->seq < previewFloor) return;
        lastPreview = time_now_s();
        // Only the preview worker measures the cost of its own resolution.
        // Hold a lighter tier through short runs of cached frames.
        if (msg->preview && msg->cost>.020) {
            if (msg->cost>.050 || lastPreview-lastSlowPreview<.30) previewBusyUntil=lastPreview+.55;
            lastSlowPreview=lastPreview;
        }
    } else if (msg->seq != renderReqSeq) {
        if (msg->low) {
            bool turning=timers.count(TM_TURN) && msg->seq>=turnFloor &&
                         (y-msg->top)*rapidTurnDir>=0;
            bool landing=msg->seq==releasePreview.seq && msg->seq+1==renderReqSeq &&
                         msg->top+std::max(0,msg->span.delta)==y;
            if ((!turning && !landing) || msg->pageWidth!=pageWidth || msg->left!=x) return;
        } else if (!msg->buffered || msg->pageWidth != pageWidth || msg->top > y ||
            y-msg->top+viewH > msg->raster->h || msg->left < x ||
            msg->left-x+viewW > msg->raster->w || sliderActive) return;
    }
#ifdef PDFSHELF_TEST
    frontTop = msg->top;
#endif
    // The render thread may have skipped frames. Reuse tinted rows only
    // if the actual source of its memcpy is the exact frame on screen.
    int tintShift=0;
    bool reuseTint=prefs.eyeCare && !paperPixels.empty() && front &&
        !msg->low && !frontLow && msg->copiedFrom.lock()==front &&
        front->w==msg->raster->w && front->h==msg->raster->h &&
        front->stride==msg->raster->stride && front->bpp==24 && msg->raster->bpp==24 &&
        std::abs(msg->top-bufferTop)<front->h;
    if (reuseTint) tintShift=(int)(msg->top-bufferTop);
    else paperPixels.clear();
    front = msg->raster;
    if (reuseTint && tintShift) {
        int n=std::abs(tintShift), first=tintShift>0 ? front->h-n : 0;
        size_t off=size_t(n)*front->stride;
        auto *p=paperPixels.data();
        std::memmove(p+(tintShift<0 ? off : 0),p+(tintShift>0 ? off : 0),
                     size_t(front->h-n)*front->stride);
        tintRows(first,first+n);
    }
    zoomPreview={};
    frontLow = msg->low;
    frontSeq = msg->seq;
    buffered = msg->buffered;
    bufferTop = msg->top;
    bufferLeft = msg->left;
    bufferWidth = msg->pageWidth;
    sourceX = sourceY = 0;
    if (msg->span.delta) {
        sourceY=std::max(0,msg->span.delta);
        if (msg->seq==renderReqSeq && y==bufferTop+sourceY) advanceScrub(msg->seq,msg->span);
    } else if (coversView()) useBuffer();
    if (!frontLow) {
        int page=index(y);
        if (slowPage!=page) slowPage=-1;
        if (msg->cost>.055 && y+viewH<=edges[page]+heights[page])
            slowPage=page;
        if (!ready) {
            ready = true;
            if (!instanceTag.empty()) SetPropW(hwnd, to_wide(instanceTag + ".Paint").c_str(), (HANDLE)1);
            std::string launch = std::move(launchTicket);
            if (is_hex_lower(launch, 32)) write_ticket_ready(launch, GetCurrentProcessId());
            write_recent(key, pdf);
        }
        restoring = false;
        covered = false;
    }
    invalidate();
    ensureLayers();
}

// ---------------- labels / save ----------------
void ReaderWindow::startLabels() {
    if (labelsReady || labelsThread.joinable()) return;
    alive->store(true);
    labelsThread = std::thread([this]() {
        auto *m = new LabelsMsg();
        try {
            PdfDoc doc; openWorker(doc);
            m->data = detect_labels(doc, count, alive.get(), &deferSamplesUntil);
            m->ok = true;
            m->signature = atOpen.text();
            save_labels(key, m->signature, m->data);
        } catch (...) { m->ok = false; }
        if (!alive->load()) { delete m; return; }
        if (!PostMessageW(hwnd, BM_LABELS, 0, (LPARAM)m)) delete m;
    });
}

void ReaderWindow::retryResume() {
    if (!resumeBusy || closed) return;
    runBg(0,[this,remember=prefs.remember](PdfDoc &){
        auto before=file_stamp(position_path(key));
        ResumeState rs;
        try { rs=read_resume(key,count,remember); } catch (...) { rs.busy=true; }
        if (!alive->load()) return;
        auto fn=new std::function<void()>([this,before,rs=std::move(rs)]{
            if (!resumeBusy || closed) return;
            if (rs.busy || !before.same_revision(file_stamp(position_path(key)))) {
                if (++resumeTries<15) later(TM_RESUME, std::min(500,60*resumeTries),[this]{retryResume();});
                else say(L"暂时无法读取进度，继续翻页时重试");
                return;
            }
            if (stamp_valid(waitingStamp) && !before.same_revision(waitingStamp)) {
                say(L"进度已由其他窗口更新，未覆盖。请重新打开");
                return;
            }
            expectedExists=rs.expected_exists; expectedRaw=rs.expected; resumeBusy=false;
            if (dirty || originValid || initialVisit) {
                if (dirty && !originValid) later(TM_SAVE,500,[this]{save();});
                say(L"进度已解锁，保留当前阅读位置");
                return;
            }
            if (rs.hasNavigation) readingPath.load(&rs.navigation);
            if (!rs.raw.empty()) {
                if (prefs.remember && rs.view.has) {
                    u=rs.view.u;
                    layout(viewW, viewH, rs.view.z, std::nullopt);
                    dirty=false; cancelTimer(TM_SAVE);
                }
                moveTo(pixel(rs.position),(int)std::llround(viewW*.5-pageWidth*u),false);
                say(rs.warning.empty()?L"已恢复阅读进度":u16(rs.warning));
            }
        });
        if (!PostMessageW(hwnd,BM_BG_TASK,0,(LPARAM)fn)) delete fn;
    });
}

bool ReaderWindow::save() {
    if (!dirty || originValid) return true;
    if (resumeBusy) {
        if (resumeTries>=15) { resumeTries=0; retryResume(); }
        say(L"原进度仍未读取，暂未保存");
        return false;
    }
    try {
        ++saveSeq;
        J nav = readingPath.snapshot();
        bool ne = expectedExists;
        std::string nr;
        if (!store_progress(key, count, pdf, atOpen, expectedExists, expectedRaw, position(), z, u, &nav, saveSeq, nr, ne)) {
            throw std::runtime_error("阅读记录或原书已变化，未覆盖。");
        }
        expectedExists = ne;
        expectedRaw = nr; saveRetries=0;
        dirty = false;
        return true;
    } catch (const std::exception &e) {
        if (std::string(e.what()).find("未能读取原有记录")!=std::string::npos && ++saveRetries<=6) {
            later(TM_SAVE,600,[this]{save();});
            say(L"进度文件暂时被占用，正在重试");
        } else errorMsg(e);
        return false;
    }
}

// ---------------- search ----------------
void ReaderWindow::openSearch() {
    zoomOpen = false;
    closeCards();
    hidePanel();
    if (!originValid) {
        // Flush pending ordinary scrolling before protecting the saved stop.
        // Cancel can then leave the current viewport alone without committing a hit.
        if (dirty) save();
        preserveResults = false;
        Stop st = currentState();
        origin = st;
        originValid = true;
        originU = u; originZ = z;
        // A fresh search session resets the query.
        keywordInput.setText(L"");
        searchTerm.clear(); searchKey.clear(); searchScope=SearchScope::Any;
        searchToken++;
        hits.clear(); searchRanges.clear(); hitPages.clear(); hitPending.clear();
        searching = false;
        chosenHit = -1; wantedHit = -1;
    }
    barMode = BarMode::Find;
    showBar(true);
    keywordInput.focus();
    keywordInput.selectAll();
    invalidate();
}
void ReaderWindow::minimizeSearch() {
    cancelBarReveal();
    cancelTimer(TM_HIDE_BAR);
    if (panel == PanelKind::Results) wantedHit = -1;
    zoomOpen = overBar = false;
    hidePanel();
    barMode = BarMode::Resume;
    barShown = true; barPinned = false;
    layoutInputs();
    SetFocus(hwnd);
    invalidate();
}
void ReaderWindow::finishSearch(SearchExit action) {
    cancelSearchJobs();
    cancelBarReveal();
    cancelTimer(TM_TAP);
    cancelTimer(TM_HIDE_BAR);
    cancelTimer(TM_WHEEL);
    zoomOpen = overBar = false;
    searching = false;
    barMode = BarMode::Normal;
    barShown = false; barPinned = false;
    keywordInput.show(false); rankInput.show(false);
    hidePanel();
    searchPages.clear(); resultsState={};
    hits.clear(); chosenHit = -1; wantedHit = -1; hitPages.clear(); searchRanges.clear(); hitPending.clear();
    preserveResults = false;
    Stop o = origin;
    bool had = originValid;
    originValid = false;
    searchTerm.clear(); searchKey.clear(); searchScope=SearchScope::Any;
    keywordInput.setText(L""); rankInput.setText(L"");
    if (had) {
        if (action==SearchExit::ReadHere) {
            readingPath.record(o, currentState(), "搜索");
            dirty = true;
            save();
        } else if (action==SearchExit::Return) {
            go(o.p, &o, false);
        } else if (std::abs(o.p-position())>=.0008 || std::abs(o.u-u)>=.001 || o.z!=z) {
            say(L"搜索已结束 · 进度仍在第 "+std::to_wstring(1+(int)o.p)+L" 页，继续翻页或滚动后更新",3200);
        }
    }
    SetFocus(hwnd);
    layoutInputs();
    invalidate();
}
void ReaderWindow::cancelSearchJobs() { cancelTimer(TM_SEARCH); ++searchToken; }

void ReaderWindow::startSearchScan() {
    int token = ++searchToken;
    hits.clear(); searchRanges.clear(); hitPages.clear(); hitPending.clear();
    wantedHit = -1; chosenHit = -1;
    rankInput.setText(L"");
    scanned=0;
    searching = !searchKey.empty(); noText=false;
    searchPages.clear(); resultsState={};
    if (panel==PanelKind::Results) panelHits.clear();
    preserveResults = false;
    syncInputs();
    invalidate();
    if (searchKey.empty()) return;
    if (!searchThread.joinable()) searchThread = std::thread([this]() { searchLoop(); });
    {
        std::lock_guard lock(searchMu);
        pendingTerm = searchKey; pendingScope=searchScope;
        pendingSearch = token;
    }
    searchWake.notify_one();
}

// This worker owns the partially built index. Changing the query discards only
// its matches. Page extraction resumes where the preceding query left off.
void ReaderWindow::searchLoop() {
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
    std::vector<std::string> pages;
    std::vector<SearchPage> indexPages(count);
    std::unique_ptr<PdfDoc> doc;
    std::vector<unsigned char> readyPage(count, false);
    bool loaded = false, saved = false;
    while (alive->load()) {
        int token;
        SearchTerms term;
        SearchScope scope;
        {
            std::unique_lock lock(searchMu);
            searchWake.wait(lock, [this] { return pendingSearch!=0 || trimIndex; });
            if (pendingSearch < 0) return;
            if (trimIndex) {
                trimIndex=false;
                if (!pendingSearch) {
                    lock.unlock();
                    doc.reset();
                    for (auto &entry:indexPages) entry=SearchPage{};
                    std::vector<std::string>().swap(pages);
                    std::fill(readyPage.begin(),readyPage.end(),false);
                    loaded=saved=false;
                    continue;
                }
            }
            token = pendingSearch; pendingSearch = 0; term = pendingTerm; scope=pendingScope;
        }
        auto stale = [&]() { return !alive->load() || token != searchToken.load(); };
        if (term.empty() || stale()) continue;
        bool hasText=false;
        auto msg = std::make_unique<SearchDoneMsg>();
        auto send = [&](int scanned, bool done) {
            msg->hasText=hasText; msg->token = token; msg->scanned = scanned; msg->done = done;
            if (!stale() && PostMessageW(hwnd, BM_SEARCH, 0, (LPARAM)msg.get())) msg.release();
            msg = std::make_unique<SearchDoneMsg>(); msg->start = scanned;
        };
        try {
            if (!file_stamp(pdf).same_revision(atOpen)) throw std::runtime_error("原书已变化，请重新打开");
            if (!loaded) {
                if (auto cache = load_text_index(key, count)) { pages = std::move(*cache); saved = true; }
                if (saved) std::fill(readyPage.begin(),readyPage.end(),true);
                pages.resize(count); loaded = true;
            }
            auto last = GetTickCount64();
            // Two independent documents decode alternate pages. Consume them in
            // order so the global rank of an early hit never changes.
            std::mutex oddMutex;
            std::condition_variable oddReady;
            std::atomic<bool> stopOdd{false};
            bool oddDone = false;
            std::thread odd;
            if (!saved && count > 32 && std::thread::hardware_concurrency() >= 4 && !pressure.low()) {
                odd = std::thread([&] {
                    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
                    try {
                        PdfDoc other; openWorker(other);
                        for (int i=1; i<count && !stale() && !stopOdd; i+=2) {
                            if (readyPage[i]) continue;
                            if ((i&15)==1 && GetTickCount64()<deferSamplesUntil.load(std::memory_order_relaxed)) Sleep(1);
                            auto text = other.search_text(i);
                            { std::lock_guard lock(oddMutex);
                              pages[i] = std::move(text); readyPage[i] = true; }
                            oddReady.notify_one();
                        }
                    } catch (...) { /* coordinator retries any missing pages */ }
                    { std::lock_guard lock(oddMutex); oddDone = true; }
                    oddReady.notify_one();
                });
            }
            struct Join {
                std::thread &thread;
                std::atomic<bool> &stop;
                ~Join(){ stop = true; if (thread.joinable()) thread.join(); }
            } join{odd,stopOdd};
            for (int i = 0; i < count && !stale(); ++i) {
                if ((i & 1) && odd.joinable()) {
                    std::unique_lock lock(oddMutex);
                    oddReady.wait(lock,[&] { return readyPage[i] || oddDone; });
                    if (stale()) break;
                }
                if (!readyPage[i]) {
                    if (!doc) { doc = std::make_unique<PdfDoc>(); openWorker(*doc); }
                    pages[i] = doc->search_text(i); readyPage[i] = true;
                }
                auto &indexed=indexPages[i];
                if (indexed.ends.empty()) {
                    indexed.prepare(pages[i]);
                    if (saved) std::string().swap(pages[i]);
                }
                std::vector<int> counts;
                hasText |= !indexed.key.empty();
                auto matches=indexed.find(term,scope,scope==SearchScope::Page?&counts:nullptr);
                if (!matches.empty()) {
                    PageMatches row{i,indexed.text,std::move(matches),std::move(counts)};
                    if (scope==SearchScope::Page) for (auto &word:term) {
                        auto at=indexed.key.find(word);
                        row.termStarts.push_back(at<indexed.source.size()?indexed.source[at]:-1);
                    }
                    msg->pages.push_back(std::move(row));
                }
                if (i + 1 < count && GetTickCount64() - last >= 70) {
                    msg->ok = true; send(i+1, false);
                    last = GetTickCount64();
                }
            }
            if (stale()) continue;
            if (!file_stamp(pdf).same_revision(atOpen)) throw std::runtime_error("原书已变化，请重新打开");
            msg->ok = true; send(count, true);
            doc.reset();
            if (!saved) {
                save_text_index(key, pages);
                saved=true;
                pages.clear(); // prepared UTF-16 pages now own all searchable text
            }
        } catch (const std::exception &e) {
            doc.reset(); msg->err = e.what(); send(0, true);
        }
    }
}
void ReaderWindow::onSearchDone(std::unique_ptr<SearchDoneMsg> msg) {
    if (!originValid || msg->token != searchToken.load()) return;
    searching = !msg->done; scanned = msg->scanned;
    if (!msg->ok) {
        hits.clear(); searchRanges.clear(); hitPages.clear(); resultsState={};
        wantedHit=chosenHit=-1;
        say(u16("扫描中断: " + msg->err)); syncInputs(); invalidate(); return;
    }
    noText=msg->done && !msg->hasText && scanned==count;
    if (noText) say(L"此书没有可搜索的文字层，可框选图片");
    searchPages.resize(count);
    for (auto &p:msg->pages) {
        int page=p.page, base=(int)hits.size();
        for (int k=0;k<(int)p.sentences.size();++k) {
            // Single-term rank navigation still counts every occurrence.
            int n=searchKey.size()==1 ? (int)p.sentences[k].marks.size() : 1;
            for (int j=0;j<n;++j) hits.emplace_back(page,k);
        }
        searchRanges[page]={base,(int)hits.size()-base};
        searchPages[page]=std::move(p);
    }
    if (!fastDrag) for (int n = index(y); n <= index(y + viewH - 1); ++n) requestBoxes(n);
    if (panel == PanelKind::Results && resultsState.follow) refreshSearchResultsPanel();
    layoutInputs(); invalidate();
}
void ReaderWindow::requestBoxes(int page) {
    if (hitPages.count(page) || hitPending.count(page) || !searchRanges.count(page)) return;
    hitPending.insert(page);
    int token = searchToken.load();
    runBg(1, [this,page,token,rows=searchPages[page].sentences,expected=searchPages[page].text,individual=searchKey.size()==1](PdfDoc &doc) {
        if (token != searchToken.load()) return;
        auto *m = new BoxesMsg(); m->page = page; m->token = token;
        try { m->matches = doc.search_geometry(page,rows,individual,&m->layout,&expected); m->ok = true; } catch (...) { m->ok = false; }
        if (!alive->load()) { delete m; return; }
        if (!PostMessageW(hwnd, BM_BOXES, 0, (LPARAM)m)) delete m;
    });
}
// Match ranks/text stay intact. Only discard recomputable highlight geometry.
// Protect the current results batch, viewport and pending jump from eviction.
void ReaderWindow::trimHitBoxes() {
    if (hitPages.size()<=48 || edges.empty()) return;
    int first=index(y), last=index(y+viewH-1);
    int wanted=wantedHit>=0 && wantedHit<(int)hits.size() ? hits[wantedHit].first : -1;
    const auto &st=resultsState;
    std::erase_if(hitPages,[&](const auto &item) {
        int page=item.first;
        if ((page>=first-4 && page<=last+4) || page==wanted || st.pendingAnchor.count(page)) return false;
        auto it=searchRanges.find(page);
        if (panel==PanelKind::Results && it!=searchRanges.end() &&
            it->second.first<st.first+st.length && it->second.first+it->second.second>st.first)
            return false;
        return true;
    });
}
void ReaderWindow::onBoxes(std::unique_ptr<BoxesMsg> msg) {
    if (msg->token != searchToken.load()) return;
    hitPending.erase(msg->page);
    if (msg->ok) {
        auto it = searchRanges.find(msg->page);
        if (it != searchRanges.end() && (int)msg->matches.size() == it->second.second) hitPages[msg->page] = std::move(msg->matches);
        else hitPages[msg->page] = {};
        if (it!=searchRanges.end() && !msg->layout.starts.empty()) {
            searchPages[msg->page].layout=std::move(msg->layout);
            auto &st=resultsState;
            if (it->second.first<st.first+st.length && it->second.first+it->second.second>st.first) {
                st.width=-1;
                if (panel==PanelKind::Results) InvalidateRect(hwnd,&panelRect,FALSE);
            }
        }
    }
    if (wantedHit >= 0 && wantedHit < (int)hits.size() && hits[wantedHit].first == msg->page) landHit();
    if (panel==PanelKind::Results && resultsState.pendingAnchor.count(msg->page)) {
        // Remember unavailable geometry for this query instead of retrying
        // on every paint. Page-level positioning remains usable.
        if (!msg->ok) hitPages[msg->page]={};
        refreshSearchResultsPanel();
        InvalidateRect(hwnd,&panelRect,FALSE);
    }
    trimHitBoxes();
    if (!edges.empty() && msg->page>=index(y) && msg->page<=index(y+viewH-1)) invalidate();
}
void ReaderWindow::chooseHit(int n, bool exact) {
    if (hits.empty()) return;
    if (exact && (n < 0 || n >= (int)hits.size())) { say(L"序号超出已找到的结果"); return; }
    cancelTimer(TM_WHEEL);
    hidePanel();
    preserveResults = false;
    wantedHit = ((n % (int)hits.size()) + (int)hits.size()) % (int)hits.size();
    int page = hits[wantedHit].first;
    if (hitPages.count(page)) landHit();
    else requestBoxes(page);
}
void ReaderWindow::stepHit(int step) {
    if (hits.empty()) return;
    if (wantedHit >= 0) return chooseHit(wantedHit + step);
    if (chosenHit >= 0) return chooseHit(chosenHit + step);
    int cur = index(y);
    int n = 0;
    auto it = std::lower_bound(hits.begin(), hits.end(), std::make_pair(cur, -1));
    n = (int)(it - hits.begin());
    chooseHit(n - (step < 0));
}
void ReaderWindow::landHit() {
    if (wantedHit < 0 || wantedHit >= (int)hits.size()) { wantedHit = -1; return; }
    int n = wantedHit; wantedHit = -1;
    int page = hits[n].first;
    // A discrete result jump only needs the requested viewport.
    auto jump = [this](long long top, std::optional<int> left = std::nullopt) {
        moveTo(top, left, false, true);
        request(false, -1);
    };
    if (!hitPages.count(page) || hitPages[page].empty()) {
        say(L"该页文字顺序与索引不同，已定位到页首");
        jump(edges[page]);
    } else {
        int base = searchRanges[page].first;
        int j = n - base;
        if (j < 0 || j >= (int)hitPages[page].size() || hitPages[page][j].empty()) { jump(edges[page]); }
        else {
            auto &b = hitPages[page][j][0];
            long long ty = edges[page] + (long long)std::llround(heights[page] * b[1]) - (long long)std::llround(viewH * 0.38);
            double cx = (b[0] + b[2]) / 2.0;
            int tx = (int)std::llround((double)viewW / 2.0 - (double)pageWidth * cx);
            jump(ty, tx);
        }
    }
    chosenHit = n;
    resultsState.landed=true;
    rankInput.setText(std::to_wstring(n + 1));
    layoutInputs();
    SetFocus(hwnd);
    invalidate();
}

// ---------------- panels ----------------
void ReaderWindow::refreshPanelGeometry() {
    int top = uipx(10);
    if (barShown && barMode != BarMode::Resume)
        top += barMode == BarMode::Find ? findBarRect.bottom : barRect.bottom;
    int pw = (panel == PanelKind::Notes || panel == PanelKind::Results) ? uipx(446) : uipx(390);
    int w = std::min(pw, viewW - uipx(20));
    int h = std::max(uipx(130), H - top - uipx(12));
    panelRect = {uipx(10), top, uipx(10) + w, top + h};
}
static void recompute_outline_filter(OutlineState &o, const std::wstring &query) {
    o.filterFolded.clear();
    o.visible.clear();
    o.filteredRows.clear();
    o.shown.clear();
    if (o.rows.empty()) return;
    if (query.empty()) {
        for (int i = 0; i < (int)o.rows.size(); ++i) { o.filteredRows.push_back(i); o.shown.insert(i); }
        o.rebuild(); return;
    }
    auto q=split_terms(query);
    std::set<int> hitset;
    for (int i = 0; i < (int)o.rows.size(); ++i) {
        std::wstring lab = lower_wide(u16(o.rows[i].title) + L" " + (o.rows[i].page ? std::to_wstring(o.rows[i].page) : L""));
        if (contains_terms(lab,q)) hitset.insert(i);
    }
    if (!hitset.empty() && !hitset.count(o.focus)) o.focus = *hitset.begin();
    o.shown = hitset;
    for (int i = (int)o.rows.size() - 1; i >= 0; --i) {
        if (o.shown.count(i) && o.parent[i] >= 0) o.shown.insert(o.parent[i]);
    }
    for (int i = 0; i < (int)o.rows.size(); ++i) if (o.shown.count(i)) o.filteredRows.push_back(i);
    o.rebuild();
}
static double outline_locate(const OutlineState &o, double pos) {
    double bestPos = -1; int bestIdx = 0;
    for (int i = 0; i < (int)o.rows.size(); ++i) {
        const auto &r = o.rows[i];
        if (!r.hasPos) continue;
        if (r.pos <= pos + 0.0005 && r.pos >= bestPos) { bestPos = r.pos; bestIdx = i; }
    }
    return bestIdx;
}

void ReaderWindow::showPanel(PanelKind k) {
    if (panel == k) { hidePanel(); SetFocus(hwnd); return; }
    if (k == PanelKind::Results) {
        if (!originValid) return;
        hidePanel();
        barMode = BarMode::Find;
        showBar(true);
    } else {
        mainMenu();
        if (barMode != BarMode::Normal || !barShown) return;
    }
    closeCards();
    zoomOpen = false;
    panel = k;
    cancelTimer(TM_WHEEL);
    panelTrack = panelGrip = {};
    panelMax = 0;
    revealPanelRow = false;
    if (k == PanelKind::Outline || k == PanelKind::Thumbs || k == PanelKind::Marks) lastNav = (k == PanelKind::Outline ? L"目录" : k == PanelKind::Thumbs ? L"缩略图" : L"书签");
    refreshPanelGeometry();
    panelScroll = 0;
    panelHits.clear();
    if (k == PanelKind::Outline) {
        if (outline.loaded && !outline.rows.empty() && outline.filter.empty()) {
            outline.focus = (int)outline_locate(outline,position());
            for (int k=outline.parent[outline.focus]; k>=0; k=outline.parent[k]) outline.folded.erase(k);
            outline.rebuild();
            outline.centerFocus = outline.revealFocus = true;
        }
        outline.error = false;
        if (!outline.loaded && !outline.error) {
            runBg(0, [this](PdfDoc &doc) {
                auto *m = new OutlineMsg();
                try { m->rows = doc.outline(); m->ok = true; } catch (const std::exception &e) { m->ok = false; m->err = e.what(); }
                if (!alive->load()) { delete m; return; }
                if (!PostMessageW(hwnd, BM_OUTLINE, 0, (LPARAM)m)) delete m;
            });
        }
        panelInputMode = 1;
        panelInput.create(hwnd, 301, 15, false, C_FIELD, C_FG);
        panelInput.onChanged = [this]() { outline.filter = panelInput.text(); recompute_outline_filter(outline, outline.filter); panelScroll = 0; invalidate(); };
        panelInput.onCancel = [this]() { hidePanel(); SetFocus(hwnd); };
        panelInput.onEnter = [this]() {
            if (outline.shown.count(outline.focus) && outline.focus >= 0 && outline.focus < (int)outline.rows.size()) {
                auto r = outline.rows[outline.focus];
                if (!r.hasPos) {
                    toggleOutlineRow(outline.focus);
                } else { hidePanel(); go(r.pos, nullptr, true, "目录"); }
            }
        };
        panelInput.setText(outline.filter);
    } else if (k == PanelKind::Marks) {
        refreshMarks();
        panelInputMode = 2;
        panelInput.create(hwnd, 302, 15, false, C_FIELD, C_FG);
        panelInput.onChanged = [this]() { marksState.filter = panelInput.text(); refreshMarks(); invalidate(); };
        panelInput.onCancel = [this]() { hidePanel(); SetFocus(hwnd); };
        panelInput.setText(marksState.filter);
    } else if (k == PanelKind::Thumbs) {
        panelInputMode = 3;
        panelInput.create(hwnd, 303, 15, false, C_FIELD, C_FG);
        cancelTimer(TM_THUMB_TRIM);
        thumbsState.failed.clear();
        filterThumbs(L"");
        panelInput.onChanged = [this]() { filterThumbs(panelInput.text()); };
        panelInput.onEnter = [this]() { thumbKey(VK_RETURN); };
        panelInput.onKeyExtra = [this](WPARAM w, LPARAM) {
            if (w != VK_DOWN && w != VK_UP && w != VK_NEXT && w != VK_PRIOR) return false;
            SetFocus(hwnd); thumbKey(w); return true;
        };
        panelInput.onCancel = [this]() { hidePanel(); SetFocus(hwnd); };
        SendMessageW(panelInput.hwnd, EM_SETLIMITTEXT, 32, 0);
    } else if (k == PanelKind::Results) {
        if (!preserveResults || resultsState.selected < 0) {
            resultsState.follow=true;
            resultsState.linkRank=-1;
            refreshSearchResultsPanel();
            revealPanelRow=true;
        }
        preserveResults = false;
    } else if (k == PanelKind::History) {
        openHistoryPanel();
    } else if (k == PanelKind::Notes) {
        if (!noteFailures.empty()) { cancelTimer(TM_RETRY_NOTES); noteFailures.clear(); ensureLayers(); }
        refreshNotesPanel();
        panelInputMode = 4;
        panelInput.create(hwnd, 304, 15, false, C_FIELD, C_FG);
        panelInput.onChanged = [this]() { notesPanelFilter = panelInput.text(); notesPanelLoaded = false; refreshNotesPanel(); invalidate(); };
        panelInput.onCancel = [this]() { hidePanel(); SetFocus(hwnd); };
        panelInput.onKeyExtra = [this](WPARAM w, LPARAM) {
            if (w != VK_DOWN && w != VK_UP && w != VK_NEXT && w != VK_PRIOR) return false;
            if (GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_SHIFT) < 0) return false;
            SetFocus(hwnd);
            keyDownInPanel(w);
            return true;
        };
        panelInput.setText(notesPanelFilter);
    }
    if (panelInput.hwnd) bindReaderKeys(panelInput);
    invalidate();
    layoutInputs();
}
void ReaderWindow::hidePanel() {
    ++filterSeq; cancelTimer(TM_FILTER); filterCache.reset();
    if (panel == PanelKind::None) return;
    if (panel == PanelKind::Results) {
        cancelTimer(TM_RESULTS_FOLLOW);
        resultsState.pendingAnchor.clear();
    }
    if (panel == PanelKind::Thumbs) {
        thumbStop();
        ++thumbsState.generation;
        later(TM_THUMB_TRIM, 3000, [this]() {
            if (panel != PanelKind::Thumbs) thumbsState.clear();
        });
    }
    if (panelScrolling) { panelScrolling = false; if (GetCapture()==hwnd) ReleaseCapture(); }
    noteRows.clear();
    areaThumbs.clear();
    if (panel==PanelKind::Notes) {
        notesPanelItems.clear(); notesPanelTotal=notesPanelStart=0;
        notesPanelLoaded=false;
    }
    panel = PanelKind::None;
    if (panelInput.hwnd) panelInput.destroy();
    panelInputMode = 0;
    panelHits.clear();
    invalidate();
}
void ReaderWindow::refreshMarks() {
    auto all = bookmarks_for(key, count);
    auto q=split_terms(marksState.filter);
    std::vector<Bookmark> items;
    for (auto &m : all) {
        if (!q.empty()) {
            std::wstring lab = lower_wide(u16(m.name));
            if (!contains_terms(lab,q)) continue;
        }
        items.push_back(m);
    }
    std::stable_sort(items.begin(), items.end(), [](const Bookmark &x, const Bookmark &y) {
        if (x.p != y.p) return x.p < y.p;
        return lower_wide(u16(x.name)) < lower_wide(u16(y.name));
    });
    marksState.items = std::move(items);
    marksState.selected = marksState.items.empty() ? -1 : 0;
    panelScroll = 0;
}
void ReaderWindow::readingPositionChanged() {
    resultsState.landed=false;
    preserveResults=false;
    if (panel!=PanelKind::Results || panelScrolling) return;
    resultsState.follow=true;
    resultsState.pendingAnchor.clear();
    // Coalesce wheel frames. Explicit list input wins even during settling.
    later(TM_RESULTS_FOLLOW,85,[this]() {
        if (panel!=PanelKind::Results || !resultsState.follow) return;
        resultsState.linkRank=-1;
        refreshSearchResultsPanel();
        revealPanelRow=true;
        InvalidateRect(hwnd,&panelRect,FALSE);
    });
}

void ReaderWindow::refreshSearchResultsPanel() {
    auto &st=resultsState;
    if (!st.follow || hits.empty() || edges.empty() || timers.count(TM_RESULTS_FOLLOW)) return;
    st.pendingAnchor.clear();
    const long long anchor=y+(long long)(viewH*.32); // same reading line as notes
    const int page=index(anchor);
    int rank=-1;
    if (st.landed && chosenHit>=0) rank=chosenHit;
    else if (searching && scanned<=page) {
        // Don't chase the tail of a partial scan through hundreds of pages.
        if (st.selected>=0) return;
        rank=0;
    } else {
        double best=1e300;
        auto consider=[&](int n,double distance) {
            if (distance<best || (distance==best && n<rank)) { best=distance; rank=n; }
        };
        // Only the anchor page and its immediate matching neighbours can
        // win. Text extraction order need not equal vertical reading order.
        auto examine=[&](auto it) {
            int p=it->first;
            auto [base,n]=it->second;
            double top=double(edges[p]-anchor), bottom=top+heights[p];
            if (std::max(top,-bottom)>best) return;
            auto boxes=hitPages.find(p);
            if (boxes==hitPages.end()) {
                st.pendingAnchor.insert(p);
                requestBoxes(p);
            }
            bool located=false;
            if (boxes!=hitPages.end()) {
                for (int j=0;j<(int)boxes->second.size();++j)
                    for (auto &b:boxes->second[j]) {
                        consider(base+j,std::abs(top+heights[p]*(b[1]+b[3])*.5));
                        located=true;
                    }
            }
            if (!located) consider(base+(p<page?n-1:0),std::max({0.,top,-bottom}));
        };
        auto it=searchRanges.lower_bound(page);
        if (it!=searchRanges.end() && it->first==page) examine(it);
        if (it!=searchRanges.begin()) examine(std::prev(it));
        auto next=searchRanges.upper_bound(page);
        if (next!=searchRanges.end()) examine(next);
    }
    if (rank<0) return;
    const int total=(int)hits.size(), size=ResultsState::batch;
    // Keep cached card layouts while there is ample context on both sides.
    if ((st.offset>0 && rank-st.offset<size/4) ||
        (st.offset+st.capacity()<total && rank>=st.offset+st.capacity()-size/4)) {
        st.offset=std::clamp(rank-size/2,0,std::max(0,total-size));
        st.prefix=st.offset%size;
    }
    if (rank!=st.selected || st.offset!=st.first) revealPanelRow=true;
    st.selected=rank;
}
// Keep the same batch and viewport after an edit, delete or undo. Filtering
// and opening the panel still use their own start position.
void ReaderWindow::reloadVisibleNotes() {
    if (panel != PanelKind::Notes) return;
    filterCache.reset();
    refreshNotesPanel(notesPanelStart);
    invalidate();
}
void ReaderWindow::refreshNotesPanel(int offset) {
    const int seq=++filterSeq;
    cancelTimer(TM_FILTER);
    notesPanelLoaded=false;
    const auto q=split_terms(notesPanelFilter);
    auto kind=notesPanelKindFilter, color=notesPanelColorFilter;
    bool filtered=!q.empty() || !kind.empty() || !color.empty();
    double loc=position(y+(long long)(viewH*.32));
    int pg=(int)loc+1, unit=(int)((loc-(int)loc)*10000);
    if (!filterCache) filterCache=std::make_shared<FilterCache>();
    auto submit=[this,seq,filtered,pg,unit,offset,q,kind,color,cache=filterCache,generation=noteGeneration]{
        runBg(1,[=,this](PdfDoc &){
            if (seq!=filterSeq || !alive->load()) return;
            NearResult nr;
            bool error=false;
            try {
                NoteStore st(profile,key,count);
                if (!filtered) nr=offset<0 ? st.read_near(pg,unit) : st.read_batch(offset);
                else {
                    auto stamp=file_stamp(st.path);
                    auto wal=file_stamp(st.path.wstring()+L"-wal");
                    if (cache->generation!=generation || !stamp.changed || !stamp.same_revision(cache->stamp) ||
                        !wal.same_revision(cache->wal)) {
                        cache->generation=-1;
                        cache->rows=st.read_list();
                        cache->text.clear(); cache->text.reserve(cache->rows.size());
                        for (auto &v:cache->rows)
                            cache->text.emplace_back(lower_wide(u16(v.quote+" "+v.note+" "+v.url)));
                        cache->stamp=stamp; cache->wal=wal; cache->generation=generation;
                    }
                    std::vector<size_t> matches;
                    for (size_t idx=0;idx<cache->rows.size();++idx) {
                        if ((idx&127)==0 && (seq!=filterSeq || !alive->load())) return;
                        auto &v=cache->rows[idx];
                        if (!color.empty() && color != v.color) continue;
                        const auto &hay=cache->text[idx];
                        if (!std::all_of(q.begin(),q.end(),[&](const auto &t) {
                            return hay.find(t)!=std::wstring::npos || std::to_wstring(v.first)==t || std::to_wstring(v.last)==t;
                        })) continue;
                        if (!kind.empty()) {
                            const std::string &kf = kind;
                            if (kf == "memo") { bool has = !trim_text(v.note).empty() || !v.photos.empty(); if (!has) continue; }
                            else if (kf == "url") { if (v.url.empty()) continue; }
                            else if (kf == "photos") { if (v.photos.empty()) continue; }
                            else if (kf == "star") { if (!v.starred) continue; }
                            else if (kf == "highlight") { if (v.kind != "highlight" && !v.filled) continue; }
                            else if (kf != v.kind) continue;
                        }
                        matches.push_back(idx);
                    }
                    nr.total=(int)matches.size();
                    nr.start=std::clamp(offset,0,nr.total?((nr.total-1)/60)*60:0);
                    for (int j=nr.start;j<std::min(nr.start+60,nr.total);++j)
                        nr.items.push_back(cache->rows[matches[j]]);
                }
            } catch (...) { error=true; }
            if (seq!=filterSeq || !alive->load()) return;
            auto fn=new std::function<void()>([this,seq,offset,error,nr=std::move(nr)]() mutable {
                if (closed || seq!=filterSeq || panel!=PanelKind::Notes) return;
                if (!error && offset>0 && nr.items.empty() && nr.total>0) {
                    refreshNotesPanel(std::max(0,offset-60)); return;
                }
                bool keep=offset>=0 && offset==notesPanelStart;
                noteRows.clear(); notesPanelError=error;
                notesPanelTotal=nr.total; notesPanelStart=nr.start;
                notesPanelItems=std::move(nr.items);
                if (!keep) {
                    notesPanelAnchor=nr.anchor; notesPanelScroll=0;
                    panelScroll=0; centerPanelNote=!nr.anchor.empty();
                }
                notesPanelLoaded=true;
                notesPanelUndoCount=(int)undo.size();
                invalidate();
            });
            if (!PostMessageW(hwnd,BM_BG_TASK,0,(LPARAM)fn)) delete fn;
        });
    };
    if (filtered && offset<0) later(TM_FILTER,32,std::move(submit)); else submit();
}
void ReaderWindow::openHistoryPanel() {
    historyState.stops.clear();
    Stop cur = currentState();
    auto prev = readingPath.targets(cur, false);
    auto fut = readingPath.targets(cur, true);
    for (auto it = prev.rbegin(); it != prev.rend(); ++it) historyState.stops.push_back(*it);
    historyState.current = (int)historyState.stops.size();
    historyState.stops.push_back(Stop{cur.p, cur.u, cur.z, readingPath.reason});
    for (auto &s : fut) historyState.stops.push_back(s);
    historyState.scroll = 0;
}
void ReaderWindow::toggleOutlineRow(int idx) {
    if (idx < 0 || idx >= (int)outline.rows.size()) return;
    if (!outline.expandable(idx)) return;
    outline.focus = idx;
    auto &folds = outline.folds();
    if (!folds.erase(idx)) folds.insert(idx);
    outline.rebuild();
    invalidate();
}
void ReaderWindow::outlineLoadDone(std::unique_ptr<OutlineMsg> msg) {
    auto filter = outline.filter;
    outline = OutlineState{};
    outline.filter = filter;
    outline.centerFocus = outline.revealFocus = true;
    outline.loaded = true;
    if (!msg->ok) {
        outline.error = true;
        errorMsg(msg->err.empty() ? "目录读取失败" : msg->err);
        return;
    }
    outline.rows = std::move(msg->rows);
    if (outline.rows.empty()) {
        for (int i = 0; i < count; ++i) {
            PdfTocRow r; r.level = 1; r.title = "第 " + std::to_string(i + 1) + " 页"; r.page = i + 1; r.pos = i; r.hasPos = true;
            outline.rows.push_back(r);
        }
    }
    int n = (int)outline.rows.size();
    outline.parent.assign(n, -1);
    outline.branch.assign(n, false);
    std::vector<int> stack;
    for (int i = 0; i < n; ++i) {
        int lvl = outline.rows[i].level;
        while (!stack.empty() && outline.rows[stack.back()].level >= lvl) stack.pop_back();
        if (!stack.empty()) { outline.parent[i] = stack.back(); outline.branch[stack.back()] = true; }
        stack.push_back(i);
    }
    outline.focus = (int)std::llround(outline_locate(outline, position()));
    recompute_outline_filter(outline, outline.filter);
    if (panel == PanelKind::Outline) panelScroll = 0;
    refreshPanelGeometry();
    layoutInputs();
    invalidate();
}
void ReaderWindow::notePanelAction(int type, int index, int sub) {
    (void)sub;
    if (index < 0 || index >= (int)notesPanelItems.size()) return;
    Note v = notesPanelItems[index];
    try {
        if (type == 1) { // locate
            hidePanel();
            closeCards();
            showInk = true;
            hiddenNotes.erase(v.id);
            go(v.first - 1 + v.y, nullptr, true, "批注", (double)(viewH * 0.32), v.x);
            seenNotes.insert(v.id);
            focusNote = v.id;
            invalidate();
            later(555, 1500, [this]() { focusNote.clear(); invalidate(); });
        } else if (type == 2) { // expand/collapse
            if (notesExpanded.erase(v.id)) {
                if (index < (int)noteRows.size())
                    notesPanelScroll = std::min(notesPanelScroll, (double)noteRows[index].top);
            } else notesExpanded.insert(v.id);
            noteRows.clear();
            invalidate();
        } else if (type == 3) { // more: open url? handled by caller
        }
    } catch (const std::exception &e) { errorMsg(e); }
}

// ---------------- annotations / undo ----------------
void ReaderWindow::toggleNoteVisibility(const std::string &id) {
    bool restore=hiddenNotes.erase(id)!=0;
    if (restore) showInk=true;
    else hiddenNotes.insert(id);
    hoverNote.clear();
    starHits.clear();
    closeCards();
    say(restore ? L"已显示此条批注" : L"已隐藏此条批注 · 可在批注列表中恢复");
}
void ReaderWindow::toggleInk(bool on, bool feedback) {
    showInk = on;
    hoverNote.clear();
    closeCards();
    invalidate();
    if (feedback) say(on ? L"批注已显示" : L"批注已隐藏 · 在“更多”中点“显示批注”恢复");
    if (panel == PanelKind::Notes) invalidate();
}
void ReaderWindow::addSelectionNote() {
    if (!selection.active || selection.parts.empty()) return;
    try {
        if (!file_stamp(pdf).same_revision(atOpen)) throw std::runtime_error("原书已变化，请重新打开");
        NoteStore st(profile, key, count);
        NotePayload p;
        p.kind = selection.kind; p.color = selection.color; p.quote = selection.quote; p.filled = selection.isArea() && selection.areaFilled; p.prefix = ""; p.suffix = "";
        for (auto &part : selection.parts) p.parts.push_back({part.first, part.second});
        Note added = st.add_note(p, {}, false);
        showInk = true;
        UndoEntry ue; ue.op = 1; ue.note = added; ue.rev = added.rev;
        undo.push_back(std::move(ue));
        while (undo.size() > 20) undo.erase(undo.begin());
        selection.active = false;
        seenNotes.insert(added.id);
        closeCards();
        invalidateNotes();
        if (annotationColors.remember(added.kind=="area",added.color))
            say(L"已标记 · Ctrl+Z 撤销");
        else say(L"已标记，颜色偏好未能写入");
    } catch (const std::exception &e) {
        msg_error(hwnd, L"保存失败\n" + u16(e.what()));
    }
}
void ReaderWindow::deleteNote(const Note &n) {
    try {
        if (!msg_yesno(hwnd, n.photos.empty() ? L"删除这条批注？" : L"删除这条批注和它的配图？", L"删除批注", L"删除")) return;
        if (!file_stamp(pdf).same_revision(atOpen)) throw std::runtime_error("原书已变化，请重新打开");
        NoteStore st(profile, key, count);
        // save undo snapshot including raw images
        UndoEntry ue; ue.op = 2; ue.note = n; ue.rev = n.rev;
        for (auto &ph : n.photos) { auto pr = st.photo_pair(n.id, ph.hash, false); ue.raws.push_back({ph.hash, pr.second}); }
        st.delete_note(n.id, n.rev);
        hiddenNotes.erase(n.id);
        undo.push_back(std::move(ue));
        while (undo.size() > 20) undo.erase(undo.begin());
        closeCards();
        invalidateNotes();
        say(L"已删除 · Ctrl+Z 撤销");
    } catch (const std::exception &e) { errorMsg(e); }
}
void ReaderWindow::toggleStar(Note note) {
    try {
        if (!file_stamp(pdf).same_revision(atOpen)) throw std::runtime_error("原书已变化，请重新打开");
        auto updated=store().edit_note(note.id,note.rev,note.kind,note.color,note.note,{},false,!note.starred);
        UndoEntry ue; ue.op=4; ue.note=note; ue.rev=updated.rev;
        undo.push_back(std::move(ue));
        if (undo.size()>20) undo.erase(undo.begin());
        for (auto &card:cards) if (card.noteId==note.id) card.full=updated;
        for (auto &item:notesPanelItems) if (item.id==note.id) {
            item.rev=updated.rev; item.starred=updated.starred;
        }
        // A pending page read may predate this commit.
        ++noteGeneration;
        notePending.clear();
        for (auto &[page,items]:pageNotes)
            for (auto &item:items) if (item.id==note.id) item.starred=updated.starred;
        ensureLayers();
        if (notesPanelKindFilter=="star") reloadVisibleNotes();
        say(updated.starred ? L"★ 已标为重点" : L"已取消重点",1200);
        invalidate();
    } catch (const std::exception &e) { reloadVisibleNotes(); errorMsg(e); }
}
void ReaderWindow::undoNote() {
    if (undo.empty()) { say(L"本次阅读没有可以撤销的批注操作"); return; }
    try {
        if (!file_stamp(pdf).same_revision(atOpen)) throw std::runtime_error("原书已变化，请重新打开");
        NoteStore st(profile, key, count);
        const UndoEntry &ue = undo.back();
        std::string restoredRev;
        if (ue.op == 1) {
            st.delete_note(ue.note.id, ue.rev);
        } else if (ue.op == 2) {
            // undo delete -> restore with identity & created; photos raw
            NotePayload p; p.filled = ue.note.filled; p.starred = ue.note.starred; p.id = ue.note.id; p.created = ue.note.created; p.kind = ue.note.kind; p.color = ue.note.color;
            p.quote = ue.note.quote; p.note = ue.note.note; p.prefix = ue.note.prefix; p.suffix = ue.note.suffix; p.parts = ue.note.parts;
            std::vector<PhotoInput> media;
            for (auto &raw : ue.raws) { PhotoInput pi; pi.raw = raw.second; media.push_back(pi); }
            Note res = st.add_note(p, media, true);
            // keep older undo entries pointing to this id valid (same id)
            restoredRev = res.rev;
        } else if (ue.op == 3) {
            std::vector<PhotoInput> media;
            for (auto &[hash,bytes]:ue.raws) media.push_back({bytes.empty(),hash,bytes});
            restoredRev = st.edit_note(ue.note.id, ue.rev, ue.note.kind, ue.note.color, ue.note.note, media, true, ue.note.starred, ue.note.filled).rev;
        } else if (ue.op==4) {
            restoredRev=st.edit_note(ue.note.id,ue.rev,ue.note.kind,ue.note.color,ue.note.note,{},false,ue.note.starred, ue.note.filled).rev;
        }
        if (!restoredRev.empty()) {
            for (auto it = undo.rbegin()+1; it != undo.rend(); ++it) {
                if (it->note.id == ue.note.id) { it->rev = restoredRev; break; }
            }
        }
        undo.pop_back();
        closeCards();
        invalidateNotes();
        say(L"已撤销");
    } catch (const std::exception &e) { errorMsg(e); }
}
void ReaderWindow::syncNoteCount() {
    int c = 0;
    try { NoteStore st(profile, key, count); c = st.summary().first; } catch (...) {}
    cachedNoteCount = c;
    if (barShown) layoutInputs();
}
void ReaderWindow::bookmarkHere() {
    cancelTimer(TM_WHEEL); cancelTimer(TM_TAP);
    Stop st=currentState();
    std::wstring initial = L"第 " + std::to_wstring(currentPage() + 1) + L" 页";
    std::wstring name = ask_text(hwnd, L"添加书签", L"书签名称", initial);
    if (name.empty()) return;
    try {
        bool added = change_mark(MarkOp::Add, "", str8(name), st.p, st.z, st.u, pdf, utf8(pdf.stem()), key, count);
        if (added && panel == PanelKind::Marks) { refreshMarks(); invalidate(); }
        say(added ? L"书签已保存" : L"当前位置已有书签");
    } catch (const std::exception &e) { errorMsg(e); }
}
void ReaderWindow::openUrl(const std::string &url) {
    if (url.empty()) return;
    if (msg_yesno(hwnd, L"打开网址\n" + u16(url), L"打开网址", L"打开")) ShellExecuteW(hwnd, L"open", u16(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
RECT ReaderWindow::boxRect(int page, const std::array<double,4> &b) const {
    int top = (int)(edges[page] - y);
    return {(int)std::lround(x + b[0] * pageWidth), (int)std::lround(top + b[1] * heights[page]),
            (int)std::lround(x + b[2] * pageWidth), (int)std::lround(top + b[3] * heights[page])};
}
int ReaderWindow::underlineThickness(const RECT &r) const {
    int th=std::clamp((int)(r.bottom-r.top)/16,1,3);
    return prefs.eyeCare ? std::max(th,uipx(2)) : th;
}

// Resolve the exact fragment under the pointer, not a whole multi-line bounding box.
// Hover and context menus need only the best hit. Build the cycle only on click.
const PageNote *ReaderWindow::noteAt(POINT pt, std::vector<std::string> *order) const {
    if (order) order->clear();
    if (!showInk || edges.empty() || pageWidth<=0) return nullptr;
    int p=index(y+pt.y);
    auto it=pageNotes.find(p);
    if (it==pageNotes.end() || p<0 || p>=(int)heights.size() || heights[p]<=0) return nullptr;
    using Rank=std::tuple<bool,double,bool>;
    std::vector<std::pair<Rank,const PageNote *>> matches;
    const PageNote *best=nullptr;
    Rank bestRank{};
    // For exact ties keep the topmost (last painted) mark first.
    for (auto i=it->second.rbegin();i!=it->second.rend();++i) {
        const auto &n=*i;
        if (hiddenNotes.count(n.id)) continue;
        double smallest=2; // normalized page area is at most 1
        for (const auto &b:n.boxes) {
            RECT r=boxRect(p,b);
            if (pt.x<r.left || pt.x>=r.right || pt.y<r.top) continue;
            if (n.kind=="line") r.bottom+=underlineThickness(r);
            if (pt.y>=r.bottom) continue;
            smallest=std::min(smallest,(b[2]-b[0])*(b[3]-b[1]));
        }
        if (smallest>1) continue;
        Rank rank{n.kind=="area",smallest,!n.memo};
        if (!best || rank<bestRank) { best=&n; bestRank=rank; }
        if (order) matches.emplace_back(rank,&n);
    }
    if (order) {
        std::stable_sort(matches.begin(),matches.end(),[](const auto &a,const auto &b){return a.first<b.first;});
        for (const auto &hit:matches) order->push_back(hit.second->id);
    }
    return best;
}
void ReaderWindow::openNotePreview(std::string id, int px, int py, bool autoCard, std::vector<std::string> hits) {
    try {
        NoteStore st(profile, key, count);
        Note n = st.read_one(id);
        PreviewCard c;
        c.noteId = id; c.x = px; c.y = py; c.autoCard = autoCard;
        if (hits.empty()) {
            // Expanding an automatic card or clicking a star targets its owner first.
            if (!autoCard) noteAt({px,py},&hits);
            std::erase(hits,id);
            hits.insert(hits.begin(),id);
        }
        c.idx=(int)(std::find(hits.begin(),hits.end(),id)-hits.begin());
        c.hits=std::move(hits);
        c.full = n; c.loaded = true;
        c.photos = n.photos;
        c.text = u16(trim_text(n.note).empty() ? (c.photos.empty() ? n.quote : "") : n.note);
        if (c.text.empty() && c.photos.empty()) c.text = n.kind == "area" ? (n.filled ? L"区域高亮" : L"区域标记") : L"已标记原文";
        c.url = n.url;
        layoutCard(c);
        if (autoCard) {
            for (auto &old : cards) {
                if (old.rect.top < c.rect.bottom + uipx(8) && c.rect.top < old.rect.bottom + uipx(8)) return;
            }
            c.btnClose = {c.rect.right - uipx(42), c.rect.top + uipx(2), c.rect.right - uipx(2), c.rect.top + uipx(38)};
            cards.push_back(std::move(c));
            later(TM_AUTO, 5600, [this]() { closeCards(true); autoNotes(); });
            invalidate();
            return;
        }
        closeCards();
        cards.push_back(std::move(c));
        seenNotes.insert(id);
        invalidate();
    } catch (const std::exception &e) { errorMsg(e); }
}
void ReaderWindow::closeCards(bool autoOnly) {
    if (cards.empty()) return;
    if (autoOnly) cards.erase(std::remove_if(cards.begin(), cards.end(), [](const PreviewCard &c) { return c.autoCard; }), cards.end());
    else cards.clear();
    if (cards.empty()) cancelTimer(TM_PICTURE);
    invalidate();
}
void ReaderWindow::autoNotes() {
    if (!showInk || !prefs.autoPopup || drag.mode != DragMode::None || barShown || sliderActive || !cards.empty() || selection.active || originValid || panel != PanelKind::None || cropMode || hidden || !IsWindowVisible(hwnd)) return;
    if (edges.empty()) return;
    int first = index(y), last = index(y + viewH - 1);
    int shownAuto = 0;
    for (int p = first; p <= last && shownAuto < 2; ++p) {
        auto it = pageNotes.find(p);
        if (it == pageNotes.end()) continue;
        for (auto &n : it->second) {
            if (!n.memo || seenNotes.count(n.id) || hiddenNotes.count(n.id)) continue;
            for (auto &b : n.boxes) {
                double a = x + b[0] * pageWidth, r = x + b[2] * pageWidth;
                double top = (double)(edges[p] - y) + b[1] * heights[p];
                double bot = (double)(edges[p] - y) + b[3] * heights[p];
                if (bot >= viewH * 0.04 && top <= viewH * 0.94 && r > 0 && a < viewW) {
                    openNotePreview(n.id, (int)((std::max(0.0, a) + std::min((double)viewW, r)) / 2), (int)std::min((double)viewH - 8, bot), true);
                    if (!cards.empty() && cards.back().noteId == n.id) { seenNotes.insert(n.id); ++shownAuto; }
                    break;
                }
            }
        }
    }
}

// ---------------- window / timers / lifecycle ----------------
void ReaderWindow::trim() {
    if (IsWindowVisible(hwnd) && !hidden) return;
    std::vector<uint8_t>().swap(paperPixels);
    surfaceFrame.reset();
    scrollSurface.release();
    bb.release();
    { std::lock_guard lock(renderMu); trimRender=true; }
    renderCv.notify_all();
    if (searchThread.joinable()) {
        // Retain the current ranked hits; the worker can rebuild its index on demand.
        // No active search. Keep a warm index across short task switches.
        later(TM_TRIM,pressure.low()?100:30000,[this]() {
            if (!hidden || closed || (originValid && !pressure.low())) return;
            { std::lock_guard lock(searchMu); trimIndex=true; }
            searchWake.notify_one();
        });
    }
    // In-flight requests still own their pending flags until their replies.
    layers.clear(); pageNotes.clear();
    filterCache.reset();
    thumbsState.clear(); photoThumbs.clear(); areaThumbs.clear();
    runBg(1, [](PdfDoc &doc) { doc.empty_store(); });
}
void ReaderWindow::restoreAfterMinimize() {
    hidden = false;
    schedulePictures();
    scheduleBarHide();
    restoring = true;
    covered = true;
    // applySize() issues the restore request with the final dimensions.
    later(TM_AUTO, 680, [this]() { autoNotes(); });
}
void ReaderWindow::setFull(bool on) {
    if (on) {
        if (IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)}; GetMonitorInfoW(mon, &mi);
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style &= ~WS_OVERLAPPEDWINDOW; style |= WS_POPUP | WS_VISIBLE;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);
        SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED);
    } else {
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style &= ~WS_POPUP; style |= WS_OVERLAPPEDWINDOW | WS_VISIBLE;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        ShowWindow(hwnd, SW_MAXIMIZE);
    }
    full = on;
}
void ReaderWindow::toggleFull() {
    if (hidden) return;
    closeCards();
    cancelTimer(TM_WHEEL);
    sliderDone();
    cancelBarReveal();
    restoring = covered = true;
    switching = true;
    setFull(!full);
    later(TM_RESIZE, 0, [this]() { applySize(); });
}
void ReaderWindow::onSize(int w, int h) {
    if (!hwnd) return;
    bool nowMin = w == 0 && h == 0;
    if (nowMin) {
        if (!ready || hidden) return;
        thumbStop();
        hidden = true;
        panTimer.cancel();
        cancelTimer(TM_PICTURE); cancelTimer(TM_SCRUB_STEP);
        cancelBarReveal();
        overBar = false;
        predict = -1;
        cancelTimer(TM_RESIZE); cancelTimer(TM_SETTLE); cancelTimer(TM_LOWRES); cancelTimer(TM_TURN); cancelTimer(TM_AHEAD); cancelTimer(TM_WHEEL); cancelTimer(TM_AUTO); cancelTimer(TM_EDGE); cancelTimer(TM_HIDE_BAR);
        sliderDone();
        later(TM_TRIM, 900, [this]() { trim(); });
        invalidate();
        return;
    }
    if (w != W || h != H) closeCards();
    W = w; H = h;
    if (W < 30 || H < 30) return;
    if (hidden) {
        cancelTimer(TM_TRIM);
        // Keep size for restore; re-layout once visible
        later(TM_RESIZE, 48, [this]() { restoreAfterMinimize(); applySize(); });
        return;
    }
    int delay = (switching || !ready) ? 0 : 24;
    later(TM_RESIZE, delay, [this]() { applySize(); });
}
void ReaderWindow::onClose() {
    if (closed || !IsWindowEnabled(hwnd) || !ensureClosed()) { goShelf = false; return; }
    if (sliderActive) sliderDone();
    bool returnToShelf = goShelf;
    goShelf = false;
    if (originValid) {
        int answer = IDNO;
        if (std::abs(origin.p - position()) > 0.0008 || std::abs(origin.u - u) > 0.001 || origin.z != z) {
            answer = msg_yesnocancel(hwnd, L"关闭后，下次打开这本书从哪里继续？\n当前位置为第 "+std::to_wstring(currentPage()+1)+L" 页，搜索前为第 "+std::to_wstring(1+(int)origin.p)+L" 页。", L"保存阅读位置");
            if (answer == IDCANCEL) return;
        }
        finishSearch(answer == IDYES ? SearchExit::ReadHere : SearchExit::Return);
    }
    if (!save() && !msg_yesno(hwnd, L"仍要放弃本次进度并退出吗？", L"未能保存",L"放弃并退出",L"继续阅读")) { return; }

    if (!instanceTag.empty()) RemovePropW(hwnd, to_wide(instanceTag + ".Paint").c_str());
    hidePanel();
    closed = true;
    alive->store(false);
    cancelTimer(TM_SAVE);
    stopThreads();

    if (exportThread.joinable()) { if (exportCancel) exportCancel->store(true); exportThread.join(); }

    // All publishers have stopped. Windows drops posted messages on
    // DestroyWindow without deleting the payloads. Do not run callbacks here.
    MSG pending{};
    while (PeekMessageW(&pending,hwnd,BM_FRAME,BM_CROP,PM_REMOVE | PM_QS_POSTMESSAGE)) {
        if (pending.message==WM_QUIT) { PostQuitMessage((int)pending.wParam); break; }
        if (pending.hwnd!=hwnd) continue;
        auto arg=pending.lParam;
        switch (pending.message) {
            case BM_FRAME: delete reinterpret_cast<FrameMsg*>(arg); break;
            case BM_BG_TASK: delete reinterpret_cast<std::function<void()>*>(arg); break;
            case BM_LAYER: delete reinterpret_cast<LayerMsg*>(arg); break;
            case BM_OUTLINE: delete reinterpret_cast<OutlineMsg*>(arg); break;
            case BM_LABELS: delete reinterpret_cast<LabelsMsg*>(arg); break;
            case BM_SEARCH: delete reinterpret_cast<SearchDoneMsg*>(arg); break;
            case BM_BOXES: delete reinterpret_cast<BoxesMsg*>(arg); break;
            case BM_CROP: delete reinterpret_cast<CropMsg*>(arg); break;
        }
    }

    if (returnToShelf) {
        fs::path exe = to_path(exe_path());
        launch_child(exe, L"\"" + exe.wstring() + L"\"", exe.parent_path(), {{L"PDFSHELF_RETURN", to_wide(utf8(pdf))}});
    }
    DestroyWindow(hwnd);

}
bool ReaderWindow::ensureClosed() {
    if (photoViewer) { say(L"请先关闭图片窗口"); if (photoViewer && photoViewer->hwnd) SetForegroundWindow(photoViewer->hwnd); return false; }
    if (exporting) { say(L"导出中，请先取消或等待完成"); return false; }
    return true;
}

// ---------------- init / run ----------------
void ReaderWindow::startThreads() {
    renderThread = std::thread([this]() { renderLoop(); });
    bgThread = std::thread([this]() { bgLoop(); });
}
void ReaderWindow::stopThreads() {
    {
        std::lock_guard<std::mutex> lk(renderMu);
        renderStop = true;
    }
    renderCv.notify_all();
    if (renderThread.joinable()) renderThread.join();
    if (previewThread.joinable()) previewThread.join();
    {
        std::lock_guard<std::mutex> lk(bgMu);
        bgStop = true;
    }
    bgCv.notify_all();
    if (bgThread.joinable()) bgThread.join();
    { std::lock_guard lock(searchMu); pendingSearch = -1; }
    searchWake.notify_one();
    if (searchThread.joinable()) searchThread.join();
    if (labelsThread.joinable()) labelsThread.join();
}

int run_reader(const fs::path &pdfIn, const std::wstring &visitId) {
    fs::path pdf = pdfIn;
    if (pdf.empty() || !file_exists(pdf) || lower_wide(pdf.extension().wstring()) != L".pdf") {
        msg_error(nullptr, L"请选择本地 PDF 文件", L"PDF 阅读器");
        return 1;
    }
    std::string launchId = get_env_u8(L"PDFSHELF_REQUEST");
    SetEnvironmentVariableW(L"PDFSHELF_REQUEST", nullptr);
    fs::path profile = profile_dir();
    ensure_dir(profile);
    Settings settings = read_settings();
    // Identify the book (fast cached stamp, otherwise hash).
    Stamp st = file_stamp(pdf);
    std::string key; int knownCount = 0;
    std::vector<PdfPageSize> initialSizes;
    auto meta = settings.verifyBytes ? std::nullopt : read_meta(pdf);
    if (meta) { key = meta->key; knownCount = meta->count; }
    else {
        // validate/open once to get page count
        int pc = 0;
        try { PdfDoc d; d.open(pdf); pc = d.count(); initialSizes = d.pages(); }
        catch (const std::exception &e) { msg_error(nullptr, u16(e.what()).c_str(), L"PDF 书架"); return 1; }
        key = sha256_file(pdf);
        if (!file_stamp(pdf).same_revision(st)) { msg_error(nullptr, L"文件刚刚发生变化，请重新选择。", L"PDF 书架"); return 1; }
        remember_meta(pdf, st, key, pc);
        knownCount = pc;
    }
    InstanceGate gate(profile, key, true);
    if (gate.result == InstanceResult::Activated) {
        if (!visitId.empty()) write_visit_pending(key, to_utf8(visitId));
        if (is_hex_lower(launchId, 32)) write_ticket_ready(launchId, GetCurrentProcessId());
        return 0;
    }
    if (gate.result == InstanceResult::Busy) return 0;
    try {
        ReaderWindow rw;
        rw.launchTicket = launchId; rw.pdf = pdf; rw.bookTitle = pdf.stem().wstring(); rw.profile = profile; rw.key = key; rw.instanceTag = gate.tag;
        rw.atOpen = st; rw.verifyBytes = settings.verifyBytes; rw.areaImages = settings.areaImages;
        rw.alive->store(true);
        {
            if (initialSizes.empty() || !stamp_valid(st)) {
                PdfDoc doc; doc.open(pdf);
                initialSizes = doc.pages();
            }
            auto now=file_stamp(pdf);
            if (!now.same_revision(st))
                throw std::runtime_error("原书已变化，请重新打开");
            rw.sizes=std::move(initialSizes);
            rw.count=(int)rw.sizes.size();
        }
        if (rw.count != knownCount) {
            rw.key = sha256_file(pdf);
            if (!file_stamp(pdf).same_revision(st)) throw std::runtime_error("书籍已更新");
            remember_meta(pdf, st, rw.key, rw.count);
        }
        rw.prefs = read_preferences(rw.key);
        set_paper_theme(rw.prefs.eyeCare);
        auto ld = read_labels(rw.key, rw.count);
        if (ld) { rw.labels = ld->labels; rw.labelsReady = true; }
        // resume position
        ResumeState rs = read_resume(rw.key, rw.count, rw.prefs.remember);
        rw.resumeBusy=rs.busy;
        if (rs.busy) rw.waitingStamp=file_stamp(position_path(rw.key));
        rw.initialPos = rs.position;
        rw.expectedExists = rs.expected_exists; rw.expectedRaw = rs.expected;
        if (!rs.warning.empty()) rw.say(u16(rs.warning));
        if (rs.hasNavigation) rw.readingPath.load(&rs.navigation);
        if (rs.view.has && rw.prefs.remember) { rw.z = rs.view.z; rw.u = rs.view.u; }
        if (!visitId.empty()) {
            rw.initialVisit = true;
            auto marks = bookmarks_for(rw.key, rw.count);
            auto it = std::find_if(marks.begin(), marks.end(), [&](const Bookmark &b) { return u16(b.id) == visitId; });
            if (it == marks.end()) {
                msg_error(nullptr, L"书签所属文件已变化，请核对版本。", L"PDF 阅读器");
                return 1;
            }
            Stop before{rs.position, rw.prefs.remember && rs.view.has ? rs.view.u : 0.5, rw.prefs.remember && rs.view.has ? rs.view.z : 100, "阅读"};
            rw.initialPos = it->p; rw.z = it->z; rw.u = it->u;
            rw.readingPath.record(before, Stop{it->p, it->u, it->z, "书签"}, "书签");
            rw.dirty = true;
        }
        rw.setup();
        rw.runMessageLoop();
        return 0;
    } catch (const std::exception &e) {
        msg_error(nullptr, (L"无法打开阅读器。请检查 PDF 和运行环境，修复后重新打开。\n" + u16(std::string(e.what()).substr(0, 380))).c_str(), L"PDF 阅读器");
        return 1;
    }
}
void ReaderWindow::applyInitialVisit() {}
