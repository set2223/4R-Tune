#pragma once

#include "artwork.hpp"
#include "media_tags.hpp"

namespace stage1 {

enum class CoverStatus { Ok, Open, Parse, Oom, Decode, Cancel };

enum class CoverFormat { Jpeg, ProgressiveDc, Png };

struct CoverDecodeInfo {
    CoverFormat format;
    unsigned width, height, scaleDenom = 1;
};

struct ProgressiveScratch {
    alignas(std::max_align_t) unsigned char storage[18 * 1024];
};

// Project at most two views directly from the decoder row into premultiplied RGBA8.
// Two empty targets validate the JPEG/PNG header and dimension/scratch limits
// before a collage requests any pixel decode.
CoverStatus decodeCover(Reader file, Span range, ImageTarget cover, ImageTarget backdrop,
    const Generation& latest, std::uint64_t generation, unsigned& decoderPeak, ProgressiveScratch& scratch,
    CoverDecodeInfo* info = nullptr);

inline constexpr unsigned JpegScratchLimit = 256 * 1024;
inline constexpr unsigned PngScratchLimit = 192 * 1024;

} // namespace stage1
