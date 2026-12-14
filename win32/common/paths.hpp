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

inline std::filesystem::path resolve_system_dict_path(HMODULE mod = nullptr) {
    const auto dir = get_module_dir(mod);
    for (const auto& candidate : {
             dir / L"data" / L"wubi86.wbdic",
             dir / L"wubi86.wbdic",
             dir / L".." / L"data" / L"wubi86.wbdic",
             dir / L".." / L".." / L"data" / L"wubi86.wbdic",
         }) {
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            return std::filesystem::weakly_canonical(candidate, ec);
        }
    }
    return dir / L"data" / L"wubi86.wbdic";
}

inline std::filesystem::path resolve_user_phrases_path() {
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

    const auto target_phrases = base / L"user_phrases.txt";
    if (!legacy_base.empty() && !std::filesystem::exists(target_phrases, ec)) {
        const auto legacy_phrases = legacy_base / L"user_phrases.txt";
        if (std::filesystem::exists(legacy_phrases, ec)) {
            std::filesystem::copy_file(legacy_phrases, target_phrases, std::filesystem::copy_options::skip_existing, ec);
        }
        const auto legacy_ini = legacy_base / L"ui_state.ini";
        const auto target_ini = base / L"ui_state.ini";
        if (std::filesystem::exists(legacy_ini, ec) && !std::filesystem::exists(target_ini, ec)) {
            std::filesystem::copy_file(legacy_ini, target_ini, std::filesystem::copy_options::skip_existing, ec);
        }
    }
    return target_phrases;
}

inline std::filesystem::path resolve_ui_state_path() {
    return resolve_user_phrases_path().parent_path() / L"ui_state.ini";
}

} // namespace wubi::win
