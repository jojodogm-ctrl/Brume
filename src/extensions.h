#pragma once

#include <windows.h>
#include <wrl/client.h>
#include <WebView2.h>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace brume {

struct Extension {
    std::wstring id, name;
    bool enabled;
};

using ExtensionResult = std::function<void(HRESULT, std::vector<Extension>)>;

Microsoft::WRL::ComPtr<ICoreWebView2EnvironmentOptions> extensionOptions();
void listExtensions(ICoreWebView2* web, ExtensionResult done);
void installExtension(ICoreWebView2* web, const std::filesystem::path& folder, ExtensionResult done,
                      std::function<void(const std::wstring&)> installed = {});
void changeExtension(ICoreWebView2* web, const std::wstring& id, bool enabled, bool remove, ExtensionResult done);

}
