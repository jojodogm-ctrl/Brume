#include "profile.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shlwapi.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string_view>

namespace brume {
namespace {

using std::wstring;
using std::wstring_view;

constexpr size_t maxUrl = 16384;
constexpr size_t maxTitle = 512;
constexpr size_t maxFile = 8 * 1024 * 1024;
constexpr wchar_t digits[] = L"0123456789";

std::string utf8(wstring_view text) {
    if (text.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), int(text.size()),
                                nullptr, 0, nullptr, nullptr);
    std::string result(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), int(text.size()),
                               result.data(), n, nullptr, nullptr);
    return result;
}

bool control(wchar_t c) {
    return c < 32 || (c >= 127 && c <= 159) || (c >= 0x2028 && c <= 0x202e)
        || (c >= 0x2066 && c <= 0x2069);
}

bool startsWith(wstring_view text, wstring_view prefix) {
    return text.size() >= prefix.size() &&
        CompareStringOrdinal(text.data(), int(prefix.size()), prefix.data(), int(prefix.size()), TRUE) == CSTR_EQUAL;
}

struct Host {
    wstring name;
    bool local = false;
};

Host authority(wstring_view input) {
    if (input.empty() || input.size() > 1024 || input.find_first_of(L"@%\\ ") != wstring_view::npos)
        return {};

    Host host;
    if (input.front() == L'[') {
        size_t end = input.find(L']');
        if (end == wstring_view::npos) return {};
        IN6_ADDR addr{};
        if (InetPtonW(AF_INET6, wstring(input.substr(1, end - 1)).c_str(), &addr) != 1) return {};
        host.name = input.substr(0, end + 1);
        input.remove_prefix(end + 1);
        host.local = IN6_IS_ADDR_LOOPBACK(&addr) || IN6_IS_ADDR_LINKLOCAL(&addr)
            || (addr.s6_addr[0] & 0xfe) == 0xfc;
    } else {
        auto name = input.substr(0, input.find(L':'));
        if (name.empty()) return {};
        wchar_t ascii[255];
        int n = IdnToAscii(IDN_USE_STD3_ASCII_RULES, name.data(), int(name.size()), ascii, 255);
        if (!n || n > 254) return {};
        host.name.assign(ascii, n);
        for (auto& c : host.name)
            if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        input.remove_prefix(name.size());

        auto last = wstring_view(host.name);
        if (last.ends_with(L'.')) last.remove_suffix(1);
        if (last.empty() || last.size() > 253) return {};
        last.remove_prefix(last.rfind(L'.') + 1);
        host.local = host.name == L"localhost" || host.name.ends_with(L".localhost");
        if (last.find_first_not_of(digits) == wstring_view::npos ||
            (last.starts_with(L"0x") && last.find_first_not_of(L"0123456789abcdef", 2) == wstring_view::npos)) {
            IN_ADDR addr{};
            if (InetPtonW(AF_INET, host.name.c_str(), &addr) != 1) return {};
            auto [a, b, c, d] = addr.S_un.S_un_b;
            host.local = a == 127 || a == 10 || (a == 172 && b >= 16 && b <= 31)
                || (a == 192 && b == 168) || (a == 169 && b == 254);
        }
    }
    if (!input.empty()) {
        if (input.front() != L':' || input.size() < 2 || input.size() > 6 ||
            input.find_first_not_of(digits, 1) != wstring_view::npos) return {};
        int port = 0;
        for (wchar_t c : input.substr(1)) port = port * 10 + c - L'0';
        if (port < 1 || port > 65535) return {};
        host.name += input;
    }
    return host;
}

size_t protocol(wstring_view url) {
    if (startsWith(url, L"https://")) return 8;
    if (startsWith(url, L"http://")) return 7;
    return 0;
}

constexpr const wchar_t* engines[] = {
    L"https://duckduckgo.com/?q=", L"https://www.google.com/search?q=",
    L"https://www.bing.com/search?q=", L"https://www.qwant.com/?q=",
    L"https://www.ecosia.org/search?q=", L"https://www.startpage.com/sp/search?query=",
    L"https://search.brave.com/search?q=", L"https://search.yahoo.com/search?p="
};

wstring search(wstring_view text, int provider) {
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    wstring result = engines[provider>=0 && provider<int(std::size(engines)) ? provider : 0];
    auto bytes = utf8(text);
    if (bytes.empty()) return {};
    for (unsigned char c : bytes) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
            || c == '-' || c == '.' || c == '_' || c == '~') {
            result += wchar_t(c);
        } else {
            result += L'%';
            result += hex[c >> 4];
            result += hex[c & 15];
        }
        if (result.size() > maxUrl) return {};
    }
    return result;
}

bool searchPrefix(wstring_view text) {
    for (auto prefix : {L"site:", L"intitle:", L"inurl:", L"intext:", L"filetype:", L"ext:",
                        L"define:", L"before:", L"after:", L"related:", L"c++:", L"std::"})
        if (startsWith(text, prefix)) return true;
    return false;
}

std::string fieldName(wstring_view name) {
    auto hex = [](wchar_t c) {
        if (c>=L'0' && c<=L'9') return c-L'0';
        if (c>=L'a' && c<=L'f') return c-L'a'+10;
        if (c>=L'A' && c<=L'F') return c-L'A'+10;
        return -1;
    };
    std::string result;
    for (size_t i=0; i<name.size(); ++i) {
        auto c = name[i];
        if (c==L'%') {
            if (i+2>=name.size()) return {};
            int a = hex(name[i+1]), b = hex(name[i+2]);
            if (a<0 || b<0) return {};
            c = wchar_t(16*a+b);
            i += 2;
        }
        if (c==L'_' || c==L'-') continue;
        if (c>=L'A' && c<=L'Z') c += L'a'-L'A';
        if (result.size()>=32 || c<L'!' || c>L'~') return {};
        result += char(c);
    }
    return result;
}

bool sensitiveFields(wstring_view fields, bool callback) {
    constexpr std::string_view secrets[] = {
        "token","accesstoken","idtoken","refreshtoken","authtoken","sessiontoken","resettoken",
        "passwordresettoken","recoverytoken","verificationtoken","tokenhash","oauthtoken","apitoken",
        "authorizationcode","authcode","oobcode","codeverifier","clientsecret","oauthverifier",
        "password","passwd","apikey","sessionid","jwt","samlresponse","samlrequest","assertion",
        "signature","sig","xamzsignature","xamzsecuritytoken","xgoogsignature"
    };
    bool code = false, oauth = false;
    while (!fields.empty()) {
        auto field = fields.substr(0,fields.find_first_of(L"&;"));
        fields.remove_prefix(std::min(fields.size(),field.size()+1));
        auto split = field.find(L'=');
        if (split==field.npos || split+1==field.size()) continue;
        auto key = fieldName(field.substr(0,split));
        if (std::find(std::begin(secrets),std::end(secrets),key)!=std::end(secrets)) return true;
        if (key=="code") code = true;
        if (key=="state" || key=="scope" || key=="sessionstate" || key=="redirecturi" || key=="iss") oauth = true;
        if (callback && (key=="key" || key=="ticket" || key=="otp" || key=="state")) return true;
    }
    return code && (callback || oauth);
}

bool replaceFile(const std::filesystem::path& file, const std::string& data) {
    auto temp = file.wstring() + L"." + std::to_wstring(GetCurrentProcessId())
        + L"." + std::to_wstring(GetTickCount64()) + L".tmp";
    HANDLE out = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(out, data.data(), DWORD(data.size()), &written, nullptr)
        && written == data.size() && FlushFileBuffers(out);
    if (!CloseHandle(out)) ok = false;
    if (ok && MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

}

wstring hostName(const wstring& url) {
    size_t prefix = protocol(url);
    if (!prefix || url.size() > maxUrl || url.find_first_of(L" \\<>\"") != wstring::npos
        || std::any_of(url.begin(), url.end(), control)
        || !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, url.data(), int(url.size()), nullptr, 0, nullptr, nullptr))
        return {};
    auto rest = wstring_view(url).substr(prefix);
    return authority(rest.substr(0, rest.find_first_of(L"/?#"))).name;
}

bool isWebUrl(const wstring& url) {
    return !hostName(url).empty();
}

bool isAppLink(wstring_view url) {
    auto colon = url.find(L':');
    if (colon<2 || colon>255 || url.size()>maxUrl || url.find_first_of(L" \\<>\"")!=url.npos ||
        std::any_of(url.begin(),url.end(),control)) return false;
    auto scheme = url.substr(0,colon);
    if (!iswalpha(scheme.front()) ||
        scheme.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+.-")!=scheme.npos)
        return false;
    for (auto prefix : {L"http:",L"https:",L"ftp:",L"file:",L"filesystem:",L"blob:",L"data:",L"about:",
                        L"javascript:",L"vbscript:",L"view-source:",L"chrome:",L"chrome-extension:",L"edge:",
                        L"devtools:",L"shell:",L"search:",L"search-ms:",L"ms-settings:",L"ms-appinstaller:",
                        L"ms-msdt:",L"ms-officecmd:",L"microsoft-edge:"})
        if (startsWith(url,prefix)) return false;
    return RegGetValueW(HKEY_CLASSES_ROOT,wstring(scheme).c_str(),L"URL Protocol",RRF_RT_REG_SZ,
                        nullptr,nullptr,nullptr)==ERROR_SUCCESS;
}

bool isSensitiveUrl(wstring_view url) {
    auto prefix = protocol(url);
    if (!prefix) return false;
    auto hash = url.find(L'#');
    auto page = url.substr(0,hash);
    auto query = page.find(L'?');
    auto path = page.substr(0,query);
    auto start = path.find(L'/',prefix);
    bool callback = false;
    auto route = [&](wstring_view path) {
        bool password = false;
        while (!path.empty()) {
            auto segment = path.substr(0,path.find(L'/'));
            path.remove_prefix(std::min(path.size(),segment.size()+1));
            auto name = fieldName(segment);
            bool recovery = name=="passwordreset" || name=="resetpassword" || name=="magiclink" ||
                            name=="verifyemail" || (password && name=="reset");
            if (recovery && !path.empty()) return true;
            if (recovery || name=="auth" || name=="login" || name=="signin" || name=="signinoidc" ||
                name=="oauth" || name=="oauth2" || name=="oauth2callback" || name=="callback" ||
                name=="sso" || name=="reset" || name=="recovery") callback = true;
            password = name=="password" || name=="passwords";
        }
        return false;
    };
    if (start!=path.npos && route(path.substr(start+1))) return true;
    if (query!=page.npos && sensitiveFields(page.substr(query+1),callback)) return true;
    if (hash==url.npos) return false;
    auto fragment = url.substr(hash+1);
    auto params = fragment.find(L'?');
    if (params==fragment.npos || params<fragment.find(L'=')) {
        if (route(fragment.substr(0,params))) return true;
        if (params!=fragment.npos) fragment.remove_prefix(params+1);
    }
    return sensitiveFields(fragment,callback);
}

wstring searchTerms(const wstring& url) {
    for (wstring_view engine : engines) {
        auto start = engine.find(L'?')+1;
        if (!startsWith(url,engine.substr(0,start))) continue;
        auto key = engine.substr(start);
        auto query = wstring_view(url).substr(start);
        query = query.substr(0,query.find(L'#'));
        while (!query.empty()) {
            auto end = query.find(L'&');
            auto part = query.substr(0,end);
            if (part.starts_with(key)) {
                wstring encoded(part.substr(key.size()));
                if (encoded.empty() || encoded.size()>2048) return {};
                std::replace(encoded.begin(),encoded.end(),L'+',L' ');
                DWORD size = DWORD(encoded.size()+1);
                wstring result(size,L'\0');
                if (FAILED(UrlUnescapeW(encoded.data(),result.data(),&size,URL_UNESCAPE_AS_UTF8))) return {};
                result.resize(size);
                if (std::any_of(result.begin(),result.end(),control)) return {};
                return result;
            }
            if (end==query.npos) break;
            query.remove_prefix(end+1);
        }
    }
    return {};
}

wstring address(const wstring& input, int provider) {
    if (input.size() > maxUrl) return {};
    size_t begin = input.find_first_not_of(L" \t\r\n");
    if (begin == wstring::npos) return {};
    auto text = wstring_view(input).substr(begin, input.find_last_not_of(L" \t\r\n") - begin + 1);
    if (std::any_of(text.begin(), text.end(), control)) return {};

    size_t prefix = protocol(text);
    bool relative = text.starts_with(L"//");
    auto rest = text.substr(relative ? 2 : prefix);
    auto host = rest.substr(0, rest.find_first_of(L"/?#"));
    if (host != L"[::]" && std::none_of(text.begin(), text.end(), IsCharAlphaNumericW))
        return search(text,provider);
    if (!prefix && !relative && !host.starts_with(L'[')) {
        if (searchPrefix(text)) return search(text,provider);
        if (host.find(L':') != host.rfind(L':')) {
            IN6_ADDR addr{};
            if (InetPtonW(AF_INET6, wstring(host).c_str(), &addr) == 1)
                return address(L"[" + wstring(host) + L"]" + wstring(rest.substr(host.size())));
        }
        auto name = host.substr(0, host.find(L':'));
        bool domain = name.find(L'.') != wstring_view::npos || (name.size() == 9 && startsWith(name, L"localhost"));
        if (host.size() != name.size() && name.find(L' ') == wstring_view::npos && !domain) return {};
        if (!domain || host.find(L' ') != wstring_view::npos) return search(text,provider);
    }
    auto normalized = authority(host);
    if (normalized.name.empty()) return {};
    wstring result = (prefix == 7 || (!prefix && normalized.local)) ? L"http://" : L"https://";
    result += normalized.name;
    for (wchar_t c : rest.substr(host.size())) {
        if (c == L' ') result += L"%20";
        else result += c;
    }
    return isWebUrl(result) ? result : wstring{};
}

bool savePreferences(const std::filesystem::path& file,const pref::Preferences& prefs) {
    if (isSensitiveUrl(prefs.homepage)) return false;
    std::string data = "BrumePrefs/1";
    for (int v : prefs.value) data += " "+std::to_string(v);
    auto writeText = [&](const std::wstring& line) {
        if (line.size()>32767 || std::any_of(line.begin(),line.end(),control)) return false;
        auto encoded = utf8(line);
        if (encoded.empty() && !line.empty()) return false;
        data += "\n"+encoded;
        return true;
    };
    if (!writeText(prefs.homepage) || !writeText(prefs.destination)) return false;
    data += "\n"+std::to_string(prefs.sidebarWidth)+" "+std::to_string(prefs.playerHeight)+" "+std::to_string(prefs.mediaVolume);
    if (!writeText(prefs.wallpaper)) return false;
    if (prefs.translateTo!=L"fr" || !prefs.autoTranslate.empty() || !prefs.skipTranslation.empty()) {
        if (!writeText(prefs.translateTo)) return false;
        for (auto& lang : prefs.autoTranslate) if (!writeText(L"+"+lang)) return false;
        for (auto& host : prefs.skipTranslation) if (!writeText(L"-"+host)) return false;
        if (data.size()>=256*1024) return false;
    }
    return replaceFile(file,data+"\n");
}

pref::Preferences loadPreferences(const std::filesystem::path& file) {
    std::ifstream input(file,std::ios::binary | std::ios::ate);
    if (!input || input.tellg()>std::streamoff(256*1024)) return {};
    input.seekg(0);
    std::string line,version;
    if (!std::getline(input,line)) return {};
    std::istringstream row(line);
    if (!(row>>version) || version!="BrumePrefs/1") return {};
    pref::Preferences result;
    for (auto& v : result.value) {
        if (row.eof()) break;
        if (!(row>>v)) return {};
    }
    for (auto& item : pref::items) {
        int v = result[item.key];
        if (v<0 || item.button() || (item.toggle() ? v>1 : pref::choice(item.choices,v).empty()))
            result[item.key]=item.initial;
    }
    auto readText = [&](std::wstring& text) {
        if (!std::getline(input,line)) return false;
        if (line.empty()) return true;
        int n = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,line.data(),int(line.size()),nullptr,0);
        if (!n || n>32767) return false;
        text.resize(n);
        MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,line.data(),int(line.size()),text.data(),n);
        return std::none_of(text.begin(),text.end(),control);
    };
    if (!readText(result.homepage) || !readText(result.destination)) return {};
    if (!isWebUrl(result.homepage) || isSensitiveUrl(result.homepage)) result.homepage.clear();
    if (!std::filesystem::path(result.destination).is_absolute()) result.destination.clear();
    int width, height;
    if (input>>width>>height) {
        if (width>=184 && width<=440) result.sidebarWidth = width;
        if (height>=54 && height<=420) result.playerHeight = height;
        int volume;
        if (input>>volume && volume>=0 && volume<=100) result.mediaVolume = volume;
        std::getline(input,line);
        if (!readText(result.wallpaper) || !std::filesystem::path(result.wallpaper).is_absolute())
            result.wallpaper.clear();
        std::wstring rule;
        if (readText(rule) && rule.size()==2) {
            result.translateTo = rule;
            while (readText(rule)) {
                if (rule.starts_with(L"+") && rule.size()==3) result.autoTranslate.insert(rule.substr(1));
                if (rule.starts_with(L"-") && rule.size()>1) result.skipTranslation.insert(rule.substr(1));
            }
        }
    }
    return result;
}

bool saveSession(const std::filesystem::path& file, const Session& session) {
    if (session.pins.size() > maxPages || session.tabs.size() > maxPages) return false;
    bool linked = std::any_of(session.tabPins.begin(),session.tabPins.end(),[](int pin) { return pin>=0; });
    bool tree = std::any_of(session.branches.begin(),session.branches.end(),[](auto b){ return b.depth!=0; });
    std::string data = (tree ? "Brume/6 " : linked ? "Brume/5 " : "Brume/4 ") + std::to_string(session.active) + " " + std::to_string(session.compact)
        + " " + std::to_string(int(session.backdrop)) + " " + std::to_string(session.limit)
        + " " + std::to_string(session.landscape)
        + " " + std::to_string(session.bookmarkBar) + " " + std::to_string(session.density)
        + " " + std::to_string(session.eco) + " " + std::to_string(session.showMemory)
        + " " + std::to_string(session.pins.size()) + " " + std::to_string(session.tabs.size()) + "\n";
    for (auto pages : {&session.pins, &session.tabs}) {
        for (auto& page : *pages) {
            if (page.url.empty() ? pages == &session.pins : !isWebUrl(page.url) || isSensitiveUrl(page.url)) return false;
            auto title = page.title.substr(0, maxTitle);
            if (!title.empty() && IS_HIGH_SURROGATE(title.back())) title.pop_back();
            std::replace_if(title.begin(), title.end(), control, L' ');
            auto line = utf8(page.url + L"\t" + title + L"\n");
            if (line.empty() || data.size() + line.size() > maxFile) return false;
            data += line;
        }
    }
    if (linked || tree) {
        if (!session.tabPins.empty() && session.tabPins.size()!=session.tabs.size()) return false;
        std::vector<bool> used(session.pins.size());
        for (size_t i=0; i<session.tabs.size(); ++i) {
            int pin = session.tabPins.empty() ? -1 : session.tabPins[i];
            if (pin<-1 || pin>=int(used.size())) return false;
            if (pin>=0) {
                if (used[pin] || session.tabs[i].url.empty()) return false;
                used[pin] = true;
            }
            data += std::to_string(pin) + (i+1==session.tabs.size() ? "\n" : " ");
        }
        if (data.size()>maxFile) return false;
    }
    if (tree) {
        if (session.branches.size()!=session.tabs.size()) return false;
        int limit = 0;
        for (auto [depth,folded] : session.branches) {
            if (depth<0 || depth>limit) return false;
            data += std::to_string(depth)+" "+std::to_string(folded)+"\n";
            limit = depth+1;
        }
        if (data.size()>maxFile) return false;
    }
    return replaceFile(file, data);
}

static void restoreLinks(Session& session) {
    auto clean = [](Page& page) {
        if (!isSensitiveUrl(page.url)) return;
        page.url = page.url.substr(0,page.url.find_first_of(L"/?#",protocol(page.url)))+L"/";
        page.title = hostName(page.url);
    };
    for (auto& page : session.tabs) clean(page);
    if (std::none_of(session.pins.begin(),session.pins.end(),[](auto& p){return isSensitiveUrl(p.url);})) return;
    std::vector<Page> pins;
    std::vector<int> indices;
    for (auto& pin : session.pins) {
        clean(pin);
        auto it = std::find_if(pins.begin(),pins.end(),[&](auto& p){return p.url==pin.url;});
        indices.push_back(int(it-pins.begin()));
        if (it==pins.end()) pins.push_back(std::move(pin));
    }
    session.pins = std::move(pins);
    std::vector<bool> linked(session.pins.size());
    for (auto& pin : session.tabPins) {
        if (pin<0) continue;
        pin = indices[pin];
        if (linked[pin]) pin = -1;
        else linked[pin] = true;
    }
}

Session loadSession(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in || in.tellg() <= 0 || in.tellg() > std::streamoff(maxFile)) return {};
    in.seekg(0);
    Session result;
    std::string line, version;
    size_t pins, tabs;
    int style;
    if (!std::getline(in, line) || in.eof() || line.size() > 100) return {};
    std::istringstream header(line);
    if (!(header >> version >> result.active >> result.compact >> style >> result.limit >> result.landscape)
        || style < 0 || style > 2) return {};
    result.backdrop = Backdrop(style);
    if (version == "Brume/1") {
        result.landscape = false;
        if (result.backdrop == Backdrop::clear) result.backdrop = Backdrop::frosted;
    } else {
        if (version != "Brume/2" && version != "Brume/3" && version != "Brume/4" && version != "Brume/5" && version != "Brume/6") return {};
        if (!(header >> result.bookmarkBar >> result.density)
            || result.density < 0 || result.density > 3) return {};
        if (version != "Brume/2" && !(header >> result.eco)) return {};
        if (version != "Brume/2" && version != "Brume/3" && !(header >> result.showMemory)) return {};
    }
    if (!(header >> pins >> tabs) || pins > maxPages || tabs > maxPages || !header.eof()) return {};

    for (size_t i = 0; i < pins + tabs; ++i) {
        if (!std::getline(in, line) || in.eof() || line.size() > 3 * (maxUrl + maxTitle + 1)) return {};
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), int(line.size()), nullptr, 0);
        if (!n || n > int(maxUrl + maxTitle + 1)) return {};
        wstring fields(n, L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), int(line.size()), fields.data(), n);
        auto split = fields.find(L'\t');
        if (split == wstring::npos || fields.size() - split - 1 > maxTitle) return {};
        Page page{fields.substr(0, split), fields.substr(split + 1)};
        if ((page.url.empty() ? i < pins : !isWebUrl(page.url)) ||
            std::any_of(page.title.begin(), page.title.end(), control)) return {};
        (i < pins ? result.pins : result.tabs).push_back(std::move(page));
    }
    if (version=="Brume/5" || version=="Brume/6") {
        if (!std::getline(in,line) || in.eof() || line.size()>4*tabs) return {};
        std::istringstream links(line);
        std::vector<bool> used(pins);
        for (auto& page : result.tabs) {
            int pin;
            if (!(links>>pin) || pin<-1 || pin>=int(pins)) return {};
            if (pin>=0) {
                if (used[pin] || page.url.empty()) return {};
                used[pin] = true;
            }
            result.tabPins.push_back(pin);
        }
        if (!links.eof()) return {};
    }
    if (version=="Brume/6") {
        int limit = 0;
        for (size_t i=0; i<tabs; ++i) {
            if (!std::getline(in,line) || in.eof() || line.size()>5) return {};
            std::istringstream row(line);
            TabBranch branch;
            if (!(row>>branch.depth>>branch.folded) || !row.eof() || branch.depth<0 || branch.depth>limit) return {};
            limit = branch.depth+1;
            result.branches.push_back(branch);
        }
    }
    if (!in.eof() && in.peek() != EOF) return {};
    result.active = std::clamp(result.active, 0, std::max(0, int(tabs) - 1));
    result.limit = std::clamp(result.limit, 1, 32);
    restoreLinks(result);
    return result;
}

}
