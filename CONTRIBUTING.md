# Contributing to bamboviz

Thank you for your interest in contributing to `bamboviz`. Because the project is in early development, we keep contribution guidelines lightweight and focused on correctness, reproducibility, and clean architecture boundaries.

## Clean-Room Policy
- **Never** view, copy, or port internal source code from RViz2.
- Public user documentation, ROS 2 message specifications, and black-box benchmarking against installed binaries are welcome.
- Respect all third-party licenses documented in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

## Development Environment
- Ubuntu 24.04 LTS (`x86_64`)
- GCC 13+ (C++20), CMake >= 3.22
- Vulkan-capable GPU (for rendering tests and benchmarks)
- Optional: ROS 2 Jazzy (`rclcpp`, `sensor_msgs`, `tf2`, `tf2_ros`, `tf2_eigen`)

## Build & Test
```bash
# 1. Bootstrap pinned BamboUI + Dawn + patches
./scripts/bootstrap.sh

# 2. Build (choose one)
./scripts/build.sh --release          # Standalone + GUI (no ROS 2 required)
./scripts/build.sh --release --ros2   # Full build with ROS 2 Jazzy

# 3. Run automated tests
ctest --test-dir build --output-on-failure -V
```

## Architecture Boundaries
- `bamboviz_render` and `bamboviz_ui_theme` must remain **free of BamboUI and ROS 2 dependencies**.
- ROS 2 message types belong only inside `bamboviz_ros2` (`src/ros2/`, `include/bamboviz/ros2/`).
- BamboUI integration code belongs in `src/app/bamboui_main.cpp` and minimal patches under `patches/bamboui/`.
- Do **not** hardcode user-specific paths, dataset paths, or `file://` links anywhere in code, scripts, or docs.

## Coding Standards
- Modern C++20, RAII ownership, explicit lifetime boundaries.
- Code identifiers and technical comments in English.
- Zero compiler warnings in `bamboviz_render` (`-Wall -Wextra -Wpedantic`).
- Document non-obvious concurrency or GPU resource-lifetime invariants.

## Pull Request Guidelines
1. Keep PRs focused on a single logical change.
2. Add or update unit/integration tests when changing rendering, parsing, TF, or concurrency logic.
3. Run `ctest --test-dir build --output-on-failure -V` and report your OS, GPU, driver, and ROS 2 version.
4. Preserve historical benchmark data under `results/`; write new benchmark runs to a new output directory.
5. Never submit unverified performance claims or omit unfavorable results.

## Reporting Bugs & Reproducing Benchmarks
- Use the templates in `.github/ISSUE_TEMPLATE/` for bugs, feature requests, performance issues, and build problems.
- Benchmark reproduction instructions live in [`docs/performance.md`](docs/performance.md).
