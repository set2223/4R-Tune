#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;
typedef uint32_t Result;
typedef uint32_t Handle;

#define FS_MAX_PATH 0x301
#define CUR_THREAD_HANDLE 0
#define MAKERESULT(module, desc) ((Result)((module) | ((desc) << 9)))
#define R_SUCCEEDED(rc) ((rc) == 0)
#define R_FAILED(rc) ((rc) != 0)
#define R_VALUE(rc) ((rc) & 0x3fffff)
#define R_MODULE(rc) ((rc) & 0x1ff)
#define R_DESCRIPTION(rc) (((rc) >> 9) & 0x1fff)

typedef struct { int unused; } Thread, Mutex, UEvent, FsFileSystem;
typedef struct { void* data; } FsFile, FsDir;
typedef enum { FsDirEntryType_Dir, FsDirEntryType_File } FsDirEntryType;
typedef struct { char name[FS_MAX_PATH]; FsDirEntryType type; } FsDirectoryEntry;
enum { FsOpenMode_Read = 1, FsOpenMode_Write = 2, FsOpenMode_Append = 4 };
enum { FsReadOption_None, FsWriteOption_None = 0 };
enum { FsDirOpenMode_ReadDirs = 1, FsDirOpenMode_ReadFiles = 2, FsDirOpenMode_NoFileSize = 4 };

Result fsInitialize(void);
void fsExit(void);
Result fsOpenSdCardFileSystem(FsFileSystem*);
void fsFsClose(FsFileSystem*);
Result fsFsCreateDirectory(FsFileSystem*, const char*);
Result fsFsOpenDirectory(FsFileSystem*, const char*, int, FsDir*);
Result fsDirRead(FsDir*, s64*, u64, FsDirectoryEntry*);
void fsDirClose(FsDir*);
Result fsFsGetEntryType(FsFileSystem*, const char*, FsDirEntryType*);
Result fsFsOpenFile(FsFileSystem*, const char*, int, FsFile*);
Result fsFsCreateFile(FsFileSystem*, const char*, s64, int);
Result fsFsDeleteFile(FsFileSystem*, const char*);
Result fsFsRenameFile(FsFileSystem*, const char*, const char*);
void fsFileClose(FsFile*);
Result fsFileGetSize(FsFile*, s64*);
Result fsFileRead(FsFile*, s64, void*, u64, int, u64*);
Result fsFileWrite(FsFile*, s64, const void*, u64, int);
Result fsFileFlush(FsFile*);

void mutexInit(Mutex*);
void mutexLock(Mutex*);
void mutexUnlock(Mutex*);
void ueventCreate(UEvent*, bool);
void ueventSignal(UEvent*);
UEvent* waiterForUEvent(UEvent*);
Result waitSingle(UEvent*, u64);
Result threadCreate(Thread*, void (*)(void*), void*, void*, size_t, int, int);
Result threadStart(Thread*);
Result threadClose(Thread*);
Result threadWaitForExit(Thread*);
Result svcGetThreadPriority(s32*, Handle);
Result pmdmntGetProcessId(u64*, u64);
Result pmdmntGetApplicationProcessId(u64*);
u64 armGetSystemTick(void);
u64 armGetSystemTickFreq(void);
void armDCacheFlush(void*, size_t);

#ifdef __cplusplus
}
#endif
