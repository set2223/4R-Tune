#include <filesystem>

#define REAL_COVER_DECODERS
#define main stage4HostMain
#define FIXTURE_HOTKEYS_EXCHANGE fixtureHotkeysExchange
#define FIXTURE_RESUME_EXCHANGE fixtureResumeAfterSleepExchange
#include "integration.cpp"
#undef FIXTURE_RESUME_EXCHANGE
#undef FIXTURE_HOTKEYS_EXCHANGE
#undef main

#include <cmath>
#include <chrono>
#include <fstream>
#include <ranges>

#include "appearance.cpp"

#define private public
#include "overlay_ui.hpp"
#include "renderer.hpp"
#undef private
#include "ui_metrics.hpp"
#include "cover_fade.hpp"
#include "utf8.hpp"

#include <jpeglib.h>
#include <png.h>

static std::vector<unsigned char> fontBytes;
static std::vector<unsigned char> symbolBytes;
static std::array<unsigned char, stage1::AtlasWidth * stage1::AtlasHeight> atlasPixels;
static unsigned optionalFailures = 0, optionalReads = 0;
static bool standardFontAvailable = true, atlasWritable = true;

extern "C" DseeReply overlayHotkeysExchange(uint32_t command, uint8_t* out, const uint8_t* in) {
    if (out) {
        ++optionalReads;
        if (optionalFailures) {
            --optionalFailures;
            return {DseeReplyTransport, 1};
        }
    }
    return fixtureHotkeysExchange(command, out, in);
}

extern "C" DseeReply overlayResumeAfterSleepExchange(uint8_t* out, const uint8_t* in) {
    if (out) {
        ++optionalReads;
        if (optionalFailures) {
            --optionalFailures;
            return {DseeReplyTransport, 1};
        }
    }
    return fixtureResumeAfterSleepExchange(out, in);
}

static bool fullSizeJpeg = false;
static unsigned jpegScanlines = 0;
extern "C" boolean __real_jpeg_start_decompress(j_decompress_ptr jpeg);
extern "C" boolean __wrap_jpeg_start_decompress(j_decompress_ptr jpeg) {
    if (fullSizeJpeg)
        jpeg->scale_denom = 1;
    const auto ok = __real_jpeg_start_decompress(jpeg);
    jpegScanlines = jpeg->output_height;
    return ok;
}

Result plInitialize(PlServiceType) { return 0; }
void plExit() {}
Result plGetSharedFontByType(PlFontData* out, PlSharedFontType type) {
    if (type == PlSharedFontType_Standard && !standardFontAvailable)
        return 1;
    const auto& bytes = type == PlSharedFontType_Standard ? fontBytes : symbolBytes;
    *out = {bytes.data(), unsigned(bytes.size()), unsigned(type)};
    return 0;
}

namespace stage1 {
Renderer::~Renderer() = default;
bool Renderer::prepareAtlas() { return atlasWritable; }
bool Renderer::prepareCover(CoverRegion) { return coverPixels_ != nullptr; }
bool Renderer::prepareBackdrop() { return backdropReady(); }
void Renderer::writeBackdrop(const unsigned char* pixels) { std::memcpy(backdropPixels_, pixels, BackdropBytes); }
}

namespace {

struct Scene {
    Renderer renderer;
    FontAtlas font;
    TuneClient client;
    ProgressiveScratch scratch;
    MediaWorker media{scratch};
    OverlayUi ui{renderer, client, media, true};
    std::array<Quad, MaxQuads> quads{};

    Scene() {
        renderer.atlasPixels_ = atlasPixels.data();
        assert(font.initialize(renderer));
    }

    unsigned draw() {
        Canvas canvas(quads.data(), quads.size());
        font.beginFrame();
        ui.draw(canvas, font);
        assert(!canvas.overflowed());
        return canvas.size();
    }

    void step(Input input = {}, TouchSample touch = {true}) {
        assert(ui.update(input, ++now, touch));
        draw();
    }
};

size_t largestAllowed = SIZE_MAX;
size_t attempts = 0;
MediaWorker* cacheWorker = nullptr;
unsigned cacheWrites = 0;

constexpr std::string_view samples[] = {"ПЛЕЕР", "Настройки", "100%", "B", "ЩЁЖ USB"};
constexpr unsigned lengths[] = {5, 9, 4, 1, 6};

using Coverage = std::array<unsigned char, 32 * 32>;

Coverage coverage(const Quad& quad) {
    assert(quad.style.h == float(Shape::Glyph) && quad.rect.w > 0 && quad.rect.h > 0);
    assert(quad.data.x >= 0 && quad.data.y >= 0 && quad.data.w > 0 && quad.data.h > 0);
    const int x = std::lround(quad.data.x * AtlasWidth);
    const int y = std::lround(quad.data.y * AtlasHeight);
    const int w = std::lround(quad.data.w * AtlasWidth);
    const int h = std::lround(quad.data.h * AtlasHeight);
    assert(w <= 32 && h <= 32 && x + w <= AtlasWidth && y + h <= AtlasHeight);
    Coverage result{};
    for (int row = 0; row < h; ++row)
        std::copy_n(&atlasPixels[(y + row) * AtlasWidth + x], w, &result[row * 32]);
    assert(std::ranges::any_of(result, [](auto alpha) { return alpha != 0; }));
    return result;
}

void selectTheme(Scene& scene) {
    scene.ui.tab_ = Tab::Settings;
    scene.ui.settingsPage_ = SettingsPage::Appearance;
    scene.ui.setting_ = Setting::Theme;
    assert(scene.ui.update({.select = true}, ++now, {true}));
}

void testGlyphs() {
    std::array<Coverage, 25> expected{};
    Coverage question{};
    {
        Scene baseline;
        baseline.font.beginFrame();
        unsigned index = 0;
        for (unsigned i = 0; i < std::size(samples); ++i) {
            Canvas canvas(baseline.quads.data(), baseline.quads.size());
            baseline.font.text(canvas, samples[i], 20, 70, 400, 26, rgba(0xffffff));
            assert(canvas.size() == lengths[i]);
            for (unsigned j = 0; j < canvas.size(); ++j)
                expected[index++] = coverage(baseline.quads[j]);
        }
        Canvas canvas(baseline.quads.data(), baseline.quads.size());
        baseline.font.text(canvas, "?", 20, 70, 400, 26, rgba(0xffffff));
        assert(canvas.size() == 1);
        question = coverage(baseline.quads[0]);
        for (const auto& glyph : expected)
            assert(glyph != question);
    }
    atlasPixels.fill(0);
    Scene scene;
    AppearanceSystem system{};
    scene.ui.setAppearance({}, system);
    attempts = 0;
    const auto drawSamples = [&](unsigned words) {
        scene.font.beginFrame();
        unsigned index = 0;
        for (unsigned i = 0; i < words; ++i) {
            Canvas canvas(scene.quads.data(), scene.quads.size());
            scene.font.text(canvas, samples[i], 20, 70, 400, 26, rgba(0xffffff));
            assert(canvas.size() == lengths[i]);
            for (unsigned j = 0; j < canvas.size(); ++j) {
                const auto& pixels = coverage(scene.quads[j]);
                assert(pixels == expected[index]);
                ++index;
            }
        }
    };
    // Cold Latitude under a contiguous allocation ceiling, then a Sony frame
    // caches '?' while memory is available. No sample glyph is prewarmed.
    largestAllowed = 20'480;
    drawSamples(4);
    assert(scene.draw() > 100 && scene.quads[0].style.h == float(Shape::LatitudePanel)
        && scene.quads[0].low == LatitudeFallback && scene.quads[0].high == LatitudeFallback);
    largestAllowed = SIZE_MAX;
    selectTheme(scene);
    assert(scene.ui.appearance().sony);
    assert(scene.draw() > 100 && scene.quads[0].style.h == float(Shape::Box));
    largestAllowed = 2'288;
    selectTheme(scene);
    assert(!scene.ui.appearance().sony);
    drawSamples(std::size(samples));
    assert(scene.draw() > 100 && scene.quads[0].style.h == float(Shape::LatitudePanel)
        && scene.quads[0].low == LatitudeFallback && scene.quads[0].high == LatitudeFallback);
    largestAllowed = SIZE_MAX;
    assert(attempts == 0 && scene.font.scratchFailures() == 0);
    std::printf("Latitude -> Sony -> Latitude: 19 + 25 matching glyph bitmaps, zero malloc calls, scratch peak=%u B\n",
        scene.font.scratchPeak());
}

void testBorderIni() {
    constexpr char path[] = "/config/sys-tune/ui.ini";
    FsFileSystem sd{};
    assert(readAppearance() == Appearance{});
    for (const bool sony : {false, true})
        for (const bool gradient : {false, true})
            for (const bool border : {false, true})
                for (const bool elements : {false, true}) {
                    const Appearance original{sony, gradient, border, elements};
                    assert(Appearance::unpack(original.pack()) == original);
                    assert(saveAppearance(sd, original));
                    assert(files[path].find(border ? "window_border=on\n" : "window_border=off\n") != std::string::npos);
                    assert(files[path].find(elements ? "ui_gradient=on\n" : "ui_gradient=off\n") != std::string::npos);
                    assert(readAppearance() == original);
                }
    assert(saveAppearance(sd, {false, true, false, false}));
    failRename = "/config/sys-tune/ui.ini.tmp";
    assert(!saveAppearance(sd, {}));
    assert((readAppearance() == Appearance{false, true, false, false}));
    files[path] = "[other]\nwindow_border=off\nui_gradient=off\n[appearance]\ntheme=sony\n";
    assert(readAppearance().windowBorder && readAppearance().uiGradient);
    for (auto invalid : {"", "of", "OFF", "1", "broken"}) {
        files[path] = std::string("[appearance]\nwindow_border=") + invalid + '\n';
        assert(readAppearance().windowBorder);
        files[path] = std::string("[appearance]\nui_gradient=") + invalid + '\n';
        assert(readAppearance().uiGradient);
    }
    std::puts("Appearance INI: defaults, invalid values, 16 round trips and rollback PASS");
}

void testBaselinesAndIcons() {
    Scene scene;
    constexpr int baseline = 70;
    for (const auto label : {"Latitude", "Атлас дшнции"}) {
        std::array<float, 32> bottoms{};
        scene.font.beginFrame();
        Canvas reference(scene.quads.data(), scene.quads.size());
        scene.font.text(reference, label, 20, baseline, 400, 26, rgba(0xffffff));
        for (unsigned i = 0; i < reference.size(); ++i)
            bottoms[i] = scene.quads[i].rect.y + scene.quads[i].rect.h;
        if (std::string_view(label) == "Latitude") {
            assert(reference.size() == 8);
            assert(std::abs(bottoms[6] - bottoms[2]) <= 1.f);
        }
        for (int size : {16, 17, 18, 19, 20, 23, 24, 28}) {
            Canvas scaled(scene.quads.data(), scene.quads.size());
            scene.font.text(scaled, label, 20, baseline, 400, size, rgba(0xffffff));
            assert(scaled.size() == reference.size());
            for (unsigned i = 0; i < scaled.size(); ++i) {
                const auto& rect = scene.quads[i].rect;
                const float expected = baseline + (bottoms[i] - baseline) * size / 26;
                assert(std::abs(rect.y + rect.h - expected) < .001f);
            }
        }
    }

    std::array<Coverage, unsigned(SettingsIcon::Count)> masks;
    for (unsigned i = 0; i < masks.size(); ++i) {
        auto& mask = masks[i];
        Canvas canvas(scene.quads.data(), scene.quads.size());
        scene.font.icon(canvas, SettingsIcon(i), 50, 50, rgba(0xffffff));
        assert(canvas.size() == 1 && scene.quads[0].rect.w == SettingsIconSize);
        mask = coverage(scene.quads[0]);
        assert(std::ranges::any_of(mask, [](auto a) { return a > 0 && a < 255; }));
        assert(std::ranges::any_of(mask, [](auto a) { return a == 255; }));
        for (unsigned j = 0; j < i; ++j)
            assert(mask != masks[j]);
    }
    scene.ui.tab_ = Tab::Settings;
    scene.draw();
    for (unsigned i = 0; i < masks.size(); ++i) {
        Canvas canvas(scene.quads.data(), scene.quads.size());
        scene.font.icon(canvas, SettingsIcon(i), 50, 50, rgba(0xffffff));
        assert(coverage(scene.quads[0]) == masks[i]);
    }
    std::puts("Latitude and Cyrillic: consistent projected baseline at eight sizes. Nine distinct 24x24 R8 masks with fractional coverage PASS");
}

void testElementQuads() {
    Scene scene;
    scene.client.started_ = true;
    scene.ui.tune_.state = TuneState::Ready;
    scene.ui.tune_.musicVolume = .65f;
    scene.ui.tune_.gameVolumeAvailable = true;
    scene.ui.tune_.gameVolume = .75f;
    std::strcpy(scene.ui.tune_.gameName.data(), "Current game");
    scene.ui.tune_.defaultVolume = .5f;
    scene.ui.tune_.shuffle = TuneShuffleMode_On;
    scene.ui.tune_.repeat = TuneRepeatMode_All;
    std::strcpy(scene.ui.tune_.track.path.data(), "/Track.mp3");
    scene.ui.tune_.track.stats.sample_rate = 48'000;
    scene.ui.tune_.track.stats.current_frame = 24'000;
    scene.ui.tune_.track.stats.total_frames = 48'000;
    scene.client.published_ = scene.ui.tune_;
    const auto boxKind = [&](unsigned count, float kind) {
        return std::ranges::count_if(std::span(scene.quads.data(), count), [&](const Quad& q) {
            return q.style.h == float(Shape::Box) && q.data.x == kind;
        });
    };
    unsigned peak = 0;
    for (bool sony : {false, true}) {
        scene.ui.tab_ = Tab::Settings;
        scene.ui.settingsPage_ = SettingsPage::Appearance;
        scene.ui.setting_ = Setting::UiGradient;
        scene.ui.setAppearance({sony, true, true, true}, {});
        const auto count = scene.draw();
        peak = std::max(peak, count);
        assert(boxKind(count, 1) == 3 && boxKind(count, 2) == 3 && boxKind(count, 3) == 2);
        const auto game = SettingsVolumeY[unsigned(Setting::Game)];
        assert(game + SettingsGameSliderOffset + 2.5f - 7.f >
            game + SettingsVolumeDetailBaseline + 4.f);
        scene.step({.select = true});
        assert(!scene.ui.appearance().uiGradient);
        const unsigned off = scene.draw();
        assert(!boxKind(off, 1) && !boxKind(off, 2) && !boxKind(off, 3));
        assert(std::ranges::any_of(std::span(scene.quads.data(), off), [](const Quad& q) {
            return q.rect.x == SettingsVolumeX && q.rect.h == 5 && q.low == rgba(0x2de2ff) && q.low == q.high;
        }));
        scene.step({.select = true});
        assert(scene.ui.appearance().uiGradient);
        scene.ui.tab_ = Tab::Player;
        const auto player = scene.draw();
        peak = std::max(peak, player);
        assert(boxKind(player, 1) == 1 && boxKind(player, 2) == 1);
        assert(std::ranges::any_of(std::span(scene.quads.data(), player), [](const Quad& q) {
            return q.style.h == float(Shape::Box) && q.data.x == 1
                && q.rect.x == ProgressX && q.rect.w == ProgressWidth / 2
                && q.data.y == 5 && q.data.w == 10 && q.rect.y == ProgressY - 10
                && q.rect.h == 25 && q.low == rgba(0x00e5ff) && q.high == rgba(0xe040fb);
        }));
        assert(std::ranges::any_of(std::span(scene.quads.data(), player), [](const Quad& q) {
            return q.style.h == float(Shape::Box) && q.data.x == 2 && q.data.y == 7
                && q.data.w == 10 && q.rect.w == 34 && q.rect.h == 34;
        }));
        scene.ui.setDrawer(true);
        const auto drawer = scene.draw();
        peak = std::max(peak, drawer);
        assert(boxKind(drawer, 1) == 1 && boxKind(drawer, 2) == 1); // Only drawer volume is visible.
        assert(std::ranges::any_of(std::span(scene.quads.data(), drawer), [](const Quad& q) {
            return q.style.h == float(Shape::Box) && q.data.x == 1
                && q.rect.x == DrawerVolumeX && q.rect.y == DrawerTop + 82 - q.data.w;
        }));
        scene.ui.setAppearance({sony, true, true, false}, {});
        assert(boxKind(scene.draw(), 1) == 0);
        scene.ui.setDrawer(false);
    }
    std::printf("UI gradient in both themes: 3 settings tracks, live toggles, player and drawer, cyan off, peak=%u/%u PASS\n",
        peak, MaxQuads);
}

void testCoverPlaceholder() {
    Scene scene;
    assert(!settingsMetrics.empty());
    assert(settingsMetrics.back().starts_with("placeholder note font=NintendoExt codepoint=U+266B "));
    std::array<unsigned char, 64 * 64> note{};
    for (unsigned y = 0; y < 64; ++y)
        std::copy_n(atlasPixels.data() + y * AtlasWidth, 64, note.data() + y * 64);
    assert(std::ranges::count(note, 255) > 100);
    assert(std::ranges::count_if(note, [](auto a) { return a > 0 && a < 255; }) > 40);
    for (unsigned i = 0; i < 64; ++i)
        assert(!note[i] && !note[63 * 64 + i] && !note[i * 64] && !note[i * 64 + 63]);
    bool joinedHorizontally = false, joinedVertically = false;
    for (unsigned i = 0; i < 64; ++i) {
        joinedHorizontally |= note[i * 64 + 31] == 255 && note[i * 64 + 32] == 255;
        joinedVertically |= note[31 * 64 + i] == 255 && note[32 * 64 + i] == 255;
    }
    assert(joinedHorizontally && joinedVertically);
    for (const bool sony : {false, true}) {
        scene.ui.setAppearance({sony}, {});
        const auto count = scene.draw();
        const auto quads = std::span(scene.quads.data(), count);
        const auto notes = std::ranges::count_if(quads, [&](const Quad& q) {
            return q.style.h == float(Shape::Glyph) && q.rect.w == 64 && q.rect.h == 64
                && q.data.w == 64.f / AtlasWidth && q.data.h == 64.f / AtlasHeight
                && q.low == rgba(0xbec9db, 210) && q.high == q.low;
        });
        assert(notes == 1 && count < MaxQuads);
    }
    for (unsigned y = 0; y < 64; ++y)
        assert(std::equal(note.data() + y * 64, note.data() + (y + 1) * 64, atlasPixels.data() + y * AtlasWidth));
    std::puts("U+266B: 64x64 system-font slot, continuous coverage across cell edges, one 1:1 quad: PASS");
}

void expectLabel(Scene& scene, std::string_view label, int x, int baseline, int width, int size,
                 Color ink, TextAlign align = TextAlign::Left) {
    const auto frame = std::span(scene.quads).first(scene.draw());
    std::array<Quad, 128> expected{};
    Canvas text(expected.data(), expected.size());
    assert(scene.font.measure(label, size) <= width);
    scene.font.text(text, label, x, baseline, width, size, ink, align);
    assert(text.size());
    assert(std::ranges::search(frame, std::span(expected).first(text.size()),
        [](const Quad& a, const Quad& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }).begin() != frame.end());
}

void testHotkeySettings() {
    Scene scene;
    server = Server::Stage5b;
    scene.client.started_ = true;
    scene.client.refresh(++now);
    scene.client.publish();
    scene.ui.tab_ = Tab::Settings;
    scene.ui.setting_ = Setting::CategoryAppearance;
    scene.step({.down = true});
    assert(scene.ui.setting_ == Setting::CategoryHotkeys);
    expectLabel(scene, "Горячие клавиши", 73, 614, 316, 20, rgba(0xf4f6fa));
    scene.step({.select = true});
    assert(scene.ui.settingsPage_ == SettingsPage::Hotkeys && scene.ui.setting_ == Setting::HotkeysEnabled);
    assert(scene.ui.tune_.ready() && scene.ui.tune_.dsee.available() && !scene.ui.tune_.hotkeysAvailable);
    expectLabel(scene, "Недоступно", 295, 418, 112, 17, rgba(0xb5c0d0), TextAlign::Right);
    scene.step({.select = true});
    assert(!scene.client.queued_ && !hotkeyWrites);
    scene.step({.back = true});
    assert(scene.ui.setting_ == Setting::CategoryHotkeys);
    scene.client.close();

    hotkeyServer = true;
    scene.client.refresh(++now);
    scene.client.publish();
    assert(hotkeyMarks == 1 && scene.client.published_.hotkeysMask == 15);
    scene.step();
    scene.step({}, {true, 1, 0, 130, 609});
    scene.step();
    assert(scene.ui.settingsPage_ == SettingsPage::Hotkeys);
    for (unsigned i = 0; i < 4; ++i) {
        const auto hit = scene.ui.hits_.at(80, 383 + i * 66);
        assert(hit.kind == HitKind::Setting && hit.y == 380 + int(i) * 66 && hit.h == 64);
    }

    const auto apply = [&](unsigned expected, bool supported = true) {
        assert(scene.client.queued_ == 1);
        const auto command = scene.client.commands_[scene.client.read_++ % scene.client.CommandCapacity];
        --scene.client.queued_;
        assert(command.action == TuneAction::ToggleHotkey);
        scene.client.apply(command, ++now);
        scene.client.publish();
        scene.step();
        assert(scene.ui.tune_.ready() && scene.ui.tune_.hotkeysAvailable == supported && hotkeySetting == expected);
    };
    scene.step({.select = true});
    apply(14);
    expectLabel(scene, "+ и крестовина", 37, SettingsRowsY + SettingsRowStep + SettingsTitleBaseline,
        SettingsSwitchLabelWidth, SettingsLabelSize, rgba(0xb5c0d0));
    const auto frame = std::span(scene.quads).first(scene.draw());
    assert(std::ranges::any_of(frame, [](const Quad& q) {
        return q.rect.x == 387 && q.rect.y == 470 && q.rect.w == 16 && q.low == rgba(0xb5c0d0);
    })); // A muted group still displays its enabled knob position.
    scene.step({}, {true, 1, 0, 400, 535});
    scene.step();
    apply(10);
    scene.step({.up = true});
    scene.step({.up = true});
    scene.step({.select = true});
    apply(11);
    hotkeySetAvailable = false;
    scene.step({.select = true});
    apply(11, false);
    expectLabel(scene, "Недоступно", 295, 418, 112, 17, rgba(0xb5c0d0), TextAlign::Right);
    assert(hotkeyWrites == 3);
    hotkeyServer = false;
    hotkeySetAvailable = true;
    hotkeySetting = 15;
    server = Server::Modern;
    std::puts("Hotkeys settings: four rows, buttons and touch, retained group bits, legacy NSP and missing write command PASS");
}

void testOptionalConfigRetry() {
    TuneClient client;
    const unsigned previousMarks = hotkeyMarks;
    server = Server::Stage5b;
    hotkeyServer = true;
    optionalFailures = 2;
    optionalReads = 0;
    client.refresh(++now);
    assert(client.state_.ready() && !client.state_.resumeAvailable && !client.state_.hotkeysAvailable);
    assert(optionalReads == 2);
    client.refresh(now += 250);
    assert(optionalReads == 2);
    client.refresh(now += 2000);
    assert(optionalReads == 4 && client.state_.resumeAvailable && client.state_.hotkeysAvailable);
    optionalFailures = 2;
    client.refresh(now += 2000);
    assert(optionalReads == 6 && !client.state_.resumeAvailable && !client.state_.hotkeysAvailable);
    client.refresh(now += 2000);
    assert(optionalReads == 8 && client.state_.resumeAvailable && client.state_.hotkeysAvailable);
    client.close();
    server = Server::Stock;
    hotkeyServer = false;
    client.refresh(++now);
    assert(optionalReads == 10 && !client.state_.resumeAvailable && !client.state_.hotkeysAvailable);
    client.refresh(now += 2000);
    assert(optionalReads == 10 && client.state_.ready());
    hotkeyMarks = previousMarks;
    server = Server::Modern;
    std::puts("Optional IPC 66/68: transient failure retries on the slow poll, missing commands omitted until reconnect PASS");
}

void testFontFailureAndSaturation() {
    Renderer renderer;
    renderer.atlasPixels_ = atlasPixels.data();
    {
        FontAtlas font;
        standardFontAvailable = false;
        assert(!font.initialize(renderer));
        standardFontAvailable = true;
    }
    {
        FontAtlas font;
        atlasWritable = false;
        assert(!font.initialize(renderer));
        atlasWritable = true;
    }
    Scene scene;
    scene.font.beginFrame();
    Canvas canvas(scene.quads.data(), scene.quads.size());
    constexpr auto ink = rgba(0xffffff);
    scene.font.text(canvas, "?", 16, 40, 100, 26, ink);
    const Rect question = scene.quads[0].data;
    const auto useGlyphs = [&](std::string_view text) {
        for (size_t pos = 0; pos < text.size();) {
            const auto next = utf8Next(text, pos).next;
            scene.font.text(canvas, text.substr(pos, next - pos), 16, 40, 100, 26, ink);
            pos = next;
        }
    };
    useGlyphs("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
    useGlyphs("АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯабвгдеёжзийклмнопрстуфхцчшщъыьэюя");
    const unsigned before = canvas.size();
    const unsigned failures = scene.font.glyphFailures();
    const int advance = scene.font.measure("я", 26);
    scene.font.text(canvas, "яA", 16, 40, 100, 26, ink);
    assert(canvas.size() == before + 2 && !canvas.overflowed());
    assert(std::memcmp(&scene.quads[before].data, &question, sizeof(question)) == 0);
    assert(failures > 0 && scene.font.glyphFailures() == failures + 1);
    const int space = scene.font.measure(" ", 26);
    scene.font.text(canvas, " A", 16 + advance - space, 40, 100, 26, ink);
    assert(scene.quads[before + 1].rect.x == scene.quads[before + 2].rect.x);
    assert(canvas.size() == 132);
    std::puts("FontAtlas: Standard and atlas required, full frame paints pinned ? with original advance PASS");
}

void testCoverFrameStep() {
    Scene scene;
    scene.ui.atlas_.select(CoverOwner::Player, 0);
    scene.ui.atlas_.finish(CoverRegion::Full, true);
    const auto opacity = [&](u64 tick) {
        scene.ui.now_ = tick;
        const auto frame = std::span(scene.quads).first(scene.draw());
        const auto cover = std::ranges::find_if(frame, [](const Quad& q) {
            return q.style.h == float(Shape::Cover);
        });
        assert(cover != frame.end());
        return cover->style.y;
    };
    assert(opacity(200) == 0.f);
    assert(std::abs(opacity(400) - smoothFade(32.f / 120)) < .0001f);
    assert(std::abs(opacity(416) - smoothFade(48.f / 120)) < .0001f);
    assert(opacity(500) < 1.f && opacity(600) < 1.f && opacity(700) == 1.f);
    std::puts("Cover fade: 120 ms smoothstep caps delayed frame at 32 ms PASS");
}

void testFileCards() {
    Scene scene;
    scene.ui.tab_ = Tab::Files;
    scene.ui.files_.count = 10;
    scene.ui.files_.more = true;
    for (auto& row : scene.ui.files_.rows)
        std::strcpy(row.name.data(), "12 - A track with a long title underneath the path.flac");
    scene.ui.files_.rows[0].folder = true;
    std::strcpy(scene.ui.files_.rows[0].name.data(), "ost");
    expectLabel(scene, "SD /", 36, 90, 373, 21, rgba(0xf4f6fa));
    std::strcpy(scene.ui.folder_.data(), "/music/ost");
    expectLabel(scene, "music / ost", 36, 90, 373, 21, rgba(0xf4f6fa));
    const auto longPath = "/" + std::string(200, 'W') + "/Parent/Текущая";
    std::strcpy(scene.ui.folder_.data(), longPath.c_str());
    expectLabel(scene, ".../Parent/Текущая", 36, 90, 373, 21, rgba(0xf4f6fa));
    expectLabel(scene, ".../Parent/Текущая", 36, 90, 373, 21, rgba(0xf4f6fa));
    std::strcpy(scene.ui.folder_.data(), "/music/ost");
    expectLabel(scene, "music / ost", 36, 90, 373, 21, rgba(0xf4f6fa));
    std::strcpy(scene.ui.folder_.data(), longPath.c_str());
    std::puts("Files caption: formatted path across repeated frames and directory changes PASS");
    expectLabel(scene, "Строки 1–10 ↓", 36, 647, 373, 15, rgba(0xc8d1df), TextAlign::Right);
    for (bool gradient : {false, true}) {
        scene.ui.setAppearance({.uiGradient = gradient}, {});
        const auto frame = std::span(scene.quads).first(scene.draw());
        for (unsigned row = 0; row < 3; ++row) {
            const auto icon = std::ranges::find_if(frame, [&](const Quad& q) {
                return q.style.h == float(Shape::Glyph) && q.rect.x == 36 && q.rect.y == 113 + 46 * row
                    && q.rect.w == 24 && q.rect.h == 24;
            });
            assert(icon != frame.end());
            const auto mask = coverage(*icon);
            assert(std::ranges::any_of(mask, [](auto alpha) { return alpha && alpha < 255; }));
        }
        assert(std::ranges::any_of(frame, [=](const Quad& q) {
            return q.rect.x == 28 && q.rect.y == 105 && q.rect.w == 392 && q.data.x == 3;
        }) == gradient);
        assert(std::ranges::any_of(frame, [](const Quad& q) {
            return q.rect.x == 38 && q.rect.y == 194 && q.rect.w == 369 && q.rect.h == 1;
        }));
        assert(scene.ui.hits_.at(110, 125).kind == HitKind::File);
    }
    settingsMetrics.clear();
    logUiMetrics(scene.font);
    unsigned paths = 0, hotkeys = 0;
    for (const auto& metric : settingsMetrics) {
        if (metric.starts_with("UI files path=")) {
            ++paths;
            assert(metric.ends_with("clipped=0"));
            std::puts(metric.c_str());
        } else if (metric.starts_with("UI settings ") && !metric.starts_with("UI settings footer ")) {
            ++hotkeys;
            assert(metric.ends_with("clipped=0"));
            std::puts(metric.c_str());
        }
    }
    assert(paths == 4 && hotkeys >= 25);
    std::puts("Files: SD heading, UTF-8 suffix, 24x24 icons, inset dividers, gradient focus, row counter and hit targets PASS");
}

void testFileSorting() {
    auto oldDirs = std::move(dirs);
    auto oldFiles = std::move(files);
    dirs = {"/.hidden", "/4IFIR", "/atmosphere", "/games", "/Nintendo", "/switch", "/Videos",
        "/Music", "/OST", "/musicology", "/Zzz", "/games/Backing", "/games/Старое",
        "/games/САУНДТРЕКИ", "/games/ЖИВАЯ МУЗЫКА", "/games/FLAC-live", "/games/Stage_AuDio",
        "/games/config", "/games/zzz", "/games/Audio2"};
    files = {{"/Bb.mp3", ""}, {"/aa.flac", ""}, {"/Readme.txt", ""}, {"/games/09.WAV", ""}, {"/games/A.mp3", ""}};
    hostUnsortedDirectory = true;
    FsFileSystem sd{};
    DirectoryScanner scanner;
    Generation generation;
    u64 ticket = 0;
    const auto pageAt = [&](const char* path, unsigned first) {
        SdPath folder{};
        std::strcpy(folder.data(), path);
        generation.set(++ticket);
        DirectoryPage page{.ticket = ticket, .first = first};
        scanner.fetch(page, sd, folder, DirectoryFilter::Audio, generation);
        assert(!page.error);
        return page;
    };
    const auto checkRows = [](const DirectoryPage& page, bool more, std::initializer_list<std::string_view> expected) {
        assert(page.count == expected.size() && page.more == more);
        unsigned i = 0;
        for (auto name : expected) {
            if (name != page.rows[i].name.data())
                std::fprintf(stderr, "expected row %u: %.*s, got %s\n", i, int(name.size()), name.data(), page.rows[i].name.data());
            assert(name == page.rows[i++].name.data());
        }
    };
    const auto first = pageAt("/", 0);
    checkRows(first, true, {"Music", "OST", "games", "musicology", "Videos", "Zzz",
        "4IFIR", "atmosphere", "Nintendo", "switch"});
    const auto next = pageAt("/", 10);
    checkRows(next, false, {"aa.flac", "Bb.mp3"});
    assert(!next.rows[0].folder && !next.rows[1].folder);
    const auto sub = pageAt("/games", 0);
    checkRows(sub, true, {"FLAC-live", "Stage_AuDio", "ЖИВАЯ МУЗЫКА", "САУНДТРЕКИ",
        "Audio2", "Backing", "config", "zzz", "Старое", "09.WAV"});
    Scene scene;
    scene.ui.tab_ = Tab::Files;
    std::strcpy(scene.ui.folder_.data(), "/games");
    scene.ui.files_ = sub;
    expectLabel(scene, "На уровень выше", 69, 132, 288, 21, rgba(0xf4f6fa));
    assert(scene.ui.hits_.at(80, 120).index == 0 && scene.ui.hits_.at(80, 166).index == 1);
    const auto tail = pageAt("/games", 10);
    checkRows(tail, false, {"A.mp3"});
    checkRows(pageAt("/", 10), false, {"aa.flac", "Bb.mp3"});
    checkRows(pageAt("/", 0), true, {"Music", "OST", "games", "musicology", "Videos", "Zzz",
        "4IFIR", "atmosphere", "Nintendo", "switch"});
    dirs = std::move(oldDirs);
    files = std::move(oldFiles);
    hostUnsortedDirectory = false;
    std::puts("Files sorting: root tiers, parent row, Latin/Cyrillic words, and forward/backward pagination PASS");
}

Scene* opening = nullptr;

std::string embedMp3(std::string_view mime, std::string_view image, std::string_view title = "First title") {
    std::string tags;
    const auto frame = [&](const char* id, const std::string& payload) {
        tags += id;
        for (const int shift : {24, 16, 8, 0})
            tags += char(payload.size() >> shift);
        tags.append(2, '\0');
        tags += payload;
    };
    // Put the large picture first. The reader must get all three following tags before decode.
    frame("APIC", std::string(1, '\0') + std::string(mime) + std::string("\0\x03\0", 3) + std::string(image));
    frame("TIT2", std::string(1, '\0') + std::string(title));
    frame("TPE1", std::string("\0First artist", 13));
    frame("TALB", std::string("\0First album", 12));
    std::string track("ID3\x03\0\0", 6);
    for (const int shift : {21, 14, 7, 0})
        track += char((tags.size() >> shift) & 127);
    return track + tags;
}

void expectTrackFrame(Scene& scene, std::string_view title, bool cover) {
    const auto frame = std::span(scene.quads).first(scene.draw());
    assert(std::ranges::any_of(frame, [](const Quad& q) { return q.style.h == float(Shape::Cover); }) == cover);
    auto titles = frame | std::views::filter([](const Quad& q) {
        return q.style.h == float(Shape::Glyph) && q.low == rgba(0xf4f6fa) && q.rect.y > 362 && q.rect.y < 392;
    });
    std::array<Quad, 32> expected{};
    Canvas canvas(expected.data(), expected.size());
    scene.font.text(canvas, title, ContentLeft, 390, ContentWidth, 28, rgba(0xf4f6fa),
        TextAlign::Center, 0, 54, scene.ui.glyphShadow_);
    const bool match = std::ranges::equal(titles, std::span(expected).first(canvas.size()),
        [](const Quad& a, const Quad& b) { return std::memcmp(&a, &b, sizeof(Quad)) == 0; });
    if (!match)
        std::fprintf(stderr, "Expected title: %.*s (cover=%d), published tag: %s\n",
            int(title.size()), title.data(), cover, scene.ui.artwork_.info.title.data());
    assert(match);
}

void expectCoverNote(Scene& scene, bool visible) {
    const auto frame = std::span(scene.quads).first(scene.draw());
    const auto notes = std::ranges::count_if(frame, [](const Quad& q) {
        return q.style.h == float(Shape::Glyph) && q.rect.w == 64 && q.rect.h == 64
            && q.data.w == 64.f / AtlasWidth && q.data.h == 64.f / AtlasHeight;
    });
    assert(notes == int(visible));
}

void testTrackFrames(const std::filesystem::path& fixtures) {
    constexpr const char* paths[]{"/Opening.mp3", "/Next.mp3"};
    constexpr const char* names[]{"First title", "Second title"};
    constexpr const char* images[]{"interleaved-red.jpg", "point-blue.jpg"};
    for (unsigned track = 0; track < std::size(paths); ++track) {
        std::ifstream input(fixtures / images[track], std::ios::binary);
        assert(input);
        const std::string image{std::istreambuf_iterator<char>(input), {}};
        auto& file = files[paths[track]];
        file = embedMp3("image/jpeg", image, names[track]);
        for (unsigned i = 0; i < 11; ++i) {
            // Ten 192 kbps MPEG-1 frames and one 160 kbps frame at 48 kHz.
            file.append(i == 10 ? "\xff\xfb\xa4\0" : "\xff\xfb\xb4\0", 4);
            file.append(i == 10 ? 476 : 572, '\0');
        }
    }
    // Prime the second track through the real cache writer.
    {
        std::array<unsigned char, CoverSize * CoverSize * 4> pixels{};
        ProgressiveScratch scratch;
        MediaWorker worker(scratch);
        assert(worker.initialize(pixels.data(), true));
        ArtworkJob job{.ticket = 1, .region = CoverRegion::Full, .backdrop = true};
        std::strcpy(job.track.path.data(), paths[1]);
        job.track.stats.sample_rate = 48'000;
        job.track.stats.total_frames = trackFrames;
        dirs.insert("/config/sys-tune");
        hostCacheWritable = true;
        worker.requestArtwork(job);
        FsFileSystem sd{};
        worker.processArtwork(&sd, job);
        hostCacheWritable = false;
        assert(worker.artworkResult_.hasImage);
    }
    const auto oldQueue = queue;
    const auto oldIndex = index;
    queue = {paths[0], paths[1]};
    for (bool sony : {false, true}) {
        Scene scene;
        std::array<unsigned char, CoverSize * CoverSize * 4> cover{};
        std::array<unsigned char, BackdropBytes> backdrop{};
        scene.renderer.coverPixels_ = cover.data();
        if (sony)
            scene.renderer.backdropPixels_ = backdrop.data();
        play = sony;
        AppearanceSystem system{};
        scene.ui.setAppearance({sony}, system);
        opening = &scene;
        hostWait = [](UEvent*, u64) -> Result { assert(false); return host::io; };
        assert(scene.client.initialize() && scene.media.initialize(cover.data(), sony));
        const auto start = now;
        assert(scene.ui.update({}, now) && now == start);
        assert(!scene.ui.tune_.ready() && !scene.media.artworkPending_);
        expectTrackFrame(scene, "Сервис tune недоступен", false);
        if (!sony) {
            assert(scene.quads[0].style.h == float(Shape::LatitudePanel));
            assert(scene.quads[0].low == LatitudeFallback && scene.quads[0].high == LatitudeFallback);
        }
        hostWait = [](UEvent* event, u64 timeout) -> Result {
            if (event == &opening->client.wake_) {
                assert(timeout == 25'000'000);
                opening->client.stop_.store(true);
            } else {
                assert(event == &opening->media.wake_ && timeout == UINT64_MAX);
                opening->media.stop_.store(true);
            }
            return 0;
        };
        for (unsigned track = 0; track < std::size(paths); ++track) {
            now += 500;
            index = track;
            scene.client.stop_.store(false);
            scene.client.run();
            assert(scene.ui.update({}, now) && scene.media.artworkPending_);
            assert(scene.ui.tune_.ready() && scene.ui.tune_.playEnabled == sony && scene.ui.tune_.dsee.available());
            assert(scene.ui.tune_.track.stats.total_frames == trackFrames);
            const auto& job = scene.media.requestedArtwork_;
            assert(job.waitSince == now && job.region == CoverRegion::Full && job.backdrop == sony);
            expectTrackFrame(scene, "", false);
            expectCoverNote(scene, false);
            if (track == 0) {
                now += 59;
                assert(scene.ui.update({}, now));
                expectTrackFrame(scene, "", false);
                expectCoverNote(scene, false);
                assert(scene.ui.update({}, ++now));
                expectTrackFrame(scene, basename(paths[track]), false);
                expectCoverNote(scene, true);
            } else {
                now += 23;
                hostWatchedFile = &files.at(paths[track]);
                hostWatchedReads = 0;
            }

            hostFlush = [](void* pixels, size_t size) {
                assert(pixels == opening->renderer.coverPixels_ && size == CoverSize * CoverSize * 4);
                assert(opening->ui.update({}, ++now));
                // Pixels have been decoded, but the worker still owns the job.
                const bool miss = index == 0;
                expectTrackFrame(*opening, miss ? basename(opening->ui.tune_.track.path.data()) : "", false);
                expectCoverNote(*opening, miss);
            };
            const auto beforeDecode = now;
            hostFileOpens = 0;
            attempts = 0;
            largestAllowed = 1488;
            scene.media.stop_.store(false);
            scene.media.run();
            largestAllowed = SIZE_MAX;
            hostFlush = nullptr;
            assert(attempts == 0 && hostFileOpens == (track ? 2 : 1) && now == beforeDecode + 1);
            assert(!track || hostWatchedReads == 0);
            hostWatchedFile = nullptr;
            assert(scene.media.artworkResult_.hasImage && !scene.ui.atlas_.ready(CoverRegion::Full));
            assert(scene.ui.update({}, now));
            expectTrackFrame(scene, names[track], true);
            expectCoverNote(scene, track == 0);
            const auto& info = scene.ui.artwork_.info;
            assert(std::string_view(info.artist.data()) == "First artist" && std::string_view(info.album.data()) == "First album");
            assert(info.average && info.kbps == 189 && info.rate == 48'000);
            const unsigned channel = track ? 2 : 0;
            assert(cover[channel] > 210 && scene.font.scratchFailures() == 0);
            if (sony) {
                now += BackdropFadeMs;
                assert(scene.ui.update({}, now));
                assert(backdrop[channel] > 210 && scene.ui.backdropFade_.at(now + 1000, 1000) == 1);
            }
            assert(!scene.media.artworkPending_ && scene.media.trackJobs() == track + 1);
        }
        hostWait = nullptr;
    }
    queue = oldQueue;
    index = oldIndex;
    play = true;
    for (const char* path : paths)
        files.erase(path);
    opening = nullptr;
    std::puts("Latitude and Sony: 60 ms hold, .4rt hit at 24 ms without file/note, miss with file/note, atomic tags and cover, 0 malloc: PASS");
}

void testTrackCache(const std::filesystem::path& fixtures) {
    constexpr char track[] = "/cache-fixture.mp3";
    constexpr char path[] = "/config/sys-tune/cache/44e6016ffcf40af8.4rt";
    const auto temp = std::string(path) + ".tmp";
    std::ifstream input(fixtures / "split.jpg", std::ios::binary);
    assert(input);
    const std::string picture{std::istreambuf_iterator<char>(input), {}};
    const std::string title(250, 'T');
    auto original = embedMp3("image/jpeg", picture, title);
    for (unsigned i = 0; i < 10; ++i) {
        original.append("\xff\xfb\xb4\0", 4);
        original.append(572, '\0');
    }
    files[track] = original;
    hostWatchedFile = &files.at(track);
    hostCacheWritable = true;
    std::array<unsigned char, CoverSize * CoverSize * 4> cover{};
    ProgressiveScratch scratch;
    MediaWorker worker(scratch);
    assert(worker.initialize(cover.data(), true));
    hostWait = [](UEvent*, u64 timeout) -> Result {
        assert(timeout == UINT64_MAX);
        cacheWorker->stop_.store(true);
        return 0;
    };
    cacheWorker = &worker;
    hostCacheCreate = [](const char* name) {
        assert(std::string_view(name).ends_with(".4rt.tmp"));
        assert(cacheWorker->artworkResult_.ticket == cacheWorker->requestedArtwork_.ticket);
        ++cacheWrites;
    };
    ArtworkJob job{.ticket = 0, .region = CoverRegion::Full, .backdrop = true};
    std::strcpy(job.track.path.data(), track);
    const auto load = [&](bool hit, bool hasCover = true) {
        ++job.ticket;
        worker.stop_.store(false);
        worker.requestArtwork(job);
        hostWatchedReads = 0;
        attempts = 0;
        largestAllowed = 1488;
        worker.run();
        largestAllowed = SIZE_MAX;
        assert(attempts == 0);
        assert((hostWatchedReads == 0) == hit);
        MediaResult result{};
        assert(worker.takeArtwork(job.ticket, result));
        assert(result.hasImage == (hasCover && job.region != CoverRegion::None));
        assert(result.backdrop.visible == (hasCover && job.backdrop));
        return result;
    };
    cacheWrites = 0;
    const auto cold = load(false);
    assert(cacheWrites == 1 && files.contains(path) && !files.contains(temp));
    const auto cachedFile = files.at(path);
    assert(cachedFile.starts_with("4RT1"));
    assert(cachedFile.size() > 3 * CoverSize * CoverSize + BackdropBytes
        && cachedFile.size() <= 3 * CoverSize * CoverSize + BackdropBytes + 850);
    const auto savedCover = cover;
    std::array<unsigned char, BackdropBytes> savedBackdrop;
    std::copy_n(worker.backdropPixels(), savedBackdrop.size(), savedBackdrop.begin());
    cover.fill(0);
    worker.backdropPixels_.fill(0);
    const auto warm = load(true);
    assert(cacheWrites == 1 && savedCover == cover && savedBackdrop == worker.backdropPixels_);
    assert(warm.info.title == cold.info.title && warm.info.artist == cold.info.artist
        && warm.info.album == cold.info.album && warm.info.frames == cold.info.frames
        && warm.info.audioBytes == cold.info.audioBytes && warm.info.rate == cold.info.rate
        && warm.info.bits == cold.info.bits && warm.info.channels == cold.info.channels
        && warm.info.kbps == cold.info.kbps && warm.info.average == cold.info.average
        && warm.info.linear == cold.info.linear && warm.backdrop.brightness == cold.backdrop.brightness);
    assert(std::string_view(warm.info.title.data()) == title && warm.info.rate == 48'000 && warm.info.kbps == 192);
    job.region = CoverRegion::TopRight;
    job.backdrop = false;
    cover.fill(0);
    load(true);
    const auto tile = imageTarget(cover.data(), job.region);
    assert(tile.pixels[3] == 255 && cover[0] == 0);
    for (unsigned c = 0; c < 3; ++c)
        assert(tile.pixels[c] == (savedCover[c] + savedCover[c + 4]
            + savedCover[c + 4 * CoverSize] + savedCover[c + 4 * CoverSize + 4] + 2) / 4);
    job.region = CoverRegion::None;
    assert(load(true).info.title == cold.info.title);
    job.backdrop = true;
    load(true);
    assert(worker.backdropPixels_ == savedBackdrop);
    job.region = CoverRegion::Full;

    files[track].append("size changed");
    assert(load(false).info.title == cold.info.title && cacheWrites == 2);
    assert(files.at(path) != cachedFile);
    load(true);
    for (const auto offset : {std::size_t(0), std::size_t(75), std::size_t(100),
                              cachedFile.size() / 2, cachedFile.size() - 1}) {
        files.at(path)[offset] ^= 0x40;
        load(false);
        assert(cover == savedCover && worker.backdropPixels_ == savedBackdrop);
        load(true);
    }
    files.at(path).pop_back();
    load(false);

    files.erase(path);
    failRename = temp;
    load(false);
    assert(!files.contains(path) && !files.contains(temp) && failRename.empty());
    hostCacheWritable = false;
    load(false);
    assert(!files.contains(path) && !files.contains(temp));
    hostCacheWritable = true;
    std::array<char, 64> name{};
    for (unsigned i = 0; i < 256; ++i) {
        std::snprintf(name.data(), name.size(), "/config/sys-tune/cache/%016x.4rt", i);
        files[name.data()] = "";
    }
    load(false);
    const auto count = std::ranges::count_if(files, [](const auto& file) {
        return file.first.starts_with("/config/sys-tune/cache/") && file.first.ends_with(".4rt");
    });
    assert(count <= 256 && files.contains(path) && !files.contains(temp));
    assert(files.at(track) == original + "size changed");
    std::erase_if(files, [](const auto& file) { return file.first.starts_with("/config/sys-tune/cache/"); });
    const auto firstCancel = ++job.ticket;
    worker.stop_.store(false);
    worker.requestArtwork(job);
    hostCacheCreate = [](const char*) {
        assert(cacheWorker->artworkResult_.hasImage);
        cacheWorker->cancelArtwork();
    };
    worker.run();
    MediaResult cancelled{};
    assert(!worker.takeArtwork(firstCancel, cancelled) && !files.contains(path) && !files.contains(temp));
    hostCacheCreate = nullptr;

    // Two pixels with different alpha values must keep their original texture.
    constexpr unsigned char rgbaPixels[]{200, 30, 20, 128, 40, 100, 200, 255,
                                         50, 20, 200, 255, 10, 100, 220, 0};
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    png.width = png.height = 2;
    png.format = PNG_FORMAT_RGBA;
    png_alloc_size_t pngSize = 0;
    assert(png_image_write_to_memory(&png, nullptr, &pngSize, 0, rgbaPixels, 0, nullptr));
    std::string pngBytes(pngSize, '\0');
    assert(png_image_write_to_memory(&png, pngBytes.data(), &pngSize, 0, rgbaPixels, 0, nullptr));
    files[track] = embedMp3("image/png", std::string_view(pngBytes.data(), pngSize), title);
    ++job.ticket;
    worker.requestArtwork(job);
    FsFileSystem sd{};
    worker.processArtwork(&sd, job);
    MediaResult translucent{};
    assert(worker.takeArtwork(job.ticket, translucent) && translucent.hasImage && cover[3] == 128);
    assert(!files.contains(path) && !files.contains(temp));

    files[track] = original.substr(original.size() - 576 * 10);
    assert(load(false, false).info.rate == 48'000);
    assert(files.at(path).starts_with("4RT1") && files.at(path).size() <= 850);
    assert(load(true, false).info.rate == 48'000);
    files.erase(path);
    files.erase(track);
    hostWatchedFile = nullptr;
    hostCacheCreate = nullptr;
    hostCacheWritable = false;
    hostWait = nullptr;
    cacheWorker = nullptr;
    std::puts("MediaWorker .4rt: publish before write, zero malloc, bit-exact RGB/Sony/tags, size, corruption, SD errors, 256 cap and cancel: PASS");
    std::puts("MediaWorker .4rt: tags-only entries, cached tile and Sony lookups, translucent PNG preservation: PASS");
}

void testBaselineJpeg(const std::filesystem::path& path) {
    // libjpeg rounds 2041/8 up to 256. Exercise the exact cutoff as well
    // as decoding both targets from the same reduced scanlines.
    constexpr unsigned edge = 2041;
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::string compressed{std::istreambuf_iterator<char>(input), {}};
    const Reader file{compressed.data(), compressed.size(), [](void* src, std::uint64_t offset, void* dst, std::size_t count) {
        std::memcpy(dst, static_cast<char*>(src) + offset, count);
        return true;
    }};
    Generation generation;
    generation.set(1);
    ProgressiveScratch scratch;
    std::array<unsigned char, CoverSize * CoverSize * 4> cover{};
    std::array<unsigned char, BackdropBytes> backdrop{};
    const auto decode = [&](bool unscaled) {
        fullSizeJpeg = unscaled;
        CoverDecodeInfo info{};
        unsigned peak = 0;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 3; ++i) {
            assert(decodeCover(file, {0, file.size}, {cover.data(), CoverSize * 4, CoverSize},
                {backdrop.data(), BackdropSize * 4, BackdropSize}, generation, 1, peak, scratch, &info) == CoverStatus::Ok);
        }
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count() / 3;
        assert(info.format == CoverFormat::Jpeg && info.width == edge && info.height == edge && info.scaleDenom == 8);
        assert(jpegScanlines == (unscaled ? edge : CoverSize));
        const auto check = [](const unsigned char* pixels, unsigned size) {
            for (unsigned y = 0; y < size; ++y) {
                for (unsigned x = 0; x < size; ++x) {
                    const auto* rgba = pixels + 4 * (y * size + x);
                    assert(rgba[3] == 255);
                    if (x < size / 4)
                        assert(rgba[0] > 220 && rgba[2] < 20);
                    if (x >= size * 3 / 4)
                        assert(rgba[2] > 220 && rgba[0] < 20);
                }
            }
        };
        check(cover.data(), CoverSize);
        check(backdrop.data(), BackdropSize);
        return std::pair{us, peak};
    };
    const auto scaled = decode(false);
    const auto full = decode(true);
    fullSizeJpeg = false;
    assert(scaled.second < full.second);
    std::printf("Baseline JPEG 2041x2041 /8 to 256x256 + 32x32: %lld vs %lld us, %u vs %u B scratch: PASS\n",
        static_cast<long long>(scaled.first), static_cast<long long>(full.first), scaled.second, full.second);
}

void testPngReads() {
    constexpr unsigned edge = 512;
    std::vector<unsigned char> rgba(edge * edge * 4);
    std::uint32_t random = 1;
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        random = random * 1664525u + 1013904223u;
        rgba[i] = 224;
        rgba[i + 1] = (random >> 24) & 127;
        rgba[i + 2] = (random >> 16) & 127;
        rgba[i + 3] = 255;
    }
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    png.width = png.height = edge;
    png.format = PNG_FORMAT_RGBA;
    png_alloc_size_t size = 0;
    assert(png_image_write_to_memory(&png, nullptr, &size, 0, rgba.data(), 0, nullptr));
    std::string image(size, '\0');
    assert(png_image_write_to_memory(&png, image.data(), &size, 0, rgba.data(), 0, nullptr));
    assert(size > 64 * 1024);
    constexpr char path[] = "/LargePng.mp3";
    files[path] = embedMp3("image/png", std::string_view(image.data(), size));
    ProgressiveScratch scratch;
    MediaWorker worker(scratch);
    std::array<unsigned char, CoverSize * CoverSize * 4> cover{};
    worker.coverPixels_ = cover.data();
    worker.backdropEnabled_ = true;
    ArtworkJob job{.ticket = 1, .region = CoverRegion::Full, .backdrop = true};
    std::strcpy(job.track.path.data(), path);
    worker.latestArtwork_.set(job.ticket);
    FsFileSystem sd{};
    coverReadBytes = coverMaxRead = 0;
    const auto result = worker.readArtwork(sd, job);
    assert(result.hasImage && result.backdrop.visible && cover[0] == 224 && cover[3] == 255);
    assert(coverMaxRead == 16 * 1024 && coverReadBytes < size + 16 * 1024);
    files.erase(path);
    std::puts("Embedded PNG: 16 KiB SD reads, bounded payload and two valid targets: PASS");
}
void testBorderQuads(Scene& scene, bool sony) {
    const auto settings = scene.ui.appearance();
    const unsigned count = scene.draw();
    assert(scene.quads[0].style.h == float(sony ? Shape::Box : Shape::LatitudePanel));
    assert(scene.quads[0].rect.x + scene.quads[0].rect.w <= PanelWidth);
    const auto on = scene.quads;
    assert(on[1].style.h == float(Shape::SystemBorder) && on[1].rect.w == Panel.w && on[1].rect.h == Panel.h);
    assert(on[1].data.x == float(settings.gradient));
    scene.ui.setAppearance({sony, settings.gradient, false}, scene.ui.appearanceSystem_);
    assert(scene.draw() + 1 == count);
    assert(std::memcmp(on.data(), scene.quads.data(), sizeof(Quad)) == 0);
    assert(std::memcmp(on.data() + 2, scene.quads.data() + 1, (count - 2) * sizeof(Quad)) == 0);
    assert(std::ranges::any_of(std::span(scene.quads.data(), count - 1), [&](const Quad& quad) {
        return quad.style.h == float(Shape::SystemBorder) && quad.data.x == float(settings.gradient);
    }));
}

void testCoverCycle(const std::filesystem::path& fixtures) {
    static_assert(artworkBurst(1349, 1000, 1000) && !artworkBurst(1350, 1000, 1000));
    Scene scene;
    std::array<unsigned char, CoverSize * CoverSize * 4> pixels{};
    scene.renderer.coverPixels_ = pixels.data();
    assert(scene.media.initialize(pixels.data(), false));
    scene.client.started_ = true;
    auto& view = scene.client.published_;
    view.state = TuneState::Ready;
    view.session = 3;
    constexpr char red[] = "/album/interleaved-red.flac", blue[] = "/album/point-blue.flac";
    for (const char* path : {red, blue}) {
        std::ifstream input(fixtures / basename(path), std::ios::binary);
        assert(input);
        files[path] = {std::istreambuf_iterator<char>(input), {}};
    }
    files[PlaylistFile] = std::string("#EXTM3U\n#PLAYLIST:Tiles\nsdmc:") + blue + "\n";

    constexpr u64 timeoutSeconds = 1;
    const auto settle = [&] {
        now += armGetSystemTickFreq() * timeoutSeconds;
        scene.step();
    };
    const auto playTrack = [&](const char* path) {
        std::strcpy(view.track.path.data(), path);
        ++view.track.generation;
        scene.step();
        assert(scene.ui.artTicket_ && scene.media.artworkPending_);
        return scene.media.requestedArtwork_;
    };
    FsFileSystem sd{};
    const auto deliver = [&](const ArtworkJob& job) {
        scene.media.artworkPending_ = false;
        attempts = 0;
        largestAllowed = 1488;
        scene.media.artworkResult_ = scene.media.readArtwork(sd, job);
        largestAllowed = SIZE_MAX;
        if (attempts || !scene.media.artworkResult_.hasImage)
            std::fprintf(stderr, "ticket=%llu region=%u list=%llu malloc calls=%zu result=%u\n",
                static_cast<unsigned long long>(job.ticket), unsigned(job.region),
                static_cast<unsigned long long>(job.listId), attempts, unsigned(scene.media.artworkResult_.coverStatus));
        assert(attempts == 0 && scene.media.artworkResult_.hasImage);
        scene.step();
    };

    const auto initial = playTrack(red);
    deliver(initial);
    assert(scene.ui.atlas_.ready(CoverRegion::Full) && pixels[0] > 220);
    const auto expectCoverFade = [&](float opacity, bool overNote = false) {
        const auto frame = std::span(scene.quads).first(scene.draw());
        const auto cover = std::ranges::find_if(frame, [](const Quad& q) { return q.style.h == float(Shape::Cover); });
        assert(cover != frame.end() && cover->style.y == opacity);
        const auto note = std::ranges::find_if(frame, [](const Quad& q) {
            return q.style.h == float(Shape::Glyph) && (q.low & 0x00ffffff) == (rgba(0xbec9db) & 0x00ffffff);
        });
        assert((note != frame.end()) == (overNote && opacity < 1.f));
        if (note != frame.end())
            assert((note->low >> 24) == unsigned(210 * (1 - opacity) + .5f) && note < cover);
    };
    expectCoverFade(0.f);
    for (float opacity : {.15625f, .5f, .84375f, 1.f}) {
        now += 30;
        assert(scene.ui.update({}, now));
        expectCoverFade(opacity);
    }
    scene.step({.nextTab = true});
    assert(scene.ui.tab_ == Tab::Playlist && !scene.ui.atlas_.ready(CoverRegion::Full));
    scene.client.playlistResult_ = {.action = PlaylistAction::Grid, .first = 2,
        .count = 1, .total = 3, .focus = 2, .ok = true};
    scene.client.playlistResult_.lists[0].id = ListId;
    scene.client.playlistReady_ = true;
    scene.step();
    const auto tile = scene.media.requestedArtwork_;
    assert(tile.region == CoverRegion::TopLeft && tile.listId == ListId);
    deliver(tile);
    assert(scene.ui.atlas_.ready(CoverRegion::TopLeft) && pixels[2] > 210);
    scene.step({.prevTab = true});
    const auto restored = scene.media.requestedArtwork_;
    assert(scene.ui.tab_ == Tab::Player && !scene.ui.atlas_.ready(CoverRegion::Full));
    assert(restored.ticket > tile.ticket && restored.region == CoverRegion::Full && restored.track.path == initial.track.path);
    deliver(restored);
    assert(scene.ui.atlas_.ready(CoverRegion::Full) && pixels[0] > 220);
    expectCoverFade(0.f, true);

    now += 399;
    const auto manual = playTrack(blue);
    assert(manual.waitSince == now);
    deliver(manual);
    expectCoverFade(0.f);
    now += 499;
    const auto paused = playTrack(red);
    assert(paused.waitSince == now);
    deliver(paused);
    // Consecutive snapshots with no transport presses still start immediately.
    const auto automatic = playTrack(blue);
    assert(automatic.waitSince == now);
    deliver(automatic);

    view.queueSize = 2;
    scene.ui.transport_ = 3;
    const auto nextPress = [&] {
        scene.step({.select = true});
        assert(scene.ui.pendingTransportPress_ == now);
        view.transportDone = now;
    };
    now += ArtworkBurstWindowMs;
    nextPress();
    const auto firstPress = now;
    deliver(playTrack(red));
    now = firstPress + ArtworkBurstWindowMs - 1;
    nextPress();
    const auto stale = playTrack(blue);
    assert(stale.waitSince == now);
    now += ArtworkBurstWindowMs - 3;
    nextPress();
    std::strcpy(view.track.path.data(), red);
    ++view.track.generation;
    scene.step();
    assert(!scene.ui.artTicket_ && !scene.media.artworkPending_);
    now += ArtworkDelayMs - 2;
    scene.step();
    assert(!scene.ui.artTicket_ && !scene.media.artworkPending_);
    scene.step();
    const auto current = scene.media.requestedArtwork_;
    assert(now - current.waitSince == ArtworkDelayMs);
    assert(current.ticket > stale.ticket && scene.media.readArtwork(sd, stale).coverStatus == CoverStatus::Cancel);
    scene.media.artworkResult_ = {.ticket = stale.ticket, .hasImage = true};
    scene.step();
    assert(scene.ui.artTicket_ == current.ticket && !scene.ui.atlas_.ready(CoverRegion::Full));
    scene.media.artworkPending_ = false;
    scene.media.artworkResult_ = {.ticket = current.ticket, .coverStatus = CoverStatus::Oom};
    scene.step();
    assert(!scene.ui.artTicket_ && !scene.ui.atlas_.finished(CoverRegion::Full));
    settle();
    const auto retry = scene.media.requestedArtwork_;
    assert(retry.ticket > current.ticket && retry.track.path == current.track.path);
    deliver(retry);
    assert(scene.ui.atlas_.ready(CoverRegion::Full) && pixels[0] > 220);
    expectCoverFade(0.f, true);
    std::puts("Cover: 120 ms smoothstep over the note, clean restart after a track change and atlas restore: PASS");
    std::puts("1448x1448 FLAC: immediate single change, 175 ms press burst debounce, tile restore, cancel, retry: PASS");
}

void testBorderUi() {
    Scene scene;
    AppearanceSystem system{};
    for (bool sony : {false, true}) {
        for (bool gradient : {false, true}) {
            scene.ui.setAppearance({sony, gradient, true}, system);
            testBorderQuads(scene, sony);
        }
        scene.ui.setAppearance({sony, true, true}, system);
        scene.ui.tab_ = Tab::Settings;
        scene.ui.settingsPage_ = SettingsPage::Root;
        scene.ui.setting_ = Setting::CategoryAppearance;
        scene.step({.select = true});
        assert(scene.ui.setting_ == Setting::Theme);
        for (const auto expected : {Setting::Gradient, Setting::WindowBorder}) {
            scene.step({.down = true});
            assert(scene.ui.setting_ == expected);
        }
        scene.step({.select = true});
        assert(!scene.ui.appearance().windowBorder && scene.quads[1].rect.w < Panel.w);
        const auto row = scene.ui.hits_.at(150, SettingsRowsY + 2 * SettingsRowStep + 20);
        assert(row.kind == HitKind::Setting && row.index == unsigned(Setting::WindowBorder));
        assert(row.y >= ListTop && row.y + row.h < FooterRuleY);
        scene.step({}, {true, 1, 0, row.x + 60, row.y + 20});
        scene.step();
        assert(scene.ui.appearance().windowBorder && scene.quads[1].rect.w == Panel.w);
        scene.step({.up = true});
        assert(scene.ui.setting_ == Setting::Gradient);
        scene.step({.back = true});
        assert(scene.ui.setting_ == Setting::CategoryAppearance);
        scene.ui.tab_ = Tab::Player;
    }
    assert(scene.font.measure("Рамка окна", 19) <= 174);
    assert(scene.font.measure("Вкл", 19) <= 185 && scene.font.measure("Выкл", 19) <= 185);
    std::puts("Window border: gamepad, touch, submenu back, both themes, static/gradient focus and label widths PASS");
}

} // namespace

extern "C" void* __real_malloc(size_t);
extern "C" void* __wrap_malloc(size_t bytes) {
    if (hostFsStorageDepth)
        return __real_malloc(bytes);
    ++attempts;
    return bytes <= largestAllowed ? __real_malloc(bytes) : nullptr;
}

#ifdef STAGE1_I18N_FIXTURE_ONLY
int appearanceHotfixMain(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    assert(argc == 5);
    std::ifstream font(argv[1], std::ios::binary);
    fontBytes.assign(std::istreambuf_iterator<char>(font), {});
    assert(!fontBytes.empty());
    std::ifstream symbols(argv[3], std::ios::binary);
    symbolBytes.assign(std::istreambuf_iterator<char>(symbols), {});
    assert(!symbolBytes.empty());
    testGlyphs();
    testBaselinesAndIcons();
    testBorderIni();
    testBorderUi();
    testOptionalConfigRetry();
    testHotkeySettings();
    testFontFailureAndSaturation();
    testCoverFrameStep();
    testFileCards();
    testFileSorting();
    testElementQuads();
    testTrackFrames(argv[2]);
    testTrackCache(argv[2]);
    testBaselineJpeg(argv[4]);
    testPngReads();
    testCoverPlaceholder();
    testCoverCycle(argv[2]);
}
