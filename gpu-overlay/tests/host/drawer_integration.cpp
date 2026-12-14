#define STAGE4B_UI_FIXTURE_ONLY
#include "ui-integration.cpp"

int main(int argc, char** argv) {
    assert(argc == 2);
    std::ifstream input(argv[1], std::ios::binary);
    fontBytes.assign(std::istreambuf_iterator<char>(input), {});
    assert(!fontBytes.empty());

    Scene scene;
    queue = {"/one.mp3", "/two.mp3", "/three.mp3"};
    repeat = TuneRepeatMode_All;
    shuffle = TuneShuffleMode_Off;
    makeTrack(scene.client, 1);
    scene.client.state_.dsee = {{.version = 1, .supported_modes = 3, .requested_enabled = 1,
        .requested_mode = 1, .effective_state = 1, .effective_mode = 1}, 1, DseeAvailability::Supported};
    scene.client.centered_ = scene.client.visible_ = true;
    scene.client.refreshQueue(true, false, now);
    scene.client.publish();
    scene.step();
    scene.step({true}, {.down = true});
    assert(scene.ui.drawer_.open() && scene.ui.drawerFocus_ == 0);

    for (int y = DrawerTop; y < DrawerTop + 34; ++y) {
        for (int x = 12; x < 436; ++x) {
            const auto zone = scene.ui.hits_.at(x, y).kind;
            assert(zone == HitKind::Scroll || zone == HitKind::CloseDrawer);
        }
    }
    scene.tap(304, DrawerTop + 16);
    scene.tap(374, DrawerTop + 16);
    assert(scene.client.queued_ == 0 && scene.ui.drawerFocus_ == 0);

    scene.step({true}, {.toggle = true});
    assert(scene.ui.drawerFocus_ == 1);
    scene.step({true}, {.right = true});
    assert(scene.ui.drawerFocus_ == 1);
    scene.step({true}, {.down = true});
    assert(scene.ui.drawerFocus_ == DrawerControls);
    scene.step({true}, {.up = true});
    assert(scene.ui.drawerFocus_ == 1);
    scene.step({true}, {.left = true});
    assert(scene.ui.drawerFocus_ == 0);
    scene.step({true}, {.right = true});
    assert(scene.pop().action == TuneAction::MusicVolume);
    scene.tap(HitKind::DrawerDsee);
    assert(scene.ui.drawerFocus_ == 1);
    assert(scene.pop().action == TuneAction::DseeToggle);
    scene.tap(HitKind::Neighbor, 0);
    assert(scene.pop().action == TuneAction::SelectNeighbor);
    std::puts("Drawer focus, old header zones and touch actions: PASS");
}
