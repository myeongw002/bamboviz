# 15. Phase 3.5-A 렌더링 정확성 감사 및 수정 (Correctness Audit)

## 1. 기존 구현에서 발견한 실제 오류
| ID | 위치 | 발견된 문제 | 위험 |
|---|---|---|---|
| **BUG-01** | `src/ros2/ros2_bridge.cpp` | TF Lookup 실패 시에도 `tf_ok = false`와 함께 **항등 행렬(Identity)**을 가진 스냅샷이 `latest_snap_`에 적재되어 잘못된 좌표계로 렌더링될 가능성 존재 | **치명적** (잘못된 위치 표시) |
| **BUG-02** | `src/app/bamboui_main.cpp` | `last_ros_seq` 선갱신 후 `set_point_cloud_transform()` → `set_point_cloud_raw()` 순으로 호출하여, **업로드 실패/Busy Skip 시 Cloud A에 Transform B가 결합**되는 부분 갱신 버그 | **치명적** (PointCloud–TF 불일치) |
| **BUG-03** | `src/gpu/point_cloud_buffer.cpp` | Staging/GPU 버퍼 생성 실패 전 기존 슬롯이 초기화되거나 `active_slot_`이 성공 이전에 변경될 위험 | **높음** (기존 유효 화면 손실) |
| **BUG-04** | `src/ros2/ros2_bridge.cpp` | `BoundedWait` 시 `tf_buffer_->setUsingDedicatedThread(true)` 미호출로 항상 타임아웃 발생 (`test_correctness_audit`에서 최초 적발) | **높음** (지연 TF 복구 불가) |
| **BUG-05** | `src/ros2/ros2_bridge.cpp` | `set_fixed_frame()`이 `subscription_epoch_`를 증가시켜 기존 구독 람다가 캡처한 epoch와 불일치 → **Fixed Frame 변경 이후 모든 메시지 폐기** (`test_correctness_audit`에서 적발) | **치명적** (프레임 변경 후 정지) |

## 2. 수정 사항
1. **TF Policy & 실패 분류 (`include/bamboviz/ros2/ros2_bridge.hpp`, `src/ros2/ros2_bridge.cpp`)**
   - `TransformPolicy`: `ExactTimestamp`(기본), `BoundedWait`(Worker Thread 전용 대기, GUI 블로킹 없음), `LatestFallback`(명시적 opt-in + UI 경고), `RejectInvalid`
   - `TfFailureReason`: `MissingTransform`, `ExtrapolationPast`, `ExtrapolationFuture`, `InvalidFrameId`, `EmptyFrameId`, `LookupException`
   - **`tf_ok == false` 스냅샷은 `latest_snap_`에 절대 게시하지 않음** → 이전 유효 클라우드 유지 + `tf_stale` / `tf_stale_age_ms` 경고 표시 → 유효 TF 도착 시 자동 복구
   - `tf_buffer_->setUsingDedicatedThread(true)` 적용
2. **Epoch 분리 (`subscription_epoch_` vs `frame_epoch_`)**
   - `subscription_epoch_`: `subscribe_pointcloud()` / `unsubscribe()` 전용 (구독 해제 직후 이전 콜백 즉시 폐기)
   - `frame_epoch_`: `set_fixed_frame()` 전용 (진행 중 Worker 작업만 폐기하고 활성 구독 람다는 유지)
3. **원자적 `ActiveCloudState` (`include/bamboviz/render/scene_renderer.hpp`, `src/render/scene_renderer.cpp`)**
   - `sequence_id`, `subscription_epoch`, `upload_generation`, `msg_stamp_ns`, `source_topic`, `source_frame`, `fixed_frame`, `tf_matrix`, `layout`, `valid`를 단일 구조체로 묶음
   - `SceneRenderer::commit_point_cloud()`: 유효성 검사 → `PointCloudBuffer::upload()` → 후보 `wgpu::BindGroup` 생성 → **모두 성공한 경우에만** `pc_bg_`, `active_state_`를 원자적으로 교체
   - `PointCloudBuffer::upload()`: 실패·Busy Skip 시 `active_slot_` / 기존 GPU 버퍼를 전혀 변경하지 않고 `busy_skipped_uploads_` / `allocation_failures_` 증가
   - `bamboui_main.cpp`, `bench_ros2.cpp`: `uploaded == true`일 때만 `last_ros_seq`를 전진시켜 다음 프레임에서 자동 재시도

## 3. 자동 검증 결과 (`tests/test_correctness_audit.cpp`)
로그: [`results/phase_3_5/correctness/correctness_audit.log`](../../../results/phase_3_5/correctness/correctness_audit.log)

| 검증 영역 | 시나리오 | 결과 |
|---|---|---|
| TF2 12종 | Static, Dynamic 보간(`x=5.0`), Missing(Identity 차단+Stale), Delayed(`BoundedWait`), Future/Past Extrapolation 분류, `LatestFallback` 플래그, Invalid/Empty `frame_id`, Fixed Frame 체인(`odom→map→static_sensor`), TF Publisher 재시작 복구, Clock Jump | **12/12 PASS** |
| Topic Switching | Topic A → Topic B 급속 전환 후 Epoch Fencing으로 Topic A 스냅샷 유출 확인 | **PASS (0건 유출)** |
| 원자적 Commit & GPU Readback | Cloud A(원점 RED) vs Cloud B(`x=10m` BLUE, `TF=-10m`)에 Busy Skip / Alloc Fail / BindGroup Fail / Invalid Layout 강제 주입 후 `ActiveCloudState` 및 `read_texture_rgba8` 픽셀 검증 | **PASS (`red=2454 / blue=0` 유지, Cloud B 커밋 시 `red=0 / blue=2454`)** |
| 수치 정합성 | CPU 참조 변환 vs TF2 vs GPU Vertex Shader 변환 오차 & WebGPU Validation Error | **PASS (`< 1e-4`, Error `0`)** |

**Verified Fact**: Phase 3.5-A 수정 후 `ctest` **4/4 스위트 전체 PASS (`3.76 s`)**.
