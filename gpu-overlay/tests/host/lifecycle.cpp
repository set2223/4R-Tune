#include <cassert>
#include <cstdio>
#include <string_view>
#include <vector>

#include <switch.h>

namespace stage1 {

bool check(const char*, Result rc) { return R_SUCCEEDED(rc); }

struct Platform {
    std::vector<u64> restores;
    u64 muted_[3]{10, 20, 30};
    unsigned muteCount_ = 3;
    bool fail = true;

    Result permitInput(u64 id, bool enabled) {
        assert(enabled);
        restores.push_back(id);
        return fail && id == 20 ? 1 : 0;
    }

    void restoreInput();
};

struct Renderer {
    void* queue_ = this;
    bool device_ = true, nvProbe_ = true, commands_ = true, swapchain_ = true;
    bool imagesMemory_ = true, shaderMemory_ = false, frameMemory_ = false, commandMemory_ = false;
    bool descriptors_ = false, atlasMemory_ = false, coverMemory_ = false, backdropMemory_ = false;

    ~Renderer();
};

std::vector<std::string_view> released;
bool dkQueueIsInErrorState(void*) { return false; }
void dkQueueWaitIdle(void*) { released.emplace_back("wait"); }
void nvExit() { released.emplace_back("nvExit"); }
void logLine(const char*) {}

#define DK_START(operation, object) released.emplace_back(#operation)
#include "lifecycle-fixture.inc"
#undef DK_START

} // namespace stage1

int main() {
    stage1::Platform platform;
    platform.restoreInput();
    assert((platform.restores == std::vector<u64>{10, 20, 30}));
    platform.fail = false;
    platform.restoreInput();
    platform.restoreInput();
    assert((platform.restores == std::vector<u64>{10, 20, 30, 20}));

    { stage1::Renderer renderer; }
    assert((stage1::released == std::vector<std::string_view>{
        "wait", "dkQueueDestroy", "dkCmdBufDestroy", "dkSwapchainDestroy", "dkMemBlockDestroy",
        "dkDeviceDestroy", "nvExit"}));
    std::puts("Overlay teardown: restore once per ARUID with retry on failure; queue, images, device and NV release in order PASS");
}
