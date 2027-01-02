#pragma once
#include <string>
#include <vector>
#include <array>
#include <map>
#include <optional>
#include <functional>
#include <filesystem>
#include "util.h"
#include "json.h"
#include "img.h"

struct PhotoMeta { std::string hash, ext; int size = 0; int frames = 1; };
struct NotePart { int page = 1; std::vector<std::array<double, 4>> boxes; };
struct Note {
    std::string id, rev, kind, color, quote, note, prefix, suffix;
    int first = 0, last = 0;
    double x = 0, y = 0, created = 0, updated = 0;
    std::vector<NotePart> parts;
    std::vector<PhotoMeta> photos;
    std::string url;
    bool memo = true;
    std::string peek;
    bool hasPeek = false;
    bool starred = false;
    bool filled = false;
    std::string source; // database path for photo reads during export
};
struct PageNote {
    bool starred=false;
    bool filled=false;
    std::string id, kind, color;
    std::vector<std::array<double, 4>> boxes;
    bool memo = false;
    std::string peek;
    bool hasPeek = false;
};
struct NearResult { int total = 0, start = 0; std::string anchor; std::vector<Note> items; };
struct PhotoInput {
    bool existing = false;
    std::string hash; // existing reference
    std::string raw;  // new image bytes (or raw bytes for restoring existing photos)
};
struct NotePayload {
    std::string id;      // for restore
    bool starred = false;
    bool filled = false;
    double created = 0;  // for restore
    std::string kind, color, quote, note, prefix, suffix;
    std::vector<NotePart> parts;
};
struct ExportResult { int requested = 0, written = 0, figuresExpected = 0, figuresWritten = 0, skipped = 0; std::string reason; };

// Palette helpers
bool note_color_rgb(const std::string &name, double *rgb); // 0..1 floats
bool note_valid_color(const std::string &name);
bool note_valid_kind(const std::string &kind);
std::vector<std::array<double, 4>> line_boxes(const std::vector<std::array<double, 4>> &boxes);

class NoteStore {
public:
    fs::path path;
    std::string book;
    int count = 1;
    NoteStore(const fs::path &profile, const std::string &book, int count);
    bool exists() const { return file_exists(path); }

    std::pair<int, std::vector<int>> summary();
    std::vector<Note> read_list();
    std::vector<PageNote> read_page(int page);
    NearResult read_near(int page, int unit);
    NearResult read_batch(int offset);
    Note read_one(const std::string &id);
    std::vector<Note> snapshot();
    NearResult near_or_batch(const std::string &route);
    // Panel routes: "summary","list","page/N","near/p/u","batch/n", or id

    Note add_note(const NotePayload &in, const std::vector<PhotoInput> &photos, bool restore = false);
    Note edit_note(const std::string &id, const std::string &expectedRev, const std::string &kind,
                   const std::string &color, const std::string &note, const std::vector<PhotoInput> &photos,
                   bool photosProvided, std::optional<bool> star = {}, std::optional<bool> filled = {});
    void delete_note(const std::string &id, const std::string &expectedRev);

    static std::pair<std::string, std::string> photo_data(const fs::path &dbPath, const std::string &id,
                                                         const std::string &digest, bool thumb);
    std::pair<std::string, std::string> photo_pair(const std::string &id, const std::string &digest, bool thumb) const {
        return photo_data(path, id, digest, thumb);
    }
    bool has_frames();
    void decorate(std::vector<Note> &items, bool withSource = false);
private:
    std::string validate_payload(const NotePayload &in) const;
};

// Photo preparation: validates raw images, fills hash/ext/size/thumb/frames.
struct PreparedPhoto { std::string hash, ext; int size = 0; int frames = 1; std::string raw, thumb; };
bool prepare_photo(const std::string &raw, PreparedPhoto &out, std::string *err = nullptr, bool validateAll = true);

// URL detection and Markdown export
std::string link_target(const std::string &note);
std::string markdown_escape(const std::string &s);
std::string markdown_build(const std::vector<Note> &items, const std::string &title, const std::vector<int> &labels,
                           const std::string *folder = nullptr,
                           const std::map<std::string, std::string> *figures = nullptr);
std::string photo_file_name(const Note &n, const PhotoMeta &p, int index);
bool export_notes(const std::vector<Note> &items, const fs::path &pdf, const fs::path &dest,
                  const std::vector<int> &labels, bool areaImages,
                  const std::function<bool()> &unchanged, const std::function<bool()> &cancelled,
                  ExportResult &res, std::string &err);
