#pragma once

#include <array>
#include <initializer_list>
#include <string_view>

#include "i18n.hpp"

namespace stage1 {

inline constexpr int ContentLeft = 26, ContentWidth = 396;
inline constexpr int HintGap = 12, HintInset = 7, HintLabelGap = 6, HintMinBadge = 22;
inline constexpr int SettingsValueWidth = 60;
inline constexpr int HeaderRuleY = 60, FooterRuleY = 660;
inline constexpr int TabCenterY = 34, TabBaseline = 41, TabHeight = 30, TabHitHeight = 36;
inline constexpr int ListTop = HeaderRuleY + 20;
inline constexpr int DrawerTop = 235, DrawerAnimationMs = 160;
inline constexpr int DrawerQueueY = 389, DrawerRowHeight = 42;
inline constexpr int CoverY = 98, ProgressX = 39, ProgressWidth = 370, ProgressY = 485;
inline constexpr int DrawerVolumeX = 42, DrawerVolumeWidth = 160;
inline constexpr auto DrawerVolumeLabel = TextId::VolumeShort;
inline constexpr int DrawerVolumeLabelX = 65, DrawerVolumeLabelWidth = 76, DrawerVolumeLabelSize = 19;
inline constexpr int DrawerVolumeValueX = 146, DrawerVolumeValueWidth = 60, DrawerVolumeValueSize = 16;
inline constexpr int SettingsVolumeX = 39, SettingsVolumeWidth = 369;
inline constexpr int TransportY = 566, DrawerHandleY = 640, DrawerHandleTop = 616;
inline constexpr int SettingsVolumeHeight = 60, SettingsSliderOffset = 45;
inline constexpr int SettingsGameVolumeHeight = 70, SettingsGameSliderOffset = 55;
inline constexpr int SettingsVolumeDetailBaseline = 39;
inline constexpr std::array<int, 3> SettingsVolumeY{124, 188, 262};
inline constexpr int SettingsHeadingY = 334, SettingsHeadingHeight = 42;
inline constexpr int SettingsRowsY = 380, SettingsRowStep = 66, SettingsRowHeight = 64;
inline constexpr int SettingsSingleBaseline = 38;
inline constexpr int SettingsTitleBaseline = 28, SettingsDetailBaseline = 48;
inline constexpr int SettingsHeadingWidth = 355, SettingsHeadingSize = 20;
inline constexpr int SettingsCategoryWidth = 316, SettingsCategorySize = 20;
inline constexpr int SettingsLabelWidth = 306, SettingsLabelSize = 20;
inline constexpr int SettingsSwitchLabelWidth = 244;
inline constexpr int FilesPathX = 36, FilesPathWidth = 373, FilesPathSize = 21;
inline constexpr int HotkeyStatusWidth = 112, HotkeyDetailSize = 17;
inline constexpr auto ResumeLabel = TextId::Resume;
inline constexpr int AppearanceValueWidth = 175, AppearanceValueSize = 19;
inline constexpr int GainLabelWidth = 246, GainLabelSize = 18;
inline constexpr auto GainLabel = TextId::Gain;
static_assert(SettingsRowsY + 3 * SettingsRowStep + SettingsRowHeight < FooterRuleY);
inline constexpr int TabGap = 5, TabPadding = 7;
inline constexpr std::array TabLabels{
    TextId::TabPlayer, TextId::TabPlaylist, TextId::TabFiles, TextId::TabSettings
};

struct TabMetrics {
    std::array<int, TabLabels.size()> widths{};
    int size = 0, used = 0;
};

template<class Measure>
TabMetrics fitTabs(UiLanguage language, Measure measure) {
    TabMetrics tabs;
    for (int size = 19; size >= 12; --size) {
        tabs.size = size;
        tabs.used = TabGap * (TabLabels.size() - 1);
        for (unsigned i = 0; i < TabLabels.size(); ++i) {
            tabs.widths[i] = measure(text(language, TabLabels[i]), size) + TabPadding * 2;
            tabs.used += tabs.widths[i];
        }
        if (tabs.used <= ContentWidth)
            break;
    }
    return tabs;
}

template<class Label>
struct KeyHint { std::string_view key; Label label; };

using Hint = KeyHint<std::string_view>;
using LocalizedHint = KeyHint<TextId>;

template<class Measure>
int badgeWidth(std::string_view key, int size, Measure measure) {
    const int width = measure(key, size - 3) + HintInset * 2;
    return width < HintMinBadge ? HintMinBadge : width;
}

template<class Measure, class Label = std::string_view>
int hintRowWidth(std::initializer_list<KeyHint<Label>> row, int size, Measure measure) {
    int width = 0;
    for (const auto& hint : row) {
        if (width)
            width += HintGap;
        width += badgeWidth(hint.key, size, measure) + HintLabelGap + measure(hint.label, size);
    }
    return width;
}

template<class Measure, class Label = std::string_view>
int hintSize(std::initializer_list<KeyHint<Label>> row, Measure measure) {
    for (int size = 17; size > 12; --size) {
        if (hintRowWidth(row, size, measure) <= ContentWidth)
            return size;
    }
    return 12;
}

} // namespace stage1
