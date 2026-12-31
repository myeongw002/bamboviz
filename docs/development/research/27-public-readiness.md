# 27. 공개 준비도 감사 및 최종 판정 (Phase 3.7)

- **작성 시점:** Phase 3.7 완료 (2027-01-01)
- **참고 커밋 계보:** `bece0f8` (Phase 3.6) → `1ff0b75` / `d114e0f` (Phase 3.7 수정·검증) → `89767e0` (벤치마크) → `c5b2bbb` (4×30분 Soak)

---

## 1. 두 가지 분리된 준비도 판정

### A. BamboUI 개발자 피드백 공유 준비도: **조건부 준비 완료 (READY WITH NOTES)**

**근거:**
- ROS 2 없이 빌드·실행 가능한 독립 데모(`examples/minimal_dawn_surface/`)와 정렬된 4개 패치(`patches/bamboui/0001..0004*.patch`)가 고정 커밋 `565f68d6`에 깔끔하게 적용/역적용된다.
- Phase 3.7에서 `CustomPaintSource::frame_complete()`를 추가 `renderer.cpp` 수정 없이 post-submit 콜백으로 재사용하고, `external_next_time` 고정 격자 페이싱으로 60 Hz 드리프트(`65.5–73.5 → 59.3–59.9 Hz`)를 해결한 실전 검증 사례가 확보되었다.
- `docs/bamboui/external-dawn-surface.md` 및 `docs/development/outreach/*.md` 초안에 측정된 수치, 스레드 안전성, 소유권 계약, 그리고 미검증 플랫폼 한계가 정직하게 정리되어 있다.

**사전 확인 사항 (메모):**
- 외부 게시(이슈/디스커션/PR)는 저장소 소유자가 직접 검토 후 수행한다.
- Linux X11 + Vulkan (NVIDIA) 외 백엔드는 미검증임을 계속 명시한다.

### B. 일반 공개 오픈소스 릴리스 준비도: **조건부 보류 (READY AFTER OWNER ACTIONS)**

**완료된 항목:**
- `ctest` `4/4` PASS, Event-driven `9/9` PASS, `D0–D8` `125/125` valid (`n=5×30s`), `S1–S2` `19/20` valid (`S1` 타임아웃 투명 보존), 외부 `Xlib` 시각 최신성 `100/100`, 4×30분(`7,231.77 s`) Soak `4/4` PASS.
- 하드코딩 개인 경로 및 `file://` 링크 제거, `README.md` / `README.ko.md` / `THIRD_PARTY_NOTICES.md` / `CONTRIBUTING.md` / `CHANGELOG.md` / Issue·PR 템플릿 정비.
- 기존 `results/phase_3_5/` 및 `results/phase_3_6/` 보존, Clean-room 원칙 준수.

**소유자 결정이 필요한 잔여 항목 (자동 완료 금지):**
1. **루트 `LICENSE` 확정:** 현재 `LICENSE.PROPOSED` (Apache-2.0 초안)만 존재하며, 저장소 소유자(`myeongw002`)가 저작권 귀속 및 기관 정책을 확인한 뒤 `LICENSE`로 확정해야 한다.
2. **GitHub Actions 활성화:** `docs/development/ci.yml.template`은 YAML 검증을 통과했으나, 현재 PAT에 `workflow` 스코프가 없어 `.github/workflows/ci.yml`로 자동 푸시하지 않았다. 소유자가 웹 UI 또는 `workflow` 권한 토큰으로 배치해야 한다.
3. **바이너리 재배포 시 라이선스 문구 포함:** Dawn (`BSD-3-Clause`), Inter 폰트 (`OFL-1.1`), ROS 2 전이 패키지 copyright 확인 (`docs/development/license-audit.md`).
4. **KITTI 스크린샷 약관 확인:** `assets/screenshots/kitti-lidar.png` 등은 사용자 제공 KITTI 데이터 시각화 화면이며, 원 데이터셋은 저장소에 포함되지 않는다.
5. **플랫폼 및 기능 범위 고지:** Wayland / AMD / Intel GPU 미검증, 현재 디스플레이는 `PointCloud2` 중심(초기 `0.x` 개발 단계).

---

## 2. Phase 3.7 체크리스트 요약

| 영역 | 결과 | 근거 |
|---|---|---|
| Phase 3.6 감사 및 페이싱 수정 | 완료 | `59.3–59.9 Hz` 고정 격자 확인 (`12_phase36_audit_vs_phase37.png`) |
| 카운터 분리 (`encoded` vs `submitted` vs `completed`) | 완료 | `frame_complete()` post-submit 훅 연동 |
| Validity Gate & `ready-file` 동기화 | 완료 | `D0–D8` 125/125 valid, `invalid_runs.csv` 투명 보존 |
| Event-driven Lost Wake-up & 응답성 | 완료 | `9/9 PASS` (30 s idle → `0.82 ms` wake-up) |
| Controlled vs Practical `n=5×30s` 비교 | 완료 | `results/phase_3_7/benchmarks/final_benchmark.csv` |
| 외부 Xlib 시각 최신성 검증 | 완료 | `>41 Hz` 캡처에서 3개 대상 모두 `100/100` (`10.0 Hz`) |
| 4 × 30분 (`1,800 s`) 장시간 Soak | 완료 | `4/4 PASS` (총 `7,231.77 s`, `validation_errors=0`) |
| 12개 영어 차트 생성 | 완료 | `results/phase_3_7/plots/01–12*.png` |
| Clean-room 원칙 & 기존 데이터 보존 | 완료 | RViz2 내부 소스 미열람, `phase_3_5/`·`phase_3_6/` 보존 |
| 루트 `LICENSE` / `.github/workflows/ci.yml` | 소유자 결정 대기 | `LICENSE.PROPOSED`, `docs/development/ci.yml.template` |
