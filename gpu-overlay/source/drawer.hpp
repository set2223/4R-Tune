#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace stage1 {

inline constexpr unsigned DrawerRows = 6;
inline constexpr unsigned DrawerControls = 2;
inline constexpr unsigned NoQueuePosition = ~0u;

struct QueueWindow {
    std::array<unsigned, DrawerRows> indices{};
    unsigned count = 0, current = NoQueuePosition;
};

constexpr QueueWindow neighbors(unsigned size, unsigned position, bool wrap) {
    QueueWindow out;
    if (position >= size) {
        for (unsigned i = 0; i < std::min(size, DrawerRows); ++i)
            out.indices[out.count++] = i;
        return out;
    }
    // Give short wrapped queues to the next rows first.
    const unsigned next = std::min(3u, wrap ? size - 1 : size - position - 1);
    const unsigned prev = std::min(2u, wrap ? size - next - 1 : position);
    for (unsigned i = prev; i; --i)
        out.indices[out.count++] = (position + size - i) % size;
    out.current = out.count;
    out.indices[out.count++] = position;
    for (unsigned i = 1; i <= next; ++i)
        out.indices[out.count++] = (position + i) % size;
    return out;
}

struct QueueOrder {
    std::uint64_t signature = 14695981039346656037ull;
    unsigned size = 0, position = NoQueuePosition, matches = 0;

    void add(std::string_view path, std::string_view currentPath) {
        for (unsigned char byte : path)
            signature = (signature ^ byte) * 1099511628211ull;
        signature *= 1099511628211ull; // Path delimiter.
        if (!currentPath.empty() && path == currentPath) {
            position = size;
            ++matches;
        }
        ++size;
    }

    unsigned current() const { return matches == 1 ? position : NoQueuePosition; }
};

class Drawer {
public:
    bool open() const { return open_; }

    void set(bool open, std::uint64_t now, std::uint64_t duration) {
        if (open == open_)
            return;
        from_ = fraction(now, duration);
        open_ = open;
        since_ = now;
    }

    float fraction(std::uint64_t now, std::uint64_t duration) const {
        if (!duration || now - since_ >= duration)
            return float(open_);
        const float t = float(now - since_) / duration;
        const float eased = t * t * (3 - 2 * t);
        return from_ + (float(open_) - from_) * eased;
    }

    bool visible(std::uint64_t now, std::uint64_t duration) const {
        return open_ || fraction(now, duration) > 0;
    }

    bool interactive(std::uint64_t now, std::uint64_t duration) const {
        return open_ && fraction(now, duration) >= 1;
    }

private:
    std::uint64_t since_ = 0;
    float from_ = 0;
    bool open_ = false;
};

} // namespace stage1
