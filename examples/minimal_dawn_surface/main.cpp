// Standalone ExternalDawnSurface Example (ZERO ROS2, ZERO Eigen, ZERO bamboviz deps).
// Demonstrates sharing BamboUI's active WGPUDevice / WGPUQueue / WGPUCommandEncoder
// to render a depth-tested 3D rotating cube with interactive orbit camera & resize handling.

#include <bamboo/bamboo.hpp>
#include <bamboo/gpu/ExternalDawnSurface.hpp>
#include <dawn/webgpu_cpp.h>

#include "cube_shader.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

using namespace bamboo;

namespace {

using M4 = std::array<float, 16>; // column-major

M4 mul(const M4& a, const M4& b) {
    M4 o{};
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            o[c * 4 + r] =
                a[0 * 4 + r] * b[c * 4 + 0] +
                a[1 * 4 + r] * b[c * 4 + 1] +
                a[2 * 4 + r] * b[c * 4 + 2] +
                a[3 * 4 + r] * b[c * 4 + 3];
        }
    }
    return o;
}

M4 perspective_wgpu(float fovy_rad, float aspect, float znear, float zfar) {
    const float f = 1.0f / std::tan(fovy_rad * 0.5f);
    M4 m{};
    m[0] = f / std::max(0.01f, aspect);
    m[5] = f;
    m[10] = zfar / (znear - zfar);
    m[11] = -1.0f;
    m[14] = (zfar * znear) / (znear - zfar);
    return m;
}

M4 look_at(const std::array<float, 3>& eye, const std::array<float, 3>& target,
             const std::array<float, 3>& up) {
    auto sub = [](auto a, auto b) { return std::array<float, 3>{a[0] - b[0], a[1] - b[1], a[2] - b[2]}; };
    auto dot = [](auto a, auto b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    auto cross = [](auto a, auto b) {
        return std::array<float, 3>{
            a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0],
        };
    };
    auto norm = [&](auto v) {
        const float l = std::sqrt(dot(v, v));
        return l > 1e-6f ? std::array<float, 3>{v[0] / l, v[1] / l, v[2] / l} : std::array<float, 3>{0, 0, 1};
    };
    const auto f = norm(sub(target, eye));
    const auto s = norm(cross(f, up));
    const auto u = cross(s, f);
    M4 m{};
    m[0] = s[0]; m[4] = s[1]; m[8]  = s[2]; m[12] = -dot(s, eye);
    m[1] = u[0]; m[5] = u[1]; m[9]  = u[2]; m[13] = -dot(u, eye);
    m[2] = -f[0]; m[6] = -f[1]; m[10] = -f[2]; m[14] = dot(f, eye);
    m[15] = 1.0f;
    return m;
}

M4 rotate_y(float a) {
    M4 m{};
    m[0] = std::cos(a);  m[8]  = std::sin(a);
    m[5] = 1.0f;
    m[2] = -std::sin(a); m[10] = std::cos(a);
    m[15] = 1.0f;
    return m;
}

struct Vertex {
    float x, y, z;
    float r, g, b;
};

// Unit cube centered at origin with distinct per-face colors (36 vertices, CCW).
constexpr Vertex kCubeVerts[] = {
    // +Z (blue)
    {-1,-1, 1, 0.25f,0.58f,0.98f}, { 1,-1, 1, 0.25f,0.58f,0.98f}, { 1, 1, 1, 0.45f,0.78f,1.00f},
    {-1,-1, 1, 0.25f,0.58f,0.98f}, { 1, 1, 1, 0.45f,0.78f,1.00f}, {-1, 1, 1, 0.25f,0.58f,0.98f},
    // -Z (orange)
    { 1,-1,-1, 0.96f,0.52f,0.18f}, {-1,-1,-1, 0.96f,0.52f,0.18f}, {-1, 1,-1, 1.00f,0.70f,0.35f},
    { 1,-1,-1, 0.96f,0.52f,0.18f}, {-1, 1,-1, 1.00f,0.70f,0.35f}, { 1, 1,-1, 0.96f,0.52f,0.18f},
    // +X (green)
    { 1,-1, 1, 0.22f,0.82f,0.48f}, { 1,-1,-1, 0.22f,0.82f,0.48f}, { 1, 1,-1, 0.44f,0.94f,0.64f},
    { 1,-1, 1, 0.22f,0.82f,0.48f}, { 1, 1,-1, 0.44f,0.94f,0.64f}, { 1, 1, 1, 0.22f,0.82f,0.48f},
    // -X (red)
    {-1,-1,-1, 0.92f,0.32f,0.36f}, {-1,-1, 1, 0.92f,0.32f,0.36f}, {-1, 1, 1, 1.00f,0.52f,0.54f},
    {-1,-1,-1, 0.92f,0.32f,0.36f}, {-1, 1, 1, 1.00f,0.52f,0.54f}, {-1, 1,-1, 0.92f,0.32f,0.36f},
    // +Y (yellow)
    {-1, 1, 1, 0.95f,0.84f,0.28f}, { 1, 1, 1, 0.95f,0.84f,0.28f}, { 1, 1,-1, 1.00f,0.92f,0.50f},
    {-1, 1, 1, 0.95f,0.84f,0.28f}, { 1, 1,-1, 1.00f,0.92f,0.50f}, {-1, 1,-1, 0.95f,0.84f,0.28f},
    // -Y (purple)
    {-1,-1,-1, 0.64f,0.40f,0.92f}, { 1,-1,-1, 0.64f,0.40f,0.92f}, { 1,-1, 1, 0.78f,0.58f,1.00f},
    {-1,-1,-1, 0.64f,0.40f,0.92f}, { 1,-1, 1, 0.78f,0.58f,1.00f}, {-1,-1, 1, 0.64f,0.40f,0.92f},
};

struct CubeRenderer {
    bool ready = false;
    wgpu::Device device{};
    wgpu::Queue queue{};
    wgpu::RenderPipeline pipeline{};
    wgpu::Buffer vbo{};
    wgpu::Buffer ubo{};
    wgpu::BindGroup bg{};

    bool init(const wgpu::Device& dev, const wgpu::Queue& q, std::string* err) {
        device = dev;
        queue = q;

        wgpu::ShaderSourceWGSL wgsl{};
        wgsl.code = kCubeWGSL;
        wgpu::ShaderModuleDescriptor smd{};
        smd.nextInChain = &wgsl;
        wgpu::ShaderModule sm = device.CreateShaderModule(&smd);
        if (!sm) { if (err) *err = "Shader compilation failed"; return false; }

        wgpu::BindGroupLayoutEntry bgl_entry{};
        bgl_entry.binding = 0;
        bgl_entry.visibility = wgpu::ShaderStage::Vertex;
        bgl_entry.buffer.type = wgpu::BufferBindingType::Uniform;
        bgl_entry.buffer.minBindingSize = sizeof(M4);

        wgpu::BindGroupLayoutDescriptor bgld{};
        bgld.entryCount = 1;
        bgld.entries = &bgl_entry;
        wgpu::BindGroupLayout bgl = device.CreateBindGroupLayout(&bgld);

        wgpu::PipelineLayoutDescriptor pld{};
        pld.bindGroupLayoutCount = 1;
        pld.bindGroupLayouts = &bgl;
        wgpu::PipelineLayout pl = device.CreatePipelineLayout(&pld);

        wgpu::VertexAttribute attrs[2]{};
        attrs[0].format = wgpu::VertexFormat::Float32x3;
        attrs[0].offset = 0;
        attrs[0].shaderLocation = 0;
        attrs[1].format = wgpu::VertexFormat::Float32x3;
        attrs[1].offset = sizeof(float) * 3;
        attrs[1].shaderLocation = 1;

        wgpu::VertexBufferLayout vbl{};
        vbl.arrayStride = sizeof(Vertex);
        vbl.attributeCount = 2;
        vbl.attributes = attrs;

        wgpu::ColorTargetState target{};
        target.format = wgpu::TextureFormat::RGBA8Unorm;

        wgpu::FragmentState fs{};
        fs.module = sm;
        fs.entryPoint = "fs_main";
        fs.targetCount = 1;
        fs.targets = &target;

        wgpu::DepthStencilState ds{};
        ds.format = wgpu::TextureFormat::Depth32Float;
        ds.depthWriteEnabled = wgpu::OptionalBool::True;
        ds.depthCompare = wgpu::CompareFunction::Less;

        wgpu::RenderPipelineDescriptor rpd{};
        rpd.label = "minimal cube pipeline";
        rpd.layout = pl;
        rpd.vertex.module = sm;
        rpd.vertex.entryPoint = "vs_main";
        rpd.vertex.bufferCount = 1;
        rpd.vertex.buffers = &vbl;
        rpd.fragment = &fs;
        rpd.depthStencil = &ds;
        rpd.primitive.topology = wgpu::PrimitiveTopology::TriangleList;
        rpd.primitive.cullMode = wgpu::CullMode::Back;
        rpd.primitive.frontFace = wgpu::FrontFace::CCW;
        rpd.multisample.count = 1;
        pipeline = device.CreateRenderPipeline(&rpd);
        if (!pipeline) { if (err) *err = "Pipeline creation failed"; return false; }

        wgpu::BufferDescriptor vbd{};
        vbd.size = sizeof(kCubeVerts);
        vbd.usage = wgpu::BufferUsage::Vertex | wgpu::BufferUsage::CopyDst;
        vbo = device.CreateBuffer(&vbd);
        queue.WriteBuffer(vbo, 0, kCubeVerts, sizeof(kCubeVerts));

        wgpu::BufferDescriptor ubd{};
        ubd.size = sizeof(M4);
        ubd.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
        ubo = device.CreateBuffer(&ubd);

        wgpu::BindGroupEntry bge{};
        bge.binding = 0;
        bge.buffer = ubo;
        bge.size = sizeof(M4);
        wgpu::BindGroupDescriptor bgd{};
        bgd.layout = bgl;
        bgd.entryCount = 1;
        bgd.entries = &bge;
        bg = device.CreateBindGroup(&bgd);

        ready = true;
        return true;
    }

    void shutdown() {
        bg = nullptr;
        ubo = nullptr;
        vbo = nullptr;
        pipeline = nullptr;
        queue = nullptr;
        device = nullptr;
        ready = false;
    }
};

struct CubeAppState {
    std::shared_ptr<gpu::ExternalDawnSurface> surface = std::make_shared<gpu::ExternalDawnSurface>();
    CubeRenderer renderer{};
    bool animate = true;
    float cube_angle = 0.4f;
    float cam_yaw = 0.65f;
    float cam_pitch = 0.45f;
    float cam_dist = 4.5f;
    bool dragging = false;
    float last_x = 0.0f;
    float last_y = 0.0f;
    std::string adapter = "Detecting...";
    std::string backend = "Vulkan";
    uint32_t vp_w = 0;
    uint32_t vp_h = 0;
    double fps = 0.0;
    uint64_t frames = 0;
    uint64_t smoke_frames = 0;
    double last_ui_s = 0.0;
    bool synced_first = false;
    std::function<void()> trigger_ui_repaint{};
    std::chrono::steady_clock::time_point last_tp{};
};

} // namespace

int main(int argc, char** argv) {
    auto s = std::make_shared<CubeAppState>();
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--smoke-frames" && i + 1 < argc) s->smoke_frames = std::stoull(argv[++i]);
    }

    s->surface->set_with_depth(true);
    s->surface->set_animated(s->animate);
    s->surface->set_paint_hz(60.0f);
    s->surface->set_shutdown_callback([s]() { s->renderer.shutdown(); });

    s->surface->set_record_callback([s](const gpu::ExternalDawnContext& ctx, std::string* err) -> bool {
        const auto now = std::chrono::steady_clock::now();
        if (s->frames > 0) {
            const double dt_ms = std::chrono::duration<double, std::milli>(now - s->last_tp).count();
            if (dt_ms > 0.01) s->fps = 1000.0 / dt_ms;
        }
        s->last_tp = now;
        s->vp_w = ctx.width;
        s->vp_h = ctx.height;

        wgpu::Device dev(static_cast<WGPUDevice>(ctx.device));
        wgpu::Queue q(static_cast<WGPUQueue>(ctx.queue));
        wgpu::CommandEncoder enc(static_cast<WGPUCommandEncoder>(ctx.command_encoder));
        wgpu::TextureView color_view(static_cast<WGPUTextureView>(ctx.color_view));
        wgpu::TextureView depth_view(static_cast<WGPUTextureView>(ctx.depth_view));

        if (!s->renderer.ready) {
            if (!s->renderer.init(dev, q, err)) return false;
            s->adapter = ctx.adapter_name.empty() ? "Unknown GPU" : ctx.adapter_name;
            s->backend = ctx.backend.empty() ? "WebGPU" : ctx.backend;
            std::printf("[minimal_dawn_surface] Adapter: %s (%s) | Depth: %s | Viewport: %ux%u\n",
                        s->adapter.c_str(), s->backend.c_str(),
                        ctx.depth_enabled ? "ON" : "OFF", ctx.width, ctx.height);
            std::fflush(stdout);
        }

        if (s->animate) s->cube_angle += 0.02f;
        const float cp = std::cos(s->cam_pitch);
        const std::array<float, 3> eye{
            s->cam_dist * cp * std::sin(s->cam_yaw),
            s->cam_dist * std::sin(s->cam_pitch),
            s->cam_dist * cp * std::cos(s->cam_yaw),
        };
        const float aspect = float(std::max(1u, ctx.width)) / float(std::max(1u, ctx.height));
        const M4 mvp = mul(perspective_wgpu(0.85f, aspect, 0.1f, 50.0f),
                             mul(look_at(eye, {0, 0, 0}, {0, 1, 0}), rotate_y(s->cube_angle)));
        q.WriteBuffer(s->renderer.ubo, 0, &mvp, sizeof(mvp));

        wgpu::RenderPassColorAttachment color{};
        color.view = color_view;
        color.loadOp = wgpu::LoadOp::Clear;
        color.storeOp = wgpu::StoreOp::Store;
        color.clearValue = {0.075, 0.086, 0.11, 1.0};

        wgpu::RenderPassDepthStencilAttachment depth{};
        depth.view = depth_view;
        depth.depthClearValue = 1.0f;
        depth.depthLoadOp = wgpu::LoadOp::Clear;
        depth.depthStoreOp = wgpu::StoreOp::Store;

        wgpu::RenderPassDescriptor rpd{};
        rpd.colorAttachmentCount = 1;
        rpd.colorAttachments = &color;
        rpd.depthStencilAttachment = ctx.depth_enabled ? &depth : nullptr;

        wgpu::RenderPassEncoder pass = enc.BeginRenderPass(&rpd);
        pass.SetPipeline(s->renderer.pipeline);
        pass.SetBindGroup(0, s->renderer.bg);
        pass.SetVertexBuffer(0, s->renderer.vbo);
        pass.Draw(36);
        pass.End();

        ++s->frames;
        if (!s->synced_first && s->trigger_ui_repaint) {
            s->synced_first = true;
            s->trigger_ui_repaint();
        } else if (s->animate && (ctx.now_seconds - s->last_ui_s) >= 0.25 && s->trigger_ui_repaint) {
            s->last_ui_s = ctx.now_seconds;
            s->trigger_ui_repaint();
        }
        if (s->smoke_frames > 0 && s->frames >= s->smoke_frames) {
            std::printf("[minimal_dawn_surface] Smoke test passed (%llu frames, vp=%ux%u, fps=%.1f)\n",
                        static_cast<unsigned long long>(s->frames), s->vp_w, s->vp_h, s->fps);
            std::fflush(stdout);
            std::_Exit(0);
        }
        return true;
    });

    WindowOptions win;
    win.title = "ExternalDawnSurface — Minimal Cube Example";
    win.width = 1120;
    win.height = 680;
    win.scale_to_monitor = false;

    return App::run(win, Theme::dark(), [s](Ui& ui) -> Element {
        s->trigger_ui_repaint = [&ui]() { ui.request_repaint(); };
        auto btn = [&](const std::string& label, bool active, std::function<void()> fn) {
            return div().px(12.0f).py(8.0f).rounded(6.0f)
                .bg(active ? Color{42, 118, 224, 255} : Color{48, 54, 66, 255})
                .border(1.0f, Color{72, 82, 100, 255})
                .on_click(std::move(fn))
                .child(text(label).text_color(Color{240, 244, 250, 255}).text_size(14.0f));
        };

        auto viewport = div()
            .key("cube-viewport")
            .focusable(true)
            .grow(1.0f)
            .size_full()
            .custom_paint(s->surface)
            .on_pointer_down([s](float x, float y) { s->dragging = true; s->last_x = x; s->last_y = y; })
            .on_pointer_up([s](float, float) { s->dragging = false; })
            .on_pointer_move([s, &ui](float x, float y) {
                if (!s->dragging) return;
                s->cam_yaw -= (x - s->last_x) * 0.008f;
                s->cam_pitch = std::clamp(s->cam_pitch + (y - s->last_y) * 0.008f, -1.4f, 1.4f);
                s->last_x = x; s->last_y = y;
                s->surface->invalidate();
                ui.request_paint();
            })
            .on_wheel([s, &ui](float, float dy) {
                s->cam_dist = std::clamp(s->cam_dist - dy * 0.35f, 2.0f, 15.0f);
                s->surface->invalidate();
                ui.request_paint();
                return true;
            });

        char fps_buf[32], vp_buf[32];
        std::snprintf(fps_buf, sizeof(fps_buf), "FPS: %.1f", s->fps);
        std::snprintf(vp_buf, sizeof(vp_buf), "Viewport: %ux%u", s->vp_w, s->vp_h);

        Element panel = div()
            .w(px(330.0f)).h(pct(100.0f)).p(16.0f)
            .bg(Color{22, 26, 33, 255}).border(1.0f, Color{58, 66, 82, 255})
            .flex_col().gap(10.0f)
            .child(text("ExternalDawnSurface").text_color(Color{240, 244, 250, 255}).text_size(20.0f))
            .child(text("Shared WGPUDevice / Queue / Encoder").text_color(Color{160, 174, 196, 255}).text_size(13.0f))
            .child(text("GPU: " + s->adapter).text_color(Color{220, 228, 240, 255}).text_size(13.0f))
            .child(text("Backend: " + s->backend + " (Depth32Float)").text_color(Color{186, 196, 212, 255}).text_size(13.0f))
            .child(text(vp_buf).text_color(Color{186, 196, 212, 255}).text_size(13.0f))
            .child(text(fps_buf).text_color(Color{98, 174, 255, 255}).text_size(14.0f))
            .child(div().flex().flex_row().gap(8.0f)
                .child(btn(s->animate ? "Pause" : "Animate", s->animate, [s, &ui]() {
                    s->animate = !s->animate;
                    s->surface->set_animated(s->animate);
                    s->surface->set_paint_hz(s->animate ? 60.0f : 0.0f);
                    ui.request_repaint();
                }))
                .child(btn("Reset Camera", false, [s, &ui]() {
                    s->cam_yaw = 0.65f; s->cam_pitch = 0.45f; s->cam_dist = 4.5f;
                    s->surface->invalidate();
                    ui.request_repaint();
                })))
            .child(text("Drag: Orbit  |  Wheel: Zoom").text_color(Color{150, 162, 180, 255}).text_size(12.0f));

        return div().flex().flex_row().size_full().bg(Color{19, 22, 28, 255})
            .child(std::move(viewport))
            .child(std::move(panel));
    });
}
