#include "livepin/platform/desktop_snapshot.h"

#include <algorithm>
#include <cstring>

#include "livepin/platform/logger.h"

namespace livepin {
namespace {

// Fast O(1) 64-point grid check to reject uninitialized all-black DXGI surfaces
// (e.g. cursor-only metadata frames with LastPresentTime==0 or cross-GPU Optimus black surfaces).
bool HasNonBlackDesktopContent(
    const uint8_t* pixels,
    int32_t width,
    int32_t height,
    uint32_t pitch_bytes) noexcept {
    if (pixels == nullptr || width <= 0 || height <= 0 || pitch_bytes == 0) {
        return false;
    }
    constexpr int kGridSteps = 8;
    for (int gy = 0; gy < kGridSteps; ++gy) {
        const int32_t y = ((gy * 2 + 1) * height) / (kGridSteps * 2);
        const uint8_t* row = pixels + static_cast<size_t>(y) * pitch_bytes;
        for (int gx = 0; gx < kGridSteps; ++gx) {
            const int32_t x = ((gx * 2 + 1) * width) / (kGridSteps * 2);
            const uint8_t* bgra = row + static_cast<size_t>(x) * 4u;
            if ((bgra[0] | bgra[1] | bgra[2]) != 0) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace

bool DesktopSnapshot::EnsureDxgiInitialized(int32_t width, int32_t height) noexcept {
    if (dxgi_permanently_unsupported_ || width <= 0 || height <= 0) {
        return false;
    }

    if (!d3d_device_ || !d3d_context_) {
        ID3D11Device* raw_dev = nullptr;
        ID3D11DeviceContext* raw_ctx = nullptr;
        D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_11_0;
        const HRESULT hr = ::D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,
            0,
            D3D11_SDK_VERSION,
            &raw_dev,
            &feature_level,
            &raw_ctx);
        if (FAILED(hr) || raw_dev == nullptr || raw_ctx == nullptr) {
            if (raw_ctx) raw_ctx->Release();
            if (raw_dev) raw_dev->Release();
            dxgi_permanently_unsupported_ = true;
            return false;
        }
        d3d_device_.Attach(raw_dev);
        d3d_context_.Attach(raw_ctx);
    }

    if (!output_dupl_) {
        ComPtr<IDXGIDevice> dxgi_dev;
        if (FAILED(d3d_device_->QueryInterface(
                __uuidof(IDXGIDevice),
                reinterpret_cast<void**>(dxgi_dev.ReleaseAndGetAddressOf())))) {
            dxgi_permanently_unsupported_ = true;
            return false;
        }
        ComPtr<IDXGIAdapter> adapter;
        if (FAILED(dxgi_dev->GetAdapter(adapter.ReleaseAndGetAddressOf()))) {
            dxgi_permanently_unsupported_ = true;
            return false;
        }
        ComPtr<IDXGIOutput> output;
        if (FAILED(adapter->EnumOutputs(0, output.ReleaseAndGetAddressOf()))) {
            dxgi_permanently_unsupported_ = true;
            return false;
        }
        ComPtr<IDXGIOutput1> output1;
        if (FAILED(output->QueryInterface(
                __uuidof(IDXGIOutput1),
                reinterpret_cast<void**>(output1.ReleaseAndGetAddressOf())))) {
            dxgi_permanently_unsupported_ = true;
            return false;
        }

        DXGI_OUTPUT_DESC out_desc{};
        if (FAILED(output->GetDesc(&out_desc))) {
            return false;
        }
        const int32_t out_w = out_desc.DesktopCoordinates.right - out_desc.DesktopCoordinates.left;
        const int32_t out_h = out_desc.DesktopCoordinates.bottom - out_desc.DesktopCoordinates.top;
        if (out_w != width || out_h != height) {
            // Rotated or mismatched output dimensions; fall back cleanly to GDI virtual screen
            return false;
        }

        IDXGIOutputDuplication* raw_dupl = nullptr;
        const HRESULT dup_hr = output1->DuplicateOutput(d3d_device_.Get(), &raw_dupl);
        if (FAILED(dup_hr) || raw_dupl == nullptr) {
            if (dup_hr == DXGI_ERROR_UNSUPPORTED) {
                dxgi_permanently_unsupported_ = true;
            }
            return false;
        }
        output_dupl_.Attach(raw_dupl);
        has_cached_dxgi_frame_ = false;
    }

    if (!staging_tex_ || staging_w_ != width || staging_h_ != height) {
        staging_tex_.Reset();
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(width);
        desc.Height = static_cast<UINT>(height);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        ID3D11Texture2D* raw_staging = nullptr;
        if (FAILED(d3d_device_->CreateTexture2D(&desc, nullptr, &raw_staging)) || raw_staging == nullptr) {
            return false;
        }
        staging_tex_.Attach(raw_staging);
        staging_w_ = width;
        staging_h_ = height;
        has_cached_dxgi_frame_ = false;
    }

    return true;
}

void DesktopSnapshot::ResetDxgiDuplicator() noexcept {
    if (staging_mapped_ && d3d_context_ && staging_tex_) {
        d3d_context_->Unmap(staging_tex_.Get(), 0);
        staging_mapped_ = false;
    }
    output_dupl_.Reset();
    has_cached_dxgi_frame_ = false;
}

bool DesktopSnapshot::TryCaptureViaDxgi(const PhysicalRect& bounds) noexcept {
    if (!EnsureDxgiInitialized(bounds.width, bounds.height)) {
        return false;
    }

    if (staging_mapped_) {
        d3d_context_->Unmap(staging_tex_.Get(), 0);
        staging_mapped_ = false;
    }

    // Poll DXGI for a real desktop image frame (ignoring cursor-only frames where LastPresentTime == 0).
    bool got_fresh_image = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const UINT timeout_ms = (has_cached_dxgi_frame_ || attempt > 0) ? 0u : 12u;
        IDXGIResource* raw_res = nullptr;
        DXGI_OUTDUPL_FRAME_INFO frame_info{};
        const HRESULT hr = output_dupl_->AcquireNextFrame(timeout_ms, &frame_info, &raw_res);

        if (SUCCEEDED(hr)) {
            ComPtr<IDXGIResource> res;
            res.Attach(raw_res);
            // MSDN: LastPresentTime == 0 means only mouse pointer metadata changed; desktop texture is invalid!
            if (frame_info.LastPresentTime.QuadPart != 0 && res) {
                ComPtr<ID3D11Texture2D> gpu_frame;
                const HRESULT qi_hr = res->QueryInterface(
                    __uuidof(ID3D11Texture2D),
                    reinterpret_cast<void**>(gpu_frame.ReleaseAndGetAddressOf()));
                if (SUCCEEDED(qi_hr) && gpu_frame) {
                    d3d_context_->CopyResource(staging_tex_.Get(), gpu_frame.Get());
                    has_cached_dxgi_frame_ = true;
                    got_fresh_image = true;
                }
            }
            output_dupl_->ReleaseFrame();
            if (got_fresh_image) {
                break;
            }
            continue;
        }

        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            break;
        }

        // Access lost (display switch / UAC): reset duplicator & use GDI fallback
        ResetDxgiDuplicator();
        return false;
    }

    if (!has_cached_dxgi_frame_) {
        // Static idle desktop before first DXGI present: fall back cleanly to GDI BitBlt(SRCCOPY)
        return false;
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(d3d_context_->Map(staging_tex_.Get(), 0, D3D11_MAP_READ, 0, &mapped)) ||
        mapped.pData == nullptr) {
        return false;
    }

    const auto* mapped_bytes = static_cast<const uint8_t*>(mapped.pData);
    const uint32_t mapped_pitch = static_cast<uint32_t>(mapped.RowPitch);
    if (!HasNonBlackDesktopContent(mapped_bytes, bounds.width, bounds.height, mapped_pitch)) {
        d3d_context_->Unmap(staging_tex_.Get(), 0);
        has_cached_dxgi_frame_ = false;
        return false;
    }

    staging_mapped_ = true;
    virtual_bounds_ = bounds;
    pixels_ = mapped_bytes;
    pitch_bytes_ = mapped_pitch;
    return true;
}

Status DesktopSnapshot::CaptureViaGdiFallback(const PhysicalRect& bounds) noexcept {
    ScopedWindowDc screen_dc(nullptr);
    if (!screen_dc.IsValid()) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("Snapshot", "GetDC(nullptr)", err);
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to acquire screen DC", err);
    }

    if (!dib_bitmap_.IsValid() ||
        virtual_bounds_.width != bounds.width ||
        virtual_bounds_.height != bounds.height) {
        dib_bitmap_.Reset();
        mem_dc_.Reset();
        dib_pixels_ = nullptr;

        mem_dc_.Reset(::CreateCompatibleDC(screen_dc.Get()));
        if (!mem_dc_.IsValid()) {
            return Status::Error(ErrorCode::kSystemApiFailure, "CreateCompatibleDC failed", ::GetLastError());
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = bounds.width;
        bmi.bmiHeader.biHeight = -bounds.height;  // Top-down BGRA32
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* raw_bits = nullptr;
        HBITMAP hbmp = ::CreateDIBSection(screen_dc.Get(), &bmi, DIB_RGB_COLORS, &raw_bits, nullptr, 0);
        if (hbmp == nullptr || raw_bits == nullptr) {
            mem_dc_.Reset();
            return Status::Error(ErrorCode::kSystemApiFailure, "CreateDIBSection failed", ::GetLastError());
        }
        dib_bitmap_.Reset(hbmp);
        dib_pixels_ = static_cast<uint8_t*>(raw_bits);
    }

    HGDIOBJ prev_obj = ::SelectObject(mem_dc_.Get(), dib_bitmap_.Get());
    // Plain SRCCOPY avoids legacy CAPTUREBLT DWM cursor-hide stall on Windows 10/11
    const BOOL blt_ok = ::BitBlt(
        mem_dc_.Get(),
        0,
        0,
        bounds.width,
        bounds.height,
        screen_dc.Get(),
        bounds.x,
        bounds.y,
        SRCCOPY);
    ::SelectObject(mem_dc_.Get(), prev_obj);

    if (!blt_ok) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("Snapshot", "BitBlt(SRCCOPY)", err);
        return Status::Error(ErrorCode::kSystemApiFailure, "GDI BitBlt capture failed", err);
    }

    ::GdiFlush();
    virtual_bounds_ = bounds;
    pixels_ = dib_pixels_;
    pitch_bytes_ = static_cast<uint32_t>(bounds.width) * 4u;
    return Status::Ok();
}

Status DesktopSnapshot::CaptureVirtualDesktop(
    const PhysicalRect& virtual_bounds,
    size_t monitor_count) noexcept {
    if (virtual_bounds.IsEmpty()) {
        return Status::Error(ErrorCode::kInvalidArgument, "Empty virtual desktop bounds");
    }

    EndSession();

    // Primary fast-path: single-monitor DXGI Desktop Duplication (~4 ms vs ~40 ms GDI)
    if (monitor_count <= 1 && virtual_bounds.x == 0 && virtual_bounds.y == 0) {
        if (TryCaptureViaDxgi(virtual_bounds)) {
            return Status::Ok();
        }
    }

    return CaptureViaGdiFallback(virtual_bounds);
}

void DesktopSnapshot::EndSession() noexcept {
    if (staging_mapped_ && d3d_context_ && staging_tex_) {
        d3d_context_->Unmap(staging_tex_.Get(), 0);
        staging_mapped_ = false;
    }
    dib_bitmap_.Reset();
    mem_dc_.Reset();
    dib_pixels_ = nullptr;
    pixels_ = nullptr;
    pitch_bytes_ = 0;
    virtual_bounds_ = PhysicalRect{};
}

void DesktopSnapshot::Shutdown() noexcept {
    EndSession();
    staging_tex_.Reset();
    output_dupl_.Reset();
    d3d_context_.Reset();
    d3d_device_.Reset();
    staging_w_ = 0;
    staging_h_ = 0;
    has_cached_dxgi_frame_ = false;
}

RgbColor DesktopSnapshot::SamplePixel(PhysicalPoint screen_pt) const noexcept {
    if (!IsValid()) {
        return RgbColor{0, 0, 0};
    }
    const int32_t local_x = std::clamp(
        screen_pt.x - virtual_bounds_.x,
        0,
        virtual_bounds_.width - 1);
    const int32_t local_y = std::clamp(
        screen_pt.y - virtual_bounds_.y,
        0,
        virtual_bounds_.height - 1);

    const uint8_t* row = pixels_ + static_cast<size_t>(local_y) * pitch_bytes_;
    const uint8_t* bgra = row + static_cast<size_t>(local_x) * 4u;
    return RgbColor{bgra[2], bgra[1], bgra[0]};
}

bool DesktopSnapshot::CopyBgraSubrect(
    const uint8_t* src_pixels,
    uint32_t src_pitch_bytes,
    const PhysicalRect& src_bounds,
    const PhysicalRect& region,
    std::vector<uint8_t>* out_bgra) {
    if (src_pixels == nullptr || out_bgra == nullptr ||
        src_bounds.IsEmpty() || region.IsEmpty()) {
        return false;
    }
    if (static_cast<size_t>(src_pitch_bytes) < static_cast<size_t>(src_bounds.width) * 4u) {
        return false;
    }
    if (region.Left() < src_bounds.Left() ||
        region.Top() < src_bounds.Top() ||
        region.Right() > src_bounds.Right() ||
        region.Bottom() > src_bounds.Bottom()) {
        return false;
    }

    const int32_t local_x = region.x - src_bounds.x;
    const int32_t local_y = region.y - src_bounds.y;
    const size_t row_bytes = static_cast<size_t>(region.width) * 4u;
    const size_t total_bytes = row_bytes * static_cast<size_t>(region.height);

    out_bgra->resize(total_bytes);
    for (int32_t y = 0; y < region.height; ++y) {
        const uint8_t* src_row = src_pixels +
                                 static_cast<size_t>(local_y + y) * static_cast<size_t>(src_pitch_bytes) +
                                 static_cast<size_t>(local_x) * 4u;
        uint8_t* dst_row = out_bgra->data() + static_cast<size_t>(y) * row_bytes;
        std::memcpy(dst_row, src_row, row_bytes);
        for (int32_t x = 0; x < region.width; ++x) {
            dst_row[static_cast<size_t>(x) * 4u + 3u] = 255u;
        }
    }
    return true;
}

bool DesktopSnapshot::CropBgra(
    const PhysicalRect& region,
    std::vector<uint8_t>* out_bgra) const {
    if (!IsValid()) {
        return false;
    }
    return CopyBgraSubrect(pixels_, pitch_bytes_, virtual_bounds_, region, out_bgra);
}

}  // namespace livepin
