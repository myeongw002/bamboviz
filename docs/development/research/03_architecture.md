# 03. 시스템 아키텍처 설계

## 1. 전체 시스템 아키텍처 (12개 논리 계층)

`bamboviz`는 GUI 프레임워크(BamboUI)와 ROS2 미들웨어(`rclcpp`)가 교체되더라도 핵심 3D 렌더링 코어(`bamboviz_render`)가 그대로 동작하도록 계층을 분리한다.

```mermaid
flowchart TB
    subgraph L1["1. Application Layer (bamboviz_app / bamboviz_standalone)"]
        APP["App Controller & Lifecycle"]
        CFG["11. Configuration (JSON/YAML)"]
        PROF["12. Profiling (Frame/CPU/RAM/GPU/VRAM)"]
    end

    subgraph L2["2. GUI Layer (BamboUI)"]
        UI["UI Layout, Panels, Controls"]
        EDS["ExternalDawnSurface (CustomPaintSource)"]
    end

    subgraph L3["3–6. Data & ROS2 Layer (Phase 3+ Planned)"]
        ROS["3. ROS2 Interface (rclcpp Executor)"]
        SRC["4. Data Source (Live / rosbag2 / MCAP)"]
        PROC["5. Message Processing (Validation / Repacking)"]
        TF["6. Transform Management (tf2 Buffer)"]
    end

    subgraph L4["7–10. Visualization & Rendering Core (bamboviz_render — Zero BamboUI/ROS2 Deps)"]
        DISP["7. Visualization Display (PointCloud, Grid, Axis, ...)"]
        SCENE["8. Scene Management & Synthetic Generator"]
        REND["9. Rendering (WGSL Pipelines, Render/Compute Passes)"]
        GPU["10. GPU Resource Management (Dawn Buffers, Textures, Ring/Staging)"]
    end

    DAWN["Dawn / WebGPU (Vulkan on NVIDIA RTX 5070)"]

    APP --> UI
    APP --> CFG
    APP --> PROF
    UI --> EDS
    EDS -- "Shared WGPUDevice / Queue / Encoder / Color+Depth Views" --> REND
    ROS --> SRC --> PROC --> DISP
    TF --> DISP
    DISP --> SCENE --> REND --> GPU --> DAWN
    EDS -. "Zero-copy Texture Composite" .-> UI
```

## 2. 현재 PoC 모듈 책임 (Phase 1–2)

| 모듈 | 위치 | 의존성 | 책임 |
|---|---|---|---|
| **Camera** | `src/camera/` | Eigen3 / STL | 오른손 Z-up 좌표계, `[0,1]` depth perspective projection, `OrbitCamera` (회전/팬/줌) |
| **GPU Context & Buffers** | `src/gpu/` | Dawn (`webgpu_cpp.h`) | 어댑터/디바이스 정보, Validation 에러 카운터, `TimestampQuery`, `PointCloudBuffer` 업로드 전략 |
| **Scene & Generator** | `src/scene/` | STL | XYZ 좌표축, Z=0 Ground Grid, Synthetic PointCloud 생성기 (고정 시드, 4종 레이아웃, 5종 분포) |
| **Renderer** | `src/render/` | Dawn, Camera, GPU, Scene | `lines.wgsl`, `pointcloud_pointlist.wgsl`, `pointcloud_quad.wgsl`, `pointcloud_filter.wgsl` 파이프라인 및 Pass 기록 |
| **Profiling** | `src/profiling/` | STL, `/proc`, `nvidia-smi` (optional) | Frame time 통계(Avg/Median/P95/P99/Max), CPU%, RSS/PSS, GPU%, VRAM, Bytes/frame |
| **UI Integration** | `src/ui/`, `src/app/` | BamboUI, `bamboviz_render` | BamboUI 창, `ExternalDawnSurface` 연결, 입력 라우팅(GUI vs 3D Viewport), 이벤트 기반 리페인트 |
| **Standalone / Bench** | `src/app/standalone_main.cpp`, `benchmarks/` | `bamboviz_render` (GLFW optional) | BamboUI 없는 Dawn 단독 실행, Headless Readback 테스트, Phase 2 벤치마크 |

## 3. 스레드 구조 및 메시지 큐 정책 (향후 ROS2 통합 대비)

BamboUI와 Dawn Surface는 **Main Thread에서 직렬 실행**되어야 한다. 따라서 Phase 3부터 아래 3-스레드 구조를 채택한다.

```mermaid
flowchart LR
    subgraph MT["Main Thread (UI + GPU)"]
        LOOP["BamboUI Event Loop\n(glfwWaitEventsTimeout)"]
        GUI["GUI Update"]
        ENC["GPU Command Encoding\n(Compute + Render)"]
        PRES["Composite & Present"]
        LOOP --> GUI --> ENC --> PRES
    end

    subgraph RT["ROS2 Thread"]
        EXEC["rclcpp Executor"]
        CB["Subscription Callbacks"]
        EXEC --> CB
    end

    subgraph WT["Worker Thread(s)"]
        VAL["Message Validation\n(NaN/Inf/Bounds/Endian)"]
        CONV["Layout Conversion / TF Lookup"]
        VAL --> CONV
    end

    CB -- "Latest Frame Slot:\nPointCloud2, Image, LaserScan" --> VAL
    CB -- "Ring Buffer:\nIMU, JointState" --> VAL
    CB -- "Bounded History:\nOdometry, TF" --> VAL
    CB -- "Ordered Queue:\nMarker, MarkerArray" --> VAL
    CONV -- "Double-Buffered CPU Staging\n+ Wake Signal" --> ENC
```

| 메시지 유형 | 큐 정책 | 지연 vs 손실 Trade-off |
|---|---|---|
| `PointCloud2`, `Image`, `LaserScan` | **Latest Frame (Overwrite)** | 최신 프레임 우선 → 지연 최소화, 처리 지연 시 중간 프레임 폐기 |
| `IMU` | **Ring Buffer (고정 크기)** | 고주파 연속성 유지, 오래된 샘플 덮어쓰기 |
| `Odometry` | **Bounded History** | 궤적 표시 유지 + 장기 실행 시 메모리 상한 보장 |
| `TF` | **Timestamp History (tf2)** | 보간 정확도 유지, 오래된 변환 자동 만료 |
| `Marker` / `MarkerArray` | **Ordered State Update** | ADD/MODIFY/DELETE 순서 보장 (Drop 불가, Backpressure 경고) |
| Recorded Data (`rosbag2`/`MCAP`) | **Playback Clock Sync** | 재생 타임스탬프 기준 결정론적 동기화 |

## 4. GPU Resource Ownership & Rendering Lifecycle

```mermaid
sequenceDiagram
    participant App as App / BamboUI Loop
    participant BR as BamboUI Renderer
    participant EDS as ExternalDawnSurface
    participant SR as bamboviz::SceneRenderer
    participant GPU as Dawn Device / Queue

    App->>BR: render(frame) [only when dirty or camera/data changed]
    BR->>EDS: prepare(now_seconds)
    BR->>GPU: ensure OffscreenTarget(RGBA8Unorm + Depth32Float)
    Note over BR,EDS: Resize only reallocates OffscreenTarget when viewport px size changes
    BR->>EDS: record_gpu(ExternalDawnContext)
    EDS->>SR: render(ctx: device, queue, encoder, color_view, depth_view, w, h)
    opt PointCloud dirty (NOT on camera motion)
        SR->>GPU: Upload via selected buffer strategy (zero realloc if capacity fits)
    end
    SR->>GPU: Update Camera UniformBuffer (P * V * T_fixed_sensor)
    opt Compute filter enabled
        SR->>GPU: ComputePass dispatch (pointcloud_filter.wgsl)
    end
    SR->>GPU: RenderPass (Depth32Float Clear=1.0, Less compare)
    SR->>GPU: Draw Grid + XYZ Axis (LineList)
    SR->>GPU: Draw PointCloud (PointList 1px or Instanced Quad 3/5px)
    BR->>GPU: Submit encoder (single submission)
    BR->>GPU: Composite OffscreenTarget.color_view into BamboUI UI pass (zero CPU copy)
    BR->>EDS: frame_complete(now_seconds)
    Note over App,GPU: Shutdown: destroy SceneRenderer resources before BamboUI calls device.Destroy()
```

### 소유권 규칙
- **Dawn `wgpu::Device` / `wgpu::Queue`**: BamboUI가 생성 및 소유 (`App` 종료 시 `device.Destroy()` 호출). `SceneRenderer`는 **비소유 핸들**을 참조하되 내부 파이프라인·버퍼·바인드그룹은 RAII로 소유하며, **BamboUI 종료 콜백 이전**에 `SceneRenderer::shutdown()`을 호출하여 안전하게 해제한다.
- **Offscreen Color & Depth Textures**: BamboUI `CustomSurfaceTarget`이 소유하고 리사이즈 시 재할당한다. `SceneRenderer`는 매 프레임 전달받은 `WGPUTextureView`만 사용한다.
- **PointCloud GPU Buffers**: `bamboviz::PointCloudBuffer`가 소유. 카메라 이동 시 절대 재할당하거나 재업로드하지 않는다.

## 5. 향후 PointCloud2 처리 파이프라인 설계 (Section 9)

- 모든 `PointCloud2`의 `fields`, `offset`, `datatype`, `count`, `width`, `height`, `point_step`, `row_step`, `is_bigendian`, `is_dense`를 검사하고, `XYZI`가 항상 16B라고 가정하지 않는다.
- **경로 1 (GPU Direct Layout Compatible)**: `x,y,z`가 `FLOAT32` 리틀엔디언이고 4바이트 정렬·밀집 레이아웃이면 원본 바이트 버퍼를 그대로 GPU Storage Buffer로 업로드하고 Vertex Shader에서 `point_step` 오프셋 기반으로 직접 디코딩한다.
- **경로 2 (Generic Layout)**: Big-endian, 비표준 `datatype`, `row_step` 패딩, 결측 필드가 있는 경우 Worker Thread에서 compact 배열로 리패킹하거나 Compute Shader로 정규화한다.
- **무효 데이터 처리**: `NaN`, `Inf`, 범위 외 좌표는 Compute Shader 또는 Vertex Shader에서 clip-space 밖으로 컬링(`w = 0` 또는 degenerate quad)하여 GPU 파이프라인 오류를 방지한다.
- **좌표 변환**: CPU에서 포인트 좌표를 변환하지 않고 Vertex Shader에서 수행:
  $$p_{\text{clip}} = P \cdot V \cdot T_{\text{fixed\_sensor}} \cdot p_{\text{sensor}}$$
  이를 통해 카메라 이동이나 TF 갱신 시 대용량 PointCloud 재업로드 비용을 0으로 유지한다.

## 6. 초기화, 종료 및 에러 처리
- **초기화**: BamboUI `Context::init_device()` → `TimestampQuery` 지원 여부 기록 → 어댑터 이름/백엔드/드라이버/`AdapterType`(DiscreteGPU vs CPU/SwiftShader) 로깅 → `SceneRenderer::init()`.
- **에러 처리**: WGSL 컴파일/파이프라인 생성 실패 및 `UncapturedErrorCallback`을 카운팅하여 UI 상태 표시 및 테스트 단언에 활용.
- **종료**: `SceneRenderer::shutdown()` → BamboUI `App` 종료 → `Context::shutdown()` (`device.Destroy()`).
- **외부 라이브러리 버전 관리**: `third_party/bamboui`는 커밋 `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` 고정, 수정 사항은 `patches/bamboui_custom_dawn_surface.patch`로 관리.
