#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace wubi {

struct FreqEntry {
    uint32_t count = 0;
    uint64_t last_tick = 0;
};

struct FreqStringHash {
    using is_transparent = void;
    size_t operator()(std::string_view sv) const noexcept {
        return std::hash<std::string_view>{}(sv);
    }
    size_t operator()(const std::string& s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};

class FreqStore {
public:
    bool load(const std::filesystem::path& path, std::string* error = nullptr);
    bool save(const std::filesystem::path& path, std::string* error = nullptr) const;
    bool reload_if_changed(const std::filesystem::path& path);

    void record(std::string_view code, std::string_view phrase);
    std::optional<FreqEntry> lookup(std::string_view code, std::string_view phrase) const;

    bool is_dirty() const noexcept { return dirty_; }
    void clear_dirty() noexcept { dirty_ = false; }
    const std::filesystem::path& loaded_path() const noexcept { return path_; }

private:
    using PhraseMap = std::unordered_map<std::string, FreqEntry, FreqStringHash, std::equal_to<>>;
    using CodeMap = std::unordered_map<std::string, PhraseMap, FreqStringHash, std::equal_to<>>;

    mutable CodeMap map_;
    mutable std::filesystem::path path_;
    mutable std::filesystem::file_time_type last_mtime_{};
    mutable bool has_mtime_ = false;
    mutable bool dirty_ = false;
    uint64_t tick_ = 0;
};

} // namespace wubi
