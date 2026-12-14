#define STAGE4B_UI_FIXTURE_ONLY
#include "ui-integration.cpp"

int main(int argc, char** argv) {
    assert(argc == 3);
    std::ifstream input(argv[1], std::ios::binary);
    fontBytes.assign(std::istreambuf_iterator<char>(input), {});
    assert(!fontBytes.empty());
    const bool playFrequent = std::string_view(argv[2]) == "play";
    assert(playFrequent || std::string_view(argv[2]) == "open");

    files[PlaylistFile] = "#EXTM3U\n#PLAYLIST:Test\nsdmc" ":/one.flac\n";
    files[tune::counts::MainPath] = "4\t1\tsdmc" ":/one.flac\n";
    files["/one.flac"] = "audio";
    queue.clear();
    Scene scene;
    scene.client.fs_ = true; // The host scheduler replaces the worker's run() loop.
    scene.client.refresh(++now);
    scene.client.publish();
    scene.step();
    assert(scene.ui.tune_.ready());

    const auto drain = [&](PlaylistAction action, u64 id) {
        const auto command = scene.pop();
        assert(command.action == TuneAction::Playlist);
        assert(scene.client.playlistRequest_.action == action && scene.client.playlistRequest_.id == id);
        scene.client.apply(command, ++now);
        assert(scene.client.playlistReady_);
        const bool ok = scene.client.playlistResult_.ok;
        std::printf("op=%u ok=%u\n", unsigned(action), unsigned(ok));
        std::fflush(stdout);
        scene.step();
        return ok;
    };
    const auto checkFocus = [&] {
        assert(scene.ui.catalogLoaded_ && scene.ui.gridIndex_ == 2);
        assert(scene.ui.list_.total == 4 && scene.ui.gridSelection().id == FrequentPlaylistId);
    };

    scene.step({true}, {.nextTab = true});
    assert(drain(PlaylistAction::Grid, 0));
    scene.step({true}, {.down = true});
    checkFocus();
    scene.step({true}, {.select = true});
    assert(drain(PlaylistAction::Open, FrequentPlaylistId));
    assert(scene.ui.list_.total == 1 && scene.ui.list_.listens[0] == 4);
    if (playFrequent) {
        scene.step({true}, {.toggle = true});
        assert(drain(PlaylistAction::Play, FrequentPlaylistId));
        assert(queue.size() == 1 && queue.front() == "/one.flac" && selects == 1);
    }

    scene.step({true}, {.back = true});
    if (!drain(PlaylistAction::Grid, FrequentPlaylistId)) {
        // On .gpu.10 the visible failure prompt offers A to retry.
        scene.step({true}, {.select = true});
        drain(PlaylistAction::Grid, FrequentPlaylistId);
        std::fputs("FAIL: returning from Frequent must restore the catalog\n", stderr);
        return 1;
    }
    checkFocus();
    scene.step({true}, {.select = true});
    assert(drain(PlaylistAction::Open, FrequentPlaylistId));

    if (playFrequent) {
        // Verify A on the retry screen after an independent SD outage.
        scene.client.fs_ = false;
        scene.step({true}, {.back = true});
        assert(!drain(PlaylistAction::Grid, FrequentPlaylistId));
        scene.client.fs_ = true;
        scene.step({true}, {.select = true});
        assert(drain(PlaylistAction::Grid, FrequentPlaylistId));
        checkFocus();
    }
    std::puts("Frequent -> Catalog: PASS");
}
