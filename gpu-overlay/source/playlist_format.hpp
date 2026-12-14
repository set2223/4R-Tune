#pragma once

#include <array>
#include <cstring>
#include <string_view>

#include "playback.hpp"
#include "utf8.hpp"

namespace stage1 {

using TrackPath = std::array<char, TrackPathBytes>;
using PlaylistName = std::array<char, 97>;
inline constexpr std::string_view PlaylistHeader = "#EXTM3U";
inline constexpr std::string_view PlaylistLabel = "#PLAYLIST:";
inline constexpr std::string_view CoverLabel = "#COVER:";
inline constexpr unsigned PlaylistRows = 8;
inline constexpr unsigned PlaylistCatalogLimit = 64;
inline constexpr unsigned PlaylistFileLimit = 96 * 1024;
inline constexpr unsigned PlaylistLineLimit = 272;

inline bool validPlaylistText(std::string_view text) {
    for (size_t i = 0; i < text.size();) {
        const auto item = utf8Next(text, i);
        if (item.codepoint < 0x20 || (item.codepoint >= 0x7f && item.codepoint <= 0x9f)
            || (item.codepoint == 0xfffd && item.next == i + 1))
            return false;
        i = item.next;
    }
    return true;
}

inline bool setPlaylistName(PlaylistName& name, std::string_view value) {
    const auto first = value.find_first_not_of(' ');
    value = first == value.npos ? std::string_view{}
        : value.substr(first, value.find_last_not_of(' ') - first + 1);
    if (value.size() >= name.size() || !validPlaylistText(value))
        return false;
    PlaylistName normalized{};
    if (!value.empty())
        std::memcpy(normalized.data(), value.data(), value.size());
    name = normalized;
    return true;
}

inline void erasePlaylistCharacter(PlaylistName& name) {
    size_t end = std::strlen(name.data());
    while (end && (static_cast<unsigned char>(name[--end]) & 0xc0) == 0x80) {}
    name[end] = 0;
}

inline std::string_view stripPlaylistCr(std::string_view line) {
    if (line.ends_with('\r'))
        line.remove_suffix(1);
    return line;
}

inline bool isPlaylistHeader(std::string_view line) {
    if (line.starts_with("\xef\xbb\xbf"))
        line.remove_prefix(3);
    return stripPlaylistCr(line) == PlaylistHeader;
}

inline bool readPlaylistName(PlaylistName& name, std::string_view line) {
    return line.starts_with(PlaylistLabel)
        && setPlaylistName(name, stripPlaylistCr(line).substr(PlaylistLabel.size())) && name[0];
}

inline std::string_view playlistPath(std::string_view path) {
    if (path.starts_with("sdmc:"))
        path.remove_prefix(5);
    if (path.size() < 2 || path.size() >= TrackPathBytes || path.front() != '/'
        || path.back() == '/' || path.find_first_of("\\:*?\"<>|") != path.npos
        || !validPlaylistText(path))
        return {};
    for (size_t start = 1; start < path.size();) {
        const auto slash = path.find('/', start);
        const auto part = path.substr(start, slash - start);
        if (part.empty() || part == "." || part == "..")
            return {};
        if (slash == path.npos)
            break;
        start = slash + 1;
    }
    return path;
}

enum class CoverFile { Unknown, Jpeg, Png };

inline CoverFile coverFile(std::string_view path) {
    const auto dot = path.find_last_of('.');
    if (dot == path.npos || path.size() - dot > 5)
        return CoverFile::Unknown;
    char extension[6]{};
    for (size_t i = dot; i < path.size(); ++i) {
        const char c = path[i];
        extension[i - dot] = c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
    }
    const std::string_view ext(extension);
    if (ext == ".jpg" || ext == ".jpeg")
        return CoverFile::Jpeg;
    return ext == ".png" ? CoverFile::Png : CoverFile::Unknown;
}

inline std::string_view coverPath(std::string_view path) {
    const auto normalized = playlistPath(path);
    return coverFile(normalized) == CoverFile::Unknown ? std::string_view{} : normalized;
}

inline bool readPlaylistCover(TrackPath& path, std::string_view line) {
    if (!line.starts_with("#COVER:sdmc" ":/"))
        return false;
    const auto cover = coverPath(stripPlaylistCr(line).substr(CoverLabel.size()));
    if (cover.empty())
        return false;
    path = {};
    std::memcpy(path.data(), cover.data(), cover.size());
    return true;
}

template<class Write>
void writePlaylistHeader(const PlaylistName& name, const TrackPath& cover, Write write) {
    write(PlaylistHeader);
    write("\n");
    write(PlaylistLabel);
    write(name.data());
    write("\n");
    if (cover[0]) {
        write(CoverLabel);
        write("sdmc:");
        write(cover.data());
        write("\n");
    }
}

template<class Backup, class Publish, class Restore>
bool replacePlaylistFile(bool exists, Backup backup, Publish publish, Restore restore) {
    if (exists && !backup())
        return false;
    if (publish())
        return true;
    if (exists)
        restore();
    return false;
}

template<class Clear, class Enqueue>
bool loadPlaylistTracks(unsigned playable, Clear clear, Enqueue enqueue) {
    return playable && clear() && enqueue();
}

} // namespace stage1
