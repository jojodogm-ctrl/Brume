#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace brume {

struct Memory {
    double privateMiB, workingMiB, committedMiB;
    unsigned processes;
};

struct ProcessSample {
    std::uint32_t pid;
    double privateMiB, committedMiB;
};

std::vector<std::uint32_t> webProcesses(std::uint32_t engine = 0);
std::optional<Memory> memoryUsage(std::uint32_t engine = 0, std::vector<ProcessSample>* details = nullptr);

}
