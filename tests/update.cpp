#include "update.h"
#include <windows.h>
#include <cassert>
#include <fstream>
#include <iostream>

using namespace brume::updates;

int main(int argc, char** argv) {
    auto directory = std::filesystem::temp_directory_path()/("Brume-update-"+std::to_string(GetCurrentProcessId()));
    if (!std::filesystem::create_directory(directory)) return 1;
    std::string json = R"({
        "tag_name":"v1.10.2","draft":false,"prerelease":false,
        "assets":[{"name":"Brume-Setup-x64.exe","state":"uploaded","size":3,
          "browser_download_url":"https://github.com/jojodogm-ctrl/Brume/releases/download/v1.10.2/Brume-Setup-x64.exe",
          "digest":"sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}]
    })";
    auto release = parseRelease(json,"1.9.9");
    assert(release && release->size==3 && release->version=="1.10.2");
    auto skipped = parseRelease(json,"1.10.0");
    assert(skipped && skipped->version==release->version && skipped->digest==release->digest);
    assert(parseRelease(json,"1.10.2")->size==0);
    assert(parseRelease(json,"2.0.0")->size==0);
    assert(!parseRelease(json,"1.1") && !parseRelease("{}","1.1.0"));
    auto reject = [&](std::string from,std::string to) {
        auto changed = json;
        changed.replace(changed.find(from),from.size(),to);
        assert(!parseRelease(changed,"1.9.9"));
    };
    reject("draft\":false","draft\":true");
    reject("prerelease\":false","prerelease\":true");
    reject("v1.10.2","v1.10.2-rc1");
    reject("v1.10.2","v1.65536.0");
    reject("v1.10.2","v1.10.02");
    reject("github.com","github.com.invalid");
    reject("Brume-Setup-x64.exe","Brume-Setup-arm64.exe");
    reject("sha256:b","sha256:z");
    reject("size\":3","size\":-1");
    reject("size\":3","size\":2147483648");
    Package package{*release,directory/"fixture"};
    assert(!verified(package));
    std::ofstream(package.file)<<"abc";
    assert(verified(package));
    auto alias = directory/"alias";
    std::filesystem::create_hard_link(package.file,alias);
    assert(!verified(package) && !verified({*release,alias}));
    std::filesystem::remove(alias);
    assert(verified(package));
    if (CreateSymbolicLinkW(alias.c_str(),package.file.c_str(),SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        assert(!verified({*release,alias}));
        std::filesystem::remove(alias);
    } else std::cout<<"File symlink test skipped (Windows error "<<GetLastError()<<")\n";
    auto cache = directory/"cache";
    if (!std::filesystem::create_directory(cache)) return 1;
    std::filesystem::copy_file(package.file,cache/"fixture");
    if (CreateSymbolicLinkW(alias.c_str(),cache.c_str(),
                            SYMBOLIC_LINK_FLAG_DIRECTORY|SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        assert(!verified({*release,alias/"fixture"}));
        std::filesystem::remove(alias);
    } else std::cout<<"Directory symlink test skipped (Windows error "<<GetLastError()<<")\n";
    std::filesystem::remove(cache/"fixture");
    std::filesystem::remove(cache);
    assert(verified(package));
    std::ofstream(package.file)<<"abd";
    assert(!verified(package));
    std::ofstream(package.file)<<"abcd";
    assert(!verified(package));
    std::filesystem::remove(package.file);
    if (argc==2 && std::string_view(argv[1])=="--online") {
        auto legacy = directory/"Brume-Setup-x64.part";
        auto installer = directory/"Brume-Setup-x64.exe";
        std::ofstream(legacy)<<"partial";
        std::ofstream(installer)<<"previous release";
        auto result = check(directory).get();
        assert(!result.release.version.empty());
        std::cout<<"GitHub stable version "<<result.release.version<<"\n";
        if (result.release.size) {
            assert(result.file==installer && verified(result));
            auto stamp = std::filesystem::last_write_time(result.file);
            auto cached = check(directory).get();
            assert(verified(cached) && result.file==cached.file && std::filesystem::last_write_time(result.file)==stamp);
            std::cout<<"Verified release asset "<<result.release.size<<" bytes\n";
        }
        std::filesystem::remove(installer);
        std::string retained;
        std::ifstream(legacy)>>retained;
        assert(retained=="partial");
        std::filesystem::remove(legacy);
    }
    if (!std::filesystem::remove(directory)) return 1;
    std::cout<<"Stable versions, asset origin, size and digest checks passed\n";
}
