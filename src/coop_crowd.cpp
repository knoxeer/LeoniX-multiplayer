// project: TheVild
// Совместная игра: общие прохожие. Источник находит их в своей игре пробами «ближайший рядом с точкой»
// (перебрать все сущности игры эта сборка не даёт), ведомые гасят свой трафик и держат копии.
// Функции игры этого файла проверяются отдельно (tools/prepare.py, группа coop_crowd): если какой-то нет,
// отключается только общий трафик.
#include "parts.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace tv {
namespace {
bool available = true;
CrowdStats stats;

uint64_t model_of(Entity entity) { return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, entity); }
std::pair<uint64_t, uint64_t> key_of(Entity e) { return {e.a, e.b}; }
float span(const float a[3], const Vector3& b)
{
    const float dx = a[0] - b.x, dy = a[1] - b.y, dz = a[2] - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
void erase(Entity& entity)
{
    if (exists(entity) && entity != ctx.ped && entity != ctx.vehicle) {
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(entity, TRUE, TRUE);
        Entity cell = entity;
        ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&cell));
    }
    entity = {};
}
// Пробы вокруг точки: центр, 6 точек на 35 м и 6 на 75 м.
Vector3 probe(const coop::CrowdPlace& at, int index)
{
    if (index == 0) return vec(at.pos[0], at.pos[1], at.pos[2]);
    const float ring = index <= 6 ? 35.f : 75.f, angle = static_cast<float>((index % 6) * 3.14159265358979 / 3 + (index > 6 ? 0.52 : 0));
    return vec(at.pos[0] + ring * std::cos(angle), at.pos[1] + ring * std::sin(angle), at.pos[2]);
}
constexpr int PROBES = 13;

Entity closest_ped(const Vector3& point, float radius)
{
    Entity found;
    if (!PED::GET_CLOSEST_PED(point, radius, TRUE, TRUE, reinterpret_cast<Any>(&found), FALSE, FALSE, TRUE, FALSE)) return {};
    return found;
}
// Машина рядом — через ближайшего человека за рулём. GET_CLOSEST_VEHICLE в этой сборке игры иногда падает внутри
// (чтение по адресу 0x650), и игра после этого замирает навсегда: журнал larp, вызов из coop_crowd_suppress.
// Пустые стоящие машины так не находятся — их и раньше не трогали.
Entity closest_car(const Vector3& point, float radius)
{
    const Ped ped = closest_ped(point, radius);
    if (!exists(ped) || !PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) return {};
    return PED::GET_VEHICLE_PED_IS_USING(ped, FALSE);
}
// Чужое для игры: игроки, наши копии и призраки (они «сущности миссии»), сама наша машина.
bool ambient_ped(Ped ped)
{
    return exists(ped) && ped != ctx.ped && !PED::IS_PED_A_PLAYER(ped) && !ENTITY::IS_ENTITY_A_MISSION_ENTITY(ped);
}
bool ambient_car(Vehicle car)
{
    if (!exists(car) || car == ctx.vehicle || ENTITY::IS_ENTITY_A_MISSION_ENTITY(car)) return false;
    const Ped driver = VEHICLE::GET_PED_IN_VEHICLE_SEAT(car, -1);
    return !exists(driver) || !PED::IS_PED_A_PLAYER(driver);
}

// ---- источник ----
struct Known {
    Entity entity;
    uint16_t id = 0;
};
std::map<std::pair<uint64_t, uint64_t>, Known> known;
uint16_t next_id = 1;
int probe_at = 0;

void remember(Entity entity)
{
    auto& item = known[key_of(entity)];
    if (item.id) return;
    item.entity = entity;
    item.id = next_id;
    next_id = static_cast<uint16_t>(next_id == 65535 ? 1 : next_id + 1);
}

// ---- ведомый ----
enum class CopyLife { Empty, Pending, Live };
struct Copy {
    coop::CrowdItem item;
    Entity entity;
    CopyLife life = CopyLife::Empty;
    double seen = 0, moved_at = 0, task_at = 0, retry_at = 0;
    float prev[3]{}, vel[3]{};
    bool has_prev = false, walking = false;
};
std::map<uint16_t, Copy> copies;
int copies_source = 0;
uint32_t generation = 1;  // растёт при каждой очистке: задача создания, начатая до неё, свою копию не отдаст
double clean_at = 0;
int clean_probe = 0;

void remove_copy(Copy& copy)
{
    erase(copy.entity);
    copy.life = CopyLife::Empty;
    copy.walking = false;
    ++stats.removed;
}

void spawn_copy(uint16_t id)
{
    auto& copy = copies[id];
    copy.life = CopyLife::Pending;
    copy.retry_at = ctx.now + 5;
    const coop::CrowdItem item = copy.item;
    const uint32_t ticket = generation;
    post("Co-op: pedestrian", [id, item, ticket] {
        auto wanted = [&] {
            auto again = copies.find(id);
            return ticket == generation && !task_cancelled() && again != copies.end() && again->second.item.model == item.model &&
                   again->second.life == CopyLife::Pending;
        };
        auto fail = [&] {
            auto again = copies.find(id);
            if (ticket == generation && again != copies.end() && again->second.life == CopyLife::Pending) again->second.life = CopyLife::Empty;
        };
        if (!model_load(item.model, 2)) return fail();
        Entity created;
        const Vector3 point = vec(item.pos[0], item.pos[1], item.pos[2]);
        const bool made = spawnPed(item.model, point, to_game_angle(item.heading), &created) != FALSE;
        vh::invoke<void>(0xD742B065B5269106ull, item.model);
        if (!made || !exists(created) || !wanted()) {
            erase(created);
            return fail();
        }
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(created, TRUE, TRUE);
        ENTITY::SET_ENTITY_INVINCIBLE(created, TRUE);
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(created, TRUE);
        auto& target = copies[id];
        target.entity = created;
        target.life = CopyLife::Live;
        ++stats.spawned;
    });
}

void move_copy(Copy& copy, double now, float dt)
{
    const auto& item = copy.item;
    // Куда копия должна прийти сейчас: последняя точка плюс скорость за прошедшее время (не дальше 0.4 с).
    const float ahead = static_cast<float>(std::min(0.4, now - copy.seen));
    const float goal[3] = {item.pos[0] + copy.vel[0] * ahead, item.pos[1] + copy.vel[1] * ahead, item.pos[2] + copy.vel[2] * ahead};
    const Vector3 here = position(copy.entity);
    const float error = span(goal, here);
    const float speed = std::sqrt(copy.vel[0] * copy.vel[0] + copy.vel[1] * copy.vel[1]);
    if (error > 6.f) {
        if (copy.walking) TASK::CLEAR_PED_TASKS(copy.entity, TRUE, FALSE);
        copy.walking = false;
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(copy.entity, vec(goal[0], goal[1], goal[2]), FALSE, FALSE, FALSE, 0.f);
        set_game_heading(copy.entity, item.heading);
        return;
    }
    if (speed > 0.5f && error > 0.4f) {
        if (now >= copy.task_at) {
            TASK::TASK_GO_TO_COORD_ANY_MEANS(copy.entity, vec(goal[0] + copy.vel[0] * 0.4f, goal[1] + copy.vel[1] * 0.4f, goal[2]),
                                             speed < 2.5f ? 1.f : speed < 5.5f ? 2.f : 3.f, Entity{}, FALSE, 0, 0.f);
            copy.walking = true;
            copy.task_at = now + 0.4;
        }
        return;
    }
    if (copy.walking) {
        TASK::CLEAR_PED_TASKS(copy.entity, TRUE, FALSE);
        copy.walking = false;
    }
    if (error > 0.15f) {
        const float blend = std::min(1.f, dt * 6.f);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(copy.entity, vec(here.x + (goal[0] - here.x) * blend, here.y + (goal[1] - here.y) * blend,
                                                             here.z + (goal[2] - here.z) * blend), FALSE, FALSE, FALSE, 0.f);
    }
    set_game_heading(copy.entity, item.heading);
}
}  // namespace

namespace {
float angle_scale = 57.29578f;  // до проверки — радианы, как в этой сборке
bool angles_known = false;
}  // namespace
void coop_angles_calibrate()
{
    if (angles_known || !ctx.ready || !exists(ctx.ped)) return;
    const float raw = ENTITY::GET_ENTITY_HEADING(ctx.ped);
    const Vector3 fw = ENTITY::GET_ENTITY_FORWARD_VECTOR(ctx.ped);
    if (std::hypot(fw.x, fw.y) < 0.5f) return;
    const float facing = std::atan2(-fw.x, fw.y) * 57.29578f;
    auto off = [facing](float degrees) { return std::fabs(std::fmod(std::fmod(degrees - facing + 180.f, 360.f) + 360.f, 360.f) - 180.f); };
    const float as_degrees = off(raw), as_radians = off(raw * 57.29578f);
    // Решаем, только когда одно сходится, а другое явно нет (при взгляде на север 0 сходится и так и так).
    if (std::min(as_degrees, as_radians) > 10.f || std::max(as_degrees, as_radians) < 30.f) return;
    angle_scale = as_radians < as_degrees ? 57.29578f : 1.f;
    angles_known = true;
    logLine(format("[LeoniX] mp angles: the game counts turns in %s (heading %.3f, facing %.0f deg)",
                      angle_scale > 1.f ? "radians" : "degrees", raw, facing).c_str());
}
float game_angle_scale() { return angle_scale; }
float to_game_angle(float degrees) { return degrees / angle_scale; }
float game_heading(Entity entity) { return ENTITY::GET_ENTITY_HEADING(entity) * angle_scale; }
void set_game_heading(Entity entity, float degrees) { ENTITY::SET_ENTITY_HEADING(entity, degrees / angle_scale); }
Vector3 game_rotation(Entity entity)
{
    const Vector3 r = ENTITY::GET_ENTITY_ROTATION(entity, 2);
    return vec(r.x * angle_scale, r.y * angle_scale, r.z * angle_scale);
}
void set_game_rotation(Entity entity, Vector3 degrees)
{
    ENTITY::SET_ENTITY_ROTATION(entity, vec(degrees.x / angle_scale, degrees.y / angle_scale, degrees.z / angle_scale), 2, TRUE);
}

bool coop_crowd_available() { return available; }
void coop_crowd_missing(uint64_t) { available = false; }

void coop_crowd_scan(const std::vector<coop::CrowdPlace>& points)
{
    if (!available || points.empty()) return;
    probe_at = (probe_at + 1) % (PROBES * static_cast<int>(points.size()));
    const Vector3 point = probe(points[static_cast<size_t>(probe_at / PROBES)], probe_at % PROBES);
    const Ped ped = closest_ped(point, 25.f);
    if (ambient_ped(ped) && !PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) remember(ped);
}

std::vector<coop::CrowdItem> coop_crowd_collect(const std::vector<coop::CrowdPlace>& points)
{
    std::vector<coop::CrowdItem> out;
    if (!available) return out;
    for (auto it = known.begin(); it != known.end();) {
        const Known& item = it->second;
        bool keep = ambient_ped(item.entity);
        coop::CrowdItem c;
        if (keep) {
            const Vector3 at = position(item.entity);
            c.pos[0] = at.x, c.pos[1] = at.y, c.pos[2] = at.z;
            float nearest = 1e9f;
            for (const auto& point : points) nearest = std::min(nearest, span(point.pos, at));
            keep = nearest <= coop::CROWD_RANGE + 30.f;
        }
        if (keep && (PED::IS_PED_IN_ANY_VEHICLE(item.entity, FALSE, FALSE, FALSE) || PED::IS_PED_DEAD_OR_DYING(item.entity, TRUE)))
            keep = false;  // сел в машину или умер — копия просто пропадёт
        if (!keep) {
            it = known.erase(it);
            continue;
        }
        c.id = item.id;
        c.model = model_of(item.entity);
        c.heading = game_heading(item.entity);
        if (c.model) out.push_back(c);
        ++it;
    }
    stats.known = static_cast<int>(known.size());
    return out;
}

void coop_crowd_suppress(double now)
{
    if (!available) return;
    PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
    PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
    PED::_SET_AMBIENT_PED_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
    // Свои прохожие, появившиеся до этого, убираем по одной пробе в 0.1 с. Машины у каждого свои.
    if (now < clean_at) return;
    clean_at = now + 0.1;
    coop::CrowdPlace me;
    const Vector3 here = position(ctx.ped);
    me.pos[0] = here.x, me.pos[1] = here.y, me.pos[2] = here.z;
    clean_probe = (clean_probe + 1) % PROBES;
    const Vector3 point = probe(me, clean_probe);
    Ped ped = closest_ped(point, 25.f);
    if (ambient_ped(ped) && !PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) {
        erase(ped);
        ++stats.cleared_local;
    }
}

// Пустой город: игра не создаёт ни прохожих, ни машин с водителями, полицию тоже. Те, кто уже есть, убираются:
// за кадр до 4 ближайших к игроку в 120 м и ещё одна проба по кольцу вокруг (в центре может стоять копия друга —
// её GET_CLOSEST_PED будет возвращать снова и снова). Пустые стоящие машины остаются. Наши копии и боты — сущности
// миссии, их ambient_ped не трогает.
// Сколько чужих людей видно вокруг: ближайший в 300 м и ближайшие к 13 точкам кольца (разные).
int ambient_count()
{
    const Vector3 here = position(ctx.ped);
    coop::CrowdPlace me;
    me.pos[0] = here.x, me.pos[1] = here.y, me.pos[2] = here.z;
    std::vector<Entity> seen;
    auto add = [&seen](Entity e) {
        if (ambient_ped(e) && std::find(seen.begin(), seen.end(), e) == seen.end()) seen.push_back(e);
    };
    add(closest_ped(here, 300.f));
    for (int i = 0; i < PROBES; ++i) add(closest_ped(probe(me, i), 80.f));
    return static_cast<int>(seen.size());
}
// Проверка CLEAR_AREA: coop_clear_test=<флаги> в preferences.ini (читается раз в 2 с) — чистим 1000 м вокруг
// с этими флагами и пишем, сколько чужих видно до и после. Наши копии и бот — сущности миссии, их игра не трогает.
void clear_area_test(double now)
{
    static double at = 0;
    if (now < at) return;
    at = now + 2;
    const std::string text = "\n" + read_text(L"preferences.ini"), want = "\ncoop_clear_test=";
    const auto pos = text.rfind(want);
    const int flags = pos == std::string::npos ? 0 : std::atoi(text.c_str() + pos + want.size());
    if (flags <= 0) return;
    remember("coop_clear_test", 0);
    const int before = ambient_count();
    MISC::CLEAR_AREA(position(ctx.ped), 1000.f, flags);
    const int after = ambient_count();
    logLine(format("[LeoniX] mp empty: CLEAR_AREA 1000 m flags %d: people around %d before, %d after", flags, before, after).c_str());
}
void coop_world_empty(double now)
{
    VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
    VEHICLE::SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
    PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
    PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
    PED::_SET_AMBIENT_PED_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
    VEHICLE::SET_AMBIENT_VEHICLE_RANGE_MULTIPLIER_THIS_FRAME(0.f);    // на каком расстоянии игра заводит трафик
    // Стоящие у дорог машины оставляем. DISABLE_AMBIENT_ROAD_POPULATION убирал и их, и действует, пока не отменят:
    // один раз за запуск — отменить (на случай, если его включила прошлая сборка).
    VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(1.f);
    static bool road_back = false;
    if (!road_back) {
        POPULATION::ENABLE_AMBIENT_ROAD_POPULATION();
        road_back = true;
    }
    if (!available || !exists(ctx.ped)) return;
    clear_area_test(now);
    static bool cops_off = false;
    if (!cops_off) {
        PED::SET_CREATE_RANDOM_COPS(FALSE);
        cops_off = true;
    }
    // Припаркованные машины не трогаем — только людей; машину — лишь вместе с её водителем-NPC (трафик).
    // Удалить; кого игра удалить не даёт (постоянные NPC, тип населения 6) — спрятать: невидим, без столкновений,
    // заморожен в 400 м под землёй. Иначе он так и остаётся «ближайшим», и поиск каждый кадр упирается в него.
    const auto gone = [](Entity entity, const char* what) {
        if (!exists(entity)) return;
        const Vector3 at = position(entity);
        ENTITY::SET_ENTITY_VISIBLE(entity, FALSE);
        ENTITY::SET_ENTITY_COLLISION(entity, FALSE, FALSE, FALSE);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(entity, vec(at.x, at.y, at.z - 400.f), FALSE, FALSE, FALSE, 0.f);
        ENTITY::FREEZE_ENTITY_POSITION(entity, TRUE);
        ++stats.hidden_local;
        static int noted = 0;
        if (noted++ < 10) {
            const Vector3 now_at = position(entity);
            logLine(format("[LeoniX] mp empty: the game keeps this %s (population %u, model %llx), hid it under the ground: z %.0f -> %.0f",
                           what, static_cast<unsigned>(ENTITY::GET_ENTITY_POPULATION_TYPE(entity)),
                           static_cast<unsigned long long>(ENTITY::GET_ENTITY_MODEL(entity)), at.z, now_at.z).c_str());
        }
    };
    const auto clear = [&gone](Ped ped) {
        if (!ambient_ped(ped)) {
            // Кого пропускаем (первые 40 за запуск, по одному на человека): автобусы ездят — значит, их водителей.
            static std::vector<Entity> told;
            if (exists(ped) && ped != ctx.ped && told.size() < 40 && std::find(told.begin(), told.end(), ped) == told.end()) {
                told.push_back(ped);
                const bool in_car = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE) != FALSE;
                const Vehicle car = in_car ? PED::GET_VEHICLE_PED_IS_USING(ped, FALSE) : Vehicle{};
                logLine(format("[LeoniX] mp empty: skipping person at %.0f m: player %d, mission %d, population %u, in car %d, car model %llx, car mission %d",
                               distance(position(ped), position(ctx.ped)), PED::IS_PED_A_PLAYER(ped) ? 1 : 0,
                               ENTITY::IS_ENTITY_A_MISSION_ENTITY(ped) ? 1 : 0, static_cast<unsigned>(ENTITY::GET_ENTITY_POPULATION_TYPE(ped)),
                               in_car ? 1 : 0, static_cast<unsigned long long>(exists(car) ? ENTITY::GET_ENTITY_MODEL(car) : 0),
                               exists(car) && ENTITY::IS_ENTITY_A_MISSION_ENTITY(car) ? 1 : 0).c_str());
            }
            return false;
        }
        const Ped person = ped;
        Vehicle car = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE) ? PED::GET_VEHICLE_PED_IS_USING(ped, FALSE) : Vehicle{};
        const bool own_car = car.valid() && ambient_car(car);
        const Vehicle the_car = car;
        erase(ped);
        if (own_car) erase(car);
        // Человек остался и сидит в машине (автобус): одного его не перенести — прячем машину целиком, с ним. Это
        // не наша машина: в наших копиях водитель — сущность миссии, и до сюда он не дошёл бы.
        if (exists(person) && the_car.valid() && exists(the_car) && the_car != ctx.vehicle) {
            const Ped driver = VEHICLE::GET_PED_IN_VEHICLE_SEAT(the_car, -1);
            if (!exists(driver) || !PED::IS_PED_A_PLAYER(driver)) gone(the_car, "vehicle with people");
        } else {
            gone(person, "person");
        }
        if (own_car) gone(the_car, "car");
        ++stats.cleared_local;
        return true;
    };
    const Vector3 here = position(ctx.ped);
    // Сразу, как игра кого-то создала: до 8 ближайших за кадр в 300 м (водителя — вместе с его машиной), плюс по
    // кругу точки вокруг — там ближайший к точке, а не к нам: так уходят и те, кого заслоняют ближние.
    for (int i = 0; i < 8; ++i)
        if (!clear(closest_ped(here, 300.f))) break;
    coop::CrowdPlace me;
    me.pos[0] = here.x, me.pos[1] = here.y, me.pos[2] = here.z;
    for (int i = 0; i < 3; ++i) {
        clean_probe = (clean_probe + 1) % PROBES;
        clear(closest_ped(probe(me, clean_probe), 60.f));
    }
}

void coop_crowd_receive(int source, const std::vector<coop::CrowdItem>& items, double now)
{
    if (!available) return;
    if (source != copies_source) {
        coop_crowd_clear();
        copies_source = source;
    }
    for (const auto& item : items) {
        auto& copy = copies[item.id];
        if (copy.life != CopyLife::Empty && copy.item.model != item.model)
            remove_copy(copy);  // номер достался другой сущности
        // Скорость по двум последним точкам: сборка не даёт прочитать её у источника.
        const double elapsed = now - copy.seen;
        if (copy.has_prev && elapsed > 0.05 && elapsed < 1.0) {
            for (int i = 0; i < 3; ++i) {
                const float measured = (item.pos[i] - copy.item.pos[i]) / static_cast<float>(elapsed);
                copy.vel[i] = std::clamp(copy.vel[i] * 0.3f + measured * 0.7f, -80.f, 80.f);
            }
        } else {
            copy.vel[0] = copy.vel[1] = copy.vel[2] = 0;
        }
        copy.item = item;
        copy.seen = now;
        copy.has_prev = true;
    }
}

void coop_crowd_update(int source, double now, float dt)
{
    if (!available) return;
    if (source != copies_source) {
        coop_crowd_clear();
        copies_source = source;
    }
    const Vector3 here = position(ctx.ped);
    bool spawning = false;
    for (const auto& item : copies) spawning = spawning || item.second.life == CopyLife::Pending;
    stats.peds = stats.pending = 0;
    for (auto it = copies.begin(); it != copies.end();) {
        Copy& copy = it->second;
        if (now - copy.seen > 1.5) {  // источник больше не шлёт: ушла далеко или исчезла у него
            if (copy.life == CopyLife::Live) remove_copy(copy);
            if (copy.life != CopyLife::Pending) {
                it = copies.erase(it);
                continue;
            }
        }
        if (copy.life == CopyLife::Live && !exists(copy.entity)) remove_copy(copy);
        if (copy.life == CopyLife::Live) {
            move_copy(copy, now, dt);
            ++stats.peds;
        } else if (copy.life == CopyLife::Pending) {
            ++stats.pending;
        } else if (!spawning && !busy() && now >= copy.retry_at && span(copy.item.pos, here) < coop::CROWD_RANGE) {
            spawn_copy(it->first);  // по одной: создание ждёт несколько кадров
            spawning = true;
        }
        ++it;
    }
}

void coop_crowd_clear()
{
    ++generation;
    for (auto& item : copies)
        if (item.second.life == CopyLife::Live) remove_copy(item.second);
    copies.clear();
    copies_source = 0;
    known.clear();
    stats.peds = stats.pending = stats.known = 0;
}

CrowdStats coop_crowd_stats() { return stats; }
}  // namespace tv
