#include "wubi/aux_dict.hpp"

#include "wubi/encoder.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace wubi {

namespace {

void strip_utf8_bom(std::string& text) {
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
}

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool is_lower_alpha(std::string_view s) noexcept {
    if (s.empty()) {
        return false;
    }
    for (unsigned char c : s) {
        if (c < 'a' || c > 'z') {
            return false;
        }
    }
    return true;
}

bool decode_first_utf8_cp(std::string_view utf8, char32_t& out_cp) noexcept {
    if (utf8.empty()) {
        return false;
    }
    const size_t n = utf8.size();
    const unsigned char b0 = static_cast<unsigned char>(utf8[0]);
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
    if (extra >= n) {
        return false;
    }
    for (size_t j = 1; j <= extra; ++j) {
        const unsigned char bx = static_cast<unsigned char>(utf8[j]);
        if ((bx & 0xC0u) != 0x80u) {
            return false;
        }
        cp = (cp << 6) | (bx & 0x3Fu);
    }
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        return false;
    }
    out_cp = cp;
    return true;
}

std::string build_wubi_hint(std::string_view utf8_char, const BinaryDict& dict) {
    if (!dict.is_loaded()) {
        return {};
    }
    char32_t cp = 0;
    if (!decode_first_utf8_cp(utf8_char, cp)) {
        return {};
    }
    const auto stem = dict.lookup_stem(cp);
    if (!stem.has_value() || stem->empty()) {
        return {};
    }
    std::string hint;
    hint.reserve(stem->size() + 2);
    hint.push_back('[');
    hint.append(*stem);
    hint.push_back(']');
    return hint;
}

std::string map_emoji_section_title(std::string_view raw) {
    if (raw == "Top Popular") return "热门";
    if (raw == "Expressions & Emotions") return "表情";
    if (raw == "Gestures & People") return "手势";
    if (raw == "Hearts & Celebration") return "爱心";
    if (raw == "Work, Dev & Tech") return "办公";
    if (raw == "Symbols & Signs") return "符号";
    if (raw == "Food & Drinks") return "美食";
    if (raw == "Animals & Nature") return "动物";
    if (raw == "Weather, Travel & Places") return "天气";
    return std::string(raw);
}

bool read_file_utf8(const std::filesystem::path& path, std::string& content, std::string* error, const char* label) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error) {
            *error = std::string("无法打开") + label + "文件: " + path.string();
        }
        return false;
    }
    content.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    strip_utf8_bom(content);
    return true;
}

} // namespace

bool AuxDict::load_pinyin(const std::filesystem::path& path, std::string* error) {
    pinyin_entries_.clear();
    pinyin_index_.clear();

    std::string content;
    if (!read_file_utf8(path, content, error, "拼音反查词库")) {
        return false;
    }

    std::unordered_map<std::string, size_t> temp_index;
    std::istringstream iss(content);
    std::string raw_line;
    while (std::getline(iss, raw_line)) {
        std::string line = trim_ascii_ws(raw_line);
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const size_t tab_pos = line.find('\t');
        if (tab_pos == std::string::npos) {
            continue;
        }

        std::string py = to_lower_ascii(trim_ascii_ws(std::string_view(line).substr(0, tab_pos)));
        if (!is_lower_alpha(py)) {
            continue;
        }

        std::string_view rhs = std::string_view(line).substr(tab_pos + 1);
        std::vector<std::string> parsed_chars;
        size_t pos = 0;
        while (pos <= rhs.size()) {
            const size_t comma = rhs.find(',', pos);
            const size_t len = (comma == std::string_view::npos) ? (rhs.size() - pos) : (comma - pos);
            std::string ch = trim_ascii_ws(rhs.substr(pos, len));
            if (!ch.empty()) {
                parsed_chars.push_back(std::move(ch));
            }
            if (comma == std::string_view::npos) {
                break;
            }
            pos = comma + 1;
        }
        if (parsed_chars.empty()) {
            continue;
        }

        auto it = temp_index.find(py);
        if (it == temp_index.end()) {
            temp_index.emplace(py, pinyin_entries_.size());
            PinyinEntry entry;
            entry.pinyin = std::move(py);
            entry.chars = std::move(parsed_chars);
            pinyin_entries_.push_back(std::move(entry));
        } else {
            auto& dst = pinyin_entries_[it->second].chars;
            std::unordered_set<std::string> existing(dst.begin(), dst.end());
            for (auto& ch : parsed_chars) {
                if (existing.insert(ch).second) {
                    dst.push_back(std::move(ch));
                }
            }
        }
    }

    std::sort(pinyin_entries_.begin(), pinyin_entries_.end(),
              [](const PinyinEntry& a, const PinyinEntry& b) { return a.pinyin < b.pinyin; });
    pinyin_index_.reserve(pinyin_entries_.size());
    for (size_t i = 0; i < pinyin_entries_.size(); ++i) {
        pinyin_index_.emplace(pinyin_entries_[i].pinyin, i);
    }

    return true;
}

bool AuxDict::load_emoji(const std::filesystem::path& path, std::string* error) {
    emoji_entries_.clear();
    emoji_categories_.clear();

    std::string content;
    if (!read_file_utf8(path, content, error, "Emoji 词库")) {
        return false;
    }

    size_t current_cat = 0;
    std::istringstream iss(content);
    std::string raw_line;
    while (std::getline(iss, raw_line)) {
        std::string line = trim_ascii_ws(raw_line);
        if (line.empty()) {
            continue;
        }
        if (line[0] == '#') {
            if (line.rfind("# ===", 0) == 0 && line.size() > 8) {
                const size_t end_eq = line.rfind("===");
                if (end_eq != std::string::npos && end_eq > 5) {
                    const std::string raw_sec = trim_ascii_ws(std::string_view(line).substr(5, end_eq - 5));
                    if (!raw_sec.empty()) {
                        const std::string cat_label = map_emoji_section_title(raw_sec);
                        auto it = std::find(emoji_categories_.begin(), emoji_categories_.end(), cat_label);
                        if (it != emoji_categories_.end()) {
                            current_cat = static_cast<size_t>(it - emoji_categories_.begin());
                        } else {
                            current_cat = emoji_categories_.size();
                            emoji_categories_.push_back(cat_label);
                        }
                    }
                }
            }
            continue;
        }

        const size_t tab1 = line.find('\t');
        if (tab1 == std::string::npos) {
            continue;
        }
        const size_t tab2 = line.find('\t', tab1 + 1);
        if (tab2 == std::string::npos) {
            continue;
        }

        std::string emoji = trim_ascii_ws(std::string_view(line).substr(0, tab1));
        std::string label = trim_ascii_ws(std::string_view(line).substr(tab1 + 1, tab2 - tab1 - 1));
        std::string_view kw_csv = std::string_view(line).substr(tab2 + 1);
        if (emoji.empty()) {
            continue;
        }

        if (emoji_categories_.empty()) {
            emoji_categories_.push_back("热门");
            current_cat = 0;
        }

        EmojiEntry entry;
        entry.emoji = std::move(emoji);
        entry.label = std::move(label);
        entry.category = current_cat;

        size_t pos = 0;
        while (pos <= kw_csv.size()) {
            const size_t comma = kw_csv.find(',', pos);
            const size_t len = (comma == std::string_view::npos) ? (kw_csv.size() - pos) : (comma - pos);
            std::string kw = to_lower_ascii(trim_ascii_ws(kw_csv.substr(pos, len)));
            if (!kw.empty()) {
                entry.keywords.push_back(std::move(kw));
            }
            if (comma == std::string_view::npos) {
                break;
            }
            pos = comma + 1;
        }

        emoji_entries_.push_back(std::move(entry));
    }

    return true;
}

std::vector<AuxHit> AuxDict::lookup_pinyin(std::string_view query, const BinaryDict& dict, size_t max_results) const {
    std::vector<AuxHit> out;
    if (max_results == 0 || pinyin_entries_.empty()) {
        return out;
    }

    const std::string norm = to_lower_ascii(trim_ascii_ws(query));
    if (!is_lower_alpha(norm)) {
        return out;
    }

    out.reserve(max_results);
    std::unordered_set<std::string_view> seen;
    seen.reserve(max_results * 2);

    auto push_char = [&](std::string_view ch, uint32_t weight) {
        if (out.size() >= max_results) {
            return;
        }
        if (!seen.insert(ch).second) {
            return;
        }
        AuxHit hit;
        hit.text = std::string(ch);
        hit.hint = build_wubi_hint(ch, dict);
        hit.weight = weight;
        out.push_back(std::move(hit));
    };

    // 1. Exact syllable match first
    if (const auto exact_it = pinyin_index_.find(norm); exact_it != pinyin_index_.end()) {
        const auto& chars = pinyin_entries_[exact_it->second].chars;
        for (size_t i = 0; i < chars.size() && out.size() < max_results; ++i) {
            const uint32_t weight = static_cast<uint32_t>(1000000u - std::min<size_t>(out.size(), 999999u));
            push_char(chars[i], weight);
        }
    }

    if (out.size() >= max_results) {
        return out;
    }

    // 2. Prefix syllable matches (round-robin across matching syllables so top frequent chars from each syllable surface first)
    auto lb = std::lower_bound(
        pinyin_entries_.begin(),
        pinyin_entries_.end(),
        norm,
        [](const PinyinEntry& entry, const std::string& prefix) { return entry.pinyin < prefix; });

    std::vector<const PinyinEntry*> prefix_entries;
    for (auto it = lb; it != pinyin_entries_.end(); ++it) {
        if (!it->pinyin.starts_with(norm)) {
            break;
        }
        if (it->pinyin != norm) {
            prefix_entries.push_back(&(*it));
        }
    }

    size_t rank = 0;
    while (out.size() < max_results && !prefix_entries.empty()) {
        bool any_remaining = false;
        for (const PinyinEntry* entry : prefix_entries) {
            if (rank < entry->chars.size()) {
                any_remaining = true;
                const uint32_t weight = static_cast<uint32_t>(100000u - std::min<size_t>(out.size(), 99999u));
                push_char(entry->chars[rank], weight);
                if (out.size() >= max_results) {
                    break;
                }
            }
        }
        if (!any_remaining) {
            break;
        }
        ++rank;
    }

    return out;
}

std::vector<AuxHit> AuxDict::lookup_emoji(std::string_view query, size_t max_results) const {
    std::vector<AuxHit> out;
    if (max_results == 0 || emoji_entries_.empty()) {
        return out;
    }

    const std::string norm = to_lower_ascii(trim_ascii_ws(query));
    out.reserve(std::min(max_results, emoji_entries_.size()));

    if (norm.empty()) {
        const size_t count = std::min(max_results, emoji_entries_.size());
        for (size_t i = 0; i < count; ++i) {
            AuxHit hit;
            hit.text = emoji_entries_[i].emoji;
            hit.hint = emoji_entries_[i].label;
            hit.weight = static_cast<uint32_t>(count - i);
            out.push_back(std::move(hit));
        }
        return out;
    }

    std::vector<size_t> exact_hits;
    std::vector<size_t> prefix_hits;
    std::vector<size_t> substr_hits;

    for (size_t i = 0; i < emoji_entries_.size(); ++i) {
        int best_tier = 0; // 3 = exact, 2 = prefix, 1 = substring
        for (const auto& kw : emoji_entries_[i].keywords) {
            if (kw == norm) {
                best_tier = 3;
                break;
            }
            if (best_tier < 2 && kw.starts_with(norm)) {
                best_tier = 2;
            } else if (best_tier < 1 && kw.find(norm) != std::string::npos) {
                best_tier = 1;
            }
        }
        if (best_tier == 3) {
            exact_hits.push_back(i);
        } else if (best_tier == 2) {
            prefix_hits.push_back(i);
        } else if (best_tier == 1) {
            substr_hits.push_back(i);
        }
    }

    auto emit_tier = [&](const std::vector<size_t>& indices, uint32_t base_weight) {
        for (size_t idx : indices) {
            if (out.size() >= max_results) {
                return;
            }
            AuxHit hit;
            hit.text = emoji_entries_[idx].emoji;
            hit.hint = emoji_entries_[idx].label;
            hit.weight = base_weight - static_cast<uint32_t>(std::min<size_t>(out.size(), base_weight - 1u));
            out.push_back(std::move(hit));
        }
    };

    emit_tier(exact_hits, 300000u);
    emit_tier(prefix_hits, 200000u);
    emit_tier(substr_hits, 100000u);

    return out;
}

std::vector<AuxHit> AuxDict::lookup_emoji_by_category(size_t cat_idx, size_t max_results) const {
    std::vector<AuxHit> out;
    if (max_results == 0 || emoji_entries_.empty()) {
        return out;
    }
    if (cat_idx >= emoji_categories_.size()) {
        return lookup_emoji("", max_results);
    }
    out.reserve(std::min(max_results, emoji_entries_.size()));
    uint32_t weight = 100000u;
    for (const auto& entry : emoji_entries_) {
        if (entry.category == cat_idx) {
            out.push_back(AuxHit{entry.emoji, entry.label, weight});
            if (weight > 1u) {
                --weight;
            }
            if (out.size() >= max_results) {
                break;
            }
        }
    }
    return out;
}

} // namespace wubi
