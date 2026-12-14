#include "cover_decode.hpp"
#include "memory_budget.hpp"

#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

extern "C" {
#include <jpeglib.h>
#include <jerror.h>
#include <png.h>
}

namespace stage1 {
namespace {

struct Input {
    Reader file;
    Span range;
    const Generation& latest;
    std::uint64_t generation;
    std::uint64_t pos = 0;

    bool alive() const { return latest.current(generation); }
    bool read(void* dst, std::size_t bytes) {
        if (!alive() || pos > range.size || bytes > range.size - pos
            || !file.read(range.offset + pos, dst, bytes))
            return false;
        pos += bytes;
        return true;
    }
};

unsigned samplePoint(unsigned dst, unsigned original, unsigned scaled) {
    return ((2 * dst + 1) * original) / (2 * scaled);
}

struct Projection {
    ImageTarget target;
    Crop crop;
    unsigned next = 0;

    Projection(ImageTarget dst, unsigned w, unsigned h)
        : target(dst), crop(aspectFill(w, h, dst.aspectW, dst.aspectH)) {}

    void write(unsigned y, const unsigned char* row, int pass = -1) {
        for (; next < target.edge && crop.y + samplePoint(next, crop.h, target.edge) == y; ++next) {
            if (pass >= 0 && !PNG_ROW_IN_INTERLACE_PASS(y, pass))
                continue;
            auto* out = target.pixels + next * target.pitch;
            for (unsigned x = 0; x < target.edge; ++x, out += 4) {
                const unsigned col = crop.x + samplePoint(x, crop.w, target.edge);
                if (pass >= 0 && !PNG_COL_IN_INTERLACE_PASS(col, pass))
                    continue;
                const auto* src = row + 4 * col;
                const unsigned alpha = src[3];
                for (unsigned c = 0; c < 3; ++c)
                    out[c] = (src[c] * alpha + 127) / 255;
                out[3] = alpha;
            }
        }
    }
};

bool acceptable(unsigned w, unsigned h) {
    return w && h && w <= ImageLimit && h <= ImageLimit;
}

constexpr unsigned ceilDiv(unsigned value, unsigned divisor) {
    return (value + divisor - 1) / divisor;
}

enum JpegMarker {
    Sof2 = 0xc2, Dht = 0xc4, Rst0 = 0xd0, Rst7 = 0xd7, Soi = 0xd8,
    Eoi = 0xd9, Sos = 0xda, Dqt = 0xdb, Dri = 0xdd, App14 = 0xee
};

struct JpegStream {
    Input& input;
    unsigned char buffer[4096];
    unsigned next = 0, end = 0;

    explicit JpegStream(Input& source) : input(source) {}

    std::uint64_t position() const { return input.pos - (end - next); }

    bool skip(std::uint64_t count) {
        if (!input.alive() || count > input.range.size - position())
            return false;
        const unsigned buffered = end - next;
        if (count <= buffered) {
            next += count;
        } else {
            input.pos += count - buffered;
            next = end;
        }
        return true;
    }

    int byte() {
        if (next == end) {
            const auto bytes = std::min<std::uint64_t>(sizeof(buffer), input.range.size - input.pos);
            if (!bytes || !input.read(buffer, bytes))
                return -1;
            next = 0;
            end = bytes;
        }
        return buffer[next++];
    }

    int word() {
        const int hi = byte(), lo = byte();
        return hi < 0 || lo < 0 ? -1 : (hi * 256 + lo);
    }

    int markerCode() {
        int code;
        do {
            code = byte();
        } while (code == 0xff);
        return code;
    }

    int marker() {
        return byte() == 0xff ? markerCode() : -1;
    }

    int skipScan() {
        for (int value; (value = byte()) >= 0;) {
            if (value != 0xff)
                continue;
            const int code = markerCode();
            if (code != 0 && (code < Rst0 || code > Rst7))
                return code;
        }
        return -1;
    }
};

struct DcBits {
    JpegStream& stream;
    int value = 0;
    unsigned left = 0;

    int bit() {
        if (!left) {
            value = stream.byte();
            if (value < 0 || (value == 0xff && stream.byte() != 0))
                return -1;
            left = 8;
        }
        return (value >> --left) & 1;
    }

    bool difference(unsigned category, int& delta) {
        delta = 0;
        for (unsigned i = 0; i < category; ++i) {
            const int b = bit();
            if (b < 0)
                return false;
            delta = 2 * delta + b;
        }
        if (category && delta < (1 << (category - 1)))
            delta -= (1 << category) - 1;
        return true;
    }
};

struct DcHuffman {
    unsigned short first[16];
    unsigned char count[16], symbols[256];
    bool ready = false;

    bool load(JpegStream& stream, const unsigned char (&lengths)[16], unsigned total) {
        unsigned code = 0;
        for (unsigned i = 0; i < 16; ++i) {
            first[i] = code;
            count[i] = lengths[i];
            code += count[i];
            // JPEG reserves the all-ones bit pattern for entropy padding.
            if (code >= (2u << i))
                return false;
            code *= 2;
        }
        for (unsigned i = 0; i < total; ++i) {
            const int symbol = stream.byte();
            if (symbol < 0 || symbol > 11)
                return false;
            symbols[i] = symbol;
        }
        ready = total != 0;
        return ready;
    }

    int category(DcBits& bits) const {
        int code = 0;
        unsigned offset = 0;
        for (unsigned i = 0; i < 16; ++i) {
            const int bit = bits.bit();
            if (bit < 0)
                break;
            code = 2 * code + bit;
            const unsigned index = code - first[i];
            if (index < count[i])
                return symbols[offset + index];
            offset += count[i];
        }
        return -1;
    }
};

// Work in luma image coordinates so odd dimensions and non-integral
// sampling ratios share the same crop for every component.
struct DcAxis {
    struct Window {
        int begin, end, unit;
        int first() const { return begin / unit; }
        int last() const { return (end - 1) / unit; }
        unsigned weight(int index) const {
            return std::min(end, (index + 1) * unit) - std::max(begin, index * unit);
        }
    };

    int origin, step, unit, extent;

    static DcAxis make(unsigned start, unsigned size, unsigned edge,
                       unsigned sampling, unsigned maxSampling, unsigned blocks) {
        const int unit = 16 * maxSampling * edge;
        return {int(2 * start * sampling * edge), int(2 * size * sampling), unit, int(blocks) * unit};
    }

    Window window(unsigned index) const {
        // A one-block-wide box around the target center gives linear weights
        // between source centers. A wider box integrates the full pixel area.
        const int width = std::max(step, unit);
        const int begin = std::clamp(origin + int(index) * step + (step - width) / 2, 0, extent - width);
        return {begin, begin + width, unit};
    }
};

struct DcProjection {
    ImageTarget target{};
    DcAxis x{}, y{};
    unsigned next = 0;
    unsigned sums[CoverSize]{};

    void reset(ImageTarget dst, DcAxis horizontal, DcAxis vertical) {
        target = dst;
        x = horizontal;
        y = vertical;
        next = 0;
        std::fill_n(sums, dst.edge, 0);
    }

    void write(int sourceY, const unsigned char* samples, unsigned channel) {
        if (next == target.edge || sourceY < y.window(next).first())
            return;
        unsigned char line[CoverSize];
        for (unsigned col = 0; col < target.edge; ++col) {
            const auto horizontal = x.window(col);
            unsigned sum = 0;
            for (int i = horizontal.first(); i <= horizontal.last(); ++i)
                sum += samples[i] * horizontal.weight(i);
            const unsigned divisor = horizontal.end - horizontal.begin;
            line[col] = (sum + divisor / 2) / divisor;
        }
        const bool linear = y.step < y.unit;
        for (; next < target.edge; ++next) {
            const auto vertical = y.window(next);
            const bool last = sourceY == vertical.last();
            if (sourceY < vertical.first() || (linear && !last))
                break;
            const unsigned weight = vertical.weight(sourceY);
            const unsigned divisor = vertical.end - vertical.begin;
            auto* out = target.pixels + next * target.pitch + channel;
            for (unsigned col = 0; col < target.edge; ++col) {
                const unsigned current = line[col] * weight;
                if (linear) {
                    out[4 * col] = (current + sums[col] * (divisor - weight) + divisor / 2) / divisor;
                } else if (last) {
                    out[4 * col] = (current + sums[col] + divisor / 2) / divisor;
                    sums[col] = 0;
                } else {
                    sums[col] += current;
                }
            }
            if (!last)
                break;
        }
        // Several output rows may need the same pair of source rows.
        if (linear)
            std::copy_n(line, target.edge, sums);
    }
};

struct DcComponent {
    int id;
    unsigned h, v, quant, cols, rows;
};

struct ProgressiveJpeg {
    JpegStream stream;
    unsigned w = 0, h = 0, count = 0, maxH = 0, maxV = 0, restartInterval = 0;
    unsigned complete = 0;
    DcComponent components[3];
    unsigned short quant[4]{};
    DcHuffman dc[4];
    unsigned char blocks[3][4][ceilDiv(ImageLimit, 8)];
    DcProjection projections[3][2];

    explicit ProgressiveJpeg(Input& input) noexcept : stream(input) {}

    bool frame(unsigned size) {
        if (count || size < 6 || stream.byte() != 8)
            return false;
        const int height = stream.word(), width = stream.word(), channels = stream.byte();
        if (!acceptable(width, height) || (channels != 1 && channels != 3) || size != 6u + 3u * channels)
            return false;
        w = width;
        h = height;
        count = channels;
        for (unsigned i = 0; i < count; ++i) {
            const int id = stream.byte(), factors = stream.byte(), table = stream.byte();
            if (id < 0 || factors < 0 || table < 0 || table >= 4 || componentIndex(id, i) != i)
                return false;
            auto& c = components[i];
            c = {id, unsigned(factors >> 4), unsigned(factors & 15), unsigned(table), 0, 0};
            if (!c.h || !c.v || c.h > 4 || c.v > 4)
                return false;
            maxH = std::max(maxH, c.h);
            maxV = std::max(maxV, c.v);
        }
        for (unsigned i = 0; i < count; ++i) {
            auto& c = components[i];
            c.cols = ceilDiv(w * c.h, 8 * maxH);
            c.rows = ceilDiv(h * c.v, 8 * maxV);
        }
        return true;
    }

    unsigned componentIndex(int id, unsigned limit) const {
        for (unsigned i = 0; i < limit; ++i)
            if (components[i].id == id)
                return i;
        return limit;
    }

    bool tables(std::uint64_t end, bool huffman) {
        while (stream.position() < end) {
            const int selector = stream.byte();
            if (selector < 0 || (selector & 15) >= 4 || (selector >> 4) > 1)
                return false;
            const unsigned table = selector & 15, kind = selector >> 4;
            if (huffman) {
                unsigned char lengths[16];
                if (end - stream.position() < sizeof(lengths))
                    return false;
                unsigned total = 0;
                for (auto& length : lengths) {
                    const int n = stream.byte();
                    if (n < 0)
                        return false;
                    length = n;
                    total += n;
                }
                if (total > 256 || total > end - stream.position()
                    || (kind ? !stream.skip(total) : !dc[table].load(stream, lengths, total)))
                    return false;
            } else {
                const unsigned bytes = 1 + kind;
                if (end - stream.position() < 64 * bytes)
                    return false;
                const int first = kind ? stream.word() : stream.byte();
                if (first <= 0 || !stream.skip(63 * bytes))
                    return false;
                quant[table] = first;
            }
        }
        return true;
    }

    struct ScanComponent {
        unsigned index, table, h, v;
    };

    bool scan(unsigned size, const ImageTarget (&targets)[2], int& nextMarker) {
        const int n = stream.byte();
        if (n < 1 || unsigned(n) > count || size != 4u + 2u * n)
            return false;
        ScanComponent order[3];
        unsigned mask = 0;
        for (int i = 0; i < n; ++i) {
            const int id = stream.byte(), tables = stream.byte();
            const unsigned index = componentIndex(id, count);
            if (index == count || (mask & (1u << index)) || tables < 0 || (tables >> 4) >= 4 || (tables & 15) >= 4)
                return false;
            mask |= 1u << index;
            const auto& c = components[index];
            order[i] = {index, unsigned(tables >> 4), n > 1 ? c.h : 1, n > 1 ? c.v : 1};
        }
        const int ss = stream.byte(), se = stream.byte(), approx = stream.byte();
        if (ss < 0 || se < ss || se >= 64 || approx < 0 || (approx & 15) > 13 || (approx >> 4) > 13
            || (ss == 0 ? se != 0 : n != 1))
            return false;
        if (!targets[0].pixels && !targets[1].pixels)
            return true;
        if (ss || (approx >> 4)) {
            nextMarker = stream.skipScan();
            return nextMarker > 0;
        }
        if (mask & complete)
            return false;
        unsigned blocksPerMcu = 0;
        for (int i = 0; i < n; ++i) {
            const auto [index, table, hs, vs] = order[i];
            const auto& c = components[index];
            if (!dc[table].ready || !quant[c.quant])
                return false;
            blocksPerMcu += hs * vs;
            for (unsigned t = 0; t < 2; ++t) {
                const auto target = targets[t];
                if (!target.pixels)
                    continue;
                const Crop crop = aspectFill(w, h, target.aspectW, target.aspectH);
                projections[index][t].reset(target,
                    DcAxis::make(crop.x, crop.w, target.edge, c.h, maxH, c.cols),
                    DcAxis::make(crop.y, crop.h, target.edge, c.v, maxV, c.rows));
            }
        }
        if (blocksPerMcu > D_MAX_BLOCKS_IN_MCU || !scanRows(order, n, approx & 15))
            return false;
        for (int i = 0; i < n; ++i)
            for (const auto& projection : projections[order[i].index])
                if (projection.next != projection.target.edge)
                    return false;

        nextMarker = stream.marker();
        if (nextMarker <= 0 || nextMarker == Soi || (nextMarker >= Rst0 && nextMarker <= Rst7))
            return false;
        complete |= mask;
        return true;
    }

    bool scanRows(const ScanComponent* order, int n, unsigned al) {
        const auto& first = components[order[0].index];
        const unsigned width = n == 1 ? first.cols : ceilDiv(w, 8 * maxH);
        const unsigned height = n == 1 ? first.rows : ceilDiv(h, 8 * maxV);
        DcBits bits{stream};
        int predictor[3]{};
        unsigned untilRestart = restartInterval, restart = 0;
        const int quantum = 1 << al;
        for (unsigned y = 0; y < height; ++y) {
            if (!stream.input.alive())
                return false;
            for (unsigned x = 0; x < width; ++x) {
                if (restartInterval && !untilRestart) {
                    if (stream.marker() != Rst0 + int(restart))
                        return false;
                    bits.left = 0;
                    std::fill_n(predictor, 3, 0);
                    untilRestart = restartInterval;
                    restart = (restart + 1) % 8;
                }
                for (int i = 0; i < n; ++i) {
                    const auto [index, table, hs, vs] = order[i];
                    const auto& c = components[index];
                    for (unsigned v = 0; v < vs; ++v) {
                        for (unsigned u = 0; u < hs; ++u) {
                            const int category = dc[table].category(bits);
                            int delta;
                            if (category < 0 || !bits.difference(category, delta))
                                return false;
                            predictor[index] += delta;
                            // The first scan transmits the floor of DC / quantum.
                            const int dcValue = predictor[index] * quantum + quantum / 2;
                            if (dcValue < -32768 || dcValue > 32767)
                                return false;
                            const unsigned bx = x * hs + u;
                            if (bx < c.cols) {
                                const int level = 128 + ((dcValue * quant[c.quant] + 4) >> 3);
                                blocks[index][v][bx] = std::clamp(level, 0, 255);
                            }
                        }
                    }
                }
                if (restartInterval)
                    --untilRestart;
            }
            for (int i = 0; i < n; ++i) {
                const auto [index, table, hs, vs] = order[i];
                for (unsigned v = 0; v < vs && y * vs + v < components[index].rows; ++v)
                    for (auto& projection : projections[index])
                        projection.write(y * vs + v, blocks[index][v], index);
            }
        }
        return true;
    }

    bool load(const ImageTarget (&targets)[2], bool allowSmall, bool& selected) {
        if (stream.marker() != Soi)
            return false;
        bool adobeRgb = false;
        for (int mark = stream.marker(); mark > 0 && mark != Eoi && mark != Soi
             && (mark < Rst0 || mark > Rst7);) {
            if (mark >= 0xc0 && mark <= 0xcf && mark != Sof2 && mark != Dht)
                return false; // Other JPEG processes belong to libjpeg.
            const int length = stream.word();
            if (length < 2 || unsigned(length - 2) > stream.input.range.size - stream.position())
                return false;
            const unsigned size = length - 2;
            const auto end = stream.position() + size;
            switch (mark) {
            case Sof2:
                if (!frame(size))
                    return false;
                break;
            case App14:
                if (size >= 12) {
                    unsigned char app[12];
                    for (auto& value : app) {
                        const int byte = stream.byte();
                        if (byte < 0)
                            return false;
                        value = byte;
                    }
                    adobeRgb |= std::memcmp(app, "Adobe", 5) == 0 && app[11] != 1;
                }
                if (!stream.skip(end - stream.position()))
                    return false;
                break;
            case Dht:
            case Dqt:
                if (!tables(end, mark == Dht))
                    return false;
                break;
            case Dri: {
                if (size != 2)
                    return false;
                const int interval = stream.word();
                if (interval < 0)
                    return false;
                restartInterval = interval;
                break;
            }
            case Sos:
                if (!selected) {
                    if (!count || (!allowSmall && count == 3 && (adobeRgb || components[0].id != 1
                            || components[1].id != 2 || components[2].id != 3)))
                        return false;
                    // Coefficient storage alone can exceed the full decoder's budget.
                    // In that case no libjpeg header allocations are needed.
                    std::size_t coefficients = 0;
                    for (unsigned i = 0; i < count; ++i) {
                        const auto& c = components[i];
                        coefficients += std::size_t(ceilDiv(c.cols, c.h) * c.h)
                            * (ceilDiv(c.rows, c.v) * c.v) * sizeof(JBLOCK);
                    }
                    if (!allowSmall && coefficients <= JpegScratchLimit)
                        return false;
                    selected = true;
                }
                if (size < 6 || !scan(size, targets, mark))
                    return false;
                if ((!targets[0].pixels && !targets[1].pixels) || complete == (1u << count) - 1)
                    return true;
                continue;
            default:
                if (!stream.skip(size))
                    return false;
                break;
            }
            mark = stream.marker();
        }
        return false;
    }
};

[[gnu::noinline]] bool decodeProgressive(Input& input, ImageTarget cover, ImageTarget backdrop,
    unsigned& peak, ProgressiveScratch& scratch, bool allowSmall, bool& selected, CoverDecodeInfo* info) {
    const ImageTarget targets[] = {cover, backdrop};
    for (auto dst : targets)
        if (dst.pixels && (!dst.edge || dst.edge > CoverSize || dst.pitch < 4 * dst.edge || !dst.aspectW || !dst.aspectH))
            return false;
    static_assert(sizeof(ProgressiveJpeg) <= sizeof(scratch.storage));
    static_assert(alignof(ProgressiveJpeg) <= alignof(ProgressiveScratch));
    const std::unique_ptr<ProgressiveJpeg, decltype(&std::destroy_at<ProgressiveJpeg>)> jpeg(
        std::construct_at(reinterpret_cast<ProgressiveJpeg*>(scratch.storage), input),
        &std::destroy_at<ProgressiveJpeg>);
    const bool loaded = jpeg->load(targets, allowSmall, selected);
    // The only additional scratch buffer is the horizontal projection line.
    peak = std::max(peak, unsigned(sizeof(scratch.storage) + CoverSize));
    if (!loaded)
        return false;
    for (auto dst : targets) {
        if (!dst.pixels)
            continue;
        for (unsigned y = 0; y < dst.edge; ++y) {
            if (!input.alive())
                return false;
            auto* out = dst.pixels + y * dst.pitch;
            for (unsigned x = 0; x < dst.edge; ++x, out += 4) {
                if (jpeg->count == 1) {
                    out[1] = out[2] = out[0];
                } else {
                    // BT.601 full-range (JFIF), fixed-point with nearest rounding.
                    const int luma = out[0], cb = int(out[1]) - 128, cr = int(out[2]) - 128;
                    out[0] = std::clamp(luma + ((91881 * cr + 32768) >> 16), 0, 255);
                    out[1] = std::clamp(luma + ((-22554 * cb - 46802 * cr + 32768) >> 16), 0, 255);
                    out[2] = std::clamp(luma + ((116130 * cb + 32768) >> 16), 0, 255);
                }
                out[3] = 255; // JPEG is opaque, so these channels are already premultiplied.
            }
        }
    }
    if (info)
        *info = {CoverFormat::ProgressiveDc, jpeg->w, jpeg->h, 8};
    return true;
}

struct JpegError {
    jpeg_error_mgr base{};
    std::jmp_buf jump;
};

struct JpegSource {
    jpeg_source_mgr base{};
    Input* input;
    unsigned char bytes[4096]{};
};

struct Jpeg {
    jpeg_decompress_struct decoder{};
    JpegError error{};
    JpegSource source;
    AllocationBudget budget{JpegScratchLimit};
    unsigned char* row = nullptr;
    bool dcFallback = false;

    explicit Jpeg(Input& input) : source{{}, &input} {}
};

void jpegFail(j_common_ptr decoder) {
    std::longjmp(reinterpret_cast<JpegError*>(decoder->err)->jump, 1);
}

void jpegSilence(j_common_ptr) {}
void jpegStart(j_decompress_ptr) {}
void jpegEnd(j_decompress_ptr) {}

boolean jpegFill(j_decompress_ptr decoder) {
    auto& source = *reinterpret_cast<JpegSource*>(decoder->src);
    const auto bytes = std::min<std::uint64_t>(sizeof(source.bytes), source.input->range.size - source.input->pos);
    if (!bytes || !source.input->read(source.bytes, bytes)) {
        ERREXIT(decoder, JERR_INPUT_EOF);
        return FALSE;
    }
    source.base.next_input_byte = source.bytes;
    source.base.bytes_in_buffer = bytes;
    return TRUE;
}

void jpegSkip(j_decompress_ptr decoder, long count) {
    auto& source = *reinterpret_cast<JpegSource*>(decoder->src);
    if (count <= 0)
        return;
    const auto buffered = source.base.bytes_in_buffer;
    if (static_cast<unsigned long>(count) <= buffered) {
        source.base.next_input_byte += count;
        source.base.bytes_in_buffer -= count;
    } else {
        const auto skip = static_cast<unsigned long>(count) - buffered;
        if (!source.input->alive() || skip > source.input->range.size - source.input->pos) {
            ERREXIT(decoder, JERR_INPUT_EOF);
            return;
        }
        source.input->pos += skip;
        source.base.next_input_byte = source.bytes;
        source.base.bytes_in_buffer = 0;
    }
}

// Context state lives in the caller, outside this setjmp scope.
bool jpegLoad(Jpeg& state, ImageTarget cover, ImageTarget backdrop, CoverDecodeInfo* info) {
    auto& jpeg = state.decoder;
    jpeg.err = jpeg_std_error(&state.error.base);
    state.error.base.error_exit = jpegFail;
    state.error.base.output_message = jpegSilence;
    jpeg.client_data = &state.budget;
    if (setjmp(state.error.jump) != 0) {
        state.dcFallback = state.dcFallback && (state.budget.failed
            || jpeg.err->msg_code == JERR_NO_BACKING_STORE || jpeg.err->msg_code == JERR_OUT_OF_MEMORY);
        return false;
    }

    jpeg_create_decompress(&jpeg);
    jpeg.mem->max_memory_to_use = JpegScratchLimit;
    state.source.base = {nullptr, 0, jpegStart, jpegFill, jpegSkip, jpeg_resync_to_restart, jpegEnd};
    jpeg.src = &state.source.base;
    if (jpeg_read_header(&jpeg, TRUE) != JPEG_HEADER_OK || !acceptable(jpeg.image_width, jpeg.image_height)
        || (jpeg.num_components != 1 && jpeg.num_components != 3))
        return false;
    if (info)
        *info = {CoverFormat::Jpeg, jpeg.image_width, jpeg.image_height};
    if (!cover.pixels && !backdrop.pixels)
        return true;

    state.dcFallback = jpeg.progressive_mode && !jpeg.arith_code && jpeg.data_precision == 8
        && (jpeg.jpeg_color_space == JCS_GRAYSCALE || jpeg.jpeg_color_space == JCS_YCbCr);
    if (state.dcFallback) {
        std::size_t bytes = state.budget.used;
        for (int i = 0; i < jpeg.num_components; ++i) {
            const auto& c = jpeg.comp_info[i];
            const unsigned cols = ceilDiv(c.width_in_blocks, c.h_samp_factor) * c.h_samp_factor;
            const unsigned rows = ceilDiv(c.height_in_blocks, c.v_samp_factor) * c.v_samp_factor;
            bytes += std::size_t(cols) * rows * sizeof(JBLOCK);
        }
        if (bytes > JpegScratchLimit)
            return false;
    }

    jpeg.scale_num = 1;
    jpeg.scale_denom = 1;
    const unsigned edge = std::min(jpeg.image_width, jpeg.image_height);
    while (jpeg.scale_denom < 8 && ceilDiv(edge, 2 * jpeg.scale_denom) >= std::max(cover.edge, backdrop.edge))
        jpeg.scale_denom *= 2;
    if (info)
        info->scaleDenom = jpeg.scale_denom;
    jpeg.out_color_space = JCS_EXT_RGBA;
    jpeg.do_fancy_upsampling = FALSE;
    if (!jpeg_start_decompress(&jpeg) || jpeg.output_components != 4
        || !acceptable(jpeg.output_width, jpeg.output_height))
        return false;

    state.row = static_cast<unsigned char*>(state.budget.allocate(jpeg.output_width * 4));
    if (!state.row)
        return false;
    state.dcFallback = false;
    Projection art(cover, jpeg.output_width, jpeg.output_height);
    Projection bg(backdrop, jpeg.output_width, jpeg.output_height);
    while (jpeg.output_scanline < jpeg.output_height) {
        const unsigned source = jpeg.output_scanline;
        JSAMPROW row = state.row;
        if (!state.source.input->alive() || jpeg_read_scanlines(&jpeg, &row, 1) != 1)
            return false;
        art.write(source, row);
        bg.write(source, row);
    }
    return art.next == cover.edge && bg.next == backdrop.edge
        && jpeg_finish_decompress(&jpeg) != FALSE && !state.error.base.num_warnings;
}

[[gnu::noinline]] bool decodeJpeg(Input& input, ImageTarget cover, ImageTarget backdrop,
                               unsigned& peak, bool& fallback, bool& oom, CoverDecodeInfo* info) {
    Jpeg state(input);
    const bool ok = jpegLoad(state, cover, backdrop, info);
    state.budget.release(state.row);
    jpeg_destroy_decompress(&state.decoder);
    peak = std::max(peak, static_cast<unsigned>(state.budget.peak));
    fallback = state.dcFallback;
    oom = state.budget.failed || state.error.base.msg_code == JERR_OUT_OF_MEMORY
        || state.error.base.msg_code == JERR_NO_BACKING_STORE;
    return ok;
}

void* pngAllocate(png_structp png, png_alloc_size_t bytes) {
    return static_cast<AllocationBudget*>(png_get_mem_ptr(png))->allocate(bytes);
}

void pngRelease(png_structp png, void* ptr) {
    static_cast<AllocationBudget*>(png_get_mem_ptr(png))->release(ptr);
}

void pngSilence(png_structp, png_const_charp) {}
void pngFail(png_structp png, png_const_charp) { png_longjmp(png, 1); }

struct Png {
    static constexpr unsigned ReadBytes = 16 * 1024;
    Input& input;
    unsigned char* cache;
    unsigned next = 0, end = 0;
    AllocationBudget budget{PngScratchLimit};
    png_structp decoder = nullptr;
    png_infop info = nullptr;
    unsigned char* row = nullptr;
};

void pngRead(png_structp png, png_bytep dst, png_size_t bytes) {
    auto& state = *static_cast<Png*>(png_get_io_ptr(png));
    while (bytes && state.input.alive()) {
        if (state.next == state.end) {
            if (bytes >= Png::ReadBytes) {
                if (state.input.read(dst, bytes))
                    return;
                break;
            }
            const auto count = std::min<std::uint64_t>(Png::ReadBytes, state.input.range.size - state.input.pos);
            if (!count || !state.input.read(state.cache, count))
                break;
            state.next = 0;
            state.end = count;
        }
        const auto count = std::min<png_size_t>(bytes, state.end - state.next);
        std::memcpy(dst, state.cache + state.next, count);
        state.next += count;
        dst += count;
        bytes -= count;
    }
    if (bytes)
        png_error(png, "cover range ended");
}

bool pngLoad(Png& state, ImageTarget cover, ImageTarget backdrop, CoverDecodeInfo* info) {
    png_structp png = state.decoder;
    if (setjmp(png_jmpbuf(png)) != 0)
        return false;
    state.info = png_create_info_struct(png);
    if (!state.info)
        return false;
    png_set_user_limits(png, ImageLimit, ImageLimit);
    png_set_chunk_malloc_max(png, 64 * 1024);
    png_set_chunk_cache_max(png, 32);
    png_set_read_fn(png, &state, pngRead);
    png_read_info(png, state.info);

    const unsigned w = png_get_image_width(png, state.info), h = png_get_image_height(png, state.info);
    if (!acceptable(w, h))
        return false;
    if (info)
        *info = {CoverFormat::Png, w, h};
    const bool interlaced = png_get_interlace_type(png, state.info) != PNG_INTERLACE_NONE;
    const int channels = png_get_color_type(png, state.info);
    const int depth = png_get_bit_depth(png, state.info);
    const bool transparent = png_get_valid(png, state.info, PNG_INFO_tRNS) != 0;
    if (depth == 16)
        png_set_strip_16(png);
    if (channels == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png);
    if (channels == PNG_COLOR_TYPE_GRAY && depth < 8)
        png_set_expand_gray_1_2_4_to_8(png);
    if (transparent)
        png_set_tRNS_to_alpha(png);
    if (channels == PNG_COLOR_TYPE_GRAY || channels == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    if (!(channels & PNG_COLOR_MASK_ALPHA) && !transparent)
        png_set_add_alpha(png, 255, PNG_FILLER_AFTER);
    const int passes = png_set_interlace_handling(png);
    png_read_update_info(png, state.info);
    if (png_get_rowbytes(png, state.info) != w * 4)
        return false;
    if (!cover.pixels && !backdrop.pixels)
        return true;

    state.row = static_cast<unsigned char*>(state.budget.allocate(w * 4));
    if (!state.row)
        return false;
    for (int pass = 0; pass < passes; ++pass) {
        // Adam7 combines each real row into scratch. Only project columns
        // carried by this pass, so a full interlace image is never needed.
        std::memset(state.row, 0, w * 4);
        Projection art(cover, w, h), bg(backdrop, w, h);
        for (unsigned y = 0; y < h; ++y) {
            if (!state.input.alive())
                return false;
            png_read_row(png, state.row, nullptr);
            art.write(y, state.row, interlaced ? pass : -1);
            bg.write(y, state.row, interlaced ? pass : -1);
        }
    }
    png_read_end(png, nullptr);
    return true;
}

} // namespace

extern "C" void* __wrap_jpeg_get_small(j_common_ptr jpeg, std::size_t bytes) {
    return static_cast<AllocationBudget*>(jpeg->client_data)->allocate(bytes);
}

extern "C" void* __wrap_jpeg_get_large(j_common_ptr jpeg, std::size_t bytes) {
    return __wrap_jpeg_get_small(jpeg, bytes);
}

extern "C" void __wrap_jpeg_free_small(j_common_ptr jpeg, void* pointer, std::size_t) {
    static_cast<AllocationBudget*>(jpeg->client_data)->release(pointer);
}

extern "C" void __wrap_jpeg_free_large(j_common_ptr jpeg, void* pointer, std::size_t bytes) {
    __wrap_jpeg_free_small(jpeg, pointer, bytes);
}

CoverStatus decodeCover(Reader file, Span range, ImageTarget cover, ImageTarget backdrop,
    const Generation& latest, std::uint64_t generation, unsigned& decoderPeak, ProgressiveScratch& scratch,
    CoverDecodeInfo* info) {
    if (!latest.current(generation))
        return CoverStatus::Cancel;
    if (range.size < 8 || range.size > CoverInputLimit
        || !Span{0, file.size}.contains(range.offset, range.size))
        return CoverStatus::Parse;
    Input input{file, range, latest, generation};
    unsigned char signature[8];
    if (!input.read(signature, sizeof(signature)))
        return input.alive() ? CoverStatus::Open : CoverStatus::Cancel;
    input.pos = 0;

    bool ok = false, oom = false;
    if (signature[0] == 0xff && signature[1] == 0xd8) {
        bool selected = false;
        ok = decodeProgressive(input, cover, backdrop, decoderPeak, scratch, false, selected, info);
        if (!selected && input.alive()) {
            bool fallback = false;
            input.pos = 0;
            ok = decodeJpeg(input, cover, backdrop, decoderPeak, fallback, oom, info);
            if (!ok && fallback && input.alive()) {
                input.pos = 0;
                ok = decodeProgressive(input, cover, backdrop, decoderPeak, scratch, true, selected, info);
            }
        }
    } else if (png_sig_cmp(signature, 0, sizeof(signature)) == 0) {
        // The PNG decoder and progressive JPEG never use the workspace together.
        static_assert(Png::ReadBytes <= sizeof(scratch.storage));
        Png state{input, scratch.storage};
        state.decoder = png_create_read_struct_2(PNG_LIBPNG_VER_STRING, nullptr, pngFail, pngSilence,
            &state.budget, pngAllocate, pngRelease);
        if (!state.decoder)
            return state.budget.failed ? CoverStatus::Oom : CoverStatus::Decode;
        ok = pngLoad(state, cover, backdrop, info);
        state.budget.release(state.row);
        png_destroy_read_struct(&state.decoder, &state.info, nullptr);
        decoderPeak = std::max(decoderPeak, Png::ReadBytes + static_cast<unsigned>(state.budget.peak));
        oom = state.budget.failed;
    } else {
        return CoverStatus::Parse;
    }
    return !input.alive() ? CoverStatus::Cancel : ok ? CoverStatus::Ok
        : oom ? CoverStatus::Oom : CoverStatus::Decode;
}

} // namespace stage1
