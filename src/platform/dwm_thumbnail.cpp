#include "livepin/platform/dwm_thumbnail.h"

#include "livepin/platform/logger.h"

namespace livepin {

Status UniqueDwmThumbnail::Register(HWND destination_hwnd, HWND source_hwnd) noexcept {
    if (destination_hwnd == nullptr || !::IsWindow(destination_hwnd) ||
        source_hwnd == nullptr || !::IsWindow(source_hwnd)) {
        return Status::Error(
            ErrorCode::kInvalidArgument,
            "Invalid destination or source HWND for DwmRegisterThumbnail");
    }

    Reset();

    HTHUMBNAIL raw_thumb = nullptr;
    const HRESULT hr = ::DwmRegisterThumbnail(destination_hwnd, source_hwnd, &raw_thumb);
    if (FAILED(hr) || raw_thumb == nullptr) {
        LIVEPIN_LOG_HRESULT("DwmThumb", "DwmRegisterThumbnail", hr);
        return Status::Error(
            ErrorCode::kSystemApiFailure,
            "DwmRegisterThumbnail failed",
            static_cast<uint32_t>(hr));
    }

    handle_ = raw_thumb;
    return Status::Ok();
}

void UniqueDwmThumbnail::Reset() noexcept {
    if (handle_ != nullptr) {
        const HRESULT hr = ::DwmUnregisterThumbnail(handle_);
        if (FAILED(hr)) {
            LIVEPIN_LOG_HRESULT("DwmThumb", "DwmUnregisterThumbnail", hr);
        }
        handle_ = nullptr;
    }
}

Result<PhysicalSize> UniqueDwmThumbnail::QuerySourceSize() const noexcept {
    if (handle_ == nullptr) {
        return Result<PhysicalSize>::Err(
            ErrorCode::kInvalidArgument,
            "DWM thumbnail handle is null");
    }

    SIZE sz{};
    const HRESULT hr = ::DwmQueryThumbnailSourceSize(handle_, &sz);
    if (FAILED(hr) || sz.cx <= 0 || sz.cy <= 0) {
        return Result<PhysicalSize>::Err(
            ErrorCode::kSystemApiFailure,
            "DwmQueryThumbnailSourceSize failed",
            static_cast<uint32_t>(hr));
    }

    return Result<PhysicalSize>::Ok(
        PhysicalSize{static_cast<int32_t>(sz.cx), static_cast<int32_t>(sz.cy)});
}

Status UniqueDwmThumbnail::UpdateRegion(
    const PhysicalRect& source_rect,
    const PhysicalRect& destination_client_rect,
    uint8_t opacity,
    bool visible) noexcept {
    if (handle_ == nullptr) {
        return Status::Error(ErrorCode::kInvalidArgument, "DWM thumbnail not registered");
    }

    DWM_THUMBNAIL_PROPERTIES props{};
    props.dwFlags = DWM_TNP_RECTSOURCE |
                    DWM_TNP_RECTDESTINATION |
                    DWM_TNP_OPACITY |
                    DWM_TNP_VISIBLE |
                    DWM_TNP_SOURCECLIENTAREAONLY;
    props.rcSource = RECT{
        source_rect.Left(),
        source_rect.Top(),
        source_rect.Right(),
        source_rect.Bottom()};
    props.rcDestination = RECT{
        destination_client_rect.Left(),
        destination_client_rect.Top(),
        destination_client_rect.Right(),
        destination_client_rect.Bottom()};
    props.opacity = opacity;
    props.fVisible = visible ? TRUE : FALSE;
    props.fSourceClientAreaOnly = FALSE;

    const HRESULT hr = ::DwmUpdateThumbnailProperties(handle_, &props);
    if (FAILED(hr)) {
        LIVEPIN_LOG_HRESULT("DwmThumb", "DwmUpdateThumbnailProperties", hr);
        return Status::Error(
            ErrorCode::kSystemApiFailure,
            "DwmUpdateThumbnailProperties failed",
            static_cast<uint32_t>(hr));
    }
    return Status::Ok();
}

}  // namespace livepin
