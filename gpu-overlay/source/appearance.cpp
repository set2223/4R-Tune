#include "appearance.hpp"

#include <switch.h>
#include <minIni.h>

namespace stage1 {
namespace {

struct IniText {
    std::array<char, 64> bytes{};
    operator std::string_view() const { return bytes.data(); }
};

IniText iniText(const char* section, const char* key, const char* file) {
    IniText value;
    ini_gets(section, key, "", value.bytes.data(), value.bytes.size(), file);
    return value;
}

bool exists(const char* path) {
    FsFileSystem sd{};
    if (R_FAILED(fsOpenSdCardFileSystem(&sd)))
        return false;
    FsDirEntryType type{};
    const bool file = R_SUCCEEDED(fsFsGetEntryType(&sd, path, &type)) && type == FsDirEntryType_File;
    fsFsClose(&sd);
    return file;
}

} // namespace

Appearance readAppearance() {
    constexpr char current[] = "/config/sys-tune/ui.ini";
    constexpr char backup[] = "/config/sys-tune/ui.ini.bak";
    const char* file = exists(current) ? current : backup;
    return parseAppearance(iniText("appearance", "theme", file),
        iniText("appearance", "gradient", file), iniText("appearance", "window_border", file),
        iniText("appearance", "ui_gradient", file));
}

AppearanceSystem readAppearanceSystem() {
    return {systemGradient(iniText("tesla", "switch_2_style", "/config/tesla/config.ini"))};
}

} // namespace stage1
