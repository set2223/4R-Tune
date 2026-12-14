#include "startup_log.hpp"

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace stage1 {
namespace {

constexpr char LogPath[] = "sdmc" ":/config/sys-tune/stage2-gpu.log";
constexpr char DebugFlagPath[] = "/config/sys-tune/debug.flag";
constexpr char Prefix[] = "[sys-tune GPU] ";
std::FILE* logFile;
bool logReady;
bool smReady;
bool fsReady;
bool sdReady;
bool bufferEarly;
bool deferred;
char earlyLines[8192];
size_t earlySize;
unsigned dropped;
Mutex logMutex;

bool debugFlagPresent() {
    FsFileSystem sd{};
    const Result open = fsOpenSdCardFileSystem(&sd);
    logResult("log fsOpenSdCardFileSystem", open);
    if (R_FAILED(open))
        return false;

    FsDirEntryType type{};
    const Result probe = fsFsGetEntryType(&sd, DebugFlagPath, &type);
    fsFsClose(&sd);
    return R_SUCCEEDED(probe) && type == FsDirEntryType_File;
}

void closeLogServices() {
    if (sdReady) {
        fsdevUnmountDevice("sdmc");
        sdReady = false;
    }
    if (fsReady) {
        fsExit();
        fsReady = false;
    }
    if (smReady) {
        smExit();
        smReady = false;
    }
}

void writeLine(const char* line) {
    if (std::fputs(line, logFile) == EOF || std::fflush(logFile) == EOF) {
        constexpr char error[] = "[sys-tune GPU] SD log write failed\n";
        svcOutputDebugString(error, sizeof(error) - 1);
        std::fclose(logFile);
        logFile = nullptr;
    }
}

} // namespace

void logLine(const char* format, ...) {
    char line[320];
    constexpr size_t prefixSize = sizeof(Prefix) - 1;
    std::memcpy(line, Prefix, prefixSize);
    va_list args;
    va_start(args, format);
    std::vsnprintf(line + prefixSize, sizeof(line) - prefixSize - 1, format, args);
    va_end(args);
    const size_t length = std::strlen(line);
    line[length] = '\n';
    line[length + 1] = '\0';
    svcOutputDebugString(line, length + 1);
    mutexLock(&logMutex);
    if (logFile && !deferred) {
        writeLine(line);
    } else if (bufferEarly || (logFile && deferred)) {
        if (earlySize + length + 2 <= sizeof(earlyLines)) {
            std::memcpy(earlyLines + earlySize, line, length + 2);
            earlySize += length + 2;
        } else {
            ++dropped;
        }
    }
    mutexUnlock(&logMutex);
}

void deferSdLog(bool defer) {
    mutexLock(&logMutex);
    deferred = defer;
    if (defer) {
        mutexUnlock(&logMutex);
        return;
    }
    for (size_t offset = 0; logFile && offset < earlySize;) {
        writeLine(earlyLines + offset);
        offset += std::strlen(earlyLines + offset) + 1;
    }
    earlySize = 0;
    const unsigned count = dropped;
    dropped = 0;
    mutexUnlock(&logMutex);
    if (count)
        logLine("SD log dropped %u lines", count);
}

bool sdLogEnabled() {
    mutexLock(&logMutex);
    const bool enabled = logFile != nullptr;
    mutexUnlock(&logMutex);
    return enabled;
}

void logResult(const char* operation, Result result) {
    logLine("%s Result=0x%08X", operation, result);
}

void logAbort(Result result, const char* operation, bool recovery) {
    if (logReady) {
        logLine("__wrap_diagAbortWithResult Result=0x%08X module=%u description=%u step=%s recovery=%s",
            result, R_MODULE(result), R_DESCRIPTION(result), operation, recovery ? "yes" : "no");
        return;
    }

    // The abort hook can run before libnx has set up the C library.
    char line[] = "[sys-tune GPU] __wrap_diagAbortWithResult before __appInit Result=0x00000000\n";
    char* digits = line + sizeof(line) - 10;
    constexpr char hex[] = "0123456789ABCDEF";
    for (unsigned i = 0; i < 8; ++i)
        digits[i] = hex[(result >> (28 - 4 * i)) & 0xF];
    svcOutputDebugString(line, sizeof(line) - 1);
}

void openStartupLog() {
    logReady = true;
    bufferEarly = true;
    logLine("__appInit enter build=%s tick=%llu app=4R-Tune",
        OVERLAY_VERSION, static_cast<unsigned long long>(armGetSystemTick()));
    Result rc = smInitialize();
    logResult("log smInitialize", rc);
    if (R_SUCCEEDED(rc)) {
        smReady = true;
        rc = fsInitialize();
        logResult("log fsInitialize", rc);
        fsReady = R_SUCCEEDED(rc);
    }
    if (fsReady && debugFlagPresent()) {
        rc = fsdevMountSdmc();
        logResult("log fsdevMountSdmc", rc);
        sdReady = R_SUCCEEDED(rc);
    }
    if (sdReady) {
        logFile = std::fopen(LogPath, "a");
        if (logFile) {
            deferSdLog(false);
            logLine("log SD append %s", logFile ? "ready" : "write failed");
        } else {
            logLine("log fopen failed errno=%d", errno);
        }
    }
    bufferEarly = false;
    earlySize = 0;
    if (!logFile)
        closeLogServices();
    logLine("__appInit leave");
}

void closeStartupLog() {
    deferSdLog(false);
    logLine("__appExit enter");
    if (logFile) {
        std::fclose(logFile);
        logFile = nullptr;
    }
    closeLogServices();
}

} // namespace stage1
