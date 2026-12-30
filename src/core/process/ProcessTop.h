// ProcessTop.h — Top processes by memory (macOS)
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <chrono>
#include <unordered_map>

#ifdef _WIN32
typedef int pid_t;
#endif

struct ProcessTopEntry {
    pid_t pid = 0;
    std::string name;
    // Executable path, filled by the sampler when it is already querying the
    // process; empty when the system refuses it.
    std::string path;
    uint64_t memoryBytes = 0;  // RSS
    double cpuPercent = 0.0;   // estimated from delta
    // Share of the GPU's busy time, 0..100. Negative means the platform has no
    // per-process source (or the helper is not installed); the TUI prints N/A
    // rather than a fabricated zero.
    double gpuPercent = -1.0;
    // Row context, filled for the top N only (see Refresh): the proc_taskinfo
    // call that loop already makes supplies threads and CPU time, and one
    // bsdinfo per row supplies state + user. Anything unreadable stays
    // empty / -1 and the list renders it as N/A.
    int threads = -1;          // -1 = unknown
    uint64_t cpuTimeMs = 0;    // user + system, milliseconds
    std::string state;         // short state word (idle/run/sleep/stop/zombie)
    std::string user;          // owning user name

    // Everything else NtQuerySystemInformation reports for a process. These
    // do not all have a TUI column yet; they are collected so the process
    // details view and IPC consumers do not have to re-query the kernel.
    int ppid = -1;
    // Parent identity, resolved by the sampler when it already has the parent
    // handy. Empty when the parent has exited or the system refuses access.
    std::string parentName;
    std::string parentPath;
    int handles = -1;
    uint32_t sessionId = 0;
    int basePriority = 0;
    uint64_t privateBytes = 0;
    uint64_t virtualBytes = 0;
    uint64_t pageFaults = 0;
    uint64_t kernelTimeMs = 0;
    uint64_t userTimeMs = 0;
    uint64_t readBytes = 0;
    uint64_t writeBytes = 0;
    uint64_t readOps = 0;
    uint64_t writeOps = 0;
    uint64_t otherOps = 0;
    uint64_t createTimeMs = 0;  // Unix epoch, milliseconds

    // Live rates: macOS reads proc_pid_rusage, Linux /proc/<pid>/io, Windows
    // the system process table's transfer counts. The counters are
    // cumulative, so the sampler keeps the previous sample per pid and divides
    // the delta by the elapsed time. An idle process really is 0 bytes/s; a
    // negative power means no energy counter, and that row is hidden.
    uint64_t readBps = 0;
    uint64_t writeBps = 0;
    // Per-process network rates. macOS fills them from nettop's cumulative
    // per-process counters; netValid stays false where no source exists.
    uint64_t netInBps = 0;
    uint64_t netOutBps = 0;
    bool netValid = false;
    double energyWatts = -1.0;  // -1 = no energy counter on this platform
    // pid + start time is the stable identity; a reused pid gets a new value.
    uint64_t startAbstime = 0;
};

// Everything the details page wants about one pid. Fetched on demand — only
// while a details view is open, never as part of the top-N scan. Fields the
// system refuses to hand over stay empty (or -1) and the page renders them as
class ProcessTop {
public:
    void Refresh();
    const std::vector<ProcessTopEntry>& GetTop() const { return entries_; }

private:
    std::vector<ProcessTopEntry> entries_;

    // Per-process CPU time tracking for delta%
    struct ProcSample {
        uint64_t totalUser = 0;    // mach absolute time units
        uint64_t totalSystem = 0;
    };
    std::unordered_map<pid_t, ProcSample> prevSamples_;
    // Previous rusage counters per pid, for the I/O and energy rates.
    struct IoPrev {
        uint64_t start = 0;
        uint64_t read = 0;
        uint64_t write = 0;
        uint64_t energy = 0;
        uint64_t netIn = 0;
        uint64_t netOut = 0;
        std::chrono::steady_clock::time_point at{};
    };
    std::unordered_map<pid_t, IoPrev> ioPrev_;
    std::chrono::steady_clock::time_point prevTime_{};
    bool firstSample_ = true;
    double timebase_ = 0.0;  // mach_timebase conversion factor

    // Row order is held for ten seconds at a time. The sampler refreshes every
    // three seconds and memory ranks shuffle constantly; re-sorting on every
    // refresh moved rows under the pointer and made a click land on whichever
    // process had just taken the row. New processes join at the end and the
    // whole list is re-ranked when the hold expires.
    std::vector<pid_t> order_;
    std::chrono::steady_clock::time_point lastSort_{};
};
