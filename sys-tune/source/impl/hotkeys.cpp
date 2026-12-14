#include "hotkeys.hpp"
#include "audio_admission.hpp"
#include "config/config.hpp"
#include "diagnostics.hpp"
#include "music_player.hpp"

#include <array>
#include <atomic>
#include <bit>

namespace tune::hotkeys {
namespace {

constexpr u64 Modifiers = HidNpadButton_Plus | HidNpadButton_Minus;
constexpr u64 Directions = HidNpadButton_Left | HidNpadButton_Right | HidNpadButton_Up | HidNpadButton_Down;
constexpr int PauseDebounceMs = 250, VolumeDelayMs = 350, VolumeRepeatMs = 120;
constexpr unsigned Handheld = 8;

struct Pad {
    PadState input;
    u64 previous;
    u64 repeat_at;
    bool armed;
};

std::array<Pad, Handheld + 1> pads;
u64 ticks_per_second, next_pause, next_init;
bool any_pause_held;
Mutex dispatch_mutex{};
std::atomic<bool> attempted{}, hid_ready{}, overlay_open{}, rearm{true}, worker_ready{};
std::atomic<Result> init_result{};
std::atomic<u8> hotkeys_mask{TuneHotkeyMask};
std::atomic<u32> connected{}, triggers{}, save_errors{};
u8 saved_mask = TuneHotkeyMask; // Loaded at boot, then owned by the SD worker.

u64 AfterMs(u64 now, unsigned milliseconds) {
    return now + ticks_per_second * milliseconds / 1000;
}

bool Dispatch(Action action) {
    mutexLock(&dispatch_mutex);
    const bool dispatched = !OverlayOpen() && !rearm.load() && impl::ApplyHotkey(action);
    mutexUnlock(&dispatch_mutex);
    if (dispatched) {
        ++triggers;
        diag::Request(diag::Hotkey);
    }
    return dispatched;
}

bool Initialize() {
    const Result rc = sleep::AudioIpc(sleep::AudioOp::HidInitialize, [] { return hidInitialize(); });
    const auto previous = init_result.exchange(rc);
    if (R_SUCCEEDED(rc)) {
        for (unsigned i = 0; i < pads.size(); ++i)
            padInitializeWithMask(&pads[i].input, 1ull << (i == Handheld ? unsigned(HidNpadIdType_Handheld) : i));
        hid_ready.store(true);
    }
    if (!attempted.exchange(true) || rc != previous)
        diag::Request(diag::Hotkey);
    return R_SUCCEEDED(rc);
}

} // namespace

// Called before the PMDMNT thread starts, after successful PSC registration.
void Start() { ticks_per_second = armGetSystemTickFreq(); }

void Close() {
    if (hid_ready.exchange(false))
        hidExit();
}

void SuppressInput() { rearm.store(true); }
bool OverlayOpen() { return overlay_open.load(); }
void SetOverlayOpen(bool open) {
    if (OverlayOpen() == open)
        return;
    mutexLock(&dispatch_mutex);
    SuppressInput();
    overlay_open.store(open);
    mutexUnlock(&dispatch_mutex);
}

void Poll(bool game_running) {
    const u8 mask = GetMask();
    if (!ticks_per_second || sleep::audioAdmission.IsBlocked() || OverlayOpen() || !(mask & TuneHotkeysEnabled)) {
        SuppressInput();
        return;
    }
    const u64 now = armGetSystemTick();
    if (!hid_ready.load()) {
        if (now < next_init)
            return;
        next_init = now + 2 * ticks_per_second;
        if (!Initialize())
            return;
    }

    if (rearm.exchange(false)) {
        any_pause_held = false;
        for (auto& pad : pads)
            pad.armed = false;
    }

    unsigned count = 0;
    bool pause_held = false, armed_pause = false;
    for (auto& pad : pads) {
        padUpdate(&pad.input);
        if (!padIsConnected(&pad.input)) {
            pad.armed = false;
            continue;
        }
        ++count;
        const u64 held = padGetButtons(&pad.input) & (Modifiers | Directions);
        if (!pad.armed && !held) {
            pad.armed = true;
            pad.previous = pad.repeat_at = 0;
        }
        if ((held & Modifiers) == Modifiers) {
            pause_held = true;
            armed_pause |= pad.armed;
        }
    }
    if (connected.exchange(count) != count)
        diag::Request(diag::Hotkey);

    if (pause_held && armed_pause && !any_pause_held && (mask & TuneHotkeyPause) && now >= next_pause) {
        if (Dispatch(Action::Pause))
            next_pause = AfterMs(now, PauseDebounceMs);
    }
    any_pause_held = pause_held;

    constexpr Action playback[]{Action::Prev, Action::Shuffle, Action::Next, Action::Repeat};
    constexpr Action volume[]{Action::MusicDown, Action::GameUp, Action::MusicUp, Action::GameDown};
    for (auto& pad : pads) {
        if (!pad.armed)
            continue;
        const u64 held = padGetButtons(&pad.input) & (Modifiers | Directions);
        const u64 previous = pad.previous;
        pad.previous = held;
        const u64 direction = held & Directions;
        const bool repeat = pad.repeat_at && previous == held;
        if (!repeat)
            pad.repeat_at = 0;
        if (pause_held || !std::has_single_bit(direction)) {
            pad.repeat_at = 0;
            continue;
        }

        const bool pressed = !(previous & direction);
        const auto index = std::countr_zero(direction) - std::countr_zero(u64(HidNpadButton_Left));
        if ((held & HidNpadButton_Plus) && (mask & TuneHotkeyPlayback) && pressed)
            Dispatch(playback[index]);
        if ((held & HidNpadButton_Minus) && (mask & TuneHotkeyVolume)) {
            if (!game_running && (direction & (HidNpadButton_Up | HidNpadButton_Down))) {
                pad.repeat_at = 0;
            } else if ((pressed || (repeat && now >= pad.repeat_at)) && Dispatch(volume[index])) {
                pad.repeat_at = AfterMs(now, pressed ? VolumeDelayMs : VolumeRepeatMs);
            }
        }
    }
}

void LoadConfig() { hotkeys_mask.store(saved_mask = config::get_hotkey_mask()); }
u8 GetMask() { return hotkeys_mask.load(); }
Result SetMask(u8 mask) {
    R_UNLESS(!(mask & ~TuneHotkeyMask), InvalidArgument);
    R_UNLESS(worker_ready.load(), FileOpenFailure);
    mutexLock(&dispatch_mutex);
    const bool changed = hotkeys_mask.exchange(mask) != mask;
    if (changed)
        SuppressInput();
    mutexUnlock(&dispatch_mutex);
    if (changed)
        diag::Request(diag::Hotkey);
    return 0;
}

void SetWorkerReady(bool ready) { worker_ready.store(ready); }

void SavePendingConfig() {
    const u8 mask = GetMask();
    if (saved_mask == mask || sleep::audioAdmission.IsBlocked())
        return;
    if (config::set_hotkey_mask(mask))
        saved_mask = mask;
    else
        ++save_errors;
}

Diagnostics ReadDiagnostics() {
    return {init_result.load(), attempted.load(), hid_ready.load(),
        connected.load(), triggers.load(), save_errors.load()};
}

} // namespace tune::hotkeys
