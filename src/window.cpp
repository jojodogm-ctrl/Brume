#include "window.h"
#include "callback.h"
#include "defaults.h"
#include "brume-version.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cwctype>
#include <utility>

namespace brume {
using namespace Gdiplus;
using enum Action;

namespace {
constexpr UINT commandMessage = WM_APP + 2;
constexpr UINT volumeTimer = 15, gripTimer = 17, mediaWaitTimer = 18, effectsTimer = 19;
constexpr UINT housekeeping = 2, dismiss = 3, hoverTimer = 5, slideTimer = 9, landingTimer = 10, dragTimer = 11, rowsTimer = 12;
constexpr COLORREF fieldColor = RGB(48, 48, 48);
constexpr UINT firstBookmarkItem = 1000;

void appendBookmarkItem(HMENU menu, UINT id, std::wstring name) {
    for (auto& ch : name) if (ch<32) ch=L' ';
    if (useSystemPopups())
        for (auto i=name.find(L'&'); i!=name.npos; i=name.find(L'&',i+2)) name.insert(i,1,L'&');
    AppendMenu(menu,MF_STRING,id,name.c_str());
}

void eraseWord(HWND edit,bool forward) {
    DWORD first = 0, last = 0;
    SendMessage(edit,EM_GETSEL,WPARAM(&first),LPARAM(&last));
    if (first==last) {
        std::wstring text(GetWindowTextLength(edit)+1,L'\0');
        text.resize(GetWindowText(edit,text.data(),int(text.size())));
        auto kind = [](wchar_t ch) {
            if (std::iswspace(ch)) return 0;
            return ch>=128 || std::iswalnum(ch) || ch==L'_' ? 1 : 2;
        };
        auto next = [&] {
            if (forward) return last<text.size() ? kind(text[last]) : -1;
            return first ? kind(text[first-1]) : -1;
        };
        auto advance = [&] { if (forward) ++last; else --first; };
        while (next()==0) advance();
        int group = next();
        while (group>=0 && next()==group) advance();
        if (first==last) return;
        SendMessage(edit,EM_SETSEL,first,last);
    }
    SendMessage(edit,EM_REPLACESEL,TRUE,LPARAM(L""));
}

void fillGlass(HDC dc, DWORD pixel) {
    RECT rect{};
    if (GetClipBox(dc,&rect)>NULLREGION) {
        // A GDI brush would leave zero alpha on the glass surface between WebView frames.
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = info.bmiHeader.biHeight = 1;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        StretchDIBits(dc,rect.left,rect.top,rect.right-rect.left,rect.bottom-rect.top,
                      0,0,1,1,&pixel,&info,DIB_RGB_COLORS,SRCCOPY);
    }
}

float layoutScale(HWND hwnd, int density, int w, int h) {
    return std::min({GetDpiForWindow(hwnd)/96.f * densityScale[density],w/764.f,h/478.f});
}

float expandedWidth(float w, int preferred) {
    if (!preferred) return std::clamp(std::round(w*.185f),188.f,234.f);
    return std::clamp(float(preferred),184.f,std::clamp(w-538.f,184.f,440.f));
}

RectF pageBounds(float w, float h, float sidebar, bool bar, bool full) {
    if (full) return {0,0,w,h};
    float top = bar ? 68.f : 40.f;
    return {sidebar,top,w-sidebar-9,h-top-9};
}

bool desktopBlur(HWND window, bool enabled) {
    // WCA_ACCENT_POLICY is optional. Keep the transparent frame on unsupported builds.
    struct Policy { int state, flags; DWORD tint; int animation; };
    struct Attribute { int key; Policy* value; size_t length; };
    using SetAttribute = BOOL (WINAPI*)(HWND,Attribute*);
    static auto apply = std::bit_cast<SetAttribute>(
        GetProcAddress(GetModuleHandle(L"user32.dll"), "SetWindowCompositionAttribute"));
    Policy policy{enabled ? 3 : 0,0,0x01000000,0};
    Attribute data{19,&policy,sizeof(policy)};
    return apply && apply(window,&data);
}

}

RECT pixels(RectF box, float scale) {
    return {std::lround(box.X * scale), std::lround(box.Y * scale),
            std::lround(box.GetRight() * scale), std::lround(box.GetBottom() * scale)};
}

namespace {
std::wstring title(const Page& page) {
    return page.url.empty() ? L"Accueil" : page.title.empty() ? hostName(page.url) : page.title;
}
}

LRESULT CALLBACK Window::contentProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    if (msg!=WM_PAINT && msg!=WM_PRINTCLIENT && msg!=WM_ERASEBKGND) return DefSubclassProc(hwnd,msg,w,l);
    PAINTSTRUCT ps{};
    HDC dc = msg==WM_PAINT ? BeginPaint(hwnd,&ps) : HDC(w);
    auto* self = reinterpret_cast<Window*>(data);
    if (self && self->pageFade.frame) {
        RECT area{};
        GetClientRect(hwnd,&area);
        Graphics g(dc);
        g.SetCompositingMode(CompositingModeSourceCopy);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetInterpolationMode(InterpolationModeNearestNeighbor);
        g.DrawImage(self->pageFade.frame.get(),0,0,int(area.right),int(area.bottom));
    } else fillGlass(dc,0xff2c2c2c);
    if (msg==WM_PAINT) EndPaint(hwnd,&ps);
    return msg==WM_ERASEBKGND;
}

bool Window::create(const std::wstring& url,Window* source) {
    INITCOMMONCONTROLSEX init{sizeof(init), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&init);
    WNDCLASSEX wc{sizeof(wc), CS_DBLCLKS, proc, 0, 0, GetModuleHandle(nullptr),
                 LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(1)), LoadCursor(nullptr, IDC_ARROW),
                 nullptr, nullptr, windowClass, nullptr};
    if (!RegisterClassEx(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    RECT work{};
    SystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0);
    int w = std::min(int(work.right - work.left), MulDiv(1280, GetDpiForSystem(), 96));
    int h = std::min(int(work.bottom - work.top), MulDiv(820, GetDpiForSystem(), 96));
    if (!CreateWindowEx(WS_EX_APPWINDOW, windowClass, L"Brume", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                        (work.left + work.right - w) / 2, (work.top + work.bottom - h) / 2,
                        w, h, nullptr, nullptr, wc.hInstance, this)) return false;
    content = CreateWindowEx(0, L"STATIC", nullptr, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                             0, 0, 0, 0, window, nullptr, wc.hInstance, nullptr);
    edit = CreateWindowEx(WS_EX_LAYERED, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | ES_LEFT,
                          0, 0, 0, 0, window, nullptr, wc.hInstance, nullptr);
    if (!content || !edit) return false;
    SetWindowSubclass(content,contentProc,1,0);
    SetWindowSubclass(content,paneProc,2,DWORD_PTR(this));
    SetWindowSubclass(edit,editProc,1,DWORD_PTR(this));
    // GDI edit controls otherwise inherit the transparent frame's alpha.
    SetLayeredWindowAttributes(edit, 0, 255, LWA_ALPHA);
    SendMessage(edit, EM_SETLIMITTEXT, 16384, 0);
    SendMessage(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    editBrush = CreateSolidBrush(fieldColor);
    tips = CreateWindowEx(WS_EX_TOPMOST, TOOLTIPS_CLASS, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                          0, 0, 0, 0, window, nullptr, wc.hInstance, nullptr);
    TOOLINFO tool{};
    tool.cbSize = sizeof(tool);
    tool.hwnd = window;
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.uId = reinterpret_cast<UINT_PTR>(window);
    tool.lpszText = const_cast<LPWSTR>(L"");
    SendMessage(tips, TTM_ADDTOOL, 0, LPARAM(&tool));
    SendMessage(tips, TTM_SETMAXTIPWIDTH, 0, 410);
    SendMessage(tips, TTM_SETDELAYTIME, TTDT_INITIAL, 550);
    begin(window,url,source);
    shortcuts = library.shortcuts();
    hiddenExtensions = library.hiddenExtensions();
    readBookmarks();
    updateBackdrop();
    SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                 SWP_NOACTIVATE | SWP_FRAMECHANGED);
    layout();
    refreshMemory();
    enableLinkDrop();
    SetTimer(window, housekeeping, 3000, nullptr);
    return true;
}

void Window::updateBackdrop(bool force) {
    hideTooltip();
    nativeTips = useSystemPopups();
    SendMessage(tips,TTM_ACTIVATE,nativeTips && !dragging,0);
    SystemParametersInfo(SPI_GETCLIENTAREAANIMATION,0,&animations,0);
    if (!options[pref::motion]) animations = FALSE;
    if (!animations) {
        stopPageFade();
        if (ready) recalculate();
    }
    BOOL instant = !animations;
    DwmSetWindowAttribute(window,DWMWA_TRANSITIONS_FORCEDISABLED,&instant,sizeof(instant));
    if (!force && backdrop==prefs.backdrop) return;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    backdrop = prefs.backdrop;
    DWM_SYSTEMBACKDROP_TYPE style = DWMSBT_NONE;
    DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &style, sizeof(style));
    MARGINS frame{};
    auto frameResult = DwmExtendFrameIntoClientArea(window, &frame);
    DWM_BLURBEHIND blend{};
    blend.dwFlags = DWM_BB_ENABLE;
    blend.fEnable = backdrop != Backdrop::solid;
    if (blend.fEnable) {
        blend.dwFlags |= DWM_BB_BLURREGION;
        blend.hRgnBlur = CreateRectRgn(-1,-1,0,0);
    }
    auto alpha = DwmEnableBlurBehindWindow(window, &blend);
    if (blend.hRgnBlur) DeleteObject(blend.hRgnBlur);
    if (FAILED(frameResult) || FAILED(alpha)) backdrop = Backdrop::solid;
    if (!desktopBlur(window,backdrop == Backdrop::frosted) && backdrop == Backdrop::frosted)
        backdrop = Backdrop::clear;
    InvalidateRect(window, nullptr, FALSE);
}

void Window::resetFont(float factor) {
    scale = factor;
    auto old = editFont;
    editFont = CreateFont(-std::lround(14 * scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, 0, 0, CLEARTYPE_NATURAL_QUALITY, 0, L"Segoe UI");
    SendMessage(edit, WM_SETFONT, WPARAM(editFont), TRUE);
    if (old) DeleteObject(old);
}

void Window::mediaChanged(Tab& tab, bool refresh) {
    auto& media = tab.media;
    if (!mediaWaiting && media.waiting())
        mediaWaiting = SetTimer(window,mediaWaitTimer,150,nullptr)!=0;
    if (!media.volumeReady && media.volume>=0) {
        media.volumeReady = true;
        if (media.volume>0 && options.mediaVolume>=0) setVolume(tab,options.mediaVolume,true);
    }
    if (refresh) {
        if (playerMotion.view==tab.view || playerMotion.preview==tab.view) playerMotion.dirty = true;
        redraw();
    } else if (tab.media.watching) invalidatePlayer();
}

void Window::expireMedia() {
    auto now = GetTickCount64();
    bool waiting = false, changed = false;
    for (auto& t : tabs) {
        auto& m = t->media;
        if (m.queueUntil && now>=m.queueUntil) {
            if (t->view==playerMotion.view) playerMotion.dirty = true;
            if (m.interrupted) {
                m = {};
                scheduleEco(*t);
            } else {
                m.queue.clear();
                m.queueTop = 0;
                m.playingIndex = -1;
                m.queueUntil = 0;
                if (m.watching && t->web) t->web->PostWebMessageAsString(L"brume:media:watch");
            }
            changed = true;
        }
        if (m.artworkUntil && now>=m.artworkUntil) {
            if (t->view==playerMotion.view) playerMotion.dirty = true;
            m.artworkUntil = 0;
            changed = true;
        }
        if (m.headerUntil && now>=m.headerUntil) {
            if (t->view==playerMotion.view) playerMotion.dirty = true;
            m.headerUntil = 0;
            changed = true;
        }
        if (m.moreUntil && now>=m.moreUntil) {
            m.moreUntil = 0;
            changed = true;
        }
        waiting |= m.waiting();
    }
    mediaWaiting = waiting;
    if (!waiting) KillTimer(window,mediaWaitTimer);
    if (changed) redraw();
}

float Window::progressSince(ULONGLONG start, UINT duration) const {
    if (!animations || !start) return 1;
    auto now = GetTickCount64();
    float t = now<=start ? 0.f : std::min(1.f,float(now-start)/duration);
    return t*t*(3-2*t);
}

void Window::requestFrame(UINT delay) {
    if (!animations || (minimized && !floating.active()) || (frameDelay && frameDelay<=delay)) return;
    if (SetTimer(window,effectsTimer,delay,nullptr)) frameDelay = delay;
}

void Window::advanceEffects() {
    KillTimer(window,effectsTimer);
    frameDelay = 0;
    if (!ready || (minimized && !floating.active())) return;
    if (hub.waitAt || hub.revealAt || (panel==addons && hub.loading)) invalidate(hub.area);
    auto& motion = playerMotion;
    if (motion.start) {
        motion.progress = progressSince(motion.start,205);
        motion.opacity = std::lerp(motion.from,motion.view ? 1.f : 0.f,motion.progress);
        bool sizeChanged = !motion.view || motion.oldHeight!=motion.targetHeight;
        if (motion.progress==1) {
            motion.start = 0;
            motion.previous.reset();
        } else requestFrame(15);
        if (sizeChanged) {
            fitSidebar();
            invalidate({0,pinsY-2,sidebar,height-pinsY+2});
        } else invalidatePlayer();
    } else if (player>=0 && player<int(tabs.size())) {
        const auto& m = tabs[player]->media;
        if (m.waiting()) invalidatePlayer();
    }
}

void Window::layoutPlayer() {
    player = !floating.active() && (full || inSettings() || !sidebar) ? -1 : playingTab();
    if (floating.active() && player<0) closePlayer();
    bool detached = floating.active();
    floating.controls.clear();
    bool compact = detached ? floating.extent.Height<50 : sidebar-paneOffset<182;
    companion = player<0 || compact ? -1 : playingTab(player);
    for (int i=0;i<int(tabs.size());++i) {
        auto& t = *tabs[i];
        bool watch = (i==player || i==companion) && !compact && (!minimized || detached);
        if (t.web && t.media.watching!=watch) {
            t.media.watching = watch;
            t.web->PostWebMessageAsString(watch ? L"brume:media:watch" : L"brume:media:hide");
        }
    }
    tabBottom = height-38;
    auto& motion = playerMotion;
    auto view = player<0 ? 0 : tabs[player]->view;
    auto other = companion<0 ? 0 : tabs[companion]->view;
    bool animate = animations && (detached || (sidebar && !minimized && !full && !inSettings() && !slideDuration &&
                   pressed.action!=mediaGrip && pressed.action!=sidebarGrip));
    bool transition = animate && (view!=motion.view || other!=motion.preview || motion.dirty);
    if (!animate) {
        motion = {};
        motion.opacity = view ? 1 : 0;
    } else if (transition) {
        if (motion.frame) motion.previous = std::move(motion.frame);
        bool pending = view && tabs[player]->media.waiting();
        motion.start = GetTickCount64()+(pending ? 105 : 0);
        motion.progress = 0;
        motion.from = motion.opacity;
        motion.oldHeight = mediaPanel.Height;
        motion.dirty = false;
    }
    if (motion.start) requestFrame(15);
    motion.view = view;
    motion.preview = other;
    auto& p = playerLayout;
    p = {};
    if (player<0) {
        if (motion.previous && motion.start) tabBottom = mediaPanel.Y-5;
        else mediaPanel = {};
        return;
    }
    auto& t = *tabs[player];
    auto& media = t.media;
    float base = media.volume<0 ? 104.f : 130.f;
    if (companion>=0) {
        p.previewY = base;
        base += 40;
    }
    int count = media.queueUntil && media.queue.empty() ? 6 : int(media.queue.size());
    int pinLines = int(prefs.pins.size()+2)/3;
    int pages = std::max(1,int(tabOrder.size()));
    float room = height-49-pinsY-34-tabHeight-9;
    float limit = room-(pinLines ? 54 : 0)-tabHeight;
    float automatic = room-54*pinLines-tabHeight*pages;
    bool offer = !count && media.openQueue;
    float maximum = base+(count ? queueHeader+playerRow*std::min(count,6) : offer ? 34 : 0);
    p.limit = int(std::min(limit,maximum));
    int preferred = draggedHeight ? draggedHeight : options.playerHeight;
    float h = float(std::min(preferred,p.limit));
    if (compact) h = 38;
    else if (!preferred) {
        h = automatic<base ? 56.f : base;
        int rows = int((std::min(automatic,maximum)-base-queueHeader)/playerRow);
        if (rows>0) h += queueHeader+rows*playerRow;
        else if (offer && automatic>=maximum) h = maximum;
    } else h = std::max(56.f,h);
    if (detached) h = floating.extent.Height;
    if (transition) motion.targetHeight = h;
    if (motion.start && h==motion.targetHeight && motion.oldHeight>=56 && !compact)
        h = std::round(std::lerp(motion.oldHeight,h,motion.progress));
    if (detached) {
        mediaPanel = {0,0,floating.extent.Width,h};
        invalidatePlayer();
    } else {
        mediaPanel = {8+paneOffset,height-44-h,sidebar-paneOffset-16,h};
        tabBottom = mediaPanel.Y-5;
    }
    auto button = [&](Action action,float x,float y,float w,float height,std::wstring hint,int row=-1) {
        auto& targets = detached ? floating.controls : controls;
        targets.push_back({{action,int(t.view),row},{mediaPanel.X+x,mediaPanel.Y+y,w,height},std::move(hint)});
    };
    float w = mediaPanel.Width;
    auto toggle = media.pausedAt ? L"Reprendre" : L"Pause";
    if (compact) {
        button(mediaToggle,0,0,w,h,media.title+L"\n"+toggle);
        if (detached) button(mediaDismiss,w-14,0,14,14,L"Rattacher le lecteur");
        return;
    }

    auto reveal = [h](float from,float to) {
        float a = std::clamp((h-from)/(to-from),0.f,1.f);
        return a*a*(3-2*a);
    };
    p.expand = reveal(78,104);
    p.title = reveal(70,84);
    p.artist = reveal(88,100);
    p.progress = reveal(96,104);
    p.volume = media.volume<0 ? 0 : reveal(111,128);
    p.playX = w/2+10*(1-p.expand);
    p.playY = std::lerp(32.f,82.f,std::min(1.f,(h-56)/48));
    p.spacing = std::lerp(32.f,49.f,p.expand);
    p.closeY = std::lerp(32.f,23.f,p.title);
    button(mediaGrip,0,-3,w,15,detached ? L"Déplacer le lecteur" :
           L"Glisser pour ajuster le lecteur · Double-clic pour la taille automatique");
    button(mediaOpen,5,12,p.title>0 ? w-33 : 40,40,media.title+L"\nAfficher l’onglet · Glisser pour déplacer le lecteur");
    if (companion>=0) {
        auto& second = *tabs[companion];
        auto hint = second.media.title+L"\nAfficher l’autre onglet";
        if (h>=p.previewY+38) button(mediaPreview,5,p.previewY,w-10,36,hint,int(second.view));
        else button(mediaPreview,24,31,26,19,hint,int(second.view));
    }
    button(mediaDismiss,w-26,p.closeY-11.5f,23,23,detached ? L"Rattacher le lecteur" : L"Masquer le lecteur");
    if (p.progress>.5f && media.seekable && !media.interrupted && !media.headerUntil)
        button(mediaSeek,12,p.playY-28,w-24,12,L"Position de lecture");
    if (media.previous) button(mediaPrevious,p.playX-p.spacing-15,p.playY-15,30,30,L"Précédent");
    button(mediaToggle,p.playX-17,p.playY-17,34,34,toggle);
    if (media.next) button(mediaNext,p.playX+p.spacing-15,p.playY-15,30,30,L"Suivant");
    if (p.volume>0) {
        button(mediaMute,4,99,26,std::min(h-99,26.f),L"Activer ou couper le son");
        button(mediaVolume,32,101,w-74,std::min(h-101,22.f),L"Volume · Glisser ou utiliser la molette");
    }

    if (offer && h>=base+32) button(mediaPlaylist,6,base,w-12,28,L"Afficher la file du site");
    if (!count) return;
    p.listY = base+queueHeader;
    p.header = reveal(base+15,p.listY);
    if (p.header>.5f)
        button(mediaOpen,6,base,w-12,queueHeader,media.playlist+L"\nAfficher la playlist",0);
    if (h<=p.listY) return;
    p.rows = std::min(float(count),(h-p.listY)/playerRow);
    if (media.queueUntil) return;
    p.maxTop = std::max(0,count-std::max(1,int(p.rows)));
    media.queueTop = std::clamp(media.queueTop,0,p.maxTop);
    p.scroll = std::min(float(media.queueTop),count-p.rows);
    p.first = int(p.scroll);
    p.end = std::min(count,int(std::ceil(p.scroll+p.rows)));
    for (int i=p.first;i<p.end;++i) {
        float y = p.rowY(i);
        float top = std::max(p.listY,y);
        float visible = std::min(h,y+playerRow)-top;
        if (visible<16) continue;
        auto& track = media.queue[i];
        button(mediaQueue,5,top,w-10,visible,track.title+L"\n"+track.artist,i);
    }
}

void Window::dragPlayer(int y) {
    if (floating.hwnd || player<0 || pressed.index!=int(tabs[player]->view) || playerLayout.limit<56) return;
    int next = std::clamp(int(std::lround(gripStart+(pressPoint.y-y)/scale)),56,playerLayout.limit);
    if (next==mediaPanel.Height) return;
    draggedHeight = next;
    fitSidebar();
    invalidate({0,pinsY-2,sidebar,height-pinsY+2});
}

void Window::setVolume(Tab& tab, int value, bool restore) {
    auto& media = tab.media;
    if (!tab.web || media.volume<0 || media.volume==value) return;
    media.revision = media.revision==INT_MAX ? 1 : media.revision+1;
    if (!restore) rememberVolume(value);
    media.pendingUntil = GetTickCount64()+1500;
    if (!value) media.restoreVolume = media.volume;
    if (!media.rampSteps) media.rampLevel = media.volume;
    media.volume = value;
    // Hidden WebViews throttle JavaScript timers, so pace the fade on the host.
    if (!restore && (media.rampSteps || SetTimer(window,volumeTimer,15,nullptr))) media.rampSteps = 4;
    else {
        media.rampSteps = 1;
        advanceVolume(tab);
    }
    invalidatePlayer();
}

void Window::advanceVolume(Tab& tab) {
    auto& media = tab.media;
    media.rampLevel += int(std::lround(float(media.volume-media.rampLevel)/media.rampSteps));
    auto command = --media.rampSteps ? L"brume:media:fade:"+std::to_wstring(media.rampLevel) :
        L"brume:media:volume:"+std::to_wstring(media.volume)+L":"+std::to_wstring(media.revision);
    if (FAILED(tab.web->PostWebMessageAsString(command.c_str()))) {
        media.rampSteps = 0;
        media.pendingUntil = 0;
    }
}

void Window::mediaAction(Target target) {
    if (player<0 || player>=int(tabs.size())) return;
    auto& t = *tabs[player];
    if (!t.web || target.index!=int(t.view)) return;
    auto& media = t.media;
    switch (target.action) {
    case mediaOpen: return select(player);
    case mediaPlaylist:
        if (media.openQueue && !media.queueUntil && SUCCEEDED(t.web->PostWebMessageAsString(L"brume:media:openqueue"))) {
            media.queueUntil = GetTickCount64()+3500;
            mediaChanged(t,true);
        }
        return;
    case mediaPreview:
        if (companion>=0 && target.row==int(tabs[companion]->view)) select(companion);
        return;
    case mediaDismiss: media.dismissed = true; return redraw();
    case mediaToggle: t.web->PostWebMessageAsString(L"brume:media:toggle"); break;
    case mediaPrevious:
    case mediaNext:
    case mediaQueue: {
        std::wstring action = target.action==mediaNext ? L"nexttrack" : L"previoustrack";
        if (target.action==mediaQueue) {
            if (!control(target) || media.queueUntil || target.row<0 || target.row>=int(media.queue.size())) return;
            if (target.row==media.playingIndex) {
                if (media.pausedAt) t.web->PostWebMessageAsString(L"brume:media:toggle");
                return;
            }
            action = L"queue:"+std::to_wstring(media.queueVersion)+L":"+std::to_wstring(target.row);
        }
        if (SUCCEEDED(t.web->PostWebMessageAsString((L"brume:media:"+action).c_str()))) {
            media.headerUntil = GetTickCount64()+2800;
            if (media.music && !media.queue.empty()) media.queueUntil = GetTickCount64()+4800;
            mediaChanged(t,true);
        }
        break;
    }
    case mediaMute:
        setVolume(t,media.volume ? 0 : media.restoreVolume);
        break;
    default: break;
    }
}

void Window::seekAt(int x, bool commit) {
    auto* track = control(pressed);
    if (!track || player<0) return;
    auto& t = *tabs[player];
    auto& m = t.media;
    if (!t.web || !m.seekable || seekTimeline!=m.timeline || pressed.index!=int(t.view)) return;
    seekValue = std::clamp(int(std::lround((x/playerScale()-track->box.X)*1000/track->box.Width)),0,1000);
    if (commit) {
        int serial = m.seekRevision==INT_MAX ? 1 : m.seekRevision+1;
        auto command = L"brume:media:seek:"+std::to_wstring(seekTimeline)+L":"+std::to_wstring(seekValue)+
                       L":"+std::to_wstring(serial);
        if (SUCCEEDED(t.web->PostWebMessageAsString(command.c_str()))) {
            m.progress = seekValue;
            m.seekRevision = serial;
            m.seekUntil = GetTickCount64()+2000;
        }
    }
    invalidatePlayer();
}

void Window::mediaVolumeAt(int x) {
    if (player<0) return;
    auto& t = *tabs[player];
    auto* track = control(pressed);
    if (!t.web || !track || pressed.index!=int(t.view)) return;
    int value = std::clamp(int(std::lround((x/playerScale()-track->box.X)*100/track->box.Width)),0,100);
    setVolume(t,value);
}

float Window::treeInset(int index) const {
    if (!treeVisible()) return 0;
    float space = std::max(0.f,sidebar-paneOffset-157);
    return (16+std::min(space,14.f*tabs[index]->branch.depth))*openness;
}

void Window::recalculate() {
    controls.clear();
    wallpaper.update(window,options.wallpaper,!minimized && panel==none && current().page.url.empty(),animations);
    if (hub.waitAt && (panel==addons ? !hub.firstLoad && !hub.loading : !hub.reading.valid() && !hub.writing.valid())) {
        hub.skeleton = progressSince(hub.waitAt+115,145);
        hub.revealAt = animations ? GetTickCount64() : 0;
        hub.waitAt = 0;
    }
    auto addControl = [this](Action a, RectF b, std::wstring text = {}, int i = -1) {
        controls.push_back({{a,i},b,std::move(text)});
    };
    if (!slideDuration && pressed.action!=sidebarGrip) {
        openness = prefs.compact ? 0.f : 1.f;
        paneVisible = options[pref::hideSidebar] ? 0.f : 1.f;
    }
    float paneWidth = std::round(std::lerp(54.f,expandedWidth(width,options.sidebarWidth),openness));
    page = pageBounds(width,height,std::round(paneWidth*paneVisible),prefs.bookmarkBar,full);
    sidebar = page.X;
    paneOffset = sidebar-paneWidth;
    tabOrder.clear();
    if (rows.branch>=0 && (!treeVisible() || !hasChildren(rows.branch) || tabs[rows.branch].get()!=rows.anchor)) {
        KillTimer(window,rowsTimer);
        rows = {};
    }
    foldedActive = -1;
    int hidden = -1;
    for (int i=0; i<int(tabs.size()); ++i) {
        bool entering = std::exchange(tabs[i]->entering,false);
        if (hidden>=0 && tabs[i]->branch.depth>tabs[hidden]->branch.depth) {
            if (i==prefs.active) foldedActive = hidden;
            continue;
        }
        hidden = treeVisible() && tabs[i]->branch.folded && rows.branch!=i ? i : -1;
        if (entering && treeVisible() && rows.branch<0) animateTabs(i+1,int(tabs.size()),-10,i);
        if (tabs[i]->pinUrl.empty()) tabOrder.push_back(i);
    }
    if (treeVisible()) {
        tabRails.resize(tabs.size());
        unsigned rails = 0;
        for (auto it=tabOrder.rbegin(); it!=tabOrder.rend(); ++it) {
            int depth = std::min(tabs[*it]->branch.depth,21);
            rails &= (1u<<depth)-1;
            tabRails[*it] = rails;
            if (depth) rails |= 1u<<(depth-1);
        }
    }
    layoutPlayer();
    if (inSettings()) return settingsControls();
    if (!full) {
        bool hidden = options[pref::hideSidebar];
        addControl(collapse,{10,4,30,30},hidden ? L"Afficher le volet   Ctrl+B" :
                   prefs.compact ? L"Déplier le volet   Ctrl+B" : L"Réduire le volet   Ctrl+B");
        addControl(togglePane,{42,4,30,30},hidden ? L"Afficher le volet" : L"Masquer le volet");
        float navigation = std::max(80.f,sidebar);
        addControl(back,{navigation,4,28,30},L"Précédent   Alt+←");
        addControl(forward,{navigation+30,4,28,30},L"Suivant   Alt+→");
        addControl(reload,{navigation+60,4,28,30},current().loading ? L"Arrêter" : L"Actualiser   F5");
        float right = width-138;
        addControl(minimize,{right,0,46,38},L"Réduire");
        addControl(maximize,{right+46,0,46,38},IsZoomed(window) ? L"Restaurer" : L"Agrandir");
        addControl(exit,{right+92,0,46,38},L"Fermer   Alt+F4");
        addControl(menu,{right-34,4,30,30},L"Menu");
        addControl(addons,{right-66,4,30,30},L"Extensions",-2);
        right -= 66;
        if (!available.file.empty()) {
            right -= 32;
            addControl(installUpdate,{right,4,30,30},updateStatus);
        }
        float left = navigation+98;
        int room = int((right-left-218)/32);
        auto first = controls.size();
        for (int i=0; i<int(shortcuts.size()) && room>0; ++i) {
            if (hiddenExtensions.contains(shortcuts[i].id)) continue;
            addControl(extensionButton,{float(controls.size()-first)*32,4,30,30},
                       shortcuts[i].name+L"\nOuvrir · Clic droit pour gérer",i);
            right -= 32;
            --room;
        }
        for (size_t i=first;i<controls.size();++i) controls[i].box.X += right;
        right -= 32;
        addControl(downloads,{right,4,30,30},L"Téléchargements   Ctrl+J");
        right -= 10;
        float span = std::min(std::round(width*.583f),right-left);
        float start = std::clamp(std::round((width-span)/2),left,std::max(left,right-span));
        urlBox = {start,4,span,30};
        addControl(location,urlBox,L"Adresse   Ctrl+L");
        if (current().translatable() && panel==none) {
            auto& state = current().translation;
            addControl(translatePage,{urlBox.GetRight()-30,5,28,28},
                       state.failed ? L"Traduction indisponible · Réessayer" :
                       state.started ? L"Traduction en cours…" : state.id.empty() ? L"Traduire la page" : L"Page traduite · Voir l’original");
        }
        if (isWebUrl(current().page.url))
            addControl(bookmark,{urlBox.GetRight()-(panel==none ? 58 : 30),5,28,28},
                       pinIndex(current().page.url)<0 ? L"Épingler à gauche   Ctrl+D" : L"Retirer des raccourcis   Ctrl+D");

        if (prefs.bookmarkBar && editing==folderField) {
            addControl(folderField,{sidebar+5,40,std::min(330.f,width-sidebar-12),26});
        } else if (prefs.bookmarkBar) {
            float x = sidebar+5;
            if (options[pref::showImport]) {
                addControl(importer,{x,40,151,26},L"Importer depuis un autre navigateur   Ctrl+Maj+I",-2);
                x += 153;
            }
            int visible = 0;
            while (visible<int(folders.size())) {
                auto& folder = folders[visible];
                float margin = visible+1<int(folders.size()) ? 40 : 12;
                if (x + folder.width > width-margin) break;
                addControl(barFolder,{x,40,folder.width,26},folder.name,visible++);
                x += folder.width+2;
            }
            if (visible<int(folders.size()))
                addControl(barMore,{x,40,26,26},L"Autres dossiers",visible);
            else for (int i=0; i<int(links.size()); ++i) {
                auto& link = links[i];
                if (x + link.width > width-12) break;
                addControl(barEntry,{x,40,link.width,26},link.label+L"\n"+link.page.url,i);
                x += link.width+2;
            }
        }
    }
    if (sidebar>0) {
        auto firstControl = controls.size();
        int countPins = int(prefs.pins.size());
        int smallRows = std::min(countPins,std::max(1,int((tabBottom-pinsY-156)/40)));
        int wideRows = std::min((countPins+2)/3,std::max(1,int((tabBottom-pinsY-156)/54)));
        pinRows = prefs.compact ? smallRows : wideRows;
        pinTop = std::clamp(pinTop,0,(prefs.compact ? countPins : (countPins+2)/3)-pinRows);
        float tile = (expandedWidth(width,options.sidebarWidth)-32)/3;
        splitY = pinsY+std::lerp(smallRows*40.f,wideRows*54.f,openness);
        for (int j=0; j<pinRows*(prefs.compact ? 1 : 3); ++j) {
            int i = pinTop*(prefs.compact ? 1 : 3)+j;
            if (i>=countPins) break;
            float y = pinsY+std::lerp(40.f*j,54.f*(j/3),openness);
            float h = std::lerp(32.f,46.f,openness);
            if (y+h>splitY) continue;
            int linked = pinnedTab(prefs.pins[i].url);
            auto& site = linked<0 ? prefs.pins[i] : tabs[linked]->page;
            addControl(pin,{8+(tile+8)*(j%3)*openness,y,std::lerp(38.f,tile,openness),h},
                       title(site)+L"\n"+hostName(site.url),i);
            if (treeVisible() && hasChildren(linked) && openness>.8f)
                addControl(fold,{controls.back().box.GetRight()-18,y+1,17,17},
                           tabs[linked]->branch.folded ? L"Déplier la branche" : L"Replier la branche",linked);
        }
        float newY = splitY+std::lerp(4.f,34.f,openness);
        addControl(add,{8,newY,paneWidth-16,32},L"Nouvel onglet   Ctrl+T");
        tabsY = newY+tabHeight;
        tabRows = std::max(1,int((tabBottom-tabsY-9)/tabHeight));
        tabTop = std::clamp(tabTop,0,std::max(0,int(tabOrder.size())-tabRows));
        int after = 0, extra = 0;
        if (rows.branch>=0) {
            auto first = std::upper_bound(tabOrder.begin(),tabOrder.end(),rows.branch);
            auto last = std::lower_bound(first,tabOrder.end(),branchEnd(rows.branch));
            int begin = std::max(tabTop,int(first-tabOrder.begin()));
            after = int(last-tabOrder.begin());
            extra = std::max(0,after-begin);
            rows.clipY = tabsY+tabHeight*(begin-tabTop);
            rows.offset = tabHeight*std::clamp(tabTop+tabRows-begin,0,extra);
        }
        for (int row=tabTop; row<std::min(int(tabOrder.size()),tabTop+tabRows+extra); ++row) {
            if (row>=tabTop+tabRows && row<after) continue;
            int i = tabOrder[row];
            float y = tabsY+tabHeight*(row-tabTop);
            if (extra && row>=after) y -= extra*tabHeight-rows.offset;
            auto& t = *tabs[i];
            if (tabs.size()==1 && t.page.url.empty()) break;
            auto tipText = title(t.page);
            if (!t.pdf.empty()) tipText += L"\n"+t.pdf.wstring();
            else if (!t.page.url.empty()) tipText += L"\n" + hostName(t.page.url);
            if (!t.page.url.empty() && !t.live()) tipText += L"  ·  Déchargé";
            else if (t.sleeping) tipText += L"  ·  En veille";
            else if (t.protectedPage()) tipText += L"  ·  Gardé en mémoire";
            addControl(tab,{8,y,paneWidth-16,32},tipText,i);
            if (treeVisible() && hasChildren(i) && openness>.5f)
                addControl(fold,{6+treeInset(i)-12,y+4,22,24},
                           t.branch.folded ? L"Déplier la branche" : L"Replier la branche",i);
            if (openness>.5f)
                addControl(closeTab,{paneWidth-37,y+4,24,24},L"Fermer l’onglet   Ctrl+W",i);
        }
        if (paneWidth>=182) {
            addControl(favorites,{7,height-35,28,28},L"Favoris   Ctrl+Maj+O",-2);
            addControl(history,{39,height-35,28,28},L"Historique   Ctrl+H",-2);
            float extra = prefs.showMemory ? std::min(67.f,paneWidth-136) : 0;
            addControl(memory,{paneWidth-68-extra,height-35,28+extra,28},L"Économie de mémoire");
        }
        addControl(glass,{paneWidth-37-4*(1-openness),height-35,28,28},L"Paramètres d’apparence");
        if (paneOffset) {
            for (size_t i=firstControl;i<controls.size();++i) controls[i].box.X += paneOffset;
        } else addControl(sidebarGrip,{sidebar-8,page.Y,8,page.Height},L"Glisser pour régler la largeur · Double-clic pour réinitialiser");
    }
    if (panel!=none) return hubControls();
    float sw = std::min(490.f, page.Width-66);
    searchBox = {page.X + (page.Width-sw)/2,page.Y + page.Height*.388f,sw,54};
    if (current().page.url.empty()) {
        addControl(customize,{page.GetRight()-54,page.GetBottom()-54,36,36},L"Personnaliser l’accueil");
        if (prefs.landscape) {
            addControl(search, searchBox);
            addControl(go, {searchBox.GetRight()-47,searchBox.Y+7,40,40}, L"Rechercher");
        }
    } else if (current().failed || current().slow) {
        addControl(retry, {page.X+page.Width/2-70,page.Y+page.Height/2+30,140,38}, L"Réessayer");
    }
}

void Window::layout() {
    KillTimer(window,slideTimer);
    slideDuration = 0;
    if (!ready || IsIconic(window)) return;
    RECT area{};
    GetClientRect(window, &area);
    if (area.right<=0 || area.bottom<=0) return;
    float factor = layoutScale(window,prefs.density,area.right,area.bottom);
    if (factor!=scale || !editFont) resetFont(factor);
    width = area.right / scale;
    height = area.bottom / scale;
    fitSidebar();
    placeContent();
    InvalidateRect(window,nullptr,FALSE);
}

void Window::fitSidebar() {
    recalculate();
    int top = tabTop, pins = pinTop;
    ensureVisible();
    if (top!=tabTop || pins!=pinTop) recalculate();
}

void Window::sizeViewport(int w, int h) {
    if (!ready || w<=0 || h<=0) return;
    float dpi = layoutScale(window,prefs.density,w,h);
    float left = options[pref::hideSidebar] ? 0.f : prefs.compact ? 54.f : expandedWidth(w/dpi,options.sidebarWidth);
    auto area = pixels(pageBounds(w/dpi,h/dpi,left,prefs.bookmarkBar,full),dpi);
    resize({0,0,area.right-area.left,area.bottom-area.top});
}

void Window::previewSnap(POINT cursor) {
    MONITORINFO info{sizeof(info),{},{},0};
    if (GetMonitorInfo(MonitorFromPoint(cursor,MONITOR_DEFAULTTONULL),&info)) {
        const auto& screen = info.rcMonitor;
        int corner = GetSystemMetricsForDpi(SM_CXSIZE,GetDpiForWindow(window));
        if (cursor.y==screen.top && cursor.x>=screen.left+corner && cursor.x<screen.right-corner) {
            BOOL enabled = FALSE, dock = FALSE;
            SystemParametersInfo(SPI_GETWINARRANGING,0,&enabled,0);
            SystemParametersInfo(SPI_GETDOCKMOVING,0,&dock,0);
            if (enabled && dock) {
                snapPreview = true;
                return sizeViewport(info.rcWork.right-info.rcWork.left,info.rcWork.bottom-info.rcWork.top);
            }
        }
    }
    if (snapPreview) placeContent();
}

void Window::placeContent(bool sliding) {
    snapPreview = false;
    auto rect = pixels(page,scale);
    int w = rect.right-rect.left, h = rect.bottom-rect.top;
    resize({0,0,w,h});
    SetWindowPos(content,nullptr,rect.left,rect.top,w,h,SWP_NOACTIVATE | SWP_NOZORDER | (sliding ? 0 : SWP_NOCOPYBITS));
    int radius = std::lround(scale*2*pageRadius);
    HRGN clip = full ? nullptr : CreateRoundRectRgn(0,0,w+1,h+1,radius,radius);
    if (!SetWindowRgn(content,clip,!sliding) && clip) DeleteObject(clip);
    if (pageFade.layer) positionPageFade();
    if (flyout && !flyout->settings) positionExtension();
    positionField();
}

void Window::resizeGrip(int position, bool immediate) {
    auto now = std::chrono::steady_clock::now();
    if (!immediate && now-gripFrame < std::chrono::milliseconds(8)) {
        gripPosition = position;
        if (!gripPending) gripPending = SetTimer(window,gripTimer,10,nullptr)!=0;
        if (gripPending) return;
    }
    if (gripPending) KillTimer(window,gripTimer);
    gripPending = false;
    gripFrame = now;
    if (pressed.action==sidebarGrip) dragSidebar(position);
    if (pressed.action==mediaGrip) dragPlayer(position);
}

void Window::dragSidebar(int x) {
    int desired = std::lround((x-pressPoint.x)/scale+gripStart);
    bool compact = desired<120;
    int size = compact ? options.sidebarWidth : int(expandedWidth(width,desired));
    float expanded = expandedWidth(width,size);
    float next = std::clamp(float(desired),54.f,expanded);
    if (next==sidebar) return;
    openness = (next-54)/(expanded-54);
    if (prefs.compact!=compact) {
        pinTop = compact ? pinTop*3 : pinTop/3;
        prefs.compact = compact;
    }
    options.sidebarWidth = size;
    layoutSidebar();
}

void Window::toggleSidebar() {
    if (options[pref::hideSidebar]) return togglePaneVisibility();
    cancelDrag();
    stopTabMotion();
    int firstPin = pinTop*(prefs.compact ? 1 : 3);
    prefs.compact = !prefs.compact;
    pinTop = firstPin/(prefs.compact ? 1 : 3);
    settleSidebar();
    changed();
}

void Window::togglePaneVisibility() {
    cancelDrag();
    stopTabMotion();
    options[pref::hideSidebar] = !options[pref::hideSidebar];
    settleSidebar();
    saveOptions();
}

void Window::settleSidebar() {
    slideFrom = openness;
    visibleFrom = paneVisible;
    slideStart = GetTickCount64();
    float distance = std::abs(slideFrom-(prefs.compact ? 0.f : 1.f));
    distance = std::max(distance,std::abs(visibleFrom-(options[pref::hideSidebar] ? 0.f : 1.f)));
    slideDuration = UINT(std::lround(170*distance));
    if (animations && !minimized && !full && slideDuration>16 && SetTimer(window,slideTimer,15,nullptr)) {
        animateSidebar();
    } else layout();
}

void Window::animateSidebar() {
    if (!slideDuration) return;
    float t = float(GetTickCount64()-slideStart)/slideDuration;
    if (t>=1 || !animations || minimized || full) return layout();
    t = t*t*(3-2*t);
    openness = std::lerp(slideFrom,prefs.compact ? 0.f : 1.f,t);
    paneVisible = std::lerp(visibleFrom,options[pref::hideSidebar] ? 0.f : 1.f,t);
    layoutSidebar();
}

void Window::layoutSidebar() {
    float previous = sidebar;
    fitSidebar();
    if (previous!=sidebar) placeContent(true);
    if (panel!=none || !current().pageReady) InvalidateRect(window,nullptr,FALSE);
    else {
        invalidate({0,0,std::max(previous,sidebar)+6,height});
        invalidate({0,0,width,page.Y});
    }
}

void Window::invalidate(RectF box) {
    auto rect = pixels(box, scale);
    InflateRect(&rect, 2, 2);
    InvalidateRect(window, &rect, FALSE);
}

void Window::positionPageFade() {
    auto area = pixels(page,scale);
    int w = area.right-area.left, h = area.bottom-area.top;
    int radius = std::lround(2*pageRadius*scale);
    auto clip = CreateRoundRectRgn(0,0,w+1,h+1,radius,radius);
    if (clip && !SetWindowRgn(pageFade.layer,clip,FALSE)) DeleteObject(clip);
    SetWindowPos(pageFade.layer,HWND_TOP,area.left,area.top,w,h,SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (pageFade.frame) RedrawWindow(pageFade.layer,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
}

bool Window::animatePage(int from, int to, int duration) {
    if (splitVisible()) return false;
    if (!animations || full || panel!=none || minimized || !IsWindowVisible(window)) return false;
    auto& fade = pageFade;
    bool created = !fade.layer;
    if (created) {
        fade.layer = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE,L"STATIC",L"",
            WS_CHILD | SS_NOTIFY,0,0,0,0,window,nullptr,GetModuleHandle(nullptr),nullptr);
        if (!fade.layer) return false;
        if (!SetWindowSubclass(fade.layer,contentProc,1,DWORD_PTR(this))) {
            stopPageFade();
            return false;
        }
    }
    auto style = WS_EX_LAYERED | WS_EX_NOACTIVATE;
    if (!to && from<128) style |= WS_EX_TRANSPARENT;
    SetWindowLongPtr(fade.layer,GWL_EXSTYLE,style);
    fade.from = fade.opacity = from;
    fade.to = to;
    fade.duration = duration;
    fade.start = GetTickCount64();
    if (!SetLayeredWindowAttributes(fade.layer,0,BYTE(from),LWA_ALPHA) || !SetTimer(window,pageTimer,15,nullptr)) {
        stopPageFade();
        return false;
    }
    if (created) {
        positionPageFade();
        UpdateWindow(fade.layer);
    }
    return true;
}

bool Window::fadeOutPage(bool switching) {
    if (splitVisible()) return false;
    auto& fade = pageFade;
    auto& tab = current();
    if (switching && tab.page.url.empty() && animations && !full && panel==none && !minimized && IsWindowVisible(window)) {
        auto rect = pixels(page,scale);
        auto image = std::make_shared<Bitmap>(rect.right-rect.left,rect.bottom-rect.top,PixelFormat32bppPARGB);
        if (image->GetLastStatus()!=Ok) return false;
        {
            Graphics g(image.get());
            g.Clear(Color(0xff252525));
            g.TranslateTransform(-float(rect.left),-float(rect.top));
            g.ScaleTransform(scale,scale);
            draw(g);
        }
        fade.pending.Reset();
        fade.frame = std::move(image);
        if (!animatePage(255,255,240)) return false;
        RedrawWindow(fade.layer,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
        return true;
    }
    if (!tab.web || !animatePage(fade.opacity,255,switching ? 240 : 900)) return false;
    fade.pending.Reset();
    if (fade.opacity==255) return true;
    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&stream))) return true;
    fade.pending = stream;
    auto hr = tab.web->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG,stream.Get(),
        HANDLER(ICoreWebView2CapturePreviewCompletedHandler,[this,stream,life=std::weak_ptr(lifetime)](HRESULT hr) {
            if (life.expired() || pageFade.pending.Get()!=stream.Get()) return;
            pageFade.pending.Reset();
            if (SUCCEEDED(hr)) holdPageFrame(stream.Get());
        }));
    if (FAILED(hr)) fade.pending.Reset();
    return true;
}

void Window::fadeInPage(bool entering) {
    if (outgoing || current().awaitingPaint || (!entering && !pageFade.to)) return;
    if (waitingForPage()) return;
    pageFade.pending.Reset();
    int opacity = entering && !pageFade.layer ? 255 : pageFade.opacity;
    if (!opacity || !animatePage(opacity,0,155)) return stopPageFade();
    auto& t = current();
    if (t.pageReady && t.web) {
        pageFade.start = 0;
        t.frameUntil = GetTickCount64()+1250;
        auto script = LR"JS((()=>{
            const ready = () => requestAnimationFrame(()=>requestAnimationFrame(()=>
                window.chrome.webview.postMessage('frame:)JS"+std::to_wstring(t.frameUntil)+LR"JS(')));
            if (performance.getEntriesByName('first-contentful-paint').length) return ready();
            const paint = new PerformanceObserver(entries=>{
                if (!entries.getEntriesByName('first-contentful-paint').length) return;
                paint.disconnect();
                ready();
            });
            paint.observe({type:'paint',buffered:true});
            setTimeout(()=>paint.disconnect(),1250);
        })())JS";
        if (FAILED(t.web->ExecuteScript(script.c_str(),nullptr))) t.frameUntil = 0;
    }
}

bool Window::waitingForPage() {
    auto& t = current();
    return pageFade.to && t.openingAt && !t.pageReady && !t.failed && !t.slow &&
           GetTickCount64()-t.openingAt<12000;
}

void Window::advancePageFade() {
    auto& fade = pageFade;
    if (!fade.layer) return;
    auto now = GetTickCount64();
    if (fade.to) {
        if (now-fade.start<UINT(fade.duration) && (fade.pending || current().awaitingPaint)) return;
        if (waitingForPage() && (!outgoing || !fade.frame || fade.opacity<255)) return;
        if (outgoing) return finishPageSwitch();
        current().awaitingPaint = false;
        return fadeInPage(false);
    }
    if (!fade.start || current().frameUntil) {
        if (now<current().frameUntil) return;
        current().frameUntil = 0;
        fade.start = now;
    }
    auto elapsed = now-fade.start;
    float t = std::min(1.f,float(elapsed)/fade.duration);
    float eased = t*t*(3-2*t);
    int alpha = std::lround(std::lerp(float(fade.from),float(fade.to),eased));
    if (alpha!=fade.opacity) {
        if (alpha<128 && fade.opacity>=128)
            SetWindowLongPtr(fade.layer,GWL_EXSTYLE,WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT);
        if (!SetLayeredWindowAttributes(fade.layer,0,BYTE(alpha),LWA_ALPHA)) return stopPageFade();
        fade.opacity = alpha;
    }
    if (t>=1) stopPageFade();
}

void Window::stopPageFade() {
    if (pageFade.layer) {
        if (ready) {
            current().awaitingPaint = false;
            current().frameUntil = 0;
        }
        KillTimer(window,pageTimer);
        DestroyWindow(pageFade.layer);
        pageFade = {};
    }
    finishPageSwitch();
}

void Window::redraw(bool pageChanged) {
    if (!ready) return;
    auto old = urlBox;
    recalculate();
    if (tooltip.hwnd || tipDue) {
        auto* hovered = control(hot);
        if (!hovered || hovered->tip!=tip) hideTooltip();
    }
    if (editing==folderField || (editing==location && !urlBox.Equals(old))) positionField();
    if (panel!=none || full || minimized || splitVisible()) stopPageFade();
    bool coveredPage = waitingForPage() && pageFade.frame && pageFade.opacity==255 && current().controller;
    bool visible = panel == none && (splitVisible() || current().pageReady || outgoing || coveredPage);
    bool switching = visible != bool(GetWindowLongPtr(content, GWL_STYLE) & WS_VISIBLE);
    if (switching && !visible) ShowWindow(content,SW_HIDE);
    if (panel==none && visible && !splitVisible()) fadeInPage(switching);
    if (switching && visible)
        SetWindowPos(content,pageFade.layer,0,0,0,0,SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE);
    if (pageChanged || switching || panel!=none) InvalidateRect(window, nullptr, FALSE);
    else {
        invalidate({0,0,sidebar,height});
        invalidate({sidebar,0,width-sidebar,page.Y});
    }
    if (switching && !visible && !minimized) UpdateWindow(window);
    if (panel==none && !visible && pageFade.layer) fadeInPage(false);
}

void Window::notify(const std::wstring& text) {
    message = text;
    SetTimer(window, dismiss, 2500, nullptr);
    redraw();
}

void Window::selected() {
    closeToolbarMenu();
    if (dragging) cancelDrag();
    bool entering = !control({tab,prefs.active});
    closeExtension();
    if (panel!=none) showHub(none);
    hideField();
    recalculate();
    ensureVisible();
    setHot({});
    if (entering && rows.entering!=prefs.active && control({tab,prefs.active})) animateTabs(0,0,0,prefs.active);
    if (IsWindowVisible(window)) focusPage();
}

void Window::ensureVisible() {
    if (!sidebar || full || inSettings()) return;
    if (!current().pinUrl.empty()) {
        int row = pinIndex(current().pinUrl)/(prefs.compact ? 1 : 3);
        pinTop = std::clamp(pinTop,std::max(0,row-pinRows+1),row);
    } else {
        int visible = foldedActive<0 ? prefs.active : foldedActive;
        int row = int(std::lower_bound(tabOrder.begin(),tabOrder.end(),visible)-tabOrder.begin());
        tabTop = std::clamp(tabTop,std::max(0,row-tabRows+1),row);
    }
}

void Window::positionField() {
    if (editing == none) return;
    auto b = editing == filter ? hub.search : editing == search ? searchBox : urlBox;
    if (editing==homeField) {
        auto* row = control({preference,pref::home});
        if (!row || row->box.Y<pane.list.Y || row->box.GetBottom()>pane.list.GetBottom()) return hideField();
        b = row->box;
    }
    if (editing==folderField) {
        auto* field = control({folderField});
        if (!field) return hideField();
        b = field->box;
        b.X += 28;
        b.Width -= 36;
    } else {
        b.X += editing == search ? 48 : editing == filter ? 36 : 32;
        b.Width -= editing == search ? 103 : editing == filter ? 48 : current().page.url.empty() ? 42 : 65;
        if (editing==location && control({translatePage}) && control({bookmark})) b.Width -= 28;
    }
    b.Y += (b.Height-19) / 2;
    b.Height = 19;
    RECT r = pixels(b, scale);
    SetWindowPos(edit, HWND_TOP, r.left, r.top, std::max(12L,r.right-r.left), r.bottom-r.top, SWP_NOACTIVATE);
    positionSuggestions();
}

void Window::focusField(Action field) {
    if (field==search && (!prefs.landscape || !current().page.url.empty())) field = location;
    if (full && field == location) setFull(false);
    if (panel != none && field != filter && field!=homeField) showHub(none);
    if (editing != field) {
        closeSuggestions();
        editing = field;
        if (field==folderField) recalculate();
        positionField();
        if (editing==none) return;
        SendMessage(edit,EM_SETLIMITTEXT,field==folderField ? 512 : 16384,0);
        SetWindowText(edit, field==folderField ? (editingFolder.empty() ? L"Nouveau dossier" : editingFolder.c_str()) :
                      field == homeField ? options.homepage.c_str() :
                      field == filter ? hub.query.c_str() : field == search ? L"" : current().page.url.c_str());
        ShowWindow(edit, SW_SHOWNA);
    }
    SetFocus(edit);
    SendMessage(edit, EM_SETSEL, 0, -1);
    if (field==location) suggest(true);
    if (field==homeField || field==folderField) redraw(true);
    else invalidate(field == filter ? hub.search : field == search ? searchBox : urlBox);
}

void Window::hideField() {
    if (editing == none) return;
    auto old = editing;
    editing = none;
    closeSuggestions();
    if (GetFocus()==edit) SetFocus(window);
    ShowWindow(edit, SW_HIDE);
    if (old==folderField) redraw();
    else if (old==homeField) invalidate(pane.view);
    else invalidate(old == filter ? hub.search : old == search ? searchBox : urlBox);
}

void Window::submit() {
    if (editing==filter) {
        if (inSettings()) {
            hideField();
            settingsKey(VK_TAB,false);
            return;
        }
        if (!hub.entries.empty()) hubAction({openEntry,0});
        return;
    }
    std::wstring input(GetWindowTextLength(edit)+1, L'\0');
    input.resize(GetWindowText(edit, input.data(), int(input.size())));
    if (editing==folderField) {
        auto start = input.find_first_not_of(L" \t\r\n");
        if (start==input.npos) return notify(L"Choisis un nom de dossier");
        input = input.substr(start,input.find_last_not_of(L" \t\r\n")-start+1);
        if (!library.saveFolder(input,editingFolder)) {
            SendMessage(edit,EM_SETSEL,0,-1);
            return notify(L"Impossible d’enregistrer ce dossier · Essaie un autre nom");
        }
        hideField();
        return refreshBookmarks();
    }
    if (editing==homeField) {
        if (!isWebUrl(input) && !input.empty() && isWebUrl(L"https://"+input)) input = L"https://"+input;
        if (!input.empty() && !isWebUrl(input)) return notify(L"Saisis une adresse HTTP ou HTTPS valide");
        if (isSensitiveUrl(input)) return notify(L"Choisis une adresse sans code de connexion ni signature");
        options.homepage = input;
        hideField();
        return saveOptions();
    }
    auto url = brume::address(input,options[pref::engine]);
    if (url.empty()) {
        notify(L"Adresse non valide");
        SetFocus(edit);
        return;
    }
    hideField();
    SetFocus(window);
    visit(url);
}

void Window::stopTabMotion() {
    if (!rows.start) return;
    KillTimer(window,rowsTimer);
    bool folding = rows.branch>=0;
    rows = {};
    if (folding) recalculate();
    invalidate({0,0,sidebar,height});
}

void Window::foldBranch(int index) {
    if (!treeVisible() || !hasChildren(index)) return;
    auto& t = *tabs[index];
    bool reverse = rows.anchor==&t;
    float progress = reverse ? 1-rows.progress : 0;
    if (!reverse) stopTabMotion();
    t.branch.folded = !t.branch.folded;
    if (animations && !minimized && !slideDuration && SetTimer(window,rowsTimer,15,nullptr)) {
        rows.branch = index;
        rows.anchor = &t;
        rows.progress = progress;
        rows.start = GetTickCount64()-ULONGLONG(145*(1-std::cbrt(1-progress)));
    } else stopTabMotion();
    setHot({});
    changed();
}

void Window::animateTabs(int begin,int end,float offset,int entering) {
    stopTabMotion();
    if (!animations || minimized || full || !ready || slideDuration || dragging) return;
    if (SetTimer(window,rowsTimer,15,nullptr))
        rows = {begin,end,entering,offset,0,GetTickCount64()};
}

RectF Window::tabBounds(const Control& control) const {
    auto r = control.box;
    int index = control.target.index;
    if (rows.branch>=0 && index>rows.branch) {
        float amount = rows.anchor->branch.folded ? rows.progress : 1-rows.progress;
        r.Y -= std::round(rows.offset*amount*scale)/scale;
    } else if (rows.start && rows.branch<0) {
        float remaining = 1-rows.progress;
        if (index>=rows.begin && index<rows.end) r.Y += std::round(rows.offset*remaining*scale)/scale;
        if (index==rows.entering && control.target.action==tab) {
            float inset = std::round(7*remaining*scale)/scale;
            r.X += inset;
            r.Width -= inset;
        }
    }
    return r;
}

Target Window::hit(POINT point) const {
    for (auto it = controls.rbegin(); it != controls.rend(); ++it) {
        auto action = it->target.action;
        bool row = action==tab || action==closeTab || (action==fold && it->box.Y>=tabsY);
        auto r = row ? tabBounds(*it) : it->box;
        if (row && rows.branch>=0 && it->target.index>rows.branch && point.y/scale<rows.clipY) continue;
        if (action==preference && !pane.list.Contains(point.x/scale,point.y/scale)) continue;
        if (row && r.GetBottom()>tabBottom) continue;
        if (r.Contains(point.x / scale, point.y / scale)) return it->target;
    }
    return {};
}

Control* Window::control(Target target) {
    if (floating.active() && target.action>=mediaGrip && target.action<=mediaQueue) {
        for (auto& c : floating.controls) if (c.target==target) return &c;
        return nullptr;
    }
    for (auto& c : controls) if (c.target == target) return &c;
    return nullptr;
}

void Window::invalidateTarget(Target target) {
    if (target.action==closeTab) target.action = tab;
    if (auto* c = control(target)) {
        if (panel==addons)
            for (auto& card : hub.cards) if (card.box.IntersectsWith(c->box)) return invalidate(card.box);
        invalidate(c->box);
    }
}

void Window::hideTooltip() {
    if (tipDue || tooltip.hwnd) {
        KillTimer(window,tipTimer);
        tipDue = 0;
        tooltip.close();
    }
    if (nativeTips && tips) SendMessage(tips,TTM_POP,0,0);
}

void Window::revealTooltip() {
    if (!tooltip.hwnd) return;
    auto elapsed = GetTickCount64()-tooltip.start;
    if (elapsed>=8000) return hideTooltip();
    float t = animations ? std::min(1.f,elapsed/90.f) : 1;
    float remaining = (1-t)*(1-t);
    auto pt = tipPosition;
    pt.y += std::lround(2*scale*remaining);
    tooltip.present(pt,BYTE(255-110*remaining));
    if (t>=1) SetTimer(window,tipTimer,8000-UINT(elapsed),nullptr);
}

void Window::setHot(Target target) {
    if (target == hot) return;
    bool reshow = tooltip.hwnd!=nullptr;
    hideTooltip();
    auto animate = [](Target t) {
        return t.action==pin || t.action==tab || t.action==fold || t.action==add || t.action==barEntry ||
               t.action==barFolder || t.action==barMore ||
               t.action==extensionButton || t.index==-2 || t.action==collapse || t.action==togglePane || t.action==menu ||
               t.action==glass || t.action==memory || t.action==customize || t.action==back || t.action==forward ||
               t.action==reload || t.action==bookmark || t.action==downloads || t.action==installUpdate ||
               t.action==section || t.action==preference || t.action==chooseEngine || t.action==mediaSeek;
    };
    invalidateTarget(fading);
    invalidateTarget(hot);
    float current = std::lerp(hoverFrom,1.f,hoverProgress);
    hoverFrom = target==fading ? fadeFrom*(1-hoverProgress) : 0;
    fadeFrom = current;
    fading = animations && !dragging && animate(hot) ? hot : Target{};
    hot = target;
    invalidateTarget(hot);
    if (animations && (animate(hot) || fading.action!=none) && SetTimer(window,hoverTimer,16,nullptr)) {
        hoverProgress = 0;
        hoverStart = GetTickCount64();
    } else {
        hoverProgress = 1;
        KillTimer(window,hoverTimer);
    }
    auto* c = control(hot);
    tip = c ? c->tip : L"";
    if (!nativeTips) {
        if (!tip.empty() && !dragging && pressed.action==none && !slideDuration) {
            UINT delay = reshow ? 160 : 460;
            if (SetTimer(window,tipTimer,delay,nullptr)) tipDue = GetTickCount64()+delay;
        }
        return;
    }
    TOOLINFO tool{};
    tool.cbSize = sizeof(tool);
    tool.hwnd = window;
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.uId = reinterpret_cast<UINT_PTR>(window);
    tool.lpszText = tip.data();
    SendMessage(tips, TTM_UPDATETIPTEXT, 0, LPARAM(&tool));
}

void Window::scroll(int delta, float y) {
    stopTabMotion();
    if (y < splitY) pinTop -= delta;
    else tabTop -= delta;
    redraw();
}
void Window::setFull(bool show) {
    if (show == full) return;
    hideField();
    full = show;
    stopPageFade();
    if (show) {
        GetWindowPlacement(window, &placement);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        GetMonitorInfo(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info);
        auto r = info.rcMonitor;
        SetWindowLongPtr(window, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowPos(window, HWND_TOP, r.left, r.top, r.right-r.left, r.bottom-r.top, SWP_FRAMECHANGED);
    } else {
        SetWindowLongPtr(window, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowPlacement(window, &placement);
        SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
    }
    layout();
}

void Window::webFullscreen(bool show) {
    soloPane(show);
    if (show && !full) {
        siteFull = true;
        setFull(true);
    } else if (!show && siteFull) {
        siteFull = false;
        setFull(false);
    }
}

void Window::confirmDrop(Target target, LPCWSTR text) {
    if (!animations || !control(target) || !SetTimer(window,landingTimer,16,nullptr))
        return notify(text);
    KillTimer(window,dismiss);
    message.clear();
    landed = target;
    landedAt = GetTickCount64();
}

void Window::addFavorite(const Page& page, const Icon& icon, int folder) {
    if (isSensitiveUrl(page.url)) return notify(L"Ce lien temporaire ne peut pas être enregistré");
    if (folder>=int(folders.size())) return;
    if (!library.addToBar(page,folder<0 ? L"" : folders[folder].name)) return notify(L"Impossible d’enregistrer le favori");
    if (icon) rememberIcon(page.url,icon);
    refreshBookmarks();
    if (folder<0) confirmDrop({barEntry,0},L"Ajouté aux favoris");
    else confirmDrop({barFolder,folder},L"Ajouté au dossier");
}

void Window::putPin(Page page, const Icon& icon, int position) {
    if (!isWebUrl(page.url)) return;
    if (isSensitiveUrl(page.url)) return notify(L"Ce lien temporaire ne peut pas être épinglé");
    int previous = pinIndex(page.url);
    if (previous<0 && int(prefs.pins.size())>=maxPages) return notify(L"Limite de raccourcis atteinte");
    if (previous>=0) prefs.pins.erase(prefs.pins.begin()+previous);
    int index = std::min(position,int(prefs.pins.size()));
    if (icon) rememberIcon(page.url,icon);
    prefs.pins.insert(prefs.pins.begin()+index,std::move(page));
    int row = index/(prefs.compact ? 1 : 3);
    pinTop = std::clamp(pinTop,std::max(0,row-std::max(1,pinRows)+1),row);
    recalculate();
    if (current().pinUrl.empty()) ensureVisible();
    changed();
    confirmDrop({pin,index},L"Épinglé dans les raccourcis");
}

void Window::togglePin(const Page& page, const Icon& icon) {
    if (!isWebUrl(page.url)) return notify(L"Ouvre un site pour l’épingler");
    int i = pinIndex(page.url);
    if (i<0) return putPin(page,icon,int(prefs.pins.size()));
    int linked = pinnedTab(page.url);
    if (linked>=0) tabs[linked]->pinUrl.clear();
    prefs.pins.erase(prefs.pins.begin()+i);
    if (linked==prefs.active) {
        recalculate();
        ensureVisible();
    }
    changed();
    notify(L"Raccourci retiré");
}

bool Window::Overlay::render(float scale,SIZE dimensions,const std::function<void(Graphics&)>& draw) {
    if (!dc || size.cx!=dimensions.cx || size.cy!=dimensions.cy) {
        if (dc) DeleteDC(dc);
        if (image) DeleteObject(image);
        size = dimensions;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = size.cx;
        info.bmiHeader.biHeight = -size.cy;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        dc = CreateCompatibleDC(nullptr);
        image = CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        if (!dc || !image || !SelectObject(dc,image)) return false;
    }
    BITMAP data{};
    if (!GetObject(image,sizeof(data),&data) || !data.bmBits) return false;
    Bitmap bitmap(size.cx,size.cy,4*size.cx,PixelFormat32bppPARGB,static_cast<BYTE*>(data.bmBits));
    Graphics g(&bitmap);
    g.Clear(Color(0u));
    g.ScaleTransform(scale,scale);
    draw(g);
    opacity = 0;
    return true;
}

void Window::Overlay::create(HWND owner,float scale,SIZE dimensions,const std::function<void(Graphics&)>& draw) {
    close();
    if (!render(scale,dimensions,draw)) return close();
    // A separate input-transparent layer stays above the native WebView child.
    hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"STATIC",L"",WS_POPUP | WS_DISABLED,0,0,size.cx,size.cy,owner,nullptr,GetModuleHandle(nullptr),nullptr);
    if (!hwnd) return close();
    start = GetTickCount64();
}

void Window::Overlay::present(POINT pt, BYTE alpha) {
    if (!hwnd) return;
    if (opacity!=alpha) {
        POINT origin{};
        BLENDFUNCTION blend{AC_SRC_OVER,0,alpha,AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(hwnd,nullptr,&pt,&size,dc,&origin,0,&blend,ULW_ALPHA)) return;
        opacity = alpha;
    }
    SetWindowPos(hwnd,nullptr,pt.x,pt.y,0,0,SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE | SWP_SHOWWINDOW);
}

void Window::Overlay::close() {
    if (hwnd) DestroyWindow(hwnd);
    if (dc) DeleteDC(dc);
    if (image) DeleteObject(image);
    *this = {};
}

void Window::startDrag() {
    stopTabMotion();
    auto* row = control(pressed);
    if (!row) return;
    if (pressed.action==tab && (pressed.index<0 || pressed.index>=int(tabs.size()) ||
        tabs[pressed.index].get()!=dragSource)) return;
    if (pressed.action==pin && (pressed.index<0 || pressed.index>=int(prefs.pins.size()))) return;
    auto& data = dragSource ? dragSource->page : prefs.pins[pressed.index];
    auto icon = dragSource && dragSource->icon ? dragSource->icon : iconFor(data.url);
    dragging = true;
    if (nativeTips) SendMessage(tips,TTM_ACTIVATE,FALSE,0);
    setHot({});
    invalidateTarget(pressed);

    float w = std::clamp(std::round(width*.185f),188.f,234.f)-16;
    float grip = pressed.action==tab && !prefs.compact ? pressPoint.x/scale-row->box.X : w/2;
    pill.grip = {std::lround((grip+4)*scale),std::lround(10*scale)};
    pill.create(window,scale,{std::lround((w+20)*scale),std::lround(58*scale)},
                [&](Graphics& g) { drawPill(g,w,data,icon); });
}

void Window::positionPill() {
    if (!pill.hwnd) return;
    auto pt = pill.pointer;
    RECT bounds{};
    GetClientRect(window,&bounds);
    if (drop.action==detach) {
        ClientToScreen(window,&pt);
        return pill.present({pt.x-pill.grip.x,pt.y+pill.grip.y},242);
    }
    if (!PtInRect(&bounds,pt)) {
        if (IsWindowVisible(pill.hwnd)) ShowWindow(pill.hwnd,SW_HIDE);
        return;
    }
    float t = animations && dropProgress<1 ? std::min(1.f,(GetTickCount64()-pill.start)/100.f) : 1;
    float remaining = (1-t)*(1-t);
    auto alpha = BYTE(255-80*remaining);
    LONG edge = std::lround(2*scale);
    pt.x = std::clamp(pt.x-pill.grip.x,-edge,std::max(-edge,bounds.right-pill.size.cx+edge));
    pt.y += pill.grip.y+std::lround(4*scale*remaining);
    if (pt.y+pill.size.cy>bounds.bottom) pt.y = pill.pointer.y-pill.size.cy-pill.grip.y;
    ClientToScreen(window,&pt);
    pill.present(pt,alpha);
}

void Window::invalidateDrop(Target target) {
    if (target.action==barFolder) invalidateTarget(target);
    if (target.action==addBookmark) invalidate(prefs.bookmarkBar ? RectF{sidebar,38,page.Width,30} : urlBox);
    if (target.action==pin) invalidate({0,pinsY-6,sidebar,tabsY-pinsY+6});
    if (target.action==tab) invalidate({0,tabsY-8,sidebar,height-tabsY+8});
}

void Window::updateDrag(POINT pt) {
    pill.pointer = pt;
    auto target = dropTarget(pt);
    if (target!=drop || !dropStart) {
        invalidateDrop(lastDrop);
        lastDrop = drop;
        drop = target;
        auto placing = [](Action a) { return a>=splitAbove && a<=splitRight; };
        if (pill.hwnd && (placing(drop.action) || placing(lastDrop.action)) &&
            (dragSource ? pressed.index>=0 && pressed.index<int(tabs.size()) && tabs[pressed.index].get()==dragSource
                        : pressed.index>=0 && pressed.index<int(prefs.pins.size()))) {
            auto& data = dragSource ? dragSource->page : prefs.pins[pressed.index];
            auto icon = dragSource && dragSource->icon ? dragSource->icon : iconFor(data.url);
            pill.render(scale,pill.size,[&](Graphics& g) { drawPill(g,pill.size.cx/scale-20,data,icon); });
        }
        dropStart = GetTickCount64();
        dropProgress = animations && SetTimer(window,dragTimer,15,nullptr) ? 0.f : 1.f;
        invalidateDrop(lastDrop);
        invalidateDrop(drop);
    }
    positionPill();
    SetCursor(LoadCursor(nullptr,drop.action==none ? IDC_NO : IDC_HAND));
}

float Window::dragOffset(int index) const {
    if (!dragging || !animations || pressed.action!=tab || index==pressed.index) return 0;
    auto shift = [&](Target t) {
        if (t.action!=tab || options[pref::treeTabs]) return 0.f;
        if (index>pressed.index && index<=t.index) return -6.f;
        if (index<pressed.index && index>=t.index) return 6.f;
        return 0.f;
    };
    return std::lerp(shift(lastDrop),shift(drop),dropProgress);
}

Target Window::dropTarget(POINT pt) const {
    float x = pt.x/scale, y = pt.y/scale;
    if (full) return {};
    if (x<0 || y<0 || x>=width || y>=height) {
        if (!onNewWindow || pressed.index<0) return {};
        int index = pressed.index;
        if (pressed.action==pin && index<int(prefs.pins.size())) index = pinnedTab(prefs.pins[index].url);
        if (index<0 || index>=int(tabs.size()) || (pressed.action==tab && tabs[index].get()!=dragSource)) return {};
        return {detach,index};
    }
    if (pressed.action==pin && (pressed.index<0 || pressed.index>=int(prefs.pins.size()))) return {};
    auto cell = hit(pt);
    if (pressed.action==tab && !tabOrder.empty() && x<sidebar && y>=tabsY && y<tabBottom-2) {
        int row = tabTop+int((y-tabsY)/tabHeight);
        int at = tabOrder[std::min({row,tabTop+tabRows-1,int(tabOrder.size())-1})];
        if (!options[pref::treeTabs]) return {tab,at};
        if (pressed.index<0 || pressed.index>=int(tabs.size()) || tabs[pressed.index].get()!=dragSource) return {};
        float offset = y-tabsY-tabHeight*(row-tabTop);
        auto where = row>=int(tabOrder.size()) ? Placement::root : offset<8 ? Placement::before :
                     offset>24 || prefs.compact ? Placement::after : Placement::inside;
        if (where!=Placement::root && at>=pressed.index && at<branchEnd(pressed.index)) return {};
        return {tab,at,int(where)};
    }
    if (pressed.action==tab && (pressed.index<0 || pressed.index>=int(tabs.size()) ||
        tabs[pressed.index].get()!=dragSource || dragSource->page.url.empty())) return {};
    if (panel==none && page.Contains(x,y) && !tabs[prefs.active]->page.url.empty()) {
        int index = pressed.action==pin ? pinnedTab(prefs.pins[pressed.index].url) : pressed.index;
        if (index==prefs.active || (index>=0 && splitVisible() && paneIndex(index)>=0)) return {};
        float left = x-page.X, right = page.GetRight()-x, top = y-page.Y, bottom = page.GetBottom()-y;
        float edge = std::min({left,right,top,bottom});
        if (edge<std::min(96.f,std::min(page.Width,page.Height)/4))
            return {edge==top ? splitAbove : edge==bottom ? splitBelow : edge==left ? splitLeft : splitRight};
    }
    if (cell.action==barFolder) return cell;
    if (prefs.bookmarkBar ? (x>=sidebar && x<page.GetRight() && y>=38 && y<page.Y) : urlBox.Contains(x,y))
        return {addBookmark};
    if (x<sidebar && y>=pinsY-2 && (y<tabsY-tabHeight || cell.action==add)) {
        if (cell.action==pin) return cell;
        return {pin,int(prefs.pins.size())};
    }
    return {};
}

void Window::cancelDrag() {
    if (seekValue>=0) {
        seekValue = seekTimeline = -1;
        invalidatePlayer();
    }
    bool active = dragging;
    bool divider = pressed.action==sidebarGrip;
    bool resized = divider || pressed.action==mediaGrip;
    if (gripPending && ready) resizeGrip(gripPosition,true);
    if (draggedHeight) {
        options.playerHeight = draggedHeight;
        draggedHeight = 0;
    }
    if (active) {
        KillTimer(window,dragTimer);
        pill.close();
        lastDrop = {};
        dropStart = 0;
        dropProgress = 1;
    }
    pressed = {};
    dragSource = nullptr;
    dragging = false;
    drop = {};
    if (GetCapture()==window) ReleaseCapture();
    if (divider && ready && !minimized && openness!=(prefs.compact ? 0.f : 1.f)) settleSidebar();
    if (resized && ready) saveOptions();
    if (active && ready) {
        if (nativeTips) SendMessage(tips,TTM_ACTIVATE,TRUE,0);
        setHot({});
        redraw();
    }
}

void Window::detachTab(int index,POINT point) {
    if (!onNewWindow || index<0 || index>=int(tabs.size())) return;
    auto& t = *tabs[index];
    if (t.request || t.opener || t.children) return notify(L"Termine la connexion avant de détacher cet onglet.");
    if (t.downloads) return notify(L"Attends la fin du téléchargement pour détacher cet onglet.");
    if (t.creating) return notify(L"L’onglet démarre. Réessaie dans un instant.");
    stopPageFade();
    closeExtension();
    ClientToScreen(window,&point);
    auto other = std::make_unique<Window>(profileDirectory());
    other->onNewWindow = onNewWindow;
    if (!other->create({},this) || !other->takeTab(*this,index)) {
        if (other->window) DestroyWindow(other->window);
        return notify(L"Impossible de détacher l’onglet. Il reste dans cette fenêtre.");
    }
    MONITORINFO screen{sizeof(screen),{},{},0};
    if (GetMonitorInfo(MonitorFromPoint(point,MONITOR_DEFAULTTONEAREST),&screen)) {
        auto work = screen.rcWork;
        RECT r{};
        GetWindowRect(other->window,&r);
        LONG w = std::min(r.right-r.left,work.right-work.left);
        LONG h = std::min(r.bottom-r.top,work.bottom-work.top);
        LONG x = std::clamp(point.x-w/2,work.left,work.right-w);
        LONG y = std::clamp(point.y-18,work.top,work.bottom-h);
        SetWindowPos(other->window,nullptr,x,y,w,h,SWP_NOZORDER | SWP_NOACTIVATE);
    }
    onNewWindow(std::move(other));
}

void Window::finishDrag(Target destination,POINT point) {
    Target origin = pressed;
    auto* source = dragSource;
    cancelDrag();
    if (destination.action==none || origin.index<0) return;
    if (destination.action==detach) return detachTab(destination.index,point);
    Page page;
    Icon icon;
    if (origin.action==tab) {
        if (origin.index>=int(tabs.size()) || tabs[origin.index].get()!=source) return;
        if (destination.action==tab) {
            if (options[pref::treeTabs] && destination.row>=0) {
                int at = moveBranch(origin.index,destination.index,Placement(destination.row));
                if (at<0) return;
                auto row = int(std::lower_bound(tabOrder.begin(),tabOrder.end(),at)-tabOrder.begin());
                tabTop = std::clamp(tabTop,std::max(0,row-tabRows+1),row);
                recalculate();
                animateTabs(at,branchEnd(at),origin.index<at ? -9.f : 9.f,at);
                return confirmDrop({tab,at},L"Branche déplacée");
            }
            move(origin.index,destination.index);
            if (animations && origin.index!=destination.index && control(destination)) {
                if (origin.index<destination.index) animateTabs(origin.index,destination.index,9,destination.index);
                else animateTabs(destination.index+1,origin.index+1,-9,destination.index);
                confirmDrop(destination,L"Onglet déplacé");
            }
            return;
        }
        page = source->page;
        icon = source->icon;
    } else if (origin.action==pin && origin.index<int(prefs.pins.size())) {
        page = prefs.pins[origin.index];
        icon = iconFor(page.url);
    } else return;
    if (destination.action>=splitAbove && destination.action<=splitRight) {
        if (origin.action==pin) openPin(origin.index,true);
        int index = origin.action==pin ? pinnedTab(page.url) : origin.index;
        if (index>=0) command({destination.action,index});
        return;
    }
    if (!isWebUrl(page.url)) return;
    if (destination.action==pin) putPin(std::move(page),icon,destination.index);
    if (destination.action==barFolder) addFavorite(page,icon,destination.index);
    if (destination.action==addBookmark) {
        if (!prefs.bookmarkBar) command({bookmarks});
        addFavorite(page,icon);
    }
}

void Window::openFavorite(const Page& page) {
    if (panel!=none) showHub(none);
    if (current().page.url.empty()) visit(page.url);
    else open(page);
}

void Window::folderMenu(Target target, POINT pt) {
    int index = target.index;
    if (index<0 || index>=int(folders.size())) return;
    if (target.action==barMore) {
        HMENU more = CreatePopupMenu();
        for (int i=index; i<int(folders.size()); ++i)
            appendBookmarkItem(more,firstBookmarkItem+i,folders[i].name);
        UINT pick = showMenu(more,pt,target);
        if (!ready || pick<firstBookmarkItem || pick-firstBookmarkItem>=folders.size()) return;
        index = int(pick-firstBookmarkItem);
    }
    auto entries = library.search(true,L"",0,-1,true,&folders[index].name);
    HMENU list = CreatePopupMenu();
    if (entries.empty()) AppendMenu(list,MF_STRING|MF_DISABLED,0,L"Dossier vide");
    for (UINT i=0; i<entries.size(); ++i) {
        auto& page = entries[i].page;
        appendBookmarkItem(list,firstBookmarkItem+i,page.title.empty() ? hostName(page.url) : page.title);
    }
    AppendMenu(list,MF_SEPARATOR,0,nullptr);
    if (isWebUrl(current().page.url))
        AppendMenu(list,MF_STRING,UINT(addBookmark),L"Ajouter la page actuelle");
    AppendMenu(list,MF_STRING,UINT(favorites),L"Gérer les favoris");
    if (target.action==barMore) {
        AppendMenu(list,MF_STRING,UINT(renameFolder),L"Renommer le dossier…");
        AppendMenu(list,MF_STRING,UINT(removeFolder),L"Supprimer le dossier et garder les favoris");
    }
    UINT pick = showMenu(list,pt,target);
    if (!pick || !ready) return;
    if (pick>=firstBookmarkItem && pick-firstBookmarkItem<entries.size())
        return openFavorite(entries[pick-firstBookmarkItem].page);
    if (pick==UINT(addBookmark)) return addFavorite(current().page,current().icon,index);
    command({Action(pick),index});
}

void Window::popup(Target t, POINT pt) {
    Page favorite;
    std::vector<std::wstring> destinations;
    if (t.action==barEntry && t.index>=0 && t.index<int(links.size())) favorite = links[t.index].page;
    if (t.action==openEntry && panel==favorites && t.index>=0 && t.index<int(hub.entries.size()))
        favorite = hub.entries[t.index].page;
    HMENU list = CreatePopupMenu();
    auto item = [list](Action a, const wchar_t* name, bool checked = false) {
        AppendMenu(list, MF_STRING | (checked ? MF_CHECKED : 0), UINT_PTR(a), name);
    };
    auto line = [list] { AppendMenu(list, MF_SEPARATOR, 0, nullptr); };
    std::wstring url = favorite.url;
    auto paneItems = [&](int index) {
        if (splitVisible() && index>=0 && paneIndex(index)>=0) {
            item(stacked ? splitRight : splitBelow,stacked ? L"Afficher côte à côte" : L"Empiler les pages");
            item(paneSwap,L"Permuter avec le volet suivant");
            bool opposite = panes[paneIndex(index)].farEdge;
            item(paneFlip,stacked ? (opposite ? L"Voir le haut de la page" : L"Voir le bas de la page")
                                  : (opposite ? L"Voir la gauche de la page" : L"Voir la droite de la page"));
            item(paneRemove,L"Retirer de la vue partagée");
            item(paneEnd,L"Quitter la vue partagée");
        } else if (index!=prefs.active && !current().page.url.empty() && !url.empty()) {
            item(splitBelow,L"Afficher en dessous");
            item(splitRight,L"Afficher à droite");
        } else return;
        line();
    };
    auto treeItems = [&](int index) {
        if (!options[pref::treeTabs] || index<0) return;
        if (tabs[index]->branch.depth) item(makeRoot,L"Sortir de la branche");
        if (!hasChildren(index)) return;
        line();
        if (treeVisible()) item(fold,tabs[index]->branch.folded ? L"Déplier la branche" : L"Replier la branche");
        item(unloadTree,L"Décharger la branche");
        auto label = L"Fermer la branche ("+std::to_wstring(branchEnd(index)-index)+L")";
        item(closeTree,label.c_str());
    };
    Icon icon;
    if (t.action==pin) url = prefs.pins[t.index].url;
    if (t.action==tab || t.action==closeTab) {
        url = tabs[t.index]->page.url;
        icon = tabs[t.index]->icon;
    }
    if (!url.empty()) {
        if (!icon) icon = iconFor(url);
        auto label = !isWebUrl(url) && (t.action==tab || t.action==closeTab) ? title(tabs[t.index]->page) : hostName(url);
        AppendMenu(list,MF_STRING | MF_DISABLED,0,label.c_str());
        line();
    }
    if (t.action==bookmarks || t.action==barMore || t.action==barFolder) {
        if (t.action==barFolder) {
            if (isWebUrl(current().page.url)) item(addBookmark,L"Ajouter la page actuelle au dossier");
            item(renameFolder,L"Renommer le dossier…");
            item(removeFolder,L"Supprimer le dossier et garder les favoris");
            line();
        }
        item(newFolder,L"Nouveau dossier…");
        item(favorites,L"Gérer les favoris");
    } else if (t==Target{importer,-2}) {
        item(newFolder,L"Nouveau dossier…");
        item(hideImport,L"Retirer de la barre de favoris");
    } else if (t.action==extensionButton && t.index>=0 && t.index<int(shortcuts.size())) {
        item(extensionButton,L"Ouvrir le panneau");
        item(toggleShortcut,L"Masquer dans la barre d’outils");
        if (!library.panelPages(shortcuts[t.index].id).options.empty())
            item(extensionSettings,L"Paramètres de l’extension");
        line();
        item(manageExtension,L"Gérer cette extension");
    } else if (!favorite.url.empty()) {
        bool pinned = pinIndex(favorite.url)>=0;
        item(duplicate,L"Ouvrir dans un nouvel onglet");
        item(saveEntry,pinned ? L"Retirer des raccourcis" : L"Épingler dans les raccourcis");
        destinations = library.folders();
        if (!destinations.empty()) {
            HMENU move = CreatePopupMenu();
            if (t.action==openEntry && !hub.entries[t.index].folder.empty())
                AppendMenu(move,MF_STRING,firstBookmarkItem,L"Sans dossier");
            for (UINT i=0; i<destinations.size(); ++i)
                appendBookmarkItem(move,firstBookmarkItem+1+i,destinations[i]);
            AppendMenu(list,MF_POPUP,UINT_PTR(move),L"Déplacer vers");
        }
        if (t.action==barEntry) item(newFolder,L"Nouveau dossier…");
        if (t.action==openEntry && library.hiddenFromBar(favorite.url)) item(showBookmark,L"Remettre dans la barre de favoris");
        else item(hideBookmark,L"Retirer de la barre de favoris");
        line();
        item(eraseEntry,L"Supprimer le favori");
    } else if (t.action == tab || t.action == closeTab) {
        auto& pageTab = *tabs[t.index];
        paneItems(t.index);
        item(duplicate, L"Dupliquer l’onglet");
        if (isWebUrl(pageTab.page.url)) {
            item(bookmark,pinIndex(pageTab.page.url)<0 ? L"Épingler dans les raccourcis" : L"Retirer des raccourcis");
            item(addBookmark,L"Ajouter aux favoris");
            line();
        }
        if (!pageTab.page.url.empty()) item(toggleKeep, L"Toujours garder en mémoire", pageTab.keep);
        treeItems(t.index);
        line();
        item(closeTab, L"Fermer l’onglet\tCtrl+W");
    } else if (t.action == pin) {
        paneItems(pinnedTab(url));
        item(duplicate, L"Ouvrir dans un nouvel onglet");
        item(addBookmark, L"Ajouter aux favoris");
        treeItems(pinnedTab(url));
        if (pinnedTab(url)>=0) item(closeTab,L"Fermer l’onglet");
        line();
        item(removePin, L"Retirer des raccourcis");
    } else if (t.action == glass) {
        const wchar_t* sizes[] = {L"Très compacte\t90 %", L"Compacte\t100 %",
                                  L"Confortable\t115 %", L"Grande\t130 %"};
        AppendMenu(list,MF_STRING | MF_DISABLED,0,L"Taille de l’interface");
        for (int i=0; i<4; ++i)
            AppendMenu(list,MF_STRING | (prefs.density==i ? MF_CHECKED : 0),300+i,sizes[i]);
        line();
        for (auto style : {Backdrop::frosted, Backdrop::clear, Backdrop::solid}) {
            auto name = style == Backdrop::clear ? L"Bureau sans flou" :
                        style == Backdrop::frosted ? L"Bureau flouté" : L"Opaque";
            AppendMenu(list, MF_STRING | (prefs.backdrop == style ? MF_CHECKED : 0), 200 + int(style), name);
        }
        line();
        item(bookmarks, L"Barre de favoris\tCtrl+Maj+B", prefs.bookmarkBar);
        item(artwork, L"Horloge et recherche", prefs.landscape);
    } else if (t.action == memory) {
        refreshMemory(true);
        AppendMenu(list, MF_STRING | MF_DISABLED, 0, (L"Brume · RAM privée\t"+memoryTotal).c_str());
        AppendMenu(list, MF_STRING | MF_DISABLED, 0, memoryDetails.c_str());
        line();
        for (int n : {1,3,6}) {
            auto text = n == 1 ? L"Minimum\t1 page" : n == 3 ? L"Équilibré\t3 pages" : L"Rapide\t6 pages";
            AppendMenu(list, MF_STRING | (prefs.limit == n ? MF_CHECKED : 0), 100+n, text);
        }
        line();
        item(eco,L"Mode Éco global",prefs.eco);
        item(showMemory,L"Afficher la RAM dans le volet",prefs.showMemory);
        item(release, L"Décharger les onglets inactifs");
    } else {
        item(add, L"Nouvel onglet\tCtrl+T");
        item(openDocument,L"Ouvrir un PDF ou une page HTML…\tCtrl+O");
        item(restore, L"Rouvrir l’onglet fermé\tCtrl+Maj+T");
        if (current().pdf.empty())
            item(bookmark, pinIndex(current().page.url) < 0 ? L"Épingler à gauche\tCtrl+D" : L"Retirer des raccourcis\tCtrl+D");
        item(favorites, L"Favoris\tCtrl+Maj+O");
        item(history, L"Historique\tCtrl+H");
        item(importer, L"Importer mes données…");
        item(settings, L"Paramètres\tCtrl+,");
        item(addons, L"Extensions…");
        item(downloads, L"Téléchargements\tCtrl+J");
        line();
        if (!options[pref::hideSidebar]) item(collapse, prefs.compact ? L"Déployer le volet\tCtrl+B" : L"Réduire le volet\tCtrl+B");
        item(togglePane,options[pref::hideSidebar] ? L"Afficher le volet\tCtrl+B" : L"Masquer le volet");
        item(glass, L"Paramètres d’apparence…");
        item(memory, L"Économie de mémoire…");
        item(fullscreen, L"Plein écran\tF11", full);
        line();
        item(exit, L"Fermer la fenêtre\tAlt+F4");
    }
    UINT pick = showMenu(list,pt,t,icon);
    if (!pick || !ready) return;
    if (pick>=UINT(splitAbove) && pick<=UINT(paneEnd)) {
        if (t.action==pin && pinnedTab(url)<0 && t.index==pinIndex(url)) openPin(t.index,true);
        int index = t.action==pin ? pinnedTab(url) : t.index;
        if (index>=0 && index<int(tabs.size()) && (t.action==pin || tabs[index]->page.url==url))
            command({Action(pick),index});
        return;
    }
    if (pick==UINT(newFolder)) return command({newFolder});
    if (t.action==barFolder && pick==UINT(addBookmark)) return addFavorite(current().page,current().icon,t.index);
    if (!favorite.url.empty()) {
        if (pick>=firstBookmarkItem && pick-firstBookmarkItem<=destinations.size()) {
            auto folder = pick==firstBookmarkItem ? L"" : destinations[pick-firstBookmarkItem-1];
            if (!library.moveBookmark(favorite.url,folder)) return notify(L"Déplacement impossible");
            refreshBookmarks();
            return notify(folder.empty() ? L"Favori sorti du dossier" : L"Favori déplacé dans "+folder);
        }
        if (Action(pick)==duplicate) return open(favorite);
        return editFavorite(Action(pick),favorite);
    }
    if (pick>=300) command({density,int(pick)-300});
    else if (pick >= 200) {
        prefs.backdrop = Backdrop(pick-200);
        updateBackdrop();
        changed();
    } else if (pick > 100 && t.action==memory) {
        prefs.limit = int(pick) - 100;
        maintain();
        changed();
    } else if (Action(pick)==addBookmark && t.action==pin) {
        auto& page = prefs.pins[t.index];
        addFavorite(page,iconFor(page.url));
    } else if (t.action==pin && (Action(pick)==closeTab || Action(pick)==fold ||
               Action(pick)==unloadTree || Action(pick)==closeTree)) {
        int linked = pinnedTab(url);
        if (linked>=0) command({Action(pick),linked});
    } else if (Action(pick) == duplicate && t.action == pin) open(prefs.pins[t.index]);
    else if (Action(pick) == memory || Action(pick) == glass) popup({Action(pick)}, pt);
    else command({Action(pick), t.index});
}

void Window::startUpdates() {
    nextUpdate = GetTickCount64()+5000;
}

std::wstring Window::updateDetail() const {
    return L"Brume " BRUME_VERSION_W L"  ·  "+(updateStatus.empty() ?
        std::wstring(L"Vérifier les mises à jour") : updateStatus);
}

void Window::checkUpdates(bool manual) {
    if (!installOnExit.file.empty()) return;
    if (checking.valid()) {
        manualCheck |= manual;
        return;
    }
    manualCheck = manual;
    nextUpdate = GetTickCount64()+6*60*60*1000;
    updateStatus = available.file.empty() ? L"Recherche sur GitHub…" : L"Vérification de la dernière version…";
    try {
        checking = updates::check(profileDirectory()/"Updates");
    } catch (const std::exception&) {
        updateStatus = L"Vérification indisponible";
    }
    redraw();
}

void Window::pollUpdates() {
    if (!checking.valid()) {
        if (nextUpdate && GetTickCount64()>=nextUpdate && options[pref::autoUpdate])
            checkUpdates(false);
        return;
    }
    if (checking.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    updates::Package latest;
    try {
        latest = checking.get();
    } catch (const std::exception&) {}
    if (latest.release.version.empty()) {
        updateStatus = L"Vérification impossible · Réessayer";
        if (manualCheck) notify(updateStatus);
        else redraw();
        return;
    }
    bool install = manualCheck && !available.file.empty();
    bool newer = latest.release.version!=available.release.version;
    available = std::move(latest);
    auto& version = available.release.version;
    if (!available.file.empty())
        updateStatus = L"Installer Brume "+std::wstring(version.begin(),version.end());
    else updateStatus = L"Brume est à jour";
    if (install && !available.file.empty()) {
        redraw();
        auto prompt = updateStatus+L"\n\nBrume va se fermer pour ouvrir l’installeur. "
            L"Enregistre ton travail avant de continuer. Installer maintenant ?";
        if (MessageBoxW(window,prompt.c_str(),L"Mise à jour de Brume",MB_YESNO|MB_ICONINFORMATION|MB_DEFBUTTON2)==IDYES) {
            installOnExit = std::move(available);
            PostMessage(window,WM_CLOSE,0,0);
        }
    } else if (manualCheck || (newer && !available.file.empty())) notify(updateStatus);
    else redraw();
}

bool Window::popupTrigger(Target target) const {
    if (toolbarMenu.hwnd && target==(toolbarMenu.extensions ? Target{addons,-2} : Target{downloads})) return true;
    return flyout && target.action==extensionButton && target.index>=0 && target.index<int(shortcuts.size()) &&
           flyout->id==shortcuts[target.index].id;
}

void Window::command(Target t) {
    hideTooltip();
    if (t==Target{addons,-2} && !shortcuts.empty()) return showToolbarMenu(true);
    if (t.action==toggleShortcut) return toggleExtensionIcon(t.index);
    if (t.action>=mediaOpen && t.action<=mediaQueue) return mediaAction(t);
    if (t.action==installUpdate) return checkUpdates(true);
    if (t.action==homePage) return openHomePage();
    if (t.action==settings) return showSection(pref::general);
    if (inSettings()) {
        if (t.action==section || t.action==preference || t.action==chooseEngine || t.action==clearFilter ||
            t.action==filter || (panel==settings && (t.action==pageUp || t.action==pageDown)))
            return settingsAction(t);
        if (t.action==back || t.action==closeTab) return showHub(none);
        if (t.action==none) return;
    }
    if (t.action >= favorites) return hubAction(t);
    if (t.action == density) {
        if (t.index>=0 && t.index<4) {
            prefs.density = t.index;
            layout();
            changed();
        }
        return;
    }
    if (t.action==extensionButton) return openExtension(t.index,false);
    if (t.action==newFolder || t.action==renameFolder || t.action==removeFolder) {
        if (t.action!=newFolder && (t.index<0 || t.index>=int(folders.size()))) return;
        if (t.action==removeFolder) {
            if (!library.removeFolder(folders[t.index].name)) return notify(L"Suppression impossible");
            refreshBookmarks();
            return notify(L"Dossier supprimé · Favoris conservés");
        }
        editingFolder = t.action==newFolder ? L"" : folders[t.index].name;
        return focusField(folderField);
    }
    if (t.action==barFolder || t.action==barMore) {
        if (auto* c = control(t)) {
            POINT p{std::lround(c->box.X*scale),std::lround(c->box.GetBottom()*scale)};
            ClientToScreen(window,&p);
            folderMenu(t,p);
        }
        return;
    }
    if (t.action == barEntry) {
        if (t.index<0 || t.index>=int(links.size())) return;
        return openFavorite(links[t.index].page);
    }
    if (panel!=none && (t.action==pin || t.action==fullscreen || t.action==downloads ||
                       t.action==reload || t.action==back || t.action==forward)) showHub(none);
    int index = t.index < 0 ? prefs.active : t.index;
    if (t.action != pin && t.action != removePin && index >= int(tabs.size())) return;
    auto& active = current();
    switch (t.action) {
    default: break;
    case menu:
    case glass:
    case memory: {
        POINT p{};
        if (auto* c = control(t)) {
            p = {std::lround(c->box.X*scale),std::lround(c->box.GetBottom()*scale)};
            ClientToScreen(window, &p);
        } else GetCursorPos(&p);
        popup(t, p);
        break;
    }
    case collapse: toggleSidebar(); break;
    case togglePane: togglePaneVisibility(); break;
    case customize: return chooseWallpaper(t);
    case hideImport: setPreference(pref::showImport,0); break;
    case bookmarks:
        if (editing==folderField) hideField();
        prefs.bookmarkBar = !prefs.bookmarkBar;
        if (prefs.bookmarkBar) readBookmarks();
        layout();
        changed();
        break;
    case artwork:
        if (editing==search) hideField();
        prefs.landscape = !prefs.landscape;
        redraw(true);
        changed();
        break;
    case minimize: ShowWindow(window, SW_MINIMIZE); break;
    case maximize: SendMessage(window,WM_SYSCOMMAND,IsZoomed(window) ? SC_RESTORE : SC_MAXIMIZE,0); break;
    case exit: PostMessage(window, WM_CLOSE, 0, 0); break;
    case fullscreen: setFull(!full); break;
    case back: if (active.web && active.back) active.web->GoBack(); break;
    case forward: if (active.web && active.forward) active.web->GoForward(); break;
    case retry: retryPage(); break;
    case reload: refresh(); break;
    case location:
    case search: focusField(t.action); break;
    case go: if (editing == search) submit(); else focusField(search); break;
    case focus: hideField(); if (!inSettings()) focusPage(); break;
    case downloads: showToolbarMenu(); break;
    case openDocument: return chooseDocument();
    case translatePage: return translationMenu();
    case splitAbove: case splitBelow: case splitLeft: case splitRight:
        if (panel!=none) showHub(none);
        stopPageFade();
        return split(index,t.action==splitAbove || t.action==splitBelow,t.action==splitAbove || t.action==splitLeft);
    case paneSwap: return swapPane(index);
    case paneFlip: return flipPane(index);
    case paneRemove: return removePane(index);
    case paneEnd: return endSplit();
    case bookmark: togglePin(tabs[index]->page,tabs[index]->icon); break;
    case addBookmark: addFavorite(tabs[index]->page,tabs[index]->icon); break;
    case removePin:
        if (index < int(prefs.pins.size())) togglePin(prefs.pins[index]);
        break;
    case pin:
        if (current().page.url.empty()) fadeOutPage(true);
        openPin(index);
        break;
    case tab: select(index); break;
    case fold: return foldBranch(index);
    case unloadTree: {
        if (!options[pref::treeTabs] || !hasChildren(index)) return;
        int released = unloadBranch(index);
        return notify(!released ? L"Aucun onglet inactif à décharger" : released==1 ? L"1 onglet déchargé" :
                      std::to_wstring(released)+L" onglets déchargés");
    }
    case makeRoot: {
        if (!options[pref::treeTabs] || !tabs[index]->branch.depth) return;
        stopTabMotion();
        int at = moveBranch(index,0,Placement::root);
        ensureVisible();
        recalculate();
        return animateTabs(at,branchEnd(at),-9,at);
    }
    case closeTree:
        if (!options[pref::treeTabs] || !hasChildren(index)) return;
        [[fallthrough]];
    case closeTab: {
        stopTabMotion();
        int top = tabTop;
        bool row = control({tab,index})!=nullptr;
        auto count = tabs.size();
        close(index,t.action==closeTree);
        if (row && tabTop==top && count>tabs.size())
            animateTabs(index,int(tabs.size()),tabHeight);
        break;
    }
    case add:
        if (!active.page.url.empty()) {
            if (int(tabs.size()) >= maxPages) return notify(L"Limite d’onglets atteinte");
            open();
        }
        focusField(search);
        break;
    case restore: reopen(); break;
    case next: select((prefs.active + 1) % int(tabs.size())); break;
    case previous: select((prefs.active + int(tabs.size()) - 1) % int(tabs.size())); break;
    case first: select(0); break;
    case last: select(int(tabs.size()) - 1); break;
    case duplicate:
        if (!tabs[index]->pdf.empty()) openLaunch(tabs[index]->page.url);
        else open(tabs[index]->page);
        break;
    case toggleKeep:
        tabs[index]->keep = !tabs[index]->keep;
        scheduleEco(*tabs[index]);
        maintain();
        redraw();
        break;
    case showMemory:
        prefs.showMemory = !prefs.showMemory;
        refreshMemory();
        changed();
        break;
    case eco:
        setEco(!prefs.eco);
        notify(prefs.eco ? L"Mode Éco activé pour toutes les pages" : L"Mode Éco désactivé");
        break;
    case release:
        maintain(true);
        notify(L"Mémoire libérée");
        break;
    case zoomIn:
    case zoomOut:
    case zoomReset:
        if (active.controller) {
            double zoom = 1;
            active.controller->get_ZoomFactor(&zoom);
            zoom = t.action == zoomReset ? options.defaultZoom() : zoom * (t.action == zoomIn ? 1.1 : 1/1.1);
            active.controller->put_ZoomFactor(std::clamp(zoom,.25,5.));
        }
        break;
    }
}

bool Window::shortcut(UINT key, bool async) {
    return dispatchShortcut(key,async,GetKeyState(VK_CONTROL)<0,GetKeyState(VK_SHIFT)<0,GetKeyState(VK_MENU)<0);
}

bool Window::dispatchShortcut(UINT key, bool async, bool ctrl, bool shift, bool alt) {
    hideTooltip();
    if ((dragging || pressed.action==sidebarGrip || pressed.action==mediaGrip || floating.moving) &&
        (ctrl || alt || key==VK_ESCAPE || key==VK_F11)) {
        cancelDrag();
        if (key==VK_ESCAPE) return true;
    }
    Target t;
    if (inSettings() && !async && !ctrl && !alt && editing==none && settingsKey(key,shift)) return true;
    if (ctrl && !alt) {
        if (!async && editing!=none && (key==VK_BACK || key==VK_DELETE)) {
            eraseWord(edit,key==VK_DELETE);
            return true;
        }
        switch (key) {
        case VK_OEM_COMMA: t = {settings}; break;
        case 'F': if (inSettings()) t = {filter}; break;
        case 'H': t = {history}; break;
        case 'O': t = {shift ? favorites : openDocument}; break;
        case 'I': if (shift) t = {importer}; break;
        case 'L': case 'K': case 'E': t = {location}; break;
        case 'T': t = {shift ? restore : add}; break;
        case 'W': case VK_F4: t = {closeTab}; break;
        case 'D': t = {bookmark}; break;
        case 'J': t = {downloads}; break;
        case 'B': t = {shift ? bookmarks : collapse}; break;
        case 'R': t = {reload}; break;
        case VK_TAB: t = {shift ? previous : next}; break;
        case VK_NEXT: t = {next}; break;
        case VK_PRIOR: t = {previous}; break;
        case '9': t = {last}; break;
        case VK_ADD: case VK_OEM_PLUS: if (current().pdf.empty()) t = {zoomIn}; break;
        case VK_SUBTRACT: case VK_OEM_MINUS: if (current().pdf.empty()) t = {zoomOut}; break;
        case '0': case VK_NUMPAD0: if (current().pdf.empty()) t = {zoomReset}; break;
        default: if (key >= '1' && key <= '8') t = {tab, int(key - '1')};
        }
    } else if (alt) {
        if (key == VK_LEFT) t = {back};
        if (key == VK_RIGHT) t = {forward};
        if (key == VK_HOME) t = {homePage};
        if (key == VK_F4) t = {exit};
    } else {
        if (key == VK_F5) t = {reload};
        if (key == VK_F6) t = {location};
        if (key == VK_F11) t = {fullscreen};
        if (key == VK_ESCAPE) {
            if (toolbarMenu.hwnd) {
                PostMessage(toolbarMenu.hwnd,WM_CLOSE,0,0);
                return true;
            }
            if (flyout) {
                PostMessage(flyout->hwnd,WM_CLOSE,0,0);
                return true;
            }
            if (editing==homeField) t = {focus};
            else if (inSettings() && (editing==filter || !hub.query.empty())) t = {clearFilter};
            else if (panel==importer && hub.connections) t = {accounts};
            else if (panel != none) t = {leaveHub};
            else if (editing != none) t = {focus};
            else if (full && !siteFull) t = {fullscreen};
            else if (current().loading) t = {reload};
        }
    }
    if (t.action == none) return false;
    if (async) PostMessage(window, commandMessage, WPARAM(t.action), t.index);
    else command(t);
    return true;
}

bool Window::translate(MSG& m) {
    if (m.hwnd != window && m.hwnd != edit) return false;
    if (m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN) {
        if (m.hwnd==edit && editing==location && suggestionKey(UINT(m.wParam))) return true;
        if (m.hwnd == edit && m.wParam == VK_RETURN) {
            submit();
            return true;
        }
        if (m.hwnd == edit && m.wParam == 'A' && GetKeyState(VK_CONTROL) < 0) {
            SendMessage(edit, EM_SETSEL, 0, -1);
            return true;
        }
        return shortcut(UINT(m.wParam), false);
    }
    if (m.message == WM_CHAR && m.hwnd == window && m.wParam >= 32 && panel==none && current().page.url.empty()) {
        focusField(search);
        SendMessage(edit, WM_CHAR, m.wParam, m.lParam);
        return true;
    }
    return false;
}

LRESULT CALLBACK Window::proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<Window*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<Window*>(reinterpret_cast<CREATESTRUCT*>(l)->lpCreateParams);
        self->window = hwnd;
        SetWindowLongPtr(hwnd, GWLP_USERDATA, LONG_PTR(self));
    }
    if (self) return self->handleMessage(msg, w, l);
    return DefWindowProc(hwnd, msg, w, l);
}
LRESULT Window::handleMessage(UINT msg, WPARAM w, LPARAM l) {
    POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (msg) {
    case wallpaperMessage: {
        constexpr auto error = L"Fond indisponible. Choisis une image ou une vidéo MP4 compatible avec Windows.";
        if (!ready || options.wallpaper.empty()) return 0;
        if (wallpaper.unavailable()) {
            setWallpaper({});
            notify(error);
        } else {
            if (message==error) {
                message.clear();
                invalidate(urlBox);
            }
            if (!minimized && panel==none && current().page.url.empty()) invalidate(page);
        }
        return 0;
    }
    case WM_COPYDATA: {
        auto* data = reinterpret_cast<const COPYDATASTRUCT*>(l);
        if (!ready || !data || data->dwData!=openLinkMessage || !data->lpData || !data->cbData ||
            data->cbData%sizeof(wchar_t) || data->cbData>16384*sizeof(wchar_t)) return FALSE;
        auto url = launchTarget({static_cast<const wchar_t*>(data->lpData),data->cbData/sizeof(wchar_t)});
        if (url.empty()) return FALSE;
        queue([this,url] { if (ready) openLaunch(url); });
        return TRUE;
    }
    case WM_SYSCOMMAND:
        if ((w & 0xfff0)==SC_MAXIMIZE && !full) {
            MONITORINFO info{sizeof(info),{},{},0};
            if (GetMonitorInfo(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&info))
                sizeViewport(info.rcWork.right-info.rcWork.left,info.rcWork.bottom-info.rcWork.top);
        }
        break;
    case WM_MOVING: {
        POINT cursor{};
        if (ready && !full && current().controller && !IsZoomed(window) && GetCursorPos(&cursor))
            previewSnap(cursor);
        break;
    }
    case WM_SIZING: {
        const auto& rect = *reinterpret_cast<RECT*>(l);
        sizeViewport(rect.right-rect.left,rect.bottom-rect.top);
        return TRUE;
    }
    case WM_EXITSIZEMOVE:
        if (snapPreview) {
            // Windows can finish the move loop before committing the snap.
            queue([this] { if (snapPreview && ready && !minimized) placeContent(); });
        } else if (ready && !minimized) placeContent();
        break;
    case WM_NCCALCSIZE:
        if (w && !IsIconic(window)) {
            auto& target = reinterpret_cast<NCCALCSIZE_PARAMS*>(l)->rgrc[0];
            if (IsZoomed(window) && !full) {
                MONITORINFO info{};
                info.cbSize = sizeof(info);
                if (GetMonitorInfo(MonitorFromRect(&target,MONITOR_DEFAULTTONEAREST),&info))
                    target = info.rcWork;
            }
            int cx = target.right-target.left, cy = target.bottom-target.top;
            if (cx!=std::lround(width*scale) || cy!=std::lround(height*scale)) sizeViewport(cx,cy);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(l);
        float dpi = GetDpiForWindow(window)/96.f;
        info->ptMinTrackSize = {std::lround(764*dpi),std::lround(478*dpi)};
        return 0;
    }
    case WM_NCHITTEST: {
        if (full || !ready) return HTCLIENT;
        ScreenToClient(window, &pt);
        float x = pt.x/scale, y = pt.y/scale;
        if (!IsZoomed(window)) {
            bool left = x<6, right = x>width-6;
            if (y<6) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            if (y>height-6) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
        }
        if (hit(pt).action == none && (inSettings() ? y<40 : (y<page.Y || x<sidebar))) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_MOUSEACTIVATE:
        if (LOWORD(l)==HTCLIENT && (HIWORD(l)==WM_LBUTTONDOWN || HIWORD(l)==WM_LBUTTONDBLCLK) &&
            (toolbarMenu.hwnd || flyout)) {
            auto pos = GetMessagePos();
            POINT cursor{GET_X_LPARAM(pos),GET_Y_LPARAM(pos)};
            ScreenToClient(window,&cursor);
            if (popupTrigger(hit(cursor))) return MA_NOACTIVATE;
        }
        break;
    case WM_SETCURSOR:
        if (LOWORD(l)==HTCLIENT && (hot.action==mediaGrip || pressed.action==mediaGrip)) {
            SetCursor(LoadCursor(nullptr,IDC_SIZENS));
            return TRUE;
        }
        if (LOWORD(l)==HTCLIENT && (hot.action==sidebarGrip || pressed.action==sidebarGrip)) {
            SetCursor(LoadCursor(nullptr,IDC_SIZEWE));
            return TRUE;
        }
        break;
    case WM_KILLFOCUS:
    case WM_ACTIVATE:
        if (msg==WM_KILLFOCUS || LOWORD(w)==WA_INACTIVE) hideTooltip();
        break;
    case WM_ACTIVATEAPP:
        if (!w) setHot({});
        if (!w && editing==location) hideField();
        if (!w && (dragging || pressed.action==sidebarGrip || pressed.action==mediaGrip)) cancelDrag();
        if (!w && flyout && !flyout->settings) PostMessage(flyout->hwnd,WM_CLOSE,0,0);
        break;
    case WM_MOVE:
        closeToolbarMenu();
        positionSuggestions();
        if (ready) hideTooltip();
        if (dragging) positionPill();
        if (ready) for (auto& t : tabs)
            if (t->controller && shown(*t)) t->controller->NotifyParentWindowPositionChanged();
        if (ready && flyout && !flyout->settings) positionExtension();
        break;
    case WM_SIZE:
        if (ready) {
            closeToolbarMenu();
            hideTooltip();
            if ((dragging || pressed.action==sidebarGrip || pressed.action==mediaGrip) && (w==SIZE_MINIMIZED || l)) cancelDrag();
            if (w==SIZE_MINIMIZED) closeExtension();
            if (w==SIZE_MINIMIZED && editing==location) hideField();
            visibility(w == SIZE_MINIMIZED);
            if (minimized) {
                wallpaper.update(window,options.wallpaper,false,animations);
                stopPageFade();
            }
            if (w != SIZE_MINIMIZED) {
                layout();
                UpdateWindow(window);
                if (IsWindowVisible(content)) UpdateWindow(content);
            }
        }
        return 0;
    case WM_DPICHANGED: {
        hideTooltip();
        if (dragging) cancelDrag();
        auto& suggested = *reinterpret_cast<RECT*>(l);
        SetWindowPos(window, nullptr, suggested.left, suggested.top, suggested.right-suggested.left,
                     suggested.bottom-suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
        RECT area{};
        GetClientRect(window,&area);
        if (scale!=layoutScale(window,prefs.density,area.right,area.bottom)) layout();
        return 0;
    }
    case WM_DWMCOMPOSITIONCHANGED:
    case WM_THEMECHANGED:
    case WM_SETTINGCHANGE:
        if (ready) {
            updateBackdrop(msg!=WM_SETTINGCHANGE);
            if (!animations && slideDuration) layout();
        }
        break;
    case WM_ERASEBKGND:
        if (!slideDuration && pressed.action!=sidebarGrip) fillGlass(HDC(w),0xff252525);
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(window, &ps);
        if (ready && !IsRectEmpty(&ps.rcPaint)) render(dc, ps.rcPaint);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MEASUREITEM:
    case WM_DRAWITEM:
    case WM_ENTERIDLE:
        if (menuEvent(msg,l)) return TRUE;
        break;
    case WM_CTLCOLOREDIT:
        if (HWND(l) == edit) {
            SetBkColor(HDC(w), fieldColor);
            SetTextColor(HDC(w), RGB(248,248,248));
            return LRESULT(editBrush);
        }
        break;
    case WM_COMMAND:
        if (HWND(l) == edit && HIWORD(w) == EN_KILLFOCUS) hideField();
        if (HWND(l)==edit && HIWORD(w)==EN_CHANGE && editing==location &&
            !suggestions.completing && !suggestions.sources.empty())
            suggest(false);
        if (HWND(l) == edit && HIWORD(w)==EN_CHANGE && editing==filter) {
            std::wstring query(GetWindowTextLength(edit)+1,L'\0');
            query.resize(GetWindowText(edit,query.data(),int(query.size())));
            hub.query = std::move(query);
            hub.offset = 0;
            if (inSettings()) {
                pane.keyboard = {};
                pane.scroll = pane.goal = 0;
                pane.slide = 0;
                if (panel==settings && current().page.url.empty())
                    extensionHost(!hub.query.empty() || pane.category==pref::privacy ||
                                  pane.category==pref::passwords || pane.category==pref::permissions);
            } else fetchEntries();
            redraw(true);
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (GetCapture()==window && !floating.hwnd) {
            int dx = std::abs(pt.x-pressPoint.x), dy = std::abs(pt.y-pressPoint.y);
            bool header = pressed.action==mediaOpen || (pressed.action==mediaToggle && mediaPanel.Height<50);
            bool sideways = pressed.action==mediaGrip && !draggedHeight && dx>dy && dx>8*scale;
            if (sideways || (header && std::max(dx,dy)>5*scale)) detachPlayer(pt);
        }
        if (floating.moving && GetCapture()==window) {
            ClientToScreen(window,&pt);
            positionPlayer(pt,false);
            return 0;
        }
        if (pressed.action==mediaGrip && GetCapture()==window) {
            SetCursor(LoadCursor(nullptr,IDC_SIZENS));
            resizeGrip(pt.y);
            return 0;
        }
        if (pressed.action==sidebarGrip && GetCapture()==window) {
            SetCursor(LoadCursor(nullptr,IDC_SIZEWE));
            resizeGrip(pt.x);
            return 0;
        }
        if (pressed.action==mediaSeek && GetCapture()==window) {
            seekAt(pt.x,false);
            return 0;
        }
        if (pressed.action==mediaVolume && GetCapture()==window) {
            mediaVolumeAt(pt.x);
            return 0;
        }
        if (!tracking) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
            TrackMouseEvent(&track);
            tracking = true;
        }
        if (!dragging && (pressed.action==tab || pressed.action==pin) && GetCapture()==window &&
            (std::abs(pt.y-pressPoint.y)>5*scale || std::abs(pt.x-pressPoint.x)>5*scale)) startDrag();
        if (dragging) {
            updateDrag(pt);
            return 0;
        }
        auto target = hit(pt);
        setHot(target);
        SetCursor(LoadCursor(nullptr,target.action==location || target.action==search ? IDC_IBEAM :
                            target.action==sidebarGrip ? IDC_SIZEWE :
                            target.action==mediaGrip ? IDC_SIZENS :
                            target.action==none ? IDC_ARROW : IDC_HAND));
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking = false;
        setHot({});
        return 0;
    case WM_PARENTNOTIFY:
        if (editing!=none && (LOWORD(w)==WM_LBUTTONDOWN || LOWORD(w)==WM_RBUTTONDOWN ||
            LOWORD(w)==WM_MBUTTONDOWN || LOWORD(w)==WM_XBUTTONDOWN)) {
            HWND child = ChildWindowFromPointEx(window,pt,CWP_SKIPINVISIBLE);
            if (child && (child==content || child==pageFade.layer)) hideField();
        }
        break;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
    case WM_NCRBUTTONDOWN:
    case WM_NCMBUTTONDOWN:
    case WM_NCXBUTTONDOWN:
        hideTooltip();
        if (editing!=none) {
            hideField();
            UpdateWindow(window);
        }
        break;
    case WM_MBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_XBUTTONDOWN:
        hideTooltip();
        if (editing!=none && hit(pt).action!=editing) hideField();
        break;
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONDOWN:
        hideTooltip();
        pane.keyboard = {};
        if (landed.action!=none) {
            KillTimer(window,landingTimer);
            invalidateTarget(landed);
            landed = {};
        }
        if (dragging) cancelDrag();
        pressed = hit(pt);
        if (popupTrigger(pressed)) {
            auto action = pressed.action;
            pressed = {};
            if (action==extensionButton) closeExtension();
            else closeToolbarMenu();
            return 0;
        }
        closeToolbarMenu();
        if (flyout && !flyout->settings) closeExtension();
        gripFrame = {};
        if (pressed.action==mediaGrip) {
            if (msg==WM_LBUTTONDBLCLK) {
                pressed = {};
                options.playerHeight = 0;
                saveOptions();
                return 0;
            }
            gripStart = mediaPanel.Height;
        }
        if (pressed.action==sidebarGrip) {
            KillTimer(window,slideTimer);
            slideDuration = 0;
            if (msg==WM_LBUTTONDBLCLK) {
                pressed = {};
                options.sidebarWidth = 0;
                if (prefs.compact) pinTop /= 3;
                prefs.compact = false;
                layout();
                saveOptions();
                return 0;
            }
            stopTabMotion();
            gripStart = sidebar;
        }
        if (pressed.action==mediaVolume) mediaVolumeAt(pt.x);
        if (pressed.action==mediaSeek && player>=0) {
            seekTimeline = tabs[player]->media.timeline;
            seekAt(pt.x,false);
        }
        dragSource = pressed.action==tab ? tabs[pressed.index].get() : nullptr;
        if (editing==homeField && pressed.action==preference && pressed.index==pref::home) {
            pressed = {};
            SetFocus(edit);
            return 0;
        }
        if (pressed.action!=editing && !(editing==search && pressed.action==go)) hideField();
        pressPoint = pt;
        SetCapture(window);
        return 0;
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        hideTooltip();
        if (floating.moving && GetCapture()!=floating.hwnd) dockPlayer();
        cancelDrag();
        return 0;
    case WM_LBUTTONUP: {
        if (floating.moving && GetCapture()==window) {
            ClientToScreen(window,&pt);
            positionPlayer(pt,true);
            cancelDrag();
            return 0;
        }
        if (pressed.action==mediaSeek) {
            seekAt(pt.x,true);
            cancelDrag();
            return 0;
        }
        if (pressed.action==mediaGrip || pressed.action==mediaVolume) {
            if (pressed.action==mediaGrip) resizeGrip(pt.y,true);
            else mediaVolumeAt(pt.x);
            cancelDrag();
            return 0;
        }
        if (pressed.action==sidebarGrip) {
            resizeGrip(pt.x,true);
            cancelDrag();
            return 0;
        }
        if (dragging) {
            finishDrag(dropTarget(pt),pt);
            return 0;
        }
        auto dest = hit(pt);
        auto start = pressed;
        bool same = start.action!=tab || (start.index<int(tabs.size()) && tabs[start.index].get()==dragSource);
        cancelDrag();
        if (same && dest==start) command(dest);
        return 0;
    }
    case WM_MBUTTONUP: {
        auto t = hit(pt);
        if (dragging) return 0;
        if (t.action == tab || t.action == closeTab) command({closeTab,t.index});
        if (t.action == pin) openPin(t.index,true);
        if (t.action == barEntry) open(links[t.index].page,true);
        return 0;
    }
    case WM_NCRBUTTONUP:
        if (w!=HTCAPTION) break;
        ScreenToClient(window,&pt);
        if (full || inSettings() || !prefs.bookmarkBar || pt.y/scale<38 || pt.y/scale>=page.Y || pt.x/scale<sidebar)
            break;
        [[fallthrough]];
    case WM_RBUTTONUP: {
        if (dragging) {
            cancelDrag();
            return 0;
        }
        if (flyout && !flyout->settings) closeExtension();
        auto t = hit(pt);
        if (t.action==none && !full && !inSettings() && prefs.bookmarkBar &&
            pt.x/scale>=sidebar && pt.y/scale>=38 && pt.y/scale<page.Y) t = {bookmarks};
        if (t.action==location || t.action==filter || t.action==search) {
            focusField(t.action);
            ClientToScreen(window,&pt);
            editMenu(pt);
            return 0;
        }
        if (panel==favorites && (t.action==saveEntry || t.action==eraseEntry)) t.action = openEntry;
        if (t.action==fold) {
            if (tabs[t.index]->pinUrl.empty()) t.action = tab;
            else t = {pin,pinIndex(tabs[t.index]->pinUrl)};
        }
        if (t.action==tab || t.action==closeTab || t.action==pin || t.action==memory || t.action==extensionButton ||
            t.action==barEntry || t.action==barFolder || t.action==barMore || t.action==bookmarks ||
            t==Target{importer,-2} || (t.action==openEntry && panel==favorites)) {
            ClientToScreen(window, &pt);
            popup(t, pt);
        }
        return 0;
    }
    case WM_MOUSEWHEEL:
        setHot({});
        ScreenToClient(window, &pt);
        if (!floating.active() && player>=0 && mediaPanel.Contains(pt.x/scale,pt.y/scale)) {
            playerWheel(pt.y/scale,GET_WHEEL_DELTA_WPARAM(w));
            setHot(hit(pt));
            return 0;
        }
        if (panel==settings) {
            scrollSettings(-GET_WHEEL_DELTA_WPARAM(w)*.88f);
            return 0;
        }
        if (panel!=none && (inSettings() || pt.x>=sidebar*scale)) {
            auto a = GET_WHEEL_DELTA_WPARAM(w)>0 ? pageUp : pageDown;
            if (control({a})) hubAction({a});
            return 0;
        }
        if (pt.x < sidebar*scale) {
            scroll(GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1 : -1, pt.y/scale);
            if (dragging) updateDrag(pt);
            return 0;
        }
        break;
    case WM_XBUTTONUP:
        command({GET_XBUTTON_WPARAM(w) == XBUTTON1 ? back : forward});
        return TRUE;
    case WM_TIMER:
        if (w==suggestionTimer) {
            pollSuggestions();
            return 0;
        }
        if (!ready) return 0;
        if (w==gripTimer) {
            if (gripPending) resizeGrip(gripPosition,true);
            return 0;
        }
        if (w==pageTimer) {
            advancePageFade();
            return 0;
        }
        if (w==effectsTimer) {
            advanceEffects();
            return 0;
        }
        if (w==mediaWaitTimer) {
            expireMedia();
            return 0;
        }
        if (w==volumeTimer) {
            bool pending = false;
            for (auto& tab : tabs) if (tab->web && tab->media.rampSteps) {
                advanceVolume(*tab);
                pending |= tab->media.rampSteps!=0;
            }
            if (!pending) KillTimer(window,volumeTimer);
            return 0;
        }
        if (w==settingsTimer) {
            animateSettings();
            return 0;
        }
        if (w==ecoTimer) {
            KillTimer(window,ecoTimer);
            trimPage();
            return 0;
        }
        if (w==trimTimer) {
            finishTrim();
            return 0;
        }
        if (w==restartTimer) {
            resumeStarts();
            return 0;
        }
        if (w==tipTimer) {
            if (tipDue) {
                auto now = GetTickCount64();
                if (now>=tipDue) showTooltip();
                else SetTimer(window,tipTimer,UINT(tipDue-now),nullptr);
            } else revealTooltip();
            return 0;
        }
        if (w==slideTimer) {
            animateSidebar();
            return 0;
        }
        if (w==rowsTimer) {
            if (!rows.start) return 0;
            float t = std::min(1.f,(GetTickCount64()-rows.start)/145.f);
            if (!animations || minimized || t>=1) stopTabMotion();
            else {
                rows.progress = 1-(1-t)*(1-t)*(1-t);
                float top = rows.branch<0 ? tabsY-2 : pinsY;
                invalidate({0,top,sidebar,height-top});
            }
            return 0;
        }
        if (w==dragTimer) {
            if (!dragging) return 0;
            float t = animations ? std::min(1.f,(GetTickCount64()-dropStart)/120.f) : 1;
            dropProgress = 1-(1-t)*(1-t)*(1-t);
            positionPill();
            invalidateDrop(lastDrop);
            invalidateDrop(drop);
            if (t>=1) {
                lastDrop = {};
                KillTimer(window,dragTimer);
            }
            return 0;
        }
        if (w==landingTimer) {
            invalidateTarget(landed);
            if (!animations || GetTickCount64()-landedAt>=360 || !control(landed)) {
                KillTimer(window,landingTimer);
                landed = {};
            }
            return 0;
        }
        if (w==hoverTimer) {
            float t = std::min(1.f,(GetTickCount64()-hoverStart)/105.f);
            hoverProgress = t*(2-t);
            invalidateTarget(hot);
            invalidateTarget(fading);
            if (t>=1) {
                fading = {};
                KillTimer(window,hoverTimer);
            }
        }
        if (w == hubTimer) pollHub();
        if (w == saveTimer) save();
        if (w == dismiss) {
            KillTimer(window, dismiss);
            message.clear();
            redraw();
        }
        if (w == housekeeping) {
            pollUpdates();
            maintain();
            refreshMemory();
            SYSTEMTIME now{};
            GetLocalTime(&now);
            if (!minimized && prefs.landscape && current().page.url.empty() && minute != now.wMinute) {
                minute = now.wMinute;
                invalidate({page.X,page.Y,page.Width,searchBox.Y-page.Y});
            }
        }
        return 0;
    case deferredMessage: drain(); return 0;
    case commandMessage: if (ready) command({Action(w),int(l)}); return 0;
    case WM_CLOSE:
        if (std::any_of(tabs.begin(),tabs.end(),[](auto& t) { return t->pdfRevision; }) &&
            MessageBoxW(window,L"Des modifications de PDF ne sont pas enregistrées. Fermer cette fenêtre et les perdre ?",
                        L"Brume",MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)!=IDYES) {
            if (!installOnExit.file.empty()) available = std::move(installOnExit);
            return 0;
        }
        if (!installOnExit.file.empty()) saveForUpdate();
        cancelDrag();
        closePlayer();
        closeSuggestions();
        closeToolbarMenu();
        closeExtension();
        shutdown();
        DestroyWindow(window);
        return 0;
    case WM_ENDSESSION: if (w) save(); break;
    case WM_DESTROY:
        if (linkDrop) {
            RevokeDragDrop(window);
            linkDrop.Reset();
        }
        wallpaper.update(window,{},false,false);
        closePlayer();
        stopPageFade();
        hideTooltip();
        cancelDrag();
        closeExtension();
        shutdown();
        if (editFont) DeleteObject(editFont);
        if (editBrush) DeleteObject(editBrush);
        if (!onNewWindow) PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(window, msg, w, l);
}

}
