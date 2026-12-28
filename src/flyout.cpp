#include "window.h"
#include "callback.h"
#include <algorithm>
#include <dwmapi.h>

namespace brume {
namespace {
constexpr wchar_t panelClass[] = L"Brume.Extension";
constexpr UINT openLink = WM_APP+6;

constexpr UINT revealTimer = 1;
constexpr UINT closeTimer = 2;
constexpr DWORD dialogStyle = WS_POPUP | WS_CLIPCHILDREN | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;

RECT dialogBounds(HWND owner, int width, int height) {
    UINT dpi = GetDpiForWindow(owner);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    GetMonitorInfo(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&info);
    RECT rect{0,0,MulDiv(width,dpi,96),MulDiv(height,dpi,96)}, parent{};
    GetWindowRect(owner,&parent);
    AdjustWindowRectExForDpi(&rect,dialogStyle,FALSE,WS_EX_TOOLWINDOW,dpi);
    auto area = info.rcWork;
    LONG w = std::min(rect.right-rect.left,area.right-area.left);
    LONG h = std::min(rect.bottom-rect.top,area.bottom-area.top);
    LONG x = std::clamp((parent.left+parent.right-w)/2,area.left,area.right-w);
    LONG y = std::clamp((parent.top+parent.bottom-h)/2,area.top,area.bottom-h);
    return {x,y,x+w,y+h};
}

void fit(const auto& view) {
    RECT bounds{};
    GetClientRect(view.hwnd,&bounds);
    if (!view.settings) InflateRect(&bounds,-1,-1);
    if (view.controller) view.controller->put_Bounds(bounds);
}

std::wstring panelScript(const std::wstring& id,int target) {
    return std::wstring(LR"JS(((id, windowId)=>{
        if(self!==top || location.protocol!=='chrome-extension:' || location.hostname!==id) return;
        const tabs=globalThis.chrome?.tabs;
        if(id==='mmioliijnhnoblpgimnlajmefafdfilb' && chrome.tabCapture?.capture){
            const capture=chrome.tabCapture.capture.bind(chrome.tabCapture);
            chrome.tabCapture.capture=(options,done)=>capture(options,stream=>{
                if(stream){
                    document.documentElement.dataset.brumeCapture='active';
                    return done(stream);
                }
                void chrome.runtime.lastError;
                const fallback=()=>{
                    if(!document.body) return;
                    const box=document.createElement('main');
                    box.id='brume-audio-unavailable';
                    box.style.cssText='width:290px;background:#232829;color:white;padding:22px;font:14px/1.5 Segoe UI';
                    const title=document.createElement('strong');
                    title.textContent='Shazam';
                    const note=document.createElement('p');
                    note.textContent='Le son de cet onglet est inaccessible. Shazam peut écouter la musique autour de toi avec ton micro.';
                    const link=document.createElement('a');
                    link.href='https://www.shazam.com/fr-fr/';
                    link.target='_blank';
                    link.textContent='Ouvrir Shazam sur le Web ↗';
                    link.style.cssText='color:#e6e6e6;font-weight:600';
                    box.append(title,note,link);
                    document.body.replaceChildren(box);
                };
                if(document.readyState==='loading') addEventListener('DOMContentLoaded',fallback,{once:true});
                else fallback();
            });
        }
        if(windowId>0 && tabs?.query){
            const query=tabs.query.bind(tabs);
            tabs.query=(filter,...args)=>{
                if(filter?.active && (filter.windowId===(chrome.windows?.WINDOW_ID_CURRENT ?? -2) ||
                   (filter.windowId==null && filter.currentWindow!==false && filter.lastFocusedWindow!==false))){
                    filter={...filter,windowId};
                    delete filter.currentWindow;
                    delete filter.lastFocusedWindow;
                }
                return query(filter,...args);
            };
            const url=new URL(location.href);
            if(url.pathname==='/ui/popup/index.html' && chrome.runtime?.getManifest().name==='Dark Reader'){
                const port=chrome.runtime.connect({name:'brume-window-'+windowId});
                addEventListener('pagehide',()=>port.disconnect(),{once:true});
            }
            if(url.pathname==='/popup-fenix.html' && !url.searchParams.has('tabId')){
                query({windowId,active:true}, matches=>{
                    const tab=matches?.[0];
                    if(chrome.runtime.lastError || !(tab?.id>0)){
                        globalThis.brumePanelSize?.('no-target');
                        return;
                    }
                    url.searchParams.set('tabId',tab.id);
                    location.replace(url.href);
                });
                return;
            }
        }
        addEventListener('DOMContentLoaded',()=>{
            const body=document.body;
            if(!body) return;
            const panes=[...body.querySelectorAll('#panes > *')];
            let previous='';
            const measure=()=>{
                if(body.classList.contains('loading') || !globalThis.brumePanelSize) return;
                const rect=body.getBoundingClientRect();
                const style=getComputedStyle(body);
                let left=rect.left, right=rect.right;
                for(const panel of panes){
                    const box=panel.getBoundingClientRect();
                    if(!box.width) continue;
                    left=Math.min(left,box.left);
                    right=Math.max(right,box.right);
                }
                const w=Math.ceil(Math.max(right-left,body.scrollWidth)+parseFloat(style.marginLeft)+parseFloat(style.marginRight));
                const h=Math.ceil(Math.max(rect.height,body.scrollHeight)+parseFloat(style.marginTop)+parseFloat(style.marginBottom));
                const message='size '+w+' '+h;
                if(w>0 && h>0 && previous!==message){
                    previous=message;
                    globalThis.brumePanelSize(message);
                }
            };
            const observer=new ResizeObserver(measure);
            observer.observe(body);
            for(const pane of panes) observer.observe(pane);
            new MutationObserver(measure).observe(body,{attributes:true,attributeFilter:['class']});
            measure();
            setTimeout(measure,120);
            setTimeout(measure,500);
        },{once:true});
    })(')JS")+id+L"',"+std::to_wstring(target)+L")";
}
}

void Window::restoreVolume(const Tab& tab) {
    // A discarded WebView gets a new Chromium tab ID. Restore only in the extension's isolated world.
    auto id = volumeId();
    if (id.empty()) return;
    ComPtr<ICoreWebView2DevToolsProtocolEventReceiver> contexts;
    auto web = tab.web;
    if (FAILED(web->GetDevToolsProtocolEventReceiver(L"Runtime.executionContextCreated",&contexts))) return;
    EventRegistrationToken token{};
    auto hr = contexts->add_DevToolsProtocolEventReceived(HANDLER(ICoreWebView2DevToolsProtocolEventReceivedEventHandler,
        [id,level=tab.volume](ICoreWebView2* sender,auto* args) {
            LPWSTR raw = nullptr;
            if (FAILED(args->get_ParameterObjectAsJson(&raw)) || !raw) return;
            std::wstring context(raw);
            CoTaskMemFree(raw);
            if (context.find(L"\"origin\":\"chrome-extension://"+id+L"\"")==context.npos) return;
            constexpr std::wstring_view field = L"\"uniqueId\":\"";
            auto unique = context.find(field);
            if (unique==context.npos) return;
            unique += field.size();
            auto key = context.substr(unique,context.find(L'"',unique)-unique);
            if (key.empty() || key.find_first_not_of(L"0123456789-.")!=key.npos) return;
            auto expression = L"self===top && chrome.runtime.id==='"+id+
                              L"' && chrome.runtime.sendMessage({restore:"+std::to_wstring(level)+L"})";
            auto params = L"{\"uniqueContextId\":\""+key+L"\",\"expression\":\""+expression+L"\"}";
            sender->CallDevToolsProtocolMethod(L"Runtime.evaluate",params.c_str(),nullptr);
        }),&token);
    if (FAILED(hr)) return;
    hr = web->CallDevToolsProtocolMethod(L"Runtime.enable",L"{}",
        HANDLER(ICoreWebView2CallDevToolsProtocolMethodCompletedHandler,
        [web,contexts,token](HRESULT,LPCWSTR) {
            contexts->remove_DevToolsProtocolEventReceived(token);
            web->CallDevToolsProtocolMethod(L"Runtime.disable",L"{}",nullptr);
        }));
    if (FAILED(hr)) contexts->remove_DevToolsProtocolEventReceived(token);
}

void Window::positionExtension() {
    auto view = flyout;
    if (!view || !view->hwnd || view->settings) return;
    auto it = std::find_if(shortcuts.begin(),shortcuts.end(),[&](const auto& s){return s.id==view->id;});
    auto* button = control({Action::extensionButton,int(it-shortcuts.begin())});
    if (!button) button = control({Action::addons,-2});
    if (it==shortcuts.end() || !button) {
        PostMessage(view->hwnd,WM_CLOSE,0,0);
        return;
    }
    RECT icon = pixels(button->box,scale), client{};
    GetClientRect(window,&client);
    MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&icon),2);
    MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&client),2);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    GetMonitorInfo(MonitorFromRect(&icon,MONITOR_DEFAULTTONEAREST),&info);
    RECT area{};
    if (!IntersectRect(&area,&info.rcWork,&client)) area = client;
    UINT dpi = GetDpiForWindow(window);
    auto px = [dpi](int n) -> LONG { return MulDiv(n,dpi,96); };
    InflateRect(&area,-px(6),-px(6));
    LONG w = std::min(px(view->size.cx)+2,area.right-area.left);
    LONG y = std::max(icon.bottom+px(2),area.top);
    LONG h = std::min(px(view->size.cy)+2,area.bottom-y);
    if (h<px(view->size.cy)+2 && PtInRect(&info.rcWork,{icon.left,icon.top}))
        h=std::min(px(view->size.cy)+2,info.rcWork.bottom-y-px(6));
    if (w<8 || h<8) return;
    LONG x = std::clamp((icon.left+icon.right-w)/2,area.left,area.right-w);
    SetWindowPos(view->hwnd,nullptr,x,y,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
    if (view->controller) view->controller->NotifyParentWindowPositionChanged();
}

void Window::revealExtension() {
    auto view = flyout;
    if (!view || !view->hwnd || view->shown) return;
    KillTimer(view->hwnd,revealTimer);
    view->shown = true;
    if (!IsWindowVisible(window) || IsIconic(window)) return;
    ShowWindow(view->hwnd,SW_SHOWNORMAL);
    if (view->controller) view->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

LRESULT CALLBACK Window::extensionProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    auto owner = reinterpret_cast<Window*>(GetWindowLongPtr(hwnd,GWLP_USERDATA));
    if (message==WM_NCCREATE) {
        owner = static_cast<Window*>(reinterpret_cast<CREATESTRUCT*>(l)->lpCreateParams);
        SetWindowLongPtr(hwnd,GWLP_USERDATA,LONG_PTR(owner));
    }
    if (!owner || !owner->flyout) return DefWindowProc(hwnd,message,w,l);
    auto view = owner->flyout;
    if (view->hwnd && view->hwnd!=hwnd) return DefWindowProc(hwnd,message,w,l);
    switch (message) {
    case WM_SIZE:
        if (!view->settings && w!=SIZE_MINIMIZED) {
            int radius = MulDiv(16,GetDpiForWindow(hwnd),96);
            auto shape = CreateRoundRectRgn(0,0,LOWORD(l)+1,HIWORD(l)+1,radius,radius);
            if (!SetWindowRgn(hwnd,shape,TRUE)) DeleteObject(shape);
        }
        if (view->controller) fit(*view);
        break;
    case WM_ERASEBKGND:
        if (!view->settings) {
            RECT rect{};
            GetClientRect(hwnd,&rect);
            SetDCBrushColor(HDC(w),RGB(68,68,73));
            FillRect(HDC(w),&rect,HBRUSH(GetStockObject(DC_BRUSH)));
            return TRUE;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(w)==WA_INACTIVE && !view->settings && view->shown) PostMessage(hwnd,WM_CLOSE,0,0);
        break;
    case WM_TIMER:
        if (w==revealTimer) owner->revealExtension();
        if (w==closeTimer && !view->signingIn) PostMessage(hwnd,WM_CLOSE,0,0);
        return 0;
    case WM_DPICHANGED: {
        if (!view->settings) {
            owner->positionExtension();
            return 0;
        }
        auto r = *reinterpret_cast<RECT*>(l);
        SetWindowPos(hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
        break;
    }
    case WM_CLOSE: {
        bool restore = GetActiveWindow()==hwnd;
        DestroyWindow(hwnd);
        if (restore && owner->ready && GetActiveWindow()==owner->window) owner->focusPage();
        return 0;
    }
    case WM_SETFOCUS:
        if (view->controller) view->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        break;
    case WM_KEYDOWN:
        if (w==VK_ESCAPE) PostMessage(hwnd,WM_CLOSE,0,0);
        break;
    case openLink: {
        auto url = std::move(view->link);
        if (!owner->ready) return 0;
        if (view->web && url.starts_with(view->origin)) view->web->Navigate(url.c_str());
        else if (url.starts_with(L"https://") && isWebUrl(url)) owner->open({url,{}});
        return 0;
    }
    case WM_DESTROY:
        // Close WebView2 while its child windows are still valid.
        SetWindowLongPtr(hwnd,GWLP_USERDATA,0);
        view->hwnd = nullptr;
        owner->flyout.reset();
        if (owner->ready) InvalidateRect(owner->window,nullptr,FALSE);
        if (owner->downloading(view->controller.Get())) {
            view->controller->put_IsVisible(FALSE);
            if (SUCCEEDED(view->controller->put_ParentWindow(owner->content))) break;
        }
        owner->closingView(view->web.Get());
        if (view->controller) view->controller->Close();
        break;
    }
    return DefWindowProc(hwnd,message,w,l);
}

void Window::closeExtension() {
    if (flyout && flyout->hwnd) DestroyWindow(flyout->hwnd);
}

void Window::showExtension(const Shortcut& item, const std::wstring& path, bool settings) {
    if (item.id.size()!=32 || item.id.find_first_not_of(L"abcdefghijklmnop")!=std::wstring::npos ||
        path.empty() || path.starts_with(L"/") || path.find_first_of(L":\\")!=std::wstring::npos ||
        path.find(L"..")!=std::wstring::npos) return notify(L"Panneau d’extension invalide");
    closeExtension();
    auto instance = GetModuleHandle(nullptr);
    WNDCLASSW cls{};
    cls.style = CS_DROPSHADOW;
    cls.hInstance = instance;
    cls.lpszClassName = panelClass;
    cls.lpfnWndProc = extensionProc;
    cls.hCursor = LoadCursor(nullptr,IDC_ARROW);
    cls.hbrBackground = HBRUSH(GetStockObject(BLACK_BRUSH));
    if (!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)
        return notify(L"Fenêtre d’extension indisponible");

    auto view = std::make_shared<ExtensionView>();
    view->id = item.id;
    view->origin = L"chrome-extension://"+item.id+L"/";
    view->url = view->origin+path;
    view->settings = settings;
    view->securePass = item.id==securePassId();
    if (path==L"popup-fenix.html") view->size.cx=740;
    DWORD style = settings ? dialogStyle : WS_POPUP | WS_CLIPCHILDREN;
    auto rect = settings ? dialogBounds(window,820,680) : RECT{0,0,380,600};
    flyout = view;
    view->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW,panelClass,item.name.c_str(),style,rect.left,rect.top,
                                 rect.right-rect.left,rect.bottom-rect.top,window,nullptr,instance,this);
    if (!view->hwnd) {
        flyout.reset();
        return notify(L"Création du panneau impossible");
    }
    BOOL dark = TRUE;
    DwmSetWindowAttribute(view->hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
    if (!settings) positionExtension();
    redraw();
    auto active = [this,weak=std::weak_ptr(view),life=std::weak_ptr(lifetime)] {
        auto panel = weak.lock();
        return !life.expired() && panel==flyout ? panel : nullptr;
    };
    auto fail = [this,active] {
        if (auto panel = active()) {
            PostMessage(panel->hwnd,WM_CLOSE,0,0);
            notify(L"Extension indisponible · Vérifie son installation");
        }
    };
    auto create = [this,active,fail](HRESULT result,ICoreWebView2Environment* env) {
        auto panel = active();
        if (!panel) return;
        if (FAILED(result) || !env) return fail();
        auto hr = env->CreateCoreWebView2Controller(panel->hwnd,
            HANDLER(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
            [this,active,fail](HRESULT status,ICoreWebView2Controller* ctrl) {
                auto panel = active();
                if (!panel) {
                    if (ctrl) ctrl->Close();
                    return;
                }
                if (FAILED(status) || !ctrl) return fail();
                panel->controller = ctrl;
                if (FAILED(ctrl->get_CoreWebView2(&panel->web))) return fail();
                listExtensions(panel->web.Get(),[this,active,fail](HRESULT status,std::vector<Extension> items) {
                    auto panel = active();
                    if (!panel) return;
                    if (FAILED(status) || !std::any_of(items.begin(),items.end(),[&](auto& item) {
                            return item.enabled && item.id==panel->id;
                        })) return fail();
                    if (!panel->securePass || securePassUpdated()) return attachExtension();
                    // Existing profiles keep the old service worker until the package is refreshed.
                    installExtension(panel->web.Get(),bundledExtension(Action::installSecurePass),
                        [this,active,fail](HRESULT hr,std::vector<Extension> items) {
                            auto panel = active();
                            if (!panel) return;
                            if (FAILED(hr) || !std::any_of(items.begin(),items.end(),[&](const auto& item) {
                                    return item.enabled && item.id==panel->id;
                                })) return fail();
                            markSecurePassUpdated();
                            attachExtension();
                        });
                });
            }));
        if (FAILED(hr)) fail();
    };
    ComPtr<ICoreWebView2Environment> env;
    if (current().web) {
        auto web = QUERY(current().web.Get(),ICoreWebView2_2);
        if (web && SUCCEEDED(web->get_Environment(&env))) return create(S_OK,env.Get());
    }
    startEngine(std::move(create));
}

void Window::attachExtension() {
    auto weak = std::weak_ptr(flyout);
    auto web = flyout->web.Get();
    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(web->get_Settings(&settings))) {
        applyPrivacy(settings.Get());
        settings->put_IsWebMessageEnabled(FALSE);
    }
    EventRegistrationToken token{};
    web->add_PermissionRequested(HANDLER(ICoreWebView2PermissionRequestedEventHandler,
        [this,weak,life=std::weak_ptr(lifetime)](auto*,auto* args) {
            if (!life.expired() && flyout && weak.lock()==flyout) filterPermission(args);
            else args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
        }),&token);
    if (auto tls = QUERY(web,ICoreWebView2_14))
        tls->add_ServerCertificateErrorDetected(HANDLER(ICoreWebView2ServerCertificateErrorDetectedEventHandler,
            [](auto*,auto* args) { args->put_Action(COREWEBVIEW2_SERVER_CERTIFICATE_ERROR_ACTION_CANCEL); }),&token);
    web->add_ProcessFailed(HANDLER(ICoreWebView2ProcessFailedEventHandler,
        [weak](auto*,auto* args) {
            auto panel = weak.lock();
            COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
            if (panel && panel->hwnd && SUCCEEDED(args->get_ProcessFailedKind(&kind)) &&
                (kind==COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                 kind==COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED))
                PostMessage(panel->hwnd,WM_CLOSE,0,0);
        }),&token);
    if (flyout->url==flyout->origin+L"brume-save.html") {
        if (auto v4 = QUERY(web,ICoreWebView2_4))
            v4->add_DownloadStarting(HANDLER(ICoreWebView2DownloadStartingEventHandler,
                [this,weak,life=std::weak_ptr(lifetime)](auto*,auto* args) {
                    if (!life.expired() && weak.lock()==flyout && flyout)
                        startDownload(current(),flyout->controller.Get(),args);
                    else args->put_Cancel(TRUE);
                }),&token);
    }
    auto navigate = [weak](auto* args, bool newWindow) {
        auto panel = weak.lock();
        if (!panel || !panel->hwnd) return false;
        LPWSTR raw = nullptr;
        args->get_Uri(&raw);
        std::wstring url = raw ? raw : L"";
        CoTaskMemFree(raw);
        if (panel->securePass && !newWindow && url.starts_with(L"https://login.bitdefender.com/")) {
            if (!panel->signingIn) {
                KillTimer(panel->hwnd,closeTimer);
                panel->signingIn = panel->settings = true;
                auto rect = dialogBounds(GetWindow(panel->hwnd,GW_OWNER),960,800);
                SetWindowLongPtr(panel->hwnd,GWL_STYLE,dialogStyle | (GetWindowLongPtr(panel->hwnd,GWL_STYLE)&WS_VISIBLE));
                SetWindowRgn(panel->hwnd,nullptr,FALSE);
                SetWindowPos(panel->hwnd,nullptr,rect.left,rect.top,rect.right-rect.left,rect.bottom-rect.top,
                             SWP_NOZORDER | SWP_FRAMECHANGED | SWP_NOACTIVATE);
                fit(*panel);
            }
            SetWindowText(panel->hwnd,L"Connexion Bitdefender  ·  login.bitdefender.com");
            return true;
        }
        if (panel->signingIn) {
            if (newWindow || !(url.starts_with(L"https://securepass.bitdefender.com/") ||
                               url.starts_with(L"https://securepass-auth.bitdefender.com/"))) return false;
            auto title = L"Connexion Bitdefender  ·  "+hostName(url);
            SetWindowText(panel->hwnd,title.c_str());
            return true;
        }
        bool internal = url.starts_with(panel->origin);
        if (internal && !newWindow) return true;
        BOOL user = FALSE;
        args->get_IsUserInitiated(&user);
        if (internal || (user && url.starts_with(L"https://") && isWebUrl(url))) {
            panel->link = std::move(url);
            PostMessage(panel->hwnd,openLink,0,0);
        }
        return false;
    };
    web->add_NavigationStarting(HANDLER(ICoreWebView2NavigationStartingEventHandler,
        [navigate,weak](auto*,auto* args) {
            if (!navigate(args,false)) args->put_Cancel(TRUE);
            else if (auto panel=weak.lock()) args->get_NavigationId(&panel->navigation);
        }),&token);
    web->add_NewWindowRequested(HANDLER(ICoreWebView2NewWindowRequestedEventHandler,
        [navigate](auto*,auto* args) {
            args->put_Handled(TRUE);
            navigate(args,true);
        }),&token);
    if (auto v18 = QUERY(web,ICoreWebView2_18))
        v18->add_LaunchingExternalUriScheme(HANDLER(ICoreWebView2LaunchingExternalUriSchemeEventHandler,
            [](auto*,auto* args) { args->put_Cancel(TRUE); }),&token);
    web->add_WindowCloseRequested(HANDLER(ICoreWebView2WindowCloseRequestedEventHandler,
        [weak](auto*,auto*) {
            auto panel = weak.lock();
            if (!panel || !panel->hwnd) return;
            // SecurePass closes its popup before the worker requests the login window.
            if (panel->securePass && !panel->signingIn && SetTimer(panel->hwnd,closeTimer,1800,nullptr)) return;
            PostMessage(panel->hwnd,WM_CLOSE,0,0);
        }),&token);
    flyout->controller->add_AcceleratorKeyPressed(HANDLER(ICoreWebView2AcceleratorKeyPressedEventHandler,
        [weak](auto*,auto* args) {
            UINT key = 0;
            args->get_VirtualKey(&key);
            if (auto panel=weak.lock(); panel && key==VK_ESCAPE) {
                args->put_Handled(TRUE);
                PostMessage(panel->hwnd,WM_CLOSE,0,0);
            }
        }),&token);
    web->add_NavigationCompleted(HANDLER(ICoreWebView2NavigationCompletedEventHandler,
        [this,weak,life=std::weak_ptr(lifetime)](auto*,auto* args) {
            auto panel = weak.lock();
            if (life.expired() || !panel || panel!=flyout) return;
            UINT64 navigation = 0;
            args->get_NavigationId(&navigation);
            if (navigation!=panel->navigation) return;
            BOOL ok = FALSE;
            args->get_IsSuccess(&ok);
            if (ok) {
                panel->loaded = true;
                if (panel->settings) revealExtension();
                else if (!panel->shown) SetTimer(panel->hwnd,revealTimer,1800,nullptr);
            } else if (!panel->loaded || panel->signingIn) {
                COREWEBVIEW2_WEB_ERROR_STATUS reason{};
                args->get_WebErrorStatus(&reason);
                if (reason==COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) return;
                PostMessage(panel->hwnd,WM_CLOSE,0,0);
                notify(panel->signingIn ? L"Impossible de charger la connexion Bitdefender" :
                                          L"Impossible d’ouvrir le panneau de l’extension");
            }
        }),&token);
    fit(*flyout);
    flyout->controller->put_IsVisible(TRUE);
    auto navigatePanel = [this,weak,life=std::weak_ptr(lifetime)](HRESULT hr,LPCWSTR) {
        auto panel = weak.lock();
        if (life.expired() || !panel || panel!=flyout) return;
        if (FAILED(hr) || FAILED(panel->web->Navigate(panel->url.c_str()))) {
            PostMessage(panel->hwnd,WM_CLOSE,0,0);
            notify(L"Extension indisponible");
        }
    };
    if (flyout->settings) return navigatePanel(S_OK,nullptr);

    if (SUCCEEDED(web->GetDevToolsProtocolEventReceiver(L"Runtime.bindingCalled",&flyout->sizes))) {
        flyout->sizes->add_DevToolsProtocolEventReceived(HANDLER(ICoreWebView2DevToolsProtocolEventReceivedEventHandler,
            [this,weak,life=std::weak_ptr(lifetime)](auto*,auto* args) {
                auto panel = weak.lock();
                if (life.expired() || !panel || panel!=flyout || panel->signingIn) return;
                LPWSTR raw = nullptr;
                if (FAILED(panel->web->get_Source(&raw)) || !raw) return;
                bool internal = std::wstring_view(raw).starts_with(panel->origin);
                CoTaskMemFree(raw);
                if (!internal) return;
                raw = nullptr;
                if (FAILED(args->get_ParameterObjectAsJson(&raw)) || !raw) return;
                std::wstring msg(raw);
                CoTaskMemFree(raw);
                if (msg.size()>256 || msg.find(L"\"name\":\"brumePanelSize\"")==msg.npos) return;
                auto payload = msg.find(L"\"payload\":\"");
                if (payload==msg.npos) return;
                auto value = msg.c_str()+payload+11;
                if (std::wstring_view(value).starts_with(L"no-target\"")) {
                    PostMessage(panel->hwnd,WM_CLOSE,0,0);
                    return notify(L"Onglet indisponible pour cette extension");
                }
                int volume = 0;
                if (swscanf(value,L"volume %3d",&volume)==1) {
                    if (panel->id==volumeId() && panel->targetWindow>0 && volume>=0 && volume<=100)
                        current().volume = volume;
                    return;
                }
                int width=0,height=0;
                if (swscanf(value,L"size %6d %6d",&width,&height)!=2) return;
                panel->size={std::clamp(width,180,820),std::clamp(height,48,900)};
                positionExtension();
                revealExtension();
            }),&token);
        web->CallDevToolsProtocolMethod(L"Runtime.enable",L"{}",nullptr);
        web->CallDevToolsProtocolMethod(L"Runtime.addBinding",LR"({"name":"brumePanelSize"})",nullptr);
    }

    auto setup = [this,weak,life=std::weak_ptr(lifetime),navigatePanel](HRESULT status,LPCWSTR json) {
        auto panel = weak.lock();
        if (life.expired() || !panel || panel!=flyout) return;
        // Each WebView is a separate extension window, even when two tabs share a URL.
        auto key = SUCCEEDED(status) && json ? wcsstr(json,L"\"windowId\"") : nullptr;
        if (key) swscanf(key,L"\"windowId\" :%d",&panel->targetWindow);
        auto script = panelScript(panel->id,panel->targetWindow);
        auto hr = panel->web->AddScriptToExecuteOnDocumentCreated(script.c_str(),
            HANDLER(ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler,navigatePanel));
        if (FAILED(hr)) navigatePanel(hr,nullptr);
    };
    if (current().web && !current().page.url.empty()) {
        auto hr = current().web->CallDevToolsProtocolMethod(L"Browser.getWindowForTarget",L"{}",
            HANDLER(ICoreWebView2CallDevToolsProtocolMethodCompletedHandler,setup));
        if (SUCCEEDED(hr)) return;
    }
    setup(S_FALSE,nullptr);
}
}
