#ifndef LIVEPIN_PLATFORM_WINDOW_ENUMERATOR_H_
#define LIVEPIN_PLATFORM_WINDOW_ENUMERATOR_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <vector>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/selector_model.h"

namespace livepin {

// Pre-scans visible desktop Z-Order windows (excluding cloaked UWP background windows,
// minimized windows, invisible tool overlays, and `excluded_hwnd`), trimming DWM invisible
// shadow borders via DWMWA_EXTENDED_FRAME_BOUNDS and collecting visible child panes.
std::vector<SnapWindowCandidate> EnumerateSnapWindowCandidates(
    HWND excluded_hwnd,
    const PhysicalRect& virtual_bounds);

}  // namespace livepin

#endif  // LIVEPIN_PLATFORM_WINDOW_ENUMERATOR_H_
