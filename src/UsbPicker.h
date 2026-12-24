#pragma once
#include "UsbSelection.h"
#include <vector>

namespace remote {

enum class UsbDriverKind { Unknown, WinUsb, Hid, Serial };

struct UsbDeviceRow {
    std::wstring id;
    std::wstring name;
    bool online = false;
    UsbDriverKind kind = UsbDriverKind::Unknown;
};

const wchar_t* UsbDriverLabel(UsbDriverKind kind);
std::vector<UsbDeviceRow> ListUsbDevices(const UsbSelection& selection);
bool UsbSelectionPresent(const UsbSelection& selection);
}  // namespace remote
