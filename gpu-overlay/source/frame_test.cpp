#include "frame_test.hpp"
#include "startup_log.hpp"

namespace stage1 {

void drawFrameTest(Canvas& canvas, FontAtlas& font, UiLanguage language) {
    const auto tr = [language](TextId id) { return text(language, id); };
    canvas.box(Panel, rgba(0x404040, PanelOpacity), PanelRadius);
    canvas.ring(Panel, PanelRadius, FocusStroke, rgba(0xe040fb), rgba(0x2de2ff), 5, 0.0f, 0, true);
    const auto white = rgba(0xf4f6fa);
    font.text(canvas, tr(TextId::FrameTest), 28, 49, 392, 26, white);
    canvas.box({28, 67, 392, 1}, white);
    canvas.box({31, 102, 386, 72}, rgba(0x232838), 12);
    canvas.ring({31, 102, 386, 72}, 12, FocusStroke, rgba(0xe040fb), rgba(0x2de2ff), 8, 0.0f);
    font.text(canvas, tr(TextId::FramePause), 47, 145, 350, 24, white);
    font.text(canvas, tr(TextId::FrameGlyphs), 32, 223, 382, 22, white);
    canvas.box({31, 250, 386, 62}, rgba(0x080a10), 12);
    canvas.ring({31, 250, 386, 62}, 12, 1, rgba(0x2de2ff, 140), rgba(0x2de2ff, 140));
    font.text(canvas, tr(TextId::FrameSmooth), 48, 287, 354, 22, rgba(0xffffff, 140));
    canvas.box({31, 322, 386, 62}, rgba(0xe8edf2), 12);
    canvas.ring({31, 322, 386, 62}, 12, 1, rgba(0x21384e, 140), rgba(0x21384e, 140));
    font.text(canvas, tr(TextId::FrameSmooth), 48, 359, 354, 22, rgba(0x142236, 140));
    font.text(canvas, tr(TextId::FramePacing), 32, 438, 382, 20, white);
    // At y=520, x=112/224/336 are bare panel, 50% white and solid white.
    canvas.box({192, 500, 64, 40}, rgba(0xffffff, 128));
    canvas.box({304, 500, 64, 40}, rgba(0xffffff));
    canvas.box({28, 668, 392, 1}, rgba(0xffffff, 90));
    font.text(canvas, tr(TextId::FrameBack), 28, 698, 392, 20, white);
}

void FrameTiming::sample(u64 begin, u64 acquired, u64 presented) {
    if (previous_) {
        const u64 dt = presented - previous_;
        ++intervalMs_[std::min<u64>(intervalMs_.size() - 1, armTicksToNs(dt) / 1'000'000)];
        total_ += dt;
        shortest_ = std::min(shortest_, dt);
        longest_ = std::max(longest_, dt);
        acquireTotal_ += acquired - begin;
        acquireMax_ = std::max(acquireMax_, acquired - begin);
        buildTotal_ += presented - acquired;
        buildMax_ = std::max(buildMax_, presented - acquired);
        ++intervals_;
    }
    previous_ = presented;
}

void FrameTiming::log() const {
    if (intervals_ == 0)
        return;
    const auto us = [](u64 ticks) {
        return static_cast<unsigned long long>(ticks * 1000000 / armGetSystemTickFreq());
    };
    const auto percentile = [&](unsigned percentile) {
        const u64 target = (u64(intervals_) * percentile + 99) / 100;
        u64 count = 0;
        for (unsigned ms = 0; ms < intervalMs_.size(); ++ms) {
            count += intervalMs_[ms];
            if (count >= target)
                return ms;
        }
        return unsigned(intervalMs_.size() - 1);
    };
    logLine("frame intervals n=%u min/mean/max us=%llu/%llu/%llu; acquire mean/max=%llu/%llu; build+present mean/max=%llu/%llu",
        intervals_, us(shortest_), us(total_ / intervals_), us(longest_),
        us(acquireTotal_ / intervals_), us(acquireMax_), us(buildTotal_ / intervals_), us(buildMax_));
    logLine("frame interval p95=%u ms p99=%u ms (1 ms buckets, overflow bucket at 127 ms)",
        percentile(95), percentile(99));
}

} // namespace stage1
