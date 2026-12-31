# 11. PointCloud2 실시간 처리 파이프라인

## 1. Direct / Generic Dual Path (`src/ros2/pointcloud2_parser.cpp`)

| 경로 | 진입 조건 | CPU 처리 | GPU 디코딩 |
|---|---|---|---|
| **Direct Path** | Little-endian, `row_step == width * point_step`, `point_step % 4 == 0`, `x/y/z`가 `FLOAT32` 및 4B 정렬 | **리패킹/복사 생략** (`msg->data` 원본 `std::span` 그대로 GPU 업로드) | WGSL에서 `stride_words`, `x_word`, `y_word`, `z_word`, `color_word` 동적 오프셋 디코딩 |
| **Generic Path** | Big-endian, Organized row padding, 비정렬 `point_step`, `FLOAT64`/`INT`/`UINT` 좌표 등 | 28B 컴팩트 레코드(`[x,y,z, intensity, reflectivity, rgb_u32, ring_u32]`)로 CPU 리패킹 및 `NaN`/`Inf` 제거 | 동일 WGSL 셰이더에서 28B stride 디코딩 |

> 주의: Direct Path는 **CPU 측 데이터 재배열(Repacking)을 생략**하는 것이며, GPU 메모리 전송(Staging Buffer `memcpy` + DMA Copy) 자체는 존재하므로 "Zero-copy"라고 과장하지 않는다.

## 2. 지원 필드 및 예외 처리 검증 (`test_pointcloud2_parser`)
- 지원 필드: `x`, `y`, `z`, `intensity`, `reflectivity`, `rgb`/`rgba`, `ring` (`FLOAT32`, `FLOAT64`, `UINT8/16/32`, `INT8/16/32`)
- **자동 검증 통과 (20/20 PASS)**:
  - `XYZIR` Direct Path 및 `msg.data` 포인터 동일성 확인
  - Direct vs Generic XYZ 수치 일치 (`|diff| < 1e-6`)
  - Organized + `row_step` 패딩 → Generic Path
  - `FLOAT64` 역순 필드(`z,x,y`) → Generic Path
  - Big-endian `FLOAT32` → Generic Path
  - `NaN`/`Inf` 필터링 (유효 2 / 무효 2 정확 분류)
  - 예외 안전 거부: Empty Cloud, Missing `z`, Offset > `point_step`, Invalid Datatype (`99`), `point_step == 0`, `row_step < width * point_step`, Truncated Buffer, Integer Overflow (`width * height`)

## 3. Zero-Reupload Color Modes (`shaders/pointcloud_*.wgsl`)
원본 PointCloud 버퍼를 재업로드하지 않고 `PointUniforms` 버퍼(224B)만 갱신하여 즉시 전환:
- **Color Mode (7종)**: `Flat`, `HeightZ`, `Distance`, `Intensity`, `Reflectivity`, `RGB`, `Ring`
- **Colormap (4종)**: `Turbo`, `Viridis`, `Grayscale`, `Rainbow` + `Invert`
- **Range & Alpha**: Auto/Manual Min·Max, `min_range`/`max_range` 거리 컬링, 전역 `alpha`
- `Intensity`와 `Reflectivity`는 별도의 필드(`intensity` vs `reflectivity`)와 독립 `auto_min/auto_max` 범위를 유지한다.

## 4. Latest-Frame 정책
- `ROS2 Callback` → `RawSlot` (단일 슬롯 덮어쓰기, 미처리 이전 메시지 폐기 시 `replaced_count++`) → `Worker Thread` → `ProcessedCloudSnapshot` (`std::shared_ptr<const>`) → `Main Thread` GPU 업로드
- 메모리 상한이 엄격히 bounded 되며, 과부하 시에도 큐가 무한 증가하지 않는다.
