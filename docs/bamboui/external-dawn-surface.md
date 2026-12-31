# `ExternalDawnSurface` Technical Design & Proposal

> **Independent Project Notice:** `bamboviz` is an independent project and is not officially affiliated with or endorsed by the BamboUI or ROS 2 projects. The extension described here lives as local patches under [`patches/bamboui/`](../../patches/bamboui/README.md) against BamboUI commit `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` (which also matched upstream `origin/HEAD` on 2026-12-31).

## 1. Motivation

Real-time robotics visualization imposes requirements that differ from general 2D UI or small 3D widgets:

- **Large dynamic geometry:** 100K–5M+ points arriving at 10–30 Hz (16–80 MB/msg for `PointCloud2`).
- **Custom WGSL rendering pipelines:** `PointList` and instanced-quad shaders decoding raw sensor layouts (e.g., arbitrary `point_step` strides, `intensity`, `ring`, packed `rgb`) directly from storage buffers with vertex-side TF matrix transforms (`P * V * T_fixed_sensor * p_sensor`).
- **True hardware depth testing:** Interleaved grid, axes, and multi-million-point scenes require a `Depth32Float` attachment with proper `CompareFunction::Less` occlusion independent of draw order.
- **Compute shader support:** GPU-side filtering, reduction, and future culling/downsampling on the same `WGPUDevice`.
- **Minimal CPU copy & submission overhead:** Reusing BamboUI's active `WGPUDevice`, `WGPUQueue`, and `WGPUCommandEncoder` lets the 3D scene record directly into an offscreen target that BamboUI's compositor samples inside the same frame—with zero CPU readback and zero extra `wgpu::Queue::Submit`.

## 2. Comparison of Existing BamboUI Integration Options

Verified directly against BamboUI commit `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7`:

| Option | Depth Buffer | Custom WGSL / Storage Buffers | Compute Dispatch | Shared Device & Encoder | CPU Readback / Extra Copy | Notes |
|---|---|---|---|---|---|---|
| Built-in `Scene3D` | Yes (`with_depth=true`) | Limited to built-in materials/scene graph | No | Internal | No | Great for standard meshes/lights; not designed for custom storage-buffer point-cloud decoding. |
| `BAMBOO_NATIVE_MODE_PIXELS` | Caller-managed (software/other) | N/A | N/A | No | **Yes** (CPU upload every update) | Too expensive for 1080p/1440p real-time 3D viewports. |
| `BAMBOO_NATIVE_MODE_PRIMITIVES` | No | No | No | Internal | No | Designed for 2D vector primitives. |
| `BAMBOO_NATIVE_MODE_SHARED_TEXTURE` | Caller-managed | Yes (separate renderer) | Yes (separate renderer) | No (separate device + cross-device sync) | GPU-side texture import + sync | Viable alternative, but requires a second `WGPUDevice`, DMA-BUF/sync-FD negotiation, and extra GPU submission. |
| `BAMBOO_NATIVE_MODE_GPU_COMMANDS` | **No** (`with_depth=false` at pinned commit) | Partial (no public compute pipeline/dispatch API) | No | Partial | No | Closest built-in hook, but lacked depth attachment and compute pipeline access at `565f68d6`. |
| **`ExternalDawnSurface` (proposed)** | **Yes** (`Depth32Float`) | **Full WebGPU / WGSL** | **Yes** (full `WGPUDevice`) | **Yes** (same device, queue, encoder) | **No** CPU copy, no extra submit | Minimal ~140-line patch (+ new header) with zero changes to existing modes. |

> Earlier upstream commits or future BamboUI releases may expand `NativeSurface` depth or compute capabilities; this table reflects strictly commit `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7`.

## 3. Proposed Extension

### 3.1 API Overview (`include/bamboo/gpu/ExternalDawnSurface.hpp`)

```cpp
struct ExternalDawnContext {
    void* instance = nullptr;         // WGPUInstance (non-owning)
    void* device = nullptr;           // WGPUDevice (non-owning)
    void* queue = nullptr;            // WGPUQueue (non-owning)
    void* command_encoder = nullptr;  // WGPUCommandEncoder (non-owning, no pass open)
    void* color_view = nullptr;       // WGPUTextureView (RGBA8Unorm, non-owning)
    void* depth_view = nullptr;       // WGPUTextureView (Depth32Float, non-owning)
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t device_generation = 0;
    double now_seconds = 0.0;
    bool has_timestamp_query = false;
    bool depth_enabled = true;
    std::string adapter_name{};
    std::string backend{};
};

class ExternalDawnSurface final : public CustomPaintSource {
public:
    using RecordFn   = std::function<bool(const ExternalDawnContext&, std::string* error)>;
    using ShutdownFn = std::function<void()>;

    void set_record_callback(RecordFn fn);
    void set_shutdown_callback(ShutdownFn fn);
    void set_animated(bool value);
    void set_paint_hz(float hz);
    void set_with_depth(bool value);
    void set_premultiplied(bool value);

    void invalidate() const;
    static void wake_main_loop(); // atomic flag + glfwPostEmptyEvent()
};
```

### 3.2 Frame Recording & Scheduling
- `Renderer::execute_custom_surface_op()` allocates/resizes an `OffscreenTarget` (`RGBA8Unorm` + optional `Depth32Float`) clamped to `m_gpu->limits().max_offscreen_dimension`.
- Before calling `ext.record(ctx, &err)`, BamboUI checks `!entry.external_has_rendered || entry.external_sig != sig || ext.animated()`.
- **Animation Scheduling Fix:** At pinned commit `565f68d6`, `app.cpp` wakes ~1 ms early (`timeout - 0.001`) while `renderer.cpp` resets `m_next_animation_time = infinity` each frame. Using quantized `now_seconds * paint_hz` ticks caused early wake-ups to collide on the same signature and stall `m_next_animation_time` at `infinity` (`0.053 FPS`). Switching `content_signature()` to microsecond ticks and updating `m_next_animation_time` directly inside the `ExternalDawn` branch restored exact `30 / 60 / 120 Hz` pacing.
- **Event-Driven Wake-Up:** `ExternalDawnSurface::wake_main_loop()` sets `std::atomic<bool> g_external_dawn_wake` and calls `glfwPostEmptyEvent()`. `app.cpp` checks this flag both **before** and **after** `glfwWaitEventsTimeout()`, setting `state.m_needs_render = true` (paint-only path, avoiding full UI layout rebuild) and eliminating lost wake-ups.

## 4. Resource Ownership Contract

| Handle | Created By | Destroyed By | Valid Lifetime | Borrowing Rules |
|---|---|---|---|---|
| `WGPUInstance` | BamboUI | BamboUI | Until `m_gpu.shutdown()` | Do not release. |
| `WGPUDevice` | BamboUI | BamboUI | Until `m_gpu.shutdown()` | Must release all child buffers/pipelines in `ShutdownFn` before BamboUI destroys the device. |
| `WGPUQueue` | BamboUI | BamboUI | Until `m_gpu.shutdown()` | Use `WriteBuffer` / staging copies; do **not** call `Submit` on the borrowed encoder. |
| `WGPUCommandEncoder` | BamboUI | BamboUI | **Inside `record()` only** | Never retain across frames; must leave no render/compute pass open when `record()` returns. |
| `color_view` (`RGBA8Unorm`) | BamboUI | BamboUI | **Inside `record()` only** | Invalidated on resize or shutdown; never cache. |
| `depth_view` (`Depth32Float`) | BamboUI | BamboUI | **Inside `record()` only** | `nullptr` when `depth_enabled == false`; never cache. |
| Vertex / Storage / Uniform Buffers | External renderer | External renderer | Until `ShutdownFn` or resize | Must match `device_generation`. |
| Pipelines / Shader Modules / Layouts | External renderer | External renderer | Until `ShutdownFn` | Compiled against `RGBA8Unorm` + `Depth32Float`. |
| Bind Groups | External renderer | External renderer | Until buffer resize or `ShutdownFn` | Rebuild atomically on buffer capacity growth. |
| `OffscreenTarget` (backing textures) | BamboUI | BamboUI | Managed by `m_custom_targets` | Resized automatically when logical/scale dimensions change. |

## 5. Thread Safety

- **UI / Main Thread:** Owns `App::run()`, calls `record()` and `ShutdownFn`, encodes all WebGPU commands, and submits the frame.
- **Background Worker Threads (e.g., ROS 2 ingestion):** Must **not** touch `WGPUCommandEncoder`, `color_view`, `depth_view`, or invoke `record()` directly. They may safely call `surface->invalidate()` (atomic increment) and `ExternalDawnSurface::wake_main_loop()` (atomic flag + `glfwPostEmptyEvent()`).
- **Shutdown Ordering:** `app.cpp` invokes `notify_shutdown()` on every `ExternalDawn` node **before** calling `state.m_gpu.shutdown()` and `glfwTerminate()`.

## 6. Error Handling

- **Implemented:** If `record()` returns `false`, `ExternalDawnSurface` stores the error string, sets `failed = true`, and BamboUI logs the error once without crashing. Offscreen target creation/resize failure sets `entry.failed = true` and skips composition safely.
- **Not yet implemented (future work):** Full `device_generation` recovery / automatic pipeline rebuild after `DeviceLost`; surfacing `error()` automatically as a built-in fallback widget when `record()` fails.

## 7. Performance Characteristics

- **CPU Readback:** Zero (stays strictly on GPU).
- **Texture Copy:** Zero extra copy to BamboUI; BamboUI's compositor directly binds `entry.native_raw_view`.
- **Extra GPU Submission:** Zero (recorded into BamboUI's active `WGPUCommandEncoder`).
- **Extra Render Pass:** One offscreen render pass per dirty frame (plus compute pass only if the caller dispatches one).
- **Measured CPU Encode Overhead:** `~0.01–0.04 ms` for 1M-point `PointList` encoding on RTX 5070 Vulkan.

## 8. Minimal Standalone Example

See [`examples/minimal_dawn_surface/`](../../examples/minimal_dawn_surface/README.md) for a self-contained, ROS 2-free C++20 example (depth-tested rotating cube, orbit camera, zoom, resize, FPS, adapter info).

## 9. Known Limitations

- **ABI Coupling:** Passing `void*` handles assumes caller and BamboUI link the same Dawn headers/ABI (`5d740418dea3c204d82fc369305bd5f8c76f1d49`).
- **Platform Coverage:** Validated on Ubuntu 24.04 x86_64 + X11 + Vulkan (NVIDIA). Wayland, macOS Metal, and Windows D3D12 have not been tested.
- **No Built-in Device-Lost Recovery:** Callers should observe `ctx.device_generation` and rebuild resources if it changes.
- **Internal BamboUI Dependency:** Relies on `Renderer::m_custom_targets`, `gpubridge`, and `App::run()` loop internals.

## 10. Upstream Discussion: General vs Project-Specific

- **Potentially useful upstream:**
  1. Depth-attachment option (`with_depth`) on custom GPU command surfaces.
  2. `WindowOptions::scale_to_monitor` opt-out for apps that manage their own logical/physical scaling.
  3. Adapter name/backend fallback via `GetAdapterInfo()` in `wrap_wgpu_device()`.
  4. Race-free external wake-up hook for event-driven custom surfaces (avoiding early-wake animation stall).
  5. Optional configurable buffer limits / `TimestampQuery` feature opt-in.
- **Keep project-specific:** ROS 2 ingestion, `PointCloud2` shaders, `ActiveCloudState`, and TF2 logic remain completely outside BamboUI.
