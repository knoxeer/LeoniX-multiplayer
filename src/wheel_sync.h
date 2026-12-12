#pragma once
#include <algorithm>
#include <cmath>

namespace tv::coop {
// Pure math, independent of the game ABI. No guessed wheel-memory offsets.
enum class WheelDriveMode { Adaptive = 0, Vector = 1, Forward = 2, Legacy = 3 };
struct WheelDrivePlan {
    float speed = 0, residual = 0;
    bool forward = false, vector = false;
};
inline WheelDrivePlan wheel_drive_plan(const float v[3], const float f[3], WheelDriveMode mode, bool grounded)
{
    WheelDrivePlan p;
    const float n = std::sqrt(f[0]*f[0] + f[1]*f[1] + f[2]*f[2]);
    if (!std::isfinite(n) || n < .01f || !std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) return p;
    p.speed = (v[0]*f[0] + v[1]*f[1] + v[2]*f[2]) / n;
    const float x = v[0] - p.speed*f[0]/n, y = v[1] - p.speed*f[1]/n, z = v[2] - p.speed*f[2]/n;
    p.residual = std::sqrt(x*x+y*y+z*z);
    switch (mode) {
    case WheelDriveMode::Legacy: p.forward = p.vector = true; break;
    case WheelDriveMode::Forward: p.forward = true; break;
    case WheelDriveMode::Vector: p.vector = true; break;
    default:
        // Keep drift, lateral corrections and airborne velocity rather than forcing them onto the forward axis.
        p.forward = grounded && p.residual <= .45f + .06f*std::fabs(p.speed);
        p.vector = !p.forward;
        break;
    }
    return p;
}
inline float wheel_angle_delta(float degrees) { return std::remainder(degrees, 360.f); }
inline float wheel_steer(float signed_speed, float yaw_rate)
{
    if (std::fabs(signed_speed) < .6f) return 0.f;
    return std::clamp(std::atan(2.7f*yaw_rate/signed_speed)/.6f, -1.f, 1.f);
}
struct WheelMotion {
    // Estimated rolling state only: this is NOT measured wheel spin or an engine animation setter.
    float omega = 0, phase = 0, steer = 0;
    void step(float speed, float yaw_rate, float dt, float radius)
    {
        if (!std::isfinite(speed) || !std::isfinite(yaw_rate) || !std::isfinite(dt) || !std::isfinite(radius)) return;
        dt = std::clamp(dt, 0.f, .4f);
        omega = speed/std::clamp(radius, .15f, 1.0f);
        phase = std::remainder(phase + omega*dt, 6.28318530718f);
        steer += (wheel_steer(speed, yaw_rate)-steer)*(-std::expm1(-10.f*dt));
    }
    void stop() { omega = 0; steer = 0; }
};
}
