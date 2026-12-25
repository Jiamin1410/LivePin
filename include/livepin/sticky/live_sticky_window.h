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
#include <memory>
#include <string>
#include <vector>

#include "livepin/core/annotation_model.h"
#include "livepin/core/dpi_geometry.h"
#include "livepin/core/status.h"
#include "livepin/core/sticky_model.h"
#include "livepin/overlay/d2d_resources.h"
#include "livepin/platform/raii_handles.h"
#include "livepin/sticky/ocr_engine.h"

namespace livepin {

struct StickyCreateOptions {
    uint32_t session_id = 0;
    uint32_t recent_capture_id = 0;
    PhysicalRect source_rect;
    std::vector<uint8_t> bgra_pixels;  // top-down width * height * 4
    int32_t image_width = 0;
    int32_t image_height = 0;
    int32_t snap_threshold_px = 12;
};

// Direct2D + DirectWrite interactive "Live Sticky" floating card:
//  - Borderless pin window: drag with edge snap, wheel zoom, Ctrl+wheel opacity
//  - Focused Live Text OCR layer: click "提取文字", hover I-Beam, drag-select & copy text
//  - Snipaste-style vector annotations: Rect, Arrow, Brush, inline Text, Undo/Redo, baked Copy
class LiveStickyWindow {
public:
    static constexpr int32_t kFramePadPx = 2;
    static constexpr int32_t kToolbarRowHeightDip = 28;
    static constexpr int32_t kStyleBarRowHeightDip = 24;
    static constexpr UINT_PTR kTimerStatusHideId = 0x5601;
    static constexpr UINT_PTR kTimerToolbarHideId = 0x5602;
    static constexpr UINT kToolbarHideDelayMs = 180;
    static constexpr UINT kToolbarIdleHideDelayMs = 2500;

    using CloseCallback = std::function<void(uint32_t session_id, bool close_all)>;
    using PrivacySyncCallback = std::function<void(
        uint32_t recent_capture_id,
        int32_t width,
        int32_t height,
        std::vector<uint8_t> redacted_bgra)>;

    LiveStickyWindow() = default;
    ~LiveStickyWindow() noexcept;
    LiveStickyWindow(const LiveStickyWindow&) = delete;
    LiveStickyWindow& operator=(const LiveStickyWindow&) = delete;

    static Status EnsureWindowClassRegistered(HINSTANCE hinstance) noexcept;

    Status Create(
        HINSTANCE hinstance,
        D2dSharedResources* d2d_shared,
        std::shared_ptr<OcrEngineManager> ocr_manager,
        StickyCreateOptions options,
        CloseCallback on_close,
        PrivacySyncCallback on_privacy_sync = {});

    void Destroy() noexcept;
    void SetHiddenByBossKey(bool hidden) noexcept;

    uint32_t SessionId() const noexcept { return session_id_; }
    uint32_t RecentCaptureId() const noexcept { return recent_capture_id_; }
    HWND Hwnd() const noexcept { return hwnd_.Get(); }
    bool HasOcrResult() const noexcept { return ocr_ready_; }
    bool HasPrivacyAnnotations() const noexcept { return annotations_.HasPrivacyAnnotations(); }
    bool IsToolbarVisible() const noexcept { return toolbar_visible_; }
    bool IsToolbarAbove() const noexcept { return toolbar_above_; }

    void AddAnnotation(AnnotationItem item) noexcept;
    bool BakeAnnotatedImageBgra(std::vector<uint8_t>* out_bgra) noexcept;

private:
    enum class ToolbarBtn : uint8_t {
        kNone = 0,
        kExtractText = 1,
        kAnnotRect = 2,
        kAnnotArrow = 3,
        kAnnotBrush = 4,
        kAnnotText = 5,
        kAnnotMosaic = 6,
        kAnnotRedact = 7,
        kAnnotUndo = 8,
        kCopyAction = 9,
        kSaveAction = 10,
        kClose = 11,
        kColor0 = 20,
        kColor1 = 21,
        kColor2 = 22,
        kColor3 = 23,
        kColor4 = 24,
        kColor5 = 25,
        kSize0 = 30,
        kSize1 = 31,
        kSize2 = 32
    };

    struct ToolbarHit {
        ToolbarBtn id = ToolbarBtn::kNone;
        RECT rect{};
        const wchar_t* tooltip = L"";
    };

    static constexpr UINT kMsgOcrCompleted = WM_APP + 0x410;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    static LRESULT CALLBACK InlineEditProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;

    // Rendering (live_sticky_render.cpp & live_sticky_annotations.cpp)
    bool EnsureBackbuffer(int32_t width_px, int32_t height_px) noexcept;
    void DiscardRenderTarget() noexcept;
    void Render(const PhysicalRect* new_bounds = nullptr) noexcept;
    void RenderAnnotationsLayer(ID2D1RenderTarget* rt, const D2D1_RECT_F& img_rc) const noexcept;
    void RenderSingleAnnotation(
        ID2D1RenderTarget* rt,
        const AnnotationItem& item,
        const D2D1_RECT_F& img_rc,
        float sx,
        float sy) const noexcept;
    void RenderStyleBar(ID2D1RenderTarget* rt, float top_px, float width_px, float height_px) noexcept;
    void RenderToolbar(ID2D1RenderTarget* rt, float top_px, float width_px, float height_px) noexcept;
    void DrawToolbarIcon(ID2D1RenderTarget* rt, ToolbarBtn id, const D2D1_RECT_F& r, ID2D1SolidColorBrush* fg) const noexcept;
    void RenderStatusPill(ID2D1RenderTarget* rt, const D2D1_RECT_F& area_rect) noexcept;
    void RenderHoverTooltip(ID2D1RenderTarget* rt, const D2D1_RECT_F& area_rect) const noexcept;
    int32_t ComputeToolbarHeightPx(int32_t win_w_px) const noexcept;
    int32_t ComputeStyleBarHeightPx(int32_t win_w_px) const noexcept;
    void ComputeLayoutMetrics(D2D1_RECT_F* out_img_rc, float* out_style_y, float* out_style_h, float* out_tb_y, float* out_tb_h) const noexcept;
    void RebuildToolbarButtons(float style_y, float style_h, float tb_y, float width_px, float tb_h) noexcept;
    bool ScreenToImageCoords(int32_t client_x, int32_t client_y, float* out_ix, float* out_iy) const noexcept;

    // Annotation & Inline Text helpers (live_sticky_annotations.cpp)
    void SetActiveAnnotationTool(AnnotationTool tool) noexcept;
    void BeginInlineTextInput(float img_x, float img_y, int edit_index = -1) noexcept;
    void CommitInlineTextInput() noexcept;
    void CancelInlineTextInput() noexcept;
    void InvalidateOcrState() noexcept;
    void SyncPrivacyRedactionToHistory() noexcept;
    void OnAnnotationsMutated(bool privacy_affected) noexcept;
    bool UndoLastAnnotation() noexcept;
    bool RedoLastAnnotation() noexcept;
    void CopyAnnotatedImageToClipboard() noexcept;
    void SaveAnnotatedImageToPngFile() noexcept;

    // Async OCR worker & actions (live_sticky_actions.cpp)
    void TriggerTextExtraction() noexcept;
    void JoinWorkers() noexcept;
    static DWORD WINAPI OcrWorkerProc(LPVOID param) noexcept;
    void ApplyWindowOpacity() noexcept;
    void ApplyZoomNotches(int notches) noexcept;
    void ResizeWindowForLayout(int32_t target_img_w, int32_t target_img_h) noexcept;
    bool IsToolbarForcedVisible() const noexcept;
    void SetToolbarVisible(bool visible) noexcept;
    void HideToolbarFromTimer() noexcept;
    void ScheduleToolbarHideIfIdle(UINT delay_ms = kToolbarHideDelayMs) noexcept;
    void SyncMouseInsideFromCursor() noexcept;
    PhysicalRect CurrentImageScreenRect() const noexcept;
    void ApplyAnchoredImageRect(const PhysicalRect& img_scr) noexcept;
    void CopySelectedTextOrImage() noexcept;
    void SelectAllOcrText() noexcept;
    void ShowBannerStatus(std::wstring text, UINT duration_ms = 1800) noexcept;
    ToolbarBtn HitTestToolbar(POINT client_pt) const noexcept;
    PhysicalRect CurrentMonitorWorkArea() const noexcept;
    float ScaleDip(float dip) const noexcept;

    struct OcrJobState {
        std::shared_ptr<OcrEngineManager> ocr_manager;
        std::vector<uint8_t> image_bgra;
        int32_t width = 0;
        int32_t height = 0;
        HWND target_hwnd = nullptr;
        std::atomic<bool> cancelled{false};
        SrwLock lock;
        Result<OcrDocument> result = Result<OcrDocument>::Err(ErrorCode::kNotFound, "");
    };

    uint32_t session_id_ = 0;
    uint32_t recent_capture_id_ = 0;
    HINSTANCE hinstance_ = nullptr;
    D2dSharedResources* d2d_shared_ = nullptr;
    std::shared_ptr<OcrEngineManager> ocr_manager_;
    CloseCallback on_close_;
    PrivacySyncCallback on_privacy_sync_;
    std::shared_ptr<bool> alive_flag_ = std::make_shared<bool>(true);

    UniqueHwnd hwnd_;
    ComPtr<ID2D1DCRenderTarget> rt_;
    ComPtr<ID2D1Bitmap> image_bitmap_;
    UniqueMemoryDc back_dc_;
    UniqueBitmap back_bmp_;
    HGDIOBJ back_old_bmp_ = nullptr;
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
    bool drawing_annotation_ = false;
    bool mouse_inside_ = false;
    bool toolbar_visible_ = false;
    bool toolbar_above_ = false;
    bool suppress_same_pos_reveal_ = false;
    POINT last_mouse_client_pt_{};
    POINT suppressed_client_pt_{};
    POINT suppressed_screen_pt_{};
    ToolbarBtn hover_btn_ = ToolbarBtn::kNone;
    std::vector<ToolbarHit> toolbar_hits_;

    // Vector annotations & inline text editor
    AnnotationDocument annotations_;
    AnnotationTool active_tool_ = AnnotationTool::kNone;
    int color_index_ = 0;
    int size_preset_ = 1;
    UniqueHwnd inline_edit_;
    UniqueFont inline_edit_font_;
    WNDPROC orig_edit_proc_ = nullptr;
    AnnotationPoint inline_text_pos_{};
    int editing_text_index_ = -1;

    // OCR state
    OcrDocument ocr_doc_;
    bool ocr_ready_ = false;
    bool ocr_running_ = false;
    TextSelection selection_;

    // Detached-safe worker handoff: worker thread owns a shared_ptr<OcrJobState>
    // and never touches `this`, eliminating UAF even if closed mid-inference.
    std::shared_ptr<OcrJobState> active_ocr_job_;
    UniqueKernelHandle ocr_thread_;

    // Transient status pill
    std::wstring status_text_;
    bool status_visible_ = false;
};

}  // namespace livepin

#endif  // LIVEPIN_STICKY_LIVE_STICKY_WINDOW_H_
