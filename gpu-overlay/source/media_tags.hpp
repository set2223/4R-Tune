#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include "playback.hpp"

namespace stage1 {

enum class Codec { Unknown, Mp3, Flac, Wav };
Codec codecFromPath(std::string_view path);
const char* codecName(Codec codec);

inline constexpr unsigned CoverInputLimit = 8 * 1024 * 1024;
inline constexpr unsigned ImageLimit = 4096;

struct Span {
    std::uint64_t offset = 0, size = 0;
    bool contains(std::uint64_t start, std::uint64_t count) const {
        return start >= offset && start - offset <= size && count <= size - (start - offset);
    }
};

struct Reader {
    void* context;
    std::uint64_t size;
    bool (*readAt)(void*, std::uint64_t, void*, std::size_t);
    const Generation* latest = nullptr;
    std::uint64_t generation = 0;

    bool read(std::uint64_t offset, void* out, std::size_t bytes) const {
        return live() && Span{0, size}.contains(offset, bytes)
            && (!bytes || readAt(context, offset, out, bytes)) && live();
    }

    bool live() const { return !latest || latest->current(generation); }
};

class Base64Range {
public:
    Base64Range(Reader source, Span range);
    Reader reader() { return {this, decodedSize_, read, source_.latest, source_.generation}; }

private:
    static bool read(void* context, std::uint64_t offset, void* out, std::size_t bytes);
    Reader source_;
    Span encoded_;
    std::uint64_t decodedSize_ = 0;
};

struct PictureRef {
    Span payload;
    Span encoded{};
    bool unsynced = false;

    // Recreate any streaming adapter over the original file for this decode.
    bool withReader(Reader file, void* context, bool (*read)(void*, Reader, Span)) const;
};

struct PictureVisitor {
    void* context = nullptr;
    void (*visit)(void*, PictureRef, unsigned type) = nullptr;
};

using TagText = std::array<char, 256>;

struct Metadata {
    TagText title{}, artist{}, album{};
    std::uint64_t frames = 0, audioBytes = 0;
    unsigned rate = 0, bits = 0, channels = 0, kbps = 0;
    bool average = false, linear = false;
};

Metadata readMetadata(Reader file, Codec codec, std::uint32_t sourceFrames = 0, unsigned sourceRate = 0,
                      PictureVisitor visitor = {});
unsigned averageKbps(std::uint64_t audioBytes, unsigned sampleRate, std::uint64_t frames);

} // namespace stage1
