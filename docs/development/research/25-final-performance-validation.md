# 25. 최종 성능 검증 및 RViz2 비교 벤치마크 (Phase 3.7-D)

- **측정 환경:** Ubuntu Linux, NVIDIA GeForce RTX 5070 (Driver `595.99.02`, Vulkan), ROS 2 Jazzy (`rmw_fastrtps_cpp`), Release 빌드 (`d114e0f`)
- **공통 조건:** Viewport `1280×720` (`--exact-size --collapse-sidebar` → 실제 BamboUI 3D 뷰포트 `1227×720`, RViz2 창 `1280×720`), Grid ON / Axes OFF, Intensity 컬러, `Keep Last (Depth=5)`, `Reliable` (`D1_Static_1M`은 `Transient Local`, 나머지 `Volatile`), Fixed Frame `map`, Orbit 카메라(`Distance=28`, `Pitch=0.5236`, `Yaw=-0.7854`).
- **프로토콜:** `ready-file` / ROS 2 subscription discovery 확인 후 **`5 s` warm-up** → **`30 s` monotonic 측정 창** → **`n = 5` 독립 반복** (실행 순서 회전).
- **원본 데이터:**
  - `results/phase_3_7/benchmarks/final_benchmark.csv` (`D0–D8`, **125/125 valid**)
  - `results/phase_3_7/benchmarks/stress_benchmark.csv` (`S1–S2`, `19/20` valid; `S1 bamboviz_event r1` `TIMEOUT` 보존)
  - `results/phase_3_7/benchmarks/invalid_runs.csv` (`S1` 재시도 타임아웃 이력 전체 보존)
  - `results/phase_3_7/benchmarks/latency/*.csv` (실행별 bounded 지연 분포)
  - `results/phase_3_7/benchmarks/visual_freshness_xlib.csv` (별도 외부 Xlib 캡처 검증)

> **주의 (Clock & 공정성):** Experiment 1(고정 `60 Hz` 통제 비교)과 Experiment 2(기본 Event-driven 실사용 비교)는 목적이 다르므로 반드시 분리해 해석한다. `Event-driven`의 유휴/저주기 CPU 절감은 반복 렌더링 생략에 따른 **애플리케이션 수준 최적화**이며, 순수 렌더링 엔진 성능 비교는 Experiment 1을 기준으로 한다. 또한 RViz2는 Clean-room 블랙박스 비교이므로 내부 수신/제출 카운터(`rx`, `unique_submitted`) 및 내부 지연(`cb→submit`)은 `N/A`로 기록한다.

---

## 1. Experiment 1 — 통제된 60 Hz 렌더링 비교 (`bamboviz_fixed` vs `rviz2_60hz`, `n=5`)

| 시나리오 | `bamboviz_fixed` CPU% (Mean ± 95% CI) | Med / Std | `rviz2_60hz` CPU% (Mean ± 95% CI) | 절대 차이 (pp) | 상대 변화 (배율) | RSS (MiB) Fix vs RViz | PSS (MiB) Fix vs RViz | `bamboviz` 실측 FPS |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `D0_Idle` (0 pts) | **14.63 ± 0.57%** | 14.83 / 0.46 | 18.27 ± 0.42% | −3.64 pp | −19.9% (1.25×) | 160.7 vs 166.8 (−6.1) | 95.7 vs 95.3 (+0.4) | 59.76 |
| `D1_Static_1M` (`--once`) | **15.38 ± 0.67%** | 15.40 / 0.54 | 20.08 ± 0.84% | −4.69 pp | −23.4% (1.31×) | 253.8 vs 294.1 (−40.3) | 153.4 vs 204.3 (−50.8) | 59.91 |
| `D2_Dyn_100K_10Hz` | **16.14 ± 0.38%** | 16.23 / 0.31 | 23.97 ± 0.91% | −7.83 pp | −32.7% (1.49×) | 177.4 vs 208.6 (−31.3) | 104.5 vs 123.0 (−18.6) | 59.86 |
| `D3_Dyn_500K_10Hz` | **17.81 ± 0.68%** | 17.93 / 0.55 | 41.86 ± 0.60% | −24.05 pp | −57.5% (2.35×) | 246.4 vs 306.8 (−60.4) | 161.3 vs 212.4 (−51.1) | 59.69 |
| `D4_Dyn_1M_10Hz` | **21.30 ± 1.62%** | 21.60 / 1.30 | 66.63 ± 0.93% | −45.33 pp | −68.0% (3.13×) | 308.9 vs 404.1 (−95.1) | 208.6 vs 307.4 (−98.8) | 59.29 |
| `D5_Dyn_1M_30Hz` | **29.71 ± 1.17%** | 29.80 / 0.95 | 100.69 ± 9.00% | −70.97 pp | −70.5% (3.39×) | 333.4 vs 453.6 (−120.2) | 233.0 vs 355.0 (−122.1) | 59.26 |
| `D6_KITTI_07` (64ch) | **15.87 ± 0.53%** | 15.97 / 0.42 | 24.22 ± 0.52% | −8.35 pp | −34.5% (1.53×) | 189.1 vs 214.7 (−25.6) | 115.2 vs 129.0 (−13.8) | 59.86 |

- 모든 7개 시나리오에서 `bamboviz_fixed`의 실측 FPS가 **`59.26–59.91 Hz`**로 고정 60 Hz에 정확히 수렴했다 (Phase 3.6의 `65.5–73.5 Hz` 초과 실행 결함 완전 해소).
- 동적 1M 포인트 스트림에서는 `bamboviz_fixed`가 동일 60 Hz 조건에서 RViz2 대비 CPU **`3.13×` (`10 Hz`) / `3.39×` (`30 Hz`) 낮고**, RSS는 **`95–120 MiB`**, PSS는 **`99–122 MiB` 적게** 사용했다.

---

## 2. Experiment 2 — 실사용 애플리케이션 비교 (`bamboviz_event` vs `rviz2_60hz`, `n=5`)

| 시나리오 | `bamboviz_event` CPU% (Mean ± 95% CI) | Med | `rviz2_60hz` CPU% | 절대 차이 (pp) | 상대 변화 (배율) | 실측 FPS | Wake-up Med (ms) | `cb→submit` Med / P95 (ms) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `D0_Idle` | **1.21 ± 0.02%** | 1.20 | 18.27 ± 0.42% | −17.07 pp | −93.4% (15.15×) | 0.00 | N/A | N/A |
| `D1_Static_1M` | **1.32 ± 0.05%** | 1.33 | 20.08 ± 0.84% | −18.76 pp | −93.4% (15.21×) | 0.00 | 27.73 | 35.78 / 35.78 |
| `D2_Dyn_100K_10Hz` | **4.85 ± 0.21%** | 4.77 | 23.97 ± 0.91% | −19.11 pp | −79.7% (4.94×) | 10.00 | 0.87 | **1.85** / 14.72 |
| `D3_Dyn_500K_10Hz` | **6.98 ± 0.25%** | 7.03 | 41.86 ± 0.60% | −34.88 pp | −83.3% (6.00×) | 9.72 | 1.05 | **2.93** / 15.11 |
| `D4_Dyn_1M_10Hz` | **9.66 ± 0.20%** | 9.63 | 66.63 ± 0.93% | −56.97 pp | −85.5% (6.90×) | 9.75 | 2.33 | **5.04** / 15.35 |
| `D5_Dyn_1M_30Hz` | **21.80 ± 0.11%** | 21.80 | 100.69 ± 9.00% | −78.89 pp | −78.3% (4.62×) | 29.92 | 0.81 | **2.75** / 16.23 |
| `D6_KITTI_07` | **4.79 ± 0.43%** | 4.83 | 24.22 ± 0.52% | −19.43 pp | −80.2% (5.06×) | 9.64 | 0.85 | **1.82** / 14.21 |

- **지연 시간 역설 해소:** Event-driven 모드는 CPU를 줄이면서도 새 메시지 도착 시 60 Hz 틱을 기다리지 않고 즉시 깨어나므로 `cb→submit` 중앙값이 고정 60 Hz(`6.44–13.04 ms`) 대비 **`2.2×–5.5×` 더 짧다** (`1.82–5.04 ms`).
- **GPU 완료 관측 (`cb_to_gpu_done_ms`) 한계:** `OnSubmittedWorkDone(AllowProcessEvents)`를 메인 스레드 다음 프레임에서 폴링하므로, 정적/저주기 Event-driven 모드에서는 다음 메시지가 도착할 때 콜백이 실행되어 `101–105 ms`로 양자화된다 (`60 Hz` 카메라 모션 `D8`에서는 `13.97 ms`).

---

## 3. 단계별 지연 분해 (`bamboviz` 전용, ms, 5회 중앙값의 평균)

| 시나리오 | 모드 | Wake-up | `cb→proc` | `cb→upload` | `cb→encode` | `cb→submit` (P95 / P99) | `cb→gpu_done`* | Max Stale (ms) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| `D2_Dyn_100K_10Hz` | Event | 0.87 | 0.013 | 1.69 | 1.73 | 1.85 (14.72 / 16.70) | 101.46 | 123.7 |
| `D2_Dyn_100K_10Hz` | Fixed | 9.51 | 0.010 | 10.10 | 10.12 | 10.23 (23.71 / 25.42) | 26.34 | 132.4 |
| `D3_Dyn_500K_10Hz` | Event | 1.05 | 0.013 | 2.76 | 2.80 | 2.93 (15.11 / 17.17) | 101.75 | 413.2 |
| `D3_Dyn_500K_10Hz` | Fixed | 5.13 | 0.011 | 6.30 | 6.33 | 6.44 (19.67 / 22.86) | 21.51 | 509.4 |
| `D4_Dyn_1M_10Hz` | Event | 2.33 | 0.015 | 4.80 | 4.86 | 5.04 (15.35 / 18.34) | 103.62 | 214.4 |
| `D4_Dyn_1M_10Hz` | Fixed | 6.45 | 0.013 | 8.66 | 8.73 | 8.91 (20.77 / 25.73) | 18.14 | 204.2 |
| `D5_Dyn_1M_30Hz` | Event | 0.81 | 0.013 | 2.58 | 2.63 | 2.75 (16.23 / 18.52) | 36.15 | 87.7 |
| `D5_Dyn_1M_30Hz` | Fixed | 11.18 | 0.012 | 12.87 | 12.91 | 13.04 (27.77 / 32.18) | 28.50 | 84.4 |
| `D6_KITTI_07` | Event | 0.85 | 0.011 | 1.66 | 1.70 | 1.82 (14.21 / 16.80) | 105.15 | 127.5 |
| `D6_KITTI_07` | Fixed | 9.03 | 0.010 | 9.80 | 9.84 | 9.95 (24.25 / 29.30) | 25.53 | 133.2 |
| `D8_CamMotion_1M_10Hz` | Event | 3.90 | 0.014 | 6.34 | 6.40 | 6.58 (14.56 / 17.17) | 13.97 | 213.6 |
| `D8_CamMotion_1M_10Hz` | Fixed | 6.62 | 0.013 | 8.89 | 8.95 | 9.13 (21.01 / 25.55) | 17.78 | 205.1 |

- \*`steady_clock_allow_process_events` 기준.

---

## 4. 메시지 보존(`rx == submitted + snap_replaced`) 및 Phase 3.5 미스터리 규명

- **`main` 105/105 실행 결과:** `INVALID_RUNS=0`, `tf_rejected=0`, `busy_skips=0`, `raw_replaced=0`, `validation_errors=0`.
- **`VALID_WITH_DROPS` 15건 전수 분석:** 모든 차이는 `snap_replaced`(Latest-Frame 덮어쓰기)와 정수 단위로 일치했다 (`±1` 측정 경계 in-flight). 예: `D3 bamboviz_fixed r4` (`rx=309, sub=159, snap_r=150`).
- **원인 규명:** 퍼블리셔 로그(`pub_main_D3_Dyn_500K_10Hz.log`)는 `published=5603, actual_hz=10.00, avg_pub_ms=1.587, deadline_miss=0`으로 완전히 일정했으나, 구독 측 수신 간격은 FastDDS Reliable UDP 대용량 분할 전송 재전송/버스트로 2–3건씩 묶여 도착했다. Latest-Frame 슬롯이 이를 백로그 없이 흡수하여 메모리 증가·크래시·`busy_skip`을 방지했다.

---

## 5. 카메라 모션 (`D7–D8`) 및 스트레스 테스트 (`S1–S2`)

| 시나리오 | 모드 | `n` | CPU% (Mean ± 95% CI) | RSS / PSS (MiB) | FPS | `rx` / `sub` / `snap_r` | `cb→submit` Med (ms) |
|---|---|---:|---:|---:|---:|---:|---:|
| `D7_CamMotion_1M_Static` | Event | 5 | 16.01 ± 0.66% | 253.7 / 153.3 | 59.82 | 0 / 0 / 0 | 13.33 |
| `D7_CamMotion_1M_Static` | Fixed | 5 | 15.75 ± 0.39% | 253.8 / 153.4 | 59.74 | 0 / 0 / 0 | 15.63 |
| `D8_CamMotion_1M_10Hz` | Event | 5 | 21.31 ± 0.89% | 326.1 / 224.9 | 61.30 | 308.0 / 305.2 / 2.8 | 6.58 |
| `D8_CamMotion_1M_10Hz` | Fixed | 5 | 21.00 ± 1.50% | 327.1 / 226.8 | 59.22 | 308.0 / 307.0 / 1.0 | 9.13 |
| `S1_Static_5M` (80 MB latched) | Event | 4* | **1.74 ± 0.23%** | 616.4 / 395.4 | 0.00 | 0 / 0 / 0 | 25.45 |
| `S1_Static_5M` (80 MB latched) | Fixed | 5 | 16.35 ± 0.81% | 621.2 / 398.2 | 59.81 | 0 / 0 / 0 | 37.53 |
| `S2_Dyn_2M_30Hz` (960 MB/s) | Event | 5 | **37.99 ± 5.62%** | 510.6 / 379.7 | 29.97 | 916.4 / 915.6 / 0.6 | **4.00** |
| `S2_Dyn_2M_30Hz` (960 MB/s) | Fixed | 5 | 48.51 ± 6.40% | 504.4 / 373.4 | 57.83 | 916.2 / 891.0 / 25.2 | 11.13 |

- \*`S1_Static_5M bamboviz_event r1`은 단일 80 MB `TransientLocal` FastDDS 분할 전송이 20 s ready 타임아웃을 초과해 `invalid_runs.csv`에 투명하게 보존했다 (`n=4` 유효 집계).
- RViz2의 `D7–D8` 자동 연속 Orbit은 `xdotool` 미설치 및 CLI 카메라 옵션 부재로 `N/A` 처리했다.

---

## 6. 시작 시간 및 외부 Xlib 시각 최신성 검증

- **창 표시 시간 (Window Visible, `n=5` 평균):** `bamboviz` **`318–342 ms`** vs `rviz2` **`701–759 ms`** (**약 `2.1×–2.2×` 빠름**).
- **외부 Xlib 시각 최신성 (별도 실행, 10 Hz / 100K pts / 10 s, `>41 Hz` 캡처):**
  - `bamboviz_event`: `414` caps (`41.38 Hz`), **`100` transitions (`10.00 Hz`)**, med gap `97.5 ms`
  - `bamboviz_fixed`: `422` caps (`42.16 Hz`), **`100` transitions (`9.99 Hz`)**, med gap `95.9 ms`
  - `rviz2`: `420` caps (`41.99 Hz`), **`100` transitions (`10.00 Hz`)**, med gap `95.2 ms`
- **해석:** 100K@10 Hz에서 세 대상 모두 100/100 프레임이 실제로 화면에 갱신되었음을 외부 픽셀 관측으로 확인했다. 단, 대용량(1M@30 Hz)에서의 RViz2 내부 드롭 여부는 블랙박스 원칙상 관측 불가한 제한사항으로 남긴다.

---

## 7. 알려진 제한사항 및 정직한 범위

1. BamboUI 3D 뷰포트(`1227×720`, 접힌 사이드바 버튼 영역 `53 px`)와 RViz2 창(`1280×720`) 사이에 약 `4%` 가로 폭 차이가 존재한다.
2. 단일 80 MB `TransientLocal` 메시지(`S1_Static_5M`)는 기본 FastDDS UDP 설정에서 간헐적 초기 전송 타임아웃이 발생한다.
3. GPU 실실행 시간(`wgpu::TimestampQuery`)은 통합 `ExternalDawnSurface` 경로에서 미계측(`N/A`)이며, `cb_to_gpu_done_ms`는 `AllowProcessEvents` 폴링 기반이다.
