// Shared pieces of the three platform entry points (main_mac.cpp,
// main_linux.cpp, main_windows.cpp): the sampling interval bounds, the
// server-pushed collection switches, and the IPC ConfigSet whitelist.
#pragma once

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

class ConfigManager;

namespace tcmt {

inline constexpr int kSampleIntervalDefaultMs = 500;
inline constexpr int kSampleIntervalMinMs = 200;
inline constexpr int kSampleIntervalMaxMs = 5000;

namespace app {

int ClampSampleIntervalMs(int ms);

/// Sanitize a string embedded in the hand-built snapshot JSON: quotes and
/// backslashes become underscores.
std::string JsonSafe(const std::string& s);

/// Server-pushed collection switches and reporting interval. Written by the
/// upload thread, read by the collection thread. An empty collect table means
/// the server never said anything: collect everything.
class PushedConfig {
public:
    void SetCollect(const std::map<std::string, bool>& collect);
    void SetIntervalSec(int sec);
    int TakeIntervalSec();  // 0 when nothing pending
    std::string ApplySectionFilter(std::string body) const;

private:
    mutable std::mutex mutex_;
    std::map<std::string, bool> collect_;
    std::atomic<int> intervalSec_{0};
};

/// Snapshot of the client-side settings, pushed after an IPC handshake.
std::string BuildConfigSnapshotJson(const ConfigManager& cfg, int sampleIntervalMs);

struct ConfigSetResult {
    bool valid = false;         // payload was a JSON object
    int applied = 0;            // keys accepted and stored
    bool enrollProvided = false;
};

/// Validate keys against the whitelist, write them into cfg, save on change.
ConfigSetResult ApplyClientConfigSet(const std::string& payload, ConfigManager& cfg);

}  // namespace app
}  // namespace tcmt
