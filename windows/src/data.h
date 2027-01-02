#pragma once
#include <atomic>
#include <string>
#include <vector>
#include <optional>
#include <filesystem>
#include <array>
#include <mutex>
#include <cmath>
#include "util.h"
#include "json.h"
#include "img.h"

struct Settings { bool areaImages = true; bool verifyBytes = false; };
struct Preferences { bool autoPopup = true; bool remember = false; bool eyeCare = false; bool customEyeCare = false; bool openMaximized = false; };
struct Meta { Stamp stamp; std::string key; int count = 0; };
struct BookIdentity {
    std::string key;
    int count = 0;
    Img cover;
    Stamp stamp;
};
struct LabelData { std::vector<int> labels; int printed = 0; };
struct ViewState { int z = 100; double u = 0.5; };

// Profile paths
fs::path profile_dir();
fs::path profile_file(const std::string &name);
std::string path_cache_name(const fs::path &path); // sha256(casefold path)
fs::path meta_path(const fs::path &path);
fs::path cover_path(const std::string &key);
fs::path opening_path(const std::string &key);
fs::path position_path(const std::string &key);
fs::path marks_path(const std::string &key);
fs::path labels_path(const std::string &key);
fs::path annotations_path(const std::string &key);
fs::path recent_path(const std::string &key);
fs::path find_path(const std::string &key);
fs::path prefs_path();
fs::path settings_path();
fs::path shelf_path();
fs::path locations_path();
fs::path return_path();
fs::path icons_dir();

// Settings / preferences
// Profile-wide defaults for new annotations. Existing notes own their colors.
class AnnotationColors {
    Stamp stamp;
    std::string text, area;
public:
    std::string initial(bool region, const char *fallback);
    bool remember(bool region, const std::string &color);
};
Settings read_settings();
Preferences read_preferences(const std::string &bookKey);
void write_book_eye(const std::string &bookKey, std::optional<bool> value);
void write_open_maximized(const std::string &bookKey, bool enabled);
void write_preference(bool Preferences::*field, bool value);

// Locations index (best effort derived cache)
struct LocationRec { std::string key; int count = 0; Stamp stamp; double added = 0; };
class Locations {
public:
    void load();
    void save();
    void remember(const fs::path &path, const std::string &key, int count, const Stamp &stamp);
    std::optional<LocationRec> get(const fs::path &path);
private:
    void load_locked();
    bool loaded = false, dirty = false;
    std::vector<std::pair<std::string, LocationRec>> books;
    std::mutex mu;
};
Locations &locations();

// Meta / identity
std::optional<Meta> read_meta(const fs::path &path, bool allowLegacyDisplay = false);
void remember_meta(const fs::path &path, const Stamp &stamp, const std::string &key, int count);
std::optional<Meta> meta_for(const fs::path &path, bool strict, bool allowLegacyDisplay = false);
std::string hash_content(const fs::path &path);
// Inspect a PDF for the shelf: validate, identify, generate/reuse cover. Throws with user message.
BookIdentity inspect_pdf(const fs::path &path, bool strict, bool wantCover = true);
std::string make_cover_jpeg(const Img &cover, int quality); // full-size opening cover
void save_cover_cache(const std::string &key, const Img &fullCover);

// Shelf list
std::vector<fs::path> load_books(std::string *startup_note);
void save_books(const std::vector<fs::path> &books);
int progress_page(const std::string &key, int count);
struct RecentInfo { double ts = 0; std::optional<fs::path> active; int page = 0; int folio = 0; };
RecentInfo recent_info(const std::string &key, int count);
void write_recent(const std::string &key, const fs::path &pdf);
void write_return_context(const fs::path &path, const std::string &term, double top, const fs::path &anchor, int offset);

// Labels
LabelData detect_labels(struct PdfDoc &doc, int count, const std::atomic<bool> *alive = nullptr,
                        const std::atomic<uint64_t> *deferSamplesUntil = nullptr);
std::optional<LabelData> read_labels(const std::string &key, int count);
void save_labels(const std::string &key, const std::string &signature, const LabelData &data);

// Reading position + history
inline bool same_view(const ViewState &a, const ViewState &b) { return a.z == b.z && std::abs(a.u - b.u) < 0.001; }
struct Stop { double p = 0; double u = 0.5; int z = 100; std::string reason = "阅读"; };
bool same_stop(const Stop &a, const Stop &b);
class ReadingPath {
public:
    std::vector<Stop> past, future;
    std::string reason = "阅读";
    void load(const J *navigation);
    J snapshot() const;
    bool record(const Stop &before, const Stop &after, const std::string &why);
    std::vector<Stop> targets(const Stop &view, bool forward) const;
    std::optional<Stop> travel(Stop &view, bool forward, int steps = 1);
};
struct SavedView { bool has = false; int z = 100; double u = 0.5; };
struct ResumeState {
    bool busy = false;
    double position = 0;
    std::string warning;
    std::string raw;       // valid saved record used (primary or backup)
    bool expected_exists = false;
    std::string expected;  // primary file bytes as read at open (when exists)
    SavedView view;
    J navigation;
    bool hasNavigation = false;
};
std::optional<ViewState> clean_view_json(const J &v);
ResumeState read_resume(const std::string &key, int count, bool useRememberedView);
bool store_progress(const std::string &key, int count, const fs::path &pdf, const Stamp &atOpen,
                    bool expected_exists, const std::string &expected, double position, int z, double u,
                    const J *navigation, long long seq, std::string &newExpected, bool &newExpectedExists);
J read_nav_for_view(const std::string &raw);

// Bookmarks
struct Bookmark { std::string id, book, path, label, name; double p = 0; int z = 100; double u = 0.5; };
std::vector<Bookmark> read_marks_file(const fs::path &file, int currentCount, const std::string &currentKey);
std::vector<Bookmark> bookmarks_for(const std::string &key, int count);
enum class MarkOp { Add, Remove, Rename };
bool change_mark(MarkOp op, const std::string &markId, const std::string &name, double p, int z, double u,
                 const fs::path &pdf, const std::string &bookTitle, const std::string &key, int count, const Bookmark *expected = nullptr);

// Search text cache
std::optional<std::vector<std::string>> load_text_index(const std::string &key, int count);
void save_text_index(const std::string &key, const std::vector<std::string> &pages);
void trim_cache(const std::string &currentKey);

// Small helpers for tickets/visits
void write_ticket_ready(const std::string &ticket, DWORD pid);
void write_visit_pending(const std::string &key, const std::string &markId);
std::optional<std::string> read_visit_pending(const std::string &key);
