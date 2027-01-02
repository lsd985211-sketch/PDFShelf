#pragma once
#include <string>
#include <vector>
#include <memory>
#include <cstdint>

struct Img {
    int w = 0, h = 0;
    std::vector<uint8_t> px; // RGBA, top-down, w*h*4
    bool empty() const { return w <= 0 || h <= 0 || px.empty(); }
};

struct GifStream;
struct PhotoFrames {
    std::shared_ptr<GifStream> gif;
    // GIF keeps a single logical screen. Other formats use the original frame array.
    const Img &at(int i);
    int count() const { return (int)delays_ms.size(); }
    std::vector<Img> frames;
    std::vector<int> delays_ms;
    std::string format; // PNG/JPEG/GIF/WEBP/AVIF/BMP/ICO/TIFF
    std::string ext;    // jpg/png/...
};

void wic_init_thread();
bool wic_decode_photo(const std::string &raw, PhotoFrames &out, std::string *err = nullptr, bool all_frames = true);
bool wic_decode_preview(const std::string &raw, int w, int h, Img &out);
bool wic_decode_first(const std::string &raw, Img &out, std::string *err = nullptr);
bool wic_encode_png(const Img &im, std::string &out);
bool wic_encode_jpeg(const Img &im, int quality, std::string &out);
Img img_thumbnail(const Img &im, int maxw, int maxh, bool cubic = true);
Img img_resize(const Img &im, int nw, int nh, bool cubic = true);
Img img_rotate90(const Img &im, int cw_steps);
Img img_fit_canvas(const Img &im, int size); // transparent square
std::string img_make_ico(const Img &cover);
int exif_orientation_of(const std::string &raw);

// Photo limits from book_notes.py
constexpr int PHOTO_MAX_FRAMES = 600;
constexpr long long PHOTO_MAX_TOTAL_PIXELS = 240000000LL;
constexpr long long PHOTO_MAX_PIXELS = 20000000LL;
constexpr int PHOTO_MAX_DIM = 30000;
bool img_photo_compatible(const PhotoFrames &f, std::string *err = nullptr);
