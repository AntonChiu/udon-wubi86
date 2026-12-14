#include "wubi/engine.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace wubi {

namespace {

bool is_wubi_letter(char ch) noexcept {
    return ch >= 'a' && ch <= 'z';
}

bool is_punctuation_key(char ascii) noexcept {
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
    case '"':
    case '\'':
    case '[':
    case ']':
        return true;
    default:
        return false;
    }
}

} // namespace

WubiEngine::WubiEngine(const BinaryDict& dict, UserDict& user_dict, EngineConfig config)
    : dict_(dict), user_dict_(user_dict), config_(config) {
    if (config_.page_size == 0 || config_.page_size > 9) {
        config_.page_size = 5;
    }
}

void WubiEngine::set_config(const EngineConfig& cfg) {
    config_ = cfg;
    if (config_.page_size == 0 || config_.page_size > 9) {
        config_.page_size = 5;
    }
    refresh_candidates();
}

bool WubiEngine::should_eat_key(uint32_t vk, char ascii, bool shift, bool ctrl, bool alt, bool caps_lock) const noexcept {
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
        if (ascii >= '1' && ascii <= static_cast<char>('0' + config_.page_size)) {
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

    if (is_punctuation_key(ascii)) {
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
        highlight_index_ = 0;
        page_index_ = 0;
    }
    chinese_mode_ = !chinese_mode_;
    return build_action(true, std::move(commit), chinese_mode_ ? "中" : "英");
}

KeyAction WubiEngine::reset_composition(bool commit_raw) {
    std::string commit;
    if (commit_raw && !buffer_.empty()) {
        commit = buffer_;
    }
    buffer_.clear();
    candidates_.clear();
    highlight_index_ = 0;
    page_index_ = 0;
    return build_action(false, std::move(commit));
}

void WubiEngine::refresh_candidates() {
    if (buffer_.empty()) {
        candidates_.clear();
        highlight_index_ = 0;
        page_index_ = 0;
        return;
    }
    query_candidates();
}

KeyAction WubiEngine::handle_key(uint32_t vk, char ascii, bool shift, bool ctrl, bool alt, bool caps_lock) {
    if (ctrl || alt || !chinese_mode_ || caps_lock) {
        return build_action(false);
    }

    const bool is_alpha = (ascii >= 'a' && ascii <= 'z') || (ascii >= 'A' && ascii <= 'Z');
    const char lower = (ascii >= 'A' && ascii <= 'Z') ? static_cast<char>(ascii - 'A' + 'a') : ascii;

    // 0. Shift + Letter: pass through uppercase directly when idle, or commit top + uppercase when composing
    if (shift && is_alpha) {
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
        std::string commit;

        // Allow custom user codes longer than 4 only if user dict already matches or buffer < 4
        if (buffer_.size() >= 4 && config_.auto_commit_on_5th_key) {
            commit = commit_selected_or_clear();
        } else if (buffer_.size() >= 8) {
            commit = commit_selected_or_clear();
        }

        buffer_.push_back(lower);
        query_candidates();

        // Standard 86 Wubi: 4-code unique candidate auto-commits immediately
        const bool is_wildcard = buffer_.find('z') != std::string::npos;
        if (!is_wildcard && buffer_.size() == 4 && config_.auto_commit_unique_at_4 && candidates_.size() == 1) {
            commit += candidates_[0].text;
            buffer_.clear();
            candidates_.clear();
            highlight_index_ = 0;
            page_index_ = 0;
        }
        return build_action(true, std::move(commit));
    }

    // 2. Keys active only while composing
    if (!buffer_.empty()) {
        if (vk == static_cast<uint32_t>(KeyCode::Space)) {
            std::string commit = commit_selected_or_clear();
            return build_action(true, std::move(commit));
        }

        if (lower >= '1' && lower <= static_cast<char>('0' + config_.page_size)) {
            const size_t local_idx = static_cast<size_t>(lower - '1');
            const size_t abs_idx = page_index_ * config_.page_size + local_idx;
            if (abs_idx < candidates_.size()) {
                std::string commit = candidates_[abs_idx].text;
                buffer_.clear();
                candidates_.clear();
                highlight_index_ = 0;
                page_index_ = 0;
                return build_action(true, std::move(commit));
            }
            return build_action(true);
        }

        if (vk == static_cast<uint32_t>(KeyCode::Return)) {
            std::string commit = buffer_;
            buffer_.clear();
            candidates_.clear();
            highlight_index_ = 0;
            page_index_ = 0;
            return build_action(true, std::move(commit));
        }

        if (vk == static_cast<uint32_t>(KeyCode::Escape)) {
            buffer_.clear();
            candidates_.clear();
            highlight_index_ = 0;
            page_index_ = 0;
            return build_action(true);
        }

        if (vk == static_cast<uint32_t>(KeyCode::Backspace)) {
            buffer_.pop_back();
            refresh_candidates();
            return build_action(true);
        }

        const size_t total_pages = candidates_.empty()
                                       ? 0
                                       : (candidates_.size() + config_.page_size - 1) / config_.page_size;

        if (lower == '-' || vk == static_cast<uint32_t>(KeyCode::PageUp) ||
            vk == static_cast<uint32_t>(KeyCode::Left)) {
            if (page_index_ > 0) {
                --page_index_;
                highlight_index_ = page_index_ * config_.page_size;
            }
            return build_action(true);
        }

        if (lower == '=' || vk == static_cast<uint32_t>(KeyCode::PageDown) ||
            vk == static_cast<uint32_t>(KeyCode::Right)) {
            if (page_index_ + 1 < total_pages) {
                ++page_index_;
                highlight_index_ = page_index_ * config_.page_size;
            }
            return build_action(true);
        }

        if (vk == static_cast<uint32_t>(KeyCode::Up)) {
            if (!candidates_.empty()) {
                if (highlight_index_ == 0) {
                    highlight_index_ = candidates_.size() - 1;
                } else {
                    --highlight_index_;
                }
                page_index_ = highlight_index_ / config_.page_size;
            }
            return build_action(true);
        }

        if (vk == static_cast<uint32_t>(KeyCode::Down)) {
            if (!candidates_.empty()) {
                highlight_index_ = (highlight_index_ + 1) % candidates_.size();
                page_index_ = highlight_index_ / config_.page_size;
            }
            return build_action(true);
        }
    }

    // 3. Chinese punctuation mapping
    if (is_punctuation_key(ascii)) {
        std::string commit;
        if (!buffer_.empty()) {
            commit = commit_selected_or_clear();
        }
        commit += map_punctuation(ascii);
        return build_action(true, std::move(commit));
    }

    return build_action(false);
}

void WubiEngine::query_candidates() {
    candidates_.clear();
    highlight_index_ = 0;
    page_index_ = 0;

    if (buffer_.empty()) {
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

std::string WubiEngine::commit_selected_or_clear() {
    std::string commit;
    if (!candidates_.empty()) {
        const size_t idx = std::min(highlight_index_, candidates_.size() - 1);
        commit = candidates_[idx].text;
    }
    buffer_.clear();
    candidates_.clear();
    highlight_index_ = 0;
    page_index_ = 0;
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

KeyAction WubiEngine::build_action(bool consumed, std::string commit_text, std::string toast) const {
    KeyAction act;
    act.consumed = consumed;
    act.commit_text = std::move(commit_text);
    act.preedit = buffer_;
    act.total_candidates = candidates_.size();
    act.page_index = page_index_;
    act.total_pages = candidates_.empty()
                          ? 0
                          : (candidates_.size() + config_.page_size - 1) / config_.page_size;
    act.chinese_mode = chinese_mode_;
    act.status_toast = std::move(toast);

    const size_t start = page_index_ * config_.page_size;
    const size_t end = std::min(start + config_.page_size, candidates_.size());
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
