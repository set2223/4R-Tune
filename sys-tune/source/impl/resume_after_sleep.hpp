#pragma once

#include "diag_samples.hpp"
#include <switch.h>

namespace tune::sleep {

// Custom registration ID. The target firmware must accept this allocation.
inline constexpr u32 ModuleId = 691;
inline constexpr size_t ThreadBackingBytes = 0x2000;

struct Diagnostics {
    Result start, request, finalize;
    u32 acknowledged, pauses, save_errors, audio_timeouts, last_timeout_op;
    u32 last_timeout_state, last_timeout_us;
};

Result Start();
void Stop();
bool Available();
bool ResumeEnabled();
Result SetResumeEnabled(bool enabled);
void LoadConfig();
void SetWorkerReady(bool ready);
void SavePendingConfig();
bool PscRequestPending();
Diagnostics ReadDiagnostics();
size_t ReadPscTrace(diag::PscTrace::Entries& out);

}
