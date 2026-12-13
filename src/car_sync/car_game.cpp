// Движение копии машины в игре: задаём ей скорость и поворот по тому, что посчитали car_interp и car_drive.
#include "car_game.h"
#include "parts.h"

namespace tv {

int car_wheel_mode = 3, car_forward_flag = 0, car_zero_angular = 2, car_yaw_lead = 0, car_wheel_radius_cm = 34;

float wrap_degrees(float angle) { return std::fmod(std::fmod(angle + 180.f, 360.f) + 360.f, 360.f) - 180.f; }
Vector3 to_vec(const float* v) { return vec(v[0], v[1], v[2]); }

void reset_car_motion(CarCopy& ghost)
{
    ghost.drive = {};
    ghost.yaw_set = false;
    ghost.angular_valid = false; ghost.yaw_filtered = 0; ghost.frame_avg = 0.07f;
    ghost.moved_at = 0;
    ghost.stall = {};
    ghost.wheel_motion = {};
    ghost.wheels_turning = false;
    ghost.commanded = 0;
    ghost.beyond = false;
}

namespace {
// Замеры копий машин, раз в 5 с одной строкой в лог.
struct CarStats {
    uint64_t frames = 0, moving = 0, wheels = 0, snaps = 0, contact = 0, rest = 0, over = 0;
    double error_sum = 0, behind_sum = 0, speed_asked = 0, speed_real = 0, next = 0;
    float error_max = 0;
} car_stats;
void car_note(Vehicle car, const coop::DriveCommand& command, float asked, float behind)
{
    auto& s = car_stats;
    ++s.frames;
    if (command.snap) ++s.snaps;
    if (command.contact) ++s.contact;
    if (command.rest) ++s.rest;
    if (asked > 1.f && !command.place) {
        ++s.moving;
        s.error_sum += command.error;
        s.behind_sum += behind;
        s.error_max = std::max(s.error_max, command.error);
        if (command.error > 1.f) ++s.over;
        s.speed_asked += asked;
        s.speed_real += ENTITY::GET_ENTITY_SPEED(car);
        if (VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(car)) ++s.wheels;
    }
    if (ctx.now < s.next) return;
    s.next = ctx.now + 5;
    const double n = static_cast<double>(std::max<uint64_t>(s.moving, 1));
    mp_log(format("[LeoniX] mp car: frames %llu moving %llu | error avg %.2f max %.2f m, over 1 m %llu, behind %.2f m | speed %.1f of asked %.1f m/s | "
                  "ground contact %.0f%% | snaps %llu contact %llu rest %llu",
                  static_cast<unsigned long long>(s.frames), static_cast<unsigned long long>(s.moving), s.error_sum / n, s.error_max,
                  static_cast<unsigned long long>(s.over), s.behind_sum / n, s.speed_real / n, s.speed_asked / n, 100.0 * static_cast<double>(s.wheels) / n,
                  static_cast<unsigned long long>(s.snaps), static_cast<unsigned long long>(s.contact),
                  static_cast<unsigned long long>(s.rest)));
    const double next = s.next;
    s = {};
    s.next = next;
}

}  // namespace

// Apply a single velocity command in normal operation. Mode 3 is the old A/B baseline.
// No direct wheel native is known in the bundled SDK; the engine owns the actual animation.
coop::WheelDrivePlan apply_car_motion(Vehicle car, const float velocity[3], float yaw_degrees,
                                      bool grounded, bool force_forward)
{
    Vector3 forward = ENTITY::GET_ENTITY_FORWARD_VECTOR(car);
    const float yaw = yaw_degrees / 57.29578f;
    if (!std::isfinite(forward.x + forward.y + forward.z) ||
        std::sqrt(forward.x*forward.x + forward.y*forward.y + forward.z*forward.z) < .01f)
        forward = vec(-std::sin(yaw), std::cos(yaw), 0.f);
    const float direction[3] = {forward.x, forward.y, forward.z};
    auto mode = static_cast<coop::WheelDriveMode>(car_wheel_mode);
    if (force_forward && mode == coop::WheelDriveMode::Adaptive) mode = coop::WheelDriveMode::Forward;
    const auto plan = coop::wheel_drive_plan(velocity, direction, mode, grounded);
    VEHICLE::SET_VEHICLE_HANDBRAKE(car, FALSE);
    if (plan.forward) VEHICLE::SET_VEHICLE_FORWARD_SPEED(car, plan.speed, car_forward_flag ? TRUE : FALSE);
    if (plan.vector) ENTITY::SET_ENTITY_VELOCITY(car, to_vec(velocity));
    return plan;
}
void wheel_note(const coop::WheelDrivePlan& plan, const coop::WheelMotion& motion, bool is_bot)
{
    struct Stats { double next = 0, omega = 0; unsigned frames = 0, forward = 0, vector = 0; };
    static Stats samples[2];
    auto& stats = samples[is_bot ? 1 : 0];
    ++stats.frames;
    stats.forward += plan.forward ? 1u : 0u;
    stats.vector += plan.vector ? 1u : 0u;
    stats.omega += std::fabs(motion.omega);
    if (ctx.now < stats.next) return;
    mp_log(format("[LeoniX] mp wheels %s: mode %d flag %d | forward %u vector %u frames %u | estimated rolling rad/s %.2f (not measured wheel spin)",
                  is_bot ? "bot" : "copy", car_wheel_mode, car_forward_flag, stats.forward, stats.vector, stats.frames,
                  stats.omega / static_cast<double>(stats.frames)));
    stats = {};
    stats.next = ctx.now + 5;
}
void orient_car(Vehicle car, Vector3 target, bool place, bool grounded)
{
    const Vector3 actual = game_rotation(car);
    const float yaw = std::fabs(coop::wheel_angle_delta(target.z - actual.z));
    const float pitch = std::fabs(coop::wheel_angle_delta(target.x - actual.x));
    const float roll = std::fabs(coop::wheel_angle_delta(target.y - actual.y));
    if (place || !grounded || pitch > 12.f || roll > 12.f) {
        if (place || yaw > .35f || pitch > .35f || roll > .35f) set_game_rotation(car, target);
    } else if (yaw > .35f) {
        // On the ground, allow the engine to handle suspension, pitch and roll.
        set_game_heading(car, target.z);
    }
    if (car_zero_angular == 1) ENTITY::SET_ENTITY_ANGULAR_VELOCITY(car, vec(0, 0, 0));
}
void stop_car_motion(Vehicle car)
{
    // One stop command, not a repeated freeze. Let physics remain active.
    const float zero[3]{};
    apply_car_motion(car, zero, game_heading(car), VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(car) != FALSE);
    VEHICLE::SET_VEHICLE_STEER_BIAS(car, 0.f);
}

bool move_car(CarCopy& ghost, double (*clock)())
{
    // Копия не заморожена: ведём через car_drive, а способ задания скорости выбирает wheel_drive_plan.
    // Реальное вращение колёс остаётся за движком; наличие контакта не доказывает, что они крутятся.
    const auto& pose = ghost.pose;
    const Vector3 current = position(ghost.car);
    const float here[3] = {current.x, current.y, current.z};
    // Свой шаг времени, без обрезки до 0,1 с, как у ctx.dt.
    const double tick = clock();
    const float dt = std::clamp(static_cast<float>(ghost.moved_at > 0 ? tick - ghost.moved_at : ctx.dt), 0.001f, coop::DRIVE_STEP_MAX);
    ghost.moved_at = tick;
    // Физику игра считает только рядом с игроком (опыт: на 90 м машина едет, на 180 м стоит как вкопанная).
    // Дальше ставим копию координатами каждый кадр.
    ghost.beyond = coop::car_beyond_physics(ghost.beyond, distance(to_vec(pose.car_pos), position(ctx.ped)));
    const bool stalled = !ghost.beyond && coop::car_stalled(ghost.stall, here, ghost.commanded,
                                                            VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(ghost.car) != FALSE, ctx.now, dt);
    if (ghost.beyond || stalled) {
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ghost.car, to_vec(pose.car_pos), FALSE, FALSE, FALSE, 0.f);
        orient_car(ghost.car, to_vec(pose.car_rot), true, false);
        const auto plan = apply_car_motion(ghost.car, pose.car_vel, pose.car_rot[2], false, true);
        ghost.wheel_motion.step(plan.speed, pose.car_yaw_rate, dt, static_cast<float>(car_wheel_radius_cm) * .01f);
        wheel_note(plan, ghost.wheel_motion, false);
        ghost.wheels_turning = std::fabs(plan.speed) > .1f;
        ghost.commanded = std::hypot(std::hypot(pose.car_vel[0],pose.car_vel[1]),pose.car_vel[2]);
        ghost.angular_valid = false;
        ghost.drive = {};
        ghost.yaw_set = false;
        ghost.error = 0;
        return false;
    }
    const auto command = coop::car_drive(ghost.drive, pose.car_pos, pose.car_vel, here, ctx.now, dt);
    ghost.error = command.error;
    const float raw_yaw_rate = pose.car_yaw_valid ? pose.car_yaw_rate : (ghost.yaw_set ? wrap_degrees(pose.car_rot[2] - ghost.last_yaw) / 57.29578f / dt : 0.f);
    const float wanted_yaw_rate = std::clamp(raw_yaw_rate, -5.f, 5.f);
    if (!ghost.angular_valid || command.place) ghost.yaw_filtered = wanted_yaw_rate;
    else ghost.yaw_filtered += (-std::expm1(-dt/.045f))*(wanted_yaw_rate-ghost.yaw_filtered);
    ghost.angular_valid = true;
    const float yaw_rate = ghost.yaw_filtered;
    ghost.last_yaw = pose.car_rot[2];
    ghost.yaw_set = true;
    if (command.place) {
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ghost.car, to_vec(pose.car_pos), FALSE, FALSE, FALSE, 0.f);
        VEHICLE::SET_VEHICLE_ENGINE_ON(ghost.car, TRUE, TRUE, FALSE);
    }
    const float asked = std::sqrt(command.velocity[0] * command.velocity[0] + command.velocity[1] * command.velocity[1] +
                                  command.velocity[2] * command.velocity[2]);
    ghost.commanded = asked;
    // Отставание вдоль хода: плюс — копия позади цели, минус — впереди.
    const float pace = std::hypot(pose.car_vel[0], pose.car_vel[1]);
    const float behind = pace > 1.f ? ((pose.car_pos[0] - here[0]) * pose.car_vel[0] + (pose.car_pos[1] - here[1]) * pose.car_vel[1]) / pace : 0.f;
    car_note(ghost.car, command, asked, behind);
    if (command.rest && !command.place) {  // стоит на месте — не дёргаем, только останавливаем колёса
        if (ghost.wheels_turning) stop_car_motion(ghost.car);
        if (std::fabs(wrap_degrees(pose.car_rot[2]-game_heading(ghost.car))) > 1.f)
            orient_car(ghost.car,to_vec(pose.car_rot),false,VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(ghost.car) != FALSE);
        ghost.wheel_motion.stop();
        ghost.wheels_turning = false;
        return command.snap;
    }
    const bool grounded = VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(ghost.car) != FALSE;
    // Поворот показывается на кадр позже места: можно довернуть вперёд на то, что машина повернёт за этот кадр.
    ghost.frame_avg += (dt - ghost.frame_avg) * (-std::expm1(-dt/.12f));
    Vector3 facing = to_vec(pose.car_rot);
    facing.z += yaw_rate * 57.29578f * ghost.frame_avg * static_cast<float>(car_yaw_lead) * .01f;
    if (car_zero_angular != 3 || command.place || !grounded || std::fabs(wrap_degrees(facing.z-game_heading(ghost.car))) > 12.f)
        orient_car(ghost.car, facing, command.place, grounded);
    if (car_zero_angular == 2 && grounded) ENTITY::SET_ENTITY_ANGULAR_VELOCITY(ghost.car, vec(0, 0, yaw_rate));
    // Experimental mode 3: use angular velocity feedback for small ground errors.
    if (car_zero_angular == 3 && grounded) {
        const float error = wrap_degrees(facing.z-game_heading(ghost.car))/57.29578f;
        ENTITY::SET_ENTITY_ANGULAR_VELOCITY(ghost.car,vec(0,0,std::clamp(yaw_rate+4.f*error,-5.f,5.f)));
    }
    const auto plan = apply_car_motion(ghost.car, command.velocity, pose.car_rot[2], grounded);
    ghost.wheel_motion.step(plan.speed, yaw_rate, dt, static_cast<float>(car_wheel_radius_cm) * .01f);
    wheel_note(plan, ghost.wheel_motion, false);
    ghost.wheels_turning = !command.rest;
    VEHICLE::SET_VEHICLE_STEER_BIAS(ghost.car, ghost.wheel_motion.steer);
    return command.snap;
}

}  // namespace tv
