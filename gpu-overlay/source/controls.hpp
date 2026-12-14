#pragma once

#include <algorithm>
#include <cstdint>

namespace stage1 {

enum class Focus { Playback, Volume };
enum class Action { None, Play, Pause, SetVolume, Exit };

struct Input {
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool back = false;
    bool select = false;
    bool toggle = false;
    bool prevTab = false, nextTab = false;
    bool remove = false, clear = false, startup = false;
    unsigned heldMs = 0;
};

struct DirectionPulse {
    int direction = 0;
    unsigned heldMs = 0;
};

class RepeatAxis {
public:
    constexpr DirectionPulse update(int direction, std::uint64_t now, std::uint64_t frequency) {
        if (direction != direction_) {
            direction_ = direction;
            since_ = now;
            due_ = now + frequency * 35 / 100;
            return {direction, 0};
        }
        if (!direction || now < due_)
            return {};
        const auto held = static_cast<unsigned>(std::min<std::uint64_t>(60000, (now - since_) * 1000 / frequency));
        due_ = now + frequency / 10;
        return {direction, held};
    }

private:
    int direction_ = 0;
    std::uint64_t since_ = 0, due_ = 0;
};

struct Command {
    Action type = Action::None;
    float volume = 0.0f;
};

class Controls {
public:
    constexpr Focus focus() const { return focus_; }
    constexpr bool adjusting() const { return adjusting_; }

    constexpr Command update(Input input, bool ready, bool playEnabled, float volume) {
        if (input.back)
            return {Action::Exit};

        if (input.up != input.down) {
            focus_ = input.up ? Focus::Playback : Focus::Volume;
            adjusting_ = false;
        }

        if (!ready) {
            adjusting_ = false;
            return {};
        }

        if (input.toggle || (input.select && focus_ == Focus::Playback))
            return {playEnabled ? Action::Pause : Action::Play};

        if (focus_ == Focus::Volume) {
            if (input.select)
                adjusting_ = !adjusting_;
            if (input.left != input.right) {
                const float step = adjusting_ ? 0.01f : 0.05f;
                const float target = std::clamp(volume + (input.right ? step : -step), 0.0f, 1.0f);
                if (target != volume)
                    return {Action::SetVolume, target};
            }
        }
        return {};
    }

private:
    Focus focus_ = Focus::Playback;
    bool adjusting_ = false;
};

} // namespace stage1

