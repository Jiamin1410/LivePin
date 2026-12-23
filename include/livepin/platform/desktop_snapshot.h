#ifndef LIVEPIN_PLATFORM_DESKTOP_SNAPSHOT_H_
#define LIVEPIN_PLATFORM_DESKTOP_SNAPSHOT_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#include <cstdint>
#include <vector>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/selector_model.h"
#include "livepin/core/status.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {

// High-speed desktop frame capturer for the region selector:
// - Primary fast-path: DXGI Desktop Duplication (GPU DMA staging texture, ~4-7 ms on 2560x1600)
// - Automatic fallback: GDI BitBlt(SRCCOPY) for multi-monitor spans or hybrid-GPU restrictions
class DesktopSnapshot {
public:
    DesktopSnapshot() = default;
    ~DesktopSnapshot() noexcept { Shutdown(); }

    DesktopSnapshot(const DesktopSnapshot&) = delete;
    DesktopSnapshot& operator=(const DesktopSnapshot&) = delete;

    Status CaptureVirtualDesktop(const PhysicalRect& virtual_bounds, size_t monitor_count) noexcept;

    // Releases active session read mapping / GDI DIB while preserving lightweight DXGI Pipeline
    // for instant (< 15 ms) subsequent hotkey wakeups.
    void EndSession() noexcept;

    // Releases all GPU / GDI resources completely.
    void Shutdown() noexcept;

    bool IsValid() const noexcept {
        return pixels_ != nullptr && pitch_bytes_ > 0 && !virtual_bounds_.IsEmpty();
    }

    const PhysicalRect& VirtualBounds() const noexcept { return virtual_bounds_; }
    const uint8_t* Pixels() const noexcept { return pixels_; }
    uint32_t PitchBytes() const noexcept { return pitch_bytes_; }

    // O(1) physical pixel RGB lookup for cursor-following crosshair magnifier.
    RgbColor SamplePixel(PhysicalPoint screen_pt) const noexcept;

    // Crops `region` (in virtual-screen physical coordinates) out of the frozen snapshot
    // into a tightly packed top-down BGRA32 buffer (stride = region.width * 4, alpha = 255).
    bool CropBgra(const PhysicalRect& region, std::vector<uint8_t>* out_bgra) const;

    // Pure sub-rectangle BGRA32 crop helper (supports negative virtual origin and padded pitch).
    static bool CopyBgraSubrect(
        const uint8_t* src_pixels,
        uint32_t src_pitch_bytes,
        const PhysicalRect& src_bounds,
        const PhysicalRect& region,
        std::vector<uint8_t>* out_bgra);

private:
    bool TryCaptureViaDxgi(const PhysicalRect& bounds) noexcept;
    bool EnsureDxgiInitialized(int32_t width, int32_t height) noexcept;
    void ResetDxgiDuplicator() noexcept;
    Status CaptureViaGdiFallback(const PhysicalRect& bounds) noexcept;

    PhysicalRect virtual_bounds_;
    const uint8_t* pixels_ = nullptr;
    uint32_t pitch_bytes_ = 0;

    // DXGI Desktop Duplication fast-path state
    ComPtr<ID3D11Device> d3d_device_;
    ComPtr<ID3D11DeviceContext> d3d_context_;
    ComPtr<IDXGIOutputDuplication> output_dupl_;
    ComPtr<ID3D11Texture2D> staging_tex_;
    int32_t staging_w_ = 0;
    int32_t staging_h_ = 0;
    bool staging_mapped_ = false;
    bool has_cached_dxgi_frame_ = false;
    bool dxgi_permanently_unsupported_ = false;

    // GDI BitBlt fallback state
    UniqueMemoryDc mem_dc_;
    UniqueBitmap dib_bitmap_;
    uint8_t* dib_pixels_ = nullptr;
};

}  // namespace livepin

#endif  // LIVEPIN_PLATFORM_DESKTOP_SNAPSHOT_H_
