#include "livepin/app/settings_window.h"

#include <commctrl.h>
#include <imm.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <string>

#include "livepin/core/utf8.h"
#include "livepin/platform/win32_dpi.h"

namespace livepin {
namespace {

constexpr wchar_t kSettingsWndClass[] = L"LivePin.SettingsWindow.v1";

// Restrained Light-Slate + Cobalt Blue palette
constexpr COLORREF kColCanvas = RGB(248, 250, 252);     // #F8FAFC
constexpr COLORREF kColCard = RGB(255, 255, 255);       // #FFFFFF
constexpr COLORREF kColBorder = RGB(226, 232, 240);     // #E2E8F0
constexpr COLORREF kColBtnBorder = RGB(203, 213, 225);  // #CBD5E1
constexpr COLORREF kColAccent = RGB(37, 99, 235);       // #2563EB Cobalt Blue
constexpr COLORREF kColAccentDark = RGB(29, 78, 216);   // #1D4ED8 Deep Cobalt
constexpr COLORREF kColInk = RGB(15, 23, 42);           // #0F172A
constexpr COLORREF kColMuted = RGB(100, 116, 139);      // #64748B

enum CtrlId : int {
    kEditHkSelect = 5001,
    kEditHkSticky = 5002,
    kEditHkPip = 5003,
    kEditHkGif = 5004,

    kComboGifFps = 5010,
    kEditGifMaxMb = 5011,
    kChkGifCursor = 5012,
    kChkGifRipple = 5013,

    kChkAutostart = 5030,
    kEditPipOpacity = 5031,
    kEditPipSnap = 5032,
    kComboLogLevel = 5033,

    kBtnResetDefaults = 5040,
    kBtnSaveApply = 5041,
    kBtnCancel = 5042
};

std::string ReadEditUtf8(HWND dlg, int id) {
    HWND ctrl = ::GetDlgItem(dlg, id);
    if (ctrl == nullptr) return {};
    const int len = ::GetWindowTextLengthW(ctrl);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1u, L'\0');
    const int got = ::GetWindowTextW(ctrl, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(std::max(0, got)));
    const size_t first = buf.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return {};
    const size_t last = buf.find_last_not_of(L" \t\r\n");
    return WideToUtf8Lossy(std::wstring_view(buf.data() + first, last - first + 1u));
}

void SetEditUtf8(HWND dlg, int id, const std::string& val) noexcept {
    HWND ctrl = ::GetDlgItem(dlg, id);
    if (ctrl != nullptr) {
        const std::wstring w = Utf8ToWideLossy(val);
        ::SetWindowTextW(ctrl, w.c_str());
    }
}

void SetEditInt(HWND dlg, int id, int32_t val) noexcept {
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%d", static_cast<int>(val));
    HWND ctrl = ::GetDlgItem(dlg, id);
    if (ctrl != nullptr) ::SetWindowTextW(ctrl, buf);
}

int32_t ReadEditInt(HWND dlg, int id, int32_t fallback) noexcept {
    const std::string s = ReadEditUtf8(dlg, id);
    if (s.empty()) return fallback;
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    return (end != s.c_str()) ? static_cast<int32_t>(v) : fallback;
}

void SelectComboText(HWND dlg, int id, const wchar_t* text) noexcept {
    HWND cb = ::GetDlgItem(dlg, id);
    if (cb == nullptr) return;
    const LRESULT idx = ::SendMessageW(cb, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(text));
    if (idx != CB_ERR) {
        ::SendMessageW(cb, CB_SETCURSEL, static_cast<WPARAM>(idx), 0);
    } else {
        ::SetWindowTextW(cb, text);
    }
}

std::string ReadComboUtf8(HWND dlg, int id) {
    HWND cb = ::GetDlgItem(dlg, id);
    if (cb == nullptr) return {};
    const LRESULT sel = ::SendMessageW(cb, CB_GETCURSEL, 0, 0);
    if (sel != CB_ERR) {
        const LRESULT len = ::SendMessageW(cb, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0);
        if (len > 0) {
            std::wstring buf(static_cast<size_t>(len) + 1u, L'\0');
            ::SendMessageW(cb, CB_GETLBTEXT, static_cast<WPARAM>(sel), reinterpret_cast<LPARAM>(buf.data()));
            buf.resize(static_cast<size_t>(len));
            return WideToUtf8Lossy(buf);
        }
    }
    return ReadEditUtf8(dlg, id);
}

bool IsChecked(HWND dlg, int id) noexcept {
    return ::SendDlgItemMessageW(dlg, id, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void SetChecked(HWND dlg, int id, bool checked) noexcept {
    ::SendDlgItemMessageW(dlg, id, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

}  // namespace

SettingsWindow::~SettingsWindow() noexcept {
    Close();
}

void SettingsWindow::ReleaseThemeResources() noexcept {
    ui_font_.Reset();
    bold_font_.Reset();
    title_font_.Reset();
    canvas_brush_.Reset();
    card_brush_.Reset();
}

Status SettingsWindow::EnsureWindowClassRegistered(HINSTANCE hinstance) noexcept {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &SettingsWindow::WndProc;
    wc.hInstance = hinstance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kSettingsWndClass;
    if (::RegisterClassExW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to register SettingsWindow class", ::GetLastError());
    }
    return Status::Ok();
}

int SettingsWindow::S(int dip) const noexcept {
    return static_cast<int>(std::lround(static_cast<double>(dip) * DpiScaleFactor(dpi_)));
}

HWND SettingsWindow::CreateCtrl(
    DWORD ex_style,
    const wchar_t* cls,
    const wchar_t* text,
    DWORD style,
    int x,
    int y,
    int w,
    int h,
    int id) noexcept {
    HWND ctrl = ::CreateWindowExW(
        ex_style, cls, text, WS_CHILD | WS_VISIBLE | style,
        S(x), S(y), S(w), S(h),
        hwnd_.Get(), reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinstance_, nullptr);
    if (ctrl != nullptr && ui_font_.IsValid()) {
        ::SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_.Get()), FALSE);
    }
    if (ctrl != nullptr && std::wcscmp(cls, L"EDIT") == 0) {
        ::ImmAssociateContext(ctrl, nullptr);
    }
    return ctrl;
}

Status SettingsWindow::Show(
    HINSTANCE hinstance,
    HWND owner_hwnd,
    const AppConfig& initial_config,
    ApplyCallback on_apply) {
    if (IsOpen()) {
        ::ShowWindow(hwnd_.Get(), SW_RESTORE);
        ::SetForegroundWindow(hwnd_.Get());
        return Status::Ok();
    }
    if (Status cls = EnsureWindowClassRegistered(hinstance); !cls.ok()) {
        return cls;
    }

    hinstance_ = hinstance;
    initial_config_ = initial_config;
    on_apply_ = std::move(on_apply);

    const auto monitors = EnumerateDisplayMonitors();
    POINT cur{};
    ::GetCursorPos(&cur);
    const int mi = FindMonitorIndexForRect(PhysicalRect{cur.x, cur.y, 1, 1}, monitors.data(), monitors.size());
    dpi_ = (mi >= 0) ? monitors[static_cast<size_t>(mi)].dpi_x : QuerySystemDpi();
    const PhysicalRect wa = (mi >= 0) ? monitors[static_cast<size_t>(mi)].work_area : PhysicalRect{0, 0, 1280, 800};

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    const DWORD ex_style = WS_EX_DLGMODALFRAME;
    RECT rc{0, 0, S(548), S(412)};
    ::AdjustWindowRectEx(&rc, style, FALSE, ex_style);
    const int win_w = rc.right - rc.left;
    const int win_h = rc.bottom - rc.top;
    const int win_x = wa.x + std::max(0, (wa.width - win_w) / 2);
    const int win_y = wa.y + std::max(0, (wa.height - win_h) / 2);

    ui_font_.Reset(::CreateFontW(
        -S(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));
    bold_font_.Reset(::CreateFontW(
        -S(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));
    title_font_.Reset(::CreateFontW(
        -S(16), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));
    canvas_brush_.Reset(::CreateSolidBrush(kColCanvas));
    card_brush_.Reset(::CreateSolidBrush(kColCard));

    HWND hwnd = ::CreateWindowExW(
        ex_style, kSettingsWndClass, L"LivePin \u8BBE\u7F6E\u4E2D\u5FC3 (v1.3.0)", style,
        win_x, win_y, win_w, win_h, owner_hwnd, nullptr, hinstance_, this);
    if (hwnd == nullptr) {
        ReleaseThemeResources();
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to create SettingsWindow", ::GetLastError());
    }
    hwnd_.Reset(hwnd);
    ::ImmAssociateContext(hwnd, nullptr);

    BuildControls();
    PopulateFromConfig(initial_config_);

    ::ShowWindow(hwnd, SW_SHOW);
    ::SetForegroundWindow(hwnd);
    return Status::Ok();
}

void SettingsWindow::Close() noexcept {
    if (hwnd_.IsValid()) {
        ::DestroyWindow(hwnd_.Get());
        hwnd_.Release();
    }
    ReleaseThemeResources();
}

void SettingsWindow::BuildControls() noexcept {
    auto add_label = [&](const wchar_t* txt, int x, int y, int w) {
        CreateCtrl(0, L"STATIC", txt, SS_LEFT | SS_CENTERIMAGE, x, y, w, 22, 0);
    };

    // Card 1: Global Hotkeys (card y = 72..172)
    add_label(L"\u667A\u80FD\u6846\u9009:", 32, 102, 76);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 112, 101, 140, 24, kEditHkSelect);
    add_label(L"\u622A\u56FE:", 284, 102, 76);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 364, 101, 148, 24, kEditHkSticky);
    add_label(L"\u5C40\u90E8\u753B\u4E2D\u753B:", 32, 134, 76);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 112, 133, 140, 24, kEditHkPip);
    add_label(L"\u6781\u901F\u5F55 GIF:", 284, 134, 76);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 364, 133, 148, 24, kEditHkGif);

    // Card 2: Instant GIF (card y = 184..254)
    add_label(L"\u5E27\u7387 (FPS):", 32, 214, 72);
    HWND cb_fps = CreateCtrl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 108, 212, 64, 140, kComboGifFps);
    for (const wchar_t* v : {L"10", L"12", L"15", L"20", L"24"}) {
        ::SendMessageW(cb_fps, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(v));
    }
    add_label(L"\u4F53\u79EF\u4E0A\u9650 (MB):", 184, 214, 92);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 280, 213, 48, 24, kEditGifMaxMb);
    CreateCtrl(0, L"BUTTON", L"\u5F55\u5236\u5149\u6807", WS_TABSTOP | BS_AUTOCHECKBOX, 344, 214, 80, 22, kChkGifCursor);
    CreateCtrl(0, L"BUTTON", L"\u70B9\u51FB\u6CE2\u7EB9", WS_TABSTOP | BS_AUTOCHECKBOX, 430, 214, 82, 22, kChkGifRipple);

    // Card 3: General & PiP (card y = 266..354)
    CreateCtrl(0, L"BUTTON", L"\u968F Windows \u5F00\u673A\u81EA\u52A8\u542F\u52A8", WS_TABSTOP | BS_AUTOCHECKBOX, 32, 294, 198, 22, kChkAutostart);
    add_label(L"\u65E5\u5FD7\u7EA7\u522B:", 284, 294, 68);
    HWND cb_log = CreateCtrl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 356, 292, 156, 140, kComboLogLevel);
    for (const wchar_t* lv : {L"debug", L"info", L"warn", L"error"}) {
        ::SendMessageW(cb_log, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lv));
    }
    add_label(L"\u753B\u4E2D\u753B\u9ED8\u8BA4\u900F\u660E\u5EA6 (%):", 32, 322, 152);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 188, 321, 56, 24, kEditPipOpacity);
    add_label(L"\u8FB9\u7F18\u5438\u9644\u9608\u503C (px):", 284, 322, 124);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 412, 321, 56, 24, kEditPipSnap);

    // Footer owner-drawn modern buttons (y = 368..398)
    CreateCtrl(0, L"BUTTON", L"\u6062\u590D\u9ED8\u8BA4", WS_TABSTOP | BS_OWNERDRAW, 16, 368, 96, 30, kBtnResetDefaults);
    CreateCtrl(0, L"BUTTON", L"\u4FDD\u5B58\u5E76\u5E94\u7528", WS_TABSTOP | BS_OWNERDRAW, 328, 368, 108, 30, kBtnSaveApply);
    CreateCtrl(0, L"BUTTON", L"\u53D6\u6D88", WS_TABSTOP | BS_OWNERDRAW, 444, 368, 88, 30, kBtnCancel);
}

void SettingsWindow::PaintChrome(HDC hdc) noexcept {
    RECT cl{};
    ::GetClientRect(hwnd_.Get(), &cl);
    if (canvas_brush_.IsValid()) {
        ::FillRect(hdc, &cl, canvas_brush_.Get());
    }

    // Crisp white header band with a restrained 3px cobalt-blue top accent bar
    RECT hdr{0, 0, cl.right, S(58)};
    if (card_brush_.IsValid()) ::FillRect(hdc, &hdr, card_brush_.Get());
    UniqueBrush accent_br(::CreateSolidBrush(kColAccent));
    RECT top_bar{0, 0, cl.right, S(3)};
    ::FillRect(hdc, &top_bar, accent_br.Get());

    UniquePen div_pen(::CreatePen(PS_SOLID, 1, kColBorder));
    HGDIOBJ old_pen = ::SelectObject(hdc, div_pen.Get());
    ::MoveToEx(hdc, 0, S(58), nullptr);
    ::LineTo(hdc, cl.right, S(58));

    ::SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ old_font = ::SelectObject(hdc, title_font_.Get());
    ::SetTextColor(hdc, kColInk);
    RECT title_rc{S(20), S(11), cl.right - S(20), S(34)};
    ::DrawTextW(hdc, L"LivePin \u8BBE\u7F6E\u4E2D\u5FC3", -1, &title_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    ::SelectObject(hdc, ui_font_.Get());
    ::SetTextColor(hdc, kColMuted);
    RECT sub_rc{S(20), S(34), cl.right - S(20), S(52)};
    ::DrawTextW(hdc, L"\u5FEB\u6377\u952E\u3001GIF \u5F55\u5236\u4E0E\u753B\u4E2D\u753B\u504F\u597D\u8BBE\u7F6E", -1, &sub_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Three clean white cards with 1px slate hairline borders & restrained cobalt section titles
    auto draw_card = [&](int top_dip, int bot_dip, const wchar_t* heading) {
        HGDIOBJ ob = ::SelectObject(hdc, card_brush_.Get());
        ::RoundRect(hdc, S(16), S(top_dip), S(532), S(bot_dip), S(8), S(8));
        ::SelectObject(hdc, ob);

        RECT bar{S(26), S(top_dip + 11), S(29), S(top_dip + 23)};
        ::FillRect(hdc, &bar, accent_br.Get());

        ::SelectObject(hdc, bold_font_.Get());
        ::SetTextColor(hdc, kColAccentDark);
        RECT hrc{S(35), S(top_dip + 8), S(516), S(top_dip + 26)};
        ::DrawTextW(hdc, heading, -1, &hrc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    };

    draw_card(70, 170, L"\u5168\u5C40\u5FEB\u6377\u952E");
    draw_card(182, 252, L"\u6781\u901F\u5F55 GIF");
    draw_card(264, 356, L"\u901A\u7528\u4E0E\u753B\u4E2D\u753B");

    ::SelectObject(hdc, old_font);
    ::SelectObject(hdc, old_pen);
}

void SettingsWindow::DrawOwnerButton(const DRAWITEMSTRUCT* dis) noexcept {
    if (dis == nullptr) return;
    const bool is_primary = (dis->CtlID == kBtnSaveApply);
    const bool pressed = (dis->itemState & ODS_SELECTED) != 0;

    const COLORREF bg_col = is_primary
        ? (pressed ? kColAccentDark : kColAccent)
        : (pressed ? kColBorder : kColCard);
    const COLORREF bdr_col = is_primary ? bg_col : kColBtnBorder;
    const COLORREF txt_col = is_primary ? RGB(255, 255, 255) : kColInk;

    UniqueBrush br(::CreateSolidBrush(bg_col));
    UniquePen pen(::CreatePen(PS_SOLID, 1, bdr_col));
    HGDIOBJ ob = ::SelectObject(dis->hDC, br.Get());
    HGDIOBJ op = ::SelectObject(dis->hDC, pen.Get());
    ::RoundRect(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom, S(6), S(6));
    ::SelectObject(dis->hDC, op);
    ::SelectObject(dis->hDC, ob);

    wchar_t text[64]{};
    ::GetWindowTextW(dis->hwndItem, text, 64);
    ::SetBkMode(dis->hDC, TRANSPARENT);
    ::SetTextColor(dis->hDC, txt_col);
    HGDIOBJ of = ::SelectObject(dis->hDC, is_primary ? bold_font_.Get() : ui_font_.Get());
    RECT tr = dis->rcItem;
    ::DrawTextW(dis->hDC, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    ::SelectObject(dis->hDC, of);
}

void SettingsWindow::PopulateFromConfig(const AppConfig& cfg) noexcept {
    HWND d = hwnd_.Get();
    if (d == nullptr) return;

    SetEditUtf8(d, kEditHkSelect, FormatHotkeyChord(cfg.hotkeys.region_select));
    SetEditUtf8(d, kEditHkSticky, FormatHotkeyChord(cfg.hotkeys.live_sticky));
    SetEditUtf8(d, kEditHkPip, FormatHotkeyChord(cfg.hotkeys.live_pip));
    SetEditUtf8(d, kEditHkGif, FormatHotkeyChord(cfg.hotkeys.instant_gif));

    wchar_t fps_buf[16]{};
    std::swprintf(fps_buf, 16, L"%d", static_cast<int>(cfg.gif.target_fps));
    SelectComboText(d, kComboGifFps, fps_buf);
    SetEditInt(d, kEditGifMaxMb, cfg.gif.max_file_size_mb);
    SetChecked(d, kChkGifCursor, cfg.gif.draw_cursor);
    SetChecked(d, kChkGifRipple, cfg.gif.draw_click_ripple);

    SetChecked(d, kChkAutostart, cfg.start_with_windows);
    SetEditInt(d, kEditPipOpacity, cfg.pip.default_opacity_percent);
    SetEditInt(d, kEditPipSnap, cfg.pip.snap_threshold_px);
    SelectComboText(d, kComboLogLevel, Utf8ToWideLossy(cfg.log_level).c_str());
}

bool SettingsWindow::CollectAndValidate(AppConfig* out_cfg, std::wstring* err_msg) const {
    if (out_cfg == nullptr || !hwnd_.IsValid()) return false;
    HWND d = hwnd_.Get();
    AppConfig cfg = initial_config_;

    auto parse_hk = [&](int id, const wchar_t* label, HotkeyBinding* dst) -> bool {
        const std::string text = ReadEditUtf8(d, id);
        auto r = ParseHotkeyChord(text);
        if (!r.ok()) {
            if (err_msg != nullptr) {
                *err_msg = std::wstring(label) + L" \u5FEB\u6377\u952E\u683C\u5F0F\u65E0\u6548\uFF08\u793A\u4F8B\uFF1ACtrl+Shift+A \u6216 Alt+1\uFF09";
            }
            return false;
        }
        *dst = r.value();
        return true;
    };

    if (!parse_hk(kEditHkSelect, L"\u667A\u80FD\u6846\u9009", &cfg.hotkeys.region_select) ||
        !parse_hk(kEditHkSticky, L"\u622A\u56FE", &cfg.hotkeys.live_sticky) ||
        !parse_hk(kEditHkPip, L"\u5C40\u90E8\u753B\u4E2D\u753B", &cfg.hotkeys.live_pip) ||
        !parse_hk(kEditHkGif, L"\u6781\u901F\u5F55 GIF", &cfg.hotkeys.instant_gif)) {
        return false;
    }

    const std::string fps_s = ReadComboUtf8(d, kComboGifFps);
    cfg.gif.target_fps = std::clamp<int32_t>(fps_s.empty() ? 15 : std::atoi(fps_s.c_str()), 5, 30);
    cfg.gif.max_file_size_mb = std::clamp<int32_t>(ReadEditInt(d, kEditGifMaxMb, 25), 5, 100);
    cfg.gif.draw_cursor = IsChecked(d, kChkGifCursor);
    cfg.gif.draw_click_ripple = IsChecked(d, kChkGifRipple);

    cfg.start_with_windows = IsChecked(d, kChkAutostart);
    cfg.pip.default_opacity_percent = std::clamp<int32_t>(ReadEditInt(d, kEditPipOpacity, 100), 30, 100);
    cfg.pip.snap_threshold_px = std::clamp<int32_t>(ReadEditInt(d, kEditPipSnap, 12), 0, 64);
    cfg.log_level = ReadComboUtf8(d, kComboLogLevel);
    if (cfg.log_level.empty()) cfg.log_level = "info";

    *out_cfg = std::move(cfg);
    return true;
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<SettingsWindow*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SettingsWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return (self != nullptr) ? self->HandleMessage(hwnd, msg, wparam, lparam)
                             : ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT SettingsWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = ::BeginPaint(hwnd, &ps);
            PaintChrome(hdc);
            ::EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wparam);
            ::SetTextColor(hdc, kColInk);
            ::SetBkColor(hdc, kColCard);
            return reinterpret_cast<LRESULT>(card_brush_.Get());
        }

        case WM_DRAWITEM:
            DrawOwnerButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lparam));
            return TRUE;

        case WM_COMMAND: {
            const int id = LOWORD(wparam);
            switch (id) {
                case kBtnResetDefaults:
                    PopulateFromConfig(AppConfig::WithDefaults());
                    return 0;
                case kBtnSaveApply: {
                    AppConfig next{};
                    std::wstring err;
                    if (!CollectAndValidate(&next, &err)) {
                        ::MessageBoxW(hwnd, err.c_str(), L"LivePin \u8BBE\u7F6E\u6821\u9A8C", MB_ICONWARNING | MB_OK);
                        return 0;
                    }
                    if (!on_apply_ || on_apply_(next)) {
                        ::DestroyWindow(hwnd);
                    }
                    return 0;
                }
                case kBtnCancel:
                    ::DestroyWindow(hwnd);
                    return 0;
                default:
                    break;
            }
            break;
        }

        case WM_CLOSE:
            ::DestroyWindow(hwnd);
            return 0;

        case WM_NCDESTROY:
            hwnd_.Release();
            ReleaseThemeResources();
            break;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace livepin
