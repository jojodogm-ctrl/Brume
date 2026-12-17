#include "metrics.h"
#include "window.h"
#include "callback.h"
#include <shlwapi.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <stdexcept>

namespace brume::test {
namespace {
constexpr wchar_t overview[] = LR"JS((stage=>{
    if(location.hostname!=='www.msn.com' || document.visibilityState!=='visible')return null;
    const movement=globalThis.__brumeScroll;
    if((stage==='scroll' || stage==='repeat') && !(movement?.travel>0))return null;
    const roots=[document], images=new Map();
    let drawn=0, pixels=0, frames=0, videos=0, playing=0, links=0, dialogs=0, missing=0, lazy=0;
    for(const root of roots){
        for(const e of root.querySelectorAll('*')) if(e.shadowRoot) roots.push(e.shadowRoot);
        for(const img of root.querySelectorAll('img')){
            const r=img.getBoundingClientRect();
            const visible=r.width>0 && r.height>0 && r.bottom>0 && r.top<innerHeight && r.right>0 && r.left<innerWidth;
            if(!img.complete || !img.naturalWidth){ if(visible) missing++; continue; }
            if(img.loading==='lazy') lazy++;
            if(visible) {drawn++;pixels+=r.width*r.height;}
            const key=img.currentSrc||img.src, old=images.get(key)||{};
            images.set(key,{size:img.naturalWidth*img.naturalHeight,visible:visible||old.visible});
        }
        links+=root.querySelectorAll('a[href]').length;
        frames+=root.querySelectorAll('iframe').length;
        videos+=root.querySelectorAll('video').length;
        for(const v of root.querySelectorAll('video')) if(!v.paused) playing++;
        for(const d of root.querySelectorAll('[role=dialog],dialog[open],[aria-modal=true]')){
            const rect=d.getBoundingClientRect(); if(rect.width>150&&rect.height>100) dialogs++;
        }
    }
    const fcp=Math.round(performance.getEntriesByName('first-contentful-paint')[0]?.startTime||0);
    if(stage!=='early' && (!fcp || !images.size || !links || dialogs)) return null;
    const nav=performance.getEntriesByType('navigation')[0]||{};
    const resources={};
    for(const r of performance.getEntriesByType('resource')){
        const k=r.initiatorType;
        const row=resources[k]??={n:0,bytes:0,known:0,decoded:0};
        row.n++; row.bytes+=r.encodedBodySize; row.decoded+=r.decodedBodySize;
        if(r.encodedBodySize)row.known++;
    }
    const sum=visible=>[...images.values()].reduce((acc,i)=>acc+((visible&&!i.visible)?0:i.size),0);
    return {host:location.hostname,path:location.pathname.slice(0,40),visibility:document.visibilityState,
        viewport:[innerWidth,innerHeight,devicePixelRatio],scrollY,height:document.documentElement.scrollHeight,
        links,frames,dialogs,videos,playing,shadows:roots.length-1,images:images.size,visible:drawn,missing,lazy,
        naturalPixels:sum(false),visibleNaturalPixels:sum(true),drawnPixels:Math.round(pixels),
        load:Math.round(nav.loadEventEnd||0),dom:Math.round(nav.domContentLoadedEventEnd||0),
        fcp,resources,long:globalThis.__brumePerf??null,scroll:movement??null};
}))JS";

constexpr wchar_t observe[] = LR"JS((()=>{
    if(self!==top)return;
    performance.setResourceTimingBufferSize(3000);
    const stats=globalThis.__brumePerf={count:0,total:0,worst:0};
    new PerformanceObserver(l=>{for(const t of l.getEntries()){
        stats.count++;stats.total+=Math.round(t.duration);stats.worst=Math.max(stats.worst,Math.round(t.duration));
    }}).observe({type:'longtask',buffered:true});
})())JS";

constexpr wchar_t scrollFeed[] = LR"JS((()=>{
    globalThis.__brumeScroll=null;
    const steps=[], start=performance.now(), initial=scrollY;
    let last=start;
    const run=now=>{
        if(now>last) steps.push(now-last);
        last=now;
        const elapsed=Math.max(0,now-start);
        window.scrollTo({top:initial+Math.min(elapsed*1.25,3750),behavior:'instant'});
        if(elapsed<3000)return requestAnimationFrame(run);
        steps.sort((a,b)=>a-b);
        globalThis.__brumeScroll={frames:steps.length,slow:steps.filter(v=>v>50).length,
            p95:Math.round(steps[Math.floor(.95*steps.length)]||0),max:Math.round(steps.at(-1)||0),travel:Math.round(scrollY-initial)};
    };
    requestAnimationFrame(run);
})())JS";

void require(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Result {
    bool done = false;
    HRESULT status = E_PENDING;
    std::wstring payload;
};

std::string ascii(std::wstring_view s) {
    std::string result;
    for(auto c:s) result += c>=32 && c<127 ? char(c) : '?';
    return result;
}

class Bench final : public Window {
public:
    using Window::Window;
    ~Bench() {
        if (IsWindow(window)) DestroyWindow(window);
    }

    bool pump(unsigned ms, const std::function<bool()>& condition = {}) {
        auto until=GetTickCount64()+ms;
        do {
            MSG m{};
            while(PeekMessage(&m,nullptr,0,0,PM_REMOVE)){
                if (translate(m)) continue;
                TranslateMessage(&m);
                DispatchMessage(&m);
            }
            if(condition && condition()) return true;
            MsgWaitForMultipleObjectsEx(0,nullptr,8,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        }while(GetTickCount64()<until);
        return false;
    }

    std::wstring call(LPCWSTR method,LPCWSTR value=L"{}") {
        auto result=std::make_shared<Result>();
        auto receive=[result](HRESULT hr,LPCWSTR json) {
            result->status=hr;
            result->payload=json?json:L"";
            result->done=true;
        };
        auto web=current().web;
        require(web!=nullptr,"Missing controller");
        HRESULT hr;
        if(!method) hr=web->ExecuteScript(value,HANDLER(ICoreWebView2ExecuteScriptCompletedHandler,receive));
        else if(std::wstring_view(method)==L"init")
            hr=web->AddScriptToExecuteOnDocumentCreated(value,HANDLER(ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler,receive));
        else hr=web->CallDevToolsProtocolMethod(method,value,HANDLER(ICoreWebView2CallDevToolsProtocolMethodCompletedHandler,receive));
        require(SUCCEEDED(hr) && pump(8000,[&] { return result->done; }),"Metrics timeout");
        require(SUCCEEDED(result->status),"Metric unavailable");
        return result->payload;
    }

    void memory(const char* label) {
        std::map<DWORD,const char*> roles{{GetCurrentProcessId(),"app"}};
        if(current().web){
            auto v2=QUERY(current().web.Get(),ICoreWebView2_2);
            ComPtr<ICoreWebView2Environment> env;
            if(v2) v2->get_Environment(&env);
            auto v8=QUERY(env.Get(),ICoreWebView2Environment8);
            ComPtr<ICoreWebView2ProcessInfoCollection> list;
            if(v8 && SUCCEEDED(v8->GetProcessInfos(&list))){
                UINT32 count=0;list->get_Count(&count);
                for(UINT32 i=0;i<count;++i){
                    ComPtr<ICoreWebView2ProcessInfo> proc;
                    if(FAILED(list->GetValueAtIndex(i,&proc)) || !proc)continue;
                    INT32 pid=0; COREWEBVIEW2_PROCESS_KIND kind{};
                    proc->get_ProcessId(&pid);proc->get_Kind(&kind);
                    roles[pid]=kind==COREWEBVIEW2_PROCESS_KIND_BROWSER?"browser":
                        kind==COREWEBVIEW2_PROCESS_KIND_RENDERER?"renderer":
                        kind==COREWEBVIEW2_PROCESS_KIND_GPU?"gpu":"utility";
                }
            }
        }
        std::vector<ProcessSample> parts;
        auto m=measure(&parts);
        std::printf("{\"stage\":\"%s\",\"private\":%.2f,\"commit\":%.2f,\"ws\":%.2f,\"processes\":[",
                    label,m.privateMiB,m.committedMiB,m.workingMiB);
        bool first=true;
        for(auto& p:parts) {
            std::printf("%s[\"%s\",%.2f,%.2f]",first?"":",",roles.count(p.pid)?roles.at(p.pid):"other",
                        p.privateMiB,p.committedMiB);
            first=false;
        }
        std::puts("]}");
    }

    void inspect(const char* label) {
        memory(label);
        auto counters=call(L"Memory.getDOMCounters");
        auto heap=call(L"Runtime.getHeapUsage");
        auto metrics=call(L"Performance.getMetrics");
        std::string_view stage(label);
        auto script=std::wstring(overview)+L"('"+std::wstring(stage.begin(),stage.end())+L"')";
        auto page=call(nullptr,script.c_str());
        require(!page.empty() && page!=L"null","MSN feed unavailable, hidden, obscured or unable to scroll");
        std::printf("{\"snapshot\":\"%s\",\"dom\":%s,\"heap\":%s,\"perf\":%s,\"page\":%s}\n",
            label,ascii(counters).c_str(),ascii(heap).c_str(),ascii(metrics).c_str(),ascii(page).c_str());
    }

    void screenshot(LPCWSTR name) {
        ComPtr<IStream> stream;
        require(SUCCEEDED(SHCreateStreamOnFileEx(name,STGM_CREATE|STGM_WRITE|STGM_SHARE_EXCLUSIVE,
            FILE_ATTRIBUTE_NORMAL,TRUE,nullptr,&stream)),"Preview path");
        auto result=std::make_shared<HRESULT>(E_PENDING);
        auto hr=current().web->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG,stream.Get(),
            HANDLER(ICoreWebView2CapturePreviewCompletedHandler,[result](HRESULT hr){ *result=hr; }));
        if (SUCCEEDED(hr)) pump(3000,[&] {return *result!=E_PENDING;});
    }

    void run(std::string mode) {
        bool motion = mode=="motion" || mode=="motion-off";
        setEco(mode=="eco" || mode=="eco-preview" || mode=="combo" || mode=="covered" || mode=="motion");
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1440,900,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        pump(500);
        memory("start");
        extensionHost(true);
        require(pump(12000,[&] { return current().web && !current().creating; }),"Engine startup");
        pump(1100);
        memory("empty");
        call(L"Performance.enable");
        call(L"init",observe);
        visit(L"https://www.msn.com/fr-fr");
        pump(4400);
        const auto choice=call(nullptr,LR"JS((()=>{
            if(location.hostname!=='www.msn.com')return false;
            const roots=[document];
            for(const root of roots){
                for(const e of root.querySelectorAll('*')) if(e.shadowRoot) roots.push(e.shadowRoot);
                for(const el of root.querySelectorAll('button')){
                    if(el.form || el.innerText.trim()!=='Tout refuser' || el.offsetWidth===0)continue;
                    el.click();
                    return true;
                }
            }
            return false;
        })())JS");
        std::printf("{\"declined\":%s}\n",ascii(choice).c_str());
        pump(1600);
        inspect("early");
        pump(10000);
        inspect("settled");
        if(mode=="preview" || mode=="eco-preview") screenshot(L".deps/msn.png");
        auto scroll = [&](const char* label, unsigned duration) {
            call(nullptr,scrollFeed);
            if (motion) {
                pump(2000);
                memory(label);
                duration -= 2000;
            }
            pump(duration);
        };
        scroll("moving",5100);
        inspect("scroll");
        if(mode=="preview" || mode=="eco-preview") screenshot(L".deps/msn-scroll.png");
        if(mode=="gc" || mode=="combo") {
            auto start=std::chrono::steady_clock::now();
            call(L"HeapProfiler.collectGarbage");
            std::chrono::duration<double,std::milli> elapsed=std::chrono::steady_clock::now()-start;
            std::printf("{\"collectionCallMs\":%.2f}\n",elapsed.count());
        }
        if(mode=="low") {
            auto v19=QUERY(current().web.Get(),ICoreWebView2_19);
            require(v19 && SUCCEEDED(v19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW)),
                    "Low target unavailable");
        }
        if (mode=="pulse") {
            auto v19=QUERY(current().web.Get(),ICoreWebView2_19);
            require(v19 && SUCCEEDED(v19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW)),
                    "Low target unavailable");
            pump(2500);
            require(SUCCEEDED(v19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL)),
                    "Restore memory target");
        }
        pump(mode=="pulse" ? 4500 : 7000);
        inspect("rest");
        call(nullptr,L"window.scrollTo({top:0,behavior:'instant'})");
        pump(900);
        scroll("movingAgain",4300);
        inspect("repeat");
        if(mode=="low") {
            auto v19=QUERY(current().web.Get(),ICoreWebView2_19);
            v19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
        }
        if(mode=="low") pump(300);
        if (mode=="covered" || motion) {
            auto position = call(nullptr,L"Math.round(scrollY)");
            auto original = current().view;
            showHub(Action::favorites);
            pump(6500);
            memory("background");
            std::printf("{\"suspended\":%s}\n",current().sleeping?"true":"false");
            auto start=std::chrono::steady_clock::now();
            showHub(Action::none);
            auto first=call(nullptr,LR"((()=>{
                window.__frameReady=false;
                requestAnimationFrame(()=>requestAnimationFrame(()=>{window.__frameReady=true;}));
                return Math.round(scrollY);
            })())");
            require(pump(3500,[&]{return call(nullptr,L"window.__frameReady")==L"true";}),"No frames after reveal");
            std::chrono::duration<double,std::milli> elapsed=std::chrono::steady_clock::now()-start;
            std::printf("{\"resumeMs\":%.2f,\"samePosition\":%s}\n",elapsed.count(),first==position?"true":"false");
            require(current().view==original && first==position,"Page recreated or position changed on reveal");
        } else {
            visibility(true);
            pump(4500);
            memory("background");
            visibility(false);
        }
        pump(900);
        call(nullptr,L"window.scrollTo(0,0)");
        pump(2200);
        inspect("back");
        close(prefs.active);
        require(pump(12000,engineStopped),"Runtime still running");
        memory("closed");
    }
};
}
}

int main(int argc,char** argv){
    using namespace brume::test;
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if(FAILED(OleInitialize(nullptr))) return 1;
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if(Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok)return 1;
    auto folder=std::filesystem::temp_directory_path()/
        ("Brume-msn-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    int status=0;
    bool created=false;
    try{
        created=std::filesystem::create_directory(folder);
        require(created,"Temporary profile");
        Bench app(folder);
        require(app.create(),"Create test window");
        app.run(argc>1?argv[1]:"default");
    }catch(const std::exception& e){
        std::fprintf(stderr,"MSN benchmark failed: %s\n",e.what());
        status=1;
    }
    Gdiplus::GdiplusShutdown(token);
    OleUninitialize();
    if(created) {
        std::error_code ec;
        for(int i=0;i<60;++i){
            std::filesystem::remove_all(folder,ec);
            if(!ec)break;
            Sleep(100);
        }
    }
    return status;
}
