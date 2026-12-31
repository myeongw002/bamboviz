#pragma once

#include <bamboviz/render/scene_renderer.hpp>

#include <sensor_msgs/msg/point_cloud2.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace bamboviz::ros2 {

enum class ParsePath : uint8_t {
    None = 0,
    Direct = 1,   // Raw PointCloud2 bytes passed without CPU repacking
    Generic = 2,  // Repacked into compact 28-byte record for non-direct layouts
};

[[nodiscard]] const char* to_string(ParsePath path);

struct ParseResult {
    bool ok = false;
    ParsePath path = ParsePath::None;
    std::string error{};
    GpuPointLayoutDesc layout{};
    // Points to original msg->data for Direct Path, or owned `repacked` for Generic Path.
    std::vector<uint8_t> repacked{};
    std::span<const uint8_t> gpu_bytes{};
    uint64_t invalid_points = 0;
    double parse_ms = 0.0;
};

class PointCloud2Parser {
public:
    // Validates all fields and chooses Direct Path when safe, else Generic CPU reference path.
    // Force `force_generic=true` to compare Direct vs Generic numerically in tests.
    static ParseResult parse(const sensor_msgs::msg::PointCloud2& msg, bool force_generic = false);
};

} // namespace bamboviz::ros2
