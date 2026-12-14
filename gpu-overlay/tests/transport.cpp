#include <array>
#include <cassert>
#include "../source/transport.hpp"

using namespace stage1;

int main() {
    constexpr TransportPress first{RelativeStep::Next, 42, 1000};
    constexpr TransportWindow window(first, 1000);
    static_assert(window.until == 1165);
    static_assert(window.includes({RelativeStep::Next, 42, 1165}));
    static_assert(!window.includes({RelativeStep::Next, 42, 1166}));
    static_assert(!window.includes({RelativeStep::Prev, 43, 1025}));
    static_assert(!window.includes({RelativeStep::None, 42, 1050}));
    const std::array mixed{first, TransportPress{RelativeStep::Next, 42, 1055},
        TransportPress{RelativeStep::Prev, 42, 1115}, TransportPress{RelativeStep::None, 42, 1120}};
    unsigned count = 0;
    for (const auto press : mixed) {
        if (!window.includes(press))
            break;
        ++count;
    }
    assert(count == 3);
    for (unsigned i = 0; i < 3; ++i)
        assert(window.includes({RelativeStep::Next, 42, 1000 + i * 60}));
    static_assert(!artworkStable(1174, 1000, 1000) && artworkStable(1175, 1000, 1000));
    static_assert(!artworkStable(1180, 1050, 1000));
}
