# 01. 개발 환경 검사 결과

> 모든 항목은 실제 명령어 출력 결과를 기준으로 기록하였다. (검사일: 2026-12-31)

## 1. 하드웨어 및 운영체제

| 항목 | 확인 결과 |
|---|---|
| **OS** | Ubuntu 24.04.5 LTS (Noble Numbat) |
| **Kernel** | `Linux 7.0.0-44-generic #44~24.04.1-Ubuntu SMP PREEMPT_DYNAMIC x86_64` |
| **CPU** | AMD Ryzen 7 9700X 8-Core Processor (8C / 16T, 1 Socket, NUMA node0: 0–15) |
| **RAM** | 30 GiB (측정 시점 가용 18 GiB, Swap 15 GiB) |
| **Display Server** | X11 (`DISPLAY=:0`, `WAYLAND_DISPLAY=`, `XDG_SESSION_TYPE=x11`) |

## 2. GPU 및 Vulkan 환경

| 항목 | 확인 결과 |
|---|---|
| **Discrete GPU** | **NVIDIA GeForce RTX 5070** (PCI `01:00.0`, 12,227 MiB VRAM) |
| **Integrated GPU** | AMD/ATI Device `13c0` (rev c5, PCI `0c:00.0`) |
| **NVIDIA Driver** | `595.99.02` (CUDA `13.2`, 측정 시점 Idle VRAM 3,847 MiB / 12,227 MiB 사용 중) |
| **Vulkan Loader** | `libvulkan1` / `libvulkan-dev` `1.3.275.0-1build1` |
| **Vulkan ICDs** | `/usr/share/vulkan/icd.d/nvidia_icd.json`, `radeon_icd.json`, `intel_icd.json`, `intel_hasvk_icd.json`, `nouveau_icd.json`, `lvp_icd.json`, `asahi_icd.json`, `gfxstream_vk_icd.json`, `virtio_icd.json` |
| **참고 (`vulkaninfo` / `glxinfo`)** | 미설치 (`command not found`). Dawn 어댑터 열거 및 정보 조회로 실제 Vulkan 장치 검증 수행 예정. |

## 3. 컴파일러, 빌드 도구 및 ROS2

| 도구 | 버전 / 상태 |
|---|---|
| **GCC / G++** | `gcc (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0` |
| **Clang / Clang++** | 미설치 |
| **CMake** | `3.28.3` |
| **Make** | `4.3` |
| **Ninja** | 미설치 (GNU Make 사용) |
| **Git** | `2.43.0` |
| **Python 3** | `3.12.3` (`matplotlib`, `numpy` 사용 가능; `pandas` 미설치 → `csv`/`json`/`numpy` 사용) |
| **pkg-config** | `1.8.1` |
| **ROS2** | **ROS2 Jazzy Jalisco** (`/opt/ros/jazzy`, `ROS_DISTRO=jazzy`) |
| **colcon** | 설치됨 |

## 4. 설치된 주요 개발 라이브러리

| 패키지 / pkg-config | 버전 / 상태 |
|---|---|
| `libeigen3-dev` (`eigen3`) | `3.4.0` |
| `libglfw3-dev` (`glfw3`) | `3.3.10` (단, BamboUI는 GLFW `3.4`를 정적 벤더링) |
| `libvulkan-dev` (`vulkan`) | `1.3.275` |
| `libfreetype-dev` (`freetype2`) | `26.1.20` (pkg-config) / `2.13.2` (apt) |
| `libicu-dev` (`icu-uc`, `icu-i18n`) | `74.2` |
| `libwebp` | `1.3.2` |
| `libtiff-4` | `4.5.1` |
| `libharfbuzz-dev` (`harfbuzz`) | 시스템 미설치 — BamboUI의 `BambooVendored.cmake`가 HarfBuzz `8.5.0`을 정적 빌드 |
| `libwayland-dev` | `1.22.0-2.1build1` (현재 세션이 X11이므로 `-DBAMBOO_WAYLAND=OFF`로 빌드) |
| `libx11-dev`, `libxcb1-dev`, `libxrandr-dev`, `libxinerama-dev`, `libxcursor-dev`, `libxi-dev` | 설치됨 |
| `libdbus-1-dev`, `libglib2.0-dev`, `libpng-dev` | 설치됨 |
| `libglm-dev` | 미설치 (Eigen3 사용으로 불필요) |

## 5. 프로파일링 도구

| 도구 | 상태 | 비고 |
|---|---|---|
| `perf` | 설치됨 | CPU 핫스팟 / 사이클 분석 가능 |
| `nsys` (Nsight Systems) | 설치됨 | CPU/GPU 타임라인 분석 가능 |
| `nvidia-smi` | 설치됨 | GPU 사용률(%) 및 VRAM(MiB) 샘플링 가능 |
| `ncu`, `renderdoccmd`, `tracy-profiler`, `valgrind` | 미설치 | |
| **Dawn TimestampQuery** | 패치로 활성화 예정 | 실제 GPU 실행 시간(ns) 측정용 |

## 6. 고정된 외부 라이브러리 버전

| 라이브러리 | 버전 / 커밋 | 라이선스 |
|---|---|---|
| **BamboUI** | `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` (`VERSION`: `0.0.1`, 태그 `v0.0.1`: `31312959`) | Apache-2.0 |
| **Dawn** (BamboUI 자동 다운로드) | `5d740418dea3c204d82fc369305bd5f8c76f1d49` (`ubuntu-latest-Release`) | BSD-3-Clause |
| **GLFW** (BamboUI vendored) | `3.4` | zlib/libpng |
| **FreeType** (BamboUI vendored) | `2.13.3` | FTL / GPLv2 |
| **HarfBuzz** (BamboUI vendored) | `8.5.0` | Old MIT |
