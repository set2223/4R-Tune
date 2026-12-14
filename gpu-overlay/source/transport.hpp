#pragma once

#include <cstdint>

namespace stage1 {

inline constexpr unsigned TransportWindowMs = 165;
inline constexpr unsigned ArtworkDelayMs = 175;
inline constexpr unsigned ArtworkBurstWindowMs = 350;

constexpr bool artworkBurst(std::uint64_t now, std::uint64_t previous, std::uint64_t frequency) {
    return previous && now - previous < frequency * ArtworkBurstWindowMs / 1000;
}

enum class RelativeStep { None, Prev, Next };

struct TransportPress {
    RelativeStep step;
    std::uint64_t session, tick;
};

struct TransportWindow {
    std::uint64_t session, until;

    constexpr TransportWindow(TransportPress first, std::uint64_t ticksPerSecond)
        : session(first.session), until(first.tick + ticksPerSecond * TransportWindowMs / 1000) {}

    constexpr bool includes(TransportPress press) const {
        return press.step != RelativeStep::None && press.session == session && press.tick <= until;
    }
};

constexpr bool artworkStable(std::uint64_t now, std::uint64_t changedAt, std::uint64_t frequency) {
    return now - changedAt >= frequency * ArtworkDelayMs / 1000;
}

} // namespace stage1
