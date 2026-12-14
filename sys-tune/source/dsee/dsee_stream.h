#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    DseeMode_Heq = 0,
    DseeMode_F76 = 1,
    DseeMode_None = UINT32_MAX,
    DseeSupportedModes = (1u << DseeMode_Heq) | (1u << DseeMode_F76),
};

enum {
    DseeBypass = 0,
    DseeActive = 1,
    DseeTransition = 2,
};

enum {
    DseeHeadroom_None,
    DseeHeadroom_Knee,
    DseeHeadroom_Pre3Knee,
    DseeHeadroom_Pre3KneePost5,
};

enum {
    DseeCodec_Unknown,
    DseeCodec_Mp3,
    DseeCodec_Flac,
    DseeCodec_PcmWav,
};

// The format is the original source. The processing bus is always stereo
// 48 kHz s16 after the player's resampler.
typedef struct {
    uint32_t codec, sample_rate, bits, channels;
} DseeInput;

typedef struct {
    uint32_t enabled, mode, headroom;
} DseeRequest;

typedef struct {
    uint32_t state, mode;
} DseeEffective;

enum { DseeHopFrames = 128, DseeDelayFrames = DseeHopFrames + 35 };

bool dsee_stream_supported(DseeInput input);
void dsee_stream_set_gain_comp(bool enabled);
void dsee_stream_reset(DseeInput input, DseeRequest request);
void dsee_stream_apply(DseeRequest request);
bool dsee_stream_delayed(void);
void dsee_stream_process(int16_t* pcm, size_t frames);
size_t dsee_stream_drain(int16_t* pcm, size_t capacity_frames);
DseeEffective dsee_stream_effective(void);

#ifdef __cplusplus
}
#endif
