# BamboUI Integration Patches

`bamboviz` builds against a **pinned** checkout of [Scrakk-Team/bamboui](https://github.com/Scrakk-Team/bamboui):

- **Base Commit:** `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` (verified identical to upstream `origin/HEAD` on 2026-12-31)
- **Pinned Dawn Tag:** `5d740418dea3c204d82fc369305bd5f8c76f1d49` (fetched automatically by BamboUI CMake)
- **License:** Apache-2.0 (original BamboUI headers and notices are preserved)

Patches are applied automatically and idempotently by [`scripts/bootstrap.sh`](../../scripts/bootstrap.sh) in numeric order. No manual header copying is required.

## Patch Inventory

| Patch | Purpose | Modified / Added Files | Depends On |
|---|---|---|---|
| [`0001-external-dawn-surface.patch`](0001-external-dawn-surface.patch) | Adds `CustomPaintKind::ExternalDawn` and `bamboo::gpu::ExternalDawnSurface` for zero-CPU-copy shared `WGPUDevice` / `WGPUQueue` / `WGPUCommandEncoder` rendering into a depth-enabled offscreen target (`RGBA8Unorm` + `Depth32Float`). Includes microsecond animation tick precision, `m_next_animation_time` scheduling inside the `ExternalDawn` branch, thread-safe `wake_main_loop()` (atomic flag + `glfwPostEmptyEvent()`), and pre-device-destruction shutdown notification. | `include/bamboo/gpu/ExternalDawnSurface.hpp` (new), `include/bamboo/ui/custom_paint.hpp`, `src/render/gpu_surfaces.cpp`, `src/render/renderer.hpp`, `src/core/app.cpp` | Base commit |
| [`0002-gpu-capabilities.patch`](0002-gpu-capabilities.patch) | Requests `wgpu::FeatureName::TimestampQuery` when supported by the adapter and raises `maxStorageBufferBindingSize` (up to 512 MiB) and `maxBufferSize` (up to 1 GiB) clamped to adapter limits for large point clouds. | `src/gpu/dawn/shared_features.hpp`, `src/gpu/dawn/context.cpp`, `src/gpu/device.cpp` | Base commit |
| [`0003-adapter-information.patch`](0003-adapter-information.patch) | Populates `adapter_name` and `backend` in `wrap_wgpu_device()` via `device.GetAdapterInfo()` when omitted by the caller. | `src/gpu/bridge.cpp` | Base commit |
| [`0004-window-scaling.patch`](0004-window-scaling.patch) | Adds `WindowOptions::scale_to_monitor` (default `true`, preserving existing BamboUI behavior) so applications managing their own DPI/viewport dimensions can request exact window pixel sizes via `GLFW_SCALE_TO_MONITOR`. | `include/bamboo/core/app.hpp`, `src/core/app.cpp` | Base commit |

> **Note on patch grouping:** Animation scheduling (`content_signature` microsecond tick + `m_next_animation_time` refresh + `wake_main_loop`) is kept inside `0001-external-dawn-surface.patch` because all three live inside the newly introduced `ExternalDawnSurface` implementation and cannot be applied independently of `0001`.

## Expected Behavior
- Zero changes to existing BamboUI built-in widgets, `ShaderSurface`, `Canvas2D`, `Scene3D`, or `NativeSurface` modes.
- `ExternalDawnSurface` callbacks receive non-owning Dawn handles valid only for the duration of `record()`.

## Known Limitations
- Passes raw `void*` C handles (`WGPUDevice`, `WGPUQueue`, `WGPUCommandEncoder`, `WGPUTextureView`) to avoid leaking Dawn headers into BamboUI's public header surface; callers must match Dawn's ABI (`5d740418`).
- Tested on Ubuntu 24.04 x86_64 with X11 + Vulkan (NVIDIA). Wayland, macOS Metal, and Windows D3D12 are untested.

## Manual Verification
```bash
git clone https://github.com/Scrakk-Team/bamboui.git /tmp/bamboui_check
git -C /tmp/bamboui_check checkout 565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7
for p in patches/bamboui/000*.patch; do
    git -C /tmp/bamboui_check apply --check "$p" && git -C /tmp/bamboui_check apply "$p"
done
```

For full design details, resource ownership, and thread-safety rules, see [`docs/bamboui/external-dawn-surface.md`](../../docs/bamboui/external-dawn-surface.md).
