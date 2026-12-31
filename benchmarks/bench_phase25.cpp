#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/gpu/gpu_context.hpp>
#include <bamboviz/profiling/profiler.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/scene/point_cloud.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct AuditConfig {
    std::string suite{};
    uint32_t point_count = 1'000'000;
    uint32_t width = 1280;
    uint32_t height = 720;
    bamboviz::BufferStrategy strategy = bamboviz::BufferStrategy::PersistentWriteBuffer;
    std::string data_mode = "Repeated"; // Repeated, Mutated, ProducerThread
    double update_hz = 20.0;
    double warmup_s = 2.0;
    double duration_s = 10.0;
    uint32_t run_index = 1;
};

struct AuditCsv {
    std::ofstream out;
    explicit AuditCsv(const std::string& path) : out(path) {
        out << "suite,run,point_count,resolution,buffer_strategy,data_mode,update_hz,"
               "samples,duration_s,avg_fps,avg_frame_ms,median_frame_ms,p95_frame_ms,p99_frame_ms,max_frame_ms,"
               "avg_gpu_ms,p95_gpu_ms,avg_encode_ms,"
               "upload_ms_per_frame,upload_ms_per_actual_upload,upload_p50_ms,upload_p95_ms,upload_p99_ms,upload_max_ms,"
               "upload_count,effective_upload_hz,bytes_per_upload,upload_bw_mb_s,busy_skipped_uploads,"
               "cpu_percent,ram_rss_mb,ram_pss_mb,gpu_util_percent,vram_used_mb,buffer_allocations,"
               "generated_msgs,uploaded_msgs,replaced_msgs\n";
    }
    void write(const AuditConfig& c, const bamboviz::FrameSummary& s, uint64_t busy_skipped) {
        out << c.suite << "," << c.run_index << "," << c.point_count << ","
            << c.width << "x" << c.height << ","
            << bamboviz::to_string(c.strategy) << "," << c.data_mode << "," << c.update_hz << ","
            << s.sample_count << "," << s.duration_s << "," << s.avg_fps << ","
            << s.avg_frame_ms << "," << s.median_frame_ms << "," << s.p95_frame_ms << ","
            << s.p99_frame_ms << "," << s.max_frame_ms << ","
            << s.avg_gpu_ms << "," << s.p95_gpu_ms << "," << s.avg_encode_ms << ","
            << s.avg_upload_ms_per_frame << "," << s.avg_upload_ms_per_upload << ","
            << s.upload_p50_ms << "," << s.upload_p95_ms << "," << s.upload_p99_ms << "," << s.upload_max_ms << ","
            << s.upload_count << "," << s.effective_upload_hz << "," << s.bytes_per_upload << ","
            << s.upload_bandwidth_mb_s << "," << busy_skipped << ","
            << s.cpu_percent << "," << s.ram_rss_mb << "," << s.ram_pss_mb << ","
            << s.gpu_util_percent << "," << s.vram_used_mb << "," << s.buffer_allocations << ","
            << s.pipeline.generated_messages << "," << s.pipeline.uploaded_messages << ","
            << s.pipeline.replaced_messages << "\n";
        out.flush();
    }
};

bamboviz::FrameSummary run_audit_case(bamboviz::StandaloneGpuContext& gpu,
                                      bamboviz::SceneRenderer& renderer,
                                      const AuditConfig& cfg,
                                      uint64_t& out_busy_skipped) {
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
    rs.point_mode = bamboviz::PointRenderMode::PointList;
    rs.buffer_strategy = cfg.strategy;

    auto base_cloud = bamboviz::SyntheticPointCloudGenerator::generate(
        cfg.point_count, bamboviz::PointLayout::XYZI, bamboviz::PointDistribution::LiDARRadial, 42u);

    renderer.set_buffer_strategy(cfg.strategy);
    bool dummy = false;
    renderer.set_point_cloud(base_cloud, cfg.strategy, &dummy);
    gpu.wait_idle();
    renderer.poll_async_buffers();

    const uint64_t allocs_before = renderer.total_buffer_allocations();
    const uint64_t skipped_before = renderer.busy_skipped_uploads();
    const bool is_async =
        (cfg.strategy == bamboviz::BufferStrategy::AsyncStagingDoubleBuffer ||
         cfg.strategy == bamboviz::BufferStrategy::AsyncStagingTripleBuffer);

    // Optional separate Producer Thread simulating live sensor frames into a Latest-Frame slot.
    std::atomic<bool> stop_prod{false};
    std::atomic<uint64_t> generated{0};
    std::atomic<uint64_t> replaced{0};
    std::mutex slot_mtx;
    std::vector<uint8_t> latest_buf;
    uint64_t latest_seq = 0;
    bool slot_has_new = false;
    std::thread producer;

    const bool use_producer = (cfg.data_mode == "ProducerThread");
    if (use_producer && cfg.update_hz > 0.0) {
        producer = std::thread([&]() {
            auto local = base_cloud;
            const auto period = std::chrono::microseconds(int64_t(1e6 / cfg.update_hz));
            uint32_t fi = 0;
            while (!stop_prod.load(std::memory_order_acquire)) {
                auto next_tp = std::chrono::steady_clock::now() + period;
                bamboviz::SyntheticPointCloudGenerator::update_frame(local, ++fi, 0.25f);
                const uint64_t seq = generated.fetch_add(1, std::memory_order_relaxed) + 1;
                {
                    std::lock_guard<std::mutex> lock(slot_mtx);
                    if (slot_has_new) replaced.fetch_add(1, std::memory_order_relaxed);
                    latest_buf = local.bytes;
                    latest_seq = seq;
                    slot_has_new = true;
                }
                std::this_thread::sleep_until(next_tp);
            }
        });
    }

    uint64_t uploaded_msgs = 0;
    uint64_t consumed_seq = 0;

    auto run_phase = [&](double seconds, bool measure, bamboviz::Profiler& prof) {
        if (measure) {
            prof.start_window();
            generated.store(0, std::memory_order_relaxed);
            replaced.store(0, std::memory_order_relaxed);
            uploaded_msgs = 0;
        }
        const auto phase_start = std::chrono::steady_clock::now();
        double last_up_s = 0.0;
        uint32_t frame_idx = 0;
        const double up_interval = cfg.update_hz > 0.0 ? (1.0 / cfg.update_hz) : 1e9;
        bamboviz::SyntheticCloud mutated = base_cloud;

        while (true) {
            const auto f0 = std::chrono::steady_clock::now();
            const double elapsed_s = std::chrono::duration<double>(f0 - phase_start).count();
            if (elapsed_s >= seconds) break;

            cam.rotate(0.45f, 0.0f);
            renderer.poll_async_buffers();

            bool want_upload = false;
            std::span<const uint8_t> up_bytes = base_cloud.bytes;
            std::vector<uint8_t> prod_copy;

            if (use_producer) {
                std::lock_guard<std::mutex> lock(slot_mtx);
                if (slot_has_new && latest_seq > consumed_seq) {
                    prod_copy = std::move(latest_buf);
                    consumed_seq = latest_seq;
                    slot_has_new = false;
                    want_upload = true;
                }
                if (want_upload) up_bytes = prod_copy;
            } else if (cfg.update_hz > 0.0 && (elapsed_s - last_up_s) >= up_interval) {
                last_up_s = elapsed_s;
                want_upload = true;
                if (cfg.data_mode == "Mutated") {
                    bamboviz::SyntheticPointCloudGenerator::update_frame(mutated, frame_idx, 0.25f);
                    up_bytes = mutated.bytes;
                }
            }

            bool actually_uploaded = false;
            if (want_upload) {
                auto lay = renderer.layout_desc();
                renderer.set_point_cloud_raw(up_bytes, lay, cfg.strategy, &actually_uploaded);
                if (actually_uploaded && measure) ++uploaded_msgs;
                if (!use_producer && measure) generated.fetch_add(1, std::memory_order_relaxed);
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
            } else if (!is_async) {
                gpu.wait_idle();
            } else {
                // Keep async mode non-blocking; poll Dawn events to advance state machine.
                renderer.poll_async_buffers();
            }

            const auto f1 = std::chrono::steady_clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(f1 - f0).count();
            if (measure) {
                prof.record_frame(frame_ms, fs.encode_cpu_ms, fs.upload_cpu_ms, gpu_ms,
                                  fs.bytes_uploaded_pointcloud, actually_uploaded, -1.0, false);
            }
            ++frame_idx;
        }
    };

    bamboviz::Profiler prof;
    run_phase(cfg.warmup_s, false, prof);
    run_phase(cfg.duration_s, true, prof);

    stop_prod.store(true, std::memory_order_release);
    if (producer.joinable()) producer.join();
    gpu.wait_idle();

    bamboviz::PipelineCounters pc{};
    pc.generated_messages = int64_t(generated.load());
    pc.received_messages = use_producer ? int64_t(generated.load()) : -1;
    pc.uploaded_messages = int64_t(uploaded_msgs);
    pc.replaced_messages = use_producer ? int64_t(replaced.load()) : -1;
    prof.set_pipeline_counters(pc);

    out_busy_skipped = renderer.busy_skipped_uploads() - skipped_before;
    return prof.finish_window(renderer.total_buffer_allocations() - allocs_before, true, false);
}

} // namespace

int main(int argc, char** argv) {
    std::string out_dir = "results/phase_2_5";
    double warmup_s = 2.0;
    double duration_s = 8.0;
    uint32_t repeats = 3;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--output-dir" && i + 1 < argc) out_dir = argv[++i];
        else if (arg == "--warmup" && i + 1 < argc) warmup_s = std::stod(argv[++i]);
        else if (arg == "--duration" && i + 1 < argc) duration_s = std::stod(argv[++i]);
        else if (arg == "--repeats" && i + 1 < argc) repeats = std::stoul(argv[++i]);
    }
    fs::create_directories(out_dir);

    bamboviz::StandaloneGpuContext gpu;
    std::string err;
    if (!gpu.init(true, &err)) {
        std::fprintf(stderr, "GPU init failed: %s\n", err.c_str());
        return 1;
    }

    bamboviz::SceneRenderer renderer;
    if (!renderer.init(gpu.instance(), gpu.device(), gpu.queue(),
                       wgpu::TextureFormat::RGBA8Unorm,
                       wgpu::TextureFormat::Depth32Float, &err)) {
        std::fprintf(stderr, "Renderer init failed: %s\n", err.c_str());
        return 1;
    }

    AuditCsv csv(out_dir + "/audit_benchmark.csv");

    std::vector<AuditConfig> cases;
    // 1. All 5 buffer strategies at 1M @ 20Hz (Mutated data)
    for (auto st : {bamboviz::BufferStrategy::PersistentWriteBuffer,
                    bamboviz::BufferStrategy::SyncStagingDoubleBuffer,
                    bamboviz::BufferStrategy::SyncStagingTripleBuffer,
                    bamboviz::BufferStrategy::AsyncStagingDoubleBuffer,
                    bamboviz::BufferStrategy::AsyncStagingTripleBuffer}) {
        AuditConfig c;
        c.suite = "buffer_audit_1M_20Hz_mutated";
        c.strategy = st;
        c.data_mode = "Mutated";
        c.update_hz = 20.0;
        c.warmup_s = warmup_s;
        c.duration_s = duration_s;
        cases.push_back(c);
    }

    // 2. Repeated vs Mutated vs ProducerThread (1M @ 10Hz & 30Hz, AsyncStagingTripleBuffer)
    for (double hz : {10.0, 30.0}) {
        for (const char* dm : {"Repeated", "Mutated", "ProducerThread"}) {
            AuditConfig c;
            c.suite = "dynamic_modes_1M";
            c.strategy = bamboviz::BufferStrategy::AsyncStagingTripleBuffer;
            c.data_mode = dm;
            c.update_hz = hz;
            c.warmup_s = warmup_s;
            c.duration_s = duration_s;
            cases.push_back(c);
        }
    }

    // 3. Exact 1280x720 Static Baseline (for fair comparison with BamboUI viewport=1280x720)
    {
        AuditConfig c;
        c.suite = "exact_1280x720_baseline";
        c.strategy = bamboviz::BufferStrategy::PersistentWriteBuffer;
        c.data_mode = "Repeated";
        c.update_hz = 0.0;
        c.warmup_s = warmup_s;
        c.duration_s = duration_s;
        cases.push_back(c);
    }

    for (auto& cfg : cases) {
        for (uint32_t r = 1; r <= repeats; ++r) {
            cfg.run_index = r;
            uint64_t skipped = 0;
            const auto sum = run_audit_case(gpu, renderer, cfg, skipped);
            csv.write(cfg, sum, skipped);
            std::printf("[%s r%u] %s %s %.0fHz -> fps=%.1f med=%.3fms gpu=%.3fms up_per_frame=%.4fms up_per_actual=%.3fms (p95=%.3f p99=%.3f) n_up=%llu bw=%.1fMB/s skip=%llu cpu=%.1f%%\n",
                        cfg.suite.c_str(), r, bamboviz::to_string(cfg.strategy),
                        cfg.data_mode.c_str(), cfg.update_hz,
                        sum.avg_fps, sum.median_frame_ms, sum.avg_gpu_ms,
                        sum.avg_upload_ms_per_frame, sum.avg_upload_ms_per_upload,
                        sum.upload_p95_ms, sum.upload_p99_ms,
                        static_cast<unsigned long long>(sum.upload_count),
                        sum.upload_bandwidth_mb_s,
                        static_cast<unsigned long long>(skipped),
                        sum.cpu_percent);
            std::fflush(stdout);
        }
    }

    renderer.shutdown();
    gpu.shutdown();
    std::printf("Phase 2.5 audit benchmark saved to %s/audit_benchmark.csv\n", out_dir.c_str());
    return 0;
}
