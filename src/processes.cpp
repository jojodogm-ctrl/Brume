#include "processes.h"
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <memory>
#include <unordered_map>

namespace brume {
namespace {
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

// MinGW's psapi.h stops at PROCESS_MEMORY_COUNTERS_EX.
struct CountersEx2 {
    PROCESS_MEMORY_COUNTERS_EX base;
    SIZE_T privateWorkingSetSize;
    ULONG64 sharedCommitUsage;
};
static_assert(sizeof(CountersEx2) == 96 && offsetof(CountersEx2, privateWorkingSetSize) == 80);

std::optional<Memory> sampleMemory(std::uint32_t engine, std::vector<ProcessSample>* details) {
    constexpr double mib = 1024.0 * 1024.0;
    if (details) details->clear();
    std::uint64_t resident = 0, working = 0, committed = 0;
    unsigned processes = 0;
    auto pids = webProcesses(engine);
    if (pids.empty()) return std::nullopt;
    for (auto pid : pids) {
        Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), CloseHandle);
        if (!process) return std::nullopt;
        CountersEx2 counters{};
        counters.base.cb = sizeof(counters);
        counters.privateWorkingSetSize = SIZE_MAX;
        bool valid = GetProcessMemoryInfo(process.get(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                          sizeof(counters));
        DWORD status;
        if (!GetExitCodeProcess(process.get(), &status) || status != STILL_ACTIVE) return std::nullopt;
        if (!valid || counters.base.cb != sizeof(counters) || counters.privateWorkingSetSize == SIZE_MAX)
            return std::nullopt;
        resident += counters.privateWorkingSetSize;
        working += counters.base.WorkingSetSize;
        committed += counters.base.PrivateUsage;
        if (details) details->push_back({pid,counters.privateWorkingSetSize/mib,counters.base.PrivateUsage/mib});
        ++processes;
    }
    return Memory{resident / mib, working / mib, committed / mib, processes};
}

}

std::vector<std::uint32_t> webProcesses(std::uint32_t engine) {
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0),CloseHandle);
    if (snapshot.get()==INVALID_HANDLE_VALUE) {
        snapshot.release();
        return {};
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot.get(),&entry)) return {};
    std::unordered_multimap<DWORD,DWORD> children;
    std::vector<std::uint32_t> pids{GetCurrentProcessId()};
    do {
        if (_wcsicmp(entry.szExeFile,L"msedgewebview2.exe")!=0) continue;
        children.emplace(entry.th32ParentProcessID,entry.th32ProcessID);
        if (engine && entry.th32ProcessID==engine) pids.push_back(engine);
    } while (Process32NextW(snapshot.get(),&entry));
    if (GetLastError()!=ERROR_NO_MORE_FILES || (engine && pids.size()==1)) return {};

    for (size_t i=0; i<pids.size(); ++i) {
        auto [it,end] = children.equal_range(pids[i]);
        for (;it!=end;++it)
            if (std::find(pids.begin(),pids.end(),it->second)==pids.end()) pids.push_back(it->second);
    }
    return pids;
}

std::optional<Memory> memoryUsage(std::uint32_t engine, std::vector<ProcessSample>* details) {
    for (int attempt=0; attempt<3; ++attempt)
        if (auto sample = sampleMemory(engine,details)) return sample;
    return std::nullopt;
}
}
