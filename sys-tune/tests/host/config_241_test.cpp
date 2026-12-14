#include "config/config.hpp"
#include "config_file.hpp"
#include <cassert>
#include <map>
#include <string>
#include <vector>

namespace {
using tune::config_file::Path;
using tune::config_file::Backup;
using tune::config_file::Missing;
constexpr char Work[] = "/config/sys-tune/config.sleep-work.ini";
constexpr char HotkeyWork[] = "/config/sys-tune/config.hotkeys-work.ini";
constexpr char SaveWork[] = "/config/sys-tune/config.save-work.ini";
constexpr Result Failure = MAKERESULT(2, 99);
std::map<std::string, std::string> files;
std::vector<std::string> folders;
bool writeOk = true, renameOk = true;
bool failBackupDelete = false;
}

namespace sdmc {
Result CreateFolder(const char* path) { folders.emplace_back(path); return 0; }
}

Result fsOpenSdCardFileSystem(FsFileSystem*) { return 0; }
void fsFsClose(FsFileSystem*) {}
Result fsFsGetEntryType(FsFileSystem*, const char* path, FsDirEntryType* type) {
    *type = FsDirEntryType_File;
    return files.contains(path) ? 0 : Missing;
}
Result fsFsCreateFile(FsFileSystem*, const char* path, s64 size, u32) {
    return files.emplace(path, std::string(size, '\0')).second ? 0 : Failure;
}
Result fsFsDeleteFile(FsFileSystem*, const char* path) {
    if (failBackupDelete && !std::strcmp(path, Backup) && files.contains(path)) return Failure;
    return files.erase(path) ? 0 : Missing;
}
Result fsFsRenameFile(FsFileSystem*, const char* from, const char* to) {
    if ((!renameOk && (!std::strcmp(from, Work) || !std::strcmp(from, HotkeyWork) || !std::strcmp(from, SaveWork))) || files.contains(to))
        return Failure;
    auto node = files.extract(from);
    if (node.empty())
        return Missing;
    node.key() = to;
    files.insert(std::move(node));
    return 0;
}
Result fsFsOpenFile(FsFileSystem*, const char* path, u32, FsFile* file) {
    const auto found = files.find(path);
    if (found == files.end())
        return Missing;
    file->stream = &found->second;
    return 0;
}
Result fsFileRead(FsFile* file, s64 offset, void* destination, u64 requested, u32, u64* bytes) {
    *bytes = static_cast<std::string*>(file->stream)->copy(static_cast<char*>(destination), requested, offset);
    return 0;
}
Result fsFileWrite(FsFile* file, s64 offset, const void* source, u64 bytes, u32) {
    auto& stored = *static_cast<std::string*>(file->stream);
    assert(size_t(offset) == stored.size());
    stored.append(static_cast<const char*>(source), bytes);
    return 0;
}
Result fsFileFlush(FsFile*) { return 0; }
Result fsFileGetSize(FsFile* file, s64* bytes) { *bytes = static_cast<std::string*>(file->stream)->size(); return 0; }
void fsFileClose(FsFile*) {}

extern "C" long ini_getl(const char* section, const char* key, long fallback, const char* path) {
    (void)section;
    const auto entry = std::string(key) + '=';
    const auto found = files.find(path);
    if (found == files.end())
        return fallback;
    const auto at = found->second.find(entry);
    return at == std::string::npos ? fallback : found->second[at + entry.size()] - '0';
}
extern "C" int ini_getbool(const char* section, const char* key, int fallback, const char* path) {
    return ini_getl(section, key, fallback, path) != 0;
}
extern "C" int ini_putl(const char* section, const char* key, long value, const char* path) {
    (void)section;
    assert(!std::strcmp(path, Work) || !std::strcmp(path, HotkeyWork) || !std::strcmp(path, SaveWork));
    const auto entry = std::string(key) + '=';
    auto& text = files.at(path);
    if (!writeOk) {
        text.clear();
        return 0;
    }
    if (text.empty())
        text = "[config]\n";
    const auto existing = text.find(entry);
    if (existing != std::string::npos)
        text[existing + entry.size()] = '0' + value;
    else
        text.append(entry) += std::to_string(value) + "\n";
    return 1;
}
extern "C" float ini_getf(const char*, const char*, float fallback, const char*) { return fallback; }
extern "C" int ini_putf(const char*, const char*, float, const char*) { return 1; }
extern "C" int ini_haskey(const char*, const char*, const char*) { return 0; }
extern "C" int ini_gets(const char*, const char* key, const char* fallback, char* out, int size, const char* path) {
    const auto entry = std::string(key) + '=';
    const auto found = files.find(path);
    std::string value = fallback;
    if (found != files.end()) {
        const auto at = found->second.find(entry);
        if (at != std::string::npos) {
            const auto start = at + entry.size();
            value = found->second.substr(start, found->second.find('\n', start) - start);
        }
    }
    std::snprintf(out, size, "%s", value.c_str());
    return std::strlen(out);
}
extern "C" int ini_puts(const char*, const char* key, const char* value, const char* path) {
    if (!writeOk) return 0;
    auto& text = files.at(path);
    const auto entry = std::string(key) + '=';
    const auto at = text.find(entry);
    if (at != std::string::npos) text.erase(at, text.find('\n', at) - at + 1);
    text += entry + value + "\n";
    return 1;
}

int main() {
    assert(config::get_resume_after_sleep());
    files[Path] = "[config]\nvolume=0.5\n";
    assert(config::get_resume_after_sleep());
    assert(config::set_resume_after_sleep(false) && !config::get_resume_after_sleep());
    assert(folders.size() == 2 && folders[0] == "/config" && folders[1] == "/config/sys-tune");
    const auto saved = files.at(Path);
    assert(saved == "[config]\nvolume=0.5\nresume_after_sleep=0\n");
    writeOk = false;
    assert(!config::set_resume_after_sleep(true) && files.at(Path) == saved);
    writeOk = true;
    renameOk = false;
    assert(!config::set_resume_after_sleep(true) && files.at(Path) == saved);
    renameOk = true;
    files[Backup] = saved;
    files.erase(Path);
    assert(!config::get_resume_after_sleep() && files.at(Path) == saved);
    assert(config::set_resume_after_sleep(true) && config::get_resume_after_sleep());
    assert(files.at(Path) == "[config]\nvolume=0.5\nresume_after_sleep=1\n");
    assert(!files.contains(Backup) && !files.contains(Work));
    std::puts("config: default, unchanged other key, write/publish failure, boot recovery and readback PASS");
    const auto previous = files.at(Path);
    assert(config::get_hotkey_mask() == 15);
    assert(config::set_hotkey_mask(0x0a));
    assert(config::get_hotkey_mask() == 0x0a);
    const auto withKeys = previous + "hotkeys_enabled=0\nhotkey_playback=1\nhotkey_volume=0\nhotkey_pause=1\n";
    assert(files.at(Path) == withKeys);
    assert(!config::set_hotkey_mask(0x10) && files.at(Path) == withKeys);
    writeOk = false;
    assert(!config::set_hotkey_mask(15) && files.at(Path) == withKeys);
    writeOk = true;
    renameOk = false;
    assert(!config::set_hotkey_mask(15) && files.at(Path) == withKeys);
    renameOk = true;
    files[Backup] = withKeys;
    files.erase(Path);
    assert(config::get_hotkey_mask() == 0x0a && files.at(Path) == withKeys);
    assert(config::set_hotkey_mask(15) && config::get_hotkey_mask() == 15);
    assert(!files.contains(Backup) && !files.contains(HotkeyWork));
    failBackupDelete = true;
    assert(config::set_hotkey_mask(10));
    assert(files.contains(Backup));
    failBackupDelete = false;
    assert(config::set_resume_after_sleep(false));
    assert(config::set_hotkey_mask(15));
    assert(!files.contains(Backup));
    TuneConfigSaveV1 command{TuneConfigSaveVersion, TuneConfigDseeProfile, 1, 0, {}};
    const auto beforeSave = files.at(Path);
    assert(config::save(command));
    assert(files.at(Path).find(beforeSave) == 0);
    assert(files.at(Path).find("dsee_mode=0\n") != std::string::npos);
    assert(files.at(Path).find("dsee_enabled=1\n") != std::string::npos);
    const auto afterSave = files.at(Path);
    writeOk = false;
    assert(!config::save(command) && files.at(Path) == afterSave);
    writeOk = true;
    renameOk = false;
    assert(!config::save(command) && files.at(Path) == afterSave);
    renameOk = true;
    command.setting = TuneConfigStartup;
    command.value = 0;
    std::strcpy(command.path, "/music/test.mp3");
    assert(config::save(command));
    assert(files.at(Path).find("load_path=/music/test.mp3\n") != std::string::npos);
    std::strcpy(command.path, "relative");
    assert(!config::valid_save(command));
    std::strcpy(command.path, "/bad\npath");
    assert(!config::valid_save(command));
    std::memset(command.path, 'x', sizeof(command.path));
    assert(!config::valid_save(command));
    command = {TuneConfigSaveVersion, TuneConfigRepeat, 3, 0, {}};
    assert(!config::valid_save(command));
    command = {TuneConfigSaveVersion, TuneConfigToggleBackground, 0, 0, {}};
    assert(config::save(command));
    assert(files.at(Path).find("default=0\n") != std::string::npos);
    assert(config::save(command));
    assert(files.at(Path).find("default=1\n") != std::string::npos);
    std::puts("config hotkeys: four keys, defaults, readback, rollback and recovery after backup deletion failure PASS");
}
