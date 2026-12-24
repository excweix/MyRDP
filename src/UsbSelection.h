#pragma once

#include <string>
#include <string_view>

namespace remote {

// FreeRDP's urbdrc accepts dev:vvvv:pppp#vvvv:pppp. Never pass arbitrary
// channel arguments or wildcards from a saved device record.
inline bool ValidUsbIds(std::wstring_view ids) {
    if (ids.empty() || ids.size() > 319 || ids.size() % 10 != 9) return false;
    for (size_t i = 0; i < ids.size(); ++i) {
        const auto c = ids[i];
        if (i % 10 == 4) {
            if (c != L':') return false;
        } else if (i % 10 == 9) {
            if (c != L'#') return false;
        } else if (!(c >= L'0' && c <= L'9') && !(c >= L'A' && c <= L'F')) {
            return false;
        }
    }
    return true;
}

inline bool ValidComPort(std::wstring_view port) {
    if (port.size() < 4 || port.size() > 6) return false;
    if ((port[0] != L'C' && port[0] != L'c') || (port[1] != L'O' && port[1] != L'o') ||
        (port[2] != L'M' && port[2] != L'm')) return false;
    for (size_t i = 3; i < port.size(); ++i)
        if (port[i] < L'0' || port[i] > L'9') return false;
    return true;
}

inline bool ValidSerialPorts(std::wstring_view ports) {
    if (ports.empty()) return true;
    if (ports.size() > 191) return false;
    size_t start = 0;
    while (start <= ports.size()) {
        const size_t end = ports.find(L'#', start);
        const std::wstring_view token =
            end == std::wstring_view::npos ? ports.substr(start) : ports.substr(start, end - start);
        if (!ValidComPort(token)) return false;
        if (end == std::wstring_view::npos) break;
        start = end + 1;
    }
    return true;
}

struct UsbSelection {
    bool enabled = false;
    std::wstring ids;
    std::wstring ports;

    static UsbSelection Load(std::wstring_view flag, std::wstring_view saved,
                             std::wstring_view savedPorts = {}) {
        UsbSelection result;
        if (ValidUsbIds(saved)) result.ids = saved;
        if (ValidSerialPorts(savedPorts)) result.ports = savedPorts;
        result.enabled = flag == L"1" && (!result.ids.empty() || !result.ports.empty());
        return result;
    }

    std::wstring Save() const {
        return (enabled ? L"|1|" : L"|0|") + ids;
    }

    std::wstring SavePorts() const { return ports; }

    bool HasPort(std::wstring_view port) const {
        if (ports.empty()) return false;
        size_t start = 0;
        while (start <= ports.size()) {
            const size_t end = ports.find(L'#', start);
            const std::wstring_view token =
                end == std::wstring_view::npos ? ports.substr(start) : ports.substr(start, end - start);
            if (_wcsicmp(std::wstring(token).c_str(), std::wstring(port).c_str()) == 0) return true;
            if (end == std::wstring_view::npos) break;
            start = end + 1;
        }
        return false;
    }

    void UpdateEnabled() { enabled = !ids.empty() || !ports.empty(); }

    // A selection applies to all attached devices with the same VID/PID.
    void Toggle(const std::wstring& id) {
        if (id.size() != 9 || !ValidUsbIds(id)) return;
        const auto pos = ids.find(id);
        if (pos == std::wstring::npos) {
            if (ids.size() >= 319) return;
            if (!ids.empty()) ids += L'#';
            ids += id;
        } else {
            ids.erase(pos ? pos - 1 : 0, 10);
        }
        UpdateEnabled();
    }

    void TogglePort(std::wstring port) {
        if (!ValidComPort(port)) return;
        for (auto& c : port)
            if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
        if (ports.empty()) {
            ports = port;
            UpdateEnabled();
            return;
        }
        size_t start = 0;
        while (start <= ports.size()) {
            const size_t end = ports.find(L'#', start);
            const size_t length = end == std::wstring::npos ? ports.size() - start : end - start;
            if (_wcsnicmp(ports.c_str() + start, port.c_str(), length) == 0 && length == port.size()) {
                if (start == 0) ports.erase(0, length + (end == std::wstring::npos ? 0 : 1));
                else ports.erase(start - 1, length + 1);
                UpdateEnabled();
                return;
            }
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
        if (ports.size() + 1 + port.size() > 191) return;
        ports += L'#';
        ports += port;
        UpdateEnabled();
    }
};

} // namespace remote
