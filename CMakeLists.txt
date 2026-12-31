cmake_minimum_required(VERSION 3.22)
project(bamboviz VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Eigen3 3.4 REQUIRED NO_MODULE)
find_package(Threads REQUIRED)

# Pinned BamboUI & Dawn (built inside third_party/bamboui).
set(BAMBOUI_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bamboui")
set(BAMBOUI_BUILD_DIR "${BAMBOUI_ROOT}/build")
set(BAMBOUI_LIB "${BAMBOUI_BUILD_DIR}/libbamboo.so")
set(DAWN_ROOT "${BAMBOUI_ROOT}/third_party/dawn")
set(DAWN_CMAKE_DIR "${DAWN_ROOT}/lib64/cmake/Dawn")
if(NOT EXISTS "${DAWN_CMAKE_DIR}/DawnConfig.cmake")
    set(DAWN_CMAKE_DIR "${DAWN_ROOT}/lib/cmake/Dawn")
endif()
if(NOT EXISTS "${DAWN_CMAKE_DIR}/DawnConfig.cmake")
    message(FATAL_ERROR "Dawn not found under ${DAWN_ROOT}. Build third_party/bamboui first.")
endif()
find_package(Dawn CONFIG REQUIRED PATHS "${DAWN_CMAKE_DIR}" NO_DEFAULT_PATH)

# ── Embed WGSL shaders into a generated header ──────────────────────────────
set(GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GEN_DIR}")

function(embed_wgsl VAR_NAME FILE_PATH)
    file(READ "${FILE_PATH}" CONTENT)
    set(${VAR_NAME} "R\"WGSL(${CONTENT})WGSL\"" PARENT_SCOPE)
endfunction()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/lines.wgsl"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pointcloud_pointlist.wgsl"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pointcloud_quad.wgsl"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pointcloud_filter.wgsl")

embed_wgsl(WGSL_LINES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/lines.wgsl")
embed_wgsl(WGSL_PC_POINTLIST "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pointcloud_pointlist.wgsl")
embed_wgsl(WGSL_PC_QUAD "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pointcloud_quad.wgsl")
embed_wgsl(WGSL_PC_FILTER "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pointcloud_filter.wgsl")

file(WRITE "${GEN_DIR}/bamboviz_shaders.hpp"
"#pragma once
namespace bamboviz::shaders {
inline constexpr const char* kLinesWGSL = ${WGSL_LINES};
inline constexpr const char* kPointCloudPointListWGSL = ${WGSL_PC_POINTLIST};
inline constexpr const char* kPointCloudQuadWGSL = ${WGSL_PC_QUAD};
inline constexpr const char* kPointCloudFilterWGSL = ${WGSL_PC_FILTER};
} // namespace bamboviz::shaders
")

# ── Core Rendering Library (Zero BamboUI & Zero ROS2 dependencies) ──────────
add_library(bamboviz_render STATIC
    src/camera/orbit_camera.cpp
    src/scene/point_cloud.cpp
    src/gpu/gpu_context.cpp
    src/gpu/point_cloud_buffer.cpp
    src/render/scene_renderer.cpp
    src/profiling/profiler.cpp)
target_include_directories(bamboviz_render
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    SYSTEM PUBLIC
        "${DAWN_ROOT}/include"
    PRIVATE
        "${GEN_DIR}")
target_link_libraries(bamboviz_render PUBLIC Eigen3::Eigen Threads::Threads)
target_compile_options(bamboviz_render PRIVATE -Wall -Wextra -Wpedantic)

# ── Standalone Dawn Headless / Verification App ─────────────────────────────
add_executable(bamboviz_standalone src/app/standalone_main.cpp)
target_link_libraries(bamboviz_standalone PRIVATE bamboviz_render dawn::webgpu_dawn)

# ── BamboUI Integrated App (shares BamboUI's embedded Dawn runtime) ─────────
if(EXISTS "${BAMBOUI_LIB}")
    add_library(bamboui_shared SHARED IMPORTED)
    set_target_properties(bamboui_shared PROPERTIES
        IMPORTED_LOCATION "${BAMBOUI_LIB}"
        INTERFACE_INCLUDE_DIRECTORIES "${BAMBOUI_ROOT}/include")

    add_executable(bamboviz_app src/app/bamboui_main.cpp)
    target_link_libraries(bamboviz_app PRIVATE bamboviz_render bamboui_shared)
    set_target_properties(bamboviz_app PROPERTIES
        BUILD_RPATH "${BAMBOUI_BUILD_DIR}"
        INSTALL_RPATH "${BAMBOUI_BUILD_DIR}")
else()
    message(WARNING "libbamboo.so not found at ${BAMBOUI_LIB}; skipping bamboviz_app target.")
endif()

# ── Phase 2 Benchmark Harness ───────────────────────────────────────────────
add_executable(bamboviz_bench benchmarks/bench_pointcloud.cpp)
target_link_libraries(bamboviz_bench PRIVATE bamboviz_render dawn::webgpu_dawn)

# ── Phase 1 Automated Tests ─────────────────────────────────────────────────
enable_testing()
add_executable(test_render_core tests/test_render_core.cpp)
target_link_libraries(test_render_core PRIVATE bamboviz_render dawn::webgpu_dawn)
add_test(NAME render_core COMMAND test_render_core)
