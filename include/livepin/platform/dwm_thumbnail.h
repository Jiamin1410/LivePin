#ifndef LIVEPIN_PLATFORM_DWM_THUMBNAIL_H_
#define LIVEPIN_PLATFORM_DWM_THUMBNAIL_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>

#include <cstdint>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/status.h"

namespace livepin {

// Deterministic RAII wrapper around Windows DWM HTHUMBNAIL compositor handle.
class UniqueDwmThumbnail {
public:
    UniqueDwmThumbnail() noexcept = default;
    ~UniqueDwmThumbnail() noexcept { Reset(); }

    UniqueDwmThumbnail(const UniqueDwmThumbnail&) = delete;
    UniqueDwmThumbnail& operator=(const UniqueDwmThumbnail&) = delete;

    UniqueDwmThumbnail(UniqueDwmThumbnail&& other) noexcept
        : handle_(other.handle_) {
        other.handle_ = nullptr;
    }

    UniqueDwmThumbnail& operator=(UniqueDwmThumbnail&& other) noexcept {
        if (this != &other) {
            Reset();
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }

    Status Register(HWND destination_hwnd, HWND source_hwnd) noexcept;
    void Reset() noexcept;

    bool IsValid() const noexcept { return handle_ != nullptr; }
    HTHUMBNAIL Get() const noexcept { return handle_; }

    Result<PhysicalSize> QuerySourceSize() const noexcept;

    Status UpdateRegion(
        const PhysicalRect& source_rect,
        const PhysicalRect& destination_client_rect,
        uint8_t opacity = 255,
        bool visible = true) noexcept;

private:
    HTHUMBNAIL handle_ = nullptr;
};

}  // namespace livepin

#endif  // LIVEPIN_PLATFORM_DWM_THUMBNAIL_H_
