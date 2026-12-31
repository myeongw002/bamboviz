#pragma once

#include <dawn/webgpu_cpp.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bamboviz {

enum class BufferStrategy : uint8_t {
    BufferRecreation = 0,
    PersistentWriteBuffer = 1,
    StagingDoubleBuffer = 2,
    StagingTripleBuffer = 3,
};

[[nodiscard]] const char* to_string(BufferStrategy strategy);

struct BufferUploadStats {
    uint64_t allocation_count = 0;
    uint64_t bytes_uploaded = 0;
    double upload_cpu_ms = 0.0;
};

// Manages GPU storage buffer(s) for point cloud data with selectable upload strategies.
// Never reallocates or re-uploads unless upload() is explicitly called with new data.
class PointCloudBuffer {
public:
    PointCloudBuffer() = default;
    ~PointCloudBuffer() = default;

    void init(wgpu::Instance instance, wgpu::Device device, wgpu::Queue queue,
              BufferStrategy strategy = BufferStrategy::PersistentWriteBuffer);
    void set_strategy(BufferStrategy strategy);
    void shutdown();

    // Uploads raw bytes. Returns true if the active buffer handle changed (bind group must rebuild).
    bool upload(std::span<const uint8_t> bytes, uint64_t required_capacity_bytes = 0);

    [[nodiscard]] wgpu::Buffer active_buffer() const;
    [[nodiscard]] uint64_t capacity_bytes() const { return capacity_bytes_; }
    [[nodiscard]] uint64_t data_bytes() const { return data_bytes_; }
    [[nodiscard]] BufferStrategy strategy() const { return strategy_; }
    [[nodiscard]] uint64_t total_allocations() const { return total_allocations_; }
    [[nodiscard]] uint64_t last_upload_bytes() const { return last_upload_bytes_; }
    [[nodiscard]] double last_upload_cpu_ms() const { return last_upload_cpu_ms_; }
    [[nodiscard]] uint64_t generation() const { return generation_; }

    void reset_frame_counters() {
        last_upload_bytes_ = 0;
        last_upload_cpu_ms_ = 0.0;
    }

private:
    bool ensure_ring_buffers(uint64_t capacity, uint32_t ring_count);

    wgpu::Instance instance_{};
    wgpu::Device device_{};
    wgpu::Queue queue_{};
    BufferStrategy strategy_ = BufferStrategy::PersistentWriteBuffer;

    static constexpr uint32_t kMaxRing = 3;
    std::array<wgpu::Buffer, kMaxRing> gpu_buffers_{};
    std::array<wgpu::Buffer, kMaxRing> staging_buffers_{};
    uint32_t ring_count_ = 1;
    uint32_t active_slot_ = 0;

    uint64_t capacity_bytes_ = 0;
    uint64_t data_bytes_ = 0;
    uint64_t total_allocations_ = 0;
    uint64_t last_upload_bytes_ = 0;
    double last_upload_cpu_ms_ = 0.0;
    uint64_t generation_ = 0;
};

} // namespace bamboviz
