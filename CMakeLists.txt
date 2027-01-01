cmake_minimum_required(VERSION 3.20)
project(Tirava VERSION 1.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Match Rust x86_64-pc-windows-msvc staticlib CRT (/MD) across all configurations.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
endif()

set(TINYASR_DIR "${CMAKE_SOURCE_DIR}/third_party/tinyasr")
set(TINYASR_LIB "${TINYASR_DIR}/target/release/tinyasr.lib")
set(MINIAUDIO_DIR "${CMAKE_SOURCE_DIR}/third_party/miniaudio")
set(YYJSON_DIR "${CMAKE_SOURCE_DIR}/third_party/yyjson")

if(NOT EXISTS "${TINYASR_LIB}")
    message(FATAL_ERROR
        "Backend static library not found at ${TINYASR_LIB}.\n"
        "Run scripts/build.ps1 (or 'cargo build --release --features c-api' in third_party/tinyasr).")
endif()

# Third-party yyjson compiled as a separate object library without strict warnings.
add_library(yyjson_obj OBJECT "${YYJSON_DIR}/yyjson.c")
target_include_directories(yyjson_obj PUBLIC "${YYJSON_DIR}")
if(MSVC)
    target_compile_options(yyjson_obj PRIVATE /W0 /O2)
else()
    target_compile_options(yyjson_obj PRIVATE -w -O2)
endif()

# Core reusable C99 speech recognition engine library.
add_library(tirava_core STATIC
    src/tirava_sys_win.c
    src/tirava_dictation_win.c
    src/tirava_models_win.c
    src/tirava_tray_win.c
    src/tirava_win_extras.c
    src/tirava_json.c
    src/tirava_audio.c
    src/tirava_audio_mf.c
    src/tirava_engine.c
    $<TARGET_OBJECTS:yyjson_obj>
)

target_include_directories(tirava_core
    PUBLIC
        "${CMAKE_SOURCE_DIR}/include"
        "${TINYASR_DIR}/include"
    PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${MINIAUDIO_DIR}"
        "${YYJSON_DIR}"
)

target_compile_definitions(tirava_core
    PUBLIC
        TIRAVA_VERSION="${PROJECT_VERSION}"
    PRIVATE
        _CRT_SECURE_NO_WARNINGS
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _WIN32_WINNT=0x0A00
)

if(MSVC)
    target_compile_options(tirava_core PRIVATE /utf-8)
    set_source_files_properties(
        src/tirava_sys_win.c
        src/tirava_dictation_win.c
        src/tirava_models_win.c
        src/tirava_tray_win.c
        src/tirava_win_extras.c
        src/tirava_json.c
        src/tirava_audio_mf.c
        src/tirava_engine.c
        PROPERTIES COMPILE_OPTIONS "/W4")
    # Suppress warnings inside single-header miniaudio.h implementation translation unit.
    set_source_files_properties(src/tirava_audio.c PROPERTIES COMPILE_OPTIONS "/W0")
else()
    target_compile_options(tirava_core PRIVATE -Wall -Wextra)
    set_source_files_properties(src/tirava_audio.c PROPERTIES COMPILE_OPTIONS "-w")
endif()

target_link_libraries(tirava_core
    PUBLIC
        "${TINYASR_LIB}"
        ws2_32
        userenv
        bcrypt
        ntdll
        advapi32
        ole32
        kernel32
        user32
        gdi32
        shell32
        winmm
        winhttp
        mfplat
        mfreadwrite
        mfuuid
)

# Command-line interface & benchmark utility (tirava-cli.exe).
add_executable(tirava_cli
    src/tirava_cli.c
)
set_target_properties(tirava_cli PROPERTIES OUTPUT_NAME "tirava-cli")

target_include_directories(tirava_cli
    PRIVATE
        "${CMAKE_SOURCE_DIR}/include"
        "${CMAKE_SOURCE_DIR}/src"
)

target_compile_definitions(tirava_cli
    PRIVATE
        _CRT_SECURE_NO_WARNINGS
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _WIN32_WINNT=0x0A00
)

if(MSVC)
    target_compile_options(tirava_cli PRIVATE /W4 /utf-8)
else()
    target_compile_options(tirava_cli PRIVATE -Wall -Wextra)
endif()

target_link_libraries(tirava_cli PRIVATE tirava_core)

# Native C99 GUI application powered by yappologistic/CUI (with Arabic/Persian shaping enabled).
set(CUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CUI_TEXT_SHAPING ON CACHE BOOL "" FORCE)
set(CUI_WITH_APP ON CACHE BOOL "" FORCE)
set(CUI_DEFAULT_FONTS ON CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_SOURCE_DIR}/third_party/CUI" "${CMAKE_BINARY_DIR}/cui")

add_executable(Tirava
    src/tirava_app.c
    resources/tirava.rc
)

target_include_directories(Tirava
    PRIVATE
        "${CMAKE_SOURCE_DIR}/include"
        "${CMAKE_SOURCE_DIR}/src"
)

target_compile_definitions(Tirava
    PRIVATE
        _CRT_SECURE_NO_WARNINGS
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _WIN32_WINNT=0x0A00
)

if(MSVC)
    target_compile_options(Tirava PRIVATE /W4 /utf-8)
else()
    target_compile_options(Tirava PRIVATE -Wall -Wextra)
endif()

target_link_libraries(Tirava PRIVATE tirava_core cui::cui)
cui_app_target(Tirava)
