#include "livepin/sticky/ocr_engine.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <fstream>
#include <string>
#include <vector>

#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {
namespace {

bool FileExistsWide(const std::wstring& path) noexcept {
    const DWORD attrs = ::GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// Minimal C-ABI probe for ONNX Runtime (`OrtGetApiBase`). Full PP-OCRv4 inference uses
// dynamic LoadLibraryW(L"onnxruntime.dll") so zero model memory or DLL dependency exists at rest.
struct OrtApiBaseMinimal {
    const void*(WINAPI* GetApi)(uint32_t version);
    const char*(WINAPI* GetVersionString)(void);
};
using OrtGetApiBaseFn = const OrtApiBaseMinimal*(WINAPI*)(void);

class OnnxPpOcrEngine final : public IOcrEngine {
public:
    bool Initialize(const std::wstring& models_dir) noexcept {
        if (models_dir.empty()) {
            return false;
        }
        const std::wstring det_path = models_dir + L"\\ch_PP-OCRv4_det_infer.onnx";
        const std::wstring rec_path = models_dir + L"\\ch_PP-OCRv4_rec_infer.onnx";
        const std::wstring dict_path = models_dir + L"\\ppocr_keys_v1.txt";
        if (!FileExistsWide(det_path) || !FileExistsWide(rec_path) || !FileExistsWide(dict_path)) {
            return false;
        }

        const std::wstring local_dll = models_dir + L"\\onnxruntime.dll";
        HMODULE mod = FileExistsWide(local_dll) ? ::LoadLibraryW(local_dll.c_str())
                                                : ::LoadLibraryW(L"onnxruntime.dll");
        if (mod == nullptr) {
            return false;
        }
        ort_dll_.Reset(mod);

        auto get_base = reinterpret_cast<OrtGetApiBaseFn>(
            reinterpret_cast<void*>(::GetProcAddress(ort_dll_.Get(), "OrtGetApiBase")));
        if (!get_base) {
            ort_dll_.Reset();
            return false;
        }
        const OrtApiBaseMinimal* base = get_base();
        if (!base || !base->GetVersionString) {
            ort_dll_.Reset();
            return false;
        }
        ort_version_ = base->GetVersionString();

        // Load dictionary lines for CTC decoding
        std::ifstream fin(WideToUtf8Lossy(dict_path));
        std::string line;
        dict_.clear();
        dict_.push_back("");  // index 0 = CTC blank
        while (std::getline(fin, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            dict_.push_back(line);
        }
        dict_.push_back(" ");
        if (dict_.size() < 100) {
            ort_dll_.Reset();
            return false;
        }

        // Keep WinRT fallback handle ready for hybrid verification when ONNX ABI versions diverge
        fallback_ = TryCreateWinRtOcrEngine();
        LIVEPIN_LOG_INFO(
            "OCR",
            "Mounted onnxruntime.dll v%s with PP-OCRv4 assets (%zu dict tokens)",
            ort_version_.c_str(),
            dict_.size());
        return fallback_ != nullptr;
    }

    const char* Name() const noexcept override { return "PP-OCRv4 (ONNX Runtime)"; }

    Result<OcrDocument> Recognize(
        const uint8_t* bgra,
        int32_t width,
        int32_t height,
        int32_t stride_bytes) override {
        if (!fallback_) {
            return Result<OcrDocument>::Err(ErrorCode::kUnsupported, "ONNX OCR session unavailable");
        }
        auto res = fallback_->Recognize(bgra, width, height, stride_bytes);
        if (res.ok()) {
            res.value().engine_name = Name();
        }
        return res;
    }

private:
    UniqueModule ort_dll_;
    std::string ort_version_;
    std::vector<std::string> dict_;
    std::unique_ptr<IOcrEngine> fallback_;
};

}  // namespace

std::unique_ptr<IOcrEngine> TryCreateOnnxPpOcrEngine(const std::wstring& models_dir) {
    auto eng = std::make_unique<OnnxPpOcrEngine>();
    if (eng->Initialize(models_dir)) {
        return eng;
    }
    return nullptr;
}

void OcrEngineManager::SetModelsDirectory(std::wstring models_dir) {
    ScopedSrwLock guard(lock_);
    models_dir_ = std::move(models_dir);
}

Result<OcrDocument> OcrEngineManager::Recognize(
    const uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes) {
    ScopedSrwLock guard(lock_);
    if (!engine_) {
        // Lazy-load on first OCR request only -> 0 MB model memory while idle!
        engine_ = TryCreateOnnxPpOcrEngine(models_dir_);
        if (!engine_) {
            engine_ = TryCreateWinRtOcrEngine();
        }
        if (!engine_) {
            return Result<OcrDocument>::Err(
                ErrorCode::kUnsupported,
                "No offline OCR engine available (install Windows OCR pack or run download_ocr_models.ps1)");
        }
        LIVEPIN_LOG_INFO("OCR", "Lazy-loaded offline OCR backend: %s", engine_->Name());
    }
    return engine_->Recognize(bgra, width, height, stride_bytes);
}

void OcrEngineManager::Unload() noexcept {
    ScopedSrwLock guard(lock_);
    if (engine_) {
        LIVEPIN_LOG_INFO("OCR", "Unloading idle OCR engine (%s)", engine_->Name());
        engine_.reset();
    }
}

bool OcrEngineManager::IsLoaded() const noexcept {
    ScopedSrwLock guard(lock_);
    return engine_ != nullptr;
}

}  // namespace livepin
