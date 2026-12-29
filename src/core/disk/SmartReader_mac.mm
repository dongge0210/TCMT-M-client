// SmartReader_mac.mm — macOS IOKit SMART reader (NVMe + ATA dual-path)
// Objective-C++ for CoreFoundation/IOKit types

#import <CoreFoundation/CoreFoundation.h>
#import <IOKit/IOKitLib.h>
#import <IOKit/storage/IOMedia.h>
#import <IOKit/storage/IOBlockStorageDevice.h>
#import <IOKit/storage/IOStorageDeviceCharacteristics.h>
#import <IOKit/storage/ata/ATASMARTLib.h>
#import <IOKit/storage/nvme/NVMeSMARTLibExternal.h>
#import <IOKit/IOCFPlugIn.h>

#include "SmartReader.h"
#include "../temperature/TemperatureValidation.h"
#include "../DataStruct/DataStruct.h"
#include "../I18n.h"   // attribute names are prose, so they live in the table
#include "../Utils/Logger.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

// WCHAR = char16_t on macOS, wchar_t on Windows — polyfill for both
template<typename T>
static inline T* wcs_ncopy(T* dst, const T* src, size_t maxLen) {
    size_t i = 0;
    while (i < maxLen - 1 && src[i] != 0) { dst[i] = src[i]; i++; }
    if (i < maxLen) dst[i] = 0;
    return dst;
}

// ====================================================================
// Helpers
// ====================================================================

static io_service_t GetIOMediaForBSD(const char *bsdName) {
    CFMutableDictionaryRef match = IOBSDNameMatching(kIOMasterPortDefault, 0, bsdName);
    if (!match) return IO_OBJECT_NULL;
    io_service_t svc = IOServiceGetMatchingService(kIOMasterPortDefault, match);
    return svc;
}

static io_service_t FindNVMeController(io_service_t media) {
    // Walk up the IOKit parent chain. On Apple Silicon the NVMe controller
    // sits behind IOBlockStorageDriver with a chip-specific class name.
    // Instead of guessing class names, just probe every node up to 3 levels
    // deep and return the first one that responds to NVMe SMART reads.
    io_registry_entry_t node = media;
    io_service_t found = IO_OBJECT_NULL;
    IOObjectRetain(node); // we'll release at end

    for (int level = 0; level < 4 && node != IO_OBJECT_NULL; level++) {
        // Try NVMe SMART plugin on this node
        IOCFPlugInInterface **plugin = nullptr;
        SInt32 score = 0;
        if (IOCreatePlugInInterfaceForService(node,
                kIONVMeSMARTUserClientTypeID, kIOCFPlugInInterfaceID,
                &plugin, &score) == kIOReturnSuccess && plugin) {
            IONVMeSMARTInterface **iface = nullptr;
            HRESULT hr = (*plugin)->QueryInterface(plugin,
                CFUUIDGetUUIDBytes(kIONVMeSMARTInterfaceID), (void**)&iface);
            if (SUCCEEDED(hr) && iface) {
                NVMeSMARTData raw{};
                if ((*iface)->SMARTReadData(iface, &raw) == kIOReturnSuccess) {
                    found = node;
                    IOObjectRetain(found); // extra retain for caller
                    (*iface)->Release(iface);
                    IODestroyPlugInInterface(plugin);
                    break;
                }
                (*iface)->Release(iface);
            }
            IODestroyPlugInInterface(plugin);
        }
        // Move up one level
        io_iterator_t upIter;
        if (IORegistryEntryGetParentIterator(node, kIOServicePlane, &upIter) == KERN_SUCCESS) {
            io_registry_entry_t up = IOIteratorNext(upIter);
            // Drain remaining
            io_registry_entry_t rest;
            while ((rest = IOIteratorNext(upIter)) != IO_OBJECT_NULL)
                IOObjectRelease(rest);
            IOObjectRelease(upIter);
            IOObjectRelease(node);
            node = up;
        } else {
            IOObjectRelease(node);
            node = IO_OBJECT_NULL;
        }
    }
    if (node != IO_OBJECT_NULL) IOObjectRelease(node);
    return found;
}

static io_service_t FindATABlockDevice(io_service_t media) {
    io_iterator_t iter;
    if (IORegistryEntryGetParentIterator(media, kIOServicePlane, &iter) != KERN_SUCCESS)
        return IO_OBJECT_NULL;
    io_service_t found = IO_OBJECT_NULL;
    io_registry_entry_t parent;
    while ((parent = IOIteratorNext(iter)) != IO_OBJECT_NULL) {
        if (IOObjectConformsTo(parent, kIOBlockStorageDeviceClass)) {
            found = parent; break;
        }
        IOObjectRelease(parent);
    }
    IOObjectRelease(iter);
    return found;
}

// ====================================================================
// SMART attribute ID to human-readable name & description (Chinese)
// On macOS WCHAR = char16_t, so use u"" literals not L"".
// ====================================================================
// UTF-8 → UTF-16 (WCHAR is char16_t here). Static buffer: callers copy
// immediately, which is what every call site does.
static const WCHAR* WideFromUtf8(const char* s) {
    static WCHAR buf[192];
    size_t o = 0;
    const auto* p = reinterpret_cast<const unsigned char*>(s);
    while (*p && o + 2 < sizeof(buf) / sizeof(buf[0])) {
        uint32_t cp;
        int extra;
        if (*p < 0x80)            { cp = *p;        extra = 0; }
        else if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; extra = 1; }
        else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; extra = 2; }
        else                      { cp = *p & 0x07; extra = 3; }
        ++p;
        for (int i = 0; i < extra && (*p & 0xC0) == 0x80; ++i, ++p)
            cp = (cp << 6) | (*p & 0x3F);
        if (cp > 0xFFFF) {          // surrogate pair
            cp -= 0x10000;
            buf[o++] = static_cast<WCHAR>(0xD800 + (cp >> 10));
            buf[o++] = static_cast<WCHAR>(0xDC00 + (cp & 0x3FF));
        } else {
            buf[o++] = static_cast<WCHAR>(cp);
        }
    }
    buf[o] = 0;
    return buf;
}

// Attribute names come from the shared i18n table, the same entries the
// Windows reader uses, so both platforms and both SMART paths agree.
static const WCHAR* GetSmartAttrName(uint8_t id) {
    char key[24];
    snprintf(key, sizeof(key), "smart.%u", static_cast<unsigned>(id));
    return WideFromUtf8(tcmt::Tr(key));
}

static const WCHAR* GetSmartAttrDesc(uint8_t id) {
    char key[24];
    snprintf(key, sizeof(key), "smart.desc.%u", static_cast<unsigned>(id));
    const char* text = tcmt::Tr(key);
    return (text && *text) ? WideFromUtf8(text) : u"";
}

// ====================================================================
// NVMe SMART
// ====================================================================
static bool ReadNVMeSmart(int diskIndex, PhysicalDiskSmartData &out) {
    char bsd[32];
    snprintf(bsd, sizeof(bsd), "disk%d", diskIndex);

    io_service_t media = GetIOMediaForBSD(bsd);
    if (media == IO_OBJECT_NULL) return false;

    io_service_t nvmeCtrl = FindNVMeController(media);
    IOObjectRelease(media);
    if (nvmeCtrl == IO_OBJECT_NULL) return false;

    IOCFPlugInInterface **plugin = nullptr;
    SInt32 score = 0;
    bool ok = false;

    kern_return_t kr = IOCreatePlugInInterfaceForService(nvmeCtrl, kIONVMeSMARTUserClientTypeID,
                                           kIOCFPlugInInterfaceID, &plugin, &score);
    if (kr == kIOReturnSuccess && plugin) {
        IONVMeSMARTInterface **iface = nullptr;
        HRESULT hr = (*plugin)->QueryInterface(plugin,
            CFUUIDGetUUIDBytes(kIONVMeSMARTInterfaceID), (void**)&iface);
        if (SUCCEEDED(hr) && iface) {
            NVMeSMARTData raw{};
            if ((*iface)->SMARTReadData(iface, &raw) == kIOReturnSuccess) {
                out.smartSupported = true;
                out.smartEnabled = true;

                const double tempCelsius = static_cast<double>(raw.TEMPERATURE) - 273.0;
                const bool tempValid = raw.TEMPERATURE > 273 &&
                    raw.TEMPERATURE != 0xFFFF &&
                    tcmt::IsPlausibleDiskTemperature(tempCelsius);
                const int tempC = tempValid ? static_cast<int>(tempCelsius) : 0;
                if (tempValid)
                    out.temperature = tempCelsius;

                if (raw.PERCENTAGE_USED <= 100) {
                    out.healthPercentage = (uint8_t)(100 - raw.PERCENTAGE_USED);
                    out.wearLeveling = raw.PERCENTAGE_USED / 100.0;
                }

                uint64_t hours = raw.POWER_ON_HOURS[0];
                if (hours > 0 && hours < 100000000)
                    out.powerOnHours = hours;

                // Populate NVMe pseudo SMART attributes for display
                out.attributeCount = 0;
                auto addAttr = [&](uint8_t id, uint8_t cur, uint64_t rawVal, const WCHAR* name, const WCHAR* desc) {
                    if (out.attributeCount >= 32) return;
                    auto& a = out.attributes[out.attributeCount++];
                    // NVMe has no historical worst value; repeat the current one
                    // so the UI does not show a column of zeroes.
                    a.id = id; a.current = cur; a.rawValue = rawVal; a.worst = cur;
                    wcs_ncopy(a.name, name, 63);
                    wcs_ncopy(a.description, desc, 127);
                };
                addAttr(0x01, raw.CRITICAL_WARNING, raw.CRITICAL_WARNING,
                    WideFromUtf8(tcmt::Tr("smart.nvme.warning")),
                    u"NVMe 关键警告：0=正常，非0表示存在严重问题");
                addAttr(0x02, (uint8_t)tempC, raw.TEMPERATURE,
                    WideFromUtf8(tcmt::Tr("smart.nvme.temp")),
                    u"NVMe 复合温度传感器（摄氏度）");
                addAttr(0x03, raw.AVAILABLE_SPARE, raw.AVAILABLE_SPARE,
                    WideFromUtf8(tcmt::Tr("smart.nvme.avail_spare")),
                    u"剩余可替换坏块的备用空间百分比");
                addAttr(0x04, raw.AVAILABLE_SPARE_THRESHOLD, raw.AVAILABLE_SPARE_THRESHOLD,
                    WideFromUtf8(tcmt::Tr("smart.nvme.spare_thresh")),
                    u"备用空间低于此阈值时触发警告");
                addAttr(0x05, raw.PERCENTAGE_USED, raw.PERCENTAGE_USED,
                    WideFromUtf8(tcmt::Tr("smart.nvme.pct_used")),
                    u"已消耗的额定写入寿命百分比，100=寿命耗尽");
                addAttr(0x0B, 0, raw.POWER_ON_HOURS[0],
                    WideFromUtf8(tcmt::Tr("smart.nvme.power_on")),
                    u"NVMe 盘累计通电运行小时数");

                ok = true;
            }
            (*iface)->Release(iface);
        }
        IODestroyPlugInInterface(plugin);
    }

    IOObjectRelease(nvmeCtrl);
    return ok;
}

// ====================================================================
// ATA SMART (SATA drives, older Intel Macs)
// ====================================================================

static bool ReadATASmart(int diskIndex, PhysicalDiskSmartData &out) {
    char bsd[32];
    snprintf(bsd, sizeof(bsd), "disk%d", diskIndex);

    io_service_t media = GetIOMediaForBSD(bsd);
    if (media == IO_OBJECT_NULL) return false;

    io_service_t ataSvc = FindATABlockDevice(media);
    if (ataSvc == IO_OBJECT_NULL) { IOObjectRelease(media); return false; }

    IOCFPlugInInterface **plugin = nullptr;
    SInt32 score = 0;
    bool ok = false;

    if (IOCreatePlugInInterfaceForService(ataSvc, kIOATASMARTUserClientTypeID,
                                           kIOCFPlugInInterfaceID, &plugin, &score) == kIOReturnSuccess && plugin) {
        IOATASMARTInterface **iface = nullptr;
        if ((*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOATASMARTInterfaceID),
                                       (void**)&iface) == kIOReturnSuccess && iface) {
            ATASMARTData raw{};
            if ((*iface)->SMARTReadData(iface, &raw) == kIOReturnSuccess) {
                const UInt8 *bytes = (const UInt8 *)&raw;
                out.smartSupported = true;
                out.smartEnabled = true;

                double tempRead = std::nan("");
                bool isSSD = false;
                bool hasRotationAttr = false;
                int health = 100;
                int attrIdx = 0;

                for (int attrOff = 2; attrOff < 512 - 12 && attrIdx < 32; attrOff += 12) {
                    int aid = bytes[attrOff];
                    if (aid == 0 || aid == 0xFF) continue;
                    int cur = bytes[attrOff + 3];
                    int worst = bytes[attrOff + 4];

                    uint64_t rawVal = 0;
                    for (int j = 0; j < 6; j++)
                        rawVal |= ((uint64_t)bytes[attrOff + 5 + j] << (8 * j));

                    auto& attr = out.attributes[attrIdx];
                    attr.id = (uint8_t)aid;
                    attr.flags = bytes[attrOff + 1];
                    attr.current = (uint8_t)cur;
                    attr.worst = (uint8_t)worst;
                    attr.rawValue = rawVal;
                    wcs_ncopy(attr.name, GetSmartAttrName(attr.id), 63);
                    wcs_ncopy(attr.description, GetSmartAttrDesc(attr.id), 127);
                    attrIdx++;

                    // Temperature: 190(=BE)=Airflow, 194(=C2)=Temperature
                    if (aid == 0xBE || aid == 0xC2) {
                        // raw[0] is the current temperature; the remaining raw
                        // bytes are min/max/history, not fallbacks. 0 and 0xFF
                        // mean the field was never populated.
                        const int t = bytes[attrOff + 5];
                        if (t != 0 && t != 0xFF &&
                            tcmt::IsPlausibleDiskTemperature(static_cast<double>(t)))
                            tempRead = (double)t;
                    }

                    // Power-on hours (ID 9)
                    if (aid == 9 && rawVal < 100000000)
                        out.powerOnHours = rawVal;

                    // HDD-specific: spin-up time (3), start-stop count (4)
                    if (aid == 3 || aid == 4) hasRotationAttr = true;

                    // Health-critical: 5, 196, 197, 198
                    if (aid == 5 || aid == 196 || aid == 197 || aid == 198) {
                        if (rawVal > 0) {
                            if (aid == 5 && rawVal > 0) health = (std::min)(health, 95);
                            if (aid == 5 && rawVal > 10) health = (std::min)(health, 80);
                            if (aid == 197 && rawVal > 0) health = (std::min)(health, 90);
                            if (aid == 198 && rawVal > 0) health = (std::min)(health, 85);
                            if (aid == 5) out.reallocatedSectorCount = rawVal;
                            if (aid == 197) out.currentPendingSector = rawVal;
                            if (aid == 198) out.uncorrectableErrors = rawVal;
                        }
                    }

                    // Wear leveling / SSD remaining life
                    if (aid == 169 || aid == 177 || aid == 230 ||
                        aid == 231 || aid == 232 || aid == 233 || aid == 0xE7) {
                        if (cur > 0 && cur <= 100) {
                            out.wearLeveling = 1.0 - (cur / 100.0);
                            isSSD = true;
                            health = (std::min)(health, cur);
                        }
                    }
                }

                out.attributeCount = attrIdx;
                if (!std::isnan(tempRead)) out.temperature = tempRead;
                out.healthPercentage = (uint8_t)health;
                if (!isSSD && !hasRotationAttr) isSSD = true;
                ok = true;
            }
            (*iface)->Release(iface);
        }
        IODestroyPlugInInterface(plugin);
    }

    IOObjectRelease(ataSvc);
    IOObjectRelease(media);
    return ok;
}

// ====================================================================
// Public entry point (called from SmartReader.cpp stub)
// ====================================================================

extern "C" bool SmartReaderMacRead(int diskIndex, PhysicalDiskSmartData &smartData) {
    if (ReadNVMeSmart(diskIndex, smartData)) {
        wcs_ncopy(smartData.diskType, u"SSD", 15);
        return true;
    }

    if (ReadATASmart(diskIndex, smartData)) {
        // isSSD is set inside ReadATASmart when wear-leveling attrs are found.
        // Fallback: all Macs with NVMe/SSD default to SSD; HDD only if rotation attrs present.
        // diskType already set by ReadATASmart's isSSD logic through the wear/heuristic path.
        // But since isSSD is local, check wearLeveling and health to decide.
        if (smartData.wearLeveling > 0.0) {
            wcs_ncopy(smartData.diskType, u"SSD", 15);
        } else {
            wcs_ncopy(smartData.diskType, u"HDD", 15);
        }
        return true;
    }

    return false;
}
