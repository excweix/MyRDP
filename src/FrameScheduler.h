#pragma once

#include <chrono>
#include <algorithm>
#include <array>
#include <new>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>

namespace remote {

struct FrameRegion {
    std::size_t left, top, right, bottom;
    bool operator==(const FrameRegion&) const = default;
};

struct DirtyFrame {
    std::uint64_t sequence = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t stride = 0;
    std::shared_ptr<const std::uint8_t> pixels;
    std::chrono::steady_clock::time_point receivedAt{};
    FrameRegion damage{}; // Empty means repaint the full viewport.
};

// Only the decode thread acquires buffers. Published frames keep shared ownership
// until both the scheduler and the paint window have released their snapshots.
class FrameBufferPool final {
public:
    // Each slot accumulates all damage since it was last written, including skipped frames.
    std::shared_ptr<std::uint8_t> Snapshot(const std::uint8_t* source, std::size_t width,
        std::size_t height, std::size_t stride, FrameRegion damage, std::size_t* copied = nullptr);

    // Keep two hot buffers, but let go of an occasional third one once
    // the UI has caught up and it has not been used for two seconds.
    void TrimOverflow(std::chrono::steady_clock::time_point now) {
        if (slots_[2].use_count() == 1 && now - lastOverflowUse_ >= std::chrono::seconds(2))
            slots_[2].reset();
    }

    void TrimIdle() {
        for (auto& slot : slots_) if (slot.use_count() == 1) slot.reset();
    }

    std::size_t RetainedBytes() const {
        std::size_t total = 0;
        for (const auto& slot : slots_) if (slot) total += size_;
        return total;
    }

    std::shared_ptr<std::uint8_t> Acquire(std::size_t bytes) {
        width_ = 0;
        return AcquireSlot(bytes);
    }

private:
    std::shared_ptr<std::uint8_t> AcquireSlot(std::size_t bytes) {
        if (bytes != size_) {
            slots_ = {};
            size_ = bytes;
        }
        for (auto& slot : slots_) {
            if (slot.use_count() == 1) return slot;
            if (!slot) {
                slot = Allocate(bytes);
                return slot;
            }
        }
        return Allocate(bytes); // Extra consumer holding an old snapshot.
    }

    // Keep distant updates separate across buffer rotations. Bound both
    // bookkeeping and memcpy calls when an old slot has been held for a while.
    struct Changes {
        std::array<FrameRegion, 4> rects{};
        std::size_t count = 0;
        void Add(FrameRegion r);
    };
    std::array<Changes, 3> pending_{};
    std::chrono::steady_clock::time_point lastOverflowUse_{};
    std::size_t width_ = 0;
    static std::shared_ptr<std::uint8_t> Allocate(std::size_t bytes) {
        return {new (std::nothrow) std::uint8_t[bytes], std::default_delete<std::uint8_t[]>()};
    }

    std::array<std::shared_ptr<std::uint8_t>, 3> slots_{};
    std::size_t size_ = 0;
};

// Damage is merged before copying. A deferred last update is flushed by the worker timeout.
struct PendingDamage {
    FrameRegion region{};
    bool pending = false;
    void Add(FrameRegion r, std::size_t w, std::size_t h) {
        if (r.left >= r.right || r.top >= r.bottom || r.right > w || r.bottom > h)
            r = {0, 0, w, h};
        if (!pending) region = r;
        else region = {std::min(region.left, r.left), std::min(region.top, r.top),
                       std::max(region.right, r.right), std::max(region.bottom, r.bottom)};
        pending = true;
    }
};

// UI thread only. Count distinct successfully blitted frames over the last second.
struct DisplayRate {
    std::array<std::uint64_t, 128> stamps{};
    std::uint64_t last = 0;
    unsigned head = 0, size = 0;
    bool Painted(std::uint64_t sequence, std::uint64_t ms) {
        if (sequence == last) return false;
        last = sequence;
        stamps[head++ % stamps.size()] = ms;
        if (size < stamps.size()) ++size;
        return true;
    }
    unsigned Fps(std::uint64_t ms) const {
        unsigned n = 0;
        while (n < size && ms - stamps[(head - n - 1) % stamps.size()] < 1000) ++n;
        return n;
    }
};

class FrameScheduler final {
public:
    explicit FrameScheduler(std::uint32_t maxFps = 60);

    void SetMaxFps(std::uint32_t maxFps);
    std::chrono::microseconds SnapshotInterval() const;
    bool Submit(DirtyFrame frame); // true only when the UI needs a wakeup
    void Reset();
    void PauseDelivery();
    std::optional<DirtyFrame> TakeForRender();
    std::uint64_t DroppedFrames() const;

private:
    mutable std::mutex mutex_;
    std::optional<DirtyFrame> latest_;
    bool delivered_ = false;
    std::chrono::microseconds minFrameInterval_{16666};
    std::uint64_t droppedFrames_ = 0;
};

} // namespace remote
