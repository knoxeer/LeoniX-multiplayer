// Где копия друга должна быть в этот момент: буфер кадров, интерполяция и продолжение движения (машины и пешеходы).
#include "coop_net.h"

#include <algorithm>
#include <cmath>

namespace tv::coop {
namespace {
float lerp(float a, float b, float t) { return a + (b - a) * t; }
// Угол в градусах по кратчайшей дуге: 350° → 10° идёт через 0°, а не назад через 180°.
float lerp_angle(float a, float b, float t)
{
    float d = std::fmod(b - a, 360.f);
    if (d > 180.f) d -= 360.f;
    if (d < -180.f) d += 360.f;
    return a + d * t;
}
float wrap_angle(float a)
{
    a = std::fmod(a + 180.f, 360.f);
    if (a < 0) a += 360.f;
    return a - 180.f;
}
// Вращение игры (порядок 2): R = Rz(z) · Rx(x) · Ry(y), углы в градусах; x — наклон вперёд, y — крен, z — курс.
struct Quat {
    double w, x, y, z;
};
Quat mul(const Quat& a, const Quat& b)
{
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
Quat from_euler(const float rot[3])
{
    constexpr double HALF = 3.14159265358979323846 / 360.0;
    const Quat qx{std::cos(rot[0] * HALF), std::sin(rot[0] * HALF), 0, 0};
    const Quat qy{std::cos(rot[1] * HALF), 0, std::sin(rot[1] * HALF), 0};
    const Quat qz{std::cos(rot[2] * HALF), 0, 0, std::sin(rot[2] * HALF)};
    return mul(mul(qz, qx), qy);
}
void to_euler(const Quat& q, float rot[3])
{
    constexpr double DEG = 180.0 / 3.14159265358979323846;
    // Нужные элементы матрицы поворота: R21 = sin x, R20 = −cos x sin y, R22 = cos x cos y, R01 = −sin z cos x, R11 = cos z cos x.
    const double r21 = 2 * (q.y * q.z + q.w * q.x), r20 = 2 * (q.x * q.z - q.w * q.y), r22 = 1 - 2 * (q.x * q.x + q.y * q.y);
    const double r01 = 2 * (q.x * q.y - q.w * q.z), r11 = 1 - 2 * (q.x * q.x + q.z * q.z);
    rot[0] = static_cast<float>(std::asin(std::clamp(r21, -1.0, 1.0)) * DEG);
    rot[1] = static_cast<float>(std::atan2(-r20, r22) * DEG);
    rot[2] = static_cast<float>(std::atan2(-r01, r11) * DEG);
}
}  // namespace

void rotation_slerp(const float from[3], const float to[3], float t, float out[3])
{
    Quat a = from_euler(from), b = from_euler(to);
    double dot = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (dot < 0) b = {-b.w, -b.x, -b.y, -b.z}, dot = -dot;  // кратчайший путь
    double ka = 1 - t, kb = t;
    if (dot < 0.9995) {
        const double angle = std::acos(std::clamp(dot, -1.0, 1.0)), sine = std::sin(angle);
        ka = std::sin((1 - t) * angle) / sine;
        kb = std::sin(t * angle) / sine;
    }
    Quat q{ka * a.w + kb * b.w, ka * a.x + kb * b.x, ka * a.y + kb * b.y, ka * a.z + kb * b.z};
    const double norm = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (norm < 1e-9) {
        for (int i = 0; i < 3; ++i) out[i] = to[i];
        return;
    }
    q = {q.w / norm, q.x / norm, q.y / norm, q.z / norm};
    to_euler(q, out);
}

namespace {
// Кривая Эрмита: проходит через оба снимка с их скоростями — машина не «ломается» на поворотах между снимками.
float hermite(float p0, float v0, float p1, float v1, float span, float t)
{
    const float t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * p0 + (t3 - 2 * t2 + t) * span * v0 + (-2 * t3 + 3 * t2) * p1 + (t3 - t2) * span * v1;
}
bool same_car(const PlayerState& a, const PlayerState& b)
{
    return (a.flags & FLAG_VEHICLE) && (b.flags & FLAG_VEHICLE) && a.car_model == b.car_model && a.car_id == b.car_id && a.car_epoch == b.car_epoch;
}
float hermite_velocity(float p0, float v0, float p1, float v1, float span, float t)
{
    const float t2 = t*t;
    return (6.f*t*(1.f-t))*(p1-p0)/span + (3.f*t2-4.f*t+1.f)*v0 + (3.f*t2-2.f*t)*v1;
}

// Exact integral of a velocity vector rotating at constant turn rate, with a smooth
// cosine-free braking envelope over the final half of the bounded prediction window.
void predict_car(const PlayerState& a, const PlayerState& b, float span, double elapsed, Pose* out)
{
    const float horizon = std::max(.01f, tuned(TUNE_PREDICT_CAR));
    const float h = std::clamp(static_cast<float>(elapsed), 0.f, horizon);
    const float brake = horizon*.5f;
    const float u = std::clamp((h-brake)/brake, 0.f, 1.f);
    const float scale = 1.f-u*u*(3.f-2.f*u);
    // Integrate the smoothstep speed envelope analytically to an effective travel time.
    const float travel = std::min(h, brake) + brake*(u-u*u*u+.5f*u*u*u*u);
    float omega = 0.f, yaw = 0.f;
    if (span > .005f && span < .35f && same_car(a,b)) {
        const float va = std::hypot(a.car_vel[0], a.car_vel[1]), vb = std::hypot(b.car_vel[0], b.car_vel[1]);
        yaw = std::clamp(wrap_angle(b.car_rot[2]-a.car_rot[2]) / (57.2957795f*span), -4.f, 4.f);
        if (va > 2.f && vb > 2.f) {
            const float cross = a.car_vel[0]*b.car_vel[1]-a.car_vel[1]*b.car_vel[0];
            const float dot = a.car_vel[0]*b.car_vel[0]+a.car_vel[1]*b.car_vel[1];
            omega = std::clamp(std::atan2(cross,dot)/span, -3.f, 3.f);
        }
    }
    const float theta = omega*travel;
    const float c = std::cos(theta), sn = std::sin(theta);
    const float A = std::fabs(omega) > .001f ? sn/omega : travel;
    const float B = std::fabs(omega) > .001f ? (1.f-c)/omega : 0.f;
    out->car_pos[0] = b.car_pos[0] + A*b.car_vel[0] - B*b.car_vel[1];
    out->car_pos[1] = b.car_pos[1] + B*b.car_vel[0] + A*b.car_vel[1];
    out->car_pos[2] = b.car_pos[2] + travel*b.car_vel[2];
    out->car_vel[0] = scale*(c*b.car_vel[0]-sn*b.car_vel[1]);
    out->car_vel[1] = scale*(sn*b.car_vel[0]+c*b.car_vel[1]);
    out->car_vel[2] = scale*b.car_vel[2];
    if (span > .005f && span < .35f && same_car(a,b)) rotation_slerp(a.car_rot,b.car_rot,1.f+travel/span,out->car_rot);
    out->car_yaw_rate = yaw*scale;
    out->car_yaw_valid = true;
}

void pose_of(const PlayerState& s, Pose* out)
{
    for (int i = 0; i < 3; ++i) {
        out->pos[i] = s.pos[i];
        out->car_pos[i] = s.car_pos[i];
        out->car_rot[i] = s.car_rot[i];
        out->car_vel[i] = s.car_vel[i];
        out->vel[i] = 0;
    }
    out->heading = s.heading;
    out->speed = s.speed;
    out->in_car = (s.flags & FLAG_VEHICLE) != 0;
    out->car_id = s.car_id; out->car_epoch = s.car_epoch; out->car_model = s.car_model;
    out->car_yaw_rate = 0; out->car_yaw_valid = false;
}
}  // namespace

void Interpolator::reset() { *this = Interpolator(); }

double Interpolator::target_delay() const
{
    // Интервал между кадрами плюс запас на неровность прихода: при 15 кадрах/с и ровной сети ≈ 0.08 с.
    return std::clamp(1.4 * std::min(interval_, .14) + tuned(TUNE_JITTER_K) * jitter_ + 0.012, static_cast<double>(tuned(TUNE_DELAY_MIN)), DELAY_MAX);
}

bool Interpolator::push(const PlayerState& state, uint32_t sent_ms, double arrived)
{
    // Часы друга прыгнули больше чем на 10 с (перезапуск игры, другой компьютер под тем же номером): начинаем заново.
    if (started_ && std::abs(static_cast<int64_t>(static_cast<int32_t>(sent_ms - last_ms_))) > 10000) reset();
    if (!started_) {
        started_ = true;
        base_ = 0;
        last_ms_ = sent_ms;
    }
    // Развёртка 32-битных часов: разница со знаком переживает переход через 0.
    const int32_t step = static_cast<int32_t>(sent_ms - last_ms_);
    const double sent = base_ + step / 1000.0;
    if (step > 0) {
        base_ = sent;
        last_ms_ = sent_ms;
    }
    if (!frames_.empty() && sent <= frames_.front().sent) return false;
    if (step < 0 && sampled_ && sent < last_playback_ - .15) return false;
    for (const auto& frame : frames_)
        if (frame.sent == sent) return false;
    // Смещение часов: самый быстрый путь за последние кадры. Задержка в очередях сети к нему добавляется сверху.
    if (step >= 0) offsets_.push_back(arrived - sent);
    if (offsets_.size() > 64) offsets_.erase(offsets_.begin());
    const double fastest = *std::min_element(offsets_.begin(), offsets_.end());
    if (frames_.empty()) offset_ = fastest;
    else {
        const double late = std::max(0.0, (arrived - sent) - fastest);
        if (step > 0) jitter_ += (late - jitter_) * (late > jitter_ ? .22 : .055);  // как в RFC 3550: сглаживание 1/8
        offset_ = fastest;
        const double gap = sent - frames_.back().sent;
        if (gap > 0.005 && gap < 0.35) interval_ += (gap - interval_) * (gap < interval_ ? .22 : .10);
    }
    Frame frame{sent, state};
    auto at = std::upper_bound(frames_.begin(), frames_.end(), sent, [](double t, const Frame& f) { return t < f.sent; });
    frames_.insert(at, std::move(frame));
    if (frames_.size() > KEEP) frames_.erase(frames_.begin());
    return true;
}

// Копия шла наугад, а потом пришли настоящие кадры: точка, по которой её надо вести, прыгает назад. Вместо
// прыжка запоминаем разницу между тем, где копия была (плюс шаг по скорости), и новой точкой, и гасим её
// за BLEND_TIME. В обычном движении поправки нет — копия идёт точно по кадрам. Больше BLEND_MAX — переносим сразу.
bool Interpolator::sample(double now, double dt, Pose* out)
{
    if (!sample_raw(now, dt, out)) return false;
    const bool car = out->in_car;
    const double newest = frames_.back().sent;
    const bool fresh = newest != newest_;
    newest_ = newest;
    const float step = static_cast<float>(std::clamp(dt, 0.0, 0.4));
    const float fade = std::exp(-step / tuned(TUNE_BLEND_TIME));
    const bool identity_change = car && (out->car_id != shown_car_id_ || out->car_epoch != shown_car_epoch_ || out->car_model != shown_car_model_);
    if (!shown_ || car != shown_car_ || identity_change) {
        for (float& v : fix_pos_) v = 0;
        for (float& v : fix_car_pos_) v = 0;
        for (float& v : fix_rot_) v = 0;
        fix_heading_ = 0;
    } else {
        for (int i = 0; i < 3; ++i) fix_pos_[i] *= fade, fix_rot_[i] *= fade, fix_car_pos_[i] *= fade;
        fix_heading_ *= fade;
        if (shown_extra_ && fresh && car) {
            float want[3], gap2 = 0;
            for (int i = 0; i < 3; ++i) {
                want[i] = shown_car_pos_[i] + shown_car_vel_[i]*step - out->car_pos[i];
                gap2 += want[i]*want[i];
            }
            const float speed = std::hypot(out->car_vel[0],out->car_vel[1]);
            const float limit = std::clamp(3.f + .12f*speed, 3.f, 12.f);
            if (gap2 < limit*limit) {
                for (int i = 0; i < 3; ++i) {
                    fix_car_pos_[i] = want[i];
                    fix_rot_[i] = std::clamp(wrap_angle(shown_rot_[i]-out->car_rot[i]), -60.f, 60.f);
                }
                fix_rot_[2] = std::clamp(wrap_angle(shown_rot_[2]+shown_car_yaw_rate_*57.2957795f*step-out->car_rot[2]),-60.f,60.f);
            } else for (int i = 0; i < 3; ++i) fix_car_pos_[i] = fix_rot_[i] = 0;
        } else if (shown_extra_ && fresh) {
            float gap = 0;
            float want[3];
            for (int i = 0; i < 3; ++i) {
                want[i] = shown_pos_[i] + out->vel[i] * step - out->pos[i];
                gap += want[i] * want[i];
            }
            if (std::sqrt(gap) < BLEND_MAX) {
                for (int i = 0; i < 3; ++i) fix_pos_[i] = want[i];
                fix_heading_ = lerp_angle(out->heading, shown_heading_, 1.f) - out->heading;
                for (int i = 0; i < 3; ++i) fix_rot_[i] = lerp_angle(out->car_rot[i], shown_rot_[i], 1.f) - out->car_rot[i];
            } else {
                for (int i = 0; i < 3; ++i) fix_pos_[i] = fix_rot_[i] = 0;
                fix_heading_ = 0;
            }
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (car) {
            out->car_pos[i] += fix_car_pos_[i];
            // Derivative of exponentially decaying position correction.
            out->car_vel[i] -= fix_car_pos_[i] / std::max(.05f, tuned(TUNE_BLEND_TIME));
            out->pos[i] = out->car_pos[i];
            out->vel[i] = out->car_vel[i];
        } else out->pos[i] += fix_pos_[i];
        shown_car_pos_[i] = out->car_pos[i];
        shown_car_vel_[i] = out->car_vel[i];
        out->car_rot[i] = wrap_angle(out->car_rot[i] + fix_rot_[i]);
        shown_pos_[i] = out->pos[i];
        shown_rot_[i] = out->car_rot[i];
    }
    out->heading = out->heading + fix_heading_;
    if (out->heading < 0) out->heading += 360.f;
    if (out->heading >= 360.f) out->heading -= 360.f;
    if (car) {
        out->car_yaw_rate = std::clamp(out->car_yaw_rate - fix_rot_[2]/(57.2957795f*std::max(.05f,tuned(TUNE_BLEND_TIME))), -5.f, 5.f);
        out->heading = out->car_rot[2];
        out->speed = std::hypot(std::hypot(out->car_vel[0],out->car_vel[1]),out->car_vel[2]);
    }
    shown_car_yaw_rate_ = out->car_yaw_rate;
    shown_car_id_ = out->car_id; shown_car_epoch_ = out->car_epoch; shown_car_model_ = out->car_model;
    shown_heading_ = out->heading;
    shown_extra_ = out->extrapolated;
    shown_car_ = car;
    shown_ = true;
    return true;
}

bool Interpolator::sample_raw(double now, double dt, Pose* out)
{
    if (frames_.empty()) return false;
    // Задержка меняется плавно (до 5% времени): копия не дёргается при её подстройке.
    const double target = target_delay();
    // Поправка часов тоже плавная: применённая разом, она двигает всю цель скачком (20 мс на 35 м/с — это 0,7 м).
    // Разница больше четверти секунды — это уже не дрожание сети, берём сразу.
    if (!sampled_) delay_ = target, used_offset_ = offset_;
    else {
        const double limit = 0.05 * std::max(dt, 0.0);
        delay_ += std::clamp(target - delay_, -limit, .30 * std::max(dt, 0.0));
        if (std::fabs(offset_ - used_offset_) > 0.25) used_offset_ = offset_;
        else used_offset_ += std::clamp(offset_ - used_offset_, -limit, limit);
    }
    sampled_ = true;
    const double at = std::max(last_playback_, now - used_offset_ - delay_);
    last_playback_ = at;  // момент на часах отправителя, который показываем
    // Старые кадры, которые уже не понадобятся, убираем. Слева оставляем два: один — опора, второй — для
    // касательной кривой пешехода.
    while (frames_.size() > 3 && frames_[2].sent <= at) frames_.erase(frames_.begin());
    const Frame& first = frames_.front();
    if (frames_.size() == 1 || at <= first.sent) {
        pose_of(first.state, out);
        out->extrapolated = false;
        if (at < first.sent && out->in_car) for (float& v : out->car_vel) v = 0.f;
        if (at > first.sent) {
            // Один кадр и время ушло вперёд: продолжаем по скорости машины (у пешехода скорости нет).
            if (out->in_car) predict_car(first.state, first.state, 0.f, at-first.sent, out);
            out->extrapolated = true;
        }
        return true;
    }
    // Пара кадров вокруг показываемого момента; новее последнего ничего нет — два последних, и продолжаем по ним.
    size_t ia = 0;
    while (ia + 2 < frames_.size() && frames_[ia + 1].sent <= at) ++ia;
    const Frame* a = &frames_[ia];
    const Frame* b = &frames_[ia + 1];
    const bool beyond = at > b->sent;
    const float span = static_cast<float>(b->sent - a->sent);
    const double clamped = beyond ? std::min(at, b->sent + static_cast<double>(tuned(TUNE_PREDICT_CAR))) : at;
    const float t = span > .0001f ? static_cast<float>((clamped - a->sent) / span) : 1.f;  // 0..1 между кадрами, >1 — продолжение
    const auto& sa = a->state;
    const auto& sb = b->state;
    pose_of(sb, out);
    out->extrapolated = beyond && at > b->sent;
    const bool walk = span > 0.005f && span < 1.f;
    // Пешеход — по кривой Эрмита с касательными по соседним кадрам (Катмулл — Ром для неравных промежутков):
    // на поворотах копия идёт дугой, а не ломаной. Соседа нет — касательная по самой паре, то есть прямая.
    auto tangent = [&](size_t k, int i) {
        const size_t lo = k > 0 ? k - 1 : k, hi = k + 1 < frames_.size() ? k + 1 : k;
        const double gap = frames_[hi].sent - frames_[lo].sent;
        if (hi == lo || gap <= 0.005 || gap > 1.0) return 0.f;
        return static_cast<float>((frames_[hi].state.pos[i] - frames_[lo].state.pos[i]) / gap);
    };
    const bool same_place = !((sa.flags ^ sb.flags) & FLAG_VEHICLE);
    // Наугад пешеход не идёт прямо с полной скоростью, а плавно тормозит: путь v·τ·(1 − e^(−Δt/τ)) — не дальше v·τ.
    // Пешеход наугад — недолго: он поворачивает резко, и прямая быстро уводит копию не туда.
    const float walk_glide = tuned(TUNE_WALK_GLIDE);
    const float glide = beyond ? walk_glide * (1.f - std::exp(-(t - 1) * span / walk_glide)) : 0.f;
    for (int i = 0; i < 3; ++i) {
        out->vel[i] = walk ? (sb.pos[i] - sa.pos[i]) / span : 0.f;
        if (beyond) out->pos[i] = sb.pos[i] + out->vel[i] * glide;
        else if (walk && same_place) out->pos[i] = hermite(sa.pos[i], tangent(ia, i), sb.pos[i], tangent(ia + 1, i), span, t);
        else out->pos[i] = lerp(sa.pos[i], sb.pos[i], t);
    }
    if (!beyond) {
        out->heading = lerp_angle(sa.heading, sb.heading, t);
        out->speed = lerp(sa.speed, sb.speed, t);
    }
    if (same_car(sa, sb)) {
        if (beyond) predict_car(sa,sb,span,at-b->sent,out);
        else {
            // Guard bad endpoint velocities and long packet gaps. Use the analytic
            // derivative of exactly the curve being displayed, not lerp(v0,v1).
            const float safe_span = std::max(span,.001f);
            float sec[3], v0[3], v1[3];
            for (int i = 0; i < 3; ++i) sec[i] = (sb.car_pos[i]-sa.car_pos[i])/safe_span;
            const float sec_speed = std::hypot(std::hypot(sec[0],sec[1]),sec[2]);
            const float tolerance = std::clamp(4.f + .35f*sec_speed, 4.f, 30.f);
            for (int i = 0; i < 3; ++i) {
                v0[i] = sec[i] + std::clamp(sa.car_vel[i]-sec[i],-tolerance,tolerance);
                v1[i] = sec[i] + std::clamp(sb.car_vel[i]-sec[i],-tolerance,tolerance);
                if (span < .005f || span > .35f) v0[i] = v1[i] = sec[i];
                out->car_pos[i] = hermite(sa.car_pos[i],v0[i],sb.car_pos[i],v1[i],safe_span,t);
                out->car_vel[i] = hermite_velocity(sa.car_pos[i],v0[i],sb.car_pos[i],v1[i],safe_span,t);
            }
            rotation_slerp(sa.car_rot,sb.car_rot,t,out->car_rot);
            out->car_yaw_rate = std::clamp(wrap_angle(sb.car_rot[2]-sa.car_rot[2])/(57.2957795f*safe_span),-5.f,5.f);
            out->car_yaw_valid = true;
        }
    } else if (!beyond && t < 1 && ((sa.flags | sb.flags) & FLAG_VEHICLE)) {
        // Do not blend different vehicle identities or ownership epochs.
        pose_of(sa,out);
    } else if (beyond && out->in_car) predict_car(sb,sb,0.f,at-b->sent,out);
    return true;
}
}  // namespace tv::coop
