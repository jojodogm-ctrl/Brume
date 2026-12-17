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
};

struct ImportData {
    std::vector<Page> bookmarks;
    std::vector<Visit> history;
    std::vector<Page> tabs;
    std::vector<std::wstring> warnings;
};

std::vector<Source> findSources();
ImportData readSource(const Source& source);
std::filesystem::path extensionIcon(const std::filesystem::path& folder);

}
