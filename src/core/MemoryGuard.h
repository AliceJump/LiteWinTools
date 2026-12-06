#pragma once

#include <cstdint>

namespace lite {

struct ProcessMemoryStats {
    uint64_t workingSetBytes = 0;
    uint64_t privateBytes = 0;
    uint64_t peakWorkingSetBytes = 0;
};

void EnablePerMonitorDpiV2() noexcept;
void TrimProcessMemory() noexcept;
ProcessMemoryStats GetProcessMemoryStats() noexcept;

} // namespace lite
