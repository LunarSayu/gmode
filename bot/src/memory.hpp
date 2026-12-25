#pragma once

#include <Windows.h>

#include <Psapi.h>

#include <algorithm>

namespace memory {
    // What the game holds for itself, in bytes.
    inline size_t used() {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters));
        return counters.PrivateUsage;
    }

    // How much the game may hold: a part of what is installed, but leaving `left` bytes to everything else.
    inline size_t allowance(size_t share, size_t left) {
        MEMORYSTATUSEX status{.dwLength = sizeof(MEMORYSTATUSEX)};
        GlobalMemoryStatusEx(&status);
        size_t reachable = used() + status.ullAvailPageFile;
        return std::min<size_t>(status.ullTotalPhys / share, reachable > left ? reachable - left : 0);
    }
}
