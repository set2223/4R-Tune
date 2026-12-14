#include "platform.hpp"
#include "frame.hpp"
#include "startup_log.hpp"

#include <malloc.h>

extern "C" u64 __nx_vi_layer_id;

namespace stage1 {

namespace {

bool check(const char* operation, Result rc) {
    logResult(operation, rc);
    return R_SUCCEEDED(rc);
}

// libtesla f766e9b include/tesla.hpp selects the same managed-layer stack.
Result addToLayerStack(const ViLayer& layer, ViLayerStack stack) {
    const struct {
        u32 stack;
        u64 layerId;
    } input = {static_cast<u32>(stack), layer.layer_id};
    return serviceDispatchIn(viGetSession_IManagerDisplayService(), 6000, input);
}

bool takeEvent(Event& event) {
    if (!eventActive(&event) || R_FAILED(eventWait(&event, 0)))
        return false;
    eventClear(&event);
    return true;
}

} // namespace

void logMemory(const char* phase) {
    u64 used = 0;
    u64 total = 0;
    const Result usedRc = svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    const Result totalRc = svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    logLine("%s: process bytes %llu/%llu (used Result=0x%08X, total Result=0x%08X), loader override=%s heap bytes=%llu",
        phase,
        static_cast<unsigned long long>(used), static_cast<unsigned long long>(total),
        usedRc, totalRc, envHasHeapOverride() ? "yes" : "no",
        static_cast<unsigned long long>(envHasHeapOverride() ? envGetHeapOverrideSize() : 0));
    const struct mallinfo heap = mallinfo();
    logLine("%s: malloc bytes in use=%zu arena=%zu free in arena=%zu top=%zu free chunks=%zu",
        phase, heap.uordblks, heap.arena, heap.fordblks, heap.keepcost, heap.ordblks);
}

static bool flagRequested(const char* path) {
    if (R_FAILED(fsInitialize()))
        return false;
    FsFileSystem sd{};
    bool requested = false;
    if (R_SUCCEEDED(fsOpenSdCardFileSystem(&sd))) {
        FsDirEntryType type{};
        requested = R_SUCCEEDED(fsFsGetEntryType(&sd, path, &type)) && type == FsDirEntryType_File;
        fsFsClose(&sd);
    }
    fsExit();
    logLine("flag %s=%s", path, requested ? "present" : "absent");
    return requested;
}

bool frameTestRequested() { return flagRequested("/config/sys-tune/frame_test.flag"); }
bool alphaTestRequested() { return flagRequested("/config/sys-tune/alpha_test.flag"); }

bool Platform::initialize() {
    if (!check("smInitialize", smInitialize()))
        return false;
    sm_ = true;
    if (!check("hidInitialize", hidInitialize()))
        return false;
    hid_ = true;
    hidInitializeTouchScreen();
    apm_ = check("apmInitialize touch mode", apmInitialize());
    if (!check("pmdmntInitialize", pmdmntInitialize()))
        return false;
    processMonitor_ = true;
    if (!check("hidsysInitialize", hidsysInitialize()))
        return false;
    hidSystem_ = true;

    if (check("hidsysAcquireHomeButtonEventHandle", hidsysAcquireHomeButtonEventHandle(&home_, false)))
        check("eventClear HOME", eventClear(&home_));
    if (check("hidsysAcquireSleepButtonEventHandle", hidsysAcquireSleepButtonEventHandle(&sleep_, false)))
        check("eventClear sleep", eventClear(&sleep_));
    logLine("padConfigureInput begin, controllers=8");
    padConfigureInput(8, HidNpadStyleSet_NpadStandard | HidNpadStyleTag_NpadSystemExt);
    logLine("padConfigureInput done, padInitializeAny/padUpdate begin");
    padInitializeAny(&pad_);
    padUpdate(&pad_);
    logLine("padInitializeAny/padUpdate done");
    return true;
}

Result Platform::permitInput(u64 id, bool enabled) {
    // libtesla f766e9b's explicit-ARUID hid:sys request. The libnx overload
    // for command 503 takes the caller ARUID rather than the target process.
    const struct {
        u8 permitInput;
        u64 resourceUserId;
    } input = {static_cast<u8>(enabled), id};
    return serviceDispatchIn(hidsysGetServiceSession(), 503, input);
}

void Platform::muteInput(u64 id) {
    if (id == 0)
        return;
    for (unsigned i = 0; i < muteCount_; ++i) {
        if (muted_[i] == id)
            return;
    }
    const Result rc = permitInput(id, false);
    logLine("hid:sys disable input PID=0x%llX Result=0x%08X", static_cast<unsigned long long>(id), rc);
    if (R_SUCCEEDED(rc))
        muted_[muteCount_++] = id;
}

bool Platform::captureInput() {
    for (u64 program = 0x0100000000001000UL; program < 0x0100000000001020UL; ++program) {
        u64 id = 0;
        if (R_SUCCEEDED(pmdmntGetProcessId(&id, program)))
            muteInput(id);
    }
    u64 id = 0;
    if (check("pmdmntGetApplicationProcessId", pmdmntGetApplicationProcessId(&id)))
        muteInput(id);
    return check("focus overlay", permitInput(0, true));
}

void Platform::restoreInput() {
    unsigned failed = 0;
    for (unsigned i = 0; i < muteCount_; ++i) {
        const auto id = muted_[i];
        if (!check("restore input", permitInput(id, true)))
            muted_[failed++] = id;
    }
    muteCount_ = failed;
}

Platform::~Platform() {
    restoreInput();
    if (eventActive(&sleep_))
        eventClose(&sleep_);
    if (eventActive(&home_))
        eventClose(&home_);
    if (hidSystem_)
        hidsysExit();
    if (apm_)
        apmExit();
    if (processMonitor_)
        pmdmntExit();
    if (hid_)
        hidExit();
    if (sm_)
        smExit();
}

const char* Platform::exitEvent() {
    if (takeEvent(home_))
        return "HOME";
    if (takeEvent(sleep_))
        return "sleep";
    return nullptr;
}

Input Platform::buttons(u64 now) {
    padUpdate(&pad_);
    const u64 keys = padGetButtonsDown(&pad_);
    const u64 held = padGetButtons(&pad_);
    const auto direction = [&](u64 negative, u64 positive) {
        return int((held & positive) != 0) - int((held & negative) != 0);
    };
    const auto v = vertical_.update(direction(HidNpadButton_AnyUp, HidNpadButton_AnyDown), now, armGetSystemTickFreq());
    const auto h = horizontal_.update(direction(HidNpadButton_AnyLeft, HidNpadButton_AnyRight), now, armGetSystemTickFreq());
    return {
        .up = v.direction < 0,
        .down = v.direction > 0,
        .left = h.direction < 0,
        .right = h.direction > 0,
        .back = (keys & HidNpadButton_B) != 0,
        .select = (keys & HidNpadButton_A) != 0,
        .toggle = (keys & HidNpadButton_Y) != 0,
        .prevTab = (keys & HidNpadButton_L) != 0,
        .nextTab = (keys & HidNpadButton_R) != 0,
        .remove = (keys & HidNpadButton_X) != 0,
        .clear = (keys & HidNpadButton_ZL) != 0,
        .startup = (keys & HidNpadButton_ZR) != 0,
        .heldMs = h.heldMs,
    };
}

TouchSample Platform::touch(u64 now) {
    HidTouchScreenState state{};
    const bool valid = hidGetTouchScreenStates(&state, 1) == 1 && state.count >= 0 && state.count <= 16;
    const bool down = valid && state.count && !(state.touches[0].attributes & HidTouchAttribute_End);
    bool changed = false;
    if (apm_ && (now >= nextModePoll_ || down != touchDown_)) {
        nextModePoll_ = now + armGetSystemTickFreq() / 4;
        ApmPerformanceMode mode{};
        const auto rc = apmGetPerformanceMode(&mode);
        if (R_SUCCEEDED(rc) && mode != mode_) {
            changed = true;
            mode_ = mode;
            logLine("touch performance mode=%d", int(mode));
        }
    }
    touchDown_ = down;
    if (!valid || changed || mode_ == ApmPerformanceMode_Boost)
        return {};
    const auto& finger = state.touches[0];
    return {true, unsigned(state.count), finger.finger_id, int(finger.x), int(finger.y),
        bool(finger.attributes & HidTouchAttribute_End)};
}

bool PanelWindow::initialize() {
    if (!check("viInitialize Manager", viInitialize(ViServiceType_Manager)))
        return false;
    vi_ = true;
    if (!check("viOpenDefaultDisplay", viOpenDefaultDisplay(&display_)))
        return false;

    u64 id = 0;
    if (!check("viCreateManagedLayer flags=0 aruid=0", viCreateManagedLayer(&display_, static_cast<ViLayerFlags>(0), 0, &id)))
        return false;
    const u64 previous = __nx_vi_layer_id;
    __nx_vi_layer_id = id;
    const Result layerResult = viCreateLayer(&display_, &layer_);
    __nx_vi_layer_id = previous;
    logLine("viCreateLayer (viOpenLayer) id=0x%016llX Result=0x%08X", static_cast<unsigned long long>(id), layerResult);
    if (R_FAILED(layerResult)) {
        layer_.layer_id = id;
        layer_.initialized = true;
        return false;
    }

    if (!check("viSetLayerScalingMode FitToLayer", viSetLayerScalingMode(&layer_, ViScalingMode_FitToLayer)))
        return false;

    s32 topZ = 0;
    if (!check("viGetZOrderCountMax", viGetZOrderCountMax(&display_, &topZ)) || topZ <= 0)
        topZ = 0xFF;
    if (!check("viSetLayerZ", viSetLayerZ(&layer_, topZ)) ||
        !check("VI default stack", addToLayerStack(layer_, ViLayerStack_Default)))
        return false;
    check("VI screenshot stack", addToLayerStack(layer_, ViLayerStack_Screenshot));
    check("VI arbitrary stack", addToLayerStack(layer_, ViLayerStack_Arbitrary));
    check("VI null stack", addToLayerStack(layer_, ViLayerStack_Null));
    check("VI application-for-debug stack", addToLayerStack(layer_, ViLayerStack_ApplicationForDebug));
    check("VI LCD stack", addToLayerStack(layer_, ViLayerStack_Lcd));

    s32 width = CanvasWidth;
    s32 height = CanvasHeight;
    if (!check("viGetDisplayLogicalResolution", viGetDisplayLogicalResolution(&display_, &width, &height)) ||
        width <= 0 || height <= 0) {
        width = CanvasWidth;
        height = CanvasHeight;
    }
    const s32 panelWidth = width * PanelWidth / CanvasWidth;
    logLine("VI viewport width=%d height=%d z=%d", panelWidth, height, topZ);
    if (!check("viSetLayerSize", viSetLayerSize(&layer_, panelWidth, height)) ||
        !check("viSetLayerPosition", viSetLayerPosition(&layer_, 0.0f, 0.0f)) ||
        !check("nwindowCreateFromLayer", nwindowCreateFromLayer(&window_, &layer_)))
        return false;

    windowReady_ = true;
    return true;
}

PanelWindow::~PanelWindow() {
    if (windowReady_)
        nwindowClose(&window_);
    if (layer_.initialized)
        check("viDestroyManagedLayer", viDestroyManagedLayer(&layer_));
    if (display_.initialized)
        check("viCloseDisplay", viCloseDisplay(&display_));
    if (vi_)
        viExit();
}

} // namespace stage1

