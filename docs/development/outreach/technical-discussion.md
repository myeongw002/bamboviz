# Technical Discussion Draft (BamboUI Maintainers)

> Draft only — not posted externally.

---

Hi,

While building `bamboviz` (a C++20 + WebGPU ROS 2 point-cloud visualizer) against commit `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7`, I ran into a few questions regarding custom WebGPU rendering inside BamboUI and wanted to check whether there are already intended idioms I overlooked.

### Context
For robotics point clouds (100K–5M+ dynamic points at 10–30 Hz), I needed:
1. A **`Depth32Float`** attachment on the custom 3D offscreen target.
2. Full **custom WGSL + storage buffers** and **compute shader dispatch** on BamboUI's active `WGPUDevice`.
3. **Zero CPU readback / single `WGPUCommandEncoder`** composition inside the same frame.
4. **Event-driven wake-up** from a background ROS 2 worker thread without running a fixed 60 Hz animation loop.

### Questions
1. **Existing Native Surface APIs:** At `565f68d6`, `BAMBOO_NATIVE_MODE_GPU_COMMANDS` appeared to allocate its offscreen target with `with_depth = false`, and I did not find a public compute pipeline/dispatch API. Is depth/compute planned for `NativeSurface`, or is a separate surface hook (like `ExternalDawnSurface`) closer to your design?
2. **Shared Dawn Device & Resource Ownership:** My local patch passes non-owning `void*` C handles (`WGPUDevice`, `WGPUQueue`, `WGPUCommandEncoder`, `WGPUTextureView`) during `record()`, plus a pre-device-destruction `ShutdownFn`. Does this ownership model align with how BamboUI expects extensions to interact with Dawn, especially across future `DeviceLost` or backend changes?
3. **Animation Scheduling & Early Wake-up:** In `src/core/app.cpp`, `glfwWaitEventsTimeout(timeout - 0.001)` wakes ~1 ms early, while `renderer.cpp` resets `m_next_animation_time = infinity` each frame. With a quantized `content_signature()` tick, early wake-ups collided on the same tick; conversely, resetting `m_next_animation_time = op.custom_time + 1/paint_hz` every frame drifted a 60 Hz request to ~65–73 Hz. In Phase 3.7 I tracked `external_gen` and a fixed-grid `external_next_time` inside `CustomSurfaceTarget` (`gpu_surfaces.cpp`), which locked fixed-rate pacing cleanly to `59.3–59.9 Hz`. I also hooked `CustomPaintSource::frame_complete()` as a post-`Queue::Submit` callback with zero changes to `renderer.cpp`. Is there a cleaner core-level pattern you'd prefer?
4. **Secondary Pointer Button Dragging:** `on_pointer_move` appears to fire only while `m_pressed` (left mouse button) is true. I'm currently handling right/middle-button camera panning inside `on_hover_move`. Would supporting drag tracking for secondary buttons in core make sense?
5. **Small Opt-in Options:** Are `WindowOptions::scale_to_monitor` (default `true`), `GetAdapterInfo()` fallback in `wrap_wgpu_device()`, and configurable `TimestampQuery` / high storage buffer limits useful additions upstream?

Standalone repro (no ROS 2): `examples/minimal_dawn_surface/`  
Full design notes: `docs/bamboui/external-dawn-surface.md`

Thanks for your time and feedback!
