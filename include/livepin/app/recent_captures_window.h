#ifndef LIVEPIN_APP_RECENT_CAPTURES_WINDOW_H_
#define LIVEPIN_APP_RECENT_CAPTURES_WINDOW_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <functional>
#include <vector>

#include "livepin/core/recent_captures.h"
#include "livepin/core/status.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {

enum class RecentCaptureAction : uint8_t {
    kCopy = 1,
    kPinSticky = 2,
    kSavePng = 3,
    kClearAll = 4,
    kClosePreview = 5
};

// Lightweight on-demand Win32 PerMonitorV2 thumbnail history window.
// Created strictly on demand and completely destroyed on close (0 KB idle memory).
class RecentCapturesWindow {
public:
    using ActionCallback = std::function<void(uint32_t capture_id, RecentCaptureAction action)>;

    RecentCapturesWindow() = default;
    ~RecentCapturesWindow() noexcept;

    RecentCapturesWindow(const RecentCapturesWindow&) = delete;
    RecentCapturesWindow& operator=(const RecentCapturesWindow&) = delete;

    Status Show(
        HINSTANCE hinstance,
        HWND owner_hwnd,
        const RecentCaptureStore* store,
        ActionCallback on_action);

    void Refresh() noexcept;
    void Close() noexcept;
    bool IsOpen() const noexcept { return hwnd_.IsValid() && ::IsWindow(hwnd_.Get()) != FALSE; }
    HWND Hwnd() const noexcept { return hwnd_.Get(); }

private:
    struct HitButton {
        uint32_t capture_id = 0;
        RecentCaptureAction action = RecentCaptureAction::kCopy;
        RECT rect{};
        bool primary = false;
        const wchar_t* label = L"";
    };

    struct ThumbHit {
        uint32_t capture_id = 0;
        RECT rect{};
    };

    static Status EnsureWindowClassRegistered(HINSTANCE hinstance) noexcept;
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;

    int S(int dip) const noexcept;
    int MaxScrollPx() const noexcept;
    void ClampScroll() noexcept;
    void RebuildHitButtons() noexcept;
    int HitTestButton(POINT pt) const noexcept;
    uint32_t HitTestThumb(POINT pt) const noexcept;
    void StepPreviewItem(int delta) noexcept;
    void Paint(HDC hdc) noexcept;
    void PaintPreviewOverlay(HDC g, int cw, int ch) noexcept;
    void ReleaseThemeResources() noexcept;

    HINSTANCE hinstance_ = nullptr;
    const RecentCaptureStore* store_ = nullptr;
    ActionCallback on_action_;

    UniqueHwnd hwnd_;
    UniqueFont ui_font_;
    UniqueFont bold_font_;
    UniqueFont title_font_;
    UniqueFont small_font_;
    uint32_t dpi_ = 96;
    int scroll_y_ = 0;
    int hover_btn_idx_ = -1;
    uint32_t hover_thumb_id_ = 0;
    uint32_t preview_capture_id_ = 0;
    std::vector<HitButton> buttons_;
    std::vector<ThumbHit> thumbs_;
};

}  // namespace livepin

#endif  // LIVEPIN_APP_RECENT_CAPTURES_WINDOW_H_
