#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <compressapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <cstdint>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifndef UDON_VERSION
#define UDON_VERSION "1.0.0"
#endif

namespace {

constexpr wchar_t kAppTitle[] = L"乌冬五笔86 安装程序";
constexpr wchar_t kSetupClass[] = L"UdonWubi86_SetupWindow";
constexpr wchar_t kInstallSubdir[] = L"UdonWubi86";
constexpr wchar_t kSetupExeName[] = L"UdonWubi86-Setup.exe";
constexpr char kPackMagic[8] = {'U', 'D', 'P', 'A', 'K', '0', '1', '\0'};

constexpr UINT WM_APP_PROGRESS = WM_APP + 1;
constexpr UINT WM_APP_LOG = WM_APP + 2;
constexpr UINT WM_APP_DONE = WM_APP + 3;

enum CtrlIds {
    ID_BTN_PRIMARY = 1001,
    ID_BTN_UNINSTALL = 1002,
    ID_BTN_CLOSE = 1003,
    ID_PROGRESS = 1004,
    ID_STATUS = 1005,
    ID_LOG = 1006,
};

struct PackedEntry {
    std::string rel_path;
    std::vector<uint8_t> data;
};

std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

bool is_elevated() {
    BOOL admin = FALSE;
    SID_IDENTIFIER_AUTHORITY nt_auth = SECURITY_NT_AUTHORITY;
    PSID admin_group = nullptr;
    if (AllocateAndInitializeSid(&nt_auth, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admin_group)) {
        CheckTokenMembership(nullptr, admin_group, &admin);
        FreeSid(admin_group);
    }
    return admin != FALSE;
}

std::filesystem::path get_self_path() {
    wchar_t buf[MAX_PATH * 2]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return std::filesystem::path(buf, buf + len);
}

std::filesystem::path get_install_dir() {
    wchar_t pf[MAX_PATH * 2]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, pf))) {
        return std::filesystem::path(pf) / kInstallSubdir;
    }
    return std::filesystem::path(L"C:\\Program Files") / kInstallSubdir;
}

std::filesystem::path get_user_phrases_path() {
    wchar_t appdata[MAX_PATH * 2]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appdata))) {
        return std::filesystem::path(appdata) / kInstallSubdir / L"user_phrases.txt";
    }
    return {};
}

bool load_and_unpack_payload(std::vector<PackedEntry>& entries, std::string& err) {
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(101), RT_RCDATA);
    if (!hRes) {
        err = "Embedded payload resource (101) not found";
        return false;
    }
    const DWORD res_size = SizeofResource(nullptr, hRes);
    HGLOBAL hMem = LoadResource(nullptr, hRes);
    const void* res_ptr = hMem ? LockResource(hMem) : nullptr;
    if (!res_ptr || res_size < sizeof(uint64_t)) {
        err = "Failed to lock payload resource";
        return false;
    }

    const auto* bytes = static_cast<const uint8_t*>(res_ptr);
    uint64_t raw_size = 0;
    std::memcpy(&raw_size, bytes, sizeof(raw_size));
    if (raw_size == 0 || raw_size > 256ull * 1024 * 1024) {
        err = "Invalid uncompressed payload size";
        return false;
    }

    DECOMPRESSOR_HANDLE decomp = nullptr;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &decomp)) {
        err = "CreateDecompressor(LZMS) failed";
        return false;
    }

    std::vector<uint8_t> raw(static_cast<size_t>(raw_size));
    SIZE_T written = 0;
    const BOOL ok = Decompress(
        decomp,
        bytes + sizeof(uint64_t),
        res_size - sizeof(uint64_t),
        raw.data(),
        raw.size(),
        &written);
    CloseDecompressor(decomp);
    if (!ok || written != raw.size()) {
        err = "LZMS Decompress failed";
        return false;
    }

    size_t pos = 0;
    auto read_bytes = [&](void* dst, size_t len) -> bool {
        if (pos + len > raw.size()) return false;
        std::memcpy(dst, raw.data() + pos, len);
        pos += len;
        return true;
    };

    char magic[8]{};
    uint32_t count = 0;
    if (!read_bytes(magic, 8) || std::memcmp(magic, kPackMagic, 8) != 0 ||
        !read_bytes(&count, sizeof(count)) || count == 0 || count > 64) {
        err = "Invalid UDPAK01 archive header";
        return false;
    }

    entries.clear();
    entries.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t plen = 0;
        if (!read_bytes(&plen, sizeof(plen)) || plen == 0 || plen > 512) {
            err = "Corrupted archive path length";
            return false;
        }
        std::string rel(plen, '\0');
        if (!read_bytes(rel.data(), plen)) {
            err = "Corrupted archive path";
            return false;
        }
        uint64_t fsize = 0;
        if (!read_bytes(&fsize, sizeof(fsize)) || pos + fsize > raw.size()) {
            err = "Corrupted archive file size";
            return false;
        }
        PackedEntry e;
        e.rel_path = std::move(rel);
        e.data.resize(static_cast<size_t>(fsize));
        if (fsize > 0 && !read_bytes(e.data.data(), static_cast<size_t>(fsize))) {
            err = "Corrupted archive file body";
            return false;
        }
        entries.push_back(std::move(e));
    }
    return true;
}

void kill_running_daemon() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"Wubi86Daemon.exe") == 0) {
                HANDLE hProc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
                if (hProc) {
                    TerminateProcess(hProc, 0);
                    WaitForSingleObject(hProc, 2000);
                    CloseHandle(hProc);
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

bool run_hidden_process(const std::wstring& exe, const std::wstring& args, DWORD& exit_code) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 15000);
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool safe_write_file(const std::filesystem::path& dst, const std::vector<uint8_t>& data) {
    std::error_code ec;
    if (dst.has_parent_path()) {
        std::filesystem::create_directories(dst.parent_path(), ec);
    }

    auto write_direct = [&]() -> bool {
        std::ofstream out(dst, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        if (!data.empty()) {
            out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        }
        out.flush();
        return static_cast<bool>(out);
    };

    if (write_direct()) {
        return true;
    }

    // If locked (e.g. TSF DLL loaded by a running app), rename old file out of the way
    if (std::filesystem::exists(dst, ec)) {
        const auto old_path = std::filesystem::path(
            dst.wstring() + L"." + std::to_wstring(GetTickCount64()) + L".old");
        std::filesystem::rename(dst, old_path, ec);
        if (!ec) {
            MoveFileExW(old_path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            return write_direct();
        }
    }
    return false;
}

void cleanup_old_files(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) return;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == L".old") {
            std::filesystem::remove(entry.path(), ec);
        }
    }
}

void clear_pending_deletes_for_dir(const std::filesystem::path& dir) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SYSTEM\\CurrentControlSet\\Control\\Session Manager",
                      0,
                      KEY_READ | KEY_WRITE,
                      &hKey) != ERROR_SUCCESS) {
        return;
    }

    DWORD type = 0;
    DWORD cb = 0;
    if (RegQueryValueExW(hKey, L"PendingFileRenameOperations", nullptr, &type, nullptr, &cb) != ERROR_SUCCESS ||
        type != REG_MULTI_SZ || cb < sizeof(wchar_t) * 2) {
        RegCloseKey(hKey);
        return;
    }

    std::vector<wchar_t> buf(cb / sizeof(wchar_t) + 2, L'\0');
    if (RegQueryValueExW(hKey, L"PendingFileRenameOperations", nullptr, &type,
                         reinterpret_cast<LPBYTE>(buf.data()), &cb) != ERROR_SUCCESS) {
        RegCloseKey(hKey);
        return;
    }

    auto to_lower_w = [](std::wstring s) {
        for (wchar_t& ch : s) {
            ch = static_cast<wchar_t>(std::towlower(ch));
        }
        return s;
    };
    auto normalize_path = [&](std::wstring s) {
        if (s.rfind(L"\\??\\", 0) == 0) {
            s.erase(0, 4);
        }
        for (wchar_t& ch : s) {
            if (ch == L'/') ch = L'\\';
        }
        while (s.size() > 3 && s.back() == L'\\') {
            s.pop_back();
        }
        return to_lower_w(std::move(s));
    };

    const std::wstring dir_norm = normalize_path(dir.wstring());
    const std::wstring dir_prefix = dir_norm + L"\\";
    const size_t total_wchars = cb / sizeof(wchar_t);

    std::vector<wchar_t> filtered;
    filtered.reserve(total_wchars);
    bool changed = false;

    size_t pos = 0;
    while (pos < total_wchars && buf[pos] != L'\0') {
        const wchar_t* src_ptr = buf.data() + pos;
        const size_t src_len = wcslen(src_ptr);
        pos += src_len + 1;

        std::wstring dst;
        if (pos < total_wchars) {
            const wchar_t* dst_ptr = buf.data() + pos;
            const size_t dst_len = wcslen(dst_ptr);
            dst.assign(dst_ptr, dst_len);
            pos += dst_len + 1;
        }

        const std::wstring src_str(src_ptr, src_len);
        const std::wstring src_norm = normalize_path(src_str);
        const bool in_dir = (src_norm == dir_norm) || (src_norm.rfind(dir_prefix, 0) == 0);
        const bool is_old = (src_norm.size() >= 4 && src_norm.compare(src_norm.size() - 4, 4, L".old") == 0);

        if (dst.empty() && in_dir && !is_old) {
            changed = true;
            continue;
        }

        filtered.insert(filtered.end(), src_str.begin(), src_str.end());
        filtered.push_back(L'\0');
        filtered.insert(filtered.end(), dst.begin(), dst.end());
        filtered.push_back(L'\0');
    }

    if (changed) {
        if (filtered.empty()) {
            RegDeleteValueW(hKey, L"PendingFileRenameOperations");
        } else {
            filtered.push_back(L'\0'); // double-NUL terminator for REG_MULTI_SZ
            RegSetValueExW(hKey,
                           L"PendingFileRenameOperations",
                           0,
                           REG_MULTI_SZ,
                           reinterpret_cast<const BYTE*>(filtered.data()),
                           static_cast<DWORD>(filtered.size() * sizeof(wchar_t)));
        }
    }
    RegCloseKey(hKey);
}

std::wstring get_sys32_exe(const wchar_t* name) {
    wchar_t win_dir[MAX_PATH]{};
    GetWindowsDirectoryW(win_dir, MAX_PATH);
    return (std::filesystem::path(win_dir) / L"System32" / name).wstring();
}

std::wstring get_syswow64_exe(const wchar_t* name) {
    wchar_t win_dir[MAX_PATH]{};
    GetWindowsDirectoryW(win_dir, MAX_PATH);
    return (std::filesystem::path(win_dir) / L"SysWOW64" / name).wstring();
}

struct SetupWindowState {
    HINSTANCE hinst = nullptr;
    HWND hwnd = nullptr;
    HWND lbl_status = nullptr;
    HWND progress = nullptr;
    HWND edit_log = nullptr;
    HWND btn_primary = nullptr;
    HWND btn_uninstall = nullptr;
    HWND btn_close = nullptr;
    HFONT font_title = nullptr;
    HFONT font_ui = nullptr;
    bool busy = false;
    bool already_installed = false;
};

void post_progress(HWND hwnd, int pct, const std::wstring& status) {
    if (!hwnd) return;
    auto* msg = new std::wstring(status);
    PostMessageW(hwnd, WM_APP_PROGRESS, static_cast<WPARAM>(pct), reinterpret_cast<LPARAM>(msg));
}

void post_log(HWND hwnd, const std::wstring& line) {
    if (!hwnd) return;
    auto* msg = new std::wstring(line);
    PostMessageW(hwnd, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(msg));
}

void post_done(HWND hwnd, bool ok, const std::wstring& summary) {
    if (!hwnd) return;
    auto* msg = new std::wstring(summary);
    PostMessageW(hwnd, WM_APP_DONE, ok ? 1 : 0, reinterpret_cast<LPARAM>(msg));
}

bool perform_install(HWND ui_hwnd, std::wstring& summary_out) {
    const auto install_dir = get_install_dir();
    post_progress(ui_hwnd, 10, L"正在停止后台进程...");
    post_log(ui_hwnd, L"[1/6] 停止运行中的 Wubi86Daemon...");
    kill_running_daemon();
    cleanup_old_files(install_dir);

    post_progress(ui_hwnd, 25, L"正在解压内嵌词库与程序组件...");
    post_log(ui_hwnd, L"[2/6] 解压 LZMS 压缩包...");
    std::vector<PackedEntry> entries;
    std::string unpack_err;
    if (!load_and_unpack_payload(entries, unpack_err)) {
        summary_out = L"解压安装包数据失败: " + utf8_to_wide(unpack_err);
        return false;
    }

    uint64_t total_bytes = 0;
    for (const auto& e : entries) {
        const auto target = install_dir / utf8_to_wide(e.rel_path);
        post_log(ui_hwnd, L"  写入: " + target.wstring());
        if (!safe_write_file(target, e.data)) {
            summary_out = L"无法写入文件: " + target.wstring();
            return false;
        }
        total_bytes += e.data.size();
    }

    // Copy self into install dir for Control Panel Uninstall
    const auto self_src = get_self_path();
    const auto self_dst = install_dir / kSetupExeName;
    std::error_code ec;
    if (std::filesystem::weakly_canonical(self_src, ec) != std::filesystem::weakly_canonical(self_dst, ec)) {
        std::filesystem::copy_file(self_src, self_dst, std::filesystem::copy_options::overwrite_existing, ec);
    }

    clear_pending_deletes_for_dir(install_dir);

    post_progress(ui_hwnd, 50, L"配置 Windows 11 AppContainer 权限...");
    post_log(ui_hwnd, L"[3/6] 配置 AppContainer 沙箱读取执行权限...");
    DWORD exit_code = 0;
    const std::wstring icacls_args =
        L"\"" + install_dir.wstring() + L"\" /grant \"*S-1-15-2-1:(OI)(CI)(RX)\" /grant \"Users:(OI)(CI)(RX)\" /T /Q";
    run_hidden_process(get_sys32_exe(L"icacls.exe"), icacls_args, exit_code);

    post_progress(ui_hwnd, 70, L"正在注册 64 位与 32 位 TSF 输入法...");
    post_log(ui_hwnd, L"[4/6] 注册 Wubi86TSF_x64.dll 与 Wubi86TSF_x86.dll...");
    const std::wstring dll64 = (install_dir / L"Wubi86TSF_x64.dll").wstring();
    const std::wstring dll32 = (install_dir / L"Wubi86TSF_x86.dll").wstring();

    if (!run_hidden_process(get_sys32_exe(L"regsvr32.exe"), L"/s \"" + dll64 + L"\"", exit_code) ||
        exit_code != 0) {
        summary_out = L"注册 64 位 TSF 组件失败 (code=" + std::to_wstring(exit_code) + L")";
        return false;
    }
    const std::wstring reg32 = get_syswow64_exe(L"regsvr32.exe");
    if (std::filesystem::exists(reg32, ec)) {
        if (!run_hidden_process(reg32, L"/s \"" + dll32 + L"\"", exit_code) || exit_code != 0) {
            summary_out = L"注册 32 位 TSF 组件失败 (code=" + std::to_wstring(exit_code) + L")";
            return false;
        }
    }

    post_progress(ui_hwnd, 88, L"写入卸载信息与开机启动...");
    post_log(ui_hwnd, L"[5/6] 写入系统「应用和功能」卸载项...");
    HKEY hUninst = nullptr;
    const wchar_t* uninst_sub = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\UdonWubi86";
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, uninst_sub, 0, nullptr, 0, KEY_WRITE, nullptr, &hUninst, nullptr) == ERROR_SUCCESS) {
        auto set_sz = [&](const wchar_t* name, const std::wstring& val) {
            RegSetValueExW(hUninst, name, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(val.c_str()),
                           static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
        };
        auto set_dw = [&](const wchar_t* name, DWORD val) {
            RegSetValueExW(hUninst, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
        };
        const std::wstring daemon_exe = (install_dir / L"Wubi86Daemon.exe").wstring();
        const std::wstring uninst_cmd = L"\"" + self_dst.wstring() + L"\" --uninstall";
        const std::wstring ver_w = utf8_to_wide(UDON_VERSION);
        set_sz(L"DisplayName", L"乌冬五笔86");
        set_sz(L"DisplayVersion", ver_w);
        set_sz(L"Publisher", L"UdonWubi86");
        set_sz(L"InstallLocation", install_dir.wstring());
        set_sz(L"DisplayIcon", daemon_exe);
        set_sz(L"UninstallString", uninst_cmd);
        set_dw(L"NoModify", 1);
        set_dw(L"NoRepair", 1);
        set_dw(L"EstimatedSize", static_cast<DWORD>(total_bytes / 1024));
        RegCloseKey(hUninst);
    }

    HKEY hRun = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                        0, nullptr, 0, KEY_WRITE, nullptr, &hRun, nullptr) == ERROR_SUCCESS) {
        const std::wstring run_cmd = L"\"" + (install_dir / L"Wubi86Daemon.exe").wstring() + L"\" --background";
        RegSetValueExW(hRun, L"UdonWubi86", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(run_cmd.c_str()),
                       static_cast<DWORD>((run_cmd.size() + 1) * sizeof(wchar_t)));
        RegDeleteValueW(hRun, L"MoYunWubi86");
        RegCloseKey(hRun);
    }

    // Clean up legacy MoYunWubi86 registration/install directory if upgrading from earlier brand
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\MoYunWubi86");
    {
        const auto legacy_dir = install_dir.parent_path() / L"MoYunWubi86";
        if (std::filesystem::exists(legacy_dir, ec)) {
            for (const auto& p : std::filesystem::recursive_directory_iterator(legacy_dir, ec)) {
                if (p.is_regular_file(ec) && !std::filesystem::remove(p.path(), ec)) {
                    MoveFileExW(p.path().c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
                }
            }
            std::filesystem::remove_all(legacy_dir, ec);
            if (std::filesystem::exists(legacy_dir, ec)) {
                MoveFileExW(legacy_dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            }
        }
    }

    post_progress(ui_hwnd, 96, L"正在启动乌冬五笔86...");
    post_log(ui_hwnd, L"[6/6] 启动 Wubi86Daemon.exe...");
    const std::wstring daemon_exe = (install_dir / L"Wubi86Daemon.exe").wstring();
    ShellExecuteW(nullptr, L"open", daemon_exe.c_str(), L"--background", install_dir.wstring().c_str(), SW_SHOWNORMAL);

    post_progress(ui_hwnd, 100, L"安装完成！");
    summary_out = L"安装成功！按 Win + Space 切换到「乌冬五笔86」即可打字。\r\n"
                  L"快捷键 Ctrl + Alt + A 可随时添加自定义词组。";
    return true;
}

bool perform_uninstall(HWND ui_hwnd, std::wstring& summary_out) {
    const auto install_dir = get_install_dir();
    post_progress(ui_hwnd, 20, L"正在停止后台进程...");
    post_log(ui_hwnd, L"[1/4] 停止 Wubi86Daemon.exe...");
    kill_running_daemon();

    post_progress(ui_hwnd, 45, L"正在从输入法列表注销组件...");
    post_log(ui_hwnd, L"[2/4] 注销 Wubi86TSF_x64.dll 与 Wubi86TSF_x86.dll...");
    DWORD exit_code = 0;
    const auto dll64 = install_dir / L"Wubi86TSF_x64.dll";
    const auto dll32 = install_dir / L"Wubi86TSF_x86.dll";
    std::error_code ec;
    if (std::filesystem::exists(dll64, ec)) {
        run_hidden_process(get_sys32_exe(L"regsvr32.exe"), L"/u /s \"" + dll64.wstring() + L"\"", exit_code);
    }
    const std::wstring reg32 = get_syswow64_exe(L"regsvr32.exe");
    if (std::filesystem::exists(reg32, ec) && std::filesystem::exists(dll32, ec)) {
        run_hidden_process(reg32, L"/u /s \"" + dll32.wstring() + L"\"", exit_code);
    }

    post_progress(ui_hwnd, 70, L"清理注册表项...");
    post_log(ui_hwnd, L"[3/4] 清理卸载信息与开机自启...");
    HKEY hRun = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_WRITE, &hRun) == ERROR_SUCCESS) {
        RegDeleteValueW(hRun, L"UdonWubi86");
        RegDeleteValueW(hRun, L"MoYunWubi86");
        RegCloseKey(hRun);
    }
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\UdonWubi86");
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\MoYunWubi86");

    post_progress(ui_hwnd, 90, L"清理程序目录...");
    post_log(ui_hwnd, L"[4/4] 清理安装目录（保留个人词库）...");
    if (std::filesystem::exists(install_dir, ec)) {
        for (const auto& p : std::filesystem::recursive_directory_iterator(install_dir, ec)) {
            if (p.is_regular_file(ec)) {
                if (!std::filesystem::remove(p.path(), ec)) {
                    const auto old_path = std::filesystem::path(
                        p.path().wstring() + L"." + std::to_wstring(GetTickCount64()) + L".old");
                    std::filesystem::rename(p.path(), old_path, ec);
                    if (!ec) {
                        MoveFileExW(old_path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
                    } else {
                        MoveFileExW(p.path().c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
                    }
                }
            }
        }
        std::filesystem::remove_all(install_dir, ec);
        if (std::filesystem::exists(install_dir, ec)) {
            MoveFileExW(install_dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        }
    }

    post_progress(ui_hwnd, 100, L"卸载完成");
    const auto user_dict = get_user_phrases_path();
    summary_out = L"已卸载乌冬五笔86。\r\n您的个人词库已安全保留：\r\n" + user_dict.wstring();
    return true;
}

LRESULT CALLBACK setup_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<SetupWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = static_cast<SetupWindowState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
        return TRUE;
    }
    case WM_COMMAND: {
        if (!st || st->busy) return 0;
        const int id = LOWORD(wp);
        if (id == ID_BTN_CLOSE) {
            PostQuitMessage(0);
            return 0;
        }
        if (id == ID_BTN_PRIMARY || id == ID_BTN_UNINSTALL) {
            const bool is_uninstall = (id == ID_BTN_UNINSTALL);
            if (is_uninstall &&
                MessageBoxW(hwnd, L"确定要卸载「乌冬五笔86」吗？（您的个人词库将会保留）",
                            kAppTitle, MB_YESNO | MB_ICONQUESTION) != IDYES) {
                return 0;
            }
            st->busy = true;
            EnableWindow(st->btn_primary, FALSE);
            if (st->btn_uninstall) EnableWindow(st->btn_uninstall, FALSE);
            SetWindowTextW(st->edit_log, L"");
            std::thread([hwnd, is_uninstall]() {
                std::wstring summary;
                const bool ok = is_uninstall ? perform_uninstall(hwnd, summary) : perform_install(hwnd, summary);
                post_done(hwnd, ok, summary);
            }).detach();
            return 0;
        }
        break;
    }
    case WM_APP_PROGRESS: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        if (st && st->progress) SendMessageW(st->progress, PBM_SETPOS, wp, 0);
        if (st && st->lbl_status && s) SetWindowTextW(st->lbl_status, s->c_str());
        delete s;
        return 0;
    }
    case WM_APP_LOG: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        if (st && st->edit_log && s) {
            const int len = GetWindowTextLengthW(st->edit_log);
            SendMessageW(st->edit_log, EM_SETSEL, len, len);
            std::wstring line = *s + L"\r\n";
            SendMessageW(st->edit_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(line.c_str()));
        }
        delete s;
        return 0;
    }
    case WM_APP_DONE: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        if (st) {
            st->busy = false;
            EnableWindow(st->btn_primary, TRUE);
            if (st->btn_uninstall) EnableWindow(st->btn_uninstall, TRUE);
            if (wp != 0) {
                SetWindowTextW(st->btn_primary, L"完成并关闭");
                SetWindowLongPtrW(st->btn_primary, GWLP_ID, ID_BTN_CLOSE);
                if (st->btn_uninstall) ShowWindow(st->btn_uninstall, SW_HIDE);
            }
        }
        if (s) {
            MessageBoxW(hwnd, s->c_str(), kAppTitle, wp ? (MB_OK | MB_ICONINFORMATION) : (MB_OK | MB_ICONERROR));
            delete s;
        }
        return 0;
    }
    case WM_CLOSE:
        if (st && st->busy) return 0;
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int run_verify_payload() {
    std::vector<PackedEntry> entries;
    std::string err;
    if (!load_and_unpack_payload(entries, err)) {
        std::cerr << "Verify failed: " << err << "\n";
        return 1;
    }
    std::cout << "UdonWubi86-Setup v" << UDON_VERSION << " payload OK (" << entries.size() << " files):\n";
    bool has_wbdic = false;
    for (const auto& e : entries) {
        std::cout << "  - " << e.rel_path << " (" << e.data.size() << " bytes)\n";
        if (e.rel_path.find("wubi86.wbdic") != std::string::npos) {
            if (e.data.size() < 8 || std::memcmp(e.data.data(), "WBDIC86\0", 8) != 0) {
                std::cerr << "Invalid embedded wubi86.wbdic magic!\n";
                return 2;
            }
            has_wbdic = true;
        }
    }
    return has_wbdic ? 0 : 3;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR lpCmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const std::wstring cmd = lpCmdLine ? lpCmdLine : L"";
    if (cmd.find(L"--verify-payload") != std::wstring::npos) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* fp = nullptr;
            freopen_s(&fp, "CONOUT$", "w", stdout);
            freopen_s(&fp, "CONOUT$", "w", stderr);
        }
        return run_verify_payload();
    }

    const bool do_uninstall = cmd.find(L"--uninstall") != std::wstring::npos;
    const bool do_silent = cmd.find(L"--silent") != std::wstring::npos;

    if (!is_elevated()) {
        const auto self = get_self_path();
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.lpVerb = L"runas";
        sei.lpFile = self.c_str();
        sei.lpParameters = cmd.empty() ? nullptr : cmd.c_str();
        sei.nShow = do_silent ? SW_HIDE : SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        return 0;
    }

    if (do_silent) {
        std::wstring summary;
        const bool ok = do_uninstall ? perform_uninstall(nullptr, summary) : perform_install(nullptr, summary);
        return ok ? 0 : 1;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    SetupWindowState st;
    st.hinst = hInst;
    std::error_code ec;
    st.already_installed =
        std::filesystem::exists(get_install_dir() / L"Wubi86TSF_x64.dll", ec) ||
        std::filesystem::exists(get_install_dir().parent_path() / L"MoYunWubi86" / L"Wubi86TSF_x64.dll", ec);

    st.font_title = CreateFontW(-20, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    st.font_ui = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = setup_wnd_proc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kSetupClass;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(100));
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    const std::wstring title = std::wstring(kAppTitle) + L" v" + utf8_to_wide(UDON_VERSION);
    HWND hwnd = CreateWindowExW(
        0, kSetupClass, title.c_str(),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 520, 360,
        nullptr, nullptr, hInst, &st);

    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    SetWindowPos(hwnd, nullptr, (wa.left + wa.right - 520) / 2, (wa.top + wa.bottom - 360) / 2, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER);

    auto set_font = [](HWND c, HFONT f) { SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE); };

    HWND lbl_head = CreateWindowExW(
        0, L"STATIC",
        do_uninstall ? L"卸载 乌冬五笔86" : (st.already_installed ? L"升级 乌冬五笔86 (保留个人词库)" : L"安装 乌冬五笔86 输入法"),
        WS_CHILD | WS_VISIBLE, 20, 16, 460, 28, hwnd, nullptr, hInst, nullptr);
    set_font(lbl_head, st.font_title);

    const std::wstring sub = do_uninstall
                                 ? L"将注销系统输入法组件并清理安装目录，个人词库自动保留。"
                                 : (L"安装目录：" + get_install_dir().wstring());
    HWND lbl_sub = CreateWindowExW(
        0, L"STATIC", sub.c_str(),
        WS_CHILD | WS_VISIBLE, 20, 50, 465, 22, hwnd, nullptr, hInst, nullptr);
    set_font(lbl_sub, st.font_ui);

    st.lbl_status = CreateWindowExW(
        0, L"STATIC", L"准备就绪",
        WS_CHILD | WS_VISIBLE, 20, 84, 465, 20, hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_STATUS)), hInst, nullptr);
    set_font(st.lbl_status, st.font_ui);

    st.progress = CreateWindowExW(
        0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE,
        20, 108, 465, 18, hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_PROGRESS)), hInst, nullptr);
    SendMessageW(st.progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

    st.edit_log = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
        20, 136, 465, 126, hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_LOG)), hInst, nullptr);
    set_font(st.edit_log, st.font_ui);

    if (do_uninstall) {
        st.btn_primary = CreateWindowExW(
            0, L"BUTTON", L"开始卸载", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            245, 274, 130, 34, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BTN_UNINSTALL)), hInst, nullptr);
    } else {
        const wchar_t* btn_txt = st.already_installed ? L"一键升级" : L"立即安装";
        st.btn_primary = CreateWindowExW(
            0, L"BUTTON", btn_txt, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            245, 274, 130, 34, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BTN_PRIMARY)), hInst, nullptr);
        if (st.already_installed) {
            st.btn_uninstall = CreateWindowExW(
                0, L"BUTTON", L"卸载", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                20, 274, 88, 34, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BTN_UNINSTALL)), hInst, nullptr);
            set_font(st.btn_uninstall, st.font_ui);
        }
    }
    set_font(st.btn_primary, st.font_ui);

    st.btn_close = CreateWindowExW(
        0, L"BUTTON", L"关闭", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        385, 274, 100, 34, hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BTN_CLOSE)), hInst, nullptr);
    set_font(st.btn_close, st.font_ui);

    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    DeleteObject(st.font_title);
    DeleteObject(st.font_ui);
    return 0;
}
