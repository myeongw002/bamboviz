#include <bamboviz/gpu/gpu_context.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace bamboviz {

namespace {
std::mutex g_err_mutex;
std::string g_last_error;
std::atomic<uint64_t> g_uncaptured_errors{0};

std::string sv_to_string(wgpu::StringView sv) {
    if (!sv.data || sv.length == 0) return {};
    return std::string(sv.data, sv.length);
}

const char* backend_to_string(wgpu::BackendType bt) {
    switch (bt) {
        case wgpu::BackendType::Vulkan: return "Vulkan";
        case wgpu::BackendType::D3D12: return "D3D12";
        case wgpu::BackendType::Metal: return "Metal";
        case wgpu::BackendType::OpenGL: return "OpenGL";
        case wgpu::BackendType::OpenGLES: return "OpenGLES";
        case wgpu::BackendType::Null: return "Null";
        default: return "Unknown";
    }
}

const char* adapter_type_to_string(wgpu::AdapterType at) {
    switch (at) {
        case wgpu::AdapterType::DiscreteGPU: return "DiscreteGPU";
        case wgpu::AdapterType::IntegratedGPU: return "IntegratedGPU";
        case wgpu::AdapterType::CPU: return "CPU";
        default: return "Unknown";
    }
}

} // namespace

StandaloneGpuContext::~StandaloneGpuContext() {
    shutdown();
}

uint64_t StandaloneGpuContext::validation_error_count() const {
    return g_uncaptured_errors.load(std::memory_order_relaxed);
}

void StandaloneGpuContext::reset_error_count() {
    g_uncaptured_errors.store(0, std::memory_order_relaxed);
}

std::string StandaloneGpuContext::last_error() const {
    std::lock_guard<std::mutex> lock(g_err_mutex);
    return g_last_error;
}

bool StandaloneGpuContext::init(bool prefer_discrete, std::string* error) {
    shutdown();
    validation_errors_.store(0, std::memory_order_relaxed);
    g_uncaptured_errors.store(0, std::memory_order_relaxed);

    wgpu::InstanceFeatureName inst_features[] = {wgpu::InstanceFeatureName::TimedWaitAny};
    wgpu::InstanceLimits inst_limits{};
    inst_limits.timedWaitAnyMaxCount = 16;
    wgpu::InstanceDescriptor inst_desc{};
    inst_desc.requiredFeatureCount = 1;
    inst_desc.requiredFeatures = inst_features;
    inst_desc.requiredLimits = &inst_limits;

    instance_ = wgpu::CreateInstance(&inst_desc);
    if (!instance_) {
        if (error) *error = "Failed to create Dawn wgpu::Instance";
        return false;
    }

    wgpu::RequestAdapterOptions opts{};
    opts.backendType = wgpu::BackendType::Vulkan;
    opts.powerPreference = prefer_discrete ? wgpu::PowerPreference::HighPerformance
                                           : wgpu::PowerPreference::LowPower;

    bool adapter_done = false;
    std::string adapter_err;
    auto af = instance_.RequestAdapter(
        &opts, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::RequestAdapterStatus status, wgpu::Adapter a, wgpu::StringView msg) {
            if (status == wgpu::RequestAdapterStatus::Success) {
                adapter_ = std::move(a);
            } else {
                adapter_err = sv_to_string(msg);
            }
            adapter_done = true;
        });
    instance_.WaitAny(af, UINT64_MAX);
    if (!adapter_done || !adapter_) {
        if (error) *error = "Failed to acquire Vulkan WebGPU adapter: " + adapter_err;
        return false;
    }

    wgpu::AdapterInfo info{};
    if (adapter_.GetInfo(&info) == wgpu::Status::Success) {
        metadata_.name = sv_to_string(info.device);
        metadata_.vendor = sv_to_string(info.vendor);
        metadata_.description = sv_to_string(info.description);
        metadata_.backend = backend_to_string(info.backendType);
        metadata_.adapter_type = adapter_type_to_string(info.adapterType);
        metadata_.is_hardware_gpu =
            (info.adapterType == wgpu::AdapterType::DiscreteGPU ||
             info.adapterType == wgpu::AdapterType::IntegratedGPU);
    }

    wgpu::Limits supported{};
    adapter_.GetLimits(&supported);
    wgpu::Limits req_limits{};
    constexpr uint64_t kDesiredStorage = 512ull * 1024ull * 1024ull;
    constexpr uint64_t kDesiredMaxBuf = 1024ull * 1024ull * 1024ull;
    req_limits.maxStorageBufferBindingSize = std::min(supported.maxStorageBufferBindingSize, kDesiredStorage);
    req_limits.maxBufferSize = std::min(supported.maxBufferSize, kDesiredMaxBuf);

    std::vector<wgpu::FeatureName> features;
    if (bool(adapter_.HasFeature(wgpu::FeatureName::TimestampQuery))) {
        features.push_back(wgpu::FeatureName::TimestampQuery);
        metadata_.has_timestamp_query = true;
    }

    wgpu::DeviceDescriptor dev_desc{};
    dev_desc.label = "bamboviz standalone device";
    dev_desc.requiredFeatures = features.data();
    dev_desc.requiredFeatureCount = features.size();
    dev_desc.requiredLimits = &req_limits;
    dev_desc.SetUncapturedErrorCallback(
        [](const wgpu::Device&, wgpu::ErrorType type, wgpu::StringView msg) {
            g_uncaptured_errors.fetch_add(1, std::memory_order_relaxed);
            std::string text = sv_to_string(msg);
            {
                std::lock_guard<std::mutex> lock(g_err_mutex);
                g_last_error = text;
            }
            std::fprintf(stderr, "[bamboviz WebGPU Error %d] %s\n", int(type), text.c_str());
        });

    bool dev_done = false;
    std::string dev_err;
    auto df = adapter_.RequestDevice(
        &dev_desc, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::RequestDeviceStatus status, wgpu::Device d, wgpu::StringView msg) {
            if (status == wgpu::RequestDeviceStatus::Success) {
                device_ = std::move(d);
            } else {
                dev_err = sv_to_string(msg);
            }
            dev_done = true;
        });
    instance_.WaitAny(df, UINT64_MAX);
    if (!dev_done || !device_) {
        if (error) *error = "Failed to create Dawn device: " + dev_err;
        return false;
    }

    wgpu::Limits active_limits{};
    device_.GetLimits(&active_limits);
    metadata_.max_storage_buffer_binding_size = active_limits.maxStorageBufferBindingSize;
    metadata_.max_buffer_size = active_limits.maxBufferSize;
    queue_ = device_.GetQueue();
    return true;
}

void StandaloneGpuContext::shutdown() {
    queue_ = nullptr;
    if (device_) {
        device_.Destroy();
        device_ = nullptr;
    }
    adapter_ = nullptr;
    instance_ = nullptr;
}

void StandaloneGpuContext::wait_idle() const {
    if (!queue_ || !instance_) return;
    bool done = false;
    auto f = queue_.OnSubmittedWorkDone(
        wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::QueueWorkDoneStatus, wgpu::StringView) { done = true; });
    instance_.WaitAny(f, UINT64_MAX);
}

std::vector<uint8_t> StandaloneGpuContext::read_texture_rgba8(const wgpu::Texture& tex,
                                                              uint32_t width,
                                                              uint32_t height,
                                                              bool swap_bgra) const {
    std::vector<uint8_t> out;
    if (!device_ || !tex || width == 0 || height == 0) return out;
    const uint64_t bytes_per_row = ((uint64_t(width) * 4u + 255u) / 256u) * 256u;
    const uint64_t buf_size = bytes_per_row * height;

    wgpu::BufferDescriptor bd{};
    bd.size = buf_size;
    bd.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead;
    wgpu::Buffer readback = device_.CreateBuffer(&bd);
    if (!readback) return out;

    wgpu::CommandEncoder enc = device_.CreateCommandEncoder();
    wgpu::TexelCopyTextureInfo src{};
    src.texture = tex;
    src.mipLevel = 0;
    src.origin = {0, 0, 0};
    src.aspect = wgpu::TextureAspect::All;
    wgpu::TexelCopyBufferInfo dst{};
    dst.buffer = readback;
    dst.layout.bytesPerRow = uint32_t(bytes_per_row);
    dst.layout.rowsPerImage = height;
    wgpu::Extent3D ext{width, height, 1};
    enc.CopyTextureToBuffer(&src, &dst, &ext);
    wgpu::CommandBuffer cmd = enc.Finish();
    queue_.Submit(1, &cmd);

    bool ok = false;
    auto mf = readback.MapAsync(
        wgpu::MapMode::Read, 0, buf_size, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::MapAsyncStatus s, wgpu::StringView) { ok = (s == wgpu::MapAsyncStatus::Success); });
    instance_.WaitAny(mf, UINT64_MAX);
    if (!ok) return out;

    const auto* mapped = static_cast<const uint8_t*>(readback.GetConstMappedRange(0, buf_size));
    if (!mapped) {
        readback.Unmap();
        return out;
    }

    out.resize(size_t(width) * size_t(height) * 4u);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* src_row = mapped + size_t(y) * bytes_per_row;
        uint8_t* dst_row = out.data() + size_t(y) * size_t(width) * 4u;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t c0 = src_row[x * 4 + 0];
            const uint8_t c1 = src_row[x * 4 + 1];
            const uint8_t c2 = src_row[x * 4 + 2];
            const uint8_t c3 = src_row[x * 4 + 3];
            dst_row[x * 4 + 0] = swap_bgra ? c2 : c0;
            dst_row[x * 4 + 1] = c1;
            dst_row[x * 4 + 2] = swap_bgra ? c0 : c2;
            dst_row[x * 4 + 3] = c3;
        }
    }
    readback.Unmap();
    return out;
}

std::vector<uint8_t> StandaloneGpuContext::read_buffer(const wgpu::Buffer& buf, uint64_t size) const {
    std::vector<uint8_t> out;
    if (!device_ || !buf || size == 0) return out;

    const uint64_t aligned_size = (size + 3ull) & ~3ull;
    wgpu::BufferDescriptor bd{};
    bd.size = aligned_size;
    bd.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead;
    wgpu::Buffer readback = device_.CreateBuffer(&bd);
    if (!readback) return out;

    wgpu::CommandEncoder enc = device_.CreateCommandEncoder();
    enc.CopyBufferToBuffer(buf, 0, readback, 0, aligned_size);
    wgpu::CommandBuffer cmd = enc.Finish();
    queue_.Submit(1, &cmd);

    bool ok = false;
    auto mf = readback.MapAsync(
        wgpu::MapMode::Read, 0, aligned_size, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::MapAsyncStatus s, wgpu::StringView) { ok = (s == wgpu::MapAsyncStatus::Success); });
    instance_.WaitAny(mf, UINT64_MAX);
    if (!ok) return out;

    const auto* mapped = static_cast<const uint8_t*>(readback.GetConstMappedRange(0, aligned_size));
    if (mapped) {
        out.assign(mapped, mapped + size);
    }
    readback.Unmap();
    return out;
}

// ── GpuTimer ────────────────────────────────────────────────────────────────

bool GpuTimer::init(wgpu::Instance instance, wgpu::Device device, uint32_t max_pairs) {
    shutdown();
    if (!instance || !device || max_pairs == 0) return false;
    if (!bool(device.HasFeature(wgpu::FeatureName::TimestampQuery))) {
        supported_ = false;
        return false;
    }

    instance_ = instance;
    device_ = device;
    pair_count_ = max_pairs;

    wgpu::QuerySetDescriptor qd{};
    qd.label = "bamboviz timestamp queries";
    qd.type = wgpu::QueryType::Timestamp;
    qd.count = pair_count_ * 2;
    query_set_ = device.CreateQuerySet(&qd);
    if (!query_set_) return false;

    const uint64_t bytes = uint64_t(pair_count_ * 2) * sizeof(uint64_t);
    wgpu::BufferDescriptor rbd{};
    rbd.size = bytes;
    rbd.usage = wgpu::BufferUsage::QueryResolve | wgpu::BufferUsage::CopySrc;
    resolve_buf_ = device.CreateBuffer(&rbd);

    wgpu::BufferDescriptor mbd{};
    mbd.size = bytes;
    mbd.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead;
    readback_buf_ = device.CreateBuffer(&mbd);

    supported_ = bool(resolve_buf_) && bool(readback_buf_);
    return supported_;
}

void GpuTimer::shutdown() {
    readback_buf_ = nullptr;
    resolve_buf_ = nullptr;
    query_set_ = nullptr;
    device_ = nullptr;
    instance_ = nullptr;
    supported_ = false;
    pair_count_ = 0;
}

void GpuTimer::fill_pass_timestamps(wgpu::PassTimestampWrites& out, uint32_t pair_index) const {
    if (!supported_ || pair_index >= pair_count_) return;
    out.querySet = query_set_;
    out.beginningOfPassWriteIndex = pair_index * 2;
    out.endOfPassWriteIndex = pair_index * 2 + 1;
}

void GpuTimer::resolve(wgpu::CommandEncoder encoder, uint32_t pair_index) {
    if (!supported_ || !encoder || pair_index >= pair_count_) return;
    const uint32_t first = pair_index * 2;
    const uint64_t offset = uint64_t(first) * sizeof(uint64_t);
    const uint64_t bytes = 2 * sizeof(uint64_t);
    encoder.ResolveQuerySet(query_set_, first, 2, resolve_buf_, offset);
    encoder.CopyBufferToBuffer(resolve_buf_, offset, readback_buf_, offset, bytes);
}

double GpuTimer::read_elapsed_ms(wgpu::Instance instance, wgpu::Queue queue, uint32_t pair_index) {
    if (!supported_ || !instance || !queue || pair_index >= pair_count_) return -1.0;
    const uint64_t offset = uint64_t(pair_index * 2) * sizeof(uint64_t);
    const uint64_t bytes = 2 * sizeof(uint64_t);
    bool ok = false;
    auto mf = readback_buf_.MapAsync(
        wgpu::MapMode::Read, offset, bytes, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::MapAsyncStatus s, wgpu::StringView) { ok = (s == wgpu::MapAsyncStatus::Success); });
    instance.WaitAny(mf, UINT64_MAX);
    if (!ok) return -1.0;

    uint64_t ts[2] = {0, 0};
    const auto* mapped = readback_buf_.GetConstMappedRange(offset, bytes);
    if (mapped) {
        std::memcpy(ts, mapped, sizeof(ts));
    }
    readback_buf_.Unmap();
    if (ts[1] < ts[0]) return -1.0;
    return double(ts[1] - ts[0]) * 1e-6; // ns -> ms
}

} // namespace bamboviz
