# 02. BamboUI 저장소 및 소스코드 분석

> 기준 저장소: `https://github.com/Scrakk-Team/bamboui.git`  
> 고정 커밋: `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` (`docs(changelog): add native Wayland support (#23)`)  
> 참고: `origin/main` HEAD와 지정된 참고 커밋이 동일함을 `git ls-remote`로 확인하였다.

## 1. 기본 정보

| 항목 | 내용 |
|---|---|
| **Version** | `VERSION` 파일 및 `CMakeLists.txt`: `0.0.1` (최근 태그는 `v0.0.1`, 커밋 `31312959cf2533eec7197999d4ccbb45ea41251d`) |
| **License** | Apache License 2.0 (`LICENSE` 확인) |
| **Build System** | CMake ≥ 3.22, C++20 (`CMAKE_CXX_EXTENSIONS OFF`) |
| **출력 라이브러리** | 단일 공유 라이브러리 `libbamboo.so` (Dawn `libwebgpu_dawn.a`, GLFW 3.4, FreeType 2.13.3, HarfBuzz 8.5.0, tree-sitter, libvterm을 내부 정적 링크) |
| **Dawn 버전** | `cmake/Dependencies.cmake` 기준 `Dawn-5d740418dea3c204d82fc369305bd5f8c76f1d49-ubuntu-latest-Release.tar.gz` 자동 다운로드 및 `bamboo_dawn` INTERFACE 타깃 링크 |
| **Shader 시스템** | WGSL + 빌드 시 Dawn 내장 `tint`로 SPIR-V 변환(`shaders/*.wgsl` → `bamboo_shaders_spirv.hpp`). 런타임 WGSL 컴파일도 `bamboo::gpu::Device::compile_shader()`에서 지원 |

## 2. 렌더링 아키텍처 및 핵심 파일 분석

### 2.1 Custom Paint 확장 구조 (`CustomPaintSource`)
- `include/bamboo/ui/custom_paint.hpp:27`:
  ```cpp
  enum class CustomPaintKind : uint8_t { ShaderSurface, Canvas2D, Scene3D, NativeSurface };
  ```
- `include/bamboo/ui/element.hpp:206`:
  ```cpp
  Element& custom_paint(std::shared_ptr<const CustomPaintSource> source);
  ```
  `Element`에 임의의 `CustomPaintSource`를 직접 부착할 수 있다.
- `src/render/renderer.cpp:2386-2450`:
  - 프레임 순회 시 `node.custom_paint->prepare(now_seconds)` 호출
  - `Canvas2D` / `NativeSurface(Primitives)`는 UI 배치에 합류
  - 그 외 (`ShaderSurface`, `Scene3D`, `NativeSurface`)는 `EffectKind::CustomSurface` 배리어 연산을 기록하여 `src/render/gpu_surfaces.cpp`에서 오프스크린 렌더링 후 UI 트리와 정확한 z-order로 합성
  - `src/render/renderer.cpp:5356`: 커맨드 버퍼 제출 후 `node.custom_paint->frame_complete(now_seconds)` 호출
- `CustomSurfaceTarget` (`src/render/renderer.hpp:514-542`): 노드별 오프스크린 텍스처(`scene_target`, `native_target`)를 캐시·재사용하며, 합성 시 `raw_texture` / `raw_view`만 샘플링하므로 **CPU 복사 없음(Zero CPU copy)**.

### 2.2 Depth Buffer 검증 결과 (Section 7.2 확인)
**선행 조사 결과 사실로 확인됨.**
- `src/render/gpu_surfaces.cpp:465-466` (`Scene3D`):
  ```cpp
  entry.scene_target = m_gpu->create_offscreen_target(
      target_w, target_h, bamboo::gpu::TextureFormat::RGBA8Unorm, true);
  ```
  `with_depth = true`로 생성되어 `Depth32Float` 텍스처와 뷰가 할당됨 (`src/gpu/command.cpp:70-82`).
- `src/render/gpu_surfaces.cpp:688-689` (`NativeSurface` / `BAMBOO_NATIVE_MODE_GPU_COMMANDS`):
  ```cpp
  entry.native_target = m_gpu->create_offscreen_target(
      target_w, target_h, bamboo::gpu::TextureFormat::RGBA8Unorm, false);
  ```
  **`with_depth = false`로 하드코딩**되어 있어, `NativeSurface` GPU_COMMANDS 모드에서는 `DepthAttachment`가 없는 RenderPass만 시작 가능하며 Depth Test를 사용할 수 없다.
- 또한 `src/gpu/command.cpp:318-337`: `CommandEncoder::begin_render_pass()`는 `th.has_depth`가 `true`일 때만 `pass_desc.depthStencilAttachment = &depth;`를 연결하며 `depthStoreOp = Store`로 고정되어 있다.

### 2.3 Compute Shader 검증 결과 (Section 7.3 확인)
**선행 조사 결과 사실로 확인됨.**
- `include/bamboo/gpu/GpuTypes.hpp`:
  - `BufferUsage::Storage` (`line 60`) 존재
  - `ShaderStage::Compute` (`line 94`) 존재
  - `TextureUsage::StorageBinding` (`line 79`) 존재
- **그러나 공개 `bamboo::gpu` 및 C Native GPU API (`src/native/gpu_c.cpp`) 모두에 다음이 전혀 없다:**
  - `ComputePipeline` 생성 API 없음
  - `ComputePass` / `begin_compute_pass()` 없음
  - `dispatch_workgroups()` 없음
  - `wgpu::Device` 내부 `QuerySet` / `ResolveQuerySet` (GPU Timestamp Query) 없음
- 반면 내부의 Dawn `wgpu::Device` (`src/gpu/bridge.hpp`)는 전체 WebGPU Compute 및 Query 기능을 완벽히 지원한다.

### 2.4 GPU Device 및 Queue 공유 검증 결과 (Section 7.4 확인)
- `src/gpu/bridge.hpp:29-50`에는 이미 내부 브리지 함수가 존재한다:
  - `bamboo::gpu::bridge::device(const Device&)` → `wgpu::Device`
  - `bamboo::gpu::bridge::queue(const Device&)` → `wgpu::Queue`
  - `bamboo::gpu::bridge::instance(const Device&)` → `wgpu::Instance`
  - `bamboo::gpu::bridge::texture(const Texture&)` → `wgpu::Texture`
  - `bamboo::gpu::bridge::view(const TextureView&)` → `wgpu::TextureView`
  - `bamboo::gpu::bridge::encoder(CommandEncoder&)` → `wgpu::CommandEncoder`
- 단, `src/gpu/bridge.hpp`는 내부 헤더이며 공개 API(`include/bamboo/`)로 노출되어 있지 않다.
- `src/gpu/dawn/context.cpp:240-278`:
  - `RequestDevice` 시 `DawnAllowUndefinedLoadStoreOp`와 `dawn_features::append_supported_shared_features()`만 요청한다.
  - **`wgpu::FeatureName::TimestampQuery`는 요청하지 않는다.** (어댑터가 지원할 경우 선택적으로 요청하도록 3줄 패치 가능)
- `src/gpu/dawn/context.cpp:208-221`:
  - 리눅스에서 `ScopedVulkanIcdSelection`을 통해 디스플레이 GPU에 해당하는 Vulkan ICD를 우선 선택하고 실패 시 전체 로더로 폴백한다.
- `src/gpu/dawn/context.cpp:542-558`:
  - 종료 시 `device.Destroy()`를 명시적으로 호출해 Wayland/X11 디스플레이가 살아있는 동안 스왑체인을 해제한다.
- **추가 GPU 제출(Submission) 비용**:
  - `src/render/gpu_surfaces.cpp:722-726`처럼 `NativeSurface`는 별도의 `CommandEncoder`를 생성해 `m_gpu->submit(*gpu_encoder)`로 제출한다.
  - 만약 `CustomPaintKind::ExternalDawn` 훅에서 **동일한 Dawn `wgpu::Device` / `wgpu::Queue` / `wgpu::CommandEncoder`를 공유**하고 `RGBA8Unorm` + `Depth32Float` 오프스크린 타깃의 뷰를 넘겨주면, **Compute Pass + Render Pass를 하나의 CommandEncoder에 기록하고 단 한 번 submit**한 뒤 BamboUI가 제로카피로 합성할 수 있다.

### 2.5 Event Loop, Idle 동작 및 Thread Safety
- `src/core/app.cpp:5939-5941`:
  - `glfwGetTime() >= state.m_renderer.next_animation_time()`일 때만 `m_needs_render = true`.
  - `CustomPaintSource::animated()`가 `false`이거나 `paint_hz() == 0`이면 불필요한 연속 렌더링을 하지 않는다.
- `src/core/app.cpp:6462-6471`:
  - **이벤트 기반 렌더링(Event-driven)** 구조: 변경 사항이 없을 때 `glfwWaitEventsTimeout(timeout)` (기본 0.15s)로 대기하여 Idle CPU 사용량을 최소화한다.
- `src/core/app.cpp:991-992`:
  - `request_repaint()` → `m_dirty = true` (트리 재구축)
  - `request_paint()` → `m_needs_render = true` (페인트/렌더만 재실행, 레이아웃 재계산 없음)
- **Thread Safety**:
  - `CustomPaintSource::prepare()`, `render_gpu()`, `frame_complete()`, 그리고 Dawn `wgpu::Surface` / `Renderer`는 **UI/Main Thread에서 직렬 실행**된다.
  - 외부 스레드(예: ROS2 Executor)는 직접 GPU 객체를 호출하지 않고 스레드 안전 큐/원자 플래그로 CPU 데이터를 전달한 뒤UI 루프를 깨워야 한다.
- **Headless Test 가능 여부**:
  - `bamboo::gpu::Device::create_headless()` (`src/gpu/device.cpp:90`)가 존재하여 창 없이 오프스크린 렌더링 및 `Device::read_pixels()` 기반 GPU readback 테스트가 가능하다 (`tests/native_surface_test.cpp` 참고).
- **주의할 제한사항**:
  - `src/gpu/device.cpp:171`의 `bamboo::gpu::Device::create_buffer()`는 2GiB 상한 체크가 있고, `GpuLimits::max_storage_buffer_binding_size` 기본값은 `64 MiB` (`include/bamboo/gpu/GpuTypes.hpp:124`)이다. 1,000만 포인트 × 16B = 160 MiB는 `bamboo::gpu` 래퍼의 기본 제한을 초과하므로, **Dawn `wgpu::Device`를 직접 사용하는 Option C**에서는 어댑터의 실제 `maxStorageBufferBindingSize` (RTX 5070 Vulkan에서는 통상 128 MiB~2 GiB)를 요청·활용할 수 있다.

## 3. 선행 조사 항목 검증 요약

| 항목 | 선행 조사 내용 | 실제 코드 검증 결과 |
|---|---|---|
| 7.1 Native Surface 4모드 | PIXELS / SHARED_TEXTURE / PRIMITIVES / GPU_COMMANDS | **일치** (`include/bamboo/native/native_surface_c.h`) |
| 7.2 Depth Buffer | Native GPU_COMMANDS는 `with_depth=false` | **일치** (`src/render/gpu_surfaces.cpp:689` vs Scene3D `line 466`) |
| 7.3 Compute Shader | Storage/Compute enum은 있으나 Pass/Dispatch API 없음 | **일치** (`GpuTypes.hpp:60,94`, `gpu_c.cpp`, `CommandEncoder.hpp`) |
| 7.4 GPU Device 공유 | `src/gpu/bridge.hpp`에 내부 접근자 존재 | **일치** (`bridge::device/queue/encoder/texture/view` 확인, 공개 API 미노출) |
| 추가 발견 | `TimestampQuery` 미요청, `max_storage_buffer_binding_size` 64 MiB 기본값 | **신규 확인** (`context.cpp:240-250`, `GpuTypes.hpp:124`) |
