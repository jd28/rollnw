#pragma once

#include <nowide/utf/utf.hpp>

#include <string_view>

namespace nw::string {

/// Strict UTF-8 byte validation, without allocation. Empty input, NUL and
/// Unicode noncharacters are valid; caller-specific content rules are separate.
inline bool valid_utf8(std::string_view str) noexcept
{
    for (auto it = str.begin(); it != str.end();) {
        if (!nowide::utf::is_valid_codepoint(nowide::utf::utf_traits<char>::decode(it, str.end()))) {
            return false;
        }
    }
    return true;
}

} // namespace nw::string
