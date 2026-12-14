#include "audio_admission.hpp"
#include "diagnostics.hpp"
#include "resume_after_sleep.hpp"

// The standalone AudioOut tests run without a PSC worker or hardware timer.
u64 armGetSystemTick() { return 0; }
bool tune::sleep::PscRequestPending() { return audioAdmission.IsBlocked(); }
bool tune::diag::Enabled() { return false; }
void tune::diag::Timing(Metric, u64, u64) { __builtin_trap(); }
