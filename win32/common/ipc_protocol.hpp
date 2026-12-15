#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace wubi::ipc {

constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\UdonWubi86_IPC";
constexpr uint32_t kProtoVersionMin = 2;
constexpr uint32_t kProtoVersion = 3;

enum class MsgType : uint16_t {
    Ping = 1,
    KeyEvent = 2,
    ToggleMode = 3,
    FocusLost = 4,
    UpdateCaret = 5,
    ReloadUserDict = 6,
    OpenQuickAdd = 7,
    AddPhrase = 8,
    TipActivated = 9,
    TipDeactivated = 10,
    TogglePunctuation = 11,
    ResetComposition = 12,
    FlipPage = 13,
};

struct Request {
    MsgType type = MsgType::Ping;
    uint32_t vk = 0;
    char ascii = 0;
    uint8_t modifiers = 0; // bit0=shift, bit1=ctrl, bit2=alt, bit3=caps_lock, bit4=after_digit
    int32_t caret_x = 0;
    int32_t caret_y = 0;
    int32_t caret_h = 20;
    std::string str1;
    std::string str2;
};

struct CandidateWire {
    std::string text;
    std::string code_hint;
    bool is_user_phrase = false;
};

struct Response {
    bool ok = true;
    bool consumed = false;
    bool chinese_mode = true;
    bool caps_lock = false;
    bool chinese_punctuation = true;
    std::string commit_text;
    std::string preedit;
    uint32_t page_index = 0;
    uint32_t total_pages = 0;
    uint32_t highlight_index = 0;
    std::string status_toast;
    std::string info_text;
    std::vector<CandidateWire> candidates;
};

namespace detail {

inline void append_u8(std::vector<uint8_t>& buf, uint8_t v) {
    buf.push_back(v);
}

inline void append_u16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

inline void append_u32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

inline void append_i32(std::vector<uint8_t>& buf, int32_t v) {
    append_u32(buf, static_cast<uint32_t>(v));
}

inline void append_str(std::vector<uint8_t>& buf, const std::string& s) {
    const uint32_t len = static_cast<uint32_t>(s.size());
    append_u32(buf, len);
    buf.insert(buf.end(), s.begin(), s.end());
}

inline bool read_u8(const uint8_t*& p, const uint8_t* end, uint8_t& out) {
    if (p + 1 > end) return false;
    out = *p++;
    return true;
}

inline bool read_u16(const uint8_t*& p, const uint8_t* end, uint16_t& out) {
    if (p + 2 > end) return false;
    out = static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
    p += 2;
    return true;
}

inline bool read_u32(const uint8_t*& p, const uint8_t* end, uint32_t& out) {
    if (p + 4 > end) return false;
    out = static_cast<uint32_t>(p[0]) |
          (static_cast<uint32_t>(p[1]) << 8) |
          (static_cast<uint32_t>(p[2]) << 16) |
          (static_cast<uint32_t>(p[3]) << 24);
    p += 4;
    return true;
}

inline bool read_i32(const uint8_t*& p, const uint8_t* end, int32_t& out) {
    uint32_t u = 0;
    if (!read_u32(p, end, u)) return false;
    out = static_cast<int32_t>(u);
    return true;
}

inline bool read_str(const uint8_t*& p, const uint8_t* end, std::string& out) {
    uint32_t len = 0;
    if (!read_u32(p, end, len)) return false;
    if (len > static_cast<uint32_t>(end - p)) return false;
    out.assign(reinterpret_cast<const char*>(p), len);
    p += len;
    return true;
}

} // namespace detail

inline std::vector<uint8_t> serialize_request(const Request& req) {
    std::vector<uint8_t> buf;
    buf.reserve(48 + req.str1.size() + req.str2.size());
    detail::append_u32(buf, kProtoVersion);
    detail::append_u16(buf, static_cast<uint16_t>(req.type));
    detail::append_u32(buf, req.vk);
    detail::append_u8(buf, static_cast<uint8_t>(req.ascii));
    detail::append_u8(buf, req.modifiers);
    detail::append_i32(buf, req.caret_x);
    detail::append_i32(buf, req.caret_y);
    detail::append_i32(buf, req.caret_h);
    detail::append_str(buf, req.str1);
    detail::append_str(buf, req.str2);
    return buf;
}

inline bool deserialize_request(const uint8_t* data, size_t len, Request& req, uint32_t* out_version) {
    const uint8_t* p = data;
    const uint8_t* end = data + len;
    uint32_t ver = 0;
    uint16_t type = 0;
    uint8_t ascii = 0;
    if (!detail::read_u32(p, end, ver) || ver < kProtoVersionMin || ver > kProtoVersion) return false;
    if (out_version) {
        *out_version = ver;
    }
    if (!detail::read_u16(p, end, type)) return false;
    req.type = static_cast<MsgType>(type);
    if (!detail::read_u32(p, end, req.vk)) return false;
    if (!detail::read_u8(p, end, ascii)) return false;
    req.ascii = static_cast<char>(ascii);
    if (!detail::read_u8(p, end, req.modifiers)) return false;
    if (!detail::read_i32(p, end, req.caret_x)) return false;
    if (!detail::read_i32(p, end, req.caret_y)) return false;
    if (!detail::read_i32(p, end, req.caret_h)) return false;
    if (!detail::read_str(p, end, req.str1)) return false;
    if (!detail::read_str(p, end, req.str2)) return false;
    return true;
}

inline bool deserialize_request(const uint8_t* data, size_t len, Request& req) {
    return deserialize_request(data, len, req, nullptr);
}

inline std::vector<uint8_t> serialize_response(const Response& resp, uint32_t proto_ver = kProtoVersion) {
    if (proto_ver < kProtoVersionMin) {
        proto_ver = kProtoVersionMin;
    } else if (proto_ver > kProtoVersion) {
        proto_ver = kProtoVersion;
    }
    std::vector<uint8_t> buf;
    buf.reserve(128);
    detail::append_u32(buf, proto_ver);
    detail::append_u8(buf, resp.ok ? 1 : 0);
    detail::append_u8(buf, resp.consumed ? 1 : 0);
    detail::append_u8(buf, resp.chinese_mode ? 1 : 0);
    detail::append_u8(buf, resp.caps_lock ? 1 : 0);
    if (proto_ver >= 3) {
        detail::append_u8(buf, resp.chinese_punctuation ? 1 : 0);
    }
    detail::append_str(buf, resp.commit_text);
    detail::append_str(buf, resp.preedit);
    detail::append_u32(buf, resp.page_index);
    detail::append_u32(buf, resp.total_pages);
    detail::append_u32(buf, resp.highlight_index);
    detail::append_str(buf, resp.status_toast);
    detail::append_str(buf, resp.info_text);
    detail::append_u32(buf, static_cast<uint32_t>(resp.candidates.size()));
    for (const auto& c : resp.candidates) {
        detail::append_str(buf, c.text);
        detail::append_str(buf, c.code_hint);
        detail::append_u8(buf, c.is_user_phrase ? 1 : 0);
    }
    return buf;
}

inline bool deserialize_response(const uint8_t* data, size_t len, Response& resp) {
    const uint8_t* p = data;
    const uint8_t* end = data + len;
    uint32_t ver = 0;
    uint8_t b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 1;
    if (!detail::read_u32(p, end, ver) || ver < kProtoVersionMin || ver > kProtoVersion) return false;
    if (!detail::read_u8(p, end, b0)) return false;
    if (!detail::read_u8(p, end, b1)) return false;
    if (!detail::read_u8(p, end, b2)) return false;
    if (!detail::read_u8(p, end, b3)) return false;
    if (ver >= 3) {
        if (!detail::read_u8(p, end, b4)) return false;
    }
    resp.ok = (b0 != 0);
    resp.consumed = (b1 != 0);
    resp.chinese_mode = (b2 != 0);
    resp.caps_lock = (b3 != 0);
    resp.chinese_punctuation = (b4 != 0);
    if (!detail::read_str(p, end, resp.commit_text)) return false;
    if (!detail::read_str(p, end, resp.preedit)) return false;
    if (!detail::read_u32(p, end, resp.page_index)) return false;
    if (!detail::read_u32(p, end, resp.total_pages)) return false;
    if (!detail::read_u32(p, end, resp.highlight_index)) return false;
    if (!detail::read_str(p, end, resp.status_toast)) return false;
    if (!detail::read_str(p, end, resp.info_text)) return false;
    uint32_t count = 0;
    if (!detail::read_u32(p, end, count) || count > 128) return false;
    resp.candidates.clear();
    resp.candidates.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        CandidateWire c;
        uint8_t is_user = 0;
        if (!detail::read_str(p, end, c.text)) return false;
        if (!detail::read_str(p, end, c.code_hint)) return false;
        if (!detail::read_u8(p, end, is_user)) return false;
        c.is_user_phrase = (is_user != 0);
        resp.candidates.push_back(std::move(c));
    }
    return true;
}

} // namespace wubi::ipc
