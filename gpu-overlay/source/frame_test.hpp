#pragma once

#include "i18n.hpp"

#include "font.hpp"
#include <switch.h>

namespace stage1 {

void drawFrameTest(Canvas& canvas, FontAtlas& font, UiLanguage language);

class FrameTiming {
public:
    void sample(u64 begin, u64 acquired, u64 presented);
    void log() const;

private:
    u64 previous_ = 0;
    u64 total_ = 0, shortest_ = ~u64{0}, longest_ = 0;
    u64 acquireTotal_ = 0, acquireMax_ = 0;
    u64 buildTotal_ = 0, buildMax_ = 0;
    std::array<unsigned, 128> intervalMs_{};
    unsigned intervals_ = 0;
};

} // namespace stage1
