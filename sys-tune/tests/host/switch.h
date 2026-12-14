#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef u32 Result;
typedef u32 Handle;

#define MAKERESULT(module, desc) ((module) | ((desc) << 9))
#define R_SUCCEEDED(rc) ((rc) == 0)
#define R_FAILED(rc) ((rc) != 0)
#define R_VALUE(rc) ((rc) & 0x3fffff)
#define KERNELRESULT(x) MAKERESULT(1, x)
#define MAX_WAIT_OBJECTS 64
#define CMIF_IN_HEADER_MAGIC 0x49434653U
#define CMIF_OUT_HEADER_MAGIC 0x4F434653U
enum { TimedOut = 117, Cancelled = 118, Module_Libnx = 345, LibnxError_BadInput = 1,
       LibnxError_OutOfMemory = 2, LibnxError_NotFound = 3 };
enum { CmifCommandType_Close = 2, CmifCommandType_Request = 4, HipcBufferMode_Normal = 0 };

typedef struct { char name[8]; } SmServiceName;
typedef struct {
    u32 type, num_send_statics, num_send_buffers, num_recv_buffers, num_exch_buffers,
        num_data_words, num_recv_statics, send_pid, num_copy_handles, num_move_handles;
} HipcMetadata;
typedef struct { void* address; size_t size; u32 mode; } HipcBufferDescriptor;
typedef struct {
    HipcBufferDescriptor* send_buffers;
    HipcBufferDescriptor* recv_buffers;
    u32* data_words;
} HipcRequest;
typedef struct { HipcMetadata meta; HipcRequest data; } HipcParsedRequest;

#ifdef __cplusplus
extern "C" {
#endif
SmServiceName smEncodeName(const char* name);
Result svcManageNamedPort(Handle* out, const char* name, s32 sessions);
Result svcCloseHandle(Handle handle);
Result svcAcceptSession(Handle* out, Handle port);
Result svcReplyAndReceive(s32* index, const Handle* handles, s32 count, Handle reply, u64 timeout);
Result svcWaitSynchronization(s32* index, const Handle* handles, s32 count, u64 timeout);
void* armGetTls(void);
HipcParsedRequest hipcParseRequest(void* base);
HipcRequest hostHipcMakeRequest(void* base, HipcMetadata meta);
#define hipcMakeRequestInline(base, ...) hostHipcMakeRequest(base, (HipcMetadata){__VA_ARGS__})
static inline void* cmifGetAlignedDataStart(u32* words, void* base) {
    const uintptr_t offset = (u8*)words - (u8*)base;
    return (u8*)base + ((offset + 15u) & ~(uintptr_t)15u);
}
static inline void* hipcGetBufferAddress(const HipcBufferDescriptor* b) { return b->address; }
static inline size_t hipcGetBufferSize(const HipcBufferDescriptor* b) { return b->size; }
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
inline u64 host_rng = 0x84239814;
inline u64 randomGet64() {
    u64& rng = host_rng;
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

constexpr Handle INVALID_HANDLE = 0;
struct Service {};
struct FsFile { void* stream; };
struct FsFileSystem {};
struct FsDir {};
enum FsDirEntryType { FsDirEntryType_File, FsDirEntryType_Dir };
enum { FsOpenMode_Read = 1, FsOpenMode_Write = 2, FsOpenMode_Append = 4,
       FsReadOption_None = 0, FsWriteOption_None = 0, FS_MAX_PATH = 0x301 };
Result fsOpenSdCardFileSystem(FsFileSystem*);
void fsFsClose(FsFileSystem*);
Result fsFsGetEntryType(FsFileSystem*, const char*, FsDirEntryType*);
Result fsFsCreateDirectory(FsFileSystem*, const char*);
Result fsFsCreateFile(FsFileSystem*, const char*, s64, u32);
Result fsFsDeleteFile(FsFileSystem*, const char*);
Result fsFsRenameFile(FsFileSystem*, const char*, const char*);
Result fsFsCommit(FsFileSystem*);
Result fsFsOpenFile(FsFileSystem*, const char*, u32, FsFile*);
Result fsFileRead(FsFile* file, s64 offset, void* dst, u64 size, u32 options, u64* bytes);
Result fsFileWrite(FsFile*, s64, const void*, u64, u32);
Result fsFileFlush(FsFile*);
Result fsFileGetSize(FsFile* file, s64* size);
void fsFileClose(FsFile* file);
struct Event { Handle revent, wevent; bool autoclear; };
struct Waiter { Handle handle; };
enum PscPmState { PscPmState_Awake, PscPmState_ReadyAwaken, PscPmState_ReadySleep,
    PscPmState_ReadySleepCritical, PscPmState_ReadyAwakenCritical, PscPmState_ReadyShutdown };
enum PscPmModuleId : u32 {};
struct PscPmModule { Event event; Service srv; PscPmModuleId module_id; };
struct Thread { void* opaque; };
Result pscmInitialize();
void pscmExit();
extern "C" Result pscmGetPmModule(PscPmModule*, PscPmModuleId, const u32*, size_t, bool);
Result pscPmModuleGetRequest(PscPmModule*, PscPmState*, u32*);
Result pscPmModuleAcknowledge(PscPmModule*, PscPmState);
Result pscPmModuleFinalize(PscPmModule*);
void pscPmModuleClose(PscPmModule*);
Result eventCreate(Event*, bool);
Result eventFire(Event*);
Result threadCreate(Thread*, void (*)(void*), void*, void*, size_t, int, int);
Result threadStart(Thread*);
Result threadWaitForExit(Thread*);
Result threadClose(Thread*);
void diagAbortWithResult(Result);
inline Waiter waiterForEvent(Event* e) { return {e->revent}; }
struct Mutex {};
inline void mutexInit(Mutex*) {}
inline void mutexLock(Mutex*) {}
inline bool mutexTryLock(Mutex*) { return true; }
inline void mutexUnlock(Mutex*) {}

struct AudioOutBuffer {
    AudioOutBuffer* next;
    void* buffer;
    u64 buffer_size;
    u64 data_size;
    u64 data_offset;
};

enum { PcmFormat_Int16 = 2, SfOutHandleAttr_HipcCopy = 1, SfBufferAttr_HipcAutoSelect = 0x40, SfBufferAttr_Out = 2 };
struct HostDispatch {
    unsigned buffer_attrs[1]{};
    struct { void* ptr; size_t size; } buffers[1]{};
    unsigned out_handle_attrs[1]{};
    Handle* out_handles{};
};

Service* audoutGetServiceSession_AudioOut();
Result hostDispatch(unsigned id, void* out, HostDispatch p);
#define serviceDispatch(srv, id, ...) (static_cast<void>(srv), hostDispatch(id, nullptr, HostDispatch{__VA_ARGS__}))
#define serviceDispatchOut(srv, id, out, ...) (static_cast<void>(srv), hostDispatch(id, &(out), HostDispatch{__VA_ARGS__}))

Result audoutInitialize();
void audoutExit();
u32 audoutGetSampleRate();
u32 audoutGetChannelCount();
u32 audoutGetPcmFormat();
Result audoutStartAudioOut();
Result audoutStopAudioOut();
Result audoutAppendAudioOutBuffer(AudioOutBuffer* buffer);
Result audoutContainsAudioOutBuffer(AudioOutBuffer* buffer, bool* contains);
Result audoutFlushAudioOutBuffers(bool* flushed);
Result audoutGetAudioOutPlayedSampleCount(u64*);
Result audoutSetAudioOutVolume(float volume);
void eventLoadRemote(Event* event, Handle handle, bool autoclear);
bool eventActive(Event* event);
u64 armGetSystemTick();
u64 armGetSystemTickFreq();
inline u64 armTicksToNs(u64 ticks) { return ticks; }
enum HidNpadButton : u64 {
    HidNpadButton_Plus = 1ull << 10, HidNpadButton_Minus = 1ull << 11,
    HidNpadButton_Left = 1ull << 12, HidNpadButton_Up = 1ull << 13,
    HidNpadButton_Right = 1ull << 14, HidNpadButton_Down = 1ull << 15,
};
constexpr unsigned HidNpadIdType_Handheld = 0x20;
struct PadState { unsigned index; u64 buttons; };
Result hidInitialize();
void hidExit();
void padInitializeWithMask(PadState*, u64);
void padUpdate(PadState*);
inline bool padIsConnected(const PadState*) { return true; }
inline u64 padGetButtons(const PadState* pad) { return pad->buttons; }
void svcSleepThread(s64 ns);
void eventClose(Event* event);
Result eventWait(Event* event, u64 timeout);
Result waitObjects(s32* index, const Waiter* waiters, s32 count, u64 timeout);
#endif
