#include <bamboviz/ros2/pointcloud2_parser.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

namespace bamboviz::ros2 {

const char* to_string(ParsePath path) {
    switch (path) {
        case ParsePath::None: return "None";
        case ParsePath::Direct: return "Direct";
        case ParsePath::Generic: return "Generic";
    }
    return "Unknown";
}

namespace {

using sensor_msgs::msg::PointField;

size_t datatype_size(uint8_t dt) {
    switch (dt) {
        case PointField::INT8:
        case PointField::UINT8: return 1;
        case PointField::INT16:
        case PointField::UINT16: return 2;
        case PointField::INT32:
        case PointField::UINT32:
        case PointField::FLOAT32: return 4;
        case PointField::FLOAT64: return 8;
        default: return 0;
    }
}

bool valid_datatype(uint8_t dt) {
    return datatype_size(dt) > 0;
}

uint16_t read_u16(const uint8_t* p, bool be) {
    if (be) return uint16_t((uint16_t(p[0]) << 8) | uint16_t(p[1]));
    return uint16_t((uint16_t(p[1]) << 8) | uint16_t(p[0]));
}

uint32_t read_u32(const uint8_t* p, bool be) {
    if (be) return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
    return (uint32_t(p[3]) << 24) | (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[0]);
}

uint64_t read_u64(const uint8_t* p, bool be) {
    uint64_t v = 0;
    if (be) {
        for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
    } else {
        for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    }
    return v;
}

float read_as_float(const uint8_t* p, uint8_t dt, bool be) {
    switch (dt) {
        case PointField::INT8: return float(static_cast<int8_t>(p[0]));
        case PointField::UINT8: return float(p[0]);
        case PointField::INT16: return float(static_cast<int16_t>(read_u16(p, be)));
        case PointField::UINT16: return float(read_u16(p, be));
        case PointField::INT32: return float(static_cast<int32_t>(read_u32(p, be)));
        case PointField::UINT32: return float(read_u32(p, be));
        case PointField::FLOAT32: {
            uint32_t bits = read_u32(p, be);
            float f = 0.0f;
            std::memcpy(&f, &bits, 4);
            return f;
        }
        case PointField::FLOAT64: {
            uint64_t bits = read_u64(p, be);
            double d = 0.0;
            std::memcpy(&d, &bits, 8);
            return float(d);
        }
        default: return 0.0f;
    }
}

uint32_t read_rgb_packed(const uint8_t* p, uint8_t dt, bool be) {
    if (dt == PointField::FLOAT32 || dt == PointField::UINT32 || dt == PointField::INT32) {
        return read_u32(p, be) & 0x00ffffffu;
    }
    return 0x00ffffffu;
}

bool map_scalar_type(uint8_t dt, ScalarFieldType& out) {
    switch (dt) {
        case PointField::FLOAT32: out = ScalarFieldType::Float32; return true;
        case PointField::UINT8: out = ScalarFieldType::Uint8; return true;
        case PointField::UINT16: out = ScalarFieldType::Uint16; return true;
        case PointField::UINT32: out = ScalarFieldType::Uint32; return true;
        default: return false;
    }
}

} // namespace

ParseResult PointCloud2Parser::parse(const sensor_msgs::msg::PointCloud2& msg, bool force_generic) {
    const auto t0 = std::chrono::steady_clock::now();
    ParseResult res{};

    // Guard against integer overflow and empty clouds.
    if (msg.width == 0 || msg.height == 0) {
        res.error = "Empty PointCloud2 (width or height is 0)";
        return res;
    }
    if (msg.point_step == 0) {
        res.error = "Invalid point_step == 0";
        return res;
    }
    const uint64_t total_points64 = uint64_t(msg.width) * uint64_t(msg.height);
    if (total_points64 > uint64_t(std::numeric_limits<uint32_t>::max())) {
        res.error = "Integer overflow in width * height";
        return res;
    }
    const uint64_t min_row_bytes64 = uint64_t(msg.width) * uint64_t(msg.point_step);
    const uint64_t row_step64 = msg.row_step == 0 ? min_row_bytes64 : uint64_t(msg.row_step);
    if (row_step64 < min_row_bytes64) {
        res.error = "Invalid row_step < width * point_step";
        return res;
    }
    if (row_step64 > 0 && uint64_t(msg.height) > (std::numeric_limits<uint64_t>::max() / row_step64)) {
        res.error = "Integer overflow in height * row_step";
        return res;
    }
    const uint64_t expected_bytes = uint64_t(msg.height) * row_step64;
    if (msg.data.size() < expected_bytes) {
        res.error = "Truncated PointCloud2 buffer (data.size < height * row_step)";
        return res;
    }

    const PointField *fx = nullptr, *fy = nullptr, *fz = nullptr;
    const PointField *fi = nullptr, *fr = nullptr, *frgb = nullptr, *fring = nullptr;
    for (const auto& f : msg.fields) {
        if (!valid_datatype(f.datatype)) {
            res.error = "Invalid field datatype for '" + f.name + "'";
            return res;
        }
        const size_t sz = datatype_size(f.datatype);
        const uint64_t end_off = uint64_t(f.offset) + uint64_t(sz) * uint64_t(std::max<uint32_t>(1, f.count));
        if (end_off > uint64_t(msg.point_step)) {
            res.error = "Field offset exceeds point_step for '" + f.name + "'";
            return res;
        }
        if (f.name == "x") fx = &f;
        else if (f.name == "y") fy = &f;
        else if (f.name == "z") fz = &f;
        else if (f.name == "intensity") fi = &f;
        else if (f.name == "reflectivity") fr = &f;
        else if (f.name == "rgb" || f.name == "rgba") frgb = &f;
        else if (f.name == "ring") fring = &f;
    }

    if (!fx || !fy || !fz) {
        res.error = "Missing required x/y/z fields in PointCloud2";
        return res;
    }

    const uint32_t point_count = uint32_t(total_points64);
    const bool contiguous_rows = (row_step64 == min_row_bytes64);
    const bool direct_xyz_ok =
        !force_generic &&
        !msg.is_bigendian &&
        contiguous_rows &&
        (msg.point_step % 4u == 0) &&
        fx->datatype == PointField::FLOAT32 && (fx->offset % 4u == 0) &&
        fy->datatype == PointField::FLOAT32 && (fy->offset % 4u == 0) &&
        fz->datatype == PointField::FLOAT32 && (fz->offset % 4u == 0);

    // Quick sample scan for auto range bounds (step through ~4096 points for O(1) cost).
    const uint32_t sample_step = std::max(1u, point_count / 4096u);
    float min_z = std::numeric_limits<float>::max();
    float max_z = std::numeric_limits<float>::lowest();
    float max_d2 = 0.0f;
    float i_min = std::numeric_limits<float>::max(), i_max = std::numeric_limits<float>::lowest();
    float r_min = std::numeric_limits<float>::max(), r_max = std::numeric_limits<float>::lowest();
    float ring_min = std::numeric_limits<float>::max(), ring_max = std::numeric_limits<float>::lowest();

    const uint8_t* raw = msg.data.data();
    for (uint32_t row = 0; row < msg.height; ++row) {
        const uint8_t* row_ptr = raw + uint64_t(row) * row_step64;
        for (uint32_t col = 0; col < msg.width; col += sample_step) {
            const uint8_t* p = row_ptr + uint64_t(col) * msg.point_step;
            const float x = read_as_float(p + fx->offset, fx->datatype, msg.is_bigendian);
            const float y = read_as_float(p + fy->offset, fy->datatype, msg.is_bigendian);
            const float z = read_as_float(p + fz->offset, fz->datatype, msg.is_bigendian);
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
            min_z = std::min(min_z, z);
            max_z = std::max(max_z, z);
            max_d2 = std::max(max_d2, x * x + y * y + z * z);
            if (fi) {
                const float iv = read_as_float(p + fi->offset, fi->datatype, msg.is_bigendian);
                if (std::isfinite(iv)) { i_min = std::min(i_min, iv); i_max = std::max(i_max, iv); }
            }
            if (fr) {
                const float rv = read_as_float(p + fr->offset, fr->datatype, msg.is_bigendian);
                if (std::isfinite(rv)) { r_min = std::min(r_min, rv); r_max = std::max(r_max, rv); }
            }
            if (fring) {
                const float g = read_as_float(p + fring->offset, fring->datatype, msg.is_bigendian);
                if (std::isfinite(g)) { ring_min = std::min(ring_min, g); ring_max = std::max(ring_max, g); }
            }
        }
    }
    if (min_z > max_z) { min_z = -2.0f; max_z = 4.0f; }
    if (i_min > i_max) { i_min = 0.0f; i_max = 1.0f; }
    if (r_min > r_max) { r_min = 0.0f; r_max = 255.0f; }
    if (ring_min > ring_max) { ring_min = 0.0f; ring_max = 64.0f; }

    auto fill_direct_field = [](const PointField* f, float fmin, float fmax) -> GpuPointFieldInfo {
        GpuPointFieldInfo info{};
        if (!f) return info;
        ScalarFieldType st{};
        if (!map_scalar_type(f->datatype, st)) return info;
        info.present = true;
        info.byte_offset = f->offset;
        info.type = st;
        info.auto_min = fmin;
        info.auto_max = fmax;
        return info;
    };

    if (direct_xyz_ok) {
        // Direct Path: zero CPU repacking, pass original raw bytes and dynamic field offsets.
        res.ok = true;
        res.path = ParsePath::Direct;
        res.layout.point_count = point_count;
        res.layout.stride_bytes = msg.point_step;
        res.layout.x_byte_offset = fx->offset;
        res.layout.y_byte_offset = fy->offset;
        res.layout.z_byte_offset = fz->offset;
        res.layout.min_z = min_z;
        res.layout.max_z = max_z;
        res.layout.max_dist = std::max(1.0f, std::sqrt(max_d2));
        res.layout.intensity = fill_direct_field(fi, i_min, i_max);
        res.layout.reflectivity = fill_direct_field(fr, r_min, r_max);
        if (frgb && (frgb->offset % 4u == 0) &&
            (frgb->datatype == PointField::FLOAT32 || frgb->datatype == PointField::UINT32 || frgb->datatype == PointField::INT32)) {
            res.layout.rgb = {true, frgb->offset, ScalarFieldType::Uint32, 0.0f, 1.0f};
        }
        res.layout.ring = fill_direct_field(fring, ring_min, ring_max);
        res.gpu_bytes = std::span<const uint8_t>(msg.data.data(), expected_bytes);
    } else {
        // Generic Path: compact 28-byte record: [x,y,z, intensity, reflectivity, rgb_u32, ring_u32]
        constexpr uint32_t kStride = 28u;
        res.repacked.resize(size_t(point_count) * kStride);
        uint32_t out_idx = 0;
        uint64_t invalid = 0;
        for (uint32_t row = 0; row < msg.height; ++row) {
            const uint8_t* row_ptr = raw + uint64_t(row) * row_step64;
            for (uint32_t col = 0; col < msg.width; ++col) {
                const uint8_t* p = row_ptr + uint64_t(col) * msg.point_step;
                const float x = read_as_float(p + fx->offset, fx->datatype, msg.is_bigendian);
                const float y = read_as_float(p + fy->offset, fy->datatype, msg.is_bigendian);
                const float z = read_as_float(p + fz->offset, fz->datatype, msg.is_bigendian);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                    ++invalid;
                    continue;
                }
                uint8_t* dst = res.repacked.data() + size_t(out_idx) * kStride;
                const float iv = fi ? read_as_float(p + fi->offset, fi->datatype, msg.is_bigendian) : 0.0f;
                const float rv = fr ? read_as_float(p + fr->offset, fr->datatype, msg.is_bigendian) : 0.0f;
                const uint32_t rgb = frgb ? read_rgb_packed(p + frgb->offset, frgb->datatype, msg.is_bigendian) : 0x00ffffffu;
                const uint32_t ring = fring ? uint32_t(std::max(0.0f, read_as_float(p + fring->offset, fring->datatype, msg.is_bigendian))) : 0u;
                std::memcpy(dst + 0, &x, 4);
                std::memcpy(dst + 4, &y, 4);
                std::memcpy(dst + 8, &z, 4);
                std::memcpy(dst + 12, &iv, 4);
                std::memcpy(dst + 16, &rv, 4);
                std::memcpy(dst + 20, &rgb, 4);
                std::memcpy(dst + 24, &ring, 4);
                ++out_idx;
            }
        }
        res.repacked.resize(size_t(out_idx) * kStride);
        res.ok = true;
        res.path = ParsePath::Generic;
        res.invalid_points = invalid;
        res.layout.point_count = out_idx;
        res.layout.stride_bytes = kStride;
        res.layout.x_byte_offset = 0;
        res.layout.y_byte_offset = 4;
        res.layout.z_byte_offset = 8;
        res.layout.min_z = min_z;
        res.layout.max_z = max_z;
        res.layout.max_dist = std::max(1.0f, std::sqrt(max_d2));
        res.layout.intensity = {bool(fi), 12, ScalarFieldType::Float32, i_min, i_max};
        res.layout.reflectivity = {bool(fr), 16, ScalarFieldType::Float32, r_min, r_max};
        res.layout.rgb = {bool(frgb), 20, ScalarFieldType::Uint32, 0.0f, 1.0f};
        res.layout.ring = {bool(fring), 24, ScalarFieldType::Uint32, ring_min, ring_max};
        res.gpu_bytes = std::span<const uint8_t>(res.repacked.data(), res.repacked.size());
    }

    const auto t1 = std::chrono::steady_clock::now();
    res.parse_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace bamboviz::ros2
