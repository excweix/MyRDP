// Driverless USB backend proxy. Exposes HID devices through the Windows HID API
// and forwards every other operation to the real libusb-1.0 DLL (WinUSB backend).

#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <hidsdi.h>

#include <libusb.h>
#include "UsbHid.h"
#include "HidReportMap.h"
using remote::HidUsbToWinReport;
using remote::HidWinToUsbReport;

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#ifdef interface
#undef interface
#endif

namespace {

using remote::HidCapabilities;
using remote::HidDeviceInfo;

struct RealApi {
    HMODULE module = nullptr;
    int(LIBUSB_CALL* init)(libusb_context**) = nullptr;
    void(LIBUSB_CALL* exit)(libusb_context*) = nullptr;
    ssize_t(LIBUSB_CALL* get_device_list)(libusb_context*, libusb_device***) = nullptr;
    void(LIBUSB_CALL* free_device_list)(libusb_device**, int) = nullptr;
    void(LIBUSB_CALL* unref_device)(libusb_device*) = nullptr;
    int(LIBUSB_CALL* get_device_descriptor)(libusb_device*, libusb_device_descriptor*) = nullptr;
    int(LIBUSB_CALL* get_active_config_descriptor)(libusb_device*, libusb_config_descriptor**) = nullptr;
    int(LIBUSB_CALL* get_config_descriptor)(libusb_device*, uint8_t, libusb_config_descriptor**) = nullptr;
    void(LIBUSB_CALL* free_config_descriptor)(libusb_config_descriptor*) = nullptr;
    uint8_t(LIBUSB_CALL* get_bus_number)(libusb_device*) = nullptr;
    uint8_t(LIBUSB_CALL* get_device_address)(libusb_device*) = nullptr;
    uint8_t(LIBUSB_CALL* get_port_number)(libusb_device*) = nullptr;
    int(LIBUSB_CALL* get_device_speed)(libusb_device*) = nullptr;
    int(LIBUSB_CALL* open)(libusb_device*, libusb_device_handle**) = nullptr;
    void(LIBUSB_CALL* close)(libusb_device_handle*) = nullptr;
    int(LIBUSB_CALL* control_transfer)(libusb_device_handle*, uint8_t, uint8_t, uint16_t, uint16_t,
                                       unsigned char*, uint16_t, unsigned int) = nullptr;
    int(LIBUSB_CALL* get_configuration)(libusb_device_handle*, int*) = nullptr;
    int(LIBUSB_CALL* set_configuration)(libusb_device_handle*, int) = nullptr;
    int(LIBUSB_CALL* claim_interface)(libusb_device_handle*, int) = nullptr;
    int(LIBUSB_CALL* release_interface)(libusb_device_handle*, int) = nullptr;
    int(LIBUSB_CALL* set_interface_alt_setting)(libusb_device_handle*, int, int) = nullptr;
    int(LIBUSB_CALL* set_auto_detach_kernel_driver)(libusb_device_handle*, int) = nullptr;
    int(LIBUSB_CALL* reset_device)(libusb_device_handle*) = nullptr;
    int(LIBUSB_CALL* clear_halt)(libusb_device_handle*, unsigned char) = nullptr;
    int(LIBUSB_CALL* set_option)(libusb_context*, enum libusb_option, ...) = nullptr;
    struct libusb_transfer*(LIBUSB_CALL* alloc_transfer)(int) = nullptr;
    void(LIBUSB_CALL* free_transfer)(struct libusb_transfer*) = nullptr;
    int(LIBUSB_CALL* submit_transfer)(struct libusb_transfer*) = nullptr;
    int(LIBUSB_CALL* cancel_transfer)(struct libusb_transfer*) = nullptr;
    int(LIBUSB_CALL* handle_events_locked)(libusb_context*, struct timeval*) = nullptr;
    int(LIBUSB_CALL* try_lock_events)(libusb_context*) = nullptr;
    void(LIBUSB_CALL* unlock_events)(libusb_context*) = nullptr;
    int(LIBUSB_CALL* event_handling_ok)(libusb_context*) = nullptr;
    int(LIBUSB_CALL* event_handler_active)(libusb_context*) = nullptr;
    void(LIBUSB_CALL* lock_event_waiters)(libusb_context*) = nullptr;
    void(LIBUSB_CALL* unlock_event_waiters)(libusb_context*) = nullptr;
    int(LIBUSB_CALL* wait_for_event)(libusb_context*, struct timeval*) = nullptr;
    int(LIBUSB_CALL* has_capability)(uint32_t) = nullptr;
    int(LIBUSB_CALL* hotplug_register)(libusb_context*, int, int, int, int, int,
                                       libusb_hotplug_callback_fn, void*,
                                       libusb_hotplug_callback_handle*) = nullptr;
    void(LIBUSB_CALL* hotplug_deregister)(libusb_context*, libusb_hotplug_callback_handle) = nullptr;
    const char*(LIBUSB_CALL* error_name)(int) = nullptr;
    const char*(LIBUSB_CALL* strerror)(int) = nullptr;
    uint32_t(LIBUSB_CALL* transfer_get_stream_id)(struct libusb_transfer*) = nullptr;
    void(LIBUSB_CALL* transfer_set_stream_id)(struct libusb_transfer*, uint32_t) = nullptr;
};

RealApi g_real;
std::once_flag g_realOnce;
bool g_realOk = false;

template <typename T>
void ResolveReal(HMODULE module, const char* name, T& fn) {
    fn = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(module, name)));
}

void LoadReal() {
    std::call_once(g_realOnce, [] {
        wchar_t path[MAX_PATH]{};
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&LoadReal), &self);
        if (!GetModuleFileNameW(self, path, MAX_PATH)) return;
        std::wstring file(path);
        const size_t slash = file.find_last_of(L"\\/");
        if (slash == std::wstring::npos) return;
        file.resize(slash + 1);
        file += L"libusb-1.0-real.dll";
        HMODULE module = LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!module) return;
        g_real.module = module;
        ResolveReal(module, "libusb_init", g_real.init);
        ResolveReal(module, "libusb_exit", g_real.exit);
        ResolveReal(module, "libusb_get_device_list", g_real.get_device_list);
        ResolveReal(module, "libusb_free_device_list", g_real.free_device_list);
        ResolveReal(module, "libusb_unref_device", g_real.unref_device);
        ResolveReal(module, "libusb_get_device_descriptor", g_real.get_device_descriptor);
        ResolveReal(module, "libusb_get_active_config_descriptor", g_real.get_active_config_descriptor);
        ResolveReal(module, "libusb_get_config_descriptor", g_real.get_config_descriptor);
        ResolveReal(module, "libusb_free_config_descriptor", g_real.free_config_descriptor);
        ResolveReal(module, "libusb_get_bus_number", g_real.get_bus_number);
        ResolveReal(module, "libusb_get_device_address", g_real.get_device_address);
        ResolveReal(module, "libusb_get_port_number", g_real.get_port_number);
        ResolveReal(module, "libusb_get_device_speed", g_real.get_device_speed);
        ResolveReal(module, "libusb_open", g_real.open);
        ResolveReal(module, "libusb_close", g_real.close);
        ResolveReal(module, "libusb_control_transfer", g_real.control_transfer);
        ResolveReal(module, "libusb_get_configuration", g_real.get_configuration);
        ResolveReal(module, "libusb_set_configuration", g_real.set_configuration);
        ResolveReal(module, "libusb_claim_interface", g_real.claim_interface);
        ResolveReal(module, "libusb_release_interface", g_real.release_interface);
        ResolveReal(module, "libusb_set_interface_alt_setting", g_real.set_interface_alt_setting);
        ResolveReal(module, "libusb_set_auto_detach_kernel_driver", g_real.set_auto_detach_kernel_driver);
        ResolveReal(module, "libusb_reset_device", g_real.reset_device);
        ResolveReal(module, "libusb_clear_halt", g_real.clear_halt);
        ResolveReal(module, "libusb_set_option", g_real.set_option);
        ResolveReal(module, "libusb_alloc_transfer", g_real.alloc_transfer);
        ResolveReal(module, "libusb_free_transfer", g_real.free_transfer);
        ResolveReal(module, "libusb_submit_transfer", g_real.submit_transfer);
        ResolveReal(module, "libusb_cancel_transfer", g_real.cancel_transfer);
        ResolveReal(module, "libusb_handle_events_locked", g_real.handle_events_locked);
        ResolveReal(module, "libusb_try_lock_events", g_real.try_lock_events);
        ResolveReal(module, "libusb_unlock_events", g_real.unlock_events);
        ResolveReal(module, "libusb_event_handling_ok", g_real.event_handling_ok);
        ResolveReal(module, "libusb_event_handler_active", g_real.event_handler_active);
        ResolveReal(module, "libusb_lock_event_waiters", g_real.lock_event_waiters);
        ResolveReal(module, "libusb_unlock_event_waiters", g_real.unlock_event_waiters);
        ResolveReal(module, "libusb_wait_for_event", g_real.wait_for_event);
        ResolveReal(module, "libusb_has_capability", g_real.has_capability);
        ResolveReal(module, "libusb_hotplug_register_callback", g_real.hotplug_register);
        ResolveReal(module, "libusb_hotplug_deregister_callback", g_real.hotplug_deregister);
        ResolveReal(module, "libusb_error_name", g_real.error_name);
        ResolveReal(module, "libusb_strerror", g_real.strerror);
        ResolveReal(module, "libusb_transfer_get_stream_id", g_real.transfer_get_stream_id);
        ResolveReal(module, "libusb_transfer_set_stream_id", g_real.transfer_set_stream_id);
        g_realOk = g_real.init && g_real.exit && g_real.get_device_list && g_real.free_device_list &&
                   g_real.unref_device && g_real.get_device_descriptor &&
                   g_real.get_active_config_descriptor && g_real.free_config_descriptor &&
                   g_real.open && g_real.close && g_real.control_transfer &&
                   g_real.alloc_transfer && g_real.free_transfer && g_real.submit_transfer &&
                   g_real.cancel_transfer && g_real.handle_events_locked;
    });
}

// ---------------------------------------------------------------------------
// Descriptor synthesis from Windows HID preparsed capabilities
// ---------------------------------------------------------------------------

void AddItem(std::vector<uint8_t>& d, uint8_t type, uint8_t tag, int32_t value) {
    uint8_t size = 1;
    uint32_t v = static_cast<uint32_t>(value);
    if (value >= 0) {
        if (value > 0xFFFF) size = 4;
        else if (value > 0xFF) size = 2;
    } else {
        if (value < -32768) size = 4;
        else if (value < -128) size = 2;
    }
    const uint8_t sizeCode = size == 4 ? 3 : size;
    d.push_back(static_cast<uint8_t>(sizeCode | (type << 2) | (tag << 4)));
    for (uint8_t i = 0; i < size; ++i) d.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

void AddGlobal(std::vector<uint8_t>& d, uint8_t tag, int32_t value) { AddItem(d, 1, tag, value); }
void AddLocal(std::vector<uint8_t>& d, uint8_t tag, int32_t value) { AddItem(d, 2, tag, value); }
void AddMain(std::vector<uint8_t>& d, uint8_t tag, int32_t value) { AddItem(d, 0, tag, value); }

struct FieldGroup {
    uint8_t reportId = 0;
    std::vector<const HIDP_VALUE_CAPS*> values;
    std::vector<const HIDP_BUTTON_CAPS*> buttons;
};

void AddReportFields(std::vector<uint8_t>& d, uint8_t mainTag, const HidCapabilities& caps,
                     const std::vector<HIDP_BUTTON_CAPS>& buttons,
                     const std::vector<HIDP_VALUE_CAPS>& values, uint16_t reportBytes,
                     bool usesReportIds) {
    std::map<uint8_t, FieldGroup> groups;
    for (const auto& b : buttons) groups[b.ReportID].reportId = b.ReportID, groups[b.ReportID].buttons.push_back(&b);
    for (const auto& v : values) groups[v.ReportID].reportId = v.ReportID, groups[v.ReportID].values.push_back(&v);
    (void)caps;
    for (auto& [reportId, group] : groups) {
        if (usesReportIds) AddGlobal(d, 8, reportId);  // Report ID
        uint32_t bits = 0;
        uint16_t usagePage = 0;
        for (const auto* v : group.values) {
            if (v->UsagePage != usagePage) {
                AddGlobal(d, 0, v->UsagePage);
                usagePage = v->UsagePage;
            }
            if (v->IsRange) {
                AddLocal(d, 1, v->Range.UsageMin);
                AddLocal(d, 2, v->Range.UsageMax);
            } else {
                AddLocal(d, 0, v->NotRange.Usage);
            }
            AddGlobal(d, 1, v->LogicalMin);
            AddGlobal(d, 2, v->LogicalMax);
            AddGlobal(d, 7, v->BitSize);
            AddGlobal(d, 9, v->ReportCount);
            const int32_t flags = 0x02 | (v->IsAbsolute ? 0 : 0x04) | (v->HasNull ? 0x40 : 0);
            AddMain(d, mainTag, flags);
            bits += static_cast<uint32_t>(v->BitSize) * std::max<uint32_t>(1, v->ReportCount);
        }
        for (const auto* b : group.buttons) {
            if (b->UsagePage != usagePage) {
                AddGlobal(d, 0, b->UsagePage);
                usagePage = b->UsagePage;
            }
            uint32_t count = 1;
            if (b->IsRange) {
                AddLocal(d, 1, b->Range.UsageMin);
                AddLocal(d, 2, b->Range.UsageMax);
                count = b->Range.UsageMax >= b->Range.UsageMin
                            ? static_cast<uint32_t>(b->Range.UsageMax - b->Range.UsageMin + 1)
                            : 1;
            } else {
                AddLocal(d, 0, b->NotRange.Usage);
            }
            AddGlobal(d, 1, 0);
            AddGlobal(d, 2, 1);
            AddGlobal(d, 7, 1);
            AddGlobal(d, 9, static_cast<int32_t>(count));
            const int32_t flags = 0x02 | (b->IsAbsolute ? 0 : 0x04);
            AddMain(d, mainTag, flags);
            bits += count;
        }
        // Windows report byte lengths always include one Report ID byte (dummy when unused).
        const uint32_t expectedBytes = reportBytes > 1 ? reportBytes - 1 : 0;
        const uint32_t expectedBits = expectedBytes * 8;
        if (bits < expectedBits) {
            uint32_t pad = expectedBits - bits;
            if (pad >= 8) {
                AddGlobal(d, 7, 8);
                AddGlobal(d, 9, static_cast<int32_t>(pad / 8));
                AddMain(d, mainTag, 0x01);
                pad %= 8;
            }
            if (pad) {
                AddGlobal(d, 7, 1);
                AddGlobal(d, 9, static_cast<int32_t>(pad));
                AddMain(d, mainTag, 0x01);
            }
        }
    }
}

bool UsesReportIds(const HidCapabilities& caps) {
    auto any = [](const auto& list) {
        for (const auto& c : list)
            if (c.ReportID != 0) return true;
        return false;
    };
    return any(caps.inputButtons) || any(caps.inputValues) || any(caps.outputButtons) ||
           any(caps.outputValues) || any(caps.featureButtons) || any(caps.featureValues);
}

bool HasInputReport(const HidCapabilities& caps) {
    return caps.inputLen > 1;
}

bool HasOutputReport(const HidCapabilities& caps) {
    return caps.outputLen > 1;
}

std::vector<uint8_t> BuildReportDescriptor(const HidCapabilities& caps) {
    const bool usesReportIds = UsesReportIds(caps);

    std::vector<uint8_t> d;
    AddGlobal(d, 0, caps.usagePage);
    AddLocal(d, 0, caps.usage);
    AddMain(d, 10, 0x01);  // Collection (Application)
    if (caps.inputLen) AddReportFields(d, 8, caps, caps.inputButtons, caps.inputValues, caps.inputLen, usesReportIds);
    if (caps.outputLen) AddReportFields(d, 9, caps, caps.outputButtons, caps.outputValues, caps.outputLen, usesReportIds);
    if (caps.featureLen) AddReportFields(d, 11, caps, caps.featureButtons, caps.featureValues, caps.featureLen, usesReportIds);
    AddMain(d, 12, 0);
    if (d.size() > 4096) d.resize(4096);
    return d;
}

std::vector<uint8_t> BuildHidDescriptor(uint16_t reportLength) {
    return {0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22,
            static_cast<uint8_t>(reportLength & 0xFF), static_cast<uint8_t>(reportLength >> 8)};
}

uint16_t MaxPacketSize(uint16_t reportLength) {
    if (reportLength <= 8) return 8;
    if (reportLength <= 16) return 16;
    if (reportLength <= 32) return 32;
    if (reportLength <= 64) return 64;
    if (reportLength <= 512) return static_cast<uint16_t>((reportLength + 63) / 64 * 64);
    return 1024;
}

std::vector<uint8_t> BuildStringDescriptor(const std::wstring& text, uint8_t index) {
    if (index == 0) return {0x04, 0x03, 0x09, 0x04};
    const size_t count = std::min<size_t>(text.size(), 126);
    std::vector<uint8_t> d;
    d.reserve(2 + count * 2);
    d.push_back(static_cast<uint8_t>(2 + count * 2));
    d.push_back(0x03);
    for (size_t i = 0; i < count; ++i) {
        const uint16_t ch = static_cast<uint16_t>(text[i]);
        d.push_back(static_cast<uint8_t>(ch & 0xFF));
        d.push_back(static_cast<uint8_t>(ch >> 8));
    }
    return d;
}

// ---------------------------------------------------------------------------
// Fake HID devices and handles
// ---------------------------------------------------------------------------

struct FakeDevice {
    HidDeviceInfo info;
    libusb_device_descriptor desc{};
    std::vector<uint8_t> reportDesc;
    std::vector<uint8_t> hidDesc;
    std::vector<uint8_t> configRaw;
    std::vector<std::vector<uint8_t>> strings;  // index 0..3
    uint8_t bus = 0xFE;
    uint8_t addr = 0;
    bool active = true;
    uint16_t inputMaxPacket = 8;
    uint16_t outputMaxPacket = 8;
};

struct FakeHandle {
    FakeDevice* dev = nullptr;
    HANDLE hid = INVALID_HANDLE_VALUE;
    bool writable = false;
    std::atomic<bool> closing{false};
    std::thread reader;
    std::deque<libusb_transfer*> pendingIn;
    std::deque<std::vector<uint8_t>> reports;
};

struct Completion {
    libusb_transfer* transfer = nullptr;
    int status = 0;
    int actual = 0;
};

struct HotplugEntry {
    int handle = 0;
    libusb_context* ctx = nullptr;
    int events = 0;
    int vendor = -1;
    int product = -1;
    int devClass = -1;
    libusb_hotplug_callback_fn cb = nullptr;
    void* userData = nullptr;
    libusb_hotplug_callback_handle realHandle = 0;
    bool hasReal = false;
};

struct OwnedConfig {
    libusb_config_descriptor cfg{};
    libusb_interface iface{};
    libusb_interface_descriptor alt{};
    libusb_endpoint_descriptor eps[2]{};
    uint8_t hidExtra[9]{};
};

std::mutex g_mu;
std::map<std::wstring, FakeDevice*> g_activeHid;
std::unordered_set<FakeDevice*> g_allFake;
std::unordered_set<FakeHandle*> g_handles;
std::unordered_set<libusb_device*> g_fakeDevicePtrs;
std::unordered_set<libusb_device_handle*> g_fakeHandlePtrs;
std::map<libusb_config_descriptor*, OwnedConfig*> g_configs;
std::deque<Completion> g_done;
std::vector<HotplugEntry*> g_hotplug;
int g_nextHotplugHandle = 0;
uint8_t g_nextAddr = 1;
std::set<uint32_t> g_winUsb;
uint64_t g_winUsbStamp = 0;
bool g_winUsbValid = false;
std::atomic<uint64_t> g_lastHidScan{0};
std::vector<wchar_t> g_hidPaths;

// Query the PnP interface list without opening devices or sending USB string
// requests. A changing list (including a size race) is retried on the next poll.
bool HidPathsChanged() {
    GUID guid = GUID_DEVINTERFACE_HID;
    ULONG size = 0;
    if (CM_Get_Device_Interface_List_SizeW(&size, &guid, nullptr,
            CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || !size) return false;
    std::vector<wchar_t> paths(size);
    if (CM_Get_Device_Interface_ListW(&guid, nullptr, paths.data(), size,
            CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) return false;
    std::lock_guard lock(g_mu);
    if (paths == g_hidPaths) return false;
    g_hidPaths.swap(paths);
    g_winUsbValid = false;
    return true;
}
libusb_context* g_ctx = nullptr;

void RefreshWinUsb() {
    const uint64_t now = GetTickCount64();
    {
        std::lock_guard lock(g_mu);
        if (g_winUsbValid && now - g_winUsbStamp < 3000) return;
    }
    auto fresh = remote::WinUsbVidPids();
    std::lock_guard lock(g_mu);
    g_winUsb = std::move(fresh);
    g_winUsbStamp = now;
    g_winUsbValid = true;
}

FakeDevice* CreateFakeDevice(const HidDeviceInfo& info) {
    auto* dev = new FakeDevice();
    dev->info = info;
    dev->reportDesc = BuildReportDescriptor(info.caps);
    dev->hidDesc = BuildHidDescriptor(static_cast<uint16_t>(dev->reportDesc.size()));
    dev->desc.bLength = 18;
    dev->desc.bDescriptorType = LIBUSB_DT_DEVICE;
    dev->desc.bcdUSB = 0x0200;
    dev->desc.bDeviceClass = 0;
    dev->desc.bDeviceSubClass = 0;
    dev->desc.bDeviceProtocol = 0;
    dev->desc.bMaxPacketSize0 = 64;
    dev->desc.idVendor = info.vendor;
    dev->desc.idProduct = info.productId;
    dev->desc.bcdDevice = info.version;
    dev->desc.iManufacturer = info.manufacturer.empty() ? 0 : 1;
    dev->desc.iProduct = info.product.empty() ? 0 : 2;
    dev->desc.iSerialNumber = info.serial.empty() ? 0 : 3;
    dev->desc.bNumConfigurations = 1;
    dev->strings.resize(4);
    dev->strings[0] = BuildStringDescriptor(L"", 0);
    dev->strings[1] = BuildStringDescriptor(info.manufacturer, 1);
    dev->strings[2] = BuildStringDescriptor(info.product, 2);
    dev->strings[3] = BuildStringDescriptor(info.serial, 3);

    // Windows HID lengths include a leading Report ID byte; USB wire reports only carry
    // it when the device uses Report IDs. Non-ID devices lose the dummy 0x00 prefix.
    const uint16_t wireOffset = UsesReportIds(info.caps) ? 0 : 1;
    const bool hasIn = HasInputReport(info.caps);
    const bool hasOut = HasOutputReport(info.caps);
    const uint16_t inputBytes = hasIn && info.caps.inputLen > wireOffset
                                    ? static_cast<uint16_t>(info.caps.inputLen - wireOffset) : 0;
    const uint16_t outputBytes = hasOut && info.caps.outputLen > wireOffset
                                     ? static_cast<uint16_t>(info.caps.outputLen - wireOffset) : 0;
    dev->inputMaxPacket = MaxPacketSize(hasIn ? inputBytes : 8);
    dev->outputMaxPacket = MaxPacketSize(hasOut ? outputBytes : 8);
    const uint8_t numEndpoints = static_cast<uint8_t>((hasIn ? 1 : 0) + (hasOut ? 1 : 0));
    const uint16_t total = static_cast<uint16_t>(9 + 9 + 9 + 7 * numEndpoints);
    auto& raw = dev->configRaw;
    raw.clear();
    auto push16 = [&](uint16_t v) {
        raw.push_back(static_cast<uint8_t>(v & 0xFF));
        raw.push_back(static_cast<uint8_t>(v >> 8));
    };
    raw.insert(raw.end(), {0x09, 0x02});
    push16(total);
    raw.insert(raw.end(), {0x01, 0x01, 0x00, 0x80, 50});
    raw.insert(raw.end(), {0x09, 0x04, 0x00, 0x00, numEndpoints, 0x03, 0x00, 0x00, 0x00});
    raw.insert(raw.end(), dev->hidDesc.begin(), dev->hidDesc.end());
    if (hasIn) {
        raw.insert(raw.end(), {0x07, 0x05, 0x81, 0x03});
        push16(dev->inputMaxPacket);
        raw.push_back(0x04);
    }
    if (hasOut) {
        raw.insert(raw.end(), {0x07, 0x05, 0x01, 0x03});
        push16(dev->outputMaxPacket);
        raw.push_back(0x04);
    }
    dev->bus = 0xFE;
    dev->addr = g_nextAddr++;
    if (g_nextAddr == 0) g_nextAddr = 1;
    g_fakeDevicePtrs.insert(reinterpret_cast<libusb_device*>(dev));
    g_allFake.insert(dev);
    return dev;
}

void FreeFakeDevices() {
    for (auto* dev : g_allFake) {
        g_fakeDevicePtrs.erase(reinterpret_cast<libusb_device*>(dev));
        delete dev;
    }
    g_allFake.clear();
    g_activeHid.clear();
}

void RefreshHidDevices(bool notify) {
    RefreshWinUsb();
    auto devices = remote::EnumerateHidDevices();
    std::vector<FakeDevice*> arrived, left;
    {
        std::lock_guard lock(g_mu);
        std::map<std::wstring, const HidDeviceInfo*> current;
        for (const auto& d : devices) {
            const uint32_t key = (static_cast<uint32_t>(d.vendor) << 16) | d.productId;
            if (g_winUsb.contains(key)) continue;
            current[d.path] = &d;
        }
        for (auto it = g_activeHid.begin(); it != g_activeHid.end();) {
            if (!current.contains(it->first)) {
                it->second->active = false;
                left.push_back(it->second);
                it = g_activeHid.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto& [path, info] : current) {
            if (g_activeHid.contains(path)) continue;
            FakeDevice* dev = CreateFakeDevice(*info);
            g_activeHid[path] = dev;
            arrived.push_back(dev);
        }
    }
    if (!notify) return;
    for (auto* dev : left) {
        std::vector<HotplugEntry> entries;
        {
            std::lock_guard lock(g_mu);
            for (auto* e : g_hotplug) entries.push_back(*e);
        }
        for (auto& e : entries) {
            if (!(e.events & LIBUSB_HOTPLUG_EVENT_DEVICE_LEFT)) continue;
            if (e.vendor != LIBUSB_HOTPLUG_MATCH_ANY && e.vendor != dev->desc.idVendor) continue;
            if (e.product != LIBUSB_HOTPLUG_MATCH_ANY && e.product != dev->desc.idProduct) continue;
            if (e.devClass != LIBUSB_HOTPLUG_MATCH_ANY && e.devClass != dev->desc.bDeviceClass) continue;
            if (e.cb) e.cb(e.ctx, reinterpret_cast<libusb_device*>(dev),
                           LIBUSB_HOTPLUG_EVENT_DEVICE_LEFT, e.userData);
        }
    }
    for (auto* dev : arrived) {
        std::vector<HotplugEntry> entries;
        {
            std::lock_guard lock(g_mu);
            for (auto* e : g_hotplug) entries.push_back(*e);
        }
        for (auto& e : entries) {
            if (!(e.events & LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED)) continue;
            if (e.vendor != LIBUSB_HOTPLUG_MATCH_ANY && e.vendor != dev->desc.idVendor) continue;
            if (e.product != LIBUSB_HOTPLUG_MATCH_ANY && e.product != dev->desc.idProduct) continue;
            if (e.devClass != LIBUSB_HOTPLUG_MATCH_ANY && e.devClass != dev->desc.bDeviceClass) continue;
            if (e.cb) e.cb(e.ctx, reinterpret_cast<libusb_device*>(dev),
                           LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED, e.userData);
        }
    }
}

bool IsFakeDevice(libusb_device* dev) {
    std::lock_guard lock(g_mu);
    return g_fakeDevicePtrs.contains(dev);
}

bool IsFakeHandle(libusb_device_handle* handle) {
    std::lock_guard lock(g_mu);
    return g_fakeHandlePtrs.contains(handle);
}

OwnedConfig* MakeConfig(FakeDevice* dev) {
    auto* owned = new OwnedConfig();
    auto& cfg = owned->cfg;
    cfg.bLength = 9;
    cfg.bDescriptorType = LIBUSB_DT_CONFIG;
    cfg.wTotalLength = static_cast<uint16_t>(dev->configRaw.size());
    cfg.bNumInterfaces = 1;
    cfg.bConfigurationValue = 1;
    cfg.iConfiguration = 0;
    cfg.bmAttributes = 0x80;
    cfg.MaxPower = 50;
    cfg.interface = &owned->iface;
    cfg.extra = nullptr;
    cfg.extra_length = 0;
    owned->iface.altsetting = &owned->alt;
    owned->iface.num_altsetting = 1;
    auto& alt = owned->alt;
    const bool hasIn = HasInputReport(dev->info.caps);
    const bool hasOut = HasOutputReport(dev->info.caps);
    alt.bLength = 9;
    alt.bDescriptorType = LIBUSB_DT_INTERFACE;
    alt.bInterfaceNumber = 0;
    alt.bAlternateSetting = 0;
    alt.bNumEndpoints = static_cast<uint8_t>((hasIn ? 1 : 0) + (hasOut ? 1 : 0));
    alt.bInterfaceClass = LIBUSB_CLASS_HID;
    alt.bInterfaceSubClass = 0;
    alt.bInterfaceProtocol = 0;
    alt.iInterface = 0;
    alt.endpoint = owned->eps;
    std::memcpy(owned->hidExtra, dev->hidDesc.data(), std::min<size_t>(9, dev->hidDesc.size()));
    alt.extra = owned->hidExtra;
    alt.extra_length = 9;
    int epIndex = 0;
    if (hasIn) {
        auto& ep = owned->eps[epIndex++];
        ep.bLength = 7;
        ep.bDescriptorType = LIBUSB_DT_ENDPOINT;
        ep.bEndpointAddress = 0x81;
        ep.bmAttributes = LIBUSB_TRANSFER_TYPE_INTERRUPT;
        ep.wMaxPacketSize = dev->inputMaxPacket;
        ep.bInterval = 4;
    }
    if (hasOut) {
        auto& ep = owned->eps[epIndex++];
        ep.bLength = 7;
        ep.bDescriptorType = LIBUSB_DT_ENDPOINT;
        ep.bEndpointAddress = 0x01;
        ep.bmAttributes = LIBUSB_TRANSFER_TYPE_INTERRUPT;
        ep.wMaxPacketSize = dev->outputMaxPacket;
        ep.bInterval = 4;
    }
    return owned;
}

void DeliverReport(FakeHandle* h, const uint8_t* data, size_t length) {
    std::lock_guard lock(g_mu);
    if (!h->pendingIn.empty()) {
        libusb_transfer* t = h->pendingIn.front();
        h->pendingIn.pop_front();
        const int copy = static_cast<int>(std::min<size_t>(length, static_cast<size_t>(t->length)));
        if (copy > 0 && t->buffer) std::memcpy(t->buffer, data, static_cast<size_t>(copy));
        g_done.push_back({t, LIBUSB_TRANSFER_COMPLETED, copy});
    } else {
        if (h->reports.size() >= 64) h->reports.pop_front();
        h->reports.emplace_back(data, data + length);
    }
}

void FailPendingIn(FakeHandle* h) {
    std::lock_guard lock(g_mu);
    while (!h->pendingIn.empty()) {
        libusb_transfer* t = h->pendingIn.front();
        h->pendingIn.pop_front();
        g_done.push_back({t, LIBUSB_TRANSFER_NO_DEVICE, 0});
    }
}

int WriteHidInterruptOut(HANDLE hid, const uint8_t* data, size_t length) {
    if (hid == INVALID_HANDLE_VALUE || (!data && length)) return LIBUSB_TRANSFER_ERROR;
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return LIBUSB_TRANSFER_ERROR;
    DWORD written = 0;
    BOOL ok = WriteFile(hid, data, static_cast<DWORD>(length), nullptr, &ov);
    int status = LIBUSB_TRANSFER_COMPLETED;
    if (!ok) {
        const DWORD err = GetLastError();
        if (err == ERROR_IO_PENDING) {
            if (WaitForSingleObject(ov.hEvent, 1000) == WAIT_OBJECT_0) {
                if (!GetOverlappedResult(hid, &ov, &written, FALSE)) status = LIBUSB_TRANSFER_ERROR;
            } else {
                CancelIoEx(hid, &ov);
                GetOverlappedResult(hid, &ov, &written, TRUE);
                status = LIBUSB_TRANSFER_TIMED_OUT;
            }
        } else {
            status = LIBUSB_TRANSFER_ERROR;
        }
    }
    CloseHandle(ov.hEvent);
    return status;
}

void ReaderThread(FakeHandle* h) {
    const size_t bufferSize = std::max<size_t>(h->dev->info.caps.inputLen, 64);
    std::vector<uint8_t> buffer(bufferSize);
    while (!h->closing) {
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ov.hEvent) break;
        DWORD got = 0;
        BOOL ok = ReadFile(h->hid, buffer.data(), static_cast<DWORD>(buffer.size()), &got, &ov);
        DWORD err = ok ? 0 : GetLastError();
        if (!ok && err == ERROR_IO_PENDING) {
            for (;;) {
                const DWORD wait = WaitForSingleObject(ov.hEvent, 100);
                if (wait == WAIT_OBJECT_0) break;
                if (h->closing) {
                    CancelIoEx(h->hid, &ov);
                    DWORD dummy = 0;
                    GetOverlappedResult(h->hid, &ov, &dummy, TRUE);
                    CloseHandle(ov.hEvent);
                    return;
                }
            }
            DWORD transferred = 0;
            if (!GetOverlappedResult(h->hid, &ov, &transferred, FALSE)) {
                err = GetLastError();
                CloseHandle(ov.hEvent);
                if (h->closing || err == ERROR_OPERATION_ABORTED) return;
                if (err == ERROR_DEVICE_REMOVED || err == ERROR_INVALID_HANDLE ||
                    err == ERROR_ACCESS_DENIED) {
                    FailPendingIn(h);
                    return;
                }
                Sleep(5);
                continue;
            }
            got = transferred;
            ok = TRUE;
        }
        CloseHandle(ov.hEvent);
        if (!ok) {
            if (h->closing) return;
            if (err == ERROR_OPERATION_ABORTED) return;
            if (err == ERROR_DEVICE_REMOVED || err == ERROR_INVALID_HANDLE ||
                err == ERROR_ACCESS_DENIED) {
                FailPendingIn(h);
                return;
            }
            Sleep(5);
            continue;
        }
            if (got) {
            // Strip Windows dummy Report ID byte when device uses no report IDs.
            std::vector<uint8_t> usbBuf(got);
            const size_t n = HidWinToUsbReport(UsesReportIds(h->dev->info.caps),
                                               buffer.data(), got, usbBuf.data(), usbBuf.size());
            if (n) DeliverReport(h, usbBuf.data(), n);
        } else Sleep(1);
    }
}

void FireCompletions() {
    for (;;) {
        std::vector<Completion> batch;
        {
            std::lock_guard lock(g_mu);
            if (g_done.empty()) break;
            batch.assign(g_done.begin(), g_done.end());
            g_done.clear();
        }
        for (auto& c : batch) {
            libusb_transfer* t = c.transfer;
            t->status = static_cast<libusb_transfer_status>(c.status);
            t->actual_length = c.actual;
            const auto cb = t->callback;
            const uint8_t flags = t->flags;
            if (cb) cb(t);
            if (flags & LIBUSB_TRANSFER_FREE_TRANSFER) libusb_free_transfer(t);
        }
    }
}

int FakeControlTransfer(FakeHandle* h, uint8_t requestType, uint8_t request, uint16_t value,
                        uint16_t index, unsigned char* data, uint16_t length) {
    FakeDevice* dev = h->dev;
    const uint8_t kind = requestType & 0x60;
    const bool isIn = (requestType & 0x80) != 0;
    if (kind == 0x00) {  // standard
        if (request == LIBUSB_REQUEST_GET_DESCRIPTOR) {
            const uint8_t descType = static_cast<uint8_t>(value >> 8);
            const uint8_t descIndex = static_cast<uint8_t>(value & 0xFF);
            const std::vector<uint8_t>* source = nullptr;
            uint8_t deviceBytes[18]{};
            if (descType == LIBUSB_DT_DEVICE) {
                deviceBytes[0] = dev->desc.bLength;
                deviceBytes[1] = dev->desc.bDescriptorType;
                deviceBytes[2] = dev->desc.bcdUSB & 0xFF;
                deviceBytes[3] = dev->desc.bcdUSB >> 8;
                deviceBytes[4] = dev->desc.bDeviceClass;
                deviceBytes[5] = dev->desc.bDeviceSubClass;
                deviceBytes[6] = dev->desc.bDeviceProtocol;
                deviceBytes[7] = dev->desc.bMaxPacketSize0;
                deviceBytes[8] = dev->desc.idVendor & 0xFF;
                deviceBytes[9] = dev->desc.idVendor >> 8;
                deviceBytes[10] = dev->desc.idProduct & 0xFF;
                deviceBytes[11] = dev->desc.idProduct >> 8;
                deviceBytes[12] = dev->desc.bcdDevice & 0xFF;
                deviceBytes[13] = dev->desc.bcdDevice >> 8;
                deviceBytes[14] = dev->desc.iManufacturer;
                deviceBytes[15] = dev->desc.iProduct;
                deviceBytes[16] = dev->desc.iSerialNumber;
                deviceBytes[17] = dev->desc.bNumConfigurations;
                if (!isIn) return LIBUSB_ERROR_INVALID_PARAM;
                const int n = std::min<int>(length, 18);
                if (n > 0 && data) std::memcpy(data, deviceBytes, n);
                return n;
            }
            if (descType == LIBUSB_DT_CONFIG) source = &dev->configRaw;
            else if (descType == LIBUSB_DT_STRING && descIndex < dev->strings.size()) source = &dev->strings[descIndex];
            else if (descType == LIBUSB_DT_HID) source = &dev->hidDesc;
            else if (descType == LIBUSB_DT_REPORT) source = &dev->reportDesc;
            else return LIBUSB_ERROR_NOT_FOUND;
            if (!isIn) return LIBUSB_ERROR_INVALID_PARAM;
            const int n = std::min<int>(length, static_cast<int>(source->size()));
            if (n > 0 && data) std::memcpy(data, source->data(), n);
            return n;
        }
        if (request == LIBUSB_REQUEST_GET_CONFIGURATION) {
            if (!isIn || length < 1 || !data) return LIBUSB_ERROR_INVALID_PARAM;
            data[0] = 1;
            return 1;
        }
        if (request == LIBUSB_REQUEST_GET_INTERFACE) {
            if (!isIn || length < 1 || !data) return LIBUSB_ERROR_INVALID_PARAM;
            data[0] = 0;
            return 1;
        }
        if (request == LIBUSB_REQUEST_GET_STATUS) {
            if (!isIn || length < 2 || !data) return LIBUSB_ERROR_INVALID_PARAM;
            data[0] = data[1] = 0;
            return 2;
        }
        if (request == LIBUSB_REQUEST_SET_CONFIGURATION || request == LIBUSB_REQUEST_SET_INTERFACE ||
            request == LIBUSB_REQUEST_CLEAR_FEATURE || request == LIBUSB_REQUEST_SET_FEATURE)
            return length;
        return LIBUSB_ERROR_NOT_SUPPORTED;
    }
    if (kind == 0x20) {  // HID class
        const uint8_t reportType = static_cast<uint8_t>(value >> 8);
        const uint8_t reportId = static_cast<uint8_t>(value & 0xFF);
        const bool usesIds = UsesReportIds(dev->info.caps);
        if (request == 0x0A || request == 0x0B) return length;  // SET_IDLE / SET_PROTOCOL (data-stage length)
        if (request == 0x03) {  // GET_PROTOCOL
            if (!isIn || length < 1 || !data) return LIBUSB_ERROR_INVALID_PARAM;
            data[0] = 1;
            return 1;
        }
        if (request == 0x01) {  // GET_REPORT
            if (!isIn || (!data && length)) return LIBUSB_ERROR_INVALID_PARAM;
            // Windows HID buffers always include a leading Report ID byte (dummy 0 when
            // the device has no IDs), whereas USB wire payloads only carry it with IDs.
            if (reportType == 1) {
                const uint16_t winLen = dev->info.caps.inputLen;
                if (!winLen) return LIBUSB_ERROR_NOT_FOUND;
                std::vector<uint8_t> winBuf(winLen, 0);
                winBuf[0] = reportId;
                if (!HidD_GetInputReport(h->hid, winBuf.data(), winLen)) return LIBUSB_ERROR_PIPE;
                return static_cast<int>(HidWinToUsbReport(usesIds, winBuf.data(), winLen, data, length));
            }
            if (reportType == 3) {
                const uint16_t winLen = dev->info.caps.featureLen;
                if (!winLen) return LIBUSB_ERROR_NOT_FOUND;
                std::vector<uint8_t> winBuf(winLen, 0);
                winBuf[0] = reportId;
                if (!HidD_GetFeature(h->hid, winBuf.data(), winLen)) return LIBUSB_ERROR_PIPE;
                return static_cast<int>(HidWinToUsbReport(usesIds, winBuf.data(), winLen, data, length));
            }
            return LIBUSB_ERROR_NOT_SUPPORTED;
        }
        if (request == 0x09) {  // SET_REPORT
            if (isIn || (!data && length)) return LIBUSB_ERROR_INVALID_PARAM;
            if (!h->writable) return LIBUSB_ERROR_ACCESS;
            // Prepend the Windows Report ID byte and pass full Windows report size to HidD_*.
            // Return `length` (bytes in data stage): libusb maps status>=0 to bytes transferred,
            // returning 0 would make the remote URB believe 0 of N output bytes were sent.
            if (reportType == 3 || reportType == 2) {
                const uint16_t capsLen = reportType == 3 ? dev->info.caps.featureLen
                                                         : dev->info.caps.outputLen;
                std::vector<uint8_t> winBuf;
                const size_t winLen = HidUsbToWinReport(usesIds, capsLen, reportId,
                                                        data, length, winBuf);
                const BOOL ok = reportType == 3
                    ? HidD_SetFeature(h->hid, winBuf.data(), static_cast<ULONG>(winLen))
                    : HidD_SetOutputReport(h->hid, winBuf.data(), static_cast<ULONG>(winLen));
                if (!ok) return LIBUSB_ERROR_IO;
                return length;
            }
            return LIBUSB_ERROR_NOT_SUPPORTED;
        }
        return LIBUSB_ERROR_NOT_SUPPORTED;
    }
    return LIBUSB_ERROR_NOT_SUPPORTED;
}

} // namespace

extern "C" {

__declspec(dllexport) int LIBUSB_CALL libusb_init(libusb_context** ctx) {
    LoadReal();
    if (!g_realOk) return LIBUSB_ERROR_OTHER;
    std::lock_guard lock(g_mu);
    g_done.clear();
    g_ctx = nullptr;
    const int rc = g_real.init(ctx);
    if (rc == 0) {
        g_ctx = ctx ? *ctx : nullptr;
        g_winUsb.clear();
        g_winUsbValid = false;
        g_winUsbStamp = 0;
        g_hidPaths.clear();
        g_lastHidScan = GetTickCount64();
    }
    return rc;
}

__declspec(dllexport) void LIBUSB_CALL libusb_exit(libusb_context* ctx) {
    std::vector<FakeHandle*> handles;
    {
        std::lock_guard lock(g_mu);
        handles.assign(g_handles.begin(), g_handles.end());
    }
    for (auto* h : handles) {
        h->closing = true;
        if (h->hid != INVALID_HANDLE_VALUE) CancelIoEx(h->hid, nullptr);
        if (h->reader.joinable()) h->reader.join();
        if (h->hid != INVALID_HANDLE_VALUE) CloseHandle(h->hid);
        {
            std::lock_guard lock(g_mu);
            g_fakeHandlePtrs.erase(reinterpret_cast<libusb_device_handle*>(h));
            g_handles.erase(h);
            g_done.clear();
        }
        delete h;
    }
    {
        std::lock_guard lock(g_mu);
        for (auto& [ptr, owned] : g_configs) delete owned;
        g_configs.clear();
        FreeFakeDevices();
        g_winUsb.clear();
    }
    if (g_realOk && g_real.exit) g_real.exit(ctx);
    g_ctx = nullptr;
}

__declspec(dllexport) ssize_t LIBUSB_CALL libusb_get_device_list(libusb_context* ctx,
                                                                libusb_device*** list) {
    if (!g_realOk || !list) return LIBUSB_ERROR_INVALID_PARAM;
    libusb_device** realList = nullptr;
    const ssize_t count = g_real.get_device_list(ctx, &realList);
    if (count < 0) return count;
    HidPathsChanged();
    RefreshHidDevices(false);
    std::vector<libusb_device*> merged;
    std::set<uint32_t> winUsb;
    {
        std::lock_guard lock(g_mu);
        winUsb = g_winUsb;
    }
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device_descriptor desc{};
        const bool ok = g_real.get_device_descriptor(realList[i], &desc) == LIBUSB_SUCCESS;
        const uint32_t key = (static_cast<uint32_t>(desc.idVendor) << 16) | desc.idProduct;
        if (ok && winUsb.contains(key)) merged.push_back(realList[i]);
        else g_real.unref_device(realList[i]);
    }
    if (realList) g_real.free_device_list(realList, 0);
    {
        std::lock_guard lock(g_mu);
        for (auto& [path, dev] : g_activeHid) {
            if (dev->active) merged.push_back(reinterpret_cast<libusb_device*>(dev));
        }
    }
    auto** array = static_cast<libusb_device**>(calloc(merged.size() + 1, sizeof(libusb_device*)));
    if (!array) {
        for (auto* dev : merged) {
            if (IsFakeDevice(dev)) continue;
            g_real.unref_device(dev);
        }
        return LIBUSB_ERROR_NO_MEM;
    }
    for (size_t i = 0; i < merged.size(); ++i) array[i] = merged[i];
    array[merged.size()] = nullptr;
    *list = array;
    return static_cast<ssize_t>(merged.size());
}

__declspec(dllexport) void LIBUSB_CALL libusb_free_device_list(libusb_device** list, int unref_devices) {
    if (!list) return;
    if (unref_devices) {
        for (size_t i = 0; list[i]; ++i) libusb_unref_device(list[i]);
    }
    free(list);
}

__declspec(dllexport) void LIBUSB_CALL libusb_unref_device(libusb_device* dev) {
    if (!dev) return;
    if (IsFakeDevice(dev)) return;
    if (g_realOk && g_real.unref_device) g_real.unref_device(dev);
}

__declspec(dllexport) int LIBUSB_CALL libusb_get_device_descriptor(libusb_device* dev,
                                                                   libusb_device_descriptor* desc) {
    if (IsFakeDevice(dev)) {
        if (!desc) return LIBUSB_ERROR_INVALID_PARAM;
        *desc = reinterpret_cast<FakeDevice*>(dev)->desc;
        return LIBUSB_SUCCESS;
    }
    return g_realOk ? g_real.get_device_descriptor(dev, desc) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALL libusb_get_active_config_descriptor(
    libusb_device* dev, libusb_config_descriptor** config) {
    if (IsFakeDevice(dev)) {
        if (!config) return LIBUSB_ERROR_INVALID_PARAM;
        auto* owned = MakeConfig(reinterpret_cast<FakeDevice*>(dev));
        {
            std::lock_guard lock(g_mu);
            g_configs[&owned->cfg] = owned;
        }
        *config = &owned->cfg;
        return LIBUSB_SUCCESS;
    }
    return g_realOk ? g_real.get_active_config_descriptor(dev, config) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALL libusb_get_config_descriptor(
    libusb_device* dev, uint8_t config_index, libusb_config_descriptor** config) {
    if (IsFakeDevice(dev)) {
        if (config_index != 0) return LIBUSB_ERROR_NOT_FOUND;
        return libusb_get_active_config_descriptor(dev, config);
    }
    return g_realOk ? g_real.get_config_descriptor(dev, config_index, config) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) void LIBUSB_CALL libusb_free_config_descriptor(libusb_config_descriptor* config) {
    if (!config) return;
    OwnedConfig* owned = nullptr;
    {
        std::lock_guard lock(g_mu);
        const auto it = g_configs.find(config);
        if (it != g_configs.end()) {
            owned = it->second;
            g_configs.erase(it);
        }
    }
    if (owned) {
        delete owned;
        return;
    }
    if (g_realOk && g_real.free_config_descriptor) g_real.free_config_descriptor(config);
}

__declspec(dllexport) uint8_t LIBUSB_CALL libusb_get_bus_number(libusb_device* dev) {
    if (IsFakeDevice(dev)) return reinterpret_cast<FakeDevice*>(dev)->bus;
    return g_realOk ? g_real.get_bus_number(dev) : 0;
}

__declspec(dllexport) uint8_t LIBUSB_CALL libusb_get_device_address(libusb_device* dev) {
    if (IsFakeDevice(dev)) return reinterpret_cast<FakeDevice*>(dev)->addr;
    return g_realOk ? g_real.get_device_address(dev) : 0;
}

__declspec(dllexport) uint8_t LIBUSB_CALL libusb_get_port_number(libusb_device* dev) {
    if (IsFakeDevice(dev)) return reinterpret_cast<FakeDevice*>(dev)->addr;
    return g_realOk ? g_real.get_port_number(dev) : 0;
}

__declspec(dllexport) int LIBUSB_CALL libusb_get_device_speed(libusb_device* dev) {
    if (IsFakeDevice(dev)) return LIBUSB_SPEED_HIGH;
    return g_realOk ? g_real.get_device_speed(dev) : LIBUSB_SPEED_UNKNOWN;
}

__declspec(dllexport) int LIBUSB_CALL libusb_open(libusb_device* dev, libusb_device_handle** handle) {
    if (!handle) return LIBUSB_ERROR_INVALID_PARAM;
    if (IsFakeDevice(dev)) {
        auto* fakeDev = reinterpret_cast<FakeDevice*>(dev);
        if (!fakeDev->active) return LIBUSB_ERROR_NO_DEVICE;
        HANDLE hid = CreateFileW(fakeDev->info.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OVERLAPPED, nullptr);
        bool writable = hid != INVALID_HANDLE_VALUE;
        if (hid == INVALID_HANDLE_VALUE) {
            hid = CreateFileW(fakeDev->info.path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED, nullptr);
        }
        if (hid == INVALID_HANDLE_VALUE) return LIBUSB_ERROR_ACCESS;
        auto* h = new FakeHandle();
        h->dev = fakeDev;
        h->hid = hid;
        h->writable = writable;
        if (HasInputReport(fakeDev->info.caps)) h->reader = std::thread(ReaderThread, h);
        {
            std::lock_guard lock(g_mu);
            g_handles.insert(h);
            g_fakeHandlePtrs.insert(reinterpret_cast<libusb_device_handle*>(h));
        }
        *handle = reinterpret_cast<libusb_device_handle*>(h);
        return LIBUSB_SUCCESS;
    }
    return g_realOk ? g_real.open(dev, handle) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) void LIBUSB_CALL libusb_close(libusb_device_handle* handle) {
    if (!handle) return;
    FakeHandle* h = nullptr;
    {
        std::lock_guard lock(g_mu);
        if (g_fakeHandlePtrs.contains(handle)) {
            h = reinterpret_cast<FakeHandle*>(handle);
            g_fakeHandlePtrs.erase(handle);
            g_handles.erase(h);
            while (!h->pendingIn.empty()) {
                g_done.push_back({h->pendingIn.front(), LIBUSB_TRANSFER_CANCELLED, 0});
                h->pendingIn.pop_front();
            }
        }
    }
    if (!h) {
        if (g_realOk && g_real.close) g_real.close(handle);
        return;
    }
    h->closing = true;
    if (h->hid != INVALID_HANDLE_VALUE) CancelIoEx(h->hid, nullptr);
    if (h->reader.joinable()) h->reader.join();
    if (h->hid != INVALID_HANDLE_VALUE) CloseHandle(h->hid);
    delete h;
}

__declspec(dllexport) int LIBUSB_CALL libusb_control_transfer(
    libusb_device_handle* handle, uint8_t requestType, uint8_t request, uint16_t value,
    uint16_t index, unsigned char* data, uint16_t length, unsigned int timeout) {
    if (IsFakeHandle(handle)) {
        return FakeControlTransfer(reinterpret_cast<FakeHandle*>(handle), requestType, request,
                                   value, index, data, length);
    }
    return g_realOk ? g_real.control_transfer(handle, requestType, request, value, index, data,
                                               length, timeout)
                    : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALL libusb_get_configuration(libusb_device_handle* handle, int* config) {
    if (IsFakeHandle(handle)) {
        if (config) *config = 1;
        return LIBUSB_SUCCESS;
    }
    return g_realOk ? g_real.get_configuration(handle, config) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALL libusb_set_configuration(libusb_device_handle* handle, int config) {
    if (IsFakeHandle(handle)) return LIBUSB_SUCCESS;
    return g_realOk ? g_real.set_configuration(handle, config) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALL libusb_claim_interface(libusb_device_handle* handle, int interfaceNumber) {
    if (IsFakeHandle(handle)) return interfaceNumber == 0 ? LIBUSB_SUCCESS : LIBUSB_ERROR_NOT_FOUND;
    return g_realOk ? g_real.claim_interface(handle, interfaceNumber) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALL libusb_release_interface(libusb_device_handle* handle, int interfaceNumber) {
    if (IsFakeHandle(handle)) return LIBUSB_SUCCESS;
    return g_realOk ? g_real.release_interface(handle, interfaceNumber) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALL libusb_set_interface_alt_setting(
    libusb_device_handle* handle, int interfaceNumber, int alternateSetting) {
    if (IsFakeHandle(handle)) return LIBUSB_SUCCESS;
    return g_realOk ? g_real.set_interface_alt_setting(handle, interfaceNumber, alternateSetting)
                    : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALL libusb_set_auto_detach_kernel_driver(
    libusb_device_handle* handle, int enable) {
    if (IsFakeHandle(handle)) return LIBUSB_SUCCESS;
    return g_realOk ? g_real.set_auto_detach_kernel_driver(handle, enable) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALL libusb_reset_device(libusb_device_handle* handle) {
    if (IsFakeHandle(handle)) return LIBUSB_SUCCESS;
    return g_realOk ? g_real.reset_device(handle) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALL libusb_clear_halt(libusb_device_handle* handle, unsigned char endpoint) {
    if (IsFakeHandle(handle)) return LIBUSB_SUCCESS;
    return g_realOk ? g_real.clear_halt(handle, endpoint) : LIBUSB_ERROR_OTHER;
}

__declspec(dllexport) int LIBUSB_CALLV libusb_set_option(libusb_context* ctx, enum libusb_option option, ...) {
    if (!g_realOk || !g_real.set_option) return LIBUSB_ERROR_NOT_SUPPORTED;
    va_list ap;
    va_start(ap, option);
    int rc = LIBUSB_ERROR_NOT_SUPPORTED;
    switch (option) {
        case LIBUSB_OPTION_LOG_LEVEL: {
            const int level = va_arg(ap, int);
            rc = g_real.set_option(ctx, option, level);
            break;
        }
        case LIBUSB_OPTION_LOG_CB: {
            const libusb_log_cb cb = va_arg(ap, libusb_log_cb);
            rc = g_real.set_option(ctx, option, cb);
            break;
        }
        default:
            rc = g_real.set_option(ctx, option);
            break;
    }
    va_end(ap);
    return rc;
}

__declspec(dllexport) struct libusb_transfer* LIBUSB_CALL libusb_alloc_transfer(int isoPackets) {
    return g_realOk ? g_real.alloc_transfer(isoPackets) : nullptr;
}

__declspec(dllexport) void LIBUSB_CALL libusb_free_transfer(struct libusb_transfer* transfer) {
    if (g_realOk && g_real.free_transfer) g_real.free_transfer(transfer);
}

__declspec(dllexport) int LIBUSB_CALL libusb_submit_transfer(struct libusb_transfer* transfer) {
    if (!transfer) return LIBUSB_ERROR_INVALID_PARAM;
    FakeHandle* h = nullptr;
    {
        std::lock_guard lock(g_mu);
        if (g_fakeHandlePtrs.contains(transfer->dev_handle))
            h = reinterpret_cast<FakeHandle*>(transfer->dev_handle);
    }
    if (!h) return g_realOk ? g_real.submit_transfer(transfer) : LIBUSB_ERROR_OTHER;
    if (transfer->type == LIBUSB_TRANSFER_TYPE_CONTROL) {
        if (!transfer->buffer) return LIBUSB_ERROR_INVALID_PARAM;
        const auto* setup = reinterpret_cast<const libusb_control_setup*>(transfer->buffer);
        unsigned char* data = transfer->buffer + LIBUSB_CONTROL_SETUP_SIZE;
        const uint16_t length = libusb_le16_to_cpu(setup->wLength);
        const int dataLength = transfer->length > LIBUSB_CONTROL_SETUP_SIZE
                                   ? transfer->length - static_cast<int>(LIBUSB_CONTROL_SETUP_SIZE)
                                   : 0;
        const int rc = FakeControlTransfer(h, setup->bmRequestType, setup->bRequest,
                                           libusb_le16_to_cpu(setup->wValue),
                                           libusb_le16_to_cpu(setup->wIndex), data,
                                           std::min<int>(length, dataLength));
        std::lock_guard lock(g_mu);
        if (rc >= 0) g_done.push_back({transfer, LIBUSB_TRANSFER_COMPLETED, rc});
        else g_done.push_back({transfer, LIBUSB_TRANSFER_ERROR, 0});
        return LIBUSB_SUCCESS;
    }
    const bool isIn = (transfer->endpoint & LIBUSB_ENDPOINT_IN) != 0;
    if (isIn) {
        if (transfer->type != LIBUSB_TRANSFER_TYPE_INTERRUPT && transfer->type != LIBUSB_TRANSFER_TYPE_BULK)
            return LIBUSB_ERROR_NOT_SUPPORTED;
        if (!transfer->buffer || transfer->length <= 0) return LIBUSB_ERROR_INVALID_PARAM;
        std::lock_guard lock(g_mu);
        if (!h->reports.empty()) {
            const auto report = std::move(h->reports.front());
            h->reports.pop_front();
            const int copy = static_cast<int>(std::min<size_t>(report.size(), static_cast<size_t>(transfer->length)));
            std::memcpy(transfer->buffer, report.data(), static_cast<size_t>(copy));
            g_done.push_back({transfer, LIBUSB_TRANSFER_COMPLETED, copy});
        } else {
            h->pendingIn.push_back(transfer);
        }
        return LIBUSB_SUCCESS;
    }
    if (transfer->type != LIBUSB_TRANSFER_TYPE_INTERRUPT && transfer->type != LIBUSB_TRANSFER_TYPE_BULK)
        return LIBUSB_ERROR_NOT_SUPPORTED;
    if (!transfer->buffer || transfer->length < 0) return LIBUSB_ERROR_INVALID_PARAM;
    int status = LIBUSB_TRANSFER_COMPLETED;
    int actual = transfer->length;
    if (!h->writable) {
        status = LIBUSB_TRANSFER_ERROR;
        actual = 0;
    } else {
        // Interrupt OUT pipe via WriteFile (not control SET_REPORT) + Windows Report ID prefix.
        const bool usesIds = UsesReportIds(h->dev->info.caps);
        const uint8_t idByte = (usesIds && transfer->length > 0)
            ? static_cast<const uint8_t*>(transfer->buffer)[0] : 0;
        std::vector<uint8_t> winBuf;
        const size_t winLen = HidUsbToWinReport(usesIds, h->dev->info.caps.outputLen, idByte,
                                                static_cast<const uint8_t*>(transfer->buffer),
                                                static_cast<size_t>(transfer->length), winBuf);
        status = WriteHidInterruptOut(h->hid, winBuf.data(), winLen);
        if (status != LIBUSB_TRANSFER_COMPLETED) actual = 0;
    }
    {
        std::lock_guard lock(g_mu);
        g_done.push_back({transfer, status, actual});
    }
    return LIBUSB_SUCCESS;
}

__declspec(dllexport) int LIBUSB_CALL libusb_cancel_transfer(struct libusb_transfer* transfer) {
    if (!transfer) return LIBUSB_ERROR_INVALID_PARAM;
    FakeHandle* h = nullptr;
    {
        std::lock_guard lock(g_mu);
        if (g_fakeHandlePtrs.contains(transfer->dev_handle))
            h = reinterpret_cast<FakeHandle*>(transfer->dev_handle);
    }
    if (!h) return g_realOk ? g_real.cancel_transfer(transfer) : LIBUSB_ERROR_OTHER;
    std::lock_guard lock(g_mu);
    const auto it = std::find(h->pendingIn.begin(), h->pendingIn.end(), transfer);
    if (it == h->pendingIn.end()) return LIBUSB_ERROR_NOT_FOUND;
    h->pendingIn.erase(it);
    g_done.push_back({transfer, LIBUSB_TRANSFER_CANCELLED, 0});
    return LIBUSB_SUCCESS;
}

__declspec(dllexport) int LIBUSB_CALL libusb_handle_events_locked(libusb_context* ctx, struct timeval* tv) {
    int rc = LIBUSB_SUCCESS;
    if (g_realOk && g_real.handle_events_locked) rc = g_real.handle_events_locked(ctx, tv);
    const uint64_t now = GetTickCount64();
    FireCompletions();
    auto last = g_lastHidScan.load();
    if (now >= last + 1500 && g_lastHidScan.compare_exchange_strong(last, now) &&
        HidPathsChanged()) RefreshHidDevices(true);
    return rc < 0 ? rc : LIBUSB_SUCCESS;
}

__declspec(dllexport) int LIBUSB_CALL libusb_try_lock_events(libusb_context* ctx) {
    return g_realOk ? g_real.try_lock_events(ctx) : 0;
}

__declspec(dllexport) void LIBUSB_CALL libusb_unlock_events(libusb_context* ctx) {
    if (g_realOk && g_real.unlock_events) g_real.unlock_events(ctx);
}

__declspec(dllexport) int LIBUSB_CALL libusb_event_handling_ok(libusb_context* ctx) {
    return g_realOk ? g_real.event_handling_ok(ctx) : 1;
}

__declspec(dllexport) int LIBUSB_CALL libusb_event_handler_active(libusb_context* ctx) {
    return g_realOk ? g_real.event_handler_active(ctx) : 0;
}

__declspec(dllexport) void LIBUSB_CALL libusb_lock_event_waiters(libusb_context* ctx) {
    if (g_realOk && g_real.lock_event_waiters) g_real.lock_event_waiters(ctx);
}

__declspec(dllexport) void LIBUSB_CALL libusb_unlock_event_waiters(libusb_context* ctx) {
    if (g_realOk && g_real.unlock_event_waiters) g_real.unlock_event_waiters(ctx);
}

__declspec(dllexport) int LIBUSB_CALL libusb_wait_for_event(libusb_context* ctx, struct timeval* tv) {
    return g_realOk ? g_real.wait_for_event(ctx, tv) : 0;
}

__declspec(dllexport) int LIBUSB_CALL libusb_has_capability(uint32_t capability) {
    if (capability == LIBUSB_CAP_HAS_HOTPLUG) return 1;
    return g_realOk ? g_real.has_capability(capability) : 0;
}

__declspec(dllexport) int LIBUSB_CALL libusb_hotplug_register_callback(
    libusb_context* ctx, int events, int flags, int vendorId, int productId, int devClass,
    libusb_hotplug_callback_fn cb, void* userData, libusb_hotplug_callback_handle* handle) {
    auto* entry = new HotplugEntry();
    entry->ctx = ctx;
    entry->events = events;
    entry->vendor = vendorId;
    entry->product = productId;
    entry->devClass = devClass;
    entry->cb = cb;
    entry->userData = userData;
    if (g_realOk && g_real.hotplug_register) {
        libusb_hotplug_callback_handle realHandle = 0;
        if (g_real.hotplug_register(ctx, events, flags, vendorId, productId, devClass, cb,
                                    userData, &realHandle) == LIBUSB_SUCCESS) {
            entry->hasReal = true;
            entry->realHandle = realHandle;
        }
    }
    {
        std::lock_guard lock(g_mu);
        entry->handle = ++g_nextHotplugHandle;
        g_hotplug.push_back(entry);
    }
    if (handle) *handle = entry->handle;
    return LIBUSB_SUCCESS;
}

__declspec(dllexport) void LIBUSB_CALL libusb_hotplug_deregister_callback(
    libusb_context* ctx, libusb_hotplug_callback_handle handle) {
    HotplugEntry* found = nullptr;
    {
        std::lock_guard lock(g_mu);
        for (auto it = g_hotplug.begin(); it != g_hotplug.end(); ++it) {
            if ((*it)->handle == handle) {
                found = *it;
                g_hotplug.erase(it);
                break;
            }
        }
    }
    if (!found) return;
    if (found->hasReal && g_realOk && g_real.hotplug_deregister)
        g_real.hotplug_deregister(ctx, found->realHandle);
    delete found;
}

__declspec(dllexport) const char* LIBUSB_CALL libusb_error_name(int errorCode) {
    if (g_realOk && g_real.error_name) return g_real.error_name(errorCode);
    return "LIBUSB_ERROR_OTHER";
}

__declspec(dllexport) const char* LIBUSB_CALL libusb_strerror(int errorCode) {
    if (g_realOk && g_real.strerror) return g_real.strerror(errorCode);
    return "Unknown error";
}

__declspec(dllexport) uint32_t LIBUSB_CALL libusb_transfer_get_stream_id(struct libusb_transfer* transfer) {
    return (g_realOk && g_real.transfer_get_stream_id) ? g_real.transfer_get_stream_id(transfer) : 0;
}

__declspec(dllexport) void LIBUSB_CALL libusb_transfer_set_stream_id(struct libusb_transfer* transfer,
                                                                     uint32_t streamId) {
    if (g_realOk && g_real.transfer_set_stream_id) g_real.transfer_set_stream_id(transfer, streamId);
}

}  // extern "C"
