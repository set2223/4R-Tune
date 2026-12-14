#pragma once

#include <array>
#include <cstdlib>

#include "frame.hpp"

namespace stage1 {

constexpr bool inPanel(int x, int y) { return x >= 0 && x < PanelWidth && y >= 0 && y < PanelHeight; }

constexpr int sliderValue(int x, int left, int width, int maximum) {
    return (std::clamp(x - left, 0, width) * maximum + width / 2) / width;
}

struct TouchSample {
    bool valid = false;
    unsigned count = 0, finger = 0;
    int x = 0, y = 0;
    bool end = false;
};

enum class TouchEvent { None, Down, Move, Release, Cancel };

class TouchGesture {
public:
    void block() { active_ = false; waitRelease_ = true; }
    bool active() const { return active_; }
    bool moved() const { return moved_; }
    bool vertical() const { return moved_ && vertical_; }
    int x() const { return x_; }
    int y() const { return y_; }
    int dy() const { return y_ - startY_; }

    TouchEvent update(const TouchSample& sample) {
        if (!sample.valid || sample.count > 1 ||
            (active_ && sample.count && (sample.finger != finger_ || !inPanel(sample.x, sample.y))))
            return cancel();
        if (!sample.count || sample.end) {
            const bool release = active_;
            if (release && sample.end)
                move(sample);
            active_ = false;
            waitRelease_ = sample.end;
            return release ? TouchEvent::Release : TouchEvent::None;
        }
        if (waitRelease_)
            return TouchEvent::None;
        if (!active_) {
            if (!inPanel(sample.x, sample.y))
                return cancel();
            active_ = true;
            moved_ = vertical_ = false;
            finger_ = sample.finger;
            x_ = startX_ = sample.x;
            y_ = startY_ = sample.y;
            return TouchEvent::Down;
        }
        // An unchanged sample carries no action even when the device repeats it.
        return move(sample) ? TouchEvent::Move : TouchEvent::None;
    }

private:
    TouchEvent cancel() {
        const bool active = active_;
        block();
        return active ? TouchEvent::Cancel : TouchEvent::None;
    }

    bool move(const TouchSample& sample) {
        if (sample.x == x_ && sample.y == y_)
            return false;
        x_ = sample.x;
        y_ = sample.y;
        if (!moved_) {
            const int dx = std::abs(x_ - startX_), distanceY = std::abs(dy());
            moved_ = std::max(dx, distanceY) >= 14;
            vertical_ = distanceY > dx;
        }
        return true;
    }

    bool active_ = false, waitRelease_ = true, moved_ = false, vertical_ = false;
    unsigned finger_ = 0;
    int startX_ = 0, startY_ = 0, x_ = 0, y_ = 0;
};

enum class HitKind : unsigned char {
    None, Pad, Tab, Transport, Scrub, OpenDrawer, CloseDrawer, DrawerVolume, DrawerDsee, Neighbor,
    Grid, Buffer, Saved, File, Setting, SettingVolume, Mode, Key, Menu, Confirm, Destination, Scroll,
    SettingsBack
};

enum class PadHit : unsigned char { None, Back, Select, Toggle, Remove, Clear, Startup, LeftTab, RightTab, Tabs };

struct Hit {
    short x = 0, y = 0, w = 0, h = 0;
    HitKind kind = HitKind::None;
    unsigned char index = 0;
    bool operator==(const Hit&) const = default;

    Rect bounds() const { return {float(x), float(y), float(w), float(h)}; }
    bool contains(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

class HitMap {
public:
    void clear() { count_ = 0; }
    void add(Rect box, HitKind kind, unsigned index = 0) {
        if (count_ < hits_.size())
            hits_[count_++] = {short(box.x), short(box.y), short(box.w), short(box.h), kind, static_cast<unsigned char>(index)};
    }

    Hit at(int x, int y) const {
        for (unsigned i = count_; i; --i)
            if (hits_[i - 1].contains(x, y))
                return hits_[i - 1];
        return {};
    }

private:
    std::array<Hit, 68> hits_{};
    unsigned count_ = 0;
};

} // namespace stage1
