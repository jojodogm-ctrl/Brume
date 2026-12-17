#include "window.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <shlwapi.h>
#include <winhttp.h>
#include <yyjson.h>
#include <thread>
#include <algorithm>
#include <cmath>

namespace brume {
namespace {
bool searchPhrase(const std::wstring& text) {
    if (text.size()<2 || text.size()>80 || !IsCharAlphaW(text.front())) return false;
    size_t run = 0;
    for (auto c : text) {
        if (c==L' ') run = 0;
        else if ((!IsCharAlphaNumericW(c) && c!=L'\'' && c!=L'-') || ++run>24) return false;
    }
    return true;
}

std::vector<std::wstring> predictions(const std::wstring& query) {
    wchar_t escaped[1024];
    DWORD length = std::size(escaped);
    if (FAILED(UrlEscapeW(query.c_str(),escaped,&length,URL_ESCAPE_AS_UTF8 | URL_ESCAPE_SEGMENT_ONLY))) return {};
    using Handle = std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
    Handle session(WinHttpOpen(L"Brume",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0),WinHttpCloseHandle);
    if (!session) return {};
    WinHttpSetTimeouts(session.get(),1500,1500,1500,1800);
    Handle host(WinHttpConnect(session.get(),L"suggestqueries.google.com",INTERNET_DEFAULT_HTTPS_PORT,0),WinHttpCloseHandle);
    if (!host) return {};
    auto path = std::wstring(L"/complete/search?client=firefox&hl=fr&oe=utf-8&q=")+escaped;
    Handle request(WinHttpOpenRequest(host.get(),L"GET",path.c_str(),nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE),
                   WinHttpCloseHandle);
    DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
    if (!request || !WinHttpSetOption(request.get(),WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled)) ||
        !WinHttpSendRequest(request.get(),nullptr,0,nullptr,0,0,0) || !WinHttpReceiveResponse(request.get(),nullptr))
        return {};
    DWORD status = 0, bytes = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                             nullptr,&status,&bytes,nullptr) || status!=200) return {};
    std::string json;
    char buffer[4096];
    do {
        if (!WinHttpReadData(request.get(),buffer,sizeof(buffer),&bytes) || json.size()+bytes>65536) return {};
        json.append(buffer,bytes);
    } while (bytes);
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> doc(yyjson_read(json.data(),json.size(),0),yyjson_doc_free);
    if (!doc) return {};
    std::vector<std::wstring> result;
    auto list = yyjson_arr_get(yyjson_doc_get_root(doc.get()),1);
    size_t i,count;
    yyjson_val* item;
    yyjson_arr_foreach(list,i,count,item) {
        if (!yyjson_is_str(item) || yyjson_get_len(item)>360) continue;
        wchar_t value[120];
        int n = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,yyjson_get_str(item),int(yyjson_get_len(item)),value,120);
        std::wstring text(value,n);
        if (searchPhrase(text) && _wcsicmp(text.c_str(),query.c_str())) result.push_back(std::move(text));
        if (result.size()==5) break;
    }
    return result;
}

std::wstring destination(const Page& page) {
    if (page.url.empty()) return page.title;
    auto host = hostName(page.url);
    if (host.starts_with(L"www.")) host.erase(0,4);
    return host;
}

std::wstring words(std::wstring text) {
    if (text.empty()) return {};
    std::wstring decomposed(text.size()*3,L'\0');
    int n = FoldStringW(MAP_COMPOSITE,text.data(),int(text.size()),decomposed.data(),int(decomposed.size()));
    if (n>0) text.assign(decomposed.data(),n);
    CharLowerBuffW(text.data(),DWORD(text.size()));
    size_t end = 0;
    for (auto c : text) {
        if (c>=0x300 && c<=0x36f) continue;
        if (IsCharAlphaNumericW(c)) text[end++] = c;
        else if (end && text[end-1]!=L' ') text[end++] = L' ';
    }
    if (end && text[end-1]==L' ') --end;
    text.resize(end);
    return text;
}

bool nearPrefix(std::wstring_view word,std::wstring_view input) {
    if (input.size()<4 || input.size()>40 || word.size()+1<input.size() || word.front()!=input.front()) return false;
    size_t i = 0;
    while (i<word.size() && i<input.size() && word[i]==input[i]) ++i;
    if (i==input.size()) return true;
    word.remove_prefix(i);
    input.remove_prefix(i);
    return word.starts_with(input.substr(1)) || (!word.empty() &&
        (word.substr(1).starts_with(input) || word.substr(1).starts_with(input.substr(1)) ||
         (word.size()>1 && input.size()>1 && word[0]==input[1] && word[1]==input[0] &&
          word.substr(2).starts_with(input.substr(2)))));
}

int relevance(std::wstring_view host, std::wstring_view title, std::wstring_view fields,
              std::wstring_view query) {
    if (query.empty()) return 0;
    if (host==query || title==query) return 100;
    if (host.starts_with(query)) return 90;
    if (title.starts_with(query)) return 83;
    if (fields.find(query)!=fields.npos && query.size()>2) return 64;
    int score = 75;
    while (!query.empty()) {
        auto term = query.substr(0,query.find(L' '));
        auto rest = fields;
        int best = 0;
        while (!rest.empty()) {
            auto word = rest.substr(0,rest.find(L' '));
            if (word.starts_with(term)) { best = 75; break; }
            if (nearPrefix(word,term)) best = 35;
            rest.remove_prefix(std::min(rest.size(),word.size()+1));
        }
        if (!best) return 0;
        score = std::min(score,best);
        query.remove_prefix(std::min(query.size(),term.size()+1));
    }
    return score;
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
    if (initial) {
        menu.sources.clear();
        menu.input.clear();
        auto add = [&](Page page,int priority) {
            if (isSensitiveUrl(page.url)) return;
            auto host = page.url.empty() ? std::wstring{} : words(destination(page));
            auto title = words(page.title);
            auto url = page.url.substr(0,page.url.find_first_of(L"?#"));
            auto slash = url.find(L'/',8);
            auto fields = title+L" "+host;
            if (slash!=url.npos) fields += L" "+words(url.substr(slash+1,256));
            menu.sources.push_back({std::move(page),std::move(host),std::move(title),std::move(fields),priority});
        };
        std::vector<Page> visits;
        if (options[pref::record]) {
            for (auto& visit : library.search(false,{},0,1500)) {
                auto terms = searchTerms(visit.page.url);
                if (!terms.empty()) add({{},std::move(terms)},6);
                else visits.push_back(std::move(visit.page));
            }
        }
        for (auto& page : prefs.pins) add(page,8);
        for (auto& bookmark : library.search(true,{},0,500)) add(std::move(bookmark.page),7);
        for (auto& t : tabs)
            if (!t->opener && isWebUrl(t->page.url) && searchTerms(t->page.url).empty()) add(t->page,4);
        for (const auto& page : std::initializer_list<Page>{
            {L"https://www.youtube.com/",L"YouTube"},{L"https://music.youtube.com/",L"YouTube Music"},
            {L"https://www.google.com/",L"Google"},{L"https://github.com/",L"GitHub"},
            {L"https://fr.wikipedia.org/",L"Wikipédia"},{L"https://www.twitch.tv/",L"Twitch"},
            {L"https://open.spotify.com/",L"Spotify"},{L"https://www.reddit.com/",L"Reddit"},
            {L"https://www.deezer.com/",L"Deezer"},{L"https://www.tiktok.com/",L"TikTok"},
            {L"https://mail.google.com/",L"Gmail"},{L"https://maps.google.com/",L"Google Maps"},
            {L"https://www.instagram.com/",L"Instagram"},{L"https://www.netflix.com/",L"Netflix"}})
            add(page,3);
        for (auto& page : visits) add(std::move(page),2);
    } else {
        menu.input.resize(GetWindowTextLength(edit)+1);
        menu.input.resize(GetWindowText(edit,menu.input.data(),int(menu.input.size())));
    }
    const auto& input = menu.input;
    auto query = words(input);
    menu.rows.clear();
    menu.selected = menu.hover = menu.pressed = -1;
    struct Match { const Suggestions::Source* source; int score; };
    std::vector<Match> matches;
    bool address = isWebUrl(input);
    for (const auto& source : menu.sources) {
        if (input.empty()) {
            matches.push_back({&source,0});
            continue;
        }
        int score = address ? (!_wcsnicmp(source.page.url.c_str(),input.c_str(),input.size()) ? 100 : 0) :
                              relevance(source.host,source.title,source.words,query);
        if (!score) continue;
        auto& url = source.page.url;
        bool root = !url.empty() && url.find(L'/',8)==url.size()-1;
        matches.push_back({&source,score+source.priority+(root && source.host.starts_with(query) ? 5 : 0)});
    }
    if (!input.empty())
        std::stable_sort(matches.begin(),matches.end(),[](auto a,auto b){return a.score>b.score;});
    for (auto [source,score] : matches) {
        auto& page = source->page;
        if (std::none_of(menu.rows.begin(),menu.rows.end(),[&](const Page& row) {
                if (row.url.empty()!=page.url.empty()) return false;
                if (row.url.empty()) return !_wcsicmp(row.title.c_str(),page.title.c_str());
                if (query.empty() || source->host.starts_with(query)) return destination(row)==destination(page);
                return row.url==page.url || row.title==page.title;
            })) menu.rows.push_back(page);
        if (menu.rows.size()==3) break;
    }
    if (!input.empty() && menu.rows.size()<3 && !address &&
        std::none_of(menu.rows.begin(),menu.rows.end(),[&](const Page& row) {
            return row.url.empty() && !_wcsicmp(row.title.c_str(),input.c_str());
        })) menu.rows.push_back({{},input});
    showSuggestions();
    KillTimer(window,suggestionTimer);
    if (options[pref::googleSuggestions] && searchPhrase(input))
        SetTimer(window,suggestionTimer,220,nullptr);
}

void Window::pollSuggestions() {
    KillTimer(window,suggestionTimer);
    auto& menu = suggestions;
    if (!menu.hwnd || editing!=Action::location || !options[pref::googleSuggestions] ||
        !searchPhrase(menu.input) || menu.selected>=0 || menu.pressed>=0) return;
    if (menu.predictions.valid()) {
        if (menu.predictions.wait_for(std::chrono::seconds(0))!=std::future_status::ready) {
            SetTimer(window,suggestionTimer,50,nullptr);
            return;
        }
        auto terms = menu.predictions.get();
        if (menu.requested==menu.input) {
            if (terms.empty()) return;
            auto& rows = menu.rows;
            if (!rows.empty() && rows.back().url.empty() && rows.back().title==menu.input) rows.pop_back();
            for (auto& term : terms) {
                if (std::any_of(rows.begin(),rows.end(),[&](const Page& row) {
                    return !_wcsicmp(term.c_str(),row.title.c_str());
                })) continue;
                if (rows.size()==3) rows.pop_back();
                rows.push_back({{},std::move(term)});
                if (rows.size()==3) break;
            }
            if (rows.size()<3) rows.push_back({{},menu.input});
            showSuggestions();
            return;
        }
    }
    menu.requested = menu.input;
    std::packaged_task<std::vector<std::wstring>()> job([input=menu.input]{return predictions(input);});
    menu.predictions = job.get_future();
    std::thread(std::move(job)).detach();
    SetTimer(window,suggestionTimer,50,nullptr);
}

void Window::showSuggestions() {
    auto& menu = suggestions;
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
    KillTimer(window,suggestionTimer);
    if (suggestions.hwnd) DestroyWindow(suggestions.hwnd);
    suggestions = {};
}

void Window::chooseSuggestion(int index, bool complete) {
    if (index<0 || index>=int(suggestions.rows.size())) return;
    auto page = suggestions.rows[index];
    KillTimer(window,suggestionTimer);
    auto text = page.url.empty() ? page.title : page.url;
    suggestions.completing = true;
    SetWindowText(edit,text.c_str());
    SendMessage(edit,EM_SETSEL,text.size(),text.size());
    suggestions.completing = false;
    if (!complete) submit();
}

bool Window::suggestionKey(UINT key) {
    auto& menu = suggestions;
    if (!menu.hwnd || GetKeyState(VK_CONTROL)<0 || GetKeyState(VK_MENU)<0) return false;
    int count = int(menu.rows.size());
    if (key==VK_UP || key==VK_DOWN) {
        GetCursorPos(&menu.keyboardPoint);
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
        if (msg==WM_MOUSEMOVE && menu.selected>=0) {
            POINT cursor{};
            if (!GetCursorPos(&cursor) || (std::abs(cursor.x-menu.keyboardPoint.x)<=2 &&
                std::abs(cursor.y-menu.keyboardPoint.y)<=2)) return 0;
            menu.selected = -1;
            InvalidateRect(hwnd,nullptr,FALSE);
        }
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
        menu.selected = -1;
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
