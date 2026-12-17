#include "update.h"
#include <windows.h>
#include <cassert>
#include <fstream>
#include <iostream>

using namespace brume::updates;

int main(int argc, char** argv) {
    auto directory = std::filesystem::temp_directory_path()/("Brume-update-"+std::to_string(GetCurrentProcessId()));
    assert(std::filesystem::create_directory(directory));
    std::string json = R"({
        "tag_name":"v1.10.2","draft":false,"prerelease":false,
        "assets":[{"name":"Brume-Setup-x64.exe","state":"uploaded","size":3,
          "browser_download_url":"https://github.com/jojodogm-ctrl/Brume/releases/download/v1.10.2/Brume-Setup-x64.exe",
          "digest":"sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}]
    })";
    auto release = parseRelease(json,"1.9.9");
    assert(release && release->size==3 && release->version=="1.10.2");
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
    std::ofstream(package.file)<<"abd";
    assert(!verified(package));
    std::ofstream(package.file)<<"abcd";
    assert(!verified(package));
    std::filesystem::remove(package.file);
    if (argc==2 && std::string_view(argv[1])=="--online") {
        auto result = check(directory).get();
        assert(!result.release.version.empty());
        std::cout<<"GitHub stable version "<<result.release.version<<"\n";
        if (result.release.size) {
            assert(verified(result));
            std::cout<<"Verified release asset "<<result.release.size<<" bytes\n";
            std::filesystem::remove(result.file);
        }
    }
    std::filesystem::remove(directory);
    std::cout<<"Stable versions, asset origin, size and digest checks passed\n";
}
