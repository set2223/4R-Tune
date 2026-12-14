#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "frame.hpp"
#include "settings_icons.hpp"
#include <stb_truetype.h>

namespace stage1 {

class Renderer;
enum class TextAlign { Left, Center, Right };

class FontAtlas {
public:
    static constexpr unsigned ScratchLimit = 40 * 1024;
    ~FontAtlas();
    bool initialize(Renderer& renderer);
    void beginFrame();
    int measure(std::string_view text, int size) const;
    unsigned scratchPeak() const { return scratchPeak_; }
    unsigned scratchFailures() const { return scratchFailures_; }
    unsigned glyphFailures() const { return glyphFailures_; }
    void icon(Canvas& canvas, SettingsIcon icon, float x, float y, Color color, float size = SettingsIconSize) const;
    void note(Canvas& canvas, float x, float y, Color color, float size = 24) const;
    void text(Canvas& canvas, std::string_view text, int x, int baseline, int width, int size,
        Color color, TextAlign align = TextAlign::Left, int scroll = 0, unsigned glyphLimit = ~0u,
        float shadow = 0, int measuredWidth = -1);

private:
    static constexpr int CellSize = 32;
    static constexpr int RasterSize = 26;
    static constexpr int EmptyGlyph = -1, GlyphFailure = -2;
    static constexpr int Columns = AtlasWidth / CellSize;
    static constexpr int NoteSize = 2 * CellSize;
    static constexpr int GlyphCells = Columns * (AtlasHeight / CellSize) - 4 - int(SettingsIcon::Count);
    // The top-left 2x2 cells form one contiguous 64x64 image.
    static constexpr int cellIndex(int index) {
        return index + (index < Columns - 2 ? 2 : 4);
    }
    struct Font {
        stbtt_fontinfo info{};
        float scale = 0;
    };
    struct Glyph {
        const Font* font;
        int index;
    };
    struct Cell {
        std::uint32_t code = 0;
        std::uint32_t lastFrame = 0;
        int x = 0, y = 0, w = 0, h = 0;
    };

    Glyph lookup(std::uint32_t code) const;
    bool rasterizeNote();
    int advance(Glyph glyph, int size) const;
    int cache(Glyph glyph);
    void paint(Canvas& canvas, std::uint32_t code, Glyph glyph, int x, int baseline,
        int left, int right, int size, Color color, float shadow);

    std::array<Font, 2> fonts_{};
    std::array<Cell, GlyphCells> cells_{};
    // FontAtlas lives on the loader's main stack for the entire UI session.
    alignas(std::max_align_t) std::array<unsigned char, ScratchLimit> scratch_;
    Renderer* renderer_ = nullptr;
    std::uint32_t frame_ = 0;
    int fallback_ = GlyphFailure;
    unsigned scratchPeak_ = 0, scratchFailures_ = 0, glyphFailures_ = 0;
    bool service_ = false;
    bool noteReady_ = false;
};

} // namespace stage1
