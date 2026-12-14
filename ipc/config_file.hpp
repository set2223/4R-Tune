#pragma once

#include <algorithm>
#include <cstring>
#include <optional>
#include <switch.h>

namespace tune::config_file {

inline constexpr char Path[FS_MAX_PATH] = "/config/sys-tune/config.ini";
inline constexpr char Backup[FS_MAX_PATH] = "/config/sys-tune/config.dsee-backup.ini";
inline constexpr s64 Limit = 64 * 1024;
inline constexpr Result Missing = MAKERESULT(2, 1);

inline void Recover(FsFileSystem& sd) {
    FsDirEntryType type;
    if (R_FAILED(fsFsGetEntryType(&sd, Backup, &type)) || type != FsDirEntryType_File)
        return;
    const Result path_result = fsFsGetEntryType(&sd, Path, &type);
    if (path_result == Missing)
        fsFsRenameFile(&sd, Backup, Path);
    else if (R_SUCCEEDED(path_result) && type == FsDirEntryType_File)
        fsFsDeleteFile(&sd, Backup);
}

struct Digest {
    u64 hash = 14695981039346656037ull;
    s64 size = -1;
    bool operator==(const Digest&) const = default;
};

inline std::optional<Digest> Read(FsFileSystem& sd, const char* path, FsFile* copy = nullptr) {
    FsFile input{};
    const Result rc = fsFsOpenFile(&sd, path, FsOpenMode_Read, &input);
    if (rc == Missing)
        return Digest{};
    if (R_FAILED(rc))
        return {};
    Digest digest;
    bool ok = R_SUCCEEDED(fsFileGetSize(&input, &digest.size)) && digest.size >= 0 && digest.size <= Limit;
    unsigned char data[1024];
    for (s64 offset = 0; ok && offset < digest.size;) {
        const auto count = std::min<s64>(sizeof(data), digest.size - offset);
        u64 got = 0;
        ok = R_SUCCEEDED(fsFileRead(&input, offset, data, count, FsReadOption_None, &got)) && got == u64(count);
        if (!ok)
            break;
        for (unsigned i = 0; i < got; ++i)
            digest.hash = (digest.hash ^ data[i]) * 1099511628211ull;
        if (copy)
            ok = R_SUCCEEDED(fsFileWrite(copy, offset, data, count, FsWriteOption_None));
        offset += count;
    }
    fsFileClose(&input);
    return ok ? std::optional(digest) : std::nullopt;
}

// minIni edits the private copy. The original survives a failed write,
// a conflicting edit detected before publication, or a failed final rename.
template<class Write>
bool Update(FsFileSystem& sd, const char* work, Write write) {
    const auto remove = [&](const char* path) {
        const auto rc = fsFsDeleteFile(&sd, path);
        return R_SUCCEEDED(rc) || rc == Missing;
    };
    const auto rename = [&](const char* from, const char* to) {
        return R_SUCCEEDED(fsFsRenameFile(&sd, from, to));
    };
    FsDirEntryType type;
    const auto backup_result = fsFsGetEntryType(&sd, Backup, &type);
    if (backup_result != Missing) {
        if (R_FAILED(backup_result) || type != FsDirEntryType_File ||
            R_FAILED(fsFsGetEntryType(&sd, Path, &type)) || type != FsDirEntryType_File || !remove(Backup))
            return false;
    }
    char minini_work[FS_MAX_PATH]{};
    const size_t length = std::strlen(work);
    std::memcpy(minini_work, work, length);
    minini_work[length - 1] = '~'; // minIni's temporary file naming convention.
    if (!remove(work) || !remove(minini_work) || R_FAILED(fsFsCreateFile(&sd, work, 0, 0)))
        return false;
    FsFile copy{};
    if (R_FAILED(fsFsOpenFile(&sd, work, FsOpenMode_Write | FsOpenMode_Append, &copy))) {
        remove(work);
        return false;
    }
    const auto original = Read(sd, Path, &copy);
    const bool copied = original && R_SUCCEEDED(fsFileFlush(&copy));
    fsFileClose(&copy);
    bool written = copied && write();
    if (written) {
        written = R_SUCCEEDED(fsFsOpenFile(&sd, work, FsOpenMode_Write, &copy));
        if (written) {
            written = R_SUCCEEDED(fsFileFlush(&copy));
            fsFileClose(&copy);
        }
    }
    bool published = false;
    if (written && Read(sd, Path) == original) {
        if (original->size < 0) {
            published = rename(work, Path);
        } else if (rename(Path, Backup)) {
            published = Read(sd, Backup) == original && rename(work, Path);
            if (published)
                remove(Backup);
            else
                rename(Backup, Path);
        }
    }
    remove(work);
    remove(minini_work);
    return published;
}

} // namespace tune::config_file
