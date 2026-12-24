#include <winsock2.h>
#include "RdpClipboardOle.h"
#include "RdpClipboardData.h"
#include "RdpSharedFolder.h"
#include "RdpSession.h"
#include "RdpFeatureOverride.h"
#include "snip_image.h"
#include "RdpTypes.h"
#include "RdpEncodingStats.h"
#include "RdpPointer.h"
#include "UsbSelection.h"
#include <freerdp/addin.h>
#include <freerdp/dvc.h>
#include <freerdp/svc.h>
#include <freerdp/channels/rdpdr.h>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace remote;
namespace fs = std::filesystem;
static ClipboardFiles files;
static std::atomic<unsigned> requests{0};

static void Check(bool value, const char* detail) {
    if (!value) {
        std::fprintf(stderr, "FAIL %s (win32=%lu)\n", detail, GetLastError());
        std::exit(1);
    }
}

static UINT Serve(CliprdrClientContext* channel, const CLIPRDR_FILE_CONTENTS_REQUEST* request) {
    ++requests;
    std::string data;
    Check(files.Read(request->listIndex, request->dwFlags == FILECONTENTS_SIZE,
                     (uint64_t(request->nPositionHigh) << 32) | request->nPositionLow,
                     request->cbRequested, data), "serve clipboard range");
    CLIPRDR_FILE_CONTENTS_RESPONSE response{};
    response.common.msgType = CB_FILECONTENTS_RESPONSE;
    response.common.msgFlags = CB_RESPONSE_OK;
    response.streamId = request->streamId;
    response.cbRequested = static_cast<UINT32>(data.size());
    response.common.dataLen = 4 + response.cbRequested;
    response.requestedData = reinterpret_cast<const BYTE*>(data.data());
    return channel->ServerFileContentsResponse(channel, &response);
}

// Pump the bundled RDPDR plugin locally, including Windows' second announcement
// when the connection moves from the logon desktop to an existing session.
static void CheckDriveHandshake(rdpContext* context, const fs::path& folder) {
    auto load = reinterpret_cast<decltype(&freerdp_load_channel_addin_entry)>(
        GetProcAddress(GetModuleHandleW(L"freerdp3.dll"), "freerdp_load_channel_addin_entry"));
    Check(load && GetFreeRdpApi().freerdp_settings_set_bool(
        context->settings, FreeRDP_SynchronousStaticChannels, TRUE), "local RDPDR transport");
    auto entry = reinterpret_cast<PVIRTUALCHANNELENTRYEX>(load("rdpdr", nullptr, nullptr,
        FREERDP_ADDIN_CHANNEL_STATIC | FREERDP_ADDIN_CHANNEL_ENTRYEX));
    struct Transport {
        void* plugin{};
        PCHANNEL_INIT_EVENT_EX_FN init{};
        PCHANNEL_OPEN_EVENT_EX_FN receive{};
        unsigned drives{};
        std::vector<BYTE> response;
    } channel;
    CHANNEL_ENTRY_POINTS_FREERDP_EX api{};
    api.cbSize = sizeof(api);
    api.MagicNumber = FREERDP_CHANNEL_MAGIC_NUMBER;
    api.context = context;
    api.pVirtualChannelInitEx = [](void* plugin, void*, void* handle, PCHANNEL_DEF, INT, ULONG,
                                    PCHANNEL_INIT_EVENT_EX_FN init) -> UINT {
        auto& t = *static_cast<Transport*>(handle);
        t.plugin = plugin;
        t.init = init;
        return CHANNEL_RC_OK;
    };
    api.pVirtualChannelOpenEx = [](void* handle, LPDWORD id, PCHAR, PCHANNEL_OPEN_EVENT_EX_FN cb) -> UINT {
        static_cast<Transport*>(handle)->receive = cb;
        *id = 1;
        return CHANNEL_RC_OK;
    };
    api.pVirtualChannelCloseEx = [](void*, DWORD) -> UINT { return CHANNEL_RC_OK; };
    api.pVirtualChannelWriteEx = [](void* handle, DWORD id, void* data, ULONG length, void* user) -> UINT {
        auto& t = *static_cast<Transport*>(handle);
        const auto bytes = static_cast<BYTE*>(data);
        t.response.assign(bytes, bytes + length);
        if (length >= 8 && MAKEWORD(bytes[2], bytes[3]) == PAKID_CORE_DEVICELIST_ANNOUNCE && bytes[4]) {
            Check(length >= 28 && bytes[4] == 1 && bytes[8] == RDPDR_DTYP_FILESYSTEM &&
                  !memcmp(bytes + 16, "MyRDP", 6), "announce only the selected drive");
            ++t.drives;
        }
        t.receive(t.plugin, id, CHANNEL_EVENT_WRITE_COMPLETE, user, 0, 0, 0);
        return CHANNEL_RC_OK;
    };
    Check(entry && entry(reinterpret_cast<PCHANNEL_ENTRY_POINTS_EX>(&api), &channel), "RDPDR entry");
    channel.init(channel.plugin, &channel, CHANNEL_EVENT_INITIALIZED, nullptr, 0);
    channel.init(channel.plugin, &channel, CHANNEL_EVENT_CONNECTED, nullptr, 0);
    Check(channel.receive, "RDPDR open");
    auto send = [&](std::vector<UINT16> words) {
        const auto size = static_cast<UINT32>(words.size() * 2);
        channel.receive(channel.plugin, 1, CHANNEL_EVENT_DATA_RECEIVED, words.data(), size, size, CHANNEL_FLAG_ONLY);
    };
    const std::vector<UINT16> announce{RDPDR_CTYP_CORE, PAKID_CORE_SERVER_ANNOUNCE, 1, 13, 42, 0};
    const std::vector<UINT16> confirm{RDPDR_CTYP_CORE, PAKID_CORE_CLIENTID_CONFIRM, 1, 13, 42, 0};
    const std::vector<UINT16> login{RDPDR_CTYP_CORE, PAKID_CORE_USER_LOGGEDON};
    const std::vector<UINT16> caps{RDPDR_CTYP_CORE, PAKID_CORE_SERVER_CAPABILITY, 2, 0,
        1, 44, 2, 0, 0, 0, 0, 0, 1, 13, 0xffff, 0, 0, 0, 7, 0, 1, 0, 0, 0, 0, 0,
        4, 8, 2, 0};
    send(announce); send(caps); send(confirm);
    Check(!channel.drives, "wait for logon");
    send(login);
    Check(channel.drives == 1, "normal drive announcement");
    send(announce); send(login); send(caps);
    Check(channel.drives == 1, "wait for client ID after reconnect");
    send(confirm);
    Check(channel.drives == 2, "early logon survives RDPDR re-announcement");
    send(announce); send(caps); send(login);
    Check(channel.drives == 2, "login between caps and confirm waits for client ID");
    send(confirm);
    Check(channel.drives == 3, "one device announcement after ID confirmation");
    send({RDPDR_CTYP_CORE, PAKID_CORE_DEVICE_REPLY, 1, 0, 0, 0});
    // IRP_MJ_CREATE, FILE_OPEN, FILE_DIRECTORY_FILE, root of the test share.
    send({RDPDR_CTYP_CORE, PAKID_CORE_DEVICE_IOREQUEST, 1, 0, 0, 0, 42, 0, 0, 0, 0, 0,
          1, 0, 0, 0, 0, 0, 0, 0, 7, 0, 1, 0, 1, 0, 4, 0, L'\\', 0});
    const auto& reply = channel.response;
    Check(reply.size() >= 21 && MAKEWORD(reply[2], reply[3]) == PAKID_CORE_DEVICE_IOCOMPLETION &&
          reply[8] == 42 && !reply[12] && !reply[13] && !reply[14] && !reply[15],
          "open redirected Unicode directory through RDPDR");

    // Send real device requests through the bundled plugin. Every response must
    // match its request, including the first successful read after an error.
    UINT32 sequence = 42;
    std::vector<BYTE> packet;
    auto append = [&](auto n) {
        const auto* data = reinterpret_cast<const BYTE*>(&n);
        packet.insert(packet.end(), data, data + sizeof(n));
    };
    auto begin = [&](UINT32 fileId, UINT32 op) {
        packet.clear();
        append(UINT16(RDPDR_CTYP_CORE));
        append(UINT16(PAKID_CORE_DEVICE_IOREQUEST));
        append(UINT32(1));
        append(fileId);
        append(++sequence);
        append(op);
        append(UINT32(0));
    };
    auto field = [&](size_t pos) {
        UINT32 n{};
        Check(reply.size() >= pos + sizeof(n), "complete drive response");
        memcpy(&n, reply.data() + pos, sizeof(n));
        return n;
    };
    auto submit = [&](UINT32 status = 0, UINT32 fragment = UINT32_MAX) {
        channel.response.clear();
        const auto size = static_cast<UINT32>(packet.size());
        for (UINT32 pos = 0; pos < size;) {
            const UINT32 count = (std::min)(fragment, size - pos);
            const UINT32 flags = (pos == 0 ? CHANNEL_FLAG_FIRST : 0) |
                                 (pos + count == size ? CHANNEL_FLAG_LAST : 0);
            channel.receive(channel.plugin, 1, CHANNEL_EVENT_DATA_RECEIVED,
                            packet.data() + pos, count, size, flags);
            pos += count;
            if (pos < size) Check(reply.empty(), "no premature fragment completion");
        }
        Check(field(8) == sequence && field(12) == status, "drive completion ID and status");
    };
    const auto local = folder / L"transfer.bin";
    std::vector<BYTE> expected(65536);
    for (size_t i = 0; i < expected.size(); ++i) expected[i] = BYTE(i);
    Check(bool(std::ofstream(local, std::ios::binary).write(
        reinterpret_cast<const char*>(expected.data()), expected.size())), "seed shared file");
    begin(0, IRP_MJ_CREATE);
    append(UINT32(GENERIC_READ | GENERIC_WRITE));
    append(UINT64(4096)); // Allocation hint must not overwrite byte 4095.
    append(UINT32(FILE_ATTRIBUTE_NORMAL));
    append(UINT32(7));
    append(UINT32(1)); // FILE_OPEN
    append(UINT32(0x44)); // FILE_NON_DIRECTORY_FILE | FILE_SEQUENTIAL_ONLY
    constexpr wchar_t name[] = L"\\transfer.bin";
    append(UINT32(sizeof(name)));
    for (wchar_t c : name) append(c);
    submit();
    const auto fileId = field(16);
    Check(fileId != 0, "open shared file");
    auto io = [&](UINT32 op, UINT64 offset, UINT32 length) {
        begin(fileId, op);
        append(length);
        append(offset);
        packet.resize(packet.size() + 20);
    };
    auto verify = [&] {
        io(IRP_MJ_READ, 0, 65536);
        submit();
        Check(field(16) == expected.size() && reply.size() == 20 + expected.size() &&
              !memcmp(reply.data() + 20, expected.data(), expected.size()), "shared file bytes intact");
    };
    verify();
    auto setSize = [&](UINT32 info, UINT64 bytes) {
        begin(fileId, IRP_MJ_SET_INFORMATION);
        append(info);
        append(UINT32(8));
        packet.resize(packet.size() + 24);
        append(bytes);
        submit();
    };
    setSize(19, 131072); // FileAllocationInformation reserves space without changing EOF.
    Check(fs::file_size(local) == expected.size(), "allocation leaves logical size unchanged");
    verify();
    io(IRP_MJ_WRITE, INT64_MAX, 1);
    packet.push_back(7);
    submit(0xC000000D); // STATUS_INVALID_PARAMETER
    Check(field(16) == 0, "invalid write reports no progress");
    Check(!DriveReadPayload(reply.data(), reply.size()), "ignore failed writes in send samples");
    verify();
    io(IRP_MJ_WRITE, 4094, 3);
    packet.insert(packet.end(), {9, 8, 7});
    submit();
    Check(field(16) == 3, "exact write count");
    expected[4094] = 9;
    expected[4095] = 8;
    expected[4096] = 7;
    verify();
    io(IRP_MJ_READ, 65534, 4096);
    submit();
    Check(field(16) == 2 && reply.size() == 22 && reply[20] == 254 && reply[21] == 255,
          "short read at EOF");
    io(IRP_MJ_READ, 65536, 4096);
    submit();
    Check(field(16) == 0 && reply.size() == 20, "empty read at EOF");
    for (const UINT32 length : {65536u, 1048576u, 1048577u}) {
        io(IRP_MJ_WRITE, expected.size(), length);
        for (UINT32 i = 0; i < length; ++i) packet.push_back(BYTE(i ^ (i >> 8)));
        submit(0, 1600);
        Check(field(16) == length, "fragmented write count");
        io(IRP_MJ_READ, expected.size(), length);
        submit();
        Check(field(16) == length && reply.size() == length + 20, "fragmented transfer length");
        Check(DriveReadPayload(reply.data(), reply.size()) &&
              !DriveReadPayload(reply.data(), reply.size() - 1), "measure only complete drive responses");
        for (UINT32 i = 0; i < length; ++i)
            Check(reply[20 + i] == BYTE(i ^ (i >> 8)), "fragmented transfer bytes");
    }
    setSize(20, expected.size()); // FileEndOfFileInformation explicitly truncates.
    verify();
    begin(fileId, IRP_MJ_CLOSE);
    packet.resize(packet.size() + 32);
    submit();
    Check(fs::file_size(local) == expected.size(), "no unexpected file extension");
    Check(fs::remove(local), "release shared file");
    channel.init(channel.plugin, &channel, CHANNEL_EVENT_DISCONNECTED, nullptr, 0);
    channel.init(channel.plugin, &channel, CHANNEL_EVENT_TERMINATED, nullptr, 0);
}

#ifdef MYRDP_USB
// Run the actual client plugin against a local listener with synthetic model IDs.
static void CheckUsbPlugin(const ADDIN_ARGV* args) {
    auto load = reinterpret_cast<decltype(&freerdp_load_channel_addin_entry)>(
        GetProcAddress(GetModuleHandleW(L"freerdp3.dll"), "freerdp_load_channel_addin_entry"));
    Check(load && GetModuleHandleW(L"libusb-1.0.dll"), "embedded libusb dependency");
    auto entry = reinterpret_cast<PDVC_PLUGIN_ENTRY>(
        load("urbdrc", nullptr, nullptr, FREERDP_ADDIN_CHANNEL_DYNAMIC));
    Check(entry && load("urbdrc", "libusb", nullptr, 0), "USB channel and subsystem");
    struct Fixture : IDRDYNVC_ENTRY_POINTS {
        const ADDIN_ARGV* data{};
        IWTSPlugin* plugin{};
    } fixture{};
    fixture.data = args;
    fixture.GetPluginData = [](IDRDYNVC_ENTRY_POINTS* p) { return static_cast<Fixture*>(p)->data; };
    fixture.GetPlugin = [](IDRDYNVC_ENTRY_POINTS* p, const char*) { return static_cast<Fixture*>(p)->plugin; };
    fixture.RegisterPlugin = [](IDRDYNVC_ENTRY_POINTS* p, const char* name, IWTSPlugin* plugin) -> UINT {
        Check(!strcmp(name, "urbdrc"), "plugin name");
        static_cast<Fixture*>(p)->plugin = plugin;
        return CHANNEL_RC_OK;
    };
    Check(entry(&fixture) == CHANNEL_RC_OK && fixture.plugin, "load USB plugin");
    static IWTSListenerCallback* listener;
    listener = nullptr;
    IWTSVirtualChannelManager manager{};
    manager.GetChannelId = [](IWTSVirtualChannel*) -> UINT32 { return 7; };
    manager.CreateListener = [](IWTSVirtualChannelManager*, const char* name, ULONG,
                                IWTSListenerCallback* cb, IWTSListener**) -> UINT {
        listener = cb;
        Check(!strcmp(name, "URBDRC") && cb && cb->OnNewChannelConnection, "MS-RDPEUSB listener");
        return CHANNEL_RC_OK;
    };
    Check(fixture.plugin->Initialize(fixture.plugin, &manager) == CHANNEL_RC_OK, "initialize USB");
    struct Channel : IWTSVirtualChannel { unsigned replies{}; } channel{};
    channel.Write = [](IWTSVirtualChannel* c, ULONG size, const BYTE* bytes, void*) -> UINT {
        auto& replies = static_cast<Channel*>(c)->replies;
        Check(bytes && size >= 12 && bytes[4] == replies + 1, "USB reply echoes message ID");
        ++replies;
        return CHANNEL_RC_OK;
    };
    IWTSVirtualChannelCallback* callback = nullptr;
    BOOL accept = TRUE;
    Check(listener && listener->OnNewChannelConnection(listener, &channel, nullptr, &accept, &callback)
          == CHANNEL_RC_OK && accept && callback, "accept USB control channel");
    auto receive = [&](std::initializer_list<UINT32> words) {
        auto* data = reinterpret_cast<BYTE*>(const_cast<UINT32*>(words.begin()));
        wStream stream = Stream_Init();
        stream.buffer = stream.pointer = data;
        stream.length = stream.capacity = words.size() * sizeof(UINT32);
        Check(callback->OnDataReceived(callback, &stream) == CHANNEL_RC_OK, "USB control handshake");
    };
    receive({0, 1, 0x100, 1});                  // RIM_EXCHANGE_CAPABILITY_REQUEST
    receive({0x40000002, 2, 0x100, 1, 0, 0});   // CHANNEL_CREATED
    receive({0x40000002, 3, 1});                // RIMCALL_RELEASE
    Check(channel.replies == 2, "USB handshake replies without matching hardware");
    Check(callback->OnClose(callback) == CHANNEL_RC_OK, "close USB channel");
    // Reopen the control channel on the same plugin, without a new Initialize.
    channel.replies = 0;
    callback = nullptr;
    Check(listener->OnNewChannelConnection(listener, &channel, nullptr, &accept, &callback)
          == CHANNEL_RC_OK && accept && callback, "reopen USB control channel");
    receive({0, 1, 0x100, 1});
    receive({0x40000002, 2, 0x100, 1, 0, 0});
    receive({0x40000002, 3, 1});
    Check(channel.replies == 2, "repeat USB capability and channel exchange");
    Check(callback->OnClose(callback) == CHANNEL_RC_OK, "close reopened USB control channel");
    Check(fixture.plugin->Terminated(fixture.plugin) == CHANNEL_RC_OK, "release USB");
}
#endif

static void CheckDevices(const fs::path& path, bool share, bool microphone, int video = 0, bool usb = false, const wchar_t* serial = nullptr) {
    auto& api = GetFreeRdpApi();
    Check(api.channelId && api.sendUnicode, "shared folder input APIs");
    HMODULE core = GetModuleHandleW(L"freerdp3.dll");
    auto findChannel = reinterpret_cast<decltype(&freerdp_dynamic_channel_collection_find)>(
        GetProcAddress(core, "freerdp_dynamic_channel_collection_find"));
    auto getBool = reinterpret_cast<decltype(&freerdp_settings_get_bool)>(
        GetProcAddress(core, "freerdp_settings_get_bool"));
    Check(findChannel && getBool, "inspect channel settings");
    RDP_CLIENT_ENTRY_POINTS entries{};
    entries.Size = sizeof(RDP_CLIENT_ENTRY_POINTS_V1);
    entries.Version = RDP_CLIENT_INTERFACE_VERSION;
    entries.ContextSize = sizeof(rdpClientContext);
    entries.ClientNew = [](freerdp*, rdpContext*) { return 1; };
    entries.ClientFree = [](freerdp*, rdpContext*) {};
    rdpContext* context = api.freerdp_client_context_new(&entries);
    Check(context, "create test client");
    RdpSessionOptions options;
    options.target.host = L"localhost";
    options.target.username = L"fixture";
    options.target.password = L"fixture";
    options.enableMicrophone = microphone;
    if (usb) options.usbIds = L"FFFF:FFFF#FFFF:FFFE";
    if (serial) options.serialPorts = serial;
    options.preferences.keepAliveSeconds = share ? 60 : -1;
    options.display.disableFontSmoothing = share;
    options.display.disableWallpaper = share;
    options.display.colorDepth = 24;
#ifdef MYRDP_VIDEO
    if (video) {
        options.qoeFeedback = true;
        options.display.enableHardwareDecode = true;
        options.display.preferHevc = true;
        // Explicitly opt into the lossy video codec path; lossless RGB is the default.
        options.display.losslessRgb = false;
        if (video == 1 || video == 4) options.display.colorDepth = 32;
        if (video == 2) options.graphicsMode = 2;
        if (video == 3) options.graphicsMode = 1;
        if (video == 4) options.graphicsMode = 3;
    }
#endif
    options.enableDriveRedirection = share;
    options.enableClipboard = !share;
    options.sharedFolder = path.wstring();
    auto* settings = context->settings;
    Check(ConfigureSettings(settings, options), "apply device settings");
    Check(!getBool(settings, FreeRDP_DrawAllowDynamicColorFidelity) &&
          !getBool(settings, FreeRDP_DrawAllowColorSubsampling),
          "bitmap updates must not advertise lossy color conversion at any depth");
    Check(bool(getBool(settings, FreeRDP_DisableWallpaper)) == share &&
          bool(getBool(settings, FreeRDP_NetworkAutoDetect)), "wallpaper policy keeps network autodetect");
    Check(!getBool(settings, FreeRDP_DisableThemes), "desktop composition option never disables themes");
    Check(bool(getBool(settings, FreeRDP_AllowDesktopComposition)) == !options.display.disableDesktopComposition,
          "desktop composition follows its own setting");
    Check(bool(getBool(settings, FreeRDP_TcpKeepAlive)) == share, "TCP keepalive switch");
    if (share) Check(api.getUint32(settings, FreeRDP_TcpKeepAliveDelay) == 60 &&
                     api.getUint32(settings, FreeRDP_TcpKeepAliveInterval) == 1, "keepalive seconds");
    Check(bool(getBool(settings, FreeRDP_AllowFontSmoothing)) == !share, "font smoothing");
    Check(!getBool(settings, FreeRDP_RdpSecurity), "legacy RDP security disabled");
    const bool gfx = options.graphicsMode == 0 || options.graphicsMode == 3;
    Check(api.getUint32(settings, FreeRDP_ColorDepth) == options.display.colorDepth,
          "session keeps the requested color depth");
    const bool session32 = options.display.colorDepth == 32;
    const bool gfxPipeline = gfx && session32;
    const bool h264 = gfxPipeline && !options.display.losslessRgb;
    Check(bool(getBool(settings, FreeRDP_RemoteFxCodec)) == (options.graphicsMode == 1),
          "classic RemoteFX requires explicit selection");
    const bool nsc = false;
    Check(bool(getBool(settings, FreeRDP_NSCodec)) == nsc,
          "16/24-bit sessions use lossless RDP6 bitmaps instead of lossy NSCodec");
    Check(!getBool(settings, FreeRDP_NSCodecAllowSubsampling) &&
          !getBool(settings, FreeRDP_NSCodecAllowDynamicColorFidelity) &&
          api.getUint32(settings, FreeRDP_NSCodecColorLossLevel) == 1,
          "NSCodec preserves full chroma resolution");
    Check(bool(getBool(settings, FreeRDP_BitmapCacheV3Enabled)) == nsc, "NSCodec enables BitmapCache V3");
#ifdef MYRDP_VIDEO
    const bool advanced = video == 1 || video == 4;
    Check(bool(getBool(settings, FreeRDP_GfxSendQoeAck)) == (gfxPipeline && advanced), "QoE is opt-in and requires GFX");
    Check(!getBool(settings, FreeRDP_GfxCodecAVCMM), "AVC mixed mode disabled to avoid mixed Progressive/ClearCodec blocks");
    Check(bool(getBool(settings, FreeRDP_GfxH264)) == h264, "GFX H.264 requires a 32-bit session");
    Check(bool(getBool(settings, FreeRDP_GfxProgressive)) == h264,
          "lossless RGB keeps the GFX client on v8/v8.1 THINCLIENT without Progressive codec");
    Check(!getBool(settings, FreeRDP_GfxProgressiveV2), "Progressive V2 stays disabled");
    Check(bool(getBool(settings, FreeRDP_GfxAVC444)) == (h264 && !options.display.preferAvc420),
          "32-bit GFX negotiates AVC444 unless AVC420 preferred");
    Check(bool(getBool(settings, FreeRDP_GfxAVC444v2)) == (h264 && !options.display.preferAvc420),
          "32-bit GFX negotiates AVC444v2 unless AVC420 preferred");
    Check(bool(getBool(settings, FreeRDP_GfxCodecHEVC)) == advanced, "HEVC preference");
    Check(bool(getBool(settings, FreeRDP_GfxCodecHEVC444)) == advanced, "HEVC preference also offers 4:4:4");
    Check(bool(getBool(settings, FreeRDP_SoftwareGdi)) == !advanced, "default software decoding");
#endif
    Check(api.freerdp_client_load_channels(context->instance), "load channels locally");
    Check(bool(getBool(settings, FreeRDP_SupportGraphicsPipeline)) == gfxPipeline, "GFX pipeline setting only in 32-bit GFX modes");
    Check(!getBool(settings, FreeRDP_SupportMultitransportUdp) &&
          !getBool(settings, FreeRDP_SupportMultitransport),
          "UDP multitransport stays off unless requested");
    Check(bool(findChannel(settings, "rdpgfx")) == gfxPipeline, "rdpgfx channel only loaded for 32-bit GFX sessions");
    Check(bool(getBool(settings, FreeRDP_RedirectSerialPorts)) == (serial != nullptr), "serial redirection follows port list");
    const auto* serial3 = reinterpret_cast<const RDPDR_SERIAL*>(api.findDevice(settings, "COM3"));
    Check((serial3 != nullptr) == (serial != nullptr), "serial device is registered");
    if (serial3) {
        Check(serial3->Path && !strcmp(serial3->Path, "COM3") && serial3->Driver == nullptr,
              "serial port name and default server driver");
        Check(api.findDevice(settings, "COM4") != nullptr, "all selected serial ports registered");
    }
    const auto* usbChannel = findChannel(settings, "urbdrc");
    Check((usbChannel != nullptr) == usb, "USB follows the device switch");
#ifdef MYRDP_USB
    if (usb) {
        Check(usbChannel->argc == 2 && !strcmp(usbChannel->argv[1], "dev:FFFF:FFFF#FFFF:FFFE"),
              "explicit VID:PID list only");
        Check(getBool(settings, FreeRDP_SupportDynamicChannels), "USB dynamic channel transport");
        CheckUsbPlugin(usbChannel);
    }
#endif
#ifdef MYRDP_VIDEO
    Check(api.decoderHardware && api.decodeTicks, "bundled decoder exports hardware state and timing");
#endif
    Check((findChannel(settings, "audin") != nullptr) == microphone, "microphone channel follows toggle");
    Check(bool(getBool(settings, FreeRDP_RedirectClipboard)) == !share, "clipboard independent from drive");
    Check(!getBool(settings, FreeRDP_RedirectDrives), "never redirect all drives");
    const auto* drive = reinterpret_cast<const RDPDR_DRIVE*>(api.findDevice(settings, "MyRDP"));
    Check((drive != nullptr) == share, "drive follows toggle");
    if (drive) {
        auto utf8 = path.u8string();
        Check(drive->Path && !strcmp(drive->Path, reinterpret_cast<const char*>(utf8.c_str())),
              "exact Unicode folder path including comma");
#ifdef MYRDP_VIDEO
        CheckDriveHandshake(context, path);
#endif
    }
#ifdef MYRDP_VIDEO
    {
        // Independent check after all settings assertions above: preferring AVC420 disables
        // AVC444 without turning off the GFX pipeline itself. Restore settings afterwards.
        const RdpSessionOptions savedOptions = options;
        options.graphicsMode = 3;
        options.display.colorDepth = 32;
        options.display.losslessRgb = false;
        options.display.preferAvc420 = true;
        Check(ConfigureSettings(settings, options), "apply AVC420 preference");
        Check(getBool(settings, FreeRDP_SupportGraphicsPipeline) && getBool(settings, FreeRDP_GfxH264) &&
              !getBool(settings, FreeRDP_GfxAVC444) && !getBool(settings, FreeRDP_GfxAVC444v2),
              "AVC420 preference keeps GFX+H264 and disables AVC444");
        options = savedOptions;
        Check(ConfigureSettings(settings, options), "restore settings after AVC420 check");

        // Default 32-bit GFX must stay pixel-accurate lossless RGB so YUV quantisation
        // and 4:2:0 chroma subsampling cannot tint light neutral regions pink.
        options.graphicsMode = 3;
        options.display.colorDepth = 32;
        options.display.losslessRgb = true;
        Check(ConfigureSettings(settings, options), "apply lossless RGB preference");
        Check(getBool(settings, FreeRDP_SupportGraphicsPipeline) &&
              !getBool(settings, FreeRDP_GfxH264) && !getBool(settings, FreeRDP_GfxAVC444) &&
              !getBool(settings, FreeRDP_GfxAVC444v2) && !getBool(settings, FreeRDP_GfxCodecHEVC) &&
              !getBool(settings, FreeRDP_GfxProgressive) && getBool(settings, FreeRDP_SoftwareGdi),
              "lossless 32-bit GFX disables every lossy YUV video codec");
        options = savedOptions;
        Check(ConfigureSettings(settings, options), "restore settings after lossless check");
    }
#endif
    // UDP multitransport has no per-packet ordering/retransmission: only 32-bpp GFX
    // sessions may request it. Legacy 16/24-bpp bitmap strips stay on reliable TCP.
    {
        const RdpSessionOptions savedOptions = options;
        options.preferUdp = true;
        options.graphicsMode = 3;
        options.display.colorDepth = 24;
        Check(ConfigureSettings(settings, options), "apply UDP preference at 24 bpp");
        Check(!getBool(settings, FreeRDP_SupportMultitransportUdp) &&
              !getBool(settings, FreeRDP_SupportMultitransport),
              "24-bpp legacy bitmaps never use UDP multitransport");
        options.display.colorDepth = 32;
        Check(ConfigureSettings(settings, options), "apply UDP preference at 32 bpp GFX");
        Check(getBool(settings, FreeRDP_SupportMultitransportUdp) &&
              getBool(settings, FreeRDP_SupportMultitransport),
              "32-bpp GFX allows UDP multitransport when requested");
        options = savedOptions;
        Check(ConfigureSettings(settings, options), "restore settings after UDP check");
    }
    // A worker that falls behind must lose pointer moves, never a press or a release.
    {
        RdpSession input;
        for (int i = 0; i < 200; ++i) {
            input.SendMouseEvent(PTR_FLAGS_BUTTON1 | PTR_FLAGS_DOWN, 4, 4);
            input.SendMouseEvent(PTR_FLAGS_MOVE, static_cast<std::uint16_t>(i + 4), 4);
            if (input.CountInput().peak >= 256) break;
        }
        const auto before = input.CountInput();
        Check(before.peak >= 256, "input queue reached its cap");
        Check(input.SendMouseEvent(PTR_FLAGS_BUTTON2 | PTR_FLAGS_DOWN, 6, 6), "press survives a full queue");
        const auto after = input.CountInput();
        Check(after.evicted > before.evicted && after.dropped == before.dropped,
              "a stale move is evicted for the press");
        Check(input.SendMouseEvent(PTR_FLAGS_MOVE, 7, 7), "move survives too");
    }
    api.freerdp_client_context_free(context);
}

// Runs only in the private window station below. Use the actual screenshot
// writer so a mismatch between its format and CLIPRDR is caught here.
static void CheckScreenshots() {
    HWND owner = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    Image image{};
    Check(owner && !image_create(&image, 3, 2), "screenshot bitmap");
    image.data[0] = 0x00123456;
    image.data[3] = 0x00fedcba;
    Check(!image_copy(owner, &image), "copy screenshot");
    image_free(&image);
    DestroyWindow(owner);
    const auto sequence = GetClipboardSequenceNumber();
    auto dib = ReadLocalClipboardBitmap(CF_DIB, sequence);
    Check(dib.size() == sizeof(BITMAPINFOHEADER) + 24, "outgoing DIB with embedded zeroes");
    DWORD bottom = 0, top = 0;
    std::memcpy(&bottom, dib.data() + sizeof(BITMAPINFOHEADER), 4);
    std::memcpy(&top, dib.data() + sizeof(BITMAPINFOHEADER) + 12, 4);
    Check(bottom == 0x00fedcba && top == 0x00123456, "bottom-up screenshot pixels");
    Check(!WriteLocalClipboard(CF_DIB, dib.substr(0, dib.size()-1), sequence) &&
          GetClipboardSequenceNumber() == sequence, "truncated bitmap preserves clipboard");
    Check(WriteLocalClipboard(CF_TEXT, "replace bitmap", sequence), "write text");
    Check(!WriteLocalClipboard(CF_DIB, dib, sequence), "ignore superseded remote image");
    DWORD written = 0;
    Check(WriteLocalClipboard(CF_DIB, dib, GetClipboardSequenceNumber(), &written), "receive screenshot");
    Check(written && written == GetClipboardSequenceNumber(), "do not re-announce incoming screenshot");
    Check(ReadLocalClipboardBitmap(CF_DIB, GetClipboardSequenceNumber()) == dib, "DIB round trip");
    for (int i = 0; i < 16; ++i) {
        const auto previous = written;
        dib.back() = static_cast<char>(i+1);
        Check(WriteLocalClipboard(CF_DIB, dib, previous, &written) && written != previous,
              "new screenshot replaces the previous one");
        Check(ReadLocalClipboardBitmap(CF_DIB, previous).empty() &&
              ReadLocalClipboardBitmap(CF_DIB, written, &written) == dib &&
              written == GetClipboardSequenceNumber(), "only the latest screenshot is served");
    }

    BITMAPV5HEADER v5{};
    v5.bV5Size = sizeof(v5);
    v5.bV5Planes = 1;
    v5.bV5BitCount = 32;
    v5.bV5Width = 3;
    v5.bV5Height = -2;
    v5.bV5CSType = 0x73524742; // LCS_sRGB
    std::string extended(reinterpret_cast<const char*>(&v5), sizeof(v5));
    extended.append(dib, sizeof(BITMAPINFOHEADER));
    Check(WriteLocalClipboard(CF_DIBV5, extended, GetClipboardSequenceNumber()), "receive top-down DIBV5");
    Check(ReadLocalClipboardBitmap(CF_DIBV5, GetClipboardSequenceNumber()) == extended, "DIBV5 round trip");
    v5.bV5Width = LONG_MAX;
    Check(!ClipboardBitmapSize(CF_DIBV5, &v5, sizeof(v5)), "invalid bitmap dimensions");
}

static void CheckSharedFolderInput() {
    std::atomic<uint64_t> phase{0};
    SharedFolderOpener opener(phase);
    std::vector<std::pair<UINT16, UINT8>> keys;
    std::wstring path;
    auto key = [&](UINT16 flags, UINT8 scan) {
        keys.emplace_back(flags, scan);
        return true;
    };
    auto unicode = [&](UINT16 flags, UINT16 ch) {
        if (!flags) path.push_back(ch);
        else Check(flags == KBD_FLAGS_RELEASE && !path.empty() && path.back() == ch, "Unicode key release");
        return true;
    };
    Check(opener.Request() && !opener.Request(), "ignore repeated folder clicks");
    opener.Advance(100, key, unicode);
    opener.Advance(599, key, unicode);
    Check(path.empty() && keys.size() == 4, "wait for remote Run dialog");
    opener.Advance(600, key, unicode);
    const decltype(keys) expected = {{0x100, 0x5b}, {0, 0x13}, {0x8000, 0x13}, {0x8100, 0x5b},
                                     {0, 0x1c}, {0x8000, 0x1c}};
    Check(path == LR"(\\tsclient\MyRDP)" && keys == expected, "fixed remote drive path and Enter");
    path.clear();
    opener.Request();
    opener.Advance(700, key, unicode);
    opener.Cancel();
    opener.Advance(1300, key, unicode);
    Check(path.empty() && keys.size() == 10, "switch or manual input cancels delayed path");
    opener.Request();
    opener.Advance(1400, key, unicode);
    opener.Advance(4000, key, unicode);
    Check(path.empty() && keys.size() == 14, "stalled connection cancels delayed path");
}

static void CheckClipboardOffers() {
    ClipboardOffers offers;
    offers.Sent(0, 10);
    Check(!offers.Waiting(20), "initial empty offer does not block paste");
    offers.Sent(42, 50);
    offers.Sent(43, 70);
    Check(!offers.Reply(true, 43) && !offers.Reply(false, 43) && offers.Waiting(100),
          "old acknowledgments cannot release a newer paste");
    Check(offers.Reply(false, 43), "retry rejected current screenshot");
    offers.Sent(43, 120);
    Check(!offers.Reply(false, 43) && !offers.Waiting(121), "bounded clipboard retry");
    offers.Sent(44, 160);
    Check(offers.Waiting(659) && !offers.Waiting(660), "unresponsive server cannot stall input");
    Check(!offers.Reply(false, 45), "do not resend superseded clipboard");
    offers.Sent(45, 700);
    Check(!offers.Reply(true, 45) && !offers.Waiting(701), "ack releases paste immediately");
}

// 剪贴板开关的三态语义：设备记录里存的是覆盖值，实际生效值要和全局设置合并。
static void CheckFeatureOverrides() {
    int audio = 0, mic = 0, clipboard = 0;
    Check(LegacyFeatureOverrides(audio, mic, clipboard) && audio == -1 && mic == -1 && clipboard == -1,
          "legacy record inherits global features");
    Check(!LegacyFeatureOverrides(audio, mic, clipboard), "inherited record stays inherited");
    audio = 0, clipboard = 0;
    mic = 1;
    Check(!LegacyFeatureOverrides(audio, mic, clipboard) && audio == 0 && mic == 1 && clipboard == 0,
          "explicit device choice survives loading");
    Check(ResolveFeatureOverride(-1, true) && !ResolveFeatureOverride(-1, false), "follow global clipboard");
    Check(!ResolveFeatureOverride(0, true) && ResolveFeatureOverride(1, false), "device override wins");
    Check(ClampOverride(-3) == -1 && ClampOverride(0) == 0 && ClampOverride(7) == 1, "clamp override state");
}

int main(int argc, char**) {
    CheckClipboardOffers();
    CheckSharedFolderInput();
    CheckFeatureOverrides();
    const auto root = fs::current_path() / (L"clip-test-" + std::to_wstring(GetCurrentProcessId()));
    Check(fs::create_directory(root), "new test directory");
    const auto folder = root / L"文件夹,测试";
    const auto file = folder / L"测试.txt";
    const auto empty = root / L"empty.bin";
    Check(fs::create_directory(folder), "new test folder");
    std::ofstream(file, std::ios::binary) << "hello world";
    std::ofstream(empty, std::ios::binary).close();
    std::string list, data;
    // Metadata must be available even when no process can open the file for reading.
    HANDLE held = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    Check(held != INVALID_HANDLE_VALUE, "hold source file exclusively");
    Check(files.Describe({folder.wstring(), empty.wstring()}, list), "multiple items");
    Check(!files.Read(1, false, 0, 11, data) && data.empty(), "no cached bytes at copy time");
    CloseHandle(held);
    Check(list.size() == 4 + 3 * sizeof(FILEDESCRIPTORW) && ValidClipboardList(list.data(), list.size()),
          "folder and nested Unicode descriptor");
    for (unsigned i = 0; i < 3; ++i) {
        FILEDESCRIPTORW descriptor{};
        std::memcpy(&descriptor, list.data() + 4 + i * sizeof(descriptor), sizeof(descriptor));
        Check(descriptor.dwFlags & FD_PROGRESSUI, "request Explorer progress for files and folders");
    }
    Check(!ValidClipboardList(list.data(), list.size()-1), "truncated list");
    Check(!SafeClipboardName(L"..\\test") && !SafeClipboardName(L"C:\\test") &&
          !SafeClipboardName(L"test:stream"), "unsafe descriptor");
    Check(!files.Read(0, false, 0, 4, data) && !files.Read(3, false, 0, 4, data), "invalid index or directory");
    Check(files.Read(1, true, 0, 8, data) && data.size() == 8 && data[0] == 11, "size response");
    Check(files.Read(1, false, 6, 100, data) && data == "world", "short final range");
    Check(files.Read(2, false, 0, 1, data) && data.empty(), "empty file");
    Check(!files.Read(1, false, UINT64_MAX, 10, data) && !files.Read(1, false, 0, UINT32_MAX, data),
          "out of bounds reads");
    {
        ClipboardFiles batch;
        std::string descriptors;
        Check(!batch.Describe({file.wstring(), (root / L"missing").wstring()}, descriptors) &&
              descriptors.empty() && !batch.Read(0, true, 0, 8, data), "invalid batch leaves no partial offer");
        Check(batch.Describe(std::vector<std::wstring>(1025, file.wstring()), descriptors) &&
              ValidClipboardList(descriptors.data(), descriptors.size()), "large clipboard offer");
        Check(batch.Read(1024, false, 0, 5, data) && data == "hello", "compact file metadata");
        batch.Clear();
        Check(!batch.Read(1024, true, 0, 8, data), "cleared batch is unavailable");
        ClipboardFiles slow;
        std::string partial;
        Check(!slow.Describe({folder.wstring()}, partial, 0) && partial.empty(),
              "directory walk deadline frees the connection thread");
    }
    int result = 0;
    if (argc == 3) {
        Check(EnsureFreeRdpLoaded(), "load runtime");
        rdpPointer pointer{};
        Check(!MakeRemotePointer(pointer, nullptr), "ignore empty pointer");
        BYTE pixels[16 * 16 * 4]{}, mask[16 * 2]{};
        pointer.width = pointer.height = 16;
        pointer.xorBpp = 32;
        pointer.xPos = 3;
        pointer.yPos = 7;
        pointer.xorMaskData = pixels;
        pointer.lengthXorMask = sizeof(pixels);
        pointer.andMaskData = mask;
        pointer.lengthAndMask = sizeof(mask);
        auto cursor = MakeRemotePointer(pointer, nullptr);
        ICONINFO info{};
        Check(cursor && GetIconInfo(static_cast<HICON>(cursor.get()), &info) &&
              !info.fIcon && info.xHotspot == 3 && info.yHotspot == 7, "remote cursor hotspot");
        DeleteObject(info.hbmMask);
        DeleteObject(info.hbmColor);
        EncodingStats traffic;
        RDPGFX_SURFACE_COMMAND command{};
        command.codecId = RDPGFX_CODECID_AVC444v2;
        CountVideoPayload(traffic, command);
        Check(!traffic.commands, "no stream data is not a sample");
        RDPGFX_AVC444_BITMAP_STREAM streams{};
        RDPGFX_H264_QUANT_QUALITY samples[2]{};
        samples[0].qp = 21;
        samples[1].qp = 29;
        streams.bitstream[0].meta = {2, nullptr, samples};
        streams.bitstream[0].length = 500;
        streams.bitstream[1].length = 125;
        command.extra = &streams;
        CountVideoPayload(traffic, command);
        Check(traffic.bytes == 625 && traffic.commands == 1 && traffic.streams == 2 &&
              traffic.qpCount == 2 && traffic.qpSum == 50, "AVC444 counts both streams once");
        streams.LC = 2;
        CountVideoPayload(traffic, command);
        Check(traffic.bytes == 1125 && traffic.streams == 3, "single AVC444 stream excludes stale auxiliary data");
        command.codecId = RDPGFX_CODECID_AVC420;
        command.extra = &streams.bitstream[0];
        CountVideoPayload(traffic, command);
        RDPGFX_HEVC_BITMAP_STREAM hevc{};
        hevc.length = 200;
        command.codecId = 0x0010;
        command.extra = &hevc;
        CountVideoPayload(traffic, command);
        Check(traffic.commands == 4 && traffic.bytes == 1825 && traffic.regions == 6, "AVC420 and HEVC payloads");
        UsbSelection selection;
        Check(!selection.enabled && !ValidUsbIds(L"") && !ValidUsbIds(L"*") &&
              !ValidUsbIds(L"0D28:0204#") && !ValidUsbIds(L"0D28:0204,auto") &&
              !UsbSelection::Load(L"1", L"0D28:0204#BAD").enabled, "USB default and malformed input");
        selection.Toggle(L"0D28:0204");
        selection.Toggle(L"0483:3748");
        Check(selection.Save() == L"|1|0D28:0204#0483:3748", "USB device record suffix");
        selection = UsbSelection::Load(L"0", selection.ids);
        Check(!selection.enabled && selection.ids == L"0D28:0204#0483:3748", "retain disabled selection");
        selection.Toggle(L"0D28:0204");
        Check(selection.enabled && selection.ids == L"0483:3748", "remove first device");
        selection.Toggle(L"0483:3748");
        Check(!selection.enabled && selection.ids.empty(), "empty selection disables USB");
        selection = UsbSelection::Load(L"1", L"", L"COM3#COM7");
        Check(selection.enabled && selection.ports == L"COM3#COM7", "serial port selection record");
        selection.TogglePort(L"COM7");
        selection.TogglePort(L"COM4");
        Check(selection.SavePorts() == L"COM3#COM4", "serial port selection toggles");
        selection.TogglePort(L"COM3");
        Check(selection.SavePorts() == L"COM4", "remove first serial port");
        selection.TogglePort(L"COM4");
        Check(selection.ports.empty() && !selection.enabled, "empty serial selection clears list");
#ifdef MYRDP_USB
        CheckDevices(folder, false, false, 2, true);
        CheckDevices(folder, false, false, 0, false, L"COM3#COM4");
#endif
        CheckDevices(folder, true, false);
        CheckDevices(folder, false, true);
#ifdef MYRDP_VIDEO
        CheckDevices(folder, false, false, 1);
        CheckDevices(folder, false, false, 2);
        CheckDevices(folder, false, false, 3);
        CheckDevices(folder, false, false, 4);
#endif
    } else if (argc > 1) {
        // Never use the interactive window station or its clipboard, even on test failure.
        const auto station = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
        if (!station || !SetProcessWindowStation(station)) result = 77;
        else {
            auto desktop = CreateDesktopW(L"PrivateClipTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
            if (!desktop || !SetThreadDesktop(desktop)) result = 77;
        }
        if (!result) {
            Check(EnsureFreeRdpLoaded(), "load bundled FreeRDP runtime");
            Check(SUCCEEDED(OleInitialize(nullptr)), "consumer OLE");
            CheckScreenshots();
            RdpSession session;
            session.SetForeground(false, true);
            Check(!session.IsForeground() && session.ClipboardSelected(), "minimize retains clipboard");
            session.SetForeground(true);
            Check(session.ClipboardSelected(), "restore retains clipboard");
            session.SetForeground(false, true);
            session.SetForeground(false);
            Check(!session.ClipboardSelected(), "switch while minimized revokes clipboard");
            CliprdrClientContext channel{};
            channel.ClientFileContentsRequest = Serve;
            ClipboardOle bridge;
            Check(bridge.Start(&channel), "attach file channel");
            const DWORD before = GetClipboardSequenceNumber();
            bridge.Publish(list, before);
            for (int i = 0; i < 200 && !bridge.Owns(GetClipboardSequenceNumber()); ++i) Sleep(10);
            Check(bridge.Owns(GetClipboardSequenceNumber()), "OLE file offer");
            Check(requests == 0, "copy must not read file data");
            IDataObject* object = nullptr;
            Check(SUCCEEDED(OleGetClipboard(&object)) && object, "get file offer");
            FORMATETC format{static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"FileContents")),
                             nullptr, DVASPECT_CONTENT, 1, TYMED_ISTREAM};
            STGMEDIUM medium{};
            Check(SUCCEEDED(object->GetData(&format, &medium)) && medium.pstm, "paste nested file");
            char buf[32]{};
            ULONG count = 0;
            Check(SUCCEEDED(medium.pstm->Read(buf, 5, &count)) && count == 5, "first chunk");
            Check(SUCCEEDED(medium.pstm->Read(buf + 5, 16, &count)) && count == 6 &&
                  std::string(buf, 11) == "hello world" && requests >= 2, "lazy multi-chunk transfer");
            Check(medium.pstm->Read(buf, 1, &count) == S_FALSE && count == 0, "end of file");
            ReleaseStgMedium(&medium);
            object->Release();
            bridge.Stop(&channel);
            OleUninitialize();
        }
    }
    fs::remove(file);
    fs::remove(empty);
    fs::remove(folder);
    fs::remove(root);
    return result;
}
