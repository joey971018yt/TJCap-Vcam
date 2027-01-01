#include "ios_vcam/adb_stream_session.h"
#include "ios_vcam/app_lang.h"
#include "ios_vcam/app_resource.h"
#include "ios_vcam/app_updater.h"
#include "ios_vcam/diagnostics.h"
#include "ios_vcam/dshow_guids.h"
#include "ios_vcam/image_convert.h"
#include "ios_vcam/ios_standalone_pair.h"
#include "ios_vcam/mmcss_guard.h"
#include "ios_vcam/screenshot_util.h"
#include "ios_vcam/shared_ipc.h"
#include "ios_vcam/usb_android_probe.h"
#include "ios_vcam/usb_ios_transport.h"
#include "ios_vcam/wasapi_renderer.h"

#include <windows.h>
#include <windowsx.h>
#include <mmsystem.h>
#include <objbase.h>
#include <cfgmgr32.h>
#include <commctrl.h>
#include <dbt.h>
#include <setupapi.h>
#include <shellapi.h>
#include <winver.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace ios_vcam;

// Control IDs
constexpr int kIdBtnSmartStart = 1001;
constexpr int kIdBtnMockTest = 1002;
constexpr int kIdBtnRepairDriver = 1003;
constexpr int kIdBtnUninstall = 1004;
constexpr int kIdBtnCopyObsGuide = 1005;
constexpr int kIdBtnCheckUpdate = 1006;
constexpr int kIdBtnPopoutMonitor = 1007;
constexpr int kIdBtnScreenshot = 1008;
constexpr int kIdBtnOpenScreenshots = 1009;
constexpr int kIdComboResMode = 1010;
constexpr int kIdComboStatusBar = 1011;
constexpr int kIdComboAudioOut = 1012;
constexpr int kIdChkHwDecode = 1013;
constexpr int kIdChkInlinePreview = 1014;
constexpr int kIdBtnDiagnostics = 1015;
constexpr int kIdComboLanguage = 1016;
constexpr int kIdEditLog = 1020;
constexpr int kIdBtnModeIos = 1021;
constexpr int kIdBtnModeAndroid = 1022;
constexpr int kIdComboAndroidConn = 1023;
constexpr int kIdBtnOpenApk = 1024;
constexpr int kIdComboAndroidFps = 1025;
constexpr int kIdComboAndroidPhoneAudio = 1026;

constexpr UINT kWmAppendLog = WM_APP + 1;
constexpr UINT kWmHostExited = WM_APP + 2;
constexpr UINT kWmUpdateCheckDone = WM_APP + 3;
constexpr UINT kWmHostDiagEvent = WM_APP + 4;
constexpr UINT kWmHealthProbeDone = WM_APP + 5;
constexpr UINT_PTR kTimerRefreshId = 1;
constexpr UINT_PTR kTimerStartupUpdateId = 2;
constexpr UINT_PTR kTimerPreviewId = 3;
constexpr UINT_PTR kTimerTelemetryId = 4;
constexpr UINT_PTR kTimerDevChangeDebounceId = 5;

// Cohesive Midnight Studio Palette (Windows 10/11 Native Dark UI)
namespace StudioTheme {
constexpr COLORREF kBgCanvas = RGB(13, 17, 23);         // #0D1117
constexpr COLORREF kBgCard = RGB(21, 27, 36);           // #151B24
constexpr COLORREF kBgCardHover = RGB(26, 34, 46);      // #1A222E
constexpr COLORREF kBgInput = RGB(15, 20, 29);          // #0F141D
constexpr COLORREF kBorderSubtle = RGB(38, 49, 68);     // #263144
constexpr COLORREF kBorderHover = RGB(66, 133, 244);    // #4285F4
constexpr COLORREF kDivider = RGB(33, 43, 60);          // #212B3C
constexpr COLORREF kTextPrimary = RGB(241, 245, 252);   // #F1F5FC
constexpr COLORREF kTextSecondary = RGB(148, 163, 184); // #94A3B8
constexpr COLORREF kTextMuted = RGB(100, 116, 139);     // #64748B
constexpr COLORREF kTextLog = RGB(209, 220, 236);       // #D1DCEC

constexpr COLORREF kAccentBlue = RGB(37, 99, 235);
constexpr COLORREF kAccentBlueHover = RGB(59, 130, 246);
constexpr COLORREF kAccentBluePress = RGB(29, 78, 216);

constexpr COLORREF kAccentGreen = RGB(16, 185, 129);
constexpr COLORREF kAccentGreenSolid = RGB(13, 148, 108);
constexpr COLORREF kAccentGreenHover = RGB(16, 176, 126);
constexpr COLORREF kAccentGreenPress = RGB(10, 122, 88);

constexpr COLORREF kAccentRed = RGB(220, 38, 38);
constexpr COLORREF kAccentRedHover = RGB(239, 68, 68);
constexpr COLORREF kAccentRedPress = RGB(185, 28, 28);

constexpr COLORREF kAccentAmber = RGB(245, 158, 11);
}  // namespace StudioTheme

enum class ModernBtnVariant : uint8_t {
    Primary = 0,
    Secondary = 1,
    DangerSolid = 2,
    SuccessSolid = 3,
    WarningTint = 4,
    DangerSubtle = 5,
    AccentTint = 6,
    ToggleCheck = 7,
};

struct ModernBtnState {
    ModernBtnVariant variant = ModernBtnVariant::Secondary;
    bool hovered = false;
    bool checked = false;
    COLORREF toggle_bg = StudioTheme::kBgCard;
    WNDPROC orig_proc = nullptr;
};

constexpr const wchar_t* kPropModernBtn = L"TJCapModernBtnState";

struct ModernComboState {
    bool hovered = false;
    WNDPROC orig_proc = nullptr;
};

constexpr const wchar_t* kPropModernCombo = L"TJCapModernComboState";

void ApplyModernDarkWindowChrome(HWND hwnd) {
    if (!hwnd) return;
    HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dwm) return;
    using DwmSetAttrFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<DwmSetAttrFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (fn) {
        BOOL dark = TRUE;
        if (FAILED(fn(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark)))) {
            fn(hwnd, 19 /* legacy Win10 1903-1909 dark mode */, &dark, sizeof(dark));
        }
        DWORD corner = 2;  // DWMWCP_ROUND
        fn(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));
        COLORREF border_col = StudioTheme::kBorderSubtle;
        fn(hwnd, 34 /* DWMWA_BORDER_COLOR */, &border_col, sizeof(border_col));
        COLORREF caption_col = StudioTheme::kBgCanvas;
        fn(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption_col, sizeof(caption_col));
        COLORREF text_col = StudioTheme::kTextPrimary;
        fn(hwnd, 36 /* DWMWA_TEXT_COLOR */, &text_col, sizeof(text_col));
    }
    FreeLibrary(dwm);
}

void DrawRoundedRectGdi(
    HDC hdc,
    const RECT& rc,
    int radius,
    COLORREF fill_col,
    COLORREF border_col,
    int border_px = 1) {
    HBRUSH br = CreateSolidBrush(fill_col);
    HPEN pen = (border_px > 0) ? CreatePen(PS_SOLID, border_px, border_col)
                               : static_cast<HPEN>(GetStockObject(NULL_PEN));
    HGDIOBJ old_br = SelectObject(hdc, br);
    HGDIOBJ old_pen = SelectObject(hdc, pen);
    int diam = std::max(0, radius * 2);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, diam, diam);
    SelectObject(hdc, old_br);
    SelectObject(hdc, old_pen);
    DeleteObject(br);
    if (border_px > 0) {
        DeleteObject(pen);
    }
}

LRESULT CALLBACK ModernButtonSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<ModernBtnState*>(GetPropW(hwnd, kPropModernBtn));
    WNDPROC orig = st ? st->orig_proc : DefWindowProcW;
    switch (msg) {
        case WM_MOUSEMOVE:
            if (st && !st->hovered) {
                st->hovered = true;
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case WM_MOUSELEAVE:
            if (st && st->hovered) {
                st->hovered = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case WM_ERASEBKGND:
            return 1;
        case WM_NCDESTROY:
            if (st) {
                SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig));
                RemovePropW(hwnd, kPropModernBtn);
                delete st;
            }
            return CallWindowProcW(orig, hwnd, msg, wParam, lParam);
    }
    return CallWindowProcW(orig, hwnd, msg, wParam, lParam);
}

void AttachModernButton(
    HWND btn,
    ModernBtnVariant variant,
    COLORREF toggle_bg = StudioTheme::kBgCard,
    bool initial_checked = false) {
    if (!btn) return;
    auto* existing = reinterpret_cast<ModernBtnState*>(GetPropW(btn, kPropModernBtn));
    if (existing) {
        existing->variant = variant;
        existing->toggle_bg = toggle_bg;
        existing->checked = initial_checked;
        InvalidateRect(btn, nullptr, FALSE);
        return;
    }
    auto* st = new ModernBtnState();
    st->variant = variant;
    st->toggle_bg = toggle_bg;
    st->checked = initial_checked;
    st->orig_proc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(btn, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ModernButtonSubclassProc)));
    SetPropW(btn, kPropModernBtn, st);
}

void SetModernButtonVariant(HWND btn, ModernBtnVariant variant) {
    if (!btn) return;
    auto* st = reinterpret_cast<ModernBtnState*>(GetPropW(btn, kPropModernBtn));
    if (st && st->variant != variant) {
        st->variant = variant;
        InvalidateRect(btn, nullptr, FALSE);
    }
}

void SetModernToggleChecked(HWND btn, bool checked) {
    if (!btn) return;
    auto* st = reinterpret_cast<ModernBtnState*>(GetPropW(btn, kPropModernBtn));
    if (st && st->checked != checked) {
        st->checked = checked;
        InvalidateRect(btn, nullptr, FALSE);
    }
}

void DrawModernOwnerButton(const DRAWITEMSTRUCT* dis, COLORREF parent_bg, UINT dpi) {
    if (!dis || dis->CtlType != ODT_BUTTON) return;
    HWND hwnd = dis->hwndItem;
    auto* st = reinterpret_cast<ModernBtnState*>(GetPropW(hwnd, kPropModernBtn));
    ModernBtnVariant variant = st ? st->variant : ModernBtnVariant::Secondary;
    bool hovered = st ? st->hovered : false;
    bool checked = st ? st->checked : false;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    bool focused = (dis->itemState & ODS_FOCUS) != 0;

    RECT rc = dis->rcItem;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 2 || h <= 2) return;

    HDC mem_dc = CreateCompatibleDC(dis->hDC);
    HBITMAP mem_bmp = CreateCompatibleBitmap(dis->hDC, w, h);
    HGDIOBJ old_bmp = SelectObject(mem_dc, mem_bmp);
    RECT lrc{0, 0, w, h};

    COLORREF outer_bg = (variant == ModernBtnVariant::ToggleCheck && st) ? st->toggle_bg : parent_bg;
    HBRUSH bg_br = CreateSolidBrush(outer_bg);
    FillRect(mem_dc, &lrc, bg_br);
    DeleteObject(bg_br);

    wchar_t text_buf[256] = {0};
    GetWindowTextW(hwnd, text_buf, 255);
    HFONT hfont = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
    HGDIOBJ old_font = hfont ? SelectObject(mem_dc, hfont) : nullptr;
    SetBkMode(mem_dc, TRANSPARENT);

    auto S = [dpi](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    if (variant == ModernBtnVariant::ToggleCheck) {
        int track_w = S(32);
        int track_h = S(18);
        int track_y = (h - track_h) / 2;
        RECT track_rc{S(1), track_y, S(1) + track_w, track_y + track_h};
        COLORREF track_fill = disabled ? RGB(28, 35, 48)
                                       : (checked ? (hovered ? StudioTheme::kAccentBlueHover : StudioTheme::kAccentBlue)
                                                  : (hovered ? RGB(46, 59, 82) : RGB(34, 44, 62)));
        COLORREF track_bd = disabled ? RGB(42, 52, 70)
                                     : (checked ? StudioTheme::kAccentBlueHover : RGB(56, 70, 96));
        DrawRoundedRectGdi(mem_dc, track_rc, track_h / 2, track_fill, track_bd, 1);

        int knob_d = track_h - S(6);
        int knob_x = checked ? (track_rc.right - knob_d - S(3)) : (track_rc.left + S(3));
        int knob_y = track_rc.top + S(3);
        RECT knob_rc{knob_x, knob_y, knob_x + knob_d, knob_y + knob_d};
        COLORREF knob_col = disabled ? RGB(100, 114, 136) : RGB(248, 250, 252);
        DrawRoundedRectGdi(mem_dc, knob_rc, knob_d / 2, knob_col, knob_col, 0);

        RECT txt_rc{track_rc.right + S(9), 0, w - S(2), h};
        SetTextColor(mem_dc, disabled ? StudioTheme::kTextMuted : StudioTheme::kTextPrimary);
        DrawTextW(mem_dc, text_buf, -1, &txt_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else {
        COLORREF fill = RGB(28, 37, 52);
        COLORREF border = RGB(48, 64, 90);
        COLORREF fg = StudioTheme::kTextPrimary;

        if (disabled) {
            fill = RGB(22, 28, 38);
            border = RGB(36, 46, 64);
            fg = RGB(92, 106, 128);
        } else {
            switch (variant) {
                case ModernBtnVariant::Primary:
                    fill = pressed ? StudioTheme::kAccentBluePress
                                   : (hovered ? StudioTheme::kAccentBlueHover : StudioTheme::kAccentBlue);
                    border = hovered ? RGB(96, 165, 250) : RGB(59, 130, 246);
                    fg = RGB(255, 255, 255);
                    break;
                case ModernBtnVariant::DangerSolid:
                    fill = pressed ? StudioTheme::kAccentRedPress
                                   : (hovered ? StudioTheme::kAccentRedHover : StudioTheme::kAccentRed);
                    border = hovered ? RGB(252, 165, 165) : RGB(248, 113, 113);
                    fg = RGB(255, 255, 255);
                    break;
                case ModernBtnVariant::SuccessSolid:
                    fill = pressed ? StudioTheme::kAccentGreenPress
                                   : (hovered ? StudioTheme::kAccentGreenHover : StudioTheme::kAccentGreenSolid);
                    border = hovered ? RGB(110, 231, 183) : RGB(52, 211, 153);
                    fg = RGB(255, 255, 255);
                    break;
                case ModernBtnVariant::WarningTint:
                    fill = pressed ? RGB(66, 46, 14) : (hovered ? RGB(74, 52, 16) : RGB(54, 38, 12));
                    border = hovered ? RGB(251, 191, 36) : RGB(217, 119, 6);
                    fg = RGB(253, 224, 71);
                    break;
                case ModernBtnVariant::AccentTint:
                    fill = pressed ? RGB(20, 48, 86) : (hovered ? RGB(26, 62, 112) : RGB(19, 44, 80));
                    border = hovered ? RGB(96, 165, 250) : RGB(56, 139, 253);
                    fg = RGB(191, 219, 254);
                    break;
                case ModernBtnVariant::DangerSubtle:
                    fill = pressed ? RGB(58, 24, 31) : (hovered ? RGB(66, 28, 36) : RGB(44, 21, 27));
                    border = hovered ? RGB(248, 113, 113) : RGB(118, 44, 56);
                    fg = RGB(252, 165, 165);
                    break;
                case ModernBtnVariant::Secondary:
                default:
                    fill = pressed ? RGB(22, 30, 43) : (hovered ? RGB(37, 50, 71) : RGB(28, 37, 52));
                    border = focused ? StudioTheme::kAccentBlueHover
                                     : (hovered ? RGB(78, 100, 136) : RGB(48, 64, 90));
                    fg = StudioTheme::kTextPrimary;
                    break;
            }
        }

        int rad = S(7);
        DrawRoundedRectGdi(mem_dc, lrc, rad, fill, border, 1);

        RECT txt_rc{S(6), pressed ? S(1) : 0, w - S(6), h + (pressed ? S(1) : 0)};
        SetTextColor(mem_dc, fg);
        DrawTextW(mem_dc, text_buf, -1, &txt_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    if (old_font) SelectObject(mem_dc, old_font);
    BitBlt(dis->hDC, rc.left, rc.top, w, h, mem_dc, 0, 0, SRCCOPY);
    SelectObject(mem_dc, old_bmp);
    DeleteObject(mem_bmp);
    DeleteDC(mem_dc);
}

LRESULT CALLBACK ModernComboSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<ModernComboState*>(GetPropW(hwnd, kPropModernCombo));
    WNDPROC orig = st ? st->orig_proc : DefWindowProcW;
    switch (msg) {
        case WM_MOUSEMOVE:
            if (st && !st->hovered) {
                st->hovered = true;
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case WM_MOUSELEAVE:
            if (st && st->hovered) {
                st->hovered = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;
            if (w > 2 && h > 2) {
                HDC mem_dc = CreateCompatibleDC(hdc);
                HBITMAP mem_bmp = CreateCompatibleBitmap(hdc, w, h);
                HGDIOBJ old_bmp = SelectObject(mem_dc, mem_bmp);
                RECT lrc{0, 0, w, h};

                HBRUSH outer_br = CreateSolidBrush(StudioTheme::kBgCard);
                FillRect(mem_dc, &lrc, outer_br);
                DeleteObject(outer_br);

                bool enabled = IsWindowEnabled(hwnd) != FALSE;
                bool focused = (GetFocus() == hwnd) || (SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0);
                bool hovered = st && st->hovered;

                COLORREF fill = enabled ? StudioTheme::kBgInput : RGB(19, 24, 33);
                COLORREF border = !enabled ? RGB(34, 43, 58)
                                           : (focused ? StudioTheme::kAccentBlueHover
                                                      : (hovered ? RGB(74, 96, 130) : RGB(45, 59, 82)));
                DrawRoundedRectGdi(mem_dc, lrc, 6, fill, border, 1);

                std::wstring sel_text;
                LRESULT sel = SendMessageW(hwnd, CB_GETCURSEL, 0, 0);
                if (sel >= 0) {
                    LRESULT tlen = SendMessageW(hwnd, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0);
                    if (tlen > 0 && tlen < 512) {
                        sel_text.resize(static_cast<size_t>(tlen) + 1, L'\0');
                        SendMessageW(
                            hwnd,
                            CB_GETLBTEXT,
                            static_cast<WPARAM>(sel),
                            reinterpret_cast<LPARAM>(sel_text.data()));
                        sel_text.resize(std::wcslen(sel_text.c_str()));
                    }
                }

                HFONT hfont = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
                HGDIOBJ old_font = hfont ? SelectObject(mem_dc, hfont) : nullptr;
                SetBkMode(mem_dc, TRANSPARENT);
                SetTextColor(mem_dc, enabled ? StudioTheme::kTextPrimary : StudioTheme::kTextMuted);
                RECT txt_rc{10, 0, std::max(12, w - 26), h};
                DrawTextW(mem_dc, sel_text.c_str(), -1, &txt_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                if (old_font) SelectObject(mem_dc, old_font);

                // Vector chevron arrow
                int cx = w - 14;
                int cy = h / 2 - 2;
                HPEN chev_pen = CreatePen(PS_SOLID, 2, enabled ? StudioTheme::kTextSecondary : StudioTheme::kTextMuted);
                HGDIOBJ old_pen = SelectObject(mem_dc, chev_pen);
                MoveToEx(mem_dc, cx - 4, cy, nullptr);
                LineTo(mem_dc, cx, cy + 4);
                LineTo(mem_dc, cx + 5, cy - 1);
                SelectObject(mem_dc, old_pen);
                DeleteObject(chev_pen);

                BitBlt(hdc, 0, 0, w, h, mem_dc, 0, 0, SRCCOPY);
                SelectObject(mem_dc, old_bmp);
                DeleteObject(mem_bmp);
                DeleteDC(mem_dc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_NCDESTROY:
            if (st) {
                SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig));
                RemovePropW(hwnd, kPropModernCombo);
                delete st;
            }
            return CallWindowProcW(orig, hwnd, msg, wParam, lParam);
    }
    return CallWindowProcW(orig, hwnd, msg, wParam, lParam);
}

void AttachModernCombo(HWND combo, int item_h, int field_h) {
    if (!combo) return;
    SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), field_h);
    SendMessageW(combo, CB_SETITEMHEIGHT, 0, item_h);
    if (GetPropW(combo, kPropModernCombo)) return;
    auto* st = new ModernComboState();
    st->orig_proc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(combo, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ModernComboSubclassProc)));
    SetPropW(combo, kPropModernCombo, st);
}

void DrawModernComboItem(const DRAWITEMSTRUCT* dis) {
    if (!dis || dis->CtlType != ODT_COMBOBOX) return;
    if (dis->itemID == static_cast<UINT>(-1)) return;

    bool selected = (dis->itemState & ODS_SELECTED) != 0;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;

    COLORREF bg = selected ? StudioTheme::kAccentBlue : StudioTheme::kBgCard;
    COLORREF fg = disabled ? StudioTheme::kTextMuted
                           : (selected ? RGB(255, 255, 255) : StudioTheme::kTextPrimary);

    HBRUSH br = CreateSolidBrush(bg);
    FillRect(dis->hDC, &dis->rcItem, br);
    DeleteObject(br);

    std::wstring text;
    LRESULT tlen = SendMessageW(dis->hwndItem, CB_GETLBTEXTLEN, dis->itemID, 0);
    if (tlen > 0 && tlen < 512) {
        text.resize(static_cast<size_t>(tlen) + 1, L'\0');
        SendMessageW(dis->hwndItem, CB_GETLBTEXT, dis->itemID, reinterpret_cast<LPARAM>(text.data()));
        text.resize(std::wcslen(text.c_str()));
    }

    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, fg);
    RECT trc = dis->rcItem;
    trc.left += 10;
    trc.right -= 8;
    DrawTextW(dis->hDC, text.c_str(), -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

enum class DshowRegState {
    NotRegistered,
    PathMismatch,
    Ready,
};

enum class IosUsbState {
    Unplugged,
    PluggedNeedFilter,
    PluggedZadigConflict,
    PluggedDriverProblem,
    PluggedReady,
};

enum class AndroidUsbState {
    Unplugged,
    PluggedNoUsbDebug,
    PluggedUnauthorized,
    PluggedOffline,
    PluggedHardwareFault,
    PluggedReady,
};

struct SystemHealth {
    DshowRegState dshow = DshowRegState::NotRegistered;
    bool libusb_service_ok = false;
    bool libusb_dll_present = false;
    bool apple_service_installed = false;
    bool apple_service_running = false;
    bool mf_h264_ok = true;
    bool hvci_enabled = false;
    bool is_elevated = false;
    ULONG ios_pnp_problem_code = 0;
    IosUsbState ios_usb = IosUsbState::Unplugged;
    std::wstring ios_service_name;

    // Android runtime & USB / ADB status (non-intrusive background probe)
    bool adb_runtime_ok = false;
    bool server_jar_ok = false;
    bool audio_guard_jar_ok = false;
    bool companion_apk_ok = false;
    bool android_usb_present = false;
    bool android_adb_iface = false;
    UsbLinkSpeed android_usb_speed = UsbLinkSpeed::Unknown;
    uint32_t android_pnp_problem_code = 0;
    AndroidUsbState android_usb = AndroidUsbState::Unplugged;
    std::wstring android_device_desc;
    std::wstring android_serial;

    std::vector<std::wstring> missing_core_files;
    std::vector<std::wstring> missing_android_files;
    std::wstring os_version_desc;
    std::wstring hw_summary_desc;
};

struct DiagEventRecord {
    DiagCode code = DiagCode::None;
    DiagSeverity severity = DiagSeverity::Error;
    std::wstring timestamp_str;
    std::wstring detail_wide;
};

struct ResOptionSpec {
    uint32_t max_dim = 2560;
    std::wstring mode_tag;  // e.g. L"native", L"1440p", L"1080p", L"720p"
    std::wstring label;
    std::wstring cli_args;
};

std::wstring FormatUsbSpeedBadgeWide(UsbLinkSpeed speed, AppLanguage lang) {
    const bool en = (lang == AppLanguage::EnUS);
    switch (speed) {
        case UsbLinkSpeed::SuperPlus_20Gbps:
            return en ? L"USB 3.2 20Gbps · Max 3840p" : L"USB 3.2 20Gbps · 上限 3840p";
        case UsbLinkSpeed::SuperPlus_10Gbps:
            return en ? L"USB 3.2 10Gbps · Max 3840p" : L"USB 3.2 10Gbps · 上限 3840p";
        case UsbLinkSpeed::Super_5Gbps:
            return en ? L"USB 3.0 5Gbps · Max 3840p" : L"USB 3.0 5Gbps · 上限 3840p";
        case UsbLinkSpeed::High_480Mbps:
            return en ? L"USB 2.0 480Mbps · Max 2560p" : L"USB 2.0 480Mbps · 上限 2560p";
        case UsbLinkSpeed::Full_12Mbps:
            return en ? L"USB 1.1 12Mbps · Max 1280p" : L"USB 1.1 12Mbps · 上限 1280p";
        case UsbLinkSpeed::Low_1_5Mbps:
            return en ? L"USB 1.0 1.5Mbps · Max 1280p" : L"USB 1.0 1.5Mbps · 上限 1280p";
        default:
            return L"";
    }
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string WideToUtf8Str(std::wstring_view ws) {
    if (ws.empty()) return {};
    int n = WideCharToMultiByte(
        CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring CurrentLocalTimeShortWide() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[32] = {0};
    std::swprintf(buf, 32, L"%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
    return buf;
}

bool CopyWideTextToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    size_t cb = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, cb);
    bool ok = false;
    if (hMem) {
        void* ptr = GlobalLock(hMem);
        if (ptr) {
            std::memcpy(ptr, text.c_str(), cb);
            GlobalUnlock(hMem);
            ok = (SetClipboardData(CF_UNICODETEXT, hMem) != nullptr);
        }
        if (!ok) {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
    return ok;
}

std::wstring ToLowerWide(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

bool IsCurrentProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elev{};
    DWORD ret_len = 0;
    bool ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &ret_len) && elev.TokenIsElevated != 0;
    CloseHandle(token);
    return ok;
}

bool IsWindowsHvciEnabled() {
    HKEY hKey = nullptr;
    const wchar_t* kPath =
        L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity";
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD enabled = 0;
    DWORD cb = sizeof(enabled);
    DWORD type = 0;
    bool active = (RegQueryValueExW(hKey, L"Enabled", nullptr, &type, reinterpret_cast<BYTE*>(&enabled), &cb) ==
                   ERROR_SUCCESS) &&
                  (type == REG_DWORD) && (enabled != 0);
    RegCloseKey(hKey);
    return active;
}

std::filesystem::path AppDir() {
    wchar_t buf[MAX_PATH * 2] = {0};
    GetModuleFileNameW(nullptr, buf, MAX_PATH * 2 - 1);
    return std::filesystem::path(buf).parent_path();
}

void UnblockDownloadedFiles(const std::filesystem::path& base_dir) {
    const wchar_t* rel_files[] = {
        L"TJCap.exe",
        L"TJCap for iOS.exe",
        L"ios_vcam_gui.exe",
        L"ios_vcam_dshow.dll",
        L"ios_vcam_host.exe",
        L"ios_vcam_driver_setup.exe",
        L"ios_vcam_tests.exe",
        L"libusb-1.0.dll",
        L"install_all_admin.ps1",
        L"uninstall_all_admin.ps1",
        L"drivers\\libusb0.sys",
        L"drivers\\libusb0.dll",
        L"runtime\\adb.exe",
        L"runtime\\AdbWinApi.dll",
        L"runtime\\AdbWinUsbApi.dll",
        L"runtime\\tjcap-server.jar",
        L"runtime\\tjcap-audio-guard.jar",
    };
    for (const wchar_t* rel : rel_files) {
        std::wstring ads = (base_dir / rel).wstring() + L":Zone.Identifier";
        DeleteFileW(ads.c_str());
    }
    std::error_code ec;
    const std::filesystem::path comp_dir = base_dir / L"companion";
    if (std::filesystem::is_directory(comp_dir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(comp_dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == L".apk") {
                std::wstring ads = entry.path().wstring() + L":Zone.Identifier";
                DeleteFileW(ads.c_str());
            }
        }
    }
}

std::filesystem::path ResolveCompanionApkPath(const std::filesystem::path& base_dir) {
    std::error_code ec;
    const std::filesystem::path comp_dir = base_dir / L"companion";
    const std::filesystem::path preferred = comp_dir / IOS_VCAM_COMPANION_APK_NAME_W;
    if (std::filesystem::exists(preferred, ec)) {
        return preferred;
    }
    if (!std::filesystem::is_directory(comp_dir, ec)) {
        return {};
    }
    std::filesystem::path best;
    for (const auto& entry : std::filesystem::directory_iterator(comp_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::wstring fname = entry.path().filename().wstring();
        if (fname.rfind(L"TJCap-Companion-v", 0) == 0 && entry.path().extension() == L".apk") {
            if (best.empty() || fname > best.filename().wstring()) {
                best = entry.path();
            }
        }
    }
    return best;
}

std::vector<std::wstring> ParseMultiSz(const BYTE* raw, DWORD byte_len) {
    std::vector<std::wstring> list;
    if (!raw || byte_len < sizeof(wchar_t)) return list;
    const auto* wptr = reinterpret_cast<const wchar_t*>(raw);
    size_t max_chars = byte_len / sizeof(wchar_t);
    size_t start = 0;
    while (start < max_chars && wptr[start] != L'\0') {
        size_t end = start;
        while (end < max_chars && wptr[end] != L'\0') ++end;
        list.emplace_back(wptr + start, end - start);
        start = end + 1;
    }
    return list;
}

SystemHealth ProbeSystemHealth(
    const std::filesystem::path& base_dir,
    bool allow_adb_query = false,
    bool force_adb_query = false) {
    SystemHealth h;
    std::error_code ec;
    h.libusb_dll_present = std::filesystem::exists(base_dir / L"libusb-1.0.dll", ec);
    h.hvci_enabled = IsWindowsHvciEnabled();
    h.is_elevated = IsCurrentProcessElevated();

    const wchar_t* kRequiredFiles[] = {
        L"ios_vcam_host.exe",
        L"ios_vcam_driver_setup.exe",
        L"ios_vcam_dshow.dll",
        L"libusb-1.0.dll",
        L"drivers\\libusb0.sys",
    };
    for (const wchar_t* req : kRequiredFiles) {
        if (!std::filesystem::exists(base_dir / req, ec)) {
            h.missing_core_files.emplace_back(req);
        }
    }

    const std::filesystem::path adb_exe = ResolveBundledAdbPath(base_dir);
    const std::filesystem::path server_jar = ResolveBundledServerJarPath(base_dir);
    const wchar_t* kAndroidFiles[] = {
        L"runtime\\adb.exe",
        L"runtime\\AdbWinApi.dll",
        L"runtime\\AdbWinUsbApi.dll",
        L"runtime\\tjcap-server.jar",
    };
    for (const wchar_t* req : kAndroidFiles) {
        if (!std::filesystem::exists(base_dir / req, ec)) {
            h.missing_android_files.emplace_back(req);
        }
    }
    h.adb_runtime_ok = std::filesystem::exists(adb_exe, ec) &&
                       std::filesystem::exists(adb_exe.parent_path() / L"AdbWinApi.dll", ec) &&
                       std::filesystem::exists(adb_exe.parent_path() / L"AdbWinUsbApi.dll", ec);
    h.server_jar_ok = std::filesystem::exists(server_jar, ec);
    h.audio_guard_jar_ok = std::filesystem::exists(server_jar.parent_path() / L"tjcap-audio-guard.jar", ec);
    h.companion_apk_ok = !ResolveCompanionApkPath(base_dir).empty();

    wchar_t sys_dir[MAX_PATH] = {0};
    if (GetSystemDirectoryW(sys_dir, MAX_PATH) > 0) {
        std::filesystem::path sp(sys_dir);
        h.mf_h264_ok = std::filesystem::exists(sp / L"mfplat.dll", ec) &&
                       std::filesystem::exists(sp / L"msmpeg2vdec.dll", ec);
    }

    {
        struct RtlOsVersionInfoExW {
            ULONG dwOSVersionInfoSize;
            ULONG dwMajorVersion;
            ULONG dwMinorVersion;
            ULONG dwBuildNumber;
            ULONG dwPlatformId;
            WCHAR szCSDVersion[128];
        };
        using RtlGetVersionFn = LONG(WINAPI*)(RtlOsVersionInfoExW*);
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (ntdll) {
            auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
            RtlOsVersionInfoExW ver{};
            ver.dwOSVersionInfoSize = sizeof(ver);
            if (fn && fn(&ver) == 0) {
                const wchar_t* win_name = (ver.dwBuildNumber >= 22000) ? L"Windows 11" : L"Windows 10";
                wchar_t obuf[96] = {0};
                std::swprintf(
                    obuf,
                    96,
                    L"%ls (%lu.%lu Build %lu x64)",
                    win_name,
                    ver.dwMajorVersion,
                    ver.dwMinorVersion,
                    ver.dwBuildNumber);
                h.os_version_desc = obuf;
            }
        }
        SYSTEM_INFO si{};
        GetNativeSystemInfo(&si);
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        GlobalMemoryStatusEx(&ms);
        wchar_t hwbuf[96] = {0};
        std::swprintf(
            hwbuf,
            96,
            L"%lu 邏輯核心 ｜ 記憶體 %.1f / %.1f GB 可用",
            si.dwNumberOfProcessors,
            static_cast<double>(ms.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0),
            static_cast<double>(ms.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0));
        h.hw_summary_desc = hwbuf;
    }

    const wchar_t* kRegPath = L"CLSID\\{8E74A2B1-5C19-4D83-9A41-2F6C8D90E101}\\InprocServer32";
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, kRegPath, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t reg_dll[MAX_PATH * 2] = {0};
        DWORD cb = sizeof(reg_dll) - sizeof(wchar_t);
        DWORD type = 0;
        if (RegQueryValueExW(hKey, nullptr, nullptr, &type, reinterpret_cast<BYTE*>(reg_dll), &cb) == ERROR_SUCCESS) {
            std::filesystem::path expected = std::filesystem::weakly_canonical(base_dir / L"ios_vcam_dshow.dll", ec);
            std::filesystem::path actual = std::filesystem::weakly_canonical(std::filesystem::path(reg_dll), ec);
            if (ToLowerWide(expected.wstring()) == ToLowerWide(actual.wstring()) &&
                std::filesystem::exists(actual, ec)) {
                h.dshow = DshowRegState::Ready;
            } else {
                h.dshow = DshowRegState::PathMismatch;
            }
        }
        RegCloseKey(hKey);
    }

    h.apple_service_running = IsAppleMobileDeviceServiceRunning();

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, GENERIC_READ);
    if (scm) {
        SC_HANDLE svc = OpenServiceW(scm, L"libusb0", SERVICE_QUERY_CONFIG);
        if (svc) {
            h.libusb_service_ok = true;
            CloseServiceHandle(svc);
        }

        const wchar_t* kAppleServices[] = {
            L"Apple Mobile Device Service",
            L"AppleMobileDeviceService",
            L"usbaapl64",
            L"AppleKmdfFilter",
            L"AppleLowerFilter",
        };
        for (const wchar_t* asvc_name : kAppleServices) {
            SC_HANDLE asvc = OpenServiceW(scm, asvc_name, SERVICE_QUERY_STATUS);
            if (asvc) {
                h.apple_service_installed = true;
                CloseServiceHandle(asvc);
            }
        }
        CloseServiceHandle(scm);
    }
    if (h.apple_service_running) {
        h.apple_service_installed = true;
    }

    // 1. Non-intrusive iOS USB probe (Apple VID_05AC parent devices)
    HDEVINFO dev_info = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (dev_info != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA dev_data{};
        dev_data.cbSize = sizeof(dev_data);
        for (DWORD idx = 0; SetupDiEnumDeviceInfo(dev_info, idx, &dev_data); ++idx) {
            BYTE hwid_buf[2048] = {0};
            DWORD reg_type = 0, req_size = 0;
            if (!SetupDiGetDeviceRegistryPropertyW(
                    dev_info, &dev_data, SPDRP_HARDWAREID, &reg_type, hwid_buf, sizeof(hwid_buf), &req_size)) {
                continue;
            }
            auto hwids = ParseMultiSz(hwid_buf, req_size);
            bool is_apple_parent = false;
            for (const auto& id : hwids) {
                if (IsAppleIosParentHardwareId(WideToUtf8Str(id))) {
                    is_apple_parent = true;
                    break;
                }
            }
            if (!is_apple_parent) continue;

            wchar_t svc_buf[256] = {0};
            SetupDiGetDeviceRegistryPropertyW(
                dev_info, &dev_data, SPDRP_SERVICE, nullptr,
                reinterpret_cast<BYTE*>(svc_buf), sizeof(svc_buf) - sizeof(wchar_t), nullptr);
            h.ios_service_name = svc_buf;
            std::string svc_utf8 = WideToUtf8Str(h.ios_service_name);
            if (!svc_utf8.empty()) {
                h.apple_service_installed = true;
            }

            if (IsConflictingUsbFunctionDriver(svc_utf8)) {
                h.ios_usb = IosUsbState::PluggedZadigConflict;
                break;
            }

            ULONG dev_status = 0, dev_problem = 0;
            if (CM_Get_DevNode_Status(&dev_status, &dev_problem, dev_data.DevInst, 0) == CR_SUCCESS &&
                (dev_status & DN_HAS_PROBLEM) != 0) {
                h.ios_pnp_problem_code = dev_problem;
                h.ios_usb = IosUsbState::PluggedDriverProblem;
                break;
            }

            BYTE filt_buf[1024] = {0};
            DWORD filt_sz = 0;
            bool has_filter = false;
            if (SetupDiGetDeviceRegistryPropertyW(
                    dev_info, &dev_data, SPDRP_UPPERFILTERS, &reg_type, filt_buf, sizeof(filt_buf), &filt_sz)) {
                for (const auto& f : ParseMultiSz(filt_buf, filt_sz)) {
                    if (ToLowerWide(f) == L"libusb0") {
                        has_filter = true;
                        break;
                    }
                }
            }
            h.ios_usb = has_filter ? IosUsbState::PluggedReady : IosUsbState::PluggedNeedFilter;
            break;
        }
        SetupDiDestroyDeviceInfoList(dev_info);
    }

    // 2. Non-intrusive Android USB + optional ADB probe
    uint16_t android_bcd = 0;
    bool any_android = false;
    bool adb_iface = false;
    std::string android_hw_desc;
    uint32_t android_prob = 0;
    h.android_usb_speed = ProbeConnectedAndroidLinkSpeed(
        &android_bcd, &any_android, &adb_iface, &android_hw_desc, &android_prob);
    h.android_usb_present = any_android || adb_iface;
    h.android_adb_iface = adb_iface;
    h.android_pnp_problem_code = android_prob;
    if (!android_hw_desc.empty()) {
        h.android_device_desc = Utf8ToWide(android_hw_desc);
    }

    if (android_prob != 0) {
        h.android_usb = AndroidUsbState::PluggedHardwareFault;
    } else if (h.adb_runtime_ok && (force_adb_query || (allow_adb_query && (any_android || adb_iface)))) {
        std::vector<AdbDeviceEntry> devs;
        if (QueryConnectedAdbDevices(adb_exe, devs, nullptr, 1500U) && !devs.empty()) {
            const AdbDeviceEntry* chosen = &devs[0];
            for (const auto& d : devs) {
                if (!d.is_wireless && d.state == AdbDeviceState::Authorized) {
                    chosen = &d;
                    break;
                }
            }
            if (chosen->state != AdbDeviceState::Authorized) {
                for (const auto& d : devs) {
                    if (!d.is_wireless) {
                        chosen = &d;
                        break;
                    }
                }
            }
            h.android_usb_present = true;
            h.android_serial = Utf8ToWide(chosen->serial);
            if (!chosen->model.empty()) {
                h.android_device_desc = Utf8ToWide(chosen->model);
            }
            switch (chosen->state) {
                case AdbDeviceState::Authorized:
                    h.android_usb = AndroidUsbState::PluggedReady;
                    break;
                case AdbDeviceState::Unauthorized:
                    h.android_usb = AndroidUsbState::PluggedUnauthorized;
                    break;
                case AdbDeviceState::Offline:
                    h.android_usb = AndroidUsbState::PluggedOffline;
                    break;
                case AdbDeviceState::NoPermissions:
                    h.android_usb = AndroidUsbState::PluggedHardwareFault;
                    break;
                default:
                    h.android_usb = any_android ? AndroidUsbState::PluggedNoUsbDebug : AndroidUsbState::Unplugged;
                    break;
            }
        } else if (adb_iface) {
            h.android_usb = AndroidUsbState::PluggedOffline;
        } else if (any_android) {
            h.android_usb = AndroidUsbState::PluggedNoUsbDebug;
        }
    } else if (adb_iface) {
        h.android_usb = AndroidUsbState::PluggedReady;
    } else if (any_android) {
        h.android_usb = AndroidUsbState::PluggedNoUsbDebug;
    }

    return h;
}

std::wstring NormalizeLineEndingsCrlf(std::string_view utf8_text) {
    std::string norm;
    norm.reserve(utf8_text.size() + 64);
    for (size_t i = 0; i < utf8_text.size(); ++i) {
        char c = utf8_text[i];
        if (c == '\r') {
            norm.push_back('\r');
            norm.push_back('\n');
            if (i + 1 < utf8_text.size() && utf8_text[i + 1] == '\n') {
                ++i;
            }
        } else if (c == '\n') {
            norm.push_back('\r');
            norm.push_back('\n');
        } else {
            norm.push_back(c);
        }
    }
    return Utf8ToWide(norm);
}

std::wstring FormatBytesMb(uint64_t bytes) {
    wchar_t buf[64] = {0};
    double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    std::swprintf(buf, 64, L"%.2f MB", mb);
    return buf;
}

void OpenSafeGitHubWebUrl(HWND hwnd, const std::string& candidate_utf8) {
    const std::wstring fallback =
        L"https://github.com/" IOS_VCAM_GITHUB_OWNER_W L"/" IOS_VCAM_GITHUB_REPO_W L"/releases/latest";
    std::wstring wurl = Utf8ToWide(candidate_utf8);
    std::wstring low = ToLowerWide(wurl);
    if (low.rfind(L"https://github.com/", 0) != 0) {
        wurl = fallback;
    }
    ShellExecuteW(hwnd, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

class UpdateModalWindow {
public:
    UpdateModalWindow(
        HINSTANCE hinst,
        HWND parent,
        std::filesystem::path app_dir,
        const UpdateCheckResult& info,
        UINT dpi,
        AppLanguage lang,
        HFONT font_normal,
        HFONT font_bold,
        HFONT font_title,
        HFONT font_mono,
        HICON icon_small,
        std::function<void()> on_stop_capture)
        : hinst_(hinst),
          parent_(parent),
          app_dir_(std::move(app_dir)),
          info_(info),
          dpi_(dpi),
          lang_(lang),
          font_normal_(font_normal),
          font_bold_(font_bold),
          font_title_(font_title),
          font_mono_(font_mono),
          icon_small_(icon_small),
          on_stop_capture_(std::move(on_stop_capture)) {
        bool installed_mode = IsInstalledAppMode(app_dir_);
        if (installed_mode && !info_.latest.setup_exe.browser_download_url.empty()) {
            use_setup_exe_ = true;
            target_asset_ = info_.latest.setup_exe;
        } else if (!installed_mode && !info_.latest.portable_zip.browser_download_url.empty()) {
            use_setup_exe_ = false;
            target_asset_ = info_.latest.portable_zip;
        } else if (!info_.latest.setup_exe.browser_download_url.empty()) {
            use_setup_exe_ = true;
            target_asset_ = info_.latest.setup_exe;
        } else if (!info_.latest.portable_zip.browser_download_url.empty()) {
            use_setup_exe_ = false;
            target_asset_ = info_.latest.portable_zip;
        }
    }

    ~UpdateModalWindow() {
        cancel_flag_.store(true, std::memory_order_relaxed);
        if (dl_thread_.joinable()) {
            dl_thread_.join();
        }
        if (bg_brush_) DeleteObject(bg_brush_);
        if (input_brush_) DeleteObject(input_brush_);
    }

    bool RunModal() {
        if (!bg_brush_) bg_brush_ = CreateSolidBrush(StudioTheme::kBgCanvas);
        if (!input_brush_) input_brush_ = CreateSolidBrush(StudioTheme::kBgInput);
        static bool class_registered = false;
        const wchar_t* kClsName = L"TJCapUpdateModalWndClass";
        if (!class_registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &UpdateModalWindow::StaticDlgProc;
            wc.hInstance = hinst_;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = nullptr;
            wc.lpszClassName = kClsName;
            RegisterClassExW(&wc);
            class_registered = true;
        }

        int dlg_w = MulDiv(610, static_cast<int>(dpi_), 96);
        int dlg_h = MulDiv(470, static_cast<int>(dpi_), 96);

        RECT prc{};
        GetWindowRect(parent_, &prc);
        int pos_x = prc.left + ((prc.right - prc.left) - dlg_w) / 2;
        int pos_y = prc.top + ((prc.bottom - prc.top) - dlg_h) / 2;

        std::wstring title =
            std::wstring(LText(lang_, L"TJCap — 發現新版本 ", L"TJCap — Update Available ")) +
            Utf8ToWide(info_.latest.tag_name);
        EnableWindow(parent_, FALSE);

        dlg_hwnd_ = CreateWindowExW(
            WS_EX_DLGMODALFRAME,
            kClsName,
            title.c_str(),
            WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
            pos_x,
            pos_y,
            dlg_w,
            dlg_h,
            parent_,
            nullptr,
            hinst_,
            this);

        if (!dlg_hwnd_) {
            EnableWindow(parent_, TRUE);
            return false;
        }

        ApplyModernDarkWindowChrome(dlg_hwnd_);
        if (icon_small_) {
            SendMessageW(dlg_hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_small_));
        }

        ShowWindow(dlg_hwnd_, SW_SHOWNORMAL);
        UpdateWindow(dlg_hwnd_);

        MSG msg{};
        while (!modal_done_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (!IsDialogMessageW(dlg_hwnd_, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }

        if (dl_thread_.joinable()) {
            dl_thread_.join();
        }

        EnableWindow(parent_, TRUE);
        if (IsWindow(dlg_hwnd_)) {
            DestroyWindow(dlg_hwnd_);
            dlg_hwnd_ = nullptr;
        }
        SetForegroundWindow(parent_);
        return update_launched_;
    }

private:
    static constexpr int kIdDlgBtnDownload = 2001;
    static constexpr int kIdDlgBtnOpenWeb = 2002;
    static constexpr int kIdDlgBtnCancel = 2003;
    static constexpr int kIdDlgEditNotes = 2004;
    static constexpr int kIdDlgProgress = 2005;

    static constexpr UINT kWmDlgProgress = WM_APP + 10;
    static constexpr UINT kWmDlgFinished = WM_APP + 11;

    int S(int px) const {
        return MulDiv(px, static_cast<int>(dpi_), 96);
    }

    const wchar_t* T(const wchar_t* zh, const wchar_t* en) const {
        return LText(lang_, zh, en);
    }

    void BuildDialogControls() {
        RECT rc{};
        GetClientRect(dlg_hwnd_, &rc);
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        int pad = S(18);
        int inner_w = cw - pad * 2;

        std::wstring hdr = std::wstring(T(L"發現新版本：", L"New Release: ")) +
                           Utf8ToWide(info_.latest.title);
        HWND lbl_hdr = CreateWindowExW(
            0, L"STATIC", hdr.c_str(),
            WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS,
            pad, S(16), inner_w, S(26), dlg_hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_hdr, WM_SETFONT, reinterpret_cast<WPARAM>(font_title_), TRUE);

        std::wstring pkg_desc;
        if (!target_asset_.browser_download_url.empty()) {
            pkg_desc = std::wstring(use_setup_exe_
                                        ? T(L"安裝版升級 (", L"Installer Upgrade (")
                                        : T(L"便攜版更新 (", L"Portable Update (")) +
                       Utf8ToWide(target_asset_.name) + L", " + FormatBytesMb(target_asset_.size_bytes) +
                       (target_asset_.sha256_hex.empty() ? L")" : T(L", SHA-256 驗證)", L", SHA-256 verified)"));
        } else {
            pkg_desc = T(L"請開啟 GitHub Releases 網頁下載", L"Open GitHub Releases to download");
        }
        std::wstring sub = std::wstring(T(L"目前版本：v", L"Current: v")) + IOS_VCAM_VER_DISPLAY_WSTR +
                           T(L"  ->  最新版本：", L"  ->  Latest: ") +
                           Utf8ToWide(info_.latest.tag_name) + L"  |  " + pkg_desc;
        lbl_sub_ = CreateWindowExW(
            0, L"STATIC", sub.c_str(),
            WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS,
            pad, S(46), inner_w, S(22), dlg_hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_sub_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);

        HWND lbl_notes = CreateWindowExW(
            0, L"STATIC", T(L"更新內容 (Release Notes)", L"Release Notes"),
            WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE,
            pad, S(76), inner_w, S(20), dlg_hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_notes, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);

        int notes_top = S(102);
        int notes_h = std::max(S(110), ch - notes_top - S(122));
        notes_frame_rc_ = {pad, notes_top, pad + inner_w, notes_top + notes_h};
        int inset = S(6);
        edit_notes_ = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            notes_frame_rc_.left + inset, notes_frame_rc_.top + inset,
            inner_w - inset * 2, notes_h - inset * 2,
            dlg_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdDlgEditNotes)), hinst_, nullptr);
        SendMessageW(edit_notes_, WM_SETFONT, reinterpret_cast<WPARAM>(font_mono_), TRUE);
        std::wstring notes_w = info_.latest.body_markdown.empty()
                                   ? T(L"（無文字說明，請點擊「GitHub 發布頁」查看。）",
                                       L"(No release notes provided. Click 'GitHub Release' for details.)")
                                   : NormalizeLineEndingsCrlf(info_.latest.body_markdown);
        SetWindowTextW(edit_notes_, notes_w.c_str());

        int prog_y = ch - S(110);
        progress_bar_ = CreateWindowExW(
            0, PROGRESS_CLASSW, nullptr,
            WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
            pad, prog_y, inner_w, S(18),
            dlg_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdDlgProgress)), hinst_, nullptr);
        SendMessageW(progress_bar_, PBM_SETRANGE32, 0, 1000);
        SendMessageW(progress_bar_, PBM_SETPOS, 0, 0);

        lbl_status_ = CreateWindowExW(
            0, L"STATIC",
            T(L"點擊下方按鈕下載並安裝更新。",
              L"Click below to download, verify SHA-256, and install."),
            WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS,
            pad, prog_y + S(24), inner_w, S(20), dlg_hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_status_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);

        int btn_y = ch - S(54);
        int gap = S(10);
        int w_dl = (inner_w - gap * 2) * 46 / 100;
        int w_web = (inner_w - gap * 2) * 30 / 100;
        int w_can = inner_w - gap * 2 - w_dl - w_web;

        btn_download_ = CreateWindowExW(
            0, L"BUTTON", T(L"下載並安裝更新", L"Download & Install"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            pad, btn_y, w_dl, S(36),
            dlg_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdDlgBtnDownload)), hinst_, nullptr);
        SendMessageW(btn_download_, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);
        AttachModernButton(btn_download_, ModernBtnVariant::Primary);
        if (target_asset_.browser_download_url.empty()) {
            EnableWindow(btn_download_, FALSE);
        }

        btn_web_ = CreateWindowExW(
            0, L"BUTTON", T(L"GitHub 發布頁", L"GitHub Release"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            pad + w_dl + gap, btn_y, w_web, S(36),
            dlg_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdDlgBtnOpenWeb)), hinst_, nullptr);
        SendMessageW(btn_web_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(btn_web_, ModernBtnVariant::Secondary);

        btn_cancel_ = CreateWindowExW(
            0, L"BUTTON", T(L"稍後", L"Later"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            pad + w_dl + gap + w_web + gap, btn_y, w_can, S(36),
            dlg_hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdDlgBtnCancel)), hinst_, nullptr);
        SendMessageW(btn_cancel_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(btn_cancel_, ModernBtnVariant::Secondary);
    }

    void StartDownloadWorker() {
        if (downloading_ || target_asset_.browser_download_url.empty()) return;

        wchar_t tmp_buf[MAX_PATH * 2] = {0};
        DWORD n = GetTempPathW(MAX_PATH * 2 - 1, tmp_buf);
        std::filesystem::path tmp_dir = (n > 0) ? std::filesystem::path(tmp_buf) : app_dir_;
        tmp_dir /= L"TJCap_Update";
        std::filesystem::path safe_leaf = std::filesystem::path(Utf8ToWide(target_asset_.name)).filename();
        if (safe_leaf.empty()) safe_leaf = use_setup_exe_ ? L"TJCap-Update-Setup.exe" : L"TJCap-Update-Portable.zip";
        downloaded_file_ = tmp_dir / safe_leaf;

        downloading_ = true;
        cancel_flag_.store(false, std::memory_order_relaxed);
        EnableWindow(btn_download_, FALSE);
        SetWindowTextW(btn_cancel_, T(L"取消下載", L"Cancel"));
        SendMessageW(progress_bar_, PBM_SETPOS, 0, 0);
        SetWindowTextW(lbl_status_, T(L"連線至 GitHub Releases...", L"Connecting to GitHub Releases..."));

        if (dl_thread_.joinable()) {
            dl_thread_.join();
        }

        ReleaseAssetInfo asset_copy = target_asset_;
        std::filesystem::path dst_copy = downloaded_file_;
        HWND target_hwnd = dlg_hwnd_;
        AppLanguage cur_lang = lang_;

        dl_thread_ = std::thread([this, asset_copy, dst_copy, target_hwnd, cur_lang]() {
            std::string err;
            uint64_t last_ui_tick = 0;
            bool ok = DownloadReleaseAssetHttps(
                asset_copy,
                dst_copy,
                &cancel_flag_,
                [&](uint64_t done, uint64_t total) {
                    uint64_t now = GetTickCount64();
                    if (done < total && now - last_ui_tick < 60) return;
                    last_ui_tick = now;

                    int permille = (total > 0)
                                       ? static_cast<int>(std::min<uint64_t>(1000ULL, (done * 1000ULL) / total))
                                       : 0;
                    std::wstring msg;
                    if (total > 0) {
                        int pct = permille / 10;
                        msg = std::wstring(LText(cur_lang, L"正在下載更新包... ", L"Downloading update... ")) +
                              std::to_wstring(pct) + L"% (" +
                              FormatBytesMb(done) + L" / " + FormatBytesMb(total) + L")";
                    } else {
                        msg = std::wstring(LText(cur_lang, L"正在下載更新包... 已接收 ", L"Downloading update... Received ")) +
                              FormatBytesMb(done);
                    }
                    auto* heap_msg = new std::wstring(std::move(msg));
                    if (!PostMessageW(
                            target_hwnd,
                            kWmDlgProgress,
                            static_cast<WPARAM>(permille),
                            reinterpret_cast<LPARAM>(heap_msg))) {
                        delete heap_msg;
                    }
                },
                &err);

            auto* heap_err = new std::wstring(Utf8ToWide(err));
            if (!PostMessageW(
                    target_hwnd,
                    kWmDlgFinished,
                    ok ? 1 : 0,
                    reinterpret_cast<LPARAM>(heap_err))) {
                delete heap_err;
            }
        });
    }

    void RequestCloseOrCancel() {
        if (downloading_) {
            cancel_flag_.store(true, std::memory_order_relaxed);
            close_after_cancel_ = true;
            EnableWindow(btn_cancel_, FALSE);
            SetWindowTextW(lbl_status_, T(L"正在取消下載，請稍候...", L"Cancelling download, please wait..."));
        } else {
            modal_done_ = true;
        }
    }

    static LRESULT CALLBACK StaticDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        UpdateModalWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<UpdateModalWindow*>(cs->lpCreateParams);
            self->dlg_hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<UpdateModalWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->DlgProc(msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT DlgProc(UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
            case WM_CREATE:
                BuildDialogControls();
                return 0;

            case WM_ERASEBKGND: {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                RECT rc{};
                GetClientRect(dlg_hwnd_, &rc);
                FillRect(hdc, &rc, bg_brush_);
                return 1;
            }

            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(dlg_hwnd_, &ps);
                DrawRoundedRectGdi(hdc, notes_frame_rc_, S(8), StudioTheme::kBgInput, StudioTheme::kBorderSubtle, 1);
                EndPaint(dlg_hwnd_, &ps);
                return 0;
            }

            case WM_DRAWITEM: {
                auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
                if (dis && dis->CtlType == ODT_BUTTON) {
                    DrawModernOwnerButton(dis, StudioTheme::kBgCanvas, dpi_);
                    return TRUE;
                }
                break;
            }

            case WM_CTLCOLORSTATIC: {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                HWND ctrl = reinterpret_cast<HWND>(lParam);
                if (ctrl == edit_notes_) {
                    SetTextColor(hdc, StudioTheme::kTextLog);
                    SetBkColor(hdc, StudioTheme::kBgInput);
                    return reinterpret_cast<LRESULT>(input_brush_);
                }
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, (ctrl == lbl_sub_ || ctrl == lbl_status_) ? StudioTheme::kTextSecondary
                                                                            : StudioTheme::kTextPrimary);
                return reinterpret_cast<LRESULT>(bg_brush_);
            }

            case WM_COMMAND: {
                int id = LOWORD(wParam);
                int code = HIWORD(wParam);
                if (code == BN_CLICKED) {
                    if (id == kIdDlgBtnDownload) {
                        StartDownloadWorker();
                        return 0;
                    }
                    if (id == kIdDlgBtnOpenWeb) {
                        OpenSafeGitHubWebUrl(dlg_hwnd_, info_.latest.html_url);
                        return 0;
                    }
                    if (id == kIdDlgBtnCancel || id == IDCANCEL) {
                        RequestCloseOrCancel();
                        return 0;
                    }
                }
                break;
            }

            case kWmDlgProgress: {
                auto* str = reinterpret_cast<std::wstring*>(lParam);
                SendMessageW(progress_bar_, PBM_SETPOS, wParam, 0);
                if (str) {
                    SetWindowTextW(lbl_status_, str->c_str());
                    delete str;
                }
                return 0;
            }

            case kWmDlgFinished: {
                auto* err_str = reinterpret_cast<std::wstring*>(lParam);
                std::wstring err_msg = err_str ? *err_str : L"";
                delete err_str;

                if (dl_thread_.joinable()) {
                    dl_thread_.join();
                }
                downloading_ = false;

                if (close_after_cancel_) {
                    modal_done_ = true;
                    return 0;
                }

                if (wParam == 1) {
                    SendMessageW(progress_bar_, PBM_SETPOS, 1000, 0);
                    SetWindowTextW(
                        lbl_status_,
                        T(L"下載與 SHA-256 驗證完成，正在啟動更新程序...",
                          L"Download & SHA-256 verified. Launching updater..."));
                    UpdateWindow(dlg_hwnd_);

                    if (on_stop_capture_) {
                        on_stop_capture_();
                    }

                    std::string launch_err;
                    bool launched = use_setup_exe_
                                        ? LaunchInstallerUpdate(downloaded_file_, dlg_hwnd_, &launch_err)
                                        : LaunchPortableZipSelfUpdate(
                                              downloaded_file_, app_dir_, GetCurrentProcessId(), &launch_err);
                    if (launched) {
                        update_launched_ = true;
                        modal_done_ = true;
                        return 0;
                    }

                    std::wstring w_lerr = Utf8ToWide(launch_err);
                    SetWindowTextW(lbl_status_, w_lerr.c_str());
                    EnableWindow(btn_download_, TRUE);
                    EnableWindow(btn_cancel_, TRUE);
                    SetWindowTextW(btn_cancel_, T(L"關閉", L"Close"));
                } else {
                    std::wstring fail_txt = err_msg.empty() ? T(L"下載失敗", L"Download failed") : err_msg;
                    SetWindowTextW(lbl_status_, fail_txt.c_str());
                    EnableWindow(btn_download_, TRUE);
                    EnableWindow(btn_cancel_, TRUE);
                    SetWindowTextW(btn_cancel_, T(L"關閉", L"Close"));
                    if (!cancel_flag_.load(std::memory_order_relaxed)) {
                        MessageBoxW(
                            dlg_hwnd_,
                            fail_txt.c_str(),
                            T(L"下載更新失敗", L"Update Download Failed"),
                            MB_ICONWARNING | MB_OK);
                    }
                }
                return 0;
            }

            case WM_CLOSE:
                RequestCloseOrCancel();
                return 0;
        }
        return DefWindowProcW(hwnd_or_dlg(), msg, wParam, lParam);
    }

    HWND hwnd_or_dlg() const { return dlg_hwnd_; }

    HINSTANCE hinst_ = nullptr;
    HWND parent_ = nullptr;
    HWND dlg_hwnd_ = nullptr;
    std::filesystem::path app_dir_;
    UpdateCheckResult info_;
    UINT dpi_ = 96;
    AppLanguage lang_ = AppLanguage::ZhTW;

    HFONT font_normal_ = nullptr;
    HFONT font_bold_ = nullptr;
    HFONT font_title_ = nullptr;
    HFONT font_mono_ = nullptr;
    HICON icon_small_ = nullptr;
    HBRUSH bg_brush_ = nullptr;
    HBRUSH input_brush_ = nullptr;
    std::function<void()> on_stop_capture_;

    bool use_setup_exe_ = true;
    ReleaseAssetInfo target_asset_;
    std::filesystem::path downloaded_file_;

    RECT notes_frame_rc_{};
    HWND lbl_sub_ = nullptr;
    HWND edit_notes_ = nullptr;
    HWND progress_bar_ = nullptr;
    HWND lbl_status_ = nullptr;
    HWND btn_download_ = nullptr;
    HWND btn_web_ = nullptr;
    HWND btn_cancel_ = nullptr;

    std::atomic<bool> cancel_flag_{false};
    bool downloading_ = false;
    bool close_after_cancel_ = false;
    bool modal_done_ = false;
    bool update_launched_ = false;
    std::thread dl_thread_;
};

std::string MaskPnpInstanceTailUtf8(const std::string& inst_id) {
    size_t slash = inst_id.rfind('\\');
    if (slash == std::string::npos || slash + 1 >= inst_id.size()) {
        return inst_id;
    }
    std::string tail = inst_id.substr(slash + 1);
    bool all_alnum_dash = (tail.size() >= 16);
    for (char c : tail) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_') {
            all_alnum_dash = false;
            break;
        }
    }
    if (all_alnum_dash && tail.find('&') == std::string::npos) {
        return inst_id.substr(0, slash + 1) + tail.substr(0, 4) + "****-REDACTED";
    }
    return inst_id;
}

std::string QueryBinaryFileVersionSummary(const std::filesystem::path& file_path) {
    std::error_code ec;
    if (!std::filesystem::exists(file_path, ec)) {
        return "MISSING";
    }
    uint64_t fsz = std::filesystem::file_size(file_path, ec);
    std::string ver_str = "no-ver";
    DWORD handle = 0;
    DWORD visz = GetFileVersionInfoSizeW(file_path.c_str(), &handle);
    if (visz > 0) {
        std::vector<BYTE> vbuf(visz);
        if (GetFileVersionInfoW(file_path.c_str(), 0, visz, vbuf.data())) {
            VS_FIXEDFILEINFO* ffi = nullptr;
            UINT flen = 0;
            if (VerQueryValueW(vbuf.data(), L"\\", reinterpret_cast<LPVOID*>(&ffi), &flen) && ffi &&
                flen >= sizeof(VS_FIXEDFILEINFO)) {
                char vb[64] = {0};
                std::snprintf(
                    vb,
                    sizeof(vb),
                    "%u.%u.%u.%u",
                    static_cast<unsigned>(HIWORD(ffi->dwFileVersionMS)),
                    static_cast<unsigned>(LOWORD(ffi->dwFileVersionMS)),
                    static_cast<unsigned>(HIWORD(ffi->dwFileVersionLS)),
                    static_cast<unsigned>(LOWORD(ffi->dwFileVersionLS)));
                ver_str = vb;
            }
        }
    }
    char out[128] = {0};
    std::snprintf(
        out, sizeof(out), "present (%llu B, ver=%s)", static_cast<unsigned long long>(fsz), ver_str.c_str());
    return std::string(out);
}

std::string QueryRegistryStringValueUtf8(HKEY hKey, const wchar_t* value_name) {
    wchar_t buf[512] = {0};
    DWORD cb = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    if (RegQueryValueExW(hKey, value_name, nullptr, &type, reinterpret_cast<BYTE*>(buf), &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        return WideToUtf8Str(buf);
    }
    return {};
}

std::string FormatScmServiceState(SC_HANDLE scm, const wchar_t* svc_name) {
    SC_HANDLE svc = OpenServiceW(scm, svc_name, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
    if (!svc) {
        DWORD err = GetLastError();
        if (err == ERROR_SERVICE_DOES_NOT_EXIST) {
            return "NOT_INSTALLED";
        }
        return "OPEN_ERR(" + std::to_string(err) + ")";
    }
    std::string state_str = "UNKNOWN";
    SERVICE_STATUS ss{};
    if (QueryServiceStatus(svc, &ss)) {
        switch (ss.dwCurrentState) {
            case SERVICE_STOPPED: state_str = "STOPPED"; break;
            case SERVICE_START_PENDING: state_str = "START_PENDING"; break;
            case SERVICE_STOP_PENDING: state_str = "STOP_PENDING"; break;
            case SERVICE_RUNNING: state_str = "RUNNING"; break;
            case SERVICE_PAUSED: state_str = "PAUSED"; break;
            default: state_str = "STATE_" + std::to_string(ss.dwCurrentState); break;
        }
    }
    std::string start_str = "?";
    DWORD needed = 0;
    QueryServiceConfigW(svc, nullptr, 0, &needed);
    if (needed > 0) {
        std::vector<BYTE> cfg_buf(needed);
        auto* cfg = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(cfg_buf.data());
        if (QueryServiceConfigW(svc, cfg, needed, &needed)) {
            switch (cfg->dwStartType) {
                case SERVICE_BOOT_START: start_str = "BOOT"; break;
                case SERVICE_SYSTEM_START: start_str = "SYSTEM"; break;
                case SERVICE_AUTO_START: start_str = "AUTO"; break;
                case SERVICE_DEMAND_START: start_str = "MANUAL"; break;
                case SERVICE_DISABLED: start_str = "DISABLED"; break;
                default: start_str = std::to_string(cfg->dwStartType); break;
            }
        }
    }
    CloseServiceHandle(svc);
    return state_str + " (start=" + start_str + ")";
}

std::string BuildAppleUsbPnpXrayReport(
    const std::filesystem::path& app_dir,
    bool host_running,
    AppLanguage lang) {
    const bool en = (lang == AppLanguage::EnUS);
    std::string out;
    out.reserve(4096);

    if (host_running) {
        out += en ? "- [INFO] Capture host is currently running; skipped opening raw USB handles to avoid interfering with live stream.\n"
                  : "- [INFO] 擷取主程序執行中，已略過主動開啟 USB Handle 以免干擾傳輸（僅讀取唯讀 PnP 與服務狀態）。\n";
    }

    // A. Enumerate all present VID_05AC USB PnP nodes (parent + MI_xx child interfaces)
    int apple_node_count = 0;
    HDEVINFO dev_info = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (dev_info != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA dev_data{};
        dev_data.cbSize = sizeof(dev_data);
        for (DWORD idx = 0; SetupDiEnumDeviceInfo(dev_info, idx, &dev_data); ++idx) {
            wchar_t inst_buf[512] = {0};
            SetupDiGetDeviceInstanceIdW(dev_info, &dev_data, inst_buf, 511, nullptr);
            std::wstring inst_w(inst_buf);

            BYTE hwid_buf[2048] = {0};
            DWORD reg_type = 0, req_size = 0;
            std::vector<std::wstring> hwids;
            if (SetupDiGetDeviceRegistryPropertyW(
                    dev_info, &dev_data, SPDRP_HARDWAREID, &reg_type, hwid_buf, sizeof(hwid_buf), &req_size)) {
                hwids = ParseMultiSz(hwid_buf, req_size);
            }

            bool is_apple = (ToLowerWide(inst_w).find(L"vid_05ac") != std::wstring::npos);
            if (!is_apple) {
                for (const auto& id : hwids) {
                    if (ToLowerWide(id).find(L"vid_05ac") != std::wstring::npos) {
                        is_apple = true;
                        break;
                    }
                }
            }
            if (!is_apple) {
                continue;
            }

            ++apple_node_count;
            wchar_t name_buf[256] = {0};
            if (!SetupDiGetDeviceRegistryPropertyW(
                    dev_info, &dev_data, SPDRP_FRIENDLYNAME, nullptr,
                    reinterpret_cast<BYTE*>(name_buf), sizeof(name_buf) - sizeof(wchar_t), nullptr) ||
                name_buf[0] == L'\0') {
                SetupDiGetDeviceRegistryPropertyW(
                    dev_info, &dev_data, SPDRP_DEVICEDESC, nullptr,
                    reinterpret_cast<BYTE*>(name_buf), sizeof(name_buf) - sizeof(wchar_t), nullptr);
            }
            wchar_t svc_buf[128] = {0};
            SetupDiGetDeviceRegistryPropertyW(
                dev_info, &dev_data, SPDRP_SERVICE, nullptr,
                reinterpret_cast<BYTE*>(svc_buf), sizeof(svc_buf) - sizeof(wchar_t), nullptr);

            auto read_filter_list = [&](DWORD prop) -> std::string {
                BYTE fbuf[1024] = {0};
                DWORD fsz = 0, ft = 0;
                if (!SetupDiGetDeviceRegistryPropertyW(dev_info, &dev_data, prop, &ft, fbuf, sizeof(fbuf), &fsz)) {
                    return "none";
                }
                auto items = ParseMultiSz(fbuf, fsz);
                if (items.empty()) return "none";
                std::string joined;
                for (size_t i = 0; i < items.size(); ++i) {
                    if (i > 0) joined += ",";
                    joined += WideToUtf8Str(items[i]);
                }
                return joined;
            };
            std::string upper_f = read_filter_list(SPDRP_UPPERFILTERS);
            std::string lower_f = read_filter_list(SPDRP_LOWERFILTERS);

            ULONG cm_status = 0, cm_problem = 0;
            CONFIGRET cm_rc = CM_Get_DevNode_Status(&cm_status, &cm_problem, dev_data.DevInst, 0);

            std::string parent_id = "n/a";
            DEVINST parent_inst = 0;
            if (CM_Get_Parent(&parent_inst, dev_data.DevInst, 0) == CR_SUCCESS) {
                wchar_t pbuf[512] = {0};
                if (CM_Get_Device_IDW(parent_inst, pbuf, 511, 0) == CR_SUCCESS) {
                    parent_id = MaskPnpInstanceTailUtf8(WideToUtf8Str(pbuf));
                }
            }

            std::string drv_ver, drv_date, drv_inf, drv_prov;
            HKEY drv_key = SetupDiOpenDevRegKey(dev_info, &dev_data, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
            if (drv_key != INVALID_HANDLE_VALUE) {
                drv_ver = QueryRegistryStringValueUtf8(drv_key, L"DriverVersion");
                drv_date = QueryRegistryStringValueUtf8(drv_key, L"DriverDate");
                drv_inf = QueryRegistryStringValueUtf8(drv_key, L"InfPath");
                drv_prov = QueryRegistryStringValueUtf8(drv_key, L"ProviderName");
                RegCloseKey(drv_key);
            }

            char hdr[160] = {0};
            std::snprintf(hdr, sizeof(hdr), "- Node #%d: %s\n", apple_node_count,
                          name_buf[0] ? WideToUtf8Str(name_buf).c_str() : "(unnamed Apple USB node)");
            out += hdr;
            out += "    Instance : " + MaskPnpInstanceTailUtf8(WideToUtf8Str(inst_w)) + "\n";
            if (!hwids.empty()) {
                out += "    HWID     : " + WideToUtf8Str(hwids[0]);
                if (hwids.size() > 1) {
                    out += " | " + WideToUtf8Str(hwids[1]);
                }
                out += "\n";
            }
            char stline[160] = {0};
            if (cm_rc == CR_SUCCESS) {
                std::snprintf(stline, sizeof(stline), "Status=0x%08lX Problem=%lu", cm_status, cm_problem);
            } else {
                std::snprintf(stline, sizeof(stline), "CM_Err=%lu", static_cast<unsigned long>(cm_rc));
            }
            out += "    Stack    : Service=" + (svc_buf[0] ? WideToUtf8Str(svc_buf) : std::string("(none)")) +
                   " | UpperFilters=[" + upper_f + "] | LowerFilters=[" + lower_f + "] | " + stline + "\n";
            if (!drv_ver.empty() || !drv_inf.empty()) {
                out += "    Driver   : ver=" + (drv_ver.empty() ? "?" : drv_ver) +
                       " date=" + (drv_date.empty() ? "?" : drv_date) +
                       " inf=" + (drv_inf.empty() ? "?" : drv_inf) +
                       " provider=" + (drv_prov.empty() ? "?" : drv_prov) + "\n";
            }
            out += "    Parent   : " + parent_id + "\n";
        }
        SetupDiDestroyDeviceInfoList(dev_info);
    }
    if (apple_node_count == 0) {
        out += en ? "- Present Apple USB (VID_05AC) PnP nodes: 0 (no iPhone/iPad currently enumerated by Windows)\n"
                  : "- 目前 Windows 已列舉的 Apple USB (VID_05AC) 裝置節點：0 個（未連接或正處於重列舉間隙）\n";
    }

    // B. Kernel & user-mode USB/Apple service status
    out += en ? "- Windows USB / Apple Services:\n" : "- Windows 相關驅動與系統服務狀態：\n";
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, GENERIC_READ);
    if (scm) {
        const wchar_t* kSvcList[] = {
            L"libusb0",
            L"usbaapl64",
            L"Apple Mobile Device Service",
            L"AppleMobileDeviceService",
            L"AppleKmdfFilter",
            L"AppleLowerFilter",
        };
        for (const wchar_t* sname : kSvcList) {
            out += "    " + WideToUtf8Str(sname) + " : " + FormatScmServiceState(scm, sname) + "\n";
        }
        CloseServiceHandle(scm);
    } else {
        out += "    (OpenSCManager failed err=" + std::to_string(GetLastError()) + ")\n";
    }

    // C. Key USB driver & DLL binary inventory
    wchar_t sys_dir_buf[MAX_PATH] = {0};
    std::filesystem::path sys_dir;
    if (GetSystemDirectoryW(sys_dir_buf, MAX_PATH) > 0) {
        sys_dir = sys_dir_buf;
    }
    out += en ? "- Key USB Driver & DLL Binaries:\n" : "- 核心 USB 驅動與 DLL 版本檢查：\n";
    if (!sys_dir.empty()) {
        out += "    System32\\drivers\\libusb0.sys   : " +
               QueryBinaryFileVersionSummary(sys_dir / L"drivers" / L"libusb0.sys") + "\n";
        out += "    System32\\libusb0.dll           : " +
               QueryBinaryFileVersionSummary(sys_dir / L"libusb0.dll") + "\n";
        out += "    System32\\drivers\\usbaapl64.sys : " +
               QueryBinaryFileVersionSummary(sys_dir / L"drivers" / L"usbaapl64.sys") + "\n";
    }
    out += "    AppDir\\drivers\\libusb0.sys     : " +
           QueryBinaryFileVersionSummary(app_dir / L"drivers" / L"libusb0.sys") + "\n";
    out += "    AppDir\\libusb-1.0.dll          : " +
           QueryBinaryFileVersionSummary(app_dir / L"libusb-1.0.dll") + "\n";

    // D. Pairing record store counts (count only, no UDIDs or key material)
    auto count_dir_files = [](const std::filesystem::path& dir, int& total_files, bool& has_buid) {
        total_files = 0;
        has_buid = false;
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
            return false;
        }
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec)) {
                ++total_files;
                std::wstring fn = ToLowerWide(entry.path().filename().wstring());
                if (fn.find(L"systembuid") != std::wstring::npos || fn.find(L"buid") != std::wstring::npos) {
                    has_buid = true;
                }
            }
        }
        return true;
    };

    wchar_t env_buf[MAX_PATH] = {0};
    int tjcap_files = 0, apple_files = 0;
    bool tjcap_buid = false, apple_buid = false;
    bool tjcap_dir_ok = false, apple_dir_ok = false;
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", env_buf, MAX_PATH) > 0) {
        tjcap_dir_ok = count_dir_files(
            std::filesystem::path(env_buf) / L"TJCapForiOS" / L"Pairing", tjcap_files, tjcap_buid);
    }
    if (GetEnvironmentVariableW(L"ProgramData", env_buf, MAX_PATH) > 0) {
        apple_dir_ok = count_dir_files(
            std::filesystem::path(env_buf) / L"Apple" / L"Lockdown", apple_files, apple_buid);
    }
    out += en ? "- Pairing Record Stores (counts only, UDIDs omitted):\n"
              : "- 本機配對紀錄庫狀態（僅統計筆數，不含裝置序號與私鑰）：\n";
    out += "    TJCapForiOS\\Pairing : " +
           (tjcap_dir_ok ? (std::to_string(tjcap_files) + " file(s), SystemBUID=" + (tjcap_buid ? "yes" : "no"))
                         : std::string("directory not created yet")) + "\n";
    out += "    Apple\\Lockdown      : " +
           (apple_dir_ok ? (std::to_string(apple_files) + " file(s)") : std::string("not present")) + "\n";

    return out;
}

class DiagnosticsModalWindow {
public:
    DiagnosticsModalWindow(
        HINSTANCE hinst,
        HWND parent,
        std::filesystem::path app_dir,
        UINT dpi,
        AppLanguage lang,
        HFONT font_normal,
        HFONT font_bold,
        HFONT font_title,
        HFONT font_mono,
        HICON icon_small,
        DevicePlatformMode platform_mode,
        UsbLinkSpeed ios_usb_speed,
        UsbLinkSpeed android_usb_speed,
        const StreamHealthSnapshot& telem,
        std::vector<DiagEventRecord> faults,
        std::wstring raw_log_text,
        std::wstring session_trace_text,
        bool host_running,
        std::function<SystemHealth()> query_health,
        std::function<bool()> on_repair_driver,
        std::function<void()> on_clear_faults)
        : hinst_(hinst),
          parent_(parent),
          app_dir_(std::move(app_dir)),
          dpi_(dpi),
          lang_(lang),
          font_normal_(font_normal),
          font_bold_(font_bold),
          font_title_(font_title),
          font_mono_(font_mono),
          icon_small_(icon_small),
          platform_mode_(platform_mode),
          ios_usb_speed_(ios_usb_speed),
          android_usb_speed_(android_usb_speed),
          telem_(telem),
          faults_(std::move(faults)),
          raw_log_text_(std::move(raw_log_text)),
          session_trace_text_(std::move(session_trace_text)),
          host_running_(host_running),
          query_health_(std::move(query_health)),
          on_repair_driver_(std::move(on_repair_driver)),
          on_clear_faults_(std::move(on_clear_faults)) {}

    ~DiagnosticsModalWindow() {
        if (bg_brush_) DeleteObject(bg_brush_);
        if (input_brush_) DeleteObject(input_brush_);
    }

    void RunModal() {
        if (!bg_brush_) bg_brush_ = CreateSolidBrush(StudioTheme::kBgCanvas);
        if (!input_brush_) input_brush_ = CreateSolidBrush(StudioTheme::kBgInput);
        const wchar_t* kClassName = L"TJCapDiagnosticsModalWndClass";
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.style = CS_HREDRAW | CS_VREDRAW;
            wc.lpfnWndProc = &DiagnosticsModalWindow::StaticWndProc;
            wc.hInstance = hinst_;
            wc.hIcon = icon_small_ ? icon_small_ : LoadIconW(nullptr, IDI_APPLICATION);
            wc.hIconSm = wc.hIcon;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = nullptr;
            wc.lpszClassName = kClassName;
            RegisterClassExW(&wc);
            registered = true;
        }

        int win_w = MulDiv(810, static_cast<int>(dpi_), 96);
        int win_h = MulDiv(600, static_cast<int>(dpi_), 96);

        RECT prc{};
        GetWindowRect(parent_, &prc);
        int pos_x = prc.left + ((prc.right - prc.left) - win_w) / 2;
        int pos_y = prc.top + ((prc.bottom - prc.top) - win_h) / 2;

        EnableWindow(parent_, FALSE);

        hwnd_ = CreateWindowExW(
            WS_EX_DLGMODALFRAME,
            kClassName,
            T(L"TJCap — 系統診斷",
              L"TJCap — Diagnostics"),
            WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
            pos_x,
            pos_y,
            win_w,
            win_h,
            parent_,
            nullptr,
            hinst_,
            this);

        if (!hwnd_) {
            EnableWindow(parent_, TRUE);
            return;
        }

        ApplyModernDarkWindowChrome(hwnd_);
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        UpdateWindow(hwnd_);

        MSG msg{};
        while (!modal_done_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (!IsDialogMessageW(hwnd_, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (msg.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(msg.wParam));
        }

        EnableWindow(parent_, TRUE);
        SetForegroundWindow(parent_);
    }

private:
    static constexpr int kBtnRepair = 4001;
    static constexpr int kBtnCopy = 4002;
    static constexpr int kBtnSaveTxt = 4003;
    static constexpr int kBtnGitHubIssue = 4004;
    static constexpr int kBtnClose = 4005;

    int S(int px) const { return MulDiv(px, static_cast<int>(dpi_), 96); }
    const wchar_t* T(const wchar_t* zh, const wchar_t* en) const { return LText(lang_, zh, en); }
    const char* Tu(const char* zh, const char* en) const { return LTextUtf8(lang_, zh, en); }

    void RebuildReportAndRefreshUi() {
        const bool en = (lang_ == AppLanguage::EnUS);
        SystemHealth h = query_health_ ? query_health_() : ProbeSystemHealth(app_dir_, true, true);
        primary_code_ = DiagCode::None;

        std::vector<DiagCode> active_codes;
        auto push_unique_code = [&](DiagCode c) {
            if (c == DiagCode::None) return;
            if (std::find(active_codes.begin(), active_codes.end(), c) == active_codes.end()) {
                active_codes.push_back(c);
            }
            if (primary_code_ == DiagCode::None) {
                primary_code_ = c;
            }
        };

        if (!h.missing_core_files.empty()) push_unique_code(DiagCode::E101_MissingCoreFiles);
        if (platform_mode_ == DevicePlatformMode::Android && !h.missing_android_files.empty()) {
            push_unique_code(DiagCode::E101_MissingCoreFiles);
        }
        if (!h.mf_h264_ok) push_unique_code(DiagCode::E103_MissingMediaFoundation);
        if (h.dshow != DshowRegState::Ready) push_unique_code(DiagCode::E104_DshowNotRegistered);

        if (platform_mode_ == DevicePlatformMode::Ios) {
            if (h.ios_usb == IosUsbState::PluggedZadigConflict) {
                push_unique_code(DiagCode::E201_ZadigDriverConflict);
            } else if (h.ios_usb == IosUsbState::PluggedDriverProblem) {
                push_unique_code(DiagCode::E205_UsbDriverBlockedOrCodeError);
            } else if (h.ios_usb == IosUsbState::PluggedNeedFilter) {
                push_unique_code(DiagCode::E202_UpperFilterMissing);
            }
        } else {
            if (h.android_usb == AndroidUsbState::PluggedHardwareFault) {
                push_unique_code(DiagCode::E205_UsbDriverBlockedOrCodeError);
            } else if (h.android_usb == AndroidUsbState::PluggedNoUsbDebug) {
                push_unique_code(DiagCode::E206_AndroidUsbDebugMissing);
            } else if (h.android_usb == AndroidUsbState::PluggedUnauthorized) {
                push_unique_code(DiagCode::E305_AndroidUsbDebugUnauthorized);
            } else if (h.android_usb == AndroidUsbState::PluggedOffline) {
                push_unique_code(DiagCode::E209_AndroidDeviceOffline);
            }
        }

        for (auto it = faults_.rbegin(); it != faults_.rend(); ++it) {
            push_unique_code(it->code);
        }

        std::string raw_log_u8 = WideToUtf8Str(raw_log_text_);
        std::string trace_src_u8 = WideToUtf8Str(session_trace_text_);
        if (trace_src_u8.empty()) {
            trace_src_u8 = raw_log_u8;
        }
        PipelineTraceAnalysis pipeline_trace = AnalyzeLogIntoPipelineTrace(trace_src_u8);

        if (lbl_headline_) {
            if (active_codes.empty() && pipeline_trace.failed_stage == 0) {
                SetWindowTextW(
                    lbl_headline_,
                    T(L"● 11 項系統與雙平台 USB 環境檢查通過（未偵測到錯誤碼）",
                      L"● All 11 system & dual-platform USB checks passed (no error codes)"));
            } else {
                std::wstring head;
                if (!active_codes.empty()) {
                    const auto& pspec = LookupDiagSpec(primary_code_, lang_);
                    head =
                        std::wstring(T(L"● 偵測到 ", L"● Detected ")) +
                        std::to_wstring(active_codes.size()) +
                        T(L" 項異常｜主要代碼：", L" issue(s) | Primary: ") +
                        Utf8ToWide(pspec.code_str) + L" (" + Utf8ToWide(pspec.title_utf8) + L")";
                } else {
                    head = T(L"● 擷取管線階段異常", L"● Capture pipeline stage failure");
                }
                if (pipeline_trace.failed_stage > 0) {
                    wchar_t sbuf[32] = {0};
                    std::swprintf(sbuf, 32, L" [S%02d]", pipeline_trace.failed_stage);
                    head += sbuf;
                }
                SetWindowTextW(lbl_headline_, head.c_str());
            }
        }

        // Synthesize full UTF-8 diagnostic report, then redact sensitive user paths & UDIDs/serials
        std::string rpt;
        rpt.reserve(32768);
        rpt += "======================================================================\n";
        rpt += std::string("  TJCap v" IOS_VCAM_VER_DISPLAY_STR) +
               Tu(" — 系統深度診斷報告 (X-Ray)", " — Deep Diagnostic Report (X-Ray)") +
               " (" + (platform_mode_ == DevicePlatformMode::Android ? "Android" : "iOS") + ")\n";
        rpt += "======================================================================\n\n";

        rpt += Tu("[1. 系統與雙平台 USB 環境檢查]\n",
                  "[1. System & Dual-Platform USB Environment Check]\n");
        rpt += std::string(Tu("1. 作業系統      : ", "1. Operating System : ")) +
               (h.os_version_desc.empty() ? "Windows x64" : WideToUtf8Str(h.os_version_desc)) + "\n";
        rpt += std::string(Tu("2. 硬體摘要      : ", "2. Hardware         : ")) +
               WideToUtf8Str(h.hw_summary_desc) + "\n";
        if (h.missing_core_files.empty()) {
            rpt += Tu("3. 核心檔案      : [PASS] 執行檔、DLL 與驅動檔案完整\n",
                      "3. Core Files       : [PASS] All binaries, DLLs & driver files present\n");
        } else {
            rpt += Tu("3. 核心檔案      : [FAIL] 缺少檔案: ", "3. Core Files       : [FAIL] Missing: ");
            for (size_t i = 0; i < h.missing_core_files.size(); ++i) {
                if (i > 0) rpt += ", ";
                rpt += WideToUtf8Str(h.missing_core_files[i]);
            }
            rpt += " (TJCAP-E101)\n";
        }
        rpt += std::string(Tu("4. H.264 解碼器  : ", "4. H.264 Decoder    : ")) +
               (h.mf_h264_ok
                    ? Tu("[PASS] Media Foundation (mfplat / msmpeg2vdec) 正常\n",
                         "[PASS] Media Foundation (mfplat / msmpeg2vdec) available\n")
                    : Tu("[FAIL] 缺少 Media Feature Pack H.264 元件 (TJCAP-E103)\n",
                         "[FAIL] Missing Media Feature Pack H.264 decoder (TJCAP-E103)\n"));
        if (h.apple_service_running) {
            rpt += Tu("5. iOS 配對引擎  : [PASS] Apple 服務執行中（共存模式）\n",
                      "5. iOS Pairing      : [PASS] Apple service running (coexistence mode)\n");
        } else {
            rpt += Tu("5. iOS 配對引擎  : [PASS] 內建免 iTunes 配對引擎待命 (usbmux + lockdownd)\n",
                      "5. iOS Pairing      : [PASS] Standalone pairing engine ready (usbmux + lockdownd)\n");
        }
        rpt += std::string(Tu("6. iOS USB 過濾  : ", "6. iOS USB Filter   : ")) +
               (h.libusb_service_ok
                    ? Tu("[PASS] libusb0 服務已就緒\n", "[PASS] libusb0 service ready\n")
                    : Tu("[WARN] libusb0 尚未安裝（iOS 模式點「修復驅動」安裝）\n",
                         "[WARN] libusb0 not installed (click 'Repair Driver' for iOS)\n"));
        if (h.dshow == DshowRegState::Ready) {
            rpt += Tu("7. DirectShow 卡 : [PASS] TJCap (Video/Audio) 已註冊\n",
                      "7. DirectShow       : [PASS] TJCap (Video/Audio) registered\n");
        } else if (h.dshow == DshowRegState::PathMismatch) {
            rpt += Tu("7. DirectShow 卡 : [WARN] 資料夾路徑已變更，需重新註冊 (TJCAP-E104)\n",
                      "7. DirectShow       : [WARN] Path changed; re-registration needed (TJCAP-E104)\n");
        } else {
            rpt += Tu("7. DirectShow 卡 : [WARN] 尚未註冊虛擬擷取卡 (TJCAP-E104)\n",
                      "7. DirectShow       : [WARN] Virtual capture card not registered (TJCAP-E104)\n");
        }

        switch (h.ios_usb) {
            case IosUsbState::PluggedReady:
                rpt += std::string(Tu("8. iOS USB 裝置  : [PASS] 已連接且已掛載 UpperFilter=libusb0 (",
                                      "8. iOS USB Device   : [PASS] Connected with UpperFilter=libusb0 (")) +
                       std::string(UsbLinkSpeedName(ios_usb_speed_)) + ")\n";
                break;
            case IosUsbState::PluggedNeedFilter:
                rpt += Tu("8. iOS USB 裝置  : [WARN] 已連接但尚未掛載 libusb0 過濾層 (TJCAP-E202)\n",
                          "8. iOS USB Device   : [WARN] Connected without UpperFilter=libusb0 (TJCAP-E202)\n");
                break;
            case IosUsbState::PluggedZadigConflict:
                rpt += std::string(Tu("8. iOS USB 裝置  : [FAIL] 父裝置遭 ",
                                      "8. iOS USB Device   : [FAIL] Composite parent replaced by ")) +
                       WideToUtf8Str(h.ios_service_name) +
                       Tu(" 覆蓋原廠驅動 (TJCAP-E201)\n", " driver (TJCAP-E201)\n");
                break;
            case IosUsbState::PluggedDriverProblem:
                rpt += std::string(Tu("8. iOS USB 裝置  : [FAIL] 裝置管理員 PnP 錯誤 Code ",
                                      "8. iOS USB Device   : [FAIL] Device Manager PnP Error Code ")) +
                       std::to_string(h.ios_pnp_problem_code) + " (TJCAP-E205)\n";
                break;
            case IosUsbState::Unplugged:
                rpt += Tu("8. iOS USB 裝置  : [INFO] 未偵測到 USB 連接\n",
                          "8. iOS USB Device   : [INFO] No device connected via USB\n");
                break;
        }

        // Check #9: Android Runtime & Companion APK
        if (h.adb_runtime_ok && h.server_jar_ok) {
            rpt += std::string(Tu("9. Android 元件  : [PASS] 內建 ADB + tjcap-server.jar 就緒",
                                  "9. Android Runtime  : [PASS] Bundled ADB + tjcap-server.jar ready")) +
                   (h.audio_guard_jar_ok ? Tu(" + AudioGuard 防切道模組", " + AudioGuard") : "") +
                   (h.companion_apk_ok ? Tu(" (含 Companion APK)\n", " (Companion APK present)\n") : "\n");
        } else {
            rpt += Tu("9. Android 元件  : [WARN] 缺少 Android runtime 檔案: ",
                      "9. Android Runtime  : [WARN] Missing Android runtime files: ");
            for (size_t i = 0; i < h.missing_android_files.size(); ++i) {
                if (i > 0) rpt += ", ";
                rpt += WideToUtf8Str(h.missing_android_files[i]);
            }
            rpt += " (TJCAP-E101)\n";
        }

        // Check #10: Android USB & ADB Device Status
        {
            const UsbLinkSpeed aspd = (h.android_usb_speed != UsbLinkSpeed::Unknown)
                                          ? h.android_usb_speed
                                          : android_usb_speed_;
            const std::string desc = h.android_device_desc.empty()
                                         ? ""
                                         : (" [" + WideToUtf8Str(h.android_device_desc) + "]");
            switch (h.android_usb) {
                case AndroidUsbState::PluggedReady:
                    rpt += std::string(Tu("10. Android 裝置 : [PASS] ADB 已連線授權",
                                          "10. Android Device  : [PASS] ADB connected & authorized")) +
                           desc + " (" + std::string(UsbLinkSpeedName(aspd)) + ")\n";
                    break;
                case AndroidUsbState::PluggedUnauthorized:
                    rpt += std::string(Tu("10. Android 裝置 : [WARN] 已連接，等待手機點選「允許 USB 偵錯」",
                                          "10. Android Device  : [WARN] Connected, awaiting 'Allow USB debugging'")) +
                           desc + " (TJCAP-E305)\n";
                    break;
                case AndroidUsbState::PluggedNoUsbDebug:
                    rpt += std::string(Tu("10. Android 裝置 : [WARN] 已偵測 USB，尚未開啟「USB 偵錯」",
                                          "10. Android Device  : [WARN] USB detected, USB Debugging disabled")) +
                           desc + " (TJCAP-E206)\n";
                    break;
                case AndroidUsbState::PluggedOffline:
                    rpt += std::string(Tu("10. Android 裝置 : [WARN] ADB 裝置離線（建議重插 USB 線）",
                                          "10. Android Device  : [WARN] ADB device offline (replug USB cable)")) +
                           desc + " (TJCAP-E209)\n";
                    break;
                case AndroidUsbState::PluggedHardwareFault:
                    rpt += std::string(Tu("10. Android 裝置 : [FAIL] USB 節點異常 Code ",
                                          "10. Android Device  : [FAIL] USB node fault Code ")) +
                           std::to_string(h.android_pnp_problem_code) + " (TJCAP-E205)\n";
                    break;
                case AndroidUsbState::Unplugged:
                    rpt += Tu("10. Android 裝置 : [INFO] 未偵測到 USB 連接\n",
                              "10. Android Device  : [INFO] No device connected via USB\n");
                    break;
            }
        }

        // Check #11: USB Permissions, Process Elevation & HVCI Core Isolation
        rpt += Tu("11. 權限與隔離   : ", "11. Perm & HVCI     : ");
        if (h.ios_usb == IosUsbState::PluggedDriverProblem ||
            h.android_usb == AndroidUsbState::PluggedHardwareFault) {
            ULONG prob = (h.ios_usb == IosUsbState::PluggedDriverProblem) ? h.ios_pnp_problem_code
                                                                          : h.android_pnp_problem_code;
            rpt += std::string(Tu("[FAIL] 節點錯誤 Code ", "[FAIL] Node error Code ")) +
                   std::to_string(prob) +
                   (h.hvci_enabled ? Tu("（HVCI 記憶體完整性已啟用）\n",
                                        " (HVCI Memory Integrity enabled)\n")
                                   : Tu("（建議點擊「修復驅動」後重插手機）\n",
                                        " (Click Repair Driver and replug device)\n"));
        } else if (h.hvci_enabled) {
            rpt += Tu("[INFO] HVCI 開啟中｜自動回滾保護啟用｜權限：",
                      "[INFO] HVCI ON | Auto-rollback active | Privilege: ");
            rpt += h.is_elevated ? Tu("管理員\n", "Elevated\n")
                                 : Tu("標準使用者\n", "Standard User\n");
        } else {
            rpt += Tu("[PASS] 無 HVCI 阻擋｜單一實例鎖定啟用｜權限：",
                      "[PASS] HVCI off | Single-instance lock active | Privilege: ");
            rpt += h.is_elevated ? Tu("管理員\n", "Elevated\n")
                                 : Tu("標準使用者\n", "Standard User\n");
        }

        rpt += Tu("\n[2. 12 階段連線與握手追蹤清單 (S01..S12 精準定位)]\n",
                  "\n[2. 12-Stage Connection & Handshake Checklist (S01..S12)]\n");
        rpt += FormatPipelineTraceReport(pipeline_trace, lang_);
        // Extract the last few [DiagDump] lines from trace_src_u8 for immediate counter visibility
        {
            std::vector<std::string> dumps;
            size_t p = 0;
            while (p < trace_src_u8.size()) {
                size_t nl = trace_src_u8.find('\n', p);
                std::string_view ln = (nl == std::string::npos)
                                          ? std::string_view(trace_src_u8).substr(p)
                                          : std::string_view(trace_src_u8).substr(p, nl - p);
                if (!ln.empty() && ln.back() == '\r') ln.remove_suffix(1);
                if (ln.find("[DiagDump]") != std::string_view::npos) {
                    dumps.emplace_back(ln);
                    if (dumps.size() > 4) dumps.erase(dumps.begin());
                }
                if (nl == std::string::npos) break;
                p = nl + 1;
            }
            if (!dumps.empty()) {
                rpt += Tu("- 底層計數器快照 (DiagDump)：\n", "- Low-level Counter Snapshots (DiagDump):\n");
                for (const auto& d : dumps) {
                    rpt += "    " + d + "\n";
                }
            }
        }

        rpt += Tu("\n[3. Apple USB PnP 裝置樹與驅動堆疊 X 光掃描]\n",
                  "\n[3. Apple USB PnP Device Tree & Driver Stack X-Ray]\n");
        rpt += BuildAppleUsbPnpXrayReport(app_dir_, host_running_, lang_);

        rpt += Tu("\n[4. 錯誤碼與排除步驟]\n", "\n[4. Error Codes & Fix Steps]\n");
        if (active_codes.empty()) {
            rpt += Tu("- 未偵測到錯誤碼。若 OBS 無畫面，請先於本程式點擊「開始擷取」，再重新啟用 OBS 來源。\n",
                      "- No error codes detected. If OBS is blank, start capture here first, then toggle the OBS source.\n");
        } else {
            for (DiagCode dc : active_codes) {
                const auto& sp = LookupDiagSpec(dc, lang_);
                rpt += "----------------------------------------------------------------------\n";
                rpt += std::string("[") + sp.code_str + "] " + sp.title_utf8 + "\n";
                rpt += std::string(Tu("  原因：", "  Cause: ")) + sp.cause_utf8 + "\n";
                rpt += Tu("  處理方式：\n", "  Steps:\n");
                std::string steps = sp.fix_steps_utf8;
                size_t pos = 0;
                while (pos < steps.size()) {
                    size_t nl = steps.find('\n', pos);
                    std::string one = (nl == std::string::npos) ? steps.substr(pos) : steps.substr(pos, nl - pos);
                    rpt += "    " + one + "\n";
                    if (nl == std::string::npos) break;
                    pos = nl + 1;
                }
            }
            rpt += "----------------------------------------------------------------------\n";
        }

        if (!faults_.empty()) {
            rpt += Tu("\n[5. 近期事件紀錄]\n", "\n[5. Recent Runtime Events]\n");
            for (const auto& ev : faults_) {
                const auto& sp = LookupDiagSpec(ev.code, lang_);
                rpt += "- [" + WideToUtf8Str(ev.timestamp_str) + "] " + sp.code_str + " — " +
                       WideToUtf8Str(ev.detail_wide) + "\n";
            }
        }

        rpt += Tu("\n[6. 串流狀態快照]\n", "\n[6. Stream Telemetry Snapshot]\n");
        if (telem_.active && !telem_.waiting_first_frame) {
            char tbuf[256] = {0};
            std::snprintf(
                tbuf,
                sizeof(tbuf),
                en ? "- Streaming (%ux%u) | %.1f FPS | %.1f Mbps (Peak %.1fM) | Latency %.1f ms (Decode %.1f ms) | %s | Drop %u\n"
                   : "- 串流中 (%ux%u) | %.1f FPS | %.1f Mbps (峰值 %.1fM) | 延遲 %.1f ms (解碼 %.1f ms) | %s | 掉幀 %u\n",
                telem_.frame_width,
                telem_.frame_height,
                telem_.fps,
                telem_.bitrate_mbps,
                telem_.peak_bitrate_mbps,
                telem_.pipeline_latency_ms,
                telem_.decode_latency_ms,
                telem_.hw_accelerated ? "D3D11VA" : "CPU SW",
                telem_.dropped_frames);
            rpt += tbuf;
        } else if (telem_.waiting_first_frame) {
            rpt += Tu("- 狀態: 等待首張影格輸入\n",
                      "- Status: Waiting for first video frame\n");
        } else {
            rpt += Tu("- 狀態: 待機\n", "- Status: Idle\n");
        }

        rpt += Tu("\n[7. 執行日誌（已自動遮罩本機帳號與裝置序號）]\n",
                  "\n[7. Recent Log (User Profile & Serial/UDID Redacted)]\n");
        constexpr size_t kMaxReportLogBytes = 24000;
        if (raw_log_u8.size() > kMaxReportLogBytes) {
            size_t cut = raw_log_u8.find('\n', raw_log_u8.size() - kMaxReportLogBytes);
            raw_log_u8 = "...\n" +
                         ((cut != std::string::npos) ? raw_log_u8.substr(cut + 1)
                                                     : raw_log_u8.substr(raw_log_u8.size() - kMaxReportLogBytes));
        }
        rpt += raw_log_u8;
        if (!rpt.empty() && rpt.back() != '\n') rpt.push_back('\n');

        redacted_report_utf8_ = RedactSensitiveReportText(rpt);
        redacted_report_wide_ = NormalizeLineEndingsCrlf(redacted_report_utf8_);

        if (edit_report_) {
            SetWindowTextW(edit_report_, redacted_report_wide_.c_str());
        }
    }

    void BuildDialogControls() {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        int pad = S(18);
        int inner_w = cw - pad * 2;

        lbl_headline_ = CreateWindowExW(
            0,
            L"STATIC",
            T(L"正在檢查系統與 USB 狀態...",
              L"Checking system & USB environment..."),
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
            pad,
            S(14),
            inner_w,
            S(26),
            hwnd_,
            nullptr,
            hinst_,
            nullptr);
        SendMessageW(lbl_headline_, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);

        lbl_sub_ = CreateWindowExW(
            0,
            L"STATIC",
            T(L"下方報告已自動遮罩電腦帳號路徑與裝置序號／UUID，可直接複製提供排查。",
              L"User paths and device serials/UUIDs are automatically masked in the report below."),
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
            pad,
            S(42),
            inner_w,
            S(20),
            hwnd_,
            nullptr,
            hinst_,
            nullptr);
        SendMessageW(lbl_sub_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);

        int edit_top = S(70);
        int btn_h = S(36);
        int btn_y = ch - pad - btn_h;
        int status_y = btn_y - S(28);
        int edit_h = std::max(S(150), status_y - S(8) - edit_top);
        report_frame_rc_ = {pad, edit_top, pad + inner_w, edit_top + edit_h};
        int inset = S(6);

        edit_report_ = CreateWindowExW(
            0,
            L"EDIT",
            L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            report_frame_rc_.left + inset,
            report_frame_rc_.top + inset,
            inner_w - inset * 2,
            edit_h - inset * 2,
            hwnd_,
            nullptr,
            hinst_,
            nullptr);
        SendMessageW(edit_report_, WM_SETFONT, reinterpret_cast<WPARAM>(font_mono_), TRUE);
        SendMessageW(edit_report_, EM_SETLIMITTEXT, 256 * 1024, 0);

        lbl_feedback_ = CreateWindowExW(
            0,
            L"STATIC",
            T(L"可先嘗試「修復驅動」，或點「GitHub 回報」複製報告並開啟回報頁面。",
              L"Try 'Repair Driver' first, or click 'Report on GitHub' to submit an issue."),
            WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | SS_ENDELLIPSIS,
            pad,
            status_y,
            inner_w,
            S(22),
            hwnd_,
            nullptr,
            hinst_,
            nullptr);
        SendMessageW(lbl_feedback_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);

        int gap = S(8);
        int avail = inner_w - gap * 4;
        int w_rep = avail * 21 / 100;
        int w_cpy = avail * 21 / 100;
        int w_sav = avail * 20 / 100;
        int w_gh  = avail * 25 / 100;
        int w_cls = avail - w_rep - w_cpy - w_sav - w_gh;
        int x = pad;

        HWND b1 = CreateWindowExW(
            0, L"BUTTON", T(L"修復驅動", L"Repair Driver"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            x, btn_y, w_rep, btn_h, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnRepair)), hinst_, nullptr);
        SendMessageW(b1, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(b1, ModernBtnVariant::AccentTint);
        x += w_rep + gap;

        HWND b2 = CreateWindowExW(
            0, L"BUTTON", T(L"複製報告", L"Copy Report"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            x, btn_y, w_cpy, btn_h, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnCopy)), hinst_, nullptr);
        SendMessageW(b2, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(b2, ModernBtnVariant::Secondary);
        x += w_cpy + gap;

        HWND b3 = CreateWindowExW(
            0, L"BUTTON", T(L"匯出 .txt", L"Export .txt"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            x, btn_y, w_sav, btn_h, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnSaveTxt)), hinst_, nullptr);
        SendMessageW(b3, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(b3, ModernBtnVariant::Secondary);
        x += w_sav + gap;

        HWND b4 = CreateWindowExW(
            0, L"BUTTON", T(L"GitHub 回報", L"Report on GitHub"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            x, btn_y, w_gh, btn_h, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnGitHubIssue)), hinst_, nullptr);
        SendMessageW(b4, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);
        AttachModernButton(b4, ModernBtnVariant::Primary);
        x += w_gh + gap;

        HWND b5 = CreateWindowExW(
            0, L"BUTTON", T(L"關閉", L"Close"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            x, btn_y, w_cls, btn_h, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnClose)), hinst_, nullptr);
        SendMessageW(b5, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(b5, ModernBtnVariant::Secondary);

        RebuildReportAndRefreshUi();
    }

    void ExportReportToTxt() {
        std::filesystem::path diag_dir = GetDefaultScreenshotDirectory(app_dir_) / L"Diagnostics";
        std::error_code ec;
        std::filesystem::create_directories(diag_dir, ec);

        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t fname[96] = {0};
        std::swprintf(
            fname,
            96,
            L"TJCap_DiagReport_%04u%02u%02u_%02u%02u%02u.txt",
            st.wYear,
            st.wMonth,
            st.wDay,
            st.wHour,
            st.wMinute,
            st.wSecond);
        std::filesystem::path out_path = diag_dir / fname;

        std::ofstream ofs(out_path, std::ios::binary);
        if (!ofs) {
            SetWindowTextW(
                lbl_feedback_,
                T(L"無法寫入診斷檔案，請改用「複製報告」。",
                  L"Could not write report file. Please use 'Copy Report' instead."));
            return;
        }
        const char kBom[3] = {'\xEF', '\xBB', '\xBF'};
        ofs.write(kBom, 3);
        ofs.write(redacted_report_utf8_.data(), static_cast<std::streamsize>(redacted_report_utf8_.size()));
        ofs.close();

        std::wstring msg = std::wstring(T(L"已儲存診斷檔：", L"Saved diagnostic file: ")) + out_path.wstring();
        SetWindowTextW(lbl_feedback_, msg.c_str());
        ShellExecuteW(hwnd_, L"open", diag_dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        DiagnosticsModalWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<DiagnosticsModalWindow*>(cs->lpCreateParams);
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<DiagnosticsModalWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->WndProc(msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
            case WM_CREATE:
                BuildDialogControls();
                return 0;

            case WM_ERASEBKGND: {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                RECT rc{};
                GetClientRect(hwnd_, &rc);
                FillRect(hdc, &rc, bg_brush_);
                return 1;
            }

            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd_, &ps);
                DrawRoundedRectGdi(hdc, report_frame_rc_, S(8), StudioTheme::kBgInput, StudioTheme::kBorderSubtle, 1);
                EndPaint(hwnd_, &ps);
                return 0;
            }

            case WM_DRAWITEM: {
                auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
                if (dis && dis->CtlType == ODT_BUTTON) {
                    DrawModernOwnerButton(dis, StudioTheme::kBgCanvas, dpi_);
                    return TRUE;
                }
                break;
            }

            case WM_CTLCOLORSTATIC: {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                HWND ctrl = reinterpret_cast<HWND>(lParam);
                if (ctrl == edit_report_) {
                    SetTextColor(hdc, StudioTheme::kTextLog);
                    SetBkColor(hdc, StudioTheme::kBgInput);
                    return reinterpret_cast<LRESULT>(input_brush_);
                }
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, (ctrl == lbl_sub_ || ctrl == lbl_feedback_) ? StudioTheme::kTextSecondary
                                                                              : StudioTheme::kTextPrimary);
                return reinterpret_cast<LRESULT>(bg_brush_);
            }

            case WM_COMMAND: {
                int id = LOWORD(wParam);
                if (HIWORD(wParam) == BN_CLICKED) {
                    if (id == kBtnRepair) {
                        if (on_repair_driver_ && on_repair_driver_()) {
                            if (on_clear_faults_) on_clear_faults_();
                            faults_.clear();
                            RebuildReportAndRefreshUi();
                            SetWindowTextW(
                                lbl_feedback_,
                                T(L"已完成驅動與虛擬擷取卡修復，並重新整理檢查結果。",
                                  L"Driver and virtual capture card repaired. Checks refreshed."));
                        } else {
                            RebuildReportAndRefreshUi();
                        }
                        return 0;
                    }
                    if (id == kBtnCopy) {
                        if (CopyWideTextToClipboard(hwnd_, redacted_report_wide_)) {
                            SetWindowTextW(
                                lbl_feedback_,
                                T(L"已複製脫敏診斷報告至剪貼簿（Ctrl+V 貼上）。",
                                  L"Redacted report copied to clipboard (Ctrl+V to paste)."));
                        }
                        return 0;
                    }
                    if (id == kBtnSaveTxt) {
                        ExportReportToTxt();
                        return 0;
                    }
                    if (id == kBtnGitHubIssue) {
                        CopyWideTextToClipboard(hwnd_, redacted_report_wide_);
                        std::string issue_url = BuildGitHubNewIssueUrl(
                            IOS_VCAM_GITHUB_OWNER,
                            IOS_VCAM_GITHUB_REPO,
                            IOS_VCAM_VER_DISPLAY_STR,
                            primary_code_,
                            faults_.empty() ? "" : WideToUtf8Str(faults_.back().detail_wide),
                            lang_);
                        OpenSafeGitHubWebUrl(hwnd_, issue_url);
                        SetWindowTextW(
                            lbl_feedback_,
                            T(L"已複製報告並開啟 GitHub Issue 頁面，請按 Ctrl+V 貼上內容。",
                              L"Report copied & GitHub Issue opened. Press Ctrl+V in the issue body."));
                        return 0;
                    }
                    if (id == kBtnClose || id == IDCANCEL) {
                        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                        return 0;
                    }
                }
                break;
            }

            case WM_CLOSE:
                modal_done_ = true;
                DestroyWindow(hwnd_);
                hwnd_ = nullptr;
                return 0;
        }
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }

    HINSTANCE hinst_ = nullptr;
    HWND parent_ = nullptr;
    HWND hwnd_ = nullptr;
    std::filesystem::path app_dir_;
    UINT dpi_ = 96;
    AppLanguage lang_ = AppLanguage::ZhTW;
    HFONT font_normal_ = nullptr;
    HFONT font_bold_ = nullptr;
    HFONT font_title_ = nullptr;
    HFONT font_mono_ = nullptr;
    HICON icon_small_ = nullptr;
    HBRUSH bg_brush_ = nullptr;
    HBRUSH input_brush_ = nullptr;

    DevicePlatformMode platform_mode_ = DevicePlatformMode::Ios;
    UsbLinkSpeed ios_usb_speed_ = UsbLinkSpeed::Unknown;
    UsbLinkSpeed android_usb_speed_ = UsbLinkSpeed::Unknown;
    StreamHealthSnapshot telem_{};
    std::vector<DiagEventRecord> faults_;
    std::wstring raw_log_text_;
    std::wstring session_trace_text_;
    bool host_running_ = false;
    std::function<SystemHealth()> query_health_;
    std::function<bool()> on_repair_driver_;
    std::function<void()> on_clear_faults_;

    DiagCode primary_code_ = DiagCode::None;
    std::string redacted_report_utf8_;
    std::wstring redacted_report_wide_;

    RECT report_frame_rc_{};
    HWND lbl_headline_ = nullptr;
    HWND lbl_sub_ = nullptr;
    HWND edit_report_ = nullptr;
    HWND lbl_feedback_ = nullptr;
    bool modal_done_ = false;
};

std::wstring FormatBytesCompactWide(uint64_t bytes) {
    wchar_t buf[64] = {0};
    if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
        std::swprintf(buf, 64, L"%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ULL * 1024ULL) {
        std::swprintf(buf, 64, L"%.0f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::swprintf(buf, 64, L"%.0f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::swprintf(buf, 64, L"%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

std::wstring FormatLiveMonitorHudBadge(const StreamHealthSnapshot& s, AppLanguage lang) {
    if (!s.active || s.waiting_first_frame) {
        return L"";
    }
    const bool en = (lang == AppLanguage::EnUS);
    const wchar_t* grade_lbl = en ? L"● Normal" : L"● 正常";
    if (s.grade == StreamHealthGrade::StaticVfr) {
        grade_lbl = en ? L"● Static VFR" : L"● 靜態省電";
    } else if (s.grade == StreamHealthGrade::Warning) {
        grade_lbl = en ? L"● High Load" : L"● 負載偏高";
    }
    const wchar_t* dec_lbl = s.mock_source
                                 ? (en ? L"Test" : L"測試")
                                 : (s.hw_accelerated ? L"D3D11VA" : (en ? L"CPU SW" : L"CPU軟解"));
    wchar_t buf[192] = {0};
    std::swprintf(
        buf,
        192,
        en ? L"%ls | %.1f FPS | %.1f Mbps | %.1f ms (%ls) | %u×%u"
           : L"%ls ｜ %.1f FPS ｜ %.1f Mbps ｜ %.1f ms (%ls) ｜ %u×%u",
        grade_lbl,
        s.fps,
        s.bitrate_mbps,
        s.pipeline_latency_ms,
        dec_lbl,
        s.frame_width,
        s.frame_height);
    return buf;
}

void DrawSparklineGdi(
    HDC hdc,
    const RECT& rc,
    const std::vector<double>& history,
    double max_scale,
    COLORREF stroke_color) {
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w < 8 || h < 6) return;

    DrawRoundedRectGdi(hdc, rc, 4, RGB(11, 15, 22), RGB(33, 44, 62), 1);

    if (history.size() < 2 || max_scale <= 0.001) return;

    // Subtle shaded area beneath sparkline curve
    COLORREF shade_col = RGB(
        (GetRValue(stroke_color) * 28 + 11 * 72) / 100,
        (GetGValue(stroke_color) * 28 + 15 * 72) / 100,
        (GetBValue(stroke_color) * 28 + 22 * 72) / 100);
    HPEN shade_pen = CreatePen(PS_SOLID, 1, shade_col);
    HPEN line_pen = CreatePen(PS_SOLID, 1, stroke_color);

    const size_t n = history.size();
    const int inner_w = w - 4;
    const int inner_h = h - 4;
    const int base_y = rc.bottom - 2;

    std::vector<POINT> pts(n);
    for (size_t i = 0; i < n; ++i) {
        double norm = std::clamp(history[i] / max_scale, 0.0, 1.0);
        pts[i].x = rc.left + 2 + static_cast<int>((static_cast<double>(i) * inner_w) / static_cast<double>(n - 1));
        pts[i].y = base_y - static_cast<int>(norm * inner_h + 0.5);
    }

    HGDIOBJ old_pen = SelectObject(hdc, shade_pen);
    for (size_t i = 0; i < n; ++i) {
        MoveToEx(hdc, pts[i].x, pts[i].y, nullptr);
        LineTo(hdc, pts[i].x, base_y);
    }

    SelectObject(hdc, line_pen);
    Polyline(hdc, pts.data(), static_cast<int>(pts.size()));

    SelectObject(hdc, old_pen);
    DeleteObject(shade_pen);
    DeleteObject(line_pen);
}

struct LiveMonitorFrameTimeHudData {
    const StreamHealthSnapshot* health = nullptr;
    const std::vector<FrameTimeSample>* samples = nullptr;
    FrameTimeWindowStats stats{};
    AppLanguage lang = AppLanguage::ZhTW;
    HFONT font_small = nullptr;
    HFONT font_mono = nullptr;
    UINT dpi = 96;
    bool show_graph = true;
};

void DrawTranslucentRoundedRectGdi(
    HDC hdc,
    const RECT& rc,
    int radius,
    COLORREF fill_col,
    BYTE alpha,
    COLORREF border_col,
    int border_px = 1) {
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 2 || h <= 2) return;

    int diam = std::max(0, radius * 2);
    HRGN rgn = CreateRoundRectRgn(rc.left, rc.top, rc.right + 1, rc.bottom + 1, diam, diam);
    if (rgn) {
        SelectClipRgn(hdc, rgn);
    }

    HDC fill_dc = CreateCompatibleDC(hdc);
    HBITMAP fill_bmp = CreateCompatibleBitmap(hdc, 1, 1);
    if (fill_dc && fill_bmp) {
        HGDIOBJ old_bmp = SelectObject(fill_dc, fill_bmp);
        SetPixel(fill_dc, 0, 0, fill_col);
        BLENDFUNCTION bf{};
        bf.BlendOp = AC_SRC_OVER;
        bf.BlendFlags = 0;
        bf.SourceConstantAlpha = alpha;
        bf.AlphaFormat = 0;
        AlphaBlend(hdc, rc.left, rc.top, w, h, fill_dc, 0, 0, 1, 1, bf);
        SelectObject(fill_dc, old_bmp);
    }
    if (fill_bmp) DeleteObject(fill_bmp);
    if (fill_dc) DeleteDC(fill_dc);

    if (rgn) {
        SelectClipRgn(hdc, nullptr);
        DeleteObject(rgn);
    }

    if (border_px > 0) {
        HPEN pen = CreatePen(PS_SOLID, border_px, border_col);
        HGDIOBJ old_pen = SelectObject(hdc, pen);
        HGDIOBJ old_br = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, diam, diam);
        SelectObject(hdc, old_pen);
        SelectObject(hdc, old_br);
        DeleteObject(pen);
    }
}

COLORREF FrameDropCauseColor(FrameDropCause cause) {
    switch (cause) {
        case FrameDropCause::PhoneVfr:
            return RGB(56, 189, 248);  // Sky Blue — Phone-side VFR / static screen
        case FrameDropCause::UsbJitter:
            return RGB(251, 191, 36);  // Amber — USB cable / transport jitter
        case FrameDropCause::PcDecodeLoad:
            return RGB(248, 113, 113);  // Coral Red — PC decode / pipeline overload
        case FrameDropCause::Smooth:
        default:
            return RGB(74, 222, 128);  // Emerald Green — Smooth pacing
    }
}

// Draws a RivaTuner-style translucent Frame-Time Graph HUD directly onto the double-buffered monitor DC.
// Returns the bottom Y coordinate of the drawn HUD panel (or 0 if skipped due to tiny viewport).
int DrawLiveMonitorFrameTimeHudGdi(
    HDC hdc,
    int canvas_w,
    int canvas_h,
    const LiveMonitorFrameTimeHudData& hud,
    HFONT font_bold,
    HFONT font_normal) {
    if (!hud.health || !hud.health->active || hud.health->waiting_first_frame || !hud.show_graph) {
        return 0;
    }
    const UINT dpi = (hud.dpi >= 96U) ? hud.dpi : 96U;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    const int margin = S(12);
    const int min_w = S(320);
    const int min_h = S(188);
    if (canvas_w < min_w || canvas_h < min_h) {
        return 0;
    }

    const int panel_w = std::min(canvas_w - margin * 2, S(468));
    const int panel_h = S(172);
    const RECT panel_rc{margin, margin, margin + panel_w, margin + panel_h};

    const StreamHealthSnapshot& s = *hud.health;
    const FrameTimeWindowStats& st = hud.stats;
    const bool en = (hud.lang == AppLanguage::EnUS);
    const COLORREF dom_col = FrameDropCauseColor(st.dominant_cause);

    COLORREF panel_border = RGB(44, 72, 112);
    COLORREF pill_bg = RGB(16, 60, 44);
    const wchar_t* verdict_txt = en ? L"● Smooth" : L"● 流暢穩定";
    if (st.dominant_cause == FrameDropCause::PhoneVfr) {
        panel_border = RGB(36, 118, 168);
        pill_bg = RGB(14, 52, 78);
        verdict_txt = en ? L"● Phone VFR" : L"● 手機端 VFR";
    } else if (st.dominant_cause == FrameDropCause::UsbJitter) {
        panel_border = RGB(166, 118, 28);
        pill_bg = RGB(74, 52, 16);
        verdict_txt = en ? L"● USB Jitter" : L"● USB 線材抖動";
    } else if (st.dominant_cause == FrameDropCause::PcDecodeLoad) {
        panel_border = RGB(178, 52, 58);
        pill_bg = RGB(78, 24, 30);
        verdict_txt = en ? L"● PC Decode Load" : L"● PC 解碼負載";
    }

    DrawTranslucentRoundedRectGdi(hdc, panel_rc, S(9), RGB(9, 13, 21), 218, panel_border, 1);

    // Left vertical status accent stripe
    RECT stripe{panel_rc.left + S(5), panel_rc.top + S(8), panel_rc.left + S(8), panel_rc.bottom - S(8)};
    DrawRoundedRectGdi(hdc, stripe, S(2), dom_col, dom_col, 0);

    HFONT f_small = hud.font_small ? hud.font_small : font_normal;
    HFONT f_mono = hud.font_mono ? hud.font_mono : f_small;
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ old_font = SelectObject(hdc, f_small);

    // --- Row 1: Header KPIs + Root-Cause Verdict Pill ---
    RECT v_calc{0, 0, S(180), S(22)};
    DrawTextW(hdc, verdict_txt, -1, &v_calc, DT_CALCRECT | DT_SINGLELINE);
    int pill_w = static_cast<int>(v_calc.right - v_calc.left) + S(14);
    int pill_h = S(20);
    RECT verdict_rc{
        panel_rc.right - S(10) - pill_w,
        panel_rc.top + S(8),
        panel_rc.right - S(10),
        panel_rc.top + S(8) + pill_h,
    };
    DrawRoundedRectGdi(hdc, verdict_rc, pill_h / 2, pill_bg, dom_col, 1);
    SetTextColor(hdc, dom_col);
    DrawTextW(hdc, verdict_txt, -1, &verdict_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    wchar_t hdr_buf[160] = {0};
    double low1_fps = (st.low_1pct_fps > 0.1) ? std::min(st.low_1pct_fps, s.high_refresh ? 144.0 : 120.0) : s.fps;
    std::swprintf(
        hdr_buf,
        160,
        L"%.1f FPS  ·  1%% Low %.1f  ·  %.1f Mbps  ·  %u×%u",
        s.fps,
        low1_fps,
        s.bitrate_mbps,
        s.frame_width,
        s.frame_height);
    SelectObject(hdc, font_bold);
    SetTextColor(hdc, RGB(238, 244, 255));
    RECT hdr_rc{panel_rc.left + S(15), panel_rc.top + S(7), verdict_rc.left - S(8), panel_rc.top + S(29)};
    DrawTextW(hdc, hdr_buf, -1, &hdr_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    // --- Row 2: RivaTuner-Style Real-Time Frame-Time Plot Well ---
    RECT graph_rc{panel_rc.left + S(14), panel_rc.top + S(34), panel_rc.right - S(10), panel_rc.top + S(114)};
    DrawTranslucentRoundedRectGdi(hdc, graph_rc, S(6), RGB(5, 8, 14), 236, RGB(34, 48, 70), 1);

    const double target_ms = s.high_refresh ? 8.333 : 16.667;
    const double half_ms = s.high_refresh ? 16.667 : 33.333;
    const double pc_warn_ms = s.high_refresh ? 7.0 : 13.0;
    double y_max_ms = s.high_refresh ? 33.3 : 50.0;
    double peak_vis = std::max(st.p99_frame_ms, st.max_frame_ms);
    if (!s.mock_source && s.last_frame_age_ms > 50ULL) {
        peak_vis = std::max(peak_vis, static_cast<double>(std::min<uint64_t>(s.last_frame_age_ms, 120ULL)));
    }
    if (peak_vis > 85.0) {
        y_max_ms = 120.0;
    } else if (peak_vis > 52.0) {
        y_max_ms = 80.0;
    } else if (s.high_refresh && peak_vis > 34.0) {
        y_max_ms = 50.0;
    }

    const int axis_w = S(42);
    const int plot_l = graph_rc.left + S(4);
    const int plot_r = std::max<int>(plot_l + S(20), static_cast<int>(graph_rc.right) - axis_w);
    const int plot_t = graph_rc.top + S(5);
    const int plot_b = graph_rc.bottom - S(4);
    const int plot_w = plot_r - plot_l;
    const int plot_h = std::max(12, plot_b - plot_t);

    auto ms_to_y = [&](double ms) -> int {
        double norm = std::clamp(ms / y_max_ms, 0.0, 1.0);
        return plot_b - static_cast<int>(norm * plot_h + 0.5);
    };

    // Horizontal reference budget guides (target FPS + half FPS)
    auto draw_guide = [&](double guide_ms, COLORREF line_col, COLORREF txt_col, const wchar_t* lbl) {
        if (guide_ms > y_max_ms * 0.96) return;
        int gy = ms_to_y(guide_ms);
        HPEN gpen = CreatePen(PS_DOT, 1, line_col);
        HGDIOBJ op = SelectObject(hdc, gpen);
        MoveToEx(hdc, plot_l, gy, nullptr);
        LineTo(hdc, plot_r, gy);
        SelectObject(hdc, op);
        DeleteObject(gpen);

        SelectObject(hdc, f_small);
        SetTextColor(hdc, txt_col);
        RECT lrc{plot_r + S(3), gy - S(7), graph_rc.right - S(3), gy + S(7)};
        DrawTextW(hdc, lbl, -1, &lrc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    };

    wchar_t top_lbl[24] = {0};
    std::swprintf(top_lbl, 24, L"%.0fms", y_max_ms);
    SelectObject(hdc, f_small);
    SetTextColor(hdc, RGB(96, 114, 140));
    RECT top_lrc{plot_r + S(3), graph_rc.top + S(1), graph_rc.right - S(3), graph_rc.top + S(14)};
    DrawTextW(hdc, top_lbl, -1, &top_lrc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    draw_guide(half_ms, RGB(46, 60, 82), RGB(114, 132, 158), s.high_refresh ? L"16.7ms" : L"33.3ms");
    draw_guide(target_ms, RGB(30, 92, 66), RGB(74, 186, 128), s.high_refresh ? L"8.3ms" : L"16.7ms");

    // Plot rolling samples right-aligned (newest at right edge, streaming left like RivaTuner)
    if (hud.samples && !hud.samples->empty()) {
        const auto& samples = *hud.samples;
        constexpr size_t kPlotSlots = 160U;
        const size_t n = std::min(samples.size(), kPlotSlots);
        const size_t start_idx = samples.size() - n;

        HPEN pen_smooth = CreatePen(PS_SOLID, S(2), FrameDropCauseColor(FrameDropCause::Smooth));
        HPEN pen_vfr = CreatePen(PS_SOLID, S(2), FrameDropCauseColor(FrameDropCause::PhoneVfr));
        HPEN pen_usb = CreatePen(PS_SOLID, S(2), FrameDropCauseColor(FrameDropCause::UsbJitter));
        HPEN pen_pc = CreatePen(PS_SOLID, S(2), FrameDropCauseColor(FrameDropCause::PcDecodeLoad));
        HPEN pen_pipe_ok = CreatePen(PS_SOLID, 1, RGB(82, 68, 134));
        HPEN pen_pipe_hot = CreatePen(PS_SOLID, 1, RGB(196, 54, 62));
        HPEN pen_pts_ref = CreatePen(PS_SOLID, 1, RGB(56, 189, 248));

        auto cause_pen = [&](FrameDropCause c) -> HPEN {
            switch (c) {
                case FrameDropCause::PhoneVfr: return pen_vfr;
                case FrameDropCause::UsbJitter: return pen_usb;
                case FrameDropCause::PcDecodeLoad: return pen_pc;
                case FrameDropCause::Smooth:
                default: return pen_smooth;
            }
        };

        auto slot_x = [&](size_t offset_from_right) -> int {
            double frac = static_cast<double>(offset_from_right) / static_cast<double>(kPlotSlots - 1U);
            return plot_r - static_cast<int>(frac * plot_w + 0.5);
        };

        // Pass 1: Bottom PC decode/pipeline duration bars + phone PTS reference markers on USB jitter spikes
        HGDIOBJ op = SelectObject(hdc, pen_pipe_ok);
        for (size_t i = 0; i < n; ++i) {
            const FrameTimeSample& smp = samples[start_idx + i];
            const size_t from_right = (n - 1U) - i;
            const int x = slot_x(from_right);
            const double pipe_ms = static_cast<double>(smp.pipeline_us) / 1000.0;
            if (pipe_ms > 0.2) {
                const int py = ms_to_y(pipe_ms);
                SelectObject(hdc, (pipe_ms >= pc_warn_ms) ? pen_pipe_hot : pen_pipe_ok);
                MoveToEx(hdc, x, plot_b, nullptr);
                LineTo(hdc, x, py);
            }
            if (static_cast<FrameDropCause>(smp.cause) == FrameDropCause::UsbJitter &&
                smp.pts_delta_us >= 2000U && smp.pts_delta_us <= 2000000U) {
                const int pts_y = ms_to_y(static_cast<double>(smp.pts_delta_us) / 1000.0);
                SelectObject(hdc, pen_pts_ref);
                MoveToEx(hdc, x - 1, pts_y, nullptr);
                LineTo(hdc, x + 2, pts_y);
            }
        }

        // Pass 2: Main RivaTuner frame-time polyline, color-segmented by per-frame root cause
        int prev_x = 0, prev_y = 0;
        for (size_t i = 0; i < n; ++i) {
            const FrameTimeSample& smp = samples[start_idx + i];
            const size_t from_right = (n - 1U) - i;
            const int x = slot_x(from_right);
            const int y = ms_to_y(static_cast<double>(smp.frame_interval_us) / 1000.0);
            if (i > 0) {
                SelectObject(hdc, cause_pen(static_cast<FrameDropCause>(smp.cause)));
                MoveToEx(hdc, prev_x, prev_y, nullptr);
                LineTo(hdc, x, y);
            }
            prev_x = x;
            prev_y = y;
        }

        // If device is currently pausing in VFR (e.g., static screen > 45ms), show live blue aging marker at right edge
        if (!s.mock_source && s.last_frame_age_ms > 45ULL) {
            int age_y = ms_to_y(static_cast<double>(s.last_frame_age_ms));
            SelectObject(hdc, pen_vfr);
            MoveToEx(hdc, std::max(plot_l, plot_r - S(10)), age_y, nullptr);
            LineTo(hdc, plot_r, age_y);
        }

        SelectObject(hdc, op);
        DeleteObject(pen_smooth);
        DeleteObject(pen_vfr);
        DeleteObject(pen_usb);
        DeleteObject(pen_pc);
        DeleteObject(pen_pipe_ok);
        DeleteObject(pen_pipe_hot);
        DeleteObject(pen_pts_ref);
    }

    // --- Row 3: Monospace Frame-Time / PC Decode / USB Jitter Breakdown ---
    const wchar_t* dec_lbl = s.mock_source
                                 ? (en ? L"Test" : L"測試")
                                 : (s.hw_accelerated ? L"D3D11VA" : (en ? L"CPU SW" : L"CPU軟解"));
    double avg_ft = (st.sample_count > 0) ? st.avg_frame_ms : (s.fps > 0.1 ? (1000.0 / s.fps) : 0.0);
    double p99_ft = (st.sample_count > 0) ? st.p99_frame_ms : avg_ft;
    double pc_ms = (st.sample_count > 0) ? st.avg_pipeline_ms : s.pipeline_latency_ms;
    wchar_t stat_buf[200] = {0};
    std::swprintf(
        stat_buf,
        200,
        en ? L"FT %.1fms (P99 %.1f)  |  PC %.1fms (%ls)  |  USB +/-%.1fms"
           : L"影格 %.1fms (P99 %.1f) ｜ PC解碼 %.1fms (%ls) ｜ USB抖動 ±%.1fms",
        avg_ft,
        p99_ft,
        pc_ms,
        dec_lbl,
        st.avg_usb_jitter_ms);
    SelectObject(hdc, f_mono);
    SetTextColor(hdc, RGB(203, 213, 225));
    RECT stat_rc{panel_rc.left + S(14), panel_rc.top + S(118), panel_rc.right - S(10), panel_rc.top + S(138)};
    DrawTextW(hdc, stat_buf, -1, &stat_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    // --- Row 4: Color-Coded Root-Cause Legend + Live Spike Counters + Hotkey Hint ---
    SelectObject(hdc, f_small);
    int lx = panel_rc.left + S(14);
    const int ly_top = panel_rc.top + S(142);
    const int ly_bot = panel_rc.top + S(162);

    const int hint_w = S(112);
    const int legend_max_r = panel_rc.right - hint_w - S(14);
    auto draw_legend_item = [&](COLORREF col, const std::wstring& txt) {
        if (lx + S(16) >= legend_max_r) return;
        int dot_sz = S(7);
        int dot_y = (ly_top + ly_bot - dot_sz) / 2;
        RECT drc{lx, dot_y, lx + dot_sz, dot_y + dot_sz};
        DrawRoundedRectGdi(hdc, drc, S(2), col, col, 0);
        lx += dot_sz + S(4);

        RECT tc{0, 0, S(160), S(20)};
        DrawTextW(hdc, txt.c_str(), -1, &tc, DT_CALCRECT | DT_SINGLELINE);
        int tw = static_cast<int>(tc.right - tc.left);
        RECT trc{lx, ly_top, std::min(legend_max_r, lx + tw + S(2)), ly_bot};
        if (trc.right > trc.left) {
            SetTextColor(hdc, RGB(180, 196, 218));
            DrawTextW(hdc, txt.c_str(), -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        lx += tw + S(9);
    };

    draw_legend_item(FrameDropCauseColor(FrameDropCause::Smooth), en ? L"Smooth" : L"穩定");
    draw_legend_item(
        FrameDropCauseColor(FrameDropCause::PhoneVfr),
        (en ? L"VFR " : L"手機VFR ") + std::to_wstring(st.vfr_count));
    draw_legend_item(
        FrameDropCauseColor(FrameDropCause::UsbJitter),
        (en ? L"USB " : L"USB抖動 ") + std::to_wstring(st.usb_jitter_count));
    draw_legend_item(
        FrameDropCauseColor(FrameDropCause::PcDecodeLoad),
        (en ? L"PC " : L"PC解碼 ") + std::to_wstring(st.pc_load_count));

    SetTextColor(hdc, RGB(112, 128, 152));
    RECT hint_rc{panel_rc.right - hint_w - S(8), ly_top, panel_rc.right - S(10), ly_bot};
    DrawTextW(hdc, en ? L"Tab: HUD | G: Mini" : L"Tab:隱藏｜G:精簡", -1, &hint_rc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, old_font);
    return panel_rc.bottom;
}

struct CachedGdiBackbuffer {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old_bmp = nullptr;
    int width = 0;
    int height = 0;

    CachedGdiBackbuffer() = default;
    ~CachedGdiBackbuffer() { Reset(); }
    CachedGdiBackbuffer(const CachedGdiBackbuffer&) = delete;
    CachedGdiBackbuffer& operator=(const CachedGdiBackbuffer&) = delete;

    void Reset() {
        if (dc) {
            if (old_bmp) SelectObject(dc, old_bmp);
            if (bmp) DeleteObject(bmp);
            DeleteDC(dc);
        }
        dc = nullptr;
        bmp = nullptr;
        old_bmp = nullptr;
        width = 0;
        height = 0;
    }

    HDC Ensure(HDC ref_dc, int w, int h) {
        if (w <= 0 || h <= 0) return nullptr;
        if (dc && bmp && width == w && height == h) {
            return dc;
        }
        Reset();
        dc = CreateCompatibleDC(ref_dc);
        if (!dc) return nullptr;
        bmp = CreateCompatibleBitmap(ref_dc, w, h);
        if (!bmp) {
            DeleteDC(dc);
            dc = nullptr;
            return nullptr;
        }
        old_bmp = SelectObject(dc, bmp);
        width = w;
        height = h;
        return dc;
    }
};

void DrawPreviewCanvasGdi(
    HDC dst_hdc,
    const RECT& target_rc,
    bool has_frame,
    const std::vector<uint8_t>& bgra_topdown,
    uint32_t fit_w,
    uint32_t fit_h,
    bool draw_border,
    const std::wstring& badge_text,
    bool badge_is_toast,
    const std::wstring& idle_title,
    const std::wstring& idle_subtitle,
    HFONT font_bold,
    HFONT font_normal,
    bool border_hovered = false,
    CachedGdiBackbuffer* cache = nullptr,
    const LiveMonitorFrameTimeHudData* ft_hud = nullptr) {
    int w = target_rc.right - target_rc.left;
    int h = target_rc.bottom - target_rc.top;
    if (w <= 4 || h <= 4) return;

    HDC mem_dc = nullptr;
    HBITMAP temp_bmp = nullptr;
    HGDIOBJ temp_old_bmp = nullptr;
    if (cache) {
        mem_dc = cache->Ensure(dst_hdc, w, h);
    }
    if (!mem_dc) {
        mem_dc = CreateCompatibleDC(dst_hdc);
        temp_bmp = CreateCompatibleBitmap(dst_hdc, w, h);
        temp_old_bmp = SelectObject(mem_dc, temp_bmp);
    }

    RECT local_rc{0, 0, w, h};
    const bool valid_frame =
        has_frame && fit_w > 0 && fit_h > 0 &&
        bgra_topdown.size() >= static_cast<size_t>(fit_w) * fit_h * 4ULL;

    int pad = draw_border ? 2 : 0;
    int avail_w = std::max(2, w - pad * 2);
    int avail_h = std::max(2, h - pad * 2);
    int draw_w = valid_frame ? std::min(avail_w, static_cast<int>(fit_w)) : 0;
    int draw_h = valid_frame ? std::min(avail_h, static_cast<int>(fit_h)) : 0;
    int off_x = pad + (avail_w - draw_w) / 2;
    int off_y = pad + (avail_h - draw_h) / 2;

    if (draw_border) {
        HBRUSH outer_br = CreateSolidBrush(StudioTheme::kBgCanvas);
        FillRect(mem_dc, &local_rc, outer_br);
        DeleteObject(outer_br);

        COLORREF canvas_bg = valid_frame ? RGB(5, 7, 11) : RGB(15, 20, 29);
        COLORREF border_col = border_hovered ? StudioTheme::kAccentBlueHover : StudioTheme::kBorderSubtle;
        DrawRoundedRectGdi(mem_dc, local_rc, 8, canvas_bg, border_col, 1);
    } else if (valid_frame) {
        // Fill ONLY pillarbox/letterbox margins with zero-allocation BLACKNESS PatBlt;
        // when aspect-matched fullscreen (draw_w == w && draw_h == h), skip background fill entirely!
        const int bot_h = h - (off_y + draw_h);
        const int right_w = w - (off_x + draw_w);
        if (off_y > 0) PatBlt(mem_dc, 0, 0, w, off_y, BLACKNESS);
        if (bot_h > 0) PatBlt(mem_dc, 0, off_y + draw_h, w, bot_h, BLACKNESS);
        if (off_x > 0) PatBlt(mem_dc, 0, off_y, off_x, draw_h, BLACKNESS);
        if (right_w > 0) PatBlt(mem_dc, off_x + draw_w, off_y, right_w, draw_h, BLACKNESS);
    } else {
        HBRUSH bg_brush = CreateSolidBrush(RGB(15, 20, 29));
        FillRect(mem_dc, &local_rc, bg_brush);
        DeleteObject(bg_brush);
    }

    if (valid_frame) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(fit_w);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(fit_h);  // Top-down BGRA32
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        if (draw_w == static_cast<int>(fit_w) && draw_h == static_cast<int>(fit_h)) {
            // 1:1 direct DIB blit (bypasses GDI StretchDIBits scaling engine)
            SetDIBitsToDevice(
                mem_dc,
                off_x,
                off_y,
                fit_w,
                fit_h,
                0,
                0,
                0,
                fit_h,
                bgra_topdown.data(),
                &bmi,
                DIB_RGB_COLORS);
        } else {
            StretchDIBits(
                mem_dc,
                off_x,
                off_y,
                draw_w,
                draw_h,
                0,
                0,
                static_cast<int>(fit_w),
                static_cast<int>(fit_h),
                bgra_topdown.data(),
                &bmi,
                DIB_RGB_COLORS,
                SRCCOPY);
        }
    } else {
        // Subtle dashed inner guide frame in standby state
        if (draw_border && w > 80 && h > 60) {
            RECT guide_rc{14, 14, w - 14, h - 14};
            HPEN dpen = CreatePen(PS_DOT, 1, RGB(36, 48, 68));
            HGDIOBJ op = SelectObject(mem_dc, dpen);
            HGDIOBJ ob = SelectObject(mem_dc, GetStockObject(NULL_BRUSH));
            RoundRect(mem_dc, guide_rc.left, guide_rc.top, guide_rc.right, guide_rc.bottom, 10, 10);
            SelectObject(mem_dc, op);
            SelectObject(mem_dc, ob);
            DeleteObject(dpen);
        }
        SetBkMode(mem_dc, TRANSPARENT);
        HGDIOBJ old_font = SelectObject(mem_dc, font_bold);
        SetTextColor(mem_dc, StudioTheme::kTextPrimary);
        RECT t1{18, h / 2 - 24, w - 18, h / 2};
        DrawTextW(mem_dc, idle_title.c_str(), -1, &t1, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        SelectObject(mem_dc, font_normal);
        SetTextColor(mem_dc, StudioTheme::kTextSecondary);
        RECT t2{18, h / 2 + 2, w - 18, h / 2 + 26};
        DrawTextW(mem_dc, idle_subtitle.c_str(), -1, &t2, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(mem_dc, old_font);
    }

    int hud_bottom_y = 0;
    if (has_frame && ft_hud && ft_hud->show_graph) {
        hud_bottom_y = DrawLiveMonitorFrameTimeHudGdi(mem_dc, w, h, *ft_hud, font_bold, font_normal);
    }

    const bool draw_badge = !badge_text.empty() && (badge_is_toast || hud_bottom_y == 0);
    if (draw_badge) {
        SetBkMode(mem_dc, TRANSPARENT);
        HGDIOBJ old_f = SelectObject(mem_dc, font_normal);
        RECT calc_rc{0, 0, w - 28, 32};
        DrawTextW(mem_dc, badge_text.c_str(), -1, &calc_rc, DT_CALCRECT | DT_SINGLELINE);
        int pill_w = std::min(w - 20, static_cast<int>(calc_rc.right - calc_rc.left) + 20);
        int pill_h = static_cast<int>(calc_rc.bottom - calc_rc.top) + 8;
        int pill_y = (hud_bottom_y > 0) ? (hud_bottom_y + 8) : 10;
        RECT pill_rc{10, pill_y, 10 + pill_w, pill_y + pill_h};

        COLORREF pill_bg = badge_is_toast ? RGB(14, 62, 42) : RGB(15, 22, 34);
        COLORREF pill_bd = badge_is_toast ? RGB(52, 211, 153) : RGB(59, 130, 246);
        DrawRoundedRectGdi(mem_dc, pill_rc, pill_h / 2, pill_bg, pill_bd, 1);

        SetTextColor(mem_dc, badge_is_toast ? RGB(209, 250, 229) : RGB(226, 238, 255));
        DrawTextW(mem_dc, badge_text.c_str(), -1, &pill_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(mem_dc, old_f);
    }

    BitBlt(dst_hdc, target_rc.left, target_rc.top, w, h, mem_dc, 0, 0, SRCCOPY);
    if (temp_bmp) {
        SelectObject(mem_dc, temp_old_bmp);
        DeleteObject(temp_bmp);
        DeleteDC(mem_dc);
    }
}

class LiveMonitorWindow {
public:
    LiveMonitorWindow(
        HINSTANCE hinst,
        HICON icon_big,
        HICON icon_small,
        HFONT font_bold,
        HFONT font_normal,
        HFONT font_small,
        HFONT font_mono,
        AppLanguage lang,
        std::function<void(HWND)> on_screenshot,
        std::function<void()> on_open_folder)
        : hinst_(hinst),
          icon_big_(icon_big),
          icon_small_(icon_small),
          font_bold_(font_bold),
          font_normal_(font_normal),
          font_small_(font_small),
          font_mono_(font_mono),
          lang_(lang),
          on_screenshot_(std::move(on_screenshot)),
          on_open_folder_(std::move(on_open_folder)) {}

    ~LiveMonitorWindow() {
        CloseMonitor();
        if (dark_bg_brush_) {
            DeleteObject(dark_bg_brush_);
            dark_bg_brush_ = nullptr;
        }
    }

    HWND Hwnd() const { return hwnd_; }
    bool IsOpen() const { return hwnd_ != nullptr && IsWindow(hwnd_); }

    void SetLanguage(AppLanguage lang) {
        lang_ = lang;
        if (IsOpen()) {
            last_title_.clear();
            UpdateTitleBar();
            if (show_hud_) {
                hud_text_ = FormatLiveMonitorHudBadge(hud_snap_, lang_);
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    void ShowToast(const std::wstring& text, uint64_t duration_ms = 2200) {
        toast_text_ = text;
        toast_until_ms_ = GetTickCount64() + duration_ms;
        if (IsOpen()) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    void ShowOrActivate(UINT dpi) {
        dpi_ = (dpi >= 96U) ? dpi : 96U;
        if (IsOpen()) {
            if (IsIconic(hwnd_)) {
                ShowWindow(hwnd_, SW_RESTORE);
            }
            SetForegroundWindow(hwnd_);
            return;
        }

        const wchar_t* kCls = L"TJCapLiveMonitorWndClass";
        if (!dark_bg_brush_) {
            dark_bg_brush_ = CreateSolidBrush(RGB(10, 12, 16));
        }
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
            wc.lpfnWndProc = &LiveMonitorWindow::StaticWndProc;
            wc.hInstance = hinst_;
            wc.hIcon = icon_big_ ? icon_big_ : LoadIconW(nullptr, IDI_APPLICATION);
            wc.hIconSm = icon_small_ ? icon_small_ : wc.hIcon;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = dark_bg_brush_;
            wc.lpszClassName = kCls;
            RegisterClassExW(&wc);
            registered = true;
        }

        uint32_t adv_w = 1920, adv_h = 1080;
        if (!shm_.IsOpen()) shm_.Open(kDefaultShmName);
        shm_.QueryAdvertisedDimensions(adv_w, adv_h);

        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        int max_w = (work.right - work.left) * 82 / 100;
        int max_h = (work.bottom - work.top) * 82 / 100;

        int client_w = MulDiv(1120, static_cast<int>(dpi), 96);
        int client_h = MulDiv(630, static_cast<int>(dpi), 96);
        if (adv_h > adv_w && adv_h > 0) {
            client_h = std::min(max_h, MulDiv(860, static_cast<int>(dpi), 96));
            client_w = std::max(320, static_cast<int>(static_cast<int64_t>(client_h) * adv_w / adv_h));
        } else if (adv_w > 0 && adv_h > 0) {
            client_w = std::min(max_w, MulDiv(1160, static_cast<int>(dpi), 96));
            client_h = std::max(280, static_cast<int>(static_cast<int64_t>(client_w) * adv_h / adv_w));
        }

        RECT adj{0, 0, client_w, client_h};
        DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        AdjustWindowRectEx(&adj, style, FALSE, 0);
        int win_w = std::min(max_w, static_cast<int>(adj.right - adj.left));
        int win_h = std::min(max_h, static_cast<int>(adj.bottom - adj.top));
        int pos_x = work.left + ((work.right - work.left) - win_w) / 2;
        int pos_y = work.top + ((work.bottom - work.top) - win_h) / 2;

        fullscreen_ = false;
        topmost_ = false;
        last_ft_seq_ = 0;
        ft_samples_.clear();
        ft_stats_ = FrameTimeWindowStats{};
        target_cw_.store(static_cast<uint32_t>(std::max(2, client_w)), std::memory_order_relaxed);
        target_ch_.store(static_cast<uint32_t>(std::max(2, client_h)), std::memory_order_relaxed);
        target_iconic_.store(false, std::memory_order_relaxed);
        force_resample_.store(true, std::memory_order_release);
        paint_posted_.store(false, std::memory_order_release);

        hwnd_ = CreateWindowExW(
            0,
            kCls,
            T(L"TJCap Live Monitor — F11: 全螢幕 ｜ Tab: 影格時間 HUD ｜ F12: 截圖",
              L"TJCap Live Monitor — F11: Fullscreen | Tab: Frame-Time HUD | F12: Screenshot"),
            style,
            pos_x,
            pos_y,
            win_w,
            win_h,
            nullptr,
            nullptr,
            hinst_,
            this);
        if (!hwnd_) return;

        ApplyModernDarkWindowChrome(hwnd_);
        if (icon_big_) SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_big_));
        if (icon_small_) SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_small_));

        RECT rc{};
        GetClientRect(hwnd_, &rc);
        target_cw_.store(static_cast<uint32_t>(std::max<LONG>(2, rc.right - rc.left)), std::memory_order_relaxed);
        target_ch_.store(static_cast<uint32_t>(std::max<LONG>(2, rc.bottom - rc.top)), std::memory_order_relaxed);

        // Low-frequency UI timer (250ms) handles only HUD text & toast expiry;
        // actual 60fps NV12->BGRA sampling runs off-UI-thread via event-driven sampler_thread_.
        SetTimer(hwnd_, kTimerId, 250, nullptr);
        TickHudAndToast(true);
        StartSamplerThread();
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        UpdateWindow(hwnd_);
    }

    void CloseMonitor() {
        StopSamplerThread();
        HWND w = hwnd_;
        hwnd_ = nullptr;
        if (w && IsWindow(w)) {
            KillTimer(w, kTimerId);
            DestroyWindow(w);
        }
        backbuffer_.Reset();
        shm_.Close();
        ft_samples_.clear();
        ft_stats_ = FrameTimeWindowStats{};
        last_ft_seq_ = 0;
        {
            std::lock_guard<std::mutex> lk(frame_mtx_);
            frame_bgra_.clear();
            has_live_frame_ = false;
            fit_w_ = 0;
            fit_h_ = 0;
            src_w_ = 0;
            src_h_ = 0;
        }
    }

private:
    static constexpr UINT_PTR kTimerId = 1;
    static constexpr UINT kWmFrameReady = WM_APP + 17;
    static constexpr int kCmdShot = 3001;
    static constexpr int kCmdOpenDir = 3002;
    static constexpr int kCmdFullscreen = 3003;
    static constexpr int kCmdTopmost = 3004;
    static constexpr int kCmdFitAspect = 3005;
    static constexpr int kCmdClose = 3006;
    static constexpr int kCmdToggleHud = 3007;
    static constexpr int kCmdToggleGraph = 3008;

    const wchar_t* T(const wchar_t* zh, const wchar_t* en) const { return LText(lang_, zh, en); }

    void StartSamplerThread() {
        StopSamplerThread();
        HWND target_hwnd = hwnd_;
        if (!target_hwnd) return;
        sampler_stop_.store(false, std::memory_order_release);
        sampler_thread_ = std::thread([this, target_hwnd]() {
            timeBeginPeriod(1);
            ScopedMmcssPriority mmcss(L"Playback", THREAD_PRIORITY_ABOVE_NORMAL);

            SharedCaptureConsumer worker_shm;
            std::vector<uint8_t> worker_bgra;
            uint64_t worker_last_seq = 0;
            bool worker_had_live = false;
            uint32_t prev_cw = 0;
            uint32_t prev_ch = 0;

            while (!sampler_stop_.load(std::memory_order_acquire)) {
                if (target_iconic_.load(std::memory_order_relaxed)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(40));
                    continue;
                }

                if (!worker_shm.IsOpen()) {
                    worker_shm.Open(kDefaultShmName);
                }

                uint32_t cw = std::max<uint32_t>(2U, target_cw_.load(std::memory_order_relaxed));
                uint32_t ch = std::max<uint32_t>(2U, target_ch_.load(std::memory_order_relaxed));
                bool force = force_resample_.exchange(false, std::memory_order_acq_rel) ||
                             (cw != prev_cw || ch != prev_ch);

                if (!force && worker_shm.IsOpen() && worker_shm.IsProducerAlive()) {
                    // Event-driven wakeup on producer publish (zero 15.6ms WM_TIMER quantization!)
                    worker_shm.WaitForNewVideoFrame(worker_last_seq, 25U, FrameWaitChannel::Preview);
                    if (sampler_stop_.load(std::memory_order_acquire)) {
                        break;
                    }
                    cw = std::max<uint32_t>(2U, target_cw_.load(std::memory_order_relaxed));
                    ch = std::max<uint32_t>(2U, target_ch_.load(std::memory_order_relaxed));
                    if (force_resample_.exchange(false, std::memory_order_acq_rel) ||
                        cw != prev_cw || ch != prev_ch) {
                        force = true;
                    }
                }

                bool updated = false;
                uint32_t fit_w = 0, fit_h = 0, sw = 0, sh = 0;
                bool alive = worker_shm.ReadLatestPreviewBGRA32(
                    cw, ch, force, worker_last_seq, worker_bgra, fit_w, fit_h, sw, sh, &updated);

                if (alive) {
                    prev_cw = cw;
                    prev_ch = ch;
                    if (updated || !worker_had_live) {
                        worker_had_live = true;
                        {
                            std::lock_guard<std::mutex> lk(frame_mtx_);
                            has_live_frame_ = true;
                            fit_w_ = fit_w;
                            fit_h_ = fit_h;
                            src_w_ = sw;
                            src_h_ = sh;
                            frame_bgra_.swap(worker_bgra);
                        }
                        if (!paint_posted_.exchange(true, std::memory_order_acq_rel)) {
                            PostMessageW(target_hwnd, kWmFrameReady, 0, 0);
                        }
                    }
                } else {
                    if (worker_had_live) {
                        worker_had_live = false;
                        worker_last_seq = 0;
                        {
                            std::lock_guard<std::mutex> lk(frame_mtx_);
                            has_live_frame_ = false;
                            fit_w_ = 0;
                            fit_h_ = 0;
                            src_w_ = 0;
                            src_h_ = 0;
                        }
                        if (!paint_posted_.exchange(true, std::memory_order_acq_rel)) {
                            PostMessageW(target_hwnd, kWmFrameReady, 0, 0);
                        }
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                }
            }

            worker_shm.Close();
            timeEndPeriod(1);
        });
    }

    void StopSamplerThread() {
        sampler_stop_.store(true, std::memory_order_release);
        if (sampler_thread_.joinable()) {
            sampler_thread_.join();
        }
        paint_posted_.store(false, std::memory_order_release);
    }

    void GetFrameMeta(bool& live, uint32_t& sw, uint32_t& sh) const {
        std::lock_guard<std::mutex> lk(frame_mtx_);
        live = has_live_frame_;
        sw = src_w_;
        sh = src_h_;
    }

    void UpdateTitleBar() {
        if (!hwnd_ || fullscreen_) return;
        bool live = false;
        uint32_t sw = 0, sh = 0;
        GetFrameMeta(live, sw, sh);
        std::wstring t = L"TJCap Live Monitor";
        if (live && sw > 0 && sh > 0) {
            t += L" (" + std::to_wstring(sw) + L"×" + std::to_wstring(sh) + L")";
        }
        if (topmost_) t += T(L" [置頂]", L" [On Top]");
        t += T(L" — F11: 全螢幕 ｜ Tab: HUD ｜ F12: 截圖",
               L" — F11: Fullscreen | Tab: HUD | F12: Screenshot");
        if (t != last_title_) {
            last_title_ = t;
            SetWindowTextW(hwnd_, t.c_str());
        }
    }

    void ToggleFullscreen() {
        if (!hwnd_) return;
        if (!fullscreen_) {
            wp_prev_.length = sizeof(wp_prev_);
            GetWindowPlacement(hwnd_, &wp_prev_);
            style_prev_ = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));

            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi)) {
                SetWindowLongPtrW(hwnd_, GWL_STYLE, style_prev_ & ~WS_OVERLAPPEDWINDOW);
                SetWindowPos(
                    hwnd_,
                    topmost_ ? HWND_TOPMOST : HWND_TOP,
                    mi.rcMonitor.left,
                    mi.rcMonitor.top,
                    mi.rcMonitor.right - mi.rcMonitor.left,
                    mi.rcMonitor.bottom - mi.rcMonitor.top,
                    SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
                fullscreen_ = true;
                force_resample_.store(true, std::memory_order_release);
                ShowToast(
                    T(L"無邊框全螢幕（Esc 退出｜Tab 切換影格時間 HUD）",
                      L"Borderless Fullscreen (Esc to exit | Tab for Frame-Time HUD)"),
                    2000);
            }
        } else {
            SetWindowLongPtrW(hwnd_, GWL_STYLE, style_prev_);
            SetWindowPlacement(hwnd_, &wp_prev_);
            SetWindowPos(
                hwnd_,
                topmost_ ? HWND_TOPMOST : HWND_NOTOPMOST,
                0,
                0,
                0,
                0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            fullscreen_ = false;
            force_resample_.store(true, std::memory_order_release);
            last_title_.clear();
            UpdateTitleBar();
        }
    }

    void ToggleTopmost() {
        if (!hwnd_) return;
        topmost_ = !topmost_;
        SetWindowPos(
            hwnd_,
            topmost_ ? HWND_TOPMOST : HWND_NOTOPMOST,
            0,
            0,
            0,
            0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        UpdateTitleBar();
        ShowToast(
            topmost_ ? T(L"視窗永遠置頂：開啟", L"Always on Top: On")
                     : T(L"視窗永遠置頂：關閉", L"Always on Top: Off"),
            1600);
    }

    void RefreshFrameTimeSamplesOnly() {
        if (!shm_.IsOpen()) {
            shm_.Open(kDefaultShmName);
        }
        if (!hud_snap_.active || hud_snap_.waiting_first_frame) {
            if (shm_.ReadStreamHealth(hud_snap_)) {
                hud_text_ = FormatLiveMonitorHudBadge(hud_snap_, lang_);
            }
        }
        if (show_frametime_graph_ && hud_snap_.active && !hud_snap_.waiting_first_frame) {
            shm_.ReadRecentFrameTimeSamples(ft_samples_, 160U);
            ft_stats_ = AnalyzeFrameTimeWindow(
                ft_samples_.data(),
                ft_samples_.size(),
                hud_snap_.high_refresh,
                hud_snap_.mock_source,
                hud_snap_.last_frame_age_ms);
            last_ft_seq_ = ft_samples_.empty() ? 0ULL : ft_samples_.back().frame_seq;
        }
    }

    void RefreshFrameTimeHudData() {
        if (!shm_.IsOpen()) {
            shm_.Open(kDefaultShmName);
        }
        bool alive = shm_.ReadStreamHealth(hud_snap_);
        hud_text_ = alive ? FormatLiveMonitorHudBadge(hud_snap_, lang_) : std::wstring{};
        if (alive && show_frametime_graph_ && hud_snap_.active && !hud_snap_.waiting_first_frame) {
            shm_.ReadRecentFrameTimeSamples(ft_samples_, 160U);
            ft_stats_ = AnalyzeFrameTimeWindow(
                ft_samples_.data(),
                ft_samples_.size(),
                hud_snap_.high_refresh,
                hud_snap_.mock_source,
                hud_snap_.last_frame_age_ms);
            last_ft_seq_ = ft_samples_.empty() ? 0ULL : ft_samples_.back().frame_seq;
        } else if (!alive) {
            ft_samples_.clear();
            ft_stats_ = FrameTimeWindowStats{};
            last_ft_seq_ = 0;
        }
    }

    void ToggleHud() {
        show_hud_ = !show_hud_;
        if (show_hud_) {
            RefreshFrameTimeHudData();
            if (hud_text_.empty()) {
                ShowToast(
                    T(L"影格時間 HUD 已開啟（擷取開始後顯示）",
                      L"Frame-Time HUD enabled"),
                    1800);
            } else {
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
        } else {
            hud_text_.clear();
            ShowToast(
                T(L"數據 HUD 已隱藏（Tab / F3 顯示）",
                  L"Telemetry HUD hidden (Tab / F3)"),
                1600);
        }
    }

    void ToggleFrameTimeGraph() {
        show_frametime_graph_ = !show_frametime_graph_;
        if (show_frametime_graph_ && !show_hud_) {
            show_hud_ = true;
        }
        if (show_hud_) {
            RefreshFrameTimeHudData();
        }
        ShowToast(
            show_frametime_graph_
                ? T(L"影格時間折線圖 HUD：已開啟", L"Frame-Time Graph HUD: On")
                : T(L"已切換為精簡單行數據條（按 G 恢復折線圖）", L"Compact HUD bar (press G for graph)"),
            1600);
    }

    void FitWindowToSourceAspect() {
        bool live = false;
        uint32_t sw = 0, sh = 0;
        GetFrameMeta(live, sw, sh);
        if (!hwnd_ || sw == 0 || sh == 0) return;
        if (fullscreen_) ToggleFullscreen();

        RECT rc{};
        GetClientRect(hwnd_, &rc);
        int cur_cw = std::max(240, static_cast<int>(rc.right - rc.left));
        int target_cw = cur_cw;
        int target_ch = static_cast<int>((static_cast<int64_t>(target_cw) * sh + sw / 2) / sw);

        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi)) {
            int max_h = (mi.rcWork.bottom - mi.rcWork.top) * 86 / 100;
            if (target_ch > max_h) {
                target_ch = max_h;
                target_cw = static_cast<int>((static_cast<int64_t>(target_ch) * sw + sh / 2) / sh);
            }
        }

        DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));
        DWORD ex_style = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_EXSTYLE));
        RECT adj{0, 0, target_cw, target_ch};
        AdjustWindowRectEx(&adj, style, FALSE, ex_style);
        SetWindowPos(
            hwnd_,
            nullptr,
            0,
            0,
            adj.right - adj.left,
            adj.bottom - adj.top,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        force_resample_.store(true, std::memory_order_release);
    }

    void ShowContextMenu(int screen_x, int screen_y) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        bool live = false;
        uint32_t sw = 0, sh = 0;
        GetFrameMeta(live, sw, sh);

        AppendMenuW(
            menu,
            MF_STRING,
            kCmdShot,
            T(L"原圖截圖 (PNG + 剪貼簿)\tF12 / Ctrl+S",
              L"Screenshot (PNG + Clipboard)\tF12 / Ctrl+S"));
        AppendMenuW(
            menu,
            MF_STRING,
            kCmdOpenDir,
            T(L"開啟截圖資料夾", L"Open Screenshots Folder"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(
            menu,
            MF_STRING | (show_hud_ ? MF_CHECKED : 0),
            kCmdToggleHud,
            T(L"顯示串流數據 HUD\tTab / F3",
              L"Show Telemetry HUD\tTab / F3"));
        AppendMenuW(
            menu,
            MF_STRING | ((show_hud_ && show_frametime_graph_) ? MF_CHECKED : 0),
            kCmdToggleGraph,
            T(L"影格時間折線圖 (RivaTuner HUD)\tG",
              L"Frame-Time Graph (RivaTuner HUD)\tG"));
        AppendMenuW(
            menu,
            MF_STRING | (fullscreen_ ? MF_CHECKED : 0),
            kCmdFullscreen,
            T(L"無邊框全螢幕\tF11 / 雙擊", L"Borderless Fullscreen\tF11 / DblClick"));
        AppendMenuW(
            menu,
            MF_STRING | (topmost_ ? MF_CHECKED : 0),
            kCmdTopmost,
            T(L"視窗永遠置頂\tCtrl+T", L"Always on Top\tCtrl+T"));
        AppendMenuW(
            menu,
            MF_STRING | ((live && sw > 0) ? 0 : MF_GRAYED),
            kCmdFitAspect,
            T(L"依來源比例調整視窗", L"Fit Window to Source Aspect"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdClose, T(L"關閉視窗", L"Close Window"));

        if (screen_x == -1 && screen_y == -1) {
            POINT pt{40, 40};
            ClientToScreen(hwnd_, &pt);
            screen_x = pt.x;
            screen_y = pt.y;
        }
        TrackPopupMenu(menu, TPM_RIGHTBUTTON, screen_x, screen_y, 0, hwnd_, nullptr);
        DestroyMenu(menu);
    }

    void TickHudAndToast(bool force) {
        if (!hwnd_ || IsIconic(hwnd_)) return;

        uint64_t now_tick = GetTickCount64();
        bool toast_expired = (!toast_text_.empty() && now_tick >= toast_until_ms_);
        if (toast_expired) {
            toast_text_.clear();
        }

        bool hud_changed = false;
        if (show_hud_ && (force || now_tick >= next_hud_sample_ms_)) {
            next_hud_sample_ms_ = now_tick + 250ULL;
            if (!shm_.IsOpen()) {
                shm_.Open(kDefaultShmName);
            }
            bool alive = shm_.ReadStreamHealth(hud_snap_);
            std::wstring next_hud = alive ? FormatLiveMonitorHudBadge(hud_snap_, lang_) : std::wstring{};
            if (next_hud != hud_text_) {
                hud_text_ = std::move(next_hud);
                hud_changed = true;
            }
            if (show_frametime_graph_) {
                if (alive && hud_snap_.active && !hud_snap_.waiting_first_frame) {
                    shm_.ReadRecentFrameTimeSamples(ft_samples_, 160U);
                    uint64_t newest_seq = ft_samples_.empty() ? 0ULL : ft_samples_.back().frame_seq;
                    ft_stats_ = AnalyzeFrameTimeWindow(
                        ft_samples_.data(),
                        ft_samples_.size(),
                        hud_snap_.high_refresh,
                        hud_snap_.mock_source,
                        hud_snap_.last_frame_age_ms);
                    if (newest_seq != last_ft_seq_ || (!hud_snap_.mock_source && hud_snap_.last_frame_age_ms > 45ULL)) {
                        last_ft_seq_ = newest_seq;
                        hud_changed = true;
                    }
                } else if (!ft_samples_.empty()) {
                    ft_samples_.clear();
                    ft_stats_ = FrameTimeWindowStats{};
                    last_ft_seq_ = 0;
                    hud_changed = true;
                }
            }
        }

        if (toast_expired || hud_changed) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        LiveMonitorWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<LiveMonitorWindow*>(cs->lpCreateParams);
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<LiveMonitorWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->WndProc(msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
            case WM_ERASEBKGND:
                return 1;

            case WM_DPICHANGED: {
                UINT new_dpi = HIWORD(wParam);
                if (new_dpi >= 96U) {
                    dpi_ = new_dpi;
                }
                if (const auto* suggested = reinterpret_cast<const RECT*>(lParam)) {
                    SetWindowPos(
                        hwnd_,
                        nullptr,
                        suggested->left,
                        suggested->top,
                        suggested->right - suggested->left,
                        suggested->bottom - suggested->top,
                        SWP_NOZORDER | SWP_NOACTIVATE);
                }
                force_resample_.store(true, std::memory_order_release);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }

            case WM_SIZE: {
                RECT rc{};
                GetClientRect(hwnd_, &rc);
                target_iconic_.store(wParam == SIZE_MINIMIZED || IsIconic(hwnd_), std::memory_order_relaxed);
                target_cw_.store(static_cast<uint32_t>(std::max<LONG>(2, rc.right - rc.left)), std::memory_order_relaxed);
                target_ch_.store(static_cast<uint32_t>(std::max<LONG>(2, rc.bottom - rc.top)), std::memory_order_relaxed);
                force_resample_.store(true, std::memory_order_release);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }

            case kWmFrameReady: {
                paint_posted_.store(false, std::memory_order_release);
                if (show_hud_ && show_frametime_graph_) {
                    RefreshFrameTimeSamplesOnly();
                }
                UpdateTitleBar();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }

            case WM_TIMER:
                if (wParam == kTimerId) {
                    TickHudAndToast(false);
                }
                return 0;

            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd_, &ps);
                RECT rc{};
                GetClientRect(hwnd_, &rc);
                std::lock_guard<std::mutex> lk(frame_mtx_);
                std::wstring badge;
                bool is_toast = false;
                if (!toast_text_.empty() && GetTickCount64() < toast_until_ms_) {
                    badge = toast_text_;
                    is_toast = true;
                } else if (show_hud_ && has_live_frame_ && !hud_text_.empty()) {
                    badge = hud_text_;
                }

                LiveMonitorFrameTimeHudData ft_hud{};
                const LiveMonitorFrameTimeHudData* ft_hud_ptr = nullptr;
                if (show_hud_ && show_frametime_graph_ && has_live_frame_ &&
                    hud_snap_.active && !hud_snap_.waiting_first_frame) {
                    ft_hud.health = &hud_snap_;
                    ft_hud.samples = &ft_samples_;
                    ft_hud.stats = ft_stats_;
                    ft_hud.lang = lang_;
                    ft_hud.font_small = font_small_;
                    ft_hud.font_mono = font_mono_;
                    ft_hud.dpi = dpi_;
                    ft_hud.show_graph = true;
                    ft_hud_ptr = &ft_hud;
                }

                DrawPreviewCanvasGdi(
                    hdc,
                    rc,
                    has_live_frame_,
                    frame_bgra_,
                    fit_w_,
                    fit_h_,
                    false,
                    badge,
                    is_toast,
                    T(L"等待視訊輸入...", L"Waiting for video signal..."),
                    T(L"請於主視窗點擊「開始擷取」（F11 全螢幕｜Tab 影格時間 HUD｜F12 截圖）",
                      L"Click 'Start Capture' in the main window (F11 Fullscreen | Tab Frame-Time HUD | F12 Screenshot)"),
                    font_bold_,
                    font_normal_,
                    false,
                    &backbuffer_,
                    ft_hud_ptr);
                EndPaint(hwnd_, &ps);
                return 0;
            }

            case WM_LBUTTONDBLCLK:
                ToggleFullscreen();
                return 0;

            case WM_CONTEXTMENU:
                ShowContextMenu(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                return 0;

            case WM_SYSKEYDOWN:
                if (wParam == VK_RETURN) {
                    ToggleFullscreen();
                    return 0;
                }
                break;

            case WM_KEYDOWN: {
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (wParam == VK_F11) {
                    ToggleFullscreen();
                    return 0;
                }
                if (wParam == VK_ESCAPE && fullscreen_) {
                    ToggleFullscreen();
                    return 0;
                }
                if (wParam == VK_TAB || wParam == VK_F3) {
                    ToggleHud();
                    return 0;
                }
                if (wParam == 'G' && !ctrl) {
                    ToggleFrameTimeGraph();
                    return 0;
                }
                if (wParam == VK_F12 || (ctrl && wParam == 'S')) {
                    if (on_screenshot_) on_screenshot_(hwnd_);
                    return 0;
                }
                if (ctrl && wParam == 'T') {
                    ToggleTopmost();
                    return 0;
                }
                break;
            }

            case WM_COMMAND: {
                int id = LOWORD(wParam);
                if (id == kCmdShot) {
                    if (on_screenshot_) on_screenshot_(hwnd_);
                    return 0;
                }
                if (id == kCmdOpenDir) {
                    if (on_open_folder_) on_open_folder_();
                    return 0;
                }
                if (id == kCmdToggleHud) {
                    ToggleHud();
                    return 0;
                }
                if (id == kCmdToggleGraph) {
                    ToggleFrameTimeGraph();
                    return 0;
                }
                if (id == kCmdFullscreen) {
                    ToggleFullscreen();
                    return 0;
                }
                if (id == kCmdTopmost) {
                    ToggleTopmost();
                    return 0;
                }
                if (id == kCmdFitAspect) {
                    FitWindowToSourceAspect();
                    return 0;
                }
                if (id == kCmdClose) {
                    PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                    return 0;
                }
                break;
            }

            case WM_CLOSE:
                CloseMonitor();
                return 0;
        }
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON icon_big_ = nullptr;
    HICON icon_small_ = nullptr;
    HFONT font_bold_ = nullptr;
    HFONT font_normal_ = nullptr;
    HFONT font_small_ = nullptr;
    HFONT font_mono_ = nullptr;
    UINT dpi_ = 96;
    AppLanguage lang_ = AppLanguage::ZhTW;
    HBRUSH dark_bg_brush_ = nullptr;
    CachedGdiBackbuffer backbuffer_;

    std::function<void(HWND)> on_screenshot_;
    std::function<void()> on_open_folder_;

    SharedCaptureConsumer shm_;  // UI-thread O(1) telemetry/dimensions handle only
    mutable std::mutex frame_mtx_;
    bool has_live_frame_ = false;
    uint32_t fit_w_ = 0;
    uint32_t fit_h_ = 0;
    uint32_t src_w_ = 0;
    uint32_t src_h_ = 0;
    std::vector<uint8_t> frame_bgra_;

    std::atomic<bool> sampler_stop_{false};
    std::atomic<bool> force_resample_{true};
    std::atomic<bool> paint_posted_{false};
    std::atomic<bool> target_iconic_{false};
    std::atomic<uint32_t> target_cw_{1120};
    std::atomic<uint32_t> target_ch_{630};
    std::thread sampler_thread_;

    bool fullscreen_ = false;
    bool topmost_ = false;
    bool show_hud_ = true;
    bool show_frametime_graph_ = true;
    uint64_t next_hud_sample_ms_ = 0;
    uint64_t next_ft_sample_ms_ = 0;
    uint64_t last_ft_seq_ = 0;
    StreamHealthSnapshot hud_snap_{};
    std::vector<FrameTimeSample> ft_samples_;
    FrameTimeWindowStats ft_stats_{};
    std::wstring hud_text_;
    DWORD style_prev_ = 0;
    WINDOWPLACEMENT wp_prev_{};
    std::wstring last_title_;

    std::wstring toast_text_;
    uint64_t toast_until_ms_ = 0;
};

class ControlCenterWindow {
public:
    HWND Hwnd() const { return hwnd_; }
    HWND LiveMonitorHwnd() const { return live_monitor_ ? live_monitor_->Hwnd() : nullptr; }
    void TriggerScreenshotFromHotkey() { TakeFullResolutionScreenshot(hwnd_); }

    bool Create(HINSTANCE hInst, int nCmdShow) {
        hinst_ = hInst;
        base_dir_ = AppDir();
        UnblockDownloadedFiles(base_dir_);
        CleanupOldPortableUpdateFiles(base_dir_);

        lang_pref_ = LoadSavedLanguagePref();
        lang_ = ResolveEffectiveLanguage(lang_pref_, static_cast<uint16_t>(GetUserDefaultUILanguage()));
        platform_mode_ = LoadSavedPlatformMode();

        UINT dpi = GetSystemDpiSafe(nullptr);
        icon_big_ = static_cast<HICON>(LoadImageW(
            hInst, MAKEINTRESOURCEW(IDI_APP_MAIN_ICON), IMAGE_ICON,
            GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
        icon_small_ = static_cast<HICON>(LoadImageW(
            hInst, MAKEINTRESOURCEW(IDI_APP_MAIN_ICON), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
        icon_banner_ = static_cast<HICON>(LoadImageW(
            hInst, MAKEINTRESOURCEW(IDI_APP_MAIN_ICON), IMAGE_ICON,
            Scale(64, dpi), Scale(64, dpi), LR_DEFAULTCOLOR));

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc = &ControlCenterWindow::StaticWndProc;
        wc.hInstance = hInst;
        wc.hIcon = icon_big_ ? icon_big_ : LoadIconW(nullptr, IDI_APPLICATION);
        wc.hIconSm = icon_small_ ? icon_small_ : wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = L"TJCapGuiWndClass";
        RegisterClassExW(&wc);

        brush_canvas_ = CreateSolidBrush(StudioTheme::kBgCanvas);
        brush_card_ = CreateSolidBrush(StudioTheme::kBgCard);
        brush_input_ = CreateSolidBrush(StudioTheme::kBgInput);

        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        int work_w = std::max<int>(640, work.right - work.left);
        int work_h = std::max<int>(560, work.bottom - work.top);
        int win_w = std::min<int>(Scale(880, dpi), work_w);
        int win_h = std::min<int>(Scale(856, dpi), work_h);
        int pos_x = work.left + (work_w - win_w) / 2;
        int pos_y = std::max<int>(work.top, work.top + (work_h - win_h) / 2);

        hwnd_ = CreateWindowExW(
            0,
            wc.lpszClassName,
            L"TJCap v" IOS_VCAM_VER_DISPLAY_WSTR,
            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
            pos_x, pos_y, win_w, win_h,
            nullptr, nullptr, hInst, this);
        if (!hwnd_) return false;

        ApplyModernDarkWindowChrome(hwnd_);
        if (icon_big_) SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_big_));
        if (icon_small_) SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_small_));

        ShowWindow(hwnd_, nCmdShow);
        UpdateWindow(hwnd_);
        return true;
    }

private:
    const wchar_t* T(const wchar_t* zh, const wchar_t* en) const {
        return LText(lang_, zh, en);
    }

    static UINT GetSystemDpiSafe(HWND hwnd) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        using GetDpiForSystemFn = UINT(WINAPI*)();
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        if (u32) {
            if (hwnd) {
                auto fn = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(u32, "GetDpiForWindow"));
                if (fn) {
                    UINT d = fn(hwnd);
                    if (d > 0) return d;
                }
            }
            auto sys_fn = reinterpret_cast<GetDpiForSystemFn>(GetProcAddress(u32, "GetDpiForSystem"));
            if (sys_fn) {
                UINT d = sys_fn();
                if (d > 0) return d;
            }
        }
        HDC hdc = GetDC(nullptr);
        UINT d = hdc ? static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSX)) : 96U;
        if (hdc) ReleaseDC(nullptr, hdc);
        return d > 0 ? d : 96U;
    }

    static int Scale(int px, UINT dpi) {
        return MulDiv(px, static_cast<int>(dpi), 96);
    }

    void CreateFonts(UINT dpi) {
        if (font_normal_) DeleteObject(font_normal_);
        if (font_bold_) DeleteObject(font_bold_);
        if (font_title_) DeleteObject(font_title_);
        if (font_mono_) DeleteObject(font_mono_);
        if (font_metric_) DeleteObject(font_metric_);
        if (font_small_) DeleteObject(font_small_);

        auto make_font = [&](int pt_tenths, int weight, const wchar_t* face) {
            int height = -MulDiv(pt_tenths, static_cast<int>(dpi), 720);
            return CreateFontW(
                height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
        };

        font_normal_ = make_font(96, FW_NORMAL, L"Microsoft JhengHei UI");
        font_bold_ = make_font(102, FW_SEMIBOLD, L"Microsoft JhengHei UI");
        font_title_ = make_font(122, FW_BOLD, L"Microsoft JhengHei UI");
        font_mono_ = make_font(90, FW_NORMAL, L"Consolas");
        font_metric_ = make_font(134, FW_BOLD, L"Microsoft JhengHei UI");
        font_small_ = make_font(84, FW_NORMAL, L"Microsoft JhengHei UI");
    }

    void PopulateLanguageCombo() {
        if (!combo_language_) return;
        SendMessageW(combo_language_, CB_RESETCONTENT, 0, 0);
        SendMessageW(
            combo_language_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(L"自動 (系統預設)", L"Auto (System)")));
        SendMessageW(combo_language_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"繁體中文"));
        SendMessageW(combo_language_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
        int sel = 0;
        if (lang_pref_ == AppLanguagePref::ZhTW) sel = 1;
        else if (lang_pref_ == AppLanguagePref::EnUS) sel = 2;
        SendMessageW(combo_language_, CB_SETCURSEL, sel, 0);
        InvalidateRect(combo_language_, nullptr, FALSE);
    }

    void PopulateStatusBarCombo(bool preserve_selection) {
        if (!combo_status_bar_) return;
        LRESULT prev_sel = preserve_selection ? SendMessageW(combo_status_bar_, CB_GETCURSEL, 0, 0) : 0;
        if (prev_sel < 0 || prev_sel > 1) prev_sel = 0;
        SendMessageW(combo_status_bar_, CB_RESETCONTENT, 0, 0);
        SendMessageW(
            combo_status_bar_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"精簡狀態列（時間固定 9:41、滿格電量與訊號）",
                L"Clean Status Bar (9:41, Full Battery & Signal)")));
        SendMessageW(
            combo_status_bar_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"原始狀態列（顯示手機真實時間、電量與通知）",
                L"Native Status Bar (Real Time, Battery & Icons)")));
        SendMessageW(combo_status_bar_, CB_SETCURSEL, static_cast<WPARAM>(prev_sel), 0);
        InvalidateRect(combo_status_bar_, nullptr, FALSE);
    }

    void PopulateAndroidConnCombo(bool preserve_selection) {
        if (!combo_android_conn_) return;
        LRESULT prev_sel = preserve_selection ? SendMessageW(combo_android_conn_, CB_GETCURSEL, 0, 0) : 0;
        if (prev_sel < 0 || prev_sel > 2) prev_sel = 0;
        SendMessageW(combo_android_conn_, CB_RESETCONTENT, 0, 0);
        SendMessageW(
            combo_android_conn_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"免裝 App 直連 (ADB 零驅動過濾，推薦)",
                L"Zero-APK Direct (ADB, Zero Kernel Filter, Recommended)")));
        SendMessageW(
            combo_android_conn_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"免 USB 偵錯模式 (TJCap Companion APK + AOA)",
                L"No USB Debugging (TJCap Companion APK + AOA)")));
        SendMessageW(
            combo_android_conn_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"智慧雙模（優先 ADB，未開偵錯改用 Companion）",
                L"Smart Auto (Prefer ADB, fallback to Companion)")));
        SendMessageW(combo_android_conn_, CB_SETCURSEL, static_cast<WPARAM>(prev_sel), 0);
        InvalidateRect(combo_android_conn_, nullptr, FALSE);
    }

    void PopulateAndroidFpsCombo(bool preserve_selection) {
        if (!combo_android_fps_) return;
        LRESULT prev_sel = preserve_selection ? SendMessageW(combo_android_fps_, CB_GETCURSEL, 0, 0) : 0;
        if (prev_sel < 0 || prev_sel > 2) prev_sel = 0;
        SendMessageW(combo_android_fps_, CB_RESETCONTENT, 0, 0);
        SendMessageW(
            combo_android_fps_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(L"60 FPS（鎖定方向）", L"60 FPS (Lock Orient)")));
        SendMessageW(
            combo_android_fps_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(L"120 FPS 高幀率（鎖定方向）", L"120 FPS High Refresh (Lock)")));
        SendMessageW(
            combo_android_fps_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(L"60 FPS（跟隨旋轉）", L"60 FPS (Auto Rotate)")));
        SendMessageW(combo_android_fps_, CB_SETCURSEL, static_cast<WPARAM>(prev_sel), 0);
        InvalidateRect(combo_android_fps_, nullptr, FALSE);
    }

    void PopulateAndroidPhoneAudioCombo(bool preserve_selection) {
        if (!combo_android_phone_audio_) return;
        LRESULT prev_sel = preserve_selection ? SendMessageW(combo_android_phone_audio_, CB_GETCURSEL, 0, 0) : 1;
        if (prev_sel < 0 || prev_sel > 4) prev_sel = 1;
        SendMessageW(combo_android_phone_audio_, CB_RESETCONTENT, 0, 0);
        SendMessageW(
            combo_android_phone_audio_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"僅電腦 / OBS 發聲（強制通訊與媒體路由）",
                L"PC / OBS Only (Force communication + media routing)")));
        SendMessageW(
            combo_android_phone_audio_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"僅電腦 / OBS 發聲（手機靜音・智慧攔截）",
                L"PC / OBS Only (Mute Phone · Smart)")));
        SendMessageW(
            combo_android_phone_audio_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"手機與電腦同步發聲 (Android 13+)",
                L"Phone + PC Dual Output (Android 13+)")));
        SendMessageW(
            combo_android_phone_audio_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"純畫面投影（不擷取手機音訊）",
                L"Video Only (No Device Audio)")));
        SendMessageW(combo_android_phone_audio_, CB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(T(L"遊戲模式（只調整媒體路由）", L"Game (media routing only)")));
        SendMessageW(combo_android_phone_audio_, CB_SETCURSEL, static_cast<WPARAM>(prev_sel), 0);
        InvalidateRect(combo_android_phone_audio_, nullptr, FALSE);
    }

    UsbLinkSpeed ActiveUsbSpeed() const {
        return (platform_mode_ == DevicePlatformMode::Android) ? android_usb_speed_ : ios_usb_speed_;
    }

    void UpdateDetectionHintLabel() {
        if (!lbl_detect_hint_) return;
        const bool has_ios = (health_.ios_usb != IosUsbState::Unplugged);
        const bool has_android = (health_.android_usb != AndroidUsbState::Unplugged || health_.android_usb_present);

        std::wstring hint;
        if (has_ios && has_android) {
            hint = T(L"偵測到：iOS + Android", L"Detected: iOS + Android");
            detect_hint_active_ = true;
        } else if (has_ios) {
            hint = T(L"偵測到：iPhone / iPad", L"Detected: iPhone / iPad");
            detect_hint_active_ = true;
        } else if (has_android) {
            if (!health_.android_device_desc.empty()) {
                hint = std::wstring(T(L"偵測到：Android (", L"Detected: Android (")) +
                       health_.android_device_desc + L")";
            } else {
                hint = T(L"偵測到：Android 裝置", L"Detected: Android");
            }
            detect_hint_active_ = true;
        } else {
            hint = T(L"未偵測到 USB 裝置", L"No USB device");
            detect_hint_active_ = false;
        }
        SetWindowTextW(lbl_detect_hint_, hint.c_str());
        InvalidateRect(lbl_detect_hint_, nullptr, TRUE);
    }

    void SwitchPlatformMode(DevicePlatformMode next_mode) {
        if (host_running_.load(std::memory_order_acquire)) return;
        if (platform_mode_ == next_mode) return;
        platform_mode_ = next_mode;
        SavePlatformMode(platform_mode_);
        ApplyPlatformModeLayout();
        PopulateResolutionOptionsForSpeed(ActiveUsbSpeed(), false, true);
        RefreshHealthAndUi(false);
        AppendLogLine(
            platform_mode_ == DevicePlatformMode::Android
                ? T(L"[模式] 已切換為 Android 模式（ADB 直連 / Companion AOA）。",
                    L"[Mode] Switched to Android mode (ADB Direct / Companion AOA).")
                : T(L"[模式] 已切換為 iOS (iPhone / iPad) 模式。",
                    L"[Mode] Switched to iOS (iPhone / iPad) mode."));
    }

    void ApplyPlatformModeLayout() {
        if (!hwnd_) return;
        UINT dpi = GetSystemDpiSafe(hwnd_);
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        int margin = Scale(18, dpi);
        int content_w = cw - margin * 2;
        int card_pad = Scale(16, dpi);
        int inner_w = content_w - card_pad * 2;
        int lbl_w = Scale(162, dpi);
        int combo_x = margin + card_pad + lbl_w + Scale(8, dpi);
        int combo_w = inner_w - lbl_w - Scale(8, dpi);
        int combo_drop_h = Scale(220, dpi);
        int row_h = Scale(28, dpi);
        int row_step = Scale(33, dpi);

        const bool is_android = (platform_mode_ == DevicePlatformMode::Android);
        SetModernButtonVariant(btn_mode_ios_, is_android ? ModernBtnVariant::Secondary : ModernBtnVariant::Primary);
        SetModernButtonVariant(btn_mode_android_, is_android ? ModernBtnVariant::Primary : ModernBtnVariant::Secondary);

        // 1. Hero Status Banner Card
        banner_rect_ = {margin, Scale(14, dpi), cw - margin, Scale(138, dpi)};

        // 2. Preferences Card
        int pref_y = Scale(148, dpi);
        int cur_y = pref_y + Scale(34, dpi);

        // Row 0: Device Mode Selector (Manual user choice + non-intrusive live detection hint)
        int ios_btn_w = Scale(164, dpi);
        int and_btn_w = Scale(112, dpi);
        int mode_gap = Scale(8, dpi);
        int hint_x = combo_x + ios_btn_w + mode_gap + and_btn_w + Scale(10, dpi);
        int hint_w = std::max(Scale(120, dpi), (combo_x + combo_w) - hint_x);
        MoveWindow(lbl_platform_, margin + card_pad, cur_y, lbl_w, row_h, TRUE);
        MoveWindow(btn_mode_ios_, combo_x, cur_y, ios_btn_w, row_h, TRUE);
        MoveWindow(btn_mode_android_, combo_x + ios_btn_w + mode_gap, cur_y, and_btn_w, row_h, TRUE);
        MoveWindow(lbl_detect_hint_, hint_x, cur_y, hint_w, row_h, TRUE);
        cur_y += row_step;

        if (is_android) {
            ShowWindow(lbl_bar_, SW_HIDE);
            ShowWindow(combo_status_bar_, SW_HIDE);
            ShowWindow(lbl_android_conn_, SW_SHOW);
            ShowWindow(combo_android_conn_, SW_SHOW);
            ShowWindow(btn_open_apk_, SW_SHOW);
            ShowWindow(lbl_android_av_, SW_SHOW);
            ShowWindow(combo_android_fps_, SW_SHOW);
            ShowWindow(combo_android_phone_audio_, SW_SHOW);

            // Row 1 (Android): Connection Mode + Get Companion APK button
            int apk_w = Scale(104, dpi);
            int conn_w = std::max(Scale(200, dpi), combo_w - apk_w - Scale(8, dpi));
            MoveWindow(lbl_android_conn_, margin + card_pad, cur_y, lbl_w, row_h, TRUE);
            MoveWindow(combo_android_conn_, combo_x, cur_y, conn_w, combo_drop_h, TRUE);
            MoveWindow(btn_open_apk_, combo_x + conn_w + Scale(8, dpi), cur_y, apk_w, row_h, TRUE);
            cur_y += row_step;

            // Row 2 (Android): Resolution & Aspect Ratio
            MoveWindow(lbl_res_, margin + card_pad, cur_y, lbl_w, row_h, TRUE);
            MoveWindow(combo_res_mode_, combo_x, cur_y, combo_w, combo_drop_h, TRUE);
            cur_y += row_step;

            // Row 3 (Android): FPS/Orientation + Phone Audio Control
            int split_g = Scale(8, dpi);
            int fps_w = (combo_w - split_g) * 44 / 100;
            int pa_w = combo_w - split_g - fps_w;
            MoveWindow(lbl_android_av_, margin + card_pad, cur_y, lbl_w, row_h, TRUE);
            MoveWindow(combo_android_fps_, combo_x, cur_y, fps_w, combo_drop_h, TRUE);
            MoveWindow(combo_android_phone_audio_, combo_x + fps_w + split_g, cur_y, pa_w, combo_drop_h, TRUE);
            cur_y += row_step;
        } else {
            ShowWindow(lbl_android_conn_, SW_HIDE);
            ShowWindow(combo_android_conn_, SW_HIDE);
            ShowWindow(btn_open_apk_, SW_HIDE);
            ShowWindow(lbl_android_av_, SW_HIDE);
            ShowWindow(combo_android_fps_, SW_HIDE);
            ShowWindow(combo_android_phone_audio_, SW_HIDE);
            ShowWindow(lbl_bar_, SW_SHOW);
            ShowWindow(combo_status_bar_, SW_SHOW);

            // Row 1 (iOS): Resolution & Aspect Ratio
            MoveWindow(lbl_res_, margin + card_pad, cur_y, lbl_w, row_h, TRUE);
            MoveWindow(combo_res_mode_, combo_x, cur_y, combo_w, combo_drop_h, TRUE);
            cur_y += row_step;

            // Row 2 (iOS): Status Bar Style
            MoveWindow(lbl_bar_, margin + card_pad, cur_y, lbl_w, row_h, TRUE);
            MoveWindow(combo_status_bar_, combo_x, cur_y, combo_w, Scale(180, dpi), TRUE);
            cur_y += row_step;
        }

        // Shared Audio Output Row
        MoveWindow(lbl_aud_, margin + card_pad, cur_y, lbl_w, row_h, TRUE);
        MoveWindow(combo_audio_, combo_x, cur_y, combo_w, combo_drop_h, TRUE);
        cur_y += row_step;

        // Shared GPU Hardware Decode + Language Row
        int lang_combo_w = Scale(168, dpi);
        int lang_lbl_w = Scale(122, dpi);
        int lang_gap = Scale(8, dpi);
        int chk_w = std::max(Scale(200, dpi), inner_w - lang_combo_w - lang_lbl_w - lang_gap - Scale(12, dpi));
        int lang_combo_x = (margin + card_pad + inner_w) - lang_combo_w;
        int lang_lbl_x = lang_combo_x - lang_gap - lang_lbl_w;
        MoveWindow(chk_hw_decode_, margin + card_pad, cur_y, chk_w, Scale(26, dpi), TRUE);
        MoveWindow(lbl_lang_, lang_lbl_x, cur_y, lang_lbl_w, Scale(26, dpi), TRUE);
        MoveWindow(combo_language_, lang_combo_x, cur_y - Scale(1, dpi), lang_combo_w, Scale(160, dpi), TRUE);
        cur_y += Scale(33, dpi);

        pref_card_rect_ = {margin, pref_y, cw - margin, cur_y};

        // 3. Action Control Dock Card
        int act_y = pref_card_rect_.bottom + Scale(10, dpi);
        int act_h = Scale(108, dpi);
        act_card_rect_ = {margin, act_y, cw - margin, act_y + act_h};

        int main_btn_y = act_y + Scale(12, dpi);
        MoveWindow(btn_smart_start_, margin + card_pad, main_btn_y, inner_w, Scale(40, dpi), TRUE);

        int sub_btn_y = main_btn_y + Scale(48, dpi);
        int gap = Scale(8, dpi);
        int avail_btn_w = inner_w - gap * 5;
        int w_mock = avail_btn_w * 17 / 100;
        int w_rep = avail_btn_w * 19 / 100;
        int w_diag = avail_btn_w * 19 / 100;
        int w_obs = avail_btn_w * 15 / 100;
        int w_upd = avail_btn_w * 16 / 100;
        int w_uninst = avail_btn_w - w_mock - w_rep - w_diag - w_obs - w_upd;
        int cur_x = margin + card_pad;
        MoveWindow(btn_mock_, cur_x, sub_btn_y, w_mock, Scale(34, dpi), TRUE);
        cur_x += w_mock + gap;
        MoveWindow(btn_repair_, cur_x, sub_btn_y, w_rep, Scale(34, dpi), TRUE);
        cur_x += w_rep + gap;
        MoveWindow(btn_diagnostics_, cur_x, sub_btn_y, w_diag, Scale(34, dpi), TRUE);
        cur_x += w_diag + gap;
        MoveWindow(btn_obs_guide_, cur_x, sub_btn_y, w_obs, Scale(34, dpi), TRUE);
        cur_x += w_obs + gap;
        MoveWindow(btn_update_, cur_x, sub_btn_y, w_upd, Scale(34, dpi), TRUE);
        cur_x += w_upd + gap;
        MoveWindow(btn_uninstall_, cur_x, sub_btn_y, w_uninst, Scale(34, dpi), TRUE);

        // 4. Live Telemetry Dashboard
        int tel_y = act_card_rect_.bottom + Scale(10, dpi);
        telemetry_rect_ = {margin, tel_y, cw - margin, tel_y + Scale(76, dpi)};

        // 5. Split Lower Workspace — Left: Event Log | Right: Live Preview & Screenshot
        int split_gap = Scale(14, dpi);
        int left_w = (content_w - split_gap) * 52 / 100;
        int right_x = margin + left_w + split_gap;
        int right_w = (cw - margin) - right_x;

        int log_lbl_y = telemetry_rect_.bottom + Scale(10, dpi);
        MoveWindow(lbl_log_, margin + Scale(2, dpi), log_lbl_y, left_w - Scale(2, dpi), Scale(24, dpi), TRUE);
        MoveWindow(chk_inline_preview_, right_x, log_lbl_y, right_w, Scale(24, dpi), TRUE);

        int edit_y = log_lbl_y + Scale(26, dpi);
        int bottom_margin = Scale(14, dpi);
        int edit_h = std::max(Scale(84, dpi), ch - edit_y - bottom_margin);
        log_frame_rect_ = {margin, edit_y, margin + left_w, edit_y + edit_h};
        int log_inset = Scale(6, dpi);
        MoveWindow(
            edit_log_,
            log_frame_rect_.left + log_inset,
            log_frame_rect_.top + log_inset,
            left_w - log_inset * 2,
            edit_h - log_inset * 2,
            TRUE);

        int preview_btn_h = Scale(32, dpi);
        int preview_btn_y = ch - bottom_margin - preview_btn_h;
        preview_rect_ = {
            right_x,
            edit_y,
            cw - margin,
            std::max(edit_y + Scale(54, dpi), preview_btn_y - Scale(8, dpi)),
        };

        int p_gap = Scale(8, dpi);
        int p_avail = right_w - p_gap * 2;
        int w_pop = p_avail * 38 / 100;
        int w_shot = p_avail * 40 / 100;
        int w_dir = p_avail - w_pop - w_shot;
        int px = right_x;
        MoveWindow(btn_popout_monitor_, px, preview_btn_y, w_pop, preview_btn_h, TRUE);
        px += w_pop + p_gap;
        MoveWindow(btn_screenshot_, px, preview_btn_y, w_shot, preview_btn_h, TRUE);
        px += w_shot + p_gap;
        MoveWindow(btn_open_shots_, px, preview_btn_y, w_dir, preview_btn_h, TRUE);

        inline_force_refresh_ = true;
        InvalidateRect(hwnd_, nullptr, TRUE);
    }

    void BuildControls() {
        UINT dpi = GetSystemDpiSafe(hwnd_);
        CreateFonts(dpi);

        int combo_field_h = Scale(22, dpi);
        int combo_item_h = Scale(24, dpi);
        int combo_drop_h = Scale(220, dpi);
        DWORD kComboStyle =
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS;

        // Device Mode Selector Row (Explicit user selection + live detection hint)
        lbl_platform_ = CreateWindowExW(
            0, L"STATIC", T(L"裝置模式", L"Device Mode"),
            WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE,
            0, 0, 100, 24, hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_platform_, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);

        btn_mode_ios_ = CreateWindowExW(
            0, L"BUTTON", L"iOS (iPhone / iPad)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 160, 28, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnModeIos)), hinst_, nullptr);
        SendMessageW(btn_mode_ios_, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);
        AttachModernButton(btn_mode_ios_, ModernBtnVariant::Primary);

        btn_mode_android_ = CreateWindowExW(
            0, L"BUTTON", L"Android",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 110, 28, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnModeAndroid)), hinst_, nullptr);
        SendMessageW(btn_mode_android_, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);
        AttachModernButton(btn_mode_android_, ModernBtnVariant::Secondary);

        lbl_detect_hint_ = CreateWindowExW(
            0, L"STATIC", T(L"未偵測到 USB 裝置", L"No USB device"),
            WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE | SS_ENDELLIPSIS,
            0, 0, 200, 24, hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_detect_hint_, WM_SETFONT, reinterpret_cast<WPARAM>(font_small_), TRUE);

        // Android-only Controls
        lbl_android_conn_ = CreateWindowExW(
            0, L"STATIC", T(L"Android 連線模式", L"Android Link Mode"),
            WS_CHILD | SS_CENTERIMAGE,
            0, 0, 100, 24, hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_android_conn_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);

        combo_android_conn_ = CreateWindowExW(
            0, L"COMBOBOX", L"", kComboStyle & ~WS_VISIBLE,
            0, 0, 200, combo_drop_h,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdComboAndroidConn)), hinst_, nullptr);
        SendMessageW(combo_android_conn_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernCombo(combo_android_conn_, combo_item_h, combo_field_h);
        PopulateAndroidConnCombo(false);

        btn_open_apk_ = CreateWindowExW(
            0, L"BUTTON", T(L"取得 APK", L"Get APK"),
            WS_CHILD | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 100, 28, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnOpenApk)), hinst_, nullptr);
        SendMessageW(btn_open_apk_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(btn_open_apk_, ModernBtnVariant::Secondary);

        lbl_android_av_ = CreateWindowExW(
            0, L"STATIC", T(L"幀率與手機發聲", L"FPS & Phone Audio"),
            WS_CHILD | SS_CENTERIMAGE,
            0, 0, 100, 24, hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_android_av_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);

        combo_android_fps_ = CreateWindowExW(
            0, L"COMBOBOX", L"", kComboStyle & ~WS_VISIBLE,
            0, 0, 200, combo_drop_h,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdComboAndroidFps)), hinst_, nullptr);
        SendMessageW(combo_android_fps_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernCombo(combo_android_fps_, combo_item_h, combo_field_h);
        PopulateAndroidFpsCombo(false);

        combo_android_phone_audio_ = CreateWindowExW(
            0, L"COMBOBOX", L"", kComboStyle & ~WS_VISIBLE,
            0, 0, 200, combo_drop_h,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdComboAndroidPhoneAudio)), hinst_, nullptr);
        SendMessageW(combo_android_phone_audio_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernCombo(combo_android_phone_audio_, combo_item_h, combo_field_h);
        PopulateAndroidPhoneAudioCombo(false);

        // Shared: Max Selectable Resolution & Adaptive Aspect Ratio
        lbl_res_ = CreateWindowExW(
            0, L"STATIC", T(L"解析度與比例上限", L"Resolution & Aspect"),
            WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE,
            0, 0, 100, 24, hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_res_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);

        combo_res_mode_ = CreateWindowExW(
            0, L"COMBOBOX", L"", kComboStyle,
            0, 0, 200, combo_drop_h,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdComboResMode)), hinst_, nullptr);
        SendMessageW(combo_res_mode_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernCombo(combo_res_mode_, combo_item_h, combo_field_h);
        PopulateResolutionOptionsForSpeed(UsbLinkSpeed::Unknown, true, false);

        // iOS-only: Status bar style
        lbl_bar_ = CreateWindowExW(
            0, L"STATIC", T(L"頂部狀態列樣式", L"Status Bar Style"),
            WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE,
            0, 0, 100, 24, hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_bar_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);

        combo_status_bar_ = CreateWindowExW(
            0, L"COMBOBOX", L"", kComboStyle,
            0, 0, 200, Scale(180, dpi),
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdComboStatusBar)), hinst_, nullptr);
        SendMessageW(combo_status_bar_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernCombo(combo_status_bar_, combo_item_h, combo_field_h);
        PopulateStatusBarCombo(false);

        // Shared: PC Audio Routing / Monitoring
        lbl_aud_ = CreateWindowExW(
            0, L"STATIC", T(L"電腦音訊監聽", L"PC Audio Output"),
            WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE,
            0, 0, 100, 24, hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_aud_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);

        combo_audio_ = CreateWindowExW(
            0, L"COMBOBOX", L"", kComboStyle,
            0, 0, 200, combo_drop_h,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdComboAudioOut)), hinst_, nullptr);
        SendMessageW(combo_audio_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernCombo(combo_audio_, combo_item_h, combo_field_h);
        PopulateAudioEndpoints(false);

        // Shared: GPU Hardware Decode Toggle + Language Selector
        chk_hw_decode_ = CreateWindowExW(
            0, L"BUTTON",
            T(L"GPU 硬體解碼 (D3D11VA)", L"GPU Hardware Decode (D3D11VA)"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 200, 26,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkHwDecode)), hinst_, nullptr);
        SendMessageW(chk_hw_decode_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        hw_decode_enabled_ = true;
        AttachModernButton(chk_hw_decode_, ModernBtnVariant::ToggleCheck, StudioTheme::kBgCard, true);

        lbl_lang_ = CreateWindowExW(
            0, L"STATIC", L"語言 / Language",
            WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
            0, 0, 120, 26, hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_lang_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);

        combo_language_ = CreateWindowExW(
            0, L"COMBOBOX", L"", kComboStyle,
            0, 0, 160, Scale(160, dpi),
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdComboLanguage)), hinst_, nullptr);
        SendMessageW(combo_language_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernCombo(combo_language_, combo_item_h, combo_field_h);
        PopulateLanguageCombo();

        // Action Control Dock Buttons
        btn_smart_start_ = CreateWindowExW(
            0, L"BUTTON", T(L"▶ 開始擷取", L"▶ Start Capture"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 200, 40,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnSmartStart)), hinst_, nullptr);
        SendMessageW(btn_smart_start_, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);
        AttachModernButton(btn_smart_start_, ModernBtnVariant::Primary);

        btn_mock_ = CreateWindowExW(
            0, L"BUTTON", T(L"測試畫面", L"Test Signal"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 100, 34,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnMockTest)), hinst_, nullptr);
        SendMessageW(btn_mock_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(btn_mock_, ModernBtnVariant::Secondary);

        btn_repair_ = CreateWindowExW(
            0, L"BUTTON", T(L"修復驅動", L"Repair Driver"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 100, 34,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnRepairDriver)), hinst_, nullptr);
        SendMessageW(btn_repair_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(btn_repair_, ModernBtnVariant::Secondary);

        btn_diagnostics_ = CreateWindowExW(
            0, L"BUTTON", T(L"系統診斷", L"Diagnostics"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 100, 34,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnDiagnostics)), hinst_, nullptr);
        SendMessageW(btn_diagnostics_, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);
        AttachModernButton(btn_diagnostics_, ModernBtnVariant::Secondary);

        btn_obs_guide_ = CreateWindowExW(
            0, L"BUTTON", T(L"OBS 設定", L"OBS Setup"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 100, 34,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnCopyObsGuide)), hinst_, nullptr);
        SendMessageW(btn_obs_guide_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(btn_obs_guide_, ModernBtnVariant::Secondary);

        btn_update_ = CreateWindowExW(
            0, L"BUTTON", T(L"檢查更新", L"Check Update"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 100, 34,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnCheckUpdate)), hinst_, nullptr);
        SendMessageW(btn_update_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(btn_update_, ModernBtnVariant::Secondary);

        btn_uninstall_ = CreateWindowExW(
            0, L"BUTTON", T(L"移除驅動", L"Uninstall"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 100, 34,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnUninstall)), hinst_, nullptr);
        SendMessageW(btn_uninstall_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(btn_uninstall_, ModernBtnVariant::DangerSubtle);

        // Lower Split Workspace Controls
        lbl_log_ = CreateWindowExW(
            0, L"STATIC", T(L"執行日誌", L"Event Log"),
            WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE,
            0, 0, 200, 24, hwnd_, nullptr, hinst_, nullptr);
        SendMessageW(lbl_log_, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);

        edit_log_ = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            0, 0, 200, 120,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdEditLog)), hinst_, nullptr);
        SendMessageW(edit_log_, WM_SETFONT, reinterpret_cast<WPARAM>(font_mono_), TRUE);
        SendMessageW(edit_log_, EM_SETLIMITTEXT, 256 * 1024, 0);

        chk_inline_preview_ = CreateWindowExW(
            0, L"BUTTON",
            T(L"內建預覽（雙擊獨立視窗｜F12 截圖）",
              L"Live Preview (DblClick Popout | F12 Shot)"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 200, 24,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkInlinePreview)), hinst_, nullptr);
        SendMessageW(chk_inline_preview_, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);
        inline_preview_enabled_ = true;
        AttachModernButton(chk_inline_preview_, ModernBtnVariant::ToggleCheck, StudioTheme::kBgCanvas, true);

        btn_popout_monitor_ = CreateWindowExW(
            0, L"BUTTON", T(L"獨立視窗", L"Popout"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 100, 32,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnPopoutMonitor)), hinst_, nullptr);
        SendMessageW(btn_popout_monitor_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(btn_popout_monitor_, ModernBtnVariant::Secondary);

        btn_screenshot_ = CreateWindowExW(
            0, L"BUTTON", T(L"原圖截圖", L"Screenshot"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 100, 32,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnScreenshot)), hinst_, nullptr);
        SendMessageW(btn_screenshot_, WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);
        AttachModernButton(btn_screenshot_, ModernBtnVariant::SuccessSolid);

        btn_open_shots_ = CreateWindowExW(
            0, L"BUTTON", T(L"資料夾", L"Folder"),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 100, 32,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnOpenScreenshots)), hinst_, nullptr);
        SendMessageW(btn_open_shots_, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
        AttachModernButton(btn_open_shots_, ModernBtnVariant::Secondary);

        ApplyPlatformModeLayout();

        live_monitor_ = std::make_unique<LiveMonitorWindow>(
            hinst_,
            icon_big_,
            icon_small_,
            font_bold_,
            font_normal_,
            font_small_,
            font_mono_,
            lang_,
            [this](HWND owner) { TakeFullResolutionScreenshot(owner); },
            [this]() { OpenScreenshotsFolder(); });

        AppendLogLine(T(
            L"[就緒] TJCap v" IOS_VCAM_VER_DISPLAY_WSTR L" 已啟動（支援 iOS 與 Android，請於上方選擇裝置模式）。",
            L"[Ready] TJCap v" IOS_VCAM_VER_DISPLAY_WSTR L" initialized (iOS & Android — choose Device Mode above)."));
        RefreshHealthAndUi(true);
        TickTelemetryDashboard(true);
        SetTimer(hwnd_, kTimerRefreshId, 2000, nullptr);
        SetTimer(hwnd_, kTimerStartupUpdateId, 1500, nullptr);
        SetTimer(hwnd_, kTimerPreviewId, 33, nullptr);
        SetTimer(hwnd_, kTimerTelemetryId, 500, nullptr);
    }

    void ApplyLanguageToUi() {
        if (!hwnd_) return;

        SetWindowTextW(hwnd_, L"TJCap v" IOS_VCAM_VER_DISPLAY_WSTR);

        if (lbl_platform_) SetWindowTextW(lbl_platform_, T(L"裝置模式", L"Device Mode"));
        if (lbl_android_conn_) SetWindowTextW(lbl_android_conn_, T(L"Android 連線模式", L"Android Link Mode"));
        if (btn_open_apk_) SetWindowTextW(btn_open_apk_, T(L"取得 APK", L"Get APK"));
        if (lbl_android_av_) SetWindowTextW(lbl_android_av_, T(L"幀率與手機發聲", L"FPS & Phone Audio"));
        if (lbl_res_) SetWindowTextW(lbl_res_, T(L"解析度與比例上限", L"Resolution & Aspect"));
        if (lbl_bar_) SetWindowTextW(lbl_bar_, T(L"頂部狀態列樣式", L"Status Bar Style"));
        if (lbl_aud_) SetWindowTextW(lbl_aud_, T(L"電腦音訊監聽", L"PC Audio Output"));
        if (chk_hw_decode_) {
            SetWindowTextW(
                chk_hw_decode_,
                T(L"GPU 硬體解碼 (D3D11VA)",
                  L"GPU Hardware Decode (D3D11VA)"));
            InvalidateRect(chk_hw_decode_, nullptr, FALSE);
        }
        if (btn_repair_) SetWindowTextW(btn_repair_, T(L"修復驅動", L"Repair Driver"));
        if (btn_obs_guide_) SetWindowTextW(btn_obs_guide_, T(L"OBS 設定", L"OBS Setup"));
        if (btn_uninstall_) SetWindowTextW(btn_uninstall_, T(L"移除驅動", L"Uninstall"));
        if (lbl_log_) {
            SetWindowTextW(lbl_log_, T(L"執行日誌", L"Event Log"));
        }
        if (chk_inline_preview_) {
            SetWindowTextW(
                chk_inline_preview_,
                T(L"內建預覽（雙擊獨立視窗｜F12 截圖）",
                  L"Live Preview (DblClick Popout | F12 Shot)"));
            InvalidateRect(chk_inline_preview_, nullptr, FALSE);
        }
        if (btn_popout_monitor_) SetWindowTextW(btn_popout_monitor_, T(L"獨立視窗", L"Popout"));
        if (btn_screenshot_) SetWindowTextW(btn_screenshot_, T(L"原圖截圖", L"Screenshot"));
        if (btn_open_shots_) SetWindowTextW(btn_open_shots_, T(L"資料夾", L"Folder"));

        if (btn_update_) {
            if (checking_update_.load(std::memory_order_acquire)) {
                SetWindowTextW(btn_update_, T(L"檢查中...", L"Checking..."));
            } else if (cached_update_.update_available) {
                std::wstring up_lbl =
                    std::wstring(T(L"升級 ", L"Update ")) + Utf8ToWide(cached_update_.latest.tag_name);
                SetWindowTextW(btn_update_, up_lbl.c_str());
                SetModernButtonVariant(btn_update_, ModernBtnVariant::AccentTint);
            } else {
                SetWindowTextW(btn_update_, T(L"檢查更新", L"Check Update"));
                SetModernButtonVariant(btn_update_, ModernBtnVariant::Secondary);
            }
        }

        PopulateLanguageCombo();
        PopulateAndroidConnCombo(true);
        PopulateAndroidFpsCombo(true);
        PopulateAndroidPhoneAudioCombo(true);
        PopulateResolutionOptionsForSpeed(ActiveUsbSpeed(), false, true);
        PopulateStatusBarCombo(true);
        PopulateAudioEndpoints(true);
        UpdateDetectionHintLabel();
        UpdateDiagnosticsButtonBadge();
        UpdateUiFromHealth();

        if (live_monitor_) {
            live_monitor_->SetLanguage(lang_);
        }
        InvalidateRect(hwnd_, nullptr, TRUE);
    }

    void PopulateResolutionOptionsForSpeed(UsbLinkSpeed speed, bool is_initial, bool preserve_current = false) {
        if (!combo_res_mode_) return;

        uint32_t prev_max_dim = 0;
        std::wstring prev_mode_tag;
        LRESULT cur_sel = SendMessageW(combo_res_mode_, CB_GETCURSEL, 0, 0);
        if (!is_initial && cur_sel >= 0 && static_cast<size_t>(cur_sel) < res_options_.size()) {
            prev_max_dim = res_options_[static_cast<size_t>(cur_sel)].max_dim;
            prev_mode_tag = res_options_[static_cast<size_t>(cur_sel)].mode_tag;
        }

        const uint32_t max_cap = MaxSelectableDimForUsbSpeed(speed);
        std::vector<ResOptionSpec> next_opts;

        if (max_cap >= 3840U) {
            next_opts.push_back({
                3840U,
                L"native",
                T(L"原生比例 · 上限 3840p (USB 3.x)",
                  L"Native Aspect · Up to 3840p (USB 3.x)"),
                L" --res native --max-dim 3840",
            });
            next_opts.push_back({
                2560U,
                L"native",
                T(L"原生比例 · 上限 2560p (2K)",
                  L"Native Aspect · Up to 2560p (2K)"),
                L" --res native --max-dim 2560",
            });
            next_opts.push_back({
                1920U,
                L"native",
                T(L"原生比例 · 上限 1920p (1080p)",
                  L"Native Aspect · Up to 1920p (1080p)"),
                L" --res native --max-dim 1920",
            });
            next_opts.push_back({
                1280U,
                L"native",
                T(L"原生比例 · 上限 1280p (720p)",
                  L"Native Aspect · Up to 1280p (720p)"),
                L" --res native --max-dim 1280",
            });
            next_opts.push_back({
                2560U,
                L"1440p",
                T(L"固定畫布 2560×1440 (16:9)",
                  L"Fixed Canvas 2560×1440 (16:9)"),
                L" --res 1440p --max-dim 2560",
            });
            next_opts.push_back({
                1920U,
                L"1080p",
                T(L"固定畫布 1920×1080 (16:9)",
                  L"Fixed Canvas 1920×1080 (16:9)"),
                L" --res 1080p --max-dim 1920",
            });
        } else if (max_cap >= 2560U) {
            if (speed == UsbLinkSpeed::High_480Mbps) {
                next_opts.push_back({
                    2560U,
                    L"native",
                    T(L"原生比例 · 上限 2560p (2K, USB 2.0 上限)",
                      L"Native Aspect · Up to 2560p (2K, USB 2.0 Max)"),
                    L" --res native --max-dim 2560",
                });
                next_opts.push_back({
                    1920U,
                    L"native",
                    T(L"原生比例 · 上限 1920p (1080p, USB 2.0 建議)",
                      L"Native Aspect · Up to 1920p (1080p, Recommended)"),
                    L" --res native --max-dim 1920",
                });
            } else {
                next_opts.push_back({
                    2560U,
                    L"native",
                    T(L"原生比例 · 上限 2560p (2K)",
                      L"Native Aspect · Up to 2560p (2K)"),
                    L" --res native --max-dim 2560",
                });
                next_opts.push_back({
                    1920U,
                    L"native",
                    T(L"原生比例 · 上限 1920p (1080p)",
                      L"Native Aspect · Up to 1920p (1080p)"),
                    L" --res native --max-dim 1920",
                });
            }
            next_opts.push_back({
                1280U,
                L"native",
                T(L"原生比例 · 上限 1280p (720p)",
                  L"Native Aspect · Up to 1280p (720p)"),
                L" --res native --max-dim 1280",
            });
            next_opts.push_back({
                2560U,
                L"1440p",
                T(L"固定畫布 2560×1440 (16:9)",
                  L"Fixed Canvas 2560×1440 (16:9)"),
                L" --res 1440p --max-dim 2560",
            });
            next_opts.push_back({
                1920U,
                L"1080p",
                T(L"固定畫布 1920×1080 (16:9)",
                  L"Fixed Canvas 1920×1080 (16:9)"),
                L" --res 1080p --max-dim 1920",
            });
        } else {
            next_opts.push_back({
                1280U,
                L"native",
                T(L"原生比例 · 上限 1280p (720p, USB 1.1 上限)",
                  L"Native Aspect · Up to 1280p (720p, USB 1.1 Max)"),
                L" --res native --max-dim 1280",
            });
            next_opts.push_back({
                960U,
                L"native",
                T(L"原生比例 · 上限 960p (540p)",
                  L"Native Aspect · Up to 960p (540p)"),
                L" --res native --max-dim 960",
            });
            next_opts.push_back({
                1280U,
                L"720p",
                T(L"固定畫布 1280×720 (16:9)", L"Fixed Canvas 1280×720 (16:9)"),
                L" --res 720p --max-dim 1280",
            });
        }

        res_options_ = std::move(next_opts);
        SendMessageW(combo_res_mode_, CB_RESETCONTENT, 0, 0);
        for (const auto& opt : res_options_) {
            SendMessageW(combo_res_mode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(opt.label.c_str()));
        }

        int target_idx = 0;
        if (!is_initial && (user_manually_picked_res_ || preserve_current) && prev_max_dim > 0) {
            for (size_t i = 0; i < res_options_.size(); ++i) {
                if (res_options_[i].max_dim == prev_max_dim && res_options_[i].mode_tag == prev_mode_tag) {
                    target_idx = static_cast<int>(i);
                    break;
                }
            }
        }
        SendMessageW(combo_res_mode_, CB_SETCURSEL, target_idx, 0);
        InvalidateRect(combo_res_mode_, nullptr, FALSE);
    }

    void PopulateAudioEndpoints(bool preserve_selection = false) {
        std::wstring prev_choice;
        if (preserve_selection && combo_audio_) {
            LRESULT cur = SendMessageW(combo_audio_, CB_GETCURSEL, 0, 0);
            if (cur >= 0 && static_cast<size_t>(cur) < audio_endpoint_matches_.size()) {
                prev_choice = audio_endpoint_matches_[static_cast<size_t>(cur)];
            }
        }

        SendMessageW(combo_audio_, CB_RESETCONTENT, 0, 0);
        audio_endpoint_matches_.clear();

        // Always default to Windows Default Playback Device so users hear sound immediately
        // from their active speakers/headset, even if VB-Audio Virtual Cable is installed.
        SendMessageW(
            combo_audio_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"跟隨 Windows 預設播放裝置（電腦耳機 / 喇叭，推薦）",
                L"Follow Windows Default Playback Device (Recommended)")));
        audio_endpoint_matches_.push_back(L"__DEFAULT__");

        SendMessageW(
            combo_audio_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"僅輸出至 OBS「TJCap (Audio)」（電腦靜音）",
                L"OBS 'TJCap (Audio)' Only (Mute PC)")));
        audio_endpoint_matches_.push_back(L"__NONE__");

        SendMessageW(
            combo_audio_,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(T(
                L"自動偵測 VB-Audio Virtual Cable（供 Discord / Zoom 收音）",
                L"Auto-Detect VB-Audio Virtual Cable (Discord / Zoom)")));
        audio_endpoint_matches_.push_back(L"__AUTO__");

        auto eps = WasapiAudioRouter::EnumerateRenderEndpoints();
        for (const auto& ep : eps) {
            std::wstring wname = Utf8ToWide(ep.friendly_name_utf8);
            std::wstring label = std::wstring(T(L"指定監聽：", L"Monitor: ")) + wname;
            SendMessageW(combo_audio_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            audio_endpoint_matches_.push_back(L"id:" + ep.id);
        }

        int sel_idx = 0;
        if (!prev_choice.empty()) {
            for (size_t i = 0; i < audio_endpoint_matches_.size(); ++i) {
                if (audio_endpoint_matches_[i] == prev_choice) {
                    sel_idx = static_cast<int>(i);
                    break;
                }
            }
        }
        SendMessageW(combo_audio_, CB_SETCURSEL, sel_idx, 0);
        InvalidateRect(combo_audio_, nullptr, FALSE);
    }

    void RecordSessionTraceLine(const std::wstring& line) {
        if (line.empty()) return;
        std::wstring clean = line;
        while (!clean.empty() && (clean.back() == L'\r' || clean.back() == L'\n')) {
            clean.pop_back();
        }
        if (clean.empty()) return;

        if (clean.find(L"[啟動] 有線擷取") != std::wstring::npos ||
            clean.find(L"[Start] Wired capture") != std::wstring::npos) {
            latest_session_trace_.clear();
            latest_session_trace_.push_back(clean);
            return;
        }
        if (clean.rfind(L"[Stream]", 0) == 0) {
            return;
        }

        const bool keep =
            clean.find(L"[Stage S") != std::wstring::npos ||
            clean.find(L"[DiagDump]") != std::wstring::npos ||
            clean.find(L"[USB]") != std::wstring::npos ||
            clean.find(L"[Pair]") != std::wstring::npos ||
            clean.find(L"[QT]") != std::wstring::npos ||
            clean.find(L"[Decoder]") != std::wstring::npos ||
            clean.find(L"[Host]") != std::wstring::npos ||
            clean.find(L"[Video]") != std::wstring::npos ||
            clean.find(L"[Audio]") != std::wstring::npos ||
            clean.find(L"[診斷") != std::wstring::npos ||
            clean.find(L"[Diag") != std::wstring::npos ||
            clean.find(L"[操作]") != std::wstring::npos ||
            clean.find(L"[系統]") != std::wstring::npos;
        if (!keep) return;

        constexpr size_t kMaxTraceLines = 400;
        constexpr size_t kKeepHeadLines = 120;
        if (latest_session_trace_.size() >= kMaxTraceLines) {
            // Preserve the first 120 lines (initial S01..S12 attempt) and roll the tail
            latest_session_trace_.erase(
                latest_session_trace_.begin() + static_cast<std::ptrdiff_t>(kKeepHeadLines));
        }
        latest_session_trace_.push_back(std::move(clean));
    }

    std::wstring GetSessionTraceTextWide() const {
        std::wstring out;
        out.reserve(latest_session_trace_.size() * 96);
        for (const auto& ln : latest_session_trace_) {
            out += ln;
            out.push_back(L'\n');
        }
        return out;
    }

    void AppendLogLine(const std::wstring& line) {
        RecordSessionTraceLine(line);
        if (!edit_log_) return;
        std::wstring formatted = line;
        if (formatted.empty() || formatted.back() != L'\n') {
            formatted += L"\r\n";
        } else if (formatted.size() >= 2 && formatted[formatted.size() - 2] != L'\r') {
            formatted.pop_back();
            formatted += L"\r\n";
        }

        int len = GetWindowTextLengthW(edit_log_);
        if (len > 180000) {
            SetWindowTextW(edit_log_, L"");
            len = 0;
        }
        SendMessageW(edit_log_, EM_SETSEL, len, len);
        SendMessageW(edit_log_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(formatted.c_str()));
        SendMessageW(edit_log_, EM_SCROLLCARET, 0, 0);
    }

    void PostLogFromWorker(const std::wstring& msg) {
        auto* heap_str = new std::wstring(msg);
        if (!PostMessageW(hwnd_, kWmAppendLog, 0, reinterpret_cast<LPARAM>(heap_str))) {
            delete heap_str;
        }
    }

    struct AsyncHealthProbeResult {
        SystemHealth health;
        bool speed_checked = false;
        UsbLinkSpeed probed_speed = UsbLinkSpeed::Unknown;
    };

    void UpdateUiFromHealth() {
        bool running = host_running_.load(std::memory_order_acquire);
        UpdateDetectionHintLabel();
        const bool is_android = (platform_mode_ == DevicePlatformMode::Android);
        if (running) {
            SetModernButtonVariant(btn_smart_start_, ModernBtnVariant::DangerSolid);
            if (running_mock_) {
                SetWindowTextW(btn_smart_start_, T(L"■ 停止測試畫面", L"■ Stop Test Signal"));
                SetWindowTextW(btn_mock_, T(L"■ 停止測試", L"■ Stop Test"));
                SetModernButtonVariant(btn_mock_, ModernBtnVariant::DangerSolid);
            } else {
                SetWindowTextW(btn_smart_start_, T(L"■ 停止擷取", L"■ Stop Capture"));
                SetWindowTextW(btn_mock_, T(L"測試畫面", L"Test Signal"));
                SetModernButtonVariant(btn_mock_, ModernBtnVariant::Secondary);
                EnableWindow(btn_mock_, FALSE);
            }
            EnableWindow(btn_mode_ios_, FALSE);
            EnableWindow(btn_mode_android_, FALSE);
            EnableWindow(combo_android_conn_, FALSE);
            EnableWindow(combo_android_fps_, FALSE);
            EnableWindow(combo_android_phone_audio_, FALSE);
            EnableWindow(combo_res_mode_, FALSE);
            EnableWindow(combo_status_bar_, FALSE);
            EnableWindow(combo_audio_, FALSE);
            EnableWindow(chk_hw_decode_, FALSE);
            EnableWindow(btn_repair_, FALSE);
            EnableWindow(btn_update_, FALSE);
        } else {
            bool needs_setup = is_android
                                   ? (health_.dshow != DshowRegState::Ready)
                                   : ((health_.dshow != DshowRegState::Ready) ||
                                      !health_.libusb_service_ok ||
                                      (health_.ios_usb == IosUsbState::PluggedNeedFilter));
            SetModernButtonVariant(btn_smart_start_, ModernBtnVariant::Primary);
            SetModernButtonVariant(btn_mock_, ModernBtnVariant::Secondary);
            if (needs_setup) {
                SetWindowTextW(
                    btn_smart_start_,
                    is_android
                        ? T(L"▶ 註冊虛擬擷取卡並開始擷取", L"▶ Register Card & Start")
                        : T(L"▶ 安裝驅動並開始擷取", L"▶ Install Driver & Start"));
            } else {
                SetWindowTextW(
                    btn_smart_start_,
                    T(L"▶ 開始擷取", L"▶ Start Capture"));
            }
            SetWindowTextW(btn_mock_, T(L"測試畫面", L"Test Signal"));
            EnableWindow(btn_mock_, TRUE);
            EnableWindow(btn_mode_ios_, TRUE);
            EnableWindow(btn_mode_android_, TRUE);
            EnableWindow(combo_android_conn_, TRUE);
            EnableWindow(combo_android_fps_, TRUE);
            EnableWindow(combo_android_phone_audio_, TRUE);
            EnableWindow(combo_res_mode_, TRUE);
            EnableWindow(combo_status_bar_, TRUE);
            EnableWindow(combo_audio_, TRUE);
            EnableWindow(chk_hw_decode_, TRUE);
            EnableWindow(btn_repair_, TRUE);
            EnableWindow(btn_update_, checking_update_.load(std::memory_order_acquire) ? FALSE : TRUE);
        }

        InvalidateRect(btn_mode_ios_, nullptr, FALSE);
        InvalidateRect(btn_mode_android_, nullptr, FALSE);
        InvalidateRect(combo_android_conn_, nullptr, FALSE);
        InvalidateRect(combo_android_fps_, nullptr, FALSE);
        InvalidateRect(combo_android_phone_audio_, nullptr, FALSE);
        InvalidateRect(combo_res_mode_, nullptr, FALSE);
        InvalidateRect(combo_status_bar_, nullptr, FALSE);
        InvalidateRect(combo_audio_, nullptr, FALSE);
        InvalidateRect(chk_hw_decode_, nullptr, FALSE);
        InvalidateRect(btn_smart_start_, nullptr, FALSE);
        InvalidateRect(hwnd_, &banner_rect_, FALSE);
    }

    void ApplyHealthProbeResult(
        const SystemHealth& next_health,
        bool speed_checked,
        UsbLinkSpeed probed_ios_speed) {
        health_ = next_health;
        bool running = host_running_.load(std::memory_order_acquire);

        // STRICT RULE: Never probe or alter selectable resolution options while actively transmitting!
        // Also NEVER auto-switch platform_mode_ — only display detection hints so users choose intentionally.
        if (!running) {
            UsbLinkSpeed prev_active_speed = ActiveUsbSpeed();

            if (health_.ios_usb == IosUsbState::Unplugged ||
                health_.ios_usb == IosUsbState::PluggedDriverProblem) {
                ios_usb_speed_ = UsbLinkSpeed::Unknown;
            } else if (speed_checked && probed_ios_speed != ios_usb_speed_) {
                ios_usb_speed_ = probed_ios_speed;
                if (platform_mode_ == DevicePlatformMode::Ios) {
                    uint32_t cap = MaxSelectableDimForUsbSpeed(probed_ios_speed);
                    AppendLogLine(
                        std::wstring(T(L"[USB · iOS] 連接速率：", L"[USB · iOS] Link speed: ")) +
                        Utf8ToWide(UsbLinkSpeedName(probed_ios_speed)) +
                        T(L"，已開放最高 ", L", max selectable ") + std::to_wstring(cap) + L"p.");
                }
            }

            if (health_.android_usb == AndroidUsbState::Unplugged ||
                health_.android_usb == AndroidUsbState::PluggedHardwareFault) {
                android_usb_speed_ = UsbLinkSpeed::Unknown;
            } else if (health_.android_usb_speed != android_usb_speed_) {
                android_usb_speed_ = health_.android_usb_speed;
                if (platform_mode_ == DevicePlatformMode::Android &&
                    android_usb_speed_ != UsbLinkSpeed::Unknown) {
                    uint32_t cap = MaxSelectableDimForUsbSpeed(android_usb_speed_);
                    AppendLogLine(
                        std::wstring(T(L"[USB · Android] 連接速率：", L"[USB · Android] Link speed: ")) +
                        Utf8ToWide(UsbLinkSpeedName(android_usb_speed_)) +
                        T(L"，已開放最高 ", L", max selectable ") + std::to_wstring(cap) + L"p.");
                }
            }

            if (ActiveUsbSpeed() != prev_active_speed) {
                PopulateResolutionOptionsForSpeed(ActiveUsbSpeed(), false);
            }
        }
        prev_ios_usb_ = health_.ios_usb;
        UpdateUiFromHealth();
    }

    void StartAsyncHealthProbe(bool force_usb_speed_reprobe = false) {
        if (driver_setup_in_progress_ || shutting_down_.load(std::memory_order_acquire) || !hwnd_) {
            return;
        }
        if (health_probe_in_flight_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        if (health_probe_thread_.joinable()) {
            health_probe_thread_.join();
        }

        const std::filesystem::path dir = base_dir_;
        const HWND target_hwnd = hwnd_;
        const IosUsbState prev_usb = prev_ios_usb_;
        const UsbLinkSpeed cur_spd = ios_usb_speed_;
        const bool was_running = host_running_.load(std::memory_order_acquire);

        health_probe_thread_ = std::thread(
            [this, dir, target_hwnd, prev_usb, cur_spd, force_usb_speed_reprobe, was_running]() {
                auto* res = new AsyncHealthProbeResult();
                res->health = ProbeSystemHealth(dir, !was_running, false);

                if (!was_running &&
                    !host_running_.load(std::memory_order_acquire) &&
                    !shutting_down_.load(std::memory_order_acquire) &&
                    res->health.ios_usb != IosUsbState::Unplugged &&
                    res->health.ios_usb != IosUsbState::PluggedDriverProblem &&
                    (force_usb_speed_reprobe ||
                     prev_usb == IosUsbState::Unplugged ||
                     cur_spd == UsbLinkSpeed::Unknown)) {
                    res->probed_speed = UsbIosTransport::ProbeConnectedIosLinkSpeed();
                    res->speed_checked = true;
                }

                health_probe_in_flight_.store(false, std::memory_order_release);
                if (shutting_down_.load(std::memory_order_acquire) ||
                    !PostMessageW(target_hwnd, kWmHealthProbeDone, 0, reinterpret_cast<LPARAM>(res))) {
                    delete res;
                }
            });
    }

    void RefreshHealthAndUi(bool force_usb_speed_reprobe = false) {
        if (driver_setup_in_progress_) {
            return;
        }
        if (health_probe_thread_.joinable()) {
            health_probe_thread_.join();
        }
        bool running = host_running_.load(std::memory_order_acquire);
        SystemHealth h = ProbeSystemHealth(base_dir_, !running, false);
        bool speed_checked = false;
        UsbLinkSpeed new_spd = ios_usb_speed_;
        if (!running &&
            h.ios_usb != IosUsbState::Unplugged &&
            h.ios_usb != IosUsbState::PluggedDriverProblem &&
            (force_usb_speed_reprobe ||
             prev_ios_usb_ == IosUsbState::Unplugged ||
             ios_usb_speed_ == UsbLinkSpeed::Unknown)) {
            new_spd = UsbIosTransport::ProbeConnectedIosLinkSpeed();
            speed_checked = true;
        }
        ApplyHealthProbeResult(h, speed_checked, new_spd);
    }

    void PaintStatusBanner(HDC hdc) {
        int w = banner_rect_.right - banner_rect_.left;
        int h = banner_rect_.bottom - banner_rect_.top;
        if (w <= 0 || h <= 0) return;

        UINT dpi = GetSystemDpiSafe(hwnd_);
        HDC mem_dc = CreateCompatibleDC(hdc);
        HBITMAP mem_bmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ old_bmp = SelectObject(mem_dc, mem_bmp);

        RECT local_rc{0, 0, w, h};
        HBRUSH canvas_br = CreateSolidBrush(StudioTheme::kBgCanvas);
        FillRect(mem_dc, &local_rc, canvas_br);
        DeleteObject(canvas_br);

        const bool running = host_running_.load(std::memory_order_acquire);
        const bool is_android = (platform_mode_ == DevicePlatformMode::Android);
        const bool ios_connected = (health_.ios_usb != IosUsbState::Unplugged);
        const bool android_connected = (health_.android_usb != AndroidUsbState::Unplugged || health_.android_usb_present);

        COLORREF card_fill = RGB(20, 27, 39);
        COLORREF card_border = RGB(40, 56, 84);
        COLORREF accent_color = RGB(96, 165, 250);
        COLORREF pill_bg = RGB(20, 44, 80);
        std::wstring status_chip = T(L"● 待機", L"● STANDBY");
        std::wstring headline;

        if (running) {
            card_fill = RGB(14, 34, 28);
            card_border = RGB(26, 98, 72);
            accent_color = RGB(74, 222, 128);
            pill_bg = RGB(16, 68, 48);
            status_chip = running_mock_ ? T(L"● 測試中", L"● TEST") : T(L"● 擷取中", L"● LIVE");
            if (running_mock_) {
                headline = T(L"測試訊號輸出中（彩條 + 48kHz 測試音）",
                             L"Test Pattern Active (Color Bars + 48kHz Tone)");
            } else if (is_android) {
                headline = T(L"Android 有線擷取執行中（高幀率視訊 + 48kHz 音訊）",
                             L"Android Wired Capture Active (High-FPS Video + 48kHz Audio)");
            } else {
                headline = T(L"iOS 有線擷取執行中（60fps 視訊 + 48kHz 音訊）",
                             L"iOS Wired Capture Active (60fps Video + 48kHz Audio)");
            }
        } else if (!is_android) {
            // iOS Mode banner state
            if (health_.ios_usb == IosUsbState::PluggedZadigConflict) {
                card_fill = RGB(38, 19, 23);
                card_border = RGB(132, 42, 52);
                accent_color = RGB(248, 113, 113);
                pill_bg = RGB(84, 24, 30);
                status_chip = T(L"● 驅動衝突", L"● CONFLICT");
                headline = T(L"父裝置驅動遭 Zadig 覆蓋，請至裝置管理員還原預設複合驅動",
                             L"Parent USB Composite driver replaced by Zadig — restore in Device Manager");
            } else if (health_.ios_usb == IosUsbState::PluggedDriverProblem) {
                card_fill = RGB(38, 19, 23);
                card_border = RGB(132, 42, 52);
                accent_color = RGB(248, 113, 113);
                pill_bg = RGB(84, 24, 30);
                status_chip = T(L"● 裝置錯誤", L"● USB ERROR");
                headline = std::wstring(T(L"iOS USB 節點回報錯誤 Code ", L"iOS USB Node Error Code ")) +
                           std::to_wstring(health_.ios_pnp_problem_code) +
                           T(L"（請開啟「系統診斷」查看排除步驟）",
                             L" (Open 'Diagnostics' for fix steps)");
            } else if (health_.dshow != DshowRegState::Ready || !health_.libusb_service_ok ||
                       health_.ios_usb == IosUsbState::PluggedNeedFilter) {
                card_fill = RGB(34, 27, 17);
                card_border = RGB(118, 82, 28);
                accent_color = RGB(251, 191, 36);
                pill_bg = RGB(74, 52, 16);
                status_chip = T(L"● 待設定", L"● SETUP");
                headline = T(L"點擊下方「安裝驅動並開始擷取」完成 iOS 過濾層與擷取卡設定",
                             L"Click 'Install Driver & Start' below to configure iOS filter & capture card");
            } else if (health_.ios_usb == IosUsbState::PluggedReady) {
                card_fill = RGB(15, 32, 28);
                card_border = RGB(28, 92, 70);
                accent_color = RGB(52, 211, 153);
                pill_bg = RGB(16, 62, 46);
                status_chip = T(L"● 已就緒", L"● READY");
                headline = T(L"iOS 裝置與驅動已就緒，確認解析度後點擊「開始擷取」",
                             L"iOS device & drivers ready — select resolution and click 'Start Capture'");
            } else if (android_connected) {
                card_fill = RGB(20, 30, 44);
                card_border = RGB(56, 116, 184);
                accent_color = RGB(125, 211, 252);
                pill_bg = RGB(20, 56, 94);
                status_chip = T(L"● 偵測提示", L"● DETECTED");
                headline = T(L"目前為 iOS 模式；背景偵測到 Android 裝置，如需使用請手動切換模式",
                             L"iOS mode selected; Android device detected — switch to Android mode if needed");
            } else {
                headline = T(L"iOS 模式：請透過 USB 連接解鎖的 iPhone 或 iPad（免預裝 iTunes）",
                             L"iOS Mode: Connect an unlocked iPhone or iPad via USB (no iTunes required)");
            }
        } else {
            // Android Mode banner state
            if (health_.android_usb == AndroidUsbState::PluggedHardwareFault) {
                card_fill = RGB(38, 19, 23);
                card_border = RGB(132, 42, 52);
                accent_color = RGB(248, 113, 113);
                pill_bg = RGB(84, 24, 30);
                status_chip = T(L"● 裝置錯誤", L"● USB ERROR");
                headline = std::wstring(T(L"Android USB 節點異常 Code ", L"Android USB Node Fault Code ")) +
                           std::to_wstring(health_.android_pnp_problem_code) +
                           T(L"（請點擊「修復驅動」清除舊過濾層並重插）",
                             L" (Click 'Repair Driver' to clean stale filters)");
            } else if (health_.android_usb == AndroidUsbState::PluggedUnauthorized) {
                card_fill = RGB(34, 27, 17);
                card_border = RGB(118, 82, 28);
                accent_color = RGB(251, 191, 36);
                pill_bg = RGB(74, 52, 16);
                status_chip = T(L"● 待授權", L"● AUTH");
                headline = T(L"請解鎖 Android 手機並點選「一律允許 USB 偵錯」",
                             L"Unlock your Android device and tap 'Allow USB debugging'");
            } else if (health_.android_usb == AndroidUsbState::PluggedNoUsbDebug) {
                card_fill = RGB(34, 27, 17);
                card_border = RGB(118, 82, 28);
                accent_color = RGB(251, 191, 36);
                pill_bg = RGB(74, 52, 16);
                status_chip = T(L"● 待開啟", L"● USB DEBUG");
                headline = T(L"已偵測 Android 裝置 — 請開啟「開發者選項 -> USB 偵錯」或改用 Companion AOA",
                             L"Android detected — enable Developer Options -> USB Debugging or use Companion AOA");
            } else if (health_.dshow != DshowRegState::Ready) {
                card_fill = RGB(34, 27, 17);
                card_border = RGB(118, 82, 28);
                accent_color = RGB(251, 191, 36);
                pill_bg = RGB(74, 52, 16);
                status_chip = T(L"● 待註冊", L"● SETUP");
                headline = T(L"點擊下方「註冊虛擬擷取卡並開始擷取」完成 DirectShow 註冊",
                             L"Click 'Register Card & Start' below to register the virtual capture card");
            } else if (health_.android_usb == AndroidUsbState::PluggedReady) {
                card_fill = RGB(15, 32, 28);
                card_border = RGB(28, 92, 70);
                accent_color = RGB(52, 211, 153);
                pill_bg = RGB(16, 62, 46);
                status_chip = T(L"● 已就緒", L"● READY");
                headline = T(L"Android 裝置與擷取卡已就緒，確認畫質與音訊後點擊「開始擷取」",
                             L"Android device & capture card ready — click 'Start Capture' to begin");
            } else if (ios_connected) {
                card_fill = RGB(20, 30, 44);
                card_border = RGB(56, 116, 184);
                accent_color = RGB(125, 211, 252);
                pill_bg = RGB(20, 56, 94);
                status_chip = T(L"● 偵測提示", L"● DETECTED");
                headline = T(L"目前為 Android 模式；背景偵測到 iPhone / iPad，如需使用請手動切換模式",
                             L"Android mode selected; iPhone / iPad detected — switch to iOS mode if needed");
            } else {
                headline = T(L"Android 模式：請透過 USB-C 連接已開啟「USB 偵錯」的手機或平板",
                             L"Android Mode: Connect a phone or tablet with USB Debugging via USB-C");
            }
        }

        DrawRoundedRectGdi(mem_dc, local_rc, Scale(10, dpi), card_fill, card_border, 1);

        // Glowing rounded left accent bar
        RECT stripe{Scale(8, dpi), Scale(12, dpi), Scale(13, dpi), h - Scale(12, dpi)};
        DrawRoundedRectGdi(mem_dc, stripe, Scale(2, dpi), accent_color, accent_color, 0);

        // Right framed app icon badge
        int icon_sz = Scale(58, dpi);
        int badge_pad = Scale(10, dpi);
        int badge_sz = icon_sz + badge_pad * 2;
        int right_limit = icon_banner_ ? (w - badge_sz - Scale(24, dpi)) : (w - Scale(16, dpi));
        if (icon_banner_) {
            RECT icon_box{
                w - badge_sz - Scale(14, dpi),
                (h - badge_sz) / 2,
                w - Scale(14, dpi),
                (h + badge_sz) / 2,
            };
            DrawRoundedRectGdi(mem_dc, icon_box, Scale(12, dpi), RGB(13, 18, 26), card_border, 1);
            DrawIconEx(
                mem_dc,
                icon_box.left + badge_pad,
                icon_box.top + badge_pad,
                icon_banner_,
                icon_sz,
                icon_sz,
                0,
                nullptr,
                DI_NORMAL);
        }

        SetBkMode(mem_dc, TRANSPARENT);

        // Status chip pill + Hero headline
        HGDIOBJ old_font = SelectObject(mem_dc, font_small_);
        RECT chip_calc{0, 0, Scale(160, dpi), Scale(24, dpi)};
        DrawTextW(mem_dc, status_chip.c_str(), -1, &chip_calc, DT_CALCRECT | DT_SINGLELINE);
        int chip_w = static_cast<int>(chip_calc.right - chip_calc.left) + Scale(16, dpi);
        int chip_h = Scale(22, dpi);
        RECT chip_rc{Scale(24, dpi), Scale(15, dpi), Scale(24, dpi) + chip_w, Scale(15, dpi) + chip_h};
        DrawRoundedRectGdi(mem_dc, chip_rc, chip_h / 2, pill_bg, accent_color, 1);
        SetTextColor(mem_dc, accent_color);
        DrawTextW(mem_dc, status_chip.c_str(), -1, &chip_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(mem_dc, font_title_);
        SetTextColor(mem_dc, StudioTheme::kTextPrimary);
        RECT title_rc{chip_rc.right + Scale(10, dpi), Scale(11, dpi), right_limit, Scale(41, dpi)};
        DrawTextW(mem_dc, headline.c_str(), -1, &title_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        SelectObject(mem_dc, font_normal_);
        SetTextColor(mem_dc, RGB(203, 213, 225));

        std::wstring dshow_txt;
        if (health_.dshow == DshowRegState::Ready) {
            dshow_txt = T(L"• DirectShow 擷取卡：已註冊 (TJCap Video / Audio)",
                          L"• DirectShow Filter: Registered (TJCap Video / Audio)");
        } else if (health_.dshow == DshowRegState::PathMismatch) {
            dshow_txt = T(L"• DirectShow 擷取卡：路徑已變更（啟動時自動更新）",
                          L"• DirectShow Filter: Path Changed (Auto-updates on Start)");
        } else {
            dshow_txt = T(L"• DirectShow 擷取卡：尚未註冊（啟動時自動註冊）",
                          L"• DirectShow Filter: Not Registered (Auto-registers on Start)");
        }

        std::wstring engine_txt;
        if (is_android) {
            engine_txt = (health_.adb_runtime_ok && health_.server_jar_ok)
                             ? T(L"• Android 引擎 (ADB 零驅動過濾 + D3D11VA)：已就緒",
                                 L"• Android Engine (Zero-Filter ADB + D3D11VA): Ready")
                             : T(L"• Android 引擎：缺少 runtime 檔案",
                                 L"• Android Engine: Missing runtime files");
        } else {
            engine_txt = health_.libusb_service_ok
                             ? T(L"• iOS USB 過濾驅動 (libusb0)：已就緒",
                                 L"• iOS USB Filter Driver (libusb0): Ready")
                             : T(L"• iOS USB 過濾驅動 (libusb0)：待安裝",
                                 L"• iOS USB Filter Driver (libusb0): Pending");
            if (health_.hvci_enabled) {
                engine_txt += T(L"  ｜  HVCI 開啟", L"  |  HVCI ON");
            }
        }
        if (cached_update_.update_available) {
            engine_txt += std::wstring(T(L"  ｜  可更新至 ", L"  |  Update ")) +
                          Utf8ToWide(cached_update_.latest.tag_name);
        } else {
            engine_txt += std::wstring(T(L"  ｜  v", L"  |  v")) + IOS_VCAM_VER_DISPLAY_WSTR;
        }

        std::wstring speed_badge = FormatUsbSpeedBadgeWide(ActiveUsbSpeed(), lang_);
        std::wstring speed_suffix = speed_badge.empty() ? L"" : (L"  [" + speed_badge + L"]");

        std::wstring phone_txt;
        if (!is_android) {
            switch (health_.ios_usb) {
                case IosUsbState::PluggedReady:
                    phone_txt = std::wstring(T(L"• iOS USB 裝置：已連接", L"• iOS USB Device: Connected")) +
                                speed_suffix;
                    break;
                case IosUsbState::PluggedNeedFilter:
                    phone_txt = std::wstring(T(L"• iOS USB 裝置：已偵測（待掛載過濾層）",
                                               L"• iOS USB Device: Detected (Filter Pending)")) +
                                speed_suffix;
                    break;
                case IosUsbState::PluggedZadigConflict:
                    phone_txt = std::wstring(T(L"• iOS USB 裝置：與 ", L"• iOS USB Device: Conflict with ")) +
                                health_.ios_service_name +
                                T(L" 驅動衝突", L" driver");
                    break;
                case IosUsbState::PluggedDriverProblem:
                    phone_txt = std::wstring(T(L"• iOS USB 裝置：裝置管理員錯誤 Code ",
                                               L"• iOS USB Device: PnP Error Code ")) +
                                std::to_wstring(health_.ios_pnp_problem_code);
                    break;
                case IosUsbState::Unplugged:
                    phone_txt = T(L"• iOS USB 裝置：未連接", L"• iOS USB Device: Disconnected");
                    break;
            }
        } else {
            std::wstring model_tag = health_.android_device_desc.empty()
                                         ? L""
                                         : (L" (" + health_.android_device_desc + L")");
            switch (health_.android_usb) {
                case AndroidUsbState::PluggedReady:
                    phone_txt = std::wstring(T(L"• Android USB 裝置：已連線授權",
                                               L"• Android USB Device: Authorized")) +
                                model_tag + speed_suffix;
                    break;
                case AndroidUsbState::PluggedUnauthorized:
                    phone_txt = std::wstring(T(L"• Android USB 裝置：等待手機點選「允許 USB 偵錯」",
                                               L"• Android USB Device: Awaiting USB Debug Auth")) +
                                model_tag + speed_suffix;
                    break;
                case AndroidUsbState::PluggedNoUsbDebug:
                    phone_txt = std::wstring(T(L"• Android USB 裝置：已偵測（請開啟 USB 偵錯）",
                                               L"• Android USB Device: Detected (Enable USB Debugging)")) +
                                model_tag + speed_suffix;
                    break;
                case AndroidUsbState::PluggedOffline:
                    phone_txt = std::wstring(T(L"• Android USB 裝置：ADB 離線（建議重插線材）",
                                               L"• Android USB Device: ADB Offline (Replug Cable)")) +
                                model_tag + speed_suffix;
                    break;
                case AndroidUsbState::PluggedHardwareFault:
                    phone_txt = std::wstring(T(L"• Android USB 裝置：節點異常 Code ",
                                               L"• Android USB Device: Node Fault Code ")) +
                                std::to_wstring(health_.android_pnp_problem_code);
                    break;
                case AndroidUsbState::Unplugged:
                    phone_txt = T(L"• Android USB 裝置：未連接", L"• Android USB Device: Disconnected");
                    break;
            }
        }

        RECT line1{Scale(24, dpi), Scale(46, dpi), right_limit, Scale(68, dpi)};
        RECT line2{Scale(24, dpi), Scale(70, dpi), right_limit, Scale(92, dpi)};
        RECT line3{Scale(24, dpi), Scale(94, dpi), right_limit, Scale(116, dpi)};
        DrawTextW(mem_dc, dshow_txt.c_str(), -1, &line1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawTextW(mem_dc, engine_txt.c_str(), -1, &line2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawTextW(mem_dc, phone_txt.c_str(), -1, &line3, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        SelectObject(mem_dc, old_font);
        BitBlt(hdc, banner_rect_.left, banner_rect_.top, w, h, mem_dc, 0, 0, SRCCOPY);
        SelectObject(mem_dc, old_bmp);
        DeleteObject(mem_bmp);
        DeleteDC(mem_dc);
    }

    bool RunDriverSetupElevated(const wchar_t* arg_flag) {
        std::filesystem::path exe = base_dir_ / L"ios_vcam_driver_setup.exe";
        if (!std::filesystem::exists(exe)) {
            AppendLogLine(T(L"[錯誤] 找不到 ios_vcam_driver_setup.exe，請確認程式資料夾檔案完整！",
                            L"[Error] Missing ios_vcam_driver_setup.exe. Please verify all app files are extracted!"));
            MessageBoxW(
                hwnd_,
                T(L"找不到 ios_vcam_driver_setup.exe，請確認完整安裝或解壓縮 TJCap 資料夾！",
                  L"ios_vcam_driver_setup.exe was not found. Please reinstall or extract the full TJCap folder!"),
                T(L"缺少檔案", L"Missing File"),
                MB_ICONERROR | MB_OK);
            return false;
        }

        AppendLogLine(
            std::wstring(T(L"[系統] 正在請求系統管理員權限執行 ios_vcam_driver_setup.exe ",
                           L"[System] Requesting administrator elevation for ios_vcam_driver_setup.exe ")) +
            arg_flag + L" ...");

        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.hwnd = hwnd_;
        sei.lpVerb = L"runas";
        sei.lpFile = exe.c_str();
        sei.lpParameters = arg_flag;
        sei.lpDirectory = base_dir_.c_str();
        sei.nShow = SW_HIDE;

        driver_setup_in_progress_ = true;
        if (!ShellExecuteExW(&sei)) {
            driver_setup_in_progress_ = false;
            DWORD err = GetLastError();
            if (err == ERROR_CANCELLED) {
                AppendLogLine(T(L"[取消] 使用者取消了管理員權限授權 (UAC)。",
                                L"[Cancelled] Administrator elevation (UAC) was cancelled by user."));
            } else {
                AppendLogLine(
                    std::wstring(T(L"[錯誤] 無法啟動安裝輔助程式 (錯誤碼 ",
                                   L"[Error] Failed to launch driver setup helper (error ")) +
                    std::to_wstring(err) + L").");
            }
            return false;
        }

        if (sei.hProcess) {
            while (WaitForSingleObject(sei.hProcess, 50) == WAIT_TIMEOUT) {
                MSG msg{};
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            DWORD exit_code = 1;
            GetExitCodeProcess(sei.hProcess, &exit_code);
            CloseHandle(sei.hProcess);
            // Allow Windows PnP a short settle window after device-node restart before probing hub speed
            Sleep(350);
            driver_setup_in_progress_ = false;
            RefreshHealthAndUi(true);
            if (exit_code == 0) {
                AppendLogLine(T(L"[完成] 驅動過濾層、虛擬擷取卡與 ADB 服務已設定完成。",
                                L"[Done] Driver filter, virtual capture card & ADB service configured."));
                return true;
            }
            if (exit_code == 2) {
                RecordDiagnosticFault(
                    DiagCode::E205_UsbDriverBlockedOrCodeError,
                    DiagSeverity::Critical,
                    T(L"掛載 libusb0 後裝置節點啟動異常（常見於 Windows 核心隔離 HVCI 封鎖），已自動回滾過濾層。",
                      L"USB node failed to start after attaching libusb0 (often blocked by HVCI). Filter auto-rolled back."),
                    true);
                return false;
            }
            if (exit_code == 3) {
                RecordDiagnosticFault(
                    DiagCode::E201_ZadigDriverConflict,
                    DiagSeverity::Critical,
                    T(L"父裝置已被 Zadig (WinUSB / libusbK / libusb0) 覆蓋，已略過掛載以避免驅動堆疊衝突。",
                      L"Parent device uses Zadig (WinUSB / libusbK / libusb0); skipped UpperFilter to avoid conflict."),
                    true);
                return false;
            }
            AppendLogLine(
                std::wstring(T(L"[警告] 設定程式回傳代碼 ", L"[Warning] Driver setup exited with code ")) +
                std::to_wstring(exit_code) + L".");
            return false;
        }
        driver_setup_in_progress_ = false;
        RefreshHealthAndUi(true);
        return true;
    }

    std::wstring GetLogTextWide() const {
        if (!edit_log_) return {};
        int len = GetWindowTextLengthW(edit_log_);
        if (len <= 0) return {};
        std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
        int copied = GetWindowTextW(edit_log_, buf.data(), len + 1);
        if (copied <= 0) return {};
        buf.resize(static_cast<size_t>(copied));
        return buf;
    }

    void UpdateDiagnosticsButtonBadge() {
        if (btn_diagnostics_) {
            if (recent_faults_.empty()) {
                SetWindowTextW(btn_diagnostics_, T(L"系統診斷", L"Diagnostics"));
                SetModernButtonVariant(btn_diagnostics_, ModernBtnVariant::Secondary);
            } else {
                std::wstring lbl = std::wstring(T(L"系統診斷 (", L"Issues (")) +
                                   std::to_wstring(recent_faults_.size()) + L")";
                SetWindowTextW(btn_diagnostics_, lbl.c_str());
                SetModernButtonVariant(btn_diagnostics_, ModernBtnVariant::WarningTint);
            }
            InvalidateRect(btn_diagnostics_, nullptr, FALSE);
        }
        if (hwnd_) {
            InvalidateRect(hwnd_, &telemetry_rect_, FALSE);
            InvalidateRect(hwnd_, &banner_rect_, FALSE);
        }
    }

    void OpenDiagnosticsModal() {
        if (!hwnd_ || shutting_down_.load(std::memory_order_acquire)) return;
        UINT dpi = GetSystemDpiSafe(hwnd_);
        DiagnosticsModalWindow dlg(
            hinst_,
            hwnd_,
            base_dir_,
            dpi,
            lang_,
            font_normal_,
            font_bold_,
            font_title_,
            font_mono_,
            icon_small_,
            platform_mode_,
            ios_usb_speed_,
            android_usb_speed_,
            telem_snap_,
            recent_faults_,
            GetLogTextWide(),
            GetSessionTraceTextWide(),
            host_running_.load(std::memory_order_acquire),
            [this]() {
                health_ = ProbeSystemHealth(base_dir_, true, true);
                return health_;
            },
            [this]() {
                if (host_running_.load(std::memory_order_acquire)) {
                    StopHostProcess();
                }
                return RunDriverSetupElevated(L"--install");
            },
            [this]() {
                recent_faults_.clear();
                UpdateDiagnosticsButtonBadge();
            });
        dlg.RunModal();
    }

    void RecordDiagnosticFault(
        DiagCode code,
        DiagSeverity sev,
        const std::wstring& detail,
        bool auto_open_modal = false) {
        if (code == DiagCode::None) return;

        bool duplicate_tail = (!recent_faults_.empty() &&
                               recent_faults_.back().code == code &&
                               recent_faults_.back().detail_wide == detail);
        if (duplicate_tail) {
            recent_faults_.back().timestamp_str = CurrentLocalTimeShortWide();
            recent_faults_.back().severity = std::max(recent_faults_.back().severity, sev);
        } else {
            constexpr size_t kMaxStoredFaults = 25;
            if (recent_faults_.size() >= kMaxStoredFaults) {
                recent_faults_.erase(recent_faults_.begin());
            }
            recent_faults_.push_back(DiagEventRecord{
                code,
                sev,
                CurrentLocalTimeShortWide(),
                detail,
            });

            const auto& spec = LookupDiagSpec(code, lang_);
            AppendLogLine(
                std::wstring(T(L"[診斷 ", L"[Fault ")) + Utf8ToWide(spec.code_str) + L"] " +
                Utf8ToWide(spec.title_utf8) + L" — " + detail +
                T(L"（開啟「系統診斷」查看處理步驟）",
                  L" (Open 'Diagnostics' for steps)"));
        }

        UpdateDiagnosticsButtonBadge();
        if (auto_open_modal && !shutting_down_.load(std::memory_order_acquire)) {
            OpenDiagnosticsModal();
        }
    }

    void StartHostProcess(bool mock_mode) {
        if (host_running_.load(std::memory_order_acquire)) {
            return;
        }

        const bool is_android = (platform_mode_ == DevicePlatformMode::Android);
        health_ = ProbeSystemHealth(base_dir_, !mock_mode, !mock_mode && is_android);
        if (!health_.missing_core_files.empty()) {
            std::wstring missing_list;
            for (size_t i = 0; i < health_.missing_core_files.size(); ++i) {
                if (i > 0) missing_list += L", ";
                missing_list += health_.missing_core_files[i];
            }
            RecordDiagnosticFault(
                DiagCode::E101_MissingCoreFiles,
                DiagSeverity::Critical,
                std::wstring(T(L"缺少必要檔案：", L"Missing required files: ")) + missing_list + L".",
                true);
            return;
        }

        if (!mock_mode && !health_.mf_h264_ok) {
            RecordDiagnosticFault(
                DiagCode::E103_MissingMediaFoundation,
                DiagSeverity::Critical,
                T(L"缺少 mfplat.dll 或 msmpeg2vdec.dll（Windows N / KN 版需安裝 Media Feature Pack）。",
                  L"Missing mfplat.dll or msmpeg2vdec.dll (install Media Feature Pack on Windows N/KN)."),
                true);
            return;
        }

        std::filesystem::path host_exe = base_dir_ / L"ios_vcam_host.exe";
        if (mock_mode) {
            if (health_.dshow != DshowRegState::Ready) {
                if (!RunDriverSetupElevated(L"--install")) return;
            }
        } else if (!is_android) {
            // iOS pre-flight checks
            if (health_.ios_usb == IosUsbState::PluggedZadigConflict) {
                RecordDiagnosticFault(
                    DiagCode::E201_ZadigDriverConflict,
                    DiagSeverity::Critical,
                    std::wstring(T(L"父裝置驅動已被 ", L"Composite parent replaced by ")) +
                        health_.ios_service_name +
                        T(L" 取代，無法開啟 Apple 媒體通道。", L"; Apple media channel unavailable."),
                    true);
                return;
            }
            if (health_.ios_usb == IosUsbState::PluggedDriverProblem) {
                RecordDiagnosticFault(
                    DiagCode::E205_UsbDriverBlockedOrCodeError,
                    DiagSeverity::Critical,
                    std::wstring(T(L"iOS USB 節點回報錯誤 Code ", L"iOS USB node PnP error Code ")) +
                        std::to_wstring(health_.ios_pnp_problem_code) + L".",
                    true);
                return;
            }
            if (!health_.apple_service_running) {
                AppendLogLine(T(
                    L"[配對] 使用內建免 iTunes 配對引擎（首次連接請在手機點選「信任」）。",
                    L"[Pairing] Using standalone pairing engine (tap 'Trust' on device if prompted)."));
            }
            bool needs_install = (health_.dshow != DshowRegState::Ready) ||
                                 !health_.libusb_service_ok ||
                                 (health_.ios_usb == IosUsbState::PluggedNeedFilter);
            if (needs_install) {
                if (!RunDriverSetupElevated(L"--install")) return;
            }
            if (health_.ios_usb == IosUsbState::Unplugged) {
                AppendLogLine(T(
                    L"[提示] 尚未連接 iOS 裝置，等待 USB 插入中（首次連接該裝置請在插入後點一次「修復驅動」）。",
                    L"[Info] Waiting for iOS USB connection (click 'Repair Driver' once for a new device)."));
            } else {
                RefreshHealthAndUi(false);
            }
        } else {
            // Android pre-flight checks
            LRESULT conn_idx = SendMessageW(combo_android_conn_, CB_GETCURSEL, 0, 0);
            if (conn_idx != 1 && !health_.missing_android_files.empty()) {
                std::wstring missing_list;
                for (size_t i = 0; i < health_.missing_android_files.size(); ++i) {
                    if (i > 0) missing_list += L", ";
                    missing_list += health_.missing_android_files[i];
                }
                RecordDiagnosticFault(
                    DiagCode::E101_MissingCoreFiles,
                    DiagSeverity::Critical,
                    std::wstring(T(L"缺少 Android 元件：", L"Missing Android runtime files: ")) + missing_list + L".",
                    true);
                return;
            }
            if (health_.android_usb == AndroidUsbState::PluggedHardwareFault) {
                RecordDiagnosticFault(
                    DiagCode::E205_UsbDriverBlockedOrCodeError,
                    DiagSeverity::Critical,
                    std::wstring(T(L"Android USB 節點回報錯誤 Code ", L"Android USB node fault Code ")) +
                        std::to_wstring(health_.android_pnp_problem_code) + L".",
                    true);
                return;
            }
            if (health_.dshow != DshowRegState::Ready) {
                if (!RunDriverSetupElevated(L"--install")) return;
            }
            if (health_.android_usb == AndroidUsbState::Unplugged) {
                AppendLogLine(T(
                    L"[提示] 尚未連接 Android 裝置，等待 USB-C 插入中（插上已開 USB 偵錯的手機後即會自動出畫）。",
                    L"[Info] Waiting for Android USB-C device (enable USB Debugging to connect automatically)."));
            } else if (health_.android_usb == AndroidUsbState::PluggedNoUsbDebug && conn_idx != 1) {
                AppendLogLine(T(
                    L"[提醒] 已偵測 Android USB，但手機尚未開啟「開發者選項 -> USB 偵錯」（開啟後自動連上）。",
                    L"[Notice] Android USB detected without USB Debugging — enable Developer Options -> USB Debugging."));
            } else if (health_.android_usb == AndroidUsbState::PluggedUnauthorized && conn_idx != 1) {
                AppendLogLine(T(
                    L"[提醒] 請在手機螢幕點選「一律允許 USB 偵錯」，授權後即會開始擷取。",
                    L"[Notice] Tap 'Always allow USB debugging' on your Android device to start streaming."));
            }
        }

        // Ensure no background USB/ADB probe overlaps with launching ios_vcam_host.exe
        if (health_probe_thread_.joinable()) {
            health_probe_thread_.join();
        }

        std::wstring event_name = L"Local\\TJCapGuiStop_" + std::to_wstring(GetCurrentProcessId()) +
                                  L"_" + std::to_wstring(GetTickCount64());
        HANDLE hStopEvt = CreateEventW(nullptr, TRUE, FALSE, event_name.c_str());
        if (!hStopEvt) {
            AppendLogLine(T(L"[錯誤] 無法建立跨行程控制事件。", L"[Error] Failed to create IPC stop event."));
            return;
        }

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE read_pipe = nullptr, write_pipe = nullptr;
        if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
            CloseHandle(hStopEvt);
            return;
        }
        SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

        std::wstring cmd = L"\"" + host_exe.wstring() + L"\" --stop-event " + event_name;
        cmd += is_android ? L" --platform android" : L" --platform ios";

        LRESULT res_idx = SendMessageW(combo_res_mode_, CB_GETCURSEL, 0, 0);
        std::wstring chosen_res_label = T(L"預設上限", L"Default Cap");
        if (res_idx >= 0 && static_cast<size_t>(res_idx) < res_options_.size()) {
            cmd += res_options_[static_cast<size_t>(res_idx)].cli_args;
            chosen_res_label = res_options_[static_cast<size_t>(res_idx)].label;
        } else {
            cmd += L" --res native --max-dim 2560";
        }

        bool suppress_pc_audio = false;
        if (mock_mode) {
            cmd += L" --mock";
        } else if (!is_android) {
            LRESULT bar_idx = SendMessageW(combo_status_bar_, CB_GETCURSEL, 0, 0);
            cmd += (bar_idx == 1) ? L" --mode clean" : L" --mode valeria";
            if (!hw_decode_enabled_) {
                cmd += L" --sw-decode";
            }
        } else {
            LRESULT conn_idx = SendMessageW(combo_android_conn_, CB_GETCURSEL, 0, 0);
            if (conn_idx == 1) {
                cmd += L" --conn aoa";
            } else if (conn_idx == 2) {
                cmd += L" --conn auto";
            } else {
                cmd += L" --conn adb";
            }

            LRESULT fps_idx = SendMessageW(combo_android_fps_, CB_GETCURSEL, 0, 0);
            if (fps_idx == 1) {
                cmd += L" --fps 120 --orient lock";
            } else if (fps_idx == 2) {
                cmd += L" --fps 60 --orient auto";
            } else {
                cmd += L" --fps 60 --orient lock";
            }

            LRESULT phone_aud_idx = SendMessageW(combo_android_phone_audio_, CB_GETCURSEL, 0, 0);
            if (phone_aud_idx == 4) {
                cmd += L" --media-audio-output";
            } else if (phone_aud_idx == 1 || phone_aud_idx == CB_ERR) {
                cmd += L" --mute-phone-audio";
            } else if (phone_aud_idx == 2) {
                cmd += L" --phone-audio-dup";
            } else if (phone_aud_idx == 3) {
                cmd += L" --no-device-audio";
                suppress_pc_audio = true;
            } else {
                cmd += L" --mute-phone-audio-output";
                if (conn_idx == 1) {
                    AppendLogLine(T(
                        L"[音訊提示] AOA 免偵錯模式受系統限制無法自動靜音手機喇叭；若需僅電腦發聲與遊戲開麥防切道請改用 ADB 模式。",
                        L"[Audio Tip] AOA mode cannot auto-mute the phone speaker or lock game-mic routing; use ADB mode."));
                }
            }

            if (!hw_decode_enabled_) {
                cmd += L" --sw-decode";
            }
        }

        if (suppress_pc_audio) {
            cmd += L" --no-audio-route";
        } else {
            LRESULT aud_idx = SendMessageW(combo_audio_, CB_GETCURSEL, 0, 0);
            if (aud_idx >= 0 && static_cast<size_t>(aud_idx) < audio_endpoint_matches_.size()) {
                const std::wstring& choice = audio_endpoint_matches_[static_cast<size_t>(aud_idx)];
                if (choice == L"__NONE__") {
                    cmd += L" --no-audio-route";
                } else if (choice != L"__AUTO__") {
                    cmd += L" --audio-out \"" + choice + L"\"";
                }
            }
        }

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdOutput = write_pipe;
        si.hStdError = write_pipe;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
        cmd_buf.push_back(L'\0');

        user_stopping_host_.store(false, std::memory_order_release);
        session_critical_fault_seen_ = false;

        BOOL ok = CreateProcessW(
            host_exe.c_str(),
            cmd_buf.data(),
            nullptr,
            nullptr,
            TRUE,
            CREATE_NO_WINDOW,
            nullptr,
            base_dir_.c_str(),
            &si,
            &pi);

        CloseHandle(write_pipe);

        if (!ok) {
            DWORD err = GetLastError();
            CloseHandle(read_pipe);
            CloseHandle(hStopEvt);
            RecordDiagnosticFault(
                DiagCode::E503_HostUnexpectedExit,
                DiagSeverity::Critical,
                std::wstring(T(L"無法啟動 ios_vcam_host.exe（錯誤碼 ",
                               L"Failed to launch ios_vcam_host.exe (error ")) +
                    std::to_wstring(err) + L").",
                true);
            return;
        }

        CloseHandle(pi.hThread);
        {
            std::lock_guard<std::mutex> lk(proc_mtx_);
            host_process_ = pi.hProcess;
            host_stop_event_ = hStopEvt;
        }
        running_mock_ = mock_mode;
        host_running_.store(true, std::memory_order_release);
        fps_history_.clear();
        mbps_history_.clear();
        UpdateUiFromHealth();
        TickTelemetryDashboard(true);

        if (mock_mode) {
            AppendLogLine(T(
                L"[啟動] 測試畫面模式（彩條 + 48kHz 測試音）",
                L"[Start] Test pattern mode (Color Bars + 48kHz Tone)"));
        } else {
            AppendLogLine(
                std::wstring(is_android ? T(L"[啟動] Android 有線擷取（解析度：",
                                            L"[Start] Android wired capture (Resolution: ")
                                        : T(L"[啟動] iOS 有線擷取（解析度：",
                                            L"[Start] iOS wired capture (Resolution: ")) +
                chosen_res_label + L")");
        }

        if (log_reader_thread_.joinable()) {
            log_reader_thread_.join();
        }
        log_reader_thread_ = std::thread([this, read_pipe, hProc = pi.hProcess]() {
            auto dispatch_line = [this](const std::string& raw_line) {
                if (raw_line.empty()) return;
                ParsedDiagEvent pev;
                if (ParseHostDiagLine(raw_line, pev)) {
                    auto* heap_ev = new ParsedDiagEvent(std::move(pev));
                    if (!PostMessageW(hwnd_, kWmHostDiagEvent, 0, reinterpret_cast<LPARAM>(heap_ev))) {
                        delete heap_ev;
                    }
                } else {
                    PostLogFromWorker(Utf8ToWide(raw_line));
                }
            };

            char buf[1024];
            std::string pending;
            DWORD bytes_read = 0;
            while (ReadFile(read_pipe, buf, sizeof(buf) - 1, &bytes_read, nullptr) && bytes_read > 0) {
                pending.append(buf, bytes_read);
                size_t nl = 0;
                while ((nl = pending.find('\n')) != std::string::npos) {
                    std::string line = pending.substr(0, nl);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    pending.erase(0, nl + 1);
                    dispatch_line(line);
                }
            }
            if (!pending.empty()) {
                if (pending.back() == '\r') pending.pop_back();
                dispatch_line(pending);
            }
            CloseHandle(read_pipe);
            WaitForSingleObject(hProc, 3000);
            DWORD exit_code = 0;
            if (!GetExitCodeProcess(hProc, &exit_code) || exit_code == STILL_ACTIVE) {
                exit_code = 0;
            }
            bool manual_stop = user_stopping_host_.load(std::memory_order_acquire);
            PostMessageW(hwnd_, kWmHostExited, static_cast<WPARAM>(exit_code), manual_stop ? 1 : 0);
        });
    }

    void StopHostProcess() {
        user_stopping_host_.store(true, std::memory_order_release);

        HANDLE hProc = nullptr;
        HANDLE hEvt = nullptr;
        {
            std::lock_guard<std::mutex> lk(proc_mtx_);
            hProc = host_process_;
            hEvt = host_stop_event_;
            host_process_ = nullptr;
            host_stop_event_ = nullptr;
        }

        if (hEvt) {
            SetEvent(hEvt);
        }
        if (hProc) {
            // Generous 5s window so host always restores standard USBMux / ADB state cleanly
            if (WaitForSingleObject(hProc, 5000) == WAIT_TIMEOUT) {
                TerminateProcess(hProc, 0);
            }
        }
        if (log_reader_thread_.joinable()) {
            log_reader_thread_.join();
        }
        if (hProc) {
            CloseHandle(hProc);
        }
        if (hEvt) {
            CloseHandle(hEvt);
        }
        host_running_.store(false, std::memory_order_release);
        running_mock_ = false;
        fps_history_.clear();
        mbps_history_.clear();
        UpdateUiFromHealth();
        StartAsyncHealthProbe(true);
        TickInlinePreview(true);
        TickTelemetryDashboard(true);
    }

    void OpenCompanionApkFolder() {
        std::filesystem::path apk_path = ResolveCompanionApkPath(base_dir_);
        std::error_code ec;
        if (!apk_path.empty() && std::filesystem::exists(apk_path, ec)) {
            std::wstring param = L"/select,\"" + apk_path.wstring() + L"\"";
            ShellExecuteW(hwnd_, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL);
            AppendLogLine(
                std::wstring(T(L"[Companion APK] 已開啟檔案位置：", L"[Companion APK] Revealed file: ")) +
                apk_path.wstring());
            return;
        }
        MessageBoxW(
            hwnd_,
            T(L"找不到 companion\\" IOS_VCAM_COMPANION_APK_NAME_W L"。\r\n\r\n"
              L"預設 ADB 直連模式不需要安裝手機端 App；如需免 USB 偵錯備援，請從 GitHub Releases 下載 Companion APK。",
              L"companion\\" IOS_VCAM_COMPANION_APK_NAME_W L" was not found.\r\n\r\n"
              L"The default ADB mode needs no phone app. For no-USB-debugging fallback, download the Companion APK from GitHub Releases."),
            T(L"TJCap Companion APK", L"TJCap Companion APK"),
            MB_ICONINFORMATION | MB_OK);
    }

    void ShowAndCopyObsGuide() {
        const wchar_t* guide = T(
            L"OBS Studio 設定步驟（iOS / Android 共用單一擷取卡）：\r\n\r\n"
            L"1. 於本程式上方選擇「iOS」或「Android」，連接裝置並點擊「開始擷取」。\r\n"
            L"   （若僅需外接螢幕顯示，點右下角「獨立視窗」按 F11 即可，無須開啟 OBS）\r\n"
            L"2. 在 OBS 新增「視訊擷取裝置」-> 選擇 TJCap (Video)。\r\n"
            L"3.「解析度/FPS 類型」維持「裝置預設值」，即會自動套用裝置原始比例。\r\n"
            L"   （若先開啟 OBS 才啟動擷取，在來源按一次「停用 -> 啟用」即可更新比例）\r\n"
            L"4. 捲動至底部勾選「使用自訂音訊裝置」-> 選擇 TJCap (Audio)。\r\n\r\n"
            L"已複製裝置名稱至剪貼簿：TJCap (Video)",
            L"OBS Studio Setup (Shared Capture Card for iOS & Android):\r\n\r\n"
            L"1. Choose 'iOS' or 'Android' above, connect your device, and click 'Start Capture'.\r\n"
            L"   (For standalone viewing without OBS, click 'Popout' and press F11.)\r\n"
            L"2. In OBS, add a 'Video Capture Device' -> select TJCap (Video).\r\n"
            L"3. Keep 'Resolution/FPS Type' on 'Device Default' for native aspect ratio.\r\n"
            L"   (If OBS was opened beforehand, click Deactivate -> Activate once.)\r\n"
            L"4. Check 'Use custom audio device' at the bottom -> select TJCap (Audio).\r\n\r\n"
            L"Copied to clipboard: TJCap (Video)");

        CopyWideTextToClipboard(hwnd_, L"TJCap (Video)");
        MessageBoxW(
            hwnd_,
            guide,
            T(L"TJCap — OBS 設定", L"TJCap — OBS Setup"),
            MB_ICONINFORMATION | MB_OK);
    }

    void OpenUpdateDialog(const UpdateCheckResult& info) {
        UINT dpi = GetSystemDpiSafe(hwnd_);
        UpdateModalWindow dlg(
            hinst_,
            hwnd_,
            base_dir_,
            info,
            dpi,
            lang_,
            font_normal_,
            font_bold_,
            font_title_,
            font_mono_,
            icon_small_,
            [this]() {
                if (host_running_.load(std::memory_order_acquire)) {
                    StopHostProcess();
                }
            });
        if (dlg.RunModal()) {
            AppendLogLine(T(L"[更新] 已啟動更新程序，正在關閉視窗...",
                            L"[Update] Updater launched — closing window..."));
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        }
    }

    void StartAsyncUpdateCheck(bool manual_trigger) {
        if (checking_update_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        if (manual_trigger) {
            SetWindowTextW(btn_update_, T(L"檢查中...", L"Checking..."));
            EnableWindow(btn_update_, FALSE);
            AppendLogLine(T(L"[更新] 正在檢查 GitHub Releases 最新版本...",
                            L"[Update] Checking GitHub Releases..."));
        }

        if (update_check_thread_.joinable()) {
            update_check_thread_.join();
        }

        HWND target_hwnd = hwnd_;
        update_check_thread_ = std::thread([this, target_hwnd, manual_trigger]() {
            UpdateCheckResult res = CheckGitHubLatestRelease(
                IOS_VCAM_GITHUB_OWNER, IOS_VCAM_GITHUB_REPO, IOS_VCAM_VER_DISPLAY_STR);
            if (shutting_down_.load(std::memory_order_acquire)) {
                checking_update_.store(false, std::memory_order_release);
                return;
            }
            auto* heap_res = new UpdateCheckResult(std::move(res));
            if (!PostMessageW(
                    target_hwnd,
                    kWmUpdateCheckDone,
                    manual_trigger ? 1 : 0,
                    reinterpret_cast<LPARAM>(heap_res))) {
                delete heap_res;
                checking_update_.store(false, std::memory_order_release);
            }
        });
    }

    void OnUpdateCheckCompleted(bool manual_trigger, const UpdateCheckResult& res) {
        checking_update_.store(false, std::memory_order_release);
        if (!host_running_.load(std::memory_order_acquire)) {
            EnableWindow(btn_update_, TRUE);
        }

        if (!res.ok) {
            std::wstring restore_lbl = cached_update_.update_available
                                           ? (std::wstring(T(L"升級 ", L"Update ")) +
                                              Utf8ToWide(cached_update_.latest.tag_name))
                                           : std::wstring(T(L"檢查更新", L"Check Update"));
            SetWindowTextW(btn_update_, restore_lbl.c_str());

            if (manual_trigger) {
                std::wstring werr = Utf8ToWide(res.error_message);
                AppendLogLine(std::wstring(T(L"[更新失敗] ", L"[Update Error] ")) + werr);
                std::wstring prompt =
                    std::wstring(T(L"無法取得 GitHub Releases 版本資訊：\r\n",
                                   L"Failed to query GitHub Releases:\r\n")) +
                    werr +
                    T(L"\r\n\r\n是否開啟 GitHub Releases 網頁查看？",
                      L"\r\n\r\nOpen GitHub Releases in your browser instead?");
                if (MessageBoxW(
                        hwnd_,
                        prompt.c_str(),
                        T(L"檢查更新失敗", L"Update Check Failed"),
                        MB_ICONWARNING | MB_YESNO) == IDYES) {
                    ShellExecuteW(
                        hwnd_,
                        L"open",
                        L"https://github.com/" IOS_VCAM_GITHUB_OWNER_W L"/" IOS_VCAM_GITHUB_REPO_W L"/releases/latest",
                        nullptr,
                        nullptr,
                        SW_SHOWNORMAL);
                }
            }
            return;
        }

        cached_update_ = res;
        if (!res.update_available) {
            SetWindowTextW(btn_update_, T(L"檢查更新", L"Check Update"));
            SetModernButtonVariant(btn_update_, ModernBtnVariant::Secondary);
            InvalidateRect(hwnd_, &banner_rect_, FALSE);
            AppendLogLine(
                std::wstring(T(L"[更新] 目前已是最新版本 (v", L"[Update] Up to date (v")) +
                IOS_VCAM_VER_DISPLAY_WSTR + L").");

            if (manual_trigger) {
                std::wstring msg =
                    std::wstring(T(L"目前版本 v", L"Current version v")) +
                    IOS_VCAM_VER_DISPLAY_WSTR +
                    T(L" 已是最新版本。\r\n\r\n• GitHub 最新版本：", L" is up to date.\r\n\r\n• Latest on GitHub: ") +
                    Utf8ToWide(res.latest.tag_name) + L"\r\n" +
                    (res.latest.published_at.empty()
                         ? L""
                         : (std::wstring(T(L"• 發布時間：", L"• Published: ")) +
                            Utf8ToWide(res.latest.published_at) + L"\r\n")) +
                    T(L"\r\n是否開啟 GitHub Releases 網頁查看更新紀錄？",
                      L"\r\nOpen GitHub Releases in your browser?");
                if (MessageBoxW(
                        hwnd_,
                        msg.c_str(),
                        T(L"檢查更新", L"Up to Date"),
                        MB_ICONINFORMATION | MB_YESNO) == IDYES) {
                    OpenSafeGitHubWebUrl(hwnd_, res.latest.html_url);
                }
            }
            return;
        }

        std::wstring up_lbl = std::wstring(T(L"升級 ", L"Update ")) + Utf8ToWide(res.latest.tag_name);
        SetWindowTextW(btn_update_, up_lbl.c_str());
        SetModernButtonVariant(btn_update_, ModernBtnVariant::AccentTint);
        InvalidateRect(hwnd_, &banner_rect_, FALSE);
        AppendLogLine(
            std::wstring(T(L"[更新] 發現新版本 ",
                           L"[Update] New release ")) +
            Utf8ToWide(res.latest.tag_name) +
            T(L"，點擊「", L" available — click '") + up_lbl +
            T(L"」可下載升級。", L"' to install."));

        if (manual_trigger && !host_running_.load(std::memory_order_acquire)) {
            OpenUpdateDialog(cached_update_);
        }
    }

    void ShowInlineToast(const std::wstring& text, uint64_t duration_ms = 2400) {
        inline_toast_text_ = text;
        inline_toast_until_ms_ = GetTickCount64() + duration_ms;
        if (hwnd_) {
            InvalidateRect(hwnd_, &preview_rect_, FALSE);
        }
    }

    void TickInlinePreview(bool force) {
        if (!hwnd_ || IsIconic(hwnd_)) return;

        bool toast_expired = (!inline_toast_text_.empty() && GetTickCount64() >= inline_toast_until_ms_);
        if (toast_expired) {
            inline_toast_text_.clear();
        }

        if (!inline_preview_enabled_) {
            if (inline_has_frame_ || toast_expired) {
                inline_has_frame_ = false;
                inline_last_seq_ = 0;
                inline_bgra_.clear();
                InvalidateRect(hwnd_, &preview_rect_, FALSE);
            }
            return;
        }

        uint32_t pw = static_cast<uint32_t>(std::max<LONG>(4, (preview_rect_.right - preview_rect_.left) - 2));
        uint32_t ph = static_cast<uint32_t>(std::max<LONG>(4, (preview_rect_.bottom - preview_rect_.top) - 2));

        if (!preview_shm_.IsOpen()) {
            preview_shm_.Open(kDefaultShmName);
        }

        bool updated = false;
        uint32_t fit_w = 0, fit_h = 0, sw = 0, sh = 0, kbps = 0;
        bool alive = preview_shm_.ReadLatestPreviewBGRA32(
            pw,
            ph,
            force || inline_force_refresh_,
            inline_last_seq_,
            inline_bgra_,
            fit_w,
            fit_h,
            sw,
            sh,
            &updated,
            &kbps);
        inline_force_refresh_ = false;

        if (alive) {
            bool state_changed = (!inline_has_frame_ || sw != inline_src_w_ || sh != inline_src_h_);
            inline_has_frame_ = true;
            inline_fit_w_ = fit_w;
            inline_fit_h_ = fit_h;
            inline_src_w_ = sw;
            inline_src_h_ = sh;
            inline_bitrate_kbps_ = kbps;
            if (updated || state_changed || toast_expired) {
                InvalidateRect(hwnd_, &preview_rect_, FALSE);
            }
        } else if (inline_has_frame_ || toast_expired) {
            inline_has_frame_ = false;
            inline_last_seq_ = 0;
            inline_src_w_ = 0;
            inline_src_h_ = 0;
            inline_bitrate_kbps_ = 0;
            InvalidateRect(hwnd_, &preview_rect_, FALSE);
        }
    }

    void TickTelemetryDashboard(bool force) {
        if (!hwnd_ || IsIconic(hwnd_)) return;

        if (!telemetry_shm_.IsOpen()) {
            telemetry_shm_.Open(kDefaultShmName);
        }

        StreamHealthSnapshot prev = telem_snap_;
        bool ok = telemetry_shm_.ReadStreamHealth(telem_snap_);
        if (!ok && host_running_.load(std::memory_order_acquire)) {
            telem_snap_ = StreamHealthSnapshot{};
            telem_snap_.active = true;
            telem_snap_.waiting_first_frame = true;
            telem_snap_.grade = StreamHealthGrade::WaitingStream;
        }

        constexpr size_t kMaxSparkSamples = 28;
        if (telem_snap_.active && !telem_snap_.waiting_first_frame) {
            fps_history_.push_back(telem_snap_.fps);
            if (fps_history_.size() > kMaxSparkSamples) {
                fps_history_.erase(fps_history_.begin());
            }
            mbps_history_.push_back(telem_snap_.bitrate_mbps);
            if (mbps_history_.size() > kMaxSparkSamples) {
                mbps_history_.erase(mbps_history_.begin());
            }
        } else if (!telem_snap_.active && (!fps_history_.empty() || !mbps_history_.empty())) {
            fps_history_.clear();
            mbps_history_.clear();
        }

        if (force || telem_snap_.active || prev.active != telem_snap_.active ||
            prev.grade != telem_snap_.grade) {
            InvalidateRect(hwnd_, &telemetry_rect_, FALSE);
            if (inline_preview_enabled_ && inline_has_frame_) {
                InvalidateRect(hwnd_, &preview_rect_, FALSE);
            }
        }
    }

    void PaintSectionCards(HDC hdc) {
        UINT dpi = GetSystemDpiSafe(hwnd_);
        const int rad = Scale(10, dpi);

        // Preferences Card with clean section title & subtle separator line
        DrawRoundedRectGdi(hdc, pref_card_rect_, rad, StudioTheme::kBgCard, StudioTheme::kBorderSubtle, 1);
        {
            SetBkMode(hdc, TRANSPARENT);
            HGDIOBJ old_f = SelectObject(hdc, font_small_);
            SetTextColor(hdc, StudioTheme::kTextSecondary);
            RECT hdr_rc{
                pref_card_rect_.left + Scale(16, dpi),
                pref_card_rect_.top + Scale(7, dpi),
                pref_card_rect_.right - Scale(16, dpi),
                pref_card_rect_.top + Scale(25, dpi),
            };
            DrawTextW(
                hdc,
                T(L"擷取、音訊與介面設定",
                  L"Capture, Audio & Interface"),
                -1,
                &hdr_rc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(hdc, old_f);

            RECT div_rc{
                pref_card_rect_.left + Scale(14, dpi),
                pref_card_rect_.top + Scale(27, dpi),
                pref_card_rect_.right - Scale(14, dpi),
                pref_card_rect_.top + Scale(28, dpi),
            };
            HBRUSH div_br = CreateSolidBrush(StudioTheme::kDivider);
            FillRect(hdc, &div_rc, div_br);
            DeleteObject(div_br);
        }

        // Quick Control Dock Card
        DrawRoundedRectGdi(hdc, act_card_rect_, rad, StudioTheme::kBgCard, StudioTheme::kBorderSubtle, 1);

        // Recessed Dark Log Console Frame
        DrawRoundedRectGdi(hdc, log_frame_rect_, Scale(8, dpi), StudioTheme::kBgInput, StudioTheme::kBorderSubtle, 1);
    }

    void PaintTelemetryDashboard(HDC dst_hdc) {
        int w = telemetry_rect_.right - telemetry_rect_.left;
        int h = telemetry_rect_.bottom - telemetry_rect_.top;
        if (w <= 8 || h <= 8) return;

        const bool en = (lang_ == AppLanguage::EnUS);
        UINT dpi = GetSystemDpiSafe(hwnd_);
        HDC mem_dc = CreateCompatibleDC(dst_hdc);
        HBITMAP mem_bmp = CreateCompatibleBitmap(dst_hdc, w, h);
        HGDIOBJ old_bmp = SelectObject(mem_dc, mem_bmp);

        RECT local_rc{0, 0, w, h};
        HBRUSH canvas_br = CreateSolidBrush(StudioTheme::kBgCanvas);
        FillRect(mem_dc, &local_rc, canvas_br);
        DeleteObject(canvas_br);

        SetBkMode(mem_dc, TRANSPARENT);
        HGDIOBJ old_font = SelectObject(mem_dc, font_small_);

        const StreamHealthSnapshot& s = telem_snap_;
        const bool streaming = s.active && !s.waiting_first_frame;
        const int card_gap = Scale(9, dpi);
        const int card_w = (w - card_gap * 3) / 4;
        const int pad_x = Scale(12, dpi);
        const int card_rad = Scale(9, dpi);

        auto card_bounds = [&](int idx) -> RECT {
            int x0 = idx * (card_w + card_gap);
            int x1 = (idx == 3) ? w : (x0 + card_w);
            return RECT{x0, 0, x1, h};
        };

        auto draw_metric_card = [&](int idx, COLORREF accent, bool hover_hl = false) {
            RECT crc = card_bounds(idx);
            COLORREF fill = hover_hl ? StudioTheme::kBgCardHover : StudioTheme::kBgCard;
            COLORREF border = hover_hl ? StudioTheme::kAccentBlueHover : StudioTheme::kBorderSubtle;
            DrawRoundedRectGdi(mem_dc, crc, card_rad, fill, border, 1);

            RECT bar{crc.left + Scale(10, dpi), crc.top + 1, crc.right - Scale(10, dpi), crc.top + Scale(4, dpi)};
            DrawRoundedRectGdi(mem_dc, bar, Scale(2, dpi), accent, accent, 0);
        };

        // --- Card 0: Real-time FPS + Shaded Sparkline ---
        COLORREF fps_col = StudioTheme::kTextMuted;
        std::wstring fps_val = L"--.- fps";
        std::wstring fps_sub = s.high_refresh
                                   ? T(L"目標 120fps 高幀率輸出", L"Target 120fps output")
                                   : T(L"目標 60fps 輸出", L"Target 60fps output");
        if (s.waiting_first_frame) {
            fps_col = RGB(251, 191, 36);
            fps_val = T(L"等待中...", L"Waiting...");
            fps_sub = T(L"等待首張影格輸入", L"Waiting for first frame");
        } else if (streaming) {
            wchar_t vbuf[48] = {0};
            std::swprintf(vbuf, 48, L"%.1f fps", s.fps);
            fps_val = vbuf;
            if (s.grade == StreamHealthGrade::StaticVfr) {
                fps_col = RGB(96, 165, 250);
            } else if (s.fps >= 45.0) {
                fps_col = RGB(74, 222, 128);
            } else if (s.fps >= 22.0) {
                fps_col = RGB(251, 191, 36);
            } else {
                fps_col = RGB(248, 113, 113);
            }
            wchar_t sbuf[80] = {0};
            std::swprintf(
                sbuf,
                80,
                en ? L"Total %llu f | Drop %u" : L"累計 %llu 幀 ｜ 掉幀 %u",
                static_cast<unsigned long long>(s.total_frames),
                s.dropped_frames);
            fps_sub = sbuf;
        }
        draw_metric_card(0, streaming ? fps_col : RGB(56, 70, 94));
        {
            RECT crc = card_bounds(0);
            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, StudioTheme::kTextSecondary);
            RECT hdr_rc{crc.left + pad_x, Scale(8, dpi), crc.right - Scale(64, dpi), Scale(25, dpi)};
            DrawTextW(mem_dc, T(L"即時幀率", L"Frame Rate"), -1, &hdr_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            RECT spk_rc{crc.right - Scale(60, dpi), Scale(8, dpi), crc.right - Scale(10, dpi), Scale(25, dpi)};
            DrawSparklineGdi(mem_dc, spk_rc, fps_history_, s.high_refresh ? 125.0 : 65.0, fps_col);

            SelectObject(mem_dc, font_metric_);
            SetTextColor(mem_dc, fps_col);
            RECT val_rc{crc.left + pad_x, Scale(26, dpi), crc.right - pad_x, Scale(54, dpi)};
            DrawTextW(mem_dc, fps_val.c_str(), -1, &val_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, StudioTheme::kTextMuted);
            RECT sub_rc{crc.left + pad_x, Scale(54, dpi), crc.right - Scale(8, dpi), h - Scale(5, dpi)};
            DrawTextW(mem_dc, fps_sub.c_str(), -1, &sub_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }

        // --- Card 1: Real-time Bitrate Mbps + Shaded Sparkline ---
        COLORREF mbps_col = streaming ? RGB(56, 189, 248) : StudioTheme::kTextMuted;
        std::wstring mbps_val = L"--.- Mbps";
        std::wstring mbps_sub = T(L"USB H.264 串流", L"USB H.264 stream");
        if (s.waiting_first_frame) {
            mbps_val = L"0.0 Mbps";
            mbps_sub = T(L"通道交握中", L"Negotiating stream");
        } else if (streaming) {
            wchar_t vbuf[48] = {0};
            std::swprintf(vbuf, 48, L"%.1f Mbps", s.bitrate_mbps);
            mbps_val = vbuf;
            std::wstring tot_str = FormatBytesCompactWide(s.total_video_bytes);
            wchar_t sbuf[96] = {0};
            std::swprintf(
                sbuf,
                96,
                en ? L"Peak %.1fM | Total %ls" : L"峰值 %.1fM ｜ 累計 %ls",
                s.peak_bitrate_mbps,
                tot_str.c_str());
            mbps_sub = sbuf;
        }
        draw_metric_card(1, streaming ? mbps_col : RGB(56, 70, 94));
        {
            RECT crc = card_bounds(1);
            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, StudioTheme::kTextSecondary);
            RECT hdr_rc{crc.left + pad_x, Scale(8, dpi), crc.right - Scale(64, dpi), Scale(25, dpi)};
            DrawTextW(mem_dc, T(L"傳輸碼率", L"Bitrate"), -1, &hdr_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            RECT spk_rc{crc.right - Scale(60, dpi), Scale(8, dpi), crc.right - Scale(10, dpi), Scale(25, dpi)};
            double spk_max = std::max(12.0, s.peak_bitrate_mbps * 1.15);
            DrawSparklineGdi(mem_dc, spk_rc, mbps_history_, spk_max, RGB(56, 189, 248));

            SelectObject(mem_dc, font_metric_);
            SetTextColor(mem_dc, mbps_col);
            RECT val_rc{crc.left + pad_x, Scale(26, dpi), crc.right - pad_x, Scale(54, dpi)};
            DrawTextW(mem_dc, mbps_val.c_str(), -1, &val_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, StudioTheme::kTextMuted);
            RECT sub_rc{crc.left + pad_x, Scale(54, dpi), crc.right - Scale(8, dpi), h - Scale(5, dpi)};
            DrawTextW(mem_dc, mbps_sub.c_str(), -1, &sub_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }

        // --- Card 2: Decode & Pipeline Latency (ms) + Rounded Engine Pill ---
        COLORREF lat_col = StudioTheme::kTextMuted;
        std::wstring lat_val = L"--.- ms";
        std::wstring lat_sub = T(L"H.264 解碼 + 畫布處理", L"H.264 decode + canvas");
        if (streaming) {
            wchar_t vbuf[48] = {0};
            std::swprintf(vbuf, 48, L"%.1f ms", s.pipeline_latency_ms);
            lat_val = vbuf;
            if (s.pipeline_latency_ms <= 6.5) {
                lat_col = RGB(74, 222, 128);
            } else if (s.pipeline_latency_ms <= 14.0) {
                lat_col = RGB(251, 191, 36);
            } else {
                lat_col = RGB(248, 113, 113);
            }
            int budget_pct = std::clamp(static_cast<int>(s.pipeline_latency_ms * 100.0 / 16.667 + 0.5), 1, 999);
            wchar_t sbuf[96] = {0};
            std::swprintf(
                sbuf,
                96,
                en ? L"Dec %.1fms | 60fps %d%%" : L"解碼 %.1fms ｜ 60幀 %d%%",
                s.decode_latency_ms,
                budget_pct);
            lat_sub = sbuf;
        }
        draw_metric_card(2, streaming ? lat_col : RGB(56, 70, 94));
        {
            RECT crc = card_bounds(2);
            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, StudioTheme::kTextSecondary);
            RECT hdr_rc{crc.left + pad_x, Scale(8, dpi), crc.right - Scale(66, dpi), Scale(25, dpi)};
            DrawTextW(mem_dc, T(L"管線延遲", L"Latency"), -1, &hdr_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            if (streaming) {
                const wchar_t* eng_txt = s.mock_source
                                             ? T(L"測試", L"Test")
                                             : (s.hw_accelerated ? L"D3D11VA" : T(L"CPU軟解", L"CPU SW"));
                COLORREF pill_bg = s.mock_source
                                       ? RGB(14, 54, 78)
                                       : (s.hw_accelerated ? RGB(14, 64, 44) : RGB(84, 52, 12));
                COLORREF pill_fg = s.mock_source
                                       ? RGB(125, 211, 252)
                                       : (s.hw_accelerated ? RGB(110, 231, 183) : RGB(253, 211, 77));
                RECT pill_rc{crc.right - Scale(64, dpi), Scale(8, dpi), crc.right - Scale(10, dpi), Scale(25, dpi)};
                DrawRoundedRectGdi(mem_dc, pill_rc, Scale(7, dpi), pill_bg, pill_fg, 1);
                SetTextColor(mem_dc, pill_fg);
                DrawTextW(mem_dc, eng_txt, -1, &pill_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            SelectObject(mem_dc, font_metric_);
            SetTextColor(mem_dc, lat_col);
            RECT val_rc{crc.left + pad_x, Scale(26, dpi), crc.right - pad_x, Scale(54, dpi)};
            DrawTextW(mem_dc, lat_val.c_str(), -1, &val_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, StudioTheme::kTextMuted);
            RECT sub_rc{crc.left + pad_x, Scale(54, dpi), crc.right - Scale(8, dpi), h - Scale(5, dpi)};
            DrawTextW(mem_dc, lat_sub.c_str(), -1, &sub_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }

        // --- Card 3: Overall Stream Health Grade, Fault Alert & Click-to-Diagnose ---
        COLORREF grd_col = StudioTheme::kTextSecondary;
        std::wstring grd_val = T(L"● 待機", L"● Idle");
        std::wstring grd_sub = T(L"點擊開啟環境檢查", L"Click for diagnostics");
        switch (s.grade) {
            case StreamHealthGrade::Excellent:
                grd_col = RGB(74, 222, 128);
                grd_val = s.mock_source
                              ? T(L"● 正常 (測試)", L"● Normal (Test)")
                              : T(L"● 正常 · 低延遲", L"● Normal · Low Lag");
                break;
            case StreamHealthGrade::StaticVfr:
                grd_col = RGB(96, 165, 250);
                grd_val = T(L"● 靜態省電 VFR", L"● Static VFR");
                break;
            case StreamHealthGrade::Warning:
                grd_col = RGB(251, 191, 36);
                grd_val = (s.pipeline_latency_ms > 14.0 || s.decode_latency_ms > 12.0)
                              ? T(L"● 解碼負載偏高", L"● High Decode Load")
                              : T(L"● 幀率/頻寬受限", L"● FPS / BW Limited");
                break;
            case StreamHealthGrade::WaitingStream:
                grd_col = RGB(251, 191, 36);
                grd_val = T(L"● 等待訊號", L"● Waiting Signal");
                grd_sub = (platform_mode_ == DevicePlatformMode::Android)
                              ? T(L"請確認開啟 USB 偵錯並允許授權", L"Enable & allow USB Debugging")
                              : T(L"請解鎖手機並點選信任", L"Unlock & tap Trust on phone");
                break;
            case StreamHealthGrade::Idle:
            default:
                break;
        }
        if (streaming) {
            if (s.grade == StreamHealthGrade::StaticVfr) {
                grd_sub = T(L"畫面靜止自動降頻 (滑動即60幀)", L"Static screen VFR (60fps on move)");
            } else if (s.grade == StreamHealthGrade::Warning && !s.hw_accelerated) {
                grd_sub = T(L"建議開啟 D3D11VA 硬體解碼", L"Enable D3D11VA GPU decode");
            } else {
                wchar_t sbuf[96] = {0};
                std::swprintf(
                    sbuf,
                    96,
                    en ? L"%u×%u | Aud %llu pkts" : L"%u×%u ｜ 音訊 %llu 包",
                    s.frame_width,
                    s.frame_height,
                    static_cast<unsigned long long>(s.total_audio_packets));
                grd_sub = sbuf;
            }
        }

        bool highlight_fault_on_card = false;
        if (!recent_faults_.empty()) {
            const auto& latest_f = recent_faults_.back();
            bool stream_runtime_fault =
                (latest_f.code == DiagCode::E402_GpuFallbackToSoftware ||
                 latest_f.code == DiagCode::E403_HighDecodeLatency ||
                 latest_f.code == DiagCode::E501_AudioEndpointLost);
            if (!streaming || stream_runtime_fault || latest_f.severity >= DiagSeverity::Error) {
                highlight_fault_on_card = true;
                const auto& fspec = LookupDiagSpec(latest_f.code, lang_);
                grd_col = (latest_f.severity >= DiagSeverity::Error)
                              ? RGB(248, 113, 113)
                              : RGB(251, 191, 36);
                grd_val = std::wstring((latest_f.severity >= DiagSeverity::Error)
                                           ? T(L"● 錯誤 ", L"● Error ")
                                           : T(L"● 提示 ", L"● Notice ")) +
                          Utf8ToWide(fspec.code_str);
                grd_sub = T(L"點擊查看處理方式", L"Click to view fix");
            }
        }

        draw_metric_card(3, (s.active || highlight_fault_on_card) ? grd_col : RGB(56, 70, 94), hover_diag_card_);
        {
            RECT crc = card_bounds(3);
            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, StudioTheme::kTextSecondary);
            RECT hdr_rc{crc.left + pad_x, Scale(8, dpi), crc.right - pad_x, Scale(25, dpi)};
            DrawTextW(
                mem_dc,
                T(L"串流狀態 (點擊診斷)", L"Status (Click Diag)"),
                -1,
                &hdr_rc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            SelectObject(mem_dc, font_bold_);
            SetTextColor(mem_dc, grd_col);
            RECT val_rc{crc.left + pad_x, Scale(27, dpi), crc.right - Scale(8, dpi), Scale(52, dpi)};
            DrawTextW(mem_dc, grd_val.c_str(), -1, &val_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, StudioTheme::kTextMuted);
            RECT sub_rc{crc.left + pad_x, Scale(54, dpi), crc.right - Scale(8, dpi), h - Scale(5, dpi)};
            DrawTextW(mem_dc, grd_sub.c_str(), -1, &sub_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }

        SelectObject(mem_dc, old_font);
        BitBlt(dst_hdc, telemetry_rect_.left, telemetry_rect_.top, w, h, mem_dc, 0, 0, SRCCOPY);
        SelectObject(mem_dc, old_bmp);
        DeleteObject(mem_bmp);
        DeleteDC(mem_dc);
    }

    RECT GetTelemetryDiagCardRect() const {
        int w = telemetry_rect_.right - telemetry_rect_.left;
        return RECT{
            telemetry_rect_.left + (w * 3 / 4),
            telemetry_rect_.top,
            telemetry_rect_.right,
            telemetry_rect_.bottom,
        };
    }

    void PaintInlinePreview(HDC hdc) {
        std::wstring badge;
        bool is_toast = false;
        if (!inline_toast_text_.empty() && GetTickCount64() < inline_toast_until_ms_) {
            badge = inline_toast_text_;
            is_toast = true;
        } else if (inline_preview_enabled_ && inline_has_frame_ && inline_src_w_ > 0 && inline_src_h_ > 0) {
            if (telem_snap_.active && !telem_snap_.waiting_first_frame) {
                wchar_t bbuf[96] = {0};
                std::swprintf(
                    bbuf,
                    96,
                    L"● LIVE %u×%u · %.0ffps · %.1fms",
                    inline_src_w_,
                    inline_src_h_,
                    telem_snap_.fps,
                    telem_snap_.pipeline_latency_ms);
                badge = bbuf;
            } else {
                badge = L"● LIVE " + std::to_wstring(inline_src_w_) + L"×" + std::to_wstring(inline_src_h_);
            }
        }

        std::wstring idle_title = inline_preview_enabled_
                                      ? T(L"預覽待命中", L"Preview Standby")
                                      : T(L"已暫停內建預覽", L"Preview Paused");
        std::wstring idle_sub = inline_preview_enabled_
                                    ? T(L"啟動擷取後顯示（雙擊開啟獨立視窗）",
                                        L"Starts with capture (Double-click to pop out)")
                                    : T(L"OBS 擷取卡與 F12 原圖截圖仍維持運作",
                                        L"OBS output & F12 Screenshot remain active");

        DrawPreviewCanvasGdi(
            hdc,
            preview_rect_,
            inline_preview_enabled_ && inline_has_frame_,
            inline_bgra_,
            inline_fit_w_,
            inline_fit_h_,
            true,
            badge,
            is_toast,
            idle_title,
            idle_sub,
            font_bold_,
            font_normal_,
            hover_preview_card_,
            &inline_backbuffer_);
    }

    void TakeFullResolutionScreenshot(HWND source_hwnd) {
        if (!preview_shm_.IsOpen()) {
            preview_shm_.Open(kDefaultShmName);
        }

        std::vector<uint8_t> full_bgra;
        uint32_t w = 0, h = 0;
        if (!preview_shm_.CaptureLatestFullResBGRA32(full_bgra, w, h)) {
            AppendLogLine(T(
                L"[截圖] 尚無擷取畫面，請先啟動擷取。",
                L"[Screenshot] No active video frame yet."));
            if (live_monitor_ && source_hwnd == live_monitor_->Hwnd()) {
                live_monitor_->ShowToast(
                    T(L"尚無視訊訊號可截圖", L"No active video signal"), 2200);
            } else {
                ShowInlineToast(T(L"尚無視訊訊號可截圖", L"No active video signal"), 2200);
            }
            return;
        }

        std::filesystem::path dir = GetDefaultScreenshotDirectory(base_dir_);
        std::filesystem::path png_path = BuildTimestampedScreenshotPath(dir, w, h);

        std::string err;
        bool png_ok = SaveTopDownBGRA32AsPng(full_bgra.data(), w, h, png_path, &err);
        HWND clip_owner = (source_hwnd && IsWindow(source_hwnd)) ? source_hwnd : hwnd_;
        bool clip_ok = CopyTopDownBGRA32ToClipboard(clip_owner, full_bgra.data(), w, h);

        if (png_ok) {
            std::wstring toast =
                std::wstring(T(L"已截圖 ", L"Saved ")) + std::to_wstring(w) + L"×" + std::to_wstring(h) +
                (clip_ok ? T(L" (PNG + 剪貼簿)", L" (PNG + Clipboard)")
                         : T(L" (PNG)", L" (PNG)"));
            ShowInlineToast(toast, 2500);
            if (live_monitor_ && live_monitor_->IsOpen()) {
                live_monitor_->ShowToast(toast, 2500);
            }
            AppendLogLine(
                std::wstring(T(L"[截圖] 已儲存 PNG (",
                               L"[Screenshot] Saved PNG (")) +
                std::to_wstring(w) + L"×" + std::to_wstring(h) + L")" +
                (clip_ok ? T(L" 並複製至剪貼簿", L" & copied to clipboard") : L"") +
                L": " + png_path.wstring());
        } else {
            AppendLogLine(
                std::wstring(T(L"[截圖失敗] 無法寫入 PNG：", L"[Screenshot Error] Failed to write PNG: ")) +
                Utf8ToWide(err));
            ShowInlineToast(T(L"截圖儲存失敗", L"Screenshot failed"), 2500);
            if (live_monitor_ && live_monitor_->IsOpen()) {
                live_monitor_->ShowToast(T(L"截圖儲存失敗", L"Screenshot failed"), 2500);
            }
        }
    }

    void OpenScreenshotsFolder() {
        std::filesystem::path dir = GetDefaultScreenshotDirectory(base_dir_);
        ShellExecuteW(hwnd_, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        ControlCenterWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<ControlCenterWindow*>(cs->lpCreateParams);
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<ControlCenterWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->WndProc(msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
            case WM_CREATE:
                BuildControls();
                return 0;

            case WM_ERASEBKGND: {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                RECT rc{};
                GetClientRect(hwnd_, &rc);
                FillRect(hdc, &rc, brush_canvas_);
                return 1;
            }

            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd_, &ps);
                PaintSectionCards(hdc);
                PaintStatusBanner(hdc);
                PaintTelemetryDashboard(hdc);
                PaintInlinePreview(hdc);
                EndPaint(hwnd_, &ps);
                return 0;
            }

            case WM_DRAWITEM: {
                auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
                if (dis) {
                    if (dis->CtlType == ODT_BUTTON) {
                        COLORREF pbg = (dis->CtlID == kIdBtnPopoutMonitor || dis->CtlID == kIdBtnScreenshot ||
                                        dis->CtlID == kIdBtnOpenScreenshots || dis->CtlID == kIdChkInlinePreview)
                                           ? StudioTheme::kBgCanvas
                                           : StudioTheme::kBgCard;
                        DrawModernOwnerButton(dis, pbg, GetSystemDpiSafe(hwnd_));
                        return TRUE;
                    }
                    if (dis->CtlType == ODT_COMBOBOX) {
                        DrawModernComboItem(dis);
                        return TRUE;
                    }
                }
                break;
            }

            case WM_MOUSEMOVE: {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                RECT diag_rc = GetTelemetryDiagCardRect();
                bool next_diag = (PtInRect(&diag_rc, pt) != FALSE);
                bool next_prev = (PtInRect(&preview_rect_, pt) != FALSE);
                if (next_diag != hover_diag_card_) {
                    hover_diag_card_ = next_diag;
                    InvalidateRect(hwnd_, &telemetry_rect_, FALSE);
                }
                if (next_prev != hover_preview_card_) {
                    hover_preview_card_ = next_prev;
                    InvalidateRect(hwnd_, &preview_rect_, FALSE);
                }
                if (!tracking_mouse_) {
                    TRACKMOUSEEVENT tme{};
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = hwnd_;
                    TrackMouseEvent(&tme);
                    tracking_mouse_ = true;
                }
                break;
            }

            case WM_MOUSELEAVE:
                tracking_mouse_ = false;
                if (hover_diag_card_) {
                    hover_diag_card_ = false;
                    InvalidateRect(hwnd_, &telemetry_rect_, FALSE);
                }
                if (hover_preview_card_) {
                    hover_preview_card_ = false;
                    InvalidateRect(hwnd_, &preview_rect_, FALSE);
                }
                return 0;

            case WM_SETCURSOR: {
                if (reinterpret_cast<HWND>(wParam) == hwnd_ && LOWORD(lParam) == HTCLIENT) {
                    POINT pt{};
                    RECT diag_rc = GetTelemetryDiagCardRect();
                    if (GetCursorPos(&pt) && ScreenToClient(hwnd_, &pt) &&
                        (PtInRect(&preview_rect_, pt) || PtInRect(&diag_rc, pt))) {
                        SetCursor(LoadCursorW(nullptr, IDC_HAND));
                        return TRUE;
                    }
                }
                break;
            }

            case WM_LBUTTONDOWN: {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                RECT diag_rc = GetTelemetryDiagCardRect();
                if (PtInRect(&diag_rc, pt)) {
                    OpenDiagnosticsModal();
                    return 0;
                }
                break;
            }

            case WM_LBUTTONDBLCLK: {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                if (PtInRect(&preview_rect_, pt) && live_monitor_) {
                    live_monitor_->ShowOrActivate(GetSystemDpiSafe(hwnd_));
                    return 0;
                }
                break;
            }

            case WM_CTLCOLORLISTBOX: {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetTextColor(hdc, StudioTheme::kTextPrimary);
                SetBkColor(hdc, StudioTheme::kBgCard);
                return reinterpret_cast<LRESULT>(brush_card_);
            }

            case WM_CTLCOLORSTATIC: {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                HWND ctrl = reinterpret_cast<HWND>(lParam);
                if (ctrl == edit_log_) {
                    SetTextColor(hdc, StudioTheme::kTextLog);
                    SetBkColor(hdc, StudioTheme::kBgInput);
                    return reinterpret_cast<LRESULT>(brush_input_);
                }
                SetBkMode(hdc, TRANSPARENT);
                if (ctrl == lbl_detect_hint_) {
                    SetTextColor(hdc, detect_hint_active_ ? RGB(125, 211, 252) : StudioTheme::kTextMuted);
                    return reinterpret_cast<LRESULT>(brush_card_);
                }
                if (ctrl == lbl_platform_) {
                    SetTextColor(hdc, StudioTheme::kTextPrimary);
                    return reinterpret_cast<LRESULT>(brush_card_);
                }
                if (ctrl == lbl_res_ || ctrl == lbl_bar_ || ctrl == lbl_aud_ || ctrl == lbl_lang_ ||
                    ctrl == lbl_android_conn_ || ctrl == lbl_android_av_) {
                    SetTextColor(hdc, StudioTheme::kTextSecondary);
                    return reinterpret_cast<LRESULT>(brush_card_);
                }
                SetTextColor(hdc, StudioTheme::kTextPrimary);
                return reinterpret_cast<LRESULT>(brush_canvas_);
            }

            case WM_TIMER:
                if (wParam == kTimerRefreshId) {
                    if (!host_running_.load(std::memory_order_acquire)) {
                        StartAsyncHealthProbe(false);
                    }
                } else if (wParam == kTimerDevChangeDebounceId) {
                    KillTimer(hwnd_, kTimerDevChangeDebounceId);
                    if (!driver_setup_in_progress_ && !host_running_.load(std::memory_order_acquire)) {
                        StartAsyncHealthProbe(true);
                    }
                } else if (wParam == kTimerStartupUpdateId) {
                    KillTimer(hwnd_, kTimerStartupUpdateId);
                    if (!host_running_.load(std::memory_order_acquire)) {
                        StartAsyncUpdateCheck(false);
                    }
                } else if (wParam == kTimerPreviewId) {
                    TickInlinePreview(false);
                } else if (wParam == kTimerTelemetryId) {
                    TickTelemetryDashboard(false);
                }
                return 0;

            case WM_DEVICECHANGE:
                if (wParam == DBT_DEVNODES_CHANGED && !driver_setup_in_progress_) {
                    // Debounce rapid Windows PnP device-node bursts by 700ms so hub speed probing never
                    // races with iOS/Android USB re-enumeration or driver restarts.
                    SetTimer(hwnd_, kTimerDevChangeDebounceId, 700, nullptr);
                }
                return TRUE;

            case WM_COMMAND: {
                int id = LOWORD(wParam);
                int code = HIWORD(wParam);
                if (code == CBN_SELCHANGE) {
                    if (id == kIdComboResMode) {
                        user_manually_picked_res_ = true;
                        InvalidateRect(combo_res_mode_, nullptr, FALSE);
                        return 0;
                    }
                    if (id == kIdComboStatusBar) {
                        InvalidateRect(combo_status_bar_, nullptr, FALSE);
                        return 0;
                    }
                    if (id == kIdComboAndroidConn) {
                        InvalidateRect(combo_android_conn_, nullptr, FALSE);
                        return 0;
                    }
                    if (id == kIdComboAndroidFps) {
                        InvalidateRect(combo_android_fps_, nullptr, FALSE);
                        return 0;
                    }
                    if (id == kIdComboAndroidPhoneAudio) {
                        InvalidateRect(combo_android_phone_audio_, nullptr, FALSE);
                        return 0;
                    }
                    if (id == kIdComboAudioOut) {
                        InvalidateRect(combo_audio_, nullptr, FALSE);
                        return 0;
                    }
                    if (id == kIdComboLanguage) {
                        LRESULT sel = SendMessageW(combo_language_, CB_GETCURSEL, 0, 0);
                        AppLanguagePref next_pref = AppLanguagePref::Auto;
                        if (sel == 1) next_pref = AppLanguagePref::ZhTW;
                        else if (sel == 2) next_pref = AppLanguagePref::EnUS;
                        lang_pref_ = next_pref;
                        SaveLanguagePref(lang_pref_);
                        lang_ = ResolveEffectiveLanguage(lang_pref_, static_cast<uint16_t>(GetUserDefaultUILanguage()));
                        ApplyLanguageToUi();
                        AppendLogLine(T(
                            L"[語言] 已切換為繁體中文。",
                            L"[Language] Switched to English."));
                        return 0;
                    }
                }
                if (code == BN_CLICKED) {
                    if (id == kIdBtnModeIos) {
                        SwitchPlatformMode(DevicePlatformMode::Ios);
                        return 0;
                    }
                    if (id == kIdBtnModeAndroid) {
                        SwitchPlatformMode(DevicePlatformMode::Android);
                        return 0;
                    }
                    if (id == kIdBtnOpenApk) {
                        OpenCompanionApkFolder();
                        return 0;
                    }
                    if (id == kIdChkHwDecode) {
                        hw_decode_enabled_ = !hw_decode_enabled_;
                        SetModernToggleChecked(chk_hw_decode_, hw_decode_enabled_);
                        return 0;
                    }
                    if (id == kIdChkInlinePreview) {
                        inline_preview_enabled_ = !inline_preview_enabled_;
                        SetModernToggleChecked(chk_inline_preview_, inline_preview_enabled_);
                        inline_force_refresh_ = true;
                        TickInlinePreview(true);
                        InvalidateRect(hwnd_, &preview_rect_, FALSE);
                        return 0;
                    }
                    if (id == kIdBtnPopoutMonitor) {
                        if (live_monitor_) {
                            live_monitor_->ShowOrActivate(GetSystemDpiSafe(hwnd_));
                        }
                        return 0;
                    }
                    if (id == kIdBtnScreenshot) {
                        TakeFullResolutionScreenshot(hwnd_);
                        return 0;
                    }
                    if (id == kIdBtnOpenScreenshots) {
                        OpenScreenshotsFolder();
                        return 0;
                    }
                    if (id == kIdBtnSmartStart) {
                        if (host_running_.load(std::memory_order_acquire)) {
                            AppendLogLine(T(L"[操作] 正在停止擷取並還原 USB 組態...",
                                            L"[Action] Stopping capture and restoring USB mode..."));
                            StopHostProcess();
                            AppendLogLine(T(L"[完成] 已停止擷取。", L"[Done] Capture stopped."));
                        } else {
                            StartHostProcess(false);
                        }
                        return 0;
                    }
                    if (id == kIdBtnMockTest) {
                        if (host_running_.load(std::memory_order_acquire)) {
                            StopHostProcess();
                            AppendLogLine(T(L"[完成] 已停止測試畫面。", L"[Done] Test pattern stopped."));
                        } else {
                            StartHostProcess(true);
                        }
                        return 0;
                    }
                    if (id == kIdBtnRepairDriver) {
                        RunDriverSetupElevated(L"--install");
                        return 0;
                    }
                    if (id == kIdBtnDiagnostics) {
                        OpenDiagnosticsModal();
                        return 0;
                    }
                    if (id == kIdBtnCopyObsGuide) {
                        ShowAndCopyObsGuide();
                        return 0;
                    }
                    if (id == kIdBtnCheckUpdate) {
                        if (cached_update_.update_available) {
                            OpenUpdateDialog(cached_update_);
                        } else {
                            StartAsyncUpdateCheck(true);
                        }
                        return 0;
                    }
                    if (id == kIdBtnUninstall) {
                        if (MessageBoxW(
                                hwnd_,
                                T(L"確定要移除 USB 過濾層並反註冊 TJCap 虛擬擷取卡嗎？",
                                  L"Remove the USB filter driver and unregister the TJCap virtual capture card?"),
                                T(L"確認移除", L"Confirm Uninstall"),
                                MB_ICONQUESTION | MB_YESNO) == IDYES) {
                            if (host_running_.load(std::memory_order_acquire)) {
                                StopHostProcess();
                            }
                            if (RunDriverSetupElevated(L"--uninstall")) {
                                AppendLogLine(T(L"[完成] 已移除驅動過濾層與虛擬擷取卡註冊。",
                                                L"[Done] Driver filter and virtual capture card removed."));
                            }
                        }
                        return 0;
                    }
                }
                break;
            }

            case kWmAppendLog: {
                auto* str = reinterpret_cast<std::wstring*>(lParam);
                if (str) {
                    AppendLogLine(*str);
                    delete str;
                }
                return 0;
            }

            case kWmHostDiagEvent: {
                auto* ev = reinterpret_cast<ParsedDiagEvent*>(lParam);
                if (ev) {
                    if (ev->severity == DiagSeverity::Critical) {
                        session_critical_fault_seen_ = true;
                    }
                    RecordDiagnosticFault(ev->code, ev->severity, Utf8ToWide(ev->detail_utf8), false);
                    delete ev;
                }
                return 0;
            }

            case kWmHostExited: {
                uint32_t exit_code = static_cast<uint32_t>(wParam);
                bool manual_stop = (lParam != 0);
                if (host_running_.load(std::memory_order_acquire)) {
                    StopHostProcess();
                    AppendLogLine(T(L"[狀態] 擷取背景程序已結束。", L"[Status] Background capture process exited."));
                }
                if (!manual_stop && !shutting_down_.load(std::memory_order_acquire) && exit_code != 0) {
                    if (!session_critical_fault_seen_) {
                        RecordDiagnosticFault(
                            DiagCode::E503_HostUnexpectedExit,
                            DiagSeverity::Critical,
                            Utf8ToWide(DescribeProcessExitCode(exit_code, lang_)),
                            true);
                    } else {
                        OpenDiagnosticsModal();
                    }
                }
                return 0;
            }

            case kWmUpdateCheckDone: {
                auto* res = reinterpret_cast<UpdateCheckResult*>(lParam);
                if (res) {
                    OnUpdateCheckCompleted(wParam != 0, *res);
                    delete res;
                }
                return 0;
            }

            case kWmHealthProbeDone: {
                auto* res = reinterpret_cast<AsyncHealthProbeResult*>(lParam);
                if (res) {
                    if (!shutting_down_.load(std::memory_order_acquire) && !driver_setup_in_progress_) {
                        ApplyHealthProbeResult(res->health, res->speed_checked, res->probed_speed);
                    }
                    delete res;
                }
                return 0;
            }

            case WM_CLOSE:
                shutting_down_.store(true, std::memory_order_release);
                KillTimer(hwnd_, kTimerRefreshId);
                KillTimer(hwnd_, kTimerDevChangeDebounceId);
                KillTimer(hwnd_, kTimerStartupUpdateId);
                KillTimer(hwnd_, kTimerPreviewId);
                KillTimer(hwnd_, kTimerTelemetryId);
                if (live_monitor_) {
                    live_monitor_->CloseMonitor();
                }
                preview_shm_.Close();
                telemetry_shm_.Close();
                if (host_running_.load(std::memory_order_acquire)) {
                    StopHostProcess();
                }
                if (health_probe_thread_.joinable()) {
                    health_probe_thread_.join();
                }
                if (update_check_thread_.joinable()) {
                    update_check_thread_.join();
                }
                DestroyWindow(hwnd_);
                return 0;

            case WM_DESTROY:
                inline_backbuffer_.Reset();
                if (font_normal_) DeleteObject(font_normal_);
                if (font_bold_) DeleteObject(font_bold_);
                if (font_title_) DeleteObject(font_title_);
                if (font_mono_) DeleteObject(font_mono_);
                if (font_metric_) DeleteObject(font_metric_);
                if (font_small_) DeleteObject(font_small_);
                if (brush_canvas_) DeleteObject(brush_canvas_);
                if (brush_card_) DeleteObject(brush_card_);
                if (brush_input_) DeleteObject(brush_input_);
                if (icon_big_) DestroyIcon(icon_big_);
                if (icon_small_) DestroyIcon(icon_small_);
                if (icon_banner_) DestroyIcon(icon_banner_);
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    std::filesystem::path base_dir_;
    AppLanguagePref lang_pref_ = AppLanguagePref::Auto;
    AppLanguage lang_ = AppLanguage::ZhTW;
    DevicePlatformMode platform_mode_ = DevicePlatformMode::Ios;
    SystemHealth health_;
    IosUsbState prev_ios_usb_ = IosUsbState::Unplugged;
    UsbLinkSpeed ios_usb_speed_ = UsbLinkSpeed::Unknown;
    UsbLinkSpeed android_usb_speed_ = UsbLinkSpeed::Unknown;
    bool detect_hint_active_ = false;
    bool user_manually_picked_res_ = false;
    bool driver_setup_in_progress_ = false;
    bool hw_decode_enabled_ = true;
    bool tracking_mouse_ = false;
    bool hover_diag_card_ = false;
    bool hover_preview_card_ = false;
    std::vector<ResOptionSpec> res_options_;

    HICON icon_big_ = nullptr;
    HICON icon_small_ = nullptr;
    HICON icon_banner_ = nullptr;
    HBRUSH brush_canvas_ = nullptr;
    HBRUSH brush_card_ = nullptr;
    HBRUSH brush_input_ = nullptr;

    RECT banner_rect_{};
    RECT pref_card_rect_{};
    RECT act_card_rect_{};
    RECT telemetry_rect_{};
    RECT log_frame_rect_{};
    RECT preview_rect_{};
    HWND lbl_platform_ = nullptr;
    HWND btn_mode_ios_ = nullptr;
    HWND btn_mode_android_ = nullptr;
    HWND lbl_detect_hint_ = nullptr;
    HWND lbl_android_conn_ = nullptr;
    HWND combo_android_conn_ = nullptr;
    HWND btn_open_apk_ = nullptr;
    HWND lbl_android_av_ = nullptr;
    HWND combo_android_fps_ = nullptr;
    HWND combo_android_phone_audio_ = nullptr;
    HWND lbl_res_ = nullptr;
    HWND lbl_bar_ = nullptr;
    HWND lbl_aud_ = nullptr;
    HWND lbl_lang_ = nullptr;
    HWND lbl_log_ = nullptr;
    HWND combo_res_mode_ = nullptr;
    HWND combo_status_bar_ = nullptr;
    HWND combo_audio_ = nullptr;
    HWND combo_language_ = nullptr;
    HWND chk_hw_decode_ = nullptr;
    HWND chk_inline_preview_ = nullptr;
    HWND btn_smart_start_ = nullptr;
    HWND btn_mock_ = nullptr;
    HWND btn_repair_ = nullptr;
    HWND btn_diagnostics_ = nullptr;
    HWND btn_obs_guide_ = nullptr;
    HWND btn_update_ = nullptr;
    HWND btn_uninstall_ = nullptr;
    HWND btn_popout_monitor_ = nullptr;
    HWND btn_screenshot_ = nullptr;
    HWND btn_open_shots_ = nullptr;
    HWND edit_log_ = nullptr;

    HFONT font_normal_ = nullptr;
    HFONT font_bold_ = nullptr;
    HFONT font_title_ = nullptr;
    HFONT font_mono_ = nullptr;
    HFONT font_metric_ = nullptr;
    HFONT font_small_ = nullptr;

    std::vector<std::wstring> audio_endpoint_matches_;
    std::vector<DiagEventRecord> recent_faults_;
    std::vector<std::wstring> latest_session_trace_;
    bool session_critical_fault_seen_ = false;

    SharedCaptureConsumer telemetry_shm_;
    StreamHealthSnapshot telem_snap_{};
    std::vector<double> fps_history_;
    std::vector<double> mbps_history_;

    SharedCaptureConsumer preview_shm_;
    bool inline_preview_enabled_ = true;
    bool inline_force_refresh_ = true;
    bool inline_has_frame_ = false;
    uint64_t inline_last_seq_ = 0;
    uint32_t inline_fit_w_ = 0;
    uint32_t inline_fit_h_ = 0;
    uint32_t inline_src_w_ = 0;
    uint32_t inline_src_h_ = 0;
    uint32_t inline_bitrate_kbps_ = 0;
    std::vector<uint8_t> inline_bgra_;
    CachedGdiBackbuffer inline_backbuffer_;
    std::wstring inline_toast_text_;
    uint64_t inline_toast_until_ms_ = 0;
    std::unique_ptr<LiveMonitorWindow> live_monitor_;

    std::mutex proc_mtx_;
    HANDLE host_process_ = nullptr;
    HANDLE host_stop_event_ = nullptr;
    std::atomic<bool> host_running_{false};
    std::atomic<bool> user_stopping_host_{false};
    bool running_mock_ = false;
    std::thread log_reader_thread_;

    std::atomic<bool> checking_update_{false};
    std::atomic<bool> health_probe_in_flight_{false};
    std::atomic<bool> shutting_down_{false};
    UpdateCheckResult cached_update_;
    std::thread update_check_thread_;
    std::thread health_probe_thread_;
};

}  // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
    SetDllDirectoryW(L"");
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);

    // Single-instance guard: prevents launching two GUI consoles that could contend for USB access
    HANDLE hSingleInst = CreateMutexW(nullptr, TRUE, L"Local\\TJCap_GuiSingleInstance");
    if (hSingleInst && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(L"TJCapGuiWndClass", nullptr)) {
            if (IsIconic(existing)) {
                ShowWindow(existing, SW_RESTORE);
            }
            SetForegroundWindow(existing);
        }
        CloseHandle(hSingleInst);
        return 0;
    }

    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
        auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(u32, "SetProcessDpiAwarenessContext"));
        if (fn) {
            fn(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)));
        }
    }

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES | ICC_PROGRESS_CLASS;
    InitCommonControlsEx(&icc);

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    ControlCenterWindow app;
    if (!app.Create(hInstance, nCmdShow)) {
        CoUninitialize();
        if (hSingleInst) CloseHandle(hSingleInst);
        return 1;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        HWND active_wnd = GetActiveWindow();
        if (active_wnd == app.Hwnd() && IsWindowEnabled(app.Hwnd()) &&
            msg.message == WM_KEYDOWN && msg.wParam == VK_F12) {
            app.TriggerScreenshotFromHotkey();
            continue;
        }
        if (active_wnd != nullptr && active_wnd == app.LiveMonitorHwnd()) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        if (!IsDialogMessageW(active_wnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    CoUninitialize();
    if (hSingleInst) {
        ReleaseMutex(hSingleInst);
        CloseHandle(hSingleInst);
    }
    return static_cast<int>(msg.wParam);
}
