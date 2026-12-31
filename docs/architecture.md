# Architecture

`bamboviz` is structured to keep GPU rendering, UI scaling, ROS 2 ingestion, and desktop windowing strictly separated.

## 1. Module Dependency Graph

```mermaid
flowchart TB
    APP["bamboviz_app\nsrc/app/bamboui_main.cpp"]
    BAMBOO["libbamboo.so\n(BamboUI + patches/bamboui)"]
    THEME["bamboviz_ui_theme\nsrc/ui/ui_theme.cpp"]
    ROS2["bamboviz_ros2 (optional)\nsrc/ros2/"]
    RENDER["bamboviz_render\nsrc/render, gpu, camera, scene, profiling"]
    DAWN["Dawn / WebGPU / Vulkan"]
    RCL["rclcpp / sensor_msgs / tf2_ros"]

    APP --> BAMBOO
    APP --> THEME
    APP --> RENDER
    APP -.->|BAMBOVIZ_ENABLE_ROS2| ROS2
    ROS2 --> RENDER
    ROS2 --> RCL
    RENDER --> DAWN
    BAMBOO --> DAWN
```

- `bamboviz_render` and `bamboviz_ui_theme` have **zero dependencies on BamboUI or ROS 2**.
- Headless binaries (`bamboviz_standalone`, `bamboviz_bench*`, `test_render_core`) link directly to `bamboviz_render` + `dawn::webgpu_dawn`.

## 2. Threading & Event-Driven Data Flow

```mermaid
sequenceDiagram
    participant DDS as ROS 2 Executor Thread
    participant W as Worker Thread
    participant TF as tf2_ros Dedicated Thread
    participant UI as Main / Render Thread (BamboUI + Dawn)

    DDS->>W: RawSlot overwrite (latest raw msg, subscription_epoch)
    Note over DDS,W: raw_cv_.notify_one() (non-blocking)
    W->>W: PointCloud2Parser (Direct or Generic)
    W->>TF: lookupTransform (ExactTimestamp / BoundedWait / LatestFallback)
    TF-->>W: T_fixed_sensor or TfFailureReason
    alt tf_ok == false
        W->>UI: Update tf_stale status only (NEVER publish invalid snapshot)
    else tf_ok == true and epochs match
        W->>UI: Atomic swap latest_snap_
        W->>UI: surface->invalidate() + ExternalDawnSurface::wake_main_loop()
    end
    Note over UI: glfwWaitEventsTimeout wakes (atomic flag prevents lost wake-up)
    UI->>UI: SceneRenderer::commit_point_cloud() (atomic ActiveCloudState swap)
    UI->>UI: Encode pass into shared WGPUCommandEncoder (zero CPU copy)
    UI->>UI: BamboUI m_queue.Submit() → frame_complete() post-submit callback
```

> **Note (Phase 3.7):** `ExternalDawnSurface` separates `gpu_committed`, `unique_encoded`, true post-submit `unique_submitted` (via `CustomPaintSource::frame_complete()`), and `gpu_completed` (`OnSubmittedWorkDone(AllowProcessEvents)`). Fixed-rate mode locks onto a grid (`external_next_time`) rather than resetting per frame, and Event-driven mode uses an idle-sleeping CV thread to retry busy-upload skips after `5 ms`.

## 3. Atomic Render State (`ActiveCloudState`)

To guarantee that a point cloud is **never** rendered with a mismatched transform or layout after a failed upload, busy skip, or bind-group error, `SceneRenderer::commit_point_cloud()` bundles:
- `sequence_id`, `subscription_epoch`, `upload_generation`, `msg_stamp_ns`
- `source_topic`, `source_frame`, `fixed_frame`
- `tf_matrix` (`T_fixed_sensor`), `GpuPointLayoutDesc`

Only after layout validation, GPU buffer upload, **and** candidate `wgpu::BindGroup` creation all succeed does `SceneRenderer` swap `pc_bg_` and `active_state_` atomically. On any failure, the previous valid cloud, transform, layout, and sequence ID remain untouched.

## 4. Epoch Fencing

Two independent monotonic epochs prevent stale data leakage without breaking live subscriptions:
- **`subscription_epoch_`**: Incremented on `subscribe_pointcloud()` and `unsubscribe()`. Discards delayed callbacks and worker results from superseded topics.
- **`frame_epoch_`**: Incremented on `set_fixed_frame()`. Cancels in-flight worker transforms computed for the old fixed frame while keeping the active ROS 2 subscription alive.

## 5. Resource Ownership & Shutdown

- **BamboUI owns** `WGPUInstance`, `WGPUDevice`, `WGPUQueue`, per-frame `WGPUCommandEncoder`, and the offscreen `RGBA8Unorm` + `Depth32Float` targets.
- **`SceneRenderer` owns** WGSL shader modules, pipelines, uniform/vertex buffers, point-cloud storage/staging buffers, and bind groups.
- **Shutdown order:** `App::run()` invokes `ExternalDawnSurface::notify_shutdown()` → `renderer.shutdown()` releases all child GPU objects → BamboUI calls `m_gpu.shutdown()` → `glfwDestroyWindow` / `glfwTerminate()`. Automated `--max-runtime` / `--smoke-frames` / `SIGTERM` exits flush logs and terminate via `std::_Exit(0)` to avoid static-destructor races with active UI threads.
- For the full `ExternalDawnSurface` handle contract, see [`bamboui/external-dawn-surface.md`](bamboui/external-dawn-surface.md).
