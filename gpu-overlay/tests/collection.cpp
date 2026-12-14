#include <cassert>
#include <span>
#include "../source/artwork.hpp"
#include "../source/collection.hpp"
#include "../source/playback.hpp"

using namespace stage1;

int main() {
    static_assert(gridMove(0, 2, 0, 1) == 1 && gridMove(1, 2, 0, 1) == 1);
    static_assert(gridMove(3, 5, 1, 0) == 4 && gridMove(4, 5, 0, 1) == 4);
    static_assert(gridMove(4, 5, -1, 0) == 2);
    static_assert(gridFirst(4, 0, 5) == 2 && gridFirst(0, 2, 5) == 0);
    static_assert(gridFirst(64, 0, 66) == 62 && gridFirst(4, 62, 5) == 2);
    static_assert(coverMask(CoverRegion::Full) == 15 && coverMask(CoverRegion::BottomRight) == 8);
    constexpr auto uv = coverUv(CoverRegion::BottomRight);
    static_assert(uv.x > 0.5f && uv.y > 0.5f && uv.x + uv.w < 1 && uv.y + uv.h < 1);

    ArtworkAtlas atlas;
    assert(atlas.select(CoverOwner::Collection, 1));
    atlas.finish(CoverRegion::BottomRight, true);
    assert(atlas.ready(CoverRegion::BottomRight) && !atlas.ready(CoverRegion::Full));
    assert(!atlas.select(CoverOwner::Collection, 1));
    assert(atlas.select(CoverOwner::Collection, 2));
    assert(!atlas.ready(CoverRegion::BottomRight));
    assert(atlas.select(CoverOwner::Player, 0));
    atlas.finish(CoverRegion::Full, true);
    assert(atlas.ready(CoverRegion::Full));
    assert(atlas.select(CoverOwner::Collection, 2));
    assert(!atlas.ready(CoverRegion::BottomRight));
    Generation generation;
    generation.set(11);
    assert(generation.current(11));
    generation.set(0);
    assert(!generation.current(11));
    generation.set(12);
    assert(!generation.current(11) && generation.current(12));

    std::array<unsigned char, CoverSize * CoverSize * 4> pixels;
    pixels.fill(99);
    const auto tile = imageTarget(pixels.data(), CoverRegion::TopRight);
    std::array<unsigned, 8> decodeSizes{};
    unsigned calls = 0, reject = 0;
    const auto decode = [&](ImageTarget dst, unsigned sample) {
        decodeSizes[calls++] = dst.edge;
        if (sample == reject)
            return false;
        for (unsigned y = 0; y < dst.edge; ++y) {
            for (unsigned x = 0; x < dst.edge; ++x) {
                const auto phase = ((x * 128 / dst.edge) ^ (y * 128 / dst.edge)) & 1;
                std::fill_n(dst.pixels + y * dst.pitch + 4 * x, 4, sample + phase);
            }
        }
        return true;
    };
    const auto probe = [](unsigned sample) { return sample != 0; };
    const auto pixel = [&](unsigned x, unsigned y) { return tile.pixels[y * tile.pitch + x * 4]; };
    const auto alive = [] { return true; };
    const std::array samples{0u, 10u, 0u, 20u, 30u, 0u, 40u, 50u};
    assert(autoTile(tile, samples, probe, decode, alive));
    assert(calls == 4 && decodeSizes[0] == 64 && decodeSizes[3] == 64);
    assert(pixel(10, 10) == 10 && pixel(70, 10) == 20 && pixel(10, 70) == 30 && pixel(70, 70) == 40);
    assert(pixels[0] == 99 && pixels[128 * tile.pitch] == 99);
    for (unsigned n = 0; n <= 3; ++n) {
        std::array<unsigned, 8> partial{};
        for (unsigned i = 0; i < n; ++i)
            partial[i] = 55 + i;
        calls = 0;
        assert(autoTile(tile, partial, probe, decode, alive) == bool(n));
        if (n) {
            assert(calls == 1 && decodeSizes[0] == 128);
            assert(pixel(0, 0) == 55 && pixel(1, 0) == 56 && pixel(127, 127) == 55 && pixel(66, 5) == 56);
        }
    }
    calls = 0;
    reject = 20; // Header was acceptable, but the candidate became unreadable.
    assert(autoTile(tile, samples, probe, decode, alive));
    assert(calls == 5 && decodeSizes[0] == 64 && decodeSizes[4] == 64);
    assert(pixel(10, 10) == 10 && pixel(70, 10) == 30 && pixel(10, 70) == 40 && pixel(70, 70) == 50);
    calls = 0;
    assert(autoTile(tile, std::span(samples).first(7), probe, decode, alive));
    assert(calls == 5 && decodeSizes[4] == 128);
    assert(pixel(0, 0) == 10 && pixel(1, 0) == 11);
    unsigned iterations = 0;
    assert(!autoTile(tile, samples, probe, decode, [&] { return ++iterations <= 3; }));
}
