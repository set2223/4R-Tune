#include "tune.h"
#include "ipc_cmd.h"
#include "dsee_wire.h"
#include "config_save_wire.h"

#include <string.h>

extern Service g_tune;

/* The stock handler passes the buffer to C-string APIs. Include the terminator
 * in its MapAlias range. Leave the shared upstream wrapper and sysmodule alone. */
Result overlayEnqueue(const char* path) {
    const u8 type = TuneEnqueueType_Back;
    return serviceDispatchIn(&g_tune, TuneIpcCmd_Enqueue, type,
        .buffer_attrs = {SfBufferAttr_In | SfBufferAttr_HipcMapAlias},
        .buffers = {{path, strlen(path) + 1}}, );
}

static DseeReply exchange(uint32_t id, const void* in, size_t bytes) {
    u8* tls = armGetTls();
    CmifRequest request = cmifMakeRequest(tls, (CmifRequestFormat){
        .request_id = id,
        .num_in_buffers = in != NULL,
    });
    if (in)
        cmifRequestInBuffer(&request, in, bytes, HipcBufferMode_Normal);
    const Result rc = svcSendSyncRequest(g_tune.session);
    if (R_FAILED(rc))
        return (DseeReply){DseeReplyTransport, rc};
    if (((const HipcHeader*)tls)->has_special_header) {
        // Reject unexpected handles without leaving them in the loader.
        const HipcResponse reply = hipcParseResponse(tls);
        for (u32 i = 0; i < reply.num_copy_handles; ++i)
            svcCloseHandle(reply.copy_handles[i]);
        for (u32 i = 0; i < reply.num_move_handles; ++i)
            svcCloseHandle(reply.move_handles[i]);
        return (DseeReply){DseeReplyMalformed, 0};
    }
    return (DseeReply){DseeReplyOk, 0};
}

DseeReply overlaySaveConfig(const TuneConfigSaveV1* command) {
    DseeReply reply = exchange(TuneSaveConfigV1, command, sizeof(*command));
    if (reply.kind == DseeReplyOk)
        reply = dseeResponseEnvelope(armGetTls(), 0x100, 0);
    return reply;
}

DseeReply overlayDseeExchange(const DseeSetV1* set, DseeStatusV1* status) {
    u8 wire[16];
    if (set)
        dseeEncodeSet(wire, *set);
    const DseeReply reply = exchange(set ? DseeSet : DseeGet, set ? wire : NULL, sizeof(wire));
    return reply.kind == DseeReplyOk ? dseeParseResponse(armGetTls(), 0x100, status) : reply;
}

DseeReply overlayStage4Exchange(uint32_t id, const TuneGainCompV1* gain, void* out, size_t size) {
    u8 wire[8];
    if (gain) {
        dseeWriteLe(wire, gain->version);
        dseeWriteLe(wire + 4, gain->enabled);
    }
    DseeReply reply = exchange(id, gain ? wire : NULL, sizeof(wire));
    if (reply.kind == DseeReplyOk) {
        const u8* tls = armGetTls();
        reply = dseeResponseEnvelope(tls, 0x100, size);
        if (reply.kind == DseeReplyOk && size)
            memcpy(out, tls + 32, size); /* Switch is LE. */
    }
    return reply;
}

static DseeReply exchangeByte(uint32_t command, uint8_t* out, const uint8_t* in) {
    DseeReply reply = exchange(command, in, 1);
    if (reply.kind == DseeReplyOk) {
        const u8* tls = armGetTls();
        reply = dseeResponseEnvelope(tls, 0x100, out ? 1 : 0);
        if (reply.kind == DseeReplyOk && out)
            *out = tls[32];
    }
    return reply;
}

DseeReply overlayResumeAfterSleepExchange(uint8_t* out, const uint8_t* in) {
    return exchangeByte(in ? TuneSetResumeAfterSleep : TuneGetResumeAfterSleep, out, in);
}

DseeReply overlayHotkeysExchange(uint32_t command, uint8_t* out, const uint8_t* in) {
    return exchangeByte(command, out, in);
}
