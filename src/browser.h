#pragma once

#include "library.h"
#include <windows.h>
#include <wrl/client.h>
#include <WebView2.h>
#include <gdiplus.h>
#include <deque>
#include <functional>
#include <memory>

namespace brume {

using Microsoft::WRL::ComPtr;

Icon thumbnail(Gdiplus::Image& image);

struct Download {
    DownloadRecord file;
    unsigned long long dialogView = 0;
    unsigned pdfRevision = 0;
    INT64 total = -1;
    ComPtr<ICoreWebView2DownloadOperation> operation;
    std::wstring error;
    bool available = false, paused = false;
    ComPtr<ICoreWebView2Controller> source;
    bool canCopy() const;
    ComPtr<IDataObject> dragData() const;
};

struct WindowRequest {
    ComPtr<ICoreWebView2NewWindowRequestedEventArgs> args;
    ComPtr<ICoreWebView2Deferral> wait;
    ~WindowRequest() { if (wait) wait->Complete(); }
};

struct MediaSession {
    struct Track {
        std::wstring title, artist;
        bool operator==(const Track&) const = default;
    };
    std::wstring title, artist, playlist;
    std::vector<Track> queue;
    Icon preview;
    ULONGLONG order = 0, pausedAt = 0, pendingUntil = 0;
    ULONGLONG queueUntil = 0, artworkUntil = 0, moreUntil = 0, headerUntil = 0;
    int revision = 0, queueVersion = -1, queueTop = 0, playingIndex = -1;
    ULONGLONG seekUntil = 0;
    int timeline = -1, duration = 0, seekRevision = 0;
    bool seekable = false;
    int progress = -1, volume = -1, restoreVolume = 75;
    int rampLevel = 0, rampSteps = 0;
    bool previous = false, next = false, dismissed = false, watching = false, volumeReady = false;
    bool music = false, audioOnly = false, previewOnly = false, interrupted = false, openQueue = false;
    bool loadingTrack() const { return interrupted || artworkUntil || headerUntil; }
    bool waiting() const { return loadingTrack() || queueUntil || moreUntil; }
    bool visible() const { return order && !dismissed; }
};

std::wstring pageScript(int resourceId);
inline std::wstring mediaScript() { return pageScript(3); }
inline std::wstring microphoneScript() { return pageScript(4); }
bool isLocalPdf(const std::wstring& url);

struct Translation {
    std::wstring language, from, to, id, request;
    ULONGLONG started = 0;
    bool failed = false;
};

struct Tab {
    Translation translation;
    bool translatable() const {
        return pdf.empty() && (page.url.starts_with(L"file:///") || isWebUrl(page.url));
    }
    Page page;
    std::filesystem::path pdf;
    std::wstring pdfSaveUrl;
    unsigned pdfRevision = 0;
    TabBranch branch;
    bool entering = false;
    std::wstring pinUrl;
    Icon icon;
    unsigned long long view = 0, hiddenAt = 0, navigation = 0, lastActive = 0, nextTrim = 0;
    ULONGLONG openingAt = 0, frameUntil = 0;
    bool creating = false, loading = false, failed = false, pageReady = false;
    bool slow = false, awaitingPaint = false;
    bool back = false, forward = false, audio = false, edited = false;
    bool sleeping = false, suspending = false, keep = false;
    int downloads = 0;
    bool hideDownloadDialog = false;
    unsigned long long opener = 0;
    unsigned children = 0;
    bool popup = false;
    std::shared_ptr<WindowRequest> request;
    int volume = 100;
    MediaSession media;
    int scrollY = 0, lastTrimY = 0;
    bool restoreScroll = false;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;
    std::vector<std::function<void()>> subscriptions;

    template<class T,class Add,class Remove,class Handler>
    void listen(T* api,Add add,Remove remove,Handler* handler) {
        EventRegistrationToken token{};
        if (SUCCEEDED((api->*add)(handler,&token)))
            subscriptions.emplace_back([owner=ComPtr<T>(api),remove,token] { (owner.Get()->*remove)(token); });
    }

    bool protectedPage() const { return audio || edited || keep || downloads > 0 || opener || children || media.visible(); }
    bool live() const { return creating || controller; }
    LPCWSTR source() const { return pdf.empty() ? page.url.c_str() : L"https://pdf.brume.invalid/web/viewer.html"; }
};

inline constexpr UINT deferredMessage = WM_APP + 1;
inline constexpr UINT saveTimer = 1, restartTimer = 6, trimTimer = 7, ecoTimer = 8;

class Browser {
public:
    explicit Browser(std::filesystem::path directory);
    virtual ~Browser();
    void begin(HWND hwnd, const std::wstring& url = {},Browser* source = nullptr);
    void shutdown();
    void save();
    void drain();

    Tab& current() { return *tabs[prefs.active]; }
    void select(int index);
    void open(Page page = {}, bool background = false, std::wstring pinUrl = {});
    void openLaunch(const std::wstring& url);
    void close(int index,bool branch = false);
    void reopen();
    void move(int from, int to);
    void visit(const std::wstring& url);
    void refresh();
    void focusPage();
    int pinIndex(const std::wstring& url) const;
    int pinnedTab(const std::wstring& url) const;
    void openPin(int index, bool background = false);
    void maintain(bool release = false);
    void visibility(bool minimized);
    void resize(RECT bounds);
    void changed();

protected:
    enum class Placement { before, inside, after, root };
    bool hasChildren(int index) const;
    int branchEnd(int index) const;
    int insertChild(Tab& parent);
    int moveBranch(int from,int to,Placement placement);
    int unloadBranch(int index);
    bool takeTab(Browser& source,int index);
    void saveForUpdate();
    Library library;
    const std::filesystem::path& profileDirectory() const { return directory; }
    std::shared_ptr<int> lifetime;
    void extensionHost(bool required);
    void coverPage(bool value);
    void startTranslation(Tab& tab, const std::wstring& from, const std::wstring& to);
    void restoreTranslation(Tab& tab, bool failed = false);
    unsigned long long outgoing = 0;
    void finishPageSwitch();
    virtual bool fadeOutPage(bool switching) = 0;
    void closingView(ICoreWebView2* web);
    void startEngine(std::function<void(HRESULT,ICoreWebView2Environment*)> done);
    void recoverPage(Tab& source, bool browserExited);
    void retryPage();
    int playingTab(int primary = -1) const;
    virtual void mediaChanged(Tab& tab, bool refresh) = 0;
    void resumeStarts();
    void scheduleEco(Tab& tab);
    void setEco(bool enabled);
    bool canTrim();
    bool trimPage();
    void finishTrim();
    HWND window = nullptr;
    HWND content = nullptr;
    Session prefs;
    pref::Preferences options;
    void applyPreferences(Tab& tab, bool zoom);
    void applyPrivacy(ICoreWebView2Settings* settings);
    void filterPermission(ICoreWebView2PermissionRequestedEventArgs* args);
    void saveOptions(pref::Key key = pref::count);
    bool eraseVisits(const std::wstring& url = {});
    virtual void historyCleared() = 0;
    void rememberVolume(int value);
    void clearWebData(COREWEBVIEW2_BROWSING_DATA_KINDS kinds);
    void startDownload(Tab& tab, ICoreWebView2Controller* source, ICoreWebView2DownloadStartingEventArgs* args);
    bool downloading(ICoreWebView2Controller* source) const;
    virtual std::filesystem::path chooseDownload(const std::filesystem::path& suggested);
    std::vector<std::unique_ptr<Tab>> tabs;
    struct Pane {
        Tab* tab;
        HWND host;
        RECT area{};
        float end = 1;
        float offset = 0;
        bool farEdge = false;
    };
    std::vector<Pane> panes;
    bool stacked = false;
    int paneIndex(int index) const;
    bool splitVisible() const;
    bool shown(const Tab& tab) const;
    POINT pageOrigin(const Tab& tab) const;
    void split(int index, bool stack, bool first = false);
    void removePane(int index);
    void endSplit();
    void swapPane(int index);
    void flipPane(int index);
    void soloPane(bool value);
    void layoutPanes();
    void equalizePanes();
    void dragPane(int index, int position);
    void offsetPane(int index, float offset);
    std::deque<std::shared_ptr<Download>> transfers;
    virtual void downloadsChanged(bool nativeDialog) = 0;
    IconMap icons;
    Icon iconFor(const std::wstring& key) const;
    void rememberIcon(const std::wstring& key, const Icon& icon);
    RECT bounds{};
    bool minimized = false;
    bool ready = false;
    virtual void redraw(bool pageChanged = false) = 0;
    virtual void notify(const std::wstring& message) = 0;
    virtual bool shortcut(UINT key, bool async) = 0;
    virtual void webFullscreen(bool show) = 0;
    virtual void selected() = 0;
    virtual void checkExtensions(ICoreWebView2* web) = 0;
    virtual void restoreVolume(const Tab& tab) = 0;
    virtual void handlePageMenus(Tab& tab) = 0;
    virtual void requestMicrophone(Tab& tab, std::wstring request) = 0;
    void queue(std::function<void()> task);
    virtual bool onBar(const std::wstring& url) const = 0;

private:
    struct SessionGroup {
        std::vector<Browser*> windows;
        bool updating = false;
    };
    std::shared_ptr<SessionGroup> group;
    struct TranslationEngine;
    std::shared_ptr<TranslationEngine> translator;
    void detectLanguage(Tab& tab);
    void translateBatch(Tab& tab, const std::wstring& script);
    void sendTranslation(Tab& tab);
    void maintainTranslator();
    std::filesystem::path directory;
    bool volumePending = false;
    ComPtr<ICoreWebView2Controller> closingController;
    void flushOptions();
    ComPtr<ICoreWebView2Environment> environment;
    bool initializing = false;
    std::unique_ptr<void,decltype(&CloseHandle)> departing{nullptr,CloseHandle};
    ULONGLONG exitDeadline = 0, retryAfter = 0;
    std::vector<std::function<void()>> starts;
    std::deque<std::pair<Page,std::wstring>> closed;
    std::deque<std::function<void()>> pending;
    bool hosting = false, covered = false;
    unsigned long long nextView = 0, selection = 0, trimming = 0;

    Tab* find(unsigned long long view);
    void promoteChildren(int index);
    void load(Tab& tab);
    void create(Tab& tab);
    HRESULT createPdfView(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler* handler);
    bool sendPdf(Tab& tab);
    void reveal(Tab& tab);
    void attach(Tab& tab,bool moved = false);
    void finishDownload(Download& item);
    void discard(Tab& tab);
    void unlinkPopup(Tab& tab);
    void mediaMessage(Tab& tab, std::wstring_view data);
    ULONGLONG mediaOrder = 0;
    void fail(Tab& tab);
    void suspend(Tab& tab);
    int viewportHeight() const;
    bool solo = false, paneFocus = false;
    const Pane* paneFor(const Tab& tab) const;
    RECT viewBounds(const Tab& tab) const;
    bool attachPane(Tab& tab, bool first);
    bool detachPanes(int first, int end);
    void displayPages();
    void display(Tab& tab);
    void releaseEnvironment();
};
}
