#pragma once
#include "../tune_result.hpp"
#include <atomic>

namespace tune::impl {

struct AudaDiagnostics { u64 calls, skipped, errors; };

inline std::atomic<u64> auda_calls{}, auda_skipped{}, auda_errors{};
static_assert(std::atomic<u64>::is_always_lock_free);

inline AudaDiagnostics ReadAudaDiagnostics() {
    return {auda_calls.load(std::memory_order_relaxed), auda_skipped.load(std::memory_order_relaxed),
            auda_errors.load(std::memory_order_relaxed)};
}

template <typename Dispatch>
Result CountAudaIpc(Dispatch dispatch) {
    auda_calls.fetch_add(1, std::memory_order_relaxed);
    const Result rc = dispatch();
    if (R_FAILED(rc))
        auda_errors.fetch_add(1, std::memory_order_relaxed);
    return rc;
}

struct VolumePoll {
    std::uint64_t applied_pid = 0;
    float applied_volume = 0;
    std::uint64_t failed_pid = 0;
    float failed_volume = 0;
    std::uint64_t next = 0;
    unsigned epoch = 0;

    bool Due(std::uint64_t current_pid, float target, unsigned wake, std::uint64_t now) const {
        const auto previous_pid = failed_pid ? failed_pid : applied_pid;
        const auto previous_volume = failed_pid ? failed_volume : applied_volume;
        return current_pid && (current_pid != previous_pid || target != previous_volume || wake != epoch || now >= next);
    }

    void Attempted(std::uint64_t current_pid, float target, unsigned wake, std::uint64_t now, std::uint64_t interval, bool success) {
        epoch = wake;
        next = now + interval;
        if (success) {
            applied_pid = current_pid;
            applied_volume = target;
            failed_pid = 0;
        } else {
            failed_pid = current_pid;
            failed_volume = target;
        }
    }

    void ClearPid() { applied_pid = failed_pid = 0; }

    template <typename Apply>
    void Update(u64 pid, float volume, unsigned wake, u64 now, u64 interval, Apply apply) {
        if (!pid) {
            ClearPid();
        } else if (!Due(pid, volume, wake, now)) {
            auda_skipped.fetch_add(1, std::memory_order_relaxed);
        } else {
            const Result rc = apply(pid, volume);
            if (rc != AudioSleeping)
                Attempted(pid, volume, wake, now, interval, R_SUCCEEDED(rc));
        }
    }
};
}
