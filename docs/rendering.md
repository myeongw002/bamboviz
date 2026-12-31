# Rendering Pipeline

`bamboviz_render` implements a custom WebGPU (Dawn/Vulkan) renderer shared by both the BamboUI desktop app and headless verification/benchmark tools.

## 1. Shaders (`shaders/`)
- **`lines.wgsl`**: Ground grid and RGB XYZ coordinate axes rendered with `LineList` and depth testing.
- **`pointcloud_pointlist.wgsl`**: 1 px native `PointList` vertex-pulling shader reading raw byte offsets from a read-only storage buffer (`@group(0) @binding(1)`). Applies `p_clip = P * V * T_fixed_sensor * p_sensor` directly on the GPU so camera motion and TF updates never re-upload point-cloud buffers.
- **`pointcloud_quad.wgsl`**: Expands each point into a camera-facing screen-space quad (2 triangles/point) for variable pixel sizes (`1`–`5+ px`), since WebGPU `PointList` is fixed at 1 px.
- **`pointcloud_filter.wgsl`**: Compute shader validating finite in-bounds points with atomic counter readback (verified in `test_render_core`).

Shaders are embedded at configure time into `generated/bamboviz_shaders.hpp` by CMake.

## 2. Depth Testing & Composition
- Offscreen target format: `RGBA8Unorm` color + `Depth32Float` depth (`CompareFunction::Less`, depth write enabled).
- Both reversed draw orders (A→B and B→A) are verified via GPU readback in `test_render_core`.
- Inside `bamboviz_app`, the offscreen color texture view is bound directly by BamboUI's compositor inside the same `WGPUCommandEncoder` (zero CPU readback, zero extra queue submission).

## 3. GPU Buffer Strategies (`src/gpu/point_cloud_buffer.cpp`)

Five strategies are implemented and benchmarked (`--buffer-strategy`):

| Strategy | Flag | Characteristics |
|---|---|---|
| `PersistentWriteBuffer` | `persistent` | Reuses persistent GPU capacity via `queue.WriteBuffer`; 3.3–3.5× slower upload than staging double buffer on large clouds (`1M`–`2M`). |
| **`SyncStagingDoubleBuffer`** (default) | `sync2` | Alternates two staging/GPU slots; `0.94 ms` (`1M`) / `1.80 ms` (`2M`), deterministic resource safety, saves `30.5–61.0 MiB` vs triple buffering. |
| `SyncStagingTripleBuffer` | `sync3` | Three slots; similar throughput to `sync2` with higher memory footprint. |
| `AsyncStagingDoubleBuffer` | `async2` | Non-blocking `MapAsync` state machine (`Available → Mapping → Mapped → Encoding → InFlight → Reusable`). |
| `AsyncStagingTripleBuffer` | `async3` | Three async staging slots. |

All capacity resizes preserve the previous valid GPU buffer until the new upload and bind group succeed (`ActiveCloudState`).

## 4. Zero-Re-upload Color Mapping
Changing `ColorMode` (`Flat`, `Height Z`, `Distance`, `Intensity`, `Reflectivity`, `RGB`, `Ring`), `Colormap` (`Turbo`, `Viridis`, `Grayscale`, `Rainbow`), `Invert`, range bounds, or camera pose updates only the small `PointUniforms` buffer—the raw point-cloud storage buffer is never re-uploaded.

## 5. Profiling & Bounded Memory
- `Profiler` caps sample vectors at `kMaxSamples = 16384` (ring overwrite).
- `PipelineTracker` records `T1`–`T12` `steady_clock` timestamps in a bounded `4096`-entry ring buffer.
- Hardware `TimestampQuery` support is verified in `test_render_core` (`~0.01–0.22 ms` GPU time for `123K`–`1M` points on RTX 5070).
