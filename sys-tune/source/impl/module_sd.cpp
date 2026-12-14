#include "sdmc/sdmc.hpp"
#include "../tune_result.hpp"

#include <cstring>

namespace sdmc {
namespace {

FsFileSystem filesystem;

// libnx sends a fixed-size FS path. Use invocation-local storage to keep
// simultaneous AudioOut, IPC and configuration-thread paths independent.
struct FsPath {
    char data[FS_MAX_PATH]{};

    bool Set(const char* path) {
        const size_t len = std::strlen(path);
        if (len >= sizeof(data)) {
            return false;
        }
        std::memcpy(data, path, len);
        return true;
    }
};

}

Result Open() {
    return fsOpenSdCardFileSystem(&filesystem);
}

void Close() {
    fsFsClose(&filesystem);
}

Result OpenFile(FsFile* file, const char* path, int mode) {
    FsPath name;
    R_UNLESS(name.Set(path), tune::InvalidPath);
    return fsFsOpenFile(&filesystem, name.data, mode, file);
}

Result OpenDir(FsDir* dir, const char* path, int mode) {
    FsPath name;
    R_UNLESS(name.Set(path), tune::InvalidPath);
    return fsFsOpenDirectory(&filesystem, name.data, mode, dir);
}

Result GetType(const char* path, FsDirEntryType* type) {
    FsPath name;
    R_UNLESS(name.Set(path), tune::InvalidPath);
    return fsFsGetEntryType(&filesystem, name.data, type);
}

bool FileExists(const char* path) {
    FsDirEntryType type;
    return R_SUCCEEDED(GetType(path, &type)) && type == FsDirEntryType_File;
}

Result CreateFolder(const char* path) {
    FsPath name;
    R_UNLESS(name.Set(path), tune::InvalidPath);
    return fsFsCreateDirectory(&filesystem, name.data);
}

}
