#include "window.h"
#include <algorithm>
#include <cmath>
#include <windowsx.h>

namespace brume {

const Browser::Pane* Browser::paneFor(const Tab& tab) const {
    for (auto& pane : panes) if (pane.tab==&tab) return &pane;
    return nullptr;
}

int Browser::paneIndex(int index) const {
    if (index<0 || index>=int(tabs.size())) return -1;
    auto* pane = paneFor(*tabs[index]);
    return pane ? int(pane-panes.data()) : -1;
}

bool Browser::splitVisible() const {
    return !solo && panes.size()>1 && paneIndex(prefs.active)>=0;
}

bool Browser::shown(const Tab& tab) const {
    return tabs[prefs.active].get()==&tab || (splitVisible() && paneFor(tab));
}

RECT Browser::viewBounds(const Tab& tab) const {
    auto rect = bounds;
    auto* pane = paneFor(tab);
    if (pane && pane->offset && splitVisible()) {
        auto& area = pane->area;
        OffsetRect(&rect,std::lround((area.right-area.left-bounds.right)*pane->offset),
                         std::lround((area.bottom-area.top-bounds.bottom)*pane->offset));
    }
    return rect;
}

POINT Browser::pageOrigin(const Tab& tab) const {
    auto* pane = paneFor(tab);
    if (!pane) return {};
    auto view = viewBounds(tab);
    return {pane->area.left+view.left,pane->area.top+view.top};
}

void Browser::equalizePanes() {
    for (size_t i=0; i<panes.size(); ++i) panes[i].end = float(i+1)/panes.size();
}

void Browser::layoutPanes() {
    bool split = splitVisible();
    int count = int(panes.size());
    int span = stacked ? bounds.bottom : bounds.right;
    if (!count || span<=0) return;
    int dpi = GetDpiForWindow(window);
    int gap = std::min(MulDiv(8,dpi,96),span/(2*count));
    int minimum = std::min(MulDiv(72,dpi,96),(span+gap)/count-gap);
    int start = 0;
    for (int i=0; i<count; ++i) {
        auto& pane = panes[i];
        auto& t = *pane.tab;
        auto& area = pane.area;
        area = bounds;
        if (split) {
            int next = std::lround((span+gap)*pane.end);
            next = std::clamp(next,start+minimum+gap,span+gap-(count-i-1)*(minimum+gap));
            if (stacked) {
                area.top = start;
                area.bottom = next-gap;
            } else {
                area.left = start;
                area.right = next-gap;
            }
            start = next;
        }
        bool show = shown(t) && !covered && !minimized;
        SetWindowPos(pane.host,nullptr,area.left,area.top,area.right-area.left,area.bottom-area.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        if (show && t.controller) {
            if (trimming==t.view) finishTrim();
            // Only the parent clips the page. The document keeps the entire browser viewport.
            t.controller->put_Bounds(viewBounds(t));
            t.controller->NotifyParentWindowPositionChanged();
        }
    }
    if (split) InvalidateRect(content,nullptr,FALSE);
}

void Browser::dragPane(int index,int position) {
    if (!splitVisible() || index<0 || index+1>=int(panes.size())) return;
    auto& pane = panes[index];
    auto& a = pane.area;
    auto& b = panes[index+1].area;
    int gap = stacked ? b.top-a.bottom : b.left-a.right;
    int span = stacked ? bounds.bottom : bounds.right;
    int start = stacked ? a.top : a.left;
    int stop = stacked ? b.bottom : b.right;
    int minimum = std::min(MulDiv(72,GetDpiForWindow(window),96),(stop-start-gap)/2);
    if (span<=0 || minimum<0) return;
    int next = std::clamp(position+gap/2,start+minimum+gap,stop-minimum);
    pane.end = float(next)/(span+gap);
    layoutPanes();
}

void Browser::displayPages() {
    if ((!splitVisible() || minimized || covered) && GetCapture()==content) ReleaseCapture();
    if (!panes.empty()) layoutPanes();
    if (splitVisible()) for (auto& t : tabs)
        if (shown(*t) && !t->live() && !t->failed) load(*t);
    display(current());
    for (auto& pane : panes) if (pane.tab!=&current()) display(*pane.tab);
}

bool Browser::attachPane(Tab& tab,bool first) {
    if (paneFor(tab)) return true;
    auto host = CreateWindowExW(0,L"STATIC",nullptr,WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | SS_BLACKRECT,
                                0,0,bounds.right,bounds.bottom,content,nullptr,GetModuleHandle(nullptr),nullptr);
    if (!host) return false;
    if (tab.controller && FAILED(tab.controller->put_ParentWindow(host))) {
        DestroyWindow(host);
        return false;
    }
    panes.insert(first ? panes.begin() : panes.end(),Pane{&tab,host});
    return true;
}

bool Browser::detachPanes(int first,int end) {
    if (panes.empty()) return true;
    auto leaving = [&](const Pane& pane) {
        for (int i=first; i<end; ++i) if (tabs[i].get()==pane.tab) return true;
        return false;
    };
    auto removed = std::count_if(panes.begin(),panes.end(),leaving);
    if (!removed) return true;
    if (GetCapture()==content) ReleaseCapture();
    bool all = int(panes.size())-removed<2;
    for (auto& pane : panes) {
        auto& ctrl = pane.tab->controller;
        if ((!all && !leaving(pane)) || !ctrl) continue;
        if (FAILED(ctrl->put_ParentWindow(content))) {
            for (auto& previous : panes) {
                if (&previous==&pane) break;
                if ((all || leaving(previous)) && previous.tab->controller)
                    previous.tab->controller->put_ParentWindow(previous.host);
            }
            notify(L"Impossible de détacher ce volet");
            return false;
        }
    }
    std::vector<Tab*> detached;
    std::erase_if(panes,[&](const Pane& pane) {
        if (!all && !leaving(pane)) return false;
        detached.push_back(pane.tab);
        DestroyWindow(pane.host);
        return true;
    });
    equalizePanes();
    for (auto* tab : detached) display(*tab);
    return true;
}

void Browser::split(int index,bool stack,bool first) {
    if (index<0 || index>=int(tabs.size()) || (index==prefs.active && !splitVisible())) return;
    auto& other = *tabs[index];
    if (current().page.url.empty() || other.page.url.empty())
        return notify(L"Ouvre une page dans chaque onglet");
    if (GetCapture()==content) ReleaseCapture();
    if (!paneFor(current()) && !paneFor(other) && !detachPanes(0,int(tabs.size()))) return;
    if (!attachPane(current(),false) || !attachPane(other,first)) {
        if (panes.size()==1) endSplit();
        return notify(L"Impossible d’afficher ces onglets ensemble");
    }
    stacked = stack;
    equalizePanes();
    current().failed = other.failed = false;
    displayPages();
    maintain();
    redraw(true);
}

void Browser::removePane(int index) {
    int pos = paneIndex(index);
    if (pos<0 || panes.size()<2) return;
    auto* next = panes[(pos+1)%panes.size()].tab;
    if (!detachPanes(index,index+1)) return;
    if (index==prefs.active) {
        for (int i=0; i<int(tabs.size()); ++i) if (tabs[i].get()==next) return select(i);
    }
    displayPages();
    redraw(true);
}

void Browser::endSplit() {
    if (!detachPanes(0,int(tabs.size()))) return;
    redraw(true);
}

void Browser::swapPane(int index) {
    int pos = paneIndex(index);
    if (pos<0 || panes.size()<2) return;
    if (GetCapture()==content) ReleaseCapture();
    auto& a = panes[pos];
    auto& b = panes[(pos+1)%panes.size()];
    std::swap(a,b);
    std::swap(a.end,b.end);
    layoutPanes();
}

void Browser::flipPane(int index) {
    int pos = paneIndex(index);
    if (pos<0) return;
    offsetPane(pos,panes[pos].farEdge ? 0.f : 1.f);
}

void Browser::offsetPane(int index,float offset) {
    auto& pane = panes[index];
    pane.offset = std::clamp(offset,0.f,1.f);
    pane.farEdge = pane.offset>=.5f;
    if (splitVisible() && pane.tab->controller) pane.tab->controller->put_Bounds(viewBounds(*pane.tab));
}

void Browser::soloPane(bool value) {
    if (solo==value) return;
    solo = value;
    if (!panes.empty()) displayPages();
}

LRESULT CALLBACK Window::paneProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data) {
    auto& self = *reinterpret_cast<Window*>(data);
    if (msg==WM_CAPTURECHANGED || msg==WM_CANCELMODE || !self.ready || !self.splitVisible()) {
        bool captured = self.paneGrip>=0;
        self.paneGrip = -1;
        if (captured && GetCapture()==hwnd && msg!=WM_CAPTURECHANGED) ReleaseCapture();
        return DefSubclassProc(hwnd,msg,w,l);
    }
    int pos = self.stacked ? GET_Y_LPARAM(l) : GET_X_LPARAM(l);
    auto cursor = [&] { SetCursor(LoadCursor(nullptr,self.stacked ? IDC_SIZENS : IDC_SIZEWE)); };
    switch (msg) {
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_SETCURSOR:
        if (HWND(w)!=hwnd) break;
        cursor();
        return TRUE;
    case WM_LBUTTONDBLCLK:
        self.equalizePanes();
        self.layoutPanes();
        return 0;
    case WM_RBUTTONDOWN:
    case WM_LBUTTONDOWN:
        if (GetCapture()==hwnd) return 0;
        for (int i=0; i+1<int(self.panes.size()); ++i) {
            auto& a = self.panes[i].area;
            auto& b = self.panes[i+1].area;
            if (pos<(self.stacked ? a.bottom : a.right) || pos>=(self.stacked ? b.top : b.left)) continue;
            if (msg==WM_RBUTTONDOWN) {
                self.paneGrip = self.paneIndex(self.prefs.active);
                self.pressPoint = {GET_X_LPARAM(l),GET_Y_LPARAM(l)};
                self.gripStart = self.panes[self.paneGrip].offset;
            } else {
                self.paneGrip = i;
                self.gripStart = -1;
            }
            SetCapture(hwnd);
            break;
        }
        return 0;
    case WM_MOUSEMOVE:
    case WM_RBUTTONUP:
    case WM_LBUTTONUP:
        if (self.paneGrip>=0 && self.paneGrip<int(self.panes.size()) && GetCapture()==hwnd) {
            bool pan = self.gripStart>=0;
            if ((pan && msg==WM_LBUTTONUP) || (!pan && msg==WM_RBUTTONUP)) return 0;
            if (pan) {
                SetCursor(LoadCursor(nullptr,IDC_SIZEALL));
                auto& area = self.panes[self.paneGrip].area;
                int range = self.stacked ? self.bounds.bottom-area.bottom+area.top :
                                           self.bounds.right-area.right+area.left;
                int start = self.stacked ? self.pressPoint.y : self.pressPoint.x;
                if (range>0) self.offsetPane(self.paneGrip,self.gripStart+float(start-pos)/range);
            } else {
                cursor();
                self.dragPane(self.paneGrip,pos);
            }
        }
        if (msg!=WM_MOUSEMOVE && GetCapture()==hwnd) ReleaseCapture();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(hwnd,&ps);
        {
            using namespace Gdiplus;
            Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            SolidBrush surface(Color(0xff2c2c2c));
            g.FillRectangle(&surface,0,0,int(self.bounds.right),int(self.bounds.bottom));
            Pen grip(Color(0xffa3a3a3),2*self.scale);
            grip.SetLineCap(LineCapRound,LineCapRound,DashCapFlat);
            for (size_t i=1; i<self.panes.size(); ++i) {
                auto& a = self.panes[i-1].area;
                auto& b = self.panes[i].area;
                float x = (a.right+b.left)*.5f, y = (a.bottom+b.top)*.5f;
                float r = 14*self.scale;
                if (self.stacked) g.DrawLine(&grip,x-r,y,x+r,y);
                else g.DrawLine(&grip,x,y-r,x,y+r);
            }
        }
        EndPaint(hwnd,&ps);
        return 0;
    }
    }
    return DefSubclassProc(hwnd,msg,w,l);
}
}
