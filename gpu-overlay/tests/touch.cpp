#include "../source/touch.hpp"

#include <cassert>

using namespace stage1;

int main() {
    assert(inPanel(447, 719) && !inPanel(448, 719) && !inPanel(447, 720));
    assert(!inPanel(-1, 0) && inPanel(0, 0));
    TouchGesture gesture;
    const auto finger = [&](int x, int y, unsigned id = 1) {
        return gesture.update({true, 1, id, x, y});
    };
    assert(finger(50, 65) == TouchEvent::None); // Already down when the overlay opens.
    assert(gesture.update({true}) == TouchEvent::None);
    assert(finger(448, 200) == TouchEvent::None);
    assert(finger(447, 200) == TouchEvent::None);
    assert(gesture.update({true}) == TouchEvent::None);
    assert(finger(447, 719) == TouchEvent::Down);
    assert(finger(448, 719) == TouchEvent::Cancel);
    assert(finger(447, 719) == TouchEvent::None);
    assert(gesture.update({true}) == TouchEvent::None);
    assert(finger(85, 200) == TouchEvent::Down);
    assert(finger(85, 200) == TouchEvent::None);
    assert(finger(85, 187) == TouchEvent::Move);
    assert(gesture.dy() == -13 && !gesture.moved());
    assert(finger(85, 185) == TouchEvent::Move && gesture.vertical());
    assert(gesture.update({true}) == TouchEvent::Release);
    assert(gesture.update({true}) == TouchEvent::None);
    assert(finger(40, 481) == TouchEvent::Down);
    assert(finger(405, 482) == TouchEvent::Move && !gesture.vertical() && gesture.moved());
    assert(gesture.update({true, 2}) == TouchEvent::Cancel);
    assert(finger(405, 482) == TouchEvent::None);
    assert(gesture.update({true}) == TouchEvent::None);
    assert(finger(40, 481) == TouchEvent::Down);
    assert(gesture.update({}) == TouchEvent::Cancel); // Missing samples/docked.
    assert(finger(40, 481, 2) == TouchEvent::None);
    assert(gesture.update({true}) == TouchEvent::None);
    assert(finger(200, 635) == TouchEvent::Down);
    gesture.block(); // Gamepad or layer change.
    assert(finger(200, 635) == TouchEvent::None);
    assert(gesture.update({true}) == TouchEvent::None);
    assert(finger(200, 635) == TouchEvent::Down);
    assert(gesture.update({true, 1, 1, 211, 635, true}) == TouchEvent::Release);
    assert(gesture.update({true}) == TouchEvent::None);
    assert(sliderValue(0, 39, 370, 65535) == 0);
    assert(sliderValue(409, 39, 370, 65535) == 65535);
    assert(sliderValue(119, 39, 160, 100) == 50);
}
