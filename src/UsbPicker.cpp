#include "UsbPicker.h"
#include "UsbHid.h"

#include <windows.h>
#include <setupapi.h>

#include <algorithm>
#include <map>
#include <set>

namespace remote {
namespace {

struct WinUsbDevice {
    uint32_t key = 0;
    std::wstring id;
    std::wstring name;
};

std::wstring FormatUsbId(uint16_t vid, uint16_t pid) {
    wchar_t buffer[10]{};
    swprintf(buffer, 10, L"%04X:%04X", vid, pid);
    return buffer;
}

std::map<uint32_t, WinUsbDevice> AttachedWinUsbDevices() {
    std::map<uint32_t, WinUsbDevice> result;
    std::set<uint32_t> winUsbKeys;
    std::map<uint32_t, std::wstring> labels;
    const HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr,
                                              DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return result;
    SP_DEVINFO_DATA info{};
    info.cbSize = sizeof(info);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); ++i) {
        wchar_t instance[512]{};
        if (!SetupDiGetDeviceInstanceIdW(set, &info, instance, 512, nullptr)) continue;
        const std::wstring_view path(instance);
        uint16_t vid = 0, pid = 0;
        if (!IsUsbId(path, vid, pid)) continue;
        const uint32_t key = (static_cast<uint32_t>(vid) << 16) | pid;
        wchar_t service[128]{};
        SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_SERVICE, nullptr,
                                          reinterpret_cast<BYTE*>(service), sizeof(service), nullptr);
        if (_wcsnicmp(service, L"usbhub", 6) == 0) continue;
        wchar_t name[256]{};
        DEVPROPTYPE type{};
        if (!SetupDiGetDevicePropertyW(set, &info, &DEVPKEY_Device_BusReportedDeviceDesc, &type,
                                       reinterpret_cast<BYTE*>(name), sizeof(name), nullptr, 0) ||
            type != DEVPROP_TYPE_STRING) {
            if (!SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_FRIENDLYNAME, nullptr,
                                                   reinterpret_cast<BYTE*>(name), sizeof(name), nullptr) &&
                !SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_DEVICEDESC, nullptr,
                                                   reinterpret_cast<BYTE*>(name), sizeof(name), nullptr))
                name[0] = 0;
        }
        name[255] = 0;
        std::wstring label = name[0] ? name : L"USB 设备";
        for (auto& c : label)
            if (c < 32) c = L' ';
        if (label.size() > 48) label = label.substr(0, 47) + L"…";
        labels.try_emplace(key, label);
        if (IsWinUsbService(service)) winUsbKeys.insert(key);
    }
    SetupDiDestroyDeviceInfoList(set);
    for (uint32_t key : winUsbKeys) {
        WinUsbDevice dev;
        dev.key = key;
        dev.id = FormatUsbId(static_cast<uint16_t>(key >> 16), static_cast<uint16_t>(key & 0xFFFF));
        const auto it = labels.find(key);
        dev.name = it != labels.end() ? it->second : L"USB 设备";
        result.emplace(key, std::move(dev));
    }
    return result;
}

struct OnlineEntry {
    std::wstring name;
    UsbDriverKind kind = UsbDriverKind::Unknown;
};

struct OnlineDevices {
    std::map<std::wstring, OnlineEntry> byId;
    std::set<std::wstring> serialPorts;
};

OnlineDevices OnlineUsbDevices() {
    OnlineDevices result;
    const auto winUsb = AttachedWinUsbDevices();
    std::set<uint32_t> winUsbKeys;
    for (const auto& [key, dev] : winUsb) {
        winUsbKeys.insert(key);
        result.byId[dev.id] = {dev.name, UsbDriverKind::WinUsb};
    }
    for (const auto& dev : EnumerateHidDevices()) {
        const uint32_t key = (static_cast<uint32_t>(dev.vendor) << 16) | dev.productId;
        if (winUsbKeys.contains(key)) continue;
        const std::wstring id = FormatUsbId(dev.vendor, dev.productId);
        if (!result.byId.contains(id)) result.byId[id] = {dev.name, UsbDriverKind::Hid};
    }
    for (const auto& port : EnumerateUsbSerialPorts()) {
        std::wstring id = port.port;
        for (auto& c : id)
            if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
        result.byId[id] = {port.name, UsbDriverKind::Serial};
        result.serialPorts.insert(id);
    }
    return result;
}

std::vector<std::wstring> SplitIds(std::wstring_view ids) {
    std::vector<std::wstring> result;
    for (size_t pos = 0; pos < ids.size(); pos += 10)
        if (pos + 9 <= ids.size()) result.emplace_back(ids.substr(pos, 9));
    return result;
}

std::vector<std::wstring> SplitPorts(std::wstring_view ports) {
    std::vector<std::wstring> result;
    size_t start = 0;
    while (start < ports.size()) {
        const size_t end = ports.find(L'#', start);
        result.emplace_back(ports.substr(start, end == std::wstring_view::npos ? ports.size() - start
                                                                              : end - start));
        if (end == std::wstring_view::npos) break;
        start = end + 1;
    }
    return result;
}

} // namespace

const wchar_t* UsbDriverLabel(UsbDriverKind kind) {
    switch (kind) {
        case UsbDriverKind::WinUsb: return L"WinUSB";
        case UsbDriverKind::Hid: return L"HID";
        case UsbDriverKind::Serial: return L"串口";
        default: return L"USB";
    }
}

bool UsbSelectionPresent(const UsbSelection& selection) {
    if ((!selection.ids.empty() && !ValidUsbIds(selection.ids)) ||
        !ValidSerialPorts(selection.ports)) return false;
    const auto online = OnlineUsbDevices();
    for (const auto& id : SplitIds(selection.ids)) {
        const auto it = online.byId.find(id);
        if (it == online.byId.end() || it->second.kind == UsbDriverKind::Serial) return false;
    }
    for (const auto& port : SplitPorts(selection.ports)) {
        if (!online.serialPorts.contains(port)) return false;
    }
    return true;
}

std::vector<UsbDeviceRow> ListUsbDevices(const UsbSelection& selection) {
    const auto online = OnlineUsbDevices();
    std::vector<UsbDeviceRow> rows;
    std::set<std::wstring> used;
    // Keep saved models at the top, including unplugged devices so they can be removed.
    for (const auto& id : SplitIds(selection.ids)) {
        const auto it = online.byId.find(id);
        if (it != online.byId.end() && it->second.kind != UsbDriverKind::Serial) {
            rows.push_back({id, it->second.name, true, it->second.kind});
            used.insert(id);
        } else {
            rows.push_back({id, L"未连接", false, UsbDriverKind::Unknown});
            used.insert(id);
        }
    }
    for (const auto& port : SplitPorts(selection.ports)) {
        const auto it = online.byId.find(port);
        if (it != online.byId.end() && it->second.kind == UsbDriverKind::Serial) {
            rows.push_back({port, it->second.name, true, UsbDriverKind::Serial});
            used.insert(port);
        } else {
            rows.push_back({port, L"未连接", false, UsbDriverKind::Serial});
            used.insert(port);
        }
    }
    std::vector<UsbDeviceRow> fresh;
    for (const auto& [id, entry] : online.byId) {
        if (used.contains(id)) continue;
        fresh.push_back({id, entry.name, true, entry.kind});
    }
    auto rank = [](UsbDriverKind kind) {
        switch (kind) {
            case UsbDriverKind::WinUsb: return 0;
            case UsbDriverKind::Hid: return 1;
            case UsbDriverKind::Serial: return 2;
            default: return 3;
        }
    };
    std::sort(fresh.begin(), fresh.end(), [&](const UsbDeviceRow& a, const UsbDeviceRow& b) {
        if (rank(a.kind) != rank(b.kind)) return rank(a.kind) < rank(b.kind);
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    rows.insert(rows.end(), fresh.begin(), fresh.end());
    return rows;
}

} // namespace remote
