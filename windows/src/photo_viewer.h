#pragma once
#include <windows.h>
#include <string>
#include <functional>

struct Img;
struct PhotoFrames;

class PhotoViewer {
public:
    static PhotoViewer *open(HWND owner, const std::string &raw, const std::string &ext, const std::wstring &title,
                             std::function<void()> onClosed = {});
    static PhotoViewer *openIllustration(HWND owner, Img image, int page, std::function<void()> onClosed);
    using LoadPhoto = std::function<std::string(int)>;
    void gallery(int pos, int count, LoadPhoto load);
    HWND hwnd = nullptr;
    LRESULT handle(UINT, WPARAM, LPARAM);
private:
    static PhotoViewer *create(HWND owner, PhotoFrames frames, const std::string &raw, const std::string &ext,
                               const std::wstring &title, std::function<void()> onClosed);
    PhotoViewer() = default;
    ~PhotoViewer();
    struct Impl;
    Impl *impl = nullptr;
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
};
