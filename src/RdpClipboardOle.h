#pragma once
#include "FreeRdpApi.h"
#include "RdpClipboardFiles.h"
#include <condition_variable>
#include <mutex>
#include <thread>
#include <system_error>

namespace remote {

// OLE invokes IStream::Read on the apartment publishing the clipboard. It
// must pump messages independently of the thread receiving CLIPRDR responses.
class ClipboardOle {
    HANDLE changed_ = nullptr;
    std::thread apartment_;
    std::mutex mutex_;
    std::condition_variable settled_;
    CliprdrFileContext* file_ = nullptr;
    std::string pending_;
    DWORD expected_ = 0;
    DWORD published_ = 0;
    DWORD publisherThread_ = 0;
    bool calling_ = false;
    bool stopping_ = false;

    static const void* FileList(void* user, const char* name, size_t* length) {
        if (std::strcmp(name, "FileGroupDescriptorW") != 0) return nullptr;
        const auto& data = *static_cast<const std::string*>(user);
        *length = data.size();
        return data.data();
    }

    void Run() {
        if (FAILED(OleInitialize(nullptr))) return;
        while (true) {
            const DWORD result = MsgWaitForMultipleObjects(1, &changed_, FALSE, INFINITE, QS_ALLINPUT);
            if (result == WAIT_OBJECT_0) {
                std::string offer;
                CliprdrFileContext* file = nullptr;
                {
                    std::unique_lock lock(mutex_);
                    if (!file_ || stopping_) break;
                    if (pending_.empty() || expected_ != GetClipboardSequenceNumber()) {
                        std::string{}.swap(pending_);
                        continue;
                    }
                    offer.swap(pending_);
                    file = file_;
                    calling_ = true;
                    publisherThread_ = GetCurrentThreadId();
                }
                // OleSetClipboard can synchronously call back into Explorer. Never
                // hold mutex_ while it runs or the session worker can stall with it.
                const char* types[] = {"text/uri-list"};
                const bool offered =
                    GetFreeRdpApi().file_set_local_clipboard_data(file, FileList, &offer, types, 1);
                {
                    std::scoped_lock lock(mutex_);
                    calling_ = false;
                    if (offered) published_ = GetClipboardSequenceNumber();
                    settled_.notify_all();
                }
                // The bundled Windows file provider initializes OLE once per offer.
                if (offered) OleUninitialize();
            } else if (result == WAIT_OBJECT_0 + 1) {
                MSG msg{};
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            } else break;
        }
        if (published_ &&
            GetWindowThreadProcessId(GetClipboardOwner(), nullptr) == GetCurrentThreadId())
            OleSetClipboard(nullptr);
        OleUninitialize();
    }

public:
    bool Start(CliprdrClientContext* channel) {
        auto& api = GetFreeRdpApi();
        if (!api.file_new || !api.file_free || !api.file_init || !api.file_uninit ||
            !api.file_notify_new_server_format_list || !api.file_notify_new_client_format_list ||
            !api.file_set_local_clipboard_data || !api.file_has_local_support) return false;
        changed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!changed_) return false;
        {
            std::scoped_lock lock(mutex_);
            stopping_ = false;
            calling_ = false;
        }
        file_ = api.file_new(channel->rdpcontext);
        if (!file_ || !api.file_init(file_, channel) || !api.file_has_local_support(file_)) {
            Stop(channel);
            return false;
        }
        return true;
    }

    void Stop(CliprdrClientContext* channel) {
        {
            std::unique_lock lock(mutex_);
            stopping_ = true;
            settled_.wait(lock, [&] { return !calling_; });
            if (file_) {
                auto& api = GetFreeRdpApi();
                api.file_uninit(file_, channel);
                api.file_free(file_);
                file_ = nullptr;
            }
            std::string{}.swap(pending_);
        }
        if (apartment_.joinable()) {
            SetEvent(changed_);
            apartment_.join();
        }
        if (changed_) CloseHandle(changed_);
        changed_ = nullptr;
        published_ = 0;
        publisherThread_ = 0;
        if (!channel) return;
        channel->custom = nullptr;
        channel->ServerFileContentsResponse = nullptr;
        channel->ServerLockClipboardData = nullptr;
        channel->ServerUnlockClipboardData = nullptr;
    }

    void Invalidate(bool remote) {
        std::scoped_lock lock(mutex_);
        std::string{}.swap(pending_);
        if (!file_ || stopping_) return;
        auto& api = GetFreeRdpApi();
        if (remote) api.file_notify_new_server_format_list(file_);
        else api.file_notify_new_client_format_list(file_);
    }

    bool Owns(DWORD sequence) {
        std::scoped_lock lock(mutex_);
        // Rendering delayed OLE formats may advance the sequence without a new copy.
        return (published_ && published_ == sequence) ||
            (publisherThread_ &&
             GetWindowThreadProcessId(GetClipboardOwner(), nullptr) == publisherThread_);
    }

    void Publish(std::string data, DWORD expected) {
        if (!ValidClipboardList(data.data(), data.size())) return;
        std::scoped_lock lock(mutex_);
        if (!file_ || stopping_) return;
        // Text and outgoing file offers don't need an OLE publisher thread.
        if (!apartment_.joinable()) {
            try {
                apartment_ = std::thread(&ClipboardOle::Run, this);
            } catch (const std::system_error&) {
                return;
            }
        }
        expected_ = expected;
        pending_ = std::move(data);
        SetEvent(changed_);
    }
};

} // namespace remote
