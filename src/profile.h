#pragma once
#include "settings.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace brume {

inline constexpr int maxPages = 512;

struct Page {
    std::wstring url, title;
    bool operator==(const Page&) const = default;
};

enum class Backdrop { solid, frosted, clear };

struct TabBranch {
    int depth = 0;
    bool folded = false;
    bool operator==(const TabBranch&) const = default;
};

struct Session {
    std::vector<Page> pins, tabs;
    std::vector<int> tabPins;
    std::vector<TabBranch> branches;
    int active = 0;
    bool compact = false;
    Backdrop backdrop = Backdrop::frosted;
    bool landscape = false;
    bool bookmarkBar = true, eco = true, showMemory = false;
    int density = 1;
    int limit = 1;
};

bool saveSession(const std::filesystem::path& file, const Session& session);
Session loadSession(const std::filesystem::path& file);

bool savePreferences(const std::filesystem::path& file, const pref::Preferences& prefs);
pref::Preferences loadPreferences(const std::filesystem::path& file);
std::wstring address(const std::wstring& input, int provider = 0);
std::wstring searchTerms(const std::wstring& url);
bool isWebUrl(const std::wstring& url);
bool isAppLink(std::wstring_view url);
bool isSensitiveUrl(std::wstring_view url);
std::wstring hostName(const std::wstring& url);

}
