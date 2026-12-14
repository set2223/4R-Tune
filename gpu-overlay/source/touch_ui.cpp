#include "overlay_ui.hpp"

#include "frequent.hpp"
#include "ui_metrics.hpp"

namespace stage1 {
namespace {

bool volumeHit(HitKind kind) {
    return kind == HitKind::DrawerVolume || kind == HitKind::SettingVolume;
}

bool scrollHit(HitKind kind) {
    switch (kind) {
    case HitKind::Grid: case HitKind::Buffer: case HitKind::Saved: case HitKind::File:
    case HitKind::Destination: case HitKind::Scroll:
        return true;
    default:
        return false;
    }
}

} // namespace

u64 OverlayUi::touchScene() const {
    u64 id = unsigned(tab_) | (unsigned(dialog_) << 3) | (unsigned(playlistScreen_) << 8)
        | (unsigned(drawer_.open()) << 10) | (unsigned(listBusy_) << 11)
        | (unsigned(fileLoading_) << 12) | (unsigned(fine_) << 13)
        | (unsigned(russian_) << 14) | (unsigned(capital_) << 15);
    const auto add = [&](u64 value) { id = (id ^ value) * 1099511628211ull; };
    add(tune_.session);
    if (tab_ == Tab::Player) {
        add(tune_.track.generation);
        add(drawer_.open() ? queue_.version : 0);
    } else if (tab_ == Tab::Playlist || dialog_ == Dialog::Destination) {
        add(listRevision_);
        add(playlistScreen_ == PlaylistScreen::Buffer ? queueFirst_ : 0);
        if (playlistScreen_ == PlaylistScreen::Buffer && queue_.first == queueFirst_) {
            // Avoid reading a stale slot after an external reorder at the same offset.
            QueueOrder order;
            for (unsigned i = 0; i < queue_.count; ++i)
                order.add(queue_.paths[i].data(), {});
            add(order.signature);
        }
    } else if (tab_ == Tab::Files) {
        add(fileTicket_);
    } else if (tab_ == Tab::Settings) {
        add(unsigned(settingsPage_));
        add(tune_.gameVolumeAvailable);
    }
    return id;
}

bool OverlayUi::dispatchTouch(const TouchSample& sample) {
    const u64 scene = touchScene();
    if (gesture_.active() && scene != touchedScene_) {
        gesture_.block();
        pressed_ = {};
        sliderPreview_ = -1;
    }
    const auto event = gesture_.update(sample);
    if (event == TouchEvent::None)
        return true;
    if (event == TouchEvent::Cancel) {
        pressed_ = {};
        sliderPreview_ = -1;
        return true;
    }
    const int x = gesture_.x(), y = gesture_.y();
    if (event == TouchEvent::Down) {
        pressed_ = scene == drawnScene_ ? hits_.at(x, y) : Hit{};
        touchedScene_ = scene;
        scrollRows_ = 0;
        if (pressed_.kind == HitKind::Scrub)
            playerRow_ = PlayerRow::Progress;
        else if (pressed_.kind == HitKind::DrawerVolume)
            drawerFocus_ = 0;
        else if (pressed_.kind == HitKind::SettingVolume)
            setting_ = static_cast<Setting>(pressed_.index);
    }
    const Hit target = pressed_;
    const bool released = event == TouchEvent::Release;
    if (released)
        pressed_ = {};
    if (target.kind == HitKind::Scrub || volumeHit(target.kind)) {
        if (target.kind == HitKind::Scrub)
            sliderPreview_ = sliderValue(x, ProgressX, ProgressWidth, 65535);
        else if (target.kind == HitKind::DrawerVolume)
            sliderPreview_ = sliderValue(x, DrawerVolumeX, DrawerVolumeWidth, 100);
        else
            sliderPreview_ = sliderValue(x, SettingsVolumeX, SettingsVolumeWidth, 100);
        if (released) {
            const int value = sliderPreview_;
            sliderPreview_ = -1;
            if (target.kind == HitKind::Scrub && canSeek())
                post({TuneAction::SeekTo, value, {}, tune_.track.generation});
            else if (volumeHit(target.kind) && tune_.ready()) {
                constexpr TuneAction actions[] = {TuneAction::SetMusicVolume, TuneAction::SetGameVolume,
                    TuneAction::SetDefaultVolume};
                post({actions[target.index], value});
            }
        }
        return true;
    }
    if (gesture_.vertical()) {
        const int dy = gesture_.dy();
        if (drawer_.open() && dy >= 28 &&
            (target.kind == HitKind::CloseDrawer || target.kind == HitKind::DrawerDsee ||
                target.kind == HitKind::Neighbor || target.kind == HitKind::Scroll)) {
            setDrawer(false);
            gesture_.block();
            pressed_ = {};
        } else if (target.kind == HitKind::OpenDrawer && dy <= -28) {
            setDrawer(true);
            gesture_.block();
            pressed_ = {};
        } else if (scrollHit(target.kind)) {
            const int rows = dy < 0 ? (13 - dy) / 27 : -(13 + dy) / 27;
            if (rows != scrollRows_) {
                scrollTouch(rows - scrollRows_);
                scrollRows_ = rows;
                // Moving a viewport is the sole permitted mutation during this drag.
                touchedScene_ = touchScene();
            }
        }
        return true;
    }
    if (released && !gesture_.moved() && target.kind != HitKind::None && scene == drawnScene_
        && target == hits_.at(x, y))
        return activateHit(target);
    return true;
}

void OverlayUi::scrollTouch(int rows) {
    const Input step{.up = rows < 0, .down = rows > 0};
    if (dialog_ == Dialog::Destination) {
        for (int i = 0; i < std::abs(rows) && !listBusy_; ++i)
            dispatch(step);
    } else if (dialog_ == Dialog::None && !listBusy_) {
        if (tab_ == Tab::Files || tab_ == Tab::Playlist) {
            for (int i = 0; i < std::abs(rows) && !fileLoading_ && !listBusy_; ++i)
                dispatch(step);
        }
    }
}

bool OverlayUi::activateHit(const Hit& hit) {
    const unsigned index = hit.index;
    if (hit.kind == HitKind::Pad) {
        Input input;
        switch (static_cast<PadHit>(index)) {
        case PadHit::Back: input.back = true; break;
        case PadHit::Select: input.select = true; break;
        case PadHit::Toggle: input.toggle = true; break;
        case PadHit::Remove: input.remove = true; break;
        case PadHit::Clear: input.clear = true; break;
        case PadHit::Startup: input.startup = true; break;
        case PadHit::LeftTab: input.prevTab = true; break;
        case PadHit::RightTab: case PadHit::Tabs: input.nextTab = true; break;
        default: return true;
        }
        return dispatch(input);
    }
    if (listBusy_)
        return true;
    switch (hit.kind) {
    case HitKind::Tab:
        if (dialog_ == Dialog::None && !coverPickList_)
            switchTab(static_cast<Tab>(index), now_);
        return true;
    case HitKind::OpenDrawer:
        if (index == 0)
            setDrawer(true);
        return true;
    case HitKind::CloseDrawer: setDrawer(false); return true;
    case HitKind::Transport:
        playerRow_ = PlayerRow::Transport;
        transport_ = index;
        break;
    case HitKind::DrawerDsee: drawerFocus_ = 1; break;
    case HitKind::Neighbor: drawerFocus_ = index + DrawerControls; break;
    case HitKind::Grid:
        gridIndex_ = list_.first + index;
        gridFocus_ = gridSelection().id;
        break;
    case HitKind::Buffer: queueIndex_ = queueFirst_ + index; break;
    case HitKind::Saved:
        listIndex_ = index;
        if (list_.id != FrequentPlaylistId) {
            playList(list_.id, list_.tracks[listIndex_]);
            return true;
        }
        break;
    case HitKind::File: fileIndex_ = index; break;
    case HitKind::SettingsBack:
        if (settingsPage_ != SettingsPage::Root)
            backToSettingsCategories();
        return true;
    case HitKind::Scroll: return true;
    case HitKind::Setting: setting_ = static_cast<Setting>(index); break;
    case HitKind::Mode:
        setting_ = Setting::Mode;
        return dispatch(Input{.left = index == 0, .right = index == 1});
    case HitKind::Key: keyIndex_ = index; break;
    case HitKind::Menu: menuIndex_ = index; break;
    case HitKind::Confirm: confirm_ = index != 0; break;
    case HitKind::Destination: listIndex_ = index; break;
    default: return true;
    }
    focusedSince_ = now_;
    return dispatch(Input{.select = true});
}

} // namespace stage1
