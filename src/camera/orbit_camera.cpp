#include <bamboviz/camera/orbit_camera.hpp>

#include <algorithm>
#include <cmath>

namespace bamboviz {

namespace {
constexpr float kMinPitch = -1.52f; // ~ -87 deg
constexpr float kMaxPitch = 1.52f;  // ~  87 deg
constexpr float kMinDist = 0.5f;
constexpr float kMaxDist = 250.0f;
} // namespace

OrbitCamera::OrbitCamera() = default;

void OrbitCamera::set_viewport(uint32_t width, uint32_t height) {
    width_ = std::max(1u, width);
    height_ = std::max(1u, height);
}

void OrbitCamera::set_target(const Eigen::Vector3f& target) {
    target_ = target;
}

void OrbitCamera::set_spherical(float yaw_rad, float pitch_rad, float distance) {
    yaw_ = yaw_rad;
    pitch_ = std::clamp(pitch_rad, kMinPitch, kMaxPitch);
    distance_ = std::clamp(distance, kMinDist, kMaxDist);
}

void OrbitCamera::reset() {
    target_ = Eigen::Vector3f(0.0f, 0.0f, 0.5f);
    yaw_ = -0.78539816f;
    pitch_ = 0.52359878f;
    distance_ = 28.0f;
}

void OrbitCamera::rotate(float dx, float dy) {
    constexpr float kSensitivity = 0.0065f;
    yaw_ -= dx * kSensitivity;
    pitch_ = std::clamp(pitch_ + dy * kSensitivity, kMinPitch, kMaxPitch);
}

void OrbitCamera::pan(float dx, float dy) {
    const Eigen::Vector3f e = eye();
    const Eigen::Vector3f forward = (target_ - e).normalized();
    const Eigen::Vector3f world_up(0.0f, 0.0f, 1.0f);
    Eigen::Vector3f right = forward.cross(world_up);
    if (right.squaredNorm() < 1e-6f) {
        right = Eigen::Vector3f(1.0f, 0.0f, 0.0f);
    } else {
        right.normalize();
    }
    const Eigen::Vector3f up = right.cross(forward).normalized();

    const float scale = distance_ * 0.0018f;
    target_ -= right * (dx * scale);
    target_ += up * (dy * scale);
}

void OrbitCamera::zoom(float wheel_delta) {
    const float factor = std::pow(0.88f, wheel_delta);
    distance_ = std::clamp(distance_ * factor, kMinDist, kMaxDist);
}

Eigen::Vector3f OrbitCamera::eye() const {
    const float cp = std::cos(pitch_);
    const float sp = std::sin(pitch_);
    const float cy = std::cos(yaw_);
    const float sy = std::sin(yaw_);
    return target_ + distance_ * Eigen::Vector3f(cp * cy, cp * sy, sp);
}

std::array<float, 16> OrbitCamera::view_matrix() const {
    const Eigen::Vector3f e = eye();
    const Eigen::Vector3f f = (target_ - e).normalized();
    const Eigen::Vector3f world_up(0.0f, 0.0f, 1.0f);
    Eigen::Vector3f s = f.cross(world_up);
    if (s.squaredNorm() < 1e-6f) {
        s = Eigen::Vector3f(1.0f, 0.0f, 0.0f);
    } else {
        s.normalize();
    }
    const Eigen::Vector3f u = s.cross(f);

    // Column-major right-handed lookAt matrix.
    Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
    m(0, 0) = s.x();  m(0, 1) = s.y();  m(0, 2) = s.z();  m(0, 3) = -s.dot(e);
    m(1, 0) = u.x();  m(1, 1) = u.y();  m(1, 2) = u.z();  m(1, 3) = -u.dot(e);
    m(2, 0) = -f.x(); m(2, 1) = -f.y(); m(2, 2) = -f.z(); m(2, 3) = f.dot(e);

    std::array<float, 16> out{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            out[col * 4 + row] = m(row, col);
        }
    }
    return out;
}

std::array<float, 16> OrbitCamera::projection_matrix() const {
    const float aspect = float(width_) / float(std::max(1u, height_));
    const float f = 1.0f / std::tan(fov_y_ * 0.5f);

    // WebGPU right-handed perspective with NDC depth in [0, 1].
    Eigen::Matrix4f m = Eigen::Matrix4f::Zero();
    m(0, 0) = f / aspect;
    m(1, 1) = f;
    m(2, 2) = far_ / (near_ - far_);
    m(2, 3) = (far_ * near_) / (near_ - far_);
    m(3, 2) = -1.0f;

    std::array<float, 16> out{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            out[col * 4 + row] = m(row, col);
        }
    }
    return out;
}

std::array<float, 16> OrbitCamera::view_projection_matrix() const {
    const auto v = view_matrix();
    const auto p = projection_matrix();
    Eigen::Map<const Eigen::Matrix4f> mv(v.data());
    Eigen::Map<const Eigen::Matrix4f> mp(p.data());
    Eigen::Matrix4f vp = mp * mv;
    std::array<float, 16> out{};
    for (int i = 0; i < 16; ++i) out[i] = vp.data()[i];
    return out;
}

std::array<float, 16> OrbitCamera::identity_matrix() {
    return {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
}

} // namespace bamboviz
