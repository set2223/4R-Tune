#pragma once

#include "playlist_types.hpp"
#include "playcount_format.hpp"

#include <span>

namespace stage1 {

inline constexpr u64 FrequentPlaylistId = UINT64_MAX;
inline constexpr unsigned FrequentLimit = 50;

struct FrequentTrack {
    TrackPath path;
    tune::counts::Rank rank;
};

struct FrequentRead {
    const std::atomic<bool>* stop = nullptr;
    const Generation* generation = nullptr;
    u64 ticket = 0;

    bool alive() const {
        return (!stop || !stop->load(std::memory_order_acquire)) && (!generation || generation->current(ticket));
    }
};

bool readFrequent(FsFileSystem& sd, std::span<FrequentTrack> top, unsigned& count, FrequentRead control);

}
