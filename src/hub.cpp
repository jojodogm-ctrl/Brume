#include "window.h"
#include "defaults.h"
#include "catalog.h"
#include <shobjidl.h>
#include <bcrypt.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <unordered_set>

namespace brume {
using enum Action;
using Gdiplus::RectF;
namespace {
std::filesystem::path choose(HWND owner, bool directory, const wchar_t* name, const COMDLG_FILTERSPEC* filter = nullptr) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dialog)))) return {};
    DWORD options{};
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_DONTADDTORECENT |
                       (directory ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
    if (!directory) {
        COMDLG_FILTERSPEC types[] = {{L"Favoris ou export Arc",L"*.htm;*.html;*.md"},
                                     {L"Fichiers de navigateur",L"*.*"}};
        if (filter) dialog->SetFileTypes(1,filter);
        else dialog->SetFileTypes(2,types);
    }
    dialog->SetTitle(name);
    if (FAILED(dialog->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(&item))) return {};
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))) return {};
    std::filesystem::path result(path);
    CoTaskMemFree(path);
    return result;
}

std::wstring unpackedId(const std::filesystem::path& path) {
    if (path.empty()) return {};
    auto input = path.wstring();
    BYTE digest[32]{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<BYTE*>(input.data()),
                   ULONG(input.size()*sizeof(wchar_t)),digest,sizeof(digest))) return {};
    std::wstring id;
    for (int i=0; i<16; ++i) {
        id += wchar_t(L'a'+(digest[i]>>4));
        id += wchar_t(L'a'+(digest[i]&15));
    }
    return id;
}

template<class T>
bool finished(std::future<T>& f) {
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}
}

std::filesystem::path Window::extensionsDirectory() const {
    wchar_t file[32768];
    auto size = GetModuleFileName(nullptr,file,std::size(file));
    if (!size || size>=std::size(file)) return {};
    return std::filesystem::path(file).parent_path() / "Extensions";
}

std::filesystem::path Window::bundledExtension(Action action) const {
    auto root = extensionsDirectory();
    if (root.empty()) return {};
    for (auto& product : products)
        if (product.install==action) return root / product.folder;
    return {};
}

void Window::prepareStore() {
    if (!hub.catalog.empty()) return;
    for (auto& product : products) {
        auto folder = bundledExtension(product.install);
        auto& listing = hub.catalog.emplace_back();
        listing.id = product.id ? product.id : unpackedId(folder);
        auto path = extensionIcon(folder);
        if (!path.empty()) {
            Gdiplus::Bitmap image(path.c_str());
            listing.icon = thumbnail(image);
        }
    }
}

bool Window::vaultAvailable() const {
    return !hub.vaultId.empty() && std::any_of(shortcuts.begin(),shortcuts.end(),[&](const Shortcut& item) {
        return item.id==hub.vaultId;
    });
}

bool Window::onBar(const std::wstring& url) const {
    return std::any_of(links.begin(),links.end(),[&](auto& link) { return link.page.url==url; });
}

void Window::readBookmarks() {
    links.clear();
    folders.clear();
    if (!prefs.bookmarkBar) return;
    const std::wstring root;
    auto items = library.search(true,L"",0,32,true,&root);
    auto names = library.folders();
    if (items.empty() && names.empty()) return;
    HDC dc = GetDC(window);
    auto font = CreateFont(-12,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,0,0,L"Segoe UI");
    auto old = SelectObject(dc,font);
    auto measure = [dc](const std::wstring& label) {
        SIZE size{};
        GetTextExtentPoint32(dc,label.data(),int(label.size()),&size);
        return std::clamp(float(size.cx)+34,52.f,158.f);
    };
    for (auto& name : names) {
        float width = measure(name)+13;
        folders.push_back({std::move(name),width});
    }
    for (auto& entry : items) {
        auto& page = entry.page;
        auto label = page.title.empty() ? hostName(page.url) : page.title;
        float width = measure(label);
        links.push_back({std::move(page),std::move(label),width});
    }
    SelectObject(dc,old);
    DeleteObject(font);
    ReleaseDC(window,dc);
}

void Window::indexModule(const std::wstring& id, const std::filesystem::path& path) {
    auto pages = extensionPages(path);
    library.savePanelPages(id,pages);
    auto file = extensionIcon(path);
    if (file.empty()) return;
    Gdiplus::Bitmap image(file.c_str());
    if (auto icon = thumbnail(image)) rememberIcon(id,icon);
}

bool Window::confirmInstall(const std::wstring& question) {
    return MessageBoxW(window,question.c_str(),L"Extensions",MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2)==IDYES;
}

void Window::installModule(const std::filesystem::path& path) {
    installExtension(current().web.Get(),path,whenChanged(true),
        [this,life=std::weak_ptr(lifetime),path](const std::wstring& id) {
            if (life.expired()) return;
            indexModule(id,path);
            if (id==securePassId()) markSecurePassUpdated();
        });
}

void Window::openExtension(int index, bool settings) {
    if (index<0 || index>=int(shortcuts.size())) return;
    auto item = shortcuts[index];
    if (!settings && flyout && flyout->id==item.id) return closeExtension();
    prepareStore();
    for (int j=0; j<int(hub.catalog.size()); ++j) {
        if (hub.catalog[j].id!=item.id) continue;
        auto action = products[j].install;
        if (!settings && (action==installCapture || action==installPip)) {
            if (panel!=none) showHub(none);
            return runPageTool(action);
        }
        if (!settings && action==installSingle) {
            if (panel!=none) showHub(none);
            if (current().page.url.empty()) return notify(L"Ouvre la page à enregistrer");
            return showExtension(item,L"brume-save.html",false);
        }
        if (!settings && action==installLanguage) {
            if (panel!=none) showHub(none);
            return showExtension(item,L"brume-intro.html",false);
        }
        break;
    }
    auto pages = library.panelPages(item.id);
    if (pages.popup.empty() && (pages.options.empty() || pages.options==L"dashboard.html")) {
        for (auto& product : products) {
            auto path = bundledExtension(product.install);
            if ((product.id ? product.id : unpackedId(path))!=item.id) continue;
            indexModule(item.id,path);
            pages = library.panelPages(item.id);
            break;
        }
    }
    if (pages.popup.empty() || (current().page.url.empty() && pages.options==L"dashboard.html"))
        settings = true;
    const auto& path = settings ? pages.options : pages.popup;
    if (path.empty()) {
        hub.selectedId = item.id;
        showHub(addons);
        hub.notice = L"Aucun panneau déclaré. Réinstalle l’extension si elle date d’une ancienne version.";
        return;
    }
    if (panel!=none) showHub(none);
    showExtension(item,path,settings);
}

std::wstring Window::volumeId() const {
    return unpackedId(bundledExtension(installVolume));
}

std::wstring Window::securePassId() const {
    return unpackedId(bundledExtension(installSecurePass));
}

bool Window::securePassUpdated() const {
    std::wstring id;
    std::wifstream(profileDirectory()/"securepass-window-v1") >> id;
    return !id.empty() && id==securePassId();
}

void Window::markSecurePassUpdated() const {
    std::wofstream(profileDirectory()/"securepass-window-v1") << securePassId();
}

bool Window::hasPinnedExtensions() const {
    return std::any_of(shortcuts.begin(),shortcuts.end(),[&](const auto& item) {
        return !hiddenExtensions.contains(item.id);
    });
}

void Window::toggleExtensionIcon(int index) {
    if (index!=ToolbarMenu::toggleAll && (index<0 || index>=int(shortcuts.size()))) return;
    std::wstring id = index<0 ? L"" : shortcuts[index].id;
    bool hide = id.empty() ? hasPinnedExtensions() : !hiddenExtensions.contains(id);
    if (!library.setExtensionHidden(id,hide)) return notify(L"Impossible d’enregistrer ce choix");
    hiddenExtensions = library.hiddenExtensions();
    redraw();
    if (toolbarMenu.hwnd) InvalidateRect(toolbarMenu.hwnd,nullptr,FALSE);
}

void Window::updateShortcuts(const std::vector<Extension>& items) {
    std::vector<Shortcut> active;
    for (auto& item : items) {
        if (item.enabled) active.push_back({item.id,item.name.substr(0,128)});
    }
    auto volume = volumeId();
    if (std::none_of(active.begin(),active.end(),[&](auto& item) { return item.id==volume; }))
        for (auto& tab : tabs) tab->volume = 100;
    if (active==shortcuts) return;
    if (toolbarMenu.extensions) closeToolbarMenu();
    shortcuts = std::move(active);
    library.saveShortcuts(shortcuts);
    redraw();
}

void Window::checkExtensions(ICoreWebView2* web) {
    UINT32 pid = 0;
    if (FAILED(web->get_BrowserProcessId(&pid)) || !pid || pid==extensionProcess) return;
    extensionProcess = pid;
    if (panel==addons) {
        if (!hub.firstLoad) listExtensions(web,whenChanged(false));
        return;
    }
    listExtensions(web,[this,life=std::weak_ptr(lifetime),pid](HRESULT hr,std::vector<Extension> items) {
        if (life.expired() || pid!=extensionProcess || panel==addons) return;
        if (SUCCEEDED(hr)) updateShortcuts(items);
        else extensionProcess = 0;
    });
}

void Window::showHub(Action nextPanel) {
    if ((nextPanel==settings || nextPanel==addons) && !current().pdf.empty()) {
        open();
        if (!current().pdf.empty()) return;
    }
    closeExtension();
    closeToolbarMenu();
    hideField();
    if (full) setFull(false);
    if (inSettings()) {
        KillTimer(window,settingsTimer);
        if (nextPanel!=addons && nextPanel!=settings) extensionHost(false);
    }
    ++hub.generation;
    panel = nextPanel;
    if (inSettings()) {
        if (panel==addons) pane.category = pref::extensions;
        pane.scroll = pane.goal = 0;
        pane.slide = pane.flip = 0;
        pane.keyboard = {};
        pane.transition = animations ? GetTickCount64() : 0;
        if (animations) SetTimer(window,settingsTimer,15,nullptr);
        if (panel==settings) extensionHost(pane.category==pref::privacy || pane.category==pref::passwords ||
                                          pane.category==pref::permissions);
    }
    if (panel!=addons) hub.selectedId.clear();
    hub.offset = 0;
    hub.query.clear();
    hub.entries.clear();
    hub.extensions.clear();
    hub.loading = hub.firstLoad = hub.connections = false;
    hub.revealAt = 0;
    hub.waitAt = panel==importer && (hub.writing.valid() || hub.reading.valid()) ? GetTickCount64() : 0;
    hub.vaultId.clear();
    hub.notice.clear();
    if (panel != importer && !hub.writing.valid()) {
        hub.origin.clear();
        hub.data = {};
        hub.sources.clear();
    }
    if (panel == favorites || panel == history) {
        fetchEntries();
    } else if (panel == importer && !hub.reading.valid() && !hub.writing.valid()) {
        showSources();
    } else if (panel == addons) {
        prepareStore();
        hub.installedOnly = !hub.selectedId.empty();
        hub.firstLoad = true;
        hub.waitAt = GetTickCount64();
        extensionHost(true);
        SetTimer(window,hubTimer,100,nullptr);
    }
    coverPage(panel!=none);
    if (panel == none) {
        focusPage();
    } else SetFocus(window);
    setHot({});
    redraw(true);
}

void Window::showSources() {
    hub.origin.clear();
    hub.data = {};
    hub.offset = 0;
    hub.sources = findSources();
}

void Window::historyCleared() {
    closeSuggestions();
    if (panel==history) {
        fetchEntries();
        redraw(true);
    }
}

void Window::fetchEntries() {
    hub.entries = library.search(panel==favorites,hub.query,hub.offset,24);
    if (hub.entries.empty() && hub.offset > 0) {
        hub.offset = std::max(0,hub.offset-hub.rows);
        hub.entries = library.search(panel==favorites,hub.query,hub.offset,24);
    }
}

void Window::preview(Source source) {
    if (hub.reading.valid() || hub.writing.valid()) return;
    hub.origin = source.name;
    hub.notice.clear();
    hub.offset = 0;
    hub.data = {};
    hub.reading = std::async(std::launch::async,[source=std::move(source)] {
        return readSource(source);
    });
    hub.waitAt = GetTickCount64();
    SetTimer(window,hubTimer,80,nullptr);
    redraw(true);
}

void Window::importSelected() {
    if (hub.writing.valid() || hub.reading.valid()) return;
    if (!hub.include[0] && !hub.include[1] && !hub.include[2]) return;
    auto tabsToOpen = std::move(hub.data.tabs);
    hub.writing = std::async(std::launch::async,[db=library, data=std::move(hub.data),
                             bookmarks=hub.include[0], visits=hub.include[1]] {
        return db.merge(data,bookmarks,visits);
    });
    hub.data.tabs = std::move(tabsToOpen);
    hub.waitAt = GetTickCount64();
    SetTimer(window,hubTimer,80,nullptr);
    redraw(true);
}

ExtensionResult Window::whenChanged(bool modified) {
    hub.loading = true;
    hub.notice.clear();
    redraw(true);
    return [this,life=std::weak_ptr(lifetime),generation=hub.generation,modified,pid=extensionProcess]
           (HRESULT hr, std::vector<Extension> items) {
        if (life.expired() || pid!=extensionProcess) return;
        if (SUCCEEDED(hr) && (modified || generation==hub.generation)) updateShortcuts(items);
        if (generation!=hub.generation) return;
        hub.loading = false;
        if (SUCCEEDED(hr)) {
            if (modified && animations) {
                for (int i=0; i<int(items.size()); ++i) {
                    auto old = std::find_if(hub.extensions.begin(),hub.extensions.end(),
                        [&](auto& ext) { return ext.id==items[i].id; });
                    if (old!=hub.extensions.end() && old->enabled!=items[i].enabled) {
                        pane.toggled = i;
                        pane.flip = GetTickCount64();
                        SetTimer(window,settingsTimer,15,nullptr);
                    }
                }
            }
            hub.extensions = std::move(items);
            if (modified) {
                hub.selectedId.clear();
                hub.notice = L"Extensions actualisées. Recharge les pages déjà ouvertes.";
            }
            if (!hub.selectedId.empty()) {
                auto found = std::find_if(hub.extensions.begin(),hub.extensions.end(),
                    [&](auto& ext) { return ext.id==hub.selectedId; });
                if (found!=hub.extensions.end()) hub.offset = int(found-hub.extensions.begin());
                else {
                    hub.installedOnly = false;
                    for (int i=0; i<int(hub.catalog.size()); ++i)
                        if (hub.catalog[i].id==hub.selectedId) hub.offset = i;
                }
            }
        } else {
            hub.notice = L"Échec de l’opération. Vérifie le dossier et la compatibilité avec WebView2.";
        }
        redraw(true);
    };
}

void Window::pollHub() {
    if (panel == addons && hub.firstLoad) {
        if (current().failed) {
            hub.firstLoad = false;
            hub.notice = L"WebView2 indisponible.";
        } else if (current().web && !current().creating) {
            hub.firstLoad = false;
            listExtensions(current().web.Get(),whenChanged(false));
        }
    }
    try {
        if (finished(hub.reading)) {
            auto result = hub.reading.get();
            if (panel == importer && hub.origin.empty()) showSources();
            else if (panel == importer) {
                hub.data = std::move(result);
                hub.include[0] = !hub.data.bookmarks.empty();
                hub.include[1] = !hub.data.history.empty();
                hub.include[2] = !hub.data.tabs.empty();
                if (!hub.data.warnings.empty()) hub.notice = hub.data.warnings.front();
                else if (!hub.include[0] && !hub.include[1] && !hub.include[2])
                    hub.notice = L"Aucune donnée compatible trouvée dans cette source.";
            }
        }
        if (finished(hub.writing)) {
            auto added = hub.writing.get();
            if (added.ok && added.bookmarks) readBookmarks();
            int opened = 0, skipped = 0;
            if (added.ok && hub.include[2]) {
                std::unordered_set<std::wstring> urls;
                for (auto& t : tabs) urls.insert(t->page.url);
                for (auto& page : hub.data.tabs) {
                    if (!isWebUrl(page.url) || !urls.insert(page.url).second) continue;
                    if (int(tabs.size()) >= maxPages) { ++skipped; continue; }
                    auto t = std::make_unique<Tab>();
                    t->page = std::move(page);
                    tabs.push_back(std::move(t));
                    ++opened;
                }
                save();
            }
            hub.data = {};
            std::wstring summary = added.ok ?
                std::to_wstring(added.bookmarks) + L" favoris · " + std::to_wstring(added.history) +
                L" pages d’historique · " + std::to_wstring(opened) + L" onglets" :
                L"Échec de l’import. Vérifie l’espace disponible.";
            if (skipped) summary += L" · " + std::to_wstring(skipped) + L" hors limite";
            if (panel==importer) {
                hub.origin.clear();
                hub.notice = summary;
            } else {
                if (panel==favorites || panel==history) fetchEntries();
                notify(summary);
            }
        }
    } catch (const std::exception&) {
        hub.data = {};
        hub.notice = L"Lecture ou enregistrement impossible.";
    }
    if (!hub.firstLoad && !hub.reading.valid() && !hub.writing.valid()) {
        KillTimer(window,hubTimer);
        redraw(true);
    }
}

void Window::editFavorite(Action action, const Page& page) {
    if (action==eraseEntry) {
        if (!library.erase(true,page.url)) return notify(L"Suppression impossible");
        if (pinIndex(page.url)<0) rememberIcon(page.url,{});
        notify(L"Favori supprimé");
    } else if (action==saveEntry) {
        togglePin(page);
    } else if (action==hideBookmark || action==showBookmark) {
        bool hidden = action==hideBookmark;
        if (!library.setBarHidden(page.url,hidden)) return notify(L"Modification impossible");
        notify(hidden ? L"Retiré de la barre · Conservé dans les favoris" : L"Favori réaffiché dans la barre");
    }
    refreshBookmarks();
}

void Window::refreshBookmarks() {
    setHot({});
    readBookmarks();
    if (panel==favorites) fetchEntries();
    redraw();
}

void Window::hubAction(Target target) {
    auto [a,i,_] = target;
    if (a==manageExtension || a==extensionSettings) {
        if (i<0 || i>=int(shortcuts.size())) return;
        if (a==extensionSettings) return openExtension(i,true);
        hub.selectedId = shortcuts[i].id;
        return showHub(addons);
    }
    if (a==addons) hub.selectedId.clear();
    if (a == favorites || a == history || a == importer || a == addons) return showHub(panel==a ? none : a);
    if (a == leaveHub) return showHub(none);
    if (a == pageUp || a == pageDown) {
        hub.offset = std::max(0,hub.offset+(a==pageDown ? hub.rows : -hub.rows));
        if (panel==addons && animations) {
            pane.transition = GetTickCount64();
            SetTimer(window,settingsTimer,15,nullptr);
        }
        if (panel == favorites || panel == history) fetchEntries();
    } else if (panel == favorites || panel == history) {
        if (a == filter) return focusField(filter);
        if (a == clearHistory && panel == history) {
            if (MessageBoxW(window,L"Effacer la liste des pages visitées dans Brume, y compris les pages importées ?",
                            L"Historique",MB_YESNO | MB_DEFBUTTON2) == IDYES) {
                hub.offset = 0;
                if (!eraseVisits()) notify(L"Impossible d’effacer l’historique");
            }
        } else if (i>=0 && i<int(hub.entries.size())) {
            auto entry = hub.entries[i].page;
            if (a==openEntry) {
                showHub(none);
                if (current().page.url.empty()) visit(entry.url);
                else open(entry);
                return;
            }
            if (a==saveEntry || (a==eraseEntry && panel==favorites)) return editFavorite(a,entry);
            if (a==eraseEntry) {
                if (!eraseVisits(entry.url)) notify(L"Impossible d’effacer cette visite");
            }
        }
    } else if (panel == importer) {
        if (hub.reading.valid() || hub.writing.valid()) return;
        if (a==accounts) {
            hub.connections = !hub.connections;
            if (hub.connections) hub.vaultId = unpackedId(bundledExtension(installBitwarden));
            setHot({});
            return redraw(true);
        }
        if (hub.connections) {
            if (a==vault) {
                if (!vaultAvailable()) {
                    hub.selectedId = hub.vaultId;
                    return showHub(addons);
                }
                auto path = extensionPages(bundledExtension(installBitwarden)).popup;
                if (path.empty()) return notify(L"Bitwarden indisponible · Vérifie son installation");
                return showExtension({hub.vaultId,L"Bitwarden"},path,true);
            }
            Page link;
            if (a==googleLogin) link = {L"https://accounts.google.com/",L"Connexion Google"};
            else if (a==youtube) link = {L"https://www.youtube.com/",L"YouTube"};
            else if (a==importGuide) link = {L"https://bitwarden.com/fr-fr/help/import-from-firefox/",L"Guide Bitwarden"};
            else return;
            showHub(none);
            for (int j=0;j<int(tabs.size());++j)
                if (tabs[j]->page.url==link.url) return select(j);
            if (current().page.url.empty()) return visit(link.url);
            return open(link);
        }
        if (a==pickSource && i>=0 && i<int(hub.sources.size())) return preview(hub.sources[i]);
        if (a==pickFolder || a==pickFile) {
            auto path = choose(window,a==pickFolder,a==pickFolder ? L"Choisir le dossier du profil" :
                               L"Choisir un fichier de favoris, un export Arc ou une base de navigation");
            if (a==pickFile && !_wcsicmp(path.extension().c_str(),L".csv")) return hubAction({accounts});
            if (a==pickFolder && !path.empty()) {
                auto profiles = findProfiles(path);
                if (profiles.size()==1) return preview(std::move(profiles.front()));
                if (!profiles.empty()) {
                    hub.sources = std::move(profiles);
                    hub.offset = 0;
                    hub.notice = L"Plusieurs profils trouvés. Choisis celui à importer.";
                    return redraw(true);
                }
            }
            if (!path.empty()) return preview({path.filename().wstring(),path});
        }
        if (a==category && i>=0 && i<3) {
            size_t sizes[]={hub.data.bookmarks.size(),hub.data.history.size(),hub.data.tabs.size()};
            if (sizes[i]) hub.include[i]=!hub.include[i];
        }
        if (a==importWarnings) {
            std::wstring details;
            for (auto& warning : hub.data.warnings) details += warning + L"\n\n";
            MessageBoxW(window,details.c_str(),L"Import partiel",MB_ICONINFORMATION);
        }
        if (a==commitImport) return importSelected();
        if (a==cancelImport) {
            hub.origin.clear();
            hub.data = {};
            hub.notice.clear();
        }
    } else if (panel == addons) {
        if (a==securePass) {
            showHub(none);
            return open({L"https://securepass.bitdefender.com/",L"Bitdefender SecurePass"});
        }
        if (a==explore || a==installed) {
            hideField();
            hub.query.clear();
            if (animations) {
                pane.transition = GetTickCount64();
                SetTimer(window,settingsTimer,15,nullptr);
            }
            hub.installedOnly = a==installed;
            hub.offset = 0;
            hub.selectedId.clear();
            hub.notice.clear();
            return redraw(true);
        }
        if (hub.loading || hub.firstLoad || !current().web) return;
        if (a==launchExtension && i>=0 && i<int(hub.extensions.size())) {
            for (int j=0; j<int(shortcuts.size()); ++j)
                if (shortcuts[j].id==hub.extensions[i].id) return openExtension(j,false);
            return;
        }
        auto product = std::find_if(std::begin(products),std::end(products),[a](auto& p) { return p.install==a; });
        if (product!=std::end(products) || a==installLocal) {
            if (a==installLite || a==installClassic) {
                for (auto& ext : hub.extensions) {
                    if (ext.enabled && ext.name.starts_with(L"uBlock Origin") &&
                        (ext.name.find(L"Lite")!=std::wstring::npos)!=(a==installLite)) {
                        hub.notice = L"Désactive d’abord l’autre version d’uBlock pour éviter le double filtrage.";
                        return redraw(true);
                    }
                }
            }
            auto path = a!=installLocal ? bundledExtension(a) :
                choose(window,true,L"Choisir le dossier contenant manifest.json");
            if (path.empty()) return;
            std::error_code ec;
            if (!std::filesystem::is_regular_file(path / "manifest.json",ec)) {
                hub.notice = L"Dossier invalide. Le fichier manifest.json est introuvable.";
            } else {
                auto question = a==installLocal ?
                    L"Installer cette extension dans Brume ?\n\n" + path.wstring() +
                    L"\n\nElle peut lire ou modifier les pages consultées selon ses autorisations. "
                    L"Vérifie sa provenance et conserve ce dossier." :
                    std::wstring(L"Ajouter « ") + product->name + L" » à Brume ?\n\n" + product->access +
                    L"\n\nN’ajoute que des extensions de confiance.";
                if (confirmInstall(question)) {
                    if (a==installLocal) hub.installedOnly = true;
                    installModule(path);
                }
            }
        } else if (i>=0 && i<int(hub.extensions.size())) {
            auto ext = hub.extensions[i];
            if (a==removeExtension && MessageBoxW(window,(L"Retirer " + ext.name + L" de Brume ?").c_str(),
                            L"Extensions",MB_YESNO | MB_DEFBUTTON2)!=IDYES) return;
            if (a==toggleExtension || a==removeExtension)
                changeExtension(current().web.Get(),ext.id,!ext.enabled,a==removeExtension,whenChanged(true));
        }
    }
    redraw(true);
}
RectF Window::accountCard(int index) const {
    float h = std::min(124.f,(hub.area.Height-156)/2);
    return {hub.area.X,hub.area.Y+146+(h+10)*index,hub.area.Width,h};
}

void Window::chooseDocument() {
    COMDLG_FILTERSPEC filter{L"Documents PDF et HTML",L"*.pdf;*.htm;*.html"};
    auto file = choose(window,false,L"Ouvrir un PDF ou une page HTML",&filter);
    if (file.empty()) return;
    auto url = launchTarget(file.wstring());
    if (!url.starts_with(L"file:///")) return notify(L"Choisis un fichier PDF ou HTML local");
    openLaunch(url);
}

void Window::chooseFolder() {
    auto path = choose(window,true,L"Enregistrer les téléchargements dans ce dossier");
    if (path.empty()) return;
    options.destination = path.wstring();
    setPreference(pref::folder,0);
}

void Window::setWallpaper(const std::wstring& path) {
    wallpaper.update(window,{},false,false);
    options.wallpaper = path;
    saveOptions();
    invalidate(page);
}

void Window::chooseWallpaper(Target target) {
    auto* c = control(target);
    if (!c) return;
    auto list = CreatePopupMenu();
    AppendMenu(list,MF_STRING | (options.wallpaper.empty() ? MF_CHECKED : 0),1,L"Fond Brume");
    AppendMenu(list,MF_STRING,2,L"Choisir une image…");
    AppendMenu(list,MF_STRING,3,L"Choisir une vidéo MP4…");
    if (target.action==customize) {
        AppendMenu(list,MF_SEPARATOR,0,nullptr);
        AppendMenu(list,MF_STRING | (prefs.landscape ? MF_CHECKED : 0),4,L"Horloge et recherche");
    }
    auto r = pixels(c->box,scale);
    POINT pt{r.right-LONG(236*scale),target.action==customize ? r.top-LONG(158*scale) : r.bottom};
    ClientToScreen(window,&pt);
    auto pick = showMenu(list,pt,target);
    if (!pick || !ready) return;
    if (pick==1) return setWallpaper({});
    if (pick==4) return command({artwork});
    COMDLG_FILTERSPEC images{L"Images",L"*.jpg;*.jpeg;*.png;*.bmp"};
    COMDLG_FILTERSPEC videos{L"Vidéos MP4",L"*.mp4"};
    auto file = choose(window,false,L"Choisir le fond de l’accueil",pick==3 ? &videos : &images);
    if (!file.empty()) setWallpaper(file.wstring());
}

void Window::storeControls() {
    float w = pane.view.Width, x = pane.view.X, y = pane.view.Y;
    float end = pane.view.GetBottom();
    hub.area = {x,y,w,end-y};
    auto item = [&](Action a, RectF b, std::wstring tip = {}, int i=-1) {
        controls.push_back({{a,i},b,std::move(tip)});
    };
    item(installLocal,{x+w-164,y,164,34},L"Choisir le dossier d’une extension Chromium décompressée");
    item(explore,{x,y+46,92,42});
    item(installed,{x+106,y+46,128,42});
    y += 104;
    int columns = w>=826 ? 3 : 2;
    float gap = w>=826 ? 16.f : 12.f;
    float span = (w-(columns-1)*gap)/columns;
    float available = end-43-y;
    int rows = std::clamp(int((available+gap)/(154+gap)),1,4);
    float height = std::min(184.f,(available-(rows-1)*gap)/rows);
    hub.matches.clear();
    int total = hub.installedOnly ? int(hub.extensions.size()) : int(hub.catalog.size());
    for (int i=0; i<total; ++i) {
        std::wstring name = hub.installedOnly ? hub.extensions[i].name :
            std::wstring(products[i].name)+L" "+products[i].category+L" "+products[i].first+L" "+products[i].second;
        if (hub.query.empty() || FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,FIND_FROMSTART|NORM_IGNORECASE|NORM_IGNORENONSPACE,
            name.c_str(),-1,hub.query.c_str(),-1,nullptr,nullptr,nullptr,0)>=0) hub.matches.push_back(i);
    }
    int count = int(hub.matches.size());
    hub.rows = columns*rows;
    hub.offset = std::clamp(hub.offset,0,std::max(0,count-1))/hub.rows*hub.rows;
    hub.cards.clear();
    hub.grid.clear();
    for (int n=0;n<hub.rows;++n)
        hub.grid.push_back({x+(n%columns)*(span+gap),y+(n/columns)*(height+gap),span,height});
    if (hub.waitAt) return;
    for (int i=hub.offset; i<std::min(count,hub.offset+hub.rows); ++i) {
        int p = -1, index = -1;
        if (hub.installedOnly) {
            index = hub.matches[i];
            for (int j=0; j<int(hub.catalog.size()); ++j)
                if (hub.catalog[j].id==hub.extensions[index].id) p = j;
        } else {
            p = hub.matches[i];
            for (int j=0; j<int(hub.extensions.size()); ++j)
                if (hub.catalog[p].id==hub.extensions[j].id) index = j;
        }
        auto card = hub.grid[i-hub.offset];
        hub.cards.push_back({card,p,index});
        float right = card.GetRight()-15, top = card.GetBottom()-43;
        if (index<0) {
            item(products[p].install,{right-94,top,94,30},products[p].access);
        } else {
            auto& ext = hub.extensions[index];
            item(toggleExtension,{right-45,top,45,30},ext.enabled ? L"Désactiver" : L"Activer",index);
            item(removeExtension,{right-82,top,30,30},L"Désinstaller",index);
            if (ext.enabled) item(launchExtension,{card.X+15,top,78,30},L"Ouvrir le panneau",index);
        }
        if (p>=0 && products[p].install==installSecurePass)
            item(securePass,{card.X+12,card.Y+10,span-24,46},L"Ouvrir le coffre web de Bitdefender");
    }
    if (hub.offset) item(pageUp,{x+w-84,end-34,36,32},L"Page précédente");
    if (hub.offset+hub.rows<count) item(pageDown,{x+w-36,end-34,36,32},L"Page suivante");
}

void Window::hubControls() {
    if (panel==addons) return storeControls();
    float w = std::min(736.f,page.Width-48);
    float x = page.X+(page.Width-w)/2;
    float y = page.Y+std::clamp(page.Height*.08f,20.f,70.f);
    float end = page.GetBottom()-22;
    hub.area = {x,y,w,end-y};
    float gap = w / 4;
    auto item = [&](Action a, RectF b, std::wstring tip = {}, int i=-1) {
        controls.push_back({{a,i},b,std::move(tip)});
    };
    float left = x;
    for (auto section : {favorites,history,importer,addons}) {
        item(section,{left,y+51,gap-4,36});
        left += gap;
    }
    item(leaveHub,{x+w-34,y,34,34},L"Retour à la page   Échap");
    y += 108;
    int count = 0;
    float step = page.Height<520 ? 43 : 56;
    if (panel == favorites || panel == history) {
        hub.search = {x,y,w-(panel==history ? 116.f : 0.f),40};
        item(filter,hub.search,L"Rechercher");
        if (panel == history) item(clearHistory,{x+w-105,y,105,40});
        y += 54;
        hub.rows = std::clamp(int((end-y-44)/step),1,20);
        for (int i=0;i<std::min(hub.rows,int(hub.entries.size()));++i) {
            item(openEntry,{x,y,w-86,step-3},hub.entries[i].page.url,i);
            item(saveEntry,{x+w-82,y+(step-36)/2,36,34},L"Épingler ou détacher",i);
            item(eraseEntry,{x+w-38,y+(step-36)/2,36,34},L"Supprimer",i);
            y += step;
        }
        count = hub.offset+int(hub.entries.size());
    } else if (panel == importer) {
        if (hub.writing.valid() || hub.reading.valid()) return;
        if (hub.connections) {
            item(accounts,{x+w-108,y-4,108,32},L"Retour à l’import   Échap");
            float left = x+w-170;
            float top = accountCard(0).Y+accountCard(0).Height/2-37;
            item(googleLogin,{left,top,156,34},L"Ouvrir accounts.google.com dans Brume");
            item(youtube,{left,top+40,156,34},L"Ouvrir YouTube dans Brume");
            top = accountCard(1).Y+accountCard(1).Height/2-37;
            item(vault,{left,top,156,34},vaultAvailable() ? L"Ouvrir le coffre de l’extension Bitwarden" :
                                                        L"Installer ou activer Bitwarden dans Extensions");
            item(importGuide,{left,top+40,156,34},L"Guide officiel pour les navigateurs de la famille Firefox");
            return;
        }
        if (!hub.origin.empty()) {
            item(accounts,{x+w/2-67,end-38,134,38},L"Mots de passe et comptes Google");
            y += 32;
            size_t sizes[] = {hub.data.bookmarks.size(),hub.data.history.size(),hub.data.tabs.size()};
            for (int i=0;i<3;++i) {
                item(category,{x,y,w,step-4},i==2 ? L"Les sites peuvent demander de te reconnecter dans Brume." : L"",i);
                y += step;
            }
            if (!hub.data.warnings.empty())
                item(importWarnings,{x,end-72,w,27},L"Voir tous les détails");
            item(cancelImport,{x,end-38,110,38});
            if ((hub.include[0] && sizes[0]) || (hub.include[1] && sizes[1]) || (hub.include[2] && sizes[2]))
                item(commitImport,{x+w-136,end-38,136,38});
            return;
        }
        item(pickFile,{x,y,w*.40f-6,40},L"HTML, export Arc, fichier de navigateur");
        item(pickFolder,{x+w*.40f+2,y,w*.31f-6,40});
        item(accounts,{x+w*.71f+4,y,w*.29f-4,40},L"Mots de passe et comptes Google");
        y += 97;
        count = int(hub.sources.size());
        hub.rows = std::clamp(int((end-y-42)/step),1,18);
        for (int i=hub.offset;i<std::min(count,hub.offset+hub.rows);++i) {
            item(pickSource,{x,y,w,step-3},hub.sources[i].path.wstring(),i);
            y += step;
        }
    }
    if (hub.offset) item(pageUp,{x,end-35,115,35});
    if (hub.offset+hub.rows < count) item(pageDown,{x+w-110,end-35,110,35});
}
}
