#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/gpu/gpu_context.hpp>
#include <bamboviz/profiling/profiler.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/ros2/ros2_bridge.hpp>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

int main(int argc, char** argv) {
    std::string topic = "/points_raw";
    std::string fixed_frame = "map";
    std::string out_csv = "results/phase_3/ros2_bench.csv";
    std::string scenario = "1M_10Hz";
    double warmup_s = 3.0;
    double duration_s = 10.0;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--topic" && i + 1 < argc) topic = argv[++i];
        else if (arg == "--fixed-frame" && i + 1 < argc) fixed_frame = argv[++i];
        else if (arg == "--csv" && i + 1 < argc) out_csv = argv[++i];
        else if (arg == "--scenario" && i + 1 < argc) scenario = argv[++i];
        else if (arg == "--warmup" && i + 1 < argc) warmup_s = std::stod(argv[++i]);
        else if (arg == "--duration" && i + 1 < argc) duration_s = std::stod(argv[++i]);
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

    bamboviz::ros2::Ros2Bridge ros;
    if (!ros.init("bamboviz_ros2_bench", &err)) {
        std::fprintf(stderr, "ROS2 init failed: %s\n", err.c_str());
        return 1;
    }
    ros.set_fixed_frame(fixed_frame);
    ros.subscribe_pointcloud(topic, bamboviz::ros2::QosPreset::Auto, 5, &err);

    bamboviz::OrbitCamera cam;
    cam.set_viewport(W, H);
    bamboviz::RenderSettings rs{};
    rs.point_mode = bamboviz::PointRenderMode::PointList;
    rs.buffer_strategy = bamboviz::BufferStrategy::AsyncStagingTripleBuffer;

    uint64_t last_seq = 0;
    uint64_t unique_rendered = 0;
    std::vector<double> lat_cb_to_proc_ms;
    std::vector<double> lat_cb_to_submit_ms;
    std::vector<double> lat_cb_to_gpu_ms;
    std::vector<double> parse_ms_vec;

    const auto run_phase = [&](double seconds, bool measure, bamboviz::Profiler& prof) {
        if (measure) {
            prof.start_window();
            ros.reset_stats();
            unique_rendered = 0;
            lat_cb_to_proc_ms.clear();
            lat_cb_to_submit_ms.clear();
            lat_cb_to_gpu_ms.clear();
            parse_ms_vec.clear();
        }
        const auto t0 = std::chrono::steady_clock::now();
        uint32_t fi = 0;
        while (true) {
            const auto f0 = std::chrono::steady_clock::now();
            if (std::chrono::duration<double>(f0 - t0).count() >= seconds) break;

            renderer.poll_async_buffers();
            auto snap = ros.take_latest_snapshot(last_seq);
            bool uploaded = false;
            if (snap) {
                last_seq = snap->sequence_id;
                renderer.set_point_cloud_transform(snap->tf_matrix);
                renderer.set_point_cloud_raw(snap->gpu_bytes, snap->layout, rs.buffer_strategy, &uploaded);
            }

            bamboviz::FrameRenderStats fs{};
            const bool sample_ts = measure && renderer.supports_gpu_timestamps() && (uploaded || (fi % 10 == 0));
            auto enc = gpu.device().CreateCommandEncoder();
            renderer.render(enc, color_view, depth_view, W, H, cam, rs, &fs, sample_ts);
            auto cmd = enc.Finish();
            gpu.queue().Submit(1, &cmd);
            const auto submit_tp = std::chrono::steady_clock::now();

            double gpu_ms = -1.0;
            if (sample_ts) {
                gpu_ms = renderer.read_last_gpu_time_ms();
            }
            const auto gpu_done_tp = std::chrono::steady_clock::now();

            if (measure && snap && uploaded) {
                ++unique_rendered;
                parse_ms_vec.push_back(snap->parse_ms);
                lat_cb_to_proc_ms.push_back(
                    std::chrono::duration<double, std::milli>(snap->proc_end_tp - snap->callback_tp).count());
                lat_cb_to_submit_ms.push_back(
                    std::chrono::duration<double, std::milli>(submit_tp - snap->callback_tp).count());
                if (sample_ts) {
                    lat_cb_to_gpu_ms.push_back(
                        std::chrono::duration<double, std::milli>(gpu_done_tp - snap->callback_tp).count());
                }
            }

            const double frame_ms = std::chrono::duration<double, std::milli>(gpu_done_tp - f0).count();
            if (measure) {
                prof.record_frame(frame_ms, fs.encode_cpu_ms, fs.upload_cpu_ms, gpu_ms,
                                  fs.bytes_uploaded_pointcloud, uploaded);
            }
            ++fi;
        }
    };

    bamboviz::Profiler prof;
    run_phase(warmup_s, false, prof);
    run_phase(duration_s, true, prof);

    const auto rstats = ros.stats();
    const auto sum = prof.finish_window(renderer.total_buffer_allocations(), true, false);
    const auto s_proc = bamboviz::compute_stats(lat_cb_to_proc_ms);
    const auto s_sub = bamboviz::compute_stats(lat_cb_to_submit_ms);
    const auto s_gpu = bamboviz::compute_stats(lat_cb_to_gpu_ms);
    const auto s_parse = bamboviz::compute_stats(parse_ms_vec);

    const double rx_hz = double(rstats.received_count) / sum.duration_s;
    const double proc_hz = double(rstats.processed_count) / sum.duration_s;
    const double uniq_hz = double(unique_rendered) / sum.duration_s;
    const double repl_rate = rstats.received_count > 0
                                 ? (double(rstats.replaced_count) / double(rstats.received_count)) * 100.0
                                 : 0.0;

    std::printf("[ros2_bench %s] rx=%.1fHz proc=%.1fHz up=%.1fHz uniq=%.1fHz repl=%.1f%% fps=%.1f gpu=%.3fms parse=%.3fms lat_sub_med=%.2fms lat_sub_p99=%.2fms lat_gpu_med=%.2fms cpu=%.1f%% rss=%.1fMiB vram=%.0fMiB tf=%s\n",
                scenario.c_str(), rx_hz, proc_hz, sum.effective_upload_hz, uniq_hz, repl_rate,
                sum.avg_fps, sum.avg_gpu_ms, s_parse.median,
                s_sub.median, s_sub.p99, s_gpu.median,
                sum.cpu_percent, sum.ram_rss_mb, sum.vram_used_mb, rstats.tf_status.c_str());

    const bool exists = fs::exists(out_csv);
    std::ofstream out(out_csv, std::ios::app);
    if (!exists) {
        out << "scenario,points,path,rx_hz,proc_hz,upload_hz,unique_hz,replace_pct,display_fps,"
               "gpu_render_ms,parse_med_ms,upload_med_ms,lat_proc_med_ms,lat_proc_p95_ms,"
               "lat_sub_med_ms,lat_sub_p95_ms,lat_sub_p99_ms,lat_sub_max_ms,"
               "lat_gpu_med_ms,lat_gpu_p95_ms,cpu_pct,ram_rss_mb,ram_pss_mb,gpu_util_pct,vram_used_mb,"
               "invalid_msgs,tf_rejected,tf_status\n";
    }
    out << scenario << "," << renderer.point_count() << "," << bamboviz::ros2::to_string(rstats.last_path) << ","
        << rx_hz << "," << proc_hz << "," << sum.effective_upload_hz << "," << uniq_hz << ","
        << repl_rate << "," << sum.avg_fps << "," << sum.avg_gpu_ms << ","
        << s_parse.median << "," << sum.upload_p50_ms << ","
        << s_proc.median << "," << s_proc.p95 << ","
        << s_sub.median << "," << s_sub.p95 << "," << s_sub.p99 << "," << s_sub.max << ","
        << s_gpu.median << "," << s_gpu.p95 << ","
        << sum.cpu_percent << "," << sum.ram_rss_mb << "," << sum.ram_pss_mb << ","
        << sum.gpu_util_percent << "," << sum.vram_used_mb << ","
        << rstats.invalid_count << "," << rstats.tf_rejected_count << ",\"" << rstats.tf_status << "\"\n";

    ros.shutdown();
    renderer.shutdown();
    gpu.shutdown();
    return 0;
}
