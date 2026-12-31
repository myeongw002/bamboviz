# 09. Phase 2.5-B 벤치마크 Audit 및 수정 보고서

## 1. 기존 벤치마크에서 발견·수정된 측정 오류

### 1.1 Upload Time 희석 오류 (Task B1)
- **기존 문제**: `src/profiling/profiler.cpp`가 업로드가 없는 프레임(`0 ms`)까지 분모에 포함해 평균 Upload Time을 계산. 20 Hz 갱신 / 3,000 FPS 렌더 조건에서 실제 업로드 비용이 약 140배 과소 평가됨.
- **수정 결과 (`1M 포인트, Mutated, 20 Hz, RTX 5070 / Vulkan`)**:

| 버퍼 전략 | 기존 식 (`up_per_frame`) | **수정 식 (`up_per_actual_upload`)** | Upload P95 / P99 (ms) | Effective Hz / BW |
|---|---:|---:|---:|---:|
| `PersistentWriteBuffer` | 0.0257 ms | **3.727 ms** (**145× 차이**) | 4.363 / 4.719 | 19.8 Hz / 302.5 MB/s |
| `SyncStagingDoubleBuffer` | 0.0061 ms | **0.996 ms** | 1.199 / 1.376 | 19.8 Hz / 302.5 MB/s |
| `SyncStagingTripleBuffer` | 0.0064 ms | **1.035 ms** | 1.191 / 1.433 | 19.8 Hz / 302.5 MB/s |
| `AsyncStagingDoubleBuffer` | 0.0057 ms | **1.013 ms** | 1.202 / 1.363 | 17.6 Hz / 268.3 MB/s |
| `AsyncStagingTripleBuffer` | 0.0057 ms | **1.003 ms** | 1.218 / 1.325 | 17.6 Hz / 268.3 MB/s |

### 1.2 Staging Buffer 동기화 분석 (Task B2)
- 기존 `StagingDoubleBuffer`/`TripleBuffer`는 내부적으로 `MapAsync` + `WaitAny(..., UINT64_MAX)`를 호출하여 동기 대기했음.
- **개선**: `SlotState` 상태 머신(`Available → Mapping → Mapped → Encoding → InFlight → Reusable`)을 갖춘 진정한 논블로킹 **`AsyncStagingDoubleBuffer` / `AsyncStagingTripleBuffer`** 구현 (`CallbackMode::AllowProcessEvents` + `ProcessEvents()`, `InFlight` 슬롯 덮어쓰기 방지, 무제한 할당 방지 + `busy_skipped_uploads` 추적).
- **비교 결론 (`results/phase_2_5/audit_benchmark.csv`, 3회 반복 평균)**:
  - `PersistentWriteBuffer`: `fps=2,887.5`, `med_frame=0.272 ms`, `cpu=15.3%`, `actual_upload=3.727 ms`
  - `SyncStagingDoubleBuffer`: **`fps=3,245.6`**, `med_frame=0.272 ms`, **`cpu=8.7%`**, **`actual_upload=0.996 ms`** (`skip=0`)
  - `AsyncStagingDoubleBuffer`: `fps=3,102.5`, **`med_frame=0.009 ms`** (렌더 스레드 논블로킹), `cpu=9.5%`, `actual_upload=1.013 ms` (`skip=31`)
  - `AsyncStagingTripleBuffer`: `fps=3,097.2`, **`med_frame=0.009 ms`**, `cpu=9.9%`, `actual_upload=1.003 ms` (`skip=30`)
- **기본 전략 권장**: 1M @ 20 Hz에서는 Double Buffer와 Triple Buffer 성능이 사실상 동일하므로 **메모리를 33% 절약하는 `Double Buffer`가 합리적**이며, 지속적 30 Hz+ 대용량 스트림에서만 Triple Buffer가 유리함.

### 1.3 Dropped Frame 및 Pipeline Counter 분리 (Task B3)
- 기존 `dropped=false` 하드코딩 제거.
- `PipelineCounters` 도입: `generated_messages`, `received_messages`, `processed_messages`, `uploaded_messages`, `rendered_unique_messages`, `replaced_messages`, `invalid_messages`, `tf_rejected_messages`, `missed_frame_deadlines`, `presentation_drops`. 측정 불가능한 항목은 `0`이 아닌 **`-1` (`N/A`)**로 기록.

### 1.4 Dynamic Data Mode 비교 (`AsyncStagingTripleBuffer`, Task B5)
| 데이터 모드 | 주기 | Avg FPS | Med Frame (ms) | Actual Upload (ms) | P99 Upload (ms) | Effective BW | CPU % |
|---|---:|---:|---:|---:|---:|---:|---:|
| Repeated | 10 Hz | 3,114.6 | 0.009 | 1.018 | 1.742 | 137.1 MB/s | 8.3% |
| Mutated | 10 Hz | 3,138.2 | 0.009 | 0.983 | 1.589 | 136.3 MB/s | 8.0% |
| ProducerThread | 10 Hz | 3,141.9 | 0.009 | 0.873 | 1.097 | 95.7 MB/s | 8.2% |
| Repeated | 30 Hz | 3,118.4 | 0.009 | 0.893 | 1.207 | 395.3 MB/s | 10.4% |
| Mutated | 30 Hz | 3,101.4 | 0.009 | 0.892 | 1.195 | 396.0 MB/s | 9.7% |
| ProducerThread | 30 Hz | 3,141.0 | 0.009 | 0.818 | 1.122 | 301.7 MB/s | 11.2% |

- 동일 데이터 반복 업로드와 매 프레임 변경 데이터 간 업로드 비용 차이는 미미(`~0.9 ms`)하며, PCIe 전송(`16 MB`)이 지배적임.
- 기존 Phase 2 결과(`results/benchmark_raw.csv`, `standalone_1M_30s.csv`, `bamboui_1M_30s.csv`)는 덮어쓰지 않고 보존함.
