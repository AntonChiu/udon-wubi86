#include "wubi/aux_dict.hpp"

#include "wubi/encoder.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <system_error>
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

bool decode_utf8_cp_at(std::string_view utf8, size_t& pos, char32_t& out_cp) noexcept {
    if (pos >= utf8.size()) {
        return false;
    }
    const size_t n = utf8.size() - pos;
    const unsigned char b0 = static_cast<unsigned char>(utf8[pos]);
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
        const unsigned char bx = static_cast<unsigned char>(utf8[pos + j]);
        if ((bx & 0xC0u) != 0x80u) {
            return false;
        }
        cp = (cp << 6) | (bx & 0x3Fu);
    }
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        return false;
    }
    pos += 1 + extra;
    out_cp = cp;
    return true;
}

bool decode_first_utf8_cp(std::string_view utf8, char32_t& out_cp) noexcept {
    size_t pos = 0;
    return decode_utf8_cp_at(utf8, pos, out_cp);
}

bool is_multichar_cjk_label(std::string_view s) noexcept {
    size_t pos = 0;
    size_t cp_count = 0;
    bool has_cjk = false;
    while (pos < s.size()) {
        char32_t cp = 0;
        if (!decode_utf8_cp_at(s, pos, cp)) {
            return false;
        }
        ++cp_count;
        if (cp >= 0x4E00u && cp <= 0x9FFFu) {
            has_cjk = true;
        }
    }
    return cp_count >= 2 && has_cjk;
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
    word_emoji_index_.clear();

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
        const size_t tab3 = line.find('\t', tab2 + 1);
        std::string_view kw_csv = (tab3 == std::string::npos)
                                      ? std::string_view(line).substr(tab2 + 1)
                                      : std::string_view(line).substr(tab2 + 1, tab3 - tab2 - 1);
        std::string_view trigger_csv = (tab3 == std::string::npos)
                                           ? std::string_view{}
                                           : std::string_view(line).substr(tab3 + 1);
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

        if (!trigger_csv.empty()) {
            size_t tpos = 0;
            while (tpos <= trigger_csv.size()) {
                const size_t comma = trigger_csv.find(',', tpos);
                const size_t len = (comma == std::string_view::npos) ? (trigger_csv.size() - tpos) : (comma - tpos);
                std::string trig = trim_ascii_ws(trigger_csv.substr(tpos, len));
                if (!trig.empty()) {
                    entry.triggers.push_back(std::move(trig));
                }
                if (comma == std::string_view::npos) {
                    break;
                }
                tpos = comma + 1;
            }
        }

        emoji_entries_.push_back(std::move(entry));
    }

    rebuild_emoji_word_index();
    return true;
}

void AuxDict::rebuild_emoji_word_index() {
    word_emoji_index_.clear();
    auto append_ref = [&](const std::string& word, bool is_user, size_t idx) {
        auto& list = word_emoji_index_[word];
        for (const auto& r : list) {
            if (r.is_user == is_user && r.idx == idx) {
                return;
            }
        }
        list.push_back(EmojiRef{is_user, idx});
    };

    // Pass 0 (highest priority): user_emoji.txt explicit triggers (or label if no triggers)
    for (size_t i = 0; i < user_emoji_entries_.size(); ++i) {
        const auto& e = user_emoji_entries_[i];
        if (!e.triggers.empty()) {
            for (const auto& trig : e.triggers) {
                append_ref(trig, true, i);
            }
        } else if (!e.label.empty()) {
            append_ref(e.label, true, i);
        }
    }

    // Pass 1: system explicit triggers from optional 4th column
    for (size_t i = 0; i < emoji_entries_.size(); ++i) {
        for (const auto& trig : emoji_entries_[i].triggers) {
            append_ref(trig, false, i);
        }
    }

    // Pass 2 (fallback): auto-indexed multi-character Chinese labels
    for (size_t i = 0; i < emoji_entries_.size(); ++i) {
        if (is_multichar_cjk_label(emoji_entries_[i].label)) {
            append_ref(emoji_entries_[i].label, false, i);
        }
    }
}

bool AuxDict::load_user_emoji(const std::filesystem::path& path, std::string* error) {
    user_emoji_entries_.clear();
    user_emoji_path_ = path;
    has_user_emoji_mtime_ = false;

    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec)) {
        rebuild_emoji_word_index();
        return true;
    }

    std::string content;
    if (!read_file_utf8(path, content, error, "自定义 Emoji 词库")) {
        rebuild_emoji_word_index();
        return false;
    }

    user_emoji_mtime_ = std::filesystem::last_write_time(path, ec);
    has_user_emoji_mtime_ = !ec;

    auto split_csv = [](std::string_view csv, bool lower_ascii, std::vector<std::string>& out) {
        size_t pos = 0;
        while (pos <= csv.size()) {
            const size_t comma = csv.find(',', pos);
            const size_t len = (comma == std::string_view::npos) ? (csv.size() - pos) : (comma - pos);
            std::string item = trim_ascii_ws(csv.substr(pos, len));
            if (!item.empty()) {
                out.push_back(lower_ascii ? to_lower_ascii(item) : std::move(item));
            }
            if (comma == std::string_view::npos) {
                break;
            }
            pos = comma + 1;
        }
    };

    std::istringstream iss(content);
    std::string raw_line;
    while (std::getline(iss, raw_line)) {
        std::string line = trim_ascii_ws(raw_line);
        if (line.empty() || line[0] == '#') {
            continue;
        }

        EmojiEntry entry;
        const size_t tab1 = line.find('\t');
        if (tab1 == std::string::npos) {
            const size_t eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            std::string lhs = trim_ascii_ws(std::string_view(line).substr(0, eq));
            std::string rhs = trim_ascii_ws(std::string_view(line).substr(eq + 1));
            if (lhs.empty() || rhs.empty()) {
                continue;
            }
            entry.emoji = std::move(rhs);
            split_csv(lhs, false, entry.triggers);
            if (entry.triggers.empty()) {
                continue;
            }
            entry.label = entry.triggers[0];
        } else {
            entry.emoji = trim_ascii_ws(std::string_view(line).substr(0, tab1));
            if (entry.emoji.empty()) {
                continue;
            }
            const size_t tab2 = line.find('\t', tab1 + 1);
            if (tab2 == std::string::npos) {
                entry.label = trim_ascii_ws(std::string_view(line).substr(tab1 + 1));
            } else {
                entry.label = trim_ascii_ws(std::string_view(line).substr(tab1 + 1, tab2 - tab1 - 1));
                const size_t tab3 = line.find('\t', tab2 + 1);
                std::string_view kw_csv = (tab3 == std::string::npos)
                                              ? std::string_view(line).substr(tab2 + 1)
                                              : std::string_view(line).substr(tab2 + 1, tab3 - tab2 - 1);
                split_csv(kw_csv, true, entry.keywords);
                if (tab3 != std::string::npos) {
                    split_csv(std::string_view(line).substr(tab3 + 1), false, entry.triggers);
                }
            }
        }
        user_emoji_entries_.push_back(std::move(entry));
    }

    rebuild_emoji_word_index();
    return true;
}

bool AuxDict::reload_user_emoji_if_changed(const std::filesystem::path& path) {
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (!exists) {
        if (path != user_emoji_path_ || !user_emoji_entries_.empty() || has_user_emoji_mtime_) {
            return load_user_emoji(path, nullptr);
        }
        return false;
    }
    const auto mtime = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return false;
    }
    if (path != user_emoji_path_ || !has_user_emoji_mtime_ || mtime != user_emoji_mtime_) {
        return load_user_emoji(path, nullptr);
    }
    return false;
}

bool AuxDict::load_emoji_mru(const std::filesystem::path& path) {
    emoji_mru_.clear();
    if (path.empty()) {
        return true;
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return true;
    }
    std::string content;
    if (!read_file_utf8(path, content, nullptr, "Emoji 最近使用")) {
        return false;
    }
    std::unordered_set<std::string> seen;
    std::istringstream iss(content);
    std::string raw_line;
    while (std::getline(iss, raw_line)) {
        std::string item = trim_ascii_ws(raw_line);
        if (item.empty() || item[0] == '#') {
            continue;
        }
        if (seen.insert(item).second) {
            emoji_mru_.push_back(std::move(item));
            if (emoji_mru_.size() >= 24u) {
                break;
            }
        }
    }
    return true;
}

bool AuxDict::save_emoji_mru(const std::filesystem::path& path) const {
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    for (const auto& em : emoji_mru_) {
        out << em << '\n';
    }
    return out.good();
}

void AuxDict::record_emoji_use(std::string_view emoji) {
    const std::string item = trim_ascii_ws(emoji);
    if (item.empty()) {
        return;
    }
    emoji_mru_.erase(std::remove(emoji_mru_.begin(), emoji_mru_.end(), item), emoji_mru_.end());
    emoji_mru_.insert(emoji_mru_.begin(), item);
    if (emoji_mru_.size() > 24u) {
        emoji_mru_.resize(24u);
    }
}

std::string AuxDict::find_emoji_label(std::string_view emoji) const {
    for (const auto& e : user_emoji_entries_) {
        if (e.emoji == emoji) {
            return e.label;
        }
    }
    for (const auto& e : emoji_entries_) {
        if (e.emoji == emoji) {
            return e.label;
        }
    }
    return {};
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
    if (max_results == 0 || (emoji_entries_.empty() && user_emoji_entries_.empty())) {
        return out;
    }

    const std::string norm = to_lower_ascii(trim_ascii_ws(query));
    out.reserve(std::min(max_results, emoji_entries_.size() + user_emoji_entries_.size()));

    std::unordered_set<std::string_view> seen;
    seen.reserve(max_results * 2);

    if (norm.empty()) {
        auto push_item = [&](const std::string& em, std::string lbl, uint32_t w) {
            if (out.size() >= max_results || !seen.insert(em).second) {
                return;
            }
            out.push_back(AuxHit{em, std::move(lbl), w});
        };
        uint32_t w = 200000u;
        for (const auto& mru : emoji_mru_) {
            push_item(mru, find_emoji_label(mru), w--);
        }
        for (const auto& u : user_emoji_entries_) {
            push_item(u.emoji, u.label, w--);
        }
        for (const auto& e : emoji_entries_) {
            push_item(e.emoji, e.label, w > 1u ? w-- : 1u);
        }
        return out;
    }

    std::vector<EmojiRef> exact_hits;
    std::vector<EmojiRef> prefix_hits;
    std::vector<EmojiRef> substr_hits;

    auto classify_entries = [&](const std::vector<EmojiEntry>& entries, bool is_user) {
        for (size_t i = 0; i < entries.size(); ++i) {
            int best_tier = 0; // 3 = exact, 2 = prefix, 1 = substring
            auto check_token = [&](std::string_view tok) {
                if (tok == norm) {
                    best_tier = 3;
                } else if (best_tier < 2 && tok.starts_with(norm)) {
                    best_tier = 2;
                } else if (best_tier < 1 && tok.find(norm) != std::string_view::npos) {
                    best_tier = 1;
                }
            };
            for (const auto& kw : entries[i].keywords) {
                check_token(kw);
                if (best_tier == 3) break;
            }
            if (is_user && best_tier < 3) {
                check_token(to_lower_ascii(entries[i].label));
                for (const auto& t : entries[i].triggers) {
                    if (best_tier == 3) break;
                    check_token(to_lower_ascii(t));
                }
            }
            if (best_tier == 3) {
                exact_hits.push_back(EmojiRef{is_user, i});
            } else if (best_tier == 2) {
                prefix_hits.push_back(EmojiRef{is_user, i});
            } else if (best_tier == 1) {
                substr_hits.push_back(EmojiRef{is_user, i});
            }
        }
    };

    classify_entries(user_emoji_entries_, true);
    classify_entries(emoji_entries_, false);

    auto emit_tier = [&](const std::vector<EmojiRef>& refs, uint32_t base_weight) {
        for (const auto& ref : refs) {
            if (out.size() >= max_results) {
                return;
            }
            const auto& entry = ref.is_user ? user_emoji_entries_[ref.idx] : emoji_entries_[ref.idx];
            if (!seen.insert(entry.emoji).second) {
                continue;
            }
            AuxHit hit;
            hit.text = entry.emoji;
            hit.hint = entry.label;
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
    if (max_results == 0 || (emoji_entries_.empty() && user_emoji_entries_.empty())) {
        return out;
    }
    if (cat_idx >= emoji_categories_.size()) {
        return lookup_emoji("", max_results);
    }
    out.reserve(std::min(max_results, emoji_entries_.size() + user_emoji_entries_.size()));
    std::unordered_set<std::string_view> seen;
    uint32_t weight = 100000u;

    if (cat_idx == 0) {
        for (const auto& mru : emoji_mru_) {
            if (out.size() >= max_results) break;
            if (seen.insert(mru).second) {
                out.push_back(AuxHit{mru, find_emoji_label(mru), weight > 1u ? weight-- : 1u});
            }
        }
        for (const auto& u : user_emoji_entries_) {
            if (out.size() >= max_results) break;
            if (seen.insert(u.emoji).second) {
                out.push_back(AuxHit{u.emoji, u.label, weight > 1u ? weight-- : 1u});
            }
        }
    }

    for (const auto& entry : emoji_entries_) {
        if (entry.category == cat_idx) {
            if (seen.insert(entry.emoji).second) {
                out.push_back(AuxHit{entry.emoji, entry.label, weight > 1u ? weight-- : 1u});
                if (out.size() >= max_results) {
                    break;
                }
            }
        }
    }
    return out;
}

std::vector<AuxHit> AuxDict::lookup_emoji_for_word(std::string_view word, size_t max_results) const {
    std::vector<AuxHit> out;
    if (max_results == 0 || word.empty() || word_emoji_index_.empty()) {
        return out;
    }
    const auto it = word_emoji_index_.find(word);
    if (it == word_emoji_index_.end()) {
        return out;
    }
    const auto& refs = it->second;
    out.reserve(std::min(max_results, refs.size()));
    std::unordered_set<std::string_view> seen;
    for (const auto& ref : refs) {
        if (out.size() >= max_results) {
            break;
        }
        const auto& entry = ref.is_user ? user_emoji_entries_[ref.idx] : emoji_entries_[ref.idx];
        if (!seen.insert(entry.emoji).second) {
            continue;
        }
        const uint32_t base = ref.is_user ? 100000u : 50000u;
        const uint32_t weight = (ref.idx < base) ? static_cast<uint32_t>(base - ref.idx) : 1u;
        out.push_back(AuxHit{entry.emoji, entry.label, weight});
    }
    return out;
}

} // namespace wubi
