#include "status_bar.hpp"

#include "../common/paths.hpp"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <string>

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

namespace wubi::win {

namespace {

constexpr wchar_t kStatusBarClass[] = L"MoYunWubi86_StatusBar";
constexpr float kBarDipW = 188.0f;
constexpr float kBarDipH = 38.0f;

struct BtnRect {
    float left;
    float top;
    float right;
    float bottom;
};

constexpr BtnRect kBtnRects[4] = {
    {6.0f, 5.0f, 34.0f, 33.0f},   // 0: 墨 (brand / drag)
    {38.0f, 5.0f, 74.0f, 33.0f},  // 1: 中 / 英
    {78.0f, 5.0f, 128.0f, 33.0f}, // 2: +词
    {132.0f, 5.0f, 182.0f, 33.0f} // 3: 词库
};

} // namespace

StatusBarWindow::~StatusBarWindow() {
    destroy();
}

bool StatusBarWindow::create(HINSTANCE hInst, Callbacks callbacks) {
    hinst_ = hInst;
    callbacks_ = std::move(callbacks);

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_factory_.GetAddressOf()))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwrite_factory_.GetAddressOf())))) {
        return false;
    }

    dwrite_factory_->CreateTextFormat(
        L"Microsoft YaHei UI",
        nullptr,
        DWRITE_FONT_WEIGHT_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        13.5f,
        L"zh-CN",
        fmt_brand_.GetAddressOf());

    dwrite_factory_->CreateTextFormat(
        L"Microsoft YaHei UI",
        nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        13.0f,
        L"zh-CN",
        fmt_btn_.GetAddressOf());

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = kStatusBarClass;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        kStatusBarClass,
        L"",
        WS_POPUP,
        0,
        0,
        win_w_,
        win_h_,
        nullptr,
        nullptr,
        hInst,
        this);
    if (!hwnd_) {
        return false;
    }

    SetLayeredWindowAttributes(hwnd_, 0, 246, LWA_ALPHA);
    const DWORD corner_pref = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner_pref, sizeof(corner_pref));

    update_dpi_and_size();
    load_initial_position();
    return true;
}

void StatusBarWindow::destroy() {
    discard_device_resources();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void StatusBarWindow::show() {
    if (!hwnd_) {
        return;
    }
    update_dpi_and_size();
    if (!IsWindowVisible(hwnd_)) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void StatusBarWindow::hide() {
    if (!hwnd_) {
        return;
    }
    if (IsWindowVisible(hwnd_)) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

bool StatusBarWindow::is_visible() const noexcept {
    return hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE;
}

void StatusBarWindow::set_chinese_mode(bool chinese_mode) {
    if (chinese_mode_ != chinese_mode) {
        chinese_mode_ = chinese_mode;
        if (hwnd_ && IsWindowVisible(hwnd_)) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
}

LRESULT CALLBACK StatusBarWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    StatusBarWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<StatusBarWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<StatusBarWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handle_msg(msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT StatusBarWindow::handle_msg(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_MOUSEMOVE: {
        if (!tracking_leave_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            tracking_leave_ = true;
        }
        const int mx = GET_X_LPARAM(lp);
        const int my = GET_Y_LPARAM(lp);
        if (dragging_) {
            POINT cur{};
            GetCursorPos(&cur);
            const int dx = cur.x - drag_start_cursor_.x;
            const int dy = cur.y - drag_start_cursor_.y;
            if (std::abs(dx) > 4 || std::abs(dy) > 4) {
                moved_beyond_threshold_ = true;
            }
            if (moved_beyond_threshold_) {
                int nx = drag_start_win_.x + dx;
                int ny = drag_start_win_.y + dy;
                clamp_position(nx, ny);
                SetWindowPos(hwnd_, HWND_TOPMOST, nx, ny, 0, 0,
                             SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOOWNERZORDER);
            }
            return 0;
        }
        const int hit = hit_test_dip(static_cast<float>(mx) / dpi_scale_, static_cast<float>(my) / dpi_scale_);
        if (hit != hover_btn_) {
            hover_btn_ = hit;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        tracking_leave_ = false;
        if (!dragging_ && hover_btn_ != -1) {
            hover_btn_ = -1;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        const int mx = GET_X_LPARAM(lp);
        const int my = GET_Y_LPARAM(lp);
        pressed_btn_ = hit_test_dip(static_cast<float>(mx) / dpi_scale_, static_cast<float>(my) / dpi_scale_);
        dragging_ = true;
        moved_beyond_threshold_ = false;
        GetCursorPos(&drag_start_cursor_);
        RECT rc{};
        GetWindowRect(hwnd_, &rc);
        drag_start_win_ = {rc.left, rc.top};
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }

    case WM_LBUTTONUP: {
        if (dragging_) {
            ReleaseCapture();
            dragging_ = false;
            const int btn = pressed_btn_;
            pressed_btn_ = -1;
            InvalidateRect(hwnd_, nullptr, FALSE);

            if (moved_beyond_threshold_) {
                RECT rc{};
                GetWindowRect(hwnd_, &rc);
                save_position(rc.left, rc.top);
            } else {
                const int mx = GET_X_LPARAM(lp);
                const int my = GET_Y_LPARAM(lp);
                const int release_hit = hit_test_dip(static_cast<float>(mx) / dpi_scale_, static_cast<float>(my) / dpi_scale_);
                if (btn == release_hit) {
                    if (btn == 1 && callbacks_.on_toggle_mode) {
                        callbacks_.on_toggle_mode();
                    } else if (btn == 2 && callbacks_.on_quick_add) {
                        callbacks_.on_quick_add();
                    } else if ((btn == 0 || btn == 3) && callbacks_.on_open_manager) {
                        callbacks_.on_open_manager();
                    }
                }
            }
            return 0;
        }
        break;
    }

    case WM_RBUTTONUP: {
        POINT pt{};
        GetCursorPos(&pt);
        if (callbacks_.on_context_menu) {
            callbacks_.on_context_menu(pt);
        }
        return 0;
    }

    case WM_DPICHANGED:
        update_dpi_and_size();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd_, &ps);
        render();
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

int StatusBarWindow::hit_test_dip(float dip_x, float dip_y) const noexcept {
    for (int i = 0; i < 4; ++i) {
        const auto& r = kBtnRects[i];
        if (dip_x >= r.left && dip_x <= r.right && dip_y >= r.top && dip_y <= r.bottom) {
            return i;
        }
    }
    return -1;
}

void StatusBarWindow::update_dpi_and_size() {
    if (!hwnd_) {
        return;
    }
    const UINT dpi = GetDpiForWindow(hwnd_);
    dpi_scale_ = dpi ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
    win_w_ = static_cast<int>(std::ceil(kBarDipW * dpi_scale_));
    win_h_ = static_cast<int>(std::ceil(kBarDipH * dpi_scale_));
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, win_w_, win_h_,
                 SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOOWNERZORDER);
    if (render_target_) {
        render_target_->SetDpi(96.0f * dpi_scale_, 96.0f * dpi_scale_);
        render_target_->Resize(D2D1::SizeU(
            static_cast<UINT32>(std::max(1, win_w_)),
            static_cast<UINT32>(std::max(1, win_h_))));
    }
}

void StatusBarWindow::load_initial_position() {
    const auto ini = resolve_ui_state_path();
    const int saved_x = GetPrivateProfileIntW(L"StatusBar", L"PosX", -100000, ini.c_str());
    const int saved_y = GetPrivateProfileIntW(L"StatusBar", L"PosY", -100000, ini.c_str());

    int x = saved_x;
    int y = saved_y;
    if (saved_x == -100000 || saved_y == -100000) {
        RECT wa{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        x = wa.right - win_w_ - 28;
        y = wa.bottom - win_h_ - 20;
    }
    clamp_position(x, y);
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, win_w_, win_h_,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void StatusBarWindow::save_position(int x, int y) const {
    const auto ini = resolve_ui_state_path();
    const std::wstring sx = std::to_wstring(x);
    const std::wstring sy = std::to_wstring(y);
    WritePrivateProfileStringW(L"StatusBar", L"PosX", sx.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"StatusBar", L"PosY", sy.c_str(), ini.c_str());
}

void StatusBarWindow::clamp_position(int& x, int& y) const {
    POINT pt{x + win_w_ / 2, y + win_h_ / 2};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    const RECT& wa = mi.rcWork;
    x = std::clamp<int>(x, wa.left + 4, std::max<int>(wa.left + 4, wa.right - win_w_ - 4));
    y = std::clamp<int>(y, wa.top + 4, std::max<int>(wa.top + 4, wa.bottom - win_h_ - 4));
}

bool StatusBarWindow::ensure_device_resources() {
    if (render_target_) {
        return true;
    }
    if (!d2d_factory_ || !hwnd_) {
        return false;
    }
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const D2D1_SIZE_U size = D2D1::SizeU(
        static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
        static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));
    auto props = D2D1::RenderTargetProperties();
    props.dpiX = 96.0f * dpi_scale_;
    props.dpiY = 96.0f * dpi_scale_;
    return SUCCEEDED(d2d_factory_->CreateHwndRenderTarget(
        props,
        D2D1::HwndRenderTargetProperties(hwnd_, size),
        render_target_.GetAddressOf()));
}

void StatusBarWindow::discard_device_resources() {
    render_target_.Reset();
}

void StatusBarWindow::render() {
    if (!ensure_device_resources()) {
        return;
    }

    render_target_->BeginDraw();
    render_target_->Clear(D2D1::ColorF(0x1E222Au, 1.0f));

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> border_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> accent_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> pill_bg_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> hover_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> text_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> gold_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> muted_brush;

    render_target_->CreateSolidColorBrush(D2D1::ColorF(0x3B4354u), border_brush.GetAddressOf());
    render_target_->CreateSolidColorBrush(D2D1::ColorF(0x2E6BE6u), accent_brush.GetAddressOf());
    render_target_->CreateSolidColorBrush(D2D1::ColorF(0x2B3240u), pill_bg_brush.GetAddressOf());
    render_target_->CreateSolidColorBrush(D2D1::ColorF(0x343D4Eu), hover_brush.GetAddressOf());
    render_target_->CreateSolidColorBrush(D2D1::ColorF(0xF3F6FCu), text_brush.GetAddressOf());
    render_target_->CreateSolidColorBrush(D2D1::ColorF(0xF5B942u), gold_brush.GetAddressOf());
    render_target_->CreateSolidColorBrush(D2D1::ColorF(0xC5CEDFu), muted_brush.GetAddressOf());

    const D2D1_ROUNDED_RECT outer = D2D1::RoundedRect(
        D2D1::RectF(0.75f, 0.75f, kBarDipW - 0.75f, kBarDipH - 0.75f),
        10.0f,
        10.0f);
    render_target_->DrawRoundedRectangle(outer, border_brush.Get(), 1.25f);

    const wchar_t* labels[4] = {
        L"墨",
        chinese_mode_ ? L"中" : L"英",
        L"+词",
        L"词库",
    };

    for (int i = 0; i < 4; ++i) {
        const auto& br = kBtnRects[i];
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(br.left, br.top, br.right, br.bottom), 6.0f, 6.0f);

        if (i == 1) {
            render_target_->FillRoundedRectangle(
                rr,
                chinese_mode_ ? accent_brush.Get()
                              : (hover_btn_ == 1 ? hover_brush.Get() : pill_bg_brush.Get()));
        } else if (hover_btn_ == i || pressed_btn_ == i) {
            render_target_->FillRoundedRectangle(rr, hover_brush.Get());
        } else if (i == 0) {
            render_target_->FillRoundedRectangle(rr, pill_bg_brush.Get());
        }

        IDWriteTextFormat* fmt = (i == 0) ? fmt_brand_.Get() : fmt_btn_.Get();
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        ID2D1SolidColorBrush* fg = text_brush.Get();
        if (i == 0) {
            fg = gold_brush.Get();
        } else if (i != 1 && hover_btn_ != i) {
            fg = muted_brush.Get();
        }

        render_target_->DrawText(
            labels[i],
            static_cast<UINT32>(wcslen(labels[i])),
            fmt,
            D2D1::RectF(br.left, br.top, br.right, br.bottom),
            fg);
    }

    const HRESULT hr = render_target_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discard_device_resources();
    }
}

} // namespace wubi::win
