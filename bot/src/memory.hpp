#pragma once

#include <Windows.h>

#include <Psapi.h>

namespace memory {
    // What the game holds for itself, in bytes.
    inline size_t used() {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters));
        return counters.PrivateUsage;
    }

    inline size_t installed() {
        MEMORYSTATUSEX status{.dwLength = sizeof(MEMORYSTATUSEX)};
        GlobalMemoryStatusEx(&status);
        return status.ullTotalPhys;
    }
}
