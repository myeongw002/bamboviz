# Short Project Introduction Draft (BamboUI Community / Discussions)

> Draft only — not posted externally.

---

**Title:** Show & Tell: `bamboviz` — an experimental ROS 2 LiDAR / PointCloud2 visualizer built with BamboUI + Dawn/WebGPU

Hi everyone!

I've been exploring whether a lightweight, independent ROS 2 visualization tool (without Qt or OGRE) can be built directly on top of **BamboUI** and WebGPU/Dawn. The result so far is **`bamboviz`**:

- **Repository:** https://github.com/myeongw002/bamboviz
- **Stack:** C++20, BamboUI (X11 + Vulkan/Dawn), custom WGSL renderer, optional ROS 2 Jazzy (`rclcpp` / `tf2`)
- **Current scope (early development, Phase 3.7 validated):** Real-time `PointCloud2` rendering (Direct/Generic dual-path), `tf2` coordinate transforms, 7 color modes / 4 colormaps, UI scaling (`Auto` / `100%`–`250%`), event-driven rendering (`1.2%` CPU idle, `9.7%` CPU at 1M@10 Hz with `5.0 ms` callback-to-submit median on RTX 5070 / Ubuntu), synthetic 1M–5M point demos (no ROS 2 needed), and real 64-channel KITTI Odometry playback.

### Why BamboUI?
BamboUI already provides a fast C++20 native UI runtime with an active Dawn `WGPUDevice` and Vulkan backend. Sharing that single GPU device let me composite a custom 3D viewport into the retained UI tree with zero CPU readback and zero extra `wgpu::Queue::Submit`.

### Minimal Standalone Example (No ROS 2)
To make it easy to review how `bamboviz` extends BamboUI, I put together a small standalone example with just a depth-tested rotating cube, orbit camera, and FPS/adapter readout:
- `examples/minimal_dawn_surface/`
- `docs/bamboui/external-dawn-surface.md`
- `patches/bamboui/` (4 small patches against `565f68d6`)

Thank you for building and open-sourcing BamboUI—it's been genuinely enjoyable to work with! I'd love any feedback on whether this kind of shared-device custom surface fits BamboUI's direction, or if there's a better existing API I missed.
