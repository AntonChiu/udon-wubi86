#include "candidate_window.hpp"

#include "../common/paths.hpp"
#include "win11_theme.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace wubi::win {

namespace {
constexpr wchar_t kCandClassName[] = L"UdonWubi86_CandidateWindow";
constexpr UINT_PTR kToastTimerId = 1001;
} // namespace

CandidateWindow::~CandidateWindow() {
    destroy();
}

bool CandidateWindow::create(HINSTANCE hInst) {
    hinst_ = hInst;
    light_theme_ = is_windows_light_theme();

    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_factory_.GetAddressOf());
    if (FAILED(hr)) {
        return false;
    }
    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(dwrite_factory_.GetAddressOf()));
    if (FAILED(hr)) {
        return false;
    }

    dwrite_factory_->CreateTextFormat(
        L"Consolas",
        nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        13.0f,
        L"zh-CN",
        fmt_preedit_.GetAddressOf());
    if (fmt_preedit_) {
        fmt_preedit_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    dwrite_factory_->CreateTextFormat(
        L"Microsoft YaHei UI",
        nullptr,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        16.0f,
        L"zh-CN",
        fmt_cand_.GetAddressOf());
    if (fmt_cand_) {
        fmt_cand_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    dwrite_factory_->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        12.5f,
        L"zh-CN",
        fmt_index_.GetAddressOf());
    if (fmt_index_) {
        fmt_index_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    dwrite_factory_->CreateTextFormat(
        L"Consolas",
        nullptr,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        12.5f,
        L"zh-CN",
        fmt_hint_.GetAddressOf());
    if (fmt_hint_) {
        fmt_hint_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    dwrite_factory_->CreateTextFormat(
        L"Microsoft YaHei UI",
        nullptr,
        DWRITE_FONT_WEIGHT_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        16.0f,
        L"zh-CN",
        fmt_toast_.GetAddressOf());
    if (fmt_toast_) {
        fmt_toast_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt_toast_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kCandClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kCandClassName,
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
    return true;
}

void CandidateWindow::destroy() {
    discard_device_resources();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void CandidateWindow::hide() {
    if (!hwnd_) {
        return;
    }
    KillTimer(hwnd_, kToastTimerId);
    toast_mode_ = false;
    state_ = {};
    ShowWindow(hwnd_, SW_HIDE);
}

void CandidateWindow::show_status_toast(const std::string& toast, int caret_x, int caret_y, int caret_h) {
    if (!hwnd_ || toast.empty()) {
        return;
    }
    toast_mode_ = true;
    toast_text_ = utf8_to_wide(toast);
    compute_layout_and_position(caret_x, caret_y, caret_h);
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    InvalidateRect(hwnd_, nullptr, FALSE);
    SetTimer(hwnd_, kToastTimerId, 900, nullptr);
}

void CandidateWindow::update_and_show(const KeyAction& action, int caret_x, int caret_y, int caret_h, bool force_preedit_row) {
    if (!hwnd_) {
        return;
    }
    if (action.preedit.empty()) {
        if (!action.status_toast.empty()) {
            show_status_toast(action.status_toast, caret_x, caret_y, caret_h);
        } else {
            hide();
        }
        return;
    }

    KillTimer(hwnd_, kToastTimerId);
    toast_mode_ = false;
    state_ = action;
    force_preedit_row_ = force_preedit_row;
    show_preedit_row_ = force_preedit_row_ ||
                        (state_.preedit.find('z') != std::string::npos) ||
                        state_.page_candidates.empty();
    compute_layout_and_position(caret_x, caret_y, caret_h);
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

LRESULT CALLBACK CandidateWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    CandidateWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<CandidateWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<CandidateWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handle_msg(msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CandidateWindow::handle_msg(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETTINGCHANGE:
        light_theme_ = is_windows_light_theme();
        acrylic_ok_ = apply_win11_acrylic(hwnd_, !light_theme_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if (wp == kToastTimerId) {
            hide();
            return 0;
        }
        break;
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

bool CandidateWindow::ensure_device_resources() {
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

void CandidateWindow::discard_device_resources() {
    render_target_.Reset();
}

float CandidateWindow::measure_text_width(IDWriteTextFormat* fmt, const std::wstring& text, float max_w) {
    if (!dwrite_factory_ || !fmt || text.empty()) {
        return 0.0f;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_factory_->CreateTextLayout(
            text.c_str(),
            static_cast<UINT32>(text.size()),
            fmt,
            max_w,
            40.0f,
            layout.GetAddressOf()))) {
        return static_cast<float>(text.size()) * 14.0f;
    }
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    return metrics.width;
}

void CandidateWindow::compute_layout_and_position(int caret_x, int caret_y, int caret_h) {
    POINT pt{caret_x, caret_y};
    if (caret_x == 0 && caret_y == 0) {
        GetCursorPos(&pt);
        caret_h = 22;
    }

    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    const UINT dpi = GetDpiForWindow(hwnd_);
    dpi_scale_ = dpi ? (static_cast<float>(dpi) / 96.0f) : 1.0f;

    float dip_w = 124.0f;
    float dip_h = 44.0f;

    items_layout_.clear();
    page_str_.clear();
    page_x_ = 0.0f;
    page_w_ = 0.0f;

    if (toast_mode_) {
        dip_w = 50.0f;
        dip_h = 40.0f;
    } else {
        float cur_x = 8.0f;
        if (state_.page_candidates.empty()) {
            cur_x += 108.0f;
        } else {
            items_layout_.reserve(state_.page_candidates.size());
            for (size_t i = 0; i < state_.page_candidates.size(); ++i) {
                const auto& c = state_.page_candidates[i];
                ItemLayout it;
                it.idx_str = std::to_wstring(i + 1);
                it.word_str = utf8_to_wide(c.text);
                if (!c.code_hint.empty()) {
                    const std::string raw_hint =
                        (c.code_hint[0] == '~') ? c.code_hint.substr(1) : c.code_hint;
                    it.hint_str = utf8_to_wide(raw_hint);
                }
                it.is_user = c.is_user_phrase;
                it.idx_w = measure_text_width(fmt_index_.Get(), it.idx_str, 40.0f);
                it.word_w = measure_text_width(fmt_cand_.Get(), it.word_str, 320.0f);
                it.hint_w = it.hint_str.empty() ? 0.0f : measure_text_width(fmt_hint_.Get(), it.hint_str, 120.0f);

                constexpr float kPadL = 12.0f;
                constexpr float kPadR = 10.0f;
                constexpr float kGapIdxWord = 5.0f;
                const float user_w = it.is_user ? 9.0f : 0.0f;
                const float gap_word_hint = it.hint_str.empty() ? 0.0f : 3.0f;

                it.x = cur_x;
                it.w = kPadL + it.idx_w + kGapIdxWord + it.word_w + user_w + gap_word_hint + it.hint_w + kPadR;
                cur_x += it.w + 4.0f;
                items_layout_.push_back(std::move(it));
            }
        }

        if (state_.total_pages > 1) {
            page_str_ = L"‹ " + std::to_wstring(state_.page_index + 1) + L"/" +
                        std::to_wstring(state_.total_pages) + L" ›";
            page_w_ = measure_text_width(fmt_hint_.Get(), page_str_, 120.0f) + 12.0f;
            page_x_ = cur_x + 4.0f;
            cur_x = page_x_ + page_w_;
        }

        float row_w = cur_x + 4.0f;
        if (show_preedit_row_) {
            const float top_w = 24.0f + measure_text_width(fmt_preedit_.Get(), utf8_to_wide(state_.preedit), 360.0f) + 16.0f;
            row_w = std::max(row_w, top_w);
        }
        dip_w = std::clamp(row_w, 124.0f, 860.0f);
        dip_h = show_preedit_row_ ? 68.0f : 44.0f;
    }

    win_w_ = static_cast<int>(std::ceil(dip_w * dpi_scale_));
    win_h_ = static_cast<int>(std::ceil(dip_h * dpi_scale_));

    int x = pt.x;
    int y = pt.y + std::max(18, caret_h) + 6;

    const RECT& wa = mi.rcWork;
    if (x + win_w_ > wa.right - 8) {
        x = wa.right - win_w_ - 8;
    }
    if (x < wa.left + 8) {
        x = wa.left + 8;
    }
    if (y + win_h_ > wa.bottom - 8) {
        y = pt.y - win_h_ - 6;
    }
    if (y < wa.top + 8) {
        y = wa.top + 8;
    }

    SetWindowPos(
        hwnd_,
        HWND_TOPMOST,
        x,
        y,
        win_w_,
        win_h_,
        SWP_NOACTIVATE | SWP_NOOWNERZORDER);

    if (render_target_) {
        render_target_->SetDpi(96.0f * dpi_scale_, 96.0f * dpi_scale_);
        render_target_->Resize(D2D1::SizeU(
            static_cast<UINT32>(std::max(1, win_w_)),
            static_cast<UINT32>(std::max(1, win_h_))));
    }
}

void CandidateWindow::render() {
    if (!ensure_device_resources()) {
        return;
    }

    const float dip_w = static_cast<float>(win_w_) / dpi_scale_;
    const float dip_h = static_cast<float>(win_h_) / dpi_scale_;

    render_target_->BeginDraw();
    if (acrylic_ok_) {
        render_target_->Clear(D2D1::ColorF(0, 0.0f));
    } else {
        render_target_->Clear(light_theme_ ? D2D1::ColorF(0xFBF9FDu, 1.0f) : D2D1::ColorF(0x25222Bu, 1.0f));
    }

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> tint_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> border_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> divider_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> accent_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> sel_bg_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> text_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> sel_text_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> index_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> hint_brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> gold_brush;

    if (light_theme_) {
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.985f, 0.980f, 0.992f, 0.86f), tint_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.435f, 0.306f, 0.592f, 0.12f), border_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.435f, 0.306f, 0.592f, 0.12f), divider_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x6F4E97u, 1.0f), accent_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x6F4E97u, 0.10f), sel_bg_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x1C1824u, 1.0f), text_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x3B2358u, 1.0f), sel_text_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x847D91u, 1.0f), index_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x968FA4u, 1.0f), hint_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xB9781Cu, 1.0f), gold_brush.GetAddressOf());
    } else {
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.145f, 0.133f, 0.165f, 0.82f), tint_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f), border_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f), divider_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xA882D8u, 1.0f), accent_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xA882D8u, 0.17f), sel_bg_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xF3EFF8u, 1.0f), text_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xFFFFFFu, 1.0f), sel_text_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x9E95ADu, 1.0f), index_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0x857C95u, 1.0f), hint_brush.GetAddressOf());
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0xF0B954u, 1.0f), gold_brush.GetAddressOf());
    }

    if (acrylic_ok_) {
        render_target_->FillRectangle(D2D1::RectF(0, 0, dip_w, dip_h), tint_brush.Get());
    }
    const D2D1_ROUNDED_RECT outer = D2D1::RoundedRect(
        D2D1::RectF(0.5f, 0.5f, dip_w - 0.5f, dip_h - 0.5f),
        8.0f,
        8.0f);
    render_target_->DrawRoundedRectangle(outer, border_brush.Get(), 1.0f);

    if (toast_mode_) {
        if (fmt_toast_) {
            fmt_toast_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            fmt_toast_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            render_target_->DrawText(
                toast_text_.c_str(),
                static_cast<UINT32>(toast_text_.size()),
                fmt_toast_.Get(),
                D2D1::RectF(0, 0, dip_w, dip_h),
                accent_brush.Get());
        }
    } else {
        if (show_preedit_row_) {
            render_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(15.0f, 12.5f), 3.0f, 3.0f), accent_brush.Get());
            const std::wstring wpre = utf8_to_wide(state_.preedit);
            if (fmt_preedit_) {
                fmt_preedit_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                render_target_->DrawText(
                    wpre.c_str(),
                    static_cast<UINT32>(wpre.size()),
                    fmt_preedit_.Get(),
                    D2D1::RectF(24.0f, 0.0f, dip_w - 12.0f, 24.0f),
                    accent_brush.Get());
            }
            render_target_->DrawLine(
                D2D1::Point2F(10.0f, 24.0f),
                D2D1::Point2F(dip_w - 10.0f, 24.0f),
                divider_brush.Get(),
                1.0f);
        }

        const float row_top = show_preedit_row_ ? 24.0f : 0.0f;
        const float row_bot = dip_h;
        const float row_mid_y = (row_top + row_bot) * 0.5f;

        if (state_.page_candidates.empty()) {
            const wchar_t* empty_msg = L"无匹配词条";
            if (fmt_cand_) {
                fmt_cand_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                render_target_->DrawText(
                    empty_msg,
                    5,
                    fmt_cand_.Get(),
                    D2D1::RectF(14.0f, row_top, dip_w - 12.0f, row_bot),
                    index_brush.Get());
            }
        } else {
            for (size_t i = 0; i < items_layout_.size(); ++i) {
                const auto& it = items_layout_[i];
                const bool is_hl = (i == state_.highlight_index);

                if (is_hl) {
                    const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
                        D2D1::RectF(it.x, row_top + 4.0f, it.x + it.w, row_bot - 4.0f),
                        6.0f,
                        6.0f);
                    render_target_->FillRoundedRectangle(pill, sel_bg_brush.Get());

                    const D2D1_ROUNDED_RECT bar = D2D1::RoundedRect(
                        D2D1::RectF(it.x + 3.5f, row_top + 13.0f, it.x + 6.5f, row_bot - 13.0f),
                        1.5f,
                        1.5f);
                    render_target_->FillRoundedRectangle(bar, accent_brush.Get());
                }

                float tx = it.x + 12.0f;
                if (fmt_index_) {
                    fmt_index_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    render_target_->DrawText(
                        it.idx_str.c_str(),
                        static_cast<UINT32>(it.idx_str.size()),
                        fmt_index_.Get(),
                        D2D1::RectF(tx, row_top + 1.0f, tx + it.idx_w + 4.0f, row_bot + 1.0f),
                        is_hl ? accent_brush.Get() : index_brush.Get());
                }
                tx += it.idx_w + 5.0f;

                if (fmt_cand_) {
                    fmt_cand_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    render_target_->DrawText(
                        it.word_str.c_str(),
                        static_cast<UINT32>(it.word_str.size()),
                        fmt_cand_.Get(),
                        D2D1::RectF(tx, row_top, tx + it.word_w + 6.0f, row_bot),
                        is_hl ? sel_text_brush.Get() : text_brush.Get());
                }
                tx += it.word_w;

                if (it.is_user) {
                    render_target_->FillEllipse(
                        D2D1::Ellipse(D2D1::Point2F(tx + 4.5f, row_mid_y), 2.2f, 2.2f),
                        gold_brush.Get());
                    tx += 9.0f;
                }

                if (!it.hint_str.empty() && fmt_hint_) {
                    tx += 3.0f;
                    fmt_hint_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    render_target_->DrawText(
                        it.hint_str.c_str(),
                        static_cast<UINT32>(it.hint_str.size()),
                        fmt_hint_.Get(),
                        D2D1::RectF(tx, row_top + 1.0f, tx + it.hint_w + 4.0f, row_bot + 1.0f),
                        hint_brush.Get());
                }
            }

            if (state_.total_pages > 1 && fmt_hint_) {
                render_target_->DrawLine(
                    D2D1::Point2F(page_x_ - 2.0f, row_top + 12.0f),
                    D2D1::Point2F(page_x_ - 2.0f, row_bot - 12.0f),
                    divider_brush.Get(),
                    1.0f);
                fmt_hint_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                render_target_->DrawText(
                    page_str_.c_str(),
                    static_cast<UINT32>(page_str_.size()),
                    fmt_hint_.Get(),
                    D2D1::RectF(page_x_, row_top + 0.5f, page_x_ + page_w_, row_bot + 0.5f),
                    index_brush.Get());
            }
        }
    }

    const HRESULT hr = render_target_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discard_device_resources();
    }
}

} // namespace wubi::win
