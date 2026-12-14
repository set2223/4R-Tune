#include "../source/playback.hpp"
#include "../source/controls.hpp"

#include <cassert>

using namespace stage1;

static_assert(seconds(44100 * 65, 44100) == 65);
static_assert(seconds(48000 * 65, 48000) == 65);
static_assert(seconds(44100, 0) == 0);
static_assert(seekFrame(4, 44100, 1000000, -5) == 0);
static_assert(seekFrame(44100, 44100, 1000000, 5) == 264600);
static_assert(seekFrame(0xfffffff0, 192000, 0xffffffff, 20) == 0xfffffffe);
static_assert(seekFrame(0, 192000, 0, 20) == 0);

static_assert(moveInList(0, 0, 1) == 0);
static_assert(moveInList(0, 3, -1) == 0);
static_assert(moveInList(4, 3, 1) == 2);
static_assert(moveInList(1, 3, 1) == 2);
static_assert(firstVisible(9, 0, 8, 25) == 2);
static_assert(firstVisible(1, 10, 8, 2) == 0);
static_assert(wrapTab(0, -1) == 3);
static_assert(wrapTab(3, 1) == 0);
static_assert(isActiveTrack("/x.flac", "/x.flac"));
static_assert(!isActiveTrack("", ""));
static_assert(!isActiveTrack("/mixed.flac", "/other.flac"));

constexpr bool repeatBoundaries() {
    RepeatAxis axis;
    return axis.update(1, 0, 1000).direction == 1
        && axis.update(1, 349, 1000).direction == 0
        && axis.update(1, 350, 1000).heldMs == 350
        && axis.update(1, 449, 1000).direction == 0
        && axis.update(1, 450, 1000).direction == 1
        && axis.update(0, 451, 1000).direction == 0
        && axis.update(-1, 452, 1000).direction == -1;
}
static_assert(repeatBoundaries());

int main() {
    Generation latest;
    latest.set(4);
    assert(latest.current(4));
    latest.set(5);
    assert(!latest.current(4) && latest.current(5));
    latest.set(0);
    assert(!latest.current(5) && !latest.current(0));
}
