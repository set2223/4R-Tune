#include "overlay_ui.hpp"
#include "frequent.hpp"
#include "playlist_keyboard.hpp"

#include <cstdio>

namespace stage1 {

bool OverlayUi::requestList(const PlaylistRequest& request) {
    if (client_.requestPlaylist(request)) {
        listBusy_ = true;
        return true;
    }
    notice(tr(TextId::PlaylistOpUnavailable), now_);
    return false;
}

void OverlayUi::openCatalog() {
    if (requestList({PlaylistAction::Grid, gridFocus_, gridFirst_, gridIndex_})) {
        playlistScreen_ = PlaylistScreen::Catalog;
        catalogLoaded_ = list_.action == PlaylistAction::Grid && list_.ok;
    }
}

const PlaylistEntry& OverlayUi::gridSelection() const {
    return list_.lists[gridIndex_ - list_.first];
}

u64 OverlayUi::selectedPlaylist() const {
    return playlistScreen_ == PlaylistScreen::Catalog ? gridSelection().id : list_.id;
}

void OverlayUi::beginCoverPicker(u64 id) {
    coverPickList_ = id;
    fileIndex_ = 0;
    returnFromFiles_ = Tab::Playlist;
    tab_ = Tab::Files;
    requestDirectory(0);
    focusedSince_ = now_;
    dialog_ = Dialog::None;
}

void OverlayUi::endCoverPicker() {
    coverPickList_ = 0;
    fileTicket_ = 0;
    fileLoading_ = false;
    fileIndex_ = 0;
    files_ = {};
    media_.cancelPage();
    switchTab(Tab::Playlist, now_);
}

void OverlayUi::movePlaylist(int vertical, int horizontal) {
    if (playlistScreen_ == PlaylistScreen::Catalog) {
        if (!catalogLoaded_)
            return;
        const unsigned next = gridMove(gridIndex_, list_.total, vertical, horizontal);
        if (next == gridIndex_)
            return;
        if (next >= list_.first && next - list_.first < list_.count) {
            gridIndex_ = next;
            gridFocus_ = gridSelection().id;
        } else {
            requestList({PlaylistAction::Grid, 0, list_.first, next});
        }
        focusedSince_ = now_;
        return;
    }

    if (!vertical)
        return;
    if (playlistScreen_ == PlaylistScreen::Buffer) {
        queueIndex_ = moveInList(queueIndex_, tune_.queueSize, vertical);
        queueFirst_ = firstVisible(queueIndex_, queueFirst_, QueueRows, tune_.queueSize);
        focusedSince_ = now_;
        return;
    }

    const int next = static_cast<int>(listIndex_) + vertical;
    if (next < 0 && list_.first) {
        if (requestList({PlaylistAction::Open, list_.id, list_.first - PlaylistRows}))
            listIndex_ = PlaylistRows - 1;
    } else if (next >= static_cast<int>(list_.count) && list_.more) {
        if (requestList({PlaylistAction::Open, list_.id, list_.first + PlaylistRows}))
            listIndex_ = 0;
    } else {
        listIndex_ = moveInList(listIndex_, list_.count, vertical);
    }
    focusedSince_ = now_;
}

void OverlayUi::selectPlaylist(const Input& input) {
    if (listBusy_)
        return;

    if (playlistScreen_ == PlaylistScreen::Catalog) {
        if (!catalogLoaded_) {
            if (input.select)
                openCatalog();
            return;
        }
        const u64 id = gridSelection().id;
        if (input.remove && id && id != FrequentPlaylistId) {
            dialog_ = Dialog::PlaylistMenu;
            menuIndex_ = 0;
        } else if (input.toggle) {
            if (gridIndex_ == 0)
                requestList({PlaylistAction::Create});
            else if (id)
                playList(id);
        } else if (input.select) {
            if (gridIndex_ == 0) {
                openKeyboard(false);
            } else if (gridIndex_ == 1) {
                playlistScreen_ = PlaylistScreen::Buffer;
            } else {
                if (requestList({PlaylistAction::Open, id}))
                    listIndex_ = 0;
            }
        }
        return;
    }

    if (playlistScreen_ == PlaylistScreen::Buffer) {
        if (input.clear && tune_.queueSize && tune_.ready()) {
            dialog_ = Dialog::Clear;
            confirm_ = false;
        } else if (input.remove) {
            queueAction(TuneAction::Remove);
        } else if (input.select) {
            if (tune_.queueSize)
                queueAction(TuneAction::Select);
            else
                switchTab(Tab::Files, now_);
        }
        return;
    }

    if (list_.id == FrequentPlaylistId) {
        if (input.clear) {
            if (tune_.resetAvailable && !tune_.resettingCounts) {
                dialog_ = Dialog::ResetCounts;
                confirm_ = false;
            } else if (!tune_.resetAvailable) {
                notice(tr(TextId::ResetUnavailable), now_);
            }
        } else if (!tune_.resettingCounts) {
            if (input.toggle && list_.total)
                playList(list_.id);
            else if (input.select && listIndex_ < list_.count)
                playList(list_.id, list_.tracks[listIndex_]);
        }
        return;
    }
    if (input.toggle) {
        playList(list_.id);
    } else if (input.startup) {
        openKeyboard(true);
    } else if (input.clear) {
        dialog_ = Dialog::DeleteList;
        confirm_ = false;
    } else if (input.select && list_.total) {
        dialog_ = Dialog::ClearSaved;
        confirm_ = false;
    } else if (listIndex_ < list_.count) {
        const unsigned index = list_.first + listIndex_;
        const int move = int(input.right) - int(input.left);
        if (input.remove) {
            PlaylistRequest request{PlaylistAction::Remove, list_.id, list_.first, index};
            request.expected = list_.tracks[listIndex_];
            requestList(request);
        } else if (move) {
            const unsigned target = moveInList(index, list_.total, move);
            if (target != index) {
                PlaylistRequest request{PlaylistAction::Move, list_.id, list_.first, index, target};
                request.expected = list_.tracks[listIndex_];
                if (requestList(request))
                    listMoveTo_ = target;
            }
        }
    }
}

void OverlayUi::playList(u64 id, const TrackPath& start) {
    if (!tune_.ready()) {
        notice(tr(TextId::TuneUnavailable), now_);
        return;
    }
    PlaylistRequest request{PlaylistAction::Play, id};
    request.expected = start;
    if (requestList(request))
        replaceStart_ = start;
}

void OverlayUi::openKeyboard(bool rename) {
    rename_ = rename;
    draft_ = rename ? (playlistScreen_ == PlaylistScreen::Catalog ? gridSelection().name : list_.name) : PlaylistName{};
    keyIndex_ = 0;
    russian_ = language_ == UiLanguage::Ru;
    capital_ = false;
    dialog_ = Dialog::Keyboard;
}

void OverlayUi::chooseDestination(const SdPath& path, bool folder) {
    addPath_ = path;
    addingFolder_ = folder;
    if (requestList({PlaylistAction::Catalog})) {
        destinationLoading_ = true;
        listIndex_ = 0;
    }
}

void OverlayUi::updateDialog(const Input& input, bool confirm) {
    if (dialog_ == Dialog::PlaylistMenu) {
        menuIndex_ = moveInList(menuIndex_, 4, int(input.down) - int(input.up));
        if (!input.select)
            return;
        const u64 id = gridSelection().id;
        switch (menuIndex_) {
        case 0: beginCoverPicker(id); break;
        case 1:
            if (requestList({PlaylistAction::ResetCover, id}))
                dialog_ = Dialog::None;
            break;
        case 2: openKeyboard(true); break;
        case 3:
            dialog_ = Dialog::DeleteList;
            confirm_ = false;
            break;
        }
        return;
    }

    if (dialog_ == Dialog::Keyboard) {
        if (input.prevTab)
            russian_ = !russian_;
        if (input.nextTab)
            capital_ = !capital_;
        const auto keys = keyboardKeys(russian_, capital_);
        const int delta = int(input.right) - int(input.left) + int(KeyboardColumns) * (int(input.down) - int(input.up));
        keyIndex_ = moveInList(keyIndex_, keys.size(), delta);
        if (input.remove)
            erasePlaylistCharacter(draft_);
        if (input.toggle)
            appendKey(draft_, U' ');
        if (input.select)
            appendKey(draft_, keys[keyIndex_]);
        if (input.clear || input.startup) {
            PlaylistRequest request{rename_ ? PlaylistAction::Rename : PlaylistAction::Create,
                rename_ ? selectedPlaylist() : 0};
            if (!input.startup)
                request.name = draft_;
            requestList(request);
        }
        return;
    }

    if (dialog_ == Dialog::Destination) {
        const unsigned extra = list_.first ? 0 : 1;
        const int next = static_cast<int>(listIndex_) + int(input.down) - int(input.up);
        if (next < 0 && list_.first) {
            if (requestList({PlaylistAction::Catalog, 0, list_.first - PlaylistRows})) {
                destinationLoading_ = true;
                listIndex_ = PlaylistRows - 1 + (list_.first == PlaylistRows);
            }
        } else if (next >= static_cast<int>(list_.count + extra) && list_.more) {
            if (requestList({PlaylistAction::Catalog, 0, list_.first + PlaylistRows})) {
                destinationLoading_ = true;
                listIndex_ = 0;
            }
        } else {
            listIndex_ = moveInList(listIndex_, list_.count + extra, next - static_cast<int>(listIndex_));
        }
        if (input.select && !listBusy_) {
            const u64 id = extra && listIndex_ == 0 ? 0 : list_.lists[listIndex_ - extra].id;
            PlaylistRequest request{addingFolder_ ? PlaylistAction::AddFolder : PlaylistAction::AddTrack, id};
            request.source = addPath_;
            if (requestList(request))
                dialog_ = Dialog::None;
        }
        return;
    }

    if (input.left || input.right)
        confirm_ = confirm = input.right;
    if (!input.select)
        return;
    if (confirm) {
        switch (dialog_) {
        case Dialog::Clear: post({TuneAction::Clear}); break;
        case Dialog::Stop: post({TuneAction::Quit}); break;
        case Dialog::Shuffle: post({TuneAction::Shuffle, 1}); break;
        case Dialog::DeleteList: requestList({PlaylistAction::Delete, selectedPlaylist()}); break;
        case Dialog::ClearSaved: requestList({PlaylistAction::Empty, list_.id}); break;
        case Dialog::ResetCounts: post({TuneAction::ResetPlaycounts}); break;
        case Dialog::Replace: {
            PlaylistRequest request{PlaylistAction::Play, selectedPlaylist()};
            request.replaceQueue = true;
            request.expected = replaceStart_;
            requestList(request);
            break;
        }
        default: break;
        }
    }
    dialog_ = Dialog::None;
}

void OverlayUi::refreshPlaylists() {
    if (!listBusy_)
        return;
    PlaylistResult result{};
    if (!client_.takePlaylist(result))
        return;
    listBusy_ = false;
    ++listRevision_;
    const auto action = result.action;
    if (readingReset_ && result.id == FrequentPlaylistId) {
        readingReset_ = false;
        ++gridRevision_;
        notice(result.ok ? tr(TextId::CountsReset) : tr(TextId::ResetSavedNoRead), now_);
        if (action == PlaylistAction::VerifyReset || !result.ok)
            return;
    }
    if (action == PlaylistAction::Grid) {
        if (!result.ok) {
            if (!catalogLoaded_)
                list_ = {};
            notice(tr(TextId::CatalogUnavailable), now_);
            return;
        }
        list_ = result;
        catalogLoaded_ = true;
        gridIndex_ = result.focus;
        gridFirst_ = result.first;
        gridFocus_ = gridSelection().id;
        ++gridRevision_;
        return;
    }
    if (action == PlaylistAction::Catalog) {
        if (tab_ == Tab::Files && !destinationLoading_)
            return;
        if (!result.ok) {
            destinationLoading_ = false;
            dialog_ = Dialog::None;
            notice(tr(TextId::CatalogUnavailable), now_);
            return;
        }
        list_ = result;
        if (destinationLoading_) {
            destinationLoading_ = false;
            if (!list_.total) {
                PlaylistRequest request{addingFolder_ ? PlaylistAction::AddFolder : PlaylistAction::AddTrack};
                request.source = addPath_;
                requestList(request);
                dialog_ = Dialog::None;
            } else {
                listIndex_ = moveInList(listIndex_, list_.count + !list_.first, 0);
                dialog_ = Dialog::Destination;
            }
        }
        return;
    }

    if (action == PlaylistAction::Play && result.needsReplace) {
        dialog_ = Dialog::Replace;
        confirm_ = false;
        return;
    }

    if (action == PlaylistAction::Play || action == PlaylistAction::AddTrack || action == PlaylistAction::AddFolder) {
        if (result.empty) {
            notice(tr(TextId::NoPlayableTracks), now_);
        } else if (result.ok || result.partial || result.skipped) {
            const unsigned added = result.ok || result.partial ? result.changed : 0;
            std::snprintf(listMessage_, sizeof(listMessage_),
                tr(result.partial ? TextId::TracksPartial : TextId::TracksAdded), added, result.skipped);
            notice(listMessage_, now_);
        } else {
            notice(tr(TextId::CheckPlaylist), now_);
        }
        return;
    }

    if (!result.ok) {
        const bool naming = action == PlaylistAction::Create || action == PlaylistAction::Rename;
        notice(action == PlaylistAction::SetCover ? tr(TextId::CoverSaveFailed)
            : naming ? tr(TextId::PlaylistNameFailed)
                      : tr(TextId::PlaylistChanged), now_);
        return;
    }

    if (action == PlaylistAction::SetCover) {
        endCoverPicker();
    } else if (action == PlaylistAction::ResetCover) {
        openCatalog();
    } else if (action == PlaylistAction::Open) {
        playlistScreen_ = PlaylistScreen::Saved;
        catalogLoaded_ = false;
        list_ = result;
        if (!list_.count && list_.first) {
            requestList({PlaylistAction::Open, list_.id, list_.first - PlaylistRows});
            listIndex_ = PlaylistRows - 1;
        } else {
            listIndex_ = moveInList(listIndex_, list_.count, 0);
        }
    } else if (action == PlaylistAction::Create || action == PlaylistAction::Rename) {
        dialog_ = Dialog::None;
        if (action == PlaylistAction::Create)
            gridFocus_ = result.id;
        if (action == PlaylistAction::Rename && playlistScreen_ == PlaylistScreen::Catalog) {
            openCatalog();
        } else {
            requestList({PlaylistAction::Open, result.id, action == PlaylistAction::Rename ? list_.first : 0});
        }
        if (action == PlaylistAction::Create)
            listIndex_ = 0;
    } else if (action == PlaylistAction::Delete) {
        notice(tr(TextId::PlaylistDeleted), now_);
        openCatalog();
    } else {
        unsigned first = list_.first;
        if (action == PlaylistAction::Empty)
            first = listIndex_ = 0;
        if (action == PlaylistAction::Move) {
            first = listMoveTo_ / PlaylistRows * PlaylistRows;
            listIndex_ = listMoveTo_ - first;
        }
        requestList({PlaylistAction::Open, result.id, first});
    }
}

} // namespace stage1
