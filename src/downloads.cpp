#include "window.h"
#include "callback.h"
#include <dwmapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <ctime>

namespace brume {
namespace {
constexpr wchar_t downloadClass[] = L"Brume.Downloads";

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

std::wstring interruption(ICoreWebView2DownloadOperation* operation) {
    COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON reason{};
    operation->get_InterruptReason(&reason);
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
    auto attributes = GetFileAttributes(file.path.c_str());
    return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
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
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))) return {};
    dialog->SetOptions(FOS_FORCEFILESYSTEM|FOS_OVERWRITEPROMPT|FOS_PATHMUSTEXIST);
    dialog->SetFileName(suggested.filename().c_str());
    ComPtr<IShellItem> folder;
    if (SUCCEEDED(SHCreateItemFromParsingName(suggested.parent_path().c_str(),nullptr,IID_PPV_ARGS(&folder))))
        dialog->SetFolder(folder.Get());
    ComPtr<IShellItem> file;
    PWSTR path = nullptr;
    if (FAILED(dialog->Show(window)) || FAILED(dialog->GetResult(&file)) ||
        FAILED(file->GetDisplayName(SIGDN_FILESYSPATH,&path)) || !path) return {};
    std::filesystem::path result(path);
    CoTaskMemFree(path);
    return result;
}

void Browser::startDownload(Tab& tab, ICoreWebView2DownloadStartingEventArgs* args) {
    auto item = std::make_shared<Download>();
    if (FAILED(args->get_DownloadOperation(&item->operation)) || !item->operation) return;
    LPWSTR path = nullptr;
    args->get_ResultFilePath(&path);
    if (path) item->file.path = path;
    CoTaskMemFree(path);
    auto weak = std::weak_ptr(item);
    auto life = std::weak_ptr(lifetime);
    EventRegistrationToken token{};
    auto hr = item->operation->add_StateChanged(HANDLER(ICoreWebView2StateChangedEventHandler,
        [this,life,weak,view=tab.view](auto*,auto*) {
            auto current = weak.lock();
            if (!life.expired() && current && current->operation) finishDownload(*current,view);
        }),&token);
    if (FAILED(hr)) return;
    item->operation->add_BytesReceivedChanged(HANDLER(ICoreWebView2BytesReceivedChangedEventHandler,
        [this,life,weak](auto*,auto*) {
            auto current = weak.lock();
            if (life.expired() || !current || !current->operation) return;
            progress(*current);
            downloadsChanged(false);
        }),&token);
    if (FAILED(args->put_Handled(TRUE))) return;
    ++tab.downloads;
    scheduleEco(tab);
    progress(*item);
    transfers.push_front(item);
    if (options[pref::askPath]) {
        auto prompt = std::make_shared<SaveRequest>();
        prompt->args = args;
        if (FAILED(args->GetDeferral(&prompt->hold))) args->put_Cancel(TRUE);
        else queue([this,item,prompt,life] {
            auto path = chooseDownload(item->file.path);
            if (life.expired() || path.empty() || FAILED(prompt->args->put_ResultFilePath(path.c_str()))) return;
            item->file.path = path;
            prompt->hold->Complete();
            prompt->hold.Reset();
            if (ready) downloadsChanged(true);
        });
    } else queue([this] { downloadsChanged(true); });
    redraw();
}

void Browser::finishDownload(Download& item, unsigned long long view) {
    COREWEBVIEW2_DOWNLOAD_STATE status{};
    if (FAILED(item.operation->get_State(&status)) || status==COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS) return;
    progress(item);
    if (status==COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED) {
        LPWSTR path = nullptr;
        item.operation->get_ResultFilePath(&path);
        if (path && *path) item.file.path = path;
        CoTaskMemFree(path);
        item.file.time = std::time(nullptr);
    } else item.error = interruption(item.operation.Get());
    item.operation.Reset();
    item.available = item.canCopy();
    if (item.available) library.rememberDownload(item.file);
    if (auto tab = find(view)) {
        --tab->downloads;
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

void Window::downloadsChanged(bool started) {
    if (!downloadMenu.hwnd) {
        if (started && options[pref::showDownloads] && GetForegroundWindow()==window && !minimized && !full && !inSettings()) showDownloads();
        return;
    }
    if (started) downloadMenu.offset = 0;
    if (started || downloadMenu.rows!=std::min(5,int(transfers.size()))) positionDownloads();
    InvalidateRect(downloadMenu.hwnd,nullptr,FALSE);
}

void Window::closeDownloads() {
    if (downloadMenu.hwnd) DestroyWindow(downloadMenu.hwnd);
}

void Window::showDownloads() {
    if (downloadMenu.hwnd) return closeDownloads();
    if (flyout && !flyout->settings) closeExtension();
    hideTooltip();
    auto instance = GetModuleHandle(nullptr);
    WNDCLASSEX wc{sizeof(wc),CS_DROPSHADOW,downloadProc,0,0,instance,nullptr,LoadCursor(nullptr,IDC_ARROW),
                  nullptr,nullptr,downloadClass,nullptr};
    if (!RegisterClassEx(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
    for (auto& item : transfers) item->available = item->canCopy();
    HWND popup = CreateWindowEx(WS_EX_TOOLWINDOW,downloadClass,L"Téléchargements",WS_POPUP,
                                0,0,0,0,window,nullptr,instance,this);
    if (!popup) return;
    downloadMenu.hwnd = popup;
    BOOL dark = TRUE;
    auto corner = DWMWCP_ROUND;
    COLORREF border = RGB(71,73,74);
    DwmSetWindowAttribute(popup,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
    DwmSetWindowAttribute(popup,DWMWA_BORDER_COLOR,&border,sizeof(border));
    DwmSetWindowAttribute(popup,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
    positionDownloads();
    ShowWindow(popup,GetForegroundWindow()==window ? SW_SHOW : SW_SHOWNOACTIVATE);
}

void Window::positionDownloads() {
    auto& menu = downloadMenu;
    menu.rows = std::min(int(transfers.size()),5);
    menu.offset = std::min(menu.offset,int(transfers.size())-menu.rows);
    menu.hover = menu.pressed = DownloadMenu::outside;
    auto* button = control({Action::downloads});
    float edge = button ? button->box.GetRight() : width-12;
    float x = std::clamp(edge-menu.width,8.f,width-menu.width-8);
    POINT at{std::lround(x*scale),std::lround((full ? 8 : 40)*scale)};
    ClientToScreen(window,&at);
    SetWindowPos(menu.hwnd,HWND_TOP,at.x,at.y,std::lround(menu.width*scale),std::lround(menu.height()*scale),SWP_NOACTIVATE);
}

void Window::downloadAction(int index) {
    if (index==DownloadMenu::close) return closeDownloads();
    if (index==DownloadMenu::clear) {
        if (library.clearDownloads()) {
            std::erase_if(transfers,[](auto& item) { return !item->operation; });
            positionDownloads();
            InvalidateRect(downloadMenu.hwnd,nullptr,FALSE);
        }
        return;
    }
    if (index<0 || index>=int(transfers.size())) return;
    auto item = transfers[index];
    if (item->operation) {
        auto operation = item->operation;
        operation->Cancel();
    } else if ((item->available = item->canCopy())) {
        PIDLIST_ABSOLUTE file = nullptr;
        if (SUCCEEDED(SHParseDisplayName(item->file.path.c_str(),nullptr,&file,0,nullptr))) {
            closeDownloads();
            SHOpenFolderAndSelectItems(file,0,nullptr,0);
            CoTaskMemFree(file);
        }
    } else InvalidateRect(downloadMenu.hwnd,nullptr,FALSE);
}

LRESULT CALLBACK Window::downloadProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    auto owner = reinterpret_cast<Window*>(GetWindowLongPtr(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        owner = static_cast<Window*>(reinterpret_cast<CREATESTRUCT*>(l)->lpCreateParams);
        SetWindowLongPtr(hwnd,GWLP_USERDATA,LONG_PTR(owner));
    }
    if (!owner) return DefWindowProc(hwnd,msg,w,l);
    auto& menu = owner->downloadMenu;
    auto& list = owner->transfers;
    int count = int(list.size());
    POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    auto hit = [&]() {
        float x = pt.x/owner->scale, y = pt.y/owner->scale;
        if (x<8 || x>=menu.width-8 || y<8 || y>=menu.height()-6) return menu.outside;
        if (y<menu.header) return x>menu.width-48 ? menu.close : menu.outside;
        int row = int(y-menu.header)/menu.row;
        if (row<menu.rows && row+menu.offset<count) return row+menu.offset;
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
            owner->drawDownloads(g);
        }
        Gdiplus::Graphics(dc).DrawImage(&buffer,0,0,int(r.right),int(r.bottom));
        if (msg==WM_PAINT) EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(w)==WA_INACTIVE) {
            POINT cursor{};
            GetCursorPos(&cursor);
            ScreenToClient(owner->window,&cursor);
            if (HWND(l)!=owner->window || owner->hit(cursor).action!=Action::downloads || GetKeyState(VK_LBUTTON)>=0)
                PostMessage(hwnd,WM_CLOSE,0,0);
        }
        break;
    case WM_KEYDOWN:
        if (w==VK_ESCAPE || (w=='J' && GetKeyState(VK_CONTROL)<0)) return DestroyWindow(hwnd);
        if (count && (w==VK_UP || w==VK_DOWN || w==VK_TAB)) {
            bool up = w==VK_UP || (w==VK_TAB && GetKeyState(VK_SHIFT)<0);
            int next = menu.hover<0 ? (up ? count-1 : 0) : (menu.hover+(up ? -1 : 1)+count)%count;
            menu.offset = std::clamp(menu.offset,next-menu.rows+1,next);
            hover(next,true);
        }
        if (w==VK_RETURN && menu.hover>=0 && menu.hover<count) owner->downloadAction(menu.hover);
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
        bool enabled = index!=menu.outside && (index<0 || (list[index]->operation ? button : list[index]->available));
        SetCursor(LoadCursor(nullptr,enabled ? IDC_HAND : IDC_ARROW));
        if (GetCapture()==hwnd && menu.pressed>=0 && menu.pressed<count &&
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
        if (menu.pressed>=0 && list[menu.pressed]->operation && pt.x<(menu.width-54)*owner->scale)
            menu.pressed = menu.outside;
        SetCapture(hwnd);
        return 0;
    case WM_LBUTTONUP: {
        int index = menu.pressed;
        if (GetCapture()==hwnd) ReleaseCapture();
        if (index!=menu.outside && index==hit()) owner->downloadAction(index);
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
