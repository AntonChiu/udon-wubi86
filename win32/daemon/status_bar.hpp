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

#include <functional>

namespace wubi::win {

class StatusBarWindow {
public:
    struct Callbacks {
        std::function<void()> on_toggle_mode;
        std::function<void()> on_toggle_punct;
        std::function<void()> on_open_emoji;
        std::function<void()> on_quick_add;
        std::function<void()> on_open_manager;
        std::function<void(POINT)> on_context_menu;
    };

    StatusBarWindow() = default;
    ~StatusBarWindow();

    bool create(HINSTANCE hInst, Callbacks callbacks);
    void destroy();

    void show();
    void hide();
    bool is_visible() const noexcept;
    void set_chinese_mode(bool chinese_mode);
    void set_caps_lock(bool caps_lock);
    void set_chinese_punctuation(bool chinese_punct);

    HWND hwnd() const noexcept { return hwnd_; }

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_msg(UINT msg, WPARAM wp, LPARAM lp);

    bool ensure_device_resources();
    void discard_device_resources();
    void render();
    int hit_test_dip(float dip_x, float dip_y) const noexcept;
    void update_dpi_and_size();
    void load_initial_position();
    void save_position(int x, int y) const;
    void clamp_position(int& x, int& y) const;

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    Callbacks callbacks_{};

    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_factory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_factory_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> render_target_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_brand_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_btn_;

    bool chinese_mode_ = true;
    bool caps_lock_ = false;
    bool chinese_punct_ = true;
    bool light_theme_ = true;
    bool acrylic_ok_ = false;
    int hover_btn_ = -1;
    int pressed_btn_ = -1;
    bool tracking_leave_ = false;

    bool dragging_ = false;
    bool moved_beyond_threshold_ = false;
    POINT drag_start_cursor_{};
    POINT drag_start_win_{};

    float dpi_scale_ = 1.0f;
    int win_w_ = 260;
    int win_h_ = 38;
};

} // namespace wubi::win
