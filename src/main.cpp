#include "window.h"
#include <shlobj.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR command, int show) {
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\Brume.Browser");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND previous = FindWindow(brume::windowClass, nullptr)) {
            if (IsIconic(previous)) ShowWindow(previous, SW_RESTORE);
            SetForegroundWindow(previous);
        }
        CloseHandle(mutex);
        return 0;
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
        std::wstring url(command);
        if (url.size() > 1 && url.front() == L'"' && url.back() == L'"') url = url.substr(1,url.size()-2);
        if (ec || !browser.create(brume::isWebUrl(url) ? url : L"")) {
            MessageBoxW(nullptr, L"Impossible de créer la fenêtre ou le profil local.", L"Brume", MB_ICONERROR);
            status = 1;
        } else {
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
