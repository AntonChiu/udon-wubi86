#include "tray_and_manager.hpp"

#include "../common/paths.hpp"
#include "wubi/encoder.hpp"

#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <wrl/client.h>

#ifdef _MSC_VER
#pragma comment(lib, "ole32.lib")
#endif

#include <algorithm>
#include <cwchar>
#include <vector>

namespace wubi::win {

namespace {

TrayAndManager* g_tray_for_hook = nullptr;

constexpr wchar_t kHostClass[] = L"UdonWubi86_Host";
constexpr wchar_t kManagerClass[] = L"UdonWubi86_Manager";
constexpr wchar_t kQuickAddClass[] = L"UdonWubi86_QuickAdd";
constexpr int kHotkeyQuickAddId = 1;
constexpr UINT_PTR kWatchTimerId = 2001;
constexpr UINT_PTR kStatusHideTimerId = 2002;
constexpr UINT_PTR kShiftFallbackTimerId = 2003;

enum ControlIds {
    ID_TRAY_MANAGER = 3001,
    ID_TRAY_QUICKADD = 3002,
    ID_TRAY_OPEN_FILE = 3003,
    ID_TRAY_RELOAD = 3004,
    ID_TRAY_EXIT = 3005,
    ID_TRAY_TOGGLE_STATUSBAR = 3006,
    ID_TRAY_TOGGLE_TRAYICON = 3007,
    ID_TRAY_TOGGLE_PUNCT = 3008,
    ID_TRAY_EMOJI = 3009,

    ID_MGR_PHRASE = 4001,
    ID_MGR_CUSTOM = 4002,
    ID_MGR_ADD = 4003,
    ID_MGR_SEARCH = 4004,
    ID_MGR_LIST = 4005,
    ID_MGR_DELETE = 4006,
    ID_MGR_OPEN_FILE = 4007,
    ID_MGR_BULK_EDIT = 4008,
    ID_MGR_BULK_ADD = 4009,
    ID_MGR_PLAYGROUND = 4010,
    ID_MGR_TOGGLE_MODE = 4011,
    ID_MGR_CHK_STATUSBAR = 4012,
    ID_MGR_CHK_TRAY = 4013,
    ID_MGR_LBL_TITLE = 4014,
    ID_MGR_LBL_SUBTITLE = 4015,
    ID_MGR_LBL_COUNT = 4016,
    ID_MGR_LBL_MODE = 4017,
    ID_MGR_LBL_PREVIEW = 4018,
    ID_MGR_LBL_HINT = 4019,

    ID_MGR_TAB_DICT = 4030,
    ID_MGR_TAB_SETTINGS = 4031,
    ID_MGR_CMB_PAGESIZE = 4032,
    ID_MGR_CHK_AUTO4 = 4033,
    ID_MGR_CHK_AUTO5 = 4034,
    ID_MGR_CHK_PREFIX = 4035,
    ID_MGR_CHK_CH_PUNCT = 4036,
    ID_MGR_CHK_NUM_PUNCT = 4037,
    ID_MGR_CHK_Z_PINYIN = 4038,
    ID_MGR_CHK_EMOJI = 4039,
    ID_MGR_CHK_FULLSCREEN_HIDE = 4040,
    ID_MGR_SYNC_PATH = 4041,
    ID_MGR_BTN_SYNC_DIR = 4042,
    ID_MGR_BTN_SYNC_FILE = 4043,
    ID_MGR_BTN_SYNC_RESET = 4044,
    ID_MGR_BTN_SYNC_OPEN_DIR = 4045,
    ID_MGR_SYNC_NOTE = 4046,
    ID_MGR_SETTINGS_SUBTITLE = 4047,
    ID_MGR_CHK_EMOJI_ASSOC = 4048,
    ID_MGR_CHK_DYNAMIC_FREQ = 4049,

    ID_QA_PHRASE = 5001,
    ID_QA_CUSTOM = 5002,
    ID_QA_OK = 5003,
    ID_QA_CANCEL = 5004,
    ID_QA_LBL_TITLE = 5005,
    ID_QA_LBL_SUB = 5006,
    ID_QA_LBL_PREVIEW = 5007,
};

std::string get_window_utf8(HWND hwnd) {
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) {
        return {};
    }
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    const int got = GetWindowTextW(hwnd, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(std::max(0, got)));
    return wide_to_utf8(buf);
}

std::wstring read_short_clipboard_text(HWND owner) {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        return {};
    }
    if (!OpenClipboard(owner)) {
        return {};
    }
    std::wstring result;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData) {
        const wchar_t* psz = static_cast<const wchar_t*>(GlobalLock(hData));
        if (psz) {
            std::wstring s(psz);
            GlobalUnlock(hData);
            if (s.size() >= 2 && s.size() <= 16 &&
                s.find(L'\n') == std::wstring::npos &&
                s.find(L'\r') == std::wstring::npos) {
                bool has_cjk = false;
                for (wchar_t ch : s) {
                    if (ch >= 0x4E00 && ch <= 0x9FFF) {
                        has_cjk = true;
                        break;
                    }
                }
                if (has_cjk) {
                    result = s;
                }
            }
        }
    }
    CloseClipboard();
    return result;
}

void set_ctrl_font(HWND hwnd, HFONT font) {
    SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
}

bool pick_path_dialog(HWND owner, bool folder_mode, std::filesystem::path& out_path) {
    const HRESULT hr_init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool need_uninit = (hr_init == S_OK || hr_init == S_FALSE);
    if (FAILED(hr_init) && hr_init != RPC_E_CHANGED_MODE) {
        return false;
    }
    bool ok = false;
    {
        Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(dlg.GetAddressOf())))) {
            DWORD opts = 0;
            dlg->GetOptions(&opts);
            opts |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
            if (folder_mode) {
                opts |= FOS_PICKFOLDERS;
                dlg->SetTitle(L"选择个人词库同步目录");
            } else {
                opts |= FOS_FILEMUSTEXIST;
                dlg->SetTitle(L"选择个人词库文件 (user_phrases.txt)");
                COMDLG_FILTERSPEC filters[] = {
                    {L"文本文件 (*.txt)", L"*.txt"},
                    {L"所有文件 (*.*)", L"*.*"},
                };
                dlg->SetFileTypes(2, filters);
                dlg->SetDefaultExtension(L"txt");
            }
            dlg->SetOptions(opts);
            if (SUCCEEDED(dlg->Show(owner))) {
                Microsoft::WRL::ComPtr<IShellItem> item;
                if (SUCCEEDED(dlg->GetResult(item.GetAddressOf()))) {
                    PWSTR psz = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
                        out_path = std::filesystem::path(psz);
                        CoTaskMemFree(psz);
                        ok = true;
                    }
                }
            }
        }
    }
    if (need_uninit) {
        CoUninitialize();
    }
    return ok;
}

} // namespace

TrayAndManager::TrayAndManager(HINSTANCE hInst,
                               const BinaryDict& dict,
                               UserDict& user_dict,
                               AuxDict& aux_dict,
                               FreqStore& freq_store,
                               std::filesystem::path emoji_mru_path,
                               WubiEngine& engine,
                               std::mutex& engine_mutex,
                               CandidateWindow& cand_win,
                               StatusBarWindow& status_bar)
    : hinst_(hInst),
      dict_(dict),
      user_dict_(user_dict),
      aux_dict_(aux_dict),
      freq_store_(freq_store),
      emoji_mru_path_(std::move(emoji_mru_path)),
      engine_(engine),
      engine_mutex_(engine_mutex),
      cand_win_(cand_win),
      status_bar_(status_bar) {}

TrayAndManager::~TrayAndManager() {
    destroy();
}

bool TrayAndManager::create(bool show_manager_on_start) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    refresh_theme_resources();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = host_proc;
    wc.hInstance = hinst_;
    wc.lpszClassName = kHostClass;
    RegisterClassExW(&wc);

    WNDCLASSEXW wcm{};
    wcm.cbSize = sizeof(wcm);
    wcm.style = CS_HREDRAW | CS_VREDRAW;
    wcm.lpfnWndProc = manager_proc;
    wcm.hInstance = hinst_;
    wcm.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcm.hbrBackground = nullptr;
    wcm.lpszClassName = kManagerClass;
    wcm.hIcon = LoadIconW(hinst_, MAKEINTRESOURCEW(100));
    if (!wcm.hIcon) wcm.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wcm);

    WNDCLASSEXW wcq{};
    wcq.cbSize = sizeof(wcq);
    wcq.style = CS_HREDRAW | CS_VREDRAW;
    wcq.lpfnWndProc = quickadd_proc;
    wcq.hInstance = hinst_;
    wcq.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcq.hbrBackground = nullptr;
    wcq.lpszClassName = kQuickAddClass;
    wcq.hIcon = wcm.hIcon;
    RegisterClassExW(&wcq);

    host_hwnd_ = CreateWindowExW(
        0, kHostClass, L"UdonWubi86_DaemonHost", WS_OVERLAPPEDWINDOW,
        0, 0, 0, 0, HWND_MESSAGE, nullptr, hinst_, this);
    if (!host_hwnd_) {
        return false;
    }

    load_ui_prefs();
    set_tray_visible(show_tray_icon_);

    RegisterHotKey(host_hwnd_, kHotkeyQuickAddId, MOD_CONTROL | MOD_ALT, 'A');
    SetTimer(host_hwnd_, kWatchTimerId, 500, nullptr);

    {
        bool initial_cm = true;
        bool initial_cp = true;
        bool initial_snp = true;
        uint32_t initial_ps = 5;
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            engine_.set_config(engine_cfg_);
            initial_cm = engine_.is_chinese_mode();
            initial_cp = engine_.is_chinese_punctuation();
            initial_snp = engine_.config().smart_number_punctuation;
            initial_ps = static_cast<uint32_t>(engine_.config().page_size);
        }
        const bool initial_caps = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
        shared_mode_.init(initial_cm, initial_caps, initial_cp, initial_snp, initial_ps);
        status_bar_.set_chinese_mode(initial_cm);
        status_bar_.set_caps_lock(initial_caps);
        status_bar_.set_chinese_punctuation(initial_cp);
    }

    cand_win_.set_emoji_categories(aux_dict_.emoji_categories());

    auto send_vk = [](WORD vk) {
        const WORD scan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
        INPUT inputs[2]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = vk;
        inputs[0].ki.wScan = scan;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = vk;
        inputs[1].ki.wScan = scan;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, inputs, sizeof(INPUT));
    };

    CandidateWindow::Callbacks cand_cb;
    cand_cb.on_select_candidate = [this, send_vk](size_t local_idx) {
        if (manager_hwnd_ && GetForegroundWindow() == manager_hwnd_ && GetFocus() == mgr_edit_playground_) {
            KeyAction act;
            {
                std::lock_guard<std::mutex> lk(engine_mutex_);
                act = engine_.select_candidate(local_idx);
                if (act.committed_emoji && !act.commit_text.empty()) {
                    aux_dict_.record_emoji_use(act.commit_text);
                    if (!emoji_mru_path_.empty()) {
                        aux_dict_.save_emoji_mru(emoji_mru_path_);
                    }
                }
                if (freq_store_.is_dirty() && !freq_store_.loaded_path().empty()) {
                    freq_store_.save(freq_store_.loaded_path());
                }
            }
            if (!act.commit_text.empty()) {
                const std::wstring wcommit = utf8_to_wide(act.commit_text);
                SendMessageW(mgr_edit_playground_, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(wcommit.c_str()));
            }
            cand_win_.update_and_show(act, last_caret_x_, last_caret_y_, last_caret_h_, true);
        } else {
            bool use_space = false;
            {
                std::lock_guard<std::mutex> lk(engine_mutex_);
                if (engine_.is_emoji_grid_mode() || local_idx >= 9) {
                    engine_.set_highlight_local(local_idx);
                    use_space = true;
                }
            }
            if (use_space) {
                send_vk(VK_SPACE);
            } else if (local_idx < 9) {
                send_vk(static_cast<WORD>('1' + local_idx));
            }
        }
    };
    cand_cb.on_flip_page = [this](int delta) {
        if (cand_win_.is_standalone_emoji_visible()) {
            const auto items = aux_dict_.lookup_emoji_by_category(standalone_emoji_cat_, 400);
            constexpr size_t kGridPageSize = 40;
            const size_t total_pages = items.empty() ? 1 : ((items.size() + kGridPageSize - 1) / kGridPageSize);
            const ptrdiff_t target = static_cast<ptrdiff_t>(standalone_emoji_page_) + static_cast<ptrdiff_t>(delta);
            standalone_emoji_page_ =
                static_cast<size_t>(std::clamp<ptrdiff_t>(target, 0, static_cast<ptrdiff_t>(total_pages - 1)));
            show_standalone_emoji_page();
            return;
        }
        KeyAction act;
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            act = engine_.flip_page(delta);
        }
        if (act.consumed) {
            const bool in_pg =
                (manager_hwnd_ && GetForegroundWindow() == manager_hwnd_ && GetFocus() == mgr_edit_playground_);
            cand_win_.update_and_show(act, last_caret_x_, last_caret_y_, last_caret_h_, in_pg);
        }
    };
    cand_cb.on_select_emoji_category = [this](size_t cat_idx) {
        if (cand_win_.is_standalone_emoji_visible()) {
            standalone_emoji_cat_ = cat_idx;
            standalone_emoji_page_ = 0;
            show_standalone_emoji_page();
            return;
        }
        KeyAction act;
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            act = engine_.set_emoji_category(cat_idx);
        }
        if (act.consumed) {
            const bool in_pg =
                (manager_hwnd_ && GetForegroundWindow() == manager_hwnd_ && GetFocus() == mgr_edit_playground_);
            cand_win_.update_and_show(act, last_caret_x_, last_caret_y_, last_caret_h_, in_pg);
        }
    };
    cand_cb.on_pick_standalone_emoji = [this](const std::string& emoji_utf8) {
        cand_win_.hide();
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            aux_dict_.record_emoji_use(emoji_utf8);
            if (!emoji_mru_path_.empty()) {
                aux_dict_.save_emoji_mru(emoji_mru_path_);
            }
        }
        const std::wstring wemoji = utf8_to_wide(emoji_utf8);
        if (wemoji.empty()) {
            return;
        }
        if (manager_hwnd_ && GetForegroundWindow() == manager_hwnd_ && GetFocus() == mgr_edit_playground_) {
            SendMessageW(mgr_edit_playground_, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(wemoji.c_str()));
            return;
        }
        std::vector<INPUT> inputs;
        inputs.reserve(wemoji.size() * 2);
        for (wchar_t ch : wemoji) {
            INPUT down{};
            down.type = INPUT_KEYBOARD;
            down.ki.wScan = static_cast<WORD>(ch);
            down.ki.dwFlags = KEYEVENTF_UNICODE;
            INPUT up = down;
            up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            inputs.push_back(down);
            inputs.push_back(up);
        }
        if (!inputs.empty()) {
            SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
        }
    };
    cand_cb.on_close_emoji_picker = [this, send_vk]() {
        if (cand_win_.is_standalone_emoji_visible()) {
            cand_win_.hide();
            return;
        }
        if (manager_hwnd_ && GetForegroundWindow() == manager_hwnd_ && GetFocus() == mgr_edit_playground_) {
            {
                std::lock_guard<std::mutex> lk(engine_mutex_);
                engine_.reset_composition(false);
            }
            cand_win_.hide();
        } else {
            send_vk(VK_ESCAPE);
        }
    };
    cand_win_.set_callbacks(std::move(cand_cb));

    g_tray_for_hook = this;
    ll_kb_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, ll_kb_proc, hinst_, 0);

    if (show_manager_on_start) {
        show_manager();
    }
    return true;
}

void TrayAndManager::load_ui_prefs() {
    const auto ini = resolve_ui_state_path();
    show_status_bar_ = GetPrivateProfileIntW(L"UI", L"ShowStatusBar", 1, ini.c_str()) != 0;
    show_tray_icon_ = GetPrivateProfileIntW(L"UI", L"ShowTrayIcon", 0, ini.c_str()) != 0;
    hide_statusbar_fullscreen_ = GetPrivateProfileIntW(L"UI", L"HideStatusBarFullscreen", 1, ini.c_str()) != 0;
    if (!show_status_bar_ && !show_tray_icon_) {
        show_tray_icon_ = true;
    }

    const int ps = GetPrivateProfileIntW(L"Engine", L"PageSize", 5, ini.c_str());
    engine_cfg_.page_size = static_cast<size_t>(std::clamp(ps, 5, 9));
    engine_cfg_.auto_commit_unique_at_4 = GetPrivateProfileIntW(L"Engine", L"AutoCommitUnique4", 1, ini.c_str()) != 0;
    engine_cfg_.auto_commit_on_5th_key = GetPrivateProfileIntW(L"Engine", L"AutoCommit5th", 1, ini.c_str()) != 0;
    engine_cfg_.enable_prefix_completion = GetPrivateProfileIntW(L"Engine", L"PrefixCompletion", 1, ini.c_str()) != 0;
    engine_cfg_.chinese_punctuation = GetPrivateProfileIntW(L"Engine", L"ChinesePunct", 1, ini.c_str()) != 0;
    engine_cfg_.smart_number_punctuation = GetPrivateProfileIntW(L"Engine", L"SmartNumPunct", 1, ini.c_str()) != 0;
    engine_cfg_.enable_z_pinyin = GetPrivateProfileIntW(L"Engine", L"EnableZPinyin", 1, ini.c_str()) != 0;
    engine_cfg_.enable_emoji = GetPrivateProfileIntW(L"Engine", L"EnableEmoji", 1, ini.c_str()) != 0;
    engine_cfg_.enable_emoji_association = GetPrivateProfileIntW(L"Engine", L"EnableEmojiAssoc", 1, ini.c_str()) != 0;
    engine_cfg_.enable_dynamic_freq = GetPrivateProfileIntW(L"Engine", L"DynamicFreq", 0, ini.c_str()) != 0;
}

void TrayAndManager::save_ui_prefs() const {
    const auto ini = resolve_ui_state_path();
    ensure_ini_utf16le(ini);
    WritePrivateProfileStringW(L"UI", L"ShowStatusBar", show_status_bar_ ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"UI", L"ShowTrayIcon", show_tray_icon_ ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(
        L"UI", L"HideStatusBarFullscreen", hide_statusbar_fullscreen_ ? L"1" : L"0", ini.c_str());

    const std::wstring ps_str = std::to_wstring(engine_cfg_.page_size);
    WritePrivateProfileStringW(L"Engine", L"PageSize", ps_str.c_str(), ini.c_str());
    WritePrivateProfileStringW(
        L"Engine", L"AutoCommitUnique4", engine_cfg_.auto_commit_unique_at_4 ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(
        L"Engine", L"AutoCommit5th", engine_cfg_.auto_commit_on_5th_key ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(
        L"Engine", L"PrefixCompletion", engine_cfg_.enable_prefix_completion ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(
        L"Engine", L"ChinesePunct", engine_cfg_.chinese_punctuation ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(
        L"Engine", L"SmartNumPunct", engine_cfg_.smart_number_punctuation ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(
        L"Engine", L"EnableZPinyin", engine_cfg_.enable_z_pinyin ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(
        L"Engine", L"EnableEmoji", engine_cfg_.enable_emoji ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(
        L"Engine", L"EnableEmojiAssoc", engine_cfg_.enable_emoji_association ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(
        L"Engine", L"DynamicFreq", engine_cfg_.enable_dynamic_freq ? L"1" : L"0", ini.c_str());
}

void TrayAndManager::set_tray_visible(bool visible) {
    show_tray_icon_ = visible;
    if (!host_hwnd_) return;
    if (visible && !tray_added_) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = host_hwnd_;
        nid.uID = 1;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid.uCallbackMessage = WM_APP_TRAY_ICON;
        nid.hIcon = LoadIconW(hinst_, MAKEINTRESOURCEW(100));
        if (!nid.hIcon) nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wcscpy_s(nid.szTip, L"乌鸫五笔86 (Ctrl+Alt+A 快速加词)");
        tray_added_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    } else if (!visible && tray_added_) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = host_hwnd_;
        nid.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        tray_added_ = false;
    }
    if (mgr_chk_tray_) {
        SendMessageW(mgr_chk_tray_, BM_SETCHECK, show_tray_icon_ ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    save_ui_prefs();
}

bool TrayAndManager::is_foreground_fullscreen() const {
    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
        if (quns == QUNS_BUSY ||
            quns == QUNS_RUNNING_D3D_FULL_SCREEN ||
            quns == QUNS_PRESENTATION_MODE) {
            return true;
        }
    }

    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) {
        return false;
    }
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    if (fg_pid == GetCurrentProcessId()) {
        return false;
    }
    wchar_t cls[128]{};
    if (GetClassNameW(fg, cls, static_cast<int>(std::size(cls))) > 0) {
        if (wcscmp(cls, L"Progman") == 0 ||
            wcscmp(cls, L"WorkerW") == 0 ||
            wcscmp(cls, L"Shell_TrayWnd") == 0) {
            return false;
        }
    }

    RECT wr{};
    if (!GetWindowRect(fg, &wr)) {
        return false;
    }
    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) {
        return false;
    }
    return wr.left <= mi.rcMonitor.left &&
           wr.top <= mi.rcMonitor.top &&
           wr.right >= mi.rcMonitor.right &&
           wr.bottom >= mi.rcMonitor.bottom;
}

void TrayAndManager::update_status_bar_visibility() {
    if (!show_status_bar_ || !tip_active_) {
        status_bar_.hide();
        return;
    }
    if (hide_statusbar_fullscreen_ && is_foreground_fullscreen()) {
        status_bar_.hide();
        return;
    }
    status_bar_.show();
}

void TrayAndManager::set_status_bar_enabled(bool enabled) {
    show_status_bar_ = enabled;
    if (!show_status_bar_) {
        status_bar_.hide();
        if (!show_tray_icon_) {
            set_tray_visible(true);
        }
    } else if (tip_active_) {
        bool cm = true;
        bool cp = true;
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            cm = engine_.is_chinese_mode();
            cp = engine_.is_chinese_punctuation();
        }
        status_bar_.set_chinese_mode(cm);
        status_bar_.set_chinese_punctuation(cp);
        update_status_bar_visibility();
    }
    if (mgr_chk_statusbar_) {
        SendMessageW(mgr_chk_statusbar_, BM_SETCHECK, show_status_bar_ ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    save_ui_prefs();
}

void TrayAndManager::sync_mode_controls(bool chinese_mode, bool caps_lock) {
    bool chinese_punct = true;
    bool smart_num_punct = true;
    uint32_t page_size = 5;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        chinese_punct = engine_.is_chinese_punctuation();
        smart_num_punct = engine_.config().smart_number_punctuation;
        page_size = static_cast<uint32_t>(engine_.config().page_size);
    }
    const bool punct_changed = (engine_cfg_.chinese_punctuation != chinese_punct);
    engine_cfg_.chinese_punctuation = chinese_punct;
    shared_mode_.update(chinese_mode, caps_lock, chinese_punct, smart_num_punct, page_size);
    status_bar_.set_chinese_mode(chinese_mode);
    status_bar_.set_caps_lock(caps_lock);
    status_bar_.set_chinese_punctuation(chinese_punct);
    if (mgr_chk_ch_punct_) {
        SendMessageW(mgr_chk_ch_punct_, BM_SETCHECK, chinese_punct ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    if (punct_changed) {
        save_ui_prefs();
    }
    if (mgr_lbl_mode_) {
        const wchar_t* msg = caps_lock
                                 ? L"当前模式：CapsLock 大写直通（再按 CapsLock 恢复）"
                                 : (chinese_mode ? L"当前模式：中文五笔86（按 Shift 切换中/英）"
                                                 : L"当前模式：英文直通（按 Shift 切回五笔）");
        SetWindowTextW(mgr_lbl_mode_, msg);
    }
}

void TrayAndManager::toggle_mode_from_ui() {
    KeyAction act;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        act = engine_.toggle_mode();
    }
    const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
    sync_mode_controls(act.chinese_mode, caps_lock);
    cand_win_.show_status_toast(act.status_toast, 0, 0, 22);
}

void TrayAndManager::toggle_punctuation_from_ui() {
    KeyAction act;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        act = engine_.toggle_punctuation();
        engine_cfg_.chinese_punctuation = act.chinese_punctuation;
    }
    save_ui_prefs();
    const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
    sync_mode_controls(act.chinese_mode, caps_lock);
    cand_win_.show_status_toast(act.status_toast, 0, 0, 22);
}

void TrayAndManager::toggle_standalone_emoji_picker() {
    if (cand_win_.is_standalone_emoji_visible()) {
        cand_win_.hide();
        return;
    }
    standalone_emoji_page_ = 0;
    show_standalone_emoji_page();
}

void TrayAndManager::show_standalone_emoji_page() {
    const auto all_items = aux_dict_.lookup_emoji_by_category(standalone_emoji_cat_, 400);
    constexpr size_t kGridPageSize = 40;
    const size_t total_pages = all_items.empty() ? 1 : ((all_items.size() + kGridPageSize - 1) / kGridPageSize);
    if (standalone_emoji_page_ >= total_pages) {
        standalone_emoji_page_ = total_pages - 1;
    }
    const size_t start = standalone_emoji_page_ * kGridPageSize;
    const size_t end = std::min(start + kGridPageSize, all_items.size());

    std::vector<Candidate> page_items;
    page_items.reserve(end - start);
    for (size_t i = start; i < end; ++i) {
        page_items.push_back(Candidate{all_items[i].text, all_items[i].hint, false, all_items[i].weight});
    }

    int ax = last_caret_x_;
    int ay = last_caret_y_;
    int ah = last_caret_h_;
    if (status_bar_.is_visible() && status_bar_.hwnd()) {
        RECT sb{};
        if (GetWindowRect(status_bar_.hwnd(), &sb)) {
            ax = sb.left;
            ay = sb.top;
            ah = sb.bottom - sb.top;
        }
    }
    cand_win_.show_standalone_emoji(
        page_items, standalone_emoji_page_, total_pages, standalone_emoji_cat_, ax, ay, ah);
}

void TrayAndManager::destroy_theme_brushes() {
    if (brush_canvas_) { DeleteObject(brush_canvas_); brush_canvas_ = nullptr; }
    if (brush_card_) { DeleteObject(brush_card_); brush_card_ = nullptr; }
    if (brush_input_) { DeleteObject(brush_input_); brush_input_ = nullptr; }
}

void TrayAndManager::refresh_theme_resources() {
    light_theme_ = is_windows_light_theme();
    pal_ = get_fluent_palette(light_theme_);
    destroy_theme_brushes();
    brush_canvas_ = CreateSolidBrush(pal_.canvas_bg);
    brush_card_ = CreateSolidBrush(pal_.card_bg);
    brush_input_ = CreateSolidBrush(pal_.input_bg);

    if (manager_hwnd_) {
        apply_win11_window_frame(manager_hwnd_, !light_theme_, pal_.canvas_bg, pal_.text);
        apply_listview_theme();
        const wchar_t* chk_theme = light_theme_ ? nullptr : L"";
        for (HWND chk : {mgr_chk_statusbar_, mgr_chk_tray_, mgr_chk_auto4_, mgr_chk_auto5_,
                         mgr_chk_prefix_, mgr_chk_ch_punct_, mgr_chk_num_punct_,
                         mgr_chk_z_pinyin_, mgr_chk_emoji_, mgr_chk_emoji_assoc_,
                         mgr_chk_dynamic_freq_, mgr_chk_fullscreen_hide_}) {
            if (chk) {
                SetWindowTheme(chk, chk_theme, chk_theme);
            }
        }
        if (mgr_cmb_pagesize_) {
            SetWindowTheme(mgr_cmb_pagesize_, light_theme_ ? L"Explorer" : L"DarkMode_CFD", nullptr);
        }
        InvalidateRect(manager_hwnd_, nullptr, TRUE);
    }
    if (quickadd_hwnd_) {
        apply_win11_window_frame(quickadd_hwnd_, !light_theme_, pal_.canvas_bg, pal_.text);
        InvalidateRect(quickadd_hwnd_, nullptr, TRUE);
    }
}

void TrayAndManager::apply_listview_theme() {
    if (!mgr_list_) {
        return;
    }
    SetWindowTheme(mgr_list_, light_theme_ ? L"Explorer" : L"DarkMode_Explorer", nullptr);
    ListView_SetBkColor(mgr_list_, pal_.card_bg);
    ListView_SetTextBkColor(mgr_list_, pal_.card_bg);
    ListView_SetTextColor(mgr_list_, pal_.text);
}

void TrayAndManager::destroy() {
    if (ll_kb_hook_) {
        UnhookWindowsHookEx(ll_kb_hook_);
        ll_kb_hook_ = nullptr;
    }
    if (g_tray_for_hook == this) {
        g_tray_for_hook = nullptr;
    }
    shared_mode_.close();
    if (host_hwnd_) {
        KillTimer(host_hwnd_, kWatchTimerId);
        KillTimer(host_hwnd_, kStatusHideTimerId);
        KillTimer(host_hwnd_, kShiftFallbackTimerId);
        UnregisterHotKey(host_hwnd_, kHotkeyQuickAddId);
        if (tray_added_) {
            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = host_hwnd_;
            nid.uID = 1;
            Shell_NotifyIconW(NIM_DELETE, &nid);
            tray_added_ = false;
        }
        DestroyWindow(host_hwnd_);
        host_hwnd_ = nullptr;
    }
    if (quickadd_hwnd_) {
        DestroyWindow(quickadd_hwnd_);
        quickadd_hwnd_ = nullptr;
    }
    if (manager_hwnd_) {
        DestroyWindow(manager_hwnd_);
        manager_hwnd_ = nullptr;
    }
    if (ui_font_) { DeleteObject(ui_font_); ui_font_ = nullptr; }
    if (title_font_) { DeleteObject(title_font_); title_font_ = nullptr; }
    if (section_font_) { DeleteObject(section_font_); section_font_ = nullptr; }
    if (small_font_) { DeleteObject(small_font_); small_font_ = nullptr; }
    if (mono_font_) { DeleteObject(mono_font_); mono_font_ = nullptr; }
    if (brand_icon_) { DestroyIcon(brand_icon_); brand_icon_ = nullptr; }
    if (list_row_img_) { ImageList_Destroy(list_row_img_); list_row_img_ = nullptr; }
    destroy_theme_brushes();
}

void TrayAndManager::show_manager() {
    if (!manager_hwnd_) {
        create_manager_window();
    }
    ShowWindow(manager_hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(manager_hwnd_);
    populate_phrase_listview();
    sync_settings_controls();
    update_sync_path_display();
}

void TrayAndManager::show_quick_add() {
    if (!quickadd_hwnd_) {
        create_quickadd_window();
    }
    const std::wstring clip = read_short_clipboard_text(quickadd_hwnd_);
    if (!clip.empty()) {
        SetWindowTextW(qa_edit_phrase_, clip.c_str());
        SendMessageW(qa_edit_phrase_, EM_SETSEL, 0, -1);
    } else {
        SetWindowTextW(qa_edit_phrase_, L"");
    }
    SetWindowTextW(qa_edit_custom_, L"");
    update_code_preview(qa_edit_phrase_, qa_edit_custom_, qa_lbl_preview_);
    ShowWindow(quickadd_hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(quickadd_hwnd_);
    SetFocus(qa_edit_phrase_);
}

void TrayAndManager::refresh_phrase_list() {
    if (manager_hwnd_ && IsWindowVisible(manager_hwnd_)) {
        populate_phrase_listview();
    }
}

StatusBarWindow::Callbacks TrayAndManager::status_bar_callbacks() {
    StatusBarWindow::Callbacks cb;
    cb.on_toggle_mode = [this]() { toggle_mode_from_ui(); };
    cb.on_toggle_punct = [this]() { toggle_punctuation_from_ui(); };
    cb.on_open_emoji = [this]() { toggle_standalone_emoji_picker(); };
    cb.on_quick_add = [this]() { show_quick_add(); };
    cb.on_open_manager = [this]() { show_manager(); };
    cb.on_context_menu = [this](POINT pt) { show_tray_menu(&pt); };
    return cb;
}

LRESULT CALLBACK TrayAndManager::host_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TrayAndManager* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<TrayAndManager*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->host_hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<TrayAndManager*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handle_host_msg(msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT TrayAndManager::handle_host_msg(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_HOTKEY:
        if (wp == kHotkeyQuickAddId) {
            show_quick_add();
            return 0;
        }
        break;
    case WM_TIMER:
        if (wp == kWatchTimerId) {
            bool reloaded = false;
            {
                std::lock_guard<std::mutex> lk(engine_mutex_);
                const auto phrases_path = user_dict_.loaded_path();
                const bool u_changed = user_dict_.reload_if_changed(phrases_path, dict_);
                const bool e_changed = aux_dict_.reload_user_emoji_if_changed(resolve_user_emoji_path(phrases_path));
                const bool f_changed = freq_store_.reload_if_changed(resolve_user_freq_path(phrases_path));
                if (u_changed || e_changed || f_changed) {
                    engine_.refresh_candidates();
                }
                reloaded = u_changed;
            }
            if (reloaded) {
                refresh_phrase_list();
            }
            if (tip_active_ && show_status_bar_) {
                update_status_bar_visibility();
            }
            return 0;
        }
        if (wp == kStatusHideTimerId) {
            KillTimer(host_hwnd_, kStatusHideTimerId);
            tip_active_ = false;
            status_bar_.hide();
            if (cand_win_.is_standalone_emoji_visible()) {
                cand_win_.hide();
            }
            return 0;
        }
        if (wp == kShiftFallbackTimerId) {
            KillTimer(host_hwnd_, kShiftFallbackTimerId);
            if (pending_shift_commit_) {
                pending_shift_commit_ = false;
                const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
                if (!caps_lock) {
                    KeyAction act;
                    {
                        std::lock_guard<std::mutex> lk(engine_mutex_);
                        act = engine_.toggle_mode();
                    }
                    sync_mode_controls(act.chinese_mode, caps_lock);
                    cand_win_.show_status_toast(act.status_toast, last_caret_x_, last_caret_y_, last_caret_h_);
                }
            }
            return 0;
        }
        break;
    case WM_APP_TIP_ACTIVE:
        KillTimer(host_hwnd_, kStatusHideTimerId);
        tip_active_ = true;
        sync_mode_controls(wp != 0, lp != 0);
        update_status_bar_visibility();
        return 0;
    case WM_APP_TIP_INACTIVE:
        SetTimer(host_hwnd_, kStatusHideTimerId, 250, nullptr);
        return 0;
    case WM_APP_SYNC_MODE:
        if (pending_shift_commit_) {
            pending_shift_commit_ = false;
            KillTimer(host_hwnd_, kShiftFallbackTimerId);
        }
        sync_mode_controls(wp != 0, lp != 0);
        return 0;
    case WM_APP_SHIFT_TOGGLE:
        handle_shift_toggle_global();
        return 0;
    case WM_APP_SYNC_CAPS:
        handle_caps_sync_global();
        return 0;
    case WM_APP_SHOW_MANAGER:
        show_manager();
        return 0;
    case WM_APP_SHOW_QUICKADD:
        show_quick_add();
        return 0;
    case WM_APP_UPDATE_CAND: {
        auto* upd = reinterpret_cast<UiCandidateUpdate*>(lp);
        if (upd) {
            last_caret_x_ = upd->caret_x;
            last_caret_y_ = upd->caret_y;
            last_caret_h_ = upd->caret_h;
            cand_win_.update_and_show(upd->action, upd->caret_x, upd->caret_y, upd->caret_h);
            delete upd;
        }
        return 0;
    }
    case WM_APP_HIDE_CAND:
        cand_win_.hide();
        return 0;
    case WM_APP_REFRESH_PHRASES:
        refresh_phrase_list();
        return 0;
    case WM_APP_TRAY_ICON:
        if (lp == WM_LBUTTONDBLCLK) {
            show_manager();
        } else if (lp == WM_RBUTTONUP) {
            show_tray_menu();
        }
        return 0;
    case WM_CLOSE:
        PostQuitMessage(0);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_TRAY_MANAGER:
            show_manager();
            return 0;
        case ID_TRAY_QUICKADD:
            show_quick_add();
            return 0;
        case ID_TRAY_OPEN_FILE:
            open_user_dict_file();
            return 0;
        case ID_TRAY_TOGGLE_STATUSBAR:
            set_status_bar_enabled(!show_status_bar_);
            return 0;
        case ID_TRAY_TOGGLE_TRAYICON:
            set_tray_visible(!show_tray_icon_);
            return 0;
        case ID_TRAY_TOGGLE_PUNCT:
            toggle_punctuation_from_ui();
            return 0;
        case ID_TRAY_EMOJI:
            toggle_standalone_emoji_picker();
            return 0;
        case ID_TRAY_RELOAD: {
            {
                std::lock_guard<std::mutex> lk(engine_mutex_);
                user_dict_.load(user_dict_.loaded_path(), dict_, nullptr);
                engine_.refresh_candidates();
            }
            refresh_phrase_list();
            return 0;
        }
        case ID_TRAY_EXIT:
            PostQuitMessage(0);
            return 0;
        default:
            break;
        }
        break;
    default:
        break;
    }
    return DefWindowProcW(host_hwnd_, msg, wp, lp);
}

void TrayAndManager::show_tray_menu(const POINT* anchor) {
    POINT pt{};
    if (anchor) {
        pt = *anchor;
    } else {
        GetCursorPos(&pt);
    }
    bool chinese_punct = true;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        chinese_punct = engine_.is_chinese_punctuation();
    }
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_TRAY_MANAGER, L"打开工作台与试打区");
    AppendMenuW(menu, MF_STRING, ID_TRAY_QUICKADD, L"极速添加词组 (Ctrl+Alt+A)");
    AppendMenuW(menu, MF_STRING, ID_TRAY_EMOJI, L"打开 Emoji 表情面板 (zv)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (chinese_punct ? MF_CHECKED : 0), ID_TRAY_TOGGLE_PUNCT, L"中文标点 (Ctrl+.)");
    AppendMenuW(menu, MF_STRING | (show_status_bar_ ? MF_CHECKED : 0), ID_TRAY_TOGGLE_STATUSBAR, L"显示悬浮输入法栏 (切入即现)");
    AppendMenuW(menu, MF_STRING | (show_tray_icon_ ? MF_CHECKED : 0), ID_TRAY_TOGGLE_TRAYICON, L"显示系统托盘图标");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN_FILE, L"打开自定义词库文件 (user_phrases.txt)");
    AppendMenuW(menu, MF_STRING, ID_TRAY_RELOAD, L"立即重载词库");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"退出乌鸫五笔86");

    SetForegroundWindow(host_hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, host_hwnd_, nullptr);
    DestroyMenu(menu);
}

void TrayAndManager::create_manager_window() {
    POINT cur_pt{};
    GetCursorPos(&cur_pt);
    HMONITOR mon = MonitorFromPoint(cur_pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    const DWORD style = WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX & ~WS_SIZEBOX;
    manager_hwnd_ = CreateWindowExW(
        0,
        kManagerClass,
        L"乌鸫五笔86 工作台",
        style,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        960,
        680,
        nullptr,
        nullptr,
        hinst_,
        this);

    const UINT dpi = GetDpiForWindow(manager_hwnd_);
    mgr_dpi_ = dpi ? dpi : 96;
    auto S = [this](int dip) { return dpi_scale(dip, mgr_dpi_); };

    RECT wr{0, 0, S(960), S(680)};
    AdjustWindowRectExForDpi(&wr, style, FALSE, 0, mgr_dpi_);
    const int win_w = wr.right - wr.left;
    const int win_h = wr.bottom - wr.top;
    const int wx = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - win_w) / 2;
    const int wy = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - win_h) / 2;
    SetWindowPos(manager_hwnd_, nullptr, wx, wy, win_w, win_h, SWP_NOZORDER | SWP_NOACTIVATE);

    if (!ui_font_) {
        ui_font_ = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    }
    if (!title_font_) {
        title_font_ = CreateFontW(-S(19), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    }
    if (!section_font_) {
        section_font_ = CreateFontW(-S(15), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                    DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    }
    if (!small_font_) {
        small_font_ = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    }
    if (!mono_font_) {
        mono_font_ = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 FIXED_PITCH | FF_MODERN, L"Consolas");
    }
    if (!brand_icon_) {
        brand_icon_ = static_cast<HICON>(LoadImageW(
            hinst_, MAKEINTRESOURCEW(100), IMAGE_ICON, S(28), S(28), LR_DEFAULTCOLOR));
    }

    active_tab_ = 0;
    tab0_ctrls_.clear();
    tab1_ctrls_.clear();
    mgr_cards_.clear();
    mgr_input_frames_.clear();
    settings_cards_.clear();
    settings_input_frames_.clear();

    mgr_tab_bar_rect_ = RECT{S(392), S(14), S(674), S(52)};

    mgr_cards_.push_back(RECT{S(20), S(66), S(524), S(196)});  // Card 1: Quick add
    mgr_cards_.push_back(RECT{S(20), S(210), S(524), S(486)}); // Card 2: User dict list
    mgr_cards_.push_back(RECT{S(20), S(500), S(524), S(658)}); // Card 3: Bulk import
    mgr_cards_.push_back(RECT{S(540), S(66), S(940), S(658)}); // Card 4: Live playground

    settings_cards_.push_back(RECT{S(20), S(66), S(484), S(658)});  // Card A: Engine settings
    settings_cards_.push_back(RECT{S(500), S(66), S(940), S(658)}); // Card B: Sync path

    auto make_lbl = [&](int id, const wchar_t* text, int x, int y, int w, int h, HFONT font = nullptr, DWORD extra = 0, std::vector<HWND>* group = nullptr) -> HWND {
        const DWORD vis = (group == &tab1_ctrls_) ? 0 : WS_VISIBLE;
        HWND hWnd = CreateWindowExW(
            0, L"STATIC", text, WS_CHILD | vis | extra,
            S(x), S(y), S(w), S(h), manager_hwnd_,
            id ? reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)) : nullptr, hinst_, nullptr);
        set_ctrl_font(hWnd, font ? font : ui_font_);
        if (group) group->push_back(hWnd);
        return hWnd;
    };
    auto make_flat_edit = [&](int id, const wchar_t* cue, int x, int y, int w, int h, DWORD extra = 0, HFONT font = nullptr, std::vector<HWND>* group = nullptr, std::vector<RECT>* frames = nullptr) -> HWND {
        std::vector<RECT>& target_frames = frames ? *frames : mgr_input_frames_;
        target_frames.push_back(RECT{S(x), S(y), S(x + w), S(y + h)});
        const int pad_x = 6;
        const int pad_y = 6;
        const DWORD vis = (group == &tab1_ctrls_) ? 0 : WS_VISIBLE;
        HWND hWnd = CreateWindowExW(
            0, L"EDIT", L"", WS_CHILD | vis | WS_TABSTOP | extra,
            S(x + pad_x), S(y + pad_y), S(w - 2 * pad_x), S(h - 2 * pad_y),
            manager_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst_, nullptr);
        set_ctrl_font(hWnd, font ? font : ui_font_);
        SendMessageW(hWnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(2), S(2)));
        if (cue && *cue) {
            SendMessageW(hWnd, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
        }
        if (group) group->push_back(hWnd);
        return hWnd;
    };
    auto make_btn = [&](int id, const wchar_t* text, int x, int y, int w, int h, std::vector<HWND>* group = nullptr) -> HWND {
        const DWORD vis = (group == &tab1_ctrls_) ? 0 : WS_VISIBLE;
        HWND hWnd = CreateWindowExW(
            0, L"BUTTON", text, WS_CHILD | vis | WS_TABSTOP | BS_OWNERDRAW,
            S(x), S(y), S(w), S(h), manager_hwnd_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst_, nullptr);
        set_ctrl_font(hWnd, ui_font_);
        if (group) group->push_back(hWnd);
        return hWnd;
    };
    auto make_chk = [&](int id, const wchar_t* text, int x, int y, int w, int h, std::vector<HWND>* group) -> HWND {
        const DWORD vis = (group == &tab1_ctrls_) ? 0 : WS_VISIBLE;
        HWND hWnd = CreateWindowExW(
            0, L"BUTTON", text, WS_CHILD | vis | WS_TABSTOP | BS_AUTOCHECKBOX,
            S(x), S(y), S(w), S(h), manager_hwnd_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst_, nullptr);
        set_ctrl_font(hWnd, ui_font_);
        if (group) group->push_back(hWnd);
        return hWnd;
    };

    // Header bar
    make_lbl(ID_MGR_LBL_TITLE, L"乌鸫五笔86 工作台", 58, 13, 240, 24, title_font_);
    make_lbl(ID_MGR_LBL_SUBTITLE, L"自定义词组管理 · 86 自动算码 · 即时试打", 58, 38, 320, 18, small_font_);

    mgr_tab_dict_ = make_btn(ID_MGR_TAB_DICT, L"词库与试打", 396, 18, 130, 30);
    mgr_tab_settings_ = make_btn(ID_MGR_TAB_SETTINGS, L"输入与同步设置", 532, 18, 138, 30);

    mgr_chk_statusbar_ = CreateWindowExW(
        0, L"BUTTON", L"悬浮输入法栏", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        S(692), S(24), S(124), S(24), manager_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_MGR_CHK_STATUSBAR)), hinst_, nullptr);
    set_ctrl_font(mgr_chk_statusbar_, ui_font_);
    SendMessageW(mgr_chk_statusbar_, BM_SETCHECK, show_status_bar_ ? BST_CHECKED : BST_UNCHECKED, 0);

    mgr_chk_tray_ = CreateWindowExW(
        0, L"BUTTON", L"托盘图标", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        S(826), S(24), S(104), S(24), manager_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_MGR_CHK_TRAY)), hinst_, nullptr);
    set_ctrl_font(mgr_chk_tray_, ui_font_);
    SendMessageW(mgr_chk_tray_, BM_SETCHECK, show_tray_icon_ ? BST_CHECKED : BST_UNCHECKED, 0);

    // === Tab 0: 词库与试打 ===
    // Card 1: Add custom phrase
    make_lbl(0, L"添加自定义词组", 36, 78, 200, 22, section_font_, 0, &tab0_ctrls_);
    make_lbl(ID_MGR_LBL_HINT, L"输入中文自动生成 86 五笔编码", 170, 81, 240, 18, small_font_, 0, &tab0_ctrls_);
    mgr_edit_phrase_ = make_flat_edit(ID_MGR_PHRASE, L"词组，如：哈基米 / 乌鸫五笔", 36, 108, 228, 34, ES_AUTOHSCROLL, nullptr, &tab0_ctrls_);
    mgr_edit_custom_ = make_flat_edit(ID_MGR_CUSTOM, L"自定义编码 (可选)", 274, 108, 132, 34, ES_AUTOHSCROLL, mono_font_, &tab0_ctrls_);
    make_btn(ID_MGR_ADD, L"添加词组", 416, 108, 92, 34, &tab0_ctrls_);
    mgr_lbl_preview_ = make_lbl(ID_MGR_LBL_PREVIEW, L"自动 86 编码预览：等待输入词组...", 36, 154, 472, 22, small_font_, 0, &tab0_ctrls_);

    // Card 2: User phrase list
    make_lbl(0, L"个人词库", 36, 222, 90, 22, section_font_, 0, &tab0_ctrls_);
    mgr_lbl_count_ = make_lbl(ID_MGR_LBL_COUNT, L"共 0 条", 116, 225, 110, 18, small_font_, 0, &tab0_ctrls_);
    mgr_edit_search_ = make_flat_edit(ID_MGR_SEARCH, L"按词组或编码搜索...", 36, 252, 286, 32, ES_AUTOHSCROLL, nullptr, &tab0_ctrls_);
    make_btn(ID_MGR_OPEN_FILE, L"打开 TXT", 332, 252, 84, 32, &tab0_ctrls_);
    make_btn(ID_MGR_DELETE, L"删除选中", 424, 252, 84, 32, &tab0_ctrls_);

    mgr_list_ = CreateWindowExW(
        0,
        WC_LISTVIEWW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        S(36),
        S(294),
        S(472),
        S(178),
        manager_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_MGR_LIST)),
        hinst_,
        nullptr);
    set_ctrl_font(mgr_list_, ui_font_);
    tab0_ctrls_.push_back(mgr_list_);
    ListView_SetExtendedListViewStyle(
        mgr_list_,
        LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    if (!list_row_img_) {
        list_row_img_ = ImageList_Create(1, S(28), ILC_COLOR32, 1, 1);
    }
    ListView_SetImageList(mgr_list_, list_row_img_, LVSIL_SMALL);

    auto add_col = [&](int idx, const wchar_t* name, int width) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<wchar_t*>(name);
        col.cx = S(width);
        col.iSubItem = idx;
        ListView_InsertColumn(mgr_list_, idx, &col);
    };
    add_col(0, L"词组", 204);
    add_col(1, L"五笔编码", 130);
    add_col(2, L"编码来源", 116);

    // Card 3: Bulk import
    make_lbl(0, L"批量导入", 36, 512, 90, 22, section_font_, 0, &tab0_ctrls_);
    make_lbl(ID_MGR_LBL_HINT, L"每行一条：词组、词组\\t编码 或 编码=词组", 122, 515, 360, 18, small_font_, 0, &tab0_ctrls_);
    mgr_edit_bulk_ = make_flat_edit(
        ID_MGR_BULK_EDIT, nullptr, 36, 542, 354, 100,
        WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, nullptr, &tab0_ctrls_);
    SetWindowTextW(mgr_edit_bulk_, L"哈基米\r\n乌鸫五笔");
    make_btn(ID_MGR_BULK_ADD, L"批量导入\n自动编码", 400, 542, 108, 100, &tab0_ctrls_);

    // Card 4: Instant live typing playground
    make_lbl(0, L"即时五笔86 试打区", 558, 78, 220, 22, section_font_, 0, &tab0_ctrls_);
    make_btn(ID_MGR_TOGGLE_MODE, L"切换中/英", 828, 76, 94, 30, &tab0_ctrls_);
    mgr_lbl_mode_ = make_lbl(
        ID_MGR_LBL_MODE,
        L"当前模式：中文五笔86（按 Shift 切换中/英）",
        558, 112, 364, 20, small_font_, 0, &tab0_ctrls_);
    make_lbl(
        ID_MGR_LBL_HINT,
        L"试试：kaoy 哈基米 · kaoz 通配 · zwo 拼音反查 · zv 表情",
        558, 134, 364, 18, small_font_, 0, &tab0_ctrls_);

    mgr_edit_playground_ = make_flat_edit(
        ID_MGR_PLAYGROUND, L"点击此处直接试打五笔...", 558, 160, 364, 482,
        WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, nullptr, &tab0_ctrls_);
    SetWindowSubclass(mgr_edit_playground_, playground_edit_proc, 1, reinterpret_cast<DWORD_PTR>(this));

    // === Tab 1: 输入与同步设置 ===
    // Card A: 输入引擎与体验设置
    make_lbl(0, L"输入引擎与体验设置", 40, 82, 260, 24, section_font_, 0, &tab1_ctrls_);
    make_lbl(ID_MGR_SETTINGS_SUBTITLE, L"修改后立即生效并保存到本地配置", 40, 110, 380, 18, small_font_, 0, &tab1_ctrls_);
    make_lbl(0, L"每页候选数：", 40, 146, 100, 22, ui_font_, 0, &tab1_ctrls_);

    mgr_cmb_pagesize_ = CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        S(146), S(142), S(96), S(180), manager_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_MGR_CMB_PAGESIZE)), hinst_, nullptr);
    set_ctrl_font(mgr_cmb_pagesize_, ui_font_);
    for (const wchar_t* opt : {L"5 个", L"6 个", L"7 个", L"8 个", L"9 个"}) {
        SendMessageW(mgr_cmb_pagesize_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(opt));
    }
    tab1_ctrls_.push_back(mgr_cmb_pagesize_);

    mgr_chk_auto4_ = make_chk(ID_MGR_CHK_AUTO4, L"四码唯一候选自动上屏", 40, 186, 410, 24, &tab1_ctrls_);
    mgr_chk_auto5_ = make_chk(ID_MGR_CHK_AUTO5, L"第五码自动顶字上屏", 40, 224, 410, 24, &tab1_ctrls_);
    mgr_chk_prefix_ = make_chk(ID_MGR_CHK_PREFIX, L"开启 1~3 码前缀联想提示", 40, 262, 410, 24, &tab1_ctrls_);
    mgr_chk_ch_punct_ = make_chk(ID_MGR_CHK_CH_PUNCT, L"中文模式使用中文标点（Ctrl + . 切换）", 40, 300, 410, 24, &tab1_ctrls_);
    mgr_chk_num_punct_ = make_chk(ID_MGR_CHK_NUM_PUNCT, L"数字后输入 . 和 : 自动半角", 40, 338, 410, 24, &tab1_ctrls_);
    mgr_chk_z_pinyin_ = make_chk(ID_MGR_CHK_Z_PINYIN, L"启用 z 键临时拼音反查五笔编码", 40, 376, 410, 24, &tab1_ctrls_);
    mgr_chk_emoji_ = make_chk(ID_MGR_CHK_EMOJI, L"启用 zv 关键词搜索 Emoji 表情", 40, 414, 410, 24, &tab1_ctrls_);
    mgr_chk_emoji_assoc_ = make_chk(ID_MGR_CHK_EMOJI_ASSOC, L"输入字词时候选栏联想关联 Emoji（如 笑死→😂）", 40, 452, 410, 24, &tab1_ctrls_);
    mgr_chk_dynamic_freq_ = make_chk(ID_MGR_CHK_DYNAMIC_FREQ, L"开启重码选词动态调频（常用重码自动靠前）", 40, 490, 410, 24, &tab1_ctrls_);
    mgr_chk_fullscreen_hide_ = make_chk(ID_MGR_CHK_FULLSCREEN_HIDE, L"全屏应用时自动隐藏悬浮状态栏", 40, 528, 410, 24, &tab1_ctrls_);

    // Card B: 个人词库路径与多机同步
    make_lbl(0, L"个人词库路径与多机同步", 520, 82, 280, 24, section_font_, 0, &tab1_ctrls_);
    make_lbl(0, L"当前生效词库路径：", 520, 120, 200, 20, ui_font_, 0, &tab1_ctrls_);
    mgr_edit_sync_path_ = make_flat_edit(
        ID_MGR_SYNC_PATH, nullptr, 520, 148, 400, 72,
        ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, small_font_, &tab1_ctrls_, &settings_input_frames_);

    make_btn(ID_MGR_BTN_SYNC_DIR, L"选择同步目录...", 520, 240, 194, 36, &tab1_ctrls_);
    make_btn(ID_MGR_BTN_SYNC_FILE, L"选择词库文件...", 726, 240, 194, 36, &tab1_ctrls_);
    make_btn(ID_MGR_BTN_SYNC_RESET, L"恢复默认路径", 520, 288, 194, 36, &tab1_ctrls_);
    make_btn(ID_MGR_BTN_SYNC_OPEN_DIR, L"打开所在目录", 726, 288, 194, 36, &tab1_ctrls_);

    make_lbl(
        ID_MGR_SYNC_NOTE,
        L"多机同步说明：\r\n"
        L"• 点击「选择同步目录...」将个人词库 (user_phrases.txt) 放到 Synology Drive、OneDrive 或 Dropbox 同步目录中。\r\n"
        L"• 后台每 500ms 自动检测变化并热重载；同目录下的 user_emoji.txt（自定义表情/颜文字）与 user_freq.txt（重码调频记录）也会同步。\r\n"
        L"• 切换路径时若目标已存在词库文件，可选择合并当前词条或直接切换。",
        520, 348, 400, 160, small_font_, 0, &tab1_ctrls_);

    sync_settings_controls();
    update_sync_path_display();
    refresh_theme_resources();
}

void TrayAndManager::create_quickadd_window() {
    POINT cur_pt{};
    GetCursorPos(&cur_pt);
    HMONITOR mon = MonitorFromPoint(cur_pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    const DWORD ex_style = WS_EX_TOPMOST;
    quickadd_hwnd_ = CreateWindowExW(
        ex_style,
        kQuickAddClass,
        L"极速加词 — 乌鸫五笔86",
        style,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        460,
        248,
        nullptr,
        nullptr,
        hinst_,
        this);

    const UINT dpi = GetDpiForWindow(quickadd_hwnd_);
    qa_dpi_ = dpi ? dpi : 96;
    auto S = [this](int dip) { return dpi_scale(dip, qa_dpi_); };

    RECT wr{0, 0, S(460), S(248)};
    AdjustWindowRectExForDpi(&wr, style, FALSE, ex_style, qa_dpi_);
    const int win_w = wr.right - wr.left;
    const int win_h = wr.bottom - wr.top;
    const int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - win_w) / 2;
    const int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - win_h) / 3;
    SetWindowPos(quickadd_hwnd_, HWND_TOPMOST, x, y, win_w, win_h, SWP_NOACTIVATE);

    if (!ui_font_) {
        ui_font_ = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    }
    if (!section_font_) {
        section_font_ = CreateFontW(-S(15), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                    DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    }
    if (!small_font_) {
        small_font_ = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    }
    if (!mono_font_) {
        mono_font_ = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 FIXED_PITCH | FF_MODERN, L"Consolas");
    }

    qa_cards_.clear();
    qa_input_frames_.clear();
    qa_cards_.push_back(RECT{S(14), S(14), S(446), S(234)});

    auto make_lbl = [&](int id, const wchar_t* text, int lx, int ly, int lw, int lh, HFONT font = nullptr) -> HWND {
        HWND hWnd = CreateWindowExW(
            0, L"STATIC", text, WS_CHILD | WS_VISIBLE,
            S(lx), S(ly), S(lw), S(lh), quickadd_hwnd_,
            id ? reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)) : nullptr, hinst_, nullptr);
        set_ctrl_font(hWnd, font ? font : ui_font_);
        return hWnd;
    };
    auto make_flat_edit = [&](int id, const wchar_t* cue, int lx, int ly, int lw, int lh, HFONT font = nullptr) -> HWND {
        qa_input_frames_.push_back(RECT{S(lx), S(ly), S(lx + lw), S(ly + lh)});
        HWND hWnd = CreateWindowExW(
            0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            S(lx + 6), S(ly + 6), S(lw - 12), S(lh - 12),
            quickadd_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst_, nullptr);
        set_ctrl_font(hWnd, font ? font : ui_font_);
        SendMessageW(hWnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(2), S(2)));
        if (cue && *cue) {
            SendMessageW(hWnd, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
        }
        return hWnd;
    };

    make_lbl(ID_QA_LBL_TITLE, L"极速添加自定义词组", 30, 26, 200, 22, section_font_);
    make_lbl(ID_QA_LBL_SUB, L"Enter 添加 · Esc 取消", 294, 29, 136, 18, small_font_);

    make_lbl(0, L"词组", 30, 62, 78, 22);
    qa_edit_phrase_ = make_flat_edit(ID_QA_PHRASE, L"输入词组，如：哈基米 / 乌鸫五笔", 114, 56, 314, 34);

    qa_lbl_preview_ = make_lbl(ID_QA_LBL_PREVIEW, L"自动 86 五笔编码：等待输入...", 114, 98, 314, 20, small_font_);

    make_lbl(0, L"自定义编码", 30, 128, 78, 22);
    qa_edit_custom_ = make_flat_edit(ID_QA_CUSTOM, L"留空则使用上方自动编码", 114, 122, 314, 34, mono_font_);

    HWND cancel_btn = CreateWindowExW(
        0, L"BUTTON", L"取消 (Esc)", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        S(204), S(178), S(98), S(36), quickadd_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_QA_CANCEL)), hinst_, nullptr);
    set_ctrl_font(cancel_btn, ui_font_);

    HWND ok_btn = CreateWindowExW(
        0, L"BUTTON", L"确定添加 (Enter)", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        S(312), S(178), S(116), S(36), quickadd_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_QA_OK)), hinst_, nullptr);
    set_ctrl_font(ok_btn, ui_font_);

    refresh_theme_resources();
}

void TrayAndManager::update_code_preview(HWND edit_phrase, HWND edit_custom, HWND label_preview) {
    const std::string phrase = trim_ascii_ws(get_window_utf8(edit_phrase));
    const std::string custom = trim_ascii_ws(get_window_utf8(edit_custom));
    if (phrase.empty()) {
        SetWindowTextW(label_preview, L"自动 86 编码预览：等待输入词组...");
        return;
    }
    const auto enc = encode_phrase_86(dict_, phrase);
    if (!custom.empty()) {
        std::wstring msg = L"将使用自定义编码：" + utf8_to_wide(custom);
        if (enc.ok) {
            msg += L"（标准 86 自动编码为：" + utf8_to_wide(enc.code) + L"）";
        }
        SetWindowTextW(label_preview, msg.c_str());
        return;
    }
    if (enc.ok) {
        std::wstring msg = L"自动 86 五笔编码：" + utf8_to_wide(enc.code);
        SetWindowTextW(label_preview, msg.c_str());
    } else {
        std::wstring msg = L"编码提示：" + utf8_to_wide(enc.error);
        SetWindowTextW(label_preview, msg.c_str());
    }
}

void TrayAndManager::add_phrase_from_controls(HWND edit_phrase, HWND edit_custom, HWND parent_hwnd) {
    const std::string phrase = trim_ascii_ws(get_window_utf8(edit_phrase));
    const std::string custom = trim_ascii_ws(get_window_utf8(edit_custom));
    AddPhraseResult res;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        res = user_dict_.add_phrase(phrase, custom, dict_);
        if (res.ok) {
            engine_.refresh_candidates();
        }
    }
    if (!res.ok) {
        const std::wstring err_w = utf8_to_wide(res.error);
        MessageBoxW(parent_hwnd, err_w.c_str(), L"添加失败", MB_OK | MB_ICONWARNING);
        return;
    }

    SetWindowTextW(edit_phrase, L"");
    SetWindowTextW(edit_custom, L"");
    populate_phrase_listview();
    if (parent_hwnd == manager_hwnd_ && mgr_lbl_preview_) {
        std::wstring ok_msg = L"已生效！词组「" + utf8_to_wide(phrase) + L"」-> " + utf8_to_wide(res.final_code);
        SetWindowTextW(mgr_lbl_preview_, ok_msg.c_str());
    }
    if (parent_hwnd == quickadd_hwnd_) {
        ShowWindow(quickadd_hwnd_, SW_HIDE);
        cand_win_.show_status_toast("已添加: " + res.final_code, 0, 0, 22);
    }
}

void TrayAndManager::populate_phrase_listview() {
    if (!mgr_list_) {
        return;
    }
    const std::string filter = trim_ascii_ws(get_window_utf8(mgr_edit_search_));
    std::vector<UserPhrase> items;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        items = user_dict_.all_phrases();
    }

    SendMessageW(mgr_list_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(mgr_list_);

    int row = 0;
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        if (!filter.empty() &&
            it->phrase.find(filter) == std::string::npos &&
            it->code.find(filter) == std::string::npos) {
            continue;
        }
        std::wstring wp = utf8_to_wide(it->phrase);
        std::wstring wc = utf8_to_wide(it->code);
        std::wstring ws = it->custom_code ? L"自定义编码" : L"86自动算码";

        LVITEMW lvi{};
        lvi.mask = LVIF_TEXT;
        lvi.iItem = row;
        lvi.pszText = wp.data();
        const int inserted = ListView_InsertItem(mgr_list_, &lvi);
        ListView_SetItemText(mgr_list_, inserted, 1, wc.data());
        ListView_SetItemText(mgr_list_, inserted, 2, ws.data());
        ++row;
    }
    SendMessageW(mgr_list_, WM_SETREDRAW, TRUE, 0);
    if (mgr_lbl_count_) {
        const std::wstring cnt_msg = L"共 " + std::to_wstring(row) + L" 条";
        SetWindowTextW(mgr_lbl_count_, cnt_msg.c_str());
    }
}

void TrayAndManager::delete_selected_phrase() {
    if (!mgr_list_) {
        return;
    }
    const int sel = ListView_GetNextItem(mgr_list_, -1, LVNI_SELECTED);
    if (sel < 0) {
        return;
    }
    wchar_t wphrase[256]{};
    wchar_t wcode[64]{};
    ListView_GetItemText(mgr_list_, sel, 0, wphrase, 256);
    ListView_GetItemText(mgr_list_, sel, 1, wcode, 64);

    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        user_dict_.remove_phrase(wide_to_utf8(wphrase), wide_to_utf8(wcode));
        engine_.refresh_candidates();
    }
    populate_phrase_listview();
}

void TrayAndManager::bulk_import_phrases() {
    if (!mgr_edit_bulk_) {
        return;
    }
    const std::string text = get_window_utf8(mgr_edit_bulk_);
    BulkAddResult res;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        res = user_dict_.bulk_add_text(text, dict_);
        engine_.refresh_candidates();
    }
    populate_phrase_listview();

    std::wstring summary = L"导入完成：新增 " + std::to_wstring(res.added_count) +
                           L" 条，跳过 " + std::to_wstring(res.skipped_count) + L" 条。";
    if (!res.errors.empty()) {
        summary += L"\n首个提示：" + utf8_to_wide(res.errors[0]);
    }
    MessageBoxW(manager_hwnd_, summary.c_str(), L"批量导入结果", MB_OK | MB_ICONINFORMATION);
}

void TrayAndManager::open_user_dict_file() {
    std::filesystem::path p;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        p = user_dict_.loaded_path();
        if (!std::filesystem::exists(p)) {
            user_dict_.save(p, nullptr);
        }
    }
    ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void TrayAndManager::switch_tab(int tab) {
    if (tab == active_tab_) {
        return;
    }
    active_tab_ = tab;
    for (HWND h : tab0_ctrls_) {
        if (h) ShowWindow(h, active_tab_ == 0 ? SW_SHOW : SW_HIDE);
    }
    for (HWND h : tab1_ctrls_) {
        if (h) ShowWindow(h, active_tab_ == 1 ? SW_SHOW : SW_HIDE);
    }
    if (active_tab_ == 0) {
        populate_phrase_listview();
    } else {
        cand_win_.hide();
        sync_settings_controls();
        update_sync_path_display();
    }
    if (manager_hwnd_) {
        if (mgr_tab_dict_) InvalidateRect(mgr_tab_dict_, nullptr, FALSE);
        if (mgr_tab_settings_) InvalidateRect(mgr_tab_settings_, nullptr, FALSE);
        InvalidateRect(manager_hwnd_, nullptr, TRUE);
    }
}

void TrayAndManager::sync_settings_controls() {
    if (!manager_hwnd_) {
        return;
    }
    if (mgr_cmb_pagesize_) {
        const int idx = std::clamp(static_cast<int>(engine_cfg_.page_size) - 5, 0, 4);
        SendMessageW(mgr_cmb_pagesize_, CB_SETCURSEL, static_cast<WPARAM>(idx), 0);
    }
    auto set_chk = [](HWND h, bool v) {
        if (h) SendMessageW(h, BM_SETCHECK, v ? BST_CHECKED : BST_UNCHECKED, 0);
    };
    set_chk(mgr_chk_auto4_, engine_cfg_.auto_commit_unique_at_4);
    set_chk(mgr_chk_auto5_, engine_cfg_.auto_commit_on_5th_key);
    set_chk(mgr_chk_prefix_, engine_cfg_.enable_prefix_completion);
    set_chk(mgr_chk_ch_punct_, engine_cfg_.chinese_punctuation);
    set_chk(mgr_chk_num_punct_, engine_cfg_.smart_number_punctuation);
    set_chk(mgr_chk_z_pinyin_, engine_cfg_.enable_z_pinyin);
    set_chk(mgr_chk_emoji_, engine_cfg_.enable_emoji);
    set_chk(mgr_chk_emoji_assoc_, engine_cfg_.enable_emoji_association);
    set_chk(mgr_chk_dynamic_freq_, engine_cfg_.enable_dynamic_freq);
    set_chk(mgr_chk_fullscreen_hide_, hide_statusbar_fullscreen_);
}

void TrayAndManager::apply_engine_settings_from_ui() {
    if (!manager_hwnd_) {
        return;
    }
    if (mgr_cmb_pagesize_) {
        const LRESULT sel = SendMessageW(mgr_cmb_pagesize_, CB_GETCURSEL, 0, 0);
        if (sel >= 0 && sel <= 4) {
            engine_cfg_.page_size = static_cast<size_t>(5 + sel);
        }
    }
    auto get_chk = [](HWND h, bool def_val) -> bool {
        return h ? (SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED) : def_val;
    };
    engine_cfg_.auto_commit_unique_at_4 = get_chk(mgr_chk_auto4_, engine_cfg_.auto_commit_unique_at_4);
    engine_cfg_.auto_commit_on_5th_key = get_chk(mgr_chk_auto5_, engine_cfg_.auto_commit_on_5th_key);
    engine_cfg_.enable_prefix_completion = get_chk(mgr_chk_prefix_, engine_cfg_.enable_prefix_completion);
    engine_cfg_.chinese_punctuation = get_chk(mgr_chk_ch_punct_, engine_cfg_.chinese_punctuation);
    engine_cfg_.smart_number_punctuation = get_chk(mgr_chk_num_punct_, engine_cfg_.smart_number_punctuation);
    engine_cfg_.enable_z_pinyin = get_chk(mgr_chk_z_pinyin_, engine_cfg_.enable_z_pinyin);
    engine_cfg_.enable_emoji = get_chk(mgr_chk_emoji_, engine_cfg_.enable_emoji);
    engine_cfg_.enable_emoji_association = get_chk(mgr_chk_emoji_assoc_, engine_cfg_.enable_emoji_association);
    engine_cfg_.enable_dynamic_freq = get_chk(mgr_chk_dynamic_freq_, engine_cfg_.enable_dynamic_freq);
    hide_statusbar_fullscreen_ = get_chk(mgr_chk_fullscreen_hide_, hide_statusbar_fullscreen_);

    bool cm = true;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        engine_.set_config(engine_cfg_);
        cm = engine_.is_chinese_mode();
    }
    save_ui_prefs();
    const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
    sync_mode_controls(cm, caps_lock);
    update_status_bar_visibility();
}

void TrayAndManager::update_sync_path_display() {
    if (!mgr_edit_sync_path_) {
        return;
    }
    std::filesystem::path p;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        p = user_dict_.loaded_path();
    }
    SetWindowTextW(mgr_edit_sync_path_, p.wstring().c_str());
}

void TrayAndManager::switch_user_dict_path(const std::filesystem::path& new_path, bool is_reset_default) {
    if (new_path.empty()) {
        return;
    }
    std::filesystem::path cur_path;
    std::vector<UserPhrase> cur_phrases;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        cur_path = user_dict_.loaded_path();
        cur_phrases = user_dict_.all_phrases();
    }

    std::error_code ec;
    const bool same_path =
        (cur_path == new_path) ||
        (std::filesystem::exists(cur_path, ec) && std::filesystem::exists(new_path, ec) &&
         std::filesystem::equivalent(cur_path, new_path, ec));

    if (!same_path) {
        if (std::filesystem::exists(new_path, ec)) {
            const int choice = MessageBoxW(
                manager_hwnd_,
                L"目标路径已存在个人词库文件：\n"
                L"• 选择「是」：加载目标文件，并将当前词条合并写入其中。\n"
                L"• 选择「否」：直接加载目标文件（保留目标文件原内容）。\n"
                L"• 选择「取消」：放弃切换路径。",
                L"切换个人词库路径",
                MB_YESNOCANCEL | MB_ICONQUESTION);
            if (choice == IDCANCEL) {
                return;
            }
            std::string err;
            bool ok = true;
            {
                std::lock_guard<std::mutex> lk(engine_mutex_);
                if (!user_dict_.load(new_path, dict_, &err)) {
                    user_dict_.load(cur_path, dict_, nullptr);
                    ok = false;
                } else {
                    if (choice == IDYES && !cur_phrases.empty()) {
                        std::string merge_text;
                        merge_text.reserve(cur_phrases.size() * 24);
                        for (const auto& p : cur_phrases) {
                            if (p.custom_code) {
                                merge_text += p.code + "=" + p.phrase + "\n";
                            } else {
                                merge_text += p.phrase + "\n";
                            }
                        }
                        user_dict_.bulk_add_text(merge_text, dict_);
                    }
                    engine_.refresh_candidates();
                }
            }
            if (!ok) {
                MessageBoxW(manager_hwnd_, utf8_to_wide(err).c_str(), L"切换路径失败", MB_OK | MB_ICONERROR);
                return;
            }
        } else {
            std::string err;
            bool ok = true;
            {
                std::lock_guard<std::mutex> lk(engine_mutex_);
                if (!user_dict_.save(new_path, &err) || !user_dict_.load(new_path, dict_, &err)) {
                    user_dict_.load(cur_path, dict_, nullptr);
                    ok = false;
                } else {
                    engine_.refresh_candidates();
                }
            }
            if (!ok) {
                MessageBoxW(manager_hwnd_, utf8_to_wide(err).c_str(), L"切换路径失败", MB_OK | MB_ICONERROR);
                return;
            }
        }
    }

    const auto ini = resolve_ui_state_path();
    ensure_ini_utf16le(ini);
    const bool write_empty = is_reset_default || (new_path == resolve_default_user_phrases_path());
    WritePrivateProfileStringW(
        L"Sync",
        L"UserDictPath",
        write_empty ? L"" : new_path.wstring().c_str(),
        ini.c_str());

    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        aux_dict_.load_user_emoji(resolve_user_emoji_path(new_path), nullptr);
        freq_store_.load(resolve_user_freq_path(new_path), nullptr);
        engine_.refresh_candidates();
    }

    update_sync_path_display();
    populate_phrase_listview();
}

LRESULT CALLBACK TrayAndManager::manager_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TrayAndManager* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<TrayAndManager*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<TrayAndManager*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handle_manager_msg(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT TrayAndManager::handle_manager_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SETTINGCHANGE:
        refresh_theme_resources();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, brush_canvas_);
        const int card_r = dpi_scale(10, mgr_dpi_);
        const int inp_r = dpi_scale(6, mgr_dpi_);
        draw_rounded_box(hdc, mgr_tab_bar_rect_, dpi_scale(8, mgr_dpi_), pal_.card_bg, pal_.card_border);
        const auto& cards = (active_tab_ == 0) ? mgr_cards_ : settings_cards_;
        const auto& frames = (active_tab_ == 0) ? mgr_input_frames_ : settings_input_frames_;
        for (const RECT& cr : cards) {
            draw_rounded_box(hdc, cr, card_r, pal_.card_bg, pal_.card_border);
        }
        for (const RECT& ir : frames) {
            draw_rounded_box(hdc, ir, inp_r, pal_.input_bg, pal_.input_border);
        }
        if (brand_icon_) {
            DrawIconEx(hdc, dpi_scale(20, mgr_dpi_), dpi_scale(18, mgr_dpi_),
                       brand_icon_, dpi_scale(28, mgr_dpi_), dpi_scale(28, mgr_dpi_),
                       0, nullptr, DI_NORMAL);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (dis && dis->CtlType == ODT_BUTTON) {
            if (dis->CtlID == ID_MGR_TAB_DICT || dis->CtlID == ID_MGR_TAB_SETTINGS) {
                const bool active =
                    (dis->CtlID == ID_MGR_TAB_DICT && active_tab_ == 0) ||
                    (dis->CtlID == ID_MGR_TAB_SETTINGS && active_tab_ == 1);
                HDC hdc = dis->hDC;
                const RECT brc = dis->rcItem;
                FillRect(hdc, &brc, brush_card_);
                const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
                const COLORREF fill = active ? pal_.accent : (pressed ? pal_.btn_hover : pal_.card_bg);
                const COLORREF border = active ? pal_.accent : pal_.card_bg;
                const COLORREF fg = active ? RGB(0xFF, 0xFF, 0xFF) : pal_.text_muted;
                draw_rounded_box(hdc, brc, dpi_scale(6, mgr_dpi_), fill, border);
                wchar_t text[64]{};
                const int len = GetWindowTextW(dis->hwndItem, text, 64);
                if (len > 0) {
                    SetBkMode(hdc, TRANSPARENT);
                    SetTextColor(hdc, fg);
                    RECT trc = brc;
                    DrawTextW(hdc, text, len, &trc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
                return TRUE;
            }
            FluentBtnKind kind = FluentBtnKind::Secondary;
            if (dis->CtlID == ID_MGR_ADD || dis->CtlID == ID_MGR_BULK_ADD || dis->CtlID == ID_MGR_BTN_SYNC_DIR) {
                kind = FluentBtnKind::Primary;
            } else if (dis->CtlID == ID_MGR_DELETE) {
                kind = FluentBtnKind::Danger;
            }
            draw_fluent_button(dis, pal_, kind, dpi_scale(6, mgr_dpi_));
            return TRUE;
        }
        break;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        HWND ctrl = reinterpret_cast<HWND>(lp);
        const int cid = ctrl ? GetDlgCtrlID(ctrl) : 0;
        if (cid == ID_MGR_SYNC_PATH) {
            SetBkMode(hdc, OPAQUE);
            SetBkColor(hdc, pal_.input_bg);
            SetTextColor(hdc, pal_.text);
            return reinterpret_cast<LRESULT>(brush_input_);
        }
        const bool on_canvas = (cid == ID_MGR_LBL_TITLE || cid == ID_MGR_LBL_SUBTITLE ||
                                cid == ID_MGR_CHK_STATUSBAR || cid == ID_MGR_CHK_TRAY);
        SetBkMode(hdc, OPAQUE);
        SetBkColor(hdc, on_canvas ? pal_.canvas_bg : pal_.card_bg);
        if (cid == ID_MGR_LBL_PREVIEW || cid == ID_MGR_LBL_MODE) {
            SetTextColor(hdc, pal_.accent_text);
        } else if (cid == ID_MGR_LBL_SUBTITLE || cid == ID_MGR_LBL_COUNT || cid == ID_MGR_LBL_HINT ||
                   cid == ID_MGR_SETTINGS_SUBTITLE || cid == ID_MGR_SYNC_NOTE) {
            SetTextColor(hdc, pal_.text_muted);
        } else {
            SetTextColor(hdc, pal_.text);
        }
        return reinterpret_cast<LRESULT>(on_canvas ? brush_canvas_ : brush_card_);
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkMode(hdc, OPAQUE);
        SetBkColor(hdc, pal_.input_bg);
        SetTextColor(hdc, pal_.text);
        return reinterpret_cast<LRESULT>(brush_input_);
    }
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkMode(hdc, OPAQUE);
        SetBkColor(hdc, pal_.canvas_bg);
        SetTextColor(hdc, pal_.text);
        return reinterpret_cast<LRESULT>(brush_canvas_);
    }
    case WM_CLOSE:
        cand_win_.hide();
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        const int code = HIWORD(wp);
        if ((id == ID_MGR_PHRASE || id == ID_MGR_CUSTOM) && code == EN_CHANGE) {
            update_code_preview(mgr_edit_phrase_, mgr_edit_custom_, mgr_lbl_preview_);
            return 0;
        }
        if (id == ID_MGR_SEARCH && code == EN_CHANGE) {
            populate_phrase_listview();
            return 0;
        }
        if (id == ID_MGR_ADD) {
            add_phrase_from_controls(mgr_edit_phrase_, mgr_edit_custom_, hwnd);
            return 0;
        }
        if (id == ID_MGR_DELETE) {
            delete_selected_phrase();
            return 0;
        }
        if (id == ID_MGR_BULK_ADD) {
            bulk_import_phrases();
            return 0;
        }
        if (id == ID_MGR_OPEN_FILE) {
            open_user_dict_file();
            return 0;
        }
        if (id == ID_MGR_TOGGLE_MODE) {
            toggle_mode_from_ui();
            SetFocus(mgr_edit_playground_);
            return 0;
        }
        if (id == ID_MGR_CHK_STATUSBAR) {
            const bool checked = SendMessageW(mgr_chk_statusbar_, BM_GETCHECK, 0, 0) == BST_CHECKED;
            set_status_bar_enabled(checked);
            return 0;
        }
        if (id == ID_MGR_CHK_TRAY) {
            const bool checked = SendMessageW(mgr_chk_tray_, BM_GETCHECK, 0, 0) == BST_CHECKED;
            set_tray_visible(checked);
            return 0;
        }
        if (id == ID_MGR_TAB_DICT) {
            switch_tab(0);
            return 0;
        }
        if (id == ID_MGR_TAB_SETTINGS) {
            switch_tab(1);
            return 0;
        }
        if (id == ID_MGR_CMB_PAGESIZE && code == CBN_SELCHANGE) {
            apply_engine_settings_from_ui();
            return 0;
        }
        if (id == ID_MGR_CHK_AUTO4 || id == ID_MGR_CHK_AUTO5 || id == ID_MGR_CHK_PREFIX ||
            id == ID_MGR_CHK_CH_PUNCT || id == ID_MGR_CHK_NUM_PUNCT ||
            id == ID_MGR_CHK_Z_PINYIN || id == ID_MGR_CHK_EMOJI ||
            id == ID_MGR_CHK_EMOJI_ASSOC || id == ID_MGR_CHK_DYNAMIC_FREQ ||
            id == ID_MGR_CHK_FULLSCREEN_HIDE) {
            apply_engine_settings_from_ui();
            return 0;
        }
        if (id == ID_MGR_BTN_SYNC_DIR) {
            std::filesystem::path dir;
            if (pick_path_dialog(hwnd, true, dir)) {
                switch_user_dict_path(dir / L"user_phrases.txt", false);
            }
            return 0;
        }
        if (id == ID_MGR_BTN_SYNC_FILE) {
            std::filesystem::path file;
            if (pick_path_dialog(hwnd, false, file)) {
                switch_user_dict_path(file, false);
            }
            return 0;
        }
        if (id == ID_MGR_BTN_SYNC_RESET) {
            switch_user_dict_path(resolve_default_user_phrases_path(), true);
            return 0;
        }
        if (id == ID_MGR_BTN_SYNC_OPEN_DIR) {
            std::filesystem::path parent;
            {
                std::lock_guard<std::mutex> lk(engine_mutex_);
                parent = user_dict_.loaded_path().parent_path();
            }
            if (!parent.empty()) {
                std::error_code ec;
                std::filesystem::create_directories(parent, ec);
                ShellExecuteW(nullptr, L"open", parent.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            return 0;
        }
        break;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK TrayAndManager::quickadd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TrayAndManager* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<TrayAndManager*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<TrayAndManager*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handle_quickadd_msg(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT TrayAndManager::handle_quickadd_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SETTINGCHANGE:
        refresh_theme_resources();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, brush_canvas_);
        const int card_r = dpi_scale(10, qa_dpi_);
        const int inp_r = dpi_scale(6, qa_dpi_);
        for (const RECT& cr : qa_cards_) {
            draw_rounded_box(hdc, cr, card_r, pal_.card_bg, pal_.card_border);
        }
        for (const RECT& ir : qa_input_frames_) {
            draw_rounded_box(hdc, ir, inp_r, pal_.input_bg, pal_.input_border);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (dis && dis->CtlType == ODT_BUTTON) {
            const FluentBtnKind kind =
                (dis->CtlID == ID_QA_OK) ? FluentBtnKind::Primary : FluentBtnKind::Secondary;
            draw_fluent_button(dis, pal_, kind, dpi_scale(6, qa_dpi_));
            return TRUE;
        }
        break;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        HWND ctrl = reinterpret_cast<HWND>(lp);
        const int cid = ctrl ? GetDlgCtrlID(ctrl) : 0;
        SetBkMode(hdc, OPAQUE);
        SetBkColor(hdc, pal_.card_bg);
        if (cid == ID_QA_LBL_PREVIEW) {
            SetTextColor(hdc, pal_.accent_text);
        } else if (cid == ID_QA_LBL_SUB) {
            SetTextColor(hdc, pal_.text_muted);
        } else {
            SetTextColor(hdc, pal_.text);
        }
        return reinterpret_cast<LRESULT>(brush_card_);
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkMode(hdc, OPAQUE);
        SetBkColor(hdc, pal_.input_bg);
        SetTextColor(hdc, pal_.text);
        return reinterpret_cast<LRESULT>(brush_input_);
    }
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        const int code = HIWORD(wp);
        if ((id == ID_QA_PHRASE || id == ID_QA_CUSTOM) && code == EN_CHANGE) {
            update_code_preview(qa_edit_phrase_, qa_edit_custom_, qa_lbl_preview_);
            return 0;
        }
        if (id == ID_QA_OK) {
            add_phrase_from_controls(qa_edit_phrase_, qa_edit_custom_, hwnd);
            return 0;
        }
        if (id == ID_QA_CANCEL) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        break;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK TrayAndManager::playground_edit_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<TrayAndManager*>(dwRefData);
    if (self) {
        return self->handle_playground_key(hwnd, msg, wp, lp);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT TrayAndManager::handle_playground_key(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_SETFOCUS) {
        bool cm = true;
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            cm = engine_.is_chinese_mode();
        }
        const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
        PostMessageW(host_hwnd_, WM_APP_TIP_ACTIVE, cm ? 1 : 0, caps_lock ? 1 : 0);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    if (msg == WM_KILLFOCUS) {
        pg_swallow_next_char_ = false;
        std::lock_guard<std::mutex> lk(engine_mutex_);
        engine_.on_focus_lost();
        cand_win_.hide();
        PostMessageW(host_hwnd_, WM_APP_TIP_INACTIVE, 0, 0);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    if (msg == WM_KEYDOWN) {
        pg_swallow_next_char_ = false;
        const UINT vk = static_cast<UINT>(wp);
        if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT) {
            const bool ctrl_down = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool alt_down = (GetKeyState(VK_MENU) & 0x8000) != 0;
            const bool win_down = ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0;
            const bool is_repeat = (lp & (1L << 30)) != 0;
            if (ctrl_down || alt_down || win_down) {
                pg_shift_alone_ = false;
            } else if (!is_repeat) {
                pg_shift_alone_ = true;
            }
            return DefSubclassProc(hwnd, msg, wp, lp);
        }
        pg_shift_alone_ = false;

        if (vk == VK_CAPITAL) {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            engine_.reset_composition();
            cand_win_.hide();
            return DefSubclassProc(hwnd, msg, wp, lp);
        }

        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
        const bool is_ctrl_period = ctrl && !alt && !shift && (vk == VK_OEM_PERIOD);
        if ((ctrl && !is_ctrl_period) || alt) {
            return DefSubclassProc(hwnd, msg, wp, lp);
        }

        BYTE ks[256]{};
        GetKeyboardState(ks);
        ks[VK_CONTROL] = 0;
        ks[VK_LCONTROL] = 0;
        ks[VK_RCONTROL] = 0;
        ks[VK_MENU] = 0;
        ks[VK_LMENU] = 0;
        ks[VK_RMENU] = 0;
        wchar_t u16[4]{};
        char ascii = 0;
        if (ToUnicode(vk, (lp >> 16) & 0xFF, ks, u16, 4, 0) == 1 && u16[0] < 128) {
            ascii = static_cast<char>(u16[0]);
        } else if (is_ctrl_period) {
            ascii = '.';
        }

        bool after_digit = false;
        {
            DWORD sel_start = 0;
            DWORD sel_end = 0;
            SendMessageW(hwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&sel_start), reinterpret_cast<LPARAM>(&sel_end));
            if (sel_start > 0 && sel_start == sel_end) {
                const int len = GetWindowTextLengthW(hwnd);
                if (len > 0 && sel_start <= static_cast<DWORD>(len)) {
                    std::wstring text(static_cast<size_t>(len) + 1, L'\0');
                    GetWindowTextW(hwnd, text.data(), len + 1);
                    const wchar_t prev = text[sel_start - 1];
                    after_digit = (prev >= L'0' && prev <= L'9');
                }
            }
        }

        KeyAction act;
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            if (!engine_.should_eat_key(vk, ascii, shift, ctrl, alt, caps_lock, after_digit)) {
                return DefSubclassProc(hwnd, msg, wp, lp);
            }
            act = engine_.handle_key(vk, ascii, shift, ctrl, alt, caps_lock, after_digit);
            if (act.committed_emoji && !act.commit_text.empty()) {
                aux_dict_.record_emoji_use(act.commit_text);
                if (!emoji_mru_path_.empty()) {
                    aux_dict_.save_emoji_mru(emoji_mru_path_);
                }
            }
            if (freq_store_.is_dirty() && !freq_store_.loaded_path().empty()) {
                freq_store_.save(freq_store_.loaded_path());
            }
        }

        if (is_ctrl_period) {
            engine_cfg_.chinese_punctuation = act.chinese_punctuation;
            save_ui_prefs();
            sync_mode_controls(act.chinese_mode, caps_lock);
        }

        if (!act.commit_text.empty()) {
            const std::wstring wcommit = utf8_to_wide(act.commit_text);
            SendMessageW(hwnd, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(wcommit.c_str()));
        }

        POINT pt{0, 0};
        if (GetCaretPos(&pt)) {
            ClientToScreen(hwnd, &pt);
        } else {
            RECT r{};
            GetWindowRect(hwnd, &r);
            pt = {r.left + 16, r.top + 24};
        }
        last_caret_x_ = pt.x;
        last_caret_y_ = pt.y;
        last_caret_h_ = 22;
        cand_win_.update_and_show(act, pt.x, pt.y, 22, true);
        pg_swallow_next_char_ = act.consumed && !ctrl &&
                                (ascii != 0 || vk == VK_SPACE || vk == VK_BACK ||
                                 vk == VK_RETURN || vk == VK_ESCAPE);
        return 0;
    }

    if (msg == WM_KEYUP && (wp == VK_SHIFT || wp == VK_LSHIFT || wp == VK_RSHIFT)) {
        if (pg_shift_alone_) {
            pg_shift_alone_ = false;
            KeyAction act;
            {
                std::lock_guard<std::mutex> lk(engine_mutex_);
                act = engine_.toggle_mode();
            }
            if (!act.commit_text.empty()) {
                const std::wstring wcommit = utf8_to_wide(act.commit_text);
                SendMessageW(hwnd, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(wcommit.c_str()));
            }
            const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
            sync_mode_controls(act.chinese_mode, caps_lock);
            POINT pt{0, 0};
            if (GetCaretPos(&pt)) {
                ClientToScreen(hwnd, &pt);
            }
            cand_win_.show_status_toast(act.status_toast, pt.x, pt.y, 22);
        }
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    if (msg == WM_KEYUP && wp == VK_CAPITAL) {
        bool cm = true;
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            cm = engine_.is_chinese_mode();
        }
        const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
        sync_mode_controls(cm, caps_lock);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    if (msg == WM_CHAR) {
        if (pg_swallow_next_char_) {
            pg_swallow_next_char_ = false;
            return 0;
        }
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK TrayAndManager::ll_kb_proc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode == HC_ACTION && lp != 0 && g_tray_for_hook != nullptr) {
        auto* self = g_tray_for_hook;
        const auto* pkb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        if ((pkb->flags & LLKHF_INJECTED) == 0) {
            const bool is_down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
            const bool is_up = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
            const bool is_shift =
                (pkb->vkCode == VK_LSHIFT || pkb->vkCode == VK_RSHIFT || pkb->vkCode == VK_SHIFT);
            if (is_down) {
                if (is_shift) {
                    const bool other_mod =
                        ((GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU) |
                          GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) &
                         0x8000) != 0;
                    if (other_mod) {
                        self->ll_shift_alone_ = false;
                    } else if (!self->ll_shift_down_) {
                        self->ll_shift_down_ = true;
                        self->ll_shift_alone_ = true;
                        self->ll_shift_down_tick_ = GetTickCount64();
                    }
                } else {
                    self->ll_shift_alone_ = false;
                }
            } else if (is_up) {
                if (is_shift) {
                    const bool was_alone = self->ll_shift_alone_;
                    const ULONGLONG elapsed = GetTickCount64() - self->ll_shift_down_tick_;
                    self->ll_shift_down_ = false;
                    self->ll_shift_alone_ = false;
                    const bool mouse_down =
                        ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000) != 0;
                    if (was_alone && !mouse_down && elapsed <= 600 && self->host_hwnd_) {
                        PostMessageW(self->host_hwnd_, WM_APP_SHIFT_TOGGLE, 0, 0);
                    }
                } else if (pkb->vkCode == VK_CAPITAL) {
                    if (self->host_hwnd_) {
                        PostMessageW(self->host_hwnd_, WM_APP_SYNC_CAPS, 0, 0);
                    }
                }
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wp, lp);
}

void TrayAndManager::handle_shift_toggle_global() {
    if (!tip_active_) {
        return;
    }
    HWND fg = GetForegroundWindow();
    if ((manager_hwnd_ && fg == manager_hwnd_) || (quickadd_hwnd_ && fg == quickadd_hwnd_)) {
        return;
    }
    const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
    if (caps_lock) {
        return;
    }

    bool has_comp = false;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        has_comp = engine_.has_composition();
    }
    if (has_comp && host_hwnd_) {
        pending_shift_commit_ = true;
        SetTimer(host_hwnd_, kShiftFallbackTimerId, 120, nullptr);
        const WORD scan = static_cast<WORD>(MapVirtualKeyW(VK_F24, MAPVK_VK_TO_VSC));
        INPUT inputs[2]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = VK_F24;
        inputs[0].ki.wScan = scan;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = VK_F24;
        inputs[1].ki.wScan = scan;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, inputs, sizeof(INPUT));
        return;
    }

    KeyAction act;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        act = engine_.toggle_mode();
    }
    sync_mode_controls(act.chinese_mode, caps_lock);
    cand_win_.show_status_toast(act.status_toast, last_caret_x_, last_caret_y_, last_caret_h_);
}

void TrayAndManager::handle_caps_sync_global() {
    if (!tip_active_) {
        return;
    }
    const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
    bool hid = false;
    bool cm = true;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        if (caps_lock && engine_.has_composition()) {
            engine_.reset_composition(false);
            hid = true;
        }
        cm = engine_.is_chinese_mode();
    }
    if (hid) {
        cand_win_.hide();
    }
    sync_mode_controls(cm, caps_lock);
}

} // namespace wubi::win
