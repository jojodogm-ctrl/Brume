#include "window.h"
#include "callback.h"
#include <elscore.h>
#include <elssrvc.h>
#include <algorithm>

namespace brume {
namespace {
constexpr auto engineUrl = L"https://translate.brume.invalid/index.html";
constexpr struct Language {
    const wchar_t* code;
    const wchar_t* label;
} languages[] = {
    {L"fr",L"Français"}, {L"en",L"Anglais"}, {L"de",L"Allemand"}, {L"bg",L"Bulgare"},
    {L"es",L"Espagnol"}, {L"et",L"Estonien"}, {L"it",L"Italien"}, {L"pt",L"Portugais"},
    {L"ru",L"Russe"}, {L"cs",L"Tchèque"}, {L"uk",L"Ukrainien"}
};
constexpr int languageCount = int(std::size(languages));

int languageIndex(std::wstring_view code) {
    for (int i=0;i<languageCount;++i) if (languages[i].code==code) return i;
    return -1;
}

std::wstring recognize(std::wstring_view sample) {
    if (sample.size()==2) return std::wstring(sample);
    if (sample.size()<32 || sample.size()>4096) return {};
    MAPPING_ENUM_OPTIONS options{};
    options.Size = sizeof(options);
    GUID detector = ELS_GUID_LANGUAGE_DETECTION;
    options.pGuid = &detector;
    options.OnlineService = OFFLINE_SERVICES;
    MAPPING_SERVICE_INFO* services = nullptr;
    DWORD count = 0;
    if (FAILED(MappingGetServices(&options,&services,&count))) return {};
    MAPPING_PROPERTY_BAG bag{};
    bag.Size = sizeof(bag);
    std::wstring code;
    if (count && SUCCEEDED(MappingRecognizeText(services,sample.data(),DWORD(sample.size()),0,nullptr,&bag))) {
        if (bag.dwRangesCount && bag.prgResultRanges->pData && bag.prgResultRanges->dwDataSize>=2*sizeof(wchar_t))
            code.assign(static_cast<LPCWSTR>(bag.prgResultRanges->pData),2);
        MappingFreePropertyBag(&bag);
    }
    MappingFreeServices(services);
    return code;
}

void toggle(std::set<std::wstring>& values,const std::wstring& key) {
    if (!values.erase(key)) values.insert(key);
}
}

void Window::translationMenu() {
    using enum Action;
    bool preferences = inSettings();
    auto* button = control(preferences ? Target{preference,pref::translation} : Target{translatePage});
    if (!button) return;
    auto& t = current();
    if (!preferences && (!t.web || !t.pageReady || !t.translatable()))
        return notify(L"Attends que la page soit chargée");
    auto view = t.view, nav = t.navigation;
    auto host = hostName(t.page.url);
    auto& state = t.translation;
    int detected = languageIndex(state.language);
    int to = std::max(0,languageIndex(state.id.empty() || preferences ? options.translateTo : state.to));
    int from = state.id.empty() ? detected : languageIndex(state.from);
    auto rect = pixels(button->box,scale);
    POINT pt{rect.right-std::lround(295*scale),rect.bottom+std::lround(5*scale)};
    ClientToScreen(window,&pt);
    for (;;) {
        auto list = CreatePopupMenu();
        if (!list) return;
        auto item = [list](UINT id,const std::wstring& label,bool checked=false,bool enabled=true) {
            AppendMenu(list,MF_STRING | (checked ? MF_CHECKED : 0) | (enabled ? 0 : MF_GRAYED),id,label.c_str());
        };
        auto line = [list] { AppendMenu(list,MF_SEPARATOR,0,nullptr); };
        auto choices = [&](int base,std::wstring label,int selected) {
            HMENU submenu = CreatePopupMenu();
            for (int i=0;i<languageCount;++i) {
                bool on = base==300 ? options.autoTranslate.contains(languages[i].code) : i==selected;
                AppendMenu(submenu,MF_STRING | (on ? MF_CHECKED : 0),base+i,languages[i].label);
            }
            AppendMenu(list,MF_POPUP,UINT_PTR(submenu),label.c_str());
        };
        item(0,!preferences && state.failed ? L"Échec de la traduction" :
               !preferences && state.started ? L"Traduction en cours…" : L"Traduction sur cet appareil",false,false);
        line();
        if (!preferences) {
            std::wstring source = from<0 ? L"Choisir la langue" : languages[from].label;
            if (from>=0 && from==detected) source += L" (détecté)";
            choices(100,L"De\t"+source,from);
        }
        choices(200,std::wstring(L"Vers\t")+languages[to].label,to);
        if (preferences) {
            choices(300,L"Toujours traduire", -1);
            item(5,L"Effacer les exceptions de sites",false,!options.skipTranslation.empty());
        } else {
            bool same = state.from==(from<0 ? L"" : languages[from].code) && state.to==languages[to].code;
            if (!same || state.id.empty())
                item(1,state.failed ? L"Réessayer" : L"Traduire",false,from>=0 && from!=to);
            if (!state.id.empty()) item(2,state.started ? L"Annuler et afficher l’original" : L"Afficher l’original");
            line();
            if (from>=0 && from!=to)
                item(3,std::wstring(L"Toujours traduire · ")+languages[from].label,
                     options.autoTranslate.contains(languages[from].code));
            if (!host.empty()) item(4,L"Jamais automatiquement sur ce site",options.skipTranslation.contains(host));
        }
        line();
        item(0,L"Langues téléchargées à la première utilisation",false,false);
        int pick = int(showMenu(list,pt,{translatePage}));
        if (!pick || !ready || view!=current().view || nav!=current().navigation || &current()!=&t) return;
        if (pick>=100 && pick<100+languageCount) {
            from = pick-100;
            if (to==from) to = from==0 ? 1 : 0;
            continue;
        }
        if (pick>=200 && pick<200+languageCount) {
            to = pick-200;
            if (!preferences) continue;
        } else if (pick>=300 && pick<300+languageCount) {
            toggle(options.autoTranslate,languages[pick-300].code);
        } else if (pick==5) {
            options.skipTranslation.clear();
        } else if (pick==2) {
            return restoreTranslation(t);
        } else if (pick==4) {
            toggle(options.skipTranslation,host);
        } else if ((pick==1 || pick==3) && from>=0 && from!=to) {
            if (pick==3) {
                toggle(options.autoTranslate,languages[from].code);
                if (!options.autoTranslate.contains(languages[from].code)) return saveOptions();
                options.skipTranslation.erase(host);
            }
            options.translateTo = languages[to].code;
            saveOptions();
            return startTranslation(t,languages[from].code,languages[to].code);
        } else return;
        if (preferences) options.translateTo = languages[to].code;
        saveOptions();
        return;
    }
}

void Browser::detectLanguage(Tab& tab) {
    static constexpr auto detect = LR"JS((() => {
        const lang = document.documentElement.lang.toLowerCase().split(/[-_]/)[0];
        if (/^[a-z]{2}$/.test(lang)) return lang;
        return (document.body?.innerText || '').slice(0,2500).replace(/[^\p{L} ]/gu,' ');
    })())JS";
    tab.web->ExecuteScript(detect,HANDLER(ICoreWebView2ExecuteScriptCompletedHandler,
        [this,life=std::weak_ptr(lifetime),view=tab.view,nav=tab.navigation](HRESULT hr,LPCWSTR json) {
            auto* t = life.expired() ? nullptr : find(view);
            if (!t || t->navigation!=nav || FAILED(hr) || !json || !t->translation.id.empty()) return;
            std::wstring_view sample(json);
            if (sample.size()<4 || sample.front()!=L'"' || sample.back()!=L'"') return;
            auto lang = recognize(sample.substr(1,sample.size()-2));
            if (languageIndex(lang)<0) return;
            t->translation.language = lang;
            if (lang!=options.translateTo && options.autoTranslate.contains(lang) &&
                !options.skipTranslation.contains(hostName(t->page.url)) && !t->opener && !isSensitiveUrl(t->page.url))
                startTranslation(*t,lang,options.translateTo);
        }));
}

void Browser::restoreTranslation(Tab& tab,bool failed) {
    auto& state = tab.translation;
    if (!state.id.empty() && tab.web)
        tab.web->ExecuteScript((L"window['"+state.id+L"']?.restore()").c_str(),nullptr);
    auto language = state.language;
    state = {};
    state.language = std::move(language);
    state.failed = failed;
    if (&tab==&current()) {
        if (failed) notify(L"Traduction impossible · Vérifie la connexion et réessaie");
        else redraw();
    }
}

void Browser::startTranslation(Tab& tab,const std::wstring& from,const std::wstring& to) {
    if (!tab.web || !tab.translatable() || from==to || languageIndex(from)<0 || languageIndex(to)<0) return;
    GUID nonce{};
    if (FAILED(CoCreateGuid(&nonce))) return;
    wchar_t id[40]{};
    StringFromGUID2(nonce,id,std::size(id));
    restoreTranslation(tab);
    auto& state = tab.translation;
    state.id = id;
    state.from = from;
    state.to = to;
    static const auto script = pageScript(5);
    translateBatch(tab,script+L"('"+id+L"')");
    redraw();
}

void Browser::translateBatch(Tab& tab,const std::wstring& script) {
    auto& state = tab.translation;
    state.started = GetTickCount64();
    auto hr = tab.web->ExecuteScript(script.c_str(),HANDLER(ICoreWebView2ExecuteScriptCompletedHandler,
        [this,life=std::weak_ptr(lifetime),view=tab.view,id=state.id](HRESULT hr,LPCWSTR raw) {
            auto* t = life.expired() ? nullptr : find(view);
            if (!t || t->translation.id!=id) return;
            auto& state = t->translation;
            if (FAILED(hr) || !raw || *raw!=L'[' || wcsnlen(raw,320001)>320000)
                return restoreTranslation(*t,true);
            if (!wcscmp(raw,L"[]")) {
                state.started = 0;
                if (t==&current()) redraw();
                return;
            }
            state.request = L"[\""+id+L"\",\""+state.from+L"\",\""+state.to+L"\","+raw+L"]";
            sendTranslation(*t);
        }));
    if (FAILED(hr)) restoreTranslation(tab,true);
}

struct Browser::TranslationEngine {
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;
    bool ready = false;
    ULONGLONG used = GetTickCount64();
    ~TranslationEngine() { if (controller) controller->Close(); }
};

void Browser::maintainTranslator() {
    auto now = GetTickCount64();
    bool timeout = false, busy = false;
    for (auto& t : tabs) {
        if (!t->translation.started) continue;
        if (now-t->translation.started<=90000) busy = true;
        else {
            timeout = true;
            restoreTranslation(*t,true);
        }
    }
    if (!busy && translator && (timeout || now-translator->used>120000)) translator.reset();
}

void Browser::sendTranslation(Tab& tab) {
    if (translator) {
        if (!translator->ready) return;
        translator->used = GetTickCount64();
        auto request = std::move(tab.translation.request);
        if (FAILED(translator->web->PostWebMessageAsJson(request.c_str()))) restoreTranslation(tab,true);
        return;
    }
    translator = std::make_shared<TranslationEngine>();
    auto engine = std::weak_ptr(translator);
    auto failed = [this,engine] {
        if (engine.expired()) return;
        translator.reset();
        for (auto& t : tabs) if (t->translation.started) restoreTranslation(*t,true);
    };
    auto env = QUERY(environment.Get(),ICoreWebView2Environment10);
    ComPtr<ICoreWebView2ControllerOptions> config;
    if (!env || FAILED(env->CreateCoreWebView2ControllerOptions(&config)) ||
        FAILED(config->put_ProfileName(L"BrumeTranslation"))) return failed();
    auto hr = env->CreateCoreWebView2ControllerWithOptions(content,config.Get(),
        HANDLER(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
        [this,engine,failed](HRESULT hr,ICoreWebView2Controller* ctrl) {
            if (engine.expired()) {
                if (ctrl) ctrl->Close();
                return;
            }
            if (FAILED(hr) || !ctrl) return failed();
            translator->controller = ctrl;
            ctrl->put_IsVisible(FALSE);
            if (FAILED(ctrl->get_CoreWebView2(&translator->web))) return failed();
            auto web = QUERY(translator->web.Get(),ICoreWebView2_3);
            if (!web || FAILED(web->SetVirtualHostNameToFolderMapping(L"translate.brume.invalid",L"Translation",
                COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY))) return failed();
            EventRegistrationToken token{};
            web->add_NavigationStarting(HANDLER(ICoreWebView2NavigationStartingEventHandler,
                [](auto*,auto* args) {
                    LPWSTR url = nullptr;
                    if (FAILED(args->get_Uri(&url)) || !url || wcscmp(url,engineUrl)) args->put_Cancel(TRUE);
                    CoTaskMemFree(url);
                }),&token);
            web->add_NavigationCompleted(HANDLER(ICoreWebView2NavigationCompletedEventHandler,
                [failed](auto*,auto* args) {
                    BOOL success = false;
                    if (FAILED(args->get_IsSuccess(&success)) || !success) failed();
                }),&token);
            web->add_ProcessFailed(HANDLER(ICoreWebView2ProcessFailedEventHandler,
                [failed](auto*,auto*) { failed(); }),&token);
            web->add_WebMessageReceived(HANDLER(ICoreWebView2WebMessageReceivedEventHandler,
                [this,engine,failed](auto*,auto* args) {
                    if (engine.expired()) return;
                    LPWSTR raw = nullptr;
                    if (FAILED(args->get_Source(&raw)) || !raw) return;
                    bool local = !wcscmp(raw,engineUrl);
                    CoTaskMemFree(raw);
                    if (!local || FAILED(args->TryGetWebMessageAsString(&raw)) || !raw) return;
                    std::wstring message(raw);
                    CoTaskMemFree(raw);
                    if (message==L"error") return failed();
                    if (message==L"ready") {
                        translator->ready = true;
                        for (auto& t : tabs) if (!t->translation.request.empty()) sendTranslation(*t);
                        return;
                    }
                    auto colon = message.find(L':');
                    if (colon==message.npos) return;
                    auto id = message.substr(0,colon);
                    for (auto& t : tabs) {
                        if (t->translation.id!=id || !t->translation.started) continue;
                        auto result = message.substr(colon+1);
                        if (!result.starts_with(L"[")) return restoreTranslation(*t,true);
                        return translateBatch(*t,L"window['"+id+L"']?.next("+result+L")");
                    }
                }),&token);
            if (FAILED(web->Navigate(engineUrl))) failed();
        }));
    if (FAILED(hr)) failed();
}
}
