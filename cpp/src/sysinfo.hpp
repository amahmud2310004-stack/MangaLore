#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fstream>
#include <sstream>
#include <unistd.h>
#endif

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

/** Detects CPU / RAM once and classifies the device so every subsystem can tune itself automatically. */
inline const SysInfo& sysinfo() {
    static const SysInfo s = []() {
        SysInfo i;
#ifdef _WIN32
        DWORD cores = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        i.logical_cores = cores > 0 ? static_cast<int>(cores) : 2;
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        if (GlobalMemoryStatusEx(&ms)) i.ram_mb = ms.ullTotalPhys / (1024ull * 1024ull);
        if (i.ram_mb < 6000 || i.logical_cores <= 2) i.tier = PerfTier::Low;
        else if (i.ram_mb < 12000 || i.logical_cores <= 4) i.tier = PerfTier::Mid;
        else i.tier = PerfTier::High;
#else
        long cores = sysconf(_SC_NPROCESSORS_ONLN);
        i.logical_cores = cores > 0 ? static_cast<int>(cores) : 4;
        std::ifstream f("/proc/meminfo");
        std::string line;
        while (std::getline(f, line)) {
            if (line.rfind("MemTotal:", 0) == 0) {
                std::istringstream iss(line.substr(9));
                unsigned long long kb = 0;
                if (iss >> kb && kb > 0) i.ram_mb = kb / 1024ull;
                break;
            }
        }
        // Mobile-tuned tiers: <=4 GB RAM -> Low, 4-7.5 GB -> Mid, >=8 GB -> High
        if (i.ram_mb < 4500 || i.logical_cores <= 4) i.tier = PerfTier::Low;
        else if (i.ram_mb < 7500) i.tier = PerfTier::Mid;
        else i.tier = PerfTier::High;
#endif
        return i;
    }();
    return s;
}

/** Inference threads for an ONNX session: never oversubscribe small CPUs, leave cores for the UI. */
inline int ort_threads(int cap) {
    const int hw = std::max(1, sysinfo().logical_cores);
#ifdef __ANDROID__
    // On big.LITTLE mobile SoCs, 2-4 threads avoid thermal throttling and contention
    int mob_cap = std::min(cap, sysinfo().tier == PerfTier::Low ? 2 : 4);
    return std::min(mob_cap, std::max(2, hw / 2));
#else
    if (hw <= 2) return hw;
    return std::min(cap, std::max(2, hw * 3 / 4));
#endif
}

}  // namespace koma
