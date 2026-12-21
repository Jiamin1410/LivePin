#ifndef LIVEPIN_OVERLAY_D2D_RESOURCES_H_
#define LIVEPIN_OVERLAY_D2D_RESOURCES_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include "livepin/core/status.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {

// Process-level reusable Direct2D & DirectWrite factory + DPI-keyed font format cache
// so rendering frames allocates zero DirectWrite objects (< 1 ms per frame).
class D2dSharedResources {
public:
    D2dSharedResources() = default;
    ~D2dSharedResources() noexcept { Shutdown(); }

    D2dSharedResources(const D2dSharedResources&) = delete;
    D2dSharedResources& operator=(const D2dSharedResources&) = delete;

    Status EnsureInitialized() noexcept;
    void Shutdown() noexcept;

    ID2D1Factory* D2dFactory() const noexcept { return d2d_factory_.Get(); }
    IDWriteFactory* DWriteFactory() const noexcept { return dwrite_factory_.Get(); }

    // Ensures cached UI text formats match `dpi_scale` and returns fast borrowed pointers.
    void UpdateCachedFormatsForScale(float dpi_scale) noexcept;
    IDWriteTextFormat* BadgeTextFormat() const noexcept { return badge_format_.Get(); }
    IDWriteTextFormat* ToolbarTextFormat() const noexcept { return toolbar_format_.Get(); }
    IDWriteTextFormat* MagnifierTextFormat() const noexcept { return magnifier_format_.Get(); }

private:
    ComPtr<IDWriteTextFormat> CreateUiTextFormat(
        float font_size_px,
        bool bold,
        bool monospace) const noexcept;

    ComPtr<ID2D1Factory> d2d_factory_;
    ComPtr<IDWriteFactory> dwrite_factory_;

    float cached_dpi_scale_ = 0.0f;
    ComPtr<IDWriteTextFormat> badge_format_;
    ComPtr<IDWriteTextFormat> toolbar_format_;
    ComPtr<IDWriteTextFormat> magnifier_format_;
};

}  // namespace livepin

#endif  // LIVEPIN_OVERLAY_D2D_RESOURCES_H_
