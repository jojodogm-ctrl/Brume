#pragma once

#include <filesystem>
#include <future>
#include <optional>
#include <string>

namespace brume::updates {

struct Release {
    std::string version, digest;
    uint64_t size = 0;
};

struct Package {
    Release release;
    std::filesystem::path file;
};

std::optional<Release> parseRelease(std::string_view json, std::string_view current);
bool verified(const Package& package);
std::future<Package> check(const std::filesystem::path& directory);
bool install(const Package& package);

}
