#pragma once

#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/gpu/gpu_context.hpp>
#include <bamboviz/gpu/point_cloud_buffer.hpp>
#include <bamboviz/scene/point_cloud.hpp>

#include <dawn/webgpu_cpp.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace bamboviz {

enum class PointRenderMode : uint8_t {
    PointList = 0,      // WebGPU 1px native PointList
    InstancedQuad = 1,  // Variable pixel-size expanded quads (2 tris/point)
};

[[nodiscard]] const char* to_string(PointRenderMode mode);

struct RenderSettings {
    PointRenderMode point_mode = PointRenderMode::PointList;
    float point_size_px = 3.0f;
    bool show_grid = true;
    bool show_axes = true;
    bool show_point_cloud = true;
    bool clear_color_dark = true;
    BufferStrategy buffer_strategy = BufferStrategy::PersistentWriteBuffer;
};

struct FrameRenderStats {
    double encode_cpu_ms = 0.0;
    double upload_cpu_ms = 0.0;
    uint64_t bytes_uploaded_pointcloud = 0;
    uint64_t bytes_uploaded_uniform = 0;
    uint64_t buffer_allocations_total = 0;
    uint32_t draw_calls = 0;
    uint32_t point_count = 0;
    double gpu_time_ms = -1.0;
};

struct DepthTestResult {
    bool passed = false;
    std::array<uint8_t, 4> center_pixel_order_ab{};
    std::array<uint8_t, 4> center_pixel_order_ba{};
    std::string message{};
};

struct ComputeTestResult {
    bool passed = false;
    uint32_t expected_valid_count = 0;
    uint32_t actual_valid_count = 0;
    std::string message{};
};

// Framework-agnostic, ROS2-free WebGPU (Dawn) 3D renderer.
// Operates on either a standalone Dawn device or BamboUI's shared Dawn device.
class SceneRenderer {
public:
    SceneRenderer() = default;
    ~SceneRenderer();

    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    bool init(wgpu::Instance instance,
              wgpu::Device device,
              wgpu::Queue queue,
              wgpu::TextureFormat color_format = wgpu::TextureFormat::RGBA8Unorm,
              wgpu::TextureFormat depth_format = wgpu::TextureFormat::Depth32Float,
              std::string* error = nullptr);
    void shutdown();

    [[nodiscard]] bool initialized() const { return initialized_; }
    [[nodiscard]] wgpu::Device device() const { return device_; }
    [[nodiscard]] uint64_t validation_error_count() const { return validation_error_count_; }

    // Upload point cloud data. Does NOT happen automatically during render().
    bool set_point_cloud(const SyntheticCloud& cloud, BufferStrategy strategy = BufferStrategy::PersistentWriteBuffer);
    void set_point_cloud_transform(const std::array<float, 16>& model_col_major);
    void set_buffer_strategy(BufferStrategy strategy);

    // Records a complete depth-tested 3D pass into an externally owned CommandEncoder and views.
    bool render(wgpu::CommandEncoder encoder,
                wgpu::TextureView color_view,
                wgpu::TextureView depth_view,
                uint32_t width,
                uint32_t height,
                const OrbitCamera& camera,
                const RenderSettings& settings,
                FrameRenderStats* out_stats = nullptr,
                bool record_gpu_timestamp = false);

    // Reads back the GPU timestamp recorded by the last render(..., record_gpu_timestamp=true).
    [[nodiscard]] double read_last_gpu_time_ms();
    [[nodiscard]] bool supports_gpu_timestamps() const { return gpu_timer_.supported(); }

    // Verification helpers used by automated tests (Phase 1 checklist).
    DepthTestResult run_depth_test_verification(const StandaloneGpuContext& ctx);
    ComputeTestResult run_compute_verification(const StandaloneGpuContext& ctx);

    [[nodiscard]] uint64_t total_buffer_allocations() const { return pc_buffer_.total_allocations(); }
    [[nodiscard]] uint32_t point_count() const { return point_count_; }
    [[nodiscard]] PointLayout point_layout() const { return point_layout_; }

private:
    bool create_pipelines(std::string* error);
    void rebuild_point_bind_group();

    bool initialized_ = false;
    wgpu::Instance instance_{};
    wgpu::Device device_{};
    wgpu::Queue queue_{};
    wgpu::TextureFormat color_format_ = wgpu::TextureFormat::RGBA8Unorm;
    wgpu::TextureFormat depth_format_ = wgpu::TextureFormat::Depth32Float;

    // Lines (Ground Grid + XYZ Axes)
    wgpu::ShaderModule lines_shader_{};
    wgpu::BindGroupLayout lines_bgl_{};
    wgpu::RenderPipeline lines_pipeline_{};
    wgpu::Buffer lines_uniform_buf_{};
    wgpu::BindGroup lines_bg_{};
    wgpu::Buffer grid_vertex_buf_{};
    uint32_t grid_vertex_count_ = 0;

    // PointCloud (PointList + InstancedQuad)
    wgpu::ShaderModule pc_pointlist_shader_{};
    wgpu::ShaderModule pc_quad_shader_{};
    wgpu::BindGroupLayout pc_bgl_{};
    wgpu::RenderPipeline pc_pointlist_pipeline_{};
    wgpu::RenderPipeline pc_quad_pipeline_{};
    wgpu::Buffer pc_uniform_buf_{};
    wgpu::BindGroup pc_bg_{};
    uint64_t pc_bg_generation_ = 0;
    PointCloudBuffer pc_buffer_{};

    // Compute Shader
    wgpu::ShaderModule filter_shader_{};
    wgpu::ComputePipeline filter_pipeline_{};
    wgpu::BindGroupLayout filter_bgl_{};

    // Scene state
    std::array<float, 16> pc_model_matrix_{
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
    uint32_t point_count_ = 0;
    PointLayout point_layout_ = PointLayout::XYZI;
    float min_z_ = -2.0f;
    float max_z_ = 4.0f;

    GpuTimer gpu_timer_{};
    uint64_t validation_error_count_ = 0;
};

} // namespace bamboviz
