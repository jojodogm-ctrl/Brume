#include "window.h"
#include "catalog.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <shlwapi.h>
#include <algorithm>
#include <cmath>
#include <ctime>

namespace brume {
using namespace Gdiplus;
using enum Action;

namespace {
Color neutral(BYTE opacity) {
    return Color(opacity,accentGray,accentGray,accentGray);
}

const Color light(0xfff8f8f8), muted(0xffd3d3d3), faint(0xffa6a6a6), peach(0xffffbd91),
            emphasis = neutral(255), focusColor(0xff303030), highlight(0x18ffffff), edge(0x24ffffff);
const wchar_t* body = L"Segoe UI";
const wchar_t* bold = L"Segoe UI Semibold";

void rounded(GraphicsPath& path, RectF b, float r) {
    float d = std::min({2*r,b.Width,b.Height});
    path.AddArc(b.X,b.Y,d,d,180,90);
    path.AddArc(b.GetRight()-d,b.Y,d,d,270,90);
    path.AddArc(b.GetRight()-d,b.GetBottom()-d,d,d,0,90);
    path.AddArc(b.X,b.GetBottom()-d,d,d,90,90);
    path.CloseFigure();
}

void box(Graphics& g, RectF b, float radius, Color fill, Color outline = Color(0u)) {
    GraphicsPath path;
    rounded(path,b,radius);
    SolidBrush paint(fill);
    g.FillPath(&paint,&path);
    if (outline.GetAlpha()) {
        Pen pen(outline,1);
        g.DrawPath(&pen,&path);
    }
}

void layer(Graphics& g, Bitmap& bitmap, int left, int top, float opacity, int width=0, int height=0) {
    if (opacity<=0) return;
    auto state = g.Save();
    g.ResetTransform();
    g.SetInterpolationMode(InterpolationModeNearestNeighbor);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    int w = bitmap.GetWidth(), h = bitmap.GetHeight();
    Rect target(left,top,width ? width : w,height ? height : h);
    if (opacity>=1) g.DrawImage(&bitmap,target);
    else {
        ColorMatrix color{};
        for (int i=0;i<5;++i) color.m[i][i] = i==3 ? opacity : 1;
        ImageAttributes attrs;
        attrs.SetColorMatrix(&color);
        g.DrawImage(&bitmap,target,0,0,w,h,UnitPixel,&attrs);
    }
    g.Restore(state);
}

struct Skeleton {
    float phase = 0, opacity = 1;
    Skeleton(bool animate, float alpha = 1) : opacity(alpha) {
        if (animate) phase = float(GetTickCount64()%1600)*.003927f;
    }

    void bar(Graphics& g, RectF r, float weight = 1, float radius = 4) const {
        if (opacity<=0 || r.Width<=0 || r.Height<=0) return;
        float pulse = phase ? std::sin(phase-r.Y*.012f-r.X*.005f) : 0;
        box(g,r,radius,Color(BYTE((29+9*pulse)*weight*opacity),236,236,236));
    }
};

struct LabelRenderer {
    struct Style {
        std::wstring family;
        float size;
        StringAlignment align;
        bool filename;
        ComPtr<IDWriteTextFormat> format;
    };
    std::vector<Style> styles;
    ComPtr<IDWriteFactory> write;
    ComPtr<ID2D1Factory> drawing;
    ComPtr<IWICImagingFactory> imaging;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    int width = 0, height = 0;

    LabelRenderer() {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(write.GetAddressOf()));
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,drawing.GetAddressOf());
        CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&imaging));
    }

    bool fit(int w, int h) {
        if (!write || !drawing || !imaging || w<1 || h<1) return false;
        if (brush && w<=width && h<=height) return true;
        brush.Reset();
        target.Reset();
        width = std::max(width,w);
        height = std::max(height,h);
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        if (FAILED(imaging->CreateBitmap(width,height,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,&bitmap)) ||
            FAILED(drawing->CreateWicBitmapRenderTarget(bitmap.Get(),props,&target))) return false;
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        return SUCCEEDED(target->CreateSolidColorBrush(D2D1::ColorF(0u),&brush));
    }

    IDWriteTextFormat* style(float size, const wchar_t* family, StringAlignment align, bool filename) {
        if (!write) return nullptr;
        for (auto& s : styles)
            if (s.size==size && s.align==align && s.filename==filename && s.family==family) return s.format.Get();
        auto weight = family==bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD :
                      wcscmp(family,L"Segoe UI Light")==0 ? DWRITE_FONT_WEIGHT_LIGHT : DWRITE_FONT_WEIGHT_NORMAL;
        ComPtr<IDWriteTextFormat> format;
        if (FAILED(write->CreateTextFormat(weight==DWRITE_FONT_WEIGHT_NORMAL ? family : body,nullptr,weight,
            DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size,L"fr-FR",&format))) return nullptr;
        format->SetTextAlignment(align==StringAlignmentNear ? DWRITE_TEXT_ALIGNMENT_LEADING :
                                 align==StringAlignmentFar ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER,filename ? UINT('.') : 0u,filename ? 1u : 0u};
        ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(write->CreateEllipsisTrimmingSign(format.Get(),&ellipsis)))
            format->SetTrimming(&trim,ellipsis.Get());
        if (styles.size()>=48) styles.clear();
        styles.push_back({family,size,align,filename,std::move(format)});
        return styles.back().format.Get();
    }

    float measure(const std::wstring& str, float size, const wchar_t* family, int* fit = nullptr) {
        auto format = style(size,family,StringAlignmentNear,false);
        ComPtr<IDWriteTextLayout> layout;
        DWRITE_TEXT_METRICS metrics{};
        if (fit) *fit = int(str.size());
        if (!format || FAILED(write->CreateTextLayout(str.data(),UINT(str.size()),format,100000,100,&layout)) ||
            FAILED(layout->GetMetrics(&metrics))) return str.size()*size*.6f;
        if (fit && metrics.width>258) {
            BOOL trailing, inside;
            DWRITE_HIT_TEST_METRICS hit{};
            if (SUCCEEDED(layout->HitTestPoint(258,50,&trailing,&inside,&hit))) *fit = hit.textPosition;
        }
        return std::ceil(metrics.widthIncludingTrailingWhitespace);
    }

    bool paint(Graphics& g, PointF at, int w, int h, const std::wstring& str, float size,
               Color ink, const wchar_t* family, StringAlignment align, bool filename) {
        if (!fit(w,h)) return false;
        auto format = style(size,family,align,filename);
        if (!format) return false;

        auto area = D2D1::RectF(0,0,float(w),float(h));
        target->BeginDraw();
        target->PushAxisAlignedClip(area,D2D1_ANTIALIAS_MODE_ALIASED);
        target->Clear(D2D1::ColorF(0u,0.f));
        brush->SetColor(D2D1::ColorF(ink.GetValue() & 0xffffff,ink.GetAlpha()/255.f));
        target->DrawText(str.data(),UINT(str.size()),format,D2D1::RectF(1,0,w-1.f,float(h)),brush.Get());
        target->PopAxisAlignedClip();
        if (FAILED(target->EndDraw())) {
            brush.Reset();
            return false;
        }

        WICRect rect{0,0,w,h};
        ComPtr<IWICBitmapLock> lock;
        UINT stride, bytes;
        BYTE* data;
        if (FAILED(bitmap->Lock(&rect,WICBitmapLockRead,&lock)) || FAILED(lock->GetStride(&stride)) ||
            FAILED(lock->GetDataPointer(&bytes,&data))) return false;
        Bitmap label(w,h,stride,PixelFormat32bppPARGB,data);
        auto state = g.Save();
        g.ResetTransform();
        g.SetInterpolationMode(InterpolationModeNearestNeighbor);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.DrawImage(&label,INT(at.X),INT(at.Y),w,h);
        g.Restore(state);
        return true;
    }
};

float deviceScale(Graphics& g) {
    PointF unit{1,0};
    Matrix matrix;
    g.GetTransform(&matrix);
    matrix.TransformVectors(&unit,1);
    return unit.X;
}

PointF devicePoint(Graphics& g, float x, float y) {
    PointF point{x,y};
    g.TransformPoints(CoordinateSpaceDevice,CoordinateSpaceWorld,&point,1);
    point.X = std::round(point.X);
    point.Y = std::round(point.Y);
    return point;
}

thread_local std::unique_ptr<LabelRenderer> renderer;

LabelRenderer& labels() {
    if (!renderer) renderer = std::make_unique<LabelRenderer>();
    return *renderer;
}

void text(Graphics& g, const std::wstring& str, RectF rect, float size, Color ink,
          const wchar_t* family = body, StringAlignment align = StringAlignmentNear, bool filename = false) {
    if (str.empty() || rect.Width<4 || !g.IsVisible(rect)) return;
    float scale = deviceScale(g);
    auto origin = devicePoint(g,rect.X,rect.Y);
    int w = std::lround(rect.Width*scale), h = std::lround(rect.Height*scale);
    if (labels().paint(g,origin,w,h,str,size*scale,ink,family,align,filename)) return;
    Font font(family,size,FontStyleRegular,UnitPixel);
    SolidBrush brush(ink);
    StringFormat format(StringFormatFlagsNoWrap);
    format.SetAlignment(align);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.DrawString(str.data(),INT(str.size()),&font,rect,&format,&brush);
}

void line(Graphics& g, Color color, float a, float b, float c, float d, float thickness = 1) {
    Pen p(color,thickness);
    p.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    g.DrawLine(&p,a,b,c,d);
}

void circle(Graphics& g, float x, float y, float r, Color ink) {
    SolidBrush brush(ink);
    g.FillEllipse(&brush,x-r,y-r,2*r,2*r);
}

void magnifier(Graphics& g, float x, float y, Color ink) {
    Pen pen(ink,1.25f);
    g.DrawEllipse(&pen,x-6,y-6,9.5f,9.5f);
    line(g,ink,x+2,y+2,x+6,y+6,1.25f);
}

void glyph(Graphics& g, Action action, float x, float y, Color ink, bool on = false) {
    auto state = g.Save();
    float dpi = deviceScale(g);
    auto point = devicePoint(g,x,y);
    bool caption = action==minimize || action==maximize || action==exit;
    float scale = caption ? dpi : std::round(14*dpi)/16;
    float stroke = std::max(1.f,std::round(dpi*(caption ? 1.f : 1.35f)*4)/4);
    float center = int(std::round(stroke))%2 ? 0.f : -.5f;
    g.ResetTransform();
    g.TranslateTransform(point.X+center,point.Y+center);
    g.ScaleTransform(scale,scale);
    auto snap = [scale](float value) { return std::round(value*scale)/scale; };
    Pen p(ink,stroke/scale);
    p.SetLineJoin(LineJoinRound);
    p.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    auto l = [&](float ax,float ay,float bx,float by) { g.DrawLine(&p,snap(ax),snap(ay),snap(bx),snap(by)); };
    switch (action) {
    case history:
        g.DrawArc(&p,-7,-7,14,14,190,309);
        l(-7,-5,-7,-1); l(-7,-1,-3,-1); l(0,-4,0,0); l(0,0,3,2);
        break;
    case favorites: {
        PointF shape[] = {{-5.8f,7.5f},{-5.8f,-7.5f},{5.8f,-7.5f},{5.8f,7.5f},{0,3.8f}};
        g.DrawPolygon(&p,shape,5);
        break;
    }
    case importer:
        l(-4,-3,-4,-6); l(-4,-6,6,-6); l(6,-6,6,6); l(6,6,-4,6); l(-4,6,-4,3);
        l(-8,0,2,0); l(2,0,-1,-3); l(2,0,-1,3);
        break;
    case addons: {
        GraphicsPath path;
        path.AddLine(-7,-6,-2,-6);
        path.AddArc(-2,-10,5,5,145.f,250.f);
        path.AddLine(3,-6,7,-6);
        path.AddLine(7,-6,7,-2);
        path.AddArc(4,-2,5,5,270.f,-180.f);
        path.AddLine(7,3,7,7);
        path.AddLine(7,7,3,7);
        path.AddArc(-2,4,5,5,0.f,-180.f);
        path.AddLine(-2,7,-7,7);
        path.AddLine(-7,7,-7,3);
        path.AddArc(-11,-2,5,5,55.f,250.f);
        path.CloseFigure();
        g.DrawPath(&p,&path);
        break;
    }
    case togglePane: {
        float s = on ? -1.f : 1.f;
        l(-7,-7,-7,7);
        l(1+3*s,-5,1-2*s,0);
        l(1-2*s,0,1+3*s,5);
        break;
    }
    case collapse: {
        GraphicsPath path;
        rounded(path,{-8,-7,16,14},3);
        g.DrawPath(&p,&path);
        l(-2.5f,-7,-2.5f,7);
        break;
    }
    case back:
    case forward:
    case go: {
        float s = action == back ? -1.f : 1.f;
        l(-7,0,7,0); l(7*s,0,1*s,-6); l(7*s,0,1*s,6);
        break;
    }
    case reload:
        g.DrawArc(&p,-7,-7,14,14,8,303);
        l(5.5f,-8,5.5f,-4); l(5.5f,-4,1,-4);
        break;
    case translatePage:
        l(-8,-5,2,-5); l(-3,-8,-3,-5);
        l(0,-5,-2,0); l(-2,0,-8,5);
        l(-6,-3,-4,0); l(-4,0,-1,3);
        l(0,8,4,-2); l(4,-2,8,8); l(2,4,6,4);
        break;
    case bookmark: {
        PointF shape[10];
        for (int i=0;i<10;++i) {
            float a = float(i)*.62831853f, r = i%2 ? 4.7f : 8.6f;
            shape[i] = {r*std::sin(a),-r*std::cos(a)};
        }
        SolidBrush gold(ink);
        if (on) g.FillPolygon(&gold,shape,10);
        g.DrawPolygon(&p,shape,10);
        break;
    }
    case installUpdate:
        l(0,7,0,-7); l(-6,-1,0,-7); l(6,-1,0,-7);
        break;
    case downloads:
        l(0,-8,0,3); l(-4,-1,0,3); l(4,-1,0,3);
        l(-7,4,-7,7); l(-7,7,7,7); l(7,7,7,4);
        break;
    case add: l(-6,0,6,0); l(0,-6,0,6); break;
    case menu:
        for (float dx : {-6.f,0.f,6.f}) circle(g,dx,0,1.45f,ink);
        break;
    case memory:
        g.DrawBezier(&p,-5,5,-12,-6,2,-5,7,-9);
        g.DrawBezier(&p,7,-9,8,0,6,10,-5,5);
        l(-8,8,2,-2);
        break;
    case glass:
        g.DrawEllipse(&p,-7,-7,14,14);
        if (on) {
            SolidBrush brush(ink);
            g.FillPie(&brush,-7,-7,14,14,90,180);
        } else l(-6,6,6,-6);
        break;
    case location:
        l(-6,-3,6,-3); l(-6,3,6,3);
        circle(g,-2,-3,2.4f,ink); circle(g,2,3,2.4f,ink);
        break;
    case minimize:
    case maximize:
    case exit:
    case closeTab: {
        if (action == minimize) l(-5,0,5,0);
        else if (action == maximize) {
            if (on) {
                l(-3,-4,-3,-6); l(-3,-6,6,-6); l(6,-6,6,3); l(6,3,4,3);
                g.DrawRectangle(&p,-5,-3,9,9);
            } else g.DrawRectangle(&p,-snap(5),-snap(5),2*snap(5),2*snap(5));
        } else {
            float r = action == exit ? 4.8f : 4;
            l(-r,-r,r,r); l(-r,r,r,-r);
        }
        break;
    }
    default: break;
    }
    g.Restore(state);
}

thread_local IconMap siteLogos;

Icon siteLogo(const std::wstring& name) {
    auto it = siteLogos.find(name);
    if (it!=siteLogos.end()) return it->second;
    auto key = name;
    std::replace(key.begin(),key.end(),L'.',L'_');
    auto resource = FindResourceW(nullptr,key.c_str(),RT_RCDATA);
    if (!resource) return {};
    auto bytes = static_cast<const BYTE*>(LockResource(LoadResource(nullptr,resource)));
    if (!bytes) return {};
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(bytes,SizeofResource(nullptr,resource)));
    if (!stream) return {};
    Bitmap image(stream.Get());
    return siteLogos[name] = thumbnail(image);
}

void bitmapIcon(Graphics& g, const Icon& icon, float x, float y, float size=16) {
    auto state = g.Save();
    auto point = devicePoint(g,x-size/2,y-size/2);
    int side = std::lround(size*deviceScale(g));
    g.ResetTransform();
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetInterpolationMode(int(icon->GetWidth())==side ? InterpolationModeNearestNeighbor :
                           InterpolationModeHighQualityBicubic);
    ImageAttributes edges;
    edges.SetWrapMode(WrapModeTileFlipXY);
    g.DrawImage(icon.get(),Rect(INT(point.X),INT(point.Y),side,side),0,0,
                icon->GetWidth(),icon->GetHeight(),UnitPixel,&edges);
    g.Restore(state);
}

void siteIcon(Graphics& g, const Page& page, const Icon& icon, float x, float y, float size=16, bool globe=false) {
    if (icon) return bitmapIcon(g,icon,x,y,size);
    auto name = hostName(page.url);
    if (name.starts_with(L"www.")) name.erase(0,4);
    if (!name.empty()) {
        if (auto logo = siteLogo(name)) return bitmapIcon(g,logo,x,y,size);
    }
    auto state = g.Save();
    auto point = devicePoint(g,x,y);
    float factor = std::round(size*deviceScale(g))/20;
    g.ResetTransform();
    g.TranslateTransform(point.X,point.Y);
    g.ScaleTransform(factor,factor);
    if (page.url.empty()) mark(g,-10,-10,20,peach);
    else if (isLocalPdf(page.url)) {
        box(g,{-10,-10,20,20},4,Color(0xfff1a199));
        text(g,L"PDF",{-11,-11,22,21},9,Color(0xff401e21),bold,StringAlignmentCenter);
    }
    else if (globe) {
        Pen p(muted,1.5f);
        g.DrawEllipse(&p,-8,-8,16,16);
        g.DrawEllipse(&p,-3,-8,6,16);
        g.DrawLine(&p,-8,0,8,0);
    } else {
        static Color palette[] = {Color(0xffb7cafa),Color(0xfff7c09d),emphasis,Color(0xffdeb7eb)};
        wchar_t first = name.empty() ? L'?' : wchar_t(std::towupper(name[0]));
        box(g,{-9,-9,18,18},5,palette[first%4]);
        text(g,std::wstring(1,first),{-10,-11,20,21},12,Color(0xff182336),bold,StringAlignmentCenter);
    }
    g.Restore(state);
}

void homeClock(Graphics& g, RectF page, RectF searchBox, bool hover, bool typing, bool send, int engine) {
    float center = page.X + page.Width/2;
    float clockSize = std::clamp(page.Height*.13f,48.f,112.f);
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t time[12]{}, date[100]{};
    GetTimeFormatEx(L"fr-FR",0,&now,L"HH':'mm",time,12);
    GetDateFormatEx(L"fr-FR",0,&now,L"dddd d MMMM",date,100,nullptr);
    float dateY = searchBox.Y - clockSize*1.48f - 18;
    CharUpperBuffW(date,int(std::wcslen(date)));
    std::wstring day;
    for (wchar_t c : date) if (c) {
        day += c;
        day += wchar_t(0x200a);
    }
    text(g,day,{center-225,dateY-7,450,27},13,light,bold,StringAlignmentCenter);
    auto clockRect = RectF{page.X,dateY+5,page.Width,clockSize*1.4f};
    text(g,time,clockRect,clockSize,Color(0xfffdfbfc),L"Segoe UI Light",StringAlignmentCenter);
    auto b = searchBox;
    box(g,{b.X,b.Y+4,b.Width,b.Height},26,Color(0x14101010));
    box(g,b,26,typing ? focusColor : hover ? Color(0xe0303030) : Color(0xba252525),
        typing ? light : Color(0x68ffffff));
    magnifier(g,b.X+25,b.Y+27,muted);
    if (!typing) text(g,L"Rechercher sur "+pref::choice(pref::engines,engine),{b.X+46,b.Y-1,b.Width-100,54},
                      15,Color(0xffededed));
    circle(g,b.GetRight()-27,b.Y+27,18,send ? light : muted);
    glyph(g,go,b.GetRight()-27,b.Y+27,Color(0xff282828));
}

void softShadow(Graphics& g,RectF face) {
    for (int i=8;i>=1;--i) {
        auto shadow = face;
        shadow.Inflate(float(i),float(i));
        shadow.Y += 3;
        box(g,shadow,10+i,Color(BYTE(2+(9-i)*2),0,0,0));
    }
}
}

Window::~Window() {
    closePlayer();
    siteLogos.clear();
    renderer.reset();
}

void Window::showTooltip() {
    hideTooltip();
    auto* c = control(hot);
    if (!c || tip.empty() || nativeTips || dragging || pressed.action!=none || slideDuration ||
        minimized || full || !ready || !IsWindowVisible(window)) return;
    auto [action,index,_] = hot;
    std::wstring label = c->tip, detail, key;
    const Page* site = nullptr;
    Icon icon;
    if (action==tab) {
        site = &tabs[index]->page;
        icon = tabs[index]->icon;
    } else if (action==pin) site = &prefs.pins[index];
    else if (action==barEntry) site = &links[index].page;
    else if (action==extensionButton) icon = iconFor(shortcuts[index].id);
    if (site && !icon) icon = iconFor(site->url);
    if (auto pos=label.rfind(L'\n');pos!=std::wstring::npos) {
        detail = label.substr(pos+1);
        label.resize(pos);
    } else if (!site && action!=pickSource && action!=openEntry) {
        if (auto cut=label.find(L"   ");cut!=std::wstring::npos) {
            key = label.substr(cut+3);
            label.resize(cut);
        }
    }
    for (auto& ch : label) if (ch<32) ch=L' ';

    auto px = [&](float n) { return std::lround(n*scale); };
    auto measure = [&](const std::wstring& str,float size,const wchar_t* family,int* fit=nullptr) {
        return labels().measure(str,size,family,fit)+4;
    };
    float fontSize = detail.empty() ? 12.f : 13.f;
    float iconWidth = (!detail.empty() && (site || icon)) ? 21.f : 0;
    float keyWidth = key.empty() ? 0 : measure(key,11,body)+12;
    float content = detail.empty() ? 0 : measure(detail,12,body)+iconWidth;
    std::vector<std::wstring> lines;
    while (!label.empty() && lines.size()<3) {
        int fit = 0;
        float measured = measure(label,fontSize,bold,&fit);
        size_t n = label.size();
        if (lines.size()<2 && fit>0 && fit<int(n)) {
            auto space = label.rfind(L' ',fit);
            n = space==std::wstring::npos || space==0 ? size_t(fit) : space;
            if (n>1 && IS_HIGH_SURROGATE(label[n-1])) --n;
        }
        auto& line = lines.emplace_back(label.substr(0,n));
        content = std::max(content,(n==label.size() ? measured : measure(line,fontSize,bold))+
                                    (key.empty() ? 0 : keyWidth+14));
        label.erase(0,label.find_first_not_of(L' ',n));
    }
    if (lines.empty()) return;
    float w = std::min(content,264.f)+28;
    float h = lines.size()*18.f+(detail.empty() ? 16 : 45);
    RectF face{10,8,w,h};
    tooltip.create(window,scale,{px(w+20),px(h+22)},[&](Graphics& g) {
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        softShadow(g,face);
        box(g,face,10,Color(0xff242426),Color(0x33ffffff));
        float x = face.X+14;
        float top = face.Y+(detail.empty() ? 8 : 11);
        float span = w-28;
        for (auto& line : lines) {
            text(g,line,{x,top,span-(key.empty() ? 0 : keyWidth+14),18},fontSize,light,bold);
            top += 18;
        }
        if (!detail.empty()) {
            float y = top+7;
            if (site) siteIcon(g,*site,icon,x+8,y+9,15);
            else if (icon) bitmapIcon(g,icon,x+8,y+9,15);
            text(g,detail,{x+iconWidth,y,span-iconWidth,18},12,Color(0xffb7b7bf));
        }
        if (!key.empty()) {
            RectF badge{x+span-keyWidth,face.Y+(face.Height-19)/2,keyWidth,19};
            box(g,badge,5,Color(0x11ffffff),edge);
            text(g,key,badge,11,muted,body,StringAlignmentCenter);
        }
    });
    if (!tooltip.hwnd) return;

    RECT area{};
    GetClientRect(window,&area);
    MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&area),2);
    auto anchor = pixels(c->box,scale);
    MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&anchor),2);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    RECT work{};
    if (GetMonitorInfo(MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST),&info) &&
        IntersectRect(&work,&area,&info.rcWork)) area = work;
    LONG right = area.right-tooltip.size.cx;
    LONG bottom = area.bottom-tooltip.size.cy;
    LONG x = (anchor.left+anchor.right-tooltip.size.cx)/2;
    LONG y = anchor.bottom;
    POINT side{px(sidebar),0};
    ClientToScreen(window,&side);
    if (c->box.GetRight()<=sidebar && side.x<=right) {
        x = side.x;
        y = (anchor.top+anchor.bottom-tooltip.size.cy)/2;
    } else if (y>bottom) y = anchor.top-tooltip.size.cy;
    tipPosition = {std::clamp(x,area.left,std::max(area.left,right)),
                   std::clamp(y,area.top,std::max(area.top,bottom))};
    if (animations && SetTimer(window,tipTimer,15,nullptr)) revealTooltip();
    else {
        tooltip.present(tipPosition,255);
        SetTimer(window,tipTimer,8000,nullptr);
    }
}

void Window::drawPill(Graphics& g, float w, const Page& page, const Icon& icon) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    RectF face{10,8,w,36};
    softShadow(g,face);
    GraphicsPath outline;
    rounded(outline,face,10);
    LinearGradientBrush fill(PointF(0,face.Y),PointF(0,face.GetBottom()),
                             Color(0xffc1c4c9),Color(0xffafb2b8));
    g.FillPath(&fill,&outline);
    Pen rim(Color(0x64ffffff),1);
    g.DrawPath(&rim,&outline);
    float middle = face.Y+face.Height/2;
    siteIcon(g,page,icon,face.X+18,middle,16);
    auto label = page.url.empty() ? L"Accueil" : page.title.empty() ? hostName(page.url) : page.title;
    if (drop.action==splitAbove) label = L"Afficher en haut";
    if (drop.action==splitBelow) label = L"Afficher en bas";
    if (drop.action==splitLeft) label = L"Afficher à gauche";
    if (drop.action==splitRight) label = L"Afficher à droite";
    text(g,label,{face.X+34,face.Y-.5f,w-46,face.Height},13,Color(0xff17191d));
}

void Window::drawDropTargets(Graphics& g) {
    if (drop.action==none) return;
    auto cue = Color(BYTE(155+90*dropProgress),190,210,220);
    auto marker = [&](float x,float y,float end,bool vertical) {
        if (vertical) line(g,cue,x,y+3,x,end,1.8f);
        else line(g,cue,x+3,y,end,y,1.8f);
        Pen rim(cue,1.8f);
        g.DrawEllipse(&rim,x-3,y-3,6.f,6.f);
    };
    if (drop.action==tab) {
        if (auto* at = control({tab,drop.index})) {
            auto r = at->box;
            if (drop.row==int(Placement::inside)) {
                box(g,r,7,Color(BYTE(12+16*dropProgress),255,255,255),cue);
                return;
            }
            bool after = drop.row<0 ? drop.index>=pressed.index : drop.row!=int(Placement::before);
            if (drop.row==int(Placement::after)) {
                int end = branchEnd(drop.index);
                for (auto& row : controls) if (row.target.action==tab && row.target.index>drop.index &&
                                               row.target.index<end) r = row.box;
            }
            float y = after ? r.GetBottom()+1 : r.Y-1;
            float start = drop.row==int(Placement::root) ? 0 : treeInset(drop.index);
            marker(r.X+5+start,y+dragOffset(drop.index)/2,r.GetRight()-2,false);
        }
        return;
    }
    if (drop.action==addBookmark) {
        if (!prefs.bookmarkBar) {
            box(g,urlBox,7,Color(0x0dffffff),cue);
            return;
        }
        float x = sidebar+5;
        for (auto& c : controls)
            if (c.target==Target{importer,-2} || c.target.action==barFolder) x = c.box.GetRight()+5;
        if (x+38>width-10) return;
        float y = 53;
        marker(x,y-9,y+10,true);
        RectF slot{x+6,y-11,28*std::lerp(.8f,1.f,dropProgress),22};
        box(g,slot,6,Color(BYTE(18+16*dropProgress),255,255,255));
        glyph(g,bookmark,slot.X+slot.Width/2,y,cue,true);
        return;
    }
    if (drop.action!=pin) return;
    if (pressed.action!=pin && (pressed.index<0 || pressed.index>=int(tabs.size()) ||
        tabs[pressed.index].get()!=dragSource)) return;
    int previous = pressed.action==pin ? pressed.index : pinIndex(dragSource->page.url);
    if (auto* at = control(drop)) {
        auto r = at->box;
        if (previous==drop.index) {
            box(g,r,9,Color(0x12ffffff),cue);
            return;
        }
        bool after = previous>=0 && previous<drop.index;
        if (prefs.compact) marker(r.X+4,after ? r.GetBottom()+4 : r.Y-4,r.GetRight()-4,false);
        else marker(after ? r.GetRight()+4 : r.X-4,r.Y+5,r.GetBottom()-4,true);
        return;
    }
    int count = int(prefs.pins.size());
    if (!prefs.compact && count%3 && control({pin,count-1}) && previous<0) {
        auto r = control({pin,count-1})->box;
        r.X = r.GetRight()+8;
        box(g,r,9,Color(0x10ffffff),Color(BYTE(70+65*dropProgress),190,210,220));
        glyph(g,add,r.X+r.Width/2,r.Y+r.Height/2,cue);
    } else {
        marker(13,splitY-4,sidebar-10,false);
    }
}

void Window::drawPlayer(Graphics& g) {
    auto& motion = playerMotion;
    auto r = mediaPanel;
    auto at = devicePoint(g,r.X,r.Y+6*(1-motion.opacity));
    if (player<0) {
        if (motion.previous) layer(g,*motion.previous,int(at.X),int(at.Y),motion.opacity);
        return;
    }
    if (!animations || (!floating.active() && (slideDuration || pressed.action==mediaGrip || pressed.action==sidebarGrip)))
        return paintPlayer(g);
    auto factor = playerScale();
    int w = std::lround(r.Width*factor), h = std::lround(r.Height*factor);
    auto& frame = motion.frame;
    if (!frame || int(frame->GetWidth())!=w || int(frame->GetHeight())!=h)
        frame = std::make_shared<Bitmap>(w,h,PixelFormat32bppPARGB);
    if (frame->GetLastStatus()!=Ok) return paintPlayer(g);
    {
        Graphics card(frame.get());
        card.Clear(Color(0u));
        card.SetSmoothingMode(SmoothingModeAntiAlias);
        card.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        card.ScaleTransform(factor,factor);
        card.TranslateTransform(-r.X,-r.Y);
        if (!motion.previous || motion.progress>0) paintPlayer(card);
        if (motion.previous) layer(card,*motion.previous,0,0,1-motion.progress);
    }
    layer(g,*frame,int(at.X),int(at.Y),motion.opacity);
}

void Window::paintPlayer(Graphics& g) {
    if (player<0 || player>=int(tabs.size())) return;
    auto& t = *tabs[player];
    auto& m = t.media;
    auto r = mediaPanel;
    auto hoverTarget = floating.active() ? floating.hover : hot;
    auto over = [&](Action a) { return hoverTarget==Target{a,int(t.view)}; };
    const auto& p = playerLayout;
    bool narrow = r.Height<50;
    float center = r.X+r.Width/2;
    float x = narrow ? center : r.X+p.playX, y = r.Y+(narrow ? 19 : p.playY);
    auto triangle = [&](float cx,float cy,float direction,Color color) {
        PointF points[] = {{cx-4*direction,cy-6},{cx+6*direction,cy},{cx-4*direction,cy+6}};
        SolidBrush brush(color);
        g.FillPolygon(&brush,points,3);
    };
    box(g,r,13,Color(floating.active() ? 0xfa292a2d : 0xe1292a2d),Color(0x20ffffff));
    if (over(mediaToggle)) circle(g,x,y,16,Color(0x32ffffff));
    else if (!narrow) circle(g,x,y,15,Color(0x17ffffff));
    if (m.pausedAt) triangle(x+1,y,1,light);
    else for (float dx : {-3.f,3.f}) box(g,{x+dx-1.6f,y-5.5f,3.2f,11},1,light);
    if (narrow) {
        if (floating.active() && floating.hover.action!=none) {
            circle(g,r.GetRight()-8,8,7,focusColor);
            glyph(g,closeTab,r.GetRight()-8,8,light);
        }
        return;
    }

    if (m.loadingTrack() || ((m.queueUntil || m.moreUntil) && p.rows>0)) requestFrame(45);
    bool grip = over(mediaGrip) || pressed.action==mediaGrip;
    box(g,{center-15,r.Y+5,30,3},1.5f,grip ? light : Color(0x50ffffff));
    bool music = m.music || (m.preview && m.preview->GetWidth()==m.preview->GetHeight());
    float thumb = std::lerp(33.f,music ? 38.f : 57.f,p.expand);
    RectF preview{r.X+9,r.Y+16-2*p.expand,thumb,33+5*p.expand};
    box(g,preview,7,Color(0xff202123));
    if (m.loadingTrack()) Skeleton(animations).bar(g,preview,1,7);
    else if (m.preview) {
        GraphicsPath clip;
        rounded(clip,preview,7);
        auto state = g.Save();
        g.SetClip(&clip,CombineModeIntersect);
        float w = preview.Height*m.preview->GetWidth()/m.preview->GetHeight();
        g.DrawImage(m.preview.get(),RectF{preview.X+(thumb-w)/2,preview.Y,w,preview.Height});
        g.Restore(state);
    } else siteIcon(g,t.page,t.icon,preview.X+thumb/2,preview.Y+preview.Height/2,20);
    glyph(g,closeTab,r.GetRight()-14,r.Y+p.closeY,over(mediaDismiss) ? light : faint);
    for (float direction : {-1.f,1.f}) {
        float cx = x+direction*p.spacing;
        bool enabled = direction>0 ? m.next : m.previous;
        bool hover = over(direction>0 ? mediaNext : mediaPrevious);
        if (hover) circle(g,cx,y,14,highlight);
        Color ink = !enabled ? Color(0x45ffffff) : hover ? light : muted;
        triangle(cx-2*direction,y,direction,ink);
        line(g,ink,cx+5*direction,y-5,cx+5*direction,y+5,2);
    }
    auto fade = [](Color ink,float amount) {
        return Color(BYTE(ink.GetAlpha()*amount),ink.GetRed(),ink.GetGreen(),ink.GetBlue());
    };
    float left = preview.GetRight()+9;
    bool seeking = pressed==Target{mediaSeek,int(t.view)} && seekValue>=0 && seekTimeline==m.timeline;
    if (m.loadingTrack()) {
        float span = r.GetRight()-left-31;
        Skeleton(animations,p.title).bar(g,{left,r.Y+19,span*.92f,9});
        Skeleton(animations,p.artist).bar(g,{left,r.Y+39,span*.62f,7},.7f);
    } else if (p.title>0) {
        text(g,m.title.empty() ? t.page.title : m.title,{left,r.Y+14,r.GetRight()-left-27,19},12.5f,
             fade(over(mediaOpen) ? emphasis : light,p.title),bold);
        if (seeking) {
            auto time = [](int s) {
                return std::to_wstring(s/60)+(s%60<10 ? L":0" : L":")+std::to_wstring(s%60);
            };
            text(g,time(int(std::lround(m.duration*double(seekValue)/1000)))+L" / "+time(m.duration),
                 {left,r.Y+33,r.GetRight()-left-8,18},11.4f,light);
        } else if (p.artist>0)
            text(g,m.artist.empty() ? hostName(t.page.url) : m.artist,{left,r.Y+33,r.GetRight()-left-10,18},
                 11.4f,fade(faint,p.artist));
    }
    if (p.progress>0) {
        float span = r.Width-24;
        float active = seeking ? 1.f : over(mediaSeek) ? hoverProgress : fading.action==mediaSeek ? 1-hoverProgress : 0;
        float thickness = 2+2*active;
        float top = y-22-thickness/2;
        float fill = span*std::max(0,seeking ? seekValue : m.progress)/1000.f;
        box(g,{r.X+12,top,span,thickness},2,fade(edge,p.progress));
        if (fill>0) box(g,{r.X+12,top,fill,thickness},2,fade(emphasis,p.progress));
        if (active>0) circle(g,r.X+12+fill,y-22,4.4f*active,fade(light,p.progress*active));
    }
    if (!p.volume && !p.header) return;
    auto state = g.Save();
    g.SetClip(RectF{r.X+1,r.Y,r.Width-2,r.Height-3},CombineModeIntersect);
    if (p.volume>0) {
        float baseline = r.Y+112, start = r.X+32, length = r.Width-74;
        text(g,m.volume ? L"\ue767" : L"\ue74f",{r.X+4,baseline-12,26,24},13,
             fade(over(mediaMute) ? light : muted,p.volume),L"Segoe Fluent Icons",StringAlignmentCenter);
        float filled = length*m.volume/100;
        box(g,{start,baseline-1.5f,length,3},1.5f,fade(Color(0x36ffffff),p.volume));
        if (filled>0) box(g,{start,baseline-1.5f,filled,3},1.5f,fade(muted,p.volume));
        circle(g,start+filled,baseline,over(mediaVolume) || pressed.action==mediaVolume ? 5.f : 3.8f,fade(light,p.volume));
        text(g,std::to_wstring(m.volume)+L"%",{r.GetRight()-38,baseline-11,31,22},10.8f,
             fade(muted,p.volume),body,StringAlignmentFar);
    }
    if (companion>=0 && companion<int(tabs.size())) {
        const auto& other = *tabs[companion];
        const auto& session = other.media;
        auto* button = control({mediaPreview,int(t.view),int(other.view)});
        if (button) {
            auto area = button->box;
            bool overlay = area.Height<24;
            bool hover = hoverTarget==button->target;
            float w = overlay ? area.Width-4 : 42;
            RectF thumb{area.X+(overlay ? 2 : 5),area.Y+(overlay ? 2 : 6),w,overlay ? 15.f : 24.f};
            box(g,area,7,overlay ? Color(0xff292a2d) : hover ? highlight : Color(0x10ffffff));
            if (session.loadingTrack()) {
                Skeleton skeleton(animations);
                skeleton.bar(g,thumb,1,5);
                if (!overlay) skeleton.bar(g,{area.X+55,area.Y+14,(area.Width-65)*.8f,8});
                requestFrame(45);
            } else {
                if (session.preview) {
                    GraphicsPath clip;
                    rounded(clip,thumb,5);
                    auto mask = g.Save();
                    g.SetClip(&clip,CombineModeIntersect);
                    float height = w*session.preview->GetHeight()/session.preview->GetWidth();
                    g.DrawImage(session.preview.get(),RectF{thumb.X,thumb.Y+(thumb.Height-height)/2,w,height});
                    g.Restore(mask);
                } else siteIcon(g,other.page,other.icon,thumb.X+w/2,thumb.Y+thumb.Height/2,overlay ? 13 : 17);
                if (!overlay)
                    text(g,session.title.empty() ? other.page.title : session.title,
                         {area.X+55,area.Y,area.Width-62,area.Height},11.7f,hover ? light : muted,bold);
            }
        }
    }
    if (auto* open = control({mediaPlaylist,int(t.view)})) {
        box(g,open->box,7,over(mediaPlaylist) ? highlight : Color(0x10ffffff));
        text(g,L"Afficher la playlist",open->box,11.5f,light,bold,StringAlignmentCenter);
    }
    float start = r.Y+p.listY;
    if (p.header>0) {
        float height = std::min(queueHeader,r.GetBottom()-start+queueHeader);
        line(g,fade(edge,p.header),r.X+12,start-queueHeader,r.GetRight()-12,start-queueHeader,1);
        text(g,m.playlist.empty() ? L"Playlist" : m.playlist,{r.X+12,start-queueHeader,r.Width-24,height},
             11.5f,fade(muted,p.header),bold);
        if (m.moreUntil) {
            float amount = progressSince(m.moreUntil-3000,160)*(1-progressSince(m.moreUntil-180,180));
            Skeleton(animations,p.header*amount).bar(g,{r.GetRight()-81,start-4,69,2});
        }
    }
    if (p.rows>0) {
        g.SetClip(RectF{r.X,start,r.Width,r.GetBottom()-start},CombineModeIntersect);
        if (m.queueUntil) {
            Skeleton skeleton(animations);
            constexpr float lengths[]{.74f,.91f,.64f,.82f,.7f,.86f};
            for (int i=0;i<p.rows;++i) {
                float top = start+i*playerRow, span = r.Width-51;
                skeleton.bar(g,{r.X+15,top+11,8,8},.6f);
                skeleton.bar(g,{r.X+33,top+4,span*lengths[i%6],9});
                skeleton.bar(g,{r.X+33,top+20,span*lengths[(i+2)%6]*.63f,6},.65f);
            }
            g.Restore(state);
            return;
        }
        int count = int(m.queue.size());
        float span = p.rows*playerRow-12;
        if (count>p.rows && span>0) {
            float grip = std::min(span,std::max(12.f,span*p.rows/count));
            float top = start+3+(span-grip)*p.scroll/(count-p.rows);
            box(g,{r.GetRight()-6,top,2,grip},1,Color(0x66ffffff));
        }
        for (int i=p.first;i<p.end && i<count;++i) {
            auto* row = control({mediaQueue,int(t.view),i});
            if (!row) continue;
            auto& track = m.queue[i];
            auto rect = row->box;
            float amount = std::clamp((rect.Height-15)/10,0.f,1.f);
            float shift = track.artist.empty() ? 0 : std::clamp((rect.Height-21)/8,0.f,1.f);
            float detail = track.artist.empty() ? 0 : std::clamp((rect.Height-28)/6,0.f,1.f);
            rect.Height -= 3;
            float center = rect.Y+std::min(15.f,rect.Height/2);
            if (i==m.playingIndex) {
                box(g,rect,7,fade(highlight,amount));
                for (int j=-1;j<=1;++j) {
                    float h = j==0 ? 11 : j>0 ? 7 : 5;
                    box(g,{r.X+18+4*j,center-h/2,2,h},1,fade(light,amount));
                }
            } else if (hoverTarget==row->target) {
                box(g,rect,7,fade(highlight,amount));
                triangle(r.X+19,center,1,fade(light,amount));
            } else text(g,std::to_wstring(i+1),{r.X+4,center-15,28,30},i>=999 ? 9 : 11,
                        fade(faint,amount),body,StringAlignmentCenter);
            text(g,track.title,{r.X+33,center-8-7*shift,r.Width-45,16},11.8f,fade(light,amount),bold);
            if (detail>0) text(g,track.artist,{r.X+33,center,r.Width-45,14},10.4f,fade(faint,detail));
        }
    }
    g.Restore(state);
}

void Window::holdPageFrame(IStream* stream) {
    if (FAILED(stream->Seek({},STREAM_SEEK_SET,nullptr))) return;
    Bitmap source(stream);
    int w = source.GetWidth(), h = source.GetHeight();
    if (!w || !h) return;
    auto image = std::make_shared<Bitmap>(w,h,PixelFormat32bppPARGB);
    auto& fade = pageFade;
    {
        Graphics g(image.get());
        if (g.DrawImage(&source,0,0,w,h)!=Ok) return;
        if (fade.opacity && fade.frame) {
            layer(g,*fade.frame,0,0,fade.opacity/255.f,w,h);
        } else if (fade.opacity) {
            SolidBrush background(Color(BYTE(fade.opacity),44,44,44));
            g.FillRectangle(&background,0,0,w,h);
        }
    }
    fade.frame = std::move(image);
    RedrawWindow(fade.layer,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
    if (SetLayeredWindowAttributes(fade.layer,0,255,LWA_ALPHA)) fade.opacity = 255;
}

void Window::draw(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    if (inSettings()) return drawSettings(g);
    SolidBrush shell(backdrop == Backdrop::clear ? Color(0xc7232323) :
                     backdrop == Backdrop::frosted ? Color(0xaa242424) : Color(0xff252525));
    g.FillRectangle(&shell,0.f,0.f,width,height);
    RectF visible;
    g.GetVisibleClipBounds(&visible);
    auto& active = current();
    if (visible.IntersectsWith(page) && panel!=none) drawHub(g);
    if (visible.IntersectsWith(page) && panel==none && !active.pageReady) {
        if (active.page.url.empty()) {
            auto state = g.Save();
            GraphicsPath mask;
            rounded(mask,page,pageRadius);
            g.SetClip(&mask,CombineModeIntersect);
            SolidBrush tint(Color(0x10ffffff));
            g.FillRectangle(&tint,page);
            wallpaper.draw(g,page,prefs.landscape);
            if (prefs.landscape) homeClock(g,page,searchBox,hot.action==search,editing==search,hot.action==go,options[pref::engine]);
            g.Restore(state);
            Pen rim(edge,1);
            g.DrawPath(&rim,&mask);
        } else {
            box(g,page,pageRadius,Color(0xff2c2c2c),edge);
            if (active.failed || active.slow) {
                float x = page.X + page.Width/2, y = page.Y + page.Height/2;
                mark(g,x-20,y-73,40,peach);
                auto caption = active.failed ? L"Impossible d’ouvrir cette page" :
                                               L"Cette page met du temps à répondre";
                text(g,caption,{page.X,y-20,page.Width,32},16,light,bold,StringAlignmentCenter);
                box(g,{x-70,y+30,140,38},11,peach);
                text(g,L"Réessayer",{x-70,y+30,140,38},14,focusColor,bold,StringAlignmentCenter);
            }
        }
    }
    if (full) return;
    auto labelInk = [&](Color color) {
        float fade = std::clamp((openness-.3f)/.7f,0.f,1.f);
        return Color(BYTE(255*fade),color.GetRed(),color.GetGreen(),color.GetBlue());
    };
    if (openness>.45f && visible.IntersectsWith(RectF{0,splitY,sidebar,32})) {
        text(g,L"Espace",{paneOffset+16,splitY+2,sidebar-paneOffset-32,26},12,labelInk(muted),bold);
        line(g,Color(BYTE(25*openness),255,255,255),paneOffset+70,splitY+16,sidebar-14,splitY+16,1);
    }
    auto& b = urlBox;
    bool empty = active.page.url.empty();
    bool typing = editing==location;
    if (visible.IntersectsWith(b)) {
        box(g,b,7,typing ? focusColor : hot.action==location ? Color(0x2bffffff) : Color(0x20ffffff),
            typing ? Color(0x8ddedede) : Color(0u));
        if (empty) magnifier(g,b.X+15,b.Y+15,Color(0xffc6c6c6));
        else glyph(g,location,b.X+15,b.Y+15,muted);
        if (!typing) {
            auto label = empty ? (b.Width<330 ? L"Rechercher" : L"Saisir un terme à rechercher ou une adresse")
                               : active.pdf.empty() ? active.page.url : active.pdf.wstring();
            float margin = empty ? 40 : control({translatePage}) && control({bookmark}) ? 92 : 64;
            text(g,label,{b.X+31,b.Y,b.Width-margin,b.Height},14,empty ? muted : light);
        }
    }
    if (active.loading && panel==none)
        line(g,Color(0xffeaeaea),b.X+7,b.GetBottom(),b.X+b.Width*.65f,b.GetBottom(),1.5f);

    for (auto& c : controls) {
        auto [a,i,_] = c.target;
        auto r = c.box;
        if (a==sidebarGrip) {
            if (pressed.action==a || hot.action==a)
                box(g,{r.X+3,r.Y+4,2,r.Height-8},1,pressed.action==a ? emphasis : neutral(0x77));
            continue;
        }
        if (a>=mediaGrip && a<=mediaQueue) continue;
        bool row = a==tab || a==closeTab || (a==fold && r.Y>=tabsY);
        bool sliding = row && rows.branch>=0 && i>rows.branch;
        if (row) {
            r = tabBounds(c);
            if (sliding && (r.GetBottom()<=rows.clipY || (a!=tab && r.Y<rows.clipY))) continue;
            if (r.GetBottom()>tabBottom) continue;
            if (dragging) r.Y += std::round(dragOffset(i)*scale)/scale;
        }
        if (dragging && a==barEntry) {
            float shift = drop.action==addBookmark ? .85f+.15f*dropProgress :
                          lastDrop.action==addBookmark ? 1-dropProgress : 0;
            r.X += std::round(42*shift);
            if (r.GetRight()>width-10) continue;
        }
        if (!visible.IntersectsWith(r)) continue;
        float x = r.X + r.Width/2, y = r.Y + r.Height/2;
        bool hovered = hot == c.target;
        if (a==location || a==search || a==go || a==retry || (a>=favorites && i!=-2)) continue;
        float amount = hovered ? std::lerp(hoverFrom,1.f,hoverProgress) :
                       fading==c.target ? fadeFrom*(1-hoverProgress) : 0;
        bool lifted = dragging && c.target==pressed;
        Color hoverFill(BYTE(24*amount),255,255,255);
        if (a==customize) {
            circle(g,x,y,18,Color(BYTE(110+68*amount),32,32,34));
            text(g,L"\ue70f",r,15,light,L"Segoe MDL2 Assets",StringAlignmentCenter);
        } else if (a==barFolder || a==folderField) {
            bool field = a==folderField;
            bool dropping = dragging && drop==c.target;
            if (field || dropping) box(g,r,6,focusColor,emphasis);
            else if (amount) box(g,r,5,hoverFill);
            text(g,L"\ue8b7",{r.X+4,r.Y,19,r.Height},15,peach,L"Segoe Fluent Icons",StringAlignmentCenter);
            if (field) {
                text(g,L"Entrée pour valider · Échap pour annuler",
                     {r.GetRight()+10,r.Y,width-r.GetRight()-20,r.Height},12,muted);
            } else {
                text(g,folders[i].name,{r.X+26,r.Y,r.Width-46,r.Height},12,light);
                text(g,L"\ue70d",{r.GetRight()-18,r.Y,14,r.Height},10,muted,L"Segoe Fluent Icons",StringAlignmentCenter);
            }
        } else if (a==barMore) {
            if (amount) box(g,r,5,hoverFill);
            text(g,L"\ue96f",r,14,muted,L"Segoe Fluent Icons",StringAlignmentCenter);
        } else if (a==importer || a==barEntry) {
            if (amount || a==panel) box(g,r,5,a==panel ? highlight : hoverFill);
            if (a==importer) glyph(g,a,r.X+13,y,light);
            else {
                auto& link = links[i];
                siteIcon(g,link.page,iconFor(link.page.url),r.X+13,y,15);
            }
            text(g,a==importer ? L"Importer mes données" : links[i].label,
                 {r.X+23,r.Y,r.Width-26,r.Height},12,Color(0xfff1f1f1));
        } else if (a==extensionButton) {
            if ((flyout && shortcuts[i].id==flyout->id) || shortcuts[i].id==hub.selectedId) box(g,r,6,highlight);
            else if (amount) box(g,r,6,hoverFill);
            if (auto icon = iconFor(shortcuts[i].id)) bitmapIcon(g,icon,x,y);
            else {
                box(g,{x-8,y-8,16,16},5,Color(0xffcccccc));
                text(g,shortcuts[i].name.substr(0,1),{x-10,y-10,20,19},11,focusColor,bold,StringAlignmentCenter);
            }
        } else if (a==fold) {
            float open = tabs[i]->branch.folded ? 0.f : 1.f;
            if (rows.branch==i) open = open ? rows.progress : 1-rows.progress;
            if (amount) box(g,{x-8,y-8,16,16},5,hoverFill);
            auto color = hovered || foldedActive==i ? light : muted;
            float dx = 3.2f*open, dy = 3.2f*(1-open);
            float tx = x+1.5f*(1-open), ty = y+1.5f*open;
            line(g,color,tx-dy-dx,ty-dx+dy,tx,ty,1.4f);
            line(g,color,tx,ty,tx-dy+dx,ty-dx-dy,1.4f);
        } else if (a==pin) {
            auto& data = prefs.pins[i];
            int linked = pinnedTab(data.url);
            bool chosen = linked>=0 && (linked==prefs.active || linked==foldedActive) && panel==none;
            float lift = animations ? std::round(amount*scale)/scale : 0;
            r.Y -= lift;
            float opacity = std::clamp(std::abs(2*openness-1)*2.5f-1.5f,0.f,1.f);
            if (opacity>0) {
                auto stroke = chosen ? neutral(BYTE(100*opacity)) :
                                       Color(BYTE((14+32*amount)*opacity),255,255,255);
                box(g,r,9,Color(BYTE((chosen ? 44+10*amount : 25+26*amount)*opacity),255,255,255),stroke);
                if (chosen) box(g,{x-7,r.GetBottom()-5,14,3},1.5f,neutral(BYTE(255*opacity)));
                else if (linked>=0) circle(g,x,r.GetBottom()-4,2,neutral(BYTE(230*opacity)));
            }
            if (linked>=0 && paneIndex(linked)>=0) box(g,{r.X+2,r.Y+8,3,r.Height-16},1.5f,peach);
            siteIcon(g,data,iconFor(data.url),std::round(x),y-lift,18);
            if (lifted) box(g,r,9,Color(0x63202021));
        } else if (a==tab) {
            auto& t = *tabs[i];
            bool chosen = (i==prefs.active || i==foldedActive) && panel==none;
            bool pointed = hovered || hot==Target{closeTab,i};
            bool dormant = !t.live() && !t.page.url.empty();
            bool clip = sliding && r.Y<rows.clipY;
            auto state = clip ? g.Save() : 0;
            if (clip) g.SetClip(RectF{0,rows.clipY,sidebar,tabHeight},CombineModeIntersect);
            if (lifted) box(g,r,8,Color(0x0dffffff),Color(0x1dffffff));
            else if (chosen) {
                float strength = rows.entering==i ? rows.progress : 1;
                box(g,r,8,Color(BYTE(39*strength),255,255,255),Color(BYTE(16*strength),255,255,255));
            }
            else if (pointed || amount) box(g,r,6,hot.action==closeTab ? highlight : hoverFill);
            if (paneIndex(i)>=0) box(g,{r.X+1,y-8,3,16},1.5f,peach);
            float inset = treeInset(i);
            if (inset && openness>.5f) {
                float end = r.X+inset-3;
                for (int d=0; d<std::min(t.branch.depth,21); ++d) {
                    float rail = r.X+(16+14*d)*openness-3;
                    if (rail>=end) break;
                    bool elbow = d+1==t.branch.depth;
                    bool more = (tabRails[i] & (1u<<d))!=0;
                    if (more || elbow) line(g,edge,rail,r.Y-1,rail,more ? r.GetBottom()+1 : y,1);
                    if (elbow) line(g,edge,rail,y,end-(hasChildren(i) ? 6 : 0),y,1);
                }
                if (hasChildren(i) && !t.branch.folded) line(g,edge,end,y+7,end,r.GetBottom()+1,1);
            }
            r.X += inset;
            r.Width -= inset;
            siteIcon(g,t.page,t.icon ? t.icon : iconFor(t.page.url),r.X+19-2*openness,y);
            if (openness>.3f) {
                std::wstring name = t.page.url.empty() ? L"Accueil" :
                                    t.page.title.empty() ? hostName(t.page.url) : t.page.title;
                if (t.pdfRevision) name = L"* "+name;
                bool count = treeVisible() && t.branch.folded && hasChildren(i);
                bool status = !count && (dormant || t.protectedPage() || t.sleeping);
                float space = lifted ? 10 : pointed || chosen ? 32 : status ? 27 : 8;
                if (count && r.Width>space+64) {
                    float alpha = rows.branch==i ? rows.progress : 1.f;
                    RectF badge{r.GetRight()-space-26,y-9,26,18};
                    box(g,badge,7,neutral(BYTE(29*alpha)));
                    text(g,std::to_wstring(branchEnd(i)-i-1),badge,11,neutral(BYTE(230*alpha)),bold,StringAlignmentCenter);
                    space += 30;
                }
                text(g,name,{r.X+32,r.Y,std::max(1.f,r.Width-32-space),r.Height},14,labelInk(lifted ? faint : dormant ? muted : light));
                if (status && !lifted && !pointed && !chosen) {
                    if (dormant || t.sleeping) {
                        Pen stroke(faint,1.2f);
                        g.DrawEllipse(&stroke,r.GetRight()-20,y-3,6.f,6.f);
                    } else circle(g,r.GetRight()-17,y,2.5f,t.audio ? emphasis : peach);
                }
            }
            if (clip) g.Restore(state);
        } else if (a==add) {
            if (amount) box(g,r,6,hoverFill);
            glyph(g,add,r.X+19-2*openness,y,hovered ? light : muted);
            if (openness>.3f)
                text(g,L"Nouvel onglet",{r.X+32,r.Y,r.Width-40,r.Height},14,labelInk(hovered ? light : muted));
        } else {
            if (a==closeTab && dragging && pressed==Target{tab,i}) continue;
            if (a==closeTab && (i!=prefs.active || panel!=none) && hot!=Target{tab,i} && !hovered) continue;
            bool on = (a==togglePane && options[pref::hideSidebar]) || (a==bookmark && pinIndex(active.page.url)>=0) ||
                      (a==glass && backdrop!=Backdrop::solid) || (a==maximize && IsZoomed(window));
            Color ink = a==bookmark && on ? peach : a==memory && prefs.eco ? emphasis : hovered || a==panel ? light : muted;
            if ((a==back && !active.back) || (a==forward && !active.forward)) ink = Color(0x9dcacaca);
            if (amount || a==panel) box(g,r,6,a==exit ? Color(0xffbb384c) : a==panel ? highlight : hoverFill);
            if (a==memory && prefs.showMemory) {
                x = r.GetRight()-14;
                text(g,memoryBadge,{r.X,r.Y,r.Width-27,r.Height},11.5f,hovered ? light : muted,body,StringAlignmentFar);
            }
            if (a==installUpdate) {
                circle(g,x,y,12,hovered ? light : emphasis);
                glyph(g,a,x,y,focusColor);
                continue;
            }
            glyph(g,a==reload && active.loading ? closeTab : a,x,y,ink,on);
            if (a==translatePage) {
                auto& state = active.translation;
                if (state.failed) circle(g,x+8,y-7,2.5f,Color(0xffff8989));
                else if (state.started) circle(g,x+8,y-7,2.5f,peach);
                else if (!state.id.empty()) box(g,{x-7,y+11,14,2},1,peach);
            }
            if (a==downloads && std::any_of(transfers.begin(),transfers.end(),[](auto& item) { return !!item->operation; }))
                circle(g,x+7,y-6,2.5f,emphasis);
        }
    }
    auto bar = [&](float top, float step, int offset, int rows, int total) {
        if (!sidebar || rows>=total || rows<=0) return;
        float available = rows*step-6, h = std::max(16.f,available*rows/total);
        float y = top + (available-h)*offset/(total-rows);
        box(g,{sidebar-5,y,2,h},1,Color(0x55ffffff));
    };
    bar(pinsY,pinStep(),pinTop,pinRows,prefs.compact ? int(prefs.pins.size()) : int(prefs.pins.size()+2)/3);
    bar(tabsY,tabHeight,tabTop,tabRows,int(tabOrder.size()));
    if (!floating.active() && (player>=0 || playerMotion.previous) && visible.IntersectsWith(mediaPanel)) drawPlayer(g);
    if (linkHover && sidebar>8)
        box(g,{3,pinsY,sidebar-6,height-pinsY-4},9,Color(0x10ffffff),peach);
    if (landed.action!=none) {
        if (auto* at = control(landed)) {
            float t = std::min(1.f,(GetTickCount64()-landedAt)/360.f);
            float strength = (1-t)*(1-t);
            box(g,landed.action==tab ? tabBounds(*at) : at->box,landed.action==pin ? 9 : 6,
                Color(BYTE(40*strength),212,224,233),Color(BYTE(155*strength),190,210,220));
        }
    }
    if (dragging) drawDropTargets(g);
    if (!dragging && !message.empty() && editing!=location) {
        auto note = b;
        box(g,note,7,focusColor,edge);
        text(g,message,{note.X+10,note.Y,note.Width-20,note.Height},13,emphasis,bold,StringAlignmentCenter);
    }
}

namespace {
std::wstring downloadSize(long long bytes) {
    if (bytes<1024) return std::to_wstring(bytes)+L" o";
    double value = bytes/1024.;
    const wchar_t* unit = L"Ko";
    if (value>=1024) { value /= 1024; unit = L"Mo"; }
    if (value>=1024) { value /= 1024; unit = L"Go"; }
    wchar_t result[48]{};
    swprintf(result,48,value<10 ? L"%.1f %ls" : L"%.0f %ls",value,unit);
    if (auto dot = wcschr(result,L'.')) *dot = L',';
    return result;
}

std::wstring downloadStatus(const Download& item) {
    if (!item.error.empty()) return item.error;
    if (item.operation) {
        if (item.paused) return L"En pause · Voir les détails";
        if (item.total>0 && item.file.bytes>=item.total) return L"Finalisation · Voir les détails";
        auto done = downloadSize(item.file.bytes);
        if (item.total<=0) return done+L"  ·  En cours";
        return done+L" sur "+downloadSize(item.total)+L"  ·  "+
               std::to_wstring(std::clamp(int(100.*item.file.bytes/item.total),0,100))+L" %";
    }
    if (!item.available) return L"Fichier introuvable";
    std::tm local{};
    std::time_t date = item.file.time;
    localtime_s(&local,&date);
    wchar_t time[40]{};
    std::wcsftime(time,40,L"%d/%m à %H:%M",&local);
    return downloadSize(item.file.bytes)+L"  ·  "+time;
}
}

void Window::drawSuggestions(Graphics& g) {
    g.Clear(Color(0xff272829));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    float w = urlBox.Width, h = urlBox.Height;
    float detail = w>=320 ? std::min(w*.37f,220.f) : 0;
    int active = suggestions.selected>=0 ? suggestions.selected : suggestions.hover;
    for (int i=0; i<int(suggestions.rows.size()); ++i) {
        const auto& page = suggestions.rows[i];
        float top = 4+i*h, mid = top+h/2;
        if (i==active) box(g,{4,top,w-8,h},6,highlight);
        auto hint = page.url.empty() ? pref::choice(pref::engines,options[pref::engine]) : hostName(page.url);
        if (page.url.empty()) magnifier(g,20,mid,i==active ? emphasis : muted);
        else siteIcon(g,page,suggestionIcon(page.url),20,mid,16,true);
        text(g,page.title.empty() ? hint : page.title,{36,top,w-50-detail,h},13.2f,light);
        if (detail) text(g,hint,{w-14-detail,top,detail,h},11.5f,i==active ? emphasis : faint,body,StringAlignmentFar);
    }
}

void Window::drawExtensionList(Graphics& g) {
    auto& menu = toolbarMenu;
    float w = menu.width, h = menu.height();
    g.Clear(Color(0xff242526));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    glyph(g,addons,26,25,emphasis);
    text(g,L"Extensions",{44,0,w-210,50},16,light,bold);
    if (menu.hover==menu.toggleAll) box(g,{w-165,10,117,30},7,highlight);
    text(g,hasPinnedExtensions() ? L"Tout masquer" : L"Tout afficher",
         {w-165,10,117,30},12.5f,muted,body,StringAlignmentCenter);
    if (menu.hover==menu.close) box(g,{w-42,10,30,30},7,highlight);
    glyph(g,closeTab,w-27,25,muted);
    for (int i=0;i<menu.rows;++i) {
        int index = menu.offset+i;
        const auto& item = shortcuts[index];
        float y = menu.header+menu.row*(i+.5f);
        bool pinned = !hiddenExtensions.contains(item.id);
        bool over = menu.hover==index;
        if (over) box(g,{8,y-19,w-16,38},9,highlight);
        if (auto icon = iconFor(item.id)) bitmapIcon(g,icon,30,y);
        else glyph(g,addons,30,y,faint);
        text(g,item.name,{52,y-13,w-114,26},13.5f,light);
        float x = w-31;
        if (over && menu.button) box(g,{x-15,y-15,30,30},7,highlight);
        auto ink = pinned || (over && menu.button) ? light : faint;
        auto state = g.Save();
        g.TranslateTransform(x,y);
        if (!pinned) g.RotateTransform(40);
        PointF pin[]{{-4,-7},{4,-7},{3,0},{6,3},{-6,3},{-3,0}};
        SolidBrush face(ink);
        Pen pen(ink,1.3f);
        if (pinned) g.FillPolygon(&face,pin,6);
        else g.DrawPolygon(&pen,pin,6);
        line(g,ink,0,3,0,8,1.3f);
        g.Restore(state);
    }
    if (int(shortcuts.size())>menu.rows) {
        float step = float(menu.rows*menu.row)/shortcuts.size();
        box(g,{w-5,menu.header+menu.offset*step,2,step*menu.rows},1,Color(0x66ffffff));
    }
    line(g,edge,16,h-menu.footer,w-16,h-menu.footer);
    if (menu.hover==menu.manage) box(g,{8,h-40,w-16,34},8,highlight);
    text(g,L"Gérer les extensions",{20,h-42,w-72,38},13.5f,muted,bold);
    glyph(g,forward,w-31,h-23,muted);
}

void Window::drawDownloads(Graphics& g) {
    auto& menu = toolbarMenu;
    float w = menu.width, h = float(menu.height());
    g.Clear(Color(0xff242526));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    glyph(g,downloads,26,25,emphasis);
    text(g,L"Téléchargements",{44,0,w-100,50},16,light,bold);
    if (menu.hover==menu.close) box(g,{w-42,10,30,30},7,highlight);
    glyph(g,closeTab,w-27,25,muted);
    if (transfers.empty()) {
        line(g,edge,18,50,w-18,50);
        text(g,L"Aucun téléchargement",{12,72,w-24,28},15,light,bold,StringAlignmentCenter);
        text(g,L"Tes derniers fichiers apparaîtront ici.",{12,98,w-24,24},13,muted,body,StringAlignmentCenter);
        return;
    }
    for (int i=0; i<menu.rows; ++i) {
        int index = menu.offset+i;
        const auto& item = *transfers[index];
        float y = menu.header+menu.row*(i+.5f);
        bool over = menu.hover==index;
        bool issue = !item.operation && !item.available;
        auto accent = issue ? peach : item.operation ? Color(0xffd3d3d3) : emphasis;
        auto face = over ? Color(0x17ffffff) : index==0 ? Color(0x0dffffff) : Color(0u);
        box(g,{9,y-30,w-18,60},10,face,index==0 ? Color(0x18ffffff) : Color(0u));
        box(g,{21,y-18,36,36},9,Color(28,accent.GetRed(),accent.GetGreen(),accent.GetBlue()));
        auto stroke = [&](float x1,float y1,float x2,float y2) {
            line(g,accent,39+x1,y+y1,39+x2,y+y2,1.45f);
        };
        if (item.operation) glyph(g,downloads,39,y,accent);
        else {
            stroke(-7,-9,2,-9); stroke(2,-9,7,-4); stroke(7,-4,7,9); stroke(7,9,-7,9); stroke(-7,9,-7,-9);
            stroke(2,-9,2,-4); stroke(2,-4,7,-4);
            if (issue) { stroke(0,-1,0,2); circle(g,39,y+5,1,accent); }
            else { stroke(-3,2,-1,4); stroke(-1,4,3,0); }
        }
        float top = y-(item.operation ? 24 : 21);
        auto name = item.file.path.filename().wstring();
        text(g,name.empty() ? L"Fichier" : name,{68,top,w-130,22},14,light,bold,StringAlignmentNear,true);
        text(g,downloadStatus(item),{68,top+22,w-126,18},12.5f,issue ? peach : Color(0xffb8bdbf));
        float x = w-37;
        if (over && menu.button && !issue) box(g,{x-15,y-15,30,30},7,highlight);
        if (item.operation) {
            float span = w-134;
            box(g,{69,y+21,span,3},1.5f,Color(0x28ffffff));
            if (item.total>0) {
                float done = std::clamp(float(item.file.bytes)/item.total,0.f,1.f);
                if (done>0) box(g,{69,y+21,std::max(3.f,span*done),3},1.5f,accent);
            } else box(g,{69,y+21,span*.28f,3},1.5f,accent);
            glyph(g,closeTab,x,y,over && menu.button ? peach : muted);
        } else if (item.available) {
            Pen pen(over ? emphasis : muted,1.4f);
            PointF folder[]{{x-8,y-6},{x-2,y-6},{x,y-4},{x+8,y-4},{x+8,y+6},{x-8,y+6},{x-8,y-6}};
            g.DrawLines(&pen,folder,7);
            g.DrawLine(&pen,x-8,y-1,x+8,y-1);
        }
    }
    if (int(transfers.size())>menu.rows) {
        float step = float(menu.row*menu.rows)/transfers.size();
        box(g,{w-6,menu.header+menu.offset*step,2,step*menu.rows},1,Color(0x66ffffff));
    }
    line(g,edge,18,h-40,w-18,h-40);
    bool clear = std::any_of(transfers.begin(),transfers.end(),[](auto& item) { return !item->operation; });
    bool drag = std::any_of(transfers.begin(),transfers.end(),[](auto& item) { return item->available; });
    if (drag) {
        for (int j=0; j<6; ++j) circle(g,22.f+5*(j%2),h-24+5*(j/2),1.25f,faint);
        text(g,L"Glisser pour copier",{36,h-38,200,37},12.5f,muted);
    } else text(g,clear ? L"Aucun fichier disponible" : L"Téléchargement en cours",{19,h-38,230,37},12.5f,faint);
    if (clear) text(g,L"Effacer la liste",{w-126,h-38,106,37},12.5f,menu.hover==menu.clear ? light : emphasis,bold,StringAlignmentFar);
}

void Window::render(HDC dc, RECT rect) {
    auto paint = [&](RECT region) {
        RECT part{};
        if (!IntersectRect(&part,&rect,&region) || !RectVisible(dc,&part)) return;
        int w = part.right-part.left, h = part.bottom-part.top;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* data = nullptr;
        HBITMAP buffer = CreateDIBSection(dc,&info,DIB_RGB_COLORS,&data,nullptr,0);
        if (!buffer) return;
        HDC memoryDC = CreateCompatibleDC(dc);
        auto old = SelectObject(memoryDC, buffer);
        {
            Bitmap surface(w,h,w*4,PixelFormat32bppPARGB,static_cast<BYTE*>(data));
            Graphics graphics(&surface);
            graphics.Clear(Color(0u));
            graphics.TranslateTransform(-float(part.left),-float(part.top));
            graphics.ScaleTransform(scale,scale);
            draw(graphics);
        }
        BitBlt(dc,part.left,part.top,w,h,memoryDC,0,0,SRCCOPY);
        SelectObject(memoryDC,old);
        DeleteDC(memoryDC);
        DeleteObject(buffer);
    };
    if (current().pageReady && panel==none && !full) {
        auto area = pixels(page,scale);
        LONG margin = std::lround(14*scale);
        LONG left = area.left+margin, right = area.right-margin;
        paint({0,0,left,rect.bottom});
        paint({left,0,right,area.top+margin});
        paint({right,0,rect.right,rect.bottom});
        paint({left,area.bottom-margin,right,rect.bottom});
    } else paint(rect);
}

}
namespace brume {

void Window::drawSettings(Graphics& g) {
    auto state = g.Save();
    const float left = pane.left;
    LinearGradientBrush surface(PointF(0,0),PointF(width,height),Color(0xff212123),Color(0xff17191d));
    g.FillRectangle(&surface,0.f,0.f,width,height);
    SolidBrush sidebarFill(Color(0xff252527));
    g.FillRectangle(&sidebarFill,0.f,0.f,left,height);
    line(g,Color(0x10ffffff),left,0,left,height);
    auto symbol = [&](LPCWSTR name,RectF r,float size,Color ink) {
        text(g,name,r,size,ink,L"Segoe MDL2 Assets",StringAlignmentCenter);
    };
    auto hover = [&](Target t) {
        return hot==t ? std::lerp(hoverFrom,1.f,hoverProgress) : fading==t ? fadeFrom*(1-hoverProgress) : 0.f;
    };
    text(g,L"Paramètres",{58,4,left-60,40},19,light,bold);
    auto q = hub.search;
    box(g,q,10,editing==filter ? focusColor : Color(0xff19191b),editing==filter ? emphasis : edge);
    symbol(L"\ue721",{q.X+3,q.Y,32,q.Height},14,muted);
    if (editing!=filter)
        text(g,hub.query.empty() ? (panel==addons ? L"Filtrer les extensions" : L"Rechercher") : hub.query,
             {q.X+35,q.Y,q.Width-(hub.query.empty() ? 41.f : 67.f),q.Height},13.5f,hub.query.empty() ? faint : light);
    for (auto& c : controls) {
        auto [a,i,_] = c.target;
        auto r = c.box;
        bool over = c.target==hot;
        if (a==section) {
            bool on = pane.category==i;
            float amount = hover(c.target);
            if (on || amount>0) box(g,r,9,on ? neutral(0x23) : Color(BYTE(20*amount),255,255,255));
            if (on) line(g,emphasis,r.X+2,r.Y+r.Height/2-7,r.X+2,r.Y+r.Height/2+7,2.6f);
            auto ink = on ? emphasis : over ? light : muted;
            symbol(pref::groups[i].icon,{r.X+7,r.Y,30,r.Height},15.5f,ink);
            text(g,pref::groups[i].name,{r.X+43,r.Y,r.Width-46,r.Height},left<230 ? 12.5f : 14.f,ink,on ? bold : body);
        } else if (a==leaveHub || a==clearFilter || a==minimize || a==maximize || a==exit) {
            if (over) box(g,r,7,a==exit ? Color(0xffb33e50) : highlight);
            glyph(g,a==leaveHub ? back : a==clearFilter ? closeTab : a,
                  r.X+r.Width/2,r.Y+r.Height/2,over ? light : muted,IsZoomed(window));
        }
    }
    if (height>738) {
        mark(g,25,height-46,23,emphasis);
        text(g,L"Brume",{57,height-54,130,38},15,muted,bold);
    }
    auto contentState = g.Save();
    float fade = 0;
    if (pane.transition) {
        float t = std::min(1.f,float(GetTickCount64()-pane.transition)/190);
        fade = (1-t)*(1-t)*(1-t);
        g.TranslateTransform(0,std::round(12*fade));
    }
    auto view = pane.view;
    if (panel==addons) drawStore(g);
    else {
        const auto& group = pref::groups[pane.category];
        bool searching = !hub.query.empty();
        auto title = searching ? L"Résultats" : group.name;
        auto hint = searching ? L"Tous les paramètres qui correspondent à ta recherche." : group.description;
        box(g,{view.X,view.Y+2,43,43},13,neutral(0x1e),neutral(0x26));
        symbol(searching ? L"\ue721" : group.icon,{view.X,view.Y+2,43,43},21,emphasis);
        text(g,title,{view.X+59,view.Y-5,view.Width-59,34},25,light,bold);
        text(g,hint,{view.X+59,view.Y+27,view.Width-59,25},13.5f,Color(0xffb6b6b6));
        auto clip = g.Save();
        g.SetClip(pane.list,CombineModeIntersect);
        bool any = false;
        for (auto& c : controls) {
            auto [a,i,_] = c.target;
            if (a!=preference && a!=chooseEngine) continue;
            any = true;
            auto r = c.box;
            float cy = r.Y+r.Height/2;
            float amount = hover(c.target);
            bool on = a==chooseEngine && i==options[pref::engine];
            box(g,r,13,on ? Color(0xff363638) : Color(0xff2b2b2e),on ? emphasis : Color(0x17ffffff));
            if (amount>0) box(g,r,13,Color(BYTE(13*amount),255,255,255));
            if (a==chooseEngine) {
                constexpr DWORD colors[]={0xfff3986b,0xff85baff,0xff64d3cb,0xffc7a8fc,0xff92d997,0xff92a7f6,0xffff946e,0xffc59bff};
                Color accent(colors[i]);
                auto name = pref::choice(pref::engines,i);
                float mid = r.X+35;
                circle(g,mid,cy,18,Color(39,accent.GetRed(),accent.GetGreen(),accent.GetBlue()));
                text(g,name.substr(0,1),{mid-18,cy-18,36,36},18,accent,bold,StringAlignmentCenter);
                text(g,name,{r.X+68,r.Y,r.Width-115,r.Height},16,on ? emphasis : light,bold);
                if (on) {
                    circle(g,r.GetRight()-28,cy,11,emphasis);
                    symbol(L"\ue73e",{r.GetRight()-38,cy-10,20,20},12,focusColor);
                } else {
                    Pen outline(Color(0x70ffffff),1.2f);
                    g.DrawEllipse(&outline,r.GetRight()-37,cy-9,18.f,18.f);
                }
                continue;
            }
            auto key = pref::Key(i);
            if (key==pref::home && editing==homeField) {
                box(g,{r.X+15,cy-18,r.Width-30,36},9,focusColor,emphasis);
                continue;
            }
            auto& item = pref::info(key);
            int value = settingValue(key);
            float right = r.GetRight()-20;
            std::wstring detail = item.hint;
            if (key==pref::checkUpdate) detail = updateDetail();
            if (key==pref::home) detail = options.homepage.empty() ? L"Nouvel onglet de Brume" : options.homepage;
            if (key==pref::folder) detail = options.destination.empty() ? L"Dossier Téléchargements de Windows" : options.destination;
            if (key==pref::wallpaper && !options.wallpaper.empty())
                detail = std::filesystem::path(options.wallpaper).filename().wstring();
            float room = item.toggle() ? 91.f : item.button() ? 74.f : 218.f;
            bool danger = key==pref::reset || key==pref::clearPasswords || key==pref::eraseHistory ||
                          key==pref::siteData || key==pref::cookies || key==pref::clearAutofill || key==pref::clearDownloads;
            text(g,item.label,{r.X+20,cy-23,r.Width-room-18,23},14.8f,danger ? peach : light,bold);
            text(g,detail,{r.X+20,cy+1,r.Width-room-18,22},13,Color(0xffb3bdc1));
            if (item.toggle()) {
                float t = float(value);
                if (pane.flip && pane.toggled==i) {
                    float d = std::min(1.f,float(GetTickCount64()-pane.flip)/140);
                    t = std::lerp(1-t,t,d*(2-d));
                }
                auto channel = BYTE(std::lerp(93.f,float(accentGray),t));
                box(g,{right-42,cy-11,42,22},11,Color(255,channel,channel,channel));
                circle(g,right-31+20*t,cy,7.8f,value ? Color(0xff242424) : light);
            } else if (item.button()) {
                symbol(danger ? L"\ue74d" : L"\ue76c",{right-24,cy-14,28,28},15,danger ? peach : muted);
            } else {
                RectF choice{right-172,cy-17,172,34};
                box(g,choice,9,Color(0xff232325),edge);
                auto label = key==pref::limit && value>=12 ? std::to_wstring(value+1)+L" pages" : pref::choice(item.choices,value);
                text(g,label,{choice.X+12,choice.Y,133,34},13.5f,light);
                symbol(L"\ue70d",{right-31,cy-15,28,30},12,muted);
            }
        }
        if (!any) text(g,L"Aucun réglage trouvé",{view.X,pane.list.Y+24,view.Width,40},16,muted,bold,StringAlignmentCenter);
        g.Restore(clip);
        if (pane.maxScroll>0) {
            auto r = pane.list;
            float h = r.Height*r.Height/(r.Height+pane.maxScroll);
            float y = r.Y+(r.Height-h)*pane.scroll/pane.maxScroll;
            box(g,{width-11,y,5,h},2.5f,Color(0x70cecece));
        }
    }
    g.Restore(contentState);
    if (fade>0) {
        SolidBrush fadeBrush(Color(BYTE(134*fade),26,30,31));
        g.FillRectangle(&fadeBrush,left+1,39.f,width-left-1,height-39);
    }
    if (pane.keyboard.action!=none) {
        if (auto* c = control(pane.keyboard)) {
            auto r = c->box;
            r.Inflate(-1,-1);
            box(g,r,9,Color(0u),emphasis);
        }
    }
    if (!message.empty()) {
        RectF note{left+(width-left-480)/2,height-59,480,42};
        box(g,note,11,Color(0xff383838),neutral(0x66));
        text(g,message,{note.X+10,note.Y,460,42},13.5f,light,bold,StringAlignmentCenter);
    }
    g.Restore(state);
}

void Window::drawHubTransition(Graphics& g) {
    if (!hub.waitAt && !hub.revealAt) return;
    bool store = panel==addons;
    auto area = hub.area;
    float start = area.Y+(store ? 98 : 100);
    float cover = hub.waitAt ? 1.f : 1-progressSince(hub.revealAt,190);
    if (!cover) {
        hub.revealAt = 0;
        return;
    }
    if (!hub.waitAt) {
        SolidBrush mask(Color(BYTE(255*cover),store ? 28 : 39,store ? 29 : 39,store ? 31 : 39));
        g.FillRectangle(&mask,area.X-2,start,area.Width+4,area.GetBottom()-start);
    }
    float alpha = hub.waitAt ? progressSince(hub.waitAt+115,145) : hub.skeleton*cover;
    requestFrame(hub.waitAt && alpha>=1 ? 55 : 20);
    if (alpha<=0) return;
    Skeleton skeleton(animations,alpha);
    if (store) {
        for (auto r : hub.grid) {
            skeleton.bar(g,r,.27f,14);
            skeleton.bar(g,{r.X+16,r.Y+15,42,42},1,11);
            skeleton.bar(g,{r.X+68,r.Y+21,(r.Width-88)*.82f,12});
            skeleton.bar(g,{r.X+68,r.Y+43,(r.Width-88)*.59f,8},.65f);
            skeleton.bar(g,{r.X+16,r.Y+69,(r.Width-32)*.93f,8},.74f);
            skeleton.bar(g,{r.X+16,r.Y+88,(r.Width-32)*.68f,8},.74f);
            skeleton.bar(g,{r.GetRight()-109,r.GetBottom()-43,94,30},.8f,9);
        }
    } else {
        float x = area.X, y = area.Y+140, w = area.Width;
        float step = page.Height<520 ? 43 : 56;
        skeleton.bar(g,{x,y-26,w*.35f,11});
        for (float part : {.31f,.43f,.36f}) {
            skeleton.bar(g,{x,y,w,step-4},.3f,7);
            skeleton.bar(g,{x+15,y+step/2-11,18,18});
            skeleton.bar(g,{x+49,y+step/2-7,w*part,10});
            skeleton.bar(g,{x+w-56,y+step/2-7,38,10});
            y += step;
        }
    }
}

void Window::drawStore(Graphics& g) {
    auto state = g.Save();
    float x = hub.area.X, y = hub.area.Y, w = hub.area.Width, end = hub.area.GetBottom();
    box(g,{x,y,35,35},10,neutral(0x1d),neutral(0x25));
    glyph(g,addons,x+17,y+18,emphasis);
    text(g,L"Extensions",{x+45,y-3,w-266,40},24,light,bold);
    line(g,Color(0x23ffffff),x,y+88,x+w,y+88);
    int count = int(hub.matches.size());
    if (hub.waitAt || hub.loading) {
        if (hub.loading && !hub.waitAt) requestFrame(55);
        Skeleton(animations,hub.waitAt ? progressSince(hub.waitAt+115,145) : 1).bar(g,{x+w-90,y+63,90,9});
    } else text(g,std::to_wstring(count)+(count==1 ? L" extension" : L" extensions"),
                {x+w-175,y+46,175,42},12.5f,faint,body,StringAlignmentFar);
    if (hub.cards.empty() && !hub.firstLoad && !hub.loading) {
        float mid = y+hub.area.Height*.55f;
        text(g,hub.query.empty() ? L"Aucune extension installée" : L"Aucun résultat",{x,mid-22,w,32},18,light,bold,StringAlignmentCenter);
        text(g,L"Parcours la sélection dans Découvrir ou ajoute un dossier local.",
             {x,mid+11,w,26},13,muted,body,StringAlignmentCenter);
    }
    for (auto& card : hub.cards) {
        auto r = card.box;
        int i = card.extension;
        auto product = card.product<0 ? nullptr : &products[card.product];
        bool active = i>=0 && hub.extensions[i].enabled;
        bool selected = !hub.selectedId.empty() && (product ? hub.catalog[card.product].id==hub.selectedId :
                                                    hub.extensions[i].id==hub.selectedId);
        auto accent = product ? Color(product->color) : emphasis;
        auto icon = product ? hub.catalog[card.product].icon : iconFor(hub.extensions[i].id);
        auto name = product ? product->name : hub.extensions[i].name.c_str();
        bool hover = (i>=0 && hot.index==i && (hot.action==toggleExtension || hot.action==removeExtension ||
                      hot.action==launchExtension)) || (product && hot.action==product->install);
        box(g,r,14,hover ? Color(0xff333336) : Color(0xff292b2e),
            selected ? emphasis : hover ? Color(0x59ffffff) : Color(0x1affffff));
        box(g,{r.X+16,r.Y+15,42,42},11,Color(31,accent.GetRed(),accent.GetGreen(),accent.GetBlue()));
        if (icon) bitmapIcon(g,icon,r.X+37,r.Y+36,29);
        else glyph(g,addons,r.X+37,r.Y+36,accent);
        text(g,name,{r.X+68,r.Y+13,r.Width-78,24},r.Width<284 ? 14.f : 15.5f,light,bold);
        text(g,product ? product->category : L"Extension locale",
             {r.X+68,r.Y+36,r.Width-78,20},12.5f,accent);
        float ty = r.Y+64+(r.Height-154)*.28f;
        text(g,product ? product->first : L"Extension ajoutée depuis un dossier.",
             {r.X+16,ty,r.Width-30,20},13.5f,muted);
        if (product) text(g,product->second,{r.X+16,ty+19,r.Width-30,20},13.5f,muted);
        if (i>=0 && !active) text(g,L"Désactivée",{r.X+16,r.GetBottom()-43,120,30},13,faint);
    }
    bool more = count>hub.rows;
    if (more) {
        auto label = std::to_wstring(1+hub.offset/hub.rows)+L" / "+std::to_wstring((count+hub.rows-1)/hub.rows);
        text(g,label,{x+w-170,end-35,65,33},13,muted,body,StringAlignmentFar);
    }
    text(g,hub.notice,{x,end-35,w-(more ? 178 : 0),33},13,muted);
    for (auto& c : controls) {
        auto [a,i,_] = c.target;
        if (a<favorites || i==-2 || a==section || a==clearFilter || a==leaveHub || a==filter) continue;
        auto r = c.box;
        float cx = r.X+r.Width/2, cy = r.Y+r.Height/2;
        bool hover = c.target==hot;
        switch (a) {
        case explore:
        case installed: {
            bool on = hub.installedOnly==(a==installed);
            std::wstring caption = a==explore ? L"Découvrir" : L"Installées";
            if (a==installed && !hub.waitAt) caption += L"  ("+std::to_wstring(hub.extensions.size())+L")";
            text(g,caption,r,14,on ? emphasis : hover ? light : muted,bold,StringAlignmentCenter);
            if (on) line(g,emphasis,r.X+3,r.GetBottom(),r.GetRight()-3,r.GetBottom(),2.5f);
            break;
        }
        case installLocal:
            box(g,r,9,hover ? highlight : Color(0x0bffffff),edge);
            glyph(g,add,r.X+18,cy,light);
            text(g,L"Ajouter un dossier",{r.X+32,r.Y,r.Width-37,r.Height},13,light,bold);
            break;
        case leaveHub:
        case pageUp:
        case pageDown:
            if (hover || a!=leaveHub) box(g,r,8,hover ? highlight : Color(0x10ffffff));
            glyph(g,a==leaveHub ? closeTab : a==pageUp ? back : forward,cx,cy,light);
            break;
        case toggleExtension: {
            bool enabled = hub.extensions[i].enabled;
            float t = float(enabled);
            if (pane.flip && pane.toggled==i) {
                float d = std::min(1.f,float(GetTickCount64()-pane.flip)/140);
                t = std::lerp(1-t,t,d*(2-d));
            }
            box(g,{cx-19,cy-10,38,20},10,enabled ? emphasis : Color(0xff74767a),hover ? light : Color(0u));
            circle(g,cx-9+18*t,cy,7,enabled ? focusColor : light);
            break;
        }
        case removeExtension: {
            if (hover) box(g,r,7,Color(0x23ffab90));
            Pen pen(hover ? peach : faint,1.3f);
            g.DrawRectangle(&pen,cx-5,cy-4,10.f,11.f);
            g.DrawLine(&pen,cx-7,cy-6,cx+7,cy-6);
            g.DrawLine(&pen,cx-2,cy-8,cx+2,cy-8);
            break;
        }
        case launchExtension:
            box(g,r,8,hover ? neutral(0x38) : neutral(0x18));
            text(g,L"Ouvrir",r,13,emphasis,bold,StringAlignmentCenter);
            break;
        case securePass:
            text(g,L"↗",{r.GetRight()-20,r.Y,20,20},14,hover ? light : faint);
            break;
        default:
            box(g,r,9,hover ? Color(0xfffafafa) : emphasis);
            glyph(g,add,r.X+15,cy,focusColor);
            text(g,L"Ajouter",{r.X+29,r.Y,r.Width-30,r.Height},13,focusColor,bold);
            break;
        }
    }
    drawHubTransition(g);
    g.Restore(state);
}

void Window::drawHub(Graphics& g) {
    if (panel==addons) return drawStore(g);
    auto state = g.Save();
    GraphicsPath mask;
    rounded(mask,page,pageRadius);
    g.SetClip(&mask,CombineModeIntersect);
    LinearGradientBrush bg(PointF(page.X,page.Y),PointF(page.GetRight(),page.GetBottom()),
                           Color(0xff303030),Color(0xff202020));
    g.FillPath(&bg,&mask);
    float x=hub.area.X, y=hub.area.Y, w=hub.area.Width, end=hub.area.GetBottom();
    auto label = [](Action a) {
        switch (a) {
        case favorites: return L"Favoris";
        case history: return L"Historique";
        case importer: return L"Importer";
        default: return L"Extensions";
        }
    };
    text(g,L"Bibliothèque",{x-3,y-6,w-54,44},24,light,bold);
    const Color accent(0xffe2e2e2);
    auto note = [&](const std::wstring& str, float top, Color ink=muted) {
        text(g,str,{x,top,w,28},13,ink);
    };
    auto centerNotice = [&](const std::wstring& str) {
        text(g,str,{x,y+187,w,40},15,muted,body,StringAlignmentCenter);
    };
    if ((panel==favorites || panel==history) && hub.entries.empty())
        centerNotice(hub.query.empty() ? L"Aucune page enregistrée." : L"Aucun résultat pour cette recherche.");
    if (panel==importer && !hub.waitAt) {
        if (hub.connections) {
            text(g,L"Connexions",{x,y+102,w-128,34},17,light,bold);
            auto card = [&](int index,LPCWSTR title,LPCWSTR firstLine,LPCWSTR secondLine) {
                auto bounds = accountCard(index);
                box(g,bounds,12,Color(0x0bffffff),edge);
                float left = bounds.X+17, top = bounds.Y+bounds.Height/2-36;
                float span = w-200;
                text(g,title,{left,top,span,24},15,light,bold);
                text(g,firstLine,{left,top+29,span,22},13,muted);
                text(g,secondLine,{left,top+50,span,22},13,muted);
            };
            card(0,L"Google et YouTube",L"Reconnecte chaque compte dans Brume.",
                 L"Google peut refuser la connexion via WebView2.");
            card(1,L"Mots de passe de Zen",L"Importe le CSV de Zen dans le coffre Bitwarden.",
                 L"Les sessions ouvertes restent dans Zen.");
        } else if (hub.origin.empty()) {
            note(hub.notice.empty() ? L"Choisis un profil ou un export pour voir les données disponibles." :
                 hub.notice,y+161,hub.notice.empty() ? muted : emphasis);
            if (hub.sources.empty()) note(L"Aucun profil détecté. Choisis un fichier ou un dossier.",y+214);
        } else {
            note(hub.origin,y+103,accent);
            if (hub.data.warnings.empty())
                note(hub.notice.empty() ? L"Les doublons sont ignorés. Les onglets seront ouverts en veille." :
                     hub.notice,end-72,hub.notice.empty() ? muted : peach);
        }
    }
    for (auto& c:controls) {
        auto [a,i,_]=c.target;
        if (a<favorites || i==-2) continue;
        auto r=c.box;
        bool hover=hot==c.target;
        float cy=r.Y+r.Height/2;
        auto button = [&](const std::wstring& str,bool primary=false) {
            box(g,r,7,primary ? (hover ? Color(0xfff6f6f6) : accent) : hover ? highlight : Color(0x12ffffff));
            text(g,str,r,13,primary ? focusColor : light,bold,StringAlignmentCenter);
        };
        switch (a) {
        case favorites: case history: case importer: case addons:
            if (a==panel || hover) box(g,r,7,a==panel ? Color(0x22ffffff) : highlight);
            text(g,label(a),r,13,a==panel ? light : muted,bold,StringAlignmentCenter);
            break;
        case leaveHub:
        case removeExtension:
        case eraseEntry:
            if (hover) box(g,r,9,highlight);
            glyph(g,closeTab,r.X+r.Width/2,cy,hover ? peach : light);
            break;
        case filter:
            box(g,r,7,focusColor,editing==filter ? accent : edge);
            magnifier(g,r.X+19,cy,muted);
            if (editing!=filter) text(g,hub.query.empty() ? L"Rechercher par titre ou adresse" : hub.query,
                {r.X+38,r.Y,r.Width-46,r.Height},14,hub.query.empty()? muted : light);
            break;
        case openEntry: {
            auto& v=hub.entries[i];
            auto domain=hostName(v.page.url);
            if (hover) box(g,r,10,highlight);
            siteIcon(g,v.page,iconFor(v.page.url),r.X+22,cy);
            text(g,v.page.title.empty()?domain:v.page.title,{r.X+44,cy-21,r.Width-52,22},14,light,bold);
            auto detail = v.folder.empty() ? v.page.url : domain+L"  ·  "+v.folder;
            text(g,detail,{r.X+44,cy,r.Width-141,20},12,muted);
            if (panel==history && v.time>0 && v.time<32503680000LL) {
                ULARGE_INTEGER stamp{};
                stamp.QuadPart=(v.time+11644473600LL)*10000000LL;
                FILETIME ft{stamp.LowPart,stamp.HighPart}, local{};
                SYSTEMTIME date{};
                wchar_t shortDate[32]{};
                FileTimeToLocalFileTime(&ft,&local);
                FileTimeToSystemTime(&local,&date);
                GetDateFormatEx(L"fr-FR",0,&date,L"dd MMM yyyy",shortDate,32,nullptr);
                text(g,shortDate,{r.GetRight()-93,cy,88,20},12,muted,body,StringAlignmentFar);
            }
            break;
        }
        case saveEntry: {
            bool pinned=pinIndex(hub.entries[i].page.url)>=0;
            if (hover) box(g,r,9,highlight);
            glyph(g,bookmark,r.X+18,cy,pinned?peach:muted,pinned);
            break;
        }
        case clearHistory: button(L"Effacer"); break;
        case pageUp: button(L"Précédent"); break;
        case pageDown: button(L"Suivant"); break;
        case pickSource: {
            box(g,r,10,hover ? highlight : Color(0x0cffffff));
            auto& source=hub.sources[i];
            text(g,source.name,{r.X+14,r.Y,r.Width-64,r.Height},15,light,bold);
            glyph(g,go,r.GetRight()-26,cy,muted);
            break;
        }
        case pickFile: button(L"Fichier HTML ou Arc (.md)"); break;
        case pickFolder: button(L"Dossier de profil"); break;
        case accounts: button(hub.connections ? L"Retour" : L"Connexions"); break;
        case googleLogin: button(L"Compte Google",true); break;
        case youtube: button(L"Ouvrir YouTube"); break;
        case vault: button(vaultAvailable() ? L"Ouvrir Bitwarden" : L"Configurer Bitwarden",true); break;
        case importGuide: button(L"Guide d’import  ↗"); break;
        case category: {
            size_t sizes[]={hub.data.bookmarks.size(),hub.data.history.size(),hub.data.tabs.size()};
            std::wstring labels[]={L"Favoris",L"Historique",L"Onglets ouverts · sans les connexions"};
            box(g,r,7,hover && sizes[i]?highlight:Color(0x10ffffff));
            box(g,{r.X+15,cy-9,18,18},4,hub.include[i] ? accent : Color(0u),edge);
            if (hub.include[i]) {
                line(g,focusColor,r.X+19,cy,r.X+23,cy+4,2);
                line(g,focusColor,r.X+23,cy+4,r.X+29,cy-4,2);
            }
            text(g,labels[i],{r.X+49,r.Y,w-166,r.Height},14,sizes[i] ? light : faint,bold);
            text(g,std::to_wstring(sizes[i]),{r.GetRight()-115,r.Y,100,r.Height},14,muted,bold,StringAlignmentFar);
            break;
        }
        case importWarnings:
            text(g,L"Détails  ↗  ·  " + hub.notice,r,13,hover ? light : peach);
            break;
        case commitImport: button(L"Importer",true); break;
        case cancelImport: button(L"Retour"); break;
        default: break;
        }
    }
    if (panel==importer) drawHubTransition(g);
    g.Restore(state);
    Pen rim(edge,1);
    g.DrawPath(&rim,&mask);
}
}
