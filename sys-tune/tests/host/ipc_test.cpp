#include "tune_service.hpp"
#include "impl/music_player.hpp"
#include "impl/playback_state.hpp"
#include "impl/playcount_worker.hpp"
#include "impl/hotkeys.hpp"
#include "impl/diagnostics.hpp"
#include "dsee/dsee_control.hpp"
#include "ipc_cmd.h"
#include "sleep_wire.h"
#include "config_save_wire.h"
#include <nxExt.h>

#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
using namespace tune;
using namespace tune::impl;
using namespace tune::dsee;

alignas(16) u8 tls[256];
HipcMetadata request_meta, reply_meta;
HipcBufferDescriptor send[2], receive;
bool pending;
bool peer_disconnected;
bool sleep_available = true, sleep_worker_ready = true, sleep_enabled = false;
size_t data_offset;
PlaybackState player;
float volume = .5f, title_volume = .75f, default_volume = 1.f;

const auto* response() {
    return static_cast<const IpcServerRawHeader*>(cmifGetAlignedDataStart(reinterpret_cast<u32*>(tls + 8), tls));
}

void call(u32 command, const void* data = nullptr, size_t bytes = 0, HipcMetadata meta = {}) {
    request_meta = meta;
    request_meta.type = CmifCommandType_Request;
    request_meta.num_data_words = request_meta.num_data_words ? request_meta.num_data_words : (32 + bytes + 3) / 4;
    data_offset = 8 + 12 * (meta.num_send_buffers + meta.num_recv_buffers + meta.num_exch_buffers);
    std::memset(tls, 0xCD, sizeof(tls));
    const IpcServerRawHeader header{CMIF_IN_HEADER_MAGIC, {.cmdId = command}};
    auto* ptr = static_cast<u8*>(cmifGetAlignedDataStart(reinterpret_cast<u32*>(tls + data_offset), tls));
    std::memcpy(ptr, &header, sizeof(header));
    if (bytes) {
        std::memcpy(ptr + sizeof(header), data, bytes);
    }
    pending = true;
    reply_meta = {};
    tune::LoopProcess();
    assert(!pending && reply_meta.type == CmifCommandType_Request);
    assert(response()->magic == CMIF_OUT_HEADER_MAGIC);
}

void check_reply(Result result, size_t payload) {
    assert(response()->result == result);
    assert(reply_meta.num_data_words == (32 + payload) / 4);
    assert(reply_meta.num_send_buffers == 0 && reply_meta.num_recv_buffers == 0 &&
           reply_meta.num_copy_handles == 0 && reply_meta.num_move_handles == 0);
}

template<class T>
T value() {
    T result;
    std::memcpy(&result, response() + 1, sizeof(T));
    return result;
}

void check_new_commands() {
    call(GetDseeV1);
    check_reply(0, 24);
    auto state = value<StatusV1>();
    assert(state.version == 1 && state.supported_modes == 3 && state.requested_enabled == 0 &&
           state.effective_state == 0 && state.effective_mode == UINT32_MAX);

    HipcMetadata meta{};
    meta.num_send_buffers = 1;
    u8 unaligned[17];
    const auto set = [&](SetCommandV1 cmd, size_t size, HipcMetadata shape = {.num_send_buffers = 1}, u32 mode = 0) {
        std::memcpy(unaligned + 1, &cmd, sizeof(cmd));
        send[0] = {unaligned + 1, size, mode};
        call(SetDseeV1, nullptr, 0, shape);
    };
    constexpr SetCommandV1 valid{1, 1, 1, 0};
    set(valid, 16);
    check_reply(0, 0);
    call(GetDseeV1);
    check_reply(0, 24);
    state = value<StatusV1>();
    assert(state.requested_enabled == 1 && state.requested_mode == 1 && state.effective_state == 0);
    PublishEffective({DseeActive, DseeMode_Heq});
    call(GetDseeV1);
    state = value<StatusV1>();
    assert(state.effective_state == 1 && state.effective_mode == 0 && state.requested_mode == 1);

    for (auto err : {SetCommandV1{2, 0, 0, 0}, SetCommandV1{1, 2, 0, 0},
                     SetCommandV1{1, 0, 2, 0}, SetCommandV1{1, 0, 0, 1}}) {
        set(err, 16);
        check_reply(InvalidArgument, 0);
    }
    for (size_t size : {0, 15, 17, 32}) {
        set(valid, size);
        check_reply(InvalidArgument, 0);
    }
    set(valid, 16, meta, 1);
    check_reply(InvalidArgument, 0);
    for (u32 HipcMetadata::* field : {&HipcMetadata::num_send_statics, &HipcMetadata::num_recv_buffers,
                                    &HipcMetadata::num_exch_buffers, &HipcMetadata::num_recv_statics,
                                    &HipcMetadata::send_pid, &HipcMetadata::num_copy_handles, &HipcMetadata::num_move_handles}) {
        meta.*field = 1;
        set(valid, 16, meta);
        check_reply(InvalidArgument, 0);
        HipcMetadata get = meta;
        get.num_send_buffers = 0;
        call(GetDseeV1, nullptr, 0, get);
        check_reply(InvalidArgument, 0);
        meta.*field = 0;
    }
    meta.num_data_words = 9;
    set(valid, 16, meta);
    check_reply(InvalidArgument, 0);
    call(GetDseeV1, nullptr, 0, HipcMetadata{.num_data_words = 9});
    check_reply(InvalidArgument, 0);
    for (u32 n : {0, 2}) {
        set(valid, 16, HipcMetadata{.num_send_buffers = n});
        check_reply(InvalidArgument, 0);
    }
    send[0] = {nullptr, 16, 0};
    call(SetDseeV1, nullptr, 0, HipcMetadata{.num_send_buffers = 1});
    check_reply(InvalidArgument, 0);
    call(GetDseeV1);
    state = value<StatusV1>();
    assert(state.requested_enabled == 1 && state.requested_mode == 1);
}

void check_api4() {
    call(TuneIpcCmd_GetApiVersion);
    check_reply(0, 4);
    assert(value<u32>() == 4);
    call(TuneIpcCmd_GetStatus);
    check_reply(0, 1);
    assert(value<bool>());
    call(TuneIpcCmd_Pause);
    check_reply(0, 0);
    call(TuneIpcCmd_GetStatus);
    assert(!value<bool>());
    call(TuneIpcCmd_GetVolume);
    check_reply(0, 4);
    assert(value<float>() == volume);
    call(TuneIpcCmd_GetRepeatMode);
    check_reply(0, 1);
    assert(value<u8>() == static_cast<u8>(RepeatMode::All));
    const u8 on = 1;
    call(TuneIpcCmd_SetShuffleMode, &on, 1);
    check_reply(0, 0);
    call(TuneIpcCmd_GetShuffleMode);
    check_reply(0, 1);
    assert(value<u8>() == on);

    char path[256]{};
    receive = {path, sizeof(path), 0};
    const HipcMetadata out{.num_recv_buffers = 1};
    call(TuneIpcCmd_GetCurrentQueueItem, nullptr, 0, out);
    check_reply(NotPlaying, 12);
    player.Enqueue("/a.wav", EnqueueType::Back);
    player.Enqueue("/b.wav", EnqueueType::Back);
    player.Enqueue("/c.wav", EnqueueType::Back);
    const u32 pos = 1;
    call(TuneIpcCmd_Select, &pos, sizeof(pos));
    check_reply(0, 0);
    const auto selected = player.Work(0);
    CurrentStats stats{};
    stats.sample_rate = 44100;
    stats.current_frame = 240;
    stats.total_frames = 4100;
    assert(player.Publish(selected.intent.generation, selected.path, stats));
    call(TuneIpcCmd_GetCurrentQueueItem, nullptr, 0, out);
    check_reply(0, 12);
    assert(!std::strcmp(path, selected.path) && value<TuneCurrentStats>().current_frame == 240);
    const u32 target = 5000;
    call(TuneIpcCmd_Seek, &target, sizeof(target));
    check_reply(0, 0);
    call(TuneIpcCmd_GetCurrentQueueItem, nullptr, 0, out);
    check_reply(0, 12);
    assert(!std::strcmp(path, selected.path) && value<TuneCurrentStats>().current_frame == 4099);
    call(TuneIpcCmd_GetPlaylistItem, &pos, 4, out);
    check_reply(0, 0);
    assert(!std::strcmp(path, selected.path));
    const auto off = u8{0};
    call(TuneIpcCmd_SetShuffleMode, &off, 1);
    call(TuneIpcCmd_Next);
    assert(!player.Current(selected.intent.generation));
    call(TuneIpcCmd_Prev);
    assert(!std::strcmp(player.Work(0).path, selected.path));
    call(TuneIpcCmd_Remove, &pos, 4);
    check_reply(0, 0);
}

void check_stage4() {
    call(TuneGetGainCompV1);
    check_reply(0, 8);
    assert(value<TuneGainCompV1>().version == 1 && value<TuneGainCompV1>().enabled == 1);
    const auto set = [](TuneGainCompV1 gain, size_t size, HipcMetadata shape = {.num_send_buffers = 1}, u32 mode = 0) {
        u8 bytes[9];
        std::memcpy(bytes + 1, &gain, 8);
        send[0] = {bytes + 1, size, mode};
        call(TuneSetGainCompV1, nullptr, 0, shape);
    };
    set({1, 0}, 8);
    check_reply(0, 0);
    for (auto invalid : {TuneGainCompV1{2, 1}, TuneGainCompV1{1, 2}}) {
        set(invalid, 8);
        check_reply(InvalidArgument, 0);
    }
    for (size_t size : {0, 7, 9, 16}) {
        set({1, 1}, size);
        check_reply(InvalidArgument, 0);
    }
    set({1, 1}, 8, {.num_send_buffers = 1}, 1);
    check_reply(InvalidArgument, 0);
    set({1, 1}, 8, {.num_send_buffers = 2});
    check_reply(InvalidArgument, 0);
    set({1, 1}, 8, {.num_send_buffers = 1, .num_data_words = 9});
    check_reply(InvalidArgument, 0);
    call(TuneGetGainCompV1, nullptr, 0, {.num_recv_buffers = 1});
    check_reply(InvalidArgument, 0);
    call(TuneGetGainCompV1);
    check_reply(0, 8);
    assert(value<TuneGainCompV1>().enabled == 0);
    assert(Requested().enabled == 1 && Requested().mode == 1); // 60/61 unaffected.

    call(TuneGetPlaycountResetV1);
    check_reply(FileOpenFailure, 0);
    counts::SetWorkerReady(true);
    call(TuneGetPlaycountResetV1);
    check_reply(0, 16);
    assert(value<TunePlaycountResetV1>().phase == TuneResetIdle);
    const u32 extraneous = 1;
    call(TuneRequestPlaycountResetV1, &extraneous, sizeof(extraneous));
    check_reply(InvalidArgument, 0);
    call(TuneRequestPlaycountResetV1);
    check_reply(0, 4);
    assert(value<u32>() == 1);
    call(TuneGetPlaycountResetV1);
    check_reply(0, 16);
    assert(value<TunePlaycountResetV1>().ticket == 1 && value<TunePlaycountResetV1>().phase == TuneResetPending);
    FsFileSystem sd;
    counts::ProcessEvents(&sd);
    call(TuneGetPlaycountResetV1);
    assert(value<TunePlaycountResetV1>().phase == TuneResetDone);
}

void check_sleep_ipc() {
    const auto set = [](u8 v, size_t size, HipcMetadata shape = {.num_send_buffers = 1}, u32 mode = 0) {
        u8 unaligned[3]{0, v, 0};
        send[0] = {unaligned + 1, size, mode};
        call(TuneSetResumeAfterSleep, nullptr, 0, shape);
    };
    call(TuneGetResumeAfterSleep);
    check_reply(0, 1);
    assert(value<u8>() == 0);
    for (u8 v : {u8{1}, u8{0}, u8{1}}) {
        set(v, 1);
        check_reply(0, 0);
        call(TuneGetResumeAfterSleep);
        check_reply(0, 1);
        assert(value<u8>() == v);
    }
    for (u8 v : {u8{2}, u8{255}}) {
        set(v, 1);
        check_reply(InvalidArgument, 0);
    }
    for (size_t n : {size_t{0}, size_t{2}, size_t{8}}) {
        set(0, n);
        check_reply(InvalidArgument, 0);
    }
    set(0, 1, {.num_send_buffers = 1}, 1);
    check_reply(InvalidArgument, 0);
    for (u32 n : {0u, 2u}) {
        set(0, 1, {.num_send_buffers = n});
        check_reply(InvalidArgument, 0);
    }
    for (u32 HipcMetadata::* field : {&HipcMetadata::num_send_statics, &HipcMetadata::num_recv_buffers,
            &HipcMetadata::num_exch_buffers, &HipcMetadata::num_recv_statics,
            &HipcMetadata::send_pid, &HipcMetadata::num_copy_handles, &HipcMetadata::num_move_handles}) {
        HipcMetadata meta{.num_send_buffers = 1};
        meta.*field = 1;
        set(0, 1, meta);
        check_reply(InvalidArgument, 0);
        meta.num_send_buffers = 0;
        call(TuneGetResumeAfterSleep, nullptr, 0, meta);
        check_reply(InvalidArgument, 0);
    }
    set(0, 1, {.num_send_buffers = 1, .num_data_words = 9});
    check_reply(InvalidArgument, 0);
    call(TuneGetResumeAfterSleep, nullptr, 0, {.num_data_words = 9});
    check_reply(InvalidArgument, 0);
    send[0] = {nullptr, 1, 0};
    call(TuneSetResumeAfterSleep, nullptr, 0, {.num_send_buffers = 1});
    check_reply(InvalidArgument, 0);
    call(TuneGetResumeAfterSleep);
    assert(value<u8>() == 1);
    sleep_worker_ready = false;
    call(TuneGetResumeAfterSleep);
    assert(response()->result != 0);
    set(0, 1);
    assert(response()->result != 0 && sleep_enabled);
    sleep_worker_ready = true;
    sleep_available = false;
    call(TuneGetResumeAfterSleep);
    assert(response()->result != 0);
    set(0, 1);
    assert(response()->result != 0 && sleep_enabled);
    sleep_available = true;
}

void check_hotkeys_ipc() {
    using namespace tune::hotkeys;
    const auto set = [](u8 value, size_t size, u32 mode = 0) {
        send[0] = {&value, size, mode};
        call(69, nullptr, 0, {.num_send_buffers = 1});
    };
    call(68);
    check_reply(0, 1);
    assert(value<u8>() == 15);
    set(0, 1);
    assert(response()->result != 0 && GetMask() == 15);
    SetWorkerReady(true);
    for (u8 mask = 0; mask <= 15; ++mask) {
        set(mask, 1);
        check_reply(0, 0);
        call(68);
        check_reply(0, 1);
        assert(value<u8>() == mask);
    }
    set(16, 1);
    check_reply(InvalidArgument, 0);
    set(0, 0);
    check_reply(InvalidArgument, 0);
    set(0, 2);
    check_reply(InvalidArgument, 0);
    set(0, 1, 1);
    check_reply(InvalidArgument, 0);
    call(69, nullptr, 0, {.num_send_buffers = 2});
    check_reply(InvalidArgument, 0);
    call(69, nullptr, 0, {.num_send_buffers = 1, .num_data_words = 9});
    check_reply(InvalidArgument, 0);
    call(68, nullptr, 0, {.num_send_buffers = 1});
    check_reply(InvalidArgument, 0);
    call(68, nullptr, 0, {.num_data_words = 9});
    check_reply(InvalidArgument, 0);
    assert(GetMask() == 15 && !OverlayOpen());
    call(70, nullptr, 0, {.num_send_buffers = 1});
    check_reply(InvalidArgument, 0);
    assert(!OverlayOpen());
    call(70);
    check_reply(0, 0);
    assert(OverlayOpen());
    request_meta = {.type = CmifCommandType_Close};
    pending = true;
    tune::LoopProcess();
    assert(!pending && !OverlayOpen());
    call(68);
    check_reply(0, 1);
    assert(!OverlayOpen() && value<u8>() == 15);
    call(70);
    assert(OverlayOpen());
    pending = peer_disconnected = true;
    tune::LoopProcess();
    assert(!pending && !OverlayOpen());
    std::puts("IPC: 68/69 one byte, validation, readback and 70 session lifetime PASS");
}

}

namespace tune::diag { void Request(FlushReason) {} }
namespace config {
u8 get_hotkey_mask() { return 15; }
bool set_hotkey_mask(u8) { return false; }
bool valid_save(const TuneConfigSaveV1& c) {
    return c.version == TuneConfigSaveVersion && c.setting == TuneConfigShuffle &&
        c.value <= 1 && c.value2 == 0 && c.path[0] == 0;
}
bool save(const TuneConfigSaveV1&) { return true; }
}
Result hidInitialize() { return 1; }
void hidExit() {}
void padInitializeWithMask(PadState*, u64) {}
void padUpdate(PadState*) {}
u64 armGetSystemTick() { return 0; }
u64 armGetSystemTickFreq() { return 1000; }

namespace tune::counts {
Result RecoverReset(FsFileSystem&) { return 0; }
Result StoreCount(FsFileSystem&, std::string_view) { return 0; }
Result StoreReset(FsFileSystem&) { return 0; }
}

namespace tune::sleep {
bool Available() { return sleep_available && sleep_worker_ready; }
bool ResumeEnabled() { return sleep_enabled; }
Result SetResumeEnabled(bool enabled) {
    if (!sleep_available || !sleep_worker_ready) return FileOpenFailure;
    sleep_enabled = enabled;
    return 0;
}
}

namespace tune::impl {
bool ApplyHotkey(hotkeys::Action) { assert(false); return false; }
bool GetStatus() { return !player.Paused(); }
void Play() { player.SetPaused(false); }
void Pause() { player.SetPaused(true); }
void Next() { player.Next(1); }
void Prev() { player.Prev(1); }
float GetVolume() { return volume; }
void SetVolume(float v) { volume = v; }
float GetTitleVolume() { return title_volume; }
void SetTitleVolume(float v) { title_volume = v; }
float GetDefaultTitleVolume() { return default_volume; }
void SetDefaultTitleVolume(float v) { default_volume = v; }
RepeatMode GetRepeatMode() { return player.Repeat(); }
void SetRepeatMode(RepeatMode m) { player.SetRepeat(m); }
ShuffleMode GetShuffleMode() { return player.Shuffle(); }
void SetShuffleMode(ShuffleMode m) { player.SetShuffle(m); }
u32 GetPlaylistSize() { return player.Size(); }
Result GetPlaylistItem(u32 i, char* b, size_t n) { return player.GetItem(i, b, n); }
Result GetCurrentQueueItem(CurrentStats* p, char* b, size_t n) { return player.GetCurrent(p, b, n); }
void ClearQueue() { player.Clear(1); }
void MoveQueueItem(u32 x, u32 y) { player.Move(x, y); }
void Select(u32 i) { player.Select(i, 1); }
void Seek(u32 i) { player.Seek(i, 1); }
Result Remove(u32 i) { return player.Remove(i, 1); }
Result Enqueue(const char*, size_t, EnqueueType) { return 0; }
}

extern "C" {
SmServiceName smEncodeName(const char* name) {
    SmServiceName sm{};
    std::memcpy(sm.name, name, std::strlen(name));
    return sm;
}
Result svcManageNamedPort(Handle* out, const char* name, s32 sessions) {
    assert(sessions == 0 || sessions == 2);
    assert(!std::strcmp(name, "tune"));
    *out = 1;
    return 0;
}
Result svcCloseHandle(Handle) { return 0; }
Result svcAcceptSession(Handle* out, Handle port) { assert(port == 1); *out = 2; return 0; }
Result svcReplyAndReceive(s32*, const Handle*, s32, Handle reply, u64) {
    if (peer_disconnected) {
        assert(!reply);
        pending = peer_disconnected = false;
        return MAKERESULT(1, 123); // SessionClosed.
    }
    if (reply == 2) {
        pending = false;
        return KERNELRESULT(TimedOut);
    }
    return 0;
}
Result svcWaitSynchronization(s32* index, const Handle*, s32 count, u64) {
    if (!pending) {
        return KERNELRESULT(Cancelled);
    }
    *index = count == 1 ? 0 : 1;
    return 0;
}
void* armGetTls() { return tls; }
HipcParsedRequest hipcParseRequest(void* base) {
    return {request_meta, {send, &receive, reinterpret_cast<u32*>(static_cast<u8*>(base) + data_offset)}};
}
HipcRequest hostHipcMakeRequest(void* base, HipcMetadata meta) {
    reply_meta = meta;
    return {nullptr, nullptr, reinterpret_cast<u32*>(static_cast<u8*>(base) + 8)};
}
}

int main() {
    assert(tune::InitializeServer() == 0);
    player.Init();
    check_api4();
    check_new_commands();
    check_stage4();
    check_sleep_ipc();
    check_hotkeys_ipc();
    TuneConfigSaveV1 save{TuneConfigSaveVersion, TuneConfigShuffle, 1, 0, {}};
    send[0] = {&save, sizeof(save), 0};
    call(TuneSaveConfigV1, nullptr, 0, {.num_send_buffers = 1});
    check_reply(0, 0);
    send[0] = {&save, sizeof(save) - 1, 0};
    call(TuneSaveConfigV1, nullptr, 0, {.num_send_buffers = 1});
    check_reply(InvalidArgument, 0);
    send[0] = {&save, sizeof(save), 1};
    call(TuneSaveConfigV1, nullptr, 0, {.num_send_buffers = 1});
    check_reply(InvalidArgument, 0);
    save.version = 2;
    send[0] = {&save, sizeof(save), 0};
    call(TuneSaveConfigV1, nullptr, 0, {.num_send_buffers = 1});
    check_reply(InvalidArgument, 0);
    std::puts("IPC 71: save request, malformed buffer sizes and modes, unsupported version PASS");
    assert(tune::ExitServer() == 0);
    std::puts("IPC: nxExt, API 4, 60-67 shapes, validation, availability and readback PASS");
}
