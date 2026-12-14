#include "../source/settings.hpp"

#include <cassert>

using namespace stage1;

int main() {
    auto current = Setting::Music;
    for (auto expected : {Setting::Game, Setting::DefaultGame, Setting::CategoryDsee,
            Setting::CategoryPlayback, Setting::CategoryAppearance, Setting::CategoryHotkeys}) {
        current = moveSetting(SettingsPage::Root, current, 1);
        assert(current == expected);
    }
    assert(moveSetting(SettingsPage::Root, current, 1) == current);
    for (auto page : {SettingsPage::Dsee, SettingsPage::Playback, SettingsPage::Appearance, SettingsPage::Hotkeys}) {
        const auto first = settingsSection(page).first;
        assert(moveSetting(page, first, -1) == Setting::DefaultGame);
        assert(moveSetting(page, Setting::DefaultGame, 1) == first);
        const auto last = settingsSection(page).last;
        assert(moveSetting(page, last, 1) == last);
        assert(categoryPage(settingsCategory(page)) == page);
    }
}
