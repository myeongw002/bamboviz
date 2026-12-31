# Repository Audit (`bamboviz` at `72b3591`)

Date: 2026-12-31  
Scope: Recursive audit of tracked files, dependencies, patches, scripts, documentation, licensing, and external-contributor readiness prior to open-source preparation.

## Summary Counts
- Tracked files: **248**
- Largest tracked files: PNG screenshots under `results/` (`300 KB` – `5.5 MB` each; no raw datasets or compiled binaries tracked)
- Hardcoded user/machine paths outside `results/`: **18 hits** across code, scripts, and docs
- `file://` absolute links inside repo docs: **10 hits** (`docs/13_ros2_benchmark.md`, `docs/14_rviz2_comparison.md`)
- BamboUI base commit: `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` (matches upstream `origin/HEAD` at audit time)
- Dawn release tag: `5d740418dea3c204d82fc369305bd5f8c76f1d49`

## Findings by Severity

### Critical (blocks external users from building or using the app)
| ID | Area | Finding | Resolution Plan |
|---|---|---|---|
| **C-01** | Reproducible Build | `third_party/bamboui/` is in `.gitignore`, while `scripts/setup_bamboui.sh` only applies `patches/bamboui_custom_dawn_surface.patch`. That patch **omits the untracked header `patches/ExternalDawnSurface.hpp`**, so a fresh clone fails to compile without manual copying. | Split into self-contained `patches/bamboui/0001..0005*.patch` (including `ExternalDawnSurface.hpp`), implement idempotent `scripts/bootstrap.sh` and `scripts/build.sh`, verify on a fresh clone. |
| **C-02** | Input Handling | Left-click Orbit rotation, sidebar edge resize, and `Ctrl +/-/0` shortcuts do **not** fire because `viewport` and `handle` lack `.focusable(true)` (required by BamboUI's `surface_ancestor()` dispatch). Right/middle-click Pan also fails because BamboUI only invokes `on_pointer_move` when `m_pressed` (left button) is true. | Add `.key("viewport").focusable(true)` and `.key("sidebar-handle").focusable(true)`, handle `pan_down` in both `on_pointer_move` and `on_hover_move`, and register global shortcuts via `Ui::add_global_key_handler()` (adding `W/A/S/D/Q/E/Arrows/R/G/X/Space` camera & view controls). |
| **C-03** | Hardcoded Paths | `/home/myungw00/` and `/media/myungw00/256GB_SSD/kitti` are hardcoded in `benchmarks/kitti_sequence_publisher.cpp`, `scripts/*.sh`, `scripts/*.py`, and docs. | Replace with script-relative `BAMBOVIZ_ROOT`, `KITTI_ROOT`, `BAMBOVIZ_RESULTS_DIR`, and CLI flags. |

### High (correctness, reproducibility, or licensing)
| ID | Area | Finding | Resolution Plan |
|---|---|---|---|
| **H-01** | Performance | ROS2 mode enables `animated = true` unconditionally at `60 Hz`, causing ~`11.7%` constant CPU baseline even when no new message arrives (causing RViz2 to beat `bamboviz` on `Static_1M_Once`, `100K@10Hz`, and `KITTI 123K`). | Implement Event-driven rendering as default (`--event-driven`), using a race-free `ExternalDawnSurface::wake_main_loop()` atomic flag + `glfwPostEmptyEvent()`. Keep `--fixed-rate` for A/B benchmarking. |
| **H-02** | Accounting | `unique_ros_rendered` increments at GPU commit time instead of tracking actual render submission; `snap_replaced_count`, `epoch_discarded_count`, and `parse_completed_count` are not logged together in `--stats-log`. | Separate `gpu_committed_count` and `unique_submitted_count`, expose full stage counters in `--stats-log`, and add an automated conservation test in `tests/test_correctness_audit.cpp`. |
| **H-03** | Licensing | No root `LICENSE` file or `THIRD_PARTY_NOTICES.md` exists. BamboUI is Apache-2.0, Dawn is BSD-3-Clause, Eigen is MPL-2.0; bundled fonts (`Inter`, `Lilex`, `ObelMono`) and deps (`GLFW`, `FreeType`, `HarfBuzz`, `libvterm`, `nanosvg`, `stb`) require attribution. | Perform actual license audit, write `THIRD_PARTY_NOTICES.md` and `docs/development/license-audit.md`, and stage `LICENSE.PROPOSED` (Apache-2.0) pending explicit owner confirmation. |
| **H-04** | Absolute Links | `docs/13_ros2_benchmark.md` and `docs/14_rviz2_comparison.md` contain `file:///home/myungw00/...` links. | Convert to repository-relative links after moving research docs into `docs/development/research/`. |
| **H-05** | Shutdown Stability | `bamboviz_kitti_publisher` throws `rclcpp::exceptions::RCLError` (`guard condition context invalid`) on `SIGTERM`. `bamboviz_app --max-runtime` did not fire in completely idle static scenes because it ran only inside the render callback. | Guard ROS2 publisher calls on `rclcpp::ok()` + catch `RCLError` on shutdown; add lightweight watchdog thread in `bamboviz_app` only when `--max-runtime` or `--stats-log` is enabled. |
| **H-06** | Long-term Stability | Prior soak completed 180 s on `dynamic_1m_10hz` and `kitti_seq07` only (`idle` 45 s, `static_1m` 0 s); 30-min (1800 s) soak remains unverified. | Run 30-min soak suite after Event-driven fix and report exact completed durations honestly. |

### Medium (discoverability, structure, and maintenance)
| ID | Area | Finding | Resolution Plan |
|---|---|---|---|
| **M-01** | Public Entry Point | Root `README.md` is Korean-only and formatted as a phase-by-phase engineering log. | Replace with concise, accurate English `README.md` + `README.ko.md` with curated screenshots and synthetic demo preview. |
| **M-02** | Doc Separation | Internal research logs (`docs/01`–`23`) and `PROJECT_STATUS.md` live alongside user documentation. | Move `01`–`23` to `docs/development/research/` and `PROJECT_STATUS.md` to `docs/development/PROJECT_STATUS.md` using `git mv`, and create audience-focused public docs under `docs/`. |
| **M-03** | BamboUI Showcase | No ROS2-free standalone example exists to let BamboUI developers review `ExternalDawnSurface`. | Add `examples/minimal_dawn_surface/` (shared Dawn device, depth-tested rotating cube, orbit camera, FPS, adapter info) and `docs/bamboui/external-dawn-surface.md`. |
| **M-04** | Repo Hygiene | Missing `CONTRIBUTING.md`, `CHANGELOG.md`, GitHub issue/PR templates, and CI workflow. | Add concise open-source contribution files, templates, and CPU-only / link-check / patch-check GitHub Actions workflow. |
| **M-05** | Screenshot Artifacts | `results/phase_3_5/ui/1280x720_100.png` and `native_auto.png` captured underlying browser windows due to X11 backing-store artifacts. | Capture clean root-cropped screenshots into `assets/screenshots/` and preserve historical `results/` unchanged. |

### Low (presentation and polish)
| ID | Area | Finding | Resolution Plan |
|---|---|---|---|
| **L-01** | Visual Polish | No animated demo preview or curated screenshot selection. | Generate lightweight synthetic-data `assets/demo/bamboviz-demo.webp` + `demo-thumbnail.png` (using Pillow; note `ffmpeg` unavailable). |
| **L-02** | Outreach Drafts | No English technical discussion / upstream proposal drafts for BamboUI maintainers. | Prepare drafts under `docs/development/outreach/` (not posted externally). |
