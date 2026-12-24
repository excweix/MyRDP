#pragma once

#include "RdpSession.h"
#include <freerdp/channels/rdpgfx.h>

namespace remote {

// FreeRDP owns extra only for the duration of the surface command. Never retain its pointers.
inline void CountVideoPayload(EncodingStats& stats, const RDPGFX_SURFACE_COMMAND& cmd) {
    if (!cmd.extra) return;
    auto add = [&](const RDPGFX_H264_METABLOCK& meta, UINT32 length) {
        ++stats.streams;
        stats.bytes += length;
        stats.regions += meta.numRegionRects;
        if (!meta.quantQualityVals) return;
        // Bound the work for large update lists and sample evenly across the stream.
        const UINT32 n = std::min<UINT32>(meta.numRegionRects, 64);
        for (UINT32 i = 0; i < n; ++i) {
            const auto index = std::uint64_t(i) * meta.numRegionRects / n;
            const auto qp = meta.quantQualityVals[index].qp;
            if (qp <= 51) {
                stats.qpSum += qp;
                ++stats.qpCount;
            }
        }
    };
    switch (cmd.codecId) {
    case RDPGFX_CODECID_AVC420: {
        const auto& stream = *static_cast<const RDPGFX_AVC420_BITMAP_STREAM*>(cmd.extra);
        add(stream.meta, stream.length);
        break;
    }
    case RDPGFX_CODECID_AVC444:
    case RDPGFX_CODECID_AVC444v2: {
        const auto& avc = *static_cast<const RDPGFX_AVC444_BITMAP_STREAM*>(cmd.extra);
        add(avc.bitstream[0].meta, avc.bitstream[0].length);
        if (avc.LC == 0) add(avc.bitstream[1].meta, avc.bitstream[1].length);
        break;
    }
    case 0x0010: // HEVC420 and HEVC444 wire IDs are conditional in the installed headers.
    case 0x0012: {
        const auto& stream = *static_cast<const RDPGFX_HEVC_BITMAP_STREAM*>(cmd.extra);
        add(stream.meta, stream.length);
        break;
    }
    default: return;
    }
    ++stats.commands;
}

} // namespace remote
