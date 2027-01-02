#include "metrics.h"
#include "window.h"
#include "defaults.h"
#include "catalog.h"
#include "callback.h"
#include <dwmapi.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <algorithm>
#include <fstream>
#include <cstdio>
#include <cmath>
#include <stdexcept>

namespace brume::test {
void checkLinkDrop(IDropTarget* target, HWND hwnd, float scale, const std::wstring& url);
using namespace Gdiplus;

void check(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}

const std::filesystem::path& testDirectory() {
    static const auto folder = std::filesystem::canonical(".deps") /
        (L"Brume-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    return folder;
}

class Harness : public Window {
public:
    using Window::Window;
    ~Harness() {
        if (IsWindow(window)) {
            shutdown();
            DestroyWindow(window);
        }
    }

    bool pump(unsigned ms, const std::function<bool()>& condition = {}) {
        auto until = GetTickCount64() + ms;
        do {
            MSG m{};
            while (PeekMessage(&m, nullptr, 0, 0, PM_REMOVE)) {
                if (translate(m)) continue;
                TranslateMessage(&m);
                DispatchMessage(&m);
            }
            if (condition && condition()) return true;
            MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        } while (GetTickCount64() < until);
        return false;
    }

    bool has(Target t) const {
        return std::any_of(controls.begin(),controls.end(),[&](auto& c) { return c.target==t; });
    }

    void screenshot(int w, int h, float dpi, const wchar_t* name, int previewW=0, int previewH=0) {
        float old = scale;
        scale = dpi*densityScale[prefs.density];
        width = w / scale;
        height = h / scale;
        recalculate();
        for (auto& c : controls) {
            if (c.target.action==Action::preference) {
                check(c.box.Y<height && c.box.GetBottom()>0 && c.box.X>=0 && c.box.GetRight()<=width+.01f,
                      "Visible portion of scrolling preference");
            } else check(c.box.X>=0 && c.box.Y>=0 && c.box.GetRight()<=width+.01f &&
                         c.box.GetBottom()<=height+.01f, "Clipped control");
        }
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* data = nullptr;
        HBITMAP buffer = CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&data,nullptr,0);
        HDC dc = CreateCompatibleDC(nullptr);
        auto oldBmp = SelectObject(dc,buffer);
        render(dc,{0,0,w,h});
        GdiFlush();
        {
            Bitmap surface(w,h,w*4,PixelFormat32bppPARGB,static_cast<BYTE*>(data));
            Color sample;
            surface.GetPixel(2,h/2,&sample);
            bool glass = backdrop!=Backdrop::solid && panel!=Action::settings && panel!=Action::addons;
            check(glass ? sample.GetAlpha()<255 && sample.GetAlpha()>0 : sample.GetAlpha()==255,"Sidebar alpha");
            surface.GetPixel(w-85,h/2,&sample);
            bool loading = !current().pageReady && !current().page.url.empty();
            if (loading && !current().failed && !current().slow && panel==Action::none) {
                auto bounds = pixels(page,scale);
                for (int y=bounds.top+12;y<bounds.bottom-12;y+=5)
                    for (int x=bounds.left+12;x<bounds.right-12;x+=5) {
                        Color pixel;
                        surface.GetPixel(x,y,&pixel);
                        check(pixel.GetValue()==0xff2c2c2c,"Keep the loading surface free of placeholder content");
                    }
            }
            check((sample.GetAlpha()==255)==(panel!=Action::none || loading || wallpaper.frame() || backdrop==Backdrop::solid),
                  "Keep the loading page opaque and respect the home backdrop");
            Bitmap view(previewW ? previewW : w,previewH ? previewH : h,PixelFormat32bppPARGB);
            Graphics g(&view);
            // Composite the real window over a synthetic desktop, never over personal windows.
            Bitmap desktop(48,30,PixelFormat32bppPARGB);
            for (int j=0; j<30; ++j) for (int i=0; i<48; ++i) {
                double x = i/47., y = j/29.;
                auto glow = [](double a, double b) { return std::exp(-a*a-b*b); };
                double shade = glow((x-.12)/.33,(y-.18)/.28)+glow((x-.99)/.26,(y-.81)/.26);
                double sun = glow((x-.57)/.28,(y-.54)/.25) + .56*glow((x-.07)/.27,(y-.69)/.14);
                int grey = 18+int(116*sun+49*shade);
                desktop.SetPixel(i,j,Color(grey+int(18*sun),grey,grey-int(12*sun)));
            }
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.DrawImage(&desktop,Rect(0,0,w,h),2,2,44,26,UnitPixel);
            g.SetInterpolationMode(InterpolationModeNearestNeighbor);
            g.DrawImage(&surface,0,0,w,h);
            auto composite = [&](const Overlay& layer) {
                if (!layer.hwnd || !IsWindowVisible(layer.hwnd)) return;
                DIBSECTION image{};
                check(GetObject(layer.image,sizeof(image),&image)==sizeof(image) &&
                      image.dsBm.bmBits && image.dsBm.bmHeight==layer.size.cy,"Get native overlay image");
                RECT r{};
                GetWindowRect(layer.hwnd,&r);
                MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&r),2);
                check(r.right-r.left==layer.size.cx && r.bottom-r.top==layer.size.cy,"Native overlay size");
                Bitmap overlay(layer.size.cx,layer.size.cy,image.dsBm.bmWidthBytes,PixelFormat32bppPARGB,
                               static_cast<BYTE*>(image.dsBm.bmBits));
                Color corner, face;
                overlay.GetPixel(0,0,&corner);
                overlay.GetPixel(layer.size.cx/2,layer.size.cy/2,&face);
                check(corner.GetAlpha()==0 && face.GetAlpha()>210 && layer.opacity==255,"Transparent native layer");
                g.SetPixelOffsetMode(PixelOffsetModeHalf);
                g.DrawImage(&overlay,Rect(r.left,r.top,layer.size.cx,layer.size.cy));
            };
            composite(pill);
            composite(tooltip);
            CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
            check(view.Save(name,&png,nullptr) == Ok,"Preview image");
        }
        SelectObject(dc,oldBmp);
        DeleteDC(dc);
        DeleteObject(buffer);
        scale = old;
        SendMessage(window,WM_SIZE,SIZE_RESTORED,0);
    }

    LPARAM center(Target t) const {
        for (auto& c : controls) {
            if (c.target != t) continue;
            auto p = pixels(c.box, scale);
            return MAKELPARAM((p.left+p.right)/2, (p.top+p.bottom)/2);
        }
        throw std::runtime_error("Missing control " + std::to_string(int(t.action)) + " item " + std::to_string(t.index));
    }

    void click(Target t) {
        auto pt = center(t);
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,pt);
        SendMessage(window,WM_LBUTTONUP,0,pt);
    }

    void clickFromPopup(HWND popup,Target target,UINT down=WM_LBUTTONDOWN) {
        check(popup && IsWindow(popup),"Start the click with an open popup");
        auto pt = center(target);
        SendMessage(popup,WM_ACTIVATE,WA_INACTIVE,LPARAM(window));
        SendMessage(window,down,MK_LBUTTON,pt);
        pump(35);
        SendMessage(window,WM_LBUTTONUP,0,pt);
        pump(20);
    }

    void menuClick(int x,int y) {
        auto hwnd = toolbarMenu.hwnd;
        auto point = MAKELPARAM(std::lround(x*scale),std::lround(y*scale));
        SendMessage(hwnd,WM_LBUTTONDOWN,MK_LBUTTON,point);
        SendMessage(hwnd,WM_LBUTTONUP,0,point);
    }

    void openExtensionStore() {
        click({Action::addons,-2});
        if (toolbarMenu.extensions) menuClick(90,toolbarMenu.height()-24);
        check(panel==Action::addons && !toolbarMenu.hwnd,"Open the extension store from the toolbar");
    }

    Action menuPick = Action::none;
    bool picked = false, pageMenuSeen = false, editMenuSeen = false;

    void previewMenu(HMENU list) {
        check(GetMenuItemID(list,0)==0 && (GetMenuState(list,0,MF_BYPOSITION)&MF_DISABLED),
              "Site header in tab menu");
        std::vector<DRAWITEMSTRUCT> rows;
        LONG w = 0, h = 0;
        for (int i=0;i<GetMenuItemCount(list);++i) {
            MENUITEMINFO info{};
            info.cbSize = sizeof(info);
            info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_DATA;
            check(GetMenuItemInfo(list,i,TRUE,&info),"Get menu item");
            if (!(info.fType&MFT_OWNERDRAW)) return;
            MEASUREITEMSTRUCT size{};
            size.CtlType = ODT_MENU;
            size.itemData = info.dwItemData;
            check(SendMessage(window,WM_MEASUREITEM,0,LPARAM(&size)) && size.itemHeight,"Menu row height");
            auto& row = rows.emplace_back();
            row.CtlType = ODT_MENU;
            row.itemData = info.dwItemData;
            row.itemState = info.wID==UINT(menuPick) ? ODS_SELECTED :
                            (info.fState&MFS_DISABLED) ? ODS_DISABLED : 0;
            row.rcItem.top = h;
            h += size.itemHeight;
            row.rcItem.bottom = h;
            w = std::max(w,LONG(size.itemWidth));
        }
        check(w>0 && h>0,"Menu bounds");
        Bitmap preview(w,h,PixelFormat32bppRGB);
        {
            Graphics graphics(&preview);
            auto dc = graphics.GetHDC();
            for (auto& row : rows) {
                row.rcItem.right = w;
                row.hDC = dc;
                check(SendMessage(window,WM_DRAWITEM,0,LPARAM(&row)),"Paint menu row");
            }
            graphics.ReleaseHDC(dc);
        }
        CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
        check(preview.Save(L".deps/tab-menu.png",&png,nullptr)==Ok,"Tab menu preview");
    }

    bool drawMenu = false;
    UINT trackMenu(HMENU list,POINT) override {
        if (drawMenu) previewMenu(list);
        if (menuPick==Action::none) {
            for (int i=0; i<GetMenuItemCount(list); ++i) {
                auto id = GetMenuItemID(list,i);
                if (id==WM_UNDO) editMenuSeen = true;
                if (id>=1000 && id!=UINT(-1)) pageMenuSeen = true;
            }
            return 0;
        }
        for (int i=0; i<GetMenuItemCount(list); ++i) {
            if (auto submenu=GetSubMenu(list,i))
                if (auto choice=trackMenu(submenu,{})) return choice;
            if (GetMenuItemID(list,i)!=UINT(menuPick)) continue;
            picked = true;
            return UINT(menuPick);
        }
        return 0;
    }

    void rightClick(Target target, Action choice) {
        menuPick = choice;
        picked = false;
        for (auto& c : controls) {
            if (c.target!=target) continue;
            auto p = pixels(c.box,scale);
            SendMessage(window,WM_RBUTTONUP,0,MAKELPARAM((p.left+p.right)/2,(p.top+p.bottom)/2));
            break;
        }
        check(picked,"Missing context action");
        menuPick = Action::none;
    }

    void key(UINT code, bool shift = false) {
        check(dispatchShortcut(code,false,true,shift,false),"Shortcut not handled");
    }

    void type(const std::wstring& url) {
        SetWindowText(edit,url.c_str());
        MSG enter{};
        enter.hwnd = edit;
        enter.message = WM_KEYDOWN;
        enter.wParam = VK_RETURN;
        check(translate(enter),"Address submission");
    }

    size_t loaded() {
        return std::count_if(tabs.begin(),tabs.end(),[](auto& t) { return t->live(); });
    }

    void wait(int n) {
        std::wstring title = L"Page " + std::to_wstring(n);
        if (!pump(10000,[&] { return current().web && !current().loading && current().page.title == title; })) {
            std::fprintf(stderr,"Timeout loading %d (failed=%d loading=%d title=%ls)\n",
                         n,current().failed,current().loading,current().page.title.c_str());
            throw std::runtime_error("Navigation");
        }
    }

    void checkGroup(ICoreWebView2* web) {
        DWORD host = 0;
        wchar_t title[32]{};
        GetWindowThreadProcessId(window,&host);
        GetWindowTextW(window,title,std::size(title));
        check(host==GetCurrentProcessId() && std::wstring_view(title)==L"Brume" &&
              !GetWindow(window,GW_OWNER) && (GetWindowLongPtr(window,GWL_EXSTYLE)&WS_EX_APPWINDOW),
              "Stable main window identity");
        UINT32 manager = 0;
        if (web) check(SUCCEEDED(web->get_BrowserProcessId(&manager)) && manager,"Manager PID");
        std::vector<ProcessSample> parts;
        auto sample = memoryUsage(manager,&parts);
        check(sample && sample->processes==parts.size() && parts.front().pid==host,"Host accounting");
        if (manager) {
            auto tree = webProcesses();
            check(std::count(tree.begin(),tree.end(),manager)==1,"Manager descends from Brume");
            check(std::count_if(parts.begin(),parts.end(),[&](auto& p){return p.pid==manager;})==1,
                  "Count the manager once");
        }
        double sum = 0;
        for (auto& p : parts) sum += p.privateMiB;
        check(sum==sample->privateMiB && sum>0,"Sum of private resident pages");
    }

    Memory report(const char* label) {
        pump(2000);
        auto m = measure();
        checkGroup(current().web.Get());
        std::printf("%-23s %zu loaded, %u processes, %.1f MiB private resident, %.1f MiB total WS, %.1f MiB commit\n",
                    label,loaded(),m.processes,m.privateMiB,m.workingMiB,m.committedMiB);
        return m;
    }

    void checkWallpaper(TestSite& site) {
        using enum Action;
        check(has({customize}) && !has({search}) && !current().web,"Default home without an engine");
        screenshot(1280,820,1,L".deps/home-logo.png");
        auto picture = std::filesystem::absolute("src/alpine.png");
        setWallpaper(picture.wstring());
        check(pump(3000,[&]{return wallpaper.frame()!=nullptr;}),"Decode a local image");
        check(loadPreferences(profileDirectory()/"preferences.dat").wallpaper==picture,"Persist the selected background");
        command({artwork});
        check(has({search}) && wallpaper.frame(),"Keep the clock independent from the image");
        screenshot(1260,810,1.25f,L".deps/home-picture.png");
        command({artwork});
        setWallpaper((testDirectory()/"missing.png").wstring());
        check(pump(3000,[&]{return options.wallpaper.empty();}) && !wallpaper.frame(),"Recover from a missing image");
        auto broken = testDirectory()/"broken.mp4";
        std::ofstream(broken) << "Not a movie";
        setWallpaper(broken.wstring());
        check(pump(5000,[&]{return options.wallpaper.empty();}) && !wallpaper.frame(),"Recover from a broken MP4");
        auto movie = std::filesystem::absolute(".deps/wallpaper-test.mp4");
        if (std::filesystem::exists(movie)) {
            setWallpaper(movie.wstring());
            check(pump(5000,[&]{return wallpaper.frame()!=nullptr;}),"Decode an MP4 without a web view");
            check(wallpaper.frame()->GetWidth()==320 && wallpaper.frame()->GetHeight()==180,
                  "Exclude codec padding from the displayed frame");
            auto color = [&](int x,int y) {
                Color pixel;
                wallpaper.frame()->GetPixel(x,y,&pixel);
                return pixel;
            };
            check(color(40,20).GetRed()>200 && color(40,160).GetBlue()>200,"Keep the video upright");
            check(pump(2000,[&]{return color(160,20).GetGreen()>200;}) &&
                  pump(2000,[&]{return color(160,20).GetGreen()<50;}),"Loop the wallpaper");
            screenshot(1280,820,1,L".deps/home-video.png");
            SendMessage(window,WM_SIZE,SIZE_MINIMIZED,0);
            auto paused = wallpaper.frame();
            pump(220);
            check(paused==wallpaper.frame(),"Suspend the wallpaper while minimized");
            SendMessage(window,WM_SIZE,SIZE_RESTORED,0);
            check(pump(1500,[&]{return paused!=wallpaper.frame();}),"Resume on restore");
            command({settings});
            paused = wallpaper.frame();
            pump(220);
            check(paused==wallpaper.frame() && !current().web,"Pause in settings without starting WebView2");
            click({leaveHub});
            visit(site.url(3));
            wait(3);
            paused = wallpaper.frame();
            pump(220);
            check(paused==wallpaper.frame() && !has({customize}),"Suspend behind a web page");
            key('W');
            check(pump(1500,[&]{return paused!=wallpaper.frame();}),"Resume when home is visible");
        }
        menuPick = Action(1);
        click({customize});
        menuPick = none;
        check(picked && !wallpaper.frame() && loadPreferences(profileDirectory()/"preferences.dat").wallpaper.empty(),
              "Restore the built-in background");
        std::puts("Home background and customization passed");
    }

    void run(TestSite& site) {
        using enum Action;
        check(tabs.size()==1 && !current().live(), "Cold start");
        std::printf("Desktop backdrop: %d, DPI: %.0f\n", int(backdrop), scale*96);
        check(!prefs.landscape && !has({search}) && !has({tab,0}) && has({add}),"Empty workspace");
        check(page.Y==68 && urlBox.Height==30 && has({importer,-2}),"Compact toolbar");
        screenshot(1280,820,1,L".deps/home.png");
        screenshot(2054,1130,1,L".deps/wide.png");
        click({add});
        check(tabs.size()==1 && editing==location,"Focus address without an extra empty tab");
        command({focus});
        MSG character{};
        character.hwnd = window;
        character.message = WM_CHAR;
        character.wParam = 'x';
        check(translate(character) && editing==location && GetWindowTextLength(edit)==1,"Type on empty workspace");
        command({focus});
        key('B',true);
        check(page.Y==40 && !has({importer,-2}) && !prefs.bookmarkBar,"Hide bookmarks");
        key('B',true);
        command({density,3});
        check(prefs.density==3 && !prefs.compact,"Scale chrome");
        screenshot(1400,900,1,L".deps/large.png");
        command({density,0});
        screenshot(1360,820,1.5f,L".deps/fine.png");
        command({density,1});
        check(report("Start screen").processes == 1, "Unexpected child on start screen");
        check(!prefs.showMemory,"Keep RAM display opt-in");
        rightClick({Action::memory},Action::showMemory);
        check(prefs.showMemory && engineStopped(),"RAM display works without loading WebView2");
        screenshot(780,480,1,L".deps/ram-small.png");
        click({collapse});
        pump(250);
        check(prefs.compact,"Compact sidebar");
        screenshot(1280,800,1.5f,L".deps/compact.png");
        click({collapse});
        pump(250);
        prefs.backdrop = Backdrop::solid;
        updateBackdrop();
        screenshot(780,480,1,L".deps/small.png");
        prefs.backdrop = Backdrop::clear;
        updateBackdrop();
        command({artwork});
        screenshot(1080,720,1,L".deps/landscape.png");
        click({search});
        check(editing==search,"Landscape search");
        command({artwork});
        check(!has({search}) && editing==none,"Hide landscape search");
        screenshot(1080,720,1,L".deps/clear.png");
        click({location});
        type(site.url(1));
        wait(1);
        auto one = report("One document");
        check(one.processes > 1, "Missing WebView2 processes");
        current().web->ExecuteScript(L"window.scrollTo(0, 830)",nullptr);
        check(pump(3000,[&] { return current().scrollY==830; }),"Read scroll position");
        open({site.url(2),{}});
        wait(2);
        maintain(true);
        key('W');
        wait(1);
        current().web->ExecuteScript(L"document.title = 'Scroll ' + Math.round(window.scrollY)",nullptr);
        check(pump(3000,[&] { return current().page.title==L"Scroll 830"; }),"Restore scroll position");
        current().web->ExecuteScript(L"document.title='Page 1'",nullptr);
        wait(1);
        key('D');
        check(pinIndex(site.url(1))>=0,"Add favorite");
        key('L');
        type(site.url(2));
        wait(2);
        check(current().back,"History availability");
        click({back});
        wait(1);
        click({forward});
        wait(2);
        click({pin,pinIndex(site.url(1))});
        wait(1);
        key('W');
        wait(2);
        key('T',true);
        wait(1);
        key(VK_TAB);
        wait(2);
        key('W');
        wait(1);

        check(prefs.limit==1,"Minimum mode on first launch");
        prefs.limit=3;
        for (int i=2;i<=10;++i) {
            key('T');
            type(site.url(i));
            wait(i);
            check(loaded()<=3,"Page limit exceeded");
        }
        check(tabs.size()==10 && loaded()==3,"Balanced memory policy");
        report("Ten tabs");
        visibility(true);
        checkGroup(current().web.Get());
        visibility(false);
        checkGroup(current().web.Get());
        for (auto& t : tabs) if (t->hiddenAt) t->hiddenAt = GetTickCount64()-16000;
        maintain();
        check(pump(4000,[&] { return tabs[7]->sleeping && tabs[8]->sleeping; }),"Suspension");
        report("After suspension");
        select(7);
        check(!current().sleeping,"Resume");
        wait(8);
        click({tab,8});
        wait(9);
        current().web->ExecuteScript(L"document.getElementById('field').focus(); document.title='Editing';",nullptr);
        check(pump(2000,[&] { return current().page.title==L"Editing"; }),"Form focus");
        current().web->CallDevToolsProtocolMethod(L"Input.insertText",LR"({"text":"test"})",nullptr);
        check(pump(2000,[&] { return current().edited; }),"Edit notification");
        select(9);
        tabs[7]->audio = true;
        maintain(true);
        check(tabs[7]->live() && tabs[8]->live() && loaded()==3,"Protected audio and edit");
        tabs[7]->audio = false;
        maintain(true);
        check(tabs[8]->live() && loaded()==2,"Protected edit");
        tabs[8]->edited=false;
        prefs.limit=1;
        maintain();
        check(loaded()==1,"Minimum memory policy");
        report("Minimum / ten tabs");
        select(0);
        wait(1);
        for (int i=0;i<20;++i) {
            open({site.url(11),{}});
            close(prefs.active);
        }
        select(3);
        wait(4);
        check(pump(1500,[&]{return !outgoing && loaded()==1;}),"Rapid switching");
        save();
        key('T');
        check(loaded()==1,"Allow time to type a new address");
        check(pump(10000,[&] { return loaded()==0; }),"Automatic empty page cleanup");
        check(pump(10000,engineStopped),"Stop WebView2 after idle page release");
        auto idle = report("All pages unloaded");
        check(idle.processes==1,"Release the browser engine at rest");
        select(3);
        wait(4);
        check(pinIndex(site.url(1)) >= 0,"Saved pin");
    }

    std::wstring pageValue(LPCWSTR script) {
        auto result = std::make_shared<std::wstring>();
        auto hr = current().web->ExecuteScript(script,HANDLER(ICoreWebView2ExecuteScriptCompletedHandler,
            [result](HRESULT,LPCWSTR json){ *result=json ? json : L"null"; }));
        check(SUCCEEDED(hr) && pump(3000,[&]{return !result->empty();}),"Read page");
        return *result;
    }

    void checkLaunch(TestSite& site) {
        openLaunch(site.url(41));
        wait(41);
        auto send = [&](std::wstring value) {
            COPYDATASTRUCT data{openLinkMessage,DWORD(value.size()*sizeof(wchar_t)),value.data()};
            return SendMessage(window,WM_COPYDATA,0,LPARAM(&data));
        };
        check(!send(L"javascript:alert(1)") && !send(L"file:///C:/test.html") &&
              !send(LR"(\\server\test.html)") && !send(LR"(C:\test.exe)") &&
              !send(site.url(42)+L'\0'+L"extra"),"Reject unsupported Windows launch arguments");
        check(send(site.url(42)),"Forward an external web link");
        wait(42);
        check(tabs.size()==2 && tabs.front()->page.url==site.url(41),"Preserve the previous tab");
        auto file = testDirectory()/L"local page.htm";
        std::ofstream(file)<<"<!doctype html><html lang=en-US><title>Local page</title>"
            "<p>Follow the path to the castle and talk to the merchant.</p>"
            "<code>Never change this</code><span translate=no>Keep this</span><input value=Test>";
        check(send(file.wstring()),"Open a local HTML document");
        check(pump(8000,[&] { return current().page.title==L"Local page" && !current().loading; }),
              "Render the associated document");
        save();
        check(loadSession(profileDirectory()/"session.dat").tabs.size()==2,"Keep local documents out of the web session");
        check(has({Action::translatePage}) && pump(3000,[&] { return current().translation.language==L"en"; }),
              "Detect English in a local document");
        auto script = pageScript(5)+L"('test')";
        check(pageValue(script.c_str())==L"[\"Follow the path to the castle and talk to the merchant.\"]",
              "Exclude code, inputs and opted-out text");
        check(pageValue(L"window.test.next(['Bonjour']);document.querySelector('p').textContent")==L"\"Bonjour\"",
              "Translate without replacing elements");
        pageValue(L"document.body.append('More instructions')");
        check(pageValue(L"window.test.next()")==L"[\"More instructions\"]","Discover dynamic text");
        pageValue(L"window.test.next(['Suite']);document.body.lastChild.data='Site update';window.test.restore()");
        check(pageValue(L"document.querySelector('p').textContent.startsWith('Follow') && "
                        L"document.body.lastChild.data==='Site update'")==L"true","Restore only unmodified translations");
        if (GetEnvironmentVariableW(L"BRUME_HTTPS_TEST",nullptr,0)) {
            menuPick = Action(1);
            command({Action::translatePage});
            menuPick = Action::none;
            check(!current().translation.id.empty(),"Start translation from the address bar");
            check(pump(90000,[&] { return !current().translation.started; }) && !current().translation.failed &&
                  pageValue(L"document.querySelector('p').textContent.includes('château')")==L"true","Translate locally");
            pageValue(L"document.body.append('Follow the path to the castle and talk to the merchant.')");
            check(pump(12000,[&] { return pageValue(L"document.body.lastChild.data.includes('château')")==L"true"; }),
                  "Translate dynamic content");
            menuPick = Action(2);
            command({Action::translatePage});
            menuPick = Action::none;
            check(pageValue(L"document.querySelector('p').textContent.startsWith('Follow')")==L"true","Show original");
            options.autoTranslate.insert(L"en");
            auto nav = current().navigation;
            refresh();
            check(pump(15000,[&] { return current().navigation!=nav && !current().translation.id.empty() &&
                  !current().translation.started; }),"Automatically translate after navigation");
            options.autoTranslate.clear();
            startTranslation(current(),L"en",L"fr");
            visit(site.url(46));
            wait(46);
            check(current().translation.id.empty(),"Ignore results from a previous document");
        }
        std::puts("Windows link forwarding and HTML file launch passed");
    }

    void checkPdf(TestSite& site) {
        auto file = profileDirectory()/L"Résumé #1 à 100% %20.PDF";
        const char document[] =
            "%PDF-1.7\n1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
            "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
            "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>\nendobj\n"
            "4 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>\nendobj\n"
            "5 0 obj\n<< /Length 41 >>\nstream\nBT /F1 22 Tf 42 310 Td (Brume PDF) Tj ET\nendstream\nendobj\n"
            "xref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n0000000241 00000 n \n0000000311 00000 n \n"
            "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n401\n%%EOF\n";
        std::ofstream(file,std::ios::binary)<<document;
        auto target = launchTarget(file.wstring());
        check(!target.empty() && launchTarget(target).empty() && launchTarget(file.wstring()+L":other.pdf").empty() &&
              launchTarget((profileDirectory()/"missing.pdf").wstring()).empty(),"Validate local PDF paths");
        check(create(target),"Launch with a PDF");
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        auto rendered = [&] {
            return current().web && current().pageReady && !current().loading &&
                pageValue(L"document.querySelector('.textLayer')?.textContent.includes('Brume PDF')")==L"true";
        };
        check(pump(12000,rendered) && current().pdf==file && current().page.url==target,"Render local PDF text");
        check(pageValue(LR"(PDFViewerApplication.l10n.getLanguage()==="fr" &&
            !PDFViewerApplication.pdfViewer.enableScripting &&
            ["Highlight","FreeText","Ink","Stamp","Signature"].every(name => {
                const button = document.getElementById("editor"+name+"Button");
                return button?.offsetWidth && !button.disabled;
            }))")==L"true","French PDF editor tools with document scripts disabled");
        pageValue(L"getSelection().selectAllChildren(document.querySelector('.textLayer span'))");
        check(pump(3000,[&] { return pageValue(L"!!document.querySelector('.highlightButton')")==L"true"; }),
              "Offer a highlight on text selection");
        pageValue(L"document.querySelector('.highlightButton').click()");
        check(pump(3000,[&] { return current().pdfRevision && current().edited; }),"Protect PDF annotations");
        auto original = current().view;
        auto navigation = current().navigation;
        refresh();
        pump(150);
        check(current().navigation==navigation && current().pdfRevision,"Block reload with unsaved edits");
        visit(site.url(46));
        wait(46);
        maintain(true);
        check(tabs.size()==2 && tabs[0]->view==original && tabs[0]->web,"Keep edits while browsing in another tab");
        select(0);
        pageValue(L"document.getElementById('downloadButton').click()");
        check(pump(8000,[&] { return !transfers.empty() && !transfers.front()->operation; }) &&
              !transfers.front()->available && transfers.front()->pdfRevision && current().pdfRevision,
              "Keep PDF edits after cancelling Save As");
        savePath = profileDirectory()/"copy.pdf";
        current().web->CallDevToolsProtocolMethod(L"Input.dispatchKeyEvent",
            LR"({"type":"keyDown","key":"s","code":"KeyS","modifiers":2,"windowsVirtualKeyCode":83})",nullptr);
        current().web->CallDevToolsProtocolMethod(L"Input.dispatchKeyEvent",
            LR"({"type":"keyUp","key":"s","code":"KeyS","modifiers":2,"windowsVirtualKeyCode":83})",nullptr);
        check(pump(8000,[&] { return transfers.size()==2 && transfers.front()->available && !current().pdfRevision; }),
              "Write an annotated PDF copy");
        std::ifstream input(file,std::ios::binary);
        check(std::string(std::istreambuf_iterator<char>(input),{})==document,"Leave the original PDF intact");
        auto path = savePath.wstring();
        COPYDATASTRUCT data{openLinkMessage,DWORD(path.size()*sizeof(wchar_t)),path.data()};
        check(SendMessage(window,WM_COPYDATA,0,LPARAM(&data)) &&
              pump(12000,[&] { return current().pdf==savePath && rendered(); }),"Open saved PDF in running window");
        pageValue(L"PDFViewerApplication.pdfDocument.getPage(1).then(p=>p.getAnnotations())"
                  L".then(a=>window.found=a.some(x=>x.subtype==='Highlight'))");
        check(pump(3000,[&] { return pageValue(L"window.found")==L"true"; }),"Reopen the saved highlight");
        save();
        auto session = loadSession(profileDirectory()/"session.dat");
        check(session.tabs.size()==1 && session.tabs[0].url==site.url(46),"Keep PDF views out of session restore");
        std::puts("PDF launch, highlight, save and reopen passed");
    }

    void checkViewport() {
        auto script = L"Math.abs(innerWidth*devicePixelRatio-"+std::to_wstring(bounds.right)+
            L")<=2 && Math.abs(innerHeight*devicePixelRatio-"+std::to_wstring(bounds.bottom)+L")<=2";
        check(pump(2500,[&] { return pageValue(script.c_str())==L"true"; }),"Page matches the visible viewport");
    }

    void checkPanes(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,900,1200,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        visit(site.url(51));
        wait(51);
        open({site.url(52),{}},true);
        auto firstView = current().view;
        auto initial = pageValue(L"[innerWidth,innerHeight,devicePixelRatio]");
        auto point = MAKELPARAM(std::lround((page.X+page.Width/2)*scale),std::lround((page.GetBottom()-12)*scale));
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,center({tab,1}));
        SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,point);
        SendMessage(window,WM_LBUTTONUP,0,point);
        check(splitVisible() && stacked && panes.size()==2 && current().view==firstView,"Drop a tab at the bottom edge");
        check(pump(10000,[&]{return tabs[1]->pageReady && !tabs[1]->loading;}),"Load a second page in place");
        auto second = tabs[1]->view;
        auto grip = (panes[0].area.bottom+panes[1].area.top)/2;
        SendMessage(content,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(30,grip));
        SendMessage(content,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(30,grip-70));
        SendMessage(content,WM_LBUTTONUP,0,MAKELPARAM(30,grip-70));
        check(panes[0].area.bottom<grip-60 && panes[0].area.bottom<panes[1].area.top,"Resize the clipped regions");
        grip = (panes[0].area.bottom+panes[1].area.top)/2;
        SendMessage(content,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(30,grip));
        SendMessage(content,WM_MOUSEMOVE,MK_RBUTTON,MAKELPARAM(30,grip-42));
        SendMessage(content,WM_RBUTTONUP,0,MAKELPARAM(30,grip-42));
        check(panes[0].offset>0 && panes[1].offset==0,"Pan only the active page");
        command({paneFlip,1});
        select(1);
        checkViewport();
        check(pageValue(L"[innerWidth,innerHeight,devicePixelRatio]")==initial &&
              scriptResult(tabs[0]->web.Get(),L"[innerWidth,innerHeight,devicePixelRatio]")==initial,
              "Preserve the full viewport in each pane");
        visibility(true);
        maintain(true);
        visibility(false);
        check(tabs[0]->view==firstView && tabs[1]->view==second && !tabs[0]->hiddenAt && !tabs[1]->hiddenAt,
              "Keep both controllers across minimize under memory pressure");
        open({site.url(53),{}},true);
        rightClick({tab,2},splitRight);
        check(panes.size()==3 && !stacked && panes[1].area.right<panes[2].area.left,"Three columns");
        check(pump(10000,[&]{return tabs[2]->pageReady;}),"Load a third pane");
        command({paneSwap,0});
        check(panes[1].tab==tabs[0].get(),"Exchange panes");
        move(0,2);
        check(paneIndex(2)==1,"Preserve pane identity after tab reorder");
        close(2);
        check(panes.size()==2 && splitVisible(),"Close an inactive pane");
        soloPane(true);
        check(!splitVisible() && !current().hiddenAt,"Show only the fullscreen document");
        soloPane(false);
        check(splitVisible(),"Restore the group after fullscreen");
        close(prefs.active);
        check(panes.empty() && tabs.size()==1 && !current().hiddenAt,"Expand the remaining page");
        checkViewport();
    }

    void checkSidebar(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        setEco(false);
        visit(site.url(31));
        wait(31);
        pump(650);
        pageValue(L"window.scrollTo(0,830);window.resizes=0;addEventListener('resize',()=>++window.resizes)");
        check(pump(2500,[&]{return current().scrollY==830;}),"Scroll before toggling");
        auto original = current().view;
        auto initial = pageValue(L"innerWidth");
        auto checkEdges = [&] {
            RECT host{}, view{}, clip{};
            GetWindowRect(content,&host);
            MapWindowPoints(HWND_DESKTOP,window,reinterpret_cast<POINT*>(&host),2);
            auto area = pixels(page,scale);
            RECT expected{0,0,area.right-area.left,area.bottom-area.top};
            check(GetWindowRgnBox(content,&clip)>NULLREGION && clip.left==0 &&
                  std::abs(clip.right-expected.right)<=1,"Use the entire page surface");
            check(EqualRect(&host,&area) && SUCCEEDED(current().controller->get_Bounds(&view)) &&
                  EqualRect(&view,&expected),"Match both the host and the browser viewport to the divider");
        };
        auto sample = [](const char* label) {
            std::vector<ProcessSample> parts;
            auto total = measure(&parts);
            std::printf("Sidebar %s: %u processes, %.2f MiB resident, %.2f MiB commit, %.2f MiB host\n",
                        label,total.processes,total.privateMiB,total.committedMiB,parts.front().privateMiB);
        };
        sample("before");
        for (int i=0;i<20;++i) {
            pageValue(L"window.resizes=0");
            bool folding = !prefs.compact;
            auto start = sidebar;
            if (i%2) key('B');
            else click({collapse});
            unsigned frames = 0;
            auto last = start;
            pump(250,[&]{
                check(folding ? sidebar<=last : sidebar>=last,"Monotonic sidebar");
                checkEdges();
                if (sidebar!=last) ++frames;
                last=sidebar;
                return false;
            });
            check(folding ? sidebar==54 : sidebar==std::clamp(std::round(width*.185f),188.f,234.f),
                  "Sidebar endpoint");
            checkViewport();
            check(current().view==original && pageValue(L"Math.round(scrollY)")==L"830","Keep live scrolled view");
            if (!i) std::printf("Sidebar width steps %u\n",frames);
        }
        check(pageValue(L"innerWidth")==initial,"Return to original viewport");
        pump(650);
        sample("after");
        for (int i=0;i<8;++i) {
            key('B');
            pump(35);
        }
        pump(300);
        check(!prefs.compact && pageValue(L"innerWidth")==initial && current().view==original,
              "Rapid reversal restores viewport");
        auto drag = [&](int target, bool loseCapture=false) {
            pageValue(L"window.resizes=0");
            auto start = center({sidebarGrip});
            auto end = MAKELPARAM(std::lround((target-4)*scale),HIWORD(start));
            SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,start);
            check(GetCapture()==window,"Capture the sidebar divider");
            auto startWidth = sidebar;
            auto lastWidth = pageValue(L"innerWidth");
            for (int step=1;step<=18;++step) {
                int x = LOWORD(start)+(LOWORD(end)-LOWORD(start))*step/18;
                SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(x,HIWORD(start)));
                float wanted = startWidth+(x-LOWORD(start))/scale;
                check(pump(500,[&]{return std::abs(sidebar-wanted)<=1;}),"Follow the mouse while held");
                checkEdges();
                if (step%6==0) {
                    checkViewport();
                    auto next = pageValue(L"innerWidth");
                    check(next!=lastWidth && GetCapture()==window,"Reflow the live document before release");
                    lastWidth = next;
                }
            }
            if (loseCapture) ReleaseCapture();
            else SendMessage(window,WM_LBUTTONUP,0,end);
            pump(220);
            checkEdges();
            checkViewport();
            check(current().view==original && pageValue(L"window.resizes>=3 && Math.round(scrollY)===830")==L"true",
                  "Resize without reloading or losing the scroll position");
        };
        drag(318);
        check(std::abs(sidebar-318)<=1 && loadPreferences(profileDirectory()/"preferences.dat").sidebarWidth==sidebar,
              "Remember a custom sidebar width");
        click({togglePane});
        check(pump(550,[&]{return !sidebar;}) && !has({sidebarGrip}) && !has({tab,0}) && !has({add}) &&
              has({togglePane}) && loadPreferences(profileDirectory()/"preferences.dat")[pref::hideSidebar],
              "Hide the entire sidebar and retain a way back");
        checkEdges();
        checkViewport();
        click({togglePane});
        check(pump(550,[&]{return std::abs(sidebar-318)<=1;}) && current().view==original,
              "Restore the preferred width without reloading");
        drag(72,true);
        check(prefs.compact && sidebar==54,"Fold the sidebar from the divider");
        click({togglePane});
        check(pump(550,[&]{return !sidebar;}),"Hide a compact sidebar");
        key('B');
        check(pump(550,[&]{return sidebar==54 && has({sidebarGrip});}) && prefs.compact,
              "Restore icon mode with the keyboard");
        drag(300);
        check(!prefs.compact && std::abs(sidebar-300)<=1,"Expand a collapsed sidebar by dragging");
        auto start = center({sidebarGrip});
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,start);
        for (int w=301;w<=380;++w)
            SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(std::lround((w-4)*scale),HIWORD(start)));
        ReleaseCapture();
        pump(50);
        check(std::abs(sidebar-380)<=1 && GetCapture()!=window,"Flush the last divider position on capture loss");
        checkEdges();
        checkViewport();
        screenshot(960,598,1.25f,L".deps/sidebar-custom.png");
        SendMessage(window,WM_LBUTTONDBLCLK,MK_LBUTTON,center({sidebarGrip}));
        checkViewport();
        check(!options.sidebarWidth && pageValue(L"innerWidth")==initial && current().view==original,
              "Reset the divider without reloading");
        close(prefs.active);
        check(pump(12000,engineStopped),"Stop sidebar test renderer");
    }

    void checkMaximize() {
        BOOL cloak = TRUE;
        check(SUCCEEDED(DwmSetWindowAttribute(window,DWMWA_CLOAK,&cloak,sizeof(cloak))),"Cloak test window");
        SetWindowLongPtr(window,GWL_EXSTYLE,WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
        auto before = bounds;
        auto mode = backdrop;
        POINT edge{};
        RECT maximized{};
        UINT dpi = 0;
        struct Observation {
            Harness* app;
            RECT early;
        } observed{this,{}};
        SUBCLASSPROC observe = [](HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) -> LRESULT {
            auto& target = *reinterpret_cast<Observation*>(data);
            if (msg==WM_SIZE && w!=SIZE_MINIMIZED) target.app->current().controller->get_Bounds(&target.early);
            return DefSubclassProc(hwnd,msg,w,l);
        };
        check(SetWindowSubclass(window,observe,3,DWORD_PTR(&observed)),"Watch Windows resize");
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = info.bmiHeader.biHeight = 1;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* data = nullptr;
        auto dc = CreateCompatibleDC(nullptr);
        auto pixel = CreateDIBSection(dc,&info,DIB_RGB_COLORS,&data,nullptr,0);
        auto old = SelectObject(dc,pixel);
        check(data && old,"Create transition surface");
        for (auto cmd : {SW_MAXIMIZE,SW_RESTORE,SW_MAXIMIZE,SW_RESTORE}) {
            observed.early = {};
            ShowWindow(window,cmd);
            RECT client{}, actual{};
            GetClientRect(window,&client);
            auto area = pixels(page,scale);
            check(bool(IsZoomed(window))==(cmd==SW_MAXIMIZE) && current().pageReady && IsWindowVisible(content),
                  "Keep page visible through a native maximize and restore");
            check(EqualRect(&bounds,&observed.early) && SUCCEEDED(current().controller->get_Bounds(&actual)) &&
                  EqualRect(&actual,&bounds) && area.right-area.left==bounds.right && area.bottom-area.top==bounds.bottom,
                  "WebView uses final geometry on entry to WM_SIZE");
            check(std::lround(width*scale)==client.right && std::lround(height*scale)==client.bottom &&
                  backdrop==mode && !GetUpdateRect(window,nullptr,FALSE),"Paint the final size synchronously");
            checkViewport();
            for (auto hwnd : {window,content}) {
                auto& color = *static_cast<DWORD*>(data);
                color = 0;
                SendMessage(hwnd,WM_ERASEBKGND,WPARAM(dc),0);
                GdiFlush();
                check((color>>24)==255 && (color&255)<60,"Keep exposed glass dark and opaque");
            }
            if (cmd==SW_MAXIMIZE) {
                MONITORINFO info{};
                info.cbSize = sizeof(info);
                check(GetMonitorInfo(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&info) &&
                      client.right==info.rcWork.right-info.rcWork.left && client.bottom==info.rcWork.bottom-info.rcWork.top,
                      "Maximized window fits work area");
                edge = {(info.rcMonitor.left+info.rcMonitor.right)/2,info.rcMonitor.top};
                maximized = bounds;
                dpi = GetDpiForWindow(window);
            } else {
                check(EqualRect(&before,&bounds),"Restore original page size");
                BOOL arrange = FALSE, dock = FALSE;
                SystemParametersInfo(SPI_GETWINARRANGING,0,&arrange,0);
                SystemParametersInfo(SPI_GETDOCKMOVING,0,&dock,0);
                previewSnap(edge);
                if (arrange && dock && dpi==GetDpiForWindow(window))
                    check(EqualRect(&maximized,&bounds),"Top-edge preview matches the maximized viewport");
                previewSnap({edge.x,edge.y+100});
                check(EqualRect(&before,&bounds),"Leaving the snap edge restores the page");
                previewSnap(edge);
                SendMessage(window,WM_EXITSIZEMOVE,0,0);
                check(pump(1000,[&] {return EqualRect(&before,&bounds);}),"Canceled snap restores the page");
            }
        }
        SelectObject(dc,old);
        DeleteObject(pixel);
        DeleteDC(dc);
        RemoveWindowSubclass(window,observe,3);
        ShowWindow(window,SW_HIDE);
        std::puts("Native maximize, restore, early WebView sizing and immediate repaint passed");
    }

    void checkSuggestions(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        auto press = [&](UINT code) {
            MSG m{};
            m.hwnd = edit;
            m.message = WM_KEYDOWN;
            m.wParam = code;
            check(translate(m),"Handle address suggestion key");
        };
        auto input = [&] {
            wchar_t value[256]{};
            GetWindowText(edit,value,std::size(value));
            return std::wstring(value);
        };
        click({location});
        SetWindowText(edit,L"https://www.youtube.com/vidéo   ");
        SendMessage(edit,EM_SETSEL,GetWindowTextLength(edit),-1);
        check(dispatchShortcut(VK_BACK,false,true,false,false),"Handle Ctrl+Backspace in the address bar");
        SendMessage(edit,WM_CHAR,0x7f,0);
        check(input()==L"https://www.youtube.com/","Erase one word without inserting a control character");
        SendMessage(edit,WM_UNDO,0,0);
        check(input()==L"https://www.youtube.com/vidéo   ","Word deletion supports undo");
        SendMessage(edit,EM_SETSEL,8,12);
        check(dispatchShortcut(VK_BACK,false,true,false,false) && input()==L"https://youtube.com/vidéo   ",
              "Erase only the selection");
        check(dispatchShortcut(VK_DELETE,false,true,false,false) && input()==L"https://.com/vidéo   ",
              "Ctrl+Delete erases the following word up to punctuation");
        command({focus});
        options[pref::record] = 1;
        library.remember({address(L"concert tickets",1),L"Results"},false);
        library.remember({address(L"concert dates"),L"Results"},false);
        library.remember({site.url(37),L"Local example"},true);
        library.remember({site.url(39),L"Écouter les albums de jazz"},false);
        click({location});
        check(suggestions.hwnd && suggestions.rows.size()==3 && suggestions.rows[0].title==L"concert dates" &&
              suggestions.rows[1].title==L"concert tickets","Show recent searches first");
        RECT r{};
        GetWindowRect(suggestions.hwnd,&r);
        MapWindowPoints(HWND_DESKTOP,window,reinterpret_cast<POINT*>(&r),2);
        auto expected = pixels(urlBox,scale);
        check(r.left==expected.left && r.right==expected.right && r.top==expected.bottom+std::lround(4*scale) &&
              r.bottom-r.top==std::lround((3*urlBox.Height+8)*scale),"Compact popup aligned with the address bar");
        auto hovered = MAKELPARAM(std::lround(24*scale),std::lround((4+2.5f*urlBox.Height)*scale));
        SendMessage(suggestions.hwnd,WM_MOUSEMOVE,0,hovered);
        press(VK_DOWN);
        SendMessage(suggestions.hwnd,WM_MOUSEMOVE,0,hovered);
        check(suggestions.selected==0 && suggestions.hover<0,"Ignore synthetic mouse moves during keyboard selection");
        press(VK_DOWN);
        press(VK_TAB);
        check(input()==L"concert tickets" && editing==location,"Complete a recent search without submitting");
        SetWindowText(edit,L"jazz ecou");
        check(suggestions.rows[0].url==site.url(39),"Find history by partial words in any order without accents");
        SetWindowText(edit,L"you mus");
        check(suggestions.rows[0].url==L"https://music.youtube.com/","Rank a relevant multi-word site first");
        SetWindowText(edit,L"youtbe");
        check(suggestions.rows[0].url==L"https://www.youtube.com/","Tolerate a missing letter");
        check(!options[pref::googleSuggestions],"Keep typed searches local by default");
        options[pref::googleSuggestions] = 1;
        auto reply = [&](const wchar_t* query) {
            std::promise<std::vector<std::wstring>> result;
            result.set_value({L"recette tarte aux pommes",L"recette tarte tatin"});
            suggestions.requested = query;
            suggestions.predictions = result.get_future();
            SendMessage(window,WM_TIMER,suggestionTimer,0);
        };
        SetWindowText(edit,L"recette tarte");
        reply(L"recette tarte");
        check(suggestions.rows[0].title==L"recette tarte aux pommes" && suggestions.rows.size()==3 &&
              input()==L"recette tarte","Blend predictions with the typed query without changing the address");
        SetWindowText(edit,L"concert");
        press(VK_DOWN);
        reply(L"recette tarte");
        check(suggestions.selected==0 && suggestions.rows[0].title==L"concert dates",
              "Preserve selection when a stale prediction arrives");
        suggestions.predictions = {};
        for (auto text : {L"name@example.org",L"https://example.org/",L"localhost:8080",L"example.org/path"}) {
            SetWindowText(edit,text);
            SendMessage(window,WM_TIMER,suggestionTimer,0);
            check(!suggestions.predictions.valid(),"Keep addresses out of the prediction service");
        }
        options[pref::googleSuggestions] = 0;
        SetWindowText(edit,L"");
        for (auto c : std::wstring_view(L"you")) SendMessage(edit,WM_CHAR,c,1);
        DWORD start=0,end=0;
        SendMessage(edit,EM_GETSEL,WPARAM(&start),LPARAM(&end));
        check(input()==L"youtube.com" && start==3 && end==11 && suggestions.rows.size()==3 &&
              suggestions.rows[0].url==L"https://www.youtube.com/" &&
              suggestions.rows[1].url==L"https://music.youtube.com/","Offer YouTube and YouTube Music with a replaceable suffix");
        press(VK_DOWN);
        GetClientRect(suggestions.hwnd,&r);
        Bitmap view(r.right,r.bottom,PixelFormat32bppRGB);
        {
            Graphics g(&view);
            auto dc = g.GetHDC();
            SendMessage(suggestions.hwnd,WM_PRINTCLIENT,WPARAM(dc),0);
            g.ReleaseHDC(dc);
        }
        CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
        check(view.Save(L".deps/suggestions.png",&png,nullptr)==Ok,"Suggestions preview");
        Color centerPixel, rim;
        int mid = std::lround((4+1.5f*urlBox.Height)*scale);
        view.GetPixel(std::lround(20*scale),mid,&centerPixel);
        view.GetPixel(std::lround(16*scale),mid,&rim);
        check(centerPixel.GetGreen()>140 && rim.GetRed()>180 && rim.GetGreen()<100,"Built-in YouTube Music logo");
        auto saved = std::make_shared<Bitmap>(32,32,PixelFormat32bppPARGB);
        icons[L"https://music.youtube.com/watch?v=1"] = saved;
        check(suggestionIcon(suggestions.rows[1].url)==saved && !suggestionIcon(suggestions.rows[0].url) &&
              !suggestionIcon(L"https://music.youtube.com.example.org/"),"Reuse favicons only within the same site");
        icons.erase(L"https://music.youtube.com/watch?v=1");
        SendMessage(edit,WM_CHAR,'r',1);
        check(input()==L"your","Typing replaces the suggested suffix");
        SetWindowText(edit,L"https://unseen.example.org/");
        check(!suggestions.hwnd,"Hide empty results");
        SetWindowText(edit,L"local ex");
        check(suggestions.hwnd && suggestions.rows[0].url==site.url(37),"Resume suggestions after no matches");
        auto at = MAKELPARAM(std::lround(22*scale),std::lround(18*scale));
        POINT pt{LOWORD(at),HIWORD(at)};
        ClientToScreen(suggestions.hwnd,&pt);
        check(SendMessage(suggestions.hwnd,WM_NCHITTEST,0,MAKELPARAM(pt.x,pt.y))==HTCLIENT,
              "Accept pointer events on the suggestion popup");
        SendMessage(suggestions.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,at);
        SendMessage(suggestions.hwnd,WM_LBUTTONUP,0,at);
        wait(37);
        check(editing==none && !suggestions.hwnd,"Navigate by clicking a suggestion");
        library.remember({site.url(38),L"Another example"},true);
        key('L');
        SetWindowText(edit,L"another ex");
        SendMessage(suggestions.hwnd,WM_MOUSEMOVE,0,MAKELPARAM(30,48));
        press(VK_DOWN);
        SendMessage(suggestions.hwnd,WM_MOUSEMOVE,0,MAKELPARAM(30,48));
        press(VK_RETURN);
        wait(38);
        check(editing==none && !suggestions.hwnd,"Navigate with the keyboard");
        options[pref::record] = 0;
        key('L');
        SetWindowText(edit,L"concert");
        check(suggestions.rows.size()==1 && suggestions.rows.front().title==L"concert","Respect disabled history");
        press(VK_ESCAPE);
        check(!suggestions.hwnd && editing==none,"Escape dismisses suggestions");
        options[pref::record] = 1;
        check(library.erase(false,{}),"Clear search history");
        key('L');
        SetWindowText(edit,L"concert");
        check(suggestions.rows.size()==1,"Cleared history stays cleared");
        SendMessage(window,WM_ACTIVATEAPP,FALSE,0);
        check(!suggestions.hwnd,"Dismiss on app switch");
        ShowWindow(window,SW_HIDE);
        std::puts("Compact address suggestions, completion, history and navigation passed");
    }

    void checkAddressDismissal() {
        using enum Action;
        auto url = current().page.url;
        auto selectAddress = [&] {
            click({location});
            SetWindowText(edit,L"unsubmitted");
            SendMessage(edit,EM_SETSEL,0,-1);
            check(editing==location && IsWindowVisible(edit),"Address editor is visible");
        };
        auto dismissed = [&] {
            check(editing==none && !suggestions.hwnd && !IsWindowVisible(edit) && GetFocus()!=edit && current().page.url==url,
                  "Dismiss the address selection without navigating");
        };
        UINT command = 0;
        SUBCLASSPROC capture = [](HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) -> LRESULT {
            if (msg==WM_SYSCOMMAND) {
                *reinterpret_cast<UINT*>(data) = w & 0xfff0;
                return 0;
            }
            return DefSubclassProc(hwnd,msg,w,l);
        };
        check(SetWindowSubclass(window,capture,4,DWORD_PTR(&command)),"Watch caption commands");
        auto caption = [&](float x, float y, UINT msg) {
            selectAddress();
            POINT point{std::lround(x*scale),std::lround(y*scale)};
            ClientToScreen(window,&point);
            auto at = MAKELPARAM(point.x,point.y);
            auto hit = SendMessage(window,WM_NCHITTEST,0,at);
            check(hit==HTCAPTION,"Empty browser space is draggable");
            command = 0;
            SendMessage(window,msg,hit,at);
            dismissed();
            check(command==(msg==WM_NCLBUTTONDOWN ? SC_MOVE : SC_MAXIMIZE),"Preserve native caption behavior");
        };
        caption(width-64,page.Y-2,WM_NCLBUTTONDOWN);
        caption(24,height-100,WM_NCLBUTTONDOWN);
        caption(width-64,page.Y-2,WM_NCLBUTTONDBLCLK);
        RemoveWindowSubclass(window,capture,4);
        selectAddress();
        SendMessage(window,WM_PARENTNOTIFY,WM_LBUTTONDOWN,center({location}));
        check(editing==location,"Click inside the address retains editing");
        auto at = MAKELPARAM(std::lround((page.X+40)*scale),std::lround((page.Y+50)*scale));
        if (current().pageReady) SendMessage(window,WM_PARENTNOTIFY,WM_LBUTTONDOWN,at);
        else {
            SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,at);
            SendMessage(window,WM_LBUTTONUP,0,at);
        }
        dismissed();
        std::puts("Address dismissal on empty chrome and page, caption drag and double-click passed");
    }

    std::filesystem::path savePath, suggestedPath;
    std::filesystem::path chooseDownload(const std::filesystem::path& suggested) override {
        suggestedPath = suggested;
        return savePath;
    }

    void download(const wchar_t* path) {
        std::wstring script = L"const a=document.createElement('a');a.href='/files/";
        script = L"(()=>{"+script+path+L"';document.body.appendChild(a);a.click();a.remove()})()";
        check(SUCCEEDED(current().web->ExecuteScript(script.c_str(),nullptr)),"Start download");
    }

    void checkDownloads(TestSite& site, const std::filesystem::path& folder) {
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        auto preview = [&](const wchar_t* name) {
            RECT r{};
            auto popup = toolbarMenu.hwnd;
            check(popup && GetClientRect(popup,&r) && r.right>0 && r.bottom>0,"Download panel visible");
            Bitmap view(r.right,r.bottom,PixelFormat32bppRGB);
            {
                Graphics g(&view);
                auto dc = g.GetHDC();
                SendMessage(popup,WM_PRINTCLIENT,WPARAM(dc),0);
                g.ReleaseHDC(dc);
            }
            CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
            check(view.Save(name,&png,nullptr)==Ok,"Download preview");
        };
        checkAddressDismissal();
        key('J');
        preview(L".deps/downloads-empty.png");
        SendMessage(toolbarMenu.hwnd,WM_KEYDOWN,VK_ESCAPE,0);
        check(!toolbarMenu.hwnd,"Close downloads with Escape");
        visit(site.url(12));
        wait(12);
        checkAddressDismissal();
        auto url = current().page.url;
        current().page.url = L"https://www.example.org/watch?v=demoVideo01";
        screenshot(1280,820,1,L".deps/address.png",1120,40);
        screenshot(1600,1025,1.25f,L".deps/address-125.png",1400,50);
        screenshot(1920,1230,1.5f,L".deps/address-150.png",1680,60);
        current().page.url = url;
        auto destination = folder/"incoming";
        auto web = QUERY(current().web.Get(),ICoreWebView2_13);
        ComPtr<ICoreWebView2Profile> profile;
        check(std::filesystem::create_directory(destination) && web && SUCCEEDED(web->get_Profile(&profile)) &&
              SUCCEEDED(profile->put_DefaultDownloadFolderPath(destination.c_str())),"Use isolated downloads");
        options.destination = destination.wstring();
        auto source = folder/L"Renamed notes.txt";
        savePath = source;
        download(L"file");
        check(pump(12000,[&] { return transfers.size()==1 && !transfers[0]->operation; }),"Receive download");
        auto item = transfers.front();
        check(suggestedPath==destination/L"Notes de voyage.txt" && !std::filesystem::exists(suggestedPath),
              "Ask for the save location by default and respect a renamed file outside Downloads");
        savePath.clear();
        options[pref::askPath] = 0;
        options[pref::showDownloads] = 0;
        check(item->file.path==source && item->file.bytes==12500 && item->canCopy() &&
              !current().downloads && library.recentDownloads().size()==1,"Remember completed file");
        BOOL dialogOpen = TRUE;
        auto dialog = QUERY(current().web.Get(),ICoreWebView2_9);
        auto visible = [&] { return SUCCEEDED(dialog->get_IsDefaultDownloadDialogOpen(&dialogOpen)) && dialogOpen; };
        check(dialog && pump(3000,visible) && SUCCEEDED(dialog->CloseDefaultDownloadDialog()) &&
              pump(2000,[&] { return !visible(); }),"Show download details for an ordinary file");
        if (!toolbarMenu.hwnd) click({Action::downloads});
        preview(L".deps/downloads.png");
        auto data = item->dragData();
        FORMATETC type{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
        STGMEDIUM medium{};
        check(data && SUCCEEDED(data->GetData(&type,&medium)),"Shell file drag payload");
        wchar_t path[1024]{};
        DragQueryFile(HDROP(medium.hGlobal),0,path,std::size(path));
        ReleaseStgMedium(&medium);
        auto target = folder/L"drop";
        ComPtr<IShellItem> dir;
        ComPtr<IDropTarget> drop;
        check(std::filesystem::equivalent(source,path),"Drag the downloaded file");
        check(std::filesystem::create_directory(target) &&
              SUCCEEDED(SHCreateItemFromParsingName(target.c_str(),nullptr,IID_PPV_ARGS(&dir))),"Open the drop folder");
        check(SUCCEEDED(dir->BindToHandler(nullptr,BHID_SFUIObject,IID_PPV_ARGS(&drop))),"Create a folder drop target");
        POINTL point{-25000,-25000};
        DWORD effect = DROPEFFECT_COPY;
        check(SUCCEEDED(drop->DragEnter(data.Get(),MK_LBUTTON,point,&effect)) && (effect&DROPEFFECT_COPY),
              "Windows accepts the file as a copy");
        effect = DROPEFFECT_COPY;
        check(SUCCEEDED(drop->Drop(data.Get(),0,point,&effect)) &&
              pump(2000,[&] { return std::filesystem::exists(target/source.filename()); }) &&
              std::filesystem::file_size(target/source.filename())==12500 && std::filesystem::file_size(source)==12500,
              "Drop the file into a Windows folder and preserve the original");
        auto view = current().view;
        current().web->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent",
            LR"({"type":"mousePressed","x":26,"y":20,"button":"left","buttons":1,"clickCount":1})",nullptr);
        current().web->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent",
            LR"({"type":"mouseReleased","x":26,"y":20,"button":"left","buttons":0,"clickCount":1})",nullptr);
        check(pump(10000,[&] { return transfers.size()==2 && transfers[0]->available; }) &&
              current().view==view && transfers[0]->file.path.filename().wstring().starts_with(L"Guide") &&
              transfers[1]==item && library.recentDownloads().size()==2,"Second download from the same tab");
        open({site.url(13),{}});
        wait(13);
        key('J');
        download(L"slow");
        check(pump(10000,[&] { return transfers.size()==3; }),"Receive download from another tab");
        check(pump(5000,[&] { return current().downloads==1 && transfers[0]->file.bytes>0; }),"Download progress");
        check(pump(500,[&] { return toolbarMenu.rows==3; }),"Update visible download menu");
        dialog = QUERY(current().web.Get(),ICoreWebView2_9);
        check(dialog && pump(500,[&] { return !current().hideDownloadDialog && !visible(); }),
              "Respect the setting to hide the initial download panel");
        check(!transfers[0]->dragData() && current().protectedPage(),"Block partial file drags and protect source tab");
        preview(L".deps/downloads-progress.png");
        auto slow = transfers[0];
        check(SUCCEEDED(slow->operation->Pause()) && pump(2000,[&] { return slow->paused; }) &&
              slow->operation && current().downloads==1,"Keep paused downloads active");
        check(SUCCEEDED(slow->operation->Resume()) && pump(2000,[&] { return !slow->paused; }),"Resume the download");
        auto cancel = MAKELPARAM(std::lround((toolbarMenu.width-37)*scale),
                                 std::lround((toolbarMenu.header+toolbarMenu.row/2)*scale));
        SendMessage(toolbarMenu.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,cancel);
        SendMessage(toolbarMenu.hwnd,WM_LBUTTONUP,0,cancel);
        check(pump(5000,[&] { return !current().downloads && !transfers[0]->operation; }) &&
              !transfers[0]->error.empty() && !transfers[0]->dragData() && library.recentDownloads().size()==2,
              "Cancel an active file without adding it to history");
        key('J');
        check(!toolbarMenu.hwnd,"Toggle downloads");
        options[pref::askPath] = 1;
        options[pref::showDownloads] = 1;
        open({site.url(14),{}});
        wait(14);
        download(L"file");
        check(pump(8000,[&] { return transfers.size()==4 && !transfers[0]->operation && !current().downloads; }) &&
              !transfers[0]->available && library.recentDownloads().size()==2,"Cancel save prompt and release download");
        auto checkDetails = [&](int page,const wchar_t* route,const wchar_t* filename) {
            open({site.url(page),{}});
            wait(page);
            savePath = folder/filename;
            suggestedPath.clear();
            dialog = QUERY(current().web.Get(),ICoreWebView2_9);
            download(route);
            check(dialog && pump(8000,visible) && suggestedPath.parent_path()==destination &&
                  transfers[0]->file.path==savePath && !toolbarMenu.hwnd,"Show native download details after Save As");
            auto pending = transfers[0];
            check(SUCCEEDED(dialog->CloseDefaultDownloadDialog()) && pump(2000,[&]{return !visible();}),
                  "Dismiss the native download dialog");
            key('J');
            auto details = MAKELPARAM(std::lround(120*scale),std::lround((toolbarMenu.header+toolbarMenu.row/2)*scale));
            SendMessage(toolbarMenu.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,details);
            SendMessage(toolbarMenu.hwnd,WM_LBUTTONUP,0,details);
            check(!toolbarMenu.hwnd && pump(2000,visible) && pending->operation,
                  "Reopen the native panel without cancelling the transfer");
            check(SUCCEEDED(pending->operation->Cancel()) &&
                  pump(5000,[&]{return !current().downloads && !pending->operation;}),"Cancel a pending download");
            check(!pending->available && library.recentDownloads().size()==2 &&
                  pump(3000,[&]{return !std::filesystem::exists(savePath);}),"Discard the cancelled file");
            dialog->CloseDefaultDownloadDialog();
        };
        checkDetails(15,L"program",L"Program.exe");
        checkDetails(16,L"installer",L"Package.msi");
        checkDetails(17,L"archive",L"Package.zip");
        checkMaximize();
        std::puts("WebView downloads, progress, cancellation and shell copy payload passed");
    }

    void checkDownloadRestore(const std::filesystem::path& folder) {
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        key('J');
        check(transfers.size()==2 && transfers[0]->available && transfers[0]->file.path.filename().wstring().starts_with(L"Guide"),
              "Restore only completed downloads with latest first");
        auto item = transfers.front();
        auto original = item->file.path;
        item->file.path = folder/L"missing.txt";
        check(!item->dragData(),"Reject missing downloads");
        item->file.path = original;
        ++item->file.bytes;
        check(!item->dragData(),"Reject a download whose size has changed");
        --item->file.bytes;
        auto clear = MAKELPARAM(std::lround((toolbarMenu.width-55)*scale),
                                std::lround((toolbarMenu.height()-22)*scale));
        SendMessage(toolbarMenu.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,clear);
        SendMessage(toolbarMenu.hwnd,WM_LBUTTONUP,0,clear);
        check(transfers.empty() && library.recentDownloads().empty() && std::filesystem::exists(original),
              "Clear the list without deleting files");
        std::puts("Download history restore, missing files and clear passed");
    }

    void checkDownloadReview(TestSite& site) {
        open({site.url(18),{}});
        wait(18);
        options[pref::showDownloads] = 0;
        savePath = profileDirectory()/L"Review.exe";
        download(L"program");
        check(pump(8000,[&] { return !transfers.empty() && transfers[0]->file.path==savePath; }),
              "Choose a destination with the download panel disabled");
        auto item = transfers.front();
        check(pump(8000,[&] { return !item->operation || item->file.bytes==12500; }),"Receive the last byte");
        maintain();
        if (item->operation) {
            auto dialog = QUERY(current().web.Get(),ICoreWebView2_9);
            BOOL visible = TRUE;
            check(dialog && SUCCEEDED(dialog->get_IsDefaultDownloadDialogOpen(&visible)) && !visible &&
                  !item->canCopy() && library.recentDownloads().empty(),"Keep pending files out of history at 100 percent");
            key('J');
            SendMessage(toolbarMenu.hwnd,WM_KEYDOWN,VK_DOWN,0);
            SendMessage(toolbarMenu.hwnd,WM_KEYDOWN,VK_RETURN,0);
            check(pump(3000,[&] {
                return !item->operation || (SUCCEEDED(dialog->get_IsDefaultDownloadDialogOpen(&visible)) && visible);
            }),"Reopen a pending review even with automatic display disabled");
            if (item->operation) {
                check(SUCCEEDED(item->operation->Cancel()) && pump(5000,[&]{return !item->operation;}) &&
                      !item->available && !current().downloads,"Cancel a review after all bytes arrived");
                return;
            }
        }
        check(!current().downloads && item->canCopy() && item->file.bytes==12500,"Complete an accepted download");
    }

    void checkDownloadAfterClose(TestSite& site) {
        open({site.url(26),{}});
        wait(26);
        savePath = profileDirectory()/L"Background.txt";
        download(L"slow");
        check(pump(8000,[&] { return current().downloads && transfers.front()->file.bytes>0; }),"Start background download");
        auto item = transfers.front();
        auto count = tabs.size();
        key('W');
        check(tabs.size()==count-1 && pump(8000,[&] { return !item->operation; }) && !item->source &&
              item->file.path==savePath && item->file.bytes==12500 && item->canCopy(),
              "Finish the download after closing its source tab");
        std::puts("Download review and source tab closure passed");
    }

    LPARAM playerPoint(Target target) {
        for (auto& c : floating.controls) if (c.target==target) {
            auto b = pixels(c.box,floating.factor);
            return MAKELPARAM((b.left+b.right)/2,(b.top+b.bottom)/2);
        }
        throw std::runtime_error("Missing floating control");
    }

    void playerClick(Target target) {
        auto point = playerPoint(target);
        auto hwnd = floating.hwnd;
        SendMessage(hwnd,WM_LBUTTONDOWN,MK_LBUTTON,point);
        SendMessage(hwnd,WM_LBUTTONUP,0,point);
    }

    void pullPlayer(int id) {
        using enum Action;
        auto start = center({mediaOpen,id});
        auto outside = MAKELPARAM(-220,260);
        int height = HIWORD(center({mediaToggle,id}))-HIWORD(center({mediaGrip,id}));
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,start);
        SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,outside);
        SendMessage(window,WM_LBUTTONUP,0,outside);
        check(floating.active() && !floating.moving && !has({mediaOpen,id}) && IsWindowVisible(floating.hwnd) &&
              !GetWindow(floating.hwnd,GW_OWNER) && GetCapture()!=window,"Detach one independent player by dragging its cover");
        check(std::abs(int(HIWORD(playerPoint({mediaToggle,id})))-int(HIWORD(playerPoint({mediaGrip,id})))-height)<=1,
              "Preserve the player layout");
        RECT area{};
        GetWindowRect(floating.hwnd,&area);
        check(area.right-area.left==floating.size.cx && area.bottom-area.top==floating.size.cy &&
              floating.size.cx>100 && floating.size.cy>100,"Show the floating player at its original size");
    }

    void checkFloatingPlayer(Tab& source,int id) {
        using enum Action;
        auto active = current().view;
        pullPlayer(id);
        auto size = floating.size;
        auto hwnd = floating.hwnd;
        RECT area{};
        GetWindowRect(hwnd,&area);
        auto dpi = GetDpiForWindow(hwnd);
        auto larger = MulDiv(dpi,3,2);
        SendMessage(hwnd,WM_DPICHANGED,MAKEWPARAM(larger,larger),LPARAM(&area));
        check(pump(550,[&]{return std::abs(floating.size.cx-size.cx*1.5f)<=1 &&
                                      std::abs(floating.size.cy-size.cy*1.5f)<=1;}),
              "Preserve the logical footprint on a denser display");
        SendMessage(hwnd,WM_DPICHANGED,MAKEWPARAM(dpi,dpi),LPARAM(&area));
        check(pump(550,[&]{return floating.size.cx==size.cx && floating.size.cy==size.cy;}),
              "Restore the original pixel dimensions on return");
        SendMessage(window,WM_SIZE,SIZE_MINIMIZED,0);
        playerClick({mediaToggle,id});
        check(pump(3000,[&]{return source.media.pausedAt && floating.active();}),"Pause from the desktop while minimized");
        playerClick({mediaToggle,id});
        check(pump(3000,[&]{return !source.media.pausedAt;}),"Resume from the floating controls");
        SendMessage(window,WM_SIZE,SIZE_RESTORED,0);
        click({togglePane});
        check(pump(600,[&]{return sidebar==0;}) && floating.active() && floating.size.cx==size.cx &&
              floating.size.cy==size.cy,"Keep the detached size when hiding the sidebar");
        playerClick({mediaDismiss,id});
        check(pump(1000,[&]{return !floating.hwnd && has({mediaToggle,id}) && has({sidebarGrip});}) &&
              !source.media.dismissed && !source.media.pausedAt,"Return to the hidden sidebar without stopping playback");
        pullPlayer(id);
        hwnd = floating.hwnd;
        auto grip = playerPoint({mediaGrip,id});
        SendMessage(hwnd,WM_LBUTTONDOWN,MK_LBUTTON,grip);
        POINT dest{375,310};
        ClientToScreen(window,&dest);
        auto move = dest;
        ScreenToClient(hwnd,&move);
        SendMessage(hwnd,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(move.x,move.y));
        ScreenToClient(hwnd,&dest);
        SendMessage(hwnd,WM_LBUTTONUP,0,MAKELPARAM(dest.x,dest.y));
        check(pump(1000,[&]{return !IsWindow(hwnd) && has({mediaToggle,id});}) &&
              current().view==active && !source.media.dismissed,"Drop the player back without switching tabs");
        auto handle = center({mediaGrip,id});
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,handle);
        SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(-120,HIWORD(handle)));
        check(floating.active() && floating.moving,"Pull the resize handle sideways to detach");
        ReleaseCapture();
        check(pump(1000,[&]{return !floating.hwnd && has({mediaGrip,id});}),
              "Cancel a detached drag cleanly after losing capture");
    }

    void checkPlayerMotion(int id, int initial) {
        using enum Action;
        auto start = center({mediaGrip,id});
        auto saved = loadPreferences(profileDirectory()/"preferences.dat").playerHeight;
        rememberVolume(options.mediaVolume);
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,start);
        auto moveTo = [&](int size) {
            int y = HIWORD(start)+std::lround((initial-size)*scale);
            SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(LOWORD(start),y));
            check(pump(500,[&]{return std::abs(int(HIWORD(center({mediaGrip,id})))-y)<=1;}),
                  "Follow the player grip in both directions while held");
            check(GetCapture()==window && has({mediaToggle,id}),"Keep the transport available during a drag");
            return center({mediaToggle,id});
        };
        auto small = moveTo(56);
        auto middle = moveTo(91);
        auto expanded = moveTo(104);
        check(LOWORD(small)>LOWORD(middle) && LOWORD(middle)>LOWORD(expanded),
              "Move the playback controls continuously");
        check(moveTo(91)==middle && moveTo(56)==small,"Reverse the player without jumping");
        if (initial==56) {
            for (int h : {115,139,161,182,201,234,217,188,153,119}) moveTo(h);
        } else {
            moveTo(121);
            check(has({mediaVolume,id}),"Reveal volume as the player grows");
            moveTo(89);
            check(!has({mediaVolume,id}),"Remove hidden volume targets");
        }
        moveTo(97);
        SendMessage(window,WM_TIMER,saveTimer,0);
        check(GetCapture()==window && loadPreferences(profileDirectory()/"preferences.dat").playerHeight==saved,
              "Do not persist intermediate player heights with pending volume changes");
        ReleaseCapture();
        check(std::abs(loadPreferences(profileDirectory()/"preferences.dat").playerHeight-97)<=1,
              "Save a partial height on capture loss");
        SendMessage(window,WM_LBUTTONDBLCLK,MK_LBUTTON,center({mediaGrip,id}));
        check(!options.playerHeight && center({mediaGrip,id})==start,"Restore automatic player height");
    }

    void checkMedia(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        prefs.limit = 1;
        visit(site.url(85));
        wait(85);
        auto play = [&](Tab& source) {
            auto start = LR"JS((() => {
                const location = new URL('https://www.youtube.com/watch?v=firstSong01');
                window.thumbnails = [];
                function Image() {
                    const image = new window.Image();
                    Object.defineProperty(image,'src',{set(url) {
                        thumbnails.push(url);
                        const canvas = document.createElement('canvas');
                        const ctx = canvas.getContext('2d');
                        ctx.fillStyle = url.includes('firstSong01') ? '#ff1144' : '#2244ff';
                        ctx.fillRect(0,0,canvas.width,canvas.height);
                        image.setAttribute('src',canvas.toDataURL());
                    }});
                    return image;
                }
                window.changeVideo = () => {
                    location.href = 'https://www.youtube.com/shorts/nextVideo02';
                    document.querySelector('#movie_player').id = 'shorts-player';
                    document.dispatchEvent(new Event('yt-navigate-finish'));
                };
            )JS"+mediaScript()+LR"JS(
                const canvas = document.createElement('canvas');
                canvas.width = 320;
                canvas.height = 180;
                const c = canvas.getContext('2d');
                const render = () => {
                    c.fillStyle = '#294258';
                    c.fillRect(0,0,320,180);
                    c.fillStyle = '#ffc097';
                    c.beginPath();
                    c.arc(160,84,38,0,2*Math.PI);
                    c.fill();
                };
                const container = document.body.appendChild(document.createElement('div'));
                container.id = 'movie_player';
                const video = container.appendChild(document.createElement('video'));
                video.className = 'html5-main-video';
                video.muted = true;
                video.srcObject = canvas.captureStream(10);
                navigator.mediaSession.metadata = new MediaMetadata({title:'Afterglow', artist:'North Coast'});
                navigator.mediaSession.setActionHandler('nexttrack',() => {
                    navigator.mediaSession.metadata.title = 'Second track';
                });
                setInterval(render,150);
                render();
                video.play();
            })())JS";
            scriptResult(source.web.Get(),start.c_str());
            check(pump(7000,[&] { return source.media.title==L"Afterglow" && source.media.preview &&
                                         has({mediaToggle,int(source.view)}); }),"Show the video thumbnail and title");
        };
        auto& original = current();
        int id = int(original.view);
        play(original);
        auto thumbnail = original.media.preview;
        Gdiplus::Color color;
        check(thumbnail->GetPixel(64,36,&color)==Gdiplus::Ok && color.GetR()==255 &&
              pageValue(L"thumbnails[0]")==LR"("https://i.ytimg.com/vi/firstSong01/mqdefault.jpg")",
              "Use the video thumbnail instead of the current frame");
        open({site.url(86),{}});
        wait(86);
        check(loaded()==2 && playingTab()==0,"Keep background media alive");
        pageValue(LR"JS(
            window.banner = document.body.appendChild(document.createElement('video'));
            banner.loop = banner.muted = banner.autoplay = true;
            banner.srcObject = document.createElement('canvas').captureStream(5);
            banner.play();
            navigator.mediaSession.metadata = new MediaMetadata({title:'Landing page',artist:'Example'});
            navigator.mediaSession.playbackState = 'playing';
            navigator.mediaSession.setActionHandler('nexttrack',()=>{});
        )JS");
        auto ignored = [&](int ms) {
            return !pump(ms,[&]{return current().media.order || playingTab()!=0;});
        };
        check(ignored(350),"Muted autoplay and metadata cannot replace the playing song");
        pageValue(LR"JS(
            banner.muted = false;
            window.chime = document.body.appendChild(document.createElement('audio'));
            Object.defineProperties(chime,{duration:{value:.3},paused:{value:false}});
            chime.dispatchEvent(new Event('playing'));
        )JS");
        current().web->PostWebMessageAsString(L"brume:media:audible");
        check(ignored(1400),"Ignore incidental videos, short alerts and tab audio without a music player");
        current().web->PostWebMessageAsString(L"brume:media:silent");
        pageValue(L"banner.pause(); banner.remove(); chime.remove(); navigator.mediaSession.metadata=null");
        std::puts("Decorative video, notification audio and unrelated media metadata ignored");
        checkFloatingPlayer(original,id);
        checkPlayerMotion(id,130);
        screenshot(1280,820,1,L".deps/player.png");
        screenshot(955,598,1.25f,L".deps/player-small.png");
        click({mediaVolume,id});
        check(pump(2000,[&] {
            return scriptResult(original.web.Get(),L"Math.round(document.querySelector('video').volume*100)")==L"50";
        }),"Set volume on the background element");
        auto point = center({mediaVolume,id});
        for (auto& control : controls) {
            if (control.target!=Target{mediaVolume,id}) continue;
            auto track = pixels(control.box,scale);
            SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,point);
            for (int x=track.left; x<track.right; x+=4)
                SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(x,HIWORD(point)));
            SendMessage(window,WM_LBUTTONUP,0,MAKELPARAM(track.left+(track.right-track.left)*82/100,HIWORD(point)));
            break;
        }
        int level = original.media.volume;
        check(std::abs(level-82)<=1,"Use final volume position on mouse release");
        check(pump(4000,[&] {
            check(original.media.volume==level,"Ignore obsolete volume reports");
            return !original.media.pendingUntil;
        }),"Acknowledge the latest volume");
        check(scriptResult(original.web.Get(),L"Math.round(document.querySelector('video').volume*100)")==
              std::to_wstring(level),"Apply the final drag value to the media");
        POINT wheel{LOWORD(point),HIWORD(point)};
        ClientToScreen(window,&wheel);
        scriptResult(original.web.Get(),LR"(window.levels=[];document.querySelector('video')
            .addEventListener('volumechange',e=>levels.push(e.target.volume)))");
        for (int i=0;i<3;++i)
            SendMessage(window,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),MAKELPARAM(wheel.x,wheel.y));
        level -= 15;
        check(pump(3000,[&]{return original.media.volume==level && !original.media.pendingUntil;}),
              "Apply a burst of volume wheel events");
        check(scriptResult(original.web.Get(),L"levels.length>1 && levels.every((v,i)=>!i || v<=levels[i-1])")==L"true",
              "Lower the volume gradually without bouncing");
        for (int delta : {1,1,-1,-1})
            SendMessage(window,WM_MOUSEWHEEL,MAKEWPARAM(0,delta*WHEEL_DELTA),MAKELPARAM(wheel.x,wheel.y));
        check(pump(3000,[&]{return original.media.volume==level && !original.media.pendingUntil;}),
              "Retarget the volume during rapid wheel reversals");
        click({mediaMute,id});
        check(pump(3000,[&]{return original.media.volume==0 && !original.media.pendingUntil;}),"Mute the player");
        SendMessage(window,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),MAKELPARAM(wheel.x,wheel.y));
        click({mediaMute,id});
        check(pump(3000,[&]{return original.media.volume==level && !original.media.pendingUntil;}),"Restore volume");
        check(!has({mediaSeek,id}),"Keep a live stream non-seekable");
        scriptResult(original.web.Get(),LR"JS((() => {
            const video = document.querySelector('#movie_player video');
            window.seeks=[];
            Object.defineProperties(video,{
                duration:{value:200},seekable:{value:{length:1}},
                currentTime:{get:()=>window.oldTime ?? seeks.at(-1) ?? 0,set:t=>seeks.push(t)}
            });
        })())JS");
        original.web->PostWebMessageAsString(L"brume:media:watch");
        check(pump(3000,[&]{return has({mediaSeek,id});}),"Enable seeking for a timed video");
        for (int width : {192,318,0}) {
            options.sidebarWidth = width;
            recalculate();
            scriptResult(original.web.Get(),L"seeks.length=0");
            auto seek = center({mediaSeek,id});
            auto bar = std::find_if(controls.begin(),controls.end(),[&](auto& c){return c.target==Target{mediaSeek,id};});
            auto area = pixels(bar->box,scale);
            int quarter = (area.right-area.left)/4;
            auto at = [&](int dx){return MAKELPARAM(LOWORD(seek)+dx,HIWORD(seek));};
            SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,seek);
            for (int i=1;i<=quarter;++i) SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,at(i));
            check(scriptResult(original.web.Get(),L"seeks.length")==L"0","Preview a seek without jumping on every mouse move");
            SendMessage(window,WM_LBUTTONUP,0,at(quarter));
            check(pump(3000,[&]{return std::abs(original.media.progress-750)<15 &&
                  scriptResult(original.web.Get(),L"seeks.length===1 && Math.abs(seeks[0]-150)<3")==L"true";}),
                  "Commit a forward seek once");
            click({mediaSeek,id});
            check(pump(3000,[&]{return std::abs(original.media.progress-500)<10 &&
                  scriptResult(original.web.Get(),L"seeks.length")==L"2";}),"Seek backwards by clicking");
            SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,seek);
            SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,at(-quarter));
            ReleaseCapture();
            check(scriptResult(original.web.Get(),L"seeks.length")==L"2","Cancel a scrub on capture loss");
        }
        click({mediaToggle,id});
        check(pump(3000,[&]{return original.media.pausedAt!=0;}),"Pause in the background");
        scriptResult(original.web.Get(),LR"JS(window.oldTime=140;
            document.querySelector('#movie_player video').dispatchEvent(new Event('seeked')))JS");
        check(pump(2000,[&]{return original.media.progress==700;}),"Follow a seek made on the paused page");
        auto restart = center({mediaSeek,id});
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,restart);
        SendMessage(window,WM_LBUTTONUP,0,MAKELPARAM(0,HIWORD(restart)));
        check(pump(2000,[&]{return !original.media.seekUntil;}) && original.media.progress==0,
              "Keep zero while the media element still reports its old time");
        scriptResult(original.web.Get(),LR"JS(delete window.oldTime;
            document.querySelector('#movie_player video').dispatchEvent(new Event('seeked')))JS");
        check(scriptResult(original.web.Get(),L"seeks.at(-1)")==L"0" && original.media.progress==0,
              "Confirm the start of the paused track");
        maintain(true);
        check(original.live() && has({mediaToggle,id}) && current().page.url==site.url(86),"Keep paused controls and focus");
        click({mediaToggle,id});
        check(pump(3000,[&]{return !original.media.pausedAt;}),"Resume in the background");
        click({mediaNext,id});
        check(pump(4000,[&]{return original.media.title==L"Second track";}),"Dispatch the next media session action");
        check(original.media.preview==thumbnail && scriptResult(original.web.Get(),L"thumbnails.length")==L"1",
              "Keep the same thumbnail during playback, pause, volume and metadata changes");
        scriptResult(original.web.Get(),L"changeVideo()");
        check(pump(3000,[&]{
            auto image = original.media.preview;
            return image && image!=thumbnail && image->GetPixel(64,36,&color)==Gdiplus::Ok && color.GetB()==255;
        }) && scriptResult(original.web.Get(),L"thumbnails.length")==L"2","Refresh once on a new Shorts ID");
        play(current());
        check(playingTab()==1,"Prefer the newest playing session");
        close(prefs.active);
        check(playingTab()==0 && has({mediaToggle,id}),"Return to the remaining media session");
        key('B');
        pump(350);
        check(has({mediaToggle,id}) && !has({mediaOpen,id}),"Compact playback control");
        auto small = center({mediaToggle,id});
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,small);
        SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(-160,200));
        SendMessage(window,WM_LBUTTONUP,0,MAKELPARAM(-160,200));
        check(floating.active() && floating.extent.Width==38 && floating.extent.Height==38 &&
              !original.media.pausedAt,"Detach the compact button without toggling playback");
        playerClick({mediaDismiss,id});
        check(pump(800,[&]{return !floating.hwnd && has({mediaToggle,id});}),"Return to compact playback");
        key('B');
        pump(350);
        click({mediaDismiss,id});
        check(!has({mediaToggle,id}) && !original.media.visible(),"Dismiss the card without leaving the tab");
        visit(site.url(87));
        wait(87);
        check(playingTab()==-1 && !original.media.order,"Forget playback after navigation");
        std::puts("Background playback, preview, skip, volume, focus and competing sessions passed");

        auto script = LR"JS((() => {
            const location = new URL('https://www.youtube.com/');
            const document = window.document.implementation.createHTMLDocument('Videos');
            document.body.innerHTML = '<ytd-video-preview><video></video></ytd-video-preview>' +
                '<div id="movie_player"><video class="html5-main-video"></video></div>';
            const [preview, main] = document.querySelectorAll('video');
            for (const video of [preview,main]) Object.defineProperties(video, {
                paused:{value:true,writable:true}, readyState:{value:4}
            });
            window.watch = (path, paused) => {
                location.href = new URL(path,location);
                document.dispatchEvent(new Event('yt-navigate-finish'));
                main.paused = paused;
                main.dispatchEvent(new Event(paused ? 'pause' : 'playing'));
            };
            window.hoverVideo = () => {
                preview.paused = false;
                preview.dispatchEvent(new Event('playing'));
            };
        )JS"+mediaScript()+L"hoverVideo()})()";
        pageValue(script.c_str());
        original.web->PostWebMessageAsString(L"brume:media:audible");
        check(!pump(250,[&]{return original.media.order!=0;}),"Ignore YouTube hover previews on the home page");
        pageValue(L"watch('/watch?v=fixture',false)");
        check(pump(3000,[&]{return playingTab()==0;}),"Play the main YouTube video");
        pageValue(L"watch('/watch?v=fixture',true);hoverVideo()");
        check(pump(2000,[&]{return original.media.pausedAt!=0;}),"Keep the paused video over a recommendation");
        pageValue(L"watch('/results?search_query=test',true);hoverVideo()");
        check(pump(2000,[&]{return playingTab()==-1;}),"Clear playback when returning to search");
        std::puts("YouTube hover previews, playback and same-document navigation passed");

        int page = 78;
        for (auto host : {L"open.spotify.com",L"www.deezer.com"}) {
            visit(site.url(page));
            wait(page++);
            auto player = std::wstring(L"(() => {const location=new URL('https://")+host+LR"JS(/');
                const document = window.document.implementation.createHTMLDocument('Playlist');
                const navigator = {mediaSession:{metadata:{title:'Nightfall',artist:'North Coast'},
                    playbackState:'playing',setActionHandler(){}}};
                const session = navigator.mediaSession;
            )JS"+mediaScript()+LR"JS(
                session.setActionHandler('pause',()=>session.playbackState='paused');
                session.setActionHandler('play',()=>session.playbackState='playing');
                window.stopMusic=()=>session.playbackState='none';
                const banner = document.body.appendChild(document.createElement('video'));
                banner.muted = banner.loop = true;
                Object.defineProperty(banner,'paused',{value:false});
                banner.dispatchEvent(new Event('playing'));
            })())JS";
            pageValue(player.c_str());
            check(!pump(150,[&]{return playingTab()>=0;}),"Ignore a muted background on a music site");
            original.web->PostWebMessageAsString(L"brume:media:audible");
            check(pump(3000,[&]{return original.media.title==L"Nightfall" && playingTab()==0;}),
                  "Recognize an audible music session");
            click({mediaToggle,int(original.view)});
            check(pump(3000,[&]{return original.media.pausedAt!=0;}),"Pause the music service");
            original.web->PostWebMessageAsString(L"brume:media:silent");
            click({mediaToggle,int(original.view)});
            check(pump(3000,[&]{return playingTab()==0 && !original.media.pausedAt;}),"Resume the music service");
            pullPlayer(int(original.view));
            command({settings});
            check(floating.active(),"Keep the detached controls in Settings");
            pageValue(L"stopMusic()");
            original.web->PostWebMessageAsString(L"brume:media:silent");
            check(pump(3000,[&]{return playingTab()==-1 && !floating.hwnd;}),"Release an ended music session in Settings");
            command({back});
        }
        std::puts("Spotify and Deezer media session playback and controls passed");
    }

    void checkSavedVolume(TestSite& site) {
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        int saved = options.mediaVolume;
        check(std::abs(saved-67)<=1,"Remember the last media volume after restarting");
        visit(site.url(88));
        wait(88);
        pageValue(LR"(window.clip=document.body.appendChild(document.createElement('audio'));
            clip.controls=true;
            navigator.mediaSession.metadata=new MediaMetadata({title:'Acoustic session',artist:'North Coast'});
            Object.defineProperty(clip,'paused',{value:false});
            clip.dispatchEvent(new Event('playing')))");
        check(!pump(150,[&]{return current().media.order!=0;}),"Metadata alone cannot start a generic player");
        current().web->PostWebMessageAsString(L"brume:media:audible");
        check(pump(4000,[&]{return current().media.volume==saved && !current().media.pendingUntil;}) &&
              pageValue(L"Math.round(clip.volume*100)")==std::to_wstring(saved),"Restore volume on a fresh player");
        pageValue(L"clip.volume=.41");
        check(pump(3000,[&]{return current().media.volume==41;}) && options.mediaVolume==saved,
              "Keep later site adjustments independent of the saved preference");
        click({Action::mediaMute,int(current().view)});
        check(options.mediaVolume==0,"Persist an explicit mute");
        pullPlayer(int(current().view));
        auto playerWindow = floating.hwnd;
        SendMessage(window,WM_CLOSE,0,0);
        check(!IsWindow(playerWindow) && !floating.hwnd,"Close the independent player with Brume");
        std::puts("Volume smoothing and persistence passed");
    }

    void checkServicePlaylists(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        int page = 93;
        for (auto host : {L"open.spotify.com",L"www.deezer.com"}) {
            visit(site.url(page));
            wait(page++);
            auto& tab = current();
            int id = int(tab.view);
            auto script = std::wstring(L"(() => {const location=new URL('https://")+host+LR"JS(/playlist/example');
                const isSpotify = location.hostname==='open.spotify.com';
                const navigator = {mediaSession:{metadata:{title:'Track 0',artist:'Test'},
                    playbackState:'playing',setActionHandler(){},setPositionState(){}}};
                const session = navigator.mediaSession;
                const bar = document.body.appendChild(document.createElement('div'));
                bar.dataset.testid = isSpotify ? 'now-playing-widget' : 'player';
                bar.innerHTML='<a href="/playlist/example">Balade 🌙</a><a href="/track/0">Track 0</a>';
                const toggle = bar.appendChild(document.createElement('button'));
                toggle.dataset.testid = isSpotify ? 'control-button-queue' : 'queue_button';
                toggle.setAttribute('aria-pressed','false');
                toggle.onclick = () => {
                    toggle.setAttribute('aria-pressed','true');
                    const list = document.body.appendChild(document.createElement('div'));
                    list.dataset.testid = isSpotify ? 'queue-panel' : 'player-queue';
                    let start = 0;
                    const render = () => {
                        list.replaceChildren();
                        for (let i=start;i<start+54;i++) {
                            const row = list.appendChild(document.createElement('div'));
                            row.dataset.testid = isSpotify ? 'tracklist-row' : 'track-list-item';
                            row.setAttribute('aria-rowindex',i+1);
                            const title = 'Track '+(i===106 ? 4 : i);
                            row.innerHTML='<a href="/track/'+i+'">'+title+'</a><a href="/artist/test">Test</a>';
                            const play = row.appendChild(document.createElement('button'));
                            play.dataset.testid = isSpotify ? 'play-button' : 'play_button';
                            play.onclick = () => {
                                bar.children[1].href='/track/'+i;
                                session.metadata={title,artist:'Test'};
                                window.selectedTrack=i;
                            };
                        }
                    };
                    list.onscroll=()=>{start=start===0 ? 54 : 0;render();};
                    render();
                };
            )JS"+mediaScript()+LR"JS(
                session.setActionHandler('seekto',e=>window.seekResult=e.seekTime);
                session.setPositionState({duration:180,position:30});
            })())JS";
            scriptResult(tab.web.Get(),script.c_str());
            tab.web->PostWebMessageAsString(L"brume:media:audible");
            check(pump(3500,[&]{return has({mediaPlaylist,id}) && has({mediaSeek,id});}),
                  "Offer the service queue without opening the site panel automatically");
            click({mediaSeek,id});
            check(pump(2400,[&]{return pageValue(L"Math.abs(seekResult-90)<2")==L"true";}),"Seek in a music session");
            click({mediaPlaylist,id});
            auto& m = tab.media;
            check(pump(4000,[&]{return m.queue.size()==54 && m.queueTop==1 && has({mediaQueue,id,1});}) &&
                  m.playlist==L"Balade 🌙","Read playlist title, emoji and upcoming rows");
            pump(400);
            auto wheel = [&](int steps) {
                auto at = center({mediaQueue,id,m.queueTop});
                POINT point{LOWORD(at),HIWORD(at)};
                ClientToScreen(window,&point);
                SendMessage(window,WM_MOUSEWHEEL,MAKEWPARAM(0,steps*WHEEL_DELTA),MAKELPARAM(point.x,point.y));
            };
            wheel(-120);
            check(pump(4500,[&]{return m.queue.size()==108 && m.queueTop==48;}),"Join virtual playlist pages");
            wheel(-120);
            click({mediaQueue,id,106});
            check(pump(3800,[&]{return m.playingIndex==106 && has({mediaQueue,id,107});}),
                  "Select the correct duplicate title near the end");
            wheel(120);
            click({mediaQueue,id,4});
            check(pump(4200,[&]{return m.playingIndex==4 && m.queueTop==5;}) &&
                  pageValue(L"selectedTrack")==L"4","Scroll back and play a previously unloaded row");
        }
        std::puts("Spotify and Deezer playlist paging, duplicate songs and backward playback passed");
    }

    void checkMusic(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        prefs.pins[0] = {site.url(89),L"Music"};
        openPin(0);
        wait(89);
        auto& music = current();
        int id = int(music.view);
        auto script = LR"JS((() => {
            const location = new URL('https://music.youtube.com/watch?v=fixture');
            let elapsed = 0;
            const performance = {now:()=>window.performance.now()+elapsed};
            const navigator = {mediaSession:{metadata:{title:'Afterglow', artist:'North Coast'},
                playbackState:'playing',setActionHandler(){},setPositionState(){}}};
            const session = navigator.mediaSession;
            function Image() {
                const image = new window.Image();
                Object.defineProperty(image,'src',{set(url) {
                    const canvas = document.createElement('canvas');
                    const ctx = canvas.getContext('2d');
                    ctx.fillStyle = url.endsWith('Afterglow') ? '#ff5533' : '#3377ff';
                    ctx.fillRect(0,0,canvas.width,canvas.height);
                    image.setAttribute('src',canvas.toDataURL());
                }});
                return image;
            }
            const queue = document.body.appendChild(document.createElement('ytmusic-player-queue'));
            queue.innerHTML = '<div id="contents"></div><div id="playlist-title">Soirée 🎶</div>';
            ['Before','Afterglow','Golden Hour','Waterline','City Lights','Daybreak','At Sea','The Shore','Home','Another Day']
                .forEach((title,i) => {
                    const row = queue.firstChild.appendChild(document.createElement('ytmusic-player-queue-item'));
                    row.data = {videoId:'dom-'+i};
                    row.innerHTML = '<button class="play-button"></button><span class="song-title">'+title+
                        '</span><span class="byline">North Coast</span>';
                    if (i===1) row.setAttribute('selected','');
                    row.querySelector('button').onclick = () => {
                        queue.querySelector('[selected]').removeAttribute('selected');
                        window.finishSongChange = () => row.setAttribute('selected','');
                        session.metadata.title=title;
                        session.playbackState='playing';
                    };
                });
            const first = queue.firstChild.firstChild;
            queue.firstChild.appendChild(first.cloneNode(true)).data = first.data;
            const mix = queue.appendChild(document.createElement('div'));
            mix.id = 'automix-contents';
            mix.innerHTML = '<ytmusic-player-queue-item><span class="song-title">Recommendation</span></ytmusic-player-queue-item>';
            const bar = document.body.appendChild(document.createElement('ytmusic-player-bar'));
            bar.innerHTML='<img class="image"><button id="play-pause-button"></button>'+
                '<button class="next-button"></button><button class="previous-button"></button>';
            bar.querySelector('button').onclick = () => {
                session.playbackState = session.playbackState==='playing' ? 'paused' : 'playing';
            };
            Object.defineProperty(bar.querySelector('img'),'src',{get:()=>'https://lh3.googleusercontent.com/'+session.metadata.title});
            window.useShortQueue = () => {
                const player = document.body.appendChild(document.createElement('ytmusic-player'));
                player.innerHTML = '<div class="html5-video-player"></div>';
                player.firstChild.getVideoData = () => ({video_id:'two'});
                const item = (videoId,title,selected=false,playlistSetVideoId,playlistId='source') =>
                    ({playlistPanelVideoRenderer:{videoId,title,selected,playlistSetVideoId,
                        navigationEndpoint:{watchEndpoint:{playlistId}}}});
                const song = item('one','First');
                const list = [song,song,item('two','Same title'),{playlistPanelVideoWrapperRenderer:{
                    primaryRenderer:item('three','Same title',false,'slot-a')}},
                    item('three','Same title',false,'slot-b'),item('four','Last'),
                    item('other','Outside',false,null,'radio'),
                    {automixPreviewVideoRenderer:{}},item('mix','Recommended')];
                queue.queue = {getItems:()=>list};
                queue.dispatch = ({payload}) => { window.chosenIndex=payload; };
            };
            window.useLongQueue = () => {
                const list = Array.from({length:201},(_,i)=>({playlistPanelVideoRenderer:{
                    videoId:'track-'+i,title:{runs:[{text:'Song '+i}]},shortBylineText:{simpleText:'North Coast'},
                    selected:i===0
                }}));
                let count = 51;
                queue.queue = {getItems:()=>list.slice(0,count)};
                queue.firstChild.addEventListener('scroll',()=>{ count+=50; });
                queue.dispatch = ({type,payload}) => {
                    if (type !== 'SET_INDEX') return;
                    for (const item of list) item.playlistPanelVideoRenderer.selected=false;
                    window.finishSongChange = () => {
                        list[payload].playlistPanelVideoRenderer.selected=true;
                        session.metadata={title:'Song '+payload,artist:'North Coast'};
                        session.playbackState='playing';
                    };
                    if (payload===177 || payload===200) window.finishSongChange();
                    else session.metadata=null;
                };
            };
        )JS"+mediaScript()+LR"JS(
            window.reportTime = (position,title) => {
                if (title) session.metadata.title = title;
                session.setPositionState({duration:200,position});
            };
            reportTime(140);
            elapsed += 5000;
            window.seeks = [];
            session.setActionHandler('seekto', e => seeks.push(e.seekTime));
        })())JS";
        scriptResult(music.web.Get(),script.c_str());
        music.web->PostWebMessageAsString(L"brume:media:audible");
        auto cover = [&](bool first) {
            auto image = music.media.preview;
            Gdiplus::Color pixel;
            return image && image->GetWidth()==96 && image->GetHeight()==96 &&
                   image->GetPixel(48,48,&pixel)==Gdiplus::Ok && (first ? pixel.GetR()==255 : pixel.GetB()==255);
        };
        check(pump(4000,[&]{return music.media.queue.size()==10 && has({mediaQueue,id,2}) && cover(true);}),
              "Read only the main music queue and square player bar artwork");
        check(music.pinUrl==site.url(89) && has({pin,0}) && !has({tab,0}) && playingTab()==0,
              "Control music from a pinned page");
        auto firstCover = music.media.preview;
        check(music.media.queueTop==2 && music.media.queue[2].title==L"Golden Hour" &&
              music.media.queue.front().title==L"Before" && music.media.playlist==L"Soirée 🎶",
              "Start at upcoming tracks and preserve earlier tracks and the playlist name");
        pump(360);
        screenshot(1280,820,1,L".deps/music.png");
        pullPlayer(id);
        POINT row{LOWORD(playerPoint({mediaQueue,id,2})),HIWORD(playerPoint({mediaQueue,id,2}))};
        ClientToScreen(floating.hwnd,&row);
        SendMessage(floating.hwnd,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),MAKELPARAM(row.x,row.y));
        check(music.media.queueTop==1,"Scroll the floating playlist independently");
        SendMessage(floating.hwnd,WM_CLOSE,0,0);
        check(pump(1000,[&]{return !floating.hwnd && has({mediaQueue,id,2});}) && music.media.queueTop==1,
              "Keep the playlist position when docking from the window close button");
        open({site.url(90),{}});
        wait(90);
        check(has({mediaSeek,id}) && music.media.progress>=725 && playingTab()==pinnedTab(site.url(89)),
              "Keep the pinned timeline while browsing a regular tab");
        auto point = center({mediaSeek,id});
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,point);
        SendMessage(window,WM_LBUTTONUP,0,MAKELPARAM(0,HIWORD(point)));
        check(music.media.progress==0 && pump(3000,[&] {return !music.media.seekUntil;}) &&
              scriptResult(music.web.Get(),L"seeks[0]")==L"0","Seek the background pin to zero");
        scriptResult(music.web.Get(),L"reportTime(140)");
        music.web->PostWebMessageAsString(L"brume:media:watch");
        pump(400,[&] {
            check(music.media.progress>=0 && music.media.progress<20,"Ignore a delayed position from before the restart");
            return false;
        });
        scriptResult(music.web.Get(),L"reportTime(8)");
        music.web->PostWebMessageAsString(L"brume:media:watch");
        check(pump(2500,[&]{return music.media.progress>=40 && music.media.progress<60;}),
              "Follow playback from the new position");
        auto stale = L"brume:media:queue:"+std::to_wstring(music.media.queueVersion)+L":2";
        scriptResult(music.web.Get(),L"document.querySelector('ytmusic-player-queue-item[selected]').nextElementSibling.remove()");
        music.web->PostWebMessageAsString(stale.c_str());
        check(pump(4000,[&]{return music.media.queue.size()==9 && music.media.queue[2].title==L"Waterline";}) &&
              music.media.title==L"Afterglow" && music.media.preview==firstCover,
              "Ignore clicks on a removed queue item and keep the current album cover");
        click({mediaSeek,id});
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,point);
        SendMessage(window,WM_LBUTTONUP,0,MAKELPARAM(0,HIWORD(point)));
        check(pump(2000,[&]{return !music.media.seekUntil;}) && music.media.progress<20 &&
              scriptResult(music.web.Get(),L"seeks.length===3 && seeks[2]===0")==L"true","Keep the latest of two rapid seeks");
        scriptResult(music.web.Get(),L"reportTime(100,'Other song')");
        music.web->PostWebMessageAsString(L"brume:media:watch");
        check(pump(2000,[&]{return music.media.title==L"Other song" && music.media.progress>=500;}),
              "Accept a new track at the previous position with the same duration");
        auto originalGrip = center({mediaGrip,id});
        click({mediaQueue,id,2});
        check(pump(4000,[&]{return music.media.title==L"Waterline";}),"Start changing the queued track");
        auto checkLoading = [&](LPARAM expected) {
            pump(400,[&]{
                check(has({mediaGrip,id}) && center({mediaGrip,id})==expected,
                      "Keep player height while the music queue reloads");
                check(!has({mediaQueue,id,music.media.queueTop}),"Disable outgoing tracks during a queue change");
                return false;
            });
        };
        checkLoading(originalGrip);
        scriptResult(music.web.Get(),L"finishSongChange()");
        music.web->PostWebMessageAsString(L"brume:media:watch");
        check(pump(4000,[&]{return music.media.title==L"Waterline" && music.media.queueTop==3 && cover(false);}) &&
              current().page.url==site.url(90),"Play a queued track without switching tabs");
        scriptResult(music.web.Get(),L"useShortQueue()");
        music.web->PostWebMessageAsString(L"brume:media:watch");
        check(pump(3000,[&]{return music.media.queue.size()==5 && music.media.playingIndex==1 && has({mediaQueue,id,3});}) &&
              music.media.queue.back().title==L"Last","Prefer the playlist over a longer page and retain distinct entries");
        click({mediaQueue,id,3});
        check(pump(3000,[&]{return scriptResult(music.web.Get(),L"window.chosenIndex")==L"4";}),
              "Dispatch the original queue index after removing a duplicate");
        scriptResult(music.web.Get(),L"useLongQueue()");
        click({mediaToggle,id});
        check(pump(4000,[&]{return music.media.pausedAt && music.media.queue.size()==51 && center({mediaGrip,id})==originalGrip;}),
              "Read the first queue page while paused");
        auto grip = center({mediaGrip,id});
        auto wheel = [&](int steps) {
            auto point = center({mediaQueue,id,music.media.queueTop});
            POINT screen{LOWORD(point),HIWORD(point)};
            ClientToScreen(window,&screen);
            SendMessage(window,WM_MOUSEWHEEL,MAKEWPARAM(0,steps*WHEEL_DELTA),MAKELPARAM(screen.x,screen.y));
        };
        for (int n : {50,100,150}) {
            wheel(-220);
            int top = music.media.queueTop;
            check(pump(5000,[&]{return int(music.media.queue.size())==n+51;}) &&
                  music.media.queueTop==top && center({mediaGrip,id})==grip,
                  "Append the next queue page in the background without moving the list");
        }
        wheel(-220);
        check(has({mediaQueue,id,200}) && !has({mediaQueue,id,0}) && center({mediaGrip,id})==grip,
              "Scroll to the last track without resizing the player");
        click({mediaQueue,id,200});
        check(pump(4000,[&]{return music.media.playingIndex==200 && music.media.queueTop==195 &&
                                  has({mediaQueue,id,200});}) && center({mediaGrip,id})==grip,
              "Keep six rows available at the end of the playlist");
        wheel(20);
        int index = music.media.queueTop+2;
        check(index==177 && has({mediaQueue,id,index}),"Scroll back through the queue");
        click({mediaQueue,id,index});
        check(pump(4000,[&]{return music.media.title==L"Song 177" && !music.media.pausedAt &&
                                  music.media.queueTop==178 && music.media.queue.size()==201;}) &&
              current().page.url==site.url(90),"Play an earlier track in the background and follow upcoming songs");
        for (int i=0;i<24;++i) open({site.url(91+i),{}},true);
        check(!has({mediaQueue,id,178}) && has({mediaToggle,id}),"Compact the player when tabs need space");
        checkPlayerMotion(id,56);
        screenshot(1280,820,1,L".deps/music-folded.png");
        auto drag = [&](int delta) {
            auto start = center({mediaGrip,id});
            auto end = MAKELPARAM(LOWORD(start),HIWORD(start)-std::lround(delta*scale));
            SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,start);
            for (int i=1;i<30;++i) {
                int y = HIWORD(start)-std::lround(delta*scale*i/30);
                SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(LOWORD(start),y));
            }
            SendMessage(window,WM_LBUTTONUP,0,end);
        };
        drag(160);
        check(std::abs(options.playerHeight-216)<=1 && has({mediaQueue,id,179}) && !has({mediaQueue,id,182}) &&
              loadPreferences(profileDirectory()/"preferences.dat").playerHeight==options.playerHeight,
              "Manually expand a crowded music queue");
        screenshot(1280,820,1,L".deps/music-expanded.png");
        auto expanded = center({mediaGrip,id});
        wheel(-220);
        check(has({mediaQueue,id,200}) && center({mediaGrip,id})==expanded,
              "Reveal the last track with a partially visible row");
        wheel(music.media.queueTop-178);
        auto version = music.media.queueVersion;
        click({mediaQueue,id,178});
        check(pump(3000,[&]{return music.media.interrupted;}),"Simulate a gap in playback metadata");
        checkLoading(expanded);
        scriptResult(music.web.Get(),L"finishSongChange()");
        music.web->PostWebMessageAsString(L"brume:media:watch");
        check(pump(4000,[&]{return music.media.queueVersion>version && has({mediaQueue,id,179});}) &&
              music.media.title==L"Song 178" && center({mediaGrip,id})==expanded,
              "Recover the queue at the same manual height with a crowded sidebar");
        drag(-220);
        check(!has({mediaQueue,id,179}) && has({mediaToggle,id}),"Drag to minimize the player");
        SendMessage(window,WM_LBUTTONDBLCLK,MK_LBUTTON,center({mediaGrip,id}));
        while (tabs.size()>2) close(int(tabs.size())-1);
        check(!options.playerHeight && has({mediaQueue,id,179}),"Restore automatic sizing as tabs close");
        auto& video = current();
        int second = int(video.view);
        auto playVideo = LR"JS((() => {
            const location = new URL('https://www.youtube.com/watch?v=fixture');
            const navigator = {mediaSession:{metadata:{title:'City walk',artist:'Test'},setActionHandler(){}}};
        )JS"+mediaScript()+LR"JS(
            const container=document.body.appendChild(document.createElement('div'));
            container.id='movie_player';
            const clip=container.appendChild(document.createElement('video'));
            clip.className='html5-main-video';
            clip.muted=true;
            const canvas=document.createElement('canvas');
            const context=canvas.getContext('2d');
            setInterval(()=>context.fillRect(0,0,50,50),100);
            clip.srcObject=canvas.captureStream(10);
            clip.play();
        })())JS";
        prefs.limit = 1;
        scriptResult(video.web.Get(),playVideo.c_str());
        check(pump(5000,[&]{return has({mediaPreview,id,second}) && video.media.watching;}),
              "Show a secondary preview when a video starts after music");
        maintain(true);
        pump(440);
        check(playingTab()==0 && music.live() && !music.sleeping && music.media.watching &&
              !music.media.pausedAt && !video.media.pausedAt && !has({mediaToggle,second}) &&
              has({mediaToggle,id}) && has({mediaQueue,id,179}),
              "Retain the music controls and protect both sessions under memory pressure");
        screenshot(1280,820,1,L".deps/music-video.png");
        click({mediaOpen,id});
        check(&current()==&music && tabs.size()==2 && current().pinUrl==site.url(89),"Return to the same pinned music page");
        click({mediaPreview,id,second});
        check(&current()==&video && scriptResult(video.web.Get(),L"!document.querySelector('video').paused")==L"true",
              "Open the companion without interrupting playback");
        scriptResult(video.web.Get(),L"document.querySelector('video').pause()");
        check(pump(3000,[&]{return !has({mediaPreview,id,second}) && has({mediaQueue,id,179});}),
              "Remove the preview when only the playlist is playing");
        scriptResult(music.web.Get(),L"document.querySelector('ytmusic-player-queue').remove()");
        music.web->PostWebMessageAsString(L"brume:media:watch");
        check(pump(4000,[&]{return music.media.queue.empty() && !has({mediaQueue,id,0});}) &&
              has({mediaToggle,id}),"Fall back to playback controls if the queue disappears");
        std::puts("Music queue, background selection, automatic and manual player sizing passed");
    }

    void checkAppLinks(TestSite& site) {
        auto scheme = L"brume-test-"+std::to_wstring(GetCurrentProcessId());
        auto path = L"Software\\Classes\\"+scheme;
        HKEY key = nullptr;
        DWORD disposition = 0;
        check(RegCreateKeyExW(HKEY_CURRENT_USER,path.c_str(),0,nullptr,0,KEY_WRITE,nullptr,&key,&disposition)==ERROR_SUCCESS &&
              disposition==REG_CREATED_NEW_KEY,"Create a temporary app protocol");
        auto cleanup = [&](HKEY handle) {
            RegCloseKey(handle);
            RegDeleteTreeW(HKEY_CURRENT_USER,path.c_str());
        };
        std::unique_ptr<HKEY__,decltype(cleanup)> registration(key,cleanup);
        auto write = [&](LPCWSTR subkey,LPCWSTR name,const std::wstring& value) {
            check(RegSetKeyValueW(key,subkey,name,REG_SZ,value.c_str(),DWORD((value.size()+1)*sizeof(wchar_t)))==ERROR_SUCCESS,
                  "Register the test app");
        };
        write(nullptr,nullptr,L"URL:Brume test");
        write(nullptr,L"URL Protocol",L"");
        write(L"shell\\open\\command",nullptr,L"\""+(testDirectory()/"test-app.exe").wstring()+L"\" \"%1\"");
        auto url = scheme+L"://login/callback?code=one%2Btwo&state=state#return";
        check(isAppLink(url) && !isWebUrl(url) && launchTarget(url).empty() && address(url).empty(),
              "Accept app links only from web pages");
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        visit(site.url(85));
        wait(85);
        auto& tab = current();
        auto api = QUERY(tab.web.Get(),ICoreWebView2_18);
        check(api.Get(),"External app prompt support");
        auto requests = std::make_shared<std::vector<std::wstring>>();
        tab.listen(api.Get(),&ICoreWebView2_18::add_LaunchingExternalUriScheme,&ICoreWebView2_18::remove_LaunchingExternalUriScheme,
            HANDLER(ICoreWebView2LaunchingExternalUriSchemeEventHandler,
            [requests](auto*,auto* args) {
                BOOL blocked = true;
                args->get_Cancel(&blocked);
                args->put_Cancel(TRUE);
                LPWSTR raw = nullptr;
                if (!blocked && SUCCEEDED(args->get_Uri(&raw)) && raw) requests->emplace_back(raw);
                CoTaskMemFree(raw);
            }));
        pageValue((L"location.replace('"+url+L"')").c_str());
        check(pump(4000,[&]{return requests->size()==1;}) && requests->front()==url,"Pass the full sign-in return to WebView2");
        pageValue((L"const link=document.getElementById('popup');link.href='"+url+
                   L"';link.style='position:fixed;left:0;top:0;width:90px;height:60px'").c_str());
        pump(350);
        tab.web->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent",
            LR"({"type":"mousePressed","x":10,"y":10,"button":"left","buttons":1,"clickCount":1})",nullptr);
        tab.web->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent",
            LR"({"type":"mouseReleased","x":10,"y":10,"button":"left","buttons":0,"clickCount":1})",nullptr);
        check(pump(4000,[&]{return requests->size()==2;}) && requests->back()==url,"Prompt for an app link targeting a new tab");
        save();
        auto state = loadSession(profileDirectory()/"session.dat");
        check(tabs.size()==1 && !tab.loading && tab.page.url==site.url(85) && state.tabs.size()==1 &&
              state.tabs.front().url==site.url(85),"Keep the web page after declining app links");
        std::puts("External app callbacks, popup links and cancellation passed");
    }

    void checkSignIn(TestSite& site) {
        TestSite provider;
        prefs.limit = 1;
        visit(site.url(81));
        wait(81);
        auto source = current().view;
        auto base = provider.url(82);
        auto script = LR"JS((() => {
            const url = ')JS"+base+LR"JS(';
            const button = document.body.appendChild(document.createElement('button'));
            button.id = 'signIn';
            let child;
            button.onclick = () => {
                child = window.open(window.blankFirst ? 'about:blank' : url, 'signin', 'width=420,height=550');
                if (window.blankFirst && child) child.location = url;
            };
            window.addEventListener('message', e => {
                if (e.origin===new URL(url).origin && e.source===child && e.data==='complete')
                    document.title = 'Signed in';
            });
        })())JS";
        scriptResult(current().web.Get(),script.c_str());
        for (int mode : {0,1,2}) {
            options[pref::popup] = mode;
            scriptResult(current().web.Get(),mode==1 ? L"window.blankFirst=true" : L"window.blankFirst=false");
            check(SUCCEEDED(current().web->CallDevToolsProtocolMethod(L"Runtime.evaluate",
                LR"JS({"expression":"document.getElementById('signIn').click()","userGesture":true})JS",nullptr)),
                "Click sign-in button");
            if (mode==2) {
                pump(500);
                check(tabs.size()==1,"Respect the popup blocking preference");
                break;
            }
            check(pump(8000,[&] { return tabs.size()==2 && tabs.back()->page.title==L"Page 82" &&
                                         tabs.back()->web && !tabs.back()->loading; }),"Open provider on a second origin");
            maintain(true);
            check((current().view==source)==(mode==1) && loaded()==2,"Keep the opener alive with a one-page limit");
            auto* popup = tabs.back()->web.Get();
            check(scriptResult(popup,L"!!window.opener")==L"true","Return a connected popup");
            popup->ExecuteScript(L"location.replace('/page/83')",nullptr);
            check(pump(5000,[&] { return tabs.back()->page.title==L"Page 83" && !tabs.back()->loading; }),
                  "Follow the provider redirect");
            if (mode==1) {
                open({site.url(84),{}});
                wait(84);
            }
            save();
            auto state = loadSession(profileDirectory()/"session.dat");
            check(state.tabs.size()==size_t(1+mode) && state.active==mode && state.tabs[0].url==site.url(81),
                  "Exclude transient sign-in URLs from the saved session");
            auto complete = L"window.opener.postMessage('complete','"+site.url(81)+L"'); window.close()";
            popup->ExecuteScript(complete.c_str(),nullptr);
            check(pump(5000,[&] { return tabs.size()==size_t(1+mode) && tabs.front()->view==source &&
                                        tabs.front()->page.title==L"Signed in"; }),"Return the result and close the provider");
            if (mode==1) {
                check(current().page.url==site.url(84),"A background sign-in does not steal focus");
                close(prefs.active);
            }
            check(current().view==source,"Return to the original page");
            check(!current().children,"Release the opener after sign-in");
            scriptResult(current().web.Get(),L"document.title='Page 81'");
            wait(81);
        }
        options[pref::popup] = 0;
        auto link = L"const link = document.body.appendChild(document.createElement('a'));"
                    L"link.href = '"+base+L"'; link.target = '_blank'; link.rel = 'noopener';";
        scriptResult(current().web.Get(),link.c_str());
        current().web->CallDevToolsProtocolMethod(L"Runtime.evaluate",
            LR"JS({"expression":"document.body.lastElementChild.click()","userGesture":true})JS",nullptr);
        wait(82);
        check(scriptResult(current().web.Get(),L"window.opener===null")==L"true","Preserve noopener isolation");
        close(prefs.active);
        std::puts("Cross-origin popup, redirects, opener, postMessage, background return and noopener passed");
    }

    void checkPageRecovery(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        prefs.limit = 3;
        prefs.pins = {{site.url(67),L"News"},{site.url(68),L"Music"},{site.url(69),L"Work"},{site.url(70),L"Social"}};
        recalculate();
        click({pin,0});
        check(pump(5500,[&] { return current().pageReady && current().loading && IsWindowVisible(content); }),
              "Reveal the first paint while a deferred script is pending");
        wait(67);
        for (int i : {1,2,3,1,2,3}) {
            click({pin,i});
            pump(85);
        }
        wait(70);
        check(tabs.size()==4 && loaded()==3 && !tabs.front()->live(),"Evict one inactive pinned page");
        auto old = current().view;
        shortcuts.push_back({L"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",L"Pending install"});
        recoverPage(*tabs[1],true);
        wait(70);
        check(pump(3000,[&] { return shortcuts.empty(); }),"Drop stale shortcuts after an engine restart");
        check(current().view!=old && current().pinUrl==site.url(70) && tabs.size()==4 && loaded()==1,
              "Recover the active pin once and lazily restore the others");
        recoverPage(current(),true);
        check(current().failed && has({retry}) && !loaded(),"Prevent a repeated automatic restart");
        click({retry});
        wait(70);
        click({pin,1});
        wait(68);
        check(current().pinUrl==site.url(68) && tabs.size()==4 && current().pageReady,"Recover a background pin");
        check(pump(1800,[&]{return !outgoing && !pageFade.layer;}),"Settle before opening a cold pin");
        scriptResult(current().web.Get(),L"document.body.style.background='#f0e0d0'");
        pump(200);
        prefs.pins.push_back({site.url(71),L"Slow site"});
        prefs.pins.push_back({site.url(171),L"Deferred content"});
        recalculate();
        click({pin,4});
        BOOL motion = FALSE;
        SystemParametersInfo(SPI_GETCLIENTAREAANIMATION,0,&motion,0);
        check(pump(5000,[&] {return current().navigation && current().loading && !current().pageReady;}),"Start slow page");
        pump(440);
        check(!current().pageReady && !has({retry}),"Wait quietly for a slow first paint");
        if (motion) {
            BOOL shown = FALSE;
            check(!outgoing && pageFade.layer && pageFade.frame && pageFade.opacity==255 &&
                  !(GetWindowLongPtr(pageFade.layer,GWL_EXSTYLE)&WS_EX_TRANSPARENT) && IsWindowVisible(content) &&
                  SUCCEEDED(current().controller->get_IsVisible(&shown)) && shown,
                  "Keep the old frame over the rendering cold pin beyond the capture timeout");
            Color sample;
            pageFade.frame->GetPixel(30,30,&sample);
            check(std::abs(sample.GetRed()-240)<8 && std::abs(sample.GetBlue()-208)<8,
                  "Keep the last painted page instead of clearing to gray");
        }
        current().openingAt = GetTickCount64()-13000;
        maintain();
        check(has({retry}) && pump(550,[&]{return !pageFade.layer;}),"Expose retry when a cold navigation stalls");
        old = current().view;
        click({retry});
        wait(71);
        check(current().view!=old && !has({retry}),"Replace only the stalled controller");
        check(pump(2000,[&]{return !pageFade.layer;}),"Settle the retry before a delayed document");
        click({pin,5});
        wait(171);
        pump(350);
        if (motion) check(pageFade.frame && pageFade.opacity==255 && current().frameUntil,
                          "Do not reveal an empty document just because navigation completed");
        check(pump(2100,[&]{return !pageFade.layer && !outgoing;}),"Reveal delayed content once");
        click({pin,1});
        wait(68);
        prefs.limit = 1;
        maintain(true);
        open({site.url(44),{}});
        wait(44);
        check(pump(2500,[&]{return !outgoing && !pageFade.layer && loaded()==1;}) &&
              !tabs[1]->live(),"Discard the pinned page under memory pressure");
        close(prefs.active);
        wait(68);
        check(!current().failed && current().pinUrl==site.url(68),"Return to a discarded pin after closing");
        open({site.url(45),{}});
        close(prefs.active);
        wait(68);
        check(pump(2500,[&]{return !outgoing && !pageFade.layer && IsWindowVisible(content);}),
              "Finish a close during a switch back to a pin");
        std::puts("First paint, stalled page retry and pinned-tab process recovery passed");
    }

    void checkPinnedPages(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        prefs.limit = 3;
        prefs.pins = {{site.url(41),L"News"},{site.url(43),L"Radio"}};
        recalculate();
        click({pin,0});
        check(tabs.size()==1 && !has({tab,0}) && !has({closeTab,0}),"Tile replaces the empty tab");
        check(!(GetWindowLongPtr(content,GWL_STYLE)&WS_VISIBLE),"Hide the initial blank WebView");
        wait(41);
        auto firstView = current().view;
        check(current().pageReady && IsWindowVisible(content),"Reveal the loaded page");
        current().web->ExecuteScript(L"document.getElementById('next').click()",nullptr);
        wait(42);
        click({pin,0});
        check(current().view==firstView && current().page.url==site.url(42) && tabs.size()==1 &&
              !has({tab,0}) && !has({closeTab,0}),"Preserve tile navigation without a duplicate");
        open({site.url(40),{}});
        wait(40);
        click({pin,1});
        wait(43);
        open({site.url(42),L"Independent"},true);
        check(has({tab,1}) && has({tab,3}) && !has({tab,2}) && !has({closeTab,2}) &&
              HIWORD(center({tab,3}))-HIWORD(center({tab,1}))==std::lround(tabHeight*scale),
              "Independent tabs stay adjacent across hidden rows");
        pump(200);
        screenshot(1280,820,1,L".deps/pinned.png",300,300);
        auto start = center({tab,1}), end = center({tab,3});
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,start);
        SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,end);
        SendMessage(window,WM_LBUTTONUP,0,end);
        check(tabs[3]->page.url==site.url(40) && pinnedTab(site.url(43))==1,"Reorder across a pinned tab");
        move(3,1);
        scriptResult(current().web.Get(),L"document.body.style.background='#f0e0d0'");
        pump(200);
        int changes = 0;
        SUBCLASSPROC observe = [](HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) -> LRESULT {
            if (msg==WM_SHOWWINDOW) ++*reinterpret_cast<int*>(data);
            return DefSubclassProc(hwnd,msg,w,l);
        };
        check(SetWindowSubclass(content,observe,2,DWORD_PTR(&changes)),"Observe page host visibility");
        auto checkVisible = [&] {
            auto visible = outgoing ? outgoing : current().view;
            int shown = 0;
            for (auto& t : tabs) if (t->controller) {
                BOOL active = FALSE;
                check(SUCCEEDED(t->controller->get_IsVisible(&active)) && bool(active)==(t->view==visible),
                      "Keep only the outgoing page visible until the switch");
                if (active) ++shown;
            }
            check(shown==1,"Exactly one live page is visible");
        };
        auto oldView = current().view;
        click({pin,0});
        checkVisible();
        BOOL motion = FALSE;
        SystemParametersInfo(SPI_GETCLIENTAREAANIMATION,0,&motion,0);
        if (motion && options[pref::motion]) {
            check(outgoing==oldView && pageFade.layer && pageFade.to==255,"Fade the previous view before hiding it");
            auto layer = pageFade.layer;
            SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1090,710,SWP_NOACTIVATE);
            RECT area{};
            GetWindowRect(layer,&area);
            MapWindowPoints(HWND_DESKTOP,window,reinterpret_cast<POINT*>(&area),2);
            auto wanted = pixels(page,scale);
            check(EqualRect(&area,&wanted) && GetParent(layer)==window,"Limit the resized fade to the page");
            check(pump(1200,[&]{return !outgoing;}) && pageFade.layer==layer && pageFade.from==255 &&
                  !pageFade.to && pageFade.frame,"Cover the switch with the outgoing frame");
            auto checkFrame = [&] {
                Bitmap sample(64,64,PixelFormat32bppPARGB);
                Graphics g(&sample);
                auto dc = g.GetHDC();
                SendMessage(layer,WM_PRINTCLIENT,WPARAM(dc),PRF_CLIENT);
                auto pixel = GetPixel(dc,30,30);
                g.ReleaseHDC(dc);
                check(std::abs(GetRValue(pixel)-240)<8 && std::abs(GetGValue(pixel)-224)<8 &&
                      std::abs(GetBValue(pixel)-208)<8,"Paint the previous page instead of a dark flash");
            };
            checkFrame();
            checkVisible();
            current().frameUntil = GetTickCount64()+65;
            SendMessage(window,WM_TIMER,pageTimer,0);
            check(pageFade.opacity==255 && !(GetWindowLongPtr(layer,GWL_EXSTYLE)&WS_EX_TRANSPARENT),
                  "Cover the resumed view and block clicks until its next paint");
            check(pump(550,[&]{return !current().frameUntil && pageFade.start;}),"Bound the wait for a hidden renderer");
            int previous = 255;
            for (int step=1;step<=5;++step) {
                pageFade.start = GetTickCount64()-pageFade.duration*step/10;
                SendMessage(window,WM_TIMER,pageTimer,0);
                checkFrame();
                check(pageFade.opacity<=previous,"Reduce outgoing opacity monotonically");
                previous = pageFade.opacity;
            }
            BYTE alpha = 255;
            check(GetLayeredWindowAttributes(layer,nullptr,&alpha,nullptr) && alpha>0 && alpha<255,
                  "Apply intermediate opacity to the native layer");
            click({location});
            check(editing==location && pageFade.layer==layer,"Edit the address during the fade");
            SendMessage(window,WM_PARENTNOTIFY,WM_LBUTTONDOWN,MAKELPARAM(wanted.left+40,wanted.top+50));
            check(editing==none && !suggestions.hwnd,"A page click dismisses the address during the fade");
            check(pump(1500,[&]{return !pageFade.layer;}) && !IsWindow(layer),"Release the layer after the fade");
            click({pin,1});
            pageFade.start -= pageFade.duration/2;
            SendMessage(window,WM_TIMER,pageTimer,0);
            int opacity = pageFade.opacity;
            click({pin,0});
            check(!outgoing && !pageFade.to && pageFade.from==opacity && !pageFade.pending,"Reverse a switch without a flash");
            checkVisible();
        }
        options[pref::motion] = 0;
        updateBackdrop(false);
        click({pin,1});
        check(!outgoing && !pageFade.layer,"Respect reduced motion for tab switches");
        checkVisible();
        options[pref::motion] = 1;
        updateBackdrop(false);
        for (int i=0;i<20;++i) {
            click({pin,i%2});
            checkVisible();
            pump(12);
        }
        check(pump(1500,[&]{return !outgoing && !pageFade.layer;}),"Settle on the last selected tab");
        checkVisible();
        RemoveWindowSubclass(content,observe,2);
        check(!changes && tabs.size()==4 && tabs[0]->view==firstView,"Keep the host visible across warm switches");
        auto pinView = current().view;
        prefs.limit = 4;
        open({site.url(44),{}});
        wait(44);
        check(pump(1500,[&]{return !outgoing && !pageFade.layer;}),"Settle before closing");
        auto closing = current().view;
        close(prefs.active);
        check(current().view==pinView && IsWindowVisible(content),"Close directly back to a live pin");
        if (motion) {
            check(outgoing==closing && pageFade.layer && pageFade.to==255,"Keep the closing frame through fade out");
            auto layer = pageFade.layer;
            int previous = 255;
            check(pump(1400,[&]{
                check(IsWindowVisible(content),"Never hide the warm host while closing");
                if (!pageFade.layer) return true;
                check(pageFade.layer==layer,"Keep a single layer for the return to a pin");
                if (!outgoing) {
                    check(pageFade.opacity<=previous,"Reveal the pinned page without a second flash");
                    previous = pageFade.opacity;
                }
                return false;
            }),"Finish the return to a pin");
        }
        checkVisible();
        prefs.limit = 3;
        auto mode = backdrop;
        auto id = current().view;
        for (int i=0;i<6;++i) {
            int w = i%2 ? 1060 : 1820, h = i%2 ? 640 : 1040;
            SetWindowPos(window,HWND_BOTTOM,-25000,-25000,w,h,SWP_NOACTIVATE);
            SendMessage(window,WM_SIZE,i%2 ? SIZE_RESTORED : SIZE_MAXIMIZED,MAKELPARAM(w,h));
            RECT actual{};
            check(SUCCEEDED(current().controller->get_Bounds(&actual)) && EqualRect(&actual,&bounds) &&
                  current().view==id && backdrop==mode && IsWindowVisible(content) &&
                  !GetUpdateRect(window,nullptr,FALSE),"Paint a resized frame before returning");
            checkViewport();
        }
        key('B');
        pump(240);
        screenshot(1280,820,1,L".deps/pinned-compact.png",190,280);
        click({pin,0});
        check(current().page.url==site.url(42) && !has({tab,0}),"Compact tile restores its page");
        key('W');
        check(pinnedTab(site.url(41))<0 && has({pin,0}),"Close the page without removing its tile");
        key('T',true);
        wait(42);
        check(current().pinUrl==site.url(41) && !has({tab,prefs.active}),"Reopen inside the tile");
        save();
        std::puts("Pinned navigation, independent tabs, drag, 20 switches and 6 large resizes passed");
    }

    void checkPinnedRestore(TestSite& site) {
        using enum Action;
        wait(42);
        int active = prefs.active;
        auto view = current().view;
        check(pinnedTab(site.url(41))==active && !has({tab,active}) && has({pin,0}),"Restore tile association");
        click({pin,0});
        check(current().view==view && tabs.size()==4,"Reuse restored tile");
        rightClick({pin,0},removePin);
        check(has({tab,active}) && current().view==view && current().pinUrl.empty(),"Unpin preserves live page");
        rightClick({pin,0},closeTab);
        check(tabs.size()==3 && has({pin,0}) && current().view==view,"Close a background page from its tile");
        SendMessage(window,WM_MBUTTONUP,0,center({pin,0}));
        check(tabs.size()==4 && pinnedTab(site.url(43))==3 && !has({tab,3}) && current().view==view,
              "Middle click opens in the tile without stealing focus");
        std::puts("Pinned session restore, unpin, close and background open passed");
    }

    void checkTooltips() {
        using enum Action;
        if (useSystemPopups()) return;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        open({L"https://www.youtube.com/",L"STUDIO LIVE — UN CONCERT ACOUSTIQUE AU COUCHER DU SOLEIL SUR LA PLAGE - YouTube"},true);
        open({L"https://mail.google.com/",L"Courrier"},true);
        open({L"https://github.com/",L"GitHub"},true);
        auto leave = [&] {
            SendMessage(window,WM_MOUSELEAVE,0,0);
            check(!tooltip.hwnd && !tooltip.dc && !tooltip.image,"Dismiss tooltip on leave");
        };
        auto hover = [&](Target t) {
            leave();
            auto pt = center(t);
            SendMessage(window,WM_MOUSEMOVE,0,pt);
            check(!tooltip.hwnd,"No tooltip on first contact");
            // Process timers without moving the real pointer to the offscreen test window.
            auto deadline = GetTickCount64()+1600;
            while (GetTickCount64()<deadline && tooltip.opacity!=255) {
                MSG m{};
                while (PeekMessage(&m,window,WM_TIMER,WM_TIMER,PM_REMOVE)) DispatchMessage(&m);
                Sleep(5);
            }
            check(IsWindowVisible(tooltip.hwnd) && tooltip.opacity==255,"Hover reveals tooltip");
            RECT r{}, client{};
            GetClientRect(window,&client);
            GetWindowRect(tooltip.hwnd,&r);
            MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&r),2);
            check(r.left>=0 && r.top>=0 && r.right<=client.right && r.bottom<=client.bottom,
                  "Tooltip stays inside client");
            check(!PtInRect(&r,{LONG(LOWORD(pt)),LONG(HIWORD(pt))}),"Tooltip excludes pointer");
            if (t.action==tab || t.action==pin)
                check(r.left>=std::lround(sidebar*scale),"Tooltip leaves the whole sidebar accessible");
            return r;
        };

        auto longTitle = hover({tab,1});
        check(longTitle.bottom-longTitle.top<=std::lround(122*scale),"Title wraps to at most three lines");
        screenshot(1280,820,1,L".deps/tooltip.png",580,315);
        auto shortTitle = hover({pin,2});
        check(shortTitle.right-shortTitle.left<longTitle.right-longTitle.left,"Fit short site name");
        SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,center({pin,2}));
        check(!tooltip.hwnd,"Dismiss on press");
        SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,center({add}));
        check(!tooltip.hwnd && pill.hwnd,"Only drag preview during drag");
        SendMessage(window,WM_CANCELMODE,0,0);
        hover({add});
        screenshot(1280,820,1,L".deps/tooltip-key.png",535,217);
        hover({exit});
        SendMessage(window,WM_ACTIVATEAPP,FALSE,0);
        check(!tooltip.hwnd,"Dismiss inactive tooltip");
        hover({glass});
        SendMessage(window,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
        check(!tooltip.hwnd,"Dismiss on scroll");
        for (float dpi : {1.25f,1.5f}) {
            scale = dpi;
            width = 1280/scale;
            height = 820/scale;
            recalculate();
            hover({tab,1});
            screenshot(1280,820,dpi,dpi<1.5f ? L".deps/tooltip-125.png" : L".deps/tooltip-150.png",800,430);
        }
        tabs[2]->page = {L"https://example.org/",std::wstring(1500,L'W')};
        key('B');
        pump(250);
        hover({tab,2});
        screenshot(1280,820,1,L".deps/tooltip-compact.png",395,380);
        leave();
        auto gdi = GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
        auto user = GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS);
        for (int i=0;i<40;++i) {
            SendMessage(window,WM_MOUSEMOVE,0,center({tab,i%2+1}));
            showTooltip();
            check(tooltip.hwnd && !pill.hwnd,"Show isolated tooltip");
            leave();
        }
        check(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<=gdi+2 &&
              GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS)<=user+2,"Release tooltip resources");
        check(!loaded() && engineStopped(),"Hover does not start a renderer");
        std::puts("Tooltips: sizing, position, DPI, drag, dismissal and 40 releases passed");
    }

    void checkPrivacy(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        auto url = site.url(77)+L"#access_token=sample-return";
        visit(url);
        wait(77);
        check(current().page.url==url && scriptResult(current().web.Get(),L"location.hash")==L"\"#access_token=sample-return\"",
              "Preserve the live sign-in return");
        check(library.search(false,{},0,10).empty(),"Omit a temporary URL from history");
        command({bookmark});
        check(pinIndex(url)<0,"Keep temporary links out of pins");
        command({location});
        for (auto& source : suggestions.sources) check(source.page.url!=url,"Exclude sign-in links from suggestions");
        command({focus});
        options[pref::treeTabs] = 1;
        int child = insertChild(current());
        tabs[child]->page = {site.url(78),L"Child"};
        save();
        auto saved = loadSession(profileDirectory()/"session.dat");
        check(saved.tabs.size()==1 && saved.tabs[0].url==site.url(78) && saved.branches.empty(),
              "Keep ordinary descendants without retaining the sign-in URL");
        close(0);
        wait(78);
        reopen();
        check(tabs.size()==1 && current().page.url==site.url(78),"Never replay a temporary link on reopen");
        check(!library.search(false,{},0,10).empty(),"Remember regular visits");
        command({location});
        check(!suggestions.sources.empty(),"Cache local completions");
        clearWebData(COREWEBVIEW2_BROWSING_DATA_KINDS_BROWSING_HISTORY);
        check(pump(6000,[&] {return suggestions.sources.empty() && library.search(false,{},0,10).empty();}),
              "Clear visits and the open suggestion list together");
        check(current().web && current().page.url==site.url(78),"Clearing history keeps the current page");
    }

    void checkTrees(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        prefs.limit = 10;
        auto link = [&](int n,bool background=false) {
            options[pref::popup] = background;
            auto size = tabs.size();
            auto* origin = &current();
            auto script = L"(()=>{const a=document.body.appendChild(document.createElement('a'));"
                          L"a.href='"+site.url(n)+L"'; a.target='_blank'; a.rel='noopener'; a.id='openChild'})()";
            scriptResult(origin->web.Get(),script.c_str());
            origin->web->CallDevToolsProtocolMethod(L"Runtime.evaluate",
                LR"JS({"expression":"document.body.lastElementChild.click()","userGesture":true})JS",nullptr);
            check(pump(9000,[&] {
                if (tabs.size()!=size+1) return false;
                for (auto& item : tabs)
                    if (item->page.url==site.url(n) && item->page.title==L"Page "+std::to_wstring(n) &&
                        !item->opener && !item->loading) return true;
                return false;
            }),"Open a real link in a new tab");
            check(background ? origin==&current() : current().page.url==site.url(n),"Respect link focus");
            options[pref::popup] = 0;
        };
        visit(site.url(61));
        wait(61);
        link(62);
        check(!options[pref::treeTabs] && !current().branch.depth && !has({fold,0}),"Default flat tabs");
        close(1);
        command({settings});
        command({section,pref::appearance});
        pump(200);
        command({preference,pref::treeTabs});
        check(loadPreferences(profileDirectory()/"preferences.dat")[pref::treeTabs],"Opt in to tree tabs");
        command({back});
        open({site.url(69),L"Other"},true);
        link(62);
        link(63);
        select(0);
        link(64,true);
        check(tabs[1]->branch.depth==1 && tabs[2]->branch.depth==2 && tabs[3]->branch.depth==1 &&
              tabs[4]->page.url==site.url(69) && !tabs[4]->branch.depth && has({fold,0}) && has({fold,1}),
              "Nest links before the following root without changing popup lifetime");
        select(2);
        pump(350);
        options[pref::treeDepth] = 0;
        link(65);
        check(prefs.active==4 && current().branch.depth==1,"Group deeper links at the chosen depth");
        close(4);
        options[pref::treeDepth] = 4;
        wait(63);
        pump(350);
        if (!useSystemPopups()) {
            scriptResult(current().web.Get(),L"document.getElementById('openChild').style.cssText="
                         L"'position:fixed;inset:0;z-index:999;background:#fff'");
            pump(160);
            menuPick = openChild;
            current().web->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent",
                LR"({"type":"mousePressed","x":32,"y":32,"button":"right","buttons":2,"clickCount":1})",nullptr);
            current().web->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent",
                LR"({"type":"mouseReleased","x":32,"y":32,"button":"right","buttons":0,"clickCount":1})",nullptr);
            check(pump(5000,[&] { return tabs.size()==6; }) && !tabs[3]->live() &&
                  tabs[3]->branch.depth==3 && tabs[3]->page.url==site.url(65) && prefs.active==2,
                  "Open a link from the menu without starting a background renderer");
            menuPick = none;
            close(3);
            pump(200);
        }
        auto web = current().web;
        screenshot(1280,820,1,L".deps/tree-tabs.png");
        click({fold,1});
        pump(210);
        check(!has({tab,2}) && has({tab,3}) && current().web==web && tabs[1]->branch.folded,
              "Fold without unloading or leaving the active child");
        click({fold,0});
        pump(50);
        click({fold,0});
        pump(200);
        check(has({tab,1}) && !has({tab,2}) && has({tab,3}),"Reverse a fold without losing nested state");
        screenshot(1280,820,1,L".deps/tree-folded.png");
        tabs[1]->edited = true;
        rightClick({tab,0},unloadTree);
        check(!tabs[0]->live() && tabs[1]->live() && current().web==web && !tabs[3]->live(),
              "Unload only unprotected background pages");
        rightClick({tab,0},closeTree);
        check(tabs.size()==5,"Protect an edited child from bulk close");
        tabs[1]->edited = false;
        save();
    }

    void checkRestoredTree(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        wait(63);
        check(options[pref::treeTabs] && tabs.size()==5 && prefs.active==2 && loaded()==1 &&
              tabs[1]->branch.folded && !has({tab,2}),"Restore folded trees without waking other tabs");
        auto drag = [&](int from,int to) {
            auto point = center({tab,to});
            SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,center({tab,from}));
            SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,point);
            SendMessage(window,WM_LBUTTONUP,0,point);
            pump(220);
        };
        auto toggle = [&] {
            command({settings});
            command({section,pref::appearance});
            command({preference,pref::treeTabs});
            command({back});
            pump(220);
        };
        toggle();
        check(has({tab,2}) && !has({fold,1}),"Reveal every tab in flat mode");
        drag(3,1);
        toggle();
        save();
        auto state = loadSession(profileDirectory()/"session.dat");
        check(state.tabs.size()==5 && state.tabs[1].url==site.url(64) && state.active==3 &&
              state.branches==std::vector<TabBranch>{{},{1,false},{1,true},{2,false},{}} &&
              !has({tab,3}) && has({tab,4}),"Retain the nested sibling across a flat reorder and save");
        moveBranch(1,2,Placement::after);
        rightClick({tab,1},fold);
        pump(220);
        drag(0,2);
        check(tabs[0]->page.url==site.url(61) && !tabs[0]->branch.depth,"Reject a cyclic drop");
        drag(1,4);
        check(tabs[1]->page.url==site.url(64) && tabs[2]->page.url==site.url(69) &&
              tabs[3]->page.url==site.url(62) && tabs[3]->branch.depth==1 && current().branch.depth==2 &&
              prefs.active==4,"Move a branch and retain the active document");
        rightClick({tab,3},makeRoot);
        pump(220);
        check(!tabs[3]->branch.depth && current().branch.depth==1,"Promote the whole branch");
        close(3);
        check(!current().branch.depth && prefs.active==3,"Promote children when only the parent closes");
        rightClick({tab,0},closeTree);
        check(tabs.size()==2 && tabs[0]->page.url==site.url(69) && current().page.url==site.url(63),
              "Close exactly one subtree");
    }

    void checkDetach(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        std::unique_ptr<Window> detached;
        onNewWindow = [&](std::unique_ptr<Window> next) {
            detached = std::move(next);
            SetWindowPos(detached->handle(),HWND_BOTTOM,-22000,-22000,1080,740,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        };
        auto outside = MAKELPARAM(-28,105);
        auto start = [&](Target source) {
            SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,center(source));
            SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,outside);
            check(IsWindowVisible(pill.hwnd),"Preview a separate window");
        };
        visit(site.url(31));
        wait(31);
        options[pref::treeTabs] = 1;
        int child = insertChild(current());
        tabs[child]->page = {site.url(32),{}};
        select(child);
        wait(32);
        pump(360);
        auto* web = current().web.Get();
        auto* controller = current().controller.Get();
        scriptResult(web,LR"JS(
            document.getElementById('field').value='unfinished';
            const clip = document.body.appendChild(document.createElement('video'));
            const canvas = document.createElement('canvas');
            const context = canvas.getContext('2d');
            setInterval(()=>context.fillRect(0,0,50,50),100);
            clip.muted = true;
            clip.srcObject = canvas.captureStream(10);
            clip.play();
        )JS");
        check(pump(4000,[&] { return scriptResult(web,L"clip.currentTime>0")==L"true"; }),"Play before transfer");
        scriptResult(web,L"const position = clip.currentTime");
        start({tab,1});
        dispatchShortcut(VK_ESCAPE,false,false,false,false);
        check(!detached && !pill.hwnd && tabs.size()==2,"Cancel an outside drop");
        auto addChild = [&](Tab& parent,int n) -> Tab& {
            int i = insertChild(parent);
            auto& item = *tabs[i];
            item.page = {site.url(n),{}};
            return item;
        };
        auto& firstChild = addChild(current(),35);
        addChild(firstChild,36);
        addChild(current(),37);
        firstChild.branch.folded = true;
        changed();
        pump(220);
        start({tab,1});
        SendMessage(window,WM_LBUTTONUP,0,outside);
        check(detached && tabs.size()==4 && current().page.url==site.url(31) && GetCapture()!=window &&
              detached->current().web.Get()==web && detached->current().controller.Get()==controller &&
              detached->current().branch==TabBranch{},
              "Transfer the live tab and restore its predecessor");
        check(tabs[1].get()==&firstChild && firstChild.branch==TabBranch{1,true} && tabs[2]->branch.depth==2 &&
              tabs[2]->page.url==site.url(36) && tabs[3]->page.url==site.url(37) && tabs[3]->branch.depth==1 &&
              !has({tab,2}) && has({tab,3}),"Promote descendants in order with their folded state intact");
        close(1,true);
        close(1);
        HWND owner = nullptr;
        check(SUCCEEDED(controller->get_ParentWindow(&owner)) && IsChild(detached->handle(),owner) &&
              scriptResult(web,L"document.getElementById('field').value==='unfinished'")==L"true",
              "Reparent the same document without losing edits");
        check(pump(4000,[&] { return scriptResult(web,L"!clip.paused && clip.currentTime>position")==L"true"; }),
              "Video keeps advancing in the new window");
        auto file = profileDirectory() / "session.dat";
        detached->save();
        auto session = loadSession(file);
        check(session.tabs.size()==2 && session.active==1 && session.tabs[1].url==site.url(32),
              "Save both windows in the profile");
        command({settings});
        command({section,pref::system});
        command({preference,pref::tools});
        ComPtr<ICoreWebView2Settings> peerSettings;
        BOOL enabled = TRUE;
        check(SUCCEEDED(web->get_Settings(&peerSettings)) && SUCCEEDED(peerSettings->get_AreDevToolsEnabled(&enabled)) &&
              !enabled,"Apply a per-view privacy preference to a detached window");
        command({preference,pref::tools});
        check(SUCCEEDED(peerSettings->get_AreDevToolsEnabled(&enabled)) && enabled,"Restore the choice in every window");
        peerSettings.Reset();
        command({back});
        SendMessage(detached->handle(),WM_CLOSE,0,0);
        detached.reset();
        visit(site.url(33));
        wait(33);
        pump(310);
        prefs.pins.insert(prefs.pins.begin(),current().page);
        openPin(0);
        start({pin,0});
        SendMessage(window,WM_LBUTTONUP,0,outside);
        check(detached && tabs.size()==1 && current().page.url.empty() && pinnedTab(site.url(33))<0 &&
              pinIndex(site.url(33))==0 && detached->current().pinUrl.empty(),"Detach the last tab and preserve its pin");
        SendMessage(window,WM_CLOSE,0,0);
        detached->visit(site.url(34));
        check(pump(8000,[&] { return detached->current().page.title==L"Page 34" && !detached->current().loading; }),
              "Keep navigation events when the first window closes");
        SendMessage(detached->handle(),WM_CLOSE,0,0);
        detached.reset();
        session = loadSession(file);
        check(session.tabs.size()==1 && session.tabs[0].url==site.url(34),"Restore the surviving window");
    }

    void checkDrop(TestSite& site) {
        using enum Action;
        auto bar = [&]{ return MAKELPARAM(std::lround((sidebar+86)*scale),std::lround(53*scale)); };
        auto start = [&](Target source,LPARAM destination) {
            SendMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,center(source));
            SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,destination);
        };
        auto drag = [&](Target source,LPARAM destination,LPCWSTR shot=nullptr) {
            start(source,destination);
            if (shot) {
                pump(170);
                check(IsWindowVisible(pill.hwnd),"Visible drag preview");
                screenshot(1280,820,1,shot);
            }
            SendMessage(window,WM_LBUTTONUP,0,destination);
        };
        auto url = site.url(32);
        auto count = prefs.pins.size();
        check(!has({barEntry,0}),"Fresh shortcuts are separate from bookmarks");
        visit(url);
        wait(32);
        checkLinkDrop(linkDrop.Get(),window,scale,site.url(33));
        check(pump(3000,[&] { return tabs.size()==2 && current().page.url==site.url(33); }),"Open a dropped link in a new active tab");
        close(prefs.active);
        wait(32);
        auto view = current().view;
        if (!useSystemPopups()) {
            SendMessage(window,WM_MOUSEMOVE,0,center({tab,0}));
            showTooltip();
            check(IsWindowVisible(tooltip.hwnd) && GetWindow(tooltip.hwnd,GW_OWNER)==window &&
                  (GetWindowLongPtr(tooltip.hwnd,GWL_EXSTYLE)&WS_EX_TRANSPARENT) && current().view==view,
                  "Non-interactive tooltip above a live page");
        }
        start({tab,0},MAKELPARAM(530,250));
        check(!tooltip.hwnd,"Live page drag replaces tooltip");
        auto overlay = pill.hwnd;
        auto bits = pill.image;
        auto flags = GetWindowLongPtr(overlay,GWL_EXSTYLE);
        auto required = WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW;
        check(IsWindowVisible(overlay) && GetWindow(overlay,GW_OWNER)==window && (flags&required)==required,
              "Owned input-transparent drag window");
        check(GetCapture()==window && !IsChild(window,overlay) && current().view==view,
              "Keep capture above live browser content");
        pump(150);
        RECT before{}, after{};
        GetWindowRect(overlay,&before);
        for (int i=1;i<=180;++i) SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(530+i,250+i));
        GetWindowRect(overlay,&after);
        check(after.left-before.left==180 && after.top-before.top==180 && pill.image==bits &&
              overlay==pill.hwnd && current().view==view,"Move one bitmap with the cursor above WebView");
        SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(-20,25));
        check(!IsWindowVisible(overlay),"Hide drag preview outside the window");
        SendMessage(window,WM_MOUSEMOVE,MK_LBUTTON,center({add}));
        check(IsWindowVisible(overlay),"Restore drag preview on reentry");
        check(dispatchShortcut(VK_ESCAPE,false,false,false,false),"Escape cancels drag");
        check(!IsWindow(overlay) && !pill.hwnd && !pill.image && GetCapture()!=window,"Release drag preview on escape");
        SendMessage(window,WM_LBUTTONUP,0,center({add}));
        start({tab,0},bar());
        SendMessage(window,WM_CANCELMODE,0,0);
        SendMessage(window,WM_LBUTTONUP,0,bar());
        drag({tab,0},MAKELPARAM(-20,25));
        check(prefs.pins.size()==count && !has({barEntry,0}) && tabs.size()==1,"No side effects after cancelled drops");
        drag({tab,0},center({pin,0}));
        check(pinIndex(url)==0 && prefs.pins.size()==count+1 && library.search(true,url,0,1).empty(),
              "Drop tab before first tile independently");
        drag({tab,0},bar());
        drag({tab,0},bar());
        check(has({barEntry,0}) && !has({barEntry,1}) && pinIndex(url)==0,"Drop tab to bar without duplicates");
        rightClick({barEntry,0},newFolder);
        type(L"Projects");
        drag({tab,0},center({barFolder,0}));
        auto filed = library.search(true,url,0,1);
        check(!has({barEntry,0}) && filed.size()==1 && filed.front().folder==L"Projects" && pinIndex(url)==0,
              "Drop tab into a folder without duplicating a bookmark or changing pins");
        rightClick({barFolder,0},removeFolder);
        check(has({barEntry,0}) && !has({barFolder,0}),"Keep bookmarks when removing a folder");
        auto firstX = LOWORD(center({barEntry,0}));
        rightClick({importer,-2},hideImport);
        check(!has({importer,-2}) && has({barEntry,0}) &&
              std::abs(int(firstX)-int(LOWORD(center({barEntry,0})))-153*scale)<=1 &&
              !loadPreferences(profileDirectory()/"preferences.dat")[pref::showImport],
              "Reclaim the import button's space without removing the bookmark");
        command({settings});
        command({section,pref::appearance});
        command({preference,pref::showImport});
        command({back});
        check(has({importer,-2}),"Restore the import button from Appearance");
        rightClick({barEntry,0},hideBookmark);
        check(!has({barEntry,0}) && pinIndex(url)==0,"Hiding a favorite keeps tile");
        drag({pin,0},bar());
        check(has({barEntry,0}) && !library.hiddenFromBar(url),"Drop tile restores hidden favorite");
        rightClick({barEntry,0},eraseEntry);
        check(pinIndex(url)==0 && !has({barEntry,0}),"Deleting a favorite keeps tile");
        rightClick({pin,0},addBookmark);
        rightClick({pin,0},removePin);
        check(pinIndex(url)<0 && has({barEntry,0}),"Unpin keeps favorite");
        drag({tab,0},center({add}));
        drag({tab,0},center({add}));
        check(pinIndex(url)==int(count) && prefs.pins.size()==count+1,"Append tab only once");
        click({pin,int(count)});
        check(tabs.size()==1 && current().view==view,"Reuse live page from tile");
        close(0);
        check(pump(12000,engineStopped),"Stop drag test renderer");
        rightClick({barEntry,0},eraseEntry);
        rightClick({pin,int(count)},removePin);

        Page mail{L"https://mail.google.com/",L"Gmail"}, calendar{L"https://calendar.google.com/",L"Agenda"};
        open(mail,true);
        open(calendar,true);
        open({L"https://www.figma.com/",L"Figma"},true);
        open({L"https://www.notion.so/",L"Notion"},true);
        open({L"https://www.youtube.com/",L"Studio live — Concert acoustique en plein air · YouTube"},true);
        start({tab,5},center({tab,2}));
        pump(160);
        screenshot(1280,820,1,L".deps/drag-tab.png",286,398);
        SendMessage(window,WM_CANCELMODE,0,0);
        check(!pill.hwnd && !pill.dc && !pill.image,"Cancel releases drag resources");
        for (float dpi : {1.25f,1.5f}) {
            scale = dpi;
            width = 1280/scale;
            height = 820/scale;
            recalculate();
            start({tab,5},center({tab,1}));
            pump(160);
            check(pill.size.cy==std::lround(58*dpi),"Scale drag preview");
            screenshot(1280,820,dpi,dpi<1.5f ? L".deps/drag-125.png" : L".deps/drag-150.png");
            ReleaseCapture();
            check(!pill.hwnd && !pill.dc,"Capture loss releases preview");
        }
        SendMessage(window,WM_MBUTTONUP,0,center({tab,5}));
        check(tabs.size()==5 && prefs.active==0,"Middle click still closes after drag");
        auto objects = [] {return GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);};
        auto gdi = objects();
        auto users = GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS);
        for (int i=0;i<60;++i) {
            start(i%2 ? Target{pin,0} : Target{tab,1},bar());
            SendMessage(window,WM_CANCELMODE,0,0);
        }
        pump(150);
        auto remaining = GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS);
        std::printf("60 drag cancellations: GDI %lu to %lu, USER %lu to %lu\n",gdi,objects(),users,remaining);
        check(objects()<=gdi+2 && remaining<=users+2,"Bounded native drag resources");
        drag({tab,1},center({tab,2}));
        check(tabs[2]->page.url==mail.url && prefs.active==0,"Tab reorder");
        key('B',true);
        drag({tab,1},center({location}));
        check(prefs.bookmarkBar && has({barEntry,0}),"Reveal hidden bookmarks bar on drop");
        key('B');
        pump(250);
        start({tab,2},center({add}));
        pump(155);
        check(IsWindowVisible(pill.hwnd) && pill.size.cx>sidebar*scale,"Keep a readable preview in compact mode");
        screenshot(1280,820,1,L".deps/drag-compact.png",340,404);
        SendMessage(window,WM_LBUTTONUP,0,center({add}));
        check(pinIndex(mail.url)==int(count),"Drop in compact sidebar");
        key('B');
        pump(250);
        drag({pin,int(count)},center({pin,1}));
        check(pinIndex(mail.url)==1,"Move tile left");
        drag({pin,1},center({pin,3}));
        check(pinIndex(mail.url)==3,"Move tile right");
        drag({tab,1},center({add}));
        drag({tab,3},center({add}));
        drag({tab,2},bar(),L".deps/drop-favorite.png");
        drag({tab,4},center({pin,3}),L".deps/drop-tile.png");
        check(pinIndex(mail.url)==4 && prefs.pins.size()==count+4 && has({barEntry,1}),
              "Two independent lists");
        check(!loaded() && prefs.active==0,"No background loads on drag");
        drawMenu = true;
        rightClick({tab,2},addBookmark);
        drawMenu = false;
        pump(480);
        screenshot(1280,820,1,L".deps/tiles.png");
        screenshot(1540,920,1.5f,L".deps/tiles-150.png");
    }

    void checkBookmarkFolders(TestSite& site) {
        using enum Action;
        POINT at{std::lround((width-60)*scale),std::lround(53*scale)};
        ClientToScreen(window,&at);
        menuPick = newFolder;
        SendMessage(window,WM_NCRBUTTONUP,HTCAPTION,MAKELPARAM(at.x,at.y));
        menuPick = none;
        check(editing==folderField,"Create a folder on an empty bookmarks bar");
        type(L"  ");
        check(editing==folderField && library.folders().empty(),"Reject a blank folder name");
        type(L"  Travel  ");
        check(has({barFolder,0}) && library.folders().at(0)==L"Travel","Save a trimmed folder name");
        rightClick({barFolder,0},newFolder);
        type(L"Travel");
        check(editing==folderField && library.folders().size()==1,"Reject duplicate folders");
        type(L"Empty");
        rightClick({barFolder,0},renameFolder);
        check(dispatchShortcut(VK_ESCAPE,false,false,false,false) && editing==none &&
              library.folders().at(0)==L"Empty","Escape cancels a rename");
        ImportData data;
        data.bookmarks = {{{site.url(19),L"Guide"},L"Reading"},{{site.url(20),L"Hidden"},L"Reading"},
                          {site.url(21),L"Map"}};
        check(library.merge(data,true,false).bookmarks==3 && library.setBarHidden(site.url(20),true),
              "Import grouped bookmarks");
        readBookmarks();
        recalculate();
        check(has({barFolder,2}) && has({barEntry,0}) && !has({barEntry,1}),"Keep folders and loose links distinct");
        rightClick({barEntry,0},Action(1001));
        rightClick({barFolder,0},renameFolder);
        type(L"Travel");
        check(editing==folderField && library.search(true,L"Reading",0,10).size()==3,"Rename collision keeps contents");
        type(L"Café & guides");
        check(!has({barEntry,0}) && library.search(true,L"guides",0,10).size()==3,"Rename all members together");
        screenshot(1280,780,1,L".deps/bookmark-folders.png");
    }

    void checkBookmarkFolderRestore(TestSite& site) {
        using enum Action;
        check(has({barFolder,2}) && library.folders().at(0)==L"Café & guides","Restore named and empty folders");
        menuPick = Action(1000);
        click({barFolder,0});
        menuPick = none;
        wait(19);
        check(tabs.size()==1,"Folder bookmark reuses an empty tab");
        rightClick({barFolder,0},removeFolder);
        check(has({barEntry,1}) && !has({barEntry,2}) && library.hiddenFromBar(site.url(20)) &&
              library.search(true,L"",0,10).size()==3,"Deleting a folder preserves hidden and visible links");
        std::puts("Bookmark folder menus, moves, rename and restart passed");
    }

    void checkDropRestore() {
        using enum Action;
        auto mail = L"https://mail.google.com/";
        auto visible = library.search(true,L"",0,8,true);
        check(pinIndex(mail)==4 && visible.size()==2 && visible[0].page.url==mail && has({barEntry,1}),
              "Shortcut order and independent favorites survive restart");
        check(!loaded(),"Restored shortcuts stay unloaded");
    }

    std::filesystem::path extensionsDirectory() const override {
        return testDirectory() / "Extensions";
    }

    void checkConnections(TestSite& site) {
        using enum Action;
        click({importer,-2});
        check(has({accounts}),"Connections in the import screen");
        click({accounts});
        check(has({googleLogin}) && has({youtube}) && has({vault}) && has({importGuide}),
              "Offer official sign-in and password manager");
        check(!loaded() && tabs.size()==1,"No automatic sign-in or background engine");
        screenshot(764,478,1,L".deps/accounts-small.png");
        screenshot(1340,830,1,L".deps/accounts.png");
        click({vault});
        check(panel==addons,"Route to extension setup without installing silently");
        check(pump(7000,[&]{return current().web && !current().creating;}),"Start extension host");
        pump(650);
        check(shortcuts.empty() && has({installBitwarden}),"Show the Bitwarden card without installing it");
        installModule(extensionsDirectory() / "Bitwarden");
        check(pump(10000,[&]{return shortcuts.size()==1;}),"Install Bitwarden in disposable profile");
        pump(1800);
        if (panel!=none) click({leaveHub});
        while (tabs.size()>1) close(int(tabs.size())-1);
        visit(site.url(21));
        wait(21);
        auto original = current().view;
        click({importer,-2});
        click({accounts});
        click({vault});
        check(pump(9000,[&]{return flyout && flyout->loaded;}),"Open official Bitwarden from import");
        check(flyout->settings && flyout->id==shortcuts[0].id &&
              flyout->url==L"chrome-extension://"+flyout->id+L"/popup/index.html","Use bundled extension interface");
        check(pump(7000,[&] { return flyout && panelValue(
            L"document.readyState==='complete' && !!document.querySelector('button, input, a[href]')")==L"true";
        }),"Bitwarden renders interactive controls");
        closeExtension();
        click({accounts});
        check(panel==importer && has({pickFile}),"Return to import after vault");
        click({leaveHub});
        check(current().view==original && tabs.size()==1,"Keep page across connection setup");
        key('W');
        check(pump(12000,engineStopped),"Stop test vault host");
        std::puts("Connections UI, import setup, official Bitwarden view and release passed");
    }

    void checkLibrary(const std::filesystem::path& folder) {
        using enum Action;
        auto file = folder / "bookmarks.html";
        std::ofstream(file) << "<!DOCTYPE NETSCAPE-Bookmark-file-1><DL>"
                               "<DT><A HREF=\"https://example.net/alpine\">Alpine</A>"
                               "<DT><A HREF=\"https://example.net/alpine\">Duplicate</A></DL>";
        auto has = [&](Action a) {
            return std::any_of(controls.begin(),controls.end(),[&](auto& c){ return c.target.action==a; });
        };
        panel = importer;
        preview({L"Test · Favoris HTML",file});
        check(!has(category) && !has(commitImport),"Hide stale import rows while the profile loads");
        check(pump(3000,[&] { return has(commitImport); }),"Import preview");
        pump(235);
        screenshot(1060,730,1,L".deps/preview.png");
        click({category,0});
        check(!has(commitImport),"Empty selection");
        click({accounts});
        check(has(googleLogin) && !has(category),"Open connections from import preview");
        check(dispatchShortcut(VK_ESCAPE,false,false,false,false) && has(category) && !has(commitImport),
              "Keep source and selected categories after returning from connections");
        click({category,0});
        click({commitImport});
        check(pump(3000,[&] {return has(pickFile);}),"Import confirmation");
        auto matches = library.search(true,L"alpine",0,10);
        check(matches.size()==1 && this->has({barEntry,0}),"Imported bookmark on bar");
        click({favorites,-2});
        check(has(openEntry),"Library loaded");
        click({filter});
        SetWindowText(edit,L"alpine");
        check(has(openEntry),"Title search");
        click({saveEntry,0});
        check(pinIndex(matches.front().page.url)>=0,"Pin imported favorite");
        click({eraseEntry,0});
        check(library.search(true,L"alpine",0,10).empty(),"Remove imported favorite");
        click({leaveHub});
        check(panel==none,"Return from library");
        auto brave = folder/"brave";
        std::filesystem::create_directory(brave);
        std::ofstream(brave/"Bookmarks") << R"({"roots":{"bookmark_bar":{"children":[
            {"type":"folder","name":"Reading","children":[{"type":"url","url":"https://one.test/","name":"First"}]},
            {"type":"url","url":"https://two.test/","name":"Second"}]}}})";
        auto data = readSource({L"Brave",brave});
        check(library.merge(data,true,false).bookmarks==2 && !library.merge(data,true,false).bookmarks,
              "Import each Brave bookmark once");
        auto ordered = library.search(true,L"",0,2,true);
        check(ordered.size()==2 && ordered[0].page.title==L"First" && ordered[1].page.title==L"Second" &&
              ordered[0].folder==L"Reading" && library.search(true,L"reading",0,10).size()==1,
              "Keep toolbar order and searchable folder names");
        check(library.erase(true,ordered.front().page.url) && library.erase(true,ordered.back().page.url),
              "Remove imported Brave bookmarks");
        key('H');
        check(!library.search(false,L"127.0.0.1",0,24).empty(),"Visited pages persisted");
        screenshot(1100,750,1,L".deps/history.png");
        click({leaveHub});
        auto previousUrl = current().page.url;
        key('T');
        openExtensionStore();
        check(!has(installDark) && !has(toggleExtension),"Wait for the installed list before showing actions");
        check(pump(5000,[&] { return current().web && !current().creating; }),"Extension host");
        check(pump(4000,[&]{return has(installDark);}),"Replace the store placeholders with extension cards");
        pump(235);
        screenshot(1100,750,1,L".deps/addons.png");
        screenshot(1280,820,1,L".deps/catalog.png");
        click({leaveHub});
        check(!current().web,"Released extension host");
        key('W');
        check(current().page.url==previousUrl,"Previous page after library");
        std::puts("Library, import UI and extension host passed");
    }

    std::wstring scriptResult(ICoreWebView2* web, const wchar_t* script) {
        auto result = std::make_shared<std::wstring>();
        check(SUCCEEDED(web->ExecuteScript(script,HANDLER(ICoreWebView2ExecuteScriptCompletedHandler,
            [result](HRESULT hr, LPCWSTR json) {
                if (SUCCEEDED(hr) && json) *result = json;
            }))),"Execute test script");
        check(pump(3000,[&] { return !result->empty(); }),"Read test result");
        return *result;
    }

    bool acceptInstall = false;
    std::wstring confirmation;
    bool confirmInstall(const std::wstring& question) override {
        confirmation = question;
        return acceptInstall;
    }

    int microphoneChoice = IDCANCEL, microphonePrompts = 0;
    std::wstring microphoneName, microphoneOrigin;

    int chooseMicrophone(const std::wstring& origin,std::wstring& device) override {
        ++microphonePrompts;
        microphoneOrigin = origin;
        device = microphoneName;
        return microphoneChoice;
    }

    void checkMicrophone(TestSite& site) {
        visit(site.url(12));
        wait(12);
        auto web = current().web.Get();
        auto setup = LR"JS((() => {
            const navigator = {
                permissions: window.navigator.permissions,
                mediaDevices: {
                    enumerateDevices: async () => [
                        {kind:'audioinput',label:'Desk',deviceId:'a'},
                        {kind:'audioinput',label:'Headset (1234:abcd)',deviceId:'b'}
                    ],
                    getUserMedia: async ({audio,video}) => video && audio.echoCancellation && audio.deviceId.exact
                }
            };
        )JS"+microphoneScript()+LR"JS(
            window.tryInput = () => {
                window.inputResult = '';
                navigator.mediaDevices.getUserMedia({video:true,audio:{echoCancellation:true}})
                    .then(id => window.inputResult = id, error => window.inputResult = error.name);
            };
        })())JS";
        scriptResult(web,setup.c_str());
        auto request = [&](const wchar_t* expected) {
            scriptResult(web,L"tryInput()");
            check(pump(5000,[&] { return scriptResult(web,L"window.inputResult")==expected; }),
                  "Microphone permission and selected input");
        };
        request(L"\"NotAllowedError\"");
        check(microphonePrompts==1,"Prompt for microphone access on a loopback port");
        check(site.url(12)==microphoneOrigin+L"/page/12","Show the requesting origin including its port");
        microphoneChoice = IDOK;
        microphoneName = L"Headset";
        request(L"\"b\"");
        request(L"\"b\"");
        check(microphonePrompts==2 && library.microphone(microphoneOrigin)==L"Headset","Reuse a saved input");
        check(library.setMicrophone(microphoneOrigin,L"Disconnected"),"Remove the selected device");
        microphoneName = L"Desk";
        request(L"\"a\"");
        check(microphonePrompts==3,"Ask before using another input");
        options[pref::microphone] = 1;
        request(L"\"NotAllowedError\"");
        check(microphonePrompts==3,"Respect the global microphone block");
        options[pref::microphone] = 0;
        check(library.setMicrophone(microphoneOrigin,L"Disconnected"),"Unplug the replacement");
        microphoneChoice = IDNO;
        request(L"\"NotAllowedError\"");
        request(L"\"NotAllowedError\"");
        check(microphonePrompts==4 && !library.microphone(microphoneOrigin),"Keep a site denial");
        std::puts("Microphone picker, permission persistence, device replacement and blocking passed");
    }

    void checkSettings(TestSite& site) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        visit(site.url(12));
        wait(12);
        auto view = current().view;
        key(VK_OEM_COMMA);
        pump(270);
        check(panel==settings && has({section,pref::extensions}) && !has({location}) && !has({pin,0}) &&
              !(GetWindowLongPtr(content,GWL_STYLE)&WS_VISIBLE),"Full settings view replaces page and sidebar");
        check(has({preference,pref::defaultBrowser}),"Default browser control in general settings");
        screenshot(1280,820,1,L".deps/settings.png");
        screenshot(764,478,1,L".deps/settings-small.png");
        menuPick = Action(3);
        click({preference,pref::home});
        menuPick = none;
        check(editing==homeField,"Home address editor");
        type(site.url(15));
        check(options.homepage==site.url(15) && panel==settings && current().view==view,
              "Save a custom home page without navigating");
        check(dispatchShortcut(VK_TAB,false,false,false,false),"Settings keyboard navigation");
        click({section,pref::privacy});
        pump(250);
        check(has({preference,pref::googleSuggestions}) && !options[pref::googleSuggestions],
              "Offer Google predictions as an opt-in privacy setting");
        click({preference,pref::googleSuggestions});
        check(loadPreferences(profileDirectory()/"preferences.dat")[pref::googleSuggestions],
              "Save the prediction preference");
        click({section,pref::search});
        pump(270);
        check(options[pref::engine]==0 && has({chooseEngine,7}),"Default engine and available alternatives");
        screenshot(1280,820,1,L".deps/default-engines.png");
        click({chooseEngine,1});
        check(options[pref::engine]==1,"Choose Google");
        screenshot(1280,820,1,L".deps/engines.png");
        screenshot(1600,1025,1.25f,L".deps/engines-125.png");
        click({section,pref::appearance});
        pump(250);
        screenshot(1280,820,1,L".deps/appearance.png");
        click({preference,pref::landscape});
        check(prefs.landscape,"Toggle home background");
        click({filter});
        SetWindowText(edit,L"camera");
        check(has({preference,pref::camera}) && !has({preference,pref::bookmarks}),"Accent-insensitive settings search");
        check(dispatchShortcut(VK_ESCAPE,false,false,false,false),"Clear settings query");
        click({section,pref::permissions});
        pump(260);
        screenshot(1280,820,1,L".deps/permissions.png");
        click({preference,pref::mute});
        BOOL muted = FALSE;
        auto media = QUERY(current().web.Get(),ICoreWebView2_8);
        check(media && SUCCEEDED(media->get_IsMuted(&muted)) && muted,"Apply audio policy to current page");
        check(dispatchShortcut(VK_NEXT,false,false,false,false),"Page down settings");
        pump(240);
        check(has({preference,pref::localFonts}),"Scroll to last permission");
        click({section,pref::accessibility});
        click({preference,pref::motion});
        click({section,pref::extensions});
        pump(680);
        check(panel==addons && has({installed}) && !has({barEntry,0}),"Integrated extension store");
        click({filter});
        SetWindowText(edit,L"traduction");
        check(has({installDeepL}) && !has({installDark}),"Catalog category search");
        check(dispatchShortcut(VK_ESCAPE,false,false,false,false),"Clear extension query");
        click({section,pref::extensions});
        check(panel==none && current().view==view,"Close the active store and preserve its tab");
        command({settings});
        click({section,pref::downloads});
        click({section,pref::downloads});
        check(panel==none,"Close the active downloads section");
        openExtensionStore();
        click({leaveHub});
        check(panel==none && current().view==view && has({location}),"Return to original tab unchanged");
        open({site.url(13),{}});
        wait(13);
        media = QUERY(current().web.Get(),ICoreWebView2_8);
        check(media && SUCCEEDED(media->get_IsMuted(&muted)) && muted,"Apply audio policy to new page");
        save();
        std::puts("Full settings, provider selection, search, live policies and catalog navigation passed");
    }

    void checkSettingsRestore() {
        using enum Action;
        check(options[pref::engine]==1 && !options[pref::motion] && prefs.landscape && options[pref::mute],
              "Preferences survive restart");
        check(options[pref::googleSuggestions],"Keep predictions enabled after restart");
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,820,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        key(VK_OEM_COMMA);
        click({section,pref::privacy});
        click({preference,pref::googleSuggestions});
        check(!loadPreferences(profileDirectory()/"preferences.dat")[pref::googleSuggestions],
              "Disable predictions independently of the search engine");
        click({leaveHub});
    }

    std::filesystem::path captureDestination() override {
        return std::filesystem::absolute(".deps/full-page.png");
    }

    void checkStore(TestSite& site, const Product& product) {
        using enum Action;
        std::printf("Testing %s\n",product.folder);
        auto output = std::filesystem::absolute(".deps/offline");
        if (product.install==installSingle) {
            std::filesystem::create_directories(output);
            options.destination = output.wstring();
            options[pref::askPath] = 0;
        }
        auto size = [&](int w, int h) {
            SetWindowPos(window,HWND_BOTTOM,-25000,-25000,std::lround(w*scale),std::lround(h*scale),
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
        };
        size(1280,820);
        visit(site.url(12));
        wait(12);
        openExtensionStore();
        check(pump(5000,[&] { return current().web && !current().creating; }),"Load store");
        pump(550);
        for (auto& entry : products) {
            auto dir = extensionsDirectory()/entry.folder;
            auto pages = extensionPages(dir);
            check((!pages.popup.empty() || !pages.options.empty() || entry.install==installPip) &&
                  !extensionIcon(dir).empty(),"Catalog bundle includes an action and icon");
        }
        if (product.install==installDark) {
            screenshot(1280,820,1,L".deps/store.png");
            click({pageDown});
            pump(250);
            check(has({pageUp}),"Reach the second catalog page");
            // Changing the grid size here also changes which products fit on the first page.
            screenshot(std::lround(width*scale),std::lround(height*scale),scale/densityScale[prefs.density],
                       L".deps/store-extra.png");
            click({pageUp});
            pump(250);
            screenshot(1600,1025,1.25f,L".deps/store-125.png");
            screenshot(1920,1230,1.5f,L".deps/store-150.png");
            screenshot(764,478,1,L".deps/store-small.png");
            size(764,478);
            std::vector<Action> seen;
            for (int n=0; n<10; ++n) {
                for (auto& entry : products) if (has({entry.install})) seen.push_back(entry.install);
                if (!has({pageDown})) break;
                click({pageDown});
            }
            check(seen.size()==std::size(products) && seen.back()==installCookies && has({pageUp}),
                  "Browse every catalog page in a narrow window");
            size(1280,820);
            click({installed});
            check(!has({installDark}) && has({installLocal}),"Empty installed view retains local import");
            click({explore});
            click({installDark});
            check(confirmation.find(product.name)!=std::wstring::npos && shortcuts.empty(),
                  "Decline installation without profile changes");
        }
        acceptInstall = true;
        if (product.install==installDeepL) {
            click({filter});
            SetWindowText(edit,L"traduction");
            check(has({installDeepL}) && !has({installDark}),"Select a filtered catalog entry");
        }
        while (!has({product.install}) && has({pageDown})) click({pageDown});
        click({product.install});
        check(pump(8000,[&]{return shortcuts.size()==1 && has({toggleExtension,0});}),"Add catalog package");
        check(confirmation.find(product.name)!=std::wstring::npos,"Name the requested extension");
        check(!has({product.install}),"Catalog item belongs to the installed package");
        if (panel!=none) click({leaveHub});
        pump(600);
        if (prefs.active!=0) select(0);
        visit(site.url(13));
        wait(13);
        pump(850);
        auto bannerHidden = [&] {
            return scriptResult(current().web.Get(),LR"JS((()=>{
                const banner = document.body.appendChild(document.createElement('aside'));
                banner.id = 'cookie-notice';
                banner.textContent = 'Cookies';
                return getComputedStyle(banner).display === 'none' && document.querySelector('main').offsetHeight > 0;
            })())JS")==L"true";
        };
        if (product.install==installCookies) {
            check(bannerHidden(),"Hide a cookie notice without hiding the page");
            key('W');
            check(pump(10000,engineStopped),"Stop the engine with the cookie filter enabled");
            visit(site.url(13));
            wait(13);
            pump(850);
            check(bannerHidden(),"Keep the cookie filter after restarting WebView2");
        }
        if (product.install==installDark) {
            check(scriptResult(current().web.Get(),
                LR"(document.documentElement.dataset.darkreaderMode==='dynamic' && document.querySelectorAll('style.darkreader').length>0)") == L"true",
                "Dark Reader styles a local document");
        }
        if (product.install==installVolume || product.install==installSpeed) {
            scriptResult(current().web.Get(),LR"JS((()=>{
                const video = document.body.appendChild(document.createElement('video'));
                video.muted = true;
                video.width = 460;
                video.height = 290;
                const sound = new Uint8Array(80044);
                const header = new DataView(sound.buffer);
                sound.set([...('RIFF    WAVEfmt ')].map(c=>c.charCodeAt(0)));
                sound.set([100,97,116,97],36);
                for (const [at,value] of [[4,80036],[16,16],[20,65537],[24,8000],[28,8000],[32,524289],[40,80000]])
                    header.setUint32(at,value,true);
                sound.fill(128,44);
                video.src = URL.createObjectURL(new Blob([sound],{type:'audio/wav'}));
                video.play();
            })())JS");
            pump(1100);
        }
        if (product.install==installPip) {
            scriptResult(current().web.Get(),LR"JS((()=>{
                const canvas=document.createElement('canvas'), ctx=canvas.getContext('2d');
                const v=document.body.appendChild(document.createElement('video'));
                v.muted=true;
                v.srcObject=canvas.captureStream(10);
                setInterval(()=>ctx.fillRect(0,0,50,50),100);
                v.play();
            })())JS");
            pump(800);
        } else if (product.install==installCapture) {
            scriptResult(current().web.Get(),L"document.body.style.minHeight='2480px'");
        } else if (product.install==installSingle) {
            scriptResult(current().web.Get(),LR"JS((()=>{
                document.body.appendChild(document.createElement('img')).src='/badge.svg';
                document.body.append('Brume offline example');
            })())JS");
        }
        openExtensionStore();
        click({installed});
        check(pump(6000,[&] { return has({toggleExtension,0}); }),"Detect installed catalog package");
        check(!has({product.install}),"Never offer duplicate installation");
        check(has({launchExtension,0}) && has({removeExtension,0}),"Installed view offers launch and removal");
        if (product.install==installVolume) screenshot(960,620,1,L".deps/store-installed.png");
        click({launchExtension,0});
        if (product.install==installCapture) {
            check(pump(8000,[&] { return !transfers.empty() && transfers[0]->available; }),"Full-page PNG saved");
            Gdiplus::Bitmap image(captureDestination().c_str());
            check(image.GetWidth()>500 && image.GetHeight()>=2480,"PNG includes content beyond the viewport");
        } else if (product.install==installPip) {
            pump(800);
            check(scriptResult(current().web.Get(),L"!!document.pictureInPictureElement")==L"true","Video enters picture-in-picture");
            click({extensionButton,0});
            pump(450);
            check(scriptResult(current().web.Get(),L"!!document.pictureInPictureElement")==L"false","Exit picture-in-picture");
        } else {
            check(pump(9500,[&] { return flyout && flyout->loaded && flyout->shown; }),"Display extension from store");
            pump(800);
            check(flyout && flyout->web && flyout->id==shortcuts[0].id &&
                  scriptResult(flyout->web.Get(),L"document.body.innerText.trim().length>0")==L"true","Live extension UI");
        }
        if (product.install==installCookies)
            check(scriptResult(flyout->web.Get(),L"document.querySelector('#toggle').innerText.includes('127.0.0.1')")==L"true",
                  "Offer a cookie banner exception for the active site");
        if (product.install==installLanguage) {
            check(scriptResult(flyout->web.Get(),L"document.querySelector('#welcome').hostname")==L"\"languagetool.org\"",
                  "LanguageTool offers its consent page");
            scriptResult(flyout->web.Get(),L"document.querySelector('#options').click()");
            pump(1100);
            check(flyout && scriptResult(flyout->web.Get(),L"location.pathname")==L"\"/options/options.html\"",
                  "LanguageTool options remain accessible without consent");
        }
        if (product.install==installShazam) {
            check(scriptResult(flyout->web.Get(),
                LR"(document.documentElement.dataset.brumeCapture==='active'||document.querySelector('#brume-audio-unavailable a')?.hostname==='www.shazam.com')")==L"true",
                "Shazam either receives a stream or offers its official website");
        }
        if (product.install==installSingle) {
            scriptResult(flyout->web.Get(),L"document.querySelector('button').click()");
            check(pump(14000,[&] { return !transfers.empty() && transfers[0]->available; }),"Offline HTML saved");
            auto path = transfers[0]->file.path;
            check(path.parent_path()==output && path.extension()==L".html","Download directory and HTML filename");
            std::ifstream in(path,std::ios::binary);
            std::string html((std::istreambuf_iterator<char>(in)),{});
            check(html.find("Brume offline example")!=html.npos && html.find("data:image/")!=html.npos &&
                  html.find("src=\"/badge.svg\"")==html.npos,"SingleFile embeds an HTTP image");
            DWORD length = 0;
            auto bytes = reinterpret_cast<const BYTE*>(html.data());
            auto flags = CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF;
            check(CryptBinaryToStringW(bytes,DWORD(html.size()),flags,nullptr,&length),"Offline encoding length");
            std::wstring encoded(length,0);
            check(CryptBinaryToStringW(bytes,DWORD(html.size()),flags,encoded.data(),&length),"Offline encoding");
            encoded.resize(length);
            auto read = L"(()=>{const f=document.body.appendChild(document.createElement('iframe'));"
                        L"f.sandbox='allow-same-origin'; f.srcdoc=\"<meta http-equiv='Content-Security-Policy' "
                        L"content=\\\"default-src 'none'; img-src data:\\\">\"+atob('"+encoded+L"');})()";
            scriptResult(current().web.Get(),read.c_str());
            pump(400);
            check(scriptResult(current().web.Get(),
                  LR"(document.querySelector('iframe').contentDocument.querySelector('img')?.naturalWidth)")==L"56",
                  "Read the archived image with all network access disabled");
        }
        if (product.install==installDark)
            check(scriptResult(flyout->web.Get(),L"document.body.innerText.includes('127.0.0.1')")==L"true",
                  "Dark Reader addresses the active site");
        if (product.install==installVolume || product.install==installSpeed) {
            bool volume = product.install==installVolume;
            scriptResult(flyout->web.Get(),volume ? LR"(document.querySelector('button[value="50"]').click())" :
                LR"([...document.querySelectorAll('button')].find(b=>b.textContent.trim()==='1.5').click())");
            pump(500);
            check(scriptResult(current().web.Get(),volume ? L"document.querySelector('video').volume" :
                  L"document.querySelector('video').playbackRate")==(volume ? L"0.5" : L"1.5"),"Media control on active tab");
            if (volume) {
                closeExtension();
                scriptResult(current().web.Get(),
                    LR"(document.dispatchEvent(new CustomEvent('brume-restore-volume',{detail:15})))");
                pump(250);
                check(scriptResult(current().web.Get(),L"document.querySelector('video').volume")==L"0.5",
                      "Page events cannot change the extension level");
                check(scriptResult(current().web.Get(),LR"JS((()=>{
                    const video = document.querySelector('video');
                    video.volume = 0.81;
                    video.dispatchEvent(new Event('play'));
                    video.dispatchEvent(new Event('loadedmetadata'));
                    const level = video.volume;
                    video.volume = 0.5;
                    return level;
                })())JS")==L"0.81","Keep a later manual volume on playback and metadata updates");
                auto original = current().view;
                prefs.limit = 2;
                open({site.url(14),{}});
                wait(14);
                scriptResult(current().web.Get(),L"document.body.appendChild(document.createElement('video'));0");
                pump(250);
                check(scriptResult(current().web.Get(),L"document.querySelector('video').volume")==L"1",
                      "Another tab keeps its own level");
                close(prefs.active);
                wait(13);
                check(current().view==original && scriptResult(current().web.Get(),
                      L"document.querySelector('video').volume")==L"0.5","Preserve the level on the live tab");
                scriptResult(current().web.Get(),LR"(const clip=document.querySelector('video');
                    clip.removeAttribute('src');clip.load())");
                check(pump(3000,[&]{return !current().protectedPage();}),"Release the tab after playback stops");
                prefs.limit = 1;
                open({site.url(14),{}});
                wait(14);
                check(pump(1500,[&]{return !outgoing && loaded()==1 && !tabs.front()->live();}),
                      "Discard the previous controller after the switch");
                close(prefs.active);
                wait(13);
                pump(500);
                check(current().view!=original && current().volume==50,"Retain the level after a controller is discarded");
                scriptResult(current().web.Get(),LR"(const v=document.body.appendChild(document.createElement('video'));
                    v.dispatchEvent(new Event('loadedmetadata'));0)");
                check(scriptResult(current().web.Get(),L"document.querySelector('video').volume")==L"0.5",
                      "Restore the level in the new controller");
                click({extensionButton,0});
                check(pump(6000,[&] { return flyout && flyout->loaded && flyout->shown; }),"Reopen volume panel");
                pump(300);
                check(scriptResult(flyout->web.Get(),L"document.querySelector('input').valueAsNumber")==L"50",
                      "Retain the level on the original tab");
                scriptResult(flyout->web.Get(),LR"(document.querySelector('button[value="100"]').click())");
                pump(250);
                check(scriptResult(current().web.Get(),L"document.querySelector('video').volume")==L"1","Reset volume");
            }
        }
        closeExtension();
        openExtensionStore();
        click({installed});
        check(pump(6000,[&] { return has({toggleExtension,0}); }),"Refresh store");
        click({toggleExtension,0});
        check(pump(6000,[&] { return shortcuts.empty() && !has({launchExtension,0}); }),"Disable store package");
        if (product.install==installCookies) {
            click({leaveHub});
            visit(site.url(14));
            wait(14);
            pump(450);
            check(!bannerHidden(),"Leave cookie notices visible after disabling the filter");
        }
        std::printf("Catalog install, UI and disable passed for %s\n",product.folder);
    }

    void checkExtensionList() {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,900,620,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        for (auto action : {favorites,history,importer}) {
            click({action,-2});
            check(panel==action,"Open a library panel from its button");
            click({action,-2});
            check(panel==none,"Close the library panel with the same button");
        }
        MSG pending{};
        for (auto action : {menu,glass,memory}) {
            PostMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,center({action}));
            click({action});
            check(!PeekMessage(&pending,window,WM_LBUTTONDOWN,WM_LBUTTONDOWN,PM_REMOVE),"Consume the menu dismissal");
        }
        PostMessage(window,WM_LBUTTONDOWN,MK_LBUTTON,center({downloads}));
        click({menu});
        check(PeekMessage(&pending,window,WM_LBUTTONDOWN,WM_LBUTTONDOWN,PM_REMOVE),"Preserve a different button click");
        for (int i=0;i<18;++i) shortcuts.push_back({std::wstring(32,wchar_t('a'+i)),L"Example "+std::to_wstring(i)});
        library.saveShortcuts(shortcuts);
        recalculate();
        check(has({extensionButton,0}) && !has({extensionButton,17}),"Keep the address bar usable with many extensions");
        click({addons,-2});
        auto& popup = toolbarMenu;
        check(popup.hwnd && popup.extensions && popup.rows>0 && popup.rows<18,"List overflow extensions in a scrollable menu");
        clickFromPopup(popup.hwnd,{addons,-2});
        check(!popup.hwnd && panel==none,"A second puzzle click closes the menu after deactivation");
        click({addons,-2});
        clickFromPopup(popup.hwnd,{downloads});
        check(popup.hwnd && !popup.extensions,"Switch directly from extensions to downloads");
        clickFromPopup(popup.hwnd,{downloads},WM_LBUTTONDBLCLK);
        check(!popup.hwnd,"A rapid repeat closes downloads without reopening");
        click({downloads});
        clickFromPopup(popup.hwnd,{addons,-2});
        check(popup.hwnd && popup.extensions,"Switch directly from downloads to extensions");
        SendMessage(popup.hwnd,WM_ACTIVATE,WA_INACTIVE,0);
        check(pump(500,[&]{return !popup.hwnd;}),"Dismiss the toolbar popup on outside activation");
        click({downloads});
        check(dispatchShortcut(VK_ESCAPE,false,false,false,false) && pump(500,[&]{return !popup.hwnd;}),
              "Escape dismisses downloads when the owner has focus");
        click({addons,-2});
        check(popup.hwnd && popup.extensions,"Reopen the list on the next click");
        menuClick(popup.width-30,popup.header+popup.row/2);
        check(popup.hwnd && !has({extensionButton,0}) && has({extensionButton,1}) &&
              library.hiddenExtensions().contains(shortcuts[0].id),"Hide a shortcut by ID without disabling it");
        SendMessage(popup.hwnd,WM_MOUSEWHEEL,MAKEWPARAM(0,WORD(-20*WHEEL_DELTA)),0);
        check(popup.offset+popup.rows==18,"Scroll to the last extension");
        menuClick(popup.width-30,popup.header+popup.row*popup.rows-20);
        check(hiddenExtensions.contains(shortcuts.back().id),"Toggle an overflowing extension");
        menuClick(popup.width-102,24);
        check(!has({extensionButton,1}) && shortcuts.size()==18 && hiddenExtensions.size()==18,
              "Fold every shortcut into the puzzle button");
        menuClick(popup.width-102,24);
        check(has({extensionButton,0}) && hiddenExtensions.empty(),"Restore shortcuts in original order");
        SendMessage(popup.hwnd,WM_KEYDOWN,VK_ESCAPE,0);
        check(!popup.hwnd,"Dismiss the extension menu");
        rightClick({extensionButton,0},toggleShortcut);
        std::swap(shortcuts.front(),shortcuts[1]);
        recalculate();
        check(has({extensionButton,0}) && !has({extensionButton,1}),"Keep visibility after reordering");
    }

    void checkToolbar(TestSite& site) {
        using enum Action;
        auto folder = extensionsDirectory() / "uBOL";
        check(!extensionIcon(folder).empty(),"Read declared extension icon");
        openExtensionStore();
        check(pump(6000,[&] { return current().web && !current().creating; }),"Toolbar host");
        pump(450);
        installModule(folder);
        check(pump(6000,[&] { return has({toggleExtension,0}) && !shortcuts.empty(); }),
              "Installed extension shortcut");
        check(iconFor(shortcuts[0].id)!=nullptr,"Installed icon");
        click({leaveHub});
        check(!current().web && has({extensionButton,0}),"Keep shortcuts after host shutdown");

        library.remember({site.url(19),L"Lecture"},true);
        readBookmarks();
        recalculate();
        click({barEntry,0});
        wait(19);
        check(tabs.size()==1,"Bookmark reuses empty workspace");
        UINT32 pid = 0;
        current().web->get_BrowserProcessId(&pid);
        auto process = OpenProcess(SYNCHRONIZE,FALSE,pid);
        check(process!=nullptr,"Identify temporary browser process");
        key('W');
        check(!current().live(),"Return to empty workspace");
        bool exited = pump(8000,[&] { return WaitForSingleObject(process,0)==WAIT_OBJECT_0; });
        CloseHandle(process);
        check(exited,"Wait for the browser engine to fully exit");
        rightClick({barEntry,0},hideBookmark);
        library.remember({site.url(19),L"Lecture"},true);
        readBookmarks();
        recalculate();
        check(!has({barEntry,0}) && library.search(true,L"Lecture",0,10).size()==1,
              "Hide bookmark without deleting it or restoring it on reimport");
        ImportData data;
        data.bookmarks = {
            {L"https://developer.mozilla.org/fr/",L"MDN Web Docs"},
            {L"https://www.openstreetmap.org/",L"OpenStreetMap"},
            {L"https://www.figma.com/",L"Figma"},
            {L"https://www.notion.com/",L"Notes"}
        };
        check(library.merge(data,true,false).bookmarks==4,"Add toolbar examples");
        readBookmarks();
        command({density,2});
        save();
    }

    void checkRapidReopen(TestSite& site) {
        using enum Action;
        for (int i=0; i<5; ++i) {
            key('L');
            type(site.url(24+i));
            wait(24+i);
            key('W');
            check(!current().live(),"Return to empty workspace");
            click({extensionButton,0});
            check(pump(12000,[&] { return flyout && flyout->loaded; }),"Open panel after closing last tab");
            clickFromPopup(flyout->hwnd,{extensionButton,0});
            check(!flyout,"Second click closes panel");
            openExtensionStore();
            check(pump(10000,[&] { return current().web && has({toggleExtension,0}); }),"Reopen manager");
            click({leaveHub});
            check(!current().live(),"Release manager");
        }
        check(pump(10000,engineStopped),"Stop engine after rapid switches");
        check(report("After 5 restart cycles").processes==1,"No leftover browser process");
    }

    std::wstring panelValue(LPCWSTR script) {
        auto result = std::make_shared<std::wstring>();
        auto hr = flyout->web->ExecuteScript(script,HANDLER(ICoreWebView2ExecuteScriptCompletedHandler,
            [result](HRESULT,LPCWSTR json){ *result=json ? json : L"null"; }));
        check(SUCCEEDED(hr) && pump(3000,[&]{return !result->empty();}),"Read panel");
        return *result;
    }

    RECT panelBounds() {
        RECT panelRect{}, client{};
        GetWindowRect(flyout->hwnd,&panelRect);
        GetClientRect(window,&client);
        MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&client),2);
        Target anchor = has({Action::extensionButton,0}) ? Target{Action::extensionButton,0} : Target{Action::addons,-2};
        auto button = std::find_if(controls.begin(),controls.end(),[&](auto& c){
            return c.target==anchor;
        });
        check(button!=controls.end(),"Active popup button");
        auto icon = pixels(button->box,scale);
        MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&icon),2);
        check((GetWindowLongPtr(flyout->hwnd,GWL_STYLE)&WS_CAPTION)==0,"No popup title bar");
        check(panelRect.left>=client.left && panelRect.right<=client.right &&
              panelRect.top>=icon.bottom && panelRect.bottom<=client.bottom &&
              panelRect.top-icon.bottom<=int(GetDpiForWindow(window)/24) &&
              panelRect.left<icon.left && panelRect.right>icon.right,"Popup under toolbar button");
        return panelRect;
    }

    void checkSitePanel(bool classic) {
        check(pump(7000,[&] { return flyout && flyout->shown && flyout->loaded &&
            flyout->size.cx<340; }),"Compact site panel");
        auto before = panelBounds();
        check(panelValue(L"document.querySelector('#hostname')?.textContent.includes('127.0.0.1')")==L"true",
            "Popup displays the site's actual host");
        panelValue(LR"((()=>{chrome.tabs.query({active:true,currentWindow:true},items=>{
            const target=items[0];
            window.testTab=target?.id;
            window.testPage=target?.url;
        })})())");
        pump(200);
        check(panelValue(L"window.testPage")==L"\""+current().page.url+L"\"","Popup targets selected tab");
        if (!classic) return;
        check(panelValue(L"Number(new URL(location.href).searchParams.get('tabId'))===window.testTab")==L"true",
              "Pass exact tab id to uBlock");
        panelValue(L"document.getElementById('moreButton').click()");
        check(pump(2000,[&]{return flyout && panelBounds().bottom>before.bottom+10;}),"Expand official popup");
        panelValue(L"document.getElementById('moreButton').click()");
        check(pump(2000,[&]{return flyout && flyout->size.cx>550;}),"Show advanced domain column");
        check(pump(1500,[&]{return panelValue(L"document.getElementById('firewall').getBoundingClientRect().left>=-1")==L"true";}),
              "Keep the advanced column visible");
        panelValue(L"document.getElementById('lessButton').click()");
        check(pump(2000,[&]{return flyout && flyout->size.cx<340;}),"Hide advanced column");
        panelValue(L"document.getElementById('lessButton').click()");
        check(pump(2000,[&]{return flyout && panelBounds().bottom<=before.bottom+2;}),"Shrink official popup");
    }

    void checkFormTarget() {
        panelValue(LR"JS(window.formTarget=null;
            Promise.all([{active:true},{active:true,currentWindow:true},{active:true,lastFocusedWindow:true},
                {active:true,windowId:chrome.windows.WINDOW_ID_CURRENT}].map(filter=>chrome.tabs.query(filter)))
                .then(groups=>window.formTarget=groups.every(tabs=>tabs.length===1 && tabs[0].id===groups[0][0].id)
                    ? groups[0][0].url : 'ambiguous'))JS");
        check(pump(3000,[&] { return flyout && panelValue(L"window.formTarget")==L"\""+current().page.url+L"\""; }),
              "Direct active-tab queries to the login form");
    }

    void checkSecurePassLogin() {
        auto panel = flyout;
        auto source = current().view;
        auto count = tabs.size();
        auto button = LR"JS((()=>{
            const el=Array.from(document.querySelectorAll('button')).find(b=>/bitdefender/i.test(b.innerText));
            if(!el)return [];
            const r=el.getBoundingClientRect();
            return [Math.floor(r.x+r.width/2),Math.floor(r.y+r.height/2)];
        })())JS";
        int x=0,y=0;
        check(pump(6000,[&] {
            return swscanf(scriptResult(panel->web.Get(),button).c_str(),L"[%d,%d]",&x,&y)==2;
        }),"Find the official SecurePass login button");
        for (bool press : {true,false}) {
            auto event = std::wstring(L"{\"type\":\"")+(press?L"mousePressed":L"mouseReleased")+
                         L"\",\"x\":"+std::to_wstring(x)+L",\"y\":"+std::to_wstring(y)+
                         L",\"button\":\"left\",\"buttons\":"+(press?L"1":L"0")+L",\"clickCount\":1}";
            check(SUCCEEDED(panel->web->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent",event.c_str(),nullptr)),
                  "Click the SecurePass login button");
        }
        check(pump(7000,[&] {return panel->signingIn && panel->settings && flyout==panel;}),
              "The original extension window now hosts sign-in");
        check(pump(14000,[&] {
            return flyout==panel && scriptResult(panel->web.Get(),
                LR"(location.origin==='https://login.bitdefender.com' && !!document.querySelector('input'))")==L"true";
        }),"Load Bitdefender's sign-in form without entering credentials");
        check(current().view==source && tabs.size()==count,"Keep authentication out of ordinary tabs");
        std::puts("SecurePass sign-in window and official Bitdefender form passed");
    }

    void checkSecurePassPins(TestSite& site) {
        prefs.limit = 1;
        auto previous = current().page.url;
        open({L"https://www.youtube.com/",{}});
        auto youtube = [&] {
            check(pump(18000,[&]{return current().pageReady && !current().loading;}) &&
                  scriptResult(current().web.Get(),LR"(!!document.querySelector('ytd-app'))")==L"true",
                  "Render the YouTube application");
        };
        youtube();
        UINT32 before = 0, after = 0;
        current().web->get_BrowserProcessId(&before);
        close(prefs.active);
        check(current().page.url==previous,"Return to the discarded tab");
        prefs.limit = 3;
        prefs.pins = {{L"https://www.youtube.com/",{}},{L"https://www.google.com/",{}},
                      {site.url(72),{}},{site.url(73),{}},{site.url(74),{}}};
        for (int i : {0,1,2,0,1,3,4,0,4}) {
            openPin(i);
            pump(80);
        }
        wait(74);
        current().web->get_BrowserProcessId(&after);
        check(before && after && before!=after,"Do not attach to an exiting browser process");
        openPin(0);
        youtube();
        openPin(1);
        check(pump(15000,[&]{return current().pageReady && !current().loading;}) &&
              scriptResult(current().web.Get(),L"document.body.childElementCount>0")==L"true",
              "Open a second external pin after controller teardown");
        check(tabs.size()==6 && loaded()<=3,"Restore pins without duplicates");
        while (tabs.size()>1) close(int(tabs.size())-1);
        wait(21);
        std::puts("YouTube and Google pins with SecurePass across engine restart passed");
    }

    void checkToolbarRestore(TestSite& site) {
        using enum Action;
        check(!current().live() && prefs.density==2 && has({barEntry,0}),"Restored UI preferences");
        check(has({extensionButton,0}) && iconFor(shortcuts.at(0).id),"Cold toolbar with real icon");
        Color red;
        auto badge = iconFor(shortcuts.at(0).id);
        check(badge->GetPixel(16,7,&red)==Ok && red.GetRed()>100 && red.GetGreen()<35 && red.GetAlpha()>240,
              "Restored uBlock icon pixels");
        command({density,1});
        screenshot(1500,910,1,L".deps/toolbar.png");
        screenshot(1500,910,1.25f,L".deps/toolbar-125.png");
        screenshot(1500,910,1.5f,L".deps/toolbar-150.png");
        check(library.hiddenFromBar(site.url(19)) && !has({barEntry,4}),"Retain hidden bookmark on restart");
        click({favorites,-2});
        click({filter});
        SetWindowText(edit,L"Lecture");
        rightClick({openEntry,0},showBookmark);
        check(has({barEntry,4}) && !library.hiddenFromBar(site.url(19)),"Restore bookmark in the bar");
        rightClick({barEntry,4},eraseEntry);
        check(!has({barEntry,4}) && library.search(true,L"Lecture",0,10).empty(),"Delete the selected bookmark");
        check(library.search(true,L"Figma",0,10).size()==1,"Keep neighboring bookmarks");
        check(library.search(false,site.url(19),0,1).size()==1,"Keep history after bookmark deletion");
        click({leaveHub});
        key('L');
        type(site.url(20));
        wait(20);
        rightClick({extensionButton,0},toggleShortcut);
        click({addons,-2});
        menuClick(84,toolbarMenu.header+toolbarMenu.row/2);
        check(!toolbarMenu.hwnd && !has({extensionButton,0}),"Launch a hidden extension from the list");
        checkSitePanel(false);
        SendMessage(flyout->hwnd,WM_KEYDOWN,VK_ESCAPE,0);
        check(pump(2000,[&]{return !flyout;}),"Escape closes Lite");
        click({addons,-2});
        menuClick(toolbarMenu.width-30,toolbarMenu.header+toolbarMenu.row/2);
        SendMessage(toolbarMenu.hwnd,WM_KEYDOWN,VK_ESCAPE,0);
        click({extensionButton,0});
        click({extensionButton,0});
        check(!flyout,"Cancel popup during creation");
        key('W');
        std::puts("Persistent local site preference survived full engine restart");
        click({extensionButton,0});
        check(pump(10000,[&] { return flyout && flyout->loaded; }),"Open uBlock Origin Lite");
        check(flyout->url.ends_with(L"/dashboard.html"),"Lite settings");
        checkGroup(flyout->web.Get());
        auto weak = std::weak_ptr(flyout);
        SendMessage(flyout->hwnd,WM_CLOSE,0,0);
        check(weak.expired() && !current().live(),"Release extension panel on empty workspace");
        check(pump(10000,engineStopped),"Release engine after closing extension panel");
        checkRapidReopen(site);
        rightClick({extensionButton,0},manageExtension);
        check(pump(7000,[&] { return panel==addons && has({toggleExtension,0}); }),"Manage extension from icon");
        screenshot(960,620,1,L".deps/selected.png");
        screenshot(764,478,1,L".deps/selected-small.png");
        click({toggleExtension,0});
        check(pump(5000,[&] { return shortcuts.empty(); }),"Hide disabled extension");
        check(library.shortcuts().empty(),"Clear cached shortcuts");
        click({toggleExtension,0});
        check(pump(5000,[&] { return !shortcuts.empty(); }),"Restore enabled extension");
        click({leaveHub});
        check(!current().live(),"Release empty host");
        auto fresh = prefs;
        for (int i=0; i<65; ++i)
            prefs.pins.push_back({L"https://example.org/" + std::to_wstring(i),L"Example"});
        recalculate();
        check(has({pin,0}) && !has({pin,67}),"Long pin list");
        for (int i=0; i<30; ++i) {
            POINT pt{int(45*scale),int(64*scale)};
            ClientToScreen(window,&pt);
            SendMessage(window,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),MAKELPARAM(pt.x,pt.y));
        }
        check(!has({pin,0}) && has({pin,67}),"Scroll to last pin");
        prefs = std::move(fresh);
        recalculate();
        std::puts("Extension toolbar, bookmark navigation, sizing and pin scrolling passed");
        openExtensionStore();
        check(pump(7000,[&] { return has({toggleExtension,0}); }),"Manage Lite");
        click({toggleExtension,0});
        check(pump(5000,[&] { return shortcuts.empty(); }),"Disable Lite before testing other extensions");
        click({leaveHub});
        for (auto [folder,page] : {std::pair{"uBO",L"/popup-fenix.html"},
                                   {"Bitwarden",L"/popup/index.html"},
                                   {"SecurePass",L"/data/default_popup.html"}}) {
            key('L');
            type(site.url(15));
            wait(15);
            openExtensionStore();
            check(pump(7000,[&] { return current().web && has({toggleExtension,0}); }),"Open extension manager");
            std::printf("Installing %s in the test profile\n",folder);
            installModule(extensionsDirectory()/folder);
            check(pump(10000,[&] { return shortcuts.size()==1; }),"Extension installed");
            if (std::string_view(folder)=="uBO") pump(6500);
            if (std::string_view(folder)=="Bitwarden") pump(5500,[&] { return tabs.size()>1; });
            if (panel==addons) click({leaveHub});
            // Some extensions open a welcome tab on first install.
            while (tabs.size()>1) close(int(tabs.size())-1);
            wait(15);
            std::printf("%s navigating to the local form\n",folder);
            key('L');
            type(site.url(21));
            wait(21);
            current().web->ExecuteScript(L"document.querySelector('[autocomplete=username]').focus()",nullptr);
            click({extensionButton,0});
            check(pump(12000,[&] { return flyout && flyout->loaded; }),"Load extension panel");
            LPWSTR source = nullptr;
            flyout->web->get_Source(&source);
            std::wstring address = source ? source : L"";
            CoTaskMemFree(source);
            check(address.starts_with(L"chrome-extension://"+shortcuts[0].id+page),"Load declared extension interface");
            check(loaded()==1 && current().page.url==site.url(21),"Keep current page open");
            check(pump(4000,[&]{return flyout && flyout->shown;}),"Reveal extension popup");
            panelBounds();
            if (std::string_view(folder)=="uBO") {
                checkSitePanel(true);
                SendMessage(flyout->hwnd,WM_ACTIVATE,WA_INACTIVE,0);
                check(pump(2000,[&]{return !flyout;}),"Dismiss popup on outside click");
                click({extensionButton,0});
                check(pump(4000,[&]{return flyout && flyout->shown;}),"Reopen at same button");
            }
            if (std::string_view(folder)!="uBO") checkFormTarget();
            if (std::string_view(folder)=="SecurePass")
                check(flyout->size.cx==382 && flyout->size.cy==600,"Respect SecurePass dimensions");
            checkGroup(flyout->web.Get());
            std::printf("%s official panel opened\n",folder);
            bool securePass = std::string_view(folder)=="SecurePass";
            bool live = securePass && GetEnvironmentVariableW(L"BRUME_HTTPS_TEST",nullptr,0);
            if (live) checkSecurePassLogin();
            auto view = std::weak_ptr(flyout);
            key('T');
            check(view.expired(),"Close panel when switching tabs");
            key('W');
            wait(21);
            if (live) checkSecurePassPins(site);
            auto id = shortcuts.at(0).id;
            // Removing SecurePass opens its vendor's uninstall site in a separate window.
            std::printf("%s panel released, %s extension\n",folder,securePass ? "disabling" : "removing");
            bool changed = false;
            changeExtension(current().web.Get(),id,false,!securePass,[&](HRESULT status,auto items) {
                if (FAILED(status)) return;
                auto it = std::find_if(items.begin(),items.end(),[&](auto& item) { return item.id==id; });
                changed = securePass ? it!=items.end() && !it->enabled : it==items.end();
            });
            check(pump(6000,[&] { return changed; }),"Disable or remove tested extension");
            key('W');
            openExtensionStore();
            click({installed});
            check(pump(10000,[&] {
                return shortcuts.empty() && has({toggleExtension,0}) && has({toggleExtension,1})==securePass;
            }),"Refresh the installed extensions after restarting the engine");
            click({leaveHub});
            check(tabs.size()==1 && loaded()==0,"No live tab after extension change");
        }
    }

    void checkDirectClose(TestSite& site,const std::filesystem::path& profile) {
        using enum Action;
        key('L');
        SendMessage(edit,WM_CONTEXTMENU,WPARAM(edit),-1);
        check(editMenuSeen,"Address menu");
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,1280,800,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        type(site.url(22));
        wait(22);
        pump(650);
        current().web->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent",
            LR"({"type":"mousePressed","x":32,"y":32,"button":"right","buttons":2,"clickCount":1})",nullptr);
        current().web->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent",
            LR"({"type":"mouseReleased","x":32,"y":32,"button":"right","buttons":0,"clickCount":1})",nullptr);
        check(pump(4000,[&] { return pageMenuSeen; }),"Web page menu");
        std::puts("Address and web context menus passed");
        auto target = [&] {
            auto view = QUERY(current().web.Get(),ICoreWebView2_19);
            COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL level{};
            check(view && SUCCEEDED(view->get_MemoryUsageTargetLevel(&level)),"Read page memory target");
            return level;
        };
        auto low = [&] { return target()==COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW; };
        auto originalView = current().view;
        check(prefs.eco,"Global efficiency enabled by default");
        rightClick({memory},eco);
        check(!prefs.eco && !canTrim() && !low(),"Disable global efficiency");
        save();
        check(!loadSession(profile / "session.dat").eco,"Remember disabled setting");
        pump(2700);
        check(!low(),"Disabled efficiency does not trim");
        rightClick({memory},eco);
        check(prefs.eco && pump(4000,low),"Automatically reduce current page");
        current().web->ExecuteScript(L"window.scrollTo(0,320)",nullptr);
        check(pump(1500,[&] { return current().scrollY==320 && !low(); }),"Restore on scrolling");
        check(current().view==originalView,"Never reload the page to trim");
        key('L');
        type(site.url(25));
        wait(25);
        check(pump(4500,low),"Apply global efficiency to next navigation");
        check(pump(4000,[&] { return !low(); }),"Return to normal target after idle trim");
        open({site.url(26),{}});
        wait(26);
        check(pump(4500,low),"Apply global efficiency to new tab");
        rightClick({memory},eco);
        check(!prefs.eco && !low(),"Cancel reduction when disabled");
        key('W');
        wait(25);
        rightClick({memory},eco);
        check(pump(4500,low),"Apply to restored tab");
        visibility(true);
        visibility(false);
        check(pump(3000,[&] { return canTrim() && !low(); }),"Reset target after minimizing");
        auto coveredView = current().view;
        auto visible = [&] {
            BOOL value = FALSE;
            check(SUCCEEDED(current().controller->get_IsVisible(&value)),"Read page visibility");
            return value!=FALSE;
        };
        showHub(favorites);
        check(current().hiddenAt && !visible() && !low(),"Hide the covered surface");
        check(pump(3600,low) && !current().sleeping,"Reduce memory behind the library");
        setEco(false);
        check(!low() && !canTrim() && !visible(),"Cancel reduction behind the library");
        setEco(true);
        check(trimPage() && low(),"Re-enable reduction behind the library");
        visibility(true);
        setEco(false);
        visibility(false);
        check(pump(2800,[&]{return !current().suspending && !current().sleeping && !low();}),
              "Recover after minimizing while covered");
        check(!visible(),"Keep the restored page behind the library");
        showHub(none);
        check(visible() && !current().hiddenAt && current().view==coveredView,"Reveal without reload");
        setEco(true);
        showHub(favorites);
        showHub(none);
        check(visible() && !low(),"Rapid reveal stays responsive");
        current().nextTrim = GetTickCount64()+5500;
        current().web->ExecuteScript(L"window.scrollTo(0,2300)",nullptr);
        check(pump(3500,[&]{return current().scrollY>1800 && low();}),"Reduce sooner after scrolling several screens");
        current().web->ExecuteScript(L"window.scrollTo(0,2100)",nullptr);
        check(pump(1500,[&]{return current().scrollY==2100 && !low();}),"Restore on a short scroll");
        current().keep = true;
        showHub(history);
        current().hiddenAt = GetTickCount64()-8000;
        maintain();
        check(!trimPage() && !low() && !current().sleeping && !current().suspending,"Preserve covered protected tabs");
        showHub(none);
        check(!trimPage(),"Preserve protected tab");
        current().keep = false;
        current().audio = true;
        check(!trimPage(),"Preserve playing tab");
        current().audio = false;
        current().downloads = 1;
        check(!trimPage(),"Preserve downloads");
        current().downloads = 0;
        save();
        check(loadSession(profile / "session.dat").eco,"Remember enabled setting");
        std::puts("Global efficiency, page changes, activity, opt-out and protection passed");
        current().web->ExecuteScript(L"document.getElementById('field').focus(); document.title='Typing';",nullptr);
        check(pump(3000,[&] { return current().page.title==L"Typing"; }),"Focus local form");
        current().web->CallDevToolsProtocolMethod(L"Input.insertText",LR"({"text":"test"})",nullptr);
        check(pump(3000,[&] { return current().edited; }),"Protect unsaved input");
        check(!trimPage(),"Skip page being edited");
        open({site.url(23),{}});
        wait(23);
        maintain(true);
        check(tabs.front()->live(),"Keep edited tab during memory cleanup");
        click({closeTab,0});
        check(tabs.size()==1 && current().page.url==site.url(23),"Close edited background tab");
        current().downloads = 1;
        key('W');
        check(tabs.size()==1 && current().page.url.empty(),"Close tab with active transfer");
        key('T',true);
        wait(23);
        current().edited = true;
        current().downloads = 1;
        SendMessage(window,WM_CLOSE,0,0);
        check(!IsWindow(window) && !ready,"Exit with active input and transfer");
        check(pump(10000,engineStopped),"Stop runtime after direct close");
        std::puts("Direct close of edited tabs, active transfer and main window passed");
    }

    void checkFormFill(TestSite& site, const std::filesystem::path& folder) {
        using enum Action;
        SetWindowPos(window,HWND_BOTTOM,-25000,-25000,868,550,SWP_NOACTIVATE | SWP_SHOWWINDOW);
        auto module = folder/"test-form";
        check(std::filesystem::create_directory(module),"Create form extension");
        std::ofstream(module/"manifest.json") << R"({
            "name":"Test form", "version":"1.0", "manifest_version":3, "permissions":["tabs"],
            "action":{"default_popup":"panel.html"},
            "content_scripts":[{"matches":["http://127.0.0.1/*"],"js":["form.js"]}]
        })";
        std::ofstream(module/"form.js") << R"JS(
            chrome.runtime.onMessage.addListener(message=>{
                if(message!=='test-fill' || location.pathname!=='/page/21') return;
                document.querySelector('[autocomplete=username]').value='example';
                document.querySelector('[autocomplete=current-password]').value='test-only';
            });)JS";
        std::ofstream(module/"panel.html") << R"(<title>Test form</title><script src="panel.js"></script>)";
        std::ofstream(module/"panel.js") << R"JS(
            chrome.tabs.query({active:true,windowId:chrome.windows.WINDOW_ID_CURRENT},tabs=>{
                if(tabs.length===1) chrome.tabs.sendMessage(tabs[0].id,'test-fill');
            });)JS";
        prefs.limit = 3;
        visit(site.url(15));
        wait(15);
        openExtensionStore();
        check(pump(8000,[&]{
            return panel==addons && current().web && !current().creating && has({products[0].install});
        }),"Wait for the first page of the extension store");
        installModule(module);
        check(pump(8000,[&]{return shortcuts.size()==1;}),"Install loopback form extension");
        click({leaveHub});
        visit(site.url(21));
        wait(21);
        auto originalForm = current().web;
        open({site.url(21),{}});
        wait(21);
        click({extensionButton,0});
        check(pump(10000,[&]{return flyout && flyout->shown;}),"Open form popup");
        checkFormTarget();
        auto filled = LR"JS(document.querySelector('[autocomplete=username]').value==='example' &&
                            document.querySelector('[autocomplete=current-password]').value==='test-only')JS";
        check(pump(3000,[&] { return scriptResult(current().web.Get(),filled)==L"true"; }) &&
              scriptResult(originalForm.Get(),L"[...document.querySelectorAll('input')].every(i=>!i.value)")==L"true",
              "Fill only the selected form when two tabs share a URL");
        closeExtension();
        std::puts("Extension autofill on duplicate local forms passed");
    }

    void checkPanelLinks(const std::filesystem::path& folder) {
        using enum Action;
        auto module = folder / "test-links";
        check(std::filesystem::create_directory(module),"Create test extension");
        std::ofstream(module / "manifest.json") << R"({
            "name":"Panel links", "version":"1.0", "manifest_version":3,
            "action":{"default_popup":"panel.html"}, "options_page":"settings.html"
        })";
        std::ofstream(module / "panel.html") << R"(<title>Panel</title>
            <a id="settings" href="settings.html" target="_blank">Settings</a>)";
        std::ofstream(module / "settings.html") << R"(<title>Settings</title>
            <a id="outside" href="http://127.0.0.1:1/" target="_blank">Outside</a>)";
        openExtensionStore();
        check(pump(10000,[&] { return current().web && !current().creating; }),"Local extension manager");
        click({installed});
        installModule(module);
        check(pump(10000,[&] { return shortcuts.size()==1 && has({toggleExtension,0}); }),"Install test extension");
        click({leaveHub});
        check(has({extensionButton,0}),"Installed local extension in the toolbar");
        click({extensionButton,0});
        check(pump(10000,[&] { return flyout && flyout->loaded; }),"Open test panel");
        ComPtr<ICoreWebView2Settings> panelSettings;
        check(SUCCEEDED(flyout->web->get_Settings(&panelSettings)),"Inspect the panel policy");
        auto form = QUERY(panelSettings.Get(),ICoreWebView2Settings4);
        BOOL enabled = TRUE;
        check(form && SUCCEEDED(form->get_IsWebMessageEnabled(&enabled)) && !enabled &&
              SUCCEEDED(form->get_AreHostObjectsAllowed(&enabled)) && !enabled &&
              SUCCEEDED(form->get_IsGeneralAutofillEnabled(&enabled)) && enabled==options[pref::autofill] &&
              SUCCEEDED(form->get_IsPasswordAutosaveEnabled(&enabled)) && enabled==options[pref::autosave],
              "Opening an extension respects the shared profile and disables native bridges");
        form.Reset();
        panelSettings.Reset();
        auto title = [&] {
            if (!flyout || !flyout->web) return std::wstring{};
            LPWSTR raw = nullptr;
            flyout->web->get_DocumentTitle(&raw);
            std::wstring result = raw ? raw : L"";
            CoTaskMemFree(raw);
            return result;
        };
        auto panelWindow = flyout->hwnd;
        check(pump(3000,[&] { return title()==L"Panel"; }),"Test panel content");
        flyout->web->ExecuteScript(L"document.getElementById('settings').click()",nullptr);
        check(pump(4000,[&] { return title()==L"Settings"; }),"Internal extension link opens in the panel");
        check(flyout->hwnd==panelWindow && !current().live(),"Reuse panel without an extra web tab");
        flyout->web->ExecuteScript(L"document.getElementById('outside').click(); document.title='Still here'",nullptr);
        check(pump(2000,[&] { return title()==L"Still here"; }),"External link attempted");
        pump(350);
        check(title()==L"Still here" && tabs.size()==1 && !current().live(),"Reject external HTTP popup");
        closeExtension();
        check(pump(10000,engineStopped),"Release test panel runtime");
        std::puts("Internal extension links, external URL restrictions and cleanup passed");
    }

    void checkSavedBookmarks(TestSite& site) {
        check(library.search(true,site.url(19),0,1).empty(),"Retain bookmark deletion on restart");
        check(library.search(false,site.url(19),0,1).size()==1,"Retain independent page history on restart");
    }

    void restoreSession(TestSite& site) {
        check(tabs.size()==11 && prefs.active==3 && prefs.limit==1 && pinIndex(site.url(1))>=0,"Session data");
        check(prefs.showMemory,"Remember pinned RAM display");
        rightClick({Action::memory},Action::showMemory);
        check(!prefs.showMemory,"Hide RAM display");
        wait(4);
        check(loaded()==1,"Lazy restore");
        key('T');
        type(site.url(12));
        key('W');
        check(prefs.active==3,"Return to previous tab");
        wait(4);
        check(loaded()==1,"Close while loading");
        std::puts("Session restored and controller lifetime checks passed");
        if (GetEnvironmentVariableW(L"BRUME_HTTPS_TEST",nullptr,0)) {
            key('L');
            type(L"https://example.org/");
            check(pump(18000,[&] {
                return !current().loading && current().page.title == L"Example Domain";
            }),"HTTPS navigation");
            report("HTTPS example.org");
        }
    }
};

int run() {
    TestSite site;
    const auto& folder = testDirectory();
    check(std::filesystem::create_directory(folder),"Test profile");
    {
        auto profile = folder/"pdf";
        check(std::filesystem::create_directory(profile),"PDF profile");
        Harness app(profile);
        app.checkPdf(site);
    }
    // WebView2 rewrites unpacked extension metadata when loading a profile.
    std::filesystem::copy("dist/Extensions",folder/"Extensions",std::filesystem::copy_options::recursive);
    {
        auto profile = folder/"bookmark-folders";
        check(std::filesystem::create_directory(profile),"Bookmark folder profile");
        {
            Harness app(profile);
            check(app.create(),"Create bookmarks window");
            app.checkBookmarkFolders(site);
        }
        Harness restored(profile);
        check(restored.create(),"Reopen bookmarks window");
        restored.checkBookmarkFolderRestore(site);
    }
    {
        auto profile = folder/"microphone";
        check(std::filesystem::create_directory(profile),"Microphone profile");
        Harness app(profile);
        check(app.create(),"Create microphone window");
        app.checkMicrophone(site);
    }
    {
        auto profile = folder/"settings";
        check(std::filesystem::create_directory(profile),"Settings profile");
        {
            Harness app(profile);
            check(app.create(),"Create settings window");
            app.checkSettings(site);
        }
        Harness restored(profile);
        check(restored.create(),"Reopen preferences");
        restored.checkSettingsRestore();
    }
    for (auto& product : products) {
        using enum Action;
        if (product.install==installLite || product.install==installBitwarden ||
            product.install==installSecurePass || product.install==installClassic) continue;
        auto profile = folder/product.folder;
        check(std::filesystem::create_directory(profile),"Catalog profile");
        Harness app(profile);
        check(app.create(),"Create catalog window");
        app.checkStore(site,product);
    }
    {
        auto downloads = folder/"downloads";
        check(std::filesystem::create_directory(downloads),"Download profile");
        {
            Harness app(downloads);
            check(app.create(),"Create download window");
            app.checkDownloads(site,downloads);
        }
        Harness restored(downloads);
        check(restored.create(),"Reopen download window");
        restored.checkDownloadRestore(downloads);
        restored.checkDownloadReview(site);
        restored.checkDownloadAfterClose(site);
    }
    {
        Harness app(folder);
        check(app.create(),"Create main window");
        app.run(site);
    }
    {
        Harness app(folder);
        check(app.create(),"Reopen window");
        app.restoreSession(site);
        app.checkLibrary(folder);
    }
    {
        auto home = folder / "home";
        check(std::filesystem::create_directory(home),"Wallpaper profile");
        Harness app(home);
        check(app.create(),"Create home window");
        app.checkWallpaper(site);
    }
    {
        auto icons = folder / "toolbar-icons";
        check(std::filesystem::create_directory(icons),"Toolbar icon profile");
        Harness app(icons);
        check(app.create(),"Create extension list window");
        app.checkExtensionList();
    }
    {
        auto privacy = folder / "privacy";
        check(std::filesystem::create_directory(privacy),"Privacy profile");
        Harness app(privacy);
        check(app.create(),"Create privacy window");
        app.checkPrivacy(site);
    }
    {
        auto tree = folder / "tree";
        check(std::filesystem::create_directory(tree),"Tree profile");
        {
            Harness app(tree);
            check(app.create(),"Create tree window");
            app.checkTrees(site);
        }
        Harness restored(tree);
        check(restored.create(),"Reopen tree window");
        restored.checkRestoredTree(site);
    }
    {
        auto detached = folder / "detached";
        check(std::filesystem::create_directory(detached),"Detached profile");
        Harness app(detached);
        check(app.create(),"Create detachable window");
        app.checkDetach(site);
    }
    {
        auto split = folder / "split";
        check(std::filesystem::create_directory(split),"Split view profile");
        Harness app(split);
        check(app.create(),"Create split view window");
        app.checkPanes(site);
    }
    {
        auto sidebar = folder / "sidebar";
        check(std::filesystem::create_directory(sidebar),"Sidebar profile");
        {
            Harness app(sidebar);
            check(app.create(),"Create sidebar window");
            app.checkSidebar(site);
            app.checkDrop(site);
        }
        Harness restored(sidebar);
        check(restored.create(),"Reopen sidebar window");
        restored.checkDropRestore();

        Library legacy(sidebar / "legacy.db");
        Page old{site.url(33),L"Favorite"};
        legacy.remember(old,true);
        legacy.separatePins({old});
        check(legacy.hiddenFromBar(old.url) && !legacy.search(true,L"",0,1).empty(),"Retain legacy pins in library");
        check(legacy.addToBar(old),"Restore legacy bookmark to bar");
        legacy.separatePins({old});
        check(!legacy.hiddenFromBar(old.url),"Migrate pins only once");
    }
    {
        auto addressProfile = folder / "address";
        check(std::filesystem::create_directory(addressProfile),"Address profile");
        Harness app(addressProfile);
        check(app.create(),"Create address window");
        app.checkSuggestions(site);
    }
    {
        auto media = folder / "media";
        check(std::filesystem::create_directory(media),"Media profile");
        {
            Harness app(media);
            check(app.create(),"Create media window");
            app.checkMedia(site);
        }
        {
            Harness restored(media);
            check(restored.create(),"Reopen media window");
            restored.checkSavedVolume(site);
        }
        check(loadPreferences(media/"preferences.dat").mediaVolume==0,"Save mute on immediate shutdown");
    }
    {
        auto music = folder / "music";
        check(std::filesystem::create_directory(music),"Music profile");
        Harness app(music);
        check(app.create(),"Create music window");
        app.checkMusic(site);
    }
    {
        auto services = folder/"services";
        check(std::filesystem::create_directory(services),"Music services profile");
        Harness app(services);
        check(app.create(),"Create music services window");
        app.checkServicePlaylists(site);
    }
    {
        auto launch = folder / "launch";
        check(std::filesystem::create_directory(launch),"Launch profile");
        Harness app(launch);
        check(app.create(),"Create launch window");
        app.checkLaunch(site);
    }
    {
        auto signin = folder / "signin";
        check(std::filesystem::create_directory(signin),"Sign-in profile");
        Harness app(signin);
        check(app.create(),"Create popup window");
        app.checkAppLinks(site);
        app.checkSignIn(site);
    }
    {
        auto recovery = folder / "recovery";
        check(std::filesystem::create_directory(recovery),"Recovery profile");
        Harness app(recovery);
        check(app.create(),"Create recovery window");
        app.checkPageRecovery(site);
    }
    {
        auto pins = folder / "pins";
        check(std::filesystem::create_directory(pins),"Pinned tab profile");
        {
            Harness app(pins);
            check(app.create(),"Create pinned tab window");
            app.checkPinnedPages(site);
        }
        Harness restored(pins);
        check(restored.create(),"Reopen pinned tab window");
        restored.checkPinnedRestore(site);
    }
    {
        auto hints = folder / "tooltips";
        check(std::filesystem::create_directory(hints),"Tooltip profile");
        Harness app(hints);
        check(app.create(),"Create tooltip window");
        app.checkTooltips();
    }
    {
        auto connections = folder / "connections";
        check(std::filesystem::create_directory(connections),"Connections profile");
        Harness app(connections);
        check(app.create(),"Create connections window");
        app.checkConnections(site);
    }
    auto toolbar = folder / "toolbar";
    check(std::filesystem::create_directory(toolbar),"Toolbar profile");
    {
        Harness app(toolbar);
        check(app.create(),"Create toolbar window");
        app.checkToolbar(site);
    }
    {
        Harness app(toolbar);
        check(app.create(),"Restore toolbar window");
        app.checkToolbarRestore(site);
        check(app.pump(10000,engineStopped),"Final extension process shutdown");
    }
    {
        Harness app(toolbar);
        check(app.create(),"Reopen toolbar");
        app.checkSavedBookmarks(site);
    }
    {
        auto closing = folder / "closing";
        check(std::filesystem::create_directory(closing),"Direct close profile");
        Harness app(closing);
        check(app.create(),"Create direct close window");
        app.checkDirectClose(site,closing);
    }
    {
        auto forms = folder/"forms";
        check(std::filesystem::create_directory(forms),"Form extension profile");
        Harness app(forms);
        check(app.create(),"Create test form window");
        app.checkFormFill(site,forms);
    }
    {
        auto links = folder / "links";
        check(std::filesystem::create_directory(links),"Extension link profile");
        Harness app(links);
        check(app.create(),"Create test extension window");
        app.checkPanelLinks(links);
    }
    std::error_code ec;
    for (int i=0;i<100;++i) {
        Sleep(100);
        std::filesystem::remove_all(folder,ec);
        if (!ec) break;
    }
    if (ec) std::fprintf(stderr,"Test profile still in use: %ls\n",folder.c_str());
    return 0;
}
}

int main() {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if (FAILED(OleInitialize(nullptr))) return 1;
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr) != Gdiplus::Ok) return 1;
    int status;
    try {
        status = brume::test::run();
    } catch (const std::exception& e) {
        std::fprintf(stderr,"Test failure: %s\n",e.what());
        status = 1;
    }
    Gdiplus::GdiplusShutdown(token);
    OleUninitialize();
    return status;
}
