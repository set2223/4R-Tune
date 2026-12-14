void testSettings(Scene& scene) {
    auto& ui = scene.ui;
    auto& client = scene.client;
    client.published_.configAvailable = true;
    client.published_.gameVolumeAvailable = true;
    std::strcpy(client.published_.gameName.data(), "Test Game");
    scene.step();

    const auto pad = [&](Input input) { scene.step({true}, input); };
    const auto touch = [&](Setting setting) { scene.tap(HitKind::Setting, unsigned(setting)); };
    const auto focused = [&](Setting setting) { assert(ui.setting_ == setting); };
    const auto volumes = [&] {
        for (unsigned i = 0; i < SettingsVolumeY.size(); ++i) {
            const auto hit = scene.find(HitKind::SettingVolume, i);
            assert(hit.y == SettingsVolumeY[i] +
                (i == unsigned(Setting::Game) ? SettingsGameSliderOffset : SettingsSliderOffset) - 6);
            assert(hit.y >= HeaderRuleY && hit.y + hit.h <= SettingsHeadingY);
        }
    };
    const auto rows = [&](SettingsPage page) {
        const auto section = settingsSection(page);
        for (unsigned i = unsigned(section.first); i <= unsigned(section.last); ++i) {
            const auto hit = scene.find(HitKind::Setting, i);
            assert(hit.y >= SettingsRowsY && hit.y + hit.h < FooterRuleY);
            assert(hit.y == SettingsRowsY + int(i - unsigned(section.first)) * SettingsRowStep);
            if (page != SettingsPage::Root)
                assert(hit.h == SettingsRowHeight);
        }
    };

    assert(ui.settingsPage_ == SettingsPage::Root);
    rows(SettingsPage::Root);
    volumes();
    focused(Setting::Music);
    for (auto expected : {Setting::Game, Setting::DefaultGame, Setting::CategoryDsee}) {
        pad({.down = true});
        focused(expected);
    }
    pad({.select = true});
    assert(ui.settingsPage_ == SettingsPage::Dsee);
    focused(Setting::Dsee);
    rows(SettingsPage::Dsee);
    volumes();
    pad({.up = true});
    focused(Setting::DefaultGame);
    pad({.right = true});
    assert(scene.pop().action == TuneAction::DefaultVolume);
    scene.tap(HitKind::SettingVolume, unsigned(Setting::Music));
    assert(scene.pop().action == TuneAction::SetMusicVolume);
    touch(Setting::Dsee);
    assert(scene.pop().action == TuneAction::DseeToggle);
    scene.tap(HitKind::Mode, 0);
    const auto mode = scene.pop();
    assert(mode.action == TuneAction::DseeMode && mode.value == 0);
    assert(ui.hits_.at(401, SettingsRowsY + 3 * SettingsRowStep + 30).kind == HitKind::None);
    pad({.back = true});
    assert(ui.tab_ == Tab::Settings && ui.settingsPage_ == SettingsPage::Root);
    focused(Setting::CategoryDsee);
    touch(Setting::CategoryDsee);
    scene.tap(HitKind::SettingsBack);
    focused(Setting::CategoryDsee);

    touch(Setting::CategoryPlayback);
    assert(ui.settingsPage_ == SettingsPage::Playback);
    focused(Setting::Background);
    rows(SettingsPage::Playback);
    volumes();
    touch(Setting::Background);
    assert(scene.pop().action == TuneAction::ToggleBackground);
    touch(Setting::Startup);
    assert(ui.tab_ == Tab::Files);
    pad({.back = true});
    assert(ui.tab_ == Tab::Settings && ui.settingsPage_ == SettingsPage::Playback);
    focused(Setting::Startup);
    pad({.down = true});
    focused(Setting::ResumeAfterSleep);
    pad({.select = true});
    touch(Setting::ResumeAfterSleep);
    assert(client.queued_ == 0);
    client.published_.resumeAvailable = true;
    scene.step();
    pad({.select = true});
    assert(scene.pop().action == TuneAction::ToggleResumeAfterSleep);
    touch(Setting::ResumeAfterSleep);
    assert(scene.pop().action == TuneAction::ToggleResumeAfterSleep);
    touch(Setting::Stop);
    assert(ui.dialog_ == Dialog::Stop);
    pad({.back = true});
    assert(ui.dialog_ == Dialog::None && ui.settingsPage_ == SettingsPage::Playback);
    scene.tap(HitKind::SettingsBack);
    focused(Setting::CategoryPlayback);
    pad({.select = true});
    pad({.back = true});
    focused(Setting::CategoryPlayback);

    pad({.down = true});
    focused(Setting::CategoryAppearance);
    pad({.select = true});
    assert(ui.settingsPage_ == SettingsPage::Appearance);
    focused(Setting::Theme);
    rows(SettingsPage::Appearance);
    volumes();
    assert(themeLabel(ui.appearance().sony) == "Sony Player");
    pad({.select = true});
    assert(themeLabel(ui.appearance().sony) == "Latitude" && !ui.artTicket_ && !ui.pendingBackdrop_);
    touch(Setting::Theme);
    assert(themeLabel(ui.appearance().sony) == "Sony Player");
    touch(Setting::Gradient);
    assert(ui.appearance().gradient);
    touch(Setting::WindowBorder);
    assert(!ui.appearance().windowBorder);
    pad({.select = true});
    assert(ui.appearance().windowBorder);
    pad({.down = true});
    focused(Setting::UiGradient);
    pad({.select = true});
    assert(!ui.appearance().uiGradient);
    touch(Setting::UiGradient);
    assert(ui.appearance().uiGradient);
    pad({.up = true});
    pad({.nextTab = true});
    assert(ui.tab_ == Tab::Player);
    pad({.prevTab = true});
    assert(ui.tab_ == Tab::Settings && ui.settingsPage_ == SettingsPage::Appearance);
    focused(Setting::WindowBorder);
    scene.tap(HitKind::Tab, unsigned(Tab::Player));
    scene.tap(HitKind::Tab, unsigned(Tab::Settings));
    focused(Setting::WindowBorder);
    scene.tap(HitKind::SettingsBack);
    focused(Setting::CategoryAppearance);
    touch(Setting::CategoryAppearance);
    pad({.back = true});
    focused(Setting::CategoryAppearance);

    // A vertical swipe over the pinned page cannot scroll or invoke a category.
    scene.step({true, 1, 0, 150, SettingsRowsY + 20});
    scene.step({true, 1, 0, 150, SettingsHeadingY - 15});
    scene.step();
    assert(ui.settingsPage_ == SettingsPage::Root);
    focused(Setting::CategoryAppearance);
    logUiMetrics(scene.font);
    assert(stage1::settingsMetrics.size() >= 10);
    for (const auto& line : stage1::settingsMetrics) {
        if (line.find("clipped=") != std::string::npos) {
            assert(line.ends_with("clipped=0"));
            std::puts(line.c_str());
        }
    }
    std::puts("Pinned settings: gamepad and touch, three submenus, two back paths, tab focus, DSEE and sleep toggles PASS");

    touch(Setting::CategoryPlayback);
}
