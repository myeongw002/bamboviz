#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/gpu/gpu_context.hpp>
#include <bamboviz/profiling/pipeline_tracker.hpp>
#include <bamboviz/profiling/profiler.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/ros2/ros2_bridge.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace {

bamboviz::BufferStrategy parse_strategy(const std::string& s) {
    if (s == "persistent") return bamboviz::BufferStrategy::PersistentWriteBuffer;
    if (s == "sync2") return bamboviz::BufferStrategy::SyncStagingDoubleBuffer;
    if (s == "sync3") return bamboviz::BufferStrategy::SyncStagingTripleBuffer;
    if (s == "async2") return bamboviz::BufferStrategy::AsyncStagingDoubleBuffer;
    if (s == "async3") return bamboviz::BufferStrategy::AsyncStagingTripleBuffer;
    return bamboviz::BufferStrategy::SyncStagingDoubleBuffer;
}

} // namespace

int main(int argc, char** argv) {
    std::string topic = "/points_raw";
    std::string fixed_frame = "map";
    std::string out_csv = "results/phase_3_5/pipeline/ros2_bench.csv";
    std::string scenario = "1M_10Hz";
    std::string strategy_s = "sync2";
    std::string ablation = "c6"; // c2..c6
    std::string qos_s = "auto";
    uint32_t qos_depth = 5;
    double warmup_s = 3.0;
    double duration_s = 10.0;
    uint32_t wait_first_ms = 10000;
    uint32_t max_inflight = 2;
    bool disable_wait = false;
    bool show_metrics_every = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--topic" && i + 1 < argc) topic = argv[++i];
        else if (arg == "--fixed-frame" && i + 1 < argc) fixed_frame = argv[++i];
        else if (arg == "--csv" && i + 1 < argc) out_csv = argv[++i];
        else if (arg == "--scenario" && i + 1 < argc) scenario = argv[++i];
        else if (arg == "--strategy" && i + 1 < argc) strategy_s = argv[++i];
        else if (arg == "--ablation" && i + 1 < argc) ablation = argv[++i];
        else if (arg == "--qos" && i + 1 < argc) qos_s = argv[++i];
        else if (arg == "--depth" && i + 1 < argc) qos_depth = std::stoul(argv[++i]);
        else if (arg == "--warmup" && i + 1 < argc) warmup_s = std::stod(argv[++i]);
        else if (arg == "--duration" && i + 1 < argc) duration_s = std::stod(argv[++i]);
        else if (arg == "--wait-first-ms" && i + 1 < argc) wait_first_ms = std::stoul(argv[++i]);
        else if (arg == "--max-inflight" && i + 1 < argc) max_inflight = std::stoul(argv[++i]);
        else if (arg == "--no-fence") disable_wait = true;
        else if (arg == "--verbose") show_metrics_every = true;
    }

    fs::create_directories(fs::path(out_csv).parent_path());

    const bool do_parse = (ablation != "c2");
    const bool do_tf = (ablation == "c4" || ablation == "c5" || ablation == "c6");
    const bool do_upload = (ablation == "c5" || ablation == "c6");
    const bool do_render = (ablation == "c6");

    bamboviz::StandaloneGpuContext gpu;
    bamboviz::SceneRenderer renderer;
    wgpu::Texture color_tex{}, depth_tex{};
    wgpu::TextureView color_view{}, depth_view{};
    constexpr uint32_t W = 1280, H = 720;
    std::string err;

    if (do_upload || do_render) {
        if (!gpu.init(true, &err)) {
            std::fprintf(stderr, "GPU init failed: %s\n", err.c_str());
            return 1;
        }
        if (!renderer.init(gpu.instance(), gpu.device(), gpu.queue(),
                           wgpu::TextureFormat::RGBA8Unorm, wgpu::TextureFormat::Depth32Float, &err)) {
            std::fprintf(stderr, "Renderer init failed: %s\n", err.c_str());
            return 1;
        }
        wgpu::TextureDescriptor ctd{};
        ctd.size = {W, H, 1}; ctd.format = wgpu::TextureFormat::RGBA8Unorm;
        ctd.usage = wgpu::TextureUsage::RenderAttachment;
        color_tex = gpu.device().CreateTexture(&ctd);
        color_view = color_tex.CreateView();

        wgpu::TextureDescriptor dtd{};
        dtd.size = {W, H, 1}; dtd.format = wgpu::TextureFormat::Depth32Float;
        dtd.usage = wgpu::TextureUsage::RenderAttachment;
        depth_tex = gpu.device().CreateTexture(&dtd);
        depth_view = depth_tex.CreateView();
    }

    bamboviz::ros2::Ros2Bridge ros;
    if (!ros.init("bamboviz_ros2_bench", &err)) {
        std::fprintf(stderr, "ROS2 init failed: %s\n", err.c_str());
        return 1;
    }
    ros.set_fixed_frame(fixed_frame);
    ros.set_enable_parsing(do_parse);
    ros.set_enable_tf_lookup(do_tf);

    bamboviz::ros2::QosPreset qp = bamboviz::ros2::QosPreset::Auto;
    if (qos_s == "reliable") qp = bamboviz::ros2::QosPreset::ReliableVolatile;
    else if (qos_s == "best_effort") qp = bamboviz::ros2::QosPreset::BestEffortVolatile;
    else if (qos_s == "transient") qp = bamboviz::ros2::QosPreset::ReliableTransientLocal;
    else if (qos_s == "sensor") qp = bamboviz::ros2::QosPreset::SensorData;
    ros.subscribe_pointcloud(topic, qp, qos_depth, &err);

    bamboviz::OrbitCamera cam;
    cam.set_viewport(W, H);
    bamboviz::RenderSettings rs{};
    rs.point_mode = bamboviz::PointRenderMode::PointList;
    rs.buffer_strategy = parse_strategy(strategy_s);

    // Wait for first valid cloud before starting warmup/measurement (eliminates empty-scene FPS artifact).
    uint64_t last_seq = 0;
    if (do_parse && wait_first_ms > 0) {
        const auto wt0 = std::chrono::steady_clock::now();
        while (std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - wt0).count() < int64_t(wait_first_ms)) {
            if (auto snap = ros.take_latest_snapshot(last_seq)) {
                if (do_upload) {
                    bamboviz::ActiveCloudState st{};
                    st.sequence_id = snap->sequence_id;
                    st.subscription_epoch = snap->subscription_epoch;
                    st.msg_stamp_ns = snap->msg_stamp_ns;
                    st.source_topic = snap->source_topic;
                    st.source_frame = snap->frame_id;
                    st.fixed_frame = snap->fixed_frame;
                    st.tf_matrix = snap->tf_matrix;
                    st.layout = snap->layout;
                    st.valid = snap->tf_ok;
                    bool up = false;
                    renderer.commit_point_cloud(snap->gpu_bytes, st, rs.buffer_strategy, &up);
                    if (up) {
                        last_seq = snap->sequence_id;
                        break;
                    }
                    renderer.poll_async_buffers();
                } else {
                    last_seq = snap->sequence_id;
                    break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    auto inflight = std::make_shared<std::atomic<uint32_t>>(0);
    auto wait_inflight_slot = [&]() {
        if (disable_wait || max_inflight == 0 || !gpu.instance()) return;
        while (inflight->load(std::memory_order_acquire) >= max_inflight) {
            gpu.instance().ProcessEvents();
            std::this_thread::yield();
        }
    };

    uint64_t unique_rendered = 0;
    uint64_t upload_attempts = 0;
    uint64_t upload_success = 0;
    bamboviz::PipelineTracker tracker(4096);

    const auto run_phase = [&](double seconds, bool measure, bamboviz::Profiler& prof) {
        if (measure) {
            prof.start_window();
            tracker.reset();
            ros.reset_stats();
            unique_rendered = 0;
            upload_attempts = 0;
            upload_success = 0;
        }
        const auto t0 = std::chrono::steady_clock::now();
        uint32_t fi = 0;
        while (true) {
            const auto f0 = std::chrono::steady_clock::now();
            if (std::chrono::duration<double>(f0 - t0).count() >= seconds) break;

            if (!do_upload && !do_render) {
                if (do_parse) {
                    if (auto snap = ros.take_latest_snapshot(last_seq)) {
                        last_seq = snap->sequence_id;
                        if (measure) ++unique_rendered;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }

            renderer.poll_async_buffers();
            auto snap = ros.take_latest_snapshot(last_seq);
            bool uploaded = false;
            int64_t t9 = 0, t10 = 0;
            if (snap && snap->tf_ok) {
                bamboviz::ActiveCloudState st{};
                st.sequence_id = snap->sequence_id;
                st.subscription_epoch = snap->subscription_epoch;
                st.msg_stamp_ns = snap->msg_stamp_ns;
                st.source_topic = snap->source_topic;
                st.source_frame = snap->frame_id;
                st.fixed_frame = snap->fixed_frame;
                st.tf_matrix = snap->tf_matrix;
                st.layout = snap->layout;
                st.valid = true;

                if (measure) ++upload_attempts;
                t9 = bamboviz::PipelineTracker::steady_now_ns();
                renderer.commit_point_cloud(snap->gpu_bytes, st, rs.buffer_strategy, &uploaded);
                t10 = bamboviz::PipelineTracker::steady_now_ns();
                if (uploaded) {
                    last_seq = snap->sequence_id;
                    if (measure) ++upload_success;
                }
                // Do NOT advance last_seq if uploaded == false so next frame retries!
            }

            bamboviz::FrameRenderStats fs{};
            double gpu_ms = -1.0;
            int64_t t11 = 0, t12 = 0;

            if (do_render) {
                wait_inflight_slot();
                const bool sample_ts = measure && renderer.supports_gpu_timestamps() && (uploaded || (fi % 10 == 0));
                auto enc = gpu.device().CreateCommandEncoder();
                renderer.render(enc, color_view, depth_view, W, H, cam, rs, &fs, sample_ts);
                auto cmd = enc.Finish();
                gpu.queue().Submit(1, &cmd);
                t11 = bamboviz::PipelineTracker::steady_now_ns();

                if (sample_ts) {
                    gpu_ms = renderer.read_last_gpu_time_ms();
                } else if (!disable_wait) {
                    inflight->fetch_add(1, std::memory_order_release);
                    auto inf = inflight;
                    gpu.queue().OnSubmittedWorkDone(
                        wgpu::CallbackMode::AllowProcessEvents,
                        [inf](wgpu::QueueWorkDoneStatus, wgpu::StringView) {
                            inf->fetch_sub(1, std::memory_order_release);
                        });
                    gpu.instance().ProcessEvents();
                }
                t12 = bamboviz::PipelineTracker::steady_now_ns();
            } else {
                // C5: upload only, pace lightly
                if (gpu.instance()) gpu.instance().ProcessEvents();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                t11 = t10;
                t12 = t10;
            }

            if (measure && snap && uploaded) {
                ++unique_rendered;
                bamboviz::MessageTrace tr{};
                tr.pub_seq = snap->sequence_id;
                tr.ros_stamp_ns = snap->msg_stamp_ns;
                tr.t4_cb_begin_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(snap->callback_tp.time_since_epoch()).count();
                tr.t5_worker_begin_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(snap->proc_start_tp.time_since_epoch()).count();
                tr.t6_parse_end_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(snap->parse_end_tp.time_since_epoch()).count();
                tr.t7_tf_end_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(snap->tf_end_tp.time_since_epoch()).count();
                tr.t8_snap_ready_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(snap->proc_end_tp.time_since_epoch()).count();
                tr.t9_upload_begin_ns = t9;
                tr.t10_upload_ret_ns = t10;
                tr.t11_submit_ns = t11;
                tr.t12_gpu_done_ns = t12;
                tr.gpu_exec_ms = gpu_ms;
                tracker.record_trace(tr);
            }

            const auto end_tp = std::chrono::steady_clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(end_tp - f0).count();
            if (measure) {
                prof.record_frame(frame_ms, fs.encode_cpu_ms, uploaded ? double(t10 - t9) * 1e-6 : 0.0,
                                  gpu_ms, uploaded ? uint64_t(snap->gpu_bytes.size()) : 0u, uploaded);
            }
            ++fi;
        }
    };

    bamboviz::Profiler prof;
    run_phase(warmup_s, false, prof);
    run_phase(duration_s, true, prof);

    if (gpu.instance()) gpu.wait_idle();

    const auto rstats = ros.stats();
    const auto sum = prof.finish_window(do_upload ? renderer.total_buffer_allocations() : 0, true, false);
    const auto s_parse = tracker.parse_ms();
    const auto s_tf = tracker.tf_lookup_ms();
    const auto s_up = tracker.upload_cpu_ms();
    const auto s_sub = tracker.cb_to_submit_ms();
    const auto s_gpu = tracker.cb_to_gpu_ms();

    const double rx_hz = double(rstats.received_count) / sum.duration_s;
    const double proc_hz = double(rstats.processed_count) / sum.duration_s;
    const double up_hz = double(upload_success) / sum.duration_s;
    const double uniq_hz = double(unique_rendered) / sum.duration_s;
    const double repl_pct = rstats.received_count > 0
                                ? (double(rstats.replaced_count) / double(rstats.received_count)) * 100.0
                                : 0.0;

    std::printf("[ros2_bench %s|%s|%s] pts=%u rx=%.2fHz proc=%.2fHz up=%.2fHz uniq=%.2fHz repl=%.1f%% fps=%.1f gpu=%.3fms parse=%.3fms tf=%.3fms up_med=%.3fms up_p99=%.3fms sub_med=%.2fms sub_p99=%.2fms max_f=%.2fms skip=%llu cpu=%.1f%% rss=%.1fMiB pss=%.1fMiB vram=%.0fMiB\n",
                scenario.c_str(), ablation.c_str(), strategy_s.c_str(),
                do_upload ? renderer.point_count() : 0u,
                rx_hz, proc_hz, up_hz, uniq_hz, repl_pct,
                sum.avg_fps, sum.avg_gpu_ms, s_parse.median, s_tf.median,
                s_up.median, s_up.p99, s_sub.median, s_sub.p99, sum.max_frame_ms,
                static_cast<unsigned long long>(do_upload ? renderer.busy_skipped_uploads() : 0),
                sum.cpu_percent, sum.ram_rss_mb, sum.ram_pss_mb, sum.vram_used_mb);
    std::fflush(stdout);

    const bool exists = fs::exists(out_csv);
    std::ofstream out(out_csv, std::ios::app);
    if (!exists) {
        out << "scenario,ablation,strategy,qos,points,path,rx_hz,proc_hz,upload_hz,unique_hz,replace_pct,"
               "display_fps,gpu_render_ms,parse_med_ms,tf_med_ms,upload_med_ms,upload_p95_ms,upload_p99_ms,"
               "lat_sub_med_ms,lat_sub_p95_ms,lat_sub_p99_ms,lat_sub_max_ms,"
               "lat_gpu_med_ms,lat_gpu_p95_ms,frame_p99_ms,frame_max_ms,"
               "upload_attempts,upload_success,busy_skips,alloc_failures,"
               "cpu_pct,ram_rss_mb,ram_pss_mb,gpu_util_pct,vram_used_mb,"
               "rx_count,replaced_count,snap_replaced,invalid_msgs,tf_exact,tf_fallback,tf_rejected,tf_status\n";
    }
    out << scenario << "," << ablation << "," << strategy_s << "," << qos_s << ","
        << (do_upload ? renderer.point_count() : 0u) << "," << bamboviz::ros2::to_string(rstats.last_path) << ","
        << rx_hz << "," << proc_hz << "," << up_hz << "," << uniq_hz << "," << repl_pct << ","
        << sum.avg_fps << "," << sum.avg_gpu_ms << ","
        << s_parse.median << "," << s_tf.median << ","
        << s_up.median << "," << s_up.p95 << "," << s_up.p99 << ","
        << s_sub.median << "," << s_sub.p95 << "," << s_sub.p99 << "," << s_sub.max << ","
        << s_gpu.median << "," << s_gpu.p95 << ","
        << sum.p99_frame_ms << "," << sum.max_frame_ms << ","
        << upload_attempts << "," << upload_success << ","
        << (do_upload ? renderer.busy_skipped_uploads() : 0u) << ","
        << (do_upload ? renderer.allocation_failures() : 0u) << ","
        << sum.cpu_percent << "," << sum.ram_rss_mb << "," << sum.ram_pss_mb << ","
        << sum.gpu_util_percent << "," << sum.vram_used_mb << ","
        << rstats.received_count << "," << rstats.replaced_count << "," << rstats.snap_replaced_count << ","
        << rstats.invalid_count << "," << rstats.tf_exact_count << ","
        << rstats.tf_fallback_count << "," << rstats.tf_rejected_count << ",\"" << rstats.tf_status << "\"\n";

    ros.shutdown();
    if (do_upload || do_render) {
        renderer.shutdown();
        gpu.shutdown();
    }
    return 0;
}
