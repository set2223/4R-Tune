#include "overlay_ui.hpp"
#include "frequent.hpp"
#include "mode_transaction.hpp"
#include "renderer.hpp"
#include "ui_metrics.hpp"

#include <cstdio>
#include <cstring>

namespace stage1 {
namespace {

bool root(const SdPath& folder) { return folder[1] == 0; }

bool join(const SdPath& base, const SdPath& name, SdPath& path, bool directory) {
    const size_t parent = std::strlen(base.data()), child = std::strlen(name.data());
    const bool slash = parent > 1;
    if (parent + child + slash >= path.size())
        return false;
    path = {};
    std::memcpy(path.data(), base.data(), parent);
    if (slash)
        path[parent] = '/';
    std::memcpy(path.data() + parent + slash, name.data(), child);
    return directory || parent + child + slash < TrackPathBytes;
}

TrackPath tunePath(const SdPath& path) {
    TrackPath result{};
    const size_t size = std::strlen(path.data());
    if (size < result.size())
        std::memcpy(result.data(), path.data(), size);
    return result;
}

} // namespace

OverlayUi::OverlayUi(Renderer& renderer, TuneClient& client, MediaWorker& media, bool fixedFrame, UiLanguage language)
    : renderer_(renderer), client_(client), media_(media), fixedFrame_(fixedFrame), language_(language) {
    folder_[0] = '/';
}

void OverlayUi::setAppearance(Appearance value, AppearanceSystem system) {
    if (value.sony != appearance_.sony) {
        if (pendingBackdrop_ || (value.sony && artTicket_ && !pendingTile_))
            cancelArtwork();
        pendingBackdrop_ = false;
        backdropUploadPending_ = false;
        backdropFade_ = {};
        if (value.sony)
            trackSampled_ = false;
    }
    appearance_ = value;
    appearanceSystem_ = system;
}

bool OverlayUi::update(const Input& input, u64 now, const TouchSample& touch) {
    now_ = now;
    if (media_.takeAppearanceError())
        notice(tr(TextId::AppearanceSaveFailed), now);
    const char* ipcNotice = nullptr;
    client_.view(tune_, queue_, ipcNotice);
    if (ipcNotice)
        notice(ipcNotice, now);
    if (tune_.session != pendingTransportSession_ || tune_.transportDone >= pendingTransportPress_)
        pendingTransportPress_ = 0;

    refreshDirectory();
    refreshPlaylists();
    if (tune_.countsRevision != countsRevision_ && !listBusy_ && dialog_ == Dialog::None) {
        countsRevision_ = tune_.countsRevision;
        const bool viewing = tab_ == Tab::Playlist && playlistScreen_ == PlaylistScreen::Saved
            && list_.id == FrequentPlaylistId;
        if (viewing)
            listIndex_ = 0;
        readingReset_ = requestList({viewing ? PlaylistAction::Open : PlaylistAction::VerifyReset, FrequentPlaylistId});
    }
    queueIndex_ = moveInList(queueIndex_, tune_.queueSize, 0);
    queueFirst_ = firstVisible(queueIndex_, queueFirst_, QueueRows, tune_.queueSize);
    if (dialog_ == Dialog::Clear && !tune_.queueSize)
        dialog_ = Dialog::None;
    if (dialog_ == Dialog::Stop && !tune_.ready())
        dialog_ = Dialog::None;

    const bool pad = input.up || input.down || input.left || input.right || input.back || input.select ||
        input.toggle || input.prevTab || input.nextTab || input.remove || input.clear || input.startup;
    if (pad) {
        gesture_.block();
        if (touch.valid && !touch.count)
            gesture_.update(touch);
        pressed_ = {};
        sliderPreview_ = -1;
        if (!dispatch(input))
            return false;
    } else if (!dispatchTouch(touch)) {
        return false;
    }
    refreshMedia();
    const bool miniQueue = tab_ == Tab::Player && drawer_.open();
    client_.requestQueue(miniQueue || (tab_ == Tab::Playlist && playlistScreen_ == PlaylistScreen::Buffer),
        miniQueue ? 0 : queueFirst_, miniQueue);
    return true;
}

bool OverlayUi::dispatch(const Input& input) {
    if (input.back) {
        if (!handleBack(now_))
            return false;
    } else if (listBusy_) {
        // A completed operation publishes a fresh view before more input.
    } else if (dialog_ != Dialog::None) {
        updateDialog(input, confirm_);
    } else if (!coverPickList_ && input.prevTab != input.nextTab) {
        switchTab(static_cast<Tab>(wrapTab(static_cast<unsigned>(tab_), input.prevTab ? -1 : 1)), now_);
    } else if (drawer_.visible(now_, drawerDuration())) {
        drawerInput(input);
    } else {
        const int vertical = int(input.down) - int(input.up);
        const int horizontal = int(input.right) - int(input.left);
        move(vertical, horizontal, input, now_);
        select(input, now_);
    }
    return true;
}

bool OverlayUi::holdTrackPlaceholder() const {
    return tune_.track.active() && !trackSampled_ && media_.available()
        && now_ - trackChangedAt_ < armGetSystemTickFreq() * 60 / 1000;
}

void OverlayUi::refreshMedia() {
    if (!media_.available())
        return;
    const auto& track = tune_.track;
    const u64 fadeDuration = armGetSystemTickFreq() * BackdropFadeMs / 1000;
    const auto owner = tab_ == Tab::Player ? CoverOwner::Player
        : tab_ == Tab::Playlist && playlistScreen_ == PlaylistScreen::Catalog && catalogLoaded_ && !listBusy_
            ? CoverOwner::Collection : CoverOwner::None;
    if (atlas_.select(owner, owner == CoverOwner::Collection ? gridRevision_ : 0)) {
        cancelArtwork();
        coverFade_ = {};
        coverNoteShown_ = false;
        coverRetryAt_ = 0;
        coverRetried_ = false;
    }

    if (track.path != mediaPath_) {
        const bool transportBurst = pendingTransportBurst_ && tune_.session == pendingTransportSession_
            && (pendingTransportPress_ || artworkBurst(now_, tune_.transportDone, armGetSystemTickFreq()));
        artworkDelaySince_ = mediaPath_[0] && track.active() && transportBurst ? now_ : 0;
        pendingTransportBurst_ = false;
        mediaPath_ = track.path;
        trackChangedAt_ = now_;
        artwork_ = {};
        coverFade_ = {};
        coverNoteShown_ = false;
        backdropUploadPending_ = false;
        trackSampled_ = false;
        coverRetryAt_ = 0;
        coverRetried_ = false;
        focusedSince_ = now_;
        backdropFade_.aim(0, now_, fadeDuration);
        cancelArtwork();
        if (owner == CoverOwner::Player)
            atlas_.clear(CoverRegion::Full);
        if (owner == CoverOwner::Collection && list_.first == 0)
            atlas_.clear(CoverRegion::TopRight);
    }

    if (artTicket_) {
        MediaResult ready{};
        if (!media_.takeArtwork(artTicket_, ready))
            return;

        artTicket_ = 0;
        if (!pendingTile_ && !coverRetried_ &&
            (ready.coverStatus == CoverStatus::Oom || ready.coverStatus == CoverStatus::Open)) {
            coverRetried_ = true;
            coverRetryAt_ = now_ + armGetSystemTickFreq() / 4;
            return;
        }
        atlas_.finish(artRegion_, ready.hasImage);
        if (ready.hasImage)
            renderer_.coverWritten();
        if (!pendingTile_) {
            artwork_ = ready;
            trackSampled_ = true;
            backdropUploadPending_ = pendingBackdrop_ && ready.backdrop.visible;
        }
    }

    // Tags and cover can be drawn while Sony's previous background fades.
    // Keep ownership of the worker pixels until the single background slot is idle.
    if (backdropUploadPending_) {
        if (backdropFade_.at(now_, fadeDuration) > 0 || !renderer_.prepareBackdrop())
            return;
        renderer_.writeBackdrop(media_.backdropPixels());
        backdropBrightness_ = artwork_.backdrop.brightness;
        backdropFade_.aim(1, now_, fadeDuration);
        backdropUploadPending_ = false;
    }

    CoverRegion trackRegion = CoverRegion::None;
    if (renderer_.coverPixels() && track.active()) {
        if (owner == CoverOwner::Player && !atlas_.finished(CoverRegion::Full))
            trackRegion = CoverRegion::Full;
        if (owner == CoverOwner::Collection && !list_.first && tune_.queueSize
            && !atlas_.finished(CoverRegion::TopRight))
            trackRegion = CoverRegion::TopRight;
    }
    if (track.active() && (!trackSampled_ || trackRegion != CoverRegion::None)) {
        if (pendingTransportPress_ || now_ < coverRetryAt_ ||
            (artworkDelaySince_ && !artworkStable(now_, artworkDelaySince_, armGetSystemTickFreq())))
            return;
        loadArtwork(trackRegion, 0, appearance_.sony && !trackSampled_ && renderer_.backdropReady());
    } else if (owner == CoverOwner::Collection && renderer_.coverPixels()) {
        for (unsigned i = 0; i < list_.count; ++i) {
            const auto region = static_cast<CoverRegion>(i);
            if (list_.lists[i].id && !atlas_.finished(region)) {
                loadArtwork(region, list_.lists[i].id, false);
                break;
            }
        }
    }
}

void OverlayUi::cancelArtwork() {
    if (artTicket_) {
        media_.cancelArtwork();
        artTicket_ = 0;
    }
    pendingBackdrop_ = pendingTile_ = false;
}

void OverlayUi::loadArtwork(CoverRegion region, u64 listId, bool backdrop) {
    if (region != CoverRegion::None && !renderer_.prepareCover(region))
        return;
    artTicket_ = ++nextTicket_;
    artRegion_ = region;
    pendingTile_ = listId != 0;
    pendingBackdrop_ = backdrop;
    const auto waitSince = !listId && artworkDelaySince_ ? artworkDelaySince_ : now_;
    media_.requestArtwork({listId ? Track{} : tune_.track, artTicket_, listId, region, backdrop, waitSince});
    if (!listId)
        artworkDelaySince_ = 0;
}

void OverlayUi::switchTab(Tab to, u64 now) {
    if (to == tab_)
        return;
    if (to != Tab::Player)
        reopenDrawer_ = tab_ == Tab::Player && to == Tab::Settings && drawer_.open();
    drawer_ = {};
    if (to == Tab::Player && reopenDrawer_) {
        drawer_.set(true, now, 0);
        reopenDrawer_ = false;
    }
    if (to == Tab::Playlist) {
        openCatalog();
    }
    if (to == Tab::Files) {
        returnFromFiles_ = tab_;
        if (!fileTicket_ || files_.error)
            requestDirectory(files_.first);
    }
    tab_ = to;
    fine_ = false;
    focusedSince_ = now;
}

bool OverlayUi::handleBack(u64 now) {
    destinationLoading_ = false;
    if (dialog_ != Dialog::None) {
        dialog_ = Dialog::None;
    } else if (tab_ == Tab::Settings && settingsPage_ != SettingsPage::Root) {
        backToSettingsCategories();
    } else if (drawer_.visible(now, drawerDuration())) {
        setDrawer(false);
    } else if (listBusy_) {
        // Keep the active request's view until the worker responds.
    } else if (tab_ == Tab::Playlist && playlistScreen_ != PlaylistScreen::Catalog) {
        openCatalog();
    } else if (tab_ == Tab::Files && !root(folder_)) {
        upDirectory(now);
    } else if (coverPickList_) {
        endCoverPicker();
    } else if (fine_) {
        fine_ = false;
    } else if (tab_ == Tab::Player) {
        return false;
    } else {
        switchTab(tab_ == Tab::Files ? returnFromFiles_ : Tab::Player, now);
    }
    return true;
}

bool OverlayUi::canSeek() const {
    const auto& track = tune_.track;
    return !pendingTransportPress_ && track.active() && track.stats.sample_rate && track.stats.total_frames
        && artwork_.info.frames <= UINT32_MAX;
}

void OverlayUi::move(int vertical, int horizontal, const Input& input, u64 now) {
    if (!vertical && !horizontal)
        return;
    switch (tab_) {
    case Tab::Player:
        if (vertical > 0 && playerRow_ == PlayerRow::Transport) {
            setDrawer(true);
            break;
        }
        if (vertical) {
            playerRow_ = static_cast<PlayerRow>(moveInList(static_cast<unsigned>(playerRow_), 2, vertical));
            focusedSince_ = now;
        }
        if (horizontal) {
            if (playerRow_ == PlayerRow::Transport) {
                transport_ = moveInList(transport_, 5, horizontal);
                focusedSince_ = now;
            } else if (canSeek()) {
                const int step = input.heldMs >= 1200 ? 20 : input.heldMs >= 700 ? 10 : 5;
                post({TuneAction::Seek, horizontal * step, {}, tune_.track.generation});
            }
        }
        break;
    case Tab::Playlist:
        movePlaylist(vertical, horizontal);
        break;
    case Tab::Files:
        if (vertical && !fileLoading_) {
            const unsigned parent = !root(folder_);
            const int next = static_cast<int>(fileIndex_) + vertical;
            if (next < 0 && files_.first) {
                fileIndex_ = DirectoryRows - 1 + parent;
                requestDirectory(files_.first - std::min(DirectoryRows, files_.first));
            } else if (next == static_cast<int>(files_.count + parent) && files_.more) {
                fileIndex_ = parent;
                requestDirectory(files_.first + files_.count);
            } else {
                fileIndex_ = moveInList(fileIndex_, files_.count + parent, vertical);
            }
            focusedSince_ = now;
        }
        break;
    case Tab::Settings:
        if (vertical) {
            setting_ = moveSetting(settingsPage_, setting_, vertical);
            focusedSince_ = now;
            fine_ = false;
        }
        if (horizontal && setting_ >= Setting::Theme) {
            settingAction(now);
            break;
        }
        if (!horizontal || !tune_.ready())
            break;
        if (setting_ == Setting::Music)
            post({TuneAction::MusicVolume, horizontal * (fine_ ? 1 : 5)});
        else if (setting_ == Setting::Game && tune_.gameVolumeAvailable)
            post({TuneAction::GameVolume, horizontal * (fine_ ? 1 : 5)});
        else if (setting_ == Setting::DefaultGame)
            post({TuneAction::DefaultVolume, horizontal * (fine_ ? 1 : 5)});
        else if (setting_ == Setting::Mode && tune_.dsee.available())
            post({TuneAction::DseeMode, horizontal > 0 ? 1 : 0});
        break;
    }
}

void OverlayUi::select(const Input& input, u64 now) {
    if (drawer_.open())
        return;
    switch (tab_) {
    case Tab::Player:
        if (input.remove) {
            setDrawer(true);
            break;
        }
        if (input.toggle) {
            post({TuneAction::Toggle});
            break;
        }
        if (input.select) {
            if (playerRow_ == PlayerRow::Transport)
                playerAction(transport_);
        }
        break;
    case Tab::Playlist:
        selectPlaylist(input);
        break;
    case Tab::Files:
        if (coverPickList_) {
            if (input.remove)
                endCoverPicker();
            else if (input.select)
                onFileSelect(now);
            break;
        }
        if (input.remove && !fileLoading_ && !files_.error) {
            const unsigned parent = !root(folder_);
            SdPath selected = folder_;
            if (fileIndex_ >= parent && fileIndex_ - parent < files_.count) {
                const auto& row = files_.rows[fileIndex_ - parent];
                if (row.folder && !join(folder_, row.name, selected, true)) {
                    notice(tr(TextId::FolderPathTooLong), now);
                    return;
                }
            }
            chooseDestination(selected, true);
        } else if (input.startup)
            saveStartup();
        else if (input.select)
            onFileSelect(now);
        break;
    case Tab::Settings:
        if (input.select)
            settingAction(now);
        break;
    }
}

u64 OverlayUi::drawerDuration() const {
    return fixedFrame_ ? 0 : armGetSystemTickFreq() * DrawerAnimationMs / 1000;
}

void OverlayUi::setDrawer(bool open) {
    if (open && !drawer_.open())
        drawerFocus_ = 0;
    drawer_.set(open, now_, drawerDuration());
}

void OverlayUi::drawerInput(const Input& input) {
    if (!drawer_.open())
        return;
    if (input.remove || (input.up && drawerFocus_ < DrawerControls)) {
        setDrawer(false);
        return;
    }
    if (!drawer_.interactive(now_, drawerDuration()))
        return;
    const unsigned count = queue_.centered ? queue_.count : 0;
    drawerFocus_ = moveInList(drawerFocus_, count + DrawerControls, 0);
    const int vertical = int(input.down) - int(input.up);
    const int horizontal = int(input.right) - int(input.left);
    if (vertical && (count || drawerFocus_ >= DrawerControls)) {
        const unsigned from = vertical > 0 && drawerFocus_ < DrawerControls ? DrawerControls - 1 : drawerFocus_;
        drawerFocus_ = moveInList(from, count + DrawerControls, vertical);
        if (vertical < 0 && drawerFocus_ == DrawerControls - 1)
            drawerFocus_ = 1;
    }
    if (horizontal && drawerFocus_ < DrawerControls) {
        if (drawerFocus_ == 0 && tune_.ready()) {
            post({TuneAction::MusicVolume, horizontal * 5});
        } else if (drawerFocus_ == 1) {
            if (horizontal < 0)
                drawerFocus_ = 0;
        }
    }
    if (input.toggle)
        drawerFocus_ = drawerFocus_ == 1 ? 0 : 1;
    if (!input.select)
        return;
    if (drawerFocus_ == 0)
        drawerFocus_ = 1;
    else if (drawerFocus_ == 1) {
        if (tune_.dsee.available())
            post({TuneAction::DseeToggle});
    } else {
        selectNeighbor(drawerFocus_ - DrawerControls);
    }
}

void OverlayUi::selectNeighbor(unsigned row) {
    if (queue_.centered && queue_.version == drawnQueueVersion_ &&
        queue_.track == tune_.track.generation && row < queue_.count)
        post({TuneAction::SelectNeighbor, int(row), queue_.paths[row], queue_.version});
    else
        notice(tr(TextId::QueueUpdating), now_);
}

bool OverlayUi::post(TuneCommand command) {
    command.pressedAt = now_;
    command.session = tune_.session;
    if (client_.post(command)) {
        if (relativeStep(command.action) != RelativeStep::None) {
            pendingTransportBurst_ = pendingTransportSession_ == tune_.session
                && artworkBurst(now_, lastTransportPress_, armGetSystemTickFreq());
            lastTransportPress_ = pendingTransportPress_ = now_;
            pendingTransportSession_ = tune_.session;
            if (!pendingTile_)
                cancelArtwork();
        } else if (command.action == TuneAction::Select || command.action == TuneAction::Clear
            || (command.action == TuneAction::Remove && command.path == tune_.track.path)) {
            pendingTransportBurst_ = false;
            if (!pendingTile_)
                cancelArtwork();
        }
        return true;
    }
    notice(tr(TextId::CommandPending), now_);
    return false;
}

void OverlayUi::playerAction(unsigned button) {
    constexpr TuneAction actions[]{TuneAction::Shuffle, TuneAction::Prev, TuneAction::Toggle,
        TuneAction::Next, TuneAction::Repeat};
    if ((button == 1 || button == 3) && !tune_.queueSize) {
        notice(tr(TextId::EmptyQueue), now_);
        return;
    }
    if (button == 0 && tune_.ready() && shuffleNeedsConfirmation(tune_.dsee.available(), tune_.queueSize)) {
        dialog_ = Dialog::Shuffle;
        confirm_ = false;
        return;
    }
    post({actions[button]});
}

void OverlayUi::queueAction(TuneAction action) {
    if (queueIndex_ >= queue_.first && queueIndex_ - queue_.first < queue_.count) {
        const auto& path = queue_.paths[queueIndex_ - queue_.first];
        if (path[0]) {
            post({action, static_cast<int>(queueIndex_), path});
            return;
        }
    }
    notice(tr(TextId::QueueUpdate), now_);
}

void OverlayUi::backToSettingsCategories() {
    setting_ = settingsCategory(settingsPage_);
    settingsPage_ = SettingsPage::Root;
    fine_ = false;
    focusedSince_ = now_;
}

void OverlayUi::settingAction(u64 now) {
    switch (setting_) {
    case Setting::CategoryDsee:
    case Setting::CategoryPlayback:
    case Setting::CategoryAppearance:
    case Setting::CategoryHotkeys:
        settingsPage_ = categoryPage(setting_);
        setting_ = settingsSection(settingsPage_).first;
        fine_ = false;
        focusedSince_ = now;
        break;
    case Setting::Theme:
    case Setting::Gradient:
    case Setting::WindowBorder:
    case Setting::UiGradient: {
        Appearance next = appearance_;
        if (setting_ == Setting::Theme)
            next.sony = !next.sony;
        else if (setting_ == Setting::Gradient)
            next.gradient = !next.gradient;
        else if (setting_ == Setting::WindowBorder)
            next.windowBorder = !next.windowBorder;
        else
            next.uiGradient = !next.uiGradient;
        setAppearance(next, appearanceSystem_);
        if (!media_.requestAppearance(next))
            notice(tr(TextId::AppearanceSaveFailed), now);
        break;
    }
    case Setting::Music:
    case Setting::Game:
    case Setting::DefaultGame:
        if (tune_.ready() && (setting_ != Setting::Game || tune_.gameVolumeAvailable))
            fine_ = !fine_;
        break;
    case Setting::Dsee:
        if (tune_.dsee.available())
            post({TuneAction::DseeToggle});
        break;
    case Setting::Mode:
        if (tune_.dsee.available())
            post({TuneAction::DseeMode, -1});
        break;
    case Setting::Gain:
        if (tune_.gainAvailable)
            post({TuneAction::DseeGain});
        else
            notice(tr(TextId::GainUnavailable), now);
        break;
    case Setting::Background:
        if (tune_.configAvailable)
            post({TuneAction::ToggleBackground});
        break;
    case Setting::Startup:
        if (!tune_.configAvailable)
            break;
        if (tune_.startup[0])
            post({TuneAction::ClearStartup});
        else
            switchTab(Tab::Files, now);
        break;
    case Setting::ResumeAfterSleep:
        if (tune_.ready() && tune_.resumeAvailable)
            post({TuneAction::ToggleResumeAfterSleep});
        break;
    case Setting::HotkeysEnabled: case Setting::HotkeyPlayback: case Setting::HotkeyVolume: case Setting::HotkeyPause:
        if (tune_.ready() && tune_.hotkeysAvailable)
            post({TuneAction::ToggleHotkey, static_cast<int>(HotkeyRows[unsigned(setting_) - unsigned(Setting::HotkeysEnabled)].bit)});
        break;
    case Setting::Stop:
        if (tune_.ready()) {
            dialog_ = Dialog::Stop;
            confirm_ = false;
        }
        break;
    default:
        break;
    }
}

void OverlayUi::notice(const char* message, u64 now) {
    notice_ = message;
    noticeUntil_ = now + armGetSystemTickFreq() * 2;
}

void OverlayUi::refreshDirectory() {
    if (fileLoading_ && media_.takePage(fileTicket_, files_)) {
        fileLoading_ = false;
        fileIndex_ = moveInList(fileIndex_, files_.count + !root(folder_), 0);
    }
}

void OverlayUi::requestDirectory(unsigned first) {
    fileTicket_ = ++nextTicket_;
    fileLoading_ = media_.requestPage(folder_, first,
        coverPickList_ ? DirectoryFilter::Images : DirectoryFilter::Audio, fileTicket_);
    files_.first = first;
    files_.count = 0;
    files_.error = !fileLoading_;
    files_.more = false;
}

void OverlayUi::upDirectory(u64 now) {
    auto* slash = std::strrchr(folder_.data(), '/');
    if (!slash)
        return;
    *(slash == folder_.data() ? slash + 1 : slash) = '\0';
    // Comparisons and IPC always see a canonical zero-padded path.
    std::fill(folder_.begin() + std::strlen(folder_.data()), folder_.end(), 0);
    if (depth_)
        --depth_;
    const auto cursor = depth_ < parents_.size() ? parents_[depth_] : Cursor{};
    fileIndex_ = cursor.index;
    requestDirectory(cursor.first);
    focusedSince_ = now;
}

void OverlayUi::onFileSelect(u64 now) {
    if (!root(folder_) && !fileIndex_) {
        upDirectory(now);
        return;
    }
    if (fileLoading_)
        return;
    if (files_.error) {
        requestDirectory(files_.first);
        return;
    }
    const unsigned index = fileIndex_ - !root(folder_);
    if (index >= files_.count)
        return;
    const auto& row = files_.rows[index];
    SdPath path{};
    if (!join(folder_, row.name, path, row.folder)) {
        notice(coverPickList_ ? tr(TextId::CoverPathTooLong) : tr(TextId::TunePathTooLong), now);
        return;
    }
    if (!row.folder) {
        if (coverPickList_) {
            PlaylistRequest request{PlaylistAction::SetCover, coverPickList_};
            request.source = path;
            requestList(request);
        } else {
            chooseDestination(path, false);
        }
        return;
    }
    if (depth_ < parents_.size())
        parents_[depth_] = {files_.first, fileIndex_};
    ++depth_;
    folder_ = path;
    fileIndex_ = 0;
    requestDirectory(0);
    focusedSince_ = now;
}

void OverlayUi::saveStartup() {
    if (fileLoading_ || files_.error)
        return;
    SdPath path = folder_;
    const bool parent = !root(folder_);
    if (fileIndex_ >= parent && fileIndex_ - parent < files_.count) {
        const auto& row = files_.rows[fileIndex_ - parent];
        if (!join(folder_, row.name, path, row.folder)) {
            notice(tr(TextId::StartupPathTooLong), now_);
            return;
        }
    }
    const auto target = tunePath(path);
    if (target[0])
        post({target == tune_.startup ? TuneAction::ClearStartup : TuneAction::SetStartup, 0, target});
    else
        notice(tr(TextId::StartupPathTooLong), now_);
}

} // namespace stage1
