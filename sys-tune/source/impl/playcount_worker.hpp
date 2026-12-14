#pragma once

#include "playcount_format.hpp"
#include "stage4_wire.h"

#include <atomic>
#include <cstring>
#include <switch.h>

namespace tune::counts {

struct Event {
    uint32_t epoch;
    char path[PathBytes];
};

// One producer (audio), one consumer (SD worker). The reset epoch is read
// before publication, so an in-flight push cannot cross the reset boundary.
class PendingCounts {
public:
    static constexpr uint32_t Capacity = 8;
    static_assert(std::atomic<uint32_t>::is_always_lock_free);

    void Push(std::string_view path, uint32_t epoch) {
        if (path.size() >= PathBytes) {
            return;
        }
        const auto write = write_.load(std::memory_order_relaxed);
        if (write - read_.load(std::memory_order_acquire) == Capacity) {
            lost_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        auto& event = slots_[write % Capacity];
        event.epoch = epoch;
        std::memcpy(event.path, path.data(), path.size());
        event.path[path.size()] = 0;
        write_.store(write + 1, std::memory_order_release);
    }

    bool Pop(Event& out) {
        const auto read = read_.load(std::memory_order_relaxed);
        if (read == write_.load(std::memory_order_acquire)) {
            return false;
        }
        out = slots_[read % Capacity];
        read_.store(read + 1, std::memory_order_release);
        return true;
    }
    uint32_t Lost() const { return lost_.load(std::memory_order_relaxed); }

private:
    Event slots_[Capacity]{};
    std::atomic<uint32_t> read_{}, write_{}, lost_{};
};

struct Counters {
    uint32_t written, sd_errors, old_epoch, overflow;
};

void SetWorkerReady(bool ready);
void ProcessEvents(FsFileSystem* sd);
void Credit(std::string_view path);
Result GetReset(TunePlaycountResetV1& out);
Result RequestReset(uint32_t& ticket);
Counters Diagnostics();

}
