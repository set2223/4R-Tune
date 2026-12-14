// Reuse the production UI and host service fixtures, but run a focused matrix.
#define STAGE1_I18N_FIXTURE_ONLY
#include "appearance_hotfix.cpp"
#include "playlist_keyboard.hpp"
#include <cstdlib>
#include <climits>

static u64 armTicksToNs(u64 ticks) { return ticks * 1'000'000'000 / armGetSystemTickFreq(); }
#include "../../source/frame_test.cpp"

namespace {
bool auditing = false;
bool stress = false;
unsigned textCalls = 0, clipped = 0, scrolled = 0, glyphLimited = 0;
struct WidthStats { int maximum = 0, minSlack = INT_MAX; unsigned count = 0; };
WidthStats widths[2]; // settings text, notices; other rows use logUiMetrics.
WidthStats hintWidths;
int widthGroup = -1;
std::string_view expectedNotice;
struct SettingTextSample {
    std::array<char, 256> value{};
    SettingsPage page{};
    int x = 0, baseline = 0, width = 0, size = 0, measured = 0, scroll = 0;
};
std::array<SettingTextSample, 2048> settingSamples{};
unsigned settingSampleCount = 0;
bool captureSettings = false;
SettingsPage capturedPage{};
}

namespace stage1 {
void auditUiHints(int width, int slot) {
    if (!auditing)
        return;
    ++hintWidths.count;
    hintWidths.maximum = std::max(hintWidths.maximum, width);
    hintWidths.minSlack = std::min(hintWidths.minSlack, slot - width);
    assert(width <= slot);
}

void auditUiText(std::string_view value, int width, int size, int scroll,
                 unsigned glyphLimit, int measured, int x, int baseline) {
    if (captureSettings && baseline >= 80 && baseline < FooterRuleY && x >= 37) {
        assert(settingSampleCount < settingSamples.size() && value.size() < settingSamples[0].value.size());
        auto& sample = settingSamples[settingSampleCount++];
        sample = {};
        std::memcpy(sample.value.data(), value.data(), value.size());
        sample.page = capturedPage;
        sample.x = x; sample.baseline = baseline; sample.width = width;
        sample.size = size; sample.measured = measured; sample.scroll = scroll;
    }
    if (!auditing)
        return;
    ++textCalls;
    if (widthGroup >= 0 && (widthGroup != 1 || value == expectedNotice)) {
        auto& stats = widths[widthGroup];
        stats.maximum = std::max(stats.maximum, measured);
        stats.minSlack = std::min(stats.minSlack, width - measured);
        ++stats.count;
    }
    if (scroll > 0)
        ++scrolled;
    if (measured > width && scroll == 0) {
        ++clipped;
        if (!stress)
            std::printf("CLIPPED '%.*s' measured=%d slot=%d size=%d\n",
                int(value.size()), value.data(), measured, width, size);
    }
    unsigned glyphs = 0;
    for (size_t pos = 0; pos < value.size();) {
        const auto item = utf8Next(value, pos);
        pos = item.next;
        if (item.codepoint != ' ' && ++glyphs == glyphLimit && pos < value.size()) {
            ++glyphLimited;
            if (!stress)
                std::printf("GLYPH LIMIT '%.*s' limit=%u\n", int(value.size()), value.data(), glyphLimit);
            break;
        }
    }
}
}

namespace {

void checkSettingsSlots(UiLanguage language) {
    Scene scene;
    scene.ui.language_ = language;
    scene.ui.tab_ = Tab::Settings;
    scene.ui.tune_.state = TuneState::Ready;
    scene.ui.tune_.musicVolume = scene.ui.tune_.gameVolume = scene.ui.tune_.defaultVolume = 1.0f;
    scene.ui.tune_.gameVolumeAvailable = true;
    settingSampleCount = 0;
    captureSettings = true;
    const auto drawPage = [&](SettingsPage page) {
        scene.ui.settingsPage_ = capturedPage = page;
        assert(scene.draw() < MaxQuads);
    };
    drawPage(SettingsPage::Root);
    for (bool enabled : {false, true}) {
        scene.ui.tune_.configAvailable = scene.ui.tune_.resumeAvailable = enabled;
        scene.ui.tune_.gainAvailable = scene.ui.tune_.hotkeysAvailable = enabled;
        scene.ui.tune_.gainEnabled = scene.ui.tune_.resumeEnabled = enabled;
        scene.ui.tune_.background = enabled;
        scene.ui.tune_.hotkeysMask = enabled ? 0xff : 0;
        for (auto page : {SettingsPage::Dsee, SettingsPage::Playback, SettingsPage::Appearance, SettingsPage::Hotkeys})
            drawPage(page);
    }
    scene.ui.tune_.hotkeysAvailable = true;
    scene.ui.tune_.hotkeysMask = 0; // Every switch displays Off.
    drawPage(SettingsPage::Hotkeys);
    scene.ui.tune_.gainAvailable = true;
    scene.ui.tune_.gainEnabled = false;
    drawPage(SettingsPage::Dsee);
    for (auto availability : {DseeAvailability::Unavailable, DseeAvailability::Stock,
                              DseeAvailability::Transport, DseeAvailability::Invalid}) {
        scene.ui.tune_.dsee.availability = availability;
        drawPage(SettingsPage::Dsee);
    }
    scene.ui.tune_.state = TuneState::Missing;
    drawPage(SettingsPage::Playback);
    scene.ui.tune_.state = TuneState::Ready;
    scene.ui.tune_.dsee.availability = DseeAvailability::Supported;
    scene.ui.tune_.dsee.status.supported_modes = 3;
    for (unsigned requested = 0; requested < 2; ++requested) {
        scene.ui.tune_.dsee.status.requested_enabled = requested;
        for (unsigned state = 0; state < 3; ++state) {
            scene.ui.tune_.dsee.status.effective_state = state;
            scene.ui.tune_.dsee.status.effective_mode = state % 2;
            drawPage(SettingsPage::Dsee);
        }
    }
    for (bool sony : {false, true})
        for (bool border : {false, true})
            for (bool gradient : {false, true}) {
                scene.ui.setAppearance({sony, gradient, border, gradient}, {});
                drawPage(SettingsPage::Appearance);
            }
    captureSettings = false;
    constexpr int borderY = SettingsRowsY + 2 * SettingsRowStep;
    const auto themeTitle = text(language, TextId::Theme);
    const int themeTitleWidth = scene.font.measure(themeTitle, 20);
    const int themeTitleScaled = (themeTitleWidth * 135 + 99) / 100;
    assert(themeTitleScaled <= 169); // Leave 8 px before the value slot.
    std::printf("THEME-TITLE lang=%s text='%s' width=%d scaled=%d slot=177 slack=%d\n",
        language == UiLanguage::En ? "En" : "Ru", themeTitle, themeTitleWidth, themeTitleScaled, 177 - themeTitleScaled);
    for (bool sony : {false, true}) {
        const int themeWidth = scene.font.measure(themeLabel(sony), AppearanceValueSize);
        const int scaledTheme = (themeWidth * 135 + 99) / 100;
        assert(scaledTheme <= AppearanceValueWidth);
        std::printf("THEME lang=%s name='%.*s' width=%d scaled=%d slot=%d slack=%d\n",
            language == UiLanguage::En ? "En" : "Ru", int(themeLabel(sony).size()), themeLabel(sony).data(),
            themeWidth, scaledTheme, AppearanceValueWidth, AppearanceValueWidth - scaledTheme);
        for (bool border : {false, true}) {
            scene.ui.setAppearance({sony, true, border, true}, {});
            expectLabel(scene, themeTitle, 37, SettingsRowsY + SettingsSingleBaseline,
                177, 20, rgba(0xf4f6fa));
            expectLabel(scene, themeLabel(sony), 214, SettingsRowsY + SettingsSingleBaseline,
                AppearanceValueWidth, AppearanceValueSize, rgba(0xc8d1df), TextAlign::Right);
            expectLabel(scene, text(language, TextId::WindowBorder), 37, borderY + SettingsSingleBaseline,
                244, SettingsLabelSize, rgba(0xf4f6fa));
            const auto status = text(language, border ? TextId::On : TextId::Off);
            const auto frame = std::span(scene.quads).first(scene.draw());
            std::array<Quad, 32> expected{};
            Canvas canvas(expected.data(), expected.size());
            scene.font.text(canvas, status, 289, borderY + SettingsSingleBaseline, 64, 17,
                rgba(0xc8d1df), TextAlign::Right);
            auto actual = frame | std::views::filter([](const Quad& q) {
                return q.style.h == float(Shape::Glyph) && q.rect.x >= 289 && q.rect.x < 353
                    && q.rect.y >= borderY && q.rect.y < borderY + SettingsRowHeight;
            });
            assert(canvas.size() && std::ranges::equal(actual, std::span(expected).first(canvas.size()),
                [](const Quad& a, const Quad& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }));
        }
    }
    unsigned failed = 0, checked = 0, pills = 0;
    bool sawHeading = false, sawVolume = false, sawPlaybackDetail = false, sawPlaybackOff = false;
    for (unsigned i = 0; i < settingSampleCount; ++i) {
        const auto& s = settingSamples[i];
        if (s.page == SettingsPage::Appearance && s.baseline >= borderY && s.baseline < borderY + SettingsRowHeight)
            assert(s.baseline == borderY + SettingsSingleBaseline && (s.x == 37 || s.x == 289));
        sawHeading |= s.x == 37 && s.baseline == 87;
        sawVolume |= s.x == 67 && s.baseline == SettingsVolumeY[0] + 23;
        sawPlaybackDetail |= s.page == SettingsPage::Hotkeys && s.x == 37 && s.width == 244
            && s.baseline == SettingsRowsY + SettingsRowStep + SettingsDetailBaseline
            && std::string_view(s.value.data()) == text(language, TextId::HotkeyPlaybackDetail);
        sawPlaybackOff |= s.page == SettingsPage::Hotkeys && s.x == 289 && s.width == 64
            && s.baseline == SettingsRowsY + SettingsRowStep + SettingsSingleBaseline
            && std::string_view(s.value.data()) == text(language, TextId::Off);
        // DSEE mode pills size themselves from the text and are not row slots.
        if (s.page == SettingsPage::Dsee && s.size == 16 && s.baseline >= SettingsRowsY && s.x != 37) {
            ++pills;
            continue;
        }
        int physical = s.width;
        const int row = (s.baseline - SettingsRowsY) / SettingsRowStep;
        if (s.baseline >= SettingsRowsY && s.x == 37 && (s.page == SettingsPage::Hotkeys ||
            (s.page == SettingsPage::Appearance && row >= 2)))
            physical = std::min(physical, 244); // 8 px gap before the status slot at x=289.
        if (s.baseline >= SettingsRowsY && s.x == 37 && s.page == SettingsPage::Appearance && row < 2)
            physical = std::min(physical, 169); // 8 px gap before value at x=214.
        const int scaled = (s.measured * 135 + 99) / 100;
        ++checked;
        if (scaled > physical || s.scroll) {
            ++failed;
            std::printf("SETTINGS-35 FAIL lang=%s page=%d x=%d baseline=%d text='%s' font=%d width=%d scaled=%d physical=%d declared=%d\n",
                language == UiLanguage::En ? "En" : "Ru", int(s.page), s.x, s.baseline,
                s.value.data(), s.size, s.measured, scaled, physical, s.width);
        }
    }
    // Measure the actual right-aligned Off text against every hotkey subtitle.
    const int off = scene.font.measure(text(language, TextId::Off), HotkeyDetailSize);
    const int scaledOff = (off * 135 + 99) / 100;
    for (const auto& item : HotkeyRows) {
        const char* detail = text(language, item.detail);
        const int width = scene.font.measure(detail, HotkeyDetailSize);
        const int scaled = (width * 135 + 99) / 100;
        assert(width <= SettingsSwitchLabelWidth && scaled <= SettingsSwitchLabelWidth);
        if (language == UiLanguage::En && item.detail == TextId::HotkeyPlaybackDetail) {
            const int physicalAvailable = 353 - scaledOff - 37;
            const int physicalSlack = physicalAvailable - scaled;
            assert(physicalSlack * 4 >= physicalAvailable);
        }
        std::printf("HOTKEY lang=%s text='%s' width=%d scaled=%d slot=244 off=%d scaled-off=%d gap=%d scaled-gap=%d\n",
            language == UiLanguage::En ? "En" : "Ru", detail, width, scaled, off, scaledOff,
            353 - off - (37 + width), 353 - scaledOff - (37 + scaled));
    }
    std::printf("SETTINGS-35 lang=%s checked=%u self-sized-pills=%u failures=%u\n",
        language == UiLanguage::En ? "En" : "Ru", checked, pills, failed);
    assert(checked && sawHeading && sawVolume && sawPlaybackDetail && sawPlaybackOff && !failed);
    const int light = scene.font.measure(text(language, TextId::DseeLight), 16);
    const int optimal = scene.font.measure(text(language, TextId::DseeOptimal), 16);
    const int pillTotal = (light * 135 + 99) / 100 + (optimal * 135 + 99) / 100 + 2 * 16 + 6;
    const int pillSlot = 407 - (37 + 159);
    std::printf("DSEE-PILLS lang=%s labels=%d/%d scaled-total=%d slot=%d slack=%d\n",
        language == UiLanguage::En ? "En" : "Ru", light, optimal, pillTotal, pillSlot, pillSlot - pillTotal);
    assert(pills && pillTotal <= pillSlot);
}

void checkMetrics(FontAtlas& font, UiLanguage language) {
    settingsMetrics.clear();
    logUiMetrics(font, language);
    unsigned pairs = 0;
    WidthStats footer, header;
    for (const auto& line : settingsMetrics) {
        assert(line.find("clipped=1") == std::string::npos);
        size_t pos = 0;
        while ((pos = line.find("width=", pos)) != std::string::npos) {
            const char* number = line.c_str() + pos + 6;
            char* end = nullptr;
            const long width = std::strtol(number, &end, 10);
            assert(end != number);
            const auto slot = line.find("slot=", size_t(end - line.c_str()));
            assert(slot != std::string::npos);
            const char* slotNumber = line.c_str() + slot + 5;
            const long available = std::strtol(slotNumber, &end, 10);
            assert(end != slotNumber && width <= available);
            if (line.find("footer") != std::string::npos || line.find("collection ") != std::string::npos) {
                footer.maximum = std::max(footer.maximum, int(width));
                footer.minSlack = std::min(footer.minSlack, int(available - width));
                ++footer.count;
            }
            pos = size_t(end - line.c_str());
            ++pairs;
        }
        const auto used = line.find("used=");
        if (used != std::string::npos) {
            const long width = std::strtol(line.c_str() + used + 5, nullptr, 10);
            const auto slot = line.find("slot=", used);
            assert(slot != std::string::npos);
            const auto available = std::strtol(line.c_str() + slot + 5, nullptr, 10);
            assert(width <= available);
            header.maximum = int(width);
            header.minSlack = int(available - width);
            ++header.count;
        }
    }
    assert(pairs >= 30);
    std::printf("language=%s metrics=%u clipped=0\n", language == UiLanguage::En ? "En" : "Ru", pairs);
    assert(header.count && footer.count);
    std::printf("width header max=%d min-slack=%d; footer max=%d min-slack=%d\n",
        header.maximum, header.minSlack, footer.maximum, footer.minSlack);
}

void checkFrames(UiLanguage language) {
    Scene scene;
    scene.ui.language_ = language;
    unsigned frames = 0, peak = 0;
    textCalls = clipped = scrolled = glyphLimited = 0;
    widths[0] = {}; widths[1] = {};
    hintWidths = {};
    auditing = true;
    const auto frame = [&] {
        const auto before = attempts;
        const unsigned n = scene.draw(); // Scene also asserts Canvas::overflowed() == false.
        assert(attempts == before);
        assert(n < MaxQuads);
        peak = std::max(peak, n);
        ++frames;
    };
    for (const auto tab : {Tab::Player, Tab::Playlist, Tab::Files, Tab::Settings}) {
        scene.ui.tab_ = tab;
        scene.ui.dialog_ = Dialog::None;
        frame();
    }
    {
        Canvas canvas(scene.quads.data(), scene.quads.size());
        scene.font.beginFrame();
        const auto before = attempts;
        drawFrameTest(canvas, scene.font, language);
        assert(attempts == before && !canvas.overflowed() && canvas.size() < MaxQuads);
        peak = std::max(peak, canvas.size());
        ++frames;
    }
    scene.ui.tab_ = Tab::Player;
    for (auto state : {TuneState::WrongApi, TuneState::Stopped, TuneState::IpcError}) {
        scene.ui.tune_.state = state;
        frame();
    }
    scene.ui.tune_.state = TuneState::Ready;
    scene.ui.tune_.queueSize = 1;
    frame(); // Queue is present but no track has been published yet.
    scene.ui.tune_.queueSize = 0;
    scene.ui.setDrawer(true);
    scene.ui.now_ += armGetSystemTickFreq();
    frame();
    scene.ui.setDrawer(false);
    scene.ui.now_ += armGetSystemTickFreq();
    scene.ui.tab_ = Tab::Settings;
    widthGroup = 0;
    for (const auto page : {SettingsPage::Root, SettingsPage::Dsee, SettingsPage::Playback,
                            SettingsPage::Appearance, SettingsPage::Hotkeys}) {
        scene.ui.settingsPage_ = page;
        frame();
    }
    widthGroup = -1;
    scene.ui.tab_ = Tab::Playlist;
    for (const auto screen : {PlaylistScreen::Catalog, PlaylistScreen::Buffer, PlaylistScreen::Saved}) {
        scene.ui.playlistScreen_ = screen;
        frame();
    }
    scene.ui.playlistScreen_ = PlaylistScreen::Catalog;
    scene.ui.catalogLoaded_ = true;
    scene.ui.list_.count = scene.ui.list_.total = 4;
    std::strcpy(scene.ui.list_.lists[2].name.data(), "Mix");
    std::strcpy(scene.ui.list_.lists[3].name.data(), text(language, TextId::DamagedPlaylist));
    for (unsigned selected = 0; selected < 4; ++selected) {
        scene.ui.gridIndex_ = selected;
        frame();
    }
    scene.ui.list_.count = scene.ui.list_.total = 0;
    // Populate full queue and drawer with short, non-scrolling user data.
    scene.ui.tune_.state = TuneState::Ready;
    scene.ui.tune_.queueSize = QueueRows;
    scene.ui.queue_.count = QueueRows;
    scene.ui.queue_.centered = true;
    scene.ui.queue_.track = scene.ui.tune_.track.generation;
    scene.ui.queue_.window = neighbors(QueueRows, 0, false);
    for (unsigned i = 0; i < QueueRows; ++i)
        std::snprintf(scene.ui.queue_.paths[i].data(), scene.ui.queue_.paths[i].size(), "/Track %u.mp3", i + 1);
    std::strcpy(scene.ui.tune_.track.path.data(), "/Track 1.mp3");
    scene.ui.artwork_.info.kbps = 320;
    scene.ui.artwork_.info.average = true;
    scene.ui.playlistScreen_ = PlaylistScreen::Buffer;
    frame();
    scene.ui.tab_ = Tab::Player;
    scene.ui.setDrawer(true);
    scene.ui.now_ += armGetSystemTickFreq();
    frame();
    scene.ui.setDrawer(false);
    scene.ui.now_ += armGetSystemTickFreq();
    // Saved/Frequent each empty and populated, including reset control.
    scene.ui.tab_ = Tab::Playlist;
    scene.ui.playlistScreen_ = PlaylistScreen::Saved;
    scene.ui.tune_.resetAvailable = true;
    for (u64 id : {u64(1), FrequentPlaylistId}) {
        scene.ui.list_.id = id;
        scene.ui.list_.count = scene.ui.list_.total = 0;
        frame();
        scene.ui.list_.count = scene.ui.list_.total = PlaylistRows;
        std::strcpy(scene.ui.list_.name.data(), "Mix");
        for (unsigned i = 0; i < PlaylistRows; ++i) {
            std::snprintf(scene.ui.list_.tracks[i].data(), scene.ui.list_.tracks[i].size(), "/Track %u.mp3", i + 1);
            scene.ui.list_.listens[i] = i + 1;
        }
        scene.ui.list_.more = true;
        frame();
        scene.ui.list_.more = false;
    }
    scene.ui.list_.count = scene.ui.list_.total = 0;
    // Files: parent directory, ordinary and artwork mode, loading and error.
    scene.ui.tab_ = Tab::Files;
    std::strcpy(scene.ui.folder_.data(), "/Music");
    scene.ui.files_.count = DirectoryRows - 1;
    scene.ui.files_.more = true;
    for (unsigned i = 0; i < scene.ui.files_.count; ++i)
        std::snprintf(scene.ui.files_.rows[i].name.data(), scene.ui.files_.rows[i].name.size(), "Track %u.jpg", i + 1);
    scene.ui.files_.rows[0].folder = true;
    frame();
    scene.ui.coverPickList_ = 1;
    frame();
    scene.ui.files_.error = true;
    frame();
    scene.media.started_ = true;
    frame();
    scene.media.started_ = false;
    scene.ui.files_.error = false;
    scene.ui.fileLoading_ = true;
    frame();
    scene.ui.fileLoading_ = false;
    scene.ui.coverPickList_ = 0;
    // Settings state combinations cover availability, toggles, modes and fine controls.
    scene.ui.tab_ = Tab::Settings;
    widthGroup = 0;
    scene.ui.tune_.gameVolumeAvailable = true; // Empty title exercises fallback.
    for (bool enabled : {false, true}) {
        scene.ui.fine_ = enabled;
        scene.ui.tune_.gainAvailable = scene.ui.tune_.resumeAvailable = scene.ui.tune_.hotkeysAvailable = enabled;
        scene.ui.tune_.gainEnabled = scene.ui.tune_.resumeEnabled = enabled;
        scene.ui.tune_.configAvailable = scene.ui.tune_.background = enabled;
        scene.ui.tune_.hotkeysMask = enabled ? 0xff : 0;
        for (auto page : {SettingsPage::Root, SettingsPage::Dsee, SettingsPage::Playback,
                          SettingsPage::Appearance, SettingsPage::Hotkeys}) {
            scene.ui.settingsPage_ = page;
            frame();
        }
    }
    scene.ui.settingsPage_ = SettingsPage::Dsee;
    for (auto availability : {DseeAvailability::Unavailable, DseeAvailability::Stock,
                              DseeAvailability::Transport, DseeAvailability::Invalid}) {
        scene.ui.tune_.dsee.availability = availability;
        frame();
        scene.ui.tab_ = Tab::Player;
        scene.ui.setDrawer(true);
        scene.ui.now_ += armGetSystemTickFreq();
        frame();
        scene.ui.setDrawer(false);
        scene.ui.now_ += armGetSystemTickFreq();
        scene.ui.tab_ = Tab::Settings;
    }
    scene.ui.tune_.dsee.availability = DseeAvailability::Supported;
    scene.ui.tune_.dsee.status.supported_modes = 3;
    for (unsigned requested = 0; requested < 2; ++requested) {
        scene.ui.tune_.dsee.status.requested_enabled = requested;
        for (unsigned state = 0; state < 3; ++state) {
            scene.ui.tune_.dsee.status.effective_state = state;
            scene.ui.tune_.dsee.status.effective_mode = state % 2;
            scene.ui.tune_.dsee.mode = state % 2;
            frame();
        }
    }
    scene.ui.tune_.track.stats.sample_rate = 96000;
    scene.ui.tune_.dsee.status.requested_enabled = 1;
    scene.ui.tune_.dsee.status.effective_state = 0;
    frame(); // Bypass (Hi-Res)
    widthGroup = -1;
    scene.ui.fine_ = false;
    scene.ui.tab_ = Tab::Playlist;
    for (const auto dialog : {Dialog::Clear, Dialog::Stop, Dialog::Destination, Dialog::Replace,
            Dialog::DeleteList, Dialog::Shuffle, Dialog::PlaylistMenu, Dialog::ClearSaved, Dialog::ResetCounts}) {
        scene.ui.dialog_ = dialog;
        frame();
    }
    scene.ui.dialog_ = Dialog::None;
    scene.ui.noticeUntil_ = scene.ui.now_ + 1;
    widthGroup = 1;
    for (int id = int(TextId::ResetProgress); id <= int(TextId::CheckCurrentTrack); ++id) {
        scene.ui.notice_ = text(language, static_cast<TextId>(id));
        assert(scene.ui.notice_ && *scene.ui.notice_);
        expectedNotice = scene.ui.notice_;
        frame();
    }
    scene.ui.notice_ = nullptr;
    widthGroup = -1;
    scene.ui.openKeyboard(false);
    assert(scene.ui.russian_ == (language == UiLanguage::Ru) && !scene.ui.capital_);
    for (bool russian : {false, true}) {
        for (bool capital : {false, true}) {
            scene.ui.openKeyboard(false);
            if (scene.ui.russian_ != russian)
                scene.ui.updateDialog({.prevTab = true}, false);
            if (scene.ui.capital_ != capital)
                scene.ui.updateDialog({.nextTab = true}, false);
            assert(scene.ui.russian_ == russian && scene.ui.capital_ == capital);
            scene.ui.keyIndex_ = 0;
            scene.ui.draft_ = {};
            frame();
            scene.ui.updateDialog({.select = true}, false);
            const std::string_view value{scene.ui.draft_.data()};
            assert(!value.empty() && utf8Next(value, 0).codepoint == keyboardKeys(russian, capital)[0]);
            scene.ui.updateDialog({.remove = true}, false);
            assert(!scene.ui.draft_[0]);
        }
    }
    scene.ui.russian_ = false;
    scene.ui.capital_ = false;
    scene.ui.updateDialog({.prevTab = true}, false);
    assert(scene.ui.russian_);
    scene.ui.updateDialog({.nextTab = true}, false);
    assert(scene.ui.capital_);
    frame();
    scene.ui.openKeyboard(true);
    assert(scene.ui.russian_ == (language == UiLanguage::Ru) && !scene.ui.capital_);
    frame();
    auditing = false;
    std::printf("language=%s frames=%u texts=%u clipped=%u scrolled=%u glyph-limited=%u peak=%u/%u overflow=0 keyboard=4\n",
        language == UiLanguage::En ? "En" : "Ru", frames, textCalls, clipped, scrolled, glyphLimited, peak, MaxQuads);
    assert(textCalls && !clipped && !scrolled && !glyphLimited);
    assert(hintWidths.count && hintWidths.minSlack > 0);
    std::printf("width rendered-footer max=%d min-slack=%d calls=%u\n",
        hintWidths.maximum, hintWidths.minSlack, hintWidths.count);
    for (unsigned i = 0; i < 2; ++i) {
        assert(widths[i].count && widths[i].minSlack >= 0);
        std::printf("width %s max=%d min-slack=%d calls=%u\n",
            i ? "notice" : "settings-frame", widths[i].maximum, widths[i].minSlack, widths[i].count);
    }
    // User-controlled names may exceed their slots: verify the existing
    // ellipsis/marquee paths stay within the same quad budget.
    scene.ui.dialog_ = Dialog::None;
    scene.ui.tab_ = Tab::Playlist;
    scene.ui.playlistScreen_ = PlaylistScreen::Buffer;
    scene.ui.queueIndex_ = 1;
    const std::string longPath = "/" + std::string(250, 'W') + ".mp3";
    assert(longPath.size() == TrackPathBytes - 1);
    for (auto& path : scene.ui.queue_.paths)
        std::strcpy(path.data(), longPath.c_str());
    scene.ui.fixedFrame_ = false;
    scene.ui.now_ += 3 * armGetSystemTickFreq();
    scene.ui.focusedSince_ = scene.ui.now_ - 2 * armGetSystemTickFreq();
    textCalls = clipped = scrolled = glyphLimited = 0;
    auditing = stress = true;
    const auto beforeStress = attempts;
    const auto stressQuads = scene.draw();
    assert(attempts == beforeStress);
    auditing = stress = false;
    assert(stressQuads < MaxQuads && clipped && scrolled);
    // Every duplicate can match the active path. Long titles and tags must
    // still fit the batch when each row receives its full glyph allowance.
    scene.ui.tune_.track.stats = {1, 0, UINT32_MAX};
    std::strcpy(scene.ui.tune_.track.path.data(), longPath.c_str());
    scene.ui.artwork_.info.artist.fill('i');
    scene.ui.artwork_.info.artist.back() = 0;
    scene.ui.artwork_.info.title.fill('i');
    scene.ui.artwork_.info.title.back() = 0;
    const auto beforeDuplicate = attempts;
    const auto duplicateQuads = scene.draw();
    assert(attempts == beforeDuplicate && duplicateQuads < MaxQuads);
    assert(scene.font.scratchPeak() <= FontAtlas::ScratchLimit && !scene.font.scratchFailures()
        && !scene.font.glyphFailures());
    std::printf("language=%s dynamic stress: path-bytes=%zu clipped=%u scrolled=%u glyph-limited=%u quads=%u duplicate-quads=%u limit=%u overflow=0 allocations=0 font-scratch=%u/%u failures=0\n",
        language == UiLanguage::En ? "En" : "Ru", longPath.size(), clipped, scrolled, glyphLimited,
        stressQuads, duplicateQuads, MaxQuads, scene.font.scratchPeak(), FontAtlas::ScratchLimit);
}

} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    assert(argc == 3);
    std::ifstream font(argv[1], std::ios::binary);
    fontBytes.assign(std::istreambuf_iterator<char>(font), {});
    std::ifstream symbols(argv[2], std::ios::binary);
    symbolBytes.assign(std::istreambuf_iterator<char>(symbols), {});
    assert(!fontBytes.empty() && !symbolBytes.empty());
    for (auto language : {UiLanguage::En, UiLanguage::Ru}) {
        Scene scene;
        checkSettingsSlots(language);
        checkMetrics(scene.font, language);
        checkFrames(language);
    }
}
