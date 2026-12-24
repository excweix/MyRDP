#pragma once
#include "FreeRdpRuntime.h"


#include <windows.h>
#include <freerdp/client.h>
#include <freerdp/client/cmdline.h>
#include <freerdp/client/client_cliprdr_file.h>
#include <freerdp/client/channels.h>
#include <freerdp/transport_io.h>
#include <freerdp/autodetect.h>
#include <freerdp/freerdp.h>
#include <freerdp/gdi/gdi.h>
#include <freerdp/graphics.h>
#include <freerdp/codec/color.h>
#include <freerdp/client/rdpgfx.h>
#include <freerdp/input.h>
#include <freerdp/multitransport.h>
#include <freerdp/channels/drdynvc.h>
#include <freerdp/channels/channels.h>
#include <freerdp/update.h>
#include <freerdp/settings.h>
#include <winpr/synch.h>

// FreeRDP 3.x 运行库以 RCDATA 资源形式内嵌在 exe 中，首次连接前释放到用户缓存目录
// 并按需 LoadLibrary。exe 本身不静态导入 freerdp3.dll / freerdp-client3.dll，
// 这样发布物只有一个独立 exe，无需在旁放置 DLL。
struct FreeRdpApi {
    decltype(&::graphics_register_pointer) registerPointer = nullptr;
    decltype(&::freerdp_image_copy_from_pointer_data) convertPointer = nullptr;
    LONGLONG (*decodeTicks)() = nullptr;
    decltype(&::rdp_update_lock) lockUpdate = nullptr;
    decltype(&::rdp_update_unlock) unlockUpdate = nullptr;
    decltype(&::freerdp_get_stats) stats = nullptr;
    decltype(&::freerdp_multitransport_get_tunnel_state) tunnelState = nullptr;
    decltype(&::freerdp_settings_get_bool) getBool = nullptr;
    int (*decoderHardware)(RdpgfxClientContext*, UINT16, BOOL) = nullptr;
    decltype(&::freerdp_device_collection_find) findDevice = nullptr;
    decltype(&::freerdp_client_add_device_channel) addDevice = nullptr;
    decltype(&::freerdp_client_add_dynamic_channel) addDynamicChannel = nullptr;
    decltype(&::cliprdr_file_context_new) file_new = nullptr;
    decltype(&::cliprdr_file_context_free) file_free = nullptr;
    decltype(&::cliprdr_file_context_init) file_init = nullptr;
    decltype(&::cliprdr_file_context_uninit) file_uninit = nullptr;
    decltype(&::cliprdr_file_context_set_local_clipboard_data) file_set_local_clipboard_data = nullptr;
    decltype(&::cliprdr_file_context_notify_new_server_format_list) file_notify_new_server_format_list = nullptr;
    decltype(&::cliprdr_file_context_notify_new_client_format_list) file_notify_new_client_format_list = nullptr;
    decltype(&::cliprdr_file_context_has_local_support) file_has_local_support = nullptr;

    decltype(&::PubSub_Subscribe) subscribe = nullptr;
    decltype(&::PubSub_Unsubscribe) unsubscribe = nullptr;
    decltype(&::freerdp_client_OnChannelConnectedEventHandler) channelConnected = nullptr;
    decltype(&::freerdp_client_OnChannelDisconnectedEventHandler) channelDisconnected = nullptr;
    decltype(&::freerdp_get_io_callbacks) getIoCallbacks = nullptr;
    decltype(&::freerdp_set_io_callbacks) setIoCallbacks = nullptr;
    decltype(&::freerdp_settings_get_uint32) getUint32 = nullptr;
    decltype(&::gdi_resize) gdiResize = nullptr;
    decltype(&::autodetect_get) autodetect_get = nullptr;
    decltype(&::freerdp_client_context_new) freerdp_client_context_new = nullptr;
    decltype(&::freerdp_client_context_free) freerdp_client_context_free = nullptr;
    decltype(&::freerdp_client_load_channels) freerdp_client_load_channels = nullptr;
    decltype(&::freerdp_client_start) freerdp_client_start = nullptr;
    decltype(&::freerdp_client_stop) freerdp_client_stop = nullptr;
    decltype(&::freerdp_connect) freerdp_connect = nullptr;
    decltype(&::freerdp_disconnect) freerdp_disconnect = nullptr;
    decltype(&::freerdp_reconnect) freerdp_reconnect = nullptr;
    decltype(&::freerdp_abort_connect_context) abortConnect = nullptr;
    decltype(&::freerdp_error_info) errorInfo = nullptr;
    decltype(&::freerdp_get_last_error) freerdp_get_last_error = nullptr;
    decltype(&::freerdp_get_last_error_name) lastErrorName = nullptr;
    decltype(&::freerdp_shall_disconnect_context) freerdp_shall_disconnect_context = nullptr;
    decltype(&::freerdp_get_event_handles) freerdp_get_event_handles = nullptr;
    decltype(&::freerdp_check_event_handles) freerdp_check_event_handles = nullptr;
    decltype(&::freerdp_settings_set_bool) freerdp_settings_set_bool = nullptr;
    decltype(&::freerdp_settings_set_string) freerdp_settings_set_string = nullptr;
    decltype(&::freerdp_settings_set_uint32) freerdp_settings_set_uint32 = nullptr;
    decltype(&::freerdp_channels_get_id_by_name) channelId = nullptr;
    decltype(&::freerdp_input_send_unicode_keyboard_event) sendUnicode = nullptr;
    decltype(&::freerdp_input_send_synchronize_event) syncKeyboard = nullptr;
    decltype(&::freerdp_input_send_keyboard_event) freerdp_input_send_keyboard_event = nullptr;
    decltype(&::freerdp_input_send_mouse_event) freerdp_input_send_mouse_event = nullptr;
    decltype(&::freerdp_input_send_extended_mouse_event) freerdp_input_send_extended_mouse_event = nullptr;
    // Optional in older bundled runtimes: single-PDU batched input delivery.
    decltype(&::freerdp_input_send_batched) sendInputBatched = nullptr;
    decltype(&::gdi_init) gdi_init = nullptr;
    decltype(&::gdi_free) gdi_free = nullptr;
};

FreeRdpApi& GetFreeRdpApi();

namespace remote {
struct RdpSessionOptions;
bool ConfigureSettings(rdpSettings* settings, const RdpSessionOptions& options);
}

