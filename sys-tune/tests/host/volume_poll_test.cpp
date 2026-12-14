#include "volume_poll.hpp"
#include <cassert>
#include <cstdio>

namespace {
void CheckVolumeCounters() {
    using namespace tune::impl;
    VolumePoll poll;
    u64 calls = 0;
    bool fail_input = false;
    auto apply = [&](u64, float) -> Result {
        CountAudaIpc([&] { ++calls; return Result{0}; });
        return CountAudaIpc([&] { ++calls; return Result{fail_input ? 1u : 0u}; });
    };
    poll.Update(10, .5f, 0, 0, 1000, apply);
    for (u64 now = 10; now < 1000; now += 10)
        poll.Update(10, .5f, 0, now, 1000, apply);
    auto d = ReadAudaDiagnostics();
    assert(d.calls == 2 && d.skipped == 99 && d.errors == 0 && calls == 2);

    poll.Update(10, .6f, 0, 999, 1000, apply);
    assert(ReadAudaDiagnostics().calls == 4);
    poll.Update(11, .6f, 0, 1010, 1000, apply);
    assert(ReadAudaDiagnostics().calls == 6);
    poll.Update(11, .6f, 1, 1020, 1000, apply);
    assert(ReadAudaDiagnostics().calls == 8);

    fail_input = true;
    poll.Update(11, .6f, 1, 2020, 1000, apply); // existing periodic refresh
    d = ReadAudaDiagnostics();
    assert(d.calls == 10 && d.errors == 1 && d.skipped == 99 && calls == 10);
    poll.Update(11, .6f, 1, 2030, 1000, apply); // retry backoff
    poll.Update(0, .6f, 1, 2040, 1000, apply); // HOME, no game PID
    d = ReadAudaDiagnostics();
    assert(d.calls == 10 && d.errors == 1 && d.skipped == 100);
    poll.Update(11, .6f, 1, 2050, 1000, [](u64, float) { return tune::AudioSleeping; });
    d = ReadAudaDiagnostics();
    assert(d.calls == 10 && d.errors == 1 && d.skipped == 100);
    fail_input = false;
    poll.Update(11, .6f, 1, 2060, 1000, apply);
    assert(ReadAudaDiagnostics().calls == 12 && calls == 12);
}
}

int main() {
    tune::impl::VolumePoll poll;
    assert(poll.Due(1, 0.5f, 0, 0));
    poll.Attempted(1, 0.5f, 0, 0, 1000, true);
    assert(poll.applied_pid == 1 && poll.applied_volume == 0.5f);
    assert(!poll.Due(1, 0.5f, 0, 999));
    assert(poll.Due(1, 0.5f, 0, 1000));
    assert(poll.Due(2, 0.5f, 0, 10));
    assert(poll.Due(1, 0.6f, 0, 10));
    assert(poll.Due(1, 0.5f, 1, 10));
    assert(!poll.Due(0, 0.5f, 1, 1000));
    poll.Attempted(2, 0.6f, 1, 10, 1000, false);
    assert(poll.applied_pid == 1 && poll.applied_volume == 0.5f);
    assert(!poll.Due(2, 0.6f, 1, 1009));
    assert(poll.Due(2, 0.6f, 1, 1010));
    poll.ClearPid();
    assert(poll.Due(2, 0.6f, 1, 11));
    CheckVolumeCounters();
    std::puts("aud:a: actual calls, skips, errors, PID/level/Awake changes immediate, retry at 1000 ms PASS");
}
