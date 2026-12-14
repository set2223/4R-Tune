#include "audio_output.hpp"
#include "audio_admission.hpp"
#include "diagnostics.hpp"
#include "resume_after_sleep.hpp"
#include "../tune_result.hpp"

#include <bit>
#include <atomic>

namespace tune::impl {
using sleep::AudioOp;
namespace {

AudioOutBuffer buffers[AudioSlotCount];
alignas(0x1000) s16 audio_memory[AudioSlotCount][AudioSlotBytes / sizeof(s16)];
static_assert(sizeof(audio_memory[0]) == AudioSlotBytes);
static_assert(std::atomic<u64>::is_always_lock_free);
std::atomic<u64> submitted_frames{}, played_frames{}, credited_frames{}, raw_count{}, flush_before{}, flush_after{};
std::atomic<u32> rejected_counts{}, counter_errors{};

}

Result AudioOutput::Open() {
    if (!m_open) {
        R_TRY(sleep::AudioIpc(AudioOp::Open, [] { return audoutInitialize(); }));
        m_open = true;
    }
    if (audoutGetSampleRate() != AudioRate || audoutGetChannelCount() != AudioChannels ||
        audoutGetPcmFormat() != PcmFormat_Int16) {
        Close();
        return VoiceInitFailure;
    }

    // libnx 4.12 keeps its Release event private. Register the same event
    // (IAudioOut command 4) so we can wait for either it or a control change.
    Handle handle = INVALID_HANDLE;
    const Result rc = sleep::AudioIpc(AudioOp::RegisterEvent, [&] {
        return serviceDispatch(audoutGetServiceSession_AudioOut(), 4,
            .out_handle_attrs = { SfOutHandleAttr_HipcCopy },
            .out_handles = &handle);
    });
    if (R_FAILED(rc)) {
        if (rc != AudioSleeping)
            Close();
        return rc;
    }
    eventLoadRemote(&m_release, handle, true);
    m_wake_epoch = sleep::audioAdmission.WakeEpoch();

    for (int i = 0; i < AudioSlotCount; ++i) {
        buffers[i] = {};
        buffers[i].buffer = audio_memory[i];
        buffers[i].buffer_size = AudioSlotBytes;
    }
    return 0;
}

bool AudioOutput::Close() {
    if (m_open) {
        PollPlayed();
        if (m_started) {
            if (sleep::AudioIpc(AudioOp::Stop, [] { return audoutStopAudioOut(); }) == AudioSleeping)
                return false;
            m_started = false;
        }
        if (sleep::AudioIpc(AudioOp::Close, [] { audoutExit(); return Result{0}; }) == AudioSleeping)
            return false;
        if (eventActive(&m_release)) {
            eventClose(&m_release);
        }
        m_open = m_started = false;
        m_release_ready = m_release_wait_timed_out = false;
        m_owned = 0;
        m_played.Rebase(0, false);
    }
    return true;
}

Result AudioOutput::Start() {
    if (!m_started) {
        R_TRY(sleep::AudioIpc(AudioOp::Start, [] { return audoutStartAudioOut(); }));
        m_started = true;
        RebasePlayed();
    }
    return 0;
}

Result AudioOutput::SetVolume(float volume) {
    return sleep::AudioIpc(AudioOp::SetVolume, [&] { return audoutSetAudioOutVolume(volume); });
}

void AudioOutput::RebasePlayed() {
    if (m_observer) {
        u64 raw = 0;
        const Result rc = sleep::AudioIpc(AudioOp::GetPlayed, m_wake_epoch,
            [&] { return audoutGetAudioOutPlayedSampleCount(&raw); });
        if (rc == AudioSleeping)
            return;
        const bool valid = R_SUCCEEDED(rc);
        m_played.Rebase(raw, valid);
        if (valid) {
            raw_count.store(raw, std::memory_order_relaxed);
        } else {
            ++counter_errors;
        }
    }
}

void AudioOutput::PollPlayed() {
    if (m_wake_epoch != sleep::audioAdmission.WakeEpoch()) {
        SynchronizeAfterWake();
        return;
    }
    if (!m_played.Pending()) {
        return;
    }
    u64 raw;
    const Result rc = sleep::AudioIpc(AudioOp::GetPlayed, m_wake_epoch,
        [&] { return audoutGetAudioOutPlayedSampleCount(&raw); });
    if (rc == AudioSleeping)
        return;
    if (R_FAILED(rc)) {
        ++counter_errors;
        return;
    }
    if (m_wake_epoch == sleep::audioAdmission.WakeEpoch())
        ObservePlayed(raw, false);
}

void AudioOutput::ObservePlayed(u64 raw, bool after_wake) {
    const u64 prior = m_played.Raw();
    raw_count.store(raw, std::memory_order_relaxed);
    u32 credited = 0;
    if (m_played.Observe(raw, [&](u64 selection, u32 frames) {
            m_observer(selection, frames);
            credited += frames;
        })) {
        played_frames.fetch_add(raw - prior, std::memory_order_relaxed);
        credited_frames.fetch_add(credited, std::memory_order_relaxed);
    } else if (!after_wake) {
        ++rejected_counts;
    }
}

PlayedDiagnostics AudioOutput::Diagnostics() {
    return {submitted_frames.load(), played_frames.load(), credited_frames.load(), raw_count.load(),
            flush_before.load(), flush_after.load(), rejected_counts.load(), counter_errors.load()};
}

Result AudioOutput::Collect() {
    R_TRY(SynchronizeAfterWake());
    return CollectReady();
}

Result AudioOutput::CollectReleased(unsigned epoch) {
    // Same HOS 3.0+ command as audoutGetReleasedAudioOutBuffer, with an
    // array large enough to retrieve every outstanding release in one IPC.
    AudioOutBuffer* released[AudioSlotCount]{};
    u32 count = 0;
    bool timed = false;
    u64 start = 0, finish = 0;
    const Result rc = sleep::AudioIpc(AudioOp::GetReleased, epoch, [&]() -> Result {
        R_UNLESS(!sleep::PscRequestPending(), AudioSleeping);
        timed = diag::Enabled();
        if (timed)
            start = armGetSystemTick();
        const Result dispatched = serviceDispatchOut(audoutGetServiceSession_AudioOut(), 8, count,
            .buffer_attrs = { SfBufferAttr_HipcAutoSelect | SfBufferAttr_Out },
            .buffers = { { released, sizeof(released) } });
        if (timed)
            finish = armGetSystemTick();
        return dispatched;
    });
    if (timed)
        diag::Timing(diag::Metric::GetReleased, start, finish);
    R_TRY(rc);
    m_release_ready = m_release_wait_timed_out = false;
    R_UNLESS(count <= AudioSlotCount, VoiceInitFailure);
    for (u32 n = 0; n < count; ++n) {
        for (int slot = 0; slot < AudioSlotCount; ++slot) {
            if (released[n] == &buffers[slot]) {
                m_owned &= ~(1u << slot);
                break;
            }
        }
    }
    return 0;
}

Result AudioOutput::CollectReady() {
    if (!m_owned)
        return 0;
    if (!m_release_ready) {
        const Result rc = eventWait(&m_release, 0);
        if (rc == KERNELRESULT(TimedOut))
            return 0;
        R_TRY(rc);
        m_release_ready = true;
    }
    const auto owned = m_owned;
    R_TRY(CollectReleased(m_wake_epoch));
    if (m_owned != owned)
        PollPlayed();
    return 0;
}

Result AudioOutput::ConfirmReleased(unsigned epoch, bool* missing) {
    R_TRY(CollectReleased(epoch));
    unsigned absent = 0;
    for (int slot = 0; slot < AudioSlotCount; ++slot) {
        if (m_owned & (1u << slot)) {
            bool busy = true;
            R_TRY(sleep::AudioIpc(AudioOp::Contains, epoch,
                [&] { return audoutContainsAudioOutBuffer(&buffers[slot], &busy); }));
            if (!busy) {
                absent |= 1u << slot;
            }
        }
    }
    // Consume releases observed during the Contains checks before reusing
    // the pointer tags. Discard never passes ownership based on the flag alone.
    R_TRY(CollectReleased(epoch));
    absent &= m_owned;
    m_owned &= ~absent;
    if (missing)
        *missing = absent != 0;
    return 0;
}

Result AudioOutput::SynchronizeAfterWake() {
    R_UNLESS(!sleep::audioAdmission.IsBlocked(), AudioSleeping);
    const auto epoch = sleep::audioAdmission.WakeEpoch();
    if (m_wake_epoch == epoch)
        return 0;

    // The device can release or lose buffers while asleep. Check ownership
    // before rebasing; an unknown interval never earns play-count credit.
    bool missing = false;
    if (m_owned)
        R_TRY(ConfirmReleased(epoch, &missing));
    if (m_observer && m_started) {
        u64 raw = 0;
        const Result rc = sleep::AudioIpc(AudioOp::GetPlayed, epoch,
            [&] { return audoutGetAudioOutPlayedSampleCount(&raw); });
        R_UNLESS(rc != AudioSleeping && epoch == sleep::audioAdmission.WakeEpoch(), AudioSleeping);
        if (R_FAILED(rc)) {
            ++counter_errors;
            m_played.Rebase(raw, false);
        } else {
            raw_count.store(raw, std::memory_order_relaxed);
            if (!missing && m_played.Pending())
                ObservePlayed(raw, true);
            if (missing || !m_owned)
                m_played.Rebase(raw, !m_owned);
        }
    }
    m_wake_epoch = epoch;
    return 0;
}

Result AudioOutput::Discard() {
    R_TRY(SynchronizeAfterWake());
    PollPlayed();
    flush_before.store(m_played.Raw(), std::memory_order_relaxed);
    m_played.Rebase(0, false);
    if (!m_owned) {
        RebasePlayed();
        flush_after.store(m_played.Raw(), std::memory_order_relaxed);
        return 0;
    }

    bool flushed = false;
    const auto flushBuffers = [&] {
        return sleep::AudioIpc(AudioOp::Flush, [&] { return audoutFlushAudioOutBuffers(&flushed); });
    };
    const Result flush = flushBuffers();
    R_UNLESS(flush != AudioSleeping, AudioSleeping);
    const Result confirm = ConfirmReleased(m_wake_epoch);
    R_UNLESS(confirm != AudioSleeping, AudioSleeping);
    if (R_SUCCEEDED(flush) && R_SUCCEEDED(confirm) && !m_owned) {
        // A false flag here is safe: the queue was independently emptied.
        RebasePlayed();
        flush_after.store(m_played.Raw(), std::memory_order_relaxed);
        return 0;
    }

    // If flush did not release all buffers, stop and check again. The caller
    // closes the session on failure and starts a fresh one before reusing PCM.
    R_TRY(sleep::AudioIpc(AudioOp::Stop, [] { return audoutStopAudioOut(); }));
    m_started = false;
    R_UNLESS(flushBuffers() != AudioSleeping, AudioSleeping);
    R_TRY(ConfirmReleased(m_wake_epoch));
    RebasePlayed();
    flush_after.store(m_played.Raw(), std::memory_order_relaxed);
    return m_owned ? VoiceInitFailure : 0;
}

Result AudioOutput::Wait(Event& control) {
    R_UNLESS(!sleep::audioAdmission.IsBlocked(), AudioSleeping);
    s32 index = -1;
    const Waiter waits[]{waiterForEvent(&control), waiterForEvent(&m_release)};
    const Result rc = waitObjects(&index, waits, 2, 50'000'000);
    if (R_SUCCEEDED(rc) && index == 1)
        m_release_ready = true;
    R_UNLESS(!sleep::audioAdmission.IsBlocked(), AudioSleeping);
    // Recover a lost notification after two full waits. The recovery uses
    // the same PSC and epoch checks as a signalled release.
    const bool timed_out = rc == KERNELRESULT(TimedOut);
    if (timed_out && m_release_wait_timed_out)
        m_release_ready = true;
    m_release_wait_timed_out = timed_out;
    return timed_out ? 0 : rc;
}

Result AudioOutput::Append(int slot, size_t bytes, u64 selection, u32 skip, u32 credit) {
    R_UNLESS(m_wake_epoch == sleep::audioAdmission.WakeEpoch(), AudioSleeping);
    R_UNLESS(slot >= 0 && slot < AudioSlotCount && !(m_owned & (1u << slot)), InvalidArgument);
    R_UNLESS(bytes && bytes <= BlockBytes && bytes % AudioFrameBytes == 0, InvalidArgument);
    if (m_observer) {
        if (!m_owned)
            PollPlayed();
        if (!m_played.Pending()) {
            RebasePlayed();
        }
    }
    buffers[slot].data_size = bytes;
    R_TRY(sleep::AudioIpc(AudioOp::Append, m_wake_epoch,
        [&] { return audoutAppendAudioOutBuffer(&buffers[slot]); }));
    m_owned |= 1u << slot;
    if (m_observer) {
        const u32 frames = bytes / AudioFrameBytes;
        submitted_frames.fetch_add(frames, std::memory_order_relaxed);
        if (!m_played.Append(selection, frames, skip, credit)) {
            ++rejected_counts;
        }
    }
    return 0;
}

int AudioOutput::FreeSlot() const {
    for (int slot = 0; slot < AudioSlotCount; ++slot) {
        if (!(m_owned & (1u << slot))) {
            return slot;
        }
    }
    return -1;
}

int AudioOutput::Queued() const {
    return std::popcount(m_owned);
}

s16* AudioOutput::Samples(int slot) {
    return audio_memory[slot];
}

}
