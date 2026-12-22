#include "defaults.h"
#include "window.h"
#include <shlobj.h>
#include <shlwapi.h>

namespace brume {
namespace {
constexpr auto clients = L"Software\\Clients\\StartMenuInternet\\Brume";
constexpr auto types = L"Software\\Classes\\Brume.HTML";
constexpr auto pdfType = L"Software\\Classes\\Brume.PDF";
constexpr auto pdfChoices = L"Software\\Classes\\.pdf\\OpenWithProgids";
constexpr auto applications = L"Software\\RegisteredApplications";
constexpr auto command = L"\\shell\\open\\command";

bool write(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER,key.c_str(),name,REG_SZ,value.c_str(),
                           DWORD((value.size()+1)*sizeof(wchar_t)))==ERROR_SUCCESS;
}
}

bool registerBrowser(bool remove) {
    wchar_t file[32768];
    auto n = GetModuleFileNameW(nullptr,file,std::size(file));
    if (!n || n>=std::size(file)) return false;
    std::wstring program = L"\""+std::wstring(file,n)+L"\"";
    auto open = program+L" \"%1\"";
    std::wstring client = clients, type = types, pdf = pdfType;
    auto capabilities = client+L"\\Capabilities";
    if (remove) {
        wchar_t value[32768];
        DWORD bytes = sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER,(type+command).c_str(),nullptr,RRF_RT_REG_SZ,
                         nullptr,value,&bytes)!=ERROR_SUCCESS || open!=value) return true;
        RegDeleteKeyValueW(HKEY_CURRENT_USER,applications,L"Brume");
        RegDeleteTreeW(HKEY_CURRENT_USER,clients);
        RegDeleteTreeW(HKEY_CURRENT_USER,types);
        RegDeleteKeyValueW(HKEY_CURRENT_USER,pdfChoices,L"Brume.PDF");
        RegDeleteTreeW(HKEY_CURRENT_USER,pdfType);
    } else {
        auto icon = program+L",0";
        if (!write(type,nullptr,L"Brume HTML") ||
            !write(type,L"URL Protocol",L"") ||
            !write(type+L"\\DefaultIcon",nullptr,icon) ||
            !write(type+command,nullptr,open) ||
            !write(pdf,nullptr,L"Document PDF Brume") ||
            !write(pdf+L"\\DefaultIcon",nullptr,program+L",-2") ||
            !write(pdf+command,nullptr,open) ||
            !write(pdfChoices,L"Brume.PDF",L"") ||
            !write(client,nullptr,L"Brume") ||
            !write(client+L"\\DefaultIcon",nullptr,icon) ||
            !write(client+command,nullptr,program) ||
            !write(capabilities,L"ApplicationName",L"Brume") ||
            !write(capabilities,L"ApplicationDescription",L"Navigateur web Brume") ||
            !write(capabilities,L"ApplicationIcon",icon) ||
            !write(capabilities+L"\\Startmenu",L"StartMenuInternet",L"Brume") ||
            !write(capabilities+L"\\URLAssociations",L"http",L"Brume.HTML") ||
            !write(capabilities+L"\\URLAssociations",L"https",L"Brume.HTML") ||
            !write(capabilities+L"\\FileAssociations",L".htm",L"Brume.HTML") ||
            !write(capabilities+L"\\FileAssociations",L".html",L"Brume.HTML") ||
            !write(capabilities+L"\\FileAssociations",L".pdf",L"Brume.PDF") ||
            !write(applications,L"Brume",capabilities)) return false;
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED,SHCNF_IDLIST,nullptr,nullptr);
    return true;
}

bool openBrowserSettings(HWND owner) {
    if (!registerBrowser()) return false;
    for (auto uri : {L"ms-settings:defaultapps?registeredAppUser=Brume",L"ms-settings:defaultapps"})
        if (INT_PTR(ShellExecuteW(owner,L"open",uri,nullptr,nullptr,SW_SHOWNORMAL))>32) return true;
    return false;
}

std::wstring launchTarget(const std::wstring& argument) {
    if (argument.find(L'\0')!=argument.npos) return {};
    if (isWebUrl(argument)) return argument;
    if (argument.size()<4 || !iswalpha(argument[0]) || argument[1]!=L':' || argument[2]!=L'\\' ||
        argument.find(L':',2)!=argument.npos) return {};
    std::filesystem::path file(argument);
    auto extension = file.extension().wstring();
    if (_wcsicmp(extension.c_str(),L".html") && _wcsicmp(extension.c_str(),L".htm") &&
        _wcsicmp(extension.c_str(),L".pdf")) return {};
    std::error_code error;
    if (!std::filesystem::is_regular_file(file,error)) return {};
    wchar_t url[16384];
    DWORD length = std::size(url);
    if (UrlCreateFromPathW(argument.c_str(),url,&length,0)!=S_OK) return {};
    return url;
}

bool forwardLaunch(const std::wstring& target) {
    for (int attempt=0;attempt<80;++attempt) {
        HWND previous = nullptr;
        while ((previous = FindWindowEx(nullptr,previous,windowClass,nullptr))) {
            if (!GetPropW(previous,L"Brume.Ready")) continue;
            if (IsIconic(previous)) ShowWindowAsync(previous,SW_RESTORE);
            SetForegroundWindow(previous);
            if (target.empty()) return true;
            COPYDATASTRUCT data{openLinkMessage,DWORD(target.size()*sizeof(wchar_t)),const_cast<wchar_t*>(target.data())};
            DWORD_PTR result = 0;
            return SendMessageTimeoutW(previous,WM_COPYDATA,0,LPARAM(&data),SMTO_ABORTIFHUNG,5000,&result) && result;
        }
        Sleep(25);
    }
    return false;
}
}
