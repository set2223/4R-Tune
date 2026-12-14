#pragma once

#include "playcount_format.hpp"
#include <switch.h>

namespace tune::counts {

inline constexpr char MainPath[FS_MAX_PATH] = "/config/sys-tune/playcounts.tsv";
inline constexpr char BackPath[FS_MAX_PATH] = "/config/sys-tune/playcounts.tsv.bak";
inline constexpr char TempPath[FS_MAX_PATH] = "/config/sys-tune/playcounts.tsv.tmp";
inline constexpr char ResetPath[FS_MAX_PATH] = "/config/sys-tune/playcounts.tsv.reset";
inline constexpr Result Missing = MAKERESULT(2, 1);

inline bool ReadAt(void* file, uint64_t offset, void* dst, size_t bytes) {
    u64 read = 0;
    return R_SUCCEEDED(fsFileRead(static_cast<FsFile*>(file), offset, dst, bytes, FsReadOption_None, &read))
        && read == bytes;
}

// Inspect the tombstone before reading either copy. During normal publishing
// there is a short window where the complete previous snapshot is in .bak.
inline Result OpenSnapshot(FsFileSystem& sd, FsFile& file, bool& opened) {
    opened = false;
    FsDirEntryType type{};
    Result rc = fsFsGetEntryType(&sd, ResetPath, &type);
    if (rc != Missing) {
        return rc;
    }
    rc = fsFsOpenFile(&sd, MainPath, FsOpenMode_Read, &file);
    if (rc == Missing) {
        rc = fsFsOpenFile(&sd, BackPath, FsOpenMode_Read, &file);
    }
    opened = R_SUCCEEDED(rc);
    return rc == Missing ? 0 : rc;
}

}
