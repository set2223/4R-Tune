#include "playback_state.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace tune;
using namespace tune::impl;

static void add_three(PlaybackState& s) {
    s.Init();
    assert(s.Enqueue("/a.wav", EnqueueType::Back));
    assert(s.Enqueue("/b.flac", EnqueueType::Back));
    assert(s.Enqueue("/c.mp3", EnqueueType::Back));
}

static CurrentStats frames(u32 position) {
    CurrentStats stats{};
    stats.sample_rate = 44100;
    stats.current_frame = position;
    stats.total_frames = 9000;
    return stats;
}

static void poll_during_open() {
    PlaybackState s;
    add_three(s);
    const auto a = s.Work(0);
    assert(s.Publish(a.intent.generation, a.path, frames(512)));

    CurrentStats out{};
    char path[256];
    assert(s.GetCurrent(&out, path, sizeof(path)) == 0);
    assert(!std::strcmp(path, "/a.wav") && out.current_frame == 512);

    s.SetPaused(true);
    assert(s.Seek(6000, 1));
    const auto seek = s.Work(a.intent.selection);
    assert(seek.paused && seek.intent.selection == a.intent.selection && seek.intent.discard != a.intent.discard);
    s.Update(a.intent.generation, frames(640));
    assert(s.GetCurrent(&out, path, sizeof(path)) == 0);
    assert(!std::strcmp(path, "/a.wav") && out.current_frame == 6000 && out.total_frames == 9000 &&
           out.sample_rate == 44100);
    assert(s.Seek(100000, 2));
    assert(s.GetCurrent(&out, path, sizeof(path)) == 0 && out.current_frame == 8999);
    assert(!s.Publish(seek.intent.generation, path, frames(6000)));
    assert(s.Seek(0, 3));
    const auto last = s.Work(a.intent.selection);
    assert(s.Publish(last.intent.generation, path, frames(0)));

    // Tell of A has completed. Next invalidates it, and SD still has B open.
    s.Next(10);
    const auto b = s.Work(a.intent.selection);
    assert(!std::strcmp(b.path, "/b.flac"));
    assert(s.GetCurrent(&out, path, sizeof(path)) == NotPlaying);
    assert(!s.Publish(a.intent.generation, a.path, frames(640)));
    assert(!s.Publish(last.intent.generation, a.path, frames(0)));
    s.Next(11);
    assert(!s.Publish(b.intent.generation, b.path, frames(0)));
    assert(!s.Current(b.intent.generation));
    const auto c = s.Work(b.intent.selection);
    assert(s.Publish(c.intent.generation, c.path, frames(256)));
    assert(s.GetCurrent(&out, path, sizeof(path)) == 0);
    assert(!std::strcmp(path, "/c.mp3") && out.sample_rate == 44100 && out.current_frame == 256 && out.total_frames == 9000);

    std::memset(path, 'x', sizeof(path));
    assert(s.GetCurrent(&out, path, 2) == 0);
    assert(path[0] == '/' && path[1] == '\0' && path[2] == 'x');
}

static void coalesced_commands() {
    PlaybackState s;
    s.Init();
    assert(!s.Next(1) && !s.Prev(2) && !s.Seek(1, 3) && !s.Select(0, 4));
    add_three(s);
    const auto original = s.Work(0).intent;
    s.Next(1);
    s.Next(2);
    s.Prev(3);
    const auto b = s.Work(original.selection);
    assert(!std::strcmp(b.path, "/b.flac") && b.intent.command_tick == 3);
    s.Seek(1000, 4);
    s.Seek(9999, 5);
    auto latest = s.Work(b.intent.selection);
    assert(latest.intent.selection == b.intent.selection && latest.intent.seek && latest.intent.frame == 9999);
    assert(!s.Current(b.intent.generation));

    s.Select(UINT32_MAX, 6);
    latest = s.Work(b.intent.selection);
    assert(!latest.intent.seek && !std::strcmp(latest.path, "/c.mp3"));
    const auto c = latest.intent;
    assert(s.Remove(0, 7) == 0);
    assert(s.Current(c.generation));
    assert(s.Remove(1, 8) == 0);
    latest = s.Work(c.selection);
    assert(!std::strcmp(latest.path, "/b.flac"));
    s.Clear(9);
    assert(!s.Work(latest.intent.selection).has_track && s.Size() == 0);
    s.Enqueue("/b.flac", EnqueueType::Front);
    assert(!s.Current(latest.intent.generation)); // Slot reuse is a new instance.

    s.SetRepeat(RepeatMode::Off);
    s.Next(10);
    assert(s.Work(0).paused);
    s.Prev(11);
    assert(!s.Work(0).paused);
    assert(s.Remove(1, 12) == OutOfRange);
    assert(!s.Move(0, 1)); // Index == size used to access past the vector.
}

static void shuffle_order() {
    PlaybackState s, oracle;
    s.Init();
    oracle.Init();
    s.SetShuffle(ShuffleMode::On);
    assert(s.Shuffle() == ShuffleMode::On && !s.Work(0).has_track);
    s.SetShuffle(ShuffleMode::Off);
    const char* paths[]{"/a.wav", "/same.wav", "/b.wav", "/same.wav", "/c.wav"};
    const char* ids[]{"/0.wav", "/1.wav", "/2.wav", "/3.wav", "/4.wav"};
    host_rng = 0x84239814;
    for (auto path : paths) {
        s.Enqueue(path, EnqueueType::Back);
    }
    host_rng = 0x84239814;
    for (auto id : ids) {
        oracle.Enqueue(id, EnqueueType::Back);
    }
    constexpr u32 second_duplicate = 3;
    s.Select(second_duplicate, 10);
    const auto playing = s.Work(0);
    assert(s.Publish(playing.intent.generation, playing.path, frames(1024)));
    s.SetPaused(true);
    host_rng = 14;
    s.SetShuffle(ShuffleMode::On);
    host_rng = 14;
    oracle.SetShuffle(ShuffleMode::On);
    assert(s.Shuffle() == ShuffleMode::On);
    const auto same = s.Work(playing.intent.selection);
    assert(same.paused && same.intent.generation == playing.intent.generation);
    assert(same.intent.discard == playing.intent.discard && !same.intent.seek);
    CurrentStats stats{};
    char path[256];
    assert(s.GetCurrent(&stats, path, sizeof(path)) == 0 && stats.current_frame == 1024);

    u32 order[std::size(paths)];
    u32 selected = UINT32_MAX;
    for (u32 i = 0; i < s.Size(); ++i) {
        assert(oracle.GetItem(i, path, sizeof(path)) == 0);
        order[i] = path[1] - '0';
        if (order[i] == second_duplicate) {
            selected = i;
        }
        assert(s.GetItem(i, path, sizeof(path)) == 0 && !std::strcmp(path, paths[order[i]]));
    }
    assert(selected != UINT32_MAX && selected != second_duplicate);
    s.SetShuffle(ShuffleMode::On); // idempotent
    s.Next(11);
    assert(!std::strcmp(s.Work(0).path, paths[order[(selected + 1) % s.Size()]]));
    s.Prev(12);
    assert(!std::strcmp(s.Work(0).path, paths[second_duplicate]));

    const auto after_prev = s.Work(0).intent;
    s.SetShuffle(ShuffleMode::Off);
    assert(s.Current(after_prev.generation));
    assert(s.GetItem(1, path, sizeof(path)) == 0 && !std::strcmp(path, paths[1]));
    assert(s.Remove(1, 13) == 0);  // remove the other duplicate
    assert(s.Current(after_prev.generation));
    assert(s.Remove(2, 14) == 0);  // remove the selected duplicate
    assert(!s.Current(after_prev.generation));
    assert(!std::strcmp(s.Work(0).path, "/c.wav"));
}

static void natural_repeat() {
    PlaybackState s;
    s.Init();
    s.Enqueue("/a.wav", EnqueueType::Back);
    auto before = s.Work(0).intent;
    s.SetShuffle(ShuffleMode::On);
    assert(s.Current(before.generation));
    s.SetRepeat(RepeatMode::One);
    s.Finish(before.generation);
    auto next = s.Work(0);
    assert(!next.paused && next.intent.selection != before.selection && next.intent.discard == before.discard);
    assert(!std::strcmp(next.path, "/a.wav"));
    s.SetRepeat(RepeatMode::Off);
    s.Finish(next.intent.generation);
    assert(s.Work(0).paused);
    s.SetPaused(false);
    s.Enqueue("/b.wav", EnqueueType::Back);
    s.SetShuffle(ShuffleMode::Off);
    s.Select(1, 3);
    s.SetRepeat(RepeatMode::All);
    before = s.Work(0).intent;
    s.Finish(before.generation);
    next = s.Work(0);
    assert(!next.paused && next.intent.discard == before.discard && !std::strcmp(next.path, "/a.wav"));
}

static void sleep_pause_keeps_selection() {
    PlaybackState state;
    state.Init();
    assert(!state.PauseForSleep() && !state.Paused());
    state.Enqueue("/sleep.wav", EnqueueType::Back);
    state.Enqueue("/next.wav", EnqueueType::Back);
    const auto before = state.Work(0);
    assert(state.Publish(before.intent.generation, before.path, frames(600)));
    assert(state.PauseForSleep() && state.Paused());
    assert(!state.PauseForSleep() && !state.SetAutomaticPause(false));
    state.Finish(before.intent.generation);
    const auto asleep = state.Work(before.intent.selection);
    CurrentStats stats{};
    char path[256];
    assert(asleep.intent.selection == before.intent.selection && asleep.intent.generation == before.intent.generation);
    assert(asleep.intent.discard == before.intent.discard && asleep.pause_revision == before.pause_revision + 1);
    assert(!state.GetCurrent(&stats, path, sizeof(path)) && !std::strcmp(path, "/sleep.wav") && stats.current_frame == 600);
    assert(state.SetPaused(false) && !state.Paused());
    assert(state.SetPaused(true));
    assert(!state.PauseForSleep() && !state.SetAutomaticPause(false) && state.Paused());
    assert(state.Next(1) && !state.Paused());
    assert(state.SetAutomaticPause(true) && state.SetAutomaticPause(false));
    std::puts("Sleep pause: selected track/position kept and automatic PM/GPIO unpause blocked until explicit playback PASS");
}

int main() {
    poll_during_open();
    coalesced_commands();
    std::puts("playback: poll 32 / stale open and PCM / Next / Prev / Select / Seek / Remove / Clear / bounds PASS");
    shuffle_order();
    natural_repeat();
    sleep_pause_keeps_selection();
    std::puts("playback: Shuffle 23/31/3/4, duplicate identity, pause and natural Repeat PASS");
}
