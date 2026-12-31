#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bamboviz {

enum class PointLayout : uint8_t {
    XYZ = 0,        // 12 bytes: float x, y, z
    XYZI = 1,       // 16 bytes: float x, y, z, intensity
    XYZRGB = 2,     // 16 bytes: float x, y, z, uint32 packed 0x00RRGGBB
    Padded32B = 3,  // 32 bytes: float x, y, z, pad0, intensity, pad1, pad2, pad3
};

enum class PointDistribution : uint8_t {
    UniformRandom = 0,
    LiDARRadial = 1,
    GroundPlane = 2,
    Indoor = 3,
    HighOverdraw = 4,
};

[[nodiscard]] const char* to_string(PointLayout layout);
[[nodiscard]] const char* to_string(PointDistribution dist);
[[nodiscard]] uint32_t layout_stride_bytes(PointLayout layout);
[[nodiscard]] uint32_t layout_stride_words(PointLayout layout);

struct SyntheticCloud {
    std::vector<uint8_t> bytes{};
    uint32_t point_count = 0;
    PointLayout layout = PointLayout::XYZI;
    PointDistribution distribution = PointDistribution::LiDARRadial;
    uint32_t stride_bytes = 16;
    float min_z = -2.0f;
    float max_z = 4.0f;
    double generation_ms = 0.0;

    [[nodiscard]] size_t size_bytes() const { return bytes.size(); }
};

struct LineVertex {
    float x, y, z;
    float r, g, b, a;
};

class SyntheticPointCloudGenerator {
public:
    static SyntheticCloud generate(uint32_t point_count,
                                   PointLayout layout,
                                   PointDistribution distribution,
                                   uint32_t seed = 42u);

    // Mutates a small subset / wave offset in-place to simulate dynamic sensor frames.
    static void update_frame(SyntheticCloud& cloud, uint32_t frame_index, float phase);

    // Builds Ground Grid (Z=0) and XYZ Coordinate Axis line lists.
    static std::vector<LineVertex> build_grid_and_axes(float half_extent = 20.0f,
                                                       float step = 1.0f,
                                                       float axis_length = 3.0f);
};

} // namespace bamboviz
