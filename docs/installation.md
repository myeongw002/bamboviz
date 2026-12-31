# Installation

## System Requirements
- **OS:** Ubuntu 24.04 LTS (`x86_64`)
- **Compiler:** GCC 13+ (or Clang with full C++20 support)
- **Build Tools:** CMake >= 3.22, Git, `pkg-config`
- **GPU:** Vulkan-capable GPU and working driver (tested on NVIDIA GeForce RTX 5070, driver `595.99.02`)
- **Optional:** ROS 2 Jazzy (`rclcpp`, `sensor_msgs`, `tf2`, `tf2_ros`, `tf2_eigen`)

## 1. Install System Packages (Ubuntu 24.04)

```bash
sudo apt update
sudo apt install -y \
  build-essential cmake git pkg-config \
  libeigen3-dev libvulkan-dev libfreetype-dev libicu-dev \
  libx11-dev libxrandr-dev libxi-dev libxcursor-dev libxinerama-dev \
  libglib2.0-dev
```

## 2. Bootstrap BamboUI & Dawn

`scripts/bootstrap.sh` checks your environment, clones BamboUI at pinned commit `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7`, applies the 4 patches under [`patches/bamboui/`](../patches/bamboui/README.md) idempotently, fetches pinned Dawn (`5d740418`), and builds `libbamboo.so`. It never modifies system packages or GPU drivers.

```bash
./scripts/bootstrap.sh
```

> Environment overrides: `BAMBOUI_ROOT`, `BAMBOUI_REPO`.

## 3. Build `bamboviz`

### Using `scripts/build.sh`

```bash
# Release build without ROS 2 (GUI + core + benchmarks + tests + minimal example)
./scripts/build.sh --release

# Release build with ROS 2 Jazzy
source /opt/ros/jazzy/setup.bash
./scripts/build.sh --release --ros2

# Headless core only (no GUI or examples)
./scripts/build.sh --release --headless

# Clean debug build
./scripts/build.sh --debug --clean
```

### Using CMake Directly

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DBAMBOVIZ_ENABLE_ROS2=OFF \
  -DBAMBOVIZ_BUILD_GUI=ON \
  -DBAMBOVIZ_BUILD_EXAMPLES=ON \
  -DBAMBOVIZ_BUILD_TESTS=ON \
  -DBAMBOVIZ_BUILD_BENCHMARKS=ON
cmake --build build -j$(nproc)
```

## 4. Verify Installation

```bash
ctest --test-dir build --output-on-failure -V
```

- With ROS 2 OFF: runs `render_core` (hardware GPU depth, compute, resize, validation).
- With ROS 2 ON: runs `render_core`, `pointcloud2_parser`, `ros2_integration`, and `correctness_audit` (4/4).
