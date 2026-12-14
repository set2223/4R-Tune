#pragma once

#include "hotkeys_wire.h"
#include <switch.h>

namespace tune::hotkeys {

enum class Action {
    Prev, Next, Shuffle, Repeat, MusicDown, MusicUp, GameUp, GameDown, Pause
};

struct Diagnostics {
    Result init;
    bool attempted, active;
    u32 pads, triggers, save_errors;
};

void Start();
void Poll(bool game_running);
void Close();
void SuppressInput();
bool OverlayOpen();
void SetOverlayOpen(bool open);

void LoadConfig();
u8 GetMask();
Result SetMask(u8 mask);
void SetWorkerReady(bool ready);
void SavePendingConfig();
Diagnostics ReadDiagnostics();

} // namespace tune::hotkeys
