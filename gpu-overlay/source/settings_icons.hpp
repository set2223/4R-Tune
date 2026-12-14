#pragma once

#include <algorithm>
#include <cmath>
#include "frame.hpp"

namespace stage1 {

enum class SettingsIcon { Game, DefaultGame, Speaker, Gear, Palette, Dpad, Folder, Track, Back, Count };
inline constexpr int SettingsIconSize = 24;

inline bool settingsIconContains(SettingsIcon icon, float x, float y) {
    const auto disk = [=](float cx, float cy, float r) {
        return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
    };
    const auto ellipse = [=](float cx, float cy, float rx, float ry) {
        const float u = (x - cx) / rx, v = (y - cy) / ry;
        return u * u + v * v <= 1.f;
    };
    const auto stroke = [&](Point a, Point b, float r) {
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float t = std::clamp(((x - a.x) * dx + (y - a.y) * dy) / (dx * dx + dy * dy), 0.f, 1.f);
        return disk(a.x + t * dx, a.y + t * dy, r);
    };
    switch (icon) {
    case SettingsIcon::Game:
    case SettingsIcon::DefaultGame: {
        const bool joystick = icon == SettingsIcon::DefaultGame;
        const float cy = joystick ? 15.5f : 11.f;
        const bool body = stroke({7, cy}, {17, cy}, 4.f)
            || (!joystick && (stroke({6.5f, 11}, {5, 16.7f}, 3.1f)
                || stroke({17.5f, 11}, {19, 16.7f}, 3.1f)));
        const bool buttons = stroke({5.5f, cy}, {9.5f, cy}, .75f)
            || stroke({7.5f, cy - 2}, {7.5f, cy + 2}, .75f)
            || disk(15.8f, cy + 1.2f, 1.f) || disk(18.3f, cy - 1.2f, 1.f);
        return (body && !buttons) || (joystick && (disk(12, 5.7f, 2.8f)
            || stroke({12, 7}, {12, 12}, 1.15f)));
    }
    case SettingsIcon::Speaker: {
        const float d = std::hypot(x - 10.1f, y - 12);
        const bool waves = x > 12.8f && (std::abs(d - 6.3f) < .85f || std::abs(d - 10.2f) < .85f)
            && std::abs(y - 12) < (x - 10.1f) * .85f;
        return waves || (x >= 2.6f && x <= 6.5f && std::abs(y - 12) <= 3.f)
            || (x >= 6.f && x <= 11.6f && std::abs(y - 12) <= 3.f + (x - 6.f) * .78f);
    }
    case SettingsIcon::Gear: {
        const float dx = x - 12, dy = y - 12;
        const float d = std::hypot(dx, dy);
        constexpr float Sector = .7853981634f;
        const bool tooth = std::abs(std::remainder(std::atan2(dy, dx), Sector)) < .16f;
        return d >= 4.2f && (d <= 8.3f || (d <= 10.6f && tooth));
    }
    case SettingsIcon::Palette:
        return ellipse(11.9f, 11.7f, 10.2f, 9.6f) && !ellipse(18.7f, 18, 5.6f, 4.5f)
            && !disk(6, 11.5f, 1.4f) && !disk(8.7f, 6.9f, 1.4f)
            && !disk(13.4f, 6.4f, 1.4f) && !disk(17.6f, 9.5f, 1.4f);
    case SettingsIcon::Dpad: {
        const bool cross = stroke({5.5f, 12}, {18.5f, 12}, 3.9f)
            || stroke({12, 5.5f}, {12, 18.5f}, 3.9f);
        return cross && !disk(12, 12, 2.45f);
    }
    case SettingsIcon::Folder: {
        const float dx = x - std::clamp(x, 4.6f, 19.4f);
        const float dy = y - std::clamp(y, 10.1f, 18.3f);
        const bool body = dx * dx + dy * dy <= 2.6f * 2.6f;
        const bool tab = stroke({4.5f, 6}, {9.7f, 6}, 1.8f)
            || stroke({9.7f, 6}, {12.1f, 8.3f}, 1.8f) || (x >= 2.7f && x < 11 && y >= 6 && y < 10);
        return (body || tab) && !(x >= 4.7f && x <= 19.3f && y > 9.6f && y < 10.8f);
    }
    case SettingsIcon::Track:
        return ellipse(5.8f, 18.2f, 3.9f, 2.9f) || ellipse(16.6f, 15.1f, 3.9f, 2.9f)
            || stroke({8.6f, 17.1f}, {8.6f, 7.3f}, 1.2f)
            || stroke({19.5f, 14.2f}, {19.5f, 4.3f}, 1.2f)
            || stroke({8.6f, 7.4f}, {19.5f, 4.4f}, 1.7f);
    case SettingsIcon::Back:
        return stroke({4.5f, 12}, {20.5f, 12}, 1.5f)
            || stroke({4.5f, 12}, {11.3f, 5.2f}, 1.5f)
            || stroke({4.5f, 12}, {11.3f, 18.8f}, 1.5f);
    case SettingsIcon::Count:
        return false;
    }
    return false;
}

inline unsigned char settingsIconAlpha(SettingsIcon icon, int x, int y) {
    constexpr int Samples = 4;
    unsigned covered = 0;
    for (int sy = 0; sy < Samples; ++sy)
        for (int sx = 0; sx < Samples; ++sx)
            covered += settingsIconContains(icon, x + (sx + .5f) / Samples, y + (sy + .5f) / Samples);
    return (covered * 255 + Samples * Samples / 2) / (Samples * Samples);
}

}
