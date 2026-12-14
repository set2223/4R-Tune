#pragma once

enum {
    TuneGetHotkeyMask = 68,  // No input, one inline mask byte.
    TuneSetHotkeyMask = 69,  // One normal MapAlias input byte.
    TuneMarkOverlaySession = 70, // No input/output. Applies to this session until disconnect.

    TuneHotkeysEnabled = 0x01,
    TuneHotkeyPlayback = 0x02,
    TuneHotkeyVolume = 0x04,
    TuneHotkeyPause = 0x08,
    TuneHotkeyMask = 0x0F,
};
