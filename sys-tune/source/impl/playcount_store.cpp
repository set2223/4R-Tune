#include "playcount_store.hpp"
#include "../tune_result.hpp"
#include "playcount_fs.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace tune::counts {
namespace {

constexpr char ConfigRoot[FS_MAX_PATH] = "/config";
constexpr char ConfigDir[FS_MAX_PATH] = "/config/sys-tune";
constexpr Result AlreadyExists = MAKERESULT(2, 2);

Result Erase(FsFileSystem& sd, const char* path) {
    const auto rc = fsFsDeleteFile(&sd, path);
    return rc == Missing ? 0 : rc;
}

Result EnsureDir(FsFileSystem& sd, const char* path) {
    const auto rc = fsFsCreateDirectory(&sd, path);
    return rc == AlreadyExists ? 0 : rc;
}

struct Input {
    FsFile file{};
    s64 bytes{};
    bool opened{};

    Result Open(FsFileSystem& sd) {
        R_TRY(OpenSnapshot(sd, file, opened));
        return opened ? fsFileGetSize(&file, &bytes) : 0;
    }
    void Close() {
        if (opened) {
            fsFileClose(&file);
            opened = false;
        }
    }
    ~Input() { Close(); }
};

class Temporary {
public:
    explicit Temporary(FsFileSystem& sd) : sd_(sd) {}
    ~Temporary() { Close(); }

    Result Open() {
        R_TRY(EnsureDir(sd_, ConfigRoot));
        R_TRY(EnsureDir(sd_, ConfigDir));
        R_TRY(Erase(sd_, TempPath));
        R_TRY(fsFsCreateFile(&sd_, TempPath, 0, 0));
        const Result rc = fsFsOpenFile(&sd_, TempPath, FsOpenMode_Write | FsOpenMode_Append, &file_);
        opened_ = R_SUCCEEDED(rc);
        return rc;
    }

    Result Add(Row row) {
        if (sizeof(buffer_) - used_ < LineBytes + 1) {
            R_TRY(Write());
        }
        const int size = std::snprintf(buffer_ + used_, sizeof(buffer_) - used_,
            "%" PRIu64 "\t%" PRIu64 "\tsdmc:%.*s", row.rank.count, row.rank.sequence,
            static_cast<int>(row.path.size()), row.path.data());
        R_UNLESS(size > 0 && size <= static_cast<int>(LineBytes), InvalidArgument);
        used_ += size;
        buffer_[used_++] = '\n';
        return 0;
    }

    Result FlushAndVerify() {
        R_TRY(Write());
        R_TRY(fsFileFlush(&file_));
        Close(); // libnx exposes no close result. Verify the closed file.
        FsFile check{};
        R_TRY(fsFsOpenFile(&sd_, TempPath, FsOpenMode_Read, &check));
        s64 size = 0;
        const Result rc = fsFileGetSize(&check, &size);
        fsFileClose(&check);
        R_TRY(rc);
        R_UNLESS(size == offset_, FileOpenFailure);
        return 0;
    }

private:
    Result Write() {
        if (used_) {
            R_TRY(fsFileWrite(&file_, offset_, buffer_, used_, FsWriteOption_None));
            offset_ += used_;
            used_ = 0;
        }
        return 0;
    }

    void Close() {
        if (opened_) {
            fsFileClose(&file_);
            opened_ = false;
        }
    }

    FsFileSystem& sd_;
    FsFile file_{};
    s64 offset_{};
    size_t used_{};
    bool opened_{};
    char buffer_[2048];
};

Result Publish(FsFileSystem& sd) {
    FsDirEntryType type{};
    const Result present = fsFsGetEntryType(&sd, MainPath, &type);
    if (present != Missing) {
        R_TRY(present);
        R_UNLESS(type == FsDirEntryType_File, InvalidPath);
        R_TRY(Erase(sd, BackPath));
        R_TRY(fsFsRenameFile(&sd, MainPath, BackPath));
    }
    // Leave the last good backup in place on failure. The next reader or
    // writer opens it if the primary name is absent.
    R_TRY(fsFsRenameFile(&sd, TempPath, MainPath));
    return fsFsCommit(&sd);
}

}

Result RecoverReset(FsFileSystem& sd) {
    FsDirEntryType type{};
    const Result rc = fsFsGetEntryType(&sd, ResetPath, &type);
    if (rc == Missing) {
        return 0;
    }
    R_TRY(rc);
    R_UNLESS(type == FsDirEntryType_File, InvalidPath);
    // Keep the empty snapshot addressable via the marker until both older
    // names are gone and that directory state has been committed.
    R_TRY(fsFsCommit(&sd));
    R_TRY(Erase(sd, BackPath));
    R_TRY(Erase(sd, MainPath));
    R_TRY(fsFsCommit(&sd));
    R_TRY(fsFsRenameFile(&sd, ResetPath, MainPath));
    return fsFsCommit(&sd);
}

Result StoreReset(FsFileSystem& sd) {
    R_TRY(RecoverReset(sd));
    Temporary temp(sd);
    R_TRY(temp.Open());
    R_TRY(temp.FlushAndVerify());
    R_TRY(fsFsRenameFile(&sd, TempPath, ResetPath));
    return RecoverReset(sd);
}

Result StoreCount(FsFileSystem& sd, std::string_view path) {
    R_UNLESS(ValidPath(path), InvalidPath);
    R_TRY(RecoverReset(sd));
    Input in;
    R_TRY(in.Open(sd));
    R_UNLESS(in.bytes >= 0, FileOpenFailure);
    size_t rows = 0;
    size_t evict = 0;
    Rank rarest{UINT64_MAX, UINT64_MAX};
    uint64_t sequence = 0, count = 0;
    {
        Lines lines(&in.file, in.bytes, ReadAt);
        Row row;
        while (rows < RecordLimit && lines.Next(row)) {
            sequence = std::max(sequence, row.rank.sequence);
            if (row.path == path) {
                count = std::max(count, row.rank.count);
            }
            if (Higher(rarest, row.rank)) {
                rarest = row.rank;
                evict = rows;
            }
            ++rows;
        }
        R_UNLESS(!lines.Failed(), FileOpenFailure);
    }
    R_UNLESS(sequence != UINT64_MAX, OutOfRange);
    const bool full = !count && rows == RecordLimit;
    Temporary temp(sd);
    R_TRY(temp.Open());
    {
        Lines lines(&in.file, in.bytes, ReadAt);
        Row row;
        for (size_t i = 0; i < rows; ++i) {
            R_UNLESS(lines.Next(row), FileOpenFailure);
            if (row.path != path && !(full && i == evict)) {
                R_TRY(temp.Add(row));
            }
        }
    }
    R_TRY(temp.Add({{count + (count != UINT64_MAX), sequence + 1}, path}));
    R_TRY(temp.FlushAndVerify());
    in.Close();
    return Publish(sd);
}

}
