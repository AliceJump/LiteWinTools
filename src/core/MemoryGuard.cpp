#include "core/MemoryGuard.h"
#include <windows.h>
#include <psapi.h>

namespace lite {

void EnablePerMonitorDpiV2() noexcept {
    // Prefer Per-Monitor V2 DPI awareness so 125%/150%/200% displays render 1:1 sharp pixels
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        SetProcessDPIAware();
    }
}

void TrimProcessMemory() noexcept {
    // Compact all process heaps and ask Windows Memory Manager to trim unused working set pages
    HANDLE heaps[32]{};
    DWORD count = GetProcessHeaps(32, heaps);
    for (DWORD i = 0; i < count && i < 32; ++i) {
        if (heaps[i]) {
            HeapCompact(heaps[i], 0);
        }
    }
    HANDLE proc = GetCurrentProcess();
    SetProcessWorkingSetSizeEx(proc, static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
    EmptyWorkingSet(proc);
}

ProcessMemoryStats GetProcessMemoryStats() noexcept {
    ProcessMemoryStats stats{};
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        stats.workingSetBytes = pmc.WorkingSetSize;
        stats.privateBytes = pmc.PrivateUsage;
        stats.peakWorkingSetBytes = pmc.PeakWorkingSetSize;
    }
    return stats;
}

} // namespace lite
