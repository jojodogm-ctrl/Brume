#include "update.h"
#include "brume-version.h"
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <yyjson.h>
#include <array>
#include <charconv>
#include <fstream>
#include <memory>
#include <thread>

namespace brume::updates {
namespace {
using Version = std::array<unsigned,3>;
using Internet = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
using File = std::unique_ptr<void, decltype(&CloseHandle)>;
constexpr auto assetName = "Brume-Setup-x64.exe";
constexpr auto downloadPath = "/jojodogm-ctrl/Brume/releases/download/v";

std::optional<Version> version(std::string_view text) {
    Version result{};
    for (auto& number : result) {
        auto [end,error] = std::from_chars(text.data(),text.data()+text.size(),number);
        if (error!=std::errc{} || number>65535 || (end-text.data()>1 && text.front()=='0')) return {};
        text.remove_prefix(end-text.data());
        if (&number==&result.back()) {
            if (!text.empty()) return {};
        } else {
            if (!text.starts_with('.')) return {};
            text.remove_prefix(1);
        }
    }
    return result;
}

std::string_view field(yyjson_val* object, const char* name) {
    auto value = yyjson_obj_get(object,name);
    if (!yyjson_is_str(value)) return {};
    return {yyjson_get_str(value),yyjson_get_len(value)};
}

template<typename Write>
bool fetch(HINTERNET session, std::wstring host, std::wstring path, uint64_t limit, Write write) {
    for (int attempt=0;attempt<2;++attempt) {
        Internet connection(WinHttpConnect(session,host.c_str(),INTERNET_DEFAULT_HTTPS_PORT,0),WinHttpCloseHandle);
        if (!connection) return false;
        Internet request(WinHttpOpenRequest(connection.get(),L"GET",path.c_str(),nullptr,nullptr,nullptr,
                                           WINHTTP_FLAG_SECURE),WinHttpCloseHandle);
        DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!request || !WinHttpSetOption(request.get(),WINHTTP_OPTION_REDIRECT_POLICY,&redirects,sizeof(redirects)) ||
            !WinHttpSendRequest(request.get(),nullptr,0,nullptr,0,0,0) || !WinHttpReceiveResponse(request.get(),nullptr))
            return false;
        DWORD status = 0, bytes = sizeof(status);
        if (!WinHttpQueryHeaders(request.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                                 nullptr,&status,&bytes,nullptr)) return false;
        if (status==302 && host==L"github.com") {
            wchar_t url[8192]{};
            bytes = sizeof(url);
            if (!WinHttpQueryHeaders(request.get(),WINHTTP_QUERY_LOCATION,nullptr,url,&bytes,nullptr)) return false;
            std::wstring_view location(url,bytes/sizeof(wchar_t));
            if (!location.starts_with(L"https://release-assets.githubusercontent.com/") &&
                !location.starts_with(L"https://objects.githubusercontent.com/")) return false;
            auto slash = location.find(L'/',8);
            host = location.substr(8,slash-8);
            path = location.substr(slash);
            continue;
        }
        if (status!=200) return false;
        char buffer[65536];
        while (WinHttpReadData(request.get(),buffer,sizeof(buffer),&bytes)) {
            if (!bytes) return true;
            if (bytes>limit || !write(buffer,bytes)) return false;
            limit -= bytes;
        }
        return false;
    }
    return false;
}

File openVerified(const Package& package) {
    File file(nullptr,CloseHandle);
    HANDLE handle = CreateFileW(package.file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                FILE_FLAG_SEQUENTIAL_SCAN|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (handle==INVALID_HANDLE_VALUE) return file;
    file.reset(handle);
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle,&size) || uint64_t(size.QuadPart)!=package.release.size) return File(nullptr,CloseHandle);
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&hash,nullptr,0,nullptr,0,0)<0) return File(nullptr,CloseHandle);
    BYTE buffer[65536], digest[32];
    DWORD count = 0;
    bool ok = true;
    do {
        ok = ReadFile(handle,buffer,sizeof(buffer),&count,nullptr) &&
             (!count || BCryptHashData(hash,buffer,count,0)>=0);
    } while (ok && count);
    ok = ok && BCryptFinishHash(hash,digest,sizeof(digest),0)>=0;
    BCryptDestroyHash(hash);
    if (!ok) return File(nullptr,CloseHandle);
    constexpr char hex[] = "0123456789abcdef";
    std::string actual;
    for (auto byte : digest) {
        actual += hex[byte>>4];
        actual += hex[byte&15];
    }
    if (actual!=package.release.digest) file.reset();
    return file;
}

Package download(const std::filesystem::path& directory) {
    Internet session(WinHttpOpen(L"Brume/" BRUME_VERSION_W,WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 nullptr,nullptr,0),WinHttpCloseHandle);
    if (!session) return {};
    WinHttpSetTimeouts(session.get(),6000,8000,10000,30000);
    std::string json;
    if (!fetch(session.get(),L"api.github.com",L"/repos/jojodogm-ctrl/Brume/releases/latest",1024*1024,
               [&](const char* data,DWORD n) { json.append(data,n); return true; })) return {};
    auto release = parseRelease(json,BRUME_VERSION);
    if (!release) return {};
    if (!release->size) return {*release,{}};
    std::filesystem::create_directories(directory);
    Package package{*release,directory/assetName};
    if (verified(package)) return package;
    auto temp = directory/"Brume-Setup-x64.part";
    auto path = downloadPath+release->version+"/"+assetName;
    std::ofstream output(temp,std::ios::binary|std::ios::trunc);
    bool ok = output && fetch(session.get(),L"github.com",std::wstring(path.begin(),path.end()),release->size,
                              [&](const char* data,DWORD n) { return bool(output.write(data,n)); });
    output.close();
    if (ok && output && verified({*release,temp}) &&
        MoveFileExW(temp.c_str(),package.file.c_str(),MOVEFILE_REPLACE_EXISTING)) return package;
    std::filesystem::remove(temp);
    return {};
}
}

std::optional<Release> parseRelease(std::string_view json, std::string_view current) {
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> doc(yyjson_read(json.data(),json.size(),0),yyjson_doc_free);
    if (!doc) return {};
    auto root = yyjson_doc_get_root(doc.get());
    auto tag = field(root,"tag_name");
    if (!yyjson_is_false(yyjson_obj_get(root,"draft")) || !yyjson_is_false(yyjson_obj_get(root,"prerelease")) ||
        !tag.starts_with('v')) return {};
    auto candidate = version(tag.substr(1)), local = version(current);
    if (!candidate || !local) return {};
    Release release{std::string(tag.substr(1)),{}};
    if (*candidate<=*local) return release;
    auto assets = yyjson_obj_get(root,"assets");
    size_t i,n;
    yyjson_val* asset;
    yyjson_arr_foreach(assets,i,n,asset) {
        if (field(asset,"name")!=assetName) continue;
        auto digest = field(asset,"digest");
        auto size = yyjson_obj_get(asset,"size");
        if (release.size || field(asset,"state")!="uploaded" || !yyjson_is_uint(size) ||
            field(asset,"browser_download_url")!=std::string("https://github.com")+downloadPath+release.version+"/"+assetName ||
            digest.size()!=71 || !digest.starts_with("sha256:") ||
            digest.find_first_not_of("0123456789abcdef",7)!=digest.npos) return {};
        release.size = yyjson_get_uint(size);
        if (release.size==0 || release.size>512*1024*1024) return {};
        release.digest = digest.substr(7);
    }
    if (!release.size) return {};
    return release;
}

bool verified(const Package& package) {
    return bool(openVerified(package));
}

std::future<Package> check(const std::filesystem::path& directory) {
    std::packaged_task<Package()> job([directory] { return download(directory); });
    auto result = job.get_future();
    std::thread(std::move(job)).detach();
    return result;
}

bool install(const Package& package) {
    // Keep the verified file locked against writes and replacement until Windows opens it.
    auto locked = openVerified(package);
    if (!locked) return false;
    wchar_t path[32768];
    auto count = GetModuleFileNameW(nullptr,path,std::size(path));
    if (!count || count>=std::size(path)) return false;
    auto directory = std::filesystem::path(path).parent_path();
    auto command = L"\""+package.file.wstring()+L"\" /DIR=\""+directory.wstring()+L"\"";
    std::error_code error;
    if (!std::filesystem::exists(directory/"unins000.dat",error)) command += L" /PORTABLE=1";
    if (error) return false;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(package.file.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,
                        package.file.parent_path().c_str(),&startup,&process)) return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}
}
