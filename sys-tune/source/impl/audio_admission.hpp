#pragma once

#include "../tune_result.hpp"
#include <atomic>
#include <bit>

namespace tune::sleep {

enum class AudioOp : unsigned {
    None, Append, GetReleased, GetPlayed, Flush, Stop, Start, Contains,
    SetVolume, Open, RegisterEvent, Close, GameOutputVolume, GameInputVolume,
    GameExit, HidInitialize,
};

// Each operation has one owning caller. Publish the active operations,
// gate and wake epoch together so PSC can capture the timeout in one read.
class AudioAdmission {
public:
    static_assert(std::atomic<u64>::is_always_lock_free);
    static_assert(unsigned(AudioOp::HidInitialize) < 31);

    bool Enter(AudioOp op, unsigned epoch) {
        const u64 mask = Bit(op);
        auto value = state_.load();
        if (value & (Blocked | mask) || value >> 32 != epoch)
            return false;
        // The tick is published by the admission CAS. While the gate is
        // closed no caller can start a new lease for this operation.
        started_[unsigned(op)].store(armGetSystemTick(), std::memory_order_relaxed);
        while (!(value & (Blocked | mask)) && value >> 32 == epoch) {
            if (state_.compare_exchange_weak(value, value | mask))
                return true;
        }
        return false;
    }

    void Leave(AudioOp op) { state_.fetch_and(~Bit(op)); }
    bool Block() { return !(state_.fetch_or(Blocked) & Blocked); }
    void Unblock() {
        auto value = state_.load();
        while ((value & Blocked) &&
               !state_.compare_exchange_weak(value, (value & ~Blocked) + (u64{1} << 32))) {}
    }
    unsigned WakeEpoch() const { return state_.load() >> 32; }
    bool IsBlocked() const { return state_.load() & Blocked; }
    bool Idle() const { return ActiveOps() == 0; }
    AudioOp ActiveOperation() const {
        const auto active = ActiveOps();
        return active ? static_cast<AudioOp>(std::countr_zero(active)) : AudioOp::None;
    }
    u32 OperationAgeUs(AudioOp op, u64 observed_at) const {
        const u64 start = started_[unsigned(op)].load(std::memory_order_relaxed);
        // A request timestamp can precede an admission racing gate closure.
        if (op == AudioOp::None || start > observed_at)
            return 0;
        const u64 us = armTicksToNs(observed_at - start) / 1000;
        return us > UINT32_MAX ? UINT32_MAX : static_cast<u32>(us);
    }

private:
    static constexpr u64 Blocked = u64{1} << 31;
    static constexpr u64 Bit(AudioOp op) { return u64{1} << unsigned(op); }
    u64 ActiveOps() const { return state_.load() & (Blocked - 1); }
    std::atomic<u64> state_{};
    std::atomic<u64> started_[unsigned(AudioOp::HidInitialize) + 1]{};
};

inline AudioAdmission audioAdmission;

template <typename Dispatch>
Result AudioIpc(AudioOp op, unsigned epoch, Dispatch dispatch) {
    if (!audioAdmission.Enter(op, epoch))
        return AudioSleeping;
    const Result rc = audioAdmission.IsBlocked() || audioAdmission.WakeEpoch() != epoch
        ? AudioSleeping : dispatch();
    audioAdmission.Leave(op);
    return rc;
}

template <typename Dispatch>
Result AudioIpc(AudioOp op, Dispatch dispatch) {
    return AudioIpc(op, audioAdmission.WakeEpoch(), dispatch);
}

}
