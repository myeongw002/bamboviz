# 06. Phase 2 PointCloud 성능 벤치마크 보고서

## 1. 실험 환경 및 프로토콜

| 항목 | 조건 |
|---|---|
| **GPU / Backend** | **NVIDIA GeForce RTX 5070** (`DiscreteGPU`, Dawn / Vulkan, Driver `595.99.02`) |
| **CPU / RAM** | AMD Ryzen 7 9700X (8C/16T), 30 GiB RAM |
| **Build Type** | Release (`-O3 -DNDEBUG`) |
| **Random Seed** | `42` (고정, 데이터 생성 시간과 렌더링 시간 분리 측정) |
| **Limits** | `maxStorageBufferBindingSize = 512 MiB`, `maxBufferSize = 1024 MiB` |
| **GPU TimestampQuery** | 활성화 (`YES`, 10프레임마다 1회 하드웨어 GPU 실행 시간 샘플링) |
| **Raw Data** | `results/benchmark_raw.csv`, `results/benchmark_meta.json`, `results/standalone_1M_30s.csv`, `results/bamboui_1M_30s.csv`, `results/bamboui_scaling.csv` |
| **Plots** | `results/plots/*.png` (10종, `scripts/plot_benchmarks.py`로 재현 가능) |

### 측정 프로토콜 (2계층)
1. **대표 비교(Headline)**: Warm-up **5초**, 측정 **30초**, 독립 반복 **3회** (`standalone_1M_30s.csv`, `bamboui_1M_30s.csv`)
2. **전체 탐색 매트릭스(7개 스위트)**: Warm-up **2초**, 측정 **5초**, `scaling_1280x720` **3회** / 나머지 **2회** (`benchmark_raw.csv`)
   - 참고: `bamboviz_app`(BamboUI 통합)은 X11 컴포지터/Mailbox 출력에서 **120.0 Hz(8.333 ms)**에 페이싱되어 있으므로, 순수 GPU 처리량은 `Standalone`의 `gpu_ms`와 `avg_fps`로, 실제 UI 통합 오버헤드는 `encode_ms`, `cpu_percent`, `ram_rss_mb`, `ram_pss_mb`로 구분하여 해석한다.
   - 참고: `vram_used_mb`는 `nvidia-smi`의 **시스템 전체 GPU VRAM 사용량**(데스크톱 Xorg/GNOME 포함 ~3.5–4.5 GiB 변동)이다.

---

## 2. 대표 결과: 1M 포인트 `Standalone` vs `BamboUI Integrated` (5초+30초×3회)

| 항목 | Dawn Standalone (1M, 1280×720) | BamboUI Integrated (1M, 1280×720) | 비고 |
|---|---:|---:|---|
| **Average FPS** | **3,340.2 FPS** | **119.9 FPS** | BamboUI는 120 Hz 디스플레이 페이싱 |
| **Median Frame Time** | **0.272 ms** | **8.331 ms** | 1/120s = 8.333 ms |
| **P95 Frame Time** | **0.440 ms** | **8.452 ms** | 매우 안정적 |
| **P99 Frame Time** | **0.567 ms** | **8.508 ms** | 120Hz 예산(8.33ms)과 사실상 동일 |
| **Max Frame Time** | 3.624 ms | 56.741 ms | BamboUI 1회 스파이크(X11/OS 스케줄링) |
| **GPU Render Time** | **0.237 ms** | N/A (UI 비동기 미동기화) | 동일 셰이더·동일 디바이스 |
| **CPU Encode Time** | **0.0041 ms** | **0.0128 ms** | **+0.0087 ms** (약 8.7 µs 오버헤드) |
| **Process CPU (1 core 기준)** | 6.8% | **16.3%** | BamboUI UI 레이아웃/이벤트 루프 포함 |
| **RAM RSS / PSS** | 197.5 / 109.7 MiB | **153.7 / 91.7 MiB** | 단일 프로세스, 매우 낮은 메모리 |
| **PointCloud Re-upload (카메라 이동)** | **0 B/frame** | **0 B/frame** | 재업로드 없음 |
| **Idle CPU (정적 씬, 5s)** | — | **0.00%** | 이벤트 기반 대기 검증 완료 |

> **해석**: 100만 포인트 렌더링의 순수 GPU 시간은 **0.237 ms**에 불과하며, BamboUI 통합 시 `ExternalDawnSurface` + 제로카피 합성의 인코딩 오버헤드는 **+8.7 µs**(`0.0041 → 0.0128 ms`)로 무시할 수 있는 수준이다. BamboUI 통합 앱에서는 **5,000,000 포인트까지 120.0 FPS (8.334 ms median, 8.439 ms P99, 16.4% CPU, 214.5 MiB RSS)**를 완벽하게 유지하였다.

---

## 3. Point Count 스케일링 (1280×720, XYZI, LiDARRadial, 1px PointList, CameraMotion)

| Point Count | Avg FPS | Median (ms) | P95 (ms) | P99 (ms) | GPU Time (ms) | Encode (ms) | CPU % | RSS (MiB) | PSS (MiB) | Gen Time (ms) |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 10,000 | 20,097.2 | 0.039 | 0.073 | 0.218 | 0.010 | 0.0029 | 29.3% | 217.0 | 123.2 | 0.24 |
| 100,000 | 12,893.9 | 0.065 | 0.141 | 0.266 | 0.033 | 0.0030 | 19.3% | 217.4 | 123.6 | 2.39 |
| 500,000 | 5,581.1 | 0.157 | 0.306 | 0.446 | 0.123 | 0.0035 | 10.0% | 225.1 | 131.3 | 12.74 |
| **1,000,000** | **3,273.8** | **0.272** | **0.450** | **0.624** | **0.236** | **0.0040** | **6.7%** | **232.8** | **138.9** | **26.07** |
| 2,000,000 | 1,875.4 | 0.476 | 0.824 | 1.080 | 0.433 | 0.0051 | 4.9% | 248.0 | 154.2 | 51.95 |
| 5,000,000 | 963.3 | 0.963 | 1.423 | 1.782 | 0.869 | 0.0091 | 3.7% | 293.8 | 200.0 | 129.09 |
| **10,000,000** | **629.9** | **1.525** | **1.999** | **2.266** | **1.373** | **0.0093** | **2.6%** | **370.1** | **276.2** | **254.24** |

- **1,000만 포인트(160 MiB)**에서도 **629.9 FPS (GPU 1.373 ms)**를 달성하여 60 Hz(16.6 ms) 예산 대비 **12배 이상 여유**를 보인다.
- 포인트 수가 증가하면 CPU %는 오히려 감소(`29.3% → 2.6%`)하는데, 프레임이 GPU 바운드가 되면서 초당 submit 횟수가 줄어들기 때문이다.
- RAM RSS는 `10k(217 MiB) → 10M(370 MiB)`로 포인트 데이터 크기(`+153 MiB`)와 정확히 선형 비례하며 메모리 누수나 불필요한 복제가 없다.

### BamboUI 통합 스케일링 (`bamboui_scaling.csv`, 1280×720)
| Point Count | Avg FPS | Median (ms) | P95 (ms) | P99 (ms) | CPU % | RSS (MiB) | PSS (MiB) | First Frame (ms) |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 100,000 | 120.9 | 8.333 | 8.423 | 8.479 | 15.6% | 139.8 | 77.8 | 242.19 |
| 1,000,000 | 120.0 | 8.333 | 8.412 | 8.439 | 15.8% | 153.6 | 91.5 | 255.87 |
| 5,000,000 | 120.0 | 8.334 | 8.404 | 8.439 | 16.4% | 214.5 | 152.5 | 354.43 |

---

## 4. 버퍼 업데이트 전략 비교 (1M 포인트 @ 20 Hz UpdateOnly)

| 전략 | Avg FPS | Median (ms) | P95 (ms) | P99 (ms) | Max (ms) | Avg Upload CPU (ms) | CPU % | RSS (MiB) | Buffer Allocs |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `BufferRecreation` | 2,806.5 | 0.271 | 0.644 | 1.343 | 6.287 | 0.0244 | 15.1% | 228.7 | **138** |
| `PersistentWriteBuffer` | 2,806.4 | 0.270 | 0.655 | 1.324 | 7.325 | 0.0239 | 14.6% | 228.7 | **0** |
| **`StagingDoubleBuffer`** | **3,076.7** | **0.269** | **0.554** | **1.172** | **3.517** | **0.0064** | **8.5%** | 289.5 | **0** |
| **`StagingTripleBuffer`** | **3,136.8** | **0.270** | **0.523** | **1.024** | **3.390** | **0.0059** | **8.6%** | 319.8 | **0** |

- `BufferRecreation`은 5초 동안 **138회의 버퍼 재할당**과 P99/Max 지연 스파이크(`1.34 ms / 6.29 ms`)를 유발한다.
- **`StagingDoubleBuffer` / `StagingTripleBuffer`**는 `PersistentWriteBuffer` 대비:
  - 평균 CPU 업로드 시간 **3.7×~4.0× 단축** (`0.0239 ms → 0.0059 ms`)
  - 전체 CPU 사용률 **41% 절감** (`14.6% → 8.5%`)
  - Max 지연 **54% 감소** (`7.33 ms → 3.39 ms`)
  - 평균 FPS **+11.8% 향상** (`2,806 → 3,137 FPS`)
- Trade-off: `StagingDoubleBuffer`는 +60 MiB, `StagingTripleBuffer`는 +91 MiB의 추가 RAM/VRAM을 사용한다.

---

## 5. 데이터 갱신 주기 영향 (1M 포인트, `PersistentWriteBuffer`)

| 갱신 주기 | Avg FPS | Median (ms) | P99 (ms) | GPU (ms) | Avg Upload (ms) | CPU % | Bytes/frame |
|---|---:|---:|---:|---:|---:|---:|---:|
| Static (0 Hz) | 3,426.1 | 0.268 | 0.542 | 0.235 | 0.0000 | 6.6% | 0 B |
| 10 Hz | 2,984.7 | 0.274 | 0.897 | 0.237 | 0.0105 | 10.5% | ~52.5 KB |
| 20 Hz | 2,778.9 | 0.275 | 1.103 | 0.238 | 0.0225 | 14.2% | ~114.2 KB |
| 30 Hz | 2,921.3 | 0.271 | **3.631** | 0.237 | 0.0300 | 16.8% | ~163.1 KB |

- GPU 렌더 시간은 갱신 주기와 무관하게 **`0.235–0.238 ms`**로 일정하지만, **30 Hz에서 `PersistentWriteBuffer` P99 지연이 `3.631 ms`까지 급등**한다. 이는 동기 `Queue::WriteBuffer`의 스테이징/드라이버 경로 경합 때문이며, 고주파(20–30 Hz+) 센서 스트림에서는 **Ring-buffered Staging Buffer**가 필수적임을 입증한다.

---

## 6. Point Rendering 방식, 해상도, 레이아웃, 분포 비교 (1M 포인트)

### 6.1 `PointList` (1px) vs `InstancedQuad` (1/3/5px)
| 방식 | Avg FPS | Median (ms) | GPU (ms) | 비고 |
|---|---:|---:|---:|---|
| `PointList 1px` | **3,312.5** | **0.272** | **0.236** | 가장 빠름 (WebGPU 규격상 1px 고정) |
| `InstancedQuad 1px` | 1,755.6 | 0.515 | 0.473 | 2 triangles/point (6 vertices) |
| `InstancedQuad 3px` | 1,761.7 | 0.516 | 0.475 | **1px → 5px 크기 증가에 따른 비용 증가 ≈ 0%** |
| `InstancedQuad 5px` | 1,760.1 | 0.517 | 0.473 | 일반 LiDAR 분포에서는 **Vertex/Primitive 바운드** |

### 6.2 해상도 (`1280×720` vs `1920×1080`, `PointList`)
- `1M @ 1920×1080`: **4,015.8 FPS** (`gpu=0.181 ms`) vs `1M @ 1280×720`: **3,273.8 FPS** (`gpu=0.236 ms`)
- `5M @ 1920×1080`: **1,130.5 FPS** (`gpu=0.757 ms`) vs `5M @ 1280×720`: **963.3 FPS** (`gpu=0.869 ms`)
- 포인트가 더 넓은 픽셀 면적에 분산되어 캐시/ROP 경합 및 오버드로우가 감소하면서 오히려 1080p에서 약간 더 빠른 결과를 보였다. (핵심 병목이 필레이트가 아니라 **Depth/Pixel 충돌 및 Vertex/Geometry 처리**임을 시사)

### 6.3 데이터 레이아웃 (`1M`, `PointList`, Direct GPU Decoding)
| 레이아웃 | Stride | Avg FPS | GPU (ms) | RSS (MiB) |
|---|---:|---:|---:|---:|
| `XYZ` | 12 B | 3,152.4 | 0.237 | 228.3 |
| `XYZI` | 16 B | 3,351.9 | 0.236 | 228.3 |
| `XYZRGB` | 16 B | 3,247.8 | 0.236 | 228.3 |
| `Padded32B` | 32 B | 3,334.3 | 0.238 | 243.6 |

- Raw Storage Buffer(`array<u32>`) 직접 디코딩 방식에서는 12B~32B 패딩 레이아웃 간 **GPU 렌더 시간 차이가 0.002 ms 이내**로 사실상 동일하다. 즉, ROS2 `PointCloud2`의 `point_step`이 32B여도 CPU 리패킹 없이 그대로 업로드하는 Direct Path가 유효하다.

### 6.4 공간 분포 및 Overdraw (`1M`, `InstancedQuad 3px`)
| 분포 | Avg FPS | Median (ms) | GPU (ms) |
|---|---:|---:|---:|
| `UniformRandom` | 1,789.4 | 0.515 | 0.474 |
| `LiDARRadial` | 1,737.9 | 0.528 | 0.474 |
| `GroundPlane` | 1,737.5 | 0.521 | 0.474 |
| `Indoor` | 1,754.8 | 0.519 | 0.473 |
| **`HighOverdraw`** | **1,295.2** | **0.713** | **0.655 (+38%)** |

- 동일 지점 부근에 밀집된 `HighOverdraw` 분포에서만 Fragment/Depth 테스트 경합으로 GPU 시간이 **+38%** 상승하였다.

---

## 7. 생성된 그래프 목록
- [point_count_vs_fps.png](../../../results/plots/point_count_vs_fps.png)
- [point_count_vs_frame_time.png](../../../results/plots/point_count_vs_frame_time.png)
- [point_count_vs_cpu.png](../../../results/plots/point_count_vs_cpu.png)
- [point_count_vs_ram.png](../../../results/plots/point_count_vs_ram.png)
- [point_count_vs_vram.png](../../../results/plots/point_count_vs_vram.png)
- [update_freq_vs_upload_time.png](../../../results/plots/update_freq_vs_upload_time.png)
- [standalone_vs_bamboui.png](../../../results/plots/standalone_vs_bamboui.png)
- [buffer_strategy_comparison.png](../../../results/plots/buffer_strategy_comparison.png)
- [render_mode_comparison.png](../../../results/plots/render_mode_comparison.png)
- [distribution_overdraw.png](../../../results/plots/distribution_overdraw.png)
