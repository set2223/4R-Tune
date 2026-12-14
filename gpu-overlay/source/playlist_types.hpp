#pragma once

#include <switch.h>

#include "playlist_format.hpp"

namespace stage1 {

using SdPath = std::array<char, FS_MAX_PATH>;

enum class PlaylistAction {
    Catalog, Open, Create, Rename, Delete, Remove, Move, Play, AddTrack, AddFolder,
    Grid, SetCover, ResetCover, Empty, VerifyReset
};

struct PlaylistRequest {
    PlaylistAction action = PlaylistAction::Catalog;
    u64 id = 0;
    unsigned first = 0, index = 0, target = 0;
    bool replaceQueue = false;
    PlaylistName name{};
    SdPath source{};
    TrackPath expected{};
};

struct PlaylistEntry {
    u64 id = 0;
    PlaylistName name{};
};

struct PlaylistResult {
    PlaylistAction action = PlaylistAction::Catalog;
    u64 id = 0;
    PlaylistName name{};
    std::array<PlaylistEntry, PlaylistRows> lists{};
    std::array<TrackPath, PlaylistRows> tracks{};
    std::array<u64, PlaylistRows> listens{};
    unsigned first = 0, count = 0, total = 0;
    unsigned focus = 0;
    unsigned changed = 0, skipped = 0, queueSize = 0;
    bool ok = false, more = false, needsReplace = false, partial = false, empty = false;
};

struct PlaylistArtwork {
    TrackPath cover{};
    std::array<TrackPath, 8> tracks{};
    unsigned count = 0;
};

bool readPlaylistArtwork(FsFileSystem& sd, u64 id, const Generation& latest, u64 ticket, PlaylistArtwork& out);

} // namespace stage1
