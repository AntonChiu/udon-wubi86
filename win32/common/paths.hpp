#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <string>

namespace wubi::win {

inline std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

inline std::string wide_to_utf8(std::wstring_view s) {
    if (s.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

inline std::filesystem::path get_module_dir(HMODULE mod = nullptr) {
    wchar_t buf[MAX_PATH * 2]{};
    const DWORD len = GetModuleFileNameW(mod, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(buf, buf + len).parent_path();
}

inline std::filesystem::path resolve_aux_data_path(const wchar_t* filename, HMODULE mod = nullptr) {
    if (!filename || !*filename) {
        return {};
    }
    const auto dir = get_module_dir(mod);
    for (const auto& candidate : {
             dir / L"data" / filename,
             dir / filename,
             dir / L".." / L"data" / filename,
             dir / L".." / L".." / L"data" / filename,
         }) {
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            return std::filesystem::weakly_canonical(candidate, ec);
        }
    }
    return dir / L"data" / filename;
}

inline std::filesystem::path resolve_system_dict_path(HMODULE mod = nullptr) {
    return resolve_aux_data_path(L"wubi86.wbdic", mod);
}

inline std::filesystem::path resolve_config_dir() {
    wchar_t appdata[MAX_PATH * 2]{};
    const DWORD len = GetEnvironmentVariableW(L"APPDATA", appdata, static_cast<DWORD>(std::size(appdata)));
    std::filesystem::path base;
    std::filesystem::path legacy_base;
    if (len > 0 && len < std::size(appdata)) {
        const auto root = std::filesystem::path(appdata, appdata + len);
        base = root / L"UdonWubi86";
        legacy_base = root / L"MoYunWubi86";
    } else {
        base = get_module_dir() / L"user_data";
    }
    std::error_code ec;
    std::filesystem::create_directories(base, ec);

    if (!legacy_base.empty() && std::filesystem::exists(legacy_base, ec)) {
        const auto legacy_phrases = legacy_base / L"user_phrases.txt";
        const auto target_phrases = base / L"user_phrases.txt";
        if (std::filesystem::exists(legacy_phrases, ec) && !std::filesystem::exists(target_phrases, ec)) {
            std::filesystem::copy_file(legacy_phrases, target_phrases, std::filesystem::copy_options::skip_existing, ec);
        }
        const auto legacy_ini = legacy_base / L"ui_state.ini";
        const auto target_ini = base / L"ui_state.ini";
        if (std::filesystem::exists(legacy_ini, ec) && !std::filesystem::exists(target_ini, ec)) {
            std::filesystem::copy_file(legacy_ini, target_ini, std::filesystem::copy_options::skip_existing, ec);
        }
    }
    return base;
}

inline std::filesystem::path resolve_ui_state_path() {
    return resolve_config_dir() / L"ui_state.ini";
}

inline void ensure_ini_utf16le(const std::filesystem::path& ini_path) {
    if (ini_path.empty()) {
        return;
    }
    std::error_code ec;
    const auto parent = ini_path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }

    const uint8_t bom[2] = {0xFFu, 0xFEu};
    const std::wstring path_w = ini_path.wstring();

    if (!std::filesystem::exists(ini_path, ec)) {
        HANDLE h = CreateFileW(
            path_w.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(h, bom, sizeof(bom), &written, nullptr);
            CloseHandle(h);
        }
        return;
    }

    std::string bytes;
    {
        HANDLE h = CreateFileW(
            path_w.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            return;
        }
        LARGE_INTEGER size{};
        if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart <= 16LL * 1024 * 1024) {
            bytes.resize(static_cast<size_t>(size.QuadPart));
            DWORD read_bytes = 0;
            if (!ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &read_bytes, nullptr)) {
                bytes.clear();
            } else {
                bytes.resize(read_bytes);
            }
        }
        CloseHandle(h);
    }

    if (bytes.size() >= 2 &&
        static_cast<uint8_t>(bytes[0]) == 0xFFu &&
        static_cast<uint8_t>(bytes[1]) == 0xFEu) {
        return;
    }

    std::wstring wide;
    if (!bytes.empty()) {
        const char* src = bytes.data();
        int src_len = static_cast<int>(bytes.size());
        UINT cp = CP_UTF8;
        DWORD flags = MB_ERR_INVALID_CHARS;
        if (bytes.size() >= 3 &&
            static_cast<uint8_t>(bytes[0]) == 0xEFu &&
            static_cast<uint8_t>(bytes[1]) == 0xBBu &&
            static_cast<uint8_t>(bytes[2]) == 0xBFu) {
            src += 3;
            src_len -= 3;
        }
        if (src_len > 0) {
            int needed = MultiByteToWideChar(cp, flags, src, src_len, nullptr, 0);
            if (needed <= 0) {
                cp = CP_ACP;
                flags = 0;
                needed = MultiByteToWideChar(cp, flags, src, src_len, nullptr, 0);
            }
            if (needed > 0) {
                wide.resize(static_cast<size_t>(needed));
                MultiByteToWideChar(cp, flags, src, src_len, wide.data(), needed);
            }
        }
    }

    HANDLE hw = CreateFileW(
        path_w.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hw != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hw, bom, sizeof(bom), &written, nullptr);
        if (!wide.empty()) {
            WriteFile(hw, wide.data(), static_cast<DWORD>(wide.size() * sizeof(wchar_t)), &written, nullptr);
        }
        CloseHandle(hw);
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, path_w.c_str());
    }
}

inline std::filesystem::path resolve_default_user_phrases_path() {
    return resolve_config_dir() / L"user_phrases.txt";
}

inline std::filesystem::path resolve_user_phrases_path() {
    const auto ini_path = resolve_ui_state_path();
    wchar_t buf[MAX_PATH * 4]{};
    const DWORD len = GetPrivateProfileStringW(
        L"Sync", L"UserDictPath", L"", buf, static_cast<DWORD>(std::size(buf)), ini_path.c_str());
    if (len > 0) {
        std::wstring raw(buf, len);
        while (!raw.empty() && (raw.back() == L' ' || raw.back() == L'\t')) {
            raw.pop_back();
        }
        size_t start = 0;
        while (start < raw.size() && (raw[start] == L' ' || raw[start] == L'\t')) {
            ++start;
        }
        raw = raw.substr(start);
        if (!raw.empty()) {
            std::filesystem::path custom_path(raw);
            std::error_code ec;
            if (!custom_path.filename().empty() && !std::filesystem::is_directory(custom_path, ec)) {
                const auto parent = custom_path.parent_path();
                if (!parent.empty()) {
                    std::filesystem::create_directories(parent, ec);
                }
                if (parent.empty() || std::filesystem::exists(parent, ec)) {
                    return custom_path;
                }
            }
        }
    }
    return resolve_default_user_phrases_path();
}

inline std::filesystem::path resolve_user_emoji_path(const std::filesystem::path& user_phrases_path) {
    if (!user_phrases_path.empty() && !user_phrases_path.parent_path().empty()) {
        return user_phrases_path.parent_path() / L"user_emoji.txt";
    }
    return resolve_config_dir() / L"user_emoji.txt";
}

inline std::filesystem::path resolve_user_freq_path(const std::filesystem::path& user_phrases_path) {
    if (!user_phrases_path.empty() && !user_phrases_path.parent_path().empty()) {
        return user_phrases_path.parent_path() / L"user_freq.txt";
    }
    return resolve_config_dir() / L"user_freq.txt";
}

inline std::filesystem::path resolve_emoji_mru_path() {
    return resolve_config_dir() / L"emoji_mru.txt";
}

} // namespace wubi::win
