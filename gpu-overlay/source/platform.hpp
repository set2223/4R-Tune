#pragma once

#include <switch.h>
#include "controls.hpp"
#include "touch.hpp"

namespace stage1 {

void logMemory(const char* phase);
bool frameTestRequested();
bool alphaTestRequested();

class Platform {
public:
    ~Platform();
    bool initialize();
    bool captureInput();
    void restoreInput();
    const char* exitEvent();
    Input buttons(u64 now);
    TouchSample touch(u64 now);

private:
    Result permitInput(u64 id, bool enabled);
    void muteInput(u64 id);

    bool sm_ = false;
    bool hid_ = false;
    bool processMonitor_ = false;
    bool hidSystem_ = false;
    bool apm_ = false;
    ApmPerformanceMode mode_ = ApmPerformanceMode_Invalid;
    u64 nextModePoll_ = 0;
    bool touchDown_ = false;
    Event home_{};
    Event sleep_{};
    PadState pad_{};
    RepeatAxis vertical_, horizontal_;
    u64 muted_[33]{};
    unsigned muteCount_ = 0;
};

class PanelWindow {
public:
    ~PanelWindow();
    bool initialize();
    NWindow* native() { return &window_; }

private:
    bool vi_ = false;
    bool windowReady_ = false;
    ViDisplay display_{};
    ViLayer layer_{};
    NWindow window_{};
};

} // namespace stage1

