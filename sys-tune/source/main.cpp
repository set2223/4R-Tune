#include "impl/music_player.hpp"
#include "impl/diagnostics.hpp"
#include "impl/hotkeys.hpp"
#include "impl/resume_after_sleep.hpp"
#include "sdmc/sdmc.hpp"
#include "pm/pm.hpp"
#include "impl/aud_wrapper.h"
#include "impl/source.hpp"
#include "tune_service.hpp"
#include "tune_result.hpp"

extern "C" {
u32 __nx_applet_type     = AppletType_None;
u32 __nx_fs_num_sessions = 1;

void tuneAudioStackEntry(void* top);
void tuneAudioMain(void* arg) {
    tune::impl::TuneThreadFunc(arg);
}

// TODO(TJ): calculate minimum heap
// TODO(TJ): calculate reasonable amount of heap for playlist entries.
void __libnx_initheap(void) {
    static char inner_heap[1024 * 250];
    extern char *fake_heap_start;
    extern char *fake_heap_end;

    // Configure the newlib heap.
    fake_heap_start = inner_heap;
    fake_heap_end   = inner_heap + sizeof(inner_heap);
}

void __appInit() {
    R_ABORT_UNLESS(smInitialize());
    R_ABORT_UNLESS(setsysInitialize());
    {
        SetSysFirmwareVersion version;
        R_ABORT_UNLESS(setsysGetFirmwareVersion(&version));
        hosversionSet(MAKEHOSVERSION(version.major, version.minor, version.micro));
        setsysExit();
    }

    R_ABORT_UNLESS(gpioInitialize());
    R_ABORT_UNLESS(fsInitialize());
    R_ABORT_UNLESS(audWrapperInitialize());
    R_ABORT_UNLESS(pm::Initialize());
    R_ABORT_UNLESS(sdmc::Open());
}

void __appExit(void) {
    sdmc::Close();
    pm::Exit();
    audWrapperExit();
    fsExit();
    gpioExit();
    smExit();
}

} // extern "C"

namespace {

    alignas(0x1000) u8 gpioThreadBuffer[0x1000];
    alignas(0x1000) u8 pmdmntThreadBuffer[0x1000];
    alignas(0x1000) u8 tuneThreadBuffer[0x7000];
    alignas(0x1000) u8 diagThreadBuffer[0x3000];

}

int main(int, char *[]) {
    tune::sleep::LoadConfig();
    tune::hotkeys::LoadConfig();
    R_ABORT_UNLESS(tune::impl::Initialize());

    /* Get GPIO session for the headphone jack pad. */
    GpioPadSession headphone_detect_session;
    R_ABORT_UNLESS(gpioOpenSession(&headphone_detect_session, GpioPadName(0x15)));

    ::Thread gpioThread;
    ::Thread pmdmtThread;
    ::Thread tuneThread;
    ::Thread diagThread;
    void* audioStackTop = nullptr;
    R_ABORT_UNLESS(threadCreate(&gpioThread, tune::impl::GpioThreadFunc, &headphone_detect_session, gpioThreadBuffer, sizeof(gpioThreadBuffer), 0x20, -2));
    R_ABORT_UNLESS(threadCreate(&pmdmtThread, tune::impl::PmdmntThreadFunc, nullptr, pmdmntThreadBuffer, sizeof(pmdmntThreadBuffer), 0x20, -2));
    R_ABORT_UNLESS(threadCreate(&tuneThread, tuneAudioStackEntry, &audioStackTop, tuneThreadBuffer, sizeof(tuneThreadBuffer), 0x20, -2));
    // libnx stores ThreadEntryArgs, TLS and reent above stack_sz. Reserve
    // additional space there for the libnx entry/exit and our trampoline.
    if (tuneThread.stack_sz < tune::diag::AudioStackBytes + 0x400) {
        diagAbortWithResult(tune::OutOfMemory);
    }
    tune::diag::InitializeStackWatermark(tuneThread.stack_mirror);
    audioStackTop = static_cast<u8*>(tuneThread.stack_mirror) + tune::diag::AudioStackBytes;

    const bool haveLogger = R_SUCCEEDED(tune::diag::Start(
        &diagThread, diagThreadBuffer, sizeof(diagThreadBuffer), tuneThread, gpioThread, pmdmtThread));

    R_ABORT_UNLESS(threadStart(&gpioThread));
    R_ABORT_UNLESS(threadStart(&tuneThread));

    /* Create services */
    R_ABORT_UNLESS(tune::InitializeServer());
    if (R_SUCCEEDED(tune::sleep::Start()))
        tune::hotkeys::Start();
    R_ABORT_UNLESS(threadStart(&pmdmtThread));
    tune::LoopProcess();
    tune::impl::Exit();
    tune::sleep::Stop();
    R_ABORT_UNLESS(tune::ExitServer());

    svcCancelSynchronization(gpioThread.handle);

    R_ABORT_UNLESS(threadWaitForExit(&tuneThread));
    R_ABORT_UNLESS(threadWaitForExit(&pmdmtThread));
    tune::hotkeys::Close();
    if (haveLogger && !tune::diag::Finish(&diagThread, tuneThread, sizeof(tuneThreadBuffer))) {
        // AudioOut and its decoder are stopped. An SD request may still be
        // pending in the optional logger after its bounded exit wait.
        svcExitProcess();
    }
    R_ABORT_UNLESS(threadWaitForExit(&gpioThread));
    tune::impl::Close();

    R_ABORT_UNLESS(threadClose(&gpioThread));
    R_ABORT_UNLESS(threadClose(&pmdmtThread));
    R_ABORT_UNLESS(threadClose(&tuneThread));

    /* Close gpio session. */
    gpioPadClose(&headphone_detect_session);

    return 0;
}
