#pragma once

#include <cstdint>
#include <string_view>

namespace stage1 {

struct Codepoint {
    std::uint32_t codepoint;
    std::size_t next;
};

constexpr Codepoint utf8Next(std::string_view text, std::size_t offset) {
    if (offset >= text.size())
        return {0, text.size()};
    const auto lead = static_cast<unsigned char>(text[offset]);
    if (lead < 0x80)
        return {lead, offset + 1};
    const unsigned length = lead < 0xc2 ? 0 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : lead < 0xf5 ? 4 : 0;
    const Codepoint invalid{0xfffd, offset + 1};
    if (!length || text.size() - offset < length)
        return invalid;

    std::uint32_t code = lead & (0x7f >> length);
    for (unsigned i = 1; i < length; ++i) {
        const auto byte = static_cast<unsigned char>(text[offset + i]);
        if ((byte & 0xc0) != 0x80)
            return invalid;
        code = (code << 6) | (byte & 0x3f);
    }
    const std::uint32_t minimum[] = {0, 0, 0x80, 0x800, 0x10000};
    if (code < minimum[length] || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
        return invalid;
    return {code, offset + length};
}

} // namespace stage1
