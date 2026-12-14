// ModuleCoordinator_io.cpp — Disk and Network collector thread loops
#include "ModuleCoordinator.h"
#include "disk/DiskInfo.h"
#include "network/NetworkAdapter.h"
#include "Utils/Logger.h"
#include "Utils/ThreadName.h"

#ifdef TCMT_WINDOWS
#include "Utils/WMIManager.h"
#endif

#ifdef TCMT_LINUX
#endif

// ============================================================================
// DiskLoop — 5-second cadence
//   Each cycle: create DiskInfo, call GetDisks(), lock and copy to data_.
// ============================================================================
void ModuleCoordinator::DiskLoop(tcmt::compat::StopToken st) {
    tcmt::SetCurrentThreadName("collect-disk");
    Logger::Debug("DiskLoop: started");

    while (!st.stop_requested()) {
        try {
            DiskInfo diskInfo;
            diskInfo.Refresh();
            auto disks = diskInfo.GetDisks();

#ifdef TCMT_LINUX
            // CollectSmartData (called every 60 s from the entry point) reads
            // the latest /proc/diskstats delta. Sampling here every 5 s keeps
            // that delta short instead of averaging over a minute.
            (void)tcmt::linux::SampleDiskStats();
#endif

            {
                std::lock_guard<std::mutex> lock(data_.diskMutex);
                data_.disks = std::move(disks);
            }
        } catch (const std::exception& e) {
            Logger::Error("DiskLoop exception: " + std::string(e.what()));
        } catch (...) {
            Logger::Error("DiskLoop: unknown exception");
        }

        data_.readyMask.fetch_or(kReadyDisk, std::memory_order_relaxed);

        // Skip sleep if a system event triggered a re-scan；平时 10× 采样基周期，下限 2000ms
        if (!data_.diskDirty.exchange(false)) {
            SleepFor(st, ScaledSampleIntervalMs(data_, 10, 2000));
        }
    }

    Logger::Debug("DiskLoop: exited");
}

// ============================================================================
// NetworkLoop — 1-second cadence
//   Each cycle: create NetworkAdapter, call GetAdapters(), filter to connected
//   adapters (max 4), lock and copy into data_.
//
//   Platform note:
//     Windows: NetworkAdapter needs a WmiManager ref. A static WmiManager is
//              used inside the loop so COM/WMI is initialized once.
//     macOS:   NetworkAdapter() default constructor is fine.
// ============================================================================
void ModuleCoordinator::NetworkLoop(tcmt::compat::StopToken st) {
    tcmt::SetCurrentThreadName("collect-net");
    Logger::Debug("NetworkLoop: started");

    while (!st.stop_requested()) {
        try {
#ifdef TCMT_WINDOWS
            // Static WmiManager ensures COM/WMI is initialised only once
            static WmiManager wmi;
            NetworkAdapter adapter(wmi);
#else
            NetworkAdapter adapter;
#endif
            const auto& adapters = adapter.GetAdapters();

            {
                std::lock_guard<std::mutex> lock(data_.netMutex);
                data_.adapters.clear();
                data_.adapters.reserve((std::min)(adapters.size(), size_t{4}));

                int count = 0;
                for (const auto& a : adapters) {
                    // Skip adapters without an IP (not connected)
                    if (a.ip.empty()) continue;
                    if (count >= 4) break;

                    ModuleData::NetSlot ns;
                    ns.name  = a.name;
                    ns.description = a.description;
                    ns.ip    = a.ip;
                    ns.mac   = a.mac;
#ifdef TCMT_MACOS
                    // macOS 取不到当前链路地址（系统按"责任进程"的签名状态限制），保持为空。
                    // 不拿硬件地址冒充 —— 那两个值其实是不同的，只是我们读不到。
                    ns.currentMac = a.currentMac;
#else
                    // Windows / Linux 上本就相同，没填就与硬件地址同值
                    ns.currentMac = a.currentMac.empty() ? a.mac : a.currentMac;
#endif
                    ns.type  = a.adapterType;
                    ns.speed = a.speed;
                    ns.dl    = a.downloadSpeed;
                    ns.ul    = a.uploadSpeed;

                    data_.adapters.push_back(std::move(ns));
                    ++count;
                }
            }
        } catch (const std::exception& e) {
            Logger::Error("NetworkLoop exception: " + std::string(e.what()));
        } catch (...) {
            Logger::Error("NetworkLoop: unknown exception");
        }

        data_.readyMask.fetch_or(kReadyNetwork, std::memory_order_relaxed);

        // Skip sleep if a system/ETW event triggered a re-scan；平时 2× 采样基周期，下限 500ms
        if (!data_.networkDirty.exchange(false)) {
            SleepFor(st, ScaledSampleIntervalMs(data_, 2, 500));
        }
    }

    Logger::Debug("NetworkLoop: exited");
}
