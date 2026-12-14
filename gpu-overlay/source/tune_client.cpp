#include "tune_client.hpp"
#include "startup_log.hpp"
#include "mode_transaction.hpp"
#include "config_file.hpp"
#include "game_name.hpp"
#include "config_save_wire.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <optional>

#include "minIni.h"

extern "C" DseeReply overlaySaveConfig(const TuneConfigSaveV1* command);

namespace stage1 {
namespace {

constexpr u32 Api = 4;
constexpr u32 TuneModule = 420;
constexpr Result NotPlaying = MAKERESULT(TuneModule, 11);
constexpr Result OutOfRange = MAKERESULT(TuneModule, 12);
constexpr auto& ConfigPath = tune::config_file::Path;
constexpr char DseeTestPath[FS_MAX_PATH] = "/config/sys-tune/dsee_test.ini";
constexpr auto& DseeBackupPath = tune::config_file::Backup;
constexpr u64 TuneProgramId = 0x4200000000000000;
constexpr s64 ConfigLimit = tune::config_file::Limit;

u64 quarterSecond() { return armGetSystemTickFreq() / 4; }
u64 retryDelay() { return armGetSystemTickFreq() * 2; }

bool validPath(const TrackPath& path) {
    return path[0] == '/' && std::memchr(path.data(), 0, path.size());
}

bool validVolume(float volume) { return std::isfinite(volume) && volume >= 0 && volume <= 1; }
float shiftVolume(float volume, int percent) {
    return std::clamp(static_cast<int>(std::lround(volume * 100)) + percent, 0, 100) / 100.0f;
}

u64 currentGame(Result* result = nullptr) {
    u64 pid = 0;
    const Result rc = pmdmntGetApplicationProcessId(&pid);
    if (result)
        *result = rc;
    return R_SUCCEEDED(rc) ? pid : 0;
}

const char* readableConfig() {
    FsFileSystem sd{};
    if (R_FAILED(fsOpenSdCardFileSystem(&sd)))
        return nullptr;
    const char* path = ConfigPath;
    FsFile file{};
    Result open = fsFsOpenFile(&sd, ConfigPath, FsOpenMode_Read, &file);
    if (R_VALUE(open) == MAKERESULT(2, 1)) {
        open = fsFsOpenFile(&sd, DseeBackupPath, FsOpenMode_Read, &file);
        if (R_SUCCEEDED(open))
            path = DseeBackupPath;
    }
    bool ok = false;
    if (R_SUCCEEDED(open)) {
        s64 bytes = 0;
        ok = R_SUCCEEDED(fsFileGetSize(&file, &bytes)) && bytes >= 0 && bytes <= ConfigLimit;
        fsFileClose(&file);
    } else {
        // A missing config is the stock defaults. Other I/O errors disable edits.
        ok = R_MODULE(open) == 2 && R_DESCRIPTION(open) == 1;
    }
    fsFsClose(&sd);
    return ok ? path : nullptr;
}

DseeProfile savedDseeProfile(const char* path) {
    return {ini_getl("dsee", "dsee_enabled", 0, path) == 1 ? 1u : 0u,
        ini_getl("dsee", "dsee_mode", 1, path) == 0 ? 0u : 1u};
}

TestProfile testDseeProfile() {
    FsFileSystem sd{};
    if (R_FAILED(fsOpenSdCardFileSystem(&sd)))
        return TestProfile::Unreadable;
    FsFile file{};
    const auto rc = fsFsOpenFile(&sd, DseeTestPath, FsOpenMode_Read, &file);
    TestProfile test = TestProfile::Unreadable;
    if (R_SUCCEEDED(rc)) {
        char bytes[DseeTestLimit];
        s64 size = 0;
        u64 got = 0;
        if (R_SUCCEEDED(fsFileGetSize(&file, &size))) {
            if (size <= 0 || size > static_cast<s64>(sizeof(bytes))) {
                test = TestProfile::Absent;
            } else if (R_SUCCEEDED(fsFileRead(&file, 0, bytes, size, FsReadOption_None, &got)) && got == u64(size)) {
                test = validTestProfile({bytes, size_t(size)}) ? TestProfile::Override : TestProfile::Absent;
            }
        }
        fsFileClose(&file);
    } else if (R_VALUE(rc) == MAKERESULT(2, 1)) {
        test = TestProfile::Absent;
    }
    fsFsClose(&sd);
    return test;
}

bool saveConfig(u32 setting, u32 value = 0, u32 value2 = 0, const char* path = nullptr) {
    TuneConfigSaveV1 command{};
    command.version = TuneConfigSaveVersion;
    command.setting = setting;
    command.value = value;
    command.value2 = value2;
    if (path) {
        const size_t size = std::strlen(path);
        if (size >= sizeof(command.path)) return false;
        std::memcpy(command.path, path, size + 1);
    }
    return overlaySaveConfig(&command).kind == DseeReplyOk;
}

} // namespace

// libnx returns the actual FS read size. Keep minIni's line input terminated
// even for a final line without CR/LF or for a read that fills its buffer.
extern "C" bool __wrap_ini_read(char* buffer, u64 size, NxFile* file) {
    u64 bytes = 0;
    if (size < 2 || R_FAILED(fsFileRead(&file->file, file->offset, buffer, size - 1, FsReadOption_None, &bytes))) {
        file->failed = true;
        return false;
    }
    if (!bytes)
        return false;
    u64 line = 0;
    while (line < bytes && buffer[line] != '\n' && buffer[line] != '\r')
        ++line;
    if (line < bytes) {
        const char eol = buffer[line++];
        if (eol == '\r' && line < bytes && buffer[line] == '\n')
            ++line;
        bytes = line;
    }
    buffer[bytes] = '\0';
    file->offset += bytes;
    return true;
}

bool TuneClient::initialize() {
    mutexInit(&mutex_);
    ueventCreate(&wake_, true);
    s32 uiPriority = 0x31;
    svcGetThreadPriority(&uiPriority, CUR_THREAD_HANDLE);
    const Result create = threadCreate(&thread_, threadEntry, this, nullptr, 24 * 1024,
        std::min(uiPriority + 2, 0x3f), -2);
    logResult("tune worker threadCreate", create);
    if (R_FAILED(create))
        return false;
    const Result start = threadStart(&thread_);
    logResult("tune worker threadStart", start);
    if (R_FAILED(start)) {
        threadClose(&thread_);
        return false;
    }
    started_ = true;
    return true;
}

TuneClient::~TuneClient() {
    if (started_) {
        stop_.store(true, std::memory_order_release);
        ueventSignal(&wake_);
        threadWaitForExit(&thread_);
        threadClose(&thread_);
        if (sdLogEnabled())
            logLine("transport bursts=%u relative IPC=%u readbacks=%u published=%u",
                transportBursts_, transportIpc_, transportReads_, transportSnapshots_);
    }
}

void TuneClient::threadEntry(void* pointer) { static_cast<TuneClient*>(pointer)->run(); }

bool TuneClient::post(const TuneCommand& command) {
    if (!started_)
        return false;
    mutexLock(&mutex_);
    const bool accepted = queued_ < CommandCapacity;
    if (accepted) {
        commands_[write_] = command;
        if (!command.pressedAt)
            commands_[write_].pressedAt = armGetSystemTick();
        write_ = (write_ + 1) % CommandCapacity;
        ++queued_;
    }
    mutexUnlock(&mutex_);
    if (accepted)
        ueventSignal(&wake_);
    return accepted;
}

void TuneClient::requestQueue(bool visible, unsigned first, bool centered) {
    mutexLock(&mutex_);
    const bool changed = visible_ != visible || first_ != first || centered_ != centered;
    visible_ = visible;
    first_ = first;
    centered_ = centered;
    pageChanged_ |= changed;
    mutexUnlock(&mutex_);
    if (changed)
        ueventSignal(&wake_);
}

void TuneClient::view(TuneView& tune, QueuePage& queue, const char*& notice) {
    mutexLock(&mutex_);
    tune = published_;
    queue = publishedPage_;
    notice = publishedNotice_;
    publishedNotice_ = nullptr;
    mutexUnlock(&mutex_);
}

void TuneClient::publish() {
    mutexLock(&mutex_);
    published_ = state_;
    publishedPage_ = page_;
    if (notice_)
        publishedNotice_ = notice_;
    notice_ = nullptr;
    mutexUnlock(&mutex_);
}

void TuneClient::run() {
    fs_ = R_SUCCEEDED(fsInitialize());
    while (!stop_.load(std::memory_order_acquire)) {
        TuneCommand command{};
        mutexLock(&mutex_);
        const bool action = queued_ != 0;
        if (action) {
            command = commands_[read_];
            read_ = (read_ + 1) % CommandCapacity;
            --queued_;
        }
        const bool pageChanged = pageChanged_;
        pageChanged_ = false;
        mutexUnlock(&mutex_);

        if (action) {
            if (relativeStep(command.action) != RelativeStep::None)
                runTransport(command);
            else
                apply(command, armGetSystemTick());
        }
        const u64 now = armGetSystemTick();
        const bool polling = now >= nextPoll_;
        const bool config = now >= nextConfigPoll_;
        if (polling)
            refresh(now);
        if (config)
            refreshConfig();
        const bool queueMutation = action && (command.action == TuneAction::Playlist ||
            command.action == TuneAction::Clear || command.action == TuneAction::Remove ||
            command.action == TuneAction::Select || command.action == TuneAction::SelectNeighbor ||
            command.action == TuneAction::Shuffle || command.action == TuneAction::Repeat);
        if (!transportSettling_ && (action || polling || pageChanged))
            refreshQueue(pageChanged, queueMutation, now);
        if (!transportSettling_ && (action || polling || pageChanged || config))
            publish();
        if (!action)
            waitSingle(waiterForUEvent(&wake_), 25'000'000);
    }
    close();
    if (fs_)
        fsExit();
}

void TuneClient::close() {
    if (open_)
        tuneExit();
    open_ = false;
    transportSettling_ = false;
    state_.session = 0;
    state_.dsee = {};
    state_.gainAvailable = state_.resetAvailable = state_.resettingCounts = false;
    state_.resumeAvailable = false;
    state_.hotkeysAvailable = false;
    resumeUnsupported_ = hotkeysUnsupported_ = false;
    nextOptionalPoll_ = 0;
    state_.hotkeysMask = 0;
    state_.gameVolumeAvailable = false;
    resetTicket_ = 0;
    seek_ = {};
}

void TuneClient::transportError(Result rc, u64 now) {
    (void)rc;
    if (resetTicket_)
        notice_ = tr(TextId::ResetAckLost);
    close();
    state_.state = TuneState::IpcError;
    state_.dsee.availability = DseeAvailability::Transport;
    state_.playEnabled = false;
    state_.queueSize = 0;
    state_.track = {};
    transitionUntil_ = 0;
    nextPoll_ = now + retryDelay();
}

void TuneClient::updateTrack(Track sample, u64 now) {
    const auto& before = state_.track;
    const bool seeking = before.active() && seek_.generation == before.generation;
    const bool sameSource = sample.path == before.path && sample.stats.sample_rate == before.stats.sample_rate
        && sample.stats.total_frames == before.stats.total_frames;
    if (seeking && state_.queueSize && seek_.pending(now, before.generation) &&
        (!sample.active() || (sameSource && seek_.hold(now, before.generation, sample.stats.current_frame,
                                                       sample.stats.sample_rate)))) {
        nextPoll_ = now + quarterSecond() / 6;
        return;
    }
    seek_ = {};
    if (transitionUntil_ && state_.queueSize && now < transitionUntil_) {
        if (!sample.active() || (sample.path == previousTrack_.path
            && sample.stats.current_frame >= previousTrack_.stats.current_frame)) {
            if (transportSettling_)
                nextPoll_ = now + quarterSecond() / 6;
            return;
        }
    }
    const bool restarted = transportSettling_ && sample.active() && sample.path == previousTrack_.path
        && sample.stats.current_frame < previousTrack_.stats.current_frame;
    if (transportSettling_) {
        transportSettling_ = false;
        ++transportSnapshots_;
    }
    transitionUntil_ = 0;

    if (!sample.active()) {
        state_.track = {};
        return;
    }
    const bool advancedTrack = !seeking && sample.stats.current_frame < before.stats.current_frame
        && before.stats.current_frame - sample.stats.current_frame > before.stats.sample_rate;
    const bool same = sameSource && !advancedTrack && !restarted;
    sample.generation = same ? before.generation : ++generation_;
    state_.track = sample;
}

void TuneClient::refresh(u64 now) {
    if (transportSettling_)
        ++transportReads_;
    nextPoll_ = now + quarterSecond();
    if (state_.state == TuneState::WrongApi || state_.state == TuneState::Stopped) {
        nextPoll_ = now + retryDelay();
        return;
    }
    if (!open_) {
        const Result connect = tuneInitialize();
        if (R_FAILED(connect)) {
            state_.state = TuneState::Missing;
            nextPoll_ = now + retryDelay();
            return;
        }
        open_ = true;
        const Result check = tuneGetApiVersion(&state_.api);
        if (R_FAILED(check)) {
            transportError(check, now);
            return;
        }
        if (state_.api != Api) {
            close();
            state_.state = TuneState::WrongApi;
            return;
        }
        state_.session = ++session_;
        overlayHotkeysExchange(TuneMarkOverlaySession, nullptr, nullptr);
        discoverDsee();
        discoverStage4();
    } else {
        if (state_.dsee.available())
            readDsee();
        if (state_.gainAvailable)
            readGain();
        if (resetTicket_)
            readReset();
    }
    if (now >= nextOptionalPoll_) {
        nextOptionalPoll_ = now + retryDelay();
        if (!resumeUnsupported_)
            readResumeAfterSleep();
        if (!hotkeysUnsupported_)
            readHotkeyMask();
    }

    Result rc = tuneGetStatus(&state_.playEnabled);
    if (R_SUCCEEDED(rc)) rc = tuneGetVolume(&state_.musicVolume);
    if (R_SUCCEEDED(rc)) rc = tuneGetTitleVolume(&state_.gameVolume);
    if (R_SUCCEEDED(rc)) rc = tuneGetDefaultTitleVolume(&state_.defaultVolume);
    if (R_SUCCEEDED(rc)) rc = tuneGetRepeatMode(&state_.repeat);
    if (R_SUCCEEDED(rc)) rc = tuneGetShuffleMode(&state_.shuffle);
    if (R_SUCCEEDED(rc)) rc = tuneGetPlaylistSize(&state_.queueSize);
    if (R_FAILED(rc) || !validVolume(state_.musicVolume) || !validVolume(state_.gameVolume)
        || !validVolume(state_.defaultVolume) || state_.repeat >= TuneRepeatMode_Count
        || state_.shuffle >= TuneShuffleMode_Count || state_.queueSize > QueueLimit) {
        transportError(rc, now);
        return;
    }
    refreshGameName(now);

    Track track{};
    if (state_.queueSize) {
        rc = tuneGetCurrentQueueItem(track.path.data(), track.path.size(), &track.stats);
        if (rc == NotPlaying) {
            track = {};
        } else if (R_FAILED(rc)) {
            if (state_.track.active() && seek_.pending(now, state_.track.generation)) {
                nextPoll_ = now + quarterSecond() / 6;
                return;
            }
            transportError(rc, now);
            return;
        } else if (!validPath(track.path)) {
            track = {};
        } else if (!state_.dsee.available()
            && (track.path != state_.track.path || track.stats.sample_rate != state_.track.stats.sample_rate)) {
            // Command 32 resolves the path and reads the decoder under separate server operations.
            Track confirm{};
            rc = tuneGetCurrentQueueItem(confirm.path.data(), confirm.path.size(), &confirm.stats);
            if (R_FAILED(rc) || confirm.path != track.path ||
                confirm.stats.sample_rate != track.stats.sample_rate || confirm.stats.total_frames != track.stats.total_frames) {
                nextPoll_ = now + quarterSecond() / 4;
                state_.state = TuneState::Ready;
                return;
            }
            track = confirm;
        }
    }
    updateTrack(track, now);
    state_.state = TuneState::Ready;
}

namespace {

TuneClient::GameTitle lookupGameTitle(u64 game, Result gameResult, u64 now) {
    logLine("game title pmdmntGetApplicationProcessId Result=0x%08X PID=0x%llX",
        gameResult, static_cast<unsigned long long>(game));
    TuneClient::GameTitle title{.pid = game, .nextPoll = now + retryDelay()};
    if (game)
        readGameName(game, title.name.data(), title.name.size());
    return title;
}

} // namespace

TuneClient::GameTitle TuneClient::initialGameTitle(u64 now) {
    Result gameResult = 0;
    const u64 game = currentGame(&gameResult);
    return lookupGameTitle(game, gameResult, now);
}

void TuneClient::seedGameTitle(const GameTitle& title) {
    state_.gameName = title.name;
    state_.gameVolumeAvailable = title.pid != 0;
    gamePid_ = title.pid;
    nextGameNamePoll_ = title.nextPoll;
}

void TuneClient::refreshGameName(u64 now) {
    Result gameResult = 0;
    const u64 game = currentGame(&gameResult);
    if (game == gamePid_ && nextGameNamePoll_ && (!game || state_.gameName[0] || now < nextGameNamePoll_))
        return;
    seedGameTitle(lookupGameTitle(game, gameResult, now));
}

void TuneClient::runTransport(const TuneCommand& first) {
    state_.transportDone = first.pressedAt;
    if (!state_.ready() || state_.session != first.session || !state_.queueSize)
        return;

    const u64 frequency = armGetSystemTickFreq();
    const TransportWindow window({relativeStep(first.action), first.session, first.pressedAt}, frequency);
    const auto send = [&](RelativeStep step) {
        ++transportIpc_;
        const Result rc = step == RelativeStep::Next ? tuneNext() : tunePrev();
        // Both accepted servers execute 3/4 before returning the generic
        // result. Retrying that result would move the cursor a second time.
        if (R_SUCCEEDED(rc) || R_VALUE(rc) == DseeUnknownCommand)
            return true;
        notice_ = tr(TextId::TransitionFailed);
        if (R_MODULE(rc) != TuneModule)
            transportError(rc, armGetSystemTick());
        return false;
    };

    ++transportBursts_;
    bool moved = send(relativeStep(first.action));
    std::array<RelativeStep, CommandCapacity> tail{};
    unsigned count = 0;
    while (state_.ready() && !stop_.load(std::memory_order_acquire)) {
        const u64 now = armGetSystemTick();
        mutexLock(&mutex_);
        count = 0;
        for (; count < queued_; ++count) {
            const auto& command = commands_[(read_ + count) % CommandCapacity];
            if (!window.includes({relativeStep(command.action), command.session, command.pressedAt}))
                break;
        }
        const bool flush = now >= window.until || count != queued_ || count == CommandCapacity;
        if (flush) {
            for (unsigned i = 0; i < count; ++i) {
                const auto& command = commands_[read_];
                tail[i] = relativeStep(command.action);
                state_.transportDone = command.pressedAt;
                read_ = (read_ + 1) % CommandCapacity;
            }
            queued_ -= count;
        }
        mutexUnlock(&mutex_);
        if (flush)
            break;
        count = 0;
        const u64 waitNs = (window.until - now) * 1'000'000'000 / frequency;
        waitSingle(waiterForUEvent(&wake_), waitNs);
    }
    for (unsigned i = 0; i < count && state_.ready() && !stop_.load(std::memory_order_acquire); ++i)
        moved |= send(tail[i]);

    if (state_.ready()) {
        const u64 now = armGetSystemTick();
        if (moved) {
            seek_ = {};
            previousTrack_ = state_.track;
            transitionUntil_ = now + frequency / 2;
            transportSettling_ = true;
        }
        nextPoll_ = now;
    }
}

bool TuneClient::readDsee() {
    DseeStatusV1 status{};
    const DseeReply reply = overlayDseeExchange(nullptr, &status);
    auto& dsee = state_.dsee;
    if (reply.kind != DseeReplyOk || !validDseeStatus(status)) {
        dsee = {};
        dsee.availability = dseeFailure(reply);
        logLine("DSEE 60 unavailable kind=%u code=0x%08X state=%u",
            unsigned(reply.kind), reply.result, unsigned(dsee.availability));
        return false;
    }
    if (!dsee.available() || status.requested_enabled
        || status.requested_mode != dsee.status.requested_mode || status.requested_enabled != dsee.status.requested_enabled)
        dsee.mode = status.requested_mode;
    dsee.status = status;
    dsee.availability = DseeAvailability::Supported;
    return true;
}

void TuneClient::discoverDsee() {
    state_.dsee = {};
    if (!readDsee())
        return;
    auto& dsee = state_.dsee;
    u64 pid = 0;
    if (R_FAILED(pmdmntGetProcessId(&pid, TuneProgramId)))
        pid = 0;
    const bool first = !pid || profilePid_ != pid;
    profilePid_ = pid;
    const auto* path = fs_ ? readableConfig() : nullptr;
    const auto profile = path ? savedDseeProfile(path) : DseeProfile{};
    const auto test = fs_ && !dsee.status.requested_enabled ? testDseeProfile() : TestProfile::Unreadable;
    if (!dsee.status.requested_enabled && test != TestProfile::Override)
        dsee.mode = preferredMode(dsee.status, profile.mode);
    logLine("DSEE 60 mask=%u enabled=%u mode=%u effective=%u/%u first=%u test=%u",
        dsee.status.supported_modes, dsee.status.requested_enabled, dsee.status.requested_mode,
        dsee.status.effective_state, dsee.status.effective_mode, first, unsigned(test));
    if (first && path && shouldRestoreDsee(dsee.status, profile, test))
        changeDsee(profile, false);
}

bool TuneClient::readResumeAfterSleep() {
    u8 enabled = 0xff;
    const auto reply = overlayResumeAfterSleepExchange(&enabled, nullptr);
    resumeUnsupported_ = reply.kind == DseeReplyService && R_VALUE(reply.result) == DseeUnknownCommand;
    state_.resumeAvailable = reply.kind == DseeReplyOk && enabled <= 1;
    if (state_.resumeAvailable)
        state_.resumeEnabled = enabled != 0;
    return state_.resumeAvailable;
}

void TuneClient::toggleResumeAfterSleep() {
    if (!state_.resumeAvailable)
        return;
    const u8 enabled = !state_.resumeEnabled;
    const auto reply = overlayResumeAfterSleepExchange(nullptr, &enabled);
    if (!readResumeAfterSleep() || reply.kind != DseeReplyOk || state_.resumeEnabled != bool(enabled))
        notice_ = tr(TextId::ResumeSaveFailed);
}

bool TuneClient::readHotkeyMask() {
    u8 mask = 0xff;
    const auto reply = overlayHotkeysExchange(TuneGetHotkeyMask, &mask, nullptr);
    hotkeysUnsupported_ = reply.kind == DseeReplyService && R_VALUE(reply.result) == DseeUnknownCommand;
    state_.hotkeysAvailable = reply.kind == DseeReplyOk && !(mask & ~TuneHotkeyMask);
    if (state_.hotkeysAvailable)
        state_.hotkeysMask = mask;
    return state_.hotkeysAvailable;
}

void TuneClient::toggleHotkey(unsigned bit) {
    if (!state_.hotkeysAvailable || !std::has_single_bit(bit) || (bit & ~TuneHotkeyMask) || !readHotkeyMask())
        return;
    const u8 mask = state_.hotkeysMask ^ bit;
    const auto reply = overlayHotkeysExchange(TuneSetHotkeyMask, nullptr, &mask);
    if (reply.kind == DseeReplyService && R_VALUE(reply.result) == DseeUnknownCommand) {
        hotkeysUnsupported_ = true;
        state_.hotkeysAvailable = false;
        return;
    }
    if (!readHotkeyMask() || reply.kind != DseeReplyOk || state_.hotkeysMask != mask)
        notice_ = tr(TextId::HotkeysSaveFailed);
}

bool TuneClient::readGain() {
    TuneGainCompV1 gain{};
    const auto reply = overlayStage4Exchange(TuneGetGainCompV1, nullptr, &gain, sizeof(gain));
    state_.gainAvailable = validGain(reply, gain);
    if (state_.gainAvailable)
        state_.gainEnabled = gain.enabled;
    return state_.gainAvailable;
}

void TuneClient::changeGain(bool enabled, bool persist) {
    if (!state_.gainAvailable)
        return;
    const TuneGainCompV1 gain{TuneStage4Version, enabled};
    const auto reply = overlayStage4Exchange(TuneSetGainCompV1, &gain, nullptr, 0);
    const bool confirmed = readGain() && reply.kind == DseeReplyOk && state_.gainEnabled == enabled;
    if (persist) {
        if (!confirmed)
            notice_ = tr(TextId::GainSaveFailed);
        else if (!saveConfig(TuneConfigDseeGain, enabled))
            notice_ = tr(TextId::GainUntilRestart);
    }
}

void TuneClient::discoverStage4() {
    if (readGain()) {
        u64 pid = 0;
        if (R_FAILED(pmdmntGetProcessId(&pid, TuneProgramId)))
            pid = 0;
        const auto* path = (!pid || gainProfilePid_ != pid) && fs_ ? readableConfig() : nullptr;
        if (path) {
            const long saved = ini_getl("dsee", "dsee_gain_comp", -1, path);
            if ((saved == 0 || saved == 1) && bool(saved) != state_.gainEnabled)
                changeGain(saved, false);
            if (state_.gainAvailable && (saved < 0 || saved > 1 || bool(saved) == state_.gainEnabled))
                gainProfilePid_ = pid;
        }
    }
    TunePlaycountResetV1 reset{};
    const auto reply = overlayStage4Exchange(TuneGetPlaycountResetV1, nullptr, &reset, sizeof(reset));
    state_.resetAvailable = validReset(reply, reset);
}

void TuneClient::requestCountsReset() {
    if (!state_.resetAvailable || resetTicket_)
        return;
    u32 ticket = 0;
    const auto reply = overlayStage4Exchange(TuneRequestPlaycountResetV1, nullptr, &ticket, sizeof(ticket));
    if (reply.kind != DseeReplyOk || !ticket) {
        notice_ = tr(TextId::ResetRejected);
        return;
    }
    resetTicket_ = ticket;
    resetUntil_ = armGetSystemTick() + armGetSystemTickFreq() * 10;
    state_.resettingCounts = true;
}

void TuneClient::readReset() {
    TunePlaycountResetV1 reset{};
    const auto reply = overlayStage4Exchange(TuneGetPlaycountResetV1, nullptr, &reset, sizeof(reset));
    if (validReset(reply, reset) && reset.ticket == resetTicket_) {
        if (reset.phase == TuneResetPending && armGetSystemTick() < resetUntil_)
            return;
        if (reset.phase == TuneResetDone)
            ++state_.countsRevision; // UI confirms by reopening the list.
        else
            notice_ = reset.phase == TuneResetFailed ? tr(TextId::ResetSdError) : tr(TextId::ResetUnconfirmed);
    } else {
        notice_ = tr(TextId::ResetUnconfirmed);
    }
    resetTicket_ = 0;
    state_.resettingCounts = false;
}

void TuneClient::changeDsee(DseeProfile profile, bool persist) {
    auto& dsee = state_.dsee;
    if (!dsee.available() || !supportsDseeMode(dsee.status, profile.mode))
        return;
    const DseeSetV1 command{1, profile.enabled, profile.mode, 0};
    const auto reply = overlayDseeExchange(&command, nullptr);
    logLine("DSEE 61 enabled=%u mode=%u explicit=%u reply=%u code=0x%08X",
        command.enabled, command.mode, persist, unsigned(reply.kind), reply.result);
    if (reply.kind != DseeReplyOk) {
        dsee = {};
        dsee.availability = dseeFailure(reply);
        if (persist)
            notice_ = tr(TextId::DseeApplyFailed);
        return;
    }
    dsee.mode = command.mode;
    const bool confirmed = readDsee() && dsee.status.requested_enabled == command.enabled
        && dsee.status.requested_mode == command.mode;
    if (persist) {
        const bool saved = saveConfig(TuneConfigDseeProfile, profile.enabled, profile.mode);
        if (!confirmed)
            notice_ = saved ? tr(TextId::DseeSavedCheckStatus) : tr(TextId::DseeNoSaveOrStatus);
        else if (!saved)
            notice_ = tr(TextId::DseeUntilRestart);
    }
}

void TuneClient::applyDsee(const TuneCommand& command) {
    if (!state_.dsee.available() || !readDsee()) {
        notice_ = tr(TextId::DseeUnavailable);
        return;
    }
    auto& dsee = state_.dsee;
    const bool toggle = command.action == TuneAction::DseeToggle;
    const unsigned enabled = toggle ? !dsee.status.requested_enabled : dsee.status.requested_enabled;
    const unsigned mode = toggle ? dsee.mode : command.value < 0 ? 1 - dsee.mode : unsigned(command.value);
    if (supportsDseeMode(dsee.status, mode) && (toggle || mode != dsee.mode || mode != dsee.status.requested_mode))
        changeDsee({enabled, mode}, true);
}

bool TuneClient::readWindow(QueuePage& out) {
    // Commands 31 and 35 share the active order. Command 32 exposes the
    // path but no position or stable queue revision, even on Stage 4.
    const auto readState = [&](u32& size, TuneShuffleMode& shuffle, TuneRepeatMode& repeat, Track& track) {
        if (R_FAILED(tuneGetPlaylistSize(&size)) || size > QueueLimit ||
            R_FAILED(tuneGetShuffleMode(&shuffle)) || shuffle >= TuneShuffleMode_Count ||
            R_FAILED(tuneGetRepeatMode(&repeat)) || repeat >= TuneRepeatMode_Count)
            return false;
        if (!size)
            return true;
        const Result rc = tuneGetCurrentQueueItem(track.path.data(), track.path.size(), &track.stats);
        return (rc == NotPlaying) || (R_SUCCEEDED(rc) && validPath(track.path));
    };
    Track current{}, confirm{};
    if (!readState(out.size, out.shuffle, out.repeat, current) || current.path != state_.track.path)
        return false;

    QueueOrder order;
    for (unsigned i = 0; i < out.size; ++i) {
        TrackPath path{};
        if (stop_.load(std::memory_order_relaxed) ||
            R_FAILED(tuneGetPlaylistItem(i, path.data(), path.size())) || !validPath(path))
            return false;
        order.add(path.data(), current.path.data());
    }
    out.window = neighbors(out.size, order.current(), out.repeat == TuneRepeatMode_All);
    for (unsigned i = 0; i < out.window.count; ++i) {
        auto& path = out.paths[i];
        if (R_FAILED(tuneGetPlaylistItem(out.window.indices[i], path.data(), path.size())) || !validPath(path))
            return false;
    }
    u32 size = 0;
    TuneShuffleMode shuffle{};
    TuneRepeatMode repeat{};
    if (!readState(size, shuffle, repeat, confirm) || size != out.size || shuffle != out.shuffle ||
        repeat != out.repeat || confirm.path != current.path)
        return false;

    out.count = out.window.count;
    out.signature = order.signature;
    out.track = state_.track.generation;
    out.session = state_.session;
    out.centered = true;
    return true;
}

void TuneClient::refreshQueue(bool changed, bool mutation, u64 now) {
    mutexLock(&mutex_);
    const unsigned first = first_;
    const bool visible = visible_;
    const bool centered = centered_;
    mutexUnlock(&mutex_);
    if (centered && visible && state_.ready()) {
        if (!changed && !mutation && now < nextQueuePoll_ &&
            (page_.centered ? page_.track == state_.track.generation &&
                page_.size == state_.queueSize && page_.session == state_.session &&
                page_.shuffle == state_.shuffle && page_.repeat == state_.repeat : true))
            return;
        nextQueuePoll_ = now + quarterSecond() * 8;
        QueuePage next{};
        if (!readWindow(next)) {
            page_ = {};
            nextQueuePoll_ = now + quarterSecond();
            return;
        }
        if (page_.centered && next.signature == page_.signature && next.track == page_.track &&
            next.session == page_.session && next.shuffle == page_.shuffle && next.repeat == page_.repeat &&
            next.paths == page_.paths)
            next.version = page_.version;
        else
            next.version = ++queueVersion_;
        page_ = next;
        return;
    }
    page_ = {};
    page_.first = first;
    if (!visible || !state_.ready() || first >= state_.queueSize)
        return;

    page_.count = std::min(QueueRows, state_.queueSize - first);
    for (unsigned i = 0; i < page_.count && !stop_.load(std::memory_order_relaxed); ++i) {
        auto& path = page_.paths[i];
        const Result rc = tuneGetPlaylistItem(first + i, path.data(), path.size());
        if (rc == OutOfRange || R_FAILED(rc) || !validPath(path))
            path = {};
    }
}

void TuneClient::refreshConfig() {
    nextConfigPoll_ = armGetSystemTick() + retryDelay();
    const auto* path = fs_ ? readableConfig() : nullptr;
    state_.configAvailable = path != nullptr;
    if (!path)
        return;
    state_.background = ini_getbool("title", "default", 1, path);
    state_.startup.fill(0);
    ini_gets("config", "load_path", "", state_.startup.data(), state_.startup.size(), path);
    if (!validPath(state_.startup))
        state_.startup = {};
}

bool TuneClient::sameQueueItem(unsigned index, const TrackPath& expected) const {
    u32 count = 0;
    TrackPath path{};
    return validPath(expected) && R_SUCCEEDED(tuneGetPlaylistSize(&count)) && index < count
        && R_SUCCEEDED(tuneGetPlaylistItem(index, path.data(), path.size())) && path == expected;
}

bool TuneClient::alignShuffleCursor(unsigned count, bool& restarted) {
    Track current{};
    const auto rc = tuneGetCurrentQueueItem(current.path.data(), current.path.size(), &current.stats);
    if (rc == NotPlaying)
        return true;
    if (R_FAILED(rc) || !validPath(current.path))
        return false;
    bool enabled = false;
    if (R_FAILED(tuneGetStatus(&enabled)))
        return false;
    for (unsigned i = 0; i < count; ++i) {
        TrackPath path{};
        if (R_FAILED(tuneGetPlaylistItem(i, path.data(), path.size())))
            return false;
        if (path != current.path)
            continue;
        Track latest{};
        if (!sameQueueItem(i, path)
            || R_FAILED(tuneGetCurrentQueueItem(latest.path.data(), latest.path.size(), &latest.stats))
            || latest.path != path || R_FAILED(tuneSelect(i)))
            return false;
        restarted = true;
        return enabled || R_SUCCEEDED(tunePause());
    }
    return false;
}

void TuneClient::apply(const TuneCommand& command, u64 now) {
    switch (command.action) {
    case TuneAction::Playlist:
        runPlaylist(now);
        return;
    case TuneAction::ToggleBackground:
    case TuneAction::SetStartup:
    case TuneAction::ClearStartup: {
        if (!state_.ready() || command.session != state_.session) {
            notice_ = tr(TextId::TuneUnavailable);
            return;
        }
        const bool valid = command.action != TuneAction::SetStartup ||
            (validPath(command.path) && !std::strpbrk(command.path.data(), "\r\n"));
        bool saved = valid && saveConfig(
            command.action == TuneAction::ToggleBackground ? TuneConfigToggleBackground : TuneConfigStartup,
            0, 0, command.action == TuneAction::SetStartup ? command.path.data() : nullptr);
        refreshConfig();
        if (saved && command.action == TuneAction::SetStartup)
            saved = state_.startup == command.path;
        if (saved && command.action == TuneAction::ClearStartup)
            saved = state_.startup[0] == 0;
        notice_ = saved ? tr(TextId::SettingSaved) : tr(TextId::SettingSaveFailed);
        return;
    }
    default:
        break;
    }

    if (!state_.ready() || command.session != state_.session) {
        notice_ = tr(TextId::TuneUnavailable);
        return;
    }

    Result rc = 0;
    bool transition = false;
    bool cursorAligned = true;
    long confirmedMode = -1;
    switch (command.action) {
    case TuneAction::DseeToggle:
    case TuneAction::DseeMode:
        applyDsee(command);
        return;
    case TuneAction::DseeGain:
        changeGain(!state_.gainEnabled, true);
        return;
    case TuneAction::ResetPlaycounts:
        requestCountsReset();
        return;
    case TuneAction::ToggleResumeAfterSleep:
        toggleResumeAfterSleep();
        return;
    case TuneAction::ToggleHotkey:
        toggleHotkey(static_cast<unsigned>(command.value));
        return;
    case TuneAction::Toggle:
        rc = state_.playEnabled ? tunePause() : tunePlay();
        break;
    case TuneAction::Clear:
        if (!state_.queueSize)
            return;
        rc = tuneClearQueue();
        transition = true;
        break;
    case TuneAction::Repeat:
    case TuneAction::Shuffle: {
        ModeResult result;
        u32 shuffleQueue = 0;
        if (command.action == TuneAction::Repeat) {
            result = cycleMode(state_.repeat, TuneRepeatMode_Count,
                [&](TuneRepeatMode& value) { rc = tuneGetRepeatMode(&value); return R_SUCCEEDED(rc); },
                [&](TuneRepeatMode value) { rc = tuneSetRepeatMode(value); return R_SUCCEEDED(rc); });
        } else {
            const bool seamless = state_.dsee.available();
            if (!seamless) {
                rc = tuneGetPlaylistSize(&shuffleQueue);
                if (R_FAILED(rc) || shuffleQueue > QueueLimit) {
                    notice_ = tr(TextId::QueueCheckFailed);
                    refresh(now);
                    return;
                }
                if (shuffleNeedsConfirmation(seamless, shuffleQueue) && command.value != 1) {
                    notice_ = tr(TextId::QueueConfirmShuffle);
                    refresh(now);
                    return;
                }
            }
            result = cycleMode(state_.shuffle, TuneShuffleMode_Count,
                [&](TuneShuffleMode& value) { rc = tuneGetShuffleMode(&value); return R_SUCCEEDED(rc); },
                [&](TuneShuffleMode value) { rc = tuneSetShuffleMode(value); return R_SUCCEEDED(rc); });
            if (seamless && result == ModeResult::Confirmed) {
                logLine("shuffle 3A readback=%u queue=%u", unsigned(state_.shuffle), state_.queueSize);
                if (!saveConfig(TuneConfigShuffle, state_.shuffle))
                    notice_ = tr(TextId::ShuffleUntilRestart);
                return;
            }
        }
        if (result != ModeResult::Confirmed) {
            notice_ = tr(TextId::ModeUnconfirmed);
            if (R_FAILED(rc) && R_MODULE(rc) != TuneModule) {
                transportError(rc, now);
                return;
            }
            refresh(now);
            return;
        }
        confirmedMode = command.action == TuneAction::Repeat ? unsigned(state_.repeat) : unsigned(state_.shuffle);
        if (shuffleQueue > 1)
            cursorAligned = alignShuffleCursor(shuffleQueue, transition);
        if (command.action == TuneAction::Shuffle)
            logLine("shuffle readback=%ld queue=%u aligned=%u restarted=%u",
                confirmedMode, shuffleQueue, cursorAligned, transition);
        break;
    }
    case TuneAction::Seek:
    case TuneAction::SeekTo: {
        if (transportSettling_) {
            notice_ = tr(TextId::WaitForTrack);
            return;
        }
        const auto& track = state_.track;
        const auto& stats = track.stats;
        if (!track.active() || command.generation != track.generation || !stats.sample_rate || !stats.total_frames)
            return;
        Track check{};
        const Result sample = tuneGetCurrentQueueItem(check.path.data(), check.path.size(), &check.stats);
        const bool preview = seek_.pending(now, track.generation);
        if (R_SUCCEEDED(sample)) {
            if (check.path != track.path || check.stats.sample_rate != stats.sample_rate ||
                check.stats.total_frames != stats.total_frames)
                return;
        } else {
            return;
        }
        const u32 base = preview && seek_.hold(now, track.generation, check.stats.current_frame, stats.sample_rate)
            ? stats.current_frame : check.stats.current_frame;
        const u32 target = command.action == TuneAction::SeekTo
            ? static_cast<u32>(u64(stats.total_frames - 1) * std::clamp(command.value, 0, 65535) / 65535)
            : seekFrame(base, stats.sample_rate, stats.total_frames, command.value);
        rc = tuneSeek(target);
        if (command.action == TuneAction::SeekTo && sdLogEnabled())
            logLine("touch Seek generation=%llu target=%u total=%u Result=0x%08X",
                static_cast<unsigned long long>(track.generation), target, stats.total_frames, rc);
        if (R_SUCCEEDED(rc) || R_VALUE(rc) == DseeUnknownCommand) {
            rc = 0;
            seek_ = {track.generation, now + quarterSecond() * 3, target};
            state_.track.stats.current_frame = target;
        }
        break;
    }
    case TuneAction::MusicVolume: {
        const float level = shiftVolume(state_.musicVolume, command.value);
        if (std::abs(level - state_.musicVolume) < 0.0001f)
            return;
        rc = tuneSetVolume(level);
        break;
    }
    case TuneAction::GameVolume:
        if (!state_.gameVolumeAvailable || !currentGame())
            return;
        rc = tuneSetTitleVolume(shiftVolume(state_.gameVolume, command.value));
        break;
    case TuneAction::DefaultVolume: {
        const float level = shiftVolume(state_.defaultVolume, command.value);
        if (std::abs(level - state_.defaultVolume) < 0.0001f)
            return;
        rc = tuneSetDefaultTitleVolume(level);
        break;
    }
    case TuneAction::SetMusicVolume:
        rc = tuneSetVolume(std::clamp(command.value, 0, 100) / 100.0f);
        break;
    case TuneAction::SetGameVolume:
        if (!state_.gameVolumeAvailable || !currentGame())
            return;
        rc = tuneSetTitleVolume(std::clamp(command.value, 0, 100) / 100.0f);
        break;
    case TuneAction::SetDefaultVolume:
        rc = tuneSetDefaultTitleVolume(std::clamp(command.value, 0, 100) / 100.0f);
        break;
    case TuneAction::SelectNeighbor: {
        QueuePage check{};
        const unsigned row = static_cast<unsigned>(command.value);
        if (!page_.centered || command.generation != page_.version || row >= page_.count ||
            !readWindow(check) || check.signature != page_.signature || check.size != page_.size ||
            check.track != page_.track || check.session != page_.session || check.shuffle != page_.shuffle ||
            check.repeat != page_.repeat || check.window.current != page_.window.current ||
            check.window.indices != page_.window.indices || check.paths != page_.paths ||
            command.path != check.paths[row]) {
            notice_ = tr(TextId::QueueChanged);
            refresh(now);
            return;
        }
        const unsigned index = check.window.indices[row];
        if (!sameQueueItem(index, command.path)) {
            notice_ = tr(TextId::QueueChanged);
            refresh(now);
            return;
        }
        rc = tuneSelect(index);
        transition = true;
        logLine("drawer Select version=%llu row=%u index=%u Result=0x%08X",
            static_cast<unsigned long long>(page_.version), row, index, rc);
        break;
    }
    case TuneAction::Select:
    case TuneAction::Remove:
        if (command.value < 0 || !sameQueueItem(command.value, command.path)) {
            notice_ = tr(TextId::QueueChanged);
            refresh(now);
            return;
        }
        rc = command.action == TuneAction::Select ? tuneSelect(command.value) : tuneRemove(command.value);
        transition = command.action == TuneAction::Select || state_.track.path == command.path;
        break;
    case TuneAction::Quit:
        rc = tuneQuit();
        if (R_SUCCEEDED(rc)) {
            close();
            state_.state = TuneState::Stopped;
            state_.track = {};
            state_.queueSize = 0;
            state_.playEnabled = false;
            notice_ = tr(TextId::ServiceStopped);
            return;
        }
        break;
    default:
        return;
    }

    if (R_FAILED(rc)) {
        notice_ = tr(TextId::CommandFailed);
        if (R_MODULE(rc) != TuneModule) {
            transportError(rc, now);
            return;
        }
    } else if (transition) {
        seek_ = {};
        previousTrack_ = state_.track;
        state_.track = {};
        transitionUntil_ = now + quarterSecond() * 2;
    }
    refresh(now);
    if (R_SUCCEEDED(rc) && state_.ready() && confirmedMode >= 0) {
        const bool repeat = command.action == TuneAction::Repeat;
        const u32 setting = repeat ? TuneConfigRepeat : TuneConfigShuffle;
        const long value = confirmedMode;
        const long latest = repeat ? unsigned(state_.repeat) : unsigned(state_.shuffle);
        if (latest != value) {
            notice_ = tr(TextId::ModeChanged);
            return;
        }
        if (!saveConfig(setting, value))
            notice_ = tr(TextId::ModeUntilRestart);
        if (!cursorAligned)
            notice_ = tr(TextId::CheckCurrentTrack);
    }
}

} // namespace stage1
