#pragma once

#include "diag_samples.hpp"
#include <switch.h>

namespace tune::diag {

enum FlushReason : u32 { Pause = 1, Track = 2, Seek = 4, Quit = 8, FlagEnabled = 16, Power = 32, Hotkey = 64 };

Result Start(Thread* thread, void* stack, size_t stack_size, const Thread& audio,
             const Thread& gpio, const Thread& pmdmnt);
bool Finish(Thread* thread, const Thread& joined_audio, size_t audio_backing);
void Request(FlushReason reason);
bool Enabled();
void Timing(Metric metric, u64 start, u64 finish = armGetSystemTick());
void QueueEmpty();

}
