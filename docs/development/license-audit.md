# License Audit (`bamboviz`)

Date: 2026-12-31

## 1. Own Project License Status
- Currently **no root `LICENSE` file** is committed in the repository.
- **Recommended license:** **Apache License 2.0** (compatible with BamboUI `Apache-2.0`, ROS 2 `Apache-2.0`, Dawn `BSD-3-Clause`, Eigen `MPL-2.0`, GLFW/nanosvg `Zlib`, HarfBuzz/libvterm `MIT`, and FreeType `FTL`).
- A verbatim draft is staged at [`LICENSE.PROPOSED`](../../LICENSE.PROPOSED) **pending explicit approval from the repository owner** (`myeongw002`). It has intentionally not been renamed to `LICENSE` automatically.
- Before finalizing:
  1. Confirm copyright holder name (individual vs. institution/lab).
  2. Confirm no institutional or research-grant restriction prevents Apache-2.0 publication.
  3. Rename `LICENSE.PROPOSED` → `LICENSE` once approved and add SPDX headers if desired.

## 2. Third-Party Dependency Verification
See [`THIRD_PARTY_NOTICES.md`](../../THIRD_PARTY_NOTICES.md) for the complete table of verified versions, license identifiers, source files inspected, and redistribution requirements.

### Items Requiring Verification Before Binary Redistribution
1. **Dawn (`5d740418`):** The prebuilt Ubuntu release tarball unpacked under `third_party/bamboui/third_party/dawn/` does not include a standalone `LICENSE` file; bundle upstream Dawn's `BSD-3-Clause` license text if redistributing binaries.
2. **Inter Font (`Inter-Regular.ttf`):** No `Inter-OFL.txt` was present alongside `Lilex-OFL.txt` and `ObelMono-OFL.txt` in BamboUI's `assets/fonts/`; confirm and include upstream SIL OFL 1.1 text if redistributing binaries.
3. **ROS 2 `tf2` & transitive packages:** Inspect `/usr/share/doc/ros-jazzy-*/copyright` if packaging Debian/Snap/AppImage binaries.
4. **KITTI Screenshots:** `assets/screenshots/kitti-lidar.png` and `results/phase_3_5/kitti/*.png` depict visualizations of user-supplied KITTI Odometry data. Confirm KITTI citation/non-commercial terms before broader public promotion; the animated README demo uses **synthetic data only**.
