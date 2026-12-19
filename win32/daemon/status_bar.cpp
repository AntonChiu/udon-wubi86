#include "status_bar.hpp"

#include "../common/paths.hpp"
#include "win11_theme.hpp"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace wubi::win {

namespace {

constexpr wchar_t kStatusBarClass[] = L"UdonWubi86_StatusBar";
constexpr float kBarDipW = 260.0f;
constexpr float kBarDipH = 38.0f;

struct BtnRect {
    float left;
    float top;
    float right;
    float bottom;
};

constexpr BtnRect kBtnRects[6] = {
    {6.0f, 5.0f, 36.0f, 33.0f},    // 0: Blackbird logo (drag / workbench)
    {40.0f, 5.0f, 76.0f, 33.0f},   // 1: 中 / 英 / A (CapsLock)
    {80.0f, 5.0f, 110.0f, 33.0f},  // 2: 。 / . (Chinese / ASCII punctuation)
    {114.0f, 5.0f, 144.0f, 33.0f}, // 3: 😀 (Emoji grid picker)
    {148.0f, 5.0f, 198.0f, 33.0f}, // 4: +词
    {202.0f, 5.0f, 254.0f, 33.0f}  // 5: 词库
};

} // namespace

StatusBarWindow::~StatusBarWindow() {
    destroy();
}

bool StatusBarWindow::create(HINSTANCE hInst, Callbacks callbacks) {
    hinst_ = hInst;
    callbacks_ = std::move(callbacks);
    light_theme_ = is_windows_light_theme();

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
        WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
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

    acrylic_ok_ = apply_win11_acrylic(hwnd_, !light_theme_);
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

void StatusBarWindow::set_caps_lock(bool caps_lock) {
    if (caps_lock_ != caps_lock) {
        caps_lock_ = caps_lock;
        if (hwnd_ && IsWindowVisible(hwnd_)) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
}

void StatusBarWindow::set_chinese_punctuation(bool chinese_punct) {
    if (chinese_punct_ != chinese_punct) {
        chinese_punct_ = chinese_punct;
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

    case WM_SETTINGCHANGE:
        light_theme_ = is_windows_light_theme();
        acrylic_ok_ = apply_win11_acrylic(hwnd_, !light_theme_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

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
                    } else if (btn == 2 && callbacks_.on_toggle_punct) {
                        callbacks_.on_toggle_punct();
                    } else if (btn == 3 && callbacks_.on_open_emoji) {
                        callbacks_.on_open_emoji();
                    } else if (btn == 4 && callbacks_.on_quick_add) {
                        callbacks_.on_quick_add();
                    } else if ((btn == 0 || btn == 5) && callbacks_.on_open_manager) {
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
    for (int i = 0; i < 6; ++i) {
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
    ensure_ini_utf16le(ini);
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
    auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    props.dpiX = 96.0f * dpi_scale_;
    props.dpiY = 96.0f * dpi_scale_;
    const HRESULT hr = d2d_factory_->CreateHwndRenderTarget(
        props,
        D2D1::HwndRenderTargetProperties(hwnd_, size),
        render_target_.GetAddressOf());
    if (SUCCEEDED(hr) && render_target_) {
        render_target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        return true;
    }
    return false;
}

void StatusBarWindow::discard_device_resources() {
    render_target_.Reset();
}

void StatusBarWindow::render() {
    if (!ensure_device_resources()) {
        return;
    }

    render_target_->BeginDraw();
    if (acrylic_ok_) {
        render_target_->Clear(D2D1::ColorF(0, 0.0f));
    } else {
        render_target_->Clear(light_theme_ ? D2D1::ColorF(0xFBF9FDu, 1.0f) : D2D1::ColorF(0x25222Bu, 1.0f));
    }

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> tint_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> border_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> accent_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> amber_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> pill_bg_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> hover_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> text_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> white_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> muted_brush;

    if (light_theme_) {
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.985f, 0.980f, 0.992f, 0.86f), tint_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.435f, 0.306f, 0.592f, 0.12f), border_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x6F4E97u, 1.0f), accent_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xC87A19u, 1.0f), amber_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x6F4E97u, 0.07f), pill_bg_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x6F4E97u, 0.13f), hover_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x1C1824u, 1.0f), text_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xFFFFFFu, 1.0f), white_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x5B5368u, 1.0f), muted_brush.GetAddressOf());
    } else {
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.145f, 0.133f, 0.165f, 0.82f), tint_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f), border_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xA882D8u, 1.0f), accent_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xF0B954u, 1.0f), amber_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.07f), pill_bg_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xA882D8u, 0.18f), hover_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xF3EFF8u, 1.0f), text_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xFFFFFFu, 1.0f), white_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xCFC7DCu, 1.0f), muted_brush.GetAddressOf());
    }

    if (acrylic_ok_) {
        render_target_->FillRectangle(D2D1::RectF(0, 0, kBarDipW, kBarDipH), tint_brush.Get());
    }
    const D2D1_ROUNDED_RECT outer = D2D1::RoundedRect(
        D2D1::RectF(0.5f, 0.5f, kBarDipW - 0.5f, kBarDipH - 0.5f),
        10.0f,
        10.0f);
    render_target_->DrawRoundedRectangle(outer, border_brush.Get(), 1.0f);

    const wchar_t* mode_label = caps_lock_ ? L"A" : (chinese_mode_ ? L"中" : L"英");

    // Button 0: Direct2D vector mini Blackbird (A1 upturned-tail silhouette + amber beak)
    {
        const auto& b0 = kBtnRects[0];
        const D2D1_ROUNDED_RECT rr0 = D2D1::RoundedRect(
            D2D1::RectF(b0.left, b0.top, b0.right, b0.bottom), 6.0f, 6.0f);
        const bool btn0_hot = (hover_btn_ == 0 || pressed_btn_ == 0);
        render_target_->FillRoundedRectangle(
            rr0, btn0_hot ? hover_brush.Get() : accent_brush.Get());

        // Golden-amber wedge beak
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> beak_geo;
        if (SUCCEEDED(d2d_factory_->CreatePathGeometry(beak_geo.GetAddressOf()))) {
            Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(beak_geo->Open(sink.GetAddressOf()))) {
                sink->BeginFigure(D2D1::Point2F(26.8f, 13.4f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(31.6f, 14.8f));
                sink->AddLine(D2D1::Point2F(27.0f, 16.3f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                render_target_->FillGeometry(beak_geo.Get(), amber_brush.Get());
            }
        }
        // Upturned-tail Eurasian Blackbird silhouette
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> bird_geo;
        if (SUCCEEDED(d2d_factory_->CreatePathGeometry(bird_geo.GetAddressOf()))) {
            Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(bird_geo->Open(sink.GetAddressOf()))) {
                sink->BeginFigure(D2D1::Point2F(27.2f, 14.5f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(26.6f, 11.4f),
                    D2D1::Point2F(23.4f, 10.6f),
                    D2D1::Point2F(21.3f, 12.2f)));
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(19.7f, 13.5f),
                    D2D1::Point2F(18.6f, 15.8f),
                    D2D1::Point2F(16.2f, 17.0f)));
                sink->AddLine(D2D1::Point2F(10.6f, 13.4f));
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(10.8f, 16.2f),
                    D2D1::Point2F(12.8f, 18.8f),
                    D2D1::Point2F(15.2f, 20.6f)));
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(17.0f, 24.4f),
                    D2D1::Point2F(21.8f, 26.2f),
                    D2D1::Point2F(25.2f, 23.8f)));
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(27.6f, 22.1f),
                    D2D1::Point2F(28.0f, 18.2f),
                    D2D1::Point2F(27.2f, 14.5f)));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                render_target_->FillGeometry(
                    bird_geo.Get(),
                    btn0_hot ? text_brush.Get() : white_brush.Get());
            }
        }
    }

    // Buttons 1..5
    const wchar_t* punct_label = chinese_punct_ ? L"。" : L".";
    const bool punct_active = chinese_mode_ && !caps_lock_;
    const wchar_t* labels[6] = {
        L"",
        mode_label,
        punct_label,
        L"😀",
        L"+词",
        L"词库",
    };

    for (int i = 1; i < 6; ++i) {
        const auto& br = kBtnRects[i];
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(br.left, br.top, br.right, br.bottom), 6.0f, 6.0f);

        if (i == 1) {
            if (caps_lock_) {
                render_target_->FillRoundedRectangle(rr, amber_brush.Get());
            } else if (chinese_mode_) {
                render_target_->FillRoundedRectangle(rr, accent_brush.Get());
            } else {
                render_target_->FillRoundedRectangle(
                    rr, hover_btn_ == 1 ? hover_brush.Get() : pill_bg_brush.Get());
            }
        } else if (i == 2) {
            if (hover_btn_ == 2 || pressed_btn_ == 2) {
                render_target_->FillRoundedRectangle(rr, hover_brush.Get());
            } else if (punct_active) {
                render_target_->FillRoundedRectangle(rr, pill_bg_brush.Get());
            }
        } else if (hover_btn_ == i || pressed_btn_ == i) {
            render_target_->FillRoundedRectangle(rr, hover_brush.Get());
        }

        fmt_btn_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt_btn_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        ID2D1SolidColorBrush* fg = text_brush.Get();
        if (i == 1) {
            fg = (caps_lock_ || chinese_mode_) ? white_brush.Get() : text_brush.Get();
        } else if (i == 2) {
            if (!punct_active && hover_btn_ != 2) {
                fg = muted_brush.Get();
            } else {
                fg = chinese_punct_ ? accent_brush.Get() : text_brush.Get();
            }
        } else if (hover_btn_ != i && i != 3) {
            fg = muted_brush.Get();
        }

        render_target_->DrawText(
            labels[i],
            static_cast<UINT32>(wcslen(labels[i])),
            fmt_btn_.Get(),
            D2D1::RectF(br.left, br.top, br.right, br.bottom),
            fg,
            (i == 3) ? D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT : D2D1_DRAW_TEXT_OPTIONS_NONE);
    }

    const HRESULT hr = render_target_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discard_device_resources();
    }
}

} // namespace wubi::win
