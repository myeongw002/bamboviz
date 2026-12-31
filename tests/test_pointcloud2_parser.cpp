#include <bamboviz/ros2/pointcloud2_parser.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

using sensor_msgs::msg::PointCloud2;
using sensor_msgs::msg::PointField;
using bamboviz::ros2::PointCloud2Parser;
using bamboviz::ros2::ParsePath;

namespace {
int g_failures = 0;

void check(bool cond, const char* name, const std::string& detail = {}) {
    if (cond) {
        std::printf("[PASS] %s%s%s\n", name, detail.empty() ? "" : " — ", detail.c_str());
    } else {
        ++g_failures;
        std::printf("[FAIL] %s%s%s\n", name, detail.empty() ? "" : " — ", detail.c_str());
    }
}

PointField make_field(const std::string& name, uint32_t offset, uint8_t dt, uint32_t count = 1) {
    PointField f;
    f.name = name; f.offset = offset; f.datatype = dt; f.count = count;
    return f;
}

PointCloud2 make_valid_xyzir(uint32_t count) {
    PointCloud2 msg;
    msg.height = 1;
    msg.width = count;
    msg.is_bigendian = false;
    msg.is_dense = true;
    msg.point_step = 24;
    msg.row_step = count * 24;
    msg.fields = {
        make_field("x", 0, PointField::FLOAT32),
        make_field("y", 4, PointField::FLOAT32),
        make_field("z", 8, PointField::FLOAT32),
        make_field("intensity", 12, PointField::FLOAT32),
        make_field("ring", 16, PointField::UINT16),
    };
    msg.data.resize(msg.row_step, 0);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t* p = msg.data.data() + i * 24;
        float x = float(i), y = float(i) * 0.5f, z = float(i) * -0.25f, iv = 0.1f * float(i);
        uint16_t ring = uint16_t(i % 64);
        std::memcpy(p + 0, &x, 4);
        std::memcpy(p + 4, &y, 4);
        std::memcpy(p + 8, &z, 4);
        std::memcpy(p + 12, &iv, 4);
        std::memcpy(p + 16, &ring, 2);
    }
    return msg;
}
} // namespace

int main() {
    // 1. Valid XYZIR Direct Path
    auto msg = make_valid_xyzir(16);
    auto r_dir = PointCloud2Parser::parse(msg, false);
    check(r_dir.ok && r_dir.path == ParsePath::Direct, "XYZIR uses Direct Path");
    check(r_dir.layout.intensity.present && r_dir.layout.ring.present, "XYZIR detects intensity & ring fields");
    check(r_dir.gpu_bytes.data() == msg.data.data(), "Direct Path avoids copying/repacking msg.data");

    // 2. Direct vs Generic numerical accuracy
    auto r_gen = PointCloud2Parser::parse(msg, true);
    check(r_gen.ok && r_gen.path == ParsePath::Generic, "Forced Generic Path succeeds");
    check(r_dir.layout.point_count == r_gen.layout.point_count, "Direct vs Generic point count matches");
    bool exact_xyz = true;
    for (uint32_t i = 0; i < 16; ++i) {
        float xd, yd, zd, xg, yg, zg;
        std::memcpy(&xd, r_dir.gpu_bytes.data() + i * 24 + 0, 4);
        std::memcpy(&yd, r_dir.gpu_bytes.data() + i * 24 + 4, 4);
        std::memcpy(&zd, r_dir.gpu_bytes.data() + i * 24 + 8, 4);
        std::memcpy(&xg, r_gen.gpu_bytes.data() + i * 28 + 0, 4);
        std::memcpy(&yg, r_gen.gpu_bytes.data() + i * 28 + 4, 4);
        std::memcpy(&zg, r_gen.gpu_bytes.data() + i * 28 + 8, 4);
        if (std::fabs(xd - xg) > 1e-6f || std::fabs(yd - yg) > 1e-6f || std::fabs(zd - zg) > 1e-6f) exact_xyz = false;
    }
    check(exact_xyz, "Direct vs Generic XYZ numerical equality");

    // 3. Organized PointCloud with row padding -> Generic Path
    auto org = make_valid_xyzir(4);
    org.width = 2; org.height = 2; org.row_step = 64; // padded beyond 2*24=48
    org.data.resize(128, 0);
    std::memcpy(org.data.data() + 0, msg.data.data(), 48);
    std::memcpy(org.data.data() + 64, msg.data.data() + 48, 48);
    auto r_org = PointCloud2Parser::parse(org, false);
    check(r_org.ok && r_org.path == ParsePath::Generic && r_org.layout.point_count == 4, "Organized padded rows -> Generic Path");

    // 4. FLOAT64 + arbitrary field order -> Generic Path
    PointCloud2 f64;
    f64.height = 1; f64.width = 2; f64.point_step = 24; f64.row_step = 48;
    f64.fields = {
        make_field("z", 0, PointField::FLOAT64),
        make_field("x", 8, PointField::FLOAT64),
        make_field("y", 16, PointField::FLOAT64),
    };
    f64.data.resize(48);
    double vx = 1.25, vy = -2.5, vz = 3.75;
    std::memcpy(f64.data.data() + 0, &vz, 8);
    std::memcpy(f64.data.data() + 8, &vx, 8);
    std::memcpy(f64.data.data() + 16, &vy, 8);
    auto r_f64 = PointCloud2Parser::parse(f64, false);
    check(r_f64.ok && r_f64.path == ParsePath::Generic, "FLOAT64 reversed field order -> Generic Path");
    float gx = 0, gy = 0, gz = 0;
    std::memcpy(&gx, r_f64.gpu_bytes.data() + 0, 4);
    std::memcpy(&gy, r_f64.gpu_bytes.data() + 4, 4);
    std::memcpy(&gz, r_f64.gpu_bytes.data() + 8, 4);
    check(std::fabs(gx - 1.25f) < 1e-5f && std::fabs(gy + 2.5f) < 1e-5f && std::fabs(gz - 3.75f) < 1e-5f,
          "FLOAT64 decoded XYZ exact");

    // 5. Big-endian -> Generic Path
    PointCloud2 be;
    be.height = 1; be.width = 1; be.is_bigendian = true; be.point_step = 12; be.row_step = 12;
    be.fields = {
        make_field("x", 0, PointField::FLOAT32),
        make_field("y", 4, PointField::FLOAT32),
        make_field("z", 8, PointField::FLOAT32),
    };
    be.data = {0x3f, 0x80, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x40, 0x40, 0x00, 0x00}; // 1.0, 2.0, 3.0
    auto r_be = PointCloud2Parser::parse(be, false);
    check(r_be.ok && r_be.path == ParsePath::Generic, "Big-endian -> Generic Path");
    std::memcpy(&gx, r_be.gpu_bytes.data() + 0, 4);
    std::memcpy(&gy, r_be.gpu_bytes.data() + 4, 4);
    std::memcpy(&gz, r_be.gpu_bytes.data() + 8, 4);
    check(gx == 1.0f && gy == 2.0f && gz == 3.0f, "Big-endian values decoded correctly");

    // 6. NaN / Inf filtering in Generic Path
    auto nan_msg = make_valid_xyzir(4);
    float qnan = std::numeric_limits<float>::quiet_NaN();
    float inf = std::numeric_limits<float>::infinity();
    std::memcpy(nan_msg.data.data() + 24, &qnan, 4);
    std::memcpy(nan_msg.data.data() + 48 + 4, &inf, 4);
    auto r_nan = PointCloud2Parser::parse(nan_msg, true);
    check(r_nan.ok && r_nan.layout.point_count == 2 && r_nan.invalid_points == 2,
          "NaN/Inf filtered in Generic Path (2 valid, 2 invalid)");

    // 7. All malformed / error cases MUST return ok=false without crashing
    PointCloud2 empty{};
    check(!PointCloud2Parser::parse(empty).ok, "Reject empty cloud");

    auto miss_z = make_valid_xyzir(2); miss_z.fields.erase(miss_z.fields.begin() + 2);
    check(!PointCloud2Parser::parse(miss_z).ok, "Reject missing z field");

    auto bad_off = make_valid_xyzir(2); bad_off.fields[0].offset = 22;
    check(!PointCloud2Parser::parse(bad_off).ok, "Reject field offset > point_step");

    auto bad_dt = make_valid_xyzir(2); bad_dt.fields[0].datatype = 99;
    check(!PointCloud2Parser::parse(bad_dt).ok, "Reject invalid datatype");

    auto bad_ps = make_valid_xyzir(2); bad_ps.point_step = 0;
    check(!PointCloud2Parser::parse(bad_ps).ok, "Reject point_step == 0");

    auto bad_rs = make_valid_xyzir(4); bad_rs.row_step = 16;
    check(!PointCloud2Parser::parse(bad_rs).ok, "Reject row_step < width * point_step");

    auto trunc = make_valid_xyzir(10); trunc.data.resize(50);
    check(!PointCloud2Parser::parse(trunc).ok, "Reject truncated buffer");

    PointCloud2 ovf{};
    ovf.width = 0x100000u; ovf.height = 0x100000u; ovf.point_step = 16;
    check(!PointCloud2Parser::parse(ovf).ok, "Reject integer overflow width * height");

    std::printf("\nTotal parser test failures: %d\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
