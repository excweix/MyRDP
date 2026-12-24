#pragma once

#include <cstdint>
#include <list>
#include <string>

namespace remote {

// UI thread only. Entries keep a stable address, newest selection first.
// Posted messages carry a generation, never a device index or a raw pointer.
template<class Window>
class SessionList {
public:
    struct Entry {
        int device = -1;
        std::uintptr_t id = 0;
        Window window;
        std::wstring title, endpoint, status;
        bool starting = false;
    };

    Entry& Current() { return entries_.empty() ? idle_ : entries_.front(); }
    Entry* Find(int device) {
        for (auto& entry : entries_) if (entry.device == device) return &entry;
        return nullptr;
    }
    Entry* Lookup(std::uintptr_t id) {
        for (auto& entry : entries_) if (entry.id == id) return &entry;
        return nullptr;
    }
    Entry& Select(int device) {
        if (Current().device == device) return Current();
        if (!entries_.empty()) Current().window.SetVisible(false);
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->device == device) {
                entries_.splice(entries_.begin(), entries_, it);
                return Current();
            }
        }
        auto& entry = entries_.emplace_front();
        entry.device = device;
        entry.id = ++generation_;
        return entry;
    }
    void Remove(int device) {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->device != device) continue;
            // Closing a popup may synchronously dispatch focus/activation messages.
            std::list<Entry> retired;
            retired.splice(retired.begin(), entries_, it);
            retired.front().window.Close();
            return;
        }
    }
    void DeviceDeleted(int index) {
        Remove(index);
        for (auto& entry : entries_) if (entry.device > index) --entry.device;
    }
    void CloseAll() {
        std::list<Entry> retired;
        retired.swap(entries_);
        for (auto& entry : retired) entry.window.Close();
    }
    const auto& Entries() const { return entries_; }

private:
    std::list<Entry> entries_;
    Entry idle_;
    std::uintptr_t generation_ = 0;
};

} // namespace remote
