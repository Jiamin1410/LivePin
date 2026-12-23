#include "livepin/app/tray_controller.h"

#include <shellapi.h>

#include <algorithm>
#include <cstring>
#include <cwchar>

#include "resource.h"
#include "livepin/core/i18n.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"

namespace livepin {
namespace {

constexpr UINT kTrayIconId = 1;

void CopyWideTruncated(wchar_t* dst, size_t dst_count, std::wstring_view src) noexcept {
    if (dst == nullptr || dst_count == 0) {
        return;
    }
    const size_t n = std::min(dst_count - 1, src.size());
    if (n > 0) {
        std::wmemcpy(dst, src.data(), n);
    }
    dst[n] = L'\0';
}

std::wstring BuildMenuLabel(
    std::wstring_view base_title,
    HotkeyAction action,
    const std::vector<HotkeyRegistrationEntry>& entries) {
    std::wstring label(base_title);
    for (const auto& e : entries) {
        if (e.action == action && e.binding.IsValid()) {
            const std::wstring chord = Utf8ToWideLossy(FormatHotkeyChord(e.binding));
            label += L"\t";
            label += chord;
            if (!e.registered) {
                label += L" (!)";
            }
            break;
        }
    }
    return label;
}

}  // namespace

TrayController::~TrayController() noexcept {
    Shutdown();
}

UniqueIcon TrayController::CreateFallbackVectorTrayIcon(int size_px) noexcept {
    if (size_px <= 0) {
        size_px = 16;
    }
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = size_px;
    bi.bV5Height = -size_px;  // top-down 32-bit ARGB DIB
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    ScopedWindowDc screen_dc(nullptr);
    if (!screen_dc.IsValid()) {
        return UniqueIcon{};
    }
    UniqueBitmap color_bmp(::CreateDIBSection(
        screen_dc.Get(),
        reinterpret_cast<const BITMAPINFO*>(&bi),
        DIB_RGB_COLORS,
        &bits,
        nullptr,
        0));
    if (!color_bmp.IsValid() || bits == nullptr) {
        return UniqueIcon{};
    }

    auto* pixels = static_cast<uint32_t*>(bits);
    const int margin = std::max(1, size_px / 10);
    const int center = size_px / 2;
    const int dot_r2 = std::max(2, (size_px / 5) * (size_px / 5));

    for (int y = 0; y < size_px; ++y) {
        for (int x = 0; x < size_px; ++x) {
            if (x < margin || x >= size_px - margin || y < margin || y >= size_px - margin) {
                pixels[y * size_px + x] = 0x00000000u;
                continue;
            }
            const int dx = x - center;
            const int dy = y - center;
            const bool is_dot = (dx * dx + dy * dy) <= dot_r2;
            const bool is_border = (x == margin || x == size_px - margin - 1 ||
                                    y == margin || y == size_px - margin - 1);
            if (is_dot || is_border) {
                pixels[y * size_px + x] = 0xFFF8FFFCu;
            } else {
                pixels[y * size_px + x] = 0xFF2563EBu;
            }
        }
    }

    UniqueBitmap mask_bmp(::CreateBitmap(size_px, size_px, 1, 1, nullptr));
    if (!mask_bmp.IsValid()) {
        return UniqueIcon{};
    }

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = mask_bmp.Get();
    ii.hbmColor = color_bmp.Get();
    return UniqueIcon(::CreateIconIndirect(&ii));
}

Status TrayController::Initialize(HWND owner_hwnd, HINSTANCE hinstance, std::wstring_view tooltip) {
    if (owner_hwnd == nullptr || !::IsWindow(owner_hwnd)) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid owner HWND for TrayController");
    }

    Shutdown();
    owner_hwnd_ = owner_hwnd;
    hinstance_ = hinstance;
    tooltip_ = std::wstring(tooltip);
    taskbar_created_msg_ = ::RegisterWindowMessageW(L"TaskbarCreated");

    const int icon_w = ::GetSystemMetrics(SM_CXSMICON);
    const int icon_h = ::GetSystemMetrics(SM_CYSMICON);
    if (hinstance_ != nullptr) {
        HICON loaded = static_cast<HICON>(::LoadImageW(
            hinstance_,
            MAKEINTRESOURCEW(IDI_APP_ICON),
            IMAGE_ICON,
            icon_w,
            icon_h,
            LR_DEFAULTCOLOR));
        owned_icon_.Reset(loaded);
    }
    if (!owned_icon_.IsValid()) {
        owned_icon_ = CreateFallbackVectorTrayIcon(icon_w);
    }
    active_icon_ = owned_icon_.IsValid() ? owned_icon_.Get() : ::LoadIconW(nullptr, IDI_APPLICATION);

    if (!AddOrRestoreTrayIcon()) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("Tray", "Shell_NotifyIconW(NIM_ADD)", err);
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to register system tray icon", err);
    }

    LIVEPIN_LOG_INFO("Tray", "System tray icon initialized");
    return Status::Ok();
}

bool TrayController::AddOrRestoreTrayIcon() noexcept {
    if (owner_hwnd_ == nullptr) {
        return false;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = owner_hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayCallbackMessage;
    nid.hIcon = active_icon_;
    CopyWideTruncated(nid.szTip, sizeof(nid.szTip) / sizeof(nid.szTip[0]), tooltip_);

    if (!::Shell_NotifyIconW(NIM_ADD, &nid)) {
        // Might already exist on shell refresh; attempt NIM_MODIFY fallback.
        if (!::Shell_NotifyIconW(NIM_MODIFY, &nid)) {
            icon_added_ = false;
            return false;
        }
    }
    icon_added_ = true;
    return true;
}

void TrayController::Shutdown() noexcept {
    if (icon_added_ && owner_hwnd_ != nullptr) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = owner_hwnd_;
        nid.uID = kTrayIconId;
        ::Shell_NotifyIconW(NIM_DELETE, &nid);
    }
    icon_added_ = false;
    active_icon_ = nullptr;
    owned_icon_.Reset();
    owner_hwnd_ = nullptr;
}

void TrayController::SetCommandCallback(CommandCallback callback) {
    callback_ = std::move(callback);
}

void TrayController::UpdateHotkeyStatus(const std::vector<HotkeyRegistrationEntry>& entries) noexcept {
    hotkey_entries_ = entries;
}

void TrayController::UpdatePipSessionCount(size_t active_pips) noexcept {
    active_pip_count_ = active_pips;
}

void TrayController::UpdateGifRecordingState(bool recording) noexcept {
    gif_recording_ = recording;
}

void TrayController::UpdateStickySessionCount(size_t active_stickies) noexcept {
    active_sticky_count_ = active_stickies;
}

void TrayController::UpdatePinnedHiddenState(bool hidden) noexcept {
    pinned_hidden_ = hidden;
}

void TrayController::UpdateRecentCaptureCount(size_t recent_count) noexcept {
    recent_capture_count_ = recent_count;
}

void TrayController::UpdateTooltip(std::wstring_view tooltip) noexcept {
    tooltip_.assign(tooltip);
    if (!icon_added_ || owner_hwnd_ == nullptr) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = owner_hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_TIP;
    CopyWideTruncated(nid.szTip, sizeof(nid.szTip) / sizeof(nid.szTip[0]), tooltip_);
    (void)::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

Status TrayController::ShowBalloonNotification(std::wstring_view title, std::wstring_view info) noexcept {
    if (!icon_added_ || owner_hwnd_ == nullptr) {
        return Status::Error(ErrorCode::kInvalidArgument, "Tray icon not initialized");
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = owner_hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    CopyWideTruncated(nid.szInfoTitle, sizeof(nid.szInfoTitle) / sizeof(nid.szInfoTitle[0]), title);
    CopyWideTruncated(nid.szInfo, sizeof(nid.szInfo) / sizeof(nid.szInfo[0]), info);

    if (!::Shell_NotifyIconW(NIM_MODIFY, &nid)) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("Tray", "Shell_NotifyIconW(NIF_INFO)", err);
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to display tray notification", err);
    }
    return Status::Ok();
}

void TrayController::ShowContextMenu() noexcept {
    if (owner_hwnd_ == nullptr) {
        return;
    }

    UniqueMenu menu(::CreatePopupMenu());
    if (!menu.IsValid()) {
        LIVEPIN_LOG_WIN32("Tray", "CreatePopupMenu", ::GetLastError());
        return;
    }

    const std::wstring lbl_select = BuildMenuLabel(Tr(L"智能框选", L"Region Selector"), HotkeyAction::kRegionSelect, hotkey_entries_);
    const std::wstring lbl_sticky = BuildMenuLabel(Tr(L"截图 (标注/识字)", L"Screenshot (Annotate/OCR)"), HotkeyAction::kLiveSticky, hotkey_entries_);
    const std::wstring lbl_pip = BuildMenuLabel(Tr(L"局部画中画置顶 (Live PiP)", L"Live Region PiP"), HotkeyAction::kLivePip, hotkey_entries_);
    const std::wstring lbl_gif = BuildMenuLabel(Tr(L"极速框选录 GIF", L"Instant Region GIF"), HotkeyAction::kInstantGif, hotkey_entries_);

    if (gif_recording_) {
        ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kStopGifRecording),
                      Tr(L"\u25A0 \u505C\u6B62 GIF \u5F55\u5236\u5E76\u5B58\u5165\u526A\u8D34\u677F", L"\u25A0 Stop GIF & Copy to Clipboard"));
        ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    }
    ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kRegionSelect), lbl_select.c_str());
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kLiveSticky), lbl_sticky.c_str());
    ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kLivePip), lbl_pip.c_str());
    ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kInstantGif), lbl_gif.c_str());

    if (recent_capture_count_ > 0) {
        ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
        ::AppendMenuW(
            menu.Get(),
            MF_STRING,
            static_cast<UINT_PTR>(TrayCommand::kRestoreLatestCapture),
            Tr(L"\u6062\u590D\u6700\u8FD1\u4E00\u6B21\u622A\u56FE\u4E3A\u8D34\u7EB8", L"Restore Latest Capture as Sticky"));
        wchar_t rec_lbl[64]{};
        std::swprintf(rec_lbl, 64, Tr(L"\u6700\u8FD1\u622A\u56FE\u5386\u53F2 (%u)...", L"Recent Captures (%u)..."), static_cast<unsigned>(recent_capture_count_));
        ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kOpenRecentCaptures), rec_lbl);
    }

    if (active_pip_count_ > 0 || active_sticky_count_ > 0) {
        ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
        const std::wstring lbl_hide = BuildMenuLabel(
            pinned_hidden_
                ? Tr(L"\u6062\u590D\u663E\u793A\u5168\u90E8\u7F6E\u9876\u7A97", L"Restore All Pinned Windows")
                : Tr(L"\u4E34\u65F6\u9690\u85CF\u5168\u90E8\u7F6E\u9876\u7A97", L"Hide All Pinned Windows"),
            HotkeyAction::kToggleHideAll,
            hotkey_entries_);
        ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kToggleHideAllPinned), lbl_hide.c_str());
    }
    if (active_pip_count_ > 0) {
        wchar_t close_all_lbl[64]{};
        std::swprintf(close_all_lbl, 64, Tr(L"关闭所有画中画置顶 (%u)", L"Close All Live PiPs (%u)"), static_cast<unsigned>(active_pip_count_));
        ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kCloseAllPips), close_all_lbl);
    }
    if (active_sticky_count_ > 0) {
        wchar_t close_st_lbl[64]{};
        std::swprintf(close_st_lbl, 64, Tr(L"\u5173\u95ED\u6240\u6709\u6D3B\u8D34\u7EB8 (%u)", L"Close All Stickies (%u)"), static_cast<unsigned>(active_sticky_count_));
        ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kCloseAllStickies), close_st_lbl);
    }

    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kOpenSettings), Tr(L"\u8BBE\u7F6E\u4E2D\u5FC3...", L"Settings..."));
    ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kToggleLanguage), Tr(L"\u8BED\u8A00 / Language: English", L"Language / \u8BED\u8A00: \u7B80\u4F53\u4E2D\u6587"));
    ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kReloadConfig), Tr(L"重新加载配置文件", L"Reload Config"));
    ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kOpenConfigFolder), Tr(L"打开配置与日志目录", L"Open Config & Logs Folder"));
    ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kExportDiagnosticReport), Tr(L"\u5BFC\u51FA\u9519\u8BEF\u62A5\u544A...", L"Export Diagnostic Report..."));
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING, static_cast<UINT_PTR>(TrayCommand::kExitApp), Tr(L"退出 LivePin", L"Exit LivePin"));

    ::SetMenuDefaultItem(menu.Get(), static_cast<UINT>(TrayCommand::kRegionSelect), FALSE);

    POINT pt{};
    ::GetCursorPos(&pt);

    // Microsoft KB135788 requirement: set owner foreground before TrackPopupMenuEx
    // and post WM_NULL afterward so clicking outside cleanly dismisses the menu.
    ::SetForegroundWindow(owner_hwnd_);
    const BOOL selected = ::TrackPopupMenuEx(
        menu.Get(),
        TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        pt.x,
        pt.y,
        owner_hwnd_,
        nullptr);
    ::PostMessageW(owner_hwnd_, WM_NULL, 0, 0);

    if (selected != 0 && callback_) {
        callback_(static_cast<TrayCommand>(selected));
    }
}

bool TrayController::HandleWindowMessage(UINT msg, WPARAM /*wparam*/, LPARAM lparam) {
    if (taskbar_created_msg_ != 0 && msg == taskbar_created_msg_) {
        LIVEPIN_LOG_INFO("Tray", "Explorer TaskbarCreated broadcast detected; restoring tray icon");
        AddOrRestoreTrayIcon();
        return true;
    }

    if (msg != kTrayCallbackMessage) {
        return false;
    }

    const UINT mouse_event = static_cast<UINT>(LOWORD(lparam));
    switch (mouse_event) {
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            ShowContextMenu();
            return true;
        case WM_LBUTTONDBLCLK:
            if (callback_) {
                callback_(TrayCommand::kRegionSelect);
            }
            return true;
        default:
            break;
    }
    return false;
}

}  // namespace livepin
