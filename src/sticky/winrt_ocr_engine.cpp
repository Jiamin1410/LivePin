#include "livepin/sticky/ocr_engine.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>

#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {
namespace {

using HSTRING_HANDLE = void*;

struct WinRtRect {
    float x;
    float y;
    float width;
    float height;
};

// Explicit COM vtable invocation (immune to GCC -Os/-O2 -fdevirtualize on abstract ABI structs).
template <typename Fn, typename... Args>
inline HRESULT CallVtbl(void* obj, size_t slot, Args... args) noexcept {
    void** vtbl = *reinterpret_cast<void***>(obj);
    return reinterpret_cast<Fn>(vtbl[slot])(obj, args...);
}

inline HRESULT ComQueryInterface(IUnknown* obj, REFIID iid, void** out) noexcept {
    using Fn = HRESULT(STDMETHODCALLTYPE*)(void*, REFIID, void**);
    return CallVtbl<Fn>(obj, 0, iid, out);
}

constexpr GUID kIidIBufferFactory = {0x71AF914D, 0xC10F, 0x484B, {0xBC, 0x50, 0x14, 0xBC, 0x62, 0x3B, 0x3A, 0x27}};
constexpr GUID kIidIBuffer = {0x905A0FE0, 0xBC53, 0x11DF, {0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA}};
constexpr GUID kIidIBufferByteAccess = {0x905A0FEF, 0xBC53, 0x11DF, {0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA}};
constexpr GUID kIidISoftwareBitmapStatics = {0xDF0385DB, 0x672F, 0x4A9D, {0x80, 0x6E, 0xC2, 0x44, 0x2F, 0x34, 0x3E, 0x86}};
constexpr GUID kIidIOcrEngineStatics = {0x5BFFA85A, 0x3384, 0x3540, {0x99, 0x40, 0x69, 0x91, 0x20, 0xD4, 0x28, 0xA8}};
constexpr GUID kIidIOcrEngine = {0x5A14BC41, 0x5B76, 0x3140, {0xB6, 0x80, 0x88, 0x25, 0x56, 0x26, 0x83, 0xAC}};
constexpr GUID kIidIAsyncInfo = {0x00000036, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
constexpr GUID kIidIOcrResult = {0x9BD235B2, 0x175B, 0x3D6A, {0x92, 0xE2, 0x38, 0x8C, 0x20, 0x6E, 0x2F, 0x63}};
constexpr GUID kIidIOcrLine = {0x0043A16F, 0xE31F, 0x3A24, {0x89, 0x9C, 0xD4, 0x44, 0xBD, 0x08, 0x81, 0x24}};
constexpr GUID kIidIOcrWord = {0x3C2A477A, 0x5CD9, 0x3525, {0xBA, 0x2A, 0x23, 0xD1, 0xE0, 0xA6, 0x8A, 0x1D}};
constexpr GUID kIidIClosable = {0x30D5A829, 0x7FA4, 0x4026, {0x83, 0xBB, 0xD7, 0x5B, 0xAE, 0x4E, 0xA9, 0x9E}};

using RoInitFn = HRESULT(WINAPI*)(int);
using RoUninitFn = void(WINAPI*)();
using RoGetFactoryFn = HRESULT(WINAPI*)(HSTRING_HANDLE, REFIID, void**);
using WinCreateStrFn = HRESULT(WINAPI*)(const wchar_t*, UINT32, HSTRING_HANDLE*);
using WinDeleteStrFn = HRESULT(WINAPI*)(HSTRING_HANDLE);
using WinGetBufFn = const wchar_t*(WINAPI*)(HSTRING_HANDLE, UINT32*);

class WinRtOcrEngine final : public IOcrEngine {
public:
    WinRtOcrEngine() = default;
    ~WinRtOcrEngine() noexcept override {
        ocr_engine_.Reset();
        sb_statics_.Reset();
        buf_factory_.Reset();
    }

    bool Initialize() noexcept {
        combase_.Reset(::LoadLibraryW(L"combase.dll"));
        if (!combase_.IsValid()) return false;

        ro_init_ = LoadSym<RoInitFn>("RoInitialize");
        ro_uninit_ = LoadSym<RoUninitFn>("RoUninitialize");
        ro_get_factory_ = LoadSym<RoGetFactoryFn>("RoGetActivationFactory");
        create_str_ = LoadSym<WinCreateStrFn>("WindowsCreateString");
        delete_str_ = LoadSym<WinDeleteStrFn>("WindowsDeleteString");
        get_buf_ = LoadSym<WinGetBufFn>("WindowsGetStringRawBuffer");
        if (!ro_init_ || !ro_uninit_ || !ro_get_factory_ || !create_str_ || !delete_str_ || !get_buf_) {
            return false;
        }

        const HRESULT hr_init = ro_init_(1);  // RO_INIT_MULTITHREADED
        const bool need_uninit = SUCCEEDED(hr_init);

        ComPtr<IUnknown> ocr_statics;
        if (FAILED(GetFactory(L"Windows.Media.Ocr.OcrEngine", kIidIOcrEngineStatics,
                              reinterpret_cast<void**>(ocr_statics.ReleaseAndGetAddressOf())))) {
            if (need_uninit) ro_uninit_();
            return false;
        }

        // IOcrEngineStatics::TryCreateFromUserProfileLanguages -> slot 10
        using TryCreateUserFn = HRESULT(STDMETHODCALLTYPE*)(void*, IUnknown**);
        ComPtr<IUnknown> raw_engine;
        if (FAILED(CallVtbl<TryCreateUserFn>(ocr_statics.Get(), 10, raw_engine.ReleaseAndGetAddressOf())) || !raw_engine) {
            if (need_uninit) ro_uninit_();
            return false;
        }
        if (FAILED(ComQueryInterface(raw_engine.Get(), kIidIOcrEngine,
                                     reinterpret_cast<void**>(ocr_engine_.ReleaseAndGetAddressOf())))) {
            if (need_uninit) ro_uninit_();
            return false;
        }
        if (FAILED(GetFactory(L"Windows.Storage.Streams.Buffer", kIidIBufferFactory,
                              reinterpret_cast<void**>(buf_factory_.ReleaseAndGetAddressOf()))) ||
            FAILED(GetFactory(L"Windows.Graphics.Imaging.SoftwareBitmap", kIidISoftwareBitmapStatics,
                              reinterpret_cast<void**>(sb_statics_.ReleaseAndGetAddressOf())))) {
            ocr_engine_.Reset();
            if (need_uninit) ro_uninit_();
            return false;
        }
        return true;
    }

    const char* Name() const noexcept override { return "Windows Offline OCR"; }

    Result<OcrDocument> Recognize(
        const uint8_t* bgra,
        int32_t width,
        int32_t height,
        int32_t stride_bytes) override {
        if (!ocr_engine_ || !buf_factory_ || !sb_statics_ || bgra == nullptr || width <= 0 || height <= 0) {
            return Result<OcrDocument>::Err(ErrorCode::kInvalidArgument, "Invalid WinRT OCR input");
        }

        const HRESULT hr_th = ro_init_(1);
        struct ThreadUninit {
            RoUninitFn fn;
            bool active;
            ~ThreadUninit() noexcept { if (active && fn) fn(); }
        } uninit_guard{ro_uninit_, SUCCEEDED(hr_th)};

        LARGE_INTEGER freq{}, t0{}, t1{};
        ::QueryPerformanceFrequency(&freq);
        ::QueryPerformanceCounter(&t0);

        const uint32_t byte_count = static_cast<uint32_t>(width) * static_cast<uint32_t>(height) * 4u;

        // IBufferFactory::Create -> slot 6
        using BufCreateFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT32, IUnknown**);
        ComPtr<IUnknown> raw_buf;
        HRESULT hr = CallVtbl<BufCreateFn>(buf_factory_.Get(), 6, byte_count, raw_buf.ReleaseAndGetAddressOf());
        if (FAILED(hr) || !raw_buf) {
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "WinRT Buffer::Create failed", static_cast<uint32_t>(hr));
        }

        ComPtr<IUnknown> ibuf, byte_access;
        if (FAILED(ComQueryInterface(raw_buf.Get(), kIidIBuffer, reinterpret_cast<void**>(ibuf.ReleaseAndGetAddressOf()))) ||
            FAILED(ComQueryInterface(raw_buf.Get(), kIidIBufferByteAccess, reinterpret_cast<void**>(byte_access.ReleaseAndGetAddressOf())))) {
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "Failed to access WinRT IBuffer bytes");
        }

        // IBufferByteAccess::Buffer -> slot 3 (inherits IUnknown directly)
        using GetBytesFn = HRESULT(STDMETHODCALLTYPE*)(void*, BYTE**);
        BYTE* dst = nullptr;
        if (FAILED(CallVtbl<GetBytesFn>(byte_access.Get(), 3, &dst)) || dst == nullptr) {
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "IBufferByteAccess::Buffer failed");
        }
        const size_t row_bytes = static_cast<size_t>(width) * 4u;
        for (int32_t y = 0; y < height; ++y) {
            const uint8_t* src_row = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride_bytes);
            uint8_t* dst_row = dst + static_cast<size_t>(y) * row_bytes;
            std::memcpy(dst_row, src_row, row_bytes);
            for (int32_t x = 0; x < width; ++x) dst_row[x * 4 + 3] = 255u;
        }
        // IBuffer::put_Length -> slot 8
        using PutLenFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT32);
        CallVtbl<PutLenFn>(ibuf.Get(), 8, byte_count);

        // ISoftwareBitmapStatics::CreateCopyWithAlphaFromBuffer -> slot 10 (Bgra8=87, Premultiplied=0)
        using CreateCopyAlphaFn = HRESULT(STDMETHODCALLTYPE*)(void*, IUnknown*, INT32, INT32, INT32, INT32, IUnknown**);
        ComPtr<IUnknown> software_bmp;
        hr = CallVtbl<CreateCopyAlphaFn>(sb_statics_.Get(), 10, ibuf.Get(), 87, width, height, 0,
                                         software_bmp.ReleaseAndGetAddressOf());
        if (FAILED(hr) || !software_bmp) {
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "SoftwareBitmap creation failed", static_cast<uint32_t>(hr));
        }

        struct ClosableGuard {
            IUnknown* obj;
            ~ClosableGuard() noexcept {
                if (!obj) return;
                ComPtr<IUnknown> c;
                if (SUCCEEDED(ComQueryInterface(obj, kIidIClosable, reinterpret_cast<void**>(c.ReleaseAndGetAddressOf()))) && c) {
                    using CloseFn = HRESULT(STDMETHODCALLTYPE*)(void*);
                    CallVtbl<CloseFn>(c.Get(), 6);
                }
            }
        } bmp_close{software_bmp.Get()};

        // IOcrEngine::RecognizeAsync -> slot 6
        using RecAsyncFn = HRESULT(STDMETHODCALLTYPE*)(void*, IUnknown*, IUnknown**);
        ComPtr<IUnknown> async_raw;
        hr = CallVtbl<RecAsyncFn>(ocr_engine_.Get(), 6, software_bmp.Get(), async_raw.ReleaseAndGetAddressOf());
        if (FAILED(hr) || !async_raw) {
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "OcrEngine::RecognizeAsync failed", static_cast<uint32_t>(hr));
        }

        ComPtr<IUnknown> async_info;
        if (FAILED(ComQueryInterface(async_raw.Get(), kIidIAsyncInfo,
                                     reinterpret_cast<void**>(async_info.ReleaseAndGetAddressOf())))) {
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "QueryInterface(IAsyncInfo) failed");
        }
        using GetStatusFn = HRESULT(STDMETHODCALLTYPE*)(void*, INT32*);
        using GetErrFn = HRESULT(STDMETHODCALLTYPE*)(void*, HRESULT*);
        using AsyncCloseFn = HRESULT(STDMETHODCALLTYPE*)(void*);
        INT32 status = 0;
        for (int wait_i = 0; wait_i < 2500; ++wait_i) {
            CallVtbl<GetStatusFn>(async_info.Get(), 7, &status);
            if (status != 0) break;
            ::Sleep(2);
        }
        if (status != 1) {
            HRESULT err_hr = E_FAIL;
            CallVtbl<GetErrFn>(async_info.Get(), 8, &err_hr);
            CallVtbl<AsyncCloseFn>(async_info.Get(), 10);
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "WinRT OCR async operation failed", static_cast<uint32_t>(err_hr));
        }

        // IAsyncOperation<OcrResult>::GetResults -> slot 8
        using GetResFn = HRESULT(STDMETHODCALLTYPE*)(void*, IUnknown**);
        ComPtr<IUnknown> res_raw;
        hr = CallVtbl<GetResFn>(async_raw.Get(), 8, res_raw.ReleaseAndGetAddressOf());
        CallVtbl<AsyncCloseFn>(async_info.Get(), 10);
        if (FAILED(hr) || !res_raw) {
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "OcrResult GetResults failed", static_cast<uint32_t>(hr));
        }

        ComPtr<IUnknown> ocr_res;
        if (FAILED(ComQueryInterface(res_raw.Get(), kIidIOcrResult,
                                     reinterpret_cast<void**>(ocr_res.ReleaseAndGetAddressOf())))) {
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "QueryInterface(IOcrResult) failed");
        }

        OcrDocument doc{};
        doc.image_width = width;
        doc.image_height = height;
        doc.engine_name = Name();

        using GetObjFn = HRESULT(STDMETHODCALLTYPE*)(void*, IUnknown**);
        using GetAtFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT32, IUnknown**);
        using GetSizeFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT32*);
        using GetHStrFn = HRESULT(STDMETHODCALLTYPE*)(void*, HSTRING_HANDLE*);
        using GetRectFn = HRESULT(STDMETHODCALLTYPE*)(void*, WinRtRect*);

        // IOcrResult::get_Lines -> slot 6
        ComPtr<IUnknown> lines_view;
        if (SUCCEEDED(CallVtbl<GetObjFn>(ocr_res.Get(), 6, lines_view.ReleaseAndGetAddressOf())) && lines_view) {
            UINT32 line_count = 0;
            CallVtbl<GetSizeFn>(lines_view.Get(), 7, &line_count);
            for (UINT32 li = 0; li < line_count; ++li) {
                ComPtr<IUnknown> item, line_abi;
                if (FAILED(CallVtbl<GetAtFn>(lines_view.Get(), 6, li, item.ReleaseAndGetAddressOf())) || !item) continue;
                if (FAILED(ComQueryInterface(item.Get(), kIidIOcrLine, reinterpret_cast<void**>(line_abi.ReleaseAndGetAddressOf())))) continue;

                OcrLine line{};
                HSTRING_HANDLE htext = nullptr;
                // IOcrLine::get_Text -> slot 7
                if (SUCCEEDED(CallVtbl<GetHStrFn>(line_abi.Get(), 7, &htext)) && htext != nullptr) {
                    line.text = HStringToUtf8(htext);
                    delete_str_(htext);
                }

                // IOcrLine::get_Words -> slot 6
                ComPtr<IUnknown> words_view;
                if (SUCCEEDED(CallVtbl<GetObjFn>(line_abi.Get(), 6, words_view.ReleaseAndGetAddressOf())) && words_view) {
                    UINT32 word_count = 0;
                    CallVtbl<GetSizeFn>(words_view.Get(), 7, &word_count);
                    for (UINT32 wi = 0; wi < word_count; ++wi) {
                        ComPtr<IUnknown> witem, word_abi;
                        if (FAILED(CallVtbl<GetAtFn>(words_view.Get(), 6, wi, witem.ReleaseAndGetAddressOf())) || !witem) continue;
                        if (FAILED(ComQueryInterface(witem.Get(), kIidIOcrWord, reinterpret_cast<void**>(word_abi.ReleaseAndGetAddressOf())))) continue;

                        OcrWord word{};
                        HSTRING_HANDLE hw = nullptr;
                        // IOcrWord::get_Text -> slot 7, get_BoundingRect -> slot 6
                        if (SUCCEEDED(CallVtbl<GetHStrFn>(word_abi.Get(), 7, &hw)) && hw != nullptr) {
                            word.text = HStringToUtf8(hw);
                            delete_str_(hw);
                        }
                        WinRtRect r{};
                        if (SUCCEEDED(CallVtbl<GetRectFn>(word_abi.Get(), 6, &r))) {
                            word.bounds = PhysicalRect{
                                static_cast<int32_t>(std::floor(r.x)),
                                static_cast<int32_t>(std::floor(r.y)),
                                std::max<int32_t>(1, static_cast<int32_t>(std::ceil(r.width))),
                                std::max<int32_t>(1, static_cast<int32_t>(std::ceil(r.height)))};
                            line.bounds = line.bounds.IsEmpty() ? word.bounds : UnionRects(line.bounds, word.bounds);
                        }
                        if (!word.text.empty()) line.words.push_back(std::move(word));
                    }
                }
                if (!line.text.empty() && !line.bounds.IsEmpty()) {
                    doc.lines.push_back(std::move(line));
                }
            }
        }

        NormalizeOcrDocument(doc);
        ::QueryPerformanceCounter(&t1);
        doc.elapsed_ms = (freq.QuadPart > 0) ? (static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart)) : 0.0;
        return Result<OcrDocument>::Ok(std::move(doc));
    }

private:
    template <typename T>
    T LoadSym(const char* name) const noexcept {
        return reinterpret_cast<T>(reinterpret_cast<void*>(::GetProcAddress(combase_.Get(), name)));
    }

    HRESULT GetFactory(const wchar_t* class_name, REFIID iid, void** out) const noexcept {
        HSTRING_HANDLE hstr = nullptr;
        HRESULT hr = create_str_(class_name, static_cast<UINT32>(std::wcslen(class_name)), &hstr);
        if (FAILED(hr)) return hr;
        hr = ro_get_factory_(hstr, iid, out);
        delete_str_(hstr);
        return hr;
    }

    std::string HStringToUtf8(HSTRING_HANDLE hstr) const {
        UINT32 len = 0;
        const wchar_t* raw = get_buf_(hstr, &len);
        if (raw == nullptr || len == 0) return {};
        return WideToUtf8Lossy(std::wstring_view(raw, len));
    }

    UniqueModule combase_;
    RoInitFn ro_init_ = nullptr;
    RoUninitFn ro_uninit_ = nullptr;
    RoGetFactoryFn ro_get_factory_ = nullptr;
    WinCreateStrFn create_str_ = nullptr;
    WinDeleteStrFn delete_str_ = nullptr;
    WinGetBufFn get_buf_ = nullptr;

    ComPtr<IUnknown> ocr_engine_;
    ComPtr<IUnknown> buf_factory_;
    ComPtr<IUnknown> sb_statics_;
};

}  // namespace

std::unique_ptr<IOcrEngine> TryCreateWinRtOcrEngine() {
    auto engine = std::make_unique<WinRtOcrEngine>();
    if (engine->Initialize()) {
        return engine;
    }
    return nullptr;
}

}  // namespace livepin
