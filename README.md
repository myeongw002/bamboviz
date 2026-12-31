<div align="center">

# bamboviz

**A lightweight, GPU-accelerated ROS 2 visualization tool built with C++20, BamboUI, and WebGPU.**

[English](README.md) | [한국어](README.ko.md)

![C++20](https://img.shields.io/badge/C%2B%2B-20-blue)
![ROS 2](https://img.shields.io/badge/ROS%202-Jazzy%20(optional)-22314E)
![Platform](https://img.shields.io/badge/Platform-Ubuntu%2024.04%20x86__64-E95420)
![Graphics](https://img.shields.io/badge/Graphics-WebGPU%20%2F%20Dawn%20%2F%20Vulkan-6E4AFF)
![Status](https://img.shields.io/badge/Status-Early%20Development-orange)

</div>

> **Independent Project Notice:** `bamboviz` is an independent experimental project and is not officially affiliated with or endorsed by the BamboUI or ROS 2 projects. No Qt or OGRE dependencies and no RViz2 source code are used.

![bamboviz synthetic demo preview](assets/demo/bamboviz-demo.webp)

---

## Key Features

- **Custom WebGPU Renderer (`bamboviz_render`)**: C++20 rendering core using Dawn/Vulkan with `Depth32Float` depth testing, custom WGSL shaders (`PointList` and instanced quads), compute shader support, and GPU timestamp queries. Zero dependency on BamboUI or ROS 2.
- **Native BamboUI Integration**: Shares BamboUI's active `WGPUDevice`, `WGPUQueue`, and `WGPUCommandEncoder` via local patches (`ExternalDawnSurface`), compositing the 3D viewport into the UI tree with no CPU readback.
- **Optional ROS 2 Jazzy Support (`bamboviz_ros2`)**:
  - Dedicated executor and worker threads with latest-frame overwriting and epoch fencing on topic/frame changes.
  - Topic browser with QoS presets (`Auto`, `SensorData`, `Reliable`, `BestEffort`, `TransientLocal`) and incompatibility warnings.
  - `PointCloud2` **Direct / Generic dual-path** decoding, 7 color modes (`Flat`, `Height Z`, `Distance`, `Intensity`, `Reflectivity`, `RGB`, `Ring`), and 4 colormaps (`Turbo`, `Viridis`, `Grayscale`, `Rainbow`) with zero re-upload when changing color settings.
  - `tf2_ros` transform lookup with explicit policies (`ExactTimestamp` default, `BoundedWait`, `LatestFallback` opt-in, `RejectInvalid`), atomic cloud+transform GPU commits, and stale-TF indicators.
- **Event-Driven Rendering**: Default ROS 2 mode wakes only on new snapshots, camera motion, or UI interaction—dropping idle static CPU usage below 1% while preserving full frame delivery.
- **Interactive Controls & UI Scaling**: Mouse orbit/pan/zoom, keyboard camera navigation (`WASD`, `Q/E`, Arrow keys, `R`, `G`, `X`, `Space`), DPI-aware UI scaling (`Auto`, `100%`–`250%`, `Ctrl + / - / 0`), and a resizable collapsible sidebar.

## Screenshots

| Main Application (ROS 2 Live) | KITTI 64-Channel LiDAR | Standalone `ExternalDawnSurface` |
|---|---|---|
| ![Overview](assets/screenshots/overview.png) | ![KITTI](assets/screenshots/kitti-lidar.png) | ![ExternalDawnSurface](assets/screenshots/external-dawn-surface.png) |

## Quick Start

### Without ROS 2 (Synthetic Demo & Standalone Example)

```bash
git clone https://github.com/myeongw002/bamboviz.git
cd bamboviz

# Clone pinned BamboUI, apply patches/bamboui/, fetch Dawn, build libbamboo.so
./scripts/bootstrap.sh

# Build core, GUI viewer, tests, benchmarks, and standalone example
./scripts/build.sh --release

# Launch synthetic 1M-point demo
./build/bamboviz_app --points 1000000

# Run standalone ROS 2-free ExternalDawnSurface cube example
./build/examples/minimal_dawn_surface/minimal_dawn_surface
```

### With ROS 2 Jazzy

```bash
source /opt/ros/jazzy/setup.bash
./scripts/build.sh --release --ros2

./build/bamboviz_app --ros-topic /points_raw --fixed-frame map
```

For system prerequisites and troubleshooting, see [`docs/installation.md`](docs/installation.md).

## Architecture

`bamboviz` separates framework-agnostic rendering (`bamboviz_render`), UI scaling (`bamboviz_ui_theme`), optional ROS 2 ingestion (`bamboviz_ros2`), and the BamboUI desktop shell (`bamboviz_app`).

See [`docs/architecture.md`](docs/architecture.md) for Mermaid diagrams covering the threading model, `ActiveCloudState` atomic GPU commits, event-driven wake-ups, and resource ownership.

## BamboUI Integration (`ExternalDawnSurface`)

To help BamboUI maintainers and WebGPU developers evaluate the shared-device approach without installing ROS 2, we provide:

- [`patches/bamboui/`](patches/bamboui/README.md) — 4 ordered, self-contained patches against BamboUI commit `565f68d6`
- [`examples/minimal_dawn_surface/`](examples/minimal_dawn_surface/README.md) — standalone rotating cube demo (BamboUI + Dawn only)
- [`docs/bamboui/external-dawn-surface.md`](docs/bamboui/external-dawn-surface.md) — API, ownership contract, thread safety, and known limitations

## Performance Snapshot (Controlled Local Measurements, Phase 3.7)

Measured on Ubuntu 24.04, NVIDIA GeForce RTX 5070 (Vulkan), ROS 2 Jazzy (`rmw_fastrtps_cpp`), Reliable QoS, **`n = 5` independent 30 s runs** (`5 s` warm-up after `--ready-file` / subscription discovery; `1227×720` `bamboviz` viewport vs `1280×720` RViz2 window, `incompatible QoS = 0`, `tf_rejected = 0`).

| Scenario | `bamboviz` Event-Driven CPU (Mean ± 95% CI) | `bamboviz` Fixed 60 Hz CPU (Mean ± 95% CI) | `rviz2` 60 Hz CPU (Mean ± 95% CI) | `bamboviz` Event `cb→submit` Med | `bamboviz` / `rviz2` RSS (MiB) |
|---|---:|---:|---:|---:|---:|
| `D0_Idle` (0 pts) | **1.21 ± 0.02%** (`0.0 FPS`) | 14.63 ± 0.57% (`59.8 Hz`) | 18.27 ± 0.42% | N/A | **157.0** / 166.8 |
| `D1_Static_1M` (`--once`) | **1.32 ± 0.05%** (`0.0 FPS`) | 15.38 ± 0.67% (`59.9 Hz`) | 20.08 ± 0.84% | 35.78 ms | **250.2** / 294.1 |
| `D2_Dyn_100K_10Hz` | **4.85 ± 0.21%** (`10.0 Hz`) | 16.14 ± 0.38% (`59.9 Hz`) | 23.97 ± 0.91% | **1.85 ms** | **176.1** / 208.6 |
| `D3_Dyn_500K_10Hz` | **6.98 ± 0.25%** (`9.7 Hz`) | 17.81 ± 0.68% (`59.7 Hz`) | 41.86 ± 0.60% | **2.93 ms** | **235.8** / 306.8 |
| `D4_Dyn_1M_10Hz` | **9.66 ± 0.20%** (`9.8 Hz`) | 21.30 ± 1.62% (`59.3 Hz`) | 66.63 ± 0.93% | **5.04 ms** | **308.9** / 404.1 |
| `D5_Dyn_1M_30Hz` | **21.80 ± 0.11%** (`29.9 Hz`) | 29.71 ± 1.17% (`59.3 Hz`) | 100.69 ± 9.00% | **2.75 ms** | **336.6** / 453.6 |
| `D6_KITTI_07` (64ch) | **4.79 ± 0.43%** (`9.6 Hz`) | 15.87 ± 0.53% (`59.9 Hz`) | 24.22 ± 0.52% | **1.82 ms** | **189.4** / 214.7 |

**Interpretation & caveats:** Controlled rendering comparison is **Fixed 60 Hz vs RViz2 60 Hz** (`1.25×–3.39×` lower CPU, `−95 to −120 MiB` RSS at 1M pts). Event-driven CPU savings (`4.6×–15.2×`) additionally reflect skipping redundant repaints when data is unchanged. External Xlib visual freshness (`>41 Hz` capture, separate run) verified **`100/100` transitions (`10.0 Hz`)** on all three targets at 100K@10 Hz. Results come from one NVIDIA X11 system; RViz2 internal FPS, latency, and per-process OpenGL VRAM are not measurable black-box; `bamboviz` ships a smaller feature set than RViz2. Full methodology, stress tests (`S1–S2`), camera motion (`D7–D8`), invalid-run logs, and reproduction scripts are in [`docs/performance.md`](docs/performance.md).

## Supported Platforms

| Platform | Display Server | GPU Backend | Status |
|---|---|---|---|
| Ubuntu 24.04 (`x86_64`) | X11 | Vulkan (NVIDIA RTX 5070) | Tested |
| Ubuntu 24.04 (`x86_64`) | Wayland | Vulkan | Untested |
| AMD / Intel Linux GPUs | X11 / Wayland | Vulkan | Untested |
| macOS / Windows | Native | Metal / D3D12 | Untested |

## Documentation

Full index: [`docs/README.md`](docs/README.md)

- **Users:** [Installation](docs/installation.md) · [Getting Started](docs/getting-started.md) · [User Guide](docs/user-guide.md) · [Troubleshooting](docs/troubleshooting.md)
- **Developers:** [Architecture](docs/architecture.md) · [Rendering](docs/rendering.md) · [ROS 2 Integration](docs/ros2-integration.md) · [Roadmap](docs/roadmap.md)
- **BamboUI Developers:** [Integration](docs/bamboui/integration.md) · [ExternalDawnSurface](docs/bamboui/external-dawn-surface.md) · [Known Limitations](docs/bamboui/known-limitations.md)
- **Researchers:** [Performance & Benchmarks](docs/performance.md)
- **Development Records:** [Repository Audit](docs/development/repository-audit.md) · [Project Status](docs/development/PROJECT_STATUS.md) · [Research Logs](docs/development/research/)

## Roadmap (Summary)

- **Available:** WebGPU `PointCloud2` viewer, Direct/Generic dual-path, `tf2` transforms, color modes/colormaps, UI scaling, event-driven rendering, standalone `ExternalDawnSurface` example.
- **Planned:** `LaserScan`, `Odometry`, `Path`, `Pose`/`PoseArray`, `Marker`/`MarkerArray`, `TF Tree`, `URDF`, 2D camera/occupancy views, `rosbag2`/`MCAP` timeline playback, and topic plotting.

See [`docs/roadmap.md`](docs/roadmap.md) for details.

## Contributing

Contributions are welcome! Please read [`CONTRIBUTING.md`](CONTRIBUTING.md) (including our clean-room policy and architecture boundaries).

## Acknowledgements

- [BamboUI](https://github.com/Scrakk-Team/bamboui) (Apache-2.0)
- [Dawn](https://github.com/google/dawn) (WebGPU implementation)
- [ROS 2](https://docs.ros.org/) (`rclcpp`, `sensor_msgs`, `tf2`)
- [Eigen](https://eigen.tuxfamily.org/)
- See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for complete notices.

## License

A root license has **not yet been finalized** by the repository owner. **Apache License 2.0** is proposed and staged in [`LICENSE.PROPOSED`](LICENSE.PROPOSED) pending confirmation (see [`docs/development/license-audit.md`](docs/development/license-audit.md)). Third-party components remain under their respective licenses documented in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
