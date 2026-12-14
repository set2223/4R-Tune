#pragma once

#include <algorithm>
#include <array>
#include "hotkeys_wire.h"
#include "i18n.hpp"

namespace stage1 {

enum class SettingsPage { Root, Dsee, Playback, Appearance, Hotkeys };
enum class Setting {
    Music, Game, DefaultGame, CategoryDsee, CategoryPlayback, CategoryAppearance, CategoryHotkeys,
    Dsee, Mode, Gain, Background, Startup, ResumeAfterSleep, Stop, Theme, Gradient, WindowBorder, UiGradient,
    HotkeysEnabled, HotkeyPlayback, HotkeyVolume, HotkeyPause
};

struct SettingsSection {
    TextId title;
    Setting first, last;
};

constexpr SettingsSection settingsSection(SettingsPage page) {
    constexpr SettingsSection sections[]{
        {TextId::CategoriesHeading, Setting::CategoryDsee, Setting::CategoryHotkeys},
        {TextId::DseeHeading, Setting::Dsee, Setting::Gain},
        {TextId::PlaybackHeading, Setting::Background, Setting::Stop},
        {TextId::AppearanceHeading, Setting::Theme, Setting::UiGradient},
        {TextId::HotkeysHeading, Setting::HotkeysEnabled, Setting::HotkeyPause},
    };
    return sections[unsigned(page)];
}

inline constexpr std::array SettingCategories{
    TextId::DseeCategory, TextId::PlaybackCategory, TextId::AppearanceCategory, TextId::HotkeysCategory
};

struct HotkeyRow {
    Setting setting;
    unsigned bit;
    TextId title;
    TextId detail;
};

inline constexpr HotkeyRow HotkeyRows[]{
    {Setting::HotkeysEnabled, TuneHotkeysEnabled, TextId::HotkeysCategory, TextId::HotkeysEnabledDetail},
    {Setting::HotkeyPlayback, TuneHotkeyPlayback, TextId::HotkeyPlayback, TextId::HotkeyPlaybackDetail},
    {Setting::HotkeyVolume, TuneHotkeyVolume, TextId::HotkeyVolume, TextId::HotkeyVolumeDetail},
    {Setting::HotkeyPause, TuneHotkeyPause, TextId::HotkeyPause, TextId::HotkeyPauseDetail},
};

constexpr SettingsPage categoryPage(Setting category) {
    return SettingsPage(unsigned(category) - unsigned(Setting::CategoryDsee) + 1);
}

constexpr Setting settingsCategory(SettingsPage page) {
    return Setting(unsigned(Setting::CategoryDsee) + unsigned(page) - 1);
}

constexpr Setting moveSetting(SettingsPage page, Setting current, int direction) {
    constexpr int volumeRows = int(Setting::DefaultGame) + 1;
    const auto section = settingsSection(page);
    const int first = int(section.first);
    const int index = int(current) < volumeRows ? int(current) : volumeRows + int(current) - first;
    const int next = std::clamp(index + direction, 0, volumeRows + int(section.last) - first);
    return Setting(next < volumeRows ? next : first + next - volumeRows);
}

}
