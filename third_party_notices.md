# Third-party notices

## Included source

| Component | Origin and license |
| --- | --- |
| sys-tune | [HookedBehemoth/sys-tune](https://github.com/HookedBehemoth/sys-tune), based on v2.1.0-beta.1 (`2a6c31caa234c14660751a094e5e4d78ab84d8f2`). Upstream is licensed under GNU GPL v2.0 (added in upstream commit `24132cf`). Original source notices are preserved. |
| nxExt | Included in that sys-tune revision. [The IPC server](sys-tune/nxExt/src/ipc_server.c) retains its Beer-Ware notice from the sys-clk authors. |
| dr_libs | David Reid's dr_flac, dr_mp3 and dr_wav, from the pinned sys-tune tree. Their public-domain/Unlicense and MIT-0 options are included in [the decoder headers](sys-tune/source/impl/). Compiler-specific branches unused by the supported builds were removed. |
| minIni | ITB CompuPhase, from the pinned sys-tune tree. The [minIni sources](common/minIni/) retain their notices and the [Apache License 2.0](common/minIni/LICENSE) is included. This copy uses the portable string functions. |
| SDL audio resampler | Modified SDL audio code by Sam Lantinga from the pinned sys-tune tree, further adapted for this module. The zlib license notice is in [SDL_audioEX.h](sys-tune/source/impl/resamplers/SDL_audioEX.h). |
| stb_truetype | Sean Barrett and contributors. The file came via the [libtesla](https://github.com/WerWolv/libtesla) gitlink `f766e9b607a05e9756843cbd62b3bfb98be1646c` in the pinned sys-tune tree. [The header](overlay/lib/include/stb_truetype.h) includes its MIT/public-domain terms. The sample font paths are relative, and the header uses the standard inline declaration. |
| libtesla | The input and layer-stack code follows the service calls documented by [libtesla](https://github.com/WerWolv/libtesla/tree/f766e9b607a05e9756843cbd62b3bfb98be1646c) ([upstream GPLv2 license](https://github.com/WerWolv/libtesla/blob/f766e9b607a05e9756843cbd62b3bfb98be1646c/LICENSE)). |
| DSEE_HX_RE | The vendored kernel subset is from [x1aoqv/DSEE_HX_RE](https://github.com/x1aoqv/DSEE_HX_RE) at `19ea23235ba21527ec580eed6d4250f0fd41332c`, used here strictly for non-commercial, personal, and interoperability/research purposes. |

## External dependencies

devkitPro supplies libnx, deko3d, uam, libjpeg-turbo, libpng and zlib under their respective licenses. This software is based in part on the work of the Independent JPEG Group.