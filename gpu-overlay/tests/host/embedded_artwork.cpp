#include <filesystem>
#include <fstream>
#include <iterator>

#define REAL_COVER_DECODERS
#define main integrationMain
#include "integration.cpp"
#undef main

namespace {

struct DcAllocationProbe {
    bool watch = false;
    unsigned requests = 0;
} dcAllocation;

std::string fixture(const std::filesystem::path& root, const char* name) {
    std::ifstream input(root / name, std::ios::binary);
    assert(input);
    return {std::istreambuf_iterator<char>(input), {}};
}

enum class Swatch { Red, Green, Blue, Yellow, Magenta };

void expect(const unsigned char* pixel, Swatch color) {
    assert(pixel[3] == 255);
    const unsigned mask = color == Swatch::Red ? 1 : color == Swatch::Green ? 2 :
        color == Swatch::Blue ? 4 : color == Swatch::Yellow ? 3 : 5;
    for (unsigned c = 0; c < 3; ++c)
        assert((mask & (1 << c)) ? pixel[c] > 230 : pixel[c] < 24);
}

} // namespace

extern "C" void* __real_malloc(std::size_t size);
extern "C" void __real_free(void* pointer);

extern "C" void* __wrap_malloc(std::size_t size) {
    if (dcAllocation.watch) {
        ++dcAllocation.requests;
        if (size > 1488)
            return nullptr;
    }
    return __real_malloc(size);
}

extern "C" void __wrap_free(void* pointer) {
    __real_free(pointer);
}

int main(int argc, char** argv) {
    using namespace stage1;
    assert(argc == 3);
    const std::filesystem::path root(argv[1]);
    const std::filesystem::path progressive(argv[2]);
    FsFileSystem sd{};
    ProgressiveScratch scratch;
    MediaWorker worker(scratch);
    std::array<unsigned char, CoverSize * CoverSize * 4> pixels{};
    worker.coverPixels_ = pixels.data();
    worker.backdropEnabled_ = true;
    ArtworkJob job{.ticket=1, .region=CoverRegion::Full, .backdrop=true};
    worker.latestArtwork_.set(job.ticket);
    files.clear();
    files["/album/cover.jpg"] = fixture(root, "cover.jpg");
    const auto sidecarTrack = [&](const char* name, Swatch color) {
        std::printf("Player: %s\n", name);
        std::fflush(stdout);
        const auto path = std::string("/album/") + name;
        files[path] = fixture(root, name);
        std::strcpy(job.track.path.data(), path.c_str());
        const auto result = worker.readArtwork(sd, job);
        assert(result.hasImage && result.backdrop.visible);
        expect(pixels.data(), color);
        expect(worker.backdropPixels(), color);
        return result;
    };

    sidecarTrack("v23-jpeg.mp3", Swatch::Red);
    sidecarTrack("v23-png.mp3", Swatch::Green);
    sidecarTrack("v23-long.mp3", Swatch::Green);
    sidecarTrack("v23-empty-mime.mp3", Swatch::Red);
    const auto unsync = sidecarTrack("v23-unsync.mp3", Swatch::Blue);
    assert(std::string_view(unsync.info.title.data()) == "Unsynchronised title");
    sidecarTrack("v22-pic.mp3", Swatch::Green);
    sidecarTrack("v24-syncsafe.mp3", Swatch::Yellow);
    sidecarTrack("v24-frame.mp3", Swatch::Blue);
    sidecarTrack("v24-tag.mp3", Swatch::Blue);
    coverReadBytes = coverMaxRead = 0;
    sidecarTrack("blocks.flac", Swatch::Yellow);
    assert(coverReadBytes < 64 * 1024 && coverMaxRead <= 4096);
    std::printf("FLAC sparse reads: %llu of %zu bytes, largest request %llu bytes\n",
                static_cast<unsigned long long>(coverReadBytes), files.at("/album/blocks.flac").size(),
                static_cast<unsigned long long>(coverMaxRead));
    sidecarTrack("within-limit.flac", Swatch::Blue);
    sidecarTrack("fallback.flac", Swatch::Green);
    sidecarTrack("base64.flac", Swatch::Green);
    sidecarTrack("prefer-front.mp3", Swatch::Yellow);
    sidecarTrack("multiple.mp3", Swatch::Green);
    sidecarTrack("two-fronts.mp3", Swatch::Blue);
    sidecarTrack("plain.mp3", Swatch::Magenta);
    sidecarTrack("damaged.mp3", Swatch::Magenta);
    sidecarTrack("damaged-jpeg.mp3", Swatch::Magenta);
    files["/album/front.png"] = fixture(root, "yellow.png");
    files.erase("/album/cover.jpg");
    sidecarTrack("damaged.mp3", Swatch::Yellow);
    files.erase("/album/front.png");

    constexpr const char* progressiveTracks[] = {"interleaved-red.flac", "separate-green.flac",
                                                  "point-blue.flac", "interleaved-yellow.flac"};
    constexpr unsigned char expected[][3] = {{240, 20, 15}, {20, 220, 40}, {30, 50, 220}, {230, 210, 20}};
    auto progressiveJpeg = fixture(progressive, "interleaved-red.jpg");
    Reader jpegReader{&progressiveJpeg, progressiveJpeg.size(),
        [](void* context, std::uint64_t offset, void* output, std::size_t size) {
            const auto& data = *static_cast<std::string*>(context);
            std::memcpy(output, data.data() + offset, size);
            return true;
        }};
    unsigned headerPeak = 0;
    const auto decode = [&](Reader input, Span range, ImageTarget target, unsigned& peak) {
        return decodeCover(input, range, target, {}, worker.latestArtwork_, job.ticket, peak, worker.progressiveScratch_);
    };
    assert(decode(jpegReader, {0, progressiveJpeg.size()}, {}, headerPeak) == CoverStatus::Ok);
    auto splitJpeg = fixture(progressive, "split.jpg");
    Reader splitReader{&splitJpeg, splitJpeg.size(), jpegReader.readAt};
    std::array<unsigned char, 208 * 208 * 4> splitPixels{};
    unsigned splitPeak = 0;
    assert(decode(splitReader, {0, splitJpeg.size()}, {splitPixels.data(), 208 * 4, 208}, splitPeak) == CoverStatus::Ok);
    const auto* leftEdge = splitPixels.data() + 4 * (104 * 208 + 103);
    const auto* rightEdge = leftEdge + 4;
    assert(leftEdge[0] > 130 && leftEdge[0] < 180 && leftEdge[2] > 60 && leftEdge[2] < 120);
    assert(rightEdge[0] > 50 && rightEdge[0] < 110 && rightEdge[2] > 130 && rightEdge[2] < 180);
    assert(splitPeak <= 64 * 1024);
    auto verticalJpeg = fixture(progressive, "split-y.jpg");
    Reader verticalReader{&verticalJpeg, verticalJpeg.size(), jpegReader.readAt};
    assert(decode(verticalReader, {0, verticalJpeg.size()}, {splitPixels.data(), 208 * 4, 208}, splitPeak) == CoverStatus::Ok);
    const auto* upperEdge = splitPixels.data() + 4 * (103 * 208 + 104);
    const auto* lowerEdge = upperEdge + 208 * 4;
    assert(upperEdge[0] > 130 && upperEdge[0] < 180 && upperEdge[2] > 60 && upperEdge[2] < 120);
    assert(lowerEdge[0] > 50 && lowerEdge[0] < 110 && lowerEdge[2] > 130 && lowerEdge[2] < 180);

    struct MeasuredInput { std::string data; std::size_t bytes = 0; } measured{progressiveJpeg + std::string(1024 * 1024, '\0')};
    Reader measuredReader{&measured, measured.data.size(),
        [](void* context, std::uint64_t offset, void* output, std::size_t size) {
            auto& input = *static_cast<MeasuredInput*>(context);
            input.bytes += size;
            std::memcpy(output, input.data.data() + offset, size);
            return true;
        }};
    const ImageTarget target{splitPixels.data(), 208 * 4, 208};
    dcAllocation = {.watch = true};
    assert(decode(measuredReader, {0, 4096}, target, splitPeak) == CoverStatus::Decode);
    assert(dcAllocation.requests == 0);

    measured.bytes = 0;
    dcAllocation = {.watch = true};
    assert(decode(measuredReader, {0, measured.data.size()}, target, splitPeak) == CoverStatus::Ok);
    assert(dcAllocation.requests == 0);
    dcAllocation.watch = false;
    assert(measured.bytes < 32 * 1024);
    std::printf("Progressive DC scratch: %u bytes, read %zu of %zu bytes\n",
                splitPeak, measured.bytes, measured.data.size());
    std::puts("Progressive DC heap: zero malloc calls under 1488 byte ceiling: PASS");
    for (unsigned i = 0; i < std::size(progressiveTracks); ++i) {
        const std::string path = std::string("/album/") + progressiveTracks[i];
        files[path] = fixture(progressive, progressiveTracks[i]);
        std::strcpy(job.track.path.data(), path.c_str());
        std::printf("Progressive: %s\n", progressiveTracks[i]);
        std::fflush(stdout);
        dcAllocation = {.watch = i != 1};
        const auto result = worker.readArtwork(sd, job);
        dcAllocation.watch = false;
        assert(dcAllocation.requests == 0);
        assert(result.hasImage && result.backdrop.visible);
        assert(result.info.rate == 96000 && result.info.bits == 24);
        if (i == 2) {
            assert(pixels[0] == 39 && pixels[1] == 52 && pixels[2] == 226);
        }
        for (const auto* pixel : {static_cast<const unsigned char*>(pixels.data()), worker.backdropPixels()}) {
            assert(pixel[3] == 255);
            for (unsigned c = 0; c < 3; ++c)
                assert(std::abs(int(pixel[c]) - int(expected[i][c])) < 20);
        }
        assert(worker.decoderPeak() <= 64 * 1024);
    }

    files[PlaylistFile] = "#EXTM3U\n#PLAYLIST:Progressive\n";
    for (const char* track : progressiveTracks)
        files[PlaylistFile] += std::string("sdmc" ":/album/") + track + "\n";
    job.listId = ListId;
    job.region = CoverRegion::BottomLeft;
    job.backdrop = false;
    assert(worker.readArtwork(sd, job).hasImage);
    const auto progressiveTile = imageTarget(pixels.data(), job.region);
    for (unsigned i = 0; i < 4; ++i) {
        const auto* pixel = progressiveTile.pixels + (16 + 64 * (i / 2)) * progressiveTile.pitch + 4 * (16 + 64 * (i % 2));
        for (unsigned c = 0; c < 3; ++c)
            assert(std::abs(int(pixel[c]) - int(expected[i][c])) < 20);
    }
    job.listId = 0;
    job.region = CoverRegion::Full;
    job.backdrop = true;

    files["/album/v23-adam7.mp3"] = fixture(root, "v23-adam7.mp3");
    std::strcpy(job.track.path.data(), "/album/v23-adam7.mp3");
    assert(worker.readArtwork(sd, job).hasImage);
    for (unsigned y = 0; y < CoverSize; ++y)
        for (unsigned x = 0; x < CoverSize; ++x)
            expect(pixels.data() + (y * CoverSize + x) * 4, x < CoverSize / 2 ? Swatch::Yellow : Swatch::Blue);
    std::puts("Player: 320x320 Adam7 PNG");

    files[PlaylistFile] = "#EXTM3U\n#PLAYLIST:Embedded only\n";
    files[tune::counts::MainPath].clear();
    constexpr const char* tracks[] = {"damaged-jpeg.mp3", "v23-jpeg.mp3", "v23-png.mp3",
                                      "v24-frame.mp3", "blocks.flac"};
    for (unsigned i = 0; i < std::size(tracks); ++i) {
        const auto path = std::string("sdmc" ":/album/") + tracks[i];
        files[PlaylistFile] += path + "\n";
        files[tune::counts::MainPath] += std::to_string(10 - i) + "\t1\t" + path + "\n";
    }
    for (const u64 id : {ListId, FrequentPlaylistId}) {
        std::printf("Collage: %s\n", id == ListId ? "saved playlist" : "Frequent");
        job.listId = id;
        job.region = CoverRegion::BottomLeft;
        job.backdrop = false;
        assert(worker.readArtwork(sd, job).hasImage);
        const auto tile = imageTarget(pixels.data(), job.region);
        expect(tile.pixels + 4 * 16 + 16 * tile.pitch, Swatch::Red);
        expect(tile.pixels + 4 * 80 + 16 * tile.pitch, Swatch::Green);
        expect(tile.pixels + 4 * 16 + 80 * tile.pitch, Swatch::Blue);
        expect(tile.pixels + 4 * 80 + 80 * tile.pitch, Swatch::Yellow);
    }
    worker.latestArtwork_.set(job.ticket + 1);
    assert(!worker.readArtwork(sd, job).hasImage);
    std::printf("Real JPEG/PNG, player backdrop, sidecar fallback, playlist and Frequent: PASS (peak scratch %u bytes)\n",
                worker.decoderPeak());
}
