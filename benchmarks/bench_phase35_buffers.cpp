#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/gpu/gpu_context.hpp>
#include <bamboviz/profiling/profiler.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/scene/point_cloud.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct Case {
    uint32_t pts;
    double hz;
};

bamboviz::FrameSummary run_case(bamboviz::StandaloneGpuContext& gpu,
                                bamboviz::SceneRenderer& renderer,
                                bamboviz::BufferStrategy strat,
                                uint32_t pts,
                                double update_hz,
                                double warmup_s,
                                double duration_s,
                                bool use_fence,
                                uint64_t& out_attempts,
                                uint64_t& out_success,
                                uint64_t& out_skips,
                                uint64_t& out_alloc_fails) {
    constexpr uint32_t W = 1280, H = 720;
    wgpu::TextureDescriptor ctd{};
    ctd.size = {W, H, 1}; ctd.format = wgpu::TextureFormat::RGBA8Unorm;
    ctd.usage = wgpu::TextureUsage::RenderAttachment;
    auto color_tex = gpu.device().CreateTexture(&ctd);
    auto color_view = color_tex.CreateView();

    wgpu::TextureDescriptor dtd{};
    dtd.size = {W, H, 1}; dtd.format = wgpu::TextureFormat::Depth32Float;
    dtd.usage = wgpu::TextureUsage::RenderAttachment;
    auto depth_tex = gpu.device().CreateTexture(&dtd);
    auto depth_view = depth_tex.CreateView();

    bamboviz::OrbitCamera cam;
    cam.set_viewport(W, H);
    bamboviz::RenderSettings rs{};
    rs.point_mode = bamboviz::PointRenderMode::PointList;
    rs.buffer_strategy = strat;

    auto cloud = bamboviz::SyntheticPointCloudGenerator::generate(
        pts, bamboviz::PointLayout::XYZI, bamboviz::PointDistribution::LiDARRadial, 42u);

    renderer.clear_active_cloud();
    renderer.set_buffer_strategy(strat);
    bool dummy = false;
    renderer.set_point_cloud(cloud, strat, &dummy);
    gpu.wait_idle();
    renderer.poll_async_buffers();

    const uint64_t skip0 = renderer.busy_skipped_uploads();
    const uint64_t fail0 = renderer.allocation_failures();
    const uint64_t alloc0 = renderer.total_buffer_allocations();
    auto inflight = std::make_shared<std::atomic<uint32_t>>(0);

    out_attempts = 0;
    out_success = 0;

    auto run_phase = [&](double seconds, bool measure, bamboviz::Profiler& prof) {
        if (measure) {
            prof.start_window();
            out_attempts = 0;
            out_success = 0;
        }
        const auto t0 = std::chrono::steady_clock::now();
        double last_up = 0.0;
        const double interval = update_hz > 0.0 ? (1.0 / update_hz) : 1e9;
        uint32_t fi = 0;
        bamboviz::ActiveCloudState st{};
        st.sequence_id = 1;
        st.layout = renderer.layout_desc();
        st.valid = true;

        while (true) {
            const auto f0 = std::chrono::steady_clock::now();
            const double elapsed = std::chrono::duration<double>(f0 - t0).count();
            if (elapsed >= seconds) break;

            cam.rotate(0.45f, 0.0f);
            renderer.poll_async_buffers();

            bool uploaded = false;
            double up_ms = 0.0;
            if ((elapsed - last_up) >= interval) {
                last_up = elapsed;
                if (measure) ++out_attempts;
                ++st.sequence_id;
                const auto u0 = std::chrono::steady_clock::now();
                renderer.commit_point_cloud(cloud.bytes, st, strat, &uploaded);
                up_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - u0).count();
                if (uploaded && measure) ++out_success;
            }

            if (use_fence) {
                while (inflight->load(std::memory_order_acquire) >= 2u) {
                    gpu.instance().ProcessEvents();
                    std::this_thread::yield();
                }
            }

            bamboviz::FrameRenderStats fs{};
            const bool sample_ts = measure && renderer.supports_gpu_timestamps() && (fi % 15 == 0);
            auto enc = gpu.device().CreateCommandEncoder();
            renderer.render(enc, color_view, depth_view, W, H, cam, rs, &fs, sample_ts);
            auto cmd = enc.Finish();
            gpu.queue().Submit(1, &cmd);

            double gpu_ms = -1.0;
            if (sample_ts) {
                gpu_ms = renderer.read_last_gpu_time_ms();
            } else if (use_fence) {
                inflight->fetch_add(1, std::memory_order_release);
                auto inf = inflight;
                gpu.queue().OnSubmittedWorkDone(
                    wgpu::CallbackMode::AllowProcessEvents,
                    [inf](wgpu::QueueWorkDoneStatus, wgpu::StringView) {
                        inf->fetch_sub(1, std::memory_order_release);
                    });
                gpu.instance().ProcessEvents();
            }

            const double frame_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - f0).count();
            if (measure) {
                prof.record_frame(frame_ms, fs.encode_cpu_ms, uploaded ? up_ms : 0.0,
                                  gpu_ms, uploaded ? cloud.bytes.size() : 0u, uploaded);
            }
            ++fi;
        }
    };

    bamboviz::Profiler prof;
    run_phase(warmup_s, false, prof);
    run_phase(duration_s, true, prof);
    gpu.wait_idle();

    out_skips = renderer.busy_skipped_uploads() - skip0;
    out_alloc_fails = renderer.allocation_failures() - fail0;
    return prof.finish_window(renderer.total_buffer_allocations() - alloc0, true, false);
}

} // namespace

int main(int argc, char** argv) {
    std::string out_csv = "results/phase_3_5/gpu_buffers/standalone_matrix.csv";
    double warmup_s = 1.5;
    double duration_s = 5.0;
    int repeats = 3;
    bool quick = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--csv" && i + 1 < argc) out_csv = argv[++i];
        else if (a == "--warmup" && i + 1 < argc) warmup_s = std::stod(argv[++i]);
        else if (a == "--duration" && i + 1 < argc) duration_s = std::stod(argv[++i]);
        else if (a == "--repeats" && i + 1 < argc) repeats = std::stoi(argv[++i]);
        else if (a == "--quick") quick = true;
    }
    fs::create_directories(fs::path(out_csv).parent_path());

    bamboviz::StandaloneGpuContext gpu;
    std::string err;
    if (!gpu.init(true, &err)) {
        std::fprintf(stderr, "GPU init failed: %s\n", err.c_str());
        return 1;
    }
    bamboviz::SceneRenderer renderer;
    if (!renderer.init(gpu.instance(), gpu.device(), gpu.queue(),
                       wgpu::TextureFormat::RGBA8Unorm, wgpu::TextureFormat::Depth32Float, &err)) {
        std::fprintf(stderr, "Renderer init failed: %s\n", err.c_str());
        return 1;
    }

    std::ofstream out(out_csv);
    out << "fenced,strategy,points,target_hz,run,attempts,success,skips,alloc_fails,"
           "eff_upload_hz,eff_bw_mb_s,avg_fps,gpu_ms,up_mean_ms,up_p95_ms,up_p99_ms,up_max_ms,"
           "frame_med_ms,frame_p99_ms,frame_max_ms,cpu_pct,ram_rss_mb,ram_pss_mb,vram_used_mb,val_errors\n";

    std::vector<bamboviz::BufferStrategy> strategies = {
        bamboviz::BufferStrategy::PersistentWriteBuffer,
        bamboviz::BufferStrategy::SyncStagingDoubleBuffer,
        bamboviz::BufferStrategy::SyncStagingTripleBuffer,
        bamboviz::BufferStrategy::AsyncStagingDoubleBuffer,
        bamboviz::BufferStrategy::AsyncStagingTripleBuffer,
    };
    std::vector<Case> cases = quick
        ? std::vector<Case>{{1000000, 30.0}, {2000000, 60.0}}
        : std::vector<Case>{{100000, 10.0}, {1000000, 10.0}, {1000000, 30.0}, {2000000, 30.0}, {2000000, 60.0}};

    // Run fenced (bounded 2 in-flight frames) across full matrix.
    for (const auto& c : cases) {
        for (auto st : strategies) {
            for (int r = 1; r <= repeats; ++r) {
                uint64_t att = 0, suc = 0, sk = 0, af = 0;
                const auto sum = run_case(gpu, renderer, st, c.pts, c.hz, warmup_s, duration_s, true, att, suc, sk, af);
                std::printf("[buf fenced] %s pts=%u %.0fHz r%d: up=%.1f/%.1fHz (skip=%llu) up_med=%.3fms up_p99=%.3fms f_p99=%.3fms f_max=%.2fms cpu=%.1f%% rss=%.1fMiB\n",
                            bamboviz::to_string(st), c.pts, c.hz, r,
                            sum.effective_upload_hz, c.hz, static_cast<unsigned long long>(sk),
                            sum.upload_p50_ms, sum.upload_p99_ms, sum.p99_frame_ms, sum.max_frame_ms,
                            sum.cpu_percent, sum.ram_rss_mb);
                std::fflush(stdout);
                out << "1," << bamboviz::to_string(st) << "," << c.pts << "," << c.hz << "," << r << ","
                    << att << "," << suc << "," << sk << "," << af << ","
                    << sum.effective_upload_hz << "," << sum.upload_bandwidth_mb_s << "," << sum.avg_fps << ","
                    << sum.avg_gpu_ms << "," << sum.avg_upload_ms_per_upload << "," << sum.upload_p95_ms << ","
                    << sum.upload_p99_ms << "," << sum.upload_max_ms << ","
                    << sum.median_frame_ms << "," << sum.p99_frame_ms << "," << sum.max_frame_ms << ","
                    << sum.cpu_percent << "," << sum.ram_rss_mb << "," << sum.ram_pss_mb << ","
                    << sum.vram_used_mb << "," << gpu.validation_error_count() << "\n";
                out.flush();
            }
        }
    }

    // Reproduce unfenced AsyncTriple 1M@20Hz once to prove cause of 600ms stall & RSS bloat!
    {
        uint64_t att = 0, suc = 0, sk = 0, af = 0;
        const auto sum = run_case(gpu, renderer, bamboviz::BufferStrategy::AsyncStagingTripleBuffer,
                                  1000000, 20.0, 1.5, 5.0, false, att, suc, sk, af);
        std::printf("[buf UNFENCED repro] AsyncTriple pts=1M 20Hz: f_max=%.2fms rss=%.1fMiB skip=%llu\n",
                    sum.max_frame_ms, sum.ram_rss_mb, static_cast<unsigned long long>(sk));
        out << "0,AsyncStagingTripleBuffer,1000000,20,1," << att << "," << suc << "," << sk << "," << af << ","
            << sum.effective_upload_hz << "," << sum.upload_bandwidth_mb_s << "," << sum.avg_fps << ","
            << sum.avg_gpu_ms << "," << sum.avg_upload_ms_per_upload << "," << sum.upload_p95_ms << ","
            << sum.upload_p99_ms << "," << sum.upload_max_ms << ","
            << sum.median_frame_ms << "," << sum.p99_frame_ms << "," << sum.max_frame_ms << ","
            << sum.cpu_percent << "," << sum.ram_rss_mb << "," << sum.ram_pss_mb << ","
            << sum.vram_used_mb << "," << gpu.validation_error_count() << "\n";
        out.flush();
    }

    renderer.shutdown();
    gpu.shutdown();
    return 0;
}
