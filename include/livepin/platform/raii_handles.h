#ifndef LIVEPIN_PLATFORM_RAII_HANDLES_H_
#define LIVEPIN_PLATFORM_RAII_HANDLES_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <unknwn.h>

#include <utility>

namespace livepin {

// Generic deterministic Win32 handle wrapper with zero runtime overhead.
template <typename THandle, typename TTraits>
class UniqueWinHandle {
public:
    UniqueWinHandle() noexcept : handle_(TTraits::Invalid()) {}
    explicit UniqueWinHandle(THandle handle) noexcept : handle_(handle) {}

    ~UniqueWinHandle() noexcept {
        Reset();
    }

    UniqueWinHandle(const UniqueWinHandle&) = delete;
    UniqueWinHandle& operator=(const UniqueWinHandle&) = delete;

    UniqueWinHandle(UniqueWinHandle&& other) noexcept
        : handle_(other.Release()) {}

    UniqueWinHandle& operator=(UniqueWinHandle&& other) noexcept {
        if (this != &other) {
            Reset(other.Release());
        }
        return *this;
    }

    bool IsValid() const noexcept {
        return TTraits::IsValid(handle_);
    }

    explicit operator bool() const noexcept {
        return IsValid();
    }

    THandle Get() const noexcept {
        return handle_;
    }

    THandle Release() noexcept {
        THandle tmp = handle_;
        handle_ = TTraits::Invalid();
        return tmp;
    }

    void Reset(THandle new_handle = TTraits::Invalid()) noexcept {
        if (handle_ != new_handle) {
            if (TTraits::IsValid(handle_)) {
                TTraits::Close(handle_);
            }
            handle_ = new_handle;
        }
    }

private:
    THandle handle_;
};

struct KernelHandleTraits {
    static HANDLE Invalid() noexcept { return nullptr; }
    static bool IsValid(HANDLE h) noexcept {
        return h != nullptr && h != INVALID_HANDLE_VALUE;
    }
    static void Close(HANDLE h) noexcept { ::CloseHandle(h); }
};

template <typename TGdiHandle>
struct GdiObjectTraits {
    static TGdiHandle Invalid() noexcept { return nullptr; }
    static bool IsValid(TGdiHandle h) noexcept { return h != nullptr; }
    static void Close(TGdiHandle h) noexcept { ::DeleteObject(h); }
};

struct MemoryDcTraits {
    static HDC Invalid() noexcept { return nullptr; }
    static bool IsValid(HDC h) noexcept { return h != nullptr; }
    static void Close(HDC h) noexcept { ::DeleteDC(h); }
};

struct IconHandleTraits {
    static HICON Invalid() noexcept { return nullptr; }
    static bool IsValid(HICON h) noexcept { return h != nullptr; }
    static void Close(HICON h) noexcept { ::DestroyIcon(h); }
};

struct MenuHandleTraits {
    static HMENU Invalid() noexcept { return nullptr; }
    static bool IsValid(HMENU h) noexcept { return h != nullptr; }
    static void Close(HMENU h) noexcept { ::DestroyMenu(h); }
};

struct HwndHandleTraits {
    static HWND Invalid() noexcept { return nullptr; }
    static bool IsValid(HWND h) noexcept { return h != nullptr; }
    static void Close(HWND h) noexcept {
        if (::IsWindow(h)) {
            ::DestroyWindow(h);
        }
    }
};

struct ModuleHandleTraits {
    static HMODULE Invalid() noexcept { return nullptr; }
    static bool IsValid(HMODULE h) noexcept { return h != nullptr; }
    static void Close(HMODULE h) noexcept { ::FreeLibrary(h); }
};

using UniqueKernelHandle = UniqueWinHandle<HANDLE, KernelHandleTraits>;
using UniqueBitmap = UniqueWinHandle<HBITMAP, GdiObjectTraits<HBITMAP>>;
using UniqueBrush = UniqueWinHandle<HBRUSH, GdiObjectTraits<HBRUSH>>;
using UniquePen = UniqueWinHandle<HPEN, GdiObjectTraits<HPEN>>;
using UniqueFont = UniqueWinHandle<HFONT, GdiObjectTraits<HFONT>>;
using UniqueRgn = UniqueWinHandle<HRGN, GdiObjectTraits<HRGN>>;
using UniqueMemoryDc = UniqueWinHandle<HDC, MemoryDcTraits>;
using UniqueIcon = UniqueWinHandle<HICON, IconHandleTraits>;
using UniqueMenu = UniqueWinHandle<HMENU, MenuHandleTraits>;
using UniqueHwnd = UniqueWinHandle<HWND, HwndHandleTraits>;
using UniqueModule = UniqueWinHandle<HMODULE, ModuleHandleTraits>;

class ScopedWindowDc {
public:
    explicit ScopedWindowDc(HWND hwnd = nullptr) noexcept
        : hwnd_(hwnd), hdc_(::GetDC(hwnd)) {}

    ~ScopedWindowDc() noexcept {
        if (hdc_ != nullptr) {
            ::ReleaseDC(hwnd_, hdc_);
        }
    }

    ScopedWindowDc(const ScopedWindowDc&) = delete;
    ScopedWindowDc& operator=(const ScopedWindowDc&) = delete;

    HDC Get() const noexcept { return hdc_; }
    bool IsValid() const noexcept { return hdc_ != nullptr; }

private:
    HWND hwnd_;
    HDC hdc_;
};

// Lightweight COM smart pointer for Direct2D / DirectWrite / D3D11 / DXGI / WIC.
template <typename T>
class ComPtr {
public:
    ComPtr() noexcept = default;
    explicit ComPtr(T* ptr) noexcept : ptr_(ptr) { InternalAddRef(); }

    ComPtr(const ComPtr& other) noexcept : ptr_(other.ptr_) {
        InternalAddRef();
    }

    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) {
        other.ptr_ = nullptr;
    }

    ~ComPtr() noexcept {
        InternalRelease();
    }

    ComPtr& operator=(const ComPtr& other) noexcept {
        if (ptr_ != other.ptr_) {
            InternalRelease();
            ptr_ = other.ptr_;
            InternalAddRef();
        }
        return *this;
    }

    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            InternalRelease();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    void Reset() noexcept {
        InternalRelease();
    }

    T* Get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    T** ReleaseAndGetAddressOf() noexcept {
        InternalRelease();
        return &ptr_;
    }

    T* Detach() noexcept {
        T* tmp = ptr_;
        ptr_ = nullptr;
        return tmp;
    }

    void Attach(T* raw_ptr) noexcept {
        InternalRelease();
        ptr_ = raw_ptr;
    }

private:
    void InternalAddRef() noexcept {
        if (ptr_ != nullptr) {
            ptr_->AddRef();
        }
    }

    void InternalRelease() noexcept {
        T* tmp = ptr_;
        if (tmp != nullptr) {
            ptr_ = nullptr;
            tmp->Release();
        }
    }

    T* ptr_ = nullptr;
};

// Zero-allocation native Win32 Slim Reader/Writer Lock (compatible with MinGW win32 threads).
class SrwLock {
public:
    SrwLock() noexcept { ::InitializeSRWLock(&lock_); }
    SrwLock(const SrwLock&) = delete;
    SrwLock& operator=(const SrwLock&) = delete;

    void LockExclusive() noexcept { ::AcquireSRWLockExclusive(&lock_); }
    void UnlockExclusive() noexcept { ::ReleaseSRWLockExclusive(&lock_); }

private:
    SRWLOCK lock_;
};

class ScopedSrwLock {
public:
    explicit ScopedSrwLock(SrwLock& lock) noexcept : lock_(lock) {
        lock_.LockExclusive();
    }
    ~ScopedSrwLock() noexcept {
        lock_.UnlockExclusive();
    }
    ScopedSrwLock(const ScopedSrwLock&) = delete;
    ScopedSrwLock& operator=(const ScopedSrwLock&) = delete;

private:
    SrwLock& lock_;
};

}  // namespace livepin

#endif  // LIVEPIN_PLATFORM_RAII_HANDLES_H_
