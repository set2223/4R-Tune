#pragma once

#include <switch.h>
#include <string_view>

namespace tune::counts {

Result RecoverReset(FsFileSystem& sd);
Result StoreReset(FsFileSystem& sd);
Result StoreCount(FsFileSystem& sd, std::string_view path);

}
