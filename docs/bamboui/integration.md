# BamboUI Integration Guide

`bamboviz` uses [BamboUI](https://github.com/Scrakk-Team/bamboui) (Apache-2.0) as its native GPU-accelerated UI toolkit—replacing Qt and OGRE with a single C++20 + WebGPU (Dawn/Vulkan) runtime.

## Why BamboUI?
- Native desktop performance with no browser/Electron layer and no Qt dependency.
- Already initializes and owns a Dawn `wgpu::Device` and Vulkan backend, avoiding duplicate GPU contexts.
- Clean C++20 retained UI tree with built-in dark theme, scrolling, hit testing, and custom paint hooks.

## Strict Separation of Concerns
- `bamboviz_render` and `bamboviz_ui_theme` have **zero dependency on BamboUI or ROS 2**.
- Only `src/app/bamboui_main.cpp` links against `libbamboo.so`.
- All modifications to BamboUI live in [`patches/bamboui/`](../../patches/bamboui/README.md) (4 small, ordered patches totaling ~150 lines plus one header).

## Key Integration Points
1. **Viewport Surface:** `ExternalDawnSurface` renders the 3D scene straight into an offscreen `RGBA8Unorm` + `Depth32Float` target composited into the UI tree with zero CPU copy. See [`external-dawn-surface.md`](external-dawn-surface.md).
2. **Input Dispatch:** BamboUI dispatches `on_pointer_down` / `on_pointer_move` / `on_key` only to `.focusable(true)` surface nodes. `bamboviz` marks the 3D viewport and sidebar resize handle `.focusable(true)`, handles secondary-button Pan inside both `on_pointer_move` and `on_hover_move`, and registers keyboard shortcuts through `Ui::add_global_key_handler()`.
3. **Event-Driven Scheduling:** In default event-driven mode, `Ros2Bridge`'s worker thread calls `surface->invalidate()` and `ExternalDawnSurface::wake_main_loop()` whenever a valid snapshot arrives—keeping idle CPU low without polling at 60 Hz.
4. **UI Scaling:** `WindowOptions::scale_to_monitor` is set to `false` when explicit `--width`/`--height` dimensions are passed, preventing double scaling between OS DPI and `bamboviz`'s own UI scale presets (`100%`–`250%`, `Ctrl +/-/0`).

## Further Reading
- [`external-dawn-surface.md`](external-dawn-surface.md) — API, ownership, thread safety, upstream discussion
- [`known-limitations.md`](known-limitations.md) — current constraints & caveats
- [`examples/minimal_dawn_surface/`](../../examples/minimal_dawn_surface/README.md) — standalone ROS 2-free demo
