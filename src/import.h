#pragma once

#include "profile.h"

namespace brume {

enum class SourceKind { autoDetect, chromium, firefox, arc, html };

struct Source {
    std::wstring name;
    std::filesystem::path path;
    SourceKind kind = SourceKind::autoDetect;
};

struct ExtensionPages {
    std::wstring popup, options;
};

ExtensionPages extensionPages(const std::filesystem::path& folder);

struct Visit {
    Page page;
    long long time = 0;
    std::wstring folder = {};
};

struct Bookmark : Page {
    std::wstring folder = {};
};

struct ImportData {
    std::vector<Bookmark> bookmarks;
    std::vector<Visit> history;
    std::vector<Page> tabs;
    std::vector<std::wstring> warnings;
};

std::vector<Source> findSources();
std::vector<Source> findProfiles(const std::filesystem::path& folder);
ImportData readSource(const Source& source);
std::filesystem::path extensionIcon(const std::filesystem::path& folder);

}
