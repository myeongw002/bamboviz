# 22. Phase 3.5-H Startup 프로파일링 및 UI 초기 상태 분석

## 1. Startup 병목 규명 (`popen("xrandr")`)
초기 `bamboviz_app` 기동 시간(`~412 ms`)을 단계별로 분해한 결과, Dawn 초기화 이전에 **`cli_ms = 130.64 ms`**가 소요됨을 확인함. 원인은 `src/ui/ui_theme.cpp`의 `detect_display_scale()`이 매 시작마다 **`popen("xrandr --query | grep ...")`** 서브프로세스를 동기 실행했기 때문임.

## 2. 최적화 조치 및 전/후 비교
- **수정**: `dlopen("libX11.so.6")`를 통한 직접 `XOpenDisplay` / `XDisplayWidthMM` 조회로 교체 (실패 시에만 `xrandr` 폴백). 또한 `--ros-topic` 지정 시 불필요한 초기 합성 클라우드 생성(`26.5 ms`) 및 시작 시점 동기 `discover_topics()`를 지연 처리.
- **자동 종료 안정성**: `--smoke-frames` / `--max-runtime` / `SIGTERM` 경로의 `std::exit(0)`가 BamboUI 스레드 활성 중 정적 소멸자를 호출하여 발생하던 `malloc_consolidate()` 크래시를 `std::_Exit(0)`(로그 flush 후)로 해결.

| 조건 | 표본 | `cli_ms` | `ros_init_ms` | `cloud_prep_ms` | `app_enter_ms` | `first_frame_ms` | `first_valid_cloud_ms` |
|---|---:|---:|---:|---:|---:|---:|---:|
| **BEFORE (Synthetic)** | `n=4` | **130.64 ms** | 13.79 ms | 26.90 ms | 171.34 ms | **411.59 ms** | 411.59 ms |
| **AFTER (Synthetic)** | `n=5` | **6.14 ms** (**-95%**) | 22.92 ms | 26.47 ms | 55.54 ms | **271.12 ms** (**-34%**) | 271.12 ms |
| **AFTER (ROS2)** | `n=2` | **0.49 ms** (**-99.6%**) | 24.43 ms | 0.00 ms | 24.92 ms | **252.40 ms** (**-39%**) | 335.45 ms |

- 남은 주 비용은 BamboUI + Dawn Vulkan 초기화(`~215–227 ms`: `device ~95–105 ms`, `surface ~55–105 ms`, `draw ~26–33 ms`).
- Raw Data:
  - [`results/phase_3_5/startup/startup_breakdown.csv`](../../../results/phase_3_5/startup/startup_breakdown.csv)
  - [`results/phase_3_5/startup/startup_breakdown_after.csv`](../../../results/phase_3_5/startup/startup_breakdown_after.csv)

## 3. UI 초기 상태 및 해상도/스케일 수정
- **Exact Window Size**: BamboUI `WindowOptions::scale_to_monitor = false` (2-line 패치) 적용으로 `--width 1280 --height 720` 지정 시 실제 뷰포트가 기존 `2639×1515`에서 **`1227×720`** (접힌 사이드바) / **`867×720`** (펼친 사이드바)으로 정확히 고정됨.
- **초기 상태 표시 수정**: 정적 씬에서 `FPS: 0.0` 대신 `FPS: Idle (static)`, `Frame Time: Event-driven`을 표시하고, `Viewport: 0x0` 대신 `Initializing` → Frame 1 이후 즉시 실제 `Adapter`/`Viewport`/`Points`로 갱신됨.
- **주의 (`Task H2` 스크린샷 관찰)**: 연속 렌더링(`kitti_seq07.png`, `kitti_seq00.png`, `ros2_live_ui.png`)은 `import -window` 캡처가 선명하게 성공했으나, 정적 합성 씬(`1280x720_100.png`, `native_auto.png`)은 X11 컴포지터 백킹스토어 특성상 하단 창 이미지가 겹쳐 찍힘 (정적 씬 재캡처 필요 항목으로 기록).

![Startup Breakdown](../../../results/phase_3_5/plots/16_startup_breakdown.png)
