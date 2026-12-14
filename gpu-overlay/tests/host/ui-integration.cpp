#include <fstream>
#include <iterator>

#define main stage4HostMain
#include "integration.cpp"
#undef main
#include "appearance.cpp"

#define private public
#include "overlay_ui.hpp"
#include "renderer.hpp"
#undef private

#include "playlist_keyboard.hpp"
#include "ui_metrics.hpp"

static std::vector<unsigned char> fontBytes;
static std::array<unsigned char, stage1::AtlasWidth * stage1::AtlasHeight> atlasPixels;

Result plInitialize(PlServiceType) { return 0; }
void plExit() {}
Result plGetSharedFontByType(PlFontData* out, PlSharedFontType type) {
    if (type != PlSharedFontType_Standard)
        return host::missing;
    *out = {fontBytes.data(), unsigned(fontBytes.size()), unsigned(type)};
    return 0;
}

namespace stage1 {
Renderer::~Renderer() = default;
bool Renderer::prepareAtlas() { return true; }
bool Renderer::prepareCover(CoverRegion) { return false; }
bool Renderer::prepareBackdrop() { return false; }
void Renderer::writeBackdrop(const unsigned char*) {}
}

namespace {

void makeTrack(TuneClient& client, unsigned current) {
    index = current;
    selectFrame = 52000;
    client.state_ = {};
    client.state_.state = TuneState::Ready;
    client.state_.session = 42;
    client.state_.queueSize = queue.size();
    client.state_.repeat = repeat;
    client.state_.shuffle = shuffle;
    client.state_.track.generation = ++client.generation_;
    if (current < queue.size()) {
        std::strcpy(client.state_.track.path.data(), queue[current].c_str());
        client.state_.track.stats = {48000, selectFrame, trackFrames};
    }
    client.open_ = true;
}

void testQueue() {
    TuneClient client;
    client.visible_ = client.centered_ = true;
    for (const auto mode : {TuneRepeatMode_Off, TuneRepeatMode_All, TuneRepeatMode_One}) {
        repeat = mode;
        for (const unsigned size : {0, 1, 2, 6, 9}) {
            queue.clear();
            for (unsigned i = 0; i < size; ++i)
                queue.push_back("/" + std::to_string(i) + ".mp3");
            for (const auto order : {TuneShuffleMode_Off, TuneShuffleMode_On}) {
                shuffle = order;
                if (shuffle == TuneShuffleMode_On)
                    std::reverse(queue.begin(), queue.end());
                for (unsigned current : {0u, size / 2, size ? size - 1 : 0u}) {
                    makeTrack(client, current);
                    client.refreshQueue(true, false, ++now);
                    auto& page = client.page_;
                    const auto expected = neighbors(size, current, repeat == TuneRepeatMode_All);
                    assert(page.centered && page.window.indices == expected.indices && page.window.count == expected.count);
                    if (!size)
                        continue;
                    const auto row = expected.count - 1;
                    const auto chosen = expected.indices[row];
                    const auto presses = selects;
                    const TuneCommand command{TuneAction::SelectNeighbor, int(row), page.paths[row], page.version, 42};
                    client.apply(command, ++now);
                    assert(selects == presses + 1 && index == chosen);
                }
            }
        }
    }
    queue = {"/a.mp3", "/same.mp3", "/x.mp3", "/same.mp3", "/y.mp3", "/z.mp3", "/tail.mp3", "/end.mp3"};
    makeTrack(client, 1);
    client.refreshQueue(true, false, ++now);
    assert(client.page_.window.current == NoQueuePosition && client.page_.count == 6);
    const auto& page = client.page_;
    const auto presses = selects;
    const TuneCommand visible{TuneAction::SelectNeighbor, 3, page.paths[3], page.version, 42};
    std::swap(queue[6], queue[7]); // No visible path/size or current-path change.
    client.apply(visible, ++now);
    assert(selects == presses);
    client.refreshQueue(false, true, ++now);
    assert(client.page_.version != visible.generation);
    client.apply({TuneAction::SelectNeighbor, 3, page.paths[3], page.version, 42}, ++now);
    assert(selects == presses + 1 && index == 3);
    std::puts("Queue IPC: Repeat Off/All/One, Shuffle, boundaries, duplicate paths, stale order rejected, one Select PASS");
}

struct Scene {
    Renderer renderer;
    FontAtlas font;
    TuneClient client;
    ProgressiveScratch scratch;
    MediaWorker media{scratch};
    OverlayUi ui{renderer, client, media, true};
    std::array<Quad, MaxQuads> quads{};
    unsigned peak = 0;

    Scene() {
        renderer.atlasPixels_ = atlasPixels.data();
        assert(font.initialize(renderer));
        ui.setAppearance({true, false}, {});
        assert(client.initialize());
        client.publish();
    }

    void draw(const char* label = nullptr) {
        Canvas canvas(quads.data(), quads.size());
        font.beginFrame();
        ui.draw(canvas, font);
        assert(!canvas.overflowed());
        peak = std::max(peak, canvas.size());
        if (label)
            std::printf("%s quads=%u overflow=%u\n", label, canvas.size(), canvas.overflowed());
    }

    void step(TouchSample touch = {true}, Input pad = {}) {
        assert(ui.update(pad, ++now, touch));
        draw();
    }

    void tap(int x, int y) {
        step({true, 1, 0, x, y});
        step();
    }

    Hit find(HitKind kind, unsigned index) {
        for (int y = 0; y < PanelHeight; ++y)
            for (int x = 0; x < PanelWidth; ++x) {
                auto hit = ui.hits_.at(x, y);
                if (hit.kind == kind && hit.index == index)
                    return hit;
            }
        std::fprintf(stderr, "missing hit kind=%u index=%u tab=%u dialog=%u\n",
            unsigned(kind), index, unsigned(ui.tab_), unsigned(ui.dialog_));
        assert(false);
        return {};
    }

    void tap(HitKind kind, unsigned index = 0) {
        const auto hit = find(kind, index);
        tap(hit.x + hit.w / 2, hit.y + hit.h / 2);
    }

    TuneCommand pop() {
        assert(client.queued_ == 1);
        const auto command = client.commands_[client.read_];
        client.read_ = (client.read_ + 1) % client.CommandCapacity;
        --client.queued_;
        return command;
    }

    void dump(const char* name) {
        Canvas canvas(quads.data(), quads.size());
        font.beginFrame();
        ui.draw(canvas, font);
        assert(!canvas.overflowed());
        std::ofstream file(name);
        assert(file);
        file.precision(9);
        for (unsigned i = 0; i < canvas.size(); ++i) {
            const auto& q = quads[i];
            for (const auto r : {q.rect, q.data, q.style})
                file << r.x << ' ' << r.y << ' ' << r.w << ' ' << r.h << ' ';
            file << q.low << ' ' << q.high << '\n';
        }
        std::ofstream mask(std::string(name) + ".r8", std::ios::binary);
        mask.write(reinterpret_cast<const char*>(atlasPixels.data()), atlasPixels.size());
        assert(mask);
    }
};

void testAppearanceIni() {
    constexpr char user[] = "/config/sys-tune/ui.ini";
    constexpr char backup[] = "/config/sys-tune/ui.ini.bak";
    constexpr char tesla[] = "/config/tesla/config.ini";
    constexpr char server[] = "/config/sys-tune/config.ini";
    FsFileSystem sd{};
    assert(readAppearance() == Appearance{});
    const auto defaults = readAppearanceSystem();
    assert(defaults.gradient);
    files[server] = "[title]\ndefault=1\n";
    files[user] = "[other]\ntheme=sony\n[appearance]\ngradient=off\n";
    assert((readAppearance() == Appearance{false, false}));
    files[user] = "[appearance]\ntheme=so";
    assert(readAppearance() == Appearance{});
    files[tesla] = "[other]\nswitch_2_style=true\n[tesla]\nswitch_2_style=false\n";
    const auto parsed = readAppearanceSystem();
    assert(!parsed.gradient);
    assert(saveAppearance(sd, {true, false}));
    assert((readAppearance() == Appearance{true, false}));
    failRename = "/config/sys-tune/ui.ini.tmp";
    assert(!saveAppearance(sd, {false, true}));
    assert((readAppearance() == Appearance{true, false}));
    files[backup] = files[user];
    files.erase(user);
    assert((readAppearance() == Appearance{true, false}));
    assert(saveAppearance(sd, {false, false}));
    assert((readAppearance() == Appearance{false, false}));
    assert(files[server] == "[title]\ndefault=1\n");
    for (const char* path : {user, backup, tesla, server})
        files.erase(path);
    std::puts("Appearance INI defaults, bounds, sections, interrupted publish, re-read: PASS");
}

#include "settings-integration.hpp"

void testTouch(Scene& scene) {
    auto& ui = scene.ui;
    auto& client = scene.client;
    scene.step();
    assert(!ui.drawer_.open());
    scene.step({true}, {.down = true});
    assert(ui.drawer_.open());
    scene.step({true}, {.back = true});
    assert(!ui.drawer_.open() && ui.transport_ == 2 && ui.playerRow_ == PlayerRow::Transport);
    scene.tap(224, DrawerHandleY);
    assert(ui.drawer_.open());
    scene.tap(224, TabCenterY); // The dimmed tab strip now closes the drawer.
    assert(!ui.drawer_.open() && ui.tab_ == Tab::Player && client.queued_ == 0);
    scene.step({true, 1, 1, 224, DrawerHandleY});
    scene.step({true, 1, 1, 224, 612});
    assert(ui.drawer_.open());
    scene.step({true, 1, 1, 224, 570});
    scene.step();
    assert(client.queued_ == 0);
    scene.step({true, 1, 1, 42, 316});
    scene.step({true, 1, 1, 202, 317});
    assert(ui.sliderPreview_ == 100 && client.queued_ == 0);
    scene.step();
    auto command = scene.pop();
    assert(command.action == TuneAction::SetMusicVolume && command.value == 100);
    const auto neighbor = scene.find(HitKind::Neighbor, 0);
    scene.tap(neighbor.x + 20, neighbor.y + 20);
    command = scene.pop();
    assert(command.action == TuneAction::SelectNeighbor && command.generation == client.page_.version);
    scene.step({true, 1, 1, 180, 440});
    scene.step({true, 1, 1, 180, 475});
    assert(!ui.drawer_.open());
    scene.step();
    assert(client.queued_ == 0);

    ui.atlas_.select(CoverOwner::Player, 0);
    ui.atlas_.finish(CoverRegion::Full, true);
    const auto backdrop = ui.backdropFade_;
    scene.step({true, 1, 2, 39, ProgressY});
    scene.step({true, 1, 2, 409, ProgressY});
    assert(ui.sliderPreview_ == 65535 && client.queued_ == 0);
    scene.step();
    command = scene.pop();
    assert(command.action == TuneAction::SeekTo && command.value == 65535);
    assert(ui.atlas_.ready(CoverRegion::Full) && ui.backdropFade_.at(now, 140) == backdrop.at(now, 140));
    client.apply(command, ++now);
    assert(selectFrame == trackFrames - 1);
    scene.step({true, 1, 2, 200, ProgressY});
    scene.step({}); // HID samples cease on dock/lost input.
    scene.step();
    assert(ui.sliderPreview_ == -1 && client.queued_ == 0);
    scene.step({true, 1, 2, 200, ProgressY});
    ++client.published_.track.generation;
    scene.step();
    assert(ui.sliderPreview_ == -1 && client.queued_ == 0);
    scene.step({true, 1, 4, 448, TransportY});
    scene.step({true, 1, 4, 224, TransportY});
    scene.step();
    assert(client.queued_ == 0);
    scene.tap(224, TransportY);
    assert(scene.pop().action == TuneAction::Toggle);

    const auto settingsTab = scene.find(HitKind::Tab, unsigned(Tab::Settings));
    const int tabX = settingsTab.x + settingsTab.w / 2;
    assert(settingsTab.y == TabCenterY - TabHitHeight / 2 && settingsTab.h == TabHitHeight);
    scene.tap(tabX, HeaderRuleY + 1);
    assert(ui.tab_ == Tab::Player);
    scene.tap(tabX, TabCenterY);
    assert(ui.tab_ == Tab::Settings);
    testSettings(scene);
    ui.switchTab(Tab::Player, now);
    ui.setDrawer(true);
    ui.drawerFocus_ = 1;
    ui.switchTab(Tab::Settings, now);
    ui.setAppearance({false, true}, {});
    ui.switchTab(Tab::Player, now);
    assert(ui.drawer_.open() && ui.drawerFocus_ == 1);
    ui.setDrawer(false);
    ui.setAppearance({true, true}, {});
    ui.switchTab(Tab::Settings, now);
    scene.draw();
    scene.tap(HitKind::Setting, unsigned(Setting::Background));
    assert(scene.pop().action == TuneAction::ToggleBackground);
    scene.tap(HitKind::Tab, unsigned(Tab::Files));
    ui.fileLoading_ = false;
    ui.files_.error = false;
    ui.files_.count = 2;
    std::strcpy(ui.files_.rows[0].name.data(), "First.mp3");
    std::strcpy(ui.files_.rows[1].name.data(), "Second.mp3");
    scene.step();
    assert(scene.find(HitKind::File, 0).y == ListTop + 23);
    scene.step({true, 1, 0, 100, ListTop + 47});
    scene.step({true, 1, 0, 100, ListTop + 17});
    scene.step();
    assert(ui.fileIndex_ > 0 && !ui.listBusy_);
    scene.tap(HitKind::File, 0);
    assert(client.playlistRequest_.action == PlaylistAction::Catalog && ui.destinationLoading_);
    client.playlistReady_ = client.playlistBusy_ = false;
    client.queued_ = 0;
    ui.listBusy_ = false;
    ui.destinationLoading_ = false;

    ui.tab_ = Tab::Playlist;
    ui.catalogLoaded_ = true;
    ui.list_ = {};
    ui.list_.count = 4;
    ui.list_.total = 7;
    scene.step();
    assert(scene.find(HitKind::Grid, 0).y == ListTop + 39);
    scene.step({true, 1, 0, 100, 225});
    scene.step({true, 1, 0, 100, 196});
    scene.step();
    assert(ui.gridIndex_ == 2 && ui.dialog_ == Dialog::None);
    scene.tap(HitKind::Grid, 0);
    assert(ui.russian_ && !ui.capital_);
    scene.tap(HitKind::Pad, unsigned(PadHit::LeftTab));
    scene.tap(HitKind::Key, 0);
    assert(std::string_view(ui.draft_.data()) == "q");
    scene.tap(HitKind::Pad, unsigned(PadHit::LeftTab));
    scene.tap(HitKind::Pad, unsigned(PadHit::RightTab));
    scene.tap(HitKind::Key, 0);
    scene.tap(HitKind::Pad, unsigned(PadHit::Toggle));
    scene.tap(HitKind::Key, 42);
    assert(std::string_view(ui.draft_.data()) == "qЙ 0");
    scene.tap(HitKind::Pad, unsigned(PadHit::Remove));
    assert(std::string_view(ui.draft_.data()) == "qЙ ");
    scene.draw("RU uppercase keyboard");
    scene.tap(HitKind::Pad, unsigned(PadHit::Back));
    assert(ui.dialog_ == Dialog::None && ui.tab_ == Tab::Playlist && !ui.listBusy_);
    std::puts("UI dispatch: one-row tabs, transport, drawer, slider/scrub, visible settings, files, keyboard and modal release PASS");
}

template<class Text>
void fillDense(Text& text) {
    text.fill('i');
    text.back() = 0;
}

void stressRows(Scene& scene) {
    auto& ui = scene.ui;
    ui.tune_.queueSize = QueueLimit;
    ui.tune_.track.stats = {1, 0, UINT32_MAX};
    fillDense(ui.artwork_.info.artist);
    fillDense(ui.artwork_.info.title);
    fillDense(ui.artwork_.info.album);
    ui.notice("Очередь изменилась · повторите выбор строки", ui.now_);
    ui.tab_ = Tab::Player;
    ui.backdropBrightness_ = .95f;
    ui.backdropFade_.aim(1, now, 0);
    ui.now_ = (now += 140);
    ui.playerRow_ = PlayerRow::Progress;
    scene.draw("bright cover / long tags + notice");
    assert(ui.glyphShadow_ > .5f);
    ui.fixedFrame_ = false;
    ui.drawer_.set(true, now, scene.ui.drawerDuration());
    ui.now_ = now + scene.ui.drawerDuration() * 3 / 4;
    scene.draw("bright cover / drawer transition + long tags");
    ui.fixedFrame_ = true;
    ui.drawer_ = {};

    ui.tab_ = Tab::Settings;
    fillDense(ui.tune_.startup);
    ui.settingsPage_ = SettingsPage::Playback;
    ui.setting_ = Setting::Startup;
    ui.tune_.gainAvailable = true;

    ui.tune_.gameVolumeAvailable = true;
    fillDense(ui.tune_.gameName);
    ui.now_ += 3 * armGetSystemTickFreq();
    for (auto page : {SettingsPage::Root, SettingsPage::Dsee, SettingsPage::Playback, SettingsPage::Appearance, SettingsPage::Hotkeys}) {
        ui.settingsPage_ = page;
        ui.setting_ = settingsSection(page).first;
        scene.draw(text(ui.language_, settingsSection(page).title));
    }
    ui.tab_ = Tab::Playlist;
    ui.playlistScreen_ = PlaylistScreen::Buffer;
    ui.queueFirst_ = QueueLimit - QueueRows;
    ui.queue_ = {};
    ui.queue_.count = QueueRows;
    ui.queue_.first = ui.queueFirst_;
    ui.queue_.paths.fill(ui.tune_.track.path);
    scene.draw("10 duplicate queue paths / long tags + notice");
    ui.noticeUntil_ = 0;
    ui.playlistScreen_ = PlaylistScreen::Saved;
    ui.list_ = {};
    ui.list_.id = FrequentPlaylistId;
    ui.list_.count = ui.list_.total = PlaylistRows;
    for (unsigned i = 0; i < ui.list_.count; ++i) {
        fillDense(ui.list_.tracks[i]);
        ui.list_.listens[i] = UINT64_MAX;
    }
    scene.draw("frequent list / long names + full counts");
    ui.tab_ = Tab::Files;
    std::strcpy(ui.folder_.data(), "/music");
    ui.files_.count = DirectoryRows;
    for (auto& row : ui.files_.rows)
        fillDense(row.name);
    scene.draw("file list / long names");
}

} // namespace

#ifndef STAGE4B_UI_FIXTURE_ONLY
int main(int argc, char** argv) {
    assert(argc == 2);
    std::ifstream input(argv[1], std::ios::binary);
    fontBytes.assign(std::istreambuf_iterator<char>(input), {});
    assert(!fontBytes.empty());
    testQueue();
    testAppearanceIni();

    Scene scene;
    queue = {"/zero.mp3", "/one.mp3", "/two.mp3", "/three.mp3", "/four.mp3", "/five.mp3", "/six.mp3"};
    repeat = TuneRepeatMode_All;
    shuffle = TuneShuffleMode_Off;
    makeTrack(scene.client, 3);
    scene.client.state_.dsee = {{.version = 1, .supported_modes = 3, .requested_enabled = 1,
        .requested_mode = 1, .effective_state = 1, .effective_mode = 1}, 1, DseeAvailability::Supported};
    scene.client.centered_ = scene.client.visible_ = true;
    scene.client.refreshQueue(true, false, now);
    scene.client.publish();
    scene.step();
    scene.ui.backdropFade_.aim(1, now, 140);
    now += 140;
    scene.step();
    scene.ui.backdropBrightness_ = .73f;
    struct Fixture {
        const char* name;
        const char* artist;
        const char* album;
        const char* dump;
        unsigned rate;
    };
    for (const Fixture fixture : {
        Fixture{"Takedown", "HUNTR/X", "KPop Demon Hunters (Soundtrack from the Netflix Film)", "pink", 48000},
        Fixture{"Circus Minimus", "JVZEL", "Cyberpunk 2077: More Music from Night City Radio", "yellow", 44100},
        Fixture{"HEAR ME OUT", "Amalee", "HEAR ME OUT", "dark", 48000}
    }) {
        auto& ui = scene.ui;
        std::strcpy(ui.tune_.track.path.data(), "/preview.flac");
        ui.tune_.track.stats.sample_rate = fixture.rate;
        ui.artwork_.info.rate = fixture.rate;
        ui.artwork_.info.bits = 24;
        std::strcpy(ui.artwork_.info.title.data(), fixture.name);
        std::strcpy(ui.artwork_.info.artist.data(), fixture.artist);
        std::strcpy(ui.artwork_.info.album.data(), fixture.album);
        const std::string path = fixture.dump;
        std::array<unsigned char, BackdropBytes> backdrop;
        for (size_t i = 0; i < backdrop.size(); i += 4) {
            const unsigned x = i / 4 % 32, y = i / 128;
            backdrop[i] = path == "dark" ? 14 + x : 180 + x;
            backdrop[i + 1] = path == "yellow" ? 160 + y : 28 + y;
            backdrop[i + 2] = path == "pink" ? 102 + x : 36 + x;
            backdrop[i + 3] = 255;
        }
        const auto tone = blurBackdrop(backdrop.data());
        assert(tone.visible);
        ui.backdropBrightness_ = tone.brightness;
        std::ofstream blurred(path + "-backdrop.rgba", std::ios::binary);
        blurred.write(reinterpret_cast<const char*>(backdrop.data()), backdrop.size());
        assert(blurred);
        ui.atlas_.select(CoverOwner::Player, 0);
        ui.atlas_.finish(CoverRegion::Full, true);
        scene.draw(fixture.name);
        scene.dump((path + "-quads.txt").c_str());
        ui.drawer_.set(true, now, 0);
        scene.draw("open drawer / six rows");
        scene.dump((path + "-drawer-quads.txt").c_str());
        ui.drawer_.set(false, now, 0);
        ui.tab_ = Tab::Settings;
        scene.dump((path + "-settings-quads.txt").c_str());
        ui.tab_ = Tab::Player;
    }
    testTouch(scene);
    stressRows(scene);
    const auto measure = [&](std::string_view text, int size) { return scene.font.measure(text, size); };
    const int labelWidth = measure(text(scene.ui.language_, DrawerVolumeLabel), DrawerVolumeLabelSize);
    const int valueWidth = measure("100%", DrawerVolumeValueSize);
    assert(labelWidth <= DrawerVolumeLabelWidth && valueWidth <= DrawerVolumeValueWidth);
    std::printf("Drawer volume label=%d/%d, value 100%%=%d/%d\n",
        labelWidth, DrawerVolumeLabelWidth, valueWidth, DrawerVolumeValueWidth);
    for (const auto format : {"MP3 44.1 kHz / 320 kbps", "MP3 48 kHz / 202 kbps", "MP3 48 kHz"}) {
        const auto width = measure(format, 17) + measure("DSEE", 14) + 19;
        assert(width <= ContentWidth);
        std::printf("%s + DSEE width=%d/%d\n", format, width, ContentWidth);
    }
    for (const auto footer : {
        std::initializer_list<Hint>{{"B", "Назад"}, {"X", "Шторка"}, {"L/R", "Вкладки"}, {"Y", "Играть"}},
        std::initializer_list<Hint>{{"B", "Свернуть"}, {"A", "Выбор"}, {"Y", "Карточка"}, {"←/→", "Громкость"}}
    }) {
        const int width = hintRowWidth(footer, hintSize(footer, measure), measure);
        assert(width <= ContentWidth);
        std::printf("footer width=%d/%d\n", width, ContentWidth);
    }
    assert(scene.peak <= MaxQuads - 32);
    std::printf("UI host frame peak=%u/%u, overflow=0, font scratch=%u (host font)\n",
        scene.peak, MaxQuads, scene.font.scratchPeak());
}
#endif
