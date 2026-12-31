#include <bamboo/bamboo.hpp>
#include <bamboo/gpu/ExternalDawnSurface.hpp>

#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/profiling/profiler.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/scene/point_cloud.hpp>
#include <bamboviz/ui/ui_theme.hpp>

#ifdef BAMBOVIZ_HAS_ROS2
#include <bamboviz/ros2/ros2_bridge.hpp>
#endif

#include <dawn/webgpu_cpp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <mutex>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

using namespace bamboo;

namespace {

std::atomic<bool> g_stop_requested{false};
void on_sigterm(int) {
    g_stop_requested.store(true, std::memory_order_release);
}

enum class DataSourceMode : uint8_t {
    Synthetic = 0,
    Ros2 = 1,
};

struct SectionOpen {
    bool app = true;
    bool perf = true;
    bool scene = true;
    bool camera = true;
    bool pointcloud = true;
    bool settings = true;
};

bamboviz::BufferStrategy parse_strategy(const std::string& s) {
    if (s == "persistent") return bamboviz::BufferStrategy::PersistentWriteBuffer;
    if (s == "sync2") return bamboviz::BufferStrategy::SyncStagingDoubleBuffer;
    if (s == "sync3") return bamboviz::BufferStrategy::SyncStagingTripleBuffer;
    if (s == "async2") return bamboviz::BufferStrategy::AsyncStagingDoubleBuffer;
    if (s == "async3") return bamboviz::BufferStrategy::AsyncStagingTripleBuffer;
    return bamboviz::BufferStrategy::SyncStagingDoubleBuffer;
}

struct StartupMilestones {
    double t_cli_ms = 0.0;
    double t_ros_init_ms = 0.0;
    double t_cloud_prep_ms = 0.0;
    double t_app_enter_ms = 0.0;
    double t_first_frame_ms = 0.0;
    double t_first_valid_cloud_ms = -1.0;
};

struct BoundedSamples {
    static constexpr size_t kCap = 4096;
    std::vector<double> vals{};
    size_t write_idx = 0;
    uint64_t total_count = 0;
    double max_val = 0.0;

    void push(double v) {
        if (v < 0.0 || !std::isfinite(v)) return;
        if (vals.size() < kCap) {
            vals.push_back(v);
        } else {
            vals[write_idx] = v;
            write_idx = (write_idx + 1) % kCap;
        }
        ++total_count;
        if (v > max_val) max_val = v;
    }

    struct Summary {
        uint64_t count = 0;
        double mean = 0.0;
        double median = 0.0;
        double p95 = 0.0;
        double p99 = 0.0;
        double max = 0.0;
    };

    Summary summarize() const {
        Summary s{};
        if (vals.empty()) return s;
        std::vector<double> sorted = vals;
        std::sort(sorted.begin(), sorted.end());
        s.count = total_count;
        const double sum = std::accumulate(sorted.begin(), sorted.end(), 0.0);
        s.mean = sum / double(sorted.size());
        auto pct = [&](double p) {
            const size_t idx = std::min<size_t>(
                sorted.size() - 1,
                static_cast<size_t>(std::floor(p * double(sorted.size() - 1))));
            return sorted[idx];
        };
        s.median = pct(0.50);
        s.p95 = pct(0.95);
        s.p99 = pct(0.99);
        s.max = max_val;
        return s;
    }
};

struct LatencyTracker {
    BoundedSamples cb_to_proc_ms{};
    BoundedSamples cb_to_upload_ms{};
    BoundedSamples cb_to_encode_ms{};
    BoundedSamples cb_to_submit_ms{};
    BoundedSamples cb_to_gpu_done_ms{};
    BoundedSamples wakeup_ms{};
    BoundedSamples inter_submit_ms{};
};

struct GpuDoneShared {
    std::atomic<bool> alive{true};
    std::atomic<uint64_t> completed{0};
    std::atomic<uint64_t> in_flight{0};
    std::mutex* lat_mtx = nullptr;
    LatencyTracker* lat = nullptr;
};

struct PendingSubmitSlot {
    bool has_new_encode = false;
    uint64_t upload_gen = 0;
    uint64_t seq = 0;
    uint64_t epoch = 0;
    uint32_t points = 0;
    std::chrono::steady_clock::time_point cb_tp{};
    bool has_cb_tp = false;
};

struct AppState {
    std::shared_ptr<gpu::ExternalDawnSurface> surface = std::make_shared<gpu::ExternalDawnSurface>();
    bamboviz::SceneRenderer renderer{};
    bamboviz::OrbitCamera camera{};
    bamboviz::RenderSettings settings{};
    bamboviz::SyntheticCloud cloud{};
    bool cloud_dirty = false;
    uint32_t point_count = 1'000'000;
    bamboviz::PointLayout layout = bamboviz::PointLayout::XYZI;
    bamboviz::PointDistribution dist = bamboviz::PointDistribution::LiDARRadial;
    bool continuous_orbit = false;
    float orbit_deg_per_frame = 0.45f;
    bool dynamic_update = false;
    uint32_t win_width = 1600;
    uint32_t win_height = 960;
    bool exact_size = false;
    bool event_driven = true;   // Phase 3.6 default: wake only on new ROS2/UI/camera events
    bool fixed_rate_cli = false;
    float render_hz = 60.0f;
    uint32_t vp_width = 0;
    uint32_t vp_height = 0;

    // UI theme & scale (strictly independent of 3D point size & viewport resolution)
    bamboviz::AppConfig cfg = bamboviz::load_app_config();
    bamboviz::DisplayScaleInfo disp_info{};
    bamboviz::UiTheme theme{};
    bool ui_scale_cli_override = false;
    bool sidebar_collapsed = false;
    float sidebar_width_base = 400.0f;
    bool resizing_sidebar = false;
    float resize_start_x = 0.0f;
    float resize_start_w = 400.0f;
    SectionOpen sec{};
    bool key_handler_installed = false;

    // Input state for 3D viewport
    bool left_down = false;
    bool pan_down = false;
    float last_x = 0.0f;
    float last_y = 0.0f;

    // Telemetry (updated at ~4 Hz for display when activity occurs so UI layout is NOT rebuilt every frame)
    double last_frame_ms = 0.0;
    double last_fps = 0.0;
    double last_encode_ms = 0.0;
    double last_upload_ms = 0.0;
    double last_ui_refresh_s = 0.0;
    std::atomic<uint64_t> rendered_frames{0};
    std::atomic<uint64_t> gpu_committed_count{0};
    std::atomic<uint64_t> unique_encoded_count{0};
    std::atomic<uint64_t> unique_submitted_count{0};
    std::atomic<uint64_t> ros_upload_attempts{0};
    std::atomic<uint64_t> ros_upload_success{0};
    std::atomic<uint64_t> ros_upload_skipped{0};
    uint64_t last_encoded_upload_gen = 0;
    uint64_t last_submitted_upload_gen = 0;
    std::atomic<uint32_t> active_points{0};
    std::atomic<bool> stats_dirty{false};
    std::mutex stats_mtx{};
    std::mutex lat_mtx{};
    LatencyTracker latency{};
    std::shared_ptr<GpuDoneShared> gpu_done = std::make_shared<GpuDoneShared>();
    std::mutex submit_mtx{};
    PendingSubmitSlot pending_submit{};
    wgpu::Queue cached_queue{};
    bool has_cached_queue = false;
    std::chrono::steady_clock::time_point last_submit_tp{};
    bool has_last_submit_tp = false;
    std::atomic<int64_t> last_wakeup_ns{0};
    std::chrono::steady_clock::time_point last_ros_cb_tp{};
    bool has_last_ros_cb_tp = false;
    uint64_t last_ros_cb_seq = 0;
    uint64_t last_ros_cb_epoch = 0;
    std::string adapter_name = "Detecting...";
    std::string backend_name = "Vulkan";
    std::string path_name = "Synthetic";
    std::string tf_status = "N/A";
    bool tf_stale = false;
    double tf_stale_age_ms = 0.0;
    double input_hz = 0.0;
    double bandwidth_mb_s = 0.0;
    bool has_timestamps = false;
    std::chrono::steady_clock::time_point last_render_tp{};
    std::chrono::steady_clock::time_point start_tp{};
    std::chrono::steady_clock::time_point first_frame_tp{};
    StartupMilestones startup{};
    bool first_frame_logged = false;
    bool first_valid_cloud_logged = false;
    bool ui_synced_first_frame = false;
    std::function<void()> trigger_ui_repaint{};

    // ROS2 state
    DataSourceMode data_source = DataSourceMode::Synthetic;
    std::string fixed_frame = "map";
    std::string ros_cli_topic{};
    std::string active_topic{};
    std::string qos_warning{};
    uint64_t last_ros_seq = 0;
    bool topics_loaded = false;
    bool use_custom_camera = false;
    float cam_dist = 28.0f;
    float cam_yaw = -0.7854f;
    float cam_pitch = 0.5236f;
    bool show_grid_cli_set = false;
    bool show_grid_cli_val = true;
    bool show_axes_cli_set = false;
    bool show_axes_cli_val = true;
    bool color_mode_cli_set = false;
#ifdef BAMBOVIZ_HAS_ROS2
    bamboviz::ros2::Ros2Bridge ros{};
    std::vector<bamboviz::ros2::TopicEntry> topics{};
    std::vector<std::string> frames{"map", "odom", "base_link", "lidar_link"};
    bamboviz::ros2::QosPreset qos_preset = bamboviz::ros2::QosPreset::Auto;
    bamboviz::ros2::TransformPolicy tf_policy = bamboviz::ros2::TransformPolicy::ExactTimestamp;
#endif

    // Automation / Benchmark / Soak logging flags
    uint64_t smoke_frames = 0;
    double bench_warmup_s = 0.0;
    double bench_duration_s = 0.0;
    bool bench_active = false;
    std::string bench_csv{};
    std::string stats_log_path{};
    std::string latency_log_path{};
    std::string startup_log_path{};
    std::string ready_file_path{};
    std::atomic<bool> ready_written{false};
    std::atomic<bool> visual_beacon{false};
    std::atomic<bool> retry_stop{false};
    std::atomic<bool> retry_pending{false};
    std::mutex retry_mtx{};
    std::condition_variable retry_cv{};
    std::thread retry_thread{};
    double stats_interval_s = 5.0;
    double max_runtime_s = 0.0;
    double last_stats_log_s = 0.0;
    std::ofstream stats_log{};
    std::atomic<bool> watchdog_stop{false};
    std::thread watchdog_thread{};
    bool bench_warmup_done = false;
    bamboviz::Profiler profiler{};
    std::chrono::steady_clock::time_point bench_t0{};
    bool vsync_opt = false;
    bool defer_discovery = true;
};

double ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void apply_scale_preset(AppState& s, bamboviz::UiScalePreset preset) {
    s.cfg.ui_scale_preset = preset;
    s.cfg.custom_ui_scale = 0.0f;
    if (preset == bamboviz::UiScalePreset::Auto) {
        s.theme.scale = s.disp_info.recommended_auto_scale;
    } else {
        s.theme.scale = bamboviz::preset_to_factor(preset);
    }
    bamboviz::save_app_config(s.cfg);
}

void step_ui_scale(AppState& s, float delta) {
    const float next = std::clamp(s.theme.scale + delta, 1.0f, 2.5f);
    s.theme.scale = next;
    s.cfg.ui_scale_preset = bamboviz::factor_to_preset(next);
    s.cfg.custom_ui_scale = next;
    bamboviz::save_app_config(s.cfg);
}

void regenerate_cloud(AppState& s) {
    if (s.point_count == 0) {
        s.cloud = bamboviz::SyntheticCloud{};
        s.cloud_dirty = true;
        s.active_points = 0;
        s.path_name = "Synthetic (Empty)";
        s.surface->invalidate();
        return;
    }
    s.cloud = bamboviz::SyntheticPointCloudGenerator::generate(s.point_count, s.layout, s.dist, 42u);
    s.cloud_dirty = true;
    s.active_points = s.cloud.point_count;
    s.path_name = "Synthetic";
    s.surface->invalidate();
}

void write_bamboui_bench_csv(const std::string& path, const AppState& s, const bamboviz::FrameSummary& sum) {
    const bool exists = std::ifstream(path).good();
    std::ofstream out(path, std::ios::app);
    if (!exists) {
        out << "mode,point_count,layout,distribution,window_size,viewport_size,point_mode,point_size_px,ui_scale,"
               "buffer_strategy,samples,duration_s,avg_fps,avg_frame_ms,median_frame_ms,p95_frame_ms,p99_frame_ms,max_frame_ms,"
               "avg_encode_ms,upload_ms_per_frame,upload_ms_per_actual,cpu_percent,ram_rss_mb,ram_pss_mb,"
               "gpu_util_percent,vram_used_mb,buffer_allocations,startup_to_first_frame_ms\n";
    }
    const double ttff_ms = std::chrono::duration<double, std::milli>(s.first_frame_tp - s.start_tp).count();
    out << "BamboUI_Integrated," << s.point_count << "," << bamboviz::to_string(s.layout) << ","
        << bamboviz::to_string(s.dist) << "," << s.win_width << "x" << s.win_height << ","
        << s.vp_width << "x" << s.vp_height << ","
        << bamboviz::to_string(s.settings.point_mode) << "," << s.settings.point_size_px << ","
        << s.theme.scale << "," << bamboviz::to_string(s.settings.buffer_strategy) << ","
        << sum.sample_count << "," << sum.duration_s << "," << sum.avg_fps << ","
        << sum.avg_frame_ms << "," << sum.median_frame_ms << "," << sum.p95_frame_ms << ","
        << sum.p99_frame_ms << "," << sum.max_frame_ms << ","
        << sum.avg_encode_ms << "," << sum.avg_upload_ms_per_frame << "," << sum.avg_upload_ms_per_upload << ","
        << sum.cpu_percent << "," << sum.ram_rss_mb << "," << sum.ram_pss_mb << ","
        << sum.gpu_util_percent << "," << sum.vram_used_mb << ","
        << sum.buffer_allocations << "," << ttff_ms << "\n";
}

void write_startup_csv(const std::string& path, const AppState& s) {
    if (path.empty()) return;
    const bool exists = std::ifstream(path).good();
    std::ofstream out(path, std::ios::app);
    if (!exists) {
        out << "mode,viewport,points,ui_scale,cli_ms,ros_init_ms,cloud_prep_ms,app_enter_ms,first_frame_ms,first_valid_cloud_ms\n";
    }
    out << (s.data_source == DataSourceMode::Ros2 ? "ROS2" : "Synthetic") << ","
        << s.vp_width << "x" << s.vp_height << "," << s.active_points.load() << "," << s.theme.scale << ","
        << s.startup.t_cli_ms << "," << s.startup.t_ros_init_ms << "," << s.startup.t_cloud_prep_ms << ","
        << s.startup.t_app_enter_ms << "," << s.startup.t_first_frame_ms << "," << s.startup.t_first_valid_cloud_ms << "\n";
    out.flush();
}

void write_ready_file_atomic(const AppState& s, uint32_t points, uint64_t epoch, uint64_t seq) {
    if (s.ready_file_path.empty()) return;
    const std::string tmp = s.ready_file_path + ".tmp";
    std::ofstream out(tmp, std::ios::trunc);
    if (!out.is_open()) return;
    const double elapsed_ms = ms_since(s.start_tp);
    out << "status=READY\n"
        << "mode=" << (s.event_driven ? "Event-driven" : "Fixed-rate") << "\n"
        << "data_source=" << (s.data_source == DataSourceMode::Ros2 ? "ROS2" : "Synthetic") << "\n"
        << "elapsed_ms=" << elapsed_ms << "\n"
        << "points=" << points << "\n"
        << "viewport=" << s.vp_width << "x" << s.vp_height << "\n"
        << "adapter=" << s.adapter_name << "\n"
        << "backend=" << s.backend_name << "\n"
        << "topic=" << s.active_topic << "\n"
        << "fixed_frame=" << s.fixed_frame << "\n"
        << "epoch=" << epoch << "\n"
        << "seq=" << seq << "\n";
    out.flush();
    out.close();
    std::rename(tmp.c_str(), s.ready_file_path.c_str());
}

void write_latency_csv(AppState& s) {
    if (s.latency_log_path.empty()) return;
    std::lock_guard<std::mutex> lock(s.lat_mtx);
    std::ofstream out(s.latency_log_path, std::ios::trunc);
    if (!out.is_open()) return;
    out << "metric,clock_domain,count,mean_ms,median_ms,p95_ms,p99_ms,max_ms\n";
    auto dump = [&](const char* name, const char* dom, const BoundedSamples& bs) {
        const auto sum = bs.summarize();
        out << name << "," << dom << "," << sum.count << ","
            << sum.mean << "," << sum.median << "," << sum.p95 << ","
            << sum.p99 << "," << sum.max << "\n";
    };
    dump("cb_to_proc_ms", "steady_clock", s.latency.cb_to_proc_ms);
    dump("cb_to_upload_ms", "steady_clock", s.latency.cb_to_upload_ms);
    dump("cb_to_encode_ms", "steady_clock", s.latency.cb_to_encode_ms);
    dump("cb_to_submit_ms", "steady_clock", s.latency.cb_to_submit_ms);
    dump("cb_to_gpu_done_ms", "steady_clock_allow_process_events", s.latency.cb_to_gpu_done_ms);
    dump("wakeup_ms", "steady_clock", s.latency.wakeup_ms);
    dump("inter_submit_ms", "steady_clock", s.latency.inter_submit_ms);
    out.flush();
}

void emit_stats_row(AppState& s, double elapsed_s) {
    std::lock_guard<std::mutex> lock(s.stats_mtx);
    if (!s.stats_log.is_open()) return;
    const auto sys = bamboviz::Profiler::capture_system(false);
    uint64_t rx = 0, repl = 0, p_done = 0, inv = 0, tf_rej = 0, tf_ex = 0, tf_fb = 0;
    uint64_t snap_repl = 0, ep_disc = 0;
#ifdef BAMBOVIZ_HAS_ROS2
    const auto rs = s.ros.stats();
    rx = rs.received_count;
    repl = rs.replaced_count;
    p_done = rs.parse_completed_count;
    inv = rs.invalid_count;
    tf_rej = rs.tf_rejected_count;
    tf_ex = rs.tf_exact_count;
    tf_fb = rs.tf_fallback_count;
    snap_repl = rs.snap_replaced_count;
    ep_disc = rs.epoch_discarded_count;
#endif
    s.stats_log << elapsed_s << "," << s.rendered_frames.load() << ","
                << s.gpu_committed_count.load() << ","
                << s.unique_encoded_count.load() << ","
                << s.unique_submitted_count.load() << ","
                << s.gpu_done->completed.load(std::memory_order_relaxed) << ","
                << s.ros_upload_attempts.load() << "," << s.ros_upload_success.load() << ","
                << s.ros_upload_skipped.load() << ","
                << s.renderer.busy_skipped_uploads() << "," << s.renderer.allocation_failures() << ","
                << s.renderer.active_gpu_buffer_count() << "," << s.renderer.pending_gpu_callback_count() << ","
                << s.renderer.validation_error_count() << ","
                << s.active_points.load() << "," << s.vp_width << "x" << s.vp_height << ","
                << s.last_fps << "," << s.last_frame_ms << "," << s.last_encode_ms << "," << s.last_upload_ms << ","
                << sys.ram_rss_mb << "," << sys.ram_pss_mb << ","
                << rx << "," << repl << "," << p_done << "," << inv << ","
                << tf_ex << "," << tf_fb << "," << tf_rej << ","
                << snap_repl << "," << ep_disc << "," << int(s.tf_stale) << "\n";
    s.stats_log.flush();
}

} // namespace

int main(int argc, char** argv) {
    auto state = std::make_shared<AppState>();
    state->start_tp = std::chrono::steady_clock::now();
    state->disp_info = bamboviz::detect_display_scale(1.0f);
    state->sidebar_width_base = state->cfg.sidebar_width_base;
    state->vsync_opt = state->cfg.vsync;
    state->settings.buffer_strategy = bamboviz::BufferStrategy::SyncStagingDoubleBuffer;

    if (state->cfg.custom_ui_scale > 0.1f) {
        state->theme.scale = state->cfg.custom_ui_scale;
    } else if (state->cfg.ui_scale_preset == bamboviz::UiScalePreset::Auto) {
        state->theme.scale = state->disp_info.recommended_auto_scale;
    } else {
        state->theme.scale = bamboviz::preset_to_factor(state->cfg.ui_scale_preset);
    }

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--points" && i + 1 < argc) state->point_count = std::stoul(argv[++i]);
        else if (arg == "--width" && i + 1 < argc) { state->win_width = std::stoul(argv[++i]); state->exact_size = true; }
        else if (arg == "--height" && i + 1 < argc) { state->win_height = std::stoul(argv[++i]); state->exact_size = true; }
        else if (arg == "--exact-size") state->exact_size = true;
        else if (arg == "--event-driven") { state->event_driven = true; state->fixed_rate_cli = false; }
        else if (arg == "--fixed-rate") { state->event_driven = false; state->fixed_rate_cli = true; }
        else if (arg == "--render-hz" && i + 1 < argc) state->render_hz = std::max(1.0f, std::stof(argv[++i]));
        else if (arg == "--buffer-strategy" && i + 1 < argc) state->settings.buffer_strategy = parse_strategy(argv[++i]);
        else if (arg == "--ui-scale" && i + 1 < argc) {
            state->theme.scale = std::clamp(std::stof(argv[++i]), 1.0f, 2.5f);
            state->cfg.ui_scale_preset = bamboviz::factor_to_preset(state->theme.scale);
            state->ui_scale_cli_override = true;
        } else if (arg == "--collapse-sidebar") state->sidebar_collapsed = true;
        else if (arg == "--smoke-frames" && i + 1 < argc) state->smoke_frames = std::stoull(argv[++i]);
        else if (arg == "--quad") state->settings.point_mode = bamboviz::PointRenderMode::InstancedQuad;
        else if (arg == "--point-size" && i + 1 < argc) state->settings.point_size_px = std::stof(argv[++i]);
        else if (arg == "--color-mode" && i + 1 < argc) {
            state->color_mode_cli_set = true;
            std::string cm = argv[++i];
            if (cm == "flat") state->settings.color_mode = bamboviz::ColorMode::Flat;
            else if (cm == "z") state->settings.color_mode = bamboviz::ColorMode::HeightZ;
            else if (cm == "dist") state->settings.color_mode = bamboviz::ColorMode::Distance;
            else if (cm == "intensity") state->settings.color_mode = bamboviz::ColorMode::Intensity;
            else if (cm == "reflectivity") state->settings.color_mode = bamboviz::ColorMode::Reflectivity;
            else if (cm == "rgb") state->settings.color_mode = bamboviz::ColorMode::RGB;
            else if (cm == "ring") state->settings.color_mode = bamboviz::ColorMode::Ring;
        } else if (arg == "--grid" && i + 1 < argc) {
            state->show_grid_cli_set = true;
            state->show_grid_cli_val = (std::stoi(argv[++i]) != 0);
        } else if (arg == "--axes" && i + 1 < argc) {
            state->show_axes_cli_set = true;
            state->show_axes_cli_val = (std::stoi(argv[++i]) != 0);
        } else if (arg == "--orbit") state->continuous_orbit = true;
        else if (arg == "--orbit-speed" && i + 1 < argc) state->orbit_deg_per_frame = std::stof(argv[++i]);
        else if (arg == "--vsync") state->vsync_opt = true;
        else if (arg == "--ros-topic" && i + 1 < argc) {
            state->ros_cli_topic = argv[++i];
            state->data_source = DataSourceMode::Ros2;
        } else if (arg == "--fixed-frame" && i + 1 < argc) {
            state->fixed_frame = argv[++i];
        } else if (arg == "--tf-policy" && i + 1 < argc) {
#ifdef BAMBOVIZ_HAS_ROS2
            std::string tp = argv[++i];
            if (tp == "wait") state->tf_policy = bamboviz::ros2::TransformPolicy::BoundedWait;
            else if (tp == "fallback") state->tf_policy = bamboviz::ros2::TransformPolicy::LatestFallback;
            else if (tp == "reject") state->tf_policy = bamboviz::ros2::TransformPolicy::RejectInvalid;
            else state->tf_policy = bamboviz::ros2::TransformPolicy::ExactTimestamp;
#else
            ++i;
#endif
        } else if (arg == "--qos" && i + 1 < argc) {
#ifdef BAMBOVIZ_HAS_ROS2
            std::string qs = argv[++i];
            if (qs == "reliable") state->qos_preset = bamboviz::ros2::QosPreset::ReliableVolatile;
            else if (qs == "best_effort") state->qos_preset = bamboviz::ros2::QosPreset::BestEffortVolatile;
            else if (qs == "transient") state->qos_preset = bamboviz::ros2::QosPreset::ReliableTransientLocal;
            else if (qs == "sensor") state->qos_preset = bamboviz::ros2::QosPreset::SensorData;
            else state->qos_preset = bamboviz::ros2::QosPreset::Auto;
#else
            ++i;
#endif
        } else if (arg == "--stats-log" && i + 1 < argc) state->stats_log_path = argv[++i];
        else if (arg == "--latency-log" && i + 1 < argc) state->latency_log_path = argv[++i];
        else if (arg == "--ready-file" && i + 1 < argc) state->ready_file_path = argv[++i];
        else if (arg == "--visual-beacon") state->visual_beacon.store(true, std::memory_order_relaxed);
        else if (arg == "--stats-interval" && i + 1 < argc) state->stats_interval_s = std::max(0.5, std::stod(argv[++i]));
        else if (arg == "--startup-log" && i + 1 < argc) state->startup_log_path = argv[++i];
        else if (arg == "--max-runtime" && i + 1 < argc) state->max_runtime_s = std::stod(argv[++i]);
        else if (arg == "--bench-warmup" && i + 1 < argc) state->bench_warmup_s = std::stod(argv[++i]);
        else if (arg == "--bench-duration" && i + 1 < argc) {
            state->bench_duration_s = std::stod(argv[++i]);
            state->bench_active = (state->bench_duration_s > 0.0);
        } else if (arg == "--bench-csv" && i + 1 < argc) state->bench_csv = argv[++i];
        else if (arg == "--discover-at-start") state->defer_discovery = false;
    }

    if (state->show_grid_cli_set) state->settings.show_grid = state->show_grid_cli_val;
    if (state->show_axes_cli_set) state->settings.show_axes = state->show_axes_cli_val;
    if (state->smoke_frames > 0 || state->bench_active) {
        state->continuous_orbit = true;
    }

    state->gpu_done->lat = &state->latency;
    state->gpu_done->lat_mtx = &state->lat_mtx;

    if (!state->stats_log_path.empty()) {
        state->stats_log.open(state->stats_log_path);
        state->stats_log << "elapsed_s,rendered_frames,gpu_committed,unique_encoded,unique_submitted,gpu_completed,"
                            "upload_attempts,upload_success,upload_skipped,"
                            "busy_skips,alloc_failures,active_gpu_buffers,pending_callbacks,validation_errors,points,viewport,"
                            "fps,frame_ms,encode_ms,upload_ms,ram_rss_mb,ram_pss_mb,"
                            "rx_count,raw_replaced,parse_completed,invalid_count,"
                            "tf_exact,tf_fallback,tf_rejected,snap_replaced,epoch_discarded,tf_stale\n";
    }
    state->startup.t_cli_ms = ms_since(state->start_tp);

#ifdef BAMBOVIZ_HAS_ROS2
    {
        const auto t_r0 = std::chrono::steady_clock::now();
        std::string rerr;
        if (state->ros.init("bamboviz_app", &rerr)) {
            state->ros.set_fixed_frame(state->fixed_frame);
            state->ros.set_transform_policy(state->tf_policy, 10);
            state->ros.set_on_snapshot_callback([state, surf = state->surface]() {
                const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                state->last_wakeup_ns.store(now_ns, std::memory_order_release);
                // Only wake immediately in Event-driven mode; Fixed-rate mode picks up
                // the latest snapshot on its strict paint_hz tick without extra frames.
                if (state->event_driven) {
                    surf->invalidate();
                    gpu::ExternalDawnSurface::wake_main_loop();
                }
            });
            if (!state->ros_cli_topic.empty()) {
                state->ros.subscribe_pointcloud(state->ros_cli_topic, state->qos_preset, 5, &rerr);
                state->active_topic = state->ros_cli_topic;
            }
            if (!state->defer_discovery) {
                state->topics = state->ros.discover_topics(false);
                state->topics_loaded = true;
            }
        }
        state->startup.t_ros_init_ms = ms_since(t_r0);
    }
#endif
    std::signal(SIGTERM, on_sigterm);
    std::signal(SIGINT, on_sigterm);

    // Lightweight watchdog only for automated stats-log / max-runtime runs so static/idle
    // event-driven scenes still log metrics and exit cleanly on schedule or SIGTERM.
    if (state->max_runtime_s > 0.0 || !state->stats_log_path.empty()) {
        state->watchdog_thread = std::thread([state]() {
            double last_log = 0.0;
            while (!state->watchdog_stop.load(std::memory_order_acquire)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                const double elapsed = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - state->start_tp).count();
                if (state->stats_log.is_open() && (elapsed - last_log) >= state->stats_interval_s) {
                    last_log = elapsed;
                    emit_stats_row(*state, elapsed);
                }
                if (g_stop_requested.load(std::memory_order_acquire) ||
                    (state->max_runtime_s > 0.0 && elapsed >= state->max_runtime_s)) {
                    state->gpu_done->alive.store(false, std::memory_order_release);
                    emit_stats_row(*state, elapsed);
                    write_latency_csv(*state);
                    std::fflush(stdout);
                    std::_Exit(0);
                }
            }
        });
    }

    // Event-driven deferred retry thread: sleeps on CV (0% CPU when healthy),
    // wakes 5 ms after a busy-upload skip so no valid snapshot stalls permanently.
    if (state->event_driven && state->data_source == DataSourceMode::Ros2) {
        state->retry_thread = std::thread([state]() {
            while (!state->retry_stop.load(std::memory_order_acquire)) {
                {
                    std::unique_lock<std::mutex> lk(state->retry_mtx);
                    state->retry_cv.wait(lk, [&]() {
                        return state->retry_stop.load(std::memory_order_acquire) ||
                               state->retry_pending.load(std::memory_order_acquire);
                    });
                }
                if (state->retry_stop.load(std::memory_order_acquire)) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                if (state->retry_stop.load(std::memory_order_acquire)) break;
                if (state->retry_pending.exchange(false, std::memory_order_acq_rel)) {
                    state->surface->invalidate();
                    gpu::ExternalDawnSurface::wake_main_loop();
                }
            }
        });
    }

    {
        const auto t_c0 = std::chrono::steady_clock::now();
        if (state->data_source == DataSourceMode::Synthetic) {
            if (!state->color_mode_cli_set) state->settings.color_mode = bamboviz::ColorMode::Intensity;
            regenerate_cloud(*state);
        }
        state->startup.t_cloud_prep_ms = ms_since(t_c0);
    }

    state->surface->set_with_depth(true);
    const bool fixed_ros = (!state->event_driven && state->data_source == DataSourceMode::Ros2);
    const bool anim_init = (state->continuous_orbit || state->dynamic_update || state->bench_active || fixed_ros);
    state->surface->set_animated(anim_init);
    state->surface->set_paint_hz(anim_init ? state->render_hz : 0.0f);

    state->surface->set_post_submit_callback([state](double) {
        // Fired by BamboUI immediately AFTER m_queue.Submit(1, &commands) returns!
        const auto submit_tp = std::chrono::steady_clock::now();
        PendingSubmitSlot slot{};
        {
            std::lock_guard<std::mutex> lk(state->submit_mtx);
            slot = state->pending_submit;
            state->pending_submit = PendingSubmitSlot{};
        }

        if (slot.has_new_encode && state->data_source == DataSourceMode::Ros2) {
            if (slot.upload_gen > 0 && slot.upload_gen != state->last_submitted_upload_gen) {
                state->last_submitted_upload_gen = slot.upload_gen;
                ++state->unique_submitted_count;
                {
                    std::lock_guard<std::mutex> lk(state->lat_mtx);
                    if (slot.has_cb_tp) {
                        const double cb_sub = std::chrono::duration<double, std::milli>(submit_tp - slot.cb_tp).count();
                        state->latency.cb_to_submit_ms.push(cb_sub);
                    }
                    if (state->has_last_submit_tp) {
                        const double gap = std::chrono::duration<double, std::milli>(submit_tp - state->last_submit_tp).count();
                        state->latency.inter_submit_ms.push(gap);
                    }
                    state->last_submit_tp = submit_tp;
                    state->has_last_submit_tp = true;
                }
                if (state->has_cached_queue && state->cached_queue) {
                    auto done = state->gpu_done;
                    const bool has_cb = slot.has_cb_tp;
                    const auto cb_tp = slot.cb_tp;
                    done->in_flight.fetch_add(1, std::memory_order_relaxed);
                    state->cached_queue.OnSubmittedWorkDone(
                        wgpu::CallbackMode::AllowProcessEvents,
                        [done, has_cb, cb_tp](wgpu::QueueWorkDoneStatus status, wgpu::StringView) {
                            done->in_flight.fetch_sub(1, std::memory_order_relaxed);
                            if (status == wgpu::QueueWorkDoneStatus::Success) {
                                done->completed.fetch_add(1, std::memory_order_relaxed);
                                if (has_cb && done->alive.load(std::memory_order_acquire) &&
                                    done->lat_mtx && done->lat) {
                                    const double cb_done = std::chrono::duration<double, std::milli>(
                                        std::chrono::steady_clock::now() - cb_tp).count();
                                    std::lock_guard<std::mutex> lk(*done->lat_mtx);
                                    done->lat->cb_to_gpu_done_ms.push(cb_done);
                                }
                            }
                        });
                }
            }
        }

        if (!state->ready_written.load(std::memory_order_relaxed) && !state->ready_file_path.empty()) {
            const bool ready_now = (state->data_source == DataSourceMode::Ros2)
                ? (state->active_points.load() > 0 && state->unique_submitted_count.load() > 0)
                : (state->rendered_frames.load() > 0);
            if (ready_now && !state->ready_written.exchange(true, std::memory_order_acq_rel)) {
                write_ready_file_atomic(*state, state->active_points.load(),
                                        slot.epoch, slot.seq);
            }
        }
    });

    state->surface->set_shutdown_callback([state]() {
        state->gpu_done->alive.store(false, std::memory_order_release);
        state->cached_queue = nullptr;
        state->has_cached_queue = false;
        state->renderer.shutdown();
    });

    state->surface->set_record_callback(
        [state](const gpu::ExternalDawnContext& ctx, std::string* error) -> bool {
            const auto t_now = std::chrono::steady_clock::now();
            const int64_t wk_ns = state->last_wakeup_ns.exchange(0, std::memory_order_acq_rel);
            if (wk_ns > 0) {
                const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    t_now.time_since_epoch()).count();
                const double wk_ms = double(now_ns - wk_ns) * 1e-6;
                if (wk_ms >= 0.0 && wk_ms < 60000.0) {
                    std::lock_guard<std::mutex> lk(state->lat_mtx);
                    state->latency.wakeup_ms.push(wk_ms);
                }
            }
            if (state->rendered_frames.load() > 0) {
                state->last_frame_ms =
                    std::chrono::duration<double, std::milli>(t_now - state->last_render_tp).count();
                if (state->last_frame_ms > 0.001) state->last_fps = 1000.0 / state->last_frame_ms;
            }
            state->last_render_tp = t_now;
            state->vp_width = ctx.width;
            state->vp_height = ctx.height;

            wgpu::Instance inst(static_cast<WGPUInstance>(ctx.instance));
            wgpu::Device dev(static_cast<WGPUDevice>(ctx.device));
            wgpu::Queue q(static_cast<WGPUQueue>(ctx.queue));
            state->cached_queue = q;
            state->has_cached_queue = static_cast<bool>(q);
            wgpu::CommandEncoder enc(static_cast<WGPUCommandEncoder>(ctx.command_encoder));
            wgpu::TextureView color_view(static_cast<WGPUTextureView>(ctx.color_view));
            wgpu::TextureView depth_view(static_cast<WGPUTextureView>(ctx.depth_view));

            if (!state->renderer.initialized()) {
                if (!state->renderer.init(inst, dev, q,
                                          wgpu::TextureFormat::RGBA8Unorm,
                                          wgpu::TextureFormat::Depth32Float, error)) {
                    return false;
                }
                state->has_timestamps = ctx.has_timestamp_query;
                state->adapter_name = ctx.adapter_name.empty() ? "Hardware GPU" : ctx.adapter_name;
                state->backend_name = ctx.backend.empty() ? "Vulkan" : ctx.backend;
                if (state->data_source == DataSourceMode::Synthetic) state->cloud_dirty = true;
            }

            state->renderer.poll_async_buffers();

            bool uploaded = false;
            if (state->data_source == DataSourceMode::Synthetic) {
                if (state->cloud_dirty) {
                    if (state->point_count == 0) {
                        state->renderer.clear_active_cloud();
                        state->active_points = 0;
                    } else {
                        state->renderer.set_point_cloud(state->cloud, state->settings.buffer_strategy, &uploaded);
                        state->active_points = state->renderer.point_count();
                    }
                    state->cloud_dirty = false;
                    state->path_name = state->point_count == 0 ? "Synthetic (Empty)" : "Synthetic";
                }
            }
#ifdef BAMBOVIZ_HAS_ROS2
            else {
                auto snap = state->ros.take_latest_snapshot(state->last_ros_seq);
                if (snap && snap->tf_ok) {
                    bamboviz::ActiveCloudState cand{};
                    cand.sequence_id = snap->sequence_id;
                    cand.subscription_epoch = snap->subscription_epoch;
                    cand.msg_stamp_ns = snap->msg_stamp_ns;
                    cand.source_topic = snap->source_topic;
                    cand.source_frame = snap->frame_id;
                    cand.fixed_frame = snap->fixed_frame;
                    cand.tf_matrix = snap->tf_matrix;
                    cand.layout = snap->layout;
                    cand.valid = true;

                    ++state->ros_upload_attempts;
                    const uint64_t prev_busy = state->renderer.busy_skipped_uploads();
                    bool alloc_failed = false;
                    const bool ok_commit = state->renderer.commit_point_cloud(
                        snap->gpu_bytes, cand, state->settings.buffer_strategy, &uploaded, &alloc_failed);
                    const auto t_upload_done = std::chrono::steady_clock::now();
                    if (ok_commit && uploaded) {
                        // Advance last_ros_seq ONLY after atomic GPU commit succeeds!
                        state->last_ros_seq = snap->sequence_id;
                        state->last_ros_cb_tp = snap->callback_tp;
                        state->has_last_ros_cb_tp = true;
                        state->last_ros_cb_seq = snap->sequence_id;
                        state->last_ros_cb_epoch = snap->subscription_epoch;
                        ++state->ros_upload_success;
                        ++state->gpu_committed_count;
                        state->active_points = state->renderer.point_count();
                        state->path_name = bamboviz::ros2::to_string(snap->path);
                        state->tf_status = snap->tf_status;
                        if (state->visual_beacon.load(std::memory_order_relaxed)) {
                            state->settings.clear_color_dark = ((snap->sequence_id & 1u) == 0u);
                        }
                        {
                            std::lock_guard<std::mutex> lk(state->lat_mtx);
                            const double cb_proc = std::chrono::duration<double, std::milli>(
                                snap->proc_start_tp - snap->callback_tp).count();
                            const double cb_up = std::chrono::duration<double, std::milli>(
                                t_upload_done - snap->callback_tp).count();
                            state->latency.cb_to_proc_ms.push(cb_proc);
                            state->latency.cb_to_upload_ms.push(cb_up);
                        }
                        state->stats_dirty.store(true, std::memory_order_relaxed);
                    } else {
                        ++state->ros_upload_skipped;
                        if (state->event_driven && !alloc_failed &&
                            snap->layout.point_count > 0 &&
                            state->renderer.busy_skipped_uploads() > prev_busy) {
                            state->retry_pending.store(true, std::memory_order_release);
                            state->retry_cv.notify_one();
                        }
                    }
                }
                const auto rs = state->ros.stats();
                state->input_hz = rs.input_hz;
                state->bandwidth_mb_s = rs.bandwidth_mb_s;
                state->qos_warning = rs.qos_warning;
                if (state->tf_stale != rs.tf_stale) state->stats_dirty.store(true, std::memory_order_relaxed);
                state->tf_stale = rs.tf_stale;
                state->tf_stale_age_ms = rs.tf_stale_age_ms;
                if (rs.tf_stale || rs.tf_rejected_count > 0 || state->active_points.load() == 0) {
                    state->tf_status = rs.tf_status;
                }
            }
#endif

            if (state->continuous_orbit) {
                state->camera.rotate(state->orbit_deg_per_frame, 0.0f);
            }
            state->camera.set_viewport(ctx.width, ctx.height);

            bamboviz::FrameRenderStats fs{};
            const bool ok = state->renderer.render(enc, color_view, depth_view,
                                                   ctx.width, ctx.height,
                                                   state->camera, state->settings,
                                                   &fs, false);
            if (ok && state->data_source == DataSourceMode::Ros2) {
                const uint64_t gen = state->renderer.active_cloud_state().upload_generation;
                if (gen > 0 && gen != state->last_encoded_upload_gen) {
                    const auto t_enc_done = std::chrono::steady_clock::now();
                    state->last_encoded_upload_gen = gen;
                    ++state->unique_encoded_count;
                    if (state->has_last_ros_cb_tp) {
                        std::lock_guard<std::mutex> lk(state->lat_mtx);
                        const double cb_enc = std::chrono::duration<double, std::milli>(
                            t_enc_done - state->last_ros_cb_tp).count();
                        state->latency.cb_to_encode_ms.push(cb_enc);
                    }
                    std::lock_guard<std::mutex> lk(state->submit_mtx);
                    state->pending_submit.has_new_encode = true;
                    state->pending_submit.upload_gen = gen;
                    state->pending_submit.seq = state->last_ros_cb_seq;
                    state->pending_submit.epoch = state->last_ros_cb_epoch;
                    state->pending_submit.points = state->active_points.load();
                    state->pending_submit.cb_tp = state->last_ros_cb_tp;
                    state->pending_submit.has_cb_tp = state->has_last_ros_cb_tp;
                }
            }
            state->last_encode_ms = fs.encode_cpu_ms;
            if (fs.upload_occurred) state->last_upload_ms = fs.upload_cpu_ms;
            ++state->rendered_frames;

            if (!state->first_frame_logged) {
                state->first_frame_logged = true;
                state->first_frame_tp = t_now;
                state->startup.t_first_frame_ms =
                    std::chrono::duration<double, std::milli>(t_now - state->start_tp).count();
                std::printf("[bamboviz_app] First frame: %.2f ms | Adapter: %s (%s) | Viewport: %ux%u | UI Scale: %.2f | Mode: %s | RenderHz: %.0f | Buf: %s | Depth: %s | Points: %u\n",
                            state->startup.t_first_frame_ms, state->adapter_name.c_str(), state->backend_name.c_str(),
                            ctx.width, ctx.height, state->theme.scale,
                            state->event_driven ? "Event-driven" : "Fixed-rate",
                            state->render_hz,
                            bamboviz::to_string(state->settings.buffer_strategy),
                            ctx.depth_enabled ? "ON" : "OFF", state->active_points.load());
                std::fflush(stdout);
                if (!state->ui_synced_first_frame && state->trigger_ui_repaint) {
                    state->ui_synced_first_frame = true;
                    state->trigger_ui_repaint();
                }
            }

            if (!state->first_valid_cloud_logged && state->active_points.load() > 0) {
                state->first_valid_cloud_logged = true;
                state->startup.t_first_valid_cloud_ms =
                    std::chrono::duration<double, std::milli>(t_now - state->start_tp).count();
                std::printf("[bamboviz_app] First valid cloud: %.2f ms | Points: %u\n",
                            state->startup.t_first_valid_cloud_ms, state->active_points.load());
                std::fflush(stdout);
                write_startup_csv(state->startup_log_path, *state);
                if (state->trigger_ui_repaint) state->trigger_ui_repaint();
            }

            // Refresh sidebar telemetry at most 4 Hz and ONLY when something actually changed.
            const bool need_ui_stats = state->continuous_orbit ||
                                       state->stats_dirty.load(std::memory_order_relaxed) ||
                                       (!state->event_driven && state->data_source == DataSourceMode::Ros2);
            if (need_ui_stats && (ctx.now_seconds - state->last_ui_refresh_s) >= 0.25) {
                state->last_ui_refresh_s = ctx.now_seconds;
                state->stats_dirty.store(false, std::memory_order_relaxed);
                if (state->trigger_ui_repaint) state->trigger_ui_repaint();
            }

            if (g_stop_requested.load(std::memory_order_acquire)) {
                state->gpu_done->alive.store(false, std::memory_order_release);
                const double elapsed_sig = std::chrono::duration<double>(t_now - state->start_tp).count();
                emit_stats_row(*state, elapsed_sig);
                write_latency_csv(*state);
                std::fflush(stdout);
                std::_Exit(0);
            }
            if (state->max_runtime_s > 0.0) {
                const double elapsed_run_s = std::chrono::duration<double>(t_now - state->start_tp).count();
                if (elapsed_run_s >= state->max_runtime_s) {
                    state->gpu_done->alive.store(false, std::memory_order_release);
                    emit_stats_row(*state, elapsed_run_s);
                    write_latency_csv(*state);
                    std::fflush(stdout);
                    std::_Exit(0);
                }
            }

            if (state->bench_active) {
                if (state->rendered_frames == 1) state->bench_t0 = t_now;
                const double elapsed = std::chrono::duration<double>(t_now - state->bench_t0).count();
                if (!state->bench_warmup_done && elapsed >= state->bench_warmup_s) {
                    state->bench_warmup_done = true;
                    state->bench_t0 = t_now;
                    state->profiler.start_window();
                } else if (state->bench_warmup_done && state->last_frame_ms > 0.0) {
                    state->profiler.record_frame(state->last_frame_ms, fs.encode_cpu_ms, fs.upload_cpu_ms,
                                                 -1.0, fs.bytes_uploaded_pointcloud, fs.upload_occurred);
                    if (elapsed >= state->bench_duration_s) {
                        const auto sum = state->profiler.finish_window(state->renderer.total_buffer_allocations(), true);
                        std::printf("[bamboviz_app bench] pts=%u vp=%ux%u fps=%.2f med=%.3fms p99=%.3fms cpu=%.1f%% rss=%.1fMiB\n",
                                    state->active_points.load(), state->vp_width, state->vp_height,
                                    sum.avg_fps, sum.median_frame_ms, sum.p99_frame_ms, sum.cpu_percent, sum.ram_rss_mb);
                        std::fflush(stdout);
                        if (!state->bench_csv.empty()) write_bamboui_bench_csv(state->bench_csv, *state, sum);
                        std::_Exit(0);
                    }
                }
            }

            if (state->smoke_frames > 0 && state->rendered_frames >= state->smoke_frames) {
                std::printf("[bamboviz_app smoke] Completed %llu frames (fps=%.1f, vp=%ux%u). Clean exit.\n",
                            static_cast<unsigned long long>(state->rendered_frames.load()),
                            state->last_fps, state->vp_width, state->vp_height);
                std::fflush(stdout);
                std::_Exit(0);
            }
            return ok;
        });

    WindowOptions window;
    window.title = "bamboviz — ROS2 + WebGPU (Dawn/Vulkan)";
    window.width = int(state->win_width);
    window.height = int(state->win_height);
    window.vsync = state->vsync_opt;
    window.scale_to_monitor = !state->exact_size;

    Theme bamboo_theme = Theme::dark();

    const Color c_bg     = Color{20, 23, 29, 255};
    const Color c_card   = Color{28, 32, 40, 255};
    const Color c_btn    = Color{46, 52, 65, 255};
    const Color c_btn_on = Color{42, 118, 224, 255};
    const Color c_border = Color{62, 70, 86, 255};
    const Color c_text   = Color{240, 244, 250, 255};
    const Color c_label  = Color{186, 196, 212, 255};
    const Color c_accent = Color{98, 174, 255, 255};
    const Color c_warn   = Color{245, 178, 72, 255};
    const Color c_err    = Color{240, 96, 96, 255};

    state->startup.t_app_enter_ms = ms_since(state->start_tp);

    const int rc = App::run(window, bamboo_theme, [state, c_bg, c_card, c_btn, c_btn_on, c_border, c_text, c_label, c_accent, c_warn, c_err](Ui& ui) -> Element {
        state->trigger_ui_repaint = [&ui]() { ui.request_repaint(); };
        if (!state->key_handler_installed) {
            state->key_handler_installed = true;
            ui.add_global_key_handler([state, &ui](const GlobalKeyEvent& e) -> KeyResult {
                if (e.ctrl()) {
                    if (e.key == 61 || e.key == 334) { // '=' / KP_ADD
                        step_ui_scale(*state, 0.25f);
                        ui.request_repaint();
                        return {true, true};
                    }
                    if (e.key == 45 || e.key == 333) { // '-' / KP_SUBTRACT
                        step_ui_scale(*state, -0.25f);
                        ui.request_repaint();
                        return {true, true};
                    }
                    if (e.key == 48 || e.key == 320) { // '0' / KP_0
                        apply_scale_preset(*state, bamboviz::UiScalePreset::Auto);
                        ui.request_repaint();
                        return {true, true};
                    }
                }
                if (ui.text_input_focused() || e.ctrl() || e.alt() || e.super()) {
                    return {false, false};
                }
                bool cam_changed = false;
                bool ui_changed = false;
                switch (e.key) {
                    case 82: state->camera.reset(); cam_changed = true; break;                // R
                    case 87: state->camera.zoom(1.5f); cam_changed = true; break;             // W
                    case 83: state->camera.zoom(-1.5f); cam_changed = true; break;            // S
                    case 65: state->camera.rotate(-10.0f, 0.0f); cam_changed = true; break;   // A
                    case 68: state->camera.rotate(10.0f, 0.0f); cam_changed = true; break;    // D
                    case 81: state->camera.rotate(0.0f, -8.0f); cam_changed = true; break;    // Q
                    case 69: state->camera.rotate(0.0f, 8.0f); cam_changed = true; break;     // E
                    case 263: state->camera.pan(24.0f, 0.0f); cam_changed = true; break;      // Left
                    case 262: state->camera.pan(-24.0f, 0.0f); cam_changed = true; break;     // Right
                    case 265: state->camera.pan(0.0f, 24.0f); cam_changed = true; break;      // Up
                    case 264: state->camera.pan(0.0f, -24.0f); cam_changed = true; break;     // Down
                    case 71:                                                                  // G
                        state->settings.show_grid = !state->settings.show_grid;
                        cam_changed = true; ui_changed = true; break;
                    case 88:                                                                  // X
                        state->settings.show_axes = !state->settings.show_axes;
                        cam_changed = true; ui_changed = true; break;
                    case 32: {                                                                // Space
                        state->continuous_orbit = !state->continuous_orbit;
                        const bool anim = state->continuous_orbit || (!state->event_driven && state->data_source == DataSourceMode::Ros2);
                        state->surface->set_animated(anim);
                        state->surface->set_paint_hz(anim ? state->render_hz : 0.0f);
                        cam_changed = true; ui_changed = true; break;
                    }
                    default: break;
                }
                if (cam_changed) {
                    state->surface->invalidate();
                    if (ui_changed) ui.request_repaint();
                    else ui.request_paint();
                    return {true, true};
                }
                return {false, false};
            });
        }
        const auto& T = state->theme;
        const float sb_w = std::clamp(state->sidebar_width_base * T.scale, T.sidebar_min_w(), T.sidebar_max_w());

        auto btn = [&](const std::string& label, bool active, std::function<void()> on_clk) {
            return div()
                .px(T.pad_md()).py(T.pad_sm())
                .min_h(px(T.button_min_h()))
                .rounded(T.radius_sm())
                .bg(active ? c_btn_on : c_btn)
                .border(1.0f, active ? c_accent : c_border)
                .flex().items_center()
                .on_click(std::move(on_clk))
                .child(text(label).text_color(c_text).text_size(T.button_size()));
        };

        auto metric_row = [&](const std::string& k, const std::string& v, Color vc) {
            return div()
                .flex().flex_row().justify_between().items_center().gap(T.gap_md()).full_width()
                .child(text(k).text_color(c_label).text_size(T.stats_size()))
                .child(text(v).text_color(vc).text_size(T.stats_size()));
        };

        auto section_hdr = [&](const std::string& title, bool& open_flag) {
            return div()
                .full_width()
                .py(T.pad_sm())
                .flex().flex_row().justify_between().items_center()
                .on_click([&open_flag, &ui]() { open_flag = !open_flag; ui.request_repaint(); })
                .child(text(std::string(open_flag ? "▾ " : "▸ ") + title)
                           .text_color(c_accent)
                           .text_size(T.section_size()));
        };

        auto make_card = [&](std::vector<Element> children) {
            Element card = div()
                .full_width()
                .p(T.pad_md())
                .rounded(T.radius_md())
                .bg(c_card)
                .border(1.0f, c_border)
                .flex_col()
                .gap(T.gap_sm());
            for (auto& ch : children) card.child(std::move(ch));
            return card;
        };

        auto viewport = div()
            .key("viewport")
            .focusable(true)
            .grow(1.0f)
            .size_full()
            .custom_paint(state->surface)
            .on_pointer_down([state](float x, float y) {
                state->left_down = true;
                state->last_x = x;
                state->last_y = y;
            })
            .on_pointer_move([state, &ui](float x, float y) {
                const float dx = x - state->last_x;
                const float dy = y - state->last_y;
                state->last_x = x;
                state->last_y = y;
                if (state->left_down) {
                    state->camera.rotate(dx, dy);
                    state->surface->invalidate();
                    ui.request_paint();
                } else if (state->pan_down) {
                    state->camera.pan(dx, dy);
                    state->surface->invalidate();
                    ui.request_paint();
                }
            })
            .on_hover_move([state, &ui](float x, float y) {
                const float dx = x - state->last_x;
                const float dy = y - state->last_y;
                state->last_x = x;
                state->last_y = y;
                if (state->pan_down) {
                    state->camera.pan(dx, dy);
                    state->surface->invalidate();
                    ui.request_paint();
                }
            })
            .on_pointer_up([state](float, float) { state->left_down = false; })
            .on_pointer_button([state](int button, int action, int, float x, float y) {
                if (button == 1 || button == 2) {
                    state->pan_down = (action == 1);
                    state->last_x = x;
                    state->last_y = y;
                    return true;
                }
                return false;
            })
            .on_wheel([state, &ui](float, float dy) {
                state->camera.zoom(dy);
                state->surface->invalidate();
                ui.request_paint();
                return true;
            });

        Element root = div()
            .flex().flex_row().size_full().bg(c_bg)
            .child(std::move(viewport));

        if (state->sidebar_collapsed) {
            auto expand_btn = div()
                .p(T.pad_md()).bg(c_card).border(1.0f, c_border)
                .on_click([state, &ui]() { state->sidebar_collapsed = false; ui.request_repaint(); })
                .child(text("◀").text_color(c_text).text_size(T.button_size()));
            root.child(std::move(expand_btn));
            return root;
        }

        auto handle = div()
            .key("sidebar-handle")
            .focusable(true)
            .w(px(T.handle_w()))
            .h(pct(100.0f))
            .bg(c_border)
            .on_pointer_down([state](float x, float) {
                state->resizing_sidebar = true;
                state->resize_start_x = x;
                state->resize_start_w = state->sidebar_width_base;
            })
            .on_pointer_move([state, &ui](float x, float) {
                if (!state->resizing_sidebar) return;
                const float dx = (state->resize_start_x - x) / std::max(0.5f, state->theme.scale);
                state->sidebar_width_base = std::clamp(state->resize_start_w + dx, 340.0f, 620.0f);
                state->cfg.sidebar_width_base = state->sidebar_width_base;
                ui.request_repaint();
            })
            .on_pointer_up([state](float, float) {
                if (state->resizing_sidebar) {
                    state->resizing_sidebar = false;
                    bamboviz::save_app_config(state->cfg);
                }
            });

        std::vector<Element> sb_children;
        sb_children.push_back(
            div().full_width().flex().flex_row().justify_between().items_center()
                .child(text("bamboviz").text_color(c_text).text_size(T.title_size()))
                .child(btn("Hide ▶", false, [state, &ui]() {
                    state->sidebar_collapsed = true;
                    ui.request_repaint();
                }))
        );

        // 1. Application
        {
            std::vector<Element> items;
            items.push_back(section_hdr("Application", state->sec.app));
            if (state->sec.app) {
                items.push_back(metric_row("GPU", state->adapter_name, c_text));
                items.push_back(metric_row("Backend", state->backend_name, c_text));
                char vp_buf[64];
                if (state->vp_width > 0 && state->vp_height > 0) {
                    std::snprintf(vp_buf, sizeof(vp_buf), "%ux%u", state->vp_width, state->vp_height);
                } else {
                    std::snprintf(vp_buf, sizeof(vp_buf), "Initializing");
                }
                items.push_back(metric_row("Viewport", vp_buf, c_label));
                std::string buf_lbl = bamboviz::to_string(state->settings.buffer_strategy);
                if (buf_lbl == "SyncStagingDoubleBuffer") buf_lbl = "SyncStaging2";
                else if (buf_lbl == "SyncStagingTripleBuffer") buf_lbl = "SyncStaging3";
                else if (buf_lbl == "AsyncStagingDoubleBuffer") buf_lbl = "AsyncStaging2";
                else if (buf_lbl == "AsyncStagingTripleBuffer") buf_lbl = "AsyncStaging3";
                else if (buf_lbl == "PersistentWriteBuffer") buf_lbl = "Persistent";
                items.push_back(metric_row("Buffer", buf_lbl, c_label));
            }
            sb_children.push_back(make_card(std::move(items)));
        }

        // 2. Performance
        {
            std::vector<Element> items;
            items.push_back(section_hdr("Performance", state->sec.perf));
            if (state->sec.perf) {
                char b[64];
                const bool is_static_idle = (!state->continuous_orbit &&
                                             state->data_source == DataSourceMode::Synthetic &&
                                             state->rendered_frames <= 2);
                if (is_static_idle) {
                    items.push_back(metric_row("FPS", "Idle (static)", c_label));
                    items.push_back(metric_row("Frame Time", "Event-driven", c_label));
                } else {
                    std::snprintf(b, sizeof(b), "%.1f", state->last_fps);
                    items.push_back(metric_row("FPS", b, c_text));
                    std::snprintf(b, sizeof(b), "%.2f ms", state->last_frame_ms);
                    items.push_back(metric_row("Frame Time", b, c_text));
                }
                items.push_back(metric_row("GPU Time", "N/A", c_label));
                std::snprintf(b, sizeof(b), "%.3f ms", state->last_encode_ms);
                items.push_back(metric_row("CPU Encode", b, c_text));
                std::snprintf(b, sizeof(b), "%.3f ms", state->last_upload_ms);
                items.push_back(metric_row("Upload (last)", b, c_text));
                std::snprintf(b, sizeof(b), "%u", state->active_points.load());
                items.push_back(metric_row("Points", b, c_text));
                if (state->data_source == DataSourceMode::Ros2) {
                    std::snprintf(b, sizeof(b), "%.1f Hz", state->input_hz);
                    items.push_back(metric_row("Input Rate", b, c_text));
                    std::snprintf(b, sizeof(b), "%.1f MB/s", state->bandwidth_mb_s);
                    items.push_back(metric_row("Bandwidth", b, c_text));
                    items.push_back(metric_row("Path", state->path_name, c_accent));
                    Color tfc = c_text;
                    std::string tf_label = state->tf_status;
                    if (state->tf_stale) {
                        tfc = c_err;
                        char sb[48];
                        std::snprintf(sb, sizeof(sb), "STALE (%.0f ms) ", state->tf_stale_age_ms);
                        tf_label = std::string(sb) + state->tf_status;
                    } else if (state->tf_status.rfind("FALLBACK", 0) == 0) {
                        tfc = c_warn;
                    } else if (state->tf_status.rfind("REJECTED", 0) == 0) {
                        tfc = c_err;
                    }
                    items.push_back(metric_row("TF Status", tf_label, tfc));
                } else {
                    items.push_back(metric_row("Input Rate", "N/A", c_label));
                    items.push_back(metric_row("Bandwidth", "N/A", c_label));
                }
            }
            sb_children.push_back(make_card(std::move(items)));
        }

        // 3. Scene
        {
            std::vector<Element> items;
            items.push_back(section_hdr("Scene", state->sec.scene));
            if (state->sec.scene) {
                items.push_back(metric_row("Fixed Frame", state->fixed_frame, c_text));
                items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                    .child(btn(state->settings.show_grid ? "Grid: ON" : "Grid: OFF", state->settings.show_grid,
                               [state, &ui]() { state->settings.show_grid = !state->settings.show_grid; state->surface->invalidate(); ui.request_repaint(); }))
                    .child(btn(state->settings.show_axes ? "Axes: ON" : "Axes: OFF", state->settings.show_axes,
                               [state, &ui]() { state->settings.show_axes = !state->settings.show_axes; state->surface->invalidate(); ui.request_repaint(); })));
                items.push_back(btn(state->settings.clear_color_dark ? "Background: Dark" : "Background: Light",
                                    false,
                                    [state, &ui]() { state->settings.clear_color_dark = !state->settings.clear_color_dark; state->surface->invalidate(); ui.request_repaint(); }));
            }
            sb_children.push_back(make_card(std::move(items)));
        }

        // 4. Camera
        {
            std::vector<Element> items;
            items.push_back(section_hdr("Camera", state->sec.camera));
            if (state->sec.camera) {
                items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                    .child(btn("Reset", false, [state, &ui]() { state->camera.reset(); state->surface->invalidate(); ui.request_repaint(); }))
                    .child(btn(state->continuous_orbit ? "Orbit: ON" : "Orbit: OFF", state->continuous_orbit,
                               [state, &ui]() {
                                   state->continuous_orbit = !state->continuous_orbit;
                                   const bool anim = state->continuous_orbit || (!state->event_driven && state->data_source == DataSourceMode::Ros2);
                                   state->surface->set_animated(anim);
                                   state->surface->set_paint_hz(anim ? state->render_hz : 0.0f);
                                   state->surface->invalidate();
                                   ui.request_repaint();
                               })));
            }
            sb_children.push_back(make_card(std::move(items)));
        }

        // 5. PointCloud
        {
            std::vector<Element> items;
            items.push_back(section_hdr("PointCloud", state->sec.pointcloud));
            if (state->sec.pointcloud) {
                items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                    .child(btn("Synthetic", state->data_source == DataSourceMode::Synthetic, [state, &ui]() {
                        state->data_source = DataSourceMode::Synthetic;
                        state->surface->set_animated(state->continuous_orbit);
                        state->surface->set_paint_hz(state->continuous_orbit ? state->render_hz : 0.0f);
                        regenerate_cloud(*state);
                        ui.request_repaint();
                    }))
#ifdef BAMBOVIZ_HAS_ROS2
                    .child(btn("ROS2 Topic", state->data_source == DataSourceMode::Ros2, [state, &ui]() {
                        state->data_source = DataSourceMode::Ros2;
                        const bool anim = state->continuous_orbit || !state->event_driven;
                        state->surface->set_animated(anim);
                        state->surface->set_paint_hz(anim ? state->render_hz : 0.0f);
                        state->topics = state->ros.discover_topics(true);
                        state->frames = state->ros.discover_frames();
                        state->topics_loaded = true;
                        state->surface->invalidate();
                        ui.request_repaint();
                    }))
#endif
                );

                if (state->data_source == DataSourceMode::Synthetic) {
                    items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                        .child(btn("100k", state->point_count == 100'000, [state, &ui]() { state->point_count = 100'000; regenerate_cloud(*state); ui.request_repaint(); }))
                        .child(btn("1M", state->point_count == 1'000'000, [state, &ui]() { state->point_count = 1'000'000; regenerate_cloud(*state); ui.request_repaint(); }))
                        .child(btn("5M", state->point_count == 5'000'000, [state, &ui]() { state->point_count = 5'000'000; regenerate_cloud(*state); ui.request_repaint(); })));
                }
#ifdef BAMBOVIZ_HAS_ROS2
                else {
                    items.push_back(btn("Refresh Topics & TF", false, [state, &ui]() {
                        state->topics = state->ros.discover_topics(false);
                        state->frames = state->ros.discover_frames();
                        state->topics_loaded = true;
                        ui.request_repaint();
                    }));
                    if (!state->qos_warning.empty()) {
                        items.push_back(text(state->qos_warning).text_color(c_warn).text_size(T.desc_size()));
                    }
                    for (size_t i = 0; i < std::min<size_t>(state->topics.size(), 8); ++i) {
                        const auto& tp = state->topics[i];
                        if (!tp.is_pointcloud2) continue;
                        const bool is_sub = (state->active_topic == tp.name);
                        items.push_back(btn(tp.name + " [" + tp.qos_summary + "]", is_sub, [state, &ui, name = tp.name]() {
                            state->renderer.clear_active_cloud();
                            state->active_points = 0;
                            state->ros.subscribe_pointcloud(name, state->qos_preset, 5);
                            state->active_topic = name;
                            state->last_ros_seq = 0;
                            ui.request_repaint();
                        }));
                    }
                    items.push_back(text(std::string("TF Policy: ") + bamboviz::ros2::to_string(state->tf_policy))
                                        .text_color(c_label).text_size(T.label_size()));
                    items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                        .child(btn("Exact", state->tf_policy == bamboviz::ros2::TransformPolicy::ExactTimestamp, [state, &ui]() {
                            state->tf_policy = bamboviz::ros2::TransformPolicy::ExactTimestamp;
                            state->ros.set_transform_policy(state->tf_policy, 10);
                            ui.request_repaint();
                        }))
                        .child(btn("Wait", state->tf_policy == bamboviz::ros2::TransformPolicy::BoundedWait, [state, &ui]() {
                            state->tf_policy = bamboviz::ros2::TransformPolicy::BoundedWait;
                            state->ros.set_transform_policy(state->tf_policy, 20);
                            ui.request_repaint();
                        }))
                        .child(btn("Fallback", state->tf_policy == bamboviz::ros2::TransformPolicy::LatestFallback, [state, &ui]() {
                            state->tf_policy = bamboviz::ros2::TransformPolicy::LatestFallback;
                            state->ros.set_transform_policy(state->tf_policy, 10);
                            ui.request_repaint();
                        })));
                    if (!state->frames.empty()) {
                        items.push_back(text("TF Fixed Frame:").text_color(c_label).text_size(T.label_size()));
                        Element frow = div().flex().flex_row().gap(T.gap_sm()).full_width();
                        for (size_t i = 0; i < std::min<size_t>(state->frames.size(), 4); ++i) {
                            const std::string fn = state->frames[i];
                            frow.child(btn(fn, state->fixed_frame == fn, [state, &ui, fn]() {
                                state->fixed_frame = fn;
                                state->renderer.clear_active_cloud();
                                state->active_points = 0;
                                state->last_ros_seq = 0;
                                state->ros.set_fixed_frame(fn);
                                ui.request_repaint();
                            }));
                        }
                        items.push_back(std::move(frow));
                    }
                }
#endif

                items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                    .child(btn("PointList 1px", state->settings.point_mode == bamboviz::PointRenderMode::PointList,
                               [state, &ui]() { state->settings.point_mode = bamboviz::PointRenderMode::PointList; state->surface->invalidate(); ui.request_repaint(); }))
                    .child(btn("Quad", state->settings.point_mode == bamboviz::PointRenderMode::InstancedQuad,
                               [state, &ui]() { state->settings.point_mode = bamboviz::PointRenderMode::InstancedQuad; state->surface->invalidate(); ui.request_repaint(); })));

                if (state->settings.point_mode == bamboviz::PointRenderMode::InstancedQuad) {
                    Element srow = div().flex().flex_row().gap(T.gap_sm()).full_width();
                    for (float px_sz : {1.0f, 2.0f, 3.0f, 5.0f}) {
                        char lb[16]; std::snprintf(lb, sizeof(lb), "%.0fpx", px_sz);
                        srow.child(btn(lb, std::fabs(state->settings.point_size_px - px_sz) < 0.1f,
                                       [state, &ui, px_sz]() { state->settings.point_size_px = px_sz; state->surface->invalidate(); ui.request_repaint(); }));
                    }
                    items.push_back(std::move(srow));
                }

                items.push_back(text("Color Mode (Zero Re-upload)").text_color(c_label).text_size(T.label_size()));
                items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                    .child(btn("Z", state->settings.color_mode == bamboviz::ColorMode::HeightZ,
                               [state, &ui]() { state->settings.color_mode = bamboviz::ColorMode::HeightZ; state->surface->invalidate(); ui.request_repaint(); }))
                    .child(btn("Dist", state->settings.color_mode == bamboviz::ColorMode::Distance,
                               [state, &ui]() { state->settings.color_mode = bamboviz::ColorMode::Distance; state->surface->invalidate(); ui.request_repaint(); }))
                    .child(btn("Int", state->settings.color_mode == bamboviz::ColorMode::Intensity,
                               [state, &ui]() { state->settings.color_mode = bamboviz::ColorMode::Intensity; state->surface->invalidate(); ui.request_repaint(); }))
                    .child(btn("Flat", state->settings.color_mode == bamboviz::ColorMode::Flat,
                               [state, &ui]() { state->settings.color_mode = bamboviz::ColorMode::Flat; state->surface->invalidate(); ui.request_repaint(); })));

                items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                    .child(btn("Turbo", state->settings.colormap == bamboviz::Colormap::Turbo,
                               [state, &ui]() { state->settings.colormap = bamboviz::Colormap::Turbo; state->surface->invalidate(); ui.request_repaint(); }))
                    .child(btn("Viridis", state->settings.colormap == bamboviz::Colormap::Viridis,
                               [state, &ui]() { state->settings.colormap = bamboviz::Colormap::Viridis; state->surface->invalidate(); ui.request_repaint(); })));
                items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                    .child(btn("Grayscale", state->settings.colormap == bamboviz::Colormap::Grayscale,
                               [state, &ui]() { state->settings.colormap = bamboviz::Colormap::Grayscale; state->surface->invalidate(); ui.request_repaint(); }))
                    .child(btn("Invert", state->settings.invert_colormap,
                               [state, &ui]() { state->settings.invert_colormap = !state->settings.invert_colormap; state->surface->invalidate(); ui.request_repaint(); })));
            }
            sb_children.push_back(make_card(std::move(items)));
        }

        // 6. Settings
        {
            std::vector<Element> items;
            items.push_back(section_hdr("Settings", state->sec.settings));
            if (state->sec.settings) {
                char sc_buf[48];
                std::snprintf(sc_buf, sizeof(sc_buf), "UI Scale: %.0f%% (%s)",
                              state->theme.scale * 100.0f, bamboviz::to_string(state->cfg.ui_scale_preset));
                items.push_back(text(sc_buf).text_color(c_text).text_size(T.label_size()));
                items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                    .child(btn("Auto", state->cfg.ui_scale_preset == bamboviz::UiScalePreset::Auto,
                               [state, &ui]() { apply_scale_preset(*state, bamboviz::UiScalePreset::Auto); ui.request_repaint(); }))
                    .child(btn("100%", state->cfg.ui_scale_preset == bamboviz::UiScalePreset::Pct100,
                               [state, &ui]() { apply_scale_preset(*state, bamboviz::UiScalePreset::Pct100); ui.request_repaint(); }))
                    .child(btn("125%", state->cfg.ui_scale_preset == bamboviz::UiScalePreset::Pct125,
                               [state, &ui]() { apply_scale_preset(*state, bamboviz::UiScalePreset::Pct125); ui.request_repaint(); })));
                items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                    .child(btn("150%", state->cfg.ui_scale_preset == bamboviz::UiScalePreset::Pct150,
                               [state, &ui]() { apply_scale_preset(*state, bamboviz::UiScalePreset::Pct150); ui.request_repaint(); }))
                    .child(btn("175%", state->cfg.ui_scale_preset == bamboviz::UiScalePreset::Pct175,
                               [state, &ui]() { apply_scale_preset(*state, bamboviz::UiScalePreset::Pct175); ui.request_repaint(); }))
                    .child(btn("200%", state->cfg.ui_scale_preset == bamboviz::UiScalePreset::Pct200,
                               [state, &ui]() { apply_scale_preset(*state, bamboviz::UiScalePreset::Pct200); ui.request_repaint(); })));
                char rhz[48];
                std::snprintf(rhz, sizeof(rhz), "%.0f Hz", state->render_hz);
                items.push_back(metric_row("Render Rate", rhz, c_label));
                items.push_back(text("Keys: WASD/QE/Arrows, R, G, X, Space").text_color(c_label).text_size(T.min_size()));
                items.push_back(text("UI Scale: Ctrl + / - / 0").text_color(c_label).text_size(T.min_size()));
                items.push_back(metric_row("Render Mode", state->event_driven ? "Event-driven" : "Fixed-rate", c_label));
                items.push_back(metric_row("VSync", state->vsync_opt ? "ON" : "OFF (Mailbox)", c_label));
            }
            sb_children.push_back(make_card(std::move(items)));
        }

        Element sidebar = div()
            .w(px(sb_w))
            .h(pct(100.0f))
            .bg(c_bg)
            .p(T.pad_md())
            .flex_col()
            .gap(T.gap_md())
            .scroll_enabled(true);
        for (auto& ch : sb_children) sidebar.child(std::move(ch));

        root.child(std::move(handle));
        root.child(std::move(sidebar));
        return root;
    });
    state->trigger_ui_repaint = {};
    state->gpu_done->alive.store(false, std::memory_order_release);
    state->retry_stop.store(true, std::memory_order_release);
    state->retry_cv.notify_all();
    if (state->retry_thread.joinable()) state->retry_thread.join();
    state->watchdog_stop.store(true, std::memory_order_release);
    if (state->watchdog_thread.joinable()) state->watchdog_thread.join();
    write_latency_csv(*state);

#ifdef BAMBOVIZ_HAS_ROS2
    state->ros.set_on_snapshot_callback({});
    state->ros.shutdown();
#endif
    state->surface->set_post_submit_callback({});
    state->surface->set_record_callback({});
    state->surface->set_shutdown_callback({});
    state->cached_queue = nullptr;
    state->has_cached_queue = false;
    state->renderer.shutdown();
    return rc;
}
