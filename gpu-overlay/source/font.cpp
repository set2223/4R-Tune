#include <cstddef>

namespace {

// The rasterizer releases its temporaries before returning. Keep the scratch
// private to one glyph and recycle the entire buffer on the next call.
struct GlyphScratch {
    unsigned char* data;
    std::size_t limit;
    std::size_t used = 0;
    bool failed = false;

    void* allocate(std::size_t bytes) {
        constexpr std::size_t mask = alignof(std::max_align_t) - 1;
        const auto offset = (used + mask) & ~mask;
        if (offset > limit || bytes > limit - offset) {
            failed = true;
            return nullptr;
        }
        used = offset + bytes;
        return data + offset;
    }
};

} // namespace

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
// The pinned rasterizer has a null check after an active-edge allocation
// assertion. Keep its allocation-failure path reachable for shared fonts.
#define STBTT_assert(condition) ((void)sizeof(condition))
#define STBTT_malloc(bytes, user) static_cast<GlyphScratch*>(user)->allocate(bytes)
#define STBTT_free(pointer, user) ((void)(pointer), (void)(user))
#include "font.hpp"

#include "renderer.hpp"
#include "startup_log.hpp"
#include "utf8.hpp"

#include <cmath>
#include <cstring>

namespace stage1 {
namespace {

unsigned bigEndian(const unsigned char* bytes, unsigned size) {
    unsigned value = 0;
    for (unsigned i = 0; i < size; ++i)
        value = (value << 8) | bytes[i];
    return value;
}

bool openFont(stbtt_fontinfo& info, const PlFontData& font) {
    constexpr unsigned Ttc = 0x74746366, OpenType = 0x4f54544f, TrueType = 0x00010000;
    const auto* bytes = static_cast<const unsigned char*>(font.address);
    if (!bytes || font.size < 12)
        return false;

    const unsigned version = bigEndian(bytes, 4);
    unsigned offset = 0;
    if (version == Ttc) {
        if (font.size < 16 || !bigEndian(bytes + 8, 4))
            return false;
        offset = bigEndian(bytes + 12, 4);
        if (offset > font.size - 12)
            return false;
    }
    const unsigned format = bigEndian(bytes + offset, 4);
    if (format != TrueType && format != OpenType)
        return false;

    const unsigned count = bigEndian(bytes + offset + 4, 2);
    if (count > (font.size - offset - 12) / 16)
        return false;
    for (unsigned i = 0; i < count; ++i) {
        const auto* table = bytes + offset + 12 + 16 * i;
        const unsigned start = bigEndian(table + 8, 4);
        const unsigned length = bigEndian(table + 12, 4);
        if (start > font.size || length > font.size - start)
            return false;
    }
    logLine("shared font type=%u bytes=%u SFNT=0x%08X offset=%u", font.type, font.size, format, offset);
    return stbtt_InitFont(&info, bytes, offset) != 0;
}

} // namespace

bool FontAtlas::initialize(Renderer& renderer) {
    if (!renderer.atlasPixels())
        return false;
    const Result rc = plInitialize(PlServiceType_User);
    logResult("plInitialize pl:u", rc);
    if (R_FAILED(rc))
        return false;
    service_ = true;

    constexpr PlSharedFontType types[] = {PlSharedFontType_Standard, PlSharedFontType_NintendoExt};
    for (unsigned i = 0; i < fonts_.size(); ++i) {
        PlFontData font{};
        const Result result = plGetSharedFontByType(&font, types[i]);
        logResult(i == 0 ? "standard shared font" : "Nintendo shared font", result);
        if (R_SUCCEEDED(result) && openFont(fonts_[i].info, font))
            fonts_[i].scale = stbtt_ScaleForPixelHeight(&fonts_[i].info, RasterSize);
    }
    if (!(fonts_[0].scale > 0) || !renderer.prepareAtlas())
        return false;
    renderer_ = &renderer;
    ++frame_;
    fallback_ = cache(lookup('?'));
    if (fallback_ < 0) {
        renderer_ = nullptr;
        return false;
    }
    constexpr int inset = (CellSize - SettingsIconSize) / 2;
    for (int i = 0; i < int(SettingsIcon::Count); ++i) {
        const int index = cellIndex(GlyphCells + i);
        auto* dst = renderer.atlasPixels() + (index / Columns * CellSize + inset) * AtlasWidth
            + index % Columns * CellSize + inset;
        for (int y = 0; y < SettingsIconSize; ++y)
            for (int x = 0; x < SettingsIconSize; ++x)
                dst[y * AtlasWidth + x] = settingsIconAlpha(SettingsIcon(i), x, y);
    }
    noteReady_ = rasterizeNote();
    return true;
}

void FontAtlas::icon(Canvas& canvas, SettingsIcon icon, float x, float y, Color color, float size) const {
    constexpr int inset = (CellSize - SettingsIconSize) / 2;
    const int index = cellIndex(GlyphCells + int(icon));
    const Rect uv{float(index % Columns * CellSize + inset) / AtlasWidth,
        float(index / Columns * CellSize + inset) / AtlasHeight,
        float(SettingsIconSize) / AtlasWidth, float(SettingsIconSize) / AtlasHeight};
    canvas.glyph({x - size / 2, y - size / 2, size, size}, uv, color);
}

bool FontAtlas::rasterizeNote() {
    auto* pixels = renderer_->atlasPixels();
    for (const int code : {0x266b, 0x266a}) {
        for (unsigned i = 0; i < fonts_.size(); ++i) {
            auto info = fonts_[i].info;
            const int index = fonts_[i].scale > 0 ? stbtt_FindGlyphIndex(&info, code) : 0;
            int x0, y0, x1, y1;
            if (!index || !stbtt_GetGlyphBox(&info, index, &x0, &y0, &x1, &y1))
                continue;
            const int dimension = std::max(x1 - x0, y1 - y0);
            if (dimension <= 0)
                continue;
            const float scale = float(NoteSize - 4) / dimension;
            stbtt_GetGlyphBitmapBox(&info, index, scale, scale, &x0, &y0, &x1, &y1);
            const int w = x1 - x0, h = y1 - y0;
            if (w <= 0 || h <= 0 || w > NoteSize - 2 || h > NoteSize - 2)
                continue;
            for (int y = 0; y < NoteSize; ++y)
                std::memset(pixels + y * AtlasWidth, 0, NoteSize);
            GlyphScratch scratch{scratch_.data(), scratch_.size()};
            info.userdata = &scratch;
            auto* dst = pixels + (NoteSize - h) / 2 * AtlasWidth + (NoteSize - w) / 2;
            stbtt_MakeGlyphBitmap(&info, dst, w, h, AtlasWidth, scale, scale, index);
            scratchPeak_ = std::max(scratchPeak_, static_cast<unsigned>(scratch.used));
            if (scratch.failed) {
                ++scratchFailures_;
                continue;
            }
            logLine("placeholder note font=%s codepoint=U+%04X glyph=%d atlas=64x64",
                i == 0 ? "Standard" : "NintendoExt", unsigned(code), index);
            return true;
        }
    }
    logLine("placeholder note unavailable in Standard and NintendoExt");
    return false;
}

void FontAtlas::note(Canvas& canvas, float x, float y, Color color, float size) const {
    if (noteReady_)
        canvas.glyph({x - size / 2, y - size / 2, size, size},
            {0, 0, float(NoteSize) / AtlasWidth, float(NoteSize) / AtlasHeight}, color);
}

FontAtlas::~FontAtlas() {
    if (service_)
        plExit();
}

void FontAtlas::beginFrame() {
    ++frame_;
    if (fallback_ >= 0)
        cells_[fallback_].lastFrame = frame_;
}

FontAtlas::Glyph FontAtlas::lookup(std::uint32_t code) const {
    for (const auto& font : fonts_) {
        if (font.scale > 0) {
            const int index = stbtt_FindGlyphIndex(&font.info, code);
            if (index)
                return {&font, index};
        }
    }
    return {&fonts_[0], stbtt_FindGlyphIndex(&fonts_[0].info, '?')};
}

int FontAtlas::advance(Glyph glyph, int size) const {
    int width = 0;
    stbtt_GetGlyphHMetrics(&glyph.font->info, glyph.index, &width, nullptr);
    return std::max(0, static_cast<int>(std::lround(width * glyph.font->scale * size / RasterSize)));
}

int FontAtlas::measure(std::string_view value, int size) const {
    if (!renderer_)
        return 0;
    int width = 0;
    for (size_t pos = 0; pos < value.size();) {
        const auto c = utf8Next(value, pos);
        pos = c.next;
        width += advance(lookup(c.codepoint < 32 ? ' ' : c.codepoint), size);
    }
    return width;
}

int FontAtlas::cache(Glyph glyph) {
    const auto key = static_cast<std::uint32_t>(glyph.index + 1) | (glyph.font == &fonts_[0] ? 0 : 0x80000000);
    unsigned oldest = 0;
    for (unsigned i = 0; i < cells_.size(); ++i) {
        auto& cell = cells_[i];
        if (cell.code == key) {
            cell.lastFrame = frame_;
            return static_cast<int>(i);
        }
        if (cell.lastFrame < cells_[oldest].lastFrame)
            oldest = i;
    }

    int x0, y0, x1, y1;
    const float scale = glyph.font->scale;
    stbtt_GetGlyphBitmapBox(&glyph.font->info, glyph.index, scale, scale, &x0, &y0, &x1, &y1);
    const int w = std::min(x1 - x0, CellSize - 2), h = std::min(y1 - y0, CellSize - 2);
    if (w <= 0 || h <= 0)
        return EmptyGlyph;
    auto& cell = cells_[oldest];
    if (cell.lastFrame == frame_)
        return GlyphFailure;

    unsigned char bitmap[CellSize * CellSize]{};
    GlyphScratch scratch{scratch_.data(), scratch_.size()};
    auto info = glyph.font->info;
    info.userdata = &scratch;
    stbtt_MakeGlyphBitmap(&info, bitmap + CellSize + 1, w, h, CellSize, scale, scale, glyph.index);
    scratchPeak_ = std::max(scratchPeak_, static_cast<unsigned>(scratch.used));
    if (scratch.failed) {
        ++scratchFailures_;
        return GlyphFailure;
    }
    if (!renderer_->prepareAtlas())
        return GlyphFailure;
    const int slot = cellIndex(oldest);
    auto* dst = renderer_->atlasPixels() + (slot / Columns) * CellSize * AtlasWidth
        + (slot % Columns) * CellSize;
    for (int i = 0; i < CellSize; ++i)
        std::memcpy(dst + i * AtlasWidth, bitmap + i * CellSize, CellSize);
    cell = {key, frame_, x0, y0, w, h};
    return static_cast<int>(oldest);
}

void FontAtlas::paint(Canvas& canvas, std::uint32_t code, Glyph glyph, int x, int baseline,
    int left, int right, int size, Color color, float shadow) {
    if (code == ' ' || x >= right || x + size < left)
        return;
    int index = cache(glyph);
    if (index == EmptyGlyph)
        return;
    if (index == GlyphFailure) {
        ++glyphFailures_;
        index = fallback_;
    }

    const auto& cell = cells_[index];
    const float scale = static_cast<float>(size) / RasterSize;
    const int px = x + std::lround((cell.x - 1) * scale);
    // Keep a single texel-to-pixel scale on Y. Rounding the padded origin
    // and height independently made the baseline depend on glyph height.
    const float py = baseline + (cell.y - 1) * scale;
    const int w = std::max(1l, std::lround((cell.w + 2) * scale));
    const float h = (cell.h + 2) * scale;
    const int lo = std::max(px, left), hi = std::min(px + w, right);
    if (hi <= lo)
        return;

    const float texelsPerPixel = static_cast<float>(cell.w + 2) / w;
    const int slot = cellIndex(index);
    const Rect uv{
        (slot % Columns * CellSize + (lo - px) * texelsPerPixel) / AtlasWidth,
        (slot / Columns * CellSize) / static_cast<float>(AtlasHeight),
        (hi - lo) * texelsPerPixel / AtlasWidth,
        (cell.h + 2) / static_cast<float>(AtlasHeight)
    };
    canvas.glyph({float(lo), py, float(hi - lo), h}, uv, color, shadow);
}

#ifdef STAGE1_AUDIT_UI_TEXT
void auditUiText(std::string_view value, int width, int size, int scroll, unsigned glyphLimit, int measured,
    int x, int baseline);
#endif

void FontAtlas::text(Canvas& canvas, std::string_view value, int x, int baseline, int width, int size,
    Color color, TextAlign align, int scroll, unsigned glyphLimit, float shadow, int measuredWidth) {
    if (!renderer_ || width <= 0)
        return;
    const int textWidth = measuredWidth >= 0 ? measuredWidth : measure(value, size);
#ifdef STAGE1_AUDIT_UI_TEXT
    auditUiText(value, width, size, scroll, glyphLimit, textWidth, x, baseline);
#endif
    const bool truncated = textWidth > width;
    const bool marquee = truncated && scroll > 0;
    const int ellipsis = truncated && !marquee ? advance(lookup(0x2026), size) : 0;
    int pen = x;
    if (!truncated) {
        if (align == TextAlign::Center)
            pen += (width - textWidth) / 2;
        else if (align == TextAlign::Right)
            pen += width - textWidth;
    } else if (marquee) {
        pen -= std::min(scroll, textWidth - width);
    }

    unsigned glyphs = 0;
    for (size_t pos = 0; pos < value.size() && pen < x + width;) {
        const auto c = utf8Next(value, pos);
        pos = c.next;
        const auto code = c.codepoint < 32 ? static_cast<std::uint32_t>(' ') : c.codepoint;
        const auto glyph = lookup(code);
        const int step = advance(glyph, size);
        // Repeated narrow glyphs and combining marks can fit many more quads
        // than a typical title. Reserve the last glyph for the ellipsis.
        const bool visible = code != ' ' && pen + size >= x;
        if ((visible && ++glyphs == glyphLimit && pos < value.size()) ||
            (truncated && !marquee && pen + step + ellipsis > x + width)) {
            paint(canvas, 0x2026, lookup(0x2026), pen, baseline, x, x + width, size, color, shadow);
            break;
        }
        paint(canvas, code, glyph, pen, baseline, x, x + width, size, color, shadow);
        pen += step;
    }
}

} // namespace stage1
