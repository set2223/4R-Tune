#include <cassert>
#include <cmath>
#include "../source/frame.hpp"

using namespace stage1;

int main() {
    const double a = PanelOpacity / 255.0;
    assert(PanelOpacity == 255);
    assert(FocusStroke >= 3 && FocusStroke <= 3.5f);
    for (double panelCoverage : {0.0, 0.5, 1.0}) {
        const double panelAlpha = panelCoverage * a;
        const double panelRgb = 0.125 * panelAlpha;
        for (double contentAlpha : {0.0, 128 / 255.0, 1.0}) {
            // Content stays inside the frame. Only the panel has edge coverage.
            if (panelCoverage != 1.0 && contentAlpha != 0.0)
                continue;
            const double alpha = contentAlpha + panelAlpha * (1 - contentAlpha);
            const double rgb = contentAlpha + panelRgb * (1 - contentAlpha);
            assert(rgb <= alpha && alpha >= panelAlpha);
            const double dark = rgb + 0.1 * (1 - alpha), light = rgb + 0.9 * (1 - alpha);
            assert(std::abs((light - dark) / 0.8 - (1 - panelAlpha) * (1 - contentAlpha)) < 1e-12);
            if (contentAlpha == 1.0)
                assert(alpha == 1.0 && dark == 1.0 && light == 1.0);
            if (panelCoverage == 0.0)
                assert(alpha == 0.0 && rgb == 0.0);
        }
    }
    Quad quads[8]{};
    Canvas canvas(quads, 8);
    canvas.backdrop(Panel, rgba(0x24283a, PanelOpacity), rgba(0x10141c, PanelOpacity), PanelRadius, 1, 0.5);
    canvas.cover({124, 107, 200, 200}, 14);
    assert(canvas.size() == 2);
    assert((quads[0].low >> 24) == PanelOpacity && (quads[0].high >> 24) == PanelOpacity);
    assert((quads[1].low >> 24) == 255);
    assert(Panel.x > 0 && Panel.x + Panel.w < PanelWidth);
}
