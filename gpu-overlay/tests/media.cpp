#include "../source/media_tags.hpp"

#include <cassert>
#include <cstring>
#include <initializer_list>
#include <vector>

using namespace stage1;

using Bytes = std::vector<unsigned char>;

void put(Bytes& out, unsigned value, unsigned bytes, bool little = false) {
    for (unsigned i = 0; i < bytes; ++i)
        out.push_back(value >> (8 * (little ? i : bytes - 1 - i)));
}

void append(Bytes& out, std::string_view data) {
    for (unsigned char c : data)
        out.push_back(c);
}
void append(Bytes& out, const Bytes& data) { out.insert(out.end(), data.begin(), data.end()); }

Reader memory(Bytes& file) {
    return {&file, file.size(), [](void* user, std::uint64_t offset, void* out, std::size_t count) {
        const auto& bytes = *static_cast<Bytes*>(user);
        assert(offset <= bytes.size() && count <= bytes.size() - offset);
        std::memcpy(out, bytes.data() + offset, count);
        return true;
    }};
}

struct ObservedPicture {
    unsigned type = 0;
    unsigned char first = 0;
    Span range{};
    PictureRef picture{};

    PictureVisitor visitor() {
        return {this, [](void* context, PictureRef picture, unsigned type) {
            auto& self = *static_cast<ObservedPicture*>(context);
            self.type = type;
            self.range = picture.payload;
            self.picture = picture;
        }};
    }
    void read(Reader file) {
        assert(picture.withReader(file, &first, [](void* context, Reader image, Span range) {
            return image.read(range.offset, context, 1);
        }));
    }
};

void frame(Bytes& id3, std::string_view id, const Bytes& data) {
    append(id3, id);
    put(id3, data.size(), 4);
    put(id3, 0, 2);
    append(id3, data);
}

void chunk(Bytes& out, std::string_view id, const Bytes& data) {
    append(out, id);
    put(out, data.size(), 4, true);
    append(out, data);
    if (data.size() % 2 != 0)
        out.push_back(0);
}

int main() {
    Bytes data;
    Bytes tag(1, 1);
    append(tag, {0xff, 0xfe, 0x2f, 0x04}); // Я in UTF-16LE
    frame(data, "TIT2", tag);
    Bytes picture(1, 0);
    append(picture, "image/jpeg");
    append(picture, {0, 3, 0, 0xff, 0xd8, 0xff, 0xd9});
    frame(data, "APIC", picture);
    Bytes mp3 = {'I','D','3', 3, 0, 0, 0, 0, 0, static_cast<unsigned char>(data.size())};
    append(mp3, data);

    ObservedPicture observed;
    Metadata info = readMetadata(memory(mp3), Codec::Mp3, 0, 0, observed.visitor());
    observed.read(memory(mp3));
    assert(std::strcmp(info.title.data(), "Я") == 0);
    assert(observed.range.size == 4 && observed.type == 3 && observed.first == 0xff);
    unsigned char first = 0;

    Generation wanted;
    wanted.set(7);
    struct Cancellation {
        Reader source;
        Generation& wanted;
        unsigned reads = 0;
    } cancellation{memory(mp3), wanted};
    Reader old{&cancellation, mp3.size(), [](void* state, std::uint64_t at, void* out, std::size_t size) {
        auto& c = *static_cast<Cancellation*>(state);
        if (++c.reads == 2)
            c.wanted.set(8);
        return c.source.read(at, out, size);
    }, &wanted, 7};
    observed = {};
    info = readMetadata(old, Codec::Mp3, 0, 0, observed.visitor());
    assert(cancellation.reads == 2 && !old.live());
    assert(!info.title[0] && !observed.range.size);
    assert(!old.read(0, &first, 1) && cancellation.reads == 2);

    // Same declared metadata span, missing the end of APIC.
    mp3.pop_back();
    readMetadata(memory(mp3), Codec::Mp3, 0, 0, observed.visitor());
    assert(observed.range.size == 0);
    assert(!memory(mp3).read(UINT64_MAX, &first, 1));

    Bytes fmt;
    put(fmt, 1, 2, true); put(fmt, 2, 2, true); put(fmt, 48000, 4, true);
    put(fmt, 288000, 4, true); put(fmt, 6, 2, true); put(fmt, 24, 2, true);
    Bytes riff;
    chunk(riff, "fmt ", fmt);
    Bytes list;
    append(list, "INFO");
    chunk(list, "INAM", {'S', 'o', 'n', 'g', 0});
    chunk(riff, "LIST", list);
    chunk(riff, "data", Bytes(12, 0));
    Bytes wav;
    append(wav, "RIFF"); put(wav, riff.size() + 4, 4, true); append(wav, "WAVE"); append(wav, riff);
    info = readMetadata(memory(wav), Codec::Wav);
    assert(info.linear && info.rate == 48000 && info.bits == 24 && info.frames == 2);
    assert(info.kbps == 2304 && std::strcmp(info.title.data(), "Song") == 0);

    Bytes b64;
    append(b64, "8J+Otg==");
    Base64Range base64(memory(b64), {0, b64.size()});
    char decoded[4]{};
    assert(base64.reader().size == 4 && base64.reader().read(0, decoded, 4));
    assert(std::memcmp(decoded, "\xF0\x9F\x8E\xB6", 4) == 0);
    assert(base64.reader().read(3, decoded, 1) && static_cast<unsigned char>(decoded[0]) == 0xb6);
    assert(!base64.reader().read(3, decoded, 2));

    Bytes flac;
    append(flac, "fLaC");
    put(flac, 0, 1); put(flac, 34, 3);
    append(flac, Bytes(10, 0));
    put(flac, (96000 << 12) | (1 << 9) | (23 << 4), 4);
    put(flac, 96000, 4);
    append(flac, Bytes(16, 0));
    Bytes comments;
    put(comments, 0, 4, true);
    put(comments, 2, 4, true);
    const std::string_view artist = "ARTIST=Артист", title = "TITLE=FLAC";
    put(comments, artist.size(), 4, true); append(comments, artist);
    put(comments, title.size(), 4, true); append(comments, title);
    put(flac, 4, 1); put(flac, comments.size(), 3); append(flac, comments);
    Bytes art;
    put(art, 3, 4); put(art, 9, 4); append(art, "image/png"); put(art, 0, 4);
    put(art, 100, 4); put(art, 100, 4); put(art, 32, 4); put(art, 0, 4);
    put(art, 8, 4); append(art, {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'});
    put(flac, 0x86, 1); put(flac, art.size(), 3); append(flac, art);
    append(flac, Bytes(10000, 0));
    info = readMetadata(memory(flac), Codec::Flac, 0, 0, observed.visitor());
    observed.read(memory(flac));
    assert(info.rate == 96000 && info.bits == 24 && info.channels == 2 && info.frames == 96000);
    assert(info.average && info.kbps == 80 && observed.range.size == 8 && observed.first == 0x89);
    assert(std::strcmp(info.artist.data(), "Артист") == 0 && std::strcmp(info.title.data(), "FLAC") == 0);
    assert(codecFromPath("/Сборник/Трек.WaVe") == Codec::Wav);

    const auto mpegFrame = [](unsigned rateIndex, unsigned length) {
        Bytes bytes(length, 0);
        bytes[0] = 0xff;
        bytes[1] = 0xfb;
        bytes[2] = rateIndex << 4;
        return bytes;
    };
    const auto high = mpegFrame(14, 1044), low = mpegFrame(9, 417);
    Bytes cbr = high;
    append(cbr, high);
    const auto audioLen = cbr.size();
    append(cbr, "TAG");
    cbr.resize(audioLen + 128);
    auto cbrInfo = readMetadata(memory(cbr), Codec::Mp3);
    assert(cbrInfo.rate == 44100 && cbrInfo.kbps == 320 && !cbrInfo.average && cbrInfo.audioBytes == audioLen);
    Bytes vbr = high;
    append(vbr, low);
    Bytes xing;
    append(xing, "Xing"); put(xing, 3, 4); put(xing, 2, 4); put(xing, vbr.size(), 4);
    std::copy(xing.begin(), xing.end(), vbr.begin() + 36);
    auto variable = readMetadata(memory(vbr), Codec::Mp3);
    assert(variable.rate == 44100 && variable.kbps == 224 && variable.average && variable.frames == 2304);
    Bytes vbri = high;
    append(vbri, low);
    Bytes vbriHeader;
    append(vbriHeader, "VBRI"); put(vbriHeader, 1, 2); put(vbriHeader, 0, 4);
    put(vbriHeader, vbri.size(), 4); put(vbriHeader, 2, 4);
    std::copy(vbriHeader.begin(), vbriHeader.end(), vbri.begin() + 36);
    assert(readMetadata(memory(vbri), Codec::Mp3).kbps == 224);
    Bytes raw;
    for (unsigned i = 0; i < 32; ++i)
        append(raw, high);
    assert(!readMetadata(memory(raw), Codec::Mp3).kbps);
    assert(readMetadata(memory(raw), Codec::Mp3, 32 * 1152, 44100).kbps == 320);
    raw.resize(raw.size() + 200);
    const auto unknown = readMetadata(memory(raw), Codec::Mp3, 32 * 1152, 44100);
    assert(unknown.rate == 44100 && unknown.kbps == 0);
}
