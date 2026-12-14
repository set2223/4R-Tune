# 4R-Tune

A background audio player sysmodule and GPU-accelerated overlay for Nintendo Switch (v2.4.5-4R). Play MP3, FLAC, and WAV tracks while gaming, with real-time DSEE audio enhancement, album artwork, and full playlist management.

![4R-Tune main screen](screenshots/EN.jpg)

## Features

* **Background audio playback** — supports MP3, FLAC, and WAV with optional DSEE processing and volume compensation.
* **GPU-accelerated overlay** — smooth interface with playback and volume controls, queue drawer, file browser, saved playlists, and a *Frequently Played* list.
* **Album artwork & collages** — reads embedded JPEG/PNG covers from MP3 and FLAC files (with folder fallback like `cover.jpg`), generates automatic 2×2 playlist collages, and caches covers in `.4rt` format for fast loading.
* **Customizable themes** — includes **Latitude** (rounded translucent dark panel `#171e2a`) and **Sony Player** (track artwork background), both supporting window borders and UI gradients.
* **Touch & hotkey controls** — supports touchscreen taps/sliders in handheld mode and configurable background button shortcuts.
* **Automatic localization** — follows the HOS system language (Russian for Russian HOS, English for all other languages).

> **Tip (manual language override):** To force a specific language at startup, set `language=en`, `language=ru`, or `language=auto` under `[appearance]` in `/config/sys-tune/ui.ini`. Saving appearance settings in the overlay may reset a manual override.


The overlay follows the HOS system language. It uses Russian for Russian HOS and English for other languages. To override this at startup, set `language=en` or `language=ru` under `[appearance]` in `/config/sys-tune/ui.ini` on the SD card. Use `language=auto` to follow HOS. Saving appearance settings may remove the manual override.

The overlay reads embedded JPEG and PNG covers from MP3 and FLAC tracks. It prefers a front cover and uses a folder image such as `cover.jpg` if no embedded image can be decoded. The same images supply the player background and automatic 2×2 playlist collages. Compressed images up to 8 MiB are read as a stream. Large progressive JPEGs use the initial DC scans for a reduced-detail preview. In the overlay, the bounded on-card `.4rt` cache accelerates repeat cover loads.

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

Latitude uses a rounded, translucent dark panel (`#171e2a`). Sony Player uses the track artwork as its background. Both themes support the window border, UI gradients and artwork cache.

## Host tests

Use a native GCC toolchain with C++23, Bash and Python 3. The sysmodule tests use FFmpeg for synthetic WAV, FLAC and MP3 fixtures. The core overlay tests use the devkitPro headers from the build environment. Both suites accept `CC`, `CXX`, `PYTHON` and `HOST_OUT`.

```sh
bash sys-tune/tests/host/run.sh
bash gpu-overlay/tests/host/run.sh --core
```

For the complete overlay suite, run without `--core` and set `HOST_FONT_FILE` and `HOST_SYMBOL_FONT_FILE` to TrueType fonts covering Cyrillic and musical glyphs. Install native static libjpeg-turbo, libpng and zlib with pkg-config metadata, or set `HOST_DECODER_PREFIX` to their installation prefix. Put FFmpeg on PATH or set `DSEE_FFMPEG`. Make `cjpeg` available on PATH or set `CJPEG` to its executable. Synthetic progressive JPEG and FLAC fixtures are provided alongside their generator.

## Install

The release targets HOS 23.5.0, 4IFIR 2.7 and its bundled nx-ovlloader+ v1.0.7-cbd5771. Download the latest SD release package from [Releases](../../releases), copy its contents to the root of the SD card, and restart the console. For a manual installation, copy or create these files:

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

## Credits and licensing

- Based on [HookedBehemoth's sys-tune](https://github.com/HookedBehemoth/sys-tune).
- DSEE processing kernel is based on [x1aoqv/DSEE_HX_RE](https://github.com/x1aoqv/DSEE_HX_RE).
- See [NOTICE.md](NOTICE.md) for full third-party attribution, license notices, and upstream revisions.

This project is distributed under the GNU General Public License v2.0 — see [LICENSE](LICENSE) for details.

> **Disclaimer:** This homebrew project is provided strictly for non-commercial, personal, educational, and interoperability purposes. Nintendo Switch is a trademark of Nintendo Co., Ltd. Sony and DSEE HX are trademarks of Sony Group Corporation. All product names, logos, and brands are property of their respective owners. This project is not affiliated with, endorsed by, or sponsored by Nintendo or Sony.
