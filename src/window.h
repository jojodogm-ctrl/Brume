#pragma once

#include "browser.h"
#include <commctrl.h>
#include "extensions.h"
#include "landscape.h"
#include "update.h"
#include <chrono>
#include <future>

namespace brume {

RECT pixels(Gdiplus::RectF box, float scale);
bool useSystemPopups();
inline constexpr UINT hubTimer = 4;
inline constexpr UINT settingsTimer = 14;
inline constexpr UINT pageTimer = 16;
inline constexpr UINT suggestionTimer = 20;
inline constexpr BYTE accentGray = 230;
inline constexpr float tabHeight = 34, pinsY = 40, pageRadius = 6;
inline constexpr float densityScale[] = {.9f,1.f,1.15f,1.3f};
inline constexpr wchar_t windowClass[] = L"Brume.MainWindow";
enum class Action {
    none, collapse, togglePane, hideImport, back, forward, reload, location, bookmark, downloads, menu,
    minimize, maximize, exit, pin, tab, closeTab, add, memory, glass, artwork, customize, search, go, installUpdate,
    retry, removePin, toggleKeep, duplicate, restore, release, fullscreen, focus, next,
    sidebarGrip, mediaGrip, mediaOpen, mediaPreview, mediaDismiss, mediaPrevious, mediaToggle, mediaNext, mediaMute, mediaVolume, mediaSeek, mediaPlaylist, mediaQueue,
    previous, first, last, zoomIn, zoomOut, zoomReset, fold, closeTree, unloadTree, makeRoot, openChild,
    bookmarks, barEntry, barFolder, barMore, newFolder, renameFolder, removeFolder, folderField,
    extensionButton, toggleShortcut, density, eco, showMemory, addBookmark, openDocument,
    translatePage, splitAbove, splitBelow, splitLeft, splitRight, paneSwap, paneFlip, paneRemove, paneEnd,
    favorites, history, importer, addons, leaveHub, filter, openEntry, saveEntry,
    eraseEntry, clearHistory, pageUp, pageDown, pickSource, pickFolder, pickFile,
    category, commitImport, cancelImport, importWarnings, installLite, installClassic, installLocal, toggleExtension,
    removeExtension, securePass, installSecurePass, installBitwarden, hideBookmark, showBookmark,
    manageExtension, extensionSettings, accounts, googleLogin, youtube, vault, importGuide,
    installDark, installVolume, installSponsor, installSpeed, installPrivacy, explore, installed, launchExtension,
    installCapture, installDeepL, installPip, installLanguage, installShazam, installDislike,
    installKeepa, installSingle, installConsent, installCookies, settings, section, preference, chooseEngine, clearFilter, homePage, homeField,
    detach
};

struct Target {
    Action action = Action::none;
    int index = -1;
    int row = -1;
    bool operator==(const Target&) const = default;
};

struct Control {
    Target target;
    Gdiplus::RectF box;
    std::wstring tip;
};

class Window : public Browser {
public:
    using Browser::Browser;
    ~Window() override;
    bool create(const std::wstring& url = {},Window* source = nullptr);
    std::function<void(std::unique_ptr<Window>)> onNewWindow;
    HWND handle() const { return window; }
    bool translate(MSG& message);
    void startUpdates();
    updates::Package installOnExit;

protected:
    void redraw(bool pageChanged = false) override;
    void historyCleared() override;
    void notify(const std::wstring& message) override;
    bool shortcut(UINT key, bool async) override;
    bool dispatchShortcut(UINT key, bool async, bool ctrl, bool shift, bool alt);
    void webFullscreen(bool show) override;
    void selected() override;
    void draw(Gdiplus::Graphics& g);
    void render(HDC dc, RECT rect);
    void command(Target target);
    void recalculate();
    void previewSnap(POINT cursor);
    void updateBackdrop(bool force = true);
    void setWallpaper(const std::wstring& path);
    virtual UINT trackMenu(HMENU list, POINT pt);
    virtual std::filesystem::path extensionsDirectory() const;

    std::vector<Control> controls;
    float width = 0, height = 0, scale = 1, sidebar = 0;
    Gdiplus::RectF page, urlBox, searchBox;
    Wallpaper wallpaper;
    HWND edit = nullptr;
    ComPtr<IDropTarget> linkDrop;
    bool linkHover = false;
    void enableLinkDrop();
    struct Overlay {
        HWND hwnd = nullptr;
        HDC dc = nullptr;
        HBITMAP image = nullptr;
        SIZE size{};
        BYTE opacity = 0;
        ULONGLONG start = 0;

        bool render(float scale, SIZE dimensions, const std::function<void(Gdiplus::Graphics&)>& draw);
        void create(HWND owner, float scale, SIZE dimensions, const std::function<void(Gdiplus::Graphics&)>& draw);
        void present(POINT pt, BYTE alpha);
        void close();
    };
    struct DragPill : Overlay {
        POINT grip{}, pointer{};
    } pill;
    Overlay tooltip;
    struct FloatingPlayer : Overlay {
        std::vector<Control> controls;
        Gdiplus::SizeF extent;
        Gdiplus::PointF grip;
        POINT position{}, press{}, origin{};
        Target hover;
        float factor = 1, density = 1;
        bool moving = false, drawPending = false;
        bool active() const { return hwnd && !start; }
    } floating;
    struct PageFade {
        HWND layer = nullptr;
        ULONGLONG start = 0;
        ComPtr<IStream> pending;
        Icon frame;
        int from = 0, to = 0, opacity = 0, duration = 0;
    } pageFade;
    void showTooltip();
    Action editing = Action::none;
    struct Suggestions {
        HWND hwnd = nullptr;
        struct Source {
            Page page;
            std::wstring host, title, words;
            int priority;
        };
        std::vector<Source> sources;
        std::vector<Page> rows;
        std::wstring input;
        std::wstring requested;
        std::future<std::vector<std::wstring>> predictions;
        POINT keyboardPoint{};
        int hover = -1, selected = -1, pressed = -1;
        bool completing = false;
    } suggestions;
    Icon suggestionIcon(const std::wstring& url) const;
    Backdrop backdrop = Backdrop::solid;
    Action panel = Action::none;
    void preview(Source source);
    void showHub(Action next);
    void installModule(const std::filesystem::path& path);
    virtual bool confirmInstall(const std::wstring& question);
    virtual int chooseMicrophone(const std::wstring& origin, std::wstring& device);
    virtual std::filesystem::path captureDestination();
    void readBookmarks();
    std::vector<Shortcut> shortcuts;
    std::unordered_set<std::wstring> hiddenExtensions;
    bool hasPinnedExtensions() const;
    void toggleExtensionIcon(int index);
    void drawExtensionList(Gdiplus::Graphics& g);
    struct ExtensionView {
        HWND hwnd = nullptr;
        std::wstring id, origin, url, link;
        ComPtr<ICoreWebView2Controller> controller;
        ComPtr<ICoreWebView2> web;
        bool loaded = false, settings = false, shown = false;
        bool securePass = false, signingIn = false;
        int targetWindow = 0;
        UINT64 navigation = 0;
        ComPtr<ICoreWebView2DevToolsProtocolEventReceiver> sizes;
        SIZE size{380,600};
    };
    std::shared_ptr<ExtensionView> flyout;
    void closeExtension();
    struct ToolbarMenu {
        static constexpr int outside = -1, close = -2, clear = -3, manage = -4, toggleAll = -5;
        int width = 386, header = 52, row = 64, footer = 44;
        HWND hwnd = nullptr;
        int hover = outside, pressed = outside, offset = 0, rows = 0;
        POINT start{};
        bool button = false, extensions = false;
        int height() const { return rows ? header+rows*row+footer : 166; }
    } toolbarMenu;
    void drawDownloads(Gdiplus::Graphics& g);

private:
    class LinkDrop;
    int paneGrip = -1;
    static LRESULT CALLBACK paneProc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
    void translationMenu();
    bool fadeOutPage(bool switching) override;
    void fadeInPage(bool entering);
    bool waitingForPage();
    void positionPageFade();
    void advancePageFade();
    void stopPageFade();
    bool animatePage(int from, int to, int duration);
    static LRESULT CALLBACK contentProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data);
    void holdPageFrame(IStream* stream);
    ULONGLONG nextUpdate = 0;
    std::future<updates::Package> checking;
    updates::Package available;
    std::wstring updateStatus;
    bool manualCheck = false;
    void checkUpdates(bool manual);
    void pollUpdates();
    std::wstring updateDetail() const;
    Gdiplus::RectF mediaPanel;
    bool mediaWaiting = false;
    struct {
        Icon frame, previous;
        ULONGLONG view = 0, preview = 0, start = 0;
        float progress = 1, opacity = 0, from = 0;
        float oldHeight = 0, targetHeight = 0;
        bool dirty = false;
    } playerMotion;
    UINT frameDelay = 0;
    void requestFrame(UINT delay);
    void advanceEffects();
    float progressSince(ULONGLONG start, UINT duration) const;
    int player = -1, companion = -1;
    static constexpr float playerRow = 35, queueHeader = 25;
    struct PlayerLayout {
        int limit = 0;
        float playX = 0, playY = 0, spacing = 0, closeY = 0;
        float expand = 0, title = 0, artist = 0, progress = 0, volume = 0, header = 0;
        float listY = 0, rows = 0, scroll = 0;
        float previewY = 0;
        int first = 0, end = 0, maxTop = 0;
        float rowY(int index) const { return listY+(index-scroll)*playerRow; }
    } playerLayout;
    float tabBottom = 0;
    void layoutPlayer();
    void invalidatePlayer();
    float playerScale() const { return floating.active() ? floating.factor : scale; }
    void playerWheel(float y, int delta);
    void detachPlayer(POINT cursor);
    void positionPlayer(POINT cursor, bool drop);
    void paintFloatingPlayer();
    void dockPlayer();
    void closePlayer();
    static LRESULT CALLBACK playerProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data);
    void drawPlayer(Gdiplus::Graphics& g);
    void paintPlayer(Gdiplus::Graphics& g);
    void mediaChanged(Tab& tab, bool refresh) override;
    void expireMedia();
    void mediaAction(Target target);
    void dragPlayer(int y);
    void setVolume(Tab& tab, int value, bool restore = false);
    void advanceVolume(Tab& tab);
    void mediaVolumeAt(int x);
    int seekValue = -1, seekTimeline = -1;
    void seekAt(int x, bool commit);
    void showToolbarMenu(bool extensions = false);
    bool popupTrigger(Target target) const;
    void closeToolbarMenu();
    void positionToolbarMenu();
    void downloadsChanged(bool nativeDialog) override;
    void downloadAction(int index,bool folder);
    static LRESULT CALLBACK toolbarProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l);
    static constexpr UINT tipTimer = 13;
    HWND tips = nullptr;
    bool nativeTips = false;
    ULONGLONG tipDue = 0;
    POINT tipPosition{};
    void hideTooltip();
    void revealTooltip();
    HBRUSH editBrush = nullptr;
    HFONT editFont = nullptr;
    bool tracking = false, dragging = false;
    bool full = false, siteFull = false;
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT), 0, 0, {}, {}, {}};
    int pinTop = 0, tabTop = 0, pinRows = 0, tabRows = 0;
    std::vector<int> tabOrder;
    std::vector<unsigned> tabRails;
    int foldedActive = -1;
    bool treeVisible() const { return options[pref::treeTabs] && !prefs.compact; }
    float treeInset(int index) const;
    void foldBranch(int index);
    float splitY = 0, tabsY = 0;
    float gripStart = 0;
    std::chrono::steady_clock::time_point gripFrame{};
    int gripPosition = 0, draggedHeight = 0;
    bool gripPending = false;
    float openness = 1, slideFrom = 1;
    float paneVisible = 1, visibleFrom = 1, paneOffset = 0;
    ULONGLONG slideStart = 0;
    UINT slideDuration = 0;
    float pinStep() const { return prefs.compact ? 40.f : 54.f; }
    UINT32 extensionProcess = 0;
    struct BarLink {
        Page page;
        std::wstring label;
        float width;
    };
    std::vector<BarLink> links;
    struct BarFolder {
        std::wstring name;
        float width;
    };
    std::vector<BarFolder> folders;
    std::wstring editingFolder;
    bool onBar(const std::wstring& url) const override;
    void updateShortcuts(const std::vector<Extension>& items);
    std::wstring volumeId() const;
    std::wstring securePassId() const;
    void markSecurePassUpdated() const;
    bool securePassUpdated() const;
    void restoreVolume(const Tab& tab) override;
    void checkExtensions(ICoreWebView2* web) override;
    void indexModule(const std::wstring& id, const std::filesystem::path& folder);
    void openExtension(int index, bool settings);
    void showExtension(const Shortcut& item, const std::wstring& path, bool settings);
    void positionExtension();
    void revealExtension();
    void attachExtension();
    static LRESULT CALLBACK extensionProc(HWND hwnd, UINT message, WPARAM w, LPARAM l);
    Target hot, pressed, fading, drop, lastDrop, landed;
    struct {
        int begin = 0, end = 0, entering = -1;
        float offset = 0, progress = 1;
        ULONGLONG start = 0;
        int branch = -1;
        float clipY = 0;
        Tab* anchor = nullptr;
    } rows;
    float dropProgress = 1;
    ULONGLONG dropStart = 0;
    ULONGLONG landedAt = 0;
    Tab* dragSource = nullptr;
    ULONGLONG hoverStart = 0;
    float hoverProgress = 1, hoverFrom = 0, fadeFrom = 0;
    BOOL animations = FALSE;
    POINT pressPoint{};
    std::wstring message, tip;
    int minute = -1;
    struct {
        Gdiplus::RectF area, search;
        int offset = 0, rows = 4;
        std::wstring query, notice, origin, selectedId;
        std::vector<Visit> entries;
        std::vector<Source> sources;
        std::vector<Extension> extensions;
        struct Listing {
            std::wstring id;
            Icon icon;
        };
        struct Card {
            Gdiplus::RectF box;
            int product, extension;
        };
        std::vector<Listing> catalog;
        std::vector<Card> cards;
        std::vector<Gdiplus::RectF> grid;
        ULONGLONG waitAt = 0, revealAt = 0;
        float skeleton = 0;
        std::vector<int> matches;
        bool installedOnly = false;
        bool loading = false, firstLoad = false, connections = false;
        std::wstring vaultId;
        bool include[3]{true,true,true};
        ImportData data;
        std::future<ImportData> reading;
        std::future<Added> writing;
        int generation = 0;
    } hub;

    struct {
        pref::Section category = pref::general;
        Gdiplus::RectF view, list;
        float left = 0, scroll = 0, maxScroll = 0, goal = 0, from = 0;
        ULONGLONG transition = 0, slide = 0, flip = 0;
        int toggled = -1;
        Target keyboard;
    } pane;
    bool inSettings() const { return panel==Action::settings || panel==Action::addons; }
    void settingsControls();
    void drawSettings(Gdiplus::Graphics& g);
    void settingsAction(Target target);
    void showSection(pref::Section category);
    void animateSettings();
    void scrollSettings(float delta);
    bool settingsKey(UINT key, bool shift);
    int settingValue(pref::Key key) const;
    void setPreference(pref::Key key, int value);
    void chooseFolder();
    void chooseDocument();
    void chooseWallpaper(Target target);
    void sitePermissions();
    void openHomePage();
    void runPageTool(Action action);
    void exportCapture(std::filesystem::path path);

    void hubControls();
    void storeControls();
    void drawStore(Gdiplus::Graphics& g);
    void drawHubTransition(Gdiplus::Graphics& g);
    void prepareStore();
    std::filesystem::path bundledExtension(Action action) const;
    Gdiplus::RectF accountCard(int index) const;
    bool vaultAvailable() const;
    void drawHub(Gdiplus::Graphics& g);
    void hubAction(Target target);
    void pollHub();
    void fetchEntries();
    void importSelected();
    ExtensionResult whenChanged(bool modified);
    void showSources();

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l);
    LRESULT handleMessage(UINT msg, WPARAM w, LPARAM l);
    void layout();
    bool snapPreview = false;
    void sizeViewport(int w, int h);
    void resizeGrip(int position, bool immediate = false);
    void dragSidebar(int x);
    void toggleSidebar();
    void togglePaneVisibility();
    void settleSidebar();
    void animateSidebar();
    void fitSidebar();
    void layoutSidebar();
    void placeContent(bool sliding = false);
    void resetFont(float factor);
    void positionField();
    void suggest(bool initial);
    void showSuggestions();
    void pollSuggestions();
    void completeHost();
    void positionSuggestions();
    void closeSuggestions();
    void chooseSuggestion(int index, bool complete);
    bool suggestionKey(UINT key);
    void drawSuggestions(Gdiplus::Graphics& g);
    static LRESULT CALLBACK suggestionProc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
    void focusField(Action field);
    void hideField();
    void submit();
    void setFull(bool show);
    struct PopupStyle;
    PopupStyle* shownMenu = nullptr;
    std::wstring memoryTotal, memoryDetails, memoryBadge;
    void refreshMemory(bool opening = false);
    bool menuEvent(UINT message, LPARAM param);
    UINT showMenu(HMENU list, POINT pt, Target target = {}, const Icon& icon = {});
    void handlePageMenus(Tab& tab) override;
    void requestMicrophone(Tab& tab, std::wstring request) override;
    bool microphoneDialog = false;
    static LRESULT CALLBACK editProc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
    void editMenu(POINT pt);
    void popup(Target target, POINT pt);
    void folderMenu(Target target, POINT pt);
    void refreshBookmarks();
    void openFavorite(const Page& page);
    void editFavorite(Action action, const Page& page);
    void addFavorite(const Page& page, const Icon& icon, int folder = -1);
    void togglePin(const Page& page, const Icon& icon = {});
    void putPin(Page page, const Icon& icon, int position);
    Target dropTarget(POINT pt) const;
    void startDrag();
    void updateDrag(POINT pt);
    void positionPill();
    void drawPill(Gdiplus::Graphics& g, float w, const Page& page, const Icon& icon);
    float dragOffset(int index) const;
    void animateTabs(int begin, int end, float offset, int entering = -1);
    void stopTabMotion();
    Gdiplus::RectF tabBounds(const Control& control) const;
    void invalidateDrop(Target target);
    void finishDrag(Target destination,POINT point);
    void detachTab(int index,POINT point);
    void cancelDrag();
    void drawDropTargets(Gdiplus::Graphics& g);
    void confirmDrop(Target target, LPCWSTR message);
    void invalidateTarget(Target target);
    void setHot(Target target);
    void ensureVisible();
    void scroll(int delta, float y);
    void invalidate(Gdiplus::RectF box);
    Target hit(POINT pt) const;
    Control* control(Target target);
};
}
