#include "tune_service.hpp"

#include "impl/music_player.hpp"
#include "impl/hotkeys.hpp"
#include "impl/playcount_worker.hpp"
#include "impl/resume_after_sleep.hpp"
#include "dsee/dsee_control.hpp"
#include "ipc_cmd.h"
#include "sleep_wire.h"
#include "tune_result.hpp"
#include "tune_types.hpp"
#include "config/config.hpp"

#include <nxExt.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

#define GET_SINGLE(type, expr)            \
    ({                                    \
        *out_dataSize     = sizeof(type); \
        const type value  = expr();       \
        std::memcpy(out_data, &value, sizeof(value)); \
        return 0;                         \
    })

#define SET_SINGLE(type, expr)              \
    ({                                      \
        if (r->data.size >= sizeof(type)) { \
            type value;                     \
            std::memcpy(&value, r->data.ptr, sizeof(value)); \
            expr(value);                    \
            return 0;                       \
        }                                   \
        break;                              \
    })

namespace tune {

    namespace {

        IpcServer g_server;
        constexpr unsigned MaxSessions = 2;
        std::array<Handle, MaxSessions> overlay_sessions{};
        bool running = true;

        void SyncOverlaySessions() {
            auto* end = g_server.handles + g_server.count;
            bool open = false;
            for (auto& session : overlay_sessions) {
                if (session && std::find(g_server.handles, end, session) == end)
                    session = 0;
                open |= session != 0;
            }
            hotkeys::SetOverlayOpen(open);
        }

        bool IsExtensionRequest(const HipcMetadata& m, u32 send_buffers) {
            // cmifMakeRequest in libnx 4.12 reserves 16 bytes for alignment
            // in addition to the 16-byte CMIF header for an empty inline body.
            return m.num_data_words == 8 && m.num_send_buffers == send_buffers &&
                   !m.num_send_statics && !m.num_recv_buffers && !m.num_exch_buffers &&
                   !m.num_recv_statics && !m.send_pid && !m.num_copy_handles && !m.num_move_handles;
        }

        template<class T>
        Result ReadExtension(const IpcServerRequest& r, T& value) {
            R_UNLESS(IsExtensionRequest(r.hipc.meta, 1), InvalidArgument);
            const auto* buffer = r.hipc.data.send_buffers;
            R_UNLESS(buffer && buffer->mode == HipcBufferMode_Normal &&
                     hipcGetBufferSize(buffer) == sizeof(value), InvalidArgument);
            const void* address = hipcGetBufferAddress(buffer);
            R_UNLESS(address, InvalidArgument);
            std::memcpy(&value, address, sizeof(value));
            return 0;
        }

        template<class T>
        Result OutExtension(const IpcServerRequest& r, u8* data, size_t* size, Result (*read)(T&)) {
            R_UNLESS(IsExtensionRequest(r.hipc.meta, 0), InvalidArgument);
            T value;
            R_TRY(read(value));
            std::memcpy(data, &value, sizeof(value));
            *size = sizeof(value);
            return 0;
        }

        Result ServiceHandlerFunc(void *, const IpcServerRequest *r, u8 *out_data, size_t *out_dataSize) {
            static_assert(std::endian::native == std::endian::little);
            static_assert(sizeof(TuneGainCompV1) == 8 && sizeof(TunePlaycountResetV1) == 16);
            switch (r->data.cmdId) {
                case TuneIpcCmd_GetStatus:
                    GET_SINGLE(bool, impl::GetStatus);

                case TuneIpcCmd_Play:
                    impl::Play();
                    return 0;

                case TuneIpcCmd_Pause:
                    impl::Pause();
                    return 0;

                case TuneIpcCmd_Next:
                    impl::Next();
                    return 0;

                case TuneIpcCmd_Prev:
                    impl::Prev();
                    return 0;

                case TuneIpcCmd_GetVolume:
                    GET_SINGLE(float, impl::GetVolume);

                case TuneIpcCmd_SetVolume:
                    SET_SINGLE(float, impl::SetVolume);

                case TuneIpcCmd_GetTitleVolume:
                    GET_SINGLE(float, impl::GetTitleVolume);

                case TuneIpcCmd_SetTitleVolume:
                    SET_SINGLE(float, impl::SetTitleVolume);

                case TuneIpcCmd_GetDefaultTitleVolume:
                    GET_SINGLE(float, impl::GetDefaultTitleVolume);

                case TuneIpcCmd_SetDefaultTitleVolume:
                    SET_SINGLE(float, impl::SetDefaultTitleVolume);

                case TuneIpcCmd_GetRepeatMode:
                    GET_SINGLE(RepeatMode, impl::GetRepeatMode);

                case TuneIpcCmd_SetRepeatMode:
                    SET_SINGLE(RepeatMode, impl::SetRepeatMode);

                case TuneIpcCmd_GetShuffleMode:
                    GET_SINGLE(ShuffleMode, impl::GetShuffleMode);

                case TuneIpcCmd_SetShuffleMode:
                    SET_SINGLE(ShuffleMode, impl::SetShuffleMode);

                case TuneIpcCmd_GetPlaylistSize:
                    GET_SINGLE(u32, impl::GetPlaylistSize);

                case TuneIpcCmd_GetPlaylistItem:
                    if (r->hipc.meta.num_recv_buffers >= 1 && r->data.size >= sizeof(u32)) {
                        return impl::GetPlaylistItem(
                            *(u32 *)r->data.ptr,
                            (char *)hipcGetBufferAddress(r->hipc.data.recv_buffers),
                            hipcGetBufferSize(r->hipc.data.recv_buffers));
                    }
                    break;

                case TuneIpcCmd_GetCurrentQueueItem:
                    if (r->hipc.meta.num_recv_buffers >= 1) {
                        CurrentStats stats{};
                        *out_dataSize = sizeof(CurrentStats);
                        const Result rc = impl::GetCurrentQueueItem(
                            &stats,
                            (char *)hipcGetBufferAddress(r->hipc.data.recv_buffers),
                            hipcGetBufferSize(r->hipc.data.recv_buffers));
                        if (R_SUCCEEDED(rc)) {
                            std::memcpy(out_data, &stats, sizeof(stats));
                        }
                        return rc;
                    }
                    break;

                case TuneIpcCmd_ClearQueue:
                    impl::ClearQueue();
                    return 0;

                case TuneIpcCmd_MoveQueueItem:
                    if (r->data.size >= 2 * sizeof(u32)) {
                        u32 *data = (u32 *)r->data.ptr;
                        impl::MoveQueueItem(data[0], data[1]);
                        return 0;
                    }
                    break;

                case TuneIpcCmd_Select:
                    SET_SINGLE(u32, impl::Select);

                case TuneIpcCmd_Seek:
                    SET_SINGLE(u32, impl::Seek);

                case TuneIpcCmd_Enqueue:
                    if (r->hipc.meta.num_send_buffers >= 1 && r->data.size >= sizeof(EnqueueType)) {
                        return impl::Enqueue(
                            (const char *)hipcGetBufferAddress(r->hipc.data.send_buffers),
                            hipcGetBufferSize(r->hipc.data.send_buffers),
                            *(EnqueueType *)r->data.ptr);
                    }
                    break;

                case TuneIpcCmd_Remove:
                    SET_SINGLE(u32, impl::Remove);

                case TuneIpcCmd_QuitServer:
                    running = false;
                    return 0;

                case dsee::GetDseeV1:
                    R_UNLESS(IsExtensionRequest(r->hipc.meta, 0), InvalidArgument);
                    GET_SINGLE(dsee::StatusV1, dsee::Status);

                case dsee::SetDseeV1: {
                    dsee::SetCommandV1 command;
                    R_TRY(ReadExtension(*r, command));
                    return dsee::Set(command) ? 0 : InvalidArgument;
                }

                case TuneGetGainCompV1:
                    R_UNLESS(IsExtensionRequest(r->hipc.meta, 0), InvalidArgument);
                    GET_SINGLE(TuneGainCompV1, dsee::GainComp);

                case TuneSetGainCompV1: {
                    TuneGainCompV1 command;
                    R_TRY(ReadExtension(*r, command));
                    return dsee::SetGainComp(command) ? 0 : InvalidArgument;
                }

                case TuneGetPlaycountResetV1:
                    return OutExtension(*r, out_data, out_dataSize, counts::GetReset);

                case TuneRequestPlaycountResetV1:
                    return OutExtension(*r, out_data, out_dataSize, counts::RequestReset);

                case TuneGetResumeAfterSleep:
                    R_UNLESS(IsExtensionRequest(r->hipc.meta, 0), InvalidArgument);
                    R_UNLESS(sleep::Available(), Generic);
                    GET_SINGLE(u8, sleep::ResumeEnabled);

                case TuneSetResumeAfterSleep: {
                    u8 enabled;
                    R_TRY(ReadExtension(*r, enabled));
                    R_UNLESS(enabled <= 1, InvalidArgument);
                    return sleep::SetResumeEnabled(enabled != 0);
                }

                case TuneGetHotkeyMask:
                    R_UNLESS(IsExtensionRequest(r->hipc.meta, 0), InvalidArgument);
                    GET_SINGLE(u8, hotkeys::GetMask);

                case TuneSetHotkeyMask: {
                    u8 mask;
                    R_TRY(ReadExtension(*r, mask));
                    return hotkeys::SetMask(mask);
                }

                case TuneMarkOverlaySession: {
                    R_UNLESS(IsExtensionRequest(r->hipc.meta, 0), InvalidArgument);
                    if (std::find(overlay_sessions.begin(), overlay_sessions.end(), r->session) == overlay_sessions.end()) {
                        const auto slot = std::find(overlay_sessions.begin(), overlay_sessions.end(), 0);
                        R_UNLESS(slot != overlay_sessions.end(), Generic);
                        *slot = r->session;
                        hotkeys::SetOverlayOpen(true);
                    }
                    return 0;
                }

                case TuneSaveConfigV1: {
                    TuneConfigSaveV1 command;
                    R_TRY(ReadExtension(*r, command));
                    R_UNLESS(config::valid_save(command), InvalidArgument);
                    return config::save(command) ? 0 : FileOpenFailure;
                }

                case TuneIpcCmd_GetApiVersion: {
                    const u32 version = TUNE_API_VERSION;
                    *out_dataSize    = sizeof(u32);
                    std::memcpy(out_data, &version, sizeof(version));
                    return 0;
                }
            }
            return tune::Generic;
        }

    }

    Result InitializeServer() {
        return ipcServerInit(&g_server, "tune", MaxSessions);
    }

    Result ExitServer() {
        const auto rc = ipcServerExit(&g_server);
        SyncOverlaySessions();
        return rc;
    }

    void LoopProcess() {
        while (running) {
            const auto rc = ipcServerProcess(&g_server, ServiceHandlerFunc, nullptr);
            SyncOverlaySessions();
            if (rc == KERNELRESULT(Cancelled))
                break;
        }
    }

}
