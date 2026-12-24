#include "RdpDisplayProfiles.h"

#include <algorithm>

namespace remote {

RdpDisplayOptions MakeDisplayOptions(QualityPreset preset, std::uint32_t width, std::uint32_t height,
                                     const RdpCustomQuality& custom) {
    RdpDisplayOptions result;
    result.preset = preset;
    result.width = std::max<std::uint32_t>(640, width);
    result.height = std::max<std::uint32_t>(360, height);
    result.dynamicResolution = true;
    result.adaptiveFrameRate = true;
    result.minFps = 8;
    // DataSaver and Balanced prefer AVC420 when GFX H.264 is active to save bandwidth;
    // Sharp allows full 4:4:4 chroma (AVC444/AVC444v2/HEVC444).
    result.preferAvc420 = (preset == QualityPreset::DataSaver || preset == QualityPreset::Balanced);
    switch (preset) {
    case QualityPreset::DataSaver:
        // Keep 16 bpp and stripped desktop effects to save bandwidth, but run at 30 FPS
        // (up from 15 FPS) so mouse movement and drags stay responsive.
        result.maxFps = 30;
        result.minFps = 10;
        result.colorDepth = 16;
        result.disableWallpaper = true;
        result.disableDesktopComposition = true;
        result.disableFontSmoothing = true;
        result.disableAnimations = true;
        break;
    case QualityPreset::Balanced:
        // Same 60 FPS ceiling as the Microsoft client: a 30 FPS cap made every drag, scroll
        // and click echo visibly stutter next to mstsc. Animations stay off here.
        result.maxFps = 60;
        result.minFps = 10;
        // Use the 32-bpp lossless GFX channel (ClearCodec + tile cache) instead of 24-bpp
        // legacy RDP6 bitmap strips. Legacy BITMAP_UPDATE has no reliable frame boundary in
        // FreeRDP, so strips from one logical frame are published across snapshots and tear
        // visibly; 32-bpp GFX has explicit frame markers and stays pixel-accurate. The
        // bandwidth-saving effect settings below keep this profile lean.
        result.colorDepth = 32;
        result.disableWallpaper = false;
        result.disableDesktopComposition = true;
        result.disableFontSmoothing = false;
        result.disableAnimations = true;
        break;
    case QualityPreset::Sharp:
        // Ultra-HD preset: trade bandwidth for full 4:4:4 chroma, all desktop effects,
        // and a 120 FPS ceiling for lowest display latency.
        result.maxFps = 120;
        result.minFps = 30;
        result.colorDepth = 32;
        result.disableWallpaper = false;
        result.disableDesktopComposition = false;
        result.disableFontSmoothing = false;
        result.disableAnimations = false;
        break;
    case QualityPreset::Custom:
        result.maxFps = custom.maxFps == 15 || custom.maxFps == 60 ? custom.maxFps : 30;
        result.minFps = 8;
        result.colorDepth = custom.colorDepth == 16 ? 16 : (custom.colorDepth == 32 ? 32 : 24);
        result.disableWallpaper = !custom.wallpaper;
        result.disableDesktopComposition = !custom.desktopComposition;
        result.disableFontSmoothing = !custom.fontSmoothing;
        result.disableAnimations = !custom.animations;
        break;
    }
    return result;
}

} // namespace remote
