#include "hotkeys.hpp"
#include "audio_admission.hpp"
#include "diagnostics.hpp"

#include <array>
#include <cassert>
#include <cstdio>

namespace {
using tune::hotkeys::Action;
using namespace tune::hotkeys;
constexpr auto Plus = HidNpadButton_Plus, Minus = HidNpadButton_Minus;
constexpr auto Left = HidNpadButton_Left, Right = HidNpadButton_Right;
constexpr auto Up = HidNpadButton_Up, Down = HidNpadButton_Down;
std::array<u64, 9> buttons{};
u64 clockMs;
u64 epoch;
unsigned samples, exits, saves, actions;
u8 disk = 15;
bool failInit, failSave;
Action last;

void sample(u64 held, u64 time, bool game = true) {
    buttons[0] = held;
    clockMs = epoch + time;
    Poll(game);
}

void expect(u64 held, u64 time, Action action) {
    const unsigned before = actions;
    sample(held, time);
    assert(actions == before + 1 && last == action);
}

void quiet(u64 held, u64 time, bool game = true) {
    const unsigned before = actions;
    sample(held, time, game);
    assert(actions == before);
}
}

Result hidInitialize() { return failInit ? 123 : 0; }
void hidExit() { ++exits; }
void padInitializeWithMask(PadState* pad, u64 mask) {
    pad->index = mask == (1ull << HidNpadIdType_Handheld) ? 8 : __builtin_ctzll(mask);
}
void padUpdate(PadState* pad) { ++samples; pad->buttons = buttons.at(pad->index); }
u64 armGetSystemTick() { return clockMs; }
u64 armGetSystemTickFreq() { return 1000; }

namespace config {
u8 get_hotkey_mask() { return disk; }
bool set_hotkey_mask(u8 mask) {
    ++saves;
    if (failSave)
        return false;
    disk = mask;
    return true;
}
}

namespace tune::diag { void Request(FlushReason) {} }
namespace tune::impl {
bool ApplyHotkey(Action action) {
    assert(!sleep::audioAdmission.IsBlocked());
    ++actions;
    last = action;
    return true;
}
}

int main() {
    using tune::sleep::audioAdmission;
    LoadConfig();
    assert(GetMask() == 15);
    failInit = true;
    Start();
    audioAdmission.Block();
    quiet(0, 0);
    assert(!ReadDiagnostics().attempted && samples == 0);
    audioAdmission.Unblock();
    quiet(0, 0);
    assert(!ReadDiagnostics().active && ReadDiagnostics().init == 123);
    quiet(Plus | Left, 1999);
    assert(samples == 0);
    assert(exits == 0);
    failInit = false;
    epoch = 2000;
    quiet(0, 0);
    assert(ReadDiagnostics().active && ReadDiagnostics().init == 0);
    SetWorkerReady(true);

    expect(Plus | Left, 20, Action::Prev);
    quiet(Plus | Left, 420);
    expect(Plus | Right, 440, Action::Next);
    expect(Plus | Up, 460, Action::Shuffle);
    expect(Plus | Down, 480, Action::Repeat);
    expect(Plus | Minus | Right, 500, Action::Pause);
    quiet(Plus | Minus | Left, 660);
    quiet(Minus | Left, 680);
    quiet(Plus | Minus, 700);
    quiet(0, 720);
    quiet(Plus | Minus, 749);
    quiet(0, 750);
    expect(Plus | Minus | Down, 751, Action::Pause);
    quiet(Plus | Minus | Down, 1050);
    quiet(Plus | Down, 1070);
    quiet(0, 1090);

    expect(Minus | Left, 1100, Action::MusicDown);
    quiet(Minus | Left, 1449);
    expect(Minus | Left, 1450, Action::MusicDown);
    quiet(Minus | Left, 1569);
    expect(Minus | Left, 1570, Action::MusicDown);
    expect(Minus | Right, 1590, Action::MusicUp);
    quiet(Minus | Up, 1610, false);
    quiet(Minus | Up, 2000, false);
    quiet(0, 2020);
    expect(Minus | Up, 2040, Action::GameUp);
    expect(Minus | Down, 2060, Action::GameDown);
    quiet(0, 2080);

    // Both modifiers and D-pad must come from the same Npad.
    buttons[1] = Minus | Up;
    expect(Plus, 2100, Action::GameUp);
    buttons[1] = 0;
    quiet(0, 2120);
    buttons[1] = Right;
    quiet(Plus, 2140);
    buttons[1] = 0;
    quiet(0, 2160);

    const unsigned reads = samples;
    audioAdmission.Block();
    quiet(Minus | Left, 2180);
    quiet(Plus | Minus, 2700);
    assert(samples == reads);
    audioAdmission.Unblock();
    quiet(Plus | Minus, 2720);
    quiet(0, 2740);
    expect(Plus | Minus, 2760, Action::Pause);
    SetOverlayOpen(true);
    quiet(Plus | Left, 2780);
    SetOverlayOpen(false);
    quiet(Plus | Left, 2800);
    quiet(0, 2820);
    expect(Plus | Left, 2840, Action::Prev);
    assert(ReadDiagnostics().triggers == actions);

    assert(SetMask(0x10) != 0 && GetMask() == 15);
    assert(SetMask(14) == 0 && GetMask() == 14 && disk == 15 && saves == 0);
    quiet(Plus | Right, 2860);
    quiet(Minus | Right, 2880);
    quiet(Plus | Minus, 2900);
    audioAdmission.Block();
    SavePendingConfig();
    assert(saves == 0);
    audioAdmission.Unblock();
    failSave = true;
    SavePendingConfig();
    assert(disk == 15 && ReadDiagnostics().save_errors == 1);
    failSave = false;
    SavePendingConfig();
    assert(disk == 14);
    assert(SetMask(1) == 0);
    quiet(0, 2920);
    quiet(Plus | Right, 2940);
    quiet(Minus | Right, 2960);
    quiet(Plus | Minus, 2980);
    SavePendingConfig();
    assert(disk == 1);
    assert(SetMask(3) == 0);
    quiet(0, 3000);
    expect(Plus | Right, 3020, Action::Next);
    quiet(Plus | Minus | Up, 3040);
    quiet(Minus | Left, 3060);
    assert(SetMask(5) == 0);
    quiet(0, 3080);
    quiet(Plus | Left, 3100);
    expect(Minus | Up, 3120, Action::GameUp);
    expect(Minus | Up, 3470, Action::GameUp);
    quiet(Minus | Up, 3590, false);
    quiet(Minus | Up, 3710);
    assert(SetMask(9) == 0);
    quiet(0, 3740);
    quiet(Plus | Right, 3760);
    quiet(Minus | Left, 3780);
    expect(Plus | Minus, 3800, Action::Pause);
    Close();
    assert(exits == 1 && !ReadDiagnostics().active);
    std::puts("Hotkeys: three groups, priority, debounce, repeat, sleep, overlay, isolated pads and SD retry PASS");
}
