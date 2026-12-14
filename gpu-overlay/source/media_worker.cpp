#include "media_worker.hpp"
#include "cover_decode.hpp"
#include "frame.hpp"
#include "playlist_format.hpp"
#include "startup_log.hpp"

#include <bit>
#include <cstring>
#include <cstdio>
#include <span>

namespace stage1 {
namespace {

bool saveAppearance(FsFileSystem& sd, Appearance appearance) {
    constexpr char current[] = "/config/sys-tune/ui.ini";
    constexpr char temporary[] = "/config/sys-tune/ui.ini.tmp";
    constexpr char backup[] = "/config/sys-tune/ui.ini.bak";
    constexpr Result missing = MAKERESULT(2, 1);
    fsFsCreateDirectory(&sd, "/config");
    fsFsCreateDirectory(&sd, "/config/sys-tune");
    FsDirEntryType type{};
    Result rc = fsFsGetEntryType(&sd, current, &type);
    if (rc == missing && R_SUCCEEDED(fsFsGetEntryType(&sd, backup, &type))) {
        rc = fsFsRenameFile(&sd, backup, current);
        if (R_FAILED(rc))
            return false;
    }
    if (rc != missing && (R_FAILED(rc) || type != FsDirEntryType_File))
        return false;
    const bool exists = R_SUCCEEDED(rc);
    char contents[96];
    const int size = std::snprintf(contents, sizeof(contents),
        "[appearance]\ntheme=%s\ngradient=%s\nwindow_border=%s\nui_gradient=%s\n",
        appearance.sony ? "sony" : "latitude", appearance.gradient ? "system" : "off",
        appearance.windowBorder ? "on" : "off", appearance.uiGradient ? "on" : "off");
    fsFsDeleteFile(&sd, temporary);
    if (R_FAILED(fsFsCreateFile(&sd, temporary, size, 0)))
        return false;
    FsFile file{};
    if (R_FAILED(fsFsOpenFile(&sd, temporary, FsOpenMode_Write, &file)))
        return false;
    const Result write = fsFileWrite(&file, 0, contents, size, FsWriteOption_Flush);
    fsFileClose(&file);
    if (R_FAILED(write))
        return false;
    if (exists) {
        const Result remove = fsFsDeleteFile(&sd, backup);
        if (remove != missing && R_FAILED(remove))
            return false;
    }
    // HOS rename refuses an existing destination. Readers use the backup
    // during the gap between the two renames and after an interrupted save.
    const bool published = replacePlaylistFile(exists,
        [&] { return R_SUCCEEDED(fsFsRenameFile(&sd, current, backup)); },
        [&] { return R_SUCCEEDED(fsFsRenameFile(&sd, temporary, current)); },
        [&] { return R_SUCCEEDED(fsFsRenameFile(&sd, backup, current)); });
    if (published)
        fsFsDeleteFile(&sd, backup);
    return published;
}

class MediaFile {
public:
    MediaFile(FsFileSystem& sd, const char* path, const Generation& wanted, u64 generation)
        : wanted_(wanted), generation_(generation) {
        SdPath full{};
        const size_t length = std::strlen(path);
        if (length >= full.size() || !wanted.current(generation))
            return;
        std::memcpy(full.data(), path, length + 1);
        open_ = R_SUCCEEDED(fsFsOpenFile(&sd, full.data(), FsOpenMode_Read, &file_));
        if (open_) {
            s64 size = 0;
            if (R_SUCCEEDED(fsFileGetSize(&file_, &size)) && size > 0)
                size_ = size;
        }
    }

    ~MediaFile() {
        if (open_)
            fsFileClose(&file_);
    }

    Reader reader() { return {this, size_, read, &wanted_, generation_}; }
    bool opened() const { return open_; }
    bool readError() const { return readError_; }

private:
    static bool read(void* context, std::uint64_t offset, void* out, std::size_t bytes) {
        return static_cast<MediaFile*>(context)->readAt(offset, out, bytes);
    }

    bool readAt(u64 offset, void* out, std::size_t bytes) {
        if (!Span{cacheOffset_, cached_}.contains(offset, bytes)) {
            if (bytes >= sizeof(buffer_))
                return raw(offset, out, bytes);
            cacheOffset_ = offset;
            cached_ = std::min<u64>(sizeof(buffer_), size_ - offset);
            if (!raw(offset, buffer_, cached_)) {
                cached_ = 0;
                return false;
            }
        }
        std::memcpy(out, buffer_ + (offset - cacheOffset_), bytes);
        return true;
    }

    bool raw(u64 offset, void* out, u64 bytes) {
        u64 got = 0;
        const bool ok = R_SUCCEEDED(fsFileRead(&file_, offset, out, bytes, FsReadOption_None, &got)) && got == bytes;
        readError_ |= !ok;
        return ok;
    }

    FsFile file_{};
    bool open_ = false;
    bool readError_ = false;
    u64 size_ = 0;
    const Generation& wanted_;
    u64 generation_;
    unsigned char buffer_[4096];
    u64 cacheOffset_ = 0, cached_ = 0;
};

constexpr char TrackCacheDir[] = "/config/sys-tune/cache";
constexpr unsigned CacheNameBytes = 20;
constexpr unsigned CacheEntries = 256;
constexpr unsigned CoverRgbBytes = CoverSize * CoverSize * 3;
constexpr unsigned CacheTagsBytes = 3 * (TagText{}.size() - 1);
using CachePath = std::array<char, sizeof(TrackCacheDir) + CacheNameBytes + sizeof(".tmp")>;

u64 trackCacheKey(const char* path) {
    u64 key = 14695981039346656037ull;
    for (; *path; ++path)
        key = (key ^ static_cast<unsigned char>(*path)) * 1099511628211ull;
    return key;
}

CachePath trackCachePath(u64 key) {
    CachePath path{};
    std::memcpy(path.data(), TrackCacheDir, sizeof(TrackCacheDir) - 1);
    auto* name = path.data() + sizeof(TrackCacheDir);
    name[-1] = '/';
    for (unsigned i = 16; i-- > 0; key >>= 4)
        name[i] = "0123456789abcdef"[key & 15];
    std::memcpy(name + 16, ".4rt", 5);
    return path;
}

u32 cacheHash(const void* data, size_t size, u32 hash = 2166136261u) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i)
        hash = (hash ^ bytes[i]) * 16777619u;
    return hash;
}

enum CacheFlag : u8 { CachedCover = 1, CachedBackdrop = 2, CachedAverage = 4, CachedLinear = 8 };

// 4RT1 uses a fixed little-endian prefix followed by three sized UTF-8 fields,
// then RGB888 and blurred Sony RGBA8888 if CachedCover is set.
struct CacheRecord {
    struct Header {
        char magic[4];
        u16 version, bytes;
        u64 key, sourceSize, frames, audioBytes;
        u32 rate, bits, channels, kbps;
        float brightness;
        u32 headerHash, coverHash, backdropHash;
        u16 lengths[3];
        u8 codec, flags;
    } header;
    char text[CacheTagsBytes];
};
static_assert(sizeof(CacheRecord::Header) == 80 && offsetof(CacheRecord, text) == 80
    && std::endian::native == std::endian::little);

[[gnu::noinline]] bool readCachedTile(Reader source, const CacheRecord::Header& h, ImageTarget cover) {
    constexpr unsigned Rows = 8, Pitch = CoverSize * 3;
    std::array<unsigned char, Rows * Pitch> block;
    u32 hash = 2166136261u;
    for (unsigned start = 0; start < CoverSize; start += Rows) {
        if (!source.read(h.bytes + start * Pitch, block.data(), block.size()))
            return false;
        hash = cacheHash(block.data(), block.size(), hash);
        for (unsigned y = 0; y < Rows; y += 2) {
            const auto* rgb = block.data() + y * Pitch;
            auto* pixel = cover.pixels + (start + y) / 2 * cover.pitch;
            for (unsigned x = 0; x < TileSize; ++x, rgb += 6, pixel += 4) {
                for (unsigned c = 0; c < 3; ++c)
                    pixel[c] = (rgb[c] + rgb[c + 3] + rgb[c + Pitch] + rgb[c + Pitch + 3] + 2) / 4;
                pixel[3] = 255;
            }
        }
    }
    return hash == h.coverHash;
}

[[gnu::noinline]] bool readTrackCache(FsFileSystem& sd, u64 key, u64 sourceSize, Codec codec,
    const Generation& latest, u64 ticket, ImageTarget cover, ImageTarget backdrop, MediaResult& result) {
    const auto path = trackCachePath(key);
    MediaFile file(sd, path.data(), latest, ticket);
    auto source = file.reader();
    CacheRecord record;
    auto& h = record.header;
    if (!source.read(0, &h, sizeof(h)) || std::memcmp(h.magic, "4RT1", 4) != 0 || h.version != 1
        || h.key != key || h.sourceSize != sourceSize || h.codec != static_cast<u8>(codec)
        || h.flags > (CachedCover | CachedBackdrop | CachedAverage | CachedLinear)
        || ((h.flags & CachedBackdrop) && !(h.flags & CachedCover))
        || !(h.brightness >= 0.f && h.brightness <= 1.f))
        return false;
    for (const auto length : h.lengths)
        if (length >= TagText{}.size())
            return false;
    const unsigned textSize = h.lengths[0] + h.lengths[1] + h.lengths[2];
    const bool hasCover = h.flags & CachedCover;
    if (h.bytes != sizeof(h) + textSize
        || source.size != h.bytes + (hasCover ? CoverRgbBytes + BackdropBytes : 0)
        || !source.read(sizeof(h), record.text, textSize))
        return false;
    const u32 headerHash = h.headerHash;
    h.headerHash = 0;
    if (headerHash != cacheHash(&record, h.bytes))
        return false;

    if (hasCover && backdrop.pixels && (!source.read(h.bytes + CoverRgbBytes, backdrop.pixels, BackdropBytes)
        || cacheHash(backdrop.pixels, BackdropBytes) != h.backdropHash))
        return false;
    if (hasCover && cover.edge == TileSize && !readCachedTile(source, h, cover))
        return false;
    if (hasCover && cover.edge == CoverSize) {
        auto* pixels = cover.pixels;
        if (!source.read(h.bytes, pixels, CoverRgbBytes) || cacheHash(pixels, CoverRgbBytes) != h.coverHash)
            return false;
        // The full atlas is tightly packed. Expand each row from its far end,
        // starting at the bottom, so RGB can be read straight into the atlas.
        for (unsigned i = CoverSize * CoverSize; i-- > 0;) {
            pixels[4 * i + 3] = 255;
            pixels[4 * i + 2] = pixels[3 * i + 2];
            pixels[4 * i + 1] = pixels[3 * i + 1];
            pixels[4 * i] = pixels[3 * i];
        }
    }

    result.hasImage = hasCover && cover.pixels;
    result.coverStatus = hasCover ? CoverStatus::Ok : CoverStatus::Parse;
    if (hasCover && backdrop.pixels)
        result.backdrop = {h.brightness, bool(h.flags & CachedBackdrop)};
    auto& metadata = result.info;
    metadata.frames = h.frames;
    metadata.audioBytes = h.audioBytes;
    metadata.rate = h.rate;
    metadata.bits = h.bits;
    metadata.channels = h.channels;
    metadata.kbps = h.kbps;
    metadata.average = h.flags & CachedAverage;
    metadata.linear = h.flags & CachedLinear;
    const char* text = record.text;
    unsigned field = 0;
    for (auto* destination : {&metadata.title, &metadata.artist, &metadata.album}) {
        const auto length = h.lengths[field++];
        std::memcpy(destination->data(), text, length);
        text += length;
    }
    return true;
}

// A 256-entry cap bounds generated .4rt data to under 50 MiB. On overflow
// evict existing entries in directory order, amortizing scans with a small batch.
[[gnu::noinline]] bool reserveTrackCacheSlot(FsFileSystem& sd, const Generation& latest, u64 ticket) {
    FsDir dir{};
    if (R_FAILED(fsFsOpenDirectory(&sd, TrackCacheDir, FsDirOpenMode_ReadFiles | FsDirOpenMode_NoFileSize, &dir)))
        return false;
    std::array<FsDirectoryEntry, 8> entries;
    std::array<std::array<char, CacheNameBytes + 1>, 16> victims;
    size_t count = 0;
    unsigned stored = 0;
    bool complete = false;
    while (latest.current(ticket)) {
        s64 read = 0;
        if (R_FAILED(fsDirRead(&dir, &read, entries.size(), entries.data()))
            || read < 0 || static_cast<size_t>(read) > entries.size())
            break;
        if (!read) {
            complete = true;
            break;
        }
        for (s64 i = 0; i < read; ++i) {
            const auto* name = entries[i].name;
            if (std::memcmp(name + 16, ".4rt", 5) != 0)
                continue;
            const auto isHex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
            if (!std::all_of(name, name + 16, isHex))
                continue;
            ++count;
            if (stored < victims.size())
                std::memcpy(victims[stored++].data(), name, victims[0].size());
        }
    }
    fsDirClose(&dir);
    if (!complete)
        return false;
    if (count >= CacheEntries) {
        auto path = trackCachePath(0);
        for (unsigned i = 0; i < stored && latest.current(ticket); ++i) {
            std::memcpy(path.data() + sizeof(TrackCacheDir), victims[i].data(), victims[i].size());
            if (R_SUCCEEDED(fsFsDeleteFile(&sd, path.data())))
                --count;
        }
    }
    return count < CacheEntries && latest.current(ticket);
}

[[gnu::noinline]] bool writeCachePixels(FsFile& file, CacheRecord::Header& h, ImageTarget cover,
    const unsigned char* backdrop, const Generation& latest, u64 ticket) {
    constexpr unsigned Rows = 16;
    std::array<unsigned char, CoverSize * Rows * 3> block;
    u32 hash = 2166136261u;
    for (unsigned first = 0; first < CoverSize; first += Rows) {
        if (!latest.current(ticket))
            return false;
        auto* rgb = block.data();
        for (unsigned y = first; y < first + Rows; ++y) {
            const auto* pixel = cover.pixels + y * cover.pitch;
            for (unsigned x = 0; x < CoverSize; ++x, pixel += 4, rgb += 3) {
                std::memcpy(rgb, pixel, 3);
            }
        }
        hash = cacheHash(block.data(), block.size(), hash);
        if (R_FAILED(fsFileWrite(&file, h.bytes + first * CoverSize * 3, block.data(), block.size(), FsWriteOption_None)))
            return false;
    }
    h.coverHash = hash;
    h.backdropHash = cacheHash(backdrop, BackdropBytes);
    return R_SUCCEEDED(fsFileWrite(&file, h.bytes + CoverRgbBytes, backdrop, BackdropBytes, FsWriteOption_None));
}

[[gnu::noinline]] bool writeTrackCache(FsFileSystem& sd, u64 key, u64 sourceSize, Codec codec,
    const Generation& latest, const MediaResult& result, ImageTarget cover, const unsigned char* backdrop) {
    const auto ticket = result.ticket;
    if (!latest.current(ticket))
        return false;
    if (result.hasImage)
        for (unsigned i = 0; i < CoverSize * CoverSize; ++i)
            if (cover.pixels[4 * i + 3] != 255)
                return false; // RGB888 cannot represent translucent covers.
    CacheRecord record;
    auto& h = record.header;
    const auto& m = result.info;
    h = {{'4','R','T','1'}, 1, sizeof(h), key, sourceSize, m.frames, m.audioBytes, m.rate, m.bits,
        m.channels, m.kbps, result.backdrop.brightness, 0, 0, 0, {}, static_cast<u8>(codec),
        static_cast<u8>((result.hasImage ? CachedCover : 0) | (result.backdrop.visible ? CachedBackdrop : 0)
            | (m.average ? CachedAverage : 0) | (m.linear ? CachedLinear : 0))};
    unsigned field = 0;
    for (const auto* tag : {&m.title, &m.artist, &m.album}) {
        const size_t length = std::strlen(tag->data());
        h.lengths[field++] = length;
        std::memcpy(record.text + (h.bytes - sizeof(h)), tag->data(), length);
        h.bytes += length;
    }

    const auto path = trackCachePath(key);
    auto tmp = path;
    std::memcpy(tmp.data() + sizeof(TrackCacheDir) + CacheNameBytes, ".tmp", 5);
    fsFsCreateDirectory(&sd, "/config");
    fsFsCreateDirectory(&sd, "/config/sys-tune");
    fsFsCreateDirectory(&sd, TrackCacheDir);
    fsFsDeleteFile(&sd, tmp.data());
    const s64 bytes = h.bytes + (result.hasImage ? CoverRgbBytes + BackdropBytes : 0);
    if (R_FAILED(fsFsCreateFile(&sd, tmp.data(), bytes, 0)))
        return false;

    FsFile file{};
    bool complete = false;
    if (R_SUCCEEDED(fsFsOpenFile(&sd, tmp.data(), FsOpenMode_Write, &file))) {
        if (!result.hasImage || writeCachePixels(file, h, cover, backdrop, latest, ticket)) {
            h.headerHash = cacheHash(&record, h.bytes);
            complete = latest.current(ticket)
                && R_SUCCEEDED(fsFileWrite(&file, 0, &record, h.bytes, FsWriteOption_Flush));
        }
        fsFileClose(&file);
    }
    if (complete && latest.current(ticket)) {
        FsDirEntryType type{};
        const auto rc = fsFsGetEntryType(&sd, path.data(), &type);
        // HOS cannot replace an existing file in RenameFile. Remove the old
        // cache entry only after the new data have been flushed and closed.
        const bool slot = rc == MAKERESULT(2, 1) ? reserveTrackCacheSlot(sd, latest, ticket)
            : R_SUCCEEDED(rc) && type == FsDirEntryType_File && R_SUCCEEDED(fsFsDeleteFile(&sd, path.data()));
        if (slot && latest.current(ticket) && R_SUCCEEDED(fsFsRenameFile(&sd, tmp.data(), path.data())))
            return true;
    }
    fsFsDeleteFile(&sd, tmp.data());
    return false;
}

enum class DirRead { Entry, End, Error, Cancelled };

char32_t lowerFolderChar(char32_t c) {
    if ((c >= U'A' && c <= U'Z') || (c >= U'А' && c <= U'Я'))
        return c + 32;
    return c == U'Ё' ? U'ё' : c;
}

bool matchesFolderName(std::string_view name, std::u32string_view keyword) {
    size_t i = 0;
    for (char32_t c : keyword) {
        const auto next = utf8Next(name, i);
        if (lowerFolderChar(next.codepoint) != c)
            return false;
        i = next.next;
    }
    return i == name.size();
}

bool musicalFolder(std::string_view name) {
    constexpr std::u32string_view names[]{U"music", U"ost", U"audio", U"soundtrack", U"soundtracks", U"flac",
        U"mp3", U"albums", U"музыка", U"аудио", U"саундтреки"};
    const auto wordChar = [](char32_t c) {
        c = lowerFolderChar(c);
        return (c >= U'a' && c <= U'z') || (c >= U'0' && c <= U'9') || (c >= U'а' && c <= U'я') || c == U'ё';
    };
    for (size_t first = 0, end = 0; end < name.size(); first = end) {
        auto c = utf8Next(name, end);
        if (!wordChar(c.codepoint)) {
            end = c.next;
            continue;
        }
        do {
            end = c.next;
            c = utf8Next(name, end);
        } while (wordChar(c.codepoint));
        for (auto keyword : names)
            if (matchesFolderName(name.substr(first, end - first), keyword))
                return true;
    }
    return false;
}

unsigned folderRank(const DirectoryRow& row, bool root) {
    if (!row.folder)
        return 3;
    const std::string_view name(row.name.data());
    if (musicalFolder(name))
        return 0;
    if (root) {
        constexpr std::u32string_view system[]{U"atmosphere", U"bootloader", U"config", U"emummc", U"nintendo",
            U"saltysd", U"scripts", U"switch", U"warmboot_mariko", U"4ifir", U"backup"};
        for (auto keyword : system)
            if (matchesFolderName(name, keyword))
                return 2;
    }
    return 1;
}

bool folderLess(const DirectoryRow& left, unsigned leftRank, const DirectoryRow& right, unsigned rightRank) {
    if (leftRank != rightRank)
        return leftRank < rightRank;
    const std::string_view a(left.name.data()), b(right.name.data());
    const auto weight = [](char32_t c) {
        c = lowerFolderChar(c);
        return c == U'ё' ? 2 * U'е' + 1 : 2 * c;
    };
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        const auto x = utf8Next(a, i), y = utf8Next(b, j);
        if (weight(x.codepoint) != weight(y.codepoint))
            return weight(x.codepoint) < weight(y.codepoint);
        i = x.next;
        j = y.next;
    }
    if ((i == a.size()) != (j == b.size()))
        return i == a.size();
    return a < b;
}

class DirectoryScanner {
public:
    ~DirectoryScanner() { close(); }

    void fetch(DirectoryPage& page, FsFileSystem& sd, const SdPath& path, DirectoryFilter filter,
        const Generation& desired) {
        if (!page.first || path_ != path || filter_ != filter || offset_ > page.first || error_) {
            path_ = path;
            filter_ = filter;
            rewind();
            offset_ = 0;
        }

        const auto result = filter == DirectoryFilter::Audio ? sorted(page, sd, desired) : stream(page, sd, desired);
        page.error = result == DirRead::Error;
        if (page.error || result == DirRead::Cancelled) {
            error_ = true;
            close();
        }
    }

private:
    void rewind() {
        close();
        dirs_ = true;
        done_ = error_ = hasLookahead_ = false;
        index_ = entries_ = 0;
    }

    DirRead stream(DirectoryPage& page, FsFileSystem& sd, const Generation& desired) {
        DirectoryRow item{};
        DirRead result = DirRead::Entry;
        while (offset_ < page.first) {
            result = take(item, sd, desired, page.ticket);
            if (result != DirRead::Entry)
                break;
            ++offset_;
        }
        while (result == DirRead::Entry && page.count < page.rows.size()) {
            result = take(item, sd, desired, page.ticket);
            if (result == DirRead::Entry) {
                page.rows[page.count++] = item;
                ++offset_;
            }
        }
        if (result == DirRead::Entry) {
            result = take(lookahead_, sd, desired, page.ticket);
            hasLookahead_ = result == DirRead::Entry;
            page.more = hasLookahead_;
        }
        return result;
    }

    DirRead sorted(DirectoryPage& page, FsFileSystem& sd, const Generation& desired) {
        for (;;) {
            const bool skip = offset_ < page.first;
            const unsigned limit = skip ? std::min(DirectoryRows, page.first - offset_) : DirectoryRows;
            const auto result = select(page, sd, desired, limit);
            if (result != DirRead::End || !skip)
                return result;
            page.count = 0;
            if (!page.more)
                return result;
        }
    }

    DirRead select(DirectoryPage& page, FsFileSystem& sd, const Generation& desired, unsigned limit) {
        // Keep only the next page of the global order. The last row is the
        // cursor for forward paging, so a large directory needs no name cache.
        rewind();
        const bool root = path_[1] == '\0';
        const unsigned afterRank = offset_ ? folderRank(lookahead_, root) : 0;
        unsigned ranks[DirectoryRows];
        DirectoryRow item{};
        page.more = false;
        DirRead result;
        while ((result = take(item, sd, desired, page.ticket)) == DirRead::Entry) {
            const unsigned rank = folderRank(item, root);
            if (offset_ && !folderLess(lookahead_, afterRank, item, rank))
                continue;
            unsigned pos = page.count;
            while (pos && folderLess(item, rank, page.rows[pos - 1], ranks[pos - 1]))
                --pos;
            if (page.count == limit)
                page.more = true;
            if (pos == limit)
                continue;
            page.count = std::min(page.count + 1, limit);
            for (unsigned i = page.count - 1; i > pos; --i) {
                page.rows[i] = page.rows[i - 1];
                ranks[i] = ranks[i - 1];
            }
            page.rows[pos] = item;
            ranks[pos] = rank;
        }
        if (result == DirRead::End && page.count) {
            offset_ += page.count;
            lookahead_ = page.rows[page.count - 1];
        }
        return result;
    }

    void close() {
        if (open_)
            fsDirClose(&dir_);
        open_ = false;
    }

    DirRead take(DirectoryRow& row, FsFileSystem& sd, const Generation& desired, u64 ticket) {
        if (hasLookahead_) {
            row = lookahead_;
            hasLookahead_ = false;
            return DirRead::Entry;
        }
        while (desired.current(ticket)) {
            if (done_)
                return DirRead::End;
            if (!open_) {
                const int mode = FsDirOpenMode_NoFileSize | (filter_ == DirectoryFilter::Audio
                    ? (FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles)
                    : dirs_ ? FsDirOpenMode_ReadDirs : FsDirOpenMode_ReadFiles);
                if (R_FAILED(fsFsOpenDirectory(&sd, path_.data(), mode, &dir_)))
                    return DirRead::Error;
                open_ = true;
                index_ = entries_ = 0;
            }
            if (index_ == entries_) {
                s64 read = 0;
                if (R_FAILED(fsDirRead(&dir_, &read, buffer_.size(), buffer_.data()))
                    || read < 0 || static_cast<size_t>(read) > buffer_.size())
                    return DirRead::Error;
                index_ = 0;
                entries_ = read;
                if (!entries_) {
                    close();
                    done_ = filter_ == DirectoryFilter::Audio || !dirs_;
                    dirs_ = false;
                    continue;
                }
            }
            const auto& entry = buffer_[index_++];
            const auto* end = static_cast<const char*>(std::memchr(entry.name, 0, sizeof(entry.name)));
            if (!end || end == entry.name)
                continue;
            const std::string_view name(entry.name, end - entry.name);
            const bool folder = entry.type == FsDirEntryType_Dir;
            if ((folder && name.front() == '.') || name.find('/') != name.npos
                || (!folder && (filter_ == DirectoryFilter::Images
                    ? coverFile(name) == CoverFile::Unknown : codecFromPath(name) == Codec::Unknown)))
                continue;
            row = {};
            std::memcpy(row.name.data(), entry.name, name.size());
            row.folder = folder;
            return DirRead::Entry;
        }
        return DirRead::Cancelled;
    }

    SdPath path_{};
    FsDir dir_{};
    std::array<FsDirectoryEntry, 8> buffer_{};
    DirectoryRow lookahead_{};
    unsigned offset_ = 0, index_ = 0, entries_ = 0;
    DirectoryFilter filter_ = DirectoryFilter::Audio;
    bool open_ = false, dirs_ = false;
    bool hasLookahead_ = false, done_ = false, error_ = false;
};

} // namespace

bool MediaWorker::initialize(unsigned char* coverPixels, bool backdrop) {
    coverPixels_ = coverPixels;
    backdropEnabled_ = backdrop;
    mutexInit(&mutex_);
    ueventCreate(&wake_, true);
    s32 uiPriority = 0x31;
    svcGetThreadPriority(&uiPriority, CUR_THREAD_HANDLE);
    const Result create = threadCreate(&thread_, threadEntry, this, nullptr, 48 * 1024,
        std::min(uiPriority + 4, 0x3f), -2);
    logResult("media worker threadCreate", create);
    if (R_FAILED(create))
        return false;
    const Result start = threadStart(&thread_);
    logResult("media worker threadStart", start);
    if (R_FAILED(start)) {
        threadClose(&thread_);
        return false;
    }
    started_ = true;
    return true;
}

MediaWorker::~MediaWorker() {
    if (started_) {
        stop_.store(true, std::memory_order_release);
        latestArtwork_.set(0);
        latestPage_.set(0);
        ueventSignal(&wake_);
        threadWaitForExit(&thread_);
        threadClose(&thread_);
    }
}

void MediaWorker::threadEntry(void* pointer) { static_cast<MediaWorker*>(pointer)->run(); }

void MediaWorker::requestArtwork(const ArtworkJob& job) {
    if (!started_)
        return;
    latestArtwork_.set(job.ticket);
    mutexLock(&mutex_);
    requestedArtwork_ = job;
    artworkPending_ = true;
    artworkResult_.ticket = 0;
    mutexUnlock(&mutex_);
    ueventSignal(&wake_);
}

bool MediaWorker::takeArtwork(u64 ticket, MediaResult& result) {
    if (!started_ || !latestArtwork_.current(ticket))
        return false;
    mutexLock(&mutex_);
    const bool available = artworkResult_.ticket == ticket;
    if (available) {
        result = artworkResult_;
        artworkResult_.ticket = 0;
    }
    mutexUnlock(&mutex_);
    return available;
}

void MediaWorker::cancelArtwork() {
    latestArtwork_.set(0);
    mutexLock(&mutex_);
    artworkPending_ = false;
    artworkResult_.ticket = 0;
    mutexUnlock(&mutex_);
}

bool MediaWorker::requestPage(const SdPath& folder, unsigned first, DirectoryFilter filter, u64 ticket) {
    if (!started_)
        return false;
    latestPage_.set(ticket);
    mutexLock(&mutex_);
    requestedFolder_ = {folder, ticket, first, filter};
    pagePending_ = true;
    pageResult_.ticket = 0;
    mutexUnlock(&mutex_);
    ueventSignal(&wake_);
    return true;
}

bool MediaWorker::takePage(u64 ticket, DirectoryPage& page) {
    if (!started_ || !latestPage_.current(ticket))
        return false;
    mutexLock(&mutex_);
    const bool available = pageResult_.ticket == ticket;
    if (available) {
        page = pageResult_;
        pageResult_.ticket = 0;
    }
    mutexUnlock(&mutex_);
    return available;
}

void MediaWorker::cancelPage() {
    if (!started_)
        return;
    latestPage_.set(0);
    mutexLock(&mutex_);
    pagePending_ = false;
    pageResult_.ticket = 0;
    mutexUnlock(&mutex_);
    ueventSignal(&wake_);
}

namespace {

bool visible(ImageTarget target) {
    for (unsigned y = 0; y < target.edge; ++y)
        for (unsigned x = 0; x < target.edge; ++x)
            if (target.pixels[y * target.pitch + x * 4 + 3])
                return true;
    return false;
}

struct ArtReader {
    FsFileSystem& sd;
    const Generation& latest;
    u64 ticket;
    ProgressiveScratch& scratch;
    unsigned peak = 0;
    CoverStatus failure = CoverStatus::Ok;
    bool profile = false;
    u64 decodeTicks = 0, payload = 0;
    CoverDecodeInfo info{};

    bool alive() const { return latest.current(ticket); }

    bool decode(Reader source, Span range, ImageTarget cover, ImageTarget backdrop) {
        const auto begin = profile ? armGetSystemTick() : 0;
        auto status = decodeCover(source, range, cover, backdrop, latest, ticket, peak, scratch, profile ? &info : nullptr);
        if (status == CoverStatus::Ok) {
            if ((!cover.pixels && !backdrop.pixels) || visible(cover) || visible(backdrop)) {
                if (profile) {
                    payload = range.size;
                    decodeTicks = armGetSystemTick() - begin;
                }
                return true;
            }
            status = CoverStatus::Decode;
        }
        if (failure != CoverStatus::Oom && (status != CoverStatus::Parse || failure == CoverStatus::Ok))
            failure = status;
        return false;
    }

    bool image(const char* path, ImageTarget cover, ImageTarget backdrop = {}) {
        MediaFile file(sd, path, latest, ticket);
        if (!file.opened())
            return false; // Optional sidecar; preserve the embedded picture's failure.
        const auto source = file.reader();
        return decode(source, {0, source.size}, cover, backdrop);
    }

    struct Embedded {
        ArtReader& reader;
        ImageTarget cover, backdrop;
        // Bound stack use even for tags with hundreds of redundant pictures.
        // Keep front and alternative pictures independently in file order.
        std::array<PictureRef, 8> pictures[2]{};
        unsigned counts[2]{};

        PictureVisitor visitor() {
            return {this, [](void* context, PictureRef image, unsigned type) {
                auto& self = *static_cast<Embedded*>(context);
                const unsigned group = type == 3 ? 0 : 1;
                auto& count = self.counts[group];
                if (count < self.pictures[group].size())
                    self.pictures[group][count++] = image;
            }};
        }

        bool decode(Reader file) {
            const auto render = [](void* context, Reader source, Span span) {
                auto& self = *static_cast<Embedded*>(context);
                return self.reader.decode(source, span, self.cover, self.backdrop);
            };
            for (unsigned group = 0; group < 2; ++group)
                for (unsigned i = 0; i < counts[group] && reader.alive(); ++i)
                    if (pictures[group][i].withReader(file, this, render))
                        return true;
            return false;
        }
    };

    enum class TrackArt { Missing, Embedded, TrySidecar };

    [[gnu::noinline]] TrackArt embeddedTrack(Reader source, bool opened, Codec codec, ImageTarget cover,
                                            ImageTarget backdrop, Metadata* tags, bool wantsImage, u32 total, u32 rate) {
        if (!source.size) {
            if (!opened)
                failure = CoverStatus::Open;
            return TrackArt::Missing;
        }
        Embedded embedded{*this, cover, backdrop};
        const auto metadata = readMetadata(source, codec, total, rate,
            wantsImage ? embedded.visitor() : PictureVisitor{});
        if (tags)
            *tags = metadata;
        if (wantsImage && embedded.decode(source))
            return TrackArt::Embedded;
        return wantsImage ? TrackArt::TrySidecar : TrackArt::Missing;
    }

    // Embedded and sidecar reads each need a cache. Keep their frames separate.
    [[gnu::noinline]] bool sidecar(const char* path, ImageTarget cover, ImageTarget backdrop) {
        constexpr std::string_view names[] = {"cover.jpg", "folder.jpg", "cover.png", "folder.png",
            "front.jpg", "front.png", "cover.jpeg", "folder.jpeg", "front.jpeg"};
        const std::string_view fullPath = path;
        const auto folder = fullPath.substr(0, fullPath.find_last_of('/') + 1);
        for (const auto name : names) {
            if (!alive())
                break;
            SdPath full{};
            if (folder.size() + name.size() >= full.size())
                continue;
            std::memcpy(full.data(), folder.data(), folder.size());
            std::memcpy(full.data() + folder.size(), name.data(), name.size());
            if (image(full.data(), cover, backdrop))
                return true;
        }
        return false;
    }

    bool track(const char* path, ImageTarget cover, bool probe = false) {
        TrackArt art;
        {
            MediaFile file(sd, path, latest, ticket);
            art = embeddedTrack(file.reader(), file.opened(), codecFromPath(path), cover, {},
                                nullptr, probe || cover.pixels, 0, 0);
        }
        return art == TrackArt::Embedded || (art == TrackArt::TrySidecar && sidecar(path, cover, {}));
    }

    bool tile(u64 id, ImageTarget cover) {
        PlaylistArtwork inputs{};
        if (!cover.pixels || !readPlaylistArtwork(sd, id, latest, ticket, inputs))
            return false;
        if (inputs.cover[0] && image(inputs.cover.data(), cover))
            return true;
        return autoTile(cover, std::span(inputs.tracks).first(inputs.count),
            [&](const TrackPath& path) {
                return path[0] && track(path.data(), {}, true);
            },
            [&](ImageTarget part, const TrackPath& path) {
                return path[0] && track(path.data(), part);
            }, [&] { return alive(); });
    }
};

void flushImage(ImageTarget target) {
    const unsigned width = target.edge * 4;
    if (target.pitch == width) {
        armDCacheFlush(target.pixels, target.edge * width);
    } else {
        for (unsigned y = 0; y < target.edge; ++y)
            armDCacheFlush(target.pixels + y * target.pitch, width);
    }
}

void logCoverFailure(const ArtworkJob& job, CoverStatus status, const char* outcome) {
    if (job.listId || (job.region == CoverRegion::None && !job.backdrop) || !sdLogEnabled())
        return;
    constexpr const char* reasons[]{"ok", "open", "parse", "oom", "decode", "cancel"};
    logLine("track cover ticket=%llu reason=%s result=%s path=%.170s",
        static_cast<unsigned long long>(job.ticket), reasons[static_cast<unsigned>(status)], outcome, job.track.path.data());
}

} // namespace

struct MediaWorker::ArtworkRead {
    u64 key = 0, sourceSize = 0, waitMs = 0, ticks = 0, payload = 0;
    CoverDecodeInfo info{};
    CoverStatus fallback = CoverStatus::Ok;
    bool hit = false, save = false;
};

MediaResult MediaWorker::readArtwork(FsFileSystem& sd, const ArtworkJob& job, ArtworkRead* outcome) {
    MediaResult result{};
    result.ticket = job.ticket;
    ArtReader reader{sd, latestArtwork_, job.ticket, progressiveScratch_};
    const ImageTarget cover = imageTarget(coverPixels_, job.region);
    // Keep the edges of the square cover in the colour field of the tall panel.
    // A full track decode also prepares the reusable Sony texture for a
    // future session, even while the current theme is Latitude.
    const bool full = !job.listId && cover.edge == CoverSize;
    const ImageTarget backdrop = full || (backdropEnabled_ && job.backdrop) ? ImageTarget{backdropPixels_.data(),
        BackdropSize * 4, BackdropSize} : ImageTarget{};
    bool decoded = false;
    if (job.listId) {
        tileJobs_.fetch_add(1, std::memory_order_relaxed);
        decoded = reader.tile(job.listId, cover);
    } else {
        reader.profile = outcome && sdLogEnabled();
        const auto begin = reader.profile ? armGetSystemTick() : 0;
        const char* path = job.track.path.data();
        const auto codec = codecFromPath(path);
        const auto key = trackCacheKey(path);
        u64 sourceSize = 0;
        bool sourceReadError = false;
        ArtReader::TrackArt art;
        trackJobs_.fetch_add(1, std::memory_order_relaxed);
        {
            MediaFile file(sd, path, latestArtwork_, job.ticket);
            const auto source = file.reader();
            sourceSize = source.size;
            if (sourceSize && readTrackCache(sd, key, sourceSize, codec, latestArtwork_, job.ticket, cover, backdrop, result)) {
                if (result.hasImage)
                    flushImage(cover);
                if (outcome) {
                    outcome->hit = true;
                    if (reader.profile)
                        outcome->ticks = armGetSystemTick() - begin;
                }
                return result;
            }
            art = reader.embeddedTrack(source, file.opened(), codec, cover, backdrop, &result.info,
                cover.pixels || backdrop.pixels, job.track.stats.total_frames, job.track.stats.sample_rate);
            sourceReadError = file.readError();
        }
        decoded = art == ArtReader::TrackArt::Embedded
            || (art == ArtReader::TrackArt::TrySidecar && reader.sidecar(path, cover, backdrop));
        if (outcome) {
            outcome->key = key;
            outcome->sourceSize = sourceSize;
            outcome->save = full && sourceSize && !sourceReadError && (decoded || reader.failure == CoverStatus::Ok);
            outcome->ticks = reader.decodeTicks;
            outcome->payload = reader.payload;
            outcome->info = reader.info;
            if (reader.profile && job.waitSince)
                outcome->waitMs = (begin - job.waitSince) * 1000 / armGetSystemTickFreq();
            if (decoded)
                outcome->fallback = reader.failure;
        }
    }
    if (decoded && reader.alive()) {
        if (backdrop.pixels)
            result.backdrop = blurBackdrop(backdrop.pixels);
        result.hasImage = visible(cover);
        if (result.hasImage)
            flushImage(cover);
        else if (outcome)
            outcome->save = false;
    }
    if (!reader.alive())
        result.coverStatus = CoverStatus::Cancel;
    else if (!decoded)
        result.coverStatus = reader.failure == CoverStatus::Ok ? CoverStatus::Parse : reader.failure;
    peak_.store(std::max(reader.peak, peak_.load(std::memory_order_relaxed)), std::memory_order_relaxed);
    return result;
}

void MediaWorker::processArtwork(FsFileSystem* sd, const ArtworkJob& job) {
    ArtworkRead outcome;
    MediaResult result{};
    result.ticket = job.ticket;
    if (!latestArtwork_.current(job.ticket))
        result.coverStatus = CoverStatus::Cancel;
    else if (sd)
        result = readArtwork(*sd, job, &outcome);
    else
        result.coverStatus = CoverStatus::Open;

    mutexLock(&mutex_);
    if (latestArtwork_.current(job.ticket))
        artworkResult_ = result;
    else
        result.coverStatus = CoverStatus::Cancel;
    mutexUnlock(&mutex_);

    // This worker still owns the pixel storage. The UI can sample it while
    // the cache writer reads it, and the next job can't write until we return.
    const char* path = job.track.path.data();
    const bool saved = sd && outcome.save && result.coverStatus != CoverStatus::Cancel
        && writeTrackCache(*sd, outcome.key, outcome.sourceSize, codecFromPath(path), latestArtwork_, result,
                           imageTarget(coverPixels_, job.region), backdropPixels_.data());
    if (result.coverStatus == CoverStatus::Cancel) {
        logCoverFailure(job, result.coverStatus, "missing");
    } else if (sdLogEnabled()) {
        if (outcome.hit) {
            logLine("track cover cache-hit read_ms=%llu path=%.150s",
                static_cast<unsigned long long>(outcome.ticks * 1000 / armGetSystemTickFreq()), path);
        } else if (outcome.payload) {
            constexpr const char* formats[]{"jpeg", "prog-dc", "png"};
            const auto& info = outcome.info;
            logLine("track cover %s %ux%u payload=%llu read_decode_ms=%llu wait_ms=%llu cache_written=%u path=%.150s",
                formats[static_cast<unsigned>(info.format)], info.width, info.height,
                static_cast<unsigned long long>(outcome.payload),
                static_cast<unsigned long long>(outcome.ticks * 1000 / armGetSystemTickFreq()),
                static_cast<unsigned long long>(outcome.waitMs), unsigned(saved), path);
        } else if (outcome.save) {
            logLine("track cover none cache_written=%u path=%.150s", unsigned(saved), path);
        }
        if (!outcome.hit && result.coverStatus != CoverStatus::Ok)
            logCoverFailure(job, result.coverStatus, "missing");
        if (outcome.fallback != CoverStatus::Ok)
            logCoverFailure(job, outcome.fallback, "fallback");
    }
}

void MediaWorker::run() {
    const bool fs = R_SUCCEEDED(fsInitialize());
    FsFileSystem sd{};
    bool mounted = false;
    {
        DirectoryScanner scanner;
        // Keep the directory page off the stack while decoding artwork.
        const auto readPage = [&] [[gnu::noinline]] (const FolderRequest& folder) {
            DirectoryPage page{};
            page.ticket = folder.ticket;
            page.first = folder.first;
            page.error = !mounted;
            if (mounted)
                scanner.fetch(page, sd, folder.path, folder.filter, latestPage_);
            mutexLock(&mutex_);
            if (latestPage_.current(folder.ticket))
                pageResult_ = page;
            mutexUnlock(&mutex_);
        };
        for (;;) {
            const bool stopping = stop_.load(std::memory_order_acquire);
            if (const unsigned request = appearanceRequest_.exchange(0, std::memory_order_acq_rel)) {
                if (!mounted && fs)
                    mounted = R_SUCCEEDED(fsOpenSdCardFileSystem(&sd));
                if (!mounted || !saveAppearance(sd, Appearance::unpack(request))) {
                    appearanceError_.store(true, std::memory_order_release);
                    logLine("ui.ini save failed");
                }
            }
            if (stopping)
                break;
            FolderRequest folder{};
            ArtworkJob job{};
            mutexLock(&mutex_);
            const bool track = artworkPending_ && !requestedArtwork_.listId;
            const bool list = pagePending_ && !track;
            const bool art = artworkPending_ && !list;
            if (list) {
                folder = requestedFolder_;
                pagePending_ = false;
            } else if (art) {
                job = requestedArtwork_;
                artworkPending_ = false;
            }
            mutexUnlock(&mutex_);
            if (!list && !art) {
                waitSingle(waiterForUEvent(&wake_), UINT64_MAX);
                continue;
            }
            if (!mounted && fs)
                mounted = R_SUCCEEDED(fsOpenSdCardFileSystem(&sd));
            if (list && latestPage_.current(folder.ticket)) {
                readPage(folder);
            } else if (art) {
                processArtwork(mounted ? &sd : nullptr, job);
            }
        }
    }
    if (mounted)
        fsFsClose(&sd);
    if (fs)
        fsExit();
}

} // namespace stage1
