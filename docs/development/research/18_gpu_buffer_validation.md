# 18. Phase 3.5-D GPU Buffer 전략 재검증 및 600 ms 스톨 규명

## 1. 기존 `600 ms` Frame Spike 및 `1.1 GiB` RSS 팽창 원인 증명
[`results/phase_3_5/gpu_buffers/standalone_matrix.csv`](../../../results/phase_3_5/gpu_buffers/standalone_matrix.csv)

| 조건 (`AsyncStagingTripleBuffer`, `1M @ 20 Hz`) | Effective Up (Hz) | Busy Skip | Frame Max (ms) | RAM RSS (MiB) |
|---|---:|---:|---:|---:|
| **Unfenced (기존 Phase 2.5 재현)** | 16.57 | 15 | **655.05 ms** | **1,109.9 MiB** |
| **Fenced (2 in-flight 상한)** | **29.6 / 30.0 (30Hz 기준)** | **0** | **3.40 ms** (**193× 단축**) | **322.6 MiB** (**3.4× 절감**) |

- **Verified Fact**: `600 ms+` 스톨은 `AsyncStaging` 알고리즘 자체가 아니라, Headless 루프가 CPU-GPU Fence 없이 초당 수천 개의 Command Buffer를 큐에 쌓아 Dawn 내부 대기열이 포화된 결과였음.

## 2. 5개 전략 동일 조건 비교 (Fenced 2 In-Flight, `n = 3` 평균)

| 워크로드 | 전략 | Eff Up (Hz) | BW (MB/s) | Up Mean (ms) | Up P99 (ms) | Frame P99 (ms) | Frame Max (ms) | RSS (MiB) | Skip |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| **100K @ 10Hz** | `PersistentWriteBuffer` | 9.8 | 14.9 | 0.090 | 0.114 | 0.236 | 2.66 | 218.3 | 0 |
| **100K @ 10Hz** | `SyncStagingDoubleBuffer` | 9.8 | 14.9 | 0.103 | 0.129 | 0.250 | 2.85 | 224.4 | 0 |
| **100K @ 10Hz** | `AsyncStagingDoubleBuffer` | 9.8 | 14.9 | 0.120 | 0.541 | 0.244 | 2.62 | 224.4 | 0 |
| **1M @ 30Hz** | `PersistentWriteBuffer` | 29.7 | 453.2 | 3.329 | 4.192 | 2.719 | 4.99 | 251.4 | 0 |
| **1M @ 30Hz** | **`SyncStagingDoubleBuffer`** | **29.6** | **452.4** | **0.943** | **1.149** | **1.263** | **3.07** | **292.1** | **0** |
| **1M @ 30Hz** | `SyncStagingTripleBuffer` | 29.6 | 451.3 | 0.940 | 1.278 | 1.090 | 3.06 | 322.6 | 0 |
| **1M @ 30Hz** | `AsyncStagingDoubleBuffer` | 29.6 | 451.4 | 1.043 | 1.343 | 1.179 | 3.43 | 292.1 | 0 |
| **1M @ 30Hz** | `AsyncStagingTripleBuffer` | 29.6 | 452.4 | 0.997 | 1.308 | 1.114 | 3.40 | 322.6 | 0 |
| **2M @ 60Hz** | `PersistentWriteBuffer` | 58.5 | 1,786.2 | 5.994 | 7.469 | 6.412 | 9.65 | 266.6 | 0 |
| **2M @ 60Hz** | **`SyncStagingDoubleBuffer`** | **58.1** | **1,772.4** | **1.802** | **2.225** | **2.183** | **4.47** | **368.4** | **0** |
| **2M @ 60Hz** | `SyncStagingTripleBuffer` | 58.5 | 1,786.4 | 1.869 | 2.262 | 2.375 | 4.55 | 429.4 | 0 |
| **2M @ 60Hz** | `AsyncStagingDoubleBuffer` | 58.4 | 1,782.9 | 1.796 | 2.251 | 2.156 | 4.72 | 368.4 | 0 |
| **2M @ 60Hz** | `AsyncStagingTripleBuffer` | 58.3 | 1,778.7 | 1.786 | 2.275 | 2.114 | 4.78 | 429.4 | 0 |

- 모든 Fenced 실행에서 `WebGPU Validation Error = 0`, `Allocation Failure = 0`, `Busy Skip = 0`.

## 3. 최종 기본 전략 선정: **`SyncStagingDoubleBuffer`**
1. `PersistentWriteBuffer` 대비 `1M@30Hz` **3.5×**, `2M@60Hz` **3.3×** 빠른 업로드(`0.94 / 1.80 ms`).
2. Fenced 환경에서 `SyncStagingDoubleBuffer`와 `AsyncStagingDoubleBuffer`의 처리량·지연(`1.802` vs `1.796 ms`)은 동등하나, `SyncStagingDoubleBuffer`는 콜백 경합/스킵 가능성 없이 **단순하고 결정적인 자원 안전성**을 제공함.
3. Triple Buffer 대비 `1M`에서 **30.5 MiB**, `2M`에서 **61.0 MiB** 메모리를 절약하면서 `2M @ 60 Hz` (`1.77 GB/s`)까지 손실 0으로 유지함.
4. `bamboviz_app` 기본 전략을 기존 `AsyncStagingTripleBuffer`에서 **`SyncStagingDoubleBuffer`**로 변경 확정.

![Buffer Success Rate](../../../results/phase_3_5/plots/09_buffer_strategy_success_rate.png)
![Buffer P99 Latency](../../../results/phase_3_5/plots/10_buffer_strategy_p99_latency.png)
