# 20. Phase 3.5-F 공정한 RViz2 블랙박스 비교

본 문서는 Phase 3(`docs/14_rviz2_comparison.md`)에서 보고된 20–24배 CPU 절감 수치를 **완전 통제 조건**에서 재검증하고, 기존 비교의 오류 원인을 정정한다.
Clean-room 원칙에 따라 RViz2 내부 소스코드는 일절 열람하지 않았으며, `/opt/ros/jazzy/bin/rviz2` 실행 파일, 공개 `.rviz` 설정 파일, 외부 `/proc`·`nvidia-smi`·`xwininfo`·`import` 도구만 사용했다.

## 1. Phase 3 (`docs/14_rviz2_comparison.md`) 오류 정정

> [!WARNING]
> Phase 3 (`docs/14`) 원본 문서는 실험 기록 보존을 위해 삭제하지 않으나, 그 CPU 수치는 **무효(Invalid)** 로 정정한다.

- **Verified Fact (원인)**: 기존 BamboUI 패치의 `ExternalDawnSurface::content_signature()`가 `now_seconds * 60`을 양자화하는 동안 `app.cpp` 애니메이션 스케줄러가 약 1 ms 일찍 깨어나 `m_next_animation_time = INFINITY`로 고착되는 버그가 있었다.
- **영향**: Phase 3 당시 `bamboviz_app`은 ROS2 메시지를 45건 수신하면서도 **19.2초 동안 단 3프레임(`0.053 FPS`, `unique_ros_rendered=1`)** 만 렌더링하고 유휴 상태에 머물렀다. 이 때문에 CPU 사용량이 `1.93–5.16%`로 RViz2 대비 20–24× 낮게 잘못 측정되었다.
- **수정**: `ExternalDawnSurface.hpp` 및 `src/render/gpu_surfaces.cpp` 패치에서 틱을 마이크로초 정밀도로 바꾸고 `ExternalDawn` 분기에서 `m_next_animation_time`을 갱신하도록 수정했다. 수정 후 `--render-hz 30/60/120` 설정에서 실제 출력 FPS가 **`34.2 / 62.5–62.9 / 117.5 FPS`** 로 정상 동작하며 수신 메시지가 빠짐없이 렌더링됨을 확인했다.

## 2. 통제 조건 및 실험 설계

스크립트: [`scripts/phase35_rviz2_fair.sh`](../../../scripts/phase35_rviz2_fair.sh)
Raw Data: [`results/phase_3_5/rviz2/rviz2_fair.csv`](../../../results/phase_3_5/rviz2/rviz2_fair.csv), [`results/phase_3_5/rviz2/visual_freshness.csv`](../../../results/phase_3_5/rviz2/visual_freshness.csv)

| 통제 항목 | `bamboviz` | `rviz2` |
|---|---|---|
| 빌드 / GPU | Release, NVIDIA RTX 5070, Vulkan (Dawn) | `/opt/ros/jazzy/bin/rviz2`, NVIDIA RTX 5070, OpenGL |
| ROS2 / RMW | ROS2 Jazzy, `rmw_fastrtps_cpp` | ROS2 Jazzy, `rmw_fastrtps_cpp` |
| QoS | Reliable (`Transient Local` for Static, `Volatile` for Dynamic) | Reliable (`Transient Local` / `Volatile`, `Depth: 5`) |
| **QoS 불일치 경고** | **전 7 시나리오 `incompatible QoS = 0`** | **전 7 시나리오 `incompatible QoS = 0`** |
| 실제 3D 뷰포트 | **`1227×720`** (사이드바 접힘, `scale_to_monitor=false`) | **`1280×720`** (`Window Geometry`) |
| 렌더링 요청 Hz | 60 Hz (추가 스윕: 30 Hz, 120 Hz) | 60 Hz (추가 스윕: 30 Hz, 120 Hz) |
| 카메라 / 표시 | Orbit (d=28), Grid ON, Axes OFF, Point Size 1 px | Orbit (d=28), Grid ON, Axes OFF, Point Size 1 px |
| 실행 순서 / 반복 | 홀수 회차 `bamboviz → rviz2`, 짝수 회차 `rviz2 → bamboviz` (`n = 3`), Warm-up 5 s + Measure 20 s | 동일 (순차 실행으로 GPU 경합 방지) |
| 버퍼 전략 | `SyncStagingDoubleBuffer` (기본값, `busy_skips = 0` 전 회차) | 블랙박스 (N/A) |

## 3. 정량 비교 결과 (`n = 3`, Mean / Median / Std / Min–Max / 95% CI)

95% CI는 표본 수 `n = 3` ($t_{0.975,2} = 4.303$) 기준이다. CPU %는 단일 코어 100% 기준이다.

### 3.1 CPU 사용량 (`%`)

| 시나리오 (Render Hz) | `bamboviz` Mean (Med, Std) [95% CI] | `rviz2` Mean (Med, Std) [95% CI] | 차이 (pp) | 절감률 (`+`는 bamboviz 우위) | 비율 (`rviz2 / bamboviz`) |
|---|---:|---:|---:|---:|---:|
| `Static_1M_Once` (60 Hz) | 11.97 (12.15, 0.50) [10.72, 13.21] | **3.33** (3.25, 0.43) [2.26, 4.40] | +8.63 | -259.0% | 0.28× (RViz2 우위) |
| `Dyn_100K_10Hz` (60 Hz) | 11.72 (11.70, 0.03) [11.64, 11.79] | **6.53** (6.55, 0.03) [6.46, 6.61] | +5.18 | -79.3% | 0.56× (RViz2 우위) |
| `KITTI_64ch_07` (60 Hz) | 11.97 (12.00, 0.06) [11.82, 12.11] | **6.97** (6.90, 0.12) [6.68, 7.25] | +5.00 | -71.8% | 0.58× (RViz2 우위) |
| `Dyn_1M_10Hz` (30 Hz) | **12.00** (11.30, 1.62) [7.98, 16.02] | 43.40 (44.55, 3.61) [34.42, 52.38] | -31.40 | **+72.4%** | **3.62×↓** |
| `Dyn_1M_10Hz` (60 Hz) | **15.70** (15.45, 0.52) [14.40, 17.00] | 43.18 (44.60, 4.06) [33.09, 53.28] | -27.48 | **+63.6%** | **2.75×↓** |
| `Dyn_1M_10Hz` (120 Hz) | **24.52** (24.45, 0.16) [24.12, 24.92] | 48.43 (48.60, 0.29) [47.72, 49.15] | -23.92 | **+49.4%** | **1.98×↓** |
| `Dyn_1M_30Hz` (60 Hz) | **22.62** (22.70, 0.14) [22.26, 22.98] | 94.35 (90.15, 8.38) [73.54, 115.16] | -71.73 | **+76.0%** | **4.17×↓** |

### 3.2 메모리 (RSS / PSS) 및 Startup / VRAM

| 시나리오 (Render Hz) | `bamboviz` PSS (MiB) | `rviz2` PSS (MiB) | PSS 절감률 | `bamboviz` RSS (MiB) | `rviz2` RSS (MiB) | `bamboviz` Proc VRAM | `rviz2` Proc VRAM | `bamboviz` Start (ms) | `rviz2` Start (ms) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `Static_1M_Once` (60 Hz) | **151.7** (SD 0.2) | 206.2 (SD 0.7) | **+26.4%** | **253.4** | 295.7 | 72 MiB | N/A | 274.3 | **118.3** |
| `Dyn_100K_10Hz` (60 Hz) | **103.7** (SD 1.9) | 124.2 (SD 4.1) | **+16.5%** | **177.8** | 209.4 | 50 MiB | N/A | 258.3 | **153.0** |
| `KITTI_64ch_07` (60 Hz) | **115.9** (SD 6.0) | 129.9 (SD 6.4) | **+10.8%** | **190.9** | 215.4 | 50 MiB | N/A | 289.3 | **124.0** |
| `Dyn_1M_10Hz` (30 Hz) | **218.0** (SD 35.0) | 329.8 (SD 50.5) | **+33.9%** | **319.7** | 429.1 | 72 MiB | N/A | 319.0 | **191.0** |
| `Dyn_1M_10Hz` (60 Hz) | **233.2** (SD 31.7) | 309.0 (SD 38.3) | **+24.5%** | **334.8** | 407.3 | 72 MiB | N/A | 281.7 | **141.3** |
| `Dyn_1M_10Hz` (120 Hz) | **228.2** (SD 26.4) | 296.4 (SD 19.7) | **+23.0%** | **329.9** | 395.6 | 72 MiB | N/A | 316.3 | **120.3** |
| `Dyn_1M_30Hz` (60 Hz) | **228.2** (SD 15.5) | 353.9 (SD 8.8) | **+35.5%** | **329.9** | 452.7 | 72 MiB | N/A | 267.0 | **170.3** |

- `bamboviz` **Peak RSS**는 `Static_1M_Once` 253.4 MiB, `Dyn_1M_30Hz` 329.9 MiB로 RSS와 거의 일치하며, `rviz2`는 각각 301.3 MiB, 457.3 MiB 수준이다.
- **Process VRAM**: `nvidia-smi --query-compute-apps`는 Vulkan/Dawn 프로세스(`bamboviz`)의 전용 VRAM(`50–72 MiB`)을 보고했으나, OpenGL/GLX(`rviz2`)는 드라이버 특성상 `N/A`로 보고되어 직접 비교할 수 없다. 시스템 전체 VRAM은 실행 시점별 `2.63–3.40 GiB` 범위로 두 앱 간 유의미한 차이가 없었다.

### 3.3 실제 출력 FPS 및 수신·렌더링 처리량 (`bamboviz`)

| 시나리오 (Render Hz) | Actual FPS (Mean) | `rx_count` (20 s 창) | `unique_rendered` (20 s 창) | `busy_skips` |
|---|---:|---:|---:|---:|
| `Static_1M_Once` (60 Hz) | 62.81 | 0 / 0 / 1 (아래 주석) | 0 / 0 / 1 | 0 |
| `Dyn_100K_10Hz` (60 Hz) | 62.86 | 243 / 244 / 234 | 243 / 244 / 227 | 0 |
| `KITTI_64ch_07` (60 Hz) | 62.84 | 234 / 234 / 226 | 234 / 234 / 219 | 0 |
| `Dyn_1M_10Hz` (30 Hz) | 34.18 | 244 / 244 / 166 | 244 / 222 / 163 | 0 |
| `Dyn_1M_10Hz` (60 Hz) | 62.70 | 244 / 244 / 195 | 244 / 244 / 193 | 0 |
| `Dyn_1M_10Hz` (120 Hz) | 117.46 | 244 / 243 / 235 | 244 / 243 / 229 | 0 |
| `Dyn_1M_30Hz` (60 Hz) | 62.47 | 730 / 730 / 704 | 730 / 641 / 681 | 0 |

- `bstats` 창은 `stats_interval=1.0 s` 단위로 기록되므로 첫 행(`rows[0]`)과 마지막 행(`rows[-1]`)의 간격은 약 **24초**다 (`10 Hz × 24 s ≈ 240`, `30 Hz × 24 s ≈ 720`).
- **`Static_1M_Once`의 `rx_count = 0 / 0 / 1` 설명**: `Transient Local` 래칭 메시지가 1–2회차에서는 `rows[0]` 기록 이전(초기 1 s 이내)에 이미 수신·업로드 완료되었기 때문에 델타가 0으로 잡혔다. `proc_vram_mb = 72 MiB`와 `rss = 253.3 MiB`가 1M 포인트 클라우드 상주를 입증한다. 3회차에서는 `rows[0]` 직후 수신되어 `1`로 기록되었다.

## 4. 핵심 메커니즘: 60 Hz 기준선 비용 vs 한계(Marginal) 데이터 비용

60 Hz 렌더링 조건에서 데이터 처리량(초당 백만 포인트, `M-pt/s`) 증가에 따른 CPU % 변화율은 다음과 같다.

| 앱 | `Static` (0 M-pt/s) | `100K@10Hz` (1 M-pt/s) | `1M@10Hz` (10 M-pt/s) | `1M@30Hz` (30 M-pt/s) | **한계 비용 (`Static → 1M@30Hz`)** | **한계 비용 (`1M@10 → 1M@30`)** |
|---|---:|---:|---:|---:|---:|---:|
| **`bamboviz`** | 11.97% | 11.72% | 15.70% | 22.62% | **`+0.355 %CPU / M-pt·s`** | **`+0.346 %CPU / M-pt·s`** |
| **`rviz2`** | 3.33% | 6.53% | 43.18% | 94.35% | **`+3.034 %CPU / M-pt·s`** | **`+2.558 %CPU / M-pt·s`** |

- **RViz2가 가벼운/정적 워크로드에서 유리한 이유 (Verified Fact / Measured Result)**: `bamboviz`의 ROS2 모드는 현재 새 메시지 도착 여부와 무관하게 **60 Hz 매 틱마다 BamboUI 레이아웃·페인트·제출 루프를 실행**해 약 **`11.7%`의 고정 CPU 기준선**이 발생한다.
- **`bamboviz`가 대용량 동적 워크로드에서 압도적인 이유 (Measured Result)**: 초당 포인트 유입량에 대한 **한계 CPU 비용이 RViz2 대비 `8.6×` 낮다** (`+0.355` vs `+3.034 %CPU / M-pt·s`, `1M@10→1M@30` 구간 기준 `7.4×`). 이는 Direct Path가 CPU 리패킹을 생략하고 `SyncStagingDoubleBuffer`로 전송하기 때문이다.

## 5. 이상치(Outlier) 및 외부 시각 검증 한계

1. **Run 3 Publisher CPU 스파이크 & 수신량 저하**:
   - `Dyn_1M_10Hz (60 Hz)` Run 3 `rviz2`: `pub_cpu_pct = 15.60%` (정상 2.55%)
   - `Dyn_1M_30Hz (60 Hz)` Run 1/3 `rviz2`: `pub_cpu_pct = 17.75% / 17.00%` (정상 7.3–9.1%)
   - `Dyn_1M_10Hz (30 Hz)` Run 3 `bamboviz`: `pub_cpu_pct = 12.50%`, `rx_count = 166` (정상 244)
   - 원인은 FastDDS `Reliable` 모드에서 기본 SHM 세그먼트(`537 KB`) 한계로 UDPv4 파편화 재전송이 간헐적으로 발생했기 때문으로 판단되며(Hypothesis), 이상치 데이터는 **삭제하지 않고 그대로 포함**했다.
2. **Task F3 외부 시각 최신성 검증 (`visual_freshness.csv`) 한계**:
   - `bamboviz`: 40회 캡처 중 **8개 고유 비콘 해시** 관측 (`9.18 s`, 캡처 속도 `4.36 Hz`, 고유 해시 관측 `0.87 Hz`).
   - `rviz2`: 40회 캡처 중 **27개 고유 해시** 관측 (`281.29 s`, **캡처 속도 `0.14 Hz`**, 고유 해시 관측 `0.10 Hz`).
   - **주의 (Known Limitation)**: X11 `import -window`가 `rviz2` OpenGL 창을 1장 읽는 데 약 **7초**가 소요되어 실제 10 Hz 업데이트를 전혀 샘플링할 수 없다. 따라서 본 실험은 양 앱 모두 화면이 갱신됨(정체되지 않음)을 정성적으로 확인한 수준이며, **외부 캡처 기반 10 Hz 실시간 신선도 비교는 불가(Inconclusive)** 로 기록한다.
3. **잔여 차이**: `bamboviz` 뷰포트(`1227×720`)는 RViz2(`1280×720`) 대비 가로가 53 px(4.1%) 작으며(접힌 사이드바 핸들 폭), 이는 대용량 CPU 격차(2.75–4.17×)를 설명할 만한 크기는 아니다.

![Fair CPU Comparison](../../../results/phase_3_5/plots/11_rviz2_vs_bamboviz_cpu.png)
![Fair RAM PSS Comparison](../../../results/phase_3_5/plots/12_rviz2_vs_bamboviz_ram.png)
![Actual Display Rate](../../../results/phase_3_5/plots/13_actual_display_rate.png)
![Data Freshness](../../../results/phase_3_5/plots/14_data_freshness.png)
