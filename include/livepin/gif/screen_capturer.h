#ifndef LIVEPIN_GIF_SCREEN_CAPTURER_H_
#define LIVEPIN_GIF_SCREEN_CAPTURER_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <memory>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/status.h"

namespace livepin {

enum class CaptureBackend : uint8_t {
    kDxgiDuplication = 0,
    kGdiBitBlt = 1
};

// Region screen capturer. CaptureInto() always writes a complete top-down BGRA frame of the
// configured region (unchanged regions are served from an internal cache on the DXGI path).
class IScreenCapturer {
public:
    virtual ~IScreenCapturer() = default;
    virtual CaptureBackend Backend() const noexcept = 0;
    virtual const PhysicalRect& Region() const noexcept = 0;
    // dst must hold Region().height rows of `dst_stride` bytes.
    virtual Status CaptureInto(uint8_t* dst, int32_t dst_stride) noexcept = 0;
};

// Picks DXGI Desktop Duplication when the region lies inside a single non-rotated output,
// otherwise GDI BitBlt. `force_gdi` is used by tests and as a runtime fallback.
std::unique_ptr<IScreenCapturer> CreateScreenCapturer(const PhysicalRect& region, bool force_gdi = false);

// Composites the live mouse cursor and an expanding left-click ripple onto a captured frame.
class CursorOverlayPainter {
public:
    CursorOverlayPainter() = default;
    ~CursorOverlayPainter() noexcept;
    CursorOverlayPainter(const CursorOverlayPainter&) = delete;
    CursorOverlayPainter& operator=(const CursorOverlayPainter&) = delete;

    void Configure(bool draw_cursor, bool draw_click_ripple) noexcept;
    // Paints onto a memory DC whose origin maps to `region.x/y` in screen coordinates.
    void Paint(HDC frame_dc, const PhysicalRect& region, uint32_t now_ms) noexcept;

private:
    bool draw_cursor_ = true;
    bool draw_ripple_ = true;
    bool was_button_down_ = false;
    uint32_t ripple_start_ms_ = 0;
    POINT ripple_pt_{};
    bool ripple_active_ = false;
    HCURSOR cached_cursor_ = nullptr;
    POINT cached_hotspot_{};
};

}  // namespace livepin

#endif  // LIVEPIN_GIF_SCREEN_CAPTURER_H_
