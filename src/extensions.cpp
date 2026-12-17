#include "extensions.h"
#include "callback.h"
#include <shlwapi.h>
#include <memory>

namespace brume {
namespace {
using Microsoft::WRL::ComPtr;
using Profile = ComPtr<ICoreWebView2Profile7>;

// The SDK's WebView2EnvironmentOptions.h needs WRL implements.h, missing in MinGW.
class Options final : public ICoreWebView2EnvironmentOptions, public ICoreWebView2EnvironmentOptions6 {
    std::atomic<ULONG> references{1};
    std::wstring arguments, language, version = L"159.0.4402.50";
    BOOL singleSignOn = FALSE, extensions = TRUE;

    static HRESULT read(const std::wstring& text, LPWSTR* out) {
        if (!out) return E_POINTER;
        *out = nullptr;
        return text.empty() ? S_OK : SHStrDupW(text.c_str(), out);
    }

    static HRESULT write(std::wstring& text, LPCWSTR value) {
        try {
            text = value ? value : L"";
            return S_OK;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }

public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id == IID_IUnknown || id == IID_ICoreWebView2EnvironmentOptions)
            *out = static_cast<ICoreWebView2EnvironmentOptions*>(this);
        else if (id == IID_ICoreWebView2EnvironmentOptions6)
            *out = static_cast<ICoreWebView2EnvironmentOptions6*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override {
        auto left = --references;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE get_AdditionalBrowserArguments(LPWSTR* out) override { return read(arguments, out); }
    HRESULT STDMETHODCALLTYPE put_AdditionalBrowserArguments(LPCWSTR value) override { return write(arguments, value); }
    HRESULT STDMETHODCALLTYPE get_Language(LPWSTR* out) override { return read(language, out); }
    HRESULT STDMETHODCALLTYPE put_Language(LPCWSTR value) override { return write(language, value); }
    HRESULT STDMETHODCALLTYPE get_TargetCompatibleBrowserVersion(LPWSTR* out) override { return read(version, out); }
    HRESULT STDMETHODCALLTYPE put_TargetCompatibleBrowserVersion(LPCWSTR value) override { return write(version, value); }
    HRESULT STDMETHODCALLTYPE get_AllowSingleSignOnUsingOSPrimaryAccount(BOOL* out) override {
        if (!out) return E_POINTER;
        *out = singleSignOn;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE put_AllowSingleSignOnUsingOSPrimaryAccount(BOOL value) override {
        singleSignOn = value;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_AreBrowserExtensionsEnabled(BOOL* out) override {
        if (!out) return E_POINTER;
        *out = extensions;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE put_AreBrowserExtensionsEnabled(BOOL value) override {
        extensions = value;
        return S_OK;
    }
};

HRESULT getProfile(ICoreWebView2* web, Profile& result) {
    if (!web) return E_POINTER;
    auto view = QUERY(web, ICoreWebView2_13);
    if (!view) return E_NOINTERFACE;
    ComPtr<ICoreWebView2Profile> profile;
    HRESULT hr = view->get_Profile(&profile);
    if (FAILED(hr)) return hr;
    result = QUERY(profile.Get(), ICoreWebView2Profile7);
    return result ? S_OK : E_NOINTERFACE;
}

HRESULT describe(ICoreWebView2BrowserExtension* item, Extension& value) {
    LPWSTR raw = nullptr;
    HRESULT hr = item->get_Id(&raw);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> id(raw, CoTaskMemFree);
    if (FAILED(hr)) return hr;
    raw = nullptr;
    hr = item->get_Name(&raw);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> name(raw, CoTaskMemFree);
    if (FAILED(hr)) return hr;
    if (!id || !name) return E_UNEXPECTED;
    BOOL enabled = FALSE;
    hr = item->get_IsEnabled(&enabled);
    if (SUCCEEDED(hr)) value = {id.get(), name.get(), enabled != FALSE};
    return hr;
}

struct Change {
    std::wstring id;
    bool enabled, remove;
};

void fetch(Profile profile, ExtensionResult done, Change change = {}) {
    HRESULT hr = profile->GetBrowserExtensions(HANDLER(ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler,
        [profile, done, change](HRESULT status, ICoreWebView2BrowserExtensionList* list) {
            if (FAILED(status)) return done(status, {});
            if (!list) return done(E_UNEXPECTED, {});
            UINT32 count = 0;
            status = list->get_Count(&count);
            if (FAILED(status)) return done(status, {});
            std::vector<Extension> items;
            for (UINT32 i = 0; i < count; ++i) {
                ComPtr<ICoreWebView2BrowserExtension> item;
                status = list->GetValueAtIndex(i, &item);
                if (FAILED(status)) return done(status, {});
                if (!item) return done(E_UNEXPECTED, {});
                Extension value{};
                status = describe(item.Get(), value);
                if (FAILED(status)) return done(status, {});
                // WebView2 also reports its built-in Clipboard and PDF components.
                if (value.id == L"dgiklkfkllikcanfonkcabmbdfmgleag" ||
                    value.id == L"mhjfbmdgcfjbbpaeojofohoefgiehjai") continue;
                if (change.id.empty()) {
                    items.push_back(std::move(value));
                    continue;
                }
                if (change.id != value.id) continue;
                auto refresh = [profile, done](HRESULT result) {
                    if (FAILED(result)) return done(result, {});
                    fetch(profile, done);
                };
                if (change.remove)
                    status = item->Remove(HANDLER(ICoreWebView2BrowserExtensionRemoveCompletedHandler, refresh));
                else
                    status = item->Enable(change.enabled, HANDLER(ICoreWebView2BrowserExtensionEnableCompletedHandler, refresh));
                if (FAILED(status)) done(status, {});
                return;
            }
            if (!change.id.empty()) return done(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), {});
            done(S_OK, std::move(items));
        }));
    if (FAILED(hr)) done(hr, {});
}
}

ComPtr<ICoreWebView2EnvironmentOptions> extensionOptions() {
    ComPtr<ICoreWebView2EnvironmentOptions> options;
    options.Attach(new Options);
    return options;
}

void listExtensions(ICoreWebView2* web, ExtensionResult done) {
    Profile profile;
    HRESULT hr = getProfile(web, profile);
    if (FAILED(hr)) return done(hr, {});
    fetch(profile, std::move(done));
}

void installExtension(ICoreWebView2* web, const std::filesystem::path& folder, ExtensionResult done,
                      std::function<void(const std::wstring&)> installed) {
    Profile profile;
    HRESULT hr = getProfile(web, profile);
    if (FAILED(hr)) return done(hr, {});
    std::error_code ec;
    auto path = std::filesystem::absolute(folder, ec);
    if (ec || folder.empty()) return done(E_INVALIDARG, {});
    hr = profile->AddBrowserExtension(path.c_str(), HANDLER(ICoreWebView2ProfileAddBrowserExtensionCompletedHandler,
        [profile, done, installed](HRESULT result, ICoreWebView2BrowserExtension* item) {
            if (FAILED(result)) return done(result, {});
            if (!item) return done(E_UNEXPECTED, {});
            Extension value;
            if (installed && SUCCEEDED(describe(item,value))) installed(value.id);
            fetch(profile, done);
        }));
    if (FAILED(hr)) done(hr, {});
}

void changeExtension(ICoreWebView2* web, const std::wstring& id, bool enabled, bool remove, ExtensionResult done) {
    if (id.empty()) return done(E_INVALIDARG, {});
    Profile profile;
    HRESULT hr = getProfile(web, profile);
    if (FAILED(hr)) return done(hr, {});
    fetch(profile, std::move(done), {id, enabled, remove});
}

}
