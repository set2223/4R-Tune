#include "resume_after_sleep.hpp"
#include "audio_admission.hpp"
#include "diagnostics.hpp"
#include "hotkeys.hpp"

#include "config/config.hpp"
#include "music_player.hpp"
#include "../tune_result.hpp"

#include <algorithm>
#include <atomic>

extern "C" Result tuneGetSleepPmModule(PscPmModule* module, u32 id);

namespace tune::sleep {
namespace {

alignas(0x1000) u8 thread_backing[ThreadBackingBytes];
Thread thread;
Event stop_event;
PscPmModule module;
bool started = false;

static_assert(std::atomic<bool>::is_always_lock_free);
std::atomic<bool> registered{}, worker_ready{}, resume_enabled{true};
bool saved_enabled = true; // Set at boot, then owned by the SD worker.
std::atomic<Result> start_result{}, request_result{}, finalize_result{};
std::atomic<u32> acknowledged{}, pauses{}, save_errors{}, audio_timeouts{};
std::atomic<u64> last_timeout{}; // elapsed microseconds [63:32], state [31:8], operation [7:0]
std::atomic<Handle> request_event{INVALID_HANDLE};
std::atomic<bool> handling_request{};
diag::PscTrace psc_trace;

void DrainAudio(PscPmState state, diag::PscTraceEntry* trace) {
    // AudioOut uses synchronous IPC. Never hold the PSC transition waiting
    // for a stalled server. A timed-out lease remains the only in-flight work.
    constexpr u64 QuiesceNs = 80'000'000;
    const u64 start = armGetSystemTick();
    while (!audioAdmission.Idle()) {
        const u64 elapsed = armTicksToNs(armGetSystemTick() - start);
        if (elapsed >= QuiesceNs)
            break;
        svcSleepThread(std::min<u64>(500'000, QuiesceNs - elapsed));
    }
    const auto active = audioAdmission.ActiveOperation();
    const u64 finish = armGetSystemTick();
    if (trace)
        trace->drain_us = std::min<u64>(armTicksToNs(finish - start) / 1000, UINT32_MAX);
    if (active != AudioOp::None) {
        const u32 age = audioAdmission.OperationAgeUs(active, finish);
        last_timeout.store(u64(age) << 32 | u64(state) << 8 | unsigned(active));
        ++audio_timeouts;
        if (trace) {
            trace->timeout_op = unsigned(active);
            trace->timeout_op_age_us = age;
        }
    }
}

void CloseModule() {
    registered.store(false);
    request_event.store(INVALID_HANDLE);
    finalize_result.store(pscPmModuleFinalize(&module));
    eventClose(&module.event);
    pscPmModuleClose(&module);
    pscmExit();
}

void Run(void*) {
    // Keep the kernel signal visible until handling_request is published.
    Event request = module.event;
    request.autoclear = false;
    const Waiter waiters[]{waiterForEvent(&request), waiterForEvent(&stop_event)};
    u64 previous_request = 0;
    bool have_previous = false;
    while (true) {
        s32 index;
        Result rc = waitObjects(&index, waiters, 2, UINT64_MAX);
        if (R_FAILED(rc)) {
            audioAdmission.Block();
            request_result.store(rc);
            break;
        }
        if (index == 1)
            break;

        handling_request.store(true);
        PscPmState state{};
        u32 flags;
        rc = eventWait(&module.event, 0);
        if (R_SUCCEEDED(rc))
            rc = pscPmModuleGetRequest(&module, &state, &flags);
        if (R_SUCCEEDED(rc)) {
            const u64 arrival = armGetSystemTick();
            // ReadyAwaken can also precede ReadySleep. Keep audio closed
            // from the first transition until FullAwake is acknowledged.
            const bool transitioning = state != PscPmState_Awake;
            const bool closed_gate = transitioning && audioAdmission.Block();
            const bool tracing = diag::Enabled();
            diag::PscTraceEntry trace{};
            if (tracing) {
                if (have_previous)
                    trace.dt_ms = std::min<u64>(armTicksToNs(arrival - previous_request) / 1'000'000, UINT32_MAX);
                const auto op = audioAdmission.ActiveOperation();
                trace.state = state;
                trace.flags = flags;
                trace.op = unsigned(op);
                trace.op_age_us = audioAdmission.OperationAgeUs(op, arrival);
            }
            previous_request = arrival;
            have_previous = true;
            if (transitioning) {
                if (closed_gate) {
                    hotkeys::SuppressInput();
                    impl::InterruptAudioWaitForSleep();
                }
                DrainAudio(state, tracing ? &trace : nullptr);
                const bool preparing_sleep = state == PscPmState_ReadySleep ||
                    state == PscPmState_ReadySleepCritical || state == PscPmState_ReadyShutdown;
                if (preparing_sleep && !ResumeEnabled() && impl::PauseForSleep())
                    ++pauses;
            }
            if (tracing)
                psc_trace.Push(trace);
            // libnx dispatches AcknowledgeEx(state) on HOS 5.1.0 and later.
            rc = pscPmModuleAcknowledge(&module, state);
        }
        if (R_FAILED(rc))
            audioAdmission.Block();
        handling_request.store(false);
        if (R_FAILED(rc)) {
            request_result.store(rc);
            break;
        }
        ++acknowledged;
        if (state == PscPmState_Awake && audioAdmission.IsBlocked()) {
            audioAdmission.Unblock();
            impl::WakeAfterSleep();
        }
    }
    CloseModule();
}

Result StartModule() {
    R_TRY(eventCreate(&stop_event, false));
    Result rc = pscmInitialize();
    if (R_SUCCEEDED(rc)) {
        rc = tuneGetSleepPmModule(&module, ModuleId);
        if (R_SUCCEEDED(rc)) {
            rc = threadCreate(&thread, Run, nullptr, thread_backing, sizeof(thread_backing), 0x1F, -2);
            if (R_SUCCEEDED(rc)) {
                request_event.store(module.event.revent);
                registered.store(true);
                rc = threadStart(&thread);
                if (R_SUCCEEDED(rc)) {
                    started = true;
                    return 0;
                }
                threadClose(&thread);
            }
            CloseModule();
        } else {
            pscmExit();
        }
    }
    eventClose(&stop_event);
    return rc;
}

}

Result Start() {
    const Result rc = StartModule();
    start_result.store(rc);
    return rc;
}

void Stop() {
    if (started) {
        eventFire(&stop_event);
        R_ABORT_UNLESS(threadWaitForExit(&thread));
        R_ABORT_UNLESS(threadClose(&thread));
        eventClose(&stop_event);
        started = false;
    }
}

bool Available() {
    return registered.load() && worker_ready.load();
}

bool ResumeEnabled() {
    return resume_enabled.load();
}

Result SetResumeEnabled(bool enabled) {
    R_UNLESS(Available(), Generic);
    resume_enabled.store(enabled);
    return 0;
}

void LoadConfig() {
    saved_enabled = config::get_resume_after_sleep();
    resume_enabled.store(saved_enabled);
}

void SetWorkerReady(bool ready) {
    worker_ready.store(ready);
}

void SavePendingConfig() {
    const bool enabled = ResumeEnabled();
    if (saved_enabled != enabled) {
        if (config::set_resume_after_sleep(enabled))
            saved_enabled = enabled;
        else
            ++save_errors;
    }
}

bool PscRequestPending() {
    const Handle handle = request_event.load();
    s32 index;
    // Probe the remote event without consuming its signal. Check the handler
    // flag afterwards to cover the interval between reset and gate closure.
    if (handle != INVALID_HANDLE && R_SUCCEEDED(svcWaitSynchronization(&index, &handle, 1, 0)))
        return true;
    return handling_request.load() || audioAdmission.IsBlocked();
}

Diagnostics ReadDiagnostics() {
    const u32 timeouts = audio_timeouts.load();
    const u64 timeout = last_timeout.load();
    return {start_result.load(), request_result.load(), finalize_result.load(),
        acknowledged.load(), pauses.load(), save_errors.load(), timeouts,
        u32(timeout & 0xFF), u32(timeout >> 8 & 0xFF'FFFF), u32(timeout >> 32)};
}

size_t ReadPscTrace(diag::PscTrace::Entries& out) {
    return psc_trace.Read(out);
}

}
