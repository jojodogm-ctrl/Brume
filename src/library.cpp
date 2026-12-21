#include "library.h"
#include <windows.h>
#include <gdiplus.h>
#include <winsqlite/winsqlite3.h>
#include <ctime>
#include <cstring>

namespace brume {
namespace {
struct Database {
    sqlite3* db = nullptr;
    sqlite3_stmt* statement = nullptr;
    explicit Database(const std::filesystem::path& path) {
        if (sqlite3_open16(path.c_str(), &db) != SQLITE_OK) {
            if (db) sqlite3_close(db);
            db = nullptr;
            return;
        }
        sqlite3_busy_timeout(db, 1500);
        exec("PRAGMA trusted_schema=OFF; PRAGMA secure_delete=ON;"
             "CREATE TABLE IF NOT EXISTS pages (kind INTEGER NOT NULL,url TEXT NOT NULL,"
             "title TEXT,visited INTEGER,PRIMARY KEY(kind,url));"
             "CREATE INDEX IF NOT EXISTS recent ON pages(kind,visited DESC);"
             "CREATE TABLE IF NOT EXISTS hidden_bookmarks (url TEXT PRIMARY KEY);"
             "CREATE TABLE IF NOT EXISTS folders (name TEXT PRIMARY KEY NOT NULL);"
             "CREATE TABLE IF NOT EXISTS bookmark_folders (url TEXT PRIMARY KEY,folder TEXT NOT NULL);"
             "CREATE INDEX IF NOT EXISTS by_folder ON bookmark_folders(folder);"
             "CREATE TRIGGER IF NOT EXISTS register_folder AFTER INSERT ON bookmark_folders "
             "BEGIN INSERT OR IGNORE INTO folders(name) VALUES(NEW.folder); END;"
             "CREATE TRIGGER IF NOT EXISTS rename_folder AFTER UPDATE OF name ON folders "
             "BEGIN UPDATE bookmark_folders SET folder=NEW.name WHERE folder=OLD.name; END;"
             "CREATE TRIGGER IF NOT EXISTS unlink_folder AFTER DELETE ON folders "
             "BEGIN DELETE FROM bookmark_folders WHERE folder=OLD.name; END;"
             "CREATE TRIGGER IF NOT EXISTS remove_bookmark_folder AFTER DELETE ON pages WHEN OLD.kind=1 "
             "BEGIN DELETE FROM bookmark_folders WHERE url=OLD.url; END;"
             "CREATE TRIGGER IF NOT EXISTS remove_hidden_bookmark AFTER DELETE ON pages WHEN OLD.kind=1 "
             "BEGIN DELETE FROM hidden_bookmarks WHERE url=OLD.url; END;"
             "CREATE TABLE IF NOT EXISTS extension_pages (id TEXT PRIMARY KEY,popup TEXT,options TEXT);"
             "CREATE TABLE IF NOT EXISTS shortcuts (id TEXT PRIMARY KEY,name TEXT NOT NULL);"
             "CREATE TABLE IF NOT EXISTS hidden_extensions (id TEXT PRIMARY KEY);"
             "CREATE TABLE IF NOT EXISTS microphones (origin TEXT PRIMARY KEY,name TEXT NOT NULL);"
             "CREATE TABLE IF NOT EXISTS downloads (path TEXT PRIMARY KEY,bytes INTEGER,finished INTEGER);"
             "CREATE TABLE IF NOT EXISTS icons (key TEXT PRIMARY KEY,pixels BLOB NOT NULL)");
    }
    ~Database() {
        sqlite3_finalize(statement);
        if (db) sqlite3_close(db);
    }
    bool exec(const char* sql) {
        return db && sqlite3_exec(db,sql,nullptr,nullptr,nullptr) == SQLITE_OK;
    }
    bool prepare(const char* sql) {
        sqlite3_finalize(statement);
        statement = nullptr;
        return db && sqlite3_prepare_v2(db,sql,-1,&statement,nullptr) == SQLITE_OK;
    }
    bool filterUrls() {
        return db && sqlite3_create_function(db,"sensitive_url",1,SQLITE_UTF16 | SQLITE_DETERMINISTIC | SQLITE_DIRECTONLY,
            nullptr,[](sqlite3_context* context,int,sqlite3_value** args) {
                auto raw = static_cast<const wchar_t*>(sqlite3_value_text16(args[0]));
                size_t size = sqlite3_value_bytes16(args[0])/sizeof(wchar_t);
                sqlite3_result_int(context,!raw || isSensitiveUrl({raw,size}));
            },nullptr,nullptr)==SQLITE_OK;
    }
    void bind(int i, const std::wstring& text) {
        sqlite3_bind_text16(statement,i,text.c_str(),-1,SQLITE_TRANSIENT);
    }
    std::wstring string(int col) {
        auto p = static_cast<const wchar_t*>(sqlite3_column_text16(statement,col));
        return p ? p : L"";
    }
    bool assignFolder(const std::wstring& url, const std::wstring& name) {
        if (!prepare(name.empty() ? "DELETE FROM bookmark_folders WHERE url=?1" :
            "INSERT INTO bookmark_folders(url,folder) SELECT url,?2 FROM pages WHERE kind=1 AND url=?1 "
            "AND EXISTS(SELECT 1 FROM folders WHERE name=?2) "
            "ON CONFLICT(url) DO UPDATE SET folder=excluded.folder")) return false;
        bind(1,url);
        if (!name.empty()) bind(2,name);
        return sqlite3_step(statement)==SQLITE_DONE && (name.empty() || sqlite3_changes(db)==1);
    }
};
}

Library::Library(std::filesystem::path file) : path(std::move(file)) {
    Database(path).exec("INSERT OR IGNORE INTO folders(name) SELECT DISTINCT folder FROM bookmark_folders WHERE folder<>''");
}

std::vector<DownloadRecord> Library::recentDownloads() const {
    Database db(path);
    std::vector<DownloadRecord> files;
    if (db.prepare("SELECT path,bytes,finished FROM downloads ORDER BY rowid DESC LIMIT 5"))
        while (sqlite3_step(db.statement)==SQLITE_ROW)
            files.push_back({db.string(0),sqlite3_column_int64(db.statement,1),sqlite3_column_int64(db.statement,2)});
    return files;
}

std::optional<std::wstring> Library::microphone(const std::wstring& origin) const {
    Database db(path);
    if (!db.prepare("SELECT name FROM microphones WHERE origin=?")) return {};
    db.bind(1,origin);
    if (sqlite3_step(db.statement)!=SQLITE_ROW) return {};
    return db.string(0);
}

bool Library::setMicrophone(const std::wstring& origin, const std::optional<std::wstring>& name) const {
    Database db(path);
    if (!db.prepare(name ? "INSERT OR REPLACE INTO microphones VALUES(?,?)" :
                           "DELETE FROM microphones WHERE origin=?")) return false;
    db.bind(1,origin);
    if (name) db.bind(2,*name);
    return sqlite3_step(db.statement)==SQLITE_DONE;
}

void Library::rememberDownload(const DownloadRecord& file) const {
    Database db(path);
    if (!db.exec("BEGIN IMMEDIATE") || !db.prepare("INSERT OR REPLACE INTO downloads VALUES(?,?,?)")) return;
    db.bind(1,file.path.native());
    sqlite3_bind_int64(db.statement,2,file.bytes);
    sqlite3_bind_int64(db.statement,3,file.time);
    if (sqlite3_step(db.statement)==SQLITE_DONE)
        db.exec("DELETE FROM downloads WHERE rowid NOT IN (SELECT rowid FROM downloads ORDER BY rowid DESC LIMIT 5); COMMIT");
}

bool Library::clearDownloads() const {
    return Database(path).exec("DELETE FROM downloads");
}

Added Library::merge(const ImportData& data, bool bookmarks, bool history) const {
    Database connection(path);
    if (!connection.exec("BEGIN IMMEDIATE") || !connection.prepare(
        "INSERT INTO pages(kind,url,title,visited) VALUES(?,?,?,?) "
        "ON CONFLICT(kind,url) DO UPDATE SET visited=excluded.visited,title=excluded.title "
        "WHERE excluded.kind=0 AND excluded.visited>pages.visited")) return {};
    auto stmt = connection.statement;
    Added result;
    auto write = [&](const Page& page, int kind, long long time, int& count) {
        if (!isWebUrl(page.url) || isSensitiveUrl(page.url)) return true;
        sqlite3_reset(stmt);
        sqlite3_bind_int(stmt,1,kind);
        connection.bind(2,page.url);
        connection.bind(3,page.title.substr(0,512));
        sqlite3_bind_int64(stmt,4,time);
        if (sqlite3_step(stmt) != SQLITE_DONE) return false;
        count += sqlite3_changes(connection.db);
        return true;
    };
    if (bookmarks) {
        auto imported = std::time(nullptr);
        for (auto it=data.bookmarks.rbegin(); it!=data.bookmarks.rend(); ++it)
            if (!write(*it,1,imported,result.bookmarks)) return {};
    }
    if (history) for (auto& entry : data.history)
        if (!write(entry.page,0,entry.time,result.history)) return {};
    if (bookmarks && !data.bookmarks.empty()) {
        if (!connection.prepare("INSERT OR IGNORE INTO bookmark_folders(url,folder) VALUES(?,?)")) return {};
        for (auto& page : data.bookmarks) {
            if (page.folder.empty() || !isWebUrl(page.url) || isSensitiveUrl(page.url)) continue;
            sqlite3_reset(connection.statement);
            connection.bind(1,page.url);
            connection.bind(2,page.folder);
            if (sqlite3_step(connection.statement)!=SQLITE_DONE) return {};
        }
    }
    if (!connection.exec("COMMIT")) return {};
    result.ok = true;
    return result;
}

void Library::remember(const Page& page, bool bookmark) const {
    ImportData data;
    if (bookmark) data.bookmarks.push_back({page,{}});
    else data.history.push_back({page,std::time(nullptr)});
    merge(data,bookmark,!bookmark);
}

void Library::separatePins(const std::vector<Page>& pins) const {
    Database connection(path);
    if (!connection.prepare("PRAGMA user_version") || sqlite3_step(connection.statement)!=SQLITE_ROW ||
        sqlite3_column_int(connection.statement,0)!=0) return;
    // Older versions automatically saved every pin and filtered it out of the bar.
    if (!connection.prepare("INSERT OR IGNORE INTO hidden_bookmarks SELECT url FROM pages WHERE kind=1 AND url=?")
        || !connection.exec("BEGIN IMMEDIATE")) return;
    for (auto& pin : pins) {
        if (isSensitiveUrl(pin.url)) continue;
        sqlite3_reset(connection.statement);
        connection.bind(1,pin.url);
        if (sqlite3_step(connection.statement)!=SQLITE_DONE) return;
    }
    connection.exec("PRAGMA user_version=1; COMMIT");
}

std::vector<std::wstring> Library::folders() const {
    Database db(path);
    std::vector<std::wstring> names;
    if (db.prepare("SELECT name FROM folders ORDER BY rowid DESC"))
        while (sqlite3_step(db.statement)==SQLITE_ROW) names.push_back(db.string(0));
    return names;
}

bool Library::saveFolder(const std::wstring& name, const std::wstring& previous) const {
    if (name.empty() || name.size()>512 || name.find_first_not_of(L" \t\r\n")==std::wstring::npos) return false;
    Database connection(path);
    if (!connection.prepare(previous.empty() ? "INSERT INTO folders(name) VALUES(?)" :
                                             "UPDATE folders SET name=? WHERE name=?")) return false;
    connection.bind(1,name);
    if (!previous.empty()) connection.bind(2,previous);
    return sqlite3_step(connection.statement)==SQLITE_DONE && sqlite3_changes(connection.db)==1;
}

bool Library::removeFolder(const std::wstring& name) const {
    Database connection(path);
    if (!connection.prepare("DELETE FROM folders WHERE name=?")) return false;
    connection.bind(1,name);
    return sqlite3_step(connection.statement)==SQLITE_DONE && sqlite3_changes(connection.db)==1;
}

bool Library::moveBookmark(const std::wstring& url, const std::wstring& folder) const {
    return isWebUrl(url) && !isSensitiveUrl(url) && Database(path).assignFolder(url,folder);
}

bool Library::addToBar(const Page& page, const std::wstring& folder) const {
    if (!isWebUrl(page.url) || isSensitiveUrl(page.url)) return false;
    Database connection(path);
    if (!connection.exec("BEGIN IMMEDIATE") || !connection.prepare(
        "INSERT INTO pages(kind,url,title,visited) VALUES(1,?,?,"
        "MAX(?3,COALESCE((SELECT MAX(visited)+1 FROM pages WHERE kind=1),0))) "
        "ON CONFLICT(kind,url) DO UPDATE SET visited=excluded.visited")) return false;
    connection.bind(1,page.url);
    connection.bind(2,page.title.substr(0,512));
    sqlite3_bind_int64(connection.statement,3,std::time(nullptr));
    if (sqlite3_step(connection.statement)!=SQLITE_DONE ||
        !connection.prepare("DELETE FROM hidden_bookmarks WHERE url=?")) return false;
    connection.bind(1,page.url);
    return sqlite3_step(connection.statement)==SQLITE_DONE && connection.assignFolder(page.url,folder) &&
           connection.exec("COMMIT");
}

std::vector<Visit> Library::search(bool bookmarks, const std::wstring& query, int offset, int rows,
                                   bool barOnly, const std::wstring* folder) const {
    std::vector<Visit> result;
    Database connection(path);
    if (!connection.filterUrls() || !connection.prepare(
        "SELECT pages.url,title,visited,folder FROM pages LEFT JOIN bookmark_folders f "
        "ON pages.kind=1 AND f.url=pages.url WHERE kind=?1 AND NOT sensitive_url(pages.url) AND "
        "(?2='' OR instr(lower(pages.url),lower(?2)) OR instr(lower(title),lower(?2)) OR instr(lower(folder),lower(?2))) "
        "AND (?5=0 OR NOT EXISTS(SELECT 1 FROM hidden_bookmarks h WHERE h.url=pages.url)) "
        "AND (?6 IS NULL OR COALESCE(folder,'')=?6) "
        "ORDER BY visited DESC,pages.rowid DESC LIMIT ?3 OFFSET ?4")) return result;
    auto stmt = connection.statement;
    sqlite3_bind_int(stmt,1,bookmarks);
    connection.bind(2,query);
    sqlite3_bind_int(stmt,3,rows);
    sqlite3_bind_int(stmt,4,offset);
    sqlite3_bind_int(stmt,5,barOnly);
    if (folder) connection.bind(6,*folder);
    while (sqlite3_step(stmt)==SQLITE_ROW) {
        Page page{connection.string(0),connection.string(1)};
        if (isWebUrl(page.url)) result.push_back({std::move(page),sqlite3_column_int64(stmt,2),connection.string(3)});
    }
    return result;
}

bool Library::hiddenFromBar(const std::wstring& url) const {
    Database connection(path);
    if (!connection.prepare("SELECT 1 FROM hidden_bookmarks WHERE url=?")) return false;
    connection.bind(1,url);
    return sqlite3_step(connection.statement)==SQLITE_ROW;
}

bool Library::setBarHidden(const std::wstring& url, bool hidden) const {
    if (isSensitiveUrl(url)) return false;
    Database connection(path);
    if (!connection.prepare(hidden ?
        "INSERT OR IGNORE INTO hidden_bookmarks SELECT url FROM pages WHERE kind=1 AND url=?" :
        "DELETE FROM hidden_bookmarks WHERE url=?")) return false;
    connection.bind(1,url);
    return sqlite3_step(connection.statement)==SQLITE_DONE;
}

IconMap Library::icons() const {
    Database connection(path);
    IconMap result;
    if (!connection.filterUrls() || !connection.prepare(
        "SELECT key,pixels FROM icons WHERE NOT sensitive_url(key) ORDER BY rowid DESC LIMIT 128")) return result;
    while (sqlite3_step(connection.statement)==SQLITE_ROW) {
        if (sqlite3_column_bytes(connection.statement,1)!=32*32*4) continue;
        auto raw = sqlite3_column_blob(connection.statement,1);
        if (!raw) continue;
        auto copy = std::make_shared<Gdiplus::Bitmap>(32,32,PixelFormat32bppPARGB);
        Gdiplus::BitmapData bits{};
        Gdiplus::Rect area(0,0,32,32);
        if (copy->LockBits(&area,Gdiplus::ImageLockModeWrite,PixelFormat32bppPARGB,&bits)!=Gdiplus::Ok) continue;
        for (int y=0; y<32; ++y)
            std::memcpy(static_cast<BYTE*>(bits.Scan0)+bits.Stride*y,static_cast<const BYTE*>(raw)+128*y,128);
        copy->UnlockBits(&bits);
        result.emplace(connection.string(0),std::move(copy));
    }
    return result;
}

void Library::saveIcon(const std::wstring& key, const Icon& image) const {
    if (image && isSensitiveUrl(key)) return;
    Database connection(path);
    if (!image) {
        if (!connection.prepare("DELETE FROM icons WHERE key=?")) return;
        connection.bind(1,key);
        sqlite3_step(connection.statement);
        return;
    }
    if (!connection.prepare("INSERT OR REPLACE INTO icons(key,pixels) VALUES(?,?)")) return;
    Gdiplus::BitmapData bits{};
    Gdiplus::Rect area(0,0,32,32);
    if (image->LockBits(&area,Gdiplus::ImageLockModeRead,PixelFormat32bppPARGB,&bits)!=Gdiplus::Ok) return;
    connection.bind(1,key);
    int bound = bits.Stride==128 ?
        sqlite3_bind_blob(connection.statement,2,bits.Scan0,32*32*4,SQLITE_TRANSIENT) : SQLITE_ERROR;
    image->UnlockBits(&bits);
    if (bound!=SQLITE_OK) return;
    if (sqlite3_step(connection.statement)==SQLITE_DONE)
        connection.exec("DELETE FROM icons WHERE rowid IN (SELECT rowid FROM icons ORDER BY rowid DESC LIMIT -1 OFFSET 128)");
}

ExtensionPages Library::panelPages(const std::wstring& id) const {
    Database connection(path);
    if (!connection.prepare("SELECT popup,options FROM extension_pages WHERE id=?")) return {};
    connection.bind(1,id);
    if (sqlite3_step(connection.statement)!=SQLITE_ROW) return {};
    return {connection.string(0),connection.string(1)};
}

void Library::savePanelPages(const std::wstring& id, const ExtensionPages& pages) const {
    Database connection(path);
    if (!connection.prepare("INSERT OR REPLACE INTO extension_pages(id,popup,options) VALUES(?,?,?)")) return;
    connection.bind(1,id);
    connection.bind(2,pages.popup);
    connection.bind(3,pages.options);
    sqlite3_step(connection.statement);
}

std::vector<Shortcut> Library::shortcuts() const {
    Database connection(path);
    std::vector<Shortcut> result;
    if (connection.prepare("SELECT id,name FROM shortcuts ORDER BY rowid"))
        while (sqlite3_step(connection.statement)==SQLITE_ROW)
            result.push_back({connection.string(0),connection.string(1)});
    return result;
}

std::unordered_set<std::wstring> Library::hiddenExtensions() const {
    Database connection(path);
    std::unordered_set<std::wstring> hidden;
    if (connection.prepare("SELECT id FROM hidden_extensions"))
        while (sqlite3_step(connection.statement)==SQLITE_ROW) hidden.insert(connection.string(0));
    return hidden;
}

bool Library::setExtensionHidden(const std::wstring& id, bool hidden) const {
    Database connection(path);
    if (id.empty()) return connection.exec(hidden ?
        "INSERT OR IGNORE INTO hidden_extensions SELECT id FROM shortcuts" :
        "DELETE FROM hidden_extensions WHERE id IN (SELECT id FROM shortcuts)");
    if (!connection.prepare(hidden ? "INSERT OR IGNORE INTO hidden_extensions VALUES(?)" :
                                     "DELETE FROM hidden_extensions WHERE id=?")) return false;
    connection.bind(1,id);
    return sqlite3_step(connection.statement)==SQLITE_DONE;
}

void Library::saveShortcuts(const std::vector<Shortcut>& items) const {
    Database connection(path);
    if (!connection.exec("BEGIN IMMEDIATE; DELETE FROM shortcuts") ||
        !connection.prepare("INSERT INTO shortcuts(id,name) VALUES(?,?)")) return;
    for (auto& item : items) {
        sqlite3_reset(connection.statement);
        connection.bind(1,item.id);
        connection.bind(2,item.name);
        if (sqlite3_step(connection.statement)!=SQLITE_DONE) return;
    }
    connection.exec("COMMIT");
}

bool Library::erase(bool bookmarks, const std::wstring& url) const {
    Database connection(path);
    if (!connection.prepare("DELETE FROM pages WHERE kind=? AND (url=? OR (?='' AND kind=0))")) return false;
    sqlite3_bind_int(connection.statement,1,bookmarks);
    connection.bind(2,url);
    connection.bind(3,url);
    return sqlite3_step(connection.statement)==SQLITE_DONE;
}

}
