# 21. Phase 3.5-G 메모리·안정성 검증 및 Sanitizer 감사

## 1. 메모리 증가 근본 원인 분석 (`Task G1`)
기존 보고에서 관찰된 메모리 이상 현상 3건을 모두 추적·규명했다.

| 기존 이상 현상 | 근본 원인 | 구분 | 조치 및 결과 |
|---|---|---|---|
| **Headless Benchmark RSS `~1.1 GiB`** | CPU-GPU Fence 없이 초당 수천 개의 Command Buffer를 Dawn 대기열에 누적 (`1,109.9 MiB`, `655.05 ms` 스톨) | Allocator / Queue 누적 (버그) | 2 in-flight GPU 프레임 Fence 적용 → **`322.6–429.4 MiB`** (**2.6–3.4× 절감**), `max 3.40–4.61 ms` |
| **Profiler 샘플 벡터 무한 증가 위험** | `Profiler` 내부 `std::vector`가 장시간 실행 시 프레임 수만큼 선형 증가 | 실제 누수 위험 (수정) | `kMaxSamples = 16384` 고정 링 상한 및 `PipelineTracker` `4096` 링 버퍼 적용 |
| **FastDDS Reliable History 메모리** | `KeepLast d1/d5/d10`에 따라 16 MB 메시지 1개분씩 RSS 선형 증가 (`109 → 140 → 155 MiB`) | DDS 풀 / 캐시 동작 | 정상적인 버퍼 보유 (누수 아님). `docs/17_ros2_bottleneck_analysis.md` 참조 |

- Phase 3의 60초 `1M@10Hz` Soak `+6.4 MiB`는 아래 180초 `dynamic_1m_10hz`에서 **`+0.12 MiB` (`+0.058 MiB/min`)** 로 수렴해, 초기 FastDDS/Dawn 풀 워밍업이었음이 확인되었다.

## 2. 연속 실행(Soak) 테스트 결과 (`scripts/phase35_soak.sh 180 5`)

> [!IMPORTANT]
> **실행 시간 고지**: 본 검증에서는 시나리오당 **180초(3분)** 타깃 Soak을 실행했다. **1800초(30분) 연속 실행은 미검증(Unverified)** 상태이며, 재현 명령어는 `bash scripts/phase35_soak.sh 1800 5`이다.

| 시나리오 | 실제 측정 구간 | RSS (`t=30 → end`, Max) | RSS 기울기 (MiB/min) | PSS 기울기 (MiB/min) | Private Dirty 기울기 | CPU % | Threads | FDs | Active GPU Buf | Pending CB | 비고 |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| **`dynamic_1m_10hz`** (`1M@10Hz`, Reliable) | **181 s** (`30..176 s`, `n=30`) | `299.3 → 299.4` (299.4) | **`+0.058`** | **`+0.117`** | **`+0.058`** | 15.4% | `26 → 26` | `191 → 191` | `4` | `0` | `rx=1753 / uniq=1752`, `skip=0`, **안정** |
| **`kitti_seq07`** (64ch, loop) | `10..111 s` (1회차, `n=21`) | `184.5 → 184.9` (184.9) | **`+0.218`** | `+0.166` | `+0.166` | 12.6% | `26 → 26` | `191 → 191` | `4` | `0` | 1회차 완주 평탄 |
| **`kitti_seq07`** (2회차 랩 포함) | `30..136 s` (`n=22`) | `184.8 → 186.8` (186.8) | `+1.093` | `+1.074` | `+1.093` | 12.8% | `26 → 26` | `191 → 191` | `4` | `0` | 115 s 루프 시 최대 스캔 용량 1회 확장 |
| **`kitti_seq07`** (리사이즈 후) | `151..176 s` (`n=6`) | `232.1 → 232.1` (232.1) | **`+0.000`** | **`+0.000`** | **`+0.000`** | 13.8% | `26 → 26` | `200 → 200` | `4` | `0` | **완전 평탄** (`tf_rejected=2` 초기 2프레임만) |
| **`idle`** (`--points 0`) | **45 s** (`30..45 s`, `n=4`) | `156.2 → 156.2` (156.2) | **`+0.000`** | **`+0.000`** | **`+0.000`** | 0.8–1.0% | `26 → 26` | `190 → 190` | `0` | `0` | 외부 창 닫힘으로 45 s 조기 종료 |
| **`static_1m`** (`--points 1M`) | **0 s** | `N/A` (초기 `5.9`) | **Unverified** | **Unverified** | **Unverified** | N/A | N/A | N/A | N/A | N/A | 첫 프레임(`248.27 ms`) 직후 창 닫힘 |

- **`kitti_seq07` 기울기 해석 주의**: 전체 `[30..176 s]` 단순 선형 회귀 기울기(`+21.961 MiB/min` RSS, `+17.771 MiB/min` PSS, `fds 191 → 200`)는 `t = 140–145 s` 시점의 **인터랙티브 사이드바 펼침(`867×720`) 및 창 리사이즈(`1665×1478`, 픽셀 면적 2.7×)** 로 인한 스왑체인/뎁스 텍스처·아틀라스 1회 확장 때문이다(`/tmp/soak_bstats_kitti_seq07.csv` 타임라인으로 확인). 리사이즈 전·후 구간 모두 평탄하며, 누수가 아니다.
- **종료 시 관찰 사항 (`pub_kitti_seq07.log`)**: `SIGTERM` 수신 시 `bamboviz_kitti_publisher`가 `rclcpp::exceptions::RCLError (guard condition context invalid)`를 출력하고 종료됨. 뷰어(`bamboviz_app`)는 정상 종료되었으나, 테스트 퍼블리셔의 시그널 종료 가드는 향후 정리 대상(Known Limitation)으로 기록한다.
- Raw Data:
  - [`results/phase_3_5/stability/soak_dynamic_1m_10hz.csv`](../../../results/phase_3_5/stability/soak_dynamic_1m_10hz.csv)
  - [`results/phase_3_5/stability/soak_kitti_seq07.csv`](../../../results/phase_3_5/stability/soak_kitti_seq07.csv)
  - [`results/phase_3_5/stability/soak_idle.csv`](../../../results/phase_3_5/stability/soak_idle.csv)
  - [`results/phase_3_5/stability/soak_static_1m.csv`](../../../results/phase_3_5/stability/soak_static_1m.csv)

## 3. Sanitizer 검증 결과 (`ASan` / `UBSan` / `TSan`)

`RelWithDebInfo`, `-DBAMBOVIZ_ENABLE_ROS2=ON -DBAMBOVIZ_BUILD_GUI=OFF` 조건으로 임시 빌드(`build_asan`, `build_tsan`, 실행 후 삭제)하여 검증했다.

| Sanitizer | 테스트 타깃 | 자체 코드 오류 | 외부 라이브러리 노이즈/필터 | 결과 | 로그 |
|---|---|---:|---|---|---|
| **ASan + UBSan** (`detect_leaks=1`) | `test_pointcloud2_parser` | **0건** | 없음 | **20/20 PASS** | [`asan.log`](../../../results/phase_3_5/stability/asan.log) |
| **ASan + UBSan** (`detect_leaks=0`) | `test_ros2_integration` | **0건** | FastDDS/rclcpp 메모리 풀 분리 위해 `detect_leaks=0` 적용 | **11/11 PASS** | [`asan.log`](../../../results/phase_3_5/stability/asan.log) |
| **TSan** (`second_deadlock_stack=1`) | `test_ros2_integration` | **0건** | `WARNING: ThreadSanitizer` **0건** | **11/11 PASS** | [`tsan.log`](../../../results/phase_3_5/stability/tsan.log) |

- **미검증 범위**: GUI(`bamboviz_app`) 및 Dawn/Vulkan 드라이버 런타임에 대한 ASan/TSan 빌드, `test_ros2_integration`에서의 `detect_leaks=1` (FastDDS 정적 풀 분리 억제 파일 미작성). 컴파일 시 `dawn/webgpu_cpp.h`의 `-Wstrict-aliasing` 경고는 외부 헤더 기인이다.

![Memory Usage Over Time](../../../results/phase_3_5/plots/15_memory_over_time.png)
