# 4R-Tune

A background audio player sysmodule and GPU-accelerated overlay for Nintendo Switch (v2.4.5-4R). Play MP3, FLAC, and WAV tracks while gaming, with real-time DSEE audio enhancement, album artwork, and full playlist management.

![4R-Tune main screen](screenshots/EN.jpg)

## Features

* **Background audio playback** — supports MP3, FLAC, and WAV with optional DSEE processing and Gain compensation.
* **GPU-accelerated overlay** — smooth interface with playback and volume controls, queue drawer, file browser, saved playlists, and a *Frequently Played* list.
* **Album artwork & collages** — reads embedded JPEG/PNG covers from MP3 and FLAC files (with folder fallback like `cover.jpg`), generates automatic 2×2 playlist collages, and caches covers in `.4rt` format for fast loading.
* **Customizable themes** — includes **Latitude** (rounded liquid glass translucent dark panel) and **Sony Player** (track artwork background), both supporting window borders and UI gradients.
* **Touch & hotkey controls** — supports touchscreen taps/sliders in handheld mode and background button shortcuts.
* **Automatic localization** — follows the HOS system language (Russian for Russian HOS, English for all other languages).

> **Tip (manual language override):** To force a specific language at startup, set `language=en`, `language=ru`, or `language=auto` under `[appearance]` in `/config/sys-tune/ui.ini`. Saving appearance settings in the overlay may reset a manual override.

## Install

Tested on **HOS 23.5.0** with **4IFIR 2.7** and its bundled `nx-ovlloader+` (`v1.0.7-cbd5771`). Broader HOS version compatibility is expected, though stability is only guaranteed on **4IFIR 2.7+** compatible setups.

Download the latest SD release package from [Releases](../../releases), copy its contents to the root of the SD card, and restart the console. For a manual installation, copy or create these files:

| File | Destination on the SD card |
| --- | --- |
| `sys-tune.nsp` | `atmosphere/contents/4200000000000000/exefs.nsp` |
| Empty `boot2.flag` | `atmosphere/contents/4200000000000000/flags/boot2.flag` |
| `sys-tune/toolbox.json` | `atmosphere/contents/4200000000000000/toolbox.json` |
| `sys-tune-overlay.ovl` | `switch/.overlays/sys-tune-overlay.ovl` |

## Controls

- Press **L + R + D-pad Up** on the stock 4IFIR 2.7 configuration, or use your configured overlay menu shortcut. Select **4R-Tune**.
- Use the directional buttons to move, **A** to select, **B** to go back or leave the overlay, and **L / R** to switch tabs.
- In the player, **Y** toggles playback. **X** or **Down** from the transport controls opens the queue drawer. **X** or **B** closes it.
- Select tracks in the file browser to add them. The on-screen footer lists the available playlist, queue and folder shortcuts for each view. In handheld mode you can tap controls and drag the progress or volume slider.

Background shortcuts are configured in **Settings → Hotkeys**. Hold **+** and use the D-pad for track and playback modes, or hold **−** and use the D-pad for music and game volume. Hold **+ and −** together to toggle pause. Background shortcuts are suspended during sleep and while a compatible overlay session is active.

## DSEE HX

* **Automatic activation:** DSEE only engages when a track's quality is below **48 kHz / 24-bit**. Higher-resolution files automatically bypass processing (`Bypass (Hi-Res)`).
* **Processing modes (`Light` / `Optimal`):**
  * **Optimal** runs the full compression-restoration algorithm. It has no noticeable impact on performance during real-world usage; measurable overhead only appears if the CPU clock is lowered to **510 MHz** (the lowest available frequency).
  * **Light** slightly simplifies the restoration algorithm, completely eliminating any performance impact even at minimal CPU clocks.
* **Gain compensation:** Because DSEE processing inherently lowers output volume slightly, enabling **Gain compensation** restores the output level.

## Build

Install Git and devkitPro with devkitA64, libnx, switch-tools, deko3d, uam, switch-libjpeg-turbo, switch-libpng and switch-zlib. Run from the repository root in the devkitPro shell.

```sh
export DEVKITPRO=/opt/devkitpro
export DEVKITA64="$DEVKITPRO/devkitA64"
export PATH="$DEVKITA64/bin:$DEVKITPRO/tools/bin:$PATH"

make -j4 RELEASE=1 module
make -j4 overlay
```

The module is built at `sys-tune/sys-tune.nsp` and the overlay at `out/overlay/sys-tune-overlay.ovl`. The module target builds nxExt automatically. Set `OVERLAY_OUT` to an absolute path to put the overlay and its intermediate files elsewhere.

## Host tests

Use a native GCC toolchain with C++23, Bash and Python 3. The sysmodule tests use FFmpeg for synthetic WAV, FLAC and MP3 fixtures. The core overlay tests use the devkitPro headers from the build environment. Both suites accept `CC`, `CXX`, `PYTHON` and `HOST_OUT`.

```sh
bash sys-tune/tests/host/run.sh
bash gpu-overlay/tests/host/run.sh --core
```

For the complete overlay suite, run without `--core` and set `HOST_FONT_FILE` and `HOST_SYMBOL_FONT_FILE` to TrueType fonts covering Cyrillic and musical glyphs. Install native static libjpeg-turbo, libpng and zlib with pkg-config metadata, or set `HOST_DECODER_PREFIX` to their installation prefix. Put FFmpeg on PATH or set `DSEE_FFMPEG`. Make `cjpeg` available on PATH or set `CJPEG` to its executable. Synthetic progressive JPEG and FLAC fixtures are provided alongside their generator.

## Technical notes

- **Sysmodule IPC:** exposes the `tune` port (API 4, extensions 60–71), coordinates sleep with AudioOut, and owns writes to the shared playback configuration.
- **Cover streaming:** compressed images up to 8 MiB are read as a stream; large progressive JPEGs use initial DC scans for a reduced-detail preview.

## Credits and licensing

- The starting point is wonderful work [HookedBehemoth's sys-tune](https://github.com/HookedBehemoth/sys-tune).
- DSEE processing kernel is based on [x1aoqv/DSEE_HX_RE](https://github.com/x1aoqv/DSEE_HX_RE).
- See [NOTICE.md](NOTICE.md) for full third-party attribution, license notices, and upstream revisions.

This project is distributed under the GNU General Public License v2.0 — see [LICENSE](LICENSE) for details.

> **Disclaimer:** This homebrew project is provided strictly for non-commercial, personal, educational, and interoperability purposes. Nintendo Switch is a trademark of Nintendo Co., Ltd. Sony and DSEE HX are trademarks of Sony Group Corporation. All product names, logos, and brands are property of their respective owners. This project is not affiliated with, endorsed by, or sponsored by Nintendo or Sony.
