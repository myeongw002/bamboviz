# 12. TF2 좌표 변환 및 Fixed Frame 통합

## 1. 아키텍처
- `tf2_ros::Buffer` + `tf2_ros::TransformListener`를 `Ros2Bridge` 내부의 ROS2 Node에 연결.
- GUI Main Thread가 아닌 **Worker Thread**에서 비동기 `lookupTransform()` 수행 → TF 조회로 인한 UI 블로킹 방지.
- **GPU 변환 수식** (Vertex Shader):
  $$p_{\text{clip}} = P \cdot V \cdot T_{\text{fixed\_sensor}} \cdot p_{\text{sensor}}$$
  TF 행렬(`4×4` column-major)만 `PointUniforms.model`에 갱신하므로 **TF나 카메라 변경 시 PointCloud 재업로드 비용 = 0**.

## 2. Timestamp 기준 조회 및 Fallback 정책
1. **1차 시도 (`Exact Stamp`)**: `tf_buffer_->lookupTransform(fixed, frame_id, msg.header.stamp)`
   - 성공 시 상태: `"OK (Exact Stamp)"`
2. **2차 Fallback (`Latest TF`)**: Exact Stamp 실패(지연 TF, extrapolation, clock jump 등) 시 `tf2::TimePointZero`로 조회
   - 성공 시 상태: **`"FALLBACK (Latest TF)"`** (`tf_fallback_latest = true`로 GUI에 경고색 표시)
3. **3차 실패 (`Missing Transform`)**:
   - `tf_rejected_count++`, 상태: `"MISSING TF: ..."` (GUI 경고 표시, 프로그램 크래시 없음)
- **Same Frame**: `fixed == msg.header.frame_id`일 때는 항등 행렬(`"OK (Same Frame)"`).

## 3. 검증 결과 (`tests/test_ros2_integration.cpp`)
- Static TF(`map → sensor_link`, translation `(5.0, -2.0, 1.5)`)를 브로드캐스트한 뒤 `PointCloud2` 수신 시:
  - `TF2 lookup succeeded — OK (Exact Stamp)` **PASS**
  - `TF2 matrix translation exact (5.0, -2.0, 1.5)` (`|err| < 1e-4`) **PASS**
- 현재 범위 제외 사항: 단일 스캔 내부 포인트별 시간차 보정(Deskew)은 Phase 3 필수 범위에서 제외.
