#include "livepin/overlay/d2d_resources.h"

#include <cmath>

#include "livepin/platform/logger.h"

namespace livepin {

Status D2dSharedResources::EnsureInitialized() noexcept {
    if (!d2d_factory_) {
        ID2D1Factory* raw_d2d = nullptr;
        const HRESULT hr = ::D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory),
            nullptr,
            reinterpret_cast<void**>(&raw_d2d));
        if (FAILED(hr) || raw_d2d == nullptr) {
            LIVEPIN_LOG_HRESULT("D2D", "D2D1CreateFactory", hr);
            return Status::Error(
                ErrorCode::kSystemApiFailure,
                "Failed to initialize Direct2D factory",
                static_cast<uint32_t>(hr));
        }
        d2d_factory_.Attach(raw_d2d);
    }

    if (!dwrite_factory_) {
        IDWriteFactory* raw_dw = nullptr;
        const HRESULT hr = ::DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(&raw_dw));
        if (FAILED(hr) || raw_dw == nullptr) {
            LIVEPIN_LOG_HRESULT("D2D", "DWriteCreateFactory", hr);
            return Status::Error(
                ErrorCode::kSystemApiFailure,
                "Failed to initialize DirectWrite factory",
                static_cast<uint32_t>(hr));
        }
        dwrite_factory_.Attach(raw_dw);
    }

    return Status::Ok();
}

void D2dSharedResources::Shutdown() noexcept {
    magnifier_format_.Reset();
    toolbar_format_.Reset();
    badge_format_.Reset();
    cached_dpi_scale_ = 0.0f;
    dwrite_factory_.Reset();
    d2d_factory_.Reset();
}

void D2dSharedResources::UpdateCachedFormatsForScale(float dpi_scale) noexcept {
    if (dpi_scale < 0.75f) {
        dpi_scale = 1.0f;
    }
    if (std::fabs(dpi_scale - cached_dpi_scale_) < 0.01f &&
        badge_format_ && toolbar_format_ && magnifier_format_) {
        return;
    }

    cached_dpi_scale_ = dpi_scale;

    badge_format_ = CreateUiTextFormat(11.5f * dpi_scale, true, true);
    if (badge_format_) {
        badge_format_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        badge_format_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    toolbar_format_ = CreateUiTextFormat(12.5f * dpi_scale, true, false);
    if (toolbar_format_) {
        toolbar_format_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        toolbar_format_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    magnifier_format_ = CreateUiTextFormat(10.5f * dpi_scale, true, true);
    if (magnifier_format_) {
        magnifier_format_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
}

ComPtr<IDWriteTextFormat> D2dSharedResources::CreateUiTextFormat(
    float font_size_px,
    bool bold,
    bool monospace) const noexcept {
    if (!dwrite_factory_ || font_size_px <= 1.0f) {
        return ComPtr<IDWriteTextFormat>{};
    }

    const wchar_t* family = monospace ? L"Consolas" : L"Microsoft YaHei UI";
    const DWRITE_FONT_WEIGHT weight = bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL;

    IDWriteTextFormat* raw_fmt = nullptr;
    const HRESULT hr = dwrite_factory_->CreateTextFormat(
        family,
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        font_size_px,
        L"zh-CN",
        &raw_fmt);
    if (FAILED(hr) || raw_fmt == nullptr) {
        return ComPtr<IDWriteTextFormat>{};
    }

    ComPtr<IDWriteTextFormat> fmt;
    fmt.Attach(raw_fmt);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    return fmt;
}

}  // namespace livepin
