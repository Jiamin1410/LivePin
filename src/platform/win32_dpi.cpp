#include "livepin/platform/win32_dpi.h"

#include <cstring>

#include "livepin/platform/raii_handles.h"

namespace livepin {
namespace {

// Dynamic function types for Windows 10 PerMonitorV2 & Shcore APIs not statically
// declared in older MinGW-w64 rt_v6 headers.
using FnSetProcessDpiAwarenessContext = BOOL(WINAPI*)(HANDLE);
using FnSetProcessDpiAwareness = HRESULT(WINAPI*)(int);
using FnSetProcessDPIAware = BOOL(WINAPI*)();
using FnGetDpiForWindow = UINT(WINAPI*)(HWND);
using FnGetDpiForSystem = UINT(WINAPI*)();
using FnGetDpiForMonitor = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);

// DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = ((DPI_AWARENESS_CONTEXT)-4)
const HANDLE kDpiContextPerMonitorV2 = reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4));
const HANDLE kDpiContextPerMonitorV1 = reinterpret_cast<HANDLE>(static_cast<intptr_t>(-3));
constexpr int kProcessPerMonitorDpiAware = 2;
constexpr int kMdtEffectiveDpi = 0;

template <typename TFunc>
TFunc ResolveSymbol(HMODULE module, const char* symbol_name) noexcept {
    if (module == nullptr || symbol_name == nullptr) {
        return nullptr;
    }
    FARPROC raw = ::GetProcAddress(module, symbol_name);
    TFunc typed = nullptr;
    static_assert(sizeof(typed) == sizeof(raw), "Win64 function pointer size mismatch");
    std::memcpy(&typed, &raw, sizeof(typed));
    return typed;
}

class ShcoreApiCache {
public:
    static ShcoreApiCache& Instance() noexcept {
        static ShcoreApiCache cache;
        return cache;
    }

    FnGetDpiForMonitor GetDpiForMonitorFn() const noexcept { return get_dpi_for_monitor_; }
    FnSetProcessDpiAwareness SetProcessDpiAwarenessFn() const noexcept { return set_process_dpi_awareness_; }

private:
    ShcoreApiCache() noexcept
        : shcore_mod_(::LoadLibraryW(L"shcore.dll")) {
        if (shcore_mod_.IsValid()) {
            get_dpi_for_monitor_ = ResolveSymbol<FnGetDpiForMonitor>(shcore_mod_.Get(), "GetDpiForMonitor");
            set_process_dpi_awareness_ = ResolveSymbol<FnSetProcessDpiAwareness>(shcore_mod_.Get(), "SetProcessDpiAwareness");
        }
    }

    UniqueModule shcore_mod_;
    FnGetDpiForMonitor get_dpi_for_monitor_ = nullptr;
    FnSetProcessDpiAwareness set_process_dpi_awareness_ = nullptr;
};

struct MonitorEnumContext {
    std::vector<MonitorDescriptor>* list = nullptr;
    FnGetDpiForMonitor get_dpi_fn = nullptr;
    uint32_t fallback_dpi = kStandardDpi;
};

BOOL CALLBACK EnumMonitorCallback(
    HMONITOR hmonitor,
    HDC /*hdc*/,
    LPRECT /*clip_rect*/,
    LPARAM user_data) noexcept {
    auto* ctx = reinterpret_cast<MonitorEnumContext*>(user_data);
    if (ctx == nullptr || ctx->list == nullptr) {
        return FALSE;
    }

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!::GetMonitorInfoW(hmonitor, &mi)) {
        return TRUE;
    }

    MonitorDescriptor desc{};
    desc.bounds = PhysicalRect{
        mi.rcMonitor.left,
        mi.rcMonitor.top,
        mi.rcMonitor.right - mi.rcMonitor.left,
        mi.rcMonitor.bottom - mi.rcMonitor.top};
    desc.work_area = PhysicalRect{
        mi.rcWork.left,
        mi.rcWork.top,
        mi.rcWork.right - mi.rcWork.left,
        mi.rcWork.bottom - mi.rcWork.top};
    desc.is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;

    UINT dpi_x = ctx->fallback_dpi;
    UINT dpi_y = ctx->fallback_dpi;
    if (ctx->get_dpi_fn != nullptr) {
        UINT qx = 0;
        UINT qy = 0;
        if (SUCCEEDED(ctx->get_dpi_fn(hmonitor, kMdtEffectiveDpi, &qx, &qy)) && qx > 0 && qy > 0) {
            dpi_x = qx;
            dpi_y = qy;
        }
    }
    desc.dpi_x = dpi_x;
    desc.dpi_y = dpi_y;
    ctx->list->push_back(desc);
    return TRUE;
}

}  // namespace

bool EnablePerMonitorDpiAwarenessV2() noexcept {
    HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
    if (auto set_ctx = ResolveSymbol<FnSetProcessDpiAwarenessContext>(user32, "SetProcessDpiAwarenessContext")) {
        if (set_ctx(kDpiContextPerMonitorV2)) {
            return true;
        }
        // ERROR_ACCESS_DENIED indicates app.manifest already activated DPI awareness before WinMain.
        if (::GetLastError() == ERROR_ACCESS_DENIED) {
            return true;
        }
        if (set_ctx(kDpiContextPerMonitorV1)) {
            return true;
        }
    }

    if (auto set_pm = ShcoreApiCache::Instance().SetProcessDpiAwarenessFn()) {
        const HRESULT hr = set_pm(kProcessPerMonitorDpiAware);
        if (SUCCEEDED(hr) || hr == E_ACCESSDENIED) {
            return true;
        }
    }

    if (auto set_legacy = ResolveSymbol<FnSetProcessDPIAware>(user32, "SetProcessDPIAware")) {
        return set_legacy() != FALSE;
    }
    return false;
}

uint32_t QuerySystemDpi() noexcept {
    HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
    if (auto get_sys_dpi = ResolveSymbol<FnGetDpiForSystem>(user32, "GetDpiForSystem")) {
        const UINT dpi = get_sys_dpi();
        if (dpi > 0) {
            return dpi;
        }
    }
    ScopedWindowDc screen_dc(nullptr);
    if (screen_dc.IsValid()) {
        const int log_px = ::GetDeviceCaps(screen_dc.Get(), LOGPIXELSX);
        if (log_px > 0) {
            return static_cast<uint32_t>(log_px);
        }
    }
    return kStandardDpi;
}

uint32_t QueryWindowDpi(HWND hwnd) noexcept {
    if (hwnd != nullptr) {
        HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
        if (auto get_win_dpi = ResolveSymbol<FnGetDpiForWindow>(user32, "GetDpiForWindow")) {
            const UINT dpi = get_win_dpi(hwnd);
            if (dpi > 0) {
                return dpi;
            }
        }
        HMONITOR mon = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (mon != nullptr) {
            if (auto get_mon_dpi = ShcoreApiCache::Instance().GetDpiForMonitorFn()) {
                UINT dx = 0;
                UINT dy = 0;
                if (SUCCEEDED(get_mon_dpi(mon, kMdtEffectiveDpi, &dx, &dy)) && dx > 0) {
                    return dx;
                }
            }
        }
    }
    return QuerySystemDpi();
}

std::vector<MonitorDescriptor> EnumerateDisplayMonitors() {
    std::vector<MonitorDescriptor> monitors;
    monitors.reserve(4);

    MonitorEnumContext ctx{};
    ctx.list = &monitors;
    ctx.get_dpi_fn = ShcoreApiCache::Instance().GetDpiForMonitorFn();
    ctx.fallback_dpi = QuerySystemDpi();

    ::EnumDisplayMonitors(nullptr, nullptr, &EnumMonitorCallback, reinterpret_cast<LPARAM>(&ctx));
    return monitors;
}

}  // namespace livepin
