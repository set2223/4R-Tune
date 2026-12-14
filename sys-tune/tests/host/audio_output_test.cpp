#include "audio_output.hpp"
#include "audio_admission.hpp"
#include "playback_state.hpp"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <vector>

using namespace tune::impl;

namespace {
Service service;
std::vector<AudioOutBuffer*> queue;
std::vector<AudioOutBuffer*> released;
std::vector<size_t> submitted;
bool started;
bool flush_works = true;
bool flush_error;
bool stop_works = true;
unsigned starts, stops, flushes;
unsigned ipc_calls;
u64 played;
bool flush_moves_counter;
std::vector<std::pair<u64, u32>> credited;

void release_all() {
    released.insert(released.end(), queue.begin(), queue.end());
    queue.clear();
}
}

Service* audoutGetServiceSession_AudioOut() { return &service; }
Result hostDispatch(unsigned id, void* out, HostDispatch p) {
    ++ipc_calls;
    if (id == 4) {
        assert(p.out_handle_attrs[0] == SfOutHandleAttr_HipcCopy);
        *p.out_handles = 19;
        return 0;
    }
    assert(id == 8);
    auto* dst = static_cast<AudioOutBuffer**>(p.buffers[0].ptr);
    const size_t n = std::min(released.size(), p.buffers[0].size / sizeof(*dst));
    std::copy_n(released.begin(), n, dst);
    released.erase(released.begin(), released.begin() + n);
    *static_cast<u32*>(out) = n;
    return 0;
}

Result audoutInitialize() { ++ipc_calls; return 0; }
void audoutExit() {
    ++ipc_calls;
    queue.clear();
    released.clear();
    started = false;
    played = 0;
}
u32 audoutGetSampleRate() { return AudioRate; }
u32 audoutGetChannelCount() { return AudioChannels; }
u32 audoutGetPcmFormat() { return PcmFormat_Int16; }
Result audoutStartAudioOut() { ++ipc_calls; started = true; ++starts; return 0; }
Result audoutStopAudioOut() {
    ++ipc_calls;
    ++stops;
    if (!stop_works) {
        return 1;
    }
    release_all();
    started = false;
    return 0;
}
Result audoutAppendAudioOutBuffer(AudioOutBuffer* buffer) {
    ++ipc_calls;
    assert(started && std::find(queue.begin(), queue.end(), buffer) == queue.end());
    assert(reinterpret_cast<uintptr_t>(buffer->buffer) % 4096 == 0 && buffer->buffer_size == 8192);
    queue.push_back(buffer);
    submitted.push_back(buffer->data_size);
    return 0;
}
Result audoutContainsAudioOutBuffer(AudioOutBuffer* buffer, bool* contains) {
    ++ipc_calls;
    *contains = std::find(queue.begin(), queue.end(), buffer) != queue.end();
    return 0;
}
Result audoutFlushAudioOutBuffers(bool* flushed) {
    ++ipc_calls;
    ++flushes;
    *flushed = flush_works && !queue.empty();
    if (*flushed) {
        if (flush_moves_counter)
            played += 10000;
        release_all();
    }
    return flush_error ? 1 : 0;
}
Result audoutGetAudioOutPlayedSampleCount(u64* value) { ++ipc_calls; *value = played; return 0; }
Result audoutSetAudioOutVolume(float) { ++ipc_calls; return 0; }
void eventLoadRemote(Event* event, Handle handle, bool autoclear) { *event = {handle, 0, autoclear}; }
bool eventActive(Event* event) { return event->revent != INVALID_HANDLE; }
void eventClose(Event* event) { *event = {}; }
Result eventWait(Event* event, u64 timeout) {
    assert(event->revent == 19 && timeout == 0);
    return released.empty() ? KERNELRESULT(TimedOut) : 0;
}
Result waitObjects(s32*, const Waiter* waits, s32 count, u64 timeout) {
    assert(count == 2 && waits[0].handle == 11 && waits[1].handle == 19 && timeout != UINT64_MAX);
    return KERNELRESULT(TimedOut);
}

int main() {
    static_assert(AudioSlotCount == 4 && BlockBytes == 8064 && AudioSlotBytes == 8192);
    AudioOutput out;
    assert(out.Open() == 0 && out.Start() == 0);
    for (const size_t size : {FirstBlockFrames * AudioFrameBytes, BlockBytes, BlockBytes, size_t{68}}) {
        assert(out.Append(out.FreeSlot(), size) == 0);
    }
    assert(out.FreeSlot() == -1 && out.Queued() == 4 && submitted.front() == 1024 && submitted.back() == 68);
    assert(out.Append(0, 4) != 0);
    Event control{11, 0, true};
    assert(out.Wait(control) == 0);
    release_all();
    assert(out.CollectReady() == 0 && out.Queued() == 0);

    PlaybackState playback;
    playback.Init();
    playback.Enqueue("/a.wav", tune::EnqueueType::Back);
    playback.Enqueue("/b.wav", tune::EnqueueType::Back);
    const u64 old = playback.Work(0).intent.generation;
    for (int i = 0; i < AudioSlotCount; ++i) {
        assert(out.Append(out.FreeSlot(), BlockBytes) == 0);
    }
    playback.Next(100); // arrived during resampling the old track
    assert(!playback.Current(old));
    assert(out.Discard() == 0 && queue.empty() && released.empty());
    assert(stops == 0 && flushes == 1);
    assert(out.Append(out.FreeSlot(), 4) == 0);
    assert(out.Collect() == 0 && out.Queued() == 1); // no old pointer release can free the new block

    flush_works = false;
    assert(out.Discard() == 0 && queue.empty() && stops == 1);
    assert(out.Start() == 0 && starts == 2);
    assert(out.Append(out.FreeSlot(), 4) == 0);
    release_all(); // false flag: all buffers already released
    assert(out.Discard() == 0 && stops == 1);

    assert(out.Append(out.FreeSlot(), 4) == 0);
    flush_error = true;
    stop_works = false;
    assert(out.Discard() != 0 && out.Queued() == 1 && queue.size() == 1);
    out.Close(); // session is closed before the old memory can be reused
    assert(out.Open() == 0 && out.Queued() == 0 && out.FreeSlot() == 0);
    assert(out.Append(0, 3) != 0);
    out.Close();

    stop_works = flush_works = true;
    flush_error = false;
    flush_moves_counter = true;
    AudioOutput counted([](u64 id, u32 frames) { credited.emplace_back(id, frames); });
    assert(counted.Open() == 0 && counted.Start() == 0);
    assert(counted.Append(0, 128 * 4, 42, 8, 120) == 0);
    assert(counted.Append(1, 17 * 4, 43, 0, 17) == 0); // next selection on natural EOF
    counted.PollPlayed();
    assert(credited.empty()); // append and pause without played frames
    played += 4; // partial DSP prefix
    counted.PollPlayed();
    assert(credited.empty());
    played += 17;
    counted.PollPlayed();
    assert((credited == decltype(credited){{42, 13}}));
    played += 115;
    assert(counted.Discard() == 0);
    assert((credited == decltype(credited){{42, 13}, {42, 107}, {43, 8}}));
    assert(counted.Append(0, 9 * 4, 43, 0, 9) == 0);
    played += 9;
    release_all();
    assert(counted.Collect() == 0 && credited.back().first == 43 && credited.back().second == 9);
    counted.Close();
    assert(counted.Open() == 0 && counted.Start() == 0);
    assert(counted.Append(0, 4, 44, 0, 1) == 0);
    for (unsigned cycle = 0; cycle < 12; ++cycle) {
        assert(tune::sleep::audioAdmission.Block() && tune::sleep::audioAdmission.Idle());
        const auto before = ipc_calls;
        AudioOutput cold;
        assert(cold.Open() == tune::AudioSleeping);
        assert(cold.Start() == tune::AudioSleeping);
        assert(!counted.Close());
        counted.PollPlayed();
        assert(counted.IsOpen() && counted.Queued() == 1);
        assert(counted.Collect() == tune::AudioSleeping);
        assert(counted.Discard() == tune::AudioSleeping);
        assert(counted.Append(1, 4, 45, 0, 1) == tune::AudioSleeping);
        assert(counted.SetVolume(.5f) == tune::AudioSleeping);
        assert(ipc_calls == before);
        tune::sleep::audioAdmission.Unblock();
    }
    played += 1;
    counted.PollPlayed();
    assert(credited.back().first == 44 && credited.back().second == 1);
    const auto rejected = AudioOutput::Diagnostics().rejected;
    played += 10'000; // released-buffer notification can lag the hardware count
    counted.PollPlayed(); // no pending range after crediting 44
    assert(counted.Append(1, 4, 46, 0, 1) == 0);
    counted.PollPlayed();
    assert(AudioOutput::Diagnostics().rejected == rejected);
    played += 10'000; // now simulate a jump while a range is genuinely pending
    counted.PollPlayed();
    assert(counted.DrainingForCounter() && AudioOutput::Diagnostics().rejected == rejected + 1);
    release_all();
    assert(counted.Collect() == 0 && !counted.DrainingForCounter());
    assert(counted.Append(0, 4, 47, 0, 1) == 0);
    ++played;
    counted.PollPlayed();
    assert(credited.back().first == 47 && credited.back().second == 1);
    assert(AudioOutput::Diagnostics().rejected == rejected + 1);
    counted.Close();
    std::puts("AudioOut: lengths, PCM ownership, partial played, EOF overlap, pause, flush rebase, reopen PASS");
}
