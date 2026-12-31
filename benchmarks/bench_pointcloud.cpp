#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/gpu/gpu_context.hpp>
#include <bamboviz/profiling/profiler.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/scene/point_cloud.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct BenchConfig {
    std::string suite_name{};
    uint32_t point_count = 1'000'000;
    bamboviz::PointLayout layout = bamboviz::PointLayout::XYZI;
    bamboviz::PointDistribution dist = bamboviz::PointDistribution::LiDARRadial;
    uint32_t width = 1280;
    uint32_t height = 720;
    bamboviz::PointRenderMode point_mode = bamboviz::PointRenderMode::PointList;
    float point_size_px = 1.0f;
    bamboviz::BufferStrategy strategy = bamboviz::BufferStrategy::PersistentWriteBuffer;
    std::string motion_mode = "Static"; // Static, CameraMotion, UpdateOnly, Camera+Update
    double update_hz = 0.0;             // 0 = static, 10, 20, 30
    double warmup_s = 5.0;
    double duration_s = 30.0;
    uint32_t run_index = 1;
};

struct CsvWriter {
    std::ofstream out;
    explicit CsvWriter(const std::string& path) : out(path) {
        out << "suite,run,point_count,layout,distribution,resolution,point_mode,point_size_px,"
               "buffer_strategy,motion_mode,update_hz,samples,duration_s,avg_fps,"
               "avg_frame_ms,median_frame_ms,p95_frame_ms,p99_frame_ms,max_frame_ms,"
               "avg_gpu_ms,p95_gpu_ms,avg_encode_ms,avg_upload_ms,cpu_percent,"
               "ram_rss_mb,ram_pss_mb,gpu_util_percent,vram_used_mb,"
               "bytes_uploaded_per_frame,buffer_allocations,dropped_frames,gen_ms\n";
    }
    void write(const BenchConfig& c, const bamboviz::FrameSummary& s, double gen_ms) {
        out << c.suite_name << "," << c.run_index << "," << c.point_count << ","
            << bamboviz::to_string(c.layout) << "," << bamboviz::to_string(c.dist) << ","
            << c.width << "x" << c.height << ","
            << bamboviz::to_string(c.point_mode) << "," << c.point_size_px << ","
            << bamboviz::to_string(c.strategy) << "," << c.motion_mode << "," << c.update_hz << ","
            << s.sample_count << "," << s.duration_s << "," << s.avg_fps << ","
            << s.avg_frame_ms << "," << s.median_frame_ms << "," << s.p95_frame_ms << ","
            << s.p99_frame_ms << "," << s.max_frame_ms << ","
            << s.avg_gpu_ms << "," << s.p95_gpu_ms << ","
            << s.avg_encode_ms << "," << s.avg_upload_ms_per_frame << ","
            << s.cpu_percent << "," << s.ram_rss_mb << "," << s.ram_pss_mb << ","
            << s.gpu_util_percent << "," << s.vram_used_mb << ","
            << s.bytes_uploaded_per_frame << "," << s.buffer_allocations << ","
            << s.missed_frame_deadlines << "," << gen_ms << "\n";
        out.flush();
    }
};

bamboviz::FrameSummary run_case(bamboviz::StandaloneGpuContext& gpu,
                                bamboviz::SceneRenderer& renderer,
                                const BenchConfig& cfg,
                                bamboviz::SyntheticCloud& cloud) {
    wgpu::TextureDescriptor ctd{};
    ctd.size = {cfg.width, cfg.height, 1};
    ctd.format = wgpu::TextureFormat::RGBA8Unorm;
    ctd.usage = wgpu::TextureUsage::RenderAttachment;
    auto color_tex = gpu.device().CreateTexture(&ctd);
    auto color_view = color_tex.CreateView();

    wgpu::TextureDescriptor dtd{};
    dtd.size = {cfg.width, cfg.height, 1};
    dtd.format = wgpu::TextureFormat::Depth32Float;
    dtd.usage = wgpu::TextureUsage::RenderAttachment;
    auto depth_tex = gpu.device().CreateTexture(&dtd);
    auto depth_view = depth_tex.CreateView();

    bamboviz::OrbitCamera cam;
    cam.set_viewport(cfg.width, cfg.height);

    bamboviz::RenderSettings rs{};
    rs.point_mode = cfg.point_mode;
    rs.point_size_px = cfg.point_size_px;
    rs.buffer_strategy = cfg.strategy;

    renderer.set_point_cloud(cloud, cfg.strategy);
    const uint64_t allocs_before = renderer.total_buffer_allocations();

    const bool do_camera = (cfg.motion_mode == "CameraMotion" || cfg.motion_mode == "Camera+Update");
    const bool do_update = (cfg.update_hz > 0.0);
    const double update_interval_s = do_update ? (1.0 / cfg.update_hz) : 1e9;

    const auto run_phase = [&](double seconds, bool measure, bamboviz::Profiler& prof) {
        if (measure) prof.start_window();
        const auto phase_start = std::chrono::steady_clock::now();
        double last_update_s = 0.0;
        uint32_t frame_idx = 0;

        while (true) {
            const auto f0 = std::chrono::steady_clock::now();
            const double elapsed_s = std::chrono::duration<double>(f0 - phase_start).count();
            if (elapsed_s >= seconds) break;

            if (do_camera) {
                cam.rotate(0.45f, 0.0f);
            }
            if (do_update && (elapsed_s - last_update_s) >= update_interval_s) {
                last_update_s = elapsed_s;
                renderer.set_point_cloud(cloud, cfg.strategy);
            }

            bamboviz::FrameRenderStats fs{};
            const bool sample_ts = measure && renderer.supports_gpu_timestamps() && (frame_idx % 10 == 0);
            auto enc = gpu.device().CreateCommandEncoder();
            renderer.render(enc, color_view, depth_view, cfg.width, cfg.height,
                            cam, rs, &fs, sample_ts);
            auto cmd = enc.Finish();
            gpu.queue().Submit(1, &cmd);

            double gpu_ms = -1.0;
            if (sample_ts) {
                gpu_ms = renderer.read_last_gpu_time_ms();
            } else {
                // Keep GPU queue bounded so frame time measures real pipeline throughput rather than infinite async backlog.
                gpu.wait_idle();
            }

            const auto f1 = std::chrono::steady_clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(f1 - f0).count();
            if (measure) {
                prof.record_frame(frame_ms, fs.encode_cpu_ms, fs.upload_cpu_ms, gpu_ms,
                                  fs.bytes_uploaded_pointcloud, fs.upload_occurred, -1.0, false);
            }
            ++frame_idx;
        }
    };

    bamboviz::Profiler prof;
    run_phase(cfg.warmup_s, false, prof);
    run_phase(cfg.duration_s, true, prof);
    gpu.wait_idle();
    return prof.finish_window(renderer.total_buffer_allocations() - allocs_before, true);
}

} // namespace

int main(int argc, char** argv) {
    std::string out_dir = "results";
    double warmup_s = 5.0;
    double duration_s = 30.0;
    uint32_t repeats = 3;
    std::string suite = "core"; // core, single1m
    std::string csv_name = "benchmark_raw.csv";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--output-dir" && i + 1 < argc) out_dir = argv[++i];
        else if (arg == "--warmup" && i + 1 < argc) warmup_s = std::stod(argv[++i]);
        else if (arg == "--duration" && i + 1 < argc) duration_s = std::stod(argv[++i]);
        else if (arg == "--repeats" && i + 1 < argc) repeats = std::stoul(argv[++i]);
        else if (arg == "--suite" && i + 1 < argc) suite = argv[++i];
        else if (arg == "--csv-name" && i + 1 < argc) csv_name = argv[++i];
    }

    fs::create_directories(out_dir);

    bamboviz::StandaloneGpuContext gpu;
    std::string err;
    if (!gpu.init(true, &err)) {
        std::fprintf(stderr, "GPU init failed: %s\n", err.c_str());
        return 1;
    }

    const auto& m = gpu.metadata();
    std::printf("=== bamboviz Phase 2 Benchmark ===\n");
    std::printf("Adapter: %s | Backend: %s | Type: %s | TimestampQuery: %s\n",
                m.name.c_str(), m.backend.c_str(), m.adapter_type.c_str(),
                m.has_timestamp_query ? "YES" : "NO");
    std::printf("MaxStorageBinding: %llu MiB | MaxBuffer: %llu MiB\n",
                static_cast<unsigned long long>(m.max_storage_buffer_binding_size / (1024 * 1024)),
                static_cast<unsigned long long>(m.max_buffer_size / (1024 * 1024)));
    std::printf("Protocol: suite=%s warmup=%.1fs duration=%.1fs repeats=%u\n\n",
                suite.c_str(), warmup_s, duration_s, repeats);

    bamboviz::SceneRenderer renderer;
    if (!renderer.init(gpu.instance(), gpu.device(), gpu.queue(),
                       wgpu::TextureFormat::RGBA8Unorm,
                       wgpu::TextureFormat::Depth32Float, &err)) {
        std::fprintf(stderr, "Renderer init failed: %s\n", err.c_str());
        return 1;
    }

    std::vector<BenchConfig> cases;

    if (suite == "single1m") {
        BenchConfig c;
        c.suite_name = "standalone_1M_30s";
        c.point_count = 1'000'000;
        c.motion_mode = "CameraMotion";
        c.warmup_s = warmup_s;
        c.duration_s = duration_s;
        cases.push_back(c);
    } else {

    // 1. Point Count Scaling (Static & CameraMotion, 1280x720, PointList, XYZI)
    const uint32_t counts[] = {10'000, 100'000, 500'000, 1'000'000, 2'000'000, 5'000'000, 10'000'000};
    for (uint32_t n : counts) {
        if (uint64_t(n) * 16ull > m.max_storage_buffer_binding_size) {
            std::printf("[SKIP] %u points exceeds maxStorageBufferBindingSize\n", n);
            continue;
        }
        BenchConfig c;
        c.suite_name = "scaling_1280x720";
        c.point_count = n;
        c.motion_mode = "CameraMotion";
        c.warmup_s = warmup_s;
        c.duration_s = duration_s;
        cases.push_back(c);
    }

    // 2. Buffer Update Strategies (1M points, 20Hz update)
    const bamboviz::BufferStrategy strategies[] = {
        bamboviz::BufferStrategy::BufferRecreation,
        bamboviz::BufferStrategy::PersistentWriteBuffer,
        bamboviz::BufferStrategy::SyncStagingDoubleBuffer,
        bamboviz::BufferStrategy::SyncStagingTripleBuffer,
    };
    for (auto st : strategies) {
        BenchConfig c;
        c.suite_name = "buffer_strategy_1M_20Hz";
        c.point_count = 1'000'000;
        c.strategy = st;
        c.motion_mode = "UpdateOnly";
        c.update_hz = 20.0;
        c.warmup_s = std::min(warmup_s, 2.0);
        c.duration_s = std::min(duration_s, 10.0);
        cases.push_back(c);
    }

    // 3. Update Frequency Sweep (1M points, 0/10/20/30 Hz, PersistentWriteBuffer)
    for (double hz : {0.0, 10.0, 20.0, 30.0}) {
        BenchConfig c;
        c.suite_name = "update_freq_1M";
        c.point_count = 1'000'000;
        c.motion_mode = hz == 0.0 ? "Static" : "Camera+Update";
        c.update_hz = hz;
        c.warmup_s = std::min(warmup_s, 2.0);
        c.duration_s = std::min(duration_s, 10.0);
        cases.push_back(c);
    }

    // 4. Point Rendering Mode (1M points: 1px PointList vs 1px/3px/5px InstancedQuad)
    {
        BenchConfig c;
        c.suite_name = "render_mode_1M";
        c.point_count = 1'000'000;
        c.motion_mode = "CameraMotion";
        c.point_mode = bamboviz::PointRenderMode::PointList;
        c.point_size_px = 1.0f;
        c.warmup_s = std::min(warmup_s, 2.0);
        c.duration_s = std::min(duration_s, 10.0);
        cases.push_back(c);
        for (float px : {1.0f, 3.0f, 5.0f}) {
            c.point_mode = bamboviz::PointRenderMode::InstancedQuad;
            c.point_size_px = px;
            cases.push_back(c);
        }
    }

    // 5. Resolution (1920x1080 at 1M & 5M)
    for (uint32_t n : {1'000'000u, 5'000'000u}) {
        BenchConfig c;
        c.suite_name = "resolution_1920x1080";
        c.point_count = n;
        c.width = 1920;
        c.height = 1080;
        c.motion_mode = "CameraMotion";
        c.warmup_s = std::min(warmup_s, 2.0);
        c.duration_s = std::min(duration_s, 10.0);
        cases.push_back(c);
    }

    // 6. Data Layouts (1M points: XYZ, XYZI, XYZRGB, Padded32B)
    for (auto ly : {bamboviz::PointLayout::XYZ, bamboviz::PointLayout::XYZI,
                    bamboviz::PointLayout::XYZRGB, bamboviz::PointLayout::Padded32B}) {
        BenchConfig c;
        c.suite_name = "layout_1M";
        c.point_count = 1'000'000;
        c.layout = ly;
        c.motion_mode = "CameraMotion";
        c.warmup_s = std::min(warmup_s, 2.0);
        c.duration_s = std::min(duration_s, 10.0);
        cases.push_back(c);
    }

    // 7. Spatial Distributions (1M points, InstancedQuad 3px to expose overdraw)
    for (auto d : {bamboviz::PointDistribution::UniformRandom,
                   bamboviz::PointDistribution::LiDARRadial,
                   bamboviz::PointDistribution::GroundPlane,
                   bamboviz::PointDistribution::Indoor,
                   bamboviz::PointDistribution::HighOverdraw}) {
        BenchConfig c;
        c.suite_name = "distribution_1M_quad3px";
        c.point_count = 1'000'000;
        c.dist = d;
        c.point_mode = bamboviz::PointRenderMode::InstancedQuad;
        c.point_size_px = 3.0f;
        c.motion_mode = "CameraMotion";
        c.warmup_s = std::min(warmup_s, 2.0);
        c.duration_s = std::min(duration_s, 10.0);
        cases.push_back(c);
    }
    } // end else (suite != single1m)

    CsvWriter csv(out_dir + "/" + csv_name);

    // Save metadata JSON.
    {
        std::ofstream jout(out_dir + "/benchmark_meta.json");
        jout << "{\n"
             << "  \"adapter_name\": \"" << m.name << "\",\n"
             << "  \"backend\": \"" << m.backend << "\",\n"
             << "  \"adapter_type\": \"" << m.adapter_type << "\",\n"
             << "  \"is_hardware_gpu\": " << (m.is_hardware_gpu ? "true" : "false") << ",\n"
             << "  \"has_timestamp_query\": " << (m.has_timestamp_query ? "true" : "false") << ",\n"
             << "  \"max_storage_buffer_binding_size\": " << m.max_storage_buffer_binding_size << ",\n"
             << "  \"max_buffer_size\": " << m.max_buffer_size << ",\n"
             << "  \"warmup_s\": " << warmup_s << ",\n"
             << "  \"duration_s\": " << duration_s << ",\n"
             << "  \"repeats\": " << repeats << "\n"
             << "}\n";
    }

    for (auto& cfg : cases) {
        auto cloud = bamboviz::SyntheticPointCloudGenerator::generate(
            cfg.point_count, cfg.layout, cfg.dist, 42u);
        const uint32_t reps = (cfg.suite_name == "scaling_1280x720" || cfg.suite_name == "standalone_1M_30s") ? repeats : std::min(repeats, 2u);
        for (uint32_t r = 1; r <= reps; ++r) {
            cfg.run_index = r;
            const auto sum = run_case(gpu, renderer, cfg, cloud);
            csv.write(cfg, sum, cloud.generation_ms);
            std::printf("[%s r%u] pts=%u %s %s %s %.0fpx %.0fHz -> fps=%.1f med=%.3fms p95=%.3fms gpu=%.3fms up=%.3fms cpu=%.1f%% rss=%.1fMiB vram=%.0fMiB alloc=%llu\n",
                        cfg.suite_name.c_str(), r, cfg.point_count,
                        bamboviz::to_string(cfg.layout),
                        bamboviz::to_string(cfg.dist),
                        bamboviz::to_string(cfg.point_mode),
                        cfg.point_size_px, cfg.update_hz,
                        sum.avg_fps, sum.median_frame_ms, sum.p95_frame_ms,
                        sum.avg_gpu_ms, sum.avg_upload_ms_per_frame, sum.cpu_percent,
                        sum.ram_rss_mb, sum.vram_used_mb,
                        static_cast<unsigned long long>(sum.buffer_allocations));
            std::fflush(stdout);
        }
    }

    renderer.shutdown();
    gpu.shutdown();
    std::printf("\nBenchmark complete. Raw CSV saved to %s/benchmark_raw.csv\n", out_dir.c_str());
    return 0;
}
