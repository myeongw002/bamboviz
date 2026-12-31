# PROJECT_STATUS.md

## Current Phase
- **Phase 0, 1, 2, 2.5, 3 완료** (다음: Phase 4 추가 3D Displays / URDF / Object Selection / 30분 Soak & Sanitizer 검증)
- **프로젝트 경로**: `/home/myungw00/PROJECT/bamboviz` (GitHub: `https://github.com/myeongw002/bamboviz`, Branch: `main`)
- **최종 기술 판정**: **GO** (BamboUI + Custom Dawn Renderer 공유 디바이스 + ROS2 Jazzy `bamboviz_ros2` 분리 구조)

## Completed Tasks
- [x] **Phase 0–2**: 환경 검사, BamboUI `565f68d6` 분석, Option C (`ExternalDawnSurface`) 최소 패치, Rendering PoC, Phase 2 PointCloud 벤치마크 (`results/` 원본 보존, `docs/01`–`07`)
- [x] **Phase 2.5-A (UI 스케일링 & 가독성)**: `bamboviz_ui_theme` (`Auto`/XRandR DPI 감지, `100%`–`250%`, `Ctrl +/-/0`, `--ui-scale`, JSON 저장), `400px` 리사이즈·접기·스크롤 Dark Sidebar, 6개 섹션, `adapter_name` 노출 패치, 스크린샷 검수 (`docs/08_ui_scaling.md`, `results/ui/`)
- [x] **Phase 2.5-B (벤치마크 Audit & 비동기 Staging)**: Upload 희석 오류 수정(`up_per_frame` vs `up_per_actual_upload` + P50/P95/P99/Max), `SlotState` 기반 논블로킹 `AsyncStagingDoubleBuffer`/`TripleBuffer`, `PipelineCounters`, 동적 3모드 비교 (`docs/09_benchmark_audit.md`, `results/phase_2_5/audit_benchmark.csv`, 그래프 2종)
- [x] **Phase 3-A/B/C (ROS2 Jazzy / PointCloud2 / TF2)**: `BAMBOVIZ_ENABLE_ROS2` 선택 빌드, 3-스레드(`Main`/`Executor`/`Worker`), Topic 탐색, QoS 프리셋 및 불일치 경고, Direct/Generic Dual-Path(20/20 테스트 PASS), 7 Color Mode + 4 Colormap + Invert(재업로드 0), `tf2_ros` Exact Stamp 조회 + `FALLBACK (Latest TF)` 경고 (`docs/10`–`12`)
- [x] **Phase 3-D (ROS2 실시간 벤치마크 & 안정성)**: KITTI 실데이터(1.78M) + 합성 6종(`100K/500K/1M@10Hz`, `1M@30Hz`, `Static_2M`, `Overload_2M_60Hz`) 측정, 그래프 2종 생성, 5회 연속 통합 테스트 + 60초 `1M@10Hz` Soak + Publisher 중단/재시작 테스트 PASS (`docs/13_ros2_benchmark.md`, `results/phase_3/`)
- [x] **Phase 3-E (RViz2 최초 블랙박스 비교)**: Reliable QoS 완전 일치(불일치 경고 0건), 교차 순서 `n=3` 반복, `bamboviz` vs `/opt/ros/jazzy/bin/rviz2` 비교 및 그래프 생성 (`docs/14_rviz2_comparison.md`, `results/rviz2_comparison/`)

## Current Architecture
- **Option C**: 단일 Dawn `wgpu::Device` / `wgpu::Queue` / `wgpu::CommandEncoder` 공유 (`Depth32Float`, `TimestampQuery`, 최대 512 MiB SSBO, `adapter_name`/`backend` 조회)
- `bamboviz_render` & `bamboviz_ui_theme`: **BamboUI 및 ROS2 의존성 0개**
- `bamboviz_ros2`: `BAMBOVIZ_ENABLE_ROS2=ON`일 때만 빌드 (`rclcpp`, `sensor_msgs`, `tf2`, `tf2_ros`, `tf2_eigen`)

## Key Measured Results (RTX 5070 / Vulkan / Release)
- **Phase 2.5 Audit (`1M @ 20 Hz Mutated`, `n=3`)**:
  - `PersistentWriteBuffer`: `up_per_frame=0.0257 ms` vs **`actual_upload=3.727 ms`** (145× 과소평가 정정)
  - `SyncStagingDoubleBuffer`: `actual_upload=0.996 ms` (`cpu=8.7%`, `fps=3,245.6`)
  - `AsyncStagingDoubleBuffer` / `TripleBuffer`: `actual_upload=1.013 / 1.003 ms`, **`med_frame=0.009 ms`** (논블로킹)
- **Phase 3 ROS2 (`results/phase_3/ros2_bench.csv`)**:
  - `KITTI_RealScan_10Hz` (1.78M, Direct): `rx/up=6.0 Hz`, `fps=5,202.6`, `gpu=0.142 ms`, `parse=0.042 ms`, `upload=1.709 ms`, `lat_sub_med=3.25 ms`, `lat_gpu_med=4.76 ms`
  - `Synthetic_1M_10Hz` (Direct): `rx=7.1 Hz`, `up=6.7 Hz`, `fps=3,570.5`, `gpu=0.223 ms`, `parse=0.036 ms`, `upload=0.984 ms`, `lat_sub_med=2.37 ms`
  - `Synthetic_1M_30Hz` (Direct): `rx=19.3 Hz`, `up=17.9 Hz`, `fps=3,414.3`, `gpu=0.224 ms`, `parse=0.039 ms`, `upload=0.972 ms`, `lat_sub_med=2.34 ms`
  - `Overload_2M_60Hz` (Direct): `rx=53.9 Hz`, `up=46.5 Hz`, `repl=0.0%`, `fps=1,298.7`, `gpu=0.411 ms`, `lat_sub_med=5.47 ms`
- **RViz2 Black-box Comparison (`Reliable`, `n=3`, `results/rviz2_comparison/rviz2_vs_bamboviz.csv`)**:
  - `Static_1M`: CPU **0.96% vs 7.49%** (**7.8×↓**), RSS **183.9 vs 355.2 MiB** (**1.9×↓**), PSS **117.1 vs 261.4 MiB** (**2.2×↓**)
  - `Dynamic_1M_10Hz`: CPU **1.93% vs 47.58%** (**24.6×↓**), RSS **219.7 vs 430.9 MiB** (**2.0×↓**), PSS **152.8 vs 333.6 MiB** (**2.2×↓**)
  - `Dynamic_1M_30Hz`: CPU **5.16% vs 103.91%** (**20.2×↓**), RSS **250.2 vs 463.9 MiB** (**1.9×↓**), PSS **168.2 vs 365.9 MiB** (**2.2×↓**)
  - Startup (`IsViewable` 창): `bamboviz` `401–427 ms` vs `rviz2` `140–160 ms` (`rviz2` **2.5–3.1× 빠름**)

## Failed / Fixed Approaches During Phase 2.5–3
- `run_phase3_and_rviz2.sh` 초기 `set -u` + `source /opt/ros/jazzy/setup.bash` 실패 → `set +u`/`set -u` 래핑
- 1차 RViz2 비교 `BestEffort` vs `Reliable` QoS 불일치 경고 → `--reliable` + `Reliability Policy: Reliable`로 통일해 재측정 (`incompatible QoS: 0`)
- `smaps_rollup` `awk '/Pss:/'`에 `SwapPss:` 혼입 → `awk '/^Pss:/'`로 수정
- `xwininfo` unmapped helper 창/stale ID 매칭 → 신규 `Map State: IsViewable` 창 감지 + `|| true`로 수정
- `Static_5M` (`80 MB` 단일 메시지): 기본 FastDDS 한계(`ros2 topic hz`도 타임아웃) → `Static_2M` (`32 MB`)로 대체

## Known Issues & Unverified Items
- **30분 이상 연속 실행(Soak)** 및 **ASan/UBSan/TSan** 미실행 (60초 `1M@10Hz` Soak에서 `VmRSS` `+6.4 MiB / 50s` 둔화 관찰 → 원인 추적 권장)
- `results/ui/after_1280.png`: 외부 PDF 뷰어 창이 겹쳐 찍힘 (클린 재캡처 필요)
- `bamboviz_app` `--width 1280 --height 720` 지정 시 실제 X11 뷰포트가 `2639×1515`로 보고됨 (원인 점검 필요)
- `bench_phase25.cpp`에서 `AsyncStaging*` `max_frame_ms ≈ 600–630 ms` 및 실행 간 RSS 점진 증가 관찰 (`Readback`/Dawn 버퍼 풀 확인 권장)
- RViz2 내부 FPS / 메시지 지연 / 표시 데이터 최신성은 블랙박스 한계로 `N/A`

## Next Tasks (Phase 4+)
1. 30분 Soak + ASan/TSan 검증 및 `AsyncStaging` 미세 RSS 증가 원인 분석
2. `bamboviz_app` 창 크기/뷰포트 동기화 및 Startup Time 단축 검토
3. `LaserScan`, `Odometry`, `Path`, `Pose`, `PoseArray`, `Marker`, `MarkerArray`, `TF Tree`, `URDF` Display 추가
4. `rosbag2` / `MCAP` 재생 및 2D Views (`Image`, `OccupancyGrid`, Topic Plot)

## Build & Test Commands
```bash
source /opt/ros/jazzy/setup.bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBAMBOVIZ_ENABLE_ROS2=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure -V
```
