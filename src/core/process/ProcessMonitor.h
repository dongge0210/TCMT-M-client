// ProcessMonitor.h — Windows top-process sampler (PID, memory, CPU%).
// Windows counterpart of ProcessTop (macOS). Uses Toolhelp32 + GetProcessTimes
// deltas for CPU% and working set for memory.

#pragma once

#ifdef TCMT_WINDOWS

#include "ProcessTop.h"

#include <chrono>
#include <unordered_map>
#include <vector>

class ProcessMonitor {
public:
    void Refresh();
    const std::vector<ProcessTopEntry>& GetTop() const { return entries_; }

private:
    struct ProcSample {
        uint64_t totalTime = 0;   // kernel+user, 100ns units
        uint64_t createTime = 0;  // process creation time, 100ns since 1601
        uint64_t readBytes = 0;   // cumulative I/O transfer counts
        uint64_t writeBytes = 0;
    };

    std::unordered_map<unsigned long, ProcSample> prevSamples_;
    std::chrono::steady_clock::time_point prevTime_{};
    bool firstSample_ = true;
    std::vector<ProcessTopEntry> entries_;

    // Ten-second row-order hold, same as the macOS sampler: refresh values
    // every cycle, re-rank only when the hold expires so clicks do not land on
    // a process that just swapped rows.
    std::vector<int> order_;
    std::chrono::steady_clock::time_point lastSort_{};
};

#elif defined(TCMT_LINUX)

#include <cstdint>
#include <string>
#include <vector>

namespace tcmt::linux {

struct ProcessSample {
    int32_t pid = 0;
    std::string name;
    uint64_t memoryBytes = 0;
    double cpuPercent = 0.0;

    // Extra row context for the TUI. Unknown stays -1 / empty.
    int threads = -1;
    uint64_t cpuTimeMs = 0;
    std::string state;
    std::string user;
    // Live disk throughput from /proc/<pid>/io, bytes/s. The counters are
    // cumulative, so the sampler keeps the previous sample per pid.
    uint64_t readBps = 0;
    uint64_t writeBps = 0;
};

// Returns up to maxCount processes, highest CPU first (memory when no CPU
// delta is available yet, i.e. on the first call).
// Processes that cannot be read (hidepid, other users) are skipped silently.
std::vector<ProcessSample> CollectTopProcesses(int maxCount = 12);

}  // namespace tcmt::linux

#endif  // TCMT_WINDOWS / TCMT_LINUX
