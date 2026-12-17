#include "extensions.h"
#include "callback.h"
#include <cstdio>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <unordered_set>

namespace brume::test {
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

void check(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}

void success(HRESULT hr, const char* operation) {
    if (SUCCEEDED(hr)) return;
    std::fprintf(stderr, "%s returned 0x%08lx\n", operation, static_cast<unsigned long>(hr));
    throw std::runtime_error(operation);
}

constexpr ULONGLONG defaultTimeout = 15000;

void pump(const char* operation, const std::function<bool()>& ready, ULONGLONG timeout = defaultTimeout) {
    auto start = GetTickCount64();
    while (!ready()) {
        if (GetTickCount64()-start>=timeout)
            throw std::runtime_error(std::string("WebView2 timed out during ")+operation);
        MSG message;
        if (PeekMessage(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessage(&message);
        } else MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    auto elapsed = GetTickCount64()-start;
    if (elapsed>=2000) std::printf("%s took %llu ms\n",operation,elapsed);
}

template<class T>
struct Result {
    struct State {
        T value{};
        HRESULT hr = E_PENDING;
        bool done = false;
    };
    std::shared_ptr<State> state = std::make_shared<State>();

    auto callbackFn() const {
        return [s = state](HRESULT hr, auto value) {
            s->hr = hr;
            if (SUCCEEDED(hr)) s->value = std::move(value);
            s->done = true;
        };
    }
    T wait(const char* operation, bool fail = false, ULONGLONG timeout = defaultTimeout) {
        pump(operation,[&] { return state->done; },timeout);
        if (fail) check(FAILED(state->hr), "Expected extension request to fail");
        else success(state->hr, operation);
        return std::move(state->value);
    }
};

struct Runtime {
    HWND parent = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 800, 600, nullptr, nullptr, nullptr, nullptr);
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;
    std::unordered_set<std::wstring> initialIds;

    ~Runtime() {
        if (controller) controller->Close();
        DestroyWindow(parent);
    }

    void start(const fs::path& directory) {
        check(parent, "Create hidden window");
        Result<ComPtr<ICoreWebView2Environment>> environment;
        success(CreateCoreWebView2EnvironmentWithOptions(nullptr, (directory / "profile").c_str(),
            extensionOptions().Get(), HANDLER(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
                environment.callbackFn())), "Request environment");
        auto env = environment.wait("Create environment");
        check(env.Get(), "Missing environment");
        Result<ComPtr<ICoreWebView2Controller>> created;
        success(env->CreateCoreWebView2Controller(parent, HANDLER(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
            created.callbackFn())), "Request controller");
        controller = created.wait("Create controller", false, 60000);
        check(controller.Get(), "Missing controller");
        success(controller->put_Bounds({0, 0, 800, 600}), "Set bounds");
        success(controller->get_CoreWebView2(&web), "Get web view");
        auto view = QUERY(web.Get(), ICoreWebView2_3);
        check(view.Get(), "Missing virtual host API");
        success(view->SetVirtualHostNameToFolderMapping(L"brume.test", (directory / "site").c_str(),
            COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY), "Map local page");
    }

    void stop() {
        UINT32 pid = 0;
        success(web->get_BrowserProcessId(&pid), "Read browser PID");
        std::unique_ptr<void, decltype(&CloseHandle)> process(OpenProcess(SYNCHRONIZE, FALSE, pid), CloseHandle);
        check(process.get(), "Open test browser process");
        web.Reset();
        success(controller->Close(), "Close controller");
        controller.Reset();
        pump("Browser shutdown",[&] { return WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0; });
    }

    std::vector<Extension> added(std::vector<Extension> items) const {
        std::erase_if(items, [&](auto& item) { return initialIds.contains(item.id); });
        return items;
    }

    std::vector<Extension> list() {
        Result<std::vector<Extension>> result;
        listExtensions(web.Get(), result.callbackFn());
        return added(result.wait("List extensions"));
    }

    std::vector<Extension> install(const fs::path& folder, bool fail = false) {
        Result<std::vector<Extension>> result;
        installExtension(web.Get(), folder, result.callbackFn());
        return added(result.wait("Install extension", fail));
    }

    std::vector<Extension> change(const std::wstring& id, bool enabled, bool remove = false, bool fail = false) {
        Result<std::vector<Extension>> result;
        changeExtension(web.Get(), id, enabled, remove, result.callbackFn());
        return added(result.wait("Change extension", fail));
    }

    std::wstring pageState() {
        EventRegistrationToken token{};
        Result<bool> navigation;
        success(web->add_NavigationCompleted(HANDLER(ICoreWebView2NavigationCompletedEventHandler,
            [finish = navigation.callbackFn()](auto*, auto* args) {
                BOOL ok = FALSE;
                auto hr = args->get_IsSuccess(&ok);
                finish(hr, ok != FALSE);
            }), &token), "Subscribe to navigation");
        success(web->Navigate(L"https://brume.test/index.html"), "Open local page");
        check(navigation.wait("Navigation"), "Local navigation failed");
        web->remove_NavigationCompleted(token);
        Result<std::wstring> value;
        success(web->ExecuteScript(L"[!!window.controlLoaded, !!window.adLoaded, !!document.body.dataset.marker]",
            HANDLER(ICoreWebView2ExecuteScriptCompletedHandler, value.callbackFn())), "Read page state");
        return value.wait("Read script results");
    }

    void page(bool marked, bool filtered = false) {
        auto deadline = GetTickCount64()+20000;
        auto actual = pageState();
        while (filtered && actual==L"[true,true,false]" && GetTickCount64()<deadline) {
            pump("Filter startup",[next=GetTickCount64()+500] { return GetTickCount64()>=next; });
            actual = pageState();
        }
        std::wstring expected = filtered ? L"[true,false," : L"[true,true,";
        expected += marked ? L"true]" : L"false]";
        if (actual != expected) {
            std::fprintf(stderr, "Expected %ls, got %ls\n", expected.c_str(), actual.c_str());
            throw std::runtime_error("Extension behavior");
        }
    }
};

void run(const fs::path& directory) {
    auto site = directory / "site";
    fs::create_directory(site);
    std::ofstream(site / "index.html") << R"(<!doctype html><body>
        <script src="control.js"></script><script src="ads.bundle.js"></script></body>)";
    std::ofstream(site / "control.js") << "window.controlLoaded = true";
    std::ofstream(site / "ads.bundle.js") << "window.adLoaded = true";
    auto marker = directory / "marker";
    fs::create_directory(marker);
    std::ofstream(marker / "manifest.json") << R"({
        "name":"Test marker", "version":"1.0", "manifest_version":3,
        "content_scripts":[{"matches":["https://brume.test/*"],"run_at":"document_end","js":["mark.js"]}]
    })";
    std::ofstream(marker / "mark.js") << "document.body.dataset.marker = 'on'";

    Runtime app;
    Result<std::vector<Extension>> missing;
    listExtensions(nullptr, missing.callbackFn());
    check(missing.state->done && missing.state->hr == E_POINTER, "Missing web view");
    app.start(directory);
    for (auto& item : app.list()) app.initialIds.insert(item.id);
    app.install(site, true);
    app.change(L"", true, false, true);
    app.change(L"missing", true, false, true);
    app.change(L"mhjfbmdgcfjbbpaeojofohoefgiehjai", false, false, true);
    app.page(false);
    auto items = app.install(marker);
    check(items.size() == 1 && items[0].enabled && items[0].name == L"Test marker", "Install marker");
    auto id = items[0].id;
    app.page(true);
    check(!app.change(id, false).at(0).enabled, "Disable marker");
    app.page(false);
    app.stop();
    app.start(directory);
    items = app.list();
    check(items.size() == 1 && !items[0].enabled && items[0].id == id, "Disabled state after restart");
    app.page(false);
    check(app.change(id, true).at(0).enabled, "Enable marker");
    app.page(true);
    check(app.change(id, false, true).empty(), "Remove marker");
    app.page(false);
    std::puts("MV3 content script, enable, disable, persistence and removal passed");

    for (auto name : {"uBOL", "uBO"}) {
        auto package = fs::path("dist/Extensions") / name;
        auto folder = directory / name;
        fs::copy(package,folder,fs::copy_options::recursive);
        items = app.install(folder);
        check(items.size()==1 && items[0].enabled,"Install blocker");
        app.page(false,true);
        app.stop();
        app.start(directory);
        check(app.list().at(0).id==items[0].id,"Blocker after restart");
        app.page(false,true);
        app.change(items[0].id,false);
        app.page(false);
        check(app.change(items[0].id,false,true).empty(),"Remove blocker");
        std::printf("%s filtered ads.bundle.js, preserved control.js and survived restart\n",name);
    }
    app.stop();
}
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    auto root = std::filesystem::canonical(".deps");
    auto directory = root / ("extension-test-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    if (!std::filesystem::create_directory(directory)) return 1;
    if (FAILED(OleInitialize(nullptr))) {
        std::filesystem::remove(directory);
        return 1;
    }
    int status = 0;
    try {
        brume::test::run(directory);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Extension test failure: %s\n", e.what());
        status = 1;
    }
    OleUninitialize();
    std::error_code ec;
    if (directory.parent_path() != root) return 1;
    for (int attempt = 0; attempt < 30; ++attempt) {
        std::filesystem::remove_all(directory, ec);
        if (!ec) break;
        Sleep(100);
    }
    if (ec) std::fprintf(stderr, "Temporary profile still in use: %ls\n", directory.c_str());
    return status;
}
