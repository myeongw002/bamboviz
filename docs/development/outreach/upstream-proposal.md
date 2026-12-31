# Upstream Proposal Draft: Optional `ExternalDawnSurface` / Depth-Enabled Custom GPU Hook

> Draft only — not submitted as a PR or posted externally.

## 1. Problem Statement
Applications embedding custom WebGPU renderers (CAD, scientific/robotics visualization, GIS, simulation viewports) inside BamboUI need direct access to:
- Custom WGSL render and compute pipelines (including large storage buffers).
- Hardware depth testing (`Depth32Float`).
- Event-driven invalidation from background data-ingestion threads.
- Zero-CPU-copy composition inside BamboUI's active frame without maintaining a second `WGPUDevice` and cross-device texture synchronization.

## 2. Existing Workarounds
- **`BAMBOO_NATIVE_MODE_PIXELS`:** Requires CPU readback/upload every frame.
- **`BAMBOO_NATIVE_MODE_SHARED_TEXTURE`:** Requires a separate `WGPUDevice`, DMA-BUF/sync-FD negotiation, and extra GPU queue submissions.
- **`BAMBOO_NATIVE_MODE_GPU_COMMANDS`:** Closest match, but at commit `565f68d6` creates targets with `with_depth = false` and does not expose compute pass/dispatch or arbitrary raw Dawn handles.

## 3. Proposed API (Conceptual — Open to Redesign)
A minimal `CustomPaintSource` subclass (`ExternalDawnSurface`) or an extension to `NativeSurface` that provides:
- `ExternalDawnContext` (non-owning `WGPUInstance`, `WGPUDevice`, `WGPUQueue`, `WGPUCommandEncoder`, `color_view`, optional `depth_view`, `width`, `height`, `device_generation`, `has_timestamp_query`, `adapter_name`, `backend`).
- `RecordFn` (valid only inside the frame callback; must leave no pass open).
- `PostSubmitFn` (reuses existing `CustomPaintSource::frame_complete()` invoked right after `m_queue.Submit()`, requiring zero changes to `renderer.cpp`).
- `ShutdownFn` (invoked before BamboUI destroys the shared `WGPUDevice`).
- `invalidate()`, `generation()`, and a thread-safe `wake_main_loop()` (atomic flag + `glfwPostEmptyEvent()`).
- Fixed-grid pacing (`external_next_time`) so early loop wake-ups and unrelated UI repaints do not drift `paint_hz`.

Alternative designs worth discussing:
1. Extending `BAMBOO_NATIVE_MODE_GPU_COMMANDS` with `with_depth = true` and an explicit compute API instead of adding a new `CustomPaintKind`.
2. Exposing a strongly typed C ABI struct (`BambooExternalGpuContext`) with a struct-size / ABI-version field instead of `std::string` fields.
3. Gating `ExternalDawnSurface` behind a CMake option so users who don't link Dawn directly pay zero API surface cost.

## 4. Compatibility & Risks
- **Backward compatibility:** Additive only; all existing widgets, `Scene3D`, `ShaderSurface`, `Canvas2D`, and `NativeSurface` paths remain untouched.
- **Main risk (ABI coupling):** Callers must match BamboUI's linked Dawn version/ABI. A versioned C struct or `device_generation` contract can help guard mismatches.
- **Platform risk:** Currently verified only on Linux X11 + Vulkan (NVIDIA).

## 5. Minimal Example & Testing
- Self-contained demo (zero ROS 2): `examples/minimal_dawn_surface/`
- Suggested tests:
  - Offscreen depth occlusion test with reversed draw orders (A→B vs B→A).
  - Compute dispatch + storage buffer readback test.
  - Resize stress test (zero validation errors).
  - Background-thread `wake_main_loop()` test under event-driven idle mode.

## 6. Maintenance Considerations
- Keep domain logic (robotics, ROS 2, shaders) outside BamboUI.
- If upstream adopts any subset of this design (e.g., `with_depth`, `scale_to_monitor`, `GetAdapterInfo()` fallback, or race-free wake-up), `bamboviz` can drop the corresponding local patch cleanly.
