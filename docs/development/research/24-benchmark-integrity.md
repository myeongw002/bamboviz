# 24. 벤치마크 무결성 감사 및 측정 경로 수정 (Phase 3.7-A/B/C)

- **작성 시점:** Phase 3.7 (기준 커밋 `bece0f861b5f300cca39a7540ee23f2bdb237487` → 수정 커밋 `1ff0b75`)
- **목적:** Phase 3.6 벤치마크에서 관찰된 이상치의 근본 원인을 독립적으로 규명하고, 공개 비교에 앞서 측정 경로·카운터 의미·고정 주기 페이싱·유효성 검증 게이트를 바로잡는다.
- **기존 데이터 보존:** `results/phase_3_5/` 및 `results/phase_3_6/` 원본 파일은 삭제하거나 덮어쓰지 않고 그대로 보존한다.

---

## 1. Phase 3.6 Raw CSV 독립 감사 (`results/phase_3_6/event_driven_comparison.csv`)

총 30행(5 시나리오 × 2 모드 × 3 반복) 전체를 감사하여 다음 결함을 확인했다.

### 1.1 `fixed_rate Dyn_1M_30Hz r1` — 수신 0건 및 CPU 24.08%

- **관측 사실 (Verified Fact):** `rx_count=0`, `gpu_committed=0`, `unique_submitted=0`, `rendered_frames=786`, `actual_fps=65.51`, `rss_mb=159.6 MiB`, `cpu_pct=24.08%`.
- **근본 원인:** 실행 로그(`p36_fixed_rate_Dyn_1M_30Hz_r1.log`)에 `[bamboviz_app] First valid cloud:`가 기록되지 않았다. Phase 3.6 스크립트가 DDS discovery/매칭 완료를 기다리지 않고 고정 `sleep 3` 후 바로 측정을 시작했기 때문에, 빈 장면(empty scene) 상태로 12초 내내 `65.51 FPS` 연속 렌더링을 수행했다.
- **동일 패턴 발견:** `Static_1M_Once`에서도 `event_driven r1/r2` (`rx=0`) 및 `fixed_rate r3` (`rx=0`)가 발생했다.
- **조치:** `--ready-file` 원자적 동기화 도입. ROS 2 모드는 **첫 유효 클라우드 커밋 + `Queue::Submit()` 완료 후**, Static/Idle 모드는 **첫 프레임 제출 후**에만 `status=READY`를 기록하며, `warm-up`은 반드시 READY 이후부터 시작한다.

### 1.2 `tf_rejected` 43건 / 45건 및 타 시나리오 TF 거부

- **관측 사실 (Verified Fact):**
  - `event_driven Dyn_1M_30Hz r2`: `rx=358`, `tf_rejected=43`, `unique_submitted=315`
  - `fixed_rate Dyn_1M_30Hz r3`: `rx=359`, `tf_rejected=45`, `unique_submitted=314`
  - `fixed_rate Dyn_1M_10Hz r1/r3`: `tf_rejected=16 / 15`
  - `fixed_rate KITTI_64ch_07 r1/r3`: `tf_rejected=15 / 5`
- **근본 원인:** `First valid cloud` 시각이 정상 실행(`~1,195 ms`) 대비 최대 `4,551–4,575 ms`까지 지연되면서, 초기 ~1.5–4.5초간 `/tf_static` 미수신 상태의 메시지가 엄격한 `ExactTimestamp` 정책에 의해 정상적으로 거부(Identity 행렬 우회 금지)되었으나, 고정 `sleep 3` 구간이 이를 측정 창에 포함했다.
- **조치:** `ready-file` 이후 `>= 5 s` warm-up을 두어 초기 TF 매칭 구간을 측정 창에서 분리하고, 유효성 게이트에서 drop 없는 `VALID`와 실제 과부하/거부가 발생한 `VALID_WITH_DROPS`를 명확히 구분한다.

### 1.3 `fixed_rate 60 Hz`가 `65.5–73.5 Hz`로 초과 실행된 원인

- **관측 사실 (Verified Fact):** Phase 3.6 `fixed_rate` 실측 FPS는 `Static_1M_Once` `65.42–65.68 Hz`, `Dyn_100K_10Hz` `68.88–69.48 Hz`, `Dyn_1M_10Hz` `67.77–68.15 Hz`, `Dyn_1M_30Hz` `71.88–73.50 Hz`, `KITTI_64ch_07` `69.95–70.91 Hz`였다.
- **근본 원인 (이중 원인):**
  1. `third_party/bamboui/src/render/gpu_surfaces.cpp`가 매 프레임 `m_next_animation_time = op.custom_time + 1.0 / paint_hz`로 기준 시각을 다시 설정하여, `app.cpp`의 조기 깨움(`-1 ms`) 및 UI 4 Hz 갱신이 누적되면서 `63.8+ Hz`로 드리프트했다.
  2. `src/app/bamboui_main.cpp`의 `set_on_snapshot_callback()`이 `--fixed-rate` 모드에서도 `wake_main_loop()`를 호출하여, 10 Hz / 30 Hz ROS 2 메시지마다 추가 프레임이 끼어들었다(`~63.8 + 10 ≈ 70–74 Hz`).
- **조치:**
  - `patches/bamboui/0001-external-dawn-surface.patch`: `CustomSurfaceTarget`에 `external_gen`과 `external_next_time`을 추가해 고정 격자(`step = 1 / paint_hz`)로 다음 프레임 시각을 진행하도록 수정.
  - `src/app/bamboui_main.cpp`: `--fixed-rate` 모드에서는 스냅샷 콜백이 즉시 깨우지 않고 고정 60 Hz 틱에서 최신 스냅샷을 수거하도록 수정.
- **수정 검증 결과:** `fixed_rate_60hz_pacing` 실측 FPS가 **`59.34 Hz`**로 안정화되었다 (10.266초 구간 기준 645프레임 측정과 정확히 일치).

### 1.4 `unique_submitted` vs `unique_encoded` 카운터 의미 분리

- **기존 문제:** Phase 3.6의 `unique_submitted_count`는 `renderer.render()`가 커맨드 인코딩을 마친 직후(BamboUI `m_queue.Submit()` 호출 **이전**)에 증가했으므로 실제로는 `unique_encoded_count`였다.
- **조치:** BamboUI `CustomPaintSource::frame_complete(double)` 가상 메서드(`third_party/bamboui/src/render/renderer.cpp:5356`, `m_queue.Submit(1, &commands)` 직후 호출됨)를 `ExternalDawnSurface::set_post_submit_callback()`으로 노출하여 추가 `renderer.cpp` 수정 없이 다음 카운터를 엄격히 분리했다.
  - `gpu_committed`: `commit_point_cloud()` 성공 시점
  - `unique_encoded`: `renderer.render()` 인코딩 성공 시점
  - `unique_submitted`: `m_queue.Submit()` 반환 직후 `frame_complete()` 콜백 시점
  - `gpu_completed`: `queue.OnSubmittedWorkDone(AllowProcessEvents, ...)` 완료 시점 (다음 `ProcessEvents()` 폴링 기준이므로 `cb_to_gpu_done_ms` CSV에 clock domain을 `steady_clock_allow_process_events`로 명시)
  - `validation_errors`: Dawn validation error 누적 수

### 1.5 Event-driven 모드의 Busy-upload 재시도 깨움 보강

- GPU 버퍼가 일시적으로 busy 상태여서 `commit_point_cloud()`가 스킵되면, Event-driven 모드에서 다음 메시지가 오지 않을 경우 갱신이 지연될 수 있다.
- 평소 0% CPU를 유지하는 `std::condition_variable` 기반 경량 재시도 스레드를 추가하여, `busy_skipped_uploads`가 증가했을 때만 `5 ms` 후 `invalidate()` + `wake_main_loop()`를 호출한다.

---

## 2. Phase 3.6 데이터 유효성 판정 요약

| 시나리오 | 모드 | 유효 실행 | 무효/거부 포함 | 비고 |
|---|---|---:|---:|---|
| `Static_1M_Once` | Event-driven | 1/3 | 2/3 (`rx=0`) | Volatile vs TransientLocal 미스 + 대기 부재 |
| `Static_1M_Once` | Fixed-rate | 2/3 | 1/3 (`rx=0`) | 대기 부재 |
| `Dyn_100K_10Hz` | 양 모드 | 6/6 | 0 | 단, Fixed-rate FPS `68.9–69.5 Hz` |
| `Dyn_1M_10Hz` | Fixed-rate | 1/3 | 2/3 (`tf_rej=15–16`) | 초기 TF 미수신 구간 포함 |
| `Dyn_1M_30Hz` | Event-driven | 2/3 | 1/3 (`tf_rej=43`) | 초기 TF 미수신 구간 포함 |
| `Dyn_1M_30Hz` | Fixed-rate | 1/3 | 2/3 (`rx=0`, `tf_rej=45`) | 평균 왜곡 → Phase 3.7에서 전면 재측정 |
| `KITTI_64ch_07` | Fixed-rate | 1/3 | 2/3 (`tf_rej=5–15`) | 초기 TF 미수신 구간 포함 |

---

## 3. Event-Driven Wake-Up 및 응답성 검증 (`9/9 PASS`)

원본 데이터: `results/phase_3_7/correctness/event_driven_validation_v2.log`

| 시나리오 | 상태 | 실측 FPS | 프레임 증가(`df`) | CPU (%) | `rx` / `comm` / `enc` / `sub` / `done` | `tf_rej` | Wake-up Med (ms) | `cb→submit` Med / P95 (ms) |
|---|---:|---:|---:|---:|---|---:|---:|---:|
| `fixed_rate_60hz_pacing` | PASS | **59.34** | 645 | 21.5% | 123 / 122 / 122 / 122 / 122 | 0 | 10.79 | 13.53 / 22.79 |
| `idle_30s_then_first` | PASS | 0.00 | 0 (30 s 대기) | 1.3% | 1 / 1 / 1 / 1 / 0* | 0 | **0.82** | 6.55 / 6.55 |
| `static_single_msg` | PASS | 0.00 | 0 (10 s 대기) | 1.4% | 1 / 1 / 1 / 1 / 0* | 0 | 72.95 | 83.05 / 83.05 |
| `low_freq_1hz` | PASS | 1.01 | 11 | 2.1% | 13 / 13 / 13 / 13 / 12 | 0 | 0.93 | 2.52 / 13.75 |
| `typical_10hz` | PASS | 10.03 | 109 | 10.6% | 125 / 123 / 123 / 122 / 122 | 2 | 4.54 | 7.35 / 17.00 |
| `high_freq_30hz` | PASS | 29.96 | 326 | 22.9% | 371 / 366 / 366 / 365 / 365 | 2 | 0.85 | 2.78 / 14.76 |
| `burst_20msgs` | PASS | 0.00 | 0 (정지 후) | 0.0% | 15 / 11 / 11 / 11 / 10 | 0 | **0.62** | 1.60 / 7.45 |
| `pub_stop_restart` | PASS | 7.06 | 115 | 5.41% | 129 / 128 / 128 / 127 / 127 | 0 | 1.06 | 2.76 / 14.35 |
| `cam_orbit_plus_10hz` | PASS | 62.04 | 674 | 21.8% | 124 / 122 / 122 / 122 / 122 | 2 | 3.24 | 5.78 / 14.69 |

- \*단일 메시지 정지 시나리오에서 `gpu_completed=0`인 이유는 `OnSubmittedWorkDone(AllowProcessEvents)`가 다음 메인 스레드 프레임 폴링에서 콜백되기 때문이며, 이는 GPU 작업 미완료가 아니라 Event-driven 정지 특성에 따른 관측 지연이다.
- **검증된 결론 (Verified Fact):** 30초 완전 Idle 대기 중 `df=0`, CPU `1.3%`를 유지하며, 이후 첫 메시지가 도착하자 마우스 입력 없이 `0.82 ms` 만에 깨어나 `6.55 ms` 만에 `Queue::Submit()`까지 완료했다.
- **1차 실행 오류 기록 보존:** 첫 실행(`event_driven_validation.log`, `7/9 PASS`)에서 `idle_30s_then_first`가 `--once`(`TransientLocal`) 퍼블리셔에 `--qos reliable`(`Volatile`)로 구독하여 0건 수신을 기록했고, `fixed_rate_60hz_pacing` 스크립트가 `s_end.elapsed_s - s_start.elapsed_s` 대신 고정 `10.0 s`로 나누어 `64.7 Hz`로 표시했다. 두 스크립트 오류 수정 후 재실행하여 `9/9 PASS`를 확인했다.

---

## 4. Benchmark Validity Gate 및 측정 프로토콜

`scripts/phase37_benchmark.py`는 각 실행을 다음 6개 상태로 자동 분류한다.

- `VALID`: 정상 설정, 정상 측정, drop 없음
- `VALID_WITH_DROPS`: 정상 설정 및 측정이나 과부하/TF 거부/busy skip/slot 교체 발생 (성능 결과로 유지)
- `INVALID_SETUP`: publisher 사망, QoS 불일치, `rx=0`(비-Idle), software GPU, viewport `0x0`, `points=0`(비-Idle)
- `INVALID_MEASUREMENT`: `validation_errors > 0`, 짧은 측정 구간, 통계 행 누락
- `CRASHED`: 측정 전/중 프로세스 조기 종료
- `TIMEOUT`: 윈도우 표시 또는 `ready-file` 타임아웃

`INVALID_SETUP`/`INVALID_MEASUREMENT`/`CRASHED`/`TIMEOUT` 실행은 `results/phase_3_7/benchmarks/invalid_runs.csv`에 삭제 없이 보존하고 유효 평균에서 제외한다.
