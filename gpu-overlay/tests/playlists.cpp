#include "../source/playlist_format.hpp"
#include "../source/playlist_keyboard.hpp"

#include <cassert>
#include <string>

using namespace stage1;

int main() {
    TrackPath cover{};
    assert(readPlaylistCover(cover, "#COVER:sdmc" ":/Картинки/Обложка.PNG\r"));
    assert(std::string_view(cover.data()) == "/Картинки/Обложка.PNG");
    assert(!readPlaylistCover(cover, "#COVER:sdmc" ":/../a.jpg"));
    assert(!readPlaylistCover(cover, "#COVER:sdmc" ":/a.mp3"));
    assert(!readPlaylistCover(cover, "#COVER:/a.png"));
    assert(coverPath("/Music Mix/a.JpEg") == "/Music Mix/a.JpEg");
    assert(coverPath("/Music/а.PNG/track.flac").empty());
    PlaylistName name{};
    assert(setPlaylistName(name, "  Ёж и café  "));
    assert(std::string_view(name.data()) == "Ёж и café");
    erasePlaylistCharacter(name);
    assert(std::string_view(name.data()) == "Ёж и caf");
    assert(!setPlaylistName(name, "bad\nname"));
    assert(!setPlaylistName(name, "\xC0\xAF"));
    assert(!setPlaylistName(name, std::string(100, 'a')));
    assert(isPlaylistHeader("\xef\xbb\xbf#EXTM3U\r"));
    assert(!isPlaylistHeader("#EXTM3UX"));
    assert(readPlaylistName(name, "#PLAYLIST:Ёлка\r"));
    assert(std::string_view(name.data()) == "Ёлка");
    assert(!readPlaylistName(name, "#PLAYLIST:   "));
    name = {};
    assert(keyboardKeys(true, true).find(U'Ё') != std::u32string_view::npos);
    assert(keyboardKeys(true, false).find(U'ё') != std::u32string_view::npos);
    appendKey(name, U'ё');
    appendKey(name, U'Z');
    erasePlaylistCharacter(name);
    assert(std::string_view(name.data()) == "ё");
    erasePlaylistCharacter(name);
    assert(!name[0]);
    // Every visible key must survive UTF-8 encoding and a single backspace.
    for (bool russian : {false, true}) {
        for (bool capital : {false, true}) {
            const auto keys = keyboardKeys(russian, capital);
            assert(keys.size() == (russian ? 43u : 36u));
            for (const char32_t key : keys) {
                name = {};
                appendKey(name, key);
                const std::string_view encoded{name.data()};
                assert(validPlaylistText(encoded));
                const auto decoded = utf8Next(encoded, 0);
                assert(decoded.codepoint == key && decoded.next == encoded.size());
                erasePlaylistCharacter(name);
                assert(!name[0]);
            }
        }
    }
    name = {};
    for (unsigned i = 0; i < 47; ++i)
        appendKey(name, U'ё');
    assert(std::strlen(name.data()) == 94);
    appendKey(name, U'ё');
    assert(std::strlen(name.data()) == 96);
    appendKey(name, U'A');
    assert(std::strlen(name.data()) == 96 && validPlaylistText(name.data()));
    erasePlaylistCharacter(name);
    appendKey(name, U'Z');
    assert(std::strlen(name.data()) == 95 && validPlaylistText(name.data()));
    assert(playlistPath("sdmc" ":/Music/Ёж.flac") == "/Music/Ёж.flac");
    assert(playlistPath("/a/../b.mp3").empty());
    assert(playlistPath("/a//b.mp3").empty());
    assert(playlistPath("/a\\b.mp3").empty());
    assert(playlistPath("/" + std::string(250, 'x') + ".mp3").size() == 255);
    assert(playlistPath("/" + std::string(251, 'x') + ".mp3").empty());

    bool original = true, backup = false, staged = true;
    unsigned moves = 0;
    auto move = [&](bool& from, bool& to) {
        if (++moves == 2 || !from || to)
            return false;
        from = false;
        to = true;
        return true;
    };
    assert(!replacePlaylistFile(true, [&] { return move(original, backup); },
        [&] { return move(staged, original); }, [&] { return move(backup, original); }));
    assert(original && staged && !backup);

    unsigned clears = 0, enqueues = 0;
    assert(!loadPlaylistTracks(0, [&] { ++clears; return true; },
        [&] { ++enqueues; return true; }));
    assert(!clears && !enqueues);
    assert(loadPlaylistTracks(2, [&] { ++clears; return true; },
        [&] { ++enqueues; return true; }));
    assert(clears == 1 && enqueues == 1);
}
