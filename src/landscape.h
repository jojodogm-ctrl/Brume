#pragma once
#include <windows.h>
#include <gdiplus.h>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <string>
#include <thread>

namespace brume {
inline constexpr UINT wallpaperMessage = WM_APP + 8;

class Wallpaper {
    std::wstring source;
    std::unique_ptr<Gdiplus::Bitmap> logo;
    std::shared_ptr<Gdiplus::Bitmap> image;
    std::mutex mutex;
    std::condition_variable_any wake;
    bool visible = false, animate = false;
    std::atomic<bool> failed = false;
    std::jthread worker;
public:
    bool unavailable() const { return failed; }
    void update(HWND window,const std::wstring& path,bool show,bool motion);
    std::shared_ptr<Gdiplus::Bitmap> frame();
    void draw(Gdiplus::Graphics& g,Gdiplus::RectF area,bool clock);
};

void mark(Gdiplus::Graphics& g, float x, float y, float size, Gdiplus::Color color);
}
