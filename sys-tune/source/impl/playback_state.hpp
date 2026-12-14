#pragma once

#include "../tune_result.hpp"
#include "../tune_types.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <vector>

namespace tune::impl {

inline constexpr size_t PathBytes = 256;
inline constexpr u32 PlaylistCapacity = 300;

inline void CopyPath(char* dst, size_t capacity, const char* src) {
    const size_t bytes = std::min(capacity, PathBytes);
    if (!bytes) {
        return;
    }
    const size_t length = std::min(std::strlen(src), bytes - 1);
    std::memcpy(dst, src, length);
    dst[length] = '\0';
}

struct PlaybackIntent {
    u64 generation{};
    u64 selection{}; // Changes for each track instance, including Repeat One.
    u64 discard{};   // Changes when already submitted PCM must be dropped.
    u64 command_tick{};
    u32 frame{};
    bool seek{};
};

struct PlaybackWork {
    PlaybackIntent intent;
    u64 pause_revision;
    bool has_track;
    bool paused;
    char path[PathBytes]{};
};

// With the exception of PauseForSleep, call under the playback mutex.
// The queue and snapshot contain no decoder
// pointers. Audio work can be prepared with the lock released and validated
// against the current generation before publication or submission.
class PlaybackState {
public:
    void Init() {
        m_order.reserve(PlaylistCapacity);
        m_shuffled.reserve(PlaylistCapacity);
        m_repeat = RepeatMode::All;
    }

    u32 Size() const { return static_cast<u32>(m_order.size()); }
    bool Paused() const { return (m_pause.load() & PausedBit) != 0; }
    bool SetPaused(bool paused) { return UpdatePause(paused, PauseSource::Manual); }
    bool SetAutomaticPause(bool paused) { return UpdatePause(paused, PauseSource::Automatic); }
    bool PauseForSleep() { return UpdatePause(true, PauseSource::Sleep); }
    u64 PauseRevision() const { return m_pause.load() / RevisionStep; }

    RepeatMode Repeat() const { return m_repeat; }
    void SetRepeat(RepeatMode mode) {
        if (mode <= RepeatMode::All) {
            m_repeat = mode;
        }
    }

    ShuffleMode Shuffle() const { return m_shuffle; }
    void SetShuffle(ShuffleMode mode) {
        if (mode > ShuffleMode::On || mode == m_shuffle) {
            return;
        }
        const u32 selected = Size() ? Order()[m_position] : PlaylistCapacity;
        if (mode == ShuffleMode::On) {
            for (size_t size = m_shuffled.size(); size > 1; --size) {
                const size_t index = randomGet64() % size;
                std::swap(m_shuffled[size - 1], m_shuffled[index]);
            }
        }
        m_shuffle = mode;
        if (Size()) {
            KeepSelected(selected);
        }
    }

    bool Enqueue(const char* path, EnqueueType type) {
        const size_t length = std::strlen(path);
        if (length == 0 || length >= PathBytes || Size() == PlaylistCapacity) {
            return false;
        }
        const bool empty = Size() == 0;
        const u32 selected = empty ? PlaylistCapacity : Order()[m_position];
        u32 id = 0;
        while (m_paths[id][0]) {
            ++id;
        }
        std::memcpy(m_paths[id].data(), path, length + 1);
        if (type == EnqueueType::Front) {
            m_order.insert(m_order.begin(), id);
        } else {
            m_order.push_back(id);
        }
        m_shuffled.insert(m_shuffled.begin() + randomGet64() % (m_shuffled.size() + 1), id);
        if (empty) {
            ChangeTrack(0, 0, true);
            m_pause.fetch_or(TrackBit);
        } else {
            KeepSelected(selected);
        }
        return true;
    }

    Result GetItem(u32 index, char* path, size_t size) const {
        if (index >= Size()) {
            return OutOfRange;
        }
        CopyPath(path, size, m_paths[Order()[index]].data());
        return 0;
    }

    Result GetCurrent(CurrentStats* stats, char* path, size_t size) const {
        if (!m_snapshot.valid) {
            return NotPlaying;
        }
        *stats = m_snapshot.stats;
        CopyPath(path, size, m_snapshot.path);
        return 0;
    }

    bool Select(u32 index, u64 tick) {
        if (!Size()) {
            return false;
        }
        SetPaused(false);
        ChangeTrack(std::min(index, Size() - 1), tick, true);
        return true;
    }

    bool Seek(u32 frame, u64 tick) {
        if (!Size()) {
            return false;
        }
        ++m_intent.generation;
        ++m_intent.discard;
        m_intent.frame = frame;
        m_intent.seek = true;
        m_intent.command_tick = tick;
        if (m_snapshot.valid && m_snapshot.selection == m_intent.selection) {
            const u32 total = m_snapshot.stats.total_frames;
            m_snapshot.stats.current_frame = total ? std::min(frame, total - 1) : frame;
            m_snapshot.generation = m_intent.generation;
        }
        return true;
    }

    bool Next(u64 tick) {
        if (!Size()) {
            return false;
        }
        Advance(tick, true);
        return true;
    }

    bool Prev(u64 tick) {
        if (!Size()) {
            return false;
        }
        SetPaused(false);
        ChangeTrack(m_position ? m_position - 1 : Size() - 1, tick, true);
        return true;
    }

    void Clear(u64 tick) {
        m_pause.fetch_and(~TrackBit);
        for (const u32 id : m_order) {
            m_paths[id][0] = '\0';
        }
        m_order.clear();
        m_shuffled.clear();
        ChangeTrack(0, tick, true);
    }

    bool Move(u32 src, u32 dst) {
        if (src >= Size() || dst >= Size()) {
            return false;
        }
        auto& order = Order();
        const u32 selected = order[m_position];
        std::swap(order[src], order[dst]);
        KeepSelected(selected);
        return true;
    }

    Result Remove(u32 index, u64 tick) {
        if (!Size()) {
            return QueueEmpty;
        }
        if (index >= Size()) {
            return OutOfRange;
        }
        RemoveEntry(index, tick, true);
        return 0;
    }

    PlaybackWork Work(u64 opened_selection) const {
        const u64 pause = m_pause.load();
        PlaybackWork work{m_intent, pause / RevisionStep, Size() != 0, (pause & PausedBit) != 0};
        if (work.has_track && m_intent.selection != opened_selection) {
            CopyPath(work.path, sizeof(work.path), m_paths[Order()[m_position]].data());
        }
        return work;
    }

    bool Current(u64 generation) const {
        return m_intent.generation == generation;
    }

    u64 Generation() const { return m_intent.generation; }

    bool Publish(u64 generation, const char* path, const CurrentStats& stats) {
        if (!Current(generation) || !Size()) {
            return false;
        }
        m_snapshot.generation = generation;
        m_snapshot.selection = m_intent.selection;
        m_snapshot.stats = stats;
        CopyPath(m_snapshot.path, sizeof(m_snapshot.path), path);
        m_snapshot.valid = true;
        return true;
    }

    void Update(u64 generation, const CurrentStats& stats) {
        if (Current(generation) && m_snapshot.valid && m_snapshot.generation == generation) {
            m_snapshot.stats = stats;
        }
    }

    void Finish(u64 generation) {
        if (!Current(generation) || !Size() || Paused()) {
            return;
        }
        if (m_repeat == RepeatMode::One) {
            ChangeTrack(m_position, 0, false);
        } else {
            Advance(0, false);
        }
    }

    void Failed(u64 generation) {
        if (Current(generation) && Size()) {
            RemoveEntry(m_position, 0, false);
        }
    }

private:
    enum class PauseSource { Manual, Automatic, Sleep };
    static constexpr u64 PausedBit = 1, SleepBit = 2, TrackBit = 4, RevisionStep = 8;

    bool UpdatePause(bool paused, PauseSource source) {
        u64 before = m_pause.load();
        for (;;) {
            if ((source == PauseSource::Sleep && !(before & TrackBit)) ||
                (source == PauseSource::Automatic && !paused && (before & SleepBit))) {
                return false;
            }
            u64 after = paused ? before | PausedBit : before & ~PausedBit;
            if (source == PauseSource::Sleep)
                after |= SleepBit;
            else if (source == PauseSource::Manual && !paused)
                after &= ~SleepBit;
            const bool changed = ((before ^ after) & PausedBit) != 0;
            if (changed)
                after += RevisionStep;
            if (before == after || m_pause.compare_exchange_weak(before, after))
                return changed;
        }
    }

    std::vector<u32>& Order() { return m_shuffle == ShuffleMode::On ? m_shuffled : m_order; }
    const std::vector<u32>& Order() const { return m_shuffle == ShuffleMode::On ? m_shuffled : m_order; }

    void KeepSelected(u32 id) {
        const auto& order = Order();
        m_position = static_cast<u32>(std::find(order.begin(), order.end(), id) - order.begin());
    }

    void ChangeTrack(u32 index, u64 tick, bool discard) {
        m_position = index;
        ++m_intent.generation;
        ++m_intent.selection;
        m_intent.discard += discard;
        m_intent.command_tick = tick;
        m_intent.seek = false;
        m_snapshot.valid = false;
    }

    void Advance(u64 tick, bool discard) {
        const u32 next = (m_position + 1) % Size();
        UpdatePause(next == 0 && m_repeat == RepeatMode::Off,
            discard ? PauseSource::Manual : PauseSource::Automatic);
        ChangeTrack(next, tick, discard);
    }

    void RemoveEntry(u32 index, u64 tick, bool discard) {
        const u32 id = Order()[index];
        const u32 selected = Order()[m_position];
        m_paths[id][0] = '\0';
        std::erase(m_order, id);
        std::erase(m_shuffled, id);
        if (!Size())
            m_pause.fetch_and(~TrackBit);
        if (id == selected) {
            ChangeTrack(Size() ? std::min(index, Size() - 1) : 0, tick, discard);
        } else {
            KeepSelected(selected);
        }
    }

    std::array<std::array<char, PathBytes>, PlaylistCapacity> m_paths{};
    std::vector<u32> m_order;
    std::vector<u32> m_shuffled;
    u32 m_position{};
    RepeatMode m_repeat{};
    ShuffleMode m_shuffle{ShuffleMode::Off};
    // The PSC listener changes only the transport gate. Queue, decoder,
    // position and PCM ownership remain under the existing audio protocol.
    static_assert(std::atomic<u64>::is_always_lock_free);
    std::atomic<u64> m_pause{};
    PlaybackIntent m_intent{};
    struct {
        u64 generation{};
        u64 selection{};
        CurrentStats stats{};
        char path[PathBytes]{};
        bool valid{};
    } m_snapshot;
};

}
