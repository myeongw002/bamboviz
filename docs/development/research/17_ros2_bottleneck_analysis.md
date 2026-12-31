# 17. Phase 3.5-C ROS2 병목 분리 및 기존 이상 현상 규명

## 1. [중대 발견] Phase 3의 `bamboviz` CPU 20배 우위 원인 규명
- **Verified Fact**: Phase 3.5 검증 도중 `bamboviz_app --ros-topic /dbg_pts --render-hz 60`이 **19.2 s 동안 ROS2 메시지 45개를 수신(`rx_count=45, tf_exact=45`)했으나 화면에는 단 3프레임(`unique_ros_rendered=1`, `0.053 FPS`)만 렌더링**하는 치명적 스케줄링 정체 버그를 적발했다.
- **근본 원인**:
  1. `third_party/bamboui/src/render/renderer.cpp:3125`가 매 프레임 시작 시 `m_next_animation_time = infinity`로 초기화한다.
  2. `third_party/bamboui/src/core/app.cpp:6510`은 X11 타이머 오차 보정을 위해 **1 ms 조기 wake** (`wait_timeout = timeout - 0.001`)한다.
  3. 기존 `ExternalDawnSurface::content_signature()`가 `uint64_t(now_seconds * paint_hz)` 양자화 tick을 사용했기 때문에 조기 wake 시 이전과 동일한 해시를 반환 → BamboUI Retained-damage 경로가 `collect_ops()`를 스킵 → `m_next_animation_time`이 `infinity`로 고착됨.
- **Phase 3 보고서([`docs/14_rviz2_comparison.md`](14_rviz2_comparison.md)) 정정**: 기존 `bamboviz`의 `1.93% / 5.16%` CPU 수치는 **정상 60 Hz 렌더링 상태의 수치가 아니었으므로** 무효화하고, 수정 후 [`docs/20_rviz2_fair_comparison.md`](20_rviz2_fair_comparison.md)에서 재측정한다.
- **수정 및 검증**: `ExternalDawnSurface.hpp`에서 마이크로초 정밀도 tick 사용 + `gpu_surfaces.cpp` 내부에서 `m_next_animation_time` 직접 재장전 후 검증 결과:
  - `--render-hz 30` (4.01 s): `rendered_frames=127` (**`29.5 FPS`**), `rx=36 / unique=36` (**100%**)
  - `--render-hz 60` (4.01 s): `rendered_frames=233` (**`57.1 FPS`**), `rx=19 / unique=19` (**100%**)
  - `--render-hz 120` (4.00 s): `rendered_frames=433` (**`114.5 FPS`**), `rx=34 / unique=34` (**100%**)

## 2. Publisher 자체 성능 감사 ([`results/phase_3_5/pipeline/publisher_audit.csv`](../../../results/phase_3_5/pipeline/publisher_audit.csv))
| Mode | Subscriber | Target Hz | Actual Hz | Avg `publish()` (ms) | Deadline Miss | Pub CPU % |
|---|---|---:|---:|---:|---:|---:|
| `legacy` (매 프레임 16MB 복사) | No Sub | 10 | 10.00 | 0.888 | 0 | 2.00% |
| `legacy` | No Sub | 30 | 30.00 | 0.779 | 0 | 5.00% |
| `legacy` | Minimal Sub | 30 | 30.00 | **2.362** | 0 | **10.75%** |
| `preallocated` (버퍼 재사용) | No Sub | 10 | 10.00 | 0.944 | 0 | 1.00% |
| `preallocated` | No Sub | 30 | 30.00 | 0.858 | 0 | 3.00% |
| `preallocated` | Minimal Sub | 30 | 30.00 | **2.323** | 0 | **7.75%** |
| `mutated` | Minimal Sub | 30 | 30.00 | **2.240** | 0 | **7.50%** |

- **결론**: Publisher는 모든 모드에서 10/30 Hz를 `deadline_miss=0`으로 정확히 발행함. Reader 매칭 시 `publish()` 비용이 `0.86 → 2.32 ms`(**2.7×**) 증가하는 것은 FastDDS 직렬화/전송 비용이며, `preallocated`가 `legacy` 대비 Publisher CPU를 **28%** 절감함.

## 3. 단계별 Ablation C2–C6 ([`results/phase_3_5/pipeline/ablation_c0_c6.csv`](../../../results/phase_3_5/pipeline/ablation_c0_c6.csv))
`1M XYZI (16 MB/msg)`, Reliable, `sync2`, Preallocated Publisher:

| 단계 | 10 Hz Rx / Up (Hz) | 10 Hz CPU % | 10 Hz RSS (MiB) | 30 Hz Rx / Up (Hz) | 30 Hz CPU % | 30 Hz RSS (MiB) | Parse / TF / Up med (ms) |
|---|---:|---:|---:|---:|---:|---:|---|
| **C2** (Sub + Latest Slot) | 10.00 / 0 | 3.5% | 78.8 | 29.87 / 0 | 7.2% | 109.4 | — |
| **C3** (+ Direct Parse) | 10.00 / 0 | 3.2% | 109.2 | 29.99 / 0 | 7.5% | 139.8 | 0.03 ms / — / — |
| **C4** (+ TF2 Lookup) | 10.00 / 0 | 3.4% | 109.6 | 29.99 / 0 | 7.4% | 140.3 | 0.03 ms / 0.03 ms / — |
| **C5** (+ GPU Upload) | 10.00 / 10.00 | **4.4%** | 344.4 | 29.99 / 29.99 | **10.9%** | 375.0 | 0.033 / 0.027 / **0.976** |
| **C6** (+ Headless ~4K FPS) | 10.00 / 10.00 | 81.3% | 345.9 | 29.98 / 30.11 | 84.7% | 392.0 | 0.035 / 0.026 / **0.927** |

- **GPU Render (`1M PointList`)**: `0.215 ms` (`3,933–4,027 FPS`), `skip=0`, `alloc_fail=0`.
- **Headless 1 GiB RSS 및 `Static_2M 25,976 FPS` 원인 (Task C4)**:
  1. `bench_ros2.cpp`에서 첫 유효 클라우드 수신 전 빈 장면 프레임을 포함했음 → **첫 유효 클라우드 커밋 대기 후 측정**으로 해결.
  2. In-flight GPU 프레임 상한이 없어 큐가 무제한 적체됨 → **2 in-flight fence** 적용으로 `1M@30Hz` RSS가 `1,061 MiB → 392 MiB` (**2.7× 감소**).

## 4. DDS 및 QoS 매트릭스 ([`results/phase_3_5/dds/dds_qos_matrix.csv`](../../../results/phase_3_5/dds/dds_qos_matrix.csv))
설치된 RMW: **`rmw_fastrtps_cpp`** (`rmw_cyclonedds_cpp` 미설치).

| Transport | QoS / Depth | 10 Hz Rx (Hz) | 드롭률 | 30 Hz Rx (Hz) | 드롭률 | RSS (MiB, 30 Hz) |
|---|---|---:|---:|---:|---:|---:|
| `default_auto` | `BestEffort` / d1 | 6.83 | 31.7% | 23.99 | 20.0% | 94.0 |
| `default_auto` | `BestEffort` / d5 | 7.16 | 28.4% | 22.49 | 25.0% | 94.1 |
| `default_auto` | `BestEffort` / d10 | 5.50 | 45.0% | 22.83 | 23.9% | 94.1 |
| `default_auto` | **`Reliable` / d1** | **10.00** | **0.0%** | **29.99** | **0.0%** | **109.2** |
| `default_auto` | **`Reliable` / d5** | **10.00** | **0.0%** | **29.82** | **0.6%** | **139.9** |
| `default_auto` | **`Reliable` / d10** | **10.00** | **0.0%** | **29.99** | **0.0%** | **154.9** |
| `udp_only` (임시 XML) | `BestEffort` / d5 | 5.33 | 46.7% | 22.49 | 25.0% | 92.0 |
| `udp_only` (임시 XML) | **`Reliable` / d5** | **10.00** | **0.0%** | **29.99** | **0.0%** | **153.2** |

- **Verified Fact (`/dev/shm/fastrtps_*` 실측)**: 기본 FastDDS SHM 세그먼트 크기가 **`537 KB`**로 고정되어 있어 **`16 MB` `PointCloud2` 메시지는 SHM을 타지 못하고 UDPv4 단편화로 폴백**된다 (`default_auto`와 `udp_only` 결과가 거의 동일).
- `BestEffort`에서는 커널 `net.core.rmem_max = 4 MiB` 한계로 20–47% 패킷이 유실되고, `Reliable`에서는 재전송으로 **100% 수신**되며 History Depth 1개당 약 **16 MiB**(메시지 1개 크기)만큼 RSS가 선형 증가함 (`109 → 140 → 155 MiB`).
- **Phase 3 의문 해소**: Phase 3에서 `1M@30Hz`가 `19.28 Hz`였던 이유는 `BestEffort` + 단편화 드롭 때문이었으며, `2M@60Hz`가 `53.88 Hz`였던 것은 OS 스케줄링/소켓 경합 타이밍 차이로 인한 비결정적 UDP 드롭 변동이었음.

![Publish vs Received](../../../results/phase_3_5/plots/02_publish_vs_received_hz.png)
![Pipeline Ablation](../../../results/phase_3_5/plots/04_pipeline_stage_ablation.png)
