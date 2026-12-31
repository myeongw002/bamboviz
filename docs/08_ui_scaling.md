# 08. Phase 2.5-A UI 스케일링 및 가독성 개선

## 1. 원인 분석 (Task A1)
| 항목 | 실제 확인 결과 |
|---|---|
| **주 모니터 (`HDMI-0`)** | `2560×1600 @ 120Hz` (`360mm × 190mm` → 물리 **180.6 DPI**), XRandR 가상 프레임버퍼 `4096×2560` |
| **`xdpyinfo` / GNOME** | `112 DPI`, `text-scaling-factor = 1.05` |
| **Display Server** | X11 (`DISPLAY=:1`, `XDG_SESSION_TYPE=x11`) |
| **BamboUI DPI 처리** | `third_party/bamboui/src/core/window_metrics.hpp:52-55`: X11에서는 `window_w == fb_w`이므로 `explains()`가 실패하고 **`m_scale = 1.0f`로 고정** |
| **기존 폰트 크기** | Title `16px`, Description/Stats `11px`, Sidebar `240px` |

**근본 원인**: X11 환경에서 BamboUI가 `m_scale = 1.0`으로 고정되는 현상과 Phase 1의 작은 하드코딩 폰트(`11–16px`)가 겹쳐 180.6 DPI 모니터에서 텍스트가 지나치게 작게 표시되었음.

## 2. 전역 UI Scale 및 Theme 시스템 (Task A2 & A3)
- 구현: `include/bamboviz/ui/ui_theme.hpp`, `src/ui/ui_theme.cpp`
- 프리셋: `Auto`, `100%`, `125%`, `150%`, `175%`, `200%`, `250%`
- `Auto` 감지: `xrandr` 물리 DPI 및 해상도 조회. BamboUI `os_scale > 1.05f`일 때는 **이중 스케일링 방지**를 위해 `1.0f` 반환; X11 HiDPI (`m_scale == 1.0`, `DPI >= 180` or `w >= 3840`)에서는 기본 **`1.5f` (150%)** 적용.
- 단축키: `Ctrl + '+'/'='` (+25%), `Ctrl + '-'` (-25%), `Ctrl + '0'` (Auto 복원)
- CLI 옵션: `--ui-scale <factor>`
- 설정 저장: `~/.config/bamboviz/config.json`
- **3D 독립성**: UI Scale은 3D `point_size_px` 및 3D 뷰포트 픽셀 해상도와 완전히 분리됨.

### Typography 토큰 (`UiTheme`)
| Element | Base Size | 150% (Auto) | 200% |
|---|---:|---:|---:|
| Title | 24 px | 36 px | 48 px |
| Section Header | 20 px | 30 px | 40 px |
| Main / Button | 17 px | 25.5 px | 34 px |
| Label / Stats | 16 px | 24 px | 32 px |
| Description | 15 px | 22.5 px | 30 px |
| Minimum Text | 14 px | 21 px | 28 px |

## 3. Sidebar 재설계 (Task A4 & A5)
- 고대비 Dark Theme (`#14171D` 배경, `#1C2028` 카드, `#F0F4FA` 본문, `#BAC4D4` 레이블, `#62AEFF` 강조)
- 기본 너비 `400 logical px × scale` (드래그 핸들 리사이즈 `340–620 px`), 접기/펼치기(`Hide ▶` / `◀`), 세로 스크롤(`scroll_enabled(true)`), 섹션별 접기/펼치기(`▾`/`▸`)
- 6개 섹션: `Application`, `Performance` (독립 행, ~5Hz 스로틀링, 미측정 항목 `N/A`), `Scene`, `Camera`, `PointCloud` (`Synthetic`/`ROS2 Topic`, Color Mode/Colormap/Invert), `Settings` (`UI Scale`, `VSync`)
- 추가 BamboUI 패치: `src/gpu/bridge.cpp`에서 `device.GetAdapterInfo()`로 `adapter_name`/`backend` 채움 → `NVIDIA GeForce RTX 5070` / `Vulkan` 정상 표시

## 4. 스크린샷 검증 및 반복 수정 (Task A6)
| 스크린샷 | 조건 | 검증 결과 |
|---|---|---|
| `results/ui/before.png` | Phase 1 (`240px`, `11px` 폰트) | 글씨가 지나치게 작고 통계가 3줄로 어색하게 줄바꿈 |
| `results/ui/after_default.png` | `1600×960`, `Auto (150%)` | 선명한 가독성, `NVIDIA GeForce RTX 5070 (Vulkan)` 정상 표시 |
| `results/ui/after_150.png` | `1920×1080`, `150%` | 레이아웃·명암비 우수 |
| `results/ui/after_200.png` | `2560×1440`, `200%` | 초기 캡처에서 `GPU` / `Turbo` / `Viridis` 줄바꿈 발견 → **2×2 버튼 행 + 기본 폭 `400px`로 수정 후 재검증** |
| `results/ui/after_1280.png` | `1280×720`, `100%` | **부분 미검증**: 캡처 시점에 외부 PDF 뷰어 창이 겹쳐 찍혀 전체 화면 시각 검수 보류 (재캡처 필요) |
