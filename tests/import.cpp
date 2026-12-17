#ifdef NDEBUG
#undef NDEBUG
#endif

#include "../src/import.h"

#include <windows.h>
#include <winsqlite/winsqlite3.h>
#include <lz4.h>

#include <algorithm>
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace brume;

namespace {

void write(const fs::path& path, const std::string& data) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), data.size());
    assert(out.good());
}

std::string mozlz4(const std::string& json) {
    uint32_t size = uint32_t(json.size());
    std::string result("mozLz40\0", 8);
    result.append(reinterpret_cast<const char*>(&size), 4);
    int cap = LZ4_compressBound(int(size));
    result.resize(12 + cap);
    int length = LZ4_compress_default(json.data(), result.data() + 12, int(size), cap);
    assert(length > 0);
    result.resize(12 + length);
    return result;
}

sqlite3* create(const fs::path& path, const char* schema) {
    fs::create_directories(path.parent_path());
    sqlite3* db = nullptr;
    assert(sqlite3_open16(path.c_str(), &db) == SQLITE_OK);
    assert(sqlite3_exec(db, schema, nullptr, nullptr, nullptr) == SQLITE_OK);
    return db;
}

void chromium(const fs::path& profile) {
    auto db = create(profile / L"History",
        "CREATE TABLE urls(url TEXT, title TEXT, last_visit_time INTEGER);"
        "INSERT INTO urls VALUES ('https://recent.test/', 'Older', 13344473600000000);"
        "INSERT INTO urls VALUES ('https://recent.test/', 'Café', 13344473601000000);"
        "INSERT INTO urls VALUES ('about:history', 'Ignored', 13344473602000000);");
    write(profile / L"Bookmarks", R"json({
        "roots":{"bookmark_bar":{"type":"folder","children":[
          {"type":"folder","children":[{"type":"url","url":"https://news.test/","name":"M\u00e9t\u00e9o"}]},
          {"type":"url","url":"https://news.test/","name":"Duplicate"},
          {"type":"url","url":"javascript:alert(1)","name":"Ignored"}
        ]}}
    })json");
    auto data = readSource({L"Chrome", profile});
    assert(data.warnings.empty() && data.tabs.empty());
    assert(data.bookmarks.size() == 1 && data.bookmarks[0].title == L"Météo");
    assert(data.history.size() == 1 && data.history[0].time == 1700000001);
    assert(data.history[0].page.title == L"Café");
    assert(sqlite3_exec(db, "BEGIN EXCLUSIVE", nullptr, nullptr, nullptr) == SQLITE_OK);
    auto locked = readSource({L"Chrome", profile});
    if (GetProcAddress(GetModuleHandleW(L"winsqlite3.dll"),"sqlite3_deserialize")) {
        assert(locked.history.size() == 1 && locked.history[0].page.title == L"Café");
        assert(locked.bookmarks.size() == 1 && locked.warnings.empty());
    }
    assert(sqlite3_exec(db, "UPDATE urls SET title='Pending'", nullptr, nullptr, nullptr) == SQLITE_OK);
    locked = readSource({L"Brave", profile});
    assert(locked.history.empty() && locked.bookmarks.size() == 1 && !locked.warnings.empty());
    assert(sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr) == SQLITE_OK);
    assert(readSource({L"Brave", profile}).history[0].page.title == L"Café");
    assert(sqlite3_close(db) == SQLITE_OK);
    assert(readSource({L"", profile / L"History"}).bookmarks.empty());
    assert(readSource({L"", profile / L"Bookmarks"}).history.empty());
}

std::string integers(std::initializer_list<int> values) {
    return {reinterpret_cast<const char*>(values.begin()), values.size() * sizeof(int)};
}

std::string record(unsigned char id, const std::string& payload = {}) {
    uint16_t length = uint16_t(1 + payload.size());
    return std::string(reinterpret_cast<const char*>(&length), 2) + char(id) + payload;
}

std::string entry(int tab, int index, const std::string& url, const std::wstring& title = {}) {
    auto data = integers({tab, index, int(url.size())}) + url;
    data.resize((data.size() + 3) & ~size_t(3));
    data += integers({int(title.size())});
    data.append(reinterpret_cast<const char*>(title.data()), title.size() * sizeof(wchar_t));
    data.resize((data.size() + 3) & ~size_t(3));
    data += integers({0, 0});
    return record(6, integers({int(data.size())}) + data);
}

void chromeSession(const fs::path& profile) {
    auto bytes = "SNSS" + integers({3});
    bytes += record(0, integers({1, 10})) + record(2, integers({10, 2}));
    bytes += entry(10, 0, "https://previous.test/");
    bytes += entry(10, 1, "https://selected.test/", L"Été");
    bytes += entry(10, 2, "https://forward.test/");
    bytes += record(7, integers({10, 1}));
    bytes += record(0, integers({1, 11})) + entry(11, 0, "https://first.test/");
    bytes += record(0, integers({1, 12})) + entry(12, 0, "https://closed.test/");
    bytes += record(0, integers({2, 13})) + entry(13, 0, "https://closed-window.test/");
    bytes += record(0, integers({1, 14})) + entry(14, 0, "https://prior.test/");
    bytes += record(0, integers({1, 15})) + entry(15, 0, "https://first.test/");
    bytes += record(255);
    bytes += record(24, integers({10, 0, 1}));
    bytes += record(16, integers({12, 0, 0, 0})) + record(17, integers({2, 0, 0, 0}));
    bytes += entry(14, 1, "chrome://newtab/") + record(7, integers({14, 1}));
    write(profile / L"Sessions/Session_9", "ignored");
    write(profile / L"Sessions/Session_10", bytes);
    write(profile / L"Sessions/Tabs_11", "ignored");
    auto data = readSource({L"Brave", profile});
    assert(data.warnings.empty() && data.tabs.size() == 2);
    assert(data.tabs[0].url == L"https://first.test/");
    assert(data.tabs[1].url == L"https://selected.test/" && data.tabs[1].title == L"Été");
    write(profile / L"Sessions/Session_11", bytes.substr(0, bytes.size() - 1));
    data = readSource({L"Brave", profile});
    assert(!data.warnings.empty() && data.tabs.empty());
    write(profile / L"Sessions/Session_11", bytes + record(24, integers({10, 2147483647, 2})));
    data = readSource({L"Brave", profile});
    assert(!data.warnings.empty() && data.tabs.empty());
    write(profile / L"Sessions/Session_12", bytes);
    write(profile / L"Sessions_Encrypted/Session_13", "SNSS" + integers({5}));
    data = readSource({L"Brave", profile});
    assert(!data.warnings.empty() && data.tabs.empty());
}


void brave(const fs::path& profile) {
    write(profile / L"Bookmarks", "{");
    write(profile / L"Bookmarks.bak", R"({"roots":{"bookmark_bar":{"children":[
        {"type":"url","url":"https://rescue.test/","name":"Saved"}]}}})");
    auto recovery = readSource({L"Brave", profile});
    assert(!recovery.warnings.empty() && recovery.bookmarks.size()==1);
    write(profile / L"Bookmarks", R"({"roots":{
        "other":{"children":[{"type":"url","url":"https://other.test/","name":"Other"}]},
        "bookmark_bar":{"children":[{"type":"folder","name":"Voyage","children":[
            {"type":"folder","name":"Rome","children":[{"type":"url","url":"https://city.test/","name":"Rome"}]}]},
            {"type":"url","url":"https://music.test/","name":"Music"}]}}})");
    write(profile / L"AccountBookmarks", R"({"roots":{"synced":{"children":[
        {"type":"url","url":"https://music.test/","name":"Duplicate"},
        {"type":"url","url":"https://synced.test/","name":"Synced"}]}}})");
    auto db = create(profile / L"History",
        "PRAGMA journal_mode=WAL;"
        "CREATE TABLE urls(url TEXT, title TEXT, last_visit_time INTEGER);"
        "INSERT INTO urls VALUES ('https://recent.test/', 'First', 13344473600000000);"
        "INSERT INTO urls VALUES ('https://recent.test/', 'Latest', 13344473601000000);"
        "INSERT INTO urls VALUES ('brave://settings/', 'Internal', 13344473602000000);");
    auto data = readSource({L"Brave", profile});
    assert(data.warnings.empty() && data.bookmarks.size()==4 && data.history.size()==1);
    assert(data.bookmarks[0].folder==L"Voyage › Rome" && data.bookmarks[1].title==L"Music");
    assert(data.bookmarks[2].title==L"Other" && data.bookmarks[3].title==L"Synced");
    assert(data.history.front().page.title==L"Latest" && data.history.front().time==1700000001);
    assert(sqlite3_close(db)==SQLITE_OK);
}

void firefox(const fs::path& profile) {
    auto db = create(profile / L"places.sqlite",
        "PRAGMA journal_mode=WAL;"
        "PRAGMA wal_autocheckpoint=0;"
        "CREATE TABLE moz_places(id INTEGER PRIMARY KEY, url TEXT, title TEXT, last_visit_date INTEGER);"
        "CREATE TABLE moz_bookmarks(id INTEGER PRIMARY KEY, fk INTEGER, title TEXT, type INTEGER);"
        "INSERT INTO moz_places VALUES(1, 'https://firefox.test/', 'Last', 1700000006000000);"
        "INSERT INTO moz_places VALUES(2, 'https://unvisited.test/', 'Saved', NULL);"
        "INSERT INTO moz_bookmarks VALUES(1, 2, '', 1);"
        "INSERT INTO moz_bookmarks VALUES(2, 1, 'Custom', 1);");
    assert(fs::exists(profile / L"places.sqlite-wal"));
    write(profile / L"zen-sessions.jsonlz4", mozlz4(R"({"tabs":[
        {"entries":[{"url":"https://zen.test/","title":"Zen"}],"pinned":true,"zenStaticLabel":"Essentiel"}
    ]})"));
    write(profile / L"sessionstore-backups/recovery.jsonlz4", mozlz4(R"({"windows":[
        {"tabs":[{"index":2,"entries":[{"url":"https://prior.test/"},{"url":"https://current.test/","title":"Now"}]},
                 {"entries":[{"url":"https://zen.test/"}]},
                 {"entries":[{"url":"about:config"}]}]},
        {"isPrivate":true,"tabs":[{"entries":[{"url":"https://private.test/"}]}]}
    ]})"));
    auto data = readSource({L"Zen", profile, SourceKind::firefox});
    assert(data.warnings.empty());
    assert(data.bookmarks.size() == 3 && data.bookmarks[0].title == L"Saved");
    assert(data.bookmarks[1].title == L"Custom" && data.bookmarks[2].title == L"Essentiel");
    assert(data.history.size() == 1 && data.history[0].time == 1700000006);
    assert(data.tabs.size() == 2 && data.tabs[1].url == L"https://current.test/");
    assert(sqlite3_close(db) == SQLITE_OK);
    write(profile / L"sessionstore.jsonlz4", mozlz4(R"({"windows":[{"tabs":[]}]})"));
    assert(readSource({L"", profile}).tabs.size() == 1);
    write(profile / L"sessionstore.jsonlz4", std::string("mozLz40\0\xff\xff\xff\xffx", 13));
    assert(!readSource({L"", profile}).warnings.empty());
    write(profile / L"zen-sessions.jsonlz4", mozlz4(R"({"isPrivate":true,"windows":[
        {"tabs":[{"entries":[{"url":"https://private.test/"}],"pinned":true}]}
    ]})"));
    auto privateWindow = readSource({L"", profile / L"zen-sessions.jsonlz4"});
    assert(privateWindow.tabs.empty() && privateWindow.bookmarks.empty());
}

void sensitiveLinks(const fs::path& profile) {
    auto db = create(profile / L"History",
        "CREATE TABLE urls(url TEXT, title TEXT, last_visit_time INTEGER);"
        "INSERT INTO urls VALUES ('https://recent.test/login?code=sample', 'Ignored', 13344473601000000);"
        "INSERT INTO urls VALUES ('https://recent.test/?q=travel', 'Kept', 13344473600000000);");
    assert(sqlite3_close(db)==SQLITE_OK);
    write(profile / L"Bookmarks", R"({"roots":{"bookmark_bar":{"children":[
        {"type":"url","url":"https://files.test/?sig=sample","name":"Ignored"},
        {"type":"url","url":"https://travel.test/?code=summer","name":"Saved"}]}}})");
    auto data = readSource({L"Browser",profile,SourceKind::chromium});
    assert(data.warnings.size()==1 && data.warnings[0].find(L"sample")==std::wstring::npos);
    assert(data.history.size()==1 && data.history.front().page.title==L"Kept");
    assert(data.bookmarks.size()==1 && data.bookmarks.front().title==L"Saved");
    auto tabs = profile / L"tabs.json";
    write(tabs,R"({"tabs":[{"entries":[{"url":"https://sign.test/#access_token=sample"}],"pinned":true},
                           {"entries":[{"url":"https://travel.test/#map"}]}]})");
    auto session = readSource({L"",tabs});
    assert(session.tabs.size()==1 && session.tabs[0].url==L"https://travel.test/#map");
    assert(session.bookmarks.empty() && session.warnings.size()==1);
}

void arc(const fs::path& root) {
    auto sidebar = root / L"StorableSidebar.json";
    write(sidebar, R"({"sidebar":{"containers":[{"global":{}},{
        "spaces":["space1",{"newContainerIDs":[{"pinned":{}},"pin",{"unpinned":{}},"today"]}],
        "items":["pin",{"id":"pin","childrenIds":["folder"]},
                 "folder",{"id":"folder","parentID":"pin"},
                 "tab1",{"id":"tab1","parentID":"folder","title":"Pinned",
                         "data":{"tab":{"savedURL":"https://pin.test/","savedTitle":"Original"}}},
                 "today",{"id":"today","childrenIds":["tab2"]},
                 "tab2",{"id":"tab2","data":{"tab":{"savedURL":"https://today.test/","savedTitle":"Open"}}},
                 "tab3",{"id":"tab3","data":{"tab":{"savedURL":"arc://settings"}}}]
    },{"private":{}},{"items":[{"data":{"tab":{"savedURL":"https://private.test/"}}}]}]}})");
    auto data = readSource({L"Arc", sidebar, SourceKind::arc});
    assert(data.warnings.empty());
    assert(data.bookmarks.size() == 1 && data.bookmarks[0].title == L"Pinned");
    assert(data.tabs.size() == 1 && data.tabs[0].title == L"Open");
    for (auto markers : {R"({"private":{}},)", R"({"other":{}},{"items":[]},{"private":{}},)"}) {
        write(sidebar, std::string(R"({"sidebar":{"containers":[)") + markers +
            R"({"items":[{"data":{"tab":{"savedURL":"https://private.test/"}}}]}]}})");
        auto privateOnly = readSource({L"", sidebar});
        assert(privateOnly.bookmarks.empty() && privateOnly.tabs.empty() && !privateOnly.warnings.empty());
    }
    auto profile = root / L"User Data/Default";
    write(profile / L"Bookmarks", R"({"roots":{"bar":{"type":"folder","children":[]}}})");
    assert(readSource({L"", profile}).bookmarks.empty());
}

void exports(const fs::path& root) {
    auto html = root / L"favoris.html";
    write(html, R"(<DL><p>
        <DT><A HREF="https://foo.test/?a=1&amp;b=2" ADD_DATE="12">L&#39;été &amp; &#x1F33F;</A>
        <DT><a data-href="https://wrong.test/" href = 'https://bar.test/'>Second</a>
        <DT><a href=https://bar.test/>Duplicate</a>
        <DT><a href="file:///C:/bad">File</a>
        <DT><a href="https://user:pass@bad.test/">Credentials</a>
        <DT><a href="data:text/html,test">Script</a>
    </DL>)");
    auto data = readSource({L"", html});
    assert(data.warnings.empty() && data.bookmarks.size() == 2);
    assert(data.bookmarks[0].url == L"https://foo.test/?a=1&b=2");
    assert(data.bookmarks[0].title == L"L'été & \U0001f33f");
    assert(data.bookmarks[1].url == L"https://bar.test/");

    auto md = root / L"Arc Data Export.md";
    write(md, "# Space\r\n- [Titre](https://example.test/a_(b))\r\n"
              "- [Duplicate](https://example.test/a_(b))\n"
              "- <https://second.test/>\n- https://third.test/\n- [Bad](file:///bad)");
    auto arc = readSource({L"", md});
    assert(arc.bookmarks.size() == 3 && arc.bookmarks[0].title == L"Titre");
    assert(arc.bookmarks[0].url == L"https://example.test/a_(b)");
    auto broken = root / L"invalid.json";
    for (auto value : {"{", "{}", R"({"unknown":[]})", R"({"tabs":[{}]})"}) {
        write(broken, value);
        assert(!readSource({L"", broken}).warnings.empty());
    }
    write(root / L"History", "invalid database");
    assert(!readSource({L"", root / L"History"}).warnings.empty());

    std::string tabs = R"({"windows":[{"tabs":[)";
    for (int i = 0; i <= maxPages; ++i) {
        if (i) tabs += ',';
        tabs += R"({"entries":[{"url":"https://tabs.test/)" + std::to_string(i) + R"("}]})";
    }
    tabs += "]}]}";
    write(root / L"many.jsonlz4", mozlz4(tabs));
    auto limited = readSource({L"", root / L"many.jsonlz4"});
    assert(limited.tabs.size() == maxPages && !limited.warnings.empty());
}

}

int main() {
    auto base = fs::canonical(L".deps");
    auto root = base / (L"import-test-" + std::to_wstring(GetCurrentProcessId())
        + L"-" + std::to_wstring(GetTickCount64()));
    if (!fs::create_directory(root)) return 1;
    auto local = root / L"Local";
    auto roaming = root / L"Roaming";
    if (!SetEnvironmentVariableW(L"LOCALAPPDATA", local.c_str()) ||
        !SetEnvironmentVariableW(L"APPDATA", roaming.c_str())) return 1;
    assert(findSources().empty());
    sensitiveLinks(root / L"Links");
    chromium(local / L"Google/Chrome/User Data/Profile 2");
    chromeSession(local / L"BraveSoftware/Brave-Browser/User Data/Default");
    brave(local / L"BraveSoftware/Brave-Browser/User Data/Profile 2");
    auto rootBrave = local / L"BraveSoftware/Brave-Browser/User Data";
    write(rootBrave / L"Guest Profile/Bookmarks", "{}");
    write(rootBrave / L"System Profile/Bookmarks", "{}");
    auto profiles = findProfiles(rootBrave);
    assert(profiles.size()==2 && profiles[0].name==L"Default" && profiles[1].name==L"Profile 2");
    assert(readSource(profiles[0]).bookmarks.empty() && readSource(profiles[1]).bookmarks.size()==4);
    write(local / L"BraveSoftware/Brave-Browser-Beta/User Data/Default/Bookmarks.bak", "{}");
    write(local / L"BraveSoftware/Brave-Browser-Nightly/User Data/Default/AccountBookmarks", "{}");
    firefox(roaming / L"zen/Profiles/été");
    arc(local / L"Packages/TheBrowserCompany.Arc_test/LocalCache/Local/Arc");
    exports(root);
    auto module = root / L"module";
    assert(fs::create_directory(module));
    auto png = fs::absolute("dist/Extensions/uBOL/img/icon_32.png");
    assert(fs::copy_file(png,root / L"outside.png"));
    auto manifest = module / L"manifest.json";
    write(manifest,R"({"name":"uBlock Origin","icons":{"32":"../outside.png"}})");
    assert(extensionIcon(module).empty());
    write(manifest,R"({"name":"uBlock Origin","icons":{"32":"icon.png"}})");
    write(module / L"icon.png","invalid image");
    assert(extensionIcon(module).empty());
    fs::copy_file(png,module / L"icon.png",fs::copy_options::overwrite_existing);
    assert(extensionIcon(module)==module / L"icon.png");

    auto sources = findSources();
    assert(sources.size() == 8);
    assert(std::count_if(sources.begin(),sources.end(),[](auto& source) {
        return source.name.starts_with(L"Brave");
    })==4);
    assert(std::count_if(sources.begin(), sources.end(), [](const Source& s) {
        return s.kind == SourceKind::arc;
    }) == 1);
    if (fs::canonical(root).parent_path() != base) return 1;
    fs::remove_all(root);
    std::cout << "Browser import tests passed\n";
}
