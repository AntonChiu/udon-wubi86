#include "wubi/user_dict.hpp"

#include "wubi/encoder.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace wubi {

namespace {

bool is_valid_custom_code(std::string_view code) noexcept {
    if (code.empty() || code.size() > 8) {
        return false;
    }
    for (unsigned char c : code) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!ok) {
            return false;
        }
    }
    return true;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool wildcard_match(std::string_view pattern, std::string_view code) noexcept {
    if (pattern.size() != code.size()) {
        return false;
    }
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] != 'z' && pattern[i] != code[i]) {
            return false;
        }
    }
    return true;
}

void strip_utf8_bom(std::string& line) {
    if (line.size() >= 3 &&
        static_cast<unsigned char>(line[0]) == 0xEF &&
        static_cast<unsigned char>(line[1]) == 0xBB &&
        static_cast<unsigned char>(line[2]) == 0xBF) {
        line.erase(0, 3);
    }
}

} // namespace

bool UserDict::load(const std::filesystem::path& path, const BinaryDict& dict, std::string* error) {
    path_ = path;
    ordered_.clear();
    by_code_.clear();
    next_priority_ = 1;

    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        // Ensure parent directory exists and write an initial template file
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        save(path, nullptr);
        last_mtime_ = std::filesystem::last_write_time(path, ec);
        has_mtime_ = !ec;
        return true;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error) {
            *error = "无法打开用户词库文件: " + path.string();
        }
        return false;
    }

    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    strip_utf8_bom(content);

    std::istringstream iss(content);
    std::string raw_line;
    bool needs_resave = false;

    while (std::getline(iss, raw_line)) {
        std::string line = trim_ascii_ws(raw_line);
        if (line.empty() || line[0] == '#') {
            continue;
        }

        std::string phrase;
        std::string code;
        bool custom_code = false;

        const size_t tab_pos = line.find('\t');
        const size_t eq_pos = line.find('=');

        if (tab_pos != std::string::npos) {
            phrase = trim_ascii_ws(std::string_view(line).substr(0, tab_pos));
            code = to_lower_ascii(trim_ascii_ws(std::string_view(line).substr(tab_pos + 1)));
            custom_code = true;
            if (!is_valid_custom_code(code)) {
                continue;
            }
        } else if (eq_pos != std::string::npos) {
            code = to_lower_ascii(trim_ascii_ws(std::string_view(line).substr(0, eq_pos)));
            phrase = trim_ascii_ws(std::string_view(line).substr(eq_pos + 1));
            custom_code = true;
            if (!is_valid_custom_code(code)) {
                continue;
            }
        } else {
            phrase = line;
            const auto enc = encode_phrase_86(dict, phrase);
            if (!enc.ok) {
                continue;
            }
            code = enc.code;
            custom_code = false;
            needs_resave = true;
        }

        if (!phrase.empty() && !code.empty()) {
            // Check if this phrase's auto-code matches; mark custom_code accurately if it differs
            if (custom_code) {
                const auto enc = encode_phrase_86(dict, phrase);
                if (enc.ok && enc.code == code) {
                    // Preserve explicit custom flag only if user explicitly wrote code=phrase or differed
                    custom_code = (eq_pos != std::string::npos);
                }
            }
            insert_entry(std::move(phrase), std::move(code), custom_code, nullptr);
        }
    }

    last_mtime_ = std::filesystem::last_write_time(path, ec);
    has_mtime_ = !ec;

    if (needs_resave) {
        save(path, nullptr);
    }
    return true;
}

bool UserDict::save(const std::filesystem::path& path, std::string* error) const {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (error) {
            *error = "无法写入用户词库文件: " + path.string();
        }
        return false;
    }

    out << "# 乌冬五笔86 自定义词库 (UTF-8)\n"
        << "# 支持三种格式：\n"
        << "#   1) 词组\\t编码    (标准格式)\n"
        << "#   2) 编码=词组     (自定义简码/重码覆盖)\n"
        << "#   3) 词组          (保存或加载时自动按86五笔规则生成编码)\n"
        << "# 示例：\n"
        << "# 哈基米\\tkaoy\n"
        << "# 乌冬五笔\\tqtgt\n\n";

    for (const auto& entry : ordered_) {
        if (entry.custom_code) {
            out << entry.code << '=' << entry.phrase << '\n';
        } else {
            out << entry.phrase << '\t' << entry.code << '\n';
        }
    }
    out.flush();
    if (!out) {
        if (error) {
            *error = "写入用户词库失败: " + path.string();
        }
        return false;
    }
    return true;
}

bool UserDict::reload_if_changed(const std::filesystem::path& path, const BinaryDict& dict) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return false;
    }
    const auto mtime = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return false;
    }
    if (has_mtime_ && mtime == last_mtime_) {
        return false;
    }
    return load(path, dict, nullptr);
}

AddPhraseResult UserDict::add_phrase(std::string_view phrase_sv,
                                     std::string_view optional_custom_code_sv,
                                     const BinaryDict& dict) {
    AddPhraseResult res;
    std::string phrase = trim_ascii_ws(phrase_sv);
    if (phrase.empty()) {
        res.error = "词组不能为空";
        return res;
    }

    std::string custom_code = to_lower_ascii(trim_ascii_ws(optional_custom_code_sv));
    std::string final_code;
    bool is_custom = false;

    if (!custom_code.empty()) {
        if (!is_valid_custom_code(custom_code)) {
            res.error = "自定义编码只支持 1~8 位小写字母或数字";
            return res;
        }
        final_code = custom_code;
        is_custom = true;
    } else {
        const auto enc = encode_phrase_86(dict, phrase);
        if (!enc.ok) {
            res.error = enc.error;
            return res;
        }
        final_code = enc.code;
        is_custom = false;
    }

    bool existed = false;
    insert_entry(phrase, final_code, is_custom, &existed);

    if (!path_.empty()) {
        std::string save_err;
        if (!save(path_, &save_err)) {
            res.error = save_err;
            return res;
        }
        std::error_code ec;
        last_mtime_ = std::filesystem::last_write_time(path_, ec);
        has_mtime_ = !ec;
    }

    res.ok = true;
    res.final_code = final_code;
    res.already_existed = existed;
    return res;
}

bool UserDict::remove_phrase(std::string_view phrase_sv, std::string_view code_sv) {
    const std::string phrase = trim_ascii_ws(phrase_sv);
    const std::string code = to_lower_ascii(trim_ascii_ws(code_sv));

    const size_t before = ordered_.size();
    ordered_.erase(
        std::remove_if(ordered_.begin(), ordered_.end(), [&](const UserPhrase& p) {
            return p.phrase == phrase && (code.empty() || p.code == code);
        }),
        ordered_.end());

    if (ordered_.size() == before) {
        return false;
    }
    rebuild_index();

    if (!path_.empty()) {
        save(path_, nullptr);
        std::error_code ec;
        last_mtime_ = std::filesystem::last_write_time(path_, ec);
        has_mtime_ = !ec;
    }
    return true;
}

BulkAddResult UserDict::bulk_add_text(std::string_view multiline_text, const BinaryDict& dict) {
    BulkAddResult bulk;
    std::string text(multiline_text);
    strip_utf8_bom(text);

    std::istringstream iss(text);
    std::string raw_line;
    while (std::getline(iss, raw_line)) {
        std::string line = trim_ascii_ws(raw_line);
        if (line.empty() || line[0] == '#') {
            continue;
        }

        std::string phrase;
        std::string code;
        const size_t tab_pos = line.find('\t');
        const size_t eq_pos = line.find('=');

        if (tab_pos != std::string::npos) {
            phrase = trim_ascii_ws(std::string_view(line).substr(0, tab_pos));
            code = trim_ascii_ws(std::string_view(line).substr(tab_pos + 1));
        } else if (eq_pos != std::string::npos) {
            code = trim_ascii_ws(std::string_view(line).substr(0, eq_pos));
            phrase = trim_ascii_ws(std::string_view(line).substr(eq_pos + 1));
        } else {
            phrase = line;
        }

        std::string final_code;
        bool is_custom = false;
        if (!code.empty()) {
            final_code = to_lower_ascii(code);
            if (!is_valid_custom_code(final_code)) {
                ++bulk.skipped_count;
                bulk.errors.push_back("无效编码: " + line);
                continue;
            }
            is_custom = true;
        } else {
            const auto enc = encode_phrase_86(dict, phrase);
            if (!enc.ok) {
                ++bulk.skipped_count;
                bulk.errors.push_back(phrase + ": " + enc.error);
                continue;
            }
            final_code = enc.code;
        }

        bool existed = false;
        if (insert_entry(phrase, final_code, is_custom, &existed) && !existed) {
            ++bulk.added_count;
        } else {
            ++bulk.skipped_count;
        }
    }

    if (bulk.added_count > 0 && !path_.empty()) {
        save(path_, nullptr);
        std::error_code ec;
        last_mtime_ = std::filesystem::last_write_time(path_, ec);
        has_mtime_ = !ec;
    }
    return bulk;
}

std::vector<UserPhrase> UserDict::lookup(std::string_view code) const {
    const auto it = by_code_.find(std::string(code));
    if (it == by_code_.end()) {
        return {};
    }
    return it->second;
}

std::vector<UserPhrase> UserDict::lookup_prefix(std::string_view prefix, size_t max_code_len) const {
    std::vector<UserPhrase> hits;
    if (prefix.empty()) {
        return hits;
    }
    for (const auto& entry : ordered_) {
        if (entry.code.size() > prefix.size() &&
            (max_code_len == 0 || entry.code.size() <= max_code_len) &&
            entry.code.starts_with(prefix)) {
            hits.push_back(entry);
        }
    }
    std::sort(hits.begin(), hits.end(), [](const UserPhrase& a, const UserPhrase& b) {
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        return a.code.size() < b.code.size();
    });
    return hits;
}

std::vector<UserPhrase> UserDict::lookup_wildcard(std::string_view pattern) const {
    std::vector<UserPhrase> hits;
    for (const auto& entry : ordered_) {
        if (wildcard_match(pattern, entry.code)) {
            hits.push_back(entry);
        }
    }
    return hits;
}

bool UserDict::insert_entry(std::string phrase, std::string code, bool custom_code, bool* already_existed) {
    for (auto& existing : ordered_) {
        if (existing.phrase == phrase && existing.code == code) {
            existing.custom_code = custom_code;
            existing.priority = next_priority_++;
            rebuild_index();
            if (already_existed) {
                *already_existed = true;
            }
            return true;
        }
    }

    UserPhrase entry;
    entry.phrase = std::move(phrase);
    entry.code = std::move(code);
    entry.custom_code = custom_code;
    entry.priority = next_priority_++;
    ordered_.push_back(std::move(entry));
    rebuild_index();
    if (already_existed) {
        *already_existed = false;
    }
    return true;
}

void UserDict::rebuild_index() {
    by_code_.clear();
    for (const auto& entry : ordered_) {
        by_code_[entry.code].push_back(entry);
    }
    for (auto& [code, vec] : by_code_) {
        std::sort(vec.begin(), vec.end(), [](const UserPhrase& a, const UserPhrase& b) {
            return a.priority > b.priority;
        });
    }
}

} // namespace wubi
