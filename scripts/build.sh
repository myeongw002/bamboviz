#!/usr/bin/env bash
set -euo pipefail

BAMBOVIZ_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BAMBOVIZ_BUILD_DIR:-${BAMBOVIZ_ROOT}/build}"
BUILD_TYPE="Release"
ENABLE_ROS2="OFF"
BUILD_GUI="ON"
BUILD_TESTS="ON"
BUILD_BENCHMARKS="ON"
BUILD_EXAMPLES="ON"
CLEAN=0
JOBS="$(nproc 2>/dev/null || echo 4)"

for arg in "$@"; do
    case "$arg" in
        --release)    BUILD_TYPE="Release" ;;
        --debug)      BUILD_TYPE="Debug" ;;
        --ros2)       ENABLE_ROS2="ON" ;;
        --headless)   BUILD_GUI="OFF"; BUILD_EXAMPLES="OFF" ;;
        --tests)      BUILD_TESTS="ON" ;;
        --no-tests)   BUILD_TESTS="OFF" ;;
        --benchmarks) BUILD_BENCHMARKS="ON" ;;
        --no-benchmarks) BUILD_BENCHMARKS="OFF" ;;
        --examples)   BUILD_EXAMPLES="ON" ;;
        --no-examples) BUILD_EXAMPLES="OFF" ;;
        --clean)      CLEAN=1 ;;
        --help|-h)
            cat << EOF
Usage: ./scripts/build.sh [options]
  --release         Build in Release mode (default)
  --debug           Build in Debug mode
  --ros2            Enable ROS 2 integration (requires sourced setup.bash)
  --headless        Disable BamboUI GUI and examples (build core/CLI only)
  --tests           Build automated tests (default ON)
  --benchmarks      Build benchmark executables (default ON)
  --examples        Build standalone examples (default ON when GUI enabled)
  --clean           Remove build directory before configuring
Environment overrides: BAMBOVIZ_BUILD_DIR, BAMBOUI_ROOT, DAWN_ROOT
EOF
            exit 0
            ;;
        *) echo "[build] Unknown option: $arg" >&2; exit 1 ;;
    esac
done

if (( CLEAN == 1 )) && [[ -d "${BUILD_DIR}" ]]; then
    rm -rf "${BUILD_DIR}"
fi

if [[ "${ENABLE_ROS2}" == "ON" ]]; then
    if [[ -z "${AMENT_PREFIX_PATH:-}" ]]; then
        if [[ -f /opt/ros/jazzy/setup.bash ]]; then
            set +u
            source /opt/ros/jazzy/setup.bash
            set -u
        else
            echo "[build] ERROR: --ros2 requested but ROS 2 environment is not sourced." >&2
            exit 1
        fi
    fi
fi

EXTRA_CMAKE=()
if [[ -n "${BAMBOUI_ROOT:-}" ]]; then EXTRA_CMAKE+=("-DBAMBOUI_ROOT=${BAMBOUI_ROOT}"); fi
if [[ -n "${DAWN_ROOT:-}" ]]; then EXTRA_CMAKE+=("-DDAWN_ROOT=${DAWN_ROOT}"); fi

echo "=== bamboviz build (${BUILD_TYPE}, ROS2=${ENABLE_ROS2}, GUI=${BUILD_GUI}, Examples=${BUILD_EXAMPLES}) ==="
cmake -S "${BAMBOVIZ_ROOT}" -B "${BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
    -DBAMBOVIZ_ENABLE_ROS2="${ENABLE_ROS2}" \
    -DBAMBOVIZ_BUILD_GUI="${BUILD_GUI}" \
    -DBAMBOVIZ_BUILD_TESTS="${BUILD_TESTS}" \
    -DBAMBOVIZ_BUILD_BENCHMARKS="${BUILD_BENCHMARKS}" \
    -DBAMBOVIZ_BUILD_EXAMPLES="${BUILD_EXAMPLES}" \
    "${EXTRA_CMAKE[@]}"

cmake --build "${BUILD_DIR}" -j"${JOBS}"
echo "=== Build complete: ${BUILD_DIR} ==="
