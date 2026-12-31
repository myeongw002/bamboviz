# ROS 2 Integration

When built with `-DBAMBOVIZ_ENABLE_ROS2=ON` (`./scripts/build.sh --release --ros2`), `bamboviz_ros2` adds real-time `sensor_msgs/msg/PointCloud2` ingestion, topic discovery, QoS matching, and `tf2_ros` transforms while keeping `bamboviz_render` completely ROS 2-free.

## 1. `PointCloud2` Dual-Path Pipeline

### Direct Path (Zero CPU Repacking)
Used when `msg.is_bigendian == false`, `height == 1`, `row_step == width * point_step`, `point_step` is a multiple of 4, and `x`, `y`, `z` are 4-byte-aligned `FLOAT32` fields.
- Retains `PointCloud2::ConstSharedPtr` directly with no intermediate vector or PCL conversion.
- Extracts byte offsets for optional `intensity`, `reflectivity`, `rgb`/`rgba`, and `ring` fields.
- Note: copying into GPU staging memory still occurs during upload—Direct Path eliminates *CPU layout repacking*, not PCIe transfer.

### Generic Path (Fallback Reference)
Used for organized padded clouds, `FLOAT64` fields, big-endian messages, arbitrary field ordering, or non-4-byte-aligned strides.
- Validates bounds, detects integer overflow, rejects missing `x/y/z`, invalid datatypes, or truncated buffers without crashing.
- Filters `NaN`/`Inf` coordinates and repacks valid points into a compact 16-byte layout on the worker thread.

Tested by `test_pointcloud2_parser` (20/20 cases).

## 2. QoS Presets & FastDDS Note
- Supported presets: `Auto` (matches publisher), `SensorData`, `ReliableVolatile`, `ReliableTransientLocal`, `BestEffortVolatile`.
- Incompatibility (e.g., BestEffort publisher vs Reliable subscriber) is detected and shown in the sidebar.
- **FastDDS Default SHM Limit:** On Ubuntu 24.04 / ROS 2 Jazzy (`rmw_fastrtps_cpp`), default `/dev/shm/fastrtps_*` segments are `537 KB`. Large `PointCloud2` messages (e.g., `16 MB` for 1M XYZI) fall back to UDPv4 fragmentation (`net.core.rmem_max = 4 MiB`), where `BestEffort` drops 20–47% locally while `Reliable` delivers 100% (at ~16 MiB RSS per history depth slot).

## 3. `tf2_ros` Transform Policies
`tf2_ros::Buffer` runs with `setUsingDedicatedThread(true)` so `BoundedWait` operates strictly on the worker thread and never blocks the GUI.

| Policy | CLI Flag | Behavior |
|---|---|---|
| `ExactTimestamp` (default) | `--tf-policy exact` | Looks up TF at `msg.header.stamp`. Rejects on failure; keeps last valid cloud and shows `STALE` status. |
| `BoundedWait` | `--tf-policy wait` | Waits up to `wait_ms` on the worker thread for delayed TF before rejecting. |
| `LatestFallback` | `--tf-policy fallback` | Explicit opt-in: uses latest TF when exact lookup fails and displays amber `FALLBACK (Latest TF)` warning. |
| `RejectInvalid` | `--tf-policy reject` | Strict reject of any missing/invalid/extrapolated transform. |

**Invariant:** An invalid TF lookup (`tf_ok == false`) **never** emits an identity matrix and **never** enters the render queue.

## 4. Exact Pipeline Accounting
`Ros2Bridge` and `bamboviz_app` track every message stage separately:
- `received_count` → `raw_replaced` + `invalid_count` + `tf_rejected` + `epoch_discarded` + `snap_replaced` + `upload_skipped` + `alloc_failures` + `unique_submitted` (+ at most 2 in-flight slots).
- `gpu_committed` tracks successful atomic GPU swaps; `unique_submitted` tracks distinct `upload_generation` values actually drawn via `renderer.render()`.
- Verified automatically in `test_correctness_audit` Part 4 (`rx=60 == rhs=60, inflight=0`).
