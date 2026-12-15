#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMSBT_TRANSIENTWINDOW
#define DWMSBT_TRANSIENTWINDOW 3
#endif

namespace wubi::win {

struct FluentPalette {
    COLORREF canvas_bg;
    COLORREF card_bg;
    COLORREF card_border;
    COLORREF input_bg;
    COLORREF input_border;
    COLORREF accent;
    COLORREF accent_hover;
    COLORREF accent_pressed;
    COLORREF btn_bg;
    COLORREF btn_hover;
    COLORREF btn_border;
    COLORREF danger_text;
    COLORREF text;
    COLORREF text_muted;
    COLORREF accent_text;
};

inline FluentPalette get_fluent_palette(bool light) noexcept {
    if (light) {
        return FluentPalette{
            RGB(0xF6, 0xF4, 0xF9), // canvas_bg
            RGB(0xFF, 0xFF, 0xFF), // card_bg
            RGB(0xE5, 0xE0, 0xEE), // card_border
            RGB(0xFC, 0xFB, 0xFE), // input_bg
            RGB(0xD4, 0xCD, 0xE0), // input_border
            RGB(0x6F, 0x4E, 0x97), // accent
            RGB(0x5F, 0x41, 0x84), // accent_hover
            RGB(0x4F, 0x35, 0x70), // accent_pressed
            RGB(0xFF, 0xFF, 0xFF), // btn_bg
            RGB(0xF3, 0xEF, 0xF9), // btn_hover
            RGB(0xD6, 0xD0, 0xE2), // btn_border
            RGB(0xB9, 0x34, 0x41), // danger_text
            RGB(0x1C, 0x18, 0x24), // text
            RGB(0x6C, 0x64, 0x7A), // text_muted
            RGB(0x64, 0x44, 0x8C), // accent_text
        };
    }
    return FluentPalette{
        RGB(0x1C, 0x1A, 0x21), // canvas_bg
        RGB(0x26, 0x23, 0x2D), // card_bg
        RGB(0x3A, 0x35, 0x44), // card_border
        RGB(0x1F, 0x1C, 0x25), // input_bg
        RGB(0x4A, 0x44, 0x56), // input_border
        RGB(0x9A, 0x76, 0xCE), // accent
        RGB(0xA8, 0x86, 0xDA), // accent_hover
        RGB(0x84, 0x62, 0xB8), // accent_pressed
        RGB(0x2F, 0x2B, 0x37), // btn_bg
        RGB(0x3A, 0x35, 0x44), // btn_hover
        RGB(0x4C, 0x46, 0x5A), // btn_border
        RGB(0xEB, 0x70, 0x78), // danger_text
        RGB(0xF3, 0xEF, 0xF8), // text
        RGB(0xA2, 0x9A, 0xB2), // text_muted
        RGB(0xBE, 0xA0, 0xE8), // accent_text
    };
}

inline int dpi_scale(int dip, UINT dpi) noexcept {
    return MulDiv(dip, static_cast<int>(dpi ? dpi : 96), 96);
}

inline void apply_win11_window_frame(HWND hwnd, bool is_dark, COLORREF caption_bg, COLORREF caption_text) noexcept {
    if (!hwnd) {
        return;
    }
    const BOOL dark = is_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption_bg, sizeof(caption_bg));
    DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &caption_text, sizeof(caption_text));
}

inline void draw_rounded_box(HDC hdc, RECT rc, int radius, COLORREF fill, COLORREF border) noexcept {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ old_br = SelectObject(hdc, br);
    HGDIOBJ old_pen = SelectObject(hdc, pen);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);
    SelectObject(hdc, old_pen);
    SelectObject(hdc, old_br);
    DeleteObject(pen);
    DeleteObject(br);
}

enum class FluentBtnKind {
    Primary,
    Secondary,
    Danger,
};

inline void draw_fluent_button(const DRAWITEMSTRUCT* dis, const FluentPalette& pal, FluentBtnKind kind, int radius) noexcept {
    if (!dis || !dis->hDC) {
        return;
    }
    HDC hdc = dis->hDC;
    const RECT rc = dis->rcItem;
    const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    const bool focused = (dis->itemState & ODS_FOCUS) != 0;

    HBRUSH bg_outer = CreateSolidBrush(pal.card_bg);
    FillRect(hdc, &rc, bg_outer);
    DeleteObject(bg_outer);

    COLORREF fill = pal.btn_bg;
    COLORREF border = pal.btn_border;
    COLORREF fg = pal.text;

    if (kind == FluentBtnKind::Primary) {
        fill = pressed ? pal.accent_pressed : pal.accent;
        if (disabled) {
            fill = pal.card_border;
        }
        border = fill;
        fg = disabled ? pal.text_muted : RGB(0xFF, 0xFF, 0xFF);
    } else if (kind == FluentBtnKind::Danger) {
        fill = pressed ? pal.btn_hover : pal.btn_bg;
        border = focused ? pal.danger_text : pal.btn_border;
        fg = disabled ? pal.text_muted : pal.danger_text;
    } else {
        fill = pressed ? pal.btn_hover : pal.btn_bg;
        border = focused ? pal.accent : pal.btn_border;
        fg = disabled ? pal.text_muted : pal.text;
    }

    draw_rounded_box(hdc, rc, radius, fill, border);

    if (focused && (dis->itemState & ODS_NOFOCUSRECT) == 0 && kind == FluentBtnKind::Primary) {
        RECT inner = rc;
        InflateRect(&inner, -3, -3);
        HPEN fpen = CreatePen(PS_SOLID, 1, RGB(0xFF, 0xFF, 0xFF));
        HGDIOBJ old_br = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        HGDIOBJ old_pen = SelectObject(hdc, fpen);
        const int irad = radius > 2 ? (radius - 2) : radius;
        RoundRect(hdc, inner.left, inner.top, inner.right, inner.bottom, irad * 2, irad * 2);
        SelectObject(hdc, old_pen);
        SelectObject(hdc, old_br);
        DeleteObject(fpen);
    }

    wchar_t text[128]{};
    const int len = GetWindowTextW(dis->hwndItem, text, 128);
    if (len > 0) {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, fg);
        RECT trc = rc;
        InflateRect(&trc, -6, -2);
        const bool has_nl = wcschr(text, L'\n') != nullptr;
        if (has_nl) {
            RECT calc = trc;
            const int th = DrawTextW(hdc, text, len, &calc, DT_CALCRECT | DT_CENTER | DT_WORDBREAK);
            const int box_h = trc.bottom - trc.top;
            if (th < box_h) {
                trc.top += (box_h - th) / 2;
                trc.bottom = trc.top + th;
            }
            DrawTextW(hdc, text, len, &trc, DT_CENTER | DT_WORDBREAK);
        } else {
            DrawTextW(hdc, text, len, &trc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }
}

inline bool is_windows_light_theme() noexcept {
    DWORD value = 1;
    DWORD size = sizeof(value);
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    if (st != ERROR_SUCCESS) {
        return true;
    }
    return value != 0;
}

inline bool apply_win11_acrylic(HWND hwnd, bool is_dark) noexcept {
    if (!hwnd) {
        return false;
    }
    const MARGINS margins{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    const DWORD corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));

    const BOOL dark = is_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

    const DWORD backdrop = DWMSBT_TRANSIENTWINDOW;
    const HRESULT hr = DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    return SUCCEEDED(hr);
}

} // namespace wubi::win
