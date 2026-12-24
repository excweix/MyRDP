#pragma once

#include "FrameScheduler.h"
#include "RdpNetworkRates.h"
#include "RdpTypes.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace remote {

enum class SessionState {
    Disconnected,
    Connecting,
    Connected,
    Reconnecting,
    Failed,
};

struct RdpServerCertificate {
    std::wstring host;
    std::uint16_t port = 0;
    std::wstring commonName;
    std::wstring subject;
    std::wstring issuer;
    std::wstring fingerprint;
    std::wstring previousFingerprint;
    bool changed = false;
};

struct RdpNetworkStatus {
    bool available = false;
    bool rttAvailable = false;
    double uploadBytesPerSecond = 0;
    double downloadBytesPerSecond = 0;
    long bandwidthKbps = 0;
    long rttMs = 0;
};

enum class DetailMode { Closed, Latency, Traffic, Pipeline, Decode, Encoding, Frames };

constexpr bool IsNetworkDetail(DetailMode mode) {
    return mode == DetailMode::Latency || mode == DetailMode::Traffic;
}

struct EncodingStats {
    std::uint64_t commands = 0, bytes = 0, streams = 0, regions = 0, qpSum = 0, qpCount = 0;
};

struct SessionDetails {
    std::uint64_t gfx = 0, updates = 0, copies = 0, copied = 0, full = 0, dropped = 0;
    std::uint64_t painted = 0, area = 0, pixels = 0, bufferBytes = 0;
    double copyMs = 0, queueMs = 0, paintMs = 0, gfxMs = 0;
    unsigned commands = 0, decodes = 0;
    double decodeTotalMs = 0, decodeMaxMs = 0;
    EncodingStats encoding;
    unsigned fpsLimit = 0, gfxVersion = 0;
    bool preferHardware = false, preferHevc = false;
    std::array<double, 128> intervals{};
    unsigned intervalCount = 0;
    bool tcp = false, protocol = false;
    std::uint64_t rx = 0, tx = 0, packetsIn = 0, packetsOut = 0;
    HoverRtt rtt;
    TransferRates rates;
    unsigned minUs = 0, retrans = 0, timeouts = 0, reordered = 0;
    unsigned fast = 0, dup = 0, inFlight = 0, cwnd = 0;
    unsigned serverBaseMs = 0, serverAverageMs = 0, bandwidthKbps = 0;
    int tunnel = -1;
    unsigned protocolId = ~0u;
    int keepAliveSeconds = 0;
    bool keepAliveApplied = false;
};

class RdpSession final {
public:
    using StateCallback = std::function<void(SessionState, const std::wstring&)>;
    using FrameCallback = std::function<void()>;
    using CertificateCallback = std::function<bool(const RdpServerCertificate&)>;

    RdpSession();
    ~RdpSession();

    RdpSession(const RdpSession&) = delete;
    RdpSession& operator=(const RdpSession&) = delete;

    bool Connect(RdpSessionOptions options, StateCallback stateCallback, FrameCallback frameCallback,
                 CertificateCallback certificateCallback = {});
    void Disconnect();
    void SetForeground(bool enabled, bool minimized = false);
    bool ClipboardSelected() const { return clipboardSelected_.load(); }
    void NotifyClipboardChange();
    bool IsForeground() const { return foreground_.load(); }
    bool HasFrame() const { return frameReady_.load(); }
    void SetDisplayOptions(RdpDisplayOptions options);
    std::optional<DirtyFrame> TakeLatestFrame();
    SessionState State() const noexcept;
    static constexpr unsigned NoCodec = ~0u;
    // Separate from RDPGFX wire IDs, which overlap the legacy surface codec IDs.
    static constexpr unsigned BitmapCodec = 0x10000, NsCodec = 0x10001;
    static constexpr unsigned GfxPending = 0x10002;
    void RecordDecode(unsigned codec, int hardware, double milliseconds = -1);
    void SetDetails(DetailMode mode);
    DetailMode DetailsMode() const { return detailMode_.load(std::memory_order_relaxed); }
    SessionDetails ReadDetails();
    template<class F> void Collect(DetailMode mode, F collect) {
        if (DetailsMode() != mode) return;
        std::scoped_lock lock(detailMutex_);
        if (DetailsMode() == mode) collect(details_);
    }
    std::wstring VideoStatus() const;
    std::wstring VideoStatusWithFps(unsigned fps) const;
    RdpNetworkStatus NetworkStatus() const;

    // Called by the FreeRDP decode callback. The callback runs on the worker
    // thread and only schedules the newest frame for the UI.
    void SubmitFrame(DirtyFrame frame);
    struct Cursor {
        std::shared_ptr<void> handle;
        bool hidden = false;
    };
    void PublishCursor(Cursor cursor);
    std::optional<Cursor> TakeCursor();
    bool CanOpenSharedFolder() const { return State() == SessionState::Connected && sharedFolderReady_; }
    void OpenSharedFolder();
    void SyncKeyboardLocks(bool caps, bool num, bool scroll, bool kana);
    void SendKeyboardEvent(std::uint16_t flags, std::uint8_t code);
    bool SendMouseEvent(std::uint16_t flags, std::uint16_t x, std::uint16_t y, bool extended = false);
    // Pumps all queued input (keyboard, sync and pointer) in FIFO order from the session
    // thread while the hardware decoder still owes a picture, coalescing only pure moves.
    void PumpPointerInput();
    struct InputStats {
        unsigned long long dropped = 0;
        unsigned long long evicted = 0;
        unsigned long long peak = 0;
    };
    InputStats CountInput() const {
        return {inputDropped_.load(std::memory_order_relaxed),
                inputEvicted_.load(std::memory_order_relaxed),
                inputPeak_.load(std::memory_order_relaxed)};
    }
    bool VerifyServerCertificate(const RdpServerCertificate& certificate);

private:
    std::wstring FormatVideoStatus(bool compact) const;
    void WorkerMain();
    void SetState(SessionState state, std::wstring message);
    // FreeRDP 上下文在 worker 线程创建和释放；Disconnect 通过它中断阻塞中的连接。
    void ReleaseContext(void* context);

    mutable std::mutex mutex_;
    std::mutex contextMutex_;
    void* activeContext_ = nullptr;
    RdpSessionOptions options_;
    RdpNetworkStatus networkStatus_;
    unsigned lastCommand_ = NoCodec;
    unsigned videoCodec_ = NoCodec;
    int hardware_ = -1;
    double decodeMs_ = -1;
    std::atomic<DetailMode> detailMode_{DetailMode::Closed};
    std::mutex detailMutex_;
    SessionDetails details_{};
    std::uint64_t initialDrops_ = 0;
    StateCallback stateCallback_;
    FrameCallback frameCallback_;
    CertificateCallback certificateCallback_;
    FrameScheduler frameScheduler_;
    Cursor cursor_;
    std::atomic<bool> cursorDirty_{false};
    std::thread worker_;
    std::atomic<bool> foreground_{true};
    std::atomic<bool> clipboardSelected_{true};
    std::atomic<bool> sharedFolderReady_{false};
    std::atomic<uint64_t> folderPhase_{0};
    std::atomic<bool> frameReady_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<unsigned> sessionId_{0};
    std::atomic<SessionState> state_{SessionState::Disconnected};
    std::atomic<std::uint64_t> nextFrameSequence_{1};
    struct InputEvent {
        enum class Kind { Keyboard, Mouse, ExtendedMouse, SyncLocks } kind = Kind::Keyboard;
        std::uint16_t flags = 0;
        std::uint16_t code = 0;
        std::uint16_t x = 0;
        std::uint16_t y = 0;
    };
    void* inputReady_ = nullptr;
    void* workerDone_ = nullptr;
    std::mutex inputMutex_;
    // Serializes taking queued input and writing it to FreeRDP across the worker and
    // the drdynvc/GFX thread, preserving FIFO order and single-writer transport access.
    std::mutex inputSendMutex_;
    std::vector<InputEvent> pendingInput_;
    // Worker holds a partially sent queue (e.g. paste waiting for clipboard); pump must
    // not send newer events ahead of it.
    std::atomic<bool> inputHeld_{false};
    // Requires inputMutex_. A queued move is the only sacrificeable event, so a
    // press or release is never lost when the worker thread falls behind.
    bool QueueInput(InputEvent event, size_t limit);
    std::atomic<unsigned long long> inputDropped_{0};
    std::atomic<unsigned long long> inputEvicted_{0};
    std::atomic<unsigned long long> inputPeak_{0};
    // Set when a key, button or wheel event was sent so the next snapshot (its on-screen
    // echo) can bypass the frame pacing slot. Written by the pump thread as well.
    std::atomic<bool> inputExpedited_{false};
};

} // namespace remote
