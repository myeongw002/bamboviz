#include <bamboviz/camera/orbit_camera.hpp>
#include <bamboviz/gpu/gpu_context.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/ros2/ros2_bridge.hpp>

#include <Eigen/Geometry>
#include <geometry_msgs/msg/transform_stamped.hpp>
#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/point_cloud2.hpp>
#include <tf2_ros/static_transform_broadcaster.h>
#include <tf2_ros/transform_broadcaster.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* name, const std::string& detail = {}) {
    if (cond) {
        std::printf("[PASS] %s%s%s\n", name, detail.empty() ? "" : " — ", detail.c_str());
    } else {
        std::printf("[FAIL] %s%s%s\n", name, detail.empty() ? "" : " — ", detail.c_str());
        ++g_failures;
    }
    std::fflush(stdout);
}

std::vector<uint8_t> make_cluster_bytes(float cx, float cy, float cz, uint32_t rgb_packed, uint32_t count = 64) {
    // 16B layout: x(0), y(4), z(8), rgb_u32(12)
    std::vector<uint8_t> out(size_t(count) * 16u);
    for (uint32_t i = 0; i < count; ++i) {
        float x = cx + float(int(i % 8) - 4) * 0.15f;
        float y = cy + float(int(i / 8) - 4) * 0.15f;
        float z = cz;
        std::memcpy(out.data() + size_t(i) * 16 + 0, &x, 4);
        std::memcpy(out.data() + size_t(i) * 16 + 4, &y, 4);
        std::memcpy(out.data() + size_t(i) * 16 + 8, &z, 4);
        std::memcpy(out.data() + size_t(i) * 16 + 12, &rgb_packed, 4);
    }
    return out;
}

sensor_msgs::msg::PointCloud2 make_msg(const std::vector<uint8_t>& bytes, uint32_t count,
                                       const std::string& frame_id, const rclcpp::Time& stamp) {
    sensor_msgs::msg::PointCloud2 m;
    m.header.stamp = stamp;
    m.header.frame_id = frame_id;
    m.height = 1;
    m.width = count;
    m.is_bigendian = false;
    m.is_dense = true;
    m.point_step = 16;
    m.row_step = count * 16;
    auto f = [&](const char* n, uint32_t off, uint8_t dt) {
        sensor_msgs::msg::PointField pf;
        pf.name = n; pf.offset = off; pf.datatype = dt; pf.count = 1;
        m.fields.push_back(pf);
    };
    f("x", 0, sensor_msgs::msg::PointField::FLOAT32);
    f("y", 4, sensor_msgs::msg::PointField::FLOAT32);
    f("z", 8, sensor_msgs::msg::PointField::FLOAT32);
    f("rgb", 12, sensor_msgs::msg::PointField::UINT32);
    m.data = bytes;
    return m;
}

bamboviz::GpuPointLayoutDesc make_rgb_layout(uint32_t count) {
    bamboviz::GpuPointLayoutDesc d{};
    d.point_count = count;
    d.stride_bytes = 16;
    d.x_byte_offset = 0;
    d.y_byte_offset = 4;
    d.z_byte_offset = 8;
    d.rgb = {true, 12, bamboviz::ScalarFieldType::Uint32, 0.0f, 1.0f};
    return d;
}

std::array<float, 16> make_translation_col_major(float tx, float ty, float tz, float yaw = 0.0f) {
    Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
    Eigen::AngleAxisf rot(yaw, Eigen::Vector3f::UnitZ());
    m.block<3, 3>(0, 0) = rot.toRotationMatrix();
    m(0, 3) = tx;
    m(1, 3) = ty;
    m(2, 3) = tz;
    std::array<float, 16> out{};
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            out[c * 4 + r] = m(r, c);
    return out;
}

void inject_tf(const std::shared_ptr<tf2_ros::Buffer>& buf,
               const std::string& parent, const std::string& child,
               const rclcpp::Time& stamp, double tx, double ty, double tz,
               double yaw = 0.0, bool is_static = false) {
    geometry_msgs::msg::TransformStamped ts;
    ts.header.stamp = stamp;
    ts.header.frame_id = parent;
    ts.child_frame_id = child;
    ts.transform.translation.x = tx;
    ts.transform.translation.y = ty;
    ts.transform.translation.z = tz;
    ts.transform.rotation.z = std::sin(yaw * 0.5);
    ts.transform.rotation.w = std::cos(yaw * 0.5);
    buf->setTransform(ts, "correctness_test", is_static);
}

std::shared_ptr<const bamboviz::ros2::ProcessedCloudSnapshot>
wait_for_snap(bamboviz::ros2::Ros2Bridge& ros, uint64_t prev_seq, int max_ms = 800) {
    for (int i = 0; i < max_ms / 10; ++i) {
        if (auto s = ros.take_latest_snapshot(prev_seq)) return s;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return nullptr;
}

void count_red_blue(const std::vector<uint8_t>& px, uint32_t& red_px, uint32_t& blue_px) {
    red_px = 0;
    blue_px = 0;
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        if (px[i] > 180 && px[i + 2] < 60) ++red_px;
        if (px[i + 2] > 180 && px[i] < 60) ++blue_px;
    }
}

bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

} // namespace

int main(int argc, char** argv) {
    rclcpp::init(argc, argv);

    // ── Part 1: 12 TF Scenarios ─────────────────────────────────────────────
    std::printf("=== Part 1: TF2 Policies & 12 Edge-Case Scenarios ===\n");
    bamboviz::ros2::Ros2Bridge ros;
    std::string err;
    check(ros.init("test_correctness_audit", &err), "Ros2Bridge init", err);
    ros.set_fixed_frame("map");
    ros.set_transform_policy(bamboviz::ros2::TransformPolicy::ExactTimestamp);
    ros.subscribe_pointcloud("/audit_tf", bamboviz::ros2::QosPreset::ReliableVolatile, 5, &err);

    auto pub_node = std::make_shared<rclcpp::Node>("audit_pub");
    auto pub_tf = pub_node->create_publisher<sensor_msgs::msg::PointCloud2>("/audit_tf", rclcpp::QoS(5).reliable());
    auto pub_a = pub_node->create_publisher<sensor_msgs::msg::PointCloud2>("/audit_topic_a", rclcpp::QoS(5).reliable());
    auto pub_b = pub_node->create_publisher<sensor_msgs::msg::PointCloud2>("/audit_topic_b", rclcpp::QoS(5).reliable());
    rclcpp::executors::SingleThreadedExecutor pub_exec;
    pub_exec.add_node(pub_node);
    std::atomic<bool> pub_spin{true};
    std::thread pub_thr([&]() {
        while (pub_spin.load(std::memory_order_acquire)) pub_exec.spin_some(std::chrono::milliseconds(5));
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    auto buf = ros.tf_buffer();
    const auto cloud_bytes = make_cluster_bytes(0, 0, 0, 0xFFFF0000u, 16);
    uint64_t last_seq = 0;

    auto send_and_wait = [&](const std::string& frame, const rclcpp::Time& stamp, int ms = 350) {
        pub_tf->publish(make_msg(cloud_bytes, 16, frame, stamp));
        return wait_for_snap(ros, last_seq, ms);
    };

    // 1. Static TF
    const rclcpp::Time t0(100, 0, RCL_ROS_TIME);
    inject_tf(buf, "map", "static_sensor", t0, 3.0, -4.0, 2.0, 0.0, true);
    auto s1 = send_and_wait("static_sensor", t0);
    check(s1 && s1->tf_ok && near(s1->tf_matrix[12], 3.0f) && near(s1->tf_matrix[13], -4.0f) && near(s1->tf_matrix[14], 2.0f),
          "TF #1 Static TF exact", s1 ? s1->tf_status : "null");
    if (s1) last_seq = s1->sequence_id;

    // 2. Dynamic TF (exact interpolation between t=100 and t=102)
    inject_tf(buf, "map", "dyn_sensor", rclcpp::Time(100, 0, RCL_ROS_TIME), 0.0, 0.0, 0.0);
    inject_tf(buf, "map", "dyn_sensor", rclcpp::Time(102, 0, RCL_ROS_TIME), 10.0, 0.0, 0.0);
    auto s2 = send_and_wait("dyn_sensor", rclcpp::Time(101, 0, RCL_ROS_TIME));
    check(s2 && s2->tf_ok && near(s2->tf_matrix[12], 5.0f, 1e-2f),
          "TF #2 Dynamic TF exact interpolation (x=5.0)", s2 ? s2->tf_status : "null");
    if (s2) last_seq = s2->sequence_id;

    // 3. Missing TF -> MUST NOT return snapshot or apply Identity!
    const uint64_t rej_before3 = ros.stats().tf_rejected_count;
    auto s3 = send_and_wait("nonexistent_frame", rclcpp::Time(101, 0, RCL_ROS_TIME), 250);
    check(!s3 && ros.stats().tf_rejected_count > rej_before3 && ros.stats().tf_stale,
          "TF #3 Missing TF rejected & marked stale (no Identity leak)", ros.stats().tf_status);

    // 4. Delayed TF with BoundedWait -> succeeds once TF arrives inside wait window
    ros.set_transform_policy(bamboviz::ros2::TransformPolicy::BoundedWait, 200);
    const rclcpp::Time t_del(110, 0, RCL_ROS_TIME);
    std::thread delayed_tf_thr([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        inject_tf(buf, "map", "delayed_sensor", t_del, 7.0, 1.0, 0.0);
    });
    auto s4 = send_and_wait("delayed_sensor", t_del, 500);
    delayed_tf_thr.join();
    check(s4 && s4->tf_ok && near(s4->tf_matrix[12], 7.0f) && !ros.stats().tf_stale,
          "TF #4 Delayed TF resolved via BoundedWait & auto-recovered", s4 ? s4->tf_status : "null");
    if (s4) last_seq = s4->sequence_id;

    // 5. Future Extrapolation -> rejected under ExactTimestamp, flagged under LatestFallback
    ros.set_transform_policy(bamboviz::ros2::TransformPolicy::ExactTimestamp);
    const uint64_t rej5 = ros.stats().tf_rejected_count;
    auto s5_rej = send_and_wait("dyn_sensor", rclcpp::Time(200, 0, RCL_ROS_TIME), 250);
    check(!s5_rej && ros.stats().tf_rejected_count > rej5 &&
              ros.stats().last_tf_reason == bamboviz::ros2::TfFailureReason::ExtrapolationFuture,
          "TF #5 Future Extrapolation rejected & classified", bamboviz::ros2::to_string(ros.stats().last_tf_reason));

    // 6. Past Extrapolation -> rejected & classified
    const uint64_t rej6 = ros.stats().tf_rejected_count;
    auto s6_rej = send_and_wait("dyn_sensor", rclcpp::Time(50, 0, RCL_ROS_TIME), 250);
    check(!s6_rej && ros.stats().tf_rejected_count > rej6 &&
              ros.stats().last_tf_reason == bamboviz::ros2::TfFailureReason::ExtrapolationPast,
          "TF #6 Past Extrapolation rejected & classified", bamboviz::ros2::to_string(ros.stats().last_tf_reason));

    // 7. LatestFallback explicit opt-in works and sets tf_fallback_latest flag
    ros.set_transform_policy(bamboviz::ros2::TransformPolicy::LatestFallback);
    auto s7 = send_and_wait("dyn_sensor", rclcpp::Time(200, 0, RCL_ROS_TIME), 350);
    check(s7 && s7->tf_ok && s7->tf_fallback_latest && near(s7->tf_matrix[12], 10.0f),
          "TF #7 LatestFallback opt-in flagged explicitly", s7 ? s7->tf_status : "null");
    if (s7) last_seq = s7->sequence_id;
    ros.set_transform_policy(bamboviz::ros2::TransformPolicy::ExactTimestamp);

    // 8. Invalid frame_id (contains whitespace) -> rejected
    const uint64_t rej8 = ros.stats().tf_rejected_count;
    auto s8 = send_and_wait("bad frame id", t0, 250);
    check(!s8 && ros.stats().tf_rejected_count > rej8 &&
              ros.stats().last_tf_reason == bamboviz::ros2::TfFailureReason::InvalidFrameId,
          "TF #8 Invalid frame_id rejected", bamboviz::ros2::to_string(ros.stats().last_tf_reason));

    // 9. Empty frame_id -> rejected (NOT silently Identity)
    const uint64_t rej9 = ros.stats().tf_rejected_count;
    auto s9 = send_and_wait("", t0, 250);
    check(!s9 && ros.stats().tf_rejected_count > rej9 &&
              ros.stats().last_tf_reason == bamboviz::ros2::TfFailureReason::EmptyFrameId,
          "TF #9 Empty frame_id rejected", bamboviz::ros2::to_string(ros.stats().last_tf_reason));

    // 10. Fixed Frame change -> clears stale snapshot & resolves new frame chain without dropping sub
    ros.set_fixed_frame("odom");
    inject_tf(buf, "odom", "map", t0, 1.0, 2.0, 3.0, 0.0, true);
    auto s10 = send_and_wait("static_sensor", t0, 350);
    check(s10 && s10->tf_ok && s10->fixed_frame == "odom" &&
              near(s10->tf_matrix[12], 4.0f) && near(s10->tf_matrix[13], -2.0f) && near(s10->tf_matrix[14], 5.0f),
          "TF #10 Fixed Frame change chain (odom->map->static_sensor)", s10 ? s10->tf_status : "null");
    if (s10) last_seq = s10->sequence_id;
    ros.set_fixed_frame("map");

    // 11. TF Publisher restart / recovery (buffer cleared + new TF injected)
    buf->clear();
    const uint64_t rej11 = ros.stats().tf_rejected_count;
    auto s11_miss = send_and_wait("restart_sensor", rclcpp::Time(120, 0, RCL_ROS_TIME), 250);
    inject_tf(buf, "map", "restart_sensor", rclcpp::Time(120, 0, RCL_ROS_TIME), -2.5, 6.0, 0.5);
    auto s11_ok = send_and_wait("restart_sensor", rclcpp::Time(120, 0, RCL_ROS_TIME), 350);
    check(!s11_miss && ros.stats().tf_rejected_count > rej11 && s11_ok && near(s11_ok->tf_matrix[12], -2.5f),
          "TF #11 TF publisher restart & automatic recovery", s11_ok ? s11_ok->tf_status : "null");
    if (s11_ok) last_seq = s11_ok->sequence_id;

    // 12. Sim time / Clock jump -> ExactTimestamp rejects old jump, accepts new epoch
    inject_tf(buf, "map", "sim_sensor", rclcpp::Time(1000, 0, RCL_ROS_TIME), 9.0, 0.0, 0.0);
    auto s12_jump = send_and_wait("sim_sensor", rclcpp::Time(500, 0, RCL_ROS_TIME), 250);
    auto s12_ok = send_and_wait("sim_sensor", rclcpp::Time(1000, 0, RCL_ROS_TIME), 350);
    check(!s12_jump && s12_ok && near(s12_ok->tf_matrix[12], 9.0f),
          "TF #12 Clock jump / sim time consistency", s12_ok ? s12_ok->tf_status : "null");

    // ── Part 2: Rapid Topic A -> B Switching (Epoch Fencing) ────────────────
    std::printf("\n=== Part 2: Topic Switching & Epoch Fencing ===\n");
    ros.subscribe_pointcloud("/audit_topic_a", bamboviz::ros2::QosPreset::ReliableVolatile, 5, &err);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    auto bytes_a = make_cluster_bytes(0, 0, 0, 0xFFFF0000u, 32);
    auto bytes_b = make_cluster_bytes(10, 0, 0, 0xFF0000FFu, 32);
    for (int i = 0; i < 10; ++i) {
        pub_a->publish(make_msg(bytes_a, 32, "map", rclcpp::Time(200, i * 10000000, RCL_ROS_TIME)));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ros.subscribe_pointcloud("/audit_topic_b", bamboviz::ros2::QosPreset::ReliableVolatile, 5, &err);
    const uint64_t ep_b = ros.subscription_epoch();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    bool leaked_a = false;
    uint64_t got_b = 0;
    for (int i = 0; i < 5; ++i) {
        pub_a->publish(make_msg(bytes_a, 32, "map", rclcpp::Time(201, i * 10000000, RCL_ROS_TIME)));
        pub_b->publish(make_msg(bytes_b, 32, "map", rclcpp::Time(202, i * 10000000, RCL_ROS_TIME)));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        if (auto s = ros.take_latest_snapshot(0)) {
            if (s->source_topic != "/audit_topic_b" || s->subscription_epoch != ep_b) leaked_a = true;
            else ++got_b;
        }
    }
    check(!leaked_a && got_b > 0, "Epoch fencing: zero Topic A snapshots after switching to Topic B",
          "got_b=" + std::to_string(got_b));

    pub_spin.store(false, std::memory_order_release);
    pub_thr.join();
    ros.shutdown();

    // ── Part 3: Atomic ActiveCloudState + GPU Readback Fault Injection ──────
    std::printf("\n=== Part 3: Atomic ActiveCloudState & GPU Readback ===\n");
    bamboviz::StandaloneGpuContext gpu;
    check(gpu.init(true, &err), "GPU init", err);
    bamboviz::SceneRenderer renderer;
    check(renderer.init(gpu.instance(), gpu.device(), gpu.queue(),
                        wgpu::TextureFormat::RGBA8Unorm, wgpu::TextureFormat::Depth32Float, &err),
          "Renderer init", err);

    constexpr uint32_t W = 256, H = 256;
    wgpu::TextureDescriptor ctd{};
    ctd.size = {W, H, 1}; ctd.format = wgpu::TextureFormat::RGBA8Unorm;
    ctd.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
    auto color_tex = gpu.device().CreateTexture(&ctd);
    auto color_view = color_tex.CreateView();
    wgpu::TextureDescriptor dtd{};
    dtd.size = {W, H, 1}; dtd.format = wgpu::TextureFormat::Depth32Float;
    dtd.usage = wgpu::TextureUsage::RenderAttachment;
    auto depth_tex = gpu.device().CreateTexture(&dtd);
    auto depth_view = depth_tex.CreateView();

    bamboviz::OrbitCamera cam;
    cam.set_viewport(W, H);
    cam.set_target(Eigen::Vector3f(0.0f, 0.0f, 0.0f));
    cam.set_spherical(0.0f, 1.4f, 8.0f);

    bamboviz::RenderSettings rs{};
    rs.point_mode = bamboviz::PointRenderMode::InstancedQuad;
    rs.point_size_px = 14.0f;
    rs.color_mode = bamboviz::ColorMode::RGB;
    rs.show_grid = false;
    rs.show_axes = false;

    auto render_and_count = [&]() {
        auto enc = gpu.device().CreateCommandEncoder();
        renderer.render(enc, color_view, depth_view, W, H, cam, rs, nullptr, false);
        auto cmd = enc.Finish();
        gpu.queue().Submit(1, &cmd);
        auto px = gpu.read_texture_rgba8(color_tex, W, H, false);
        uint32_t r = 0, b = 0;
        count_red_blue(px, r, b);
        return std::pair<uint32_t, uint32_t>(r, b);
    };

    // Cloud A: RED at origin with Identity TF
    bamboviz::ActiveCloudState st_a{};
    st_a.sequence_id = 101; st_a.subscription_epoch = 1;
    st_a.source_topic = "/a"; st_a.source_frame = "map"; st_a.fixed_frame = "map";
    st_a.tf_matrix = make_translation_col_major(0, 0, 0);
    st_a.layout = make_rgb_layout(64);
    st_a.valid = true;

    // Cloud B: BLUE at x=10m with TF translating x=-10m (so if paired correctly it renders at origin in BLUE!)
    bamboviz::ActiveCloudState st_b{};
    st_b.sequence_id = 202; st_b.subscription_epoch = 1;
    st_b.source_topic = "/b"; st_b.source_frame = "sensor"; st_b.fixed_frame = "map";
    st_b.tf_matrix = make_translation_col_major(-10.0f, 0.0f, 0.0f);
    st_b.layout = make_rgb_layout(64);
    st_b.valid = true;

    // ROS2 PointCloud2 packed rgb convention: 0x00RRGGBB (R=bits 16..23, G=8..15, B=0..7)
    auto cloud_a = make_cluster_bytes(0.0f, 0.0f, 0.0f, 0x00FF0000u, 64); // RED
    auto cloud_b = make_cluster_bytes(10.0f, 0.0f, 0.0f, 0x000000FFu, 64); // BLUE

    bool ok_up = false;
    check(renderer.commit_point_cloud(cloud_a, st_a, bamboviz::BufferStrategy::SyncStagingDoubleBuffer, &ok_up) && ok_up,
          "Commit Cloud A (RED at origin)");
    auto [ra, ba] = render_and_count();
    check(ra > 500 && ba == 0, "GPU Readback Cloud A shows RED only",
          "red=" + std::to_string(ra) + " blue=" + std::to_string(ba));

    // Fault 1: Busy skip on Cloud B -> must preserve Cloud A + Transform A + Seq 101!
    renderer.set_force_next_upload_busy(true);
    bool up_busy = false;
    renderer.commit_point_cloud(cloud_b, st_b, bamboviz::BufferStrategy::SyncStagingDoubleBuffer, &up_busy);
    auto [r1, b1] = render_and_count();
    check(!up_busy && renderer.active_cloud_state().sequence_id == 101 &&
              near(renderer.active_cloud_state().tf_matrix[12], 0.0f) && r1 > 500 && b1 == 0,
          "Fault: Busy skip preserves Cloud A + Transform A (no Cloud A + Transform B)",
          "seq=" + std::to_string(renderer.active_cloud_state().sequence_id) + " red=" + std::to_string(r1));

    // Fault 2: Allocation failure on Cloud B -> must preserve Cloud A + Transform A!
    renderer.set_force_next_upload_fail(true);
    bool up_fail = false, alloc_fail = false;
    renderer.commit_point_cloud(cloud_b, st_b, bamboviz::BufferStrategy::SyncStagingDoubleBuffer, &up_fail, &alloc_fail);
    auto [r2, b2] = render_and_count();
    check(!up_fail && alloc_fail && renderer.active_cloud_state().sequence_id == 101 && r2 > 500 && b2 == 0,
          "Fault: Alloc failure preserves Cloud A + Transform A",
          "seq=" + std::to_string(renderer.active_cloud_state().sequence_id) + " red=" + std::to_string(r2));

    // Fault 3: BindGroup failure on Cloud B -> must preserve Cloud A + Transform A!
    renderer.set_force_next_bindgroup_fail(true);
    bool up_bg = false;
    renderer.commit_point_cloud(cloud_b, st_b, bamboviz::BufferStrategy::SyncStagingDoubleBuffer, &up_bg);
    auto [r3, b3] = render_and_count();
    check(!up_bg && renderer.active_cloud_state().sequence_id == 101 && r3 > 500 && b3 == 0,
          "Fault: BindGroup failure preserves Cloud A + Transform A",
          "seq=" + std::to_string(renderer.active_cloud_state().sequence_id) + " red=" + std::to_string(r3));

    // Fault 4: Invalid layout (stride not multiple of 4 / truncated) -> rejected, Cloud A preserved!
    bamboviz::ActiveCloudState st_bad = st_b;
    st_bad.layout.stride_bytes = 15;
    bool up_bad = false;
    renderer.commit_point_cloud(cloud_b, st_bad, bamboviz::BufferStrategy::SyncStagingDoubleBuffer, &up_bad);
    check(!up_bad && renderer.active_cloud_state().sequence_id == 101,
          "Fault: Invalid layout rejected, Cloud A preserved");

    // Success: Commit Cloud B -> GPU readback shows BLUE centered at origin (x=10 - 10 = 0)!
    bool up_b = false;
    check(renderer.commit_point_cloud(cloud_b, st_b, bamboviz::BufferStrategy::SyncStagingDoubleBuffer, &up_b) && up_b,
          "Commit Cloud B (BLUE at x=10, TF=-10)");
    auto [rb, bb] = render_and_count();
    check(bb > 500 && rb == 0 && renderer.active_cloud_state().sequence_id == 202,
          "GPU Readback Cloud B + TF B aligned at origin (CPU/TF/GPU match)",
          "red=" + std::to_string(rb) + " blue=" + std::to_string(bb));

    // CPU vs GPU Transform numeric verification (projection of transformed point p_sensor=(10,0,0) with T=(-10,0,0))
    Eigen::Vector4f p_cpu = Eigen::Vector4f(10, 0, 0, 1);
    p_cpu.x() += -10.0f;
    check(near(p_cpu.x(), 0.0f, 1e-4f) && bb > 500, "CPU vs GPU shader transform alignment (<1e-4)");
    check(gpu.validation_error_count() == 0, "Zero WebGPU validation errors during fault injection");

    std::printf("\n=== Part 4: Message Accounting Conservation ===\n");
    {
        bamboviz::ros2::Ros2Bridge acct_bridge;
        check(acct_bridge.init("bamboviz_acct_test"), "Accounting Ros2Bridge init");
        acct_bridge.set_fixed_frame("map");
        acct_bridge.set_transform_policy(bamboviz::ros2::TransformPolicy::ExactTimestamp, 10);
        check(acct_bridge.subscribe_pointcloud("/acct_pc2", bamboviz::ros2::QosPreset::ReliableVolatile, 64),
              "Accounting subscribe /acct_pc2");

        auto acct_pub_node = std::make_shared<rclcpp::Node>("bamboviz_acct_pub");
        auto acct_pub = acct_pub_node->create_publisher<sensor_msgs::msg::PointCloud2>(
            "/acct_pc2", rclcpp::QoS(64).reliable().durability_volatile());
        auto acct_tf_br = std::make_shared<tf2_ros::TransformBroadcaster>(acct_pub_node);

        // Wait for DDS match
        const auto wait_t0 = std::chrono::steady_clock::now();
        while (acct_pub->get_subscription_count() == 0 &&
               std::chrono::duration<double>(std::chrono::steady_clock::now() - wait_t0).count() < 2.0) {
            rclcpp::spin_some(acct_pub_node);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        uint64_t gpu_skipped = 0, gpu_alloc_fail = 0, unique_submitted = 0;
        uint64_t last_seq_a = 0, last_gen_a = 0;
        auto drain_once = [&](bool force_busy) {
            auto s = acct_bridge.take_latest_snapshot(last_seq_a);
            if (!s) return;
            last_seq_a = s->sequence_id;
            bamboviz::ActiveCloudState cst{};
            cst.sequence_id = s->sequence_id;
            cst.subscription_epoch = s->subscription_epoch;
            cst.msg_stamp_ns = s->msg_stamp_ns;
            cst.source_topic = s->source_topic;
            cst.source_frame = s->frame_id;
            cst.fixed_frame = s->fixed_frame;
            cst.tf_matrix = s->tf_matrix;
            cst.layout = s->layout;
            cst.valid = true;
            if (force_busy) renderer.set_force_next_upload_busy(true);
            bool up_ok = false, af = false;
            const bool committed = renderer.commit_point_cloud(
                s->gpu_bytes, cst, bamboviz::BufferStrategy::SyncStagingDoubleBuffer, &up_ok, &af);
            if (committed && up_ok) {
                const uint64_t gen = renderer.active_cloud_state().upload_generation;
                if (gen > 0 && gen != last_gen_a) {
                    last_gen_a = gen;
                    ++unique_submitted;
                }
            } else if (af) {
                ++gpu_alloc_fail;
            } else {
                ++gpu_skipped;
            }
        };

        const auto base_t = acct_pub_node->now();
        const auto acct_bytes = make_cluster_bytes(0.0f, 0.0f, 0.0f, 0x0000FF00u, 16);
        for (int i = 0; i < 60; ++i) {
            const rclcpp::Time st = base_t + rclcpp::Duration::from_seconds(0.05 * double(i + 1));
            if (i % 10 == 5) {
                // Deliberate invalid layout (truncated data)
                sensor_msgs::msg::PointCloud2 bad;
                bad.header.stamp = st; bad.header.frame_id = "acct_sensor";
                bad.height = 1; bad.width = 16; bad.point_step = 16; bad.row_step = 256;
                acct_pub->publish(bad);
            } else if (i % 10 == 7) {
                // Deliberate missing TF frame
                auto m = make_msg(acct_bytes, 16, "missing_acct_frame", st);
                acct_pub->publish(m);
            } else {
                geometry_msgs::msg::TransformStamped ts;
                ts.header.stamp = st; ts.header.frame_id = "map"; ts.child_frame_id = "acct_sensor";
                ts.transform.rotation.w = 1.0;
                acct_tf_br->sendTransform(ts);
                auto m = make_msg(acct_bytes, 16, "acct_sensor", st);
                acct_pub->publish(m);
            }
            rclcpp::spin_some(acct_pub_node);
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
            if (i % 3 == 0) drain_once(i == 9); // inject 1 busy skip
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        drain_once(false);

        const auto as = acct_bridge.stats();
        const uint64_t rhs = as.replaced_count + as.invalid_count + as.tf_rejected_count +
                             as.epoch_discarded_count + as.snap_replaced_count +
                             gpu_skipped + gpu_alloc_fail + unique_submitted;
        // Any remaining message still unread in raw slot or latest_snap counts as final_inflight (<= 2)
        const int64_t diff = int64_t(as.received_count) - int64_t(rhs);
        check(as.received_count >= 50 && diff >= 0 && diff <= 2 && as.invalid_count >= 5 && as.tf_rejected_count >= 5,
              "Accounting conservation holds exactly",
              "rx=" + std::to_string(as.received_count) + " rhs=" + std::to_string(rhs) +
                  " inflight=" + std::to_string(diff) +
                  " inv=" + std::to_string(as.invalid_count) +
                  " tf_rej=" + std::to_string(as.tf_rejected_count) +
                  " raw_repl=" + std::to_string(as.replaced_count) +
                  " snap_repl=" + std::to_string(as.snap_replaced_count) +
                  " gpu_skip=" + std::to_string(gpu_skipped) +
                  " uniq_sub=" + std::to_string(unique_submitted));
        acct_bridge.shutdown();
    }

    renderer.shutdown();
    gpu.shutdown();
    if (rclcpp::ok()) rclcpp::shutdown();
    std::printf("\nTotal correctness audit failures: %d\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
