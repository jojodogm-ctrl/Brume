#include "window.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <shlwapi.h>
#include <algorithm>
#include <cmath>

namespace brume {
namespace {
std::wstring destination(const Page& page) {
    if (page.url.empty()) return page.title;
    auto host = hostName(page.url);
    if (host.starts_with(L"www.")) host.erase(0,4);
    return host;
}
}

Icon Window::suggestionIcon(const std::wstring& url) const {
    if (auto icon = iconFor(url)) return icon;
    auto origin = [](std::wstring_view value) {
        auto start = value.find(L"://");
        if (start==value.npos) return std::wstring_view{};
        return value.substr(0,value.find_first_of(L"/?#",start+3));
    };
    auto site = origin(url);
    if (site.empty()) return {};
    for (const auto& tab : tabs)
        if (tab->icon && origin(tab->page.url)==site) return tab->icon;
    for (const auto& [key,icon] : icons)
        if (origin(key)==site) return icon;
    return {};
}

void Window::suggest(bool initial) {
    auto& menu = suggestions;
    std::wstring input;
    if (initial) {
        menu.sources.clear();
        std::vector<Page> visits;
        if (options[pref::record]) {
            for (auto& visit : library.search(false,{},0,200)) {
                auto terms = searchTerms(visit.page.url);
                if (!terms.empty()) menu.sources.push_back({{},std::move(terms)});
                else visits.push_back(std::move(visit.page));
            }
        }
        menu.sources.insert(menu.sources.end(),prefs.pins.begin(),prefs.pins.end());
        for (auto& bookmark : library.search(true,{},0,100)) menu.sources.push_back(std::move(bookmark.page));
        menu.sources.insert(menu.sources.end(),{
            {L"https://www.youtube.com/",L"YouTube"},{L"https://music.youtube.com/",L"YouTube Music"},
            {L"https://www.google.com/",L"Google"},{L"https://github.com/",L"GitHub"},
            {L"https://fr.wikipedia.org/",L"Wikipédia"},{L"https://www.twitch.tv/",L"Twitch"},
            {L"https://open.spotify.com/",L"Spotify"},{L"https://www.reddit.com/",L"Reddit"}
        });
        menu.sources.insert(menu.sources.end(),visits.begin(),visits.end());
    } else {
        input.resize(GetWindowTextLength(edit)+1);
        input.resize(GetWindowText(edit,input.data(),int(input.size())));
    }

    menu.rows.clear();
    menu.selected = menu.hover = menu.pressed = -1;
    std::vector<const Page*> matches[3];
    for (const auto& page : menu.sources) {
        if (input.empty()) {
            matches[0].push_back(&page);
            continue;
        }
        auto name = destination(page);
        auto prefix = [&](const std::wstring& text) {
            return !_wcsnicmp(text.c_str(),input.c_str(),input.size());
        };
        if (!page.url.empty() && prefix(name)) matches[0].push_back(&page);
        else if (prefix(page.title) || prefix(page.url)) matches[1].push_back(&page);
        else if (StrStrIW(page.title.c_str(),input.c_str()) || StrStrIW(page.url.c_str(),input.c_str()))
            matches[2].push_back(&page);
    }
    for (const auto& group : matches) {
        for (const auto* page : group) {
            if (menu.rows.size()==3) break;
            auto name = destination(*page);
            if (name.empty()) continue;
            if (std::none_of(menu.rows.begin(),menu.rows.end(),[&](const Page& row) {
                    return !_wcsicmp(destination(row).c_str(),name.c_str());
                })) menu.rows.push_back(*page);
        }
    }
    if (!input.empty() && menu.rows.size()<3 && !isWebUrl(input) &&
        std::none_of(menu.rows.begin(),menu.rows.end(),[&](const Page& row) {
            return row.url.empty() && !_wcsicmp(row.title.c_str(),input.c_str());
        })) menu.rows.push_back({{},input});
    if (menu.rows.empty()) {
        if (menu.hwnd) DestroyWindow(menu.hwnd);
        return;
    }
    if (!menu.hwnd) {
        menu.hwnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP,
                                    0,0,0,0,window,nullptr,GetModuleHandle(nullptr),nullptr);
        if (!menu.hwnd) return;
        SetWindowSubclass(menu.hwnd,suggestionProc,1,DWORD_PTR(this));
        auto corner = DWMWCP_ROUNDSMALL;
        COLORREF border = RGB(72,73,76);
        DwmSetWindowAttribute(menu.hwnd,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
        DwmSetWindowAttribute(menu.hwnd,DWMWA_BORDER_COLOR,&border,sizeof(border));
    }
    positionSuggestions();
    InvalidateRect(menu.hwnd,nullptr,FALSE);
}

void Window::completeHost() {
    if (suggestions.rows.empty()) return;
    const auto& page = suggestions.rows.front();
    if (page.url.empty()) return;
    auto host = destination(page);
    if (page.url!=L"https://"+host+L"/" && page.url!=L"https://www."+host+L"/") return;
    DWORD start=0, end=0;
    SendMessage(edit,EM_GETSEL,WPARAM(&start),LPARAM(&end));
    if (start!=end || end<2 || end>=host.size() || int(end)!=GetWindowTextLength(edit)) return;
    std::wstring prefix(end+1,L'\0');
    GetWindowText(edit,prefix.data(),int(prefix.size()));
    if (_wcsnicmp(host.c_str(),prefix.c_str(),end)) return;
    suggestions.completing = true;
    SendMessage(edit,EM_REPLACESEL,FALSE,LPARAM(host.c_str()+end));
    SendMessage(edit,EM_SETSEL,end,-1);
    suggestions.completing = false;
}

void Window::positionSuggestions() {
    if (!suggestions.hwnd) return;
    auto rect = pixels(urlBox,scale);
    POINT pt{rect.left,rect.bottom+std::lround(4*scale)};
    ClientToScreen(window,&pt);
    int h = std::lround((suggestions.rows.size()*urlBox.Height+8)*scale);
    SetWindowPos(suggestions.hwnd,HWND_TOP,pt.x,pt.y,rect.right-rect.left,h,SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void Window::closeSuggestions() {
    if (suggestions.hwnd) DestroyWindow(suggestions.hwnd);
    suggestions = {};
}

void Window::chooseSuggestion(int index, bool complete) {
    if (index<0 || index>=int(suggestions.rows.size())) return;
    auto page = suggestions.rows[index];
    auto text = page.url.empty() ? page.title : page.url;
    SetWindowText(edit,text.c_str());
    SendMessage(edit,EM_SETSEL,text.size(),text.size());
    if (!complete) submit();
}

bool Window::suggestionKey(UINT key) {
    auto& menu = suggestions;
    if (!menu.hwnd || GetKeyState(VK_CONTROL)<0 || GetKeyState(VK_MENU)<0) return false;
    int count = int(menu.rows.size());
    if (key==VK_UP || key==VK_DOWN) {
        int next = menu.selected+(key==VK_UP ? -1 : 1);
        menu.selected = next<0 ? count-1 : next%count;
        menu.hover = -1;
        InvalidateRect(menu.hwnd,nullptr,FALSE);
        return true;
    }
    if (key==VK_RETURN && menu.selected>=0) {
        chooseSuggestion(menu.selected,false);
        return true;
    }
    if (key==VK_TAB) {
        chooseSuggestion(std::max(0,menu.selected),true);
        return true;
    }
    return false;
}

LRESULT CALLBACK Window::suggestionProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    auto owner = reinterpret_cast<Window*>(data);
    auto& menu = owner->suggestions;
    auto hit = [&]() {
        RECT area{};
        GetClientRect(hwnd,&area);
        POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        int index = int(std::floor((pt.y/owner->scale-4)/owner->urlBox.Height));
        return PtInRect(&area,pt) && index>=0 && index<int(menu.rows.size()) ? index : -1;
    };
    switch (msg) {
    case WM_NCHITTEST: return HTCLIENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PRINTCLIENT:
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc = msg==WM_PAINT ? BeginPaint(hwnd,&ps) : HDC(w);
        RECT r{};
        GetClientRect(hwnd,&r);
        Gdiplus::Bitmap buffer(r.right,r.bottom,PixelFormat32bppPARGB);
        {
            Gdiplus::Graphics g(&buffer);
            g.ScaleTransform(owner->scale,owner->scale);
            owner->drawSuggestions(g);
        }
        Gdiplus::Graphics(dc).DrawImage(&buffer,0,0,int(r.right),int(r.bottom));
        if (msg==WM_PAINT) EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE: {
        int index = msg==WM_MOUSELEAVE ? -1 : hit();
        if (menu.hover!=index) {
            menu.hover = index;
            InvalidateRect(hwnd,nullptr,FALSE);
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
            if (msg==WM_MOUSEMOVE) TrackMouseEvent(&track);
        }
        SetCursor(LoadCursor(nullptr,index<0 ? IDC_ARROW : IDC_HAND));
        return 0;
    }
    case WM_LBUTTONDOWN:
        menu.pressed = hit();
        SetCapture(hwnd);
        return 0;
    case WM_LBUTTONUP: {
        int row = menu.pressed;
        if (GetCapture()==hwnd) ReleaseCapture();
        if (row>=0 && row==hit()) owner->chooseSuggestion(row,false);
        return 0;
    }
    case WM_CAPTURECHANGED: menu.pressed = -1; return 0;
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd,suggestionProc,id);
        menu.hwnd = nullptr;
        break;
    }
    return DefSubclassProc(hwnd,msg,w,l);
}
}
