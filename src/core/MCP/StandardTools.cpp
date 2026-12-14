#include "StandardTools.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "MCPServer.h"
#include "../DataStruct/DataStruct.h"
#include "../IPC/IPCClient.h"
#include "../Utils/Logger.h"
#include "../Utils/ThreadName.h"
#include "../Utils/WinUtils.h"
#include "../cpu/CpuInfo.h"
#include "../disk/DiskInfo.h"
#include "../gpu/GpuInfo.h"
#include "../memory/MemoryInfo.h"
#include "../network/NetworkAdapter.h"
#include "../os/OSInfo.h"
#include "../power/PowerInfo.h"
#include "../temperature/TemperatureWrapper.h"

#ifdef _WIN32
#include "../Utils/WMIManager.h"
#endif

namespace tcmt {
namespace mcp {
namespace {

// ---------------------------------------------------------------------------
// Data source selection.
//
// The preferred source is the running collector: one shared-memory read per
// field, everything already sampled. When no collector is up the tools read
// the hardware themselves, which is expensive, so those results are cached
// for a second and a background thread keeps polling for the collector. The
// moment it appears the tools switch over and stop touching the hardware,
// including for the calls the collector is already sampling for us.
// ---------------------------------------------------------------------------
ipc::IPCClient* g_ipc = nullptr;
std::atomic<bool> g_useIpc{false};
std::atomic<bool> g_probeStop{false};
std::atomic<bool> g_probeStarted{false};
std::thread g_probeThread;
std::mutex g_probeMutex;

std::mutex g_cacheMutex;
struct CachedJson {
    nlohmann::json value;
    std::chrono::steady_clock::time_point at;
};
std::unordered_map<std::string, CachedJson> g_cache;

// The collector increments writeSequence on every sample. A sequence that has
// not moved for this long means the producer is gone even though the mapping
// is still valid and IsConnected() still says true.
std::atomic<uint32_t> g_lastSeq{0};
std::atomic<int64_t>  g_lastSeqChangeMs{0};
constexpr int64_t kStaleAfterMs = 10'000;

constexpr auto kDirectCacheTtl = std::chrono::seconds(1);
constexpr auto kProbeInterval   = std::chrono::seconds(5);

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool UseIpc() { return g_useIpc.load(std::memory_order_acquire); }

bool IpcIsLive() {
    if (!g_ipc) return false;
    const uint32_t seq = g_ipc->WriteSequence();
    const int64_t now  = NowMs();
    if (seq != g_lastSeq.load(std::memory_order_acquire)) {
        g_lastSeq.store(seq, std::memory_order_release);
        g_lastSeqChangeMs.store(now, std::memory_order_release);
        return true;
    }
    return now - g_lastSeqChangeMs.load(std::memory_order_acquire) < kStaleAfterMs;
}

void StartCollectorProbe();

// Called when a read through IPC came back empty: drop the link, go back to
// reading the hardware, and let the probe thread keep looking for a collector.
void MarkIpcDown() {
    g_useIpc.store(false, std::memory_order_release);
    if (g_ipc) g_ipc->Disconnect();
    Logger::Info("MCP: collector went away, falling back to direct reads");
    StartCollectorProbe();
}

// Runs the collector read when it is available, otherwise the direct read with
// a one-second cache. The cache is keyed per tool so a burst of calls from an
// agent does not re-sample the hardware every time.
nlohmann::json Dispatch(const std::string& key,
                        const std::function<nlohmann::json(bool)>& read) {
    if (UseIpc()) {
        if (IpcIsLive()) return read(true);
        MarkIpcDown();
    }

    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(g_cacheMutex);
        auto it = g_cache.find(key);
        if (it != g_cache.end() && now - it->second.at < kDirectCacheTtl) {
            return it->second.value;
        }
    }
    nlohmann::json value = read(false);
    {
        std::lock_guard<std::mutex> lock(g_cacheMutex);
        g_cache[key] = {value, now};
    }
    return value;
}

void StartCollectorProbe() {
    std::lock_guard<std::mutex> lock(g_probeMutex);
    if (UseIpc() || !g_ipc) return;
    if (g_probeStarted.load(std::memory_order_acquire)) return;
    if (g_probeThread.joinable()) g_probeThread.join();

    g_probeStarted.store(true, std::memory_order_release);
    g_probeStop.store(false, std::memory_order_release);
    g_probeThread = std::thread([] {
        tcmt::SetCurrentThreadName("mcp-probe");
        while (!g_probeStop.load(std::memory_order_acquire)) {
            for (int i = 0; i < 50 && !g_probeStop.load(std::memory_order_acquire); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (g_probeStop.load(std::memory_order_acquire)) break;
            if (!g_ipc->IsConnected() && g_ipc->Connect()) {
                g_useIpc.store(true, std::memory_order_release);
                Logger::Info("MCP: collector is up, switching from direct reads to IPC");
                break;
            }
        }
        g_probeStarted.store(false, std::memory_order_release);
    });
}

void StopCollectorProbe() {
    g_probeStop.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_probeMutex);
    if (g_probeThread.joinable()) g_probeThread.join();
    g_probeStarted.store(false, std::memory_order_release);
}

#ifdef _WIN32
// WMI backs the network, GPU and physical-disk readers on Windows. It is
// created once on the first call and released before COM is torn down.
std::shared_ptr<WmiManager> g_wmi;
bool g_comInitialized = false;
#endif

// Returns the first sensor whose name mentions the given token, so the CPU and
// GPU tools report a temperature even though no platform has a single
// canonical key for it.
double FindSensorValue(const std::vector<std::pair<std::string, double>>& sensors,
                       const std::string& upper, const std::string& lower) {
    for (const auto& [name, value] : sensors) {
        if (!std::isfinite(value)) continue;
        if (name.find(upper) != std::string::npos || name.find(lower) != std::string::npos) {
            return value;
        }
    }
    return 0.0;
}

nlohmann::json CpuStatus(ipc::IPCClient& ipc, bool useIpc) {
    nlohmann::json j;
    if (useIpc) {
        j["name"]    = ipc.ReadString("cpu/name").value_or("");
        j["usage"]   = ipc.ReadFloat("cpu/usage").value_or(0.0);
        j["cores"]["physical"]    = ipc.ReadInt32("cpu/cores/physical").value_or(0);
        j["cores"]["performance"] = ipc.ReadInt32("cpu/cores/performance").value_or(0);
        j["cores"]["efficiency"]  = ipc.ReadInt32("cpu/cores/efficiency").value_or(0);
        j["frequencies"]["pCore"] = ipc.ReadFloat("cpu/freq/pCore").value_or(0.0);
        j["frequencies"]["eCore"] = ipc.ReadFloat("cpu/freq/eCore").value_or(0.0);
        j["temperature"] = ipc.ReadFloat("cpu/temperature").value_or(0.0);
        return j;
    }
    CpuInfo cpu;
    j["name"] = cpu.GetName();
    j["usage"] = cpu.GetUsage();
    j["cores"]["physical"] = cpu.GetLargeCores() + cpu.GetSmallCores();
    j["cores"]["performance"] = cpu.GetLargeCores();
    j["cores"]["efficiency"] = cpu.GetSmallCores();
    j["frequencies"]["pCore"] = cpu.GetLargeCoreSpeed();
    j["frequencies"]["eCore"] = cpu.GetSmallCoreSpeed();
    j["temperature"] = FindSensorValue(TemperatureWrapper::GetTemperatures(), "CPU", "cpu");
    return j;
}

nlohmann::json MemoryStatus(ipc::IPCClient& ipc, bool useIpc) {
    nlohmann::json j;
    if (useIpc) {
        j["total"]     = ipc.ReadUInt64("memory/total").value_or(0);
        j["available"] = ipc.ReadUInt64("memory/available").value_or(0);
        j["used"]      = ipc.ReadUInt64("memory/used").value_or(0);
        j["compressed"] = ipc.ReadUInt64("memory/compressed").value_or(0);
        return j;
    }
    MemoryInfo mem;
    j["total"] = mem.GetTotalPhysical();
    j["available"] = mem.GetAvailablePhysical();
    j["used"] = mem.GetTotalPhysical() - mem.GetAvailablePhysical();
    return j;
}

nlohmann::json GpuStatus(ipc::IPCClient& ipc, bool useIpc) {
    nlohmann::json j;
    if (useIpc) {
        j["name"]  = ipc.ReadString("gpu/0/name").value_or("");
        j["usage"] = ipc.ReadFloat("gpu/0/usage").value_or(0.0);
        j["memory"] = ipc.ReadUInt64("gpu/0/memory").value_or(0);
        j["temperature"] = ipc.ReadFloat("gpu/0/temperature").value_or(0.0);
        return j;
    }
    const std::vector<GpuInfo::GpuData>* gpus = nullptr;
    std::unique_ptr<GpuInfo> owned;
#ifdef _WIN32
    if (!g_wmi) return j;
    owned = std::make_unique<GpuInfo>(*g_wmi);
    gpus = &owned->GetGpuData();
#else
    owned = std::make_unique<GpuInfo>();
    gpus = &owned->GetGpuData();
#endif
    if (!gpus->empty()) {
        j["name"] = WinUtils::WstringToUtf8((*gpus)[0].name);
        j["usage"] = (*gpus)[0].usage;
        j["memory"] = (*gpus)[0].dedicatedMemory;
    }
    j["temperature"] = FindSensorValue(TemperatureWrapper::GetTemperatures(), "GPU", "gpu");
    return j;
}

nlohmann::json DiskHealth(ipc::IPCClient& ipc, bool useIpc) {
    nlohmann::json j;
    if (useIpc) {
        for (int i = 0; i < 8; i++) {
            auto label = ipc.ReadString("disk/" + std::to_string(i) + "/label");
            if (!label || label->empty()) continue;
            nlohmann::json dv;
            dv["label"] = *label;
            dv["fs"]    = ipc.ReadString("disk/" + std::to_string(i) + "/fs").value_or("");
            dv["total"] = ipc.ReadUInt64("disk/" + std::to_string(i) + "/total").value_or(0);
            dv["used"]  = ipc.ReadUInt64("disk/" + std::to_string(i) + "/used").value_or(0);
            j["volumes"].push_back(dv);
        }
        for (int i = 0; i < 8; i++) {
            auto model = ipc.ReadString("phys/" + std::to_string(i) + "/model");
            if (!model || model->empty()) continue;
            nlohmann::json pj;
            pj["model"] = *model;
            pj["capacity"] = ipc.ReadUInt64("phys/" + std::to_string(i) + "/capacity").value_or(0);
            pj["smart"] = ipc.ReadBool("phys/" + std::to_string(i) + "/smartSupported").value_or(false);
            j["physical"].push_back(pj);
        }
        return j;
    }
    DiskInfo disk;
    for (const auto& v : disk.GetDisks()) {
        nlohmann::json dv;
        dv["label"] = v.label;
        dv["fs"] = v.fileSystem;
        dv["total"] = v.totalSize;
        dv["used"] = v.usedSpace;
        j["volumes"].push_back(dv);
    }
#ifdef _WIN32
    if (g_wmi) {
        SystemInfo sysInfo;
        DiskInfo::CollectPhysicalDiskInfo(*g_wmi, sysInfo);
        for (const auto& p : sysInfo.physicalDisks) {
            nlohmann::json pj;
            pj["model"] = WinUtils::WstringToUtf8(std::wstring(p.model));
            pj["capacity"] = p.capacity;
            pj["smart"] = p.smartSupported;
            j["physical"].push_back(pj);
        }
    }
#endif
    return j;
}

nlohmann::json BatteryStatus(ipc::IPCClient& ipc, bool useIpc) {
    nlohmann::json j;
    if (useIpc) {
        j["percent"]  = ipc.ReadInt32("battery/percent").value_or(-1);
        j["acOnline"] = ipc.ReadBool("battery/acOnline").value_or(false);
        return j;
    }
    PowerInfo power;
    power.Detect();
    j["acOnline"] = power.acOnline;
    j["percent"] = !power.batteries.empty() ? (int)power.batteries[0].chargePercent : -1;
    return j;
}

nlohmann::json NetworkStatus(ipc::IPCClient& ipc, bool useIpc) {
    nlohmann::json j;
    if (useIpc) {
        for (int i = 0; i < 4; i++) {
            auto name = ipc.ReadString("net/" + std::to_string(i) + "/name");
            if (!name || name->empty()) continue;
            nlohmann::json na;
            na["name"] = *name;
            na["ip"]   = ipc.ReadString("net/" + std::to_string(i) + "/ip").value_or("");
            na["mac"]  = ipc.ReadString("net/" + std::to_string(i) + "/mac").value_or("");
            na["macCurrent"] = ipc.ReadString("net/" + std::to_string(i) + "/macCurrent").value_or("");
            na["type"] = ipc.ReadString("net/" + std::to_string(i) + "/type").value_or("");
            na["speed"] = ipc.ReadUInt64("net/" + std::to_string(i) + "/speed").value_or(0);
            na["downloadSpeed"] = ipc.ReadUInt64("net/" + std::to_string(i) + "/downloadSpeed").value_or(0);
            na["uploadSpeed"]   = ipc.ReadUInt64("net/" + std::to_string(i) + "/uploadSpeed").value_or(0);
            j["adapters"].push_back(na);
        }
        return j;
    }
#ifdef _WIN32
    if (!g_wmi) return j;
    NetworkAdapter net(*g_wmi);
#else
    NetworkAdapter net;
#endif
    for (const auto& a : net.GetAdapters()) {
        if (a.ip.empty()) continue;
        nlohmann::json na;
        na["name"] = a.name;
        na["ip"] = a.ip;
        na["mac"] = a.mac;
        na["macCurrent"] = a.currentMac;
        na["type"] = a.adapterType;
        na["speed"] = a.speed;
        na["downloadSpeed"] = a.downloadSpeed;
        na["uploadSpeed"] = a.uploadSpeed;
        j["adapters"].push_back(na);
    }
    return j;
}

nlohmann::json Temperatures(ipc::IPCClient& ipc, bool useIpc) {
    nlohmann::json j;
    if (useIpc) {
        // sensors/json is the whole array; a malformed payload is dropped
        // rather than reshaped, so consumers never see a wrong schema.
        const std::string raw = ipc.ReadString("sensors/json").value_or("");
        if (!raw.empty()) {
            auto parsed = nlohmann::json::parse(raw, nullptr, false);
            if (!parsed.is_discarded() && parsed.is_array()) {
                j["sensors"] = std::move(parsed);
            }
        }
        return j;
    }
    for (const auto& [name, value] : TemperatureWrapper::GetTemperatures()) {
        if (!std::isfinite(value)) continue;
        j["sensors"].push_back({{"name", name}, {"value", value}});
    }
    return j;
}

nlohmann::json SystemSummary(ipc::IPCClient& ipc, bool useIpc) {
    nlohmann::json j;
    if (useIpc) {
        j["os"] = ipc.ReadString("os/version").value_or("");
        j["cpu"] = ipc.ReadString("cpu/name").value_or("");
        j["cores"] = ipc.ReadInt32("cpu/cores/physical").value_or(0);
        j["memoryTotal"] = ipc.ReadUInt64("memory/total").value_or(0);
        return j;
    }
    OSInfo os; CpuInfo cpu; MemoryInfo mem;
    j["os"] = os.GetVersion();
    j["cpu"] = cpu.GetName();
    j["cores"] = cpu.GetTotalCores();
    j["memoryTotal"] = mem.GetTotalPhysical();
    return j;
}

nlohmann::json Fans(ipc::IPCClient& ipc, bool useIpc) {
    nlohmann::json j;
    if (!useIpc) {
        // No fan API exists outside the collector: SMCTemp / IOReport keys are
        // behind the running sampler, so there is nothing to fall back to.
        throw std::runtime_error("fan speeds require the running collector (IPC unavailable)");
    }
    const int count = ipc.ReadInt32("fan/count").value_or(0);
    j["count"] = count;
    j["fans"] = nlohmann::json::array();
    for (int i = 0; i < count && i < 6; ++i) {
        const std::string base = "fan/" + std::to_string(i) + "/";
        nlohmann::json f;
        f["index"] = i;
        f["name"] = ipc.ReadString(base + "name").value_or("");
        f["rpm"] = ipc.ReadFloat(base + "rpm").value_or(0.0);
        j["fans"].push_back(std::move(f));
    }
    return j;
}

nlohmann::json Processes(ipc::IPCClient& ipc, bool useIpc, const nlohmann::json& args) {
    if (!useIpc) {
        throw std::runtime_error("process list requires the running collector (IPC unavailable)");
    }
    const std::string raw = ipc.ReadString("proc/json").value_or("");
    if (raw.empty()) return {{"processes", nlohmann::json::array()}};

    auto parsed = nlohmann::json::parse(raw, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_array()) {
        throw std::runtime_error("proc/json is malformed");
    }

    const std::string sort = args.value("sort", "cpu");
    int limit = args.value("limit", 20);
    if (limit < 1) limit = 1;
    if (limit > 100) limit = 100;

    const char* key = "cpu";
    if (sort == "memory" || sort == "mem") key = "mem";
    else if (sort != "cpu") throw std::runtime_error("sort must be cpu or memory");

    std::vector<nlohmann::json> rows;
    rows.reserve(parsed.size());
    for (auto& p : parsed) rows.push_back(std::move(p));
    std::stable_sort(rows.begin(), rows.end(), [key](const nlohmann::json& a, const nlohmann::json& b) {
        return a.value(key, 0.0) > b.value(key, 0.0);
    });
    if (static_cast<int>(rows.size()) > limit) rows.resize(static_cast<size_t>(limit));

    nlohmann::json j;
    j["sort"] = sort;
    j["count"] = rows.size();
    j["processes"] = nlohmann::json::array();
    for (auto& p : rows) j["processes"].push_back(std::move(p));
    return j;
}

nlohmann::json Overview(ipc::IPCClient& ipc, bool useIpc) {
    const nlohmann::json cpu = CpuStatus(ipc, useIpc);
    const nlohmann::json mem = MemoryStatus(ipc, useIpc);
    const nlohmann::json gpu = GpuStatus(ipc, useIpc);
    const nlohmann::json sys = SystemSummary(ipc, useIpc);

    nlohmann::json j;
    j["os"] = sys.value("os", "");
    j["cpu"] = {{"name", cpu.value("name", "")}, {"usage", cpu.value("usage", 0.0)}};
    j["memory"] = {
        {"usedBytes",  mem.value("used", 0ULL)},
        {"totalBytes", mem.value("total", 0ULL)},
        {"availableBytes", mem.value("available", 0ULL)},
    };
    j["gpu"] = {{"usage", gpu.value("usage", 0.0)}};

    uint64_t down = 0, up = 0;
    if (useIpc) {
        for (int i = 0; i < 4; ++i) {
            const std::string base = "net/" + std::to_string(i) + "/";
            if (!ipc.HasField(base + "name")) continue;
            down += ipc.ReadUInt64(base + "downloadSpeed").value_or(0);
            up   += ipc.ReadUInt64(base + "uploadSpeed").value_or(0);
        }
    } else {
        for (const auto& adapter : NetworkStatus(ipc, false)["adapters"]) {
            down += adapter.value("downloadSpeed", 0ULL);
            up   += adapter.value("uploadSpeed", 0ULL);
        }
    }
    j["network"] = {{"downloadBytesPerSec", down}, {"uploadBytesPerSec", up}};

    if (useIpc) {
        j["uptimeSeconds"] = ipc.ReadUInt64("system/uptime").value_or(0);
        j["processCount"]  = ipc.ReadInt32("system/processCount").value_or(0);
        j["loadAvg"] = {
            ipc.ReadFloat("system/loadAvg1").value_or(0.0),
            ipc.ReadFloat("system/loadAvg5").value_or(0.0),
            ipc.ReadFloat("system/loadAvg15").value_or(0.0),
        };
        j["fans"] = {{"count", ipc.ReadInt32("fan/count").value_or(0)}};
    }
    return j;
}

}  // namespace

void RegisterStandardTools(MCPServer& server, ipc::IPCClient& ipc, bool useIpc) {
    g_ipc = &ipc;
    g_useIpc.store(useIpc, std::memory_order_release);
    g_lastSeq.store(ipc.WriteSequence(), std::memory_order_release);
    g_lastSeqChangeMs.store(NowMs(), std::memory_order_release);
    StartCollectorProbe();

    const nlohmann::json noArgs = {
        {"type", "object"},
        {"properties", nlohmann::json::object()},
        {"additionalProperties", false},
    };
    const nlohmann::json processSchema = {
        {"type", "object"},
        {"properties", {
            {"limit", {
                {"type", "integer"}, {"minimum", 1}, {"maximum", 100}, {"default", 20},
                {"description", "Maximum number of processes to return."},
            }},
            {"sort", {
                {"type", "string"}, {"enum", {"cpu", "memory"}}, {"default", "cpu"},
                {"description", "Rank processes by CPU percent or resident memory."},
            }},
        }},
        {"additionalProperties", false},
    };

    server.RegisterTool("get_cpu_status",
        "CPU model, core topology (performance/efficiency), overall usage in percent, "
        "frequency in MHz and per-core load. Values are instantaneous samples.",
        noArgs, true, [&ipc](const nlohmann::json&) {
            return Dispatch("cpu", [&](bool u) { return CpuStatus(ipc, u); });
        });

    server.RegisterTool("get_memory",
        "Physical memory in bytes: total, available, used, and the macOS compressed "
        "segment when the collector reports it.",
        noArgs, true, [&ipc](const nlohmann::json&) {
            return Dispatch("memory", [&](bool u) { return MemoryStatus(ipc, u); });
        });

    server.RegisterTool("get_gpu_status",
        "GPU adapters with name, vendor, usage in percent, VRAM in bytes and temperature "
        "in degrees Celsius when available.",
        noArgs, true, [&ipc](const nlohmann::json&) {
            return Dispatch("gpu", [&](bool u) { return GpuStatus(ipc, u); });
        });

    server.RegisterTool("get_disk_health",
        "Logical volumes (capacity, free space, filesystem) plus physical disks and their "
        "SMART health. SMART requires administrator/root; without it the physical list is empty.",
        noArgs, true, [&ipc](const nlohmann::json&) {
            return Dispatch("disks", [&](bool u) { return DiskHealth(ipc, u); });
        });

    server.RegisterTool("get_battery_info",
        "Battery charge in percent, AC state, cycle count, design/max capacity in mAh, "
        "health percent, temperature in degrees Celsius, and charge/discharge wattage.",
        noArgs, true, [&ipc](const nlohmann::json&) {
            return Dispatch("battery", [&](bool u) { return BatteryStatus(ipc, u); });
        });

    server.RegisterTool("get_network_info",
        "Network adapters with IP, MAC, link type, link speed and current download/upload "
        "throughput in bytes per second.",
        noArgs, true, [&ipc](const nlohmann::json&) {
            return Dispatch("network", [&](bool u) { return NetworkStatus(ipc, u); });
        });

    server.RegisterTool("get_temperatures",
        "Every readable temperature sensor, in degrees Celsius; includes CPU/GPU package "
        "probes and per-core sensors where the platform exposes them.",
        noArgs, true, [&ipc](const nlohmann::json&) {
            return Dispatch("temperatures", [&](bool u) { return Temperatures(ipc, u); });
        });

    server.RegisterTool("get_system_info",
        "OS version, CPU model, core count and total physical memory in bytes.",
        noArgs, true, [&ipc](const nlohmann::json&) {
            return Dispatch("system", [&](bool u) { return SystemSummary(ipc, u); });
        });

    server.RegisterTool("get_processes",
        "Top processes ranked by CPU percent or resident memory, with pid, name, "
        "resident memory in bytes and CPU percent. Requires the running collector; "
        "the list is the collector's own top sample, not a full process table.",
        processSchema, true,
        [&ipc](const nlohmann::json& args) {
            return Dispatch("processes:" + args.dump(),
                            [&](bool u) { return Processes(ipc, u, args); });
        });

    server.RegisterTool("get_fans",
        "Fan count and per-fan name plus current speed in RPM. Machines without fans "
        "(for example MacBook Air) report count 0.",
        noArgs, true, [&ipc](const nlohmann::json&) {
            return Dispatch("fans", [&](bool u) { return Fans(ipc, u); });
        });

    server.RegisterTool("get_system_overview",
        "One-call summary: OS, uptime in seconds, process count, load average (1/5/15), "
        "CPU usage percent, memory used/total bytes, GPU usage percent, aggregate network "
        "throughput in bytes per second, and fan count. Use get_temperatures for sensors.",
        noArgs, true, [&ipc](const nlohmann::json&) {
            return Dispatch("overview", [&](bool u) { return Overview(ipc, u); });
        });
}

bool InitializeStandardReaders() {
#ifdef _WIN32
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (hr == RPC_E_CHANGED_MODE) hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_comInitialized = SUCCEEDED(hr);
    try {
        auto candidate = std::make_shared<WmiManager>();
        if (candidate->IsInitialized()) {
            g_wmi = std::move(candidate);
        } else {
            Logger::Warn("MCP: WMI unavailable, disk/network/GPU reads return IPC values only");
        }
    } catch (...) {
        Logger::Warn("MCP: WMI initialization threw");
    }
#endif
    TemperatureWrapper::Initialize();
    return true;
}

void ShutdownStandardReaders() {
    StopCollectorProbe();
    TemperatureWrapper::Cleanup();
#ifdef _WIN32
    g_wmi.reset();
    if (g_comInitialized) {
        CoUninitialize();
        g_comInitialized = false;
    }
#endif
}

}  // namespace mcp
}  // namespace tcmt
