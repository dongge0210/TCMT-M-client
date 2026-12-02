// tcmt-powerd — root LaunchDaemon that publishes CPU/GPU/ANE power readings.
//
// macOS 27+ gates IOReport "Energy Model" channels behind Apple-signed
// binaries (root alone is not enough — verified: a root, unsigned process
// reads 0 while /usr/bin/powermetrics works). This daemon therefore runs
// powermetrics periodically as root and parses its output, publishing the
// milliwatt values to /tmp/tcmt-power (root-owned; /tmp is sticky so other
// users cannot replace it). The client side is PowerMonitor::ReadShmPower
// in src/core/power/PowerMonitor_mac.mm (macOS 27+).
//
// Installed once via tools/install-powerd.sh (sudo); managed by launchd.

#include "Utils/Logger.h"

#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <chrono>
#include <map>
#include <string>
#include <thread>

// Publication protocol with the client (see PowerMonitor.h for the same
// constants; kept local so the daemon needs no TCMTCore dependency).
// Delivered as a root-owned file in /tmp: macOS PSHM is not readable across
// uids regardless of mode (verified), and /tmp is sticky so other users can
// never replace the daemon's file once created.
struct ShmPower {
    uint64_t magic;
    uint64_t seq;
    double cpuW;
    double gpuW;
    double aneW;
};
constexpr char     kShmName[] = "/tmp/tcmt-power";
constexpr uint64_t kShmMagic  = 0x54434D54504F5752ULL;  // "TCMTPOWR"
constexpr size_t   kShmSize   = sizeof(ShmPower);
// Per-process GPU time cannot ride in ShmPower: the client reads that file
// with an exact sizeof(TcmtPowerShm), so adding a variable-length table would
// break every already-installed client. A separate root-owned text file keeps
// the power protocol untouched; the client ignores it when it is absent,
// stale, or not owned by root.
constexpr char     kProcGpuName[] = "/tmp/tcmt-procgpu";

namespace {

volatile sig_atomic_t g_done = 0;
void HandleSignal(int) { g_done = 1; }

// Run one powermetrics sample (Apple-signed; root-only) and parse the last
// "CPU Power: N mW" / "GPU Power: N mW" / "ANE Power: N mW" block.
bool SamplePowers(double& cpuW, double& gpuW, double& aneW,
                  std::map<int, double>& procGpu) {
    // -n 2 -i 1000: two 1s-window samples (~2s+startup); last block wins.
    // --show-process-gpu adds the "GPU ms/s" column to the tasks table. Apple
    // Silicon may omit that column; procGpu simply stays empty there and the
    // TUI shows N/A instead of inventing a number.
    static bool useProcGpu = true;
    std::string cmd = "/usr/bin/powermetrics -n 2 -i 1000";
    if (useProcGpu) cmd += " --show-process-gpu";
    cmd += " 2>/dev/null";
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) return false;

    char line[512];
    bool any = false;
    int idCol = -1;
    int gpuCol = -1;
    bool inTable = false;
    while (fgets(line, sizeof(line), p)) {
        unsigned long long v = 0;
        if (sscanf(line, "CPU Power: %llu mW", &v) == 1) { cpuW = (double)v; any = true; continue; }
        if (sscanf(line, "GPU Power: %llu mW", &v) == 1) { gpuW = (double)v; any = true; continue; }
        if (sscanf(line, "ANE Power: %llu mW", &v) == 1) { aneW = (double)v; any = true; continue; }

        // Column positions are fixed by powermetrics' own formatting, so one
        // header scan is enough; process names may contain spaces and cannot
        // be tokenized.
        if (strstr(line, "GPU ms/s") && strstr(line, "CPU ms/s")) {
            const char* id = strstr(line, "ID");
            const char* gpu = strstr(line, "GPU ms/s");
            idCol = id ? static_cast<int>(id - line) : -1;
            gpuCol = gpu ? static_cast<int>(gpu - line) : -1;
            inTable = (idCol >= 0 && gpuCol > idCol);
            continue;
        }
        if (!inTable) continue;
        // End of this table: a section banner or a blank line. The daemon only
        // needs the rows between the header and the next banner.
        if (line[0] == '*' || line[0] == '\n') {
            inTable = false;
            continue;
        }
        if (static_cast<int>(strlen(line)) <= gpuCol) continue;
        const int pid = atoi(line + idCol);
        const double msPerSec = atof(line + gpuCol);
        if (pid > 0 && msPerSec >= 0.0) procGpu[pid] = msPerSec;
    }
    int rc = pclose(p);

    // A macOS build that does not know --show-process-gpu fails the whole
    // command. Power readings are the load-bearing part of this daemon, so
    // retry without the flag instead of publishing nothing.
    if (!any || rc != 0) {
        // No output at all means this macOS build rejects the flag; stop
        // paying for the extra failing run on every cycle.
        if (!any) useProcGpu = false;
        procGpu.clear();
        FILE* plain = popen("/usr/bin/powermetrics -n 2 -i 1000 2>/dev/null", "r");
        if (!plain) return false;
        while (fgets(line, sizeof(line), plain)) {
            unsigned long long v = 0;
            if (sscanf(line, "CPU Power: %llu mW", &v) == 1) { cpuW = (double)v; any = true; }
            else if (sscanf(line, "GPU Power: %llu mW", &v) == 1) { gpuW = (double)v; any = true; }
            else if (sscanf(line, "ANE Power: %llu mW", &v) == 1) { aneW = (double)v; any = true; }
        }
        rc = pclose(plain);
    }
    return any && rc == 0;
}

// Atomically replace the per-process file. The temporary name carries the
// pid so a second daemon (or a leftover from a crash) cannot collide.
void WriteProcGpu(const std::map<int, double>& procGpu) {
    // Written even when empty so a platform without the GPU column clears the
    // previous sample instead of leaving it to age out.
    std::string body = "# pid gpu_ms_per_s\n";
    for (const auto& [pid, ms] : procGpu) {
        body += std::to_string(pid) + " " + std::to_string(ms) + "\n";
    }

    char tmp[64];
    snprintf(tmp, sizeof(tmp), "/tmp/tcmt-procgpu.%d.tmp", static_cast<int>(getpid()));
    unlink(tmp);
    int fd = ::open(tmp, O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0) return;
    fchmod(fd, 0644);  // launchd's umask must not turn this into root-only

    const char* p = body.data();
    size_t left = body.size();
    while (left > 0) {
        const ssize_t w = ::write(fd, p, left);
        if (w <= 0) { close(fd); unlink(tmp); return; }
        p += w;
        left -= static_cast<size_t>(w);
    }
    ::fsync(fd);
    close(fd);
    if (rename(tmp, kProcGpuName) != 0) unlink(tmp);
}

}  // namespace

int main() {
    std::signal(SIGTERM, HandleSignal);
    std::signal(SIGINT, HandleSignal);

    Logger::Initialize("/var/log/tcmt-powerd.log");
    Logger::Info("tcmt-powerd starting (uid=" + std::to_string(geteuid()) + ")");

    // Create exclusively: a local user could otherwise pre-create the file and
    // have us write into theirs (squatting). On EEXIST (stale from a crash or
    // a foreign file) unlink — root can remove anything in sticky /tmp — and
    // retry; after our first success no other user can replace the file.
    int fd = -1;
    for (int attempt = 0; attempt < 3 && fd < 0; ++attempt) {
        fd = ::open(kShmName, O_CREAT | O_EXCL | O_WRONLY, 0644);
        if (fd < 0 && errno == EEXIST) {
            unlink(kShmName);
            continue;
        }
    }
    if (fd < 0) { Logger::Error("tcmt-powerd: open failed for " + std::string(kShmName)); return 1; }

    ShmPower shm {};
    shm.magic = kShmMagic;
    uint64_t seq = 0;
    int writeFailStreak = 0;
    auto WriteShm = [&]() {
        if (lseek(fd, 0, SEEK_SET) < 0) {
            if (++writeFailStreak == 1)
                Logger::Error("tcmt-powerd: lseek failed; readers will see a frozen value");
            return;
        }
        ssize_t w = ::write(fd, &shm, sizeof(shm));
        if (w != static_cast<ssize_t>(sizeof(shm))) {
            if (++writeFailStreak == 1)
                Logger::Error("tcmt-powerd: write failed (" + std::to_string(w) + "/" +
                              std::to_string(sizeof(shm)) + "); readers will see a frozen value");
            return;
        }
        writeFailStreak = 0;
    };

    Logger::Info("tcmt-powerd: publishing on '" + std::string(kShmName) + "'");

    int failStreak = 0;
    while (!g_done) {
        double cpuW = 0, gpuW = 0, aneW = 0;
        std::map<int, double> procGpu;
        if (SamplePowers(cpuW, gpuW, aneW, procGpu)) {
            failStreak = 0;
            shm.cpuW = cpuW;
            shm.gpuW = gpuW;
            shm.aneW = aneW;
            __sync_synchronize();
            shm.seq = ++seq;
            WriteShm();
            WriteProcGpu(procGpu);
        } else if (++failStreak == 1) {
            Logger::Error("tcmt-powerd: powermetrics sampling failed");
        }

        // Startup self-check: first three publishes logged so installs can be
        // verified from /var/log/tcmt-powerd.log without another tool.
        if (seq <= 3) {
            Logger::Info("publish cpu=" + std::to_string(shm.cpuW) +
                         "mW gpu=" + std::to_string(shm.gpuW) +
                         "mW ane=" + std::to_string(shm.aneW) + "mW procs=" +
                         std::to_string(procGpu.size()));
        }

        // Wait out a ~2s cadence after powermetrics finished (~2.5-4s/cycle).
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
        while (!g_done && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    close(fd);
    unlink(kShmName);
    Logger::Info("tcmt-powerd stopped");
    return 0;
}
