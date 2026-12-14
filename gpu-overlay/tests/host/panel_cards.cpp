#define STAGE4B_UI_FIXTURE_ONLY
#include "ui-integration.cpp"

namespace {

bool sameRect(Rect a, Rect b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

void drawCards(Scene& scene) {
    scene.quads.fill({});
    Canvas canvas(scene.quads.data(), scene.quads.size());
    scene.font.beginFrame();
    scene.ui.draw(canvas, scene.font);
    assert(!canvas.overflowed() && canvas.size() < MaxQuads);
    scene.peak = std::max(scene.peak, canvas.size());
}

const Quad& expectShape(const Scene& scene, Rect rect, Shape shape, float stroke = 0) {
    const auto quad = std::find_if(scene.quads.begin(), scene.quads.end(), [&](const Quad& q) {
        return sameRect(q.rect, rect) && q.style.h == float(shape) && q.style.y == stroke;
    });
    assert(quad != scene.quads.end());
    return *quad;
}

void expectText(Scene& scene, std::string_view text, int x, int y, int width, int size, Color ink) {
    assert(scene.font.measure(text, size) <= width);
    std::array<Quad, 64> expected{};
    Canvas canvas(expected.data(), expected.size());
    scene.font.text(canvas, text, x, y, width, size, ink);
    assert(canvas.size() && !canvas.overflowed());
    assert(std::search(scene.quads.begin(), scene.quads.end(), expected.begin(), expected.begin() + canvas.size(),
        [](const Quad& a, const Quad& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }) != scene.quads.end());
}

void expectContainer(const Scene& scene, Rect rect) {
    const auto& base = expectShape(scene, rect, Shape::Box);
    const auto& edge = expectShape(scene, rect, Shape::Ring, 1);
    assert(base.low == rgba(0x151d2b, 220) && base.low == base.high && base.style.x == 18);
    assert(edge.low == rgba(0xffffff, 36) && edge.low == edge.high && edge.data.w == 1);
}

void testCards(bool sony, bool gradient) {
    Scene scene;
    scene.ui.setAppearance({.sony = sony, .uiGradient = gradient}, {});
    scene.ui.tab_ = Tab::Settings;
    scene.ui.settingsPage_ = SettingsPage::Root;
    scene.ui.setting_ = Setting::CategoryDsee;
    drawCards(scene);
    constexpr auto ink = rgba(0xf4f6fa);
    for (unsigned i = 0; i < SettingCategories.size(); ++i) {
        const auto y = SettingsRowsY + int(i) * SettingsRowStep;
        const Rect card{24, float(y), 400, 57};
        const auto& fill = expectShape(scene, card, Shape::Box);
        assert((fill.low != fill.high) == gradient && (fill.low >> 24) <= 125);
        const auto& hairline = expectShape(scene, card, Shape::Ring, 1);
        assert(hairline.low == hairline.high && (hairline.low >> 24) == 36);
        expectText(scene, text(scene.ui.language_, SettingCategories[i]), 73, y + 36,
            SettingsCategoryWidth, SettingsCategorySize, ink);
        scene.find(HitKind::Setting, unsigned(Setting::CategoryDsee) + i);
    }
    if (gradient) {
        const auto& focus = expectShape(scene, {24, SettingsRowsY, 400, 57}, Shape::SystemBorder, FocusStroke);
        assert(focus.data.x == 1.f);
    } else {
        const auto& focus = expectShape(scene, {24, SettingsRowsY, 400, 57}, Shape::Ring, 2);
        assert(focus.low == focus.high && focus.low == rgba(0x2de2ff));
    }
    scene.step({true}, {.down = true});
    assert(scene.ui.setting_ == Setting::CategoryPlayback);
    scene.tap(HitKind::Setting, unsigned(Setting::CategoryAppearance));
    assert(scene.ui.settingsPage_ == SettingsPage::Appearance);

    scene.ui.tab_ = Tab::Playlist;
    scene.ui.catalogLoaded_ = true;
    scene.ui.gridIndex_ = scene.ui.list_.first = 2;
    scene.ui.list_.count = 1;
    scene.ui.list_.lists[0].id = ListId;
    std::strcpy(scene.ui.list_.lists[0].name.data(), "Любимые треки");
    scene.step({true}, {.remove = true});
    assert(scene.ui.dialog_ == Dialog::PlaylistMenu && scene.ui.menuIndex_ == 0);
    drawCards(scene);
    expectContainer(scene, {26, 185, 396, 334});
    constexpr std::string_view labels[] = {"Установить обложку", "Сбросить на авто", "Переименовать", "Удалить"};
    for (unsigned i = 0; i < std::size(labels); ++i) {
        const int y = 252 + 56 * i;
        const Rect button{44, float(y), 360, 48};
        const auto& fill = expectShape(scene, button, Shape::Box);
        assert((fill.low != fill.high) == gradient && (fill.low >> 24) <= 125);
        assert(expectShape(scene, button, Shape::Ring, 1).low == rgba(0xffffff, 36));
        expectText(scene, labels[i], 58, y + 31, 332, 20, ink);
        scene.find(HitKind::Menu, i);
    }
    for (unsigned focus = 1; focus <= 3; ++focus) {
        scene.step({true}, {.down = true});
        assert(scene.ui.menuIndex_ == focus);
    }
    drawCards(scene);
    const Rect remove{44, 420, 360, 48};
    assert(expectShape(scene, remove, Shape::Ring, 2).low == rgba(0xf08089, 205));
    const auto& fill = expectShape(scene, remove, Shape::Box);
    assert((fill.low != fill.high) == gradient);
    expectText(scene, labels[3], 58, 451, 332, 20, rgba(0xffa4aa));
    scene.tap(HitKind::Menu, 3);
    assert(scene.ui.dialog_ == Dialog::DeleteList);
    drawCards(scene);
    expectContainer(scene, {26, 251, 396, 196});
    scene.find(HitKind::Confirm, 0);
    scene.find(HitKind::Confirm, 1);
    scene.step({true}, {.right = true});
    assert(scene.ui.confirm_);
    drawCards(scene);
    assert(expectShape(scene, {234, 375, 168, 50}, Shape::Ring, 2).low == rgba(0xf08089, 205));
    scene.tap(HitKind::Confirm, 0);
    assert(scene.ui.dialog_ == Dialog::None);

    scene.step({true}, {.remove = true});
    scene.tap(HitKind::Menu, 2);
    assert(scene.ui.dialog_ == Dialog::Keyboard);
    drawCards(scene);
    expectContainer(scene, {26, 134, 396, 418});
    scene.find(HitKind::Key, 0);
    scene.ui.dialog_ = Dialog::Destination;
    drawCards(scene);
    expectContainer(scene, {26, 120, 396, 487});
    scene.find(HitKind::Destination, 0);
    std::printf("Panel cards Sony=%d gradient=%d: labels, focus, touch, modal styles; peak=%u/768 overflow=0: PASS\n",
        sony, gradient, scene.peak);
}

} // namespace

int main(int argc, char** argv) {
    assert(argc == 2);
    std::ifstream input(argv[1], std::ios::binary);
    fontBytes.assign(std::istreambuf_iterator<char>(input), {});
    assert(!fontBytes.empty());
    for (bool sony : {false, true})
        for (bool gradient : {false, true})
            testCards(sony, gradient);
}
