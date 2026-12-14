#include "tray_and_manager.hpp"

#include "../common/paths.hpp"
#include "wubi/encoder.hpp"

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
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

enum ControlIds {
    ID_TRAY_MANAGER = 3001,
    ID_TRAY_QUICKADD = 3002,
    ID_TRAY_OPEN_FILE = 3003,
    ID_TRAY_RELOAD = 3004,
    ID_TRAY_EXIT = 3005,
    ID_TRAY_TOGGLE_STATUSBAR = 3006,
    ID_TRAY_TOGGLE_TRAYICON = 3007,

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

    ID_QA_PHRASE = 5001,
    ID_QA_CUSTOM = 5002,
    ID_QA_OK = 5003,
    ID_QA_CANCEL = 5004,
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

} // namespace

TrayAndManager::TrayAndManager(HINSTANCE hInst,
                               const BinaryDict& dict,
                               UserDict& user_dict,
                               WubiEngine& engine,
                               std::mutex& engine_mutex,
                               CandidateWindow& cand_win,
                               StatusBarWindow& status_bar)
    : hinst_(hInst),
      dict_(dict),
      user_dict_(user_dict),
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

    ui_font_ = CreateFontW(
        -15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    mono_font_ = CreateFontW(
        -15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        FIXED_PITCH | FF_MODERN, L"Consolas");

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
    wcm.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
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
    wcq.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wcq.lpszClassName = kQuickAddClass;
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
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            initial_cm = engine_.is_chinese_mode();
        }
        const bool initial_caps = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
        shared_mode_.init(initial_cm, initial_caps);
    }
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
    if (!show_status_bar_ && !show_tray_icon_) {
        show_tray_icon_ = true;
    }
}

void TrayAndManager::save_ui_prefs() const {
    const auto ini = resolve_ui_state_path();
    WritePrivateProfileStringW(L"UI", L"ShowStatusBar", show_status_bar_ ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"UI", L"ShowTrayIcon", show_tray_icon_ ? L"1" : L"0", ini.c_str());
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
        wcscpy_s(nid.szTip, L"乌冬五笔86 (Ctrl+Alt+A 快速加词)");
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

void TrayAndManager::set_status_bar_enabled(bool enabled) {
    show_status_bar_ = enabled;
    if (!show_status_bar_) {
        status_bar_.hide();
        if (!show_tray_icon_) {
            set_tray_visible(true);
        }
    } else if (tip_active_) {
        bool cm = true;
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            cm = engine_.is_chinese_mode();
        }
        status_bar_.set_chinese_mode(cm);
        status_bar_.show();
    }
    if (mgr_chk_statusbar_) {
        SendMessageW(mgr_chk_statusbar_, BM_SETCHECK, show_status_bar_ ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    save_ui_prefs();
}

void TrayAndManager::sync_mode_controls(bool chinese_mode, bool caps_lock) {
    shared_mode_.update(chinese_mode, caps_lock);
    status_bar_.set_chinese_mode(chinese_mode);
    status_bar_.set_caps_lock(caps_lock);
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
    if (ui_font_) {
        DeleteObject(ui_font_);
        ui_font_ = nullptr;
    }
    if (mono_font_) {
        DeleteObject(mono_font_);
        mono_font_ = nullptr;
    }
}

void TrayAndManager::show_manager() {
    if (!manager_hwnd_) {
        create_manager_window();
    }
    ShowWindow(manager_hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(manager_hwnd_);
    populate_phrase_listview();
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
                if (user_dict_.reload_if_changed(user_dict_.loaded_path(), dict_)) {
                    engine_.refresh_candidates();
                    reloaded = true;
                }
            }
            if (reloaded) {
                refresh_phrase_list();
            }
            return 0;
        }
        if (wp == kStatusHideTimerId) {
            KillTimer(host_hwnd_, kStatusHideTimerId);
            tip_active_ = false;
            status_bar_.hide();
            return 0;
        }
        break;
    case WM_APP_TIP_ACTIVE:
        KillTimer(host_hwnd_, kStatusHideTimerId);
        tip_active_ = true;
        sync_mode_controls(wp != 0, lp != 0);
        if (show_status_bar_) {
            status_bar_.show();
        }
        return 0;
    case WM_APP_TIP_INACTIVE:
        SetTimer(host_hwnd_, kStatusHideTimerId, 250, nullptr);
        return 0;
    case WM_APP_SYNC_MODE:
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
        case ID_TRAY_RELOAD: {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            user_dict_.load(user_dict_.loaded_path(), dict_, nullptr);
            engine_.refresh_candidates();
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
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_TRAY_MANAGER, L"打开工作台与试打区");
    AppendMenuW(menu, MF_STRING, ID_TRAY_QUICKADD, L"极速添加词组 (Ctrl+Alt+A)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (show_status_bar_ ? MF_CHECKED : 0), ID_TRAY_TOGGLE_STATUSBAR, L"显示悬浮输入法栏 (切入即现)");
    AppendMenuW(menu, MF_STRING | (show_tray_icon_ ? MF_CHECKED : 0), ID_TRAY_TOGGLE_TRAYICON, L"显示系统托盘图标");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN_FILE, L"打开自定义词库文件 (user_phrases.txt)");
    AppendMenuW(menu, MF_STRING, ID_TRAY_RELOAD, L"立即重载词库");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"退出乌冬五笔86");

    SetForegroundWindow(host_hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, host_hwnd_, nullptr);
    DestroyMenu(menu);
}

void TrayAndManager::create_manager_window() {
    manager_hwnd_ = CreateWindowExW(
        0,
        kManagerClass,
        L"乌冬五笔86 工作台 — 自定义词组 & 即时试打",
        WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        920,
        660,
        nullptr,
        nullptr,
        hinst_,
        this);

    auto make_lbl = [&](const wchar_t* text, int x, int y, int w, int h) -> HWND {
        HWND hWnd = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE, x, y, w, h, manager_hwnd_, nullptr, hinst_, nullptr);
        set_ctrl_font(hWnd, ui_font_);
        return hWnd;
    };
    auto make_edit = [&](int id, const wchar_t* cue, int x, int y, int w, int h, DWORD extra = 0) -> HWND {
        HWND hWnd = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extra,
            x, y, w, h, manager_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst_, nullptr);
        set_ctrl_font(hWnd, ui_font_);
        if (cue && *cue) {
            SendMessageW(hWnd, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
        }
        return hWnd;
    };
    auto make_btn = [&](int id, const wchar_t* text, int x, int y, int w, int h, DWORD style = 0) -> HWND {
        HWND hWnd = CreateWindowExW(
            0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | style,
            x, y, w, h, manager_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst_, nullptr);
        set_ctrl_font(hWnd, ui_font_);
        return hWnd;
    };

    // Left panel: Custom phrase management
    make_lbl(L"1. 添加自定义词组（输入中文即可自动按 86 规则算码）：", 18, 16, 440, 22);
    mgr_edit_phrase_ = make_edit(ID_MGR_PHRASE, L"例如：愿力 或 淘天集团", 18, 42, 230, 28);
    mgr_edit_custom_ = make_edit(ID_MGR_CUSTOM, L"可选自定义编码", 258, 42, 130, 28);
    make_btn(ID_MGR_ADD, L"添加词组", 398, 41, 90, 30, BS_DEFPUSHBUTTON);

    mgr_lbl_preview_ = make_lbl(L"自动 86 编码预览：等待输入词组...", 18, 76, 470, 22);

    make_lbl(L"搜索已添加词组：", 18, 108, 140, 22);
    mgr_edit_search_ = make_edit(ID_MGR_SEARCH, L"按词组或编码过滤...", 150, 105, 220, 26);
    make_btn(ID_MGR_DELETE, L"删除选中", 380, 104, 108, 28);

    mgr_list_ = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        WC_LISTVIEWW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        18,
        140,
        470,
        290,
        manager_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_MGR_LIST)),
        hinst_,
        nullptr);
    set_ctrl_font(mgr_list_, ui_font_);
    ListView_SetExtendedListViewStyle(mgr_list_, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);

    auto add_col = [&](int idx, const wchar_t* name, int width) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<wchar_t*>(name);
        col.cx = width;
        col.iSubItem = idx;
        ListView_InsertColumn(mgr_list_, idx, &col);
    };
    add_col(0, L"词组", 200);
    add_col(1, L"五笔编码", 130);
    add_col(2, L"编码来源", 110);

    make_lbl(L"2. 批量导入（每行一个词组，或“词组\\t编码” / “编码=词组”）：", 18, 442, 470, 22);
    mgr_edit_bulk_ = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        L"EDIT",
        L"愿力\r\n淘天集团",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        18,
        468,
        352,
        130,
        manager_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_MGR_BULK_EDIT)),
        hinst_,
        nullptr);
    set_ctrl_font(mgr_edit_bulk_, ui_font_);
    make_btn(ID_MGR_BULK_ADD, L"批量自动\n编码导入", 380, 468, 108, 60, BS_MULTILINE);
    make_btn(ID_MGR_OPEN_FILE, L"打开词库\nTXT 文件", 380, 538, 108, 60, BS_MULTILINE);

    // Right panel: Instant live typing playground
    make_lbl(L"3. 免注册即时五笔86试打区（所见即所得 + Direct2D 候选窗）：", 510, 16, 385, 22);
    mgr_lbl_mode_ = make_lbl(L"当前模式：中文五笔86（按 Shift 切换中/英，Ctrl+Alt+A 极速加词）", 510, 44, 385, 22);
    make_btn(ID_MGR_TOGGLE_MODE, L"切换中/英", 510, 72, 92, 28);
    mgr_chk_statusbar_ = CreateWindowExW(
        0, L"BUTTON", L"悬浮输入法栏", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        614, 74, 128, 24, manager_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_MGR_CHK_STATUSBAR)), hinst_, nullptr);
    set_ctrl_font(mgr_chk_statusbar_, ui_font_);
    SendMessageW(mgr_chk_statusbar_, BM_SETCHECK, show_status_bar_ ? BST_CHECKED : BST_UNCHECKED, 0);

    mgr_chk_tray_ = CreateWindowExW(
        0, L"BUTTON", L"托盘图标", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        752, 74, 100, 24, manager_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_MGR_CHK_TRAY)), hinst_, nullptr);
    set_ctrl_font(mgr_chk_tray_, ui_font_);
    SendMessageW(mgr_chk_tray_, BM_SETCHECK, show_tray_icon_ ? BST_CHECKED : BST_UNCHECKED, 0);

    make_lbl(L"试试输入：drlt (愿力)   igwl (淘天集团)   drlz (万能z键)", 510, 108, 385, 22);

    mgr_edit_playground_ = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        L"EDIT",
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        510,
        140,
        380,
        458,
        manager_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_MGR_PLAYGROUND)),
        hinst_,
        nullptr);
    set_ctrl_font(mgr_edit_playground_, ui_font_);
    SetWindowSubclass(mgr_edit_playground_, playground_edit_proc, 1, reinterpret_cast<DWORD_PTR>(this));
}

void TrayAndManager::create_quickadd_window() {
    quickadd_hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kQuickAddClass,
        L"极速添加自定义词组 (乌冬五笔86)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        440,
        215,
        nullptr,
        nullptr,
        hinst_,
        this);

    RECT rc{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &rc, 0);
    const int x = (rc.left + rc.right - 440) / 2;
    const int y = (rc.top + rc.bottom - 215) / 3;
    SetWindowPos(quickadd_hwnd_, HWND_TOPMOST, x, y, 440, 215, SWP_NOACTIVATE);

    auto make_lbl = [&](const wchar_t* text, int lx, int ly, int lw, int lh) -> HWND {
        HWND hWnd = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE, lx, ly, lw, lh, quickadd_hwnd_, nullptr, hinst_, nullptr);
        set_ctrl_font(hWnd, ui_font_);
        return hWnd;
    };

    make_lbl(L"词组：", 16, 18, 60, 24);
    qa_edit_phrase_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        82, 15, 326, 28, quickadd_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_QA_PHRASE)), hinst_, nullptr);
    set_ctrl_font(qa_edit_phrase_, ui_font_);
    SendMessageW(qa_edit_phrase_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"输入词组，如：愿力 / 淘天集团"));

    qa_lbl_preview_ = make_lbl(L"自动 86 五笔编码：等待输入...", 16, 52, 392, 24);

    make_lbl(L"自定义编码：", 16, 86, 90, 24);
    qa_edit_custom_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        112, 83, 296, 28, quickadd_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_QA_CUSTOM)), hinst_, nullptr);
    set_ctrl_font(qa_edit_custom_, ui_font_);
    SendMessageW(qa_edit_custom_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"留空则使用上方自动编码"));

    HWND ok_btn = CreateWindowExW(
        0, L"BUTTON", L"确定添加 (Enter)", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        180, 128, 130, 32, quickadd_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_QA_OK)), hinst_, nullptr);
    set_ctrl_font(ok_btn, ui_font_);
    HWND cancel_btn = CreateWindowExW(
        0, L"BUTTON", L"取消 (Esc)", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        320, 128, 88, 32, quickadd_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_QA_CANCEL)), hinst_, nullptr);
    set_ctrl_font(cancel_btn, ui_font_);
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
        engine_.reset_composition();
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
        if (ctrl || alt) {
            return DefSubclassProc(hwnd, msg, wp, lp);
        }

        BYTE ks[256]{};
        GetKeyboardState(ks);
        wchar_t u16[4]{};
        char ascii = 0;
        if (ToUnicode(vk, (lp >> 16) & 0xFF, ks, u16, 4, 0) == 1 && u16[0] < 128) {
            ascii = static_cast<char>(u16[0]);
        }

        KeyAction act;
        {
            std::lock_guard<std::mutex> lk(engine_mutex_);
            if (!engine_.should_eat_key(vk, ascii, shift, ctrl, alt, caps_lock)) {
                return DefSubclassProc(hwnd, msg, wp, lp);
            }
            act = engine_.handle_key(vk, ascii, shift, ctrl, alt, caps_lock);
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
        cand_win_.update_and_show(act, pt.x, pt.y, 22, true);
        pg_swallow_next_char_ = act.consumed &&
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
    KeyAction act;
    {
        std::lock_guard<std::mutex> lk(engine_mutex_);
        act = engine_.toggle_mode();
    }
    sync_mode_controls(act.chinese_mode, caps_lock);
    cand_win_.show_status_toast(act.status_toast, 0, 0, 22);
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
