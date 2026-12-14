#include "diagnostics.hpp"
#include "../dsee/dsee_control.hpp"
#include "../tune_result.hpp"
#include "audio_output.hpp"
#include "hotkeys.hpp"
#include "playcount_worker.hpp"
#include "resume_after_sleep.hpp"
#include "volume_poll.hpp"

#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <malloc.h>

namespace tune::diag {
namespace {

constexpr char FlagPath[FS_MAX_PATH] = "/config/sys-tune/diag.flag";
constexpr char LogPath[FS_MAX_PATH] = "/config/sys-tune/sys-tune-diag.log";
constexpr s64 MaxLogBytes = 256 * 1024;
constexpr int LoggerPriority = 0x38;
constexpr u64 DrainPeriodNs = 250'000'000;
constexpr u64 ExitBudgetNs = 350'000'000;
constexpr std::array metric_names{"decode", "dsp", "transition", "open", "seek", "flush", "append", "wait", "get_released"};
static_assert(metric_names.size() == static_cast<size_t>(Metric::Count));

struct Window {
    Histogram metrics[metric_names.size()];
    uint64_t queue_empty{};
    size_t heap_peak{};
};

SampleQueue samples;
Window windows[2];
uint32_t reported_lost[2]{};
Event wake;
std::atomic<bool> active{}, enabled{}, stopping{};
std::atomic<u32> reasons{};
size_t stack_used, sdk_stack, stack_backing;
int priorities[5]; // IPC, audio, GPIO, PMDMNT, logger.

struct Text {
    char bytes[4096];
    size_t size{};

    void Print(const char* format, ...) __attribute__((format(printf, 2, 3))) {
        va_list args;
        va_start(args, format);
        const int wrote = std::vsnprintf(bytes + size, sizeof(bytes) - size, format, args);
        va_end(args);
        if (wrote > 0) {
            size = std::min(size + static_cast<size_t>(wrote), sizeof(bytes) - 1);
        }
    }
};

Result OpenLoggerFilesystem(FsFileSystem* out) {
    // Use a separate non-domain fsp-srv session. libnx 4.12 serializes child
    // objects of its global session through the one-slot FS session manager.
    // The log writer must not hold that slot while a write is pending.
    Service fs;
    R_TRY(smGetService(&fs, "fsp-srv"));
    const u64 pid = 0;
    Result rc = serviceDispatchIn(&fs, 1, pid, .in_send_pid = true);
    if (R_SUCCEEDED(rc)) {
        rc = serviceDispatch(&fs, 18, .out_num_objects = 1, .out_objects = &out->s);
    }
    serviceClose(&fs);
    return rc;
}

bool RefreshFlag(FsFileSystem* fs, bool& open) {
    if (!open) {
        open = R_SUCCEEDED(OpenLoggerFilesystem(fs));
    }
    FsDirEntryType type;
    return open && R_SUCCEEDED(fsFsGetEntryType(fs, FlagPath, &type)) && type == FsDirEntryType_File;
}

bool WriteLog(FsFileSystem* fs, const Text& text) {
    FsFile file;
    constexpr u32 mode = FsOpenMode_Write | FsOpenMode_Append;
    Result rc = fsFsOpenFile(fs, LogPath, mode, &file);
    if (R_VALUE(rc) == MAKERESULT(2, 1)) {
        fsFsCreateFile(fs, LogPath, 0, 0);
        rc = fsFsOpenFile(fs, LogPath, mode, &file);
    }
    if (R_FAILED(rc)) {
        return false;
    }
    s64 position;
    rc = fsFileGetSize(&file, &position);
    if (R_SUCCEEDED(rc)) {
        if (position > MaxLogBytes - static_cast<s64>(text.size)) {
            rc = fsFileSetSize(&file, 0);
            position = 0;
        }
        if (R_SUCCEEDED(rc)) {
            rc = fsFileWrite(&file, position, text.bytes, text.size, FsWriteOption_Flush);
        }
    }
    fsFileClose(&file);
    return R_SUCCEEDED(rc);
}

void CollectSamples() {
    Sample entry{};
    for (size_t i = 0; i < SampleQueue::Capacity && samples.Pop(entry); ++i) {
        auto& window = windows[entry.flag];
        if (entry.metric == Metric::Empty) {
            ++window.queue_empty;
        } else {
            window.metrics[static_cast<size_t>(entry.metric)].Add(entry.ticks);
        }
    }
}

bool FlushSummary(FsFileSystem* fs, u32 why, u64 freq, const struct mallinfo& heap, bool final) {
    const auto request = dsee::Requested();
    const auto status = dsee::Status();
    Text text{};
    text.Print("4 tick=%" PRIu64 " reason=0x%x hz=%" PRIu64
               " dsee_requested=%u/%u dsee_effective=%u/%u headroom=%s gain_comp=%u module_version=2.4.5-4R\n",
               armGetSystemTick(), why, freq, status.requested_enabled, status.requested_mode,
               status.effective_state, status.effective_mode, dsee::HeadroomName(request.headroom),
               dsee::GainComp().enabled);
    text.Print("priorities ipc=%d audio=%d gpio=%d pmdmnt=%d logger=%d heap_used=%zu heap_free=%zu heap_arena=%zu\n",
               priorities[0], priorities[1], priorities[2], priorities[3], priorities[4],
               heap.uordblks, heap.fordblks, heap.arena);
    const auto a = impl::AudioOutput::Diagnostics();
    const auto c = counts::Diagnostics();
    text.Print("audout submitted=%" PRIu64 " played=%" PRIu64 " credited=%" PRIu64 " raw=%" PRIu64
               " flush_before=%" PRIu64 " flush_after=%" PRIu64 " rejected=%u errors=%u\n",
               a.submitted, a.played, a.credited, a.last_raw, a.flush_before, a.flush_after,
               a.rejected, a.errors);
    text.Print("playcounts written=%u sd_errors=%u stale_epoch=%u overflow=%u\n",
               c.written, c.sd_errors, c.old_epoch, c.overflow);
    const auto power = sleep::ReadDiagnostics();
    text.Print("psc module_id=0x%08X start=0x%X request=0x%X finalize=0x%X ack=%u pauses=%u resume=%u save_errors=%u"
               " audio_gate_timeouts=%u last_timeout_op=%u last_timeout_state=%u last_timeout_us=%u\n",
               sleep::ModuleId, power.start, power.request, power.finalize, power.acknowledged,
               power.pauses, unsigned(sleep::ResumeEnabled()), power.save_errors, power.audio_timeouts,
               power.last_timeout_op, power.last_timeout_state, power.last_timeout_us);
    PscTrace::Entries trace;
    const auto trace_count = sleep::ReadPscTrace(trace);
    for (size_t i = 0; i < trace_count; ++i) {
        const auto& entry = trace[i];
        text.Print("psc_trace dt_ms=%u state=%u flags=0x%08X drain_us=%u op=%u op_age_us=%u"
                   " timeout_op=%u timeout_op_age_us=%u\n",
                   entry.dt_ms, entry.state, entry.flags, entry.drain_us, entry.op, entry.op_age_us,
                   entry.timeout_op, entry.timeout_op_age_us);
    }
    const auto keys = hotkeys::ReadDiagnostics();
    text.Print("hotkeys hid_attempted=%u hid_init=0x%X hid_active=%u pads=%u mask=0x%02X triggers=%u save_errors=%u\n",
               unsigned(keys.attempted), keys.init, unsigned(keys.active), keys.pads, unsigned(hotkeys::GetMask()),
               keys.triggers, keys.save_errors);
    const auto volume = impl::ReadAudaDiagnostics();
    text.Print("auda auda_calls=%" PRIu64 " auda_skipped=%" PRIu64 " auda_errors=%" PRIu64 "\n",
               volume.calls, volume.skipped, volume.errors);
    if (final) {
        text.Print("stack_watermark used=%zu remaining=%zu budget=%zu sdk_stack=%zu backing=%zu point=after_join\n",
                   stack_used, AudioStackBytes - stack_used, AudioStackBytes, sdk_stack, stack_backing);
    }
    const auto micros = [freq](u32 ticks) -> u64 { return u64{ticks} * 1'000'000 / freq; };
    uint32_t lost[2];
    for (unsigned flag = 0; flag < 2; ++flag) {
        const Window& window = windows[flag];
        lost[flag] = samples.Lost(flag);
        text.Print("diag_flag=%u sampled_heap_peak=%zu released_queue_empty_proxy=%" PRIu64 " lost=%u\n",
                   flag, window.heap_peak, window.queue_empty, lost[flag] - reported_lost[flag]);
        for (size_t i = 0; i < metric_names.size(); ++i) {
            const auto& m = window.metrics[i];
            text.Print("%s n=%" PRIu64 " p50_us=%" PRIu64 " p95_us=%" PRIu64
                       " p99_us=%" PRIu64 " max_us=%" PRIu64 "\n",
                       metric_names[i], m.count, micros(m.Percentile(50)), micros(m.Percentile(95)),
                       micros(m.Percentile(99)), micros(m.max));
        }
    }
    text.Print("\n");
    if (!WriteLog(fs, text)) {
        return false;
    }
    for (size_t i = 0; i < 2; ++i) {
        windows[i] = {};
        reported_lost[i] = lost[i];
    }
    return true;
}

void LoggerThread(void*) {
    FsFileSystem fs;
    bool open = false;
    const u64 freq = armGetSystemTickFreq();
    u64 next_flag = 0;
    u64 next_write = 0;
    fsSetPriority(FsPriority_Background);

    while (!stopping.load()) {
        CollectSamples();
        const u64 now = armGetSystemTick();
        if (now >= next_flag) {
            const bool flag = RefreshFlag(&fs, open);
            if (!enabled.exchange(flag) && flag) {
                reasons.fetch_or(FlagEnabled);
            }
            next_flag = now + freq;
        }
        sleep::SavePendingConfig();
        hotkeys::SavePendingConfig();
        counts::ProcessEvents(open ? &fs : nullptr);

        const auto heap = mallinfo();
        auto& window = windows[enabled.load()];
        window.heap_peak = std::max(window.heap_peak, heap.uordblks);
        if (enabled.load() && reasons.load() && now >= next_write) {
            const u32 why = reasons.exchange(0);
            if (RefreshFlag(&fs, open) && !FlushSummary(&fs, why, freq, heap, false)) {
                reasons.fetch_or(why);
            }
            next_write = now + 2 * freq;
        }
        eventWait(&wake, DrainPeriodNs);
    }

    CollectSamples();
    sleep::SavePendingConfig();
    hotkeys::SavePendingConfig();
    counts::ProcessEvents(open ? &fs : nullptr);
    if (RefreshFlag(&fs, open)) {
        FlushSummary(&fs, reasons.exchange(0) | Quit, freq, mallinfo(), true);
    }
    if (open) {
        fsFsClose(&fs);
    }
}

}

Result Start(Thread* thread, void* stack, size_t stack_size, const Thread& audio,
             const Thread& gpio, const Thread& pmdmnt) {
    R_TRY(eventCreate(&wake, true));
    Result rc = threadCreate(thread, LoggerThread, nullptr, stack, stack_size, LoggerPriority, -2);
    if (R_SUCCEEDED(rc)) {
        const Handle handles[]{threadGetCurHandle(), audio.handle, gpio.handle, pmdmnt.handle, thread->handle};
        for (size_t i = 0; i < std::size(handles); ++i) {
            s32 priority;
            priorities[i] = R_SUCCEEDED(svcGetThreadPriority(&priority, handles[i])) ? priority : -1;
        }
        rc = threadStart(thread);
        if (R_SUCCEEDED(rc)) {
            active.store(true);
            counts::SetWorkerReady(true);
            sleep::SetWorkerReady(true);
            hotkeys::SetWorkerReady(true);
            return 0;
        }
        threadClose(thread);
    }
    eventClose(&wake);
    return rc;
}

bool Finish(Thread* thread, const Thread& audio, size_t audio_backing) {
    stack_used = ReadStackWatermark(audio.stack_mirror);
    sdk_stack = audio.stack_sz;
    stack_backing = audio_backing;
    stopping.store(true);
    eventFire(&wake);
    if (R_FAILED(waitSingleHandle(thread->handle, ExitBudgetNs))) {
        return false;
    }
    active.store(false);
    counts::SetWorkerReady(false);
    sleep::SetWorkerReady(false);
    hotkeys::SetWorkerReady(false);
    eventClose(&wake);
    return R_SUCCEEDED(threadClose(thread));
}

void Request(FlushReason reason) {
    if (active.load(std::memory_order_relaxed) &&
        !(reasons.fetch_or(reason, std::memory_order_relaxed) & reason)) {
        eventFire(&wake);
    }
}

bool Enabled() {
    return enabled.load(std::memory_order_relaxed);
}

void Timing(Metric metric, u64 start, u64 finish) {
    if (active.load(std::memory_order_relaxed)) {
        const bool flag = Enabled();
        if (metric == Metric::GetReleased && !flag)
            return;
        const u64 elapsed = finish - start;
        samples.Push({static_cast<u32>(std::min<u64>(elapsed, UINT32_MAX)), metric, flag});
    }
}

void QueueEmpty() {
    if (active.load(std::memory_order_relaxed)) {
        samples.Push({0, Metric::Empty, enabled.load(std::memory_order_relaxed)});
    }
}

}
