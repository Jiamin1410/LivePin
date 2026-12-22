#include "livepin/sticky/sticky_clipboard.h"

#include <wincodec.h>

#include <cstring>
#include <string>
#include <vector>

#include "livepin/core/utf8.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {
namespace {

bool OpenClipboardWithRetry(HWND owner) noexcept {
    for (int i = 0; i < 10; ++i) {
        if (::OpenClipboard(owner)) {
            return true;
        }
        ::Sleep(10);
    }
    return false;
}

bool PutClipboardBytes(UINT format, const void* data, size_t size) noexcept {
    if (format == 0 || data == nullptr || size == 0) return false;
    HGLOBAL hmem = ::GlobalAlloc(GMEM_MOVEABLE, size);
    if (hmem == nullptr) return false;
    void* dst = ::GlobalLock(hmem);
    if (dst == nullptr) {
        ::GlobalFree(hmem);
        return false;
    }
    std::memcpy(dst, data, size);
    ::GlobalUnlock(hmem);
    if (::SetClipboardData(format, hmem) == nullptr) {
        ::GlobalFree(hmem);
        return false;
    }
    return true;
}

}  // namespace

Status WriteStickyImageToClipboard(
    HWND owner_hwnd,
    const uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes) noexcept {
    if (bgra == nullptr || width <= 0 || height <= 0 || stride_bytes < width * 4) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid sticky image for clipboard");
    }

    const size_t row_bytes = static_cast<size_t>(width) * 4u;
    const size_t pixel_bytes = row_bytes * static_cast<size_t>(height);
    const size_t total = sizeof(BITMAPINFOHEADER) + pixel_bytes;

    std::vector<uint8_t> dib(total, 0);
    BITMAPINFOHEADER hdr{};
    hdr.biSize = sizeof(BITMAPINFOHEADER);
    hdr.biWidth = width;
    hdr.biHeight = height;  // bottom-up DIB for maximum compatibility across WeChat/Feishu/Office
    hdr.biPlanes = 1;
    hdr.biBitCount = 32;
    hdr.biCompression = BI_RGB;
    hdr.biSizeImage = static_cast<DWORD>(pixel_bytes);
    std::memcpy(dib.data(), &hdr, sizeof(hdr));

    uint8_t* dst = dib.data() + sizeof(hdr);
    for (int32_t y = 0; y < height; ++y) {
        const uint8_t* src_row = bgra + static_cast<size_t>(height - 1 - y) * static_cast<size_t>(stride_bytes);
        uint8_t* dst_row = dst + static_cast<size_t>(y) * row_bytes;
        std::memcpy(dst_row, src_row, row_bytes);
        for (int32_t x = 0; x < width; ++x) {
            dst_row[x * 4 + 3] = 255u;
        }
    }

    if (!OpenClipboardWithRetry(owner_hwnd)) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to open clipboard", ::GetLastError());
    }
    ::EmptyClipboard();
    const bool ok = PutClipboardBytes(CF_DIB, dib.data(), dib.size());
    ::CloseClipboard();
    return ok ? Status::Ok() : Status::Error(ErrorCode::kSystemApiFailure, "Failed to write CF_DIB");
}

Status SaveBgraImageToPngFile(
    const std::wstring& file_path,
    const uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes) noexcept {
    if (file_path.empty() || bgra == nullptr || width <= 0 || height <= 0 || stride_bytes < width * 4) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid arguments for PNG export");
    }

    const HRESULT co_hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool need_uninit = SUCCEEDED(co_hr);

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = ::CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IWICImagingFactory,
        reinterpret_cast<void**>(factory.ReleaseAndGetAddressOf()));
    if (FAILED(hr) || !factory) {
        if (need_uninit) ::CoUninitialize();
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to initialize WIC factory", static_cast<uint32_t>(hr));
    }

    ComPtr<IWICStream> stream;
    hr = factory->CreateStream(stream.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) {
        hr = stream->InitializeFromFilename(file_path.c_str(), GENERIC_WRITE);
    }

    ComPtr<IWICBitmapEncoder> encoder;
    if (SUCCEEDED(hr)) {
        hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.ReleaseAndGetAddressOf());
    }
    if (SUCCEEDED(hr)) {
        hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    }

    ComPtr<IWICBitmapFrameEncode> frame;
    if (SUCCEEDED(hr)) {
        hr = encoder->CreateNewFrame(frame.ReleaseAndGetAddressOf(), nullptr);
    }
    if (SUCCEEDED(hr)) {
        hr = frame->Initialize(nullptr);
    }
    if (SUCCEEDED(hr)) {
        hr = frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height));
    }
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGR;
    if (SUCCEEDED(hr)) {
        hr = frame->SetPixelFormat(&fmt);
    }
    if (SUCCEEDED(hr)) {
        const UINT buf_size = static_cast<UINT>(stride_bytes) * static_cast<UINT>(height);
        hr = frame->WritePixels(
            static_cast<UINT>(height),
            static_cast<UINT>(stride_bytes),
            buf_size,
            const_cast<BYTE*>(bgra));
    }
    if (SUCCEEDED(hr)) {
        hr = frame->Commit();
    }
    if (SUCCEEDED(hr)) {
        hr = encoder->Commit();
    }

    frame.Reset();
    encoder.Reset();
    stream.Reset();
    factory.Reset();
    if (need_uninit) {
        ::CoUninitialize();
    }

    if (FAILED(hr)) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to encode PNG file", static_cast<uint32_t>(hr));
    }
    return Status::Ok();
}

Status WriteStickyTextToClipboard(HWND owner_hwnd, std::string_view utf8_text) noexcept {
    const std::wstring wide = Utf8ToWideLossy(utf8_text);
    if (!OpenClipboardWithRetry(owner_hwnd)) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to open clipboard", ::GetLastError());
    }
    ::EmptyClipboard();
    const bool ok = PutClipboardBytes(CF_UNICODETEXT, wide.c_str(), (wide.size() + 1u) * sizeof(wchar_t));
    ::CloseClipboard();
    return ok ? Status::Ok() : Status::Error(ErrorCode::kSystemApiFailure, "Failed to write CF_UNICODETEXT");
}

}  // namespace livepin
