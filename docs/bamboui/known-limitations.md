# Known Limitations (BamboUI Integration)

1. **Pinned Upstream Commit & Dawn ABI:** `patches/bamboui/` targets commit `565f68d6b8b2f73ceb029fe24d9457e6ad1cd3b7` and Dawn tag `5d740418dea3c204d82fc369305bd5f8c76f1d49`. Upgrading either requires re-verifying patches and Dawn C++ header ABI compatibility.
2. **Platform Testing Scope:** Tested only on **Ubuntu 24.04 x86_64 + X11 + Vulkan (NVIDIA RTX 5070)**. Wayland (`BAMBOO_WAYLAND=ON`), AMD/Intel Vulkan drivers, macOS Metal, and Windows D3D12 are currently untested.
3. **Secondary Pointer Button Drag:** BamboUI invokes `on_pointer_move` only while the left mouse button (`m_pressed`) is held. `bamboviz` handles right/middle-click Pan via `on_hover_move` as a workaround.
4. **No Built-in Device-Lost Recovery:** `ExternalDawnContext::device_generation` is exposed, but automatic resource rebuild on `DeviceLost` is not yet implemented in `bamboviz_app`.
5. **Startup Time:** Dawn Vulkan initialization (`device` + `surface` + pipeline cache) takes ~150–210 ms on RTX 5070, placing total time-to-first-frame at ~250–330 ms (vs ~120–190 ms for RViz2 window visibility).
6. **X11 Window Capture Artifacts:** External `import -window <id>` captures of static (non-repainting) windows can occasionally show stale X11 compositor backing-store pixels; root-window cropped captures (`import -window root -crop WxH+X+Y`) avoid this artifact.
7. **Font Coverage:** BamboUI embeds Latin fonts (`Inter`, `Lilex`, `ObelMono`). Korean/CJK UI glyphs depend on system fallback fonts.
8. **Not Official BamboUI API:** `ExternalDawnSurface` is a local patch maintained in `bamboviz` and is not part of upstream BamboUI.
