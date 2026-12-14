#include "music_player.hpp"

#include "../tune_result.hpp"
#include "../dsee/dsee_control.hpp"
#include "audio_output.hpp"
#include "audio_admission.hpp"
#include "aud_wrapper.h"
#include "config/config.hpp"
#include "diagnostics.hpp"
#include "hotkeys.hpp"
#include "playback_state.hpp"
#include "playcount_worker.hpp"
#include "pm/pm.hpp"
#include "sdmc/sdmc.hpp"
#include "source.hpp"
#include "volume_poll.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <nxExt.h>

namespace tune::impl {
namespace {

PlaybackState playback;
Listening<AudioSlotCount + 1> listening;
LockableMutex playback_mutex;
Event control_event;
Event pmdmnt_event;
std::atomic<bool> running{true};
std::atomic<float> volume{1.f};
std::atomic<float> title_volume{1.f};
std::atomic<float> default_title_volume{1.f};

void WakeAudio() {
    eventFire(&control_event);
}

void WakePowerWaits() {
    WakeAudio();
    eventFire(&pmdmnt_event);
}

template<typename Update>
void WakeAfter(Update update) {
    bool changed;
    {
        std::scoped_lock lock(playback_mutex);
        changed = update();
    }
    if (changed) {
        WakeAudio();
    }
}

void SetPaused(bool paused) {
    WakeAfter([=] { return playback.SetPaused(paused); });
}

float ValidVolume(float value) {
    return std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : 1.f;
}

bool StillCurrent(u64 generation) {
    std::scoped_lock lock(playback_mutex);
    return running.load() && playback.Current(generation);
}

void TrackFailed(u64 generation) {
    std::scoped_lock lock(playback_mutex);
    playback.Failed(generation);
}

CurrentStats ReadStats(Source& source) {
    const auto [current, total] = source.Tell();
    CurrentStats stats{};
    stats.sample_rate = source.GetSampleRate();
    stats.current_frame = std::min<u64>(current, UINT32_MAX);
    stats.total_frames = std::min<u64>(total, UINT32_MAX);
    return stats;
}

void PollDseeTestFile() {
    FsFile file;
    const Result rc = sdmc::OpenFile(&file, "/config/sys-tune/dsee_test.ini");
    if (R_FAILED(rc)) {
        if (R_VALUE(rc) == MAKERESULT(2, 1)) { // FS path not found, libnx fs_dev.c
            dsee::ObserveMissingIni();
        }
        return;
    }

    char text[dsee::IniMaxBytes];
    s64 size;
    u64 bytes;
    if (R_SUCCEEDED(fsFileGetSize(&file, &size)) && size > 0 && size <= static_cast<s64>(sizeof(text)) &&
        R_SUCCEEDED(fsFileRead(&file, 0, text, size, FsReadOption_None, &bytes)) && bytes == static_cast<u64>(size)) {
        dsee::ObserveIni({text, static_cast<size_t>(size)});
    }
    fsFileClose(&file);
}

void LoadInitialQueue() {
    char path[PathBytes];
    if (!config::get_load_path(path, sizeof(path))) {
        return;
    }

    FsDirEntryType type;
    if (R_FAILED(sdmc::GetType(path, &type))) {
        return;
    }
    if (type == FsDirEntryType_File) {
        Enqueue(path, std::strlen(path), EnqueueType::Back);
        return;
    }

    FsDir dir;
    if (R_FAILED(sdmc::OpenDir(&dir, path, FsDirOpenMode_ReadFiles | FsDirOpenMode_NoFileSize))) {
        return;
    }

    FsDirectoryEntry entries[4];
    s64 count;
    bool full = false;
    while (running.load() && !full && R_SUCCEEDED(fsDirRead(&dir, &count, std::size(entries), entries)) && count) {
        for (s64 i = 0; i < count; ++i) {
            char full_path[PathBytes];
            const int length = std::snprintf(full_path, sizeof(full_path), "%s/%s", path, entries[i].name);
            if (length > 0 && static_cast<size_t>(length) < sizeof(full_path) &&
                Enqueue(full_path, length, EnqueueType::Back) == OutOfMemory) {
                full = true;
                break;
            }
        }
    }
    fsDirClose(&dir);
}

}

Result Initialize() {
    R_TRY(eventCreate(&control_event, true));
    const Result rc = eventCreate(&pmdmnt_event, true);
    if (R_FAILED(rc)) {
        eventClose(&control_event);
        return rc;
    }
    playback.Init();
    const auto repeat = config::get_repeat();
    if (repeat >= 0 && repeat <= 2) {
        playback.SetRepeat(static_cast<RepeatMode>(repeat));
    }
    playback.SetShuffle(static_cast<ShuffleMode>(config::get_shuffle()));
    volume = ValidVolume(config::get_volume());
    default_title_volume = ValidVolume(config::get_default_title_volume());
    PollDseeTestFile();
    return 0;
}

void Exit() {
    running = false;
    WakePowerWaits();
}

void Close() {
    eventClose(&pmdmnt_event);
    eventClose(&control_event);
}

void TuneThreadFunc(void*) {
    LoadInitialQueue();

    AudioOutput audio([](u64 selection, u32 frames) { listening.Played(selection, frames, counts::Credit); });
    std::unique_ptr<Source> source;
    char active_path[PathBytes]{};
    u64 opened_selection = 0;
    u64 applied_generation = 0;
    u64 discarded = 0;
    u64 pause_revision = 0;
    unsigned wake_epoch = sleep::audioAdmission.WakeEpoch();
    float applied_volume = -1.f;
    bool first = true;
    bool had_source_pcm = false;
    unsigned primed_blocks = 0;
    bool reopen_output = false;
    u32 dsp_prefix = 0, dsp_debt = 0;
    struct {
        int slot = -1;
        size_t bytes = 0;
        bool source_block = false, full_source_block = false;
        CurrentStats stats{};
    } pending;

    const auto lose_output = [&] {
        reopen_output = !audio.Close();
        dsee::PublishEffective(dsee::Bypass);
        primed_blocks = 0;
        if (running.load()) {
            eventWait(&control_event, 10'000'000);
        }
    };
    while (running.load()) {
        if (sleep::audioAdmission.IsBlocked()) {
            primed_blocks = 0;
            eventWait(&control_event, UINT64_MAX);
            continue;
        }
        if (reopen_output) {
            if (!audio.Close())
                continue;
            reopen_output = false;
        }
        if (!audio.IsOpen()) {
            if (R_FAILED(audio.Open())) {
                eventWait(&control_event, 50'000'000);
                continue;
            }
            applied_volume = -1.f;
        }

        const auto epoch = sleep::audioAdmission.WakeEpoch();
        if (epoch != wake_epoch) {
            primed_blocks = 0;
            wake_epoch = epoch;
        }
        const Result sync = audio.SynchronizeAfterWake();
        if (sync == AudioSleeping)
            continue;
        if (R_FAILED(sync)) {
            lose_output();
            continue;
        }

        const float requested_volume = volume.load();
        if (requested_volume != applied_volume && R_SUCCEEDED(audio.SetVolume(requested_volume))) {
            applied_volume = requested_volume;
        }

        PlaybackWork work;
        {
            std::scoped_lock lock(playback_mutex);
            work = playback.Work(opened_selection);
        }
        const u64 generation = work.intent.generation;

        if (work.pause_revision != pause_revision) {
            if (work.paused || work.pause_revision - pause_revision > 1) {
                diag::Request(diag::Pause);
            }
            pause_revision = work.pause_revision;
            primed_blocks = 0;
        }

        if (work.intent.discard != discarded) {
            const u64 start = armGetSystemTick();
            const Result rc = audio.Discard();
            diag::Timing(diag::Metric::Flush, start);
            if (rc == AudioSleeping)
                continue;
            if (R_FAILED(rc)) {
                lose_output();
                continue;
            }
            dsee::PublishEffective(dsee::Bypass);
            discarded = work.intent.discard;
            pending.slot = -1;
            primed_blocks = 0;
        }

        if (!work.has_track) {
            if (source) {
                diag::Request(diag::Track);
            }
            source.reset();
            opened_selection = applied_generation = 0;
            dsee_stream_reset({}, dsee::DefaultRequest);
            dsee::PublishEffective(dsee::Bypass);
            eventWait(&control_event, UINT64_MAX);
            continue;
        }

        if (work.intent.selection != opened_selection) {
            source.reset();
            opened_selection = applied_generation = 0;
            if (!StillCurrent(generation)) {
                continue;
            }

            const u64 start = armGetSystemTick();
            source = OpenFile(work.path);
            const bool ready = source && source->IsOpen() && source->SetupResampler(AudioChannels, AudioRate);
            diag::Timing(diag::Metric::Open, start);
            if (!ready) {
                source.reset();
                TrackFailed(generation);
                diag::Request(diag::Track);
                continue;
            }

            opened_selection = work.intent.selection;
            CopyPath(active_path, sizeof(active_path), work.path);
            listening.Begin(opened_selection, active_path, source->Tell().second, source->GetSampleRate(),
                            [&](u64 id) { return audio.PendingFor(id); });
        }

        if (generation != applied_generation) {
            pending.slot = -1;
            if (!StillCurrent(generation)) {
                continue;
            }
            if (work.intent.seek) {
                const u64 start = armGetSystemTick();
                const bool ok = source->SeekTo(work.intent.frame);
                diag::Timing(diag::Metric::Seek, start);
                if (!ok) {
                    TrackFailed(generation);
                    diag::Request(diag::Seek);
                    continue;
                }
                if (!StillCurrent(generation)) {
                    continue;
                }
            }
            const CurrentStats stats = ReadStats(*source);
            const u64 reset_at = armGetSystemTick();
            dsee_stream_set_gain_comp(dsee::GainComp().enabled);
            dsee_stream_reset(source->GetDseeInput(), dsee::Requested());
            dsp_prefix = dsee_stream_delayed() ? DseeDelayFrames : 0;
            dsp_debt = 0;
            if (dsee_stream_delayed()) {
                diag::Timing(diag::Metric::Dsp, reset_at);
            }
            {
                std::scoped_lock lock(playback_mutex);
                if (!running.load() || !playback.Publish(generation, active_path, stats)) {
                    continue;
                }
            }
            applied_generation = generation;
            dsee::PublishEffective(dsee::Bypass);
            first = true;
            had_source_pcm = false;
            primed_blocks = 0;
            if (work.paused) {
                diag::Request(work.intent.seek ? diag::Seek : diag::Track);
            }
        }

        if (work.paused) {
            // A pause stops submissions. Account for the already audible
            // tail and then sleep on control only.
            const Result collect = audio.Queued() ? audio.Collect() : 0;
            if (collect == AudioSleeping)
                continue;
            if (R_FAILED(collect)) {
                lose_output();
            } else if (audio.Queued()) {
                const Result wait = audio.Wait(control_event);
                if (wait != AudioSleeping && R_FAILED(wait)) {
                    lose_output();
                }
            } else {
                audio.PollPlayed();
                eventWait(&control_event, UINT64_MAX);
            }
            continue;
        }

        if (audio.FreeSlot() < 0 || audio.DrainingForCounter()) {
            const Result collect = audio.Collect();
            if (collect == AudioSleeping)
                continue;
            if (R_FAILED(collect)) {
                lose_output();
                continue;
            }
            if (audio.FreeSlot() < 0 || audio.DrainingForCounter()) {
                const u64 start = armGetSystemTick();
                const Result rc = audio.Wait(control_event);
                diag::Timing(diag::Metric::Wait, start);
                if (rc != AudioSleeping && R_FAILED(rc)) {
                    lose_output();
                }
                continue;
            }
        }
        if (!StillCurrent(generation)) {
            continue;
        }

        if (pending.slot < 0) {
            const int slot = audio.FreeSlot();
            const size_t capacity = first ? FirstBlockFrames * AudioFrameBytes : BlockBytes;
            auto* pcm = audio.Samples(slot);
            const u64 decode_start = armGetSystemTick();
            auto bytes = source->Resample(reinterpret_cast<u8*>(pcm), capacity);
            diag::Timing(diag::Metric::Decode, decode_start);
            if (!StillCurrent(generation)) {
                continue;
            }
            if (bytes < 0 || static_cast<size_t>(bytes) > capacity || bytes % AudioFrameBytes != 0) {
                TrackFailed(generation);
                diag::Request(diag::Track);
                continue;
            }
            const bool source_block = bytes != 0;
            const bool full_source_block = static_cast<size_t>(bytes) == capacity;
            const CurrentStats stats = ReadStats(*source);
            const u64 dsp_start = armGetSystemTick();
            if (bytes) {
                had_source_pcm = true;
                dsee_stream_set_gain_comp(dsee::GainComp().enabled);
                dsee_stream_apply(dsee::Requested());
                if (dsee_stream_delayed()) {
                    dsee_stream_process(pcm, bytes / AudioFrameBytes);
                }
            } else {
                bytes = dsee_stream_drain(pcm, capacity / AudioFrameBytes) * AudioFrameBytes;
            }
            if (dsee_stream_delayed() && bytes) {
                diag::Timing(diag::Metric::Dsp, dsp_start);
            }
            if (!bytes) {
                std::scoped_lock lock(playback_mutex);
                if (!had_source_pcm) {
                    playback.Failed(generation);
                } else {
                    playback.Finish(generation);
                }
                continue;
            }
            pending = {slot, static_cast<size_t>(bytes), source_block, full_source_block, stats};
        }

        Result output = audio.CollectReady();
        if (R_SUCCEEDED(output) && audio.DrainingForCounter())
            continue;
        if (R_SUCCEEDED(output))
            output = audio.Start();
        if (output == AudioSleeping)
            continue;
        if (R_FAILED(output)) {
            lose_output();
            continue;
        }
        // Admission is serialized with commands, but the synchronous audout
        // IPC happens unlocked. A command accepted after this check can race
        // one in-flight append. The new discard epoch flushes it next.
        bool continuous;
        {
            std::scoped_lock lock(playback_mutex);
            if (!running.load() || !playback.Current(generation)) {
                continue;
            }
            if (playback.Paused())
                continue;
            continuous = playback.PauseRevision() == pause_revision;
        }
        const auto [slot, bytes, source_block, full_source_block, stats] = pending;
        const bool empty = audio.Queued() == 0;
        const u64 append_start = armGetSystemTick();
        const u32 frames = bytes / AudioFrameBytes;
        const u32 skip = std::min(dsp_prefix, frames);
        const u32 credit = source_block ? frames - skip : std::min(frames - skip, dsp_debt);
        const Result submit = audio.Append(slot, bytes, work.intent.selection, skip, credit);
        const u64 accepted = armGetSystemTick();
        diag::Timing(diag::Metric::Append, append_start, accepted);
        if (submit == AudioSleeping)
            continue;
        if (R_FAILED(submit)) {
            lose_output();
            continue;
        }
        pending.slot = -1;
        dsp_prefix -= skip;
        if (source_block) {
            dsp_debt += skip;
        } else {
            dsp_debt -= credit;
        }
        bool current;
        {
            std::scoped_lock lock(playback_mutex);
            current = playback.Current(generation);
            continuous = continuous && playback.PauseRevision() == pause_revision;
            playback.Update(generation, stats);
            if (current) {
                dsee::PublishEffective(dsee_stream_effective());
            }
        }
        if (current) {
            if (first) {
                if (work.intent.command_tick) {
                    diag::Timing(diag::Metric::Transition, work.intent.command_tick, accepted);
                }
                diag::Request(work.intent.seek ? diag::Seek : diag::Track);
            } else if (primed_blocks >= 2 && empty && continuous && full_source_block &&
                       (!stats.total_frames || stats.current_frame < stats.total_frames)) {
                diag::QueueEmpty();
                primed_blocks = 0;
            }
            if (primed_blocks < 2) {
                ++primed_blocks;
            }
        }
        first = false;
    }

    audio.Close();
    dsee::PublishEffective(dsee::Bypass);
}

void GpioThreadFunc(void* ptr) {
    auto* session = static_cast<GpioPadSession*>(ptr);
    bool was_paused = false;
    GpioValue old_value = GpioValue_High;
    while (running.load()) {
        GpioValue value;
        if (R_SUCCEEDED(gpioPadGetValue(session, &value))) {
            if (old_value == GpioValue_Low && value == GpioValue_High) {
                WakeAfter([&] {
                    was_paused = playback.Paused();
                    return playback.SetPaused(true);
                });
            } else if (old_value == GpioValue_High && value == GpioValue_Low && !was_paused) {
                WakeAfter([] { return playback.SetAutomaticPause(false); });
            }
            old_value = value;
        }
        svcSleepThread(10'000'000);
    }
}

void PmdmntThreadFunc(void*) {
    const u64 poll_delay = armGetSystemTickFreq();
    u64 next_poll = armGetSystemTick() + poll_delay;
    u64 next_hotkeys = 0;
    VolumePoll volume_poll;
    while (running.load()) {
        if (sleep::audioAdmission.IsBlocked()) {
            eventWait(&pmdmnt_event, UINT64_MAX);
            continue;
        }
        u64 pid{}, tid{};
        if (pm::PollCurrentPidTid(&pid, &tid)) {
            title_volume = ValidVolume(config::get_title_volume(tid));
            const bool enabled = config::get_title_enabled_with_default(tid);
            WakeAfter([=] { return playback.SetAutomaticPause(!enabled); });
        }

        const u64 now = armGetSystemTick();
        if (now >= next_hotkeys) {
            hotkeys::Poll(pid != 0);
            next_hotkeys = now + poll_delay / 50;
        }
        // The title may open its audio session after the process change.
        const float target_volume = title_volume.load();
        const unsigned epoch = sleep::audioAdmission.WakeEpoch();
        volume_poll.Update(pid, target_volume, epoch, now, poll_delay,
            [](u64 pid, float volume) { return audWrapperSetProcessMasterVolume(pid, 0, volume); });
        if (now >= next_poll) {
            PollDseeTestFile();
            next_poll = now + poll_delay;
        }
        eventWait(&pmdmnt_event, 10'000'000);
    }
}

bool GetStatus() {
    std::scoped_lock lock(playback_mutex);
    return !playback.Paused();
}

void Play() { SetPaused(false); }
void Pause() { SetPaused(true); }

bool PauseForSleep() {
    const bool changed = playback.PauseForSleep();
    if (changed)
        WakeAudio();
    return changed;
}

void InterruptAudioWaitForSleep() {
    WakePowerWaits();
}

void WakeAfterSleep() {
    WakePowerWaits();
    diag::Request(diag::Power);
}

void Next() {
    WakeAfter([] { return playback.Next(armGetSystemTick()); });
}

void Prev() {
    WakeAfter([] { return playback.Prev(armGetSystemTick()); });
}

bool ApplyHotkey(hotkeys::Action action) {
    using hotkeys::Action;
    const auto step = [](std::atomic<float>& level, float delta) {
        float current = level.load();
        while (!level.compare_exchange_weak(current, std::clamp(current + delta, 0.f, 1.f))) {}
    };
    bool wake = false;
    {
        std::scoped_lock lock(playback_mutex);
        if (sleep::audioAdmission.IsBlocked())
            return false;
        switch (action) {
        case Action::Prev: wake = playback.Prev(armGetSystemTick()); break;
        case Action::Next: wake = playback.Next(armGetSystemTick()); break;
        case Action::Pause: wake = playback.SetPaused(!playback.Paused()); break;
        case Action::Shuffle:
            playback.SetShuffle(playback.Shuffle() == ShuffleMode::Off ? ShuffleMode::On : ShuffleMode::Off);
            break;
        case Action::Repeat:
            playback.SetRepeat(static_cast<RepeatMode>((unsigned(playback.Repeat()) + 1) % 3));
            break;
        case Action::MusicDown: case Action::MusicUp:
            step(volume, action == Action::MusicUp ? 0.05f : -0.05f);
            wake = true;
            break;
        case Action::GameUp: case Action::GameDown:
            step(title_volume, action == Action::GameUp ? 0.05f : -0.05f);
            break;
        }
    }
    if (wake)
        WakeAudio();
    return true;
}

float GetVolume() { return volume.load(); }

void SetVolume(float value) {
    value = ValidVolume(value);
    volume = value;
    WakeAudio();
    config::set_volume(value);
}

float GetTitleVolume() { return title_volume.load(); }

void SetTitleVolume(float value) {
    title_volume = ValidVolume(value);
}

float GetDefaultTitleVolume() { return default_title_volume.load(); }

void SetDefaultTitleVolume(float value) {
    value = ValidVolume(value);
    default_title_volume = value;
    config::set_default_title_volume(value);
}

RepeatMode GetRepeatMode() {
    std::scoped_lock lock(playback_mutex);
    return playback.Repeat();
}

void SetRepeatMode(RepeatMode mode) {
    std::scoped_lock lock(playback_mutex);
    playback.SetRepeat(mode);
}

ShuffleMode GetShuffleMode() {
    std::scoped_lock lock(playback_mutex);
    return playback.Shuffle();
}

void SetShuffleMode(ShuffleMode mode) {
    std::scoped_lock lock(playback_mutex);
    // Play order and the selected slot change together. The audio generation
    // stays valid, so neither the decoder nor the output queue is touched.
    playback.SetShuffle(mode);
}

u32 GetPlaylistSize() {
    std::scoped_lock lock(playback_mutex);
    return playback.Size();
}

Result GetPlaylistItem(u32 index, char* buffer, size_t size) {
    if (!buffer || !size) {
        return InvalidArgument;
    }
    std::scoped_lock lock(playback_mutex);
    return playback.GetItem(index, buffer, size);
}

Result GetCurrentQueueItem(CurrentStats* out, char* buffer, size_t size) {
    std::scoped_lock lock(playback_mutex);
    if (!buffer || !size) {
        return InvalidArgument;
    }
    return playback.GetCurrent(out, buffer, size);
}

void ClearQueue() {
    WakeAfter([] {
        playback.Clear(armGetSystemTick());
        return true;
    });
}

void MoveQueueItem(u32 src, u32 dst) {
    std::scoped_lock lock(playback_mutex);
    playback.Move(src, dst);
}

void Select(u32 index) {
    WakeAfter([=] { return playback.Select(index, armGetSystemTick()); });
}

void Seek(u32 position) {
    WakeAfter([=] { return playback.Seek(position, armGetSystemTick()); });
}

Result Enqueue(const char* buffer, size_t length, EnqueueType type) {
    if (!buffer || !length) {
        return InvalidPath;
    }

    // API 4 clients send either strlen(path) or strlen(path)+1 bytes.
    const auto* end = static_cast<const char*>(std::memchr(buffer, 0, std::min(length, PathBytes)));
    const size_t bytes = end ? static_cast<size_t>(end - buffer) : length;
    if (bytes >= PathBytes) {
        return InvalidPath;
    }
    char path[PathBytes];
    std::memcpy(path, buffer, bytes);
    path[bytes] = '\0';
    if (GetSourceType(path) == SourceType::NONE || !sdmc::FileExists(path)) {
        return InvalidPath;
    }

    bool first;
    {
        std::scoped_lock lock(playback_mutex);
        first = playback.Size() == 0;
        if (!playback.Enqueue(path, type)) {
            return OutOfMemory;
        }
    }
    if (first) {
        WakeAudio();
    }
    return 0;
}

Result Remove(u32 index) {
    Result rc;
    WakeAfter([&] {
        const u64 generation = playback.Generation();
        rc = playback.Remove(index, armGetSystemTick());
        return !playback.Current(generation);
    });
    return rc;
}

}
