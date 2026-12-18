#include "wubi/freq_store.hpp"

#include "wubi/encoder.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <sstream>
#include <system_error>
#include <tuple>
#include <vector>

namespace wubi {

namespace {

constexpr size_t kMaxSavedFreqEntries = 5000;

void strip_utf8_bom(std::string& text) {
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
}

} // namespace

bool FreqStore::load(const std::filesystem::path& path, std::string* error) {
    map_.clear();
    path_ = path;
    has_mtime_ = false;
    dirty_ = false;
    tick_ = 0;

    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec)) {
        return true;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error) {
            *error = "无法打开选词频次文件: " + path.string();
        }
        return false;
    }
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    strip_utf8_bom(content);

    last_mtime_ = std::filesystem::last_write_time(path, ec);
    has_mtime_ = !ec;

    std::istringstream iss(content);
    std::string raw_line;
    while (std::getline(iss, raw_line)) {
        std::string line = trim_ascii_ws(raw_line);
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        const size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        const size_t t3 = line.find('\t', t2 + 1);
        if (t3 == std::string::npos) continue;

        std::string code = trim_ascii_ws(std::string_view(line).substr(0, t1));
        std::string phrase = trim_ascii_ws(std::string_view(line).substr(t1 + 1, t2 - t1 - 1));
        std::string count_s = trim_ascii_ws(std::string_view(line).substr(t2 + 1, t3 - t2 - 1));
        std::string tick_s = trim_ascii_ws(std::string_view(line).substr(t3 + 1));

        if (code.empty() || phrase.empty()) {
            continue;
        }
        uint32_t cnt = 0;
        uint64_t tk = 0;
        auto [c_ptr, c_ec] = std::from_chars(count_s.data(), count_s.data() + count_s.size(), cnt);
        auto [t_ptr, t_ec] = std::from_chars(tick_s.data(), tick_s.data() + tick_s.size(), tk);
        if (c_ec != std::errc{} || c_ptr != count_s.data() + count_s.size() ||
            t_ec != std::errc{} || t_ptr != tick_s.data() + tick_s.size() || cnt == 0) {
            continue;
        }

        auto& entry = map_[code][phrase];
        if (tk >= entry.last_tick) {
            entry.count = cnt;
            entry.last_tick = tk;
        }
        if (tk > tick_) {
            tick_ = tk;
        }
    }

    return true;
}

bool FreqStore::save(const std::filesystem::path& path, std::string* error) const {
    if (path.empty()) {
        return false;
    }

    struct FlatRow {
        std::string code;
        std::string phrase;
        uint32_t count;
        uint64_t last_tick;
    };
    std::vector<FlatRow> rows;
    for (const auto& [code, pmap] : map_) {
        for (const auto& [phrase, entry] : pmap) {
            if (entry.count > 0) {
                rows.push_back(FlatRow{code, phrase, entry.count, entry.last_tick});
            }
        }
    }

    if (rows.size() > kMaxSavedFreqEntries) {
        std::sort(rows.begin(), rows.end(), [](const FlatRow& a, const FlatRow& b) {
            return std::tie(a.last_tick, a.count) > std::tie(b.last_tick, b.count);
        });
        rows.resize(kMaxSavedFreqEntries);
        map_.clear();
        for (const auto& r : rows) {
            map_[r.code][r.phrase] = FreqEntry{r.count, r.last_tick};
        }
    } else {
        std::sort(rows.begin(), rows.end(), [](const FlatRow& a, const FlatRow& b) {
            return std::tie(a.code, b.count, b.last_tick) < std::tie(b.code, a.count, a.last_tick);
        });
    }

    std::error_code ec;
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (error) {
            *error = "无法写入选词频次文件: " + path.string();
        }
        return false;
    }

    out << "# Udon Wubi86 Collision Frequency Store (UTF-8, LF)\n";
    out << "# Format: code<TAB>phrase<TAB>count<TAB>last_tick\n";
    for (const auto& r : rows) {
        out << r.code << '\t' << r.phrase << '\t' << r.count << '\t' << r.last_tick << '\n';
    }
    if (!out.good()) {
        if (error) {
            *error = "写入选词频次文件失败: " + path.string();
        }
        return false;
    }
    out.close();

    path_ = path;
    last_mtime_ = std::filesystem::last_write_time(path, ec);
    has_mtime_ = !ec;
    dirty_ = false;
    return true;
}

bool FreqStore::reload_if_changed(const std::filesystem::path& path) {
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (!exists) {
        if (path != path_ || !map_.empty() || has_mtime_) {
            return load(path, nullptr);
        }
        return false;
    }
    const auto mtime = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return false;
    }
    if (path != path_ || !has_mtime_ || mtime != last_mtime_) {
        return load(path, nullptr);
    }
    return false;
}

void FreqStore::record(std::string_view code, std::string_view phrase) {
    if (code.empty() || phrase.empty()) {
        return;
    }
    auto it_code = map_.find(code);
    if (it_code == map_.end()) {
        it_code = map_.emplace(std::string(code), PhraseMap{}).first;
    }
    auto it_phrase = it_code->second.find(phrase);
    if (it_phrase == it_code->second.end()) {
        it_phrase = it_code->second.emplace(std::string(phrase), FreqEntry{}).first;
    }
    if (it_phrase->second.count < UINT32_MAX) {
        ++it_phrase->second.count;
    }
    it_phrase->second.last_tick = ++tick_;
    dirty_ = true;
}

std::optional<FreqEntry> FreqStore::lookup(std::string_view code, std::string_view phrase) const {
    const auto it_code = map_.find(code);
    if (it_code == map_.end()) {
        return std::nullopt;
    }
    const auto it_phrase = it_code->second.find(phrase);
    if (it_phrase == it_code->second.end()) {
        return std::nullopt;
    }
    return it_phrase->second;
}

} // namespace wubi
