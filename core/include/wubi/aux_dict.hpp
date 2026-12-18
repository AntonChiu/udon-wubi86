#pragma once

#include "wubi/dict_format.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wubi {

struct TransparentStringHash {
    using is_transparent = void;
    size_t operator()(std::string_view sv) const noexcept {
        return std::hash<std::string_view>{}(sv);
    }
    size_t operator()(const std::string& s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};

struct AuxHit {
    std::string text;
    std::string hint;
    uint32_t weight = 0;
};

class AuxDict {
public:
    bool load_pinyin(const std::filesystem::path& path, std::string* error = nullptr);
    bool load_emoji(const std::filesystem::path& path, std::string* error = nullptr);
    bool load_user_emoji(const std::filesystem::path& path, std::string* error = nullptr);
    bool reload_user_emoji_if_changed(const std::filesystem::path& path);
    const std::filesystem::path& user_emoji_path() const noexcept { return user_emoji_path_; }

    bool load_emoji_mru(const std::filesystem::path& path);
    bool save_emoji_mru(const std::filesystem::path& path) const;
    void record_emoji_use(std::string_view emoji);
    const std::vector<std::string>& emoji_mru() const noexcept { return emoji_mru_; }

    bool has_pinyin() const noexcept { return !pinyin_entries_.empty(); }
    bool has_emoji() const noexcept { return !emoji_entries_.empty() || !user_emoji_entries_.empty(); }

    // Lookup characters by exact or prefix pinyin (lowercase a..z).
    // Returns hits with hint formatted as "[wubi_code]" when found in dict (via dict.lookup_stem), or empty if unavailable.
    std::vector<AuxHit> lookup_pinyin(std::string_view query, const BinaryDict& dict, size_t max_results = 45) const;

    // Lookup emojis: empty query returns popular emojis in file order;
    // non-empty query matches keywords (exact keyword match first, then prefix match, then substring match).
    // Returns hits with text = UTF-8 emoji, hint = short Chinese label.
    std::vector<AuxHit> lookup_emoji(std::string_view query, size_t max_results = 45) const;

    const std::vector<std::string>& emoji_categories() const noexcept { return emoji_categories_; }
    std::vector<AuxHit> lookup_emoji_by_category(size_t cat_idx, size_t max_results = 200) const;

    // Lookup associated emojis for an exact Chinese word/character (e.g. "笑死" -> 😂, 🤣; "草" -> 🌿).
    // Explicit triggers (4th column in emoji.txt) take priority over auto-indexed multi-char Chinese labels.
    std::vector<AuxHit> lookup_emoji_for_word(std::string_view word, size_t max_results = 2) const;

private:
    struct PinyinEntry {
        std::string pinyin;
        std::vector<std::string> chars;
    };
    struct EmojiEntry {
        std::string emoji;
        std::string label;
        std::vector<std::string> keywords;
        std::vector<std::string> triggers;
        size_t category = 0;
    };
    struct EmojiRef {
        bool is_user = false;
        size_t idx = 0;
    };
    void rebuild_emoji_word_index();
    std::string find_emoji_label(std::string_view emoji) const;

    std::vector<PinyinEntry> pinyin_entries_;
    std::unordered_map<std::string, size_t> pinyin_index_;
    std::vector<EmojiEntry> emoji_entries_;
    std::vector<EmojiEntry> user_emoji_entries_;
    std::vector<std::string> emoji_categories_;
    std::vector<std::string> emoji_mru_;
    std::unordered_map<std::string, std::vector<EmojiRef>, TransparentStringHash, std::equal_to<>> word_emoji_index_;
    std::filesystem::path user_emoji_path_;
    std::filesystem::file_time_type user_emoji_mtime_{};
    bool has_user_emoji_mtime_ = false;
};

} // namespace wubi
