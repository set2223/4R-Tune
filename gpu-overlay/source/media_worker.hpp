#pragma once

#include <array>
#include <atomic>
#include <switch.h>

#include "artwork.hpp"
#include "appearance.hpp"
#include "cover_decode.hpp"
#include "tune_client.hpp"

namespace stage1 {

inline constexpr unsigned DirectoryRows = 10;
enum class DirectoryFilter { Audio, Images };

struct DirectoryRow {
    SdPath name{};
    bool folder = false;
};

struct DirectoryPage {
    std::array<DirectoryRow, DirectoryRows> rows{};
    u64 ticket = 0;
    unsigned first = 0, count = 0;
    bool more = false, error = false;
};

struct MediaResult {
    Metadata info{};
    u64 ticket = 0;
    bool hasImage = false;
    CoverStatus coverStatus = CoverStatus::Ok;
    BackdropTone backdrop{};
};

struct ArtworkJob {
    Track track{};
    u64 ticket = 0, listId = 0;
    CoverRegion region = CoverRegion::None;
    bool backdrop = false;
    u64 waitSince = 0;
};

class MediaWorker {
public:
    explicit MediaWorker(ProgressiveScratch& scratch) : progressiveScratch_(scratch) {}
    ~MediaWorker();
    bool initialize(unsigned char* coverPixels, bool backdrop);
    bool available() const { return started_; }
    bool requestAppearance(Appearance appearance) {
        if (!started_)
            return false;
        appearanceRequest_.store(appearance.pack(), std::memory_order_release);
        ueventSignal(&wake_);
        return true;
    }
    bool takeAppearanceError() { return appearanceError_.exchange(false, std::memory_order_acq_rel); }
    void requestArtwork(const ArtworkJob& job);
    bool takeArtwork(u64 ticket, MediaResult& result);
    void cancelArtwork();
    // Read only after taking a matching result and before submitting more artwork.
    const unsigned char* backdropPixels() const { return backdropPixels_.data(); }
    bool requestPage(const SdPath& folder, unsigned first, DirectoryFilter filter, u64 ticket);
    bool takePage(u64 ticket, DirectoryPage& page);
    void cancelPage();
    unsigned decoderPeak() const { return peak_.load(std::memory_order_relaxed); }
    unsigned trackJobs() const { return trackJobs_.load(std::memory_order_relaxed); }
    unsigned tileJobs() const { return tileJobs_.load(std::memory_order_relaxed); }

private:
    struct FolderRequest {
        SdPath path{};
        u64 ticket = 0;
        unsigned first = 0;
        DirectoryFilter filter = DirectoryFilter::Audio;
    };

    static void threadEntry(void* pointer);
    void run();
    struct ArtworkRead;
    MediaResult readArtwork(FsFileSystem& sd, const ArtworkJob& job, ArtworkRead* outcome = nullptr);
    void processArtwork(FsFileSystem* sd, const ArtworkJob& job);

    Thread thread_{};
    Mutex mutex_{};
    UEvent wake_{};
    bool started_ = false;
    std::atomic<bool> stop_{false};
    std::atomic<unsigned> appearanceRequest_{0};
    std::atomic<bool> appearanceError_{false};
    std::atomic<unsigned> peak_{0};
    std::atomic<unsigned> trackJobs_{0}, tileJobs_{0};
    unsigned char* coverPixels_ = nullptr;
    ProgressiveScratch& progressiveScratch_;
    std::array<unsigned char, BackdropBytes> backdropPixels_{};
    bool backdropEnabled_ = false;
    Generation latestArtwork_, latestPage_;
    ArtworkJob requestedArtwork_{};
    FolderRequest requestedFolder_{};
    bool artworkPending_ = false, pagePending_ = false;
    MediaResult artworkResult_{};
    DirectoryPage pageResult_{};
};

} // namespace stage1
