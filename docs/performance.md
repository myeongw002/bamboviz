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

## 3. Event-Driven vs. Fixed-Rate vs. RViz2 (Phase 3.7 Controlled & Practical Benchmarks)

Conditions:
- Reliable QoS (`Transient Local` for `D1_Static_1M`, `Volatile` for dynamic), **`incompatible QoS = 0`**, **`tf_rejected = 0`** across all 105 `main` runs
- Alternating/rotating execution order, **`n = 5` independent repetitions**, **`5 s` warm-up after `--ready-file` / subscription discovery**, **`30 s` monotonic measurement window**
- `bamboviz` viewport: **`1227×720`** (collapsed sidebar); RViz2 window: **`1280×720`**
- Raw datasets: [`results/phase_3_7/benchmarks/final_benchmark.csv`](../results/phase_3_7/benchmarks/final_benchmark.csv) (`D0–D8`, `125/125` valid), [`stress_benchmark.csv`](../results/phase_3_7/benchmarks/stress_benchmark.csv) (`S1–S2`, `19/20` valid; `S1` timeout preserved in `invalid_runs.csv`)

### Experiment 1 — Controlled 60 Hz Rendering (`bamboviz_fixed` vs. `rviz2_60hz`)

| Scenario | `bamboviz` Fixed 60 Hz CPU | `rviz2` 60 Hz CPU | Diff (pp / ratio) | `bamboviz` / `rviz2` RSS (MiB) | `bamboviz` / `rviz2` PSS (MiB) | `bamboviz` FPS |
|---|---:|---:|---:|---:|---:|---:|
| `D0_Idle` (0 pts) | **14.63 ± 0.57%** | 18.27 ± 0.42% | −3.64 pp (1.25×↓) | 160.7 / 166.8 | 95.7 / 95.3 | 59.76 |
| `D1_Static_1M` (`--once`) | **15.38 ± 0.67%** | 20.08 ± 0.84% | −4.69 pp (1.31×↓) | 253.8 / 294.1 | 153.4 / 204.3 | 59.91 |
| `D2_Dyn_100K_10Hz` | **16.14 ± 0.38%** | 23.97 ± 0.91% | −7.83 pp (1.49×↓) | 177.4 / 208.6 | 104.5 / 123.0 | 59.86 |
| `D3_Dyn_500K_10Hz` | **17.81 ± 0.68%** | 41.86 ± 0.60% | −24.05 pp (2.35×↓) | 246.4 / 306.8 | 161.3 / 212.4 | 59.69 |
| `D4_Dyn_1M_10Hz` | **21.30 ± 1.62%** | 66.63 ± 0.93% | −45.33 pp (3.13×↓) | 308.9 / 404.1 | 208.6 / 307.4 | 59.29 |
| `D5_Dyn_1M_30Hz` | **29.71 ± 1.17%** | 100.69 ± 9.00% | −70.97 pp (3.39×↓) | 333.4 / 453.6 | 233.0 / 355.0 | 59.26 |
| `D6_KITTI_07` (64ch) | **15.87 ± 0.53%** | 24.22 ± 0.52% | −8.35 pp (1.53×↓) | 189.1 / 214.7 | 115.2 / 129.0 | 59.86 |

### Experiment 2 — Practical Application (`bamboviz_event` vs. `rviz2_60hz`)

| Scenario | `bamboviz` Event CPU | `rviz2` 60 Hz CPU | Ratio | `bamboviz` FPS | Wake-up Med | `cb→submit` Med / P95 |
|---|---:|---:|---:|---:|---:|---:|
| `D0_Idle` | **1.21 ± 0.02%** | 18.27 ± 0.42% | **15.15×↓** | 0.00 | N/A | N/A |
| `D1_Static_1M` | **1.32 ± 0.05%** | 20.08 ± 0.84% | **15.21×↓** | 0.00 | 27.73 ms | 35.78 / 35.78 ms |
| `D2_Dyn_100K_10Hz` | **4.85 ± 0.21%** | 23.97 ± 0.91% | **4.94×↓** | 10.00 | 0.87 ms | **1.85** / 14.72 ms |
| `D3_Dyn_500K_10Hz` | **6.98 ± 0.25%** | 41.86 ± 0.60% | **6.00×↓** | 9.72 | 1.05 ms | **2.93** / 15.11 ms |
| `D4_Dyn_1M_10Hz` | **9.66 ± 0.20%** | 66.63 ± 0.93% | **6.90×↓** | 9.75 | 2.33 ms | **5.04** / 15.35 ms |
| `D5_Dyn_1M_30Hz` | **21.80 ± 0.11%** | 100.69 ± 9.00% | **4.62×↓** | 29.92 | 0.81 ms | **2.75** / 16.23 ms |
| `D6_KITTI_07` | **4.79 ± 0.43%** | 24.22 ± 0.52% | **5.06×↓** | 9.64 | 0.85 ms | **1.82** / 14.21 ms |

- **External Xlib Visual Freshness (100K@10 Hz, 10 s, `>41 Hz` capture, separate run):** `bamboviz_event` `100/100` (`10.00 Hz`), `bamboviz_fixed` `100/100` (`9.99 Hz`), `rviz2` `100/100` (`10.00 Hz`).
- **Camera Motion & Stress (`n = 5`, except `S1` Event `n = 4`):** `D7_CamMotion_1M_Static` Event `16.01%` / Fixed `15.75%`; `D8_CamMotion_1M_10Hz` Event `21.31%` / Fixed `21.00%`; `S1_Static_5M` Event `1.74%` (`616.4 MiB`) / Fixed `16.35%` (`621.2 MiB`); `S2_Dyn_2M_30Hz` (`960 MB/s`) Event `37.99%` (`4.00 ms` `cb→submit`) / Fixed `48.51%` (`11.13 ms`).
- **Exact message conservation:** All 15 `VALID_WITH_DROPS` rows satisfied `rx_d == unique_submitted_d + snap_repl_d` (`±1` boundary in-flight), caused by FastDDS Reliable UDP micro-bursts absorbed safely by the Latest-Frame slot (`tf_rejected = 0`, `busy_skips = 0`).
- **Phase 3.6 pacing fix:** Fixed-rate 60 Hz drift (`65.5–73.5 Hz`) was resolved to `59.26–59.91 Hz` in Phase 3.7. Historical Phase 3.6 data remains preserved under `results/phase_3_6/`.

## 4. Known Comparison Limitations
1. **Single hardware setup:** Tested on one NVIDIA RTX 5070 X11 host; results will differ on AMD/Intel GPUs, Wayland, or low-power CPUs.
2. **Viewport difference:** `bamboviz` collapsed viewport (`1227×720`) is 53 px (4.1%) narrower than RViz2's window (`1280×720`).
3. **RViz2 black-box metrics:** RViz2's internal rendering FPS, message latency, unique displayed message count, and OpenGL per-process VRAM (`N/A` in `nvidia-smi --query-compute-apps`) cannot be measured externally without reading RViz2 internals.
4. **Feature scope difference:** RViz2 ships far more display types and plugins than `bamboviz` currently does.
5. **Single 80 MB latched message:** Default FastDDS UDP occasionally times out (>20 s) on `S1_Static_5M` (`TransientLocal`); `r1` for `bamboviz_event` is preserved as `TIMEOUT` in `invalid_runs.csv`.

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
- **30-min (1,800 s) Soak (Phase 3.7, all 4 scenarios PASS, `7,231.77 s` total, [`results/phase_3_7/stability/`](../results/phase_3_7/stability/)):**

| Scenario | Status | Actual Duration | RSS Start → End (MiB) | RSS Slope | PSS Start → End (MiB) | CPU Mean / Max | Threads | FDs | `rx_d` / `sub_d` | `validation_errors` |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `idle` | **PASS** | **1,809.22 s** | `155.7 → 155.7` | **`+0.0000 MiB/min`** | `97.7 → 97.7` | **`0.85%`** / `0.99%` | `27 → 27` | `187 → 187` | `0 / 0` | `0` |
| `static_1m` | **PASS** | **1,807.86 s** | `232.8 → 232.8` | **`+0.0000 MiB/min`** | `144.2 → 144.2` | **`0.78%`** / `0.99%` | `27 → 27` | `187 → 187` | `0 / 0` | `0` |
| `dynamic_1m_10hz` | **PASS** | **1,807.61 s** | `298.9 → 301.3` | **`+0.0797 MiB/min`** | `200.7 → 202.0` | **`6.56%`** / `6.84%` | `28 → 28` | `191 → 192` | `17,911 / 17,892` | `0` |
| `kitti_seq07` | **PASS** | **1,807.08 s** | `182.4 → 186.7` | **`+0.1428 MiB/min`** | `110.7 → 113.9` | **`3.20%`** / `3.37%` | `28 → 28` | `191 → 194` | `17,245 / 17,238` | `0` |

## 8. Reproducing Benchmarks
To avoid overwriting historical data, override `BAMBOVIZ_RESULTS_DIR`:

```bash
# Synthetic GPU standalone & buffer matrix
./build/bamboviz_bench --output-dir /tmp/bv_bench --warmup 2 --duration 5 --repeats 3 --suite core
./build/bamboviz_bench_phase35_buffers --output-dir /tmp/bv_buf

# Phase 3.7 Event-driven wake-up & responsiveness validation (9 cases)
python3 scripts/phase37_event_driven_validate.py

# Phase 3.7 Validity-gated benchmarks (n=5 x 30 s)
KITTI_ROOT=/path/to/kitti python3 scripts/phase37_benchmark.py --suite main --repeats 5 --warmup 5 --duration 30
KITTI_ROOT=/path/to/kitti python3 scripts/phase37_benchmark.py --suite camera --repeats 5 --warmup 5 --duration 30
KITTI_ROOT=/path/to/kitti python3 scripts/phase37_benchmark.py --suite stress --repeats 5 --warmup 5 --duration 30

# Fast external Xlib visual freshness check (separate from CPU runs)
python3 scripts/phase37_visual_freshness.py

# Phase 3.7 long-term soak (30 min per scenario)
KITTI_ROOT=/path/to/kitti bash scripts/phase37_soak.sh 1800 10 10 all
```
