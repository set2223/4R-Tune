#include <cstdarg>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#define private public
#include "tune_client.hpp"
#ifndef TEST_GPU6
#include "media_worker.hpp"
#endif
#undef private
#include "tune_client.cpp"
#include "tune_playlist.cpp"
#ifndef TEST_GPU6
#include "media_worker.cpp"
#endif

namespace host {
constexpr Result missing = MAKERESULT(2, 1), io = MAKERESULT(2, 2);
constexpr Result disconnected = MAKERESULT(1, 123);
std::map<std::string, std::string, std::less<>> files;
std::set<std::string, std::less<>> dirs;
bool hostUnsortedDirectory = false;
bool hostCacheWritable = false;
void (*hostCacheCreate)(const char*) = nullptr;
const std::string* hostWatchedFile = nullptr;
unsigned hostWatchedReads = 0, hostFsStorageDepth = 0;
// Model allocations internal to a host filesystem, which libnx handles in the FS service.
struct HostFsStorage {
    HostFsStorage() { ++hostFsStorageDepth; }
    ~HostFsStorage() { --hostFsStorageDepth; }
};
std::string failRename;
u64 now = 1000, pid = 70;
struct Directory {
    std::vector<std::pair<std::string, FsDirEntryType>> entries;
    unsigned next = 0;
};
std::vector<std::string> queue{"/zero.flac", "/one.flac", "/two.flac", "/three.flac", "/four.flac"};
unsigned index = 0, selects = 0, setShuffle = 0, selectFrame = 70000, failStep = 0;
std::vector<int> steps;
std::vector<unsigned> commands;
std::vector<unsigned> decodeEdges;
#ifdef REAL_COVER_DECODERS
u64 coverReadBytes = 0, coverMaxRead = 0;
#endif
bool play = true, online = true;
bool loseShuffleReadback = false;
bool delaySeek = false, reverseEnqueue = false;
unsigned transientTrackPolls = 0, deferredFrame = 0, trackFrames = 100000;
TuneShuffleMode shuffle = TuneShuffleMode_Off;
TuneRepeatMode repeat = TuneRepeatMode_Off;
}

using namespace host;

extern "C" {
Result fsInitialize() { return 0; }
void fsExit() {}
Result fsOpenSdCardFileSystem(FsFileSystem*) { return 0; }
void fsFsClose(FsFileSystem*) {}
Result fsFsCreateDirectory(FsFileSystem*, const char* path) { HostFsStorage stub; dirs.insert(path); return 0; }
Result fsFsOpenDirectory(FsFileSystem*, const char* path, int mode, FsDir* dir) { HostFsStorage stub;
    auto* storage = new Directory;
    const auto prefix = std::string(path) == "/" ? "/" : std::string(path) + "/";
    const auto add = [&](const std::string& name, FsDirEntryType type) {
        if (name.size() > prefix.size() && name.starts_with(prefix) && name.find('/', prefix.size()) == name.npos)
            storage->entries.emplace_back(name.substr(prefix.size()), type);
    };
    if (mode & FsDirOpenMode_ReadDirs)
        for (const auto& name : dirs)
            add(name, FsDirEntryType_Dir);
    if (mode & FsDirOpenMode_ReadFiles)
        for (const auto& [name, body] : files)
            add(name, FsDirEntryType_File);
    if (hostUnsortedDirectory)
        std::reverse(storage->entries.begin(), storage->entries.end());
    dir->data = storage;
    return 0;
}
Result fsDirRead(FsDir* dir, s64* read, u64 max, FsDirectoryEntry* out) {
    auto& storage = *static_cast<Directory*>(dir->data);
    *read = 0;
    while (u64(*read) < max && storage.next < storage.entries.size()) {
        auto& row = out[(*read)++];
        row = {};
        const auto& [name, type] = storage.entries[storage.next++];
        row.type = type;
        std::strcpy(row.name, name.c_str());
    }
    return 0;
}
void fsDirClose(FsDir* dir) { delete static_cast<Directory*>(dir->data); }
Result fsFsGetEntryType(FsFileSystem*, const char* path, FsDirEntryType* type) {
    if (files.contains(path))
        *type = FsDirEntryType_File;
    else if (dirs.contains(path))
        *type = FsDirEntryType_Dir;
    else
        return missing;
    return 0;
}
unsigned hostFileOpens = 0;
Result fsFsOpenFile(FsFileSystem*, const char* path, int, FsFile* file) {
    const auto found = files.find(path);
    if (found == files.end())
        return missing;
    ++hostFileOpens;
    file->data = &found->second;
    return 0;
}
Result fsFsCreateFile(FsFileSystem*, const char* path, s64 size, int) {
    if (std::string_view(path).starts_with("/config/sys-tune/cache/")) {
        if (hostCacheCreate)
            hostCacheCreate(path);
        if (!hostCacheWritable)
            return io;
    }
    HostFsStorage stub;
    return files.emplace(path, std::string(size, '\0')).second ? 0 : io;
}
Result fsFsDeleteFile(FsFileSystem*, const char* path) { return files.erase(path) ? 0 : missing; }
Result fsFsRenameFile(FsFileSystem*, const char* src, const char* dst) { HostFsStorage stub;
    if (failRename == src) {
        failRename.clear();
        return io;
    }
    if (files.contains(dst))
        return io;
    auto node = files.extract(src);
    if (!node)
        return missing;
    node.key() = dst;
    files.insert(std::move(node));
    return 0;
}
void fsFileClose(FsFile*) {}
Result fsFileGetSize(FsFile* file, s64* size) {
    *size = static_cast<std::string*>(file->data)->size();
    return 0;
}
Result fsFileRead(FsFile* file, s64 offset, void* data, u64 size, int, u64* read) {
#ifdef REAL_COVER_DECODERS
    coverReadBytes += size;
    coverMaxRead = std::max(coverMaxRead, size);
#endif
    const auto& text = *static_cast<std::string*>(file->data);
    if (&text == hostWatchedFile)
        ++hostWatchedReads;
    *read = u64(offset) < text.size() ? std::min(size, text.size() - u64(offset)) : 0;
    if (*read)
        std::memcpy(data, text.data() + offset, *read);
    return 0;
}
Result fsFileWrite(FsFile* file, s64 offset, const void* data, u64 size, int) {
    auto& text = *static_cast<std::string*>(file->data);
    if (u64(offset) + size > text.size())
        text.resize(offset + size);
    std::memcpy(text.data() + offset, data, size);
    return 0;
}
Result fsFileFlush(FsFile*) { return 0; }

void mutexInit(Mutex*) {}
void mutexLock(Mutex*) {}
void mutexUnlock(Mutex*) {}
void ueventCreate(UEvent*, bool) {}
void ueventSignal(UEvent*) {}
UEvent* waiterForUEvent(UEvent* event) { return event; }
Result (*hostWait)(UEvent*, u64) = nullptr;
Result waitSingle(UEvent* event, u64 ns) { if (hostWait) return hostWait(event, ns); now += (ns + 999999) / 1000000; return 0; }
Result threadCreate(Thread*, void (*)(void*), void*, void*, size_t, int, int) { return 0; }
Result threadStart(Thread*) { return 0; }
Result threadClose(Thread*) { return 0; }
Result threadWaitForExit(Thread*) { return 0; }
Result svcGetThreadPriority(s32* priority, Handle) { *priority = 49; return 0; }
Result pmdmntGetProcessId(u64* result, u64 id) {
    assert(id == 0x4200000000000000);
    *result = pid;
    return online ? 0 : disconnected;
}
Result pmdmntGetApplicationProcessId(u64* result) { *result = 4; return 0; }
u64 armGetSystemTick() { return now; }
u64 armGetSystemTickFreq() { return 1000; }
void (*hostFlush)(void*, size_t) = nullptr;
void armDCacheFlush(void* pixels, size_t size) { if (hostFlush) hostFlush(pixels, size); }

Result tuneInitialize() { return online ? 0 : disconnected; }
void tuneExit() {}
Result tuneGetApiVersion(u32* version) { commands.push_back(5000); *version = 4; return 0; }
Result tuneGetStatus(bool* enabled) { *enabled = play; return online ? 0 : disconnected; }
Result tunePlay() { play = true; return 0; }
Result tunePause() { play = false; return 0; }
Result tuneNext() {
    steps.push_back(1);
    if (steps.size() == failStep) {
        online = false;
        return disconnected;
    }
    if (index + 1 < queue.size()) {
        ++index;
        selectFrame = 0;
    }
    return MAKERESULT(420, 40);
}
Result tunePrev() {
    steps.push_back(-1);
    if (index) {
        --index;
        selectFrame = 0;
    }
    return MAKERESULT(420, 40);
}
Result tuneGetVolume(float* v) { *v = 1.0; return 0; }
Result tuneGetTitleVolume(float* v) { return tuneGetVolume(v); }
Result tuneGetDefaultTitleVolume(float* v) { return tuneGetVolume(v); }
Result tuneSetVolume(float) { return 0; }
Result tuneSetTitleVolume(float) { return 0; }
Result tuneSetDefaultTitleVolume(float) { return 0; }
Result tuneGetRepeatMode(TuneRepeatMode* mode) { *mode = repeat; return 0; }
Result tuneSetRepeatMode(TuneRepeatMode mode) { repeat = mode; return 0; }
Result tuneGetShuffleMode(TuneShuffleMode* mode) {
    commands.push_back(22);
    *mode = shuffle;
    return online ? 0 : disconnected;
}
Result tuneSetShuffleMode(TuneShuffleMode mode) {
    commands.push_back(23);
    ++setShuffle;
    shuffle = mode;
    if (loseShuffleReadback)
        online = false;
    return 0;
}
Result tuneGetPlaylistSize(u32* size) { *size = queue.size(); return 0; }
Result tuneGetPlaylistItem(u32 position, char* path, size_t size) {
    if (position >= queue.size())
        return MAKERESULT(420, 12);
    assert(queue[position].size() < size);
    std::strcpy(path, queue[position].c_str());
    return 0;
}
Result tuneGetCurrentQueueItem(char* path, size_t size, TuneCurrentStats* stats) {
    if (queue.empty())
        return MAKERESULT(420, 11);
    if (transientTrackPolls) {
        --transientTrackPolls;
        return MAKERESULT(420, 11);
    }
    *stats = {48000, selectFrame, trackFrames};
    return tuneGetPlaylistItem(index, path, size);
}
Result tuneClearQueue() { queue.clear(); index = 0; return 0; }
Result tuneSelect(u32 position) { ++selects; index = position; selectFrame = 0; return 0; }
Result tuneSeek(u32 position) {
    if (delaySeek) {
        deferredFrame = position;
        transientTrackPolls = 1;
    } else {
        selectFrame = position;
    }
    return 0;
}
Result tuneRemove(u32 position) {
    queue.erase(queue.begin() + position);
    index = std::min(index, queue.empty() ? 0u : unsigned(queue.size() - 1));
    return 0;
}
Result tuneQuit() { online = false; return 0; }
Result overlayEnqueue(const char* path) {
    if (reverseEnqueue)
        queue.insert(queue.begin(), path);
    else
        queue.emplace_back(path);
    return 0;
}
}

namespace stage1 {

void readGameName(u64 pid, char* output, size_t capacity) {
    if (pid)
        std::snprintf(output, capacity, "Test Game");
}
static std::vector<std::string> settingsMetrics;
void logLine(const char* format, ...) {
    if (!std::string_view(format).starts_with("UI ")
        && !std::string_view(format).starts_with("placeholder note font="))
        return;
    char line[320];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    settingsMetrics.emplace_back(line);
}
void logResult(const char*, Result) {}
bool sdLogEnabled() { return false; }
#if !defined(TEST_GPU6) && !defined(REAL_COVER_DECODERS)
CoverStatus decodeCover(Reader file, Span range, ImageTarget cover, ImageTarget backdrop,
    const Generation& latest, std::uint64_t ticket, unsigned& peak, ProgressiveScratch&, CoverDecodeInfo*) {
    // Tagged fake images for exercising the actual SD dispatch and fallback.
    // The devkitPro libjpeg/libpng packages are linked and syntax checked on AArch64.
    unsigned char bytes[9]{};
    if (!latest.current(ticket) || range.size < sizeof(bytes) || !file.read(range.offset, bytes, sizeof(bytes))
        || std::memcmp(bytes, "\x89PNG\r\n\x1a\n", 8) != 0)
        return CoverStatus::Decode;
    for (const auto dst : {cover, backdrop}) {
        if (dst.edge)
            decodeEdges.push_back(dst.edge);
        for (unsigned y = 0; y < dst.edge; ++y) {
            for (unsigned x = 0; x < dst.edge; ++x) {
                unsigned char* pixel = dst.pixels + y * dst.pitch + 4 * x;
                pixel[0] = pixel[1] = pixel[2] = bytes[8] +
                    (bytes[8] == 90 ? ((x * 128 / dst.edge) ^ (y * 128 / dst.edge)) & 1 : 0);
                pixel[3] = 255;
            }
        }
    }
    peak = 1;
    return CoverStatus::Ok;
}
#endif
}

namespace {

using namespace stage1;
constexpr u64 ListId = 0x24;
constexpr auto PlaylistFile = "/config/sys-tune/playlists/0000000000000024.m3u8";
constexpr auto CoverLine = "#COVER:sdmc" ":/Картины/Фон.png";
constexpr auto AlbumPath = "/Картины/Фон.png";

void assertTracks(FsFileSystem& sd, std::initializer_list<std::string_view> expected) {
    ListReader reader(sd, ListId);
    TrackPath path{};
    assert(reader.ok());
    for (auto track : expected) {
        assert(reader.next(path));
        assert(path.data() == track);
    }
    assert(!reader.next(path) && reader.ok());
}

void playlistRoundTrip() {
    FsFileSystem sd{};
    files[PlaylistFile] = std::string("\xef\xbb\xbf#EXTM3U\r\n#PLAYLIST:Тест\r\n") + CoverLine
        + "\r\n#comment\r\nsdmc" ":/one.flac\r\n/two.flac\r\n";
    assertTracks(sd, {"/one.flac", "/two.flac"});
    PlaylistName name{};
    setPlaylistName(name, "Ёлка");
    PlaylistResult result{};
    const std::atomic<bool> stop{false};
    assert(editList(sd, {PlaylistAction::Rename, ListId}, name, result, stop));
    assertTracks(sd, {"/one.flac", "/two.flac"});
    assert(files[PlaylistFile].find("#PLAYLIST:Ёлка") != std::string::npos);
#ifdef TEST_GPU6
    assert(files[PlaylistFile].find(CoverLine) == std::string::npos);
    std::puts(".gpu.6 reader/writer: accepts #COVER as comment, drops it on rewrite");
#else
    assert(files[PlaylistFile].find(CoverLine) != std::string::npos);
    PlaylistRequest move{PlaylistAction::Move, ListId, 0, 0, 1};
    std::strcpy(move.expected.data(), "/one.flac");
    assert(editList(sd, move, name, result, stop));
    assertTracks(sd, {"/two.flac", "/one.flac"});
    assert(files[PlaylistFile].find(CoverLine) != std::string::npos);

    PlaylistRequest remove{PlaylistAction::Remove, ListId, 0, 1};
    std::strcpy(remove.expected.data(), "/one.flac");
    assert(editList(sd, remove, name, result, stop));
    assertTracks(sd, {"/two.flac"});
    assert(files[PlaylistFile].find(CoverLine) != std::string::npos);

    PlaylistRequest add{PlaylistAction::AddTrack, ListId};
    std::strcpy(add.source.data(), "/three.flac");
    files[add.source.data()] = "audio";
    assert(editList(sd, add, name, result, stop));
    assertTracks(sd, {"/two.flac", "/three.flac"});
    assert(files[PlaylistFile].find(CoverLine) != std::string::npos);

    PlaylistRequest set{PlaylistAction::SetCover, ListId};
    std::strcpy(set.source.data(), AlbumPath);
    assert(!editList(sd, set, name, result, stop));
    files[AlbumPath] = "\xff\xd8wrong-image";
    assert(!editList(sd, set, name, result, stop));
    files[AlbumPath] = "\x89PNG\r\n\x1a\nimage";
    assert(editList(sd, set, name, result, stop));
    assert(files[PlaylistFile].find(CoverLine) != std::string::npos);
    const std::string saved = files[PlaylistFile];
    failRename = listPath(ListId, ".tmp").data();
    assert(!editList(sd, {PlaylistAction::ResetCover, ListId}, name, result, stop));
    assert(files[PlaylistFile] == saved);
    files.erase(AlbumPath);
    Generation generation;
    generation.set(30);
    PlaylistArtwork art{};
    assert(readPlaylistArtwork(sd, ListId, generation, 30, art));
    assert(std::string_view(art.cover.data()) == AlbumPath && art.count == 2);
    generation.set(31);
    assert(!readPlaylistArtwork(sd, ListId, generation, 30, art));
    assert(editList(sd, {PlaylistAction::Empty, ListId}, name, result, stop));
    assertTracks(sd, {});
    assert(files[PlaylistFile].find(CoverLine) != std::string::npos);
    assert(editList(sd, {PlaylistAction::ResetCover, ListId}, name, result, stop));
    assertTracks(sd, {});
    assert(files[PlaylistFile].find(CoverLine) == std::string::npos);

    Catalog catalog;
    catalog.count = PlaylistCatalogLimit;
    for (unsigned i = 0; i < catalog.count; ++i)
        catalog.ids[i] = 1000 + i;
    PlaylistResult page{};
    catalog.grid(sd, {PlaylistAction::Grid, 1035, 0, 0}, page);
    assert(page.focus == 38 && page.first == 36 && page.count == 4 && page.total == 67);
    assert(page.lists[2].id == 1035);
    page = {};
    catalog.grid(sd, {PlaylistAction::Grid, FrequentPlaylistId, 0, 0}, page);
    assert(page.focus == 2 && page.lists[2].id == FrequentPlaylistId);
    std::puts("new playlist reader/writer: assigns, recovers, preserves and clears #COVER; 64-list grid");
#endif
}

#ifndef TEST_GPU6
void artworkFallback() {
    FsFileSystem sd{};
    std::array<unsigned char, CoverSize * CoverSize * 4> pixels;
    pixels.fill(77);
    ProgressiveScratch scratch;
    MediaWorker worker(scratch);
    worker.coverPixels_ = pixels.data();
    worker.backdropEnabled_ = true;
    ArtworkJob request{.ticket=90, .listId=ListId, .region=CoverRegion::BottomLeft};
    worker.latestArtwork_.set(request.ticket);
    const auto fakeImage = [](char sample) { return std::string("\x89PNG\r\n\x1a\n") + sample; };
    files[PlaylistFile] = std::string("#EXTM3U\n#PLAYLIST:Falls back\n") + CoverLine + "\n";
    for (unsigned i = 1; i <= 4; ++i) {
        const auto path = "/album" + std::to_string(i) + "/";
        files[path + "music.flac"] = "audio";
        files[path + "cover.png"] = fakeImage(10 * i);
        files[PlaylistFile] += "sdmc:" + path + "music.flac\n";
    }
    files[AlbumPath] = fakeImage(88);
    const auto tile = imageTarget(pixels.data(), request.region);
    const auto pixel = [&](unsigned x, unsigned y) { return tile.pixels[y * tile.pitch + x * 4]; };
    assert(worker.readArtwork(sd, request).hasImage && pixel(65, 65) == 88);
    files.erase(AlbumPath);
    assert(worker.readArtwork(sd, request).hasImage);
    assert(pixel(3, 3) == 10 && pixel(90, 3) == 20 && pixel(3, 90) == 30 && pixel(90, 90) == 40);
    assert(pixels[0] == 77 && pixels[128 * 4] == 77);
    worker.latestArtwork_.set(91);
    assert(!worker.readArtwork(sd, request).hasImage);
    request = {.ticket=91, .region=CoverRegion::None, .backdrop=true};
    std::strcpy(request.track.path.data(), "/album1/music.flac");
    const auto background = worker.readArtwork(sd, request);
    assert(background.backdrop.visible && !background.hasImage);
    assert(pixel(90, 90) == 40 && worker.backdropPixels()[0] == 10);
    request = {.ticket=90, .listId=ListId, .region=CoverRegion::BottomLeft};
    worker.latestArtwork_.set(request.ticket);
    files[AlbumPath] = fakeImage(90);
    decodeEdges.clear();
    assert(worker.readArtwork(sd, request).hasImage && pixel(0, 0) == 90 && pixel(1, 0) == 91);
    assert(decodeEdges == std::vector<unsigned>{128}); // explicit #COVER:
    files.erase(AlbumPath);
    files["/album1/cover.png"] = fakeImage(90);
    files.erase("/album3/cover.png");
    files.erase("/album4/cover.png");
    decodeEdges.clear();
    assert(worker.readArtwork(sd, request).hasImage);
    assert(decodeEdges == std::vector<unsigned>{128}); // two candidates, probe without 64px decode
    auto buffer = imageTarget(pixels.data(), CoverRegion::TopRight);
    request.listId = 0;
    request.region = CoverRegion::TopRight;
    std::strcpy(request.track.path.data(), "/album1/music.flac");
    assert(worker.readArtwork(sd, request).hasImage);
    for (unsigned y = 0; y < 128; ++y)
        assert(std::memcmp(tile.pixels + y * tile.pitch, buffer.pixels + y * buffer.pitch, 128 * 4) == 0);
    std::puts("SD worker: deleted override falls back to 2x2, stale ticket rejected, independent microtexture");
}

enum class Server { Stage5b, Stage4, Modern, Stock, Bad, Broken };
Server server = Server::Modern;
DseeStatusV1 dseeState{1, 3, 0, 0, 0, DseeNoMode};
unsigned writesDsee = 0;
unsigned gainWrites = 0, gainEnabled = 1;
bool badGain = false;
TunePlaycountResetV1 resetState{1, 0, TuneResetIdle, 0};


static TuneConfigSaveV1 lastSave{};
static unsigned saveCalls = 0;
extern "C" DseeReply overlaySaveConfig(const TuneConfigSaveV1* command) {
    commands.push_back(TuneSaveConfigV1);
    ++saveCalls;
    lastSave = *command;
    if (server == Server::Stock) return {DseeReplyService, DseeUnknownCommand};
    if (!failRename.empty()) { failRename.clear(); return {DseeReplyService, io}; }
    if (!files.contains(ConfigPath) && files.contains(DseeBackupPath)) {
        files[ConfigPath] = files[DseeBackupPath];
        files.erase(DseeBackupPath);
    }
    bool ok = false;
    switch (command->setting) {
    case TuneConfigDseeProfile:
        ok = ini_putl("dsee", "dsee_mode", command->value2, ConfigPath) &&
             ini_putl("dsee", "dsee_enabled", command->value, ConfigPath); break;
    case TuneConfigDseeGain: ok = ini_putl("dsee", "dsee_gain_comp", command->value, ConfigPath); break;
    case TuneConfigRepeat: ok = ini_putl("config", "repeat", command->value, ConfigPath); break;
    case TuneConfigShuffle: ok = ini_putl("config", "shuffle", command->value, ConfigPath); break;
    case TuneConfigToggleBackground:
        ok = ini_putl("title", "default", !ini_getbool("title", "default", true, ConfigPath), ConfigPath); break;
    case TuneConfigStartup: ok = ini_puts("config", "load_path", command->path, ConfigPath); break;
    }
    return ok ? DseeReply{DseeReplyOk, 0} : DseeReply{DseeReplyService, io};
}
void stage4Client() {
    TuneClient client;
    client.fs_ = true;
    files[ConfigPath] = "[config]\nrepeat=2\n[dsee]\ndsee_gain_comp=0\n[extra]\nvalue=keep\n";
    server = Server::Stage4;
    ++pid;
    client.refresh(++now);
    assert(client.state_.ready() && client.state_.gainAvailable && !client.state_.gainEnabled && gainWrites == 1);
    client.apply({.action=TuneAction::DseeGain, .session=client.state_.session}, ++now);
    assert(client.state_.gainEnabled && gainWrites == 2 && ini_getl("dsee", "dsee_gain_comp", -1, ConfigPath) == 1);
    assert(files.at(ConfigPath).find("value=keep") != std::string::npos && ini_getl("config", "repeat", -1, ConfigPath) == 2);
    const auto oldSession = client.state_.session;
    const auto savesBefore = saveCalls;
    client.apply({.action=TuneAction::ToggleBackground, .session=oldSession + 1}, ++now);
    assert(saveCalls == savesBefore);
    client.apply({.action=TuneAction::ToggleBackground, .session=oldSession}, ++now);
    assert(lastSave.setting == TuneConfigToggleBackground && !client.state_.background);
    TuneCommand startup{.action=TuneAction::SetStartup, .session=oldSession};
    std::strcpy(startup.path.data(), "/music/start.flac");
    client.apply(startup, ++now);
    assert(lastSave.setting == TuneConfigStartup && !std::strcmp(lastSave.path, "/music/start.flac"));
    assert(client.state_.startup == startup.path);
    client.apply({.action=TuneAction::ClearStartup, .session=oldSession}, ++now);
    assert(lastSave.setting == TuneConfigStartup && !lastSave.path[0] && !client.state_.startup[0]);
    client.close();
    client.refresh(++now);
    assert(client.state_.gainAvailable && gainWrites == 2);
    client.apply({.action=TuneAction::ResetPlaycounts, .session=client.state_.session}, ++now);
    assert(client.state_.resetAvailable && client.state_.resettingCounts && !client.state_.countsRevision);
    client.refresh(++now);
    assert(client.state_.resettingCounts);
    resetState.phase = TuneResetDone;
    client.refresh(++now);
    assert(!client.state_.resettingCounts && client.state_.countsRevision == 1);
    client.apply({.action=TuneAction::ResetPlaycounts, .session=client.state_.session}, ++now);
    resetState.phase = TuneResetFailed;
    resetState.result = io;
    client.refresh(++now);
    assert(!client.state_.resettingCounts && client.state_.countsRevision == 1);
    for (auto legacy : {Server::Modern, Server::Stock}) {
        client.close();
        server = legacy;
        ++pid;
        client.refresh(++now);
        assert(client.state_.ready() && !client.state_.gainAvailable && !client.state_.resetAvailable);
        assert(client.state_.dsee.available() == (legacy == Server::Modern));
        commands.clear();
        client.apply({.action=TuneAction::DseeGain, .session=client.state_.session}, ++now);
        client.apply({.action=TuneAction::ResetPlaycounts, .session=client.state_.session}, ++now);
        assert(commands.empty() && gainWrites == 2);
    }
    server = Server::Stage4;
    client.close();
    ++pid;
    badGain = true;
    client.refresh(++now);
    assert(!client.state_.gainAvailable && client.state_.resetAvailable && client.state_.dsee.available());
    badGain = false;
    client.close();
    client.refresh(++now);
    assert(client.state_.gainAvailable && client.state_.gainEnabled);
    server = Server::Modern;
    std::puts("Stock/3A/stage4: independent 60 and 62, validated 63/readback, INI/reconnect, reset ticket/ack/error PASS");
}

void stableSeek() {
    const auto savedQueue = queue;
    queue = {"/one.flac", "/two.flac"};
    trackFrames = 1000000;
    for (auto kind : {Server::Stage4, Server::Modern, Server::Stock}) {
        server = kind;
        TuneClient client;
        index = 0;
        selectFrame = 410000;
        client.refresh(++now);
        const auto original = client.state_.track;
        delaySeek = true;
        const auto seek = [&](int seconds) {
            client.apply({TuneAction::Seek, seconds, {}, original.generation, client.state_.session}, ++now);
        };
        play = false;
        seek(-5);
        assert(deferredFrame == 170000 && client.state_.track.stats.current_frame == deferredFrame);
        assert(client.state_.track.path == original.path && client.state_.track.generation == original.generation);
        client.refresh(++now); // legacy stale but well-formed 32 during async seek
        assert(client.state_.track.stats.current_frame == 170000);
        seek(+5); // compound from optimistic position; still same source
        assert(deferredFrame == 410000 && client.state_.track.stats.current_frame == 410000);
        selectFrame = deferredFrame + 13;
        client.refresh(++now);
        assert(client.state_.track.stats.current_frame == selectFrame && client.state_.track.path == original.path);
        seek(-5);
        delaySeek = false;
        index = 1;
        selectFrame = 0;
        client.refresh(++now);
        assert(client.state_.track.path != original.path && client.state_.track.generation != original.generation);
        seek(+5); // old request is discarded after true track change
        assert(selectFrame == 0);
    }
    trackFrames = 100000;
    queue = savedQueue;
    play = true;
    server = Server::Modern;
    std::puts("Seek: 32 valid or transient/stale, ±5 hold/readback, true path change, stale command, stock/3A/4 PASS");
}

void frequent() {
    using namespace tune::counts;
    FsFileSystem sd{};
    const auto savedQueue = queue;
    std::string tsv = "1000\t1000\tsdmc" ":/missing.mp3\n2000\t2000\tsdmc" ":/other.txt\n"
                      "999\t999\tsdmc" ":/broken/../track.flac\n999\t999\tsdmc" ":/empty.mp3\n";
    files["/empty.mp3"] = "";
    for (unsigned i = 1; i <= 63; ++i) {
        const std::string path = "/music/" + std::to_string(i) + ".flac";
        files[path] = "PCM";
        tsv += std::to_string(i < 20 ? 1 : 12) + '\t' + std::to_string(i) + "\tsdmc:" + path + '\n';
    }
    tsv += "12\t63\tsdmc" ":/a.flac\n10\t70\tsdmc" ":/a.flac\n";
    files["/a.flac"] = "PCM";
    files[MainPath] = tsv;
    std::array<FrequentTrack, FrequentLimit> top;
    unsigned count = 0;
    assert(readFrequent(sd, top, count, {}) && count == 50);
    assert(!std::strcmp(top[0].path.data(), "/a.flac") && top[0].rank.sequence == 63 && top[0].rank.count == 12);
    assert(!std::strcmp(top[1].path.data(), "/music/63.flac") && top[49].rank.sequence == 15);
    files[BackPath] = tsv;
    files.erase(MainPath);
    assert(readFrequent(sd, top, count, {}) && count == 50);
    files[ResetPath] = "";
    assert(readFrequent(sd, top, count, {}) && !count);
    files.erase(ResetPath);
    files[MainPath] = tsv;
    TuneClient client;
    client.refresh(++now);
    PlaylistResult page{}, result{};
    assert(client.accessPlaylist(sd, {PlaylistAction::Open, FrequentPlaylistId, 16}, page, now));
    assert(page.total == 50 && page.first == 16 && page.count && page.listens[0] == 12);
    PlaylistRequest playList{PlaylistAction::Play, FrequentPlaylistId};
    playList.expected = page.tracks[0];
    assert(client.accessPlaylist(sd, playList, result, now) && result.needsReplace && queue == savedQueue);
    result = {};
    playList.replaceQueue = true;
    reverseEnqueue = true; // Mock the order returned by Shuffle.
    assert(client.accessPlaylist(sd, playList, result, now));
    assert(queue.size() == 50 && queue[index] == playList.expected.data() && index != 0);
    playList.expected = {}; // Y: first in the ranked list
    result = {};
    assert(client.accessPlaylist(sd, playList, result, now) && queue[index] == "/a.flac");
    reverseEnqueue = false;
    queue = savedQueue;
    index = 0;
    files.erase(MainPath);
    files.erase(BackPath);
    std::puts("Frequent: top 50 after filtering, duplicate/tie order, backup/marker, replace, selection in shuffled queue PASS");
}

void dseeAndShuffle() {
    TuneClient client;
    client.fs_ = true;
    files[ConfigPath] = "[config]\nrepeat=2\nshuffle=0\n[dsee]\ndsee_enabled=1\ndsee_mode=1\n[extra]\nvalue=keep\n";
    const auto original = files[ConfigPath];
    client.refresh(now);
    assert(client.state_.ready() && client.state_.dsee.available());
    assert(commands[0] == 5000 && commands[1] == 60);
    assert(writesDsee == 1 && client.state_.dsee.status.requested_enabled);
    assert(files[ConfigPath] == original);
    dseeState.effective_state = 1;
    dseeState.effective_mode = 1;
    client.refresh(++now);
    assert(client.state_.dsee.active() && writesDsee == 1);

    client.close();
    client.refresh(++now);
    assert(writesDsee == 1); // same running NSP
    client.close();
    ++pid;
    dseeState = {1, 3, 0, 0, 0, DseeNoMode};
    client.refresh(++now);
    assert(writesDsee == 2 && client.state_.dsee.available());
    client.close();
    ++pid;
    dseeState = {1, 3, 0, 0, 0, DseeNoMode};
    files[DseeTestPath] = "[dsee]\nenabled=0\nmode=0\nheadroom=pre3_knee\n";
    const auto testFile = files[DseeTestPath];
    client.refresh(++now);
    assert(writesDsee == 2 && !client.state_.dsee.status.requested_enabled);
    client.apply({.action=TuneAction::DseeToggle, .session=client.state_.session}, ++now);
    assert(writesDsee == 3 && client.state_.dsee.status.requested_enabled);
    assert(ini_getl("dsee", "dsee_mode", -1, ConfigPath) == 0);
    assert(ini_getl("dsee", "dsee_enabled", -1, ConfigPath) == 1);
    assert(ini_getl("config", "repeat", -1, ConfigPath) == 2);
    assert(files[ConfigPath].find("value=keep") != std::string::npos && files[DseeTestPath] == testFile);
    const auto saved = files[ConfigPath];
    failRename = "mock-save";
    assert(!saveConfig(TuneConfigDseeProfile, 1, 1) && files[ConfigPath] == saved);
    files[DseeBackupPath] = saved;
    files.erase(ConfigPath);
    assert(std::strcmp(readableConfig(), DseeBackupPath) == 0 && !files.contains(ConfigPath) && files[DseeBackupPath] == saved);

    commands.clear();
    const auto track = client.state_.track;
    client.apply({.action=TuneAction::Shuffle, .session=client.state_.session}, ++now);
    assert(commands == std::vector<unsigned>({22, 23, 22, 71}));
    assert(client.state_.track.generation == track.generation && !selects);
    assert(ini_getl("config", "shuffle", -1, ConfigPath) == 1);
    const auto shuffleConfig = files[ConfigPath];
    loseShuffleReadback = true;
    client.apply({.action=TuneAction::Shuffle, .session=client.state_.session}, ++now);
    assert(!client.state_.ready() && files[ConfigPath] == shuffleConfig);
    online = true;
    loseShuffleReadback = false;

    client.close();
    server = Server::Stock;
    client.refresh(++now);
    assert(client.state_.ready() && client.state_.dsee.availability == DseeAvailability::Stock);
    const auto stockConfig = files[ConfigPath];
    const auto stockSaveCalls = saveCalls;
    const auto before = setShuffle;
    client.apply({.action=TuneAction::Shuffle, .session=client.state_.session}, ++now);
    assert(setShuffle == before);
    client.apply({.action=TuneAction::Shuffle, .value=1, .session=client.state_.session}, ++now);
    assert(setShuffle == before + 1 && selects == 1 && !client.state_.dsee.active());
    assert(saveCalls == stockSaveCalls + 1 && lastSave.setting == TuneConfigShuffle && files[ConfigPath] == stockConfig);

    client.close();
    server = Server::Bad;
    client.refresh(++now);
    assert(client.state_.ready() && client.state_.dsee.availability == DseeAvailability::Invalid);
    client.close();
    server = Server::Broken;
    client.refresh(++now);
    assert(client.state_.ready() && client.state_.dsee.availability == DseeAvailability::Transport);
    client.close();
    server = Server::Modern;
    files.erase(DseeTestPath);
    files.erase(ConfigPath);
    dseeState = {1, 3, 0, 0, 0, DseeNoMode};
    ++pid;
    client.refresh(++now);
    assert(client.state_.dsee.available() && client.state_.dsee.mode == 1 && writesDsee == 3);
    const auto session = client.state_.session;
    online = false;
    client.refresh(++now);
    assert(!client.state_.session && !client.state_.dsee.available());
    online = true;
    client.refresh(++now);
    assert(client.state_.ready() && client.state_.session != session && client.state_.dsee.available());
    client.apply({.action=TuneAction::DseeToggle, .session=client.state_.session}, ++now);
    assert(writesDsee == 4 && ini_getl("dsee", "dsee_enabled", -1, ConfigPath) == 1);
    assert(ini_getl("dsee", "dsee_mode", -1, ConfigPath) == 1);
    client.close();
    ++pid;
    dseeState = {1, 3, 1, 0, 0, DseeNoMode};
    files[DseeTestPath] = "[dsee]\nenabled=1\nmode=0\nheadroom=knee\n";
    client.refresh(++now);
    assert(writesDsee == 4 && client.state_.dsee.mode == 0);
    std::puts("5000/60/61, reconnect, test INI, atomic profile, 3A and stock Shuffle: PASS");
}

void transport() {
    TuneClient client;
    index = 0;
    selectFrame = 70000;
    client.refresh(now);
    const auto run = [&](std::initializer_list<TuneAction> actions, const std::vector<int>& expected,
        unsigned finalIndex) {
        const auto session = client.state_.session;
        client.started_ = true;
        auto input = actions.begin();
        const TuneCommand first{.action=*input++, .session=session, .pressedAt=now};
        for (u64 tick = now + 50; input != actions.end(); ++input, tick += 50) {
            assert(client.post({.action=*input, .session=session, .pressedAt=tick}));
        }
        client.started_ = false;
        steps.clear();
        const auto snapshots = client.transportSnapshots_;
        const auto original = client.state_.track;
        client.runTransport(first);
        assert(client.state_.track.path == original.path && client.transportSettling_);
        assert(steps == expected && index == finalIndex);
        client.refresh(now);
        assert(client.transportSnapshots_ == snapshots + 1 && !client.transportSettling_);
        assert(client.state_.track.path.data() == queue[index]);
        assert(!artworkStable(now + 174, now, 1000) && artworkStable(now + 175, now, 1000));
        std::printf("steps=%zu readbacks=1 snapshots=1 SD eligible after 175 ms\n", steps.size());
    };
    run({TuneAction::Next, TuneAction::Next, TuneAction::Next}, {1, 1, 1}, 3);
    play = false;
    selectFrame = 70000;
    client.refresh(++now);
    run({TuneAction::Next, TuneAction::Next, TuneAction::Prev}, {1, 1, -1}, 3);
    assert(!play);
    run({TuneAction::Prev}, {-1}, 2);
    assert(client.transportBursts_ == 3 && client.transportIpc_ == 7 && client.transportReads_ == 3);

    // FIFO barrier flushes immediately and is left for normal execution.
    steps.clear();
    const auto session = client.state_.session;
    client.started_ = true;
    assert(client.post({.action=TuneAction::Prev, .session=session, .pressedAt=now}));
    assert(client.post({.action=TuneAction::Toggle, .session=session, .pressedAt=now}));
    const auto before = now;
    client.started_ = false;
    client.runTransport({.action=TuneAction::Next, .session=session, .pressedAt=now});
    assert(now == before && client.queued_ == 1 && client.commands_[client.read_].action == TuneAction::Toggle);
    assert(steps == std::vector<int>({1, -1}));
    client.queued_ = 0;
    failStep = 1;
    steps.clear();
    client.runTransport({.action=TuneAction::Next, .session=session, .pressedAt=now});
    assert(steps.size() == 1 && !client.state_.ready() && !client.state_.session);
    client.runTransport({.action=TuneAction::Prev, .session=session, .pressedAt=now});
    assert(steps.size() == 1);
    online = true;
    std::puts("mixed order, pause, barrier and lost-session discard: PASS");
}
#endif
} // namespace

#ifndef TEST_GPU6
DseeReply overlayDseeExchange(const DseeSetV1* set, DseeStatusV1* status) {
    commands.push_back(set ? 61 : 60);
    if (server == Server::Stock)
        return {DseeReplyService, DseeUnknownCommand};
    if (server == Server::Bad)
        return {DseeReplyMalformed, 0};
    if (server == Server::Broken)
        return {DseeReplyTransport, disconnected};
    if (set) {
        assert(set->version == 1 && set->reserved == 0 && supportsDseeMode(dseeState, set->mode));
        ++writesDsee;
        dseeState.requested_enabled = set->enabled;
        dseeState.requested_mode = set->mode;
    } else {
        *status = dseeState;
    }
    return {DseeReplyOk, 0};
}

DseeReply overlayStage4Exchange(uint32_t id, const TuneGainCompV1* gain, void* out, size_t bytes) {
    commands.push_back(id);
    if (server != Server::Stage4 && server != Server::Stage5b)
        return {DseeReplyService, DseeUnknownCommand};
    switch (id) {
    case TuneGetGainCompV1:
        assert(!gain && bytes == 8);
        *static_cast<TuneGainCompV1*>(out) = {badGain ? 9u : 1u, gainEnabled};
        break;
    case TuneSetGainCompV1:
        assert(gain && gain->version == 1 && gain->enabled <= 1 && !bytes);
        ++gainWrites;
        gainEnabled = gain->enabled;
        break;
    case TuneGetPlaycountResetV1:
        assert(!gain && bytes == 16);
        *static_cast<TunePlaycountResetV1*>(out) = resetState;
        break;
    case TuneRequestPlaycountResetV1:
        assert(!gain && bytes == 4);
        resetState = {1, resetState.ticket + 1, TuneResetPending, 0};
        *static_cast<u32*>(out) = resetState.ticket;
        break;
    default:
        assert(false);
    }
    return {DseeReplyOk, 0};
}

static uint8_t sleepSetting = 1;
static unsigned sleepWrites = 0;
static bool sleepPscFailed = false;
static bool hotkeyServer = false, hotkeySetAvailable = true;
static uint8_t hotkeySetting = 15;
static unsigned hotkeyMarks = 0, hotkeyWrites = 0;

#ifndef FIXTURE_HOTKEYS_EXCHANGE
#define FIXTURE_HOTKEYS_EXCHANGE overlayHotkeysExchange
#endif
DseeReply FIXTURE_HOTKEYS_EXCHANGE(uint32_t command, uint8_t* out, const uint8_t* in) {
    if (!hotkeyServer || (command == TuneSetHotkeyMask && !hotkeySetAvailable))
        return {DseeReplyService, DseeUnknownCommand};
    switch (command) {
    case TuneMarkOverlaySession: assert(!out && !in); ++hotkeyMarks; break;
    case TuneGetHotkeyMask: assert(out && !in); *out = hotkeySetting; break;
    case TuneSetHotkeyMask: assert(in && !out && *in <= 15); hotkeySetting = *in; ++hotkeyWrites; break;
    default: assert(false);
    }
    return {DseeReplyOk, 0};
}

#ifndef FIXTURE_RESUME_EXCHANGE
#define FIXTURE_RESUME_EXCHANGE overlayResumeAfterSleepExchange
#endif
DseeReply FIXTURE_RESUME_EXCHANGE(uint8_t* out, const uint8_t* in) {
    if (server != Server::Stage5b || sleepPscFailed)
        return {DseeReplyService, DseeUnknownCommand};
    if (in) {
        assert(!out && *in <= 1);
        ++sleepWrites;
        sleepSetting = *in;
    } else {
        assert(out);
        *out = sleepSetting;
    }
    return {DseeReplyOk, 0};
}

void testSleepClient() {
    TuneClient client;
    for (auto version : {Server::Stock, Server::Modern, Server::Stage4, Server::Stage5b}) {
        server = version;
        client.close();
        client.refresh(++now);
        const bool supported = version == Server::Stage5b;
        assert(client.state_.ready() && client.state_.api == 4);
        assert(client.state_.resumeAvailable == supported);
        assert(client.state_.dsee.available() == (version != Server::Stock));
        assert(client.state_.gainAvailable == (supported || version == Server::Stage4));
        assert(client.state_.resetAvailable == client.state_.gainAvailable);
        client.apply({.action=TuneAction::ToggleResumeAfterSleep, .session=client.state_.session}, ++now);
        assert(sleepWrites == unsigned(supported));
        if (supported)
            assert(!client.state_.resumeEnabled);
    }
    client.close();
    client.refresh(++now);
    assert(client.state_.resumeAvailable && !client.state_.resumeEnabled);
    sleepSetting = 2;
    assert(!client.readResumeAfterSleep());
    sleepSetting = 1;
    sleepPscFailed = true;
    client.close();
    client.refresh(++now);
    assert(client.state_.ready() && !client.state_.resumeAvailable);
    sleepPscFailed = false;
    server = Server::Modern;
    std::puts("Resume IPC: Stock / 3A / Stage 4 / 2.3.0, write/readback, invalid boolean and PSC failure PASS");
}
#endif

int main() {
    playlistRoundTrip();
#ifndef TEST_GPU6
    artworkFallback();
    dseeAndShuffle();
    transport();
    stage4Client();
    testSleepClient();
    stableSeek();
    frequent();
#endif
    return 0;
}
