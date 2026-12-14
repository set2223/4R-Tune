#include "../source/mode_transaction.hpp"
#include <cassert>

using namespace stage1;
enum class Mode { Off, On };
enum class Repeat { Off, All, One };

int main() {
    static_assert(!shuffleNeedsConfirmation(true, 300));
    static_assert(shuffleNeedsConfirmation(false, 2));
    static_assert(!shuffleNeedsConfirmation(false, 1));
    Mode published = Mode::Off, server = Mode::On;
    int reads = 0, writes = 0;
    auto read = [&](Mode& value) { ++reads; value = server; return true; };
    auto set = [&](Mode value) { ++writes; server = value; return true; };
    // A stale published snapshot must not decide the toggle.
    assert(cycleMode(published, 2, read, set) == ModeResult::Confirmed);
    assert(server == Mode::Off && published == Mode::Off && reads == 2 && writes == 1);
    assert(cycleMode(published, 2, read, set) == ModeResult::Confirmed);
    assert(server == Mode::On && published == Mode::On);

    auto ignoredSet = [](Mode) { return true; };
    assert(cycleMode(published, 2, read, ignoredSet) == ModeResult::Mismatch);
    assert(published == Mode::On);
    auto failedRead = [](Mode&) { return false; };
    writes = 0;
    assert(cycleMode(published, 2, failedRead, set) == ModeResult::ReadFailed);
    assert(writes == 0 && published == Mode::On);
    auto failedSet = [](Mode) { return false; };
    assert(cycleMode(published, 2, read, failedSet) == ModeResult::SetFailed);
    assert(published == Mode::On);
    auto invalidRead = [](Mode& value) { value = static_cast<Mode>(2); return true; };
    assert(cycleMode(published, 2, invalidRead, set) == ModeResult::Invalid);
    assert(published == Mode::On);
    int n = 0;
    auto secondReadFails = [&](Mode& value) { if (++n == 2) return false; value = server; return true; };
    assert(cycleMode(published, 2, secondReadFails, set) == ModeResult::ReadFailed);
    assert(published == Mode::On);

    Repeat repeat = Repeat::Off, serverRepeat = Repeat::One;
    assert(cycleMode(repeat, 3,
        [&](Repeat& value) { value = serverRepeat; return true; },
        [&](Repeat value) { serverRepeat = value; return true; }) == ModeResult::Confirmed);
    assert(repeat == Repeat::Off && serverRepeat == Repeat::Off);
}
