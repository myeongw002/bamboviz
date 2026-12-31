#pragma once

#include <dawn/webgpu_cpp.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bamboviz {

struct AdapterMetadata {
    std::string name{};
    std::string vendor{};
    std::string description{};
    std::string backend{};
    std::string adapter_type{};
    bool is_hardware_gpu = false;
    bool has_timestamp_query = false;
    uint64_t max_storage_buffer_binding_size = 0;
    uint64_t max_buffer_size = 0;
};

// Owns a standalone Dawn instance/device/queue for headless tests & benchmarks.
class StandaloneGpuContext {
public:
    StandaloneGpuContext() = default;
    ~StandaloneGpuContext();

    StandaloneGpuContext(const StandaloneGpuContext&) = delete;
    StandaloneGpuContext& operator=(const StandaloneGpuContext&) = delete;

    bool init(bool prefer_discrete = true, std::string* error = nullptr);
    void shutdown();

    [[nodiscard]] bool valid() const { return bool(device_); }
    [[nodiscard]] wgpu::Instance instance() const { return instance_; }
    [[nodiscard]] wgpu::Adapter adapter() const { return adapter_; }
    [[nodiscard]] wgpu::Device device() const { return device_; }
    [[nodiscard]] wgpu::Queue queue() const { return queue_; }
    [[nodiscard]] const AdapterMetadata& metadata() const { return metadata_; }
    [[nodiscard]] uint64_t validation_error_count() const;
    [[nodiscard]] std::string last_error() const;
    void reset_error_count();

    // Synchronous readback helpers for tests and verification.
    [[nodiscard]] std::vector<uint8_t> read_texture_rgba8(const wgpu::Texture& tex,
                                                          uint32_t width,
                                                          uint32_t height,
                                                          bool swap_bgra = false) const;
    [[nodiscard]] std::vector<uint8_t> read_buffer(const wgpu::Buffer& buf,
                                                   uint64_t size) const;
    void wait_idle() const;

private:
    wgpu::Instance instance_{};
    wgpu::Adapter adapter_{};
    wgpu::Device device_{};
    wgpu::Queue queue_{};
    AdapterMetadata metadata_{};
    std::shared_ptr<std::atomic<uint64_t>> error_counter_{std::make_shared<std::atomic<uint64_t>>(0)};
    std::atomic<uint64_t> validation_errors_{0};
};

// Reusable GPU TimestampQuery helper (falls back cleanly when unsupported).
class GpuTimer {
public:
    GpuTimer() = default;
    ~GpuTimer() = default;

    bool init(wgpu::Instance instance, wgpu::Device device, uint32_t max_pairs = 4);
    void shutdown();

    [[nodiscard]] bool supported() const { return supported_; }
    [[nodiscard]] uint32_t query_count() const { return pair_count_ * 2; }
    [[nodiscard]] wgpu::QuerySet query_set() const { return query_set_; }

    // Writes begin/end timestamps into a render or compute pass descriptor.
    void fill_pass_timestamps(wgpu::PassTimestampWrites& out, uint32_t pair_index = 0) const;

    // Encodes ResolveQuerySet + CopyBufferToBuffer into `encoder` for the last recorded pairs.
    void resolve(wgpu::CommandEncoder encoder, uint32_t pair_index = 0);

    // Maps and reads back elapsed milliseconds for `pair_index`. Returns -1.0 if unavailable.
    [[nodiscard]] double read_elapsed_ms(wgpu::Instance instance, wgpu::Queue queue,
                                         uint32_t pair_index = 0);

private:
    bool supported_ = false;
    uint32_t pair_count_ = 0;
    wgpu::QuerySet query_set_{};
    wgpu::Buffer resolve_buf_{};
    wgpu::Buffer readback_buf_{};
    wgpu::Instance instance_{};
    wgpu::Device device_{};
};

} // namespace bamboviz
