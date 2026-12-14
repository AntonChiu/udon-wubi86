#pragma once

#include "wubi/dict_format.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace wubi {

struct EncodeResult {
    bool ok = false;
    std::string code;
    std::string error;
    std::vector<std::string> char_stems;
};

bool utf8_to_u32(std::string_view utf8, std::vector<char32_t>& out);
std::string u32_to_utf8(char32_t cp);
std::string trim_ascii_ws(std::string_view s);

EncodeResult encode_phrase_86(const BinaryDict& dict, std::string_view utf8_phrase);

} // namespace wubi
