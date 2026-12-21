#ifndef LIVEPIN_PLATFORM_WIN32_DPI_H_
#define LIVEPIN_PLATFORM_WIN32_DPI_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <vector>

#include "livepin/core/dpi_geometry.h"

namespace livepin {

// Activates PerMonitorV2 DPI awareness dynamically (falls back gracefully on older builds).
// Complements app.manifest declaration and handles test binaries without embedded manifest.
bool EnablePerMonitorDpiAwarenessV2() noexcept;

// Queries current DPI for a window (or primary system DPI if hwnd == nullptr).
uint32_t QueryWindowDpi(HWND hwnd) noexcept;
uint32_t QuerySystemDpi() noexcept;

// Enumerates all active physical display monitors with exact physical bounds and per-monitor DPI.
std::vector<MonitorDescriptor> EnumerateDisplayMonitors();

}  // namespace livepin

#endif  // LIVEPIN_PLATFORM_WIN32_DPI_H_
