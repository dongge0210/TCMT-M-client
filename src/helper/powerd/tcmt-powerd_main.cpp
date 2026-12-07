// tcmt-powerd — root LaunchDaemon that publishes CPU/GPU/ANE power readings.
//
// macOS 27+ gates IOReport energy channels behind Apple-signed binaries, so a
// root process cannot read them directly. powermetrics can, so this daemon
// runs it every few seconds and writes the milliwatt values to /tmp/tcmt-power
// for PowerMonitor::ReadShmPower (src/core/power/PowerMonitor_mac.mm).
// Installed by tools/install-powerd.sh; launchd keeps it alive.

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <unistd.h>

namespace {

struct ShmPower {
    uint64_t magic;
    uint64_t seq;
    double cpuW;
    double gpuW;
    double aneW;
};

constexpr char     kPath[]  = "/tmp/tcmt-power";
constexpr uint64_t kMagic   = 0x54434D54504F5752ULL;  // "TCMTPOWR"
constexpr unsigned kPeriodS = 2;

volatile sig_atomic_t g_run = 1;
void Stop(int) { g_run = 0; }

bool SamplePowers(double& cpuW, double& gpuW, double& aneW) {
    FILE* p = popen("/usr/bin/powermetrics -n 2 -i 1000 2>/dev/null", "r");
    if (!p) return false;
    char line[512];
    bool any = false;
    while (fgets(line, sizeof(line), p)) {
        unsigned long long v = 0;
        if (sscanf(line, "CPU Power: %llu mW", &v) == 1) { cpuW = double(v); any = true; }
        else if (sscanf(line, "GPU Power: %llu mW", &v) == 1) { gpuW = double(v); any = true; }
        else if (sscanf(line, "ANE Power: %llu mW", &v) == 1) { aneW = double(v); any = true; }
    }
    const int status = pclose(p);
    return any && status == 0;
}

}  // namespace

int main() {
    std::signal(SIGTERM, Stop);
    std::signal(SIGINT, Stop);

    // O_EXCL keeps a local user from squatting the path before we start; after
    // the first root-owned file exists, /tmp's sticky bit protects it.
    int fd = -1;
    for (int attempt = 0; attempt < 3 && fd < 0; ++attempt) {
        fd = open(kPath, O_CREAT | O_EXCL | O_WRONLY, 0644);
        if (fd < 0 && errno == EEXIST) unlink(kPath);
    }
    if (fd < 0) {
        std::fprintf(stderr, "tcmt-powerd: cannot create %s: %s\n", kPath, std::strerror(errno));
        return 1;
    }

    ShmPower shm {};
    shm.magic = kMagic;
    uint64_t seq = 0;
    bool reported = false;

    while (g_run) {
        double cpuW = 0, gpuW = 0, aneW = 0;
        if (SamplePowers(cpuW, gpuW, aneW)) {
            shm.cpuW = cpuW;
            shm.gpuW = gpuW;
            shm.aneW = aneW;
            __sync_synchronize();
            shm.seq = ++seq;
            if (pwrite(fd, &shm, sizeof(shm), 0) != static_cast<ssize_t>(sizeof(shm)) && !reported) {
                std::fprintf(stderr, "tcmt-powerd: write failed: %s\n", std::strerror(errno));
            }
            if (!reported) {
                reported = true;
                std::fprintf(stderr, "tcmt-powerd: publishing cpu=%.0fmW gpu=%.0fmW ane=%.0fmW\n",
                             cpuW, gpuW, aneW);
            }
        } else if (!reported) {
            std::fprintf(stderr, "tcmt-powerd: powermetrics sample failed\n");
        }

        struct timespec delay { kPeriodS, 0 };
        while (g_run && nanosleep(&delay, &delay) != 0 && errno == EINTR) {}
    }

    close(fd);
    unlink(kPath);
    return 0;
}
