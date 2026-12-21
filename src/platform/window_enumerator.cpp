#include "livepin/platform/window_enumerator.h"

#include <dwmapi.h>

#include <cstdint>
#include <cwchar>

namespace livepin {
namespace {

constexpr size_t kMaxChildCandidatesPerWindow = 24;
constexpr int32_t kMinSnapDimensionPx = 16;

uint64_t HwndToId(HWND hwnd) noexcept {
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(hwnd));
}

bool IsWindowCloaked(HWND hwnd) noexcept {
    DWORD cloaked = 0;
    const HRESULT hr = ::DwmGetWindowAttribute(
        hwnd,
        DWMWA_CLOAKED,
        &cloaked,
        sizeof(cloaked));
    return SUCCEEDED(hr) && cloaked != 0;
}

bool QueryVisibleWindowBounds(HWND hwnd, PhysicalRect& out_rect) noexcept {
    RECT rc{};
    const HRESULT hr = ::DwmGetWindowAttribute(
        hwnd,
        DWMWA_EXTENDED_FRAME_BOUNDS,
        &rc,
        sizeof(rc));
    if (FAILED(hr)) {
        if (!::GetWindowRect(hwnd, &rc)) {
            return false;
        }
    }
    out_rect = PhysicalRect{
        rc.left,
        rc.top,
        rc.right - rc.left,
        rc.bottom - rc.top};
    return out_rect.width >= kMinSnapDimensionPx && out_rect.height >= kMinSnapDimensionPx;
}

bool IsExcludedShellClass(HWND hwnd) noexcept {
    wchar_t cls_name[64]{};
    const int len = ::GetClassNameW(hwnd, cls_name, 63);
    if (len <= 0) {
        return false;
    }
    return std::wcscmp(cls_name, L"Progman") == 0 ||
           std::wcscmp(cls_name, L"WorkerW") == 0 ||
           std::wcscmp(cls_name, L"Windows.UI.Core.CoreWindow") == 0;
}

struct ChildEnumContext {
    uint64_t root_id = 0;
    PhysicalRect root_bounds;
    std::vector<SnapWindowCandidate>* out = nullptr;
    size_t added_for_root = 0;
};

BOOL CALLBACK EnumChildProc(HWND child_hwnd, LPARAM lparam) noexcept {
    auto* ctx = reinterpret_cast<ChildEnumContext*>(lparam);
    if (ctx == nullptr || ctx->out == nullptr) {
        return FALSE;
    }
    if (ctx->added_for_root >= kMaxChildCandidatesPerWindow) {
        return FALSE;
    }
    if (!::IsWindowVisible(child_hwnd)) {
        return TRUE;
    }
    const LONG_PTR ex_style = ::GetWindowLongPtrW(child_hwnd, GWL_EXSTYLE);
    if ((ex_style & WS_EX_TRANSPARENT) != 0) {
        return TRUE;
    }

    RECT rc{};
    if (!::GetWindowRect(child_hwnd, &rc)) {
        return TRUE;
    }
    const PhysicalRect child_rect{
        rc.left,
        rc.top,
        rc.right - rc.left,
        rc.bottom - rc.top};
    const PhysicalRect clipped = IntersectRects(child_rect, ctx->root_bounds);
    if (clipped.width < kMinSnapDimensionPx || clipped.height < kMinSnapDimensionPx) {
        return TRUE;
    }
    // Skip trivial child wrappers identical in size to root window
    if (clipped == ctx->root_bounds) {
        return TRUE;
    }

    SnapWindowCandidate cand{};
    cand.root_window_id = ctx->root_id;
    cand.sub_window_id = HwndToId(child_hwnd);
    cand.root_bounds = ctx->root_bounds;
    cand.snap_bounds = clipped;
    ctx->out->push_back(cand);
    ctx->added_for_root += 1;
    return TRUE;
}

struct TopLevelEnumContext {
    HWND excluded_hwnd = nullptr;
    DWORD current_pid = 0;
    PhysicalRect virtual_bounds;
    size_t child_scanned_windows = 0;
    std::vector<SnapWindowCandidate>* out = nullptr;
};

BOOL CALLBACK EnumTopLevelProc(HWND hwnd, LPARAM lparam) noexcept {
    auto* ctx = reinterpret_cast<TopLevelEnumContext*>(lparam);
    if (ctx == nullptr || ctx->out == nullptr) {
        return FALSE;
    }
    if (hwnd == ctx->excluded_hwnd || !::IsWindowVisible(hwnd) || ::IsIconic(hwnd)) {
        return TRUE;
    }

    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->current_pid) {
        return TRUE;
    }

    const LONG_PTR ex_style = ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex_style & WS_EX_TRANSPARENT) != 0 || (ex_style & WS_EX_NOACTIVATE) != 0) {
        // Skip click-through overlays and non-interactive floating tooltips
        if ((ex_style & WS_EX_TRANSPARENT) != 0) {
            return TRUE;
        }
    }

    if (IsWindowCloaked(hwnd) || IsExcludedShellClass(hwnd)) {
        return TRUE;
    }

    PhysicalRect raw_bounds{};
    if (!QueryVisibleWindowBounds(hwnd, raw_bounds)) {
        return TRUE;
    }
    const PhysicalRect visible_root = ctx->virtual_bounds.IsEmpty()
        ? raw_bounds
        : IntersectRects(raw_bounds, ctx->virtual_bounds);
    if (visible_root.width < kMinSnapDimensionPx || visible_root.height < kMinSnapDimensionPx) {
        return TRUE;
    }

    const uint64_t root_id = HwndToId(hwnd);

    // Record visible sub-panes for the top 4 foreground windows to keep Z-Order pre-scan < 0.5 ms
    if (ctx->child_scanned_windows < 4) {
        ChildEnumContext child_ctx{};
        child_ctx.root_id = root_id;
        child_ctx.root_bounds = visible_root;
        child_ctx.out = ctx->out;
        ::EnumChildWindows(hwnd, &EnumChildProc, reinterpret_cast<LPARAM>(&child_ctx));
        ctx->child_scanned_windows += 1;
    }

    // Record the top-level window frame itself
    SnapWindowCandidate root_cand{};
    root_cand.root_window_id = root_id;
    root_cand.sub_window_id = root_id;
    root_cand.root_bounds = visible_root;
    root_cand.snap_bounds = visible_root;
    ctx->out->push_back(root_cand);

    return TRUE;
}

}  // namespace

std::vector<SnapWindowCandidate> EnumerateSnapWindowCandidates(
    HWND excluded_hwnd,
    const PhysicalRect& virtual_bounds) {
    std::vector<SnapWindowCandidate> candidates;
    candidates.reserve(96);

    TopLevelEnumContext ctx{};
    ctx.excluded_hwnd = excluded_hwnd;
    ctx.current_pid = ::GetCurrentProcessId();
    ctx.virtual_bounds = virtual_bounds;
    ctx.out = &candidates;

    ::EnumWindows(&EnumTopLevelProc, reinterpret_cast<LPARAM>(&ctx));
    return candidates;
}

}  // namespace livepin
