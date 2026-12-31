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
- Default event-driven ROS 2 rendering (`--event-driven` / `--fixed-rate`) and verified message accounting conservation
- Real 64-channel KITTI Odometry sequence playback (`bamboviz_kitti_publisher`)

## In Development / Verification
- Extended 30-minute continuous soak validation across all 4 scenarios (`idle`, `static_1m`, `dynamic_1m_10hz`, `kitti_seq07`)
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
