# 16. End-to-End 메시지 추적 및 Pipeline Accounting

## 1. 설계 원칙 (`include/bamboviz/profiling/pipeline_tracker.hpp`)
- 표준 `sensor_msgs/msg/PointCloud2` 메시지 포맷을 **변경하지 않고** 유지한다.
- 테스트 Publisher(`benchmarks/ros2_test_publisher.cpp`)는 `--pub-log <csv>`로 `(pub_seq, ros_stamp_ns, t1_ready_ns, t2_begin_ns, t3_ret_ns, bytes, deadline_miss)`를 동일 호스트 Linux `CLOCK_MONOTONIC`(`std::chrono::steady_clock`) 도메인에 기록한다.
- `PipelineTracker`는 장시간 Soak 테스트에서 메모리가 무한 증가하지 않도록 **고정 크기 링 버퍼(`max_samples = 4096`)**로 동작하며, `Profiler` 역시 `kMaxSamples = 16384` 상한을 적용했다.

## 2. Timestamp & Clock Domain 정의
| 기호 | 시점 | Clock Domain |
|---|---|---|
| `T0` | Sensor Acquisition (외부 센서) | `N/A` (합성/오프라인 KITTI) |
| `T1` | Publisher Message Ready | `SteadyClock` |
| `T2` | `publish()` Begin | `SteadyClock` |
| `T3` | `publish()` Return | `SteadyClock` |
| `T4` | Subscriber Callback Begin | `SteadyClock` |
| `T5` | Worker Processing Begin | `SteadyClock` |
| `T6` | PointCloud2 Parsing Completed | `SteadyClock` |
| `T7` | TF2 Transform Resolved | `SteadyClock` |
| `T8` | Snapshot Ready | `SteadyClock` |
| `T9` | GPU Upload Begin | `SteadyClock` |
| `T10` | GPU Upload CPU Return | `SteadyClock` |
| `T11` | Render Command Submission | `SteadyClock` |
| `T12` | GPU Completion / Readback | `SteadyClock` / `GpuTimestamp` |
| `T13` | Actual Presentation | `N/A` (Headless/Compositor 제약) |

> 서로 다른 Clock Domain(`ROS Time` vs `System Clock` vs `Steady Clock`)은 보정 없이 직접 차감하지 않는다.

## 3. 단계별 카운터 및 회계 식
- **Publisher**: `published`, `actual_hz`, `avg_pub_ms`, `max_pub_ms`, `deadline_miss`, `pub_cpu_pct`, `pub_rss_mb`
- **Subscriber (`Ros2Stats`)**: `received_count`, `unique_received_count`, `duplicate_stamp_count`, `accepted_count`, `epoch_discarded_count`, `bytes_received`
- **Worker (`Ros2Stats`)**: `replaced_count`, `parse_started_count`, `parse_completed_count`, `invalid_count`, `tf_exact_count`, `tf_fallback_count`, `tf_rejected_count`, `snap_replaced_count`
- **GPU Upload (`PointCloudBuffer`)**: `upload_attempts`, `successful_uploads`, `busy_skipped_uploads`, `allocation_failures`, `buffer_recreations`
- **Rendering**: `rendered_frames`, `unique_ros_rendered`
- **보존 법칙**:
  `Input + Initial_Inflight = Output + Dropped + Final_Inflight`
  DDS 계층에서 `publish()` 반환 후 Subscriber에 도달하지 못한 패킷(`BestEffort` 루프백 드롭 등)은 관측 불가 구간이므로 **`Unknown (DDS Transport)`**으로 분류한다.

## 4. 검증 상태
- **Verified Fact**: `Ablation_1M_10Hz / 30Hz (Reliable)`에서 `published(80/240) = rx_count(80/240) = tf_exact(80/240) = upload_success(80/240) = unique_rendered(80/240)`, **손실 0건(완벽한 회계 일치)**.
- **Known Limitation**: `T13` 실제 화면 Present 완료 시각 및 별도 DDS 내부 큐 잔량(`Unknown Drop`)은 공개 ROS2 API 범위 밖이므로 측정 불가(`N/A`).
