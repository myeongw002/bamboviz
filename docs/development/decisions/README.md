# Architecture Decisions Index

Key architectural decisions recorded during `bamboviz` development:

- **Shared Dawn Device (`ExternalDawnSurface`):** Chosen over built-in `Scene3D`, `NativeSurface` pixels/commands, and separate-device `SharedTexture` to obtain `Depth32Float`, compute shaders, zero CPU readback, and zero extra GPU submissions. Full matrix: [`../research/04_architecture_decisions.md`](../research/04_architecture_decisions.md) and [`../../bamboui/external-dawn-surface.md`](../../bamboui/external-dawn-surface.md).
- **Default Upload Strategy (`SyncStagingDoubleBuffer`):** Chosen over `PersistentWriteBuffer` (3.3–3.5× slower), `SyncStagingTripleBuffer` (+30.5–61.0 MiB), and `AsyncStaging*` (comparable speed under 2 in-flight fence, more complex lifetime). Details: [`../research/18_gpu_buffer_validation.md`](../research/18_gpu_buffer_validation.md).
- **Atomic `ActiveCloudState` & Epoch Separation:** Prevents Cloud A + Transform B mismatch on upload failure and prevents `set_fixed_frame()` from killing active subscriptions. Details: [`../research/15_correctness_audit.md`](../research/15_correctness_audit.md).
- **Event-Driven ROS 2 Rendering (Default):** Replaced fixed 60 Hz ROS 2 polling with atomic `wake_main_loop()`, cutting static/100K/KITTI CPU below RViz2 while preserving 100% snapshot submission. Fixed-rate mode remains available via `--fixed-rate`.
- **Self-Contained Modular Patches & Bootstrap:** Replaced single patch + loose header copy with 4 ordered patches under [`../../../patches/bamboui/`](../../../patches/bamboui/README.md) and idempotent `scripts/bootstrap.sh`.
