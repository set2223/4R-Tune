#pragma once

#include <stdint.h>

enum {
    TuneGetGainCompV1 = 62,
    TuneSetGainCompV1 = 63,
    TuneGetPlaycountResetV1 = 64,
    TuneRequestPlaycountResetV1 = 65,
    TuneStage4Version = 1,
};

typedef struct {
    uint32_t version, enabled;
} TuneGainCompV1;

enum {
    TuneResetIdle,
    TuneResetPending,
    TuneResetDone,
    TuneResetFailed,
};

typedef struct {
    uint32_t version, ticket, phase, result;
} TunePlaycountResetV1;
