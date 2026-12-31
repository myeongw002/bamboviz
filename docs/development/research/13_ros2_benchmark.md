# 13. Phase 3-D ROS2 실시간 벤치마크 및 안정성 검증

## 1. 실험 환경 및 측정 조건
- **시스템**: Ubuntu 24.04 LTS, NVIDIA GeForce RTX 5070 (Driver `595.99.02`), ROS2 Jazzy (`rmw_fastrtps_cpp`, `net.core.rmem_max=4 MiB`)
- **렌더러**: `bamboviz_ros2_bench` (Release, `1280×720`, `RGBA8Unorm` + `Depth32Float`, `PointList 1px`, `AsyncStagingTripleBuffer`, `TimestampQuery`)
- **실데이터**: `/home/myungw00/PROJECT/kitti_tracking_vlp16/data/reconstructed_scenes/0000/000100/scene_combined.bin` (**1,783,787 points**, read-only)
- **Clock Domain 분리**:
  - `lat_proc_*`, `lat_sub_*`, `lat_gpu_*`: 모두 단일 `std::chrono::steady_clock` 도메인에서 **Callback 수신 시점(`callback_tp`) 기준**으로 측정
  - ROS Header Stamp / System Clock과 직접 차감하지 않음
  - Present 대기 시각은 headless 벤치마크에서 측정 불가하므로 Submission Latency(`cb→submit`)와 GPU Readback 완료 시점(`cb→gpu_done`)까지만 보고
- **Raw Data / Plots**:
  - [ros2_bench.csv](file:///home/myungw00/PROJECT/bamboviz/results/phase_3/ros2_bench.csv)
  - [ros2_throughput.png](file:///home/myungw00/PROJECT/bamboviz/results/phase_3/ros2_throughput.png)
  - [ros2_latency.png](file:///home/myungw00/PROJECT/bamboviz/results/phase_3/ros2_latency.png)
  - [stability_test.log](file:///home/myungw00/PROJECT/bamboviz/results/phase_3/stability_test.log)

## 2. 시나리오별 성능 결과 (`results/phase_3/ros2_bench.csv`)

| 시나리오 | Points | Path | Rx Hz | Upload Hz | Unique Hz | Repl % | Display FPS | GPU (ms) | Parse med (ms) | Upload med (ms) | CPU % | RSS (MiB) | PSS (MiB) | TF 상태 |
|---|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `KITTI_RealScan_10Hz` | 1,783,787 | Direct | 6.0 | 6.0 | 6.0 | 0.0% | 5,202.6 | 0.142 | 0.042 | 1.709 | 18.4% | 1196.3 | 714.4 | OK (Exact Stamp) |
| `Synthetic_100K_10Hz` | 100,000 | Direct | 9.9 | 9.9 | 9.9 | 0.0% | 16,401.0 | 0.032 | 0.026 | 0.083 | 29.1% | 979.3 | 580.0 | OK (Exact Stamp) |
| `Synthetic_500K_10Hz` | 500,000 | Direct | 10.0 | 9.9 | 9.9 | 0.0% | 6,510.9 | 0.116 | 0.027 | 0.385 | 15.7% | 1005.3 | 587.5 | OK (Exact Stamp) |
| `Synthetic_1M_10Hz` | 1,000,000 | Direct | 7.1 | 6.7 | 6.7 | 0.0% | 3,570.5 | 0.223 | 0.036 | 0.984 | 13.6% | 1076.7 | 636.2 | OK (Exact Stamp) |
| `Synthetic_1M_30Hz` | 1,000,000 | Direct | 19.3 | 17.9 | 17.9 | 0.0% | 3,414.3 | 0.224 | 0.039 | 0.972 | 16.2% | 1060.7 | 620.2 | OK (Exact Stamp) |
| `Static_2M` (`0.5 Hz`, Reliable)* | 2,000,000 | Direct | 0.1 | 0.1 | 0.1 | 0.0% | 25,976.6 | 0.019 | 0.041 | 17.513 | 34.7% | 824.5 | 504.2 | OK (Exact Stamp) |
| `Overload_2M_60Hz` | 2,000,000 | Direct | 53.9 | 46.5 | 46.5 | 0.0% | 1,298.7 | 0.411 | 0.045 | 2.747 | 63.4% | 1205.8 | 719.5 | OK (Exact Stamp) |

> \* **`Static_5M` (`80 MB` 단일 메시지) 전송 한계**: 기본 `rmw_fastrtps_cpp` 설정에서 `5,000,000 × 16 B = 80 MB` `PointCloud2` 메시지는 **`ros2 topic hz` 자체에서도 타임아웃(0건 수신)** 되어 `Static_2M` (`32 MB`, `--reliable`)으로 대체 검증함. 시스템 FastDDS 설정은 파괴적 변경 없이 원본 유지.  
> \* `Static_2M`은 `0.5 Hz` 단일 메시지 업로드가 10초 측정 구간 내 1회 발생하여 대부분 프레임이 빈/초기 상태 또는 정적 캐시로 돌아 평균 `gpu=0.019 ms`, `upload_med=17.513 ms`(1회 표본)로 측정됨.  
> \* 모든 시나리오에서 `invalid_msgs = 0`, `tf_rejected = 0`.

![ROS2 Throughput](file:///home/myungw00/PROJECT/bamboviz/results/phase_3/ros2_throughput.png)

## 3. 지연 시간 분석 (Callback `steady_clock` 도메인)

| 시나리오 | `cb→proc` med / P95 (ms) | `cb→submit` med / P95 / P99 / Max (ms) | `cb→gpu_done` med / P95 (ms) |
|---|---:|---:|---:|
| `KITTI_RealScan_10Hz` (1.78M) | 0.079 / 0.289 | 3.248 / 5.035 / 174.089 / 323.829 | 4.758 / 6.678 |
| `Synthetic_100K_10Hz` | 0.064 / 0.110 | 0.312 / 2.165 / 3.717 / 3.921 | 0.525 / 2.930 |
| `Synthetic_500K_10Hz` | 0.063 / 0.089 | 1.336 / 2.058 / 10.254 / 13.399 | 1.878 / 2.772 |
| `Synthetic_1M_10Hz` | 0.074 / 0.242 | 2.369 / 3.706 / 13.003 / 29.503 | 3.316 / 4.633 |
| `Synthetic_1M_30Hz` | 0.078 / 0.107 | 2.340 / 3.488 / 4.812 / 27.633 | 3.396 / 4.586 |
| `Overload_2M_60Hz` | 0.084 / 0.184 | 5.469 / 9.025 / 10.889 / 11.918 | 7.382 / 11.528 |

![ROS2 Latency](file:///home/myungw00/PROJECT/bamboviz/results/phase_3/ros2_latency.png)

### 핵심 병목 및 관찰 사항
1. **Direct Path 파싱은 사실상 0 비용**: 1M~2M 포인트에서도 `parse_med = 0.036–0.045 ms`.
2. **현재 가장 큰 병목은 GPU 데이터 업로드(`0.97–2.75 ms`) 및 DDS 전송**:
   - `1M` 포인트 GPU 렌더링 자체는 `0.22 ms`에 불과하지만, Staging `memcpy` + DMA Copy는 `~0.98 ms` (**렌더 대비 4.4×**).
   - `KITTI_RealScan_10Hz`(28.5 MB) 및 `Synthetic_1M_10Hz`/`30Hz`(16 MB)의 `BestEffort` 루프백 수신율이 `6.0/7.1/19.3 Hz`로 Publisher(`10/10/30 Hz`)보다 낮게 나타남 → FastDDS 기본 루프백 전송/단편화 드롭이 원인.
3. **`replace_pct = 0.0%`**: 렌더 루프(`1,299–16,401 FPS`)가 입력 속도(`6–54 Hz`)보다 훨씬 빠르기 때문에 Worker 슬롯 덮어쓰기(Backpressure drop) 없이 모든 수신 메시지가 표시됨. (`Overload_2M_60Hz`에서는 `rx=53.9 Hz`, `up=46.5 Hz`로 7.4 Hz는 `AsyncStaging` 슬롯 점유로 스킵되어 큐가 누적되지 않음.)

## 4. 안정성 검증 (`results/phase_3/stability_test.log`)
1. **5회 연속 Malformed Parser & ROS2 Integration 반복**:
   - `test_pointcloud2_parser`: **5/5회 0 failures**
   - `test_ros2_integration`: **5/5회 0 failures** (QoS 불일치 감지 경고는 의도된 테스트 케이스)
2. **60초 연속 `1M @ 10Hz` (Reliable) Soak + VmRSS 추적**:
   - `t=10s`: `VmRSS = 1078.8 MiB`, `PSS = 638.3 MiB`
   - `t=20s`: `VmRSS = 1079.9 MiB`, `PSS = 639.4 MiB`
   - `t=30s`: `VmRSS = 1081.4 MiB`, `PSS = 641.0 MiB`
   - `t=40s`: `VmRSS = 1084.0 MiB`, `PSS = 643.6 MiB`
   - `t=50s`: `VmRSS = 1084.6 MiB`, `PSS = 644.1 MiB`
   - `t=60s`: `VmRSS = 1085.2 MiB`, `PSS = 644.7 MiB`
   - 50초 동안 **`+6.4 MiB` 완만 증가 후 둔화(`+2.6 → +0.6 → +0.6 MiB`)**. 측정 결과: `rx=8.1 Hz`, `up=8.1 Hz`, `fps=3,731.4`, `gpu=0.220 ms`, `lat_sub_med=2.40 ms`, `lat_sub_p99=4.18 ms`, `cpu=13.0%`, `invalid=0`, `tf_rejected=0`.
3. **Publisher 중단 & 재시작 (Mid-Stream)**:
   - 1차 Publisher 종료 → 3초 무수신 → 2차 Publisher 재시작 시 크래시/데드락 없이 즉시 복구 (`rx=6.1 Hz`, `uniq=6.0 Hz`, `tf=OK (Exact Stamp)`).
4. **미검증 항목 (정직한 명시)**:
   - **30분 이상 장시간 연속 실행(Soak)**은 이번 단계에서 미실행 (60초만 수행).
   - **ASan / UBSan / TSan** 빌드 검증 미실행 (향후 Phase 4 안정화 단계에서 `+6.4 MiB / 50s` 미세 증가 원인 및 `AsyncStaging` 버퍼 수명 추적 예정).
