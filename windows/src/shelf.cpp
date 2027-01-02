#include "shelf.h"
#include "pdf.h"
#include "data.h"
#include "notes.h"
#include "img.h"
#include "util.h"
#include "ui.h"
#include "instance.h"
#include "maintenance.h"
#include <shlobj.h>
#include <shellapi.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <cmath>
#include <thread>
#include <condition_variable>
#include <cstdio>
#include <set>

static const UINT WM_APP_INFO = WM_APP + 1;
static const UINT WM_APP_UPGRADE = WM_APP + 2;
static const UINT WM_APP_LINKS = WM_APP + 3;
static const UINT_PTR TM_OPEN = 9001, TM_STARTUP = 9002, TM_REFRESH = 9003;
static const int ID_SEARCH = 101, ID_MAXIMIZED = 102, ID_EYE = 103, ID_SHORTCUT = 303;
static constexpr wchar_t MAXIMIZED_LABEL[] = L"以最大化窗口打开";

struct ShelfInfoResult {
    int seq = 0;
    bool ok = false;
    BookIdentity info;
    std::string error;
};

static fs::path assets_path() { return to_path(exe_dir()) / L"assets"; }
static fs::path asset_file(const wchar_t *name) {
    fs::path a = assets_path() / name;
    if (file_exists(a)) return a;
    fs::path b = to_path(exe_dir()) / name;
    return file_exists(b) ? b : a;
}
static std::wstring shortcut_reader_args(const fs::path &p) { return L"--pdf \"" + p.wstring() + L"\""; }
// A null result is unrelated. An empty path is the shelf's own shortcut.
static std::optional<fs::path> shortcut_book(const std::wstring &args) {
    if (trim_text(to_utf8(args)).empty()) return fs::path{};
    int n = 0;
    LPWSTR *a = CommandLineToArgvW((L"reader " + args).c_str(), &n);
    fs::path book;
    if (a && n == 3 && std::wstring(a[1]) == L"--pdf") book = a[2];
    if (a) LocalFree(a);
    if (book.is_absolute()) return book;
    return std::nullopt;
}
static bool read_desktop_link(const fs::path &lnk, std::optional<fs::path> &book) {
    std::wstring target, args, wd, icon; int idx = 0;
    if (!read_shortcut(lnk, target, args, wd, icon, idx)) return false;
    auto canon = [](const fs::path &p) {
        std::error_code ec;
        fs::path c = fs::weakly_canonical(p, ec);
        return lower_wide((ec ? p : c).lexically_normal().native());
    };
    static const fs::path exe = to_path(exe_path());
    static const std::wstring canonical = canon(exe);
    if (to_path(target) == exe || (!target.empty() && canon(to_path(target)) == canonical))
        book = shortcut_book(args);
    else book.reset();
    return true;
}
static bool same_shortcut_book(const fs::path &a, const fs::path &b) {
    if (a.empty() || b.empty()) return a.empty() && b.empty();
    if (normcase_path(a) == normcase_path(b)) return true;
    auto ma = read_meta(a);
    if (!ma) return false;
    auto mb = read_meta(b);
    return mb && ma->key == mb->key;
}
// Publication checks and deletion deliberately bypass the display cache.
static bool shortcut_matches(const fs::path &lnk, const std::wstring &expectArgs) {
    std::optional<fs::path> book, expected = shortcut_book(expectArgs);
    return expected && read_desktop_link(lnk, book) && book && same_shortcut_book(*book, *expected);
}

struct DesktopLinks {
    struct Entry { Stamp stamp; std::optional<fs::path> book; };
    using Index = std::map<fs::path, Entry>;
    std::shared_ptr<const Index> entries = std::make_shared<Index>();
    std::optional<fs::path> find(const fs::path &d, const fs::path &wanted, const std::function<bool()> &cancelled = {}) {
        // Keep only this window's last scan. No watchers, timers, persistent
        // index, or saved arguments from unrelated applications.
        auto fresh = std::make_shared<Index>();
        std::map<fs::path, bool> matches;
        std::optional<fs::path> found;
        for (auto &f : list_dir(d)) {
            if (cancelled && cancelled()) return std::nullopt;
            if (lower_wide(f.extension().wstring()) != L".lnk") continue;
            DWORD attr = GetFileAttributesW(f.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES || (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) continue;
            Stamp st = file_stamp(f);
            auto it = entries->find(f);
            std::optional<fs::path> book;
            bool known = it != entries->end() && st.changed && st == it->second.stamp &&
                         st.dev == it->second.stamp.dev && st.changed == it->second.stamp.changed;
            if (known) book = it->second.book;
            else if (!read_desktop_link(f, book)) continue;
            if (st.changed && fresh->size() < 1024) fresh->emplace(f, Entry{st, book});
            if (!book || found) continue;
            auto [match, first] = matches.try_emplace(*book, false);
            if (first) match->second = same_shortcut_book(*book, wanted);
            if (match->second && (!known || shortcut_matches(f, wanted.empty() ? L"" : shortcut_reader_args(wanted)))) found = f;
        }
        entries = std::move(fresh);
        return found;
    }
};

struct LinkScan {
    int seq;
    DesktopLinks links;
    std::optional<fs::path> match;
};
struct DesktopLink { fs::path path; bool created; };
static std::wstring link_text(std::wstring s, size_t limit) {
    if (s.size() > limit) {
        s.resize(limit);
        if (!s.empty() && IS_HIGH_SURROGATE(s.back())) s.pop_back();
    }
    return s;
}
static DesktopLink create_shortcut(DesktopLinks &links, const fs::path &pdf, const fs::path &iconOverride = {}) {
    const bool shelfLink = pdf.empty();
    if (!shelfLink && lower_wide(pdf.extension().wstring()) != L".pdf") throw std::runtime_error("请选择 PDF 文件。");
    const fs::path d = desktop_dir(true);
    const std::wstring args = shelfLink ? L"" : shortcut_reader_args(pdf);
    const std::wstring title = shelfLink ? L"PDF 书架" : pdf.stem().wstring();
    const fs::path icon = shelfLink ? asset_file(L"pdf-shelf.ico") :
        (iconOverride.empty() ? asset_file(L"pdf-reader.ico") : iconOverride);
    auto reuse = [](const fs::path &path) -> DesktopLink {
        shell_notify_update(path);
        return {path, false};
    };
    if (auto existing = links.find(d, pdf)) return reuse(*existing);
    if (!file_exists(to_path(exe_path())) || !file_exists(icon) || (!shelfLink && !file_exists(pdf)))
        throw std::runtime_error("文件或阅读器已移动，请重新选择。");

    // Keep the temporary and final names on the same volume. The Shell path
    // notification accepts at most MAX_PATH characters including the terminator.
    struct Pending {
        fs::path path;
        bool owned = false;
        ~Pending() { if (owned) remove_file(path); }
    } tmp{d / to_wide("~ph" + random_hex(6) + ".lnk")};
    if (tmp.path.native().size() >= MAX_PATH) throw std::runtime_error("桌面文件夹路径过长，请缩短后重试。");
    std::wstring desc = shelfLink ? L"选择并阅读 PDF" : L"PDF 阅读 · " + link_text(title, 80);
    if (!write_shortcut(tmp.path, to_path(exe_path()).wstring(), args, exe_dir(), icon.wstring(), desc))
        throw std::runtime_error("无法在当前桌面写入快捷方式。");
    tmp.owned = true;
    if (!shortcut_matches(tmp.path, args)) throw std::runtime_error("快捷方式目标校验失败，请检查路径长度。");
    for (int n = 1; n < 10000; ++n) {
        std::wstring tail = shelfLink ? L"" : L"（PDF 阅读）";
        if (n > 1) tail += L" (" + std::to_wstring(n) + L")";
        tail += L".lnk";
        size_t used = (d / tail).native().size() + 1;
        if (used >= MAX_PATH) throw std::runtime_error("桌面文件夹路径过长，请缩短后重试。");
        auto name = link_text(title, std::min<size_t>(160, MAX_PATH - used));
        if (name.empty()) throw std::runtime_error("桌面文件夹路径过长，请缩短后重试。");
        fs::path dest = d / (name + tail);
        if (MoveFileExW(tmp.path.c_str(), dest.c_str(), 0)) {
            tmp.owned = false;
            shell_notify_created(dest);
            return {dest, true};
        }
        DWORD error = GetLastError();
        if (file_exists(dest)) {
            if (!is_reparse(dest) && shortcut_matches(dest, args)) return reuse(dest);
            continue;
        }
        if (!dir_exists(dest) && error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS)
            throw std::runtime_error("无法保存桌面快捷方式。“" + utf8(dest.filename()) + "” " + win_error_text(error));
    }
    throw std::runtime_error("同名快捷方式过多。");
}

struct ShelfWindow {
    HWND hwnd = nullptr;
    BackBuffer bb;
    int W = 1000, H = 680;
    std::string instanceTag;
    std::vector<fs::path> books, grouped, visible;
    std::map<fs::path, std::wstring> keyOfPath;
    std::map<std::wstring, std::vector<fs::path>> pathsByKey;
    std::map<fs::path, std::pair<int, int>> positions;
    std::map<std::wstring, RecentInfo> recents;
    std::map<std::wstring, fs::path> preferred;
    fs::path latest;
    std::optional<fs::path> selected;
    std::optional<BookIdentity> info;
    std::string infoError;
    std::atomic<int> infoSeq{0};
    int createWhenReady = -1;
    bool checkingLinks = false;
    int scrollTop = 0, scrollDelta = 0;
    std::wstring term;
    EditField search;
    bool suppressSearch = false;
    std::string statusText;
    std::wstring status_w;
    std::map<std::wstring, Img> coverThumbs;
    std::set<std::wstring> coverTried;
    DesktopLinks links;
    bool linkExists = false;
    fs::path linkPath, relocating;
    Stamp linkStamp;
    std::string linkHash;
    std::mutex infoMutex;
    std::condition_variable infoWake;
    std::function<void()> pendingInfo;
    bool stopping = false;
    std::thread infoWorker, relocateWorker, repairWorker;
    ~ShelfWindow() {
        ++infoSeq;
        { std::lock_guard lock(infoMutex); stopping = true; pendingInfo = {}; }
        infoWake.notify_one();
        for (auto *worker : {&infoWorker, &relocateWorker, &repairWorker})
            if (worker->joinable()) worker->join();
        search.destroy();
        locations().save();
    }
    bool launching = false;
    fs::path pendingBook;
    Child launchChild;
    std::string ticket;
    ULONGLONG launchStart = 0;
    bool repairing = false;
    std::string startupNoteU8;
    bool draggingScroll = false;
    int dragOffset = 0;
    int hoverRow = -1;
    RECT paintedMain{}, paintedLink{}, paintedLocations{};
    bool tracking = false;
    HWND eyeBox = nullptr;
    bool eye = read_preferences("").eyeCare;
    COLORREF panelColor() const { return eye ? RGB(223,239,219) : C_PAPER; }
    COLORREF detailColor() const { return eye ? RGB(235,246,229) : RGB(255,255,255); }
    HWND maximizeBox = nullptr;
    bool openMaximized = false;

    void layoutMaximizeBox() {
        if (!maximizeBox) return;
        RECT button = mainBtnRect();
        HDC dc = GetDC(hwnd);
        int width = text_width(dc, ui_font(13), MAXIMIZED_LABEL) + uipx(24);
        ReleaseDC(hwnd, dc);
        MoveWindow(maximizeBox, (button.left + button.right - width) / 2,
                   button.bottom + uipx(7), width, uipx(26), TRUE);
    }
    void syncMaximizeBox() {
        openMaximized = info && read_preferences(info->key).openMaximized;
        SendMessageW(maximizeBox, BM_SETCHECK, openMaximized ? BST_CHECKED : BST_UNCHECKED, 0);
        if (!info && GetFocus() == maximizeBox) SetFocus(hwnd);
        EnableWindow(maximizeBox, info.has_value());
        ShowWindow(maximizeBox, info ? SW_SHOWNA : SW_HIDE);
    }
    void setMaximized(const std::string &key, const Stamp &stamp, bool enabled) {
        if (!selected || !file_stamp(*selected).same_revision(stamp)) {
            if (selected) select(*selected);
            updateStatus("文件已变化，请重新选择。");
            return;
        }
        try {
            write_open_maximized(key, enabled);
            if (info && info->key == key) {
                openMaximized = enabled;
                SendMessageW(maximizeBox, BM_SETCHECK, enabled ? BST_CHECKED : BST_UNCHECKED, 0);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } catch (const std::exception &e) {
            msg_error(hwnd, L"未能保存本书的打开方式。\n" + u16(e.what()));
        }
    }

    // logical layout helpers (device pixels)
    int LW() const { return uipx(290); }
    int RowH() const { return uipx(66); }
    int DetailH() const { return uipx(245); }
    int ListTop() const { return uipx(146); }
    int ListBottom() const { return H - uipx(54); }
    RECT addBtnRect() const { return {LW() - uipx(20) - uipx(110), uipx(15), LW() - uipx(20), uipx(57)}; }
    RECT searchRect() const { return {uipx(21), uipx(98), LW() - uipx(21), uipx(134)}; }
    RECT listRect() const { return {uipx(0), ListTop(), LW(), ListBottom()}; }
    RECT detailRect() const { return {LW() + 1, H - DetailH(), W, H}; }
    RECT artRect() const { return {LW() + 1, 0, W, H - DetailH()}; }
    RECT manageRect() const { return {LW() - uipx(136), H - uipx(52), LW() - uipx(16), H - uipx(10)}; }
    RECT removeRect() const { return {uipx(16), H - uipx(52), uipx(126), H - uipx(10)}; }



    void layoutSearch() {
        if (!search.hwnd) return;
        RECT s = searchRect();
        int x = s.left + uipx(34), y = s.top + uipx(6), h = s.bottom - s.top - uipx(12);
        int right = s.right - uipx(8);
        if (!term.empty()) right -= uipx(42);
        search.place(x, y, std::max(10, right - x), h);
        search.updateVisibility();
        InvalidateRect(search.hwnd, nullptr, TRUE);
    }
    void updateStatus(const std::string &s) { status_w = u16(s); InvalidateRect(hwnd, nullptr, FALSE); }

    void load_initial() {
        startupNoteU8.clear();
        std::string note;
        books = load_books(&note);
        startupNoteU8 = note;
        regroup();
        auto returned = to_path(get_env_u8(L"PDFSHELF_RETURN"));
        SetEnvironmentVariableW(L"PDFSHELF_RETURN", nullptr);
        if (!keyOfPath.count(returned)) { rows(); invalidate(); return; }
        preferred[keyOfPath[returned]] = returned;
        regroup();
        int offset = 0;
        double top = 0;
        fs::path anchor;
        try {
            auto j = J::parse(read_text(return_path()));
            if (to_path(j.at("path").str()) == returned) {
                term = u16(j.at("term").str());
                top = std::clamp(j.at("top").num(), 0.0, 1.0);
                anchor = to_path(j.at("anchor").str());
                offset = std::clamp((int)j.at("offset").integer(), 0, RowH() - 1);
            }
        } catch (...) {}
        suppressSearch = true; search.setText(term); suppressSearch = false;
        selected = returned;
        rows();
        if (selected != returned) {
            suppressSearch = true; search.setText(L""); suppressSearch = false; term.clear();
        }
        select(returned);
        auto it = std::find(visible.begin(), visible.end(), anchor);
        scrollTop = it == visible.end() ? (int)(top * visible.size() * RowH()) : (int)(it - visible.begin()) * RowH() + offset;
        rows();
    }

    void regroup() {
        grouped.clear(); keyOfPath.clear(); pathsByKey.clear(); positions.clear(); recents.clear(); latest.clear();
        for (auto &path : books) {
            auto meta = meta_for(path, false, true);
            std::wstring key = meta ? to_wide(meta->key) : (L"path:" + lower_wide(path.native()));
            keyOfPath[path] = key;
            pathsByKey[key].push_back(path);
            if (meta && !recents.count(key)) recents[key] = recent_info(meta->key, meta->count);
        }
        double lastTs = 0;
        // Preserve insertion order when a placeholder is replaced by its content ID.
        std::set<std::wstring> emitted;
        for (auto &item : books) {
            const auto &groupKey = keyOfPath.at(item);
            if (!emitted.insert(groupKey).second) continue;
            const auto &kv = *pathsByKey.find(groupKey);
            const std::wstring &key = kv.first;
            const auto &paths = kv.second;
            RecentInfo ri;
            if (recents.count(key)) ri = recents[key];
            fs::path chosen;
            auto pit = preferred.find(key);
            if (pit != preferred.end() && std::find(paths.begin(), paths.end(), pit->second) != paths.end()) chosen = pit->second;
            else if (ri.active && std::find(paths.begin(), paths.end(), ri.active.value()) != paths.end()) chosen = ri.active.value();
            else chosen = paths[0];
            for (auto &p : paths) positions[p] = {ri.page, ri.folio};
            grouped.push_back(chosen);
            if (ri.ts > lastTs) { lastTs = ri.ts; latest = chosen; }
        }
        if (!latest.empty()) {
            auto it = std::find(grouped.begin(), grouped.end(), latest);
            if (it != grouped.end()) { grouped.erase(it); grouped.insert(grouped.begin(), latest); }
        }
    }

    void rows() {
        auto tl=split_terms(term);
        visible.clear();
        for (auto &p : grouped) {
            if (tl.empty()) { visible.push_back(p); continue; }
            bool match = false;
            for (auto &q : pathsByKey[keyOfPath[p]]) {
                if (contains_terms(lower_wide(q.stem().wstring()),tl)) { match = true; break; }
            }
            if (match) visible.push_back(p);
        }
        int maxTop = std::max(0, (int)visible.size() * RowH() - (ListBottom() - ListTop()));
        if (scrollTop > maxTop) scrollTop = maxTop;
        if (scrollTop < 0) scrollTop = 0;
        if (!selected || std::find(visible.begin(), visible.end(), *selected) == visible.end()) {
            if (!visible.empty()) select(visible[0]);
            else { ++infoSeq; checkingLinks = false; selected.reset(); info.reset(); syncMaximizeBox(); linkExists = false; infoError.clear(); }
        }
        layoutSearch();
    }
    void ensureVisible() {
        if (!selected) return;
        auto it = std::find(visible.begin(), visible.end(), *selected);
        if (it == visible.end()) return;
        int i = (int)(it - visible.begin());
        int top = i * RowH(), bottom = top + RowH();
        int viewH = ListBottom() - ListTop();
        if (top < scrollTop) scrollTop = top;
        else if (bottom > scrollTop + viewH) scrollTop = bottom - viewH;
        int maxTop = std::max(0, (int)visible.size() * RowH() - viewH);
        scrollTop = std::max(0, std::min(scrollTop, maxTop));
    }
    std::pair<fs::path, int> viewport() {
        if (visible.empty()) return {{}, 0};
        int rh = RowH();
        int i = std::max(0, scrollTop / rh);
        if (i >= (int)visible.size()) i = (int)visible.size() - 1;
        return {visible[i], scrollTop % rh};
    }
    bool isUnderDesktop(const fs::path &dir) const {
        fs::path d = desktop_dir();
        std::wstring a = lower_wide(dir.lexically_normal().native()), b = lower_wide(d.lexically_normal().native());
        if (a.size() < b.size()) return false;
        if (a.compare(0, b.size(), b) != 0) return false;
        return a.size() == b.size() || a[b.size()] == L'\\';
    }
    std::wstring directory_label(const fs::path &path) {
        bool another = false;
        for (auto &q : visible) if (q != path && q.stem() == path.stem()) { another = true; break; }
        if (!another) return L"未读";
        if (isUnderDesktop(path.parent_path())) {
            fs::path rel = path.parent_path().lexically_relative(desktop_dir());
            std::wstring s = L"桌面";
            for (auto part : rel) { if (part == L".") continue; s += L"  /  " + part.wstring(); }
            return s;
        }
        return path.parent_path().wstring();
    }
    Img *thumb_for(const std::wstring &key) {
        auto it = coverThumbs.find(key);
        if (it != coverThumbs.end()) return &it->second;
        if (key.rfind(L"path:", 0) == 0) return nullptr;
        if (coverTried.count(key)) return nullptr;
        std::string skey = to_utf8(key);
        std::string jpg;
        if (!read_file(cover_path(skey), jpg)) return nullptr;
        coverTried.insert(key);
        Img im;
        if (!wic_decode_first(jpg, im)) return nullptr;
        Img th = img_thumbnail(im, uipx(34), uipx(47));
        auto res = coverThumbs.emplace(key, std::move(th));
        return &res.first->second;
    }

    void start_info() {
        if (!selected) return;
        int seq = ++infoSeq;
        checkingLinks = true;
        fs::path p = *selected;
        HWND h = hwnd;
        bool strict = read_settings().verifyBytes;
        if (!infoWorker.joinable()) infoWorker = std::thread([this]() {
            bool first=true;
            for (;;) {
                std::unique_lock lock(infoMutex);
                infoWake.wait(lock, [this] { return stopping || pendingInfo; });
                if (stopping) return;
                auto job = std::move(pendingInfo);
                pendingInfo = {};
                lock.unlock();
                job();
                if (first) { first=false; trim_cache(""); }
            }
        });
        std::lock_guard lock(infoMutex);
        pendingInfo = [this, h, seq, p, strict, snapshot = links]() {
            auto stale = [this, seq]() { return seq != infoSeq.load(); };
            auto result = std::make_unique<ShelfInfoResult>();
            result->seq = seq;
            try { result->info = inspect_pdf(p, strict, true); result->ok = true; }
            catch (const std::exception &e) { result->error = e.what(); }
            // Allow reading as soon as the cover is ready. Shell objects stay
            // on the existing COM-initialized worker, only plain data crosses.
            bool ok = result->ok;
            if (stale() || !PostMessageW(h, WM_APP_INFO, 0, (LPARAM)result.get())) return;
            result.release();
            if (!ok || stale()) return;
            auto scan = std::make_unique<LinkScan>(LinkScan{seq, snapshot, {}});
            try {
                wic_init_thread();
                scan->match = scan->links.find(desktop_dir(true), p, stale);
            } catch (...) { /* A desktop lookup must never prevent reading. */ }
            if (!stale() && PostMessageW(h, WM_APP_LINKS, 0, (LPARAM)scan.get())) scan.release();
        };
        infoWake.notify_one();
    }
    void select(const fs::path &path) {
        selected = path;
        info.reset();
        syncMaximizeBox();
        infoError.clear();
        linkExists = false;
        if (statusText == "正在打开阅读器…") statusText.clear();
        status_w.clear();
        start_info();
        rows();
        ensureVisible();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void remember_link(const fs::path &path) {
        linkExists = false;
        try {
            linkPath = path; linkStamp = file_stamp(linkPath); linkHash = sha256_file(linkPath);
            linkExists = true;
        } catch (...) {}
    }
    void refresh_link_and_text() {
        linkExists = false;
        if (!selected) return;
        if (auto ex = links.find(desktop_dir(), *selected)) remember_link(*ex);
    }
    bool update_books(std::vector<fs::path> newBooks) {
        try { save_books(newBooks); }
        catch (const std::exception &e) { msg_warn(hwnd, L"本次书架变化未能保存。\n" + u16(e.what())); return false; }
        books = std::move(newBooks);
        regroup(); rows(); return true;
    }
    void browse() {
        fs::path initial = (selected && dir_exists(selected->parent_path())) ? selected->parent_path() : desktop_dir();
        auto files = dlg_open_files(hwnd, L"PDF 文档\0*.pdf\0\0", initial, true, L"选择一本或多本 PDF");
        if (files.empty()) return;
        std::vector<fs::path> chosen;
        for (auto &f : files) if (f.extension() == L".pdf" || f.extension() == L".PDF") if (file_exists(f)) chosen.push_back(f);
        if (chosen.empty()) { msg_info(hwnd, L"请选择本机上的 PDF 文件。"); return; }
        add_files(chosen);
    }
    void add_files(const std::vector<fs::path> &files) {
        std::vector<fs::path> chosen;
        for (auto &f : files) {
            if (lower_wide(f.extension().wstring()) == L".pdf" && file_exists(f)) {
                if (std::find(chosen.begin(), chosen.end(), f) == chosen.end()) chosen.push_back(f);
            }
        }
        if (chosen.empty()) { msg_info(hwnd, L"请选择本机上的 PDF 文件。"); return; }
        std::vector<fs::path> nb;
        for (auto &f : chosen) if (std::find(books.begin(), books.end(), f) == books.end()) nb.push_back(f);
        for (auto &b : books) nb.push_back(b);
        if (!update_books(nb)) return;
        suppressSearch = true;
        search.setText(L"");
        suppressSearch = false;
        term.clear();
        scrollTop = 0;
        rows();
        choose_copy(chosen[0]);
    }
    void choose_copy(const fs::path &path) {
        auto it = keyOfPath.find(path);
        if (it == keyOfPath.end()) return;
        preferred[it->second] = path;
        regroup(); rows(); select(path);
        updateStatus("本次使用的副本   " + utf8(path));
    }
    void add_dropped(HDROP drop) {
        UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        std::vector<fs::path> files;
        for (UINT i = 0; i < n; ++i) {
            UINT len = DragQueryFileW(drop, i, nullptr, 0);
            std::wstring s(len + 1, L'\0');
            DragQueryFileW(drop, i, &s[0], len + 1);
            s.resize(len);
            files.emplace_back(s);
        }
        DragFinish(drop);
        add_files(files);
    }
    void forget() {
        if (!selected) return;
        fs::path removed = *selected;
        std::string msg = "移除《" + utf8(removed.stem()) + "》？\n" + utf8(removed) + "\n原文件、阅读进度和桌面快捷方式都会保留。";
        if (!msg_yesno(hwnd, u16(msg), L"从书架移除")) return;
        int index = 0;
        auto vit = std::find(visible.begin(), visible.end(), removed);
        if (vit != visible.end()) index = (int)(vit - visible.begin());
        auto anchor = viewport();
        std::vector<fs::path> nb;
        for (auto &b : books) if (b != removed) nb.push_back(b);
        if (!update_books(nb)) return;
        rows();
        if (!visible.empty()) select(visible[std::min(index, (int)visible.size() - 1)]);
        if (anchor.first == removed && !visible.empty()) anchor.first = *selected;
        if (!anchor.first.empty()) {
            auto it = std::find(visible.begin(), visible.end(), anchor.first);
            if (it != visible.end()) scrollTop = (int)(it - visible.begin()) * RowH() + anchor.second;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void open_selected() {
        if (!selected) return;
        if (launching && pendingBook == *selected) return;
        if (!file_exists(*selected)) { relocate(); return; }
        fs::path path = *selected;
        try {
            auto vp = viewport();
            auto [first, offset] = vp;
            double top = visible.empty() ? 0 : (double)scrollTop / ((double)RowH() * visible.size());
            write_return_context(path, u8(term), top, first, offset);
            auto meta = read_meta(path);
            if (meta && !read_settings().verifyBytes && activate_instance(instance_tag(profile_dir(), meta->key), true)) {
                DestroyWindow(hwnd);
                return;
            }
            std::string tk = random_hex(16);
            ticket = tk;
            auto exe = to_path(exe_path());
            std::wstring cmd = L"\"" + exe.wstring() + L"\" --pdf \"" + path.wstring() + L"\"";
            launchChild = launch_child(exe, cmd, exe.parent_path(), {{L"PDFSHELF_REQUEST", to_wide(tk)}});
            if (!launchChild.valid()) throw std::runtime_error("无法启动阅读器");
            launching = true;
            pendingBook = path;
            launchStart = GetTickCount64();
            statusText = "正在打开阅读器…";
            updateStatus(statusText);
            SetTimer(hwnd, TM_OPEN, 160, nullptr);
        } catch (const std::exception &e) {
            msg_error(hwnd, u16(e.what()));
        }
    }
    void poll_open() {
        if (!launching) { KillTimer(hwnd, TM_OPEN); return; }
        std::string p = utf8(profile_dir() / to_wide("ready-" + ticket));
        std::string content;
        bool opened = false;
        if (read_file(to_path(p), content)) {
            opened = trim_text(content) == std::to_string(launchChild.pid);
        }
        if (opened) {
            remove_file(to_path(p));
            launching = false;
            KillTimer(hwnd, TM_OPEN);
            if (selected && pendingBook == *selected) { DestroyWindow(hwnd); return; }
            statusText.clear(); updateStatus("");
            return;
        }
        DWORD w = launchChild.wait(0);
        ULONGLONG elapsed = GetTickCount64() - launchStart;
        if (w == WAIT_OBJECT_0 || elapsed > 65000) {
            launching = false;
            KillTimer(hwnd, TM_OPEN);
            if (selected && pendingBook == *selected) { statusText = "未确认打开，请检查阅读器窗口或重试"; updateStatus(statusText); }
            return;
        }
        if (elapsed >= 5000 && elapsed < 5300 && selected && pendingBook == *selected) updateStatus("文件仍在加载，可先打开其他书籍");
    }
    void relocate() {
        if (!selected) return;
        fs::path old = *selected;
        std::wstring title = L"重新定位 " + old.filename().wstring();
        auto files = dlg_open_files(hwnd, L"PDF 文档\0*.pdf\0\0", old.parent_path(), false, title.c_str());
        if (files.empty()) return;
        fs::path nw = files[0];
        if (!file_exists(nw) || lower_wide(nw.extension().wstring()) != L".pdf") return;
        updateStatus("正在核验文件…");
        HWND h = hwnd; fs::path oldp = old, newp = nw;
        if (relocateWorker.joinable()) relocateWorker.join();
        relocating = old;
        relocateWorker = std::thread([h, oldp, newp]() {
            std::string result; bool ok = false; BookIdentity bi;
            try { bi = inspect_pdf(newp, false, true); ok = true; } catch (...) {}
            // compare identity with old cached key
            std::string known;
            auto meta = read_meta(oldp);
            if (meta) known = meta->key;
            else { auto rec = locations().get(oldp); if (rec) known = rec->key; }
            if (!ok) { PostMessageW(h, WM_APP + 5, 0, (LPARAM)new std::string("未能校验所选 PDF，原条目已保留。")); return; }
            if (known.empty() || known != bi.key) {
                PostMessageW(h, WM_APP + 6, 0, (LPARAM)new std::string(utf8(newp)));
                return;
            }
            PostMessageW(h, WM_APP + 7, 0, (LPARAM)new std::string(utf8(newp)));
        });
    }
    void handle_relocate_same(const std::string &newp) {
        if (file_exists(relocating) || std::find(books.begin(), books.end(), relocating) == books.end()) return;
        fs::path old = relocating, nw = to_path(newp);
        std::vector<fs::path> nb;
        std::set<std::wstring> seen;
        for (auto &p : books) {
            fs::path q = (p == old) ? nw : p;
            if (seen.insert(lower_wide(q.native())).second) nb.push_back(q);
        }
        if (!update_books(nb)) return;
        suppressSearch = true; search.setText(L""); suppressSearch = false; term.clear(); rows();
        choose_copy(nw);
    }
    void toggle_link() {
        if (!selected || !info || checkingLinks) return;
        try {
            if (linkExists) {
                if (!msg_yesno(hwnd, L"仅将此书的桌面入口移到回收站？")) return;
                std::wstring target, args, wd, icon; int idx = 0;
                std::wstring expect = shortcut_reader_args(*selected);
                if (!is_reparse(linkPath) && file_stamp(linkPath) == linkStamp && sha256_file(linkPath) == linkHash && shortcut_matches(linkPath, expect)) {
                    if (recycle_file(linkPath)) statusText = "快捷方式已移到回收站，PDF 和阅读进度已保留。";
                    else statusText = "桌面快捷方式已变化，已刷新状态，未删除。";
                } else statusText = "桌面快捷方式已变化，已刷新状态，未删除。";
                refresh_link_and_text();
            } else {
                fs::path iconOverride;
                if (!info->cover.empty()) {
                    std::string ico = img_make_ico(info->cover);
                    if (!ico.empty()) {
                        std::string h = sha256_hex(ico);
                        ensure_dir(icons_dir());
                        fs::path ip = icons_dir() / to_wide(info->key + "-" + h.substr(0, 20) + ".ico");
                        if (!file_exists(ip)) atomic_write(ip, ico);
                        iconOverride = ip;
                    }
                }
                Stamp current = file_stamp(*selected);
                if (current != info->stamp || current.dev != info->stamp.dev || current.changed != info->stamp.changed) {
                    select(*selected);
                    updateStatus("文件已变化，请重新选择。");
                    return;
                }
                auto result = create_shortcut(links, *selected, iconOverride);
                remember_link(result.path);
                statusText = (result.created ? "已创建 · " : "桌面已有 · ") + utf8(result.path.stem());
            }
        } catch (const std::exception &e) {
            statusText = linkExists ? "未能删除桌面快捷方式。" : "未能创建桌面快捷方式。";
            msg_error(hwnd, (linkExists ? std::wstring(L"删除失败，请检查桌面权限和文件路径。\n") : std::wstring(L"创建失败，请检查桌面权限和文件路径。\n")) + u16(e.what()));
        }
        updateStatus(statusText);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    // The context command is never a delete operation, even if loading the
    // cover finishes while the popup is open. Keep the original action.
    void shortcut_command(bool locate) {
        if (!selected) return;
        if (!info || checkingLinks) {
            if (infoError.empty() && !locate) {
                createWhenReady = infoSeq;
                updateStatus("正在检查桌面，完成后将为此书创建入口…");
            } else updateStatus("请等待书籍读取完成后重试。");
            return;
        }
        if (locate) refresh_link_and_text();
        if (linkExists) {
            shell_notify_update(linkPath);
            if (locate) {
                reveal_in_explorer(linkPath);
                updateStatus("桌面入口 · " + utf8(linkPath.stem()));
            } else updateStatus("桌面已有此书，右键可定位快捷方式。");
        } else if (locate) updateStatus("桌面快捷方式已移动或删除，可重新创建。");
        else toggle_link();
    }
    void show_locations_popup(fs::path path, int sx, int sy, bool context = false) {
        if (path.empty()) return;
        bool missing = !file_exists(path);
        if (selected != path) select(path);
        std::vector<MenuItem> items;
        if (missing) { items.push_back({100, L"重新定位 PDF…"}); items.push_back({0, L"", false, false, true}); }
        // A pending cover can finish during TrackPopupMenu and regroup the list.
        // Keep the target and copy choices stable throughout the menu.
        std::vector<fs::path> paths;
        auto kit = keyOfPath.find(path);
        if (kit != keyOfPath.end() && pathsByKey[kit->second].size() > 1) {
            paths = pathsByKey[kit->second];
            int n = 0;
            for (auto &other : paths) {
                MenuItem mi; mi.id = 200 + n++; mi.checked = other == path;
                mi.label = (other == path ? L"✓ " : L"　 ") + other.wstring();
                items.push_back(mi);
            }
            items.push_back({0, L"", false, false, true});
        }
        items.push_back({300, L"打开文件所在位置"});
        items.push_back({0, L"", false, false, true});
        items.push_back({301, L"复制文件路径\tCtrl+C"});
        items.push_back({302, L"复制文件夹路径"});
        std::optional<Meta> target;
        bool checked = false;
        bool locate = linkExists;
        if (context && !missing) {
            if (info) target = Meta{info->stamp, info->key, info->count};
            else if (!read_settings().verifyBytes) target = read_meta(path);
            checked = target && read_preferences(target->key).openMaximized;
            items.push_back({0, L"", false, false, true});
            items.push_back({ID_MAXIMIZED, MAXIMIZED_LABEL, checked, !target});
            items.push_back({ID_SHORTCUT, locate ? L"定位桌面快捷方式" : L"创建桌面快捷方式"});
        }
        int cmd = popup_menu(hwnd, sx, sy, items);
        if (cmd == ID_MAXIMIZED && target && selected == path)
            setMaximized(target->key, target->stamp, !checked);
        else if (cmd == ID_SHORTCUT && selected == path) shortcut_command(locate);
        else if (cmd == 100) relocate();
        else if (cmd >= 200 && cmd < 300) {
            int n = cmd - 200;
            if (n >= 0 && n < (int)paths.size()) choose_copy(paths[n]);
        } else if (cmd == 300) {
            if (!file_exists(path)) {
                if (dir_exists(path.parent_path())) ShellExecuteW(nullptr, L"open", path.parent_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                updateStatus("未找到原 PDF，已打开原文件夹。");
            } else { reveal_in_explorer(path); updateStatus("已在资源管理器中定位 PDF。"); }
        } else if (cmd == 301) {
            updateStatus(clipboard_set_text(hwnd,path.wstring()) ? "已复制 PDF 完整路径。" : "复制失败，请重试。");
        } else if (cmd == 302) {
            updateStatus(clipboard_set_text(hwnd,path.parent_path().wstring()) ? "已复制文件夹路径。" : "复制失败，请重试。");
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void backup_data() {
        auto dir = dlg_pick_folder(hwnd, L"保存阅读数据备份");
        if (!dir) return;
        try {
            fs::path target = *dir / to_wide("PDFShelf-" + time_text());
            auto files = maintenance::snapshot(profile_dir(), target);
            auto checked = maintenance::preview(target);
            updateStatus("已核验 " + std::to_string(checked.size()) + " 个备份文件");
        } catch (const std::exception &e) { msg_error(hwnd, u16(e.what())); }
    }
    void preview_data() {
        auto dir = dlg_pick_folder(hwnd, L"预览备份，不覆盖现有数据");
        if (!dir) return;
        try {
            auto files = maintenance::preview(*dir);
            int notes = 0; for (auto &kv : files) notes += kv.second.notes;
            int backup=0,keep=0,conflict=0,missing=0;
            for (auto &[src,entry]:files) {
                auto name=src;
                if (src.ends_with(".bak")) {
                    name=src.substr(0,src.size()-4)+".json";
                    ++backup;
                    if (files.count(name)) continue;
                }
                auto path=profile_dir()/to_wide(name);
                if (dir_exists(path) || is_reparse(path)) ++conflict;
                else if (file_exists(path)) ++keep;
                else ++missing;
            }
            msg_info(hwnd,L"已核验 "+std::to_wstring(files.size())+L" 项，包含 "+std::to_wstring(notes)+
                L" 条批注。\n可补回 "+std::to_wstring(missing)+L" 项，已有 "+std::to_wstring(keep)+
                L" 项，路径冲突 "+std::to_wstring(conflict)+L" 项，备用记录 "+std::to_wstring(backup)+L" 项。当前数据未修改。");
        } catch (const std::exception &e) { msg_error(hwnd, u16(e.what())); }
    }
    void restore_data() {
        auto dir = dlg_pick_folder(hwnd, L"选择可信的阅读数据备份目录");
        if (!dir) return;
        try {
            auto files = maintenance::preview(*dir);
            std::map<std::string, maintenance::BackupEntry> missing;
            int previous=0;
            for (auto &kv : files) {
                auto name=kv.first;
                if (name.ends_with(".bak")) {
                    name=name.substr(0,name.size()-4)+".json";
                    if (files.count(name)) continue;
                }
                auto path=profile_dir()/to_wide(name);
                if (dir_exists(path) || is_reparse(path)) throw std::runtime_error("恢复路径冲突："+name);
                if (!file_exists(path)) {
                    missing.insert(kv);
                    if (name!=kv.first) ++previous;
                }
            }
            if (missing.empty()) { msg_info(hwnd, L"没有缺失的数据文件。现有进度、书架和批注保持不变。"); return; }
            std::wstring q = L"从此备份补回 " + std::to_wstring(missing.size()) + L" 个缺失的数据文件？\n" + dir->wstring() + L"\n请先关闭阅读窗口。已有文件会跳过，不合并、不覆盖。";
            if (previous) q+=L"\n其中 "+std::to_wstring(previous)+L" 项只有上一版备用记录，将使用该版本。";
            if (!msg_yesno(hwnd, q)) return;
            // check running readers
            struct C { bool found = false; };
            C c;
            EnumWindows([](HWND h, LPARAM lp) -> BOOL {
                if (GetPropW(h, L"CellBookViewer.ReaderOwner")) { ((C *)lp)->found = true; return FALSE; }
                return TRUE;
            }, (LPARAM)&c);
            if (c.found) throw std::runtime_error("请先关闭所有阅读窗口，再补回数据。");
            int n = maintenance::recover_missing(profile_dir(), *dir, missing);
            books = load_books(nullptr); regroup(); rows();
            if (!visible.empty() && (!selected || std::find(visible.begin(), visible.end(), *selected) == visible.end())) select(visible[0]);
            msg_info(hwnd, L"已补回 " + std::to_wstring(n) + L" 个文件，现有文件均已保留。");
        } catch (const std::exception &e) {
            msg_warn(hwnd, L"未能完成恢复，请核对数据目录。\n" + u16(e.what()));
        }
    }
    void repair_links() {
        if (repairing) return;
        repairing = true;
        updateStatus("正在检查桌面入口…");
        HWND h = hwnd;
        fs::path exe = to_path(exe_path());
        if (repairWorker.joinable()) repairWorker.join();
        repairWorker = std::thread([h, exe]() {
            DWORD code = 0;
            run_self_wait(exe, L"--upgrade", exe.parent_path(), code, 60000);
            PostMessageW(h, WM_APP_UPGRADE, 0, (LPARAM)code);
        });
    }

    void paint(HDC dc) {
        try { paint_impl(dc); }
        catch (const std::exception &e) {
            try { write_file(profile_dir() / L"paint-error.txt", std::string(e.what())); } catch (...) {}
        } catch (...) {
            try { write_file(profile_dir() / L"paint-error.txt", "unknown"); } catch (...) {}
        }
    }
    void paint_impl(HDC dc) {
        int lw = LW();
        // background
        fill_rect(dc, {0, 0, W, H}, RGB(255, 255, 255));
        // left panel
        fill_rect(dc, {0, 0, lw, H}, panelColor());
        fill_rect(dc, {lw, 0, lw + 1, H}, RGB(221, 229, 223));
        HFONT f20b = ui_font(20, true), f15b = ui_font(15, true), f14b = ui_font(14, true), f13 = ui_font(13), f13b = ui_font(13, true), f12 = ui_font(12), f11 = ui_font(11);
        // header
        draw_text(dc, f20b, L"我的书架", {uipx(20), uipx(16), lw - uipx(120), uipx(58)}, C_INK, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        RECT ab = addBtnRect();
        fill_round(dc, ab, uipx(8), C_GREEN);
        draw_text(dc, f15b, L"添加 PDF", ab, RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        // section
        std::wstring section = term.empty() ? (L"全部图书   " + std::to_wstring(grouped.size())) : (L"找到 " + std::to_wstring(visible.size()) + L" / " + std::to_wstring(grouped.size()) + L" 本");
        draw_text(dc, f13b, section, {uipx(23), uipx(66), lw - uipx(129), uipx(92)}, C_SUB2, DT_END_ELLIPSIS | DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        // search box
        RECT sr = searchRect();
        round_box(dc, sr, uipx(6), detailColor(), RGB(220, 227, 221));
        // search icon
        int cx = sr.left + uipx(15), cy = sr.top + uipx(17);
        draw_ellipse(dc, {cx - uipx(6), cy - uipx(6), cx + uipx(4), cy + uipx(4)}, C_SUB2, std::max(1, uipx(2)));
        draw_line(dc, cx + uipx(3), cy + uipx(3), cx + uipx(8), cy + uipx(8), C_SUB2, std::max(1, uipx(2)));
        if (!search.shown() && term.empty()) {
            draw_text(dc, f13, L"搜索书名", {sr.left + uipx(34), sr.top, sr.right - uipx(10), sr.bottom}, RGB(120, 133, 129), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        if (!term.empty()) {
            RECT cr = {sr.right - uipx(46), sr.top, sr.right - uipx(4), sr.bottom};
            draw_text(dc, f12, L"清除", cr, C_GREEN, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        // list
        int rh = RowH(), lt = ListTop(), lb = ListBottom();
        int lh = lb - lt;
        if (visible.empty()) {
            draw_text(dc, f13, books.empty() ? L"选择文件，加入书架" : L"没有匹配的书名", {0, lt + uipx(28), lw, lt + uipx(60)}, C_SUB2, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        } else {
            // Partial rows must never draw over the search field or footer.
            const int savedList = SaveDC(dc);
            if (savedList) IntersectClipRect(dc, 0, lt, lw, lb);
            const int first = std::max(0, scrollTop / rh);
            const int last = std::min((int)visible.size() - 1, (scrollTop + lh - 1) / rh);
            for (int idx = first; idx <= last; ++idx) {
                const fs::path &path = visible[idx];
                int top = lt + idx * rh - scrollTop;
                if (!savedList && (top < lt || top + rh > lb)) continue;
                bool active = selected && path == *selected;
                if (active) {
                    fill_round(dc, {uipx(3), top + uipx(2), uipx(265), top + uipx(62)}, uipx(6), eye ? RGB(195,223,198) : RGB(223, 237, 228));
                    fill_rect(dc, {uipx(3), top + uipx(10), uipx(6), top + uipx(52)}, C_GREEN);
                }
                // book icon / cover
                auto kit = keyOfPath.find(path);
                std::wstring key = kit == keyOfPath.end() ? L"" : kit->second;
                Img *th = thumb_for(key);
                if (th && !th->empty()) {
                    int cx0 = uipx(27) - th->w / 2, cy0 = top + uipx(31) - th->h / 2;
                    draw_image(dc, *th, {cx0, cy0, cx0 + th->w, cy0 + th->h});
                } else {
                    RECT bi = {uipx(15), top + uipx(15), uipx(39), top + uipx(46)};
                    fill_rect(dc, bi, active ? C_GREEN : RGB(135, 157, 147));
                    draw_line(dc, uipx(20), top + uipx(15), uipx(20), top + uipx(46), RGB(171, 199, 182), std::max(1, uipx(1)));
                    draw_line(dc, uipx(24), top + uipx(23), uipx(34), top + uipx(23), RGB(255, 255, 255), std::max(1, uipx(1)));
                }
                std::wstring title = fit_text(dc, ui_font(14), path.stem().wstring(), uipx(196));
                draw_text(dc, ui_font(14), title, {uipx(50), top + uipx(8), uipx(266), top + uipx(34)}, active ? C_GREEN : C_INK, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                std::wstring sub;
                auto posIt = positions.find(path);
                int page = posIt != positions.end() ? posIt->second.first : 0;
                int folio = posIt != positions.end() ? posIt->second.second : 0;
                int copies = kit == keyOfPath.end() ? 1 : (int)pathsByKey[kit->second].size();
                if (page || copies > 1 || path == latest) {
                    std::vector<std::wstring> parts;
                    if (path == latest) parts.push_back(L"最近");
                    if (folio) parts.push_back(L"印刷 " + std::to_wstring(folio));
                    if (page) parts.push_back(L"PDF " + std::to_wstring(page));
                    if (copies > 1) parts.push_back(std::to_wstring(copies) + L" 个位置");
                    for (size_t k = 0; k < parts.size(); ++k) { if (k) sub += L" · "; sub += parts[k]; }
                } else {
                    sub = directory_label(path);
                }
                sub = fit_text(dc, f12, sub, uipx(203), true);
                draw_text(dc, f12, sub, {uipx(50), top + uipx(34), uipx(266), top + uipx(58)}, C_SUB2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            }
            if (savedList) RestoreDC(dc, savedList);
        }
        // scrollbar
        int contentH = (int)visible.size() * rh;
        if (contentH > lh) {
            int sx = lw - uipx(13), sw = uipx(9);
            int maxTop = contentH - lh;
            int thumbH = std::max(uipx(24), (int)((double)lh * lh / contentH));
            int thumbY = lt + (int)((double)scrollTop / maxTop * (lh - thumbH));
            fill_rect(dc, {sx, lt, sx + sw, lb}, RGB(236, 240, 236));
            fill_round(dc, {sx, thumbY, sx + sw, thumbY + thumbH}, sw / 2, RGB(165, 180, 172));
        }
        // footer
        draw_text(dc, ui_font(15), L"从书架移除", removeRect(), C_SUB2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        bool pendingUpdate = false;
        {
            std::string raw;
            if (read_file(profile_dir() / L"updates" / L"current.json", raw)) {
                try { J j = J::parse(raw); std::string r = j.get("result") ? j.at("result").str() : ""; pendingUpdate = (r == "retry" || r == "running"); } catch (...) {}
            }
        }
        draw_text(dc, ui_font(16), pendingUpdate ? L"管理 · 待重试  ▾" : L"管理  ▾", manageRect(), C_GREEN, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        // right: artwork + detail
        RECT ar = artRect(), dr = detailRect();
        fill_rect(dc, ar, eye ? RGB(200,222,199) : RGB(230, 238, 231));
        SaveDC(dc); IntersectClipRect(dc, ar.left, ar.top, ar.right, ar.bottom);
        // decorative contour lines
        int aw = ar.right - ar.left, ah = ar.bottom - ar.top;
        if (aw > 20 && ah > 20) {
            HPEN pen = CreatePen(PS_SOLID, std::max(1, ah / 300), RGB(211, 226, 215));
            HPEN op = (HPEN)SelectObject(dc, pen); HBRUSH ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
            for (int side = -1; side <= 1; side += 2) {
                for (int n = 0; n < 17; ++n) {
                    double x = (side < 0 ? ar.left : ar.right) + side * (n * 0.023 - 0.06) * aw;
                    double y = ar.top + ah * (side < 0 ? 1.22 : -0.2);
                    double rx = aw * 0.34, ry = ah * 0.87;
                    Ellipse(dc, (int)(x - rx), (int)(y - ry), (int)(x + rx), (int)(y + ry));
                }
            }
            SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(pen);
        }
        RestoreDC(dc, -1);
        if (info && !info->cover.empty()) {
            Img cov = img_thumbnail(info->cover, (int)(aw * 0.78), (int)(ah * 0.86));
            int x = ar.left + (aw - cov.w) / 2, y = ar.top + (ah - cov.h) / 2;
            // shadow
            fill_rect(dc, {x + uipx(5), y + uipx(7), x + cov.w + uipx(5), y + cov.h + uipx(7)}, RGB(205, 217, 207));
            draw_image(dc, cov, {x, y, x + cov.w, y + cov.h});
        } else if (!selected || (info && info->cover.empty()) || infoError.size()) {
            int sz = uipx(84);
            RECT lr = {ar.left + (aw - sz) / 2, ar.top + (ah - sz) / 2, ar.left + (aw + sz) / 2, ar.top + (ah + sz) / 2};
            fill_round(dc, lr, uipx(20), C_GREEN);
            int bx = lr.left + sz / 4, by = lr.top + sz / 5;
            fill_rect(dc, {bx, by, bx + sz / 9, lr.bottom - sz / 5}, RGB(255, 254, 242));
            fill_rect(dc, {bx + sz / 7, by - sz / 18, bx + sz / 7 + sz / 9, lr.bottom - sz / 5}, RGB(181, 220, 201));
        }
        // detail panel
        fill_rect(dc, dr, detailColor());
        int dw = dr.right - dr.left;
        HFONT f23b = ui_font(23, true);
        std::wstring title;
        if (selected) title = fit_text(dc, f23b, selected->stem().wstring(), dw - uipx(44));
        else title = term.empty() ? L"选择一本 PDF 开始阅读" : L"没有匹配的书名";
        draw_text(dc, f23b, title, {dr.left + uipx(22), dr.top + uipx(16), dr.right - uipx(22), dr.top + uipx(56)}, term.empty() ? C_INK : C_SUB2, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        // dir line
        std::wstring dirline;
        bool showDup = false;
        if (selected) {
            auto kit = keyOfPath.find(*selected);
            int copies = kit == keyOfPath.end() ? 1 : (int)pathsByKey[kit->second].size();
            if (copies > 1) { dirline = std::to_wstring(copies) + L" 个文件位置  ▾"; showDup = true; }
            else dirline = fit_text(dc, f13, selected->parent_path().filename().wstring().empty() ? selected->parent_path().wstring() : selected->parent_path().filename().wstring(), dw - uipx(48));
        } else dirline = term.empty() ? L"文件保留在原位置" : L"按 Esc 清除搜索";
        draw_text(dc, f13, dirline, {dr.left + uipx(24), dr.top + uipx(56), dr.right - uipx(24), dr.top + uipx(78)}, C_SUB2, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        paintedLocations = {};
        if (showDup) {
            int half = text_width(dc,f13,dirline)/2 + uipx(8);
            int center = (dr.left+dr.right)/2;
            paintedLocations = {center-half,dr.top+uipx(52),center+half,dr.top+uipx(80)};
        }
        // meta line
        int page = 0;
        std::wstring metaText;
        COLORREF metaColor = C_GREEN;
        if (!selected) { metaText = L"支持多选，也可以拖入文件"; metaColor = C_SUB2; }
        else if (!infoError.empty()) { metaText = u16(infoError); metaColor = RGB(157, 65, 46); }
        else if (!info) metaText = L"正在读取…";
        else {
            page = progress_page(info->key, info->count);
            int folio = 0;
            auto pit = positions.find(*selected); if (pit != positions.end()) folio = pit->second.second;
            std::wstring label = (folio ? (L"印刷 " + std::to_wstring(folio) + L" · ") : L"") + L"PDF " + std::to_wstring(page);
            std::wstring position = page ? (L"上次读到 " + label + L"     /     ") : L"";
            metaText = position + L"共 " + std::to_wstring(info->count) + L" 页";
        }
        draw_text(dc, f14b, metaText, {dr.left + uipx(20), dr.top + uipx(82), dr.right - uipx(20), dr.top + uipx(104)}, metaColor, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        // buttons
        RECT mb = mainBtnRect(), lbk = linkBtnRect();
        bool mainEnabled = selected && (info.has_value() || infoError.find("找不到") != std::string::npos || infoError.find("无法访问") != std::string::npos);
        std::wstring mainText;
        if (selected && !infoError.empty() && !file_exists(*selected)) mainText = L"重新定位";
        else if (selected && info) mainText = page ? L"继续阅读" : (openMaximized ? L"开始阅读" : L"全屏阅读");
        else mainText = L"全屏阅读";
        fill_round(dc, mb, uipx(8), mainEnabled ? C_GREEN : RGB(150, 168, 158));
        draw_text(dc, f15b, mainText, mb, RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        bool linkEnabled = selected && info.has_value() && !checkingLinks;
        paintedMain = mainEnabled ? mb : RECT{};
        paintedLink = linkEnabled ? lbk : RECT{};
        COLORREF lbg = linkExists ? RGB(251, 237, 232) : C_MINT2;
        COLORREF lfg = linkExists ? RGB(154, 64, 46) : C_GREEN;
        fill_round(dc, lbk, uipx(8), linkEnabled ? lbg : RGB(235, 240, 236));
        std::wstring ltext = checkingLinks ? L"正在检查桌面…" : (linkExists ? L"删除桌面快捷方式" : L"创建桌面快捷方式");
        draw_text(dc, ui_font(14, true), ltext, lbk, linkEnabled ? lfg : RGB(160, 172, 166), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        // status
        draw_text(dc, f12, status_w, {dr.left + uipx(16), dr.top + uipx(205), dr.right - uipx(16), dr.top + uipx(229)}, C_SUB2, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    RECT mainBtnRect() const {
        int drw = W - (LW() + 1), drtop = H - DetailH();
        HFONT f = ui_font(15, true);
        HDC dc = GetDC(hwnd);
        // All reading button captions are four characters. Sizing the window
        // or its checkbox must not re-read a book's progress.
        int mw = std::max(uipx(160), text_width(dc, f, L"全屏阅读") + uipx(66));
        std::wstring ltext = linkExists ? L"删除桌面快捷方式" : L"创建桌面快捷方式";
        int lw = std::max(uipx(192), text_width(dc, f, ltext) + uipx(26));
        ReleaseDC(hwnd, dc);
        int gap = uipx(12);
        int total = mw + gap + lw;
        int x0 = LW() + 1 + (drw - total) / 2;
        int y0 = drtop + uipx(118);
        return {x0, y0, x0 + mw, y0 + uipx(48)};
    }
    RECT linkBtnRect() const {
        RECT m = mainBtnRect();
        int drw = W - (LW() + 1);
        HDC dc = GetDC(hwnd);
        HFONT f = ui_font(15, true);
        std::wstring ltext = linkExists ? L"删除桌面快捷方式" : L"创建桌面快捷方式";
        int lw = std::max(uipx(192), text_width(dc, f, ltext) + uipx(26));
        ReleaseDC(hwnd, dc);
        int gap = uipx(12);
        int y = m.top + uipx(2);
        return {m.right + gap, y, m.right + gap + lw, y + uipx(44)};
    }
    void invalidate() { layoutSearch(); InvalidateRect(hwnd, nullptr, FALSE); }

    LPCWSTR cursorAt(POINT pt) const {
        RECT add=addBtnRect(), searchBox=searchRect(), remove=removeRect(), manage=manageRect();
        if (PtInRect(&searchBox,pt))
            return !term.empty() && pt.x>=searchBox.right-uipx(46) ? IDC_HAND : IDC_IBEAM;
        if (PtInRect(&add,pt) || PtInRect(&manage,pt) || (selected && PtInRect(&remove,pt)) ||
            PtInRect(&paintedMain,pt) || PtInRect(&paintedLink,pt) || PtInRect(&paintedLocations,pt))
            return IDC_HAND;
        RECT list=listRect();
        if (PtInRect(&list,pt) && (scrollTop+pt.y-ListTop())/RowH() < (int)visible.size())
            return IDC_HAND;
        return IDC_ARROW;
    }
    void on_mouse_down(int x, int y, bool dbl) {
        if (dbl && y < H - DetailH() && x > LW() && !selected) { browse(); return; }
        RECT ab = addBtnRect();
        if (PtInRect(&ab, {x, y})) { browse(); return; }
        RECT sr = searchRect();
        if (PtInRect(&sr, {x, y})) {
            if (!term.empty() && x >= sr.right - uipx(46)) {
                suppressSearch = true; search.setText(L""); suppressSearch = false;
                term.clear(); rows(); search.focus(); invalidate(); return;
            }
            search.focus(); invalidate(); return;
        }
        if (x < LW() && y >= ListTop() && y < ListBottom()) {
            // scrollbar
            int contentH = (int)visible.size() * RowH(), lh = ListBottom() - ListTop();
            if (contentH > lh && x >= LW() - uipx(15)) {
                int maxTop = contentH - lh;
                int thumbH = std::max(uipx(24), (int)((double)lh * lh / contentH));
                int thumbY = ListTop() + (int)((double)scrollTop / maxTop * (lh - thumbH));
                if (y >= thumbY && y <= thumbY + thumbH) { draggingScroll = true; dragOffset = y - thumbY; SetCapture(hwnd); }
                else {
                    int rel = y - ListTop() - thumbH / 2;
                    scrollTop = std::max(0, std::min(maxTop, (int)((double)rel / (lh - thumbH) * maxTop)));
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return;
            }
            int idx = (scrollTop + (y - ListTop())) / RowH();
            if (idx >= 0 && idx < (int)visible.size()) {
                fs::path p = visible[idx];
                if (selected && p == *selected) { if (dbl) open_selected(); else select(p); }
                else select(p);
            }
            return;
        }
        RECT rr = removeRect();
        if (PtInRect(&rr, {x, y})) { forget(); return; }
        RECT mr = manageRect();
        if (PtInRect(&mr, {x, y})) {
            RECT wr; GetWindowRect(hwnd, &wr);
            std::vector<MenuItem> items = {{1, L"备份阅读数据…"}, {2, L"预览备份…"}, {3, L"从备份补回缺失数据…"}, {4, L"检查桌面入口更新"}, {6, L"创建书架桌面快捷方式"}, {0, L"", false, false, true}, {5, L"从书架移除所选书籍…"}};
            int cmd = popup_menu(hwnd, wr.left + mr.right, wr.top + mr.bottom, items);
            if (cmd == 1) backup_data(); else if (cmd == 2) preview_data(); else if (cmd == 3) restore_data();
            else if (cmd == 4) repair_links(); else if (cmd == 5) forget();
            else if (cmd == 6) {
                try { create_shortcut(links, {}); updateStatus("书架桌面入口已就绪"); }
                catch (const std::exception &e) { msg_error(hwnd, u16(e.what())); }
            }
            return;
        }
        RECT mb = mainBtnRect();
        if (PtInRect(&mb, {x, y})) {
            if (selected && !file_exists(*selected)) relocate();
            else if (selected) open_selected();
            else browse();
            return;
        }
        RECT lbk = linkBtnRect();
        if (PtInRect(&lbk, {x, y})) { if (selected && info) toggle_link(); return; }
        // duplicates / dir label click
        if (selected && PtInRect(&paintedLocations,{x,y})) {
            auto kit = keyOfPath.find(*selected);
            if (kit != keyOfPath.end() && pathsByKey[kit->second].size() > 1) {
                RECT wr; GetWindowRect(hwnd, &wr);
                show_locations_popup(*selected, wr.left + W / 2, wr.top + H - DetailH() + uipx(80));
                return;
            }
        }
        // artwork double click
        if (dbl && selected && y < H - DetailH() && x > LW()) open_selected();
        SetFocus(hwnd);
    }
    void on_mouse_move(int x, int y) {
        if (draggingScroll) {
            int contentH = (int)visible.size() * RowH(), lh = ListBottom() - ListTop();
            int maxTop = std::max(0, contentH - lh);
            int thumbH = std::max(uipx(24), (int)((double)lh * lh / std::max(1, contentH)));
            int rel = y - dragOffset - ListTop();
            int span = std::max(1, lh - thumbH);
            scrollTop = std::max(0, std::min(maxTop, (int)((double)rel / span * maxTop)));
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        if (!tracking) { TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd, 0}; TrackMouseEvent(&t); tracking = true; }
        int oldHover = hoverRow;
        hoverRow = -1;
        if (x < LW() && y >= ListTop() && y < ListBottom()) {
            int idx = (scrollTop + (y - ListTop())) / RowH();
            if (idx >= 0 && idx < (int)visible.size()) hoverRow = idx;
        }
        if (oldHover != hoverRow) { RECT rr = {0, ListTop(), LW(), ListBottom()}; InvalidateRect(hwnd, &rr, FALSE); }
    }
    void on_mouse_up() { if (draggingScroll) { draggingScroll = false; ReleaseCapture(); } }
    void on_wheel(int delta) {
        scrollDelta += delta;
        int ticks = scrollDelta / 120;
        scrollDelta -= ticks * 120;
        if (ticks) {
            int lh = ListBottom() - ListTop();
            int maxTop = std::max(0, (int)visible.size() * RowH() - lh);
            scrollTop = std::max(0, std::min(maxTop, scrollTop - ticks * RowH()));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
    void on_key(WPARAM key) {
        bool ctrl = GetKeyState(VK_CONTROL) < 0;
        if (key == VK_ESCAPE) {
            if (!term.empty()) { suppressSearch = true; search.setText(L""); suppressSearch = false; term.clear(); rows(); invalidate(); }
            return;
        }
        if (ctrl && (key == 'O' || key == 'o')) { browse(); return; }
        if (ctrl && (key == 'F' || key == 'f')) { search.focus(); invalidate(); return; }
        if (ctrl && (key == 'C' || key == 'c')) {
            if (selected) { updateStatus(clipboard_set_text(hwnd,selected->wstring()) ? "已复制 PDF 完整路径。" : "复制失败，请重试。"); }
            return;
        }
        if (visible.empty()) return;
        if (key == VK_DOWN || key == VK_UP) {
            int idx = selected ? (int)(std::find(visible.begin(), visible.end(), *selected) - visible.begin()) : 0;
            if (selected == std::nullopt) idx = 0;
            idx += (key == VK_DOWN ? 1 : -1);
            idx = std::max(0, std::min((int)visible.size() - 1, idx));
            select(visible[idx]); ensureVisible(); InvalidateRect(hwnd, nullptr, FALSE);
        } else if (key == VK_RETURN) {
            if (selected) open_selected(); else browse();
        }
    }
};
static LRESULT CALLBACK shelf_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    ShelfWindow *sw = (ShelfWindow *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)l;
        sw = (ShelfWindow *)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)sw);
        sw->hwnd = h;
        return DefWindowProcW(h, msg, w, l);
    }
    if (!sw) return DefWindowProcW(h, msg, w, l);
    switch (msg) {
#ifdef PDFSHELF_TEST
        case WM_APP + 92: return probe_cursor(h,l);
#endif
        case WM_SETCURSOR:
            if (set_client_cursor(h,w,l,[&](POINT pt) { return sw->cursorAt(pt); })) return TRUE;
            break;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps; HDC hdc = BeginPaint(h, &ps);
            sw->bb.ensure(hdc, sw->W, sw->H);
            sw->paint(sw->bb.dc);
            BitBlt(hdc, 0, 0, sw->W, sw->H, sw->bb.dc, 0, 0, SRCCOPY);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_SIZE:
            sw->W = LOWORD(l); sw->H = HIWORD(l);
            if (sw->bb.dc) sw->bb.release();
            sw->layoutSearch();
            sw->layoutMaximizeBox();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_GETMINMAXINFO: {
            MINMAXINFO *mi = (MINMAXINFO *)l;
            mi->ptMinTrackSize = {uipx(796), uipx(500)};
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            LRESULT r; if (edit_ctlcolor(w, l, r)) return r; break;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            if ((HWND)l == sw->maximizeBox || (HWND)l == sw->eyeBox) {
                COLORREF bg = (HWND)l == sw->eyeBox ? sw->panelColor() : sw->detailColor();
                SetTextColor((HDC)w, C_SUB2);
                SetBkColor((HDC)w, bg);
                SetDCBrushColor((HDC)w, bg);
                return (LRESULT)GetStockObject(DC_BRUSH);
            }
            break;
        case WM_COMMAND: {
            if (LOWORD(w) == ID_EYE && HIWORD(w) == BN_CLICKED && (HWND)l == sw->eyeBox) {
                try {
                    write_preference(&Preferences::eyeCare, !sw->eye);
                    sw->eye = !sw->eye;
                    set_paper_theme(sw->eye);
                    sw->search.bg = sw->detailColor();
                    SendMessageW(sw->eyeBox, BM_SETCHECK, sw->eye ? BST_CHECKED : BST_UNCHECKED, 0);
                    RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
                } catch (...) { msg_error(h, L"无法保存书架默认显示模式"); }
                return 0;
            }
            if (LOWORD(w) == ID_MAXIMIZED && HIWORD(w) == BN_CLICKED && (HWND)l == sw->maximizeBox) {
                if (sw->info) sw->setMaximized(sw->info->key, sw->info->stamp, !sw->openMaximized);
                return 0;
            }
            if (HIWORD(w) == EN_CHANGE && LOWORD(w) == ID_SEARCH) {
                if (!sw->suppressSearch) notify_edit_change(l);
                return 0;
            }
            break;
        }
        case WM_PRINTCLIENT: case WM_PRINT: sw->paint((HDC)w); return 0;
        case WM_MOUSEMOVE: sw->on_mouse_move(GET_X_LPARAM(l), GET_Y_LPARAM(l)); return 0;
        case WM_MOUSELEAVE: { sw->tracking = false; sw->hoverRow = -1; RECT rr = {0, sw->ListTop(), sw->LW(), sw->ListBottom()}; InvalidateRect(h, &rr, FALSE); return 0; }
        case WM_RBUTTONDOWN: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            fs::path row;
            if (pt.x < sw->LW() && pt.y >= sw->ListTop() && pt.y < sw->ListBottom()) {
                int index = (sw->scrollTop + pt.y - sw->ListTop()) / sw->RowH();
                if (index >= 0 && index < (int)sw->visible.size()) row = sw->visible[index];
            } else if (pt.x >= sw->LW() && sw->selected) row = *sw->selected;
            ClientToScreen(h, &pt);
            if (!row.empty()) sw->show_locations_popup(row, pt.x, pt.y, true);
            else if (popup_menu(h, pt.x, pt.y, {{1,L"添加 PDF…"}}) == 1) sw->browse();
            return 0;
        }
        case WM_LBUTTONDOWN: SetFocus(h); sw->on_mouse_down(GET_X_LPARAM(l), GET_Y_LPARAM(l), false); return 0;
        case WM_LBUTTONDBLCLK: sw->on_mouse_down(GET_X_LPARAM(l), GET_Y_LPARAM(l), true); return 0;
        case WM_LBUTTONUP: sw->on_mouse_up(); return 0;
        case WM_CAPTURECHANGED: sw->draggingScroll = false; return 0;
        case WM_MOUSEWHEEL: sw->on_wheel(GET_WHEEL_DELTA_WPARAM(w)); return 0;
        case WM_KEYDOWN: sw->on_key(w); return 0;
#ifdef PDFSHELF_TEST
        case WM_APP + 91:
            if (w == 1) return sw->info ? sw->info->count : 0;
            if (w == 2) return sw->visible.size();
            if (w == 3) return sw->scrollTop;
            if (w == 4) return sw->info && !sw->info->cover.empty();
            if (w == 5) { sw->toggle_link(); return sw->linkExists; }
            if (w == 6) { create_shortcut(sw->links, {}); return 1; }
            if (w == 7) return sw->linkExists;
            if (w == 8) return sw->checkingLinks;
            return 0;
#endif
        case WM_DROPFILES: sw->add_dropped((HDROP)w); return 0;
        case WM_APP_INFO: {
            std::unique_ptr<ShelfInfoResult> r((ShelfInfoResult *)l);
            if (r->seq != sw->infoSeq) return 0;
            if (r->ok) {
                sw->info = std::move(r->info);
                sw->infoError.clear();
                if (sw->selected) {
                    auto meta = read_meta(*sw->selected);
                    if (meta && sw->keyOfPath[*sw->selected] != to_wide(meta->key)) {
                        sw->preferred[to_wide(meta->key)] = *sw->selected;
                        auto [anchor, offset] = sw->viewport();
                        auto order = sw->grouped;
                        sw->regroup();
                        // Keep the old row positions through late metadata and duplicate merges.
                        std::map<std::wstring,size_t> rank;
                        for (auto &p : order) if (sw->keyOfPath.count(p))
                            rank.try_emplace(sw->keyOfPath.at(p),rank.size());
                        for (auto &p : sw->grouped) rank.try_emplace(sw->keyOfPath.at(p),rank.size());
                        std::stable_sort(sw->grouped.begin(),sw->grouped.end(),[&](auto &a,auto &b){
                            return rank.at(sw->keyOfPath.at(a)) < rank.at(sw->keyOfPath.at(b));
                        });
                        sw->rows();
                        if (!anchor.empty() && sw->keyOfPath.count(anchor)) {
                            auto it=std::find_if(sw->visible.begin(),sw->visible.end(),[&](auto &p){
                                return sw->keyOfPath.at(p)==sw->keyOfPath.at(anchor);
                            });
                            if (it!=sw->visible.end()) sw->scrollTop=(int)(it-sw->visible.begin())*sw->RowH()+offset;
                            sw->rows();
                        }
                    }
                    if (sw->infoSeq != r->seq || !sw->selected || !sw->info) return 0;
                    sw->positions[*sw->selected].first = progress_page(sw->info->key, sw->info->count);
                }
                if (sw->createWhenReady != r->seq) sw->status_w.clear();
            } else {
                sw->info.reset();
                sw->infoError = r->error;
                sw->linkExists = sw->checkingLinks = false;
                if (sw->createWhenReady == r->seq) sw->updateStatus("书籍读取失败，未创建快捷方式。");
            }
            sw->syncMaximizeBox();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_APP_LINKS: {
            std::unique_ptr<LinkScan> r((LinkScan *)l);
            if (r->seq != sw->infoSeq || !sw->selected || !sw->info) return 0;
            sw->checkingLinks = false;
            sw->links = std::move(r->links);
            if (r->match) sw->remember_link(*r->match);
            if (sw->createWhenReady == r->seq) {
                sw->createWhenReady = -1;
                sw->shortcut_command(false);
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_APP_UPGRADE: {
            sw->repairing = false;
            DWORD code = (DWORD)l;
            sw->updateStatus(code ? "入口检查未完成" : "桌面入口检查完成");
            if (code) msg_warn(h, L"维护未完成，请检查安装文件、桌面权限和更新记录后重试。");
            return 0;
        }
        case WM_APP + 5: {
            std::unique_ptr<std::string> s((std::string *)l);
            msg_warn(h, u16(*s)); sw->updateStatus("");
            return 0;
        }
        case WM_APP + 6: {
            std::unique_ptr<std::string> s((std::string *)l);
            if (msg_yesno(h, L"无法确认两份文件内容相同。保留原条目，并将所选文件作为新书添加吗？")) sw->add_files({to_path(*s)});
            return 0;
        }
        case WM_APP + 7: {
            std::unique_ptr<std::string> s((std::string *)l);
            sw->handle_relocate_same(*s);
            return 0;
        }
        case WM_TIMER:
            if (w == TM_OPEN) sw->poll_open();
            else if (w == TM_STARTUP) { KillTimer(h, TM_STARTUP); if (!sw->startupNoteU8.empty()) msg_warn(h, u16(sw->startupNoteU8)); }
            return 0;
        case WM_CLOSE:
            ++sw->infoSeq;
            KillTimer(h, TM_OPEN);
            locations().save();
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

int run_shelf() {
    ensure_dir(profile_dir());
    InstanceGate gate(profile_dir(), "shelf", false);
    if (gate.result != InstanceResult::Owned) return 0;
    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = shelf_proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"PDFShelf.NativeShelf";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hbrBackground = nullptr;
    wc.hIcon = load_icon_file(asset_file(L"pdf-shelf.ico").c_str());
    RegisterClassW(&wc);
    int screenW = GetSystemMetrics(SM_CXSCREEN), screenH = GetSystemMetrics(SM_CYSCREEN);
    int w = std::min(uipx(956), screenW - 32), h = std::min(uipx(660), screenH - 80);
    int x = std::max(0, (screenW - w) / 2), y = std::max(0, (screenH - h) / 2 - 32);
    ShelfWindow sw;
    set_paper_theme(sw.eye);
    sw.instanceTag = gate.tag;
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"PDF 书架", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, h, nullptr, nullptr, wc.hInstance, &sw);
    if (!hwnd) return 1;
    HICON big = load_icon_file(asset_file(L"pdf-shelf.ico").c_str());
    if (big) { SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big); }
    RECT cr; GetClientRect(hwnd, &cr); sw.W = cr.right; sw.H = cr.bottom;
    SetPropW(hwnd, to_wide(gate.tag).c_str(), (HANDLE)1);
    DragAcceptFiles(hwnd, TRUE);
    sw.search.create(hwnd, ID_SEARCH, 14, false, sw.detailColor(), C_INK);
    sw.eyeBox = CreateWindowExW(0, L"BUTTON", L"默认护眼模式",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_CHECKBOX, sw.LW()-uipx(124), uipx(66), uipx(108), uipx(26),
        hwnd, (HMENU)(INT_PTR)ID_EYE, wc.hInstance, nullptr);
    if (!sw.eyeBox) throw std::runtime_error("无法创建显示模式选项");
    SendMessageW(sw.eyeBox, WM_SETFONT, (WPARAM)ui_font(13), FALSE);
    SendMessageW(sw.eyeBox, BM_SETCHECK, sw.eye ? BST_CHECKED : BST_UNCHECKED, 0);
    sw.maximizeBox = CreateWindowExW(0, L"BUTTON", MAXIMIZED_LABEL,
        WS_CHILD | WS_TABSTOP | BS_CHECKBOX, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)ID_MAXIMIZED, wc.hInstance, nullptr);
    if (!sw.maximizeBox) throw std::runtime_error("无法创建窗口偏好选项");
    SendMessageW(sw.maximizeBox, WM_SETFONT, (WPARAM)ui_font(13), FALSE);
    sw.layoutMaximizeBox();
    sw.search.placeholder = L"搜索书名";
    sw.search.onChanged = [&sw]() { sw.term = sw.search.text(); sw.rows(); sw.layoutSearch(); InvalidateRect(sw.hwnd, nullptr, FALSE); };
    sw.search.onKeyExtra = [&sw](WPARAM k, LPARAM) {
        if (k != VK_UP && k != VK_DOWN && !(k == 'O' && GetKeyState(VK_CONTROL) < 0)) return false;
        sw.on_key(k); return true;
    };
    sw.search.onEnter = [&sw]() { SetFocus(sw.hwnd); if (!sw.visible.empty()) { if (!sw.selected || std::find(sw.visible.begin(), sw.visible.end(), *sw.selected) == sw.visible.end()) sw.select(sw.visible[0]); sw.open_selected(); } };
    sw.search.onCancel = [&sw]() { sw.suppressSearch = true; sw.search.setText(L""); sw.suppressSearch = false; sw.term.clear(); sw.rows(); SetFocus(sw.hwnd); sw.invalidate(); };
    sw.search.onFocusChanged = [&sw]() { sw.invalidate(); };
    sw.layoutSearch();
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    sw.load_initial();
    if (!sw.startupNoteU8.empty()) SetTimer(hwnd, TM_STARTUP, 120, nullptr);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN) {
            if (msg.wParam == VK_TAB && sw.info) {
                SetFocus(msg.hwnd == sw.maximizeBox ? hwnd : sw.maximizeBox);
                continue;
            }
            if (msg.hwnd == sw.maximizeBox && msg.wParam != VK_SPACE) {
                sw.on_key(msg.wParam);
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    locations().save();
    if (big) DestroyIcon(big);
    return 0;
}
