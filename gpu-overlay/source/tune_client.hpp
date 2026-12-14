#pragma once

#include <array>
#include <atomic>
#include <switch.h>

#include "dsee_state.hpp"
#include "drawer.hpp"
#include "i18n.hpp"
#include "playback.hpp"
#include "playlist_types.hpp"
#include "transport.hpp"
#include "tune.h"

namespace stage1 {

enum class TuneState { Missing, WrongApi, IpcError, Ready, Stopped };
enum class TuneAction {
    Toggle, Prev, Next, Repeat, Shuffle, Seek, SeekTo,
    MusicVolume, GameVolume, DefaultVolume,
    SetMusicVolume, SetGameVolume, SetDefaultVolume,
    Select, SelectNeighbor, Remove, Clear, Quit,
    ToggleBackground, SetStartup, ClearStartup, Playlist, DseeToggle, DseeMode, DseeGain, ResetPlaycounts,
    ToggleResumeAfterSleep, ToggleHotkey
};

constexpr RelativeStep relativeStep(TuneAction action) {
    return action == TuneAction::Next ? RelativeStep::Next
        : action == TuneAction::Prev ? RelativeStep::Prev : RelativeStep::None;
}

struct TuneCommand {
    TuneAction action;
    int value = 0;
    TrackPath path{};
    u64 generation = 0;
    u64 session = 0, pressedAt = 0;
};

struct Track {
    TrackPath path{};
    TuneCurrentStats stats{};
    u64 generation = 0;
    bool active() const { return path[0] != '\0'; }
};

struct TuneView {
    Track track{};
    TuneState state = TuneState::Missing;
    TuneRepeatMode repeat = TuneRepeatMode_Off;
    TuneShuffleMode shuffle = TuneShuffleMode_Off;
    unsigned queueSize = 0;
    float musicVolume = 0, gameVolume = 0, defaultVolume = 0;
    bool playEnabled = false, gameVolumeAvailable = false;
    std::array<char, 0x200> gameName{};
    bool configAvailable = false, background = true;
    TrackPath startup{};
    u32 api = 0;
    u64 session = 0;
    u64 transportDone = 0;
    DseeView dsee{};
    bool gainAvailable = false, gainEnabled = true, resetAvailable = false, resettingCounts = false;
    bool resumeAvailable = false, resumeEnabled = true;
    bool hotkeysAvailable = false;
    u8 hotkeysMask = 0;
    u32 countsRevision = 0;

    bool ready() const { return state == TuneState::Ready; }
};

struct QueuePage {
    std::array<TrackPath, QueueRows> paths{};
    unsigned first = 0, count = 0;
    QueueWindow window{};
    u64 version = 0, signature = 0, track = 0, session = 0;
    unsigned size = 0;
    TuneShuffleMode shuffle = TuneShuffleMode_Off;
    TuneRepeatMode repeat = TuneRepeatMode_Off;
    bool centered = false;
};

class TuneClient {
public:
    struct GameTitle {
        std::array<char, 0x200> name{};
        u64 pid = 0, nextPoll = 0;
    };

    explicit TuneClient(UiLanguage language = UiLanguage::Ru) : language_(language) {}
    ~TuneClient();
    static GameTitle initialGameTitle(u64 now);
    void seedGameTitle(const GameTitle& title);
    bool initialize();
    bool post(const TuneCommand& command);
    void view(TuneView& tune, QueuePage& queue, const char*& notice);
    void requestQueue(bool visible, unsigned first, bool centered);
    bool requestPlaylist(const PlaylistRequest& request);
    bool takePlaylist(PlaylistResult& result);

private:
    const char* tr(TextId id) const { return text(language_, id); }

    static constexpr unsigned CommandCapacity = 12;
    static void threadEntry(void* pointer);
    void run();
    void refresh(u64 now);
    void refreshGameName(u64 now);
    void refreshQueue(bool changed, bool mutation, u64 now);
    bool readWindow(QueuePage& page);
    void refreshConfig();
    void discoverDsee();
    bool readDsee();
    void changeDsee(DseeProfile profile, bool persist);
    void applyDsee(const TuneCommand& command);
    bool readGain();
    void changeGain(bool enabled, bool persist);
    void discoverStage4();
    void readReset();
    void requestCountsReset();
    bool readResumeAfterSleep();
    void toggleResumeAfterSleep();
    bool readHotkeyMask();
    void toggleHotkey(unsigned bit);
    void apply(const TuneCommand& command, u64 now);
    void runTransport(const TuneCommand& first);
    void updateTrack(Track sample, u64 now);
    void close();
    void transportError(Result rc, u64 now);
    bool sameQueueItem(unsigned index, const TrackPath& expected) const;
    void publish();
    bool alignShuffleCursor(unsigned count, bool& restarted);
    void runPlaylist(u64 now);
    bool accessPlaylist(FsFileSystem& sd, const PlaylistRequest& request, PlaylistResult& out, u64 now);
    bool playSavedList(FsFileSystem& sd, const PlaylistRequest& request, PlaylistResult& out);
    template<class Enqueue>
    bool loadQueue(const PlaylistRequest& request, PlaylistResult& out, unsigned ready,
                   const TrackPath& start, Enqueue enqueue);

    Thread thread_{};
    Mutex mutex_{};
    UEvent wake_{};
    bool started_ = false;
    std::atomic<bool> stop_{false};
    std::array<TuneCommand, CommandCapacity> commands_{};
    unsigned read_ = 0, write_ = 0, queued_ = 0, first_ = 0;
    bool visible_ = false, centered_ = false, pageChanged_ = true;
    PlaylistRequest playlistRequest_{};
    PlaylistResult playlistResult_{};
    bool playlistBusy_ = false, playlistReady_ = false;

    TuneView state_{}, published_{};
    QueuePage page_{}, publishedPage_{};
    u64 queueVersion_ = 0, nextQueuePoll_ = 0;
    const char* notice_ = nullptr;
    const char* publishedNotice_ = nullptr;
    bool open_ = false, fs_ = false;
    bool resumeUnsupported_ = false, hotkeysUnsupported_ = false;
    UiLanguage language_;
    u64 nextPoll_ = 0, nextConfigPoll_ = 0, transitionUntil_ = 0, generation_ = 0;
    u64 nextOptionalPoll_ = 0;
    u64 session_ = 0, profilePid_ = 0;
    Track previousTrack_{};
    SeekPreview seek_{};
    bool transportSettling_ = false;
    u64 gainProfilePid_ = 0, resetUntil_ = 0;
    u64 gamePid_ = 0, nextGameNamePoll_ = 0;
    u32 resetTicket_ = 0;
    unsigned transportBursts_ = 0, transportIpc_ = 0, transportReads_ = 0, transportSnapshots_ = 0;
};

} // namespace stage1
