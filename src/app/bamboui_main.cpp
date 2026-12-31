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
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace bamboo;

namespace {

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

struct AppState {
    std::shared_ptr<gpu::ExternalDawnSurface> surface = std::make_shared<gpu::ExternalDawnSurface>();
    bamboviz::SceneRenderer renderer{};
    bamboviz::OrbitCamera camera{};
    bamboviz::RenderSettings settings{};
    bamboviz::SyntheticCloud cloud{};
    bool cloud_dirty = true;
    uint32_t point_count = 1'000'000;
    bamboviz::PointLayout layout = bamboviz::PointLayout::XYZI;
    bamboviz::PointDistribution dist = bamboviz::PointDistribution::LiDARRadial;
    bool continuous_orbit = false;
    bool dynamic_update = false;
    uint32_t win_width = 1600;
    uint32_t win_height = 960;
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
    float resize_start_w = 360.0f;
    SectionOpen sec{};

    // Input state for 3D viewport
    bool left_down = false;
    bool pan_down = false;
    float last_x = 0.0f;
    float last_y = 0.0f;

    // Telemetry (updated at ~5 Hz for display so UI layout is NOT rebuilt every frame)
    double last_frame_ms = 0.0;
    double last_fps = 0.0;
    double last_encode_ms = 0.0;
    double last_upload_ms = 0.0;
    double last_ui_refresh_s = 0.0;
    uint64_t rendered_frames = 0;
    uint32_t active_points = 0;
    std::string adapter_name = "Detecting...";
    std::string backend_name = "Vulkan";
    std::string path_name = "Synthetic";
    std::string tf_status = "N/A";
    double input_hz = 0.0;
    double bandwidth_mb_s = 0.0;
    bool has_timestamps = false;
    std::chrono::steady_clock::time_point last_render_tp{};
    std::chrono::steady_clock::time_point start_tp{};
    std::chrono::steady_clock::time_point first_frame_tp{};
    bool first_frame_logged = false;
    bool ui_synced_first_frame = false;
    std::function<void()> trigger_ui_repaint{};

    // ROS2 state
    DataSourceMode data_source = DataSourceMode::Synthetic;
    std::string fixed_frame = "map";
    std::string ros_cli_topic{};
    std::string active_topic{};
    std::string qos_warning{};
    uint64_t last_ros_seq = 0;
#ifdef BAMBOVIZ_HAS_ROS2
    bamboviz::ros2::Ros2Bridge ros{};
    std::vector<bamboviz::ros2::TopicEntry> topics{};
    std::vector<std::string> frames{"map", "odom", "base_link", "lidar_link"};
    bamboviz::ros2::QosPreset qos_preset = bamboviz::ros2::QosPreset::Auto;
#endif

    // Automation / Benchmark flags
    uint64_t smoke_frames = 0;
    double bench_warmup_s = 0.0;
    double bench_duration_s = 0.0;
    bool bench_active = false;
    std::string bench_csv{};
    bool bench_warmup_done = false;
    bamboviz::Profiler profiler{};
    std::chrono::steady_clock::time_point bench_t0{};
    bool vsync_opt = false;
};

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
               "samples,duration_s,avg_fps,avg_frame_ms,median_frame_ms,p95_frame_ms,p99_frame_ms,max_frame_ms,"
               "avg_encode_ms,upload_ms_per_frame,upload_ms_per_actual,cpu_percent,ram_rss_mb,ram_pss_mb,"
               "gpu_util_percent,vram_used_mb,buffer_allocations,startup_to_first_frame_ms\n";
    }
    const double ttff_ms = std::chrono::duration<double, std::milli>(s.first_frame_tp - s.start_tp).count();
    out << "BamboUI_Integrated," << s.point_count << "," << bamboviz::to_string(s.layout) << ","
        << bamboviz::to_string(s.dist) << "," << s.win_width << "x" << s.win_height << ","
        << s.vp_width << "x" << s.vp_height << ","
        << bamboviz::to_string(s.settings.point_mode) << "," << s.settings.point_size_px << ","
        << s.theme.scale << "," << sum.sample_count << "," << sum.duration_s << "," << sum.avg_fps << ","
        << sum.avg_frame_ms << "," << sum.median_frame_ms << "," << sum.p95_frame_ms << ","
        << sum.p99_frame_ms << "," << sum.max_frame_ms << ","
        << sum.avg_encode_ms << "," << sum.avg_upload_ms_per_frame << "," << sum.avg_upload_ms_per_upload << ","
        << sum.cpu_percent << "," << sum.ram_rss_mb << "," << sum.ram_pss_mb << ","
        << sum.gpu_util_percent << "," << sum.vram_used_mb << ","
        << sum.buffer_allocations << "," << ttff_ms << "\n";
}

} // namespace

int main(int argc, char** argv) {
    auto state = std::make_shared<AppState>();
    state->start_tp = std::chrono::steady_clock::now();
    state->disp_info = bamboviz::detect_display_scale(1.0f);
    state->sidebar_width_base = state->cfg.sidebar_width_base;
    state->vsync_opt = state->cfg.vsync;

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
        else if (arg == "--width" && i + 1 < argc) state->win_width = std::stoul(argv[++i]);
        else if (arg == "--height" && i + 1 < argc) state->win_height = std::stoul(argv[++i]);
        else if (arg == "--ui-scale" && i + 1 < argc) {
            state->theme.scale = std::clamp(std::stof(argv[++i]), 1.0f, 2.5f);
            state->cfg.ui_scale_preset = bamboviz::factor_to_preset(state->theme.scale);
            state->ui_scale_cli_override = true;
        } else if (arg == "--collapse-sidebar") state->sidebar_collapsed = true;
        else if (arg == "--smoke-frames" && i + 1 < argc) state->smoke_frames = std::stoull(argv[++i]);
        else if (arg == "--quad") state->settings.point_mode = bamboviz::PointRenderMode::InstancedQuad;
        else if (arg == "--point-size" && i + 1 < argc) state->settings.point_size_px = std::stof(argv[++i]);
        else if (arg == "--orbit") state->continuous_orbit = true;
        else if (arg == "--vsync") state->vsync_opt = true;
        else if (arg == "--ros-topic" && i + 1 < argc) {
            state->ros_cli_topic = argv[++i];
            state->data_source = DataSourceMode::Ros2;
        } else if (arg == "--fixed-frame" && i + 1 < argc) {
            state->fixed_frame = argv[++i];
        } else if (arg == "--bench-warmup" && i + 1 < argc) state->bench_warmup_s = std::stod(argv[++i]);
        else if (arg == "--bench-duration" && i + 1 < argc) {
            state->bench_duration_s = std::stod(argv[++i]);
            state->bench_active = (state->bench_duration_s > 0.0);
        } else if (arg == "--bench-csv" && i + 1 < argc) state->bench_csv = argv[++i];
    }

    if (state->smoke_frames > 0 || state->bench_active) {
        state->continuous_orbit = true;
    }

#ifdef BAMBOVIZ_HAS_ROS2
    {
        std::string rerr;
        if (state->ros.init("bamboviz_app", &rerr)) {
            state->ros.set_fixed_frame(state->fixed_frame);
            if (!state->ros_cli_topic.empty()) {
                state->ros.subscribe_pointcloud(state->ros_cli_topic, state->qos_preset, 5, &rerr);
                state->active_topic = state->ros_cli_topic;
            }
            state->topics = state->ros.discover_topics(false);
        }
    }
#endif

    if (state->data_source == DataSourceMode::Synthetic) {
        state->settings.color_mode = bamboviz::ColorMode::Intensity;
        regenerate_cloud(*state);
    }

    state->surface->set_with_depth(true);
    const bool anim_init = (state->continuous_orbit || state->dynamic_update || state->data_source == DataSourceMode::Ros2);
    state->surface->set_animated(anim_init);
    state->surface->set_paint_hz((state->continuous_orbit || state->bench_active) ? 1000.0f
                                 : (state->data_source == DataSourceMode::Ros2 ? 60.0f : 0.0f));

    state->surface->set_shutdown_callback([state]() {
        state->renderer.shutdown();
    });

    state->surface->set_record_callback(
        [state](const gpu::ExternalDawnContext& ctx, std::string* error) -> bool {
            const auto t_now = std::chrono::steady_clock::now();
            if (state->rendered_frames > 0) {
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
                    state->renderer.set_point_cloud(state->cloud, state->settings.buffer_strategy, &uploaded);
                    state->cloud_dirty = false;
                    state->active_points = state->cloud.point_count;
                    state->path_name = "Synthetic";
                }
            }
#ifdef BAMBOVIZ_HAS_ROS2
            else {
                auto snap = state->ros.take_latest_snapshot(state->last_ros_seq);
                if (snap) {
                    state->last_ros_seq = snap->sequence_id;
                    state->renderer.set_point_cloud_transform(snap->tf_matrix);
                    state->renderer.set_point_cloud_raw(snap->gpu_bytes, snap->layout,
                                                        bamboviz::BufferStrategy::AsyncStagingTripleBuffer, &uploaded);
                    state->active_points = snap->layout.point_count;
                    state->path_name = bamboviz::ros2::to_string(snap->path);
                    state->tf_status = snap->tf_status;
                }
                const auto rs = state->ros.stats();
                state->input_hz = rs.input_hz;
                state->bandwidth_mb_s = rs.bandwidth_mb_s;
                state->qos_warning = rs.qos_warning;
            }
#endif

            if (state->continuous_orbit) {
                state->camera.rotate(0.45f, 0.0f);
            }
            state->camera.set_viewport(ctx.width, ctx.height);

            bamboviz::FrameRenderStats fs{};
            const bool ok = state->renderer.render(enc, color_view, depth_view,
                                                   ctx.width, ctx.height,
                                                   state->camera, state->settings,
                                                   &fs, false);
            state->last_encode_ms = fs.encode_cpu_ms;
            if (fs.upload_occurred) state->last_upload_ms = fs.upload_cpu_ms;
            ++state->rendered_frames;

            if (!state->first_frame_logged) {
                state->first_frame_logged = true;
                state->first_frame_tp = t_now;
                const double ttff =
                    std::chrono::duration<double, std::milli>(t_now - state->start_tp).count();
                std::printf("[bamboviz_app] First frame: %.2f ms | Adapter: %s (%s) | Viewport: %ux%u | UI Scale: %.2f | Depth: %s | Points: %u\n",
                            ttff, state->adapter_name.c_str(), state->backend_name.c_str(),
                            ctx.width, ctx.height, state->theme.scale,
                            ctx.depth_enabled ? "ON" : "OFF", state->active_points);
                std::fflush(stdout);
                if (!state->ui_synced_first_frame && state->trigger_ui_repaint) {
                    state->ui_synced_first_frame = true;
                    state->trigger_ui_repaint();
                }
            } else if ((state->continuous_orbit || state->data_source == DataSourceMode::Ros2) &&
                       (ctx.now_seconds - state->last_ui_refresh_s) >= 0.2) {
                state->last_ui_refresh_s = ctx.now_seconds;
                if (state->trigger_ui_repaint) state->trigger_ui_repaint();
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
                                    state->active_points, state->vp_width, state->vp_height,
                                    sum.avg_fps, sum.median_frame_ms, sum.p99_frame_ms, sum.cpu_percent, sum.ram_rss_mb);
                        std::fflush(stdout);
                        if (!state->bench_csv.empty()) write_bamboui_bench_csv(state->bench_csv, *state, sum);
                        std::exit(0);
                    }
                }
            }

            if (state->smoke_frames > 0 && state->rendered_frames >= state->smoke_frames) {
                std::printf("[bamboviz_app smoke] Completed %llu frames (fps=%.1f, vp=%ux%u). Clean exit.\n",
                            static_cast<unsigned long long>(state->rendered_frames),
                            state->last_fps, state->vp_width, state->vp_height);
                std::fflush(stdout);
                std::exit(0);
            }
            return ok;
        });

    WindowOptions window;
    window.title = "bamboviz — ROS2 + WebGPU (Dawn/Vulkan)";
    window.width = int(state->win_width);
    window.height = int(state->win_height);
    window.vsync = state->vsync_opt;

    Theme bamboo_theme = Theme::dark();

    // High-contrast engineering dark palette
    const Color c_bg        = Color{20, 23, 29, 255};
    const Color c_card      = Color{28, 32, 40, 255};
    const Color c_btn       = Color{46, 52, 65, 255};
    const Color c_btn_on    = Color{42, 118, 224, 255};
    const Color c_border    = Color{62, 70, 86, 255};
    const Color c_text      = Color{240, 244, 250, 255};
    const Color c_label     = Color{186, 196, 212, 255};
    const Color c_accent    = Color{98, 174, 255, 255};
    const Color c_warn      = Color{245, 178, 72, 255};

    const int rc = App::run(window, bamboo_theme, [state, c_bg, c_card, c_btn, c_btn_on, c_border, c_text, c_label, c_accent, c_warn](Ui& ui) -> Element {
        state->trigger_ui_repaint = [&ui]() { ui.request_repaint(); };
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

        // 3D Viewport
        auto viewport = div()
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

        // Root keyboard shortcuts (Ctrl +/-/0 for UI scale)
        Element root = div()
            .flex().flex_row().size_full().bg(c_bg)
            .on_key([state, &ui](int key, int action, int mods) -> bool {
                if (action != 1) return false; // press only
                const bool ctrl = (mods & 2) != 0;
                if (!ctrl) return false;
                if (key == 61 || key == 334) { // '=' or KP_ADD
                    step_ui_scale(*state, 0.25f);
                    ui.request_repaint();
                    return true;
                }
                if (key == 45 || key == 333) { // '-' or KP_SUBTRACT
                    step_ui_scale(*state, -0.25f);
                    ui.request_repaint();
                    return true;
                }
                if (key == 48 || key == 320) { // '0' or KP_0
                    apply_scale_preset(*state, bamboviz::UiScalePreset::Auto);
                    ui.request_repaint();
                    return true;
                }
                return false;
            })
            .child(std::move(viewport));

        if (state->sidebar_collapsed) {
            auto expand_btn = div()
                .p(T.pad_md()).bg(c_card).border(1.0f, c_border)
                .on_click([state, &ui]() { state->sidebar_collapsed = false; ui.request_repaint(); })
                .child(text("◀").text_color(c_text).text_size(T.button_size()));
            root.child(std::move(expand_btn));
            return root;
        }

        // Resize drag handle between viewport and sidebar
        auto handle = div()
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

        // Build sidebar sections
        std::vector<Element> sb_children;

        // Top header bar with title + collapse button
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
                std::snprintf(vp_buf, sizeof(vp_buf), "%ux%u", state->vp_width, state->vp_height);
                items.push_back(metric_row("Viewport", vp_buf, c_label));
            }
            sb_children.push_back(make_card(std::move(items)));
        }

        // 2. Performance (independent rows)
        {
            std::vector<Element> items;
            items.push_back(section_hdr("Performance", state->sec.perf));
            if (state->sec.perf) {
                char b[64];
                std::snprintf(b, sizeof(b), "%.1f", state->last_fps);
                items.push_back(metric_row("FPS", b, c_text));
                std::snprintf(b, sizeof(b), "%.2f ms", state->last_frame_ms);
                items.push_back(metric_row("Frame Time", b, c_text));
                items.push_back(metric_row("GPU Time", "N/A", c_label));
                std::snprintf(b, sizeof(b), "%.3f ms", state->last_encode_ms);
                items.push_back(metric_row("CPU Encode", b, c_text));
                std::snprintf(b, sizeof(b), "%.3f ms", state->last_upload_ms);
                items.push_back(metric_row("Upload (last)", b, c_text));
                std::snprintf(b, sizeof(b), "%u", state->active_points);
                items.push_back(metric_row("Points", b, c_text));
                if (state->data_source == DataSourceMode::Ros2) {
                    std::snprintf(b, sizeof(b), "%.1f Hz", state->input_hz);
                    items.push_back(metric_row("Input Rate", b, c_text));
                    std::snprintf(b, sizeof(b), "%.1f MB/s", state->bandwidth_mb_s);
                    items.push_back(metric_row("Bandwidth", b, c_text));
                    items.push_back(metric_row("Path", state->path_name, c_accent));
                    items.push_back(metric_row("TF Status", state->tf_status,
                                               state->tf_status.rfind("OK", 0) == 0 ? c_text : c_warn));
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
                                   state->surface->set_animated(state->continuous_orbit || state->data_source == DataSourceMode::Ros2);
                                   state->surface->set_paint_hz(state->continuous_orbit ? 1000.0f : (state->data_source == DataSourceMode::Ros2 ? 60.0f : 0.0f));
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
                // Source toggle
                items.push_back(div().flex().flex_row().gap(T.gap_sm()).full_width()
                    .child(btn("Synthetic", state->data_source == DataSourceMode::Synthetic, [state, &ui]() {
                        state->data_source = DataSourceMode::Synthetic;
                        state->surface->set_animated(state->continuous_orbit);
                        state->surface->set_paint_hz(state->continuous_orbit ? 1000.0f : 0.0f);
                        regenerate_cloud(*state);
                        ui.request_repaint();
                    }))
#ifdef BAMBOVIZ_HAS_ROS2
                    .child(btn("ROS2 Topic", state->data_source == DataSourceMode::Ros2, [state, &ui]() {
                        state->data_source = DataSourceMode::Ros2;
                        state->surface->set_animated(true);
                        state->surface->set_paint_hz(60.0f);
                        state->topics = state->ros.discover_topics(true);
                        state->frames = state->ros.discover_frames();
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
                            state->ros.subscribe_pointcloud(name, state->qos_preset, 5);
                            state->active_topic = name;
                            state->last_ros_seq = 0;
                            ui.request_repaint();
                        }));
                    }
                    if (!state->frames.empty()) {
                        items.push_back(text("TF Fixed Frame:").text_color(c_label).text_size(T.label_size()));
                        Element frow = div().flex().flex_row().gap(T.gap_sm()).full_width();
                        for (size_t i = 0; i < std::min<size_t>(state->frames.size(), 4); ++i) {
                            const std::string fn = state->frames[i];
                            frow.child(btn(fn, state->fixed_frame == fn, [state, &ui, fn]() {
                                state->fixed_frame = fn;
                                state->ros.set_fixed_frame(fn);
                                ui.request_repaint();
                            }));
                        }
                        items.push_back(std::move(frow));
                    }
                }
#endif

                // Render mode & point size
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

                // Color Mode (zero re-upload)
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

        // 6. Settings (UI Scale)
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
                items.push_back(text("Shortcuts: Ctrl + / - / 0").text_color(c_label).text_size(T.min_size()));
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

        // Ensure GPU metadata & viewport size show immediately instead of "Detecting..."
        if (state->renderer.initialized() && state->vp_width > 0 && state->ui_synced_first_frame) {
            state->ui_synced_first_frame = true;
        }
        root.child(std::move(handle));
        root.child(std::move(sidebar));
        return root;
    });
    state->trigger_ui_repaint = {};

#ifdef BAMBOVIZ_HAS_ROS2
    state->ros.shutdown();
#endif
    state->renderer.shutdown();
    return rc;
}
