/* Wire-format verification for freerdp_input_send_batched().
 * Captures transport writes in-process (no server needed) and checks Fast-Path
 * multi-event PDU chunking and exact MS-RDPBCGR event bodies, plus Slow-Path
 * multi-event Input PDU packing. */
#include <freerdp/config.h>
#include <freerdp/freerdp.h>
#include <freerdp/input.h>
#include "libfreerdp/core/rdp.h"
#include "libfreerdp/core/fastpath.h"
#include "libfreerdp/core/connection.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "input batch check failed at line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static BYTE wire[256 * 1024];
static size_t used, calls;

static int capture(rdpTransport* transport, wStream* s)
{
    (void)transport;
    const size_t n = Stream_GetPosition(s);
    if (!n || used + n > sizeof(wire))
        return -1;
    memcpy(wire + used, Stream_Buffer(s), n);
    used += n;
    ++calls;
    return (int)n;
}

static void write_exp_fp_body(wStream* s, const FREERDP_INPUT_BATCH_EVENT* e)
{
    const UINT16 flags = e->flags;
    switch (e->type)
    {
        case FREERDP_INPUT_BATCH_SYNC:
        {
            const UINT32 mask = KBD_SYNC_SCROLL_LOCK | KBD_SYNC_NUM_LOCK |
                                KBD_SYNC_CAPS_LOCK | KBD_SYNC_KANA_LOCK;
            Stream_Write_UINT8(s, (BYTE)((flags & mask) | (FASTPATH_INPUT_EVENT_SYNC << 5)));
            break;
        }
        case FREERDP_INPUT_BATCH_KEYBOARD:
        {
            BYTE f = 0;
            if (flags & KBD_FLAGS_RELEASE) f |= FASTPATH_INPUT_KBDFLAGS_RELEASE;
            if (flags & KBD_FLAGS_EXTENDED) f |= FASTPATH_INPUT_KBDFLAGS_EXTENDED;
            if (flags & KBD_FLAGS_EXTENDED1) f |= FASTPATH_INPUT_KBDFLAGS_PREFIX_E1;
            Stream_Write_UINT8(s, (BYTE)(f | (FASTPATH_INPUT_EVENT_SCANCODE << 5)));
            Stream_Write_UINT8(s, (BYTE)(e->code & 0xFFu));
            break;
        }
        case FREERDP_INPUT_BATCH_UNICODE:
            Stream_Write_UINT8(s, (BYTE)(((flags & KBD_FLAGS_RELEASE) ? FASTPATH_INPUT_KBDFLAGS_RELEASE : 0) |
                                         (FASTPATH_INPUT_EVENT_UNICODE << 5)));
            Stream_Write_UINT16(s, e->code);
            break;
        case FREERDP_INPUT_BATCH_EXTENDED_MOUSE:
            Stream_Write_UINT8(s, (BYTE)(FASTPATH_INPUT_EVENT_MOUSEX << 5));
            Stream_Write_UINT16(s, flags);
            Stream_Write_UINT16(s, e->x);
            Stream_Write_UINT16(s, e->y);
            break;
        default:
            Stream_Write_UINT8(s, (BYTE)(FASTPATH_INPUT_EVENT_MOUSE << 5));
            Stream_Write_UINT16(s, flags);
            Stream_Write_UINT16(s, e->x);
            Stream_Write_UINT16(s, e->y);
            break;
    }
}

static void write_exp_sp_event(wStream* s, const FREERDP_INPUT_BATCH_EVENT* e)
{
    UINT16 type = 0x0004;
    switch (e->type)
    {
        case FREERDP_INPUT_BATCH_SYNC: type = 0x0000; break;
        case FREERDP_INPUT_BATCH_KEYBOARD: type = 0x0004; break;
        case FREERDP_INPUT_BATCH_UNICODE: type = 0x0005; break;
        case FREERDP_INPUT_BATCH_MOUSE: type = 0x8001; break;
        case FREERDP_INPUT_BATCH_EXTENDED_MOUSE: type = 0x8002; break;
        default: break;
    }
    Stream_Write_UINT32(s, 0); /* eventTime */
    Stream_Write_UINT16(s, type);
    if (e->type == FREERDP_INPUT_BATCH_SYNC)
    {
        Stream_Write_UINT16(s, 0);
        Stream_Write_UINT32(s, e->flags);
    }
    else if (e->type == FREERDP_INPUT_BATCH_MOUSE || e->type == FREERDP_INPUT_BATCH_EXTENDED_MOUSE)
    {
        Stream_Write_UINT16(s, e->flags);
        Stream_Write_UINT16(s, e->x);
        Stream_Write_UINT16(s, e->y);
    }
    else
    {
        Stream_Write_UINT16(s, e->flags);
        Stream_Write_UINT16(s, e->type == FREERDP_INPUT_BATCH_KEYBOARD ?
                                (UINT16)(e->code & 0xFFu) : e->code);
        Stream_Write_UINT16(s, 0);
    }
}

int main(void)
{
    freerdp* instance = freerdp_new();
    CHECK(instance && freerdp_context_new(instance));
    rdpContext* context = instance->context;
    rdpRdp* rdp = context->rdp;
    rdpInput* input = context->input;
    CHECK(rdp && input);

    rdp->state = CONNECTION_STATE_ACTIVE;

    rdpTransportIo io = *transport_get_io_callbacks(rdp->transport);
    io.WritePdu = capture;
    CHECK(transport_set_io_callbacks(rdp->transport, &io));

    CHECK(!freerdp_input_send_batched(NULL, NULL, 0));
    CHECK(!freerdp_input_send_batched(input, NULL, 3));

    FREERDP_INPUT_BATCH_EVENT one = { FREERDP_INPUT_BATCH_KEYBOARD, 0, 0x1E, 0, 0 };
    CHECK(freerdp_settings_set_bool(context->settings, FreeRDP_SuspendInput, TRUE));
    calls = used = 0;
    CHECK(freerdp_input_send_batched(input, &one, 1) == TRUE);
    CHECK(calls == 0);
    CHECK(freerdp_settings_set_bool(context->settings, FreeRDP_SuspendInput, FALSE));

    calls = used = 0;
    CHECK(freerdp_input_send_batched(input, &one, 0) == TRUE && calls == 0);

    /* Fast-Path: 23 events -> two PDUs (15 + 8). */
    freerdp_settings_set_bool(context->settings, FreeRDP_FastPathInput, TRUE);
    freerdp_settings_set_bool(context->settings, FreeRDP_UnicodeInput, TRUE);
    freerdp_settings_set_bool(context->settings, FreeRDP_HasExtendedMouseEvent, TRUE);
    FREERDP_INPUT_BATCH_EVENT events[23];
    for (int i = 0; i < 23; ++i)
    {
        switch (i % 6)
        {
            case 0: events[i] = (FREERDP_INPUT_BATCH_EVENT){FREERDP_INPUT_BATCH_SYNC, KBD_SYNC_NUM_LOCK, 0, 0, 0}; break;
            case 1: events[i] = (FREERDP_INPUT_BATCH_EVENT){FREERDP_INPUT_BATCH_KEYBOARD, 0, 0x1D, 0, 0}; break;
            case 2: events[i] = (FREERDP_INPUT_BATCH_EVENT){FREERDP_INPUT_BATCH_KEYBOARD, KBD_FLAGS_RELEASE | KBD_FLAGS_EXTENDED, 0x1D, 0, 0}; break;
            case 3: events[i] = (FREERDP_INPUT_BATCH_EVENT){FREERDP_INPUT_BATCH_UNICODE, 0, 0x4E2D, 0, 0}; break;
            case 4: events[i] = (FREERDP_INPUT_BATCH_EVENT){FREERDP_INPUT_BATCH_MOUSE, PTR_FLAGS_MOVE, 0, (UINT16)(0x100 + i), (UINT16)(0x200 + i)}; break;
            default: events[i] = (FREERDP_INPUT_BATCH_EVENT){FREERDP_INPUT_BATCH_EXTENDED_MOUSE, PTR_FLAGS_BUTTON1 | PTR_FLAGS_DOWN, 0, 50, 60}; break;
        }
    }

    calls = used = 0;
    CHECK(freerdp_input_send_batched(input, events, 23));
    printf("Fast-Path 23 events transport writes: %zu\n", calls);
    CHECK(calls == 2);

    {
        size_t off = 0;
        int pduIndex = 0;
        while (off < used)
        {
            CHECK(off + 3 <= used);
            const BYTE hdr = wire[off];
            const UINT16 rawBe = (UINT16)((wire[off + 1] << 8) | wire[off + 2]);
            const UINT16 len = (UINT16)(rawBe & 0x7FFF);
            const size_t count = (hdr & 0x3C) >> 2;
            CHECK(count == (pduIndex == 0 ? 15u : 8u));
            CHECK((rawBe & 0x8000) != 0 && len >= 3 && off + len <= used);
            wStream* exp = Stream_New(NULL, 1024);
            CHECK(exp != NULL);
            for (size_t k = pduIndex * 15; k < pduIndex * 15 + count; ++k)
                write_exp_fp_body(exp, &events[k]);
            CHECK(Stream_GetPosition(exp) == len - 3);
            CHECK(memcmp(wire + off + 3, Stream_Buffer(exp), len - 3) == 0);
            Stream_Release(exp);
            off += len;
            ++pduIndex;
        }
        CHECK(off == used && pduIndex == 2);
    }

    /* Slow-Path: 6 events -> one Input PDU / one transport_write with exact 6x12 body bytes. */
    freerdp_settings_set_bool(context->settings, FreeRDP_FastPathInput, FALSE);
    rdpMcsChannel channel = { 0 };
    channel.ChannelId = 1004;
    rdp->mcs->userId = 1001;
    rdpMcsChannel* saved = rdp->mcs->channels;
    rdp->mcs->channels = &channel;
    rdp->mcs->channelCount = 1;

    calls = used = 0;
    CHECK(freerdp_input_send_batched(input, events, 6));
    printf("Slow-Path 6 events transport writes: %zu\n", calls);
    CHECK(calls == 1);
    {
        wStream* exp = Stream_New(NULL, 1024);
        CHECK(exp != NULL);
        Stream_Write_UINT16(exp, 6);
        Stream_Write_UINT16(exp, 0);
        for (int i = 0; i < 6; ++i)
            write_exp_sp_event(exp, &events[i]);
        CHECK(Stream_GetPosition(exp) == 4 + 6 * 12);
        CHECK(used >= 4 + 6 * 12);
        CHECK(memcmp(wire + used - (4 + 6 * 12), Stream_Buffer(exp), 4 + 6 * 12) == 0);
        Stream_Release(exp);
    }

    rdp->mcs->channels = saved;
    rdp->mcs->channelCount = 0;
    freerdp_context_free(instance);
    freerdp_free(instance);
    printf("InputBatch wire verification OK\n");
    return 0;
}
