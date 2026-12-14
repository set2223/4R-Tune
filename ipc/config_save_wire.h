#pragma once
#include <stdint.h>

enum { TuneSaveConfigV1 = 71, TuneConfigSaveVersion = 1 };
enum TuneConfigSetting {
    TuneConfigDseeProfile, TuneConfigDseeGain, TuneConfigRepeat,
    TuneConfigShuffle, TuneConfigToggleBackground, TuneConfigStartup
};
typedef struct TuneConfigSaveV1 {
    uint32_t version, setting, value, value2;
    char path[256];
} TuneConfigSaveV1;
