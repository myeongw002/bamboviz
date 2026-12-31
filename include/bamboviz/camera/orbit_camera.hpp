#pragma once

#include <Eigen/Core>
#include <Eigen/Geometry>

#include <array>
#include <cstdint>

namespace bamboviz {

// Right-handed Z-up Orbit Camera (ROS2 standard) with WebGPU [0, 1] depth range.
class OrbitCamera {
public:
    OrbitCamera();

    void set_viewport(uint32_t width, uint32_t height);
    void set_target(const Eigen::Vector3f& target);
    void set_spherical(float yaw_rad, float pitch_rad, float distance);
    void reset();

    // Pointer interaction deltas in logical pixels.
    void rotate(float dx, float dy);
    void pan(float dx, float dy);
    void zoom(float wheel_delta);

    [[nodiscard]] Eigen::Vector3f eye() const;
    [[nodiscard]] Eigen::Vector3f target() const { return target_; }
    [[nodiscard]] float yaw() const { return yaw_; }
    [[nodiscard]] float pitch() const { return pitch_; }
    [[nodiscard]] float distance() const { return distance_; }
    [[nodiscard]] float fov_y() const { return fov_y_; }
    [[nodiscard]] float near_plane() const { return near_; }
    [[nodiscard]] float far_plane() const { return far_; }
    [[nodiscard]] uint32_t width() const { return width_; }
    [[nodiscard]] uint32_t height() const { return height_; }

    // Column-major 4x4 matrices ready for WebGPU WGSL uniform buffers.
    [[nodiscard]] std::array<float, 16> view_matrix() const;
    [[nodiscard]] std::array<float, 16> projection_matrix() const;
    [[nodiscard]] std::array<float, 16> view_projection_matrix() const;
    [[nodiscard]] static std::array<float, 16> identity_matrix();

private:
    Eigen::Vector3f target_{0.0f, 0.0f, 0.5f};
    float yaw_ = -0.78539816f;   // -45 deg
    float pitch_ = 0.52359878f;  //  30 deg
    float distance_ = 28.0f;
    float fov_y_ = 0.87266463f;  //  50 deg
    float near_ = 0.1f;
    float far_ = 500.0f;
    uint32_t width_ = 1280;
    uint32_t height_ = 720;
};

} // namespace bamboviz
