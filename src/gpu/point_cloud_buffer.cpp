#include <bamboviz/gpu/point_cloud_buffer.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace bamboviz {

const char* to_string(BufferStrategy strategy) {
    switch (strategy) {
        case BufferStrategy::BufferRecreation: return "BufferRecreation";
        case BufferStrategy::PersistentWriteBuffer: return "PersistentWriteBuffer";
        case BufferStrategy::StagingDoubleBuffer: return "StagingDoubleBuffer";
        case BufferStrategy::StagingTripleBuffer: return "StagingTripleBuffer";
    }
    return "Unknown";
}

void PointCloudBuffer::init(wgpu::Instance instance, wgpu::Device device, wgpu::Queue queue,
                            BufferStrategy strategy) {
    shutdown();
    instance_ = instance;
    device_ = device;
    queue_ = queue;
    strategy_ = strategy;
}

void PointCloudBuffer::set_strategy(BufferStrategy strategy) {
    if (strategy_ == strategy) return;
    strategy_ = strategy;
    // Force re-creation of ring buffers on next upload to match the strategy cleanly.
    gpu_buffers_ = {};
    staging_buffers_ = {};
    capacity_bytes_ = 0;
    active_slot_ = 0;
}

void PointCloudBuffer::shutdown() {
    gpu_buffers_ = {};
    staging_buffers_ = {};
    capacity_bytes_ = 0;
    data_bytes_ = 0;
    active_slot_ = 0;
    device_ = nullptr;
    queue_ = nullptr;
    instance_ = nullptr;
}

wgpu::Buffer PointCloudBuffer::active_buffer() const {
    return gpu_buffers_[active_slot_];
}

bool PointCloudBuffer::ensure_ring_buffers(uint64_t capacity, uint32_t ring_count) {
    const uint64_t aligned = std::max<uint64_t>(256ull, (capacity + 255ull) & ~255ull);
    const bool need_staging =
        (strategy_ == BufferStrategy::StagingDoubleBuffer ||
         strategy_ == BufferStrategy::StagingTripleBuffer);

    wgpu::BufferUsage gpu_usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst;
    for (uint32_t i = 0; i < ring_count; ++i) {
        wgpu::BufferDescriptor bd{};
        bd.label = "bamboviz pointcloud storage";
        bd.size = aligned;
        bd.usage = gpu_usage;
        gpu_buffers_[i] = device_.CreateBuffer(&bd);
        if (!gpu_buffers_[i]) return false;
        ++total_allocations_;

        if (need_staging) {
            wgpu::BufferDescriptor sd{};
            sd.label = "bamboviz pointcloud staging";
            sd.size = aligned;
            sd.usage = wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::MapWrite;
            sd.mappedAtCreation = false;
            staging_buffers_[i] = device_.CreateBuffer(&sd);
            if (!staging_buffers_[i]) return false;
            ++total_allocations_;
        } else {
            staging_buffers_[i] = nullptr;
        }
    }
    ring_count_ = ring_count;
    capacity_bytes_ = aligned;
    active_slot_ = 0;
    ++generation_;
    return true;
}

bool PointCloudBuffer::upload(std::span<const uint8_t> bytes, uint64_t required_capacity_bytes) {
    if (!device_ || !queue_ || bytes.empty()) return false;
    const auto t0 = std::chrono::steady_clock::now();

    const uint64_t desired = std::max<uint64_t>(bytes.size(), required_capacity_bytes);
    const uint64_t aligned_bytes = (bytes.size() + 3ull) & ~3ull;
    bool handle_changed = false;

    if (strategy_ == BufferStrategy::BufferRecreation) {
        ensure_ring_buffers(desired, 1);
        handle_changed = true;
        queue_.WriteBuffer(gpu_buffers_[0], 0, bytes.data(), aligned_bytes <= capacity_bytes_ ? bytes.size() : capacity_bytes_);
        active_slot_ = 0;
    } else if (strategy_ == BufferStrategy::PersistentWriteBuffer) {
        if (!gpu_buffers_[0] || capacity_bytes_ < desired || ring_count_ != 1) {
            ensure_ring_buffers(desired, 1);
            handle_changed = true;
        }
        queue_.WriteBuffer(gpu_buffers_[0], 0, bytes.data(), bytes.size());
        active_slot_ = 0;
    } else {
        const uint32_t target_ring =
            strategy_ == BufferStrategy::StagingDoubleBuffer ? 2u : 3u;
        if (!gpu_buffers_[0] || !staging_buffers_[0] || capacity_bytes_ < desired ||
            ring_count_ != target_ring) {
            ensure_ring_buffers(desired, target_ring);
            handle_changed = true;
        }
        active_slot_ = (active_slot_ + 1u) % ring_count_;
        wgpu::Buffer& staging = staging_buffers_[active_slot_];
        wgpu::Buffer& gpu = gpu_buffers_[active_slot_];

        bool mapped = false;
        auto mf = staging.MapAsync(
            wgpu::MapMode::Write, 0, capacity_bytes_, wgpu::CallbackMode::WaitAnyOnly,
            [&](wgpu::MapAsyncStatus s, wgpu::StringView) {
                mapped = (s == wgpu::MapAsyncStatus::Success);
            });
        instance_.WaitAny(mf, UINT64_MAX);
        if (mapped) {
            void* ptr = staging.GetMappedRange(0, capacity_bytes_);
            if (ptr) {
                std::memcpy(ptr, bytes.data(), bytes.size());
            }
            staging.Unmap();
            wgpu::CommandEncoder enc = device_.CreateCommandEncoder();
            enc.CopyBufferToBuffer(staging, 0, gpu, 0, (bytes.size() + 3ull) & ~3ull);
            wgpu::CommandBuffer cmd = enc.Finish();
            queue_.Submit(1, &cmd);
        } else {
            // Fallback to WriteBuffer if map fails.
            queue_.WriteBuffer(gpu, 0, bytes.data(), bytes.size());
        }
        ++generation_;
        handle_changed = true;
    }

    data_bytes_ = bytes.size();
    last_upload_bytes_ = bytes.size();
    const auto t1 = std::chrono::steady_clock::now();
    last_upload_cpu_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return handle_changed;
}

} // namespace bamboviz
