# 14. RViz2 최초 블랙박스 비교 벤치마크

> **Clean-room 준수**: RViz2 내부 소스코드는 전혀 열람하지 않았으며, `/opt/ros/jazzy/bin/rviz2` 실행 파일과 공개 `.rviz` YAML 설정 포맷만 사용한 순수 블랙박스 비교입니다.

## 1. 실험 조건 및 통제 항목
- **시스템**: Ubuntu 24.04 LTS, NVIDIA GeForce RTX 5070 (Driver `595.99.02`), ROS2 Jazzy (`rmw_fastrtps_cpp`)
- **공통 조건**:
  - 동일 `bamboviz_test_publisher` (LiDAR Radial 합성 1M `XYZI`, `16 MB/msg`, Static TF `map → lidar_link`)
  - **QoS 완전 일치**: `Reliable / Volatile / Keep Last 5` (`--reliable` + `bamboviz_cmp.rviz`의 `Reliability Policy: Reliable`)
  - 검증: `/tmp/cmp_pub_*.log` 전체에서 `incompatible QoS` 경고 **0건** 확인
  - 고정 프레임 `map`, 1px `Points` / `PointList`, Grid 표시, Dark 배경(`#13161B`)
  - GPU 경쟁 방지: 순차 실행 + **교차 순서** (`r=1,3`: `bamboviz → rviz2`, `r=2`: `rviz2 → bamboviz`)
  - Warm-up `5 s`, 측정 `15 s`, 독립 반복 **`n = 3`** (주의: 초기 권장 조건 30 s 대비 단축된 15 s 측정)
- **Raw Data / Graph**:
  - [rviz2_vs_bamboviz.csv](file:///home/myungw00/PROJECT/bamboviz/results/rviz2_comparison/rviz2_vs_bamboviz.csv)
  - [bamboviz_cmp.rviz](file:///home/myungw00/PROJECT/bamboviz/results/rviz2_comparison/bamboviz_cmp.rviz)
  - [rviz2_vs_bamboviz.png](file:///home/myungw00/PROJECT/bamboviz/results/rviz2_comparison/rviz2_vs_bamboviz.png)

## 2. 정량 비교 결과 (`mean ± std`, `n = 3`)

| 시나리오 | 앱 | Startup (ms) | CPU % (`1 core=100%`) | RAM RSS (MiB) | RAM PSS (MiB) | Sys GPU %* | Sys VRAM (MiB)* |
|---|---|---:|---:|---:|---:|---:|---:|
| **Idle** | `bamboviz` | 427.3 ± 48.4 | 3.04 ± 2.92† | 189.8 ± 29.1 | 124.5 ± 23.4 | 11.7 ± 6.5 | 3392 ± 124 |
| **Idle** | `rviz2` | **140.0 ± 24.1** | 3.93 ± 0.53 | **171.1 ± 0.1** | **103.7 ± 0.0** | 9.0 ± 4.4 | 3540 ± 490 |
| **Static_1M** | `bamboviz` | 412.3 ± 25.0 | **0.96 ± 0.21** | **183.9 ± 8.6** | **117.1 ± 8.7** | 8.7 ± 7.2 | 3687 ± 162 |
| **Static_1M** | `rviz2` | **146.0 ± 39.9** | 7.49 ± 1.18 | 355.2 ± 22.4 | 261.4 ± 22.4 | 11.0 ± 2.7 | 3473 ± 162 |
| **Dynamic_1M_10Hz** | `bamboviz` | 401.0 ± 38.5 | **1.93 ± 0.07** | **219.7 ± 0.1** | **152.8 ± 0.0** | 4.7 ± 0.6 | 3723 ± 0 |
| **Dynamic_1M_10Hz** | `rviz2` | **142.7 ± 30.7** | 47.58 ± 1.20 | 430.9 ± 49.0 | 333.6 ± 49.9 | 8.3 ± 0.6 | 3605 ± 3 |
| **Dynamic_1M_30Hz** | `bamboviz` | 406.7 ± 9.1 | **5.16 ± 1.01** | **250.2 ± 53.2** | **168.2 ± 26.7** | 4.7 ± 0.6 | 3738 ± 27 |
| **Dynamic_1M_30Hz** | `rviz2` | **160.0 ± 27.1** | 103.91 ± 0.10 | 463.9 ± 13.4 | 365.9 ± 13.3 | 7.0 ± 1.0 | 3167 ± 755 |

> † `bamboviz Idle`의 `r2`에서 `cpu=6.33%`, `rss=207.6 MiB` 이상치가 관찰됨 (`r1=0.73% / 156.2 MiB`, `r3=2.07% / 205.5 MiB`; 이벤트 기반 렌더링 특성상 데스크톱/컴포지터 외란 영향으로 추정).  
> \* `nvidia-smi` 기준 **시스템 전체** GPU 사용률 및 VRAM(데스크톱·컴포지터·기타 앱 포함)이며 프로세스별 VRAM이 아님.

### 배수 비교 (`rviz2 / bamboviz`, Startup만 `bamboviz / rviz2`)
| 시나리오 | Startup (`bamboviz/rviz2`) | CPU 절감 (`rviz2/bamboviz`) | RSS 절감 (`rviz2/bamboviz`) | PSS 절감 (`rviz2/bamboviz`) |
|---|---:|---:|---:|---:|
| Idle | 3.05× 느림 | 1.29× | 0.90× (rviz2 우세) | 0.83× (rviz2 우세) |
| Static_1M | 2.82× 느림 | **7.83×** | **1.93×** | **2.23×** |
| Dynamic_1M_10Hz | 2.81× 느림 | **24.61×** | **1.96×** | **2.18×** |
| Dynamic_1M_30Hz | 2.54× 느림 | **20.15×** | **1.85×** | **2.18×** |

![RViz2 vs bamboviz](file:///home/myungw00/PROJECT/bamboviz/results/rviz2_comparison/rviz2_vs_bamboviz.png)

## 3. 공정성 및 해석상 주의사항 (중요)
1. **Viewport 해상도 차이**: `--width 1280 --height 720` 인자를 전달했으나, 모든 `bamboviz_app` 로그에서 실제 렌더링 뷰포트는 **`2639×1515`** (~`4.00M px`, `1280×720`의 **4.34× 픽셀**)였음 (`bamboviz_cmp.rviz`는 `1280×720` 요청). 더 큰 뷰포트 조건에서도 `bamboviz`가 CPU와 RAM에서 큰 우위를 유지함.
2. **측정 불가 항목(`N/A`)**: 블랙박스 방식으로는 RViz2의 내부 Display FPS, 실제 GPU Render Time, Callback→Present 메시지 지연 시간, 표시 데이터 최신성(Data Freshness)을 동일 방식으로 추출할 수 없으므로 CSV에 `N/A`로 기록하고 직접 비교하지 않음.
3. **Startup Time 차이 원인**: `bamboviz`의 stdout 기준 Time-To-First-Frame(TTFF)은 평균 **`336.2 ms`** (`306.3–400.2 ms`, `n=12`)이며, 주 원인은 Dawn Vulkan `device/surface` 초기화(`~160–220 ms`). Mapped X11 창 감지 기준(`IsViewable`)으로는 RViz2가 `140–160 ms`로 약 `2.5–3.1×` 빠름.
4. **기능 범위 및 렌더링 품질 차이**: RViz2는 플러그인 매니저·다양한 Display·다국어/Docking UI 등 풍부한 범용 기능을 로드하고 있어 초기 기능성/기동 구조가 다름. 본 비교는 **단일 PointCloud2 1M 포인트 시각화 워크로드**에 한정된 최초 비교임.
5. **초기 실행에서 수정된 측정 오류**: 1차 시도에서는 `BestEffort` publisher와 RViz2의 `Reliable` 요청 간 QoS 불일치 경고가 발생해 결과를 폐기하고, `--reliable` + `Reliability Policy: Reliable`로 통일해 재측정함. 또한 `smaps_rollup`의 `SwapPss:` 혼입(`awk '/^Pss:/'`) 및 `xwininfo` unmapped helper 창 매칭 버그(`Map State: IsViewable`)를 함께 수정함.

## 4. 종합 평가
- **우수 항목**: `Dynamic_1M_10Hz` CPU **24.6×**, `Dynamic_1M_30Hz` CPU **20.2×** (RViz2는 1코어 이상 포화: `103.9%`), `Static_1M` CPU **7.8×**, RSS/PSS 약 **1.9–2.2×** 절감.
- **부족/개선 항목**: 앱 초기 기동 속도(`401–427 ms` vs `140–160 ms`), `--width`/`--height`와 실제 뷰포트 크기 동기화, RViz2 대비 아직 미구현인 나머지 Display/플러그인 생태계.
