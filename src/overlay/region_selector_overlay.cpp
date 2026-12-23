#include "livepin/overlay/region_selector_overlay.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/platform/window_enumerator.h"

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace livepin {
namespace {

constexpr wchar_t kOverlayWindowClass[] = L"LivePin.RegionSelectorOverlay.v1";
constexpr UINT_PTR kIdleTrimTimerId = 0x5102;
constexpr UINT kIdleTrimTimeoutMs = 30000;

int32_t SignedLowWord(LPARAM lp) noexcept {
    return static_cast<int32_t>(static_cast<int16_t>(LOWORD(lp)));
}

int32_t SignedHighWord(LPARAM lp) noexcept {
    return static_cast<int32_t>(static_cast<int16_t>(HIWORD(lp)));
}

double QueryElapsedMilliseconds(LARGE_INTEGER start, LARGE_INTEGER end, LARGE_INTEGER freq) noexcept {
    if (freq.QuadPart <= 0) {
        return 0.0;
    }
    return static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0 /
           static_cast<double>(freq.QuadPart);
}

}  // namespace

RegionSelectorOverlay::~RegionSelectorOverlay() noexcept {
    Shutdown();
}

Status RegionSelectorOverlay::Initialize(HINSTANCE hinstance) {
    if (initialized_) {
        return Status::Ok();
    }
    hinstance_ = hinstance;

    // Note: Direct2D/DirectWrite/DXGI resources are initialized lazily on first Activate()
    // so cold tray residency maintains < 10 MB Working Set before first use.

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = &RegionSelectorOverlay::OverlayWndProc;
    wc.hInstance = hinstance_;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_CROSS);
    wc.hbrBackground = nullptr;  // Prevent GDI background erase flicker
    wc.lpszClassName = kOverlayWindowClass;

    class_atom_ = ::RegisterClassExW(&wc);
    if (class_atom_ == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("Overlay", "RegisterClassExW", err);
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to register overlay window class", err);
    }

    fallback_monitor_.bounds = PhysicalRect{0, 0, 1920, 1080};
    fallback_monitor_.work_area = fallback_monitor_.bounds;
    fallback_monitor_.dpi_x = kStandardDpi;
    fallback_monitor_.dpi_y = kStandardDpi;
    fallback_monitor_.is_primary = true;

    initialized_ = true;
    return Status::Ok();
}

void RegionSelectorOverlay::Shutdown() noexcept {
    DismissSession(false);

    // Release Direct2D swapchain/render-target BEFORE destroying HWND to avoid DXGI USER handle leaks
    desktop_bitmap_.Reset();
    brush_.Reset();
    render_target_.Reset();
    rt_width_px_ = 0;
    rt_height_px_ = 0;
    bmp_width_px_ = 0;
    bmp_height_px_ = 0;
    snapshot_.Shutdown();
    d2d_shared_.Shutdown();

    overlay_hwnd_.Reset();

    if (class_atom_ != 0 && hinstance_ != nullptr) {
        ::UnregisterClassW(kOverlayWindowClass, hinstance_);
        class_atom_ = 0;
    }

    initialized_ = false;
}

void RegionSelectorOverlay::SetCompletionCallback(CompletionCallback callback) {
    completion_callback_ = std::move(callback);
}

Status RegionSelectorOverlay::Activate(SelectorEntryIntent intent, double* out_first_frame_ms) {
    if (!initialized_) {
        return Status::Error(ErrorCode::kInvalidArgument, "RegionSelectorOverlay not initialized");
    }

    if (session_active_ && overlay_hwnd_.IsValid()) {
        ::SetForegroundWindow(overlay_hwnd_.Get());
        RenderFrame();
        return Status::Ok();
    }

    if (overlay_hwnd_.IsValid()) {
        ::KillTimer(overlay_hwnd_.Get(), kIdleTrimTimerId);
    }

    LARGE_INTEGER qpc_freq{};
    LARGE_INTEGER qpc_start{};
    ::QueryPerformanceFrequency(&qpc_freq);
    ::QueryPerformanceCounter(&qpc_start);

    if (Status d2d_st = d2d_shared_.EnsureInitialized(); !d2d_st.ok()) {
        return d2d_st;
    }

    // 1. Discover current multi-monitor physical geometry
    monitors_ = EnumerateDisplayMonitors();
    virtual_bounds_ = ComputeVirtualDesktopBounds(monitors_.data(), monitors_.size());
    if (virtual_bounds_.IsEmpty()) {
        virtual_bounds_ = PhysicalRect{
            ::GetSystemMetrics(SM_XVIRTUALSCREEN),
            ::GetSystemMetrics(SM_YVIRTUALSCREEN),
            ::GetSystemMetrics(SM_CXVIRTUALSCREEN),
            ::GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    }
    if (virtual_bounds_.IsEmpty()) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Unable to query virtual desktop bounds");
    }

    // 2. Pre-scan Z-Order visible windows BEFORE showing our fullscreen overlay
    auto candidates = EnumerateSnapWindowCandidates(overlay_hwnd_.Get(), virtual_bounds_);

    // 3. Capture frozen virtual desktop via DXGI Desktop Duplication (or GDI SRCCOPY fallback)
    if (Status snap_st = snapshot_.CaptureVirtualDesktop(virtual_bounds_, monitors_.size()); !snap_st.ok()) {
        return snap_st;
    }

    // 4. Create (once) or reposition reusable borderless popup with DWM animations disabled
    if (!overlay_hwnd_.IsValid()) {
        HWND hwnd = ::CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            kOverlayWindowClass,
            L"LivePinSelector",
            WS_POPUP,
            virtual_bounds_.x,
            virtual_bounds_.y,
            virtual_bounds_.width,
            virtual_bounds_.height,
            nullptr,
            nullptr,
            hinstance_,
            this);
        if (hwnd == nullptr) {
            const DWORD err = ::GetLastError();
            LIVEPIN_LOG_WIN32("Overlay", "CreateWindowExW", err);
            snapshot_.EndSession();
            return Status::Error(ErrorCode::kSystemApiFailure, "Failed to create selector overlay HWND", err);
        }
        const BOOL disable_transitions = TRUE;
        ::DwmSetWindowAttribute(
            hwnd,
            DWMWA_TRANSITIONS_FORCEDISABLED,
            &disable_transitions,
            sizeof(disable_transitions));
        ::SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
        overlay_hwnd_.Reset(hwnd);
    }

    // 5. Initialize state machine at current physical cursor position
    POINT pt{};
    ::GetCursorPos(&pt);
    state_.BeginSession(
        intent,
        virtual_bounds_,
        std::move(candidates),
        PhysicalPoint{pt.x, pt.y});
    current_toolbar_ = FloatingToolbarLayout{};

    // 6. Bind Direct2D render target and upload desktop snapshot texture to GPU
    if (Status rt_st = EnsureRenderTarget(virtual_bounds_.width, virtual_bounds_.height); !rt_st.ok()) {
        snapshot_.EndSession();
        return rt_st;
    }

    // 7. Make topmost window visible BEFORE Direct2D EndDraw so DWM never drops an occluded swapchain present
    session_active_ = true;
    ::SetWindowPos(
        overlay_hwnd_.Get(),
        HWND_TOPMOST,
        virtual_bounds_.x,
        virtual_bounds_.y,
        virtual_bounds_.width,
        virtual_bounds_.height,
        SWP_SHOWWINDOW | SWP_NOACTIVATE);
    RenderFrame();
    ::ValidateRect(overlay_hwnd_.Get(), nullptr);

    LARGE_INTEGER qpc_end{};
    ::QueryPerformanceCounter(&qpc_end);
    const double wakeup_ms = QueryElapsedMilliseconds(qpc_start, qpc_end, qpc_freq);
    if (out_first_frame_ms != nullptr) {
        *out_first_frame_ms = wakeup_ms;
    }

    ::SetForegroundWindow(overlay_hwnd_.Get());
    ::SetFocus(overlay_hwnd_.Get());
    UpdateCursorShape();
    LIVEPIN_LOG_DEBUG("Overlay", "Selector overlay first frame presented in %.2f ms", wakeup_ms);
    return Status::Ok();
}

void RegionSelectorOverlay::ReleaseSessionGpuAndCpuSurfaces() noexcept {
    // Unmap CPU read staging surface while keeping GPU texture & RenderTarget hot for < 15 ms wakeup.
    snapshot_.EndSession();
}

void RegionSelectorOverlay::DismissSession(bool notify_cancel) {
    const bool was_active = session_active_;
    session_active_ = false;

    if (overlay_hwnd_.IsValid()) {
        if (::GetCapture() == overlay_hwnd_.Get()) {
            ::ReleaseCapture();
        }
        ::SetWindowPos(
            overlay_hwnd_.Get(),
            nullptr,
            0,
            0,
            0,
            0,
            SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        // Arm one-shot 30s idle reclamation timer so long-term tray residency frees 4K GPU buffers
        ::SetTimer(overlay_hwnd_.Get(), kIdleTrimTimerId, kIdleTrimTimeoutMs, nullptr);
    }

    ReleaseSessionGpuAndCpuSurfaces();
    ::GdiFlush();

    if (was_active && notify_cancel && completion_callback_) {
        SelectionOutcome cancelled{};
        cancelled.action = SelectorAction::kCancel;
        completion_callback_(std::move(cancelled));
    }
}

void RegionSelectorOverlay::DispatchCompletedSelection() {
    SelectionOutcome result = state_.Outcome();
    const bool needs_frozen_image =
        result.action == SelectorAction::kConfirmLiveSticky ||
        result.action == SelectorAction::kConfirmCopyImage ||
        result.action == SelectorAction::kConfirmSaveImage;
    if (needs_frozen_image && !result.selection_rect.IsEmpty() && snapshot_.IsValid()) {
        if (snapshot_.CropBgra(result.selection_rect, &result.captured_bgra)) {
            result.captured_width = result.selection_rect.width;
            result.captured_height = result.selection_rect.height;
        }
    }
    DismissSession(false);
    if (completion_callback_) {
        completion_callback_(std::move(result));
    }
}

const MonitorDescriptor& RegionSelectorOverlay::ActiveCursorMonitor() const noexcept {
    if (monitors_.empty()) {
        return fallback_monitor_;
    }
    const int idx = FindMonitorIndexForPoint(state_.Cursor(), monitors_.data(), monitors_.size());
    if (idx >= 0 && static_cast<size_t>(idx) < monitors_.size()) {
        return monitors_[static_cast<size_t>(idx)];
    }
    return monitors_[0];
}

float RegionSelectorOverlay::ActiveCursorDpiScale() const noexcept {
    return DpiScaleFactor(ActiveCursorMonitor().dpi_x);
}

PhysicalPoint RegionSelectorOverlay::ClientToScreenPhysical(int32_t client_x, int32_t client_y) const noexcept {
    return PhysicalPoint{virtual_bounds_.x + client_x, virtual_bounds_.y + client_y};
}

D2D1_RECT_F RegionSelectorOverlay::ScreenToClientD2dRect(const PhysicalRect& screen_rect) const noexcept {
    const float left = static_cast<float>(screen_rect.Left() - virtual_bounds_.x);
    const float top = static_cast<float>(screen_rect.Top() - virtual_bounds_.y);
    return D2D1_RECT_F{
        left,
        top,
        left + static_cast<float>(screen_rect.width),
        top + static_cast<float>(screen_rect.height)};
}

void RegionSelectorOverlay::UpdateCursorShape() noexcept {
    LPCWSTR cursor_id = IDC_CROSS;
    if (state_.ShouldShowToolbar() &&
        state_.HoveredToolbarAction(current_toolbar_) != SelectorAction::kNone) {
        cursor_id = IDC_HAND;
    } else {
        const float scale = ActiveCursorDpiScale();
        const int32_t half_px = std::max(4, static_cast<int32_t>(4.0f * scale));
        switch (state_.ActiveHoverHandle(half_px, half_px)) {
            case ResizeHandle::kTopLeft:
            case ResizeHandle::kBottomRight:
                cursor_id = IDC_SIZENWSE;
                break;
            case ResizeHandle::kTopRight:
            case ResizeHandle::kBottomLeft:
                cursor_id = IDC_SIZENESW;
                break;
            case ResizeHandle::kTop:
            case ResizeHandle::kBottom:
                cursor_id = IDC_SIZENS;
                break;
            case ResizeHandle::kLeft:
            case ResizeHandle::kRight:
                cursor_id = IDC_SIZEWE;
                break;
            case ResizeHandle::kMoveInterior:
                cursor_id = IDC_SIZEALL;
                break;
            default:
                cursor_id = IDC_CROSS;
                break;
        }
    }
    ::SetCursor(::LoadCursorW(nullptr, cursor_id));
}

void RegionSelectorOverlay::CopyHoveredHexColorToClipboard() const noexcept {
    if (!snapshot_.IsValid() || !overlay_hwnd_.IsValid()) {
        return;
    }
    const std::string hex = FormatColorHex(snapshot_.SamplePixel(state_.Cursor()));
    const std::wstring wide_hex = Utf8ToWideLossy(hex);
    if (!::OpenClipboard(overlay_hwnd_.Get())) {
        return;
    }
    ::EmptyClipboard();
    const size_t bytes = (wide_hex.size() + 1) * sizeof(wchar_t);
    HGLOBAL hmem = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hmem != nullptr) {
        void* dst = ::GlobalLock(hmem);
        if (dst != nullptr) {
            std::memcpy(dst, wide_hex.c_str(), bytes);
            ::GlobalUnlock(hmem);
            if (::SetClipboardData(CF_UNICODETEXT, hmem) == nullptr) {
                ::GlobalFree(hmem);
            }
        } else {
            ::GlobalFree(hmem);
        }
    }
    ::CloseClipboard();
}

LRESULT CALLBACK RegionSelectorOverlay::OverlayWndProc(
    HWND hwnd,
    UINT msg,
    WPARAM wparam,
    LPARAM lparam) noexcept {
    RegionSelectorOverlay* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<RegionSelectorOverlay*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<RegionSelectorOverlay*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self != nullptr) {
        return self->HandleMessage(hwnd, msg, wparam, lparam);
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT RegionSelectorOverlay::HandleMessage(
    HWND hwnd,
    UINT msg,
    WPARAM wparam,
    LPARAM lparam) noexcept {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            ::BeginPaint(hwnd, &ps);
            if (session_active_) {
                RenderFrame();
            }
            ::EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lparam) == HTCLIENT && session_active_) {
                UpdateCursorShape();
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE: {
            if (!session_active_) return 0;
            const PhysicalPoint pt = ClientToScreenPhysical(SignedLowWord(lparam), SignedHighWord(lparam));
            state_.OnMouseMove(pt);
            UpdateCursorShape();
            RenderFrame();
            return 0;
        }

        case WM_LBUTTONDOWN: {
            if (!session_active_) return 0;
            ::SetCapture(hwnd);
            const PhysicalPoint pt = ClientToScreenPhysical(SignedLowWord(lparam), SignedHighWord(lparam));
            state_.OnLeftButtonDown(pt, ActiveCursorDpiScale());
            UpdateCursorShape();
            RenderFrame();
            return 0;
        }

        case WM_LBUTTONUP: {
            if (!session_active_) return 0;
            if (::GetCapture() == hwnd) {
                ::ReleaseCapture();
            }
            const PhysicalPoint pt = ClientToScreenPhysical(SignedLowWord(lparam), SignedHighWord(lparam));
            const bool shift_held = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
            state_.OnLeftButtonUp(pt, shift_held);

            if (state_.Phase() == SelectorPhase::kCompleted) {
                DispatchCompletedSelection();
                return 0;
            }
            if (state_.Phase() == SelectorPhase::kCancelled) {
                DismissSession(true);
                return 0;
            }
            UpdateCursorShape();
            RenderFrame();
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            if (!session_active_) return 0;
            if (state_.Phase() == SelectorPhase::kAdjusting &&
                state_.ActiveRect().Contains(ClientToScreenPhysical(SignedLowWord(lparam), SignedHighWord(lparam)))) {
                state_.ConfirmWithAction(SelectorAction::kConfirmLiveSticky);
                if (state_.Phase() == SelectorPhase::kCompleted) {
                    DispatchCompletedSelection();
                }
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            if (!session_active_) return 0;
            state_.OnRightButtonUp();
            if (state_.Phase() == SelectorPhase::kCancelled) {
                DismissSession(true);
            } else {
                UpdateCursorShape();
                RenderFrame();
            }
            return 0;
        }

        case WM_KEYDOWN: {
            if (!session_active_) return 0;
            const bool ctrl_held = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift_held = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
            switch (wparam) {
                case VK_ESCAPE:
                    DismissSession(true);
                    return 0;
                case '1':
                    state_.ConfirmWithAction(SelectorAction::kConfirmLivePip);
                    break;
                case '2':
                    state_.ConfirmWithAction(SelectorAction::kConfirmInstantGif);
                    break;
                case '3':
                case VK_RETURN:
                case VK_SPACE:
                    state_.ConfirmWithAction(SelectorAction::kConfirmLiveSticky);
                    break;
                case 'C':
                    if (ctrl_held) {
                        state_.ConfirmWithAction(SelectorAction::kConfirmCopyImage);
                        break;
                    }
                    CopyHoveredHexColorToClipboard();
                    return 0;
                case 'S':
                    if (ctrl_held) {
                        state_.ConfirmWithAction(SelectorAction::kConfirmSaveImage);
                        break;
                    }
                    return 0;
                case VK_LEFT:
                    state_.NudgeSelection(-1, 0, shift_held);
                    RenderFrame();
                    return 0;
                case VK_RIGHT:
                    state_.NudgeSelection(1, 0, shift_held);
                    RenderFrame();
                    return 0;
                case VK_UP:
                    state_.NudgeSelection(0, -1, shift_held);
                    RenderFrame();
                    return 0;
                case VK_DOWN:
                    state_.NudgeSelection(0, 1, shift_held);
                    RenderFrame();
                    return 0;
                default:
                    return 0;
            }
            if (state_.Phase() == SelectorPhase::kCompleted) {
                DispatchCompletedSelection();
            }
            return 0;
        }

        case WM_TIMER:
            if (wparam == kIdleTrimTimerId) {
                ::KillTimer(hwnd, kIdleTrimTimerId);
                if (!session_active_) {
                    desktop_bitmap_.Reset();
                    brush_.Reset();
                    render_target_.Reset();
                    rt_width_px_ = 0;
                    rt_height_px_ = 0;
                    bmp_width_px_ = 0;
                    bmp_height_px_ = 0;
                    snapshot_.Shutdown();
                    ::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
                }
                return 0;
            }
            break;

        case WM_DESTROY:
            if (overlay_hwnd_.Get() == hwnd) {
                (void)overlay_hwnd_.Release();
            }
            return 0;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace livepin
