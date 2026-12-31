# 19. Phase 3.5-E 실제 64채널 KITTI Odometry 연속 주행 검증

## 1. 데이터셋 구분 (원본 64ch vs 16ch 재구성)
- **원본 64채널 KITTI Odometry** (`$KITTI_ROOT/`, strictly read-only):
  - `data_odometry_velodyne/sequences/{00,01,05,07}/velodyne/*.bin` (약 115K–126K pts/frame, `XYZI FLOAT32`, 16B)
  - `data_odometry_calib/sequences/{00,01,05,07}/{calib.txt,times.txt}`
  - `data_odometry_poses/poses/{00,01,05,07}.txt`
- 기존 Phase 3에서 사용한 `scene_combined.bin` (1.78M pts, 16ch 재구성 단일 파일 반복)과 명확히 구분함.

## 2. KITTI 좌표 변환 규약 및 수치 검증
- `calib.txt`의 `Tr` = $T_{\text{cam0},\,\text{velo}}$ (Rigid 3×4)
- `poses/XX.txt`의 행 $i$ = $T_{\text{cam0}(0),\,\text{cam0}(i)}$ (좌표계: X=right, Y=down, Z=forward)
- **ROS2 Z-up (`map` = frame-0 Velodyne: X=forward, Y=left, Z=up)** 변환식:
  $$T_{\text{map},\,\text{velo}(i)} = Tr^{-1} \cdot T_{\text{cam0}(0),\,\text{cam0}(i)} \cdot Tr$$
- [`results/phase_3_5/kitti/kitti_transform_check.log`](../../../results/phase_3_5/kitti/kitti_transform_check.log):
  - `Seq 00 frame 000010` (`121,018 pts`): `orth_err = 1.85e-7`, `det(R) = 0.999999942`, `t = [8.5837, 0.4649, 0.2222]`, **`f64_vs_f32_max_err = 5.47e-6`**
  - `Seq 07 frame 000010` (`122,474 pts`): `orth_err = 1.06e-7`, `det(R) = 1.000000013`, `t = [1.2536, 0.1352, 0.0074]`, **`f64_vs_f32_max_err = 5.06e-6`**

## 3. 시퀀스별 실시간 주행 성능 ([`results/phase_3_5/kitti/kitti_sequences.csv`](../../../results/phase_3_5/kitti/kitti_sequences.csv))
`bamboviz_kitti_publisher` (별도 디스크 Prefetch 스레드 + 16프레임 링 버퍼 + `times.txt` 원본 주기 + Dynamic TF `map → velodyne`, Reliable):

| 시퀀스 | 환경 | Points (최근) | Rx Hz | Up / Uniq Hz | GPU (ms) | Parse / TF (ms) | Up med (ms) | `cb→submit` med / P99 (ms) | RSS / PSS (MiB) | TF 상태 |
|---|---|---:|---:|---:|---:|---|---:|---:|---:|---|
| **Seq 00** | 일반 도심 | 114,733 | 9.70 | 9.70 | 0.010 | 0.027 / 0.027 | 0.100 | 0.21 / 2.42 | 228.3 / 124.8 | OK (Exact Stamp) |
| **Seq 01** | 고속도로 | 124,280 | 9.60 | 9.40 | 0.010 | 0.022 / 0.026 | 0.108 | 0.30 / 2.75 | 231.4 / 127.9 | OK (Exact Stamp) |
| **Seq 05** | 도심/회전 | 126,488 | 9.50 | 9.50 | 0.010 | 0.027 / 0.027 | 0.106 | 0.22 / 2.28 | 230.4 / 126.9 | OK (Exact Stamp) |
| **Seq 07** | 짧은 도심 | 122,853 | 9.70 | 9.70 | 0.021 | 0.029 / 0.027 | 0.109 | 0.25 / 2.68 | 227.8 / 124.3 | OK (Exact Stamp) |

- 전 시퀀스 `busy_skip = 0`, `invalid_msgs = 0`, `tf_rejected = 0`, `replace_pct = 0.0%`.
- 실제 GUI 실행 화면 (`bamboviz_app`, `60 Hz`, `SyncStagingDoubleBuffer`, `Direct Path`, `OK (Exact Stamp)`):

![KITTI Sequence 07](../../../results/phase_3_5/kitti/kitti_seq07.png)
![KITTI Sequence 00](../../../results/phase_3_5/kitti/kitti_seq00.png)

> 참고: `ffmpeg`가 시스템에 미설치되어 있어 30–60초 데모 비디오 인코딩은 생략하고 정지 스크린샷으로 검증함.
