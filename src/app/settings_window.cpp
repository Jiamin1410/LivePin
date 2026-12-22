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

enum CtrlId : int {
    kEditHkSelect = 5001,
    kEditHkSticky = 5002,
    kEditHkPip = 5003,
    kEditHkGif = 5004,

    kComboGifFps = 5010,
    kEditGifMaxMb = 5011,
    kChkGifCursor = 5012,
    kChkGifRipple = 5013,

    kBtnPresetOpenAi = 5020,
    kBtnPresetDeepSeek = 5021,
    kBtnPresetOllama = 5022,
    kEditTransUrl = 5023,
    kEditTransModel = 5024,
    kEditTransKey = 5025,
    kChkShowKey = 5026,
    kComboTransLang = 5027,
    kEditTransTimeout = 5028,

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
    // Trim leading/trailing spaces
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

Status SettingsWindow::EnsureWindowClassRegistered(HINSTANCE hinstance) noexcept {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &SettingsWindow::WndProc;
    wc.hInstance = hinstance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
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
        ex_style,
        cls,
        text,
        WS_CHILD | WS_VISIBLE | style,
        S(x), S(y), S(w), S(h),
        hwnd_.Get(),
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        hinstance_,
        nullptr);
    if (ctrl != nullptr && ui_font_.IsValid()) {
        ::SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_.Get()), FALSE);
    }
    if (ctrl != nullptr && std::wcscmp(cls, L"EDIT") == 0) {
        // All Settings fields (hotkeys, URLs, API keys, numbers) are ASCII; disabling IME prevents
        // stray Pinyin popups and avoids third-party IME per-HWND USER handle leaks on destroy.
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
    show_api_key_ = false;

    const auto monitors = EnumerateDisplayMonitors();
    POINT cur{};
    ::GetCursorPos(&cur);
    const int mi = FindMonitorIndexForRect(PhysicalRect{cur.x, cur.y, 1, 1}, monitors.data(), monitors.size());
    dpi_ = (mi >= 0) ? monitors[static_cast<size_t>(mi)].dpi_x : QuerySystemDpi();
    const PhysicalRect wa = (mi >= 0) ? monitors[static_cast<size_t>(mi)].work_area : PhysicalRect{0, 0, 1280, 800};

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    const DWORD ex_style = WS_EX_DLGMODALFRAME;
    RECT rc{0, 0, S(540), S(548)};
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

    HWND hwnd = ::CreateWindowExW(
        ex_style,
        kSettingsWndClass,
        L"LivePin \u8BBE\u7F6E\u4E2D\u5FC3 (v1.0.0)",
        style,
        win_x, win_y, win_w, win_h,
        owner_hwnd,
        nullptr,
        hinstance_,
        this);
    if (hwnd == nullptr) {
        ui_font_.Reset();
        bold_font_.Reset();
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
    ui_font_.Reset();
    bold_font_.Reset();
}

void SettingsWindow::BuildControls() noexcept {
    auto add_group = [&](const wchar_t* title, int x, int y, int w, int h) {
        HWND g = CreateCtrl(0, L"BUTTON", title, BS_GROUPBOX, x, y, w, h, 0);
        if (g != nullptr && bold_font_.IsValid()) {
            ::SendMessageW(g, WM_SETFONT, reinterpret_cast<WPARAM>(bold_font_.Get()), FALSE);
        }
    };
    auto add_label = [&](const wchar_t* txt, int x, int y, int w) {
        CreateCtrl(0, L"STATIC", txt, SS_LEFT | SS_CENTERIMAGE, x, y, w, 22, 0);
    };

    // 1. Global Hotkeys (y = 12..106)
    add_group(L"\u5168\u5C40\u5FEB\u6377\u952E", 14, 12, 512, 92);
    add_label(L"\u667A\u80FD\u6846\u9009:", 28, 36, 78);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 108, 35, 140, 24, kEditHkSelect);
    add_label(L"\u6D3B\u8D34\u7EB8\u622A\u56FE:", 274, 36, 84);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 362, 35, 148, 24, kEditHkSticky);
    add_label(L"\u5C40\u90E8\u753B\u4E2D\u753B:", 28, 68, 78);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 108, 67, 140, 24, kEditHkPip);
    add_label(L"\u6781\u901F\u5F55 GIF:", 274, 68, 84);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 362, 67, 148, 24, kEditHkGif);

    // 2. Instant GIF (y = 114..184)
    add_group(L"\u6781\u901F\u5F55 GIF \u8BBE\u7F6E", 14, 114, 512, 68);
    add_label(L"\u5E27\u7387 (FPS):", 28, 142, 74);
    HWND cb_fps = CreateCtrl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 104, 140, 68, 140, kComboGifFps);
    for (const wchar_t* v : {L"10", L"12", L"15", L"20", L"24"}) {
        ::SendMessageW(cb_fps, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(v));
    }
    add_label(L"\u4F53\u79EF\u4E0A\u9650 (MB):", 184, 142, 92);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 278, 141, 46, 24, kEditGifMaxMb);
    CreateCtrl(0, L"BUTTON", L"\u5F55\u5236\u5149\u6807", WS_TABSTOP | BS_AUTOCHECKBOX, 340, 142, 82, 22, kChkGifCursor);
    CreateCtrl(0, L"BUTTON", L"\u70B9\u51FB\u6CE2\u7EB9", WS_TABSTOP | BS_AUTOCHECKBOX, 428, 142, 84, 22, kChkGifRipple);

    // 3. Live Sticky Translation (y = 192..392)
    add_group(L"\u6D3B\u8D34\u7EB8\u7FFB\u8BD1 API\uFF08OpenAI \u517C\u5BB9 / DeepSeek / \u672C\u5730 Ollama\uFF09", 14, 192, 512, 196);
    add_label(L"\u5FEB\u6377\u9884\u8BBE:", 28, 218, 74);
    CreateCtrl(0, L"BUTTON", L"OpenAI", WS_TABSTOP | BS_PUSHBUTTON, 108, 216, 82, 24, kBtnPresetOpenAi);
    CreateCtrl(0, L"BUTTON", L"DeepSeek", WS_TABSTOP | BS_PUSHBUTTON, 198, 216, 88, 24, kBtnPresetDeepSeek);
    CreateCtrl(0, L"BUTTON", L"\u672C\u5730 Ollama", WS_TABSTOP | BS_PUSHBUTTON, 294, 216, 104, 24, kBtnPresetOllama);

    add_label(L"API \u5730\u5740:", 28, 250, 74);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 108, 249, 402, 24, kEditTransUrl);
    add_label(L"\u6A21\u578B\u540D\u79F0:", 28, 282, 74);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 108, 281, 186, 24, kEditTransModel);
    add_label(L"\u76EE\u6807\u8BED\u8A00:", 308, 282, 68);
    HWND cb_lang = CreateCtrl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWN | WS_VSCROLL, 378, 280, 132, 140, kComboTransLang);
    for (const wchar_t* l : {L"zh-CN", L"en-US", L"ja-JP", L"ko-KR"}) {
        ::SendMessageW(cb_lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(l));
    }
    add_label(L"API Key:", 28, 314, 74);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, 108, 313, 336, 24, kEditTransKey);
    CreateCtrl(0, L"BUTTON", L"\u663E\u793A", WS_TABSTOP | BS_AUTOCHECKBOX, 452, 314, 58, 22, kChkShowKey);
    add_label(L"\u8BF7\u6C42\u8D85\u65F6 (ms):", 28, 346, 94);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 126, 345, 76, 24, kEditTransTimeout);
    add_label(L"\uFF08\u672C\u5730 Ollama \u53EF\u7559\u7A7A API Key\uFF09", 212, 346, 260);

    // 4. General & PiP (y = 398..486)
    add_group(L"\u901A\u7528\u4E0E\u753B\u4E2D\u753B", 14, 398, 512, 88);
    CreateCtrl(0, L"BUTTON", L"\u968F Windows \u5F00\u673A\u81EA\u52A8\u542F\u52A8", WS_TABSTOP | BS_AUTOCHECKBOX, 28, 422, 198, 22, kChkAutostart);
    add_label(L"\u65E5\u5FD7\u7EA7\u522B:", 274, 422, 68);
    HWND cb_log = CreateCtrl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 346, 420, 164, 140, kComboLogLevel);
    for (const wchar_t* lv : {L"debug", L"info", L"warn", L"error"}) {
        ::SendMessageW(cb_log, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lv));
    }
    add_label(L"\u753B\u4E2D\u753B\u9ED8\u8BA4\u900F\u660E\u5EA6 (%):", 28, 452, 152);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 184, 451, 56, 24, kEditPipOpacity);
    add_label(L"\u8FB9\u7F18\u5438\u9644\u9608\u503C (px):", 274, 452, 126);
    CreateCtrl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 404, 451, 56, 24, kEditPipSnap);

    // 5. Action Buttons (y = 502..536)
    CreateCtrl(0, L"BUTTON", L"\u6062\u590D\u9ED8\u8BA4", WS_TABSTOP | BS_PUSHBUTTON, 14, 502, 96, 30, kBtnResetDefaults);
    CreateCtrl(0, L"BUTTON", L"\u4FDD\u5B58\u5E76\u5E94\u7528", WS_TABSTOP | BS_DEFPUSHBUTTON, 322, 502, 104, 30, kBtnSaveApply);
    CreateCtrl(0, L"BUTTON", L"\u53D6\u6D88", WS_TABSTOP | BS_PUSHBUTTON, 434, 502, 92, 30, kBtnCancel);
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

    SetEditUtf8(d, kEditTransUrl, cfg.translation.endpoint_url);
    SetEditUtf8(d, kEditTransModel, cfg.translation.model_name);
    SetEditUtf8(d, kEditTransKey, cfg.translation.api_key);
    SelectComboText(d, kComboTransLang, Utf8ToWideLossy(cfg.translation.target_language).c_str());
    SetEditInt(d, kEditTransTimeout, cfg.translation.timeout_ms);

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
        !parse_hk(kEditHkSticky, L"\u6D3B\u8D34\u7EB8\u622A\u56FE", &cfg.hotkeys.live_sticky) ||
        !parse_hk(kEditHkPip, L"\u5C40\u90E8\u753B\u4E2D\u753B", &cfg.hotkeys.live_pip) ||
        !parse_hk(kEditHkGif, L"\u6781\u901F\u5F55 GIF", &cfg.hotkeys.instant_gif)) {
        return false;
    }

    const std::string fps_s = ReadComboUtf8(d, kComboGifFps);
    cfg.gif.target_fps = std::clamp<int32_t>(fps_s.empty() ? 15 : std::atoi(fps_s.c_str()), 5, 30);
    cfg.gif.max_file_size_mb = std::clamp<int32_t>(ReadEditInt(d, kEditGifMaxMb, 25), 5, 100);
    cfg.gif.draw_cursor = IsChecked(d, kChkGifCursor);
    cfg.gif.draw_click_ripple = IsChecked(d, kChkGifRipple);

    cfg.translation.endpoint_url = ReadEditUtf8(d, kEditTransUrl);
    cfg.translation.model_name = ReadEditUtf8(d, kEditTransModel);
    cfg.translation.api_key = ReadEditUtf8(d, kEditTransKey);
    cfg.translation.target_language = ReadComboUtf8(d, kComboTransLang);
    if (cfg.translation.target_language.empty()) cfg.translation.target_language = "zh-CN";
    cfg.translation.timeout_ms = std::clamp<int32_t>(ReadEditInt(d, kEditTransTimeout, 15000), 3000, 120000);

    cfg.start_with_windows = IsChecked(d, kChkAutostart);
    cfg.pip.default_opacity_percent = std::clamp<int32_t>(ReadEditInt(d, kEditPipOpacity, 100), 30, 100);
    cfg.pip.snap_threshold_px = std::clamp<int32_t>(ReadEditInt(d, kEditPipSnap, 12), 0, 64);
    cfg.log_level = ReadComboUtf8(d, kComboLogLevel);
    if (cfg.log_level.empty()) cfg.log_level = "info";

    *out_cfg = std::move(cfg);
    return true;
}

void SettingsWindow::ApplyTranslationPreset(int preset_id) noexcept {
    HWND d = hwnd_.Get();
    if (d == nullptr) return;
    if (preset_id == kBtnPresetOpenAi) {
        SetEditUtf8(d, kEditTransUrl, "https://api.openai.com/v1/chat/completions");
        SetEditUtf8(d, kEditTransModel, "gpt-4o-mini");
    } else if (preset_id == kBtnPresetDeepSeek) {
        SetEditUtf8(d, kEditTransUrl, "https://api.deepseek.com/v1/chat/completions");
        SetEditUtf8(d, kEditTransModel, "deepseek-chat");
    } else if (preset_id == kBtnPresetOllama) {
        SetEditUtf8(d, kEditTransUrl, "http://127.0.0.1:11434/api/chat");
        SetEditUtf8(d, kEditTransModel, "qwen2.5:7b");
    }
}

void SettingsWindow::ToggleKeyVisibility() noexcept {
    HWND key_edit = ::GetDlgItem(hwnd_.Get(), kEditTransKey);
    if (key_edit == nullptr) return;
    show_api_key_ = IsChecked(hwnd_.Get(), kChkShowKey);
    ::SendMessageW(key_edit, EM_SETPASSWORDCHAR, show_api_key_ ? 0 : L'*', 0);
    ::InvalidateRect(key_edit, nullptr, TRUE);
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
        case WM_COMMAND: {
            const int id = LOWORD(wparam);
            switch (id) {
                case kBtnPresetOpenAi:
                case kBtnPresetDeepSeek:
                case kBtnPresetOllama:
                    ApplyTranslationPreset(id);
                    return 0;
                case kChkShowKey:
                    ToggleKeyVisibility();
                    return 0;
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
            ui_font_.Reset();
            bold_font_.Reset();
            break;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace livepin
