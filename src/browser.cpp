#include "browser.h"
#include "callback.h"
#include "extensions.h"
#include <algorithm>
#include <cmath>
#include <shlobj.h>
#include <shlwapi.h>
#include <utility>

namespace brume {

namespace {
constexpr ULONGLONG emptyTabGrace = 5'000;
constexpr ULONGLONG sleepAfter = 15'000;
constexpr ULONGLONG surfaceGrace = 2'000;
constexpr ULONGLONG trimInterval = 12'000;
constexpr ULONGLONG unloadAfter = 180'000;

std::wstring take(LPWSTR raw) {
    std::wstring value = raw ? raw : L"";
    CoTaskMemFree(raw);
    return value;
}

void resume(Tab& tab) {
    if (auto view = QUERY(tab.web.Get(), ICoreWebView2_3)) view->Resume();
    tab.sleeping = false;
}
}

Browser::Browser(std::filesystem::path directory) : library(directory / "library.db"), directory(std::move(directory)) {}

Browser::~Browser() {
    shutdown();
}

void Browser::begin(HWND hwnd, const std::wstring& url,Browser* source) {
    window = hwnd;
    lifetime = std::make_shared<int>();
    group = source ? source->group : std::make_shared<SessionGroup>();
    group->windows.push_back(this);
    auto path = directory / "session.dat";
    prefs = source ? source->prefs : loadSession(path);
    options = source ? source->options : loadPreferences(directory / "preferences.dat");
    if (source || options[pref::startup]) {
        prefs.tabs.clear();
        prefs.tabPins.clear();
        prefs.branches.clear();
        prefs.active = 0;
        if (!source && options[pref::startup]==2 && !options.homepage.empty() && url.empty())
            prefs.tabs.push_back({options.homepage,{}});
    }
    std::error_code ec;
    if (!source && !std::filesystem::exists(path, ec)) {
        prefs.pins = {
            {L"https://www.youtube.com/", L"YouTube"},
            {L"https://fr.wikipedia.org/", L"Wikipédia"},
            {L"https://github.com/", L"GitHub"}
        };
    }
    library.separatePins(prefs.pins);
    icons = library.icons();
    for (auto& file : library.recentDownloads()) {
        auto item = std::make_shared<Download>();
        item->file = std::move(file);
        transfers.push_back(std::move(item));
    }
    for (auto& page : prefs.tabs) {
        auto tab = std::make_unique<Tab>();
        if (!prefs.branches.empty()) tab->branch = prefs.branches[tabs.size()];
        if (!prefs.tabPins.empty()) {
            int pin = prefs.tabPins[tabs.size()];
            if (pin>=0) tab->pinUrl = prefs.pins[pin].url;
        }
        tab->page = std::move(page);
        tabs.push_back(std::move(tab));
    }
    prefs.tabs.clear();
    prefs.tabPins.clear();
    prefs.branches.clear();
    if (tabs.empty()) tabs.push_back(std::make_unique<Tab>());
    if (prefs.active < 0 || prefs.active >= int(tabs.size())) prefs.active = 0;
    ready = true;
    if (!url.empty()) openLaunch(url);
    else select(prefs.active);
}

void Browser::shutdown() {
    if (!ready) return;
    save();
    ready = false;
    std::erase(group->windows,this);
    outgoing = 0;
    if (closingController) closingController->Close();
    closingController.Reset();
    translator.reset();
    lifetime.reset();
    transfers.clear();
    pending.clear();
    KillTimer(window,restartTimer);
    KillTimer(window,ecoTimer);
    starts.clear();
    departing.reset();
    for (auto& tab : tabs) discard(*tab);
    for (auto& pane : panes) DestroyWindow(pane.host);
    panes.clear();
    environment.Reset();
}

void Browser::saveForUpdate() {
    save();
    group->updating = true;
}

void Browser::save() {
    if (!ready) return;
    KillTimer(window, saveTimer);
    if (volumePending) flushOptions();
    if (group->updating) return;
    Session state = prefs;
    auto* active = &current();
    while (auto* parent = find(active->opener)) active = parent;
    state.active = 0;
    std::vector<bool> linked(prefs.pins.size());
    std::vector<int> levels;
    for (auto* peer : group->windows) for (auto& tab : peer->tabs) {
        levels.resize(tab->branch.depth);
        int depth = levels.empty() ? 0 : levels.back();
        levels.push_back(depth);
        if (tab->opener || tab->page.url.starts_with(L"file:") || isSensitiveUrl(tab->page.url) ||
            (group->windows.size()>1 && tab->page.url.empty())) continue;
        ++levels.back();
        state.branches.push_back({depth,tab->branch.folded});
        if (tab.get()==active) state.active = int(state.tabs.size());
        state.tabs.push_back(tab->page);
        int pin = tab->pinUrl.empty() ? -1 : pinIndex(tab->pinUrl);
        if (pin>=0 && linked[pin]) pin = -1;
        if (pin>=0) linked[pin] = true;
        state.tabPins.push_back(pin);
    }
    if (!saveSession(directory / "session.dat", state))
        notify(L"Impossible d’enregistrer la session");
}

void Browser::rememberVolume(int value) {
    options.mediaVolume = value;
    volumePending = true;
    if (!SetTimer(window,saveTimer,600,nullptr)) flushOptions();
}

void Browser::flushOptions() {
    volumePending = false;
    for (auto* peer : group->windows) {
        if (peer==this) continue;
        peer->options = options;
        peer->redraw(true);
    }
    if (!savePreferences(directory / "preferences.dat",options))
        notify(L"Impossible d’enregistrer les paramètres");
}

void Browser::saveOptions(pref::Key key) {
    flushOptions();
    if (key!=pref::count) {
        auto section = pref::info(key).group;
        bool apply = section==pref::permissions || section==pref::accessibility || section==pref::system ||
                     section==pref::passwords || key==pref::tracking || key==pref::scheme ||
                     key==pref::folder || key==pref::systemFolder;
        for (auto* peer : group->windows) {
            if (apply) for (auto& tab : peer->tabs)
                if (tab->web) peer->applyPreferences(*tab,key==pref::zoom || key==pref::reset);
            if (key==pref::record || key==pref::googleSuggestions || key==pref::reset)
                peer->historyCleared();
        }
    }
    changed();
}

void Browser::changed() {
    for (auto* peer : group->windows) {
        if (peer==this || peer->prefs.pins==prefs.pins) continue;
        peer->prefs.pins = prefs.pins;
        for (auto& t : peer->tabs)
            if (!t->pinUrl.empty() && peer->pinIndex(t->pinUrl)<0) t->pinUrl.clear();
        peer->redraw(true);
    }
    SetTimer(window, saveTimer, 600, nullptr);
    redraw();
}

void Browser::queue(std::function<void()> task) {
    pending.push_back(std::move(task));
    PostMessage(window, deferredMessage, 0, 0);
}

void Browser::drain() {
    if (pending.empty()) return;
    auto task = std::move(pending.front());
    pending.pop_front();
    task();
}

Tab* Browser::find(unsigned long long view) {
    if (view) for (auto& t : tabs) if (t->view == view) return t.get();
    return nullptr;
}

void Browser::select(int index) {
    if (index < 0 || index >= int(tabs.size())) return;
    Tab* previous = nullptr;
    if (index != prefs.active) {
        if (options[pref::treeTabs]) {
            int depth = tabs[index]->branch.depth;
            for (int i=index-1; i>=0 && depth; --i) {
                if (tabs[i]->branch.depth>=depth) continue;
                tabs[i]->branch.folded = false;
                depth = tabs[i]->branch.depth;
            }
        }
        webFullscreen(false);
        previous = &current();
        previous->frameUntil = 0;
        previous->awaitingPaint = false;
        if (!outgoing && previous->pageReady && paneIndex(index)<0 && fadeOutPage(true)) outgoing = previous->view;
        prefs.active = index;
    }
    auto& t = current();
    if (outgoing==t.view) outgoing = 0;
    t.lastActive = ++selection;
    if (paneFocus) {
        scheduleEco(t);
        selected();
        return changed();
    }
    if (!t.page.url.empty() && !t.live()) load(t);
    displayPages();
    if (previous && !paneFor(*previous)) display(*previous);
    selected();
    maintain();
    changed();
    if (!t.pageReady && !outgoing) redraw(true);
}

void Browser::openLaunch(const std::wstring& url) {
    std::filesystem::path pdf;
    if (isLocalPdf(url)) {
        wchar_t file[16384];
        DWORD length = std::size(file);
        if (FAILED(PathCreateFromUrlW(url.c_str(),file,&length,0))) return notify(L"Chemin du PDF non valide");
        pdf = file;
    }
    int index = prefs.active;
    if (!current().page.url.empty() || current().live()) {
        if (int(tabs.size())>=maxPages) return notify(L"Limite d’onglets atteinte");
        index = int(tabs.size());
        tabs.push_back(std::make_unique<Tab>());
    }
    tabs[index]->page = {url,pdf.empty() ? hostName(url) : pdf.filename().wstring()};
    tabs[index]->pdf = std::move(pdf);
    select(index);
}

void Browser::open(Page page, bool background, std::wstring pinUrl) {
    if (!page.url.empty() && !isWebUrl(page.url)) return;
    if (int(tabs.size()) >= maxPages) return notify(L"Limite d’onglets atteinte");
    auto tab = std::make_unique<Tab>();
    tab->page = std::move(page);
    tab->pinUrl = std::move(pinUrl);
    tabs.push_back(std::move(tab));
    if (background) changed();
    else select(int(tabs.size()) - 1);
}

bool Browser::hasChildren(int index) const {
    return index>=0 && index+1<int(tabs.size()) && tabs[index+1]->branch.depth>tabs[index]->branch.depth;
}

int Browser::branchEnd(int index) const {
    int end = index+1;
    while (end<int(tabs.size()) && tabs[end]->branch.depth>tabs[index]->branch.depth) ++end;
    return end;
}

int Browser::insertChild(Tab& parent) {
    int at = int(tabs.size());
    auto child = std::make_unique<Tab>();
    if (options[pref::treeTabs]) {
        constexpr int limits[] = {1,2,3,5,maxPages};
        int limit = limits[options[pref::treeDepth]];
        int root = int(tabs.size())-1;
        while (root>=0 && tabs[root].get()!=&parent) --root;
        if (root<0) return -1;
        while (root>0 && tabs[root]->branch.depth>=limit) --root;
        if (!hasChildren(root)) tabs[root]->branch.folded = false;
        child->branch.depth = tabs[root]->branch.depth+1;
        child->entering = true;
        at = branchEnd(root);
    }
    tabs.insert(tabs.begin()+at,std::move(child));
    if (prefs.active>=at) ++prefs.active;
    return at;
}

void Browser::promoteChildren(int index) {
    int end = branchEnd(index);
    for (int i=index+1; i<end; ++i) --tabs[i]->branch.depth;
}

int Browser::moveBranch(int from,int to,Placement placement) {
    int end = branchEnd(from);
    if (placement!=Placement::root && to>=from && to<end) return -1;
    int pos = placement==Placement::root ? int(tabs.size()) :
              placement==Placement::before ? to : branchEnd(to);
    int depth = placement==Placement::root ? 0 : tabs[to]->branch.depth+(placement==Placement::inside);
    if (placement==Placement::inside) tabs[to]->branch.folded = false;
    int delta = depth-tabs[from]->branch.depth;
    for (int i=from; i<end; ++i) tabs[i]->branch.depth += delta;
    auto* active = &current();
    if (pos<from) std::rotate(tabs.begin()+pos,tabs.begin()+from,tabs.begin()+end);
    else {
        std::rotate(tabs.begin()+from,tabs.begin()+end,tabs.begin()+pos);
        pos -= end-from;
    }
    for (int i=0; i<int(tabs.size()); ++i) if (tabs[i].get()==active) prefs.active = i;
    changed();
    return pos;
}

int Browser::unloadBranch(int index) {
    int released = 0;
    int end = branchEnd(index);
    for (int i=index; i<end; ++i) {
        auto& t = *tabs[i];
        if (shown(t) || t.protectedPage() || !t.controller || t.creating || t.view==outgoing) continue;
        discard(t);
        ++released;
    }
    releaseEnvironment();
    redraw();
    return released;
}

void Browser::close(int index,bool branch) {
    if (index < 0 || index >= int(tabs.size())) return;
    if (!branch && tabs[index]->pdfRevision &&
        MessageBoxW(window,L"Fermer ce PDF sans enregistrer tes modifications ?",L"Brume",
                    MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)!=IDYES) return;
    int end = branch ? branchEnd(index) : index+1;
    if (branch) {
        for (int i=index; i<end; ++i) {
            auto& item = *tabs[i];
            if (item.edited || item.downloads || item.opener || item.children || item.keep)
                return notify(L"Cette branche contient un onglet protégé. Ferme-le séparément.");
        }
    }
    bool active = prefs.active>=index && prefs.active<end;
    if (active) webFullscreen(false);
    bool split = splitVisible();
    Tab* survivor = nullptr;
    if (active && split) for (int i=0; i<int(tabs.size()); ++i) {
        if ((i<index || i>=end) && shown(*tabs[i]) && (!survivor || tabs[i]->lastActive>survivor->lastActive))
            survivor = tabs[i].get();
    }
    if (!detachPanes(index,end)) return;
    if (!branch) promoteChildren(index);
    for (int i=end-1; i>=index; --i) {
        auto& item = *tabs[i];
        if (!item.opener && isWebUrl(item.page.url) && !isSensitiveUrl(item.page.url)) {
            closed.emplace_front(item.page,item.pinUrl);
            if (closed.size() > 20) closed.pop_back();
        }
    }
    Tab& t = *tabs[active ? prefs.active : index];
    auto opener = t.opener;
    if (downloading(t.controller.Get())) {
        // Closing the controller also stops download events. Unload the page while the transfer owns it.
        t.controller->put_IsVisible(FALSE);
        for (auto& unsubscribe : t.subscriptions) unsubscribe();
        t.web->Navigate(L"about:blank");
        t.controller.Reset();
        t.web.Reset();
    } else if (t.controller && t.pageReady && !opener && !closingController &&
        (outgoing==t.view || (active && !split && !outgoing && int(tabs.size())>end-index && fadeOutPage(true)))) {
        outgoing = t.view;
        closingController = std::move(t.controller);
    }
    for (int i=end-1; i>=index; --i) discard(*tabs[i]);
    tabs.erase(tabs.begin()+index,tabs.begin()+end);
    // A discarded successor must wait for the last WebView's process to exit.
    releaseEnvironment();
    if (tabs.empty()) tabs.push_back(std::make_unique<Tab>());
    if (active) prefs.active = std::min(index,int(tabs.size())-1);
    else if (index<prefs.active) prefs.active -= end-index;
    if (active) {
        int next = prefs.active;
        for (int i = 0; i < int(tabs.size()); ++i)
            if (tabs[i]->lastActive > tabs[next]->lastActive) next = i;
        if (survivor) for (int i=0; i<int(tabs.size()); ++i)
            if (tabs[i].get()==survivor) next = i;
        if (opener) for (int i=0; i<int(tabs.size()); ++i)
            if (tabs[i]->view==opener) next = i;
        prefs.active = next;
        select(next);
    } else {
        if (split) displayPages();
        changed();
    }
}

void Browser::reopen() {
    if (closed.empty()) return notify(L"Aucun onglet à rouvrir");
    auto& [page,pin] = closed.front();
    if (!pin.empty() && (pinIndex(pin)<0 || pinnedTab(pin)>=0)) pin.clear();
    open(page,false,pin);
    closed.pop_front();
}

bool Browser::takeTab(Browser& source,int index) {
    auto& t = *source.tabs[index];
    if (!source.detachPanes(index,index+1)) return false;
    if (t.controller && FAILED(t.controller->put_ParentWindow(content))) {
        source.displayPages();
        return false;
    }
    if (source.trimming==t.view) source.finishTrim();
    for (auto& unsubscribe : t.subscriptions) unsubscribe();
    t.subscriptions.clear();
    environment = source.environment;
    tabs.front() = std::exchange(source.tabs[index],std::make_unique<Tab>());
    source.tabs[index]->branch = t.branch;
    t.branch = {};
    t.pinUrl.clear();
    t.awaitingPaint = false;
    t.frameUntil = 0;
    if (t.controller) {
        t.view = ++nextView;
        attach(t,true);
        t.controller->NotifyParentWindowPositionChanged();
    }
    auto translation = t.translation;
    if (translation.started) restoreTranslation(t);
    source.close(index);
    select(0);
    if (translation.started) startTranslation(t,translation.from,translation.to);
    return true;
}

void Browser::move(int from, int to) {
    if (from == to || from < 0 || to < 0 || from >= int(tabs.size()) || to >= int(tabs.size())) return;
    auto* active = &current();
    promoteChildren(from);
    auto tab = std::move(tabs[from]);
    tabs.erase(tabs.begin() + from);
    tab->branch = {to<int(tabs.size()) ? tabs[to]->branch.depth : 0,false};
    tabs.insert(tabs.begin() + to, std::move(tab));
    for (int i = 0; i < int(tabs.size()); ++i) if (tabs[i].get() == active) prefs.active = i;
    changed();
}

void Browser::visit(const std::wstring& url) {
    if (!isWebUrl(url)) return notify(L"Adresse non valide");
    auto& t = current();
    if (!t.pdf.empty()) return open({url,hostName(url)});
    if (t.web && !t.creating) {
        if (FAILED(t.web->Navigate(url.c_str()))) notify(L"Navigation impossible");
        else focusPage();
    } else {
        t.scrollY = 0;
        t.page = {url, hostName(url)};
        t.icon.reset();
        load(t);
        maintain();
        changed();
        redraw(true);
    }
}

void Browser::refresh() {
    auto& t = current();
    if (t.pdfRevision) return notify(L"Enregistre tes modifications avec Ctrl+S avant de recharger ce PDF.");
    if (!t.web) retryPage();
    else if (t.loading) t.web->Stop();
    else t.web->Reload();
}

void Browser::retryPage() {
    auto& t = current();
    if (t.page.url.empty()) return;
    if (t.slow && !t.protectedPage()) {
        discard(t);
        releaseEnvironment();
    }
    load(t);
    redraw(true);
}

void Browser::focusPage() {
    if (paneFocus) return;
    auto& t = current();
    if (t.controller && !minimized && !covered && !outgoing)
        t.controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    else SetFocus(window);
}


int Browser::pinIndex(const std::wstring& url) const {
    for (int i = 0; i < int(prefs.pins.size()); ++i)
        if (prefs.pins[i].url == url) return i;
    return -1;
}

int Browser::pinnedTab(const std::wstring& url) const {
    for (int i = 0; i < int(tabs.size()); ++i)
        if (tabs[i]->pinUrl==url) return i;
    return -1;
}

Icon thumbnail(Gdiplus::Image& image) {
    if (!image.GetWidth() || !image.GetHeight()) return {};
    auto icon = std::make_shared<Gdiplus::Bitmap>(32,32,PixelFormat32bppPARGB);
    Gdiplus::Graphics g(icon.get());
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    bool exact = image.GetWidth()==image.GetHeight() && 32%image.GetWidth()==0;
    g.SetInterpolationMode(exact ? Gdiplus::InterpolationModeNearestNeighbor :
                                   Gdiplus::InterpolationModeHighQualityBicubic);
    Gdiplus::ImageAttributes edges;
    edges.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
    if (g.DrawImage(&image,Gdiplus::Rect(0,0,32,32),0,0,image.GetWidth(),image.GetHeight(),
                    Gdiplus::UnitPixel,&edges)!=Gdiplus::Ok) return {};
    return icon;
}

Icon Browser::iconFor(const std::wstring& key) const {
    auto it = icons.find(key);
    return it==icons.end() ? Icon{} : it->second;
}

void Browser::rememberIcon(const std::wstring& key, const Icon& icon) {
    if (isSensitiveUrl(key)) return;
    if (icon && icon==iconFor(key)) return;
    library.saveIcon(key,icon);
    if (!icon) icons.erase(key);
    else {
        if (icons.size()>=128 && !icons.contains(key)) icons.erase(icons.begin());
        icons[key] = icon;
    }
}

void Browser::openPin(int index, bool background) {
    if (index < 0 || index >= int(prefs.pins.size())) return;
    const auto& page = prefs.pins[index];
    int found = pinnedTab(page.url);
    if (found<0) {
        for (int i = 0; i < int(tabs.size()); ++i) {
            if (tabs[i]->pinUrl.empty() && tabs[i]->page.url==page.url) {
                if (tabs[i]->branch.depth) i = moveBranch(i,0,Placement::root);
                tabs[i]->pinUrl = page.url;
                found = i;
                break;
            }
        }
    }
    if (found>=0) return background ? changed() : select(found);
    if (!background && current().page.url.empty()) {
        current().pinUrl = page.url;
        return visit(page.url);
    }
    open(page,background,page.url);
}

void Browser::resize(RECT area) {
    if (EqualRect(&bounds,&area)) return;
    bounds = area;
    if (!ready) return;
    if (outgoing) {
        if (closingController) closingController->put_Bounds(bounds);
        else if (auto* tab = find(outgoing); tab && tab->controller) tab->controller->put_Bounds(bounds);
    }
    if (!panes.empty()) layoutPanes();
    if (!current().controller || current().hiddenAt || paneFor(current())) return;
    if (trimming==current().view) finishTrim();
    current().controller->put_Bounds(bounds);
}

int Browser::viewportHeight() const {
    return std::max(1,MulDiv(bounds.bottom-bounds.top,96,GetDpiForWindow(window)));
}

void Browser::setEco(bool enabled) {
    prefs.eco = enabled;
    current().nextTrim = 0;
    scheduleEco(current());
    changed();
}

void Browser::scheduleEco(Tab& t) {
    if (&current()!=&t) return;
    KillTimer(window,ecoTimer);
    if (trimming) {
        if (covered && prefs.eco && !minimized && !t.protectedPage() && !t.loading && trimming==t.view) return;
        finishTrim();
    }
    if (!canTrim()) return;
    if (covered) {
        SetTimer(window,ecoTimer,surfaceGrace,nullptr);
        return;
    }
    auto now = GetTickCount64();
    bool distant = std::abs(t.scrollY-t.lastTrimY)>=2*viewportHeight();
    auto earliest = t.nextTrim;
    if (distant && earliest>trimInterval/2) earliest -= trimInterval/2;
    auto delay = std::max(now+(distant ? 1500 : 2300),earliest)-now;
    SetTimer(window,ecoTimer,UINT(delay),nullptr);
}

bool Browser::canTrim() {
    auto& t = current();
    return ready && prefs.eco && !trimming && !minimized && t.web && !t.loading && !t.creating &&
           (!t.hiddenAt || covered) &&
           !t.page.url.empty() && !t.protectedPage() && !t.suspending && !t.sleeping;
}

bool Browser::trimPage() {
    if (!canTrim()) return false;
    auto view = QUERY(current().web.Get(),ICoreWebView2_19);
    if (!view || (!covered && !SetTimer(window,trimTimer,2500,nullptr))) return false;
    if (FAILED(view->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW))) {
        KillTimer(window,trimTimer);
        return false;
    }
    trimming = current().view;
    if (!covered) {
        current().nextTrim = GetTickCount64()+trimInterval;
        current().lastTrimY = current().scrollY;
    }
    return true;
}

void Browser::finishTrim() {
    KillTimer(window,trimTimer);
    auto* t = find(trimming);
    trimming = 0;
    if (t && t->web) {
        if (auto view = QUERY(t->web.Get(),ICoreWebView2_19))
            view->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
    }
}

void Browser::coverPage(bool value) {
    if (covered==value) return;
    covered = value;
    displayPages();
}

void Browser::finishPageSwitch() {
    if (!outgoing) return;
    auto previous = find(outgoing);
    outgoing = 0;
    if (!ready) return;
    displayPages();
    if (previous && previous!=&current() && !paneFor(*previous)) display(*previous);
    if (closingController) {
        closingController->Close();
        closingController.Reset();
    }
    if (GetFocus()==window && current().pageReady) focusPage();
    maintain();
    redraw(true);
}

void Browser::display(Tab& t) {
    bool show = shown(t) && !covered && !minimized;
    if (trimming && trimming==t.view) finishTrim();
    if (show) t.hiddenAt = 0;
    else if (!t.hiddenAt) t.hiddenAt = GetTickCount64();
    if (!t.controller) return;
    if (show && !paneFor(t)) t.controller->put_Bounds(bounds);
    if (shown(t) && !minimized && (t.sleeping || t.suspending)) resume(t);
    t.controller->put_IsVisible(outgoing && !covered && !minimized ? t.view==outgoing : show);
    scheduleEco(t);
}

void Browser::visibility(bool value) {
    if (!ready || minimized == value) return;
    minimized = value;
    displayPages();
    if (minimized) maintain();
}

void Browser::unlinkPopup(Tab& t) {
    if (auto* parent = find(t.opener)) --parent->children;
    t.opener = 0;
}

void Browser::discard(Tab& t) {
    unlinkPopup(t);
    if (t.children) {
        for (auto& child : tabs) if (child->opener==t.view) child->opener = 0;
        t.children = 0;
    }
    t.popup = false;
    t.request.reset();
    t.media = {};
    if (&t==&current()) KillTimer(window,ecoTimer);
    t.nextTrim = 0;
    if (trimming && trimming==t.view) finishTrim();
    t.view = 0;
    t.subscriptions.clear();
    closingView(t.web.Get());
    if (t.controller) t.controller->Close();
    t.controller.Reset();
    t.web.Reset();
    t.loading = t.creating = t.sleeping = t.suspending = t.pageReady = false;
    t.slow = t.awaitingPaint = false;
    t.openingAt = t.frameUntil = 0;
    t.audio = t.back = t.forward = t.edited = false;
    t.pdfSaveUrl.clear();
    t.pdfRevision = 0;
    t.downloads = 0;
    t.hideDownloadDialog = false;
    t.translation = {};
    t.navigation = 0;
}

void Browser::closingView(ICoreWebView2* web) {
    if (!ready || !web) return;
    for (auto* peer : group->windows) if (peer!=this && peer->environment) return;
    for (const auto& t : tabs) if (t->live() && t->web.Get()!=web) return;
    UINT32 pid = 0;
    if (FAILED(web->get_BrowserProcessId(&pid)) || !pid) return;
    departing.reset(OpenProcess(SYNCHRONIZE,FALSE,pid));
    exitDeadline = GetTickCount64()+2000;
    if (departing && !SetTimer(window,restartTimer,30,nullptr)) departing.reset();
}

void Browser::resumeStarts() {
    if (departing && GetTickCount64()<exitDeadline &&
        WaitForSingleObject(departing.get(),0)==WAIT_TIMEOUT) return;
    KillTimer(window,restartTimer);
    departing.reset();
    auto work = std::move(starts);
    starts.clear();
    for (auto& start : work) start();
}

void Browser::startEngine(std::function<void(HRESULT,ICoreWebView2Environment*)> done) {
    auto start = [this,done=std::move(done)] {
        auto options = extensionOptions();
        if (this->options[pref::language])
            options->put_Language(pref::locales[this->options[pref::language]]);
        auto profile = directory / "WebView";
        auto hr = CreateCoreWebView2EnvironmentWithOptions(nullptr,profile.c_str(),options.Get(),
            HANDLER(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,done));
        if (FAILED(hr)) done(hr,nullptr);
    };
    // Reopening the same profile during shutdown can leave the old runtime running.
    if (departing) starts.push_back(std::move(start));
    else if (!IsWindowVisible(window)) queue(std::move(start));
    else start();
}

void Browser::releaseEnvironment() {
    for (const auto& t : tabs) if (t->live()) return;
    for (const auto& item : transfers) if (item->source) return;
    translator.reset();
    environment.Reset();
}

void Browser::suspend(Tab& t) {
    if (t.suspending || t.sleeping || !t.web || t.loading || t.protectedPage()) return;
    auto web = QUERY(t.web.Get(), ICoreWebView2_3);
    if (!web) return;
    t.suspending = true;
    auto completed = callback<ICoreWebView2TrySuspendCompletedHandler, IID_ICoreWebView2TrySuspendCompletedHandler>(
        [this, life = std::weak_ptr(lifetime), id = t.view](HRESULT hr, BOOL ok) {
            if (life.expired()) return;
            if (auto* tab = find(id)) {
                tab->suspending = false;
                tab->sleeping = SUCCEEDED(hr) && ok;
                if (!tab->hiddenAt || tab->protectedPage() || (shown(*tab) && !minimized)) {
                    resume(*tab);
                    scheduleEco(*tab);
                }
                redraw();
            }
        });
    if (FAILED(web->TrySuspend(completed.Get()))) t.suspending = false;
}

void Browser::maintain(bool release) {
    maintainTranslator();
    if (release && outgoing) finishPageSwitch();
    std::vector<std::shared_ptr<Download>> pendingDownloads;
    for (auto& item : transfers) if (item->operation) pendingDownloads.push_back(item);
    for (auto& item : pendingDownloads) finishDownload(*item);
    ULONGLONG now = GetTickCount64();
    auto& active = current();
    if (active.openingAt && !active.slow && !active.pageReady && !active.failed &&
        !active.protectedPage() && now-active.openingAt>=12000) {
        active.slow = true;
        redraw(true);
    }
    int count = 0;
    std::vector<Tab*> candidates;
    for (auto& t : tabs) {
        if (!t->live()) continue;
        if (t->media.visible() && t->media.pausedAt && now-t->media.pausedAt>=600000) {
            t->media.dismissed = true;
            redraw();
        }
        ++count;
        if (!t->hiddenAt || (outgoing && t->view==outgoing)) continue;
        if (t->protectedPage()) {
            if (t->sleeping) resume(*t);
            continue;
        }
        if (!shown(*t)) candidates.push_back(t.get());
        else if (minimized) suspend(*t);
    }
    std::sort(candidates.begin(), candidates.end(),
              [](Tab* a, Tab* b) { return a->hiddenAt < b->hiddenAt; });
    bool idle = prefs.limit==1 && current().page.url.empty() && !hosting;
    for (auto* t : candidates) {
        auto age = now - t->hiddenAt;
        if (release || count > prefs.limit || age >= (idle ? emptyTabGrace : unloadAfter)) {
            discard(*t);
            --count;
            redraw();
        } else {
            auto grace = prefs.eco ? (t->scrollY>=viewportHeight() ? surfaceGrace : emptyTabGrace) : sleepAfter;
            if (age>=grace || minimized) suspend(*t);
        }
    }
    if (!count) releaseEnvironment();
}

void Browser::fail(Tab& tab) {
    discard(tab);
    tab.failed = true;
    if (paneFor(tab)) {
        for (int i=0; i<int(tabs.size()); ++i)
            if (tabs[i].get()==&tab) detachPanes(i,i+1);
        displayPages();
        notify(L"Impossible d’afficher un des volets");
    }
    releaseEnvironment();
    redraw(true);
}

void Browser::recoverPage(Tab& source, bool browserExited) {
    bool active = browserExited || shown(source);
    if (browserExited) {
        // All controllers share the failed process. Drop them before starting another one.
        for (auto& t : tabs) if (t->live()) discard(*t);
        for (auto& item : transfers) {
            if (!item->operation) continue;
            item->operation.Reset();
            item->source.Reset();
            item->error = L"Téléchargement interrompu";
        }
        downloadsChanged(false);
    } else discard(source);
    releaseEnvironment();
    if (active && (!current().page.url.empty() || hosting)) {
        auto now = GetTickCount64();
        if (now>=retryAfter) {
            retryAfter = now+30000;
            load(browserExited ? current() : source);
        } else {
            if (!panes.empty()) endSplit();
            (browserExited ? current() : source).failed = true;
            notify(L"Le moteur de navigation s’est arrêté");
        }
    }
    redraw(true);
}

void Browser::extensionHost(bool required) {
    hosting = required;
    if (required) {
        if (!current().live() && !current().failed) load(current());
    } else {
        for (auto& t : tabs) if (t->page.url.empty() && t->live()) discard(*t);
        releaseEnvironment();
    }
}

void Browser::load(Tab& t) {
    t.failed = false;
    if (t.live()) return;
    if (!t.page.url.empty()) t.openingAt = GetTickCount64();
    t.restoreScroll = t.scrollY > 0;
    if (environment) return create(t);
    if (initializing) return;
    initializing = true;
    startEngine([this,life=std::weak_ptr(lifetime)](HRESULT result,ICoreWebView2Environment* env) {
        if (life.expired()) return;
        initializing = false;
        if (current().page.url.empty() && !hosting) return;
        if (FAILED(result) || !env) return fail(current());
        environment = env;
        create(current());
        if (splitVisible()) for (auto& t : tabs)
            if (environment && shown(*t) && !t->live() && !t->failed) create(*t);
    });
}

void Browser::create(Tab& t) {
    t.creating = true;
    t.view = ++nextView;
    auto handler = callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
                            IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
        [this, life = std::weak_ptr(lifetime), id = t.view](HRESULT status, ICoreWebView2Controller* ctrl) {
            Tab* tab = life.expired() ? nullptr : find(id);
            if (!tab) {
                if (ctrl) ctrl->Close();
                return;
            }
            if (FAILED(status) || !ctrl) return fail(*tab);
            tab->controller = ctrl;
            if (FAILED(ctrl->get_CoreWebView2(&tab->web)) || !tab->web) return fail(*tab);
            if (!tab->pdf.empty()) {
                auto view = QUERY(tab->web.Get(),ICoreWebView2_3);
                if (!view || FAILED(view->SetVirtualHostNameToFolderMapping(L"pdf.brume.invalid",L"PDF",
                    COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY))) return fail(*tab);
            }
            if (auto* pane = paneFor(*tab); pane && FAILED(ctrl->put_ParentWindow(pane->host))) return fail(*tab);
            ctrl->put_Bounds(viewBounds(*tab));
            display(*tab);
            tab->loading = true;
            attach(*tab);
            if (tab->pdf.empty()) checkExtensions(tab->web.Get());
            if (tab == &current() && GetFocus() == window) focusPage();
            redraw(true);
        });
    auto hr = t.pdf.empty() ? environment->CreateCoreWebView2Controller(content,handler.Get()) :
                              createPdfView(handler.Get());
    if (FAILED(hr)) fail(t);
}

void Browser::applyPrivacy(ICoreWebView2Settings* settings) {
    settings->put_AreHostObjectsAllowed(FALSE);
    settings->put_AreDevToolsEnabled(options[pref::tools]);
    if (auto form = QUERY(settings,ICoreWebView2Settings4)) {
        form->put_IsPasswordAutosaveEnabled(options[pref::autosave]);
        form->put_IsGeneralAutofillEnabled(options[pref::autofill]);
    }
}

void Browser::filterPermission(ICoreWebView2PermissionRequestedEventArgs* args) {
    COREWEBVIEW2_PERMISSION_KIND kind{};
    if (FAILED(args->get_PermissionKind(&kind))) return;
    int i = int(kind)-int(COREWEBVIEW2_PERMISSION_KIND_MICROPHONE);
    if (i<0 || i>=int(std::size(pref::permissionKeys)) || !options[pref::permissionKeys[i]]) return;
    if (auto request = QUERY(args,ICoreWebView2PermissionRequestedEventArgs3))
        request->put_SavesInProfile(FALSE);
    args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
}

void Browser::applyPreferences(Tab& tab, bool zoom) {
    if (!tab.web) return;
    if (zoom) tab.controller->put_ZoomFactor(options.defaultZoom());
    if (auto audio = QUERY(tab.web.Get(),ICoreWebView2_8))
        audio->put_IsMuted(options[pref::mute]);
    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(tab.web->get_Settings(&settings))) {
        applyPrivacy(settings.Get());
        settings->put_IsScriptEnabled(!tab.pdf.empty() || options[pref::javascript]);
        settings->put_AreDefaultScriptDialogsEnabled(options[pref::dialogs]);
        settings->put_IsStatusBarEnabled(options[pref::statusBar]);
        if (auto s = QUERY(settings.Get(), ICoreWebView2Settings6)) {
            s->put_IsPinchZoomEnabled(options[pref::pinch]);
            s->put_IsSwipeNavigationEnabled(options[pref::swipe]);
            s->put_AreBrowserAcceleratorKeysEnabled(options[pref::accelerator]);
        }
    }
    auto view = QUERY(tab.web.Get(),ICoreWebView2_13);
    ComPtr<ICoreWebView2Profile> profile;
    if (!view || FAILED(view->get_Profile(&profile))) return;
    profile->put_PreferredColorScheme(COREWEBVIEW2_PREFERRED_COLOR_SCHEME(options[pref::scheme]));
    if (auto p = QUERY(profile.Get(),ICoreWebView2Profile3))
        p->put_PreferredTrackingPreventionLevel(COREWEBVIEW2_TRACKING_PREVENTION_LEVEL(options[pref::tracking]));
    if (!options.destination.empty()) {
        if (FAILED(profile->put_DefaultDownloadFolderPath(options.destination.c_str())))
            notify(L"Dossier de téléchargement inaccessible");
    } else {
        PWSTR path = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads,0,nullptr,&path))) {
            profile->put_DefaultDownloadFolderPath(path);
            CoTaskMemFree(path);
        }
    }
}

bool Browser::eraseVisits(const std::wstring& url) {
    if (!library.erase(false,url)) return false;
    for (auto* peer : group->windows) peer->historyCleared();
    return true;
}

void Browser::clearWebData(COREWEBVIEW2_BROWSING_DATA_KINDS kinds) {
    auto view = QUERY(current().web.Get(),ICoreWebView2_13);
    ComPtr<ICoreWebView2Profile> profile;
    if (!view || FAILED(view->get_Profile(&profile))) return notify(L"Le moteur web démarre. Réessaie dans un instant.");
    auto p = QUERY(profile.Get(),ICoreWebView2Profile2);
    if (!p) return notify(L"Nettoyage indisponible");
    auto hr = p->ClearBrowsingData(kinds,HANDLER(ICoreWebView2ClearBrowsingDataCompletedHandler,
        [this,kinds,life=std::weak_ptr(lifetime)](HRESULT result) {
            if (life.expired()) return;
            if (FAILED(result)) return notify(L"Impossible d’effacer les données du moteur web");
            if (kinds==COREWEBVIEW2_BROWSING_DATA_KINDS_BROWSING_HISTORY && !eraseVisits())
                return notify(L"Impossible de vider l’historique de Brume");
            notify(L"Données effacées");
        }));
    if (FAILED(hr)) notify(L"Nettoyage indisponible");
}

void Browser::reveal(Tab& t) {
    if (t.page.url.empty()) return;
    if (t.pageReady) {
        t.awaitingPaint = false;
        if (&t==&current()) redraw();
        return;
    }
    t.pageReady = true;
    t.slow = false;
    if (t.volume!=100) restoreVolume(t);
    if (&t==&current()) {
        redraw(true);
        if (GetFocus()==window) focusPage();
    }
    t.openingAt = 0;
}

void Browser::attach(Tab& tab,bool moved) {
    auto* web = tab.web.Get();
    handlePageMenus(tab);
    auto id = tab.view;
    auto activeView = [this, life = std::weak_ptr(lifetime), id]() -> Tab* {
        return life.expired() ? nullptr : find(id);
    };
    tab.listen(tab.controller.Get(),&ICoreWebView2Controller::add_GotFocus,&ICoreWebView2Controller::remove_GotFocus,
        HANDLER(ICoreWebView2FocusChangedEventHandler,
        [this,activeView](auto*,auto*) {
            auto* t = activeView();
            if (!t || t==&current() || !shown(*t) || covered || minimized || paneFocus) return;
            for (int i=0; i<int(tabs.size()); ++i) if (tabs[i].get()==t) {
                struct Reset { bool& flag; ~Reset() { flag = false; } } reset{paneFocus};
                paneFocus = true;
                return select(i);
            }
        }));
    if (!moved) applyPreferences(tab,true);
    tab.listen(web,&ICoreWebView2::add_PermissionRequested,&ICoreWebView2::remove_PermissionRequested,
        HANDLER(ICoreWebView2PermissionRequestedEventHandler,
        [this,activeView](auto*,auto* args) {
            if (activeView()) filterPermission(args);
        }));

    auto v18 = QUERY(web,ICoreWebView2_18);
    auto appLinkSource = [this,activeView,supported=bool(v18)](const std::wstring& url) -> Tab* {
        auto* t = activeView();
        if (!supported || !t || t!=&current() || minimized || covered || !isWebUrl(t->page.url)) return nullptr;
        return isAppLink(url) ? t : nullptr;
    };
    if (v18) {
        tab.listen(v18.Get(),&ICoreWebView2_18::add_LaunchingExternalUriScheme,&ICoreWebView2_18::remove_LaunchingExternalUriScheme,
            HANDLER(ICoreWebView2LaunchingExternalUriSchemeEventHandler,
            [appLinkSource](auto*,auto* args) {
                LPWSTR raw = nullptr, source = nullptr;
                args->get_Uri(&raw);
                auto url = take(raw);
                auto hr = args->get_InitiatingOrigin(&source);
                auto origin = take(source);
                if (!appLinkSource(url) || FAILED(hr) || (!origin.empty() && !isWebUrl(origin)))
                    args->put_Cancel(TRUE);
            }));
    }
    tab.listen(web,&ICoreWebView2::add_NavigationStarting,&ICoreWebView2::remove_NavigationStarting,
        HANDLER(ICoreWebView2NavigationStartingEventHandler,
        [this,activeView,appLinkSource](auto*, auto* args) {
            auto* t = activeView();
            LPWSTR raw = nullptr;
            args->get_Uri(&raw);
            auto url = take(raw);
            bool local = t && url.starts_with(L"file:///") && url==t->page.url;
            bool allowed = t && (t->pdf.empty() ? local || isWebUrl(url) || (t->popup && url==L"about:blank")
                                                : !t->pdfRevision && url==t->source());
            if (!allowed) {
                // WebView2 prompts after NavigationStarting without replacing the document.
                if (appLinkSource(url)) return;
                args->put_Cancel(TRUE);
                if (t) notify(L"Adresse non prise en charge");
                return;
            }
            if (trimming && trimming==t->view) finishTrim();
            args->get_NavigationId(&t->navigation);
            if (!t->pageReady && !t->openingAt) t->openingAt = GetTickCount64();
            if (t->pageReady && !t->awaitingPaint && t==&current() && !outgoing)
                t->awaitingPaint = fadeOutPage(false);
            t->loading = true;
            t->nextTrim = 0;
            t->lastTrimY = 0;
            scheduleEco(*t);
            redraw();
        }));
    tab.listen(web,&ICoreWebView2::add_ContentLoading,&ICoreWebView2::remove_ContentLoading,
        HANDLER(ICoreWebView2ContentLoadingEventHandler,
        [activeView](auto*,auto*) {
            if (auto* t = activeView()) t->translation = {};
        }));
    tab.listen(web,&ICoreWebView2::add_SourceChanged,&ICoreWebView2::remove_SourceChanged,
        HANDLER(ICoreWebView2SourceChangedEventHandler,
        [this, activeView](auto* source, auto* args) {
            auto* t = activeView();
            if (!t) return;
            LPWSTR raw = nullptr;
            source->get_Source(&raw);
            auto url = take(raw);
            if (!t->pdf.empty() || !isWebUrl(url)) return;
            BOOL fresh = false;
            args->get_IsNewDocument(&fresh);
            if (fresh && (!t->restoreScroll || t->page.url != url)) {
                t->scrollY = 0;
                t->restoreScroll = false;
            }
            t->page.url = url;
            if (fresh) {
                t->media = {};
                t->icon.reset();
                t->page.title = hostName(url);
                t->edited = false;
            }
            if (!t->pageReady && t==&current()) redraw(true);
            changed();
        }));
    tab.listen(web,&ICoreWebView2::add_HistoryChanged,&ICoreWebView2::remove_HistoryChanged,
        HANDLER(ICoreWebView2HistoryChangedEventHandler,
        [this, activeView](auto* source, auto*) {
            if (auto* t = activeView()) {
                BOOL back = false, forward = false;
                source->get_CanGoBack(&back);
                source->get_CanGoForward(&forward);
                t->back = back;
                t->forward = forward;
                redraw();
            }
        }));
    auto showDocument = [this, activeView](auto* args) {
        auto* t = activeView();
        if (!t || (t->pageReady && !t->awaitingPaint) || t->page.url.empty()) return;
        UINT64 navigation = 0;
        if (FAILED(args->get_NavigationId(&navigation)) || !navigation || navigation!=t->navigation) return;
        reveal(*t);
    };
    if (auto v2 = QUERY(web,ICoreWebView2_2)) {
        tab.listen(v2.Get(),&ICoreWebView2_2::add_DOMContentLoaded,&ICoreWebView2_2::remove_DOMContentLoaded,
            HANDLER(ICoreWebView2DOMContentLoadedEventHandler,
            [showDocument](auto*,auto* args) { showDocument(args); }));
    }
    tab.listen(web,&ICoreWebView2::add_NavigationCompleted,&ICoreWebView2::remove_NavigationCompleted,
        HANDLER(ICoreWebView2NavigationCompletedEventHandler,
        [this, activeView, showDocument](auto*, auto* args) {
            showDocument(args);
            if (auto* t = activeView()) {
                UINT64 completed = 0;
                args->get_NavigationId(&completed);
                if (completed != t->navigation) return;
                t->loading = false;
                BOOL success = false;
                args->get_IsSuccess(&success);
                if (success && !t->page.url.empty()) {
                    if (t->translatable() && t->translation.id.empty()) detectLanguage(*t);
                    if (!t->pdf.empty()) {
                        t->edited = false;
                        t->pdfSaveUrl.clear();
                        if (!sendPdf(*t)) notify(L"Impossible d’ouvrir ce PDF. Vérifie le fichier et WebView2.");
                    } else if (t->opener) {
                        t->web->ExecuteScript(L"window.opener !== null",
                            HANDLER(ICoreWebView2ExecuteScriptCompletedHandler,
                            [this,activeView,completed](HRESULT hr,LPCWSTR value) {
                                auto* tab = activeView();
                                if (tab && tab->navigation==completed && SUCCEEDED(hr) && value && !wcscmp(value,L"false"))
                                    unlinkPopup(*tab);
                            }));
                    } else if (options[pref::record] && isWebUrl(t->page.url)) library.remember(t->page,false);
                    scheduleEco(*t);
                }
                if (t->restoreScroll && t->scrollY) {
                    auto script = L"window.scrollTo(0," + std::to_wstring(t->scrollY) + L")";
                    t->web->ExecuteScript(script.c_str(), nullptr);
                }
                t->restoreScroll = false;
                changed();
            }
        }));
    tab.listen(web,&ICoreWebView2::add_DocumentTitleChanged,&ICoreWebView2::remove_DocumentTitleChanged,
        HANDLER(ICoreWebView2DocumentTitleChangedEventHandler,
        [this, activeView](auto* source, auto*) {
            auto* t = activeView();
            if (!t || !t->pdf.empty()) return;
            LPWSTR raw = nullptr;
            source->get_DocumentTitle(&raw);
            auto title = take(raw);
            if (title.size() > 512) title.resize(512);
            if (!title.empty() && IS_HIGH_SURROGATE(title.back())) title.pop_back();
            if (!title.empty()) t->page.title = title;
            changed();
        }));
    tab.listen(web,&ICoreWebView2::add_NewWindowRequested,&ICoreWebView2::remove_NewWindowRequested,
        HANDLER(ICoreWebView2NewWindowRequestedEventHandler,
        [this,activeView,appLinkSource](auto*, auto* args) {
            args->put_Handled(TRUE);
            BOOL user = false;
            args->get_IsUserInitiated(&user);
            auto* opener = activeView();
            if (!opener || !user || options[pref::popup]==2) return;
            LPWSTR raw = nullptr;
            args->get_Uri(&raw);
            auto url = take(raw);
            if (!opener->pdf.empty()) {
                if (isWebUrl(url)) queue([this,url] { open({url,hostName(url)}); });
                return;
            }
            if (!isWebUrl(url) && !url.empty() && url!=L"about:blank") {
                auto* source = appLinkSource(url);
                if (!source) return;
                queue([this,appLinkSource,url,navigation=source->navigation] {
                    auto* t = appLinkSource(url);
                    if (!t || t->navigation!=navigation) return;
                    if (FAILED(t->web->Navigate(url.c_str()))) notify(L"Adresse non prise en charge");
                });
                return;
            }
            bool background = options[pref::popup]==1 || GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MBUTTON) < 0;
            auto request = std::make_shared<WindowRequest>();
            request->args = args;
            if (FAILED(args->GetDeferral(&request->wait))) return;
            queue([this,activeView,request,url,background] {
                auto* parent = activeView();
                if (!parent || !environment) return;
                if (int(tabs.size())>=maxPages) return notify(L"Limite d’onglets atteinte");
                int index = insertChild(*parent);
                if (index<0) return;
                auto& child = *tabs[index];
                if (isWebUrl(url)) child.page = {url,hostName(url)};
                child.popup = true;
                child.request = request;
                child.opener = parent->view;
                ++parent->children;
                create(child);
                if (!background && !child.failed) select(index);
                else changed();
            });
        }));
    tab.listen(web,&ICoreWebView2::add_WindowCloseRequested,&ICoreWebView2::remove_WindowCloseRequested,
        HANDLER(ICoreWebView2WindowCloseRequestedEventHandler,
        [this,activeView](auto*,auto*) {
            queue([this,activeView] {
                auto* t = activeView();
                if (!t || !t->popup) return;
                for (int i=0; i<int(tabs.size()); ++i)
                    if (tabs[i].get()==t) return close(i);
            });
        }));
    tab.listen(tab.controller.Get(),&ICoreWebView2Controller::add_AcceleratorKeyPressed,&ICoreWebView2Controller::remove_AcceleratorKeyPressed,
        HANDLER(ICoreWebView2AcceleratorKeyPressedEventHandler,
        [this, activeView](auto*, auto* args) {
            if (!activeView()) return;
            COREWEBVIEW2_KEY_EVENT_KIND kind{};
            args->get_KeyEventKind(&kind);
            if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN &&
                kind != COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN) return;
            UINT key = 0;
            args->get_VirtualKey(&key);
            if (shortcut(key, true)) args->put_Handled(TRUE);
        }));
    tab.listen(web,&ICoreWebView2::add_ContainsFullScreenElementChanged,&ICoreWebView2::remove_ContainsFullScreenElementChanged,
        HANDLER(ICoreWebView2ContainsFullScreenElementChangedEventHandler,
        [this, activeView](auto* source, auto*) {
            if (!activeView()) return;
            BOOL show = false;
            source->get_ContainsFullScreenElement(&show);
            queue([this, activeView, show] {
                if (activeView() == &current()) webFullscreen(show);
            });
        }));
    tab.listen(web,&ICoreWebView2::add_ProcessFailed,&ICoreWebView2::remove_ProcessFailed,
        HANDLER(ICoreWebView2ProcessFailedEventHandler,
        [this, activeView](auto*, auto* args) {
            COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
            args->get_ProcessFailedKind(&kind);
            if (!activeView()) return;
            if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) {
                queue([this, activeView, kind] {
                    if (auto* t = activeView()) recoverPage(*t,kind==COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED);
                });
            }
        }));

    auto navigate = [this, activeView](HRESULT, LPCWSTR) {
        if (auto* t = activeView()) {
            t->creating = false;
            // WebView2 must perform the original navigation to keep window.opener and POST data.
            if (auto request = std::move(t->request)) {
                if (!t->opener || FAILED(request->args->put_NewWindow(t->web.Get()))) fail(*t);
                return;
            }
            if (t->page.url.empty()) {
                t->loading = false;
                redraw();
            } else if (FAILED(t->web->Navigate(t->source()))) fail(*t);
        }
    };
    static const std::wstring init = microphoneScript() + L"\n" + mediaScript() +
        LR"JS((() => {
            if (window !== window.top) return;
            const paint = new PerformanceObserver(entries => {
                if (!entries.getEntriesByName('first-contentful-paint').length) return;
                paint.disconnect();
                window.chrome.webview.postMessage('paint');
            });
            paint.observe({type:'paint',buffered:true});
            const edited = e => {
                if (!e.isTrusted || !(e.target.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(e.target.tagName))) return;
                window.removeEventListener('input', edited, true);
                window.chrome.webview.postMessage('edited');
            };
            window.addEventListener('input', edited, true);
            let last = -Infinity;
            const active = e => {
                const now = performance.now();
                if (!e.isTrusted || now-last<500) return;
                last = now;
                window.chrome.webview.postMessage('activity');
            };
            for (const event of ['scroll','wheel','pointerdown','keydown'])
                window.addEventListener(event,active,{ passive:true, capture:true });
            window.addEventListener('scrollend', () => {
                window.chrome.webview.postMessage('scroll:' + Math.round(window.scrollY));
            }, { passive: true });
        })())JS";
    if (!moved && tab.pdf.empty()) {
        auto registration = web->AddScriptToExecuteOnDocumentCreated(init.c_str(),
            HANDLER(ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler,navigate));
        if (FAILED(registration)) navigate(registration, nullptr);
    }
    tab.listen(web,&ICoreWebView2::add_WebMessageReceived,&ICoreWebView2::remove_WebMessageReceived,
        HANDLER(ICoreWebView2WebMessageReceivedEventHandler,
        [this, activeView](ICoreWebView2* sender, auto* args) {
            if (auto* t = activeView()) {
                LPWSTR raw = nullptr;
                if (sender!=t->web.Get() || t->page.url.empty() ||
                    FAILED(args->get_Source(&raw)) || take(raw)!=t->source()) return;
                raw = nullptr;
                if (FAILED(sender->get_Source(&raw)) || take(raw)!=t->source()) return;
                raw = nullptr;
                if (FAILED(args->TryGetWebMessageAsString(&raw)) || !raw) return;
                std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> message(raw,CoTaskMemFree);
                constexpr size_t limit = 2*1024*1024;
                std::wstring_view data(raw,wcsnlen(raw,limit+1));
                if (data.size()>limit) return;
                if (((data.starts_with(L"microphone:") && data.size()==47) ||
                     (data.starts_with(L"microphone:change:") && data.size()==54)) && t->pdf.empty()) {
                    requestMicrophone(*t,std::wstring(data));
                } else if (data.starts_with(L"media:") || data.starts_with(L"artwork:")) {
                    mediaMessage(*t,data);
                } else if (t->frameUntil && data==L"frame:"+std::to_wstring(t->frameUntil)) {
                    t->frameUntil = 0;
                } else if (data==L"paint" && t->navigation && t->loading && (!t->pageReady || t->awaitingPaint)) {
                    reveal(*t);
                } else if (data==L"translate" && !t->translation.id.empty() && !t->translation.started) {
                    translateBatch(*t,L"window['"+t->translation.id+L"']?.next()");
                } else if (data == L"activity") {
                    if (prefs.eco) scheduleEco(*t);
                } else if (!t->pdf.empty() && data.starts_with(L"pdfSave:blob:https://pdf.brume.invalid/")) {
                    t->pdfSaveUrl = data.substr(8);
                } else if (!t->pdf.empty() && data==L"pdfSaveError") {
                    notify(L"Impossible d’enregistrer ce PDF. Tes modifications restent dans l’onglet.");
                } else if (data == L"edited") {
                    t->edited = true;
                    if (!t->pdf.empty()) {
                        t->pdfSaveUrl.clear();
                        ++t->pdfRevision;
                    }
                    scheduleEco(*t);
                    redraw();
                } else if (data.starts_with(L"scroll:") && data.size() <= 15 && !t->restoreScroll &&
                           data.find_first_not_of(L"0123456789",7) == std::wstring::npos) {
                    t->scrollY = int(std::wcstol(raw+7,nullptr,10));
                    scheduleEco(*t);
                }
            }
        }));
    if (auto v8 = QUERY(web, ICoreWebView2_8)) {
        tab.listen(v8.Get(),&ICoreWebView2_8::add_IsDocumentPlayingAudioChanged,&ICoreWebView2_8::remove_IsDocumentPlayingAudioChanged,
            HANDLER(ICoreWebView2IsDocumentPlayingAudioChangedEventHandler,
            [this, activeView](auto*, auto*) {
                auto* t = activeView();
                if (!t) return;
                if (auto audio = QUERY(t->web.Get(), ICoreWebView2_8)) {
                    BOOL playing = false;
                    audio->get_IsDocumentPlayingAudio(&playing);
                    t->audio = playing;
                    t->web->PostWebMessageAsString(playing ? L"brume:media:audible" : L"brume:media:silent");
                    scheduleEco(*t);
                    if (playing && t->sleeping) resume(*t);
                    redraw();
                }
            }));
    }
    if (auto v4 = QUERY(web, ICoreWebView2_4)) {
        tab.listen(v4.Get(),&ICoreWebView2_4::add_DownloadStarting,&ICoreWebView2_4::remove_DownloadStarting,
            HANDLER(ICoreWebView2DownloadStartingEventHandler,
            [this, activeView](auto*, auto* args) {
                auto* t = activeView();
                if (!t) return;
                startDownload(*t,t->controller.Get(),args);
            }));
    }
    if (auto v9 = QUERY(web, ICoreWebView2_9)) {
        tab.listen(v9.Get(),&ICoreWebView2_9::add_IsDefaultDownloadDialogOpenChanged,
            &ICoreWebView2_9::remove_IsDefaultDownloadDialogOpenChanged,
            HANDLER(ICoreWebView2IsDefaultDownloadDialogOpenChangedEventHandler,
            [this,activeView](auto* sender,auto*) {
                auto* t = activeView();
                auto dialog = QUERY(sender,ICoreWebView2_9);
                BOOL open = FALSE;
                if (!t || !dialog || FAILED(dialog->get_IsDefaultDownloadDialogOpen(&open)) || !open) return;
                // Handled transfers lose their security prompts. Only dismiss the initial popup.
                if (t->hideDownloadDialog) {
                    t->hideDownloadDialog = false;
                    dialog->CloseDefaultDownloadDialog();
                } else if (t==&current()) downloadsChanged(true);
            }));
    }
    if (auto v15 = QUERY(web, ICoreWebView2_15)) {
        tab.listen(v15.Get(),&ICoreWebView2_15::add_FaviconChanged,&ICoreWebView2_15::remove_FaviconChanged,
            HANDLER(ICoreWebView2FaviconChangedEventHandler,
            [this, activeView](auto*, auto*) {
                auto* t = activeView();
                if (!t) return;
                auto source = QUERY(t->web.Get(), ICoreWebView2_15);
                if (!source) return;
                source->GetFavicon(COREWEBVIEW2_FAVICON_IMAGE_FORMAT_PNG,
                    HANDLER(ICoreWebView2GetFaviconCompletedHandler,
                    [this, activeView, url = t->page.url](HRESULT result, IStream* stream) {
                        auto* tab = activeView();
                        if (!tab || FAILED(result) || !stream || url != tab->page.url) return;
                        Gdiplus::Bitmap image(stream);
                        auto icon = thumbnail(image);
                        if (!icon) return;
                        tab->icon = icon;
                        if (pinIndex(url)>=0 || onBar(url)) rememberIcon(url,icon);
                        redraw();
                    }));
            }));
    }
    if (!moved && !tab.pdf.empty()) navigate(S_OK,nullptr);
}

}
