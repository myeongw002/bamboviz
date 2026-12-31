#include <bamboo/bamboo.hpp>
#include <bamboo/gpu/ExternalDawnSurface.hpp>

#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/profiling/profiler.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/scene/point_cloud.hpp>

#include <dawn/webgpu_cpp.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>

using namespace bamboo;

namespace {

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
    uint32_t width = 1280;
    uint32_t height = 720;

    // Input state
    bool left_down = false;
    bool pan_down = false;
    float last_x = 0.0f;
    float last_y = 0.0f;

    // Live telemetry
    double last_frame_ms = 0.0;
    double last_fps = 0.0;
    double last_gpu_ms = -1.0;
    uint64_t rendered_frames = 0;
    std::string adapter_info = "initializing...";
    bool has_timestamps = false;
    std::chrono::steady_clock::time_point last_render_tp{};
    std::chrono::steady_clock::time_point start_tp{};
    std::chrono::steady_clock::time_point first_frame_tp{};
    bool first_frame_logged = false;

    // Automation / Benchmark flags
    uint64_t smoke_frames = 0;
    double bench_warmup_s = 0.0;
    double bench_duration_s = 0.0;
    bool bench_active = false;
    std::string bench_csv{};
    bool bench_warmup_done = false;
    bamboviz::Profiler profiler{};
    std::chrono::steady_clock::time_point bench_t0{};
    double last_upload_ms = 0.0;
    double last_encode_ms = 0.0;
    uint64_t last_upload_bytes = 0;
};

void regenerate_cloud(AppState& s) {
    s.cloud = bamboviz::SyntheticPointCloudGenerator::generate(s.point_count, s.layout, s.dist, 42u);
    s.cloud_dirty = true;
    s.surface->invalidate();
}

void write_bamboui_bench_csv(const std::string& path, const AppState& s, const bamboviz::FrameSummary& sum) {
    const bool exists = std::ifstream(path).good();
    std::ofstream out(path, std::ios::app);
    if (!exists) {
        out << "mode,point_count,layout,distribution,resolution,point_mode,point_size_px,"
               "samples,duration_s,avg_fps,avg_frame_ms,median_frame_ms,p95_frame_ms,p99_frame_ms,max_frame_ms,"
               "avg_encode_ms,avg_upload_ms,cpu_percent,ram_rss_mb,ram_pss_mb,gpu_util_percent,vram_used_mb,"
               "bytes_uploaded_per_frame,buffer_allocations,startup_to_first_frame_ms\n";
    }
    const double ttff_ms = std::chrono::duration<double, std::milli>(s.first_frame_tp - s.start_tp).count();
    out << "BamboUI_Integrated," << s.point_count << "," << bamboviz::to_string(s.layout) << ","
        << bamboviz::to_string(s.dist) << "," << s.width << "x" << s.height << ","
        << bamboviz::to_string(s.settings.point_mode) << "," << s.settings.point_size_px << ","
        << sum.sample_count << "," << sum.duration_s << "," << sum.avg_fps << ","
        << sum.avg_frame_ms << "," << sum.median_frame_ms << "," << sum.p95_frame_ms << ","
        << sum.p99_frame_ms << "," << sum.max_frame_ms << ","
        << sum.avg_encode_ms << "," << sum.avg_upload_ms << ","
        << sum.cpu_percent << "," << sum.ram_rss_mb << "," << sum.ram_pss_mb << ","
        << sum.gpu_util_percent << "," << sum.vram_used_mb << ","
        << sum.bytes_uploaded_per_frame << "," << sum.buffer_allocations << "," << ttff_ms << "\n";
}

} // namespace

int main(int argc, char** argv) {
    auto state = std::make_shared<AppState>();
    state->start_tp = std::chrono::steady_clock::now();

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--points" && i + 1 < argc) state->point_count = std::stoul(argv[++i]);
        else if (arg == "--width" && i + 1 < argc) state->width = std::stoul(argv[++i]);
        else if (arg == "--height" && i + 1 < argc) state->height = std::stoul(argv[++i]);
        else if (arg == "--smoke-frames" && i + 1 < argc) state->smoke_frames = std::stoull(argv[++i]);
        else if (arg == "--quad") state->settings.point_mode = bamboviz::PointRenderMode::InstancedQuad;
        else if (arg == "--point-size" && i + 1 < argc) state->settings.point_size_px = std::stof(argv[++i]);
        else if (arg == "--orbit") state->continuous_orbit = true;
        else if (arg == "--bench-warmup" && i + 1 < argc) state->bench_warmup_s = std::stod(argv[++i]);
        else if (arg == "--bench-duration" && i + 1 < argc) {
            state->bench_duration_s = std::stod(argv[++i]);
            state->bench_active = (state->bench_duration_s > 0.0);
        } else if (arg == "--bench-csv" && i + 1 < argc) state->bench_csv = argv[++i];
    }

    if (state->smoke_frames > 0 || state->bench_active) {
        state->continuous_orbit = true;
    }

    regenerate_cloud(*state);

    state->surface->set_with_depth(true);
    state->surface->set_animated(state->continuous_orbit || state->dynamic_update);
    state->surface->set_paint_hz((state->continuous_orbit || state->dynamic_update) ? 1000.0f : 0.0f);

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

            // Wrap non-owning handles from BamboUI's single embedded Dawn runtime.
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
                state->adapter_info = ctx.adapter_name + " (" + ctx.backend + ")";
                state->cloud_dirty = true;
            }

            if (state->cloud_dirty) {
                state->renderer.set_point_cloud(state->cloud, state->settings.buffer_strategy);
                state->cloud_dirty = false;
            }

            if (state->continuous_orbit) {
                state->camera.rotate(0.6f, 0.0f);
            }
            state->camera.set_viewport(ctx.width, ctx.height);

            bamboviz::FrameRenderStats fs{};
            const bool ok = state->renderer.render(enc, color_view, depth_view,
                                                   ctx.width, ctx.height,
                                                   state->camera, state->settings,
                                                   &fs, false);
            state->last_encode_ms = fs.encode_cpu_ms;
            state->last_upload_ms = fs.upload_cpu_ms;
            state->last_upload_bytes = fs.bytes_uploaded_pointcloud;
            ++state->rendered_frames;

            if (!state->first_frame_logged) {
                state->first_frame_logged = true;
                state->first_frame_tp = t_now;
                const double ttff =
                    std::chrono::duration<double, std::milli>(t_now - state->start_tp).count();
                std::printf("[bamboviz_app] First frame: %.2f ms | Adapter: %s | Depth: %s | TimestampQuery: %s | Points: %u\n",
                            ttff, state->adapter_info.c_str(),
                            ctx.depth_enabled ? "ON (Depth32Float)" : "OFF",
                            ctx.has_timestamp_query ? "YES" : "NO",
                            state->point_count);
                std::fflush(stdout);
            }

            if (state->bench_active) {
                if (state->rendered_frames == 1) {
                    state->bench_t0 = t_now;
                }
                const double elapsed = std::chrono::duration<double>(t_now - state->bench_t0).count();
                if (!state->bench_warmup_done && elapsed >= state->bench_warmup_s) {
                    state->bench_warmup_done = true;
                    state->bench_t0 = t_now;
                    state->profiler.start_window();
                } else if (state->bench_warmup_done && state->last_frame_ms > 0.0) {
                    state->profiler.record_frame(state->last_frame_ms, fs.encode_cpu_ms, fs.upload_cpu_ms,
                                                 -1.0, fs.bytes_uploaded_pointcloud, false);
                    if (elapsed >= state->bench_duration_s) {
                        const auto sum = state->profiler.finish_window(state->renderer.total_buffer_allocations(), true);
                        std::printf("[bamboviz_app bench] pts=%u samples=%zu fps=%.2f median=%.3fms p95=%.3fms p99=%.3fms cpu=%.1f%% rss=%.1fMiB vram=%.0fMiB\n",
                                    state->point_count, sum.sample_count, sum.avg_fps,
                                    sum.median_frame_ms, sum.p95_frame_ms, sum.p99_frame_ms,
                                    sum.cpu_percent, sum.ram_rss_mb, sum.vram_used_mb);
                        std::fflush(stdout);
                        if (!state->bench_csv.empty()) {
                            write_bamboui_bench_csv(state->bench_csv, *state, sum);
                        }
                        std::exit(0);
                    }
                }
            }

            if (state->smoke_frames > 0 && state->rendered_frames >= state->smoke_frames) {
                std::printf("[bamboviz_app smoke] Completed %llu frames (avg last fps=%.1f). Exiting cleanly.\n",
                            static_cast<unsigned long long>(state->rendered_frames), state->last_fps);
                std::fflush(stdout);
                std::exit(0);
            }
            return ok;
        });

    WindowOptions window;
    window.title = "bamboviz — BamboUI + WebGPU (Dawn/Vulkan) PoC";
    window.width = int(state->width);
    window.height = int(state->height);
    window.vsync = false;

    Theme theme = Theme::dark();
    const Color panel_bg = Color{24, 27, 34, 255};
    const Color btn_bg = Color{42, 48, 60, 255};
    const Color btn_active = Color{45, 118, 210, 255};
    const Color txt_main = Color{230, 234, 240, 255};
    const Color txt_dim = Color{150, 160, 175, 255};

    auto make_btn = [btn_bg, btn_active, txt_main](const std::string& label, bool active,
                                                   std::function<void()> on_click_fn) {
        return div()
            .p_2()
            .rounded(6)
            .bg(active ? btn_active : btn_bg)
            .on_click(std::move(on_click_fn))
            .child(text(label).text_color(txt_main).text_size(12));
    };

    const int rc = App::run(window, theme, [state, panel_bg, txt_main, txt_dim, make_btn](Ui& ui) -> Element {
        char stats_buf[160];
        std::snprintf(stats_buf, sizeof(stats_buf),
                      "FPS: %.1f  |  Frame: %.2f ms  |  Encode: %.2f ms  |  Points: %u  |  %s",
                      state->last_fps, state->last_frame_ms, state->last_encode_ms,
                      state->point_count, state->adapter_info.c_str());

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
            .on_pointer_up([state](float, float) {
                state->left_down = false;
            })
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

        auto sidebar = div()
            .w(px(240.0f))
            .h(pct(100.0f))
            .bg(panel_bg)
            .p_3()
            .flex_col()
            .gap_3()
            .child(text("bamboviz PoC").text_color(txt_main).text_size(16))
            .child(text("WebGPU (Dawn / Vulkan)").text_color(txt_dim).text_size(11))
            .child(text(stats_buf).text_color(txt_dim).text_size(11))
            .child(make_btn("Reset Camera", false, [state, &ui]() {
                state->camera.reset();
                state->surface->invalidate();
                ui.request_repaint();
            }))
            .child(make_btn(
                state->settings.point_mode == bamboviz::PointRenderMode::PointList
                    ? "Mode: PointList (1px)" : "Mode: Instanced Quad",
                state->settings.point_mode == bamboviz::PointRenderMode::InstancedQuad,
                [state, &ui]() {
                    state->settings.point_mode =
                        (state->settings.point_mode == bamboviz::PointRenderMode::PointList)
                            ? bamboviz::PointRenderMode::InstancedQuad
                            : bamboviz::PointRenderMode::PointList;
                    state->surface->invalidate();
                    ui.request_repaint();
                }))
            .child(make_btn(state->settings.show_grid ? "Grid: ON" : "Grid: OFF",
                            state->settings.show_grid,
                            [state, &ui]() {
                                state->settings.show_grid = !state->settings.show_grid;
                                state->surface->invalidate();
                                ui.request_repaint();
                            }))
            .child(make_btn(state->settings.show_axes ? "Axes: ON" : "Axes: OFF",
                            state->settings.show_axes,
                            [state, &ui]() {
                                state->settings.show_axes = !state->settings.show_axes;
                                state->surface->invalidate();
                                ui.request_repaint();
                            }))
            .child(make_btn(state->continuous_orbit ? "Orbit Anim: ON" : "Orbit Anim: OFF (Idle)",
                            state->continuous_orbit,
                            [state, &ui]() {
                                state->continuous_orbit = !state->continuous_orbit;
                                state->surface->set_animated(state->continuous_orbit);
                                state->surface->set_paint_hz(state->continuous_orbit ? 1000.0f : 0.0f);
                                state->surface->invalidate();
                                ui.request_repaint();
                            }))
            .child(make_btn("Points: 100k", state->point_count == 100'000, [state, &ui]() {
                state->point_count = 100'000;
                regenerate_cloud(*state);
                ui.request_repaint();
            }))
            .child(make_btn("Points: 1M", state->point_count == 1'000'000, [state, &ui]() {
                state->point_count = 1'000'000;
                regenerate_cloud(*state);
                ui.request_repaint();
            }))
            .child(make_btn("Points: 5M", state->point_count == 5'000'000, [state, &ui]() {
                state->point_count = 5'000'000;
                regenerate_cloud(*state);
                ui.request_repaint();
            }));

        return div()
            .flex()
            .flex_row()
            .size_full()
            .child(viewport)
            .child(sidebar);
    });

    state->renderer.shutdown();
    return rc;
}
