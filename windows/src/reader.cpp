#include "reader.h"
#include <windowsx.h>
#include "pdf.h"
#include "data.h"
#include "notes.h"
#include "img.h"
#include "util.h"
#include "ui.h"
#include "instance.h"
#include "photo_viewer.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <chrono>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <set>
#include <map>
#include <atomic>
#include <tuple>
#include <bit>

static const UINT BM_FRAME = WM_APP + 1;
static const UINT BM_BG_TASK = WM_APP + 2;
static const UINT BM_LAYER = WM_APP + 3;
static const UINT BM_OUTLINE = WM_APP + 4;
static const UINT BM_LABELS = WM_APP + 5;
static const UINT BM_SEARCH = WM_APP + 6;
static const UINT BM_BOXES = WM_APP + 7;
static const UINT BM_CROP = WM_APP + 8;

enum TimerId : UINT_PTR {
    TM_TIP = 100, TM_TIPHIDE, TM_SAVE, TM_SETTLE, TM_AUTO, TM_EDGE, TM_WHEEL, TM_LOWRES,
    TM_TURN, TM_AHEAD, TM_HIDE_BAR, TM_TOP_EDGE, TM_TAP, TM_RESIZE, TM_LABELS, TM_SEARCH,
    TM_OPEN_VISIT, TM_TRIM, TM_COOL, TM_SLIDER, TM_PANEL_SCROLL, TM_EXPORT, TM_THUMB_TRIM, TM_PICTURE, TM_SCRUB_STEP, TM_TEXT_HOLD, TM_BUTTON_REPEAT, TM_RESULTS_FOLLOW, TM_RETRY_NOTES, TM_RESUME, TM_FILTER
};

// Extra contiguous pixels for fine thumb motion. A step always uses
// original page pixels and is discarded on a new direction or release.
struct ScrubSpan {
    int delta=0;
    double start=0, duration=0;
};
struct FrameMsg {
    ScrubSpan span;
    long long seq = 0;
    bool low = false, preview = false;
    long long top = 0;
    int left = 0, pageWidth = 0;
    bool buffered = false;
    double cost = 0;
    std::shared_ptr<Raster> raster;
    std::weak_ptr<Raster> copiedFrom; // only set when render_view can reuse this exact source
};
struct LayerMsg { int page = 0; bool ok = false; PdfLayer layer; };
struct OutlineMsg { bool ok = false; std::string err; std::vector<PdfTocRow> rows; };
struct LabelsMsg { bool ok = false; LabelData data; std::string signature; };
struct PageMatches {
    int page=0;
    std::wstring text;
    std::vector<SearchSentence> sentences;
    std::vector<int> termCounts, termStarts;
    SearchLayout layout;
};
struct SearchDoneMsg { bool hasText=false; int start = 0, scanned = 0; bool done = false; int token = 0; bool ok = false; std::string err; std::vector<PageMatches> pages; };
struct BoxesMsg { SearchLayout layout; int page = 0; int token = 0; bool ok = false; std::string err; std::vector<std::vector<std::array<double, 4>>> matches; };
struct CropMsg { int key = -1, generation = 0; Img img; bool retry = false; };

struct RenderRequest {
    std::chrono::steady_clock::time_point zoomDeadline{};
    long long seq = 0;
    int viewW = 0, viewH = 0, pageWidth = 0, xoff = 0;
    long long y = 0;
    bool low = false;
    bool scrub = false, assist = false, buffered = false, thumbnail = false, cachePage=false;
    ScrubSpan span;
    std::vector<ViewBand> spanBands;
    ViewBand nextBand{-1,0,0};
    int previewWidth = 640;
    std::vector<ViewBand> bands;
    int predictPage = -1;
    long long predictY = 0;
    std::vector<ViewBand> predictBands;
};

enum class PanelKind { None, Outline, Thumbs, Marks, Notes, Results, History };
enum class BarMode { Normal, Find, Resume };
enum class SearchExit { Return, ReadHere, Cancel };
enum class DragMode { None, Text, Area, Pan, Scroll, Slider };

struct OutlineState {
    std::vector<PdfTocRow> rows;
    std::vector<int> parent;
    std::vector<bool> branch;
    std::set<int> filterFolded, folded;
    auto &folds() { return filter.empty() ? folded : filterFolded; }
    bool expandable(int i) const {
        if (!branch[i] || filter.empty()) return branch[i];
        auto it=shown.upper_bound(i);
        return it!=shown.end() && parent[*it]==i;
    }
    std::vector<int> visible;
    void rebuild() {
        visible.clear();
        int hidden = -1;
        for (int i : filteredRows) {
            if (hidden >= 0 && rows[i].level > rows[hidden].level) {
                if (focus == i) focus = hidden;
                continue;
            }
            visible.push_back(i);
            hidden = folds().count(i) ? i : -1;
        }
    }
    int focus = 0;
    double top = 0;
    double position = -1;
    std::wstring filter;
    std::set<int> shown;
    std::vector<int> filteredRows;
    bool loaded = false, error = false;
    bool revealFocus = false, centerFocus = false;
};
struct MarksState { std::vector<Bookmark> items; double scroll = 0; int selected = -1; std::wstring filter; };
struct ResultRow {
    int first, last, top, height;
    std::vector<TextSpan> lines;
    int groupStart=0, groupEnd=0, bodyTop=0, contextStart=-1, excerptEnd=0;
    bool omitted=false, heading=false, standalone=false, isolated=false, clippedContext=false;
    int headingLines=0, focusLine=0;
    std::wstring prefix;
    struct TermLink { int x, w, target, line, source; std::wstring label; };
    std::vector<TermLink> links;
    std::wstring pageSummary;
};
struct ResultsState {
    // The first group can be short so a reading anchor at rank 160 has
    // neighbours on both sides. Manual groups still partition all ranks.
    static constexpr int batch=160;
    int prefix=0;
    int startFor(int rank) const {
        return rank<prefix ? 0 : prefix+(rank-prefix)/batch*batch;
    }
    int capacity() const { return offset==0 && prefix ? prefix : batch; }
    bool follow=true, landed=false;
    std::set<int> pendingAnchor;
    void browse() { follow=false; pendingAnchor.clear(); }
    double scroll=0;
    int selected=-1, offset=0, linkRank=-1, linkSource=-1;
    int width=0, first=-1, length=0, content=0, viewport=0;
    std::vector<ResultRow> rows;
};
struct ThumbsState {
    struct Tile { Img bgra; long long used = 0; bool draft = false; };
    // A drag has one render in flight. The grip tracks the requested page
    // independently of the last completed page, like the main slider.
    int shown = -1, pendingDirection = 0;
    bool pendingDraft = false, tracking = false;
    double lastMove = 0;
    std::map<int,Tile> images;
    std::set<int> failed;
    std::vector<int> matches; // Empty query maps directly to PDF page indices.
    std::wstring query;
    int columns = 1, selected = -1, reading = -1, pending = -1, generation = 0;
    int row = 1, maxScroll = 0, first = 0, end = 0, targetW = 0, targetH = 0;
    bool reveal = false, center = false, fallback = false, gliding = false;
    double goal = 0, tick = 0, velocity = 0;
    int direction = 0;
#ifdef PDFSHELF_TEST
    int frames = 0, lastOffset = -1;
    double lastTick = 0, maxGap = 0;
#endif
    RECT grid{}, track{}, grip{}, controls[3]{};
    size_t bytes = 0;
    long long clock = 0;
    int total(int count) const { return query.empty() ? count : (int)matches.size(); }
    int page(int k) const { return query.empty() ? k : matches[k]; }
    void clear() { ++generation; shown=-1; tracking=false; images.clear(); failed.clear(); bytes = 0; }
};
struct HistoryState { std::vector<Stop> stops; int current = 0; double scroll = 0; };

struct PreviewCard {
    std::vector<std::string> hits;
    int idx = 0;
    int x = 0, y = 0;
    RECT rect{};
    RECT btnNext{}, btnStar{}, btnEdit{}, btnUrl{}, btnCopyUrl{}, btnClose{};
    bool autoCard = false;
    std::string noteId;
    std::vector<PhotoMeta> photos;
    std::vector<RECT> photoRects;
    struct Picture {
        Img image;
        bool failed=false, ready=false, pending=false;
        int index=0;
        double due=0;
        std::shared_ptr<PhotoFrames> motion;
    };
    std::vector<std::shared_ptr<Picture>> pictures;
    std::vector<std::wstring> lines;
    RECT body{};
    int visible = 0, firstLine = 0, wheelRest = 0;
    int overflow() const { return std::max(0, (int)lines.size()-visible); }
    std::wstring text;
    std::string url;
    Note full;
    bool loaded = false;
};

struct SelectionState {
    bool active = false;
    bool areaFilled = true;
    bool isArea() const { return kind == "area"; }
    bool isHighlight() const { return isArea() ? areaFilled : kind == "highlight"; }
    void chooseStyle(bool highlight) {
        if (isArea()) areaFilled = highlight;
        else kind = highlight ? "highlight" : "line";
    }
    std::string kind = "highlight", color = "gold";
    std::vector<std::pair<int, std::vector<std::array<double, 4>>>> parts;
    std::string quote;
};

struct DragState {
    DragMode mode = DragMode::None;
    int x = 0, y = 0;
    double sx = 0, sy = 0;
    bool moved = false;
    int startPage = 0, startLine = 0, startChar = 0;
    int endPage=-1, endLine=-1, endChar=-1;
    int edgeStep=0;
    double lastSelectionPaint=0;
    double startU = 0, startV = 0;
    bool dismissed = false;
    bool middle = false;
    ULONGLONG began = 0;
    bool textStart = false;
    bool includeTables = false;
    bool plainLeft = false;
};

struct UndoEntry {
    int op = 0; // 1 = undo add -> delete; 2 = undo delete -> restore; 3 = undo edit; 4 = undo metadata-only edit (including star)
    Note note;
    std::string rev;
    std::vector<std::pair<std::string, std::string>> raws;
};

struct ReaderWindow {
    HWND hwnd = nullptr;
    BackBuffer bb, scrollSurface;
    std::weak_ptr<Raster> surfaceFrame;
    std::vector<uint8_t> paperPixels; // display only, cleared with the source frame
    // A zoom preview never changes the geometry or the contents of the sharp frame.
    struct ZoomPreview {
        long long seq=0;
        int page=0, height=0;
        long long offset=0;
        bool visible=false;
        bool painted=false;
    } zoomPreview;
    bool continuingZoom=false;
    void wheelZoom(int next, int sx, int sy);
    bool prepareSurface(HDC dc,const uint8_t *pixels,const BITMAPINFO &bmi);
    bool paintZoomPreview(HDC dc, const uint8_t *pixels, const BITMAPINFO &bmi);
    void tintRows(int first, int end);
#ifdef PDFSHELF_TEST
    int zoomPaints=0, lastZoomWidth=0;
#endif
    bool hasPageOverlay() const {
        if (selection.active) return true;
        if ((showInk || originValid) && !edges.empty()) {
            for (int i = index(y); i <= index(y + viewH - 1); ++i) {
                auto it = pageNotes.find(i);
                if (showInk && it != pageNotes.end() && !it->second.empty()) return true;
                if (originValid) {
                    auto matches = hitPages.find(i);
                    if (matches != hitPages.end() && !matches->second.empty()) return true;
                }
            }
        }
        return false;
    }
    int W = 0, H = 0, viewW = 0, viewH = 0;
    fs::path pdf;
    std::wstring bookTitle;
    fs::path profile;
    std::string key, instanceTag;
    int count = 0;
    std::vector<PdfPageSize> sizes;
    Stamp atOpen;
    bool verifyBytes = false;
    bool areaImages = true;
    Preferences prefs;
    std::vector<int> labels;
    bool labelsReady = false;
    std::string labelsSig;
    bool initialVisit = false;
    std::string launchTicket;
    std::thread searchThread;
    long long wheelGoal = 0;
    double wheelTime = 0;
    // One-shot timers. Created only on demand, disarmed between gestures.
    struct GestureTimer {
        HANDLE handle = nullptr;
        bool tried = false, armed = false;
        ~GestureTimer() { if (handle) CloseHandle(handle); }
        void cancel() {
            if (armed) CancelWaitableTimer(handle);
            armed = false;
        }
        bool arm(double seconds) {
            if (!tried) {
                tried = true;
                constexpr DWORD highResolution = 0x00000002; // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
                handle = CreateWaitableTimerExW(nullptr, nullptr, highResolution, TIMER_MODIFY_STATE | SYNCHRONIZE);
            }
            if (!handle) return false;
            LARGE_INTEGER due{};
            due.QuadPart = -std::max(10000LL, std::llround(seconds * 10000000.0));
            armed = SetWaitableTimer(handle, &due, 0, nullptr, nullptr, FALSE) != FALSE;
            return armed;
        }
    } wheelTimer, panTimer, scrubTimer;
    HMONITOR panMonitor = nullptr;
    double panInterval = 1./120, lastPanTime = 0;
    void panTo(int mx, int my);
    int thumbOffset = 0, thumbAnchor = 0;
    double thumbRemainder = 0;
    void wheelTick();

    // reading position
    double initialPos = 0;
    bool expectedExists = false, resumeBusy=false;
    int resumeTries=0, saveRetries=0, zoomRemainder=0;
    Stamp waitingStamp;
    void retryResume();
    std::map<int,int> noteFailures;
    std::atomic<int> filterSeq{0};
    struct FilterCache {
        Stamp stamp,wal;
        int generation=-1;
        std::vector<Note> rows;
        std::vector<std::wstring> text;
    };
    std::shared_ptr<FilterCache> filterCache;
    std::string expectedRaw;
    bool dirty = false;
    long long saveSeq = 0;
    ReadingPath readingPath;
    bool originValid = false;
    Stop origin;
    double originU = 0;
    int originZ = 100;

    // view
    int z = 100;
    double u = 0.5;
    int x = 0;
    long long y = 0;
    int pageWidth = 0;
    std::vector<int> heights;
    std::vector<long long> edges;
    long long extent = 0;
    bool hidden = false, covered = false, restoring = false, ready = false, closed = false, switching = false, full = true;
    bool sliderActive = false;
    long long previewFloor = 0;
    double lastPreview = 0;
    double previewRate = 0, previewTime = 0;
    double previewBusyUntil = 0, lastSlowPreview = 0;
    int previewTier = 0;
    bool cacheScrub = false, conserveScrub = false;
#ifdef PDFSHELF_TEST
    bool testScrubPressure = false;
#endif
    void choosePreview(long long ny, double now, double interval, bool continuing);
    ScrubSpan scrubSpan;
    void advanceScrub(long long seq,ScrubSpan span);
    std::atomic<bool> previewRecycling{false};
    int previewWidth = 640;
    int thumbHeight() const {
        return std::min(H, std::max(uipx(40), (int)((double)H * H / std::max(1LL, extent))));
    }
    Stop sliderStart;
    bool fastDrag = false;
    int direction = 1;
    double lastMove = 0;
    double savedLastTurn = 0;
    // Repeated page commands should leave time to recognise each page.
    static constexpr int holdDelayMs = 420, pagePeriodMs = 250;
    WPARAM pagingKey = 0;
    double nextKeyPage = 0;
    bool pageReady(double now) const {
        return (frontSeq==renderReqSeq && !frontLow) || now-lastMove>=.750;
    }
    struct Pressure {
        HANDLE event=CreateMemoryResourceNotification(LowMemoryResourceNotification);
        ~Pressure(){if(event) CloseHandle(event);}
        bool low() const {
            BOOL value=FALSE;
            return event && QueryMemoryResourceNotification(event,&value) && value;
        }
    } pressure;
    int turnStep = 0, rapidTurnDir = 0;
    long long turnFloor = 0;
    int predict = -1;
    bool draggingSlider = false;

    // render thread
    std::thread renderThread, previewThread;
    std::atomic<bool> usePreview{true};
    RenderRequest thumbSlot; // Single job, protected by renderMu.
    std::mutex renderMu;
    std::condition_variable renderCv;
    RenderRequest renderLatest, releasePreview;
    long long renderReqSeq = 0;
    std::atomic<bool> renderStop{false};
    std::shared_ptr<Raster> front;
    bool frontLow = false;
    int sourceX = 0, sourceY = 0, bufferWidth = 0, bufferLeft = 0, titlePage = -1;
    long long bufferTop = 0;
    bool buffered = false;
    bool coversView() const {
        return front && buffered && !frontLow && bufferWidth == pageWidth &&
            bufferLeft >= x && bufferLeft - x + viewW <= front->w &&
            y >= bufferTop && y - bufferTop + viewH <= front->h;
    }
    void useBuffer() {
        sourceX = bufferLeft - x;
        sourceY = (int)(y - bufferTop);
        invalidate();
    }
    long long frontSeq = 0;
#ifdef PDFSHELF_TEST
    long long paintedSeq = 0;
    int panelPaints = 0, noteLayouts = 0;
    int paintedFrames = 0, positions = 0, seenX = 0, seenWidth = -1;
    long long seenY = -1;
    double lastPositionTime = 0, longestGap = 0;
    long long paintedTop = 0, frontTop = 0;
    int paintedX = 0, paintedY = 0;
#endif

    // bg thread
    enum class ViewRead { None, Layer, Notes };
    struct BgJob {
        int prio;
        long long seq;
        std::function<void(PdfDoc &)> fn;
        ViewRead read = ViewRead::None;
        int page = -1;
    };
    struct BgCmp { bool operator()(const BgJob &a, const BgJob &b) const { return a.prio != b.prio ? a.prio > b.prio : a.seq > b.seq; } };
    std::thread bgThread;
    std::mutex bgMu;
    std::condition_variable bgCv;
    std::vector<BgJob> bgQueue; // heap under bgMu; queued view reads can be removed
    int bgFirst=-1, bgLast=-1, bgNotes=-1;
    long long bgCounter = 0;
    bool bgStop = false;

    // layers & notes
    std::map<int, PdfLayer> layers;
    std::set<int> layerPending, layerFailed;
    std::map<int, std::vector<PageNote>> pageNotes;
    std::set<int> notePending;
    std::string lastLayerError;
    bool showInk = true;
    std::set<std::string> seenNotes, hiddenNotes; // window-local, keyed across page fragments
    void toggleNoteVisibility(const std::string &id);
    std::string hoverNote, focusNote;
    std::vector<PreviewCard> cards;
    struct StarHit { RECT rect; std::string id; };
    std::vector<StarHit> starHits;
    const std::string *starAt(POINT pt) const {
        if (showInk && !cropMode && !fastDrag && !frontLow)
            for (auto it=starHits.rbegin();it!=starHits.rend();++it)
                if (PtInRect(&it->rect,pt)) return &it->id;
        return nullptr;
    }
    std::vector<DragState> nullDrag;
    DragState drag;
    bool cropMode = false;
    SelectionState selection;
    AnnotationColors annotationColors;
    RECT selBarRect{};
    bool markPressed = false;
    std::vector<std::pair<RECT,int>> selButtons;
    std::vector<UndoEntry> undo;
    bool exporting = false;
    std::shared_ptr<std::atomic<bool>> exportCancel;
    std::string exportMessage;
    std::thread exportThread;
    HMENU activeMenu = nullptr;
    PhotoViewer *photoViewer = nullptr;
    std::weak_ptr<Img> openingIllustration;
    void viewerClosed();
    bool goShelf = false;
    int selBarX = 0, selBarY = 0;
    int lastMx = 0, lastMy = 0;
    bool trackingMouse = false, trackingCaption = false;

    // outline and panels
    PanelKind panel = PanelKind::None;
    std::wstring lastNav = L"目录";
    OutlineState outline;
    MarksState marksState;
    ResultsState resultsState;
    ThumbsState thumbsState;
    HistoryState historyState;
    double panelScroll = 0;
    RECT panelRect{};
    std::vector<std::pair<RECT, std::function<void()>>> panelHits;
    bool panelScrolling = false, revealPanelRow = false;
    int panelMax = 0;
    RECT panelTrack{}, panelGrip{};
    double &listOffset();
    void scrollList(double to);
    void layoutList(int top, int bottom, int content, int selected = -1, int rowHeight = 0);
    double panelDragY = 0, panelDragScroll = 0;
    int panelPressRow = -1;
    int panelPressPart = 0;
    bool panelPressArrow = false;
    // notes panel
    struct AreaThumb { Img image; bool ready=false; };
    void drawArea(HDC dc,const Note &note,RECT r);
    std::map<std::string,std::shared_ptr<AreaThumb>> areaThumbs;
    struct NoteRow {
        int top, height, photoSlot;
        bool expanded, hasMore;
        std::vector<std::wstring> title, quote;
    };
    std::vector<NoteRow> noteRows;
    int noteRowWidth = 0, noteRowDpi = 0;
    bool notesPanelError = false;
    void layoutNoteRows(HDC dc, int width);
    std::vector<Note> notesPanelItems;
    int notesPanelTotal = 0, notesPanelStart = 0;
    std::string notesPanelAnchor;
    std::wstring notesPanelFilter;
    std::string notesPanelKindFilter, notesPanelColorFilter;
    int notesPanelUndoCount = 0;
    bool notesPanelLoaded = false;
    double notesPanelScroll = 0;
    bool centerPanelNote = false;
    double panelScale = 1.0;
    std::map<std::string, Img> photoThumbs;
    void showPhoto(const Note &note, int index);
    void layoutCard(PreviewCard &c);
    const Img &photoThumb(const Note &note, int i);
    void drawPhotos(HDC dc, const Note &note, int x, int y, int slot);
    std::set<std::string> notesExpanded;

    // toolbar / bars
    BarMode barMode = BarMode::Normal;
    bool changedToolsOnClick = false;
    // Existing toolbar IDs plus the two pairs outside the main bar.
    enum { ZoomOut=40, ZoomIn, SmallerTiles, LargerTiles };
    int heldButton=0;
    bool canRepeat(int id);
    void pressButton(int id, bool hold);
    void repeatButton();
    void stopButton();
    bool barShown = false, barPinned = false, hotTop = false, overBar = false;
    bool barAtEdge = false;
    bool edgeFast = false;
#ifdef PDFSHELF_TEST
    // Private desktops cannot own the physical pointer. Supply only the
    // hit test used to reconcile delayed leave notifications in tests.
    int testLeaveHit = -1;
    POINT testLeavePoint{};
#endif
    RECT barRect{}, zoomRect{}, zoomBtns[3]{};
    bool zoomOpen = false;
    int zoomViewWidth = 0;
    std::vector<RECT> outlineButtons;
    void placeZoom();
    void paintZoom(HDC dc);
    std::vector<std::pair<RECT, int>> barButtons; // id
    RECT findBarRect{}, resumeBarRect{};
    std::vector<std::pair<RECT, int>> findButtons;
    RECT pageInputRect{}, printInputRect{}, keywordRect{}, rankRect{}, panelInputRect{};
    std::vector<std::tuple<RECT, int, std::wstring>> barLabels, findLabels, resumeLabels;
    std::vector<std::pair<RECT, int>> resumeButtons;
    EditField pageInput, printInput, keywordInput, rankInput, panelInput;
    int panelInputMode = 0; // 1 outline filter, 2 marks filter, 3 thumbs filter, 4 notes search
    std::wstring tipText;
    double badgeY = 0;
    bool badgeShown = false;
    std::wstring badgeText;

    // search
    std::atomic<int> searchToken{0};
    bool searching = false, noText=false;
    std::string searchTerm;      // raw keyword
    SearchTerms searchKey;
    SearchScope searchScope=SearchScope::Any, pendingScope=SearchScope::Any;
    std::vector<PageMatches> searchPages;
    std::vector<std::pair<int, int>> hits;
    std::map<int, std::pair<int, int>> searchRanges; // page -> base index, count
    std::map<int, std::vector<std::vector<std::array<double, 4>>>> hitPages;
    std::set<int> hitPending;
    int wantedHit = -1, chosenHit = -1;
    std::mutex searchMu;
    std::condition_variable searchWake;
    SearchTerms pendingTerm;
    int pendingSearch = 0, scanned = 0;
    void searchLoop();
    int noteGeneration = 0, cachedNoteCount = 0;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    int instancePid = 0;

    // timers
    std::map<UINT_PTR, std::function<void()>> timers;
    double lastAutoCheck = 0;

    // labels thread
    std::thread labelsThread;
    std::atomic<uint64_t> deferSamplesUntil{0};
    int slowPage=-1;
    bool trimRender=false; // renderMu
    bool trimIndex=false; // searchMu
    void trimHitBoxes();

    // ----- basic helpers -----
    double now() const { return (double)GetTickCount64() / 1000.0; }
    int index(long long yy) const {
        if (edges.empty()) return (int)std::max(0.0, std::min((double)count - 1, initialPos));
        int l = 0, r = (int)edges.size() - 1;
        while (l + 1 < r) { int m = (l + r) / 2; if (edges[m] <= yy) l = m; else r = m; }
        return std::max(0, std::min(count - 1, l));
    }
    double position(long long yy = LLONG_MIN) const {
        if (edges.empty()) return initialPos;
        if (yy == LLONG_MIN) yy = y;
        int i = index(yy);
        double frac = (double)(yy - edges[i]) / ((double)heights[i] + 8.0);
        if (frac < 0) frac = 0; if (frac > 0.999999) frac = 0.999999;
        return i + frac;
    }
    long long pixel(double p) const {
        if (edges.empty()) return 0;
        int i = (int)std::floor(p);
        if (i < 0) i = 0; if (i >= count) i = count - 1;
        return edges[i] + (long long)std::llround((p - i) * (heights[i] + 8.0));
    }
    int currentPage() const {
        if (edges.empty()) return 0;
        int i = index(y);
        return index(y + (long long)std::min(viewH * 0.20, heights[i] * 0.3));
    }
    Stop currentState() const { return Stop{position(), u, z, "阅读"}; }
    void setTip(const std::string &s, int ms = 2400) {
        tipText = u16(s);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void say(const std::wstring &s, int ms = 2400) {
        tipText = s;
        InvalidateRect(hwnd, nullptr, FALSE);
        if (ms > 0) later(TM_TIPHIDE, ms, [this]() { tipText.clear(); InvalidateRect(hwnd, nullptr, FALSE); });
    }
    void later(UINT id, int ms, std::function<void()> fn);
    void cancelTimer(UINT id) {
        if (id==TM_SCRUB_STEP) scrubTimer.cancel();
        if (id == TM_WHEEL) {
            wheelTimer.cancel();
            // A mode change can cancel the next frame outside thumbStop().
            // Never leave a thumbnail glide waiting for a cancelled callback.
            thumbsState.gliding = false;
            thumbsState.velocity = 0;
        }
        KillTimer(hwnd, id);
        timers.erase(id);
    }
    void errorMsg(const std::exception &e) { say(u16(std::string(e.what()).substr(0, 100))); }
    void errorMsg(const std::string &s) { say(u16(s.substr(0, 100))); }

    // ----- window helpers -----
    void layout(int w, int h, std::optional<int> newZ = std::nullopt, std::optional<std::pair<int, int>> anchor = std::nullopt);
    void applySize();
    void moveTo(long long ny, std::optional<int> nx = std::nullopt, bool persist = true, bool defer = false);
    void go(double p, const Stop *v = nullptr, bool remember = true, const std::string &why = "页码", double offset = 0, std::optional<double> center = std::nullopt);
    void turn(int step);
    void finishTurn(int dir);
    void back(bool forward = false, int steps = 1);
    void zoomBy(int delta);
    void fitPage();
    void wheel(int delta, bool ctrl, int sx, int sy);
    void animateWheel();
    void sliderDone();
    void sliderMoveTo(double frac);

    // ----- rendering -----
    std::vector<ViewBand> bandsFor(long long top, int span = 0) const;
    void request(bool low = false, int predictPage = -1, bool moving = false, bool settleSlider = false);
    void renderLoop();
    void previewLoop();
    void bgLoop();
    void runBg(int prio, std::function<void(PdfDoc &)> fn,
               ViewRead read=ViewRead::None, int page=-1);
    void updateViewReads(int first, int last);
    void openWorker(PdfDoc &doc) const;
    void onFrame(std::unique_ptr<FrameMsg> msg);
    void ensureLayers();
    void requestLayer(int page);
    void onLayer(std::unique_ptr<LayerMsg> msg);
    void invalidate() { InvalidateRect(hwnd, nullptr, FALSE); }

    // ----- labels/save/search -----
    void startLabels();
    void startSearchScan();
    void requestBoxes(int page);
    void onSearchDone(std::unique_ptr<SearchDoneMsg> msg);
    void onBoxes(std::unique_ptr<BoxesMsg> msg);
    void chooseHit(int n, bool exact = false);
    void stepHit(int step);
    void landHit();
    void openSearch();
    void finishSearch(SearchExit action);
    void minimizeSearch();
    void cancelSearchJobs();

    // ----- panels -----
    void showPanel(PanelKind k);
    void hidePanel();
    void refreshPanelGeometry();
    void refreshMarks();
    void readingPositionChanged();
    void refreshSearchResultsPanel();
    void refreshNotesPanel(int offset = -1);
    void reloadVisibleNotes();
    void openHistoryPanel();
    void toggleOutlineRow(int idx);
    void outlineLoadDone(std::unique_ptr<OutlineMsg> msg);
    void notePanelAction(int type, int index, int sub = 0);
    void paintPanel(HDC dc);
    void paintThumbs(HDC);
    void filterThumbs(std::wstring);
    void thumbKey(WPARAM);
    void thumbScroll(double);
    void thumbWheel(int delta);
    void thumbTick();
    void thumbStop();
    void thumbResult(CropMsg &);
    void thumbActivate(int);
    void thumbResize(int);
    void thumbRender(int);
    int thumbAt(int,int) const;
    bool panelMouseDown(int mx, int my, bool middle);
    void panelMouseWheel(int delta);

    // ----- toolbar / cards / selection -----
    void showBar(bool pinned);
    void mainMenu(bool pinned = true);
    void bindReaderKeys(EditField &input);
    bool preserveResults = false;
    void scheduleBarHide();
    bool canRevealBar() const;
    void cancelBarReveal();
    void trackBarPointer(int mx, int my, int hit);
    void leaveBarRegion(bool nonclient);
    void shutBar();
    void paintBar(HDC dc);
    void paintFindBar(HDC dc);
    void paintResumeBar(HDC dc);
    LPCWSTR cursorAt(POINT pt);
    LPCWSTR overlayCursor(POINT pt);
    int panelActionAt(POINT pt) const;
    bool zoomEnabled(int i) const { return i == 0 ? z > 40 : i == 1 ? z < 300 : true; }
    bool barEnabled(int id) const {
        return id == 4 ? !readingPath.past.empty() : id == 5 ? !readingPath.future.empty() : true;
    }
    int barHit(int mx, int my);
    int findHit(int mx, int my);
    int resumeHit(int mx, int my);
    void moreMenu();
    void zoomMenu();
    void paintCards(HDC dc);
    void schedulePictures();
    bool cardsMouseDown(int mx, int my);
    void closeCards(bool autoOnly = false);
    void autoNotes();
    void syncInputs();
    void layoutInputs();
    void paintResults(HDC dc);
    void navigateResults(WPARAM key);
    void alignResultToView(bool forward, bool force=false);
    void selectionEdge(int my);
    bool holdSelectionBar() const;
    void invalidateSelectionChange(const decltype(SelectionState::parts) &next);
    void paintSelectionBar(HDC dc);
    bool selectionBarHit(int mx, int my);

    // ----- annotations / undo -----
    void toggleInk(bool on, bool feedback = true);
    void addSelectionNote();
    void deleteNote(const Note &n);
    void toggleStar(Note note);
    void undoNote();
    NoteStore store() const { return NoteStore(profile, key, count); }
    void invalidateNotes() {
        ++noteGeneration; pageNotes.clear(); notePending.clear();
        ensureLayers();
        syncNoteCount();
        reloadVisibleNotes();
        layoutInputs();
        invalidate();
    }
    void syncNoteCount();
    void bookmarkHere();
    RECT boxRect(int page, const std::array<double,4> &b) const;
    int underlineThickness(const RECT &r) const;
    const PageNote *noteAt(POINT pt, std::vector<std::string> *order=nullptr) const;
    void openNotePreview(std::string id, int x, int y, bool autoCard, std::vector<std::string> hits={});
    void openUrl(const std::string &url);
    void beginArea();
    void searchSelection();
    const PdfImageBox *illustrationAt(int p, double u, double v, bool direct) const;
    void openIllustration(int p, PdfImageBox box);
    void contextMenu(int mx, int my);
    void copySelection(bool save);
    void copyText(const std::string &text,const wchar_t *success) {
        say(clipboard_set_text(hwnd,u16(text)) ? success : L"复制失败，请重试");
    }
    void startExport(const std::string &ext);
    void editNoteDraft(const Note &n, bool isNew, const SelectionState &sel);
    void notesMoreMenu(const Note &n, int sx, int sy);

    // ----- painting / events -----
    void paint(HDC dc);
    void paintPage(HDC dc);
    void paintScrollbar(HDC dc);
    void paintOverlay(HDC dc);
    void paintTip(HDC dc);
    void mouseDown(int mx, int my, bool middle, WPARAM w);
    void mouseMove(int mx, int my);
    void mouseUp(int mx, int my, bool leftRelease = false);
    void mouseWheel(int delta, int sx, int sy, WPARAM w);
    void keyDown(WPARAM w, bool repeat=false);
    void onTimer(UINT_PTR id);
    void onSize(int w, int h);
    void onClose();
    bool ensureClosed();
    bool save();
    void computeBarLayout(HDC dc);
    void computeFindLayout(HDC dc);
    void drawIcon(HDC dc, int kind, RECT r, COLORREF c);
    void keyDownInPanel(WPARAM w);
    void mouseDblClick(int mx, int my);
    void trim();
    void restoreAfterMinimize();
    void setFull(bool on);
    void toggleFull();

    // ----- init/run -----
    void setup();
    void startThreads();
    void stopThreads();
    void runMessageLoop();
    void applyInitialVisit();
};

// Methods are implemented in reader_core.cpp / reader_ui.cpp (included below).
#include "preview.inc"
#include "reader_core.inc"
#include "thumbnails.inc"
#include "reader_ui.inc"
#include "reader_notes.inc"
