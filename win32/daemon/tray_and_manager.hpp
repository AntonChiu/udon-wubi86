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
#include "win11_theme.hpp"
#include "../common/shared_mode.hpp"
#include "wubi/aux_dict.hpp"
#include "wubi/dict_format.hpp"
#include "wubi/engine.hpp"
#include "wubi/freq_store.hpp"
#include "wubi/user_dict.hpp"

#include <commctrl.h>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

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
                   AuxDict& aux_dict,
                   FreqStore& freq_store,
                   std::filesystem::path emoji_mru_path,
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
    void toggle_punctuation_from_ui();
    void toggle_standalone_emoji_picker();
    void show_standalone_emoji_page();
    bool is_foreground_fullscreen() const;
    void update_status_bar_visibility();
    void switch_tab(int tab);
    void sync_settings_controls();
    void apply_engine_settings_from_ui();
    void switch_user_dict_path(const std::filesystem::path& new_path, bool is_reset_default = false);
    void update_sync_path_display();
    void load_ui_prefs();
    void save_ui_prefs() const;
    void sync_mode_controls(bool chinese_mode, bool caps_lock = false);
    void refresh_theme_resources();
    void destroy_theme_brushes();
    void apply_listview_theme();

    HINSTANCE hinst_ = nullptr;
    const BinaryDict& dict_;
    UserDict& user_dict_;
    AuxDict& aux_dict_;
    FreqStore& freq_store_;
    std::filesystem::path emoji_mru_path_;
    WubiEngine& engine_;
    std::mutex& engine_mutex_;
    CandidateWindow& cand_win_;
    StatusBarWindow& status_bar_;

    HWND host_hwnd_ = nullptr;
    HWND manager_hwnd_ = nullptr;
    HWND quickadd_hwnd_ = nullptr;
    HFONT ui_font_ = nullptr;
    HFONT title_font_ = nullptr;
    HFONT section_font_ = nullptr;
    HFONT small_font_ = nullptr;
    HFONT mono_font_ = nullptr;
    HBRUSH brush_canvas_ = nullptr;
    HBRUSH brush_card_ = nullptr;
    HBRUSH brush_input_ = nullptr;
    HICON brand_icon_ = nullptr;
    HIMAGELIST list_row_img_ = nullptr;
    UINT mgr_dpi_ = 96;
    UINT qa_dpi_ = 96;
    bool light_theme_ = true;
    FluentPalette pal_{};
    std::vector<RECT> mgr_cards_;
    std::vector<RECT> mgr_input_frames_;
    std::vector<RECT> settings_cards_;
    std::vector<RECT> settings_input_frames_;
    RECT mgr_tab_bar_rect_{};
    std::vector<RECT> qa_cards_;
    std::vector<RECT> qa_input_frames_;
    std::vector<HWND> tab0_ctrls_;
    std::vector<HWND> tab1_ctrls_;
    int active_tab_ = 0;

    // Manager controls
    HWND mgr_tab_dict_ = nullptr;
    HWND mgr_tab_settings_ = nullptr;
    HWND mgr_edit_phrase_ = nullptr;
    HWND mgr_edit_custom_ = nullptr;
    HWND mgr_lbl_preview_ = nullptr;
    HWND mgr_lbl_count_ = nullptr;
    HWND mgr_edit_search_ = nullptr;
    HWND mgr_list_ = nullptr;
    HWND mgr_edit_bulk_ = nullptr;
    HWND mgr_edit_playground_ = nullptr;
    HWND mgr_lbl_mode_ = nullptr;
    HWND mgr_chk_statusbar_ = nullptr;
    HWND mgr_chk_tray_ = nullptr;
    HWND mgr_cmb_pagesize_ = nullptr;
    HWND mgr_chk_auto4_ = nullptr;
    HWND mgr_chk_auto5_ = nullptr;
    HWND mgr_chk_prefix_ = nullptr;
    HWND mgr_chk_ch_punct_ = nullptr;
    HWND mgr_chk_num_punct_ = nullptr;
    HWND mgr_chk_z_pinyin_ = nullptr;
    HWND mgr_chk_emoji_ = nullptr;
    HWND mgr_chk_emoji_assoc_ = nullptr;
    HWND mgr_chk_dynamic_freq_ = nullptr;
    HWND mgr_chk_fullscreen_hide_ = nullptr;
    HWND mgr_edit_sync_path_ = nullptr;
    bool pg_shift_alone_ = false;
    bool pg_swallow_next_char_ = false;

    // Quick-add controls
    HWND qa_edit_phrase_ = nullptr;
    HWND qa_edit_custom_ = nullptr;
    HWND qa_lbl_preview_ = nullptr;

    bool show_status_bar_ = true;
    bool show_tray_icon_ = false;
    bool hide_statusbar_fullscreen_ = true;
    bool tip_active_ = false;
    bool tray_added_ = false;
    EngineConfig engine_cfg_{};
    int last_caret_x_ = 0;
    int last_caret_y_ = 0;
    int last_caret_h_ = 22;
    size_t standalone_emoji_cat_ = 0;
    size_t standalone_emoji_page_ = 0;
    bool pending_shift_commit_ = false;

    wubi::ipc::SharedModeWriter shared_mode_;
    HHOOK ll_kb_hook_ = nullptr;
    bool ll_shift_down_ = false;
    bool ll_shift_alone_ = false;
    ULONGLONG ll_shift_down_tick_ = 0;
};

} // namespace wubi::win
