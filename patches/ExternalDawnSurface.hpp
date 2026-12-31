// Copyright 2026 BamboUI Contributors
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
// SPDX-License-Identifier: Apache-2.0

#pragma once
// bamboviz patch: public hook allowing an external C++20 Dawn renderer to
// share BamboUI's active WGPUDevice/WGPUQueue/WGPUCommandEncoder and render
// directly into a depth-enabled offscreen target (RGBA8Unorm + Depth32Float)
// composited into the retained UI tree with zero CPU copy.

#include <bamboo/ui/custom_paint.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace bamboo::gpu {

struct ExternalDawnContext {
    void* instance = nullptr;         // WGPUInstance
    void* device = nullptr;           // WGPUDevice (non-owning)
    void* queue = nullptr;            // WGPUQueue (non-owning)
    void* command_encoder = nullptr;  // WGPUCommandEncoder (non-owning, no pass open)
    void* color_view = nullptr;       // WGPUTextureView (RGBA8Unorm, non-owning)
    void* depth_view = nullptr;       // WGPUTextureView (Depth32Float, non-owning)
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t device_generation = 0;
    double now_seconds = 0.0;
    bool has_timestamp_query = false;
    bool depth_enabled = true;
    std::string adapter_name{};
    std::string backend{};
};

class ExternalDawnSurface final : public CustomPaintSource {
public:
    using RecordFn = std::function<bool(const ExternalDawnContext&, std::string* error)>;
    using ShutdownFn = std::function<void()>;

    ExternalDawnSurface() = default;
    ~ExternalDawnSurface() override = default;

    void set_record_callback(RecordFn fn) { m_record = std::move(fn); }
    void set_shutdown_callback(ShutdownFn fn) { m_shutdown = std::move(fn); }
    void set_animated(bool value) { m_animated.store(value, std::memory_order_relaxed); }
    void set_paint_hz(float hz) { m_paint_hz.store(hz, std::memory_order_relaxed); }
    void set_with_depth(bool value) { m_with_depth.store(value, std::memory_order_relaxed); }
    void set_premultiplied(bool value) { m_premultiplied.store(value, std::memory_order_relaxed); }

    void invalidate() const { m_generation.fetch_add(1, std::memory_order_relaxed); }
    [[nodiscard]] bool with_depth() const { return m_with_depth.load(std::memory_order_relaxed); }
    [[nodiscard]] bool premultiplied() const { return m_premultiplied.load(std::memory_order_relaxed); }

    [[nodiscard]] CustomPaintKind kind() const override { return CustomPaintKind::ExternalDawn; }

    [[nodiscard]] uint64_t content_signature(double now_seconds) const override {
        uint64_t sig = m_generation.load(std::memory_order_relaxed);
        if (m_animated.load(std::memory_order_relaxed)) {
            // Use microsecond precision so early wake-ups (e.g. -1 ms in app loop)
            // never collide on the same tick and stall retained-damage scheduling.
            const uint64_t tick = static_cast<uint64_t>(std::max(0.0, now_seconds) * 1e6);
            sig ^= (tick + 0x9e3779b97f4a7c15ull + (sig << 6) + (sig >> 2));
        }
        return sig;
    }

    [[nodiscard]] float paint_hz() const override { return m_paint_hz.load(std::memory_order_relaxed); }
    [[nodiscard]] bool animated() const override { return m_animated.load(std::memory_order_relaxed); }
    [[nodiscard]] bool failed() const override { return m_failed.load(std::memory_order_relaxed); }
    [[nodiscard]] const std::string& error() const override { return m_error; }

    bool record(const ExternalDawnContext& ctx, std::string* error) const {
        if (!m_record) return true;
        std::string local_err;
        const bool ok = m_record(ctx, &local_err);
        if (!ok) {
            m_error = local_err;
            m_failed.store(true, std::memory_order_relaxed);
            if (error) *error = std::move(local_err);
        } else {
            m_error.clear();
            m_failed.store(false, std::memory_order_relaxed);
        }
        return ok;
    }

    void notify_shutdown() const {
        if (m_shutdown) m_shutdown();
    }

private:
    RecordFn m_record{};
    ShutdownFn m_shutdown{};
    mutable std::atomic<uint64_t> m_generation{1};
    std::atomic<bool> m_animated{false};
    std::atomic<float> m_paint_hz{0.0f};
    std::atomic<bool> m_with_depth{true};
    std::atomic<bool> m_premultiplied{false};
    mutable std::atomic<bool> m_failed{false};
    mutable std::string m_error{};
};

} // namespace bamboo::gpu
