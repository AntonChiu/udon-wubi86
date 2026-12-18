#pragma once

#include "wubi/aux_dict.hpp"
#include "wubi/dict_format.hpp"
#include "wubi/freq_store.hpp"
#include "wubi/user_dict.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wubi {

struct Candidate {
    std::string text;
    std::string code_hint;
    bool is_user_phrase = false;
    uint32_t weight = 0;
    bool is_emoji_assoc = false;
};

struct KeyAction {
    bool consumed = false;
    std::string commit_text;
    std::string preedit;
    std::vector<Candidate> page_candidates;
    size_t page_index = 0;
    size_t total_pages = 0;
    size_t total_candidates = 0;
    size_t highlight_index = 0;
    bool chinese_mode = true;
    bool chinese_punctuation = true;
    bool is_emoji_grid = false;
    bool committed_emoji = false;
    size_t emoji_category = 0;
    std::string status_toast;
};

struct EngineConfig {
    size_t page_size = 5;
    bool auto_commit_unique_at_4 = true;
    bool auto_commit_on_5th_key = true;
    bool enable_prefix_completion = true;
    size_t prefix_completion_min_len = 1;
    bool chinese_punctuation = true;
    bool smart_number_punctuation = true;
    bool enable_z_pinyin = true;
    bool enable_emoji = true;
    bool enable_emoji_association = true;
    bool enable_dynamic_freq = false;
};

bool is_chinese_punct_trigger(char ascii) noexcept;

// Cross-platform virtual key constants matching Windows VK_* values
enum class KeyCode : uint32_t {
    Backspace = 0x08,
    Return = 0x0D,
    Shift = 0x10,
    Control = 0x11,
    Menu = 0x12,
    Escape = 0x1B,
    Space = 0x20,
    PageUp = 0x21,
    PageDown = 0x22,
    Left = 0x25,
    Up = 0x26,
    Right = 0x27,
    Down = 0x28,
};

class WubiEngine {
public:
    WubiEngine(const BinaryDict& dict,
               UserDict& user_dict,
               EngineConfig config = {},
               const AuxDict* aux_dict = nullptr);

    void set_aux_dict(const AuxDict* aux) noexcept { aux_dict_ = aux; }
    void set_freq_store(FreqStore* store) noexcept { freq_store_ = store; }

    KeyAction handle_key(uint32_t vk,
                         char ascii,
                         bool shift,
                         bool ctrl,
                         bool alt,
                         bool caps_lock = false,
                         bool after_digit = false);
    KeyAction toggle_mode();
    KeyAction toggle_punctuation();
    KeyAction reset_composition(bool commit_raw = false);
    KeyAction on_focus_lost();
    KeyAction select_candidate(size_t local_idx);
    KeyAction flip_page(int delta);
    void set_highlight_local(size_t local_idx);
    KeyAction set_emoji_category(size_t cat_idx);
    size_t emoji_category() const noexcept { return emoji_category_; }
    bool is_emoji_grid_mode() const noexcept;
    void refresh_candidates();

    bool is_chinese_mode() const noexcept { return chinese_mode_; }
    bool is_chinese_punctuation() const noexcept { return chinese_punctuation_; }
    bool has_composition() const noexcept { return !buffer_.empty(); }
    const std::string& preedit() const noexcept { return buffer_; }
    const EngineConfig& config() const noexcept { return config_; }
    void set_config(const EngineConfig& cfg);

    // Helper for TSF OnTestKeyDown: checks without mutating state
    bool should_eat_key(uint32_t vk,
                        char ascii,
                        bool shift,
                        bool ctrl,
                        bool alt,
                        bool caps_lock = false,
                        bool after_digit = false) const noexcept;

private:
    void query_candidates();
    size_t effective_page_size() const noexcept;
    KeyAction build_action(bool consumed,
                           std::string commit_text = {},
                           std::string toast = {},
                           bool committed_emoji = false) const;
    std::string map_punctuation(char ascii);
    std::string commit_selected_or_clear(bool* out_was_emoji = nullptr);
    void maybe_record_collision_choice(size_t abs_idx);

    const BinaryDict& dict_;
    UserDict& user_dict_;
    EngineConfig config_;
    const AuxDict* aux_dict_ = nullptr;
    FreqStore* freq_store_ = nullptr;

    bool chinese_mode_ = true;
    bool chinese_punctuation_ = true;
    bool double_quote_open_ = false;
    bool single_quote_open_ = false;
    bool last_key_was_digit_ = false;

    std::string buffer_;
    std::vector<Candidate> candidates_;
    size_t exact_text_count_ = 0;
    size_t user_exact_count_ = 0;
    size_t highlight_index_ = 0;
    size_t page_index_ = 0;
    size_t emoji_category_ = 0;
};

} // namespace wubi
