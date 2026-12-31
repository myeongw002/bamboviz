#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/gpu/gpu_context.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/scene/point_cloud.hpp>

#include <cstdio>
#include <string>
#include <vector>

namespace {
int g_failures = 0;

void check(bool cond, const char* name, const std::string& detail = {}) {
    if (cond) {
        std::printf("[PASS] %s%s%s\n", name, detail.empty() ? "" : " — ", detail.c_str());
    } else {
        ++g_failures;
        std::printf("[FAIL] %s%s%s\n", name, detail.empty() ? "" : " — ", detail.c_str());
    }
}
} // namespace

int main() {
    bamboviz::StandaloneGpuContext gpu;
    std::string err;
    check(gpu.init(true, &err), "Initialize Dawn Vulkan GPU context", err);
    if (!gpu.valid()) return 1;

    const auto& m = gpu.metadata();
    std::printf("       Adapter: %s | Backend: %s | Type: %s | TimestampQuery: %s | MaxSSBO: %llu MiB\n",
                m.name.c_str(), m.backend.c_str(), m.adapter_type.c_str(),
                m.has_timestamp_query ? "YES" : "NO",
                static_cast<unsigned long long>(m.max_storage_buffer_binding_size / (1024 * 1024)));

    // Checklist 11 & 12: Hardware GPU (not SwiftShader / llvmpipe CPU)
    check(m.is_hardware_gpu, "Hardware GPU detected (not software renderer)", m.name + " (" + m.adapter_type + ")");
    check(m.backend == "Vulkan", "Vulkan backend active", m.backend);

    // Checklist 1: Custom WGSL shader compilation & pipeline creation
    bamboviz::SceneRenderer renderer;
    check(renderer.init(gpu.instance(), gpu.device(), gpu.queue(),
                        wgpu::TextureFormat::RGBA8Unorm,
                        wgpu::TextureFormat::Depth32Float, &err),
          "Compile WGSL shaders & create render/compute pipelines", err);

    // Checklist 3: Depth Test verification in BOTH draw orders
    auto depth_res = renderer.run_depth_test_verification(gpu);
    char dbuf[160];
    std::snprintf(dbuf, sizeof(dbuf), "AB=(%u,%u,%u) BA=(%u,%u,%u)",
                  depth_res.center_pixel_order_ab[0], depth_res.center_pixel_order_ab[1], depth_res.center_pixel_order_ab[2],
                  depth_res.center_pixel_order_ba[0], depth_res.center_pixel_order_ba[1], depth_res.center_pixel_order_ba[2]);
    check(depth_res.passed, "Depth Test occlusion (both draw orders AB & BA)", dbuf);

    // Compute Shader verification (Section 7.3)
    auto comp_res = renderer.run_compute_verification(gpu);
    check(comp_res.passed, "Compute Shader dispatch & atomic readback", comp_res.message);

    // Checklist 2: PointList & InstancedQuad rendering with readback
    auto cloud = bamboviz::SyntheticPointCloudGenerator::generate(
        50'000, bamboviz::PointLayout::XYZI, bamboviz::PointDistribution::LiDARRadial, 42u);
    check(renderer.set_point_cloud(cloud, bamboviz::BufferStrategy::PersistentWriteBuffer),
          "Upload 50k XYZI point cloud to GPU storage buffer");
    const uint64_t allocs_after_upload = renderer.total_buffer_allocations();

    auto make_target = [&](uint32_t w, uint32_t h) {
        wgpu::TextureDescriptor ctd{};
        ctd.size = {w, h, 1}; ctd.format = wgpu::TextureFormat::RGBA8Unorm;
        ctd.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
        wgpu::TextureDescriptor dtd{};
        dtd.size = {w, h, 1}; dtd.format = wgpu::TextureFormat::Depth32Float;
        dtd.usage = wgpu::TextureUsage::RenderAttachment;
        return std::pair{gpu.device().CreateTexture(&ctd), gpu.device().CreateTexture(&dtd)};
    };

    auto [color_tex, depth_tex] = make_target(640, 360);
    bamboviz::OrbitCamera cam;
    cam.set_viewport(640, 360);
    bamboviz::RenderSettings settings{};
    settings.point_mode = bamboviz::PointRenderMode::PointList;

    bamboviz::FrameRenderStats st{};
    {
        auto enc = gpu.device().CreateCommandEncoder();
        renderer.render(enc, color_tex.CreateView(), depth_tex.CreateView(), 640, 360, cam, settings, &st, true);
        auto cmd = enc.Finish();
        gpu.queue().Submit(1, &cmd);
        gpu.wait_idle();
    }
    auto px_pl = gpu.read_texture_rgba8(color_tex, 640, 360, false);
    uint64_t non_bg_pl = 0;
    for (size_t i = 0; i < 640u * 360u; ++i) {
        if (px_pl[i * 4 + 0] != 19 || px_pl[i * 4 + 1] != 22 || px_pl[i * 4 + 2] != 27) ++non_bg_pl;
    }
    check(non_bg_pl > 500, "PointList rendering produces visible pixels", std::to_string(non_bg_pl) + " lit pixels");

    // Checklist 4 & 5: Camera motion does NOT re-upload or reallocate point cloud buffer
    uint64_t upload_bytes_on_camera = 0;
    for (int f = 0; f < 10; ++f) {
        cam.rotate(5.0f, 1.0f);
        bamboviz::FrameRenderStats cfs{};
        auto enc = gpu.device().CreateCommandEncoder();
        renderer.render(enc, color_tex.CreateView(), depth_tex.CreateView(), 640, 360, cam, settings, &cfs, false);
        auto cmd = enc.Finish();
        gpu.queue().Submit(1, &cmd);
        upload_bytes_on_camera += cfs.bytes_uploaded_pointcloud;
    }
    gpu.wait_idle();
    check(upload_bytes_on_camera == 0, "Zero point cloud re-upload on camera motion");
    check(renderer.total_buffer_allocations() == allocs_after_upload,
          "Zero buffer reallocation on camera motion",
          "allocs=" + std::to_string(renderer.total_buffer_allocations()));

    // Instanced Quad rendering test
    settings.point_mode = bamboviz::PointRenderMode::InstancedQuad;
    settings.point_size_px = 5.0f;
    {
        auto enc = gpu.device().CreateCommandEncoder();
        renderer.render(enc, color_tex.CreateView(), depth_tex.CreateView(), 640, 360, cam, settings, &st, false);
        auto cmd = enc.Finish();
        gpu.queue().Submit(1, &cmd);
        gpu.wait_idle();
    }
    auto px_q = gpu.read_texture_rgba8(color_tex, 640, 360, false);
    uint64_t non_bg_q = 0;
    for (size_t i = 0; i < 640u * 360u; ++i) {
        if (px_q[i * 4 + 0] != 19 || px_q[i * 4 + 1] != 22 || px_q[i * 4 + 2] != 27) ++non_bg_q;
    }
    check(non_bg_q > non_bg_pl, "InstancedQuad (5px) covers more pixels than 1px PointList",
          "quad=" + std::to_string(non_bg_q) + " vs pointlist=" + std::to_string(non_bg_pl));

    // Checklist 6: Resize stress test (20 resizes)
    const uint32_t sizes[][2] = {
        {640, 480}, {1280, 720}, {800, 600}, {1920, 1080}, {1024, 768}
    };
    bool resize_ok = true;
    for (int i = 0; i < 20; ++i) {
        const uint32_t w = sizes[i % 5][0];
        const uint32_t h = sizes[i % 5][1];
        auto [ct, dt] = make_target(w, h);
        cam.set_viewport(w, h);
        auto enc = gpu.device().CreateCommandEncoder();
        resize_ok &= renderer.render(enc, ct.CreateView(), dt.CreateView(), w, h, cam, settings, nullptr, false);
        auto cmd = enc.Finish();
        gpu.queue().Submit(1, &cmd);
    }
    gpu.wait_idle();
    check(resize_ok, "Resize stress test (20 resizes 640x480..1920x1080)");

    // Checklist 9: Zero GPU validation errors
    check(gpu.validation_error_count() == 0, "Zero WebGPU validation errors",
          "count=" + std::to_string(gpu.validation_error_count()));

    // GPU Timestamp Query check
    if (renderer.supports_gpu_timestamps()) {
        auto enc = gpu.device().CreateCommandEncoder();
        renderer.render(enc, color_tex.CreateView(), depth_tex.CreateView(), 640, 360, cam, settings, nullptr, true);
        auto cmd = enc.Finish();
        gpu.queue().Submit(1, &cmd);
        const double gpu_ms = renderer.read_last_gpu_time_ms();
        check(gpu_ms >= 0.0, "GPU TimestampQuery returns valid execution time",
              std::to_string(gpu_ms) + " ms");
    } else {
        std::printf("[INFO] GPU TimestampQuery not supported on this device\n");
    }

    renderer.shutdown();
    gpu.shutdown();

    std::printf("\nTotal failures: %d\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
