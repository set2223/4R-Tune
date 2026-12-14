#pragma once

#include <switch.h>
#include "listening.hpp"

namespace tune::impl {

inline constexpr u32 AudioRate = 48000;
inline constexpr u32 AudioChannels = 2;
inline constexpr size_t AudioFrameBytes = AudioChannels * sizeof(s16);
inline constexpr size_t BlockFrames = 2016;
inline constexpr size_t FirstBlockFrames = 256;
inline constexpr size_t BlockBytes = BlockFrames * AudioFrameBytes;
inline constexpr size_t AudioSlotBytes = (BlockBytes + 0xFFF) & ~size_t{0xFFF};
inline constexpr int AudioSlotCount = 4;
static_assert(AudioRate == ListenRate);

struct PlayedDiagnostics {
    u64 submitted, played, credited, last_raw, flush_before, flush_after;
    u32 rejected, errors;
};

class AudioOutput {
public:
    using Observer = void (*)(u64, u32);
    explicit AudioOutput(Observer observer = nullptr) : m_observer(observer) {}
    Result Open();
    bool Close();
    bool IsOpen() { return eventActive(&m_release); }
    Result Start();
    Result SetVolume(float volume);
    Result Collect();
    Result CollectReady();
    Result SynchronizeAfterWake();
    Result Discard();
    Result Wait(Event& control);
    Result Append(int slot, size_t bytes, u64 selection = 0, u32 skip = 0, u32 credit = 0);
    void PollPlayed();
    bool PendingFor(u64 selection) const { return m_played.Uses(selection); }
    bool DrainingForCounter() const { return m_observer && !m_played.Ready() && m_owned; }
    static PlayedDiagnostics Diagnostics();
    int FreeSlot() const;
    int Queued() const;
    s16* Samples(int slot);

private:
    Result CollectReleased(unsigned epoch);
    Result ConfirmReleased(unsigned epoch, bool* missing = nullptr);
    void ObservePlayed(u64 raw, bool after_wake);
    void RebasePlayed();

    Event m_release{};
    PlayedRanges<AudioSlotCount> m_played;
    Observer m_observer;
    unsigned m_owned{};
    unsigned m_wake_epoch{};
    bool m_open{};
    bool m_started{};
    bool m_release_ready{};
    bool m_release_wait_timed_out{};
};

}
