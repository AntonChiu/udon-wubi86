#include "wubi/engine.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace wubi {

namespace {

bool is_wubi_letter(char ch) noexcept {
    return ch >= 'a' && ch <= 'z';
}

bool is_ctrl_period(uint32_t vk, char ascii, bool shift, bool ctrl, bool alt, bool chinese_mode) noexcept {
    return chinese_mode && ctrl && !alt && !shift && (vk == 0xBEu || ascii == '.');
}

bool is_pure_modifier_key(uint32_t vk, char ascii) noexcept {
    if (ascii != 0) {
        return false;
    }
    return vk == static_cast<uint32_t>(KeyCode::Shift) ||
           vk == static_cast<uint32_t>(KeyCode::Control) ||
           vk == static_cast<uint32_t>(KeyCode::Menu);
}

} // namespace

bool is_chinese_punct_trigger(char ascii) noexcept {
    switch (ascii) {
    case ',':
    case '.':
    case ';':
    case ':':
    case '?':
    case '!':
    case '(':
    case ')':
    case '<':
    case '>':
    case '\\':
    case '[':
    case ']':
    case '"':
    case '\'':
    case '^':
    case '_':
    case '~':
    case '`':
    case '$':
        return true;
    default:
        return false;
    }
}

WubiEngine::WubiEngine(const BinaryDict& dict,
                       UserDict& user_dict,
                       EngineConfig config,
                       const AuxDict* aux_dict)
    : dict_(dict),
      user_dict_(user_dict),
      config_(config),
      aux_dict_(aux_dict),
      chinese_punctuation_(config.chinese_punctuation) {
    if (config_.page_size == 0 || config_.page_size > 9) {
        config_.page_size = 5;
    }
}

void WubiEngine::set_config(const EngineConfig& cfg) {
    config_ = cfg;
    if (config_.page_size == 0 || config_.page_size > 9) {
        config_.page_size = 5;
    }
    chinese_punctuation_ = config_.chinese_punctuation;
    refresh_candidates();
}

bool WubiEngine::should_eat_key(uint32_t vk,
                                char ascii,
                                bool shift,
                                bool ctrl,
                                bool alt,
                                bool caps_lock,
                                bool after_digit) const noexcept {
    if (is_ctrl_period(vk, ascii, shift, ctrl, alt, chinese_mode_)) {
        return true;
    }
    if (ctrl || alt || !chinese_mode_ || caps_lock) {
        return false;
    }

    const bool is_alpha = (ascii >= 'a' && ascii <= 'z') || (ascii >= 'A' && ascii <= 'Z');
    if (is_alpha) {
        // Shift + letter: pass through when idle (types uppercase directly); eat when composing to commit + uppercase
        if (shift && buffer_.empty()) {
            return false;
        }
        return true;
    }

    if (!buffer_.empty()) {
        const size_t max_digit = std::min<size_t>(9, effective_page_size());
        if (ascii >= '1' && ascii <= static_cast<char>('0' + max_digit)) {
            return true;
        }
        if (ascii == '-' || ascii == '=') {
            return true;
        }
        switch (vk) {
        case static_cast<uint32_t>(KeyCode::Space):
        case static_cast<uint32_t>(KeyCode::Backspace):
        case static_cast<uint32_t>(KeyCode::Return):
        case static_cast<uint32_t>(KeyCode::Escape):
        case static_cast<uint32_t>(KeyCode::PageUp):
        case static_cast<uint32_t>(KeyCode::PageDown):
        case static_cast<uint32_t>(KeyCode::Up):
        case static_cast<uint32_t>(KeyCode::Down):
        case static_cast<uint32_t>(KeyCode::Left):
        case static_cast<uint32_t>(KeyCode::Right):
            return true;
        default:
            break;
        }
    }

    if (is_chinese_punct_trigger(ascii)) {
        if (buffer_.empty()) {
            if (!chinese_punctuation_) {
                return false;
            }
            const bool effective_after_digit = after_digit || last_key_was_digit_;
            if (config_.smart_number_punctuation && effective_after_digit && (ascii == '.' || ascii == ':')) {
                return false;
            }
        }
        return true;
    }
    return false;
}

KeyAction WubiEngine::toggle_mode() {
    std::string commit;
    if (!buffer_.empty()) {
        commit = buffer_;
        buffer_.clear();
        candidates_.clear();
        exact_text_count_ = 0;
        user_exact_count_ = 0;
        highlight_index_ = 0;
        page_index_ = 0;
        emoji_category_ = 0;
    }
    last_key_was_digit_ = false;
    chinese_mode_ = !chinese_mode_;
    return build_action(true, std::move(commit), chinese_mode_ ? "中" : "英");
}

KeyAction WubiEngine::toggle_punctuation() {
    chinese_punctuation_ = !chinese_punctuation_;
    config_.chinese_punctuation = chinese_punctuation_;
    last_key_was_digit_ = false;
    return build_action(true, {}, chinese_punctuation_ ? "。" : ".");
}

KeyAction WubiEngine::reset_composition(bool commit_raw) {
    std::string commit;
    if (commit_raw && !buffer_.empty()) {
        commit = buffer_;
    }
    buffer_.clear();
    candidates_.clear();
    exact_text_count_ = 0;
    user_exact_count_ = 0;
    highlight_index_ = 0;
    page_index_ = 0;
    emoji_category_ = 0;
    last_key_was_digit_ = false;
    return build_action(false, std::move(commit));
}

KeyAction WubiEngine::on_focus_lost() {
    buffer_.clear();
    candidates_.clear();
    exact_text_count_ = 0;
    user_exact_count_ = 0;
    highlight_index_ = 0;
    page_index_ = 0;
    emoji_category_ = 0;
    double_quote_open_ = false;
    single_quote_open_ = false;
    last_key_was_digit_ = false;
    return build_action(false);
}

bool WubiEngine::is_emoji_grid_mode() const noexcept {
    return config_.enable_emoji &&
           aux_dict_ != nullptr &&
           buffer_.size() >= 2 &&
           buffer_[0] == 'z' &&
           buffer_[1] == 'v';
}

size_t WubiEngine::effective_page_size() const noexcept {
    return is_emoji_grid_mode() ? 40u : config_.page_size;
}

KeyAction WubiEngine::select_candidate(size_t local_idx) {
    last_key_was_digit_ = false;
    if (buffer_.empty()) {
        return build_action(false);
    }
    const size_t page_sz = effective_page_size();
    const size_t abs_idx = page_index_ * page_sz + local_idx;
    if (abs_idx < candidates_.size()) {
        const bool was_emoji = is_emoji_grid_mode() || candidates_[abs_idx].is_emoji_assoc;
        maybe_record_collision_choice(abs_idx);
        std::string commit = candidates_[abs_idx].text;
        buffer_.clear();
        candidates_.clear();
        exact_text_count_ = 0;
        user_exact_count_ = 0;
        highlight_index_ = 0;
        page_index_ = 0;
        emoji_category_ = 0;
        return build_action(true, std::move(commit), {}, was_emoji);
    }
    return build_action(true);
}

KeyAction WubiEngine::flip_page(int delta) {
    last_key_was_digit_ = false;
    if (buffer_.empty()) {
        return build_action(false);
    }
    const size_t page_sz = effective_page_size();
    const size_t total_pages = candidates_.empty()
                                   ? 0
                                   : (candidates_.size() + page_sz - 1) / page_sz;
    if (total_pages > 0) {
        const ptrdiff_t target = static_cast<ptrdiff_t>(page_index_) + static_cast<ptrdiff_t>(delta);
        const ptrdiff_t clamped = std::clamp<ptrdiff_t>(target, 0, static_cast<ptrdiff_t>(total_pages - 1));
        const size_t new_page = static_cast<size_t>(clamped);
        if (new_page != page_index_) {
            page_index_ = new_page;
            highlight_index_ = page_index_ * page_sz;
        }
    }
    return build_action(true);
}

void WubiEngine::set_highlight_local(size_t local_idx) {
    if (candidates_.empty()) {
        return;
    }
    const size_t page_sz = effective_page_size();
    const size_t abs_idx = page_index_ * page_sz + local_idx;
    if (abs_idx < candidates_.size()) {
        highlight_index_ = abs_idx;
    }
}

KeyAction WubiEngine::set_emoji_category(size_t cat_idx) {
    emoji_category_ = cat_idx;
    if (is_emoji_grid_mode() && buffer_.size() == 2) {
        query_candidates();
        return build_action(true);
    }
    return build_action(false);
}

void WubiEngine::refresh_candidates() {
    if (buffer_.empty()) {
        candidates_.clear();
        exact_text_count_ = 0;
        user_exact_count_ = 0;
        highlight_index_ = 0;
        page_index_ = 0;
        return;
    }
    query_candidates();
}

KeyAction WubiEngine::handle_key(uint32_t vk,
                                   char ascii,
                                   bool shift,
                                   bool ctrl,
                                   bool alt,
                                   bool caps_lock,
                                   bool after_digit) {
    if (is_ctrl_period(vk, ascii, shift, ctrl, alt, chinese_mode_)) {
        return toggle_punctuation();
    }
    if (ctrl || alt || !chinese_mode_ || caps_lock) {
        if (!is_pure_modifier_key(vk, ascii)) {
            last_key_was_digit_ = false;
        }
        return build_action(false);
    }

    const bool effective_after_digit = after_digit || last_key_was_digit_;
    const bool is_alpha = (ascii >= 'a' && ascii <= 'z') || (ascii >= 'A' && ascii <= 'Z');
    const char lower = (ascii >= 'A' && ascii <= 'Z') ? static_cast<char>(ascii - 'A' + 'a') : ascii;

    // 0. Shift + Letter: pass through uppercase directly when idle, or commit top + uppercase when composing
    if (shift && is_alpha) {
        last_key_was_digit_ = false;
        if (buffer_.empty()) {
            return build_action(false);
        }
        std::string commit = commit_selected_or_clear();
        const char upper = (ascii >= 'a' && ascii <= 'z') ? static_cast<char>(ascii - 'a' + 'A') : ascii;
        commit.push_back(upper);
        return build_action(true, std::move(commit));
    }

    // 1. Letters a..z
    if (is_wubi_letter(lower)) {
        last_key_was_digit_ = false;
        std::string commit;

        const bool leading_z = !buffer_.empty() && buffer_[0] == 'z';
        if (leading_z) {
            if (buffer_.size() >= 16) {
                return build_action(true);
            }
        } else {
            // Allow custom user codes longer than 4 only if user dict already matches or buffer < 4
            if (buffer_.size() >= 4 && config_.auto_commit_on_5th_key) {
                commit = commit_selected_or_clear();
            } else if (buffer_.size() >= 8) {
                commit = commit_selected_or_clear();
            }
        }

        buffer_.push_back(lower);
        query_candidates();

        // Standard 86 Wubi: 4-code unique candidate auto-commits immediately (ignoring emoji associations)
        const bool is_wildcard = buffer_.find('z') != std::string::npos;
        if (!is_wildcard && buffer_.size() == 4 && config_.auto_commit_unique_at_4) {
            const size_t text_count = static_cast<size_t>(std::count_if(
                candidates_.begin(),
                candidates_.end(),
                [](const Candidate& c) { return !c.is_emoji_assoc; }));
            if (text_count == 1 && !candidates_.empty() && !candidates_[0].is_emoji_assoc) {
                commit += candidates_[0].text;
                buffer_.clear();
                candidates_.clear();
                exact_text_count_ = 0;
                user_exact_count_ = 0;
                highlight_index_ = 0;
                page_index_ = 0;
            }
        }
        return build_action(true, std::move(commit));
    }

    // 2. Keys active only while composing
    if (!buffer_.empty()) {
        const size_t page_sz = effective_page_size();
        const size_t max_digit = std::min<size_t>(9, page_sz);
        const bool in_grid = is_emoji_grid_mode();

        if (vk == static_cast<uint32_t>(KeyCode::Space)) {
            last_key_was_digit_ = false;
            bool was_emoji = false;
            std::string commit = commit_selected_or_clear(&was_emoji);
            return build_action(true, std::move(commit), {}, was_emoji);
        }

        if (lower >= '1' && lower <= static_cast<char>('0' + max_digit)) {
            return select_candidate(static_cast<size_t>(lower - '1'));
        }

        if (vk == static_cast<uint32_t>(KeyCode::Return)) {
            last_key_was_digit_ = false;
            if (in_grid && !candidates_.empty()) {
                bool was_emoji = false;
                std::string commit = commit_selected_or_clear(&was_emoji);
                return build_action(true, std::move(commit), {}, was_emoji);
            }
            std::string commit = buffer_;
            buffer_.clear();
            candidates_.clear();
            exact_text_count_ = 0;
            user_exact_count_ = 0;
            highlight_index_ = 0;
            page_index_ = 0;
            emoji_category_ = 0;
            return build_action(true, std::move(commit));
        }

        if (vk == static_cast<uint32_t>(KeyCode::Escape)) {
            last_key_was_digit_ = false;
            buffer_.clear();
            candidates_.clear();
            exact_text_count_ = 0;
            user_exact_count_ = 0;
            highlight_index_ = 0;
            page_index_ = 0;
            emoji_category_ = 0;
            return build_action(true);
        }

        if (vk == static_cast<uint32_t>(KeyCode::Backspace)) {
            last_key_was_digit_ = false;
            buffer_.pop_back();
            if (buffer_.size() < 2) {
                emoji_category_ = 0;
            }
            refresh_candidates();
            return build_action(true);
        }

        if (lower == '-' || vk == static_cast<uint32_t>(KeyCode::PageUp)) {
            return flip_page(-1);
        }

        if (lower == '=' || vk == static_cast<uint32_t>(KeyCode::PageDown)) {
            return flip_page(+1);
        }

        if (vk == static_cast<uint32_t>(KeyCode::Left)) {
            if (in_grid) {
                last_key_was_digit_ = false;
                if (!candidates_.empty()) {
                    highlight_index_ = (highlight_index_ == 0) ? (candidates_.size() - 1) : (highlight_index_ - 1);
                    page_index_ = highlight_index_ / page_sz;
                }
                return build_action(true);
            }
            return flip_page(-1);
        }

        if (vk == static_cast<uint32_t>(KeyCode::Right)) {
            if (in_grid) {
                last_key_was_digit_ = false;
                if (!candidates_.empty()) {
                    highlight_index_ = (highlight_index_ + 1) % candidates_.size();
                    page_index_ = highlight_index_ / page_sz;
                }
                return build_action(true);
            }
            return flip_page(+1);
        }

        if (vk == static_cast<uint32_t>(KeyCode::Up)) {
            last_key_was_digit_ = false;
            if (!candidates_.empty()) {
                if (in_grid) {
                    highlight_index_ = (highlight_index_ >= 8) ? (highlight_index_ - 8) : 0;
                } else if (highlight_index_ == 0) {
                    highlight_index_ = candidates_.size() - 1;
                } else {
                    --highlight_index_;
                }
                page_index_ = highlight_index_ / page_sz;
            }
            return build_action(true);
        }

        if (vk == static_cast<uint32_t>(KeyCode::Down)) {
            last_key_was_digit_ = false;
            if (!candidates_.empty()) {
                if (in_grid) {
                    highlight_index_ = std::min(highlight_index_ + 8, candidates_.size() - 1);
                } else {
                    highlight_index_ = (highlight_index_ + 1) % candidates_.size();
                }
                page_index_ = highlight_index_ / page_sz;
            }
            return build_action(true);
        }
    }

    // 3. Chinese punctuation mapping
    if (is_chinese_punct_trigger(ascii)) {
        last_key_was_digit_ = false;
        if (buffer_.empty()) {
            if (!chinese_punctuation_) {
                return build_action(false);
            }
            if (config_.smart_number_punctuation && effective_after_digit && (ascii == '.' || ascii == ':')) {
                return build_action(false);
            }
        }
        std::string commit;
        if (!buffer_.empty()) {
            commit = commit_selected_or_clear();
        }
        commit += chinese_punctuation_ ? map_punctuation(ascii) : std::string(1, ascii);
        return build_action(true, std::move(commit));
    }

    if (!is_pure_modifier_key(vk, ascii)) {
        last_key_was_digit_ = buffer_.empty() && ascii >= '0' && ascii <= '9';
    }
    return build_action(false);
}

void WubiEngine::query_candidates() {
    candidates_.clear();
    exact_text_count_ = 0;
    user_exact_count_ = 0;
    highlight_index_ = 0;
    page_index_ = 0;

    if (buffer_.empty()) {
        return;
    }

    if (buffer_[0] == 'z') {
        if (buffer_.size() == 1) {
            return;
        }
        if (buffer_[1] == 'v') {
            if (aux_dict_ && config_.enable_emoji) {
                const std::string_view q = std::string_view(buffer_).substr(2);
                const auto hits =
                    (q.empty() && !aux_dict_->emoji_categories().empty())
                        ? aux_dict_->lookup_emoji_by_category(emoji_category_, 400)
                        : aux_dict_->lookup_emoji(q, 400);
                candidates_.reserve(hits.size());
                for (const auto& h : hits) {
                    candidates_.push_back(Candidate{h.text, h.hint, false, h.weight});
                }
            }
            return;
        }
        if (aux_dict_ && config_.enable_z_pinyin) {
            const auto hits = aux_dict_->lookup_pinyin(std::string_view(buffer_).substr(1), dict_, 45);
            candidates_.reserve(hits.size());
            for (const auto& h : hits) {
                candidates_.push_back(Candidate{h.text, h.hint, false, h.weight});
            }
        }
        return;
    }

    std::unordered_set<std::string> seen;
    const bool has_wildcard = buffer_.find('z') != std::string::npos;

    if (has_wildcard) {
        const auto user_hits = user_dict_.lookup_wildcard(buffer_);
        for (const auto& u : user_hits) {
            if (seen.insert(u.phrase).second) {
                candidates_.push_back(Candidate{u.phrase, u.code, true, 0xFFFFFFFFu});
            }
        }
        std::vector<WildcardHit> sys_hits;
        dict_.lookup_wildcard(buffer_, 45, sys_hits);
        for (const auto& h : sys_hits) {
            std::string text(h.text);
            if (seen.insert(text).second) {
                candidates_.push_back(Candidate{std::move(text), h.code, false, h.weight});
            }
        }
        return;
    }

    // 1. User phrases matching exact code go first
    const auto user_hits = user_dict_.lookup(buffer_);
    for (const auto& u : user_hits) {
        if (seen.insert(u.phrase).second) {
            candidates_.push_back(Candidate{u.phrase, "", true, 0xFFFFFFFFu});
        }
    }
    user_exact_count_ = candidates_.size();

    // 2. System binary dictionary O(1) lookup
    if (buffer_.size() <= 4) {
        const auto sys_entries = dict_.lookup_exact(buffer_);
        const size_t limit = std::min<size_t>(sys_entries.size(), 100);
        for (size_t i = 0; i < limit; ++i) {
            const auto& entry = sys_entries[i];
            std::string text(dict_.get_text(entry));
            if (seen.insert(text).second) {
                candidates_.push_back(Candidate{std::move(text), "", false, entry.weight});
            }
        }
    }

    exact_text_count_ = candidates_.size();

    // 2.2. Dynamic collision frequency re-ranking (for 2~4 code system collisions only; preserves user phrases & 1-code JianMa)
    if (config_.enable_dynamic_freq &&
        freq_store_ &&
        buffer_.size() >= 2 &&
        exact_text_count_ >= 2 &&
        exact_text_count_ > user_exact_count_) {
        std::stable_sort(
            candidates_.begin() + static_cast<ptrdiff_t>(user_exact_count_),
            candidates_.begin() + static_cast<ptrdiff_t>(exact_text_count_),
            [&](const Candidate& a, const Candidate& b) {
                const auto fa = freq_store_->lookup(buffer_, a.text);
                const auto fb = freq_store_->lookup(buffer_, b.text);
                const bool ha = fa.has_value() && fa->count > 0;
                const bool hb = fb.has_value() && fb->count > 0;
                if (ha != hb) {
                    return ha > hb;
                }
                if (!ha) {
                    return false;
                }
                if (fa->count != fb->count) {
                    return fa->count > fb->count;
                }
                return fa->last_tick > fb->last_tick;
            });
    }

    // 2.5. Inline Emoji associations for 2~4 code exact matches (after exact text, before ~ prefix completions)
    if (aux_dict_ && config_.enable_emoji_association && buffer_.size() >= 2 && exact_text_count_ > 0) {
        constexpr size_t kMaxEmojiAssoc = 2;
        const size_t scan_limit = std::min<size_t>(exact_text_count_, 10);
        size_t added_emojis = 0;
        for (size_t i = 0; i < scan_limit && added_emojis < kMaxEmojiAssoc; ++i) {
            const auto hits = aux_dict_->lookup_emoji_for_word(
                candidates_[i].text, kMaxEmojiAssoc - added_emojis);
            for (const auto& h : hits) {
                if (seen.insert(h.text).second) {
                    candidates_.push_back(Candidate{h.text, "", false, h.weight, true});
                    ++added_emojis;
                    if (added_emojis >= kMaxEmojiAssoc) {
                        break;
                    }
                }
            }
        }
    }

    // 3. Prefix completions (after exact matches so 1-3 code JianMa order is never disrupted)
    if (config_.enable_prefix_completion &&
        buffer_.size() >= config_.prefix_completion_min_len &&
        buffer_.size() < 4) {
        const size_t max_user_len = (buffer_.size() == 1) ? 2 : 0;
        const auto user_prefix = user_dict_.lookup_prefix(buffer_, max_user_len);
        for (const auto& u : user_prefix) {
            if (seen.insert(u.phrase).second) {
                candidates_.push_back(Candidate{
                    u.phrase,
                    "~" + u.code.substr(buffer_.size()),
                    true,
                    0xFFFFFFFFu,
                });
            }
        }

        std::vector<PrefixHit> sys_prefix;
        dict_.lookup_prefix_completions(buffer_, 30, sys_prefix);
        for (const auto& h : sys_prefix) {
            std::string text(h.text);
            if (seen.insert(text).second) {
                candidates_.push_back(Candidate{
                    std::move(text),
                    "~" + h.suffix,
                    false,
                    h.weight,
                });
            }
        }
    }
}

void WubiEngine::maybe_record_collision_choice(size_t abs_idx) {
    if (!config_.enable_dynamic_freq || !freq_store_ || abs_idx >= candidates_.size()) {
        return;
    }
    if (is_emoji_grid_mode() || candidates_[abs_idx].is_emoji_assoc) {
        return;
    }
    if (buffer_.size() < 2 || buffer_[0] == 'z' || buffer_.find('z') != std::string::npos) {
        return;
    }
    if (exact_text_count_ < 2 || abs_idx < user_exact_count_ || abs_idx >= exact_text_count_) {
        return;
    }
    freq_store_->record(buffer_, candidates_[abs_idx].text);
}

std::string WubiEngine::commit_selected_or_clear(bool* out_was_emoji) {
    std::string commit;
    bool was_emoji = false;
    if (!candidates_.empty()) {
        const size_t idx = std::min(highlight_index_, candidates_.size() - 1);
        was_emoji = is_emoji_grid_mode() || candidates_[idx].is_emoji_assoc;
        maybe_record_collision_choice(idx);
        commit = candidates_[idx].text;
    }
    if (out_was_emoji) {
        *out_was_emoji = was_emoji;
    }
    buffer_.clear();
    candidates_.clear();
    exact_text_count_ = 0;
    user_exact_count_ = 0;
    highlight_index_ = 0;
    page_index_ = 0;
    emoji_category_ = 0;
    return commit;
}

std::string WubiEngine::map_punctuation(char ascii) {
    switch (ascii) {
    case ',': return "，";
    case '.': return "。";
    case ';': return "；";
    case ':': return "：";
    case '?': return "？";
    case '!': return "！";
    case '(': return "（";
    case ')': return "）";
    case '<': return "《";
    case '>': return "》";
    case '\\': return "、";
    case '[': return "【";
    case ']': return "】";
    case '^': return "……";
    case '_': return "——";
    case '~': return "～";
    case '`': return "·";
    case '$': return "￥";
    case '"': {
        double_quote_open_ = !double_quote_open_;
        return double_quote_open_ ? "“" : "”";
    }
    case '\'': {
        single_quote_open_ = !single_quote_open_;
        return single_quote_open_ ? "‘" : "’";
    }
    default:
        return std::string(1, ascii);
    }
}

KeyAction WubiEngine::build_action(bool consumed,
                                     std::string commit_text,
                                     std::string toast,
                                     bool committed_emoji) const {
    const size_t page_sz = effective_page_size();
    KeyAction act;
    act.consumed = consumed;
    act.commit_text = std::move(commit_text);
    act.preedit = buffer_;
    act.total_candidates = candidates_.size();
    act.page_index = page_index_;
    act.total_pages = candidates_.empty()
                          ? 0
                          : (candidates_.size() + page_sz - 1) / page_sz;
    act.chinese_mode = chinese_mode_;
    act.chinese_punctuation = chinese_punctuation_;
    act.is_emoji_grid = is_emoji_grid_mode();
    act.committed_emoji = committed_emoji;
    act.emoji_category = emoji_category_;
    act.status_toast = std::move(toast);

    const size_t start = page_index_ * page_sz;
    const size_t end = std::min(start + page_sz, candidates_.size());
    for (size_t i = start; i < end; ++i) {
        act.page_candidates.push_back(candidates_[i]);
    }
    if (highlight_index_ >= start && highlight_index_ < end) {
        act.highlight_index = highlight_index_ - start;
    } else {
        act.highlight_index = 0;
    }
    return act;
}

} // namespace wubi
