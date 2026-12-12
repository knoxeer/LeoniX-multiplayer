// project: TheVild
// Счётчик игроков онлайн по всему LeoniX (его показывает лаунчер). Фоновый поток раз в 30 секунд отмечает эту игру
// на главном сервере LeoniX (на каком бы сервере игрок ни был) случайным номером запуска (без ника, адреса в игре
// и других данных) и узнаёт, сколько игр с модом сейчас отмечено. Список игроков — с того сервера, где игрок.
// Игровой тик только читает готовое число: сеть никогда не тормозит кадр.
#include "suite.h"
#include "coop_net.h"

#include <chrono>
#include <condition_variable>
#include <cstdlib>

namespace tv {
namespace {
constexpr auto PERIOD = std::chrono::seconds(30), RETRY = std::chrono::seconds(10), LIST = std::chrono::seconds(10);

struct Online {
    std::mutex lock;
    std::condition_variable wake;
    bool stop = false, poke = false;
    std::string server;
    std::atomic<bool> wanted{false}, list_wanted{false};
    std::atomic<int> count{-1};
    // Ники игроков сервера (только те, кто разрешил показывать ник) и сколько всего игроков; под lock.
    std::vector<coop::PlayerEntry> players;
    int total = -1;
    std::atomic<int> max{0};  // мест на сервере (0 — без ограничения или ещё не знаем)
    std::thread thread;
};
Online* online = nullptr;  // живёт до конца процесса; при горячей замене поток останавливается и ждётся

void run(Online* state)
{
    uint8_t id[16]{};
    BCryptGenRandom(nullptr, id, sizeof id, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    // Запуск из лаунчера: номер компьютера от него, чтобы игра и лаунчер считались одним человеком.
    char shared[40]{};
    if (GetEnvironmentVariableA("LEONIX_MACHINE_ID", shared, sizeof shared) == 32)
        for (int i = 0; i < 16; ++i) {
            const char pair[3] = {shared[i * 2], shared[i * 2 + 1], 0};
            id[i] = static_cast<uint8_t>(std::strtoul(pair, nullptr, 16));
        }
    id[0] |= 1;  // нулевой номер сервер понимает как «только спросить»
    int failures = 0, list_failures = 0;
    auto counted_at = std::chrono::steady_clock::time_point{};
    std::unique_lock<std::mutex> lock(state->lock);
    while (!state->stop) {
        bool ok = false;
        // Список ников — раз в 10 с, отметка онлайна — как раньше, раз в 30 с.
        if (state->list_wanted) {
            const auto server = state->server;
            lock.unlock();
            int total = -1;
            std::vector<coop::PlayerEntry> players;
            const bool listed = coop::query_players(server, 3000, &total, &players);
            coop::ServerInfo info;
            if (listed && coop::query_server(server, 3000, &info)) state->max = info.max_players;
            lock.lock();
            if (listed) {
                state->players = std::move(players);
                state->total = total;
                list_failures = 0;
            } else if (++list_failures >= 2) {
                state->players.clear();
                state->total = -1;
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (state->wanted && (state->poke || now - counted_at >= PERIOD || state->count < 0)) {
            counted_at = now;
            lock.unlock();
            int count = -1;
            ok = coop::query_online(coop::DEFAULT_SERVER, id, 3000, &count);
            lock.lock();
            if (ok) {
                state->count = count;
                failures = 0;
            } else if (++failures >= 2) {
                state->count = -1;  // две неудачи подряд: не показываем устаревшее число
            }
        }
        const auto pause = state->list_wanted ? LIST : ok || !state->wanted ? PERIOD : RETRY;
        state->wake.wait_for(lock, pause, [&] { return state->stop || state->poke; });
        state->poke = false;
    }
}
}  // namespace

void online_tick(bool wanted, const std::string& server, bool list)
{
#if defined(THEVILD_TESTING)
    (void)wanted;
    (void)server;
    (void)list;
#else
    if (!online) {
        if (!wanted && !list) return;
        online = new Online;
    }
    {
        std::lock_guard<std::mutex> lock(online->lock);
        online->server = server.empty() ? coop::DEFAULT_SERVER : server;
    }
    const bool was = online->wanted.exchange(wanted);
    const bool listed = online->list_wanted.exchange(list);
    if (!online->thread.joinable()) {
        online->thread = std::thread(run, online);
    } else if ((wanted && !was) || (list && !listed)) {
        // включили снова — отметиться сразу, а не через 30 секунд
        { std::lock_guard<std::mutex> lock(online->lock); online->poke = true; }
        online->wake.notify_all();
    }
#endif
}

int online_max() { return online ? online->max.load() : 0; }
int online_count() { return online && online->wanted ? online->count.load() : -1; }
bool online_players(std::vector<coop::PlayerEntry>* players, int* total)
{
    if (!online || !online->list_wanted) return false;
    std::lock_guard<std::mutex> lock(online->lock);
    if (online->total < 0) return false;
    *players = online->players;
    *total = online->total;
    return true;
}

void online_stop()
{
    if (!online || !online->thread.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(online->lock);
        online->stop = true;
    }
    online->wake.notify_all();
    online->thread.join();
    delete online;
    online = nullptr;
}
}  // namespace tv
