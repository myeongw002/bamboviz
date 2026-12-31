# Performance & Benchmarks

All performance claims in this document are derived from reproducible local measurements. Historical unfavorable results and earlier measurement bugs are retained openly for transparency.

## 1. Test Environment
- **OS:** Ubuntu 24.04 LTS (`x86_64`), X11
- **GPU / Driver:** NVIDIA GeForce RTX 5070, Driver `595.99.02`, Dawn Vulkan backend (`5d740418`)
- **ROS 2 / RMW:** ROS 2 Jazzy, `rmw_fastrtps_cpp` (`rmw_cyclonedds_cpp` not installed)
- **Build:** Release (`-DCMAKE_BUILD_TYPE=Release`)
- **Default Upload Strategy:** `SyncStagingDoubleBuffer` (`sync2`), 2 in-flight GPU frame fence

## 2. Historical Correction (Earlier Fixed-Rate Stall Bug)
An early black-box comparison (`docs/development/research/14_rviz2_comparison.md`) reported 20–24× lower CPU usage than RViz2 (`1.93%` / `5.16%`). Later auditing proved that value was **invalid**: a quantized animation tick bug inside the original `ExternalDawnSurface` patch collided with BamboUI's 1 ms early wake-up and stalled rendering at **`0.053 FPS` (3 frames in 19.2 s)**.
That bug is fixed, and **all numbers below come from verified rendering runs**.

## 3. Event-Driven vs. Fixed-Rate vs. RViz2 (Controlled Comparison)

Conditions:
- Reliable QoS (`Transient Local` for `Static_1M_Once`, `Volatile` for dynamic), **`incompatible QoS = 0`** across all scenarios
- Alternating execution order, `n = 3` independent repetitions
- `bamboviz` viewport: **`1227×720`** (collapsed sidebar); RViz2 window: **`1280×720`**
- `bamboviz` Event-driven vs Fixed-rate 60 Hz (`results/phase_3_6/event_driven_comparison.csv`, 3 s warmup + 12 s measure)
- RViz2 60 Hz baseline (`results/phase_3_5/rviz2/rviz2_fair.csv`, 5 s warmup + 20 s measure, identical Reliable QoS & scene)

| Scenario | `bamboviz` Event-Driven CPU | `bamboviz` Fixed 60 Hz CPU | `rviz2` 60 Hz CPU | ED vs Fixed | ED vs RViz2 | `bamboviz` PSS (MiB) | `rviz2` PSS (MiB) |
|---|---:|---:|---:|---:|---:|---:|---:|
| `Static_1M_Once` | **0.97%** (`0.0 FPS`) | 12.03% (`65.6 FPS`) | 3.33% | **12.4×↓** | **3.4×↓** | **152.8** | 206.2 |
| `Dyn_100K_10Hz` | **3.25%** (`10.0 FPS`) | 12.00% (`69.2 FPS`) | 6.53% | **3.7×↓** | **2.0×↓** | **108.0** | 124.2 |
| `KITTI_64ch_07` (123K) | **3.42%** (`9.6 FPS`) | 12.39% (`70.4 FPS`) | 6.97% | **3.6×↓** | **2.0×↓** | **120.1** | 129.9 |
| `Dyn_1M_10Hz` | **6.72%** (`10.0 FPS`) | 15.44% (`67.9 FPS`) | 43.18% | **2.3×↓** | **6.4×↓** | **236.6** | 309.0 |
| `Dyn_1M_30Hz` | **15.86%** (`28.8 FPS`) | 22.91% (`70.3 FPS`) | 94.35% | **1.4×↓** | **5.9×↓** | **226.6** | 353.9 |

- **Why Fixed-rate lost on light/static scenes:** Fixed 60 Hz mode ran BamboUI layout/paint/submit every tick even when no data arrived (~`12.0%` baseline CPU). Event-driven mode eliminates that idle baseline completely.
- **Exact message accounting:** Across clean runs, `rx_count == gpu_committed == unique_submitted` with `busy_skips = 0` and `snap_replaced = 0`. In runs started before static TF discovery completed, the difference between `rx_count` and `gpu_committed` equaled **`tf_rejected` exactly** (e.g., `rx=359 → tf_exact=314 + tf_rejected=45`). This also explains the 112-message difference observed earlier in fixed-rate 1M@30Hz.

## 4. Known Comparison Limitations
1. **Single hardware setup:** Tested on one NVIDIA RTX 5070 X11 host; results will differ on AMD/Intel GPUs, Wayland, or low-power CPUs.
2. **Viewport difference:** `bamboviz` collapsed viewport (`1227×720`) is 53 px (4.1%) narrower than RViz2's window (`1280×720`).
3. **RViz2 black-box metrics:** RViz2's internal rendering FPS, message latency, unique displayed message count, and OpenGL per-process VRAM (`N/A` in `nvidia-smi --query-compute-apps`) cannot be measured externally without reading RViz2 internals.
4. **Feature scope difference:** RViz2 ships far more display types and plugins than `bamboviz` currently does.
5. **External capture rate:** X11 `import -window` required ~7 s per RViz2 OpenGL frame (`0.14 Hz`), preventing high-rate external freshness verification.

## 5. GPU Buffer Strategy Comparison (Fenced, 2 In-Flight)
Raw data: [`results/phase_3_5/gpu_buffers/standalone_matrix.csv`](../results/phase_3_5/gpu_buffers/standalone_matrix.csv)

| Workload | Strategy | Eff. Upload (Hz) | Upload Mean (ms) | Upload P99 (ms) | Frame Max (ms) | RSS (MiB) | Busy Skips |
|---|---|---:|---:|---:|---:|---:|---:|
| `1M @ 30Hz` | `PersistentWriteBuffer` | 29.7 | 3.329 | 4.192 | 4.99 | 251.4 | 0 |
| `1M @ 30Hz` | **`SyncStagingDoubleBuffer`** (default) | **29.6** | **0.943** | **1.149** | **3.07** | **292.1** | **0** |
| `1M @ 30Hz` | `SyncStagingTripleBuffer` | 29.6 | 0.940 | 1.278 | 3.06 | 322.6 | 0 |
| `1M @ 30Hz` | `AsyncStagingDoubleBuffer` | 29.6 | 1.043 | 1.343 | 3.43 | 292.1 | 0 |
| `2M @ 60Hz` | `PersistentWriteBuffer` | 58.5 | 5.994 | 7.469 | 9.65 | 266.6 | 0 |
| `2M @ 60Hz` | **`SyncStagingDoubleBuffer`** (default) | **58.1** | **1.802** | **2.225** | **4.47** | **368.4** | **0** |

Removing the earlier unfenced headless submission loop eliminated the `655.05 ms` spike and `1.11 GiB` RSS blow-up (`3.40 ms` / `322.6 MiB` fenced).

## 6. Real 64-Channel KITTI Odometry Validation
Raw data: [`results/phase_3_5/kitti/kitti_sequences.csv`](../results/phase_3_5/kitti/kitti_sequences.csv) (Sequences `00, 01, 05, 07`):
- `rx/up/uniq = 9.4–9.7 Hz`, `gpu = 0.010–0.021 ms`, `parse/tf = 0.022–0.029 ms`, `up_med = 0.10–0.11 ms`, `cb→submit med = 0.21–0.30 ms`, `busy_skip = 0`, `f64_vs_f32_max_err < 5.5e-6`.

## 7. Memory Stability & Sanitizers
- **ASan + UBSan** ([`results/phase_3_5/stability/asan.log`](../results/phase_3_5/stability/asan.log)): `test_pointcloud2_parser` 20/20 PASS (`detect_leaks=1`), `test_ros2_integration` 11/11 PASS (`detect_leaks=0`, FastDDS pool excluded), **0 own-code errors**.
- **TSan** ([`results/phase_3_5/stability/tsan.log`](../results/phase_3_5/stability/tsan.log)): `test_ros2_integration` 11/11 PASS, **0 data-race warnings**.
- **180 s Soak (Fixed-rate baseline, Phase 3.5):** `dynamic_1m_10hz` (`181 s`): `+0.058 MiB/min` RSS, `+0.117 MiB/min` PSS, `threads=26`, `fds=191`. `kitti_seq07` (`180 s`): `+0.218 MiB/min` lap 1, `+0.000 MiB/min` post-resize.
- **60 s Event-Driven Soak (all 4 scenarios, Phase 3.6, [`results/phase_3_6/stability/`](../results/phase_3_6/stability/)):**

| Scenario | Actual Duration | Steady Window | RSS Start → End (MiB) | RSS Slope | PSS (MiB) | Avg CPU | Threads | FDs | Exact Accounting |
|---|---:|---|---:|---:|---:|---:|---:|---:|---|
| `idle` | **60 s** | `20–60 s` | `155.6 → 155.6` | **`+0.000 MiB/min`** | `99.2` | **`0.73%`** | `27 → 27` | `187 → 187` | `rf=1` (true idle) |
| `static_1m` | **60 s** | `20–60 s` | `232.7 → 232.7` | **`+0.000 MiB/min`** | `145.7` | **`0.71%`** | `27 → 27` | `188 → 188` | `rf=1` (true idle) |
| `dynamic_1m_10hz` | **55 s** | `10–40 s` (undisturbed) | `299.1 → 299.1` | **`+0.000 MiB/min`** | `202.5` | **`6.7%`** | `27 → 27` | `191 → 192` | `rx=550 == sr(1)+gc(549)==us(549)` |
| `kitti_seq07` | **60 s** | `20–60 s` | `182.0 → 182.4` | **`+0.600 MiB/min`** | `111.9 → 112.1` | **`3.24%`** | `27 → 27` | `191 → 191` | `rx=578 == tr(2)+gc(576)==us(576)` |

  > *Note:* In `dynamic_1m_10hz`, an interactive window/input burst at `t=45–50 s` pushed `rendered_frames` from `450 → 765` and caused a one-time `+3.1 MiB` (`299.1 → 302.2 MiB`) / `+9 FD` step (naive `[20–55 s]` slope `+6.171 MiB/min`), then immediately plateaued flat at `302.2 MiB` / `6.8% CPU`.
- **30-min (1800 s) Soak:** **Unverified / Incomplete.** Run `KITTI_ROOT=/path/to/kitti bash scripts/phase35_soak.sh 1800 10` for full 30-minute per-scenario validation (a 60 s or 180 s run is **not** a substitute for 30-minute soak verification).

## 8. Reproducing Benchmarks
To avoid overwriting historical data, override `BAMBOVIZ_RESULTS_DIR`:

```bash
# Synthetic GPU standalone & buffer matrix
./build/bamboviz_bench --output-dir /tmp/bv_bench --warmup 2 --duration 5 --repeats 3 --suite core
./build/bamboviz_bench_phase35_buffers --output-dir /tmp/bv_buf

# Event-driven vs Fixed-rate A/B (set KITTI_ROOT optionally)
BAMBOVIZ_RESULTS_DIR=/tmp/bv_p36 bash scripts/phase36_event_driven_bench.sh 3 3 12

# Fair RViz2 black-box comparison
BAMBOVIZ_RESULTS_DIR=/tmp/bv_rviz2 bash scripts/phase35_rviz2_fair.sh 3 5 20

# Long-term soak (30 min per scenario)
BAMBOVIZ_RESULTS_DIR=/tmp/bv_soak bash scripts/phase35_soak.sh 1800 10
```
