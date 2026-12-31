# User Guide

This guide covers only features currently implemented in `bamboviz_app`.

## Launching & Common CLI Flags

| Flag | Default | Description |
|---|---|---|
| `--points <N>` | `1000000` | Initial synthetic point count (`0` for empty scene) |
| `--ros-topic <name>` | unset | Start in ROS 2 mode subscribed to `<name>` |
| `--fixed-frame <frame>` | `map` | TF2 fixed frame |
| `--qos <preset>` | `auto` | `auto`, `sensor`, `reliable`, `best_effort`, `transient` |
| `--tf-policy <policy>` | `exact` | `exact`, `wait` (`BoundedWait`), `fallback` (`LatestFallback`), `reject` |
| `--event-driven` | **default** | Render only on new ROS 2 snapshots, camera motion, or UI events |
| `--fixed-rate` | off | Poll ROS 2 viewport continuously at `--render-hz` |
| `--render-hz <Hz>` | `60` | Target rate for continuous orbit or `--fixed-rate` mode |
| `--buffer-strategy <name>` | `sync2` | `persistent`, `sync2`, `sync3`, `async2`, `async3` |
| `--color-mode <mode>` | `intensity` (syn) | `flat`, `z`, `dist`, `intensity`, `reflectivity`, `rgb`, `ring` |
| `--quad` / `--point-size <px>` | `PointList` / `3` | Switch to instanced quad rendering and pixel size |
| `--grid <0\|1>` / `--axes <0\|1>` | `1` / `1` | Toggle ground grid and XYZ coordinate axes |
| `--width <px> --height <px>` | auto | Request exact window dimensions (disables `scale_to_monitor`) |
| `--ui-scale <factor>` | `Auto` / saved | Manual UI scale (`1.0` – `2.5`), independent of 3D point size |
| `--collapse-sidebar` | off | Start with the sidebar collapsed |
| `--orbit` / `--orbit-speed <deg>` | off / `0.45` | Continuous orbit animation |
| `--vsync` | off | Enable FIFO VSync instead of Mailbox present |
| `--stats-log <csv>` / `--stats-interval <s>` | off / `5.0` | Log runtime telemetry and exact accounting counters to CSV |
| `--max-runtime <s>` | `0` (unlimited) | Exit cleanly after `<s>` seconds (works even when idle) |

## Camera & Viewport Controls

### Mouse
- **Left-drag:** Orbit camera around target
- **Right-drag** or **Middle-drag:** Pan camera
- **Scroll wheel:** Zoom in/out
- **Sidebar edge handle drag:** Resize sidebar width (persisted to `~/.config/bamboviz/config.json`)

### Keyboard
| Shortcut | Action |
|---|---|
| `W` / `S` | Zoom in / out |
| `A` / `D` | Orbit left / right |
| `Q` / `E` | Orbit pitch down / up |
| `Arrow Keys` | Pan camera |
| `R` | Reset camera |
| `G` | Toggle ground grid |
| `X` | Toggle XYZ axes |
| `Space` | Toggle continuous orbit animation |
| `Ctrl +` / `Ctrl -` | Increase / decrease UI scale by 25% |
| `Ctrl 0` | Reset UI scale to `Auto` |

## Sidebar Sections
1. **Application:** Active GPU adapter, rendering backend (`Vulkan`), actual viewport pixel size, active buffer strategy.
2. **Performance:** FPS (`Idle (static)` when event-driven and idle), frame time, CPU encode time, last GPU upload time, active point count, and (in ROS 2 mode) input rate, bandwidth, decode path (`Direct` / `Generic`), and TF status.
3. **Scene:** Fixed frame readout, Grid/Axes toggles, Dark/Light background toggle.
4. **Camera:** Reset and continuous Orbit toggle.
5. **PointCloud:** Switch between `Synthetic` (`100k`/`1M`/`5M`) and `ROS2 Topic` (topic discovery, QoS badges, TF policy buttons, available TF frames), render mode (`PointList 1px` / `Quad 1–5px`), color mode, colormap (`Turbo`, `Viridis`, `Grayscale`), and `Invert` (zero GPU re-upload).
6. **Settings:** UI Scale presets (`Auto`, `100%`–`200%`), render mode (`Event-driven` / `Fixed-rate`), target render rate, VSync status, and shortcut reference.

## Understanding Status Warnings
- **`INCOMPATIBLE: Publisher is BestEffort, Sub is Reliable`:** Displayed when your chosen QoS preset cannot match the publisher. Switch to `Auto` or `BestEffort`.
- **`STALE (<ms>) REJECTED (...)`:** Incoming messages lacked a valid TF transform under `ExactTimestamp`/`BoundedWait`. `bamboviz` keeps the last valid cloud instead of applying an arbitrary identity matrix.
- **`FALLBACK (Latest TF)`:** Shown in amber when `LatestFallback` is explicitly enabled and an exact-timestamp lookup failed.
