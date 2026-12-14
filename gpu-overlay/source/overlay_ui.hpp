#pragma once

#include <array>
#include <switch.h>

#include "controls.hpp"
#include "collection.hpp"
#include "font.hpp"
#include "cover_fade.hpp"
#include "media_worker.hpp"
#include "settings.hpp"
#include "touch.hpp"

namespace stage1 {

class Renderer;
void logUiMetrics(FontAtlas& font, UiLanguage language = UiLanguage::Ru);

enum class Tab { Player, Playlist, Files, Settings };
enum class PlayerRow { Progress, Transport };
enum class Dialog { None, Clear, Stop, Keyboard, Destination, Replace, DeleteList, Shuffle, PlaylistMenu, ClearSaved, ResetCounts };
enum class PlaylistScreen { Catalog, Buffer, Saved };

class OverlayUi {
public:
    OverlayUi(Renderer& renderer, TuneClient& client, MediaWorker& media, bool fixedFrame,
        UiLanguage language = UiLanguage::Ru);
    bool update(const Input& input, u64 now, const TouchSample& touch = {});
    void setAppearance(Appearance value, AppearanceSystem system);
    Appearance appearance() const { return appearance_; }
    const AppearanceSystem& appearanceSystem() const { return appearanceSystem_; }
    void draw(Canvas& canvas, FontAtlas& font);
    unsigned memoryPhase() const {
        const bool grid = tab_ == Tab::Playlist && playlistScreen_ == PlaylistScreen::Catalog;
        const bool tiles = grid && atlas_.hasImages();
        const bool backdrop = backdropFade_.at(now_, armGetSystemTickFreq() * BackdropFadeMs / 1000) > 0;
        return unsigned(listBusy_) | (unsigned(dialog_ == Dialog::Keyboard) << 1)
            | (unsigned(tiles) << 2) | (unsigned(backdrop) << 3) | (unsigned(drawer_.open()) << 4);
    }

private:
    const char* tr(TextId id) const { return text(language_, id); }

    void switchTab(Tab to, u64 now);
    bool dispatch(const Input& input);
    bool dispatchTouch(const TouchSample& sample);
    bool activateHit(const Hit& hit);
    void scrollTouch(int rows);
    u64 touchScene() const;
    bool handleBack(u64 now);
    void move(int vertical, int horizontal, const Input& input, u64 now);
    void select(const Input& input, u64 now);
    void playerAction(unsigned button);
    void setDrawer(bool open);
    void drawerInput(const Input& input);
    void selectNeighbor(unsigned row);
    u64 drawerDuration() const;
    void queueAction(TuneAction action);
    void settingAction(u64 now);
    void backToSettingsCategories();
    bool post(TuneCommand command);
    void notice(const char* message, u64 now);

    void refreshMedia();
    void cancelArtwork();
    void loadArtwork(CoverRegion region, u64 listId, bool backdrop);
    void refreshDirectory();
    void requestDirectory(unsigned first);
    void upDirectory(u64 now);
    void onFileSelect(u64 now);
    void saveStartup();
    void chooseDestination(const SdPath& path, bool folder);
    void refreshPlaylists();
    bool requestList(const PlaylistRequest& request);
    void openCatalog();
    void movePlaylist(int vertical, int horizontal);
    void selectPlaylist(const Input& input);
    void playList(u64 id, const TrackPath& start = {});
    const PlaylistEntry& gridSelection() const;
    u64 selectedPlaylist() const;
    void beginCoverPicker(u64 id);
    void endCoverPicker();
    void updateDialog(const Input& input, bool confirm);
    void openKeyboard(bool rename);
    void drawPlaylistDialog(Canvas& canvas, FontAtlas& font);

    void drawPlayer(Canvas& canvas, FontAtlas& font);
    void drawDrawer(Canvas& canvas, FontAtlas& font, float fraction);
    void drawPlaylist(Canvas& canvas, FontAtlas& font);
    void drawCollection(Canvas& canvas, FontAtlas& font);
    void drawFiles(Canvas& canvas, FontAtlas& font);
    void drawSettings(Canvas& canvas, FontAtlas& font);
    void drawDialog(Canvas& canvas, FontAtlas& font);
    bool holdTrackPlaceholder() const;
    bool canSeek() const;
    int marquee(FontAtlas& font, std::string_view value, int width, int size, bool focused) const;

    Renderer& renderer_;
    TuneClient& client_;
    MediaWorker& media_;
    TuneView tune_{};
    QueuePage queue_{};
    MediaResult artwork_{};
    ArtworkAtlas atlas_;
    u64 artTicket_ = 0;
    u64 coverRetryAt_ = 0;
    CoverFade coverFade_;
    CoverRegion artRegion_ = CoverRegion::None;
    bool pendingBackdrop_ = false, pendingTile_ = false, trackSampled_ = false;
    bool pendingTransportBurst_ = false;
    bool coverRetried_ = false;
    bool coverNoteShown_ = false, backdropUploadPending_ = false;

    Tab tab_ = Tab::Player, returnFromFiles_ = Tab::Player;
    PlayerRow playerRow_ = PlayerRow::Transport;
    unsigned transport_ = 2, drawerFocus_ = 0;
    Drawer drawer_{};
    unsigned queueIndex_ = 0, queueFirst_ = 0;
    Setting setting_ = Setting::Music;
    SettingsPage settingsPage_ = SettingsPage::Root;
    bool reopenDrawer_ = false;
    Appearance appearance_{};
    AppearanceSystem appearanceSystem_{};
    bool fine_ = false;
    Dialog dialog_ = Dialog::None;
    bool confirm_ = false;

    SdPath folder_{};
    DirectoryPage files_{};
    struct Cursor { unsigned first = 0, index = 0; };
    std::array<Cursor, 32> parents_{};
    unsigned depth_ = 0, fileIndex_ = 0;
    u64 fileTicket_ = 0, nextTicket_ = 0;
    bool fileLoading_ = false;
    PlaylistScreen playlistScreen_ = PlaylistScreen::Catalog;
    PlaylistResult list_{};
    unsigned listIndex_ = 0, listMoveTo_ = 0;
    bool listBusy_ = false, catalogLoaded_ = false;
    u32 countsRevision_ = 0;
    bool readingReset_ = false;
    TrackPath replaceStart_{};
    u64 gridFocus_ = 0, gridRevision_ = 0, coverPickList_ = 0;
    unsigned gridIndex_ = 0, gridFirst_ = 0, menuIndex_ = 0;
    bool destinationLoading_ = false, addingFolder_ = false;
    SdPath addPath_{};
    PlaylistName draft_{};
    unsigned keyIndex_ = 0;
    bool rename_ = false, russian_ = false, capital_ = false;
    HitMap hits_{};
    TouchGesture gesture_{};
    Hit pressed_{};
    u64 drawnScene_ = 0, touchedScene_ = 0, listRevision_ = 0, drawnQueueVersion_ = 0;
    int scrollRows_ = 0, sliderPreview_ = -1;

    TrackPath mediaPath_{};
    u64 artworkDelaySince_ = 0, now_ = 0, focusedSince_ = 0;
    u64 trackChangedAt_ = 0;
    u64 pendingTransportPress_ = 0, pendingTransportSession_ = 0;
    u64 lastTransportPress_ = 0;
    BackdropFade backdropFade_;
    float backdropBrightness_ = 0;
    float glyphShadow_ = 0;
    float phase_ = 0;
    bool fixedFrame_;
    UiLanguage language_;
    u64 noticeUntil_ = 0;
    const char* notice_ = nullptr;
    char listMessage_[160]{};
};

static_assert(sizeof(OverlayUi) <= 19456, "OverlayUi exceeds the HOME memory budget");

} // namespace stage1
