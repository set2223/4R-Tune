#pragma once

#include <stddef.h>
#include <stdint.h>
#include "hotkeys_wire.h"
#include "stage4_wire.h"
#include "sleep_wire.h"

enum { DseeGet = 60, DseeSet = 61, DseeUnknownCommand = 0x51a4 };
#define DseeNoMode UINT32_MAX

typedef struct {
    uint32_t version, supported_modes, requested_enabled, requested_mode, effective_state, effective_mode;
} DseeStatusV1;

typedef struct {
    uint32_t version, enabled, mode, reserved;
} DseeSetV1;

typedef enum { DseeReplyOk, DseeReplyService, DseeReplyTransport, DseeReplyMalformed } DseeReplyKind;
typedef struct { DseeReplyKind kind; uint32_t result; } DseeReply;

static inline uint32_t dseeLe(const uint8_t* p) {
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void dseeWriteLe(uint8_t* p, uint32_t value) {
    p[0] = value;
    p[1] = value >> 8;
    p[2] = value >> 16;
    p[3] = value >> 24;
}

static inline void dseeEncodeSet(uint8_t* p, DseeSetV1 set) {
    dseeWriteLe(p, set.version);
    dseeWriteLe(p + 4, set.enabled);
    dseeWriteLe(p + 8, set.mode);
    dseeWriteLe(p + 12, set.reserved);
}

static inline DseeReply dseeResponseEnvelope(const uint8_t* p, size_t capacity, size_t size) {
    // nxExt replies have two HIPC header words, no descriptors/handles,
    // and a 16-byte-aligned SFCO header. The declared words include 16 bytes
    // of alignment allowance even when the useful payload is empty.
    const DseeReply malformed = {DseeReplyMalformed, 0};
    if (capacity < 32 || dseeLe(p) != 4 || dseeLe(p + 16) != 0x4f434653
        || dseeLe(p + 20) || dseeLe(p + 28))
        return malformed;
    const uint32_t code = dseeLe(p + 24);
    const uint32_t words = dseeLe(p + 4);
    const size_t payload = code ? 0 : size;
    if (words != (32 + payload) / 4 || capacity < 32 + payload)
        return malformed;
    if (code) {
        const DseeReply failure = {DseeReplyService, code};
        return failure;
    }
    const DseeReply ok = {DseeReplyOk, 0};
    return ok;
}

static inline DseeReply dseeParseResponse(const uint8_t* p, size_t capacity, DseeStatusV1* status) {
    const DseeReply reply = dseeResponseEnvelope(p, capacity, status ? 24 : 0);
    if (status && reply.kind == DseeReplyOk) {
        status->version = dseeLe(p + 32);
        status->supported_modes = dseeLe(p + 36);
        status->requested_enabled = dseeLe(p + 40);
        status->requested_mode = dseeLe(p + 44);
        status->effective_state = dseeLe(p + 48);
        status->effective_mode = dseeLe(p + 52);
    }
    return reply;
}

#ifdef __cplusplus
extern "C" {
#endif
DseeReply overlayDseeExchange(const DseeSetV1* set, DseeStatusV1* status);
DseeReply overlayStage4Exchange(uint32_t id, const TuneGainCompV1* gain, void* out, size_t size);
DseeReply overlayResumeAfterSleepExchange(uint8_t* out, const uint8_t* in);
DseeReply overlayHotkeysExchange(uint32_t command, uint8_t* out, const uint8_t* in);
#ifdef __cplusplus
}
#endif
