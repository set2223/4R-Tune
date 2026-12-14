#include <array>
#include <cassert>
#include <cmath>
#include "../source/artwork.hpp"

using namespace stage1;

int main() {
    constexpr auto square = aspectFill(4000, 2000, 1, 1);
    static_assert(square.x == 1000 && square.y == 0 && square.w == 2000 && square.h == 2000);
    constexpr auto tall = aspectFill(256, 256, 432, 704);
    static_assert(tall.x == 49 && tall.w == 157 && tall.h == 256);
    constexpr auto portrait = aspectFill(1800, 3600, 432, 704);
    static_assert(portrait.w == 1800 && portrait.h == 2933);
    static_assert(aspectFill(1, 4096, 432, 704).h >= 1);

    std::array<unsigned char, BackdropBytes> pixels{};
    for (unsigned y = 0; y < BackdropSize; ++y) {
        for (unsigned x = 0; x < BackdropSize; ++x) {
            auto* out = pixels.data() + (y * BackdropSize + x) * 4;
            out[x < 16 ? 0 : 2] = y < 16 ? 208 : 36;
            out[3] = 255;
        }
    }
    const auto tone = blurBackdrop(pixels.data());
    assert(tone.visible && tone.brightness > 0 && tone.brightness < 0.3f);
    assert(pixels[0] == 208 && pixels[31 * 4 + 2] == 208);
    assert(pixels[16 * 4] > 0 && pixels[16 * 4 + 2] > 0);
    assert(pixels[31 * 32 * 4] == 36);
    // A hard edge diffuses past the previous three-pass filter's support.
    for (unsigned i = 0; i < BackdropSize * BackdropSize; ++i) {
        pixels[i * 4] = pixels[i * 4 + 1] = pixels[i * 4 + 2] = i % BackdropSize >= 16 ? 255 : 0;
        pixels[i * 4 + 3] = 255;
    }
    assert(blurBackdrop(pixels.data()).brightness == 0.5f);
    assert(pixels[6 * 4] > 0 && pixels[25 * 4] < 255);
    for (unsigned i = 3; i < BackdropBytes; i += 4)
        assert(pixels[i] == 255); // Clamp-to-edge preserves opaque borders.
    pixels.fill(0);
    assert(!blurBackdrop(pixels.data()).visible);

    BackdropFade fade;
    fade.aim(1, 10, 100);
    assert(fade.at(10, 100) == 0 && fade.at(110, 100) == 1);
    assert(std::abs(fade.at(60, 100) - 0.5f) < 1e-6f);
    fade.aim(0, 60, 100);
    assert(fade.at(60, 100) == 0.5f && fade.at(160, 100) == 0);
}
