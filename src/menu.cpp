#include "window.h"
#include "processes.h"
#include "callback.h"
#include <algorithm>
#include <cmath>
#include <dwmapi.h>
#include <windowsx.h>

namespace brume {
bool useSystemPopups() {
    HIGHCONTRASTW contrast{sizeof(contrast),0,nullptr};
    BOOL reader = FALSE;
    SystemParametersInfoW(SPI_GETSCREENREADER,0,&reader,0);
    return reader || (SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(contrast),&contrast,0) &&
                      (contrast.dwFlags & HCF_HIGHCONTRASTON));
}

namespace {
constexpr COLORREF surface = RGB(33,33,35);
constexpr COLORREF normal = RGB(243,243,245);
constexpr COLORREF subtext = RGB(176,176,183);
constexpr COLORREF warning = RGB(255,155,148);
constexpr COLORREF accent = RGB(accentGray,accentGray,accentGray);
constexpr UINT selectAll = 700, firstWebCommand = 1000;

wchar_t iconForCommand(UINT id, Target context, std::wstring_view label) {
    using enum Action;
    if (context.action==translatePage) return id==1 ? 0xe775 : id==2 ? 0xe7a7 : 0;
    if (context.action==customize || context==Target{preference,pref::wallpaper}) {
        constexpr wchar_t icons[] = {0,0xe80f,0xeb9f,0xe714,0xe823};
        return id<std::size(icons) ? icons[id] : 0;
    }
    switch (id) {
    case WM_COPY: return 0xe8c8;
    case WM_CUT: return 0xe8c6;
    case WM_PASTE: return 0xe77f;
    case WM_UNDO: return 0xe7a7;
    case WM_CLEAR: return 0xe74d;
    case selectAll: return 0xe8b3;
    }
    if (id==UINT(splitRight)) return 0xe89f;
    if (id==UINT(splitBelow)) return 0xe98a;
    if (id==UINT(paneSwap)) return 0xe8ab;
    if (id==UINT(paneFlip)) return 0xe8a7;
    if (id==UINT(paneRemove) || id==UINT(paneEnd)) return 0xe73f;
    if (id>=300) return 0xe8d2;
    if (id>=200) return 0xe91b;
    if (id>=100) return id==101 ? 0xec0a : id==103 ? 0xe9d9 : 0xe945;
    switch (Action(id)) {
    case add: return 0xe710;
    case openDocument: return 0xe8e5;
    case restore: return 0xe7a7;
    case duplicate: return context.action==tab || context.action==closeTab ? 0xe8c8 : 0xe8a7;
    case saveEntry: case bookmark: return label.starts_with(L"Détacher") || label.starts_with(L"Retirer") ? 0xe77a : 0xe718;
    case addBookmark: return 0xe734;
    case newFolder: return 0xe8f4;
    case renameFolder: return 0xe8ac;
    case removeFolder: return 0xe74d;
    case removePin: return 0xe77a;
    case hideBookmark: return 0xed1a;
    case showBookmark: return 0xe7b3;
    case eraseEntry: return 0xe74d;
    case closeTab: return 0xe711;
    case closeTree: return 0xe8bb;
    case unloadTree: return 0xe75c;
    case fold: return 0xe70d;
    case makeRoot: return 0xe72b;
    case openChild: return 0xe8a7;
    case toggleKeep: return 0xe7c1;
    case history: return 0xe81c;
    case favorites: return 0xe734;
    case importer: return 0xe8b5;
    case addons: case manageExtension: return 0xea86;
    case settings: return 0xe713;
    case downloads: return 0xe896;
    case collapse: return 0xe89f;
    case togglePane: return 0xe700;
    case hideImport: return 0xe711;
    case glass: return 0xe790;
    case memory: return 0xec0a;
    case fullscreen: return 0xe740;
    case exit: return 0xe7e8;
    case extensionButton: return 0xe8a7;
    case extensionSettings: return 0xe713;
    case eco: return 0xec0a;
    case showMemory: return 0xe9d9;
    case release: return 0xe75c;
    case bookmarks: return 0xe8a4;
    case artwork: return 0xeb9f;
    default: return 0;
    }
}

wchar_t webIcon(std::wstring_view name) {
    if (name==L"back") return 0xe72b;
    if (name==L"forward") return 0xe72a;
    if (name==L"reload") return 0xe72c;
    if (name==L"cut") return 0xe8c6;
    if (name.starts_with(L"copy")) return name==L"copyLinkLocation" ? 0xe71b : 0xe8c8;
    if (name.starts_with(L"paste")) return 0xe77f;
    if (name.starts_with(L"save")) return 0xe896;
    if (name.starts_with(L"open")) return 0xe8a7;
    if (name.starts_with(L"inspect")) return 0xe943;
    if (name.starts_with(L"search")) return 0xe721;
    if (name==L"print") return 0xe749;
    if (name==L"share") return 0xe72d;
    if (name==L"moreTools") return 0xe712;
    if (name==L"undo") return 0xe7a7;
    if (name==L"redo") return 0xe7a6;
    if (name==L"selectAll") return 0xe8b3;
    if (name==L"emoji") return 0xe76e;
    if (name==L"viewSource") return 0xe943;
    return 0;
}

void drawFrame(HWND hwnd,HDC dc) {
    auto region = CreateRectRgn(0,0,0,0);
    if (GetWindowRgn(hwnd,region)!=ERROR) {
        auto brush = CreateSolidBrush(RGB(69,69,72));
        FrameRgn(dc,region,brush,1,1);
        DeleteObject(brush);
    }
    DeleteObject(region);
}

LRESULT CALLBACK frameProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR) {
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,frameProc,id);
    auto result = DefSubclassProc(hwnd,msg,w,l);
    if (msg==WM_NCPAINT) {
        HDC dc = GetWindowDC(hwnd);
        if (dc) {
            drawFrame(hwnd,dc);
            ReleaseDC(hwnd,dc);
        }
    } else if (msg==WM_PRINT && (l&PRF_NONCLIENT)) drawFrame(hwnd,HDC(w));
    return result;
}

void roundFrame(HWND hwnd,int diameter) {
    wchar_t kind[32]{};
    if (!hwnd || GetWindowThreadProcessId(hwnd,nullptr)!=GetCurrentThreadId() ||
        !GetClassNameW(hwnd,kind,std::size(kind)) || std::wstring_view(kind)!=L"#32768") return;
    BOOL dark = TRUE;
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    COLORREF border = RGB(66,66,69);
    DwmSetWindowAttribute(hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
    DwmSetWindowAttribute(hwnd,DWMWA_BORDER_COLOR,&border,sizeof(border));
    DwmSetWindowAttribute(hwnd,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
    RECT r{};
    if (!GetWindowRect(hwnd,&r) || r.right<=r.left || r.bottom<=r.top) return;
    if (!SetWindowSubclass(hwnd,frameProc,1,0)) return;
    HRGN shape = CreateRoundRectRgn(0,0,r.right-r.left+1,r.bottom-r.top+1,diameter,diameter);
    if (!SetWindowRgn(hwnd,shape,TRUE)) DeleteObject(shape);
    RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_FRAME|RDW_UPDATENOW);
}
}

struct Window::PopupStyle {
    struct Row {
        std::wstring label, key;
        wchar_t icon = 0;
        bool danger = false, header = false, top = false, bottom = false, submenu = false;
        int width = 0, height = 0;
    };
    float scale;
    Target context;
    Icon siteIcon;
    HFONT text = nullptr, small = nullptr, icons = nullptr;
    HBRUSH background = nullptr;
    std::vector<Row> rows;
    HWND frame = nullptr;

    int px(float n) const { return std::lround(n*scale); }

    PopupStyle(HMENU menu, float scale, Target context, const Icon& icon) :
        scale(scale), context(context), siteIcon(icon) {
        if (useSystemPopups()) return;
        auto font = [&](int size,const wchar_t* family) {
            return CreateFontW(-px(size),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,
                               CLEARTYPE_NATURAL_QUALITY,0,family);
        };
        text = font(14,L"Segoe UI");
        small = font(12,L"Segoe UI");
        icons = font(16,L"Segoe Fluent Icons");
        background = CreateSolidBrush(surface);
        auto dc = CreateCompatibleDC(nullptr);
        if (dc && text && small && icons && background) {
            int saved = SaveDC(dc);
            style(menu,dc);
            RestoreDC(dc,saved);
        }
        if (dc) DeleteDC(dc);
    }

    ~PopupStyle() {
        for (auto object : {text,small,icons}) if (object) DeleteObject(object);
        if (background) DeleteObject(background);
    }

    void style(HMENU menu,HDC dc) {
        MENUINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = MIM_BACKGROUND | MIM_STYLE;
        info.dwStyle = MNS_NOCHECK;
        info.hbrBack = background;
        SetMenuInfo(menu,&info);
        auto extent = [dc](HFONT font,const std::wstring& label) {
            SIZE size{};
            SelectObject(dc,font);
            GetTextExtentPoint32W(dc,label.data(),int(label.size()),&size);
            return int(size.cx);
        };
        int count = GetMenuItemCount(menu);
        for (int i=0;i<count;++i) {
            MENUITEMINFO item{};
            item.cbSize = sizeof(item);
            item.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_DATA | MIIM_SUBMENU;
            if (!GetMenuItemInfo(menu,i,TRUE,&item)) continue;
            if (item.hSubMenu) style(item.hSubMenu,dc);
            auto& row = rows.emplace_back();
            row.top = i==0;
            row.bottom = i==count-1;
            row.submenu = item.hSubMenu!=nullptr;
            if (item.fType&MFT_SEPARATOR) {
                row.height = px(11);
                item.fState |= MFS_DISABLED;
            } else {
                wchar_t label[512]{};
                GetMenuString(menu,i,label,std::size(label),MF_BYPOSITION);
                row.label = label;
                if (auto tab=row.label.find(L'\t');tab!=std::wstring::npos) {
                    row.key = row.label.substr(tab+1);
                    row.label.resize(tab);
                }
                row.header = item.wID==0 && !row.submenu;
                row.danger = item.wID==UINT(Action::eraseEntry) || item.wID==UINT(Action::removeFolder) ||
                             item.wID==UINT(Action::exit);
                row.icon = item.wID>=firstWebCommand || row.submenu ? wchar_t(item.dwItemData)
                          : iconForCommand(item.wID,context,row.label);
                if (row.header && row.top && (context.action==Action::tab || context.action==Action::closeTab ||
                    context.action==Action::pin || context.action==Action::openEntry || context.action==Action::barEntry))
                    row.icon = 0xe774;
                row.width = std::clamp(extent(text,row.label)+extent(small,row.key)+
                    px(row.key.empty()?72:94),px(214),px(474));
                row.height = px(row.header ? 30 : 34)+px(6)*(int(row.top)+int(row.bottom));
            }
            item.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_DATA;
            item.fType |= MFT_OWNERDRAW;
            item.dwItemData = rows.size()-1;
            SetMenuItemInfo(menu,i,TRUE,&item);
        }
    }

    void draw(const DRAWITEMSTRUCT& item) const {
        auto& row = rows[item.itemData];
        RECT r = item.rcItem;
        HDC dc = item.hDC;
        int saved = SaveDC(dc);
        FillRect(dc,&r,background);
        if (row.top) r.top += px(6);
        if (row.bottom) r.bottom -= px(6);
        if (row.label.empty()) {
            int y = (r.bottom+r.top)/2;
            RECT line{r.left+px(14),y,r.right-px(14),y+1};
            SetDCBrushColor(dc,RGB(56,56,60));
            FillRect(dc,&line,HBRUSH(GetStockObject(DC_BRUSH)));
            RestoreDC(dc,saved);
            return;
        }
        bool disabled = item.itemState & (ODS_GRAYED | ODS_DISABLED);
        bool selected = (item.itemState & ODS_SELECTED) && !disabled;
        bool checked = item.itemState & ODS_CHECKED;
        if (selected) {
            Gdiplus::Graphics g(dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::GraphicsPath path;
            int x = r.left+px(6), y = r.top+1, right = r.right-px(6)-1, bottom = r.bottom-2;
            int d = px(14);
            path.AddArc(x,y,d,d,180,90);
            path.AddArc(right-d,y,d,d,270,90);
            path.AddArc(right-d,bottom-d,d,d,0,90);
            path.AddArc(x,bottom-d,d,d,90,90);
            path.CloseFigure();
            Gdiplus::SolidBrush fill(row.danger ? Gdiplus::Color(68,44,44) : Gdiplus::Color(55,55,59));
            g.FillPath(&fill,&path);
        }
        SetBkMode(dc,TRANSPARENT);
        const auto ink = row.danger ? warning : checked ? accent : normal;
        UINT flags = DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER;
        if (row.header && row.icon && siteIcon) {
            Gdiplus::Graphics g(dc);
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            int size = px(16);
            g.DrawImage(siteIcon.get(),r.left+px(25)-size/2,(r.top+r.bottom-size)/2,size,size);
        } else if (row.icon || checked) {
            auto glyph = checked ? wchar_t(0xe73e) : row.icon;
            RECT box{r.left+px(13),r.top,r.left+px(37),r.bottom};
            SelectObject(dc,icons);
            SetTextColor(dc,row.header ? accent : disabled ? RGB(119,119,124) :
                         checked || row.danger ? ink : RGB(210,210,217));
            DrawTextW(dc,&glyph,1,&box,flags|DT_CENTER);
        }
        r.left += px(row.header && !row.icon ? 17 : 46);
        r.right -= px(18);
        if (!row.key.empty()) {
            SelectObject(dc,row.header ? text : small);
            SetTextColor(dc,row.header ? accent : disabled ? RGB(132,132,138) : subtext);
            DrawTextW(dc,row.key.data(),int(row.key.size()),&r,flags|DT_RIGHT);
            SIZE size{};
            GetTextExtentPoint32W(dc,row.key.data(),int(row.key.size()),&size);
            r.right -= size.cx+px(14);
        }
        SelectObject(dc,row.header ? small : text);
        SetTextColor(dc,row.header ? subtext : disabled ? RGB(137,137,142) : ink);
        DrawTextW(dc,row.label.data(),int(row.label.size()),&r,flags|DT_END_ELLIPSIS);
        RestoreDC(dc,saved);
    }
};

void Window::refreshMemory(bool opening) {
    bool badge = prefs.showMemory && !prefs.compact && !full;
    bool menu = shownMenu && shownMenu->context.action==Action::memory && shownMenu->rows.size()>=2;
    if (!opening && (minimized || (!badge && !menu))) return;

    int pages = 0;
    ICoreWebView2* web = flyout ? flyout->web.Get() : nullptr;
    for (auto& tab : tabs) {
        if (tab->live() && !tab->page.url.empty()) ++pages;
        if (!web) web = tab->web.Get();
    }
    UINT32 engine = 0;
    if (web) web->get_BrowserProcessId(&engine);
    auto usage = memoryUsage(engine);
    std::wstring amount = L"—";
    if (usage) {
        auto tenths = std::lround(usage->privateMiB*10);
        memoryTotal = std::to_wstring(tenths/10)+L","+std::to_wstring(tenths%10)+L" Mio";
        memoryDetails = std::to_wstring(usage->processes)+L" processus · "+std::to_wstring(pages)
            +(pages>1 ? L" pages chargées" : L" page chargée");
        amount = std::to_wstring(std::lround(usage->privateMiB))+L" Mio";
        if (usage->privateMiB>=1024) {
            auto gib = std::lround(usage->privateMiB*10/1024);
            amount = std::to_wstring(gib/10)+L","+std::to_wstring(gib%10)+L" Gio";
        }
    } else {
        memoryTotal = L"—";
        memoryDetails = L"Mesure indisponible";
    }
    if (badge && amount!=memoryBadge) {
        memoryBadge = std::move(amount);
        invalidateTarget({Action::memory});
    }
    if (menu && (shownMenu->rows[0].key!=memoryTotal || shownMenu->rows[1].label!=memoryDetails)) {
        shownMenu->rows[0].key = memoryTotal;
        shownMenu->rows[1].label = memoryDetails;
        if (shownMenu->frame) InvalidateRect(shownMenu->frame,nullptr,FALSE);
    }
}

bool Window::menuEvent(UINT msg, LPARAM param) {
    if (!shownMenu || shownMenu->rows.empty()) return false;
    auto& style = *shownMenu;
    if (msg==WM_ENTERIDLE) {
        auto hwnd = HWND(param);
        if (style.frame!=hwnd) {
            style.frame = hwnd;
            roundFrame(hwnd,style.px(22));
        }
        return false;
    }
    if (!param) return false;
    if (msg==WM_MEASUREITEM) {
        auto& item = *reinterpret_cast<MEASUREITEMSTRUCT*>(param);
        if (item.CtlType!=ODT_MENU || item.itemData>=style.rows.size()) return false;
        auto& row = style.rows[item.itemData];
        item.itemWidth = row.width;
        item.itemHeight = row.height;
        return true;
    }
    auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(param);
    if (item.CtlType!=ODT_MENU || item.itemData>=style.rows.size()) return false;
    style.draw(item);
    return true;
}

UINT Window::trackMenu(HMENU list, POINT pt) {
    return TrackPopupMenu(list,TPM_RETURNCMD | TPM_RIGHTBUTTON,pt.x,pt.y,0,window,nullptr);
}

UINT Window::showMenu(HMENU list, POINT pt, Target target, const Icon& icon) {
    if (!list) return 0;
    hideTooltip();
    PopupStyle style(list,scale,target,icon);
    auto previous = shownMenu;
    shownMenu = &style;
    UINT pick = trackMenu(list,pt);
    shownMenu = previous;
    DestroyMenu(list);
    if (!pick && (target.action==Action::menu || target.action==Action::glass || target.action==Action::memory ||
                  target.action==Action::customize || target.action==Action::translatePage || target.action==Action::preference ||
                  target.action==Action::barFolder || target.action==Action::barMore)) {
        // TrackPopupMenu can leave the dismissing click in the owner's queue.
        MSG next{};
        if (PeekMessage(&next,window,WM_MOUSEFIRST,WM_MOUSELAST,PM_NOREMOVE) && next.hwnd==window &&
            (next.message==WM_LBUTTONDOWN || next.message==WM_LBUTTONDBLCLK) &&
            hit({GET_X_LPARAM(next.lParam),GET_Y_LPARAM(next.lParam)})==target)
            PeekMessage(&next,window,next.message,next.message,PM_REMOVE);
    }
    return pick;
}

LRESULT CALLBACK Window::editProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    auto owner = reinterpret_cast<Window*>(data);
    if (msg==WM_CHAR && w==0x7f) return 0;
    if (msg==WM_CHAR && w>32 && owner->editing==Action::location && GetKeyState(VK_CONTROL)>=0) {
        auto result = DefSubclassProc(hwnd,msg,w,l);
        owner->completeHost();
        return result;
    }
    if (msg==WM_CONTEXTMENU && !useSystemPopups()) {
        POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if (pt.x==-1 && pt.y==-1) {
            GetCaretPos(&pt);
            pt.y += std::lround(20*owner->scale);
            ClientToScreen(hwnd,&pt);
        }
        owner->editMenu(pt);
        return 0;
    }
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,editProc,id);
    return DefSubclassProc(hwnd,msg,w,l);
}

void Window::editMenu(POINT pt) {
    DWORD start=0,end=0;
    SendMessage(edit,EM_GETSEL,WPARAM(&start),LPARAM(&end));
    bool selected = start!=end;
    auto list = CreatePopupMenu();
    if (!list) return;
    auto item = [&](UINT cmd,LPCWSTR title,bool enabled) {
        AppendMenu(list,MF_STRING|(enabled ? 0 : MF_GRAYED),cmd,title);
    };
    item(WM_UNDO,L"Annuler\tCtrl+Z",SendMessage(edit,EM_CANUNDO,0,0));
    AppendMenu(list,MF_SEPARATOR,0,nullptr);
    item(WM_CUT,L"Couper\tCtrl+X",selected);
    item(WM_COPY,L"Copier\tCtrl+C",selected);
    item(WM_PASTE,L"Coller\tCtrl+V",IsClipboardFormatAvailable(CF_UNICODETEXT));
    item(WM_CLEAR,L"Supprimer",selected);
    AppendMenu(list,MF_SEPARATOR,0,nullptr);
    item(selectAll,L"Tout sélectionner\tCtrl+A",GetWindowTextLength(edit)>0);
    UINT pick = showMenu(list,pt);
    if (!ready || !pick || editing==Action::none) return;
    if (pick==selectAll) SendMessage(edit,EM_SETSEL,0,-1);
    else if (pick==WM_UNDO || pick==WM_CUT || pick==WM_COPY || pick==WM_PASTE || pick==WM_CLEAR)
        SendMessage(edit,pick,0,0);
}

namespace {
std::wstring readMenuText(ICoreWebView2ContextMenuItem* item,
        HRESULT (STDMETHODCALLTYPE ICoreWebView2ContextMenuItem::*get)(LPWSTR*)) {
    LPWSTR raw = nullptr;
    (item->*get)(&raw);
    std::wstring result = raw ? raw : L"";
    CoTaskMemFree(raw);
    return result;
}

bool populate(HMENU menu,ICoreWebView2ContextMenuItemCollection* items,std::vector<INT32>& commands) {
    UINT32 count = 0;
    if (!items || FAILED(items->get_Count(&count)) || count==0) return false;
    for (UINT32 i=0;i<count;++i) {
        ComPtr<ICoreWebView2ContextMenuItem> item;
        if (FAILED(items->GetValueAtIndex(i,&item)) || !item) return false;
        COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND kind{};
        if (FAILED(item->get_Kind(&kind))) return false;
        if (kind==COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_SEPARATOR) {
            AppendMenu(menu,MF_SEPARATOR,0,nullptr);
            continue;
        }
        auto label = readMenuText(item.Get(),&ICoreWebView2ContextMenuItem::get_Label);
        auto shortcut = readMenuText(item.Get(),&ICoreWebView2ContextMenuItem::get_ShortcutKeyDescription);
        auto name = readMenuText(item.Get(),&ICoreWebView2ContextMenuItem::get_Name);
        if (label.empty()) return false;
        for (size_t j=0;(j=label.find(L'&',j))!=label.npos;) {
            label.erase(j,1);
            if (j<label.size() && label[j]==L'&') ++j;
        }
        if (!shortcut.empty()) label += L"\t"+shortcut;
        BOOL enabled = TRUE, checked = FALSE;
        item->get_IsEnabled(&enabled);
        item->get_IsChecked(&checked);
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_STATE | MIIM_ID | MIIM_STRING | MIIM_DATA;
        info.dwTypeData = label.data();
        info.fState = (enabled ? MFS_ENABLED : MFS_DISABLED) | (checked ? MFS_CHECKED : 0);
        info.dwItemData = webIcon(name);
        info.wID = firstWebCommand+UINT(commands.size());
        INT32 id = -1;
        item->get_CommandId(&id);
        commands.push_back(id);
        if (kind==COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_SUBMENU) {
            ComPtr<ICoreWebView2ContextMenuItemCollection> children;
            if (FAILED(item->get_Children(&children))) return false;
            info.fMask |= MIIM_SUBMENU;
            info.hSubMenu = CreatePopupMenu();
            if (!info.hSubMenu || !populate(info.hSubMenu,children.Get(),commands)) {
                if (info.hSubMenu) DestroyMenu(info.hSubMenu);
                return false;
            }
        }
        if (!InsertMenuItemW(menu,i,TRUE,&info)) {
            if (info.hSubMenu) DestroyMenu(info.hSubMenu);
            return false;
        }
    }
    return true;
}

struct PendingMenu {
    ComPtr<ICoreWebView2Deferral> deferral;
    ComPtr<ICoreWebView2ContextMenuRequestedEventArgs> args;
    ~PendingMenu() { if (deferral) deferral->Complete(); }
};
}

void Window::handlePageMenus(Tab& tab) {
    auto view = QUERY(tab.web.Get(),ICoreWebView2_11);
    if (!view) return;
    tab.listen(view.Get(),&ICoreWebView2_11::add_ContextMenuRequested,&ICoreWebView2_11::remove_ContextMenuRequested,
        HANDLER(ICoreWebView2ContextMenuRequestedEventHandler,
        [this,life=std::weak_ptr(lifetime)](ICoreWebView2* sender,ICoreWebView2ContextMenuRequestedEventArgs* args) {
            if (life.expired() || sender!=current().web.Get() || useSystemPopups()) return;
            auto context = std::make_shared<PendingMenu>();
            if (FAILED(args->GetDeferral(&context->deferral))) return;
            context->args = args;
            queue([this,context,life,id=current().view] {
                if (life.expired() || current().view!=id || panel!=Action::none) return;
                POINT pt{};
                ComPtr<ICoreWebView2ContextMenuItemCollection> items;
                if (FAILED(context->args->get_MenuItems(&items)) ||
                    FAILED(context->args->get_Location(&pt))) return;
                auto origin = pageOrigin(current());
                pt.x += origin.x;
                pt.y += origin.y;
                ClientToScreen(content,&pt);
                auto list = CreatePopupMenu();
                if (!list) return;
                std::vector<INT32> commands;
                if (!populate(list,items.Get(),commands)) {
                    DestroyMenu(list);
                    return;
                }
                std::wstring link;
                ComPtr<ICoreWebView2ContextMenuTarget> target;
                if (options[pref::treeTabs] && SUCCEEDED(context->args->get_ContextMenuTarget(&target)) && target) {
                    LPWSTR raw = nullptr;
                    if (SUCCEEDED(target->get_LinkUri(&raw)) && raw && isWebUrl(raw)) link = raw;
                    CoTaskMemFree(raw);
                    if (!link.empty())
                        InsertMenuW(list,0,MF_BYPOSITION | MF_STRING,UINT(Action::openChild),L"Ouvrir dans un onglet enfant");
                }
                context->args->put_Handled(TRUE);
                auto pick = showMenu(list,pt);
                if (life.expired() || current().view!=id) return;
                if (pick==UINT(Action::openChild) && !link.empty()) {
                    if (int(tabs.size())>=maxPages) return notify(L"Limite d’onglets atteinte");
                    int index = insertChild(current());
                    if (index<0) return;
                    tabs[index]->page = {link,hostName(link)};
                    changed();
                } else if (pick>=firstWebCommand && pick-firstWebCommand<commands.size())
                    context->args->put_SelectedCommandId(commands[pick-firstWebCommand]);
            });
        }));
}
}
