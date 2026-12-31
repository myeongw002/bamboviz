# 23. Phase 3.5 종합 요약 및 최종 판정

## 1. 최종 기술 판정: **`CONDITIONAL GO`**

현재 `bamboviz` 아키텍처(C++20 + BamboUI + Dawn/Vulkan 공유 디바이스 + `bamboviz_ros2` 분리)는 **정확성·대용량 처리 성능·메모리 안전성** 측면에서 Phase 4 확장을 진행할 충분한 기술적 완성도를 입증했다.
다만 아래 **3가지 조건**을 Phase 4 진입 전후에 해소해야 하므로 `GO`가 아닌 **`CONDITIONAL GO`**로 판정한다.

1. **60 Hz 고정 폴링 기준선(`~11.7%` CPU) 제거**: 현재 ROS2 모드에서 새 데이터 없이도 매 틱 전체 BamboUI 레이아웃·페인트·제출을 수행해 정적/경량 씬(`Static_1M_Once`, `100K@10Hz`, `KITTI 123K`)에서 RViz2보다 CPU가 높다. 이벤트 기반 dirty-frame repaint로 전환하면 양쪽 모두에서 RViz2를 앞설 수 있다.
2. **30분(1800초) 연속 Soak 및 `static_1m` Soak 완료**: 현재 `dynamic_1m_10hz` 181초(`+0.058 MiB/min`), `kitti_seq07` 180초, `idle` 45초, `static_1m` 0초(조기 종료)만 검증되었으므로 무인 30분 Soak 확인이 남아 있다.
3. **정적 합성 씬 X11 캡처 아티팩트 & 퍼블리셔 종료 가드 정리**: `1280x720_100.png`/`native_auto.png`의 백킹스토어 겹침 및 `bamboviz_kitti_publisher` `SIGTERM` 시 `RCLError` 종료 메시지 정리.

## 2. 핵심 연구 질문 10개에 대한 근거 기반 답변

| # | 연구 질문 | 답변 | 근거 수준 | 핵심 수치 / 문서 |
|---|---|---|---|---|
| 1 | RViz2 대비 CPU 사용량이 약 20배 낮게 측정된 이유는? | BamboUI 패치의 양자화 틱 + 1 ms 조기 wake 버그로 `m_next_animation_time = INFINITY`가 고착되어 **19.2초 동안 3프레임(`0.053 FPS`, `unique=1`)** 만 그렸기 때문 | **Verified Fact** | [`docs/17`](17_ros2_bottleneck_analysis.md), [`docs/20`](20_rviz2_fair_comparison.md) |
| 2 | 두 프로그램이 실제로 동일한 양의 데이터를 처리했는가? | Phase 3은 **아니오**(`0.053 FPS` 정체 + QoS 불일치). Phase 3.5 공정 비교에서는 `Reliable`, `incompatible=0`, `busy_skips=0`, 실제 출력 `34.2 / 62.5–62.9 / 117.5 FPS`를 확인. 단, RViz2 내부 수신·FPS는 블랙박스 한계로 외부 캡처(`0.14 Hz`)까지 정성 확인 | **Measured Result** / **Known Limitation** | [`docs/20`](20_rviz2_fair_comparison.md), [`visual_freshness.csv`](../../../results/phase_3_5/rviz2/visual_freshness.csv) |
| 3 | 실제 ROS2 수신 주기가 Publisher 설정 주기보다 낮은 원인은? | 기본 FastDDS SHM 세그먼트가 **`537 KB`** 로 고정되어 `16 MB` `PointCloud2`가 **UDPv4 단편화로 폴백**하며, `BestEffort`에서 커널 `rmem_max=4 MiB` 한계로 20–47% 드롭 발생. `Reliable`에서는 **100.0%** 수신(`9.997 / 29.99 Hz`) | **Verified Fact** / **Measured Result** | [`docs/17`](17_ros2_bottleneck_analysis.md), [`dds_qos_matrix.csv`](../../../results/phase_3_5/dds/dds_qos_matrix.csv) |
| 4 | 수신→화면 표시 주요 병목은? | (1) FastDDS UDPv4 직렬화/전송(`publish()` `0.86 → 2.32 ms`), (2) `bamboviz` **60 Hz 고정 GUI 폴링 기준선(`~11.7%` CPU)**. 파싱(`0.03 ms`), TF2(`0.03 ms`), GPU 렌더(`0.01–0.22 ms`), `Sync2` 업로드(`0.94 ms`)는 극히 빠름 | **Measured Result** | [`docs/17`](17_ros2_bottleneck_analysis.md), [`docs/20`](20_rviz2_fair_comparison.md) |
| 5 | Async Staging이 Sync Staging보다 유리한가? | **아니오**. Fenced(2 in-flight) 조건에서 `SyncStagingDoubleBuffer`(`0.943 / 1.802 ms`)와 `AsyncStagingDoubleBuffer`(`1.043 / 1.796 ms`)는 동등하며, 기존 `655 ms` 스톨은 Unfenced 큐 포화가 원인이었음. 결정적 자원 안전성 및 메모리 절약(`-30.5~61.0 MiB` vs Triple)으로 **`SyncStagingDoubleBuffer`** 기본 채택 | **Measured Result** / **Verified Fact** | [`docs/18`](18_gpu_buffer_validation.md), [`standalone_matrix.csv`](../../../results/phase_3_5/gpu_buffers/standalone_matrix.csv) |
| 6 | TF Transform과 PointCloud의 시간적 일관성이 유지되는가? | 수정 후 **예**. `tf_ok==false` 시 Identity 차단·이전 유효 클라우드 유지, `ExactTimestamp` 기본/`BoundedWait` 전용 스레드/`LatestFallback` opt-in, `subscription_epoch_` vs `frame_epoch_` 분리 — **TF 12/12 + Topic Switching 유출 0건** | **Verified Fact** | [`docs/15`](15_correctness_audit.md), [`correctness_audit.log`](../../../results/phase_3_5/correctness/correctness_audit.log) |
| 7 | GPU Upload 실패 시 잘못된 데이터가 표시될 가능성이 있는가? | 수정 후 **아니오**. `ActiveCloudState` 원자적 커밋(`commit_point_cloud()`)으로 Busy Skip/Alloc Fail/BindGroup Fail/Invalid Layout 강제 주입 시에도 GPU Readback 픽셀 기준 이전 상태(`red=2454 / blue=0`) **100% 보존** | **Verified Fact** | [`docs/15`](15_correctness_audit.md), `test_correctness_audit` |
| 8 | 메모리 사용량이 장시간 실행에서 안정적인가? | **단기(3분) 동적 안정**, **30분 미검증**. `dynamic_1m_10hz` 181 s `+0.058 MiB/min`, `kitti_seq07` 1회차 `+0.218 MiB/min`(리사이즈 후 `+0.000 MiB/min`), ASan/UBSan/TSan 자체 코드 오류 **0건**. **30분(1800 s) 연속 및 `static_1m` Soak는 Unverified** | **Measured Result** / **Unverified Assumption** | [`docs/21`](21_memory_stability.md), [`soak_dynamic_1m_10hz.csv`](../../../results/phase_3_5/stability/soak_dynamic_1m_10hz.csv) |
| 9 | 실제 64채널 KITTI 주행에서도 성능이 유지되는가? | **예**. Seq `00/01/05/07` 모두 `rx/up/uniq = 9.4–9.7 Hz`, `gpu = 0.010–0.021 ms`, `parse/tf = 0.022–0.029 ms`, `cb→submit med = 0.21–0.30 ms`, `f64_vs_f32_max_err < 5.5e-6`, `busy_skip = 0` | **Measured Result** | [`docs/19`](19_kitti_sequence_validation.md), [`kitti_sequences.csv`](../../../results/phase_3_5/kitti/kitti_sequences.csv) |
| 10 | 현재 아키텍처가 RViz2 대비 실질적 성능 이점을 제공하는가? | **대용량 동적 1M에서 압도적 우위, 정적/경량 60 Hz에서는 기준선 개선 필요**. `1M@10Hz(60Hz)` **2.75×↓ CPU / 1.32×↓ PSS**, `1M@30Hz(60Hz)` **4.17×↓ CPU / 1.55×↓ PSS**, 한계 CPU 비용 **8.6×↓** (`+0.355` vs `+3.034 %CPU/M-pt·s`). 반면 `Static_1M_Once`(60Hz)는 RViz2 `3.33%` vs `11.97%` | **Measured Result** | [`docs/20`](20_rviz2_fair_comparison.md), [`rviz2_fair.csv`](../../../results/phase_3_5/rviz2/rviz2_fair.csv) |

## 3. 문서 및 산출물 맵
- **Phase 3.5 보고서**:
  - [`docs/15_correctness_audit.md`](15_correctness_audit.md) — TF2/Epoch/Atomic Commit 감사 및 GPU Readback
  - [`docs/16_message_tracking.md`](16_message_tracking.md) — T1–T12 Clock Domain 추적 및 회계
  - [`docs/17_ros2_bottleneck_analysis.md`](17_ros2_bottleneck_analysis.md) — `0.053 FPS` 버그 규명, Publisher 감사, Ablation C2–C6, DDS/QoS
  - [`docs/18_gpu_buffer_validation.md`](18_gpu_buffer_validation.md) — 5종 버퍼 전략 Fenced 비교 및 `SyncStagingDoubleBuffer` 확정
  - [`docs/19_kitti_sequence_validation.md`](19_kitti_sequence_validation.md) — 실제 64ch KITTI Odometry `00/01/05/07` 검증
  - [`docs/20_rviz2_fair_comparison.md`](20_rviz2_fair_comparison.md) — 공정한 RViz2 비교 및 Phase 3(`docs/14`) 정정
  - [`docs/21_memory_stability.md`](21_memory_stability.md) — 180 s Soak 및 ASan/UBSan/TSan 결과
  - [`docs/22_startup_analysis.md`](22_startup_analysis.md) — `libX11` 기동 최적화 (`411.59 → 252.40 ms` ROS2)
- **그래프 16종**: `results/phase_3_5/plots/01_*.png` ~ `16_*.png` ([`scripts/plot_phase35.py`](../../../scripts/plot_phase35.py))

## 4. 미검증 항목 및 알려진 한계
- **Unverified**: 30분(1800 s) 연속 Soak, `static_1m` Soak(0 s 조기 종료), `rmw_cyclonedds_cpp` 비교(미설치), RViz2 내부 FPS/지연/OpenGL 프로세스별 VRAM(`N/A`), `T13` 실제 Present 시각(`N/A`), GUI/Dawn 대상 ASan/TSan, KITTI 30–60초 데모 영상(`ffmpeg` 미설치).
- **Known Limitation**: X11 `import -window`의 RViz2 OpenGL 캡처 지연(`~7 s/장`)으로 외부 신선도 정량 비교 불가; 정적 합성 씬 스크린샷(`1280x720_100.png`, `native_auto.png`) 백킹스토어 겹침; FastDDS 기본 SHM `537 KB` 한계; `bamboviz_kitti_publisher` `SIGTERM` 종료 시 `RCLError`.
