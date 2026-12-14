#pragma once

#include "wubi/dict_format.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wubi {

struct UserPhrase {
    std::string phrase;
    std::string code;
    bool custom_code = false;
    uint32_t priority = 0;
};

struct AddPhraseResult {
    bool ok = false;
    std::string final_code;
    std::string error;
    bool already_existed = false;
};

struct BulkAddResult {
    size_t added_count = 0;
    size_t skipped_count = 0;
    std::vector<std::string> errors;
};

class UserDict {
public:
    bool load(const std::filesystem::path& path, const BinaryDict& dict, std::string* error = nullptr);
    bool save(const std::filesystem::path& path, std::string* error = nullptr) const;
    bool reload_if_changed(const std::filesystem::path& path, const BinaryDict& dict);

    AddPhraseResult add_phrase(std::string_view phrase,
                               std::string_view optional_custom_code,
                               const BinaryDict& dict);

    bool remove_phrase(std::string_view phrase, std::string_view code);

    BulkAddResult bulk_add_text(std::string_view multiline_text, const BinaryDict& dict);

    std::vector<UserPhrase> lookup(std::string_view code) const;
    std::vector<UserPhrase> lookup_prefix(std::string_view prefix, size_t max_code_len = 0) const;
    std::vector<UserPhrase> lookup_wildcard(std::string_view pattern) const;
    const std::vector<UserPhrase>& all_phrases() const noexcept { return ordered_; }

    const std::filesystem::path& loaded_path() const noexcept { return path_; }

private:
    bool insert_entry(std::string phrase, std::string code, bool custom_code, bool* already_existed = nullptr);
    void rebuild_index();

    std::filesystem::path path_;
    std::filesystem::file_time_type last_mtime_{};
    bool has_mtime_ = false;
    uint32_t next_priority_ = 1;

    std::vector<UserPhrase> ordered_;
    std::unordered_map<std::string, std::vector<UserPhrase>> by_code_;
};

} // namespace wubi
