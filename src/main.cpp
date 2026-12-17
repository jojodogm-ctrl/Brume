#include "window.h"
#include "defaults.h"
#include <shlobj.h>
#include <algorithm>
#include <list>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR command, int show) {
    std::wstring argument(command);
    if (argument==L"--register-browser") return brume::registerBrowser() ? 0 : 1;
    if (argument==L"--unregister-browser") return brume::registerBrowser(true) ? 0 : 1;
    if (argument.size()>1 && argument.front()==L'"' && argument.back()==L'"')
        argument = argument.substr(1,argument.size()-2);
    auto url = brume::launchTarget(argument);
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\Brume.Browser");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return brume::forwardLaunch(url.empty() ? L"" : argument) ? 0 : 1;
    }
    if (FAILED(OleInitialize(nullptr))) return 1;
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 1;
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return 1;
    auto directory = std::filesystem::path(local) / "Brume";
    CoTaskMemFree(local);
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    int status = 0;
    brume::updates::Package update;
    {
        std::list<std::unique_ptr<brume::Window>> windows;
        auto& browser = *windows.emplace_back(std::make_unique<brume::Window>(directory));
        browser.onNewWindow = [&](std::unique_ptr<brume::Window> next) {
            HWND hwnd = windows.emplace_back(std::move(next))->handle();
            SetPropW(hwnd,L"Brume.Ready",HANDLE(1));
            ShowWindow(hwnd,SW_SHOW);
            UpdateWindow(hwnd);
            SetForegroundWindow(hwnd);
        };
        if (ec || !browser.create(url)) {
            MessageBoxW(nullptr, L"Impossible de créer la fenêtre ou le profil local.", L"Brume", MB_ICONERROR);
            status = 1;
        } else {
            SetPropW(browser.handle(),L"Brume.Ready",HANDLE(1));
            ShowWindow(browser.handle(), show);
            UpdateWindow(browser.handle());
            browser.startUpdates();
            MSG msg{};
            while (!windows.empty() && GetMessage(&msg, nullptr, 0, 0) > 0) {
                if (std::none_of(windows.begin(),windows.end(),[&](auto& w){return w->translate(msg);})) {
                    TranslateMessage(&msg);
                    DispatchMessage(&msg);
                }
                for (auto it=windows.begin();it!=windows.end();) {
                    if (IsWindow((*it)->handle())) {
                        ++it;
                        continue;
                    }
                    bool primary = it==windows.begin();
                    if (!(*it)->installOnExit.file.empty()) {
                        update = std::move((*it)->installOnExit);
                        for (auto& w : windows) if (w!=*it) PostMessage(w->handle(),WM_CLOSE,0,0);
                    }
                    it = windows.erase(it);
                    if (primary && !windows.empty() && update.file.empty()) windows.front()->startUpdates();
                }
            }
        }
    }
    Gdiplus::GdiplusShutdown(token);
    OleUninitialize();
    if (mutex) CloseHandle(mutex);
    if (!update.file.empty() && !brume::updates::install(update)) {
        MessageBoxW(nullptr,L"Impossible de vérifier ou d’ouvrir la mise à jour. Relance Brume pour réessayer.",
                    L"Brume",MB_ICONERROR);
        return 1;
    }
    return status;
}
