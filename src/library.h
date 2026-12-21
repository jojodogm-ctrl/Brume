#pragma once
#include "import.h"
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace Gdiplus { class Bitmap; }

namespace brume {

using Icon = std::shared_ptr<Gdiplus::Bitmap>;
using IconMap = std::unordered_map<std::wstring,Icon>;

struct Shortcut {
    std::wstring id, name;
    bool operator==(const Shortcut&) const = default;
};

struct Added {
    int bookmarks = 0, history = 0;
    bool ok = false;
};

struct DownloadRecord {
    std::filesystem::path path;
    long long bytes = 0, time = 0;
};

class Library {
    std::filesystem::path path;
public:
    explicit Library(std::filesystem::path file);
    Added merge(const ImportData& data, bool bookmarks, bool history) const;
    void remember(const Page& page, bool bookmark) const;
    void separatePins(const std::vector<Page>& pins) const;
    std::vector<std::wstring> folders() const;
    bool saveFolder(const std::wstring& name, const std::wstring& previous = {}) const;
    bool removeFolder(const std::wstring& name) const;
    bool moveBookmark(const std::wstring& url, const std::wstring& folder) const;
    bool addToBar(const Page& page, const std::wstring& folder = {}) const;
    std::vector<Visit> search(bool bookmarks, const std::wstring& query, int offset, int rows,
                              bool barOnly = false, const std::wstring* folder = nullptr) const;
    bool hiddenFromBar(const std::wstring& url) const;
    bool setBarHidden(const std::wstring& url, bool hidden) const;
    std::optional<std::wstring> microphone(const std::wstring& origin) const;
    bool setMicrophone(const std::wstring& origin, const std::optional<std::wstring>& name) const;
    bool erase(bool bookmarks, const std::wstring& url) const;
    IconMap icons() const;
    void saveIcon(const std::wstring& key, const Icon& image) const;
    ExtensionPages panelPages(const std::wstring& id) const;
    void savePanelPages(const std::wstring& id, const ExtensionPages& pages) const;
    std::vector<Shortcut> shortcuts() const;
    void saveShortcuts(const std::vector<Shortcut>& items) const;
    std::unordered_set<std::wstring> hiddenExtensions() const;
    bool setExtensionHidden(const std::wstring& id, bool hidden) const;
    std::vector<DownloadRecord> recentDownloads() const;
    void rememberDownload(const DownloadRecord& file) const;
    bool clearDownloads() const;
};

}
