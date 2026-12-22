#include "livepin/gif/screen_capturer.h"

#include <d3d11.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "livepin/platform/logger.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {
namespace {

class GdiRegionCapturer final : public IScreenCapturer {
public:
    explicit GdiRegionCapturer(const PhysicalRect& region) : region_(region) {}

    bool Initialize() noexcept {
        if (region_.IsEmpty()) {
            return false;
        }
        ScopedWindowDc screen_dc(nullptr);
        if (!screen_dc.IsValid()) {
            return false;
        }
        mem_dc_.Reset(::CreateCompatibleDC(screen_dc.Get()));
        if (!mem_dc_.IsValid()) {
            return false;
        }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = region_.width;
        bmi.bmiHeader.biHeight = -region_.height;  // top-down BGRA32
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* raw_bits = nullptr;
        dib_bmp_.Reset(::CreateDIBSection(screen_dc.Get(), &bmi, DIB_RGB_COLORS, &raw_bits, nullptr, 0));
        if (!dib_bmp_.IsValid() || raw_bits == nullptr) {
            return false;
        }
        pixels_ = static_cast<uint8_t*>(raw_bits);
        return true;
    }

    CaptureBackend Backend() const noexcept override { return CaptureBackend::kGdiBitBlt; }
    const PhysicalRect& Region() const noexcept override { return region_; }

    Status CaptureInto(uint8_t* dst, int32_t dst_stride) noexcept override {
        if (dst == nullptr || dst_stride < region_.width * 4 || !mem_dc_.IsValid() || !dib_bmp_.IsValid()) {
            return Status::Error(ErrorCode::kInvalidArgument, "Invalid GDI capture buffer");
        }
        ScopedWindowDc screen_dc(nullptr);
        if (!screen_dc.IsValid()) {
            return Status::Error(ErrorCode::kSystemApiFailure, "GetDC(nullptr) failed", ::GetLastError());
        }
        HGDIOBJ old_bmp = ::SelectObject(mem_dc_.Get(), dib_bmp_.Get());
        const BOOL ok = ::BitBlt(
            mem_dc_.Get(), 0, 0, region_.width, region_.height,
            screen_dc.Get(), region_.x, region_.y, SRCCOPY);
        ::SelectObject(mem_dc_.Get(), old_bmp);
        if (!ok) {
            return Status::Error(ErrorCode::kSystemApiFailure, "BitBlt failed", ::GetLastError());
        }
        ::GdiFlush();

        const size_t row_bytes = static_cast<size_t>(region_.width) * 4u;
        for (int32_t y = 0; y < region_.height; ++y) {
            std::memcpy(
                dst + static_cast<size_t>(y) * static_cast<size_t>(dst_stride),
                pixels_ + static_cast<size_t>(y) * row_bytes,
                row_bytes);
        }
        return Status::Ok();
    }

private:
    PhysicalRect region_;
    UniqueMemoryDc mem_dc_;
    UniqueBitmap dib_bmp_;
    uint8_t* pixels_ = nullptr;
};

class DxgiRegionCapturer final : public IScreenCapturer {
public:
    explicit DxgiRegionCapturer(const PhysicalRect& region) : region_(region) {}

    bool Initialize() noexcept {
        if (region_.IsEmpty()) {
            return false;
        }
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(::CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.ReleaseAndGetAddressOf())))) {
            return false;
        }

        ComPtr<IDXGIAdapter1> chosen_adapter;
        ComPtr<IDXGIOutput> chosen_output;
        DXGI_OUTPUT_DESC chosen_desc{};

        for (UINT ai = 0;; ++ai) {
            ComPtr<IDXGIAdapter1> adp;
            if (factory->EnumAdapters1(ai, adp.ReleaseAndGetAddressOf()) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            for (UINT oi = 0;; ++oi) {
                ComPtr<IDXGIOutput> out;
                if (adp->EnumOutputs(oi, out.ReleaseAndGetAddressOf()) == DXGI_ERROR_NOT_FOUND) {
                    break;
                }
                DXGI_OUTPUT_DESC desc{};
                if (FAILED(out->GetDesc(&desc)) || !desc.AttachedToDesktop) {
                    continue;
                }
                if (desc.Rotation != DXGI_MODE_ROTATION_IDENTITY) {
                    continue;
                }
                const RECT& r = desc.DesktopCoordinates;
                if (region_.x >= r.left && region_.y >= r.top &&
                    region_.Right() <= r.right && region_.Bottom() <= r.bottom) {
                    chosen_adapter = adp;
                    chosen_output = out;
                    chosen_desc = desc;
                    break;
                }
            }
            if (chosen_output) {
                break;
            }
        }
        if (!chosen_adapter || !chosen_output) {
            return false;
        }

        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL out_level{};
        HRESULT hr = ::D3D11CreateDevice(
            chosen_adapter.Get(),
            D3D_DRIVER_TYPE_UNKNOWN,
            nullptr,
            0,
            levels,
            static_cast<UINT>(sizeof(levels) / sizeof(levels[0])),
            D3D11_SDK_VERSION,
            device_.ReleaseAndGetAddressOf(),
            &out_level,
            context_.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            return false;
        }

        ComPtr<IDXGIOutput1> out1;
        hr = chosen_output->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(out1.ReleaseAndGetAddressOf()));
        if (FAILED(hr)) {
            return false;
        }

        hr = out1->DuplicateOutput(device_.Get(), dupl_.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            return false;
        }

        output_origin_x_ = chosen_desc.DesktopCoordinates.left;
        output_origin_y_ = chosen_desc.DesktopCoordinates.top;

        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(region_.width);
        td.Height = static_cast<UINT>(region_.height);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        hr = device_->CreateTexture2D(&td, nullptr, staging_.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            return false;
        }

        cached_.assign(static_cast<size_t>(region_.width) * static_cast<size_t>(region_.height) * 4u, 0);
        return true;
    }

    CaptureBackend Backend() const noexcept override { return CaptureBackend::kDxgiDuplication; }
    const PhysicalRect& Region() const noexcept override { return region_; }

    Status CaptureInto(uint8_t* dst, int32_t dst_stride) noexcept override {
        if (dst == nullptr || dst_stride < region_.width * 4 || !dupl_) {
            return Status::Error(ErrorCode::kInvalidArgument, "Invalid DXGI capture state");
        }

        // On the very first frame, allow a short wait so a freshly initialized duplicator delivers
        // real pixels; on subsequent ticks, timeout=0 returns cached static frame immediately.
        const UINT timeout_ms = has_cached_ ? 0u : 25u;
        DXGI_OUTDUPL_FRAME_INFO fi{};
        ComPtr<IDXGIResource> res;
        const HRESULT hr = dupl_->AcquireNextFrame(timeout_ms, &fi, res.ReleaseAndGetAddressOf());

        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            if (!has_cached_) {
                if (!SeedInitialFrameViaGdi()) {
                    return Status::Error(ErrorCode::kSystemApiFailure, "Failed to seed initial static DXGI frame");
                }
            }
            CopyCachedTo(dst, dst_stride);
            return Status::Ok();
        }
        if (FAILED(hr)) {
            return Status::Error(ErrorCode::kSystemApiFailure, "DXGI AcquireNextFrame failed", static_cast<uint32_t>(hr));
        }

        Status st = Status::Ok();
        if (fi.LastPresentTime.QuadPart != 0) {
            ComPtr<ID3D11Texture2D> src_tex;
            if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(src_tex.ReleaseAndGetAddressOf())))) {
                D3D11_BOX box{};
                box.left = static_cast<UINT>(region_.x - output_origin_x_);
                box.top = static_cast<UINT>(region_.y - output_origin_y_);
                box.front = 0;
                box.right = box.left + static_cast<UINT>(region_.width);
                box.bottom = box.top + static_cast<UINT>(region_.height);
                box.back = 1;
                context_->CopySubresourceRegion(staging_.Get(), 0, 0, 0, 0, src_tex.Get(), 0, &box);

                D3D11_MAPPED_SUBRESOURCE map{};
                if (SUCCEEDED(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &map))) {
                    const size_t row_bytes = static_cast<size_t>(region_.width) * 4u;
                    const auto* src_bytes = static_cast<const uint8_t*>(map.pData);
                    for (int32_t y = 0; y < region_.height; ++y) {
                        std::memcpy(
                            cached_.data() + static_cast<size_t>(y) * row_bytes,
                            src_bytes + static_cast<size_t>(y) * map.RowPitch,
                            row_bytes);
                    }
                    context_->Unmap(staging_.Get(), 0);
                    has_cached_ = true;
                }
            }
        } else if (!has_cached_) {
            // Cursor-only frame with LastPresentTime==0 on a static desktop -> seed via GDI so
            // frame 0 is never solid black.
            (void)SeedInitialFrameViaGdi();
        }

        dupl_->ReleaseFrame();
        if (!has_cached_) {
            return Status::Error(ErrorCode::kSystemApiFailure, "DXGI produced no valid frame");
        }
        CopyCachedTo(dst, dst_stride);
        return st;
    }

private:
    bool SeedInitialFrameViaGdi() noexcept {
        GdiRegionCapturer gdi(region_);
        if (!gdi.Initialize()) {
            return false;
        }
        if (!gdi.CaptureInto(cached_.data(), region_.width * 4).ok()) {
            return false;
        }
        has_cached_ = true;
        return true;
    }

    void CopyCachedTo(uint8_t* dst, int32_t dst_stride) const noexcept {
        const size_t row_bytes = static_cast<size_t>(region_.width) * 4u;
        for (int32_t y = 0; y < region_.height; ++y) {
            std::memcpy(
                dst + static_cast<size_t>(y) * static_cast<size_t>(dst_stride),
                cached_.data() + static_cast<size_t>(y) * row_bytes,
                row_bytes);
        }
    }

    PhysicalRect region_;
    int32_t output_origin_x_ = 0;
    int32_t output_origin_y_ = 0;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutputDuplication> dupl_;
    ComPtr<ID3D11Texture2D> staging_;
    std::vector<uint8_t> cached_;
    bool has_cached_ = false;
};

}  // namespace

std::unique_ptr<IScreenCapturer> CreateScreenCapturer(const PhysicalRect& region, bool force_gdi) {
    if (!force_gdi) {
        auto dxgi = std::make_unique<DxgiRegionCapturer>(region);
        if (dxgi->Initialize()) {
            return dxgi;
        }
    }
    auto gdi = std::make_unique<GdiRegionCapturer>(region);
    if (gdi->Initialize()) {
        return gdi;
    }
    return nullptr;
}

CursorOverlayPainter::~CursorOverlayPainter() noexcept = default;

void CursorOverlayPainter::Configure(bool draw_cursor, bool draw_click_ripple) noexcept {
    draw_cursor_ = draw_cursor;
    draw_ripple_ = draw_click_ripple;
}

void CursorOverlayPainter::Paint(HDC frame_dc, const PhysicalRect& region, uint32_t now_ms) noexcept {
    if (frame_dc == nullptr || (!draw_cursor_ && !draw_ripple_)) {
        return;
    }

    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    const bool has_cursor = (::GetCursorInfo(&ci) != FALSE);

    if (draw_ripple_) {
        const bool down = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (down && !was_button_down_ && has_cursor) {
            if (ci.ptScreenPos.x >= region.x && ci.ptScreenPos.x < region.Right() &&
                ci.ptScreenPos.y >= region.y && ci.ptScreenPos.y < region.Bottom()) {
                ripple_active_ = true;
                ripple_start_ms_ = now_ms;
                ripple_pt_ = ci.ptScreenPos;
            }
        }
        was_button_down_ = down;

        if (ripple_active_) {
            constexpr uint32_t kRippleDurationMs = 320u;
            const uint32_t age = (now_ms >= ripple_start_ms_) ? (now_ms - ripple_start_ms_) : 0u;
            if (age >= kRippleDurationMs) {
                ripple_active_ = false;
            } else {
                const int radius = 6 + static_cast<int>((age * 22u) / kRippleDurationMs);
                const int lx = ripple_pt_.x - region.x;
                const int ly = ripple_pt_.y - region.y;
                UniquePen pen(::CreatePen(PS_SOLID, 2, RGB(20, 184, 166)));
                HGDIOBJ old_pen = ::SelectObject(frame_dc, pen.Get());
                HGDIOBJ old_brush = ::SelectObject(frame_dc, ::GetStockObject(NULL_BRUSH));
                ::Ellipse(frame_dc, lx - radius, ly - radius, lx + radius, ly + radius);
                ::SelectObject(frame_dc, old_brush);
                ::SelectObject(frame_dc, old_pen);
            }
        }
    }

    if (draw_cursor_ && has_cursor && (ci.flags & CURSOR_SHOWING) != 0 && ci.hCursor != nullptr) {
        if (ci.hCursor != cached_cursor_) {
            ICONINFO ii{};
            if (::GetIconInfo(ci.hCursor, &ii)) {
                cached_cursor_ = ci.hCursor;
                cached_hotspot_ = POINT{static_cast<LONG>(ii.xHotspot), static_cast<LONG>(ii.yHotspot)};
                UniqueBitmap mask_cleanup(ii.hbmMask);
                UniqueBitmap color_cleanup(ii.hbmColor);
            } else {
                cached_hotspot_ = POINT{0, 0};
            }
        }
        const int lx = ci.ptScreenPos.x - region.x - cached_hotspot_.x;
        const int ly = ci.ptScreenPos.y - region.y - cached_hotspot_.y;
        if (lx >= -64 && ly >= -64 && lx < region.width + 64 && ly < region.height + 64) {
            ::DrawIconEx(frame_dc, lx, ly, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
        }
    }
}

}  // namespace livepin
