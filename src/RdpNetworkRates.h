#pragma once

#include <cstdint>

namespace remote {

// Only increase an undersized send queue during sustained, expensive file
// writes. Leave low-latency sessions and larger OS buffers alone.
constexpr int FileSendBufferTarget(int current, std::uint32_t ideal, std::uint64_t bytes,
                                   std::uint64_t calls, std::uint64_t sendUs,
                                   std::uint64_t windowUs) {
    constexpr int limit = 512 * 1024;
    if (current <= 0 || current >= limit ||
        ideal == UINT32_MAX || bytes < 512 * 1024 || calls < 2 ||
        windowUs < 500000 || sendUs < windowUs / 10)
        return 0;
    // A 1 MiB response can block the event thread repeatedly on a small
    // socket. Allow a bounded burst when most of the interval was spent sending.
    if (sendUs >= windowUs / 2 && ideal < 256 * 1024) ideal = 256 * 1024;
    if (ideal <= std::uint32_t(current)) return 0;
    return ideal > limit ? limit : int(ideal);
}

constexpr std::uint64_t DriveMiBpsX100(std::uint64_t bytes, std::uint64_t windowMs) {
    return windowMs ? bytes * 100000ull / windowMs / 1048576ull : 0;
}

// Windows TCP_INFO reports the transport's ACK-based RTT estimate in microseconds.
// Zero means no usable sample. A valid sub-millisecond sample displays as <1 ms.
constexpr long TcpAckRttMs(std::uint32_t us) {
    if (!us || us == UINT32_MAX) return -1;
    return us < 1000 ? 0 : static_cast<long>((std::uint64_t(us) + 500) / 1000);
}

// One observation per successful TCP_INFO sample while the network tip is open.
// Keep the native microseconds until display, including sub-millisecond samples.
struct HoverRtt {
    std::uint64_t sumUs = 0, count = 0;
    std::uint32_t currentUs = 0, deltaUs = 0;
    bool hasDelta = false;

    void Observe(std::uint32_t us) {
        const bool valid = TcpAckRttMs(us) >= 0;
        hasDelta = valid && currentUs != 0;
        deltaUs = hasDelta ? (us >= currentUs ? us - currentUs : currentUs - us) : 0;
        currentUs = valid ? us : 0;
        if (valid) {
            sumUs += us;
            ++count;
        }
    }
    double MeanMs() const { return count ? static_cast<double>(sumUs) / count / 1000.0 : 0; }
};

struct TransferRates {
    double upload = 0;
    double download = 0;
};

// A sampler belongs to one session. Counter snapshots include compressed
// traffic on that session's TCP socket, and idle intervals report zero.
class RdpNetworkRates final {
public:
    TransferRates Sample(std::uint64_t sent, std::uint64_t received, double seconds) {
        TransferRates result;
        if (initialized_ && seconds > 0) {
            if (sent >= sent_) result.upload = static_cast<double>(sent - sent_) / seconds;
            if (received >= received_) result.download = static_cast<double>(received - received_) / seconds;
        }
        sent_ = sent;
        received_ = received;
        initialized_ = true;
        return result;
    }

private:
    std::uint64_t sent_ = 0;
    std::uint64_t received_ = 0;
    bool initialized_ = false;
};

} // namespace remote
