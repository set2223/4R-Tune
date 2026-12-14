#include "impl/resume_after_sleep.hpp"
#include "impl/audio_admission.hpp"
#include "impl/audio_output.hpp"
#include "impl/aud_wrapper.h"
#include "impl/diagnostics.hpp"
#include "impl/playback_state.hpp"
#include "impl/volume_poll.hpp"
#include <cassert>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <algorithm>

namespace {
std::mutex m;
std::condition_variable cv;
std::deque<PscPmState> requests;
std::vector<std::string> loglines;
bool signaled, psc_open, config_value = true, write_success = true;
int fail_step, writes, pause_calls;
unsigned audio_calls;
unsigned output_calls, credited_frames;
u64 played;
std::vector<AudioOutBuffer*> queued, released;
tune::impl::PlaybackState playback;
Event audio_control{11, 0, true};
bool audio_waiting, audio_woken;
bool simulate_release_timeout;
bool hold_psc_worker, hold_get_request, release_ipc_stalled, collect_done;
std::atomic<bool> psc_signaled{}, audio_signaled{};
std::atomic<bool> force_timeout{};
std::atomic<u64> simulated_tick{};
std::atomic<bool> diagnostics_enabled{};
unsigned release_samples;
unsigned auda_output_calls, auda_input_calls;
bool inspect_ack;
bool ack_blocked;
unsigned ack_epoch;
unsigned ack_audio_dispatches;
PscPmState last_state;
struct HostThread { void (*fn)(void*); void* arg; std::thread worker; };
void log(const char* s) { std::lock_guard lock(m); loglines.emplace_back(s); cv.notify_all(); }
void wait_for(const char* s) {
    std::unique_lock lock(m);
    assert(cv.wait_for(lock, std::chrono::seconds(3), [&] { return std::find(loglines.begin(),loglines.end(),s) != loglines.end(); }));
}
void push(PscPmState s) {
    std::lock_guard lock(m);
    requests.push_back(s);
    psc_signaled = true;
    cv.notify_all();
}
void clear() { std::lock_guard lock(m); loglines.clear(); requests.clear(); signaled = false; }
size_t index(const char* s) { std::lock_guard lock(m); auto i=std::find(loglines.begin(),loglines.end(),s); assert(i!=loglines.end()); return i-loglines.begin(); }
}
namespace config {
bool get_resume_after_sleep() { return config_value; }
bool set_resume_after_sleep(bool value) { ++writes; if (!write_success) return false; config_value=value; return true; }
}
namespace tune::hotkeys { void SuppressInput() {} }
namespace tune::diag {
bool Enabled() { return diagnostics_enabled.load(); }
void Timing(Metric metric, u64 start, u64 finish) {
    assert(metric == Metric::GetReleased && finish - start == 53'000);
    assert(sleep::audioAdmission.Idle());
    ++release_samples;
}
}

namespace tune::impl {
void InterruptAudioWaitForSleep() {
    std::lock_guard lock(m);
    audio_woken = true;
    loglines.emplace_back("audio_interrupt");
    cv.notify_all();
}
bool PauseForSleep() { ++pause_calls; log("pause"); return playback.PauseForSleep(); }
void WakeAfterSleep() { log("wake"); }
}
u64 armGetSystemTick() { return simulated_tick.load(); }
void svcSleepThread(s64 ns) {
    if (force_timeout.load())
        simulated_tick.fetch_add(ns);
    std::this_thread::yield();
}
Result eventCreate(Event* e, bool a) { if(fail_step==1)return 1; *e={2,3,a}; log("event_create"); return 0; }
Result eventFire(Event*) { std::lock_guard lock(m); signaled=true; loglines.emplace_back("stop"); cv.notify_all(); return 0; }
void eventClose(Event* e) { log(e->revent==1 ? "module_event_close" : "stop_event_close"); }
Result pscmInitialize() { log("init"); if(fail_step==2)return 2; psc_open=true; return 0; }
void pscmExit() { assert(psc_open); psc_open=false; log("exit"); }
Result pscmGetPmModule(PscPmModule* p, PscPmModuleId id, const u32* deps, size_t count, bool ac) { assert(static_cast<u32>(id)==691 && count==1 && deps[0]==28 && ac); log("register"); if(fail_step==3)return 3; p->event={1,0,true}; return 0; }
Result pscPmModuleGetRequest(PscPmModule*, PscPmState* state, u32* flags) {
    std::unique_lock lock(m);
    loglines.emplace_back("get");
    cv.notify_all();
    cv.wait(lock, [] { return !hold_get_request; });
    if (fail_step == 6)
        return 6;
    assert(!requests.empty());
    *state = last_state = requests.front();
    requests.pop_front();
    *flags = 0xA5;
    return 0;
}
Result pscPmModuleAcknowledge(PscPmModule*, PscPmState state) {
    assert(state == last_state);
    if (inspect_ack) {
        using namespace tune::sleep;
        ack_blocked = audioAdmission.IsBlocked();
        ack_epoch = audioAdmission.WakeEpoch();
        AudioIpc(AudioOp::GetReleased, [] { ++ack_audio_dispatches; return Result{0}; });
        assert(audWrapperSetProcessMasterVolume(77, 0, 0.5f) == (ack_blocked ? tune::AudioSleeping : 0));
    }
    log("ack");
    return fail_step==7 ? 7 : 0;
}
Result pscPmModuleFinalize(PscPmModule*) { log("finalize"); return fail_step==8 ? 8 : 0; }
void pscPmModuleClose(PscPmModule*) { log("module_close"); }
Result threadCreate(Thread* t, void(*fn)(void*), void* arg, void* stack, size_t size, int, int) { assert(stack && size==8192); log("thread_create"); if(fail_step==4)return 4; t->opaque=new HostThread{fn,arg,{}}; return 0; }
Result threadStart(Thread* t) { log("thread_start"); if(fail_step==5)return 5; auto* h=static_cast<HostThread*>(t->opaque); h->worker=std::thread(h->fn,h->arg); return 0; }
Result threadWaitForExit(Thread* t) { auto* h=static_cast<HostThread*>(t->opaque); h->worker.join(); log("join"); return 0; }
Result threadClose(Thread* t) { delete static_cast<HostThread*>(t->opaque); t->opaque=nullptr; log("thread_close"); return 0; }
void diagAbortWithResult(Result) { std::abort(); }
Result waitObjects(s32* idx, const Waiter* w, s32 n, u64) {
    assert(n == 2);
    std::unique_lock lock(m);
    if (w[0].handle == 11) {
        assert(w[1].handle == 19 && tune::sleep::audioAdmission.Idle());
        if (audio_signaled.exchange(false)) {
            *idx = 1;
            return 0;
        }
        if (simulate_release_timeout)
            return KERNELRESULT(TimedOut);
        audio_waiting = true;
        cv.notify_all();
        const bool interrupted = cv.wait_for(lock, std::chrono::seconds(1), [] { return audio_woken; });
        return interrupted ? 0 : KERNELRESULT(TimedOut);
    }
    assert(w[0].handle == 1 && w[1].handle == 2);
    cv.wait(lock, [] { return signaled || (!hold_psc_worker && !requests.empty()); });
    *idx = requests.empty() ? 1 : 0;
    return 0;
}

Service* audoutGetServiceSession_AudioOut() { static Service service; return &service; }
extern "C" Result audaInitialize() { std::abort(); }
extern "C" void audaExit() { std::abort(); }
extern "C" Result audaRequestSuspendAudio(u64, u64) { std::abort(); }
extern "C" Result audaRequestResumeAudio(u64, u64) { std::abort(); }
extern "C" Result audaGetAudioOutputProcessMasterVolume(u64, float*) { std::abort(); }
extern "C" Result audaGetAudioOutputProcessRecordVolume(u64, float*) { std::abort(); }
extern "C" Result audaSetAudioOutputProcessRecordVolume(u64, u64, float) { std::abort(); }
extern "C" Result audaSetAudioOutputProcessMasterVolume(u64 pid, u64 delay, float volume) {
    assert(pid == 77 && delay == 0 && volume == 0.5f);
    ++auda_output_calls;
    return 0;
}
extern "C" Result audaSetAudioInputProcessMasterVolume(u64 pid, u64 delay, float volume) {
    assert(pid == 77 && delay == 0 && volume == 0.5f);
    ++auda_input_calls;
    return 0;
}
Result hostDispatch(unsigned id, void* out, HostDispatch p) {
    ++output_calls;
    if (id == 4) {
        *p.out_handles = 19;
    } else {
        assert(id == 8);
        std::unique_lock lock(m);
        if ((psc_signaled && hold_psc_worker) || hold_get_request) {
            release_ipc_stalled = true;
            cv.notify_all();
            assert(cv.wait_for(lock, std::chrono::seconds(3), [] {
                return std::find(loglines.begin(), loglines.end(), "ack") != loglines.end();
            }));
        }
        std::copy(released.begin(), released.end(), static_cast<AudioOutBuffer**>(p.buffers[0].ptr));
        *static_cast<u32*>(out) = released.size();
        released.clear();
        if (diagnostics_enabled)
            simulated_tick += 53'000;
    }
    return 0;
}
Result audoutInitialize() { ++output_calls; return 0; }
void audoutExit() { ++output_calls; queued.clear(); released.clear(); }
u32 audoutGetSampleRate() { return tune::impl::AudioRate; }
u32 audoutGetChannelCount() { return tune::impl::AudioChannels; }
u32 audoutGetPcmFormat() { return PcmFormat_Int16; }
Result audoutStartAudioOut() { ++output_calls; return 0; }
Result audoutStopAudioOut() { ++output_calls; return 0; }
Result audoutSetAudioOutVolume(float) { ++output_calls; return 0; }
Result audoutAppendAudioOutBuffer(AudioOutBuffer* buffer) { ++output_calls; queued.push_back(buffer); return 0; }
Result audoutGetAudioOutPlayedSampleCount(u64* count) { ++output_calls; *count = played; return 0; }
Result audoutContainsAudioOutBuffer(AudioOutBuffer* buffer, bool* contains) {
    ++output_calls;
    *contains = std::find(queued.begin(), queued.end(), buffer) != queued.end();
    return 0;
}
Result audoutFlushAudioOutBuffers(bool*) { std::abort(); }
void eventLoadRemote(Event* event, Handle handle, bool autoclear) { *event = {handle, 0, autoclear}; }
bool eventActive(Event* event) { return event->revent != INVALID_HANDLE; }
Result svcWaitSynchronization(s32* index, const Handle* handles, s32 count, u64 timeout) {
    assert(count == 1 && handles[0] == 1 && timeout == 0);
    *index = 0;
    return psc_signaled ? 0 : KERNELRESULT(TimedOut);
}
Result eventWait(Event* event, u64 timeout) {
    assert(timeout == 0);
    auto& signal = event->revent == 1 ? psc_signaled : audio_signaled;
    return signal.exchange(false) ? 0 : KERNELRESULT(TimedOut);
}

namespace {
enum class SleepEntry { AudioWait, PscSignalled, PscReadPending };

void HardwareTransitions(bool resume) {
    using namespace tune::impl;
    using namespace tune::sleep;
    assert(SetResumeEnabled(resume) == 0);
    playback.SetPaused(false);
    AudioOutput output(nullptr);
    assert(output.Open() == 0 && output.Start() == 0);
    assert(output.Append(0, BlockBytes, 1, 0, BlockFrames) == 0);
    const auto epoch = audioAdmission.WakeEpoch();
    const int pauses_before = pause_calls;
    const u32 actual_pauses_before = ReadDiagnostics().pauses;
    diagnostics_enabled = true;
    inspect_ack = true;
    ack_audio_dispatches = 0;
    const auto transition = [&](PscPmState state, bool expect_blocked, unsigned expected_epoch) {
        const bool was_blocked = audioAdmission.IsBlocked();
        const auto before_auda = ReadAudaDiagnostics().calls;
        clear();
        push(state);
        wait_for("ack");
        assert(ack_blocked == expect_blocked && ack_epoch == expected_epoch);
        if (state == PscPmState_Awake && was_blocked)
            wait_for("wake");
        while (PscRequestPending() && !audioAdmission.IsBlocked())
            std::this_thread::yield();
        if (state != PscPmState_Awake) {
            const auto before = output_calls;
            audio_signaled = true;
            assert(output.Collect() == tune::AudioSleeping && output_calls == before);
            assert(audWrapperSetProcessMasterVolume(77, 0, 0.5f) == tune::AudioSleeping);
            assert(audioAdmission.WakeEpoch() == expected_epoch && audioAdmission.IsBlocked());
        }
        assert(ReadAudaDiagnostics().calls == before_auda + (expect_blocked ? 0 : 2));
    };
    const auto check_trace = [](std::initializer_list<PscPmState> expected) {
        tune::diag::PscTrace::Entries trace;
        const size_t count = ReadPscTrace(trace);
        assert(count >= expected.size());
        size_t i = count - expected.size();
        for (auto state : expected) {
            const auto& entry = trace[i++];
            assert(entry.state == unsigned(state) && entry.op == 0 && entry.op_age_us == 0);
            assert(entry.drain_us == 0 && entry.timeout_op == 0 && entry.timeout_op_age_us == 0);
        }
    };
    transition(PscPmState_Awake, false, epoch);
    assert(ack_audio_dispatches == 1 && pause_calls == pauses_before);
    transition(PscPmState_ReadyAwaken, true, epoch);
    assert(ack_audio_dispatches == 1 && pause_calls == pauses_before);
    simulated_tick += 50'000'000;
    transition(PscPmState_ReadySleep, true, epoch);
    assert(playback.Paused() == !resume);
    transition(PscPmState_ReadySleepCritical, true, epoch);
    transition(PscPmState_ReadyAwakenCritical, true, epoch);
    transition(PscPmState_ReadyAwaken, true, epoch);
    transition(PscPmState_Awake, true, epoch);
    assert(!audioAdmission.IsBlocked() && audioAdmission.WakeEpoch() == epoch + 1);
    assert(ReadDiagnostics().pauses == actual_pauses_before + !resume);
    assert(ack_audio_dispatches == 1);
    check_trace({PscPmState_Awake, PscPmState_ReadyAwaken, PscPmState_ReadySleep,
        PscPmState_ReadySleepCritical, PscPmState_ReadyAwakenCritical,
        PscPmState_ReadyAwaken, PscPmState_Awake});
    tune::diag::PscTrace::Entries trace;
    const size_t count = ReadPscTrace(trace);
    assert(trace[count - 5].dt_ms == 50);
    const unsigned repeat_epoch = audioAdmission.WakeEpoch();
    playback.SetPaused(false);
    transition(PscPmState_ReadyAwaken, true, repeat_epoch);
    transition(PscPmState_ReadySleep, true, repeat_epoch);
    transition(PscPmState_ReadySleepCritical, true, repeat_epoch);
    transition(PscPmState_ReadyAwakenCritical, true, repeat_epoch);
    transition(PscPmState_ReadyAwaken, true, repeat_epoch);
    transition(PscPmState_ReadySleep, true, repeat_epoch);
    transition(PscPmState_ReadySleepCritical, true, repeat_epoch);
    transition(PscPmState_ReadyAwakenCritical, true, repeat_epoch);
    transition(PscPmState_ReadyAwaken, true, repeat_epoch);
    transition(PscPmState_Awake, true, repeat_epoch);
    assert(audioAdmission.WakeEpoch() == repeat_epoch + 1 && playback.Paused() == !resume);
    assert(ReadDiagnostics().pauses == actual_pauses_before + 2 * !resume);
    check_trace({PscPmState_ReadySleepCritical, PscPmState_ReadyAwakenCritical,
        PscPmState_ReadyAwaken, PscPmState_ReadySleep, PscPmState_ReadySleepCritical,
        PscPmState_ReadyAwakenCritical, PscPmState_ReadyAwaken, PscPmState_Awake});
    diagnostics_enabled = false;
    inspect_ack = false;
    released = queued;
    queued.clear();
    assert(output.Collect() == 0);
    assert(output.Close());
    const auto auda_before = ReadAudaDiagnostics().calls;
    assert(audWrapperSetProcessMasterVolume(77, 0, 0.5f) == 0);
    assert(ReadAudaDiagnostics().calls == auda_before + 2);

    // A spurious intermediate wake request still closes admission until 0.
    const auto next_epoch = audioAdmission.WakeEpoch();
    const int pauses = pause_calls;
    inspect_ack = true;
    transition(PscPmState_ReadyAwaken, true, next_epoch);
    assert(pause_calls == pauses);
    transition(PscPmState_Awake, true, next_epoch);
    assert(!audioAdmission.IsBlocked() && audioAdmission.WakeEpoch() == next_epoch + 1);
    if (!resume) {
        for (auto state : {PscPmState_ReadySleepCritical, PscPmState_ReadyShutdown}) {
            playback.SetPaused(false);
            const auto open_epoch = audioAdmission.WakeEpoch();
            const auto before = ReadDiagnostics().pauses;
            transition(state, true, open_epoch);
            assert(playback.Paused() && ReadDiagnostics().pauses == before + 1);
            transition(PscPmState_Awake, true, open_epoch);
            assert(playback.Paused());
        }
    }
    inspect_ack = false;
    assert(ReadDiagnostics().audio_timeouts == 0 && AudioOutput::Diagnostics().rejected == 0);
}

void SleepWhileWaitingForAudio(bool resume, SleepEntry entry) {
    using namespace tune::impl;
    using namespace tune::sleep;
    assert(SetResumeEnabled(resume) == 0);
    playback.SetPaused(false);
    played = 90'000;
    credited_frames = 0;
    AudioOutput output([](u64 selection, u32 frames) { assert(selection == 1); credited_frames += frames; });
    assert(output.Open() == 0 && output.Start() == 0);
    for (int i = 0; i < AudioSlotCount; ++i)
        assert(output.Append(i, BlockBytes, 1, 0, BlockFrames) == 0);
    clear();
    audio_waiting = audio_woken = collect_done = release_ipc_stalled = false;
    Result wait_result{};
    const auto before = output_calls;
    if (entry != SleepEntry::AudioWait) {
        // Model simultaneous PSC and AudioOut signals, with cmd 8 unable to
        // reply while the PSC worker is still waiting to acknowledge sleep.
        hold_psc_worker = entry == SleepEntry::PscSignalled;
        hold_get_request = entry == SleepEntry::PscReadPending;
        audio_signaled = true;
        force_timeout = true;
        push(PscPmState_ReadySleep);
        if (entry == SleepEntry::PscReadPending) {
            wait_for("get");
            assert(!psc_signaled);
        }
        std::thread collector([&] {
            wait_result = output.Collect();
            std::lock_guard lock(m);
            collect_done = true;
            cv.notify_all();
        });
        {
            std::unique_lock lock(m);
            assert(cv.wait_for(lock, std::chrono::seconds(3), [] { return collect_done || release_ipc_stalled; }));
            hold_psc_worker = false;
            hold_get_request = false;
            cv.notify_all();
        }
        wait_for("ack");
        collector.join();
        assert(ReadDiagnostics().audio_timeouts == 0 && !release_ipc_stalled);
    } else {
        std::thread waiter([&] { wait_result = output.Wait(audio_control); });
        std::unique_lock lock(m);
        assert(cv.wait_for(lock, std::chrono::seconds(3), [] { return audio_waiting; }));
        lock.unlock();
        force_timeout = true;
        push(PscPmState_ReadySleep);
        wait_for("ack");
        waiter.join();
    }
    assert(audio_woken && index("audio_interrupt") < index("ack"));
    assert(wait_result == tune::AudioSleeping);
    assert(ReadDiagnostics().audio_timeouts == 0 && audioAdmission.Idle());
    assert(output.Collect() == tune::AudioSleeping && output_calls == before);
    assert(playback.Paused() == !resume);

    // Audio shut down its queue and restarted its raw counter. Exercise
    // both a normal release notification and a missing notification.
    if (resume)
        released = queued;
    queued.clear();
    played = 0;
    clear(); push(PscPmState_ReadyAwaken); wait_for("ack");
    assert(output.SetVolume(1.f) == tune::AudioSleeping && output_calls == before);
    clear(); push(PscPmState_Awake); wait_for("wake");
    force_timeout = false;
    assert(output.Collect() == 0);
    assert(output.Queued() == 0 && AudioOutput::Diagnostics().rejected == 0 && credited_frames == 0);
    assert(playback.Paused() == !resume);
    if (!playback.Paused()) {
        assert(output.Append(0, BlockBytes, 1, 0, BlockFrames) == 0);
        const auto quiet = output_calls;
        assert(output.Collect() == 0 && output_calls == quiet);
        played += BlockFrames;
        released = queued;
        queued.clear();
        audio_signaled = true;
        assert(output.Wait(audio_control) == 0 && !audio_signaled);
        const auto before_sample = release_samples;
        diagnostics_enabled = true;
        assert(output.Collect() == 0 && output.Queued() == 0);
        diagnostics_enabled = false;
        assert(release_samples == before_sample + 1);
        assert(credited_frames == BlockFrames && AudioOutput::Diagnostics().rejected == 0);
        // A missing event must not permanently stop the active audio loop.
        assert(output.Append(0, BlockBytes, 1, 0, BlockFrames) == 0);
        played += BlockFrames;
        released = queued;
        queued.clear();
        simulate_release_timeout = true;
        assert(output.Wait(audio_control) == 0 && output.Collect() == 0 && output.Queued() == 1);
        assert(output.Wait(audio_control) == 0 && output.Collect() == 0 && output.Queued() == 0);
        simulate_release_timeout = false;
        assert(credited_frames == 2 * BlockFrames && AudioOutput::Diagnostics().rejected == 0);
    } else {
        assert(queued.empty());
    }
    assert(output.Close());
}
}
int main(int argc, char** argv) {
    using namespace tune::sleep;
    LoadConfig(); assert(ResumeEnabled());
    SetWorkerReady(false); assert(!Available() && SetResumeEnabled(false)!=0);
    for (fail_step=1; fail_step<=5; ++fail_step) { clear(); assert(Start()!=0); assert(!Available()); if(fail_step>=3) assert(!psc_open); if(fail_step>=4) { assert(index("finalize")<index("module_close")); assert(index("module_event_close")<index("module_close")); } }
    fail_step=0; clear(); assert(Start()==0); assert(!Available()); SetWorkerReady(true); assert(Available());
    assert(SetResumeEnabled(false)==0); writes=0; write_success=false; SavePendingConfig(); assert(writes==1 && config_value); write_success=true; SavePendingConfig(); assert(writes==2 && !config_value); SavePendingConfig(); assert(writes==2);
    playback.Init();
    assert(playback.Enqueue("/track.wav", tune::EnqueueType::Back));
    if (argc == 2 && std::strcmp(argv[1], "--hardware-psc") == 0) {
        HardwareTransitions(false);
        HardwareTransitions(true);
        HardwareTransitions(false);
        assert(auda_output_calls == 6 && auda_input_calls == 6 && !tune::impl::ReadAudaDiagnostics().errors);
        Stop();
        std::puts("PSC HOS 23.5.0: 0/1/2/3/4/1/0, 4/1/2 quick resleep, real AudioOut and aud:a guards, resume 0/1/0 PASS");
        return 0;
    }
    const auto audio = [] { return AudioIpc(AudioOp::GetPlayed, [] { ++audio_calls; return Result{0}; }); };
    for (unsigned cycle = 0; cycle < 12; ++cycle) {
        const bool resume = cycle % 2;
        const int before = pause_calls;
        assert(SetResumeEnabled(resume) == 0);
        assert(audioAdmission.Enter(AudioOp::Append, audioAdmission.WakeEpoch()));
        clear();
        push(PscPmState_ReadySleep);
        wait_for("get");
        while (!audioAdmission.IsBlocked())
            std::this_thread::yield();
        assert(audio() == tune::AudioSleeping);
        {
            std::lock_guard lock(m);
            assert(std::find(loglines.begin(), loglines.end(), "ack") == loglines.end());
        }
        audioAdmission.Leave(AudioOp::Append);
        wait_for("ack");
        if (!resume)
            assert(index("get") < index("pause") && index("pause") < index("ack"));
        for (auto state : {PscPmState_ReadySleepCritical, PscPmState_ReadyAwakenCritical, PscPmState_ReadyAwaken}) {
            assert(audio() == tune::AudioSleeping);
            clear(); push(state); wait_for("ack");
        }
        assert(audio() == tune::AudioSleeping && audioAdmission.Idle());
        assert(pause_calls == before + 2 * !resume);
        clear(); push(PscPmState_Awake); wait_for("wake");
        assert(index("ack") < index("wake") && audio() == 0);
    }
    assert(audio_calls == 12 && ReadDiagnostics().audio_timeouts == 0);
    for (bool resume : {true, false}) {
        for (auto entry : {SleepEntry::PscSignalled, SleepEntry::PscReadPending, SleepEntry::AudioWait})
            SleepWhileWaitingForAudio(resume, entry);
    }
    std::puts("PSC + AudioOut: cmd 8 deferred before/after PSC event clear, lost release recovered, 0 timeouts, 0 rejected, resume=0/1 PASS");
    assert(release_samples != 0);
    const u64 before_entry = simulated_tick;
    assert(audioAdmission.Enter(AudioOp::Append, audioAdmission.WakeEpoch()));
    simulated_tick += 12'000'000; // IPC was already active before PSC requested the drain.
    force_timeout = true;
    diagnostics_enabled = true;
    clear(); push(PscPmState_ReadySleepCritical); wait_for("ack");
    assert(simulated_tick == before_entry + 92'000'000 && ReadDiagnostics().audio_timeouts == 1
        && ReadDiagnostics().last_timeout_op == unsigned(AudioOp::Append)
        && ReadDiagnostics().last_timeout_state == PscPmState_ReadySleepCritical
        && ReadDiagnostics().last_timeout_us == 92'000
        && audio() == tune::AudioSleeping);
    tune::diag::PscTrace::Entries trace;
    const auto trace_count = ReadPscTrace(trace);
    const auto& timeout_trace = trace[trace_count - 1];
    assert(trace_count && timeout_trace.dt_ms == 12
        && timeout_trace.flags == 0xA5 && timeout_trace.state == PscPmState_ReadySleepCritical
        && timeout_trace.op == unsigned(AudioOp::Append) && timeout_trace.op_age_us == 12'000
        && timeout_trace.drain_us == 80'000 && timeout_trace.timeout_op == unsigned(AudioOp::Append)
        && timeout_trace.timeout_op_age_us == 92'000);
    std::puts("PSC timeout diagnostics: ReadySleepCritical, 92000 us lease, 80000 us drain PASS");
    std::puts("get_released dispatch timing and psc_trace request/timeout ages with diag.flag PASS");
    diagnostics_enabled = false;
    force_timeout = false;
    audioAdmission.Leave(AudioOp::Append);
    clear(); push(PscPmState_Awake); wait_for("wake");
    Stop();
    assert(index("finalize")<index("module_event_close") && index("module_event_close")<index("module_close")
        && index("module_close")<index("exit") && index("exit")<index("join"));
    assert(!Available());
    for (int step : {6,7,8}) {
        fail_step=step; clear(); assert(Start()==0);
        if (step!=8) { push(PscPmState_ReadySleep); wait_for("exit"); }
        Stop();
        auto d=ReadDiagnostics();
        if (step==6 || step==7) {
            assert(d.request==static_cast<Result>(step));
            assert(audio() == tune::AudioSleeping);
        }
        else assert(d.finalize==8);
        assert(!Available());
        // Simulate process reinitialization before the next error case.
        audioAdmission.Unblock();
    }
    std::puts("PSC: 12 sleep/wake cycles, settings toggled before sleep, 80 ms IPC drain/timeout, zero admissions between ACKs, cleanup PASS");
}
