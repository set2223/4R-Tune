#pragma once

#include "playcount_format.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <cstdint>

namespace tune::impl {

inline constexpr uint64_t ListenRate = 48000;
inline constexpr uint32_t FullListen = 60 * ListenRate;

constexpr uint32_t ListenThreshold(uint64_t source_frames, uint32_t rate) {
    if (!source_frames || !rate || source_frames >= uint64_t{60} * rate) {
        return FullListen;
    }
    const uint64_t divisor = uint64_t{4} * rate;
    return (source_frames * (3 * ListenRate) + divisor - 1) / divisor;
}

template<size_t Capacity>
class Listening {
public:
    template<class InUse>
    void Begin(uint64_t selection, std::string_view path, uint64_t frames, uint32_t rate, InUse in_use) {
        for (auto& session : sessions_) {
            if (session.selection == selection) {
                return;
            }
        }
        for (auto& session : sessions_) {
            if (!in_use(session.selection)) {
                session.selection = selection;
                session.played = 0;
                session.threshold = ListenThreshold(frames, rate);
                session.path[0] = 0;
                if (counts::ValidPath(path)) {
                    std::memcpy(session.path, path.data(), path.size());
                    session.path[path.size()] = 0;
                }
                return;
            }
        }
    }

    template<class Credit>
    void Played(uint64_t selection, uint32_t frames, Credit credit) {
        for (auto& session : sessions_) {
            if (session.selection == selection && session.played < session.threshold) {
                session.played += std::min(frames, session.threshold - session.played);
                if (session.played == session.threshold && session.path[0]) {
                    credit(session.path);
                }
                return;
            }
        }
    }

private:
    struct Session {
        uint64_t selection{};
        uint32_t played{}, threshold{};
        char path[counts::PathBytes]{};
    };
    std::array<Session, Capacity> sessions_{};
};

// The hardware cursor advances through submitted PCM in FIFO order. Prefix
// and credit allow a delayed stream to account for its real tail once.
template<size_t Capacity>
class PlayedRanges {
public:
    void Rebase(uint64_t raw, bool valid) {
        count_ = 0;
        last_ = raw;
        valid_ = valid;
    }

    bool Append(uint64_t selection, uint32_t size, uint32_t skip, uint32_t credit) {
        if (!valid_ || count_ == Capacity) {
            valid_ = false;
            count_ = 0;
            return false;
        }
        ranges_[count_++] = {selection, size, skip, credit};
        return true;
    }

    template<class Credit>
    bool Observe(uint64_t raw, Credit credit) {
        uint32_t pending = 0;
        for (size_t i = 0; i < count_; ++i) {
            pending += ranges_[i].remaining;
        }
        if (!valid_ || raw < last_ || raw - last_ > pending) {
            Rebase(raw, false);
            return false;
        }
        auto delta = static_cast<uint32_t>(raw - last_);
        last_ = raw;
        size_t consumed = 0;
        while (delta) {
            auto& range = ranges_[consumed];
            const uint32_t played = std::min(delta, range.remaining);
            const uint32_t skip = std::min(played, range.skip);
            const uint32_t actual = std::min(played - skip, range.credit);
            range.skip -= skip;
            range.credit -= actual;
            range.remaining -= played;
            delta -= played;
            if (actual) {
                credit(range.selection, actual);
            }
            if (!range.remaining) {
                ++consumed;
            }
        }
        for (size_t i = consumed; i < count_; ++i) {
            ranges_[i - consumed] = ranges_[i];
        }
        count_ -= consumed;
        return true;
    }

    bool Uses(uint64_t selection) const {
        for (size_t i = 0; i < count_; ++i) {
            if (ranges_[i].selection == selection) {
                return true;
            }
        }
        return false;
    }
    bool Pending() const { return count_ != 0; }
    bool Ready() const { return valid_; }
    uint64_t Raw() const { return last_; }

private:
    struct Range {
        uint64_t selection;
        uint32_t remaining, skip, credit;
    };
    std::array<Range, Capacity> ranges_{};
    uint64_t last_{};
    size_t count_{};
    bool valid_{};
};

}
