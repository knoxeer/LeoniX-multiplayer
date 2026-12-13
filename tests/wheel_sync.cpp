#include "car_sync/wheel_sync.h"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace tv::coop;
static int checks = 0;
static void check(bool ok, const char* name) {
    ++checks;
    if (!ok) { std::fprintf(stderr, "FAIL %s\n", name); std::exit(1); }
    std::printf("PASS %s\n", name);
}
int main() {
    const float f[3]{0,1,0}, v[3]{0,10,0}, r[3]{0,-10,0}, drift[3]{4,10,0}, jump[3]{0,10,4}, stop[3]{};
    auto a = wheel_drive_plan(v, f, WheelDriveMode::Adaptive, true);
    check(a.forward && !a.vector && a.speed == 10.f, "forward only on straight road");
    a = wheel_drive_plan(r, f, WheelDriveMode::Adaptive, true);
    check(a.forward && !a.vector && a.speed == -10.f, "reverse signed speed");
    a = wheel_drive_plan(drift, f, WheelDriveMode::Adaptive, true);
    check(!a.forward && a.vector, "preserve drift/lateral correction");
    a = wheel_drive_plan(jump, f, WheelDriveMode::Adaptive, true);
    check(!a.forward && a.vector, "preserve vertical correction");
    a = wheel_drive_plan(v, f, WheelDriveMode::Adaptive, false);
    check(!a.forward && a.vector, "airborne vector only");
    const float slope[3]{0,.8f,.6f}, slope_v[3]{0,8,6};
    a = wheel_drive_plan(slope_v, slope, WheelDriveMode::Adaptive, true);
    check(a.forward && !a.vector && std::fabs(a.speed-10.f)<.001f, "3D slope projection");
    a = wheel_drive_plan(stop, f, WheelDriveMode::Adaptive, true);
    check(a.forward && !a.vector && a.speed == 0.f, "stop");
    a = wheel_drive_plan(v, f, WheelDriveMode::Vector, true);
    check(!a.forward && a.vector, "vector comparison mode");
    a = wheel_drive_plan(drift, f, WheelDriveMode::Forward, true);
    check(a.forward && !a.vector, "forward comparison mode");
    a = wheel_drive_plan(v, f, WheelDriveMode::Legacy, true);
    check(a.forward && a.vector, "legacy comparison mode");
    a = wheel_drive_plan(v, stop, WheelDriveMode::Adaptive, true);
    check(!a.forward && !a.vector, "invalid direction safe");
    const float bad[3]{0,std::numeric_limits<float>::infinity(),0};
    a = wheel_drive_plan(bad, f, WheelDriveMode::Adaptive, true);
    check(!a.forward && !a.vector, "invalid velocity safe");
    WheelMotion w;
    w.step(10.f,.1f,.1f,.5f);
    check(std::fabs(w.omega-20.f)<.001f && std::fabs(w.phase-2.f)<.001f && w.steer>0.f, "rolling estimate and steering");
    w.step(-10.f,0.f,.1f,.5f);
    check(w.omega == -20.f && std::fabs(w.phase)<.001f, "reverse phase");
    check(wheel_steer(-10.f,.1f)<0.f && wheel_steer(10.f,.1f)>0.f, "reverse steering sign");
    check(std::fabs(wheel_angle_delta(-358.f)-2.f)<.001f, "yaw wrap");
    w.stop(); check(w.omega == 0.f && w.steer == 0.f, "stop state");
    std::printf("wheel sync: %d checks passed\n", checks);
}
