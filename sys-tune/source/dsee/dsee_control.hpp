#pragma once

#include "dsee_stream.h"
#include "stage4_wire.h"

#include <string_view>

namespace tune::dsee {

inline constexpr unsigned GetDseeV1 = 60;
inline constexpr unsigned SetDseeV1 = 61;
inline constexpr uint32_t Version = 1;
inline constexpr size_t IniMaxBytes = 512;

struct SetCommandV1 {
    uint32_t version, enabled, mode, reserved;
};

struct StatusV1 {
    uint32_t version, supported_modes, requested_enabled, requested_mode, effective_state, effective_mode;
};

static_assert(sizeof(SetCommandV1) == 16 && sizeof(StatusV1) == 24);
inline constexpr DseeRequest DefaultRequest{0, DseeMode_Heq, DseeHeadroom_Pre3Knee};
inline constexpr DseeEffective Bypass{DseeBypass, DseeMode_None};

DseeRequest Requested();
StatusV1 Status();
bool Set(const SetCommandV1& command);
TuneGainCompV1 GainComp();
bool SetGainComp(TuneGainCompV1 command);
void PublishEffective(DseeEffective value);

// Called by one file-polling thread, after the initial startup read.
void ObserveIni(std::string_view text);
void ObserveMissingIni();
const char* HeadroomName(uint32_t value);

}
