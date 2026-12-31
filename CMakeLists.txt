cmake_minimum_required(VERSION 3.22)
project(bamboviz VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(BAMBOVIZ_ENABLE_ROS2 "Enable ROS2 Jazzy PointCloud2 and TF2 integration" OFF)
option(BAMBOVIZ_BUILD_GUI "Build BamboUI integrated GUI application" ON)
option(BAMBOVIZ_BUILD_BENCHMARKS "Build benchmark executables" ON)
option(BAMBOVIZ_BUILD_TESTS "Build automated tests" ON)
option(BAMBOVIZ_BUILD_EXAMPLES "Build standalone examples (e.g. minimal_dawn_surface)" ON)

find_package(Eigen3 3.4 REQUIRED NO_MODULE)
find_package(Threads REQUIRED)

# Pinned BamboUI & Dawn (built inside third_party/bamboui by default).
if(NOT DEFINED BAMBOUI_ROOT)
    if(DEFINED ENV{BAMBOUI_ROOT})
        set(BAMBOUI_ROOT "$ENV{BAMBOUI_ROOT}")
    else()
        set(BAMBOUI_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bamboui")
    endif()
endif()
if(NOT DEFINED DAWN_ROOT)
    if(DEFINED ENV{DAWN_ROOT})
        set(DAWN_ROOT "$ENV{DAWN_ROOT}")
    else()
        set(DAWN_ROOT "${BAMBOUI_ROOT}/third_party/dawn")
    endif()
endif()
set(BAMBOUI_BUILD_DIR "${BAMBOUI_ROOT}/build")
set(BAMBOUI_LIB "${BAMBOUI_BUILD_DIR}/libbamboo.so")
set(DAWN_DIR_ROOT "${DAWN_ROOT}")
set(DAWN_CMAKE_DIR "${DAWN_DIR_ROOT}/lib64/cmake/Dawn")
if(NOT EXISTS "${DAWN_CMAKE_DIR}/DawnConfig.cmake")
    set(DAWN_CMAKE_DIR "${DAWN_DIR_ROOT}/lib/cmake/Dawn")
endif()
if(NOT EXISTS "${DAWN_CMAKE_DIR}/DawnConfig.cmake")
    message(FATAL_ERROR "Dawn not found under ${DAWN_DIR_ROOT}. Run ./scripts/bootstrap.sh first.")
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

# ── Core Rendering Library (100% BamboUI-free & ROS2-free) ──────────────────
add_library(bamboviz_render STATIC
    src/camera/orbit_camera.cpp
    src/scene/point_cloud.cpp
    src/gpu/gpu_context.cpp
    src/gpu/point_cloud_buffer.cpp
    src/render/scene_renderer.cpp
    src/profiling/profiler.cpp
    src/profiling/pipeline_tracker.cpp)
target_include_directories(bamboviz_render
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    SYSTEM PUBLIC
        "${DAWN_DIR_ROOT}/include"
    PRIVATE
        "${GEN_DIR}")
target_link_libraries(bamboviz_render PUBLIC Eigen3::Eigen Threads::Threads)
target_compile_options(bamboviz_render PRIVATE -Wall -Wextra -Wpedantic)

# ── UI Theme & Scale Library (BamboUI-free, ROS2-free) ──────────────────────
add_library(bamboviz_ui_theme STATIC src/ui/ui_theme.cpp)
target_include_directories(bamboviz_ui_theme PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

# ── Optional ROS2 Jazzy Integration Library ─────────────────────────────────
if(BAMBOVIZ_ENABLE_ROS2)
    find_package(rclcpp REQUIRED)
    find_package(sensor_msgs REQUIRED)
    find_package(tf2 REQUIRED)
    find_package(tf2_ros REQUIRED)
    find_package(tf2_eigen REQUIRED)

    add_library(bamboviz_ros2 STATIC
        src/ros2/pointcloud2_parser.cpp
        src/ros2/ros2_bridge.cpp)
    target_include_directories(bamboviz_ros2 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(bamboviz_ros2
        PUBLIC
            bamboviz_render
            rclcpp::rclcpp
            ${sensor_msgs_TARGETS}
            tf2::tf2
            tf2_ros::tf2_ros
            tf2_eigen::tf2_eigen)
    message(STATUS "bamboviz: ROS2 Jazzy integration ENABLED")
else()
    message(STATUS "bamboviz: ROS2 integration DISABLED (rendering core builds standalone)")
endif()

# ── Standalone Dawn Headless / Verification App ─────────────────────────────
add_executable(bamboviz_standalone src/app/standalone_main.cpp)
target_link_libraries(bamboviz_standalone PRIVATE bamboviz_render dawn::webgpu_dawn)

# ── BamboUI Integrated GUI App ──────────────────────────────────────────────
if(BAMBOVIZ_BUILD_GUI AND EXISTS "${BAMBOUI_LIB}")
    add_library(bamboui_shared SHARED IMPORTED)
    set_target_properties(bamboui_shared PROPERTIES
        IMPORTED_LOCATION "${BAMBOUI_LIB}"
        INTERFACE_INCLUDE_DIRECTORIES "${BAMBOUI_ROOT}/include")

    add_executable(bamboviz_app src/app/bamboui_main.cpp)
    target_link_libraries(bamboviz_app PRIVATE bamboviz_render bamboviz_ui_theme bamboui_shared)
    if(BAMBOVIZ_ENABLE_ROS2)
        target_link_libraries(bamboviz_app PRIVATE bamboviz_ros2)
        target_compile_definitions(bamboviz_app PRIVATE BAMBOVIZ_HAS_ROS2=1)
    endif()
    set_target_properties(bamboviz_app PROPERTIES
        BUILD_RPATH "${BAMBOUI_BUILD_DIR}"
        INSTALL_RPATH "${BAMBOUI_BUILD_DIR}")

    if(BAMBOVIZ_BUILD_EXAMPLES)
        add_subdirectory(examples/minimal_dawn_surface)
    endif()
endif()

# ── Benchmarks ──────────────────────────────────────────────────────────────
if(BAMBOVIZ_BUILD_BENCHMARKS)
    add_executable(bamboviz_bench benchmarks/bench_pointcloud.cpp)
    target_link_libraries(bamboviz_bench PRIVATE bamboviz_render dawn::webgpu_dawn)

    add_executable(bamboviz_bench_phase25 benchmarks/bench_phase25.cpp)
    target_link_libraries(bamboviz_bench_phase25 PRIVATE bamboviz_render dawn::webgpu_dawn)

    add_executable(bamboviz_bench_phase35_buffers benchmarks/bench_phase35_buffers.cpp)
    target_link_libraries(bamboviz_bench_phase35_buffers PRIVATE bamboviz_render dawn::webgpu_dawn)

    if(BAMBOVIZ_ENABLE_ROS2)
        add_executable(bamboviz_test_publisher benchmarks/ros2_test_publisher.cpp)
        target_link_libraries(bamboviz_test_publisher PRIVATE bamboviz_ros2)

        add_executable(bamboviz_ros2_bench benchmarks/bench_ros2.cpp)
        target_link_libraries(bamboviz_ros2_bench PRIVATE bamboviz_ros2 dawn::webgpu_dawn)

        add_executable(bamboviz_kitti_publisher benchmarks/kitti_sequence_publisher.cpp)
        target_link_libraries(bamboviz_kitti_publisher PRIVATE bamboviz_ros2)
    endif()
endif()

# ── Automated Tests ─────────────────────────────────────────────────────────
if(BAMBOVIZ_BUILD_TESTS)
    enable_testing()
    add_executable(test_render_core tests/test_render_core.cpp)
    target_link_libraries(test_render_core PRIVATE bamboviz_render dawn::webgpu_dawn)
    add_test(NAME render_core COMMAND test_render_core)

    if(BAMBOVIZ_ENABLE_ROS2)
        add_executable(test_pointcloud2_parser tests/test_pointcloud2_parser.cpp)
        target_link_libraries(test_pointcloud2_parser PRIVATE bamboviz_ros2)
        add_test(NAME pointcloud2_parser COMMAND test_pointcloud2_parser)

        add_executable(test_ros2_integration tests/test_ros2_integration.cpp)
        target_link_libraries(test_ros2_integration PRIVATE bamboviz_ros2)
        add_test(NAME ros2_integration COMMAND test_ros2_integration)

        add_executable(test_correctness_audit tests/test_correctness_audit.cpp)
        target_link_libraries(test_correctness_audit PRIVATE bamboviz_ros2 dawn::webgpu_dawn)
        add_test(NAME correctness_audit COMMAND test_correctness_audit)
    endif()
endif()
