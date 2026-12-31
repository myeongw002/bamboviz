# 07. 향후 ROS2 통합 로드맵 (Phase 3+)

## 1. 단계별 개발 계획

```mermaid
flowchart LR
    P0["Phase 0–2 (완료)\n환경·BamboUI 분석\nRendering PoC\nPointCloud Benchmark"]
    P3["Phase 3\nROS2 Jazzy 연동\n& PointCloud2"]
    P4["Phase 4\n핵심 3D Displays\n& TF2 / URDF"]
    P5["Phase 5\n2D Views & Plot\n& rosbag2 / MCAP"]
    P6["Phase 6\nRViz2 블랙박스 비교\n& 연구용 확장"]
    P0 --> P3 --> P4 --> P5 --> P6
```

### Phase 3. ROS2 Jazzy 인터페이스 및 실시간 PointCloud2
- **구현 항목**:
  - `rclcpp` 기반 별도 Executor 스레드 분리 (`Main Thread`: BamboUI+GPU, `ROS2 Thread`: Subscription, `Worker Thread`: Validation/Repacking)
  - Node / Topic 탐색, Message Type 조회, QoS 설정(Reliability, Durability, History, Depth)
  - Topic Frequency (Hz) 및 Bandwidth (MB/s) 실시간 측정
  - **PointCloud2 Direct/Generic Dual-Path**:
    - Direct Path: Little-endian `FLOAT32` x,y,z + 4B 정렬 → 원본 버퍼 직접 업로드 (`point_step` 기반 WGSL 디코딩)
    - Generic Path: Big-endian, 비표준 `datatype`, `row_step` 패딩, 결측 필드 → Worker Thread 리패킹 또는 Compute Shader 정규화
    - Invalid Data 처리: `NaN`, `Inf`, Buffer Bounds, Missing Field 검증
  - Latest-Frame 덮어쓰기 슬롯 및 Backpressure 카운터
- **검증 기준**:
  - 10Hz~30Hz 1M 포인트 `sensor_msgs/msg/PointCloud2` 실시간 퍼블리시 환경에서 Drop율, end-to-end 지연, 장시간(30분+) 메모리 누수 0 검증

### Phase 4. 좌표계 변환 및 핵심 3D Displays
- **구현 항목**:
  - `tf2_ros::Buffer` 연동 및 Fixed Frame 설정
  - Vertex Shader 변환: `p_clip = P * V * T_fixed_sensor * p_sensor` (TF 갱신 시 포인트클라우드 재업로드 0)
  - Display 관리(추가/제거/활성화/속성 설정) 및 JSON/YAML 설정 저장·불러오기
  - Displays: `LaserScan`, `Odometry`, `Path`, `Pose`, `PoseArray`, `Marker`, `MarkerArray`, `TF Tree`, `Camera Frustum`, `URDF Robot Model`
  - 카메라 모드: Orbit / First Person / Top-down / Object Selection (GPU Picking)
- **검증 기준**:
  - TF 트리 변경 및 고속 로봇 이동 시 좌표 정합성 확인, RViz2 공개 사용자 동작과의 기능 일치성 확인

### Phase 5. 2D 시각화 및 Recorded Data (`rosbag2` / `MCAP`)
- **구현 항목**:
  - 2D Views: `Image`, `CompressedImage`, `OccupancyGrid`, IMU Graph, 실시간 Topic Plot/Monitor
  - `rosbag2` / `MCAP` 재생 엔진: Play, Pause, Stop, Playback Speed, Timeline Seek, Frame Step, Timestamp 기반 다중 센서 동기화
- **검증 기준**:
  - 대용량 MCAP 파일(LiDAR + 다중 카메라 + IMU) 재생 시 Seek 응답성 및 메모리 상한 유지

### Phase 6. 동일 조건 블랙박스 성능 비교 및 연구용 확장
- **RViz2 블랙박스 비교**: 동일한 Ubuntu/GPU/해상도/MCAP 데이터로 FPS, CPU%, RSS/PSS, GPU%, VRAM, Latency 비교 (RViz2 내부 소스코드 열람 금지 준수)
- **연구용 확장**: Camera–LiDAR Projection, Extrinsic Calibration 슬라이더, SLAM Trajectory & Ground Truth 비교, PointCloud Map Accumulation, Multi-Sensor Sync, Optimization Iteration 시각화

## 2. 현재 미해결 문제 및 기술적 확인 사항
1. **`bamboviz_app` 어댑터 이름 출력 보완**: BamboUI `bridge::wrap_wgpu_device()` 윈도우 경로에 `adapter_name`/`backend` 채우기 (현재 로그에 `Adapter: ()` 표시됨).
2. **BamboUI 업스트림 패치 유지보수**: `patches/bamboui_custom_dawn_surface.patch`를 BamboUI 업스트림 PR 또는 내부 포크로 관리할지 결정.
3. **비동기 GPU Upload + Double-Buffered Staging**: `StagingDoubleBuffer`/`TripleBuffer`에서 `MapAsync` 동기 대기(`WaitAny`)를 논블로킹 콜백으로 전환하면 동적 업데이트 CPU 오버헤드 추가 감소 가능.
4. **대규모 포인트클라우드 최적화**: 병목 측정 결과에 따라 필요 시 GPU Frustum Culling, Voxel Downsampling, LOD, Compute 기반 Color Mapping 도입.
5. **GPU TimestampQuery UI 연동**: 현재 `bamboviz_standalone`/`bamboviz_bench`에서 측정 중. `bamboviz_app` 실시간 오버레이에 비동기(1~2프레임 지연) GPU 시간 표시 추가 가능.
