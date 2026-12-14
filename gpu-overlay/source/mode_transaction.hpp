#pragma once

namespace stage1 {

enum class ModeResult { Confirmed, ReadFailed, Invalid, SetFailed, Mismatch };

constexpr bool shuffleNeedsConfirmation(bool seamless, unsigned queueSize) {
    return !seamless && queueSize > 1;
}

// Read before computing the next mode, and never publish the requested value
// as a fact until the server has returned it.
template <typename Mode, typename Read, typename Set>
ModeResult cycleMode(Mode& confirmed, unsigned count, Read read, Set set) {
    Mode current{};
    if (!read(current)) return ModeResult::ReadFailed;
    if (static_cast<unsigned>(current) >= count) return ModeResult::Invalid;
    confirmed = current;
    const auto requested = static_cast<Mode>((static_cast<unsigned>(current) + 1) % count);
    if (!set(requested)) return ModeResult::SetFailed;
    Mode actual{};
    if (!read(actual)) return ModeResult::ReadFailed;
    if (static_cast<unsigned>(actual) >= count) return ModeResult::Invalid;
    confirmed = actual;
    return actual == requested ? ModeResult::Confirmed : ModeResult::Mismatch;
}

} // namespace stage1
