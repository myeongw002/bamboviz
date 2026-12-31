# 05. Phase 1 Minimum Rendering PoC 결과

## 1. 구현 요약

### 1.1 BamboUI 최소 패치 (`patches/bamboui_custom_dawn_surface.patch`)
- **추가 파일**: `include/bamboo/gpu/ExternalDawnSurface.hpp` (`ExternalDawnContext`, `ExternalDawnSurface : CustomPaintSource`)
- **수정 파일** (총 6개, 최소 침습 변경):
  1. `include/bamboo/ui/custom_paint.hpp`: `CustomPaintKind::ExternalDawn` 열거형 추가
  2. `src/gpu/dawn/shared_features.hpp`: 선택적 `wgpu::FeatureName::TimestampQuery` 요청 및 `build_high_buffer_limits()` (`maxStorageBufferBindingSize` 최대 512 MiB, `maxBufferSize` 최대 1 GiB) 추가
  3. `src/gpu/dawn/context.cpp`: 윈도우 디바이스 생성 시 `requiredLimits` 적용
  4. `src/gpu/device.cpp`: 헤드리스 디바이스 생성 시 `requiredLimits` 적용
  5. `src/render/renderer.hpp`, `src/render/gpu_surfaces.cpp`: `ExternalDawn` 디스패치 추가 — `OffscreenTarget(RGBA8Unorm + Depth32Float)` 재사용/리사이즈, **동일 Dawn `Device`/`Queue`/`CommandEncoder` 공유**(추가 GPU submission 없음), `content_signature` 미변경 시 재렌더 스킵, 제로카피 합성
  6. `src/core/app.cpp`: `state.m_gpu.shutdown()` 직전 `notify_shutdown()` 호출로 안전한 GPU 리소스 해제
- **심볼 공유 검증**: `libbamboo.so`가 `wgpuCreateInstance`, `wgpuDeviceCreateBuffer` 등 Dawn C API 심볼을 이미 export함을 `nm -D`로 확인. 따라서 `bamboviz_app`은 `libbamboo.so`만 링크하여 **중복 Dawn 심볼/상태 없이 단일 런타임 공유**를 달성하였다.

### 1.2 독립 렌더링 코어 (`bamboviz_render`)
- BamboUI 및 ROS2 의존성 **0개**. Dawn (`<dawn/webgpu_cpp.h>` 헤더), Eigen3 (`3.4.0`), C++20 STL만 사용.
- 4종 WGSL 셰이더 (`shaders/`):
  - `lines.wgsl`: `Z=0` Ground Grid 및 XYZ 좌표축 (`X`=Red, `Y`=Green, `Z`=Blue, 오른손 Z-up)
  - `pointcloud_pointlist.wgsl`: 1px `PointList`, Raw Storage Buffer(`array<u32>`)에서 `XYZ`/`XYZI`/`XYZRGB`/`Padded32B` 직접 디코딩, Vertex Shader에서 `P * V * T_fixed_sensor * p_sensor` 수행, `NaN`/`Inf` 컬링
  - `pointcloud_quad.wgsl`: Instanced Quad (포인트당 6 vertices / 2 triangles), 가변 픽셀 크기(`1px`, `3px`, `5px`) 확장
  - `pointcloud_filter.wgsl`: `@compute @workgroup_size(256)` 컴퓨트 셰이더 (유한값/반경 필터링 및 atomic 카운팅)
- 버퍼 업로드 전략 4종 (`src/gpu/point_cloud_buffer.cpp`): `BufferRecreation`, `PersistentWriteBuffer`, `StagingDoubleBuffer`, `StagingTripleBuffer`
- 카메라 (`src/camera/orbit_camera.cpp`): 오른손 Z-up, WebGPU `[0, 1]` depth perspective, Orbit 회전 / Pan / Zoom

### 1.3 실행 바이너리
- `bamboviz_standalone`: Dawn 단독 헤드리스 실행 및 스냅샷(`results/standalone_1M.ppm` → `results/standalone_1M.png`) 생성
- `bamboviz_app`: BamboUI 윈도우 + `ExternalDawnSurface` 3D 뷰포트 + GUI 제어 패널(카메라 리셋, PointList/Quad 토글, Grid/Axes 토글, Orbit 애니메이션/Idle 토글, 100k/1M/5M 전환, 실시간 FPS/Frame/Encode 표시)
- `test_render_core`: Phase 1 자동 검증 테스트 (CTest 등록)

## 2. 필수 검증 항목 12종 결과

| # | 검증 항목 | 결과 | 실제 증거 |
|---|---|---|---|
| 1 | Custom WGSL 셰이더 정상 실행 | **PASS** | 4종 셰이더(`lines`, `pointlist`, `quad`, `filter`) 컴파일·파이프라인 생성 성공 |
| 2 | `PointList` 렌더링 가능 여부 | **PASS** | 50k 포인트 53,744 lit pixels readback 검증 / 1M LiDAR 링 스냅샷 확인(`results/standalone_1M.png`) |
| 3 | Depth Test 정상 동작 여부 | **PASS** | 가까운 빨간 쿼드(z=0.25) vs 먼 파란 쿼드(z=0.75) 양쪽 Draw Order readback: `AB=(255,0,0)`, `BA=(255,0,0)` |
| 4 | GPU Buffer 재사용 가능 여부 | **PASS** | 카메라 10프레임 회전 동안 `allocs=1` 유지 |
| 5 | Camera 이동 시 PointCloud 재업로드 미발생 | **PASS** | 카메라 10프레임 회전 동안 `bytes_uploaded_pointcloud == 0` |
| 6 | Resize 시 Resource Leak/오류 미발생 | **PASS** | 640×480 ↔ 1920×1080 20회 연속 리사이즈 테스트 PASS, Validation Error 0 |
| 7 | BamboUI GUI와 3D Viewport 정상 합성 | **PASS** | `DISPLAY=:0 ./build/bamboviz_app --points 1000000 --smoke-frames 60` 정상 완료 (120.4 FPS, First frame 216.51 ms, `Depth: ON (Depth32Float)`) |
| 8 | GUI Input과 3D Camera Input 비충돌 | **PASS** | 뷰포트 노드(`on_pointer_down/move/up`, `on_pointer_button`, `on_wheel`)와 사이드바 버튼(`on_click`)을 형제 레이아웃으로 분리 |
| 9 | GPU Validation Error 미발생 | **PASS** | `validation_error_count == 0` |
| 10 | Idle 상태에서 불필요한 렌더링 미발생 | **PASS** | 정적 1M 포인트 씬 5.0초 샘플링 결과: `/proc/$PID/stat` CPU ticks delta = `0` (**`0.00%` Idle CPU**) |
| 11 | 실제 Hardware GPU 사용 여부 | **PASS** | `NVIDIA GeForce RTX 5070` (`DiscreteGPU`, `Vulkan`, `TimestampQuery: YES`, `MaxSSBO: 512 MiB`) |
| 12 | Software Renderer 미사용 확인 | **PASS** | SwiftShader / llvmpipe 아님 (`AdapterType::DiscreteGPU` 단언 통과) |

### 추가 확인 항목 (Section 7.3)
- **Compute Shader 검증**: `pointcloud_filter.wgsl` 디스패치 및 GPU 버퍼 readback 결과, 입력 8포인트(유효 5, NaN 1, Inf 1, 반경 초과 1)에서 `actual_valid_count = 5 == expected_valid_count = 5` **PASS**.
- **GPU TimestampQuery 검증**: 50k 포인트 프레임 GPU 실행 시간 **`0.065536 ms`**, 1M 포인트(1280×720, PointList) 첫 프레임 GPU 실행 시간 **`0.197 ms`**.

## 3. 발생했던 문제 및 해결 과정
1. **Dawn `SetUncapturedErrorCallback` 컴파일 오류**: Dawn 최신 헤더는 repeatable 콜백에 capturing lambda를 금지(`static_assert`). 비캡처 람다와 파일 범위 `std::atomic<uint64_t>` 카운터로 해결.
2. **BamboUI UI 헬퍼 메서드명 차이**: `px_3().py_2()` → `p_2()`, `w(240)` → `w(px(240.0f))`, `h_full()` → `h(pct(100.0f))`로 수정.
3. **BamboUI 연속 애니메이션 주기 문제**: 초기에는 `set_paint_hz(0.0f)`로 설정해 `glfwWaitEventsTimeout(0.15)` 간격으로만 깨어났음. `continuous_orbit || dynamic_update`일 때 `set_paint_hz(1000.0f)`, Idle 시 `0.0f`로 설정하여 벤치마크 최대 처리량과 Idle `0.00%` CPU를 동시에 달성.

## 4. 알려진 제한사항
- BamboUI의 윈도우 컨텍스트 `bridge::wrap_wgpu_device()` 호출부에서 `adapter_name`과 `backend` 문자열을 비워 두어, `bamboviz_app` 로그에 `Adapter: ()`로 출력됨 (실제 장치는 동일한 RTX 5070 Vulkan이며 `TimestampQuery: YES` 확인됨; 향후 패치에서 `wgpu::Adapter::GetInfo()`로 채울 수 있음).
- `bamboviz_app`의 실시간 GPU Timestamp는 현재 `bamboviz_standalone`/`bamboviz_bench`에서만 readback 동기 측정하며, UI 스레드에서는 프레임 페이싱 지연을 피하기 위해 비활성화함.
