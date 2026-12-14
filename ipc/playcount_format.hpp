#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace tune::counts {

inline constexpr std::string_view Device = "sdmc:";
inline constexpr size_t PathBytes = 256; // Without the device prefix, including NUL.
inline constexpr size_t RecordLimit = 256;
inline constexpr size_t LineBytes = 20 + 1 + 20 + 1 + Device.size() + PathBytes - 1;
inline constexpr size_t FileBytes = (LineBytes + 1) * RecordLimit;

inline bool ValidUtf8(std::string_view text) {
    for (size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i++]);
        if (first < 0x80) {
            if (first < 0x20 || first == 0x7f) {
                return false;
            }
            continue;
        }
        if (first < 0xc2 || first > 0xf4) {
            return false;
        }
        const unsigned n = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (text.size() - i < n) {
            return false;
        }
        const auto second = static_cast<unsigned char>(text[i]);
        if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
            (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90)) {
            return false;
        }
        for (unsigned k = 0; k < n; ++k) {
            if ((static_cast<unsigned char>(text[i++]) & 0xc0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}

inline bool ValidPath(std::string_view path) {
    if (path.size() < 2 || path.size() >= PathBytes || path.front() != '/' || path.back() == '/' ||
        path.find_first_of("\\:*?\"<>|") != path.npos || !ValidUtf8(path)) {
        return false;
    }
    path.remove_prefix(1);
    while (!path.empty()) {
        const auto end = path.find('/');
        const auto component = path.substr(0, end);
        if (component.empty() || component == "." || component == "..") {
            return false;
        }
        path.remove_prefix(end == path.npos ? path.size() : end + 1);
    }
    return true;
}

struct Rank {
    uint64_t count{}, sequence{};
};

constexpr bool Higher(Rank a, Rank b) {
    return a.count > b.count || (a.count == b.count && a.sequence > b.sequence);
}

struct Row {
    Rank rank;
    std::string_view path; // SD-absolute path with the device prefix removed.
};

inline bool Positive(std::string_view field, uint64_t& result) {
    uint64_t value = 0;
    if (field.empty() || field.size() > 20) {
        return false;
    }
    for (const unsigned char c : field) {
        if (c < '0' || c > '9' || value > (UINT64_MAX - (c - '0')) / 10) {
            return false;
        }
        value = value * 10 + (c - '0');
    }
    result = value;
    return value != 0;
}

inline bool Decode(std::string_view line, Row& out) {
    const auto first = line.find('\t');
    if (first == line.npos || !Positive(line.substr(0, first), out.rank.count)) {
        return false;
    }
    line.remove_prefix(first + 1);
    const auto second = line.find('\t');
    if (second == line.npos || !Positive(line.substr(0, second), out.rank.sequence)) {
        return false;
    }
    line.remove_prefix(second + 1);
    if (!line.starts_with(Device)) {
        return false;
    }
    line.remove_prefix(Device.size());
    out.path = line;
    return ValidPath(line);
}

// Stream bounded LF-terminated lines. Returned string_views last until Next.
class Lines {
public:
    using Read = bool (*)(void*, uint64_t, void*, size_t);

    Lines(void* file, uint64_t bytes, Read read)
        : file_(file), bytes_(bytes > FileBytes ? FileBytes : bytes), read_(read) {}

    bool Next(Row& row) {
        while (offset_ < bytes_ || cursor_ < used_) {
            if (cursor_ == used_) {
                const auto left = bytes_ - offset_;
                used_ = left < block_.size() ? static_cast<size_t>(left) : block_.size();
                if (!read_(file_, offset_, block_.data(), used_)) {
                    failed_ = true;
                    return false;
                }
                offset_ += used_;
                cursor_ = 0;
            }
            const char c = block_[cursor_++];
            if (c == '\n') {
                const bool valid = length_ <= LineBytes && Decode({line_.data(), length_}, row);
                length_ = 0;
                if (valid) {
                    return true;
                }
            } else if (length_ < line_.size()) {
                line_[length_++] = c;
            }
        }
        return false;
    }

    bool Failed() const { return failed_; }

private:
    void* file_;
    uint64_t bytes_, offset_{};
    Read read_;
    size_t cursor_{}, used_{}, length_{};
    bool failed_{};
    std::array<char, 1024> block_;
    std::array<char, LineBytes + 1> line_;
};

}
