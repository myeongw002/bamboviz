#include <bamboviz/scene/point_cloud.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>

namespace bamboviz {

const char* to_string(PointLayout layout) {
    switch (layout) {
        case PointLayout::XYZ: return "XYZ";
        case PointLayout::XYZI: return "XYZI";
        case PointLayout::XYZRGB: return "XYZRGB";
        case PointLayout::Padded32B: return "Padded32B";
    }
    return "Unknown";
}

const char* to_string(PointDistribution dist) {
    switch (dist) {
        case PointDistribution::UniformRandom: return "UniformRandom";
        case PointDistribution::LiDARRadial: return "LiDARRadial";
        case PointDistribution::GroundPlane: return "GroundPlane";
        case PointDistribution::Indoor: return "Indoor";
        case PointDistribution::HighOverdraw: return "HighOverdraw";
    }
    return "Unknown";
}

uint32_t layout_stride_bytes(PointLayout layout) {
    switch (layout) {
        case PointLayout::XYZ: return 12u;
        case PointLayout::XYZI: return 16u;
        case PointLayout::XYZRGB: return 16u;
        case PointLayout::Padded32B: return 32u;
    }
    return 16u;
}

uint32_t layout_stride_words(PointLayout layout) {
    return layout_stride_bytes(layout) / 4u;
}

namespace {

inline uint32_t pack_rgb(float r, float g, float b) {
    const auto ir = static_cast<uint32_t>(std::clamp(r, 0.0f, 1.0f) * 255.0f);
    const auto ig = static_cast<uint32_t>(std::clamp(g, 0.0f, 1.0f) * 255.0f);
    const auto ib = static_cast<uint32_t>(std::clamp(b, 0.0f, 1.0f) * 255.0f);
    return (ir << 16u) | (ig << 8u) | ib;
}

inline void write_point(uint8_t* dst, PointLayout layout, float x, float y, float z,
                        float intensity, uint32_t rgb) {
    std::memcpy(dst + 0, &x, 4);
    std::memcpy(dst + 4, &y, 4);
    std::memcpy(dst + 8, &z, 4);
    switch (layout) {
        case PointLayout::XYZ:
            break;
        case PointLayout::XYZI:
            std::memcpy(dst + 12, &intensity, 4);
            break;
        case PointLayout::XYZRGB:
            std::memcpy(dst + 12, &rgb, 4);
            break;
        case PointLayout::Padded32B: {
            const uint32_t pad = 0u;
            std::memcpy(dst + 12, &pad, 4);
            std::memcpy(dst + 16, &intensity, 4);
            std::memcpy(dst + 20, &pad, 4);
            std::memcpy(dst + 24, &pad, 4);
            std::memcpy(dst + 28, &pad, 4);
            break;
        }
    }
}

} // namespace

SyntheticCloud SyntheticPointCloudGenerator::generate(uint32_t point_count,
                                                      PointLayout layout,
                                                      PointDistribution distribution,
                                                      uint32_t seed) {
    const auto t0 = std::chrono::steady_clock::now();

    SyntheticCloud cloud;
    cloud.point_count = point_count;
    cloud.layout = layout;
    cloud.distribution = distribution;
    cloud.stride_bytes = layout_stride_bytes(layout);
    cloud.bytes.resize(size_t(point_count) * cloud.stride_bytes);

    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    std::uniform_real_distribution<float> um11(-1.0f, 1.0f);
    std::uniform_real_distribution<float> uangle(0.0f, 6.283185307f);
    std::normal_distribution<float> noise(0.0f, 0.04f);

    float min_z = std::numeric_limits<float>::max();
    float max_z = std::numeric_limits<float>::lowest();

    uint8_t* base = cloud.bytes.data();
    for (uint32_t i = 0; i < point_count; ++i) {
        float x = 0.0f, y = 0.0f, z = 0.0f, intensity = 0.5f;

        switch (distribution) {
            case PointDistribution::UniformRandom: {
                x = um11(rng) * 15.0f;
                y = um11(rng) * 15.0f;
                z = u01(rng) * 5.0f - 0.5f;
                intensity = std::clamp((z + 0.5f) / 5.0f, 0.0f, 1.0f);
                break;
            }
            case PointDistribution::LiDARRadial: {
                // Simulate 64-channel spinning LiDAR rings with slight terrain/building relief.
                const uint32_t ring = i & 63u;
                const float elev = -0.26f + (float(ring) / 63.0f) * 0.56f; // -15 deg to +17 deg
                const float az = uangle(rng);
                float range = 2.0f + u01(rng) * 28.0f;
                if (elev < -0.02f) {
                    const float ground_r = -1.6f / std::sin(elev);
                    if (ground_r > 1.5f && ground_r < 32.0f) {
                        range = ground_r + noise(rng);
                    }
                }
                x = range * std::cos(elev) * std::cos(az);
                y = range * std::cos(elev) * std::sin(az);
                z = range * std::sin(elev) + 1.6f;
                intensity = std::clamp(1.0f - range / 32.0f, 0.0f, 1.0f);
                break;
            }
            case PointDistribution::GroundPlane: {
                x = um11(rng) * 20.0f;
                y = um11(rng) * 20.0f;
                z = noise(rng) * 0.5f + 0.05f * std::sin(x * 0.5f) * std::cos(y * 0.5f);
                intensity = std::clamp(0.5f + z * 2.0f, 0.0f, 1.0f);
                break;
            }
            case PointDistribution::Indoor: {
                // Box room (12m x 12m x 3.2m) with floor, ceiling, 4 walls, and interior pillar.
                const uint32_t face = i % 6u;
                const float a = um11(rng) * 6.0f;
                const float b = um11(rng) * 6.0f;
                const float h = u01(rng) * 3.2f;
                if (face == 0) { x = a; y = b; z = 0.0f + noise(rng) * 0.2f; }
                else if (face == 1) { x = a; y = b; z = 3.2f + noise(rng) * 0.2f; }
                else if (face == 2) { x = -6.0f; y = b; z = h; }
                else if (face == 3) { x = 6.0f; y = b; z = h; }
                else if (face == 4) { x = a; y = -6.0f; z = h; }
                else { x = a; y = 6.0f; z = h; }
                intensity = std::clamp(z / 3.2f, 0.0f, 1.0f);
                break;
            }
            case PointDistribution::HighOverdraw: {
                // Tightly clustered cloud at origin causing heavy fragment overdraw.
                x = noise(rng) * 6.0f;
                y = noise(rng) * 6.0f;
                z = 1.0f + noise(rng) * 6.0f;
                intensity = std::clamp(0.5f + z * 0.4f, 0.0f, 1.0f);
                break;
            }
        }

        min_z = std::min(min_z, z);
        max_z = std::max(max_z, z);
        const uint32_t rgb = pack_rgb(
            std::clamp(0.5f + x * 0.03f, 0.0f, 1.0f),
            std::clamp(0.5f + y * 0.03f, 0.0f, 1.0f),
            intensity);

        write_point(base + size_t(i) * cloud.stride_bytes, layout, x, y, z, intensity, rgb);
    }

    cloud.min_z = point_count > 0 ? min_z : -1.0f;
    cloud.max_z = point_count > 0 ? max_z : 1.0f;

    const auto t1 = std::chrono::steady_clock::now();
    cloud.generation_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return cloud;
}

void SyntheticPointCloudGenerator::update_frame(SyntheticCloud& cloud,
                                                  uint32_t frame_index,
                                                  float phase) {
    // Cheap deterministic update of the first N points (simulating incoming scan delta).
    const uint32_t stride = cloud.stride_bytes;
    uint8_t* base = cloud.bytes.data();
    const uint32_t step = std::max(1u, cloud.point_count / 1024u);
    const float dz = 0.005f * std::sin(phase + float(frame_index) * 0.1f);
    for (uint32_t i = 0; i < cloud.point_count; i += step) {
        float z = 0.0f;
        std::memcpy(&z, base + size_t(i) * stride + 8, 4);
        z += dz;
        std::memcpy(base + size_t(i) * stride + 8, &z, 4);
    }
}

std::vector<LineVertex> SyntheticPointCloudGenerator::build_grid_and_axes(float half_extent,
                                                                          float step,
                                                                          float axis_length) {
    std::vector<LineVertex> v;
    const int n = static_cast<int>(std::round(half_extent / step));
    v.reserve(size_t(n * 2 + 1) * 4 + 6);

    for (int i = -n; i <= n; ++i) {
        const float p = float(i) * step;
        const bool major = (i % 5 == 0);
        const float c = major ? 0.36f : 0.22f;
        const float a = major ? 0.90f : 0.65f;
        // Skip center lines where axes overlap near origin only marginally; keep full grid for clarity.
        v.push_back({-half_extent, p, 0.0f, c, c, c, a});
        v.push_back({ half_extent, p, 0.0f, c, c, c, a});
        v.push_back({p, -half_extent, 0.0f, c, c, c, a});
        v.push_back({p,  half_extent, 0.0f, c, c, c, a});
    }

    // XYZ Axes (ROS2 right-handed Z-up): X=Red, Y=Green, Z=Blue (slightly lifted off Z=0)
    const float z0 = 0.01f;
    v.push_back({0.0f, 0.0f, z0, 1.0f, 0.15f, 0.15f, 1.0f});
    v.push_back({axis_length, 0.0f, z0, 1.0f, 0.15f, 0.15f, 1.0f});
    v.push_back({0.0f, 0.0f, z0, 0.15f, 1.0f, 0.15f, 1.0f});
    v.push_back({0.0f, axis_length, z0, 0.15f, 1.0f, 0.15f, 1.0f});
    v.push_back({0.0f, 0.0f, z0, 0.20f, 0.45f, 1.0f, 1.0f});
    v.push_back({0.0f, 0.0f, z0 + axis_length, 0.20f, 0.45f, 1.0f, 1.0f});

    return v;
}

} // namespace bamboviz
