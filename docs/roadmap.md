# Roadmap

Feature status reflects only what is verified in this repository. No speculative release dates are listed.

## Available
- Framework-agnostic C++20 + Dawn/Vulkan `bamboviz_render` core (`Depth32Float`, `PointList`, `InstancedQuad`, compute shader validation, `TimestampQuery`)
- BamboUI desktop application with shared `WGPUDevice` / `WGPUQueue` / `WGPUCommandEncoder` (`ExternalDawnSurface`)
- Standalone ROS 2-free `examples/minimal_dawn_surface/` demo and modular `patches/bamboui/`
- Reproducible `scripts/bootstrap.sh` and `scripts/build.sh`
- Global DPI-aware UI scaling (`Auto`, `100%`–`250%`, `Ctrl +/-/0`), collapsible resizable sidebar, live telemetry
- Working mouse (orbit, pan, zoom, sidebar resize) and keyboard camera/view controls (`WASD`, `Q/E`, Arrow keys, `R`, `G`, `X`, `Space`)
- Optional ROS 2 Jazzy integration (`bamboviz_ros2`): topic browser, QoS presets & incompatibility detection, `PointCloud2` Direct/Generic dual-path
- 7 color modes, 4 colormaps, invert, and auto/manual ranges with zero GPU re-upload
- `tf2_ros` transform policies (`ExactTimestamp`, `BoundedWait`, `LatestFallback`, `RejectInvalid`), atomic `ActiveCloudState` commits, epoch fencing
- Default event-driven ROS 2 rendering (`--event-driven` / `--fixed-rate`), verified fixed-grid 60 Hz pacing (`59.3–59.9 Hz`), separated `gpu_committed` / `unique_encoded` / `unique_submitted` / `gpu_completed` counters, and `9/9` wake-up validation
- Validity-gated Phase 3.7 benchmarks (`D0–D8` `125/125` valid, `n=5×30 s`), external `Xlib` visual freshness (`100/100` at 10 Hz), and 4 × 30-min (`7,231.77 s`) stability soak (`4/4 PASS`, `validation_errors=0`)
- Real 64-channel KITTI Odometry sequence playback (`bamboviz_kitti_publisher`)

## In Development / Verification
- Automatic `DeviceLost` recovery using `ExternalDawnContext::device_generation`
- Live GPU `TimestampQuery` readout inside the sidebar Performance panel
- Wayland and AMD/Intel Vulkan driver verification
- FastDDS large-SHM XML configuration documentation for 1M+ `PointCloud2`
- Final license confirmation (`LICENSE.PROPOSED` → `LICENSE`) by repository owner

## Planned
- **3D Displays:** `LaserScan`, `Odometry`, `Path`, `Pose`, `PoseArray`, `Marker`, `MarkerArray`, `TF Tree`, `Camera Frustum`, `URDF` robot model
- **Camera & Interaction:** First-person and top-down camera modes, GPU object selection / picking
- **2D Visualization:** Camera `Image` / `CompressedImage`, `OccupancyGrid`, IMU graph, real-time topic plot & monitor
- **Recorded Data:** `rosbag2` / `MCAP` playback engine (Play/Pause/Stop, speed, timeline seek, frame step, multi-sensor synchronization)
- **Research Extensions:** Camera–LiDAR projection, interactive extrinsic calibration, SLAM trajectory vs. ground-truth comparison, point-cloud map accumulation
