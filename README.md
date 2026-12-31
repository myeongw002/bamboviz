# README.md — bamboviz

기존 RViz2(Qt + OGRE)와 완전히 독립적인 Clean-room 구현을 목표로 하는 **C++20 + BamboUI + WebGPU (Dawn/Vulkan)** 기반 차세대 ROS2 시각화 도구입니다.  
현재 저장소는 **Phase 0(분석·설계) → Phase 1(렌더링 PoC) → Phase 2(PointCloud 벤치마크) → Phase 2.5(UI 스케일링·벤치마크 감사) → Phase 3(ROS2 Jazzy 연동) → Phase 3.5(정확성 감사·병목 규명·공정 RViz2 비교)** 단계까지 완료되었습니다 (`CONDITIONAL GO`).

> [!IMPORTANT]
> **Phase 3 (`docs/14`) 수치 정정**: Phase 3.5에서 `ExternalDawnSurface` 60 Hz 애니메이션 정체 버그(`0.053 FPS`)를 적발·수정하고 공정 조건으로 재측정했습니다. 최신 비교 수치는 [docs/20_rviz2_fair_comparison.md](docs/20_rviz2_fair_comparison.md) 및 [docs/23_phase_3_5_summary.md](docs/23_phase_3_5_summary.md)를 참조하세요.

## 핵심 특징
- **Clean-room 아키텍처**: RViz2 내부 소스코드를 전혀 사용하지 않으며 Qt / OGRE 의존성 제거
- **독립 렌더링 코어 (`bamboviz_render`)**: BamboUI 및 ROS2 의존성 **0개** (C++20, Eigen3, Dawn WebGPU)
- **단일 Dawn Device 공유 (Option C)**: 최소 패치(`patches/bamboui_custom_dawn_surface.patch`)로 BamboUI와 동일한 `WGPUDevice`/`WGPUQueue`/`WGPUCommandEncoder` 공유, `Depth32Float` + Compute Shader + `TimestampQuery` + Adapter 정보 노출 + Zero-copy 합성 달성
- **전역 UI 스케일링 (`bamboviz_ui_theme`)**: `Auto`(XRandR DPI 감지, 이중 스케일링 방지), `100%`–`250%`, `Ctrl +/-/0`, `--ui-scale`, `~/.config/bamboviz/config.json` 저장
- **ROS2 Jazzy 선택적 빌드 (`BAMBOVIZ_ENABLE_ROS2`)**:
  - 별도 `SingleThreadedExecutor` 스레드 + Worker 스레드 + Latest-Frame 덮어쓰기 슬롯
  - Topic 탐색, QoS 프리셋(`Auto`, `SensorData`, `Reliable`, `BestEffort`, `TransientLocal`) 및 불일치 경고
  - `PointCloud2` **Direct / Generic Dual-Path** + 7종 Color Mode + 4종 Colormap + Invert (재업로드 0)
  - `tf2_ros::Buffer` / `TransformListener` + Exact Stamp 조회 & 명시적 `FALLBACK (Latest TF)` 경고 + GPU Vertex 변환
- **고정 라이브러리 버전**:
  - BamboUI `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` (Apache-2.0)
  - Dawn `5d740418dea3c204d82fc369305bd5f8c76f1d49` (BSD-3-Clause)
  - Eigen3 `3.4.0` (MPL2)

## 시스템 요구사항
- Ubuntu 24.04 LTS (x86_64)
- GCC 13+ (C++20), CMake 3.22+, Make
- Vulkan 지원 GPU 및 드라이버 (검증 환경: NVIDIA GeForce RTX 5070, Driver `595.99.02`)
- `libeigen3-dev`, `libvulkan-dev`, `libfreetype-dev`, `libicu-dev`, X11 개발 헤더
- (선택) ROS2 Jazzy (`rclcpp`, `sensor_msgs`, `tf2`, `tf2_ros`, `tf2_eigen`)

## 빌드 방법
```bash
# 1) BamboUI 빌드 (Dawn 자동 다운로드 + 패치 적용 상태)
cmake -S third_party/bamboui -B third_party/bamboui/build -DCMAKE_BUILD_TYPE=Release -DBAMBOO_WAYLAND=OFF
cmake --build third_party/bamboui/build -j$(nproc) --target bamboo

# 2) bamboviz 빌드 (ROS2 비활성 / 독립 빌드)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBAMBOVIZ_ENABLE_ROS2=OFF
cmake --build build -j$(nproc)

# 3) bamboviz 빌드 (ROS2 Jazzy 통합 빌드)
source /opt/ros/jazzy/setup.bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBAMBOVIZ_ENABLE_ROS2=ON
cmake --build build -j$(nproc)
```

## 실행 및 테스트
```bash
# 전체 자동 테스트 (render_core, pointcloud2_parser, ros2_integration, correctness_audit)
ctest --test-dir build --output-on-failure -V

# Dawn 단독 실행 + 1M LiDAR 스냅샷 저장
./build/bamboviz_standalone --points 1000000 --ppm results/standalone_1M.ppm

# BamboUI 통합 GUI 실행 (UI Scale / ROS2 토픽 지정 가능)
./build/bamboviz_app --points 1000000 --ui-scale 1.5
./build/bamboviz_app --ros-topic /points_raw --fixed-frame map
```

## 벤치마크 및 그래프 생성
```bash
# Phase 2 원본 벤치마크 (결과 보존: results/)
./build/bamboviz_bench --output-dir results --warmup 2 --duration 5 --repeats 3 --suite core --csv-name benchmark_raw.csv
python3 scripts/plot_benchmarks.py --input-dir results --output-dir results/plots

# Phase 2.5 Audit 벤치마크 (results/phase_2_5/)
./build/bamboviz_phase25_bench --output-dir results/phase_2_5 --warmup 2 --duration 6 --repeats 3

# Phase 3 ROS2 + RViz2 블랙박스 비교 (results/phase_3/, results/rviz2_comparison/)
bash scripts/run_phase3_and_rviz2.sh all
python3 scripts/plot_phase25_and_3.py
# Phase 3.5 공정 RViz2 비교 / Soak / 그래프 16종 (results/phase_3_5/)
bash scripts/phase35_rviz2_fair.sh 3 5 20
bash scripts/phase35_soak.sh 1800 5   # 30분 연속 Soak
python3 scripts/plot_phase35.py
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
- [docs/07_roadmap.md](docs/07_roadmap.md) — 향후 개발 로드맵 (Phase 4+)
- [docs/08_ui_scaling.md](docs/08_ui_scaling.md) — Phase 2.5-A UI 스케일링 및 가독성 개선
- [docs/09_benchmark_audit.md](docs/09_benchmark_audit.md) — Phase 2.5-B 벤치마크 감사 및 비동기 Staging 분석
- [docs/10_ros2_architecture.md](docs/10_ros2_architecture.md) — Phase 3-A ROS2 Jazzy 아키텍처
- [docs/11_pointcloud2_pipeline.md](docs/11_pointcloud2_pipeline.md) — Phase 3-B PointCloud2 Direct/Generic 파이프라인
- [docs/12_tf2_integration.md](docs/12_tf2_integration.md) — Phase 3-C TF2 좌표 변환 및 Fixed Frame
- [docs/13_ros2_benchmark.md](docs/13_ros2_benchmark.md) — Phase 3-D ROS2 실시간 벤치마크 및 안정성 검증
- [docs/14_rviz2_comparison.md](docs/14_rviz2_comparison.md) — Phase 3-E RViz2 최초 비교 (**원본 보존; CPU 수치는 Phase 3.5에서 정정**)
- [docs/15_correctness_audit.md](docs/15_correctness_audit.md) — Phase 3.5-A TF2/Epoch/Atomic Commit 감사
- [docs/16_message_tracking.md](docs/16_message_tracking.md) — Phase 3.5-B T1–T12 메시지 추적 및 회계
- [docs/17_ros2_bottleneck_analysis.md](docs/17_ros2_bottleneck_analysis.md) — Phase 3.5-C `0.053 FPS` 버그 규명·Ablation·DDS/QoS
- [docs/18_gpu_buffer_validation.md](docs/18_gpu_buffer_validation.md) — Phase 3.5-D GPU 버퍼 검증 (`SyncStagingDoubleBuffer` 확정)
- [docs/19_kitti_sequence_validation.md](docs/19_kitti_sequence_validation.md) — Phase 3.5-E 실제 64채널 KITTI Odometry 검증
- [docs/20_rviz2_fair_comparison.md](docs/20_rviz2_fair_comparison.md) — Phase 3.5-F 공정한 RViz2 비교 및 Phase 3 정정
- [docs/21_memory_stability.md](docs/21_memory_stability.md) — Phase 3.5-G 180 s Soak 및 ASan/UBSan/TSan 검증
- [docs/22_startup_analysis.md](docs/22_startup_analysis.md) — Phase 3.5-H `libX11` Startup 최적화 및 UI 상태 분석
- [docs/23_phase_3_5_summary.md](docs/23_phase_3_5_summary.md) — Phase 3.5 종합 요약 및 `CONDITIONAL GO` 판정
