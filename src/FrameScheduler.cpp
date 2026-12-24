#include "FrameScheduler.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace remote {

void FrameBufferPool::Changes::Add(FrameRegion r) {
    auto area = [](FrameRegion a) { return (a.right - a.left) * (a.bottom - a.top); };
    for (std::size_t i = 0; i < count;) {
        const auto a = rects[i];
        const FrameRegion merged{std::min(a.left, r.left), std::min(a.top, r.top),
                                 std::max(a.right, r.right), std::max(a.bottom, r.bottom)};
        if (area(merged) <= area(a) + area(r) || count == rects.size()) {
            r = merged;
            rects[i] = rects[--count];
            i = 0;
        } else ++i;
    }
    rects[count++] = r;
}

std::shared_ptr<std::uint8_t> FrameBufferPool::Snapshot(const std::uint8_t* source,
    std::size_t width, std::size_t height, std::size_t stride, FrameRegion damage, std::size_t* copied) {
    if (!source || !width || !height || width > stride / 4 ||
        height > std::numeric_limits<std::size_t>::max() / stride) return {};
    const auto pitch = width * 4;
    const auto bytes = pitch * height;
    const FrameRegion full{0, 0, width, height};
    if (width_ != width || size_ != bytes || damage.left >= damage.right ||
        damage.top >= damage.bottom || damage.right > width || damage.bottom > height)
        damage = full;
    width_ = width;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        auto& changes = pending_[i];
        if (!slots_[i] || damage == full) {
            changes.count = 0;
            changes.Add(full);
        } else changes.Add(damage);
    }
    auto storage = AcquireSlot(bytes);
    if (!storage) return {};
    Changes extra;
    extra.Add(full);
    auto* changes = &extra;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i] == storage) {
            if (i == 2) lastOverflowUse_ = std::chrono::steady_clock::now();
            changes = &pending_[i];
            break;
        }
    }
    if (copied) *copied = 0;
    for (std::size_t i = 0; i < changes->count; ++i) {
        const auto region = changes->rects[i];
        const auto line = (region.right - region.left) * 4;
        const auto rows = region.bottom - region.top;
        if (copied) *copied += rows * line;
        if (line == pitch && stride == pitch) {
            std::memcpy(storage.get() + region.top * pitch, source + region.top * pitch, rows * pitch);
        } else {
            for (auto y = region.top; y < region.bottom; ++y)
                std::memcpy(storage.get() + y * pitch + region.left * 4,
                            source + y * stride + region.left * 4, line);
        }
    }
    changes->count = 0;
    return storage;
}

FrameScheduler::FrameScheduler(std::uint32_t maxFps) {
    SetMaxFps(maxFps);
}

void FrameScheduler::SetMaxFps(std::uint32_t maxFps) {
    const auto safeFps = std::max<std::uint32_t>(1, maxFps);
    std::scoped_lock lock(mutex_);
    minFrameInterval_ = std::chrono::microseconds(1000000 / safeFps);
}

std::chrono::microseconds FrameScheduler::SnapshotInterval() const {
    std::scoped_lock lock(mutex_);
    return minFrameInterval_;
}

void FrameScheduler::Reset() {
    std::scoped_lock lock(mutex_);
    latest_.reset();
    droppedFrames_ = 0;
    delivered_ = false;
}

void FrameScheduler::PauseDelivery() {
    std::scoped_lock lock(mutex_);
    // The first queued frame opens the desktop. Once the UI has a snapshot
    // of its own, any newer queued copy is superseded by the resume refresh.
    if (delivered_) latest_.reset();
}

bool FrameScheduler::Submit(DirtyFrame frame) {
    std::scoped_lock lock(mutex_);
    const bool wake = !latest_;
    if (!wake) {
        ++droppedFrames_;
        // The UI never saw the replaced frame. Its damage still needs painting.
        if (latest_->width != frame.width || latest_->height != frame.height) {
            frame.damage = {};
        } else {
            PendingDamage combined;
            combined.Add(latest_->damage, frame.width, frame.height);
            combined.Add(frame.damage, frame.width, frame.height);
            frame.damage = combined.region;
        }
    }
    latest_ = std::move(frame);
    return wake;
}

std::optional<DirtyFrame> FrameScheduler::TakeForRender() {
    std::scoped_lock lock(mutex_);
    // The producer already paced snapshots. A second throttle here delays the last update.
    if (latest_) delivered_ = true;
    auto result = std::move(latest_);
    latest_.reset();
    return result;
}

std::uint64_t FrameScheduler::DroppedFrames() const {
    std::scoped_lock lock(mutex_);
    return droppedFrames_;
}

} // namespace remote
