#include <unordered_set>
#include "data.h"
#include "notes.h"
#include <fstream>
#include "pdf.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <regex>
#include <set>
#include <map>

// ---------------- paths ----------------
fs::path profile_dir() {
    std::string local = get_env_u8(L"LOCALAPPDATA");
    return to_path(local) / L"CellBookViewer";
}
fs::path profile_file(const std::string &name) { return profile_dir() / to_wide(name); }
std::string path_cache_name(const fs::path &path) { return sha256_hex(normcase_path(path)); }
fs::path meta_path(const fs::path &path) { return profile_dir() / to_wide("meta-" + path_cache_name(path) + ".json"); }
fs::path cover_path(const std::string &key) { return profile_dir() / to_wide("cover-v1-" + key + ".jpg"); }
fs::path opening_path(const std::string &key) { return profile_dir() / to_wide("opening-v1-" + key + ".bin"); }
fs::path position_path(const std::string &key) { return profile_dir() / to_wide("position-v2-" + key + ".json"); }
fs::path marks_path(const std::string &key) { return profile_dir() / to_wide("marks-v1-" + key + ".json"); }
fs::path labels_path(const std::string &key) { return profile_dir() / to_wide("labels-v1-" + key + ".json"); }
fs::path annotations_path(const std::string &key) { return profile_dir() / to_wide("annotations-v1-" + key + ".sqlite3"); }
fs::path recent_path(const std::string &key) { return profile_dir() / to_wide("recent-" + key + ".json"); }
fs::path find_path(const std::string &key) { return profile_dir() / to_wide("find-v3-" + key + ".json"); }
fs::path prefs_path() { return profile_dir() / L"preferences-v1.json"; }
fs::path settings_path() { return profile_dir() / L"settings-v1.json"; }
fs::path shelf_path() { return profile_dir() / L"shelf-v1.json"; }
fs::path locations_path() { return profile_dir() / L"locations-v1.json"; }
fs::path return_path() { return profile_dir() / L"return-v1.json"; }
fs::path icons_dir() { return profile_dir() / L"icons" / L"v1"; }

// ---------------- settings / prefs ----------------
Settings read_settings() {
    Settings s;
    std::string raw;
    if (!read_file(settings_path(), raw)) return s;
    try {
        J j = J::parse(raw);
        if (j.get("version") && j.at("version").integer() == 1) {
            if (auto *v = j.get("areaImages"); v && v->isBool()) s.areaImages = v->b;
            if (auto *v = j.get("verifyBytes"); v && v->isBool()) s.verifyBytes = v->b;
        }
    } catch (...) {}
    return s;
}
static J preference_document() {
    auto path = prefs_path();
    if (!fs::exists(path)) {
        J j = J::obj();
        j["version"] = 1;
        return j;
    }
    J j = J::parse(read_text(path));
    if (!j.get("version") || j.at("version").integer() != 1)
        throw std::runtime_error("阅读偏好格式不兼容，已保留原文件。");
    return j;
}
// Check for other reader windows once per selection, never per mouse move.
std::string AnnotationColors::initial(bool region, const char *fallback) {
    try {
        auto current=file_stamp(prefs_path());
        if (current!=stamp) {
            auto doc=preference_document();
            auto color=[&](const char *key) {
                auto v=doc.get(key);
                return v && v->isStr() && note_valid_color(v->s) ? v->s : std::string{};
            };
            text=color("textMarkColor");
            area=color("areaMarkColor");
            stamp=current;
        }
    } catch (...) {} // A preference read must never block selecting text.
    const auto &value=region?area:text;
    return value.empty()?fallback:value;
}
bool AnnotationColors::remember(bool region,const std::string &color) {
    if (!note_valid_color(color)) return false;
    auto &value=region?area:text;
    // The annotation is already committed. Keep it usable if preferences
    // cannot be updated, and retry on the next successful creation.
    value=color;
    try {
        FileLock lock(profile_dir()/L"writer-preferences.lock");
        auto doc=preference_document();
        const char *key=region?"areaMarkColor":"textMarkColor";
        if (auto v=doc.get(key); v && v->str()==color) return true;
        doc[key]=color;
        atomic_write(prefs_path(),doc.dump(-1));
        return true;
    } catch (...) { return false; }
}
Preferences read_preferences(const std::string &bookKey) {
    Preferences p;
    try {
        J j = preference_document();
        if (auto a = j.get("auto"); a && a->isBool()) p.autoPopup = a->b;
        if (auto e = j.get("eyeCare"); e && e->isBool()) p.eyeCare = e->b;
        if (auto r = j.get("remember"); r && r->isBool()) p.remember = r->b;
        if (auto books = j.get("maximizedBooks")) {
            auto v = books->get(bookKey);
            p.openMaximized = v && v->isBool() && v->b;
        }
    } catch (...) {}
    return p;
}
// Shelf and readers can run together. Merge only the changed setting under
// the same lock, including when a reader predates the latest shelf change.
void write_preference(bool Preferences::*field, bool value) {
    FileLock lock(profile_dir()/L"writer-preferences.lock");
    J j = preference_document();
    if (field == &Preferences::autoPopup) j["auto"] = value;
    else if (field == &Preferences::remember) j["remember"] = value;
    else if (field == &Preferences::eyeCare) j["eyeCare"] = value;
    else throw std::invalid_argument("未知的阅读偏好");
    atomic_write(prefs_path(), j.dump(-1));
}
void write_open_maximized(const std::string &bookKey, bool enabled) {
    if (!is_hex_lower(bookKey, 64)) throw std::invalid_argument("无法识别此书");
    FileLock lock(profile_dir()/L"writer-preferences.lock");
    J j = preference_document();
    if (j.has("maximizedBooks") && !j.at("maximizedBooks").isObj())
        throw std::runtime_error("窗口偏好格式异常，已保留原文件。");
    if (enabled) j["maximizedBooks"][bookKey] = true;
    else if (j.has("maximizedBooks")) {
        auto &books = j["maximizedBooks"];
        books.erase(bookKey);
        if (!books.size()) j.erase("maximizedBooks");
    }
    atomic_write(prefs_path(), j.dump(-1));
}

// ---------------- locations ----------------
static bool jequal(const J &a, const J &b) {
    if (a.t != b.t) {
        if (a.isNum() && b.isNum()) return a.num() == b.num();
        return false;
    }
    switch (a.t) {
        case J::Null: return true;
        case J::Bool: return a.b == b.b;
        case J::Int: return a.i == b.i;
        case J::Double: return a.d == b.d;
        case J::Str: return a.s == b.s;
        case J::Arr: { if (a.a.size() != b.a.size()) return false; for (size_t i = 0; i < a.a.size(); ++i) if (!jequal(a.a[i], b.a[i])) return false; return true; }
        case J::Obj: {
            if (a.o.size() != b.o.size()) return false;
            for (auto &kv : a.o) { const J *p = b.get(kv.first); if (!p || !jequal(kv.second, *p)) return false; }
            return true;
        }
    }
    return false;
}
static J stamp_json(const Stamp &s) {
    J a = J::arr(); a.push(J((long long)s.size)); a.push(J((long long)s.mtime_ns)); a.push(J((long long)s.ino));
    return a;
}
static bool parse_stamp(const J *j, Stamp &s) {
    if (!j || !j->isArr() || j->a.size() != 3) return false;
    if (!j->a[0].isInt() || !j->a[1].isInt() || !j->a[2].isInt()) return false;
    s.size = (uint64_t)j->a[0].i; s.mtime_ns = (uint64_t)j->a[1].i; s.ino = (uint64_t)j->a[2].i; s.dev = 0;
    return true;
}

void Locations::load() {
    std::lock_guard<std::mutex> g(mu);
    load_locked();
}
void Locations::load_locked() {
    if (loaded) return;
    loaded = true;
    std::string raw;
    if (!read_file(locations_path(), raw)) return;
    try {
        J j = J::parse(raw);
        if (!j.isObj() || j.at("version").integer() != 1) return;
        const J *booksj = j.get("books");
        if (!booksj || !booksj->isObj()) return;
        for (auto &kv : booksj->o) {
            try {
                const J &rec = kv.second;
                std::string key = rec.at("key").str();
                int count = (int)rec.at("count").integer();
                Stamp st;
                if (!is_hex_lower(key, 64) || count <= 0 || !parse_stamp(rec.get("stamp"), st)) continue;
                LocationRec lr; lr.key = key; lr.count = count; lr.stamp = st; lr.added = rec.at("added").num();
                books.emplace_back(kv.first, lr);
            } catch (...) {}
        }
    } catch (...) {}
}
void Locations::save() {
    std::lock_guard<std::mutex> g(mu);
    if (!loaded || !dirty) return;
    try {
        std::vector<size_t> idx(books.size());
        for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
        std::sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return books[a].second.added > books[b].second.added; });
        J root = J::obj(); root["version"] = 1;
        J bj = J::obj();
        for (size_t k = 0; k < idx.size() && k < 3000; ++k) {
            auto &kv = books[idx[k]];
            J rec = J::obj();
            rec["key"] = kv.second.key; rec["count"] = kv.second.count; rec["stamp"] = stamp_json(kv.second.stamp); rec["added"] = kv.second.added;
            bj[kv.first] = rec;
        }
        root["books"] = bj;
        ensure_dir(profile_dir());
        atomic_write(locations_path(), root.dump(-1, false));
        dirty = false;
    } catch (...) {}
}
void Locations::remember(const fs::path &path, const std::string &key, int count, const Stamp &stamp) {
    std::lock_guard<std::mutex> g(mu);
    if (!loaded) load_locked();
    std::string name = normcase_path(path);
    for (auto &kv : books) if (kv.first == name) {
        kv.second = {key, count, stamp, now_epoch()};
        dirty = true;
        return;
    }
    books.push_back({name, {key, count, stamp, now_epoch()}});
    dirty = true;
}
std::optional<LocationRec> Locations::get(const fs::path &path) {
    std::lock_guard<std::mutex> g(mu);
    if (!loaded) load_locked();
    std::string name = normcase_path(path);
    for (auto &kv : books) if (kv.first == name) return kv.second;
    return std::nullopt;
}
Locations &locations() {
    static Locations loc;
    return loc;
}

// ---------------- meta / identity ----------------
std::optional<Meta> read_meta(const fs::path &path, bool allowLegacyDisplay) {
    std::string raw;
    if (!read_file(meta_path(path), raw)) return std::nullopt;
    try {
        J j = J::parse(raw);
        Stamp st;
        if (!parse_stamp(j.get("stamp"), st)) return std::nullopt;
        Stamp cur = file_stamp(path);
        if ((!cur.changed && !allowLegacyDisplay) || !(cur == st)) return std::nullopt;
        // A sync tool may preserve file length and LastWriteTime after edits.
        // Legacy cache entries can still populate the shelf until first open.
        if (j.has("volume") && j.has("change")) {
            if (j.at("volume").integer()!=static_cast<long long>(cur.dev) ||
                j.at("change").integer()!=cur.changed) return std::nullopt;
        } else if (!allowLegacyDisplay) return std::nullopt;
        std::string key = j.at("key").str();
        const J *cj = j.get("count");
        if (!is_hex_lower(key, 64) || !cj || !cj->isInt() || cj->i <= 0) return std::nullopt;
        Meta m; m.stamp = cur; m.key = key; m.count = (int)cj->i;
        return m;
    } catch (...) { return std::nullopt; }
}
void remember_meta(const fs::path &path, const Stamp &stamp, const std::string &key, int count) {
    try {
        J j = J::obj(); j["stamp"] = stamp_json(stamp); j["key"] = key; j["count"] = count;
        j["volume"] = static_cast<long long>(stamp.dev); j["change"] = stamp.changed;
        atomic_write(meta_path(path), j.dump(-1));
    } catch (...) {}
    locations().remember(path, key, count, stamp);
}
std::optional<Meta> meta_for(const fs::path &path, bool strict, bool allowLegacyDisplay) {
    if (strict) return std::nullopt;
    auto found = read_meta(path,allowLegacyDisplay);
    if (found) {
        auto rec = locations().get(path);
        if (!rec || rec->key != found->key || rec->count != found->count) {
            try { locations().remember(path, found->key, found->count, file_stamp(path)); } catch (...) {}
        }
    }
    return found;
}
std::string hash_content(const fs::path &path) { return sha256_file(path); }

std::string make_cover_jpeg(const Img &cover, int quality) {
    std::string jpg;
    wic_encode_jpeg(cover, quality, jpg);
    return jpg;
}
void save_cover_cache(const std::string &key, const Img &fullCover) {
    // opening-v1 cache: full 1440/2304 JPEG quality 86 wrapped with sha256
    std::string fulljpg;
    if (wic_encode_jpeg(fullCover, 86, fulljpg) && fulljpg.size() < (6u << 20)) {
        verified_cache_write(opening_path(key), fulljpg);
    }
    // cover-v1: thumbnail <= 920x720, JPEG quality 88
    Img th = img_thumbnail(fullCover, 920, 720);
    std::string jpg;
    if (wic_encode_jpeg(th, 88, jpg)) {
        try { atomic_write(cover_path(key), jpg); } catch (...) {}
    }
}

BookIdentity inspect_pdf(const fs::path &path, bool strict, bool wantCover) {
    Stamp sig = file_stamp(path);
    if (!stamp_valid(sig)) throw std::runtime_error("找不到原文件，请重新选择。");
    auto cached = strict ? std::nullopt : meta_for(path, strict);
    if (cached && wantCover) {
        // Try the existing cover cache and a still-matching file stamp.
        std::string jpg;
        if (read_file(cover_path(cached->key), jpg)) {
            Img cover;
            if (wic_decode_first(jpg, cover) && cover.w > 0 && cover.w <= 920 && cover.h <= 720) {
                if (file_stamp(path).same_revision(sig)) return {cached->key, cached->count, cover, sig};
            }
        }
    }
    // Validate header and open the PDF.
    {
        std::ifstream input(path, std::ios::binary);
        std::string head(1029, 0);
        input.read(head.data(), head.size());
        if (!input.gcount()) throw std::runtime_error("无法访问文件，请检查读取权限。");
        if (head.find("%PDF-") == std::string::npos || head.find("%PDF-") > 1024)
            throw std::runtime_error("这不是有效的 PDF 文件。");
    }
    PdfDoc doc;
    doc.open(path);
    int count = doc.count();
    std::string key;
    if (cached && cached->count == count) key = cached->key;
    else {
        NamedMutex gate(L"Local\\PDFShelf.Identify." + to_wide(sha256_hex(normcase_path(path))), 750);
        auto valid = strict ? std::nullopt : read_meta(path);
        if (valid && valid->count == count) key = valid->key;
        else {
            key = sha256_file(path);
            if (!file_stamp(path).same_revision(sig)) throw std::runtime_error("文件刚刚发生变化，请重新选择。");
            remember_meta(path, sig, key, count);
        }
    }
    Img cover;
    if (wantCover) {
        std::string data;
        bool got = false;
        if (verified_cache_read(opening_path(key), 6u << 20, data) && data.size() > 4 &&
            (unsigned char)data[0] == 0xff && (unsigned char)data[1] == 0xd8) {
            if (wic_decode_first(data, cover)) got = true;
        }
        if (!got) {
            Img full = doc.render_cover();
            if (!full.empty()) {
                save_cover_cache(key, full);
                cover = img_thumbnail(full, 920, 720);
            }
        } else {
            cover = img_thumbnail(cover, 920, 720);
        }
    }
    if (!file_stamp(path).same_revision(sig)) throw std::runtime_error("文件刚刚发生变化，请重新选择。");
    return {key, count, cover, sig};
}

// ---------------- shelf books ----------------
static bool is_abs_pdf(const fs::path &p) {
    std::wstring w = p.native();
    if (w.size() < 3) return false;
    bool abs = (iswalpha(w[0]) && w[1] == L':' && (w[2] == L'\\' || w[2] == L'/')) ||
               (w.size() >= 2 && (w[0] == L'\\' || w[0] == L'/') && (w[1] == L'\\' || w[1] == L'/'));
    if (!abs) return false;
    std::wstring l = lower_wide(w);
    return l.size() >= 4 && l.compare(l.size() - 4, 4, L".pdf") == 0;
}
std::vector<fs::path> load_books(std::string *startup_note) {
    if (startup_note) startup_note->clear();
    std::vector<fs::path> books;
    std::string raw;
    if (!read_record(shelf_path(), raw)) return books;
    J data;
    bool parsed = true;
    try { data = J::parse(raw); } catch (...) { parsed = false; }
    if (!parsed || !data.isArr()) {
        fs::path backup;
        std::string stamp = time_text();
        for (int n = 1; n < 1000; ++n) {
            std::string name = "shelf-v1.json.corrupt-" + stamp + (n == 1 ? "" : "-" + std::to_string(n));
            fs::path cand = profile_dir() / to_wide(name);
            if (!file_exists(cand)) { backup = cand; break; }
        }
        try {
            if (backup.empty()) throw std::runtime_error("同名备份过多");
            if (!MoveFileW(shelf_path().c_str(), backup.c_str())) throw std::runtime_error("rename failed");
        } catch (...) {
            throw std::runtime_error("书架记录格式异常。");
        }
        if (startup_note) *startup_note = "书架记录已损坏，原文件已备份为：\n" + utf8(backup) + "\n本次以空书架启动，可重新添加 PDF。";
        return books;
    }
    std::unordered_set<std::wstring> seen;
    seen.reserve(data.a.size());
    size_t validCount = 0;
    for (auto &item : data.a) {
        if (!item.isStr()) continue;
        fs::path p = to_path(item.s);
        if (is_abs_pdf(p)) {
            if (seen.emplace(lower_wide(p.lexically_normal().native())).second) books.push_back(p);
            ++validCount;
        }
    }
    if (validCount != data.a.size()) {
        try { atomic_write(profile_dir() / to_wide("shelf-v1.bad-" + random_hex(6) + ".json"), raw); } catch (...) {}
        if (startup_note) *startup_note = books.empty() ? "书架记录异常，已备份。请先恢复书架记录，已暂停写入。" : "部分书架记录无效，已保留原始副本。请核对后再修改书架。";
    }
    return books;
}
void save_books(const std::vector<fs::path> &books) {
    ensure_dir(profile_dir());
    std::string raw;
    if (read_record(shelf_path(), raw)) {
        J data;
        bool ok = true;
        try { data = J::parse(raw); } catch (...) { ok = false; }
        if (!ok || !data.isArr()) throw std::runtime_error("请先从有效备份恢复异常书架记录");
        for (auto &v : data.a) {
            if (!v.isStr() || !is_abs_pdf(to_path(v.s))) throw std::runtime_error("请先从有效备份恢复异常书架记录");
        }
        atomic_write(shelf_path().parent_path() / L"shelf-v1.bak", raw);
    }
    J arr = J::arr();
    for (auto &b : books) arr.push(utf8(b));
    atomic_write(shelf_path(), arr.dump(2, false));
}

// ---------------- progress / recent / labels ----------------
static bool decode_progress(const std::string &raw, const std::string &key, int count, double &pos, J &doc) {
    try {
        J j = J::parse(raw);
        if (!j.isObj()) return false;
        if (j.at("book").str() != key || j.at("version").integer() != 2) return false;
        const J *p = j.get("position");
        if (!p || !p->isNum()) return false;
        double v = p->num(-1);
        if (!(v >= 0 && v < count)) return false;
        pos = v; doc = j;
        return true;
    } catch (...) { return false; }
}
int progress_page(const std::string &key, int count) {
    fs::path rec = position_path(key);
    for (fs::path f : {rec, fs::path(rec).replace_extension(".bak")}) {
        std::string raw;
        if (!read_file(f, raw)) continue;
        double pos = 0; J doc;
        if (decode_progress(raw, key, count, pos, doc)) return (int)pos + 1;
    }
    return 0;
}
RecentInfo recent_info(const std::string &key, int count) {
    RecentInfo info;
    int page = progress_page(key, count);
    info.page = page;
    std::string raw;
    if (read_file(recent_path(key), raw)) {
        try {
            J j = J::parse(raw);
            info.ts = j.at("opened").num(0);
            if (const J *p = j.get("path"); p && p->isStr()) info.active = to_path(p->s);
        } catch (...) {}
    }
    if (page) {
        auto st = file_stamp(position_path(key));
        if (stamp_valid(st)) info.ts = std::max(info.ts, (double)st.mtime_ns / 1e9);
        auto ld = read_labels(key, count);
        if (ld && page - 1 >= 0 && page - 1 < (int)ld->labels.size()) info.folio = ld->labels[page - 1];
    }
    return info;
}
void write_recent(const std::string &key, const fs::path &pdf) {
    try {
        J j = J::obj(); j["path"] = utf8(pdf); j["opened"] = now_epoch();
        atomic_write(recent_path(key), j.dump(-1, false));
    } catch (...) {}
}
void write_return_context(const fs::path &path, const std::string &term, double top, const fs::path &anchor, int offset) {
    J j = J::obj();
    j["path"] = utf8(path); j["term"] = term; j["top"] = top; j["anchor"] = utf8(anchor); j["offset"] = offset;
    try { atomic_write(return_path(), j.dump(-1, false)); } catch (...) {}
}

LabelData detect_labels(PdfDoc &doc, int count, const std::atomic<bool> *alive,
                        const std::atomic<uint64_t> *deferSamplesUntil) {
    LabelData out;
    std::vector<int> arr(count, 0);
    bool any = false;
    if (doc.has_page_labels()) {
        for (int i = 0; i < count; ++i) {
            if (alive && !alive->load()) throw std::runtime_error("已关闭");
            std::string s = trim_text(doc.page_label_raw(i));
            if (!s.empty() && s.size() <= 9) {
                bool digits = true;
                for (char c : s) if (c < '0' || c > '9') { digits = false; break; }
                if (digits) { int v = atoi(s.c_str()); if (v > 0) { arr[i] = v; any = true; } }
            }
        }
    }
    if (!any) {
        arr.clear();
        if (count >= 20) {
            std::vector<int> sample;
            for (int i = 1; i <= 40; ++i) {
                int idx = (int)std::lround((double)i * (count - 1) / 41.0);
                if (sample.empty() || sample.back() != idx) sample.push_back(idx);
            }
            std::vector<std::pair<int, int>> votes; // offset: hits, insertion order
            auto vote = [&](int off) {
                for (auto &v : votes) if (v.first == off) { v.second++; return; }
                votes.emplace_back(off, 1);
            };
            // Only speculative folio text sampling yields to input. The
            // document's explicit page labels and the voting rules are unchanged.
            auto samplePage = [&](int page) {
                if (deferSamplesUntil) {
                    auto limit=GetTickCount64()+350;
                    for (;;) {
                        if (alive && !alive->load()) throw std::runtime_error("已关闭");
                        auto now=GetTickCount64();
                        if (now>=limit || now>=deferSamplesUntil->load(std::memory_order_relaxed)) break;
                        sleep_ms(15);
                    }
                }
                return doc.folio_numbers(page);
            };
            for (int i : sample) {
                if (alive && !alive->load()) throw std::runtime_error("已关闭");
                for (int n : samplePage(i)) {
                    int off = i + 1 - n;
                    if (0 <= off && off < count) vote(off);
                }
            }
            if (!votes.empty()) {
                size_t best = 0;
                for (size_t k = 1; k < votes.size(); ++k) if (votes[k].second > votes[best].second) best = k;
                int off = votes[best].first, hits = votes[best].second;
                int runner = 0;
                for (auto &v : votes) if (v.first != off) runner = std::max(runner, v.second);
                if (hits > (int)sample.size() / 2 && hits > runner) {
                    int end = 0;
                    for (int i = count - 1; i > std::max(-1, count - 10); --i) {
                        auto nums = samplePage(i);
                        if (std::find(nums.begin(), nums.end(), i + 1 - off) != nums.end()) { end = i + 1; break; }
                    }
                    if (end) {
                        arr.assign(count, 0);
                        int nonnull = 0;
                        for (int n = 1; n <= count; ++n) {
                            if (off + 1 <= n && n <= end) { arr[n - 1] = n - off; ++nonnull; }
                        }
                        if (nonnull < 20) arr.clear();
                    }
                }
            }
        }
    }
    out.labels = arr;
    for (int v : arr) if (v) out.printed++;
    return out;
}
std::optional<LabelData> read_labels(const std::string &key, int count) {
    std::string raw;
    if (!read_file(labels_path(key), raw)) return std::nullopt;
    try {
        J j = J::parse(raw);
        if (!j.isObj() || j.at("version").integer() != 1 || j.at("book").str() != key || j.at("algorithm").integer() != 1) return std::nullopt;
        const J *lv = j.get("labels");
        if (!lv || !lv->isArr() || (int)lv->a.size() != count) return std::nullopt;
        LabelData d; d.labels.resize(count, 0);
        for (int i = 0; i < count; ++i) {
            const J &v = lv->a[i];
            if (v.isNull()) d.labels[i] = 0;
            else if (v.isInt() && v.i > 0) { d.labels[i] = (int)v.i; d.printed++; }
            else return std::nullopt;
        }
        return d;
    } catch (...) { return std::nullopt; }
}
void save_labels(const std::string &key, const std::string &signature, const LabelData &data) {
    try {
        J j = J::obj();
        j["version"] = 1; j["book"] = key; j["algorithm"] = 1; j["signature"] = signature;
        J arr = J::arr();
        for (int v : data.labels) { if (v) arr.push(v); else arr.push(nullptr); }
        j["labels"] = arr; j["printed"] = data.printed;
        atomic_write(labels_path(key), j.dump(-1, false));
    } catch (...) {}
}

// ---------------- reading path / progress ----------------
static const std::vector<std::string> REASONS = {"阅读", "目录", "书签", "链接", "批注", "搜索", "页码", "缩略图", "滚动条", "首页", "末页"};
static std::string valid_reason(const std::string &r) {
    return std::find(REASONS.begin(), REASONS.end(), r) != REASONS.end() ? r : "阅读";
}
std::optional<ViewState> clean_view_json(const J &v) {
    if (!v.isObj()) return std::nullopt;
    const J *z = v.get("z"), *u = v.get("u");
    if (!z || !z->isInt() || z->i < 40 || z->i > 300 || !u || !u->isNum()) return std::nullopt;
    double uu = u->num(-1);
    if (!(uu >= 0 && uu <= 1)) return std::nullopt;
    ViewState vs; vs.z = (int)z->i; vs.u = uu; return vs;
}
bool same_stop(const Stop &a, const Stop &b) {
    return a.z == b.z && std::abs(a.p - b.p) < 0.0008 && std::abs(a.u - b.u) < 0.001;
}
static Stop compact_stop(const Stop &v, const std::string &reason) {
    Stop s; s.p = v.p; s.u = v.u; s.z = v.z; s.reason = valid_reason(reason); return s;
}
static void push_stop(std::vector<Stop> &stack, const Stop &v) {
    if (stack.empty() || !same_stop(stack.back(), v)) {
        stack.push_back(v);
        if (stack.size() > 64) stack.erase(stack.begin(), stack.end() - 64);
    }
}
void ReadingPath::load(const J *nav) {
    past.clear(); future.clear(); reason = "阅读";
    if (!nav || !nav->isObj()) return;
    try {
        if (!nav->get("v") || nav->at("v").integer() != 1) return;
        auto loadStack = [&](const char *name, std::vector<Stop> &out) {
            const J *rows = nav->get(name);
            if (!rows || !rows->isArr()) return;
            size_t start = rows->a.size() > 64 ? rows->a.size() - 64 : 0;
            for (size_t i = start; i < rows->a.size(); ++i) {
                const J &item = rows->a[i];
                if (!item.isObj()) continue;
                auto view = clean_view_json(item);
                const J *pj = item.get("p");
                if (!view || !pj || !pj->isNum()) continue;
                double p = pj->num(-1);
                if (!(p >= 0 && p < 1000000)) continue;
                Stop s; s.p = p; s.u = view->u; s.z = view->z;
                s.reason = valid_reason(item.get("reason") ? item.at("reason").str() : "阅读");
                push_stop(out, s);
            }
        };
        loadStack("past", past);
        loadStack("future", future);
        if (const J *rj = nav->get("reason"); rj && rj->isStr()) reason = valid_reason(rj->s);
    } catch (...) { past.clear(); future.clear(); }
}
J ReadingPath::snapshot() const {
    J j = J::obj(); j["v"] = 1;
    auto dump = [](const std::vector<Stop> &st) {
        J a = J::arr();
        for (auto &s : st) {
            J o = J::obj(); o["p"] = s.p; o["u"] = s.u; o["z"] = s.z; o["reason"] = s.reason;
            a.push(o);
        }
        return a;
    };
    j["past"] = dump(past); j["future"] = dump(future); j["reason"] = reason;
    return j;
}
bool ReadingPath::record(const Stop &before, const Stop &after, const std::string &why) {
    if (same_stop(before, after)) return false;
    push_stop(past, compact_stop(before, reason));
    future.clear();
    reason = valid_reason(why);
    return true;
}
std::vector<Stop> ReadingPath::targets(const Stop &view, bool forward) const {
    std::vector<Stop> out;
    Stop cur = view;
    const auto &src = forward ? future : past;
    for (auto it = src.rbegin(); it != src.rend(); ++it) {
        if (!same_stop(cur, *it)) { out.push_back(*it); cur = *it; }
    }
    return out;
}
std::optional<Stop> ReadingPath::travel(Stop &view, bool forward, int steps) {
    auto &src = forward ? future : past;
    auto &dst = forward ? past : future;
    std::optional<Stop> result;
    while (!src.empty() && steps > 0) {
        Stop item = src.back(); src.pop_back();
        if (same_stop(view, item)) continue;
        push_stop(dst, compact_stop(view, reason));
        result = view = item;
        reason = item.reason;
        steps--;
    }
    if (result) return result;
    return std::nullopt;
}
ResumeState read_resume(const std::string &key, int count, bool useRememberedView) {
    ResumeState st;
    fs::path p = position_path(key), b = fs::path(p).replace_extension(".bak");
    bool bad = false;
    bool got = false;
    std::string savedRaw;
    for (int which = 0; which < 2; ++which) {
        fs::path file = which == 0 ? p : b;
        std::string raw;
        bool exists = read_file(file, raw);
        if (!exists && !which) {
            DWORD e = GetLastError();
            if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) {
                st.busy = true;
                st.warning = "正在等待阅读进度，暂不写入";
                return st;
            }
        }
        if (which == 0) {
            st.expected_exists = exists;
            if (exists) st.expected = raw;
        }
        if (!exists) continue;
        double pos = 0; J doc;
        if (decode_progress(raw, key, count, pos, doc)) {
            st.position = pos;
            st.raw = raw;
            st.warning = which == 1 ? "已恢复上一次有效进度" : "";
            if (useRememberedView) {
                if (const J *vj = doc.get("view")) {
                    auto cv = clean_view_json(*vj);
                    if (cv) { st.view.has = true; st.view.z = cv->z; st.view.u = cv->u; }
                }
            }
            if (const J *nj = doc.get("navigation")) { st.navigation = *nj; st.hasNavigation = true; }
            got = true;
            break;
        } else {
            bad = true;
        }
    }
    if (!got) {
        st.position = 0;
        st.warning = bad ? "进度无法读取，已打开首页" : "";
    }
    return st;
}
J read_nav_for_view(const std::string &raw) {
    try { J j = J::parse(raw); if (const J *n = j.get("navigation")) return *n; } catch (...) {}
    return J();
}
bool store_progress(const std::string &key, int count, const fs::path &pdf, const Stamp &atOpen,
                    bool expected_exists, const std::string &expected, double position, int z, double u,
                    const J *navigation, long long seq, std::string &newExpected, bool &newExpectedExists) {
    if (!file_stamp(pdf).same_revision(atOpen)) return false;
    if (!atOpen.changed && hash_content(pdf)!=key) return false;
    FileLock lock(profile_dir() / to_wide("writer-" + key + ".lock"), 10, 30);
    fs::path p = position_path(key), b = fs::path(p).replace_extension(".bak");
    std::string old; bool oldExists = read_record(p, old);
    if (oldExists != expected_exists || (oldExists && old != expected)) return false;
    bool hasOldNavigation = false; J oldNavigation;
    if (oldExists) {
        double prev = 0; J prior;
        if (!decode_progress(old, key, count, prev, prior)) {
            try { atomic_write(profile_dir() / to_wide("damaged-" + random_hex(6) + ".json"), old, true); } catch (...) {}
        } else {
            const J *navOld = prior.get("navigation");
            if (navigation == nullptr && navOld) { oldNavigation = *navOld; hasOldNavigation = true; }
            if (const J *viewOld = prior.get("view")) {
                auto cv = clean_view_json(*viewOld);
                bool sameView = cv && cv->z == z && std::abs(cv->u - u) < 1e-12;
                const J *useNav = navigation ? navigation : (hasOldNavigation ? &oldNavigation : nullptr);
                if (prev == position && sameView) {
                    const J *navPrev = prior.get("navigation");
                    bool sameNav = (useNav == nullptr && navPrev == nullptr) || (useNav && navPrev && jequal(*useNav, *navPrev));
                    if (sameNav) { newExpected = old; newExpectedExists = true; return true; }
                }
            }
            if (prev != position) {
                try { atomic_write(b, old, true); } catch (...) {}
            }
        }
    }
    if (!file_stamp(pdf).same_revision(atOpen)) return false;
    J rec = J::obj();
    rec["version"] = 2; rec["book"] = key; rec["position"] = position;
    J view = J::obj(); view["z"] = z; view["u"] = u; rec["view"] = view;
    rec["page"] = (int)position + 1; rec["seq"] = seq; rec["updated"] = now_epoch();
    if (navigation) rec["navigation"] = *navigation;
    else if (hasOldNavigation) rec["navigation"] = oldNavigation;
    std::string data = rec.dump(-1, false);
    try {
        atomic_write(p, data, true);
    } catch (...) { return false; }
    newExpected = data; newExpectedExists = true;
    return true;
}

// ---------------- bookmarks ----------------
static std::vector<Bookmark> read_marks_record(const fs::path &file, int currentCount, const std::string &currentKey, std::string &raw) {
    std::vector<Bookmark> out;
    if (!read_record(file, raw)) return out;
    J arr = J::parse(raw);
    if (!arr.isArr()) throw std::runtime_error("Invalid bookmarks");
    std::string fname = utf8(file.filename());
    for (const J &x : arr.a) {
        if (!x.isObj()) throw std::runtime_error("Invalid bookmarks");
        for (const char *k : {"name", "id", "p", "z", "u", "path", "book", "label"}) if (!x.has(k)) throw std::runtime_error("Invalid bookmarks");
        Bookmark m;
        if (!x.at("id").isStr() || !x.at("book").isStr() || !x.at("name").isStr() || !x.at("path").isStr() || !x.at("label").isStr()) throw std::runtime_error("Invalid bookmark");
        m.id = x.at("id").s; m.book = x.at("book").s; m.name = x.at("name").s; m.path = x.at("path").s; m.label = x.at("label").s;
        if (!is_hex_lower(m.book, 64)) throw std::runtime_error("Invalid bookmark");
        if (fname != "marks-v1-" + m.book + ".json") throw std::runtime_error("Invalid bookmark");
        if (!x.at("p").isNum() || !x.at("z").isInt() || !x.at("u").isNum()) throw std::runtime_error("Invalid bookmark");
        m.p = x.at("p").num(-1); m.z = (int)x.at("z").i; m.u = x.at("u").num(-1);
        double lim = (file == marks_path(currentKey)) ? currentCount : 1000000;
        if (!(m.p >= 0 && m.p < lim)) throw std::runtime_error("Invalid bookmark");
        if (m.z < 40 || m.z > 300 || !(m.u >= 0 && m.u <= 1)) throw std::runtime_error("Invalid bookmark");
        out.push_back(std::move(m));
    }
    return out;
}
std::vector<Bookmark> read_marks_file(const fs::path &file, int currentCount, const std::string &currentKey) {
    std::string raw;
    return read_marks_record(file,currentCount,currentKey,raw);
}
std::vector<Bookmark> bookmarks_for(const std::string &key, int count) {
    try { return read_marks_file(marks_path(key), count, key); } catch (...) { return {}; }
}
bool change_mark(MarkOp op, const std::string &markId, const std::string &name, double p, int z, double u,
                 const fs::path &pdf, const std::string &bookTitle, const std::string &key, int count, const Bookmark *expected) {
    FileLock lock(profile_dir() / to_wide("writer-" + key + ".lock"), 10, 30);
    fs::path file = marks_path(key);
    std::string raw;
    std::vector<Bookmark> items = read_marks_record(file, count, key, raw);
    std::string nm = trim_text(name);
    if (op != MarkOp::Remove && nm.empty()) throw std::runtime_error("书签名称不能为空");
    if (pdf_utf32(nm).size() > 90) throw std::runtime_error("书签名称过长");
    if (op == MarkOp::Add) {
        if (!(p >= 0 && p < count) || !(u >= 0 && u <= 1) || z < 40 || z > 300) throw std::runtime_error("Invalid bookmark");
        for (auto &t : items) if (std::abs(t.p - p) < 0.0001 && t.z == z && std::abs(t.u - u) < 0.001) return false;
        Bookmark m; m.id = random_hex(16); m.book = key; m.path = utf8(pdf); m.label = bookTitle;
        m.name = nm; m.p = p; m.z = z; m.u = u;
        items.insert(items.begin(), m);
    } else {
        auto it = std::find_if(items.begin(), items.end(), [&](const Bookmark &b) { return b.id == markId; });
        if (it == items.end()) throw std::runtime_error("书签不存在");
        if (expected && (it->name != expected->name || it->p != expected->p || it->z != expected->z || it->u != expected->u))
            throw std::runtime_error("书签已变化，请刷新后再试");
        if (op == MarkOp::Remove) items.erase(it);
        else it->name = nm;
    }
    if (!raw.empty()) atomic_write(fs::path(file).replace_extension(".bak"), raw, true);
    J arr = J::arr();
    for (auto &m : items) {
        J o = J::obj();
        o["id"] = m.id; o["book"] = m.book; o["path"] = m.path; o["label"] = m.label;
        o["name"] = m.name; o["p"] = m.p; o["z"] = m.z; o["u"] = m.u;
        arr.push(o);
    }
    atomic_write(file, arr.dump(-1, false), true);
    return true;
}

// ---------------- search cache / trim / tickets ----------------
std::optional<std::vector<std::string>> load_text_index(const std::string &key, int count) {
    // Older caches discarded original spacing, punctuation and case.
    try {
        auto path=find_path(key);
        if (is_reparse(path) || !file_exists(path) || fs::file_size(path)>(32u<<20)) return std::nullopt;
        auto j=J::parse(read_text(path));
        if (!j.isArr() || (int)j.a.size()!=count) return std::nullopt;
        std::vector<std::string> out;
        out.reserve(count);
        for (auto &s:j.a) {
            if (!s.isStr()) return std::nullopt;
            out.push_back(std::move(s.s));
        }
        return out;
    } catch (...) { return std::nullopt; }
}
void save_text_index(const std::string &key, const std::vector<std::string> &pages) {
    try {
        J arr = J::arr();
        for (auto &s : pages) arr.push(s);
        std::string raw = arr.dump(-1, false);
        if (raw.size() < (32u << 20)) atomic_write(find_path(key), raw);
    } catch (...) {}
}
void trim_cache(const std::string &currentKey) {
    try {
        struct F { long long mtime; uint64_t size; fs::path p; std::string name; };
        std::vector<F> files; uint64_t total = 0;
        const uint64_t LIMIT = 768ULL * 1024 * 1024;
        for (auto &p : list_dir(profile_dir())) {
            if (is_reparse(p) || !file_exists(p)) continue;
            std::string n = utf8(p.filename());
            bool allowed = false;
            if ((n.rfind("find-v1-", 0) == 0 || n.rfind("find-v2-", 0) == 0 || n.rfind("find-v3-", 0) == 0) && n.size() == 8 + 64 + 5) allowed = is_hex_lower(n.substr(8, 64), 64);
            else if (n.rfind("glance-v1-", 0) == 0 || n.rfind("opening-v1-", 0) == 0 || n.rfind("layout-v1-", 0) == 0 || n.rfind("page-cache-v2-", 0) == 0) allowed = true;
            else if (n.rfind("pdfjs-", 0) == 0) allowed = true;
            if (!allowed) continue;
            Stamp st = file_stamp(p);
            if (!stamp_valid(st)) continue;
            files.push_back({(long long)(st.mtime_ns / 1000000000ULL), st.size, p, n});
            total += st.size;
        }
        std::sort(files.begin(), files.end(), [](const F &a, const F &b) { return a.mtime < b.mtime; });
        double cutoff = now_epoch() - 30 * 86400;
        for (auto &f : files) {
            if (total <= LIMIT) break;
            if (f.name.find(currentKey) != std::string::npos || f.mtime > cutoff) continue;
            if (file_exists(f.p)) { remove_file(f.p); total -= std::min(total, f.size); }
        }
    } catch (...) {}
}
void write_ticket_ready(const std::string &ticket, DWORD pid) {
    if (!is_hex_lower(ticket, 32)) return;
    try { atomic_write(profile_dir() / to_wide("ready-" + ticket), std::to_string(pid)); } catch (...) {}
}
void write_visit_pending(const std::string &key, const std::string &markId) {
    try {
        J j = J::obj(); j["id"] = markId; j["at"] = now_epoch();
        atomic_write(profile_dir() / to_wide("visit-" + key + ".json"), j.dump(-1, false));
    } catch (...) {}
}
std::optional<std::string> read_visit_pending(const std::string &key) {
    std::string raw;
    if (!read_file(profile_dir() / to_wide("visit-" + key + ".json"), raw)) return std::nullopt;
    try {
        J j = J::parse(raw);
        double at = j.at("at").num(0);
        std::string id = j.at("id").str();
        if (now_epoch() - at >= 0 && now_epoch() - at < 20 && !id.empty()) return id;
    } catch (...) {}
    return std::nullopt;
}
