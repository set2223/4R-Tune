#include "source.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>

extern "C" void dsee_test_meter(float, float) {}
#include <string>

namespace sdmc {
Result OpenFile(FsFile* file, const char* path, int) {
    file->stream = std::fopen(path, "rb");
    return file->stream ? 0 : 1;
}
}

Result fsFileRead(FsFile* file, s64 offset, void* dst, u64 size, u32, u64* got) {
    auto* stream = static_cast<std::FILE*>(file->stream);
    if (_fseeki64(stream, offset, SEEK_SET)) {
        return 1;
    }
    *got = std::fread(dst, 1, size, stream);
    return std::ferror(stream) != 0;
}

Result fsFileGetSize(FsFile* file, s64* size) {
    auto* stream = static_cast<std::FILE*>(file->stream);
    if (_fseeki64(stream, 0, SEEK_END)) {
        return 1;
    }
    *size = _ftelli64(stream);
    return *size < 0;
}

void fsFileClose(FsFile* file) {
    std::fclose(static_cast<std::FILE*>(file->stream));
    file->stream = nullptr;
}

namespace {
constexpr size_t FirstBytes = 256 * 4;
constexpr size_t BlockBytes = 2016 * 4;
constexpr DseeRequest F76{1, DseeMode_F76, DseeHeadroom_Pre3Knee};

void verify(const std::string& root, const char* name, DseeInput expected, bool eligible, bool short_file = false) {
    auto source = OpenFile((root + "/" + name).c_str());
    assert(source && source->IsOpen() && source->SetupResampler(2, 48000));
    const auto input = source->GetDseeInput();
    assert(input.codec == expected.codec && input.channels == 2 &&
           input.sample_rate == expected.sample_rate && input.bits == expected.bits);
    const auto [position, length] = source->Tell();
    assert(position == 0 && length);
    dsee_stream_reset(input, F76);
    assert(dsee_stream_delayed() == eligible);

    std::array<int16_t, BlockBytes / sizeof(int16_t)> pcm{};
    auto* bytes = reinterpret_cast<u8*>(pcm.data());
    const auto first = source->Resample(bytes, FirstBytes);
    assert(first > 0 && first <= static_cast<s64>(FirstBytes) && first % 4 == 0);
    if (short_file) {
        assert(first / 4 == (input.sample_rate == 48000 ? 31 : 34));
    }
    const auto dry = pcm;
    dsee_stream_process(pcm.data(), first / 4);
    if (!eligible) {
        assert(pcm == dry && dsee_stream_effective().state == DseeBypass);
    }
    size_t frames = first / 4;
    for (unsigned n = 0; n < 100; ++n) {
        const auto block = source->Resample(bytes, BlockBytes);
        assert(block >= 0 && block <= static_cast<s64>(BlockBytes) && block % 4 == 0);
        if (!block) {
            break;
        }
        frames += block / 4;
        dsee_stream_process(pcm.data(), block / 4);
    }
    assert(source->Resample(bytes, BlockBytes) == 0);
    if (eligible && !short_file) {
        assert(dsee_stream_effective().state == DseeActive && dsee_stream_effective().mode == 1);
    }
    assert(dsee_stream_drain(pcm.data(), 256) == (eligible ? DseeDelayFrames : 0));
    assert(source->SeekTo(0));
    dsee_stream_reset(input, F76);
    const auto again = source->Resample(bytes, FirstBytes);
    assert(again == first && std::equal(pcm.begin(), pcm.begin() + first / 2, dry.begin()));
    std::printf("decoder=%s codec=%u rate=%u bits=%u source_frames=%llu audio_frames=%zu f76=%d\n",
                name, input.codec, input.sample_rate, input.bits, static_cast<unsigned long long>(length), frames, eligible);
}
}

int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string root = argv[1];
    verify(root, "short.wav", {DseeCodec_PcmWav, 48000, 16, 2}, true, true);
    verify(root, "short44.wav", {DseeCodec_PcmWav, 44100, 16, 2}, true, true);
    verify(root, "16.flac", {DseeCodec_Flac, 44100, 16, 2}, true);
    verify(root, "tone.mp3", {DseeCodec_Mp3, 44100, 0, 2}, true);
    verify(root, "hires.flac", {DseeCodec_Flac, 96000, 24, 2}, false);
    verify(root, "24.wav", {DseeCodec_PcmWav, 48000, 24, 2}, false);
    verify(root, "float.wav", {DseeCodec_Unknown, 48000, 32, 2}, false);
    std::puts("real dr_libs decoders and SDL resampler: format switches, first/last PCM, EOF, seek-reset PASS");
}
