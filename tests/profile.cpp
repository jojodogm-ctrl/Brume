#include "../src/profile.h"

#include <windows.h>

#include <cassert>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace brume;
using std::wstring;

void addresses() {
    assert(address(L"été & moi",1)==L"https://www.google.com/search?q=%C3%A9t%C3%A9%20%26%20moi");
    assert(address(L" : ",1)==L"https://www.google.com/search?q=%3A");
    assert(address(L"..",1)==L"https://www.google.com/search?q=..");
    for (int i=0; i<8; ++i) {
        for (auto query : {L".", L"...", L"::", L":-)", L"[", L"[]", L"//", L": ?#%&+"})
            assert(searchTerms(address(query,i))==query);
        assert(address(L"example.com:8443/a b",i)==L"https://example.com:8443/a%20b");
        assert(address(L"site:example.org test",i).ends_with(L"site%3Aexample.org%20test"));
        assert(isWebUrl(address(L"bonjour",i)));
    }
    assert(address(L"test",100)==address(L"test"));
    assert(address(L" Example.COM ") == L"https://example.com");
    assert(address(L"\tHTTP://EXAMPLE.COM:8080/a b?x=3#end\r\n") == L"http://example.com:8080/a%20b?x=3#end");
    assert(address(L"//example.org?q=5") == L"https://example.org?q=5");
    assert(address(L"localhost") == L"http://localhost");
    assert(address(L"localhost:3000/page") == L"http://localhost:3000/page");
    assert(address(L"127.0.0.1:8080") == L"http://127.0.0.1:8080");
    assert(address(L"[::1]:8000/test") == L"http://[::1]:8000/test");
    assert(address(L"[::]") == L"https://[::]");
    assert(address(L"::1") == L"http://[::1]");
    assert(address(L"2001:db8::1/path") == L"https://[2001:db8::1]/path");
    assert(address(L"[2606:4700:4700::1111]") == L"https://[2606:4700:4700::1111]");
    assert(address(L"[fd01::1]") == L"http://[fd01::1]");
    assert(address(L"1.1.1.1") == L"https://1.1.1.1");
    assert(address(L"192.168.1.1") == L"http://192.168.1.1");
    assert(address(L"https://192.168.1.1") == L"https://192.168.1.1");
    assert(address(L"http://1.1.1.1") == L"http://1.1.1.1");
    assert(address(L"example.com:8443") == L"https://example.com:8443");
    assert(address(L"b\u00fccher.de") == L"https://xn--bcher-kva.de");
    assert(hostName(L"https://[2001:db8::1]:443/page") == L"[2001:db8::1]:443");
    assert(hostName(L"HTTPS://WWW.EXAMPLE.ORG:8443#page") == L"www.example.org:8443");
    assert(hostName(L"http://intranet?q=@ok") == L"intranet");
    assert(isWebUrl(L"https://example.net:65535/path#name"));

    assert(address(L" caf\u00e9 & C++? ") == L"https://duckduckgo.com/?q=caf%C3%A9%20%26%20C%2B%2B%3F");
    assert(address(L"version 1.0") == L"https://duckduckgo.com/?q=version%201.0");
    assert(address(L"site:example.com text") == L"https://duckduckgo.com/?q=site%3Aexample.com%20text");
    assert(address(L"std::vector<int>") == L"https://duckduckgo.com/?q=std%3A%3Avector%3Cint%3E");
    assert(address(L"C++: std::map") == L"https://duckduckgo.com/?q=C%2B%2B%3A%20std%3A%3Amap");
    assert(address(L"how to use std::span?") == L"https://duckduckgo.com/?q=how%20to%20use%20std%3A%3Aspan%3F");
    assert(address(L"100% + ~") == L"https://duckduckgo.com/?q=100%25%20%2B%20~");
    for (int engine=0;engine<8;++engine)
        assert(searchTerms(address(L"caf\u00e9 + th\u00e9",engine))==L"caf\u00e9 + th\u00e9");
    assert(searchTerms(L"https://www.google.com/search?hl=fr&q=blue+sky&source=x")==L"blue sky");
    assert(searchTerms(L"https://example.org/?q=private").empty());
    assert(searchTerms(L"https://duckduckgo.com/?q=one%0Atwo").empty());
    assert(address(L"\U0001f33f") == L"https://duckduckgo.com/?q=%F0%9F%8C%BF");
    for (auto value : {
        L"", L" \t ", L"javascript:alert(1)", L"JavaScript: alert(1)", L"file:///C:/test.txt", L"data:text/html,test",
        L"ftp://example.com", L"mailto:person@example.com", L"ms-settings:privacy", L"about:blank",
        L"https://", L"https:example.com", L"http://?test", L"https://example.com:",
        L"https://example.com:a", L"localhost:99999", L"http://127.0.0.1:0", L"https://[::g]",
        L"https://[::1]bad", L"https://user:pass@example.com", L"https://@example.com",
        L"https://example.com\\@evil.com", L"https://foo%40bar.com", L"https://bad host/path",
        L"https://foo..com", L"https://-bad.com", L"https://bad-.com", L"http://256.1.1.1",
        L"https://a.com/\nmalicious", L"https://foo.com/\u202eabc", L"http://0x7f000001"
    }) {
        assert(!isWebUrl(value));
        assert(hostName(value).empty());
        assert(address(value).empty());
    }
    assert(!isWebUrl(L"example.org"));
    assert(!isWebUrl(L"https://example.net/a b"));
    assert(!isWebUrl(wstring(L"https://test\0.com", 17)));
    assert(address(wstring(1, wchar_t(0xd800))).empty());
    assert(address(wstring(17000, L'x')).empty());
    assert(address(wstring(6000, L'?')).empty());
    for (auto url : {L"HTTPS:bad",L"http://example.org",L"FiLe:///C:/test",L"C:\\test",L"data:text/html,test",
                     L"javascript:alert(1)",L"blob:https://example.org/id",L"about:blank",L"chrome://settings",
                     L"shell:AppsFolder",L"search-ms:query=test",L"ms-settings:privacy",L"mailto:bad\naddress",
                     L"mailto:\"test\"",L"mailto:\\test",L"not a scheme:open",L"brume-unregistered://login"})
        assert(!isAppLink(url));
}

void sensitiveUrls() {
    for (auto url : {
        L"https://example.org/callback?code=sample",
        L"https://example.org/return?state=sample&code=sample",
        L"https://example.org/return#id_token=sample&state=sample",
        L"https://example.org/#/auth/callback?code=sample",
        L"https://example.org/#/profile?%41ccess%5FToken=sample",
        L"https://example.org/account?view=full&ReSeT-ToKeN=sample",
        L"https://example.org/password/reset/sample",
        L"https://example.org/reset-password/sample",
        L"https://example.org/#/reset-password/sample",
        L"https://example.org/#!/password/reset/sample==",
        L"https://example.org/#/verify-email/sample?lang=en",
        L"https://example.org/verify?oobCode=sample",
        L"https://example.org/file?expires=123&X-Amz-Signature=sample",
        L"https://example.org/file?sig=sample",
        L"https://example.org/?bad%=&token=sample"
    }) assert(isWebUrl(url) && isSensitiveUrl(url));
    for (auto url : {
        L"https://example.org/coupons?code=summer",
        L"https://example.org/map?state=CA",
        L"https://example.org/gallery?code=blue#state=CA",
        L"https://example.org/#/products?collection=summer",
        L"https://example.org/#/reset-password", L"https://example.org/#/library/sample",
        L"https://example.org/login", L"https://example.org/reset-password",
        L"https://example.org/?%ZZ=public&token_count=20", L"https://example.org/?key%00=public",
        L"https://www.youtube.com/watch?v=sample&list=favorites&t=60#comments",
        L"https://www.google.com/search?q=access_token%3Ddemo%26secret",
        L"https://example.org/docs#access_token", L"https://example.org/?signature="
    }) assert(!isSensitiveUrl(url));
}

void sessions() {
    fs::path dir = fs::path(L".deps") / (L"profile-check-" + std::to_wstring(GetCurrentProcessId())
        + L"-" + std::to_wstring(GetTickCount64()));
    assert(fs::create_directory(dir));
    auto file = dir / L"session-\u00e9.txt";
    pref::Preferences options;
    assert(loadPreferences(file)[pref::engine]==0);
    assert(loadPreferences(file)[pref::askPath]);
    options[pref::askPath]=0;
    options[pref::engine]=4;
    options[pref::language]=1;
    options[pref::motion]=0;
    options.sidebarWidth=315;
    options.playerHeight=210;
    options.mediaVolume=0;
    options.homepage=L"https://example.org/";
    options.destination=fs::absolute(dir/L"Téléchargements").wstring();
    options.wallpaper=fs::absolute(dir/L"Été à la mer.mp4").wstring();
    assert(savePreferences(file,options));
    auto prefs = loadPreferences(file);
    assert(prefs.value==options.value && prefs.homepage==options.homepage && prefs.destination==options.destination);
    assert(prefs.sidebarWidth==315 && prefs.playerHeight==210 && prefs.mediaVolume==0);
    assert(prefs.wallpaper==options.wallpaper);
    fs::resize_file(file,fs::file_size(file)-fs::path(options.wallpaper).u8string().size()-1);
    auto oldOptions = loadPreferences(file);
    assert(oldOptions.wallpaper.empty() && oldOptions.mediaVolume==0 && oldOptions.destination==options.destination);
    options.translateTo = L"de";
    options.autoTranslate = {L"fr",L"en"};
    options.skipTranslation = {L"example.org",L"localhost:8080"};
    assert(savePreferences(file,options));
    prefs = loadPreferences(file);
    assert(prefs.translateTo==L"de" && prefs.autoTranslate==options.autoTranslate &&
           prefs.skipTranslation==options.skipTranslation && prefs.wallpaper==options.wallpaper);
    options[pref::zoom]=800;
    options[pref::engine]=-1;
    assert(savePreferences(file,options));
    assert(loadPreferences(file).defaultZoom()==1. && loadPreferences(file)[pref::engine]==0);
    fs::remove(file);
    assert(loadSession(file).tabs.empty());
    Session original;
    original.pins = {{L"https://example.com", L"Caf\u00e9 \U0001f33f"}};
    original.tabs = {{}, {L"http://[::1]:8080/a", L"One\tTwo\nThree"}};
    original.active = 1;
    original.limit = 5;
    original.compact = true;
    original.backdrop = Backdrop::frosted;
    original.landscape = true;
    original.density = 3;
    original.bookmarkBar = false;
    original.eco = false;
    original.showMemory = true;
    assert(saveSession(file, original));
    auto restored = loadSession(file);
    assert(!restored.eco && restored.showMemory);
    assert(restored.pins.size() == 1 && restored.tabs.size() == 2);
    assert(restored.pins[0].title == original.pins[0].title);
    assert(restored.tabs[0].url.empty() && restored.tabs[1].url == original.tabs[1].url);
    assert(restored.tabs[1].title == L"One Two Three");
    assert(restored.active == 1 && restored.limit == 5 && restored.compact && restored.landscape);
    assert(restored.density == 3 && !restored.bookmarkBar);
    assert(restored.backdrop == Backdrop::frosted);

    auto locked = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(locked != INVALID_HANDLE_VALUE);
    assert(!saveSession(file, Session{}));
    CloseHandle(locked);
    assert(loadSession(file).tabs.size() == 2);
    original.tabs[1].url = L"file:///tmp/other";
    assert(!saveSession(file, original));
    original.tabs.clear();
    original.pins.push_back({});
    assert(!saveSession(file, original));
    original.pins.resize(513);
    assert(!saveSession(file, original));
    original.pins.assign(180, {L"https://example.org/" + wstring(16000, L'\u4e00'), L""});
    assert(!saveSession(file, original));
    assert(loadSession(file).pins.size() == 1);
    original.pins.clear();
    original.tabs.push_back({L"https://example.org/a", wstring(511, L'x') + L"\U0001f33f"});
    original.active = 10;
    original.limit = -5;
    assert(saveSession(file, original));
    auto updated = loadSession(file);
    assert(updated.active == 0 && updated.limit == 1);
    assert(updated.tabs.size() == 1 && updated.tabs[0].title.size() == 511);
    assert(!saveSession(dir / L"missing" / L"file", original));

    std::ofstream(file, std::ios::binary) << "Brume/1 1 1 2 3 1 1 2\nhttps://example.net\tSite\n\t\nhttps://example.org\tPage\n";
    auto legacy = loadSession(file);
    assert(legacy.active == 1 && legacy.compact && legacy.limit == 3 && legacy.tabs.size() == 2);
    assert(legacy.tabs[1].title == L"Page" && legacy.pins.at(0).url == L"https://example.net");
    assert(!legacy.landscape && legacy.bookmarkBar && legacy.density == 1 && legacy.backdrop == Backdrop::frosted);
    assert(legacy.eco && saveSession(file,legacy) && loadSession(file).tabs.size() == 2);
    std::ofstream(file, std::ios::binary) << "Brume/2 0 0 1 1 0 1 2 0 1\nhttps://example.net/\tSite\n";
    auto previous = loadSession(file);
    assert(previous.tabs.size()==1 && previous.density==2 && previous.eco);
    assert(saveSession(file,previous) && loadSession(file).eco);
    std::ofstream(file, std::ios::binary) << "Brume/3 0 0 1 1 0 1 2 0 0 1\nhttps://example.net/\tSite\n";
    auto third = loadSession(file);
    assert(third.tabs.size()==1 && !third.eco && !third.showMemory);
    assert(saveSession(file,third) && loadSession(file).tabs.front().title==L"Site");

    Session linked;
    linked.pins = {{L"https://example.org/",L"Site"}};
    linked.tabs = {{}, {L"https://example.org/news",L"News"}};
    linked.tabPins = {-1,0};
    assert(saveSession(file,linked));
    auto pinned = loadSession(file);
    assert(pinned.tabPins==linked.tabPins && pinned.tabs[1].url==linked.tabs[1].url);
    assert(pinned.branches.empty());
    Session tree = pinned;
    tree.tabs.insert(tree.tabs.end(),3,tree.tabs.back());
    tree.tabPins.resize(5,-1);
    tree.branches = {{},{0,true},{1,true},{2,false},{1,false}};
    assert(saveSession(file,tree));
    auto nested = loadSession(file);
    assert(nested.branches==tree.branches && nested.tabPins==tree.tabPins);
    tree.branches[3].depth = 3;
    assert(!saveSession(file,tree));
    tree.branches[3].depth = -1;
    assert(!saveSession(file,tree));
    linked.tabPins[0] = 0;
    assert(!saveSession(file,linked));
    linked.tabs[0] = linked.tabs[1];
    assert(!saveSession(file,linked));

    std::ofstream(file,std::ios::binary) <<
        "Brume/5 1 0 1 3 0 1 1 1 0 3 3\n"
        "https://example.net/\tStart\nhttps://example.net/callback?code=sample\tTemporary\n"
        "https://example.org/page\tArticle\n"
        "https://example.net/\tStart\nhttps://example.net/#access_token=sample\tTemporary\n"
        "https://example.org/page\tArticle\n0 1 2\n";
    auto clean = loadSession(file);
    assert(clean.pins.size()==2 && clean.tabs.size()==3 && clean.active==1);
    assert(clean.tabs[1].url==L"https://example.net/" && clean.tabs[1].title==L"example.net");
    assert(clean.tabPins==std::vector<int>({0,-1,1}) && saveSession(file,clean));
    clean.tabs[0].url = L"https://example.net/?access_token=sample";
    assert(!saveSession(file,clean));

    for (auto bytes : {
        "Brume/6 0 0 1 1 0 1 2 0 0 0 1\n\t\n-1\n1 0\n",
        "Brume/6 0 0 1 1 0 1 2 0 0 0 2\n\t\n\t\n-1 -1\n0 0\n2 1\n",
        "Brume/6 0 0 1 1 0 1 2 0 0 0 2\n\t\n\t\n-1 -1\n0 1\n",
        "Brume/5 0 0 1 1 0 1 2 0 0 0 1\nhttps://example.com/\tSite\n0\n",
        "Brume/5 0 0 1 1 0 1 2 0 0 1 2\nhttps://example.com/\tSite\nhttps://example.com/\tA\nhttps://example.com/\tB\n0 0\n",
        "Brume/5 0 0 1 1 0 1 2 0 0 1 1\nhttps://example.com/\tSite\n\t\n0\n",
        "Brume/5 0 0 1 1 0 1 2 0 0 1 1\nhttps://example.com/\tSite\nhttps://example.com/\tA\n",
        "Brume/4 0 0 1 1 0 1 2 0 8 0 1\n\t\n",
        "Brume/3 0 0 1 1 0 1 2 8 0 1\n\t\n",
        "Brume/2 0 0 1 4 0 1 -1 0 1\n\t\n", "Brume/2 0 0 1 4 0 1 4 0 1\n\t\n",
        "", "Brume/2 0 0 1 4 1 0 1\n\t\n", "Brume/1 0 0 1 4 1 0 2\n\t\n",
        "Brume/1 0 0 1 4 1 0 1\nhttps://example.com\ttruncated",
        "Brume/1 0 0 1 4 1 0 1\nhttps://example.com\tinvalid\xff\n",
        "Brume/1 0 0 1 4 1 0 1\njavascript:alert(1)\tbad\n",
        "Brume/1 0 0 1 4 1 0 1\n\ttitle\textra\n", "Brume/1 0 0 1 4 1 1 0\n\t\n",
        "Brume/1 0 0 1 4 1 0 0\nextra\n", "Brume/1 0 0 1 4 1 0 999999\n"
    }) {
        std::ofstream(file, std::ios::binary) << bytes;
        auto invalid = loadSession(file);
        assert(invalid.limit == 1 && invalid.pins.empty() && invalid.tabs.empty());
    }
    fs::resize_file(file, 8 * 1024 * 1024 + 1);
    assert(loadSession(file).tabs.empty());
    fs::remove(file);
    assert(fs::is_empty(dir));
    fs::remove(dir);
}

int main() {
    addresses();
    sensitiveUrls();
    sessions();
    std::cout << "Address and session tests passed\n";
}
