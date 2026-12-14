#include "config.hpp"
#include "sdmc/sdmc.hpp"
#include "minIni/minIni.h"
#include "config_file.hpp"
#include "hotkeys_wire.h"
#include <cstdio>
#include <mutex>
#include <cstring>

namespace config {

namespace {

constexpr auto& CONFIG_PATH = tune::config_file::Path;
constexpr char ResumeWorkPath[FS_MAX_PATH] = "/config/sys-tune/config.sleep-work.ini";
constexpr char HotkeyWorkPath[FS_MAX_PATH] = "/config/sys-tune/config.hotkeys-work.ini";
constexpr char SaveWorkPath[FS_MAX_PATH] = "/config/sys-tune/config.save-work.ini";
constexpr const char* HotkeyKeys[]{"hotkeys_enabled", "hotkey_playback", "hotkey_volume", "hotkey_pause"};

struct ConfigWriteLock {
    Mutex mutex{};
    void lock() { mutexLock(&mutex); }
    void unlock() { mutexUnlock(&mutex); }
};

ConfigWriteLock config_write_lock;

void create_config_dir() {
    /* Creating directory on every set call looks sus, but the user may delete the dir */
    /* whilst the sys-mod is running and then any changes made via the overlay */
    /* is lost, which sucks. */
    sdmc::CreateFolder("/config");
    sdmc::CreateFolder("/config/sys-tune");
}

auto get_tid_str(u64 tid) -> const char* {
    static char buf[21]{};
    std::sprintf(buf, "%016lX", tid);
    return buf;
}

void recover_config() {
    FsFileSystem sd{};
    if (R_SUCCEEDED(fsOpenSdCardFileSystem(&sd))) {
        tune::config_file::Recover(sd);
        fsFsClose(&sd);
    }
}

template<class Write>
bool update_config(const char* path, Write write) {
    std::scoped_lock lock(config_write_lock);
    create_config_dir();
    FsFileSystem sd{};
    if (R_FAILED(fsOpenSdCardFileSystem(&sd)))
        return false;
    tune::config_file::Recover(sd);
    const bool saved = tune::config_file::Update(sd, path, write);
    fsFsClose(&sd);
    return saved;
}

bool write_config_bit(const char* path, const char* key, bool value) {
    return ini_putl("config", key, value, path) && ini_getl("config", key, -1, path) == value;
}

}

bool valid_save(const TuneConfigSaveV1& c) {
    if (c.version != TuneConfigSaveVersion || !std::memchr(c.path, 0, sizeof(c.path))) return false;
    if (c.setting == TuneConfigStartup) {
        return c.value == 0 && c.value2 == 0 && (!c.path[0] || c.path[0] == '/') &&
               !std::strchr(c.path, '\r') && !std::strchr(c.path, '\n');
    }
    if (c.path[0]) return false;
    switch (c.setting) {
        case TuneConfigDseeProfile: return c.value <= 1 && c.value2 <= 1;
        case TuneConfigDseeGain:
        case TuneConfigShuffle: return c.value <= 1 && c.value2 == 0;
        case TuneConfigRepeat: return c.value <= 2 && c.value2 == 0;
        case TuneConfigToggleBackground: return c.value == 0 && c.value2 == 0;
        default: return false;
    }
}

bool save(const TuneConfigSaveV1& c) {
    if (!valid_save(c)) return false;
    return update_config(SaveWorkPath, [&] {
        const auto write = [&](const char* section, const char* key, long value) {
            return ini_putl(section, key, value, SaveWorkPath) &&
                   ini_getl(section, key, -1, SaveWorkPath) == value;
        };
        switch (c.setting) {
            case TuneConfigDseeProfile:
                return write("dsee", "dsee_mode", c.value2) && write("dsee", "dsee_enabled", c.value);
            case TuneConfigDseeGain: return write("dsee", "dsee_gain_comp", c.value);
            case TuneConfigRepeat: return write("config", "repeat", c.value);
            case TuneConfigShuffle: return write("config", "shuffle", c.value);
            case TuneConfigToggleBackground:
                return write("title", "default", !ini_getbool("title", "default", true, SaveWorkPath));
            case TuneConfigStartup: {
                char result[sizeof(c.path)]{};
                return ini_puts("config", "load_path", c.path, SaveWorkPath) &&
                       ini_gets("config", "load_path", "", result, sizeof(result), SaveWorkPath) == int(std::strlen(c.path)) &&
                       std::strcmp(result, c.path) == 0;
            }
        }
        return false;
    });
}

bool get_resume_after_sleep() {
    std::scoped_lock lock(config_write_lock);
    recover_config();
    return ini_getbool("config", "resume_after_sleep", true, CONFIG_PATH);
}

bool set_resume_after_sleep(bool value) {
    return update_config(ResumeWorkPath, [&] {
        return write_config_bit(ResumeWorkPath, "resume_after_sleep", value);
    });
}

u8 get_hotkey_mask() {
    std::scoped_lock lock(config_write_lock);
    recover_config();
    u8 mask = 0;
    for (unsigned i = 0; i < std::size(HotkeyKeys); ++i) {
        if (ini_getbool("config", HotkeyKeys[i], true, CONFIG_PATH))
            mask |= 1u << i;
    }
    return mask;
}

bool set_hotkey_mask(u8 mask) {
    if (mask & ~TuneHotkeyMask)
        return false;
    return update_config(HotkeyWorkPath, [&] {
        for (unsigned i = 0; i < std::size(HotkeyKeys); ++i) {
            if (!write_config_bit(HotkeyWorkPath, HotkeyKeys[i], mask & (1u << i)))
                return false;
        }
        return true;
    });
}

auto get_shuffle() -> bool {
    std::scoped_lock lock(config_write_lock);
    return ini_getbool("config", "shuffle", false, CONFIG_PATH);
}

void set_shuffle(bool value) {
    std::scoped_lock lock(config_write_lock);
    create_config_dir();
    ini_putl("config", "shuffle", value, CONFIG_PATH);
}

auto get_repeat() -> int {
    std::scoped_lock lock(config_write_lock);
    return ini_getl("config", "repeat", 1, CONFIG_PATH);
}

void set_repeat(int value) {
    std::scoped_lock lock(config_write_lock);
    create_config_dir();
    ini_putl("config", "repeat", value, CONFIG_PATH);
}

auto get_volume() -> float {
    std::scoped_lock lock(config_write_lock);
    return ini_getf("config", "volume", 1.f, CONFIG_PATH);
}

void set_volume(float value) {
    std::scoped_lock lock(config_write_lock);
    create_config_dir();
    ini_putf("config", "volume", value, CONFIG_PATH);
}

auto has_title_enabled(u64 tid) -> bool {
    std::scoped_lock lock(config_write_lock);
    return ini_haskey("title", get_tid_str(tid), CONFIG_PATH);
}

auto get_title_enabled(u64 tid) -> bool {
    std::scoped_lock lock(config_write_lock);
    return ini_getbool("title", get_tid_str(tid), true, CONFIG_PATH);
}

auto get_title_enabled_with_default(u64 tid) -> bool {
    std::scoped_lock lock(config_write_lock);
    const char* key = get_tid_str(tid);
    return ini_getbool("title", ini_haskey("title", key, CONFIG_PATH) ? key : "default", true, CONFIG_PATH);
}

void set_title_enabled(u64 tid, bool value) {
    std::scoped_lock lock(config_write_lock);
    create_config_dir();
    ini_putl("title", get_tid_str(tid), value, CONFIG_PATH);
}

auto get_title_enabled_default() -> bool {
    std::scoped_lock lock(config_write_lock);
    return ini_getbool("title", "default", true, CONFIG_PATH);
}

void set_title_enabled_default(bool value) {
    std::scoped_lock lock(config_write_lock);
    create_config_dir();
    ini_putl("title", "default", value, CONFIG_PATH);
}

auto has_title_volume(u64 tid) -> bool {
    std::scoped_lock lock(config_write_lock);
    return ini_haskey("volume", get_tid_str(tid), CONFIG_PATH);
}

auto get_title_volume(u64 tid) -> float {
    std::scoped_lock lock(config_write_lock);
    return ini_getf("volume", get_tid_str(tid), 1.f, CONFIG_PATH);
}

void set_title_volume(u64 tid, float value) {
    std::scoped_lock lock(config_write_lock);
    create_config_dir();
    ini_putf("volume", get_tid_str(tid), value, CONFIG_PATH);
}

auto get_default_title_volume() -> float {
    std::scoped_lock lock(config_write_lock);
    return ini_getf("config", "global_volume", 1.f, CONFIG_PATH);
}

void set_default_title_volume(float value) {
    std::scoped_lock lock(config_write_lock);
    create_config_dir();
    ini_putf("config", "global_volume", value, CONFIG_PATH);
}

auto get_load_path(char* out, int max_len) -> int {
    std::scoped_lock lock(config_write_lock);
    return ini_gets("config", "load_path", "", out, max_len, CONFIG_PATH);
}

void set_load_path(const char* path) {
    std::scoped_lock lock(config_write_lock);
    create_config_dir();
    ini_puts("config", "load_path", path, CONFIG_PATH);
}

}
