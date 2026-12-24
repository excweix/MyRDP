#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace remote {

// Windows HID API buffers ALWAYS start with a Report ID byte, and HidP_GetCaps
// lengths (Input/Output/FeatureReportByteLength) ALWAYS include that byte, even
// when the device uses no Report IDs (byte[0] is then a dummy 0x00).
// USB URB payloads do NOT carry a dummy Report ID byte: for a non-ID device, a
// 64-byte USB report corresponds to a 65-byte Windows HID buffer.
// Passing ReadFile output straight into a USB interrupt URB shifts every byte by
// one for non-ID devices; passing USB length straight to HidD_SetOutputReport
// fails HIDCLASS length validation.

// Build a Windows HID buffer from a USB wire report.
// `winCapsLen` is the matching HIDP_CAPS report byte length (0 = infer from usbLen).
// `reportId` is used only when `usesIds` is true (for interrupt OUT callers pass usbData[0]).
// Returns the buffer size in bytes to pass to HidD_* / WriteFile (`out` is resized to it).
inline size_t HidUsbToWinReport(bool usesIds, std::uint16_t winCapsLen, std::uint8_t reportId,
                               const std::uint8_t* usbData, size_t usbLen,
                               std::vector<std::uint8_t>& out) {
    size_t winLen = winCapsLen ? static_cast<size_t>(winCapsLen)
                              : (usesIds ? usbLen : usbLen + 1);
    if (winLen < 1) winLen = 1;
    out.assign(winLen, 0);
    if (usesIds) {
        const size_t copy = usbLen < winLen ? usbLen : winLen;
        if (copy && usbData) std::memcpy(out.data(), usbData, copy);
        out[0] = reportId;
    } else {
        out[0] = 0;
        const size_t cap = winLen - 1;
        const size_t copy = usbLen < cap ? usbLen : cap;
        if (copy && usbData) std::memcpy(out.data() + 1, usbData, copy);
    }
    return winLen;
}

// Extract USB wire payload from a Windows HID ReadFile / HidD_Get* buffer.
// Copies at most `outCapacity` bytes to `out`; returns bytes written to `out`.
inline size_t HidWinToUsbReport(bool usesIds, const std::uint8_t* winData, size_t winGot,
                               std::uint8_t* out, size_t outCapacity) {
    if (!winData || !winGot || !out || !outCapacity) return 0;
    const std::uint8_t* src = usesIds ? winData : (winData + 1);
    const size_t avail = usesIds ? winGot : (winGot - 1);
    const size_t n = avail < outCapacity ? avail : outCapacity;
    if (n) std::memcpy(out, src, n);
    return n;
}

} // namespace remote
