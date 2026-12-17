#pragma once

#include "processes.h"
#include <string>
#include <thread>

namespace brume::test {

Memory measure(std::vector<ProcessSample>* details = nullptr);
bool engineStopped();

class TestSite {
public:
    TestSite();
    ~TestSite();
    std::wstring url(int n) const;

private:
    std::uintptr_t listener;
    unsigned short port;
    std::jthread worker;
};

}
