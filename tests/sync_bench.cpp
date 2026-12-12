// project: TheVild
// Стенд синхронизации: настоящий код мода (кодек кадров, расписание отправки, буфер копий, ведение машины) без игры.
// Друг идёт или едет по известному пути, его кадры проходят через смоделированную сеть (пинг, неровность, потери,
// перепутанный порядок) при разном FPS, а у нас копия показывается по буферу. Меряем, насколько копия отходит от
// настоящего пути и сколько раз она дёргается.
//
//   sync-tests.exe            таблица по всем сценариям; код возврата 1, если хорошие условия хуже допустимого
//   sync-tests.exe --csv F    то же и строки в CSV (для сравнения до и после изменения)
#include "coop_net.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <random>
#include <string>
#include <vector>

using namespace tv::coop;

namespace {
constexpr double PI = 3.14159265358979323846;

// Путь: отрезки и дуги. Положение и курс по пройденному расстоянию.
struct Piece {
    double length;  // м
    double turn;    // градусы на весь кусок: 0 — прямая, + влево, − вправо
};
struct Place {
    double x, y, heading;  // курс как в игре: 0 — на север (+y), против часовой стрелки
};
class Track {
public:
    explicit Track(std::vector<Piece> pieces) : pieces_(std::move(pieces))
    {
        for (const auto& p : pieces_) total_ += p.length;
    }
    // Путь не обязан замыкаться: после последнего куска он продолжается первым от того места, где кончился.
    Place at(double s) const
    {
        s = std::max(s, 0.0);
        Place place{0, 0, 0};
        for (size_t k = 0;; ++k) {
            const auto& p = pieces_[k % pieces_.size()];
            const double run = std::min(s, p.length);
            const double h0 = place.heading * PI / 180;
            if (p.turn == 0) {
                place.x += -std::sin(h0) * run;
                place.y += std::cos(h0) * run;
            } else {
                const double radius = p.length / (std::fabs(p.turn) * PI / 180);
                const double swing = p.turn * PI / 180 * run / p.length;
                // Дуга: центр слева (поворот влево) или справа.
                const double side = p.turn > 0 ? 1 : -1;
                const double cx = place.x + side * -std::cos(h0) * radius, cy = place.y + side * -std::sin(h0) * radius;
                const double h1 = h0 + swing;
                place.x = cx + side * std::cos(h1) * radius;
                place.y = cy + side * std::sin(h1) * radius;
                place.heading += p.turn * run / p.length;
            }
            s -= run;
            if (s <= 0) break;
        }
        (void)total_;
        place.heading = std::fmod(place.heading + 540.0, 360.0) - 180.0;
        return place;
    }

private:
    std::vector<Piece> pieces_;
    double total_ = 0;
};

struct Scenario {
    const char* name;
    bool car;
    Track track;
    double speed;      // м/с
    double wobble;     // доля колебания скорости (газ и тормоз)
};
struct Network {
    const char* name;
    double ping_ms, jitter_ms, loss, reorder;
    bool stalls = false;  // раз в 8 с сеть «замирает» на 0,3 с, и застрявшие пакеты приходят пачкой
    bool gate = false;    // при этих условиях копия обязана быть гладкой: иначе стенд падает
    double drift = 0;     // часы друга спешат: доля (0,001 — на 1 мс в секунду)
};
struct Truth {
    float pos[3];
    float heading;
    float vel[3];
    float speed;
};

Truth truth_at(const Scenario& sc, double t)
{
    // Скорость колеблется с периодом 6 с: пройденный путь — интеграл.
    const double w = 2 * PI / 6;
    const double s = sc.speed * (t + sc.wobble * (1 - std::cos(w * t)) / w);
    const double v = sc.speed * (1 + sc.wobble * std::sin(w * t));
    const Place p = sc.track.at(s), q = sc.track.at(s + 0.05);
    Truth out{};
    out.pos[0] = static_cast<float>(p.x);
    out.pos[1] = static_cast<float>(p.y);
    out.pos[2] = 30.f;
    out.heading = static_cast<float>(p.heading);
    const double dx = q.x - p.x, dy = q.y - p.y, len = std::max(std::hypot(dx, dy), 1e-6);
    out.vel[0] = static_cast<float>(dx / len * v);
    out.vel[1] = static_cast<float>(dy / len * v);
    out.speed = static_cast<float>(v);
    return out;
}

PlayerState state_of(const Scenario& sc, const Truth& truth)
{
    PlayerState s;
    s.flags = FLAG_READY;
    s.ped_model = 0x705E61F2;
    s.nick = "Bench";
    for (int i = 0; i < 3; ++i) s.pos[i] = truth.pos[i];
    s.heading = truth.heading < 0 ? truth.heading + 360 : truth.heading;
    s.speed = truth.speed;
    if (sc.car) {
        s.flags |= FLAG_VEHICLE | FLAG_DRIVER;
        s.car_model = 0xB779A091;
        s.seat = -1;
        for (int i = 0; i < 3; ++i) s.car_pos[i] = truth.pos[i], s.car_vel[i] = truth.vel[i];
        s.car_rot[2] = truth.heading;
        s.car_id = make_car_id(1, 1);
    }
    return s;
}

struct Packet {
    double arrive;
    std::string data;
};
struct Result {
    double lag_ms = 0, path_mean = 0, path_p95 = 0, path_max = 0, now_mean = 0, stutter_per_min = 0, turn_stutter_per_min = 0, jump_max = 0, turn_max = 0,
           extra_share = 0;
    int snaps = 0, frames = 0;
};

double percentile(std::vector<double> v, double share)
{
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, static_cast<size_t>(share * static_cast<double>(v.size())))];
}

float angle_gap(float a, float b)
{
    float d = std::fmod(a - b + 540.f, 360.f) - 180.f;
    return std::fabs(d);
}

Result run(const Scenario& sc, const Network& net, double fps_send, double fps_show, unsigned seed)
{
    constexpr double DURATION = 90, WARMUP = 5;
    constexpr double SENDER_CLOCK = 123.456;  // часы друга идут от другого нуля
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> unit(0, 1);
    // Отправитель: кадры игры с разбросом ±15%, расписание отправки как в моде, кодек как в моде.
    std::vector<Packet> wire;
    double t = 0, send_at = 0, sent_at = -1, key_at = 0;
    PlayerState last_sent;
    while (t < DURATION) {
        const Truth truth = truth_at(sc, t);
        PlayerState mine = state_of(sc, truth);
        if (send_due(t, send_at, 1.0 / 30, 1 / fps_send)) {
            send_at = send_mark(t, send_at, 1.0 / 30);
            const bool changed = sent_at < 0 || state_changed(mine, last_sent);
            if (sent_at < 0 || send_due(t, sent_at, send_interval(50, changed), 1 / fps_send)) {
                mine.sent_ms = static_cast<uint32_t>((t * (1 + net.drift) + SENDER_CLOCK) * 1000);
                mine.timed = true;
                const bool key = sent_at < 0 || t >= key_at || needs_key(mine, last_sent);
                if (key) key_at = t + 1;
                sent_at = send_mark(t, sent_at, send_interval(50, changed));
                last_sent = mine;
                if (unit(rng) >= net.loss) {
                    double delay = net.ping_ms / 2000 + unit(rng) * net.jitter_ms / 1000;
                    if (unit(rng) < net.reorder) delay += 0.05;  // пакет застрял в очереди и пришёл после следующих
                    const double phase = std::fmod(t, 8.0);
                    if (net.stalls && phase > 4.0 && phase < 4.3) delay += 4.3 - phase + 0.1;  // затор: всё приходит разом
                    wire.push_back({t + delay, encode_compact(mine, key)});
                }
            }
        }
        t += 1 / fps_send * (0.85 + 0.3 * unit(rng));
    }
    std::sort(wire.begin(), wire.end(), [](const Packet& a, const Packet& b) { return a.arrive < b.arrive; });
    // Получатель: свои кадры игры, пакеты забираются раз в кадр с точным временем прихода (как сетевой поток мода).
    Interpolator buffer;
    PlayerState previous;
    bool has_previous = false;
    CarDrive drive;
    float command[3]{};
    float copy[3]{}, copy_prev[3]{}, yaw_prev = 0;
    bool placed = false;
    size_t next = 0;
    std::vector<double> path, now_error;
    double lag_sum = 0, render_prev = -1, shown_prev = -1;
    int stutters = 0, turn_stutters = 0, extra = 0;
    bool in_stutter = false, in_turn = false;  // рывок, растянутый на несколько кадров, считаем один раз
    Result result;
    double now = 0, dt = 1 / fps_show;
    while (now < DURATION) {
        while (next < wire.size() && wire[next].arrive <= now) {
            PlayerState got;
            if (decode_state(wire[next].data, &got, has_previous ? &previous : nullptr)) {
                previous = got;
                has_previous = true;
                buffer.push(got, got.sent_ms, wire[next].arrive);
            }
            ++next;
        }
        Pose pose;
        if (buffer.sample(now, dt, &pose)) {
            const float* target = sc.car ? pose.car_pos : pose.pos;
            if (sc.car) {
                // «Игра»: за прошедший кадр машина проехала 95% заданной скорости (трение и тормоза забирают часть).
                if (placed)
                    for (int i = 0; i < 3; ++i) copy[i] += command[i] * 0.95f * static_cast<float>(dt);
                const DriveCommand step = car_drive(drive, pose.car_pos, pose.car_vel, copy, 10 + now, static_cast<float>(dt));
                if (step.place) {
                    std::memcpy(copy, target, sizeof copy);
                    if (step.snap && now > WARMUP) ++result.snaps;
                }
                for (int i = 0; i < 3; ++i) command[i] = step.velocity[i];
                placed = true;
            } else {
                std::memcpy(copy, target, sizeof copy);
                placed = true;
            }
            const float yaw = sc.car ? pose.car_rot[2] : pose.heading;
            if (now > WARMUP) {
                ++result.frames;
                if (pose.extrapolated) ++extra;
                // Настоящий момент, который должна показывать копия: ищем по пути ближайшую точку около now − задержка.
                const double shown = now - (net.ping_ms / 2000 + net.jitter_ms / 2000) - buffer.delay();
                double best = 1e9, best_t = shown;
                for (double probe = shown - 0.3; probe <= shown + 0.3; probe += 0.005) {
                    const Truth tr = truth_at(sc, probe);
                    const double d = std::hypot(tr.pos[0] - copy[0], tr.pos[1] - copy[1]);
                    if (d < best) best = d, best_t = probe;
                }
                path.push_back(best);
                const Truth here = truth_at(sc, now);
                now_error.push_back(std::hypot(here.pos[0] - copy[0], here.pos[1] - copy[1]));
                lag_sum += now - best_t;
                // Рывок: шаг копии за кадр не похож на шаг друга за то же время (по скорости пути).
                if (render_prev >= 0) {
                    const double step = std::hypot(copy[0] - copy_prev[0], copy[1] - copy_prev[1]);
                    const double expected = truth_at(sc, best_t).speed * dt;
                    const double limit = sc.car ? 0.35 + 0.25 * expected : 0.12 + 0.25 * expected;
                    const double jump = std::fabs(step - expected);
                    result.jump_max = std::max(result.jump_max, jump);
                    if (jump > limit && !in_stutter) ++stutters;
                    in_stutter = jump > limit;
                    // Поворот: шаг копии против шага друга за то же время.
                    const float turned = angle_gap(yaw, yaw_prev), should = angle_gap(truth_at(sc, best_t).heading, truth_at(sc, shown_prev).heading);
                    const float twist = std::fabs(turned - should);
                    result.turn_max = std::max(result.turn_max, static_cast<double>(twist));
                    if (twist > (sc.car ? 4.f : 10.f) && !in_turn) ++turn_stutters;
                    in_turn = twist > (sc.car ? 4.f : 10.f);
                }
                render_prev = now;
                shown_prev = best_t;
            }
            std::memcpy(copy_prev, copy, sizeof copy);
            yaw_prev = yaw;
        }
        dt = 1 / fps_show * (0.85 + 0.3 * unit(rng));
        now += dt;
    }
    const double minutes = (DURATION - WARMUP) / 60;
    if (!path.empty()) {
        double sum = 0, sum_now = 0;
        for (double v : path) sum += v;
        for (double v : now_error) sum_now += v;
        result.path_mean = sum / static_cast<double>(path.size());
        result.path_p95 = percentile(path, 0.95);
        result.path_max = *std::max_element(path.begin(), path.end());
        result.now_mean = sum_now / static_cast<double>(now_error.size());
        result.lag_ms = lag_sum / static_cast<double>(path.size()) * 1000;
        result.extra_share = static_cast<double>(extra) / result.frames;
    }
    result.stutter_per_min = stutters / minutes;
    result.turn_stutter_per_min = turn_stutters / minutes;
    return result;
}
}  // namespace

// Прогон настоящей записи из игры (колонки now, timer, tx, ty, tz, tvx, tvy) через то же ведение копии. Цель от копии не
// зависит, а физика игры двигает машину ровно на «скорость × шаг игровых часов» (проверено по записи), поэтому прогон
// повторяет игру.
int replay(const char* path)
{
    FILE* file = std::fopen(path, "r");
    if (!file) return std::printf("no file %s\n", path), 1;
    char line[600];
    if (!std::fgets(line, sizeof line, file)) return 1;
    CarDrive drive;
    float copy[3]{}, command[3]{};
    double last = 0;
    long last_timer = 0;
    std::vector<double> fast, slow, behind;
    int snaps = 0;
    while (std::fgets(line, sizeof line, file)) {
        double now, dt_mod, game_dt, c[3], t[3], tv_[2];
        long timer;
        if (std::sscanf(line, "%lf,%lf,%lf,%ld,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf", &now, &dt_mod, &game_dt, &timer, &c[0], &c[1], &c[2], &t[0],
                        &t[1], &t[2], &tv_[0], &tv_[1]) != 12)
            continue;
        const float target[3] = {static_cast<float>(t[0]), static_cast<float>(t[1]), static_cast<float>(t[2])};
        const float velocity[3] = {static_cast<float>(tv_[0]), static_cast<float>(tv_[1]), 0};
        const bool first = last == 0 || now - last > 1;
        const float dt = first ? 0.05f : static_cast<float>(now - last);
        if (first) drive = {};
        else
            for (int i = 0; i < 3; ++i) copy[i] += command[i] * static_cast<float>(timer - last_timer) / 1000.f;
        const DriveCommand step = car_drive(drive, target, velocity, copy, now, dt);
        if (step.place) {
            for (int i = 0; i < 3; ++i) copy[i] = target[i];
            if (step.snap) ++snaps;
        }
        for (int i = 0; i < 3; ++i) command[i] = step.velocity[i];
        last = now, last_timer = timer;
        if (first || step.place) continue;
        const double gap = std::hypot(target[0] - copy[0], target[1] - copy[1]), speed = std::hypot(velocity[0], velocity[1]);
        if (speed > 20) {
            fast.push_back(gap);
            behind.push_back(((target[0] - copy[0]) * velocity[0] + (target[1] - copy[1]) * velocity[1]) / speed);
        } else if (speed > 1) slow.push_back(gap);
    }
    std::fclose(file);
    auto mean = [](const std::vector<double>& v) {
        double sum = 0;
        for (double x : v) sum += x;
        return v.empty() ? 0.0 : sum / static_cast<double>(v.size());
    };
    std::printf("REPLAY fast(>20 m/s) frames %zu mean %.2f p90 %.2f max %.2f behind %.2f | slow frames %zu mean %.2f p90 %.2f | snaps %d\n",
                fast.size(), mean(fast), percentile(fast, 0.9), percentile(fast, 1.0), mean(behind), slow.size(), mean(slow),
                percentile(slow, 0.9), snaps);
    return 0;
}

int main(int argc, char** argv)
{
    if (argc > 2 && !std::strcmp(argv[1], "--replay")) {
        // Настройки сервера, с которыми снималась запись.
        set_tuning({{uint8_t{TUNE_CAR_BIAS}, 0.6f}, {uint8_t{TUNE_CAR_SNAP}, 5.f}}, 1);
        return replay(argv[2]);
    }
    const char* csv_path = nullptr;
    for (int i = 1; i + 1 < argc; ++i)
        if (!std::strcmp(argv[i], "--csv")) csv_path = argv[i + 1];
    // Пути: зигзаг пешехода с резкими углами, бег, город с поворотами под 90°, погоня на скорости с длинными дугами.
    const Track zigzag({{8, 0}, {1, 90}, {6, 0}, {1, -90}, {8, 0}, {1.5, -135}, {5, 0}, {1.5, 135}});
    const Track block({{80, 0}, {24, 90}, {60, 0}, {24, 90}, {80, 0}, {24, 90}, {60, 0}, {24, 90}});
    const Track highway({{200, 0}, {150, 40}, {120, 0}, {150, -70}, {200, 0}, {120, 30}});
    const std::vector<Scenario> scenarios = {
        {"ходьба", false, zigzag, 1.6, 0.1},
        {"бег", false, zigzag, 6.0, 0.15},
        {"город", true, block, 15.0, 0.3},
        {"погоня", true, highway, 40.0, 0.15},
    };
    const std::vector<Network> networks = {
        {"хорошая", 30, 3, 0, 0, false, true},
        {"обычная", 80, 15, 0.01, 0.01, false, true},
        {"плохая", 150, 40, 0.05, 0.03},
        {"ужасная", 300, 100, 0.10, 0.05},
        {"заторы", 80, 15, 0.01, 0.01, true},
        {"дрейф", 80, 15, 0.01, 0.01, false, true, 0.002},  // часы друга спешат на 2 мс в секунду
    };
    const double fps_pairs[][2] = {{18, 18}, {60, 60}, {18, 60}};
    FILE* csv = csv_path ? std::fopen(csv_path, "w") : nullptr;
    if (csv) std::fprintf(csv, "scenario,network,fps_send,fps_show,lag_ms,path_mean,path_p95,path_max,now_mean,stutter_min,turn_stutter_min,jump_max,turn_max,snaps,extrapolated\n");
    std::printf("%-8s %-8s %-7s | %8s | %-22s | %8s | %-15s | %-13s | %5s | %5s\n", "путь", "сеть", "FPS", "отстав.",
                "ошибка пути ср/95%/макс", "от сейч.", "рывки/мин шаг/пов", "макс скачок", "снап", "наугад");
    int failed = 0;
    unsigned seed = 1;
    for (const auto& sc : scenarios) {
        for (const auto& net : networks) {
            for (const auto& fps : fps_pairs) {
                const Result r = run(sc, net, fps[0], fps[1], seed++);
                std::printf("%-8s %-8s %2.0f→%-4.0f | %6.0f мс | %5.2f / %5.2f / %6.2f м | %6.1f м | %6.1f / %6.1f | %4.2f м %4.0f° | %5d | %4.1f%%\n",
                            sc.name, net.name, fps[0], fps[1], r.lag_ms, r.path_mean, r.path_p95, r.path_max, r.now_mean, r.stutter_per_min,
                            r.turn_stutter_per_min, r.jump_max, r.turn_max, r.snaps, 100 * r.extra_share);
                // Пороги для хорошей и обычной сети — по нынешним цифрам с запасом: изменение, которое делает хуже, видно сразу.
                // Заторы: копия может отойти от пути, но не скакать — возврат плавный.
                if (net.stalls && fps[1] >= 60 && r.jump_max > (sc.car ? 0.2 : 0.25)) {
                    std::printf("FAIL %s, заторы, %.0f→%.0f FPS: скачок %.2f м после затора\n", sc.name, fps[0], fps[1], r.jump_max);
                    ++failed;
                }
                if (net.gate && (r.path_p95 > (sc.car ? 0.4 : 0.1) || r.snaps > 0 || r.stutter_per_min > 1 || r.turn_stutter_per_min > 5)) {
                    std::printf("FAIL %s, %s сеть, %.0f→%.0f FPS: копия хуже допустимого\n", sc.name, net.name, fps[0], fps[1]);
                    ++failed;
                }
                if (csv)
                    std::fprintf(csv, "%s,%s,%.0f,%.0f,%.1f,%.3f,%.3f,%.3f,%.3f,%.1f,%.1f,%.3f,%.1f,%d,%.3f\n", sc.name, net.name, fps[0], fps[1],
                                 r.lag_ms, r.path_mean, r.path_p95, r.path_max, r.now_mean, r.stutter_per_min, r.turn_stutter_per_min, r.jump_max,
                                 r.turn_max, r.snaps, r.extra_share);
            }
        }
    }
    if (csv) std::fclose(csv);
    std::printf("RESULT sync bench, %d failed\n", failed);
    return failed ? 1 : 0;
}
