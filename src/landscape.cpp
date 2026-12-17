#include "landscape.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <filesystem>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

namespace brume {
using namespace Gdiplus;

void mark(Graphics& g, float x, float y, float size, Color ink) {
    auto state = g.Save();
    g.TranslateTransform(x, y);
    g.ScaleTransform(size / 32, size / 32);
    SolidBrush fill(ink);
    g.FillPie(&fill, 6, 3, 20, 20, 180, 180);
    Pen stroke(ink, 2.8f);
    stroke.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    g.DrawBezier(&stroke, 2, 19, 12, 12, 20, 24, 30, 17);
    g.DrawBezier(&stroke, 5, 25, 14, 20, 20, 30, 27, 24);
    g.Restore(state);
}

namespace {
using Microsoft::WRL::ComPtr;
using Frame = std::shared_ptr<Bitmap>;
using Clock = std::chrono::steady_clock;

std::unique_ptr<Bitmap> softMark() {
    constexpr int size = 160;
    auto image = std::make_unique<Bitmap>(size,size,PixelFormat32bppPARGB);
    {
        Graphics g(image.get());
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        mark(g,16,16,128,Color(0xffbebebe));
    }
    std::array<int,size*size> alpha{}, temp{};
    Color pixel;
    for (int i=0;i<size*size;++i) {
        image->GetPixel(i%size,i/size,&pixel);
        alpha[i] = pixel.GetAlpha();
    }
    for (int pass=0;pass<3;++pass) {
        for (int y=4;y<size-4;++y) for (int x=4;x<size-4;++x) {
            int i = y*size+x, sum = 0;
            for (int j=-4;j<=4;++j) sum += alpha[i+j];
            temp[i] = sum/9;
        }
        for (int i=4*size;i<size*(size-4);++i) {
            int sum = 0;
            for (int j=-4;j<=4;++j) sum += temp[i+j*size];
            alpha[i] = sum/9;
        }
    }
    for (int i=0;i<size*size;++i)
        image->SetPixel(i%size,i/size,Color(BYTE(alpha[i]*68/255),190,190,190));
    return image;
}

Frame loadImage(const std::wstring& path) {
    Bitmap source(path.c_str());
    UINT w = source.GetWidth(), h = source.GetHeight();
    if (!w || !h || UINT64(w)*h>100'000'000) return {};
    float scale = std::min(1.f,3840.f/std::max(w,h));
    int width = std::max(1,int(w*scale)), height = std::max(1,int(h*scale));
    auto image = std::make_shared<Bitmap>(width,height,PixelFormat32bppPARGB);
    Graphics g(image.get());
    g.Clear(Color(0xff242424));
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    if (g.DrawImage(&source,0,0,width,height)!=Ok) return {};
    return image;
}

Frame videoFrame(IMFSample* sample, IMFMediaType* type) {
    UINT32 width = 0, height = 0;
    if (FAILED(MFGetAttributeSize(type,MF_MT_FRAME_SIZE,&width,&height)) || !width || !height ||
        UINT64(width)*height>4096*2304) return {};
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return {};
    ComPtr<IMF2DBuffer> surface;
    BYTE* row = nullptr;
    LONG stride = 0;
    if (SUCCEEDED(buffer.As(&surface))) {
        if (FAILED(surface->Lock2D(&row,&stride))) return {};
    } else {
        DWORD length = 0;
        stride = LONG(MFGetAttributeUINT32(type,MF_MT_DEFAULT_STRIDE,UINT32(-int(width)*4)));
        if (FAILED(buffer->Lock(&row,nullptr,&length))) return {};
        if (std::abs(INT64(stride))*height>length) {
            buffer->Unlock();
            return {};
        }
        if (stride<0) row += (1-INT64(height))*stride;
    }
    Rect bounds(0,0,width,height);
    MFVideoArea area{};
    for (auto key : {MF_MT_MINIMUM_DISPLAY_APERTURE,MF_MT_GEOMETRIC_APERTURE}) {
        if (FAILED(type->GetBlob(key,reinterpret_cast<BYTE*>(&area),sizeof(area),nullptr))) continue;
        Rect crop(area.OffsetX.value,area.OffsetY.value,area.Area.cx,area.Area.cy);
        if (crop.Width>0 && crop.Height>0 && bounds.Contains(crop)) {
            bounds = crop;
            break;
        }
    }
    auto image = std::make_shared<Bitmap>(bounds.Width,bounds.Height,PixelFormat32bppRGB);
    BitmapData pixels{};
    row += INT64(bounds.Y)*stride+bounds.X*4;
    bounds.X = bounds.Y = 0;
    if (std::abs(INT64(stride))<width*4 || image->LockBits(&bounds,ImageLockModeWrite,PixelFormat32bppRGB,&pixels)!=Ok) {
        image.reset();
    } else {
        for (int y=0;y<bounds.Height;++y)
            std::memcpy(static_cast<BYTE*>(pixels.Scan0)+INT64(y)*pixels.Stride,row+INT64(y)*stride,bounds.Width*4);
        image->UnlockBits(&pixels);
    }
    if (surface) surface->Unlock2D();
    else buffer->Unlock();
    return image;
}

// Keep the browser usable on Windows editions without Media Foundation.
struct MediaFoundation {
    HMODULE platform = LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE readers = LoadLibraryExW(L"mfreadwrite.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    bool started = false;
    ~MediaFoundation() {
        if (started) std::bit_cast<decltype(&MFShutdown)>(GetProcAddress(platform,"MFShutdown"))();
        if (readers) FreeLibrary(readers);
        if (platform) FreeLibrary(platform);
    }
    bool open(const std::wstring& path,ComPtr<IMFSourceReader>& reader) {
        if (!platform || !readers) return false;
        auto start = std::bit_cast<decltype(&MFStartup)>(GetProcAddress(platform,"MFStartup"));
        auto attributes = std::bit_cast<decltype(&MFCreateAttributes)>(GetProcAddress(platform,"MFCreateAttributes"));
        auto mediaType = std::bit_cast<decltype(&MFCreateMediaType)>(GetProcAddress(platform,"MFCreateMediaType"));
        auto create = std::bit_cast<decltype(&MFCreateSourceReaderFromURL)>(GetProcAddress(readers,"MFCreateSourceReaderFromURL"));
        if (!start || !attributes || !mediaType || !create || FAILED(start(MF_VERSION,MFSTARTUP_FULL))) return false;
        started = true;
        ComPtr<IMFAttributes> options;
        ComPtr<IMFMediaType> type;
        return SUCCEEDED(attributes(&options,1)) &&
               SUCCEEDED(options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING,TRUE)) &&
               SUCCEEDED(create(path.c_str(),options.Get(),&reader)) &&
               SUCCEEDED(reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS,FALSE)) &&
               SUCCEEDED(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM,TRUE)) &&
               SUCCEEDED(mediaType(&type)) && SUCCEEDED(type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video)) &&
               SUCCEEDED(type->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_RGB32)) &&
               SUCCEEDED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,nullptr,type.Get()));
    }
};

bool play(const std::wstring& path,std::stop_token stop,auto present) {
    MediaFoundation media;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> type;
    constexpr DWORD stream = MF_SOURCE_READER_FIRST_VIDEO_STREAM;
    if (!media.open(path,reader)) return false;
    bool first = true;
    LONGLONG previous = 0, period = 0;
    while (!stop.stop_requested()) {
        ComPtr<IMFSample> sample;
        DWORD flags = 0;
        LONGLONG time = 0;
        if (FAILED(reader->ReadSample(stream,0,nullptr,&flags,&time,&sample)) ||
            (flags & MF_SOURCE_READERF_ERROR)) return false;
        if (!type || (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) {
            GUID format{};
            if (FAILED(reader->GetCurrentMediaType(stream,&type)) ||
                FAILED(type->GetGUID(MF_MT_SUBTYPE,&format)) || format!=MFVideoFormat_RGB32) return false;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            PROPVARIANT zero{};
            zero.vt = VT_I8;
            if (first || FAILED(reader->SetCurrentPosition(GUID_NULL,zero))) return false;
            first = true;
            continue;
        }
        if (!sample || (!first && time>previous && time-previous<320000)) continue;
        auto frame = videoFrame(sample.Get(),type.Get());
        if (!frame) return false;
        if (!first) period = std::clamp((time-previous)/10000,33LL,1000LL);
        if (!present(std::move(frame),std::chrono::milliseconds(period))) break;
        if (!period) period = 33;
        first = false;
        previous = time;
    }
    return true;
}
}

Frame Wallpaper::frame() {
    std::lock_guard lock(mutex);
    return image;
}

void Wallpaper::update(HWND window,const std::wstring& path,bool show,bool motion) {
    if (source!=path) {
        worker = {};
        failed = false;
        source = path;
        image.reset();
    }
    if (source.empty()) return;
    {
        std::lock_guard lock(mutex);
        if (visible!=show || animate!=motion) {
            visible = show;
            animate = motion;
            wake.notify_all();
        }
    }
    if (worker.joinable() || !show) return;
    worker = std::jthread([this,window](std::stop_token stop) {
        auto due = Clock::now();
        auto present = [&](Frame picture,std::chrono::milliseconds delay) {
            std::unique_lock lock(mutex);
            due += delay;
            if (image) {
                wake.wait_until(lock,stop,due,[&]{return !visible || !animate;});
                wake.wait(lock,stop,[&]{return visible && animate;});
            }
            if (stop.stop_requested()) return false;
            due = std::max(due,Clock::now());
            image = std::move(picture);
            PostMessage(window,wallpaperMessage,0,0);
            return true;
        };
        bool ok = false;
        if (SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) {
            if (!_wcsicmp(std::filesystem::path(source).extension().c_str(),L".mp4"))
                ok = play(source,stop,present);
            else if (auto picture = loadImage(source))
                ok = present(std::move(picture),std::chrono::milliseconds(0));
            CoUninitialize();
        }
        if (!ok && !stop.stop_requested()) {
            failed = true;
            PostMessage(window,wallpaperMessage,0,0);
        }
    });
}

void Wallpaper::draw(Graphics& g,RectF area,bool clock) {
    if (auto picture = frame()) {
        float w = picture->GetWidth(), h = picture->GetHeight();
        float scale = std::max(area.Width/w,area.Height/h);
        SolidBrush base(Color(0xff242424));
        g.FillRectangle(&base,area);
        g.SetInterpolationMode(InterpolationModeBilinear);
        g.DrawImage(picture.get(),area.X+(area.Width-w*scale)/2,area.Y+(area.Height-h*scale)/2,w*scale,h*scale);
        SolidBrush shade(clock ? Color(0x560b0b0c) : Color(0x18000000));
        g.FillRectangle(&shade,area);
        return;
    }
    if (!logo) logo = softMark();
    float size = std::min(area.Width,area.Height)*(clock ? .46f : .56f);
    g.DrawImage(logo.get(),area.X+(area.Width-size)/2,area.Y+area.Height*(clock ? .74f : .5f)-size/2,size,size);
}

}
