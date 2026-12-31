# Documentation Index

Choose a section below based on what you want to do with `bamboviz`.

## For Users
- [Installation](installation.md) — system requirements, bootstrap, build flags
- [Getting Started](getting-started.md) — first synthetic demo and first ROS 2 topic
- [User Guide](user-guide.md) — camera controls, keyboard shortcuts, color modes, QoS, TF policies, UI scaling
- [Troubleshooting](troubleshooting.md) — common build, GPU, DDS, and input issues

## For Developers
- [Architecture](architecture.md) — modules, threading, atomic GPU commits, event-driven wake-up, shutdown
- [Rendering](rendering.md) — WebGPU/Dawn pipeline, `PointList` vs `InstancedQuad`, buffer strategies, shaders
- [ROS 2 Integration](ros2-integration.md) — `Ros2Bridge`, Direct/Generic `PointCloud2` paths, `tf2_ros`, accounting
- [Roadmap](roadmap.md) — available, in-development, and planned features
- [Contributing](../CONTRIBUTING.md) — clean-room rules, coding standards, PR guidelines

## For BamboUI Developers
- [BamboUI Integration Guide](bamboui/integration.md) — why BamboUI, separation of concerns, input & scaling hooks
- [`ExternalDawnSurface` Design](bamboui/external-dawn-surface.md) — API, resource ownership, thread safety, upstream discussion
- [Known Limitations](bamboui/known-limitations.md) — platform coverage, ABI coupling, secondary-button workaround
- [Minimal Standalone Example](../examples/minimal_dawn_surface/README.md) — ROS 2-free rotating cube demo
- [Patch Inventory](../patches/bamboui/README.md) — 4 ordered patches against commit `565f68d6`

## For Researchers & Benchmarking
- [Performance & Benchmarks](performance.md) — methodology, controlled Event-driven vs Fixed-rate vs RViz2 results, limitations, reproduction commands
- Historical raw datasets under [`results/`](../results/)

## Internal Development Records
These records preserve the project's engineering history, audits, earlier bugs, and experiment logs separately from public user docs.
- [Project Status](development/PROJECT_STATUS.md) — current status and handoff summary
- [Repository Audit](development/repository-audit.md) — pre-open-source audit findings
- [License Audit](development/license-audit.md) — third-party audit and Apache-2.0 proposal
- [Architecture Decisions](development/decisions/README.md) — ADR index
- [Research Logs (`01`–`27`)](development/research/) — chronological phase reports (Korean)
- [BamboUI Outreach Drafts](development/outreach/project-introduction.md) — unpublished drafts
