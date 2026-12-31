# bamboviz — BamboUI + WebGPU (Dawn/Vulkan) 차세대 ROS2 시각화 도구

기존 RViz2(Qt + OGRE)와 완전히 독립적인 Clean-room 구현을 목표로 하는 고성능 ROS2 시각화 프로젝트입니다.  
현재 저장소는 **Phase 0(분석·설계) → Phase 1(최소 렌더링 PoC) → Phase 2(PointCloud 성능 벤치마크)** 완료 단계입니다.

## 핵심 특징
- **Clean-room 아키텍처**: RViz2 내부 소스코드를 전혀 사용하지 않으며 Qt / OGRE 의존성 제거
- **독립 렌더링 코어 (`bamboviz_render`)**: BamboUI 및 ROS2 의존성 **0개** (C++20, Eigen3, Dawn WebGPU)
- **단일 Dawn Device 공유 (Option C)**: 최소 패치(`patches/bamboui_custom_dawn_surface.patch`)로 BamboUI와 동일한 `WGPUDevice`/`WGPUQueue`/`WGPUCommandEncoder` 공유, `Depth32Float` + Compute Shader + `TimestampQuery` + Zero-copy 합성 달성
- **이벤트 기반 렌더링**: 정적 씬 Idle 상태에서 `0.00%` CPU 유지
- **고정 라이브러리 버전**:
  - BamboUI `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` (Apache-2.0)
  - Dawn `5d740418dea3c204d82fc369305bd5f8c76f1d49` (BSD-3-Clause)
  - Eigen3 `3.4.0` (MPL2)

## 시스템 요구사항
- Ubuntu 24.04 LTS (x86_64)
- GCC 13+ (C++20), CMake 3.22+, Make
- Vulkan 지원 GPU 및 드라이버 (검증 환경: NVIDIA GeForce RTX 5070, Driver `595.99.02`)
- `libeigen3-dev`, `libvulkan-dev`, `libfreetype-dev`, `libicu-dev`, X11 개발 헤더
- (향후 Phase 3+) ROS2 Jazzy

## 빌드 방법
```bash
# 1) BamboUI 빌드 (Dawn 자동 다운로드 + 패치 적용 상태)
cmake -S third_party/bamboui -B third_party/bamboui/build -DCMAKE_BUILD_TYPE=Release -DBAMBOO_WAYLAND=OFF
cmake --build third_party/bamboui/build -j$(nproc) --target bamboo

# 2) bamboviz 빌드
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

## 실행 및 테스트
```bash
# Phase 1 자동 검증 테스트 (Hardware GPU, Depth AB/BA, Compute, Buffer Reuse, Resize, TimestampQuery)
ctest --test-dir build --output-on-failure -V

# Dawn 단독 실행 + 1M LiDAR 스냅샷 저장
./build/bamboviz_standalone --points 1000000 --ppm results/standalone_1M.ppm

# BamboUI 통합 GUI 실행 (X11/Wayland 필요)
DISPLAY=:0 ./build/bamboviz_app --points 1000000
```

## 벤치마크 실행 및 그래프 생성
```bash
# 전체 7개 벤치마크 스위트 (Standalone)
./build/bamboviz_bench --output-dir results --warmup 2 --duration 5 --repeats 3 --suite core --csv-name benchmark_raw.csv

# 1M 포인트 30초×3회 대표 비교 (Standalone vs BamboUI)
./build/bamboviz_bench --output-dir results --warmup 5 --duration 30 --repeats 3 --suite single1m --csv-name standalone_1M_30s.csv
DISPLAY=:0 ./build/bamboviz_app --points 1000000 --bench-warmup 5 --bench-duration 30 --bench-csv results/bamboui_1M_30s.csv

# 그래프 생성
python3 scripts/plot_benchmarks.py --input-dir results --output-dir results/plots
```

## 문서 목차
- [AGENTS.md](AGENTS.md) — 개발 원칙 및 Clean-room 규칙
- [PROJECT_STATUS.md](PROJECT_STATUS.md) — 현재 진행 상태 및 인수인계 요약
- [docs/01_environment.md](docs/01_environment.md) — 시스템·GPU·도구 환경 검사
- [docs/02_bamboui_analysis.md](docs/02_bamboui_analysis.md) — BamboUI 소스코드 분석 및 선행 조사 검증
- [docs/03_architecture.md](docs/03_architecture.md) — 시스템/스레드/생명주기 아키텍처 설계
- [docs/04_architecture_decisions.md](docs/04_architecture_decisions.md) — 대안 비교 및 ADR
- [docs/05_rendering_poc.md](docs/05_rendering_poc.md) — Phase 1 Rendering PoC 검증 결과
- [docs/06_benchmark.md](docs/06_benchmark.md) — Phase 2 PointCloud 성능 벤치마크 분석
- [docs/07_roadmap.md](docs/07_roadmap.md) — 향후 ROS2 통합 로드맵
