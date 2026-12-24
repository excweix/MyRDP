#pragma once

#include <algorithm>
#include <chrono>

namespace remote {

// Token-bucket snapshot limiter with a small burst budget of 2 frames.
//
// The previous fixed-phase `due` deadline forced freshly decoded frames to sleep
// until the next tick even when the previous frame had already been presented,
// adding up to one full frame interval of avoidable latency after every input.
// With a 2-token bucket:
//   - after an idle gap (or foreground resume) the first two frames publish at once;
//   - sustained publishing converges strictly to 1/interval (never exceeds maxFps);
//   - a single wait never exceeds one interval;
//   - input echo frames (the screen response to a click or key) may claim one token early
//     through Expedite() so the reply never sits behind the pacing slot, while the long-run
//     average still converges to maxFps as soon as the user stops interacting.
class SnapshotPacer {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    static constexpr double kCapacity = 2.0;

    void Reset() {
        credits_ = kCapacity;
        lastRefill_ = TimePoint{};
        primed_ = false;
    }

    // Refills credits for the elapsed time since the last Ready/Published call.
    // Call with a monotonic `now`; publishing only happens when Ready() returns true.
    bool Ready(TimePoint now, std::chrono::microseconds interval) {
        Refill(now, interval);
        return credits_ >= 1.0 - 1e-9;
    }

    // Remaining wait until Ready() would become true (call right after Ready() == false).
    std::chrono::microseconds NextWait(std::chrono::microseconds interval) const {
        if (interval.count() <= 0) return std::chrono::microseconds{0};
        const double missing = std::max(0.0, 1.0 - credits_);
        const auto us = static_cast<std::chrono::microseconds::rep>(missing * interval.count());
        return std::chrono::microseconds{std::max<std::chrono::microseconds::rep>(1, us)};
    }

    // Consumes one token after a snapshot has been published.
    void Published(TimePoint now, std::chrono::microseconds interval) {
        Refill(now, interval);
        credits_ = std::max(0.0, credits_ - 1.0);
    }

    // Local input was just sent: make the next snapshot ready immediately instead of
    // waiting for the bucket to refill. Grants at most one token and never fills the
    // bucket beyond a single frame, so a burst of inputs cannot lift the frame rate
    // above maxFps for longer than the input burst itself.
    void Expedite() {
        if (credits_ < 1.0) credits_ = 1.0;
    }

private:
    void Refill(TimePoint now, std::chrono::microseconds interval) {
        if (primed_) {
            if (now > lastRefill_ && interval.count() > 0) {
                const double elapsedUs =
                    static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(now - lastRefill_).count());
                credits_ = std::min(kCapacity, credits_ + elapsedUs / static_cast<double>(interval.count()));
            }
        }
        lastRefill_ = now;
        primed_ = true;
    }

    double credits_ = kCapacity;
    TimePoint lastRefill_{};
    bool primed_ = false;
};

} // namespace remote
