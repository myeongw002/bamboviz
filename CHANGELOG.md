# Changelog

All notable changes to `bamboviz` are documented here. The project is in early development (`0.x`) and APIs may change.

## Unreleased (Phase 3.6 — Open-Source Preparation)
### Added
- Standalone ROS 2-free `examples/minimal_dawn_surface/` rotating-cube demo.
- Reproducible `scripts/bootstrap.sh` and `scripts/build.sh` with pinned commits and idempotent patch application.
- Modular BamboUI patches under `patches/bamboui/` (4 ordered patches, including `ExternalDawnSurface.hpp` and `wake_main_loop()`).
- Event-driven ROS 2 rendering mode (`--event-driven` default, `--fixed-rate` opt-in).
- Separated `gpu_committed` vs `unique_submitted` counters and automated accounting conservation test (`test_correctness_audit` Part 4).
- Keyboard camera & view controls (`WASD`, `Q/E`, Arrow keys, `R`, `G`, `X`, `Space`) via `Ui::add_global_key_handler()`.
- Public English (`README.md`) and Korean (`README.ko.md`) documentation, `docs/bamboui/`, `THIRD_PARTY_NOTICES.md`, `CONTRIBUTING.md`, GitHub issue/PR templates, and CPU-only CI workflow.
- Clean screenshots under `assets/screenshots/` and synthetic demo preview under `assets/demo/`.

### Fixed
- Mouse orbit drag, sidebar resize handle, and `Ctrl +/-/0` shortcuts (missing `.focusable(true)` in `bamboui_main.cpp`).
- Right/middle-click Pan drag (added `on_hover_move` handling for secondary pointer buttons).
- `bamboviz_kitti_publisher` `RCLError` on `SIGTERM` shutdown and removed hardcoded dataset path (now uses `--kitti-root` or `KITTI_ROOT`).
- Idle/static `--max-runtime` and `--stats-log` watchdog firing.
- Removed hardcoded user paths and `file://` links across scripts and research docs.

## 0.2.0 (Phase 3.5 — Correctness Audit & Fair Comparison)
- Atomic `ActiveCloudState` GPU commit (`SceneRenderer::commit_point_cloud()`) with fault-injection & readback tests.
- `TransformPolicy` (`ExactTimestamp`, `BoundedWait`, `LatestFallback`, `RejectInvalid`) and `subscription_epoch_` / `frame_epoch_` separation.
- Fixed BamboUI `ExternalDawnSurface` 60 Hz animation stall (`0.053 → 57.1 FPS`) and `WindowOptions::scale_to_monitor = false` exact viewport sizing.
- Changed default upload strategy to `SyncStagingDoubleBuffer` after fenced 5-strategy comparison (`2 in-flight` cap eliminated 655 ms stall / 1.1 GiB RSS).
- Validated real 64-channel KITTI Odometry sequences (`00, 01, 05, 07`).
- Replaced `popen("xrandr")` with `dlopen("libX11.so.6")` (`first_frame_ms`: `411.6 → 252.4 ms` ROS 2).
- Verified fair alternating RViz2 comparison (`Reliable`, `incompatible=0`), ASan/UBSan/TSan (0 own-code errors), and 180 s soak tests.

## 0.1.0 (Phase 0–3 — Initial Prototype & ROS 2 Integration)
- Independent C++20 + Dawn/Vulkan `bamboviz_render` core (`Depth32Float`, compute shader, `TimestampQuery`).
- BamboUI integration via shared `WGPUDevice` / `WGPUQueue` / `WGPUCommandEncoder`.
- Global UI scaling (`Auto` / `100%`–`250%`), dark collapsible sidebar, live performance panel.
- Optional ROS 2 Jazzy `bamboviz_ros2` bridge (`PointCloud2` Direct/Generic dual-path, 7 color modes, 4 colormaps, `tf2_ros`).
