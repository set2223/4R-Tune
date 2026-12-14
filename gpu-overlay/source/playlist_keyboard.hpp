#pragma once

#include "playlist_format.hpp"

namespace stage1 {

inline constexpr unsigned KeyboardColumns = 10;
inline constexpr std::u32string_view keyboardKeys(bool russian, bool capital) {
    if (russian)
        return capital ? U"ЙЦУКЕНГШЩЗХЪФЫВАПРОЛДЖЭЯЧСМИТЬБЮЁ1234567890"
                       : U"йцукенгшщзхъфывапролджэячсмитьбюё1234567890";
    return capital ? U"QWERTYUIOPASDFGHJKLZXCVBNM1234567890"
                   : U"qwertyuiopasdfghjklzxcvbnm1234567890";
}

inline unsigned encodeKey(char32_t code, char (&out)[3]) {
    if (code < 128) {
        out[0] = static_cast<char>(code);
        out[1] = 0;
        return 1;
    }
    out[0] = static_cast<char>(0xc0 | (code >> 6));
    out[1] = static_cast<char>(0x80 | (code & 0x3f));
    out[2] = 0;
    return 2;
}

inline void appendKey(PlaylistName& name, char32_t code) {
    char text[3]{};
    const unsigned length = encodeKey(code, text);
    const size_t size = std::strlen(name.data());
    if (size + length < name.size())
        std::memcpy(name.data() + size, text, length + 1);
}

} // namespace stage1
