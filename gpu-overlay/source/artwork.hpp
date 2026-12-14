#pragma once

#include <array>
#include <cstdint>

#include "frame.hpp"

namespace stage1 {

inline constexpr unsigned BackdropSize = 32;
inline constexpr unsigned BackdropBytes = BackdropSize * BackdropSize * 4;
inline constexpr unsigned BackdropFadeMs = 140;

struct Crop {
    unsigned x, y, w, h;
};

constexpr Crop aspectFill(unsigned w, unsigned h, unsigned aspectW, unsigned aspectH) {
    if (w * aspectH > h * aspectW) {
        const unsigned width = std::max(1u, h * aspectW / aspectH);
        return {(w - width) / 2, 0, width, h};
    }
    const unsigned height = std::max(1u, w * aspectH / aspectW);
    return {0, (h - height) / 2, w, height};
}

struct ImageTarget {
    unsigned char* pixels = nullptr;
    unsigned pitch = 0, edge = 0;
    unsigned aspectW = 1, aspectH = 1;
};

inline ImageTarget imageTarget(unsigned char* pixels, CoverRegion region) {
    if (!pixels || region == CoverRegion::None)
        return {};
    constexpr unsigned pitch = CoverSize * 4;
    if (region == CoverRegion::Full)
        return {pixels, pitch, CoverSize};
    const auto i = static_cast<unsigned>(region);
    return {pixels + (i / 2) * TileSize * pitch + (i % 2) * TileSize * 4, pitch, TileSize};
}

enum class CoverOwner { None, Player, Collection };

class ArtworkAtlas {
public:
    bool select(CoverOwner owner, std::uint64_t window) {
        if (owner_ == owner && window_ == window)
            return false;
        owner_ = owner;
        window_ = window;
        ready_ = finished_ = 0;
        return true;
    }

    void clear(CoverRegion region) {
        const auto bits = coverMask(region);
        ready_ &= ~bits;
        finished_ &= ~bits;
    }

    void finish(CoverRegion region, bool valid) {
        const auto bits = coverMask(region);
        finished_ |= bits;
        if (valid)
            ready_ |= bits;
    }

    bool ready(CoverRegion region) const { return has(ready_, region); }
    bool finished(CoverRegion region) const { return has(finished_, region); }
    bool hasImages() const { return ready_ != 0; }

private:
    static bool has(unsigned mask, CoverRegion region) {
        const auto bits = coverMask(region);
        return bits && (mask & bits) == bits;
    }

    CoverOwner owner_ = CoverOwner::None;
    std::uint64_t window_ = 0;
    unsigned ready_ = 0, finished_ = 0;
};

template<class Tracks, class Probe, class Decode, class Alive>
bool autoTile(ImageTarget tile, const Tracks& tracks, Probe probe, Decode decode, Alive alive) {
    unsigned candidates[8];
    unsigned images = 0;
    for (unsigned i = 0; i < tracks.size() && i < std::size(candidates); ++i) {
        if (!alive())
            return false;
        if (probe(tracks[i]))
            candidates[images++] = i;
    }
    if (images >= 4) {
        unsigned decoded = 0;
        for (unsigned n = 0; n < images && decoded < 4 && alive(); ++n) {
            auto target = tile;
            target.edge = tile.edge / 2;
            target.pixels += (decoded / 2) * target.edge * tile.pitch + (decoded % 2) * target.edge * 4;
            if (decode(target, tracks[candidates[n]]))
                ++decoded;
        }
        if (decoded == 4)
            return alive();
    }
    for (unsigned n = 0; n < images && alive(); ++n) {
        if (decode(tile, tracks[candidates[n]]))
            return alive();
    }
    return false;
}

struct BackdropTone {
    float brightness;
    bool visible;
};

inline BackdropTone blurBackdrop(unsigned char* rgba) {
    unsigned luma = 0, alpha = 0;
    for (unsigned i = 0; i < BackdropBytes; i += 4) {
        luma += 54 * rgba[i] + 183 * rgba[i + 1] + 19 * rgba[i + 2];
        alpha += rgba[i + 3];
    }
    // Measure the cover before filtering, so edge replication cannot bias exposure.
    // Four separable 9-tap box passes reuse a single 128-byte row/column.
    std::array<unsigned char, BackdropSize * 4> line;
    constexpr int Radius = 4, Side = BackdropSize, Taps = Radius * 2 + 1;
    for (int pass = 0; pass < 4; ++pass) {
        for (int axis = 0; axis < 2; ++axis) {
            const int stride = axis ? Side * 4 : 4;
            const int pitch = axis ? 4 : Side * 4;
            for (int row = 0; row < Side; ++row) {
                auto* pixels = rgba + row * pitch;
                for (int x = 0; x < Side; ++x)
                    for (int c = 0; c < 4; ++c)
                        line[x * 4 + c] = pixels[x * stride + c];
                for (int x = 0; x < Side; ++x) {
                    for (int c = 0; c < 4; ++c) {
                        unsigned sum = 0;
                        for (int k = -Radius; k <= Radius; ++k)
                            sum += line[std::clamp(x + k, 0, Side - 1) * 4 + c];
                        pixels[x * stride + c] = (sum + Radius) / Taps;
                    }
                }
            }
        }
    }

    return {luma / float(Side * Side * 255 * 256), alpha != 0};
}

class BackdropFade {
public:
    float at(std::uint64_t now, std::uint64_t duration) const {
        const float t = now - since_ >= duration ? 1.0f : float(now - since_) / duration;
        return from_ + (to_ - from_) * (t * t * (3 - 2 * t));
    }

    void aim(float to, std::uint64_t now, std::uint64_t duration) {
        if (to != to_) {
            from_ = at(now, duration);
            to_ = to;
            since_ = now;
        }
    }

private:
    std::uint64_t since_ = 0;
    float from_ = 0, to_ = 0;
};

} // namespace stage1
