cmake_minimum_required(VERSION 3.20)

project(
    LivePin
    VERSION 1.7.4
    DESCRIPTION "High-Performance Native Dynamic Screen Productivity Utility for Windows"
    LANGUAGES C CXX
)

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/include/livepin/version.h.in
    ${CMAKE_CURRENT_BINARY_DIR}/generated/include/livepin/version.h
    @ONLY
)

option(LIVEPIN_BUILD_TESTS "Build CTest unit test suite" ON)
option(LIVEPIN_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Workaround for GNU windres failing when MinGW is installed in a path with spaces (e.g. "C:\Program Files\mingw64")
if(MINGW AND CMAKE_C_COMPILER MATCHES " ")
    execute_process(
        COMMAND cmd /c for %I in ("${CMAKE_C_COMPILER}") do @echo %~sI
        OUTPUT_VARIABLE LIVEPIN_SHORT_CC
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(LIVEPIN_SHORT_CC AND NOT LIVEPIN_SHORT_CC MATCHES " ")
        file(TO_CMAKE_PATH "${LIVEPIN_SHORT_CC}" LIVEPIN_SHORT_CC_CMAKE)
        set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} --use-temp-file --preprocessor=${LIVEPIN_SHORT_CC_CMAKE}")
    else()
        set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} --use-temp-file --preprocessor=gcc.exe")
    endif()
endif()

add_library(livepin_build_flags INTERFACE)
target_include_directories(
    livepin_build_flags
    INTERFACE
        ${CMAKE_CURRENT_BINARY_DIR}/generated/include
)
target_compile_definitions(
    livepin_build_flags
    INTERFACE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        WINVER=0x0A00
        _WIN32_WINNT=0x0A00
)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(
        livepin_build_flags
        INTERFACE
            -Wall
            -Wextra
            -Wpedantic
            -finput-charset=UTF-8
            -fexec-charset=UTF-8
            $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
            $<$<CONFIG:Release>:-Os>
            $<$<CONFIG:Release>:-ffunction-sections>
            $<$<CONFIG:Release>:-fdata-sections>
    )
    if(LIVEPIN_WARNINGS_AS_ERRORS)
        target_compile_options(livepin_build_flags INTERFACE -Werror)
    endif()

    target_link_options(
        livepin_build_flags
        INTERFACE
            -static
            -static-libgcc
            -static-libstdc++
            $<$<CONFIG:Release>:-Wl,--gc-sections>
            $<$<CONFIG:Release>:-s>
    )
endif()

# 1. Pure Core Library (zero GUI/HWND dependency, 100% unit-testable)
add_library(
    livepin_core
    STATIC
        src/platform/status.cpp
        src/platform/utf8.cpp
        src/platform/dpi_geometry.cpp
        src/platform/json_parser.cpp
        src/app/i18n.cpp
        src/app/json_config.cpp
        src/overlay/selector_layout.cpp
        src/overlay/selector_state.cpp
        src/pip/pip_math.cpp
        src/gif/gif_encoder.c
        src/gif/gif_quantize.c
        src/gif/gif_lzw.c
        src/gif/clip_payload.cpp
        src/sticky/sticky_model.cpp
        src/sticky/annotation_model.cpp
        src/sticky/recent_captures.cpp
        src/sticky/ocr_preprocess.cpp
        src/sticky/ppocr_postprocess.cpp
)
target_include_directories(livepin_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(livepin_core PUBLIC livepin_build_flags)

# 2. Windows Platform Abstraction Library (RAII handles, Logger, PerMonitorV2 DPI, Snapshot, Z-Order, DWM)
add_library(
    livepin_platform
    STATIC
        src/platform/logger.cpp
        src/platform/win32_dpi.cpp
        src/platform/desktop_snapshot.cpp
        src/platform/window_enumerator.cpp
        src/platform/dwm_thumbnail.cpp
        src/platform/crash_handler.cpp
        src/platform/autostart.cpp
)
target_include_directories(livepin_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(
    livepin_platform
    PUBLIC
        livepin_core
        livepin_build_flags
        d3d11
        dxgi
        dwmapi
        advapi32
        user32
        gdi32
)

# 3. Direct2D Unified Region Selector Overlay Library
add_library(
    livepin_overlay
    STATIC
        src/overlay/d2d_resources.cpp
        src/overlay/region_selector_overlay.cpp
        src/overlay/region_selector_render.cpp
        src/overlay/region_selector_benchmark.cpp
)
target_include_directories(livepin_overlay PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(
    livepin_overlay
    PUBLIC
        livepin_platform
        livepin_core
        livepin_build_flags
        d2d1
        dwrite
        dwmapi
        ole32
        windowscodecs
        comdlg32
        uuid
        user32
        gdi32
)

# 4. Feature 1: Live Picture-in-Picture (DWM Thumbnail + Screen Fallback) Library
add_library(
    livepin_pip
    STATIC
        src/pip/live_pip_window.cpp
        src/pip/live_pip_fallback.cpp
        src/pip/live_pip_interaction.cpp
        src/pip/pip_session_manager.cpp
)
target_include_directories(livepin_pip PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(
    livepin_pip
    PUBLIC
        livepin_platform
        livepin_core
        livepin_build_flags
        dwmapi
        user32
        gdi32
)

# 4b. Feature 2: Instant GIF Recorder (DXGI/GDI Capture + HUD + Clipboard) Library
add_library(
    livepin_gif
    STATIC
        src/gif/screen_capturer.cpp
        src/gif/gif_recording_session.cpp
        src/gif/gif_recorder_hud.cpp
        src/gif/gif_clipboard.cpp
        src/gif/gif_recorder_controller.cpp
)
target_include_directories(livepin_gif PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(
    livepin_gif
    PUBLIC
        livepin_platform
        livepin_core
        livepin_build_flags
        d3d11
        dxgi
        dwmapi
        ole32
        user32
        gdi32
)

# 4c. Feature 3: Live Sticky (Direct2D + Offline PP-OCRv4 Text Extraction) Library
add_library(
    livepin_sticky
    STATIC
        src/sticky/winrt_ocr_engine.cpp
        src/sticky/onnx_ocr_engine.cpp
        src/sticky/sticky_clipboard.cpp
        src/sticky/live_sticky_render.cpp
        src/sticky/live_sticky_annotations.cpp
        src/sticky/live_sticky_actions.cpp
        src/sticky/live_sticky_window.cpp
        src/sticky/sticky_session_manager.cpp
)
target_include_directories(livepin_sticky PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(livepin_sticky SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime/include)
target_link_libraries(
    livepin_sticky
    PUBLIC
        livepin_gif
        livepin_overlay
        livepin_platform
        livepin_core
        livepin_build_flags
        d2d1
        dwrite
        dwmapi
        ole32
        windowscodecs
        comdlg32
        uuid
        user32
        gdi32
)

# 5. Main Win32 System Tray Executable
add_executable(
    LivePin
    WIN32
        src/app/hotkey_manager.cpp
        src/app/tray_controller.cpp
        src/app/settings_window.cpp
        src/app/recent_captures_window.cpp
        src/app/application.cpp
        src/app/main.cpp
        assets/app.rc
)
target_include_directories(
    LivePin
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/assets
)
target_link_libraries(
    LivePin
    PRIVATE
        livepin_sticky
        livepin_gif
        livepin_pip
        livepin_overlay
        livepin_platform
        livepin_core
        livepin_build_flags
        shell32
        comctl32
        comdlg32
        imm32
        gdi32
        user32
)

# 6. CTest Automated Unit & Integration Test Suite
if(LIVEPIN_BUILD_TESTS)
    enable_testing()

    function(livepin_add_test target_name source_file test_label)
        add_executable(${target_name} ${source_file})
        target_include_directories(
            ${target_name}
            PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/include
                ${CMAKE_CURRENT_SOURCE_DIR}/tests
        )
        target_link_libraries(
            ${target_name}
            PRIVATE
                livepin_sticky
                livepin_gif
                livepin_pip
                livepin_overlay
                livepin_platform
                livepin_core
                livepin_build_flags
        )
        add_test(NAME ${target_name} COMMAND ${target_name})
        set_tests_properties(${target_name} PROPERTIES LABELS "${test_label}")
    endfunction()

    livepin_add_test(test_utf8 tests/test_utf8.cpp core)
    livepin_add_test(test_dpi_geometry tests/test_dpi_geometry.cpp core)
    livepin_add_test(test_json_config tests/test_json_config.cpp core)
    livepin_add_test(test_platform_raii tests/test_platform_raii.cpp core)
    livepin_add_test(test_selector_model tests/test_selector_model.cpp core)
    livepin_add_test(test_selector_overlay tests/test_selector_overlay.cpp integration)
    livepin_add_test(test_pip_math tests/test_pip_math.cpp core)
    livepin_add_test(test_pip_lifecycle tests/test_pip_lifecycle.cpp integration)
    livepin_add_test(test_gif_encoder tests/test_gif_encoder.cpp core)
    livepin_add_test(test_gif_pipeline tests/test_gif_pipeline.cpp integration)
    livepin_add_test(test_sticky_core tests/test_sticky_core.cpp core)
    livepin_add_test(test_sticky_runtime tests/test_sticky_runtime.cpp integration)
    livepin_add_test(test_ocr_accuracy tests/test_ocr_accuracy.cpp integration)

    add_executable(test_m5_hardening tests/test_m5_hardening.cpp src/app/settings_window.cpp src/app/recent_captures_window.cpp)
    target_include_directories(
        test_m5_hardening
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/tests
    )
    target_link_libraries(
        test_m5_hardening
        PRIVATE
            livepin_platform
            livepin_core
            livepin_build_flags
            comctl32
            imm32
    )
    add_test(NAME test_m5_hardening COMMAND test_m5_hardening)
    set_tests_properties(test_m5_hardening PROPERTIES LABELS "integration")
endif()
