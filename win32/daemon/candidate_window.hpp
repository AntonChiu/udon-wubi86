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

#include <string>

namespace wubi::win {

class CandidateWindow {
public:
    CandidateWindow() = default;
    ~CandidateWindow();

    bool create(HINSTANCE hInst);
    void destroy();

    void update_and_show(const KeyAction& action, int caret_x, int caret_y, int caret_h);
    void show_status_toast(const std::string& toast, int caret_x, int caret_y, int caret_h);
    void hide();

    HWND hwnd() const noexcept { return hwnd_; }

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_msg(UINT msg, WPARAM wp, LPARAM lp);

    bool ensure_device_resources();
    void discard_device_resources();
    void render();
    void compute_layout_and_position(int caret_x, int caret_y, int caret_h);
    float measure_text_width(IDWriteTextFormat* fmt, const std::wstring& text, float max_w);

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;

    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_factory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_factory_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> render_target_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_preedit_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_cand_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_hint_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_toast_;

    KeyAction state_{};
    bool toast_mode_ = false;
    std::wstring toast_text_;

    int win_w_ = 280;
    int win_h_ = 76;
    float dpi_scale_ = 1.0f;
    bool light_theme_ = true;
    bool acrylic_ok_ = false;
};

} // namespace wubi::win
