/* Streaming adapter for the 1x HEQ/DSX kernel. */
#include "dsee_stream.h"
#include "dsee_kern.h"
#include "dsx.h"
#include "dsx_layout.h"

#include <math.h>
#include <string.h>

enum {
    Rate = 48000,
    Channels = 2,
    Hop = DseeHopFrames,
    DryDelay = DseeDelayFrames,
    HeqPad = 35 - 6,
    ArenaBytes = 144768,
    Ring = 3178,
    History = 42,
    Fade = 480,
    Warmup = 4 * Hop,
};

#ifndef DSEE_MAKEUP_GAIN
#define DSEE_MAKEUP_GAIN 1.3645831365889245 // +2.7 dB, measured against dry bypass.
#endif
#ifdef DSEE_TEST_METER
void dsee_test_meter(float before_knee, float after_knee);
#endif

// Owned by the audio thread. Apply only to the production pre3_knee profile.
static bool compensate;

typedef struct {
    float ring[Channels][Ring], history[Channels][History];
    int delay[7], lag, pos;
    float gain;
} Heq;

typedef struct {
    DseeInput input;
    DseeRequest requested, applied;
    unsigned phase, dry_pos, pad_pos, warmup, wet_mix, delay_mix, dry_fill, tail;
    unsigned gain_mix;
    bool delayed, running, produced_hop, init_failed;
} StreamPosition;

static struct {
    _Alignas(16) uint8_t arena[ArenaBytes];
    Heq heq;
    int32_t q31[Hop * Channels];
    float frame[Hop * Channels];
    int16_t wet[Hop][Channels], dry[DryDelay][Channels], heq_pad[HeqPad][Channels];
    StreamPosition position;
} stream;

void dsee_heq(float* ring_l, float* ring_r, float* hist_l, float* hist_r,
              int* lag, int* pos, const int* delay, double gain,
              const int32_t* in, int32_t* out, int frames);

bool dsee_stream_supported(DseeInput input) {
    if (!input.sample_rate || input.sample_rate > Rate || input.bits >= 24 || !input.channels) {
        return false;
    }
    if (input.codec == DseeCodec_Mp3) {
        return true;
    }
    return input.bits == 16 && (input.codec == DseeCodec_Flac || input.codec == DseeCodec_PcmWav);
}

static uint32_t read_word(unsigned offset) {
    uint32_t word;
    memcpy(&word, stream.arena + offset, sizeof(word));
    return word;
}

static bool start_filters(DseeRequest request) {
    StreamPosition* s = &stream.position;
    Heq* heq = &stream.heq;
    memset(heq, 0, sizeof(*heq));
    memset(stream.wet, 0, sizeof(stream.wet));
    memset(stream.heq_pad, 0, sizeof(stream.heq_pad));
    s->phase = s->pad_pos = 0;
    s->produced_hop = false;
    if (dsee_heq_delays(Rate, heq->delay) || dsee_heq_gain(16, &heq->gain)) {
        return false;
    }

    if (request.mode == DseeMode_F76) {
        const bool mp3 = s->input.codec == DseeCodec_Mp3;
        const DseeSource source = {
            .mode = 1, .channels = Channels, .codec = mp3 ? 2 : 16,
            .input_fs = Rate, .output_fs = Rate, .input_bits = 16, .output_bits = 16,
            .abr = mp3 ? 128 : 0, .gain = 1, .offset = 3,
        };
        DseeCfg cfg;
        // Only this audio thread reads/writes the two upstream overrides.
        // MP3 uses the bench's auto CBR profile. PCM stays codec 16 and
        // forces level 9, which has the same impulse-peak offset of 35.
        dsee_set_f80_override(1);
        dsee_set_level_override(mp3 ? 0 : 9);
        if (dsee_mem_size() != ArenaBytes ||
            dsee_open_source(stream.arena, sizeof(stream.arena), &source, &cfg) ||
            cfg.src != Rate || cfg.dst != Rate || cfg.rs_in != Hop ||
            cfg.rs_out != Hop || cfg.upmode != 1 || !cfg.f76 || cfg.f80 ||
            read_word(DSX_OFF_NSLOTS) != Channels || read_word(DSX_OFF_GATE) != 4 ||
            read_word(DSX_CTX + DSX_OFF_PATH_MODE) != DSX_PATH_FULL) {
            return false;
        }
    }
    s->applied = request;
    s->running = true;
    return true;
}

static bool allowed(DseeRequest request) {
    return request.enabled && request.mode <= DseeMode_F76 &&
           request.headroom <= DseeHeadroom_Pre3KneePost5 &&
           dsee_stream_supported(stream.position.input);
}

static bool same_profile(DseeRequest a, DseeRequest b) {
    return a.mode == b.mode && a.headroom == b.headroom;
}

static void start_delay(void) {
    memset(stream.dry, 0, sizeof(stream.dry));
    stream.position.delayed = true;
}

void dsee_stream_set_gain_comp(bool enabled) {
    compensate = enabled;
}

void dsee_stream_reset(DseeInput input, DseeRequest request) {
    StreamPosition* s = &stream.position;
    *s = (StreamPosition){.input = input, .requested = request, .gain_mix = compensate ? Fade : 0};
    if (allowed(request)) {
        if (start_filters(request)) {
            start_delay();
            s->delay_mix = s->wet_mix = Fade;
        } else {
            s->init_failed = true;
        }
    }
}

void dsee_stream_apply(DseeRequest request) {
    StreamPosition* s = &stream.position;
    if (request.enabled != s->requested.enabled || !same_profile(request, s->requested)) {
        s->init_failed = false;
    }
    s->requested = request;
    if (s->running || s->init_failed || !allowed(request)) {
        return;
    }
    if (!start_filters(request)) {
        s->init_failed = true;
        return;
    }
    if (!s->delayed) {
        start_delay();
    }
    s->warmup = Warmup;
}

bool dsee_stream_delayed(void) {
    return stream.position.delayed;
}

static int16_t to_s16(float v) {
    if (!isfinite(v)) {
        return 0;
    }
    if (v >= 0x1.fffcp-1f) {
        return INT16_MAX;
    }
    if (v <= -1.f) {
        return INT16_MIN;
    }
    return (int16_t)(v * 32768.f);
}

static float protect(float v, uint32_t headroom) {
    if (headroom == DseeHeadroom_None) {
        return v;
    }
    const double magnitude = fabs((double)v);
    if (magnitude > 0.9) {
        const double d = magnitude - 0.9;
        const double span = 0.999 - 0.9;
        v = (float)copysign(0.9 + span * d / (span + d), v);
    }
    if (headroom == DseeHeadroom_Pre3KneePost5) {
        v = (float)(0.5623413251903491 * v);
    }
    return v;
}

static void finish_hop(void) {
    StreamPosition* s = &stream.position;
    Heq* heq = &stream.heq;
    const uint32_t headroom = s->applied.headroom;
    if (headroom >= DseeHeadroom_Pre3Knee) {
        for (unsigned i = 0; i < Hop * Channels; ++i) {
            stream.q31[i] = (int32_t)(0.7079457843841379 * stream.q31[i]);
        }
    }
    dsee_heq(heq->ring[0], heq->ring[1], heq->history[0], heq->history[1],
             &heq->lag, &heq->pos, heq->delay, heq->gain, stream.q31, stream.q31, Hop);
    if (s->applied.mode == DseeMode_Heq && headroom == DseeHeadroom_None) {
        for (unsigned i = 0; i < Hop; ++i) {
            for (unsigned ch = 0; ch < Channels; ++ch) {
                stream.wet[i][ch] = (int16_t)(stream.q31[i * Channels + ch] / 65536);
            }
        }
        s->produced_hop = true;
        return;
    }
    for (unsigned i = 0; i < Hop * Channels; ++i) {
        stream.frame[i] = (float)((double)stream.q31[i] * 0x1p-31);
    }
    if (s->applied.mode == DseeMode_F76) {
        dsee_f76_frame(stream.arena, stream.frame, Hop, Hop, 0);
    }
    const unsigned target = compensate && headroom == DseeHeadroom_Pre3Knee ? Fade : 0;
    for (unsigned i = 0; i < Hop; ++i) {
        if (s->gain_mix < target) {
            ++s->gain_mix;
        } else if (s->gain_mix > target) {
            --s->gain_mix;
        }
        const double gain = 1.0 + s->gain_mix * ((DSEE_MAKEUP_GAIN - 1.0) / Fade);
        for (unsigned ch = 0; ch < Channels; ++ch) {
            float wet = stream.frame[i * Channels + ch];
            if (headroom == DseeHeadroom_Pre3Knee && s->gain_mix) {
                wet = (float)(gain * wet);
            }
            const float protected_wet = protect(wet, headroom);
#ifdef DSEE_TEST_METER
            dsee_test_meter(wet, protected_wet);
#endif
            stream.wet[i][ch] = to_s16(protected_wet);
        }
    }
    s->produced_hop = true;
}

static int blend(int a, int b, unsigned weight) {
    return ((Fade - (int)weight) * a + (int)weight * b) / Fade;
}

static bool wants_current_filter(const StreamPosition* s) {
    return s->requested.enabled && same_profile(s->requested, s->applied);
}

static void process_delayed(int16_t* pcm, size_t frames) {
    StreamPosition* s = &stream.position;
    const bool want_wet = wants_current_filter(s);
    for (size_t i = 0; i < frames; ++i, pcm += Channels) {
        if (s->delay_mix < Fade) {
            if (s->dry_fill < DryDelay) {
                ++s->dry_fill;
            } else {
                ++s->delay_mix;
            }
        }
        if (s->running) {
            if (!want_wet) {
                if (s->wet_mix) {
                    --s->wet_mix;
                }
                if (!s->wet_mix) {
                    s->running = false;
                }
            } else if (s->warmup) {
                --s->warmup;
            } else if (s->delay_mix == Fade && s->wet_mix < Fade) {
                ++s->wet_mix;
            }
        }
        for (unsigned ch = 0; ch < Channels; ++ch) {
            const int16_t input = pcm[ch];
            int16_t* fifo = &stream.dry[s->dry_pos][ch];
            const int dry = s->delay_mix == Fade ? *fifo : blend(input, *fifo, s->delay_mix);
            *fifo = input;
            if (s->running) {
                int wet = stream.wet[s->phase][ch];
                if (s->applied.mode == DseeMode_Heq) {
                    int16_t* pad = &stream.heq_pad[s->pad_pos][ch];
                    const int delayed = *pad;
                    *pad = (int16_t)wet;
                    wet = delayed;
                }
                pcm[ch] = (int16_t)blend(dry, wet, s->wet_mix);
                stream.q31[s->phase * Channels + ch] = (int32_t)input * 65536;
            } else {
                pcm[ch] = (int16_t)dry;
            }
        }
        if (s->running) {
            if (s->applied.mode == DseeMode_Heq && ++s->pad_pos == HeqPad) {
                s->pad_pos = 0;
            }
            if (++s->phase == Hop) {
                finish_hop();
                s->phase = 0;
            }
        }
        if (++s->dry_pos == DryDelay) {
            s->dry_pos = 0;
        }
    }
}

void dsee_stream_process(int16_t* pcm, size_t frames) {
    if (stream.position.delayed && frames) {
        process_delayed(pcm, frames);
        stream.position.tail = DryDelay;
    }
}

size_t dsee_stream_drain(int16_t* pcm, size_t capacity) {
    StreamPosition* s = &stream.position;
    const size_t frames = s->tail < capacity ? s->tail : capacity;
    if (frames) {
        memset(pcm, 0, frames * Channels * sizeof(*pcm));
        process_delayed(pcm, frames);
        s->tail -= frames;
    }
    return frames;
}

DseeEffective dsee_stream_effective(void) {
    const StreamPosition* s = &stream.position;
    if (!s->running) {
        return (DseeEffective){DseeBypass, DseeMode_None};
    }
    const bool active = wants_current_filter(s) && s->wet_mix == Fade && s->produced_hop;
    return (DseeEffective){active ? DseeActive : DseeTransition, s->applied.mode};
}
