#include "livepin/app/settings_window.h"

#include <commctrl.h>
#include <imm.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <string>

#include "livepin/core/i18n.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/version.h"

namespace livepin {
namespace {

constexpr wchar_t kSettingsWndClass[] = L"LivePin.SettingsWindow.v1";
constexpr wchar_t kHotkeyBoxClass[] = L"LivePin.HotkeyBox.v1";

// Restrained Light-Slate + Cobalt Blue palette
constexpr COLORREF kColCanvas = RGB(248, 250, 252);     // #F8FAFC
constexpr COLORREF kColCard = RGB(255, 255, 255);       // #FFFFFF
constexpr COLORREF kColBorder = RGB(226, 232, 240);     // #E2E8F0
constexpr COLORREF kColBtnBorder = RGB(203, 213, 225);  // #CBD5E1
constexpr COLORREF kColAccent = RGB(37, 99, 235);       // #2563EB Cobalt Blue
constexpr COLORREF kColAccentDark = RGB(29, 78, 216);   // #1D4ED8 Deep Cobalt
constexpr COLORREF kColAccentSoft = RGB(239, 246, 255); // #EFF6FF Soft Cobalt Tint
constexpr COLORREF kColWarn = RGB(180, 83, 9);          // #B45309 Amber Hint
constexpr COLORREF kColInk = RGB(15, 23, 42);           // #0F172A
constexpr COLORREF kColMuted = RGB(100, 116, 139);      // #64748B

enum CtrlId : int {
    kEditHkSelect = 5001,
    kEditHkSticky = 5002,
    kEditHkPip = 5003,
    kEditHkGif = 5004,
    kEditHkToggleHide = 5005,

    kComboGifFps = 5010,
    kEditGifMaxMb = 5011,
    kChkGifCursor = 5012,
    kChkGifRipple = 5013,

    kChkAutostart = 5030,
    kChkRecentCaptures = 5034,
    kEditPipOpacity = 5031,
    kEditPipSnap = 5032,
    kComboLogLevel = 5033,
    kComboLanguage = 5035,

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

uint32_t QueryCurrentModifiers() noexcept {
    uint32_t mods = kHotkeyModNone;
    if ((::GetKeyState(VK_CONTROL) & 0x8000) != 0) mods |= kHotkeyModCtrl;
    if ((::GetKeyState(VK_MENU) & 0x8000) != 0) mods |= kHotkeyModAlt;
    if ((::GetKeyState(VK_SHIFT) & 0x8000) != 0) mods |= kHotkeyModShift;
    if ((::GetKeyState(VK_LWIN) & 0x8000) != 0 || (::GetKeyState(VK_RWIN) & 0x8000) != 0) {
        mods |= kHotkeyModWin;
    }
    return mods;
}

}  // namespace

bool IsModifierVirtualKey(uint32_t vk) noexcept {
    switch (vk) {
        case VK_SHIFT:
        case VK_LSHIFT:
        case VK_RSHIFT:
        case VK_CONTROL:
        case VK_LCONTROL:
        case VK_RCONTROL:
        case VK_MENU:
        case VK_LMENU:
        case VK_RMENU:
        case VK_LWIN:
        case VK_RWIN:
            return true;
        default:
            return false;
    }
}

bool CanBindWithoutModifier(uint32_t vk) noexcept {
    return (vk >= VK_F1 && vk <= VK_F24) || vk == VK_SNAPSHOT || vk == VK_PAUSE;
}

bool IsSupportedHotkeyVirtualKey(uint32_t vk) noexcept {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return true;
    if (vk >= VK_F1 && vk <= VK_F24) return true;
    switch (vk) {
        case VK_SPACE:
        case VK_TAB:
        case VK_RETURN:
        case VK_SNAPSHOT:
        case VK_PAUSE:
        case VK_INSERT:
        case VK_DELETE:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_LEFT:
        case VK_UP:
        case VK_RIGHT:
        case VK_DOWN:
        case VK_OEM_3:
        case VK_OEM_MINUS:
        case VK_OEM_PLUS:
            return true;
        default:
            return false;
    }
}

std::string FormatHotkeyRecordingPreview(uint32_t modifiers) {
    std::string out;
    auto append = [&out](const char* s) {
        if (!out.empty()) out.push_back('+');
        out.append(s);
    };
    if (modifiers & kHotkeyModCtrl) append("Ctrl");
    if (modifiers & kHotkeyModAlt) append("Alt");
    if (modifiers & kHotkeyModShift) append("Shift");
    if (modifiers & kHotkeyModWin) append("Win");
    if (!out.empty()) {
        out.append("+...");
    }
    return out;
}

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

    WNDCLASSEXW hkwc{};
    hkwc.cbSize = sizeof(hkwc);
    hkwc.lpfnWndProc = &SettingsWindow::HotkeyBoxWndProc;
    hkwc.hInstance = hinstance;
    hkwc.hCursor = ::LoadCursorW(nullptr, IDC_HAND);
    hkwc.hbrBackground = nullptr;
    hkwc.lpszClassName = kHotkeyBoxClass;
    if (::RegisterClassExW(&hkwc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to register HotkeyBox class", ::GetLastError());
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
    ApplyCallback on_apply,
    CloseCallback on_close) {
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
    on_close_ = std::move(on_close);
    hotkey_slots_ = {};

    const auto monitors = EnumerateDisplayMonitors();
    POINT cur{};
    ::GetCursorPos(&cur);
    const int mi = FindMonitorIndexForRect(PhysicalRect{cur.x, cur.y, 1, 1}, monitors.data(), monitors.size());
    dpi_ = (mi >= 0) ? monitors[static_cast<size_t>(mi)].dpi_x : QuerySystemDpi();
    const PhysicalRect wa = (mi >= 0) ? monitors[static_cast<size_t>(mi)].work_area : PhysicalRect{0, 0, 1280, 800};

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    const DWORD ex_style = WS_EX_DLGMODALFRAME;
    RECT rc{0, 0, S(548), S(502)};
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
        ex_style, kSettingsWndClass,
        Tr(L"LivePin \u8BBE\u7F6E\u4E2D\u5FC3 (v" LIVEPIN_VERSION_WSTRING L")", L"LivePin Settings (v" LIVEPIN_VERSION_WSTRING L")"),
        style,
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

void SettingsWindow::CreateHotkeyBox(size_t slot_index, int x, int y, int w, int h, int id) noexcept {
    if (slot_index >= hotkey_slots_.size()) return;
    HWND ctrl = ::CreateWindowExW(
        0, kHotkeyBoxClass, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        S(x), S(y), S(w), S(h),
        hwnd_.Get(), reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinstance_, this);
    if (ctrl != nullptr) {
        ::ImmAssociateContext(ctrl, nullptr);
    }
    hotkey_slots_[slot_index] = HotkeySlot{id, ctrl, HotkeyBinding{}, false, kHotkeyModNone, false};
}

SettingsWindow::HotkeySlot* SettingsWindow::FindHotkeySlot(HWND hwnd) noexcept {
    for (auto& slot : hotkey_slots_) {
        if (slot.hwnd == hwnd) return &slot;
    }
    return nullptr;
}

const SettingsWindow::HotkeySlot* SettingsWindow::FindHotkeySlotById(int id) const noexcept {
    for (const auto& slot : hotkey_slots_) {
        if (slot.ctrl_id == id) return &slot;
    }
    return nullptr;
}

void SettingsWindow::PaintHotkeyBox(const HotkeySlot& slot, HDC hdc) noexcept {
    RECT rc{};
    ::GetClientRect(slot.hwnd, &rc);

    const COLORREF bg_col = slot.recording ? kColAccentSoft : kColCard;
    const COLORREF bdr_col = slot.recording ? kColAccent : kColBtnBorder;
    const int bdr_w = slot.recording ? std::max(1, S(2)) : 1;

    UniqueBrush bg_br(::CreateSolidBrush(bg_col));
    UniquePen bdr_pen(::CreatePen(PS_SOLID, bdr_w, bdr_col));
    HGDIOBJ ob = ::SelectObject(hdc, bg_br.Get());
    HGDIOBJ op = ::SelectObject(hdc, bdr_pen.Get());
    ::RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, S(5), S(5));
    ::SelectObject(hdc, op);
    ::SelectObject(hdc, ob);

    std::wstring label;
    COLORREF txt_col = kColInk;
    HFONT font = ui_font_.Get();

    if (slot.recording) {
        if (slot.need_modifier_hint) {
            label = Tr(L"\u8BF7\u642D\u914D Ctrl / Alt / Shift", L"Use Ctrl / Alt / Shift");
            txt_col = kColWarn;
        } else if (slot.preview_mods != kHotkeyModNone) {
            label = Utf8ToWideLossy(FormatHotkeyRecordingPreview(slot.preview_mods));
            txt_col = kColAccentDark;
            font = bold_font_.Get();
        } else {
            label = Tr(L"\u8BF7\u6309\u4E0B\u5FEB\u6377\u952E...", L"Press shortcut...");
            txt_col = kColAccent;
        }
    } else if (slot.binding.IsValid()) {
        label = Utf8ToWideLossy(FormatHotkeyChord(slot.binding));
        txt_col = kColInk;
        font = bold_font_.Get();
    } else {
        label = Tr(L"\u672A\u8BBE\u7F6E", L"Not Set");
        txt_col = kColMuted;
    }

    ::SetBkMode(hdc, TRANSPARENT);
    ::SetTextColor(hdc, txt_col);
    HGDIOBJ of = ::SelectObject(hdc, font);
    RECT tr = rc;
    tr.left += S(6);
    tr.right -= S(6);
    ::DrawTextW(hdc, label.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    ::SelectObject(hdc, of);
}

LRESULT CALLBACK SettingsWindow::HotkeyBoxWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<SettingsWindow*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SettingsWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self != nullptr) {
        if (HotkeySlot* slot = self->FindHotkeySlot(hwnd); slot != nullptr) {
            return self->HandleHotkeyBoxMessage(slot, hwnd, msg, wparam, lparam);
        }
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT SettingsWindow::HandleHotkeyBoxMessage(
    HotkeySlot* slot,
    HWND hwnd,
    UINT msg,
    WPARAM wparam,
    LPARAM lparam) noexcept {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = ::BeginPaint(hwnd, &ps);
            PaintHotkeyBox(*slot, hdc);
            ::EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN:
            ::SetFocus(hwnd);
            return 0;

        case WM_SETFOCUS:
            slot->recording = true;
            slot->preview_mods = QueryCurrentModifiers();
            slot->need_modifier_hint = false;
            ::InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_KILLFOCUS:
            slot->recording = false;
            slot->preview_mods = kHotkeyModNone;
            slot->need_modifier_hint = false;
            ::InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_GETDLGCODE:
            return slot->recording ? DLGC_WANTALLKEYS : 0;

        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            if (!slot->recording) return 0;
            const uint32_t vk = static_cast<uint32_t>(wparam);
            const uint32_t mods = QueryCurrentModifiers();

            // Bare Esc cancels recording and restores the previous binding.
            if (vk == VK_ESCAPE && mods == kHotkeyModNone) {
                slot->recording = false;
                slot->preview_mods = kHotkeyModNone;
                slot->need_modifier_hint = false;
                ::InvalidateRect(hwnd, nullptr, FALSE);
                ::SetFocus(hwnd_.Get());
                return 0;
            }

            if (IsModifierVirtualKey(vk)) {
                slot->preview_mods = mods;
                slot->need_modifier_hint = false;
                ::InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            if (!IsSupportedHotkeyVirtualKey(vk)) {
                return 0;
            }

            if (mods == kHotkeyModNone && !CanBindWithoutModifier(vk)) {
                slot->need_modifier_hint = true;
                slot->preview_mods = kHotkeyModNone;
                ::InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            slot->binding = HotkeyBinding{mods, vk};
            slot->recording = false;
            slot->preview_mods = kHotkeyModNone;
            slot->need_modifier_hint = false;
            ::InvalidateRect(hwnd, nullptr, FALSE);
            ::SetFocus(hwnd_.Get());
            return 0;
        }

        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (slot->recording) {
                slot->preview_mods = QueryCurrentModifiers();
                ::InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_CHAR:
        case WM_SYSCHAR:
        case WM_DEADCHAR:
            // Suppress default system beep on Alt+<key> or regular character keys.
            return 0;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

void SettingsWindow::BuildControls() noexcept {
    auto add_label = [&](const wchar_t* txt, int x, int y, int w) {
        CreateCtrl(0, L"STATIC", txt, SS_LEFT | SS_CENTERIMAGE, x, y, w, 22, 0);
    };

    // Card 1: Global Hotkeys (card y = 70..202) — press-to-record boxes
    add_label(Tr(L"\u667A\u80FD\u6846\u9009:", L"Selector:"), 32, 102, 76);
    CreateHotkeyBox(0, 112, 100, 140, 26, kEditHkSelect);
    add_label(Tr(L"\u622A\u56FE:", L"Screenshot:"), 284, 102, 76);
    CreateHotkeyBox(1, 364, 100, 148, 26, kEditHkSticky);
    add_label(Tr(L"\u5C40\u90E8\u753B\u4E2D\u753B:", L"Live PiP:"), 32, 134, 76);
    CreateHotkeyBox(2, 112, 132, 140, 26, kEditHkPip);
    add_label(Tr(L"\u6781\u901F\u5F55 GIF:", L"Record GIF:"), 284, 134, 76);
    CreateHotkeyBox(3, 364, 132, 148, 26, kEditHkGif);
    add_label(Tr(L"\u9690\u85CF\u7F6E\u9876\u7A97:", L"Hide Pinned:"), 32, 166, 76);
    CreateHotkeyBox(4, 112, 164, 140, 26, kEditHkToggleHide);

    // Card 2: Instant GIF (card y = 214..284)
    add_label(Tr(L"\u5E27\u7387 (FPS):", L"FPS:"), 32, 246, 72);
    HWND cb_fps = CreateCtrl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 108, 244, 64, 140, kComboGifFps);
    for (const wchar_t* v : {L"10", L"12", L"15", L"20", L"24"}) {
        ::SendMessageW(cb_fps, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(v));
    }
    add_label(Tr(L"\u4F53\u79EF\u4E0A\u9650 (MB):", L"Max Size (MB):"), 184, 246, 92);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 280, 245, 48, 24, kEditGifMaxMb);
    CreateCtrl(0, L"BUTTON", Tr(L"\u5F55\u5236\u5149\u6807", L"Cursor"), WS_TABSTOP | BS_AUTOCHECKBOX, 344, 246, 80, 22, kChkGifCursor);
    CreateCtrl(0, L"BUTTON", Tr(L"\u70B9\u51FB\u6CE2\u7EB9", L"Click Ripple"), WS_TABSTOP | BS_AUTOCHECKBOX, 430, 246, 92, 22, kChkGifRipple);

    // Card 3: General & PiP (card y = 296..446)
    CreateCtrl(0, L"BUTTON", Tr(L"\u968F Windows \u5F00\u673A\u81EA\u52A8\u542F\u52A8", L"Launch at Windows startup"), WS_TABSTOP | BS_AUTOCHECKBOX, 32, 326, 212, 22, kChkAutostart);
    add_label(Tr(L"\u65E5\u5FD7\u7EA7\u522B:", L"Log Level:"), 284, 326, 72);
    HWND cb_log = CreateCtrl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 360, 324, 152, 140, kComboLogLevel);
    for (const wchar_t* lv : {L"debug", L"info", L"warn", L"error"}) {
        ::SendMessageW(cb_log, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lv));
    }
    add_label(Tr(L"\u753B\u4E2D\u753B\u9ED8\u8BA4\u900F\u660E\u5EA6 (%):", L"PiP Opacity (%):"), 32, 354, 152);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 188, 353, 56, 24, kEditPipOpacity);
    add_label(Tr(L"\u8FB9\u7F18\u5438\u9644\u9608\u503C (px):", L"Edge Snap (px):"), 284, 354, 124);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 412, 353, 56, 24, kEditPipSnap);
    CreateCtrl(0, L"BUTTON",
               Tr(L"\u8BB0\u5F55\u6700\u8FD1\u622A\u56FE\uFF08\u4EC5\u5185\u5B58\uFF0C\u6700\u591A 10 \u5F20 / 32 MB\uFF0C\u9000\u51FA\u5373\u6E05\u7A7A\uFF09",
                  L"Keep recent captures in RAM (up to 10 / 32 MB, wiped on exit)"),
               WS_TABSTOP | BS_AUTOCHECKBOX, 32, 384, 480, 22, kChkRecentCaptures);
    add_label(Tr(L"\u754C\u9762\u8BED\u8A00 / Language:", L"Language / \u754C\u9762\u8BED\u8A00:"), 32, 414, 152);
    HWND cb_lang = CreateCtrl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 188, 412, 156, 120, kComboLanguage);
    ::SendMessageW(cb_lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"\u7B80\u4F53\u4E2D\u6587 (zh-CN)"));
    ::SendMessageW(cb_lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English (en-US)"));

    // Footer owner-drawn modern buttons (y = 458..488)
    CreateCtrl(0, L"BUTTON", Tr(L"\u6062\u590D\u9ED8\u8BA4", L"Reset Defaults"), WS_TABSTOP | BS_OWNERDRAW, 16, 458, 108, 30, kBtnResetDefaults);
    CreateCtrl(0, L"BUTTON", Tr(L"\u4FDD\u5B58\u5E76\u5E94\u7528", L"Save & Apply"), WS_TABSTOP | BS_OWNERDRAW, 328, 458, 108, 30, kBtnSaveApply);
    CreateCtrl(0, L"BUTTON", Tr(L"\u53D6\u6D88", L"Cancel"), WS_TABSTOP | BS_OWNERDRAW, 444, 458, 88, 30, kBtnCancel);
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
    ::DrawTextW(hdc, Tr(L"LivePin \u8BBE\u7F6E\u4E2D\u5FC3", L"LivePin Settings"), -1, &title_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    ::SelectObject(hdc, ui_font_.Get());
    ::SetTextColor(hdc, kColMuted);
    RECT sub_rc{S(20), S(34), cl.right - S(20), S(52)};
    ::DrawTextW(hdc, Tr(L"\u5FEB\u6377\u952E\u3001GIF \u5F55\u5236\u4E0E\u753B\u4E2D\u753B\u504F\u597D\u8BBE\u7F6E", L"Hotkeys, GIF recording, Live PiP & language preferences"), -1, &sub_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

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

    draw_card(70, 202, Tr(L"\u5168\u5C40\u5FEB\u6377\u952E", L"Global Hotkeys"));
    ::SelectObject(hdc, ui_font_.Get());
    ::SetTextColor(hdc, kColMuted);
    RECT hk_hint_rc{S(142), S(78), S(516), S(96)};
    ::DrawTextW(hdc, Tr(L"\uFF08\u70B9\u51FB\u8F93\u5165\u6846\u540E\u76F4\u63A5\u6309\u4E0B\u7EC4\u5408\u952E\uFF0CEsc \u53D6\u6D88\uFF09", L"(Click a box & press keys, Esc to cancel)"), -1, &hk_hint_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    draw_card(214, 284, Tr(L"\u6781\u901F\u5F55 GIF", L"Instant GIF"));
    draw_card(296, 446, Tr(L"\u901A\u7528\u4E0E\u753B\u4E2D\u753B", L"General & Live PiP"));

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

    const HotkeyBinding bindings[5] = {
        cfg.hotkeys.region_select,
        cfg.hotkeys.live_sticky,
        cfg.hotkeys.live_pip,
        cfg.hotkeys.instant_gif,
        cfg.hotkeys.toggle_hide_all
    };
    for (size_t i = 0; i < hotkey_slots_.size(); ++i) {
        hotkey_slots_[i].binding = bindings[i];
        hotkey_slots_[i].recording = false;
        hotkey_slots_[i].preview_mods = kHotkeyModNone;
        hotkey_slots_[i].need_modifier_hint = false;
        if (hotkey_slots_[i].hwnd != nullptr) {
            ::InvalidateRect(hotkey_slots_[i].hwnd, nullptr, FALSE);
        }
    }

    wchar_t fps_buf[16]{};
    std::swprintf(fps_buf, 16, L"%d", static_cast<int>(cfg.gif.target_fps));
    SelectComboText(d, kComboGifFps, fps_buf);
    SetEditInt(d, kEditGifMaxMb, cfg.gif.max_file_size_mb);
    SetChecked(d, kChkGifCursor, cfg.gif.draw_cursor);
    SetChecked(d, kChkGifRipple, cfg.gif.draw_click_ripple);

    SetChecked(d, kChkAutostart, cfg.start_with_windows);
    SetChecked(d, kChkRecentCaptures, cfg.recent_captures_enabled);
    SetEditInt(d, kEditPipOpacity, cfg.pip.default_opacity_percent);
    SetEditInt(d, kEditPipSnap, cfg.pip.snap_threshold_px);
    SelectComboText(d, kComboLogLevel, Utf8ToWideLossy(cfg.log_level).c_str());
    if (HWND cb_lang = ::GetDlgItem(d, kComboLanguage); cb_lang != nullptr) {
        const WPARAM lang_idx = (ParseUiLanguage(cfg.ui_language) == UiLanguage::kEnUs) ? 1u : 0u;
        ::SendMessageW(cb_lang, CB_SETCURSEL, lang_idx, 0);
    }
}

bool SettingsWindow::CollectAndValidate(AppConfig* out_cfg, std::wstring* err_msg) const {
    if (out_cfg == nullptr || !hwnd_.IsValid()) return false;
    HWND d = hwnd_.Get();
    AppConfig cfg = initial_config_;

    auto read_hk = [&](int id, const wchar_t* label, HotkeyBinding* dst) -> bool {
        const HotkeySlot* slot = FindHotkeySlotById(id);
        if (slot == nullptr || !slot->binding.IsValid()) {
            if (err_msg != nullptr) {
                *err_msg = std::wstring(label) +
                    Tr(L" \u5C1A\u672A\u8BBE\u7F6E\u6709\u6548\u5FEB\u6377\u952E\uFF0C\u8BF7\u70B9\u51FB\u8F93\u5165\u6846\u5E76\u6309\u4E0B\u7EC4\u5408\u952E\u3002",
                       L" does not have a valid hotkey. Click the box and press a key combination.");
            }
            return false;
        }
        *dst = slot->binding;
        return true;
    };

    if (!read_hk(kEditHkSelect, Tr(L"\u667A\u80FD\u6846\u9009", L"Region Selector"), &cfg.hotkeys.region_select) ||
        !read_hk(kEditHkSticky, Tr(L"\u622A\u56FE", L"Screenshot"), &cfg.hotkeys.live_sticky) ||
        !read_hk(kEditHkPip, Tr(L"\u5C40\u90E8\u753B\u4E2D\u753B", L"Live PiP"), &cfg.hotkeys.live_pip) ||
        !read_hk(kEditHkGif, Tr(L"\u6781\u901F\u5F55 GIF", L"Record GIF"), &cfg.hotkeys.instant_gif) ||
        !read_hk(kEditHkToggleHide, Tr(L"\u9690\u85CF\u7F6E\u9876\u7A97", L"Hide Pinned"), &cfg.hotkeys.toggle_hide_all)) {
        return false;
    }

    const HotkeyBinding all_hk[5] = {
        cfg.hotkeys.region_select,
        cfg.hotkeys.live_sticky,
        cfg.hotkeys.live_pip,
        cfg.hotkeys.instant_gif,
        cfg.hotkeys.toggle_hide_all
    };
    const wchar_t* all_names[5] = {
        Tr(L"\u667A\u80FD\u6846\u9009", L"Region Selector"),
        Tr(L"\u622A\u56FE", L"Screenshot"),
        Tr(L"\u5C40\u90E8\u753B\u4E2D\u753B", L"Live PiP"),
        Tr(L"\u6781\u901F\u5F55 GIF", L"Record GIF"),
        Tr(L"\u9690\u85CF\u7F6E\u9876\u7A97", L"Hide Pinned")
    };
    for (size_t i = 0; i < 5; ++i) {
        for (size_t j = i + 1; j < 5; ++j) {
            if (all_hk[i] == all_hk[j]) {
                if (err_msg != nullptr) {
                    *err_msg = std::wstring(all_names[i]) + Tr(L" \u4E0E ", L" and ") + all_names[j] +
                               Tr(L" \u4F7F\u7528\u4E86\u76F8\u540C\u7684\u5FEB\u6377\u952E\uFF08", L" share the same hotkey (") +
                               Utf8ToWideLossy(FormatHotkeyChord(all_hk[i])) +
                               Tr(L"\uFF09\uFF0C\u8BF7\u5206\u522B\u8BBE\u7F6E\u3002", L"). Please assign distinct keys.");
                }
                return false;
            }
        }
    }

    const std::string fps_s = ReadComboUtf8(d, kComboGifFps);
    cfg.gif.target_fps = std::clamp<int32_t>(fps_s.empty() ? 15 : std::atoi(fps_s.c_str()), 5, 30);
    cfg.gif.max_file_size_mb = std::clamp<int32_t>(ReadEditInt(d, kEditGifMaxMb, 25), 5, 100);
    cfg.gif.draw_cursor = IsChecked(d, kChkGifCursor);
    cfg.gif.draw_click_ripple = IsChecked(d, kChkGifRipple);

    cfg.start_with_windows = IsChecked(d, kChkAutostart);
    cfg.recent_captures_enabled = IsChecked(d, kChkRecentCaptures);
    cfg.pip.default_opacity_percent = std::clamp<int32_t>(ReadEditInt(d, kEditPipOpacity, 100), 30, 100);
    cfg.pip.snap_threshold_px = std::clamp<int32_t>(ReadEditInt(d, kEditPipSnap, 12), 0, 64);
    cfg.log_level = ReadComboUtf8(d, kComboLogLevel);
    if (cfg.log_level.empty()) cfg.log_level = "info";
    if (HWND cb_lang = ::GetDlgItem(d, kComboLanguage); cb_lang != nullptr) {
        const LRESULT sel = ::SendMessageW(cb_lang, CB_GETCURSEL, 0, 0);
        cfg.ui_language = (sel == 1) ? "en-US" : "zh-CN";
    }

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

        case WM_LBUTTONDOWN:
            ::SetFocus(hwnd);
            return 0;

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

        case WM_NCDESTROY: {
            CloseCallback cb = std::move(on_close_);
            on_close_ = nullptr;
            hotkey_slots_ = {};
            hwnd_.Release();
            ReleaseThemeResources();
            if (cb) {
                cb();
            }
            break;
        }

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace livepin
