// Копия чужой машины в нашей игре и её ведение (car_game.cpp). Нужно coop.cpp: копии друзей и тестовый бот.
#pragma once
#include "suite.h"
#include "coop_net.h"
#include "wheel_sync.h"

namespace tv {

// Часть призрака друга, которая относится к движению его машины.
struct CarCopy {
    Vehicle car{};
    coop::Pose pose;      // где копия должна быть в этом кадре
    float commanded = 0;  // какую скорость машине-копии задали в прошлом кадре, м/с
    coop::CarDrive drive;
    float last_yaw = 0, yaw_filtered = 0;
    bool angular_valid = false;
    coop::WheelMotion wheel_motion;
    bool yaw_set = false, beyond = false;
    double moved_at = 0;  // когда копию машины вели в прошлый раз
    coop::CarStall stall;
    bool wheels_turning = false;
    float frame_avg = 0.07f;  // сглаженная длина кадра, с
    float error = 0;          // расстояние от копии до точки, где друг должен быть, м
};

// Меняются на ходу в preferences.ini (читаются раз в 2 с, см. live_settings в coop.cpp).
// По замерам в игре: обе команды скорости (режим 3) и вращение корпуса силами игры (zero_angular=2) — рывков больше
// 30 см 2–4% кадров против 17–21% у адаптивного режима 0.
extern int car_wheel_mode, car_forward_flag, car_zero_angular, car_yaw_lead, car_wheel_radius_cm;

void mp_log(const std::string& line);  // журнал синхронизации, определён в coop.cpp
float wrap_degrees(float angle);
Vector3 to_vec(const float* v);

void reset_car_motion(CarCopy& copy);
// Один кадр ведения копии; clock — часы движения (coop::motion_step). true — копию пришлось перенести рывком.
bool move_car(CarCopy& copy, double (*clock)());
coop::WheelDrivePlan apply_car_motion(Vehicle car, const float velocity[3], float yaw_degrees, bool grounded,
                                      bool force_forward = false);
void wheel_note(const coop::WheelDrivePlan& plan, const coop::WheelMotion& motion, bool is_bot);
void orient_car(Vehicle car, Vector3 target, bool place, bool grounded);
void stop_car_motion(Vehicle car);

}  // namespace tv
