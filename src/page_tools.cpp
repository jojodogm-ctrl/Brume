#include "window.h"
#include "callback.h"
#include <shobjidl.h>
#include <wincrypt.h>
#include <cmath>
#include <ctime>
#include <fstream>

namespace brume {

std::filesystem::path Window::captureDestination() {
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))) return {};
    COMDLG_FILTERSPEC files[] = {{L"Image PNG",L"*.png"}};
    dialog->SetOptions(FOS_OVERWRITEPROMPT|FOS_PATHMUSTEXIST|FOS_FORCEFILESYSTEM|FOS_STRICTFILETYPES);
    dialog->SetTitle(L"Enregistrer la page complète");
    dialog->SetFileTypes(1,files);
    dialog->SetDefaultExtension(L"png");
    dialog->SetFileName(L"Capture Brume.png");
    ComPtr<IShellItem> file;
    if (!options.destination.empty() &&
        SUCCEEDED(SHCreateItemFromParsingName(options.destination.c_str(),nullptr,IID_PPV_ARGS(&file)))) {
        dialog->SetFolder(file.Get());
        file.Reset();
    }
    if (FAILED(dialog->Show(window)) || FAILED(dialog->GetResult(&file))) return {};
    PWSTR path = nullptr;
    if (FAILED(file->GetDisplayName(SIGDN_FILESYSPATH,&path))) return {};
    std::filesystem::path result(path);
    CoTaskMemFree(path);
    return result;
}

void Window::runPageTool(Action action) {
    auto& tab = current();
    if (!tab.web || !tab.pageReady || !isWebUrl(tab.page.url)) return notify(L"Ouvre une page web pour cet outil");
    auto id = tab.view;
    if (action==Action::installCapture) {
        auto path = captureDestination();
        if (ready && !path.empty() && id==current().view) exportCapture(std::move(path));
        return;
    }
    if (action!=Action::installPip) return;
    auto hr = tab.web->CallDevToolsProtocolMethod(L"Runtime.evaluate",
        LR"JS({"userGesture":true,"awaitPromise":true,"returnByValue":true,"expression":"(async()=>{if(document.pictureInPictureElement){await document.exitPictureInPicture();return true} const area=v=>v.clientWidth*v.clientHeight; const video=Array.from(document.querySelectorAll('video')).filter(v=>v.readyState&&v.videoWidth&&!v.disablePictureInPicture).sort((a,b)=>area(b)-area(a))[0];if(!video||!document.pictureInPictureEnabled)return false;await video.requestPictureInPicture();return true})()"})JS",
        HANDLER(ICoreWebView2CallDevToolsProtocolMethodCompletedHandler,
        [this,id,life=std::weak_ptr(lifetime)](HRESULT hr,LPCWSTR json) {
            if (life.expired() || id!=current().view) return;
            if (FAILED(hr) || !json || !wcsstr(json,L"\"value\":true"))
                notify(L"Lance une vidéo compatible sur cette page");
        }));
    if (FAILED(hr)) notify(L"Vidéo flottante indisponible");
}

void Window::exportCapture(std::filesystem::path path) {
    auto valid = [this,life=std::weak_ptr(lifetime),id=current().view,nav=current().navigation] {
        return !life.expired() && current().view==id && current().navigation==nav;
    };
    notify(L"Capture de la page entière…");
    auto hr = current().web->CallDevToolsProtocolMethod(L"Page.getLayoutMetrics",L"{}",
        HANDLER(ICoreWebView2CallDevToolsProtocolMethodCompletedHandler,
        [this,valid,path](HRESULT status,LPCWSTR data) {
            if (!valid()) return;
            auto size = SUCCEEDED(status) && data ? wcsstr(data,L"\"cssContentSize\":{") : nullptr;
            auto dimension = [size](LPCWSTR name) {
                auto p = size ? wcsstr(size,name) : nullptr;
                return p ? std::ceil(std::wcstod(p+wcslen(name),nullptr)) : 0.;
            };
            auto w = dimension(L"\"width\":"), h = dimension(L"\"height\":");
            if (!(w>0 && h>0 && w<=32767 && h<=32767 && w*h<=48000000))
                return notify(L"Page trop grande ou dimensions indisponibles");
            auto params = std::wstring(LR"({"format":"png","captureBeyondViewport":true,"clip":{"x":0,"y":0,"scale":1,"width":)")+
                          std::to_wstring(int(w))+L",\"height\":"+std::to_wstring(int(h))+L"}}";
            auto hr = current().web->CallDevToolsProtocolMethod(L"Page.captureScreenshot",params.c_str(),
                HANDLER(ICoreWebView2CallDevToolsProtocolMethodCompletedHandler,
                [this,valid,path](HRESULT result,LPCWSTR json) {
                    if (!valid()) return;
                    auto start = SUCCEEDED(result) && json ? wcsstr(json,L"\"data\":\"") : nullptr;
                    if (!start) return notify(L"Capture indisponible");
                    start += 8;
                    auto end = wcschr(start,L'"');
                    if (!end || end-start>192*1024*1024) return notify(L"Capture trop grande");
                    DWORD length = DWORD(end-start), bytes = 0;
                    if (!CryptStringToBinaryW(start,length,CRYPT_STRING_BASE64,nullptr,&bytes,nullptr,nullptr))
                        return notify(L"Image illisible");
                    std::vector<BYTE> png(bytes);
                    if (!CryptStringToBinaryW(start,length,CRYPT_STRING_BASE64,png.data(),&bytes,nullptr,nullptr) ||
                        bytes<8 || memcmp(png.data(),"\x89PNG\r\n\x1a\n",8)) return notify(L"Image illisible");
                    std::ofstream out(path,std::ios::binary);
                    out.write(reinterpret_cast<const char*>(png.data()),bytes);
                    out.close();
                    if (!out) return notify(L"Impossible d’enregistrer la capture");
                    auto item = std::make_shared<Download>();
                    item->file.path = path;
                    item->file.time = std::time(nullptr);
                    item->file.bytes = bytes;
                    item->available = true;
                    transfers.push_front(item);
                    library.rememberDownload(item->file);
                    downloadsChanged(false);
                    notify(L"Capture PNG enregistrée");
                }));
            if (FAILED(hr)) notify(L"Capture indisponible");
        }));
    if (FAILED(hr)) notify(L"Capture indisponible");
}
}
