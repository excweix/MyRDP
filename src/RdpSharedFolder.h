#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>
#include <freerdp/channels/rdpdr.h>
#include <string_view>
#include <freerdp/input.h>
#include <freerdp/scancode.h>

namespace remote {

// RDPDR completion header, successful IoStatus and a length-prefixed read.
inline bool DriveReadPayload(const BYTE* data, size_t size) {
    if (!data || size <= 20) return false;
    UINT16 component{}, packet{};
    UINT32 status{}, length{};
    std::memcpy(&component, data, 2);
    std::memcpy(&packet, data + 2, 2);
    std::memcpy(&status, data + 12, 4);
    std::memcpy(&length, data + 16, 4);
    return component == RDPDR_CTYP_CORE && packet == PAKID_CORE_DEVICE_IOCOMPLETION &&
           status == 0 && length == size - 20;
}

// Use only the fixed redirected drive name. No local path, clipboard or shell command.
inline constexpr std::wstring_view SharedFolderPath = LR"(\\tsclient\MyRDP)";

class SharedFolderOpener {
    // The worker pumps the RDP channel while the remote Run dialog opens.
    static constexpr uint64_t Idle = 0, Requested = 1;
    std::atomic<uint64_t>& phase_;

public:
    explicit SharedFolderOpener(std::atomic<uint64_t>& phase) : phase_(phase) {}

    bool Request() {
        uint64_t idle = Idle;
        return phase_.compare_exchange_strong(idle, Requested);
    }

    void Cancel() { phase_ = Idle; }

    template<class Key, class Unicode>
    void Advance(uint64_t now, Key key, Unicode unicode) {
        uint64_t phase = phase_.load();
        if (phase == Idle) return;
        if (phase == Requested) {
            if (!phase_.compare_exchange_strong(phase, now + 500)) return;
            constexpr auto win = RDP_SCANCODE_CODE(RDP_SCANCODE_LWIN);
            if (!key(KBD_FLAGS_EXTENDED, win)) {
                Cancel();
                return;
            }
            const bool run = key(0, RDP_SCANCODE_KEY_R) && key(KBD_FLAGS_RELEASE, RDP_SCANCODE_KEY_R);
            if (!key(KBD_FLAGS_EXTENDED | KBD_FLAGS_RELEASE, win) || !run) Cancel();
            return;
        }
        if (now < phase || !phase_.compare_exchange_strong(phase, Idle)) return;
        // Avoid delayed input after sleep or a stalled connection.
        if (now - phase > 1000) return;
        for (wchar_t ch : SharedFolderPath) {
            if (!unicode(0, ch) || !unicode(KBD_FLAGS_RELEASE, ch)) return;
        }
        if (key(0, RDP_SCANCODE_RETURN)) key(KBD_FLAGS_RELEASE, RDP_SCANCODE_RETURN);
    }
};

} // namespace remote
