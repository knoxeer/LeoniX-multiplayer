// project: TheVild
// Совместная игра: повреждения машин. Владелец читает состояние своей машины, копии у друзей его повторяют.
// Функции игры этого файла проверяются отдельно (tools/prepare.py, группа coop_damage): если какой-то нет,
// отключается только синхронизация повреждений.
#include "parts.h"

#include <algorithm>
#include <cmath>

namespace tv {
namespace {
bool available = true;
// Индексы колёс игры: передние, задние, средние у грузовиков и прицепов.
constexpr int WHEELS[] = {0, 1, 2, 3, 4, 5, 45, 47};
constexpr int WINDOWS = 8;

int16_t clamp16(float value, float low, float high)
{
    return static_cast<int16_t>(std::lround(std::clamp(std::isfinite(value) ? value : high, low, high)));
}
}  // namespace

bool coop_damage_available() { return available; }
void coop_damage_missing(uint64_t) { available = false; }

coop::CarDamage coop_damage_read(Vehicle car)
{
    coop::CarDamage d;
    if (!available || !exists(car)) return d;
    d.engine = clamp16(VEHICLE::GET_VEHICLE_ENGINE_HEALTH(car), -4000, 1000);
    d.body = static_cast<uint16_t>(clamp16(VEHICLE::GET_VEHICLE_BODY_HEALTH(car), 0, 1000));
    d.tank = clamp16(VEHICLE::GET_VEHICLE_PETROL_TANK_HEALTH(car), -1000, 1000);
    for (int i = 0; i < 8; ++i)
        if (VEHICLE::IS_VEHICLE_TYRE_BURST(car, WHEELS[i], FALSE)) d.tyres = static_cast<uint8_t>(d.tyres | 1 << i);
    for (int i = 0; i < WINDOWS; ++i)
        if (!VEHICLE::IS_VEHICLE_WINDOW_INTACT(car, i)) d.windows = static_cast<uint8_t>(d.windows | 1 << i);
    d.wrecked = VEHICLE::IS_VEHICLE_WRECKED(car) != FALSE;
    return d;
}

void coop_damage_explode(Vehicle car, DamageApplied& applied)
{
    if (!available || !exists(car) || applied.exploded) return;
    applied.exploded = true;
    ENTITY::SET_ENTITY_INVINCIBLE(car, FALSE);  // неуязвимую копию игра не взорвёт
    VEHICLE::EXPLODE_VEHICLE(car, TRUE, FALSE, Entity{});
}

void coop_damage_apply(Vehicle car, const coop::CarDamage& d, DamageApplied& applied)
{
    if (!available || !exists(car)) return;
    if (applied.known && !coop::damage_changed(d, applied.last)) return;
    if (d.wrecked) return coop_damage_explode(car, applied);
    // Владелец починил машину: копию сначала чиним целиком, потом накладываем то, что осталось сломанным.
    if (applied.known && coop::damage_repaired(d, applied.last)) {
        VEHICLE::SET_VEHICLE_FIXED(car);
        applied.last = {};
        applied.exploded = false;
    }
    VEHICLE::SET_VEHICLE_ENGINE_HEALTH(car, d.engine);
    VEHICLE::SET_VEHICLE_BODY_HEALTH(car, d.body);
    VEHICLE::SET_VEHICLE_PETROL_TANK_HEALTH(car, d.tank);
    const uint8_t tyres = static_cast<uint8_t>(d.tyres & ~(applied.known ? applied.last.tyres : 0));
    for (int i = 0; i < 8; ++i)
        if (tyres & 1 << i) VEHICLE::SET_VEHICLE_TYRE_BURST(car, WHEELS[i], FALSE, 1000.f);
    // Разбить конкретное стекло игра не даёт: убираем его — со стороны выглядит так же.
    const uint8_t windows = static_cast<uint8_t>(d.windows & ~(applied.known ? applied.last.windows : 0));
    for (int i = 0; i < WINDOWS; ++i)
        if (windows & 1 << i) VEHICLE::REMOVE_VEHICLE_WINDOW(car, i);
    applied.last = d;
    applied.known = true;
}
}  // namespace tv
