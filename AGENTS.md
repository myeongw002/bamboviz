# AGENTS.md — bamboviz Development Guidelines

## 1. Project Goal
**bamboviz** is a clean-room, high-performance ROS2 3D/2D visualization tool built with **C++20**, **BamboUI**, and **WebGPU (Dawn / Vulkan)**.

Current scope: **Phase 0–2 (Foundation & Benchmark) → Phase 2.5 (UI Scaling & Benchmark Audit) → Phase 3 (ROS2 Jazzy PointCloud2, TF2 & RViz2 Comparison)**. Phase 4+ covers additional 3D/2D displays and `rosbag2`/`MCAP` playback.

## 2. Clean-Room Implementation Rules
- **NEVER** inspect, read, copy, or port RViz2 internal source code.
- Derive functional requirements only from RViz2 public user docs and black-box behavior.
- BamboUI, Dawn, and ROS2 public APIs and source code **may** be inspected.
- Verify and respect open-source licenses:
  - BamboUI: Apache-2.0 (`565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7`)
  - Dawn (Google): BSD-3-Clause (`5d740418dea3c204d82fc369305bd5f8c76f1d49`)
  - GLFW 3.4: zlib/libpng
  - Eigen3: MPL2
  - FreeType 2.13.3: FTL/GPLv2
  - HarfBuzz 8.5.0: Old MIT
- Eliminate Qt and OGRE dependencies completely.

## 3. Coding Conventions
- **Language**: C++20 (`CMAKE_CXX_STANDARD 20`, extensions off).
- **Identifiers & Code Comments**: English only.
- **Reports & Documentation**: Korean (technical terms/identifiers in English/backticks).
- **Resource Management**: Strict RAII, clear ownership, no raw owning pointers.
- **Performance**: Avoid unnecessary dynamic allocations and copies in hot paths; reuse GPU buffers and textures; never re-upload point clouds on camera movement; keep `bamboviz_render` completely free of BamboUI and ROS2 dependencies.
- **Patching External Libraries**: Keep upstream BamboUI modifications strictly minimal, export to `patches/`, and document every line changed and why.
- **Honesty & Verification**: Never claim unverified features work; never fabricate benchmarks; clearly distinguish CPU software rendering vs Hardware GPU; record failed attempts.

## 4. Architecture Constraints
- `bamboviz_render` depends **only** on Dawn (`webgpu_cpp.h`), Eigen3, and the C++20 standard library.
- `bamboviz_ui_theme` has zero BamboUI and zero ROS2 dependencies.
- `bamboviz_ros2` is gated by `BAMBOVIZ_ENABLE_ROS2` so standalone rendering builds cleanly without ROS2.
- Both `bamboviz_standalone` (Dawn standalone / headless / benchmark) and `bamboviz_app` (BamboUI + shared Dawn device) link the exact same `bamboviz_render`.
- ROS2 coordinate convention: Right-handed **Z-up** (`X`=forward/red, `Y`=left/green, `Z`=up/blue).
- WebGPU clip-space depth range: `[0, 1]`.

## 5. Build, Test, and Benchmark Commands
```bash
# Configure & build BamboUI (pinned commit with Dawn prebuilt)
cmake -S third_party/bamboui -B third_party/bamboui/build -DCMAKE_BUILD_TYPE=Release -DBAMBOO_WAYLAND=OFF
cmake --build third_party/bamboui/build -j$(nproc) --target bamboo

# Configure & build bamboviz (with ROS2 Jazzy)
source /opt/ros/jazzy/setup.bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBAMBOVIZ_ENABLE_ROS2=ON
cmake --build build -j$(nproc)

# Run tests
ctest --test-dir build --output-on-failure

# Run Phase 2 / 2.5 / 3 benchmarks & plots
./build/bamboviz_bench --output-dir results
python3 scripts/plot_benchmarks.py --input-dir results --output-dir results/plots
bash scripts/run_phase3_and_rviz2.sh all
python3 scripts/plot_phase25_and_3.py
```

## 6. Key Files
- `PROJECT_STATUS.md` — Always keep updated across phases.
- `patches/bamboui_custom_dawn_surface.patch` — Minimal patch over BamboUI `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7`.
- `docs/01_environment.md` through `docs/14_rviz2_comparison.md` — Phase deliverables.
