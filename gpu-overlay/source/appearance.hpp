#pragma once


#include <array>
#include <cmath>
#include <string_view>

namespace stage1 {

struct Appearance {
    bool sony = false;
    bool gradient = true;
    bool windowBorder = true;
    bool uiGradient = true;
    constexpr bool operator==(const Appearance&) const = default;
    constexpr unsigned pack() const {
        return 1u + unsigned(sony) + 2u * unsigned(gradient) + 4u * unsigned(!windowBorder)
            + 8u * unsigned(!uiGradient);
    }
    static constexpr Appearance unpack(unsigned value) {
        const auto bits = value - 1;
        return {bool(bits & 1), bool(bits & 2), !(bits & 4), !(bits & 8)};
    }
};

constexpr std::string_view themeLabel(bool sony) {
    return sony ? "Sony Player" : "Latitude";
}

constexpr Appearance parseAppearance(std::string_view theme, std::string_view gradient,
    std::string_view windowBorder = {}, std::string_view uiGradient = {}) {
    return {theme == "sony", gradient != "off", windowBorder != "off", uiGradient != "off"};
}

constexpr bool systemGradient(std::string_view value) {
    return value != "false";
}

struct AppearanceSystem {
    bool gradient = true;
};

struct alignas(16) BorderFrame {
    std::array<std::array<float, 4>, 4> colors{};
    float phase = 0;
    float padding[3]{};
    constexpr bool operator==(const BorderFrame&) const = default;
};
static_assert(sizeof(BorderFrame) == 80);

inline BorderFrame borderFrame(double seconds) {
    BorderFrame frame;
    // The standalone palette is also used by the playback focus and progress bar.
    frame.colors = {{{0.27f, 0.53f, 1.f, 0.f}, {0.35f, 0.69f, 0.95f, 0.f},
        {0.80f, 0.40f, 0.91f, 0.f}, {0.62f, 0.47f, 1.f, 0.f}}};
    const double turns = seconds / 3.0;
    frame.phase = static_cast<float>(turns - std::floor(turns));
    return frame;
}

Appearance readAppearance();
AppearanceSystem readAppearanceSystem();

} // namespace stage1
