#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BAMBOUI_DIR="${REPO_ROOT}/third_party/bamboui"
BAMBOUI_COMMIT="565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7"
PATCH_FILE="${REPO_ROOT}/patches/bamboui_custom_dawn_surface.patch"

if [[ ! -d "${BAMBOUI_DIR}/.git" ]]; then
    mkdir -p "${REPO_ROOT}/third_party"
    git clone https://github.com/Scrakk-Team/bamboui.git "${BAMBOUI_DIR}"
fi

git -C "${BAMBOUI_DIR}" fetch origin "${BAMBOUI_COMMIT}" || true
git -C "${BAMBOUI_DIR}" checkout "${BAMBOUI_COMMIT}"

if git -C "${BAMBOUI_DIR}" apply --check "${PATCH_FILE}" 2>/dev/null; then
    git -C "${BAMBOUI_DIR}" apply "${PATCH_FILE}"
    echo "Applied ${PATCH_FILE}"
else
    echo "Patch already applied or conflicts detected; check 'git -C ${BAMBOUI_DIR} status'."
fi
