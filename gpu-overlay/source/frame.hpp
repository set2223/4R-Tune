#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace stage1 {

inline constexpr int CanvasWidth = 1280;
inline constexpr int CanvasHeight = 720;
inline constexpr int PanelWidth = 448;
inline constexpr int PanelHeight = CanvasHeight;
inline constexpr int AtlasWidth = 512;
inline constexpr int AtlasHeight = 256;
inline constexpr int CoverSize = 256;
inline constexpr int TileSize = CoverSize / 2;

using Color = std::uint32_t;

constexpr Color rgba(unsigned rgb, unsigned alpha = 255) {
    return ((rgb >> 16) & 255) | (rgb & 0xff00) | ((rgb & 255) << 16) | (alpha << 24);
}

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
};

inline constexpr Rect Panel{8, 8, 432, 704};
inline constexpr float PanelRadius = 17;
inline constexpr unsigned PanelOpacity = 255;
inline constexpr Color LatitudeFallback = rgba(0x171e2a);
inline constexpr float FocusStroke = 3.25f;

struct Point {
    float x, y;
};

enum class Shape { Box, Ring, Glyph, Cover, Line, Triangle, Backdrop, DseeIcon, SystemBorder, LatitudePanel };
enum class CoverRegion : unsigned { TopLeft, TopRight, BottomLeft, BottomRight, Full, None };

constexpr unsigned coverMask(CoverRegion region) {
    const auto i = static_cast<unsigned>(region);
    return i < 4 ? 1u << i : region == CoverRegion::Full ? 0xfu : 0;
}

constexpr Rect coverUv(CoverRegion region) {
    if (region == CoverRegion::Full)
        return {0, 0, 1, 1};
    const auto i = static_cast<unsigned>(region);
    // Keep bilinear taps inside each quadrant, including at the rounded edges.
    constexpr float inset = 0.5f / CoverSize, span = 0.5f - 2 * inset;
    return {inset + 0.5f * (i % 2), inset + 0.5f * (i / 2), span, span};
}

struct Quad {
    Rect rect;
    Rect data;
    Rect style;
    Color low, high;
};
static_assert(sizeof(Quad) == 56 && offsetof(Quad, data) == 16 && offsetof(Quad, style) == 32
    && offsetof(Quad, low) == 48 && offsetof(Quad, high) == 52);

inline constexpr unsigned MaxQuads = 768;
inline constexpr unsigned CommandBytes = 16 * 1024;
inline constexpr unsigned VertexStride = (sizeof(Quad) * MaxQuads + 4095) & ~4095u;
inline constexpr unsigned FrameStride = CommandBytes + VertexStride;
constexpr unsigned frameOffset(unsigned slot) { return slot * FrameStride; }
constexpr unsigned commandOffset(unsigned slot) { return slot * CommandBytes; }
constexpr unsigned vertexOffset(unsigned slot) { return slot * VertexStride; }

class Canvas {
public:
    Canvas(Quad* quads, unsigned capacity) : quads_(quads), capacity_(capacity) {}
    unsigned size() const { return size_; }
    bool overflowed() const { return overflowed_; }

    void box(Rect rect, Color color, float radius = 0) {
        gradient(rect, color, color, radius);
    }

    void gradient(Rect rect, Color low, Color high, float radius = 0) {
        add(Shape::Box, rect, {}, {radius}, low, high);
    }

    void sliderFill(Rect rect) {
        constexpr float bloom = 10;
        add(Shape::Box, {rect.x, rect.y - bloom, rect.w, rect.h + 2 * bloom},
            {1, rect.h, bloom}, {rect.h / 2}, rgba(0x00e5ff), rgba(0xe040fb));
    }

    void sliderThumb(float x, float y) {
        constexpr float radius = 7, bloom = 10, edge = radius + bloom;
        add(Shape::Box, {x - edge, y - edge, edge * 2, edge * 2},
            {2, radius, bloom}, {}, rgba(0xffffff), rgba(0xffffff));
    }

    void wheelFill(Rect rect, float radius, unsigned alpha = 255) {
        add(Shape::Box, rect, {3}, {radius}, rgba(0xffffff, alpha), rgba(0xffffff, alpha));
    }

    void ring(Rect rect, float radius, float width, Color low, Color high, float glow = 0,
        float phase = -1, float dash = 0, bool inset = false) {
        if (appearanceBorders && width == FocusStroke && dash == 0) {
            add(Shape::SystemBorder, rect, {systemGradient ? 1.f : 0.f}, {radius, width, glow},
                rgba(0x72bdff), high);
            return;
        }
        add(Shape::Ring, rect, {phase, dash, inset ? 1.0f : 0.0f}, {radius, width, glow}, low, high);
    }

    void latitudePanel() {
        add(Shape::LatitudePanel, Panel, {}, {PanelRadius}, LatitudeFallback, LatitudeFallback);
    }

    void backdrop(Rect rect, Color low, Color high, float radius, float fade, float brightness, bool player = false) {
        add(Shape::Backdrop, rect, {fade, brightness, player ? 1.0f : 0.0f}, {radius}, low, high);
    }

    void dseeIcon(Rect rect, Color low, Color high, float phase) {
        add(Shape::DseeIcon, rect, {phase}, {}, low, high);
    }

    void glyph(Rect rect, Rect uv, Color color, float shadow = 0) {
        add(Shape::Glyph, rect, uv, {shadow}, color, color);
    }

    void cover(Rect rect, float radius, CoverRegion region = CoverRegion::Full, float opacity = 1.f) {
        coverSamples |= coverMask(region);
        add(Shape::Cover, rect, coverUv(region), {radius, opacity}, 0xffffffff, 0xffffffff);
    }

    void line(Point a, Point b, float width, Color color) {
        const float pad = width * 0.5f + 1;
        add(Shape::Line,
            {std::min(a.x, b.x) - pad, std::min(a.y, b.y) - pad,
             std::max(a.x, b.x) - std::min(a.x, b.x) + pad * 2,
             std::max(a.y, b.y) - std::min(a.y, b.y) + pad * 2},
            {a.x, a.y, b.x, b.y}, {width}, color, color);
    }

    void triangle(Point a, Point b, Point c, Color color) {
        const float x = std::min({a.x, b.x, c.x}), y = std::min({a.y, b.y, c.y});
        add(Shape::Triangle,
            {x - 1, y - 1, std::max({a.x, b.x, c.x}) - x + 2, std::max({a.y, b.y, c.y}) - y + 2},
            {a.x, a.y, b.x, b.y}, {c.x, c.y}, color, color);
    }

private:
    void add(Shape shape, Rect rect, Rect data, Rect style, Color low, Color high) {
        if (rect.w <= 0 || rect.h <= 0)
            return;
        if (size_ >= capacity_) {
            overflowed_ = true;
            return;
        }
        style.h = static_cast<float>(shape);
        usesBackdrop |= shape == Shape::Backdrop;
        quads_[size_++] = {rect, data, style, low, high};
    }

public:
    unsigned coverSamples = 0;
    bool usesBackdrop = false;
    bool appearanceBorders = false, systemGradient = false;
    bool uiGradient = true;
    Color activeAccent = rgba(0x2de2ff);

private:
    Quad* quads_;
    unsigned capacity_, size_ = 0;
    bool overflowed_ = false;
};

} // namespace stage1
