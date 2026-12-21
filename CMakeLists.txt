cmake_minimum_required(VERSION 3.20)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" APP_VERSION LIMIT_COUNT 1)
string(STRIP "${APP_VERSION}" APP_VERSION)
if (NOT APP_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "VERSION must be in major.minor.patch form, got '${APP_VERSION}'")
endif()
project(VideoWallpaper VERSION ${APP_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

set(APP_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/assets/app-icon.ico")
file(TO_NATIVE_PATH "${APP_ICON_PATH}" APP_ICON_RC_PATH)
string(REPLACE "\\" "\\\\" APP_ICON_RC_PATH "${APP_ICON_RC_PATH}")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/app.rc"
    @ONLY
)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h"
    @ONLY
)
set_source_files_properties(
    "${CMAKE_CURRENT_BINARY_DIR}/app.rc"
    PROPERTIES OBJECT_DEPENDS "${APP_ICON_PATH}"
)

add_executable(VideoWallpaper WIN32
    src/main.cpp
    src/common.cpp
    src/desktop_layer.cpp
    src/video_convert.cpp
    src/video_pipeline.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/app.rc"
)

target_compile_definitions(VideoWallpaper PRIVATE UNICODE _UNICODE)
target_compile_options(VideoWallpaper PRIVATE /utf-8 /W4 /permissive-)
target_include_directories(VideoWallpaper PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

target_link_libraries(VideoWallpaper PRIVATE
    comdlg32
    d3d11
    dxgi
    dcomp
    dwmapi
    advapi32
    mf
    mfplat
    mfuuid
    mfreadwrite
    ole32
    shcore
    shell32
    user32
    gdi32
    uuid
    wtsapi32
)

target_link_options(VideoWallpaper PRIVATE /MAP)

set_target_properties(VideoWallpaper PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
