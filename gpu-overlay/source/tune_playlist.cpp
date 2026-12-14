#include "tune_client.hpp"

#include "collection.hpp"
#include "frequent.hpp"
#include "media_tags.hpp"
#include "playcount_fs.hpp"
#include "startup_log.hpp"

#include <bitset>
#include <cstdio>
#include <memory>

extern "C" Result overlayEnqueue(const char* path);

namespace stage1 {
namespace {

constexpr SdPath Directory{"/config/sys-tune/playlists"};
constexpr Result Missing = MAKERESULT(2, 1);

// Only the playlist worker installs this per-operation trace. Artwork reads can
// run on another thread, so their handles must not be charged to this request.
struct CatalogTrace {
    const char* phase = "none";
    Result result = 0;
    unsigned sdOpen = 0, sdClose = 0, dirOpen = 0, dirClose = 0, fileOpen = 0, fileClose = 0;
    unsigned sdDomain = 0, dirDomain = 0;
    void fail(const char* where, Result rc) {
        if (R_FAILED(rc) && !result) { phase = where; result = rc; }
    }
    void internal(const char* where) { if (!result) phase = where; }
};
thread_local CatalogTrace* catalogTrace = nullptr;

SdPath listPath(u64 id, const char* suffix) {
    SdPath path{};
    std::snprintf(path.data(), path.size(), "%s/%016llx%s", Directory.data(),
        static_cast<unsigned long long>(id), suffix);
    return path;
}

Result entryType(FsFileSystem& sd, const SdPath& path, FsDirEntryType& type) {
    return fsFsGetEntryType(&sd, path.data(), &type);
}

bool missing(FsFileSystem& sd, const SdPath& path) {
    FsDirEntryType type{};
    return entryType(sd, path, type) == Missing;
}

bool renameFile(FsFileSystem& sd, const SdPath& from, const SdPath& to) {
    return R_SUCCEEDED(fsFsRenameFile(&sd, from.data(), to.data()));
}

bool removeFile(FsFileSystem& sd, const SdPath& path) {
    const Result rc = fsFsDeleteFile(&sd, path.data());
    return R_SUCCEEDED(rc) || rc == Missing;
}

bool recover(FsFileSystem& sd, u64 id) {
    const auto current = listPath(id, ".m3u8");
    const auto backup = listPath(id, ".bak");
    FsDirEntryType type{};
    const Result rc = entryType(sd, current, type);
    if (R_SUCCEEDED(rc))
        return type == FsDirEntryType_File;
    return rc == Missing && renameFile(sd, backup, current);
}

class ListReader {
public:
    explicit ListReader(FsFileSystem& sd, u64 id, bool recoverMissing = true) {
        if (recoverMissing && !recover(sd, id))
            return;
        const auto path = listPath(id, ".m3u8");
        const Result open = fsFsOpenFile(&sd, path.data(), FsOpenMode_Read, &file_);
        opened_ = R_SUCCEEDED(open);
        if (catalogTrace) {
            if (opened_) ++catalogTrace->fileOpen;
            else catalogTrace->fail("list-open", open);
        }
        if (!opened_)
            return;
        const Result sizeResult = fsFileGetSize(&file_, &size_);
        if (catalogTrace) catalogTrace->fail("list-size", sizeResult);
        if (R_FAILED(sizeResult) || size_ <= 0 || size_ > PlaylistFileLimit)
            return;
        if (!line() || !isPlaylistHeader(text_) || !line())
            return;
        ok_ = readPlaylistName(name, text_);
        start_ = offset_;
    }
    ~ListReader() {
        if (opened_) {
            fsFileClose(&file_);
            if (catalogTrace) ++catalogTrace->fileClose;
        }
    }

    bool ok() const { return ok_; }
    void rewind() { offset_ = start_; total = 0; }

    bool cover(TrackPath& path, const Generation* latest = nullptr, u64 ticket = 0) {
        path = {};
        while (ok_ && offset_ < size_ && (!latest || latest->current(ticket))) {
            if (!line()) {
                ok_ = false;
                break;
            }
            if (readPlaylistCover(path, text_))
                break;
            const auto row = stripPlaylistCr(text_);
            if (!row.empty() && row.front() != '#')
                break;
        }
        rewind();
        return ok_ && (!latest || latest->current(ticket));
    }

    bool next(TrackPath& path, const Generation* latest = nullptr, u64 ticket = 0) {
        while (ok_ && offset_ < size_ && (!latest || latest->current(ticket))) {
            if (!line()) {
                ok_ = false;
                break;
            }
            const auto pathLine = stripPlaylistCr(text_);
            if (pathLine.empty() || pathLine.front() == '#')
                continue;
            if (++total > QueueLimit) {
                ok_ = false;
                break;
            }
            path = {};
            const auto canonical = playlistPath(pathLine);
            if (!canonical.empty() && codecFromPath(canonical) != Codec::Unknown)
                std::memcpy(path.data(), canonical.data(), canonical.size());
            return true;
        }
        return false;
    }

    PlaylistName name{};
    unsigned total = 0;

private:
    bool line() {
        unsigned length = 0;
        while (offset_ < size_) {
            if (offset_ < bufferStart_ || offset_ >= bufferStart_ + static_cast<s64>(bufferSize_)) {
                bufferStart_ = offset_;
                const Result rc = fsFileRead(&file_, offset_, buffer_, sizeof(buffer_), FsReadOption_None, &bufferSize_);
                if (catalogTrace) catalogTrace->fail("list-read", rc);
                if (R_FAILED(rc) || !bufferSize_)
                    return false;
            }
            const char c = buffer_[offset_++ - bufferStart_];
            if (c == '\n')
                break;
            if (length == sizeof(line_))
                return false;
            line_[length++] = c;
        }
        text_ = {line_, length};
        return true;
    }

    FsFile file_{};
    s64 size_ = 0, offset_ = 0, start_ = 0, bufferStart_ = -1;
    u64 bufferSize_ = 0;
    bool opened_ = false, ok_ = false;
    char buffer_[1024], line_[PlaylistLineLimit];
    std::string_view text_{};
};

class ListWriter {
public:
    ListWriter(FsFileSystem& sd, u64 id, const PlaylistName& name, const TrackPath& cover = {})
        : sd_(sd), current_(listPath(id, ".m3u8")), backup_(listPath(id, ".bak")),
          temp_(listPath(id, ".tmp")) {
        ownsTemp_ = removeFile(sd_, temp_) && R_SUCCEEDED(fsFsCreateFile(&sd_, temp_.data(), 0, 0));
        opened_ = ownsTemp_ && R_SUCCEEDED(fsFsOpenFile(&sd_, temp_.data(),
            FsOpenMode_Write | FsOpenMode_Append, &file_));
        good_ = opened_;
        writePlaylistHeader(name, cover, [&](std::string_view text) { write(text); });
    }

    ~ListWriter() {
        close();
        if (ownsTemp_)
            removeFile(sd_, temp_);
    }

    void append(const TrackPath& track) {
        write("sdmc:");
        write(track.data());
        write("\n");
    }
    bool good() const { return good_; }

    bool commit(bool exists) {
        if (!good_ || R_FAILED(fsFileFlush(&file_)))
            return false;
        s64 actual = 0;
        if (R_FAILED(fsFileGetSize(&file_, &actual)) || actual != offset_)
            return false;
        close(); // libnx fsFileClose has no Result. Reopen before publishing.
        FsFile check{};
        if (R_FAILED(fsFsOpenFile(&sd_, temp_.data(), FsOpenMode_Read, &check)))
            return false;
        const bool readable = R_SUCCEEDED(fsFileGetSize(&check, &actual)) && actual == offset_;
        fsFileClose(&check);
        if (!readable)
            return false;
        if (exists && !removeFile(sd_, backup_))
            return false;
        const bool committed = replacePlaylistFile(exists,
            [&] { return renameFile(sd_, current_, backup_); },
            [&] { return renameFile(sd_, temp_, current_); },
            [&] { return renameFile(sd_, backup_, current_); });
        if (committed) {
            ownsTemp_ = false;
            if (exists)
                removeFile(sd_, backup_);
        }
        return committed;
    }

private:
    void close() {
        if (opened_)
            fsFileClose(&file_);
        opened_ = false;
    }
    void write(std::string_view text) {
        if (good_ && !text.empty()) {
            good_ = R_SUCCEEDED(fsFileWrite(&file_, offset_, text.data(), text.size(), FsWriteOption_None));
            if (good_)
                offset_ += text.size();
        }
    }

    FsFileSystem& sd_;
    SdPath current_, backup_, temp_;
    FsFile file_{};
    s64 offset_ = 0;
    bool ownsTemp_ = false, opened_ = false, good_ = false;
};

class DirectoryReader {
public:
    DirectoryReader(FsFileSystem& sd, const char* path) {
        const auto rc = fsFsOpenDirectory(&sd, path, FsDirOpenMode_ReadFiles | FsDirOpenMode_NoFileSize, &dir_);
        opened_ = R_SUCCEEDED(rc);
        ok = opened_;
        if (catalogTrace) {
            if (opened_) {
                ++catalogTrace->dirOpen;
#ifdef __aarch64__
                catalogTrace->dirDomain = serviceIsDomain(&dir_.s);
#endif
            }
            else catalogTrace->fail("dir-open", rc);
        }
    }
    ~DirectoryReader() {
        if (opened_) {
            fsDirClose(&dir_);
            if (catalogTrace) ++catalogTrace->dirClose;
        }
    }
    bool next() {
        if (index_ >= count_) {
            index_ = 0;
            if (ok) {
                const Result rc = fsDirRead(&dir_, &count_, entries_.size(), entries_.data());
                if (catalogTrace) catalogTrace->fail("dir-read", rc);
                ok = R_SUCCEEDED(rc) && count_ >= 0 && count_ <= static_cast<s64>(entries_.size());
                if (catalogTrace && !ok && R_SUCCEEDED(rc))
                    catalogTrace->internal("dir-read-invalid-count");
            }
        }
        if (!ok || index_ == count_)
            return false;
        const auto& entry = entries_[index_++];
        const auto* end = static_cast<const char*>(std::memchr(entry.name, 0, sizeof(entry.name)));
        name = end ? std::string_view(entry.name, end - entry.name) : std::string_view{};
        return true;
    }
    bool ok = false;
    std::string_view name{};

private:
    FsDir dir_{};
    std::array<FsDirectoryEntry, 4> entries_{};
    s64 index_ = 0, count_ = 0;
    bool opened_ = false;
};

u64 fileId(std::string_view name) {
    if (!(name.size() == 21 && name.ends_with(".m3u8"))
        && !(name.size() == 20 && name.ends_with(".bak")))
        return 0;
    u64 id = 0;
    for (char c : name.substr(0, 16)) {
        if (c >= '0' && c <= '9')
            id = (id << 4) | (c - '0');
        else if (c >= 'a' && c <= 'f')
            id = (id << 4) | (c - 'a' + 10);
        else
            return 0;
    }
    return id;
}

struct Catalog {
    UiLanguage language = UiLanguage::Ru;
    std::array<u64, PlaylistCatalogLimit> ids{};
    unsigned count = 0;

    bool read(FsFileSystem& sd, const std::atomic<bool>& stop) {
        if (stop.load(std::memory_order_acquire)) {
            if (catalogTrace) catalogTrace->internal("catalog-cancel-no-dir-open");
            return false;
        }
        DirectoryReader reader(sd, Directory.data());
        while (!stop.load(std::memory_order_relaxed) && reader.next()) {
            const auto id = fileId(reader.name);
            if (!id || id == FrequentPlaylistId || std::find(ids.begin(), ids.begin() + count, id) != ids.begin() + count)
                continue;
            if (count == ids.size()) {
                if (catalogTrace) catalogTrace->internal("catalog-limit-no-fs-error");
                return false;
            }
            ids[count++] = id;
        }
        if (stop.load(std::memory_order_acquire)) {
            if (catalogTrace) catalogTrace->internal("catalog-cancel");
            return false;
        }
        std::sort(ids.begin(), ids.begin() + count);
        return reader.ok;
    }

    void page(FsFileSystem& sd, unsigned first, PlaylistResult& out) const {
        out.first = count ? std::min(first, (count - 1) / PlaylistRows * PlaylistRows) : 0;
        out.total = count;
        for (unsigned i = out.first; i < count && out.count < PlaylistRows; ++i)
            out.lists[out.count++] = entry(sd, ids[i]);
        out.more = out.first + out.count < count;
    }

    void grid(FsFileSystem& sd, const PlaylistRequest& request, PlaylistResult& out) const {
        out.total = count + CollectionExtras;
        const auto focus = std::find(ids.begin(), ids.begin() + count, request.id);
        out.focus = request.id == FrequentPlaylistId ? 2
            : focus == ids.begin() + count ? moveInList(request.index, out.total, 0)
            : unsigned(focus - ids.begin()) + CollectionExtras;
        out.first = gridFirst(out.focus, request.first, out.total);
        for (unsigned i = out.first; i < out.total && out.count < CollectionTiles; ++i) {
            if (i >= CollectionExtras)
                out.lists[out.count] = entry(sd, ids[i - CollectionExtras]);
            else if (i == 2) {
                out.lists[out.count].id = FrequentPlaylistId;
                setPlaylistName(out.lists[out.count].name, text(language, TextId::Frequent));
            }
            ++out.count;
        }
        out.more = out.first + out.count < out.total;
    }

    PlaylistEntry entry(FsFileSystem& sd, u64 id) const {
        ListReader reader(sd, id);
        PlaylistEntry row{id, reader.name};
        if (!reader.ok())
            setPlaylistName(row.name, text(language, TextId::DamagedPlaylist));
        return row;
    }

    bool nameFor(FsFileSystem& sd, u64 id, const PlaylistName& input, PlaylistName& name) const {
        if (!setPlaylistName(name, input.data()))
            return false;
        const std::string_view enPrefix = text(UiLanguage::En, TextId::NumberedPlaylist);
        const std::string_view ruPrefix = text(UiLanguage::Ru, TextId::NumberedPlaylist);
        std::bitset<PlaylistCatalogLimit + 2> used;
        for (unsigned i = 0; i < count; ++i) {
            ListReader reader(sd, ids[i]);
            if (!reader.ok() || ids[i] == id)
                continue;
            if (name[0] && name == reader.name)
                return false;
            const std::string_view existing(reader.name.data());
            const auto prefix = existing.starts_with(enPrefix) ? enPrefix : ruPrefix;
            if (!existing.starts_with(prefix))
                continue;
            unsigned n = 0;
            for (const char c : existing.substr(prefix.size())) {
                if (c < '0' || c > '9' || n > PlaylistCatalogLimit) {
                    n = 0;
                    break;
                }
                n = n * 10 + (c - '0');
            }
            if (n < used.size())
                used.set(n);
        }
        if (!name[0]) {
            unsigned index = 1;
            while (used.test(index))
                ++index;
            std::snprintf(name.data(), name.size(), "%s%u", text(language, TextId::NumberedPlaylist), index);
        }
        return true;
    }
};

bool playable(FsFileSystem& sd, const TrackPath& track) {
    if (!track[0])
        return false;
    SdPath full{};
    std::memcpy(full.data(), track.data(), track.size());
    FsFile file{};
    if (R_FAILED(fsFsOpenFile(&sd, full.data(), FsOpenMode_Read, &file)))
        return false;
    s64 bytes = 0;
    const bool ok = R_SUCCEEDED(fsFileGetSize(&file, &bytes)) && bytes > 0;
    fsFileClose(&file);
    return ok;
}

bool makeTrack(TrackPath& track, std::string_view path) {
    path = playlistPath(path);
    if (path.empty() || codecFromPath(path) == Codec::Unknown)
        return false;
    track = {};
    std::memcpy(track.data(), path.data(), path.size());
    return true;
}

template<class Add>
bool addSources(const PlaylistRequest& request, FsFileSystem& sd, unsigned capacity,
    PlaylistResult& out, Add add, const std::atomic<bool>& stop) {
    const auto append = [&](std::string_view path) {
        TrackPath track{};
        if (out.changed >= capacity || !makeTrack(track, path) || !playable(sd, track)) {
            ++out.skipped;
            return true;
        }
        if (!add(track))
            return false;
        ++out.changed;
        return true;
    };

    if (request.action == PlaylistAction::AddTrack)
        return append(request.source.data());

    DirectoryReader reader(sd, request.source.data());
    const std::string_view base(request.source.data());
    SdPath path{};
    std::memcpy(path.data(), base.data(), base.size());
    size_t prefix = base.size();
    if (!base.ends_with('/') && prefix + 1 < path.size())
        path[prefix++] = '/';
    while (!stop.load(std::memory_order_acquire) && reader.next()) {
        const auto name = reader.name;
        if (name.empty() || codecFromPath(name) == Codec::Unknown)
            continue;
        if (prefix + name.size() >= path.size()) {
            ++out.skipped;
            continue;
        }
        std::memcpy(path.data() + prefix, name.data(), name.size());
        if (!append({path.data(), prefix + name.size()}))
            return false;
    }
    return reader.ok && !stop.load(std::memory_order_acquire);
}

bool readPage(FsFileSystem& sd, u64 id, unsigned first, PlaylistResult& out) {
    ListReader reader(sd, id);
    TrackPath track{};
    unsigned index = 0;
    while (reader.next(track)) {
        if (index++ >= first && out.count < PlaylistRows)
            out.tracks[out.count++] = track;
    }
    out.name = reader.name;
    out.total = reader.total;
    out.first = first;
    out.more = out.first + out.count < out.total;
    return reader.ok();
}

bool assignCover(FsFileSystem& sd, const SdPath& source, TrackPath& out) {
    const auto path = coverPath(source.data());
    if (path.empty())
        return false;
    SdPath full{};
    std::memcpy(full.data(), path.data(), path.size());
    FsDirEntryType type{};
    if (R_FAILED(entryType(sd, full, type)) || type != FsDirEntryType_File)
        return false;
    FsFile file{};
    if (R_FAILED(fsFsOpenFile(&sd, full.data(), FsOpenMode_Read, &file)))
        return false;
    s64 size = 0;
    u64 got = 0;
    unsigned char magic[8]{};
    const bool read = R_SUCCEEDED(fsFileGetSize(&file, &size)) && size >= 8 && size <= CoverInputLimit
        && R_SUCCEEDED(fsFileRead(&file, 0, magic, sizeof(magic), FsReadOption_None, &got)) && got == sizeof(magic);
    fsFileClose(&file);
    const bool valid = read && (coverFile(path) == CoverFile::Jpeg ? magic[0] == 0xff && magic[1] == 0xd8
        : std::memcmp(magic, "\x89PNG\r\n\x1a\n", sizeof(magic)) == 0);
    if (valid) {
        out = {};
        std::memcpy(out.data(), path.data(), path.size());
    }
    return valid;
}

bool editList(FsFileSystem& sd, const PlaylistRequest& request, const PlaylistName& name,
    PlaylistResult& out, const std::atomic<bool>& stop) {
    const auto action = request.action;
    TrackPath cover{};
    if (action == PlaylistAction::SetCover) {
        if (!assignCover(sd, request.source, cover))
            return false;
    } else if (action != PlaylistAction::ResetCover) {
        ListReader reader(sd, request.id);
        if (!reader.cover(cover))
            return false;
    }
    ListWriter writer(sd, request.id, name, cover);
    if (!writer.good())
        return false;

    unsigned length = 0;
    {
        ListReader reader(sd, request.id);
        TrackPath track{}, moved{};
        const bool indexed = action == PlaylistAction::Remove || action == PlaylistAction::Move;
        if (indexed) {
            while (reader.next(track)) {
                if (reader.total - 1 == request.index)
                    moved = track;
            }
            if (!reader.ok() || request.index >= reader.total || moved != request.expected
                || (action == PlaylistAction::Move && (request.target >= reader.total || !moved[0])))
                return false;
            reader.rewind();
        }

        unsigned written = 0;
        while (writer.good() && !stop.load(std::memory_order_acquire) && reader.next(track)) {
            ++length;
            if (action == PlaylistAction::Empty || (length == request.index + 1 && indexed))
                continue;
            if (!track[0])
                return false;
            if (action == PlaylistAction::Move && written == request.target) {
                writer.append(moved);
                ++written;
            }
            writer.append(track);
            ++written;
        }
        if (!reader.ok() || !writer.good() || stop.load(std::memory_order_acquire))
            return false;
        if (action == PlaylistAction::Move && written == request.target)
            writer.append(moved);
    }

    if (action == PlaylistAction::AddTrack || action == PlaylistAction::AddFolder) {
        const bool added = addSources(request, sd, QueueLimit - length, out,
            [&](const TrackPath& track) { writer.append(track); return writer.good(); }, stop);
        if (!added || !out.changed)
            return false;
    }
    if (!writer.commit(true)) {
        out.changed = 0;
        return false;
    }
    return true;
}

} // namespace

bool readFrequent(FsFileSystem& sd, std::span<FrequentTrack> top, unsigned& count, FrequentRead control) {
    using namespace tune::counts;
    count = 0;
    FsFile file{};
    bool opened = false;
    if (R_FAILED(OpenSnapshot(sd, file, opened)))
        return false;
    if (!opened)
        return control.alive();
    s64 bytes = 0;
    bool ok = R_SUCCEEDED(fsFileGetSize(&file, &bytes)) && bytes >= 0;
    if (ok && !top.empty()) {
        Lines rows(&file, bytes, ReadAt);
        const auto precedes = [](const FrequentTrack& a, const FrequentTrack& b) {
            return Higher(a.rank, b.rank) || (!Higher(b.rank, a.rank) &&
                std::strcmp(a.path.data(), b.path.data()) < 0);
        };
        Row row;
        for (unsigned n = 0; n < RecordLimit && control.alive() && rows.Next(row); ++n) {
            FrequentTrack entry{};
            if (!makeTrack(entry.path, row.path))
                continue;
            entry.rank = row.rank;
            auto end = top.begin() + count;
            if (count == top.size() && !precedes(entry, top.back()))
                continue;
            const auto duplicate = std::find_if(top.begin(), end, [&](const FrequentTrack& value) {
                return entry.path == value.path;
            });
            if (duplicate != end && !precedes(entry, *duplicate))
                continue;
            if (!playable(sd, entry.path))
                continue;
            if (duplicate != end) {
                std::move(duplicate + 1, end, duplicate);
                --end;
                --count;
            } else if (count == top.size()) {
                --end;
                --count;
            }
            const auto at = std::lower_bound(top.begin(), end, entry, precedes);
            std::move_backward(at, end, end + 1);
            *at = entry;
            ++count;
        }
        ok = !rows.Failed();
    }
    fsFileClose(&file);
    return ok && control.alive();
}

bool readPlaylistArtwork(FsFileSystem& sd, u64 id, const Generation& latest, u64 ticket, PlaylistArtwork& out) {
    if (id == FrequentPlaylistId) {
        std::array<FrequentTrack, 8> tracks;
        if (!readFrequent(sd, tracks, out.count, {nullptr, &latest, ticket}))
            return false;
        for (unsigned i = 0; i < out.count; ++i)
            out.tracks[i] = tracks[i].path;
        return latest.current(ticket);
    }
    // The playlist worker owns .tmp/.bak transactions. This reader only opens
    // the published .m3u8 and never attempts recovery during a concurrent edit.
    ListReader reader(sd, id, false);
    if (!reader.cover(out.cover, &latest, ticket))
        return false;
    TrackPath track{};
    for (unsigned i = 0; i < out.tracks.size() && reader.next(track, &latest, ticket); ++i) {
        if (track[0])
            out.tracks[out.count++] = track;
    }
    return reader.ok() && latest.current(ticket);
}

bool TuneClient::requestPlaylist(const PlaylistRequest& request) {
    if (!started_)
        return false;
    mutexLock(&mutex_);
    const bool accepted = !playlistBusy_ && queued_ < CommandCapacity;
    if (accepted) {
        playlistBusy_ = true;
        playlistRequest_ = request;
        commands_[write_] = {TuneAction::Playlist};
        write_ = (write_ + 1) % CommandCapacity;
        ++queued_;
    }
    mutexUnlock(&mutex_);
    if (accepted)
        ueventSignal(&wake_);
    return accepted;
}

bool TuneClient::takePlaylist(PlaylistResult& result) {
    mutexLock(&mutex_);
    const bool ready = playlistReady_;
    if (ready) {
        result = playlistResult_;
        playlistReady_ = playlistBusy_ = false;
    }
    mutexUnlock(&mutex_);
    return ready;
}

void TuneClient::runPlaylist(u64 now) {
    // The UI cannot replace playlistRequest_ until it consumes this result.
    const auto& request = playlistRequest_;
    PlaylistResult result{};
    result.action = request.action;
    result.id = request.id;
    FsFileSystem sd{};
    static u64 serial = 0; // This method runs only on the IPC worker.
    const u64 operation = ++serial;
    CatalogTrace trace{};
    const bool debug = sdLogEnabled();
    if (debug) catalogTrace = &trace;
    const bool stopped = stop_.load(std::memory_order_acquire);
    const Result mount = fs_ && !stopped ? fsOpenSdCardFileSystem(&sd) : 0;
    if (fs_ && !stopped && R_SUCCEEDED(mount)) {
        if (debug) ++trace.sdOpen;
#ifdef __aarch64__
        if (debug) trace.sdDomain = serviceIsDomain(&sd.s);
#endif
        result.ok = accessPlaylist(sd, request, result, now);
        fsFsClose(&sd);
        if (debug) ++trace.sdClose;
    } else if (fs_) trace.fail("sd-open", mount);
    if (debug) {
        catalogTrace = nullptr;
        logLine("playlist trace request_seq=%llu op=%u fs=%u phase=%s result=0x%08X sd=%u/%u dir=%u/%u list_file=%u/%u sd_domain=%u dir_domain=%u",
            static_cast<unsigned long long>(operation), unsigned(request.action), fs_,
            stopped ? "worker-stop-no-fs-call" : !fs_ ? "fs-not-initialized-no-call" : trace.phase, trace.result,
            trace.sdOpen, trace.sdClose, trace.dirOpen, trace.dirClose, trace.fileOpen, trace.fileClose,
            trace.sdDomain, trace.dirDomain);
    }

    logLine("playlist op=%u ok=%u partial=%u changed=%u skipped=%u queue=%u",
        unsigned(result.action), result.ok, result.partial, result.changed, result.skipped, result.queueSize);
    mutexLock(&mutex_);
    playlistResult_ = result;
    playlistReady_ = true;
    mutexUnlock(&mutex_);
}

bool TuneClient::accessPlaylist(FsFileSystem& sd, const PlaylistRequest& request, PlaylistResult& out, u64 now) {
    const auto action = request.action;
    // Grid uses the ID as a selection anchor, including the Frequent tile.
    if (request.id == FrequentPlaylistId && action != PlaylistAction::Grid && action != PlaylistAction::Catalog) {
        if (action != PlaylistAction::Open && action != PlaylistAction::Play && action != PlaylistAction::VerifyReset)
            return false;
        if (action == PlaylistAction::VerifyReset) {
            FrequentTrack first{};
            return readFrequent(sd, std::span(&first, 1), out.total, {&stop_});
        }
        const std::unique_ptr<FrequentTrack[]> top(new(std::nothrow) FrequentTrack[FrequentLimit]);
        unsigned count = 0;
        if (!top || !readFrequent(sd, {top.get(), FrequentLimit}, count, {&stop_}))
            return false;
        if (action == PlaylistAction::Open) {
            out.total = count;
            out.first = count ? std::min(request.first, ((count - 1) / PlaylistRows) * PlaylistRows) : 0;
            setPlaylistName(out.name, tr(TextId::Frequent));
            for (unsigned i = out.first; i < count && out.count < PlaylistRows; ++i) {
                out.tracks[out.count] = top[i].path;
                out.listens[out.count++] = top[i].rank.count;
            }
            out.more = out.first + out.count < count;
            return true;
        }
        const auto begin = top.get(), end = begin + count;
        const auto start = request.expected[0] ? std::find_if(begin, end, [&](const FrequentTrack& value) {
            return value.path == request.expected;
        }) : begin;
        if (start == end) {
            out.empty = count == 0;
            return false;
        }
        return loadQueue(request, out, count, start->path, [&] {
            for (auto item = begin; item != end && !stop_.load(std::memory_order_acquire); ++item) {
                if (R_FAILED(overlayEnqueue(item->path.data())))
                    return false;
                ++out.changed;
            }
            return out.changed == count;
        });
    }
    if (!request.id && (action == PlaylistAction::AddTrack || action == PlaylistAction::AddFolder)) {
        u32 count = 0;
        if (!state_.ready() || R_FAILED(tuneGetPlaylistSize(&count)) || count > QueueLimit)
            return false;
        const bool added = addSources(request, sd, QueueLimit - count, out, [&](const TrackPath& track) {
            return R_SUCCEEDED(overlayEnqueue(track.data()));
        }, stop_);
        const bool verified = R_SUCCEEDED(tuneGetPlaylistSize(&out.queueSize))
            && count + out.changed == out.queueSize;
        out.partial = !added || !verified;
        refresh(now);
        return added && verified && out.changed;
    }

    if (action == PlaylistAction::Catalog || action == PlaylistAction::Grid
        || action == PlaylistAction::Create || action == PlaylistAction::Rename) {
        constexpr SdPath root{"/config"};
        constexpr SdPath config{"/config/sys-tune"};
        fsFsCreateDirectory(&sd, root.data());
        fsFsCreateDirectory(&sd, config.data());
        fsFsCreateDirectory(&sd, Directory.data());
        Catalog catalog{language_};
        if (!catalog.read(sd, stop_))
            return false;
        if (action == PlaylistAction::Catalog) {
            catalog.page(sd, request.first, out);
            return true;
        }
        if (action == PlaylistAction::Grid) {
            catalog.grid(sd, request, out);
            return true;
        }
        PlaylistName name{};
        if (!catalog.nameFor(sd, request.id, request.name, name))
            return false;
        if (action == PlaylistAction::Create) {
            if (catalog.count == PlaylistCatalogLimit)
                return false;
            // IDs are independent of names. Check all transaction paths before claiming an ID.
            u64 id = armGetSystemTick() | 1;
            for (unsigned attempt = 0; attempt <= PlaylistCatalogLimit; ++attempt, ++id) {
                if (id && id != FrequentPlaylistId && missing(sd, listPath(id, ".m3u8")) && missing(sd, listPath(id, ".bak"))
                    && missing(sd, listPath(id, ".tmp"))) {
                    ListWriter writer(sd, id, name);
                    out.id = id;
                    out.name = name;
                    return writer.commit(false);
                }
            }
            return false;
        }
        if (!editList(sd, request, name, out, stop_))
            return false;
        out.name = name;
        return true;
    }

    if (!request.id)
        return false;
    if (action == PlaylistAction::Open)
        return readPage(sd, request.id, request.first, out);
    if (action == PlaylistAction::Delete) {
        if (!recover(sd, request.id))
            return false;
        return removeFile(sd, listPath(request.id, ".tmp"))
            && removeFile(sd, listPath(request.id, ".bak"))
            && removeFile(sd, listPath(request.id, ".m3u8"));
    }
    if (action == PlaylistAction::Play)
        return playSavedList(sd, request, out);
    PlaylistName name{};
    {
        ListReader reader(sd, request.id);
        if (!reader.ok())
            return false;
        name = reader.name;
    }
    if (!editList(sd, request, name, out, stop_))
        return false;
    return true;
}

bool TuneClient::playSavedList(FsFileSystem& sd, const PlaylistRequest& request, PlaylistResult& out) {
    if (!state_.ready())
        return false;
    ListReader reader(sd, request.id);
    TrackPath track{};
    unsigned ready = 0;
    std::bitset<QueueLimit> validated;
    while (!stop_.load(std::memory_order_acquire) && reader.next(track)) {
        if (playable(sd, track)) {
            validated.set(reader.total - 1);
            ++ready;
        } else {
            ++out.skipped;
        }
    }
    if (!reader.ok() || stop_.load(std::memory_order_acquire))
        return false;
    reader.rewind();
    return loadQueue(request, out, ready, {}, [&] {
        while (!stop_.load(std::memory_order_acquire) && reader.next(track)) {
            if (!validated.test(reader.total - 1))
                continue;
            if (!track[0] || R_FAILED(overlayEnqueue(track.data())))
                return false;
            ++out.changed;
        }
        return reader.ok() && out.changed == ready;
    });
}

template<class Enqueue>
bool TuneClient::loadQueue(const PlaylistRequest& request, PlaylistResult& out, unsigned ready,
                           const TrackPath& start, Enqueue enqueue) {
    if (!state_.ready())
        return false;
    u32 previous = 0;
    if (!ready) {
        out.empty = true;
        return false;
    }
    if (R_FAILED(tuneGetPlaylistSize(&previous)))
        return false;
    out.queueSize = previous;
    if (previous && !request.replaceQueue) {
        out.needsReplace = true;
        return true;
    }

    bool cleared = false;
    const bool pushed = loadPlaylistTracks(ready, [&] {
        if (!previous)
            return true;
        cleared = R_SUCCEEDED(tuneClearQueue());
        u32 remaining = 0;
        return cleared && R_SUCCEEDED(tuneGetPlaylistSize(&remaining)) && !remaining;
    }, enqueue);

    const bool verified = R_SUCCEEDED(tuneGetPlaylistSize(&out.queueSize)) && out.queueSize == out.changed;
    bool playing = false;
    if (verified && out.changed && !stop_.load(std::memory_order_acquire)) {
        // Resolve the requested path in the actual order returned by API 4.
        for (unsigned i = 0; i < out.queueSize && !stop_.load(std::memory_order_acquire); ++i) {
            TrackPath item{};
            if (R_FAILED(tuneGetPlaylistItem(i, item.data(), item.size())))
                break;
            if (!start[0] || item == start) {
                playing = sameQueueItem(i, item) && R_SUCCEEDED(tuneSelect(i));
                break;
            }
        }
    }
    if (cleared || playing) {
        seek_ = {};
        previousTrack_ = state_.track;
        state_.track = {};
        transitionUntil_ = armGetSystemTick() + armGetSystemTickFreq() / 2;
    }
    out.partial = (cleared || out.changed) && (!pushed || !verified || !playing);
    if (out.changed < ready)
        out.skipped += ready - out.changed;
    refresh(armGetSystemTick());
    return pushed && verified && playing;
}

} // namespace stage1
