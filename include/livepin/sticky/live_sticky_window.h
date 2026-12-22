#ifndef LIVEPIN_STICKY_LIVE_STICKY_WINDOW_H_
#define LIVEPIN_STICKY_LIVE_STICKY_WINDOW_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/status.h"
#include "livepin/core/sticky_model.h"
#include "livepin/overlay/d2d_resources.h"
#include "livepin/platform/raii_handles.h"
#include "livepin/sticky/ocr_engine.h"

namespace livepin {

struct StickyCreateOptions {
    uint32_t session_id = 0;
    PhysicalRect source_rect;
    std::vector<uint8_t> bgra_pixels;  // top-down width * height * 4
    int32_t image_width = 0;
    int32_t image_height = 0;
    int32_t snap_threshold_px = 12;
};

// Direct2D + DirectWrite interactive "Live Sticky" floating card:
//  - Borderless pin window: drag with edge snap, wheel zoom, Ctrl+wheel opacity
//  - Focused Live Text OCR layer: click "提取文字", hover I-Beam, drag-select & copy text
class LiveStickyWindow {
public:
    static constexpr int32_t kFramePadPx = 2;
    static constexpr int32_t kToolbarHeightDip = 34;

    using CloseCallback = std::function<void(uint32_t session_id, bool close_all)>;

    LiveStickyWindow() = default;
    ~LiveStickyWindow() noexcept;
    LiveStickyWindow(const LiveStickyWindow&) = delete;
    LiveStickyWindow& operator=(const LiveStickyWindow&) = delete;

    static Status EnsureWindowClassRegistered(HINSTANCE hinstance) noexcept;

    Status Create(
        HINSTANCE hinstance,
        D2dSharedResources* d2d_shared,
        OcrEngineManager* ocr_manager,
        StickyCreateOptions options,
        CloseCallback on_close);

    void Destroy() noexcept;

    uint32_t SessionId() const noexcept { return session_id_; }
    HWND Hwnd() const noexcept { return hwnd_.Get(); }
    bool HasOcrResult() const noexcept { return ocr_ready_; }

private:
    enum class ToolbarBtn : uint8_t {
        kNone = 0,
        kExtractText = 1,
        kCopySelection = 2,
        kClose = 3
    };

    struct ToolbarHit {
        ToolbarBtn id = ToolbarBtn::kNone;
        RECT rect{};
        const wchar_t* label = L"";
    };

    static constexpr UINT kMsgOcrCompleted = WM_APP + 0x410;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;

    // Rendering (live_sticky_render.cpp)
    bool EnsureRenderTarget() noexcept;
    void DiscardRenderTarget() noexcept;
    void Render() noexcept;
    void RenderToolbar(ID2D1HwndRenderTarget* rt, float top_px, float width_px, float height_px) noexcept;
    void RenderStatusPill(ID2D1HwndRenderTarget* rt, const D2D1_RECT_F& area_rect) noexcept;
    void ComputeLayoutMetrics(D2D1_RECT_F* out_img_rc, float* out_tb_y, float* out_tb_h) const noexcept;
    void RebuildToolbarButtons(float top_px, float width_px, float height_px) noexcept;
    bool ScreenToImageCoords(int32_t client_x, int32_t client_y, float* out_ix, float* out_iy) const noexcept;

    // Async OCR worker
    void TriggerTextExtraction() noexcept;
    void JoinWorkers() noexcept;
    static DWORD WINAPI OcrWorkerProc(LPVOID param) noexcept;

    // Actions & helpers
    void ApplyWindowOpacity() noexcept;
    void ApplyZoomNotches(int notches) noexcept;
    void ResizeWindowForLayout(int32_t target_img_w, int32_t target_img_h) noexcept;
    void CopySelectedText() noexcept;
    void SelectAllOcrText() noexcept;
    void ShowBannerStatus(std::wstring text, UINT duration_ms = 1800) noexcept;
    void ShowContextMenu(POINT screen_pt) noexcept;
    ToolbarBtn HitTestToolbar(POINT client_pt) const noexcept;
    PhysicalRect CurrentMonitorWorkArea() const noexcept;
    float ScaleDip(float dip) const noexcept;

    uint32_t session_id_ = 0;
    HINSTANCE hinstance_ = nullptr;
    D2dSharedResources* d2d_shared_ = nullptr;
    OcrEngineManager* ocr_manager_ = nullptr;
    CloseCallback on_close_;

    UniqueHwnd hwnd_;
    ComPtr<ID2D1HwndRenderTarget> rt_;
    ComPtr<ID2D1Bitmap> image_bitmap_;
    int32_t rt_w_ = 0;
    int32_t rt_h_ = 0;
    uint32_t dpi_ = 96;

    std::vector<uint8_t> image_bgra_;
    int32_t img_w_ = 0;
    int32_t img_h_ = 0;
    float scale_ = 1.0f;
    int32_t opacity_percent_ = 100;
    int32_t snap_threshold_px_ = 12;

    // Interactive state
    bool dragging_window_ = false;
    PhysicalPoint drag_cursor_start_;
    PhysicalRect drag_win_start_;
    bool selecting_text_ = false;
    bool live_text_active_ = false;
    ToolbarBtn hover_btn_ = ToolbarBtn::kNone;
    std::vector<ToolbarHit> toolbar_hits_;

    // OCR state
    OcrDocument ocr_doc_;
    bool ocr_ready_ = false;
    bool ocr_running_ = false;
    TextSelection selection_;

    // Worker handoff (protected by result_lock_)
    SrwLock result_lock_;
    Result<OcrDocument> async_ocr_result_ = Result<OcrDocument>::Err(ErrorCode::kNotFound, "");
    UniqueKernelHandle ocr_thread_;
    std::atomic<bool> cancel_workers_{false};

    // Transient status pill
    std::wstring status_text_;
    bool status_visible_ = false;
};

}  // namespace livepin

#endif  // LIVEPIN_STICKY_LIVE_STICKY_WINDOW_H_
