#include "controls.hpp"

using namespace stage1;

constexpr bool initialFocusAndToggle() {
    Controls controls;
    return controls.focus() == Focus::Playback &&
        controls.update(Input{.select = true}, true, false, 0.5f).type == Action::Play &&
        controls.update(Input{.toggle = true}, true, true, 0.5f).type == Action::Pause;
}

constexpr bool volumeUsesFocusAndBounds() {
    Controls controls;
    if (controls.update(Input{.right = true}, true, true, 0.5f).type != Action::None)
        return false;
    controls.update(Input{.down = true}, true, true, 0.5f);
    if (controls.focus() != Focus::Volume ||
        controls.update(Input{.right = true}, true, true, 0.98f).volume != 1.0f ||
        controls.update(Input{.left = true}, true, true, 0.02f).volume != 0.0f)
        return false;
    controls.update(Input{.select = true}, true, true, 0.5f);
    return controls.adjusting() &&
        controls.update(Input{.toggle = true}, true, true, 0.5f).type == Action::Pause;
}

constexpr bool exitAndUnavailableAreSafe() {
    Controls controls;
    controls.update(Input{.down = true}, false, false, 0.0f);
    return controls.update(Input{.right = true, .toggle = true}, false, false, 0.0f).type == Action::None &&
        controls.update(Input{.back = true, .select = true}, true, false, 0.5f).type == Action::Exit;
}

static_assert(initialFocusAndToggle());
static_assert(volumeUsesFocusAndBounds());
static_assert(exitAndUnavailableAreSafe());

