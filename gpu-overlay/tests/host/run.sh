#!/usr/bin/env bash
set -euo pipefail

fixtures=$(cd "$(dirname "$0")" && pwd -P)
overlay=$(cd "$fixtures/../.." && pwd -P)
repo=$(cd "$overlay/.." && pwd -P)
out=$(mkdir -p "${HOST_OUT:-$repo/out/host-overlay}" && cd "${HOST_OUT:-$repo/out/host-overlay}" && pwd -P)
src=$overlay/source
minini=$repo/common/minIni
cxx=${CXX:-g++}
cc=${CC:-gcc}
python=${PYTHON:-python3}
common=(-std=c++23 -O2 -Wall -Wextra -I"$repo/ipc")
build_run() {
    local name=$1
    shift
    "$cxx" "${common[@]}" "$@" -o "$out/$name"
    "$out/$name"
    printf '%s: PASS\n' "$name"
}

"$cxx" --version | sed -n '1p'
"$cxx" "${common[@]}" -I"$src" -fsyntax-only "$overlay/tests/controls.cpp"
for name in foundation stage2 shuffle playlists composition artwork collection dsee transport drawer touch appearance settings; do
    build_run "$name" "$overlay/tests/$name.cpp"
done
build_run ui_metrics "$overlay/tests/ui_metrics.cpp" "$src/i18n.cpp"
build_run system-language -Werror -DSTAGE1_TEST_SYSTEM_LANGUAGE -I"$fixtures/language-shim" \
    "$fixtures/system_language.cpp" "$src/i18n.cpp"
build_run media "$overlay/tests/media.cpp" "$src/media_tags.cpp"
build_run latitude-panel "$fixtures/latitude_panel.cpp"

: "${DEVKITPRO:?Set DEVKITPRO for the libnx NACP and deko3d declarations}"
common+=(-I"$fixtures" -I"$src" -I"$minini" -idirafter "$DEVKITPRO/libnx/include" -idirafter "$DEVKITPRO/portlibs/switch/include")
build_run game-name "$fixtures/game_name.cpp"
compat=(-include "$fixtures/host-compat.hpp" -Wno-format)
"$python" -B "$fixtures/prepare_lifecycle.py" "$out/lifecycle-fixture.inc"
build_run lifecycle "${compat[@]}" -I"$out" "$fixtures/lifecycle.cpp"

for name in minIni minGlue; do
    "$cc" -std=gnu17 -O2 -I"$fixtures" -c "$minini/$name.c" -o "$out/$name.o"
done
link=("$src/i18n.cpp" "$src/media_tags.cpp" "$out/minIni.o" "$out/minGlue.o" -Wl,--wrap=ini_read)
build_run api4 "${compat[@]}" "$fixtures/integration.cpp" "${link[@]}"
build_run catalog -Wno-unused-function "${compat[@]}" "$fixtures/catalog-test.cpp" "$fixtures/catalog-stubs.cpp" "${link[@]}"

if [[ ${1:-} == --core ]]; then
    exit 0
fi
: "${HOST_FONT_FILE:?Set HOST_FONT_FILE to a TrueType UI font with Cyrillic glyphs}"
: "${HOST_SYMBOL_FONT_FILE:?Set HOST_SYMBOL_FONT_FILE to a TrueType font with music symbols}"
if [[ -n ${HOST_DECODER_PREFIX:-} ]]; then
    decoder_flags=(-I"$HOST_DECODER_PREFIX/include" -L"$HOST_DECODER_PREFIX/lib" -ljpeg -lpng -lz)
else
    read -r -a decoder_flags <<< "$(pkg-config --cflags --static --libs libjpeg libpng zlib)"
fi

ui_sources=("$src/font.cpp" "$src/overlay_ui.cpp" "$src/ui_view.cpp" "$src/playlist_ui.cpp" "$src/touch_ui.cpp")
ui_flags=("${compat[@]}" -isystem "$repo/overlay/lib/include" -include "$fixtures/host-font.hpp" -Wno-return-type)
fixture_dir="$fixtures/progressive-fixtures"
"${python}" -B "$fixtures/make_baseline_fixture.py" "$out/baseline.jpg"

for name in ui-integration drawer_integration panel_cards frequent_catalog; do
    "$cxx" "${common[@]}" "${ui_flags[@]}" -Wno-unused-function "$fixtures/$name.cpp" "${ui_sources[@]}" "${link[@]}" -o "$out/$name"
done
(cd "$out" && ./ui-integration "$HOST_FONT_FILE")
"$out/drawer_integration" "$HOST_FONT_FILE"
"$out/panel_cards" "$HOST_FONT_FILE"
for scenario in open play; do
    "$out/frequent_catalog" "$HOST_FONT_FILE" "$scenario"
done
wrap=(-Wl,--wrap=jpeg_get_small,--wrap=jpeg_get_large,--wrap=jpeg_free_small,--wrap=jpeg_free_large)
cover_link=("$src/cover_decode.cpp" "${decoder_flags[@]}" "${wrap[@]}" -Wl,--wrap=malloc,--wrap=jpeg_start_decompress)
"$cxx" "${common[@]}" "${ui_flags[@]}" -static "$fixtures/appearance_hotfix.cpp" "${ui_sources[@]}" "${link[@]}" \
    "${cover_link[@]}" -o "$out/appearance-hotfix"
"$out/appearance-hotfix" "$HOST_FONT_FILE" "$fixture_dir" "$HOST_SYMBOL_FONT_FILE" "$out/baseline.jpg"
"$cxx" "${common[@]}" "${ui_flags[@]}" -static -DSTAGE1_AUDIT_UI_TEXT "$fixtures/i18n.cpp" \
    "${ui_sources[@]}" "${link[@]}" "${cover_link[@]}" -o "$out/i18n"
"$out/i18n" "$HOST_FONT_FILE" "$HOST_SYMBOL_FONT_FILE"
"$cxx" "${common[@]}" "${compat[@]}" -static "$fixtures/embedded_artwork.cpp" "${link[@]}" \
    "$src/cover_decode.cpp" "${decoder_flags[@]}" "${wrap[@]}" -Wl,--wrap=malloc,--wrap=free -o "$out/embedded-artwork"
"$python" -B "$fixtures/make-cover-fixtures.py" "$out/embedded-fixtures"
"$out/embedded-artwork" "$out/embedded-fixtures" "$fixture_dir"
