// ProcessTop.mm — macOS top processes via proc_listallpids + proc_pidinfo
#include "ProcessTop.h"
#include "../Utils/Logger.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <pwd.h>
#include <sys/stat.h>
#include <unordered_map>

#import <libproc.h>
#import <mach/mach_time.h>
#import <mach/mach.h>

// The state word shown next to each process in the list, straight from
// pbi_status. It stays English by design — status short words are part of the
// label layer, like stale/FOLLOW/N/A.
static const char* ProcStateWord(uint32_t status) {
    switch (status) {
        case 1:  return "idle";    // SIDL
        case 2:  return "run";     // SRUN
        case 3:  return "sleep";   // SSLEEP
        case 4:  return "stop";    // SSTOP
        case 5:  return "zombie";  // SZOMB
        default: return "";
    }
}

// Per-process GPU share published by tcmt-powerd. The daemon is the only
// process allowed to run powermetrics, so it writes "pid gpu_ms_per_s" lines
// and the TUI converts them (1000 ms of GPU time per second = 100%). A stale
// or foreign-owned file is ignored: it must be root-owned because /tmp is
// sticky but any user can create their own file there.
static std::unordered_map<pid_t, double> LoadProcessGpu() {
    std::unordered_map<pid_t, double> out;
    FILE* f = std::fopen("/tmp/tcmt-procgpu", "r");
    if (!f) return out;

    struct stat st {};
    if (fstat(fileno(f), &st) != 0 || st.st_uid != 0 ||
        std::time(nullptr) - st.st_mtime > 15) {
        std::fclose(f);
        return out;
    }

    char line[128];
    double maxPct = 0.0;
    while (std::fgets(line, sizeof(line), f)) {
        int pid = 0;
        double msPerSec = 0.0;
        if (std::sscanf(line, "%d %lf", &pid, &msPerSec) != 2 || pid <= 0 ||
            !std::isfinite(msPerSec) || msPerSec < 0.0) {
            continue;
        }
        double pct = msPerSec / 10.0;
        if (pct > 100.0) pct = 100.0;
        if (pct > maxPct) maxPct = pct;
        out[pid] = pct;
    }
    std::fclose(f);
    // Apple Silicon builds powermetrics with the column present but every
    // value zero even under load (verified with a Metal compute burn on M2).
    // Publishing that as "0.0%" claims a measurement nobody made; treat an
    // all-zero sample as "no source" so the column keeps showing N/A.
    if (maxPct <= 0.0) out.clear();
    return out;
}

void ProcessTop::Refresh() {
    // Mach timebase (numerator/denominator for converting to nanoseconds)
    if (timebase_ == 0.0) {
        mach_timebase_info_data_t tb;
        mach_timebase_info(&tb);
        timebase_ = (double)tb.numer / (double)tb.denom;
    }

    auto now = std::chrono::steady_clock::now();
    double wallNs = 0.0;
    if (!firstSample_) {
        auto delta = now - prevTime_;
        wallNs = std::chrono::duration_cast<std::chrono::nanoseconds>(delta).count();
    }

    // Collect all PIDs
    pid_t pids[4096];
    int count = proc_listallpids(pids, sizeof(pids));
    if (count <= 0) return;

    std::vector<std::pair<pid_t, uint64_t>> byMem;  // pid, memory
    std::unordered_map<pid_t, uint64_t> memMap;
    std::unordered_map<pid_t, uint64_t> cpuTimeMap;  // total (user+system) in ns

    for (int i = 0; i < count; i++) {
        // Read task info
        proc_taskinfo taskInfo;
        int ret = proc_pidinfo(pids[i], PROC_PIDTASKINFO, 0,
                               &taskInfo, sizeof(taskInfo));
        if (ret != sizeof(taskInfo)) continue;

        uint64_t rss = taskInfo.pti_resident_size;
        if (rss == 0) continue;

        byMem.push_back({pids[i], rss});
        memMap[pids[i]] = rss;

        uint64_t cpuAbs = taskInfo.pti_total_user + taskInfo.pti_total_system;
        cpuTimeMap[pids[i]] = (uint64_t)(cpuAbs * timebase_);  // ns
    }

    // Sort by memory descending, take top 7
    std::sort(byMem.begin(), byMem.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });

    // 128 足够让进程页的排序与过滤真正有用，又不至于每帧样本胀得太厉害。
    // 这里对每个入选进程都要一次 proc_pidinfo，所以别无限抬；好在这个扫描本来就在后台线程上
    // （main_mac.cpp 的 procRefreshing 守卫），拖长的是它自己那一轮，不会卡界面。
    int topN = std::min(128, (int)byMem.size());

    // If we have a previous sample, compute CPU%
    std::unordered_map<pid_t, double> cpuPct;
    if (!firstSample_ && wallNs > 1e6) {  // need at least 1ms
        for (int i = 0; i < topN; i++) {
            pid_t pid = byMem[i].first;
            auto& m = cpuTimeMap[pid];
            auto it = prevSamples_.find(pid);
            if (it != prevSamples_.end()) {
                // Convert previous CPU time (abs) to ns using timebase
                uint64_t prevNs = (uint64_t)((it->second.totalUser + it->second.totalSystem) * timebase_);
                uint64_t deltaNs = (m > prevNs) ? (m - prevNs) : 0;
                cpuPct[pid] = (double)deltaNs / wallNs * 100.0;
                if (cpuPct[pid] > 100.0) cpuPct[pid] = 100.0;  // clamp
            } else {
                cpuPct[pid] = 0.0;
            }
        }
    }

    // Store previous samples for next cycle, and collect the per-row context
    // the list shows. Threads and CPU time come from the proc_taskinfo call this
    // loop already makes; state and user cost one bsdinfo per top row (≤7 calls
    // — never a scan-wide addition). Unreadable rows keep empty/-1 and the list
    // renders N/A.
    prevSamples_.clear();
    std::vector<int> thr(topN, -1);
    std::vector<uint64_t> cpuMs(topN, 0);
    std::vector<std::string> stateOf(topN), userOf(topN);
    for (int i = 0; i < topN; i++) {
        pid_t pid = byMem[i].first;
        proc_taskinfo taskInfo;
        int ret = proc_pidinfo(pid, PROC_PIDTASKINFO, 0,
                               &taskInfo, sizeof(taskInfo));
        if (ret == sizeof(taskInfo)) {
            ProcSample& ps = prevSamples_[pid];
            ps.totalUser = taskInfo.pti_total_user;
            ps.totalSystem = taskInfo.pti_total_system;
            thr[i] = static_cast<int>(taskInfo.pti_threadnum);
            const uint64_t ticks = taskInfo.pti_total_user + taskInfo.pti_total_system;
            cpuMs[i] = static_cast<uint64_t>(static_cast<double>(ticks) * timebase_ / 1e6);
        }
        proc_bsdinfo bi;
        if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &bi, sizeof(bi)) == sizeof(bi)) {
            stateOf[i] = ProcStateWord(bi.pbi_status);
            // uid -> name, cached: a handful of uids repeat across the rows and
            // getpwuid_r can block on a directory service (LDAP/AD) on each call.
            static std::unordered_map<uid_t, std::string> uidNames;
            auto cached = uidNames.find(bi.pbi_uid);
            if (cached == uidNames.end()) {
                char pwBuf[256] = {};
                struct passwd pwd;
                struct passwd* res = nullptr;
                std::string nm;
                if (getpwuid_r(bi.pbi_uid, &pwd, pwBuf, sizeof(pwBuf), &res) == 0 &&
                    res != nullptr && res->pw_name != nullptr) {
                    nm = res->pw_name;
                }
                cached = uidNames.emplace(bi.pbi_uid, std::move(nm)).first;
            }
            if (!cached->second.empty()) userOf[i] = cached->second;
        }
    }
    prevTime_ = now;
    firstSample_ = false;

    // Hold the row order for ten seconds. The list refreshes every three
    // seconds and memory ranks shuffle on their own; re-sorting each time moved
    // rows under the cursor. New PIDs join at the end, and the list re-ranks
    // once the hold expires.
    std::vector<int> orderIdx;
    {
        std::unordered_map<pid_t, int> rank;
        rank.reserve(static_cast<size_t>(topN) * 2);
        for (int i = 0; i < topN; i++) rank[byMem[i].first] = i;

        const bool resort = order_.empty() ||
            std::chrono::duration_cast<std::chrono::seconds>(now - lastSort_) >=
                std::chrono::seconds(10);
        if (resort) {
            order_.clear();
            for (int i = 0; i < topN; i++) order_.push_back(byMem[i].first);
            lastSort_ = now;
        } else {
            std::vector<pid_t> kept;
            std::unordered_map<pid_t, bool> seen;
            kept.reserve(order_.size());
            for (pid_t pid : order_) {
                auto it = rank.find(pid);
                if (it != rank.end() && !seen[pid]) {
                    seen[pid] = true;
                    kept.push_back(pid);
                }
            }
            for (int i = 0; i < topN && static_cast<int>(kept.size()) < topN; i++) {
                const pid_t pid = byMem[i].first;
                if (!seen[pid]) {
                    seen[pid] = true;
                    kept.push_back(pid);
                }
            }
            order_ = std::move(kept);
        }
        orderIdx.reserve(order_.size());
        for (pid_t pid : order_) {
            auto it = rank.find(pid);
            if (it != rank.end()) orderIdx.push_back(it->second);
        }
    }

    // Build result
    const auto gpuPct = LoadProcessGpu();
    entries_.clear();
    for (int i : orderIdx) {
        pid_t pid = byMem[i].first;
        ProcessTopEntry e;
        e.pid = pid;
        e.memoryBytes = memMap[pid];
        e.cpuPercent = cpuPct[pid];
        const auto gpuIt = gpuPct.find(pid);
        if (gpuIt != gpuPct.end()) e.gpuPercent = gpuIt->second;
        e.threads = thr[i];
        e.cpuTimeMs = cpuMs[i];
        e.state = stateOf[i];
        e.user = userOf[i];
        // Get process name
        char nameBuf[PROC_PIDPATHINFO_MAXSIZE] = {};
        int nameLen = proc_name(pid, nameBuf, sizeof(nameBuf));
        if (nameLen > 0) {
            e.name = std::string(nameBuf, nameLen);
        } else {
            e.name = "(" + std::to_string(pid) + ")";
        }
        entries_.push_back(e);
    }
}

// ── Per-row context for the top N ────────────────────────────────────
