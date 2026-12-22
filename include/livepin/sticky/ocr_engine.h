#ifndef LIVEPIN_STICKY_OCR_ENGINE_H_
#define LIVEPIN_STICKY_OCR_ENGINE_H_

#include <cstdint>
#include <memory>
#include <string>

#include "livepin/core/status.h"
#include "livepin/core/sticky_model.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {

// Abstract offline OCR backend (0 MB model memory before first Recognize call).
class IOcrEngine {
public:
    virtual ~IOcrEngine() = default;
    virtual const char* Name() const noexcept = 0;
    virtual Result<OcrDocument> Recognize(
        const uint8_t* bgra,
        int32_t width,
        int32_t height,
        int32_t stride_bytes) = 0;
};

// Creates dynamic-loaded ONNX Runtime + PP-OCRv4 engine if `onnxruntime.dll` and models exist.
std::unique_ptr<IOcrEngine> TryCreateOnnxPpOcrEngine(const std::wstring& models_dir);

// Creates Windows 10/11 built-in offline WinRT OcrEngine (zh-Hans-CN / en-US, zero extra DLLs).
std::unique_ptr<IOcrEngine> TryCreateWinRtOcrEngine();

// Thread-safe lazy-loading OCR manager shared across all Live Sticky windows.
// Keeps 0 MB loaded until first OCR trigger and releases engine cleanly on Unload().
class OcrEngineManager {
public:
    OcrEngineManager() = default;
    ~OcrEngineManager() noexcept { Unload(); }
    OcrEngineManager(const OcrEngineManager&) = delete;
    OcrEngineManager& operator=(const OcrEngineManager&) = delete;

    void SetModelsDirectory(std::wstring models_dir);
    Result<OcrDocument> Recognize(
        const uint8_t* bgra,
        int32_t width,
        int32_t height,
        int32_t stride_bytes);
    void Unload() noexcept;
    bool IsLoaded() const noexcept;

private:
    mutable SrwLock lock_;
    std::wstring models_dir_;
    std::unique_ptr<IOcrEngine> engine_;
};

}  // namespace livepin

#endif  // LIVEPIN_STICKY_OCR_ENGINE_H_
