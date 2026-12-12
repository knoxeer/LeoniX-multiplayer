// project: TheVild
// Совместная игра: время суток и погода от хоста. Хост читает свои, остальные подтягиваются к нему.
// Функции игры этого файла проверяются отдельно (tools/prepare.py, группа coop_world): если какой-то нет,
// отключается только синхронизация мира.
#include "parts.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace tv {
namespace {
bool available = true;
}  // namespace

bool coop_world_available() { return available; }
void coop_world_missing(uint64_t) { available = false; }

coop::WorldState coop_world_read()
{
    coop::WorldState w;
    if (!available) return w;
    w.hour = static_cast<uint8_t>(std::clamp(CLOCK::GET_CLOCK_HOURS(), 0, 23));
    w.minute = static_cast<uint8_t>(std::clamp(CLOCK::GET_CLOCK_MINUTES(), 0, 59));
    w.second = static_cast<uint8_t>(std::clamp(CLOCK::GET_CLOCK_SECONDS(), 0, 59));
    // Ячейки по 8 байт: игра пишет в них хеши погоды и долю перехода.
    uint64_t from = 0, to = 0, blend = 0;
    MISC::GET_CURR_WEATHER_STATE(reinterpret_cast<Any>(&from), reinterpret_cast<Any>(&to), reinterpret_cast<Any>(&blend));
    float share = 0;
    std::memcpy(&share, &blend, sizeof share);
    if (!std::isfinite(share)) share = 0;
    w.weather_from = static_cast<uint32_t>(from);
    w.weather_to = static_cast<uint32_t>(to);
    w.blend = static_cast<uint16_t>(std::lround(std::clamp(share, 0.f, 1.f) * 65535));
    return w;
}

bool coop_world_apply(const coop::WorldState& host)
{
    if (!available) return false;
    if (host.weather_from && host.weather_to)
        MISC::SET_CURR_WEATHER_STATE(host.weather_from, host.weather_to, host.blend / 65535.f, FALSE);
    const int ours = CLOCK::GET_CLOCK_HOURS() * 3600 + CLOCK::GET_CLOCK_MINUTES() * 60 + CLOCK::GET_CLOCK_SECONDS();
    const int theirs = host.hour * 3600 + host.minute * 60 + host.second;
    if (!coop::clock_needs_set(ours, theirs)) return false;
    CLOCK::SET_CLOCK_TIME(host.hour, host.minute, host.second, FALSE);
    return true;
}

}  // namespace tv
