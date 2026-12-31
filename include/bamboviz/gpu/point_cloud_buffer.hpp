#pragma once

#include <dawn/webgpu_cpp.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace bamboviz {

enum class BufferStrategy : uint8_t {
    BufferRecreation = 0,
    PersistentWriteBuffer = 1,
    SyncStagingDoubleBuffer = 2,
    SyncStagingTripleBuffer = 3,
    AsyncStagingDoubleBuffer = 4,
    AsyncStagingTripleBuffer = 5,
};

[[nodiscard]] const char* to_string(BufferStrategy strategy);

// Explicit state machine for staging ring slots.
enum class SlotState : uint8_t {
    Available = 0,  // Ready to begin MapAsync(Write)
    Mapping = 1,    // MapAsync(Write) issued, awaiting callback
    Mapped = 2,     // Staging buffer mapped and writable on CPU
    Encoding = 3,   // Copying staging -> GPU buffer
    InFlight = 4,   // Submitted to GPU queue, awaiting OnSubmittedWorkDone
    Reusable = 5,   // GPU work completed; ready to transition back to Available
};

[[nodiscard]] const char* to_string(SlotState state);

// Manages GPU storage buffer(s) for point cloud data with selectable sync/async upload strategies.
// Async modes NEVER call WaitAny(..., UINT64_MAX) and NEVER overwrite InFlight slots.
// On any failure or busy-skip, active_slot_, active_buffer(), and capacity_bytes_ remain intact.
class PointCloudBuffer {
public:
    PointCloudBuffer() = default;
    ~PointCloudBuffer();

    void init(wgpu::Instance instance, wgpu::Device device, wgpu::Queue queue,
              BufferStrategy strategy = BufferStrategy::SyncStagingDoubleBuffer);
    void set_strategy(BufferStrategy strategy);
    void shutdown();

    // Non-blocking poll to advance Mapping/InFlight slots into Mapped/Reusable.
    void poll();

    // Uploads raw bytes. Returns true if the active buffer handle changed (bind group must rebuild).
    // Sets `out_uploaded` if bytes were actually uploaded and committed into the active slot.
    // Sets `out_alloc_failed` if buffer allocation failed (previous active buffer preserved).
    bool upload(std::span<const uint8_t> bytes,
                uint64_t required_capacity_bytes = 0,
                bool* out_uploaded = nullptr,
                bool* out_alloc_failed = nullptr);

    // Deterministic fault-injection hooks for correctness testing (disabled by default).
    void set_force_next_fail(bool v) { force_next_fail_ = v; }
    void set_force_next_busy(bool v) { force_next_busy_ = v; }

    [[nodiscard]] wgpu::Buffer active_buffer() const;
    [[nodiscard]] uint64_t capacity_bytes() const { return capacity_bytes_; }
    [[nodiscard]] uint64_t data_bytes() const { return data_bytes_; }
    [[nodiscard]] BufferStrategy strategy() const { return strategy_; }
    [[nodiscard]] uint64_t total_allocations() const { return total_allocations_; }
    [[nodiscard]] uint64_t buffer_recreations() const { return buffer_recreations_; }
    [[nodiscard]] uint64_t upload_attempts() const { return upload_attempts_; }
    [[nodiscard]] uint64_t successful_uploads() const { return successful_uploads_; }
    [[nodiscard]] uint64_t busy_skipped_uploads() const { return busy_skipped_uploads_; }
    [[nodiscard]] uint64_t allocation_failures() const { return allocation_failures_; }
    [[nodiscard]] uint64_t last_upload_bytes() const { return last_upload_bytes_; }
    [[nodiscard]] double last_upload_cpu_ms() const { return last_upload_cpu_ms_; }
    [[nodiscard]] bool last_upload_occurred() const { return last_upload_occurred_; }
    [[nodiscard]] uint64_t generation() const { return generation_; }
    [[nodiscard]] uint32_t active_buffer_count() const;
    [[nodiscard]] uint64_t pending_callback_count() const {
        return pending_callbacks_->load(std::memory_order_acquire);
    }
    [[nodiscard]] SlotState slot_state(uint32_t i) const;

    void reset_frame_counters() {
        last_upload_bytes_ = 0;
        last_upload_cpu_ms_ = 0.0;
        last_upload_occurred_ = false;
    }

private:
    struct SlotControl {
        std::atomic<uint8_t> state{static_cast<uint8_t>(SlotState::Available)};
        std::atomic<bool> map_ok{false};
        wgpu::Buffer gpu{};
        wgpu::Buffer staging{};
        uint64_t capacity_bytes = 0;
    };

    bool ensure_ring_buffers(uint64_t capacity, uint32_t ring_count,
                             std::array<std::shared_ptr<SlotControl>, 3>& out_slots,
                             uint64_t& out_aligned);
    int32_t find_ready_async_slot();

    wgpu::Instance instance_{};
    wgpu::Device device_{};
    wgpu::Queue queue_{};
    BufferStrategy strategy_ = BufferStrategy::SyncStagingDoubleBuffer;

    static constexpr uint32_t kMaxRing = 3;
    std::array<std::shared_ptr<SlotControl>, kMaxRing> slots_{};
    std::shared_ptr<std::atomic<uint64_t>> pending_callbacks_{std::make_shared<std::atomic<uint64_t>>(0)};
    uint32_t ring_count_ = 1;
    uint32_t active_slot_ = 0;
    uint32_t last_used_slot_ = 0;

    uint64_t capacity_bytes_ = 0;
    uint64_t data_bytes_ = 0;
    uint64_t total_allocations_ = 0;
    uint64_t buffer_recreations_ = 0;
    uint64_t upload_attempts_ = 0;
    uint64_t successful_uploads_ = 0;
    uint64_t busy_skipped_uploads_ = 0;
    uint64_t allocation_failures_ = 0;
    uint64_t last_upload_bytes_ = 0;
    double last_upload_cpu_ms_ = 0.0;
    bool last_upload_occurred_ = false;
    uint64_t generation_ = 0;

    bool force_next_fail_ = false;
    bool force_next_busy_ = false;
};

} // namespace bamboviz
