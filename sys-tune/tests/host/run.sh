#!/usr/bin/env bash
set -euo pipefail
fixtures=$(cd "$(dirname "$0")" && pwd -P)
module=$(cd "$fixtures/../.." && pwd -P)
project=$(cd "$module/.." && pwd -P)
source=$module/source
host=$(mkdir -p "${HOST_OUT:-$project/out/host-module}" && cd "${HOST_OUT:-$project/out/host-module}" && pwd -P)
module_host=$fixtures
"${CXX:-g++}" --version | sed -n '1p'
flags=(-std=c++23 -O2 -Wall -Wextra -Werror -I"$fixtures" -I"$source/impl" -I"$project/ipc")
"${CXX:-g++}" "${flags[@]}" "$fixtures/legacy_pointer_test.cpp" -o "$host/legacy_pointer_test.exe"
status=0
"$host/legacy_pointer_test.exe" || status=$?
test "$status" -eq 1
"${CXX:-g++}" "${flags[@]}" "$fixtures/playback_test.cpp" -o "$host/playback_test.exe"
"$host/playback_test.exe"
"${CXX:-g++}" "${flags[@]}" "$fixtures/audio_output_test.cpp" "$module_host/audio_output_stubs.cpp" \
    "$source/impl/audio_output.cpp" -o "$host/audio_output_test.exe"
"$host/audio_output_test.exe"
"${CXX:-g++}" "${flags[@]}" "$module_host/volume_poll_test.cpp" -o "$host/volume_poll_test.exe"
"$host/volume_poll_test.exe"

dsee=${DSEE_KERN:-$project/vendor/DSEE_HX_RE/native/kern}
export LC_ALL=C
dsee_includes=(-I"$source/dsee" -I"$dsee/include" -I"$dsee/common" -I"$dsee/common/ext80" -I"$dsee/dsx" -I"$dsee/dsx/band")
mkdir -p "$host/dsee"
dsee_objects=()
for file in "$source"/dsee/*.c "$dsee"/heq/*.c "$dsee"/open/*.c "$dsee"/open/codebook/*.c "$dsee"/dsx/band/*.c; do
    [[ $file != "$dsee/dsx/band/biquad_cascade.c" ]] || continue
    object="$host/dsee/$(basename "${file%.c}").o"
    extra=()
    if [[ ${file##*/} == dsee_stream.c ]]; then
        extra=(-DDSEE_TEST_METER)
        if [[ -n ${STAGE4_TEST_GAIN:-} ]]; then
            extra+=("-DDSEE_MAKEUP_GAIN=$STAGE4_TEST_GAIN")
        fi
    fi
    if [[ ${file##*/} == band_frame.c ]]; then
        cp "$file" "$host/dsee/band_frame.c"
        git -C "$host/dsee" apply --no-index -p0 "$source/dsee/band-frame-warnings.patch"
        file="$host/dsee/band_frame.c"
    fi
    "${CC:-gcc}" -std=c11 -O2 -ffp-contract=off -fno-strict-aliasing -U__declspec '-D__declspec(x)=' "${dsee_includes[@]}" "${extra[@]}" -c "$file" -o "$object"
    dsee_objects+=("$object")
done
"${CXX:-g++}" "${flags[@]}" "${dsee_includes[@]}" -U__declspec '-D__declspec(x)=' "$fixtures/dsee_test.cpp" "$source/dsee/dsee_control.cpp" \
    "${dsee_objects[@]}" -Wl,--wrap=dsee_open_source -Wl,--wrap=dsee_f76_frame -Wl,--wrap=dsee_heq -lm -o "$host/dsee_test.exe"
"$host/dsee_test.exe"
if [[ ${1:-} == --dsp-only ]]; then
    exit 0
fi

nxext=(-I"$module/nxExt/include" -I"$project/ipc" -I"$source")
"${CC:-gcc}" -std=c11 -O2 -I"$fixtures/shim" -c "$source/impl/sleep_psc.c" -o "$host/sleep_psc.o"
"${CXX:-g++}" "${flags[@]}" -I"$source" -I"$project/common" -pthread \
    -include "$module_host/sleep_245_aud_shim.hpp" \
    "$module_host/sleep_241_test.cpp" "$source/impl/resume_after_sleep.cpp" \
    "$source/impl/audio_output.cpp" "$source/impl/aud_wrapper.cpp" "$host/sleep_psc.o" -o "$host/sleep_test.exe"
"$host/sleep_test.exe"
"$host/sleep_test.exe" --hardware-psc
"${CXX:-g++}" "${flags[@]}" -I"$project/common" \
    "$fixtures/hotkeys_test.cpp" "$source/impl/hotkeys.cpp" -o "$host/hotkeys_test.exe"
"$host/hotkeys_test.exe"
"${CXX:-g++}" "${flags[@]}" -ffunction-sections -fdata-sections -Wno-format -I"$project/common" \
    "$fixtures/config_241_test.cpp" "$project/common/config/config.cpp" \
    -Wl,--gc-sections -o "$host/config_test.exe"
"$host/config_test.exe"
"${CC:-gcc}" -std=gnu11 -O2 -I"$fixtures" "${nxext[@]}" -c "$module/nxExt/src/ipc_server.c" -o "$host/ipc_server.o"
"${CXX:-g++}" "${flags[@]}" "${nxext[@]}" -Wno-missing-field-initializers -DTUNE_API_VERSION=4 \
    -I"$project/common" -ffunction-sections -fdata-sections \
    "$fixtures/ipc_test.cpp" "$source/tune_service.cpp" "$source/impl/hotkeys.cpp" \
    "$source/dsee/dsee_control.cpp" "$source/impl/playcount_worker.cpp" "$host/ipc_server.o" \
    -Wl,--gc-sections -o "$host/ipc_test.exe"
"$host/ipc_test.exe"

"${CXX:-g++}" "${flags[@]}" "$fixtures/playcounts_test.cpp" "$source/impl/playcount_store.cpp" \
    "$source/impl/playcount_worker.cpp" -o "$host/playcounts_test.exe"
"$host/playcounts_test.exe"

"${CXX:-g++}" "${flags[@]}" "$fixtures/diag_test.cpp" -o "$host/diag_test.exe"
"$host/diag_test.exe"

"${PYTHON:-python3}" -B "$fixtures/make-audio-fixtures.py" "$host/audio"
"${CC:-gcc}" -std=gnu11 -O2 -DNDEBUG=1 -c "$source/impl/resamplers/SDL_audioEX.c" -o "$host/sdl.o"
"${CXX:-g++}" -std=c++23 -O2 -DNDEBUG=1 -DWANT_MP3 -DWANT_FLAC -DWANT_WAV -I"$fixtures" \
    -I"$project/common" -c "$source/impl/source.cpp" -o "$host/source.o"
"${CXX:-g++}" "${flags[@]}" "$fixtures/source_test.cpp" "$host/source.o" "$host/sdl.o" \
    "${dsee_objects[@]}" -lm -o "$host/source_test.exe"
"$host/source_test.exe" "$host/audio"
