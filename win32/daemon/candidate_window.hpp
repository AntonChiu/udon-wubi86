#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include "wubi/engine.hpp"

#include <functional>
#include <string>
#include <vector>

namespace wubi::win {

class CandidateWindow {
public:
    struct Callbacks {
        std::function<void(size_t local_idx)> on_select_candidate;
        std::function<void(int delta)> on_flip_page;
        std::function<void(size_t cat_idx)> on_select_emoji_category;
        std::function<void(const std::string& emoji_utf8)> on_pick_standalone_emoji;
        std::function<void()> on_close_emoji_picker;
    };

    CandidateWindow() = default;
    ~CandidateWindow();

    bool create(HINSTANCE hInst);
    void destroy();
    void set_callbacks(Callbacks cb) { callbacks_ = std::move(cb); }
    void set_emoji_categories(std::vector<std::string> categories) { emoji_categories_ = std::move(categories); }

    void update_and_show(const KeyAction& action, int caret_x, int caret_y, int caret_h, bool force_preedit_row = false);
    void show_standalone_emoji(const std::vector<Candidate>& items,
                               size_t page_index,
                               size_t total_pages,
                               size_t category_idx,
                               int anchor_x,
                               int anchor_y,
                               int anchor_h);
    bool is_standalone_emoji_visible() const noexcept;
    void show_status_toast(const std::string& toast, int caret_x, int caret_y, int caret_h);
    void hide();

    HWND hwnd() const noexcept { return hwnd_; }

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_msg(UINT msg, WPARAM wp, LPARAM lp);

    struct HitResult {
        int cand_idx = -1;
        int page_btn = -1;
        int tab_idx = -1;
        bool close_btn = false;
    };

    bool ensure_device_resources();
    void discard_device_resources();
    void render();
    void compute_layout_and_position(int caret_x, int caret_y, int caret_h);
    HitResult hit_test_dip(float dip_x, float dip_y) const noexcept;
    float measure_text_width(IDWriteTextFormat* fmt, const std::wstring& text, float max_w);

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;

    struct ItemLayout {
        std::wstring idx_str;
        std::wstring word_str;
        std::wstring hint_str;
        bool is_user = false;
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
        float idx_w = 0.0f;
        float word_w = 0.0f;
        float hint_w = 0.0f;
    };

    struct TabLayout {
        std::wstring label;
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
    };

    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_factory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_factory_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> render_target_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_preedit_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_cand_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_index_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_hint_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_toast_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_emoji_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_tab_;

    KeyAction state_{};
    Callbacks callbacks_{};
    std::vector<std::string> emoji_categories_;
    bool standalone_emoji_mode_ = false;
    size_t active_emoji_cat_ = 0;
    bool toast_mode_ = false;
    std::wstring toast_text_;
    bool force_preedit_row_ = false;
    bool show_preedit_row_ = false;
    bool is_grid_mode_ = false;
    bool show_emoji_tabs_ = false;
    std::vector<ItemLayout> items_layout_;
    std::vector<TabLayout> tab_layouts_;
    D2D1_RECT_F close_btn_rect_{};
    float grid_top_ = 36.0f;
    float grid_footer_top_ = 256.0f;
    float page_x_ = 0.0f;
    float page_w_ = 0.0f;
    float prev_btn_x_ = 0.0f;
    float prev_btn_w_ = 0.0f;
    float page_num_x_ = 0.0f;
    float page_num_w_ = 0.0f;
    float next_btn_x_ = 0.0f;
    float next_btn_w_ = 0.0f;
    std::wstring page_num_str_;
    int hover_idx_ = -1;
    int hover_page_btn_ = -1;
    int hover_tab_ = -1;
    bool hover_close_ = false;
    bool tracking_leave_ = false;

    int win_w_ = 280;
    int win_h_ = 76;
    float dpi_scale_ = 1.0f;
    bool light_theme_ = true;
    bool acrylic_ok_ = false;
};

} // namespace wubi::win
