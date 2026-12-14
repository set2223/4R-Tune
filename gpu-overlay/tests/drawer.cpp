#include "../source/drawer.hpp"

#include <cassert>

using namespace stage1;

int main() {
    static_assert(DrawerControls == 2);
    assert(neighbors(0, 0, true).count == 0);
    for (unsigned count : {1u, 2u, 6u, 16u}) {
        for (unsigned at = 0; at < count; ++at) {
            for (bool wrap : {false, true}) {
                const auto window = neighbors(count, at, wrap);
                assert(window.count <= DrawerRows && window.count <= count);
                assert(window.indices[window.current] == at);
                for (unsigned i = 0; i < window.count; ++i) {
                    assert(window.indices[i] < count);
                    for (unsigned j = 0; j < i; ++j)
                        assert(window.indices[j] != window.indices[i]);
                }
            }
        }
    }
    assert(neighbors(9, 0, true).indices == (std::array{7u, 8u, 0u, 1u, 2u, 3u}));
    assert(neighbors(9, 4, false).indices == (std::array{2u, 3u, 4u, 5u, 6u, 7u}));
    assert(neighbors(9, 8, false).count == 3);
    assert(neighbors(9, 9, true).current == NoQueuePosition);
    assert(neighbors(2, 0, true).current == 0);

    QueueOrder order, same, changed;
    for (auto path : {"/same.mp3", "/other.mp3", "/same.mp3"}) {
        order.add(path, "/same.mp3");
        same.add(path, "/other.mp3");
    }
    for (auto path : {"/other.mp3", "/same.mp3", "/same.mp3"})
        changed.add(path, "/same.mp3");
    assert(order.current() == NoQueuePosition && same.current() == 1);
    assert(order.signature == same.signature && order.signature != changed.signature);
    Drawer drawer;
    drawer.set(true, 10, 160);
    assert(drawer.visible(10, 160) && !drawer.interactive(90, 160));
    assert(drawer.interactive(170, 160));
    drawer.set(false, 170, 160);
    assert(drawer.visible(250, 160) && !drawer.interactive(250, 160));
    assert(!drawer.visible(330, 160));
    drawer.set(true, 330, 0);
    assert(drawer.interactive(330, 0));
}
