#include "wubi/encoder.hpp"

#include <cctype>

namespace wubi {

bool utf8_to_u32(std::string_view utf8, std::vector<char32_t>& out) {
    out.clear();
    const size_t n = utf8.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        char32_t cp = 0;
        size_t extra = 0;
        if (b0 < 0x80u) {
            cp = b0;
            extra = 0;
        } else if ((b0 & 0xE0u) == 0xC0u) {
            cp = b0 & 0x1Fu;
            extra = 1;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            cp = b0 & 0x0Fu;
            extra = 2;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            cp = b0 & 0x07u;
            extra = 3;
        } else {
            return false;
        }
        if (i + extra >= n) {
            return false;
        }
        for (size_t j = 1; j <= extra; ++j) {
            const unsigned char bx = static_cast<unsigned char>(utf8[i + j]);
            if ((bx & 0xC0u) != 0x80u) {
                return false;
            }
            cp = (cp << 6) | (bx & 0x3Fu);
        }
        if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            return false;
        }
        out.push_back(cp);
        i += 1 + extra;
    }
    return true;
}

std::string u32_to_utf8(char32_t cp) {
    std::string out;
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    return out;
}

std::string trim_ascii_ws(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return std::string(s.substr(start, end - start));
}

namespace {

bool is_whitespace_cp(char32_t cp) noexcept {
    return cp == U' ' || cp == U'\t' || cp == U'\r' || cp == U'\n' || cp == U'\u3000';
}

std::string first2(std::string_view stem) {
    if (stem.size() >= 2) {
        return std::string(stem.substr(0, 2));
    }
    std::string out(2, stem[0]);
    return out;
}

} // namespace

EncodeResult encode_phrase_86(const BinaryDict& dict, std::string_view utf8_phrase) {
    EncodeResult res;
    if (!dict.is_loaded()) {
        res.error = "词库尚未加载";
        return res;
    }

    std::vector<char32_t> raw_cps;
    if (!utf8_to_u32(utf8_phrase, raw_cps)) {
        res.error = "无效的 UTF-8 文本";
        return res;
    }

    std::vector<char32_t> cps;
    cps.reserve(raw_cps.size());
    for (char32_t cp : raw_cps) {
        if (!is_whitespace_cp(cp)) {
            cps.push_back(cp);
        }
    }

    if (cps.empty()) {
        res.error = "词组不能为空";
        return res;
    }

    res.char_stems.reserve(cps.size());
    for (char32_t cp : cps) {
        auto stem = dict.lookup_stem(cp);
        if (!stem.has_value() || stem->empty()) {
            res.error = "未知字符: " + u32_to_utf8(cp);
            return res;
        }
        res.char_stems.emplace_back(*stem);
    }

    const size_t n = res.char_stems.size();
    if (n == 1) {
        res.code = res.char_stems[0];
    } else if (n == 2) {
        res.code = first2(res.char_stems[0]) + first2(res.char_stems[1]);
    } else if (n == 3) {
        res.code.push_back(res.char_stems[0][0]);
        res.code.push_back(res.char_stems[1][0]);
        res.code += first2(res.char_stems[2]);
    } else {
        res.code.push_back(res.char_stems[0][0]);
        res.code.push_back(res.char_stems[1][0]);
        res.code.push_back(res.char_stems[2][0]);
        res.code.push_back(res.char_stems[n - 1][0]);
    }

    res.ok = true;
    return res;
}

} // namespace wubi
