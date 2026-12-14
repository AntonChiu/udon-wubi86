#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "candidate_window.hpp"
#include "status_bar.hpp"
#include "../common/shared_mode.hpp"
#include "wubi/dict_format.hpp"
#include "wubi/engine.hpp"
#include "wubi/user_dict.hpp"

#include <mutex>
#include <string>

namespace wubi::win {

constexpr UINT WM_APP_SHOW_MANAGER = WM_APP + 101;
constexpr UINT WM_APP_SHOW_QUICKADD = WM_APP + 102;
constexpr UINT WM_APP_TRAY_ICON = WM_APP + 103;
constexpr UINT WM_APP_UPDATE_CAND = WM_APP + 104;
constexpr UINT WM_APP_HIDE_CAND = WM_APP + 105;
constexpr UINT WM_APP_REFRESH_PHRASES = WM_APP + 106;
constexpr UINT WM_APP_TIP_ACTIVE = WM_APP + 107;
constexpr UINT WM_APP_TIP_INACTIVE = WM_APP + 108;
constexpr UINT WM_APP_SYNC_MODE = WM_APP + 109;
constexpr UINT WM_APP_SHIFT_TOGGLE = WM_APP + 110;
constexpr UINT WM_APP_SYNC_CAPS = WM_APP + 111;

struct UiCandidateUpdate {
    KeyAction action;
    int caret_x = 0;
    int caret_y = 0;
    int caret_h = 22;
};

class TrayAndManager {
public:
    TrayAndManager(HINSTANCE hInst,
                   const BinaryDict& dict,
                   UserDict& user_dict,
                   WubiEngine& engine,
                   std::mutex& engine_mutex,
                   CandidateWindow& cand_win,
                   StatusBarWindow& status_bar);
    ~TrayAndManager();

    bool create(bool show_manager_on_start);
    void destroy();

    void show_manager();
    void show_quick_add();
    void refresh_phrase_list();
    StatusBarWindow::Callbacks status_bar_callbacks();

    HWND host_hwnd() const noexcept { return host_hwnd_; }

private:
    static LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK manager_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK quickadd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK playground_edit_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR uIdSubclass, DWORD_PTR dwRefData);
    static LRESULT CALLBACK ll_kb_proc(int nCode, WPARAM wp, LPARAM lp);

    LRESULT handle_host_msg(UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_manager_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_quickadd_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_playground_key(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void handle_shift_toggle_global();
    void handle_caps_sync_global();

    void create_manager_window();
    void create_quickadd_window();
    void update_code_preview(HWND edit_phrase, HWND edit_custom, HWND label_preview);
    void add_phrase_from_controls(HWND edit_phrase, HWND edit_custom, HWND parent_hwnd);
    void populate_phrase_listview();
    void delete_selected_phrase();
    void bulk_import_phrases();
    void open_user_dict_file();
    void show_tray_menu(const POINT* anchor = nullptr);
    void set_tray_visible(bool visible);
    void set_status_bar_enabled(bool enabled);
    void toggle_mode_from_ui();
    void load_ui_prefs();
    void save_ui_prefs() const;
    void sync_mode_controls(bool chinese_mode, bool caps_lock = false);

    HINSTANCE hinst_ = nullptr;
    const BinaryDict& dict_;
    UserDict& user_dict_;
    WubiEngine& engine_;
    std::mutex& engine_mutex_;
    CandidateWindow& cand_win_;
    StatusBarWindow& status_bar_;

    HWND host_hwnd_ = nullptr;
    HWND manager_hwnd_ = nullptr;
    HWND quickadd_hwnd_ = nullptr;
    HFONT ui_font_ = nullptr;
    HFONT mono_font_ = nullptr;

    // Manager controls
    HWND mgr_edit_phrase_ = nullptr;
    HWND mgr_edit_custom_ = nullptr;
    HWND mgr_lbl_preview_ = nullptr;
    HWND mgr_edit_search_ = nullptr;
    HWND mgr_list_ = nullptr;
    HWND mgr_edit_bulk_ = nullptr;
    HWND mgr_edit_playground_ = nullptr;
    HWND mgr_lbl_mode_ = nullptr;
    HWND mgr_chk_statusbar_ = nullptr;
    HWND mgr_chk_tray_ = nullptr;
    bool pg_shift_alone_ = false;
    bool pg_swallow_next_char_ = false;

    // Quick-add controls
    HWND qa_edit_phrase_ = nullptr;
    HWND qa_edit_custom_ = nullptr;
    HWND qa_lbl_preview_ = nullptr;

    bool show_status_bar_ = true;
    bool show_tray_icon_ = false;
    bool tip_active_ = false;
    bool tray_added_ = false;

    wubi::ipc::SharedModeWriter shared_mode_;
    HHOOK ll_kb_hook_ = nullptr;
    bool ll_shift_down_ = false;
    bool ll_shift_alone_ = false;
    ULONGLONG ll_shift_down_tick_ = 0;
};

} // namespace wubi::win
