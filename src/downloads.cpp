#include "window.h"
#include "defaults.h"
#include "callback.h"
#include <dwmapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <ctime>

namespace brume {
namespace {
constexpr wchar_t toolbarClass[] = L"Brume.ToolbarMenu";

struct SaveRequest {
    ComPtr<ICoreWebView2DownloadStartingEventArgs> args;
    ComPtr<ICoreWebView2Deferral> hold;
    ~SaveRequest() {
        if (hold) {
            args->put_Cancel(TRUE);
            hold->Complete();
        }
    }
};

std::wstring interruption(COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON reason) {
    switch (reason) {
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_USER_CANCELED: return L"Annulé";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_NO_SPACE: return L"Espace disque insuffisant";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_ACCESS_DENIED: return L"Accès refusé";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_MALICIOUS: return L"Fichier dangereux bloqué";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_SECURITY_CHECK_FAILED: return L"Échec du contrôle de sécurité";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_BLOCKED_BY_POLICY: return L"Téléchargement bloqué";
    default: return L"Téléchargement interrompu";
    }
}

void progress(Download& item) {
    item.operation->get_BytesReceived(&item.file.bytes);
    item.operation->get_TotalBytesToReceive(&item.total);
}
}

bool Download::canCopy() const {
    if (operation || !error.empty() || !file.path.is_absolute()) return false;
    std::unique_ptr<void,decltype(&CloseHandle)> handle(CreateFileW(file.path.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr),CloseHandle);
    if (handle.get()==INVALID_HANDLE_VALUE) {
        handle.release();
        return false;
    }
    FILE_ATTRIBUTE_TAG_INFO info{};
    LARGE_INTEGER size{};
    return GetFileType(handle.get())==FILE_TYPE_DISK &&
           GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&info,sizeof(info)) &&
           !(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
           (!(info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !IsReparseTagNameSurrogate(info.ReparseTag)) &&
           GetFileSizeEx(handle.get(),&size) && size.QuadPart==file.bytes;
}

ComPtr<IDataObject> Download::dragData() const {
    ComPtr<IDataObject> data;
    ComPtr<IShellItem> item;
    if (canCopy() && SUCCEEDED(SHCreateItemFromParsingName(file.path.c_str(),nullptr,IID_PPV_ARGS(&item))))
        item->BindToHandler(nullptr,BHID_DataObject,IID_PPV_ARGS(&data));
    return data;
}

std::filesystem::path Browser::chooseDownload(const std::filesystem::path& suggested) {
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))) {
        notify(L"Impossible d’ouvrir la fenêtre Enregistrer sous");
        return {};
    }
    dialog->SetOptions(FOS_FORCEFILESYSTEM|FOS_OVERWRITEPROMPT|FOS_PATHMUSTEXIST|FOS_NOCHANGEDIR);
    dialog->SetTitle(L"Enregistrer sous");
    dialog->SetFileName(suggested.filename().c_str());
    ComPtr<IShellItem> folder;
    if (SUCCEEDED(SHCreateItemFromParsingName(suggested.parent_path().c_str(),nullptr,IID_PPV_ARGS(&folder))))
        dialog->SetFolder(folder.Get());
    ComPtr<IShellItem> file;
    PWSTR path = nullptr;
    auto hr = dialog->Show(window);
    if (hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    if (FAILED(hr) || FAILED(dialog->GetResult(&file)) ||
        FAILED(file->GetDisplayName(SIGDN_FILESYSPATH,&path)) || !path) {
        if (ready) notify(L"Impossible de choisir le fichier de destination");
        return {};
    }
    std::filesystem::path result(path);
    CoTaskMemFree(path);
    return result;
}

bool Browser::downloading(ICoreWebView2Controller* source) const {
    return source && std::any_of(transfers.begin(),transfers.end(),[&](auto& item) {
        return item->source.Get()==source;
    });
}

void Browser::startDownload(Tab& tab, ICoreWebView2Controller* source, ICoreWebView2DownloadStartingEventArgs* args) {
    auto item = std::make_shared<Download>();
    if (FAILED(args->get_DownloadOperation(&item->operation)) || !item->operation) {
        args->put_Cancel(TRUE);
        return notify(L"Impossible de démarrer le téléchargement");
    }
    std::shared_ptr<SaveRequest> prompt;
    if (!tab.pdf.empty() || options[pref::askPath]) {
        prompt = std::make_shared<SaveRequest>();
        prompt->args = args;
        if (FAILED(args->GetDeferral(&prompt->hold))) {
            args->put_Cancel(TRUE);
            return notify(L"Impossible de choisir le fichier de destination");
        }
    }
    LPWSTR path = nullptr;
    args->get_ResultFilePath(&path);
    if (path) item->file.path = path;
    CoTaskMemFree(path);
    auto weak = std::weak_ptr(item);
    auto life = std::weak_ptr(lifetime);
    EventRegistrationToken token{};
    item->operation->add_StateChanged(HANDLER(ICoreWebView2StateChangedEventHandler,
        [this,life,weak](auto*,auto*) {
            auto current = weak.lock();
            if (!life.expired() && current) finishDownload(*current);
        }),&token);
    item->operation->add_BytesReceivedChanged(HANDLER(ICoreWebView2BytesReceivedChangedEventHandler,
        [this,life,weak](auto*,auto*) {
            auto current = weak.lock();
            if (life.expired() || !current || !current->operation) return;
            progress(*current);
            downloadsChanged(false);
        }),&token);
    item->source = source;
    item->dialogView = tab.view;
    if (source==tab.controller.Get()) tab.hideDownloadDialog = !options[pref::showDownloads];
    ++tab.downloads;
    scheduleEco(tab);
    progress(*item);
    transfers.push_front(item);
    if (!tab.pdfSaveUrl.empty()) {
        LPWSTR uri = nullptr;
        if (SUCCEEDED(item->operation->get_Uri(&uri)) && uri && tab.pdfSaveUrl==uri) {
            tab.pdfSaveUrl.clear();
            item->pdfRevision = tab.pdfRevision;
            item->file.path = tab.pdf.parent_path() / (tab.pdf.stem().wstring()+L" - copie.pdf");
        }
        CoTaskMemFree(uri);
    }
    finishDownload(*item);
    if (!item->operation) return;
    queue([this,item,prompt,life] {
        if (!item->operation) return;
        if (prompt) {
            auto path = chooseDownload(item->file.path);
            if (life.expired() || !item->operation || path.empty()) return;
            if (FAILED(prompt->args->put_ResultFilePath(path.c_str())))
                return notify(L"Impossible d’enregistrer le fichier à cet emplacement");
            item->file.path = path;
            auto hr = prompt->hold->Complete();
            prompt->hold.Reset();
            if (life.expired()) return;
            if (FAILED(hr) && item->operation) item->operation->Cancel();
        }
        finishDownload(*item);
        downloadsChanged(false);
    });
    redraw();
}

void Browser::finishDownload(Download& item) {
    COREWEBVIEW2_DOWNLOAD_STATE status{};
    if (!item.operation || FAILED(item.operation->get_State(&status))) return;
    COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON reason{};
    if (status==COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED) item.operation->get_InterruptReason(&reason);
    bool paused = reason==COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_USER_PAUSED;
    if (paused || status==COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS) {
        if (item.paused!=paused) {
            item.paused = paused;
            downloadsChanged(false);
        }
        return;
    }
    progress(item);
    if (status==COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED) {
        LPWSTR path = nullptr;
        item.operation->get_ResultFilePath(&path);
        if (path && *path) item.file.path = path;
        CoTaskMemFree(path);
        item.file.time = std::time(nullptr);
    } else item.error = interruption(reason);
    item.operation.Reset();
    item.source.Reset();
    item.available = item.canCopy();
    if (item.available) library.rememberDownload(item.file);
    if (auto tab = find(item.dialogView)) {
        if (item.available && item.pdfRevision==tab->pdfRevision) tab->pdfRevision = 0;
        --tab->downloads;
        if (!tab->downloads) tab->hideDownloadDialog = false;
        scheduleEco(*tab);
    }
    int recent = 0;
    std::erase_if(transfers,[&](auto& entry) {
        if (entry->operation) return false;
        if (&item!=entry.get() && item.available && entry->file.path==item.file.path) return true;
        return ++recent>5;
    });
    downloadsChanged(false);
    redraw();
}

void Window::downloadsChanged(bool nativeDialog) {
    if (!toolbarMenu.hwnd || toolbarMenu.extensions) return;
    if (nativeDialog) return closeToolbarMenu();
    if (toolbarMenu.rows!=std::min(5,int(transfers.size()))) positionToolbarMenu();
    InvalidateRect(toolbarMenu.hwnd,nullptr,FALSE);
}

void Window::closeToolbarMenu() {
    if (toolbarMenu.hwnd) DestroyWindow(toolbarMenu.hwnd);
}

void Window::showToolbarMenu(bool extensions) {
    if (toolbarMenu.hwnd) {
        bool same = toolbarMenu.extensions==extensions;
        closeToolbarMenu();
        if (same) return;
    }
    if (flyout && !flyout->settings) closeExtension();
    hideTooltip();
    auto instance = GetModuleHandle(nullptr);
    WNDCLASSEX wc{sizeof(wc),CS_DROPSHADOW,toolbarProc,0,0,instance,nullptr,LoadCursor(nullptr,IDC_ARROW),
                  nullptr,nullptr,toolbarClass,nullptr};
    if (!RegisterClassEx(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
    if (!extensions) for (auto& item : transfers) item->available = item->canCopy();
    HWND popup = CreateWindowEx(WS_EX_TOOLWINDOW,toolbarClass,extensions ? L"Extensions" : L"Téléchargements",WS_POPUP,
                                0,0,0,0,window,nullptr,instance,this);
    if (!popup) return;
    toolbarMenu.hwnd = popup;
    if (extensions) {
        toolbarMenu.extensions = true;
        toolbarMenu.width = 328;
        toolbarMenu.row = 42;
    }
    BOOL dark = TRUE;
    auto corner = DWMWCP_ROUND;
    COLORREF border = RGB(71,73,74);
    DwmSetWindowAttribute(popup,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
    DwmSetWindowAttribute(popup,DWMWA_BORDER_COLOR,&border,sizeof(border));
    DwmSetWindowAttribute(popup,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
    positionToolbarMenu();
    ShowWindow(popup,GetForegroundWindow()==window ? SW_SHOW : SW_SHOWNOACTIVATE);
}

void Window::positionToolbarMenu() {
    auto& menu = toolbarMenu;
    int count = menu.extensions ? int(shortcuts.size()) : int(transfers.size());
    int limit = menu.extensions ? std::clamp(int(height-150)/menu.row,1,9) : 5;
    menu.rows = std::min(count,limit);
    menu.offset = std::min(menu.offset,count-menu.rows);
    menu.hover = menu.pressed = ToolbarMenu::outside;
    auto* button = control(menu.extensions ? Target{Action::addons,-2} : Target{Action::downloads});
    float edge = button ? button->box.GetRight() : width-12;
    float x = std::clamp(edge-menu.width,8.f,width-menu.width-8);
    POINT at{std::lround(x*scale),std::lround((full ? 8 : 40)*scale)};
    ClientToScreen(window,&at);
    SetWindowPos(menu.hwnd,HWND_TOP,at.x,at.y,std::lround(menu.width*scale),std::lround(menu.height()*scale),SWP_NOACTIVATE);
}

void Window::downloadAction(int index,bool folder) {
    if (index==ToolbarMenu::close) return closeToolbarMenu();
    if (index==ToolbarMenu::clear) {
        if (library.clearDownloads()) {
            std::erase_if(transfers,[](auto& item) { return !item->operation; });
            positionToolbarMenu();
            InvalidateRect(toolbarMenu.hwnd,nullptr,FALSE);
        }
        return;
    }
    if (index<0 || index>=int(transfers.size())) return;
    auto item = transfers[index];
    if (item->operation) {
        if (!folder) {
            closeToolbarMenu();
            for (int i=0; i<int(tabs.size()); ++i)
                if (tabs[i]->view==item->dialogView && i!=prefs.active) select(i);
            current().hideDownloadDialog = false;
            auto web = current().web;
            if (!web && item->source) item->source->get_CoreWebView2(&web);
            auto dialog = QUERY(web.Get(),ICoreWebView2_9);
            if (!dialog || FAILED(dialog->OpenDefaultDownloadDialog()))
                notify(L"Impossible d’ouvrir les détails du téléchargement");
            return;
        }
        auto operation = item->operation;
        operation->Cancel();
    } else if ((item->available = item->canCopy())) {
        if (!folder && !_wcsicmp(item->file.path.extension().c_str(),L".pdf")) {
            auto url = launchTarget(item->file.path.wstring());
            if (!url.empty()) {
                closeToolbarMenu();
                return openLaunch(url);
            }
        }
        PIDLIST_ABSOLUTE file = nullptr;
        if (SUCCEEDED(SHParseDisplayName(item->file.path.c_str(),nullptr,&file,0,nullptr))) {
            closeToolbarMenu();
            SHOpenFolderAndSelectItems(file,0,nullptr,0);
            CoTaskMemFree(file);
        }
    } else InvalidateRect(toolbarMenu.hwnd,nullptr,FALSE);
}

LRESULT CALLBACK Window::toolbarProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    auto owner = reinterpret_cast<Window*>(GetWindowLongPtr(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        owner = static_cast<Window*>(reinterpret_cast<CREATESTRUCT*>(l)->lpCreateParams);
        SetWindowLongPtr(hwnd,GWLP_USERDATA,LONG_PTR(owner));
    }
    if (!owner) return DefWindowProc(hwnd,msg,w,l);
    auto& menu = owner->toolbarMenu;
    auto& list = owner->transfers;
    int count = menu.extensions ? int(owner->shortcuts.size()) : int(list.size());
    POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    auto activate = [&](int index,bool button) {
        if (index==menu.outside) return;
        if (!menu.extensions) return owner->downloadAction(index,button);
        if (index==menu.toggleAll || (index>=0 && button)) return owner->toggleExtensionIcon(index);
        owner->closeToolbarMenu();
        if (index==menu.manage) owner->command({Action::addons});
        else if (index>=0) owner->openExtension(index,false);
    };
    auto hit = [&]() {
        float x = pt.x/owner->scale, y = pt.y/owner->scale;
        if (x<8 || x>=menu.width-8 || y<8 || y>=menu.height()-6) return menu.outside;
        if (y<menu.header) {
            if (x>menu.width-48) return menu.close;
            return menu.extensions && x>menu.width-165 ? menu.toggleAll : menu.outside;
        }
        int row = int(y-menu.header)/menu.row;
        if (row<menu.rows && row+menu.offset<count) return row+menu.offset;
        if (menu.extensions) return menu.manage;
        return menu.rows && x>menu.width-126 ? menu.clear : menu.outside;
    };
    auto hover = [&](int index, bool button) {
        if (menu.hover==index && menu.button==button) return;
        menu.hover = index;
        menu.button = button;
        InvalidateRect(hwnd,nullptr,FALSE);
    };
    switch (msg) {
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
            if (menu.extensions) owner->drawExtensionList(g);
            else owner->drawDownloads(g);
        }
        Gdiplus::Graphics(dc).DrawImage(&buffer,0,0,int(r.right),int(r.bottom));
        if (msg==WM_PAINT) EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_ACTIVATE:
        // WebView2 briefly activates its popup before we can dismiss it.
        if (LOWORD(w)==WA_INACTIVE && (menu.extensions || !owner->ready || !owner->current().hideDownloadDialog))
            PostMessage(hwnd,WM_CLOSE,0,0);
        break;
    case WM_KEYDOWN:
        if (w==VK_ESCAPE) return DestroyWindow(hwnd);
        if (w=='J' && GetKeyState(VK_CONTROL)<0) {
            if (!(l & (1<<30))) owner->showToolbarMenu();
            return 0;
        }
        if (count && (w==VK_UP || w==VK_DOWN || w==VK_TAB)) {
            bool up = w==VK_UP || (w==VK_TAB && GetKeyState(VK_SHIFT)<0);
            int next = menu.hover<0 ? (up ? count-1 : 0) : (menu.hover+(up ? -1 : 1)+count)%count;
            menu.offset = std::clamp(menu.offset,next-menu.rows+1,next);
            hover(next,true);
        }
        if (menu.extensions && w==VK_SPACE && menu.hover>=0) activate(menu.hover,true);
        if (w==VK_RETURN) activate(menu.hover,false);
        return 0;
    case WM_MOUSEWHEEL:
        menu.offset = std::clamp(menu.offset-GET_WHEEL_DELTA_WPARAM(w)/WHEEL_DELTA,0,count-menu.rows);
        menu.hover = menu.pressed = menu.outside;
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
        TrackMouseEvent(&track);
        int index = hit();
        bool button = pt.x>(menu.width-54)*owner->scale;
        hover(index,button);
        bool enabled = index!=menu.outside && (menu.extensions || index<0 ||
            list[index]->operation || list[index]->available);
        SetCursor(LoadCursor(nullptr,enabled ? IDC_HAND : IDC_ARROW));
        if (!menu.extensions && GetCapture()==hwnd && menu.pressed>=0 && menu.pressed<count &&
            (std::abs(pt.x-menu.start.x)>=GetSystemMetrics(SM_CXDRAG) ||
             std::abs(pt.y-menu.start.y)>=GetSystemMetrics(SM_CYDRAG))) {
            auto item = list[menu.pressed];
            ReleaseCapture();
            if (auto data = item->dragData()) {
                DWORD effect = DROPEFFECT_NONE;
                SHDoDragDrop(hwnd,data.Get(),nullptr,DROPEFFECT_COPY,&effect);
                if (effect==DROPEFFECT_COPY && IsWindow(hwnd)) DestroyWindow(hwnd);
            } else {
                item->available = item->canCopy();
                InvalidateRect(hwnd,nullptr,FALSE);
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        hover(menu.outside,false);
        return 0;
    case WM_LBUTTONDOWN:
        menu.start = pt;
        menu.pressed = hit();
        SetCapture(hwnd);
        return 0;
    case WM_LBUTTONUP: {
        int index = menu.pressed;
        if (GetCapture()==hwnd) ReleaseCapture();
        bool button = pt.x>(menu.width-54)*owner->scale;
        if (index==hit() && (index<0 || button==(menu.start.x>(menu.width-54)*owner->scale)))
            activate(index,button);
        return 0;
    }
    case WM_CAPTURECHANGED:
        menu.pressed = menu.outside;
        return 0;
    case WM_NCDESTROY:
        if (menu.hwnd==hwnd) menu = {};
        break;
    }
    return DefWindowProc(hwnd,msg,w,l);
}
}
