# 10. Phase 3-A ROS2 Jazzy 아키텍처

## 1. 빌드 시스템 분리 (`CMakeLists.txt`)
- `BAMBOVIZ_ENABLE_ROS2` (OFF/ON): ROS2가 없는 환경에서도 `bamboviz_render`, `bamboviz_standalone`, `bamboviz_bench`, `test_render_core`가 독립 빌드됨.
- `BAMBOVIZ_BUILD_GUI`, `BAMBOVIZ_BUILD_BENCHMARKS`, `BAMBOVIZ_BUILD_TESTS` 옵션 제공.
- **의존성 경계**:
  - `bamboviz_render`: **ROS2/BamboUI 의존성 0개** (Dawn, Eigen3, C++20)
  - `bamboviz_ui_theme`: **ROS2/BamboUI 의존성 0개**
  - `bamboviz_ros2`: `rclcpp`, `sensor_msgs`, `tf2`, `tf2_ros`, `tf2_eigen` 링크 (`bamboviz_render`의 타입만 참조)

## 2. 3-스레드 실행 구조

```mermaid
flowchart LR
    subgraph MT["Main Thread (UI + GPU)"]
        GUI["BamboUI Event Loop\n(5 Hz telemetry refresh)"]
        UP["AsyncStagingTripleBuffer\n(non-blocking poll + copy)"]
        REND["ExternalDawnSurface\n(Shared Device/Queue/Encoder)"]
        GUI --> UP --> REND
    end

    subgraph RT["ROS2 Executor Thread"]
        EXEC["SingleThreadedExecutor\n(spin_some 10ms)"]
        CB["PointCloud2 Callback\n+ TF2 TransformListener"]
        EXEC --> CB
    end

    subgraph WT["Worker Thread"]
        PARSE["PointCloud2Parser\n(Direct / Generic)"]
        TF["TF2 lookupTransform\n(Exact Stamp / Latest Fallback)"]
        PARSE --> TF
    end

    CB -- "Latest-Frame Overwrite Slot\n(raw_mutex_, replaced_count++)" --> PARSE
    TF -- "ProcessedCloudSnapshot\n(shared_ptr<const>)" --> UP
```

## 3. Topic Discovery & QoS
- `Ros2Bridge::discover_topics()`: Topic 이름, 메시지 타입, Publisher/Subscriber 수, QoS 요약(`Reliable/BestEffort`, `Volatile/Transient`) 조회.
- 지원 QoS 프리셋 (`QosPreset`):
  - `Auto`: Publisher QoS를 자동 감지해 호환 프로파일 생성
  - `SensorData`: `rclcpp::SensorDataQoS` (BestEffort, Volatile)
  - `ReliableVolatile`
  - `ReliableTransientLocal`
  - `BestEffortVolatile`
- **QoS 불일치 감지**: Publisher가 `BestEffort`인데 Subscriber가 `Reliable`을 요구하거나, `Volatile` vs `TransientLocal` 불일치 시 GUI에 `INCOMPATIBLE: ...` 경고 표시 (`tests/test_ros2_integration.cpp`에서 검증 완료).

## 4. 안전한 종료 순서 (`Ros2Bridge::shutdown()`)
1. `running_ = false`, `stop_worker_ = true`, `raw_cv_.notify_all()`
2. `sub_.reset()` (신규 콜백 차단)
3. `executor_->cancel()`
4. `worker_thread_.join()`, `exec_thread_.join()`
5. `tf_listener_.reset()`, `tf_buffer_.reset()`
6. `executor_->remove_node(node_)`, `executor_.reset()`, `node_.reset()`
7. `owns_rclcpp_init_`일 때만 `rclcpp::shutdown()`
- BamboUI `App::run()` 종료 직후 `state->ros.shutdown()` → `state->renderer.shutdown()` 순으로 실행하여 Dangling Pointer / Deadlock / Callback-during-shutdown을 구조적으로 방지.
