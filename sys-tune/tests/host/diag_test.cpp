#include "diag_samples.hpp"

#include <cassert>
#include <cstdio>

using namespace tune::diag;

static void queue() {
    SampleQueue s;
    for (unsigned i = 0; i < SampleQueue::Capacity; ++i) {
        s.Push({i, Metric::Decode, bool(i & 1)});
    }
    s.Push({0, Metric::Empty, false});
    s.Push({0, Metric::Empty, true});
    assert(s.Lost(false) == 1 && s.Lost(true) == 1);
    Sample actual{};
    for (unsigned i = 0; i < SampleQueue::Capacity; ++i) {
        assert(s.Pop(actual) && actual.ticks == i && actual.metric == Metric::Decode && actual.flag == bool(i & 1));
    }
    assert(!s.Pop(actual));
    s.Push({1, Metric::Dsp, false});
    assert(s.Pop(actual) && actual.ticks == 1 && actual.metric == Metric::Dsp);
}

static void histogram() {
    Histogram h;
    assert(h.count == 0 && h.max == 0 && h.Percentile(99) == 0);
    for (unsigned i = 1; i <= 100; ++i) {
        h.Add(i);
    }
    assert(h.count == 100 && h.max == 100);
    assert(h.Percentile(50) == 55 && h.Percentile(95) == 95 && h.Percentile(99) == 100);
    Histogram extremes;
    extremes.Add(0);
    extremes.Add(UINT32_MAX);
    assert(extremes.Percentile(50) == 0 && extremes.Percentile(99) == UINT32_MAX);
}

static void psc_trace() {
    PscTrace trace;
    PscTrace::Entries entries;
    assert(trace.Read(entries) == 0);
    for (uint32_t i = 0; i < 13; ++i)
        trace.Push({i, i % 6, i | 0xA0, i * 1000, 2, i * 250, 2, i * 1250});
    assert(trace.Read(entries) == entries.size());
    for (uint32_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        const auto n = i + 5;
        assert(entry.dt_ms == n && entry.state == n % 6 && entry.flags == (n | 0xA0));
        assert(entry.drain_us == n * 1000 && entry.op == 2 && entry.op_age_us == n * 250);
        assert(entry.timeout_op == 2 && entry.timeout_op_age_us == n * 1250);
    }
}

static void watermark() {
    std::array<unsigned char, AudioStackBytes + 2> mapped{};
    auto* base = mapped.data() + 1;
    InitializeStackWatermark(base);
    assert(mapped.front() == 0 && mapped.back() == 0 && ReadStackWatermark(base) == 0);
    base[AudioStackBytes - 2831] = 42;
    base[AudioStackBytes - 1] = 0;
    assert(ReadStackWatermark(base) == 2831);
    base[0] = 1;
    assert(ReadStackWatermark(base) == AudioStackBytes);
}

int main() {
    queue();
    histogram();
    psc_trace();
    watermark();
    std::puts("diagnostics: bounded sample queue, psc_trace last eight, percentiles, 24 KiB stack watermark PASS");
}
