// Расчёт ведения копии машины: какую скорость задать, когда переставить, стоит ли она. Игру не трогает.
#include "coop_net.h"

#include <algorithm>
#include <cmath>

namespace tv::coop {
bool same_ride(const float seen[3], const float real[3], float speed, bool seated)
{
    const float dx = seen[0] - real[0], dy = seen[1] - real[1], dz = seen[2] - real[2];
    const float limit = 6.f + 0.8f * std::clamp(speed, 0.f, 100.f);
    return std::sqrt(dx * dx + dy * dy + dz * dz) < (seated ? 2.f * limit + 4.f : limit);
}
bool car_beyond_physics(bool was_beyond, float distance) { return distance > (was_beyond ? PHYSICS_ENTER : PHYSICS_LEAVE); }
bool car_stalled(CarStall& s, const float current[3], float asked_speed, bool on_wheels, double now, float dt)
{
    if (now < s.until) {
        s.seen = false;
        return true;
    }
    const float moved = std::sqrt((current[0] - s.last[0]) * (current[0] - s.last[0]) + (current[1] - s.last[1]) * (current[1] - s.last[1]) +
                                  (current[2] - s.last[2]) * (current[2] - s.last[2]));
    const bool hangs = s.seen && !on_wheels && asked_speed > 3.f && moved < 0.05f * asked_speed * dt;
    s.still = hangs ? s.still + dt : 0.f;
    s.seen = true;
    for (int i = 0; i < 3; ++i) s.last[i] = current[i];
    if (s.still < STALL_AFTER) return false;
    s.still = 0;
    s.seen = false;
    s.until = now + STALL_HOLD;
    return true;
}
float car_snap_distance(float speed) { return tuned(TUNE_CAR_SNAP) + 0.2f * std::max(speed, 0.f); }

DriveCommand car_drive(CarDrive& d, const float target[3], const float target_velocity[3], const float current[3], double now, float dt)
{
    DriveCommand out;
    dt = std::clamp(dt, 0.001f, DRIVE_STEP_MAX);
    float error[3];
    for (int i = 0; i < 3; ++i) error[i] = target[i] - current[i];
    const float flat = std::hypot(error[0], error[1]);
    out.error = std::sqrt(flat * flat + error[2] * error[2]);
    // Anti-jitter hotfix: smooth the feedforward itself, not just the position
    // correction. A small derivative spike must not become a physics command.
    // Use faster tracking for real large changes (braking, impact, sharp turn).
    float feed[3] = {target_velocity[0], target_velocity[1], target_velocity[2]};
    if (d.started && d.command_valid) {
        const float change = std::hypot(target_velocity[0]-d.last_velocity[0],
                                        target_velocity[1]-d.last_velocity[1]);
        const float tau_xy = .055f - .035f * std::clamp((change-1.5f)/5.f,0.f,1.f);
        for (int i = 0; i < 3; ++i) {
            const float dv = target_velocity[i] - d.last_velocity[i];
            const float tau = i < 2 ? tau_xy : (.090f - .065f*std::clamp((std::fabs(dv)-.6f)/3.f,0.f,1.f));
            feed[i] = d.last_velocity[i] + (-std::expm1(-dt/tau))*dv;
        }
    }
    const float speed = std::hypot(feed[0], feed[1]);
    // Что игра сделала с нашей прошлой командой: долго не проезжаем и близко — копию что-то держит или толкнуло.
    // Среднее за ~0.2 с: один неровный кадр (при 13 FPS это обычное дело) ударом не считается.
    if (d.started && d.command_valid) {
        const float vblend = -std::expm1(-dt/.065f);
        for (int i = 0; i < 3; ++i) {
            const float actual = std::clamp((current[i]-d.last_pos[i])/dt,-300.f,300.f);
            d.measured_velocity[i] += vblend*(actual-d.measured_velocity[i]);
        }
        const float blend = -std::expm1(-dt / 0.2f);
        for (int i = 0; i < 2; ++i) d.lost[i] += blend * (d.command[i] - (current[i] - d.last_pos[i]) / dt - d.lost[i]);
        if (std::hypot(d.lost[0], d.lost[1]) > 4.f + 0.3f * speed) d.contact_until = now + CONTACT_HOLD;
    }
    out.contact = now < d.contact_until;
    const bool first = !d.started;
    d.started = true;
    for (int i = 0; i < 3; ++i) d.last_pos[i] = current[i], d.last_target[i] = target[i], d.last_velocity[i] = feed[i];

    auto stop = [&] {
        d.carry[0] = d.carry[1] = 0;
        d.lost[0] = d.lost[1] = 0;
        d.command_valid = false;
        d.correction_valid = false;
        for (int i = 0; i < 3; ++i) d.correction[i] = d.correction_rate[i] = d.measured_velocity[i] = 0.f;
    };
    const bool far_off = flat > car_snap_distance(speed) || std::fabs(error[2]) > 3.f;
    if (first || (far_off && now - d.snapped_at >= SNAP_PAUSE)) {
        out.place = true;
        out.snap = !first;
        if (!first) d.snapped_at = now;
        d.resting = false;
        d.contact_until = 0;
        out.contact = false;
        for (int i = 0; i < 3; ++i) out.velocity[i] = target_velocity[i], d.last_pos[i] = target[i];
        stop();
        for (int i = 0; i < 3; ++i) d.measured_velocity[i] = target_velocity[i];
        return out;
    }
    const float sent = std::hypot(std::hypot(target_velocity[0], target_velocity[1]),target_velocity[2]);
    if (d.resting) {
        if (std::max(speed, sent) > REST_LEAVE_SPEED || flat > REST_LEAVE_GAP || std::fabs(error[2]) > 0.8f) d.resting = false;
    } else if (sent < REST_ENTER_SPEED && speed < REST_ENTER_SPEED && flat < REST_ENTER_GAP && std::fabs(error[2]) < 0.4f) {
        d.resting = true;
        out.place = true;  // один раз ставим ровно и дальше не трогаем
        for (int i = 0; i < 3; ++i) d.last_pos[i] = target[i];
    }
    if (d.resting) {
        out.rest = true;
        stop();
        return out;
    }
    // На очень длинном кадре поправка не больше 0.8 ошибки за кадр, иначе копию проносит мимо цели.
    // После затора (pace < 1) догоняем мягче, чтобы возврат не выглядел рывком.
    const float wanted = tuned(TUNE_CAR_GAIN);
    const float gain = std::min(wanted, 0.8f / dt) * (out.contact ? 0.35f : 1.f);
    const float limit = out.contact ? 2.f : 4.f + 0.25f * speed;
    // Накопленная поправка добирает то, что игра недодаёт постоянно (трение, тормоза). Считается вдоль и поперёк
    // хода, поэтому поворачивается вместе с машиной. Копим только на ходу, при малой ошибке и без ударов.
    float along[2] = {1, 0};
    if (speed > 1.f) along[0] = feed[0] / speed, along[1] = feed[1] / speed;
    const float side[2] = {-along[1], along[0]};
    const float gap[2] = {error[0] * along[0] + error[1] * along[1], error[0] * side[0] + error[1] * side[1]};
    for (int i = 0; i < 2; ++i) {
        if (out.contact) d.carry[i] = 0;
        else if (flat > 2.f || speed <= 1.f) d.carry[i] *= std::exp(-3.f * dt);
        else d.carry[i] = std::clamp(d.carry[i] + tuned(TUNE_CAR_BIAS) * gap[i] * dt, -3.f, 3.f);
    }
    // Damped position correction. A first-order response cannot overshoot a
    // fixed target as the former jerk-limited correction rate could.
    float wanted_correction[3];
    for (int i = 0; i < 3; ++i) {
        const float derivative = i < 2 && d.command_valid && !out.contact ? .06f * (feed[i]-d.measured_velocity[i]) : 0.f;
        // Continuous soft dead zone: avoid fighting centimetre-scale position and suspension movement.
        const float dead = i < 2 ? .025f : .065f;
        const float e = std::copysign(std::max(0.f,std::fabs(error[i])-dead),error[i]);
        wanted_correction[i] = gain*e + std::clamp(derivative,-1.f,1.f);
        if (i < 2) wanted_correction[i] += along[i]*d.carry[0] + side[i]*d.carry[1];
    }
    const float magnitude = std::hypot(std::hypot(wanted_correction[0],wanted_correction[1]),wanted_correction[2]);
    if (magnitude > limit) for (float& x : wanted_correction) x *= limit/magnitude;
    for (int i = 0; i < 3; ++i) {
        if (!d.correction_valid) d.correction[i] = d.correction_rate[i] = 0.f;
        const float diff = wanted_correction[i]-d.correction[i];
        const float tau = i < 2 ? (out.contact ? .13f : .065f) : .12f;
        const float rate = out.contact ? 12.f : 35.f;
        const float delta = std::clamp((-std::expm1(-dt/tau))*diff,-rate*dt,rate*dt);
        d.correction[i] = std::clamp(d.correction[i]+delta,-limit,limit);
        d.correction_rate[i] = delta/dt;
        out.velocity[i] = feed[i]+d.correction[i];
        d.command[i] = out.velocity[i];
    }
    d.correction_valid = true;
    d.command_valid = true;
    return out;
}
}  // namespace tv::coop
