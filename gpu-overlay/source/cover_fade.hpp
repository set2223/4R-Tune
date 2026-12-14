#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

namespace stage1 {

constexpr float smoothFade(float t) { return t * t * (3 - 2 * t); }

template<unsigned DurationMs>
class FrameFade {
public:
    float update(bool ready, std::uint64_t now, std::uint64_t ticksPerSecond) {
        const auto duration = ticksPerSecond * DurationMs / 1000;
        const auto maxStep = ticksPerSecond * 32 / 1000;
        if (ready) {
            if (previousFrame_)
                elapsed_ = std::min(duration, elapsed_ + std::min(now - *previousFrame_, maxStep));
            previousFrame_ = now;
        } else {
            // Pause when no image can be sampled. Only a new session restarts the fade.
            previousFrame_.reset();
        }
        return smoothFade(static_cast<float>(elapsed_) / duration);
    }

private:
    std::optional<std::uint64_t> previousFrame_;
    std::uint64_t elapsed_ = 0;
};

using CoverFade = FrameFade<120>;

} // namespace stage1
