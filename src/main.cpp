#include "window.h"
#include "defaults.h"
#include <shlobj.h>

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
        brume::Window browser(directory);
        if (ec || !browser.create(url)) {
            MessageBoxW(nullptr, L"Impossible de créer la fenêtre ou le profil local.", L"Brume", MB_ICONERROR);
            status = 1;
        } else {
            SetPropW(browser.handle(),L"Brume.Ready",HANDLE(1));
            ShowWindow(browser.handle(), show);
            UpdateWindow(browser.handle());
            browser.startUpdates();
            MSG msg{};
            while (GetMessage(&msg, nullptr, 0, 0) > 0) {
                if (browser.translate(msg)) continue;
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            update = std::move(browser.installOnExit);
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
