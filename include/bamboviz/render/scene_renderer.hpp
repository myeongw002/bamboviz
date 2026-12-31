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

enum class ColorMode : uint8_t {
    Flat = 0,
    HeightZ = 1,
    Distance = 2,
    Intensity = 3,
    Reflectivity = 4,
    RGB = 5,
    Ring = 6,
};

enum class Colormap : uint8_t {
    Turbo = 0,
    Viridis = 1,
    Grayscale = 2,
    Rainbow = 3,
};

[[nodiscard]] const char* to_string(PointRenderMode mode);
[[nodiscard]] const char* to_string(ColorMode mode);
[[nodiscard]] const char* to_string(Colormap cm);

enum class ScalarFieldType : uint8_t {
    Float32 = 0,
    Uint8 = 1,
    Uint16 = 2,
    Uint32 = 3,
};

// Framework-agnostic layout descriptor for GPU Direct Path decoding.
struct GpuPointFieldInfo {
    bool present = false;
    uint32_t byte_offset = 0;
    ScalarFieldType type = ScalarFieldType::Float32;
    float auto_min = 0.0f;
    float auto_max = 1.0f;
};

struct GpuPointLayoutDesc {
    uint32_t point_count = 0;
    uint32_t stride_bytes = 16; // must be multiple of 4 for Direct Path
    uint32_t x_byte_offset = 0;
    uint32_t y_byte_offset = 4;
    uint32_t z_byte_offset = 8;
    float min_z = -2.0f;
    float max_z = 4.0f;
    float max_dist = 40.0f;
    GpuPointFieldInfo intensity{};
    GpuPointFieldInfo reflectivity{};
    GpuPointFieldInfo rgb{};
    GpuPointFieldInfo ring{};
};

struct RenderSettings {
    PointRenderMode point_mode = PointRenderMode::PointList;
    float point_size_px = 3.0f;
    ColorMode color_mode = ColorMode::HeightZ;
    Colormap colormap = Colormap::Turbo;
    bool invert_colormap = false;
    bool auto_range = true;
    float manual_min = -2.0f;
    float manual_max = 4.0f;
    float min_range = 0.0f;
    float max_range = 500.0f;
    float alpha = 1.0f;
    std::array<float, 3> flat_rgb{0.3f, 0.8f, 1.0f};
    bool show_grid = true;
    bool show_axes = true;
    bool show_point_cloud = true;
    bool clear_color_dark = true;
    BufferStrategy buffer_strategy = BufferStrategy::PersistentWriteBuffer;
};

// Atomic logical render state binding cloud bytes, layout, TF, and identity together.
// Never partially updated: swapped only after GPU upload & bind group creation succeed.
struct ActiveCloudState {
    uint64_t sequence_id = 0;
    uint64_t subscription_epoch = 0;
    uint64_t upload_generation = 0;
    int64_t msg_stamp_ns = 0;
    std::string source_topic{};
    std::string source_frame{};
    std::string fixed_frame{};
    std::array<float, 16> tf_matrix{
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
    GpuPointLayoutDesc layout{};
    bool valid = false;
};

struct FrameRenderStats {
    double encode_cpu_ms = 0.0;
    double upload_cpu_ms = 0.0;
    bool upload_occurred = false;
    uint64_t bytes_uploaded_pointcloud = 0;
    uint64_t bytes_uploaded_uniform = 0;
    uint64_t buffer_allocations_total = 0;
    uint64_t busy_skipped_uploads = 0;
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

    // Atomic commit: binds cloud buffer, layout, TF matrix, and identity as a single unit.
    // On ANY failure (busy skip, alloc failure, invalid layout, bind group failure), the
    // previous active_state_, layout_desc_, pc_model_matrix_, and pc_bg_ stay untouched.
    bool commit_point_cloud(std::span<const uint8_t> bytes,
                            const ActiveCloudState& candidate,
                            BufferStrategy strategy = BufferStrategy::SyncStagingDoubleBuffer,
                            bool* out_uploaded = nullptr,
                            bool* out_alloc_failed = nullptr);
    void clear_active_cloud();

    // Upload synthetic cloud or raw ROS2-decoded cloud (zero re-upload on camera/TF/color change).
    bool set_point_cloud(const SyntheticCloud& cloud,
                         BufferStrategy strategy = BufferStrategy::PersistentWriteBuffer,
                         bool* out_uploaded = nullptr);
    bool set_point_cloud_raw(std::span<const uint8_t> bytes,
                             const GpuPointLayoutDesc& layout,
                             BufferStrategy strategy = BufferStrategy::PersistentWriteBuffer,
                             bool* out_uploaded = nullptr);
    void poll_async_buffers();
    void set_point_cloud_transform(const std::array<float, 16>& model_col_major);
    void set_buffer_strategy(BufferStrategy strategy);

    // Test hooks for deterministic fault injection (do not use in production paths).
    void set_force_next_upload_fail(bool v) { pc_buffer_.set_force_next_fail(v); }
    void set_force_next_upload_busy(bool v) { pc_buffer_.set_force_next_busy(v); }
    void set_force_next_bindgroup_fail(bool v) { force_next_bg_fail_ = v; }

    bool render(wgpu::CommandEncoder encoder,
                wgpu::TextureView color_view,
                wgpu::TextureView depth_view,
                uint32_t width,
                uint32_t height,
                const OrbitCamera& camera,
                const RenderSettings& settings,
                FrameRenderStats* out_stats = nullptr,
                bool record_gpu_timestamp = false);

    [[nodiscard]] double read_last_gpu_time_ms();
    [[nodiscard]] bool supports_gpu_timestamps() const { return gpu_timer_.supported(); }

    DepthTestResult run_depth_test_verification(const StandaloneGpuContext& ctx);
    ComputeTestResult run_compute_verification(const StandaloneGpuContext& ctx);

    [[nodiscard]] uint64_t total_buffer_allocations() const { return pc_buffer_.total_allocations(); }
    [[nodiscard]] uint64_t buffer_recreations() const { return pc_buffer_.buffer_recreations(); }
    [[nodiscard]] uint64_t upload_attempts() const { return pc_buffer_.upload_attempts(); }
    [[nodiscard]] uint64_t successful_uploads() const { return pc_buffer_.successful_uploads(); }
    [[nodiscard]] uint64_t busy_skipped_uploads() const { return pc_buffer_.busy_skipped_uploads(); }
    [[nodiscard]] uint64_t allocation_failures() const { return pc_buffer_.allocation_failures(); }
    [[nodiscard]] uint64_t upload_failure_count() const { return upload_failure_count_; }
    [[nodiscard]] uint32_t active_gpu_buffer_count() const { return pc_buffer_.active_buffer_count(); }
    [[nodiscard]] uint64_t pending_gpu_callback_count() const { return pc_buffer_.pending_callback_count(); }
    [[nodiscard]] uint32_t point_count() const { return active_state_.valid ? active_state_.layout.point_count : 0u; }
    [[nodiscard]] const GpuPointLayoutDesc& layout_desc() const { return active_state_.layout; }
    [[nodiscard]] const ActiveCloudState& active_cloud_state() const { return active_state_; }

private:
    bool create_pipelines(std::string* error);
    wgpu::BindGroup create_point_bind_group(wgpu::Buffer buf, uint64_t capacity_bytes);

    bool initialized_ = false;
    wgpu::Instance instance_{};
    wgpu::Device device_{};
    wgpu::Queue queue_{};
    wgpu::TextureFormat color_format_ = wgpu::TextureFormat::RGBA8Unorm;
    wgpu::TextureFormat depth_format_ = wgpu::TextureFormat::Depth32Float;

    wgpu::ShaderModule lines_shader_{};
    wgpu::BindGroupLayout lines_bgl_{};
    wgpu::RenderPipeline lines_pipeline_{};
    wgpu::Buffer lines_uniform_buf_{};
    wgpu::BindGroup lines_bg_{};
    wgpu::Buffer grid_vertex_buf_{};
    uint32_t grid_vertex_count_ = 0;

    wgpu::ShaderModule pc_pointlist_shader_{};
    wgpu::ShaderModule pc_quad_shader_{};
    wgpu::BindGroupLayout pc_bgl_{};
    wgpu::RenderPipeline pc_pointlist_pipeline_{};
    wgpu::RenderPipeline pc_quad_pipeline_{};
    wgpu::Buffer pc_uniform_buf_{};
    wgpu::BindGroup pc_bg_{};
    uint64_t pc_bg_generation_ = 0;
    PointCloudBuffer pc_buffer_{};

    wgpu::ShaderModule filter_shader_{};
    wgpu::ComputePipeline filter_pipeline_{};
    wgpu::BindGroupLayout filter_bgl_{};

    ActiveCloudState active_state_{};
    uint64_t upload_failure_count_ = 0;
    bool force_next_bg_fail_ = false;

    GpuTimer gpu_timer_{};
    uint64_t validation_error_count_ = 0;
};

} // namespace bamboviz
