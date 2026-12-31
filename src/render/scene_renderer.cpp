#include <bamboviz/render/scene_renderer.hpp>

#include "bamboviz_shaders.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace bamboviz {

const char* to_string(PointRenderMode mode) {
    switch (mode) {
        case PointRenderMode::PointList: return "PointList";
        case PointRenderMode::InstancedQuad: return "InstancedQuad";
    }
    return "Unknown";
}

const char* to_string(ColorMode mode) {
    switch (mode) {
        case ColorMode::Flat: return "Flat";
        case ColorMode::HeightZ: return "HeightZ";
        case ColorMode::Distance: return "Distance";
        case ColorMode::Intensity: return "Intensity";
        case ColorMode::Reflectivity: return "Reflectivity";
        case ColorMode::RGB: return "RGB";
        case ColorMode::Ring: return "Ring";
    }
    return "Unknown";
}

const char* to_string(Colormap cm) {
    switch (cm) {
        case Colormap::Turbo: return "Turbo";
        case Colormap::Viridis: return "Viridis";
        case Colormap::Grayscale: return "Grayscale";
        case Colormap::Rainbow: return "Rainbow";
    }
    return "Unknown";
}

namespace {

struct LinesUniforms {
    float view_proj[16];
    float model[16];
};
static_assert(sizeof(LinesUniforms) == 128);

struct PointUniforms {
    float view_proj[16];
    float model[16];
    float viewport_size[2];
    float point_size_px;
    uint32_t point_count;
    uint32_t stride_words;
    uint32_t x_word;
    uint32_t y_word;
    uint32_t z_word;
    uint32_t color_word;
    uint32_t color_mode;
    uint32_t colormap;
    uint32_t flags;
    float min_val;
    float max_val;
    float min_range_sq;
    float max_range_sq;
    float flat_color[4];
    uint32_t color_byte_off;
    uint32_t pad0;
    uint32_t pad1;
    uint32_t pad2;
};
static_assert(sizeof(PointUniforms) == 224);

struct FilterParams {
    uint32_t point_count;
    uint32_t stride_words;
    float max_radius_sq;
    uint32_t pad;
};
static_assert(sizeof(FilterParams) == 16);

wgpu::ShaderModule make_wgsl(wgpu::Device device, const char* code, const char* label) {
    wgpu::ShaderSourceWGSL wgsl{};
    wgsl.code = code;
    wgpu::ShaderModuleDescriptor desc{};
    desc.nextInChain = &wgsl;
    desc.label = label;
    return device.CreateShaderModule(&desc);
}

GpuPointLayoutDesc synthetic_to_layout(const SyntheticCloud& cloud) {
    GpuPointLayoutDesc d{};
    d.point_count = cloud.point_count;
    d.stride_bytes = cloud.stride_bytes;
    d.x_byte_offset = 0;
    d.y_byte_offset = 4;
    d.z_byte_offset = 8;
    d.min_z = cloud.min_z;
    d.max_z = cloud.max_z;
    d.max_dist = 40.0f;
    if (cloud.layout == PointLayout::XYZI) {
        d.intensity = {true, 12, ScalarFieldType::Float32, 0.0f, 1.0f};
    } else if (cloud.layout == PointLayout::XYZRGB) {
        d.rgb = {true, 12, ScalarFieldType::Uint32, 0.0f, 1.0f};
    } else if (cloud.layout == PointLayout::Padded32B) {
        d.intensity = {true, 16, ScalarFieldType::Float32, 0.0f, 1.0f};
    }
    return d;
}

} // namespace

SceneRenderer::~SceneRenderer() {
    shutdown();
}

bool SceneRenderer::init(wgpu::Instance instance,
                         wgpu::Device device,
                         wgpu::Queue queue,
                         wgpu::TextureFormat color_format,
                         wgpu::TextureFormat depth_format,
                         std::string* error) {
    shutdown();
    if (!device || !queue) {
        if (error) *error = "SceneRenderer::init: null device or queue";
        return false;
    }

    instance_ = instance;
    device_ = device;
    queue_ = queue;
    color_format_ = color_format;
    depth_format_ = depth_format;
    validation_error_count_ = 0;

    if (!create_pipelines(error)) {
        shutdown();
        return false;
    }

    pc_buffer_.init(instance_, device_, queue_, BufferStrategy::PersistentWriteBuffer);
    gpu_timer_.init(instance_, device_, 2);

    const auto grid = SyntheticPointCloudGenerator::build_grid_and_axes(20.0f, 1.0f, 3.0f);
    grid_vertex_count_ = uint32_t(grid.size());
    wgpu::BufferDescriptor gbd{};
    gbd.label = "bamboviz grid+axes";
    gbd.size = grid.size() * sizeof(LineVertex);
    gbd.usage = wgpu::BufferUsage::Vertex | wgpu::BufferUsage::CopyDst;
    grid_vertex_buf_ = device_.CreateBuffer(&gbd);
    queue_.WriteBuffer(grid_vertex_buf_, 0, grid.data(), gbd.size);

    initialized_ = true;
    return true;
}

void SceneRenderer::shutdown() {
    gpu_timer_.shutdown();
    pc_buffer_.shutdown();
    filter_bgl_ = nullptr;
    filter_pipeline_ = nullptr;
    filter_shader_ = nullptr;
    pc_bg_ = nullptr;
    pc_uniform_buf_ = nullptr;
    pc_quad_pipeline_ = nullptr;
    pc_pointlist_pipeline_ = nullptr;
    pc_bgl_ = nullptr;
    pc_quad_shader_ = nullptr;
    pc_pointlist_shader_ = nullptr;
    grid_vertex_buf_ = nullptr;
    lines_bg_ = nullptr;
    lines_uniform_buf_ = nullptr;
    lines_pipeline_ = nullptr;
    lines_bgl_ = nullptr;
    lines_shader_ = nullptr;
    queue_ = nullptr;
    device_ = nullptr;
    instance_ = nullptr;
    initialized_ = false;
    pc_bg_generation_ = 0;
    active_state_ = ActiveCloudState{};
}

bool SceneRenderer::create_pipelines(std::string* error) {
    lines_shader_ = make_wgsl(device_, shaders::kLinesWGSL, "bamboviz lines");
    if (!lines_shader_) {
        if (error) *error = "Failed to compile lines.wgsl";
        return false;
    }

    wgpu::BindGroupLayoutEntry l_entry{};
    l_entry.binding = 0;
    l_entry.visibility = wgpu::ShaderStage::Vertex;
    l_entry.buffer.type = wgpu::BufferBindingType::Uniform;
    l_entry.buffer.minBindingSize = sizeof(LinesUniforms);

    wgpu::BindGroupLayoutDescriptor l_bgl_desc{};
    l_bgl_desc.entryCount = 1;
    l_bgl_desc.entries = &l_entry;
    lines_bgl_ = device_.CreateBindGroupLayout(&l_bgl_desc);

    wgpu::PipelineLayoutDescriptor l_pl_desc{};
    l_pl_desc.bindGroupLayoutCount = 1;
    l_pl_desc.bindGroupLayouts = &lines_bgl_;
    wgpu::PipelineLayout lines_pl = device_.CreatePipelineLayout(&l_pl_desc);

    wgpu::VertexAttribute l_attrs[2]{};
    l_attrs[0].shaderLocation = 0;
    l_attrs[0].format = wgpu::VertexFormat::Float32x3;
    l_attrs[0].offset = 0;
    l_attrs[1].shaderLocation = 1;
    l_attrs[1].format = wgpu::VertexFormat::Float32x4;
    l_attrs[1].offset = 12;

    wgpu::VertexBufferLayout l_vbl{};
    l_vbl.arrayStride = sizeof(LineVertex);
    l_vbl.stepMode = wgpu::VertexStepMode::Vertex;
    l_vbl.attributeCount = 2;
    l_vbl.attributes = l_attrs;

    wgpu::BlendState alpha_blend{};
    alpha_blend.color.operation = wgpu::BlendOperation::Add;
    alpha_blend.color.srcFactor = wgpu::BlendFactor::SrcAlpha;
    alpha_blend.color.dstFactor = wgpu::BlendFactor::OneMinusSrcAlpha;
    alpha_blend.alpha.operation = wgpu::BlendOperation::Add;
    alpha_blend.alpha.srcFactor = wgpu::BlendFactor::One;
    alpha_blend.alpha.dstFactor = wgpu::BlendFactor::OneMinusSrcAlpha;

    wgpu::ColorTargetState color_target{};
    color_target.format = color_format_;
    color_target.writeMask = wgpu::ColorWriteMask::All;

    wgpu::ColorTargetState pc_color_target{};
    pc_color_target.format = color_format_;
    pc_color_target.blend = &alpha_blend;
    pc_color_target.writeMask = wgpu::ColorWriteMask::All;

    wgpu::DepthStencilState depth_state{};
    depth_state.format = depth_format_;
    depth_state.depthWriteEnabled = wgpu::OptionalBool::True;
    depth_state.depthCompare = wgpu::CompareFunction::Less;

    wgpu::FragmentState l_fs{};
    l_fs.module = lines_shader_;
    l_fs.entryPoint = "fs_main";
    l_fs.targetCount = 1;
    l_fs.targets = &color_target;

    wgpu::RenderPipelineDescriptor l_pd{};
    l_pd.label = "bamboviz lines pipeline";
    l_pd.layout = lines_pl;
    l_pd.vertex.module = lines_shader_;
    l_pd.vertex.entryPoint = "vs_main";
    l_pd.vertex.bufferCount = 1;
    l_pd.vertex.buffers = &l_vbl;
    l_pd.fragment = &l_fs;
    l_pd.depthStencil = &depth_state;
    l_pd.primitive.topology = wgpu::PrimitiveTopology::LineList;
    l_pd.primitive.cullMode = wgpu::CullMode::None;
    l_pd.multisample.count = 1;
    lines_pipeline_ = device_.CreateRenderPipeline(&l_pd);
    if (!lines_pipeline_) {
        if (error) *error = "Failed to create lines pipeline";
        return false;
    }

    wgpu::BufferDescriptor lu_desc{};
    lu_desc.label = "bamboviz lines uniform";
    lu_desc.size = sizeof(LinesUniforms);
    lu_desc.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
    lines_uniform_buf_ = device_.CreateBuffer(&lu_desc);

    wgpu::BindGroupEntry lbg_entry{};
    lbg_entry.binding = 0;
    lbg_entry.buffer = lines_uniform_buf_;
    lbg_entry.size = sizeof(LinesUniforms);
    wgpu::BindGroupDescriptor lbg_desc{};
    lbg_desc.layout = lines_bgl_;
    lbg_desc.entryCount = 1;
    lbg_desc.entries = &lbg_entry;
    lines_bg_ = device_.CreateBindGroup(&lbg_desc);

    pc_pointlist_shader_ = make_wgsl(device_, shaders::kPointCloudPointListWGSL, "bamboviz pc pointlist");
    pc_quad_shader_ = make_wgsl(device_, shaders::kPointCloudQuadWGSL, "bamboviz pc quad");
    if (!pc_pointlist_shader_ || !pc_quad_shader_) {
        if (error) *error = "Failed to compile pointcloud WGSL shaders";
        return false;
    }

    wgpu::BindGroupLayoutEntry pc_entries[2]{};
    pc_entries[0].binding = 0;
    pc_entries[0].visibility = wgpu::ShaderStage::Vertex;
    pc_entries[0].buffer.type = wgpu::BufferBindingType::Uniform;
    pc_entries[0].buffer.minBindingSize = sizeof(PointUniforms);
    pc_entries[1].binding = 1;
    pc_entries[1].visibility = wgpu::ShaderStage::Vertex;
    pc_entries[1].buffer.type = wgpu::BufferBindingType::ReadOnlyStorage;

    wgpu::BindGroupLayoutDescriptor pc_bgl_desc{};
    pc_bgl_desc.entryCount = 2;
    pc_bgl_desc.entries = pc_entries;
    pc_bgl_ = device_.CreateBindGroupLayout(&pc_bgl_desc);

    wgpu::PipelineLayoutDescriptor pc_pl_desc{};
    pc_pl_desc.bindGroupLayoutCount = 1;
    pc_pl_desc.bindGroupLayouts = &pc_bgl_;
    wgpu::PipelineLayout pc_pl = device_.CreatePipelineLayout(&pc_pl_desc);

    wgpu::FragmentState pl_fs{};
    pl_fs.module = pc_pointlist_shader_;
    pl_fs.entryPoint = "fs_main";
    pl_fs.targetCount = 1;
    pl_fs.targets = &pc_color_target;

    wgpu::RenderPipelineDescriptor pl_pd{};
    pl_pd.label = "bamboviz pc pointlist pipeline";
    pl_pd.layout = pc_pl;
    pl_pd.vertex.module = pc_pointlist_shader_;
    pl_pd.vertex.entryPoint = "vs_main";
    pl_pd.fragment = &pl_fs;
    pl_pd.depthStencil = &depth_state;
    pl_pd.primitive.topology = wgpu::PrimitiveTopology::PointList;
    pl_pd.primitive.cullMode = wgpu::CullMode::None;
    pl_pd.multisample.count = 1;
    pc_pointlist_pipeline_ = device_.CreateRenderPipeline(&pl_pd);

    wgpu::FragmentState q_fs{};
    q_fs.module = pc_quad_shader_;
    q_fs.entryPoint = "fs_main";
    q_fs.targetCount = 1;
    q_fs.targets = &pc_color_target;

    wgpu::RenderPipelineDescriptor q_pd{};
    q_pd.label = "bamboviz pc quad pipeline";
    q_pd.layout = pc_pl;
    q_pd.vertex.module = pc_quad_shader_;
    q_pd.vertex.entryPoint = "vs_main";
    q_pd.fragment = &q_fs;
    q_pd.depthStencil = &depth_state;
    q_pd.primitive.topology = wgpu::PrimitiveTopology::TriangleList;
    q_pd.primitive.cullMode = wgpu::CullMode::None;
    q_pd.multisample.count = 1;
    pc_quad_pipeline_ = device_.CreateRenderPipeline(&q_pd);

    if (!pc_pointlist_pipeline_ || !pc_quad_pipeline_) {
        if (error) *error = "Failed to create pointcloud pipelines";
        return false;
    }

    wgpu::BufferDescriptor pcu_desc{};
    pcu_desc.label = "bamboviz pc uniform";
    pcu_desc.size = sizeof(PointUniforms);
    pcu_desc.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
    pc_uniform_buf_ = device_.CreateBuffer(&pcu_desc);

    filter_shader_ = make_wgsl(device_, shaders::kPointCloudFilterWGSL, "bamboviz pc filter");
    if (!filter_shader_) {
        if (error) *error = "Failed to compile pointcloud_filter.wgsl";
        return false;
    }
    wgpu::BindGroupLayoutEntry f_entries[4]{};
    f_entries[0].binding = 0; f_entries[0].visibility = wgpu::ShaderStage::Compute;
    f_entries[0].buffer.type = wgpu::BufferBindingType::Uniform;
    f_entries[1].binding = 1; f_entries[1].visibility = wgpu::ShaderStage::Compute;
    f_entries[1].buffer.type = wgpu::BufferBindingType::ReadOnlyStorage;
    f_entries[2].binding = 2; f_entries[2].visibility = wgpu::ShaderStage::Compute;
    f_entries[2].buffer.type = wgpu::BufferBindingType::Storage;
    f_entries[3].binding = 3; f_entries[3].visibility = wgpu::ShaderStage::Compute;
    f_entries[3].buffer.type = wgpu::BufferBindingType::Storage;

    wgpu::BindGroupLayoutDescriptor f_bgl_desc{};
    f_bgl_desc.entryCount = 4;
    f_bgl_desc.entries = f_entries;
    filter_bgl_ = device_.CreateBindGroupLayout(&f_bgl_desc);

    wgpu::PipelineLayoutDescriptor f_pl_desc{};
    f_pl_desc.bindGroupLayoutCount = 1;
    f_pl_desc.bindGroupLayouts = &filter_bgl_;
    wgpu::PipelineLayout filter_pl = device_.CreatePipelineLayout(&f_pl_desc);

    wgpu::ComputePipelineDescriptor cp_desc{};
    cp_desc.label = "bamboviz pc filter compute";
    cp_desc.layout = filter_pl;
    cp_desc.compute.module = filter_shader_;
    cp_desc.compute.entryPoint = "cs_main";
    filter_pipeline_ = device_.CreateComputePipeline(&cp_desc);
    if (!filter_pipeline_) {
        if (error) *error = "Failed to create compute filter pipeline";
        return false;
    }

    return true;
}

wgpu::BindGroup SceneRenderer::create_point_bind_group(wgpu::Buffer buf, uint64_t capacity_bytes) {
    if (force_next_bg_fail_) {
        force_next_bg_fail_ = false;
        return nullptr;
    }
    if (!buf || capacity_bytes == 0) {
        return nullptr;
    }
    wgpu::BindGroupEntry entries[2]{};
    entries[0].binding = 0;
    entries[0].buffer = pc_uniform_buf_;
    entries[0].size = sizeof(PointUniforms);
    entries[1].binding = 1;
    entries[1].buffer = buf;
    entries[1].size = capacity_bytes;

    wgpu::BindGroupDescriptor desc{};
    desc.label = "bamboviz pc bindgroup";
    desc.layout = pc_bgl_;
    desc.entryCount = 2;
    desc.entries = entries;
    return device_.CreateBindGroup(&desc);
}

void SceneRenderer::poll_async_buffers() {
    pc_buffer_.poll();
}

void SceneRenderer::set_point_cloud_transform(const std::array<float, 16>& model_col_major) {
    if (active_state_.valid) {
        active_state_.tf_matrix = model_col_major;
    }
}

void SceneRenderer::set_buffer_strategy(BufferStrategy strategy) {
    pc_buffer_.set_strategy(strategy);
}

void SceneRenderer::clear_active_cloud() {
    active_state_ = ActiveCloudState{};
    pc_bg_ = nullptr;
    pc_bg_generation_ = 0;
}

bool SceneRenderer::commit_point_cloud(std::span<const uint8_t> bytes,
                                       const ActiveCloudState& candidate,
                                       BufferStrategy strategy,
                                       bool* out_uploaded,
                                       bool* out_alloc_failed) {
    if (out_uploaded) *out_uploaded = false;
    if (out_alloc_failed) *out_alloc_failed = false;
    if (!initialized_) return false;

    // Validate candidate before touching ANY GPU state or active_state_.
    if (!candidate.valid || bytes.empty() || candidate.layout.point_count == 0 ||
        candidate.layout.stride_bytes < 12 || (candidate.layout.stride_bytes % 4) != 0) {
        ++upload_failure_count_;
        return false;
    }
    const uint64_t min_bytes = uint64_t(candidate.layout.point_count) * uint64_t(candidate.layout.stride_bytes);
    if (bytes.size() < min_bytes) {
        ++upload_failure_count_;
        return false;
    }
    // Check field offsets fit inside stride.
    if (candidate.layout.x_byte_offset + 4 > candidate.layout.stride_bytes ||
        candidate.layout.y_byte_offset + 4 > candidate.layout.stride_bytes ||
        candidate.layout.z_byte_offset + 4 > candidate.layout.stride_bytes) {
        ++upload_failure_count_;
        return false;
    }

    pc_buffer_.set_strategy(strategy);

    bool uploaded = false;
    bool alloc_failed = false;
    const bool handle_changed = pc_buffer_.upload(bytes, 0, &uploaded, &alloc_failed);
    if (out_alloc_failed) *out_alloc_failed = alloc_failed;
    if (!uploaded) {
        // Leave active_state_ and pc_bg_ completely untouched!
        if (alloc_failed) ++upload_failure_count_;
        return false;
    }

    wgpu::BindGroup next_bg = pc_bg_;
    if (handle_changed || !next_bg || pc_bg_generation_ != pc_buffer_.generation()) {
        next_bg = create_point_bind_group(pc_buffer_.active_buffer(), pc_buffer_.capacity_bytes());
        if (!next_bg) {
            // Bind group creation failed — DO NOT swap active_state_ or pc_bg_!
            ++upload_failure_count_;
            return false;
        }
    }

    // Atomic swap of GPU bind group + logical cloud state (bytes, layout, TF, identity).
    pc_bg_ = std::move(next_bg);
    pc_bg_generation_ = pc_buffer_.generation();
    active_state_ = candidate;
    active_state_.upload_generation = pc_buffer_.generation();
    active_state_.valid = true;
    if (out_uploaded) *out_uploaded = true;
    return true;
}

bool SceneRenderer::set_point_cloud(const SyntheticCloud& cloud,
                                    BufferStrategy strategy,
                                    bool* out_uploaded) {
    ActiveCloudState st{};
    st.sequence_id = active_state_.sequence_id + 1;
    st.source_topic = "synthetic";
    st.source_frame = "map";
    st.fixed_frame = "map";
    st.layout = synthetic_to_layout(cloud);
    st.tf_matrix = active_state_.valid ? active_state_.tf_matrix : OrbitCamera::identity_matrix();
    st.valid = (cloud.point_count > 0 && !cloud.bytes.empty());
    if (!st.valid) {
        clear_active_cloud();
        if (out_uploaded) *out_uploaded = false;
        return true;
    }
    return commit_point_cloud(cloud.bytes, st, strategy, out_uploaded, nullptr);
}

bool SceneRenderer::set_point_cloud_raw(std::span<const uint8_t> bytes,
                                        const GpuPointLayoutDesc& layout,
                                        BufferStrategy strategy,
                                        bool* out_uploaded) {
    if (bytes.empty() || layout.point_count == 0) {
        clear_active_cloud();
        if (out_uploaded) *out_uploaded = false;
        return true;
    }
    ActiveCloudState st{};
    st.sequence_id = active_state_.sequence_id + 1;
    st.source_topic = active_state_.source_topic;
    st.source_frame = active_state_.source_frame;
    st.fixed_frame = active_state_.fixed_frame;
    st.tf_matrix = active_state_.valid ? active_state_.tf_matrix : OrbitCamera::identity_matrix();
    st.layout = layout;
    st.valid = true;
    return commit_point_cloud(bytes, st, strategy, out_uploaded, nullptr);
}

bool SceneRenderer::render(wgpu::CommandEncoder encoder,
                           wgpu::TextureView color_view,
                           wgpu::TextureView depth_view,
                           uint32_t width,
                           uint32_t height,
                           const OrbitCamera& camera,
                           const RenderSettings& settings,
                           FrameRenderStats* out_stats,
                           bool record_gpu_timestamp) {
    if (!initialized_ || !encoder || !color_view || width == 0 || height == 0) return false;
    const auto t0 = std::chrono::steady_clock::now();

    const auto vp = camera.view_projection_matrix();
    const auto id = OrbitCamera::identity_matrix();

    uint64_t uniform_bytes = 0;
    LinesUniforms lu{};
    std::memcpy(lu.view_proj, vp.data(), 64);
    std::memcpy(lu.model, id.data(), 64);
    queue_.WriteBuffer(lines_uniform_buf_, 0, &lu, sizeof(lu));
    uniform_bytes += sizeof(lu);

    const auto& ld = active_state_.layout;
    // Resolve color field metadata for shader without re-uploading point cloud buffer.
    GpuPointFieldInfo f{};
    switch (settings.color_mode) {
        case ColorMode::Intensity: f = ld.intensity; break;
        case ColorMode::Reflectivity: f = ld.reflectivity; break;
        case ColorMode::RGB: f = ld.rgb; break;
        case ColorMode::Ring: f = ld.ring; break;
        default: break;
    }

    uint32_t flags = 0;
    if (settings.invert_colormap) flags |= 1u;
    if (f.present) {
        flags |= 2u;
        if (f.type == ScalarFieldType::Uint32) flags |= 4u;
        else if (f.type == ScalarFieldType::Uint8) flags |= 8u;
        else if (f.type == ScalarFieldType::Uint16) flags |= 16u;
    }

    float min_v = settings.manual_min;
    float max_v = settings.manual_max;
    if (settings.auto_range) {
        if (settings.color_mode == ColorMode::HeightZ) {
            min_v = ld.min_z;
            max_v = ld.max_z;
        } else if (settings.color_mode == ColorMode::Distance) {
            min_v = 0.0f;
            max_v = std::max(1.0f, ld.max_dist);
        } else if (f.present) {
            min_v = f.auto_min;
            max_v = std::max(f.auto_min + 0.001f, f.auto_max);
        }
    }

    PointUniforms pcu{};
    std::memcpy(pcu.view_proj, vp.data(), 64);
    std::memcpy(pcu.model, active_state_.tf_matrix.data(), 64);
    pcu.viewport_size[0] = float(width);
    pcu.viewport_size[1] = float(height);
    pcu.point_size_px = settings.point_size_px;
    pcu.point_count = active_state_.valid ? ld.point_count : 0u;
    pcu.stride_words = std::max(1u, ld.stride_bytes / 4u);
    pcu.x_word = ld.x_byte_offset / 4u;
    pcu.y_word = ld.y_byte_offset / 4u;
    pcu.z_word = ld.z_byte_offset / 4u;
    pcu.color_word = f.present ? (f.byte_offset / 4u) : 0u;
    pcu.color_byte_off = f.present ? (f.byte_offset & 3u) : 0u;
    pcu.color_mode = uint32_t(settings.color_mode);
    pcu.colormap = uint32_t(settings.colormap);
    pcu.flags = flags;
    pcu.min_val = min_v;
    pcu.max_val = max_v;
    pcu.min_range_sq = settings.min_range * settings.min_range;
    pcu.max_range_sq = settings.max_range * settings.max_range;
    pcu.flat_color[0] = settings.flat_rgb[0];
    pcu.flat_color[1] = settings.flat_rgb[1];
    pcu.flat_color[2] = settings.flat_rgb[2];
    pcu.flat_color[3] = settings.alpha;

    queue_.WriteBuffer(pc_uniform_buf_, 0, &pcu, sizeof(pcu));
    uniform_bytes += sizeof(pcu);

    wgpu::RenderPassColorAttachment color{};
    color.view = color_view;
    color.loadOp = wgpu::LoadOp::Clear;
    color.storeOp = wgpu::StoreOp::Store;
    color.clearValue = settings.clear_color_dark
                           ? wgpu::Color{0.075, 0.085, 0.105, 1.0}
                           : wgpu::Color{0.92, 0.93, 0.95, 1.0};

    wgpu::RenderPassDepthStencilAttachment depth{};
    wgpu::RenderPassDescriptor rp{};
    rp.label = "bamboviz main 3d pass";
    rp.colorAttachmentCount = 1;
    rp.colorAttachments = &color;
    if (depth_view) {
        depth.view = depth_view;
        depth.depthLoadOp = wgpu::LoadOp::Clear;
        depth.depthStoreOp = wgpu::StoreOp::Store;
        depth.depthClearValue = 1.0f;
        rp.depthStencilAttachment = &depth;
    }

    wgpu::PassTimestampWrites ts_writes{};
    const bool use_ts = record_gpu_timestamp && gpu_timer_.supported();
    if (use_ts) {
        gpu_timer_.fill_pass_timestamps(ts_writes, 0);
        rp.timestampWrites = &ts_writes;
    }

    uint32_t draws = 0;
    wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&rp);
    pass.SetViewport(0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f);
    pass.SetScissorRect(0, 0, width, height);

    if ((settings.show_grid || settings.show_axes) && grid_vertex_count_ > 0) {
        pass.SetPipeline(lines_pipeline_);
        pass.SetBindGroup(0, lines_bg_);
        pass.SetVertexBuffer(0, grid_vertex_buf_);
        const uint32_t axes_verts = 6u;
        const uint32_t grid_verts = grid_vertex_count_ - axes_verts;
        if (settings.show_grid && settings.show_axes) {
            pass.Draw(grid_vertex_count_, 1, 0, 0);
            ++draws;
        } else if (settings.show_grid) {
            pass.Draw(grid_verts, 1, 0, 0);
            ++draws;
        } else if (settings.show_axes) {
            pass.Draw(axes_verts, 1, grid_verts, 0);
            ++draws;
        }
    }

    if (settings.show_point_cloud && active_state_.valid && ld.point_count > 0 && pc_bg_) {
        pass.SetBindGroup(0, pc_bg_);
        if (settings.point_mode == PointRenderMode::PointList) {
            pass.SetPipeline(pc_pointlist_pipeline_);
            pass.Draw(ld.point_count, 1, 0, 0);
            ++draws;
        } else {
            pass.SetPipeline(pc_quad_pipeline_);
            pass.Draw(6, ld.point_count, 0, 0);
            ++draws;
        }
    }

    pass.End();

    if (use_ts) {
        gpu_timer_.resolve(encoder, 0);
    }

    const auto t1 = std::chrono::steady_clock::now();
    if (out_stats) {
        out_stats->encode_cpu_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        out_stats->upload_cpu_ms = pc_buffer_.last_upload_cpu_ms();
        out_stats->upload_occurred = pc_buffer_.last_upload_occurred();
        out_stats->bytes_uploaded_pointcloud = pc_buffer_.last_upload_bytes();
        out_stats->bytes_uploaded_uniform = uniform_bytes;
        out_stats->buffer_allocations_total = pc_buffer_.total_allocations();
        out_stats->busy_skipped_uploads = pc_buffer_.busy_skipped_uploads();
        out_stats->draw_calls = draws;
        out_stats->point_count = active_state_.valid ? ld.point_count : 0u;
    }
    pc_buffer_.reset_frame_counters();
    return true;
}

double SceneRenderer::read_last_gpu_time_ms() {
    if (!gpu_timer_.supported()) return -1.0;
    return gpu_timer_.read_elapsed_ms(instance_, queue_, 0);
}

DepthTestResult SceneRenderer::run_depth_test_verification(const StandaloneGpuContext& ctx) {
    DepthTestResult res{};
    if (!initialized_) { res.message = "Renderer not initialized"; return res; }
    constexpr uint32_t W = 64, H = 64;
    const char* wgsl = R"(
struct VOut { @builtin(position) pos: vec4<f32>, @location(0) color: vec4<f32> };
@vertex fn vs_main(@location(0) p: vec3<f32>, @location(1) c: vec4<f32>) -> VOut {
    var o: VOut; o.pos = vec4<f32>(p, 1.0); o.color = c; return o;
}
@fragment fn fs_main(in: VOut) -> @location(0) vec4<f32> { return in.color; }
)";
    auto mod = make_wgsl(ctx.device(), wgsl, "depth_test");
    wgpu::VertexAttribute attrs[2]{};
    attrs[0].shaderLocation = 0; attrs[0].format = wgpu::VertexFormat::Float32x3; attrs[0].offset = 0;
    attrs[1].shaderLocation = 1; attrs[1].format = wgpu::VertexFormat::Float32x4; attrs[1].offset = 12;
    wgpu::VertexBufferLayout vbl{};
    vbl.arrayStride = 28; vbl.attributeCount = 2; vbl.attributes = attrs;
    wgpu::ColorTargetState ct{}; ct.format = wgpu::TextureFormat::RGBA8Unorm;
    wgpu::DepthStencilState ds{};
    ds.format = wgpu::TextureFormat::Depth32Float;
    ds.depthWriteEnabled = wgpu::OptionalBool::True;
    ds.depthCompare = wgpu::CompareFunction::Less;
    wgpu::FragmentState fs{}; fs.module = mod; fs.entryPoint = "fs_main"; fs.targetCount = 1; fs.targets = &ct;
    wgpu::RenderPipelineDescriptor pd{};
    pd.vertex.module = mod; pd.vertex.entryPoint = "vs_main"; pd.vertex.bufferCount = 1; pd.vertex.buffers = &vbl;
    pd.fragment = &fs; pd.depthStencil = &ds; pd.primitive.topology = wgpu::PrimitiveTopology::TriangleList;
    auto pipe = ctx.device().CreateRenderPipeline(&pd);

    const float red_quad[6 * 7] = {
        -0.5f, -0.5f, 0.25f, 1, 0, 0, 1,   0.5f, -0.5f, 0.25f, 1, 0, 0, 1,   0.5f,  0.5f, 0.25f, 1, 0, 0, 1,
        -0.5f, -0.5f, 0.25f, 1, 0, 0, 1,   0.5f,  0.5f, 0.25f, 1, 0, 0, 1,  -0.5f,  0.5f, 0.25f, 1, 0, 0, 1,
    };
    const float blue_quad[6 * 7] = {
        -0.8f, -0.8f, 0.75f, 0, 0, 1, 1,   0.8f, -0.8f, 0.75f, 0, 0, 1, 1,   0.8f,  0.8f, 0.75f, 0, 0, 1, 1,
        -0.8f, -0.8f, 0.75f, 0, 0, 1, 1,   0.8f,  0.8f, 0.75f, 0, 0, 1, 1,  -0.8f,  0.8f, 0.75f, 0, 0, 1, 1,
    };
    auto mk_vb = [&](const float* data) {
        wgpu::BufferDescriptor bd{}; bd.size = sizeof(red_quad);
        bd.usage = wgpu::BufferUsage::Vertex | wgpu::BufferUsage::CopyDst;
        auto b = ctx.device().CreateBuffer(&bd);
        ctx.queue().WriteBuffer(b, 0, data, sizeof(red_quad));
        return b;
    };
    auto vb_red = mk_vb(red_quad);
    auto vb_blue = mk_vb(blue_quad);

    wgpu::TextureDescriptor ctd{};
    ctd.size = {W, H, 1}; ctd.format = wgpu::TextureFormat::RGBA8Unorm;
    ctd.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
    auto color_tex = ctx.device().CreateTexture(&ctd);
    auto color_view = color_tex.CreateView();

    wgpu::TextureDescriptor dtd{};
    dtd.size = {W, H, 1}; dtd.format = wgpu::TextureFormat::Depth32Float;
    dtd.usage = wgpu::TextureUsage::RenderAttachment;
    auto depth_tex = ctx.device().CreateTexture(&dtd);
    auto depth_view = depth_tex.CreateView();

    auto run_order = [&](bool red_first) {
        auto enc = ctx.device().CreateCommandEncoder();
        wgpu::RenderPassColorAttachment ca{}; ca.view = color_view; ca.loadOp = wgpu::LoadOp::Clear;
        ca.storeOp = wgpu::StoreOp::Store; ca.clearValue = {0, 0, 0, 1};
        wgpu::RenderPassDepthStencilAttachment da{}; da.view = depth_view; da.depthLoadOp = wgpu::LoadOp::Clear;
        da.depthStoreOp = wgpu::StoreOp::Store; da.depthClearValue = 1.0f;
        wgpu::RenderPassDescriptor rp{}; rp.colorAttachmentCount = 1; rp.colorAttachments = &ca;
        rp.depthStencilAttachment = &da;
        auto pass = enc.BeginRenderPass(&rp);
        pass.SetPipeline(pipe);
        if (red_first) {
            pass.SetVertexBuffer(0, vb_red); pass.Draw(6);
            pass.SetVertexBuffer(0, vb_blue); pass.Draw(6);
        } else {
            pass.SetVertexBuffer(0, vb_blue); pass.Draw(6);
            pass.SetVertexBuffer(0, vb_red); pass.Draw(6);
        }
        pass.End();
        auto cmd = enc.Finish();
        ctx.queue().Submit(1, &cmd);
        auto px = ctx.read_texture_rgba8(color_tex, W, H, false);
        const size_t idx = (size_t(H / 2) * W + (W / 2)) * 4u;
        return std::array<uint8_t, 4>{px[idx], px[idx + 1], px[idx + 2], px[idx + 3]};
    };

    res.center_pixel_order_ab = run_order(true);
    res.center_pixel_order_ba = run_order(false);
    const bool ab_red = res.center_pixel_order_ab[0] > 200 && res.center_pixel_order_ab[2] < 30;
    const bool ba_red = res.center_pixel_order_ba[0] > 200 && res.center_pixel_order_ba[2] < 30;
    res.passed = ab_red && ba_red;
    res.message = res.passed ? "PASS: Closer red quad occludes farther blue quad in BOTH draw orders"
                             : "FAIL: Depth occlusion mismatch";
    return res;
}

ComputeTestResult SceneRenderer::run_compute_verification(const StandaloneGpuContext& ctx) {
    ComputeTestResult res{};
    if (!initialized_ || !filter_pipeline_) { res.message = "Compute pipeline not initialized"; return res; }
    constexpr uint32_t N = 8;
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float pts[N * 4] = {
        1, 0, 0, 1, 0, 2, 0, 1, 0, 0, 3, 1, -1, -1, -1, 1,
        5, 5, 0, 1, qnan, 0, 0, 1, 0, inf, 0, 1, 20, 0, 0, 1,
    };
    res.expected_valid_count = 5;

    FilterParams params{N, 4u, 100.0f, 0u};
    wgpu::BufferDescriptor pbd{}; pbd.size = sizeof(params);
    pbd.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
    auto param_buf = ctx.device().CreateBuffer(&pbd);
    ctx.queue().WriteBuffer(param_buf, 0, &params, sizeof(params));

    wgpu::BufferDescriptor ibd{}; ibd.size = sizeof(pts);
    ibd.usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst;
    auto in_buf = ctx.device().CreateBuffer(&ibd);
    ctx.queue().WriteBuffer(in_buf, 0, pts, sizeof(pts));

    wgpu::BufferDescriptor obd{}; obd.size = N * sizeof(float) * 4;
    obd.usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc;
    auto out_buf = ctx.device().CreateBuffer(&obd);

    wgpu::BufferDescriptor cbd{}; cbd.size = 4;
    cbd.usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::CopyDst;
    auto count_buf = ctx.device().CreateBuffer(&cbd);
    const uint32_t zero = 0;
    ctx.queue().WriteBuffer(count_buf, 0, &zero, 4);

    wgpu::BindGroupEntry entries[4]{};
    entries[0].binding = 0; entries[0].buffer = param_buf; entries[0].size = sizeof(params);
    entries[1].binding = 1; entries[1].buffer = in_buf; entries[1].size = sizeof(pts);
    entries[2].binding = 2; entries[2].buffer = out_buf; entries[2].size = obd.size;
    entries[3].binding = 3; entries[3].buffer = count_buf; entries[3].size = 4;
    wgpu::BindGroupDescriptor bgd{}; bgd.layout = filter_bgl_; bgd.entryCount = 4; bgd.entries = entries;
    auto bg = ctx.device().CreateBindGroup(&bgd);

    auto enc = ctx.device().CreateCommandEncoder();
    auto cp = enc.BeginComputePass();
    cp.SetPipeline(filter_pipeline_);
    cp.SetBindGroup(0, bg);
    cp.DispatchWorkgroups(1, 1, 1);
    cp.End();
    auto cmd = enc.Finish();
    ctx.queue().Submit(1, &cmd);

    auto bytes = ctx.read_buffer(count_buf, 4);
    if (bytes.size() == 4) std::memcpy(&res.actual_valid_count, bytes.data(), 4);
    res.passed = (res.actual_valid_count == res.expected_valid_count);
    res.message = res.passed ? "PASS: Compute filter counted 5/8 valid finite in-bounds points"
                             : "FAIL: Compute filter count mismatch";
    return res;
}

} // namespace bamboviz
