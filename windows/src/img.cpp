#include "img.h"
#include "util.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

using Microsoft::WRL::ComPtr;

static std::wstring wic_err(HRESULT hr) {
    wchar_t buf[64];
    swprintf(buf, 64, L"0x%08lX", (unsigned long)hr);
    return buf;
}

void wic_init_thread() {
    static thread_local bool done = false;
    if (!done) {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        (void)hr;
        done = true;
    }
}

static ComPtr<IWICImagingFactory> factory() {
    wic_init_thread();
    static thread_local ComPtr<IWICImagingFactory> f;
    if (!f) {
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        if (FAILED(hr)) throw std::runtime_error("无法初始化 WIC 图像组件");
    }
    return f;
}

static IWICBitmapSource *to_rgba(IWICBitmapSource *src, ComPtr<IWICFormatConverter> &conv) {
    auto f = factory();
    HRESULT hr = f->CreateFormatConverter(&conv);
    if (FAILED(hr)) throw std::runtime_error("WIC converter");
    hr = conv->Initialize(src, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) throw std::runtime_error("WIC format convert failed " + to_utf8(wic_err(hr)));
    return conv.Get();
}

static Img source_to_img(IWICBitmapSource *src) {
    ComPtr<IWICFormatConverter> conv;
    IWICBitmapSource *rgba = to_rgba(src, conv);
    UINT w = 0, h = 0;
    rgba->GetSize(&w, &h);
    if (!w || !h || w > 100000 || h > 100000) throw std::runtime_error("图片尺寸异常");
    Img im;
    im.w = (int)w; im.h = (int)h;
    im.px.resize((size_t)w * h * 4);
    HRESULT hr = rgba->CopyPixels(nullptr, w * 4, (UINT)im.px.size(), im.px.data());
    if (FAILED(hr)) throw std::runtime_error("WIC copy pixels failed");
    return im;
}

static Img exif_transpose(Img im, int orientation) {
    // 1 normal, 2 flip H, 3 rotate 180, 4 flip V, 5 transpose, 6 rotate 90 CW, 7 transverse, 8 rotate 270 CW
    auto flip_h = [](Img &a) {
        for (int y = 0; y < a.h; ++y)
            for (int x = 0; x < a.w / 2; ++x)
                for (int c = 0; c < 4; ++c)
                    std::swap(a.px[((size_t)y * a.w + x) * 4 + c], a.px[((size_t)y * a.w + (a.w - 1 - x)) * 4 + c]);
    };
    auto flip_v = [](Img &a) {
        for (int y = 0; y < a.h / 2; ++y)
            for (int x = 0; x < a.w; ++x)
                for (int c = 0; c < 4; ++c)
                    std::swap(a.px[((size_t)y * a.w + x) * 4 + c], a.px[((size_t)(a.h - 1 - y) * a.w + x) * 4 + c]);
    };
    switch (orientation) {
        case 2: flip_h(im); break;
        case 3: flip_h(im); flip_v(im); break;
        case 4: flip_v(im); break;
        case 5: im = img_rotate90(im, 1); flip_h(im); break;
        case 6: im = img_rotate90(im, 1); break;
        case 7: im = img_rotate90(im, 1); flip_h(im); flip_v(im); break;
        case 8: im = img_rotate90(im, 3); break;
        default: break;
    }
    return im;
}

int exif_orientation_of(const std::string &raw) {
    if (raw.size() < 4 || (unsigned char)raw[0] != 0xFF || (unsigned char)raw[1] != 0xD8) return 1;
    try {
        auto f = factory();
        ComPtr<IStream> stream;
        HGLOBAL hglob = GlobalAlloc(GMEM_MOVEABLE, raw.size());
        if (!hglob) return 1;
        void *p = GlobalLock(hglob);
        memcpy(p, raw.data(), raw.size());
        GlobalUnlock(hglob);
        if (FAILED(CreateStreamOnHGlobal(hglob, TRUE, &stream))) { GlobalFree(hglob); return 1; }
        ComPtr<IWICBitmapDecoder> dec;
        if (FAILED(f->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec))) return 1;
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(dec->GetFrame(0, &frame))) return 1;
        ComPtr<IWICMetadataQueryReader> meta;
        if (FAILED(frame->GetMetadataQueryReader(&meta))) return 1;
        PROPVARIANT v; PropVariantInit(&v);
        int orient = 1;
        if (SUCCEEDED(meta->GetMetadataByName(L"/app1/ifd/{ushort=274}", &v))) {
            if (v.vt == VT_UI2) orient = v.uiVal;
            else if (v.vt == VT_UI4) orient = (int)v.ulVal;
        }
        PropVariantClear(&v);
        return orient ? orient : 1;
    } catch (...) { return 1; }
}

static bool decode_first(const std::string &raw, Img &out, std::string *err, int w, int h) {
    try {
        auto f = factory();
        ComPtr<IStream> stream;
        HGLOBAL hglob = GlobalAlloc(GMEM_MOVEABLE, raw.size());
        if (!hglob) { if (err) *err = "内存不足"; return false; }
        void *p = GlobalLock(hglob);
        if (p && !raw.empty()) memcpy(p, raw.data(), raw.size());
        GlobalUnlock(hglob);
        if (FAILED(CreateStreamOnHGlobal(hglob, TRUE, &stream))) { GlobalFree(hglob); if (err) *err = "stream"; return false; }
        ComPtr<IWICBitmapDecoder> dec;
        HRESULT hr = f->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec);
        if (FAILED(hr)) { if (err) *err = "无法解码图片 " + to_utf8(wic_err(hr)); return false; }
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(dec->GetFrame(0, &frame))) { if (err) *err = "没有图片帧"; return false; }
        int orient = exif_orientation_of(raw);
        UINT fw = 0, fh = 0;
        if (FAILED(frame->GetSize(&fw,&fh)) || !fw || !fh) return false;
        if (w > 0 && h > 0) {
            if (fw > PHOTO_MAX_DIM || fh > PHOTO_MAX_DIM || (long long)fw*fh > PHOTO_MAX_PIXELS) return false;
            if (orient >= 5 && orient <= 8) std::swap(w,h);
        }
        if (w > 0 && h > 0 && (fw > (UINT)w || fh > (UINT)h)) {
            // Reduce the decoded frame before allocating an RGBA buffer.
            double k = std::min((double)w/fw,(double)h/fh);
            ComPtr<IWICBitmapScaler> scaler;
            if (FAILED(f->CreateBitmapScaler(&scaler)) ||
                FAILED(scaler->Initialize(frame.Get(), std::max(1u,(UINT)(fw*k+.5)),
                       std::max(1u,(UINT)(fh*k+.5)), WICBitmapInterpolationModeFant))) return false;
            out = source_to_img(scaler.Get());
        } else out = source_to_img(frame.Get());
        if (orient > 1) out = exif_transpose(std::move(out), orient);
        return true;
    } catch (const std::exception &e) {
        if (err) *err = e.what();
        return false;
    }
}

bool wic_decode_first(const std::string &raw, Img &out, std::string *err) {
    return decode_first(raw,out,err,0,0);
}
bool wic_decode_preview(const std::string &raw, int w, int h, Img &out) {
    return decode_first(raw,out,nullptr,w,h);
}

static const wchar_t *guid_name(const GUID &g) {
    if (IsEqualGUID(g, GUID_ContainerFormatPng)) return L"PNG";
    if (IsEqualGUID(g, GUID_ContainerFormatJpeg)) return L"JPEG";
    if (IsEqualGUID(g, GUID_ContainerFormatGif)) return L"GIF";
    if (IsEqualGUID(g, GUID_ContainerFormatBmp)) return L"BMP";
    if (IsEqualGUID(g, GUID_ContainerFormatTiff)) return L"TIFF";
    if (IsEqualGUID(g, GUID_ContainerFormatIco)) return L"ICO";
    if (IsEqualGUID(g, GUID_ContainerFormatWebp)) return L"WEBP";
    if (IsEqualGUID(g, GUID_ContainerFormatHeif)) return L"HEIF";
    return L"UNKNOWN";
}

static std::string ext_for_format(const std::string &f) {
    if (f == "PNG") return "png";
    if (f == "JPEG") return "jpg";
    if (f == "GIF") return "gif";
    if (f == "WEBP") return "webp";
    if (f == "AVIF") return "avif";
    if (f == "BMP") return "bmp";
    if (f == "ICO") return "ico";
    if (f == "TIFF" || f == "TIF") return "tif";
    return "";
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static bool ico_dib(const uint8_t *p, size_t n, Img &im) {
    if (n < 40) return false;
    uint32_t hdr = rd32(p);
    int W = (int)rd32(p + 4), Hfull = (int)rd32(p + 8);
    uint16_t bpp = rd16(p + 14);
    uint32_t comp = rd32(p + 16), clrUsed = rd32(p + 32);
    if (hdr < 40 || W <= 0 || Hfull <= 0) return false;
    int H = Hfull / 2;
    if (H <= 0 || W > PHOTO_MAX_DIM || H > PHOTO_MAX_DIM || (long long)W * H > PHOTO_MAX_PIXELS) return false;
    if (comp != 0 && comp != 3) return false;
    if (bpp != 32 && bpp != 24 && bpp != 8 && bpp != 4 && bpp != 1) return false;
    size_t paletteCount = bpp <= 8 ? (clrUsed ? clrUsed : (1u << bpp)) : 0;
    size_t palOff = (size_t)hdr;
    size_t dataOff = palOff + paletteCount * 4;
    size_t xorStride = ((size_t)W * bpp + 31) / 32 * 4;
    if (dataOff + xorStride * H > n) return false;
    im = {};
    im.w = W; im.h = H; im.px.assign((size_t)W * H * 4, 0);
    bool anyAlpha = false;
    for (int y = 0; y < H; ++y) {
        const uint8_t *row = p + dataOff + (size_t)(H - 1 - y) * xorStride;
        uint8_t *dst = &im.px[(size_t)y * W * 4];
        for (int x = 0; x < W; ++x) {
            uint8_t r = 0, g = 0, b = 0, a = 255;
            if (bpp == 32) { b = row[x * 4]; g = row[x * 4 + 1]; r = row[x * 4 + 2]; a = row[x * 4 + 3]; if (a) anyAlpha = true; }
            else if (bpp == 24) { b = row[x * 3]; g = row[x * 3 + 1]; r = row[x * 3 + 2]; }
            else {
                int idx = bpp == 8 ? row[x] : bpp == 4 ? ((x & 1) ? (row[x / 2] & 15) : (row[x / 2] >> 4)) : ((row[x / 8] >> (7 - (x & 7))) & 1);
                if ((size_t)idx < paletteCount && palOff + (size_t)idx * 4 + 3 <= n) { b = p[palOff + idx * 4]; g = p[palOff + idx * 4 + 1]; r = p[palOff + idx * 4 + 2]; }
            }
            dst[x * 4] = r; dst[x * 4 + 1] = g; dst[x * 4 + 2] = b; dst[x * 4 + 3] = a;
        }
    }
    if (bpp == 32 && !anyAlpha)
        for (size_t i = 0; i < (size_t)W * H; ++i) im.px[i * 4 + 3] = 255;
    // AND mask: 1 bit per pixel, rows padded to 4 bytes and stored bottom-up.
    size_t maskStride = ((size_t)W + 31) / 32 * 4;
    size_t maskOff = dataOff + xorStride * H;
    if (bpp != 32 && maskOff + maskStride * H <= n) {
        for (int y = 0; y < H; ++y) {
            const uint8_t *mrow = p + maskOff + (size_t)(H - 1 - y) * maskStride;
            uint8_t *dst = &im.px[(size_t)y * W * 4];
            for (int x = 0; x < W; ++x)
                if ((mrow[x / 8] >> (7 - (x & 7))) & 1) dst[x * 4 + 3] = 0;
        }
    }
    return true;
}

// WIC's ICO decoder rejects valid non-square icons produced by Pillow. Parse ICO containers
// ourselves: PNG entries go through WIC, DIB entries decode from BITMAPINFOHEADER.
static bool ico_decode(const std::string &raw, PhotoFrames &out, std::string *err) {
    if (raw.size() < 6) return false;
    const uint8_t *p = (const uint8_t *)raw.data();
    if (p[0] || p[1] || p[2] != 1 || p[3] != 0) return false;
    int count = rd16(p + 4);
    if (count <= 0 || count > 64 || raw.size() < (size_t)(6 + 16 * count)) return false;
    int best = -1; long long bestScore = -1;
    for (int i = 0; i < count; ++i) {
        const uint8_t *e = p + 6 + 16 * i;
        int w = e[0] ? e[0] : 256, h = e[1] ? e[1] : 256;
        long long score = (long long)w * h * (1 + rd16(e + 6));
        if (score > bestScore) { bestScore = score; best = i; }
    }
    if (best < 0) return false;
    const uint8_t *e = p + 6 + 16 * best;
    uint32_t size = rd32(e + 8), off = rd32(e + 12);
    if ((size_t)off + size > raw.size() || size < 8) { if (err) *err = "图标数据损坏"; return false; }
    const uint8_t *data = p + off;
    if (!memcmp(data, "\x89PNG\r\n\x1a\n", 8)) {
        PhotoFrames tmp;
        std::string subErr;
        if (!wic_decode_photo(std::string((const char *)data, size), tmp, &subErr, false)) {
            if (err) *err = subErr;
            return false;
        }
        out = std::move(tmp);
        out.format = "ICO";
        out.ext = "ico";
        out.frames.resize(1);
        out.delays_ms.resize(1, 90);
        return true;
    }
    Img im;
    if (!ico_dib(data, size, im)) { if (err) *err = "不支持的图标编码"; return false; }
    out = {};
    out.format = "ICO";
    out.ext = "ico";
    out.frames.push_back(std::move(im));
    out.delays_ms.push_back(90);
    return true;
}

// WIC GIF frames are rectangles, not independent full-screen images.
// Retain the compressed stream, one canvas and (only for disposal 3) a saved rectangle.
struct GifStream {
    struct Piece { int x,y,w,h,dispose; };
    ComPtr<IWICBitmapDecoder> decoder;
    std::vector<Piece> parts;
    std::vector<uint8_t> saved;
    int current=-1;
    static int field(IWICMetadataQueryReader *meta, const wchar_t *path, int fallback=0) {
        PROPVARIANT v; PropVariantInit(&v);
        int result=fallback;
        if (meta && SUCCEEDED(meta->GetMetadataByName(path,&v))) {
            if (v.vt==VT_UI2) result=v.uiVal;
            if (v.vt==VT_UI1) result=v.bVal;
        }
        PropVariantClear(&v);
        return result;
    }
    void init(IWICBitmapDecoder *dec, const std::string &raw, int n, PhotoFrames &out) {
        if (raw.size()<13 || n>PHOTO_MAX_FRAMES) throw std::runtime_error("GIF 数据异常或帧数过多");
        decoder=dec;
        auto data=(const uint8_t*)raw.data();
        int w=rd16(data+6), h=rd16(data+8);
        if (!w || !h || w>PHOTO_MAX_DIM || h>PHOTO_MAX_DIM || 1LL*w*h>PHOTO_MAX_PIXELS)
            throw std::runtime_error("GIF 画布过大");
        long long pixels=0;
        for (int i=0;i<n;++i) {
            ComPtr<IWICBitmapFrameDecode> frame;
            ComPtr<IWICMetadataQueryReader> m;
            UINT fw=0,fh=0;
            if (FAILED(dec->GetFrame(i,&frame)) || FAILED(frame->GetSize(&fw,&fh)) ||
                FAILED(frame->GetMetadataQueryReader(&m))) throw std::runtime_error("无法读取 GIF 帧");
            int x=field(m.Get(),L"/imgdesc/Left"), y=field(m.Get(),L"/imgdesc/Top");
            if (!fw || !fh || fw>(UINT)w || fh>(UINT)h || x+fw>w || y+fh>h ||
                (pixels+=1LL*fw*fh)>PHOTO_MAX_TOTAL_PIXELS) throw std::runtime_error("GIF 帧尺寸异常或过大");
            parts.push_back({x,y,(int)fw,(int)fh,field(m.Get(),L"/grctlext/Disposal")});
            int delay=field(m.Get(),L"/grctlext/Delay",10)*10;
            out.delays_ms.push_back(delay<20 ? 100 : delay);
        }
        out.frames.push_back({w,h,std::vector<uint8_t>((size_t)w*h*4)});
        draw(0,out.frames[0]);
    }
    void draw(int i, Img &canvas) {
        if (i<0 || i>=(int)parts.size()) throw std::runtime_error("GIF 帧序号异常");
        if (i==current) return;
        if (i<current) { current=-1; std::fill(canvas.px.begin(),canvas.px.end(),0); }
        auto row=[&](const Piece &p,int y) { return canvas.px.data()+((size_t)(p.y+y)*canvas.w+p.x)*4; };
        while (current<i) {
            ComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(decoder->GetFrame(current+1,&frame))) throw std::runtime_error("GIF 帧读取失败");
            Img tile=source_to_img(frame.Get());
            if (current>=0) {
                const auto &p=parts[current];
                if (p.dispose==2 || p.dispose==3) for (int y=0;y<p.h;++y) {
                    if (p.dispose==2) memset(row(p,y),0,p.w*4);
                    else memcpy(row(p,y),saved.data()+(size_t)y*p.w*4,p.w*4);
                }
            }
            const auto &p=parts[++current];
            if (p.dispose==3) saved.resize(tile.px.size());
            for (int y=0;y<p.h;++y) {
                auto dst=row(p,y), src=tile.px.data()+(size_t)y*p.w*4;
                if (p.dispose==3) memcpy(saved.data()+(size_t)y*p.w*4,dst,p.w*4);
                for (int x=0;x<p.w;++x,src+=4,dst+=4) if (src[3]) memcpy(dst,src,4);
            }
        }
    }
};
const Img &PhotoFrames::at(int i) {
    if (!gif) return frames.at(i);
    gif->draw(i,frames.front());
    return frames.front();
}

bool wic_decode_photo(const std::string &raw, PhotoFrames &out, std::string *err, bool all_frames) {
    out = {};
    if (raw.empty() || raw.size() > 12u * 1024 * 1024) { if (err) *err = "图片大小异常"; return false; }
    if (raw.size() >= 6 && (unsigned char)raw[0] == 0 && (unsigned char)raw[1] == 0 && (unsigned char)raw[2] == 1 && (unsigned char)raw[3] == 0) {
        PhotoFrames ico;
        std::string e2;
        if (ico_decode(raw, ico, &e2)) { out = std::move(ico); return true; }
    }
    try {
        auto f = factory();
        ComPtr<IStream> stream;
        HGLOBAL hglob = GlobalAlloc(GMEM_MOVEABLE, raw.size());
        if (!hglob) { if (err) *err = "内存不足"; return false; }
        void *p = GlobalLock(hglob);
        if (p) memcpy(p, raw.data(), raw.size());
        GlobalUnlock(hglob);
        if (FAILED(CreateStreamOnHGlobal(hglob, TRUE, &stream))) { GlobalFree(hglob); if (err) *err = "stream"; return false; }
        ComPtr<IWICBitmapDecoder> dec;
        HRESULT hr = f->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec);
        if (FAILED(hr)) { if (err) *err = "无法解码图片 " + to_utf8(wic_err(hr)); return false; }
        GUID fmt; dec->GetContainerFormat(&fmt);
        std::wstring wname = guid_name(fmt);
        // Some codecs identify AVIF/WebP through magic when WIC returns unknown.
        if (raw.size() >= 12 && !memcmp(raw.data()+4, "ftyp", 4) &&
            (!memcmp(raw.data()+8, "avif", 4) || !memcmp(raw.data()+8, "avis", 4))) wname = L"AVIF";
        if (wname == L"UNKNOWN") {
            if (raw.size() > 12 && !memcmp(raw.data() + 8, "WEBP", 4)) wname = L"WEBP";
            else if (raw.size() > 2 && raw[0] == 'B' && raw[1] == 'M') wname = L"BMP";
        }
        out.format = to_utf8(wname);
        out.ext = ext_for_format(out.format);
        if (out.ext.empty()) { if (err) *err = "不支持的图片格式"; return false; }
        UINT count = 0;
        dec->GetFrameCount(&count);
        if (count == 0 || count > 1000) { if (err) *err = "图片帧数异常"; return false; }
        if (out.ext=="gif") {
            out.gif=std::make_shared<GifStream>();
            out.gif->init(dec.Get(),raw,all_frames ? count : 1,out);
            return true;
        }
        int orient = exif_orientation_of(raw);
        UINT total = all_frames ? count : 1;
        long long pixels_sum = 0;
        for (UINT i = 0; i < total; ++i) {
            ComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(dec->GetFrame(i, &frame))) { if (err) *err = "图片帧读取失败"; return false; }
            UINT fw=0,fh=0;
            if (FAILED(frame->GetSize(&fw,&fh)) || !fw || !fh || fw>PHOTO_MAX_DIM || fh>PHOTO_MAX_DIM ||
                1LL*fw*fh>PHOTO_MAX_PIXELS) { if (err) *err="图片尺寸过大"; return false; }
            Img im = source_to_img(frame.Get());
            if (im.w <= 0 || im.h <= 0 || im.w > PHOTO_MAX_DIM || im.h > PHOTO_MAX_DIM ||
                (long long)im.w * im.h > PHOTO_MAX_PIXELS) { if (err) *err = "图片尺寸过大"; return false; }
            pixels_sum += (long long)im.w * im.h;
            if ((int)(i + 1) > PHOTO_MAX_FRAMES || pixels_sum > PHOTO_MAX_TOTAL_PIXELS) { if (err) *err = "动图帧过多"; return false; }
            if (out.ext == "tif" && i > 0) { if (err) *err = "TIFF 不支持多页"; return false; }
            if (orient > 1) im = exif_transpose(std::move(im), orient);
            out.frames.push_back(std::move(im));
            int delay = 90;
            ComPtr<IWICMetadataQueryReader> meta;
            if (SUCCEEDED(frame->GetMetadataQueryReader(&meta))) {
                PROPVARIANT v; PropVariantInit(&v);
                if (SUCCEEDED(meta->GetMetadataByName(L"/grctlext/Delay", &v)) && v.vt == VT_UI2) delay = std::max(30, (int)v.uiVal * 10);
                else if (SUCCEEDED(meta->GetMetadataByName(L"/ANIM/FrameDuration", &v)) && v.vt == VT_UI4) delay = std::max(30, (int)v.ulVal / 10);
                PropVariantClear(&v);
            }
            out.delays_ms.push_back(delay);
            if (!all_frames) break;
        }
        return true;
    } catch (const std::exception &e) {
        if (err) *err = e.what();
        return false;
    }
}

bool img_photo_compatible(const PhotoFrames &f, std::string *err) {
    if (f.frames.empty()) { if (err) *err = "没有图片帧"; return false; }
    long long total = 0;
    for (auto &im : f.frames) {
        if (im.w <= 0 || im.h <= 0 || im.w > PHOTO_MAX_DIM || im.h > PHOTO_MAX_DIM || (long long)im.w * im.h > PHOTO_MAX_PIXELS) {
            if (err) *err = "图片尺寸过大"; return false;
        }
        total += (long long)im.w * im.h;
    }
    if ((int)f.frames.size() > PHOTO_MAX_FRAMES || total > PHOTO_MAX_TOTAL_PIXELS) { if (err) *err = "图片帧过多"; return false; }
    if (f.ext == "tif" && f.frames.size() > 1) { if (err) *err = "TIFF 不支持多页"; return false; }
    return true;
}

Img img_resize(const Img &im, int nw, int nh, bool cubic) {
    if (im.empty() || nw <= 0 || nh <= 0) return {};
    if (nw == im.w && nh == im.h) return im;
    auto f = factory();
    ComPtr<IWICBitmap> src;
    HRESULT hr = f->CreateBitmapFromMemory(im.w, im.h, GUID_WICPixelFormat32bppRGBA, (UINT)im.w * 4,
                                          (UINT)im.px.size(), const_cast<BYTE *>(im.px.data()), &src);
    if (FAILED(hr)) throw std::runtime_error("WIC 创建位图失败");
    ComPtr<IWICBitmapScaler> scaler;
    hr = f->CreateBitmapScaler(&scaler);
    if (FAILED(hr)) throw std::runtime_error("WIC 缩放器失败");
    hr = scaler->Initialize(src.Get(), (UINT)nw, (UINT)nh, cubic ? WICBitmapInterpolationModeCubic : WICBitmapInterpolationModeFant);
    if (FAILED(hr)) throw std::runtime_error("WIC 缩放失败");
    return source_to_img(scaler.Get());
}

Img img_thumbnail(const Img &im, int maxw, int maxh, bool cubic) {
    if (im.empty() || maxw <= 0 || maxh <= 0) return {};
    double s = std::min(1.0, std::min((double)maxw / im.w, (double)maxh / im.h));
    int nw = std::max(1, (int)std::floor(im.w * s + 0.5));
    int nh = std::max(1, (int)std::floor(im.h * s + 0.5));
    return img_resize(im, nw, nh, cubic);
}

Img img_rotate90(const Img &im, int cw) {
    cw = ((cw % 4) + 4) % 4;
    if (im.empty() || cw == 0) return im;
    Img out;
    if (cw == 2) {
        out.w = im.w; out.h = im.h; out.px.resize(im.px.size());
        for (int y = 0; y < im.h; ++y)
            for (int x = 0; x < im.w; ++x)
                memcpy(&out.px[((size_t)(im.h - 1 - y) * im.w + (im.w - 1 - x)) * 4], &im.px[((size_t)y * im.w + x) * 4], 4);
        return out;
    }
    out.w = im.h; out.h = im.w;
    out.px.resize((size_t)out.w * out.h * 4);
    for (int y = 0; y < im.h; ++y) {
        for (int x = 0; x < im.w; ++x) {
            int nx, ny;
            if (cw == 1) { nx = im.h - 1 - y; ny = x; }      // 90 clockwise
            else { nx = y; ny = im.w - 1 - x; }              // 90 counter-clockwise
            memcpy(&out.px[((size_t)ny * out.w + nx) * 4], &im.px[((size_t)y * im.w + x) * 4], 4);
        }
    }
    return out;
}

Img img_fit_canvas(const Img &im, int size) {
    Img canvas;
    canvas.w = canvas.h = size;
    canvas.px.assign((size_t)size * size * 4, 0);
    if (im.empty()) return canvas;
    Img fit = img_thumbnail(im, size, size);
    int ox = (size - fit.w) / 2, oy = (size - fit.h) / 2;
    for (int y = 0; y < fit.h; ++y)
        memcpy(&canvas.px[((size_t)(y + oy) * size + ox) * 4], &fit.px[(size_t)y * fit.w * 4], (size_t)fit.w * 4);
    return canvas;
}

bool wic_encode_png(const Img &im, std::string &out) {
    out.clear();
    if (im.empty()) return false;
    try {
        auto f = factory();
        ComPtr<IWICBitmap> bmp;
        if (FAILED(f->CreateBitmapFromMemory(im.w, im.h, GUID_WICPixelFormat32bppRGBA, (UINT)im.w * 4,
                                             (UINT)im.px.size(), const_cast<BYTE *>(im.px.data()), &bmp))) return false;
        ComPtr<IStream> stream;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;
        ComPtr<IWICBitmapEncoder> enc;
        if (FAILED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc))) return false;
        if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
        ComPtr<IWICBitmapFrameEncode> frame;
        if (FAILED(enc->CreateNewFrame(&frame, nullptr))) return false;
        if (FAILED(frame->Initialize(nullptr))) return false;
        if (FAILED(frame->SetSize(im.w, im.h))) return false;
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppRGBA;
        frame->SetPixelFormat(&pf);
        if (FAILED(frame->WriteSource(bmp.Get(), nullptr))) return false;
        if (FAILED(frame->Commit())) return false;
        if (FAILED(enc->Commit())) return false;
        HGLOBAL hg = nullptr;
        if (FAILED(GetHGlobalFromStream(stream.Get(), &hg))) return false;
        SIZE_T n = GlobalSize(hg);
        void *p = GlobalLock(hg);
        out.assign((const char *)p, n);
        GlobalUnlock(hg);
        return true;
    } catch (...) { return false; }
}

bool wic_encode_jpeg(const Img &im, int quality, std::string &out) {
    out.clear();
    if (im.empty()) return false;
    try {
        auto f = factory();
        // JPEG has no alpha: composite onto white.
        Img rgb = im;
        for (size_t i = 0; i < rgb.px.size(); i += 4) {
            unsigned a = rgb.px[i + 3];
            for (int c = 0; c < 3; ++c) rgb.px[i + c] = (uint8_t)((rgb.px[i + c] * a + 255 * (255 - a) + 127) / 255);
            rgb.px[i + 3] = 255;
        }
        ComPtr<IWICBitmap> bmp;
        if (FAILED(f->CreateBitmapFromMemory(rgb.w, rgb.h, GUID_WICPixelFormat32bppRGBA, (UINT)rgb.w * 4,
                                             (UINT)rgb.px.size(), const_cast<BYTE *>(rgb.px.data()), &bmp))) return false;
        ComPtr<IStream> stream;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;
        ComPtr<IWICBitmapEncoder> enc;
        if (FAILED(f->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc))) return false;
        if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> bag;
        if (FAILED(enc->CreateNewFrame(&frame, &bag))) return false;
        if (bag) {
            PROPBAG2 opt{};
            wchar_t name[] = L"ImageQuality";
            opt.pstrName = name;
            VARIANT v; VariantInit(&v); v.vt = VT_R4; v.fltVal = (float)quality / 100.0f;
            bag->Write(1, &opt, &v);
        }
        if (FAILED(frame->Initialize(bag.Get()))) return false;
        if (FAILED(frame->SetSize(rgb.w, rgb.h))) return false;
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppRGBA;
        frame->SetPixelFormat(&pf);
        if (FAILED(frame->WriteSource(bmp.Get(), nullptr))) return false;
        if (FAILED(frame->Commit())) return false;
        if (FAILED(enc->Commit())) return false;
        HGLOBAL hg = nullptr;
        if (FAILED(GetHGlobalFromStream(stream.Get(), &hg))) return false;
        SIZE_T n = GlobalSize(hg);
        void *p = GlobalLock(hg);
        out.assign((const char *)p, n);
        GlobalUnlock(hg);
        return true;
    } catch (...) { return false; }
}

std::string img_make_ico(const Img &cover) {
    static const int SIZES[] = {16, 20, 24, 32, 40, 48, 64, 96, 128, 256};
    Img canvas = img_fit_canvas(cover, 256);
    struct Entry { int size; std::string data; };
    std::vector<Entry> entries;
    for (int sz : SIZES) {
        Img im = img_resize(canvas, sz, sz, true);
        if (sz == 256) {
            std::string png;
            if (!wic_encode_png(im, png) || png.empty()) return {};
            entries.push_back({sz, png});
        } else {
            // 32bpp BMP DIB + 1bpp AND mask.
            size_t xor_bytes = (size_t)sz * sz * 4;
            size_t and_row = ((sz + 31) / 32) * 4;
            size_t and_bytes = (size_t)and_row * sz;
            std::string data;
            data.resize(40 + xor_bytes + and_bytes, '\0');
            uint8_t *p = (uint8_t *)&data[0];
            auto put32 = [&](int off, uint32_t v) { memcpy(p + off, &v, 4); };
            auto put16 = [&](int off, uint16_t v) { memcpy(p + off, &v, 2); };
            put32(0, 40); put32(4, (uint32_t)sz); put32(8, (uint32_t)sz * 2); put16(12, 1); put16(14, 32);
            put32(16, 0); put32(20, (uint32_t)xor_bytes); put32(24, 0); put32(28, 0); put32(32, 0); put32(36, 0);
            for (int y = 0; y < sz; ++y) {
                uint8_t *dst = p + 40 + (size_t)(sz - 1 - y) * sz * 4;
                const uint8_t *src = &im.px[(size_t)y * sz * 4];
                for (int x = 0; x < sz; ++x) {
                    dst[x * 4 + 0] = src[x * 4 + 2]; // B
                    dst[x * 4 + 1] = src[x * 4 + 1]; // G
                    dst[x * 4 + 2] = src[x * 4 + 0]; // R
                    dst[x * 4 + 3] = src[x * 4 + 3]; // A
                }
            }
            entries.push_back({sz, data});
        }
    }
    std::string ico;
    ico.resize(6 + 16 * entries.size(), '\0');
    uint8_t *h = (uint8_t *)&ico[0];
    auto put16 = [&](size_t off, uint16_t v) { memcpy(h + off, &v, 2); };
    auto put32 = [&](size_t off, uint32_t v) { memcpy(h + off, &v, 4); };
    put16(0, 0); put16(2, 1); put16(4, (uint16_t)entries.size());
    uint32_t offset = 6 + 16 * (uint32_t)entries.size();
    for (size_t i = 0; i < entries.size(); ++i) {
        size_t e = 6 + i * 16;
        int sz = entries[i].size;
        h[e + 0] = (uint8_t)(sz >= 256 ? 0 : sz);
        h[e + 1] = (uint8_t)(sz >= 256 ? 0 : sz);
        h[e + 2] = 0; h[e + 3] = 0;
        put16(e + 4, 1); put16(e + 6, 32);
        put32(e + 8, (uint32_t)entries[i].data.size());
        put32(e + 12, offset);
        ico += entries[i].data;
        offset += (uint32_t)entries[i].data.size();
    }
    return ico;
}
