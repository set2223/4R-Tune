#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string_view>

namespace stage1 {

inline constexpr unsigned QueueLimit = 300;
inline constexpr unsigned TrackPathBytes = 256;
inline constexpr unsigned QueueRows = 10;

constexpr std::uint32_t seconds(std::uint32_t frames, std::uint32_t sampleRate) {
    return sampleRate ? frames / sampleRate : 0;
}

constexpr std::uint32_t seekFrame(std::uint32_t current, std::uint32_t sampleRate,
    std::uint32_t total, int deltaSeconds) {
    if (!sampleRate || !total)
        return current;
    const auto target = static_cast<std::int64_t>(current) + std::int64_t(deltaSeconds) * sampleRate;
    return static_cast<std::uint32_t>(std::clamp<std::int64_t>(target, 0, total - 1));
}

struct SeekPreview {
    std::uint64_t generation{}, until{};
    std::uint32_t target{};

    constexpr bool pending(std::uint64_t now, std::uint64_t current) const {
        return generation == current && now < until;
    }
    constexpr bool hold(std::uint64_t now, std::uint64_t current, std::uint32_t frame,
                        std::uint32_t rate) const {
        const auto distance = frame > target ? frame - target : target - frame;
        return pending(now, current) && distance > rate / 2;
    }
};

constexpr unsigned moveInList(unsigned index, unsigned count, int delta) {
    if (count == 0)
        return 0;
    return static_cast<unsigned>(std::clamp<std::int64_t>(std::int64_t(index) + delta, 0, count - 1));
}

constexpr unsigned firstVisible(unsigned index, unsigned first, unsigned visible, unsigned count) {
    first = std::min(first, count > visible ? count - visible : 0u);
    if (index < first)
        return index;
    if (visible && index - first >= visible)
        return index - visible + 1;
    return first;
}

constexpr unsigned wrapTab(unsigned index, int direction) {
    return (index + (direction < 0 ? 3 : 1)) % 4;
}

constexpr bool isActiveTrack(std::string_view playing, std::string_view item) {
    return !playing.empty() && playing == item;
}

constexpr std::string_view basename(std::string_view path) {
    const auto slash = path.find_last_of('/');
    return slash == path.npos ? path : path.substr(slash + 1);
}

class Generation {
public:
    void set(std::uint64_t value) { latest_.store(value, std::memory_order_release); }
    bool current(std::uint64_t value) const {
        return value != 0 && latest_.load(std::memory_order_acquire) == value;
    }

private:
    std::atomic<std::uint64_t> latest_{0};
};

} // namespace stage1
