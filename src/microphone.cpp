#include "window.h"
#include "callback.h"
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>

namespace brume {
namespace {
std::vector<std::wstring> inputs() {
    std::vector<std::wstring> names;
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDeviceCollection> collection;
    UINT count = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&devices))) ||
        FAILED(devices->EnumAudioEndpoints(eCapture,DEVICE_STATE_ACTIVE,&collection)) ||
        FAILED(collection->GetCount(&count))) return names;
    for (UINT i=0; i<count; ++i) {
        ComPtr<IMMDevice> device;
        ComPtr<IPropertyStore> properties;
        PROPVARIANT value{};
        if (SUCCEEDED(collection->Item(i,&device)) && SUCCEEDED(device->OpenPropertyStore(STGM_READ,&properties)) &&
            SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName,&value)) && value.vt==VT_LPWSTR && value.pwszVal)
            names.emplace_back(value.pwszVal);
        PropVariantClear(&value);
    }
    return names;
}

struct Prompt {
    const std::wstring& origin;
    std::wstring& device;
    std::vector<std::wstring> names;
};

INT_PTR CALLBACK promptProc(HWND dialog,UINT message,WPARAM w,LPARAM l) {
    if (message==WM_INITDIALOG) {
        auto& prompt = *reinterpret_cast<Prompt*>(l);
        SetWindowLongPtr(dialog,DWLP_USER,l);
        SetDlgItemText(dialog,101,prompt.origin.c_str());
        HWND list = GetDlgItem(dialog,102);
        SendMessage(list,CB_ADDSTRING,0,LPARAM(L"Microphone par défaut de Windows"));
        int selected = 0;
        for (auto& name : prompt.names) {
            int row = int(SendMessage(list,CB_ADDSTRING,0,LPARAM(name.c_str())));
            if (name==prompt.device) selected = row;
        }
        SendMessage(list,CB_SETCURSEL,selected,0);
        return TRUE;
    }
    if (message!=WM_COMMAND) return FALSE;
    int action = LOWORD(w);
    if (action==IDOK) {
        auto& prompt = *reinterpret_cast<Prompt*>(GetWindowLongPtr(dialog,DWLP_USER));
        int row = int(SendDlgItemMessage(dialog,102,CB_GETCURSEL,0,0));
        if (row<0 || row>int(prompt.names.size())) return TRUE;
        prompt.device = row ? prompt.names[row-1] : L"";
    } else if (action!=IDCANCEL && action!=IDNO) return FALSE;
    EndDialog(dialog,action);
    return TRUE;
}

std::wstring originOf(const std::wstring& url) {
    if (!isWebUrl(url)) return {};
    return url.substr(0,url.find_first_of(L"/?#",url.find(L"://")+3));
}
}

int Window::chooseMicrophone(const std::wstring& origin, std::wstring& device) {
    if (GetForegroundWindow()!=window) return IDCANCEL;
    Prompt prompt{origin,device,inputs()};
    return int(DialogBoxParam(GetModuleHandle(nullptr),L"MICROPHONE",window,promptProc,LPARAM(&prompt)));
}

void Window::requestMicrophone(Tab& tab, std::wstring request) {
    auto origin = originOf(tab.page.url);
    auto web = tab.web;
    auto active = [this,web,life=std::weak_ptr(lifetime),navigation=tab.navigation,origin] {
        return !life.expired() && ready && current().web==web && current().navigation==navigation &&
               originOf(current().page.url)==origin && !minimized && panel==Action::none && !options[pref::microphone];
    };
    auto reply = [web,request,active](bool allow=false,const std::wstring& name=L"") {
        auto result = request+(allow && active() ? L":allow:"+name : L":deny");
        web->PostWebMessageAsString(result.c_str());
    };
    auto host = hostName(origin);
    host = host.substr(0,host.starts_with(L"[") ? host.find(L']')+1 : host.find(L':'));
    if (!active() || microphoneDialog || (!origin.starts_with(L"https://") && host!=L"localhost" &&
        host!=L"127.0.0.1" && host!=L"[::1]")) return reply();
    auto view = QUERY(web.Get(),ICoreWebView2_13);
    ComPtr<ICoreWebView2Profile> profile;
    if (!view || FAILED(view->get_Profile(&profile))) return reply();
    auto permissions = QUERY(profile.Get(),ICoreWebView2Profile4);
    if (!permissions) return reply();
    constexpr auto mic = COREWEBVIEW2_PERMISSION_KIND_MICROPHONE;
    auto hr = permissions->GetNonDefaultPermissionSettings(HANDLER(ICoreWebView2GetNonDefaultPermissionSettingsCompletedHandler,
        [this,permissions,active,reply,origin,change=request.starts_with(L"microphone:change:")](HRESULT status,auto* list) {
            UINT32 count = 0;
            if (!active() || FAILED(status) || !list || FAILED(list->get_Count(&count))) return reply();
            for (UINT32 i=0; i<count; ++i) {
                ComPtr<ICoreWebView2PermissionSetting> item;
                COREWEBVIEW2_PERMISSION_KIND kind{};
                COREWEBVIEW2_PERMISSION_STATE state{};
                LPWSTR raw = nullptr;
                if (FAILED(list->GetValueAtIndex(i,&item)) || FAILED(item->get_PermissionKind(&kind))) return reply();
                if (kind!=mic) continue;
                if (FAILED(item->get_PermissionOrigin(&raw)) || !raw) return reply();
                auto site = originOf(raw);
                CoTaskMemFree(raw);
                if (site!=origin) continue;
                if (FAILED(item->get_PermissionState(&state)) || state==COREWEBVIEW2_PERMISSION_STATE_DENY) return reply();
                if (state==COREWEBVIEW2_PERMISSION_STATE_ALLOW && !change)
                    if (auto name = library.microphone(origin)) return reply(true,*name);
                break;
            }
            queue([this,permissions,active,reply,origin] {
                if (!active() || microphoneDialog) return reply();
                auto name = library.microphone(origin).value_or(L"");
                microphoneDialog = true;
                int choice = chooseMicrophone(origin,name);
                microphoneDialog = false;
                if (!active() || (choice!=IDOK && choice!=IDNO)) return reply();
                bool allow = choice==IDOK;
                auto state = allow ? COREWEBVIEW2_PERMISSION_STATE_ALLOW : COREWEBVIEW2_PERMISSION_STATE_DENY;
                auto hr = permissions->SetPermissionState(mic,origin.c_str(),state,
                    HANDLER(ICoreWebView2SetPermissionStateCompletedHandler,[this,origin,name,allow,active,reply](HRESULT hr) {
                        if (FAILED(hr) || !active()) return reply();
                        if (!library.setMicrophone(origin,allow ? std::optional(name) : std::nullopt)) return reply();
                        reply(allow,name);
                    }));
                if (FAILED(hr)) reply();
            });
        }));
    if (FAILED(hr)) reply();
}
}
