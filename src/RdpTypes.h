#pragma once

#include <cstdint>
#include <string>

namespace remote {

enum class QualityPreset {
    DataSaver,
    Balanced,
    Sharp,
    Custom,
};

struct RdpCustomQuality {
    std::uint32_t colorDepth = 24;
    bool wallpaper = true;
    bool desktopComposition = true;
    bool fontSmoothing = true;
    bool animations = true;
    std::uint32_t maxFps = 30;
};

struct RdpTarget {
    std::wstring host;
    std::uint16_t port = 3389;
    std::wstring username;
    std::wstring password;
    std::wstring domain;
};

struct RdpDisplayOptions {
    QualityPreset preset = QualityPreset::Balanced;
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    std::uint32_t maxFps = 60;
    std::uint32_t minFps = 8;
    std::uint32_t colorDepth = 24;
    bool adaptiveFrameRate = true;
    bool dynamicResolution = true;
    bool preferAvc420 = false;
    bool disableWallpaper = true;
    bool disableDesktopComposition = true;
    bool disableFontSmoothing = true;
    bool disableAnimations = false;
    bool enableHardwareDecode = false;
    bool preferHevc = false;
    // 32-bit GFX defaults to lossless RGB (ClearCodec/Planar/Uncompressed) so YUV
    // quantisation and 4:2:0 chroma subsampling never tint light regions pink.
    bool losslessRgb = true;
};

enum class RdpAuthMode {
    Password = 0,
    BlankPassword = 1,
    RestrictedAdmin = 2,
};

struct RdpGraphicsPolicy {
    bool gfx;
    bool remoteFx;
    bool fastPath;
};

constexpr RdpGraphicsPolicy GraphicsPolicy(int mode, bool preferAvc420) {
    // AVC420/AVC444 is a codec preference inside GFX, not a master switch for GFX itself.
    // Keep lossy classic RemoteFX opt-in even when automatic GFX negotiation fails.
    (void)preferAvc420;
    return {(mode == 0 || mode == 3), mode == 1, mode != 2};
}

enum class CertificatePolicy { Caller, Confirm, Reject };
enum class PointerStyle { Remote, Arrow, Ring };

struct ClientPreferences {
    bool requireNla = false;
    CertificatePolicy certificate = CertificatePolicy::Caller;
    PointerStyle pointer = PointerStyle::Remote;
    int keepAliveSeconds = 30; // -1 off, positive idle seconds before probing
};

struct RdpSessionOptions {
    ClientPreferences preferences;
    RdpTarget target;
    RdpDisplayOptions display;
    // Native FreeRDP transport and security controls.
    bool enableNla = true;
    bool acceptUntrustedCertificates = true;
    bool qoeFeedback = false;
    bool pauseBackground = true;
    bool preferUdp = false;
    int graphicsMode = 0;
    RdpAuthMode authMode = RdpAuthMode::Password;
    std::wstring restrictedAdminHash;
    bool promptCredentials = false;
    bool enableClipboard = true;
    bool enableAudio = false;
    bool enableMicrophone = false;
    bool enableHotkeys = true;
    bool enableDriveRedirection = false;
    std::wstring usbIds;
    std::wstring serialPorts;
    std::wstring sharedFolder;
    bool autoReconnect = true;
};

struct RdpFeatureOptions {
    ClientPreferences preferences;
    bool enableNla = true;
    RdpAuthMode authMode = RdpAuthMode::Password;
    bool enableAudio = true;
    bool enableMicrophone = false;
    bool enableClipboard = true;
    std::wstring usbIds;
    std::wstring serialPorts;
    bool qoeFeedback = false;
    bool pauseBackground = true;
    int transportMode = 0; // 0 仅 TCP, 1 自动尝试 UDP
    int graphicsMode = 0;  // 0 自动, 1 RemoteFX, 2 兼容, 3 GFX
    bool promptCredentials = false;
    std::wstring restrictedAdminHash;
};

} // namespace remote
