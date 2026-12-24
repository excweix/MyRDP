/* Link with the same FreeRDP core objects as the bundled DLL and capture
 * transport writes locally, before TLS. No server or user data required. */
#include <freerdp/config.h>
#include <freerdp/freerdp.h>
#include "libfreerdp/core/rdp.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed at %d: %s\n", __LINE__, #x); return 1; } } while (0)
static BYTE payload[1048596], wire[2][1200000];
static size_t used[2], calls[2], mode, failAt;

static int capture(rdpTransport* transport, wStream* s)
{
    (void)transport;
    size_t n = Stream_GetPosition(s);
    if (++calls[mode] == failAt || n > sizeof(wire[mode]) - used[mode] || !n || n > 66560)
        return -1;
    memcpy(wire[mode] + used[mode], Stream_Buffer(s), n);
    used[mode] += n;
    return (int)n;
}

int main(void)
{
    freerdp* instance = freerdp_new();
    CHECK(instance && freerdp_context_new(instance));
    rdpRdp* rdp = instance->context->rdp;
    rdpTransportIo io = *transport_get_io_callbacks(rdp->transport);
    io.WritePdu = capture;
    CHECK(transport_set_io_callbacks(rdp->transport, &io));
    rdpMcsChannel channel = { 0 };
    channel.ChannelId = 1004;
    rdp->mcs->userId = 1001;
    rdpMcsChannel* saved = rdp->mcs->channels;
    rdp->mcs->channels = &channel;
    rdp->mcs->channelCount = 1;
    const UINT32 chunks[] = { 512, 1600, 4096, 8160, 16256 };
    const UINT32 sizes[] = { 4095, 4096, 16000, 65556, sizeof(payload) };
    for (size_t i = 20; i < sizeof(payload); ++i) payload[i] = (BYTE)(i ^ (i >> 8));
    for (size_t c = 0; c < ARRAYSIZE(chunks); ++c)
    for (size_t k = 0; k < ARRAYSIZE(sizes); ++k)
    for (int clip = 0; clip <= 1; ++clip)
    {
        UINT32 size = sizes[k], len = size - 20;
        CHECK(freerdp_settings_set_uint32(rdp->settings, FreeRDP_VCChunkSize, chunks[c]));
        strcpy_s(channel.Name, sizeof(channel.Name), clip ? "cliprdr" : "rdpdr");
        channel.options = clip ? CHANNEL_OPTION_SHOW_PROTOCOL : 0;
        memcpy(payload, clip ? "\x09\x00\x01\x00" : "\x72\x44\x43\x49", 4);
        memcpy(payload + 16, &len, 4);
        for (mode = 0; mode < 2; ++mode)
        {
            CHECK(freerdp_settings_set_uint32(rdp->settings, FreeRDP_SelectedProtocol,
                                               mode ? PROTOCOL_HYBRID : PROTOCOL_RDP));
            used[mode] = calls[mode] = 0;
            CHECK(instance->SendChannelData(instance, channel.ChannelId, payload, size));
        }
        CHECK(used[0] > size && used[0] == used[1] && !memcmp(wire[0], wire[1], used[0]));
        if ((chunks[c] == 1600 || chunks[c] == 16256) && size >= 65556)
        {
            printf("%s bytes=%u writes=%zu -> %zu\n", channel.Name, size, calls[0], calls[1]);
            CHECK(calls[1] < calls[0]);
            mode = 1;
            used[1] = calls[1] = 0;
            failAt = 2;
            CHECK(!instance->SendChannelData(instance, channel.ChannelId, payload, size));
            CHECK(calls[1] == failAt);
            failAt = 0;
        }
    }
    rdp->mcs->channels = saved;
    rdp->mcs->channelCount = 0;
    freerdp_context_free(instance);
    freerdp_free(instance);
    return 0;
}
