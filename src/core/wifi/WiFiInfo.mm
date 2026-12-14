// WiFiInfo.mm — macOS Wi-Fi monitoring via CoreWLAN.framework + IOKit fallback
// Objective-C++ (.mm) — compiled only when TCMT_MACOS is defined

#include "WiFiInfo.h"
#include "../Utils/Logger.h"
#include "../Utils/ThreadName.h"

#ifdef TCMT_MACOS

#import <AppKit/AppKit.h>
#import <CoreWLAN/CoreWLAN.h>
#import <CoreLocation/CoreLocation.h>
#include <nlohmann/json.hpp>
#include <unistd.h>
#include <sys/stat.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

// Convert CWSecurity enum to a human-readable string.
static std::string SecurityToString(CWSecurity security) {
    switch (security) {
        case kCWSecurityNone:             return "Open";
        case kCWSecurityWEP:              return "WEP";
        case kCWSecurityWPAPersonal:      return "WPA-Personal";
        case kCWSecurityWPAPersonalMixed: return "WPA/WPA2-Personal";
        case kCWSecurityWPA2Personal:     return "WPA2-Personal";
        case kCWSecurityWPAEnterprise:    return "WPA-Enterprise";
        case kCWSecurityWPAEnterpriseMixed: return "WPA/WPA2-Enterprise";
        case kCWSecurityWPA2Enterprise:   return "WPA2-Enterprise";
        case kCWSecurityWPA3Personal:     return "WPA3-SAE";
        case kCWSecurityWPA3Enterprise:   return "WPA3-Enterprise";
        case kCWSecurityDynamicWEP:       return "Dynamic WEP";
        default:                          return "Unknown";
    }
}

// --- Async system_profiler state ---
// system_profiler SPAirPortDataType takes ~1s and blocks the caller.
// We run it once on a background thread so the main loop never stalls.
static std::atomic<int> s_profilerState{0}; // 0=idle, 1=running, 2=done
static std::mutex s_cacheMutex;
static std::string s_cachedSSID, s_cachedBSSID, s_cachedSecurity;
static int s_cachedRSSI = 0, s_cachedChannel = 0;
static double s_cachedTxRate = 0;
static std::string s_cachedChipset;

// ---------------------------------------------------------------------------
// SSID hand-off for the terminal TUI. TCC authorizes the *responsible
// process*: the LaunchServices instance can read the SSID, the process the
// terminal spawned cannot, and the grant does not transfer. The authorized
// instance therefore writes what it read to a user-owned file and the TUI
// reads that instead of asking Location Services itself.
// ---------------------------------------------------------------------------
static constexpr const char* kWifiInfoPath = "/tmp/tcmt-wifi-info";

static void WriteWifiInfoFile(const std::string& ssid, const std::string& bssid) {
    FILE* f = std::fopen(kWifiInfoPath, "w");
    if (!f) return;
    ::fchmod(fileno(f), 0600);
    std::fprintf(f, "%s\n%s\n%lld\n", ssid.c_str(), bssid.c_str(),
                 static_cast<long long>(std::time(nullptr)));
    std::fclose(f);
}

static bool ReadWifiInfoFile(std::string& ssid, std::string& bssid) {
    struct stat st {};
    if (stat(kWifiInfoPath, &st) != 0) return false;
    if (st.st_uid != getuid()) return false;              // never trust another user's file
    if (std::time(nullptr) - st.st_mtime > 300) return false;  // stale helper output
    std::ifstream f(kWifiInfoPath);
    if (!f) return false;
    std::getline(f, ssid);
    std::getline(f, bssid);
    return !ssid.empty() || !bssid.empty();
}

// The SSID hand-off expires after 5 minutes, but the authorization decision
// does not: it lives in the user's TCC database until they change it. Without
// this marker the TUI cannot tell "never asked" from "granted, cache expired"
// (the terminal child's own CLLocationManager always reports not-determined),
// so it kept offering a request that had already been answered. The bundle
// instance records the decision here; unlike the SSID file it has no TTL.
static constexpr const char* kWifiAuthPath = "/tmp/tcmt-wifi-auth";  // "0"|"1"|"2"

static void WriteWifiAuthMarker(int status) {
    FILE* f = std::fopen(kWifiAuthPath, "w");
    if (!f) return;
    ::fchmod(fileno(f), 0600);
    std::fprintf(f, "%d\n", status);
    std::fclose(f);
}

// -1 = no marker, otherwise 0/1/2 as CLAuthorizationStatus is reported above.
static int ReadWifiAuthMarker() {
    struct stat st {};
    if (stat(kWifiAuthPath, &st) != 0) return -1;
    if (st.st_uid != getuid()) return -1;
    std::ifstream f(kWifiAuthPath);
    if (!f) return -1;
    int v = -1;
    f >> v;
    return (v >= 0 && v <= 2) ? v : -1;
}

// "spairport_wireless_card_type_wifi (0x14E4, 0x4387)" → "BCM4387".
// Vendor 0x14E4 is Broadcom; the Bluetooth profile names the same silicon
// "BCM_4387", so use the same style here.
static std::string FormatWifiChipset(const std::string& raw) {
    const auto lp = raw.find('(');
    const auto comma = raw.find(',');
    const auto rp = raw.rfind(')');
    if (lp == std::string::npos || comma == std::string::npos || rp == std::string::npos ||
        comma <= lp || rp <= comma) {
        return raw;
    }
    auto parseId = [](const std::string& s) -> unsigned long {
        try { return std::stoul(s, nullptr, 0); } catch (...) { return 0; }
    };
    const unsigned long vendor = parseId(raw.substr(lp + 1, comma - lp - 1));
    const unsigned long device = parseId(raw.substr(comma + 1, rp - comma - 1));
    char buf[64];
    if (vendor == 0x14E4) snprintf(buf, sizeof(buf), "BCM%04lX", device);
    else if (vendor == 0x8086) snprintf(buf, sizeof(buf), "Intel %04lX", device);
    else snprintf(buf, sizeof(buf), "%04lX:%04lX", vendor, device);
    return buf;
}

static void RunSystemProfiler() {
    tcmt::SetCurrentThreadName("wifi-profiler");
    std::string json;
    // Absolute path: Finder launches carry a minimal PATH, and system_profiler
    // lives in /usr/sbin rather than /usr/bin.
    FILE* fp = popen("/usr/sbin/system_profiler SPAirPortDataType -json 2>/dev/null", "r");
    if (fp) {
        char buf[4096];
        while (fgets(buf, sizeof(buf), fp)) json += buf;
        pclose(fp);
    }

    std::string ssid, bssid, security, chipset;
    int rssi = 0, channel = 0;
    double txRate = 0;

    // Fallback: CoreWLAN direct access
    if (ssid.empty()) {
        @autoreleasepool {
            CWInterface* iface = [[CWWiFiClient sharedWiFiClient] interface];
            if (iface) {
                NSString* nssid = iface.ssid;
                if (nssid && nssid.length > 0) ssid = nssid.UTF8String;
                NSString* nbssid = iface.bssid;
                if (nbssid && nbssid.length > 0) bssid = nbssid.UTF8String;
                rssi = (int)iface.rssiValue;
                if (iface.wlanChannel) {
                    channel = iface.wlanChannel.channelNumber;
                }
            }
        }
    }

    try {
        auto j = nlohmann::json::parse(json.empty() ? "{}" : json);
        if (j.contains("SPAirPortDataType") && j["SPAirPortDataType"].is_array()) {
            for (auto& item : j["SPAirPortDataType"]) {
                if (item.contains("spairport_airport_interfaces")) {
                    for (auto& iface : item["spairport_airport_interfaces"]) {
                        if (bssid.empty() && iface.contains("spairport_wireless_mac_address")) {
                            std::string raw = iface["spairport_wireless_mac_address"].get<std::string>();
                            if (raw != "<redacted>") bssid = raw;
                        }
                        if (chipset.empty() && iface.contains("spairport_wireless_card_type")) {
                            chipset = FormatWifiChipset(
                                iface["spairport_wireless_card_type"].get<std::string>());
                        }
                        if (iface.contains("spairport_current_network_information")) {
                            auto& net = iface["spairport_current_network_information"];
                            if (ssid.empty() && net.contains("_name")) {
                                std::string raw = net["_name"].get<std::string>();
                                if (raw != "<redacted>") ssid = raw;
                            }
                            if (net.contains("spairport_network_channel")) {
                                std::string ch = net["spairport_network_channel"].get<std::string>();
                                size_t sp = ch.find(' ');
                                channel = (sp != std::string::npos) ? std::stoi(ch.substr(0, sp)) : std::stoi(ch);
                            }
                            if (rssi == 0 && net.contains("spairport_signal_noise")) {
                                std::string sn = net["spairport_signal_noise"].get<std::string>();
                                rssi = std::stoi(sn);
                            }
                            if (security.empty() && net.contains("spairport_security_mode")) {
                                std::string sec = net["spairport_security_mode"].get<std::string>();
                                if (sec.find("wpa3") != std::string::npos) security = "WPA3";
                                else if (sec.find("wpa2") != std::string::npos) security = "WPA2-Personal";
                                else if (sec.find("wpa") != std::string::npos) security = "WPA-Personal";
                                else if (sec.find("wep") != std::string::npos) security = "WEP";
                                else if (sec.find("none") != std::string::npos) security = "Open";
                            }
                            if (txRate == 0 && net.contains("spairport_network_rate"))
                                txRate = net["spairport_network_rate"].get<double>();
                        }
                    }
                }
            }
        }
    } catch (...) {}

    // Publish cache
    {
        std::lock_guard<std::mutex> lk(s_cacheMutex);
        s_cachedSSID = ssid;
        s_cachedBSSID = bssid;
        s_cachedSecurity = security;
        s_cachedRSSI = rssi;
        s_cachedChannel = channel;
        s_cachedTxRate = txRate;
        s_cachedChipset = chipset;
    }
    s_profilerState.store(2, std::memory_order_release);
}

// Shared CLLocationManager retained across Detect() calls for auth polling.
static CLLocationManager* s_locMgr = nil;

// CoreLocation throttles its own APIs and logs "Supported CoreLocation API
// call rate exceeded" when they are hit too often. Detect() runs every few
// seconds, so hold the answer for a while instead of asking each time; the
// grant still reaches the panel through the hand-off marker, which Detect()
// reads separately and immediately.
static CLAuthorizationStatus CachedAuthorizationStatus() {
    static CLAuthorizationStatus cached = kCLAuthorizationStatusNotDetermined;
    static bool valid = false;
    static std::chrono::steady_clock::time_point fetched{};
    const auto now = std::chrono::steady_clock::now();
    if (!valid || std::chrono::duration_cast<std::chrono::seconds>(now - fetched).count() >= 10) {
        cached = [CLLocationManager authorizationStatus];
        fetched = now;
        valid = true;
    }
    return cached;
}

void WiFiInfo::RequestLocationAuthorization() {
    // Location Services is granted per login user. A root process has no
    // window-server session to prompt in, so the request would never produce
    // a dialog; skip it instead of leaving the caller waiting.
    if (geteuid() == 0) {
        Logger::Warn("Location Services: running as root, authorization cannot be requested");
        return;
    }
    // No dispatch_once here. The startup call (RequestLocationAuthorization-
    // IfNeeded) can fire before the app has a run loop and be swallowed; a
    // once-token would then turn every later R press into a no-op for the
    // rest of the process. Re-requesting after a decision is a no-op anyway.
    @autoreleasepool {
        if (!s_locMgr) s_locMgr = [[CLLocationManager alloc] init];
        [s_locMgr requestWhenInUseAuthorization];
        Logger::Debug("Location Services: authorization requested (status=" +
                      std::to_string(static_cast<int>([CLLocationManager authorizationStatus])) + ")");
    }
}

bool WiFiInfo::NeedsSsidHandoff() {
    std::string ssid, bssid;
    return !ReadWifiInfoFile(ssid, bssid);
}

int WiFiInfo::KnownAuthorization() { return ReadWifiAuthMarker(); }

int WiFiInfo::RunLocationRequestBlocking(int timeoutSeconds) {
    // Called by the --request-location launch mode: an instance started by
    // LaunchServices has the GUI session a prompt needs, unlike the TUI's
    // terminal child, where the request is silently dropped.
    if (geteuid() == 0) return 0;

    __block int result = 0;
    @autoreleasepool {
        // Give the request an application context: a bundle child started by
        // LaunchServices with no NSApplication has nowhere to put the consent
        // dialog. Accessory keeps it out of the Dock. The request itself was
        // being dropped for a second reason, the missing
        // com.apple.security.personal-information.location entitlement under
        // the hardened runtime, which is what made R look dead.
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp activateIgnoringOtherApps:YES];

        if (!s_locMgr) s_locMgr = [[CLLocationManager alloc] init];
        [s_locMgr requestWhenInUseAuthorization];

        // Run AppKit's own loop and poll from a timer: the authorization
        // callback is delivered on it, and the timer gives the deadline an
        // exit that does not depend on a user event that may never come.
        __block bool decided = false;
        NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:timeoutSeconds];
        // One poll per second: CoreLocation logs a "call rate exceeded"
        // warning when its APIs are hit more often, and the dialog is not
        // answered faster than that anyway.
        [NSTimer scheduledTimerWithTimeInterval:1.0 repeats:YES block:^(NSTimer* timer) {
            const CLAuthorizationStatus st = [CLLocationManager authorizationStatus];
            if (st == kCLAuthorizationStatusAuthorizedAlways) { result = 2; decided = true; }
            else if (st == kCLAuthorizationStatusDenied ||
                     st == kCLAuthorizationStatusRestricted) { result = 1; decided = true; }
            else if ([deadline timeIntervalSinceNow] <= 0) { decided = true; }
            if (decided) {
                [timer invalidate];
                [NSApp stop:nil];
                // Wake the loop so stop takes effect now, not on the next
                // user event that may never come.
                NSEvent* wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                                  location:NSZeroPoint
                                             modifierFlags:0
                                                 timestamp:0
                                              windowNumber:0
                                                   context:nil
                                                   subtype:0
                                                     data1:0
                                                     data2:0];
                [NSApp postEvent:wake atStart:NO];
            }
        }];
        [NSApp run];

        // Record the decision for the TUI. A granted app stays granted across
        // launches and SSID-cache expiry; without this the TUI would keep
        // offering the request because its own status stays not-determined.
        WriteWifiAuthMarker(result);

        // Authorized: read what the TUI cannot and hand it over.
        if (result == 2) {
            std::string ssid, bssid;
            CWInterface* iface = [[CWWiFiClient sharedWiFiClient] interface];
            if (iface) {
                NSString* s = iface.ssid;
                NSString* b = iface.bssid;
                if (s) ssid = s.UTF8String;
                if (b) bssid = b.UTF8String;
            }
            WriteWifiInfoFile(ssid, bssid);
        }
    }
    return result;
}

void WiFiInfo::Detect() {
    // The hand-off file expires after 5 minutes, but the association does not.
    // Keep the last name while the radio still reports a live link, so the
    // panel does not alternate between an SSID and "unknown" every few
    // minutes. Switching networks shows up through the readable RSSI/channel
    // until the next refresh.
    const std::string prevSsid = data_.ssid;
    const std::string prevBssid = data_.bssid;
    Clear();

    @autoreleasepool {
        data_.ssid.clear();
        data_.bssid.clear();

        // --- CoreLocation authorization (needed for SSID on macOS 15+) ---
        // NOTE: authorization is NEVER requested automatically — the TUI
        // shows a judgment first and the user triggers the request (see
        // RequestLocationAuthorization). Also do NOT force an NSApplication
        // context here ([NSApplication sharedApplication] SIGABRTs in
        // degraded LaunchServices sessions).

        // Root cannot hold a Location Services grant at all (the TCC grant is
        // bound to the login user), so report it separately and let the UI
        // explain the sudo case rather than showing a generic denial.
        data_.locationRoot = (geteuid() == 0);

        CLAuthorizationStatus auth = CachedAuthorizationStatus();
        // macOS only reports Always (kCLAuthorizationStatusAuthorized is its
        // deprecated alias); the When In Use value is iOS-only.
        bool locationOK = (auth == kCLAuthorizationStatusAuthorizedAlways);
        if (auth == kCLAuthorizationStatusDenied || auth == kCLAuthorizationStatusRestricted) {
            data_.locationStatus = 1;
            data_.locationDenied = true;
        } else if (locationOK) {
            data_.locationStatus = 2;
        } else {
            // The terminal child is attributed to the terminal app, so its own
            // status never turns authorized even after the user grants TCMT-M.
            // Fall back to the bundle's recorded decision: granted then keeps
            // the request hint away for the rest of the session and across
            // restarts, while a real "not determined" still offers it.
            const int marker = ReadWifiAuthMarker();
            data_.locationStatus = (marker == 2) ? 2 : 0;
            if (marker == 1) {
                data_.locationStatus = 1;
                data_.locationDenied = true;
            }
        }

        // --- Primary: CoreWLAN (fast, non-blocking) ---
        // SSID/BSSID require Location Services on macOS 15+. Run the
        // authorization judgment FIRST; only request the SSID field after
        // the user has granted Location Services.
        CWInterface* iface = [[CWWiFiClient sharedWiFiClient] interface];
        if (iface) {
            // The interface object exists whether or not the radio is on, so
            // its presence is the "this Mac has Wi-Fi" signal.
            data_.hasAdapter = true;
            data_.powerOn = [iface powerOn];
            if (data_.powerOn && locationOK) {
                NSString* ssidStr = [iface ssid];
                if (ssidStr) data_.ssid = [ssidStr UTF8String];
                NSString* bssidStr = [iface bssid];
                if (bssidStr) data_.bssid = [bssidStr UTF8String];
            }
            if (data_.powerOn) {
                int cwRssi = static_cast<int>([iface rssiValue]);
                if (cwRssi != 0) data_.rssi = cwRssi;
                data_.noise = static_cast<int>([iface noiseMeasurement]);
                CWChannel* wlanChannel = [iface wlanChannel];
                if (wlanChannel) {
                    data_.channel = static_cast<int>([wlanChannel channelNumber]);
                    switch ([wlanChannel channelBand]) {
                        case kCWChannelBand2GHz: data_.band = "2.4GHz"; break;
                        case kCWChannelBand5GHz: data_.band = "5GHz"; break;
                        case kCWChannelBand6GHz: data_.band = "6GHz"; break;
                        default: break;
                    }
                }
                switch ([iface activePHYMode]) {
                    case kCWPHYMode11ax: data_.wifiGen = "WiFi 6"; break;
                    case kCWPHYMode11ac: data_.wifiGen = "WiFi 5"; break;
                    case kCWPHYMode11n:  data_.wifiGen = "WiFi 4"; break;
                    case kCWPHYMode11g:
                    case kCWPHYMode11a:  data_.wifiGen = "WiFi 3"; break;
                    case kCWPHYMode11b:  data_.wifiGen = "WiFi 2"; break;
                    default: break;
                }
                if (data_.band == "6GHz" && data_.wifiGen == "WiFi 6")
                    data_.wifiGen = "WiFi 6E";
                CWSecurity secType = [iface security];
                std::string secStr = SecurityToString(secType);
                if (secStr != "Unknown") data_.security = secStr;
                double cwRate = [iface transmitRate];
                if (cwRate > 0) data_.txRate = cwRate;
            }
        }

        // The same profile carries the wireless chip type. Start it even when
        // Location Services already provides the SSID, and publish the chip
        // whenever the cached copy is ready.
        if (s_profilerState.load(std::memory_order_acquire) == 0) {
            s_profilerState.store(1, std::memory_order_release);
            std::thread(RunSystemProfiler).detach();
        }
        if (s_profilerState.load(std::memory_order_acquire) == 2) {
            std::lock_guard<std::mutex> lk(s_cacheMutex);
            data_.chipset = s_cachedChipset;
        }

        // --- Fallback: system_profiler (async, non-blocking) ---
        // system_profiler SPAirPortDataType bypasses the LS gate for RSSI/etc.
        // SSID is optional and is filtered for "<redacted>". Still gated on
        // Location Services authorization — the judgment comes first.
        if (locationOK && (data_.ssid.empty() || data_.bssid.empty())) {
            int state = s_profilerState.load(std::memory_order_acquire);
            if (state == 2) {
                std::lock_guard<std::mutex> lk(s_cacheMutex);
                if (data_.ssid.empty() && !s_cachedSSID.empty() && s_cachedSSID != "<redacted>")
                    data_.ssid = s_cachedSSID;
                if (data_.bssid.empty() && !s_cachedBSSID.empty() && s_cachedBSSID != "<redacted>")
                    data_.bssid = s_cachedBSSID;
                if (!s_cachedSecurity.empty()) data_.security = s_cachedSecurity;
                if (s_cachedRSSI != 0) data_.rssi = s_cachedRSSI;
                if (s_cachedChannel != 0) data_.channel = s_cachedChannel;
                if (s_cachedTxRate > 0) data_.txRate = s_cachedTxRate;
                // macOS 15+ privacy sentinel
                if (s_cachedSSID == "<redacted>") data_.locationDenied = true;
            } else if (state == 0) {
                s_profilerState.store(1, std::memory_order_release);
                std::thread(RunSystemProfiler).detach();
            }
            // state == 1: still running, no cached data yet
        }

        if (!data_.powerOn && !iface) {
            data_.powerOn = false;
        }
        // SSID/BSSID handed over by an authorized (LaunchServices) instance.
        // The terminal-spawned process is never granted Location itself, so
        // this is the only path that yields the name for the TUI.
        if (!locationOK) {
            std::string helperSsid, helperBssid;
            if (ReadWifiInfoFile(helperSsid, helperBssid)) {
                if (!helperSsid.empty()) data_.ssid = helperSsid;
                if (!helperBssid.empty()) data_.bssid = helperBssid;
                data_.locationStatus = 2;
                data_.locationDenied = false;
            }
        }

        // Only SSID/BSSID are gated by Location Services. RSSI, channel, PHY
        // and rate are readable without it (including as root), so an
        // association is also proved by a live RSSI or channel — otherwise a
        // root/sudo process reported "disconnected" while the radio was
        // plainly associated, and the panel hid everything it could read.
        const bool liveLink = data_.rssi != 0 || data_.channel != 0;

        // Granted but the hand-off expired: a live link keeps the last name
        // instead of blanking it. Pressing R refreshes it on demand.
        if (data_.locationStatus == 2 && liveLink) {
            if (data_.ssid.empty()) data_.ssid = prevSsid;
            if (data_.bssid.empty()) data_.bssid = prevBssid;
        }

        data_.isConnected = !data_.bssid.empty() || liveLink;

        Logger::Debug("WiFiInfo: ssid=" + data_.ssid +
                      " bssid=" + data_.bssid +
                      " rssi=" + std::to_string(data_.rssi) + " dBm" +
                      " noise=" + std::to_string(data_.noise) + " dBm" +
                      " channel=" + std::to_string(data_.channel) +
                      " security=" + data_.security +
                      " txRate=" + std::to_string(data_.txRate) + " Mbps");
    }
}

void WiFiInfo::Clear() {
    data_ = WiFiData{};
}

const WiFiData& WiFiInfo::GetData() const {
    return data_;
}

#else
// The platform split here is file-level: this file is registered only under
// if(TCMT_MACOS) in src/CMakeLists.txt, so this branch is unreachable by any
// build we have. The non-macOS implementation is core/wifi/WiFiInfo.cpp
// (Windows, registered in TCMT.vcxproj). A stub here could only ever produce
// silent zero readings, which is a failure mode this project has already been
// bitten by, so fail loudly instead.
#error "WiFiInfo.mm is macOS-only. Do not add it to a non-Apple build."
#endif
