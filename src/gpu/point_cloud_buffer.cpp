#include <bamboviz/gpu/point_cloud_buffer.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace bamboviz {

const char* to_string(BufferStrategy strategy) {
    switch (strategy) {
        case BufferStrategy::BufferRecreation: return "BufferRecreation";
        case BufferStrategy::PersistentWriteBuffer: return "PersistentWriteBuffer";
        case BufferStrategy::SyncStagingDoubleBuffer: return "SyncStagingDoubleBuffer";
        case BufferStrategy::SyncStagingTripleBuffer: return "SyncStagingTripleBuffer";
        case BufferStrategy::AsyncStagingDoubleBuffer: return "AsyncStagingDoubleBuffer";
        case BufferStrategy::AsyncStagingTripleBuffer: return "AsyncStagingTripleBuffer";
    }
    return "Unknown";
}

const char* to_string(SlotState state) {
    switch (state) {
        case SlotState::Available: return "Available";
        case SlotState::Mapping: return "Mapping";
        case SlotState::Mapped: return "Mapped";
        case SlotState::Encoding: return "Encoding";
        case SlotState::InFlight: return "InFlight";
        case SlotState::Reusable: return "Reusable";
    }
    return "Unknown";
}

PointCloudBuffer::~PointCloudBuffer() {
    shutdown();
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
    for (auto& s : slots_) s.reset();
    capacity_bytes_ = 0;
    active_slot_ = 0;
    last_used_slot_ = 0;
}

void PointCloudBuffer::shutdown() {
    for (auto& s : slots_) {
        if (s) {
            if (s->staging) s->staging = nullptr;
            if (s->gpu) s->gpu = nullptr;
            s.reset();
        }
    }
    capacity_bytes_ = 0;
    data_bytes_ = 0;
    active_slot_ = 0;
    last_used_slot_ = 0;
    device_ = nullptr;
    queue_ = nullptr;
    instance_ = nullptr;
}

SlotState PointCloudBuffer::slot_state(uint32_t i) const {
    if (i >= ring_count_ || !slots_[i]) return SlotState::Available;
    return static_cast<SlotState>(slots_[i]->state.load(std::memory_order_acquire));
}

wgpu::Buffer PointCloudBuffer::active_buffer() const {
    if (!slots_[active_slot_]) return nullptr;
    return slots_[active_slot_]->gpu;
}

void PointCloudBuffer::poll() {
    if (!instance_) return;
    instance_.ProcessEvents();
    const bool is_async =
        (strategy_ == BufferStrategy::AsyncStagingDoubleBuffer ||
         strategy_ == BufferStrategy::AsyncStagingTripleBuffer);
    if (!is_async) return;

    for (uint32_t i = 0; i < ring_count_; ++i) {
        auto& s = slots_[i];
        if (!s || !s->staging) continue;
        const auto st = static_cast<SlotState>(s->state.load(std::memory_order_acquire));
        if (st == SlotState::Reusable) {
            s->state.store(static_cast<uint8_t>(SlotState::Mapping), std::memory_order_release);
            s->map_ok.store(false, std::memory_order_release);
            auto weak = std::weak_ptr<SlotControl>(s);
            s->staging.MapAsync(
                wgpu::MapMode::Write, 0, capacity_bytes_, wgpu::CallbackMode::AllowProcessEvents,
                [weak](wgpu::MapAsyncStatus status, wgpu::StringView) {
                    if (auto locked = weak.lock()) {
                        const bool ok = (status == wgpu::MapAsyncStatus::Success);
                        locked->map_ok.store(ok, std::memory_order_release);
                        locked->state.store(static_cast<uint8_t>(ok ? SlotState::Mapped : SlotState::Reusable),
                                            std::memory_order_release);
                    }
                });
        } else if (st == SlotState::Available) {
            s->state.store(static_cast<uint8_t>(SlotState::Mapping), std::memory_order_release);
            auto weak = std::weak_ptr<SlotControl>(s);
            s->staging.MapAsync(
                wgpu::MapMode::Write, 0, capacity_bytes_, wgpu::CallbackMode::AllowProcessEvents,
                [weak](wgpu::MapAsyncStatus status, wgpu::StringView) {
                    if (auto locked = weak.lock()) {
                        const bool ok = (status == wgpu::MapAsyncStatus::Success);
                        locked->map_ok.store(ok, std::memory_order_release);
                        locked->state.store(static_cast<uint8_t>(ok ? SlotState::Mapped : SlotState::Available),
                                            std::memory_order_release);
                    }
                });
        }
    }
}

bool PointCloudBuffer::ensure_ring_buffers(uint64_t capacity, uint32_t ring_count) {
    const uint64_t aligned = std::max<uint64_t>(256ull, (capacity + 255ull) & ~255ull);
    const bool need_staging =
        (strategy_ == BufferStrategy::SyncStagingDoubleBuffer ||
         strategy_ == BufferStrategy::SyncStagingTripleBuffer ||
         strategy_ == BufferStrategy::AsyncStagingDoubleBuffer ||
         strategy_ == BufferStrategy::AsyncStagingTripleBuffer);
    const bool is_async =
        (strategy_ == BufferStrategy::AsyncStagingDoubleBuffer ||
         strategy_ == BufferStrategy::AsyncStagingTripleBuffer);

    for (uint32_t i = 0; i < kMaxRing; ++i) slots_[i].reset();

    for (uint32_t i = 0; i < ring_count; ++i) {
        auto sc = std::make_shared<SlotControl>();
        wgpu::BufferDescriptor bd{};
        bd.label = "bamboviz pointcloud storage";
        bd.size = aligned;
        bd.usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst;
        sc->gpu = device_.CreateBuffer(&bd);
        if (!sc->gpu) return false;
        ++total_allocations_;

        if (need_staging) {
            wgpu::BufferDescriptor sd{};
            sd.label = "bamboviz pointcloud staging";
            sd.size = aligned;
            sd.usage = wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::MapWrite;
            // In async mode, create mappedAtCreation=true so slot 0 is immediately writable without waiting!
            sd.mappedAtCreation = is_async;
            sc->staging = device_.CreateBuffer(&sd);
            if (!sc->staging) return false;
            ++total_allocations_;
            sc->state.store(static_cast<uint8_t>(is_async ? SlotState::Mapped : SlotState::Available),
                            std::memory_order_release);
        } else {
            sc->state.store(static_cast<uint8_t>(SlotState::Available), std::memory_order_release);
        }
        slots_[i] = std::move(sc);
    }

    ring_count_ = ring_count;
    capacity_bytes_ = aligned;
    active_slot_ = 0;
    last_used_slot_ = 0;
    ++generation_;
    return true;
}

int32_t PointCloudBuffer::find_ready_async_slot() {
    for (uint32_t off = 1; off <= ring_count_; ++off) {
        const uint32_t idx = (last_used_slot_ + off) % ring_count_;
        if (slots_[idx] &&
            static_cast<SlotState>(slots_[idx]->state.load(std::memory_order_acquire)) == SlotState::Mapped) {
            return int32_t(idx);
        }
    }
    return -1;
}

bool PointCloudBuffer::upload(std::span<const uint8_t> bytes,
                              uint64_t required_capacity_bytes,
                              bool* out_uploaded) {
    if (out_uploaded) *out_uploaded = false;
    if (!device_ || !queue_ || bytes.empty()) return false;
    const auto t0 = std::chrono::steady_clock::now();

    const uint64_t desired = std::max<uint64_t>(bytes.size(), required_capacity_bytes);
    const uint64_t copy_bytes = (bytes.size() + 3ull) & ~3ull;
    bool handle_changed = false;

    if (strategy_ == BufferStrategy::BufferRecreation) {
        ensure_ring_buffers(desired, 1);
        handle_changed = true;
        queue_.WriteBuffer(slots_[0]->gpu, 0, bytes.data(), bytes.size());
        active_slot_ = 0;
    } else if (strategy_ == BufferStrategy::PersistentWriteBuffer) {
        if (!slots_[0] || capacity_bytes_ < desired || ring_count_ != 1) {
            ensure_ring_buffers(desired, 1);
            handle_changed = true;
        }
        queue_.WriteBuffer(slots_[0]->gpu, 0, bytes.data(), bytes.size());
        active_slot_ = 0;
    } else if (strategy_ == BufferStrategy::SyncStagingDoubleBuffer ||
               strategy_ == BufferStrategy::SyncStagingTripleBuffer) {
        const uint32_t target_ring =
            strategy_ == BufferStrategy::SyncStagingDoubleBuffer ? 2u : 3u;
        if (!slots_[0] || !slots_[0]->staging || capacity_bytes_ < desired ||
            ring_count_ != target_ring) {
            ensure_ring_buffers(desired, target_ring);
            handle_changed = true;
        }
        active_slot_ = (active_slot_ + 1u) % ring_count_;
        auto& slot = slots_[active_slot_];
        slot->state.store(static_cast<uint8_t>(SlotState::Mapping), std::memory_order_release);

        bool mapped = false;
        auto mf = slot->staging.MapAsync(
            wgpu::MapMode::Write, 0, capacity_bytes_, wgpu::CallbackMode::WaitAnyOnly,
            [&](wgpu::MapAsyncStatus s, wgpu::StringView) {
                mapped = (s == wgpu::MapAsyncStatus::Success);
            });
        instance_.WaitAny(mf, UINT64_MAX);
        if (mapped) {
            slot->state.store(static_cast<uint8_t>(SlotState::Mapped), std::memory_order_release);
            void* ptr = slot->staging.GetMappedRange(0, capacity_bytes_);
            if (ptr) std::memcpy(ptr, bytes.data(), bytes.size());
            slot->staging.Unmap();
            slot->state.store(static_cast<uint8_t>(SlotState::Encoding), std::memory_order_release);
            wgpu::CommandEncoder enc = device_.CreateCommandEncoder();
            enc.CopyBufferToBuffer(slot->staging, 0, slot->gpu, 0, std::min(copy_bytes, capacity_bytes_));
            wgpu::CommandBuffer cmd = enc.Finish();
            queue_.Submit(1, &cmd);
            slot->state.store(static_cast<uint8_t>(SlotState::Available), std::memory_order_release);
        } else {
            queue_.WriteBuffer(slot->gpu, 0, bytes.data(), bytes.size());
            slot->state.store(static_cast<uint8_t>(SlotState::Available), std::memory_order_release);
        }
        ++generation_;
        handle_changed = true;
    } else {
        // True non-blocking Async Staging Double/Triple Buffer.
        const uint32_t target_ring =
            strategy_ == BufferStrategy::AsyncStagingDoubleBuffer ? 2u : 3u;
        if (!slots_[0] || !slots_[0]->staging || capacity_bytes_ < desired ||
            ring_count_ != target_ring) {
            ensure_ring_buffers(desired, target_ring);
            handle_changed = true;
        }
        poll();
        const int32_t ready = find_ready_async_slot();
        if (ready < 0) {
            // Do NOT block and do NOT allocate unboundedly — skip safely!
            ++busy_skipped_uploads_;
            last_upload_bytes_ = 0;
            last_upload_cpu_ms_ = 0.0;
            last_upload_occurred_ = false;
            return false;
        }

        auto& slot = slots_[uint32_t(ready)];
        last_used_slot_ = uint32_t(ready);
        active_slot_ = uint32_t(ready);

        void* ptr = slot->staging.GetMappedRange(0, capacity_bytes_);
        if (ptr) {
            std::memcpy(ptr, bytes.data(), bytes.size());
        }
        slot->staging.Unmap();
        slot->state.store(static_cast<uint8_t>(SlotState::Encoding), std::memory_order_release);

        wgpu::CommandEncoder enc = device_.CreateCommandEncoder();
        enc.CopyBufferToBuffer(slot->staging, 0, slot->gpu, 0, std::min(copy_bytes, capacity_bytes_));
        wgpu::CommandBuffer cmd = enc.Finish();
        queue_.Submit(1, &cmd);

        slot->state.store(static_cast<uint8_t>(SlotState::InFlight), std::memory_order_release);
        auto weak = std::weak_ptr<SlotControl>(slot);
        queue_.OnSubmittedWorkDone(
            wgpu::CallbackMode::AllowProcessEvents,
            [weak](wgpu::QueueWorkDoneStatus, wgpu::StringView) {
                if (auto locked = weak.lock()) {
                    locked->state.store(static_cast<uint8_t>(SlotState::Reusable),
                                        std::memory_order_release);
                }
            });

        ++generation_;
        handle_changed = true;
    }

    data_bytes_ = bytes.size();
    last_upload_bytes_ = bytes.size();
    last_upload_occurred_ = true;
    if (out_uploaded) *out_uploaded = true;
    const auto t1 = std::chrono::steady_clock::now();
    last_upload_cpu_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return handle_changed;
}

} // namespace bamboviz
