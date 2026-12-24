#pragma once

#include <windows.h>
#include <initguid.h>
#include <setupapi.h>
#include <devguid.h>
#include <devpkey.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <hidpi.h>

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace remote {

struct HidCapabilities {
    uint16_t usagePage = 0;
    uint16_t usage = 0;
    uint16_t inputLen = 0;
    uint16_t outputLen = 0;
    uint16_t featureLen = 0;
    std::vector<HIDP_BUTTON_CAPS> inputButtons;
    std::vector<HIDP_VALUE_CAPS> inputValues;
    std::vector<HIDP_BUTTON_CAPS> outputButtons;
    std::vector<HIDP_VALUE_CAPS> outputValues;
    std::vector<HIDP_BUTTON_CAPS> featureButtons;
    std::vector<HIDP_VALUE_CAPS> featureValues;
    std::vector<HIDP_LINK_COLLECTION_NODE> nodes;
};

struct HidDeviceInfo {
    std::wstring path;
    std::wstring container;
    std::wstring name;
    std::wstring manufacturer;
    std::wstring product;
    std::wstring serial;
    uint16_t vendor = 0;
    uint16_t productId = 0;
    uint16_t version = 0;
    uint16_t usagePage = 0;
    uint16_t usage = 0;
    bool blocked = false;
    HidCapabilities caps;
};

struct SerialPortInfo {
    std::wstring port;
    std::wstring name;
    uint16_t vendor = 0;
    uint16_t product = 0;
};

inline bool ParseHex4(const wchar_t* p, uint16_t& value) {
    uint16_t v = 0;
    for (int i = 0; i < 4; ++i) {
        const wchar_t c = p[i];
        v <<= 4;
        if (c >= L'0' && c <= L'9') v |= static_cast<uint16_t>(c - L'0');
        else if (c >= L'a' && c <= L'f') v |= static_cast<uint16_t>(c - L'a' + 10);
        else if (c >= L'A' && c <= L'F') v |= static_cast<uint16_t>(c - L'A' + 10);
        else return false;
    }
    value = v;
    return true;
}

inline bool ParseVidPid(std::wstring_view text, uint16_t& vid, uint16_t& pid) {
    for (size_t pos = 0; pos + 13 <= text.size(); ++pos) {
        if (text[pos] == L'V' || text[pos] == L'v') {
            if ((text[pos + 1] == L'I' || text[pos + 1] == L'i') &&
                (text[pos + 2] == L'D' || text[pos + 2] == L'd') && text[pos + 3] == L'_') {
                for (size_t pos2 = pos + 8; pos2 + 8 <= text.size(); ++pos2) {
                    if ((text[pos2] == L'P' || text[pos2] == L'p') &&
                        (text[pos2 + 1] == L'I' || text[pos2 + 1] == L'i') &&
                        (text[pos2 + 2] == L'D' || text[pos2 + 2] == L'd') && text[pos2 + 3] == L'_') {
                        uint16_t v = 0, p = 0;
                        if (ParseHex4(text.data() + pos + 4, v) && ParseHex4(text.data() + pos2 + 4, p)) {
                            vid = v;
                            pid = p;
                            return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

inline bool IsUsbId(std::wstring_view path, uint16_t& vid, uint16_t& pid) {
    return path.starts_with(L"USB\\VID_") && ParseVidPid(path, vid, pid);
}

inline std::wstring DeviceStringProperty(HDEVINFO set, SP_DEVINFO_DATA& info, const DEVPROPKEY& key) {
    wchar_t buffer[512]{};
    DEVPROPTYPE type{};
    if (!SetupDiGetDevicePropertyW(set, &info, &key, &type, reinterpret_cast<BYTE*>(buffer),
                                   sizeof(buffer), nullptr, 0) || type != DEVPROP_TYPE_STRING) {
        return {};
    }
    buffer[511] = 0;
    return buffer;
}

inline std::wstring RegistryStringProperty(HDEVINFO set, SP_DEVINFO_DATA& info, DWORD property) {
    wchar_t buffer[512]{};
    if (!SetupDiGetDeviceRegistryPropertyW(set, &info, property, nullptr,
                                           reinterpret_cast<BYTE*>(buffer), sizeof(buffer), nullptr)) {
        return {};
    }
    buffer[511] = 0;
    return buffer;
}

inline bool IsWinUsbService(const wchar_t* service) {
    return _wcsicmp(service, L"WinUSB") == 0 || _wcsicmp(service, L"libusbK") == 0 ||
           _wcsicmp(service, L"libusb0") == 0;
}

// Keys are (VID << 16) | PID of devices that have a WinUSB/libusbK/libusb0 interface.
inline std::set<uint32_t> WinUsbVidPids() {
    std::set<uint32_t> result;
    const HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr,
                                              DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return result;
    SP_DEVINFO_DATA info{};
    info.cbSize = sizeof(info);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); ++i) {
        wchar_t instance[512]{};
        if (!SetupDiGetDeviceInstanceIdW(set, &info, instance, 512, nullptr)) continue;
        uint16_t vid = 0, pid = 0;
        if (!IsUsbId(instance, vid, pid)) continue;
        wchar_t service[128]{};
        SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_SERVICE, nullptr,
                                          reinterpret_cast<BYTE*>(service), sizeof(service), nullptr);
        if (IsWinUsbService(service)) result.insert((static_cast<uint32_t>(vid) << 16) | pid);
    }
    SetupDiDestroyDeviceInfoList(set);
    return result;
}

inline bool IsBlockedHidUsage(uint16_t usagePage, uint16_t usage) {
    if (usagePage != 0x01) return false;
    return usage == 0x01 || usage == 0x02 || usage == 0x06 || usage == 0x07;
}

inline bool HidIoOpenable(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    }
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

template <typename Cap>
inline void QueryCapsArray(PHIDP_PREPARSED_DATA pp, HIDP_REPORT_TYPE type, USHORT count,
                           std::vector<Cap>& out,
                           NTSTATUS(*query)(HIDP_REPORT_TYPE, Cap*, USHORT*, PHIDP_PREPARSED_DATA)) {
    out.clear();
    if (!count) return;
    out.resize(count);
    USHORT len = count;
    if (query(type, out.data(), &len, pp) == HIDP_STATUS_SUCCESS) out.resize(len);
    else out.clear();
}

inline std::vector<HidDeviceInfo> EnumerateHidDevices() {
    std::vector<HidDeviceInfo> all;
    const HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_HID, nullptr, nullptr,
                                              DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return all;
    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &GUID_DEVINTERFACE_HID, i, &iface); ++i) {
        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &required, nullptr);
        if (!required) continue;
        std::vector<BYTE> storage(required);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA info{};
        info.cbSize = sizeof(info);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, required, nullptr, &info)) continue;
        HidDeviceInfo dev;
        dev.path = detail->DevicePath;
        std::wstring parent = DeviceStringProperty(set, info, DEVPKEY_Device_Parent);
        dev.container = parent.empty() ? dev.path : parent;
        dev.name = DeviceStringProperty(set, info, DEVPKEY_Device_FriendlyName);
        if (dev.name.empty()) dev.name = RegistryStringProperty(set, info, SPDRP_FRIENDLYNAME);
        if (dev.name.empty()) dev.name = DeviceStringProperty(set, info, DEVPKEY_Device_BusReportedDeviceDesc);

        HANDLE h = CreateFileW(dev.path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES attrs{};
        attrs.Size = sizeof(attrs);
        if (!HidD_GetAttributes(h, &attrs)) {
            CloseHandle(h);
            continue;
        }
        dev.vendor = attrs.VendorID;
        dev.productId = attrs.ProductID;
        dev.version = attrs.VersionNumber;

        PHIDP_PREPARSED_DATA pp = nullptr;
        if (!HidD_GetPreparsedData(h, &pp)) {
            CloseHandle(h);
            continue;
        }
        HIDP_CAPS caps{};
        if (HidP_GetCaps(pp, &caps) != HIDP_STATUS_SUCCESS) {
            HidD_FreePreparsedData(pp);
            CloseHandle(h);
            continue;
        }
        dev.usagePage = caps.UsagePage;
        dev.usage = caps.Usage;
        dev.blocked = IsBlockedHidUsage(dev.usagePage, dev.usage);
        if (dev.blocked) {
            // Keep the group exclusion, but never query strings on a mouse or keyboard.
            HidD_FreePreparsedData(pp);
            CloseHandle(h);
            all.push_back(std::move(dev));
            continue;
        }
        dev.caps.usagePage = caps.UsagePage;
        dev.caps.usage = caps.Usage;
        dev.caps.inputLen = caps.InputReportByteLength;
        dev.caps.outputLen = caps.OutputReportByteLength;
        dev.caps.featureLen = caps.FeatureReportByteLength;
        QueryCapsArray(pp, HidP_Input, caps.NumberInputButtonCaps, dev.caps.inputButtons, HidP_GetButtonCaps);
        QueryCapsArray(pp, HidP_Input, caps.NumberInputValueCaps, dev.caps.inputValues, HidP_GetValueCaps);
        QueryCapsArray(pp, HidP_Output, caps.NumberOutputButtonCaps, dev.caps.outputButtons, HidP_GetButtonCaps);
        QueryCapsArray(pp, HidP_Output, caps.NumberOutputValueCaps, dev.caps.outputValues, HidP_GetValueCaps);
        QueryCapsArray(pp, HidP_Feature, caps.NumberFeatureButtonCaps, dev.caps.featureButtons, HidP_GetButtonCaps);
        QueryCapsArray(pp, HidP_Feature, caps.NumberFeatureValueCaps, dev.caps.featureValues, HidP_GetValueCaps);
        if (caps.NumberLinkCollectionNodes) {
            dev.caps.nodes.resize(caps.NumberLinkCollectionNodes);
            ULONG len = caps.NumberLinkCollectionNodes;
            if (HidP_GetLinkCollectionNodes(dev.caps.nodes.data(), &len, pp) != HIDP_STATUS_SUCCESS)
                dev.caps.nodes.clear();
        }
        HidD_FreePreparsedData(pp);

        auto readString = [&](BOOLEAN(*fn)(HANDLE, PVOID, ULONG), std::wstring& out) {
            wchar_t buffer[256]{};
            if (fn(h, buffer, sizeof(buffer))) {
                buffer[255] = 0;
                out = buffer;
            }
        };
        readString(HidD_GetManufacturerString, dev.manufacturer);
        readString(HidD_GetProductString, dev.product);
        readString(HidD_GetSerialNumberString, dev.serial);
        CloseHandle(h);
        all.push_back(std::move(dev));
    }
    SetupDiDestroyDeviceInfoList(set);

    // One passable collection per USB interface; skip any interface that exposes a keyboard/mouse.
    std::map<std::wstring, bool> blockedGroups;
    for (const auto& dev : all) {
        if (dev.blocked) blockedGroups[dev.container] = true;
    }
    std::map<std::wstring, std::vector<size_t>> groups;
    for (size_t i = 0; i < all.size(); ++i) groups[all[i].container].push_back(i);

    std::vector<HidDeviceInfo> result;
    for (auto& [container, indices] : groups) {
        if (blockedGroups[container]) continue;
        std::sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
            const auto& da = all[a];
            const auto& db = all[b];
            const bool va = da.usagePage >= 0xFF00;
            const bool vb = db.usagePage >= 0xFF00;
            if (va != vb) return va;
            return static_cast<int>(da.caps.inputLen) + da.caps.outputLen + da.caps.featureLen >
                   static_cast<int>(db.caps.inputLen) + db.caps.outputLen + db.caps.featureLen;
        });
        for (size_t index : indices) {
            HidDeviceInfo dev = all[index];
            if (!HidIoOpenable(dev.path)) continue;
            if (dev.product.empty()) dev.product = dev.name;
            if (dev.name.empty()) dev.name = dev.product;
            if (dev.name.empty()) dev.name = L"HID 设备";
            if (dev.name.size() > 48) dev.name = dev.name.substr(0, 47) + L"…";
            result.push_back(std::move(dev));
            break;
        }
    }
    std::sort(result.begin(), result.end(), [](const HidDeviceInfo& a, const HidDeviceInfo& b) {
        if (a.vendor != b.vendor) return a.vendor < b.vendor;
        if (a.productId != b.productId) return a.productId < b.productId;
        return a.path < b.path;
    });
    return result;
}

inline std::vector<SerialPortInfo> EnumerateUsbSerialPorts() {
    std::vector<SerialPortInfo> result;
    const HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return result;
    SP_DEVINFO_DATA info{};
    info.cbSize = sizeof(info);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); ++i) {
        DWORD size = 0;
        SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_HARDWAREID, nullptr, nullptr, 0, &size);
        if (!size) continue;
        std::vector<BYTE> storage(size + sizeof(wchar_t));
        if (!SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_HARDWAREID, nullptr, storage.data(), size, nullptr))
            continue;
        bool usb = false;
        uint16_t vid = 0, pid = 0;
        const auto* ids = reinterpret_cast<const wchar_t*>(storage.data());
        for (size_t pos = 0; ids[pos]; pos += wcslen(ids + pos) + 1) {
            if (IsUsbId(ids + pos, vid, pid)) {
                usb = true;
                break;
            }
        }
        if (!usb) continue;
        std::wstring port;
        const HKEY key = SetupDiOpenDevRegKey(set, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key != INVALID_HANDLE_VALUE) {
            wchar_t buffer[64]{};
            DWORD length = sizeof(buffer);
            DWORD type = 0;
            if (RegQueryValueExW(key, L"PortName", nullptr, &type, reinterpret_cast<LPBYTE>(buffer),
                                 &length) == ERROR_SUCCESS && type == REG_SZ) {
                buffer[63] = 0;
                port = buffer;
            }
            RegCloseKey(key);
        }
        if (port.size() < 4 || _wcsnicmp(port.c_str(), L"COM", 3) != 0) continue;
        bool digits = true;
        for (size_t k = 3; k < port.size(); ++k) {
            if (port[k] < L'0' || port[k] > L'9') {
                digits = false;
                break;
            }
        }
        if (!digits) continue;
        SerialPortInfo item;
        item.port = port;
        item.vendor = vid;
        item.product = pid;
        item.name = RegistryStringProperty(set, info, SPDRP_FRIENDLYNAME);
        if (item.name.empty()) item.name = DeviceStringProperty(set, info, DEVPKEY_Device_FriendlyName);
        if (item.name.empty()) item.name = port;
        const std::wstring suffix = L" (" + port + L")";
        if (item.name.size() > suffix.size() &&
            _wcsicmp(item.name.c_str() + item.name.size() - suffix.size(), suffix.c_str()) == 0) {
            item.name.resize(item.name.size() - suffix.size());
        }
        result.push_back(std::move(item));
    }
    SetupDiDestroyDeviceInfoList(set);
    std::sort(result.begin(), result.end(), [](const SerialPortInfo& a, const SerialPortInfo& b) {
        return a.port < b.port;
    });
    return result;
}

} // namespace remote
