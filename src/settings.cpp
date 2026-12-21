#include "window.h"
#include "defaults.h"
#include "catalog.h"
#include "callback.h"
#include <algorithm>
#include <cmath>

namespace brume {
using enum Action;
using Gdiplus::RectF;

namespace {
bool matches(const pref::Item& item,const std::wstring& query) {
    std::wstring full = std::wstring(item.label)+L" "+item.hint+L" "+pref::groups[item.group].name;
    if (item.choices) full += L" "+std::wstring(item.choices);
    return FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,FIND_FROMSTART|NORM_IGNORECASE|NORM_IGNORENONSPACE,
                           full.c_str(),-1,query.c_str(),-1,nullptr,nullptr,nullptr,0)>=0;
}

float progress(ULONGLONG start,int duration) {
    float t = std::min(1.f,float(GetTickCount64()-start)/duration);
    return 1-(1-t)*(1-t)*(1-t);
}
}

void Window::showSection(pref::Section category) {
    if (category<0 || category>=pref::sections) return;
    pane.category = category;
    hub.selectedId.clear();
    showHub(category==pref::extensions ? addons : settings);
}

void Window::settingsControls() {
    auto add = [this](Target t,RectF box,std::wstring tip = {}) {
        controls.push_back({t,box,std::move(tip)});
    };
    float left = pane.left = std::clamp(std::round(width*.22f),208.f,266.f);
    float margin = width<980 ? 19.f : 34.f;
    float w = std::min(width-left-2*margin,panel==addons ? 1200.f : 920.f);
    float x = std::round(left+(width-left-w)/2);
    float y = height<610 ? 48.f : 70.f;
    pane.view = {x,y,w,height-y-(height<610 ? 10.f : 26.f)};
    add({leaveHub},{14,8,34,32},L"Retour à la navigation   Échap");
    add({minimize},{width-138,0,46,38},L"Réduire");
    add({maximize},{width-92,0,46,38},IsZoomed(window) ? L"Restaurer" : L"Agrandir");
    add({exit},{width-46,0,46,38},L"Fermer Brume");
    float fieldY = height<610 ? 49.f : 69.f;
    hub.search = {14,fieldY,left-28,36};
    add({filter},hub.search,L"Rechercher   Ctrl+F");
    if (!hub.query.empty() && editing!=filter)
        add({clearFilter},{left-46,fieldY+3,28,30},L"Effacer la recherche");
    float top = fieldY + (height<610 ? 47.f : 60.f);
    float step = std::clamp(std::floor((height-top-12)/float(pref::sections)),29.f,44.f);
    for (int i=0; i<pref::sections; ++i)
        add({section,i},{12,top+i*step,left-24,step-3},pref::groups[i].name);

    if (panel==addons) return storeControls();
    bool grid = pane.category==pref::search && hub.query.empty();
    std::vector<pref::Key> keys;
    for (const auto& item : pref::items)
        if (hub.query.empty() ? item.group==pane.category && (item.key!=pref::treeDepth || options[pref::treeTabs]) :
            matches(item,hub.query))
            keys.push_back(item.key);
    float listY = y + (height<610 ? 70.f : 94.f);
    pane.list = {x,listY,w,pane.view.GetBottom()-listY};
    float stepY = height<610 ? 65.f : 79.f;
    float row = grid ? std::min(94.f,std::floor(pane.list.Height/4)) : stepY;
    float total = (grid ? 4 : int(keys.size()))*row;
    pane.maxScroll = std::max(0.f,total-pane.list.Height);
    pane.scroll = std::clamp(pane.scroll,0.f,pane.maxScroll);
    pane.goal = std::clamp(pane.goal,0.f,pane.maxScroll);
    float start = listY-std::round(pane.scroll);
    if (grid) {
        float col = (w-14)/2;
        for (int i=0; i<8; ++i)
            add({chooseEngine,i},{x+(i%2)*(col+14),start+(i/2)*row,col,row-10},pref::choice(pref::engines,i));
    } else {
        for (int i=0; i<int(keys.size()); ++i) {
            RectF box{x,start+i*row,w,row-8};
            if (box.IntersectsWith(pane.list)) add({preference,keys[i]},box,pref::info(keys[i]).hint);
        }
    }
    if (pane.maxScroll>0) {
        float mid = pane.list.Y+pane.list.Height/2;
        if (pane.scroll>0) add({pageUp},{width-16,pane.list.Y,16,mid-pane.list.Y},L"Remonter");
        if (pane.scroll<pane.maxScroll) add({pageDown},{width-16,mid,16,pane.list.GetBottom()-mid},L"Descendre");
    }
}

void Window::scrollSettings(float delta) {
    if (editing==homeField) hideField();
    pane.goal = std::clamp(pane.goal+delta,0.f,pane.maxScroll);
    if (pane.scroll==pane.goal) return;
    pane.keyboard = {};
    if (animations && SetTimer(window,settingsTimer,15,nullptr)) {
        pane.from = pane.scroll;
        pane.slide = GetTickCount64();
    } else {
        pane.scroll = pane.goal;
        redraw(true);
    }
}

void Window::animateSettings() {
    if (pane.slide) {
        float t = animations ? progress(pane.slide,160) : 1;
        pane.scroll = std::lerp(pane.from,pane.goal,t);
        if (t>=1) pane.slide = 0;
    }
    if (!animations || progress(pane.transition,190)>=1) pane.transition = 0;
    if (!animations || progress(pane.flip,140)>=1) pane.flip = 0;
    if (!pane.transition && !pane.slide && !pane.flip) KillTimer(window,settingsTimer);
    if (inSettings()) redraw(true);
}

bool Window::settingsKey(UINT key, bool shift) {
    if (key==VK_TAB) {
        std::vector<Target> order;
        for (auto& c : controls)
            if (c.target.action!=exit && c.target.action!=minimize && c.target.action!=maximize &&
                c.target.action!=filter && c.target.action!=clearFilter) order.push_back(c.target);
        if (order.empty()) return false;
        int n = int(order.size());
        auto it = std::find(order.begin(),order.end(),pane.keyboard);
        if (it==order.end()) {
            it = std::find_if(order.begin(),order.end(),[](Target t) {
                return t.action!=section && t.action!=leaveHub;
            });
            pane.keyboard = it==order.end() ? order[0] : *it;
        } else pane.keyboard = order[(int(it-order.begin())+n+(shift ? -1 : 1))%n];
        redraw();
        return true;
    }
    if ((key==VK_RETURN || key==VK_SPACE) && pane.keyboard.action!=none) {
        auto target = pane.keyboard;
        if (control(target)) command(target);
        return true;
    }
    if (key==VK_PRIOR || key==VK_NEXT || key==VK_UP || key==VK_DOWN) {
        int dir = (key==VK_PRIOR || key==VK_UP) ? -1 : 1;
        if (panel==addons) {
            Target action{dir>0 ? pageDown : pageUp};
            if (control(action)) hubAction(action);
        } else scrollSettings(dir*((key==VK_UP || key==VK_DOWN) ? 76.f : pane.list.Height-60.f));
        return true;
    }
    return false;
}

int Window::settingValue(pref::Key key) const {
    switch (key) {
    case pref::glass: return int(prefs.backdrop);
    case pref::density: return prefs.density;
    case pref::compact: return prefs.compact;
    case pref::bookmarks: return prefs.bookmarkBar;
    case pref::landscape: return prefs.landscape;
    case pref::eco: return prefs.eco;
    case pref::limit: return prefs.limit-1;
    case pref::showRam: return prefs.showMemory;
    default: return options[key];
    }
}

void Window::setPreference(pref::Key key, int value) {
    if (key<0 || key>=pref::count || value<0) return;
    const auto& item = pref::info(key);
    if (item.toggle() ? value>1 : item.choices && pref::choice(item.choices,value).empty()) return;
    if (item.toggle() && animations) {
        pane.toggled = key;
        pane.flip = GetTickCount64();
        SetTimer(window,settingsTimer,15,nullptr);
    }
    switch (key) {
    case pref::glass: prefs.backdrop = Backdrop(value); break;
    case pref::density: prefs.density = value; break;
    case pref::bookmarks: prefs.bookmarkBar = value; break;
    case pref::compact: prefs.compact = value; break;
    case pref::landscape: prefs.landscape = value; break;
    case pref::eco: setEco(value); break;
    case pref::limit: prefs.limit = value+1; maintain(); break;
    case pref::showRam: prefs.showMemory = value; break;
    case pref::systemFolder: options.destination.clear(); break;
    case pref::reset:
        options = {};
        prefs.backdrop = Backdrop::frosted;
        prefs.landscape = prefs.compact = prefs.showMemory = false;
        prefs.bookmarkBar = true;
        prefs.limit = prefs.density = 1;
        setEco(true);
        break;
    default: options[key] = value;
    }
    if (key==pref::motion || key==pref::glass || key==pref::reset) updateBackdrop();
    if (key==pref::bookmarks || key==pref::reset) readBookmarks();
    if (key==pref::showRam || key==pref::reset) refreshMemory();
    if (key==pref::density || key==pref::compact || key==pref::bookmarks || key==pref::hideSidebar ||
        key==pref::showImport || key==pref::treeTabs || key==pref::reset) layout();
    saveOptions(key);
    if (key==pref::language) notify(L"Nouvelle langue au prochain démarrage");
    else if (key==pref::javascript || key==pref::dialogs) notify(L"Recharge les pages ouvertes pour appliquer le changement");
    else if (key==pref::reset) notify(L"Paramètres réinitialisés");
}

void Window::openHomePage() {
    if (panel!=none) showHub(none);
    if (options.homepage.empty()) command({add});
    else if (current().page.url.empty()) visit(options.homepage);
    else open({options.homepage,{}});
}

void Window::sitePermissions() {
    auto view = QUERY(current().web.Get(),ICoreWebView2_13);
    ComPtr<ICoreWebView2Profile> profile;
    if (!view || FAILED(view->get_Profile(&profile))) return notify(L"Le moteur web démarre. Réessaie dans un instant.");
    auto p = QUERY(profile.Get(),ICoreWebView2Profile4);
    if (!p) return notify(L"Autorisations indisponibles");
    auto hr = p->GetNonDefaultPermissionSettings(HANDLER(ICoreWebView2GetNonDefaultPermissionSettingsCompletedHandler,
        [this,p,life=std::weak_ptr(lifetime),generation=hub.generation](HRESULT status,auto* list) {
            if (life.expired() || generation!=hub.generation) return;
            UINT32 count = 0;
            if (FAILED(status) || !list || FAILED(list->get_Count(&count))) return notify(L"Lecture des autorisations impossible");
            struct Permission {
                COREWEBVIEW2_PERMISSION_KIND kind;
                std::wstring origin, label;
                bool allowed;
            };
            std::vector<Permission> entries;
            for (UINT32 i=0; i<count; ++i) {
                ComPtr<ICoreWebView2PermissionSetting> value;
                LPWSTR raw = nullptr;
                COREWEBVIEW2_PERMISSION_KIND kind{};
                COREWEBVIEW2_PERMISSION_STATE state{};
                if (FAILED(list->GetValueAtIndex(i,&value)) || FAILED(value->get_PermissionKind(&kind)) ||
                    FAILED(value->get_PermissionState(&state)) || FAILED(value->get_PermissionOrigin(&raw)) || !raw) continue;
                std::wstring origin(raw);
                CoTaskMemFree(raw);
                if (!isWebUrl(origin)) continue;
                if (origin.ends_with(L'/')) origin.pop_back();
                int n = int(kind)-int(COREWEBVIEW2_PERMISSION_KIND_MICROPHONE);
                auto name = n>=0 && n<int(std::size(pref::permissionKeys)) ? pref::info(pref::permissionKeys[n]).label : L"Autre";
                auto label = origin+L"   ·   "+name+(state==COREWEBVIEW2_PERMISSION_STATE_ALLOW ? L"   ·   Autorisé" : L"   ·   Bloqué");
                entries.push_back({kind,origin,std::move(label),state==COREWEBVIEW2_PERMISSION_STATE_ALLOW});
            }
            if (entries.empty()) return notify(L"Aucune autorisation enregistrée pour les sites");
            queue([this,p,life,generation,entries=std::move(entries)] {
                if (life.expired() || generation!=hub.generation) return;
                auto menu = CreatePopupMenu();
                for (int i=0; i<int(entries.size()); ++i) AppendMenu(menu,MF_STRING,i+1,entries[i].label.c_str());
                POINT pt{};
                GetCursorPos(&pt);
                auto pick = showMenu(menu,pt);
                if (!pick || pick>entries.size() || life.expired()) return;
                auto& item = entries[pick-1];
                bool mic = item.kind==COREWEBVIEW2_PERMISSION_KIND_MICROPHONE;
                auto state = COREWEBVIEW2_PERMISSION_STATE_DEFAULT;
                if (mic && item.allowed) {
                    auto actions = CreatePopupMenu();
                    AppendMenu(actions,MF_STRING,1,L"Changer de microphone…");
                    AppendMenu(actions,MF_STRING,2,L"Réinitialiser l’autorisation…");
                    GetCursorPos(&pt);
                    auto action = showMenu(actions,pt);
                    if (!action || life.expired()) return;
                    if (action==1) {
                        auto name = library.microphone(item.origin).value_or(L"");
                        int choice = chooseMicrophone(item.origin,name);
                        if (choice==IDOK) {
                            if (!library.setMicrophone(item.origin,name)) return notify(L"Modification impossible");
                            return notify(L"Microphone modifié · Recharge le site");
                        }
                        if (choice!=IDNO) return;
                        state = COREWEBVIEW2_PERMISSION_STATE_DENY;
                    }
                }
                if (state==COREWEBVIEW2_PERMISSION_STATE_DEFAULT) {
                    auto question = L"Réinitialiser cette décision ?\n\n"+item.label;
                    if (MessageBoxW(window,question.c_str(),L"Autorisations",MB_YESNO|MB_DEFBUTTON2)!=IDYES) return;
                }
                auto result = p->SetPermissionState(item.kind,item.origin.c_str(),state,
                    HANDLER(ICoreWebView2SetPermissionStateCompletedHandler,[this,life,mic,origin=item.origin](HRESULT hr) {
                        if (life.expired()) return;
                        if (SUCCEEDED(hr) && mic) library.setMicrophone(origin,std::nullopt);
                        notify(SUCCEEDED(hr) ? L"Décision modifiée · Recharge le site" : L"Modification impossible");
                    }));
                if (FAILED(result)) notify(L"Modification impossible");
            });
        }));
    if (FAILED(hr)) notify(L"Autorisations indisponibles");
}

void Window::settingsAction(Target target) {
    auto [a,i,_] = target;
    if (a==section) {
        if (i==pane.category && (i==pref::extensions || i==pref::downloads) && hub.query.empty())
            return showHub(none);
        return showSection(pref::Section(i));
    }
    if (a==filter) return focusField(filter);
    if (a==clearFilter) {
        hideField();
        hub.query.clear();
        if (panel==settings && current().page.url.empty() && pane.category!=pref::privacy &&
            pane.category!=pref::passwords && pane.category!=pref::permissions) extensionHost(false);
        hub.offset = 0;
        pane.scroll = pane.goal = 0;
        pane.slide = 0;
        return redraw(true);
    }
    if (a==pageUp || a==pageDown) return scrollSettings((a==pageUp ? -1 : 1)*(pane.list.Height-54));
    if (a==chooseEngine) return setPreference(pref::engine,i);
    if (a!=preference || i<0 || i>=pref::count) return;
    auto key = pref::Key(i);
    auto& item = pref::info(key);
    if (item.toggle()) return setPreference(key,!settingValue(key));
    if (item.choices || key==pref::home) {
        auto c = control(target);
        if (!c) return;
        auto list = CreatePopupMenu();
        if (key==pref::home) {
            AppendMenu(list,MF_STRING,1,L"Nouvel onglet de Brume");
            if (!current().page.url.empty()) AppendMenu(list,MF_STRING,2,L"Utiliser la page actuelle");
            AppendMenu(list,MF_STRING,3,L"Saisir une adresse…");
        } else {
            for (int n=0;; ++n) {
                auto title = pref::choice(item.choices,n);
                if (title.empty()) break;
                AppendMenu(list,MF_STRING|(settingValue(key)==n ? MF_CHECKED : 0),n+1,title.c_str());
            }
        }
        auto r = pixels(c->box,scale);
        POINT pt{r.right-LONG(175*scale),r.bottom-5};
        ClientToScreen(window,&pt);
        int pick = int(showMenu(list,pt,target));
        if (pick<=0 || !ready) return;
        if (key==pref::home) {
            if (pick==3) {
                if (!hub.query.empty()) showSection(pref::general);
                pane.scroll = pane.goal = 0;
                pane.slide = 0;
                redraw(true);
                return focusField(homeField);
            }
            if (pick==2 && (current().opener || isSensitiveUrl(current().page.url)))
                return notify(L"Choisis une adresse sans code de connexion ni signature");
            options.homepage = pick==2 ? current().page.url : L"";
            return saveOptions();
        }
        return setPreference(key,pick-1);
    }
    switch (key) {
    case pref::defaultBrowser:
        if (!openBrowserSettings(window)) notify(L"Impossible d’ouvrir les applications par défaut de Windows");
        return;
    case pref::checkUpdate: return checkUpdates(true);
    case pref::openHome: return openHomePage();
    case pref::sitePermissions: return sitePermissions();
    case pref::importData: return showHub(importer);
    case pref::historyList: return showHub(history);
    case pref::bookmarksList: return showHub(favorites);
    case pref::discard: return command({release});
    case pref::folder: return chooseFolder();
    case pref::wallpaper: return chooseWallpaper(target);
    case pref::systemFolder: return setPreference(key,0);
    case pref::translation: case pref::spelling: case pref::vaults: {
        auto install = key==pref::translation ? installDeepL : key==pref::spelling ? installLanguage : installBitwarden;
        prepareStore();
        for (int j=0; j<int(hub.catalog.size()); ++j)
            if (products[j].install==install) hub.selectedId = hub.catalog[j].id;
        return showHub(addons);
    }
    default: break;
    }
    auto prompt = std::wstring(item.label)+L" ?\n\n"+item.hint;
    if (MessageBoxW(window,prompt.c_str(),L"Paramètres de Brume",MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)!=IDYES) return;
    switch (key) {
    case pref::reset: return setPreference(key,0);
    case pref::eraseHistory: return clearWebData(COREWEBVIEW2_BROWSING_DATA_KINDS_BROWSING_HISTORY);
    case pref::cache: return clearWebData(COREWEBVIEW2_BROWSING_DATA_KINDS_DISK_CACHE);
    case pref::cookies: return clearWebData(COREWEBVIEW2_BROWSING_DATA_KINDS_COOKIES);
    case pref::siteData: return clearWebData(COREWEBVIEW2_BROWSING_DATA_KINDS_ALL_SITE);
    case pref::clearAutofill: return clearWebData(COREWEBVIEW2_BROWSING_DATA_KINDS_GENERAL_AUTOFILL);
    case pref::clearPasswords: return clearWebData(COREWEBVIEW2_BROWSING_DATA_KINDS_PASSWORD_AUTOSAVE);
    case pref::clearDownloads:
        if (!library.clearDownloads()) return notify(L"Impossible d’effacer les téléchargements");
        std::erase_if(transfers,[](auto& item) { return !item->operation; });
        return notify(L"Liste des téléchargements effacée");
    default: break;
    }
}
}
