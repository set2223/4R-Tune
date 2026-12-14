#include <switch.h>

#include <malloc.h>
#include <memory>
#include <new>

#include "frame_test.hpp"
#include "overlay_ui.hpp"
#include "platform.hpp"
#include "renderer.hpp"
#include "startup_log.hpp"

extern "C" {
u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 2;
u32 __nx_nv_transfermem_size = 0x300000;
ViLayerFlags __nx_vi_stray_layer_flags = static_cast<ViLayerFlags>(0);

void __appInit() {
    stage1::openStartupLog();
    stage1::logMemory("loader entry");
    stage1::logLine("NV transfer memory requested=0x%08X", __nx_nv_transfermem_size);
}

void __appExit() { stage1::closeStartupLog(); }
}

namespace stage1 {
namespace {

class FsReference {
public:
    FsReference() : ready_(R_SUCCEEDED(fsInitialize())) {}
    ~FsReference() { if (ready_) fsExit(); }
    bool ready() const { return ready_; }

private:
    bool ready_;
};

[[gnu::noinline, gnu::noclone]] bool runOverlay() {
    Platform platform;
    if (!platform.initialize()) {
        logLine("exit reason=platform initialization");
        return true;
    }

    const bool alphaTest = alphaTestRequested();
    const bool fixedFrame = frameTestRequested() || alphaTest;
    FsReference fs;
    const Appearance appearance = readAppearance();
    const UiLanguage language = readUiLanguage();
    // At peak GPU/worker use the loader heap cannot guarantee a contiguous
    // NS control-data buffer. Resolve the foreground game before GPU setup.
    const auto gameTitle = alphaTest ? TuneClient::GameTitle{} : TuneClient::initialGameTitle(armGetSystemTick());
    logMemory("before GPU");
    PanelWindow window;
    if (!window.initialize()) {
        logLine("exit reason=VI/native window initialization");
        return true;
    }

    Renderer renderer;
    if (!renderer.initialize(window.native())) {
        logLine("exit reason=renderer initialization");
        return true;
    }

    FontAtlas font;
    // Both workspaces live on the loader's main stack. The media worker
    // is destroyed and joined before its borrowed JPEG workspace goes away.
    ProgressiveScratch progressiveScratch;
    const bool fontReady = font.initialize(renderer);
    logLine("shared font ready=%u", fontReady);
    if (!fontReady) {
        logLine("exit reason=shared font initialization");
        return true;
    }
    if (sdLogEnabled())
        logUiMetrics(font, language);
    logLine("frame fixed=%u alpha scene=%u", fixedFrame, alphaTest);
    logMemory("GPU ready");

    std::unique_ptr<TuneClient> client;
    std::unique_ptr<MediaWorker> media;
    std::unique_ptr<OverlayUi> ui;
    const auto appearanceSystem = readAppearanceSystem();
    if (!alphaTest) {
        client.reset(new (std::nothrow) TuneClient(language));
        if (!client) {
            logLine("exit reason=tune client allocation");
            return true;
        }
        client->seedGameTitle(gameTitle);
        media.reset(new (std::nothrow) MediaWorker(progressiveScratch));
        if (media)
            ui.reset(new (std::nothrow) OverlayUi(renderer, *client, *media, fixedFrame, language));
        if (!ui) {
            logLine("exit reason=UI state allocation");
            return true;
        }
        client->initialize();
        ui->setAppearance(appearance, appearanceSystem);
        if (fs.ready()) {
            renderer.enableCover();
            renderer.enableBackdrop();
            if (!media->initialize(renderer.coverPixels(), renderer.backdropReady()) && renderer.coverPixels()) {
                renderer.disableCover();
                media->initialize(nullptr, renderer.backdropReady());
            }
        }
        logMemory("UI and workers ready");
        logLine("state sizes UI=%zu IPC=%zu SD=%zu playlist request=%zu result=%zu",
            sizeof(OverlayUi), sizeof(TuneClient), sizeof(MediaWorker), sizeof(PlaylistRequest), sizeof(PlaylistResult));
    }
    if (!platform.captureInput()) {
        platform.restoreInput();
        logLine("exit reason=input focus");
        return true;
    }

    FrameTiming timing;
    struct HeapSample {
        size_t peak = 0, minimumFree = SIZE_MAX, minimumTop = SIZE_MAX, minimumTail = SIZE_MAX, maxFreeChunks = 0;
        unsigned frames = 0;

        void record(size_t overrideBytes) {
            const auto heap = mallinfo();
            const size_t reserve = overrideBytes > heap.arena ? overrideBytes - heap.arena : 0;
            peak = std::max(peak, heap.uordblks);
            minimumFree = std::min(minimumFree, heap.fordblks + reserve);
            minimumTop = std::min(minimumTop, heap.keepcost);
            minimumTail = std::min(minimumTail, heap.keepcost + reserve);
            maxFreeChunks = std::max(maxFreeChunks, heap.ordblks);
            ++frames;
        }
    };
    std::array<HeapSample, 32> heaps{};
    unsigned largestBatch = 0;
    bool overflow = false, showMenu = true;
    const bool profileMemory = sdLogEnabled();
    const size_t heapLimit = envHasHeapOverride() ? envGetHeapOverrideSize() : 0;
    logLine("enter input/render loop");
    deferSdLog(true);
    for (;;) {
        if (const char* event = platform.exitEvent()) {
            logLine("exit reason=%s event", event);
            showMenu = false;
            break;
        }
        const u64 now = armGetSystemTick();
        const auto input = platform.buttons(now);
        if (alphaTest ? input.back : !ui->update(input, now, platform.touch(now))) {
            logLine("exit reason=B pressed");
            break;
        }
        const u64 begin = profileMemory ? armGetSystemTick() : 0;
        const u64 cycle = 3 * armGetSystemTickFreq();
        renderer.beginFrame(fixedFrame ? 0.0 : double(now % cycle) / armGetSystemTickFreq());
        Quad* quads = renderer.acquire();
        const u64 acquired = profileMemory ? armGetSystemTick() : 0;
        if (!quads) {
            logLine("exit reason=acquire or fence");
            break;
        }

        Canvas canvas(quads, MaxQuads);
        font.beginFrame();
        if (alphaTest) {
            canvas.appearanceBorders = true;
            canvas.systemGradient = appearance.gradient && appearanceSystem.gradient;
            drawFrameTest(canvas, font, language);
        } else
            ui->draw(canvas, font);
        if (!renderer.present(canvas)) {
            logLine("exit reason=present");
            break;
        }
        if (profileMemory) {
            timing.sample(begin, acquired, armGetSystemTick());
            largestBatch = std::max(largestBatch, canvas.size());
            overflow |= canvas.overflowed();
            heaps[ui ? ui->memoryPhase() : 0].record(heapLimit);
        }
    }
    platform.restoreInput();
    if (profileMemory) {
        timing.log();
        logLine("frame quads peak=%u overflow=%u", largestBatch, overflow);
        for (unsigned i = 0; i < heaps.size(); ++i) {
            const auto& heap = heaps[i];
            if (heap.frames)
                logLine("malloc phase=%u frames=%u peak=%zu remaining estimate=%zu arena top min=%zu tail incl reserve min=%zu chunks max=%zu",
                    i, heap.frames, heap.peak, heap.minimumFree, heap.minimumTop, heap.minimumTail, heap.maxFreeChunks);
        }
        logLine("decoder scratch peak=%u font scratch peak=%u capacity=%u failures=%u glyph_failures=%u",
            media ? media->decoderPeak() : 0, font.scratchPeak(), FontAtlas::ScratchLimit,
            font.scratchFailures(), font.glyphFailures());
        logLine("artwork SD tasks track=%u tiles=%u",
            media ? media->trackJobs() : 0, media ? media->tileJobs() : 0);
    }
    return showMenu;
}

} // namespace
} // namespace stage1

int main() {
    stage1::logLine("main enter");
    const bool showMenu = stage1::runOverlay();
    stage1::logMemory("overlay released");
    stage1::deferSdLog(false);
    if (envHasNextLoad()) {
        constexpr char menu[] = "sdmc" ":/switch/.overlays/ovlmenu.ovl";
        constexpr char menuArgs[] = "sdmc" ":/switch/.overlays/ovlmenu.ovl --skipCombo";
        const Result rc = envSetNextLoad(menu, showMenu ? menuArgs : menu);
        stage1::logLine("envSetNextLoad menu args=%s Result=0x%08X", showMenu ? "--skipCombo" : "none", rc);
    }
    stage1::logLine("main return=0");
    return 0;
}
