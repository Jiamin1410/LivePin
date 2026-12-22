#ifndef LIVEPIN_GIF_GIF_RECORDER_HUD_H_
#define LIVEPIN_GIF_GIF_RECORDER_HUD_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <functional>
#include <string>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/status.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {

// Non-intrusive recording HUD, fully excluded from capture (WDA_EXCLUDEFROMCAPTURE):
//  - Breathing dashed frame drawn just outside the region (per-pixel alpha layered window whose
//    interior is alpha 0, so mouse input passes straight through to the recorded app).
//  - Mini capsule with REC dot, elapsed time, [Stop] and [Cancel]; never steals focus.
//  - After stopping, the capsule morphs into a short-lived completion toast.
class GifRecorderHud {
public:
    using ElapsedProvider = std::function<double()>;
    using ActionCallback = std::function<void()>;

    GifRecorderHud() = default;
    ~GifRecorderHud() noexcept;
    GifRecorderHud(const GifRecorderHud&) = delete;
    GifRecorderHud& operator=(const GifRecorderHud&) = delete;

    Status Initialize(HINSTANCE hinstance) noexcept;
    void Shutdown() noexcept;

    void SetCallbacks(ElapsedProvider elapsed, ActionCallback on_stop, ActionCallback on_cancel);
    Status ShowRecording(const PhysicalRect& region) noexcept;
    void ShowEncoding() noexcept;
    void ShowCompletion(const std::wstring& text, bool success, UINT visible_ms = 1800) noexcept;
    void Hide() noexcept;
    bool IsVisible() const noexcept;

private:
    enum class CapsuleMode { kHidden, kRecording, kEncoding, kToast };
    enum class HitPart { kNone, kStop, kCancel };

    static LRESULT CALLBACK FrameWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    static LRESULT CALLBACK CapsuleWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    LRESULT HandleCapsuleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;

    bool PresentFrameWindow(const PhysicalRect& region) noexcept;
    void PositionCapsule(int width, int height) noexcept;
    void PaintCapsule(HDC hdc) noexcept;
    HitPart HitTestCapsule(POINT client_pt) const noexcept;
    int Scale(int dip) const noexcept;

    HINSTANCE hinstance_ = nullptr;
    UniqueHwnd frame_hwnd_;
    UniqueHwnd capsule_hwnd_;
    PhysicalRect region_;
    uint32_t dpi_ = 96;
    CapsuleMode mode_ = CapsuleMode::kHidden;
    std::wstring toast_text_;
    bool toast_success_ = true;
    HitPart hover_ = HitPart::kNone;
    unsigned tick_ = 0;
    RECT stop_rc_{};
    RECT cancel_rc_{};

    ElapsedProvider elapsed_;
    ActionCallback on_stop_;
    ActionCallback on_cancel_;
};

}  // namespace livepin

#endif  // LIVEPIN_GIF_GIF_RECORDER_HUD_H_
