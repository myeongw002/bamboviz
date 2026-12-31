<div align="center">

# bamboviz

**C++20, BamboUI, WebGPU로 구현한 경량 GPU 가속 ROS 2 시각화 도구**

[English](README.md) | [한국어](README.ko.md)

![C++20](https://img.shields.io/badge/C%2B%2B-20-blue)
![ROS 2](https://img.shields.io/badge/ROS%202-Jazzy%20(선택)-22314E)
![Platform](https://img.shields.io/badge/Platform-Ubuntu%2024.04%20x86__64-E95420)
![Graphics](https://img.shields.io/badge/Graphics-WebGPU%20%2F%20Dawn%20%2F%20Vulkan-6E4AFF)
![Status](https://img.shields.io/badge/Status-Early%20Development-orange)

</div>

> **독립 프로젝트 고지:** `bamboviz`는 독립적인 실험적 오픈소스 프로젝트이며 BamboUI 또는 ROS 2 프로젝트의 공식 산출물이나 보증 프로젝트가 아닙니다. Qt/OGRE 의존성과 RViz2 내부 소스코드를 전혀 사용하지 않습니다.

![bamboviz synthetic demo preview](assets/demo/bamboviz-demo.webp)

---

## 주요 기능

- **독립 WebGPU 렌더러 (`bamboviz_render`)**: Dawn/Vulkan 기반 C++20 렌더링 코어. `Depth32Float` 깊이 테스트, 커스텀 WGSL 셰이더(`PointList` 및 인스턴스드 쿼드), Compute 셰이더, GPU Timestamp Query 지원. BamboUI/ROS 2 의존성 없음.
- **네이티브 BamboUI 통합**: 로컬 패치(`ExternalDawnSurface`)를 통해 BamboUI의 활성 `WGPUDevice`, `WGPUQueue`, `WGPUCommandEncoder`를 공유하며, CPU 리드백 없이 3D 뷰포트를 UI 트리에 합성.
- **선택적 ROS 2 Jazzy 연동 (`bamboviz_ros2`)**:
  - 전용 Executor 및 Worker 스레드, Latest-Frame 덮어쓰기, 토픽/프레임 전환 시 Epoch 펜싱.
  - Topic Browser, QoS 프리셋(`Auto`, `SensorData`, `Reliable`, `BestEffort`, `TransientLocal`) 및 불일치 경고.
  - `PointCloud2` **Direct / Generic 이중 경로** 디코딩, 7종 컬러 모드(`Flat`, `Height Z`, `Distance`, `Intensity`, `Reflectivity`, `RGB`, `Ring`), 4종 컬러맵(`Turbo`, `Viridis`, `Grayscale`, `Rainbow`) — 색상 설정 변경 시 GPU 재업로드 없음.
  - `tf2_ros` 변환 정책(`ExactTimestamp` 기본, `BoundedWait`, `LatestFallback` 명시적 opt-in, `RejectInvalid`), PointCloud+TF 원자적 GPU 커밋, stale TF 경고.
- **이벤트 기반 렌더링**: 기본 ROS 2 모드에서는 새 스냅샷, 카메라 이동, UI 입력이 있을 때만 렌더링하여 정적 씬 CPU 점유율을 1% 미만으로 유지.
- **조작 및 UI 스케일링**: 마우스 Orbit/Pan/Zoom, 키보드 카메라 조작(`WASD`, `Q/E`, 화살표, `R`, `G`, `X`, `Space`), DPI 인식 UI 스케일(`Auto`, `100%`–`250%`, `Ctrl + / - / 0`), 크기 조절·접기 가능한 사이드바.

## 스크린샷

| 메인 화면 (ROS 2 연동) | KITTI 64채널 LiDAR | 독립 `ExternalDawnSurface` 예제 |
|---|---|---|
| ![Overview](assets/screenshots/overview.png) | ![KITTI](assets/screenshots/kitti-lidar.png) | ![ExternalDawnSurface](assets/screenshots/external-dawn-surface.png) |

## 빠른 시작

### ROS 2 없이 실행 (합성 데모 및 독립 예제)

```bash
git clone https://github.com/myeongw002/bamboviz.git
cd bamboviz

# 고정 커밋 BamboUI 클론, patches/bamboui/ 적용, Dawn 다운로드 및 libbamboo.so 빌드
./scripts/bootstrap.sh

# 코어, GUI 뷰어, 테스트, 벤치마크, 독립 예제 빌드
./scripts/build.sh --release

# 합성 100만 포인트 데모 실행
./build/bamboviz_app --points 1000000

# ROS 2 없는 독립 ExternalDawnSurface 큐브 예제 실행
./build/examples/minimal_dawn_surface/minimal_dawn_surface
```

### ROS 2 Jazzy 활성화 실행

```bash
source /opt/ros/jazzy/setup.bash
./scripts/build.sh --release --ros2

./build/bamboviz_app --ros-topic /points_raw --fixed-frame map
```

시스템 패키지 요구사항 및 문제 해결은 [`docs/installation.md`](docs/installation.md)를 참고하세요.

## 아키텍처

`bamboviz`는 프레임워크 독립 렌더링 코어(`bamboviz_render`), UI 테마/스케일(`bamboviz_ui_theme`), 선택적 ROS 2 계층(`bamboviz_ros2`), BamboUI 데스크톱 셸(`bamboviz_app`)로 분리되어 있습니다. 스레드 구조, `ActiveCloudState` 원자적 커밋, 이벤트 기반 웨이크업 및 자원 소유권 다이어그램은 [`docs/architecture.md`](docs/architecture.md)에서 확인할 수 있습니다.

## BamboUI 통합 (`ExternalDawnSurface`)

BamboUI 개발자 및 WebGPU 개발자가 ROS 2 없이 공유 디바이스 구조를 검토할 수 있도록 다음을 제공합니다.

- [`patches/bamboui/`](patches/bamboui/README.md) — BamboUI 커밋 `565f68d6` 기준 4개의 분리된 패치
- [`examples/minimal_dawn_surface/`](examples/minimal_dawn_surface/README.md) — ROS 2 없는 독립 회전 큐브 예제
- [`docs/bamboui/external-dawn-surface.md`](docs/bamboui/external-dawn-surface.md) — API, 자원 소유권, 스레드 안전성 및 알려진 제약

## 성능 요약 (통제된 로컬 측정)

측정 환경: Ubuntu 24.04, NVIDIA GeForce RTX 5070 (Vulkan), ROS 2 Jazzy (`rmw_fastrtps_cpp`), Reliable QoS, `n = 3` 반복 (`bamboviz` 뷰포트 `1227×720` vs `rviz2` 창 `1280×720`, `incompatible QoS = 0`).

| 시나리오 | `bamboviz` Event-Driven CPU | `bamboviz` Fixed 60 Hz CPU | `rviz2` 60 Hz CPU | `bamboviz` PSS (MiB) | `rviz2` PSS (MiB) |
|---|---:|---:|---:|---:|---:|
| `Static_1M_Once` | **0.97%** | 12.03% | 3.33% | 152.8 | 206.2 |
| `Dyn_100K_10Hz` | **3.25%** | 12.00% | 6.53% | 108.0 | 124.2 |
| `KITTI_64ch_07` (123K) | **3.42%** | 12.39% | 6.97% | 120.1 | 129.9 |
| `Dyn_1M_10Hz` | **6.72%** | 15.44% | 43.18% | 236.6 | 309.0 |
| `Dyn_1M_30Hz` | **15.86%** | 22.91% | 94.35% | 226.6 | 353.9 |

**한계 고지:** 단일 NVIDIA X11 환경의 측정치이며, RViz2의 내부 렌더링 FPS·메시지 지연·OpenGL 프로세스별 VRAM은 블랙박스 한계로 측정할 수 없습니다. 전체 조건, 과거 오류 정정 이력 및 재현 방법은 [`docs/performance.md`](docs/performance.md)에 정리되어 있습니다.

## 지원 플랫폼

| 플랫폼 | 디스플레이 서버 | GPU 백엔드 | 상태 |
|---|---|---|---|
| Ubuntu 24.04 (`x86_64`) | X11 | Vulkan (NVIDIA RTX 5070) | 검증 완료 |
| Ubuntu 24.04 (`x86_64`) | Wayland | Vulkan | 미검증 |
| AMD / Intel Linux GPU | X11 / Wayland | Vulkan | 미검증 |
| macOS / Windows | Native | Metal / D3D12 | 미검증 |

## 문서

전체 목차: [`docs/README.md`](docs/README.md)

- **사용자:** [설치](docs/installation.md) · [시작하기](docs/getting-started.md) · [사용자 가이드](docs/user-guide.md) · [문제 해결](docs/troubleshooting.md)
- **개발자:** [아키텍처](docs/architecture.md) · [렌더링](docs/rendering.md) · [ROS 2 통합](docs/ros2-integration.md) · [로드맵](docs/roadmap.md)
- **BamboUI 개발자:** [통합 가이드](docs/bamboui/integration.md) · [ExternalDawnSurface](docs/bamboui/external-dawn-surface.md) · [알려진 제약](docs/bamboui/known-limitations.md)
- **연구자:** [성능 및 벤치마크](docs/performance.md)
- **개발 기록:** [저장소 감사](docs/development/repository-audit.md) · [프로젝트 상태](docs/development/PROJECT_STATUS.md) · [연구 로그](docs/development/research/)

## 기여 및 라이선스

- 기여 가이드 및 Clean-room 원칙: [`CONTRIBUTING.md`](CONTRIBUTING.md)
- 라이선스: 저장소 소유자 최종 확인 전 **Apache License 2.0** 초안이 [`LICENSE.PROPOSED`](LICENSE.PROPOSED)에 준비되어 있습니다 ([`docs/development/license-audit.md`](docs/development/license-audit.md)). 서드파티 고지는 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)를 참고하세요.
