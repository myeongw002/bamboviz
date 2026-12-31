# 04. 아키텍처 의사결정 기록 (ADR)

## ADR-001: BamboUI 렌더링 통합 방식 선택

### 검토한 대안 (4가지)

| 평가 기준 | A. Built-in `Scene3D` | B. `NativeSurface` GPU Commands | **C. BamboUI + Custom Dawn Renderer (공유 Device)** | D. 독립 Dawn + Shared Texture (DMA-BUF) |
|---|---|---|---|---|
| **구현 가능성** | 높음 (기존 기능) | 중간 (Depth/Compute 불가) | **높음** (`bridge.hpp` 이미 존재) | 중간 (Linux DMA-BUF/SyncFD 동기화 복잡) |
| **BamboUI 수정 범위** | 없음 | 중 (Depth + Compute C ABI 대폭 확장 필요) | **최소** (`ExternalDawn` 훅 ~100줄 이하) | 없음 (단, `end_access()` 펜스 미반환 한계) |
| **Rendering Freedom** | 낮음 (고정 셰이더/메시 모델) | 중간 (C ABI 테이블로 제한) | **매우 높음** (전체 WebGPU C++20 API) | 매우 높음 |
| **Depth Test** | 지원 (`with_depth=true`) | **미지원** (`with_depth=false` 하드코딩) | **완벽 지원** (`Depth32Float`) | 완벽 지원 |
| **Compute Shader** | 미지원 | **미지원** (Pass/Dispatch 없음) | **완벽 지원** | 완벽 지원 |
| **Memory Copy** | Zero-copy | Zero-copy | **Zero-copy** (동일 디바이스 텍스처 합성) | Zero-copy (DMA-BUF 성공 시) / CPU Fallback 위험 |
| **GPU Synchronization** | 단일 디바이스 자동 | 단일 디바이스 자동 | **단일 디바이스 자동 (동기화 오버헤드 없음)** | `SharedFence` 필요 (`SharedTexture::end_access()`가 consumer fence를 버림!) |
| **GPU Submission Overhead** | 낮음 | 추가 submit 1회 | **낮음 (단일 CommandEncoder 기록 가능)** | 높음 (별도 Device/Queue submit + barrier) |
| **CPU Overhead** | 낮음 | C ABI 핸들 맵 조회 오버헤드 | **최소 (직접 C++20 호출)** | 높음 (FD/Fence 관리, 다중 컨텍스트) |
| **확장성 (Timestamp, >64MiB SSBO)** | 매우 낮음 | 낮음 (`64MiB` 기본 제한) | **매우 높음** | 매우 높음 |
| **유지보수성** | 낮음 (요구기능 수용 불가) | 낮음 (C ABI 이중 래핑) | **높음** (`bamboviz_render`가 BamboUI와 완전 분리) | 중간 (플랫폼별 공유 텍스처 코드 분기) |
| **Linux GPU 호환성** | 좋음 | 좋음 | **좋음** (BamboUI 동일 Vulkan ICD) | 드라이버/DRM modifier 의존성 높음 |
| **성능 측정 가능성** | 제한적 | 제한적 (Timestamp 없음) | **우수** (Dawn TimestampQuery + 단독 렌더러 동일 코어 비교) | 우수 |

### 결정
**Option C (BamboUI + Custom Dawn Renderer, 동일 Dawn Device/Queue 공유)**를 채택한다.

### 근거
1. `src/gpu/bridge.hpp`에 이미 BamboUI의 `wgpu::Device`, `wgpu::Queue`, `wgpu::CommandEncoder`, `wgpu::TextureView` 접근자가 존재한다.
2. **Option B**는 `with_depth=false` 문제뿐만 아니라 Compute Pipeline/Pass/Dispatch/TimestampQuery가 C ABI에 전혀 없어 오히려 BamboUI 수정 범위가 Option C보다 훨씬 크고 비효율적이다.
3. **Option D**는 BamboUI의 `SharedTexture::end_access()` (`include/bamboo/gpu/SharedTexture.hpp:132`) 주석에 명시되어 있듯이 consumer completion fence를 아직 export하지 않아 다중 프레임 프로듀서 동기화가 불안전하다.
4. **Option C**는 약 100줄 내외의 최소 패치(`ExternalDawnSurface`)로 Depth, Compute, TimestampQuery, Zero-copy 합성을 모두 달성하며, `bamboviz_render`를 BamboUI와 완전히 분리해 `bamboviz_standalone` 벤치마크 및 향후 GUI 교체(예: GLFW + Dear ImGui + Dawn)에도 그대로 재사용할 수 있다.

### 향후 변경 조건 (Re-evaluation Triggers)
- BamboUI 업스트림이 `ExternalDawnSurface` 유지보수를 어렵게 만드는 대규모 리팩토링을 수행할 경우
- BamboUI GUI 프레임워크 자체의 합성 오버헤드 또는 이벤트 루프 지연이 실시간 ROS2 시각화 목표(예: 60Hz)를 저해할 경우 → **GLFW + Dear ImGui + Dawn**으로 전환 검토 (`bamboviz_render`는 그대로 유지)

## ADR-002: 수학 라이브러리 — Eigen3 선택
- 시스템에 `libeigen3-dev 3.4.0`이 이미 설치되어 있으며, `libglm-dev`는 미설치 상태다.
- 향후 ROS2 `tf2` / `Eigen::Isometry3d` / `Eigen::Quaterniond`와 직접 호환된다.
- 단, WebGPU 셰이더 전달용 `Mat4`/`Vec3`는 column-major `float[16]`으로 명시적 변환하여 정렬/패딩 버그를 방지한다.

## ADR-003: PointCloud 렌더링 방식 병행 지원 (`PointList` + `Instanced Quad`)
- WebGPU 명세상 `PointList` 프리미티브는 항상 **1px**로 고정되며 가변 `point_size`를 지원하지 않는다.
- 따라서 1px 초고속 렌더링용 `PointList`와 가변 크기(3px, 5px 등) 지원용 `Instanced Quad` (Storage Buffer 조회, vertex_index 0..5 확장) 두 파이프라인을 모두 구현하고 Phase 2에서 성능을 실측 비교한다.
