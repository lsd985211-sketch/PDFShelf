#include "notes.h"
#include "sqlite.h"
#include "pdf.h"
#include "img.h"
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <regex>
#include <sstream>
#include <cstdio>

static const char *PHOTO_EXT[] = {"jpg", "png", "gif", "webp", "avif", "bmp", "ico", "tif"};
static const char *PHOTO_MIME_ARR[] = {"image/jpeg", "image/png", "image/gif", "image/webp", "image/avif", "image/bmp", "image/x-icon", "image/tiff"};
static std::string photo_mime(const std::string &ext) {
    for (int i = 0; i < 8; ++i) if (ext == PHOTO_EXT[i]) return PHOTO_MIME_ARR[i];
    return {};
}
static bool valid_photo_ext(const std::string &ext) { return !photo_mime(ext).empty(); }
static bool ext_from_format(const std::string &fmt, std::string &ext) {
    if (fmt == "JPEG") ext = "jpg"; else if (fmt == "PNG") ext = "png"; else if (fmt == "GIF") ext = "gif";
    else if (fmt == "WEBP") ext = "webp"; else if (fmt == "AVIF") ext = "avif"; else if (fmt == "BMP") ext = "bmp";
    else if (fmt == "ICO") ext = "ico"; else if (fmt == "TIFF" || fmt == "TIF") ext = "tif"; else return false;
    return true;
}
static int utf8_count(const std::string &s) {
    int n = 0;
    for (unsigned char c : s) if ((c & 0xc0) != 0x80) ++n;
    return n;
}
static bool text_ok(const std::string &s, int limit) {
    if (utf8_count(s) > limit) return false;
    if (s.find('\0') != std::string::npos) return false;
    return true;
}
static std::string trim_ws(const std::string &s) { return trim_text(s); }
static bool all_utf8_valid(const std::string &s) {
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        int n = 0;
        if (c < 0x80) n = 1; else if ((c & 0xe0) == 0xc0) n = 2; else if ((c & 0xf0) == 0xe0) n = 3; else if ((c & 0xf8) == 0xf0) n = 4; else return false;
        if (i + n > s.size()) return false;
        for (int k = 1; k < n; ++k) if (((unsigned char)s[i + k] & 0xc0) != 0x80) return false;
        i += n;
    }
    return true;
}

bool note_valid_color(const std::string &n) { return n == "gold" || n == "mint" || n == "sky" || n == "rose"; }
bool note_valid_kind(const std::string &k) { return k == "highlight" || k == "line" || k == "area"; }
bool note_color_rgb(const std::string &name, double *rgb) {
    if (name == "gold") { rgb[0] = 1; rgb[1] = .81; rgb[2] = .19; return true; }
    if (name == "mint") { rgb[0] = .23; rgb[1] = .82; rgb[2] = .57; return true; }
    if (name == "sky") { rgb[0] = .24; rgb[1] = .66; rgb[2] = 1; return true; }
    if (name == "rose") { rgb[0] = 1; rgb[1] = .47; rgb[2] = .48; return true; }
    return false;
}
std::vector<std::array<double, 4>> line_boxes(const std::vector<std::array<double, 4>> &boxes) { return pdf_line_boxes4(boxes); }

// ---------------- validation ----------------
std::string NoteStore::validate_payload(const NotePayload &in) const {
    if (!note_valid_kind(in.kind) || !note_valid_color(in.color)) throw std::runtime_error("Invalid annotation");
    bool area = in.kind == "area";
    if (in.filled && !area) throw std::runtime_error("Invalid annotation");
    if (!text_ok(in.quote, 100000) || !text_ok(in.note, 12000)) throw std::runtime_error("Invalid annotation");
    if (!all_utf8_valid(in.quote) || !all_utf8_valid(in.note)) throw std::runtime_error("Invalid annotation");
    if (!area && trim_ws(in.quote).empty()) throw std::runtime_error("Invalid annotation");
    if (!text_ok(in.prefix, 100) || !text_ok(in.suffix, 100)) throw std::runtime_error("Invalid annotation");
    if (in.parts.empty() || (int)in.parts.size() > std::min(count, 100)) throw std::runtime_error("Invalid annotation");
    int last = 0, total = 0;
    for (auto &part : in.parts) {
        if (!(part.page > last && part.page <= count)) throw std::runtime_error("Invalid annotation");
        last = part.page;
        if (part.boxes.empty()) throw std::runtime_error("Invalid annotation");
        total += (int)part.boxes.size();
        if (area ? (part.boxes.size() != 1) : (total > 5000)) throw std::runtime_error("Invalid annotation");
        for (auto &b : part.boxes) {
            for (double v : b) if (!(v >= 0 && v <= 1) || !std::isfinite(v)) throw std::runtime_error("Invalid annotation");
            if (!(b[2] > b[0] && b[3] > b[1])) throw std::runtime_error("Invalid annotation");
        }
    }
    return {};
}

// ---------------- store helpers ----------------
static std::string boxes_json(const std::vector<std::array<double, 4>> &boxes) {
    J arr = J::arr();
    for (auto &b : boxes) { J r = J::arr(); for (double v : b) r.push(v); arr.push(r); }
    return arr.dump(-1, false);
}
static std::vector<std::array<double, 4>> boxes_from_json(const std::string &raw) {
    std::vector<std::array<double, 4>> out;
    try {
        J j = J::parse(raw);
        if (j.isArr()) for (auto &r : j.a) {
            if (r.isArr() && r.a.size() == 4) out.push_back({r.a[0].num(), r.a[1].num(), r.a[2].num(), r.a[3].num()});
        }
    } catch (...) {}
    return out;
}
static void ensure_photo_table(Db &db) {
    db.exec("CREATE TABLE IF NOT EXISTS photos(id TEXT REFERENCES notes(id) ON DELETE CASCADE, digest TEXT, slot INTEGER, ext TEXT, size INTEGER, data BLOB NOT NULL, thumb BLOB NOT NULL, frames INTEGER NOT NULL DEFAULT 1, PRIMARY KEY(id,digest))");
}
static void exec_schema(Db &db) {
    db.exec("PRAGMA foreign_keys=ON");
    db.exec("CREATE TABLE IF NOT EXISTS identity(book TEXT PRIMARY KEY)");
    db.exec("CREATE TABLE IF NOT EXISTS notes(id TEXT PRIMARY KEY, rev TEXT NOT NULL, kind TEXT, color TEXT, quote TEXT, note TEXT, prefix TEXT, suffix TEXT, first INTEGER, last INTEGER, x REAL, y REAL, created REAL, updated REAL)");
    db.exec("CREATE TABLE IF NOT EXISTS parts(id TEXT REFERENCES notes(id) ON DELETE CASCADE, page INTEGER, boxes TEXT NOT NULL, PRIMARY KEY(page,id))");
    db.exec("CREATE INDEX IF NOT EXISTS by_note ON parts(id,page)");
    ensure_photo_table(db);
}
static bool table_exists(Db &db, const char *name) {
    Stmt q(db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?");
    q.bind(1, std::string(name));
    return q.step();
}
bool NoteStore::has_frames() {
    if (!exists()) return false;
    try {
        Db db(path, true, false);
        Stmt q(db, "PRAGMA table_info(photos)");
        while (q.step()) if (q.text(1) == "frames") return true;
    } catch (...) {}
    return false;
}
// An optional child table keeps older databases readable without write-time
// migration on open. Changes share the annotation revision and transaction.
static void set_star(Db &db, const std::string &id, bool star) {
    if (star) db.exec("CREATE TABLE IF NOT EXISTS note_stars(id TEXT PRIMARY KEY REFERENCES notes(id) ON DELETE CASCADE)");
    else if (!table_exists(db,"note_stars")) return;
    Stmt q(db,star ? "INSERT OR IGNORE INTO note_stars VALUES(?)" : "DELETE FROM note_stars WHERE id=?");
    q.bind(1,id); q.step();
}
// Keep old area outlines and legacy readers compatible. No writes on open.
static void set_area_fill(Db &db, const std::string &id, bool filled) {
    if (filled) db.exec("CREATE TABLE IF NOT EXISTS note_area_fills(id TEXT PRIMARY KEY REFERENCES notes(id) ON DELETE CASCADE)");
    else if (!table_exists(db,"note_area_fills")) return;
    Stmt q(db,filled ? "INSERT OR IGNORE INTO note_area_fills VALUES(?)" : "DELETE FROM note_area_fills WHERE id=?");
    q.bind(1,id); q.step();
}
static void attach_note_metadata(Db &db, std::vector<Note> &items) {
    if (items.empty()) return;
    bool photosTable = table_exists(db, "photos");
    bool frames = false;
    if (photosTable) {
        Stmt q(db, "PRAGMA table_info(photos)");
        while (q.step()) if (q.text(1) == "frames") frames = true;
    }
    std::map<std::string, size_t> idx;
    for (size_t i = 0; i < items.size(); ++i) idx[items[i].id] = i;
    for (auto &v : items) { v.photos.clear(); v.url = link_target(v.memo ? v.note : (v.hasPeek ? v.peek : "")); }
    if (table_exists(db,"note_stars")) {
        Stmt stars(db,"SELECT id FROM note_stars");
        while (stars.step()) {
            auto it=idx.find(stars.text(0));
            if (it!=idx.end()) items[it->second].starred=true;
        }
    }
    if (table_exists(db,"note_area_fills")) {
        Stmt fills(db,"SELECT id FROM note_area_fills");
        while (fills.step()) {
            auto it=idx.find(fills.text(0));
            if (it!=idx.end()) items[it->second].filled=true;
        }
    }
    if (!photosTable) return;
    Stmt q(db, "SELECT id,digest,ext,size," + std::string(frames ? "frames" : "1") + " FROM photos ORDER BY id,slot");
    while (q.step()) {
        std::string id = q.text(0);
        auto it = idx.find(id);
        if (it == idx.end()) continue;
        auto &v = items[it->second];
        PhotoMeta p;
        p.hash = q.text(1); p.ext = q.text(2); p.size = q.integer(3); p.frames = q.integer(4);
        if (!is_hex_lower(id, 32) || id.size() != 32) throw std::runtime_error("Invalid annotation");
        if (!is_hex_lower(p.hash, 64) || !valid_photo_ext(p.ext) || !(p.size > 0 && p.size <= 12 * 1024 * 1024)) throw std::runtime_error("Invalid annotation");
        long long sum = p.size; for (auto &x : v.photos) sum += x.size;
        if (v.photos.size() >= 4 || sum > 12 * 1024 * 1024) throw std::runtime_error("Invalid annotation");
        v.photos.push_back(p);
    }
}
void NoteStore::decorate(std::vector<Note> &items, bool withSource) {
    if (withSource) for (auto &v : items) v.source = utf8(path);
    if (!exists()) {
        for (auto &v : items) { v.photos.clear(); v.url = link_target(v.memo ? v.note : ""); }
        return;
    }
    Db db(path, true, false);
    Stmt idq(db, "SELECT book FROM identity");
    if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
    attach_note_metadata(db, items);
}
static Note row_to_note(Stmt &q) {
    // SELECT id,kind,color,quote,note,prefix,suffix,first,last,x,y,created,updated,rev
    Note n;
    n.id = q.text(0); n.kind = q.text(1); n.color = q.text(2); n.quote = q.text(3); n.note = q.text(4);
    n.prefix = q.text(5); n.suffix = q.text(6); n.first = q.integer(7); n.last = q.integer(8);
    n.x = q.dbl(9); n.y = q.dbl(10); n.created = q.dbl(11); n.updated = q.dbl(12); n.rev = q.text(13);
    n.memo = true;
    return n;
}
static const char *NOTE_COLS = "id,kind,color,quote,note,prefix,suffix,first,last,x,y,created,updated,rev";
static Note one_note(Db &db, const std::string &key) {
    Stmt q(db, std::string("SELECT ") + NOTE_COLS + " FROM notes WHERE id=?");
    q.bind(1, key);
    if (!q.step()) throw std::runtime_error("Conflict");
    Note n = row_to_note(q);
    Stmt pq(db, "SELECT page,boxes FROM parts WHERE id=? ORDER BY page");
    pq.bind(1, key);
    while (pq.step()) {
        NotePart p; p.page = pq.integer(0);
        auto boxes = boxes_from_json(pq.text(1));
        // Keep stored coords as-is (required for lossless round trip).
        p.boxes = boxes;
        n.parts.push_back(p);
    }
    std::vector<Note> one{n};
    attach_note_metadata(db, one);
    n = one[0];
    return n;
}

NoteStore::NoteStore(const fs::path &profile, const std::string &b, int c) : path(profile / to_wide("annotations-v1-" + b + ".sqlite3")), book(b), count(c) {}

std::pair<int, std::vector<int>> NoteStore::summary() {
    if (!exists()) return {0, {}};
    Db db(path, true, false);
    Stmt idq(db, "SELECT book FROM identity");
    if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
    Stmt cq(db, "SELECT count(*) FROM notes");
    int n = cq.step() ? cq.integer(0) : 0;
    std::vector<int> pages;
    Stmt pq(db, "SELECT DISTINCT page FROM parts ORDER BY page");
    while (pq.step()) pages.push_back(pq.integer(0));
    return {n, pages};
}
std::vector<Note> NoteStore::read_list() {
    std::vector<Note> out;
    if (!exists()) return out;
    Db db(path, true, false);
    Stmt idq(db, "SELECT book FROM identity");
    if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
    Stmt q(db, std::string("SELECT ") + NOTE_COLS + " FROM notes ORDER BY first,y,created,id");
    while (q.step()) out.push_back(row_to_note(q));
    attach_note_metadata(db, out);
    return out;
}
std::vector<PageNote> NoteStore::read_page(int page) {
    std::vector<PageNote> out;
    DWORD attributes=GetFileAttributesW(path.c_str());
    if (attributes==INVALID_FILE_ATTRIBUTES) {
        if (GetLastError()==ERROR_FILE_NOT_FOUND) return out;
        throw std::runtime_error("批注库暂不可用");
    }
    Db db(path, true, false);
    db.busy_timeout(50);
    Stmt idq(db, "SELECT book FROM identity");
    if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
    const std::string media = table_exists(db,"photos") ? " OR EXISTS(SELECT 1 FROM photos f WHERE f.id=n.id)" : "";
    const std::string fill=table_exists(db,"note_area_fills") ? "EXISTS(SELECT 1 FROM note_area_fills f WHERE f.id=n.id)" : "0";
    const std::string star=table_exists(db,"note_stars") ? "EXISTS(SELECT 1 FROM note_stars s WHERE s.id=n.id)" : "0";
    Stmt q(db, "SELECT n.id,n.kind,n.color,p.boxes,(length(trim(n.note))>0" + media + "), substr(CASE WHEN length(trim(n.note))>0 THEN n.note ELSE n.quote END,1,4097),"+star+","+fill+" FROM parts p JOIN notes n ON n.id=p.id WHERE p.page=? ORDER BY n.updated");
    q.bind(1, page);
    while (q.step()) {
        PageNote pn;
        pn.id = q.text(0); pn.kind = q.text(1); pn.color = q.text(2);
        pn.boxes = line_boxes(boxes_from_json(q.text(3)));
        pn.starred=q.integer(6)!=0;
        pn.filled=q.integer(7)!=0;
        pn.memo = q.integer(4) > 0;
        std::string snip = q.text(5);
        if (utf8_count(snip) <= 4096) { pn.peek = snip; pn.hasPeek = true; }
        out.push_back(std::move(pn));
    }
    return out;
}
NearResult NoteStore::read_near(int page, int unit) {
    NearResult res;
    if (!exists()) return res;
    Db db(path, true, false);
    Stmt idq(db, "SELECT book FROM identity");
    if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
    struct Row { std::string id; int first, last; double y, created; };
    std::vector<Row> rows;
    {
        Stmt q(db, "SELECT id,first,last,y,created FROM notes ORDER BY first,y,created,id");
        while (q.step()) rows.push_back({q.text(0), q.integer(1), q.integer(2), q.dbl(3), q.dbl(4)});
    }
    int total = (int)rows.size();
    res.total = total;
    int anchorIdx = -1; std::string anchorId;
    double v = unit / 10000.0;
    if (total) {
        double bestKey = 1e300, bestSecond = 1e300; int bestIdx = total;
        for (int idx = 0; idx < total; ++idx) {
            auto &r = rows[idx];
            double span = std::max({(double)r.first - page, (double)page - r.last, 0.0});
            double second;
            if (r.first == page) second = std::abs(r.y - v);
            else if (r.last == page) second = 0.0;
            else if (r.last < page) second = 1.0 - r.y;
            else second = r.y;
            if (span < bestKey || (span == bestKey && (second < bestSecond || (second == bestSecond && idx < bestIdx)))) {
                bestKey = span; bestSecond = second; bestIdx = idx;
            }
        }
        anchorIdx = bestIdx; anchorId = rows[bestIdx].id;
        res.start = std::max(0, std::min(anchorIdx - 24, total - 60));
    }
    res.anchor = anchorId;
    int end = std::min(total, res.start + 60);
    if (res.start < end) {
        Stmt q(db, std::string("SELECT ") + NOTE_COLS + " FROM notes ORDER BY first,y,created,id LIMIT 60 OFFSET ?");
        q.bind(1, res.start);
        while (q.step()) res.items.push_back(row_to_note(q));
        attach_note_metadata(db, res.items);
    }
    return res;
}
NearResult NoteStore::read_batch(int offset) {
    NearResult res;
    if (!exists()) return res;
    Db db(path, true, false);
    Stmt idq(db, "SELECT book FROM identity");
    if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
    Stmt cq(db, "SELECT count(*) FROM notes");
    int total = cq.step() ? cq.integer(0) : 0;
    res.total = total;
    res.start = std::min(std::max(offset, 0), total);
    Stmt q(db, std::string("SELECT ") + NOTE_COLS + " FROM notes ORDER BY first,y,created,id LIMIT 60 OFFSET ?");
    q.bind(1, res.start);
    while (q.step()) res.items.push_back(row_to_note(q));
    attach_note_metadata(db, res.items);
    return res;
}
Note NoteStore::read_one(const std::string &id) {
    if (!exists()) throw std::runtime_error("Conflict");
    Db db(path, true, false);
    Stmt idq(db, "SELECT book FROM identity");
    if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
    return one_note(db, id);
}
NearResult NoteStore::near_or_batch(const std::string &route) {
    if (route == "summary" || route == "list") throw std::runtime_error("unsupported");
    if (route.rfind("near/", 0) == 0) {
        auto p1 = route.find('/', 5);
        if (p1 == std::string::npos) throw std::runtime_error("invalid route");
        int page = atoi(route.substr(5, p1 - 5).c_str());
        int unit = atoi(route.substr(p1 + 1).c_str());
        return read_near(page, unit);
    }
    if (route.rfind("batch/", 0) == 0) return read_batch(atoi(route.substr(6).c_str()));
    throw std::runtime_error("invalid route");
}
std::vector<Note> NoteStore::snapshot() {
    std::vector<Note> out;
    if (!exists()) return out;
    Db db(path, true, false);
    Stmt idq(db, "SELECT book FROM identity");
    if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
    Stmt q(db, std::string("SELECT ") + NOTE_COLS + " FROM notes ORDER BY first,y,created");
    while (q.step()) out.push_back(row_to_note(q));
    std::map<std::string, size_t> idx;
    for (size_t i = 0; i < out.size(); ++i) idx[out[i].id] = i;
    Stmt pq(db, "SELECT id,page,boxes FROM parts ORDER BY page,id");
    while (pq.step()) {
        auto it = idx.find(pq.text(0));
        if (it == idx.end()) continue;
        NotePart p; p.page = pq.integer(1); p.boxes = boxes_from_json(pq.text(2));
        out[it->second].parts.push_back(std::move(p));
    }
    attach_note_metadata(db, out);
    for (auto &v : out) { v.source = utf8(path); v.memo = true; }
    return out;
}

bool prepare_photo(const std::string &raw, PreparedPhoto &out, std::string *err, bool validateAll) {
    if (raw.empty() || raw.size() > (size_t)(12 * 1024 * 1024)) { if (err) *err = "图片大小异常"; return false; }
    PhotoFrames fr;
    if (!wic_decode_photo(raw, fr, err, true)) return false;
    if (!img_photo_compatible(fr, err)) return false;
    out.raw = raw;
    out.hash = sha256_hex(raw);
    out.ext = fr.ext;
    out.size = (int)raw.size();
    out.frames = fr.count();
    // Validate later patches on import too, without retaining expanded frames.
    if (validateAll && fr.gif) try {
        for (int i=1;i<fr.count();++i) fr.at(i);
        fr.at(0);
    } catch (...) { if (err) *err="GIF 帧数据损坏"; return false; }
    Img th = img_thumbnail(fr.frames[0], 420, 320, false);
    if (!wic_encode_png(th, out.thumb)) { if (err) *err = "缩略图生成失败"; return false; }
    return true;
}

std::pair<std::string, std::string> NoteStore::photo_data(const fs::path &dbPath, const std::string &id, const std::string &digest, bool thumb) {
    if (!file_exists(dbPath)) throw std::runtime_error("Conflict");
    Db db(dbPath, true, false);
    Stmt q(db, std::string("SELECT ext,") + (thumb ? "thumb" : "data") + " FROM photos WHERE id=? AND digest=?");
    q.bind(1, id); q.bind(2, digest);
    if (!q.step()) throw std::runtime_error("Conflict");
    std::string ext = q.text(0), blob = q.blob(1);
    if (!thumb && sha256_hex(blob) != digest) throw std::runtime_error("Conflict");
    if (!valid_photo_ext(ext) || blob.empty() || blob.size() > (size_t)(12 * 1024 * 1024)) throw std::runtime_error("Invalid annotation");
    return {thumb ? "image/png" : photo_mime(ext), blob};
}

static void ensure_frames_column(Db &db) {
    // Older text-only notebooks may have no photos table. Create it only
    // on the first image insert, in the same transaction as the edit.
    ensure_photo_table(db);
    bool has = false;
    Stmt q(db, "PRAGMA table_info(photos)");
    while (q.step()) if (q.text(1) == "frames") has = true;
    if (!has) db.exec("ALTER TABLE photos ADD COLUMN frames INTEGER NOT NULL DEFAULT 1");
}
static std::map<std::string, int> existing_photo_sizes(Db &db, const std::string &id) {
    std::map<std::string, int> out;
    if (!table_exists(db, "photos")) return out;
    Stmt q(db, "SELECT digest,size FROM photos WHERE id=?");
    q.bind(1, id);
    while (q.step()) out[q.text(0)] = q.integer(1);
    return out;
}
static void save_media(Db &db, const std::string &key, const std::map<std::string, int> &existing,
                       const std::vector<PhotoInput> &inputs, const std::vector<PreparedPhoto> &prepared,
                       const std::vector<std::pair<std::string, int>> &slots, bool mediaProvided) {
    if (!mediaProvided) return;
    std::set<std::string> keep;
    for (auto &s : slots) keep.insert(s.first);
    for (auto &kv : existing) if (!keep.count(kv.first)) {
        Stmt del(db, "DELETE FROM photos WHERE id=? AND digest=?");
        del.bind(1, key); del.bind(2, kv.first);
        del.step();
    }
    long long total = 0;
    bool needFrames = false;
    for (size_t i = 0; i < slots.size(); ++i) {
        const std::string &d = slots[i].first;
        auto eit = existing.find(d);
        if (eit != existing.end()) {
            total += eit->second;
            Stmt up(db, "UPDATE photos SET slot=? WHERE id=? AND digest=?");
            up.bind(1, (int)i); up.bind(2, key); up.bind(3, d);
            up.step();
        } else {
            const PreparedPhoto *pp = nullptr;
            for (auto &p : prepared) if (p.hash == d) { pp = &p; break; }
            if (!pp) throw std::runtime_error("Invalid annotation");
            if (!needFrames) { ensure_frames_column(db); needFrames = true; }
            total += pp->size;
            Stmt ins(db, "INSERT INTO photos(id,digest,slot,ext,size,data,thumb,frames) VALUES(?,?,?,?,?,?,?,?)");
            ins.bind(1, key); ins.bind(2, pp->hash); ins.bind(3, (int)i); ins.bind(4, pp->ext);
            ins.bind(5, pp->size); ins.bind_blob(6, pp->raw.data(), pp->raw.size());
            ins.bind_blob(7, pp->thumb.data(), pp->thumb.size()); ins.bind(8, pp->frames);
            ins.step();
        }
    }
    if (total > 12 * 1024 * 1024) throw std::runtime_error("Invalid annotation");
}

Note NoteStore::add_note(const NotePayload &in, const std::vector<PhotoInput> &photos, bool restore) {
    validate_payload(in);
    std::string key = restore ? in.id : random_hex(16);
    if (restore && !is_hex_lower(key, 32)) throw std::runtime_error("Invalid annotation");
    // media preparation
    std::vector<PreparedPhoto> prepared;
    std::vector<std::pair<std::string, int>> slots;
    long long total = 0;
    std::set<std::string> seen;
    for (auto &ph : photos) {
        if (ph.existing) throw std::runtime_error("Invalid annotation");
        PreparedPhoto pp;
        if (!prepare_photo(ph.raw, pp, nullptr)) throw std::runtime_error("image");
        if (seen.count(pp.hash)) throw std::runtime_error("Invalid annotation");
        seen.insert(pp.hash);
        total += pp.size;
        if (total > 12 * 1024 * 1024 || prepared.size() >= 4) throw std::runtime_error("Invalid annotation");
        prepared.push_back(pp);
        slots.push_back({pp.hash, (int)slots.size()});
    }
    if (photos.size() > 4) throw std::runtime_error("Invalid annotation");
    double now = now_epoch();
    std::string rev = random_hex(16);
    double created = restore ? in.created : now;
    Db db(path, false, true);
    db.begin(true);
    try {
        exec_schema(db);
        Stmt idins(db, "INSERT INTO identity SELECT ? WHERE NOT EXISTS (SELECT 1 FROM identity)");
        idins.bind(1, book); idins.step();
        Stmt idq(db, "SELECT book FROM identity");
        if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
        Stmt ins(db, "INSERT INTO notes VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        ins.bind(1, key); ins.bind(2, rev); ins.bind(3, in.kind); ins.bind(4, in.color); ins.bind(5, in.quote);
        ins.bind(6, in.note); ins.bind(7, in.prefix); ins.bind(8, in.suffix);
        ins.bind(9, in.parts.front().page); ins.bind(10, in.parts.back().page);
        ins.bind(11, in.parts.front().boxes[0][0]); ins.bind(12, in.parts.front().boxes[0][1]);
        ins.bind(13, created); ins.bind(14, now);
        ins.step();
        if (in.starred) set_star(db,key,true);
        if (in.filled) set_area_fill(db,key,true);
        for (auto &p : in.parts) {
            Stmt pi(db, "INSERT INTO parts VALUES (?,?,?)");
            pi.bind(1, key); pi.bind(2, p.page); pi.bind(3, boxes_json(p.boxes));
            pi.step();
        }
        std::map<std::string, int> none;
        save_media(db, key, none, photos, prepared, slots, !slots.empty());
        db.commit();
    } catch (...) {
        db.rollback();
        throw;
    }
    db.close();
    return read_one(key);
}

Note NoteStore::edit_note(const std::string &id, const std::string &expectedRev, const std::string &kind,
                          const std::string &color, const std::string &note, const std::vector<PhotoInput> &photos,
                          bool photosProvided, std::optional<bool> star, std::optional<bool> filled) {
    if (!is_hex_lower(id, 32)) throw std::runtime_error("Invalid annotation");
    Db db(path, false, true);
    db.begin(true);
    try {
        Stmt idq(db, "SELECT book FROM identity");
        if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
        Note old = one_note(db, id);
        if (old.rev != expectedRev) throw std::runtime_error("Conflict");
        if ((kind == "area") != (old.kind == "area")) throw std::runtime_error("Invalid annotation");
        NotePayload p;
        p.kind = kind; p.color = color; p.quote = old.quote; p.note = note; p.prefix = old.prefix; p.suffix = old.suffix; p.parts = old.parts;
        p.filled=filled.value_or(old.filled);
        validate_payload(p);
        std::string rev = random_hex(16);
        double now = now_epoch();
        Stmt up(db, "UPDATE notes SET kind=?,color=?,note=?,rev=?,updated=? WHERE id=?");
        up.bind(1, p.kind); up.bind(2, p.color); up.bind(3, p.note); up.bind(4, rev); up.bind(5, now); up.bind(6, id);
        up.step();
        if (star && *star!=old.starred) set_star(db,id,*star);
        if (p.filled!=old.filled) set_area_fill(db,id,p.filled);
        if (photosProvided) {
            auto existing = existing_photo_sizes(db, id);
            std::vector<PreparedPhoto> prepared;
            std::vector<std::pair<std::string, int>> slots;
            std::set<std::string> seen;
            long long total = 0;
            for (auto &ph : photos) {
                std::string d;
                if (ph.existing) {
                    if (!existing.count(ph.hash)) throw std::runtime_error("Conflict");
                    d = ph.hash;
                } else {
                    PreparedPhoto pp;
                    if (!prepare_photo(ph.raw, pp, nullptr)) throw std::runtime_error("image");
                    d = pp.hash;
                    bool existsAlready = existing.count(d) > 0;
                    if (!existsAlready) prepared.push_back(pp);
                }
                if (seen.count(d)) throw std::runtime_error("Invalid annotation");
                seen.insert(d);
                auto eit = existing.find(d);
                if (eit != existing.end()) total += eit->second;
                else for (auto &pp : prepared) if (pp.hash == d) { total += pp.size; break; }
                slots.push_back({d, (int)slots.size()});
                if (slots.size() > 4) throw std::runtime_error("Invalid annotation");
            }
            if (total > 12 * 1024 * 1024) throw std::runtime_error("Invalid annotation");
            save_media(db, id, existing, photos, prepared, slots, true);
        }
        db.commit();
    } catch (...) {
        db.rollback();
        throw;
    }
    db.close();
    return read_one(id);
}
void NoteStore::delete_note(const std::string &id, const std::string &expectedRev) {
    if (!is_hex_lower(id, 32)) throw std::runtime_error("Invalid annotation");
    Db db(path, false, true);
    db.begin(true);
    try {
        Stmt idq(db, "SELECT book FROM identity");
        if (!idq.step() || idq.text(0) != book) throw std::runtime_error("Conflict");
        Note old = one_note(db, id);
        if (old.rev != expectedRev) throw std::runtime_error("Conflict");
        Stmt del(db, "DELETE FROM notes WHERE id=?");
        del.bind(1, id); del.step();
        db.commit();
    } catch (...) {
        db.rollback();
        throw;
    }
}

// ---------------- URLs / Markdown / export ----------------
static bool starts_ci(const std::string &s, const char *prefix) {
    size_t n = strlen(prefix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i) if (tolower((unsigned char)s[i]) != tolower((unsigned char)prefix[i])) return false;
    return true;
}
static bool ends_with_any(const std::string &s, const std::vector<std::string> &tails) {
    for (auto &t : tails) if (s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0) return true;
    return false;
}
std::string link_target(const std::string &note) {
    std::string value = trim_text(note);
    if (value.empty() || utf8_count(value) > 4096) return {};
    if (!(starts_ci(value, "http://") || starts_ci(value, "https://") || starts_ci(value, "www."))) return {};
    std::vector<int> cps = pdf_utf32(value);
    for (int cp : cps) {
        if (cp <= 0x20 || cp == 0x7f || cp == '\\' || cp == '<' || cp == '>' || cp == '"' || cp == '{' || cp == '}' || cp == '|') return {};
        if ((cp >= 0x80 && cp <= 0x9f) || cp == 0x200b || cp == 0xfeff) return {};
    }
    std::string low = value;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)tolower(c); });
    if (ends_with_any(value, {"。", "，", "；", "、", "！", "”", "）"})) return {};
    std::string url = starts_ci(value, "www.") ? "https://" + value : value;
    auto scheme_pos = url.find("://");
    if (scheme_pos == std::string::npos) return {};
    std::string scheme = url.substr(0, scheme_pos);
    std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return (char)tolower(c); });
    if (scheme != "http" && scheme != "https") return {};
    std::string rest = url.substr(scheme_pos + 3);
    size_t slash = rest.find_first_of("/?#");
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    std::string tail = slash == std::string::npos ? "" : rest.substr(slash);
    if (authority.empty() || authority.find('@') != std::string::npos || authority.back() == ':' || authority.find('%') != std::string::npos) return {};
    std::string host = authority, port;
    if (authority[0] == '[') {
        auto rb = authority.find(']');
        if (rb == std::string::npos) return {};
        host = authority.substr(0, rb + 1);
        if (rb + 1 < authority.size()) { if (authority[rb + 1] != ':') return {}; port = authority.substr(rb + 2); }
    } else {
        auto c = authority.rfind(':');
        if (c != std::string::npos) { host = authority.substr(0, c); port = authority.substr(c + 1); }
        if (host.empty() || host.size() > 253) return {};
        std::string hl = host; std::transform(hl.begin(), hl.end(), hl.begin(), [](unsigned char ch) { return (char)tolower(ch); });
        if (!hl.empty() && hl.back() == '.') hl.pop_back();
        // only conservative ASCII host names / IPv4 are treated as web links
        bool digitsOnly = !hl.empty();
        for (char ch : hl) if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '.')) { digitsOnly = false; break; }
        if (!digitsOnly) return {};
        for (char ch : hl) if ((unsigned char)ch >= 0x80) return {};
        if (hl.find("..") != std::string::npos) return {};
        bool lastNumeric = !hl.empty() && isdigit((unsigned char)hl.back());
        if (lastNumeric) {
            // require dotted IPv4 valid
            int parts = 0; size_t pos = 0;
            while (pos <= hl.size()) {
                size_t dot = hl.find('.', pos);
                std::string seg = hl.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos);
                if (seg.empty() || seg.size() > 3) return {};
                int v = atoi(seg.c_str());
                if (v > 255) return {};
                ++parts;
                if (dot == std::string::npos) break;
                pos = dot + 1;
            }
            if (parts != 4) return {};
        }
        if (starts_ci(hl, "www.") && std::count(hl.begin(), hl.end(), '.') < 2) return {};
    }
    if (!port.empty()) {
        for (char ch : port) if (!isdigit((unsigned char)ch)) return {};
        int pv = atoi(port.c_str());
        if (pv <= 0 || pv > 65535) return {};
    }
    return scheme + "://" + authority + url_quote(tail, "/:?&=#@+!$'()*,;~-%[]");
}
std::string markdown_escape(const std::string &s) {
    std::string esc = html_escape(s);
    std::string out;
    for (char c : esc) {
        if (c == '\\' || c == '*' || c == '_' || c == '`' || c == '[' || c == ']' || c == '#' || c == '!' || c == '|' || c == '~') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}
std::string photo_file_name(const Note &n, const PhotoMeta &p, int index) {
    return "note-" + n.id + "-" + std::to_string(index) + "." + p.ext;
}
static std::string page_label_text(const std::vector<int> &labels, int page) {
    std::string out;
    if (labels.size() >= (size_t)page && labels[page - 1]) out = "印刷 " + std::to_string(labels[page - 1]) + " · ";
    return out + "PDF " + std::to_string(page);
}
static std::vector<std::string> split_lines(const std::string &s) {
    std::vector<std::string> out; std::string cur;
    for (char c : s) { if (c == '\n') { out.push_back(cur); cur.clear(); } else cur.push_back(c); }
    out.push_back(cur);
    return out;
}
std::string markdown_build(const std::vector<Note> &items, const std::string &title, const std::vector<int> &labels,
                           const std::string *folder, const std::map<std::string, std::string> *figures) {
    std::vector<std::string> lines;
    lines.push_back("# " + markdown_escape(title) + " · 批注");
    lines.push_back("");
    for (auto &v : items) {
        std::string loc = page_label_text(labels, v.first);
        if (v.last != v.first) loc += " 至 " + page_label_text(labels, v.last);
        std::string kind = v.kind == "area" ? (v.filled ? "区域高亮" : "区域") : v.kind == "line" ? "下划线" : "高亮";
        lines.push_back("## " + loc + " · " + kind + (v.starred ? " · ★ 重点" : ""));
        lines.push_back("");
        if (!v.quote.empty()) {
            for (auto &t : split_lines(v.quote)) lines.push_back("> " + markdown_escape(t));
            lines.push_back("");
        }
        if (v.kind == "area") {
            for (auto &part : v.parts) {
                std::string key = "a:" + v.id + ":" + std::to_string(part.page);
                std::string name = (figures && figures->count(key)) ? figures->at(key) : "";
                if (!name.empty() && folder) {
                    lines.push_back("![区域批注](" + url_quote(*folder + "/" + name, "/") + ")");
                    lines.push_back("");
                } else if (!part.boxes.empty()) {
                    auto &b = part.boxes[0];
                    char buf[200];
                    snprintf(buf, sizeof(buf), "PDF %d 区域位置　左 %.1f%%，上 %.1f%%，宽 %.1f%%，高 %.1f%%",
                             part.page, b[0] * 100, b[1] * 100, (b[2] - b[0]) * 100, (b[3] - b[1]) * 100);
                    lines.push_back(buf);
                    lines.push_back("");
                }
            }
        }
        for (auto &p : v.photos) {
            std::string key = "p:" + v.id + ":" + p.hash;
            if (figures && figures->count(key) && folder) {
                lines.push_back("![批注配图](" + url_quote(*folder + "/" + figures->at(key), "/") + ")");
                lines.push_back("");
            }
        }
        if (!v.url.empty()) {
            lines.push_back("[" + markdown_escape(trim_text(v.note)) + "](<" + v.url + ">)");
            lines.push_back("");
        } else if (!v.note.empty()) {
            auto nl = split_lines(v.note);
            std::string acc;
            for (size_t i = 0; i < nl.size(); ++i) {
                if (i) acc += "  \n";
                acc += markdown_escape(nl[i]);
            }
            lines.push_back(acc);
            lines.push_back("");
        }
    }
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) { if (i) out += "\n"; out += lines[i]; }
    return out;
}

// Area crops and photo attachments written into staging directory.
static void area_figures(const std::vector<Note> &items, const fs::path &pdf, const fs::path &staged,
                         std::map<std::string, std::string> &names, const std::function<bool()> &cancelled) {
    PdfDoc doc; doc.open(pdf);
    int areas = 0;
    for (auto &v : items) {
        if (v.kind != "area") continue;
        for (auto &part : v.parts) {
            if (cancelled && cancelled()) throw std::runtime_error("__CANCELLED__");
            ++areas;
            int number = part.page;
            if (number < 1 || number > doc.count()) continue;
            if (part.boxes.empty()) continue;
            double pw = doc.pages()[number - 1].w, ph = doc.pages()[number - 1].h;
            double zoom = std::min(1600.0 / std::max(pw, ph), 3.0);
            Img page = doc.render_page_width(number - 1, (int)std::lround(pw * zoom));
            double x = part.boxes[0][0], y = part.boxes[0][1], r = part.boxes[0][2], b = part.boxes[0][3];
            int bx0 = std::max(0, (int)(x * page.w)), by0 = std::max(0, (int)(y * page.h));
            int bx1 = std::min(page.w, (int)std::ceil(r * page.w)), by1 = std::min(page.h, (int)std::ceil(b * page.h));
            int cw = bx1 - bx0, ch = by1 - by0;
            if (cw < 8 || ch < 8) continue;
            Img crop; crop.w = cw; crop.h = ch; crop.px.resize((size_t)cw * ch * 4);
            for (int yy = 0; yy < ch; ++yy)
                memcpy(&crop.px[(size_t)yy * cw * 4], &page.px[((size_t)(by0 + yy) * page.w + bx0) * 4], (size_t)cw * 4);
            double rgb[3]; note_color_rgb(v.color, rgb);
            uint8_t rr = (uint8_t)std::lround(rgb[0] * 255), gg = (uint8_t)std::lround(rgb[1] * 255), bb = (uint8_t)std::lround(rgb[2] * 255);
            if (v.filled) for (size_t i=0; i+3<crop.px.size(); i+=4) {
                crop.px[i]=(crop.px[i]*(765+rr)+510)/1020;
                crop.px[i+1]=(crop.px[i+1]*(765+gg)+510)/1020;
                crop.px[i+2]=(crop.px[i+2]*(765+bb)+510)/1020;
            }
            int width = std::max(2, std::min(cw, ch) / 120);
            auto putpix = [&](int xx, int yy) {
                if (xx < 0 || yy < 0 || xx >= cw || yy >= ch) return;
                uint8_t *p = &crop.px[((size_t)yy * cw + xx) * 4]; p[0] = rr; p[1] = gg; p[2] = bb; p[3] = 255;
            };
            for (int k = 0; k < width; ++k) {
                for (int xx = 0; xx < cw; ++xx) { putpix(xx, k); putpix(xx, ch - 1 - k); }
                for (int yy = 0; yy < ch; ++yy) { putpix(k, yy); putpix(cw - 1 - k, yy); }
            }
            std::string png;
            if (!wic_encode_png(crop, png)) continue;
            std::string name = "第" + std::to_string(number) + "页-区域-" + std::to_string(areas) + ".png";
            write_file(staged / to_wide(name), png);
            names["a:" + v.id + ":" + std::to_string(number)] = name;
        }
    }
}

static void annotated_pdf(const std::vector<Note> &items, const fs::path &pdf, const fs::path &target, const std::function<bool()> &cancelled) {
    fz_context *ctx = new_pdf_context();
    if (!ctx) throw std::runtime_error("无法初始化 MuPDF");
    fz_register_document_handlers(ctx);
    fz_document *doc = nullptr;
    int err = 0; char msg[256] = {0};
    fz_var(doc);
    fz_try(ctx) { doc = fz_open_document(ctx, utf8(pdf).c_str()); }
    fz_catch(ctx) { err = fz_caught(ctx); snprintf(msg, sizeof(msg), "%s", fz_caught_message(ctx)); }
    if (err || !doc) { fz_drop_context(ctx); throw std::runtime_error(std::string("无法打开 PDF: ") + msg); }
    auto cleanup = [&]() { if (doc) fz_drop_document(ctx, doc); fz_drop_context(ctx); };
    try {
        int needspw = 0;
        fz_try(ctx) { needspw = fz_needs_password(ctx, doc); } fz_catch(ctx) { needspw = 1; }
        if (needspw) throw std::runtime_error("No annotation permission");
        pdf_document *pdoc = nullptr;
        fz_try(ctx) { pdoc = pdf_specifics(ctx, doc); } fz_catch(ctx) { pdoc = nullptr; }
        if (!pdoc) throw std::runtime_error("No annotation permission");
        int hasPerm = 0;
        fz_try(ctx) { hasPerm = pdf_has_permission(ctx, pdoc, FZ_PERMISSION_ANNOTATE); } fz_catch(ctx) { hasPerm = 0; }
        if (!hasPerm) throw std::runtime_error("No annotation permission");
        int pageCount = 0;
        fz_try(ctx) { pageCount = fz_count_pages(ctx, doc); } fz_catch(ctx) { pageCount = 0; }
        auto countAnnots = [&](pdf_page *pg) {
            int n = 0;
            pdf_annot *a = pdf_first_annot(ctx, pg);
            while (a) { ++n; a = pdf_next_annot(ctx, a); }
            return n;
        };
        int before = 0;
        for (int i = 0; i < pageCount; ++i) {
            pdf_page *pg = nullptr;
            fz_try(ctx) { pg = pdf_load_page(ctx, pdoc, i); } fz_catch(ctx) { throw std::runtime_error("PDF 页面读取失败"); }
            before += countAnnots(pg);
            fz_drop_page(ctx, (fz_page *)pg);
        }
        for (auto &v : items) {
            if (cancelled && cancelled()) throw std::runtime_error("__CANCELLED__");
            std::vector<std::string> attachments;
            for (size_t pi = 0; pi < v.photos.size(); ++pi) {
                auto &p = v.photos[pi];
                auto pr = NoteStore::photo_data(to_path(v.source), v.id, p.hash, false);
                std::string name = photo_file_name(v, p, (int)pi + 1);
                fz_buffer *buf = nullptr;
                int e2 = 0;
                fz_var(buf);
                fz_try(ctx) { buf = fz_new_buffer_from_copied_data(ctx, (const unsigned char *)pr.second.data(), pr.second.size()); }
                fz_catch(ctx) { e2 = 1; }
                if (e2 || !buf) throw std::runtime_error("无法读取配图");
                int e3 = 0;
                pdf_obj *spec = nullptr;
                fz_var(spec);
                fz_try(ctx) {
                    auto root = pdf_dict_get(ctx, pdf_trailer(ctx, pdoc), PDF_NAME(Root));
                    auto names = pdf_dict_get(ctx, root, PDF_NAME(Names));
                    if (!names) names = pdf_dict_put_dict(ctx, root, PDF_NAME(Names), 1);
                    auto files = pdf_dict_get(ctx, names, PDF_NAME(EmbeddedFiles));
                    if (!files) files = pdf_dict_put_dict(ctx, names, PDF_NAME(EmbeddedFiles), 1);
                    if (pdf_dict_get(ctx, files, PDF_NAME(Kids)))
                        fz_throw(ctx, FZ_ERROR_FORMAT, "nested embedded file tree");
                    auto list = pdf_dict_get(ctx, files, PDF_NAME(Names));
                    if (!list) list = pdf_dict_put_array(ctx, files, PDF_NAME(Names), 2);
                    int at = 0;
                    for (; at < pdf_array_len(ctx, list); at += 2) {
                        int cmp = strcmp(pdf_array_get_text_string(ctx, list, at), name.c_str());
                        if (cmp == 0) fz_throw(ctx, FZ_ERROR_FORMAT, "duplicate attachment");
                        if (cmp > 0) break;
                    }
                    spec = pdf_add_embedded_file(ctx, pdoc, name.c_str(), photo_mime(p.ext).c_str(), buf, -1, -1, 0);
                    pdf_array_insert_drop(ctx, list, pdf_new_text_string(ctx, name.c_str()), at);
                    pdf_array_insert(ctx, list, spec, at + 1);
                }
                fz_always(ctx) { pdf_drop_obj(ctx, spec); fz_drop_buffer(ctx, buf); }
                fz_catch(ctx) { e3 = 1; }
                if (e3) throw std::runtime_error("无法添加配图附件，原文档可能已有同名附件或嵌套附件目录");
                attachments.push_back(name);
            }
            std::string content = v.note;
            for (auto &a : attachments) { if (!content.empty()) content += "\n"; content += "图片附件 " + a; }
            for (auto &part : v.parts) {
                pdf_page *pg = nullptr;
                fz_try(ctx) { pg = pdf_load_page(ctx, pdoc, part.page - 1); } fz_catch(ctx) { throw std::runtime_error("PDF 页面读取失败"); }
                // MuPDF annotation setters accept displayed page coordinates.
                // They apply the inverse page matrix internally (crop and rotation included).
                fz_rect disp{};
                fz_try(ctx) { disp = fz_bound_page(ctx, (fz_page *)pg); }
                fz_catch(ctx) { fz_drop_page(ctx, (fz_page *)pg); throw std::runtime_error("无法取得页面尺寸"); }
                float dw = disp.x1 - disp.x0, dh = disp.y1 - disp.y0;
                double rgb[3]; note_color_rgb(v.color, rgb);
                float color[3] = {(float)rgb[0], (float)rgb[1], (float)rgb[2]};
                // line_boxes on stored boxes
                auto boxes = line_boxes(part.boxes);
                int e = 0; char emsg[256] = {0};
                fz_try(ctx) {
                    if (v.kind == "area") {
                        pdf_annot *a = pdf_create_annot(ctx, pg, PDF_ANNOT_SQUARE);
                        fz_rect r = { (float)(boxes[0][0] * dw), (float)(boxes[0][1] * dh), (float)(boxes[0][2] * dw), (float)(boxes[0][3] * dh) };
                        pdf_set_annot_rect(ctx, a, r);
                        pdf_set_annot_border_width(ctx, a, 1.5f);
                        if (v.filled) {
                            pdf_set_annot_interior_color(ctx, a, 3, color);
                            pdf_set_annot_opacity(ctx, a, 0.25f);
                        }
                        pdf_set_annot_color(ctx, a, 3, color);
                        pdf_set_annot_author(ctx, a, "PDF 书架");
                        pdf_set_annot_contents(ctx, a, content.c_str());
                        pdf_update_annot(ctx, a);
                        pdf_drop_annot(ctx, a);
                    } else {
                        std::vector<fz_quad> quads;
                        for (auto &b : boxes) {
                            fz_quad q{};
                            q.ul = fz_make_point((float)(b[0] * dw), (float)(b[1] * dh));
                            q.ur = fz_make_point((float)(b[2] * dw), (float)(b[1] * dh));
                            q.ll = fz_make_point((float)(b[0] * dw), (float)(b[3] * dh));
                            q.lr = fz_make_point((float)(b[2] * dw), (float)(b[3] * dh));
                            quads.push_back(q);
                        }
                        pdf_annot *a = pdf_create_annot(ctx, pg, v.kind == "line" ? PDF_ANNOT_UNDERLINE : PDF_ANNOT_HIGHLIGHT);
                        pdf_set_annot_quad_points(ctx, a, (int)quads.size(), quads.data());
                        if (v.kind == "highlight") pdf_set_annot_opacity(ctx, a, 0.45f);
                        pdf_set_annot_color(ctx, a, 3, color);
                        pdf_set_annot_author(ctx, a, "PDF 书架");
                        pdf_set_annot_contents(ctx, a, content.c_str());
                        pdf_update_annot(ctx, a);
                        pdf_drop_annot(ctx, a);
                    }
                }
                fz_catch(ctx) { e = fz_caught(ctx); snprintf(emsg, sizeof(emsg), "%s", fz_caught_message(ctx)); }
                fz_drop_page(ctx, (fz_page *)pg);
                if (e) throw std::runtime_error(std::string("PDF 批注写入失败: ") + emsg);
            }
        }
        pdf_write_options opts; pdf_init_write_options(ctx, &opts);
        opts.do_encrypt = PDF_ENCRYPT_KEEP;
        fz_try(ctx) { pdf_save_document(ctx, pdoc, utf8(target).c_str(), &opts); }
        fz_catch(ctx) { throw std::runtime_error(std::string("PDF 保存失败: ") + fz_caught_message(ctx)); }
        // verify page/annotation count with a fresh document
        fz_document *chk = nullptr;
        fz_try(ctx) { chk = fz_open_document(ctx, utf8(target).c_str()); }
        fz_catch(ctx) { throw std::runtime_error("导出核验失败"); }
        pdf_document *cp = nullptr;
        fz_try(ctx) { cp = pdf_specifics(ctx, chk); } fz_catch(ctx) { cp = nullptr; }
        if (cp) {
            int cnt2 = 0, totalA = 0;
            fz_try(ctx) {
                cnt2 = fz_count_pages(ctx, chk);
                for (int i = 0; i < cnt2; ++i) {
                    pdf_page *pg = pdf_load_page(ctx, cp, i);
                    totalA += countAnnots(pg);
                    fz_drop_page(ctx, (fz_page *)pg);
                }
            }
            fz_catch(ctx) { cnt2 = -1; }
            int expected = before;
            for (auto &v : items) expected += (int)v.parts.size();
            if (cnt2 != pageCount || totalA != expected) {
                fz_drop_document(ctx, chk);
                throw std::runtime_error("Invalid export");
            }
        }
        if (chk) fz_drop_document(ctx, chk);
        cleanup();
    } catch (...) {
        cleanup();
        throw;
    }
}

bool export_notes(const std::vector<Note> &items, const fs::path &pdf, const fs::path &dest,
                  const std::vector<int> &labels, bool areaImages,
                  const std::function<bool()> &unchanged, const std::function<bool()> &cancelled,
                  ExportResult &res, std::string &err) {
    try {
        res = {}; res.requested = (int)items.size();
        std::string ext = utf8(dest.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)tolower(c); });
        if (items.empty() || (ext != ".md" && ext != ".pdf")) throw std::runtime_error("请选择 Markdown 或 PDF 导出");
        if (file_exists(dest)) throw std::runtime_error("__EXISTS__");
        fs::path tmp = dest.parent_path() / to_wide("PDFShelf-" + random_hex(6) + ".tmp");
        fs::path staged, figures;
        struct ExportFiles {
            fs::path &tmp, &stage, &published;
            std::vector<std::pair<fs::path,Stamp>> files;
            bool moved=false, done=false;
            ~ExportFiles() {
                if (done) return;
                std::error_code ec;
                fs::remove(tmp,ec);
                if (!moved) {
                    if (!stage.empty()) fs::remove_all(stage,ec);
                    return;
                }
                // A concurrent program may already have added its own files.
                for (auto &[p,stamp] : files) {
                    if (stamp_valid(stamp) && stamp.same_revision(file_stamp(p))) fs::remove(p,ec);
                }
                fs::remove(published,ec); // only succeeds for an empty folder
            }
        } owned{tmp,staged,figures};
        HANDLE claim=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (claim==INVALID_HANDLE_VALUE) { tmp.clear(); throw std::runtime_error("无法创建导出临时文件"); }
        CloseHandle(claim);
        std::string content;
        bool hasFigures = false;
        int expected = 0;
        std::string pdfTitle = utf8(pdf.stem());
        if (ext == ".md") {
            bool photosAny = false, hasArea = false;
            for (auto &v : items) { if (!v.photos.empty()) photosAny = true; if (v.kind == "area") hasArea = true; }
            bool crops = areaImages && hasArea;
            if (crops) for (auto &v : items) if (v.kind == "area") expected += (int)v.parts.size();
            std::string plain = markdown_build(items, pdfTitle, labels);
            if (!crops && !photosAny) {
                content = plain;
            } else {
                std::string stem = utf8(dest.stem());
                std::vector<int> cps = pdf_utf32(stem);
                if (cps.size() >= 3 && pdf_utf8(std::vector<int>(cps.end() - 3, cps.end())) == "-批注") {
                    cps.resize(cps.size() - 3);
                    stem = pdf_utf8(cps);
                }
                std::string folderName;
                for (int n = 1; n < 100; ++n) {
                    std::string nm = stem + "-批注图" + (n > 1 ? "-" + std::to_string(n) : "");
                    if (!fs::exists(dest.parent_path() / to_wide(nm))) { folderName = nm; break; }
                }
                if (folderName.empty()) {
                    if (photosAny) throw std::runtime_error("__EXISTS__");
                    content = plain;
                } else {
                    staged = dest.parent_path() / to_wide("PDFShelf-fig-" + random_hex(6));
                    if (!CreateDirectoryW(staged.c_str(),nullptr)) {
                        staged.clear(); throw std::runtime_error("无法创建配图目录");
                    }
                    try {
                        std::map<std::string, std::string> names;
                        if (crops) area_figures(items, pdf, staged, names, cancelled);
                        for (auto &v : items) {
                            int k = 0;
                            for (auto &p : v.photos) {
                                ++k;
                                if (cancelled && cancelled()) throw std::runtime_error("__CANCELLED__");
                                auto pr = NoteStore::photo_data(to_path(v.source), v.id, p.hash, false);
                                std::string fn = photo_file_name(v, p, k);
                                write_file(staged / to_wide(fn), pr.second);
                                names["p:" + v.id + ":" + p.hash] = fn;
                            }
                        }
                        if (names.empty()) {
                            std::error_code ec; fs::remove_all(staged, ec); staged.clear();
                            content = plain;
                        } else {
                            content = markdown_build(items, pdfTitle, labels, &folderName, &names);
                            figures = dest.parent_path() / to_wide(folderName);
                            hasFigures = true;
                        }
                    } catch (...) {
                        std::error_code ec; fs::remove_all(staged, ec);
                        staged.clear();
                        throw;
                    }
                }
            }
            if (ext == ".md" && content.size() >= 3 && (unsigned char)content[0] == 0xEF && (unsigned char)content[1] == 0xBB) content = content.substr(3);
            std::string fileData = "\xEF\xBB\xBF" + content;
            write_file(tmp, fileData);
        } else {
            annotated_pdf(items, pdf, tmp, cancelled);
        }
        if (cancelled && cancelled()) throw std::runtime_error("__CANCELLED__");
        if (unchanged && !unchanged()) { try { remove_file(tmp); } catch (...) {} throw std::runtime_error("__CONFLICT__"); }
        if (hasFigures && !staged.empty()) {
            if (file_exists(figures) || dir_exists(figures)) { remove_file(tmp); std::error_code ec; fs::remove_all(staged, ec); throw std::runtime_error("__EXISTS__"); }
            for (auto &f:list_dir(staged))
                owned.files.emplace_back(figures/f.filename(),file_stamp(f));
            if (!MoveFileW(staged.c_str(), figures.c_str())) {
                remove_file(tmp);
                std::error_code ec; fs::remove_all(staged, ec);
                throw std::runtime_error("__EXISTS__");
            }
            owned.moved=true;
            int generated = 0;
            for (auto &p : list_dir(figures)) {
                std::string n = utf8(p.filename());
                if (n.rfind("第", 0) == 0 && n.size() >= 4 && n.compare(n.size() - 4, 4, ".png") == 0) ++generated;
            }
            res.figuresWritten = generated;
            res.figuresExpected = expected;
            res.skipped = std::max(0, expected - generated);
            res.reason = res.skipped > 0 ? "crop" : "";
        } else {
            res.figuresExpected = expected;
            res.figuresWritten = 0;
            res.skipped = expected;
            res.reason = expected > 0 ? "crop" : "";
        }
        if (file_exists(dest)) { remove_file(tmp); throw std::runtime_error("__EXISTS__"); }
        if (!MoveFileW(tmp.c_str(), dest.c_str())) {
            remove_file(tmp);
            if (!file_exists(dest)) throw std::runtime_error("无法完成导出，请检查磁盘空间和目标目录");
            throw std::runtime_error("__EXISTS__");
        }
        owned.done=true;
        res.written = (int)items.size();
        return true;
    } catch (const std::exception &e) {
        err = e.what();
        return false;
    }
}
