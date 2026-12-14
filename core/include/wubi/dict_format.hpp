#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wubi {

constexpr uint32_t kTotalSlots = 406900; // 25 + 25^2 + 25^3 + 25^4
constexpr std::array<uint32_t, 5> kSlotOffsets = {0, 0, 25, 650, 16275};
constexpr char kWbdicMagic[8] = {'W', 'B', 'D', 'I', 'C', '8', '6', '\0'};
constexpr uint32_t kWbdicVersion = 1;

struct WbdicHeader {
    char magic[8];
    uint32_t version;
    uint32_t slot_count;
    uint32_t candidate_count;
    uint32_t stem_count;
    uint32_t string_pool_bytes;
    uint32_t pad0;
    uint64_t slots_offset;
    uint64_t candidates_offset;
    uint64_t stems_offset;
    uint64_t string_pool_offset;
    uint64_t reserved;
};
static_assert(sizeof(WbdicHeader) == 72, "WbdicHeader must be 72 bytes");

struct SlotEntry {
    uint32_t entry_offset;
    uint32_t entry_count;
};
static_assert(sizeof(SlotEntry) == 8, "SlotEntry must be 8 bytes");

struct CandidateEntry {
    uint32_t text_offset;
    uint16_t text_len;
    uint16_t flags; // bit 0: is_single_char
    uint32_t weight;
};
static_assert(sizeof(CandidateEntry) == 12, "CandidateEntry must be 12 bytes");

struct StemEntry {
    uint32_t codepoint;
    char stem[4];
};
static_assert(sizeof(StemEntry) == 8, "StemEntry must be 8 bytes");

struct WildcardHit {
    std::string_view text;
    std::string code;
    uint32_t weight;
    bool is_single_char;
};

struct PrefixHit {
    std::string_view text;
    std::string suffix;
    uint32_t weight;
    bool is_single_char;
};

inline int32_t code_to_slot(std::string_view code) noexcept {
    if (code.empty() || code.size() > 4) {
        return -1;
    }
    uint32_t val = 0;
    for (unsigned char c : code) {
        if (c < 'a' || c > 'y') {
            return -1;
        }
        val = val * 25u + static_cast<uint32_t>(c - 'a');
    }
    return static_cast<int32_t>(kSlotOffsets[code.size()] + val);
}

class BinaryDict {
public:
    BinaryDict() = default;
    ~BinaryDict();

    BinaryDict(const BinaryDict&) = delete;
    BinaryDict& operator=(const BinaryDict&) = delete;
    BinaryDict(BinaryDict&& other) noexcept;
    BinaryDict& operator=(BinaryDict&& other) noexcept;

    bool load(const std::filesystem::path& path, std::string* error = nullptr);
    void unload() noexcept;
    bool is_loaded() const noexcept { return view_ != nullptr; }

    std::span<const CandidateEntry> lookup_exact(std::string_view code) const noexcept;
    std::string_view get_text(const CandidateEntry& entry) const noexcept;
    std::optional<std::string_view> lookup_stem(char32_t cp) const noexcept;
    void lookup_wildcard(std::string_view pattern,
                         size_t max_results,
                         std::vector<WildcardHit>& out) const;
    void lookup_prefix_completions(std::string_view prefix,
                                   size_t max_results,
                                   std::vector<PrefixHit>& out) const;

    uint32_t candidate_count() const noexcept { return header_ ? header_->candidate_count : 0; }
    uint32_t stem_count() const noexcept { return header_ ? header_->stem_count : 0; }

private:
    void swap(BinaryDict& other) noexcept;

    const uint8_t* view_ = nullptr;
    size_t file_size_ = 0;

    const WbdicHeader* header_ = nullptr;
    const SlotEntry* slots_ = nullptr;
    const CandidateEntry* candidates_ = nullptr;
    const StemEntry* stems_ = nullptr;
    const char* string_pool_ = nullptr;

#ifdef _WIN32
    void* file_handle_ = nullptr;
    void* mapping_handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};

} // namespace wubi
