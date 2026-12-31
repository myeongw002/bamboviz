cmake_minimum_required(VERSION 3.22)
project(minimal_dawn_surface LANGUAGES CXX)

if(POLICY CMP0144)
    cmake_policy(SET CMP0144 NEW)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

# Locate BamboUI & Dawn (works both standalone and when added from root CMakeLists.txt).
if(NOT DEFINED BAMBOUI_ROOT)
    if(DEFINED ENV{BAMBOUI_ROOT})
        set(BAMBOUI_ROOT "$ENV{BAMBOUI_ROOT}")
    else()
        set(BAMBOUI_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/bamboui")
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
if(NOT EXISTS "${BAMBOUI_LIB}")
    message(FATAL_ERROR "libbamboo.so not found at ${BAMBOUI_LIB}. Run ./scripts/bootstrap.sh first.")
endif()

set(DAWN_CMAKE_DIR "${DAWN_ROOT}/lib64/cmake/Dawn")
if(NOT EXISTS "${DAWN_CMAKE_DIR}/DawnConfig.cmake")
    set(DAWN_CMAKE_DIR "${DAWN_ROOT}/lib/cmake/Dawn")
endif()
if(NOT EXISTS "${DAWN_CMAKE_DIR}/DawnConfig.cmake")
    message(FATAL_ERROR "DawnConfig.cmake not found under ${DAWN_ROOT}.")
endif()
find_package(Dawn CONFIG REQUIRED PATHS "${DAWN_CMAKE_DIR}" NO_DEFAULT_PATH)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/cube.wgsl" CUBE_WGSL_CONTENT)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cube_shader.hpp.in"
    "${CMAKE_CURRENT_BINARY_DIR}/cube_shader.hpp"
    @ONLY)

if(NOT TARGET bamboui_shared)
    add_library(bamboui_shared SHARED IMPORTED)
    set_target_properties(bamboui_shared PROPERTIES
        IMPORTED_LOCATION "${BAMBOUI_LIB}"
        INTERFACE_INCLUDE_DIRECTORIES "${BAMBOUI_ROOT}/include")
endif()

add_executable(minimal_dawn_surface main.cpp)
target_include_directories(minimal_dawn_surface
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}"
    SYSTEM PRIVATE "${DAWN_ROOT}/include")
target_link_libraries(minimal_dawn_surface PRIVATE bamboui_shared dawn::webgpu_dawn)
set_target_properties(minimal_dawn_surface PROPERTIES
    BUILD_RPATH "${BAMBOUI_BUILD_DIR}"
    INSTALL_RPATH "${BAMBOUI_BUILD_DIR}")
