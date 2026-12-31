#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/gpu/gpu_context.hpp>
#include <bamboviz/profiling/profiler.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/scene/point_cloud.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace {

void write_ppm(const std::string& path, const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h) {
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << w << " " << h << "\n255\n";
    for (uint32_t i = 0; i < w * h; ++i) {
        out.write(reinterpret_cast<const char*>(&rgba[i * 4]), 3);
    }
}

} // namespace

int main(int argc, char** argv) {
    uint32_t width = 1280;
    uint32_t height = 720;
    uint32_t point_count = 1'000'000;
    std::string ppm_out;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--points" && i + 1 < argc) point_count = std::stoul(argv[++i]);
        else if (arg == "--width" && i + 1 < argc) width = std::stoul(argv[++i]);
        else if (arg == "--height" && i + 1 < argc) height = std::stoul(argv[++i]);
        else if (arg == "--ppm" && i + 1 < argc) ppm_out = argv[++i];
    }

    bamboviz::StandaloneGpuContext gpu;
    std::string err;
    if (!gpu.init(true, &err)) {
        std::fprintf(stderr, "GPU init failed: %s\n", err.c_str());
        return 1;
    }

    const auto& m = gpu.metadata();
    std::printf("Adapter: %s | Backend: %s | Type: %s | Hardware: %s | TimestampQuery: %s\n",
                m.name.c_str(), m.backend.c_str(), m.adapter_type.c_str(),
                m.is_hardware_gpu ? "YES" : "NO",
                m.has_timestamp_query ? "YES" : "NO");
    std::printf("Limits: maxStorageBufferBindingSize=%llu MiB, maxBufferSize=%llu MiB\n",
                static_cast<unsigned long long>(m.max_storage_buffer_binding_size / (1024 * 1024)),
                static_cast<unsigned long long>(m.max_buffer_size / (1024 * 1024)));

    bamboviz::SceneRenderer renderer;
    if (!renderer.init(gpu.instance(), gpu.device(), gpu.queue(),
                       wgpu::TextureFormat::RGBA8Unorm,
                       wgpu::TextureFormat::Depth32Float, &err)) {
        std::fprintf(stderr, "Renderer init failed: %s\n", err.c_str());
        return 1;
    }

    auto cloud = bamboviz::SyntheticPointCloudGenerator::generate(
        point_count, bamboviz::PointLayout::XYZI, bamboviz::PointDistribution::LiDARRadial, 42u);
    std::printf("Generated %u points (%.2f MiB) in %.2f ms\n",
                cloud.point_count, double(cloud.size_bytes()) / (1024.0 * 1024.0), cloud.generation_ms);

    if (!renderer.set_point_cloud(cloud, bamboviz::BufferStrategy::PersistentWriteBuffer)) {
        std::fprintf(stderr, "Upload failed\n");
        return 1;
    }

    wgpu::TextureDescriptor ctd{};
    ctd.size = {width, height, 1};
    ctd.format = wgpu::TextureFormat::RGBA8Unorm;
    ctd.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
    auto color_tex = gpu.device().CreateTexture(&ctd);
    auto color_view = color_tex.CreateView();

    wgpu::TextureDescriptor dtd{};
    dtd.size = {width, height, 1};
    dtd.format = wgpu::TextureFormat::Depth32Float;
    dtd.usage = wgpu::TextureUsage::RenderAttachment;
    auto depth_tex = gpu.device().CreateTexture(&dtd);
    auto depth_view = depth_tex.CreateView();

    bamboviz::OrbitCamera cam;
    cam.set_viewport(width, height);
    bamboviz::RenderSettings settings{};
    settings.point_mode = bamboviz::PointRenderMode::PointList;

    bamboviz::FrameRenderStats stats{};
    auto enc = gpu.device().CreateCommandEncoder();
    renderer.render(enc, color_view, depth_view, width, height, cam, settings, &stats, true);
    auto cmd = enc.Finish();
    gpu.queue().Submit(1, &cmd);
    double gpu_ms = renderer.read_last_gpu_time_ms();
    gpu.wait_idle();

    std::printf("Rendered 1 frame (%ux%u): encode=%.3f ms, gpu=%.3f ms, draws=%u, pc_upload=%llu B, validation_errors=%llu\n",
                width, height, stats.encode_cpu_ms, gpu_ms, stats.draw_calls,
                static_cast<unsigned long long>(stats.bytes_uploaded_pointcloud),
                static_cast<unsigned long long>(gpu.validation_error_count()));

    if (!ppm_out.empty()) {
        auto pixels = gpu.read_texture_rgba8(color_tex, width, height, false);
        write_ppm(ppm_out, pixels, width, height);
        std::printf("Wrote snapshot: %s\n", ppm_out.c_str());
    }

    auto depth_res = renderer.run_depth_test_verification(gpu);
    std::printf("Depth Test: %s\n", depth_res.message.c_str());
    auto comp_res = renderer.run_compute_verification(gpu);
    std::printf("Compute Test: %s\n", comp_res.message.c_str());

    return (depth_res.passed && comp_res.passed && gpu.validation_error_count() == 0) ? 0 : 1;
}
