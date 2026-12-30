// ProcessTop.mm — macOS top processes via proc_listallpids + proc_pidinfo
#include "ProcessTop.h"
#include "../Utils/Logger.h"
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <pwd.h>
#include <sys/wait.h>
#include <unordered_map>

#import <CoreFoundation/CoreFoundation.h>
#import <IOKit/IOKitLib.h>
#import <libproc.h>
#import <mach/mach_time.h>
#import <mach/mach.h>

// The state word shown next to each process in the list, straight from
// pbi_status. It stays English by design — status short words are part of the
// label layer, like stale/FOLLOW/N/A.
// Parent identity for the details page. The two calls fail independently
// (the parent may have exited since the row was sampled), so each field is
// filled on its own and the page renders whatever is missing as N/A.
static void ResolveParent(int ppid, std::string& name, std::string& path) {
    if (ppid <= 0) return;
    char pathBuf[PROC_PIDPATHINFO_MAXSIZE] = {};
    const int pathLen = proc_pidpath(ppid, pathBuf, sizeof(pathBuf));
    if (pathLen > 0) path.assign(pathBuf, static_cast<size_t>(pathLen));
    // PID 1 is launchd on every macOS system; proc_name can be refused for it,
    // so spell out the name. The path keeps whatever the lookup returned.
    if (ppid == 1) {
        name = "launchd";
        return;
    }
    char nameBuf[256] = {};
    const int nameLen = proc_name(ppid, nameBuf, sizeof(nameBuf));
    if (nameLen > 0) name.assign(nameBuf, static_cast<size_t>(nameLen));
}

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

// Per-process network byte counters from nettop. The kernel does not expose
// them through libproc, so we take one CSV sample (-x, -P summary, -L 1 -s 1)
// and difference the cumulative bytes_in/bytes_out against the previous
// sample. Columns are time,name.pid,,,bytes_in,bytes_out,...; names are
// quoted when they contain commas.
struct NetTotal {
    uint64_t in = 0;
    uint64_t out = 0;
};

static void ParseNettopCsv(const char* line, std::string fields[6]) {
    int fi = 0;
    bool quoted = false;
    for (const char* p = line; *p && fi < 6; ++p) {
        const char c = *p;
        if (c == '"') { quoted = !quoted; continue; }
        if (c == '\n' || c == '\r') break;
        if (c == ',' && !quoted) { ++fi; continue; }
        fields[fi].push_back(c);
    }
}

static std::unordered_map<pid_t, NetTotal> LoadProcessNetTotals(bool& available) {
    available = false;
    std::unordered_map<pid_t, NetTotal> totals;
    FILE* pipe = popen("/usr/bin/nettop -P -L 1 -s 1 -n -x 2>/dev/null", "r");
    if (!pipe) return totals;
    char line[4096];
    bool header = true;
    bool sawRow = false;
    while (fgets(line, sizeof(line), pipe)) {
        if (header) { header = false; continue; }
        std::string f[6];
        ParseNettopCsv(line, f);
        if (f[1].empty()) continue;
        const size_t dot = f[1].rfind('.');
        if (dot == std::string::npos || dot + 1 >= f[1].size()) continue;
        bool digits = true;
        for (size_t i = dot + 1; i < f[1].size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(f[1][i]))) { digits = false; break; }
        }
        if (!digits) continue;
        const long pid = std::strtol(f[1].c_str() + dot + 1, nullptr, 10);
        if (pid <= 0) continue;
        const uint64_t in = std::strtoull(f[4].c_str(), nullptr, 10);
        const uint64_t out = std::strtoull(f[5].c_str(), nullptr, 10);
        totals[static_cast<pid_t>(pid)] = NetTotal{in, out};
        sawRow = true;
    }
    const int rc = pclose(pipe);
    available = sawRow && rc != -1 && WIFEXITED(rc) && WEXITSTATUS(rc) == 0;
    return totals;
}

// Per-process GPU time from the AGX user clients. Every Metal context owns an
// AGXDeviceUserClient under the accelerator, and its AppUsage array carries
// accumulatedGPUTime in nanoseconds. Summing those across a pid and dividing
// the delta by wall time gives the same GPU share Activity Monitor shows, with
// no root and no helper. powermetrics reports the column but leaves it zero on
// Apple Silicon, so it cannot be used here.
static void CollectGpuUserClients(io_registry_entry_t parent, int depth,
                                  std::unordered_map<pid_t, uint64_t>& totals) {
    if (depth > 8) return;
    io_iterator_t children = 0;
    if (IORegistryEntryGetChildIterator(parent, kIOServicePlane, &children) != KERN_SUCCESS) {
        return;
    }
    io_object_t child;
    while ((child = IOIteratorNext(children))) {
        CFTypeRef creator = IORegistryEntryCreateCFProperty(
            child, CFSTR("IOUserClientCreator"), kCFAllocatorDefault, 0);
        CFTypeRef usage = nullptr;
        char creatorText[128] = {};
        int pid = 0;
        if (creator && CFGetTypeID(creator) == CFStringGetTypeID() &&
            CFStringGetCString(static_cast<CFStringRef>(creator), creatorText,
                               sizeof(creatorText), kCFStringEncodingUTF8)) {
            std::sscanf(creatorText, "pid %d", &pid);
        }
        if (pid > 0) {
            usage = IORegistryEntryCreateCFProperty(
                child, CFSTR("AppUsage"), kCFAllocatorDefault, 0);
        }
        if (usage && CFGetTypeID(usage) == CFArrayGetTypeID()) {
            CFArrayRef contexts = static_cast<CFArrayRef>(usage);
            for (CFIndex i = 0; i < CFArrayGetCount(contexts); ++i) {
                CFTypeRef item = CFArrayGetValueAtIndex(contexts, i);
                if (!item || CFGetTypeID(item) != CFDictionaryGetTypeID()) continue;
                CFTypeRef ns = CFDictionaryGetValue(
                    static_cast<CFDictionaryRef>(item), CFSTR("accumulatedGPUTime"));
                if (!ns || CFGetTypeID(ns) != CFNumberGetTypeID()) continue;
                int64_t value = 0;
                if (CFNumberGetValue(static_cast<CFNumberRef>(ns),
                                     kCFNumberSInt64Type, &value) && value > 0) {
                    totals[pid] += static_cast<uint64_t>(value);
                }
            }
        }
        if (usage) CFRelease(usage);
        if (creator) CFRelease(creator);
        CollectGpuUserClients(child, depth + 1, totals);
        IOObjectRelease(child);
    }
    IOObjectRelease(children);
}

static std::unordered_map<pid_t, double> LoadProcessGpu() {
    std::unordered_map<pid_t, uint64_t> totals;

    CFMutableDictionaryRef matching = IOServiceMatching("IOAccelerator");
    io_iterator_t accelIter = 0;
    if (!matching ||
        IOServiceGetMatchingServices(kIOMainPortDefault, matching, &accelIter) != KERN_SUCCESS) {
        return {};
    }

    io_object_t accel;
    while ((accel = IOIteratorNext(accelIter))) {
        CollectGpuUserClients(accel, 0, totals);
        IOObjectRelease(accel);
    }
    IOObjectRelease(accelIter);

    // The counters are cumulative, so the share is a delta against the last
    // scan. The first call only establishes a baseline; a process that opened
    // a new context (counter went backwards) is skipped for one interval.
    static std::unordered_map<pid_t, uint64_t> previous;
    static std::chrono::steady_clock::time_point previousAt;
    const auto now = std::chrono::steady_clock::now();
    std::unordered_map<pid_t, double> out;
    if (!previous.empty()) {
        const double seconds = std::chrono::duration<double>(now - previousAt).count();
        if (seconds > 0.05) {
            for (const auto& [pid, total] : totals) {
                const auto it = previous.find(pid);
                if (it == previous.end() || total < it->second) continue;
                double pct = static_cast<double>(total - it->second) / (seconds * 1e9) * 100.0;
                if (pct > 100.0) pct = 100.0;
                out[pid] = pct;
            }
        }
    }
    previous = std::move(totals);
    previousAt = now;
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
    std::vector<int> ppidOf(topN, -1);
    std::vector<std::string> parentNameOf(topN), parentPathOf(topN);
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
            ppidOf[i] = static_cast<int>(bi.pbi_ppid);
            ResolveParent(ppidOf[i], parentNameOf[i], parentPathOf[i]);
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
    bool netAvailable = false;
    const auto netTotals = LoadProcessNetTotals(netAvailable);
    entries_.clear();
    for (int i : orderIdx) {
        pid_t pid = byMem[i].first;
        ProcessTopEntry e;
        e.pid = pid;
        e.memoryBytes = memMap[pid];
        e.cpuPercent = cpuPct[pid];
        // Every process without a Metal client really is using 0% of the GPU;
        // N/A here would suggest the measurement failed.
        e.gpuPercent = 0.0;
        const auto gpuIt = gpuPct.find(pid);
        if (gpuIt != gpuPct.end()) e.gpuPercent = gpuIt->second;
        e.threads = thr[i];
        e.cpuTimeMs = cpuMs[i];
        e.state = stateOf[i];
        e.user = userOf[i];
        e.ppid = ppidOf[i];
        e.parentName = parentNameOf[i];
        e.parentPath = parentPathOf[i];
        // Executable path of the row itself; the details page shows it above
        // the parent block. proc_pidpath can fail for other users' processes.
        char selfPath[PROC_PIDPATHINFO_MAXSIZE] = {};
        const int selfLen = proc_pidpath(pid, selfPath, sizeof(selfPath));
        if (selfLen > 0) e.path.assign(selfPath, static_cast<size_t>(selfLen));

        // Disk I/O and energy come from the same rusage call. Both counters are
        // cumulative, so the rate is a delta over the time since the previous
        // sample of this pid. rusage_info_v6 is the first revision with the
        // disk byte counters; older systems simply leave the fields at 0/-1.
        rusage_info_v6 ri{};
        if (proc_pid_rusage(pid, RUSAGE_INFO_V6,
                            reinterpret_cast<rusage_info_t*>(&ri)) == 0) {
            const uint64_t start = ri.ri_proc_start_abstime;
            const uint64_t rd = ri.ri_diskio_bytesread;
            const uint64_t wr = ri.ri_diskio_byteswritten;
            const uint64_t en = ri.ri_energy_nj;
            e.startAbstime = start;
            uint64_t nin = 0;
            uint64_t nout = 0;
            e.netValid = netAvailable;
            if (netAvailable) {
                const auto nit = netTotals.find(pid);
                if (nit != netTotals.end()) {
                    nin = nit->second.in;
                    nout = nit->second.out;
                }
            }
            auto prev = ioPrev_.find(pid);
            // A different start time means the pid was reused; the counters
            // belong to another process and must not be differenced.
            if (prev != ioPrev_.end() && prev->second.start == start) {
                const double dt = std::chrono::duration<double>(now - prev->second.at).count();
                if (dt > 0.05) {
                    if (rd >= prev->second.read)
                        e.readBps = static_cast<uint64_t>((rd - prev->second.read) / dt);
                    if (wr >= prev->second.write)
                        e.writeBps = static_cast<uint64_t>((wr - prev->second.write) / dt);
                    if (en >= prev->second.energy)
                        e.energyWatts = (en - prev->second.energy) / 1e9 / dt;
                    if (netAvailable) {
                        if (nin >= prev->second.netIn)
                            e.netInBps = static_cast<uint64_t>((nin - prev->second.netIn) / dt);
                        if (nout >= prev->second.netOut)
                            e.netOutBps = static_cast<uint64_t>((nout - prev->second.netOut) / dt);
                    }
                }
            }
            ioPrev_[pid] = IoPrev{start, rd, wr, en, nin, nout, now};
        }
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

    // Forget counter state for pids that stopped appearing, so the map does not
    // grow with every process the machine has ever started.
    for (auto it = ioPrev_.begin(); it != ioPrev_.end();) {
        if (now - it->second.at > std::chrono::seconds(60)) it = ioPrev_.erase(it);
        else ++it;
    }
}

// ── Per-row context for the top N ────────────────────────────────────
