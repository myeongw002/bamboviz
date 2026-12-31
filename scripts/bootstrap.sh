#!/usr/bin/env bash
set -euo pipefail

BAMBOVIZ_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BAMBOUI_ROOT="${BAMBOUI_ROOT:-${BAMBOVIZ_ROOT}/third_party/bamboui}"
BAMBOUI_REPO="${BAMBOUI_REPO:-https://github.com/Scrakk-Team/bamboui.git}"
BAMBOUI_COMMIT="565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7"
DAWN_TAG="5d740418dea3c204d82fc369305bd5f8c76f1d49"
PATCH_DIR="${BAMBOVIZ_ROOT}/patches/bamboui"

SKIP_BUILD=0
JOBS="$(nproc 2>/dev/null || echo 4)"
for arg in "$@"; do
    case "$arg" in
        --skip-build) SKIP_BUILD=1 ;;
        --help|-h)
            echo "Usage: ./scripts/bootstrap.sh [--skip-build]"
            echo "Environment overrides: BAMBOUI_ROOT, BAMBOUI_REPO"
            exit 0
            ;;
        *) echo "[bootstrap] Unknown option: $arg" >&2; exit 1 ;;
    esac
done

echo "=== bamboviz bootstrap ==="
echo "OS/Arch : $(uname -s) $(uname -m)"
echo "Repo    : ${BAMBOVIZ_ROOT}"
echo "BamboUI : ${BAMBOUI_ROOT} (pinned ${BAMBOUI_COMMIT})"
echo "Dawn    : ${DAWN_TAG} (fetched by BamboUI CMake)"

# 1. Tool checks
MISSING_TOOLS=()
for tool in git cmake g++ pkg-config; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        MISSING_TOOLS+=("$tool")
    fi
done
if (( ${#MISSING_TOOLS[@]} > 0 )); then
    echo "[bootstrap] ERROR: missing required tools: ${MISSING_TOOLS[*]}" >&2
    echo "Install on Ubuntu 24.04:" >&2
    echo "  sudo apt update && sudo apt install -y build-essential cmake git pkg-config" >&2
    exit 1
fi

CMAKE_VER="$(cmake --version | head -n 1 | awk '{print $3}')"
CMAKE_MAJOR="$(echo "$CMAKE_VER" | cut -d. -f1)"
CMAKE_MINOR="$(echo "$CMAKE_VER" | cut -d. -f2)"
if (( CMAKE_MAJOR < 3 || (CMAKE_MAJOR == 3 && CMAKE_MINOR < 22) )); then
    echo "[bootstrap] ERROR: CMake >= 3.22 required (found ${CMAKE_VER})" >&2
    exit 1
fi

# 2. System library checks (guidance only — never modifies system packages or drivers)
MISSING_PKGS=()
check_pkg() {
    local pc="$1"; local apt="$2"
    if ! pkg-config --exists "$pc" 2>/dev/null; then
        MISSING_PKGS+=("$apt")
    fi
}
check_pkg "eigen3" "libeigen3-dev"
check_pkg "vulkan" "libvulkan-dev"
check_pkg "freetype2" "libfreetype-dev"
check_pkg "icu-uc" "libicu-dev"
check_pkg "x11" "libx11-dev"
check_pkg "xrandr" "libxrandr-dev"
check_pkg "xi" "libxi-dev"
check_pkg "xcursor" "libxcursor-dev"
check_pkg "xinerama" "libxinerama-dev"
check_pkg "gio-2.0" "libglib2.0-dev"

if (( ${#MISSING_PKGS[@]} > 0 )); then
    echo "[bootstrap] WARNING: missing recommended system dev packages: ${MISSING_PKGS[*]}" >&2
    echo "Install on Ubuntu 24.04 with:" >&2
    echo "  sudo apt update && sudo apt install -y ${MISSING_PKGS[*]}" >&2
fi

# 3. Clone pinned BamboUI if absent
if [[ ! -d "${BAMBOUI_ROOT}/.git" ]]; then
    if [[ -d "${BAMBOUI_ROOT}" && -n "$(ls -A "${BAMBOUI_ROOT}" 2>/dev/null)" ]]; then
        echo "[bootstrap] ERROR: ${BAMBOUI_ROOT} exists and is not a git repo; refusing to overwrite." >&2
        exit 1
    fi
    mkdir -p "$(dirname "${BAMBOUI_ROOT}")"
    echo "[bootstrap] Cloning BamboUI from ${BAMBOUI_REPO}..."
    git clone "${BAMBOUI_REPO}" "${BAMBOUI_ROOT}"
fi

# 4. Verify commit (do not destroy uncommitted user modifications)
CUR_COMMIT="$(git -C "${BAMBOUI_ROOT}" rev-parse HEAD)"
if [[ "${CUR_COMMIT}" != "${BAMBOUI_COMMIT}" ]]; then
    if [[ -n "$(git -C "${BAMBOUI_ROOT}" status --porcelain)" ]]; then
        echo "[bootstrap] ERROR: BamboUI is at ${CUR_COMMIT} (expected ${BAMBOUI_COMMIT}) with local edits." >&2
        echo "Refusing to overwrite. Clean or relocate ${BAMBOUI_ROOT} and re-run." >&2
        exit 1
    fi
    echo "[bootstrap] Checking out pinned commit ${BAMBOUI_COMMIT}..."
    git -C "${BAMBOUI_ROOT}" fetch origin "${BAMBOUI_COMMIT}" || true
    git -C "${BAMBOUI_ROOT}" checkout "${BAMBOUI_COMMIT}"
fi

# 5. Apply modular patches idempotently
shopt -s nullglob
PATCHES=("${PATCH_DIR}"/[0-9][0-9][0-9][0-9]-*.patch)
shopt -u nullglob
if (( ${#PATCHES[@]} == 0 )); then
    echo "[bootstrap] ERROR: no patches found under ${PATCH_DIR}" >&2
    exit 1
fi

for p in "${PATCHES[@]}"; do
    pname="$(basename "$p")"
    if git -C "${BAMBOUI_ROOT}" apply --reverse --check "$p" >/dev/null 2>&1; then
        echo "[patch] already applied : ${pname}"
    elif git -C "${BAMBOUI_ROOT}" apply --check "$p" >/dev/null 2>&1; then
        git -C "${BAMBOUI_ROOT}" apply "$p"
        echo "[patch] applied         : ${pname}"
    else
        echo "[patch] CONFLICT        : ${pname}" >&2
        echo "Check 'git -C ${BAMBOUI_ROOT} status' and ensure commit is ${BAMBOUI_COMMIT}." >&2
        exit 1
    fi
done

if (( SKIP_BUILD == 1 )); then
    echo "[bootstrap] --skip-build set; source & patches are ready."
    exit 0
fi

# 6. Build BamboUI (X11 backend, fetches pinned Dawn if not already present)
echo "[bootstrap] Configuring and building BamboUI (target: bamboo, -j${JOBS})..."
cmake -S "${BAMBOUI_ROOT}" -B "${BAMBOUI_ROOT}/build" \
    -DCMAKE_BUILD_TYPE=Release \
    -DBAMBOO_WAYLAND=OFF
cmake --build "${BAMBOUI_ROOT}/build" -j"${JOBS}" --target bamboo

if [[ ! -f "${BAMBOUI_ROOT}/build/libbamboo.so" ]]; then
    echo "[bootstrap] ERROR: expected ${BAMBOUI_ROOT}/build/libbamboo.so after build." >&2
    exit 1
fi

echo "=== bootstrap complete ==="
echo "Next step: ./scripts/build.sh --release   (or add --ros2 after sourcing /opt/ros/jazzy/setup.bash)"
