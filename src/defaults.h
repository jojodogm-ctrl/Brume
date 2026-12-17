#pragma once

#include <windows.h>
#include <string>

namespace brume {

inline constexpr ULONG_PTR openLinkMessage = 0x4252554d;

bool registerBrowser(bool remove = false);
bool openBrowserSettings(HWND owner);
std::wstring launchTarget(const std::wstring& argument);
bool forwardLaunch(const std::wstring& target);

}
