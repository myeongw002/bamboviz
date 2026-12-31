# Minimal `ExternalDawnSurface` Example

A standalone C++20 example demonstrating how to render custom WebGPU content inside a BamboUI window by sharing BamboUI's active `WGPUDevice`, `WGPUQueue`, and `WGPUCommandEncoder` with zero CPU readback.

**Dependencies:** BamboUI (with `patches/bamboui/` applied) and Dawn only. **No ROS 2, Eigen, PCL, or `bamboviz` core library required.**

## Features
- Shared `WGPUDevice`, `WGPUQueue`, `WGPUCommandEncoder`
- Custom WGSL shader (`cube.wgsl`) with vertex & uniform buffers
- `Depth32Float` depth attachment (`CompareFunction::Less`, back-face culling)
- Interactive orbit camera (drag to rotate, scroll to zoom)
- Viewport resize handling, Animation toggle, Reset Camera button
- Live FPS and GPU adapter readout

## Screenshot

![Minimal ExternalDawnSurface Example](screenshot.png)

## Build & Run

From the repository root (after running `./scripts/bootstrap.sh`):

```bash
cmake -S examples/minimal_dawn_surface -B examples/minimal_dawn_surface/build -DCMAKE_BUILD_TYPE=Release
cmake --build examples/minimal_dawn_surface/build -j$(nproc)
./examples/minimal_dawn_surface/build/minimal_dawn_surface
```

Optional automated smoke test:

```bash
./examples/minimal_dawn_surface/build/minimal_dawn_surface --smoke-frames 10
```

See [`docs/bamboui/external-dawn-surface.md`](../../docs/bamboui/external-dawn-surface.md) for the full API design, resource ownership contract, thread-safety rules, and known limitations.
