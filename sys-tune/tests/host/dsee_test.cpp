#include "dsee_control.hpp"
#include "dsee_kern.h"
#include "dsx_layout.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
unsigned over_before, over_after, knee_samples;
float before_peak, after_peak;
using namespace tune::dsee;
constexpr DseeInput Mp3{DseeCodec_Mp3, 44100, 0, 2};
constexpr DseeInput Flac{DseeCodec_Flac, 44100, 16, 2};
constexpr DseeInput Wav{DseeCodec_PcmWav, 48000, 16, 2};
constexpr DseeRequest F76{1, DseeMode_F76, DseeHeadroom_None};
constexpr DseeRequest Heq{1, DseeMode_Heq, DseeHeadroom_None};
unsigned f76_calls, heq_calls, q31_rails, raw_overs;
unsigned codec, level;
float raw_peak;

uint32_t word(const uint8_t* p) {
    uint32_t result;
    std::memcpy(&result, p, sizeof(result));
    return result;
}

void control() {
    auto s = Status();
    assert(s.version == 1 && s.supported_modes == 3 && s.requested_enabled == 0 &&
           s.effective_state == 0 && s.effective_mode == UINT32_MAX);
    ObserveMissingIni();
    assert(Set({1, 1, 1, 0}));
    ObserveMissingIni(); // absent from startup is not a competing request
    assert(Requested().enabled && Requested().mode == 1);
    constexpr auto file = "[dsee]\r\nenabled=0\r\nmode=0\r\nheadroom=pre3_knee_post5\r\n";
    ObserveIni(file);
    assert(Requested().enabled == 0 && Requested().headroom == DseeHeadroom_Pre3KneePost5);
    assert(Set({1, 1, 0, 0}));
    ObserveIni(file);
    ObserveIni("[dsee]\nenabled=0\nmode=1\nheadroom=none\nenabled=1\n");
    ObserveIni("[dsee]\nenabled=0\nmode=2\nheadroom=none\n");
    ObserveIni("[dsee]\nenabled=0\nheadroom=pre3_knee\n");
    assert(Requested().enabled == 1 && Requested().mode == 0 && Requested().headroom == DseeHeadroom_Pre3KneePost5);
    assert(!Set({2, 0, 0, 0}) && !Set({1, 2, 0, 0}) && !Set({1, 0, 2, 0}) && !Set({1, 0, 0, 1}));
    assert(Requested().enabled == 1);
    ObserveMissingIni();
    assert(Requested().enabled == 0 && Requested().headroom == DseeHeadroom_Pre3Knee);
    assert(Set({1, 1, 1, 0}));
    ObserveMissingIni();
    assert(Requested().enabled == 1);
    PublishEffective({DseeTransition, 0});
    s = Status();
    assert(s.effective_state == DseeTransition && s.effective_mode == 0 && s.requested_mode == 1);
}

void bypass(DseeInput input, DseeRequest request) {
    std::array<int16_t, 524> pcm;
    for (unsigned i = 0; i < pcm.size(); ++i) {
        pcm[i] = i * 11 - 1234;
    }
    const auto unchanged = pcm;
    const unsigned begin_heq = heq_calls, begin_f76 = f76_calls;
    dsee_stream_reset(input, request);
    dsee_stream_apply(request);
    dsee_stream_process(pcm.data(), pcm.size() / 2);
    const auto effective = dsee_stream_effective();
    assert(!dsee_stream_delayed() && dsee_stream_drain(pcm.data(), 10) == 0);
    assert(pcm == unchanged && effective.state == DseeBypass && effective.mode == DseeMode_None);
    assert(heq_calls == begin_heq && f76_calls == begin_f76);
}

std::vector<int16_t> impulse(DseeInput input, DseeRequest request, bool split, size_t length) {
    const size_t at = length > 1040 ? 1024 : 0;
    std::vector<int16_t> pcm((length + DseeDelayFrames) * 2);
    pcm[at * 2] = 8192;
    dsee_stream_reset(input, request);
    assert(dsee_stream_delayed());
    size_t done = 0;
    for (size_t block : {256u, 1u, 127u, 2016u, 129u, 2016u}) {
        block = std::min(split ? block : length, length - done);
        dsee_stream_process(pcm.data() + 2 * done, block);
        done += block;
        if (done == length) {
            break;
        }
    }
    assert(done == length);
    if (split) {
        assert(dsee_stream_drain(pcm.data() + 2 * done, 39) == 39);
        done += 39;
    }
    assert(dsee_stream_drain(pcm.data() + 2 * done, DseeDelayFrames) == length + DseeDelayFrames - done);
    assert(dsee_stream_drain(pcm.data(), 1) == 0);
    auto p = std::max_element(pcm.begin(), pcm.end());
    assert(static_cast<size_t>(p - pcm.begin()) == (at + DseeDelayFrames) * 2);
    assert(*p > 0 && dsee_stream_effective().state == DseeActive);
    return pcm;
}

void profiles() {
    auto before = f76_calls;
    const auto mp3 = impulse(Mp3, F76, true, 4099);
    assert(f76_calls > before && codec == 2 && level == 9);
    assert(mp3 == impulse(Mp3, F76, false, 4099));
    before = f76_calls;
    const auto flac = impulse(Flac, F76, true, 4099);
    assert(f76_calls > before && codec == 16 && level == 9);
    assert(flac == impulse(Wav, F76, false, 4099));
    assert(flac != impulse(Flac, Heq, true, 4099));
    assert(impulse(Wav, F76, true, 31) == impulse(Wav, F76, false, 31));
    bypass(Wav, DefaultRequest);
    bypass({DseeCodec_Flac, 48000, 24, 2}, F76);
    bypass({DseeCodec_Flac, 96000, 16, 2}, F76);
    bypass({DseeCodec_PcmWav, 48000, 32, 2}, Heq);
    bypass({DseeCodec_PcmWav, 48000, 0, 2}, F76);
    bypass({DseeCodec_Unknown, 48000, 16, 2}, F76);
}

void transitions() {
    std::array<int16_t, 2016 * 2> pcm;
    pcm.fill(9000);
    dsee_stream_reset(Mp3, DefaultRequest);
    dsee_stream_process(pcm.data(), 256);
    auto before = heq_calls;
    dsee_stream_apply(F76);
    dsee_stream_process(pcm.data(), DseeDelayFrames);
    assert(std::all_of(pcm.begin(), pcm.end(), [](int16_t x) { return x == 9000; }));
    assert(heq_calls > before && dsee_stream_effective().state == DseeTransition);
    dsee_stream_process(pcm.data() + 2 * DseeDelayFrames, 2016 - DseeDelayFrames);
    assert(dsee_stream_effective().state == DseeActive);
    dsee_stream_apply(Heq);
    pcm.fill(9000);
    dsee_stream_process(pcm.data(), 128);
    assert(dsee_stream_effective().state == DseeTransition && dsee_stream_effective().mode == DseeMode_F76);
    dsee_stream_process(pcm.data() + 256, 2016 - 128);
    assert(dsee_stream_effective().state == DseeBypass && dsee_stream_delayed());
    const auto f76_off = f76_calls;
    dsee_stream_apply(Heq);
    pcm.fill(9000);
    dsee_stream_process(pcm.data(), 2016);
    assert(dsee_stream_effective().state == DseeActive && dsee_stream_effective().mode == DseeMode_Heq);
    assert(f76_calls == f76_off);
    dsee_stream_apply(DefaultRequest);
    dsee_stream_process(pcm.data(), 2016);
    before = heq_calls;
    dsee_stream_process(pcm.data(), 2016);
    assert(heq_calls == before && dsee_stream_effective().state == DseeBypass);
}

void gain_transition() {
    constexpr size_t count = 1024;
    int16_t block[count * 2];
    const auto process = [&](size_t frames) {
        std::fill_n(block, frames * 2, int16_t{4000});
        dsee_stream_process(block, frames);
    };
    dsee_stream_set_gain_comp(false);
    dsee_stream_reset(Mp3, {1, DseeMode_Heq, DseeHeadroom_Pre3Knee});
    process(count);
    process(count);
    const int dry_gain = block[2 * count - 1];
    assert(dry_gain > 2500 && dry_gain < 3500);
    const auto limit_steps = [&](int previous, size_t frames) {
        for (size_t i = 0; i < frames; ++i) {
            assert(std::abs(previous - block[2 * i + 1]) <= 5);
            previous = block[2 * i + 1];
        }
        return previous;
    };
    dsee_stream_set_gain_comp(true);
    process(283);
    int prior = limit_steps(dry_gain, 283);
    assert(prior > dry_gain && prior < dry_gain * 1.30);
    dsee_stream_set_gain_comp(false);
    process(142);
    prior = limit_steps(prior, 142);
    dsee_stream_set_gain_comp(true);
    process(count);
    const int wet_gain = limit_steps(prior, count);
    assert(wet_gain > dry_gain * 1.30 && wet_gain < dry_gain * 1.50);
    process(127);
    assert(limit_steps(wet_gain, 127) == wet_gain);
    dsee_stream_set_gain_comp(false);
    process(count);
    assert(limit_steps(wet_gain, count) == dry_gain);
    dsee_stream_set_gain_comp(true);
    dsee_stream_reset(Mp3, DefaultRequest);
    process(count);
    assert(std::all_of(std::begin(block), std::end(block), [](int16_t x) { return x == 4000; }));
}

void capture(const char* in, const char* out, unsigned headroom, unsigned mode, bool gain, DseeInput input) {
    auto* file = std::fopen(in, "rb");
    assert(file && headroom < 4);
    auto* output = std::fopen(out, "wb");
    assert(output);
    dsee_stream_set_gain_comp(gain);
    dsee_stream_reset(input, {1, mode, headroom});
    int16_t pcm[2016 * 2];
    size_t samples;
    size_t rails = 0, total = 0;
    int peak = 0;
    while ((samples = std::fread(pcm, sizeof(int16_t), std::size(pcm), file))) {
        assert(samples % 2 == 0);
        dsee_stream_process(pcm, samples / 2);
        for (size_t i = 0; i < samples; ++i) {
            rails += pcm[i] == INT16_MIN || pcm[i] == INT16_MAX;
            peak = std::max(peak, std::abs(int(pcm[i])));
        }
        assert(std::fwrite(pcm, sizeof(int16_t), samples, output) == samples);
        total += samples;
    }
    assert(std::fclose(file) == 0 && std::fclose(output) == 0);
    assert(total && heq_calls && (headroom == DseeHeadroom_None || rails == 0));
    if (headroom >= DseeHeadroom_Pre3Knee) {
        assert(q31_rails == 0);
    }
    std::printf("policy=%s comp=%u samples=%zu peak_s16=%d rails_s16=%zu rails_q31=%u "
                "over_before=%u over_after=%u knee=%u before_peak=%.6f after_peak=%.6f hops=%u\n",
                HeadroomName(headroom), gain, total, peak, rails, q31_rails,
                over_before, over_after, knee_samples, before_peak, after_peak, f76_calls);
}
}

extern "C" {
void dsee_test_meter(float before, float after) {
    before_peak = std::max(before_peak, std::abs(before));
    after_peak = std::max(after_peak, std::abs(after));
    over_before += before < -1.f || before > 32767.f / 32768.f;
    over_after += after < -1.f || after > 32767.f / 32768.f;
    knee_samples += std::abs(before) > .9f;
}

int __real_dsee_open_source(uint8_t*, int, const DseeSource*, DseeCfg*);
int __wrap_dsee_open_source(uint8_t* arena, int size, const DseeSource* input, DseeCfg* cfg) {
    const int rc = __real_dsee_open_source(arena, size, input, cfg);
    if (!rc) {
        codec = input->codec;
        level = word(arena + 64);
        assert(cfg->f76 && !cfg->f80 && cfg->upmode == 1 && cfg->rs_in == 128 && cfg->rs_out == 128);
    }
    return rc;
}

void __real_dsee_f76_frame(uint8_t*, float*, int, int, int);
void __wrap_dsee_f76_frame(uint8_t* arena, float* pcm, int frames, int out, int offset) {
    ++f76_calls;
    assert(frames == 128 && out == 128 && offset == 0);
    assert(word(arena + DSX_OFF_GATE) == 4 && word(arena + DSX_OFF_F76_ENABLE) == 1 &&
           word(arena + DSX_OFF_F80_ENABLE) == 0 && word(arena + DSX_CTX + DSX_OFF_PATH_MODE) == DSX_PATH_FULL);
    __real_dsee_f76_frame(arena, pcm, frames, out, offset);
    for (int i = 0; i < 2 * out; ++i) {
        raw_peak = std::max(raw_peak, std::abs(pcm[i]));
        raw_overs += pcm[i] < -1.f || pcm[i] > 32767.f / 32768.f;
    }
}

void __real_dsee_heq(float*, float*, float*, float*, int*, int*, const int*, double, const int32_t*, int32_t*, int);
void __wrap_dsee_heq(float* l, float* r, float* hl, float* hr, int* lag, int* pos, const int* delay, double gain,
                     const int32_t* in, int32_t* out, int frames) {
    ++heq_calls;
    __real_dsee_heq(l, r, hl, hr, lag, pos, delay, gain, in, out, frames);
    for (int i = 0; i < 2 * frames; ++i) {
        q31_rails += out[i] == INT32_MIN || out[i] == INT32_MAX;
    }
}
}

int main(int argc, char** argv) {
    if (argc == 4) {
        capture(argv[1], argv[2], std::strtoul(argv[3], nullptr, 10), DseeMode_F76, false, Mp3);
        return 0;
    }
    if (argc == 6) {
        capture(argv[1], argv[2], DseeHeadroom_Pre3Knee, std::strtoul(argv[3], nullptr, 10), argv[4][0] == '1',
                {argv[5][0] == 'm' ? DseeCodec_Mp3 : DseeCodec_PcmWav, 48000, 16, 2});
        return 0;
    }
    control();
    profiles();
    transitions();
    gain_transition();
    std::puts("DSEE: INI precedence, MP3 auto, true PCM level 9/F76, Hi-Res bypass, hops, seek reset, EOF, A/B PASS");
}
