# TCMT-M System and Hardware API Reference

> **Source review date:** 2026-12-10  
> **Project version:** 0.0.80 (ALPHA)

## Scope and Conventions

- This document describes operating-system and hardware interfaces used by the collectors under `src/core`. It is not an exhaustive list of every API exposed by TCMT.
- Coverage includes CPU, memory, temperature, fan, power, GPU, storage, network, Wi-Fi, Bluetooth, battery, display, USB, and process information.
- TCMT's internal IPC, MCP, and server telemetry interfaces are outside the scope of this document.
- API availability depends on the platform, hardware, drivers, permissions, operating-system version, and optional dependencies. Some values may be unavailable even when the corresponding collector is implemented.
- Source-level implementation, build-system integration, runtime availability, and hardware verification are separate concerns. The presence of implementation code does not by itself establish that a feature is integrated into every platform build or verified on physical hardware.
- Windows and macOS are the primary development targets. Linux has platform-specific collector implementations, but its development and physical-device verification priority is low.
- This document reflects the source tree at the review date. Update it when collector implementations or platform build configurations change.

---

# macOS

## 1. System Identification and Hardware Model

**Source files:** `OSInfo.cpp`, `BoardInfo.cpp`, `CpuInfo.cpp`, `main_mac.cpp`

- `sysctlbyname`:
  - `kern.osproductversion`
  - `kern.osrelease`
  - `hw.model`
  - `machdep.cpu.vendor`
  - `machdep.cpu.brand_string`
  - `hw.machine`
  - `hw.hypervisor`
  - `hw.memsize`
- IOKit:
  - `IOServiceGetMatchingService`
  - `IORegistryEntryCreateCFProperty("model")`
  - Used to retrieve available motherboard or system model information.
- `kern.boottime` is used to obtain the system boot time and calculate uptime.

## 2. CPU Utilization, Core Count, and Frequency

**Source files:** `CpuInfo.cpp`, `ModuleCoordinator_cpu.cpp`

- Mach interfaces:
  - `mach_host_self`
  - `host_statistics` with `HOST_CPU_LOAD_INFO`
  - `host_processor_info` with `PROCESSOR_CPU_LOAD_INFO`
  - Used to retrieve aggregate and per-core CPU utilization.
- `sysctlbyname`:
  - `hw.physicalcpu`
  - `hw.logicalcpu`
  - `hw.performancecores`
  - `hw.perflevel0.logicalcpu`
  - `hw.perflevel1.logicalcpu`
  - `hw.cpufrequency`
  - `hw.cpufrequency_min`
  - `hw.cpufrequency_max`

Availability of individual frequency and performance-level properties depends on the processor and macOS version.

## 3. Memory and Swap

**Source files:** `MemoryInfo.cpp`, `ModuleCoordinator_cpu.cpp`

- `host_statistics64` with `HOST_VM_INFO64` / `vm_statistics64`:
  - Physical memory statistics.
  - Available memory information.
  - Compressed memory.
- `sysctlbyname("hw.memsize")` retrieves physical memory capacity.
- `sysctlbyname("vm.swapusage")` retrieves swap usage information.

## 4. Temperature

**Source files:** `TemperatureWrapper.cpp`, `tcmt_sensor_helper.c`

- AppleSMC:
  - `IOServiceMatching("AppleSMC")`
  - `IOServiceOpen`
  - `IOConnectCallStructMethod`, selector 5
  - Reads temperature values through SMC keys.
  - Available keys may cover CPU, GPU, memory, battery, motherboard, SSD, and ambient sensors. Actual sensor availability varies by model.
- IOKit HID:
  - `IOHIDEventService`
  - `IORegistryEntryCreateCFProperty("Temperature")`
  - Provides an additional source for some temperature readings.
- `powermetrics`:
  - Invoked with `--samplers thermal -i N -n 1`.
  - Used as an additional temperature source.
  - Results are cached by a background thread.
  - Access may require elevated privileges.
- A privileged helper provides an additional AppleSMC access path.

## 5. Fan Speed

**Source file:** `FanSpeed.mm`

- Intel Mac:
  - Uses AppleSMC through `IOServiceMatching`, `IOServiceOpen`, and `IOConnectCallStructMethod`.
  - Reads `FNum` and `F{n}Ac` to obtain fan count and fan speed.
- Apple silicon:
  - The current implementation does not provide a general fan RPM-reading path for Apple silicon systems.
  - A missing fan reading must not be interpreted as proof that the device has no physical fan.
- Fan availability is hardware-dependent. Some MacBook Air models are fanless, while other Mac models have active cooling.

## 6. Power Consumption and Frequency

**Source files:** `PowerMonitor_mac.mm`, `TemperatureWrapper.cpp`

- Apple silicon power and frequency monitoring primarily uses the private IOReport framework.
- The implementation dynamically loads `/usr/lib/libIOReport.dylib` using `dlopen` and `dlsym`.
- Dynamically resolved functions include:
  - `IOReportCopyChannelsInGroup`
  - `IOReportCreateSubscription`
  - `IOReportCreateSamples`
  - `IOReportCreateSamplesDelta`
- Relevant channel groups include:
  - `Energy Model`
  - `CPU Stats`
  - `GPU Stats`
- The implementation also reads state residency information.
- IOKit `pmgr` properties are used to obtain available DVFS frequency tables.
- macOS versions and system configurations may restrict access to IOReport energy data. The implementation can fall back to `powermetrics`.
- For restricted cases on macOS 27 and later, `tcmt-powerd` can provide an additional data path.
- `powermetrics` is also used as a supplementary source for CPU, GPU, and ANE power information.
- CPU frequency information can additionally be obtained through sysctl properties such as `hw.cpufrequency`.

These interfaces are dependent on system version, hardware, and privilege requirements. They should not be interpreted as guaranteed access to every power metric on every Mac.

## 7. GPU

**Source file:** `GpuInfo.cpp`

- IOKit enumerates `IOAccelerator` services.
- If no suitable result is found, enumeration falls back to `IOGraphics`.
- `IORegistryEntryCreateCFProperty` reads available properties, including:
  - `model`
  - `IOName`
  - `VRAM,mb`
  - `VRAM`
  - `PerformanceStatistics`, including `Device Utilization %` where available.
- `hw.machine` and `hw.memsize` are used to identify Apple silicon systems and estimate unified memory capacity.
- `DetectGpusViaMetal` is a historical function name. The current enumeration path uses IOKit and does not call the Metal API.

## 8. Storage and SMART

**Source files:** `DiskInfo.cpp`, `SmartReader_mac.mm`

- `statfs`, `getfsstat`, and `readdir`:
  - Volume capacity.
  - Mounted filesystem information.
  - Directory enumeration.
- IOKit:
  - `IOServiceGetMatchingService`
  - `IORegistryEntryGetParentIterator`
  - Used to locate physical storage devices and retrieve available SMART information.

SMART availability depends on the storage device, controller, and connection type.

## 9. Network and Wi-Fi

**Source files:** `NetworkAdapter.cpp`, `WiFiInfo.mm`

- `getifaddrs` and `sysctl`:
  - Network interfaces.
  - Interface addresses.
  - Routing and network statistics.
- CoreWLAN:
  - `CWWiFiClient`
  - `CWInterface`
  - `CWChannel`
  - `CWSecurity`
  - Used to retrieve SSID, BSSID, RSSI, noise, channel, and connection rate where available.
- CoreLocation:
  - `CLLocationManager`
  - Handles location authorization required by macOS for access to certain Wi-Fi information.
- SSID retrieval requires launching the application from its `.app` bundle. Running the executable directly may not provide the required application context or permissions.

## 10. Bluetooth

**Source file:** `BluetoothInfo.mm`

- `IOBluetoothHostController` retrieves Bluetooth controller state.
- `IOBluetoothDevice` and `pairedDevices` provide information about paired devices and their connection states.
- Periodic collection does not call `IOBluetoothDeviceInquiry` and does not actively scan for nearby devices.

## 11. Battery and Power Supply

**Source files:** `PowerInfo.cpp`, `BatteryHealth.mm`

- IOPowerSources:
  - `IOPSCopyPowerSourcesInfo`
  - `IOPSCopyPowerSourcesList`
  - `IOPSGetPowerSourceDescription`
  - Retrieves power source information, battery level, and charging state.
- IOKit `AppleSmartBattery`:
  - `IOServiceMatching`
  - `IOServiceGetMatchingService`
  - `IORegistryEntryCreateCFProperties`
  - Retrieves available cycle count, capacity, health, voltage, current, temperature, and adapter information.

## 12. Display

**Source file:** `DisplayInfo.mm`

- AppKit `NSScreen` provides display and resolution information.
- CoreGraphics:
  - `CGDisplayCopyDisplayMode`
  - `CGDisplayModeGetRefreshRate`
  - `CGDisplayModeRelease`
  - `CGDisplayIsBuiltin`
  - Retrieves refresh rate and built-in display status.

## 13. USB

**Source file:** `UsbInfo.cpp`

- IOKit enumerates `IOUSBHostDevice`, with a fallback to `IOUSBDevice` where necessary.
- `IOServiceGetMatchingServices` and `IORegistryEntryCreateCFProperties` retrieve available device properties, including:
  - Product name.
  - Manufacturer.
  - Serial number.
  - `idVendor`.
  - `idProduct`.
  - `bcdUSB`.
  - Maximum power and power-related properties.

## 14. Processes

**Source file:** `ProcessTop.mm`

- libproc:
  - `proc_listallpids` enumerates processes.
  - `proc_pidinfo` with `PROC_PIDTASKINFO` retrieves per-process CPU time and memory information.
  - `proc_pidinfo` with `PROC_PIDTBSDINFO` retrieves additional process information.

## 15. System Events and Thermal State

**Source files:** `SystemEventMonitor.cpp`, `DeviceChangeNotifier.h`

- IOPowerSources:
  - `IOPSNotificationCreateRunLoopSource`
  - `IOPSKeys`
  - Monitors power and battery changes.
- DiskArbitration:
  - `DASessionCreate`
  - `DARegisterDiskAppearedCallback`
  - `DARegisterDiskDisappearedCallback`
  - `DASessionScheduleWithRunLoop`
  - Monitors disk appearance and disappearance.
- IOKit:
  - `IONotificationPortCreate`
  - `IOServiceAddMatchingNotification`
  - Monitors USB and Bluetooth device changes.
  - `IORegistryEntryFromPath("IODeviceTree:/")` is used for related system-event information.
- `NSProcessInfo.thermalState` retrieves the system thermal pressure state.

---

# Windows

## 1. WMI and COM

**Source files:** `WMIManager.cpp` and the CPU, memory, GPU, storage, network, power, and motherboard collectors.

- COM interfaces:
  - `CoInitializeEx`
  - `CoCreateInstance`
  - `CoSetProxyBlanket`
  - `CoUninitialize`
  - `VariantInit`
- WMI object chain:
  - `IWbemLocator`
  - `IWbemServices`
  - `IWbemClassObject`
- WMI classes used by the collectors include:
  - `Win32_Processor`
  - `Win32_PhysicalMemory`
  - `Win32_VideoController`
  - `Win32_NetworkAdapter`
  - `Win32_DiskDrive`
  - `Win32_DiskPartition`
  - `Win32_DiskDriveToDiskPartition`
  - `Win32_LogicalDiskToPartition`
  - `Win32_Battery`
  - `Win32_BaseBoard`
  - `Win32_BIOS`
  - `Win32_ComputerSystemProduct`
  - `Win32_SystemEnclosure`
- Some collectors, including `MemoryInfo.cpp`, create their own COM/WMI sessions instead of routing every query through `WMIManager`.

## 2. Performance Data Helper (PDH)

**Source file:** `CpuInfo.cpp`

- `PdhOpenQuery`
- `PdhAddEnglishCounter`
- `PdhCollectQueryData`
- `PdhGetFormattedCounterValue`
- `PdhCloseQuery`
- Counters include:
  - `\Processor(_Total)\% Processor Time`
  - `\Processor Information(0,0)\% Processor Performance`
  - A `Processor Information` counter associated with the first E-core, where available.
- Used for CPU utilization and real-time frequency estimation based on performance counters.

## 3. Win32, Registry, and Process Information

**Source files:** `CpuInfo.cpp`, `MemoryInfo.cpp`, `ProcessMonitor.cpp`, `DiskInfo.cpp`, `OSInfo.cpp`, `TimeUtils.cpp`

- Memory:
  - `GlobalMemoryStatusEx`
- CPU:
  - `GetSystemInfo`
  - `GetLogicalProcessorInformationEx`
- Processes:
  - Dynamically loads `NtQuerySystemInformation` from `ntdll.dll`.
  - Uses `SystemProcessInformation` to enumerate processes and retrieve CPU time, working set, thread information, and related data.
  - `OpenProcess`, `OpenProcessToken`, `GetTokenInformation`, and `LookupAccountSidW` provide additional process user information.
  - The current implementation no longer uses Toolhelp32 for process enumeration.
- Storage:
  - `GetDriveTypeW`
  - `GetVolumeInformation`
  - `GetDiskFreeSpaceEx`
  - SMART/NVMe access uses `CreateFileW("\\\\.\\PhysicalDriveN")` and `DeviceIoControl`.
- Operating system and registry:
  - Dynamically loads `RtlGetVersion` from `ntdll.dll`.
  - `RegOpenKeyEx` and `RegQueryValueEx` retrieve processor information.
- Uptime:
  - `GetTickCount64`

## 4. Network and Wi-Fi

**Source files:** `NetworkAdapter.cpp`, `WiFiInfo_wlan.c`

- IP Helper:
  - `GetAdaptersAddresses`
  - `GetIfTable2`
- WLAN API:
  - `WlanOpenHandle`
  - `WlanEnumInterfaces`
  - `WlanQueryInterface`
  - `WlanCloseHandle`
  - `WlanFreeMemory`

## 5. Bluetooth and Device Enumeration

**Source files:** `BluetoothInfo.cpp`, `UsbInfo.cpp`, `DeviceChangeNotifier.h`

- Bluetooth API:
  - `BluetoothFindFirstRadio`
  - `BluetoothFindNextRadio`
  - `BluetoothGetRadioInfo`
  - `BluetoothFindFirstDevice`
  - `BluetoothFindNextDevice`
  - Corresponding close functions.
- Periodic collection enumerates connected devices and does not actively perform nearby-device discovery.
- SetupAPI:
  - `SetupDiGetClassDevs`
  - `SetupDiEnumDeviceInfo`
  - `SetupDiGetDeviceInstanceId`
  - `SetupDiGetDeviceRegistryProperty`
  - `SetupDiOpenDevRegKey`
  - `SetupDiDestroyDeviceInfoList`
- CfgMgr32:
  - `CM_Get*` device-information interfaces.
  - `CM_Register_Notification` is dynamically loaded to monitor USB and Bluetooth device changes.
  - Polling is used as a fallback on older systems.

## 6. Power, Battery, and CPU Package Power

**Source files:** `PowerInfo.cpp`, `CpuPowerReader.cpp`

- `GetSystemPowerStatus` retrieves AC and battery status.
- Power API:
  - `PowerGetActiveScheme`
  - `PowerReadFriendlyName`
  - Retrieves the active power plan.
- WMI `Win32_Battery` provides basic battery properties.
- Battery device interfaces:
  - SetupAPI enumerates battery devices.
  - `CreateFile` opens the device.
  - `DeviceIoControl` sends:
    - `IOCTL_BATTERY_QUERY_TAG`
    - `IOCTL_BATTERY_QUERY_INFORMATION`
    - `IOCTL_BATTERY_QUERY_STATUS`
  - Provides additional device-reported capacity, voltage, and cycle-count information where available.
- Intel CPU package power:
  - PawnIO loads the `INTEL_MSR` module.
  - Reads the RAPL energy-unit MSR `0x606` and package-energy MSR `0x611`.
  - Power is calculated from the difference between energy-counter readings over time.

## 7. Temperature

**Source files:** `TemperatureWrapper.cpp`, `AcpiThermalZoneReader.cpp`

- PawnIO-based sensor paths support available hardware interfaces, including:
  - Intel MSR.
  - AMD SMU.
  - DDR5 SPD Hub / LM75.
  - NCT6798D and related Super I/O sensors.
- WMI `ROOT\\WMI` class `MSAcpi_ThermalZoneTemperature` retrieves ACPI thermal-zone readings.
- ACPI thermal-zone results are cached for 30 seconds. Queries may be unavailable on some systems or under certain permission configurations.

Actual sensor coverage depends on the motherboard, processor, memory modules, firmware, and available drivers.

## 8. GPU

**Source file:** `GpuInfo.cpp`

- NVML:
  - Dynamically loads `nvml.dll`.
  - Uses functions including:
    - `nvmlInit`
    - `nvmlShutdown`
    - `nvmlDeviceGetCount`
    - `nvmlDeviceGetHandleByIndex_v2`
    - `nvmlDeviceGetMemoryInfo`
    - `nvmlDeviceGetUtilizationRates`
    - `nvmlDeviceGetTemperature`
    - `nvmlDeviceGetFanSpeed`
    - `nvmlDeviceGetFanSpeed_v2`
    - `nvmlDeviceGetClockInfo`
    - `nvmlDeviceGetCudaComputeCapability`
    - `nvmlDeviceGetPowerUsage`
    - `nvmlDeviceGetEnforcedPowerLimit`
- NVAPI:
  - Dynamically loads `nvapi64.dll`.
  - Uses `nvapi_QueryInterface` to resolve:
    - `NVAPI_Initialize`
    - `NVAPI_EnumPhysicalGPUs`
    - `NVAPI_GPU_GetCoolerSettings`
    - `NVAPI_GPU_ClientFanCoolersGetStatus`
- DXGI:
  - `CreateDXGIFactory`
  - `IDXGIFactory`
  - `IDXGIAdapter`
  - Enumerates graphics adapters.

NVML and NVAPI are optional runtime interfaces. Their availability depends on the installed GPU, driver, and supported API version.

## 9. System Event Notifications

**Source files:** `SystemEventMonitor.cpp`, `DeviceChangeNotifier.h`

- `RegisterPowerSettingNotification` with AC/DC power-source GUIDs monitors power-source changes.
- `RegisterDeviceNotificationW` with volume device-interface GUIDs and `WM_DEVICECHANGE` monitors volume changes.
- `CM_Register_Notification` monitors USB, USB Hub, and Bluetooth device-interface changes.

## 10. Event Tracing for Windows (ETW)

**Source file:** `EtwMonitor.cpp`

- Session and event-processing interfaces:
  - `StartTraceW`
  - `EnableTraceEx2`
  - `OpenTraceW`
  - `ProcessTrace`
  - `ControlTraceW`
  - `CloseTrace`
- Subscribed providers include:
  - Kernel-Power
  - TCPIP
  - WLAN-AutoConfig
  - BTHPORT
  - USB-UCX
  - Kernel-Processor-Power
- Events are used for power, network, Wi-Fi, Bluetooth, USB, and processor/power-state notifications.

## 11. PawnIO Kernel Driver

**Source files:** `PawnIOWrapper.cpp` and the associated hardware readers.

- `CreateFileW("\\\\.\\GLOBALROOT\\Device\\PawnIO")` and `DeviceIoControl` communicate with the PawnIO driver and execute supported signed modules.
- Consumers include:
  - `CpuTempReader`: Intel MSR.
  - `RyzenSmuReader`: AMD SMU.
  - `CpuPowerReader`: Intel RAPL.
  - `MemoryTempReader`: SMBus / DDR5 SPD Hub.
  - `BoardTempReader`: NCT6798D / LpcIO.
  - `IntelMchbarReader`.
  - `IntelOobmsmReader`.
- PawnIO is an optional capability. Corresponding readings may be unavailable when the driver or required module is missing or inaccessible.

---

# Linux

Linux collectors are implemented in platform-specific `TCMT_LINUX` branches. Shared sysfs and procfs helper functions are provided by `Sysfs.h`.

Linux is a low-priority development target, and physical-device verification is limited. The existence of a collector in the source tree should not be interpreted as a guarantee of successful builds, complete runtime coverage, or hardware validation on all distributions.

Data availability depends on kernel drivers, exposed device nodes, system services, optional libraries, and access permissions.

## 1. System, CPU, and Memory

**Source files:** `OSInfo.cpp`, `CpuInfo.cpp`, `MemoryInfo.cpp`

- `/etc/os-release`, `/proc`, and `/sys` provide operating-system version, processor information, uptime, and device properties.
- `/proc/stat` provides CPU time counters used to calculate CPU utilization.
- `/proc/cpuinfo` provides processor model and topology information.
- `/sys/devices/system/cpu/cpu*/cpufreq` provides available CPU frequency and governor information.
- `/proc/meminfo` and `/proc/swaps` provide physical-memory and swap information.
- DMI properties are read from locations such as `/sys/devices/virtual/dmi/id`. Access to some properties may require additional permissions.

## 2. Temperature, Fans, and Power

**Source files:** `TemperatureWrapper.cpp`, `CpuInfo.cpp`, `PowerInfo.cpp`

- Temperature:
  - `/sys/class/thermal/thermal_zone*`
  - `/sys/class/hwmon/hwmon*/temp*_input`
- Fan speed:
  - `/sys/class/hwmon/hwmon*/fan*_input`
  - Available `fan*_label` properties are used to identify fan readings.
- CPU package power:
  - `/sys/class/powercap/intel-rapl*/energy_uj`
  - `/sys/class/powercap/amd-rapl*/energy_uj`
  - RAPL nodes may require elevated privileges. Power readings are unavailable when the required nodes cannot be accessed or the hardware does not expose them.

## 3. GPU

**Source file:** `GpuInfo.cpp`

- DRM/sysfs:
  - `/sys/class/drm/card*`
  - Related device properties under `/sys`
  - Used to retrieve available graphics-device information, utilization, and memory data.
- hwmon:
  - GPU-related `temp*_input`
  - `power*_input`
  - `fan*_input`
  - `energy*_input`
- NVIDIA GPUs may use NVML through runtime loading of `libnvidia-ml.so.1`.
- The NVML path is skipped when the library or required driver interface is unavailable.

The exact metrics exposed by DRM, hwmon, and NVML vary by GPU and driver.

## 4. Storage and SMART

**Source file:** `DiskInfo.cpp`

- `/proc/diskstats`, `/sys/block`, mount information, and `statvfs` provide:
  - Disk I/O statistics.
  - Block-device information.
  - Mounted-volume capacity.
- SMART information for NVMe and SATA devices uses Linux device interfaces and ioctl operations.
- Health information may be unavailable because of device, controller, or permission restrictions.
- Available disk-temperature information may also be retrieved from the corresponding hwmon nodes.

## 5. Network and Wi-Fi

**Source files:** `NetworkAdapter.cpp`, `WiFiInfo_linux.cpp`

- `getifaddrs` retrieves network-interface addresses and interface information.
- `/proc/net/dev` provides network receive and transmit counters.
- `SIOCETHTOOL` with `ETHTOOL_GLINKSETTINGS` retrieves link speed where supported.
- If that interface is unavailable, the implementation falls back to `/sys/class/net/<interface>/speed`.
- Wi-Fi information:
  - The implementation identifies wireless interfaces under `/sys/class/net`.
  - NetworkManager over D-Bus is the preferred source for connection information, including SSID, BSSID, frequency, and security properties.
  - `/proc/net/wireless` provides signal-level information where available.
  - When NetworkManager is unavailable, the implementation falls back to procfs-based information. Some fields may then be unavailable.
- `libdbus-1` is optional. Without D-Bus support, the NetworkManager integration cannot be used.

## 6. Bluetooth and USB

**Source files:** `BluetoothInfo_linux.cpp`, `UsbInfo.cpp`

- Bluetooth:
  - BlueZ over the system D-Bus is the preferred source.
  - `GetManagedObjects` retrieves available adapter and device properties, including adapter power state and device connection state.
  - When BlueZ is unavailable, the implementation falls back to `/sys/class/bluetooth` for adapter information.
  - The sysfs fallback cannot provide a complete Bluetooth device list.
  - `libdbus-1` is optional. Without it, the BlueZ D-Bus path is unavailable.
- USB:
  - Enumerates `/sys/bus/usb/devices/`.
  - Reads available device properties, including product name, vendor ID, and product ID.

## 7. Battery and Power Supply

**Source file:** `PowerInfo.cpp`

- `/sys/class/power_supply/*` provides available:
  - Battery state.
  - Charge level and capacity.
  - Voltage and current.
  - Temperature.
  - AC power-supply online state.
- Intel and AMD RAPL `energy_uj` nodes under `/sys/class/powercap` provide CPU package energy readings.
- Power readings may be unavailable when the required nodes are inaccessible or unsupported by the hardware.

## 8. Processes

**Source file:** `ProcessMonitor.cpp`

- `/proc/<pid>/stat`, `/proc/<pid>/statm`, and `/proc/<pid>/status` provide process information, including:
  - Process name.
  - CPU time.
  - Memory usage.
  - User information.

Access to some process details may be restricted by system permissions or security settings.

## 9. Display and Other Limitations

- There is currently no Linux display-monitor information collector corresponding to the macOS implementation.
- `DisplayInfo.mm` is the macOS implementation.
- Linux collectors may return partial data depending on kernel drivers, hardware, distribution configuration, and permissions.
- For a broader overview of Linux implementation status and limitations, see [linux-support-scope.md](./linux-support-scope.md).

---

## Platform and Availability Notes

The interfaces listed above describe implementation paths, not guaranteed metrics.

When evaluating a particular metric, consider the following separately:

1. **Source implementation:** Is the relevant collector implemented in the source tree?
2. **Build integration:** Is the implementation included in the target for the platform being built?
3. **Runtime prerequisites:** Does the system have the required hardware, driver, library, service, permission, or operating-system support?
4. **Hardware verification:** Has the implementation been tested on a physical device with the relevant hardware?

A collector may be present in source code while one or more of these conditions remain unmet. In such cases, the corresponding metric should be treated as conditionally available rather than universally supported.