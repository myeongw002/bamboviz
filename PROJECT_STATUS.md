# PROJECT_STATUS.md

## Current Phase
- **Phase 0, 1, 2, 2.5, 3, 3.5 완료** (다음: Phase 4 진입 전 이벤트 기반 dirty-frame repaint 전환 + 30분 무인 Soak 완료)
- **프로젝트 경로**: `/home/myungw00/PROJECT/bamboviz` (GitHub: `https://github.com/myeongw002/bamboviz`, Branch: `main`)
- **최종 기술 판정**: **`CONDITIONAL GO`** (상세 근거: [`docs/23_phase_3_5_summary.md`](docs/23_phase_3_5_summary.md))

## Completed Tasks
- [x] **Phase 0–2**: 환경 검사, BamboUI `565f68d6` 분석, Option C (`ExternalDawnSurface`) 최소 패치, Rendering PoC, Phase 2 PointCloud 벤치마크 (`results/` 원본 보존, `docs/01`–`07`)
- [x] **Phase 2.5-A (UI 스케일링 & 가독성)**: `bamboviz_ui_theme` (`Auto`/XRandR DPI 감지, `100%`–`250%`, `Ctrl +/-/0`, `--ui-scale`, JSON 저장), `400px` 리사이즈·접기·스크롤 Dark Sidebar, 6개 섹션, `adapter_name` 노출 패치, 스크린샷 검수 (`docs/08_ui_scaling.md`, `results/ui/`)
- [x] **Phase 2.5-B (벤치마크 Audit & 비동기 Staging)**: Upload 희석 오류 수정(`up_per_frame` vs `up_per_actual_upload` + P50/P95/P99/Max), `SlotState` 기반 논블로킹 `AsyncStagingDoubleBuffer`/`TripleBuffer`, `PipelineCounters`, 동적 3모드 비교 (`docs/09_benchmark_audit.md`, `results/phase_2_5/audit_benchmark.csv`, 그래프 2종)
- [x] **Phase 3-A/B/C (ROS2 Jazzy / PointCloud2 / TF2)**: `BAMBOVIZ_ENABLE_ROS2` 선택 빌드, 3-스레드(`Main`/`Executor`/`Worker`), Topic 탐색, QoS 프리셋 및 불일치 경고, Direct/Generic Dual-Path(20/20 테스트 PASS), 7 Color Mode + 4 Colormap + Invert(재업로드 0), `tf2_ros` Exact Stamp 조회 + `FALLBACK (Latest TF)` 경고 (`docs/10`–`12`)
- [x] **Phase 3-D (ROS2 실시간 벤치마크 & 안정성)**: KITTI 실데이터(1.78M) + 합성 6종(`100K/500K/1M@10Hz`, `1M@30Hz`, `Static_2M`, `Overload_2M_60Hz`) 측정, 그래프 2종 생성, 5회 연속 통합 테스트 + 60초 `1M@10Hz` Soak + Publisher 중단/재시작 테스트 PASS (`docs/13_ros2_benchmark.md`, `results/phase_3/`)
- [x] **Phase 3-E (RViz2 최초 블랙박스 비교)**: Reliable QoS 완전 일치(불일치 경고 0건), 교차 순서 `n=3` 반복, `bamboviz` vs `/opt/ros/jazzy/bin/rviz2` 비교 및 그래프 생성 (`docs/14_rviz2_comparison.md`, `results/rviz2_comparison/`) — **단, CPU 수치는 Phase 3.5에서 `0.053 FPS` 정체 버그로 정정됨**
- [x] **Phase 3.5-A (정확성 감사)**: `ActiveCloudState` 원자적 커밋, `TransformPolicy`/`TfFailureReason`/`setUsingDedicatedThread(true)`, `subscription_epoch_` vs `frame_epoch_` 분리, `test_correctness_audit` 25/25 PASS (`ctest` 4/4 PASS, [`docs/15_correctness_audit.md`](docs/15_correctness_audit.md))
- [x] **Phase 3.5-B/C (추적·병목 규명)**: `PipelineTracker`(T1–T12, 4096 링), `Profiler` `kMaxSamples=16384`, `ExternalDawnSurface` 60 Hz 정체 버그(`0.053 → 57.1 FPS`) 수정, FastDDS `537 KB` SHM→UDPv4 단편화 규명, Ablation C2–C6 ([`docs/16`](docs/16_message_tracking.md), [`docs/17`](docs/17_ros2_bottleneck_analysis.md))
- [x] **Phase 3.5-D (GPU 버퍼 검증)**: 5종 전략 Fenced `n=3` 비교 및 Unfenced `655.05 ms / 1.11 GiB` 재현·해결, 기본 전략 **`SyncStagingDoubleBuffer`** 확정 ([`docs/18_gpu_buffer_validation.md`](docs/18_gpu_buffer_validation.md))
- [x] **Phase 3.5-E (실제 64ch KITTI Odometry)**: Seq `00/01/05/07` 검증 (`9.4–9.7 Hz`, `gpu 0.010–0.021 ms`, `f64_vs_f32_max_err < 5.5e-6`, [`docs/19_kitti_sequence_validation.md`](docs/19_kitti_sequence_validation.md))
- [x] **Phase 3.5-F (공정 RViz2 비교)**: `1227×720` vs `1280×720`, Reliable(`incompatible=0`), `30/60/120 Hz` 스윕, `n=3` 교차 실행, 외부 비콘 캡처 한계 기록 ([`docs/20_rviz2_fair_comparison.md`](docs/20_rviz2_fair_comparison.md))
- [x] **Phase 3.5-G (메모리·안정성)**: 180 s Soak(`dynamic_1m_10hz` `+0.058 MiB/min`, `kitti_seq07` 리사이즈 후 `+0.000 MiB/min`, `idle` 45 s, `static_1m` 0 s), ASan/UBSan/TSan 자체 코드 오류 **0건** ([`docs/21_memory_stability.md`](docs/21_memory_stability.md))
- [x] **Phase 3.5-H (Startup·UI)**: `popen("xrandr")` → `dlopen("libX11.so.6")` 교체(`411.59 → 252.40 ms` ROS2), `scale_to_monitor=false` 정확 뷰포트 고정, `std::_Exit(0)` 종료 안정화 ([`docs/22_startup_analysis.md`](docs/22_startup_analysis.md))
- [x] **Phase 3.5 종합 그래프 16종 및 요약**: `results/phase_3_5/plots/01_*.png`~`16_*.png`, [`docs/23_phase_3_5_summary.md`](docs/23_phase_3_5_summary.md)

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
- **기본 버퍼 전략**: **`SyncStagingDoubleBuffer`** (`PersistentWriteBuffer` 대비 3.3–3.5× 빠름, `Async`와 동등 속도 + 결정적 안전성 + Triple 대비 `30.5–61.0 MiB` 절약)
- **Phase 3.5 Fair RViz2 Comparison (`1227×720` vs `1280×720`, Reliable, `n=3`, `results/phase_3_5/rviz2/rviz2_fair.csv`)**:
  - `Static_1M_Once (60 Hz)`: CPU `11.97%` vs **`3.33%`** (RViz2 우위 — 60 Hz 고정 GUI 폴링 기준선), PSS **151.7 vs 206.2 MiB** (`+26.4%`)
  - `Dyn_100K_10Hz (60 Hz)`: CPU `11.72%` vs **`6.53%`** (RViz2 우위), PSS **103.7 vs 124.2 MiB** (`+16.5%`)
  - `KITTI_64ch_07 (60 Hz)`: CPU `11.97%` vs **`6.97%`** (RViz2 우위), PSS **115.9 vs 129.9 MiB** (`+10.8%`)
  - `Dyn_1M_10Hz (30 / 60 / 120 Hz)`: CPU **`12.00 / 15.70 / 24.52%`** vs `43.40 / 43.18 / 48.43%` (**3.62× / 2.75× / 1.98×↓**)
  - `Dyn_1M_30Hz (60 Hz)`: CPU **`22.62%`** vs `94.35%` (**4.17×↓**), PSS **228.2 vs 353.9 MiB** (**+35.5%**)
  - **한계 CPU 비용 (`Static → 1M@30Hz`)**: `bamboviz` **`+0.355`** vs `rviz2` `+3.034 %CPU/M-pt·s` (**8.6×↓**)
  - **Startup (`IsViewable` 창)**: `bamboviz` `258–319 ms` (`libX11` 최적화 후, 첫 프레임 `252.40 ms` ROS2) vs `rviz2` `118–191 ms`
- **Phase 3 원본 (`docs/14`) — 정정 안내**: Phase 3의 `1.93% / 5.16%` CPU 수치는 `ExternalDawnSurface` 정체 버그(`0.053 FPS`)로 인한 무효 수치이며, 원본 파일은 기록 보존 차원에서 유지한다.

## Failed / Fixed Approaches During Phase 2.5–3
- `run_phase3_and_rviz2.sh` 초기 `set -u` + `source /opt/ros/jazzy/setup.bash` 실패 → `set +u`/`set -u` 래핑
- 1차 RViz2 비교 `BestEffort` vs `Reliable` QoS 불일치 경고 → `--reliable` + `Reliability Policy: Reliable`로 통일해 재측정 (`incompatible QoS: 0`)
- `smaps_rollup` `awk '/Pss:/'`에 `SwapPss:` 혼입 → `awk '/^Pss:/'`로 수정
- `xwininfo` unmapped helper 창/stale ID 매칭 → 신규 `Map State: IsViewable` 창 감지 + `|| true`로 수정
- `Static_5M` (`80 MB` 단일 메시지): 기본 FastDDS 한계(`ros2 topic hz`도 타임아웃) → `Static_2M` (`32 MB`)로 대체

## Known Issues & Unverified Items
- **60 Hz 고정 GUI 폴링 기준선(`~11.7%` CPU)**: ROS2 모드에서 새 데이터 없이도 매 틱 전체 BamboUI 레이아웃/페인트/제출 수행 → Phase 4 진입 전 **이벤트 기반 dirty-frame repaint** 전환 필요
- **30분(1800 s) 연속 Soak 및 `static_1m` Soak 미검증**: Phase 3.5에서 `dynamic_1m_10hz` 181 s, `kitti_seq07` 180 s, `idle` 45 s 완료, `static_1m` 0 s(조기 종료). `bash scripts/phase35_soak.sh 1800 5`로 실행 가능
- **UI 정적 스크린샷 백킹스토어 겹침**: `results/phase_3_5/ui/1280x720_100.png` 및 `native_auto.png` (연속 렌더 스크린샷 `ros2_live_ui.png`, `kitti_seq00.png`, `kitti_seq07.png`는 정상)
- **`bamboviz_kitti_publisher` 종료 시 `RCLError`**: `SIGTERM` 수신 시 `guard condition context invalid` 예외 출력
- **기타 Unverified / N/A**: `rmw_cyclonedds_cpp` 비교(미설치), RViz2 내부 FPS/지연/OpenGL 프로세스별 VRAM(`N/A`), `T13` 실제 Present 시각(`N/A`), X11 `import` 기반 RViz2 외부 신선도(`0.14 Hz` 캡처 한계), GUI/Dawn ASan·TSan

## Next Tasks (Phase 4 Pre-requisites & Features)
1. **[최우선]** ROS2 모드 이벤트 기반 dirty-frame repaint 전환 (`~11.7%` 60 Hz 고정 기준선 제거 → Static/100K/KITTI에서도 RViz2 우위 확보)
2. 무인 30분 Soak (`bash scripts/phase35_soak.sh 1800 5`) 및 `bamboviz_kitti_publisher` `SIGTERM` 가드 정리
3. `LaserScan`, `Odometry`, `Path`, `Pose`, `PoseArray`, `Marker`, `MarkerArray`, `TF Tree`, `URDF` Display 추가
4. `rosbag2` / `MCAP` 재생 및 2D Views (`Image`, `OccupancyGrid`, Topic Plot)

## Build & Test Commands
```bash
source /opt/ros/jazzy/setup.bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBAMBOVIZ_ENABLE_ROS2=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure -V
```
