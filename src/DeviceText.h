#pragma once

#include <algorithm>
#include <cmath>
#include <iterator>
#include <cwchar>
#include <string>
#include <string_view>

namespace remote {

// Preserve the existing half-width ASCII allowance. A surrogate pair counts as one full character.
constexpr int kNameMaxUnits = 7 * 2;
constexpr int kDescMaxUnits = 30 * 2;

inline std::wstring ClampTextUnits(std::wstring_view text, int maxUnits, int* used = nullptr) {
    int units = 0;
    size_t i = 0;
    while (i < text.size()) {
        const wchar_t ch = text[i];
        size_t step = 1;
        int width = (ch <= 0x7F) ? 1 : 2;
        if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < text.size() && text[i + 1] >= 0xDC00 &&
            text[i + 1] <= 0xDFFF) {
            step = 2;
            width = 2;
        }
        if (units + width > maxUnits) break;
        units += width;
        i += step;
    }
    if (used) *used = units;
    return std::wstring(text.substr(0, i));
}

// The caret follows the edit. Reserve space for the untouched suffix before
// limiting the insertion, including paste and committed IME input.
inline std::wstring LimitDeviceEdit(std::wstring_view previous, std::wstring_view current,
                                    size_t& caret, int limit) {
    auto prefix = ClampTextUnits(current, limit);
    if (prefix.size() == current.size()) return prefix;
    caret = std::min(caret, current.size());
    // A change notification can precede the selection update. For an insertion
    // recover the boundary from the old text if the reported caret is stale.
    if (current.size() > previous.size()) {
        const size_t added = current.size() - previous.size();
        if (caret < added || !previous.starts_with(current.substr(0, caret - added)) ||
            !previous.ends_with(current.substr(caret))) {
            size_t start = 0;
            while (start < previous.size() && previous[start] == current[start]) ++start;
            if (previous.substr(start) == current.substr(start + added)) caret = start + added;
        }
    }
    const auto suffix = current.substr(caret);
    if (!previous.ends_with(suffix)) {
        caret = std::min(caret, previous.size());
        return std::wstring(previous);
    }
    int reserved = 0;
    ClampTextUnits(suffix, limit, &reserved);
    prefix = ClampTextUnits(current.substr(0, caret), limit - reserved);
    caret = prefix.size();
    return prefix.append(suffix);
}

inline void SplitTransferRate(double bytesPerSecond, std::wstring& value, std::wstring& unit) {
    constexpr const wchar_t* units[] = {L"B/s", L"KB/s", L"MB/s", L"GB/s", L"TB/s", L"PB/s", L"EB/s"};
    double rate = std::max(0.0, bytesPerSecond);
    size_t scale = 0;
    // Promote before rounding to four digits, even in the 1000..1023 range.
    while (rate >= 999.5 && scale + 1 < std::size(units)) {
        rate /= 1024.0;
        ++scale;
    }
    wchar_t text[16]{};
    if (scale && std::round(rate * 10) < 1000)
        std::swprintf(text, 16, L"%.1f", rate);
    else
        std::swprintf(text, 16, L"%.0f", std::min(rate, 999.0));
    value = text;
    unit = units[scale];
}

} // namespace remote
