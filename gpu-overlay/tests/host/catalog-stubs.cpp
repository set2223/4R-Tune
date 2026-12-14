#include <switch.h>
#include "dsee_wire.h"

namespace stage1 { void readGameName(u64, char*, size_t) {} }
DseeReply overlayResumeAfterSleepExchange(uint8_t*, const uint8_t*) {
    return {DseeReplyService, DseeUnknownCommand};
}
DseeReply overlayHotkeysExchange(uint32_t, uint8_t*, const uint8_t*) {
    return {DseeReplyService, DseeUnknownCommand};
}
