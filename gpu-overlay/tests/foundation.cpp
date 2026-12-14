#include "../source/frame.hpp"
#include "../source/utf8.hpp"

#include <cassert>

using namespace stage1;

constexpr bool utf8Boundaries() {
    const char* text = "Я…あ";
    const auto cyrillic = utf8Next(text, 0);
    const auto ellipsis = utf8Next(text, cyrillic.next);
    const auto japanese = utf8Next(text, ellipsis.next);
    return cyrillic.codepoint == 0x42f && cyrillic.next == 2
        && ellipsis.codepoint == 0x2026 && ellipsis.next == 5
        && japanese.codepoint == 0x3042 && japanese.next == 8;
}
static_assert(utf8Boundaries());
static_assert(utf8Next("\xF0\x9F", 0).codepoint == 0xfffd);
static_assert(utf8Next("\xC0\xAF", 0).next == 1);
static_assert(utf8Next("\xED\xA0\x80", 0).codepoint == 0xfffd);
static_assert(utf8Next("\xF4\x90\x80\x80", 0).codepoint == 0xfffd);
static_assert(utf8Next("", 0).next == 0);
static_assert(frameOffset(0) + FrameStride == frameOffset(1));
static_assert(CommandBytes + sizeof(Quad) * MaxQuads <= FrameStride);

int main() {
    Quad quads[1]{};
    Canvas canvas(quads, 1);
    canvas.box({20, 20, 30, 30}, rgba(0xffffff), 4);
    canvas.box({0, 0, 20, 20}, rgba(0xffffff));
    assert(canvas.size() == 1);
    assert(quads[0].rect.x == 20 && quads[0].style.x == 4);
}
