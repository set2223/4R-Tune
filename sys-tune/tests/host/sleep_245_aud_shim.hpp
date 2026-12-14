#pragma once

#include <switch.h>

// HOS 23.5.0 always selects the aud:a path of aud_wrapper.cpp.
constexpr bool hosversionBefore(unsigned major, unsigned minor, unsigned micro) {
    return major > 23 || (major == 23 && (minor > 5 || (minor == 5 && micro != 0)));
}

enum { LibnxError_IncompatSysVer = 37 };

extern "C" {
Result audoutaInitialize();
void audoutaExit();
Result audoutaRequestSuspend(u64 pid, u64 delay);
Result audoutaRequestResume(u64 pid, u64 delay);
Result audoutaGetProcessMasterVolume(u64 pid, float* volume);
Result audoutaSetProcessMasterVolume(u64 pid, u64 delay, float volume);
Result audoutaGetProcessRecordVolume(u64 pid, float* volume);
Result audoutaSetProcessRecordVolume(u64 pid, u64 delay, float volume);

Result audaInitialize();
void audaExit();
Result audaRequestSuspendAudio(u64 pid, u64 delay);
Result audaRequestResumeAudio(u64 pid, u64 delay);
Result audaGetAudioOutputProcessMasterVolume(u64 pid, float* volume);
Result audaSetAudioOutputProcessMasterVolume(u64 pid, u64 delay, float volume);
Result audaSetAudioInputProcessMasterVolume(u64 pid, u64 delay, float volume);
Result audaGetAudioOutputProcessRecordVolume(u64 pid, float* volume);
Result audaSetAudioOutputProcessRecordVolume(u64 pid, u64 delay, float volume);
}
