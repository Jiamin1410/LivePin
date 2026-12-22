#include "livepin/sticky/ocr_engine.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#if defined(__MINGW32__) || defined(__MINGW64__)
#include <specstrings.h>
#ifndef _stdcall
#define _stdcall __stdcall
#endif
#ifndef _Frees_ptr_opt_
#define _Frees_ptr_opt_
#endif
#ifndef _Outptr_result_buffer_maybenull_
#define _Outptr_result_buffer_maybenull_(X)
#endif
#ifndef _Inout_updates_all_
#define _Inout_updates_all_(X)
#endif
#ifndef _Out_writes_bytes_all_
#define _Out_writes_bytes_all_(X)
#endif
#ifndef _Out_writes_all_
#define _Out_writes_all_(X)
#endif
#ifndef _Outptr_result_maybenull_
#define _Outptr_result_maybenull_
#endif
#ifndef _In_reads_
#define _In_reads_(X)
#endif
#ifndef _Out_writes_
#define _Out_writes_(X)
#endif
#ifndef _Inout_updates_
#define _Inout_updates_(X)
#endif
#ifndef _Ret_maybenull_
#define _Ret_maybenull_
#endif
#ifndef _Ret_notnull_
#define _Ret_notnull_
#endif
#endif

#include <onnxruntime_c_api.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "livepin/core/ppocr_postprocess.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {
namespace {

bool FileExistsWide(const std::wstring& path) noexcept {
    const DWORD attrs = ::GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring QueryExeDirectoryWide() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = ::GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return {};
    std::wstring s(buf, len);
    const size_t sep = s.find_last_of(L"\\/");
    return (sep != std::wstring::npos) ? s.substr(0, sep) : std::wstring{};
}

std::wstring QueryEnvDirWide(const wchar_t* name) {
    const DWORD need = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (need == 0) return {};
    std::wstring out(need, L'\0');
    const DWORD got = ::GetEnvironmentVariableW(name, out.data(), need);
    if (got == 0) return {};
    out.resize(got);
    return out;
}

std::vector<std::wstring> BuildModelSearchDirectories(const std::wstring& primary_dir) {
    std::vector<std::wstring> dirs;
    auto push_unique = [&](const std::wstring& d) {
        if (d.empty()) return;
        for (const auto& existing : dirs) {
            if (_wcsicmp(existing.c_str(), d.c_str()) == 0) return;
        }
        dirs.push_back(d);
    };
    push_unique(primary_dir);
    const std::wstring exe_dir = QueryExeDirectoryWide();
    if (!exe_dir.empty()) push_unique(exe_dir + L"\\models");
    const std::wstring local_app = QueryEnvDirWide(L"LOCALAPPDATA");
    if (!local_app.empty()) push_unique(local_app + L"\\LivePin\\models");
    const std::wstring roam_app = QueryEnvDirWide(L"APPDATA");
    if (!roam_app.empty()) push_unique(roam_app + L"\\LivePin\\models");
    return dirs;
}

bool ReadAllFileBytesWide(const std::wstring& path, std::string* out) {
    if (out == nullptr) return false;
    HANDLE raw = ::CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (raw == INVALID_HANDLE_VALUE) return false;
    struct FileCloser {
        HANDLE h;
        ~FileCloser() noexcept { if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h); }
    } guard{raw};
    LARGE_INTEGER sz{};
    if (!::GetFileSizeEx(raw, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 16 * 1024 * 1024) {
        return false;
    }
    out->resize(static_cast<size_t>(sz.QuadPart));
    DWORD got = 0;
    if (!::ReadFile(raw, out->data(), static_cast<DWORD>(sz.QuadPart), &got, nullptr) ||
        got != static_cast<DWORD>(sz.QuadPart)) {
        out->clear();
        return false;
    }
    return true;
}

using OrtGetApiBaseFn = const OrtApiBase*(ORT_API_CALL*)(void);

class OnnxPpOcrEngine final : public IOcrEngine {
public:
    OnnxPpOcrEngine() = default;
    ~OnnxPpOcrEngine() noexcept override { Shutdown(); }

    bool Initialize(const std::wstring& models_dir) noexcept {
        if (models_dir.empty()) return false;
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
            Shutdown();
            return false;
        }
        const OrtApiBase* base = get_base();
        if (base == nullptr || base->GetApi == nullptr) {
            Shutdown();
            return false;
        }
        // Request API version 17..20 gracefully (1.17+ to 1.20+ all support v17+)
        api_ = base->GetApi(ORT_API_VERSION);
        if (api_ == nullptr) {
            api_ = base->GetApi(17);
        }
        if (api_ == nullptr) {
            Shutdown();
            return false;
        }
        ort_version_ = (base->GetVersionString != nullptr) ? base->GetVersionString() : "unknown";

        std::string raw_dict;
        if (!ReadAllFileBytesWide(dict_path, &raw_dict)) {
            Shutdown();
            return false;
        }
        dict_ = ParsePpOcrDictionaryBytes(raw_dict);
        if (dict_.size() < 1000u) {
            Shutdown();
            return false;
        }

        if (!CheckOrt(api_->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "LivePinOCR", &env_)) ||
            !CheckOrt(api_->CreateSessionOptions(&session_opts_))) {
            Shutdown();
            return false;
        }

        SYSTEM_INFO si{};
        ::GetSystemInfo(&si);
        const int threads = std::clamp<int>(static_cast<int>(si.dwNumberOfProcessors / 2u), 2, 4);
        (void)CheckOrt(api_->SetIntraOpNumThreads(session_opts_, threads));
        (void)CheckOrt(api_->SetSessionGraphOptimizationLevel(session_opts_, ORT_ENABLE_ALL));

        if (!CheckOrt(api_->CreateSession(env_, det_path.c_str(), session_opts_, &det_session_)) ||
            !CheckOrt(api_->CreateSession(env_, rec_path.c_str(), session_opts_, &rec_session_)) ||
            !CheckOrt(api_->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info_)) ||
            !CheckOrt(api_->GetAllocatorWithDefaultOptions(&allocator_))) {
            Shutdown();
            return false;
        }

        if (!QueryIoNames(det_session_, &det_in_name_, &det_out_name_) ||
            !QueryIoNames(rec_session_, &rec_in_name_, &rec_out_name_)) {
            Shutdown();
            return false;
        }

        LIVEPIN_LOG_INFO(
            "OCR",
            "Loaded PP-OCRv4 (ONNX Runtime v%s, %d threads, %zu dict tokens)",
            ort_version_.c_str(),
            threads,
            dict_.size());
        return true;
    }

    const char* Name() const noexcept override { return "PP-OCRv4 (ONNX Runtime)"; }

    Result<OcrDocument> Recognize(
        const uint8_t* bgra,
        int32_t width,
        int32_t height,
        int32_t stride_bytes) override {
        if (api_ == nullptr || det_session_ == nullptr || rec_session_ == nullptr ||
            bgra == nullptr || width <= 0 || height <= 0) {
            return Result<OcrDocument>::Err(ErrorCode::kInvalidArgument, "Invalid PP-OCRv4 input");
        }

        LARGE_INTEGER freq{}, t0{}, t1{};
        ::QueryPerformanceFrequency(&freq);
        ::QueryPerformanceCounter(&t0);

        // 1. Run DBNet text line detector
        PpOcrDetInput det_in = PreparePpOcrDetInput(bgra, width, height, stride_bytes, 1280);
        if (det_in.tensor_chw.empty()) {
            return Result<OcrDocument>::Err(ErrorCode::kInvalidArgument, "Det tensor preparation failed");
        }

        const std::array<int64_t, 4> det_shape = {1, 3, det_in.tensor_h, det_in.tensor_w};
        OrtValue* det_input_val = nullptr;
        if (!CheckOrt(api_->CreateTensorWithDataAsOrtValue(
                mem_info_,
                det_in.tensor_chw.data(),
                det_in.tensor_chw.size() * sizeof(float),
                det_shape.data(),
                det_shape.size(),
                ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                &det_input_val))) {
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "Failed to create det input tensor");
        }

        const char* det_in_names[1] = {det_in_name_.c_str()};
        const char* det_out_names[1] = {det_out_name_.c_str()};
        OrtValue* det_output_val = nullptr;
        const bool det_ok = CheckOrt(api_->Run(
            det_session_, nullptr, det_in_names, &det_input_val, 1, det_out_names, 1, &det_output_val));
        api_->ReleaseValue(det_input_val);
        if (!det_ok || det_output_val == nullptr) {
            return Result<OcrDocument>::Err(ErrorCode::kSystemApiFailure, "PP-OCRv4 det inference failed");
        }

        float* prob_data = nullptr;
        const bool prob_ok = CheckOrt(api_->GetTensorMutableData(det_output_val, reinterpret_cast<void**>(&prob_data)));
        std::vector<PhysicalRect> boxes;
        if (prob_ok && prob_data != nullptr) {
            boxes = ExtractPpOcrDetBoxes(prob_data, det_in, width, height);
        }
        api_->ReleaseValue(det_output_val);

        // Fallback: if DBNet missed a tiny single-line crop (e.g., 24px tall banner), try whole image as 1 box
        if (boxes.empty() && height <= 80 && width >= 16) {
            boxes.push_back(PhysicalRect{0, 0, width, height});
        }

        // 2. Run SVTR_LCNet text recognizer on each detected box
        OcrDocument doc{};
        doc.image_width = width;
        doc.image_height = height;
        doc.engine_name = Name();

        const char* rec_in_names[1] = {rec_in_name_.c_str()};
        const char* rec_out_names[1] = {rec_out_name_.c_str()};

        for (const auto& box : boxes) {
            PpOcrRecInput rec_in = PreparePpOcrRecInput(bgra, width, height, stride_bytes, box);
            if (rec_in.tensor_chw.empty()) continue;

            const std::array<int64_t, 4> rec_shape = {1, 3, rec_in.tensor_h, rec_in.tensor_w};
            OrtValue* rec_input_val = nullptr;
            if (!CheckOrt(api_->CreateTensorWithDataAsOrtValue(
                    mem_info_,
                    rec_in.tensor_chw.data(),
                    rec_in.tensor_chw.size() * sizeof(float),
                    rec_shape.data(),
                    rec_shape.size(),
                    ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                    &rec_input_val))) {
                continue;
            }

            OrtValue* rec_output_val = nullptr;
            const bool rec_ok = CheckOrt(api_->Run(
                rec_session_, nullptr, rec_in_names, &rec_input_val, 1, rec_out_names, 1, &rec_output_val));
            api_->ReleaseValue(rec_input_val);
            if (!rec_ok || rec_output_val == nullptr) continue;

            OrtTensorTypeAndShapeInfo* info = nullptr;
            float* logits = nullptr;
            if (CheckOrt(api_->GetTensorTypeAndShape(rec_output_val, &info)) && info != nullptr &&
                CheckOrt(api_->GetTensorMutableData(rec_output_val, reinterpret_cast<void**>(&logits))) &&
                logits != nullptr) {
                size_t dims_cnt = 0;
                if (CheckOrt(api_->GetDimensionsCount(info, &dims_cnt)) && dims_cnt == 3u) {
                    int64_t dims[3]{};
                    if (CheckOrt(api_->GetDimensions(info, dims, 3u))) {
                        const int32_t timesteps = static_cast<int32_t>(dims[1]);
                        const int32_t num_classes = static_cast<int32_t>(dims[2]);
                        auto dec = DecodePpOcrCtcGreedy(logits, timesteps, num_classes, dict_, rec_in.crop_bounds);
                        if (!dec.text.empty() && dec.confidence >= 0.45f) {
                            OcrLine line{};
                            line.text = std::move(dec.text);
                            line.words = std::move(dec.words);
                            line.bounds = rec_in.crop_bounds;
                            line.confidence = dec.confidence;
                            doc.lines.push_back(std::move(line));
                        }
                    }
                }
            }
            if (info != nullptr) api_->ReleaseTensorTypeAndShapeInfo(info);
            api_->ReleaseValue(rec_output_val);
        }

        NormalizeOcrDocument(doc);
        ::QueryPerformanceCounter(&t1);
        doc.elapsed_ms = (freq.QuadPart > 0)
                             ? (static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart))
                             : 0.0;
        return Result<OcrDocument>::Ok(std::move(doc));
    }

private:
    bool CheckOrt(OrtStatus* st) const noexcept {
        if (st == nullptr) return true;
        if (api_ != nullptr) {
            const char* msg = api_->GetErrorMessage(st);
            LIVEPIN_LOG_WARN("OCR", "ONNX Runtime error: %s", msg != nullptr ? msg : "unknown");
            api_->ReleaseStatus(st);
        }
        return false;
    }

    bool QueryIoNames(OrtSession* sess, std::string* in_name, std::string* out_name) const {
        char* raw_in = nullptr;
        char* raw_out = nullptr;
        if (!CheckOrt(api_->SessionGetInputName(sess, 0, allocator_, &raw_in)) || raw_in == nullptr) {
            return false;
        }
        *in_name = raw_in;
        (void)CheckOrt(api_->AllocatorFree(allocator_, raw_in));

        if (!CheckOrt(api_->SessionGetOutputName(sess, 0, allocator_, &raw_out)) || raw_out == nullptr) {
            return false;
        }
        *out_name = raw_out;
        (void)CheckOrt(api_->AllocatorFree(allocator_, raw_out));
        return true;
    }

    void Shutdown() noexcept {
        if (api_ != nullptr) {
            if (rec_session_ != nullptr) { api_->ReleaseSession(rec_session_); rec_session_ = nullptr; }
            if (det_session_ != nullptr) { api_->ReleaseSession(det_session_); det_session_ = nullptr; }
            if (mem_info_ != nullptr) { api_->ReleaseMemoryInfo(mem_info_); mem_info_ = nullptr; }
            if (session_opts_ != nullptr) { api_->ReleaseSessionOptions(session_opts_); session_opts_ = nullptr; }
            if (env_ != nullptr) { api_->ReleaseEnv(env_); env_ = nullptr; }
            allocator_ = nullptr;
            api_ = nullptr;
        }
        dict_.clear();
        ort_dll_.Reset();
    }

    UniqueModule ort_dll_;
    const OrtApi* api_ = nullptr;
    OrtEnv* env_ = nullptr;
    OrtSessionOptions* session_opts_ = nullptr;
    OrtSession* det_session_ = nullptr;
    OrtSession* rec_session_ = nullptr;
    OrtMemoryInfo* mem_info_ = nullptr;
    OrtAllocator* allocator_ = nullptr;
    std::string det_in_name_;
    std::string det_out_name_;
    std::string rec_in_name_;
    std::string rec_out_name_;
    std::string ort_version_;
    std::vector<std::string> dict_;
};

}  // namespace

std::unique_ptr<IOcrEngine> TryCreateOnnxPpOcrEngine(const std::wstring& models_dir) {
    const auto candidates = BuildModelSearchDirectories(models_dir);
    for (const auto& dir : candidates) {
        auto eng = std::make_unique<OnnxPpOcrEngine>();
        if (eng->Initialize(dir)) {
            return eng;
        }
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
