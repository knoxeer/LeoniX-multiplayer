// project: TheVild
// Совместная игра: поза, оружие, прицел, здоровье, розыск и одежда игрока и его призрака у друзей.
// Функции игры этого файла проверяются отдельно (tools/prepare.py, группа coop_body): если какой-то нет,
// отключается только эта синхронизация, а сама совместная игра работает дальше.
#include "parts.h"

#include <algorithm>
#include <cmath>

namespace tv {
namespace {
bool available = true;
uint64_t tasks = 0;
uint16_t shots = 0;
bool shooting_before = false;
double shot_at = 0;

Vector3 forward_of(const Vector3& rotation)
{
    const double pitch = rotation.x * 3.14159265358979 / 180, yaw = rotation.z * 3.14159265358979 / 180;
    return vec(static_cast<float>(-std::sin(yaw) * std::cos(pitch)), static_cast<float>(std::cos(yaw) * std::cos(pitch)),
               static_cast<float>(std::sin(pitch)));
}
// Курс в градусах, как у игры: 0 — на север (+Y), против часовой стрелки.
float heading_to(const Vector3& from, const Vector3& to)
{
    return static_cast<float>(std::atan2(-(to.x - from.x), to.y - from.y) * 180 / 3.14159265358979);
}
}  // namespace

bool coop_body_available() { return available; }
uint64_t coop_body_tasks() { return tasks; }
void coop_body_missing(uint64_t) { available = false; }

void coop_body_sample()
{
    if (!available || !ctx.ready) return;
    // Выстрел — начало стрельбы или каждые 0.1 с, пока она идёт: очередь автомата не превращается в выстрел на каждый кадр.
    const bool shooting = PED::IS_PED_SHOOTING(ctx.ped) != FALSE;
    if (shooting && (!shooting_before || ctx.now - shot_at >= 0.1)) {
        ++shots;
        shot_at = ctx.now;
    }
    shooting_before = shooting;
}

coop::BodyState coop_body_read()
{
    coop::BodyState body;
    body.shots = shots;
    if (!available || !exists(ctx.ped)) return body;
    if (ENTITY::IS_ENTITY_DEAD(ctx.ped)) {
        body.flags = coop::BODY_DEAD;
        body.health = 0;
        return body;
    }
    if (PED::IS_PED_DUCKING(ctx.ped)) body.flags |= coop::BODY_CROUCH;
    if (CAM::IS_AIM_CAM_ACTIVE()) body.flags |= coop::BODY_AIM;
    if (shooting_before) body.flags |= coop::BODY_SHOOT;
    if (PED::IS_PED_RELOADING(ctx.ped)) body.flags |= coop::BODY_RELOAD;
    if (PED::IS_PED_AIMING_FROM_COVER(ctx.ped) || PED::IS_PED_GOING_INTO_COVER(ctx.ped)) body.flags |= coop::BODY_COVER;
    if (PED::IS_PED_RAGDOLL(ctx.ped)) body.flags |= coop::BODY_RAGDOLL;
    alignas(16) uint64_t held[2]{};
    if (WEAPON::GET_CURRENT_PED_WEAPON(ctx.ped, reinterpret_cast<Any>(held), 0, FALSE) && held[0] <= UINT32_MAX)
        body.weapon = static_cast<uint32_t>(held[0]);
    // Точка прицела: 60 м по взгляду камеры.
    const Vector3 eye = CAM::GET_GAMEPLAY_CAM_COORD(), look = forward_of(CAM::GET_GAMEPLAY_CAM_ROT(2));
    body.aim[0] = eye.x + look.x * 60, body.aim[1] = eye.y + look.y * 60, body.aim[2] = eye.z + look.z * 60;
    const int health = ENTITY::GET_ENTITY_HEALTH(ctx.ped), maximum = ENTITY::GET_ENTITY_MAX_HEALTH(ctx.ped, FALSE);
    body.health = maximum > 0 ? static_cast<uint8_t>(std::clamp(health * 100 / maximum, 0, 100)) : 100;
    body.wanted = static_cast<uint8_t>(std::clamp(PLAYER::GET_PLAYER_WANTED_LEVEL(ctx.ped), 0, 6));
    return body;
}

bool coop_look_read(std::vector<uint32_t>* items)
{
    WardrobeContents contents;
    if (!items || !exists(ctx.ped) || !wardrobe_read(ctx.ped, &contents)) return false;
    items->clear();
    for (const auto& item : contents.items)
        if (item.worn && item.key && items->size() < coop::LOOK_MAX) items->push_back(item.key);
    std::sort(items->begin(), items->end());
    items->erase(std::unique(items->begin(), items->end()), items->end());
    return true;
}

void coop_body_apply(Ped ped, const coop::BodyState& body, BodyApplied& applied, bool combat)
{
    if (!available || !exists(ped)) return;
    // Смерть: призрак погибает по-настоящему (падает, как убитый). Возрождение — новый призрак, его создаёт coop.cpp.
    if (body.flags & coop::BODY_DEAD) {
        if (!applied.dead) {
            applied.dead = true;
            ENTITY::SET_ENTITY_INVINCIBLE(ped, FALSE);
            ENTITY::SET_ENTITY_HEALTH(ped, 0, Entity{}, FALSE, FALSE);
        }
        return;
    }
    // Оружие в руках: выдаём и берём его так же, как «Выдача оружия» в меню. Проверка через 3 с, до трёх попыток.
    if (body.weapon && (body.weapon != applied.weapon || (applied.weapon_tries < 3 && ctx.now >= applied.weapon_check_at &&
                                                          !WEAPON::IS_PED_CARRYING_WEAPON(ped, body.weapon)))) {
        if (body.weapon != applied.weapon) applied.weapon_tries = 0;
        applied.weapon = body.weapon;
        applied.weapon_check_at = ctx.now + 3;
        ++applied.weapon_tries;
        if (WEAPON::IS_WEAPON_VALID(body.weapon)) {
            const Hash weapon = body.weapon;
            ++tasks;
            post("Co-op: player's weapon", [ped, weapon] {
                if (!exists(ped)) return;
                if (!WEAPON::IS_PED_CARRYING_WEAPON(ped, weapon)) {
                    give_inventory_item(ped, weapon, 0);
                    for (int i = 0; i < 30 && !task_cancelled() && exists(ped) && !WEAPON::IS_PED_CARRYING_WEAPON(ped, weapon); ++i) WAIT(0);
                }
                if (!task_cancelled() && exists(ped) && WEAPON::IS_PED_CARRYING_WEAPON(ped, weapon))
                    WEAPON::SET_CURRENT_PED_WEAPON(ped, weapon, TRUE, 0, FALSE, FALSE, 0);
            });
        }
    }
    // Прицел и стрельба: призрак разворачивается туда, куда смотрит друг.
    const Vector3 target = vec(body.aim[0], body.aim[1], body.aim[2]);
    if (body.flags & (coop::BODY_AIM | coop::BODY_SHOOT)) ENTITY::SET_ENTITY_HEADING(ped, heading_to(position(ped), target));
    const uint16_t fresh = applied.shots_known ? static_cast<uint16_t>(body.shots - applied.shots) : 0;
    applied.shots = body.shots;
    applied.shots_known = true;
    if (!combat) return;
    const bool reloading = (body.flags & coop::BODY_RELOAD) != 0;
    if (reloading && !applied.reloading) WEAPON::MAKE_PED_RELOAD(ped);
    applied.reloading = reloading;
    // Видимые выстрелы без урона: трассер и звук из оружия призрака в точку прицела. Не больше трёх за раз.
    if (fresh && fresh < 100 && body.weapon && WEAPON::IS_WEAPON_VALID(body.weapon)) {
        Vector3 muzzle = position(ped);
        muzzle.z += 0.5f;
        const Vector3 ahead = forward_of(vec(0, 0, heading_to(muzzle, target)));
        muzzle.x += ahead.x * 0.8f, muzzle.y += ahead.y * 0.8f;
        for (int i = 0; i < std::min<int>(fresh, 3); ++i)
            MISC::SHOOT_SINGLE_BULLET_BETWEEN_COORDS_IGNORE_ENTITY(muzzle, target, 0, TRUE, body.weapon, ped, TRUE, -1.f, FALSE, ped, Entity{});
    }
}

void coop_look_apply(Ped ped, const coop::LookState& look, BodyApplied& applied)
{
    if (!available || !exists(ped) || (applied.look_done && applied.look_revision == look.revision) || look.items.empty()) return;
    applied.look_done = true;
    applied.look_revision = look.revision;
    const auto items = look.items;
    // Вещи кладутся в инвентарь призрака тем же способом, что и оружие: игра надевает их на персонажа той же модели.
    ++tasks;
    post("Co-op: player's outfit", [ped, items] {
        for (uint32_t key : items) {
            if (task_cancelled() || !exists(ped)) return;
            give_inventory_item(ped, key, 0);
            WAIT(0);
        }
    });
}

}  // namespace tv
