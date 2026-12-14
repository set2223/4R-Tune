#include "../source/appearance.hpp"
#include <cassert>
#include <cmath>

using namespace stage1;

int main() {
    static_assert(parseAppearance("", "") == Appearance{});
    static_assert(parseAppearance("sony", "off") == Appearance{true, false});
    static_assert(parseAppearance("broken", "of") == Appearance{});
    static_assert(Appearance::unpack(Appearance{true, true}.pack()) == Appearance{true, true});
    static_assert(systemGradient("") && systemGradient("true") && !systemGradient("false"));
    const auto first = borderFrame(0), next = borderFrame(3);
    assert(first == next);
    assert(std::abs(borderFrame(0.75).phase - .25f) < .00001f);
    assert(first.colors[0][2] > first.colors[0][0]);
    assert(first.colors[2][0] > first.colors[2][1]);
}
static_assert(stage1::parseAppearance("sony", "off", "off", "off") ==
    stage1::Appearance{true, false, false, false});
static_assert(stage1::parseAppearance("", "", "", "invalid").uiGradient);
static_assert(stage1::parseAppearance("", "", "", "on").uiGradient);
static_assert(!stage1::Appearance::unpack(stage1::Appearance{false, true, true, false}.pack()).uiGradient);
