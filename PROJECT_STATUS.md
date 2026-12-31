# PROJECT_STATUS.md

## Current Phase
- **Phase 0, Phase 1, Phase 2 완료** (다음: Phase 3 ROS2 Jazzy 인터페이스 통합 및 PointCloud2 Direct/Generic 파이프라인)
- **최종 기술 판정**: **GO** (BamboUI + Custom Dawn Renderer 공유 디바이스 방식, `ExternalDawnSurface` 최소 패치 적용)

## Completed Tasks
- [x] 프로젝트 초기화 (`/home/myungw00/.gemini/antigravity/scratch/bamboviz`) 및 `AGENTS.md`, `README.md` 작성
- [x] Phase 0 — Task 0.1: 시스템·GPU(NVIDIA RTX 5070, Driver 595.99.02)·Vulkan·ROS2 Jazzy 환경 검사 (`docs/01_environment.md`)
- [x] Phase 0 — Task 0.2: BamboUI `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` 소스코드 분석 및 선행 조사 4항목 검증 (`docs/02_bamboui_analysis.md`)
- [x] Phase 0 — Task 0.3 & 0.4: 아키텍처 4종 비교 및 Option C 선정, Mermaid 설계 (`docs/03_architecture.md`, `docs/04_architecture_decisions.md`)
- [x] BamboUI 최소 패치 적용 및 저장 (`patches/bamboui_custom_dawn_surface.patch`, `libbamboo.so` 재빌드 완료)
- [x] Phase 1: `bamboviz_render`, 4종 WGSL 셰이더(Lines, PointList, InstancedQuad, Compute Filter), `bamboviz_standalone`, `bamboviz_app`, `test_render_core` 구현 및 12개 체크리스트 전체 PASS (`docs/05_rendering_poc.md`)
- [x] Phase 2: 7개 스위트 탐색 매트릭스 + 1M 30초×3회 대표 비교(`Standalone` vs `BamboUI`) 벤치마크 실행 및 그래프 10종 생성 (`docs/06_benchmark.md`, `results/plots/*.png`)
- [x] Phase 3+ 로드맵 작성 (`docs/07_roadmap.md`)

## Current Architecture
- **Option C**: BamboUI + Custom Dawn Renderer (단일 Dawn `wgpu::Device` / `wgpu::Queue` / `wgpu::CommandEncoder` 공유, `Depth32Float`, `TimestampQuery`, 최대 512 MiB SSBO)
- `bamboviz_render`: BamboUI 및 ROS2 의존성 **0개** (C++20, Eigen3, Dawn WebGPU)
- `libbamboo.so`가 `wgpu*` C API 심볼을 이미 export하므로 `bamboviz_app`은 `libbamboo.so`만 링크하여 단일 Dawn 런타임 공유

## Important Decisions
- ADR-001: Option C 채택 (`ExternalDawnSurface` 최소 패치)
- ADR-002: Eigen3 `3.4.0` 채택
- ADR-003: `PointList`(1px) 및 `Instanced Quad`(가변 px) 병행 지원

## Key Benchmark Results (RTX 5070 / Vulkan / Release)
- **Standalone 1M (30s×3)**: **3,340.2 FPS** (`median=0.272ms`, `gpu=0.237ms`, `encode=0.0041ms`, `cpu=6.8%`, `rss=197.5MiB`)
- **BamboUI Integrated 1M (30s×3)**: **119.9 FPS** (120Hz 페이싱, `median=8.331ms`, `p99=8.508ms`, `encode=0.0128ms`, `cpu=16.3%`, `rss=153.7MiB`)
- **BamboUI Integrated 5M (2s+5s)**: **120.0 FPS** (`median=8.334ms`, `p99=8.439ms`, `cpu=16.4%`, `rss=214.5MiB`)
- **Standalone 10M (1280×720)**: **629.9 FPS** (`median=1.525ms`, `gpu=1.373ms`, `cpu=2.6%`, `rss=370.1MiB`)
- **Idle CPU (BamboUI 정적 1M 씬, 5s)**: **0.00%**
- **Buffer Strategy (1M @ 20Hz)**: `StagingDoubleBuffer`/`TripleBuffer`가 `PersistentWriteBuffer` 대비 업로드 CPU 시간 **3.7×~4.0× 단축** (`0.0239 → 0.0059 ms`), CPU% **14.6% → 8.5%**

## Failed Approaches
- 없음 (초기 API 차이 3건 즉시 수정: Dawn capturing lambda 제한, BamboUI `px()`/`h(pct())` 헬퍼명, `set_paint_hz(1000.0f)` 연속 모드 설정)

## Known Issues
- `bamboviz_app` 로그의 `Adapter: ()` 빈 문자열 (BamboUI 윈도우 `bridge::wrap_wgpu_device()`에서 이름 미전달 — 실제 장치는 RTX 5070 Vulkan)
- `bamboviz_app`은 X11 120 Hz에 페이싱되어 순수 최대 FPS 대신 `encode_ms`/`cpu%`/`ram`으로 오버헤드 평가

## Next Tasks (Phase 3)
1. `rclcpp` 기반 별도 ROS2 Executor 스레드 추가
2. Node / Topic 탐색, QoS 설정, Frequency/Bandwidth 모니터
3. `sensor_msgs/msg/PointCloud2` Direct/Generic Dual-Path 및 `tf2` 좌표 변환 통합
4. `bamboviz_app` 어댑터 이름 출력 보완 및 비동기 `StagingTripleBuffer` 적용

## Build & Test Commands
```bash
cmake -S third_party/bamboui -B third_party/bamboui/build -DCMAKE_BUILD_TYPE=Release -DBAMBOO_WAYLAND=OFF
cmake --build third_party/bamboui/build -j$(nproc) --target bamboo
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure -V
```

## Unverified Assumptions
- 실제 ROS2 `PointCloud2` 토픽 / `rosbag2` MCAP 실시간 역직렬화 및 RViz2 블랙박스 성능 비교 (Phase 3/6에서 검증 예정)
