# Third-Party Notices

> **Independent Project Disclaimer:** `bamboviz` is an independent project and is not officially affiliated with or endorsed by the BamboUI or ROS 2 projects.

This file lists the major direct and transitive open-source dependencies used when building `bamboviz` from source. None of these third-party source trees are vendored inside this repository; they are fetched or linked from upstream or system packages during `./scripts/bootstrap.sh` and CMake configuration.

| Dependency | Version / Commit | Source | License (SPDX) | License File Verified | Modification Status |
|---|---|---|---|---|---|
| **BamboUI** | `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` | https://github.com/Scrakk-Team/bamboui | `Apache-2.0` | `third_party/bamboui/LICENSE` | Modified via local patches in `patches/bamboui/` (original Apache-2.0 headers preserved) |
| **Dawn (WebGPU)** | `5d740418dea3c204d82fc369305bd5f8c76f1d49` | https://github.com/google/dawn | `BSD-3-Clause` (upstream Dawn; prebuilt tarball does not ship a standalone `LICENSE` file in `third_party/dawn/` — verify before binary redistribution) | Upstream repository | Unmodified (fetched by BamboUI CMake) |
| **Eigen3** | `3.4.0-4build0.1` | http://eigen.tuxfamily.org | `MPL-2.0` | `/usr/share/doc/libeigen3-dev/copyright` | Unmodified (system package) |
| **ROS 2 Jazzy (`rclcpp`)** | `28.1.22` (optional) | https://github.com/ros2/rclcpp | `Apache-2.0` | `/usr/share/doc/ros-jazzy-rclcpp/copyright` | Unmodified (optional system package) |
| **ROS 2 Jazzy (`tf2`)** | `0.36.22` (optional) | https://github.com/ros2/geometry2 | `BSD-3-Clause` (check `/usr/share/doc/ros-jazzy-tf2/copyright` before redistribution) | System package | Unmodified (optional system package) |
| **GLFW** | Bundled via BamboUI (`bamboo_glfw-src`) | https://github.com/glfw/glfw | `Zlib` | `build/_deps/bamboo_glfw-src/LICENSE.md` | Unmodified |
| **FreeType 2** | Bundled via BamboUI (`bamboo_freetype-src`) | https://freetype.org | `FTL OR GPL-2.0-or-later` | `build/_deps/bamboo_freetype-src/LICENSE.TXT` | Unmodified |
| **HarfBuzz** | `8.5.0` (via BamboUI CMake) | https://github.com/harfbuzz/harfbuzz | `MIT` ("Old MIT") | `build/_deps/bamboo_harfbuzz-src/COPYING` | Unmodified |
| **ICU** | `74.2-1ubuntu3.3` | https://github.com/unicode-org/icu | `Unicode-3.0` | `/usr/share/doc/libicu-dev/copyright` | Unmodified (system package) |
| **libvterm** | Vendored by BamboUI | https://github.com/neovim/libvterm | `MIT` | `third_party/libvterm/LICENSE` | Unmodified |
| **nanosvg** | Vendored by BamboUI | https://github.com/memononen/nanosvg | `Zlib` | `third_party/nanosvg/LICENSE.txt` | Unmodified |
| **stb (`stb_image`)** | `v2.30` (vendored by BamboUI) | https://github.com/nothings/stb | `Unlicense OR MIT` | `third_party/stb/stb_image.h` header | Unmodified |
| **Lilex Font** | Bundled by BamboUI | https://github.com/mishamyrt/Lilex | `OFL-1.1` | `assets/fonts/Lilex-OFL.txt` | Unmodified |
| **Obel Mono Font** | Bundled by BamboUI | https://typographic.systems | `OFL-1.1` | `assets/fonts/ObelMono-OFL.txt` | Unmodified |
| **Inter Font** | Bundled by BamboUI | https://github.com/rsms/inter | Not bundled as separate license text in `assets/fonts/` — verify `OFL-1.1` text from upstream before binary redistribution | Verify upstream | Unmodified |

## Redistribution Notes
- **Apache-2.0 modified files:** Patches under `patches/bamboui/` carry prominent modification notices and retain BamboUI's original Apache-2.0 copyright headers (`ExternalDawnSurface.hpp`).
- **Binary redistribution:** If distributing compiled binaries bundling `libbamboo.so`, Dawn, FreeType, and embedded fonts, include the full license texts for Apache-2.0, BSD-3-Clause (Dawn), FTL, Zlib, MIT, and SIL OFL 1.1 (including Inter).
- **Datasets:** KITTI Odometry benchmark data is **not** redistributed in this repository; screenshots under `results/phase_3_5/kitti/` and `assets/screenshots/kitti-lidar.png` illustrate live playback on user-supplied data. The README animated demo preview uses exclusively **synthetic** procedurally generated point clouds.
