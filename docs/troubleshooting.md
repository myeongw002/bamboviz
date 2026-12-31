# Troubleshooting

## Build & Bootstrap Issues

### `Dawn not found` or `libbamboo.so not found`
Run the bootstrap script before building:
```bash
./scripts/bootstrap.sh
./scripts/build.sh --release
```

### Missing system development packages (`eigen3`, `vulkan`, `freetype2`, `x11`)
On Ubuntu 24.04:
```bash
sudo apt update && sudo apt install -y \
  build-essential cmake git pkg-config \
  libeigen3-dev libvulkan-dev libfreetype-dev libicu-dev \
  libx11-dev libxrandr-dev libxi-dev libxcursor-dev libxinerama-dev \
  libglib2.0-dev
```

### BamboUI patch conflict
Ensure `third_party/bamboui` is on pinned commit `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` with no conflicting edits:
```bash
git -C third_party/bamboui status
```

## Runtime & Graphics Issues

### Software renderer or missing Vulkan device
Verify your Vulkan driver works (`vulkaninfo --summary`). `bamboviz` prints the active adapter on frame 1 (e.g., `Adapter: NVIDIA GeForce RTX 5070 (Vulkan)`).

### Window appears oversized or double-scaled
Pass explicit dimensions (disables `GLFW_SCALE_TO_MONITOR`):
```bash
./build/bamboviz_app --width 1280 --height 720 --ui-scale 1.0
```
Or adjust UI scale live with `Ctrl +`, `Ctrl -`, `Ctrl 0`.

## ROS 2 & TF Issues

### Topic exists but no points appear
1. Check the sidebar for **`INCOMPATIBLE: Publisher is BestEffort, Sub is Reliable`**. Switch `--qos auto` or `--qos best_effort`.
2. Check **TF Status**. Under default `ExactTimestamp`, messages without a valid transform to `--fixed-frame` are rejected (no arbitrary identity fallback). Verify your TF tree or switch to `--fixed-frame <sensor_frame>` / `--tf-policy fallback`.

### Packet drops or timeouts on large `PointCloud2` (`1M–5M` points)
- FastDDS defaults to `537 KB` SHM segments on Ubuntu 24.04, causing 16 MB–80 MB clouds to fall back to UDPv4 fragmentation. Pass `--qos reliable` for lossless local delivery, or configure a larger FastDDS SHM XML profile in your shell environment.
- With `--once` (`TransientLocal`) publishers, always subscribe with `--qos transient` (not `--qos reliable`, which is `Volatile` and can miss the single latched message during DDS matching).
- Single **80 MB (`5M`-point) latched** messages over default FastDDS UDP can occasionally experience delivery timeouts (>20 s) or micro-bursts. `bamboviz` absorbs bursts via its Latest-Frame slot (`snap_replaced`) without crashing or leaking memory.

### `bamboviz_kitti_publisher`: `Missing dataset path`
Set `KITTI_ROOT` or pass `--kitti-root /path/to/kitti`.

### Screenshots of static X11 windows show stale pixels
X11 `import -window <id>` can read stale compositor backing-store pixels when a window is idle. Use `import -window root -crop WxH+X+Y +repage` after raising the window.
