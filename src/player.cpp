#include "window.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace brume {
using enum Action;
constexpr UINT refreshPlayer = WM_APP+7;

void Window::playerWheel(float y,int delta) {
    if (player<0 || player>=int(tabs.size())) return;
    auto& t = *tabs[player];
    if (playerLayout.listY>0 && y>=mediaPanel.Y+playerLayout.listY-queueHeader) {
        auto& media = t.media;
        int step = delta/WHEEL_DELTA;
        if (!step) step = (delta>0)-(delta<0);
        if (!playerLayout.rows || media.queueUntil) return;
        int top = std::clamp(media.queueTop-step,0,playerLayout.maxTop);
        bool earlier = step>0 && top==0 && media.queueTop==0;
        if (((step<0 && top+4>=playerLayout.maxTop) || earlier) && !media.moreUntil && media.music && t.web) {
            auto command = (earlier ? L"brume:media:earlier:" : L"brume:media:more:")+std::to_wstring(media.queueVersion);
            if (SUCCEEDED(t.web->PostWebMessageAsString(command.c_str()))) {
                media.moreUntil = GetTickCount64()+3200;
                mediaChanged(t,false);
            }
        }
        if (top!=media.queueTop) {
            media.queueTop = top;
            recalculate();
            invalidatePlayer();
        }
        return;
    }
    if (t.web && t.media.volume>=0) {
        int step = delta>0 ? 5 : -5;
        setVolume(t,std::clamp(t.media.volume+step,0,100));
    }
}

void Window::invalidatePlayer() {
    if (!floating.active()) return invalidate(mediaPanel);
    if (!floating.drawPending) floating.drawPending = PostMessage(floating.hwnd,refreshPlayer,0,0);
}

void Window::paintFloatingPlayer() {
    auto& f = floating;
    SIZE size{std::lround(f.extent.Width*f.factor),std::lround(f.extent.Height*f.factor)};
    if (!f.render(f.factor,size,[&](Gdiplus::Graphics& g) {
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        drawPlayer(g);
    })) return dockPlayer();
    f.present(f.position,255);
}

void Window::detachPlayer(POINT cursor) {
    if (player<0 || pressed.index!=int(tabs[player]->view) || slideDuration || floating.hwnd) return;
    auto& f = floating;
    f.extent = {mediaPanel.Width,mediaPanel.Height};
    f.grip = {pressPoint.x/scale-mediaPanel.X,pressPoint.y/scale-mediaPanel.Y};
    f.factor = scale;
    f.density = scale/GetDpiForWindow(window);
    ClientToScreen(window,&cursor);
    f.position = {cursor.x-std::lround(f.grip.X*scale),cursor.y-std::lround(f.grip.Y*scale)};
    f.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,L"STATIC",L"Brume · Lecteur",
                            WS_POPUP | SS_NOTIFY,f.position.x,f.position.y,1,1,nullptr,nullptr,GetModuleHandle(nullptr),nullptr);
    if (!f.hwnd || !SetWindowSubclass(f.hwnd,playerProc,1,DWORD_PTR(this))) return closePlayer();
    f.factor = f.density*GetDpiForWindow(f.hwnd);
    f.moving = true;
    setHot({});
    playerMotion = {};
    playerMotion.view = tabs[player]->view;
    playerMotion.opacity = 1;
    redraw();
    if (f.active()) paintFloatingPlayer();
}

void Window::positionPlayer(POINT cursor,bool drop) {
    auto& f = floating;
    if (!f.active()) return;
    if (drop) {
        f.moving = false;
        RECT client{};
        GetClientRect(window,&client);
        MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&client),2);
        if (!minimized && IsWindowVisible(window) && PtInRect(&client,cursor)) return dockPlayer();
    }
    f.position = {cursor.x-std::lround(f.grip.X*f.factor),cursor.y-std::lround(f.grip.Y*f.factor)};
    if (drop) {
        MONITORINFO info{sizeof(info),{},{},0};
        if (GetMonitorInfo(MonitorFromPoint(cursor,MONITOR_DEFAULTTONULL),&info)) {
            auto r = info.rcWork;
            f.position.x = std::clamp(f.position.x,r.left,std::max(r.left,r.right-f.size.cx));
            f.position.y = std::clamp(f.position.y,r.top,std::max(r.top,r.bottom-f.size.cy));
        }
    }
    SetWindowPos(f.hwnd,HWND_TOPMOST,f.position.x,f.position.y,0,0,SWP_NOACTIVATE | SWP_NOSIZE);
}

void Window::closePlayer() {
    if (floating.hwnd) {
        if (GetCapture()==floating.hwnd) ReleaseCapture();
        RemoveWindowSubclass(floating.hwnd,playerProc,1);
        floating.close();
    }
    floating = {};
}

void Window::dockPlayer() {
    auto& f = floating;
    if (!f.active()) return;
    f.moving = false;
    if (GetCapture()==f.hwnd) ReleaseCapture();
    f.start = GetTickCount64();
    f.origin = f.position;
    f.controls.clear();
    playerMotion = {};
    bool animate = animations && !minimized && !full && !inSettings() && IsWindowVisible(window);
    if (!animate || !SetTimer(f.hwnd,1,15,nullptr)) closePlayer();
    if (options[pref::hideSidebar]) togglePaneVisibility();
    redraw(true);
}

LRESULT CALLBACK Window::playerProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto& self = *reinterpret_cast<Window*>(data);
    auto& f = self.floating;
    if (msg==WM_ERASEBKGND) return 1;
    if (msg==refreshPlayer) {
        f.drawPending = false;
        if (f.active()) self.paintFloatingPlayer();
        return 0;
    }
    if (msg==WM_TIMER && f.start) {
        float t = self.progressSince(f.start,205);
        if (t>=1 || self.minimized || self.full || self.inSettings()) {
            self.closePlayer();
            return 0;
        }
        if (self.mediaPanel.IsEmptyArea()) return 0;
        auto box = pixels(self.mediaPanel,self.scale);
        POINT dest{box.left+(box.right-box.left-f.size.cx)/2,box.top+(box.bottom-box.top-f.size.cy)/2};
        ClientToScreen(self.window,&dest);
        auto blend = [t](LONG a,LONG b) { return a+std::lround((b-a)*t); };
        POINT at{blend(f.origin.x,dest.x),blend(f.origin.y,dest.y)};
        f.present(at,BYTE(255*(1-t)));
        return 0;
    }
    if (msg==WM_CLOSE) {
        self.dockPlayer();
        return 0;
    }
    if (!f.active()) return DefSubclassProc(hwnd,msg,w,l);
    POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    auto hit = [&]() -> Target {
        for (auto it=f.controls.rbegin();it!=f.controls.rend();++it)
            if (it->box.Contains(pt.x/f.factor,pt.y/f.factor)) return it->target;
        return {};
    };
    auto& down = self.pressed;
    switch (msg) {
    case WM_DPICHANGED: {
        auto& suggested = *reinterpret_cast<RECT*>(l);
        f.factor = f.density*LOWORD(w);
        f.position = {suggested.left,suggested.top};
        self.playerMotion.previous.reset();
        self.invalidatePlayer();
        return 0;
    }
    case WM_DISPLAYCHANGE:
        if (!MonitorFromWindow(hwnd,MONITOR_DEFAULTTONULL)) self.dockPlayer();
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursor(nullptr,f.moving || f.hover.action==mediaGrip ? IDC_SIZEALL : IDC_HAND));
        return TRUE;
    case WM_LBUTTONDOWN:
        f.press = pt;
        f.grip = {pt.x/f.factor,pt.y/f.factor};
        down = hit();
        SetCapture(hwnd);
        if (down.action==mediaSeek && self.player>=0) {
            self.seekTimeline = self.tabs[self.player]->media.timeline;
            self.seekAt(pt.x,false);
        } else if (down.action==mediaVolume) self.mediaVolumeAt(pt.x);
        return 0;
    case WM_MOUSEMOVE: {
        if (GetCapture()==hwnd) {
            if (down.action==mediaSeek) self.seekAt(pt.x,false);
            else if (down.action==mediaVolume) self.mediaVolumeAt(pt.x);
            else if (down.action==mediaGrip || down.action==mediaOpen || down.action==none ||
                     (down.action==mediaToggle && f.extent.Height<50)) {
                if (f.moving || std::abs(pt.x-f.press.x)>4*f.factor || std::abs(pt.y-f.press.y)>4*f.factor) {
                    f.moving = true;
                    ClientToScreen(hwnd,&pt);
                    self.positionPlayer(pt,false);
                }
            }
            return 0;
        }
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
        TrackMouseEvent(&track);
        auto target = hit();
        if (target!=f.hover) {
            f.hover = target;
            self.invalidatePlayer();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        f.hover = {};
        self.invalidatePlayer();
        return 0;
    case WM_LBUTTONUP: {
        if (GetCapture()!=hwnd) return 0;
        auto target = down;
        bool moving = f.moving;
        if (moving) ClientToScreen(hwnd,&pt);
        else if (target.action==mediaSeek) self.seekAt(pt.x,true);
        else if (target.action==mediaVolume) self.mediaVolumeAt(pt.x);
        ReleaseCapture();
        if (moving) self.positionPlayer(pt,true);
        else if (target==hit()) {
            if (target.action==mediaDismiss) self.dockPlayer();
            else {
                if (target.action==mediaOpen || target.action==mediaPreview) {
                    if (self.minimized) ShowWindow(self.window,SW_RESTORE);
                    SetForegroundWindow(self.window);
                }
                self.mediaAction(target);
            }
        }
        return 0;
    }
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        f.moving = false;
        self.cancelDrag();
        return 0;
    case WM_MOUSEWHEEL:
        ScreenToClient(hwnd,&pt);
        self.playerWheel(pt.y/f.factor,GET_WHEEL_DELTA_WPARAM(w));
        return 0;
    case WM_KEYDOWN:
        if (w==VK_ESCAPE) self.dockPlayer();
        return 0;
    }
    return DefSubclassProc(hwnd,msg,w,l);
}
}
