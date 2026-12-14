#include "media_tags.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cstring>

namespace stage1 {
namespace {

using u64 = std::uint64_t;
using Bytes = unsigned char;
constexpr unsigned TagLimit = 4 * 1024 * 1024;
constexpr unsigned HeaderLimit = 2048;

unsigned be(const Bytes* p, unsigned n) {
    unsigned value = 0;
    for (unsigned i = 0; i < n; ++i)
        value = (value << 8) | p[i];
    return value;
}

unsigned le(const Bytes* p, unsigned n) {
    unsigned value = 0;
    for (unsigned i = n; i > 0; --i)
        value = (value << 8) | p[i - 1];
    return value;
}

bool synchsafe(const Bytes* p, unsigned& result) {
    result = 0;
    for (unsigned i = 0; i < 4; ++i) {
        if (p[i] & 0x80)
            return false;
        result = (result << 7) | p[i];
    }
    return true;
}

bool equals(const Bytes* p, std::string_view id) {
    return std::memcmp(p, id.data(), id.size()) == 0;
}

bool asciiEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size())
        return false;
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    for (unsigned i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i]))
            return false;
    return true;
}

bool appendUtf8(TagText& dst, unsigned& offset, unsigned cp) {
    const unsigned n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (offset + n >= dst.size())
        return false;
    constexpr unsigned lead[] = {0, 0, 0xc0, 0xe0, 0xf0};
    for (unsigned i = n - 1; i > 0; --i) {
        dst[offset + i] = static_cast<char>(0x80 | (cp & 0x3f));
        cp >>= 6;
    }
    dst[offset] = static_cast<char>(lead[n] | cp);
    offset += n;
    dst[offset] = 0;
    return true;
}

void text(TagText& dst, const Bytes* src, unsigned size, unsigned encoding) {
    if (dst[0] || encoding > 3 || !size)
        return;
    unsigned pos = 0, out = 0;
    bool little = false;
    if (encoding == 1 && size >= 2) {
        little = be(src, 2) == 0xfffe;
        if (!little && be(src, 2) != 0xfeff)
            return;
        pos = 2;
    }
    const auto word = [little](const Bytes* b) { return little ? le(b, 2) : be(b, 2); };
    while (pos < size) {
        unsigned cp = 0;
        if (encoding == 0) {
            cp = src[pos++];
        } else if (encoding == 3) {
            const auto c = utf8Next({reinterpret_cast<const char*>(src), size}, pos);
            cp = c.codepoint;
            pos = c.next;
        } else {
            if (size - pos < 2)
                break;
            cp = word(src + pos);
            pos += 2;
            if (cp >= 0xd800 && cp <= 0xdfff) {
                const unsigned low = size - pos >= 2 ? word(src + pos) : 0;
                if (cp < 0xdc00 && low >= 0xdc00 && low <= 0xdfff) {
                    cp = 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
                    pos += 2;
                } else {
                    cp = 0xfffd;
                }
            }
        }
        if (cp == 0)
            break;
        if (cp == 0xfeff || (cp <= 32 && !out))
            continue;
        if (!appendUtf8(dst, out, cp < 32 ? ' ' : cp))
            break;
    }
    while (out && dst[out - 1] == ' ')
        dst[--out] = 0;
}

// ID3v2.2/2.3 stuff the entire tag body. ID3v2.4 stuffs individual frame bodies.
class Id3Stream {
public:
    Id3Stream(Reader file, Span raw, bool unsync)
        : file_(file), pos_(raw.offset), end_(raw.offset + raw.size), unsync_(unsync) {}

    u64 position() const { return pos_; }
    void rewind(u64 start) { pos_ = start; }
    bool done() const { return pos_ == end_; }
    bool unsync() const { return unsync_; }

    bool read(void* out, unsigned bytes) { return transfer(out, bytes) == bytes; }
    bool skip(unsigned bytes) { return transfer(nullptr, bytes) == bytes; }

    unsigned transfer(void* out, unsigned bytes) {
        const auto count = static_cast<unsigned>(std::min<u64>(bytes, end_ - pos_));
        if (!unsync_ && !out) {
            pos_ += count;
            return count;
        }
        if (!unsync_ && count > sizeof(buffer_)) {
            if (!file_.read(pos_, out, count))
                return 0;
            pos_ += count;
            return count;
        }

        auto* dest = static_cast<Bytes*>(out);
        unsigned got = 0;
        for (; got != count; ++got) {
            Bytes value;
            if (!peek(value))
                break;
            ++pos_;
            if (unsync_ && value == 0xff && !done()) {
                Bytes next;
                if (!peek(next))
                    break;
                if (next == 0)
                    ++pos_;
            }
            if (dest)
                dest[got] = value;
        }
        return got;
    }

private:
    bool peek(Bytes& value) {
        if (done() || !file_.live())
            return false;
        if (!cache_.contains(pos_, 1)) {
            const auto count = static_cast<unsigned>(std::min<u64>(sizeof(buffer_), end_ - pos_));
            if (!file_.read(pos_, buffer_, count))
                return false;
            cache_ = {pos_, count};
        }
        value = buffer_[pos_ - cache_.offset];
        return true;
    }

    Reader file_;
    u64 pos_, end_;
    bool unsync_;
    Span cache_{};
    Bytes buffer_[512];
};

class UnsyncedPicture {
public:
    UnsyncedPicture(Reader file, Span raw, unsigned size)
        : file_(file), start_(raw.offset), stream_(file, raw, true), size_(size) {}

    Reader reader() {
        return {this, size_, read, file_.latest, file_.generation};
    }

private:
    static bool read(void* context, u64 offset, void* out, std::size_t bytes) {
        auto& self = *static_cast<UnsyncedPicture*>(context);
        if (offset < self.pos_) {
            self.stream_.rewind(self.start_);
            self.pos_ = 0;
        }
        if (!self.stream_.skip(static_cast<unsigned>(offset - self.pos_))
            || !self.stream_.read(out, static_cast<unsigned>(bytes)))
            return false;
        self.pos_ = offset + bytes;
        return true;
    }

    Reader file_;
    u64 start_;
    Id3Stream stream_;
    unsigned size_;
    u64 pos_ = 0;
};

void picture(PictureVisitor visitor, PictureRef ref, unsigned type) {
    if (visitor.visit && ref.payload.size >= 4 && ref.payload.size <= CoverInputLimit)
        visitor.visit(visitor.context, ref, type);
}

void id3Picture(Id3Stream& in, unsigned& left, unsigned version,
                bool logicalLength, PictureVisitor visitor) {
    const auto take = [&](Bytes* out, unsigned bytes) {
        if (bytes > left || !in.read(out, bytes))
            return false;
        left -= bytes;
        return true;
    };
    const auto skipString = [&](unsigned width) {
        Bytes code[2];
        while (take(code, width))
            if (be(code, width) == 0)
                return true;
        return false;
    };

    Bytes encoding, type;
    if (!take(&encoding, 1) || encoding > 3)
        return;
    Bytes format[3];
    if (!(version == 2 ? take(format, 3) : skipString(1)) || !take(&type, 1)
        || !skipString(encoding == 1 || encoding == 2 ? 2 : 1))
        return;

    const u64 start = in.position();
    if (!in.unsync()) {
        picture(visitor, {{start, left}}, type);
        return;
    }

    if (logicalLength && left > CoverInputLimit)
        return;
    // For v2.4 the frame bounds count stored bytes. The decoder needs the
    // exact number of bytes left after removing inserted zeros.
    const auto bytes = in.transfer(nullptr, std::min(left, CoverInputLimit + 1));
    const bool complete = (!logicalLength || bytes == left) && (version < 4 || in.done());
    left -= bytes;
    if (!complete || bytes > CoverInputLimit)
        return;
    picture(visitor, {{0, bytes}, {start, in.position() - start}, true}, type);
}

// Keep text buffers off the stack while a picture visitor is decoding.
[[gnu::noinline]] void id3Text(TagText& dest, Id3Stream& in, unsigned& left) {
    Bytes value[1024];
    const auto count = in.transfer(value, std::min<unsigned>(left, sizeof(value)));
    left -= count;
    if (count)
        text(dest, value + 1, count - 1, value[0]);
}

void id3Content(Id3Stream& in, unsigned& left, unsigned version, const Bytes* frame,
                Metadata& info, PictureVisitor visitor) {
    const unsigned flags = frame[9];
    if ((version == 4 && (flags & 0xbc)) || (version == 3 && (flags & 0xdf)))
        return; // Compressed, encrypted and unknown frame formats.

    const unsigned prefix = version == 4 ? ((flags & 0x40) ? 1 : 0) + ((flags & 1) ? 4 : 0)
        : (version == 3 && (flags & 0x20) ? 1 : 0);
    Bytes extra[5];
    if (left <= prefix || (prefix && !in.read(extra, prefix)))
        return;
    left -= prefix;
    unsigned indicatedLength = 0;
    if (version == 4 && (flags & 1)) {
        if (!synchsafe(extra + prefix - 4, indicatedLength) || indicatedLength > left
            || (!in.unsync() && indicatedLength != left))
            return;
        left = indicatedLength;
    }

    TagText* dest = nullptr;
    if (version == 2 ? equals(frame, "TT2") : equals(frame, "TIT2")) dest = &info.title;
    else if (version == 2 ? equals(frame, "TP1") : equals(frame, "TPE1")) dest = &info.artist;
    else if (version == 2 ? equals(frame, "TAL") : equals(frame, "TALB")) dest = &info.album;
    else if (visitor.visit && (version == 2 ? equals(frame, "PIC") : equals(frame, "APIC"))) {
        id3Picture(in, left, version, version < 4 || (flags & 1), visitor);
    }
    if (dest && !(*dest)[0])
        id3Text(*dest, in, left);
}

u64 id3(Reader file, Span range, Metadata& info, PictureVisitor visitor) {
    Bytes header[10];
    if (!range.contains(range.offset, sizeof(header)) || !file.read(range.offset, header, sizeof(header))
        || !equals(header, "ID3") || header[3] < 2 || header[3] > 4)
        return range.offset;

    const unsigned version = header[3], flags = header[5];
    unsigned size = 0;
    if (!synchsafe(header + 6, size))
        return range.offset;
    const u64 first = range.offset + sizeof(header);
    const u64 footer = version == 4 && (flags & 0x10) ? 10 : 0;
    if (!range.contains(first, size + footer))
        return range.offset;
    const u64 end = first + size + footer;
    const bool tagUnsync = flags & 0x80;
    constexpr unsigned UnsyncedTagLimit = 32 * 1024 * 1024;
    if ((version == 2 && (flags & 0x40))
        || (version < 4 && tagUnsync && size > UnsyncedTagLimit))
        return end;

    Id3Stream body(file, {first, size}, version < 4 && tagUnsync);
    if (version >= 3 && (flags & 0x40)) {
        Bytes ext[4];
        unsigned skip = 0;
        if (!body.read(ext, sizeof(ext)))
            return end;
        if (version == 3) {
            skip = be(ext, 4);
            if (skip < 6)
                return end;
        } else {
            if (!synchsafe(ext, skip) || skip < 6)
                return end;
            skip -= sizeof(ext);
        }
        if (!body.skip(skip))
            return end;
    }

    const unsigned frameSize = version == 2 ? 6 : 10;
    while (!body.done() && file.live()) {
        Bytes frame[10]{};
        if (!body.read(frame, frameSize) || !frame[0])
            break;
        unsigned length = 0;
        if (version == 4) {
            if (!synchsafe(frame + 4, length))
                break;
            const u64 pos = body.position();
            if (!body.skip(length))
                break;
            Id3Stream payload(file, {pos, length}, tagUnsync || (frame[9] & 2));
            id3Content(payload, length, version, frame, info, visitor);
        } else {
            if (version == 2)
                length = be(frame + 3, 3);
            else
                length = be(frame + 4, 4);
            if (length > first + size - body.position())
                break;
            id3Content(body, length, version, frame, info, visitor);
            if (!body.skip(length))
                break;
        }
    }
    return end;
}

void flacPicture(Reader file, Span range, PictureVisitor visitor, Span encoded = {}) {
    Bytes head[8];
    if (!range.contains(range.offset, sizeof(head)) || !file.read(range.offset, head, sizeof(head)))
        return;
    const unsigned type = be(head, 4), mimeLength = be(head + 4, 4);
    const u64 mimePos = range.offset + sizeof(head);
    if (!range.contains(mimePos, mimeLength))
        return;
    Bytes description[4], dimensions[20];
    const u64 descPos = mimePos + mimeLength;
    if (!range.contains(descPos, sizeof(description)) || !file.read(descPos, description, sizeof(description)))
        return;
    const u64 skip = sizeof(description) + u64(be(description, 4));
    if (!range.contains(descPos, skip))
        return;
    const u64 dimPos = descPos + skip;
    if (!range.contains(dimPos, sizeof(dimensions)) || !file.read(dimPos, dimensions, sizeof(dimensions)))
        return;
    // Zero dimensions are allowed in a PICTURE block. Decode uses the image header.
    if (be(dimensions, 4) > ImageLimit || be(dimensions + 4, 4) > ImageLimit)
        return;
    const Span payload{dimPos + sizeof(dimensions), be(dimensions + 16, 4)};
    if (range.contains(payload.offset, payload.size))
        picture(visitor, {payload, encoded}, type);
}

void comments(Reader file, Span block, Metadata& info, PictureVisitor visitor) {
    Bytes length[4];
    const auto get = [&](u64 pos) {
        return block.contains(pos, sizeof(length)) && file.read(pos, length, sizeof(length));
    };
    if (!get(block.offset))
        return;
    const u64 skip = sizeof(length) + u64(le(length, 4));
    if (!block.contains(block.offset, skip))
        return;
    u64 pos = block.offset + skip;
    if (!get(pos))
        return;
    const unsigned count = std::min(le(length, 4), 256u);
    pos += sizeof(length);
    for (unsigned i = 0; i < count; ++i) {
        if (!get(pos))
            return;
        const unsigned bytes = le(length, 4);
        pos += sizeof(length);
        if (!block.contains(pos, bytes))
            return;
        Bytes value[1024];
        const unsigned read = std::min<unsigned>(bytes, sizeof(value));
        if (read && file.read(pos, value, read)) {
            const auto* sep = static_cast<const Bytes*>(std::memchr(value, '=', read));
            if (sep) {
                const std::string_view key(reinterpret_cast<const char*>(value), sep - value);
                const unsigned prefix = static_cast<unsigned>(sep - value + 1);
                if (asciiEquals(key, "TITLE")) text(info.title, sep + 1, read - prefix, 3);
                else if (asciiEquals(key, "ARTIST")) text(info.artist, sep + 1, read - prefix, 3);
                else if (asciiEquals(key, "ALBUM")) text(info.album, sep + 1, read - prefix, 3);
                else if (visitor.visit && asciiEquals(key, "METADATA_BLOCK_PICTURE")) {
                    const Span encoded{pos + prefix, bytes - prefix};
                    Base64Range base64(file, encoded);
                    Reader decoded = base64.reader();
                    flacPicture(decoded, {0, decoded.size}, visitor, encoded);
                }
            }
        }
        pos += bytes;
    }
}

// The leading ID3 walker runs before FLAC parsing and its comment buffers.
[[gnu::noinline]] void flac(Reader file, Metadata& info, u64 first, PictureVisitor visitor) {
    Bytes magic[4];
    if (!file.read(first, magic, sizeof(magic)) || !equals(magic, "fLaC"))
        return;
    u64 pos = first + sizeof(magic);
    while (file.live()) {
        Bytes block[4];
        if (!file.read(pos, block, sizeof(block)))
            return;
        pos += sizeof(block);
        const auto bytes = be(block + 1, 3);
        if (!Span{0, file.size}.contains(pos, bytes))
            return;
        switch (block[0] & 0x7f) {
        case 0: {
            Bytes stream[34];
            if (bytes == sizeof(stream) && file.read(pos, stream, sizeof(stream))) {
                const unsigned fields = be(stream + 10, 4);
                info.rate = fields >> 12;
                info.channels = ((fields >> 9) & 7) + 1;
                info.bits = ((fields >> 4) & 31) + 1;
                info.frames = (u64(fields & 15) << 32) | be(stream + 14, 4);
                info.linear = true;
            }
            break;
        }
        case 4:
            if (bytes <= TagLimit)
                comments(file, {pos, bytes}, info, visitor);
            break;
        case 6:
            if (visitor.visit)
                flacPicture(file, {pos, bytes}, visitor);
            break;
        default:
            break;
        }
        pos += bytes;
        if (block[0] & 0x80) {
            info.audioBytes = file.size - pos;
            info.average = true;
            info.kbps = averageKbps(info.audioBytes, info.rate, info.frames);
            return;
        }
    }
}

[[gnu::noinline]] void waveInfo(Reader file, Span range, Metadata& info) {
    Bytes list[4];
    if (!range.contains(range.offset, sizeof(list)) || !file.read(range.offset, list, sizeof(list)) || !equals(list, "INFO"))
        return;
    u64 pos = range.offset + sizeof(list);
    for (unsigned i = 0; i < 64 && range.contains(pos, 8); ++i) {
        Bytes head[8];
        if (!file.read(pos, head, sizeof(head)))
            return;
        pos += sizeof(head);
        const unsigned length = le(head + 4, 4);
        const u64 padded = u64(length) + (length & 1);
        if (!range.contains(pos, padded))
            return;
        TagText* dest = nullptr;
        if (equals(head, "INAM")) dest = &info.title;
        else if (equals(head, "IART")) dest = &info.artist;
        else if (equals(head, "IPRD")) dest = &info.album;
        if (dest) {
            Bytes value[1024];
            const unsigned bytes = std::min<unsigned>(length, sizeof(value));
            if (file.read(pos, value, bytes)) {
                const std::string_view input(reinterpret_cast<const char*>(value), bytes);
                bool utf8 = true;
                for (size_t at = 0; at < input.size() && input[at];) {
                    const auto next = utf8Next(input, at);
                    if (next.codepoint == 0xfffd && next.next == at + 1) {
                        utf8 = false;
                        break;
                    }
                    at = next.next;
                }
                text(*dest, value, bytes, utf8 ? 3 : 0);
            }
        }
        pos += padded;
    }
}

void wave(Reader file, Metadata& info, PictureVisitor visitor) {
    Bytes magic[12];
    if (!file.read(0, magic, sizeof(magic)) || !equals(magic, "RIFF") || !equals(magic + 8, "WAVE"))
        return;
    const u64 end = std::min(file.size, u64(le(magic + 4, 4)) + 8);
    if (end < sizeof(magic))
        return;
    unsigned blockAlign = 0;
    u64 pos = sizeof(magic);
    for (unsigned i = 0; i < 256 && end - pos >= 8; ++i) {
        Bytes head[8];
        if (!file.read(pos, head, sizeof(head)))
            break;
        pos += sizeof(head);
        const unsigned length = le(head + 4, 4);
        const u64 padded = u64(length) + (length & 1);
        if (length > end - pos)
            break;

        if (equals(head, "fmt ") && length >= 16) {
            Bytes fmt[40]{};
            if (!file.read(pos, fmt, std::min<unsigned>(length, sizeof(fmt))))
                break;
            unsigned format = le(fmt, 2), validBits = 0;
            if (format == 0xfffe && length >= 40 && le(fmt + 16, 2) >= 22) {
                constexpr Bytes subtypeTail[]{0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
                if (std::memcmp(fmt + 26, subtypeTail, sizeof(subtypeTail)) == 0)
                    format = le(fmt + 24, 2);
                validBits = le(fmt + 18, 2);
            }
            info.channels = le(fmt + 2, 2);
            info.rate = le(fmt + 4, 4);
            blockAlign = le(fmt + 12, 2);
            const unsigned bits = le(fmt + 14, 2);
            info.linear = format == 1 || format == 3;
            info.bits = info.linear ? (validBits && validBits <= bits ? validBits : bits) : 0;
            info.kbps = static_cast<unsigned>((u64(le(fmt + 8, 4)) * 8 + 500) / 1000);
            info.average = !info.linear;
        } else if (equals(head, "data") && !info.audioBytes) {
            info.audioBytes = length;
        } else if (equals(head, "LIST") && length <= TagLimit) {
            waveInfo(file, {pos, length}, info);
        } else if (equals(head, "id3 ") || equals(head, "ID3 ")) {
            id3(file, {pos, length}, info, visitor);
        }
        if (padded > end - pos)
            break;
        pos += padded;
    }
    if (info.linear && blockAlign)
        info.frames = info.audioBytes / blockAlign;
}

struct MpegHeader {
    unsigned rate = 0, channels = 0, length = 0, samples = 0, side = 0, kbps = 0;
};

MpegHeader mpeg(const Bytes* p) {
    const unsigned v = be(p, 4), version = (v >> 19) & 3, layer = (v >> 17) & 3;
    const unsigned br = (v >> 12) & 15, sr = (v >> 10) & 3;
    if ((v & 0xffe00000) != 0xffe00000 || version == 1 || layer != 1 || !br || br == 15 || sr == 3)
        return {};
    constexpr unsigned rates[]{44100, 48000, 32000};
    constexpr unsigned mpeg1[]{0,32,40,48,56,64,80,96,112,128,160,192,224,256,320};
    constexpr unsigned mpeg2[]{0,8,16,24,32,40,48,56,64,80,96,112,128,144,160};
    const bool full = version == 3, mono = ((v >> 6) & 3) == 3;
    const unsigned rate = rates[sr] >> (full ? 0 : version == 2 ? 1 : 2);
    const unsigned kbps = full ? mpeg1[br] : mpeg2[br];
    const unsigned len = (full ? 144000 : 72000) * kbps / rate + ((v >> 9) & 1);
    const unsigned side = (full ? (mono ? 17 : 32) : (mono ? 9 : 17)) + ((v & 0x10000) ? 0 : 2);
    return {rate, mono ? 1u : 2u, len, full ? 1152u : 576u, side, kbps};
}

u64 mp3End(Reader file) {
    u64 end = file.size;
    Bytes tag[32];
    if (end >= 128 && file.read(end - 128, tag, 3) && equals(tag, "TAG")) {
        end -= 128;
        if (end >= 227 && file.read(end - 227, tag, 4) && equals(tag, "TAG+"))
            end -= 227;
    }
    if (end >= sizeof(tag) && file.read(end - sizeof(tag), tag, sizeof(tag)) && equals(tag, "APETAGEX")) {
        const u64 bytes = le(tag + 12, 4);
        if (bytes >= sizeof(tag) && bytes <= end) {
            end -= bytes;
            if (end >= sizeof(tag) && file.read(end - sizeof(tag), tag, 8) && equals(tag, "APETAGEX"))
                end -= sizeof(tag);
        }
    }
    return end;
}

void mp3Rate(Reader file, Metadata& info, u64 start, MpegHeader first, unsigned sourceFrames, unsigned sourceRate) {
    Bytes marker[18];
    const unsigned offset = 4 + first.side;
    bool infoTag = false, variable = false;
    if (offset + 16 <= first.length && file.read(start + offset, marker, 16)
        && (equals(marker, "Xing") || equals(marker, "Info"))) {
        infoTag = equals(marker, "Info");
        variable = !infoTag;
        const auto flags = be(marker + 4, 4);
        if (flags & 1)
            info.frames = u64(be(marker + 8, 4)) * first.samples;
        if (flags & 2)
            info.audioBytes = be(marker + (flags & 1 ? 12 : 8), 4);
    } else if (36 + sizeof(marker) <= first.length && file.read(start + 36, marker, sizeof(marker))
               && equals(marker, "VBRI")) {
        variable = true;
        info.audioBytes = be(marker + 10, 4);
        info.frames = u64(be(marker + 14, 4)) * first.samples;
    }
    const u64 end = mp3End(file);
    if (start >= end)
        return;
    if (info.audioBytes > end - start || (info.audioBytes && info.audioBytes < first.length))
        info.audioBytes = 0;

    u64 pos = start;
    unsigned seen = 0;
    for (; seen < 16 && pos < end; ++seen) {
        Bytes header[4];
        if (!file.read(pos, header, sizeof(header)))
            break;
        const auto frame = mpeg(header);
        if (frame.rate != first.rate || frame.length > end - pos)
            break;
        variable |= frame.kbps != first.kbps;
        pos += frame.length;
    }
    if (pos == end) {
        info.audioBytes = end - start;
        if (!info.frames)
            info.frames = u64(seen) * first.samples;
    } else if (!info.audioBytes && (info.frames || (sourceFrames && sourceFrames != UINT32_MAX && sourceRate == first.rate))) {
        // Only use the file extent when a final frame can be located at the
        // end of the audio. Unknown trailing data leaves the rate unknown.
        Bytes tail[1536];
        const unsigned bytes = static_cast<unsigned>(std::min<u64>(end - start, sizeof(tail)));
        if (file.read(end - bytes, tail, bytes)) {
            for (unsigned i = 0; i + 4 <= bytes; ++i) {
                const auto frame = mpeg(tail + i);
                if (frame.rate == first.rate && frame.length == bytes - i) {
                    variable |= frame.kbps != first.kbps;
                    info.audioBytes = end - start;
                    break;
                }
            }
        }
        if (!info.frames && info.audioBytes)
            info.frames = sourceFrames;
    }
    const unsigned estimate = averageKbps(info.audioBytes, first.rate, info.frames);
    if (!variable && (infoTag || pos == end || estimate == first.kbps)) {
        info.kbps = first.kbps;
    } else if (estimate >= 8 && estimate <= 320) {
        info.kbps = estimate;
        info.average = true;
    }
}

// Frame probes run after visiting ID3 pictures and do not share decoder stack.
[[gnu::noinline]] void mp3(Reader file, Metadata& info, u64 first, unsigned sourceFrames, unsigned sourceRate) {
    if (first > file.size)
        return;
    Bytes prefix[2048];
    const unsigned read = static_cast<unsigned>(std::min<u64>(file.size - first, sizeof(prefix)));
    if (!file.read(first, prefix, read))
        return;
    for (unsigned i = 0; i + 4 <= read; ++i) {
        const auto h = mpeg(prefix + i);
        if (!h.rate)
            continue;
        const u64 start = first + i;
        Bytes following[4];
        if (h.length > file.size - start || !file.read(start + h.length, following, sizeof(following))
            || mpeg(following).rate != h.rate)
            continue;

        info.rate = h.rate;
        info.channels = h.channels;
        mp3Rate(file, info, start, h, sourceFrames, sourceRate);
        return;
    }
}

int symbol(Bytes byte) {
    if (byte >= 'A' && byte <= 'Z') return byte - 'A';
    if (byte >= 'a' && byte <= 'z') return byte - 'a' + 26;
    if (byte >= '0' && byte <= '9') return byte - '0' + 52;
    if (byte == '+') return 62;
    if (byte == '/') return 63;
    return -1;
}

} // namespace

bool PictureRef::withReader(Reader file, void* context, bool (*read)(void*, Reader, Span)) const {
    if (!file.live())
        return false;
    if (unsynced) {
        UnsyncedPicture reader(file, encoded, static_cast<unsigned>(payload.size));
        return read(context, reader.reader(), payload);
    }
    if (encoded.size) {
        Base64Range reader(file, encoded);
        return read(context, reader.reader(), payload);
    }
    return read(context, file, payload);
}

Codec codecFromPath(std::string_view path) {
    const auto dot = path.find_last_of('.');
    if (dot == path.npos)
        return Codec::Unknown;
    const auto ext = path.substr(dot);
    if (asciiEquals(ext, ".flac")) return Codec::Flac;
    if (asciiEquals(ext, ".mp3")) return Codec::Mp3;
    if (asciiEquals(ext, ".wav") || asciiEquals(ext, ".wave")) return Codec::Wav;
    return Codec::Unknown;
}

const char* codecName(Codec codec) {
    switch (codec) {
    case Codec::Mp3: return "MP3";
    case Codec::Flac: return "FLAC";
    case Codec::Wav: return "WAV";
    default: return "—";
    }
}

unsigned averageKbps(std::uint64_t audioBytes, unsigned sampleRate, std::uint64_t frames) {
    if (!frames || !sampleRate)
        return 0;
    const double rate = static_cast<double>(audioBytes) * 0.008 * sampleRate / static_cast<double>(frames);
    return rate <= 1000000 ? static_cast<unsigned>(rate + 0.5) : 0;
}

Metadata readMetadata(Reader file, Codec codec, std::uint32_t sourceFrames, unsigned sourceRate,
                      PictureVisitor visitor) {
    Metadata info;
    switch (codec) {
    case Codec::Wav: wave(file, info, visitor); break;
    case Codec::Flac: flac(file, info, id3(file, {0, file.size}, info, visitor), visitor); break;
    case Codec::Mp3: mp3(file, info, id3(file, {0, file.size}, info, visitor), sourceFrames, sourceRate); break;
    default: break;
    }
    return file.live() ? info : Metadata{};
}

Base64Range::Base64Range(Reader source, Span range) : source_(source), encoded_(range) {
    if (range.size < 4 || range.size % 4 || range.size > (CoverInputLimit + HeaderLimit) * 4 / 3 + 4
        || !Span{0, source.size}.contains(range.offset, range.size))
        return;
    Bytes tail[4];
    if (!source.read(range.offset + range.size - 4, tail, sizeof(tail))
        || symbol(tail[0]) < 0 || symbol(tail[1]) < 0)
        return;
    if (tail[2] == '=' && tail[3] != '=')
        return;
    if ((tail[2] != '=' && symbol(tail[2]) < 0) || (tail[3] != '=' && symbol(tail[3]) < 0))
        return;
    decodedSize_ = range.size / 4 * 3 - (tail[3] == '=') - (tail[2] == '=');
}

bool Base64Range::read(void* context, u64 offset, void* out, std::size_t bytes) {
    const auto& self = *static_cast<Base64Range*>(context);
    auto* dest = static_cast<Bytes*>(out);
    u64 group = offset / 3 * 4;
    unsigned skip = offset % 3;
    while (bytes) {
        Bytes encoded[1024];
        const auto count = std::min<std::size_t>(sizeof(encoded), ((bytes + skip + 2) / 3) * 4);
        if (!self.source_.read(self.encoded_.offset + group, encoded, count))
            return false;
        for (std::size_t pos = 0; pos < count && bytes; pos += 4) {
            unsigned packed = 0;
            for (unsigned i = 0; i < 4; ++i) {
                const Bytes b = encoded[pos + i];
                const bool padding = b == '=' && i >= 2 && group + pos + 4 == self.encoded_.size;
                const int digit = padding ? 0 : symbol(b);
                if (digit < 0)
                    return false;
                packed = (packed << 6) | static_cast<unsigned>(digit);
            }
            for (unsigned j = skip; j < 3 && bytes; ++j, --bytes)
                *dest++ = packed >> (16 - 8 * j);
            skip = 0;
        }
        group += count;
    }
    return true;
}

} // namespace stage1
