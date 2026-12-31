# AGENTS.md — Development Rules for bamboviz

This file guides human contributors and AI coding agents working in this repository.

## 1. Clean-Room Principles
- **NEVER** view, copy, or port internal RViz2 source code.
- Only public ROS 2 message specifications, public user documentation, and black-box benchmarking against installed executables are permitted.
- BamboUI, Dawn, and ROS 2 source inspection is allowed; respect all third-party licenses in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

## 2. Architecture Constraints
- Keep `bamboviz_render` and `bamboviz_ui_theme` **free of BamboUI and ROS 2 dependencies**.
- Keep ROS 2 message types strictly inside `bamboviz_ros2` (`include/bamboviz/ros2/`, `src/ros2/`).
- Keep BamboUI modifications minimal and stored exclusively as ordered patches in [`patches/bamboui/`](patches/bamboui/README.md).
- Maintain exact `ActiveCloudState` atomic GPU commits and separate `subscription_epoch_` / `frame_epoch_` fencing.
- Never silently emit an Identity matrix when TF2 lookup fails.

## 3. File Organization & Portability
- Public user/developer docs live in `README.md`, `README.ko.md`, and `docs/`.
- Internal phase reports, audits, and historical findings live under `docs/development/`.
- **Never** commit hardcoded user paths (`/home/...`, `/media/...`), absolute file URI links, raw datasets, or build artifacts.
- Preserve all existing benchmark raw data under `results/`; write new experiments to a new subdirectory.

## 4. Build & Verification Commands
```bash
# Bootstrap pinned BamboUI + Dawn + patches
./scripts/bootstrap.sh

# Build without ROS 2
./scripts/build.sh --release

# Build with ROS 2 Jazzy
source /opt/ros/jazzy/setup.bash
./scripts/build.sh --release --ros2

# Run automated tests
ctest --test-dir build --output-on-failure -V
```

## 5. Integrity & Reporting Rules
- Never fabricate metrics, hide unfavorable results, or claim unverified features as complete.
- Never rewrite Git history, force-push, or push to upstream BamboUI.
- Keep code identifiers and technical comments in English; record major engineering state changes in [`docs/development/PROJECT_STATUS.md`](docs/development/PROJECT_STATUS.md).
- Before concluding work, verify relative Markdown links, hardcoded-path hygiene, and `ctest` pass status.
