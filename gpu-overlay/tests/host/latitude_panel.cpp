#include "../../source/frame.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>

using namespace stage1;

namespace {

using std::clamp;
struct vec3 { float r, g, b; };
struct vec4 { vec3 rgb; float a; };
vec3 operator*(vec3 color, float scale) {
    return {color.r * scale, color.g * scale, color.b * scale};
}

#include "../../shaders/latitude_pixel.glsl"

} // namespace

int main() {
    static_assert(LatitudeFallback == rgba(0x171e2a));
    constexpr vec3 dark{0x17 / 255.f, 0x1e / 255.f, 0x2a / 255.f};
    constexpr float opacity = 220.f / 255.f;
    const auto interior = latitudePixel(dark, -1.f);
    const auto edge = latitudePixel(dark, 0.f);
    const auto outside = latitudePixel(dark, 1.f);
    assert(interior.a == opacity && edge.a > 0.f && edge.a < opacity && outside.a == 0.f);
    for (const auto& pixel : {interior, edge, outside}) {
        assert(pixel.rgb.r == dark.r * pixel.a);
        assert(pixel.rgb.g == dark.g * pixel.a);
        assert(pixel.rgb.b == dark.b * pixel.a);
    }
    std::puts("Latitude panel: dark fill, translucent interior, antialiased edge and premultiplied RGB PASS");
}
