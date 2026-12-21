#include "browser.h"
#include "callback.h"

namespace brume {

bool isLocalPdf(const std::wstring& url) {
    return url.starts_with(L"file:///") && !_wcsicmp(url.c_str()+url.size()-4,L".pdf");
}

HRESULT Browser::createPdfView(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler* handler) {
    auto env = QUERY(environment.Get(),ICoreWebView2Environment10);
    ComPtr<ICoreWebView2ControllerOptions> config;
    if (!env || FAILED(env->CreateCoreWebView2ControllerOptions(&config)) ||
        FAILED(config->put_ProfileName(L"BrumePDF")) ||
        FAILED(config->put_IsInPrivateModeEnabled(TRUE))) return E_FAIL;
    return env->CreateCoreWebView2ControllerWithOptions(content,config.Get(),handler);
}

bool Browser::sendPdf(Tab& tab) {
    auto env = QUERY(environment.Get(),ICoreWebView2Environment14);
    auto web = QUERY(tab.web.Get(),ICoreWebView2_23);
    LPWSTR raw = nullptr;
    if (!env || !web || FAILED(web->get_Source(&raw)) || !raw) return false;
    std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> source(raw,CoTaskMemFree);
    if (wcscmp(raw,tab.source())) return false;
    ComPtr<ICoreWebView2FileSystemHandle> file;
    if (FAILED(env->CreateWebFileSystemFileHandle(tab.pdf.c_str(),COREWEBVIEW2_FILE_SYSTEM_HANDLE_PERMISSION_READ_ONLY,
                                                   &file))) return false;
    IUnknown* item = file.Get();
    ComPtr<ICoreWebView2ObjectCollection> objects;
    return SUCCEEDED(env->CreateObjectCollection(1,&item,&objects)) &&
           SUCCEEDED(web->PostWebMessageAsJsonWithAdditionalObjects(L"\"pdf\"",objects.Get()));
}

}
