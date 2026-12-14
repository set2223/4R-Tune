#include "overlay_ui.hpp"
#include "frequent.hpp"
#include "cover_fade.hpp"
#include "playlist_keyboard.hpp"
#include "startup_log.hpp"
#include "ui_metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cinttypes>
#include <cstdio>
#include <type_traits>

namespace stage1 {

#ifdef STAGE1_AUDIT_UI_TEXT
void auditUiHints(int width, int slot);
#endif

namespace {

constexpr Color White = rgba(0xf4f6fa);
constexpr Color Secondary = rgba(0xc8d1df);
constexpr Color Muted = rgba(0xb5c0d0);
constexpr Color Accent = rgba(0x29b6f6);
constexpr Color Gold = rgba(0xf5d486);
constexpr Color Magenta = rgba(0xe040fb), Cyan = rgba(0x2de2ff);
constexpr Color Rule = rgba(0xffffff, 32);
constexpr Color CoverEdge = rgba(0xbfc4cf, 43);
constexpr Color CoverPlaceholder = rgba(0x10131c, 194);
constexpr Color Card = rgba(0x363b48);
constexpr unsigned ShadowInk = 0x101019;
constexpr int Left = ContentLeft, Width = ContentWidth;

using FolderCaption = std::array<char, 3 * FS_MAX_PATH>;

std::string_view folderCaption(std::string_view path, FolderCaption& storage, FontAtlas& font) {
    if (path.size() <= 1) {
        constexpr std::string_view rootLabel = "SD /";
        std::ranges::copy(rootLabel, storage.begin());
        return {storage.data(), rootLabel.size()};
    }
    char* out = storage.data();
    for (char c : path.substr(1)) {
        if (c == '/')
            *out++ = ' ';
        *out++ = c;
        if (c == '/')
            *out++ = ' ';
    }
    std::string_view label(storage.data(), out - storage.data());
    if (font.measure(label, FilesPathSize) <= FilesPathWidth)
        return label;

    constexpr std::string_view dots = "...", prefix = ".../";
    const int limit = FilesPathWidth - font.measure(dots, FilesPathSize);
    const int componentLimit = FilesPathWidth - font.measure(prefix, FilesPathSize);
    size_t slash = path.size(), suffix = path.size();
    int width = 0;
    for (size_t end = path.size(); end;) {
        size_t start = end - 1;
        while (start && (static_cast<unsigned char>(path[start]) & 0xc0) == 0x80)
            --start;
        width += font.measure(path.substr(start, end - start), FilesPathSize);
        if (width > limit)
            break;
        if (path[start] == '/')
            slash = start;
        else if (width <= componentLimit)
            suffix = start;
        end = start;
    }
    const bool wholeComponents = slash != path.size();
    out = std::ranges::copy(wholeComponents ? dots : prefix, storage.begin()).out;
    out = std::ranges::copy(path.substr(wholeComponents ? slash : suffix), out).out;
    return {storage.data(), size_t(out - storage.data())};
}

struct Painter {
    Canvas& c;
    FontAtlas& font;
    float phase;
    UiLanguage language;

    int measureHint(std::string_view value, int size) { return font.measure(value, size); }
    int measureHint(TextId id, int size) { return measureHint(stage1::text(language, id), size); }
    HitMap* hits = nullptr;
    Hit pressed{};
    float shadow = 0;

    void target(Rect bounds, HitKind kind, unsigned index = 0, float radius = 7) {
        if (hits)
            hits->add(bounds, kind, index);
        if (pressed.kind == kind && pressed.index == index && pressed.x == int(bounds.x) &&
            pressed.y == int(bounds.y))
            c.ring(bounds, radius, 1.5f, White, Cyan, 2);
    }

    void text(std::string_view text, int x, int baseline, int w, int size, Color color = White,
        TextAlign alignment = TextAlign::Left, int scroll = 0, unsigned glyphLimit = ~0u) {
        font.text(c, text, x, baseline, w, size, color, alignment, scroll, glyphLimit, shadow);
    }

    void center(std::string_view text, int baseline, int size, Color color = White, int scroll = 0, unsigned glyphLimit = ~0u) {
        this->text(text, Left, baseline, Width, size, color, TextAlign::Center, scroll, glyphLimit);
    }

    void bar(int y) { c.box({Left, float(y), Width, 1}, Rule); }

    void focus(Rect bounds, float radius = 11) { c.ring(bounds, radius, FocusStroke, Magenta, Cyan, 8, phase); }

    void section(std::string_view label, int baseline, Color marker = Accent) {
        c.box({Left, float(baseline - 13), 4, 16}, marker, 2);
        text(label, Left + 11, baseline, Width - 11, 17, Secondary);
    }

    void button(Rect bounds, bool focused, float radius = 11) {
        c.box(bounds, Card, radius);
        if (focused)
            focus(bounds, radius);
    }

    void panelCard(Rect bounds, bool focused, float radius = 11, bool destructive = false, bool tint = false) {
        const bool danger = destructive && focused;
        if (c.uiGradient && danger)
            c.gradient(bounds, rgba(0x592c35, 155), rgba(0x332139, 125), radius);
        else if (c.uiGradient)
            c.gradient(bounds, rgba(0x254652, focused ? 125 : 75),
                rgba(0x392740, focused ? 125 : 75), radius);
        else
            c.box(bounds, danger ? rgba(0x592c35, 155) : rgba(0x151d2b, 96), radius);
        if (tint && focused && c.uiGradient)
            c.wheelFill({bounds.x + 2, bounds.y + 2, bounds.w - 4, bounds.h - 4}, radius - 2, 42);
        c.ring(bounds, radius, 1, rgba(0xffffff, 36), rgba(0xffffff, 36), 0, -1, 0, true);
        if (focused) {
            if (danger)
                c.ring(bounds, radius, 2, rgba(0xf08089, 205), rgba(0xf08089, 205));
            else if (c.uiGradient)
                focus(bounds, radius);
            else
                c.ring(bounds, radius, 2, Cyan, Cyan);
        }
    }

    void panelDialog(Rect bounds) {
        c.box(bounds, rgba(0x151d2b, 220), 18);
        c.ring(bounds, 18, 1, rgba(0xffffff, 36), rgba(0xffffff, 36), 0, -1, 0, true);
    }

    void hints(int baseline, std::initializer_list<LocalizedHint> row) {
        const auto measure = [&](auto value, int size) { return measureHint(value, size); };
        const int size = hintSize(row, measure);
#ifdef STAGE1_AUDIT_UI_TEXT
        auditUiHints(hintRowWidth(row, size, measure), Width);
#endif
        int x = Left;
        for (const auto& hint : row) {
            const int start = x;
            const int badge = badgeWidth(hint.key, size, measure);
            const int available = Left + Width - x;
            if (available < badge + HintLabelGap)
                break;
            const Rect shape{float(x), float(baseline - 13), float(badge), 17};
            c.ring(shape, 6, 1, Secondary, Secondary);
            text(hint.key, x, baseline, badge, size - 3, White, TextAlign::Center);
            x += badge + HintLabelGap;
            const std::string_view caption = stage1::text(language, hint.label);
            const int label = std::min(measure(caption, size), Left + Width - x);
            text(caption, x, baseline, label, size, Secondary);
            x += label + HintGap;
            const auto key = hint.key;
            const auto action = key == "B" ? PadHit::Back : key == "A" ? PadHit::Select :
                key == "Y" ? PadHit::Toggle : key == "X" ? PadHit::Remove : key == "ZL" ? PadHit::Clear :
                key == "ZR" ? PadHit::Startup : key == "L" ? PadHit::LeftTab :
                key == "R" ? PadHit::RightTab : key == "L/R" ? PadHit::Tabs : PadHit::None;
            if (action != PadHit::None)
                target({float(start - 3), float(baseline - 15), float(x - start - HintGap + 6), 18},
                    HitKind::Pad, unsigned(action));
        }
    }

    void footer(std::initializer_list<LocalizedHint> first, std::initializer_list<LocalizedHint> second = {}) {
        bar(FooterRuleY);
        hints(second.size() ? 679 : 690, first);
        if (second.size())
            hints(697, second);
    }

    void nav(Tab active) {
        const auto tabs = fitTabs(language, [&](std::string_view label, int size) { return font.measure(label, size); });
        int x = Left + (Width - tabs.used) / 2;
        for (unsigned i = 0; i < TabLabels.size(); ++i) {
            const bool selected = i == static_cast<unsigned>(active);
            const int width = tabs.widths[i];
            if (selected) {
                const Rect capsule{float(x), TabCenterY - TabHeight / 2, float(width), TabHeight};
                c.gradient(capsule, rgba(0x214854), rgba(0x472956), 15);
                c.ring(capsule, 15, FocusStroke, Cyan, Magenta, 7);
            }
            text(stage1::text(language, TabLabels[i]), x, TabBaseline, width, tabs.size, selected ? White : Secondary, TextAlign::Center);
            target({float(x), TabCenterY - TabHitHeight / 2, float(width), TabHitHeight}, HitKind::Tab, i, 15);
            x += width + TabGap;
        }
        bar(HeaderRuleY);
    }

    void slider(float x, float y, float w, float progress, bool available) {
        c.box({x, y, w, 5}, rgba(0x9b90b8, 84), 2.5f);
        if (!available)
            return;
        const float knob = std::round(x + w * std::clamp(progress, 0.0f, 1.0f));
        const Rect filled{x, y, knob - x, 5};
        if (c.uiGradient) {
            c.sliderFill(filled);
            c.sliderThumb(knob, y + 2.5f);
        } else {
            c.box(filled, Cyan, 2.5f);
            c.box({knob - 7, y - 4.5f, 14, 14}, Cyan, 7);
        }
    }

    void toggle(float x, float y, bool on, bool available = true, bool dim = false) {
        const Rect track{x, y, 44, 24};
        const bool active = on && available;
        if (active && c.uiGradient && !dim)
            c.wheelFill(track, 12);
        else
            c.box(track, active ? (dim ? rgba(0x2de2ff, 65) : Cyan) : rgba(0xffffff, dim ? 27 : 42), 12);
        c.box({x + (active ? 24 : 4), y + 4, 16, 16}, available && !dim ? White : Muted, 8);
    }

    void switchStatus(int y, bool on, Color ink = Secondary) {
        text(stage1::text(language, on ? TextId::On : TextId::Off), 289, y + SettingsSingleBaseline,
            64, HotkeyDetailSize, ink, TextAlign::Right);
    }

    void dseeIcon(float x, float y, const DseeView& view) {
        const bool animated = view.iconAnimated();
        c.dseeIcon({x, y, 24, 24}, animated ? Magenta : rgba(0xdce2ec),
            animated ? Cyan : White, animated ? phase : -1.0f);
    }
};

void chevron(Canvas& canvas, float x, float y, bool right) {
    const float tip = right ? 4 : -4;
    canvas.line({x - tip, y - 8}, {x + tip, y}, 2.5f, Secondary);
    canvas.line({x + tip, y}, {x - tip, y + 8}, 2.5f, Secondary);
}

void favorite(Canvas& canvas, float x, float y) {
    constexpr Point outline[]{{0, -34}, {10, -12}, {34, -10}, {16, 6}, {21, 30},
                              {0, 18}, {-21, 30}, {-16, 6}, {-34, -10}, {-10, -12}};
    for (unsigned i = 0; i < std::size(outline); ++i) {
        const auto a = outline[i], b = outline[(i + 1) % std::size(outline)];
        canvas.line({x + a.x, y + a.y}, {x + b.x, y + b.y}, 3.25f, Gold);
    }
}

void arrow(Canvas& c, Point from, Point to, bool right, Color color) {
    constexpr float Head = 5;
    c.line(from, to, 2.5f, color);
    const float back = to.x + (right ? -Head : Head);
    c.triangle({back, to.y - Head}, {to.x + (right ? 2.0f : -2.0f), to.y}, {back, to.y + Head}, color);
}

void transport(Canvas& c, float x, float y, unsigned id, bool paused, Color color, bool one) {
    if (id == 2) {
        if (paused)
            c.triangle({x - 8, y - 13}, {x + 13, y}, {x - 8, y + 13}, color);
        else {
            c.box({x - 9, y - 11, 6, 22}, color, 1.5f);
            c.box({x + 3, y - 11, 6, 22}, color, 1.5f);
        }
        return;
    }
    if (id == 1 || id == 3) {
        const float d = id == 1 ? -1 : 1;
        c.triangle({x - d * 8, y - 9}, {x + d * 6, y}, {x - d * 8, y + 9}, color);
        c.box({x + (id == 1 ? -10 : 8), y - 9, 2, 18}, color, 1);
        return;
    }
    if (id == 0) {
        c.line({x - 12, y - 7}, {x - 6, y - 7}, 2.5f, color);
        c.line({x - 6, y - 7}, {x + 5, y + 7}, 2.5f, color);
        arrow(c, {x + 5, y + 7}, {x + 12, y + 7}, true, color);
        c.line({x - 12, y + 7}, {x - 6, y + 7}, 2.5f, color);
        c.line({x - 6, y + 7}, {x + 5, y - 7}, 2.5f, color);
        arrow(c, {x + 5, y - 7}, {x + 12, y - 7}, true, color);
    } else {
        c.line({x - 11, y - 2}, {x - 11, y - 7}, 2.5f, color);
        arrow(c, {x - 11, y - 7}, {x + 12, y - 7}, true, color);
        c.line({x + 11, y + 2}, {x + 11, y + 7}, 2.5f, color);
        arrow(c, {x + 11, y + 7}, {x - 12, y + 7}, false, color);
        if (one)
            c.line({x, y - 3}, {x, y + 3}, 2, color);
    }
}

TextId trackStatus(const TuneView& tune) {
    if (!tune.ready()) {
        if (tune.state == TuneState::WrongApi) return TextId::ApiRequired;
        if (tune.state == TuneState::Stopped) return TextId::ServiceStopped;
        if (tune.state == TuneState::IpcError) return TextId::ConnectionLost;
        return TextId::TuneUnavailable;
    }
    return tune.queueSize ? TextId::LoadingTrack : TextId::EmptyQueue;
}

std::string_view trackName(const TuneView& tune, const MediaResult& artwork, bool hold, UiLanguage language) {
    if (artwork.info.title[0])
        return artwork.info.title.data();
    if (tune.track.active())
        return hold ? std::string_view{} : basename(tune.track.path.data());
    return text(language, trackStatus(tune));
}

bool hiResTrack(const Track& track, const Metadata& info) {
    const unsigned rate = track.stats.sample_rate ? track.stats.sample_rate : info.rate;
    return track.active() && (rate > 48000 || (info.rate == rate && info.linear && info.bits >= 24));
}

TextId dseeStatusLabel(const TuneView& tune, const Metadata& info) {
    const auto& view = tune.dsee;
    switch (view.availability) {
    case DseeAvailability::Stock: return TextId::StockModule;
    case DseeAvailability::Transport: return TextId::NoTuneConnection;
    case DseeAvailability::Invalid: return TextId::InvalidTuneReply;
    case DseeAvailability::Unavailable: return TextId::Unavailable;
    case DseeAvailability::Supported:
        if (view.status.effective_state == 2)
            return TextId::DseeTransition;
        if (view.active())
            return view.status.effective_mode == 1 ? TextId::DseeActiveFull : TextId::DseeActiveLight;
        if (!view.status.requested_enabled)
            return TextId::Off;
        return hiResTrack(tune.track, info) ? TextId::DseeBypassHiRes : TextId::DseeBypass;
    }
    return TextId::Unavailable;
}

void timeText(char (&out)[24], unsigned time, bool valid) {
    if (!valid) {
        std::snprintf(out, sizeof(out), "—");
    } else if (time < 3600) {
        std::snprintf(out, sizeof(out), "%02u:%02u", time / 60, time % 60);
    } else {
        std::snprintf(out, sizeof(out), "%u:%02u:%02u", time / 3600, time / 60 % 60, time % 60);
    }
}

void volumeText(char (&out)[16], float volume, bool valid) {
    if (valid)
        std::snprintf(out, sizeof(out), "%u%%", static_cast<unsigned>(std::lround(volume * 100.0f)));
    else
        std::snprintf(out, sizeof(out), "—");
}

void frequencyText(char (&out)[30], unsigned rate) {
    if (rate) {
        unsigned fraction = rate % 1000;
        if (!fraction) {
            std::snprintf(out, sizeof(out), "%u kHz", rate / 1000);
        } else {
            int digits = 3;
            while (fraction % 10 == 0) {
                --digits;
                fraction /= 10;
            }
            std::snprintf(out, sizeof(out), "%u.%0*u kHz", rate / 1000, digits, fraction);
        }
    }
}

} // namespace

int OverlayUi::marquee(FontAtlas& font, std::string_view value, int width, int size, bool focused) const {
    if (!focused || fixedFrame_)
        return 0;
    const int overshoot = font.measure(value, size) - width;
    if (overshoot <= 0)
        return 0;
    const u64 elapsed = (now_ - focusedSince_) * 1000 / armGetSystemTickFreq();
    // Hold the first and last readable positions, then return to the start.
    const u64 cruise = (overshoot * 1000 + 33) / 34;
    const u64 t = elapsed % (900 + cruise + 1200);
    return t > 900 ? std::min(overshoot, static_cast<int>((t - 900) * 34 / 1000)) : 0;
}

void OverlayUi::draw(Canvas& canvas, FontAtlas& font) {
    hits_.clear();
    drawnScene_ = touchScene();
    drawnQueueVersion_ = 0;
    const u64 period = armGetSystemTickFreq() * 9;
    phase_ = fixedFrame_ ? 0.0f : static_cast<float>(now_ % period) / period;
    constexpr Color tintTop = rgba(0x21283a, PanelOpacity), tintBottom = rgba(0x10141c, PanelOpacity);
    const float fade = backdropFade_.at(now_, armGetSystemTickFreq() * BackdropFadeMs / 1000);
    const float bright = std::clamp((backdropBrightness_ - .285f) / (.54f - .285f), 0.0f, 1.0f);
    const float dark = std::clamp((backdropBrightness_ - .14f) / (.25f - .14f), 0.0f, 1.0f);
    const float shadow = std::lerp(.18f * dark, .86f, bright * bright * (3 - 2 * bright));
    canvas.appearanceBorders = true;
    canvas.systemGradient = appearance_.gradient && appearanceSystem_.gradient;
    canvas.uiGradient = appearance_.uiGradient;
    canvas.activeAccent = Cyan;
    if (appearance_.uiGradient) {
        const auto wheel = borderFrame(fixedFrame_ ? 0.0 : double(now_) / armGetSystemTickFreq());
        constexpr unsigned order[]{0, 1, 3, 2, 0};
        const float turn = wheel.phase * 4;
        const unsigned i = unsigned(turn) % 4;
        const float t = turn - std::floor(turn);
        const auto byte = [&](unsigned channel) {
            return unsigned(std::lround(255 * std::lerp(
                wheel.colors[order[i]][channel], wheel.colors[order[i + 1]][channel], t)));
        };
        canvas.activeAccent = rgba((byte(0) << 16) | (byte(1) << 8) | byte(2));
    }
    glyphShadow_ = appearance_.sony && tab_ == Tab::Player ? fade * shadow : 0;
    if (!appearance_.sony) {
        canvas.latitudePanel();
    } else if (fade > 0)
        canvas.backdrop(Panel, tintTop, tintBottom, PanelRadius, fade, backdropBrightness_, tab_ == Tab::Player);
    else
        canvas.gradient(Panel, tintTop, tintBottom, PanelRadius);
    if (appearance_.windowBorder)
        canvas.ring(Panel, PanelRadius, FocusStroke, Magenta, Cyan, 5, phase_, 0, true);
    Painter{canvas, font, phase_, language_, dialog_ == Dialog::None && !coverPickList_ ? &hits_ : nullptr,
        pressed_, glyphShadow_}.nav(tab_);
    if (dialog_ != Dialog::None)
        drawDialog(canvas, font);
    else switch (tab_) {
    case Tab::Player:
        drawPlayer(canvas, font);
        if (drawer_.visible(now_, drawerDuration()))
            drawDrawer(canvas, font, drawer_.fraction(now_, drawerDuration()));
        break;
    case Tab::Playlist: drawPlaylist(canvas, font); break;
    case Tab::Files: drawFiles(canvas, font); break;
    case Tab::Settings: drawSettings(canvas, font); break;
    }
    if (listBusy_ || tune_.resettingCounts || (notice_ && now_ < noticeUntil_)) {
        Painter p{canvas, font, phase_, language_};
        const int y = tab_ == Tab::Player ? HeaderRuleY + 5 : 623;
        canvas.box({23, float(y), 402, 34}, rgba(0x18202e, 252), 10);
        p.center(tune_.resettingCounts ? tr(TextId::ResetProgress) : listBusy_ ? tr(TextId::ListProgress) : notice_,
                 y + 22, 16, White, 0, 36);
    }
}

void OverlayUi::drawPlayer(Canvas& canvas, FontAtlas& font) {
    Painter p{canvas, font, phase_, language_, &hits_, pressed_, glyphShadow_};
    constexpr Rect coverRect{124, CoverY + 4, 200, 200};
    canvas.box({coverRect.x - 4, coverRect.y + 2, coverRect.w + 8, coverRect.h + 8}, rgba(0x080a13, 65), 18);
    canvas.box({coverRect.x - 2, coverRect.y + 3, coverRect.w + 4, coverRect.h + 4}, rgba(0x080a13, 105), 16);
    const bool ready = atlas_.ready(CoverRegion::Full);
    const float fade = coverFade_.update(ready, now_, armGetSystemTickFreq());
    if (fade < 1.f)
        canvas.box(coverRect, CoverPlaceholder, 14);
    if (fade > 0.f) {
        const unsigned alpha = unsigned(255 * fade + .5f);
        canvas.gradient(coverRect, rgba(0x303f58, alpha), rgba(0x191f2c, alpha), 14);
    }
    if (!ready && !holdTrackPlaceholder())
        coverNoteShown_ = true;
    if (coverNoteShown_ && fade < 1.f)
        font.note(canvas, coverRect.x + coverRect.w / 2,
            coverRect.y + coverRect.h / 2, rgba(0xbec9db, unsigned(210 * (1 - fade) + .5f)), 64);
    if (ready)
        canvas.cover(coverRect, 14, CoverRegion::Full, fade);
    canvas.ring(coverRect, 14, 1, CoverEdge, CoverEdge, 0, -1, 0, true);
    if (drawer_.interactive(now_, drawerDuration()))
        return;

    const Track& track = tune_.track;
    const Metadata& info = artwork_.info;
    const unsigned rate = track.stats.sample_rate ? track.stats.sample_rate : info.rate;
    char rateLabel[30] = "—", detail[24] = "", format[96];
    frequencyText(rateLabel, rate);
    const bool metadataMatches = info.rate == rate;
    const auto codec = codecFromPath(track.path.data());
    if (metadataMatches && codec == Codec::Mp3 && info.kbps)
        std::snprintf(detail, sizeof(detail), "%u kbps", info.kbps);
    else if (metadataMatches && codec != Codec::Mp3 && info.bits)
        std::snprintf(detail, sizeof(detail), "%u bit", info.bits);
    const bool hiRes = hiResTrack(track, info);
    std::snprintf(format, sizeof(format), "%s %s%s%s",
        codecName(codec), rateLabel, detail[0] ? " / " : "", detail);
    if (track.active()) {
        const bool dsee = tune_.dsee.available(), active = tune_.dsee.active();
        const int hrWidth = hiRes ? font.measure("HR", 14) + 12 : 0;
        const int dseeWidth = dsee ? font.measure("DSEE", 14) + 12 : 0;
        const int badges = hrWidth + dseeWidth + 7 * (hiRes + dsee);
        const int span = std::min(font.measure(format, 17), Width - badges);
        int x = (PanelWidth - span - badges) / 2;
        p.text(format, x, 349, span, 17, Gold);
        x += span;
        const auto badge = [&](const char* text, int width, Color ink) {
            x += 7;
            const Rect bounds{float(x), 333, float(width), 21};
            canvas.ring(bounds, 5, 1, ink, ink);
            p.text(text, x, 348, width, 14, ink, TextAlign::Center);
            x += width;
        };
        if (hiRes)
            badge("HR", hrWidth, Gold);
        if (dsee)
            badge("DSEE", dseeWidth, active ? Gold : Secondary);
    } else {
        p.center("—", 349, 17, Gold);
    }
    const auto name = trackName(tune_, artwork_, holdTrackPlaceholder(), language_);
    p.center(name, 390, 28, White, marquee(font, name, Width, 28, playerRow_ == PlayerRow::Progress), 54);
    p.center(info.artist[0] ? info.artist.data() : "—", 423, 20, Secondary, 0, 54);
    p.center(info.album[0] ? info.album.data() : "—", 451, 18, Secondary, 0, 54);

    const bool tracked = track.active() && rate;
    const u64 total = metadataMatches && (!track.stats.total_frames || info.frames > UINT32_MAX)
        ? info.frames : track.stats.total_frames;
    const u32 displayedFrame = sliderPreview_ >= 0 && pressed_.kind == HitKind::Scrub
        ? u64(track.stats.total_frames - 1) * sliderPreview_ / 65535 : track.stats.current_frame;
    const float progress = tracked && total ? static_cast<float>(std::min<u64>(displayedFrame, total))
        / static_cast<float>(total) : 0;
    if (playerRow_ == PlayerRow::Progress)
        p.focus({23, ProgressY - 11, 402, 48});
    p.slider(ProgressX, ProgressY, ProgressWidth, progress, tracked && total);
    char elapsed[24], length[24];
    timeText(elapsed, seconds(displayedFrame, rate), tracked && track.stats.sample_rate);
    timeText(length, rate ? static_cast<unsigned>(std::min<u64>(UINT32_MAX, total / rate)) : 0, tracked && total);
    p.text(elapsed, 39, ProgressY + 30, 86, 16, Secondary);
    if (playerRow_ == PlayerRow::Progress)
        p.text(canSeek() ? tr(TextId::SeekStep) : tr(TextId::SeekUnavailable), 130, ProgressY + 30, 188, 16, Secondary, TextAlign::Center);
    p.text(length, 323, ProgressY + 30, 86, 16, Secondary, TextAlign::Right);
    if (canSeek())
        p.target({23, ProgressY - 11, 402, 48}, HitKind::Scrub);

    constexpr float cy = TransportY;
    constexpr float xs[]{79, 149, 224, 299, 369};
    for (unsigned i = 0; i < 5; ++i) {
        const float x = xs[i], radius = i == 2 ? 34 : 22;
        const Rect button{x - radius, cy - radius, radius * 2, radius * 2};
        const bool focus = playerRow_ == PlayerRow::Transport && transport_ == i;
        const bool active = tune_.ready() && (i == 0 ? tune_.shuffle == TuneShuffleMode_On
            : i == 4 && tune_.repeat != TuneRepeatMode_Off);
        if (i == 2) {
            canvas.gradient(button, rgba(0x333650), rgba(0x1b2231), radius);
            canvas.ring(button, radius, FocusStroke, Magenta, Cyan, focus ? 10 : 7, phase_);
        } else if (focus)
            p.focus(button, radius);
        const bool one = i == 4 && tune_.repeat == TuneRepeatMode_One;
        if (glyphShadow_ > 0 && i != 2)
            transport(canvas, x + 1, cy + 1, i, !tune_.playEnabled, rgba(ShadowInk, std::lround(255 * glyphShadow_)), one);
        const Color color = active ? canvas.activeAccent : (!tune_.ready() || i == 0 || i == 4) ? Muted : White;
        transport(canvas, x, cy, i, !tune_.playEnabled, color, one);
        p.target(button, HitKind::Transport, i, radius);
    }
    if (!drawer_.visible(now_, drawerDuration())) {
        if (glyphShadow_ > 0)
            canvas.triangle({218, DrawerHandleY + 5}, {225, DrawerHandleY - 4}, {232, DrawerHandleY + 5},
                rgba(ShadowInk, std::lround(255 * glyphShadow_)));
        canvas.triangle({217, DrawerHandleY + 4}, {224, DrawerHandleY - 5}, {231, DrawerHandleY + 4}, White);
        hits_.add({Left, DrawerHandleTop, Width, FooterRuleY - DrawerHandleTop}, HitKind::OpenDrawer, 1);
        p.target({180, DrawerHandleTop, 88, FooterRuleY - DrawerHandleTop}, HitKind::OpenDrawer);
        p.footer({{"B", TextId::Back}, {"X", TextId::Drawer}, {"L/R", TextId::Tabs}, {"Y", tune_.playEnabled ? TextId::Pause : TextId::Play}});
    }
}

void OverlayUi::drawDrawer(Canvas& canvas, FontAtlas& font, float fraction) {
    hits_.clear();
    Painter p{canvas, font, phase_, language_, drawer_.interactive(now_, drawerDuration()) ? &hits_ : nullptr, pressed_};
    const int offset = std::lround((FooterRuleY - DrawerTop) * (1 - fraction));
    const int y = DrawerTop + offset;
    const Rect panel{12, float(y), 424, float(FooterRuleY - y)};
    canvas.box(panel, rgba(0x10131c, 220), 19);
    canvas.ring(panel, 19, 1, rgba(0xffffff, 36), rgba(0xffffff, 36));
    if (p.hits) {
        p.hits->add({Panel.x, Panel.y, Panel.w, y - Panel.y}, HitKind::CloseDrawer);
        p.hits->add(panel, HitKind::Scroll);
    }
    if (y + 29 <= FooterRuleY)
        canvas.box({204, float(y + 14), 40, 4}, rgba(0xffffff, 112), 2);
    p.target({182, float(y), 84, 34}, HitKind::CloseDrawer);
    if (y + 112 < FooterRuleY) {
        const Rect volumeCard{26, float(y + 34), 192, 77};
        const Rect dseeCard{230, float(y + 34), 192, 77};
        for (const auto card : {volumeCard, dseeCard}) {
            canvas.box(card, rgba(0x363b48, 175), 11);
            canvas.ring(card, 11, 1, Rule, Rule);
        }
        if (drawerFocus_ < DrawerControls)
            p.focus(drawerFocus_ == 0 ? volumeCard : dseeCard, 11);
        font.icon(canvas, SettingsIcon::Speaker, 46, y + 55, White);
        char volume[16];
        const float level = sliderPreview_ >= 0 && pressed_.kind == HitKind::DrawerVolume
            ? sliderPreview_ / 100.0f : tune_.musicVolume;
        volumeText(volume, level, tune_.ready());
        p.text(tr(DrawerVolumeLabel), DrawerVolumeLabelX, y + 62, DrawerVolumeLabelWidth, DrawerVolumeLabelSize);
        p.text(volume, DrawerVolumeValueX, y + 62, DrawerVolumeValueWidth, DrawerVolumeValueSize, White, TextAlign::Right);
        p.slider(DrawerVolumeX, y + 82, DrawerVolumeWidth, level, tune_.ready());
        if (tune_.ready())
            p.target({32, float(y + 69), 180, 37}, HitKind::DrawerVolume);
        p.dseeIcon(241, y + 46, tune_.dsee);
        p.text("DSEE HX", 270, y + 62, 84, 19);
        p.toggle(363, y + 44, tune_.dsee.status.requested_enabled, tune_.dsee.available());
        p.text(tr(dseeStatusLabel(tune_, artwork_.info)), 243, y + 94, 166, 15,
            tune_.dsee.active() ? Gold : Secondary);
        if (tune_.dsee.available())
            p.target({230, float(y + 34), 192, 77}, HitKind::DrawerDsee);
    }
    if (y + 147 < FooterRuleY)
        p.section(tr(TextId::Queue), y + 141, Cyan);
    const bool ready = queue_.centered && queue_.track == tune_.track.generation;
    if (ready && p.hits)
        drawnQueueVersion_ = queue_.version;
    if (y + 190 < FooterRuleY && (!ready || !queue_.count))
        p.center(tune_.queueSize ? tr(TextId::ReadingQueue) : tr(TextId::EmptyQueue), y + 182, 19, Secondary);
    for (unsigned row = 0; ready && row < queue_.count; ++row) {
        const float top = DrawerQueueY + offset + row * DrawerRowHeight;
        if (top + DrawerRowHeight >= FooterRuleY)
            break;
        const bool current = row == queue_.window.current;
        const Rect bounds{26, top, 396, 38};
        if (current)
            canvas.box(bounds, rgba(0x829caf, 38), 9);
        if (drawerFocus_ == row + DrawerControls)
            p.focus(bounds, 9);
        else if (!current)
            p.bar(top + 38);
        if (current)
            canvas.triangle({40, top + 11}, {50, top + 19}, {40, top + 27}, Cyan);
        char number[12];
        std::snprintf(number, sizeof(number), "%u", queue_.window.indices[row] + 1);
        p.text(number, 59, top + 25, 42, 15, Secondary);
        const auto title = current ? trackName(tune_, artwork_, holdTrackPlaceholder(), language_) : basename(queue_.paths[row].data());
        p.text(title, 103, top + 25, 305, 19, current ? White : Secondary, TextAlign::Left,
            marquee(font, title, 305, 19, drawerFocus_ == row + DrawerControls), 40);
        p.target(bounds, HitKind::Neighbor, row);
    }
    p.footer({{"B", TextId::Close}, {"A", TextId::Select}, {"Y", TextId::PlayerCard}, {"←/→", TextId::Volume}});
}

void OverlayUi::drawCollection(Canvas& canvas, FontAtlas& font) {
    Painter p{canvas, font, phase_, language_, &hits_, pressed_};
    p.section(tr(TextId::Collection), ListTop + 4);
    if (!catalogLoaded_) {
        if (!listBusy_)
            p.center(tr(TextId::CatalogRetry), 344, 21, Secondary);
        p.footer({{"B", TextId::Back}, {"A", TextId::Retry}, {"L/R", TextId::Tabs}});
        return;
    }

    constexpr float Side = 166, top = ListTop + 39, rowStep = 239;
    hits_.add({Left, ListTop + 7, Width, FooterRuleY - ListTop - 7}, HitKind::Scroll);
    for (unsigned i = 0; i < list_.count; ++i) {
        const unsigned index = list_.first + i;
        const bool selected = index == gridIndex_;
        const auto region = static_cast<CoverRegion>(i);
        const Rect tile{48.0f + 186 * (i % 2), top + rowStep * (i / 2), Side, Side};
        const float x = tile.x + Side / 2, y = tile.y + Side / 2;
        canvas.box({tile.x - 2, tile.y + 4, Side + 4, Side + 2}, rgba(0x080b14, 135), 17);
        if (index == 0) {
            canvas.gradient(tile, rgba(0x29374c, 232), rgba(0x182034, 232), 16);
            const auto ink = rgba(0xc9d6e6, 180);
            canvas.ring({tile.x + 15, tile.y + 15, Side - 30, Side - 30}, 13, 2, ink, ink, 0, -1, 13);
            canvas.line({x - 15, y}, {x + 15, y}, 4, White);
            canvas.line({x, y - 15}, {x, y + 15}, 4, White);
        } else if (atlas_.ready(region)) {
            canvas.gradient(tile, rgba(0x29374c, 232), rgba(0x182034, 232), 16);
            canvas.cover(tile, 16, region);
        } else if (index == 1) {
            canvas.gradient(tile, rgba(0x342041), rgba(0x12283f), 16);
            for (int bar = 0; bar < 19; ++bar) {
                const float height = 7 + 54 * std::abs(std::sin(float(bar * 19 + 2))) * (1 - std::abs(bar - 9) / 15.0f);
                canvas.gradient({x - 55 + bar * 6, y - height / 2, 3.5f, height}, Cyan, Magenta, 2);
            }
            font.note(canvas, x - 29, y - 38, Cyan, 25);
            font.note(canvas, x + 24, y + 40, rgba(0xf3a8ff), 22);
        } else if (index == 2) {
            canvas.gradient(tile, rgba(0x423052), rgba(0x1d3046), 16);
            favorite(canvas, x, y);
        } else {
            canvas.box(tile, CoverPlaceholder, 16);
            font.note(canvas, x, y, rgba(0xb6c8e7, 206), 64);
        }
        if (selected)
            canvas.ring(tile, 16, FocusStroke, Cyan, Magenta, 9, phase_);
        else
            canvas.ring(tile, 16, 1, CoverEdge, CoverEdge, 0, -1, 0, true);
        const std::string_view label = index == 0 ? tr(TextId::NewPlaylist) : index == 1 ? tr(TextId::QueueTile)
            : index == 2 ? tr(TextId::Frequent) : list_.lists[i].name.data();
        const int captionWidth = Side + 10;
        const int size = index == 2 ? 17 : 19;
        p.text(label, tile.x - 5, tile.y + Side + 28, captionWidth, size,
            selected ? White : Secondary, TextAlign::Center, marquee(font, label, captionWidth, size, selected));
        p.target({tile.x - 5, tile.y, float(captionWidth), Side + 34}, HitKind::Grid, i);
    }
    const unsigned rows = (list_.total + 1) / 2;
    if (rows > 2) {
        constexpr float height = 2 * rowStep;
        const float thumb = std::max(18.0f, height * 2 / rows);
        const float offset = (height - thumb) * (list_.first / 2) / (rows - 2);
        canvas.box({414, top, 3, height}, Rule, 1.5f);
        canvas.box({414, top + offset, 3, thumb}, Secondary, 1.5f);
        char range[56];
        std::snprintf(range, sizeof(range), "%u–%u / %u %s", list_.first + 1, list_.first + list_.count,
            list_.total, list_.more ? "↓" : "↑");
        p.text(range, Left, 641, Width, 15, Secondary, TextAlign::Right);
    }
    if (gridIndex_ == 0) {
        p.footer({{"B", TextId::Back}, {"A", TextId::Name}, {"Y", TextId::AutoName}, {"L/R", TextId::Tabs}});
    } else if (gridIndex_ == 1) {
        p.footer({{"B", TextId::Back}, {"A", TextId::Open}, {"L/R", TextId::Tabs}});
    } else if (gridIndex_ == 2) {
        p.footer({{"B", TextId::Back}, {"A", TextId::Open}, {"Y", TextId::Play}, {"L/R", TextId::Tabs}});
    } else {
        p.footer({{"B", TextId::Back}, {"A", TextId::Open}, {"L/R", TextId::Tabs}}, {{"Y", TextId::Play}, {"X", TextId::Menu}});
    }
}

void OverlayUi::drawPlaylist(Canvas& canvas, FontAtlas& font) {
    Painter p{canvas, font, phase_, language_, &hits_, pressed_};
    if (playlistScreen_ == PlaylistScreen::Catalog) {
        drawCollection(canvas, font);
        return;
    }
    if (playlistScreen_ == PlaylistScreen::Saved) {
        hits_.add({24, ListTop + 42, 400, FooterRuleY - ListTop - 42}, HitKind::Scroll);
        const bool frequent = list_.id == FrequentPlaylistId;
        if (!frequent)
            p.section(tr(TextId::SavedPlaylist), ListTop + 1);
        p.text(frequent ? tr(TextId::Frequent) : list_.name.data(), Left, ListTop + 33, Width, 25, White);
        for (unsigned i = 0; i < list_.count; ++i) {
            const bool focus = i == listIndex_;
            const float y = ListTop + 52.0f + i * 49;
            const auto path = std::string_view(list_.tracks[i].data());
            const auto title = path.empty() ? tr(TextId::InvalidPath) : basename(path);
            if (focus)
                p.button({24, y, 400, 45}, true);
            else
                p.bar(y + 46);
            char number[12];
            std::snprintf(number, sizeof(number), "%u", list_.first + i + 1);
            p.text(number, 37, y + 29, 38, 16, Muted);
            const int titleWidth = frequent ? 220 : 334;
            p.text(title, 72, y + 29, titleWidth, 21, White, TextAlign::Left,
                marquee(font, title, titleWidth, 21, focus), 42);
            if (frequent) {
                char count[32];
                std::snprintf(count, sizeof(count), "%" PRIu64 "×", list_.listens[i]);
                int size = 17;
                while (size > 8 && font.measure(count, size) > 102)
                    --size;
                p.text(count, 303, y + 29, 102, size, Gold, TextAlign::Right);
            }
            p.target({24, y, 400, 45}, HitKind::Saved, i);
        }
        if (!list_.total)
            p.center(frequent ? tr(TextId::NoPlayCounts) : tr(TextId::EmptyPlaylist), 329, 25, Secondary);
        if (list_.first || list_.more) {
            char range[48];
            std::snprintf(range, sizeof(range), tr(TextId::PlaylistRange), list_.first + 1, list_.first + list_.count, list_.total);
            p.text(range, Left, 620, Width, 15, Muted, TextAlign::Right);
        }
        if (frequent) {
            if (list_.total) {
                p.footer({{"B", TextId::Back}, {"A", TextId::PlayFromHere}, {"Y", TextId::PlayFromStart}},
                    tune_.resetAvailable
                        ? std::initializer_list<LocalizedHint>{{"ZL", TextId::ResetShort}, {"L/R", TextId::Tabs}}
                        : std::initializer_list<LocalizedHint>{{"L/R", TextId::Tabs}});
            } else if (tune_.resetAvailable) {
                p.footer({{"B", TextId::Back}, {"ZL", TextId::ResetShort}, {"L/R", TextId::Tabs}});
            } else {
                p.footer({{"B", TextId::Back}, {"L/R", TextId::Tabs}});
            }
        } else if (list_.total) {
            p.footer({{"B", TextId::Back}, {"Y", TextId::Play}, {"X", TextId::Remove}, {"←/→", TextId::Order}},
                {{"A", TextId::Clear}, {"ZR", TextId::Name}, {"ZL", TextId::Delete}, {"L/R", TextId::Tabs}});
        } else {
            p.footer({{"B", TextId::Back}, {"ZR", TextId::Name}, {"ZL", TextId::Delete}, {"L/R", TextId::Tabs}});
        }
        return;
    }
    p.section(tr(TextId::QueueCurrentTrack), ListTop - 1);
    const auto activeTitle = trackName(tune_, artwork_, holdTrackPlaceholder(), language_);
    p.text(activeTitle, Left, ListTop + 25, Width, 20, White, TextAlign::Left, 0, 42);
    if (!tune_.queueSize) {
        p.button({116, 293, 216, 48}, true);
        p.center(tr(TextId::OpenFiles), 323, 21);
        p.target({116, 293, 216, 48}, HitKind::Pad, unsigned(PadHit::Select));
        p.footer({{"B", TextId::Back}, {"A", TextId::Open}, {"L/R", TextId::Tabs}});
        return;
    }
    hits_.add({24, ListTop + 38, 400, FooterRuleY - ListTop - 38}, HitKind::Scroll);
    for (unsigned row = 0; row < QueueRows && row + queueFirst_ < tune_.queueSize; ++row) {
        const unsigned index = row + queueFirst_;
        const float y = ListTop + 42.0f + row * 48.0f;
        const bool focus = index == queueIndex_;
        const char* path = index >= queue_.first && index - queue_.first < queue_.count
            ? queue_.paths[index - queue_.first].data() : "";
        const bool active = isActiveTrack(tune_.track.path.data(), path);
        const auto title = active ? activeTitle : path[0] ? basename(path) : std::string_view("…");
        if (focus)
            p.button({24, y, 400, 45}, true);
        else
            p.bar(y + 46);
        if (active)
            canvas.triangle({32, y + 12}, {41, y + 18}, {32, y + 24}, Accent);
        char rowLabel[16];
        std::snprintf(rowLabel, sizeof(rowLabel), "%02u", index + 1);
        p.text(rowLabel, 44, y + 23, 34, 15, active ? Cyan : Muted);
        p.text(title, 78, y + 23, active ? 265 : 328, 21, active ? White : Secondary,
            TextAlign::Left, marquee(font, title, active ? 265 : 328, 21, focus), 28);
        char detail[336], bitrate[48]{};
        if (active && artwork_.info.kbps)
            std::snprintf(bitrate, sizeof(bitrate), tr(TextId::Bitrate), artwork_.info.kbps,
                artwork_.info.average ? tr(TextId::Average) : "");
        const bool hasArtist = active && artwork_.info.artist[0];
        std::snprintf(detail, sizeof(detail), "%s%s%s%s", hasArtist ? artwork_.info.artist.data() : "",
            hasArtist ? " · " : "", codecName(codecFromPath(path)), bitrate);
        p.text(detail, 78, y + 40, 310, 15, Muted, TextAlign::Left, 0, active && !hasArtist ? 20 : 12);
        if (active) {
            char length[24];
            const auto& track = tune_.track.stats;
            timeText(length, seconds(track.total_frames, track.sample_rate), track.sample_rate && track.total_frames);
            p.text(length, 344, y + 23, 61, 17, Secondary, TextAlign::Right, 0, 10);
        }
        p.target({24, y, 400, 45}, HitKind::Buffer, row);
    }
    p.footer({{"B", TextId::Back}, {"L/R", TextId::Tabs}}, {{"A", TextId::Play}, {"X", TextId::Remove}, {"ZL", TextId::Clear}});
}

void OverlayUi::drawFiles(Canvas& canvas, FontAtlas& font) {
    Painter p{canvas, font, phase_, language_, &hits_, pressed_};
    constexpr int pathBaseline = ListTop + 10, rowsY = ListTop + 23;
    hits_.add({24, rowsY, 400, FooterRuleY - rowsY}, HitKind::Scroll);
    FolderCaption captionStorage{};
    const auto caption = folderCaption(folder_.data(), captionStorage, font);
    font.text(canvas, caption, FilesPathX, pathBaseline,
        FilesPathWidth, FilesPathSize, White, TextAlign::Left, 0, ~0u, p.shadow,
        font.measure(caption, FilesPathSize));
    canvas.box({36, pathBaseline + 5, 373, 1}, rgba(0xffffff, 24));
    const unsigned parent = folder_[1] != 0;
    for (unsigned i = 0; i < files_.count + parent; ++i) {
        const float y = rowsY + i * 46.0f;
        const bool selected = fileIndex_ == i;
        const DirectoryRow* row = (!i && parent) ? nullptr : &files_.rows[i - parent];
        const bool folder = !row || row->folder;
        if (selected)
            p.panelCard({26, y, 396, 44}, true, 10, false, true);
        else if (i + 1 < files_.count + parent)
            canvas.box({38, y + 45, 369, 1}, rgba(0xffffff, 24));
        const auto icon = !row ? SettingsIcon::Back : folder ? SettingsIcon::Folder
            : coverPickList_ ? SettingsIcon::Palette : SettingsIcon::Track;
        font.icon(canvas, icon, 48, y + 22, folder ? Accent : Secondary);
        const auto label = row ? std::string_view(row->name.data()) : std::string_view(tr(TextId::ParentFolder));
        p.text(label, 69, y + 29, 288, 21, White, TextAlign::Left,
            marquee(font, label, 288, 21, selected), 43);
        if (!folder) {
            const auto type = coverPickList_ ? (coverFile(label) == CoverFile::Png ? "PNG" : "JPG")
                : codecName(codecFromPath(label));
            p.text(type, 362, y + 28, 42, 16, Secondary, TextAlign::Right);
        }
        if (!fileLoading_ && !files_.error)
            p.target({26, y, 396, 44}, HitKind::File, i);
    }
    if (fileLoading_)
        p.center(tr(TextId::ReadingFolder), 342, 23, Secondary);
    else if (files_.error)
        p.center(media_.available() ? tr(TextId::FolderRetry) : tr(TextId::SdUnavailable), 342, 21, Secondary);
    else if (!files_.count)
        p.center(tr(TextId::EmptyFolder), 342, 23, Secondary);
    else if (files_.more || files_.first) {
        char range[48];
        std::snprintf(range, sizeof(range), tr(TextId::FileRange), files_.first + 1,
            files_.first + files_.count, files_.more ? "↓" : "↑");
        p.text(range, 36, 647, 373, 15, Secondary, TextAlign::Right);
    }
    if (coverPickList_) {
        p.footer({{"B", parent ? TextId::Up : TextId::Back}, {"A", TextId::PickCover}, {"X", TextId::Cancel}});
    } else {
        p.footer({{"B", parent ? TextId::Up : TextId::Back}, {"A", TextId::OpenOrAdd}, {"L/R", TextId::Tabs}},
            {{"X", TextId::AddFolder}, {"ZR", TextId::Autostart}});
    }
}

void OverlayUi::drawSettings(Canvas& canvas, FontAtlas& font) {
    Painter p{canvas, font, phase_, language_, &hits_, pressed_};
    const bool ready = tune_.ready();
    p.text(tr(TextId::TabSettings), 37, 87, 370, 22);
    p.bar(97);
    p.section(tr(TextId::VolumeHeading), 116);
    const auto volume = [&](Setting setting, const char* title, float value, bool enabled,
                            std::string_view detail = {}) {
        const unsigned index = unsigned(setting);
        const int y = SettingsVolumeY[index];
        const bool game = setting == Setting::Game;
        const int height = game ? SettingsGameVolumeHeight : SettingsVolumeHeight;
        const int slider = y + (game ? SettingsGameSliderOffset : SettingsSliderOffset);
        if (sliderPreview_ >= 0 && pressed_.kind == HitKind::SettingVolume && pressed_.index == index)
            value = sliderPreview_ / 100.0f;
        const Rect row{24, float(y), 400, float(height)};
        if (setting_ == setting)
            p.button(row, true);
        p.bar(y + height + 1);
        const Color ink = enabled ? White : Muted;
        if (index == 0)
            font.note(canvas, 49, y + 16, ink);
        else
            font.icon(canvas, index == 1 ? SettingsIcon::Game : SettingsIcon::DefaultGame, 49, y + 16, ink);

        char percent[16];
        volumeText(percent, value, enabled);
        constexpr int valueX = 407 - SettingsValueWidth;
        p.text(title, 67, y + 23, valueX - 74, 20, ink);
        p.text(percent, valueX, y + 23, SettingsValueWidth, 20, ink, TextAlign::Right);
        if (!ready)
            detail = tr(TextId::TuneUnavailable);
        if (!detail.empty())
            p.text(detail, 38, y + SettingsVolumeDetailBaseline, 365, 16, Muted, TextAlign::Left,
                marquee(font, detail, 365, 16, setting_ == setting));
        p.target(row, HitKind::Setting, index);
        if (enabled) {
            p.slider(SettingsVolumeX, slider, SettingsVolumeWidth, value, true);
            p.target({29, float(slider - 6), 390, 17}, HitKind::SettingVolume, index);
        }
    };
    volume(Setting::Music, tr(TextId::Music), tune_.musicVolume, ready);
    const char* game = !tune_.gameVolumeAvailable ? tr(TextId::NoGame)
        : tune_.gameName[0] ? tune_.gameName.data() : tr(TextId::TitleUnavailable);
    volume(Setting::Game, tr(TextId::CurrentGame), tune_.gameVolume, ready && tune_.gameVolumeAvailable, game);
    volume(Setting::DefaultGame, tr(TextId::DefaultGame), tune_.defaultVolume, ready);

    p.bar(SettingsHeadingY);
    const auto section = settingsSection(settingsPage_);
    if (settingsPage_ == SettingsPage::Root) {
        p.section(tr(section.title), SettingsHeadingY + 27);
    } else {
        chevron(canvas, 39, SettingsHeadingY + 22, false);
        p.text(tr(section.title), 58, SettingsHeadingY + 30, SettingsHeadingWidth, SettingsHeadingSize);
        p.target({24, SettingsHeadingY + 1, 400, SettingsHeadingHeight}, HitKind::SettingsBack);
        p.bar(SettingsHeadingY + SettingsHeadingHeight);
    }

    const auto rowBounds = [](int y) { return Rect{24, float(y), 400, SettingsRowHeight}; };
    const auto row = [&](Setting setting, int y) {
        const Rect bounds = rowBounds(y);
        if (setting_ == setting)
            p.button(bounds, true);
        p.bar(y + SettingsRowHeight + 1);
        p.target(bounds, HitKind::Setting, unsigned(setting));
    };
    const auto toggleRow = [&](Setting setting, int y, std::string_view label,
                               const char* detail, bool enabled, bool value) {
        row(setting, y);
        p.text(label, 37, y + SettingsTitleBaseline, SettingsLabelWidth, SettingsLabelSize, enabled ? White : Secondary);
        p.text(detail, 37, y + SettingsDetailBaseline, SettingsLabelWidth, 17, Muted);
        p.toggle(363, y + (SettingsRowHeight - 24) / 2, value, enabled);
    };

    switch (settingsPage_) {
    case SettingsPage::Root:
        for (unsigned i = 0; i < SettingCategories.size(); ++i) {
            const int y = SettingsRowsY + int(i) * SettingsRowStep;
            const auto setting = Setting(unsigned(Setting::CategoryDsee) + i);
            const Rect card{24, float(y), 400, 57};
            p.panelCard(card, setting_ == setting, 11, false, true);
            constexpr SettingsIcon icons[]{SettingsIcon::Speaker, SettingsIcon::Gear, SettingsIcon::Palette, SettingsIcon::Dpad};
            static_assert(std::size(icons) == SettingCategories.size());
            font.icon(canvas, icons[i], 49, y + 29, Secondary);
            p.text(tr(SettingCategories[i]), 73, y + 36, SettingsCategoryWidth, SettingsCategorySize);
            chevron(canvas, 402, y + 29, true);
            p.target(card, HitKind::Setting, unsigned(setting));
        }
        break;
    case SettingsPage::Dsee: {
        constexpr int modeY = SettingsRowsY + SettingsRowStep, gainY = modeY + SettingsRowStep;
        const bool available = tune_.dsee.available();
        const bool requested = tune_.dsee.status.requested_enabled;
        toggleRow(Setting::Dsee, SettingsRowsY, "DSEE HX",
            tr(available && !requested ? TextId::Off : dseeStatusLabel(tune_, artwork_.info)), available, requested);
        row(Setting::Mode, modeY);
        p.text(tr(TextId::DseeMode), 37, modeY + SettingsSingleBaseline, 159, 20, available ? White : Secondary);
        if (available) {
            const std::string_view labels[] = {tr(TextId::DseeLight), tr(TextId::DseeOptimal)};
            int right = 407;
            for (unsigned mode : {1u, 0u}) {
                if (!supportsDseeMode(tune_.dsee.status, mode))
                    continue;
                const int width = font.measure(labels[mode], 16) + 16;
                const bool selected = tune_.dsee.mode == mode;
                const Rect pill{float(right - width), float(modeY + (SettingsRowHeight - 32) / 2), float(width), 32};
                if (selected && canvas.uiGradient)
                    canvas.wheelFill(pill, 16, 92);
                else
                    canvas.box(pill, selected ? rgba(0x254652, 235) : Card, 16);
                const Color stroke = selected ? canvas.activeAccent : Rule;
                canvas.ring(pill, 16, selected ? 2 : 1, stroke, stroke,
                    selected ? 5 : 0);
                p.text(labels[mode], right - width, modeY + SettingsSingleBaseline, width, 16,
                    selected ? (canvas.uiGradient ? White : Cyan) : Secondary, TextAlign::Center);
                p.target(pill, HitKind::Mode, mode, 16);
                right -= width + 6;
            }
        } else {
            p.text("—", 252, modeY + SettingsSingleBaseline, 155, 18, Secondary, TextAlign::Right);
        }
        row(Setting::Gain, gainY);
        p.text(tr(GainLabel), 37, gainY + SettingsSingleBaseline, GainLabelWidth, GainLabelSize, tune_.gainAvailable ? White : Secondary);
        if (tune_.gainAvailable) {
            p.switchStatus(gainY, tune_.gainEnabled);
            p.toggle(363, gainY + (SettingsRowHeight - 24) / 2, tune_.gainEnabled);
        } else {
            p.text(tr(TextId::Unavailable), 285, gainY + SettingsSingleBaseline, 122, 17, Secondary, TextAlign::Right);
        }
        constexpr int audioY = gainY + SettingsRowStep;
        p.text(tr(TextId::AudioOutput), 37, audioY + SettingsSingleBaseline, 176, 20);
        p.text(tr(TextId::SystemAudout), 225, audioY + SettingsSingleBaseline, 182, 18, Secondary, TextAlign::Right);
        p.bar(audioY + SettingsRowHeight + 1);
        break;
    }
    case SettingsPage::Playback: {
        constexpr int startupY = SettingsRowsY + SettingsRowStep, resumeY = startupY + SettingsRowStep;
        const bool resumeAvailable = ready && tune_.resumeAvailable;
        toggleRow(Setting::Background, SettingsRowsY, tr(TextId::BackgroundMusic),
            tune_.configAvailable ? tr(TextId::OnGameChange) : tr(TextId::SdRequired),
            tune_.configAvailable, tune_.background);
        toggleRow(Setting::Startup, startupY, tr(TextId::MusicAutostart), tr(TextId::ChooseStartupPath),
            tune_.configAvailable, tune_.startup[0]);
        toggleRow(Setting::ResumeAfterSleep, resumeY, tr(ResumeLabel),
            resumeAvailable ? tr(TextId::OnWake) : tr(TextId::Unavailable), resumeAvailable, tune_.resumeEnabled);
        constexpr int stopY = resumeY + SettingsRowStep;
        row(Setting::Stop, stopY);
        p.text(tr(TextId::StopService), 37, stopY + SettingsTitleBaseline, 370, 20, ready ? White : Secondary);
        p.text(ready ? tr(TextId::RestartFromMenu) : tr(TextId::ServiceUnavailable), 37, stopY + SettingsDetailBaseline, 370, 17, Muted);
        break;
    }
    case SettingsPage::Appearance: {
        const auto choice = [&](Setting setting, int y, const char* label, std::string_view value) {
            row(setting, y);
            p.text(label, 37, y + SettingsSingleBaseline, 177, 20);
            p.text(value, 214, y + SettingsSingleBaseline, AppearanceValueWidth, AppearanceValueSize, Secondary, TextAlign::Right);
            chevron(canvas, 402, y + SettingsRowHeight / 2, true);
        };
        choice(Setting::Theme, SettingsRowsY, tr(TextId::Theme), themeLabel(appearance_.sony));
        choice(Setting::Gradient, SettingsRowsY + SettingsRowStep, tr(TextId::BorderGradient), appearance_.gradient ? tr(TextId::System) : tr(TextId::Off));
        constexpr int borderY = SettingsRowsY + 2 * SettingsRowStep;
        row(Setting::WindowBorder, borderY);
        p.text(tr(TextId::WindowBorder), 37, borderY + SettingsSingleBaseline, SettingsSwitchLabelWidth, SettingsLabelSize);
        p.switchStatus(borderY, appearance_.windowBorder);
        p.toggle(363, borderY + (SettingsRowHeight - 24) / 2, appearance_.windowBorder);
        constexpr int elementsY = SettingsRowsY + 3 * SettingsRowStep;
        toggleRow(Setting::UiGradient, elementsY, tr(TextId::UiGradient),
            tr(TextId::UiGradientDetail), true, appearance_.uiGradient);
        p.switchStatus(elementsY, appearance_.uiGradient);
        break;
    }
    case SettingsPage::Hotkeys: {
        const bool available = ready && tune_.hotkeysAvailable;
        const bool enabled = tune_.hotkeysMask & TuneHotkeysEnabled;
        for (const auto& item : HotkeyRows) {
            const int y = SettingsRowsY + (int(item.setting) - int(Setting::HotkeysEnabled)) * SettingsRowStep;
            const bool master = item.bit == TuneHotkeysEnabled;
            const bool dim = !master && !enabled;
            const bool value = tune_.hotkeysMask & item.bit;
            row(item.setting, y);
            p.text(tr(item.title), 37, y + SettingsTitleBaseline, SettingsSwitchLabelWidth, SettingsLabelSize,
                available && !dim ? White : Muted);
            p.text(tr(item.detail), 37, y + SettingsDetailBaseline, SettingsSwitchLabelWidth, HotkeyDetailSize,
                available && !dim ? Secondary : Muted);
            if (available) {
                p.switchStatus(y, value, dim ? Muted : Secondary);
                p.toggle(363, y + (SettingsRowHeight - 24) / 2, value, true, dim);
            } else if (master) {
                p.text(tr(TextId::Unavailable), 407 - HotkeyStatusWidth, y + SettingsSingleBaseline, HotkeyStatusWidth,
                    HotkeyDetailSize, Muted, TextAlign::Right);
            }
        }
        break;
    }
    }
    p.bar(FooterRuleY);
    p.hints(676, {{"B", fine_ && settingsPage_ == SettingsPage::Root ? TextId::Done : TextId::Back},
        {"A", fine_ ? TextId::StepFive : TextId::Select}, {"L/R", TextId::Tabs}});
    p.hints(694, {{"←/→", fine_ ? TextId::StepOne : TextId::Change}});
}

void OverlayUi::drawDialog(Canvas& canvas, FontAtlas& font) {
    if (dialog_ == Dialog::Keyboard || dialog_ == Dialog::Destination) {
        drawPlaylistDialog(canvas, font);
        return;
    }
    Painter p{canvas, font, phase_, language_, &hits_, pressed_};
    if (dialog_ == Dialog::PlaylistMenu) {
        p.panelDialog({26, 185, 396, 334});
        p.center(gridSelection().name.data(), 231, 25);
        constexpr TextId labels[] = {TextId::SetCover, TextId::ResetCover, TextId::Rename, TextId::Delete};
        for (unsigned i = 0; i < std::size(labels); ++i) {
            const float y = 252 + i * 56;
            p.panelCard({44, y, 360, 48}, menuIndex_ == i, 11, i == 3);
            p.text(tr(labels[i]), 58, y + 31, 332, 20,
                i == 3 && menuIndex_ == i ? rgba(0xffa4aa) : White);
            p.target({44, y, 360, 48}, HitKind::Menu, i);
        }
        p.footer({{"B", TextId::Back}, {"A", TextId::Select}});
        return;
    }
    TextId title, confirm;
    const char* detail;
    switch (dialog_) {
    case Dialog::Clear:
        title = TextId::ClearQueueQuestion;
        detail = tr(TextId::ClearQueueDetail);
        confirm = TextId::Clear;
        break;
    case Dialog::Stop:
        title = TextId::StopServiceQuestion;
        detail = tr(TextId::StopServiceDetail);
        confirm = TextId::Stop;
        break;
    case Dialog::Replace:
        title = TextId::ReplaceQueueQuestion;
        detail = tr(TextId::ReplaceQueueDetail);
        confirm = TextId::Play;
        break;
    case Dialog::DeleteList:
        title = TextId::DeletePlaylistQuestion;
        detail = playlistScreen_ == PlaylistScreen::Catalog ? gridSelection().name.data() : list_.name.data();
        confirm = TextId::Delete;
        break;
    case Dialog::ClearSaved:
        title = TextId::ClearPlaylistQuestion;
        detail = list_.name.data();
        confirm = TextId::Clear;
        break;
    case Dialog::ResetCounts:
        title = TextId::ResetCountsQuestion;
        detail = tr(TextId::Frequent);
        confirm = TextId::Reset;
        break;
    case Dialog::Shuffle:
        title = tune_.shuffle == TuneShuffleMode_On ? TextId::RestoreOrderQuestion : TextId::ShuffleQuestion;
        detail = tr(TextId::TrackMayRestart);
        confirm = TextId::Apply;
        break;
    default:
        return;
    }
    p.panelDialog({26, 251, 396, 196});
    p.center(tr(title), 306, 24);
    p.center(detail, 340, 18, Secondary);
    p.panelCard({45, 375, 168, 50}, !confirm_);
    p.panelCard({234, 375, 168, 50}, confirm_, 11, dialog_ == Dialog::DeleteList);
    p.text(tr(TextId::Cancel), 45, 407, 168, 21, White, TextAlign::Center);
    p.text(tr(confirm), 234, 407, 168, 21,
        confirm_ && dialog_ == Dialog::DeleteList ? rgba(0xffa4aa) : White, TextAlign::Center);
    p.target({45, 375, 168, 50}, HitKind::Confirm, 0);
    p.target({234, 375, 168, 50}, HitKind::Confirm, 1);
    p.footer({{"B", TextId::Cancel}, {"A", TextId::Select}, {"←/→", TextId::Option}});
}

void OverlayUi::drawPlaylistDialog(Canvas& canvas, FontAtlas& font) {
    Painter p{canvas, font, phase_, language_, &hits_, pressed_};
    if (dialog_ == Dialog::Destination) {
        p.panelDialog({26, 120, 396, 487});
        p.center(tr(TextId::AddWhere), 160, 25);
        p.text(addPath_.data(), 41, 187, 366, 17, Secondary);
        const unsigned extra = !list_.first;
        hits_.add({38, 200, 372, 411}, HitKind::Scroll);
        for (unsigned i = 0; i < list_.count + extra; ++i) {
            const auto label = (extra && i == 0) ? tr(TextId::ToQueue) : list_.lists[i - extra].name.data();
            const float y = 202.0f + 42 * i;
            if (listIndex_ == i)
                p.panelCard({38, y, 372, 38}, true);
            else
                canvas.box({42, y + 39, 364, 1}, Rule);
            p.text(label, 51, y + 26, 346, 20, White, TextAlign::Left,
                marquee(font, label, 346, 20, listIndex_ == i), 44);
            p.target({38, y, 372, 38}, HitKind::Destination, i);
        }
        p.footer({{"B", TextId::Cancel}, {"A", TextId::Add}, {"↑/↓", TextId::List}});
        return;
    }

    p.panelDialog({26, 134, 396, 418});
    p.center(rename_ ? tr(TextId::PlaylistName) : tr(TextId::NewPlaylist), 172, 26);
    canvas.box({39, 191, 370, 46}, rgba(0x090f18), 8);
    const std::string_view value = draft_[0] ? draft_.data() : tr(TextId::EmptyAutoName);
    const int scroll = std::max(0, font.measure(value, 21) - 344);
    p.text(value, 51, 220, 344, 21, draft_[0] ? White : Muted, TextAlign::Left, scroll);

    const auto keys = keyboardKeys(russian_, capital_);
    for (unsigned i = 0; i < keys.size(); ++i) {
        const Rect bounds{39.0f + (i % KeyboardColumns) * 37, 257.0f + (i / KeyboardColumns) * 43, 34, 37};
        p.button(bounds, i == keyIndex_, 6);
        char glyph[3]{};
        encodeKey(keys[i], glyph);
        p.text(glyph, bounds.x, bounds.y + 26, bounds.w, 19, White, TextAlign::Center);
        p.target(bounds, HitKind::Key, i, 6);
    }
    p.text(russian_ ? tr(TextId::Russian) : tr(TextId::English), 42, 527, 200, 18, Secondary);
    p.text(capital_ ? tr(TextId::Uppercase) : tr(TextId::Lowercase), 265, 527, 140, 18, Secondary, TextAlign::Right);
    p.hints(598, {{"L", TextId::KeyboardLanguage}, {"R", TextId::KeyboardCase}, {"X", TextId::Backspace}, {"Y", TextId::Space}});
    p.footer({{"B", TextId::Cancel}, {"A", TextId::Character}, {"ZL", TextId::Done}, {"ZR", TextId::AutoName}});
}

void logUiMetrics(FontAtlas& font, UiLanguage language) {
    const auto tr = [language](TextId id) { return text(language, id); };
    const auto measure = [&](std::string_view text, int size) { return font.measure(text, size); };
    const auto hintMeasure = [&]<class Label>(Label label, int size) {
        if constexpr (std::is_same_v<Label, TextId>)
            return measure(tr(label), size);
        else
            return measure(label, size);
    };
    const auto check = [&](const char* label, std::initializer_list<LocalizedHint> row) {
        const int size = hintSize(row, hintMeasure);
        logLine("UI %s width=%d slot=%d font=%d", label, hintRowWidth(row, size, hintMeasure), Width, size);
    };
    check("player footer", {{"B", TextId::Back}, {"X", TextId::Drawer}, {"L/R", TextId::Tabs}, {"Y", TextId::Play}});
    check("drawer footer", {{"B", TextId::Close}, {"A", TextId::Select}, {"Y", TextId::PlayerCard}, {"←/→", TextId::Volume}});
    check("files footer 1", {{"B", TextId::Up}, {"A", TextId::OpenOrAdd}, {"L/R", TextId::Tabs}});
    check("files footer 2", {{"X", TextId::AddFolder}, {"ZR", TextId::Autostart}});
    check("settings footer", {{"B", TextId::Back}, {"A", TextId::Select}, {"L/R", TextId::Tabs}});
    check("queue footer", {{"A", TextId::Play}, {"X", TextId::Remove}, {"ZL", TextId::Clear}});
    check("saved footer", {{"B", TextId::Back}, {"Y", TextId::Play}, {"X", TextId::Remove}, {"←/→", TextId::Order}});
    check("keyboard footer", {{"B", TextId::Cancel}, {"A", TextId::Character}, {"ZL", TextId::Done}, {"ZR", TextId::AutoName}});
    check("collection new", {{"B", TextId::Back}, {"A", TextId::Name}, {"Y", TextId::AutoName}, {"L/R", TextId::Tabs}});
    check("collection open", {{"B", TextId::Back}, {"A", TextId::Open}, {"L/R", TextId::Tabs}});
    check("saved footer 2", {{"A", TextId::Clear}, {"ZR", TextId::Name}, {"ZL", TextId::Delete}, {"L/R", TextId::Tabs}});
    check("frequent footer 1", {{"B", TextId::Back}, {"A", TextId::PlayFromHere}, {"Y", TextId::PlayFromStart}});
    check("frequent footer 2", {{"ZL", TextId::ResetShort}, {"L/R", TextId::Tabs}});
    const auto tabs = fitTabs(language, measure);
    logLine("UI tabs widths=%d/%d/%d/%d used=%d slot=%d font=%d glow=7",
        tabs.widths[0], tabs.widths[1], tabs.widths[2], tabs.widths[3], tabs.used, Width, tabs.size);
    logLine("UI 100%% width=%d slot=%d", font.measure("100%", 20), SettingsValueWidth);
    logLine("UI drawer volume label width=%d slot=%d value 100%% width=%d slot=%d",
        measure(tr(DrawerVolumeLabel), DrawerVolumeLabelSize), DrawerVolumeLabelWidth,
        measure("100%", DrawerVolumeValueSize), DrawerVolumeValueWidth);
    logLine("UI frequent tile width=%d slot=176", measure(tr(TextId::Frequent), 17));
    const auto settingsWidth = [&](std::string_view label, int size, int slot) {
        const int width = measure(label, size);
        logLine("UI settings %.*s width=%d slot=%d font=%d clipped=%u",
            int(label.size()), label.data(), width, slot, size, unsigned(width > slot));
    };
    for (auto page : {SettingsPage::Dsee, SettingsPage::Playback, SettingsPage::Appearance, SettingsPage::Hotkeys})
        settingsWidth(tr(settingsSection(page).title), SettingsHeadingSize, SettingsHeadingWidth);
    for (auto category : SettingCategories)
        settingsWidth(tr(category), SettingsCategorySize, SettingsCategoryWidth);
    settingsWidth(tr(ResumeLabel), SettingsLabelSize, SettingsLabelWidth);
    settingsWidth(tr(GainLabel), GainLabelSize, GainLabelWidth);
    settingsWidth(tr(TextId::UiGradient), SettingsLabelSize, SettingsLabelWidth);
    settingsWidth(tr(TextId::UiGradientDetail), 17, SettingsLabelWidth);
    settingsWidth(themeLabel(false), AppearanceValueSize, AppearanceValueWidth);
    settingsWidth(themeLabel(true), AppearanceValueSize, AppearanceValueWidth);
    for (const auto& item : HotkeyRows) {
        settingsWidth(tr(item.title), SettingsLabelSize, SettingsSwitchLabelWidth);
        settingsWidth(tr(item.detail), HotkeyDetailSize, SettingsSwitchLabelWidth);
    }
    for (auto label : {tr(TextId::On), tr(TextId::Off)})
        settingsWidth(label, HotkeyDetailSize, 64);
    settingsWidth(tr(TextId::Unavailable), HotkeyDetailSize, HotkeyStatusWidth);
    FolderCaption caption;
    for (const auto* path : {"/", "/music/ost", "/Music/K_DA FIRESTARTER",
            "/Music/[FILM-OST] KPop Demon Hunters (2025) [FLAC] [24bit, 48kHz]/OST/Избранное"}) {
        const auto label = folderCaption(path, caption, font);
        const int width = measure(label, FilesPathSize);
        logLine("UI files path=%.*s width=%d slot=%d clipped=%u",
            int(label.size()), label.data(), width, FilesPathWidth, unsigned(width > FilesPathWidth));
    }
    for (const auto* format : {"MP3 44.1 kHz / 320 kbps", "MP3 48 kHz / 202 kbps", "MP3 48 kHz"})
        logLine("UI %s + DSEE width=%d slot=%d", format,
            font.measure(format, 17) + font.measure("DSEE", 14) + 19, Width);
}

} // namespace stage1
