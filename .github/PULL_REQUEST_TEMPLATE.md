## Summary
<!-- What changed and why? -->

## Type of Change
- [ ] Bug fix
- [ ] New feature
- [ ] Performance improvement
- [ ] Build / CI / packaging
- [ ] Documentation

## Checklist
- [ ] Keeps `bamboviz_render` and `bamboviz_ui_theme` free of BamboUI/ROS 2 dependencies.
- [ ] No hardcoded user paths (`/home/...`, `/media/...`) or `file://` links added.
- [ ] Follows clean-room policy (no RViz2 source code used).
- [ ] Preserves existing benchmark data under `results/`.
- [ ] Tested locally (`ctest --test-dir build --output-on-failure -V` — state hardware GPU vs CPU-only).

## Test Environment
- **OS / GPU / Driver:**
- **ROS 2 enabled:** Yes / No
