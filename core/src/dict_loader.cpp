#include "wubi/dict_format.hpp"

#include <algorithm>
#include <array>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace wubi {

BinaryDict::~BinaryDict() {
    unload();
}

BinaryDict::BinaryDict(BinaryDict&& other) noexcept {
    swap(other);
}

BinaryDict& BinaryDict::operator=(BinaryDict&& other) noexcept {
    if (this != &other) {
        unload();
        swap(other);
    }
    return *this;
}

void BinaryDict::swap(BinaryDict& other) noexcept {
    std::swap(view_, other.view_);
    std::swap(file_size_, other.file_size_);
    std::swap(header_, other.header_);
    std::swap(slots_, other.slots_);
    std::swap(candidates_, other.candidates_);
    std::swap(stems_, other.stems_);
    std::swap(string_pool_, other.string_pool_);
#ifdef _WIN32
    std::swap(file_handle_, other.file_handle_);
    std::swap(mapping_handle_, other.mapping_handle_);
#else
    std::swap(fd_, other.fd_);
#endif
}

void BinaryDict::unload() noexcept {
#ifdef _WIN32
    if (view_ != nullptr) {
        UnmapViewOfFile(view_);
        view_ = nullptr;
    }
    if (mapping_handle_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(mapping_handle_));
        mapping_handle_ = nullptr;
    }
    if (file_handle_ != nullptr && file_handle_ != INVALID_HANDLE_VALUE) {
        CloseHandle(static_cast<HANDLE>(file_handle_));
        file_handle_ = nullptr;
    }
#else
    if (view_ != nullptr) {
        munmap(const_cast<uint8_t*>(view_), file_size_);
        view_ = nullptr;
    }
    if (fd_ >= 0) {
        close(fd_);
        fd_ = -1;
    }
#endif
    file_size_ = 0;
    header_ = nullptr;
    slots_ = nullptr;
    candidates_ = nullptr;
    stems_ = nullptr;
    string_pool_ = nullptr;
}

bool BinaryDict::load(const std::filesystem::path& path, std::string* error) {
    unload();

#ifdef _WIN32
    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        if (error) {
            *error = "Cannot open dictionary file: " + path.string();
        }
        return false;
    }

    LARGE_INTEGER li{};
    if (!GetFileSizeEx(hFile, &li) || li.QuadPart < static_cast<LONGLONG>(sizeof(WbdicHeader))) {
        CloseHandle(hFile);
        if (error) {
            *error = "Dictionary file is empty or too small";
        }
        return false;
    }

    HANDLE hMap = CreateFileMappingW(hFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!hMap) {
        CloseHandle(hFile);
        if (error) {
            *error = "CreateFileMappingW failed";
        }
        return false;
    }

    const void* mapped = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
    if (!mapped) {
        CloseHandle(hMap);
        CloseHandle(hFile);
        if (error) {
            *error = "MapViewOfFile failed";
        }
        return false;
    }

    file_handle_ = hFile;
    mapping_handle_ = hMap;
    view_ = static_cast<const uint8_t*>(mapped);
    file_size_ = static_cast<size_t>(li.QuadPart);
#else
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        if (error) {
            *error = "Cannot open dictionary file: " + path.string();
        }
        return false;
    }
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(WbdicHeader))) {
        close(fd);
        if (error) {
            *error = "Dictionary file is empty or too small";
        }
        return false;
    }
    void* mapped = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    if (mapped == MAP_FAILED) {
        close(fd);
        if (error) {
            *error = "mmap failed";
        }
        return false;
    }
    fd_ = fd;
    view_ = static_cast<const uint8_t*>(mapped);
    file_size_ = static_cast<size_t>(st.st_size);
#endif

    const auto* hdr = reinterpret_cast<const WbdicHeader*>(view_);
    if (std::memcmp(hdr->magic, kWbdicMagic, sizeof(kWbdicMagic)) != 0 ||
        hdr->version != kWbdicVersion ||
        hdr->slot_count != kTotalSlots) {
        unload();
        if (error) {
            *error = "Invalid WBDIC header or version mismatch";
        }
        return false;
    }

    const uint64_t slots_end = hdr->slots_offset + uint64_t(hdr->slot_count) * sizeof(SlotEntry);
    const uint64_t cands_end = hdr->candidates_offset + uint64_t(hdr->candidate_count) * sizeof(CandidateEntry);
    const uint64_t stems_end = hdr->stems_offset + uint64_t(hdr->stem_count) * sizeof(StemEntry);
    const uint64_t pool_end = hdr->string_pool_offset + uint64_t(hdr->string_pool_bytes);
    if (slots_end > file_size_ || cands_end > file_size_ || stems_end > file_size_ || pool_end > file_size_) {
        unload();
        if (error) {
            *error = "Corrupted WBDIC section bounds";
        }
        return false;
    }

    header_ = hdr;
    slots_ = reinterpret_cast<const SlotEntry*>(view_ + hdr->slots_offset);
    candidates_ = reinterpret_cast<const CandidateEntry*>(view_ + hdr->candidates_offset);
    stems_ = reinterpret_cast<const StemEntry*>(view_ + hdr->stems_offset);
    string_pool_ = reinterpret_cast<const char*>(view_ + hdr->string_pool_offset);
    return true;
}

std::span<const CandidateEntry> BinaryDict::lookup_exact(std::string_view code) const noexcept {
    if (!header_) {
        return {};
    }
    const int32_t slot_idx = code_to_slot(code);
    if (slot_idx < 0 || static_cast<uint32_t>(slot_idx) >= header_->slot_count) {
        return {};
    }
    const SlotEntry& slot = slots_[slot_idx];
    if (slot.entry_count == 0) {
        return {};
    }
    const uint64_t end = uint64_t(slot.entry_offset) + uint64_t(slot.entry_count);
    if (end > header_->candidate_count) {
        return {};
    }
    return {candidates_ + slot.entry_offset, slot.entry_count};
}

std::string_view BinaryDict::get_text(const CandidateEntry& entry) const noexcept {
    if (!header_) {
        return {};
    }
    const uint64_t end = uint64_t(entry.text_offset) + uint64_t(entry.text_len);
    if (end > header_->string_pool_bytes) {
        return {};
    }
    return {string_pool_ + entry.text_offset, entry.text_len};
}

std::optional<std::string_view> BinaryDict::lookup_stem(char32_t cp) const noexcept {
    if (!header_ || header_->stem_count == 0) {
        return std::nullopt;
    }
    const uint32_t key = static_cast<uint32_t>(cp);
    const StemEntry* begin = stems_;
    const StemEntry* end = stems_ + header_->stem_count;
    const StemEntry* it = std::lower_bound(
        begin,
        end,
        key,
        [](const StemEntry& item, uint32_t target) { return item.codepoint < target; });
    if (it == end || it->codepoint != key) {
        return std::nullopt;
    }
    size_t len = 0;
    while (len < 4 && it->stem[len] != '\0') {
        ++len;
    }
    return std::string_view(it->stem, len);
}

void BinaryDict::lookup_wildcard(std::string_view pattern,
                                 size_t max_results,
                                 std::vector<WildcardHit>& out) const {
    out.clear();
    if (!header_ || pattern.empty() || pattern.size() > 4) {
        return;
    }

    std::array<int, 4> z_positions{};
    int z_count = 0;
    for (size_t i = 0; i < pattern.size(); ++i) {
        const char ch = pattern[i];
        if (ch == 'z') {
            z_positions[z_count++] = static_cast<int>(i);
        } else if (ch < 'a' || ch > 'y') {
            return;
        }
    }

    std::string probe(pattern);
    std::vector<WildcardHit> hits;
    hits.reserve(std::min<size_t>(max_results * 4, 512));

    auto collect_probe = [&]() {
        const auto entries = lookup_exact(probe);
        for (const auto& e : entries) {
            hits.push_back(WildcardHit{
                get_text(e),
                probe,
                e.weight,
                (e.flags & 1u) != 0,
            });
        }
    };

    if (z_count == 0) {
        collect_probe();
    } else if (z_count == 1) {
        for (char c = 'a'; c <= 'y'; ++c) {
            probe[z_positions[0]] = c;
            collect_probe();
        }
    } else if (z_count == 2) {
        for (char c1 = 'a'; c1 <= 'y'; ++c1) {
            probe[z_positions[0]] = c1;
            for (char c2 = 'a'; c2 <= 'y'; ++c2) {
                probe[z_positions[1]] = c2;
                collect_probe();
            }
        }
    } else {
        // 3 or 4 wildcards: cap at length <= 3 or sample by scanning first level
        const size_t limit_scan = 2000;
        for (char c1 = 'a'; c1 <= 'y' && hits.size() < limit_scan; ++c1) {
            probe[z_positions[0]] = c1;
            for (char c2 = 'a'; c2 <= 'y' && hits.size() < limit_scan; ++c2) {
                probe[z_positions[1]] = c2;
                for (char c3 = 'a'; c3 <= 'y' && hits.size() < limit_scan; ++c3) {
                    probe[z_positions[2]] = c3;
                    if (z_count == 3) {
                        collect_probe();
                    } else {
                        for (char c4 = 'a'; c4 <= 'y' && hits.size() < limit_scan; ++c4) {
                            probe[z_positions[3]] = c4;
                            collect_probe();
                        }
                    }
                }
            }
        }
    }

    std::sort(hits.begin(), hits.end(), [](const WildcardHit& a, const WildcardHit& b) {
        if (a.weight != b.weight) {
            return a.weight > b.weight;
        }
        return a.code < b.code;
    });

    for (const auto& h : hits) {
        bool dup = false;
        for (const auto& kept : out) {
            if (kept.text == h.text) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            out.push_back(h);
            if (out.size() >= max_results) {
                break;
            }
        }
    }
}

void BinaryDict::lookup_prefix_completions(std::string_view prefix,
                                           size_t max_results,
                                           std::vector<PrefixHit>& out) const {
    out.clear();
    if (!header_ || prefix.empty() || prefix.size() > 3 || max_results == 0) {
        return;
    }
    for (unsigned char c : prefix) {
        if (c < 'a' || c > 'y') {
            return;
        }
    }

    std::vector<PrefixHit> hits;
    hits.reserve(std::min<size_t>(max_results * 4, 512));

    auto collect_slot = [&](int32_t slot_idx, std::string_view suffix) {
        if (slot_idx < 0 || static_cast<uint32_t>(slot_idx) >= header_->slot_count) {
            return;
        }
        const SlotEntry& slot = slots_[slot_idx];
        if (slot.entry_count == 0) {
            return;
        }
        const uint64_t end = uint64_t(slot.entry_offset) + uint64_t(slot.entry_count);
        if (end > header_->candidate_count) {
            return;
        }
        // Take up to top 2 entries per extension slot since each slot is pre-sorted by weight
        const uint32_t take = std::min<uint32_t>(slot.entry_count, 2);
        for (uint32_t i = 0; i < take; ++i) {
            const auto& e = candidates_[slot.entry_offset + i];
            hits.push_back(PrefixHit{
                get_text(e),
                std::string(suffix),
                e.weight,
                (e.flags & 1u) != 0,
            });
        }
    };

    if (prefix.size() == 1 || prefix.size() == 3) {
        // Scan contiguous 25 slots: 1-char -> 2-code completions; 3-char -> 4-code completions
        std::string first_code(prefix);
        first_code.push_back('a');
        const int32_t base_slot = code_to_slot(first_code);
        if (base_slot >= 0) {
            char suffix[1] = {'a'};
            for (int i = 0; i < 25; ++i) {
                suffix[0] = static_cast<char>('a' + i);
                collect_slot(base_slot + i, std::string_view(suffix, 1));
            }
        }
    } else {
        // Length 2 prefix: contiguous 25 length-3 slots + contiguous 625 length-4 slots
        std::string first3(prefix);
        first3.push_back('a');
        const int32_t base3 = code_to_slot(first3);
        if (base3 >= 0) {
            char s1[1] = {'a'};
            for (int i = 0; i < 25; ++i) {
                s1[0] = static_cast<char>('a' + i);
                collect_slot(base3 + i, std::string_view(s1, 1));
            }
        }

        std::string first4(prefix);
        first4 += "aa";
        const int32_t base4 = code_to_slot(first4);
        if (base4 >= 0) {
            char s2[2] = {'a', 'a'};
            int offset = 0;
            for (int i = 0; i < 25; ++i) {
                s2[0] = static_cast<char>('a' + i);
                for (int j = 0; j < 25; ++j) {
                    s2[1] = static_cast<char>('a' + j);
                    collect_slot(base4 + offset++, std::string_view(s2, 2));
                }
            }
        }
    }

    std::sort(hits.begin(), hits.end(), [](const PrefixHit& a, const PrefixHit& b) {
        if (a.weight != b.weight) {
            return a.weight > b.weight;
        }
        if (a.suffix.size() != b.suffix.size()) {
            return a.suffix.size() < b.suffix.size();
        }
        return a.suffix < b.suffix;
    });

    for (const auto& h : hits) {
        bool dup = false;
        for (const auto& kept : out) {
            if (kept.text == h.text) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            out.push_back(h);
            if (out.size() >= max_results) {
                break;
            }
        }
    }
}

} // namespace wubi
