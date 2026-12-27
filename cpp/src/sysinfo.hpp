#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <string>

namespace koma {

enum class PerfTier { Low, Mid, High };

struct SysInfo {
    int logical_cores = 4;
    unsigned long long ram_mb = 8192;
    PerfTier tier = PerfTier::Mid;

    const char* tier_name() const {
        switch (tier) {
            case PerfTier::Low: return "low";
            case PerfTier::Mid: return "balanced";
            default: return "high";
        }
    }
};

/** Detects CPU / RAM once and classifies the PC so every subsystem can tune itself automatically. */
inline const SysInfo& sysinfo() {
    static const SysInfo s = []() {
        SysInfo i;
        DWORD cores = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        i.logical_cores = cores > 0 ? static_cast<int>(cores) : 2;
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        if (GlobalMemoryStatusEx(&ms)) i.ram_mb = ms.ullTotalPhys / (1024ull * 1024ull);
        if (i.ram_mb < 6000 || i.logical_cores <= 2) i.tier = PerfTier::Low;
        else if (i.ram_mb < 12000 || i.logical_cores <= 4) i.tier = PerfTier::Mid;
        else i.tier = PerfTier::High;
        return i;
    }();
    return s;
}

/** Inference threads for an ONNX session: never oversubscribe small CPUs, leave a core for the UI. */
inline int ort_threads(int cap) {
    const int hw = std::max(1, sysinfo().logical_cores);
    if (hw <= 2) return hw;
    return std::min(cap, std::max(2, hw * 3 / 4));
}

}  // namespace koma
