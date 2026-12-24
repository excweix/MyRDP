#pragma once

#include "RdpTypes.h"

namespace remote {

RdpDisplayOptions MakeDisplayOptions(QualityPreset preset, std::uint32_t width, std::uint32_t height,
                                     const RdpCustomQuality& custom = {});

} // namespace remote
