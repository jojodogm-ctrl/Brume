#include "import.h"

#include <windows.h>
#include <winsqlite/winsqlite3.h>
#include <lz4.h>
#include <yyjson.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace brume {
namespace {

namespace fs = std::filesystem;
using std::string;
using std::string_view;
using std::wstring;
using Path = fs::path;
using Json = yyjson_val*;

constexpr size_t maxFile = 32 * 1024 * 1024;
constexpr size_t maxRows = 100000;

bool file(const Path& path) {
    std::error_code error;
    return fs::is_regular_file(path, error);
}

bool folder(const Path& path) {
    std::error_code error;
    return fs::is_directory(path, error);
}

wstring wide(string_view text) {
    if (text.empty() || text.size() > 65536) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0);
    wstring result(n, 0);
    if (n) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), result.data(), n);
    return result;
}

string readFile(const Path& path, size_t padding = 0) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    auto n = in.tellg();
    if (n <= 0 || n > std::streamoff(maxFile)) return {};
    string bytes(size_t(n) + padding, 0);
    if (!in.seekg(0).read(bytes.data(), n)) return {};
    if (n < 8 || std::memcmp(bytes.data(), "mozLz40\0", 8)) return bytes;
    if (n <= 12) return {};
    uint32_t length;
    std::memcpy(&length, bytes.data() + 8, 4);
    if (!length || length > maxFile) return {};
    string buffer(length + padding, 0);
    if (LZ4_decompress_safe(bytes.data() + 12, buffer.data(), int(n) - 12, int(length))
        != int(length)) return {};
    return buffer;
}

template<class Reader>
bool jsonFile(const Path& path, Reader read) {
    auto bytes = readFile(path, YYJSON_PADDING_SIZE);
    if (bytes.empty()) return false;
    yyjson_alc bounded{
        [](void*, size_t size) { return size > maxFile * 2 ? nullptr : std::malloc(size); },
        [](void*, void* p, size_t, size_t size) { return size > maxFile * 2 ? nullptr : std::realloc(p, size); },
        [](void*, void* p) { std::free(p); }, nullptr
    };
    auto flags = YYJSON_READ_INSITU | YYJSON_READ_ALLOW_BOM;
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read_opts(bytes.data(), bytes.size() - YYJSON_PADDING_SIZE, flags, &bounded, nullptr), yyjson_doc_free);
    return doc && read(yyjson_doc_get_root(doc.get()));
}

Json get(Json obj, const char* key) {
    return yyjson_obj_get(obj, key);
}

string_view str(Json value) {
    if (!yyjson_is_str(value)) return {};
    return {yyjson_get_str(value), yyjson_get_len(value)};
}

template<class Fn>
void each(Json values, Fn visit) {
    if (yyjson_is_obj(values)) {
        auto iter = yyjson_obj_iter_with(values);
        while (auto key = yyjson_obj_iter_next(&iter)) visit(yyjson_obj_iter_get_val(key));
    } else {
        auto iter = yyjson_arr_iter_with(values);
        while (auto value = yyjson_arr_iter_next(&iter)) visit(value);
    }
}

enum Group { bookmark, history, tab };

struct Import {
    ImportData data;
    std::array<std::unordered_set<wstring>, 3> seen;
    size_t remaining = 24 * 1024 * 1024;

    void warn(const wchar_t* message) {
        if (std::find(data.warnings.begin(), data.warnings.end(), message) == data.warnings.end())
            data.warnings.emplace_back(message);
    }

    bool add(Group group, Page page, long long timestamp = 0, wstring folder = {}) {
        auto& urls = seen[group];
        if (!isWebUrl(page.url) || urls.contains(page.url)) return true;
        if (isSensitiveUrl(page.url)) {
            warn(L"Des liens de connexion ou signés ont été ignorés pour protéger tes données.");
            return true;
        }
        if (urls.size() >= (group == tab ? size_t(maxPages) : maxRows)) {
            warn(group == tab ? L"Seuls les 512 premiers onglets ont été retenus."
                              : L"Import limité à 100 000 favoris et 100 000 pages d’historique.");
            return false;
        }
        auto& title = page.title;
        if (title.size() > 512) title.resize(512);
        if (!title.empty() && IS_HIGH_SURROGATE(title.back())) title.pop_back();
        for (auto& c : title)
            if (c < 32 || (c >= 127 && c <= 159) || (c >= 0x2028 && c <= 0x202e)
                || (c >= 0x2066 && c <= 0x2069)) c = L' ';
        if (title.empty()) title = hostName(page.url);
        size_t size = page.url.size() + title.size() + folder.size();
        if (size > remaining) {
            warn(L"Import partiel, volume de texte trop important.");
            return false;
        }
        remaining -= size;
        urls.insert(page.url);
        if (group == tab) data.tabs.push_back(std::move(page));
        else if (group == bookmark) data.bookmarks.push_back({std::move(page),std::move(folder)});
        else data.history.push_back({std::move(page), timestamp});
        return true;
    }
};

wstring column(sqlite3_stmt* row, int i) {
    auto text = static_cast<const wchar_t*>(sqlite3_column_text16(row, i));
    int n = sqlite3_column_bytes16(row, i) / 2;
    return text && n <= 16384 ? wstring(text, n) : wstring{};
}

bool query(sqlite3* db, Import& out, Group group, const char* sql) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> row(stmt, sqlite3_finalize);
    int status;
    size_t before = out.remaining;
    while ((status = sqlite3_step(stmt)) == SQLITE_ROW) {
        long long time = group == history ? sqlite3_column_int64(stmt, 2) : 0;
        if (!out.add(group, {column(stmt, 0), column(stmt, 1)}, time)) return true;
    }
    if (status == SQLITE_DONE) return true;
    out.remaining = before;
    out.seen[group].clear();
    if (group == history) out.data.history.clear();
    else out.data.bookmarks.clear();
    return false;
}

bool lockedHistory(const Path& path, Import& out, const char* visits, ULONGLONG deadline) {
    auto deserialize = std::bit_cast<decltype(&sqlite3_deserialize)>(
        GetProcAddress(GetModuleHandleW(L"winsqlite3.dll"),"sqlite3_deserialize"));
    if (!deserialize) return false;
    auto clean = [&] {
        for (auto suffix : {L"-journal",L"-wal"}) {
            std::error_code ec;
            auto size = fs::file_size(path.wstring()+suffix,ec);
            if (ec!=std::errc::no_such_file_or_directory && (ec || size)) return false;
        }
        return true;
    };
    if (!clean()) return false;
    std::ifstream input(path,std::ios::binary | std::ios::ate);
    auto size = input.tellg();
    if (size<100 || size>std::streamoff(256*1024*1024)) return false;
    std::vector<unsigned char> bytes(static_cast<size_t>(size));
    if (!input.seekg(0).read(reinterpret_cast<char*>(bytes.data()),size) ||
        std::memcmp(bytes.data(),"SQLite format 3\0",16) || bytes[18]!=1 || bytes[19]!=1) return false;
    // An idle Chromium instance can retain an exclusive SQLite lock between writes.
    char header[100];
    if (!input.seekg(0).read(header,sizeof(header)) || std::memcmp(header,bytes.data(),sizeof(header)) ||
        input.seekg(0,std::ios::end).tellg()!=size || !clean()) return false;
    sqlite3* db = nullptr;
    int status = sqlite3_open_v2(":memory:",&db,SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,nullptr);
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> connection(db,sqlite3_close);
    if (status!=SQLITE_OK || deserialize(db,"main",bytes.data(),size,size,SQLITE_DESERIALIZE_READONLY)!=SQLITE_OK)
        return false;
    sqlite3_limit(db,SQLITE_LIMIT_LENGTH,2*1024*1024);
    sqlite3_progress_handler(db,10000,[](void* end) {
        return int(GetTickCount64()>*static_cast<ULONGLONG*>(end));
    },&deadline);
    if (sqlite3_exec(db,"PRAGMA trusted_schema=OFF; PRAGMA temp_store=MEMORY",nullptr,nullptr,nullptr)!=SQLITE_OK)
        return false;
    bool valid = false;
    status = sqlite3_exec(db,"PRAGMA quick_check(1)",[](void* result,int n,char** values,char**) {
        *static_cast<bool*>(result) = n==1 && values[0] && !std::strcmp(values[0],"ok");
        return 0;
    },&valid,nullptr);
    return status==SQLITE_OK && valid && query(db,out,history,visits);
}

void database(const Path& path, Import& out, bool firefox) {
    sqlite3* db = nullptr;
    auto name = path.u8string();
    auto status = sqlite3_open_v2(reinterpret_cast<const char*>(name.c_str()), &db, SQLITE_OPEN_READONLY, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> connection(db, sqlite3_close);
    if (status != SQLITE_OK) {
        out.warn(L"Base inaccessible. Ferme le navigateur d’origine et réessaie.");
        return;
    }
    sqlite3_busy_timeout(db, 250);
    sqlite3_limit(db, SQLITE_LIMIT_LENGTH, 2 * 1024 * 1024);
    ULONGLONG deadline = GetTickCount64() + 20000;
    sqlite3_progress_handler(db, 10000, [](void* end) {
        return int(GetTickCount64() > *static_cast<ULONGLONG*>(end));
    }, &deadline);
    if (sqlite3_exec(db, "PRAGMA trusted_schema = OFF; BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK) {
        out.warn(L"Impossible de lire la base de données.");
        return;
    }
    if (firefox && !query(db, out, bookmark,
            "SELECT p.url, coalesce(nullif(b.title, ''), p.title) "
            "FROM moz_bookmarks b JOIN moz_places p ON b.fk = p.id WHERE b.type = 1 ORDER BY b.id"))
        out.warn(L"Favoris indisponibles. Ferme le navigateur d’origine et réessaie.");
    const char* visits = firefox
        ? "SELECT url, title, last_visit_date / 1000000 FROM moz_places "
          "WHERE last_visit_date > 0 ORDER BY last_visit_date DESC"
        : "SELECT url, title, last_visit_time / 1000000 - 11644473600 FROM urls "
          "WHERE last_visit_time > 11644473600000000 ORDER BY last_visit_time DESC";
    if (!query(db, out, history, visits)) {
        auto error = sqlite3_errcode(db);
        bool busy = error == SQLITE_BUSY || error == SQLITE_LOCKED;
        if (firefox || !busy || !lockedHistory(path,out,visits,deadline))
            out.warn(L"Historique indisponible. Ferme le navigateur d’origine et réessaie.");
    }
    sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
}

void chromeBookmarks(Json node, Import& out, wstring folder = {}, int depth = 0) {
    if (depth > 100) {
        out.warn(L"Certains dossiers de favoris sont trop imbriqués.");
        return;
    }
    auto name = wide(str(get(node, "name")));
    if (str(get(node, "type")) == "url") {
        out.add(bookmark, {wide(str(get(node, "url"))), std::move(name)}, 0, std::move(folder));
        return;
    }
    if (depth && !name.empty() && folder.size()+name.size()<510) {
        for (auto& c : name) if (c<32 || (c>=0x202a && c<=0x202e)) c = L' ';
        if (!folder.empty()) folder += L" › ";
        folder += name;
    }
    each(get(node, "children"), [&](Json child) { chromeBookmarks(child, out, folder, depth + 1); });
}

bool bookmarkRoots(Json roots, Import& out) {
    if (!yyjson_is_obj(roots)) return false;
    auto bar = get(roots,"bookmark_bar");
    if (bar) chromeBookmarks(bar,out);
    each(roots,[&](Json tree) { if (tree!=bar) chromeBookmarks(tree,out); });
    return true;
}

void chromiumBookmarks(const Path& profile, Import& out) {
    auto read = [&](const Path& path) {
        return jsonFile(path,[&](Json root) { return bookmarkRoots(get(root,"roots"),out); });
    };
    for (auto name : {L"Bookmarks",L"AccountBookmarks"}) {
        auto current = profile / name;
        auto backup = profile / (wstring(name)+L".bak");
        if (!file(current) && !file(backup)) continue;
        if (read(current)) continue;
        if (read(backup))
            out.warn(L"Fichier de favoris indisponible. Vérifie les favoris de la copie de secours avant l’import.");
        else out.warn(L"Favoris illisibles. Tu peux aussi importer un export HTML.");
    }
}

template<class T>
bool take(string_view& bytes, T& value) {
    if (bytes.size() < sizeof(value)) return false;
    std::memcpy(&value, bytes.data(), sizeof(value));
    bytes.remove_prefix(sizeof(value));
    return true;
}

Page navigation(string_view bytes) {
    uint32_t length;
    if (!take(bytes, length) || length > bytes.size()) return {};
    Page page{wide(bytes.substr(0, length)), {}};
    // Chromium Pickle fields are padded to four-byte boundaries.
    auto padded = (length + 3u) & ~3u;
    if (padded > bytes.size()) return {};
    bytes.remove_prefix(padded);
    if (!take(bytes, length) || length > bytes.size() / sizeof(wchar_t)) return {};
    page.title.resize(std::min(length, 512u));
    std::memcpy(page.title.data(), bytes.data(), page.title.size() * sizeof(wchar_t));
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, page.title.data(), int(page.title.size()),
                             nullptr, 0, nullptr, nullptr))
        page.title.clear();
    return page;
}

struct SessionTab {
    int window = 0, position = 0, selected = 0;
    std::map<int, string_view> entries;

    bool prune(int start, int count, size_t& budget) {
        if (start < 0 || count < 0 || count > INT_MAX - start || entries.size() > budget) return false;
        if (count == 0) return true;
        budget -= entries.size();
        auto after = start + count;
        if (selected >= after) selected -= count;
        else if (selected >= start) selected = start - 1;
        auto it = entries.erase(entries.lower_bound(start), entries.lower_bound(after));
        while (it != entries.end()) {
            auto entry = entries.extract(it++);
            entry.key() -= count;
            entries.insert(std::move(entry));
        }
        return true;
    }
};

bool chromiumSession(string_view bytes, Import& out) {
    enum Command {
        setWindow = 0, setPosition = 2, pruneBack = 5, update = 6, selectEntry = 7,
        pruneFront = 11, closeTab = 16, closeWindow = 17, pruneRange = 24, marker = 255
    };
    if (!bytes.starts_with(string_view("SNSS\3\0\0\0", 8))) return false;
    bytes.remove_prefix(8);
    bool complete = false;
    std::map<int, SessionTab> tabs;
    std::unordered_set<int> closed;
    size_t commands = 0;
    size_t pruneBudget = 1000000;
    while (!bytes.empty()) {
        uint16_t length;
        if (!take(bytes, length) || !length || length > bytes.size() || ++commands > 250000) return false;
        int command = static_cast<unsigned char>(bytes.front());
        auto payload = bytes.substr(1, length - 1);
        bytes.remove_prefix(length);
        int id, index, count;
        if (command == marker) {
            complete = true;
        } else if (command == closeTab || command == closeWindow) {
            if (!take(payload, id)) return false;
            if (command == closeTab) tabs.erase(id);
            else closed.insert(id);
        } else if (command == update) {
            uint32_t size;
            if (!take(payload, size) || size != payload.size() || !take(payload, id)
                || !take(payload, index) || index < 0) return false;
            auto& entries = tabs[id].entries;
            entries[index] = payload;
            if (entries.size() > 256) return false;
        } else if (command == setWindow || command == setPosition || command == selectEntry ||
                   command == pruneBack || command == pruneFront || command == pruneRange) {
            if (!take(payload, id) || !take(payload, index)) return false;
            if (command == setWindow) {
                tabs[index].window = id;
            } else {
                auto& state = tabs[id];
                if (command == setPosition) state.position = index;
                else if (command == selectEntry) state.selected = index;
                else if (index < 0) return false;
                else if (command == pruneBack) state.entries.erase(state.entries.lower_bound(index), state.entries.end());
                else if (command == pruneFront) {
                    if (!state.prune(0, index, pruneBudget)) return false;
                } else if (!take(payload, count) || !state.prune(index, count, pruneBudget)) return false;
            }
        }
        if (tabs.size() > 10000) return false;
    }
    if (!complete) return false;
    std::vector<const SessionTab*> open;
    for (auto& [id, state] : tabs)
        if (state.window > 0 && !closed.contains(state.window) && state.entries.contains(state.selected))
            open.push_back(&state);
    std::stable_sort(open.begin(), open.end(), [](auto a, auto b) {
        return std::tie(a->window, a->position) < std::tie(b->window, b->position);
    });
    for (auto state : open)
        if (!out.add(tab, navigation(state->entries.at(state->selected)))) break;
    return true;
}

bool sessionName(const wstring& name) {
    return name.starts_with(L"Session_") && name.size() > 8 &&
           name.find_first_not_of(L"0123456789", 8) == wstring::npos;
}

void chromeTabs(const Path& profile, Import& out) {
    Path newest;
    wstring latest;
    for (auto dir : {L"Sessions", L"Sessions_Encrypted"}) {
        std::error_code error;
        for (fs::directory_iterator it(profile / dir, error); !error && it != fs::directory_iterator(); it.increment(error)) {
            auto name = it->path().filename().wstring();
            if (!sessionName(name) || !file(it->path())) continue;
            if (name.size() > latest.size() || (name.size() == latest.size() && name >= latest)) {
                latest = name;
                newest = it->path();
            }
        }
    }
    if (newest.empty()) return;
    if (newest.parent_path().filename() == L"Sessions_Encrypted")
        out.warn(L"Les onglets chiffrés ne peuvent pas être importés.");
    else if (!chromiumSession(readFile(newest), out))
        out.warn(L"Session Chromium illisible, incomplète ou non prise en charge.");
}

bool session(Json root, Import& out) {
    if (!yyjson_is_arr(get(root, "tabs")) && !yyjson_is_arr(get(root, "windows"))) return false;
    if (yyjson_is_true(get(root, "isPrivate"))) return true;
    auto readWindow = [&](Json window) {
        if (yyjson_is_true(get(window, "isPrivate"))) return;
        each(get(window, "tabs"), [&](Json item) {
            if (yyjson_is_true(get(item, "isPrivate"))) return;
            auto entries = get(item, "entries");
            auto index = yyjson_get_uint(get(item, "index"));
            auto entry = index ? yyjson_arr_get(entries, index - 1) : yyjson_arr_get_last(entries);
            if (!entry) return;
            auto title = str(get(item, "zenStaticLabel"));
            if (title.empty()) title = str(get(entry, "title"));
            Page page{wide(str(get(entry, "url"))), wide(title)};
            if (yyjson_is_true(get(item, "pinned")) || yyjson_is_true(get(item, "zenEssential")))
                out.add(bookmark, page);
            out.add(tab, std::move(page));
        });
    };
    readWindow(root);
    each(get(root, "windows"), readWindow);
    return true;
}

void firefoxSessions(const Path& profile, Import& out) {
    auto read = [&](const Path& path) {
        if (file(path) && !jsonFile(path, [&](Json root) { return session(root, out); }))
            out.warn(L"Session illisible ou trop volumineuse (32 Mio maximum).");
    };
    read(profile / L"zen-sessions.jsonlz4");
    auto saved = profile / L"sessionstore.jsonlz4";
    auto recovery = profile / L"sessionstore-backups/recovery.jsonlz4";
    read(file(saved) ? saved : recovery);
}

bool arcSidebar(Json root, Import& out) {
    bool found = false;
    auto containers = get(get(root, "sidebar"), "containers");
    auto iter = yyjson_arr_iter_with(containers);
    Json global = nullptr;
    while (auto label = yyjson_arr_iter_next(&iter)) {
        if (get(label, "global")) {
            global = yyjson_arr_iter_next(&iter);
            if (!global) return false;
            break;
        }
    }
    if (!global && yyjson_arr_size(containers) == 1) global = yyjson_arr_get_first(containers);
    if (!global || get(global, "private") || yyjson_is_true(get(global, "isPrivate"))) return false;
    each(containers, [&](Json container) {
        if (container != global) return;
        Json items = get(container, "items");
        if (!items) return;
        found = true;
        std::unordered_set<string_view> unpinned;
        each(get(container, "spaces"), [&](Json space) {
            for (auto key : {"newContainerIDs", "containerIDs"}) {
                auto ids = get(space, key);
                auto today = str(get(ids, "unpinned"));
                if (!today.empty()) unpinned.insert(today);
                auto iter = yyjson_arr_iter_with(ids);
                while (auto label = yyjson_arr_iter_next(&iter)) {
                    auto id = str(yyjson_arr_iter_next(&iter));
                    if (!id.empty() && (get(label, "unpinned") || str(label) == "unpinned"))
                        unpinned.insert(id);
                }
            }
        });
        std::unordered_map<string_view, string_view> parents;
        each(items, [&](Json item) {
            auto id = str(get(item, "id"));
            if (id.empty()) return;
            auto parent = str(get(item, "parentID"));
            if (!parent.empty()) parents[id] = parent;
            each(get(item, "childrenIds"), [&](Json child) {
                if (!str(child).empty()) parents.try_emplace(str(child), id);
            });
        });
        each(items, [&](Json item) {
            auto link = get(get(item, "data"), "tab");
            if (!link || yyjson_is_true(get(item, "isPrivate")) || yyjson_is_true(get(link, "isPrivate"))) return;
            auto label = str(get(item, "title"));
            if (label.empty()) label = str(get(link, "savedTitle"));
            auto id = str(get(item, "id"));
            if (id.empty()) id = str(get(item, "parentID"));
            for (int i = 0; i < 100 && !unpinned.contains(id); ++i) {
                auto parent = parents.find(id);
                if (parent == parents.end()) break;
                id = parent->second;
            }
            out.add(unpinned.contains(id) ? tab : bookmark, {wide(str(get(link, "savedURL"))), wide(label)});
        });
    });
    return found;
}

wstring entities(string_view text) {
    auto input = wide(text);
    wstring result;
    result.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == L'&') {
            auto length = std::wstring_view(input).substr(i + 1, 12).find(L';');
            if (length != wstring::npos) {
                auto name = input.substr(i + 1, length);
                unsigned long value = 0;
                if (name == L"amp") value = L'&';
                else if (name == L"lt") value = L'<';
                else if (name == L"gt") value = L'>';
                else if (name == L"quot") value = L'"';
                else if (name == L"apos") value = L'\'';
                else if (name == L"nbsp") value = L' ';
                else if (name.starts_with(L'#')) {
                    bool hex = name.starts_with(L"#x") || name.starts_with(L"#X");
                    wchar_t* stop;
                    value = std::wcstoul(name.c_str() + (hex ? 2 : 1), &stop, hex ? 16 : 10);
                    if (*stop != 0) value = 0;
                }
                if (value && value <= 0x10ffff && !(value >= 0xd800 && value <= 0xdfff)) {
                    if (value > 0xffff) {
                        result += wchar_t(0xd800 + ((value - 0x10000) >> 10));
                        value = 0xdc00 + (value & 1023);
                    }
                    result += wchar_t(value);
                    i += length + 1;
                    continue;
                }
            }
        }
        result += input[i];
    }
    return result;
}

string_view href(string_view attributes) {
    constexpr auto spaces = " \t\r\n";
    size_t i = 0;
    while ((i = attributes.find_first_not_of(spaces, i)) != string_view::npos) {
        auto end = attributes.find_first_of("= \t\r\n", i);
        if (end == string_view::npos) break;
        auto name = attributes.substr(i, end - i);
        i = attributes.find_first_not_of(spaces, end);
        if (i == string_view::npos) break;
        if (attributes[i] != '=') continue;
        i = attributes.find_first_not_of(spaces, i + 1);
        if (i == string_view::npos) break;
        char quote = attributes[i];
        if (quote == '"' || quote == '\'') {
            ++i;
            end = attributes.find(quote, i);
        } else {
            end = attributes.find_first_of(spaces, i);
        }
        if (name.size() == 4 && _strnicmp(name.data(), "href", 4) == 0)
            return attributes.substr(i, end - i);
        if (end == string_view::npos) break;
        i = end + 1;
    }
    return {};
}

void html(string_view text, Import& out) {
    size_t i = 0;
    while ((i = text.find('<', i)) != string_view::npos) {
        ++i;
        if (i + 1 >= text.size() || (text[i] != 'a' && text[i] != 'A')
            || !std::isspace(static_cast<unsigned char>(text[i + 1]))) continue;
        auto end = text.find('>', i);
        if (end == string_view::npos) break;
        auto link = href(text.substr(i + 1, end - i - 1));
        i = end + 1;
        if (link.empty()) continue;
        auto title = text.substr(i, text.find('<', i) - i);
        if (!out.add(bookmark, {entities(link), entities(title)})) return;
    }
}

void markdown(string_view text, Import& out) {
    while (!text.empty()) {
        auto end = text.find('\n');
        auto line = text.substr(0, end);
        text.remove_prefix(end == string_view::npos ? text.size() : end + 1);
        auto middle = line.find("](");
        auto start = line.find('[');
        auto stop = line.rfind(')');
        string_view label, url;
        if (start < middle && middle != string_view::npos && stop != string_view::npos && stop > middle + 2) {
            label = line.substr(start + 1, middle - start - 1);
            url = line.substr(middle + 2, stop - middle - 2);
            if (url.starts_with('<') && url.ends_with('>')) url = url.substr(1, url.size() - 2);
        } else {
            auto pos = std::min(line.find("https://"), line.find("http://"));
            if (pos == string_view::npos) continue;
            url = line.substr(pos, line.find_first_of(" \t\r>", pos) - pos);
        }
        if (!out.add(bookmark, {wide(url), wide(label)})) return;
    }
}

void importFile(const Path& path, SourceKind kind, Import& out) {
    auto name = path.filename().wstring();
    auto ext = path.extension().wstring();
    if (sessionName(name)) {
        if (path.parent_path().filename() == L"Sessions_Encrypted" || !chromiumSession(readFile(path), out))
            out.warn(L"Session Chromium illisible, chiffrée ou non prise en charge.");
    } else if (!_wcsicmp(name.c_str(), L"places.sqlite") || !_wcsicmp(name.c_str(), L"History")) {
        database(path, out, !_wcsicmp(name.c_str(), L"places.sqlite"));
    } else if (!_wcsicmp(ext.c_str(), L".md") || !_wcsicmp(ext.c_str(), L".markdown")) {
        auto bytes = readFile(path);
        if (bytes.empty()) out.warn(L"Export vide, illisible ou trop volumineux (32 Mio maximum).");
        else markdown(bytes, out);
    } else if (kind == SourceKind::html || !_wcsicmp(ext.c_str(), L".html") || !_wcsicmp(ext.c_str(), L".htm")) {
        auto bytes = readFile(path);
        if (bytes.empty()) out.warn(L"Export vide, illisible ou trop volumineux (32 Mio maximum).");
        else html(bytes, out);
    } else {
        bool ok = jsonFile(path, [&](Json root) {
            if (auto roots = get(root, "roots")) return bookmarkRoots(roots,out);
            if (get(root, "sidebar")) return arcSidebar(root, out);
            return session(root, out);
        });
        if (!ok) out.warn(L"Fichier illisible, inconnu ou trop volumineux (32 Mio maximum).");
    }
}

SourceKind detect(const Path& profile) {
    if (file(profile / L"places.sqlite") || file(profile / L"zen-sessions.jsonlz4")
        || file(profile / L"sessionstore.jsonlz4") || file(profile / L"sessionstore-backups/recovery.jsonlz4"))
        return SourceKind::firefox;
    if (file(profile / L"StorableSidebar.json")) return SourceKind::arc;
    if (file(profile / L"History") || file(profile / L"Bookmarks") || file(profile / L"Bookmarks.bak") ||
        file(profile / L"AccountBookmarks") || folder(profile / L"Sessions") || folder(profile / L"Sessions_Encrypted"))
        return SourceKind::chromium;
    return SourceKind::autoDetect;
}

template<class Fn>
void subfolders(const Path& root, Fn fn) {
    std::error_code error;
    for (fs::directory_iterator it(root, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        auto attr = GetFileAttributesW(it->path().c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)
            && !(attr & FILE_ATTRIBUTE_REPARSE_POINT)) fn(it->path());
    }
}

Path environment(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (!n) return {};
    wstring path(n, 0);
    auto count = GetEnvironmentVariableW(name, path.data(), n);
    if (!count || count >= n) return {};
    path.resize(count);
    return Path(path);
}

}

std::vector<Source> findProfiles(const Path& root) {
    std::vector<Source> result;
    subfolders(root, [&](const Path& dir) {
        auto name = dir.filename().wstring();
        if (name == L"System Profile" || name == L"Guest Profile") return;
        auto kind = detect(dir);
        if (kind == SourceKind::chromium || kind == SourceKind::firefox)
            result.push_back({std::move(name),dir,kind});
    });
    std::sort(result.begin(),result.end(),[](auto& a,auto& b) { return a.name < b.name; });
    return result;
}

std::vector<Source> findSources() {
    std::vector<Source> result;
    auto profiles = [&](const wchar_t* browser, const Path& root, SourceKind kind) {
        if (detect(root) == kind) result.push_back({browser, root, kind});
        for (auto& profile : findProfiles(root))
            if (profile.kind == kind)
                result.push_back({browser + wstring(L" · ") + profile.name,profile.path,kind});
    };
    auto arc = [&](const Path& root) {
        if (file(root / L"StorableSidebar.json"))
            result.push_back({L"Arc · Barre latérale (tous les espaces)", root / L"StorableSidebar.json", SourceKind::arc});
        profiles(L"Arc", root / L"User Data", SourceKind::chromium);
    };
    auto local = environment(L"LOCALAPPDATA");
    auto roaming = environment(L"APPDATA");
    if (!roaming.empty()) {
        profiles(L"Zen", roaming / L"zen/Profiles", SourceKind::firefox);
        profiles(L"Firefox", roaming / L"Mozilla/Firefox/Profiles", SourceKind::firefox);
        profiles(L"LibreWolf", roaming / L"librewolf/Profiles", SourceKind::firefox);
        profiles(L"Waterfox", roaming / L"Waterfox/Profiles", SourceKind::firefox);
        profiles(L"Floorp", roaming / L"Floorp/Profiles", SourceKind::firefox);
        profiles(L"Opera", roaming / L"Opera Software/Opera Stable", SourceKind::chromium);
        profiles(L"Opera GX", roaming / L"Opera Software/Opera GX Stable", SourceKind::chromium);
    }
    if (!local.empty()) {
        profiles(L"Chrome", local / L"Google/Chrome/User Data", SourceKind::chromium);
        profiles(L"Chrome Beta", local / L"Google/Chrome Beta/User Data", SourceKind::chromium);
        profiles(L"Chromium", local / L"Chromium/User Data", SourceKind::chromium);
        profiles(L"Brave", local / L"BraveSoftware/Brave-Browser/User Data", SourceKind::chromium);
        profiles(L"Brave Beta", local / L"BraveSoftware/Brave-Browser-Beta/User Data", SourceKind::chromium);
        profiles(L"Brave Nightly", local / L"BraveSoftware/Brave-Browser-Nightly/User Data", SourceKind::chromium);
        profiles(L"Edge", local / L"Microsoft/Edge/User Data", SourceKind::chromium);
        profiles(L"Vivaldi", local / L"Vivaldi/User Data", SourceKind::chromium);
        arc(local / L"Arc");
        subfolders(local / L"Packages", [&](const Path& package) {
            auto name = package.filename().wstring();
            if (name.starts_with(L"TheBrowserCompany.Arc_")) arc(package / L"LocalCache/Local/Arc");
            if (name.starts_with(L"Mozilla.Firefox_"))
                profiles(L"Firefox", package / L"LocalCache/Roaming/Mozilla/Firefox/Profiles", SourceKind::firefox);
        });
    }
    std::sort(result.begin(), result.end(), [](const Source& a, const Source& b) { return a.name < b.name; });
    return result;
}

ExtensionPages extensionPages(const Path& folder) {
    ExtensionPages pages;
    std::error_code ec;
    auto manifest = folder / L"manifest.json";
    if (fs::file_size(manifest,ec)>1024*1024 || ec) return {};
    jsonFile(manifest,[&](Json root) {
        auto path = [](Json value) {
            auto url = wide(str(value));
            if (url.starts_with(L"/")) url.erase(0,1);
            if (url.size()>512 || url.starts_with(L"/") || url.find(L"..")!=wstring::npos ||
                url.find_first_of(L":\\")!=wstring::npos ||
                std::any_of(url.begin(),url.end(),[](wchar_t c) { return c<32; })) return wstring{};
            return url;
        };
        pages.popup = path(get(get(root,"action"),"default_popup"));
        if (pages.popup.empty()) pages.popup = path(get(get(root,"browser_action"),"default_popup"));
        pages.options = path(get(get(root,"options_ui"),"page"));
        if (pages.options.empty()) pages.options = path(get(root,"options_page"));
        return true;
    });
    return pages;
}

std::filesystem::path extensionIcon(const Path& folder) {
    std::error_code ec;
    auto root = fs::canonical(folder,ec);
    if (ec || fs::file_size(root / "manifest.json",ec)>1024*1024 || ec) return {};
    Path result;
    jsonFile(root / "manifest.json",[&](Json manifest) {
        auto check = [&](Json value) {
            auto name = wide(str(value));
            if (name.empty() || name.size()>500 || name.find(L'\0')!=wstring::npos ||
                name.find_first_of(L":\\")!=wstring::npos || name.starts_with(L"//")) return false;
            if (name.front()==L'/') name.erase(0,1);
            Path rel(name);
            if (rel.has_root_path() || rel.extension()!=L".png") return false;
            auto path = root;
            for (auto& part : rel) {
                if (part==L".." || part==L"." || part.empty()) return false;
                path /= part;
                if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) return false;
            }
            if (!file(path) || fs::file_size(path,ec)>512*1024 || ec) return false;
            unsigned char header[24]{};
            if (!std::ifstream(path,std::ios::binary).read(reinterpret_cast<char*>(header),sizeof(header)) ||
                std::memcmp(header,"\x89PNG\r\n\x1a\n",8) || std::memcmp(header+12,"IHDR",4)) return false;
            for (int i : {16,20}) if (header[i] || header[i+1] || header[i+2]>1) return false;
            result = std::move(path);
            return true;
        };
        for (auto icons : {get(get(manifest,"action"),"default_icon"),
                           get(get(manifest,"browser_action"),"default_icon"), get(manifest,"icons")}) {
            if (check(icons)) return true;
            for (auto size : {"32","24","16","38","19","48","64","128"})
                if (check(get(icons,size))) return true;
        }
        return false;
    });
    return result;
}

ImportData readSource(const Source& source) {
    Import out;
    auto& path = source.path;
    if (file(path)) {
        importFile(path, source.kind, out);
    } else if (folder(path)) {
        auto kind = source.kind == SourceKind::autoDetect ? detect(path) : source.kind;
        if (kind == SourceKind::firefox) {
            if (file(path / L"places.sqlite")) database(path / L"places.sqlite", out, true);
            firefoxSessions(path, out);
        } else if (kind == SourceKind::chromium || kind == SourceKind::arc) {
            chromiumBookmarks(path,out);
            for (auto part : {L"History", L"StorableSidebar.json"})
                if (file(path / part)) importFile(path / part, kind, out);
            chromeTabs(path, out);
        }
    }
    if (out.data.bookmarks.empty() && out.data.history.empty() && out.data.tabs.empty() && out.data.warnings.empty())
        out.warn(L"Aucune page web à importer dans cette source.");
    return std::move(out.data);
}

}
