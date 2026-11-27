cmake_minimum_required(VERSION 3.20)
project(dide_vr VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Verify Git submodules are checked out before configuring
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minhook/CMakeLists.txt" OR
   NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/OpenXR-SDK/CMakeLists.txt")
    message(FATAL_ERROR
        "Required third_party submodules are missing. Run:\n"
        "  git submodule update --init --recursive")
endif()

# Build MinHook statically
add_subdirectory(third_party/minhook)

# Build Khronos OpenXR loader statically so VDXR, Meta Link, and Steam Link all work
# with zero external openxr_loader.dll versioning headaches.
set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(BUILD_WITH_XLIB OFF CACHE BOOL "" FORCE)
set(BUILD_WITH_XCB OFF CACHE BOOL "" FORCE)
set(BUILD_WITH_WAYLAND OFF CACHE BOOL "" FORCE)
set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)
set(OPENXR_DEBUG_POSTFIX "" CACHE STRING "" FORCE)
add_subdirectory(third_party/OpenXR-SDK)

add_library(xinput1_3 SHARED
    src/xinput_proxy.cpp
    src/xinput1_3.def
    src/vr_config.h
    src/vr_config.cpp
    src/vr_math.h
    src/dide_offsets.h
    src/openxr_d3d11.h
    src/openxr_d3d11.cpp
    src/engine_hooks.h
    src/engine_hooks.cpp
    src/gameplay_vr.h
    src/gameplay_vr.cpp
    src/vr_overlay_d3d11.h
    src/vr_overlay_d3d11.cpp
)

set_target_properties(openxr_loader PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)
set_target_properties(minhook PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

set_target_properties(xinput1_3 PROPERTIES
    OUTPUT_NAME "xinput1_3"
    PREFIX ""
    SUFFIX ".dll"
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

target_compile_definitions(xinput1_3 PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    XR_USE_PLATFORM_WIN32
    XR_USE_GRAPHICS_API_D3D11
    _CRT_SECURE_NO_WARNINGS
)

target_include_directories(xinput1_3 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/minhook/include
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/OpenXR-SDK/include
    ${CMAKE_CURRENT_BINARY_DIR}/third_party/OpenXR-SDK/include
)

target_link_libraries(xinput1_3 PRIVATE
    minhook
    openxr_loader
    d3d11
    dxgi
    d3dcompiler
    user32
    advapi32
)
