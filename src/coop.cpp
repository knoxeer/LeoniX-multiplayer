// project: TheVild
// Совместная игра: другие игроки сессии видны как «призраки» — NPC с их моделью, ником, меткой на карте и
// машиной. Сеть и шифрование — coop_net.cpp; здесь только игровой поток.
#include "suite.h"
#include <vector>
#include "coop_net.h"
#include "wheel_sync.h"
#include "parts.h"

#include <deque>
#include <map>
#include <random>
#include <set>
#include <sstream>

namespace tv {
// Перенос игрока (к другу по сессии, в общую точку): ждёт землю на месте, иначе возвращает назад.
namespace {
bool travelling = false;
void set_position(Entity e, Vector3 point)
{
    ENTITY::SET_ENTITY_VELOCITY(e, vec(0, 0, 0));
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(e, point, FALSE, FALSE, FALSE, 0.f);
}
}  // namespace

bool motion_busy() { return travelling; }
bool ground_at(Vector3 at, float* height)
{
    alignas(16) float result[4]{}, normal[4]{};
    at.z = 1000;
    if (!MISC::GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD(at, reinterpret_cast<Any>(result), reinterpret_cast<Any>(normal))) return false;
    if (!std::isfinite(result[0]) || result[0] < -1000 || result[0] > 10000) return false;
    *height = result[0];
    return true;
}

void teleport_to(Vector3 destination, float heading, bool find_ground)
{
    if (!std::isfinite(destination.x) || !std::isfinite(destination.y) || !std::isfinite(destination.z) || !std::isfinite(heading)) return;
    const Entity target = ctx.mover;
    const Ped actor = ctx.ped;
    const Vector3 origin = position(target);
    const float origin_heading = ENTITY::GET_ENTITY_HEADING(target);
    post("Teleporting…", [destination, heading, find_ground, target, actor, origin, origin_heading]() mutable {
        travelling = true;
        bool successful = false;
        const bool was_frozen = ENTITY::_IS_ENTITY_FROZEN(target) != FALSE;
        ENTITY::FREEZE_ENTITY_POSITION(target, TRUE);
        for (int step = 0; step < 100; ++step) {
            if (task_cancelled() || ctx.ped != actor || !exists(target)) break;
            STREAMING::REQUEST_COLLISION_AT_COORD(destination);
            bool grounded = !find_ground;
            if (find_ground) {
                float height = 0;
                grounded = ground_at(destination, &height);
                if (grounded) destination.z = height + 1.0f;
            }
            Vector3 probe = destination;
            if (!grounded) probe.z = 800;
            set_position(target, probe);
            if (grounded && step >= 4 && ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(target)) {
                successful = true;
                break;
            }
            WAIT(50);
        }
        if (exists(target)) {
            if (!successful) {
                STREAMING::REQUEST_COLLISION_AT_COORD(origin);
                set_position(target, origin);
                ENTITY::SET_ENTITY_HEADING(target, origin_heading);
            } else {
                set_position(target, destination);
                ENTITY::SET_ENTITY_HEADING(target, heading);
            }
            ENTITY::FREEZE_ENTITY_POSITION(target, was_frozen);
        }
        travelling = false;
        notice(successful ? "Teleport complete" : "Teleport cancelled: returned to starting point");
    });
}

namespace {

// Поток сети не останавливается при выгрузке DLL: join под loader lock мог бы зависнуть, поэтому объект живёт до конца процесса.
coop::Link& link = *new coop::Link;
std::string server_address, nickname, password;
std::string public_password = coop::PUBLIC_PASSWORD;  // пароль общей игры: у сервера с паролем — тот, что ввели в лаунчере
uint32_t session_id = 0;
bool creating = false, show_tags = true, show_blips = true, smooth = true, show_public = true, sync_body = true, sync_look = true, combat_fx = false, pvp = true, send_reports = true, stay_public = true, sync_world = true, sync_crowd = false,
     world_empty = true, own_spawn = true;
int create_retries = 0;
coop::AutoConnect launcher;
bool launcher_pending = false;
int bot_program = 2;  // 0 — вся программа, 1 — только пешком, 2 — только машина, 3 — мишень
coop::PlayerState last_sent;
coop::BodyState last_body;  // наш последний отправленный кадр: с ним сравниваем, менялось ли что-то
double sent_at = -1, key_at = 0;
float nearest_player = 1e9f;  // до ближайшего игрока сессии, м (для частоты отправки)
double send_at = 0, look_read_at = 0, look_send_at = 0, rejoin_at = 0, ping_send_at = 0;
coop::LookState my_look;
int look_bursts = 0;
// Сетевая диагностика: счётчики с начала подключения, скорость в секунду считают RateMeter.
struct Diagnostics {
    uint64_t frames_in = 0, frames_out = 0, events_in = 0, events_out = 0, drops = 0, snaps = 0, tasks = 0, recreated = 0, handovers = 0;
    float error = 0;  // ошибка позиции призраков, м (сглаженная)
    int age = 0;      // возраст последнего кадра друга, мс
    int delay = 0, jitter = 0;  // задержка буфера интерполяции и разброс прихода кадров, мс
    uint64_t teleports = 0, refused_claims = 0, life_fixes = 0;
    uint64_t driver_reseats = 0;  // копию водителя пришлось снова сажать в копию машины
    uint64_t event_duplicates = 0, event_skipped = 0;
    uint64_t damage_in = 0, damage_out = 0, wrecks = 0, hits_in = 0, hits_out = 0, walk_tasks = 0, legs_failed = 0;
    uint64_t world_in = 0, world_out = 0, clock_sets = 0;
    uint64_t crowd_in = 0, crowd_out = 0;
    uint64_t owner_notes = 0, parked_in = 0, parked_out = 0, adopted = 0, given_away = 0;
    coop::RttHistory rtt;
    coop::RateMeter rate_in, rate_out, rate_lost, bytes_in, bytes_out, frame_in, frame_out, task_rate;
    double log_at = 0;
} diag;
Vector3 car_last{};
Vehicle car_seen{};
Vehicle my_last_car{};  // машина, которую мы вели последней: может стать копией машины друга (передача)
// Владение: номер нашей машины, общий у всех игроков, и эпоха заявки. driving_car — за рулём какой машины мы сейчас.
uint32_t my_car_id = 0;
uint16_t my_car_epoch = 0, car_counter = 0;
Vehicle driving_car{};
// Реестр машин на сервере. Здесь — машины, в которых сейчас никто не едет: наши настоящие (mine: мы владельцы,
// шлём их место) и копии чужих (владелец шлёт, где они). Машина, которую ведёт друг, живёт у его призрака.
struct Parked {
    Vehicle car{};
    uint64_t model = 0;
    uint16_t epoch = 0;
    bool mine = false, spawning = false;
    float pos[3]{}, rot[3]{};
    float sent_pos[3]{};
    double seen = 0, sent_at = -10, retry_at = 0;
    bool dirty = false;  // владелец прислал новое место: поставить копию туда
};
double last_car_sent_at = -10;  // наша последняя машина, когда стоит: когда и где о ней сообщили
float last_car_sent_pos[3]{};
std::map<uint32_t, Parked> parked;
double registry_at = 0, where_at = 0;
coop::ClaimBook claims;
// Надёжные события: наша исходящая очередь и подтверждения, которые надо отправить друзьям (по их потоку).
coop::EventOut events_out;
std::map<int, std::pair<uint32_t, std::vector<uint32_t>>> acks_due;
bool me_dead = false;      // мы мертвы (сообщено событием), ждём возрождения
// Кто последним ранил нас (для списка убийств): умерли в течение KILL_CREDIT секунд после попадания — убил он.
int last_hitter = 0;
uint32_t last_hit_weapon = 0;
double last_hit_at = -100;
constexpr double KILL_CREDIT = 10;
// Повреждения нашей машины: последнее отправленное состояние, когда отправили, взрыв уже сообщён.
coop::CarDamage damage_sent;
double damage_sent_at = -10;
uint32_t wreck_posted = 0;
// Мир сессии. Хост: что и когда отправили, сколько было игроков. Остальные: последнее от хоста и от кого.
coop::WorldState world_sent, world_got;
double world_sent_at = -10, world_got_at = -100;
size_t world_members = 0;
int world_from = 0;
bool world_pending = false;
// Общий трафик: кто сейчас наш источник (мы сами — значит, никого ведущего рядом), сколько у нас ведомых.
int crowd_source = 0, crowd_followers = 0;
uint16_t crowd_seq = 0;
double crowd_sent_at = -10;
size_t crowd_last_count = 0;
Vehicle event_car{};       // в какой машине мы сидели по последнему событию посадки
uint32_t event_car_id = 0;  // кто ведёт машину с каким номером, по всем игрокам сессии
double car_seen_at = 0;
float car_velocity[3]{};
float motion_dt = 0;  // последний шаг часов движения

// Часы движения (coop::motion_step), обновляются раз в кадр при первом обращении.
double motion_clock()
{
    static double seen = -1, motion = 0;
    static int last_timer = 0;
    if (ctx.now != seen) {
        const int timer = vh::invoke<int>(0x582C0998B0981713ull);  // GET_GAME_TIMER, мс
        const double step = seen < 0 ? 0 : coop::motion_step(ctx.now - seen, (timer - last_timer) / 1000.0);
        motion = seen < 0 ? ctx.now : motion + step;
        motion_dt = static_cast<float>(step);
        seen = ctx.now;
        last_timer = timer;
    }
    return motion;
}

// Жизненный цикл копии друга в нашей игре: пусто → ждёт создания → грузится модель → в игре.
// Если игра сама удалила копию (далеко, нехватка памяти), она возвращается в «ждёт создания» и создаётся заново.
enum class Life { Empty, Pending, Streaming, Live };
struct Snapshot {
    coop::PlayerState state;
    double time = 0;
};
struct Ghost {
    Snapshot previous, last;
    bool has_previous = false, has = false;
    std::string nick;
    Ped ped{};
    uint64_t ped_model = 0;
    Vehicle car{};
    uint64_t car_model = 0;
    double retry_at = 0, task_at = 0, far_since = 0;
    Vector3 walk_goal{};
    float commanded = 0;  // какую скорость машине-копии задали в прошлом кадре, м/с
    coop::CarDrive drive;
    float last_yaw = 0;
    coop::WheelMotion wheel_motion;
    bool yaw_set = false, beyond = false;
    double moved_at = 0;  // когда копию машины вели в прошлый раз
    coop::CarStall stall;
    bool wheels_turning = false;
    float frame_avg = 0.07f;  // сглаженная длина кадра, с
    float walk_pace = 0, speed_hold = 0;
    double walk_since = 0, legs_off_until = 0;  // когда пошла задача ходьбы; до какого времени ходьба задачей не работает
    float error = 0;  // расстояние от призрака до точки, где друг должен быть, м
    Life ped_life = Life::Empty, car_life = Life::Empty;
    bool car_adopted = false;  // копия сделана из нашей бывшей машины: при уходе друга её не удаляем
    bool walking = false;
    std::set<uint32_t> chats;
    coop::BodyState body;
    bool has_body = false;
    coop::LookState look;
    bool has_look = false;
    BodyApplied applied;
    int rtt = -1;  // пинг друга до сервера, мс; приходит раз в 2 с
    double rtt_at = 0;
    // Метка игрока на карте и мини-карте: по его присланной позиции, а не по призраку — видна на любом
    // расстоянии и пока призрак ещё не создан.
    int blip = 0;
    Vector3 blip_point{};
    int tint = 0;  // строка PLAYER_TINTS: цвет точки над головой и метки на карте
    double blip_at = 0;
    coop::Interpolator buffer;  // снимки друга: копия идёт между ними с небольшой задержкой
    coop::Pose pose;            // где копия должна быть в этом кадре
    uint32_t car_id = 0;        // общий номер машины, копию которой мы держим, и эпоха владения друга
    uint16_t car_epoch = 0;
    bool car_refused = false;   // друг заявил машину, которую ведёт кто-то с более сильной заявкой: ждём, пока он уступит
    coop::LifeGuard life;
    coop::EventIn events;
    // Попадания по копии: у копии большой запас здоровья, его убыль от наших выстрелов уходит другу событием.
    bool hit_ready = false;
    double shot_note_at = 0;
    int hit_pending = 0;
    uint32_t hit_weapon = 0;
    double hit_sent_at = -1;
    // Замер плавности: где копия и её цель были в прошлом кадре (для счёта рывков).
    Vector3 q_pos{}, q_target{};
    float q_yaw = 0, q_target_yaw = 0;
    bool q_has = false, q_car = false, q_jump = false, q_twist = false;
    coop::CarDamage damage;      // повреждения машины друга, как он их прислал
    bool has_damage = false;
    DamageApplied damage_applied;  // что уже сделано с нашей копией его машины
};
std::map<int, Ghost> ghosts;

// Цвет игрока — по его номеру в сессии, у всех одинаковый. rgba — ник над головой, blip — набор игры, который красит
// метку на карте. Названия этих наборов неизвестны (незнакомое название игра молча пропускает), поэтому взяты номера
// из её таблицы, а цвета сверены на экране.
struct PlayerTint {
    uint32_t rgba;
    Hash blip;
};
constexpr PlayerTint PLAYER_TINTS[] = {
    {0xFFB83DFF, 0x7C7D6126}, {0x2EF0F0FF, 0x33B8815A}, {0x5CFF6CFF, 0x5D29BF65}, {0xFF3030FF, 0x15416CA6},
    {0xD030D0FF, 0x518C57F4}, {0xFFFF30FF, 0x27C3C5B9}, {0x8C8CE8FF, 0x4630A8C6}, {0xFF7A7AFF, 0x0E0E6072},
};
void map_click();  // ПКМ на большой карте — перенос к своей метке
constexpr Hash BLIP_BIG = 0x701AD0E1;  // набор игры «метка в полтора раза крупнее»

// Журнал синхронизации: строки «[LeoniX] mp…» пишутся в LeoniX.log и (если не выключено) копятся для сервера —
// по ним потом разбираем, где расходятся копии у разных игроков. Чат и пароли сюда не попадают.
std::string report_buffer;
// Плавность копий за 10 с — для автоподбора параметров на сервере (строка Q в журнале).
struct Quality {
    uint64_t frames = 0, car_frames = 0, stutters = 0, turns = 0, off_path = 0, extra = 0, snaps_at = 0;
    double jump_max = 0, follow_sum = 0, follow_max = 0, started = -1;
};
Quality quality;
double report_at = 0;
// Буфер для сервера: при переполнении выбрасываются самые старые строки целиком (в LeoniX.log они остаются).
void queue_report(const std::string& lines)
{
    report_buffer += lines;
    if (report_buffer.size() <= 32768) return;
    const auto cut = report_buffer.find('\n', report_buffer.size() - 32768);
    report_buffer.erase(0, cut == std::string::npos ? report_buffer.size() : cut + 1);
}
void mp_log(const std::string& line)
{
    logLine(line.c_str());
    if (!send_reports) return;
    queue_report(line + "\n");
}

void save_settings()
{
    std::string text = "# LeoniX co-op: server address (host or host:port) and nickname. The password is never saved.\n";
    text += "server=" + server_address + "\nnick=" + nickname + "\n";
    if (!write_text(L"coop.ini", text)) notice("Could not save settings");
}
void load_settings()
{
    std::istringstream input(read_text(L"coop.ini"));
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("server=", 0) == 0) server_address = coop::clean_text(line.substr(7), 253);
        if (line.rfind("nick=", 0) == 0) nickname = coop::clean_text(line.substr(5), coop::NICK_MAX);
    }
    // Запуск не со страницы «Мультиплеер»: адрес не задан — входим в общую игру основного сервера.
    // Старый адрес основного сервера цифрами заменяется именем.
    if (server_address.empty() || server_address == "144.202.29.74" || server_address == "144.202.29.74:27015")
        server_address = coop::DEFAULT_SERVER;
    show_tags = preference("coop_tags", 1, 0, 1) != 0;
    show_blips = preference("coop_blips", 1, 0, 1) != 0;
    smooth = preference("coop_smooth", 1, 0, 1) != 0;
    show_public = preference("coop_public", 1, 0, 1) != 0;
    send_reports = preference("coop_reports", 1, 0, 1) != 0;
    // Быть в общей игре сервера: мод сам возвращает в неё после обрыва связи, горячей замены кода и т. п.
    stay_public = preference("coop_stay", 1, 0, 1) != 0;
    sync_body = preference("coop_body", 1, 0, 1) != 0;
    sync_look = preference("coop_look", 1, 0, 1) != 0;
    combat_fx = preference("coop_combat", 1, 0, 1) != 0;
    bot_program = preference("coop_bot_program", 2, 0, 3);
    pvp = preference("coop_pvp", 1, 0, 1) != 0;
    sync_world = preference("coop_world", 1, 0, 1) != 0;
    sync_crowd = preference("coop_crowd", 0, 0, 1) != 0;
    world_empty = preference("world_empty", 1, 0, 1) != 0;
    own_spawn = preference("own_spawn", 1, 0, 1) != 0;
}

// ---- Застывший персонаж ----
// Игрок однажды остался заморожен на месте (FREEZE_ENTITY_POSITION) без всякой причины: ходить нельзя, хотя ни
// полёт, ни съёмка, ни телепорт, ни «Заморозить на месте» не включены. Кто поставил заморозку, найти не удалось
// (так бывает, если мод перезагрузили посреди действия, которое потом её снимает). Пешком, живой, заморожен дольше
// 8 с (дольше самого долгого телепорта) и никто из мода его не держит — снимаем и пишем в журнал.
double frozen_since = -1;
void unfreeze_stuck_player()
{
    const bool held = motion_busy() || skins_active();  // выбор скина держит игрока сам
    const bool stuck = ctx.ready && exists(ctx.ped) && !exists(ctx.vehicle) && !ENTITY::IS_ENTITY_DEAD(ctx.ped) &&
                       ENTITY::_IS_ENTITY_FROZEN(ctx.ped) && !held;
    if (!stuck) {
        frozen_since = -1;
        return;
    }
    if (frozen_since < 0) frozen_since = ctx.now;
    if (ctx.now - frozen_since < 8) return;
    frozen_since = -1;
    ENTITY::FREEZE_ENTITY_POSITION(ctx.ped, FALSE);
    const Vector3 at = position(ctx.ped);
    mp_log(format("[LeoniX] player was frozen in place for 8 s with nothing in the mod holding him: unfroze (at %.1f %.1f %.1f)",
                  at.x, at.y, at.z));
}

// ---- Без полиции ----
// Пока включён пустой город: розыска нет (уровень выключен и сразу сбрасывается), полиция игрока не замечает и не
// вызывается. Полицейских, которые уже есть, убирает coop_world_empty вместе с остальными людьми. Выключили — как было.
bool law_off = false;
int law_saved_max = -1;
void world_no_law()
{
    const bool want = world_empty && ctx.ready && exists(ctx.ped);
    if (want) {
        if (!law_off) {
            law_saved_max = PLAYER::GET_MAX_WANTED_LEVEL();
            mp_log(format("[LeoniX] empty city: wanted level off (game max was %d)", law_saved_max));
        }
        law_off = true;
        PLAYER::SET_MAX_WANTED_LEVEL(0);
        PLAYER::_SET_DISABLE_PLAYER_WANTED_LEVEL(ctx.ped, TRUE);
        PLAYER::SET_POLICE_IGNORE_PLAYER(ctx.ped, TRUE);
        if (PLAYER::GET_PLAYER_WANTED_LEVEL(ctx.ped) > 0) {
            PLAYER::VI_RAISE_PLAYER_WANTED_LEVEL(ctx.ped, 0);  // 1.0.2.1: нулевой уровень — полный сброс розыска
            AUDIO::CANCEL_ALL_POLICE_REPORTS();
        }
    } else if (law_off && !world_empty) {
        law_off = false;
        if (law_saved_max > 0) PLAYER::SET_MAX_WANTED_LEVEL(law_saved_max);
        if (exists(ctx.ped)) {
            PLAYER::_SET_DISABLE_PLAYER_WANTED_LEVEL(ctx.ped, FALSE);
            PLAYER::SET_POLICE_IGNORE_PLAYER(ctx.ped, FALSE);
        }
        mp_log("[LeoniX] empty city off: wanted level back");
    }
}

// ---- Место появления ----
// Все игроки появляются в одной точке: при запуске игры (один раз, горячая замена не переносит) и после смерти.
// Точка — в аэропорту.
Vector3 SPAWN_POINT = vec(-2718.91f, -539.74f, 5.07f);
// Вход в игру: игрока ставим в аэропорт на первом тике мода (ещё под загрузочным экраном) и дальше следим. После
// загрузки игра показывает кат-сцену и в её конце возвращает игрока на место из сохранения; команд для кат-сцен в
// этой игре нет, поэтому её узнаём по признакам: загрузочный экран, затемнение, не игровая камера. Пока что-то из этого
// есть — переносим раз в секунду (до SPAWN_TRIES раз). Как только игрок видит мир игровой камерой, а сам он далеко —
// мгновенно закрываем экран чёрным, переносим, ждём землю и открываем. Удача — SPAWN_HOLD с подряд у точки при
// игровой камере. Молча: без «Телепортация…» и уведомлений.
constexpr int SPAWN_TRIES = 100;
constexpr double SPAWN_HOLD = 5.0, SPAWN_GIVE_UP = 300.0;
constexpr double SPAWN_COVER_MIN = 0.3, SPAWN_COVER_MAX = 45.0;  // кат-сцена при входе идёт ~15 с
// Переносить во время вступления нельзя: оно обрывается, и игра не включает миникарту до первой смерти. Поэтому под
// чёрным экраном ждём, пока игрок SPAWN_SETTLE с подряд смотрит своей камерой, и только тогда переносим.
constexpr double SPAWN_SETTLE = 1.0;
constexpr float SPAWN_NEAR = 50.f;  // за секунду пешком дальше не уйти; возврат игры — километры
int spawn_tries = 0;
double spawn_placed_at = 0, spawn_watch_from = -1;  // с какого момента игрок смотрит своей камерой без перерыва
double spawn_start = -1, spawn_try_at = 0, spawn_held_from = -1, spawn_cover_from = -1;
bool spawn_covered = false, spawn_froze = false, spawn_was_frozen = false;
bool spawn_done = false;
std::string spawn_stage;  // признаки загрузки/кат-сцены в прошлом тике — для журнала переходов

// Игра двигает игрока и после «успеха» (конец кат-сцены). Первые ENTRY_WATCH с после входа следим за скачками больше
// 30 м, которые сделал не мод: скачок во время загрузки, затемнения или чужой камеры снова запускает перенос.
constexpr double ENTRY_WATCH = 240.0;
double entry_start = -1, jump_at = -1;
bool jump_blocked = false, jump_has_last = false;
Vector3 jump_last{};
bool spawn_was_dead = false;
double spawn_hold_until = -1, spawn_hold_at = 0;
Vector3 spawn_hold_pos{};  // после возрождения игра ещё может перенести к больнице — держим

// Оружие игрока на сервере: выдаётся после выбора скина и заново после смерти; пропало — выдаётся снова.
constexpr Hash SPAWN_WEAPON = 0xD1882243u;
Ped armed_ped{};
double arm_at = 0;

void starter_weapon_tick()
{
    if (!spawn_done || skins_active() || !ctx.ready || !exists(ctx.ped) || ENTITY::IS_ENTITY_DEAD(ctx.ped)) return;
    if (ctx.now < arm_at) return;
    if (ctx.ped == armed_ped && WEAPON::IS_PED_CARRYING_WEAPON(ctx.ped, SPAWN_WEAPON)) return;
    arm_at = ctx.now + 5;
    const Ped me = ctx.ped;
    post("Giving weapon", [me] {
        if (ctx.ped != me || !exists(me)) return;
        if (!WEAPON::IS_WEAPON_VALID(SPAWN_WEAPON)) return mp_log("[LeoniX] spawn: this game build has no spawn weapon");
        for (const uint64_t landing : {0ull, 0x0000000200000001ull}) {
            if (WEAPON::IS_PED_CARRYING_WEAPON(me, SPAWN_WEAPON)) break;
            give_inventory_item(me, SPAWN_WEAPON, landing);
            for (int i = 0; i < 30 && !task_cancelled() && ctx.ped == me && exists(me) && !WEAPON::IS_PED_CARRYING_WEAPON(me, SPAWN_WEAPON); ++i) WAIT(0);
            if (task_cancelled() || ctx.ped != me || !exists(me)) return;
        }
        if (!WEAPON::IS_PED_CARRYING_WEAPON(me, SPAWN_WEAPON)) return mp_log("[LeoniX] spawn: the game did not give the weapon, will retry");
        const Hash ammo = vh::invoke<Hash>(0xCD94608B80152C74ull, me, SPAWN_WEAPON);  // GET_PED_AMMO_TYPE_FROM_WEAPON
        int maximum = 0;
        vh::invoke<uint64_t>(0x85DF36CC23E9EDD3ull, me, &maximum, SPAWN_WEAPON);
        if (ammo && maximum > 0) vh::invoke<void>(0xEE189281A02E1E0Full, me, ammo, maximum, 0u);  // SET_PED_AMMO_BY_TYPE
        WEAPON::SET_CURRENT_PED_WEAPON(me, SPAWN_WEAPON, TRUE, 0, FALSE, FALSE, 0);
        armed_ped = me;
        mp_log(format("[LeoniX] spawn: weapon %08X given", SPAWN_WEAPON));
    });
}

void spawn_place(const char* why)
{
    if (!own_spawn || !exists(ctx.ped)) return;
    teleport_to(SPAWN_POINT, game_heading(ctx.mover), false);
    mp_log(format("[LeoniX] spawn: %s, placed at %.1f %.1f %.1f", why, SPAWN_POINT.x, SPAWN_POINT.y, SPAWN_POINT.z));
}

void spawn_tick()
{
    // Смерть и возрождение — и в одиночной игре: игра ставит у больницы, мы переносим в общую точку.
    if (ctx.ready && exists(ctx.ped)) {
        const bool dead = ENTITY::IS_ENTITY_DEAD(ctx.ped) != FALSE;
        if (spawn_was_dead && !dead) {
            spawn_place("respawn");
            armed_ped = Ped{};  // после смерти оружие выдаётся и берётся в руки заново
            spawn_hold_until = ctx.now + 10, spawn_hold_at = ctx.now + 0.5, spawn_hold_pos = SPAWN_POINT;
        }
        spawn_was_dead = dead;
        // 10 с после возрождения: если игра перенесла игрока (к больнице, на точку загрузки) — обратно в общую точку.
        if (!dead && ctx.now < spawn_hold_until && ctx.now >= spawn_hold_at) {
            spawn_hold_at = ctx.now + 0.5;
            // Перенос — это скачок больше 25 м за полсекунды; сам игрок так не уедет, его не возвращаем.
            const Vector3 here = position(ctx.ped);
            if (std::hypot(here.x - spawn_hold_pos.x, here.y - spawn_hold_pos.y) > 25.f) {
                spawn_place("respawn, the game moved us away");
                spawn_hold_pos = SPAWN_POINT;
            } else {
                spawn_hold_pos = here;
            }
        }
    }
    static bool entry_checked = false;  // следим только при настоящем входе в игру (не после горячей замены)
    if (!entry_checked && !spawn_done) {
        wchar_t seen[4];
        entry_checked = true;
        entry_start = GetEnvironmentVariableW(L"LEONIX_SPAWN_DONE", seen, 4) ? -2 : -1;
    }
    if (entry_start != -2 && exists(ctx.mover)) {
        if (entry_start < 0) entry_start = ctx.now;
        const Vector3 at = position(ctx.mover);
        if (jump_has_last && std::hypot(at.x - jump_last.x, at.y - jump_last.y) > 30.f) {
            jump_at = ctx.now;
            jump_blocked = DLC::GET_IS_LOADING_SCREEN_ACTIVE() || CAM::IS_SCREEN_FADED_OUT() || !CAM::IS_GAMEPLAY_CAM_RENDERING() ||
                           STREAMING::IS_PLAYER_SWITCH_IN_PROGRESS();
            mp_log(format("[LeoniX] spawn: the game moved the player %.0f m", std::hypot(at.x - jump_last.x, at.y - jump_last.y)));
        }
        jump_last = at, jump_has_last = true;
    }
    // Игра двинула игрока уже после «успеха» (загрузка, затемнение, кат-сцена — не свой телепорт из меню): снова в работу.
    if (spawn_done && own_spawn && !skins_active() && jump_at >= 0 && ctx.now - jump_at < 0.1 && jump_blocked && entry_start >= 0 &&
        ctx.now - entry_start < ENTRY_WATCH && ctx.ready) {
        const Vector3 at = position(ctx.mover);
        if (std::hypot(at.x - SPAWN_POINT.x, at.y - SPAWN_POINT.y) > SPAWN_NEAR) {
            mp_log("[LeoniX] spawn: the game moved the player after the spawn was done — watching again");
            spawn_done = false;
            spawn_held_from = -1;
            SetEnvironmentVariableW(L"LEONIX_SPAWN_DONE", nullptr);
        }
    }
    if (spawn_done) return;
    wchar_t mark[4];
    if (GetEnvironmentVariableW(L"LEONIX_SPAWN_DONE", mark, 4)) {
        spawn_done = true;
        return;
    }
    if (!own_spawn) {
        spawn_done = true;
        welcome_show();
        return;
    }
    if (!ctx.ready || !exists(ctx.ped) || ENTITY::IS_ENTITY_DEAD(ctx.ped)) return;
    if (skins_active() && spawn_start >= 0) {  // идёт выбор скина: игрок у точки, камера своя — ждать не считаем
        spawn_start = ctx.now - 1;
        spawn_held_from = -1;
        return;
    }
    const bool loading = DLC::GET_IS_LOADING_SCREEN_ACTIVE() != FALSE, faded = CAM::IS_SCREEN_FADED_OUT() != FALSE,
               gameplay = CAM::IS_GAMEPLAY_CAM_RENDERING() != FALSE;
    const bool watching = !loading && !faded && gameplay;  // игрок видит мир своей камерой: кат-сцены нет
    if (!watching) spawn_watch_from = -1;
    else if (spawn_watch_from < 0) spawn_watch_from = ctx.now;
    const Vector3 here = position(ctx.mover);
    const float away = std::hypot(here.x - SPAWN_POINT.x, here.y - SPAWN_POINT.y);
    const bool there = away < SPAWN_NEAR && std::fabs(here.z - SPAWN_POINT.z) < 20.f;
    const std::string stage = std::string(loading ? "loading " : "") + (faded ? "faded " : "") + (gameplay ? "gameplay-cam" : "other-cam");
    if (spawn_start < 0) {
        spawn_start = ctx.now;
        mp_log(format("[LeoniX] spawn: first tick at %.0f %.0f %.0f, %s", here.x, here.y, here.z, stage.c_str()));
        welcome_show();
        welcome_cover(true);
        spawn_covered = true;
        spawn_cover_from = ctx.now;
        spawn_placed_at = ctx.now - SPAWN_COVER_MIN;
    } else if (stage != spawn_stage) {
        mp_log(format("[LeoniX] spawn: %.1f s, now %s, player %.0f m from the airport", ctx.now - spawn_start, stage.c_str(), away));
    }
    spawn_stage = stage;
    const auto finish = [&](const char* how) {
        if (spawn_froze) ENTITY::FREEZE_ENTITY_POSITION(ctx.mover, spawn_was_frozen);
        spawn_froze = false;
        welcome_cover(false);
        spawn_done = true;
        SetEnvironmentVariableW(L"LEONIX_SPAWN_DONE", L"1");
        mp_log(format("[LeoniX] spawn: game start, %s after %d tries, %.1f s (at %.1f %.1f %.1f)", how, spawn_tries, ctx.now - spawn_start,
                      here.x, here.y, here.z));
        if (std::string(how) != "in place") entry_log("Could not move you to the airport", ENTRY_WARN);
        skins_begin();
    };
    const auto place = [&] {
        STREAMING::REQUEST_COLLISION_AT_COORD(SPAWN_POINT);
        if (!spawn_froze) {
            spawn_was_frozen = ENTITY::_IS_ENTITY_FROZEN(ctx.mover) != FALSE;
            ENTITY::FREEZE_ENTITY_POSITION(ctx.mover, TRUE);  // не провалиться, пока земля не загрузилась
            spawn_froze = true;
        }
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ctx.mover, SPAWN_POINT, FALSE, FALSE, FALSE, 0.f);
        jump_last = position(ctx.mover);  // скачок от нашего переноса — не от игры
    };
    const bool game_frozen = !spawn_froze && ENTITY::_IS_ENTITY_FROZEN(ctx.mover) != FALSE;
    // После кат-сцены вступительный скрипт игры замораживает игрока: при входе снимаем сразу (а не через 8 с).
    if (watching && there && game_frozen) {
        ENTITY::FREEZE_ENTITY_POSITION(ctx.mover, FALSE);
        mp_log("[LeoniX] spawn: the game froze the player after its cutscene: unfrozen");
    }
    // Под чёрным экраном (с первого тика): загрузку и вступительную кат-сцену игры не видно. Команд, чтобы пропустить
    // кат-сцену, в игре нет; ждём, пока она сама закончится и игра вернёт игрока на место из сохранения, и переносим.
    // Экран открывается, когда игрок смотрит своей камерой, стоит у точки, земля загружена и никто его не держит (или
    // через SPAWN_COVER_MAX).
    if (spawn_covered) {
        const bool settled = watching && ctx.now - spawn_watch_from >= SPAWN_SETTLE;
        if (!there && settled && ctx.now >= spawn_try_at) {
            if (spawn_tries >= SPAWN_TRIES) return finish("gave up");
            spawn_try_at = ctx.now + 1;
            ++spawn_tries;
            mp_log(format("[LeoniX] spawn: try %d under cover during %s, the player is %.0f m away", spawn_tries, stage.c_str(), away));
            place();
            spawn_cover_from = std::max(spawn_cover_from, ctx.now - SPAWN_COVER_MAX + 3.0);  // после переноса дать земле загрузиться
            spawn_placed_at = ctx.now;
        }
        const bool ground = ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(ctx.mover) != FALSE;
        if (there && spawn_froze && (ground || ctx.now - spawn_placed_at > 3.0)) {
            ENTITY::FREEZE_ENTITY_POSITION(ctx.mover, FALSE);
            spawn_froze = false;
        }
        const double age = ctx.now - spawn_cover_from;
        const bool ready_to_open = watching && ctx.now - spawn_watch_from >= 0.3 && there && ground && !spawn_froze &&
                                   !ENTITY::_IS_ENTITY_FROZEN(ctx.mover) && ctx.now - spawn_placed_at >= SPAWN_COVER_MIN;
        if (ready_to_open || age >= SPAWN_COVER_MAX) {
            if (spawn_froze) ENTITY::FREEZE_ENTITY_POSITION(ctx.mover, FALSE);
            spawn_froze = false;
            spawn_covered = false;
            welcome_cover(false);
            skins_begin();
            if (!ground) entry_log("Spawned, the world is still loading", ENTRY_WARN);
            mp_log(format("[LeoniX] spawn: screen open after %.1f s (%s), %s", ctx.now - spawn_start,
                          ready_to_open ? "the player is in place" : "cover time is up", ground ? "ground loaded" : "ground still not loaded"));
        }
        return;
    }
    if (!there && watching) {
        // Игрок видит старое место (игра вернула его уже при открытом экране): сразу закрыть экран и перенести.
        if (spawn_tries >= SPAWN_TRIES) return finish("gave up");
        ++spawn_tries;
        mp_log(format("[LeoniX] spawn: the player is at %.0f %.0f %.0f (%.0f m away) and sees it, try %d under cover", here.x,
                      here.y, here.z, away, spawn_tries));
        welcome_cover(true);
        spawn_covered = true;
        spawn_cover_from = ctx.now - SPAWN_COVER_MAX + 8.0;
        spawn_held_from = -1;
        place();
        spawn_placed_at = ctx.now;
        return;
    }
    if (!there && ctx.now >= spawn_try_at) {
        // Загрузка или кат-сцена при открытом экране: переносим раз в секунду.
        if (spawn_tries >= SPAWN_TRIES) return finish("gave up");
        spawn_try_at = ctx.now + 1;
        ++spawn_tries;
        if (spawn_tries == 1 || spawn_tries % 10 == 0)
            mp_log(format("[LeoniX] spawn: try %d during %s, the player is %.0f m away", spawn_tries, stage.c_str(), away));
        place();
    }
    if (there && spawn_froze && ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(ctx.mover)) {
        ENTITY::FREEZE_ENTITY_POSITION(ctx.mover, spawn_was_frozen);
        spawn_froze = false;
    }
    // Удача — SPAWN_HOLD секунд у точки, когда игрок уже смотрит своей камерой.
    if (there && watching && !ENTITY::_IS_ENTITY_FROZEN(ctx.mover)) {
        if (spawn_held_from < 0) spawn_held_from = ctx.now;
        if (ctx.now - spawn_held_from >= SPAWN_HOLD) return finish("in place");
    } else {
        spawn_held_from = -1;
    }
    if (ctx.now - spawn_start > SPAWN_GIVE_UP) finish("timed out");
}


float heading_of(float dx, float dy) { return std::atan2(-dx, dy) * 57.29578f; }
float wrap_degrees(float angle) { return std::fmod(std::fmod(angle + 180.f, 360.f) + 360.f, 360.f) - 180.f; }
uint64_t model_of(Entity entity) { return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, entity); }
Vector3 to_vec(const float* v) { return vec(v[0], v[1], v[2]); }

void erase(Entity& entity)
{
    if (exists(entity) && entity != ctx.ped && entity != ctx.vehicle) {
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(entity, TRUE, TRUE);
        Entity cell = entity;
        ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&cell));
    }
    entity = {};
}
void remove_ped(Ghost& ghost)
{
    erase(ghost.ped);
    ghost.ped_model = 0;
    ghost.walking = false;
    ghost.applied = {};
    ghost.ped_life = Life::Empty;
    ghost.hit_ready = false;  // новой копии заново дать запас здоровья (иначе после возрождения друга в неё не попасть)
}
void reset_car_motion(Ghost& ghost)
{
    ghost.drive = {};
    ghost.yaw_set = false;
    ghost.moved_at = 0;
    ghost.stall = {};
    ghost.wheel_motion = {};
    ghost.wheels_turning = false;
    ghost.commanded = 0;
    ghost.beyond = false;
}
void remove_car(Ghost& ghost)
{
    if (ghost.car_adopted) ghost.car = {};  // это была наша машина: оставляем её в мире
    else erase(ghost.car);
    ghost.car_model = 0;
    ghost.car_life = Life::Empty;
    ghost.car_adopted = false;
    ghost.car_id = 0;
    ghost.car_epoch = 0;
    ghost.damage_applied = {};
    reset_car_motion(ghost);
}
void remove_blip(Ghost& ghost)
{
    if (ghost.blip && HUD::DOES_BLIP_EXIST(ghost.blip)) {
        // Как в npc_markers: REMOVE_BLIP читает 32-битный номер по указателю.
        alignas(16) uint64_t cell[2] = {static_cast<uint32_t>(ghost.blip), 0};
        HUD::REMOVE_BLIP(reinterpret_cast<Any>(cell));
    }
    ghost.blip = 0;
}
void update_blip(Ghost& ghost)
{
    const auto& state = ghost.last.state;
    if (!show_blips || !ghost.has || !(state.flags & coop::FLAG_READY) || ctx.now - ghost.last.time > 10) return remove_blip(ghost);
    if (ctx.now < ghost.blip_at) return;
    ghost.blip_at = ctx.now + 0.1;
    const bool driving = (state.flags & coop::FLAG_VEHICLE) && state.car_model;
    const bool buffered = ghost.buffer.size() > 0;
    const float* at = driving ? (buffered ? ghost.pose.car_pos : state.car_pos) : (buffered ? ghost.pose.pos : state.pos);
    const Vector3 point = to_vec(at);
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || std::abs(point.x) > 100000 || std::abs(point.y) > 100000) return;
    if (ghost.blip && !HUD::DOES_BLIP_EXIST(ghost.blip)) ghost.blip = 0;  // игра убрала метку (загрузка, смерть)
    if (!ghost.blip) {
        const int handle = MAP::BLIP_ADD_FOR_COORDS(hash_name("blip_style_friendly"), point);
        if (!handle || handle == -1 || !HUD::DOES_BLIP_EXIST(handle)) {
            ghost.blip_at = ctx.now + 2;
            return;
        }
        ghost.blip = handle;
        ghost.blip_point = point;
        HUD::SET_BLIP_SPRITE(handle, hash_name("blip_npc"), FALSE);
        MAP::BLIP_ADD_MODIFIER(handle, PLAYER_TINTS[ghost.tint].blip);
        MAP::BLIP_ADD_MODIFIER(handle, BLIP_BIG);
        return;
    }
    if (distance(point, ghost.blip_point) > 0.5f && HUD::SET_BLIP_COORDS(ghost.blip, point)) ghost.blip_point = point;
}
void remove_entities(Ghost& ghost)
{
    remove_ped(ghost);
    remove_car(ghost);
}
void read_place(Vehicle car, float pos[3], float rot[3])
{
    const auto at = position(car);
    const auto turn = game_rotation(car);
    pos[0] = at.x, pos[1] = at.y, pos[2] = at.z;
    rot[0] = turn.x, rot[1] = turn.y, rot[2] = turn.z;
}
// Друг больше не едет в машине (вышел, пересел, ушёл из сессии): её копия остаётся стоять как машина реестра.
void park_ghost_car(Ghost& ghost)
{
    if (!exists(ghost.car) || !ghost.car_id) return remove_car(ghost);
    auto& item = parked[ghost.car_id];
    if (exists(item.car) && item.car != ghost.car) erase(item.car);
    item.car = ghost.car;
    item.model = ghost.car_model;
    item.epoch = ghost.car_epoch;
    item.mine = false;
    item.seen = ctx.now;
    read_place(ghost.car, item.pos, item.rot);
    ENTITY::SET_ENTITY_VELOCITY(ghost.car, vec(0, 0, 0));
    ghost.car = {};  // не удаляем: копия теперь у реестра
    ghost.car_adopted = false;
    remove_car(ghost);
}
// Мы сели в другую машину: прошлая наша остаётся нашей в реестре, пока сервер не отдаст её другому.
void park_mine()
{
    if (exists(my_last_car) && my_car_id) {
        auto& item = parked[my_car_id];
        if (exists(item.car) && item.car != my_last_car) erase(item.car);
        item.car = my_last_car;
        item.model = model_of(my_last_car);
        item.epoch = my_car_epoch;
        item.mine = true;
        item.sent_at = -10;
    }
    my_last_car = {};
    my_car_id = 0;
}
// Стоящая машина становится чужой копией (сервер отдал её другому) или нашей (отдал нам).
void make_copy(Parked& item, bool copy)
{
    item.mine = !copy;
    if (!exists(item.car)) return;
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(item.car, TRUE, TRUE);
    ENTITY::SET_ENTITY_INVINCIBLE(item.car, copy ? TRUE : FALSE);
}
// keep_entries — F8 и смерть: копии убираем (создадутся снова), но помним, какие машины чьи.
void clear_parked(bool keep_entries)
{
    for (auto& item : parked) {
        if (!item.second.mine) erase(item.second.car);  // наши настоящие машины остаются в мире
        item.second.spawning = false;
        item.second.dirty = true;
    }
    if (!keep_entries) parked.clear();
}
void clear_ghosts()
{
    for (auto& item : ghosts) {
        remove_entities(item.second);
        remove_blip(item.second);
    }
    ghosts.clear();
    clear_parked(false);
    claims = {};
    coop_crowd_clear();
    crowd_source = crowd_followers = 0;
}

std::string status_text()
{
    const auto status = link.status();
    switch (status.state) {
    case coop::State::Off: return tr("Not connected");
    case coop::State::Connecting: return tr("Connecting…");
    case coop::State::Online:
        if (!status.server_alive) return tr("No connection to the server…");
        if (status.session == coop::PUBLIC_SESSION)
            return format("Server game, players: %d, ping %d ms", static_cast<int>(status.members.size()), status.rtt);
        return format("Session %06u, players: %d, ping %d ms", status.session, static_cast<int>(status.members.size()), status.rtt);
    case coop::State::Failed: break;
    }
    switch (status.error) {
    case coop::ERR_TAKEN: return tr("Session number is taken");
    case coop::ERR_WRONG: return tr("Wrong number or password");
    case coop::ERR_FULL: return tr("Session is full");
    case coop::ERR_SERVER_FULL: return tr("Server is full: all slots are taken");
    case coop::ERR_NICK: return tr("Choose your own nickname to join this server");
    case coop::ERR_NICK_TAKEN: return tr("This nickname is already taken on the server");
    case coop::ERR_RATE: return tr("Too many attempts, wait a minute");
    case coop::ERR_GONE: return tr("Session closed");
    case coop::ERR_ADDRESS: return tr("Server not found, check the address");
    case coop::ERR_SOCKET: return tr("Windows network error");
    case coop::ERR_TIMEOUT: return tr("Server is not responding");
    case coop::ERR_CRYPTO: return tr("Encryption error");
    case coop::ERR_LOST: return tr("Connection to the server lost");
    case coop::ERR_NONE: break;
    }
    return tr("Connection error");
}

// Журнал входа на заставке: как идёт подключение к серверу совместной игры (по-английски, как лог SA-MP).
const char* error_text(coop::Error error)
{
    switch (error) {
    case coop::ERR_TAKEN: return "the session number is taken";
    case coop::ERR_WRONG: return "wrong session number or password";
    case coop::ERR_FULL: return "the session is full";
    case coop::ERR_SERVER_FULL: return "the server is full";
    case coop::ERR_NICK: return "choose your own nickname";
    case coop::ERR_NICK_TAKEN: return "this nickname is already taken";
    case coop::ERR_RATE: return "too many attempts, wait a minute";
    case coop::ERR_GONE: return "the session was closed";
    case coop::ERR_ADDRESS: return "server not found";
    case coop::ERR_SOCKET: return "Windows network error";
    case coop::ERR_TIMEOUT: return "the server does not answer";
    case coop::ERR_CRYPTO: return "encryption error";
    case coop::ERR_LOST: return "lost the connection";
    case coop::ERR_NONE: break;
    }
    return "unknown error";
}
void log_connection(const coop::Status& status)
{
    static coop::State state = coop::State::Off;
    static bool alive = true;
    if (status.state == state && (status.state != coop::State::Online || status.server_alive == alive)) return;
    const auto was = state;
    state = status.state;
    switch (status.state) {
    case coop::State::Connecting: entry_log(format("Connecting to %s", server_address.c_str()), ENTRY_PENDING); break;
    case coop::State::Online:
        if (was != coop::State::Online) {
            entry_log(format("Connected to %s", server_address.c_str()), ENTRY_GOOD);
        } else {
            entry_log(status.server_alive ? "The server answers again" : "No answer from the server, waiting",
                      status.server_alive ? ENTRY_GOOD : ENTRY_WARN);
        }
        alive = status.server_alive;
        break;
    case coop::State::Failed: entry_log(std::string("Connection failed: ") + error_text(status.error), ENTRY_BAD); break;
    case coop::State::Off: if (was == coop::State::Online) entry_log("Disconnected", ENTRY_WARN); break;
    }
}

uint32_t random_session()
{
    std::random_device device;
    return coop::PUBLIC_SESSION + 1 + device() % 899999u;  // номер общей игры сервера закрытой сессии не достаётся
}
bool ready_to_connect()
{
    std::string host;
    uint16_t port = 0;
    if (!coop::parse_server(server_address, &host, &port)) { notice("Set the server address first"); return false; }
    if (password.size() < 4) { notice("Set a session password: at least 4 characters"); return false; }
    if (nickname.empty()) nickname = "Player";
    return true;
}
void connect(bool create, uint32_t session, bool quiet = false)
{
    clear_ghosts();
    coop::reset_tuning();  // настройки синхронизации — свои у каждого сервера
    quality = {};
    diag = {};
    sent_at = -1;
    events_out = coop::EventOut(std::random_device{}() | 1u);
    damage_sent = {};
    damage_sent_at = -10;
    world_sent_at = world_got_at = -100;
    world_members = 0;
    world_from = 0;
    world_pending = false;
    acks_due.clear();
    creating = create;
    session_id = session;
    if (stay_public != (session == coop::PUBLIC_SESSION)) {
        stay_public = session == coop::PUBLIC_SESSION;  // закрытая сессия — сами в общую игру не возвращаемся
        remember("coop_stay", stay_public);
    }
    if (!link.start(server_address, create, session, password, nickname)) {  // сервер не держит игроков без ника
        if (!quiet) notice(status_text());
        return;
    }
    if (session == coop::PUBLIC_SESSION) {
        logLine(quiet ? "[LeoniX] co-op: rejoining the server-wide game" : "[LeoniX] co-op: joining the server-wide game");
        return;
    }
    notice(create ? format("Session %06u is being created. Give your friend the number and password.", session) : format("Joining session %06u…", session));
}
void leave()
{
    link.stop();
    clear_ghosts();
    creating = false;
    session_id = 0;
}

std::string toggle_value(bool state);
void track_driving();
coop::PlayerState local_state()
{
    track_driving();  // номер машины в пакете — той, за рулём которой мы сейчас, а не прошлой
    coop::PlayerState state;
    state.nick = nickname;
    state.flags = coop::FLAG_READY;
    state.ped_model = model_of(ctx.ped);
    const auto point = position(ctx.ped);
    state.pos[0] = point.x, state.pos[1] = point.y, state.pos[2] = point.z;
    state.heading = game_heading(ctx.ped);
    state.speed = ENTITY::GET_ENTITY_SPEED(ctx.ped);
    if (exists(ctx.vehicle)) {
        state.flags |= coop::FLAG_VEHICLE;
        state.car_model = model_of(ctx.vehicle);
        const auto car = position(ctx.vehicle);
        const auto rotation = game_rotation(ctx.vehicle);
        state.car_pos[0] = car.x, state.car_pos[1] = car.y, state.car_pos[2] = car.z;
        state.car_rot[0] = rotation.x, state.car_rot[1] = rotation.y, state.car_rot[2] = rotation.z;
        // Скорость машины по смещению между отправками: у сборки нет GET_ENTITY_VELOCITY.
        const double elapsed = motion_clock() - car_seen_at;
        if (car_seen == ctx.vehicle && elapsed > 0.02 && elapsed < 0.5) {
            const float measured[3] = {car.x - car_last.x, car.y - car_last.y, car.z - car_last.z};
            // Без усреднения с прошлым: часы точные, а запаздывающая скорость выгибает путь копии у друга.
            for (int i = 0; i < 3; ++i) car_velocity[i] = measured[i] / static_cast<float>(elapsed);
        } else {
            car_velocity[0] = car_velocity[1] = car_velocity[2] = 0;
        }
        car_seen = ctx.vehicle;
        car_last = car;
        car_seen_at = motion_clock();
        for (int i = 0; i < 3; ++i) state.car_vel[i] = std::clamp(car_velocity[i], -250.f, 250.f);
        if (VEHICLE::GET_PED_IN_VEHICLE_SEAT(ctx.vehicle, -1) == ctx.ped) {
            state.flags |= coop::FLAG_DRIVER;
            state.seat = -1;
            state.car_id = my_car_id;
            state.car_epoch = my_car_epoch;
        } else state.seat = 0;
    } else car_seen = {};
    return state;
}

// Событие друга дошло (ровно один раз и по порядку).
void handle_event(int member, Ghost& ghost, const coop::Event& event)
{
    ++diag.events_in;
    const auto who = ghost.nick.empty() ? format("Player %d", member) : ghost.nick;
    float place[3]{};
    uint32_t car_id = 0;
    int8_t seat = -1;
    switch (event.type) {
    case coop::EV_CHAT: {
        const auto text = coop::clean_text(event.payload, coop::CHAT_MAX);
        if (text.empty()) return;
        showNotification((who + ": " + text).c_str());  // текст игрока не переводится
        logLine(("[LeoniX] chat " + who + ": " + text).c_str());
        return;
    }
    case coop::EV_DIED:
        if (!coop::read_place(event.payload, place)) return;
        ghost.life.force(true, ctx.now);
        ghost.body.flags |= coop::BODY_DEAD;
        mp_log(format("[LeoniX] mp life: member %d died at %.0f %.0f", member, place[0], place[1]));
        return;
    case coop::EV_RESPAWNED:
        if (!coop::read_place(event.payload, place)) return;
        ghost.life.force(false, ctx.now);
        ghost.body.flags = static_cast<uint16_t>(ghost.body.flags & ~coop::BODY_DEAD);
        ghost.buffer.reset();  // возрождение — новое место: не тянуть копию от места смерти
        mp_log(format("[LeoniX] mp life: member %d respawned at %.0f %.0f", member, place[0], place[1]));
        return;
    case coop::EV_WRECKED:
        if (!coop::read_car(event.payload, &car_id, &seat)) return;
        ++diag.wrecks;
        mp_log(format("[LeoniX] mp life: member %d car %x wrecked", member, car_id));
        for (auto& item : ghosts)
            if (item.second.car_id == car_id && exists(item.second.car)) coop_damage_explode(item.second.car, item.second.damage_applied);
        if (ghost.has_damage && ghost.damage.car_id == car_id) ghost.damage.wrecked = true;
        return;
    case coop::EV_HIT: {
        int target = 0, amount = 0;
        uint32_t weapon = 0;
        if (!coop::read_hit(event.payload, &target, &amount, &weapon) || target != link.status().member) return;
        if (!pvp || me_dead || !exists(ctx.ped) || ENTITY::IS_ENTITY_DEAD(ctx.ped)) return;
        const int health = ENTITY::GET_ENTITY_HEALTH(ctx.ped);
        ENTITY::SET_ENTITY_HEALTH(ctx.ped, std::max(0, health - amount), exists(ghost.ped) ? ghost.ped : Entity{}, FALSE, FALSE);
        ++diag.hits_in;
        mp_log(format("[LeoniX] mp hit: member %d hit us for %d (weapon %x), health %d -> %d", member, amount, weapon, health,
                      ENTITY::GET_ENTITY_HEALTH(ctx.ped)));
        last_hitter = member, last_hit_weapon = weapon, last_hit_at = ctx.now;
        return;
    }
    case coop::EV_KILL: {
        int killer = 0;
        uint32_t weapon = 0;
        if (!coop::read_kill(event.payload, &killer, &weapon)) return;
        const int me = link.status().member;
        std::string killer_nick;
        if (killer && killer == me) killer_nick = nickname.empty() ? "Player" : nickname;
        else if (killer) {
            const auto found = ghosts.find(killer);
            killer_nick = found != ghosts.end() && !found->second.nick.empty() ? found->second.nick : format("Player %d", killer);
        }
        if (killer && killer == me) deathscreen_scored(who);
        // Список ведёт сервер чата (и хранит его): строка придёт оттуда. Без чата — показываем сами.
        if (!lobby_online()) killfeed_add(killer_nick, who, weapon, killer && killer == me, false);
        mp_log(format("[LeoniX] mp kill: member %d killed member %d (weapon %x)", killer, member, weapon));
        return;
    }
    case coop::EV_ENTER:
    case coop::EV_EXIT:
        if (!coop::read_car(event.payload, &car_id, &seat)) return;
        mp_log(format("[LeoniX] mpv: member %d %s car %x seat %d", member, event.type == coop::EV_ENTER ? "entered" : "left",
                       car_id, seat));
        return;
    default:
        return;  // вид события из более новой версии мода
    }
}

void receive(const coop::Message& message)
{
    if (message.data.empty()) return;
    auto& ghost = ghosts[message.member];
    if (message.data[0] == coop::KIND_STATE || message.data[0] == coop::KIND_COMPACT) {
        coop::PlayerState state;
        if (!coop::decode_state(message.data, &state, ghost.has ? &ghost.last.state : nullptr)) {
            // Сжатый кадр до первого ключевого: не ошибка, ключевой придёт в течение секунды.
            if (ghost.has || message.data[0] != coop::KIND_COMPACT) ++diag.drops;
            return;
        }
        ++diag.frames_in;
        // Старая версия мода не шлёт время отправки: берём время прихода, буфер всё равно сгладит.
        const uint32_t sent = state.timed ? state.sent_ms : static_cast<uint32_t>(motion_clock() * 1000);
        // Телепорт (меню, возрождение далеко): не ведём копию плавно через полкарты, а начинаем буфер заново.
        if (ghost.has) {
            const bool was_car = ghost.last.state.flags & coop::FLAG_VEHICLE, is_car = state.flags & coop::FLAG_VEHICLE;
            const float* from = was_car ? ghost.last.state.car_pos : ghost.last.state.pos;
            const float* to = is_car ? state.car_pos : state.pos;
            const double seconds = state.timed && ghost.last.state.timed
                ? static_cast<int32_t>(state.sent_ms - ghost.last.state.sent_ms) / 1000.0 : ctx.now - ghost.last.time;
            if (coop::is_teleport(from, to, seconds)) {
                ghost.buffer.reset();
                ++diag.teleports;
            }
        }
        // Время прихода — точное, из сетевого потока, а не начало нашего кадра: при низком FPS иначе разброс до длины кадра.
        const double waited = message.arrived > 0 ? std::clamp(coop::steady_seconds() - message.arrived, 0.0, 0.25) : 0.0;
        if (!ghost.buffer.push(state, sent, motion_clock() - waited)) { ++diag.drops; return; }  // дубль или опоздавший кадр
        ghost.car_refused = state.car_id && !claims.accept(state.car_id, state.car_epoch, message.member);
        if (ghost.car_refused && !ghost.last.state.car_id) ++diag.refused_claims;
        ghost.previous = ghost.last;
        ghost.has_previous = ghost.has;
        ghost.last = {std::move(state), ctx.now};
        ghost.has = true;
        ghost.nick = ghost.last.state.nick.empty() ? format("Player %d", message.member) : ghost.last.state.nick;
    } else if (message.data[0] == coop::KIND_BODY) {
        if (coop::decode_body(message.data, &ghost.body)) {
            ghost.has_body = true;
            bool corrected = false;
            const bool dead = ghost.life.update(ghost.body.flags & coop::BODY_DEAD, ctx.now, &corrected);
            if (corrected) ++diag.life_fixes;
            ghost.body.flags = static_cast<uint16_t>(dead ? ghost.body.flags | coop::BODY_DEAD : ghost.body.flags & ~coop::BODY_DEAD);
        } else ++diag.drops;
    } else if (message.data[0] == coop::KIND_LOOK) {
        if (coop::decode_look(message.data, &ghost.look)) {
            ghost.has_look = true;
            ++diag.events_in;
        } else ++diag.drops;
    } else if (message.data[0] == coop::KIND_EVENT) {
        uint32_t stream = 0, first = 0;
        coop::Event event;
        if (!coop::decode_event(message.data, &stream, &first, &event)) { ++diag.drops; return; }
        std::vector<coop::Event> ready;
        const uint64_t duplicates = ghost.events.duplicates;
        if (ghost.events.accept(stream, first, event, ctx.now, &ready)) {
            auto& ack = acks_due[message.member];
            if (ack.first != stream) ack = {stream, {}};
            ack.second.push_back(event.seq);
        }
        diag.event_duplicates += ghost.events.duplicates - duplicates;
        for (const auto& item : ready) handle_event(message.member, ghost, item);
    } else if (message.data[0] == coop::KIND_PARKED) {
        coop::ParkedCar car;
        if (!coop::decode_parked(message.data, &car)) { ++diag.drops; return; }
        // Только от владельца по реестру и не о машине, которую ведёт кто-то или мы сами.
        if (claims.owner(car.id) != message.member || car.id == my_car_id || (ghost.car_id == car.id && exists(ghost.car))) return;
        if (!parked.count(car.id) && parked.size() >= 64) return;
        auto& item = parked[car.id];
        if (item.mine) return;
        if (item.model && item.model != car.model) erase(item.car);
        item.model = car.model;
        item.epoch = car.epoch;
        std::copy(car.pos, car.pos + 3, item.pos);
        std::copy(car.rot, car.rot + 3, item.rot);
        item.seen = ctx.now;
        item.dirty = true;
        ++diag.parked_in;
    } else if (message.data[0] == coop::KIND_CROWD) {
        uint16_t seq = 0;
        std::vector<coop::CrowdItem> items;
        if (!coop::decode_crowd(message.data, &seq, &items)) { ++diag.drops; return; }
        // Только от нашего источника: от другого (мы ушли к нему, а он ещё не знает) — не наш трафик.
        if (!sync_crowd || !coop_crowd_available() || message.member != crowd_source || crowd_source == link.status().member) return;
        coop_crowd_receive(message.member, items, ctx.now);
        ++diag.crowd_in;
    } else if (message.data[0] == coop::KIND_WORLD) {
        coop::WorldState world;
        if (!coop::decode_world(message.data, &world)) { ++diag.drops; return; }
        if (message.member != link.status().host) return;  // время и погоду ведёт только хост
        // Новый хост или долгая тишина — счёт пакетов начинается заново; иначе старый пакет не откатывает новый.
        if (world_from == message.member && ctx.now - world_got_at < 10 && !coop::world_newer(world, world_got)) return;
        world_got = world;
        world_from = message.member;
        world_got_at = ctx.now;
        world_pending = true;
        ++diag.world_in;
    } else if (message.data[0] == coop::KIND_DAMAGE) {
        coop::CarDamage damage;
        if (!coop::decode_damage(message.data, &damage)) { ++diag.drops; return; }
        // Принимаем только от того, кто сейчас владеет машиной, и только новее уже известного.
        if (claims.owner(damage.car_id) != message.member) return;
        if (ghost.has_damage && !coop::damage_newer(damage, ghost.damage)) return;
        ghost.damage = damage;
        ghost.has_damage = true;
        ++diag.damage_in;
    } else if (message.data[0] == coop::KIND_ACK) {
        int to = 0;
        uint32_t stream = 0;
        std::vector<uint32_t> seqs;
        if (!coop::decode_ack(message.data, &to, &stream, &seqs)) { ++diag.drops; return; }
        if (to == link.status().member)
            for (uint32_t seq : seqs) events_out.ack(message.member, stream, seq);
    } else if (message.data[0] == coop::KIND_PING) {
        if (coop::decode_ping(message.data, &ghost.rtt)) ghost.rtt_at = ctx.now;
        else ++diag.drops;
    } else if (message.data[0] == coop::KIND_CHAT) {
        uint32_t id = 0;
        std::string text;
        if (!coop::decode_chat(message.data, &id, &text) || !ghost.chats.insert(id).second) { ++diag.drops; return; }
        ++diag.events_in;
        if (ghost.chats.size() > 64) ghost.chats.erase(ghost.chats.begin());
        const auto who = ghost.nick.empty() ? format("Player %d", message.member) : ghost.nick;
        // Текст игрока не переводится: showNotification напрямую, без notice().
        showNotification((who + ": " + text).c_str());
        logLine(("[LeoniX] chat " + who + ": " + text).c_str());
    } else ++diag.drops;  // вид сообщения из более новой версии мода
}

void spawn(int member, bool car)
{
    auto found = ghosts.find(member);
    if (found == ghosts.end() || busy()) return;
    Ghost& ghost = found->second;
    if (ctx.now < ghost.retry_at) return;
    ghost.retry_at = ctx.now + 5;
    ++diag.tasks;
    (car ? ghost.car_life : ghost.ped_life) = Life::Pending;
    const uint64_t key = car ? ghost.last.state.car_model : ghost.last.state.ped_model;
    const Vector3 point = to_vec(car ? ghost.last.state.car_pos : ghost.last.state.pos);
    const float heading = car ? ghost.last.state.car_rot[2] : ghost.last.state.heading;
    post(car ? "Co-op: player's car" : "Co-op: player", [member, car, key, point, heading] {
        auto life = [member, car](Life value) {
            auto again = ghosts.find(member);
            if (again != ghosts.end()) (car ? again->second.car_life : again->second.ped_life) = value;
        };
        life(Life::Streaming);
        if (!model_load(key, car ? 1 : 2)) return life(Life::Pending);
        Entity created;
        const bool made = (car ? spawnVehicle(key, point, to_game_angle(heading), &created) : spawnPed(key, point, to_game_angle(heading), &created)) != FALSE;
        vh::invoke<void>(0xD742B065B5269106ull, key);
        if (!made || !exists(created)) return life(Life::Pending);
        auto again = ghosts.find(member);
        const bool wanted = again != ghosts.end() && link.status().state == coop::State::Online && !task_cancelled() &&
            (car ? again->second.last.state.car_model : again->second.last.state.ped_model) == key;
        if (!wanted) return erase(created);
        Ghost& target = again->second;
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(created, TRUE, TRUE);
        ENTITY::SET_ENTITY_INVINCIBLE(created, TRUE);
        ENTITY::SET_ENTITY_VISIBLE(created, TRUE);
        ENTITY::SET_ENTITY_COLLISION(created, TRUE, TRUE, FALSE);
        if (car) {
            remove_car(target);
            target.car = created;
            target.car_model = key;
            target.car_life = Life::Live;
            VEHICLE::SET_VEHICLE_ENGINE_ON(created, TRUE, TRUE, FALSE);
        } else {
            remove_ped(target);
            target.ped = created;
            target.applied = {};
            target.hit_ready = false;
            target.ped_model = key;
            target.ped_life = Life::Live;
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(created, TRUE);
        }
        target.retry_at = 0;
    });
}

bool riding = false;  // сидим у бота пассажиром (см. bot_ride)
// Меняются на ходу в preferences.ini (читаются раз в 2 с, см. live_settings).
// По замерам в игре: обе команды скорости (режим 3) и вращение корпуса силами игры (zero_angular=2) — рывков больше
// 30 см 2–4% кадров против 17–21% у адаптивного режима 0.
int car_wheel_mode = 3, car_forward_flag = 0, car_zero_angular = 2, car_yaw_lead = 0;
int car_bot_collision = 1, car_bot_exact = 0, car_bot_freeze = 0, car_wheel_radius_cm = 34;
int net_delay = 0, net_jitter = 0, net_loss = 0;  // плохой интернет тестового бота: мс, ±мс, % потерянных пакетов
double player_test_until = 0;  // проверка coop_player_test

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

// Apply a single velocity command in normal operation. Mode 3 is the old A/B baseline.
// No direct wheel native is known in the bundled SDK; the engine owns the actual animation.
coop::WheelDrivePlan apply_car_motion(Vehicle car, const float velocity[3], float yaw_degrees,
                                      bool grounded, bool force_forward = false)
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

void move_car(Ghost& ghost)
{
    // Копия не заморожена: ведём через car_drive, а способ задания скорости выбирает wheel_drive_plan.
    // Реальное вращение колёс остаётся за движком; наличие контакта не доказывает, что они крутятся.
    const auto& pose = ghost.pose;
    const Vector3 current = position(ghost.car);
    const float here[3] = {current.x, current.y, current.z};
    // Свой шаг времени, без обрезки до 0,1 с, как у ctx.dt.
    const float dt = std::clamp(static_cast<float>(ghost.moved_at > 0 ? motion_clock() - ghost.moved_at : ctx.dt), 0.001f, coop::DRIVE_STEP_MAX);
    ghost.moved_at = motion_clock();
    // Физику игра считает только рядом с игроком (опыт: на 90 м машина едет, на 180 м стоит как вкопанная).
    // Дальше ставим копию координатами каждый кадр.
    ghost.beyond = coop::car_beyond_physics(ghost.beyond, distance(to_vec(pose.car_pos), position(ctx.ped)));
    const bool stalled = !ghost.beyond && coop::car_stalled(ghost.stall, here, ghost.commanded,
                                                            VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(ghost.car) != FALSE, ctx.now, dt);
    if (ghost.beyond || stalled) {
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ghost.car, to_vec(pose.car_pos), FALSE, FALSE, FALSE, 0.f);
        orient_car(ghost.car, to_vec(pose.car_rot), true, false);
        const auto plan = apply_car_motion(ghost.car, pose.car_vel, pose.car_rot[2], false, true);
        ghost.wheel_motion.step(plan.speed, 0.f, dt, static_cast<float>(car_wheel_radius_cm) * .01f);
        wheel_note(plan, ghost.wheel_motion, false);
        ghost.wheels_turning = true;
        ghost.drive = {};
        ghost.yaw_set = false;
        ghost.error = 0;
        return;
    }
    const auto command = coop::car_drive(ghost.drive, pose.car_pos, pose.car_vel, here, ctx.now, dt);
    ghost.error = command.error;
    if (command.snap) ++diag.snaps;
    const float yaw_rate = ghost.yaw_set ? wrap_degrees(pose.car_rot[2] - ghost.last_yaw) / 57.29578f / dt : 0.f;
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
        ghost.wheel_motion.stop();
        ghost.wheels_turning = false;
        return;
    }
    const bool grounded = VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(ghost.car) != FALSE;
    // Поворот показывается на кадр позже места: можно довернуть вперёд на то, что машина повернёт за этот кадр.
    ghost.frame_avg += (dt - ghost.frame_avg) * 0.15f;
    Vector3 facing = to_vec(pose.car_rot);
    facing.z += yaw_rate * 57.29578f * ghost.frame_avg * static_cast<float>(car_yaw_lead) * .01f;
    orient_car(ghost.car, facing, command.place, grounded);
    if (car_zero_angular == 2) ENTITY::SET_ENTITY_ANGULAR_VELOCITY(ghost.car, vec(0, 0, yaw_rate));
    const auto plan = apply_car_motion(ghost.car, command.velocity, pose.car_rot[2], grounded);
    ghost.wheel_motion.step(plan.speed, yaw_rate, dt, static_cast<float>(car_wheel_radius_cm) * .01f);
    wheel_note(plan, ghost.wheel_motion, false);
    ghost.wheels_turning = !command.rest;
    VEHICLE::SET_VEHICLE_STEER_BIAS(ghost.car, ghost.wheel_motion.steer);
}

void move_ped(Ghost& ghost)
{
    const auto& state = ghost.pose;  // положение, поворот и скорость — из буфера, на момент показа
    const Vector3 target = to_vec(state.pos), current = position(ghost.ped);
    const float error = distance(current, target);
    ghost.error = error;
    auto place = [&](Vector3 point) {
        if (ghost.walking) TASK::CLEAR_PED_TASKS(ghost.ped, TRUE, FALSE);
        ghost.walking = false;
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ghost.ped, point, FALSE, FALSE, FALSE, 0.f);
        set_game_heading(ghost.ped, state.heading);
    };
    // Перенос — только если копия правда потерялась. Пороги растут со скоростью: на бегу копия, идущая задачей игры,
    // законно отстаёт на пару метров, и перенос её был бы рывком на ровном месте.
    // Скорость за последние секунды (спадает на 2 м/с за секунду): друг резко встал, а копия ещё догоняет с бега —
    // порог не должен упасть мгновенно.
    ghost.speed_hold = std::max(state.speed, ghost.speed_hold - 2.f * ctx.dt);
    const float behind = 2.5f + 0.5f * ghost.speed_hold, lost = 6.f + 0.8f * ghost.speed_hold;
    ghost.far_since = error > behind ? (ghost.far_since ? ghost.far_since : ctx.now) : 0;
    // Копия идёт и ноги работают — она догоняет сама (спринтом, см. ниже): ей втрое больше времени до переноса.
    const double patience = coop::tuned(coop::TUNE_WALK_STUCK) * (ghost.walking && ctx.now >= ghost.legs_off_until ? 3.0 : 1.0);
    const bool stuck = ghost.far_since && ctx.now - ghost.far_since > patience;
    if (!smooth || error > lost || stuck) {
        if (smooth) mp_log(format("[LeoniX] mp snap: ped copy %s, error %.2f m, speed %.1f", error > lost ? "lost" : "stuck", error, state.speed));
        place(target);
        ++diag.snaps;
        ghost.far_since = 0;
        return;
    }
    const bool moving = state.speed > 0.5f;
    if ((moving || (ghost.walking && error > 0.3f)) && ctx.now >= ghost.legs_off_until) {
        // Друг идёт — копия идёт задачей игры, с анимацией ног, всё время, пока он движется, и сама доходит до места,
        // где он остановился. Цель — впереди по ходу друга (копия не доходит до неё и не тормозит); отстала больше
        // чем на 0,6 м — цель тянет к месту друга. Задачу даём заново, только когда цель заметно сместилась, сменился
        // темп или прошла секунда: каждая новая задача начинает шаг заново. Скорость подгоняем темпом анимации
        // (0,8–1,3): отстала — шагает чуть быстрее, обогнала — чуть медленнее. Если игра копией не шагает (ноги
        // стоят и копия не движется 1,5 с), 5 с работаем переносом, потом пробуем снова. Сильно отстала — перенос выше.
        const float turn = state.heading / 57.29578f, fx = -std::sin(turn), fy = std::cos(turn);
        const float along = moving ? (target.x - current.x) * fx + (target.y - current.y) * fy : error;
        float dx = fx, dy = fy;
        if (error > 0.6f || !moving) dx = (target.x - current.x) / std::max(error, 0.01f), dy = (target.y - current.y) / std::max(error, 0.01f);
        const float reach = moving ? state.speed * coop::tuned(coop::TUNE_WALK_LEAD) + 1.5f : 0.f;
        const Vector3 goal = vec(target.x + dx * reach, target.y + dy * reach, target.z);
        // Темп игры: 1 — шаг, 2 — бег, 3 — спринт. Отстала больше чем на 0,8 м — на ступень быстрее, пока не догонит.
        float pace = moving ? (state.speed < 2.5f ? 1.f : state.speed < 5.5f ? 2.f : 3.f) : (error > 2.f ? 2.f : 1.f);
        if (moving && along > 0.8f && pace < 3.f) pace += 1.f;
        if (error > behind) pace = 3.f;  // сильно отстала — спринт, пока не догонит
        if (!ghost.walking || pace != ghost.walk_pace || distance(goal, ghost.walk_goal) > 1.f || ctx.now >= ghost.task_at) {
            TASK::TASK_GO_TO_COORD_ANY_MEANS(ghost.ped, goal, pace, Entity{}, FALSE, 0, 0.f);
            if (!ghost.walking) ghost.walk_since = ctx.now;
            ghost.walking = true;
            ghost.walk_goal = goal;
            ghost.walk_pace = pace;
            ++diag.walk_tasks;
            ghost.task_at = ctx.now + 1.0;
        }
        PED::SET_PED_MOVE_RATE_OVERRIDE(ghost.ped, moving ? std::clamp(1.f + 0.25f * along, 0.85f, 1.25f) : 1.f);
        const bool legs = TASK::IS_PED_WALKING(ghost.ped) || TASK::IS_PED_RUNNING(ghost.ped) || TASK::IS_PED_SPRINTING(ghost.ped) ||
            ENTITY::GET_ENTITY_SPEED(ghost.ped) > 0.3f;
        if (legs) ghost.walk_since = ctx.now;
        // Отставание на ходу (~0,8 с) — цена анимации: место копии ведёт игра. Подтягивать его установкой места
        // нельзя — шаги обрываются (проверено на боте: ноги 0%).
        if (ctx.now - ghost.walk_since <= 1.5) return;
        ghost.legs_off_until = ctx.now + 5;
        ++diag.legs_failed;
        mp_log(format("[LeoniX] mp walk: the game does not walk the copy (speed %.1f, error %.2f m), placing it for 5 s", state.speed, error));
    }
    if (ghost.walking) {
        TASK::CLEAR_PED_TASKS(ghost.ped, TRUE, FALSE);
        PED::SET_PED_MOVE_RATE_OVERRIDE(ghost.ped, 1.f);
        ghost.walking = false;
    }
    if (error > 0.15f) {
        const float blend = std::min(1.f, ctx.dt * coop::tuned(coop::TUNE_WALK_PULL));
        place(vec(current.x + (target.x - current.x) * blend, current.y + (target.y - current.y) * blend,
                  current.z + (target.z - current.z) * blend));
    } else set_game_heading(ghost.ped, state.heading);
}

// Метка над головой: ник цветом игрока с чёрной обводкой, под ними тонкая полоска здоровья.
// Говорит в микрофон — над ником пульсирует значок. Чем дальше игрок, тем метка меньше; за 150 м она бледнеет.
uint32_t with_alpha(uint32_t color, float alpha);
// Игрок за краем миникарты: как в GTA, на краю карты с его стороны горит точка его цвета. Игра такие
// метки просто не показывает, поэтому рисуем сами. Размеры — доли высоты экрана, сняты с миникарты игры пешком; карта
// повёрнута по камере и чуть наклонена, поэтому масштаб по горизонтали и вертикали разный.
constexpr float MAP_LEFT = .0213f, MAP_TOP = .6885f, MAP_WIDTH = .277f, MAP_HEIGHT = .154f;
constexpr float MAP_ME_X = .5f, MAP_ME_Y = .755f;                   // где на карте стрелка игрока, доли её размеров
constexpr float MAP_SCALE_X = .0044f, MAP_SCALE_Y = .0030f;         // долей высоты экрана на метр
// Видна ли миникарта, игра не говорит: такой команды нет. Поэтому смотрим на сам экран — в середине карты всегда стоит
// стрелка игрока: белая, в тёмном кружке. Нет её (карту скрыли, открыто меню, окно игры закрыто другим) — не рисуем.
// Кружок под стрелкой — около .0053 высоты экрана: точки ободка берём внутри него. Дальше начинается сама карта, а днём
// она светлая.
bool arrow_pixels()
{
    HWND window = nullptr;
    EnumWindows([](HWND found, LPARAM out) -> BOOL {
        DWORD process = 0;
        GetWindowThreadProcessId(found, &process);
        RECT area{};
        if (process != GetCurrentProcessId() || !IsWindowVisible(found) || !GetClientRect(found, &area) || area.right <= 400) return TRUE;
        *reinterpret_cast<HWND*>(out) = found;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&window));
    RECT area{};
    POINT corner{};
    if (!window || IsIconic(window) || !GetClientRect(window, &area) || !ClientToScreen(window, &corner)) return false;
    const float height = static_cast<float>(area.bottom);
    // Стрелка стоит не всегда в одной точке: карта сдвигает её (в машине, под крышей). Ищем в полосе вокруг обычного места.
    const int ring = std::max(3, static_cast<int>(height * .0048f + .5f)), core = std::max(2, static_cast<int>(height * .003f + .5f));
    const int side = static_cast<int>(height * .006f), up = static_cast<int>(height * .05f), down = static_cast<int>(height * .02f);
    const int margin = std::max(ring, core), wide = 2 * (side + margin) + 1, tall = up + down + 2 * margin + 1;
    const int left = corner.x + static_cast<int>((MAP_LEFT + MAP_WIDTH * MAP_ME_X) * height) - side - margin;
    const int top = corner.y + static_cast<int>((MAP_TOP + MAP_HEIGHT * MAP_ME_Y) * height) - up - margin;
    std::vector<uint32_t> pixels(static_cast<size_t>(wide) * static_cast<size_t>(tall));
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), wide, -tall, 1, 32, BI_RGB};
    const HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
    const HBITMAP bitmap = CreateCompatibleBitmap(screen, wide, tall);
    const HGDIOBJ old = SelectObject(memory, bitmap);
    const bool copied = BitBlt(memory, 0, 0, wide, tall, screen, left, top, SRCCOPY) != FALSE;
    SelectObject(memory, old);
    const bool read = copied && GetDIBits(memory, bitmap, 0, static_cast<UINT>(tall), pixels.data(), &info, DIB_RGB_COLORS) == tall;
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    if (!read) return false;
    const auto at = [&](int x, int y) { return pixels[static_cast<size_t>(y * wide + x)]; };
    const auto low = [](uint32_t c) { return std::min({c & 255u, c >> 8 & 255u, c >> 16 & 255u}); };
    const auto high = [](uint32_t c) { return std::max({c & 255u, c >> 8 & 255u, c >> 16 & 255u}); };
    int around_x[8], around_y[8];
    for (int i = 0; i < 8; ++i) {
        const float angle = static_cast<float>(i) * .785398f;
        around_x[i] = static_cast<int>(std::lround(std::cos(angle) * static_cast<float>(ring)));
        around_y[i] = static_cast<int>(std::lround(std::sin(angle) * static_cast<float>(ring)));
    }
    // Белое в середине и тёмный кружок вокруг.
    for (int cy = margin; cy < tall - margin; ++cy)
        for (int cx = margin; cx < wide - margin; ++cx) {
            if (low(at(cx, cy)) <= 180) continue;
            int dark = 0;
            for (int i = 0; i < 8; ++i) dark += high(at(cx + around_x[i], cy + around_y[i])) < 110;
            if (dark < 6) continue;
            int white = 0;
            for (int y = -core; y <= core; ++y)
                for (int x = -core; x <= core; ++x) white += low(at(cx + x, cy + y)) > 180;
            if (white >= 8) return true;
        }
    return false;
}
// Игра считает экран в масштабе Windows (125 % и т. п.): на время проверки поток видит настоящие точки экрана.
bool arrow_on_screen()
{
    const auto before = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool found = arrow_pixels();
    if (before) SetThreadDpiAwarenessContext(before);
    return found;
}
bool minimap_shown()
{
    static bool shown = false;
    static double next = 0;
    if (entry_screen() || !ctx.ready || !exists(ctx.ped) || ENTITY::IS_ENTITY_DEAD(ctx.ped)) return false;
    if (ctx.now >= next) {
        next = ctx.now + 0.15;
        const bool was = shown;
        shown = arrow_on_screen();
        static int changes = 0;
        if (shown != was && changes < 40) ++changes, mp_log(format("[LeoniX] mp map: minimap %s", shown ? "on screen" : "hidden"));
    }
    return shown;
}
void draw_edge_marker(const Ghost& ghost)
{
    if (!ghost.blip || !minimap_shown()) return;
    int width = 0, height = 0;
    getOverlaySize(&width, &height);
    if (width <= 0 || height <= 0) return;
    const float aspect = static_cast<float>(height) / static_cast<float>(width);
    const Vector3 me = position(ctx.mover), rot = CAM::GET_GAMEPLAY_CAM_ROT(2);
    const float yaw = rot.z * game_angle_scale() / 57.29578f;
    const float east = ghost.blip_point.x - me.x, north = ghost.blip_point.y - me.y;
    const float right = east * std::cos(yaw) + north * std::sin(yaw), ahead = north * std::cos(yaw) - east * std::sin(yaw);
    const float dx = right * MAP_SCALE_X, dy = -ahead * MAP_SCALE_Y;  // от стрелки, в долях высоты
    const float to_left = MAP_WIDTH * MAP_ME_X, to_right = MAP_WIDTH - to_left;
    const float up = MAP_HEIGHT * MAP_ME_Y, down = MAP_HEIGHT - up;
    constexpr float EDGE = .006f;  // точка на самой кромке ещё видна — своя не нужна
    if (dx >= -to_left - EDGE && dx <= to_right + EDGE && dy >= -up - EDGE && dy <= down + EDGE) return;  // видна точка самой игры
    float reach = 1.f;
    if (dx > to_right) reach = std::min(reach, to_right / dx);
    if (dx < -to_left) reach = std::min(reach, -to_left / dx);
    if (dy > down) reach = std::min(reach, down / dy);
    if (dy < -up) reach = std::min(reach, -up / dy);
    const float at_x = MAP_LEFT + to_left + dx * reach, at_y = MAP_TOP + up + dy * reach;
    constexpr float DOT = .015f, RIM = .0022f;  // как крупная точка самой игры
    drawEllipse(at_x * aspect - (DOT + RIM) * aspect * .5f, at_y - (DOT + RIM) * .5f, (DOT + RIM) * aspect, DOT + RIM, 0, 0x000000E0, TRUE);
    drawEllipse(at_x * aspect - DOT * aspect * .5f, at_y - DOT * .5f, DOT * aspect, DOT, 0, PLAYER_TINTS[ghost.tint].rgba, TRUE);
}
uint32_t with_alpha(uint32_t color, float alpha)
{
    return (color & 0xFFFFFF00) | static_cast<uint32_t>(std::clamp(alpha, 0.f, 1.f) * static_cast<float>(color & 0xFF));
}
void draw_tag(const Ghost& ghost)
{
    if (!show_tags || !exists(ghost.ped)) return;
    Vector3 head = position(ghost.ped);
    const float away = distance(head, position(ctx.ped));
    if (away > 250.f) return;
    head.z += 1.15f;
    float x = -1, y = -1;
    if (!GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD(head, reinterpret_cast<Any>(&x), reinterpret_cast<Any>(&y))) return;
    if (!(x > 0.f && x < 1.f && y > 0.f && y < 1.f)) return;
    int width = 0, height = 0;
    getOverlaySize(&width, &height);
    if (width <= 0 || height <= 0) return;
    const float aspect = static_cast<float>(height) / static_cast<float>(width);
    const float near_k = std::clamp(1.f - (away - 8.f) / 120.f, 0.f, 1.f);
    const float size = 0.0165f + 0.0055f * near_k;  // высота ника
    const float fade = away < 150.f ? 1.f : std::clamp(1.f - (away - 150.f) / 100.f, 0.25f, 1.f);
    const std::string nick = ghost.nick.empty() ? tr("Player") : ghost.nick;
    const float px = 1.f / 1080.f, top = y - size * 1.75f;
    const uint32_t shade = with_alpha(0x000000E0, fade), color = with_alpha(PLAYER_TINTS[ghost.tint].rgba, fade);
    constexpr float OUTLINE[][2] = {{-1.5f, 0}, {1.5f, 0}, {0, -1.5f}, {0, 1.5f}};
    for (const auto& side : OUTLINE) drawTextBold(nick.c_str(), x + side[0] * px * aspect, top + side[1] * px, size, shade, 1);
    drawTextBold(nick.c_str(), x, top, size, color, 1);
    // Здоровье: тонкая полоска в чёрной рамке; цвет — по остатку.
    if (sync_body && ghost.has_body) {
        if (ghost.body.flags & coop::BODY_DEAD) {
            drawText(tr("died").c_str(), x, top + size * 1.1f, size * 0.7f, with_alpha(0xFF5040FF, fade), 1);
        } else {
            const float share = std::clamp(ghost.body.health / 100.f, 0.f, 1.f);
            const uint32_t health = share > 0.6f ? 0x6EDB6EFF : share > 0.3f ? 0xFFC83CFF : 0xF0463CFF;
            const float bar_w = 0.046f + 0.012f * near_k, bar_h = 0.0048f, bar_x = x - bar_w * 0.5f, bar_y = top + size * 1.25f;
            drawRect(bar_x - 1.5f * px * aspect, bar_y - 1.5f * px, bar_w + 3 * px * aspect, bar_h + 3 * px, shade);
            drawRect(bar_x, bar_y, bar_w, bar_h, with_alpha(0xFFFFFF30, fade));
            drawRect(bar_x, bar_y, bar_w * share, bar_h, with_alpha(health, fade));
        }
    }
    // Говорит в микрофон: кружок над ником с пульсирующим значком и расходящимся кольцом.
    if (lobby_voice_on() && voice_speaking(ghost.nick)) {
        const auto now = GetTickCount64();
        const float phase = static_cast<float>(now % 900) / 900.f;
        const float r = size * 0.95f, cy = top - r - 0.006f;
        const float ring = r * (1.f + 0.45f * phase);
        drawEllipse(x - ring * aspect, cy - ring, 2 * ring * aspect, 2 * ring, 2.f * px, with_alpha(0x70F070FF, (1.f - phase) * fade), FALSE);
        drawEllipse(x - r * aspect, cy - r, 2 * r * aspect, 2 * r, 0, with_alpha(0x0A0E18E0, fade), TRUE);
        drawEllipse(x - r * aspect, cy - r, 2 * r * aspect, 2 * r, 2.f * px, with_alpha(0x70F070FF, fade), FALSE);
        const float mic = r * 1.25f;
        draw_mic(x - mic * aspect * 0.5f, cy - mic * 0.5f, mic, aspect, with_alpha(0x70F070FF, fade * (0.75f + 0.25f * std::sin(phase * 6.2832f))));
    }
}

// Игра сама удалила живую копию (далеко от игрока, нехватка памяти): возвращаем её в ожидание, она создастся заново.
void check_vanished(int member, Ghost& ghost)
{
    if (ghost.ped_life == Life::Live && !exists(ghost.ped)) {
        mp_log(format("[LeoniX] mp: copy of member %d vanished, recreating", member));
        ghost.ped = {};
        ghost.ped_life = Life::Pending;
        ghost.applied = {};
        ghost.walking = false;
        ghost.retry_at = 0;
        ++diag.recreated;
    }
    if (ghost.car_life == Life::Live && !exists(ghost.car)) {
        mp_log(format("[LeoniX] mpv: car copy of member %d vanished, recreating", member));
        ghost.car = {};
        ghost.car_life = Life::Pending;
        ghost.car_adopted = false;
        reset_car_motion(ghost);
        ghost.retry_at = 0;
        ++diag.recreated;
    }
}
// Передача машины, сторона «мы сели в копию»: друг из неё вышел, а мы за рулём — копия становится нашей машиной.
// Мы сели за руль. Если это копия машины друга — забираем её номер с эпохой на единицу больше: друг у себя уступит.
// Если это наша прошлая машина — новая заявка на неё (эпоха +1). Иначе — новая машина с новым номером.
void claim_car(Vehicle car)
{
    const int me = link.status().member;
    registry_at = 0;  // заявку «за рулём» — серверу сразу
    // Машина из реестра (наша прошлая или копия брошенной чужой): берём её номер, эпоха на единицу больше.
    for (auto it = parked.begin(); it != parked.end(); ++it) {
        if (it->second.car != car || !exists(car)) continue;
        if (my_last_car != car) park_mine();
        mp_log(format("[LeoniX] mpv: we drive registry car %x (%s)", it->first, it->second.mine ? "ours" : "a copy"));
        if (!it->second.mine) ++diag.handovers;
        my_car_id = it->first;
        my_car_epoch = static_cast<uint16_t>(it->second.epoch + 1);
        ENTITY::SET_ENTITY_INVINCIBLE(car, FALSE);
        my_last_car = car;
        parked.erase(it);
        return;
    }
    if (my_last_car != car) park_mine();
    for (auto& item : ghosts) {
        Ghost& ghost = item.second;
        if (ghost.car != car || !exists(car)) continue;
        mp_log(format("[LeoniX] mpv: we drive the copy of member %d (car %x epoch %u): it is our car now", item.first,
                       ghost.car_id, ghost.car_epoch));
        my_car_id = ghost.car_id ? ghost.car_id : coop::make_car_id(me, ++car_counter);
        my_car_epoch = ghost.car_id ? static_cast<uint16_t>(ghost.car_epoch + 1) : 1;
        ENTITY::SET_ENTITY_INVINCIBLE(ghost.car, FALSE);
        my_last_car = ghost.car;
        ghost.car = {};
        ghost.car_model = 0;
        ghost.car_life = Life::Empty;
        ghost.car_adopted = false;
        ghost.car_id = 0;
        reset_car_motion(ghost);
        ++diag.handovers;
        return;
    }
    if (car == my_last_car && my_car_id) ++my_car_epoch;
    else {
        my_car_id = coop::make_car_id(me, ++car_counter);
        my_car_epoch = 1;
    }
    my_last_car = car;
}
// Раз в кадр, до копий друзей: заметить, что мы сели за руль (или вышли).
void track_driving()
{
    const bool driver = exists(ctx.vehicle) && VEHICLE::GET_PED_IN_VEHICLE_SEAT(ctx.vehicle, -1) == ctx.ped;
    if (driver && driving_car != ctx.vehicle) claim_car(ctx.vehicle);
    driving_car = driver ? ctx.vehicle : Vehicle{};
}
// Друг выиграл спор за машину, за рулём которой мы сидим: уступаем. Наша машина становится его копией,
// нас пересаживает на пассажирское место (или высаживает, если мест нет).
void yield_car(int member, Ghost& ghost)
{
    const auto& state = ghost.last.state;
    mp_log(format("[LeoniX] mpv: car %x: member %d wins (epoch %u, ours %u), we give way", state.car_id, member,
                   state.car_epoch, my_car_epoch));
    remove_car(ghost);
    const Vehicle car = my_last_car;
    bool seated = false;
    for (int seat = 0; seat < 3 && !seated; ++seat)
        if (VEHICLE::IS_VEHICLE_SEAT_FREE(car, seat)) {
            PED::SET_PED_INTO_VEHICLE(ctx.ped, car, seat);
            seated = true;
        }
    if (!seated) TASK::TASK_LEAVE_ANY_VEHICLE(ctx.ped, 0, 16);
    ghost.car = car;
    ghost.car_model = state.car_model;
    ghost.car_life = Life::Live;
    ghost.car_adopted = true;
    ghost.car_id = state.car_id;
    ghost.car_epoch = state.car_epoch;
    reset_car_motion(ghost);
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(car, TRUE, TRUE);
    ENTITY::SET_ENTITY_INVINCIBLE(car, TRUE);
    my_last_car = {};
    my_car_id = 0;
    driving_car = {};
    ++diag.handovers;
    notice(format("%s is driving this car", ghost.nick.c_str()));
}
// Передача машины, сторона «друг сел в нашу»: он за рулём той же модели там, где стоит наша последняя машина, —
// значит, это она. Вторую машину не создаём: наша становится его копией.
int bot_member();
Ped bot_ped();
bool give_my_car(int member, Ghost& ghost)
{
    if (member == bot_member()) return false;  // машина тестового бота — своя, нашу ему не отдаём
    const auto& state = ghost.last.state;
    if (!exists(my_last_car) || my_last_car == ctx.vehicle || model_of(my_last_car) != state.car_model) return false;
    // Новая версия мода называет машину номером; старая — нет, тогда узнаём её по модели и месту.
    if (state.car_id ? state.car_id != my_car_id : distance(position(my_last_car), to_vec(state.car_pos)) > 6.f) return false;
    for (const auto& other : ghosts) if (other.second.car == my_last_car) return false;
    mp_log(format("[LeoniX] mpv: hand-over: our car is now the copy of member %d", member));
    ghost.car = my_last_car;
    my_last_car = {};
    my_car_id = 0;
    ghost.car_id = state.car_id;
    ghost.car_epoch = state.car_epoch;
    ghost.car_model = state.car_model;
    ghost.car_life = Life::Live;
    ghost.car_adopted = true;
    reset_car_motion(ghost);
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(ghost.car, TRUE, TRUE);
    ENTITY::SET_ENTITY_INVINCIBLE(ghost.car, TRUE);
    ++diag.handovers;
    return true;
}

// Время и погода. Хост шлёт свои раз в 2 с и сразу, когда кто-то вошёл; остальные ставят их у себя.
// Хост ушёл — сервер назначает следующего, и мир дальше ведёт он: с его временем и погодой.
void sync_world_state(const coop::Status& status)
{
    if (!sync_world || !coop_world_available()) return;
    if (status.host == status.member) {
        world_pending = false;
        if (ctx.now - world_sent_at < 2 && status.members.size() <= world_members) return;
        auto world = coop_world_read();
        world.seq = static_cast<uint16_t>(world_sent.seq + 1);
        link.send(coop::encode_world(world));
        world_sent = world;
        world_sent_at = ctx.now;
        world_members = status.members.size();
        ++diag.world_out;
        return;
    }
    world_members = 0;
    if (!world_pending || world_from != status.host) return;
    world_pending = false;
    if (coop_world_apply(world_got)) ++diag.clock_sets;
}

// ---- реестр машин ----
void send_parked(uint32_t id, uint16_t epoch, Vehicle car, const float pos[3], const float rot[3], double& told_at, float told_pos[3])
{
    const float dx = pos[0] - told_pos[0], dy = pos[1] - told_pos[1], dz = pos[2] - told_pos[2];
    const bool moved = dx * dx + dy * dy + dz * dz > 0.09f;
    if (ctx.now - told_at < 1 && !(moved && ctx.now - told_at >= 0.2)) return;
    coop::ParkedCar packet;
    packet.id = id;
    packet.epoch = epoch;
    packet.model = model_of(car);
    std::copy(pos, pos + 3, packet.pos);
    std::copy(rot, rot + 3, packet.rot);
    if (!packet.model) return;
    link.send(coop::encode_parked(packet), true);
    told_at = ctx.now;
    std::copy(pos, pos + 3, told_pos);
    ++diag.parked_out;
}
void spawn_parked(uint32_t id)
{
    auto& item = parked[id];
    item.spawning = true;
    item.retry_at = ctx.now + 5;
    const uint64_t key = item.model;
    const Vector3 point = to_vec(item.pos);
    const float heading = item.rot[2];
    ++diag.tasks;
    post("Co-op: player's car", [id, key, point, heading] {
        auto fail = [id] {
            auto again = parked.find(id);
            if (again != parked.end()) again->second.spawning = false;
        };
        if (!model_load(key, 1)) return fail();
        Entity created;
        const bool made = spawnVehicle(key, point, to_game_angle(heading), &created) != FALSE;
        vh::invoke<void>(0xD742B065B5269106ull, key);
        auto again = parked.find(id);
        const bool wanted = made && exists(created) && again != parked.end() && again->second.spawning && again->second.model == key &&
            !exists(again->second.car) && link.status().state == coop::State::Online && !task_cancelled();
        if (!wanted) {
            erase(created);
            return fail();
        }
        auto& item = again->second;
        item.car = created;
        item.spawning = false;
        item.dirty = true;
        make_copy(item, !item.mine);  // пока создавалась, сервер мог отдать её нам
    });
}
// Решение сервера о владельце машины реестра.
void apply_owner(const coop::OwnerNote& note, int me)
{
    ++diag.owner_notes;
    const uint32_t id = note.object;
    auto found = parked.find(id);
    if (note.owner == coop::OWNER_REMOVED) {
        claims.forget_object(id);
        if (found != parked.end()) {
            if (!found->second.mine) erase(found->second.car);
            parked.erase(found);
        }
        return;
    }
    if (note.owner == coop::OWNER_NONE) claims.forget_object(id);
    else claims.force(id, note.epoch, note.owner);
    if (found != parked.end()) found->second.epoch = note.epoch;
    if (id == my_car_id) {
        if (note.owner == me) my_car_epoch = note.epoch;
        // За рулём спор решают кадры (yield_car); стоящую машину сервер отдал другому — у нас она теперь его копия.
        if (note.owner == me || note.owner == coop::OWNER_NONE || (exists(driving_car) && driving_car == my_last_car)) return;
        if (exists(my_last_car)) {
            auto& item = parked[id];
            item.car = my_last_car;
            item.model = model_of(my_last_car);
            item.epoch = note.epoch;
            read_place(my_last_car, item.pos, item.rot);
            item.seen = ctx.now;
            make_copy(item, true);
            ++diag.given_away;
        }
        my_last_car = {};
        my_car_id = 0;
        return;
    }
    if (found != parked.end()) {
        auto& item = found->second;
        if (note.owner == me && !item.mine) {
            make_copy(item, false);
            item.sent_at = -10;
            ++diag.adopted;
            mp_log(format("[LeoniX] mpv: registry car %x is ours now", id));
        } else if (note.owner != me && note.owner != coop::OWNER_NONE && item.mine) {
            make_copy(item, true);
            item.seen = ctx.now;
            ++diag.given_away;
        }
        return;
    }
    if (note.owner != me) return;
    // Нам отдали машину, которая ещё у призрака друга (он только что вышел): ставим её на стоянку и берём.
    for (auto& item : ghosts)
        if (item.second.car_id == id && exists(item.second.car) && !(item.second.last.state.flags & coop::FLAG_VEHICLE)) {
            park_ghost_car(item.second);
            make_copy(parked[id], false);
            ++diag.adopted;
            return;
        }
    // Её копии у нас нет — вести нечего: отказываемся, сервер уберёт её из реестра.
    const float nowhere[3] = {};
    link.claim(id, coop::CLAIM_GONE, note.epoch, nowhere);
}
void sync_registry(const coop::Status& status)
{
    if (ctx.now >= where_at) {  // где мы — для области интереса на сервере
        where_at = ctx.now + 0.5;
        const auto here = position(exists(ctx.vehicle) ? ctx.vehicle : ctx.ped);
        const float at[3] = {here.x, here.y, here.z};
        link.where(at);
    }
    for (const auto& note : link.owners()) apply_owner(note, status.member);
    uint32_t tune_set = 0;
    std::vector<std::pair<uint8_t, float>> tune_values;
    if (link.tuning(&tune_set, &tune_values) && tune_set != coop::tuning_set()) {
        coop::set_tuning(tune_values, tune_set);
        std::string line = format("[LeoniX] mp: sync settings %u from the server:", tune_set);
        for (int i = 0; i < coop::TUNE_COUNT; ++i)
            line += format(" %s=%.3g", coop::tune_range(i).name, coop::tuned(static_cast<coop::TuneId>(i)));
        mp_log(line);
    }
    const bool report = ctx.now >= registry_at;  // заявки о наших машинах — раз в секунду
    if (report) registry_at = ctx.now + 1;
    if (my_car_id && exists(my_last_car)) {
        const bool driving = exists(driving_car) && driving_car == my_last_car;
        float pos[3], rot[3];
        read_place(my_last_car, pos, rot);
        if (report) link.claim(my_car_id, driving ? coop::CLAIM_DRIVE : coop::CLAIM_REPORT, my_car_epoch, pos);
        if (!driving) send_parked(my_car_id, my_car_epoch, my_last_car, pos, rot, last_car_sent_at, last_car_sent_pos);
    } else if (my_car_id && report) {
        const float nowhere[3] = {};
        link.claim(my_car_id, coop::CLAIM_GONE, my_car_epoch, nowhere);  // игра убрала нашу машину
        my_car_id = 0;
    }
    const Vector3 here = position(ctx.ped);
    for (auto it = parked.begin(); it != parked.end();) {
        auto& item = it->second;
        if (item.mine) {
            if (!exists(item.car) && !item.spawning) {
                if (report) {
                    link.claim(it->first, coop::CLAIM_GONE, item.epoch, item.pos);
                    it = parked.erase(it);
                    continue;
                }
            } else if (exists(item.car)) {
                read_place(item.car, item.pos, item.rot);
                if (report) link.claim(it->first, coop::CLAIM_REPORT, item.epoch, item.pos);
                send_parked(it->first, item.epoch, item.car, item.pos, item.rot, item.sent_at, item.sent_pos);
            }
            ++it;
            continue;
        }
        const float away = distance(to_vec(item.pos), here);
        if (exists(item.car)) {
            if (away > 400.f) erase(item.car);  // далеко: копию убираем, запись о машине остаётся
            else if (item.dirty) {
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(item.car, to_vec(item.pos), FALSE, FALSE, FALSE, 0.f);
                set_game_rotation(item.car, to_vec(item.rot));
                ENTITY::SET_ENTITY_VELOCITY(item.car, vec(0, 0, 0));
            }
            item.dirty = false;
        } else if (!item.spawning && item.model && away < 250.f && ctx.now >= item.retry_at && ctx.now - item.seen < 60 && !busy()) {
            spawn_parked(it->first);
        }
        if (!exists(item.car) && !item.spawning && ctx.now - item.seen > 120) {
            it = parked.erase(it);  // давно ни слова от владельца
            continue;
        }
        ++it;
    }
}

// Общий трафик. Кто чей источник, считаем по последним позициям всех; источник шлёт 5 раз в секунду.
void sync_crowd_state(const coop::Status& status)
{
    if (!sync_crowd || world_empty || !coop_crowd_available()) {
        if (crowd_source) coop_crowd_clear();
        crowd_source = crowd_followers = 0;
        return;
    }
    std::vector<coop::CrowdPlace> places;
    coop::CrowdPlace me;
    me.member = status.member;
    const Vector3 here = position(exists(ctx.vehicle) ? ctx.vehicle : ctx.ped);
    me.pos[0] = here.x, me.pos[1] = here.y, me.pos[2] = here.z;
    places.push_back(me);
    for (const auto& item : ghosts) {
        if (!item.second.has) continue;
        const auto& state = item.second.last.state;
        coop::CrowdPlace other;
        other.member = item.first;
        const float* at = (state.flags & coop::FLAG_VEHICLE) ? state.car_pos : state.pos;
        std::copy(at, at + 3, other.pos);
        places.push_back(other);
    }
    const auto sources = coop::crowd_sources(places, coop::CROWD_RADIUS);
    const int source = sources.at(status.member);
    if (source != crowd_source) coop_crowd_clear();  // сменилась роль или источник: старое не годится
    crowd_source = source;
    if (source != status.member) {
        crowd_followers = 0;
        coop_crowd_suppress(ctx.now);
        coop_crowd_update(source, ctx.now, ctx.dt);
        return;
    }
    std::vector<coop::CrowdPlace> points{me};
    for (const auto& place : places)
        if (place.member != status.member && sources.at(place.member) == status.member) points.push_back(place);
    crowd_followers = static_cast<int>(points.size()) - 1;
    if (!crowd_followers) return;
    coop_crowd_scan(points);
    if (ctx.now - crowd_sent_at < 0.2) return;
    const auto items = coop::crowd_pick(coop_crowd_collect(points), points, coop::CROWD_RANGE, coop::CROWD_MAX);
    link.send(coop::encode_crowd(++crowd_seq, items), true);
    crowd_sent_at = ctx.now;
    crowd_last_count = items.size();
    ++diag.crowd_out;
}

bool post_event(uint8_t type, const std::string& payload);
// Мы владеем машиной (вели её последними): шлём её повреждения при изменении и раз в 2 с.
// Взрыв — ещё и надёжным событием: у друзей копия должна взорваться наверняка.
void send_damage()
{
    if (!coop_damage_available() || !my_car_id || !exists(my_last_car)) return;
    if (claims.owner(my_car_id) != link.status().member) return;  // машину забрал другой: теперь шлёт он
    auto damage = coop_damage_read(my_last_car);
    damage.car_id = my_car_id;
    damage.revision = damage_sent.revision;
    const bool changed = coop::damage_changed(damage, damage_sent);
    if (damage.wrecked && wreck_posted != my_car_id && post_event(coop::EV_WRECKED, coop::event_car(my_car_id, -1)))
        wreck_posted = my_car_id;
    if (!changed && ctx.now - damage_sent_at < 2) return;
    if (changed) ++damage.revision;
    link.send(coop::encode_damage(damage));
    damage_sent = damage;
    damage_sent_at = ctx.now;
    ++diag.damage_out;
}

// Наше событие — всем, кто сейчас в сессии; повторяется, пока каждый не подтвердит.
bool post_event(uint8_t type, const std::string& payload)
{
    const auto status = link.status();
    std::vector<int> waiters;
    for (int member : status.members) if (member != status.member) waiters.push_back(member);
    if (!events_out.post(type, payload, waiters, ctx.now)) return false;
    ++diag.events_out;
    return true;
}
// Раз в кадр: заметить, что мы возродились, сели в машину или вышли.
void local_events()
{
    const auto point = position(ctx.ped);
    const float here[3] = {point.x, point.y, point.z};
    if (me_dead && exists(ctx.ped) && !ENTITY::IS_ENTITY_DEAD(ctx.ped)) {
        me_dead = false;
        post_event(coop::EV_RESPAWNED, coop::event_place(here));
    }
    const Vehicle car = exists(ctx.vehicle) ? ctx.vehicle : Vehicle{};
    if (car == event_car) return;
    if (event_car.valid()) post_event(coop::EV_EXIT, coop::event_car(event_car_id, -1));
    event_car = car;
    event_car_id = 0;
    if (!car.valid()) return;
    const bool driver = VEHICLE::GET_PED_IN_VEHICLE_SEAT(car, -1) == ctx.ped;
    event_car_id = driver ? my_car_id : 0;
    post_event(coop::EV_ENTER, coop::event_car(event_car_id, driver ? -1 : 0));
}

// Рывок копии: за кадр она сдвинулась не так, как её цель (куда её ведёт буфер). Растянутый на несколько кадров
// рывок считается один раз. Перенос копии на место — тоже рывок. Меряем только копии ближе 150 м: их видно.
float yaw_gap(float a, float b) { return std::fabs(std::fmod(a - b + 540.f, 360.f) - 180.f); }
void measure(Ghost& ghost)
{
    const bool car = (ghost.last.state.flags & coop::FLAG_VEHICLE) && ghost.last.state.car_model && exists(ghost.car);
    const bool seen = car || exists(ghost.ped);
    if (!seen || !ctx.ready) {
        ghost.q_has = false;
        return;
    }
    const Vector3 here = position(car ? ghost.car : ghost.ped);
    const Vector3 target = to_vec(car ? ghost.pose.car_pos : ghost.pose.pos);
    const float yaw = car ? game_rotation(ghost.car).z : game_heading(ghost.ped);
    const float target_yaw = car ? ghost.pose.car_rot[2] : ghost.pose.heading;
    if (ghost.q_has && ghost.q_car == car && distance(here, position(ctx.ped)) < 150.f) {
        const float step = distance(here, ghost.q_pos), should = distance(target, ghost.q_target);
        const float jump = std::fabs(step - should);
        const float limit = car ? 0.35f + 0.25f * should : 0.12f + 0.25f * should;
        const bool jumped = jump > limit && should < 5.f;  // цель сама прыгнула (телепорт) — не считаем
        const float twist = std::fabs(yaw_gap(yaw, ghost.q_yaw) - yaw_gap(target_yaw, ghost.q_target_yaw));
        const bool twisted = twist > (car ? 4.f : 10.f);
        ++quality.frames;
        if (car) ++quality.car_frames;
        if (jumped && !ghost.q_jump) ++quality.stutters;
        if (twisted && !ghost.q_twist) ++quality.turns;
        if (should < 5.f) quality.jump_max = std::max(quality.jump_max, static_cast<double>(jump));
        quality.follow_sum += ghost.error;
        quality.follow_max = std::max(quality.follow_max, static_cast<double>(ghost.error));
        if (ghost.error > 1.f) ++quality.off_path;
        if (ghost.pose.extrapolated) ++quality.extra;
        ghost.q_jump = jumped;
        ghost.q_twist = twisted;
    }
    ghost.q_pos = here;
    ghost.q_target = target;
    ghost.q_yaw = yaw;
    ghost.q_target_yaw = target_yaw;
    ghost.q_car = car;
    ghost.q_has = true;
}

// Попадания по копии друга. Копия больше не неуязвима: у неё запас здоровья HIT_BASE, каждую убыль возвращаем
// и, если ранили её мы (оружием, кулаком или своей машиной), копим урон и раз в 0,15 с отправляем другу событием.
constexpr int HIT_BASE = 10000;
bool post_event(uint8_t type, const std::string& payload);
void watch_hits(int member, Ghost& ghost)
{
    if (!exists(ghost.ped) || ghost.applied.dead) return;
    if (ENTITY::IS_ENTITY_DEAD(ghost.ped)) {
        // Копию убили у нас одним попаданием (выстрел в голову, взрыв, наезд): запаса здоровья не хватило. Попадание не
        // теряем — шлём наибольший урон — а копию создаём заново: друг-то жив, пока сам не скажет иначе.
        if (ghost.hit_ready && (ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(ghost.ped, ctx.ped, TRUE, FALSE) ||
                                (exists(ctx.vehicle) && ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(ghost.ped, ctx.vehicle, TRUE, FALSE)))) {
            ghost.hit_pending = coop::HIT_MAX;
            ghost.hit_weapon = 0;
            if (post_event(coop::EV_HIT, coop::event_hit(member, ghost.hit_pending, ghost.hit_weapon))) {
                mp_log(format("[LeoniX] mp hit: we killed the copy of member %d at once, sent %d", member, ghost.hit_pending));
                ++diag.hits_out;
                ghost.hit_sent_at = ctx.now;
            }
            ghost.hit_pending = 0;
        }
        remove_ped(ghost);
        return;
    }
    // Копия в скине героя попадает в дружественную игроку группу отношений (a448ef1c, «нравится»), а в друзей
    // игра стрелять не даёт. Переводим копию в группу прохожих (хеш снят с прохожего-мишени): в неё можно
    // целиться и стрелять, как в любого человека.
    constexpr Hash PASSERS = 0x04A37795;
    if (PED::GET_PED_RELATIONSHIP_GROUP_HASH(ghost.ped) != PASSERS) {
        const Hash was = PED::GET_PED_RELATIONSHIP_GROUP_HASH(ghost.ped);
        PED::SET_PED_RELATIONSHIP_GROUP_HASH(ghost.ped, PASSERS);
        mp_log(format("[LeoniX] mp hit: the copy of member %d moved from group %x to passers (now %x, relation %x)", member, was,
                      PED::GET_PED_RELATIONSHIP_GROUP_HASH(ghost.ped), PED::GET_RELATIONSHIP_BETWEEN_PEDS(ctx.ped, ghost.ped)));
    }
    if (!ghost.hit_ready) {
        ENTITY::SET_ENTITY_INVINCIBLE(ghost.ped, FALSE);
        ENTITY::SET_ENTITY_MAX_HEALTH(ghost.ped, HIT_BASE);
        ENTITY::SET_ENTITY_HEALTH(ghost.ped, HIT_BASE, Entity{}, FALSE, FALSE);
        ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(ghost.ped);
        ghost.hit_ready = true;
        return;
    }
    const int health = ENTITY::GET_ENTITY_HEALTH(ghost.ped);
    // Разбор стрельбы: на каждый наш выстрел рядом с копией — в кого целимся, сколько у копии здоровья, задета ли она.
    if (PED::IS_PED_SHOOTING(ctx.ped) && ctx.now - ghost.shot_note_at > 0.3 && distance(position(ctx.ped), position(ghost.ped)) < 60.f) {
        ghost.shot_note_at = ctx.now;
        const int player = PLAYER::GET_PLAYER_INDEX();
        const Ped real = bot_member() == member ? bot_ped() : Ped{};
        mp_log(format("[LeoniX] mp shot: at member %d, aiming at copy %d bot %d, copy health %d/%d, damaged by a ped %d, "
                      "copy %.1f m away, %.2f m from the bot",
                      member, PLAYER::IS_PLAYER_FREE_AIMING_AT_ENTITY(player, ghost.ped) ? 1 : 0,
                      exists(real) && PLAYER::IS_PLAYER_FREE_AIMING_AT_ENTITY(player, real) ? 1 : 0, health,
                      ENTITY::GET_ENTITY_MAX_HEALTH(ghost.ped, FALSE), ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ANY_PED(ghost.ped) ? 1 : 0,
                      distance(position(ctx.ped), position(ghost.ped)), exists(real) ? distance(position(real), position(ghost.ped)) : -1.f));
    }
    if (health < HIT_BASE) {
        const bool by_me = ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(ghost.ped, ctx.ped, TRUE, FALSE) ||
            (exists(ctx.vehicle) && ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(ghost.ped, ctx.vehicle, TRUE, FALSE));
        ENTITY::SET_ENTITY_HEALTH(ghost.ped, HIT_BASE, Entity{}, FALSE, FALSE);
        ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(ghost.ped);
        if (by_me) {
            ghost.hit_pending = std::min(coop::HIT_MAX, ghost.hit_pending + (HIT_BASE - health));
            alignas(16) uint64_t held[2]{};
            ghost.hit_weapon = exists(ctx.vehicle) ? 0u
                : WEAPON::GET_CURRENT_PED_WEAPON(ctx.ped, reinterpret_cast<Any>(held), 0, FALSE) && held[0] <= UINT32_MAX
                ? static_cast<uint32_t>(held[0]) : 0u;
        }
    }
    if (ghost.hit_pending > 0 && ctx.now - ghost.hit_sent_at >= 0.15 &&
        post_event(coop::EV_HIT, coop::event_hit(member, ghost.hit_pending, ghost.hit_weapon))) {
        mp_log(format("[LeoniX] mp hit: we hit member %d for %d", member, ghost.hit_pending));
        ++diag.hits_out;
        ghost.hit_pending = 0;
        ghost.hit_sent_at = ctx.now;
    }
}

void update(int member, Ghost& ghost)
{
    const auto& state = ghost.last.state;
    if (!ghost.has || !(state.flags & coop::FLAG_READY) || ctx.now - ghost.last.time > 10) {
        park_ghost_car(ghost);  // машина друга остаётся в реестре, даже если от него давно ничего нет
        return remove_entities(ghost);
    }
    const double playback = motion_clock();
    ghost.buffer.sample(playback, motion_dt, &ghost.pose);
    measure(ghost);
    check_vanished(member, ghost);
    const bool dead = sync_body && ghost.has_body && (ghost.body.flags & coop::BODY_DEAD);
    // Друг возродился: погибший призрак убираем, на его месте появится новый.
    if (exists(ghost.ped) && ghost.applied.dead && !dead) remove_ped(ghost);
    if (!exists(ghost.ped) || ghost.ped_model != state.ped_model) {
        if (exists(ghost.ped) && ghost.ped_model != state.ped_model) remove_ped(ghost);
        if (dead) return;  // мёртвого друга заново не создаём: дождёмся возрождения
        return spawn(member, false);
    }
    if (sync_look && ghost.has_look) coop_look_apply(ghost.ped, ghost.look, ghost.applied);
    if (sync_body && ghost.has_body) coop_body_apply(ghost.ped, ghost.body, ghost.applied, combat_fx);
    if (ghost.applied.dead) return draw_tag(ghost);
    watch_hits(member, ghost);
    const bool driving = (state.flags & coop::FLAG_VEHICLE) && state.car_model;
    // Друг сидит пассажиром в моей машине: у него это та же модель рядом со мной. Вторую машину не создаём,
    // а сажаем его призрак ко мне.
    const bool my_car = driving && !(state.flags & coop::FLAG_DRIVER) && exists(ctx.vehicle) &&
        model_of(ctx.vehicle) == state.car_model && distance(position(ctx.vehicle), to_vec(state.car_pos)) < 6.f;
    if (driving && state.car_id && state.car_id == my_car_id && exists(driving_car) && driving_car == my_last_car) {
        // Спор: друг и мы одновременно за рулём одной машины. Решает эпоха, при равной — меньший номер участника.
        if (coop::claim_wins(state.car_epoch, member, my_car_epoch, link.status().member)) {
            yield_car(member, ghost);
            claims.accept(state.car_id, state.car_epoch, member);
        }
        else {
            remove_car(ghost);  // наша заявка сильнее: друг уступит у себя, его копию машины не создаём
            move_ped(ghost);
            return draw_tag(ghost);
        }
    }
    if (driving && ghost.car_refused && !my_car) {
        remove_car(ghost);  // машину ведёт другой игрок с более сильной заявкой: этот скоро уступит у себя
        move_ped(ghost);
        return draw_tag(ghost);
    }
    if (my_car) {
        remove_car(ghost);
        if (PED::GET_VEHICLE_PED_IS_USING(ghost.ped, FALSE) != ctx.vehicle)
            PED::SET_PED_INTO_VEHICLE(ghost.ped, ctx.vehicle, std::max<int>(state.seat, 0));
    } else if (driving) {
        if (exists(ghost.car) && state.car_id && ghost.car_id && ghost.car_id != state.car_id) park_ghost_car(ghost);
        else if (exists(ghost.car) && ghost.car_model != state.car_model) remove_car(ghost);
        // Друг сел в машину реестра, копия которой у нас стоит (его прошлая, брошенная, ничья): берём её, а не создаём вторую.
        if (!exists(ghost.car) && state.car_id) {
            const auto it = parked.find(state.car_id);
            if (it != parked.end() && exists(it->second.car) && it->second.model == state.car_model) {
                ghost.car = it->second.car;
                ghost.car_model = it->second.model;
                ghost.car_life = Life::Live;
                ghost.car_adopted = it->second.mine;  // наша настоящая машина: при уходе друга её не удаляем
                reset_car_motion(ghost);
                ENTITY::SET_ENTITY_AS_MISSION_ENTITY(ghost.car, TRUE, TRUE);
                ENTITY::SET_ENTITY_INVINCIBLE(ghost.car, TRUE);
                if (it->second.mine) ++diag.given_away;
                parked.erase(it);
            }
        }
        // Третий игрок забрал машину, копия которой у нас есть у прежнего водителя: передаём копию, а не создаём вторую.
        if (!exists(ghost.car) && state.car_id)
            for (auto& other : ghosts)
                if (&other.second != &ghost && other.second.car_id == state.car_id && exists(other.second.car)) {
                    ghost.car = other.second.car;
                    ghost.car_model = other.second.car_model;
                    ghost.car_life = Life::Live;
                    ghost.car_adopted = other.second.car_adopted;
                    reset_car_motion(ghost);
                    other.second.car = {};
                    other.second.car_life = Life::Empty;
                    other.second.car_id = 0;
                    other.second.car_adopted = false;
                    ++diag.handovers;
                    break;
                }
        if (state.car_id) ghost.car_id = state.car_id, ghost.car_epoch = state.car_epoch;
        if (!exists(ghost.car) && !give_my_car(member, ghost)) {
            spawn(member, true);
        } else {
            if (PED::GET_VEHICLE_PED_IS_USING(ghost.ped, FALSE) != ghost.car) {
                PED::SET_PED_INTO_VEHICLE(ghost.ped, ghost.car, state.seat);
                ++diag.driver_reseats;
            }
            move_car(ghost);
        }
    } else {
        if (PED::GET_VEHICLE_PED_IS_USING(ghost.ped, FALSE).valid()) {
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ghost.ped, to_vec(state.pos), FALSE, FALSE, FALSE, 0.f);
            ghost.walking = false;
        }
        // Друг вышел: машина снова обычная — гасим заданную скорость, дальше она стоит сама.
        if (exists(ghost.car) && ghost.drive.started) ENTITY::SET_ENTITY_VELOCITY(ghost.car, vec(0, 0, 0));
        reset_car_motion(ghost);
        move_ped(ghost);
        // Друг вышел из машины: у него она осталась стоять, у нас — тоже. В неё можно сесть (передача),
        // и он сам может вернуться за руль. Убираем, когда друг ушёл от неё дальше 300 м.
        // С номером (новая версия мода) машина остаётся в реестре; без номера — убираем, когда друг ушёл на 300 м.
        if (exists(ghost.car) && ghost.car_id) park_ghost_car(ghost);
        else if (exists(ghost.car) && distance(position(ghost.car), to_vec(state.pos)) > 300.f) remove_car(ghost);
    }
    // Копия машины друга (едет он или она стоит) повторяет её повреждения в его игре.
    if (exists(ghost.car) && ghost.has_damage && ghost.damage.car_id == ghost.car_id && coop_damage_available())
        coop_damage_apply(ghost.car, ghost.damage, ghost.damage_applied);
    draw_tag(ghost);
}

// Сетевая диагностика: раз в кадр обновляем скорости, возраст кадров и ошибку позиции призраков.
void measure(const coop::Status& status)
{
    const auto& t = status.traffic;
    diag.rate_in.update(ctx.now, t.packets_in);
    diag.rate_out.update(ctx.now, t.packets_out);
    diag.rate_lost.update(ctx.now, t.lost);
    diag.bytes_in.update(ctx.now, t.bytes_in);
    diag.bytes_out.update(ctx.now, t.bytes_out);
    diag.frame_in.update(ctx.now, diag.frames_in);
    diag.frame_out.update(ctx.now, diag.frames_out);
    diag.task_rate.update(ctx.now, diag.tasks + coop_body_tasks());
    diag.rtt.add(ctx.now, status.rtt);
    double age = 0;
    float error = 0;
    for (const auto& item : ghosts) {
        if (!item.second.has) continue;
        age = std::max(age, ctx.now - item.second.last.time);
        if (exists(item.second.ped)) error = std::max(error, item.second.error);
        diag.delay = static_cast<int>(item.second.buffer.delay() * 1000);
        diag.jitter = static_cast<int>(item.second.buffer.jitter() * 1000);
    }
    diag.age = static_cast<int>(age * 1000);
    diag.error += (error - diag.error) * std::min(1.f, ctx.dt * 4.f);
}
void log_diagnostics(const coop::Status& status)
{
    // В лог — без перевода и с короткими именами, чтобы строки разных игроков было легко сравнить.
    if (ctx.now < diag.log_at) return;
    diag.log_at = ctx.now + 10;
    const auto& t = status.traffic;
    mp_log(format("[LeoniX] mp: in %.0f/s lost %llu | rtt %d ms D %d ms | age %d ms off %.0f cm snap %llu | ev in %llu out %llu | "
                       "drop %llu ring %llu | %.1f/%.1f KB/s | frames %.0f/%.0f tasks %.1f | recreated %llu hand-over %llu | "
                       "rtt min %d avg %d max %d | teleports %llu refused %llu life-fix %llu",
                       diag.rate_in.value(), static_cast<unsigned long long>(t.lost), status.rtt, t.jitter, diag.age, diag.error * 100,
                       static_cast<unsigned long long>(diag.snaps), static_cast<unsigned long long>(diag.events_in),
                       static_cast<unsigned long long>(diag.events_out), static_cast<unsigned long long>(t.dropped + diag.drops),
                       static_cast<unsigned long long>(t.queue_drops), diag.bytes_in.value() / 1024, diag.bytes_out.value() / 1024,
                       diag.frame_in.value(), diag.frame_out.value(), diag.task_rate.value(),
                       static_cast<unsigned long long>(diag.recreated), static_cast<unsigned long long>(diag.handovers),
                       diag.rtt.min(), diag.rtt.average(), diag.rtt.max(), static_cast<unsigned long long>(diag.teleports),
                       static_cast<unsigned long long>(diag.refused_claims), static_cast<unsigned long long>(diag.life_fixes)));
    int parked_mine = 0, parked_copies = 0;
    for (const auto& item : parked) (item.second.mine ? parked_mine : parked_copies) += exists(item.second.car) ? 1 : 0;
    const auto crowd = coop_crowd_stats();
    const auto& world = status.host == status.member ? world_sent : world_got;
    mp_log(format("[LeoniX] mp2: buf %d ms jit %d ms | events q %d resent %llu expired %llu refused %llu dup %llu skip %llu | "
                  "world host %d %02d:%02d in %llu out %llu clock %llu | crowd src %d fol %d known %d peds %d pend %d in %llu out %llu "
                  "cleared %llu hidden %llu | damage in %llu out %llu wrecks %llu hits in %llu out %llu | walk tasks %llu legs failed %llu | registry mine %d copies %d adopted %llu given %llu notes %llu "
                  "parked in %llu out %llu | nearest %.0f m | ghosts %d",
                  diag.delay, diag.jitter, static_cast<int>(events_out.pending()), static_cast<unsigned long long>(events_out.resent),
                  static_cast<unsigned long long>(events_out.expired), static_cast<unsigned long long>(events_out.refused),
                  static_cast<unsigned long long>(diag.event_duplicates), static_cast<unsigned long long>(diag.event_skipped), status.host,
                  world.hour, world.minute, static_cast<unsigned long long>(diag.world_in), static_cast<unsigned long long>(diag.world_out),
                  static_cast<unsigned long long>(diag.clock_sets), crowd_source, crowd_followers, crowd.known, crowd.peds,
                  crowd.pending, static_cast<unsigned long long>(diag.crowd_in), static_cast<unsigned long long>(diag.crowd_out),
                  static_cast<unsigned long long>(crowd.cleared_local), static_cast<unsigned long long>(crowd.hidden_local),
                  static_cast<unsigned long long>(diag.damage_in),
                  static_cast<unsigned long long>(diag.damage_out), static_cast<unsigned long long>(diag.wrecks),
                  static_cast<unsigned long long>(diag.hits_in), static_cast<unsigned long long>(diag.hits_out),
                  static_cast<unsigned long long>(diag.walk_tasks), static_cast<unsigned long long>(diag.legs_failed), parked_mine, parked_copies,
                  static_cast<unsigned long long>(diag.adopted), static_cast<unsigned long long>(diag.given_away),
                  static_cast<unsigned long long>(diag.owner_notes), static_cast<unsigned long long>(diag.parked_in),
                  static_cast<unsigned long long>(diag.parked_out), nearest_player < 1e8f ? nearest_player : -1.f,
                  static_cast<int>(ghosts.size())));
}
// Точные строки для сверки — 2 раза в секунду, только в журнал для сервера (в LeoniX.log не пишутся):
//   S <мс UTC> <наши часы кадров, мс> x y z скорость машина(0/1) номер_машины — где мы на самом деле;
//   G <мс UTC> <участник> копия(x y z) цель(x y z) последний_кадр(x y z) возраст_кадра буфер джиттер кадров_в_буфере
//     экстраполяция(0/1) часы_отправителя_последнего_кадра машина(0/1) — где у нас копия друга.
// tools/sync_report.py сводит их с такими же строками друзей и журналом сервера: ошибка копии = где она у нас
// минус где друг был на самом деле в тот же момент (часы игроков выравниваются по времени прихода на сервер).
double trace_at = 0;
unsigned long long unix_ms()
{
    FILETIME ft{};
    GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER value{};
    value.LowPart = ft.dwLowDateTime;
    value.HighPart = ft.dwHighDateTime;
    return (value.QuadPart - 116444736000000000ull) / 10000;
}
// Машины пишутся чаще — 10 раз в секунду, пока мы за рулём или рядом (80 м) едет копия чужой машины; строки S и G
// в это время не пишутся (не хватило бы канала журнала: сервер берёт около 3 КБ/с):
//   C <мс UTC> <часы кадров, мс> x y z тангаж крен курс скорость клавиши(W1 S2 A4 D8 пробел16) номер_машины — наша машина;
//   D <мс UTC> <участник> копия(x y z курс) цель(x y z курс) возраст_кадра буфер экстраполяция заданная_скорость
//     руль_копии часы_отправителя — ближайшая копия машины, вторая по близости — каждую третью строку.
// Угол руля настоящей машины игра не отдаёт, поэтому для своей машины пишутся клавиши.
double car_trace_at = 0, car_trace_until = 0;
std::string bot_truth_line(unsigned long long t);  // ниже, где объявлен бот
bool trace_cars(const coop::PlayerState& mine)
{
    if (ctx.now < car_trace_at) return ctx.now < car_trace_until;
    const bool driving = (mine.flags & coop::FLAG_VEHICLE) != 0;
    const float* here = driving ? mine.car_pos : mine.pos;
    std::vector<std::pair<float, int>> close_cars;
    for (const auto& item : ghosts) {
        const auto& ghost = item.second;
        if (!ghost.has || !(ghost.last.state.flags & coop::FLAG_VEHICLE) || !exists(ghost.car)) continue;
        const Vector3 at = position(ghost.car);
        const float away = std::hypot(at.x - here[0], at.y - here[1]);
        if (away < 150.f) close_cars.emplace_back(away, item.first);
    }
    std::sort(close_cars.begin(), close_cars.end());
    if (!driving && (close_cars.empty() || close_cars.front().first > 80.f)) return false;
    car_trace_at = ctx.now + 0.1;
    car_trace_until = ctx.now + 0.5;
    const auto t = unix_ms();
    std::string lines;
    if (driving) {
        const float* v = mine.car_vel;
        const int keys = (key_down('W') ? 1 : 0) | (key_down('S') ? 2 : 0) | (key_down('A') ? 4 : 0) | (key_down('D') ? 8 : 0) |
                         (key_down(VK_SPACE) ? 16 : 0);
        lines += format("C %llu %u %.2f %.2f %.2f %.1f %.1f %.1f %.1f %d %u\n", t, static_cast<uint32_t>(ctx.now * 1000), mine.car_pos[0],
                        mine.car_pos[1], mine.car_pos[2], mine.car_rot[0], mine.car_rot[1], mine.car_rot[2],
                        std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), keys, mine.car_id);
    }
    lines += bot_truth_line(t);
    static unsigned turn = 0;
    const size_t shown = std::min<size_t>(close_cars.size(), ++turn % 3 ? 1 : 2);
    for (size_t i = 0; i < shown; ++i) {
        const auto& ghost = ghosts.at(close_cars[i].second);
        const Vector3 at = position(ghost.car);
        lines += format("D %llu %d %.2f %.2f %.2f %.1f %.2f %.2f %.2f %.1f %d %d %d %.1f %.2f %u\n", t, close_cars[i].second, at.x, at.y, at.z,
                        game_rotation(ghost.car).z, ghost.pose.car_pos[0], ghost.pose.car_pos[1], ghost.pose.car_pos[2],
                        ghost.pose.car_rot[2], static_cast<int>((ctx.now - ghost.last.time) * 1000),
                        static_cast<int>(ghost.buffer.delay() * 1000), ghost.pose.extrapolated ? 1 : 0, ghost.commanded,
                        ghost.wheel_motion.steer, ghost.last.state.sent_ms);
    }
    queue_report(lines);
    return true;
}
void trace_sync(const coop::PlayerState& mine)
{
    if (!send_reports || trace_cars(mine) || ctx.now < trace_at) return;
    trace_at = ctx.now + 0.5;
    const auto t = unix_ms();
    const bool in_car = (mine.flags & coop::FLAG_VEHICLE) != 0;
    const float* p = in_car ? mine.car_pos : mine.pos;
    const float speed = in_car ? std::sqrt(mine.car_vel[0] * mine.car_vel[0] + mine.car_vel[1] * mine.car_vel[1] +
                                           mine.car_vel[2] * mine.car_vel[2])
                               : mine.speed;
    std::string lines = format("S %llu %u %.2f %.2f %.2f %.1f %d %u\n", t, static_cast<uint32_t>(ctx.now * 1000), p[0], p[1], p[2], speed,
                               in_car ? 1 : 0, mine.car_id);
    for (const auto& item : ghosts) {
        const auto& ghost = item.second;
        if (!ghost.has) continue;
        const auto& state = ghost.last.state;
        const bool car = (state.flags & coop::FLAG_VEHICLE) && state.car_model;
        const bool seen = (car && exists(ghost.car)) || exists(ghost.ped);
        const Vector3 at = !seen ? Vector3{} : car && exists(ghost.car) ? position(ghost.car) : position(ghost.ped);
        const float* aim = car ? ghost.pose.car_pos : ghost.pose.pos;
        const float* got = car ? state.car_pos : state.pos;
        const std::string where = seen ? format("%.2f %.2f %.2f", at.x, at.y, at.z) : std::string("- - -");
        lines += format("G %llu %d %s %.2f %.2f %.2f %.2f %.2f %.2f %d %d %d %d %d %u %d\n", t, item.first, where.c_str(), aim[0], aim[1],
                        aim[2], got[0], got[1], got[2], static_cast<int>((ctx.now - ghost.last.time) * 1000),
                        static_cast<int>(ghost.buffer.delay() * 1000), static_cast<int>(ghost.buffer.jitter() * 1000),
                        static_cast<int>(ghost.buffer.size()), ghost.pose.extrapolated ? 1 : 0, state.sent_ms, car ? 1 : 0);
    }
    queue_report(lines);
}
// Раз в 10 с — итог плавности копий отдельным куском журнала (сервер подбирает по нему параметры):
//   Q set=<набор> frames=<кадров с копиями> car=<из них в машине> stutters=<рывков> turns=<рывков поворота>
//     jump=<самый большой скачок, м> follow=<средняя ошибка копии, м> follow_max far=<кадров с ошибкой > 1 м>
//     extra=<кадров наугад> snaps=<переносов> fps rtt
void flush_quality(const coop::Status& status)
{
    if (quality.started < 0) quality.started = ctx.now, quality.snaps_at = diag.snaps;
    if (ctx.now - quality.started < 10) return;
    const auto seconds = ctx.now - quality.started;
    if (send_reports && quality.frames > 0)
        link.report(format("Q set=%u frames=%llu car=%llu stutters=%llu turns=%llu jump=%.2f follow=%.2f follow_max=%.2f far=%llu "
                           "extra=%llu snaps=%llu fps=%.1f rtt=%d bot=%d",
                           coop::tuning_set(), static_cast<unsigned long long>(quality.frames),
                           static_cast<unsigned long long>(quality.car_frames), static_cast<unsigned long long>(quality.stutters),
                           static_cast<unsigned long long>(quality.turns), quality.jump_max,
                           quality.follow_sum / static_cast<double>(quality.frames), quality.follow_max,
                           static_cast<unsigned long long>(quality.off_path), static_cast<unsigned long long>(quality.extra),
                           static_cast<unsigned long long>(diag.snaps - quality.snaps_at),
                           static_cast<double>(quality.frames) / seconds / std::max<size_t>(ghosts.size(), 1), status.rtt, bot_member() ? 1 : 0));
    quality = {};
    quality.started = ctx.now;
    quality.snaps_at = diag.snaps;
}
// Накопленный журнал — на сервер: раз в 2 с, не больше 6 кусков до 1000 байт, каждый из целых строк; что не влезло,
// уйдёт следующим разом. Первым — кто мы и наши часы (sent — мс UTC в момент отправки, rtt — пинг: по ним сверка
// выравнивает часы игроков).
void flush_reports(const coop::Status& status)
{
    if (!send_reports) {
        report_buffer.clear();
        return;
    }
    if (report_buffer.empty() || ctx.now < report_at) return;
    report_at = ctx.now + 2;
    std::string head = format("nick=%s member=%d session=%u sent=%llu rtt=%d\n", nickname.c_str(), status.member, status.session,
                              unix_ms(), status.rtt);
    for (int i = 0; i < 6 && !report_buffer.empty(); ++i, head.clear()) {
        const size_t room = 1000 - head.size();
        size_t size = report_buffer.size();
        if (size > room) {
            const auto end = report_buffer.rfind('\n', room - 1);
            size = end == std::string::npos ? room : end + 1;
            while (end == std::string::npos && size > 0 && (static_cast<unsigned char>(report_buffer[size]) & 0xC0) == 0x80) --size;  // не резать букву
        }
        link.report(head + report_buffer.substr(0, size));
        report_buffer.erase(0, size);
    }
}

// ---- Тестовый бот ----
// Бот — прохожий в нашей игре, которым мод водит по программе движений. Он входит в ту же сессию вторым
// подключением, как отдельный игрок: его кадры идут через настоящий сервер и возвращаются к нам, а копия бота
// собирается тем же кодом, что копии друзей. Где бот был на самом деле, мы знаем точно (одна игра, одни часы),
// поэтому меряем ошибку и отставание копии без поправок. Замеры — в журнал и на сервер (строки B, а Q с bot=1).
enum class BotPhase { Walk, Run, Sprint, Stops, Shoot, Car, Probe, Target, Count };
struct BotTruth {
    double t = 0;
    Vector3 pos{};
    bool car = false;
};
struct BotStats {
    uint64_t frames = 0, over = 0, moving = 0, copy_legs = 0, bot_legs = 0, jerks = 0, twists = 0, shakes = 0;
    double shake_max = 0;
    double jerk_max = 0, twist_max = 0, speed_asked = 0, speed_real = 0, speed_target = 0, speed_bot = 0, speed_moved = 0, speed_bot_moved = 0;
    double path_sum = 0, path_max = 0, lag_sum = 0, now_sum = 0, aim_lag_sum = 0, aim_path_sum = 0;
};
struct Bot {
    bool wanted = false, from_public = false, made_session = false, spawning = false, car_spawning = false, aiming = false;
    std::string saved_password, summary;
    Ped ped{};
    Vehicle car{};
    Vector3 anchor{}, aim{}, car_prev{};
    uint64_t model = 0, car_model = 0;
    uint32_t weapon = 0;
    uint16_t shots = 0;
    // Попадания по копии бота: их засчитывает стреляющий (у нас — мы сами) и шлёт событием, бот его получает как
    // настоящий друг. Здоровье — как у игрока, 200; кончилось — бот «погиб» на 5 с и встаёт с полным.
    int health = 200, hits = 0, kills = 0, hit_damage = 0;
    uint64_t own_model = 0;
    double dead_until = 0;
    bool stood_dead = false, target_set = false;
    double stats_skip_until = 0, spin_note_at = 0, route_t0 = 0, track_at = 0;
    bool route_set = false, route_frozen = false, route_collision = false, route_exact = false, route_beyond = false;
    coop::CarDrive route_drive;
    coop::WheelMotion wheel_motion;
    float route_last_yaw = 0, route_actual_vel[3]{};
    bool route_yaw_set = false, route_sampled = false;
    Vector3 route_sample_pos{};
    double route_sample_at = 0;
    Vehicle route_car{};
    Vector3 route_center{};
    float route_turn = 0, route_theta = 0, route_z = 0;
    float truth_yaw_prev = 0;
    Vector3 target_from{}, target_center{}, target_side{};
    BotPhase phase = BotPhase::Walk;
    int point = 0;
    double started = 0, phase_at = 0, task_at = 0, stand_until = 0, shot_at = 0, retry_at = 0, link_at = 0, car_prev_at = -1;
    double send_at = -1, sent_at = -1, key_at = 0, ping_at = 0, stats_at = -1;
    float car_yaw = 0, car_speed = 0, car_vel[3]{};
    Vector3 probe_from{}, car_check{}, copy_prev{}, aim_prev{};
    float copy_yaw_prev = 0, aim_yaw_prev = 0;
    bool copy_seen = false;
    Entity copy_entity{};
    int car_mode = 0;  // 0 — водитель игры катается по дорогам, 1 — водитель игры едет обратно к игроку, 2 — ведём сами
    bool car_tasked = false, car_retried = false;
    double car_check_at = 0, cruise_at = 0;
    float cruise = 0;
    int probe_frames = 0, probe_walk = 0, probe_run = 0;
    float probe_speed = 0;
    std::deque<BotTruth> truth;
    BotStats stats;
    coop::PlayerState last_sent;
};
Bot bot;
// Горячая замена кода: бот переживает её — старая сборка оставляет отметку, новая включает бота снова.
bool bot_resume = false, bot_resume_public = false, bot_resume_made = false;
std::string bot_resume_password;
coop::Link& bot_link = *new coop::Link;
uint32_t bot_generation = 0;
uint64_t last_car_model = 0;  // в какой машине игрок сидел последний раз: на такой бот и поедет
// Пакеты бота, задержанные «плохим интернетом».
struct Delayed {
    double at = 0;
    std::string data;
};
std::deque<Delayed> bot_queue;
uint64_t bot_sent = 0, bot_lost = 0;
constexpr wchar_t ROUTE_FILE[] = L"car_route.txt";  // поездка, записанная по F9
// Загруженная для бота запись.
std::vector<coop::RoutePoint> bot_route;
uint64_t bot_route_model = 0;

void route_load()
{
    bot_route.clear();
    bot_route_model = 0;
    if (!preference("coop_bot_route", 1, 0, 1)) return;
    if (!coop::route_parse(read_text(ROUTE_FILE), &bot_route_model, &bot_route)) bot_route.clear();
}

const char* bot_phase_name(BotPhase phase)
{
    static const char* names[] = {"walk", "run", "sprint", "stops", "shoot", "car", "probe", "target"};
    return names[static_cast<int>(phase)];
}
std::string bot_phase_text(BotPhase phase)
{
    static const char* names[] = {"walk", "run", "zigzag sprint", "run with stops", "shooting", "car", "walk test"};
    return tr(names[static_cast<int>(phase)]);
}
double bot_phase_length(BotPhase phase)
{
    static const double seconds[] = {25, 25, 20, 25, 15, 60, 28, 60};
    return seconds[static_cast<int>(phase)];
}
bool bot_phase_skipped(BotPhase phase)
{
    if (phase == BotPhase::Probe) return true;
    if (bot_program == 3) return phase != BotPhase::Target;
    if (phase == BotPhase::Target) return true;
    if (bot_program == 2) return phase != BotPhase::Car;
    return (phase == BotPhase::Shoot && !bot.weapon) || (phase == BotPhase::Car && (!bot.car_model || bot_program == 1));
}
Ped bot_ped() { return bot.ped; }
// Модель бота: обычно наша, а мишень — прохожий в костюме: в главного героя игра стрелять не даёт.
uint64_t bot_model()
{
    static const uint64_t passer = model_key("a_m_m_aa_corporate_formal_mixed_high_00");
    return bot_program == 3 ? passer : bot.own_model;
}
int bot_member()
{
    const auto status = bot_link.status();
    return bot.wanted && status.state == coop::State::Online ? status.member : 0;
}
bool is_bot_ghost(const Ghost& ghost)
{
    const int member = bot_member();
    const auto it = member ? ghosts.find(member) : ghosts.end();
    return it != ghosts.end() && &it->second == &ghost;
}
// Сесть к боту пассажиром — в копию его машины, пришедшую через сервер: так же друг сидит у тебя (своя копия твоей
// машины у него в игре). Видно, как едет копия изнутри. Ещё раз — выйти.
// Значение из preferences.ini прямо с диска (а не из прочитанного при загрузке): для проверок без перезагрузки мода.
int preference_file_value(const char* key)
{
    const std::string text = read_text(L"preferences.ini"), want = std::string("\n") + key + "=";
    const auto at = ("\n" + text).rfind(want);
    return at == std::string::npos ? -1 : std::atoi(("\n" + text).c_str() + at + want.size());
}
// Колёса и плохой интернет бота: поправили файл — действует через пару секунд.
void live_settings()
{
    static double next = 0;
    if (ctx.now < next) return;
    next = ctx.now + 2;
    const struct { const char* key; int* value; int fallback, most; } list[] = {
        {"coop_car_wheel_mode", &car_wheel_mode, 3, 3},
        {"coop_car_yaw_lead", &car_yaw_lead, 0, 150},
        {"coop_car_forward_flag", &car_forward_flag, 0, 1},
        {"coop_car_zero_angular", &car_zero_angular, 2, 2},
        {"coop_car_bot_collision", &car_bot_collision, 1, 1},
        {"coop_car_bot_exact", &car_bot_exact, 0, 1},
        {"coop_car_freeze", &car_bot_freeze, 0, 1},
        {"coop_car_wheel_radius_cm", &car_wheel_radius_cm, 34, 100},
        {"coop_net_delay", &net_delay, 0, 2000},
        {"coop_net_jitter", &net_jitter, 0, 1000}, {"coop_net_loss", &net_loss, 0, 90}};
    for (const auto& item : list) {
        const int written = preference_file_value(item.key);
        // Запоминаем: иначе следующее сохранение настроек модом стёрло бы вписанную строку.
        if (written >= 0 && written != preference(item.key, -1, -1, item.most)) remember(item.key, written);
        const int now = preference(item.key, item.fallback, 0, item.most);
        if (now != *item.value) mp_log(format("[LeoniX] mp setting: %s = %d", item.key, now));
        *item.value = now;
    }
}
double ride_watch_until = -1, ride_watch_at = 0;
int ride_seat = 0, ride_returns = 0;
// Кто где сидит в машине бота: ход посадки по журналу (5 с после «сесть»).
void bot_ride_watch()
{
    if (ctx.now > ride_watch_until || ctx.now < ride_watch_at) return;
    ride_watch_at = ctx.now + 0.5;
    const int member = bot_member();
    const auto it = member ? ghosts.find(member) : ghosts.end();
    if (it == ghosts.end() || !exists(it->second.car)) return;
    const Vehicle car = it->second.car;
    auto who = [&](int seat) {
        const Ped p = VEHICLE::GET_PED_IN_VEHICLE_SEAT(car, seat);
        return !exists(p) ? "empty" : p == ctx.ped ? "me" : p == it->second.ped ? "bot copy" : "someone";
    };
    mp_log(format("[LeoniX] mp ride: seats driver %s, 0 %s, 1 %s, 2 %s | me in car %d, passengers max %d", who(-1), who(0), who(1), who(2),
                  PED::IS_PED_IN_VEHICLE(ctx.ped, car, FALSE, FALSE, FALSE) ? 1 : 0, VEHICLE::GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS(car)));
}
// Камера, пока сидим у бота: игра ставит пассажиру вид изнутри, а переключить вид в этой сборке нечем — своя
// камера позади машины и чуть сверху. Поворачивает за машиной плавно (на зигзаге не мотает).
int ride_cam = -1;
float ride_cam_yaw = 0, ride_look_yaw = 0, ride_look_pitch = -0.2f;  // поворот мышью — от направления машины
bool ride_mouse_set = false;
float ride_game_yaw = 0, ride_game_pitch = 0;  // игровая камера в прошлом кадре
void ride_camera_stop()
{
    if (ride_cam < 0) return;
    CAM::SET_CAM_ACTIVE(ride_cam, FALSE);
    CAM::RENDER_SCRIPT_CAMS(FALSE, FALSE, 0, TRUE, FALSE, 0);
    CAM::DESTROY_CAM(ride_cam, FALSE);
    ride_cam = -1;
}
void ride_camera(Vehicle car)
{
    const Vector3 fw = ENTITY::GET_ENTITY_FORWARD_VECTOR(car);
    if (std::hypot(fw.x, fw.y) < 0.1f) return;
    const float car_yaw = std::atan2(-fw.x, fw.y);  // радианы, 0 — на север
    if (ride_cam < 0) {
        ride_cam = CAM::CREATE_CAMERA(hash_name("DEFAULT_SCRIPTED_CAMERA"), FALSE);
        if (ride_cam < 0) return;
        ride_cam_yaw = car_yaw;
        ride_look_yaw = 0, ride_look_pitch = -0.2f, ride_mouse_set = false;
        CAM::SET_CAM_ACTIVE(ride_cam, TRUE);
        CAM::RENDER_SCRIPT_CAMS(TRUE, FALSE, 0, TRUE, FALSE, 0);
        CAM::SET_CAM_FOV(ride_cam, 60.f);
        mp_log("[LeoniX] mp bot: ride camera behind the car");
    }
    // Мышь: игровая камера под нашей крутится мышью (а за машиной сама не поворачивает) — берём, на сколько она
    // повернулась за кадр, и добавляем к своему повороту. Курсор Windows не годится: игра держит его сама.
    const Vector3 look = CAM::GET_GAMEPLAY_CAM_ROT(2);
    const float look_yaw = look.z * game_angle_scale() / 57.29578f, look_pitch = look.x * game_angle_scale() / 57.29578f;
    if (std::isfinite(look_yaw) && std::isfinite(look_pitch)) {
        if (ride_mouse_set) {
            float turn = look_yaw - ride_game_yaw;
            while (turn > PI) turn -= 2 * PI;
            while (turn < -PI) turn += 2 * PI;
            if (std::fabs(turn) < 1.f) ride_look_yaw += turn;
            const float tilt = look_pitch - ride_game_pitch;
            if (std::fabs(tilt) < 1.f) ride_look_pitch = std::clamp(ride_look_pitch + tilt, -1.1f, 0.45f);
            while (ride_look_yaw > PI) ride_look_yaw -= 2 * PI;
            while (ride_look_yaw < -PI) ride_look_yaw += 2 * PI;
        }
        ride_game_yaw = look_yaw, ride_game_pitch = look_pitch, ride_mouse_set = true;
    }
    float gap = car_yaw - ride_cam_yaw;
    while (gap > PI) gap -= 2 * PI;
    while (gap < -PI) gap += 2 * PI;
    ride_cam_yaw += gap * std::min(1.f, std::clamp(ctx.dt, 0.f, 0.1f) * 3.f);
    const float view_yaw = ride_cam_yaw + ride_look_yaw, PITCH = ride_look_pitch;
    static double look_log_at = 0;
    if (ctx.now >= look_log_at) {
        look_log_at = ctx.now + 1;
        mp_log(format("[LeoniX] mp ride cam: mouse turn %.0f pitch %.0f deg (game camera %.0f %.0f)", ride_look_yaw * 57.29578f, ride_look_pitch * 57.29578f,
                      ride_game_yaw * 57.29578f, ride_game_pitch * 57.29578f));
    }
    constexpr float BACK = 7.5f, UP = 1.6f;
    const Vector3 at = position(car);
    // По лучу взгляда назад: смотрим вниз — камера выше, вверх — ниже (не ниже 0,5 м над машиной).
    const float flat = BACK * std::cos(PITCH), rise = std::max(0.5f, UP - BACK * std::sin(PITCH));
    const Vector3 eye = vec(at.x + std::sin(view_yaw) * flat, at.y - std::cos(view_yaw) * flat, at.z + rise);
    // Углы камеры — в тех же единицах, что у сущностей в этой сборке (радианы; см. coop_angles_calibrate).
    const float units = 57.29578f / game_angle_scale();
    CAM::SET_CAM_COORD(ride_cam, eye, FALSE);
    CAM::SET_CAM_ROT(ride_cam, vec(PITCH * units, 0, view_yaw * units), 2, FALSE);
}
// Каждый кадр, пока сидим у бота: игра вытащила — обратно на то же место; машины бота нет или мы умерли — конец.
void bot_ride_keep()
{
    if (!riding) return ride_camera_stop();
    const int member = bot_member();
    const auto it = member ? ghosts.find(member) : ghosts.end();
    if (it == ghosts.end() || !exists(it->second.car) || !exists(ctx.ped) || ENTITY::IS_ENTITY_DEAD(ctx.ped)) {
        riding = false;
        ride_camera_stop();
        mp_log("[LeoniX] mp bot: ride over (no bot car or we died)");
        return;
    }
    const Vehicle car = it->second.car;
    ride_camera(car);
    if (VEHICLE::GET_PED_IN_VEHICLE_SEAT(car, ride_seat) == ctx.ped) return;
    if (!VEHICLE::IS_VEHICLE_SEAT_FREE(car, ride_seat)) return;
    TASK::CLEAR_PED_TASKS_IMMEDIATELY(ctx.ped, FALSE, FALSE);
    PED::SET_PED_INTO_VEHICLE(ctx.ped, car, ride_seat);
    if (++ride_returns <= 5 || ride_returns % 100 == 0)
        mp_log(format("[LeoniX] mp bot: the game took us out of the bot's car, seated again (%d); driver copy re-seated %llu times so far",
                      ride_returns, static_cast<unsigned long long>(diag.driver_reseats)));
}
void bot_ride()
{
    ride_watch_until = ctx.now + 10, ride_watch_at = 0;
    const int member = bot_member();
    const auto it = member ? ghosts.find(member) : ghosts.end();
    if (it == ghosts.end() || !exists(it->second.car)) return notice("The bot is not in a car: start the test bot with the \"car\" program");
    const Vehicle car = it->second.car;
    if (riding || (exists(ctx.vehicle) && ctx.vehicle == car)) {
        riding = false;
        TASK::TASK_LEAVE_ANY_VEHICLE(ctx.ped, 0, 16);
        mp_log("[LeoniX] mp bot: we leave the bot's car");
        return notice("Getting out of the bot's car");
    }
    for (const int seat : {1, 2, 0})  // сзади: с переднего игра пересаживает персонажа к рулю
        if (VEHICLE::IS_VEHICLE_SEAT_FREE(car, seat)) {
            PED::SET_PED_INTO_VEHICLE(ctx.ped, car, seat);
            riding = true, ride_seat = seat, ride_returns = 0;
            mp_log(format("[LeoniX] mp bot: we ride in the bot's car copy, seat %d", seat));
            return notice("You are a passenger in the bot's car");
        }
    notice("There is no free seat in the bot's car");
}
Vector3 bot_offset(float x, float y) { return vec(bot.anchor.x + x, bot.anchor.y + y, bot.anchor.z); }
float flat_distance(Vector3 a, Vector3 b) { return std::hypot(a.x - b.x, a.y - b.y); }
void bot_clear_entities()
{
    erase(bot.car);
    erase(bot.ped);
    bot.truth.clear();
    bot.car_prev_at = -1;
}

void bot_flush_stats()
{
    const auto& s = bot.stats;
    if (s.frames > 0) {
        const double n = static_cast<double>(s.frames);
        const double moving = static_cast<double>(std::max<uint64_t>(s.moving, 1));
        mp_log(format("[LeoniX] mp bot: %s%s path %.2f m (max %.2f, over %llu) lag %.0f ms (target %.0f ms %.2f m) now %.2f m frames %llu legs copy %.0f%% bot %.0f%% of %llu jerks %llu (max %.2f m) twists %llu (max %.0f deg) shakes %llu (max %.2f m)",
                      bot_phase_name(bot.phase), bot.phase == BotPhase::Car && bot.car_mode == 2 ? " (we drive)" : "", s.path_sum / n, s.path_max, static_cast<unsigned long long>(s.over), s.lag_sum / n * 1000,
                      s.aim_lag_sum / n * 1000, s.aim_path_sum / n,
                      s.now_sum / n, static_cast<unsigned long long>(s.frames), 100.0 * static_cast<double>(s.copy_legs) / moving,
                      100.0 * static_cast<double>(s.bot_legs) / moving, static_cast<unsigned long long>(s.moving),
                      static_cast<unsigned long long>(s.jerks), s.jerk_max, static_cast<unsigned long long>(s.twists), s.twist_max,
                      static_cast<unsigned long long>(s.shakes), s.shake_max));
        if (send_reports)
            link.report(format("B phase=%s frames=%llu path=%.3f path_max=%.2f over=%llu lag=%.0f now=%.2f set=%u", bot_phase_name(bot.phase),
                               static_cast<unsigned long long>(s.frames), s.path_sum / n, s.path_max, static_cast<unsigned long long>(s.over),
                               s.lag_sum / n * 1000, s.now_sum / n, coop::tuning_set()));
        if (s.speed_asked > 0)
            mp_log(format("[LeoniX] mp bot: car speed asked %.1f real %.1f (moved %.1f) target %.1f bot %.1f (moved %.1f) m/s",
                          s.speed_asked / n, s.speed_real / n, s.speed_moved / n, s.speed_target / n, s.speed_bot / n, s.speed_bot_moved / n));
        bot.summary = format("%s: error %.2f m, lag %.0f ms", bot_phase_text(bot.phase).c_str(), s.path_sum / n, s.lag_sum / n * 1000);
    }
    bot.stats = {};
    bot.stats_at = ctx.now;
}

void bot_start()
{
    if (!ctx.ready || !exists(ctx.ped)) return notice("The character has not loaded yet");
    std::string host;
    uint16_t port = 0;
    if (!coop::parse_server(server_address, &host, &port)) return notice("Set the server address first");
    const auto status = link.status();
    bot = {};
    ++bot_generation;
    bot.wanted = true;
    bot.started = bot.phase_at = bot.stats_at = ctx.now;
    bot.phase = bot_program == 3 ? BotPhase::Target : bot_program == 2 ? BotPhase::Car : BotPhase::Probe;  // пешком сначала — какие команды ходьбы игра выполняет
    bot.point = bot_program >= 2 ? 0 : -1;
    bot.target_set = false;
    bot.anchor = position(ctx.ped);
    bot.own_model = model_of(ctx.ped);
    bot.model = bot_model();
    bot.car_model = exists(ctx.vehicle) ? model_of(ctx.vehicle) : last_car_model;
    if (!bot.car_model) bot.car_model = model_key("sultan");  // не сидел в машине — обычный седан из каталога
    route_load();
    if (!bot_route.empty()) bot.car_model = bot_route_model;  // повторяем запись на той же машине
    alignas(16) uint64_t held[2]{};
    if (WEAPON::GET_CURRENT_PED_WEAPON(ctx.ped, reinterpret_cast<Any>(held), 0, FALSE) && held[0] && held[0] <= UINT32_MAX &&
        WEAPON::IS_WEAPON_VALID(static_cast<Hash>(held[0])))
        bot.weapon = static_cast<uint32_t>(held[0]);
    mp_log(format("[LeoniX] mp bot: start, car model %llx, weapon %x", static_cast<unsigned long long>(bot.car_model), bot.weapon));
    if (status.state == coop::State::Online && status.session != coop::PUBLIC_SESSION) return notice("The test bot is joining your session…");
    // Из общей игры (или без подключения) — своя закрытая сессия со случайным паролем: бота никто не увидит.
    bot.from_public = status.session == coop::PUBLIC_SESSION || stay_public;
    bot.made_session = true;
    bot.saved_password = password;
    password = format("%08x%08x", std::random_device{}(), std::random_device{}());
    if (nickname.empty()) nickname = "Player";
    create_retries = 0;
    connect(true, random_session(), true);
    notice("Test bot: own session, other players will not see it");
}

void bot_stop()
{
    if (!bot.wanted) return;
    bot_flush_stats();
    bot_clear_entities();
    bot_queue.clear();
    bot_link.stop();
    const bool from_public = bot.from_public, made = bot.made_session;
    const auto saved = bot.saved_password;
    bot = {};
    ++bot_generation;
    if (made) {
        password = saved;
        if (from_public) {
            password = public_password;
            connect(true, coop::PUBLIC_SESSION, true);
        } else leave();
    }
    notice("Test bot stopped");
}

void bot_spawn()
{
    if (bot.spawning || ctx.now < bot.retry_at || busy()) return;
    bot.retry_at = ctx.now + 5;
    bot.spawning = true;
    const uint64_t key = bot.model;
    const uint32_t weapon = bot.weapon, generation = bot_generation;
    const Vector3 at = bot_offset(3, 0);
    post("Co-op: test bot", [key, weapon, generation, at] {
        if (generation == bot_generation) bot.spawning = false;
        if (!model_load(key, 2)) return mp_log(format("[LeoniX] mp bot: model %llx did not load", static_cast<unsigned long long>(key)));
        Entity created;
        const bool made = spawnPed(key, at, 0.f, &created) != FALSE;
        vh::invoke<void>(0xD742B065B5269106ull, key);
        if (!made || !exists(created)) return;
        if (generation != bot_generation || !bot.wanted || exists(bot.ped) || task_cancelled()) return erase(created);
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(created, TRUE, TRUE);
        ENTITY::SET_ENTITY_INVINCIBLE(created, TRUE);
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(created, TRUE);
        bot.ped = created;
        bot.task_at = 0;
        if (!weapon) return;
        give_inventory_item(created, weapon, 0);
        for (int i = 0; i < 30 && !task_cancelled() && exists(created) && !WEAPON::IS_PED_CARRYING_WEAPON(created, weapon); ++i) WAIT(0);
        if (!task_cancelled() && exists(created) && WEAPON::IS_PED_CARRYING_WEAPON(created, weapon))
            WEAPON::SET_CURRENT_PED_WEAPON(created, weapon, TRUE, 0, FALSE, FALSE, 0);
    });
}

void bot_spawn_car()
{
    if (bot.car_spawning || ctx.now < bot.retry_at || busy()) return;
    bot.retry_at = ctx.now + 5;
    bot.car_spawning = true;
    const uint64_t key = bot.car_model;
    const uint32_t generation = bot_generation;
    // Машина — в 8 м перед игроком, куда он смотрит: там обычно свободно, и её видно. Дорогу водитель игры найдёт
    // сам. (Поиск ближайшей дороги игры, GET_CLOSEST_VEHICLE_NODE_WITH_HEADING, в этой сборке роняет игру.)
    const Vector3 me = position(ctx.ped);
    const float heading = game_heading(ctx.ped), turn = heading / 57.29578f;
    const Vector3 at = vec(me.x - std::sin(turn) * 8.f, me.y + std::cos(turn) * 8.f, me.z + 0.5f);
    mp_log(format("[LeoniX] mp bot: car spawn 8 m in front of the player at %.0f %.0f", at.x, at.y));
    post("Co-op: bot's car", [key, generation, at, heading] {
        if (generation == bot_generation) bot.car_spawning = false;
        if (!model_load(key, 1)) return;
        Entity created;
        const bool made = spawnVehicle(key, at, to_game_angle(heading), &created) != FALSE;
        vh::invoke<void>(0xD742B065B5269106ull, key);
        if (!made || !exists(created)) return;
        if (generation != bot_generation || !bot.wanted || bot.phase != BotPhase::Car || exists(bot.car) || task_cancelled())
            return erase(created);
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(created, TRUE, TRUE);
        ENTITY::SET_ENTITY_INVINCIBLE(created, TRUE);
        VEHICLE::SET_VEHICLE_ENGINE_ON(created, TRUE, TRUE, FALSE);
        bot.car = created;
        bot.car_mode = 0;
        bot.car_tasked = false;
        bot.car_retried = false;
        bot.car_check = at;
        bot.car_check_at = ctx.now + 8;
        bot.cruise = 0;
        bot.car_yaw = heading;
        bot.car_speed = 0;
        bot.car_prev_at = -1;
        bot.route_set = false;
    });
}

void bot_next_phase()
{
    bot_flush_stats();
    int next = static_cast<int>(bot.phase);
    for (int i = 0; i < static_cast<int>(BotPhase::Count); ++i) {
        next = (next + 1) % static_cast<int>(BotPhase::Count);
        if (!bot_phase_skipped(static_cast<BotPhase>(next))) break;
    }
    // Снова машина — едет дальше без пересадки; застряла (ведём сами) — новая возле игрока.
    if (exists(bot.car) && (next != static_cast<int>(BotPhase::Car) || bot.car_mode == 2)) {
        erase(bot.car);
        if (exists(bot.ped)) {
            TASK::CLEAR_PED_TASKS(bot.ped, TRUE, FALSE);
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(bot.ped, bot_offset(3, 0), FALSE, FALSE, FALSE, 0.f);
        }
        bot.truth.clear();
    }
    bot.phase = static_cast<BotPhase>(next);
    bot.phase_at = ctx.now;
    bot.point = 0;
    bot.task_at = bot.stand_until = 0;
    bot.aiming = false;
    mp_log(format("[LeoniX] mp bot: phase %s", bot_phase_name(bot.phase)));
}

void bot_go(Vector3 goal, float pace)
{
    if (ctx.now < bot.task_at) return;
    TASK::TASK_GO_TO_COORD_ANY_MEANS(bot.ped, goal, pace, Entity{}, FALSE, 0, 0.f);
    bot.task_at = ctx.now + 2;
}



// ---- Запись поездки (F9) ----
// F9 за рулём — начать, ещё раз — закончить. Запись лежит в car_route.txt рядом с настройками; тестовый бот,
// если она есть, повторяет её по кругу вместо своего овала (coop_bot_route=0 — снова овал).
constexpr double ROUTE_MIN = 10, ROUTE_MAX = 600;
struct Recording {
    bool on = false;
    double started = 0;
    uint64_t model = 0;
    float meters = 0;
    std::vector<coop::RoutePoint> points;
} recording;
void route_stop(const char* why)
{
    if (!recording.on) return;
    recording.on = false;
    const double seconds = recording.points.empty() ? 0 : recording.points.back().t;
    if (seconds < ROUTE_MIN) {
        notice("Route not saved: drive for at least 10 seconds");
    } else if (!write_text(ROUTE_FILE, coop::route_text(recording.model, recording.points))) {
        notice("Route not saved: could not write the file");
    } else {
        notice(format("Route saved: %d s, %d m", static_cast<int>(seconds), static_cast<int>(recording.meters)));
    }
    mp_log(format("[LeoniX] mp route: recording ended (%s), %.0f s, %.0f m, %zu points", why, seconds, recording.meters, recording.points.size()));
    recording.points.clear();
}

// Каждый кадр: клавиша, очередная точка и красный значок записи вверху экрана.
void route_tick()
{
    const bool driving = exists(ctx.vehicle) && VEHICLE::GET_PED_IN_VEHICLE_SEAT(ctx.vehicle, -1) == ctx.ped;
    if (key_pressed(VK_F9) && !menu_open()) {
        if (recording.on) return route_stop("F9");
        if (!driving) return notice("Get behind the wheel, then press F9 to record");
        recording = {};
        recording.on = true;
        recording.started = motion_clock();
        recording.model = model_of(ctx.vehicle);
        notice("Recording your route. Press F9 to stop");
        mp_log("[LeoniX] mp route: recording started");
    }
    if (!recording.on) return;
    if (!driving || model_of(ctx.vehicle) != recording.model) return route_stop("left the car");
    const Vector3 at = position(ctx.vehicle), rotation = game_rotation(ctx.vehicle);
    coop::RoutePoint point;
    point.t = motion_clock() - recording.started;
    point.pos[0] = at.x, point.pos[1] = at.y, point.pos[2] = at.z;
    point.rot[0] = rotation.x, point.rot[1] = rotation.y, point.rot[2] = rotation.z;
    if (!recording.points.empty()) {
        const auto& last = recording.points.back();
        if (point.t <= last.t + 0.001) return;
        recording.meters += std::hypot(point.pos[0] - last.pos[0], point.pos[1] - last.pos[1]);
    }
    recording.points.push_back(point);
    if (point.t >= ROUTE_MAX) return route_stop("10 minutes");
    const int seconds = static_cast<int>(point.t);
    const std::string label = format("REC %02d:%02d   %d m   F9 - stop", seconds / 60, seconds % 60, static_cast<int>(recording.meters));
    drawRect(.38f, .035f, .24f, .042f, 0x0A0E18D0);
    if (seconds % 2 == 0 || point.t - seconds < .6) {
        int width = 0, height = 0;
        getOverlaySize(&width, &height);
        const float aspect = width > 0 ? static_cast<float>(height) / static_cast<float>(width) : .5625f;
        drawEllipse(.39f, .047f, .018f * aspect, .018f, .001f, 0xFF3B4EFF, TRUE);
    }
    drawText(label.c_str(), .51f, .045f, .021f, 0xFFFFFFFF, 1);
}

// Follow the same route with physics when nearby; exact coordinate playback is an opt-in benchmark.
void bot_follow_route(Vector3 at, Vector3 rotation, float dt)
{
    const Vector3 current = position(bot.car);
    const double now = motion_clock();
    const double elapsed = now - bot.route_sample_at;
    if (bot.route_sampled && elapsed > .001 && elapsed <= coop::DRIVE_STEP_MAX) {
        const float sample_dt = static_cast<float>(elapsed);
        bot.route_actual_vel[0] = (current.x-bot.route_sample_pos.x)/sample_dt;
        bot.route_actual_vel[1] = (current.y-bot.route_sample_pos.y)/sample_dt;
        bot.route_actual_vel[2] = (current.z-bot.route_sample_pos.z)/sample_dt;
    } else for (int i = 0; i < 3; ++i) bot.route_actual_vel[i] = bot.car_vel[i];
    bot.route_beyond = coop::car_beyond_physics(bot.route_beyond, distance(at, position(ctx.ped)));
    const bool exact = bot.route_exact || bot.route_frozen || bot.route_beyond;
    const float target[3] = {at.x, at.y, at.z}, here[3] = {current.x, current.y, current.z};
    coop::DriveCommand command;
    if (exact) {
        bot.route_drive = {};
        command.place = true;
        for (int i = 0; i < 3; ++i) command.velocity[i] = bot.car_vel[i];
    } else command = coop::car_drive(bot.route_drive, target, bot.car_vel, here, ctx.now, dt);
    if (command.place) {
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(bot.car, at, FALSE, FALSE, FALSE, 0.f);
        for (int i = 0; i < 3; ++i) bot.route_actual_vel[i] = command.velocity[i];
    }
    const bool grounded = VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(bot.car) != FALSE;
    const float yaw_rate = bot.route_yaw_set ? coop::wheel_angle_delta(rotation.z - bot.route_last_yaw)/57.29578f/dt : 0.f;
    bot.route_last_yaw = rotation.z;
    bot.route_yaw_set = true;
    if (!command.rest || command.place) {
        orient_car(bot.car, rotation, command.place, grounded);
        const auto plan = apply_car_motion(bot.car, command.velocity, rotation.z, grounded, exact);
        bot.wheel_motion.step(plan.speed, yaw_rate, dt, static_cast<float>(car_wheel_radius_cm) * .01f);
        wheel_note(plan, bot.wheel_motion, true);
        VEHICLE::SET_VEHICLE_STEER_BIAS(bot.car, bot.wheel_motion.steer);
    } else if (bot.wheel_motion.omega != 0.f || bot.wheel_motion.steer != 0.f) {
        stop_car_motion(bot.car);
        bot.wheel_motion.stop();
    }
    bot.route_sample_pos = command.place ? at : current;
    bot.route_sample_at = now;
    bot.route_sampled = true;
    bot.car_prev = bot.route_sample_pos;
    bot.car_prev_at = ctx.now;
}

// Бот повторяет запись.
// Где машина тестового бота на самом деле — в тот же миг и по тем же часам, что строка D о её копии:
//   T <мс UTC> <участник-бот> x y z курс скорость
std::string bot_truth_line(unsigned long long t)
{
    const int member = bot_member();
    if (!member || !exists(bot.car)) return {};
    const Vector3 at = position(bot.car);
    return format("T %llu %d %.2f %.2f %.2f %.1f %.1f\n", t, member, at.x, at.y, at.z, game_rotation(bot.car).z,
                  std::hypot(bot.car_vel[0], bot.car_vel[1]));
}
void bot_replay_route()
{
    const double length = bot_route.back().t;
    if (!bot.route_set || motion_clock() - bot.route_t0 >= length) {
        // Начало или новый круг: машина переносится в первую точку, замеры эти 2 с не считаются.
        bot.route_t0 = motion_clock();
        bot.route_set = true;
        bot.route_drive = {};
        bot.route_beyond = false;
        bot.route_sampled = bot.route_yaw_set = false;
        bot.wheel_motion = {};
        bot.stats_skip_until = ctx.now + 2;
        bot.truth.clear();
        mp_log(format("[LeoniX] mp bot: replaying your route, %.0f s", length));
    }
    const auto point = coop::route_at(bot_route, motion_clock() - bot.route_t0, bot.car_vel);
    const Vector3 at = vec(point.pos[0], point.pos[1], point.pos[2]);
    bot.car_yaw = point.rot[2];
    bot.car_speed = std::hypot(bot.car_vel[0], bot.car_vel[1]);
    const float dt = std::clamp(static_cast<float>(bot.route_sampled ? motion_clock() - bot.route_sample_at : ctx.dt), .001f, coop::DRIVE_STEP_MAX);
    bot_follow_route(at, vec(point.rot[0], point.rot[1], point.rot[2]), dt);
}

// Маршрут бота: овал 110×70 м, физическое следование цели; точное воспроизведение координатами — настройка для стенда.
// Скорость цели 4–8 м/с за 24 с; высота берётся по земле.
bool route_ground(Vector3 at, float* z)
{
    alignas(16) float result[4]{}, normal[4]{};
    if (!MISC::GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD(vec(at.x, at.y, at.z + 3.f), reinterpret_cast<Any>(result), reinterpret_cast<Any>(normal)))
        return false;
    *z = result[0];
    return std::isfinite(*z) && std::fabs(*z - at.z) < 15.f;
}

void bot_drive_car()
{
    if (PED::GET_VEHICLE_PED_IS_USING(bot.ped, FALSE) != bot.car) PED::SET_PED_INTO_VEHICLE(bot.ped, bot.car, -1);
    // По умолчанию не замораживаем: замороженной машине игра не крутит колёса.
    const bool freeze = car_bot_freeze != 0, collision = car_bot_collision != 0, exact = car_bot_exact != 0;
    if (bot.route_car != bot.car || bot.route_frozen != freeze || bot.route_collision != collision || bot.route_exact != exact) {
        ENTITY::FREEZE_ENTITY_POSITION(bot.car, freeze ? TRUE : FALSE);
        ENTITY::SET_ENTITY_COLLISION(bot.car, collision ? TRUE : FALSE, collision ? TRUE : FALSE, FALSE);
        bot.route_car = bot.car;
        bot.route_frozen = freeze;
        bot.route_collision = collision;
        bot.route_exact = exact;
        bot.route_drive = {};
        bot.route_beyond = false;
        bot.route_sampled = bot.route_yaw_set = false;
        bot.wheel_motion = {};
        VEHICLE::SET_VEHICLE_ENGINE_ON(bot.car, TRUE, TRUE, FALSE);
    }
    if (!bot_route.empty()) return bot_replay_route();
    constexpr float A = 55.f, B = 35.f;
    const float dt = std::clamp(static_cast<float>(bot.route_sampled ? motion_clock() - bot.route_sample_at : ctx.dt), .001f, coop::DRIVE_STEP_MAX);
    if (!bot.route_set) {
        const Vector3 me = position(ctx.ped);
        bot.route_turn = game_heading(ctx.ped) / 57.29578f;
        const float fx = -std::sin(bot.route_turn), fy = std::cos(bot.route_turn);
        bot.route_center = vec(me.x + fx * (B + 12.f), me.y + fy * (B + 12.f), me.z);  // ближний край овала — в 12 м от игрока
        bot.route_theta = -1.5707963f;  // ближняя точка
        bot.route_z = me.z;
        bot.route_t0 = motion_clock();
        bot.route_set = true;
        bot.stats_skip_until = ctx.now + 2;
        mp_log(format("[LeoniX] mp bot: car route, zigzag along an oval %.0fx%.0f m around %.0f %.0f", 2 * A, 2 * B, bot.route_center.x, bot.route_center.y));
    }
    const double t = motion_clock() - bot.route_t0;
    bot.car_speed = 6.f + 2.f * static_cast<float>(std::sin(t * 6.2831853 / 24.0 - 1.5707963));  // 4…8 м/с (15–30 км/ч)
    // Овал в своих осях: x — поперёк взгляда игрока, y — вдоль.
    const float c = std::cos(bot.route_turn), sn = std::sin(bot.route_turn);
    auto world = [&](float x, float y) { return vec(x * c - y * sn, x * sn + y * c, 0.f); };
    // Зигзаг: по овалу, но машина виляет поперёк него на ±W м, WAVES волн за круг (целое — круг замыкается).
    constexpr float W = 6.f, WAVES = 9.f;
    auto path = [&](float th) {
        const float ox = A * std::cos(th), oy = B * std::sin(th);
        const float tx = -A * std::sin(th), ty = B * std::cos(th), tl = std::max(std::hypot(tx, ty), 1e-3f);
        const float side = W * std::sin(th * WAVES);  // нормаль овала наружу: (ty, -tx)
        return world(ox + ty / tl * side, oy - tx / tl * side);
    };
    auto path_rate = [&](float th) {  // м на радиан параметра
        const Vector3 a = path(th - 0.001f), b = path(th + 0.001f);
        return std::max(std::hypot(b.x - a.x, b.y - a.y) / 0.002f, 1.f);
    };
    bot.route_theta += bot.car_speed * dt / path_rate(bot.route_theta);
    if (bot.route_theta > 6.2831853f) bot.route_theta -= 6.2831853f;
    const Vector3 offset = path(bot.route_theta);
    const Vector3 ahead = path(bot.route_theta + 0.002f);
    const float tx = ahead.x - offset.x, ty = ahead.y - offset.y, tl = std::max(std::hypot(tx, ty), 1e-6f);
    const Vector3 dir = vec(tx / tl, ty / tl, 0.f);
    Vector3 at = vec(bot.route_center.x + offset.x, bot.route_center.y + offset.y, bot.route_z);
    float ground = 0;
    const float z_before = bot.route_z;
    if (route_ground(at, &ground)) bot.route_z += (ground + 0.6f - bot.route_z) * std::min(1.f, dt * 6.f);
    at.z = bot.route_z;
    bot.car_vel[0] = dir.x * bot.car_speed, bot.car_vel[1] = dir.y * bot.car_speed, bot.car_vel[2] = (bot.route_z - z_before) / dt;
    bot.car_yaw = heading_of(dir.x, dir.y);
    bot_follow_route(at, vec(0, 0, bot.car_yaw), dt);
}

void bot_move()
{
    if (ctx.now - bot.phase_at > bot_phase_length(bot.phase)) bot_next_phase();
    const Vector3 here = position(bot.ped);
    const int k = bot.point;
    bot.aiming = false;
    switch (bot.phase) {
    case BotPhase::Walk:
    case BotPhase::Run: {
        const float angle = static_cast<float>(k % 8) * 0.7853982f;
        const Vector3 goal = bot_offset(std::cos(angle) * 10.f, std::sin(angle) * 10.f);
        if (flat_distance(here, goal) < 1.5f) ++bot.point, bot.task_at = 0;
        bot_go(goal, bot.phase == BotPhase::Walk ? 1.f : 2.f);
        break;
    }
    case BotPhase::Sprint: {
        const int j = k % 16;
        const float x = j < 8 ? -12.f + static_cast<float>(j) * 3.4f : 12.f - static_cast<float>(j - 8) * 3.4f;
        const Vector3 goal = bot_offset(x, k % 2 ? 3.5f : -3.5f);
        if (flat_distance(here, goal) < 1.5f) ++bot.point, bot.task_at = 0;
        bot_go(goal, 3.f);
        break;
    }
    case BotPhase::Stops: {
        if (ctx.now < bot.stand_until) break;
        const Vector3 goal = bot_offset(k % 2 ? 10.f : -10.f, k % 4 < 2 ? 0.f : 6.f);
        if (flat_distance(here, goal) < 1.5f) {
            ++bot.point;
            bot.task_at = 0;
            bot.stand_until = ctx.now + 1.5;
            TASK::TASK_STAND_STILL(bot.ped, 1500);
            break;
        }
        bot_go(goal, 2.f);
        break;
    }
    case BotPhase::Target: {
        // Мишень: бот бегает поперёк взгляда игрока в 14 м перед ним, от края до края 16 м, то шагом, то бегом, то
        // рывком, иногда замирая. Игрок ушёл от линии дальше 10 м — линия переезжает к нему.
        const Vector3 me = position(ctx.ped);
        if (!bot.target_set || flat_distance(me, bot.target_from) > 10.f) {
            const float turn = game_heading(ctx.ped) / 57.29578f;
            bot.target_from = me;
            bot.target_center = vec(me.x - std::sin(turn) * 14.f, me.y + std::cos(turn) * 14.f, me.z);
            bot.target_side = vec(std::cos(turn), std::sin(turn), 0);
            bot.target_set = true;
            bot.task_at = 0;
        }
        if (ctx.now < bot.stand_until) break;
        static const float spots[] = {-8.f, 5.f, -2.f, 8.f, -6.f, 1.f, 7.f, -8.f, 3.f};
        const float x = spots[k % 9];
        const Vector3 goal = vec(bot.target_center.x + bot.target_side.x * x, bot.target_center.y + bot.target_side.y * x, bot.target_center.z);
        if (flat_distance(here, goal) < 1.2f) {
            ++bot.point;
            bot.task_at = 0;
            if (k % 3 == 2) {
                bot.stand_until = ctx.now + 1.2;
                TASK::TASK_STAND_STILL(bot.ped, 1200);
            }
            break;
        }
        bot_go(goal, static_cast<float>(1 + (k / 2) % 3));
        break;
    }
    case BotPhase::Shoot: {
        if (bot.task_at == 0) {
            TASK::CLEAR_PED_TASKS(bot.ped, TRUE, FALSE);
            TASK::TASK_STAND_STILL(bot.ped, -1);
            bot.task_at = 1;
        }
        // Цель ходит по кругу в 15 м от бота: он стреляет и разворачивается, в сторону от игрока не целясь специально.
        const float angle = static_cast<float>(ctx.now - bot.phase_at) * 0.6f;
        bot.aim = vec(here.x + std::cos(angle) * 15.f, here.y + std::sin(angle) * 15.f, here.z - 0.5f);
        bot.aiming = true;
        set_game_heading(bot.ped, heading_of(bot.aim.x - here.x, bot.aim.y - here.y));
        if (ctx.now - bot.shot_at >= 0.25) {
            bot.shot_at = ctx.now;
            ++bot.shots;
            Vector3 muzzle = here;
            muzzle.z += 0.5f;
            MISC::SHOOT_SINGLE_BULLET_BETWEEN_COORDS_IGNORE_ENTITY(muzzle, bot.aim, 0, TRUE, bot.weapon, bot.ped, TRUE, -1.f, FALSE, bot.ped, Entity{});
        }
        break;
    }
    case BotPhase::Car:
        if (!exists(bot.car)) bot_spawn_car();
        else bot_drive_car();
        break;
    case BotPhase::Probe: {
        // По 4 с на каждый способ заставить прохожего идти: сколько он прошёл и шли ли ноги. Итог — в журнал.
        static const char* methods[] = {"any_means run", "any_means walk", "any_means p4", "go_to_entity", "follow_offset", "wander", "straight"};
        const int method = std::min(static_cast<int>((ctx.now - bot.phase_at) / 4), 6);
        if (method != bot.point) {
            if (bot.point >= 0 && bot.probe_frames > 0)
                mp_log(format("[LeoniX] mp bot probe %s: moved %.1f m, speed %.1f, walking %d%% running %d%%", methods[bot.point],
                              flat_distance(here, bot.probe_from), bot.probe_speed / static_cast<float>(bot.probe_frames),
                              100 * bot.probe_walk / bot.probe_frames, 100 * bot.probe_run / bot.probe_frames));
            bot.point = method;
            bot.probe_from = here;
            bot.probe_frames = bot.probe_walk = bot.probe_run = 0;
            bot.probe_speed = 0;
            TASK::CLEAR_PED_TASKS(bot.ped, TRUE, FALSE);
            const Vector3 goal = vec(here.x + (method % 2 ? -12.f : 12.f), here.y, here.z);
            switch (method) {
            case 0: TASK::TASK_GO_TO_COORD_ANY_MEANS(bot.ped, goal, 2.f, Entity{}, FALSE, 0, 0.f); break;
            case 1: TASK::TASK_GO_TO_COORD_ANY_MEANS(bot.ped, goal, 1.f, Entity{}, FALSE, 0, 0.f); break;
            case 2: TASK::TASK_GO_TO_COORD_ANY_MEANS(bot.ped, goal, 2.f, Entity{}, TRUE, 0, 0.f); break;
            case 3: TASK::TASK_GO_TO_ENTITY(bot.ped, ctx.ped, -1, 1.5f, 2.f); break;
            case 4: TASK::TASK_FOLLOW_TO_OFFSET_OF_ENTITY(bot.ped, ctx.ped, vec(0, 6, 0), 2.f, -1, 1.f, TRUE, FALSE, FALSE, FALSE, FALSE); break;
            case 5: TASK::TASK_WANDER_STANDARD(bot.ped, 10.f, 10); break;
            default: TASK::TASK_GO_STRAIGHT_TO_COORD(bot.ped, goal.x, goal.y, goal.z, 2.f, 20000, 0, 0, 40000.f, 0.f, 0); break;
            }
        }
        ++bot.probe_frames;
        bot.probe_speed += ENTITY::GET_ENTITY_SPEED(bot.ped);
        if (TASK::IS_PED_WALKING(bot.ped)) ++bot.probe_walk;
        if (TASK::IS_PED_RUNNING(bot.ped) || TASK::IS_PED_SPRINTING(bot.ped)) ++bot.probe_run;
        break;
    }
    case BotPhase::Count: break;
    }
}

coop::PlayerState bot_state()
{
    coop::PlayerState state;
    state.nick = tr("Bot");
    state.flags = coop::FLAG_READY;
    state.ped_model = bot.model;
    const auto point = position(bot.ped);
    state.pos[0] = point.x, state.pos[1] = point.y, state.pos[2] = point.z;
    state.heading = game_heading(bot.ped);
    state.speed = ENTITY::GET_ENTITY_SPEED(bot.ped);
    if (exists(bot.car) && PED::GET_VEHICLE_PED_IS_USING(bot.ped, FALSE) == bot.car) {
        state.flags |= coop::FLAG_VEHICLE | coop::FLAG_DRIVER;
        state.car_model = bot.car_model;
        const auto car = position(bot.car);
        const auto rotation = game_rotation(bot.car);
        state.car_pos[0] = car.x, state.car_pos[1] = car.y, state.car_pos[2] = car.z;
        state.car_rot[0] = rotation.x, state.car_rot[1] = rotation.y, state.car_rot[2] = rotation.z;
        for (int i = 0; i < 3; ++i) state.car_vel[i] = std::clamp(bot.route_sampled ? bot.route_actual_vel[i] : bot.car_vel[i], -250.f, 250.f);
        state.seat = -1;
    }
    return state;
}

// Плохой интернет бота: часть пакетов теряется, остальные уходят с задержкой, из-за разброса — и не по порядку.
void bot_net_send(const std::string& data)
{
    static std::minstd_rand random{12345};
    ++bot_sent;
    if (net_loss > 0 && static_cast<int>(random() % 100) < net_loss) { ++bot_lost; return; }
    if (net_delay <= 0 && net_jitter <= 0) return bot_link.send(data, true);
    const int spread = net_jitter > 0 ? static_cast<int>(random() % static_cast<unsigned>(2 * net_jitter + 1)) - net_jitter : 0;
    bot_queue.push_back({ctx.now + std::max(0, net_delay + spread) / 1000.0, data});
}
void bot_net_flush()
{
    for (auto it = bot_queue.begin(); it != bot_queue.end();) {
        if (it->at > ctx.now) { ++it; continue; }
        bot_link.send(it->data, true);
        it = bot_queue.erase(it);
    }
}

void bot_send(const coop::Status& own)
{
    bot_net_flush();
    const double fastest = 1.0 / coop::tuned(coop::TUNE_NEAR_RATE);
    if (coop::send_due(ctx.now, bot.send_at, fastest, ctx.dt)) {
        bot.send_at = coop::send_mark(ctx.now, bot.send_at, fastest);
        auto state = bot_state();
        const bool changed = bot.sent_at < 0 || bot.aiming || coop::state_changed(state, bot.last_sent);
        const double interval = coop::send_interval(0, changed);
        if (bot.sent_at < 0 || coop::send_due(ctx.now, bot.sent_at, interval, ctx.dt)) {
            state.sent_ms = static_cast<uint32_t>(motion_clock() * 1000);
            const bool key = bot.sent_at < 0 || ctx.now >= bot.key_at || coop::needs_key(state, bot.last_sent);
            if (key) bot.key_at = ctx.now + 1;
            bot_net_send(coop::encode_compact(state, key));
            bot.sent_at = coop::send_mark(ctx.now, bot.sent_at, interval);
            bot.last_sent = state;
            coop::BodyState body;
            body.weapon = bot.weapon;
            body.shots = bot.shots;
            body.health = static_cast<uint8_t>(std::clamp(bot.health / 2, 0, 100));
            if (bot.dead_until > ctx.now) body.flags = coop::BODY_DEAD, body.health = 0;
            if (bot.aiming && !(body.flags & coop::BODY_DEAD)) {
                body.flags = coop::BODY_AIM | coop::BODY_SHOOT;
                body.aim[0] = bot.aim.x, body.aim[1] = bot.aim.y, body.aim[2] = bot.aim.z;
            }
            bot_net_send(coop::encode_body(body));
        }
    }
    if (ctx.now >= bot.ping_at && own.rtt >= 0) {
        bot.ping_at = ctx.now + 2;
        bot_link.send(coop::encode_ping(own.rtt));
    }
}

// Раз в кадр, до копий: бот входит в сессию, появляется, движется по программе и шлёт свои кадры.
void bot_tick(const coop::Status& status)
{
    if (exists(ctx.vehicle)) last_car_model = model_of(ctx.vehicle);
    // Запуск бота без меню (для замеров): coop_bot_autostart=1 в настройках — один раз, флаг сразу сбрасывается.
    if (!bot.wanted && ctx.ready && status.state == coop::State::Online && preference("coop_bot_autostart", 0, 0, 1)) {
        remember("coop_bot_autostart", 0);
        bot_start();
    }
    if (bot_resume && !launcher_pending && ctx.ready && status.state == coop::State::Online && status.session != coop::PUBLIC_SESSION) {
        bot_resume = false;
        bot_start();
        bot.from_public = bot_resume_public;
        bot.made_session = bot_resume_made;
        bot.saved_password = bot_resume_password;
    }
    if (!bot.wanted) return;
    if (status.state != coop::State::Online) return;
    if (status.session == coop::PUBLIC_SESSION) {
        // Игрок сам вернулся в общую игру: бот там не нужен.
        if (ctx.now - bot.started > 5) {
            bot.made_session = false;
            bot_stop();
        }
        return;
    }
    const auto own = bot_link.status();
    if (own.state == coop::State::Off || own.state == coop::State::Failed || own.session != status.session) {
        if (ctx.now >= bot.link_at) {
            bot.link_at = ctx.now + 5;
            bot_link.start(server_address, false, status.session, password, std::string());
        }
        return;
    }
    if (own.state != coop::State::Online) return;
    // Бот подтверждает события (иначе нам пришлось бы повторять их до истечения), остальное ему не нужно.
    for (const auto& message : bot_link.receive()) {
        if (message.data.empty() || message.data[0] != coop::KIND_EVENT) continue;
        uint32_t stream = 0, first = 0;
        coop::Event event;
        if (!coop::decode_event(message.data, &stream, &first, &event)) continue;
        bot_link.send(coop::encode_ack(message.member, stream, {event.seq}));
        int target = 0, amount = 0;
        uint32_t weapon = 0;
        if (event.type != coop::EV_HIT || !coop::read_hit(event.payload, &target, &amount, &weapon) || target != own.member ||
            bot.dead_until > ctx.now)
            continue;
        ++bot.hits;
        bot.hit_damage += amount;
        bot.health -= amount;
        // Насколько копия, по которой попали, стояла не там, где бот: чем больше, тем чаще промахи «сквозь» друга.
        float off = -1;
        const auto found = ghosts.find(own.member);
        if (found != ghosts.end() && exists(found->second.ped) && exists(bot.ped)) off = distance(position(found->second.ped), position(bot.ped));
        mp_log(format("[LeoniX] mp bot: hit for %d (weapon %x), health %d, copy %.2f m off the bot", amount, weapon,
                      std::max(bot.health, 0), off));
        if (bot.health <= 0) {
            ++bot.kills;
            bot.dead_until = ctx.now + 5;
            mp_log("[LeoniX] mp bot: killed, back in 5 s");
        }
    }
    if (bot.dead_until > 0 && ctx.now >= bot.dead_until) {
        bot.dead_until = 0;
        bot.health = 200;
        mp_log("[LeoniX] mp bot: back on his feet");
    }
    if (!exists(bot.ped)) return bot_spawn();
    if (bot.dead_until > ctx.now) {  // «погиб»: стоит, пока не встанет; программа продолжится с того же места
        if (!bot.stood_dead) TASK::CLEAR_PED_TASKS(bot.ped, TRUE, FALSE), bot.stood_dead = true;
        bot.phase_at += ctx.dt;
    } else {
        bot.stood_dead = false;
        bot_move();
    }
    bot_send(own);
    const bool in_car = exists(bot.car) && PED::GET_VEHICLE_PED_IS_USING(bot.ped, FALSE) == bot.car;
    if (!bot.truth.empty() && bot.truth.back().car != in_car) bot.truth.clear();  // сел или вышел: путь начинается заново
    bot.truth.push_back({ctx.now, position(in_car ? bot.car : bot.ped), in_car});
    while (!bot.truth.empty() && bot.truth.front().t < ctx.now - 3) bot.truth.pop_front();
}

// Расстояние от точки до отрезка ab и доля пути по нему.
float segment_gap(Vector3 p, Vector3 a, Vector3 b, float* share)
{
    const float abx = b.x - a.x, aby = b.y - a.y, abz = b.z - a.z;
    const float length = abx * abx + aby * aby + abz * abz;
    const float u = length > 1e-6f ? std::clamp(((p.x - a.x) * abx + (p.y - a.y) * aby + (p.z - a.z) * abz) / length, 0.f, 1.f) : 0.f;
    *share = u;
    return distance(p, vec(a.x + abx * u, a.y + aby * u, a.z + abz * u));
}

// После копий: где копия бота стоит у нас против того, где бот был на самом деле. Ошибка пути — до ближайшей
// точки настоящего пути за 3 с (без отставания), отставание — насколько назад эта точка, «сейчас» — до бота сейчас.
void bot_measure()
{
    const int member = bot_member();
    if (!member || bot.truth.size() < 2) return;
    const auto found = ghosts.find(member);
    if (found == ghosts.end()) return;
    Ghost& ghost = found->second;
    // Слежение за машинами (5 раз в секунду): поворот по трём осям и место — настоящей машины бота, копии (что
    // задали и что игра показывает) и всех оставленных копий машин рядом. Видно, какая крутится и вокруг какой оси.
    if (ctx.now >= bot.track_at) {
        bot.track_at = ctx.now + 0.2;
        std::string line = "[LeoniX] mp track:";
        auto add = [&line](const char* name, Entity e) {
            if (!exists(e)) return;
            const Vector3 p = position(e), r = game_rotation(e);
            line += format(" %s %.1f %.1f %.1f rot %.0f %.0f %.0f |", name, p.x, p.y, p.z, r.x, r.y, r.z);
        };
        add("bot", bot.car);
        line += format(" bot wants yaw %.0f |", bot.car_yaw);
        if (exists(bot.car)) {
            const Vector3 fw = ENTITY::GET_ENTITY_FORWARD_VECTOR(bot.car);
            line += format(" bot forward-vector yaw %.0f |", heading_of(fw.x, fw.y));
        }
        add("copy", ghost.car);
        if (exists(ghost.car)) {
            const Vector3 fw = ENTITY::GET_ENTITY_FORWARD_VECTOR(ghost.car);
            line += format(" copy forward-vector yaw %.0f |", heading_of(fw.x, fw.y));
        }
        const Vector3 me = position(ctx.ped);
        int shown = 0;
        for (const auto& item : parked)
            if (exists(item.second.car) && distance(position(item.second.car), me) < 150.f && shown++ < 4)
                add(format("parked#%u", item.first).c_str(), item.second.car);
        for (const auto& other : ghosts)
            if (&other.second != &ghost && exists(other.second.car)) add(format("ghost%d", other.first).c_str(), other.second.car);
        mp_log(line);
    }
    const bool car = bot.truth.back().car;
    const Entity copy = car ? ghost.car : ghost.ped;
    // Мишень: самого бота не видно, стрелять — по его копии, как по другу. (Невидимый бот пули всё же может
    // задержать: если попадания не идут, стоит отойти, чтобы копия чуть отставала от него.)
    // Самого бота и его машину не видно: видна только копия — ровно так, как у нас виден друг. Две машины в одном
    // месте мешали смотреть, ровно ли едет копия.
    for (const Entity own : {bot.ped, bot.car})
        if (exists(own)) ENTITY::SET_ENTITY_VISIBLE(own, FALSE);
    // Копия не толкается с ботом: они почти в одном месте.
    for (const Entity item : {ghost.ped, ghost.car})
        if (exists(item)) {
            ENTITY::SET_ENTITY_ALPHA(item, 255, FALSE);
            for (const Entity own : {bot.ped, bot.car})
                if (exists(own)) {
                    ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(item, own, FALSE);
                    ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(own, item, FALSE);
                }
        }
    if (!exists(copy) || (car && !(ghost.last.state.flags & coop::FLAG_VEHICLE))) return;
    const Vector3 here = position(copy);
    // Ближайшая точка настоящего пути: насколько далеко и насколько назад во времени.
    auto nearest = [](Vector3 point, double* when) {
        float best = 1e9f;
        *when = ctx.now;
        for (size_t i = 1; i < bot.truth.size(); ++i) {
            float share = 0;
            const float gap = segment_gap(point, bot.truth[i - 1].pos, bot.truth[i].pos, &share);
            if (gap < best) {
                best = gap;
                *when = bot.truth[i - 1].t + (bot.truth[i].t - bot.truth[i - 1].t) * share;
            }
        }
        return best;
    };
    double best_t = ctx.now, aim_t = ctx.now;
    const float best = nearest(here, &best_t);
    // Цель копии (куда её ведёт буфер): её отставание — сеть и буфер, остальное — догоняет ли копия цель.
    const float aim_gap = nearest(to_vec(car ? ghost.pose.car_pos : ghost.pose.pos), &aim_t);
    if (aim_gap > 30.f) return;  // буфер ещё не перешёл на машину (или наоборот): такой кадр не замер
    if (ctx.now < bot.stats_skip_until) {  // бота только что перенесли: копия законно переносится следом
        bot.copy_seen = false;
        return;
    }
    auto& s = bot.stats;
    // Рывок: за кадр копия сдвинулась не так, как её цель (больше 0,35 м + 25% пути цели), или повернулась
    // иначе больше чем на 4° (машина) / 10° (пешком).
    const Vector3 aim_now = to_vec(car ? ghost.pose.car_pos : ghost.pose.pos);
    const float yaw_now = car ? game_rotation(copy).z : game_heading(copy);
    const float aim_yaw = car ? ghost.pose.car_rot[2] : ghost.pose.heading;
    if (copy != bot.copy_entity) bot.copy_seen = false, bot.copy_entity = copy;  // копия пересоздана или пересел
    float went_frame = 0;
    if (bot.copy_seen) {
        const float should = distance(aim_now, bot.aim_prev), went = distance(here, bot.copy_prev);
        went_frame = went;
        const float jerk = std::fabs(went - should);
        // Потряхивание: сдвиг копии за кадр не совпал со сдвигом цели больше чем на 10 см (по вектору, с высотой).
        const Vector3 copy_step = vec(here.x - bot.copy_prev.x, here.y - bot.copy_prev.y, here.z - bot.copy_prev.z);
        const Vector3 aim_step = vec(aim_now.x - bot.aim_prev.x, aim_now.y - bot.aim_prev.y, aim_now.z - bot.aim_prev.z);
        const float shake = distance(copy_step, aim_step);
        if (car && shake > 0.1f) {
            ++s.shakes;
            if (s.shakes <= 4)
                mp_log(format("[LeoniX] mp bot shake: %.2f m (dz copy %.2f aim %.2f, went %.2f should %.2f, dt %.3f, error %.2f)", shake,
                              copy_step.z, aim_step.z, went, should, ctx.dt, ghost.error));
        }
        s.shake_max = std::max(s.shake_max, static_cast<double>(car ? shake : 0.f));
        if (jerk > 0.35f + 0.25f * should) {
            ++s.jerks;
            if (s.jerks <= 5)
                mp_log(format("[LeoniX] mp bot jerk: %s went %.2f should %.2f (dt %.3f) speed %.1f error %.2f%s yaw %.0f aim %.0f",
                              car ? "car" : "ped", went, should, ctx.dt,
                              car ? std::hypot(ghost.pose.car_vel[0], ghost.pose.car_vel[1]) : ghost.pose.speed, ghost.error,
                              ghost.pose.extrapolated ? " EXTRAPOLATED" : "", yaw_now, aim_yaw));
        }
        s.jerk_max = std::max(s.jerk_max, static_cast<double>(jerk));
        const float twist = std::fabs(yaw_gap(yaw_now, bot.copy_yaw_prev) - yaw_gap(aim_yaw, bot.aim_yaw_prev));
        if (twist > (car ? 4.f : 10.f)) ++s.twists;
        // Вращение: чья машина крутится — цели (буфер), копии или настоящая у бота.
        if (car && exists(bot.car) && ctx.now >= bot.spin_note_at) {
            const float aim_turn = std::fabs(yaw_gap(aim_yaw, bot.aim_yaw_prev)), copy_turn = std::fabs(yaw_gap(yaw_now, bot.copy_yaw_prev));
            const float truth = game_heading(bot.car), truth_turn = std::fabs(yaw_gap(truth, bot.truth_yaw_prev));
            if (aim_turn > 12.f || copy_turn > 12.f || truth_turn > 12.f) {
                bot.spin_note_at = ctx.now + 0.5;
                mp_log(format("[LeoniX] mp bot spin: per frame aim %.0f copy %.0f bot car %.0f deg (dt %.3f), copy %.0f aim %.0f bot %.0f",
                              aim_turn, copy_turn, truth_turn, ctx.dt, yaw_now, aim_yaw, truth));
            }
        }
        s.twist_max = std::max(s.twist_max, static_cast<double>(twist));
    }
    if (car && exists(bot.car)) bot.truth_yaw_prev = game_heading(bot.car);
    bot.copy_prev = here, bot.aim_prev = aim_now, bot.copy_yaw_prev = yaw_now, bot.aim_yaw_prev = aim_yaw, bot.copy_seen = true;
    s.aim_lag_sum += ctx.now - aim_t;
    if (car) {  // скорость: задали копии / у копии на деле / у цели / у бота
        s.speed_asked += ghost.commanded;
        s.speed_real += ENTITY::GET_ENTITY_SPEED(copy);
        if (ctx.dt > 0.001f) s.speed_moved += went_frame / ctx.dt;
        const float* v = ghost.pose.car_vel;
        s.speed_target += std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (exists(bot.car)) s.speed_bot += ENTITY::GET_ENTITY_SPEED(bot.car);
        s.speed_bot_moved += std::sqrt(bot.car_vel[0] * bot.car_vel[0] + bot.car_vel[1] * bot.car_vel[1] + bot.car_vel[2] * bot.car_vel[2]);
    }
    s.aim_path_sum += aim_gap;
    ++s.frames;
    s.path_sum += best;
    s.path_max = std::max(s.path_max, static_cast<double>(best));
    if (best > (car ? 1.f : 0.5f)) ++s.over;
    s.lag_sum += ctx.now - best_t;
    s.now_sum += distance(here, bot.truth.back().pos);
    // Ноги: пока бот идёт (быстрее 1 м/с), шагают ли ноги у копии и у самого бота.
    if (!car && exists(bot.ped) && ENTITY::GET_ENTITY_SPEED(bot.ped) > 1.f) {
        auto legs = [](Ped ped) { return TASK::IS_PED_WALKING(ped) || TASK::IS_PED_RUNNING(ped) || TASK::IS_PED_SPRINTING(ped); };
        ++s.moving;
        if (legs(copy)) ++s.copy_legs;
        if (legs(bot.ped)) ++s.bot_legs;
    }
    if (ctx.now - bot.stats_at >= 10) bot_flush_stats();
}

std::string bot_text()
{
    if (!bot.wanted) return toggle_value(false);
    if (!bot_member()) return tr("connecting…");
    return bot.summary.empty() ? bot_phase_text(bot.phase) : bot.summary;
}

// Скин на сервере. Мод хранит постоянный секретный ключ игрока (4 числа в настройках) и по нему говорит серверу,
// в какой модели и одежде игрок; при первом входе в совместную игру за запуск игры спрашивает и одевает так же.
// Запросы — в своём потоке (ответа ждут до 3 с); поток останавливается до выгрузки кода.
struct SkinSync {
    std::mutex lock;
    std::thread thread;
    bool busy = false, answered = false, found = false, saved_ok = false;
    coop::Skin got;
};
SkinSync& skin_sync = *new SkinSync;
uint8_t skin_key[16]{};
bool skin_key_ready = false, skin_loaded = false, skin_asked = false, skin_applying = false;
double skin_check_at = 0, skin_changed_at = 0, skin_apply_at = 0, skin_ask_at = 0;
int skin_ask_tries = 0;
coop::Skin skin_saved, skin_seen;

void skin_key_load()
{
    if (skin_key_ready) return;
    int parts[4];
    bool fresh = false;
    std::random_device random;
    for (int i = 0; i < 4; ++i) {
        const std::string name = "coop_skin_key" + std::to_string(i);
        parts[i] = preference(name.c_str(), 0, 0, 0x7FFFFFFF);
        if (!parts[i]) {
            parts[i] = static_cast<int>(random() & 0x7FFFFFFF) | 1;
            remember(name.c_str(), parts[i]);
            fresh = true;
        }
        std::memcpy(skin_key + i * 4, &parts[i], 4);
    }
    if (fresh) mp_log("[LeoniX] mp skin: made a new player key");
    skin_key_ready = true;
}

void skin_wait()
{
    if (skin_sync.thread.joinable()) skin_sync.thread.join();
}

// Запрос в фоне: get — узнать скин, иначе — запомнить skin.
void skin_request(bool get, const coop::Skin& skin)
{
    skin_wait();
    {
        std::lock_guard<std::mutex> guard(skin_sync.lock);
        skin_sync.busy = true;
        skin_sync.answered = false;
    }
    const std::string server = server_address;
    uint8_t key[16];
    std::memcpy(key, skin_key, 16);
    skin_sync.thread = std::thread([server, get, skin, key] {
        bool found = false, ok = false;
        coop::Skin answer;
        if (get) ok = coop::query_skin(server, key, 3000, &found, &answer);
        else ok = coop::save_skin(server, key, skin, 3000);
        std::lock_guard<std::mutex> guard(skin_sync.lock);
        skin_sync.busy = false;
        skin_sync.answered = ok;
        skin_sync.found = found;
        skin_sync.got = std::move(answer);
        skin_sync.saved_ok = ok;
    });
}

coop::Skin skin_now()
{
    coop::Skin skin;
    skin.model = model_of(ctx.ped);
    coop_look_read(&skin.look);
    return skin;
}

void skin_tick(const coop::Status& status)
{
    if (!ctx.ready || !exists(ctx.ped) || status.state != coop::State::Online) return;
    skin_key_load();
    bool busy = false, answered = false, found = false;
    coop::Skin got;
    {
        std::lock_guard<std::mutex> guard(skin_sync.lock);
        busy = skin_sync.busy;
        answered = skin_sync.answered;
        found = skin_sync.found;
        got = skin_sync.got;
    }
    if (busy) return;
    // 1. Вход: узнать, в чём игрок был в прошлый раз (до трёх попыток), и переодеть.
    if (!skin_loaded) {
        if (!skin_asked) {
            if (ctx.now < skin_ask_at) return;
            skin_asked = true;
            skin_request(true, {});
            return;
        }
        skin_wait();
        if (!answered) {
            skin_asked = false;
            skin_ask_at = ctx.now + 5;
            if (++skin_ask_tries >= 3) {
                skin_loaded = true;
                mp_log("[LeoniX] mp skin: the server did not answer, the skin is not restored");
            }
            return;
        }
        skin_loaded = true;
        SetEnvironmentVariableW(L"LEONIX_SKIN_DONE", L"1");
        if (!found) {
            mp_log("[LeoniX] mp skin: nothing remembered on the server yet");
            return;
        }
        skin_saved = got;
        const uint64_t current = model_of(ctx.ped);
        mp_log(format("[LeoniX] mp skin: remembered model %llx with %zu items, now %llx", static_cast<unsigned long long>(got.model),
                      got.look.size(), static_cast<unsigned long long>(current)));
        if (got.model != current) {
            mp_log("[LeoniX] mp skin: the remembered model differs, only the same model gets its clothes back");
        } else if (!got.look.empty()) {
            skin_applying = true;
            skin_apply_at = ctx.now;
        }
        return;
    }
    // 2. Новая модель встала — надеваем запомненные вещи (игра надевает выданную одежду, как у копий друзей).
    if (skin_applying) {
        skin_applying = false;
        if (model_of(ctx.ped) == skin_saved.model && !skin_saved.look.empty()) {
            const Ped ped = ctx.ped;
            const auto items = skin_saved.look;
            post("Co-op: skin clothes", [ped, items] {
                for (uint32_t item : items) {
                    if (task_cancelled() || !exists(ped)) return;
                    give_inventory_item(ped, item, 0);
                    WAIT(0);
                }
            });
        }
        skin_check_at = ctx.now + 10;  // запоминать — только после того, как переодевание закончится
        return;
    }
    // 3. Раз в 3 с: модель или одежда сменились и держатся 5 с — запоминаем на сервере.
    if (ctx.now < skin_check_at) return;
    skin_check_at = ctx.now + 3;
    if (model_of(ctx.ped) == 0) return;
    const auto now = skin_now();
    if (!now.model) return;
    if (now.model != skin_seen.model || now.look != skin_seen.look) {
        skin_seen = now;
        skin_changed_at = ctx.now;
        return;
    }
    if (ctx.now - skin_changed_at < 5 || (now.model == skin_saved.model && now.look == skin_saved.look)) return;
    skin_wait();
    skin_saved = now;
    skin_request(false, now);
    mp_log(format("[LeoniX] mp skin: saving model %llx with %zu items", static_cast<unsigned long long>(now.model), now.look.size()));
}

void tick()
{
    route_tick();
    live_settings();
    if (launcher_pending && link.status().state == coop::State::Off) {
        // Запуск из лаунчера: подключаемся, как только персонаж загрузился.
        launcher_pending = false;
        server_address = launcher.server;
        if (!launcher.nick.empty()) nickname = launcher.nick;
        password = launcher.password;
        if (launcher.session == coop::PUBLIC_SESSION) public_password = launcher.password;
        show_public = launcher.publish;
        remember("coop_public", show_public);
        SecureZeroMemory(launcher.password.data(), launcher.password.size());
        save_settings();
        create_retries = 0;
        connect(launcher.create, launcher.session);
    }
    const auto status = link.status();
    log_connection(status);
    if (status.state == coop::State::Failed && status.error == coop::ERR_TAKEN && creating && create_retries < 3 && session_id != coop::PUBLIC_SESSION) {
        ++create_retries;
        return connect(true, random_session());
    }
    // Общая игра сервера: не в сессии (связь оборвалась, код заменён, сервер перезапускался) — тихо входим снова.
    // Отказ из-за ника повторять бессмысленно, пока игрок его не сменит.
    static std::string refused_nick;
    if (status.state == coop::State::Failed && status.error == coop::ERR_NICK) refused_nick = nickname;
    if (stay_public && !launcher_pending && status.state != coop::State::Online && status.state != coop::State::Connecting && nickname != refused_nick &&
        ctx.now >= rejoin_at) {
        rejoin_at = ctx.now + 15;
        std::string host;
        uint16_t port = 0;
        if (coop::parse_server(server_address, &host, &port)) {
            if (nickname.empty()) nickname = "Player";
            password = public_password;
            create_retries = 0;
            connect(true, coop::PUBLIC_SESSION, true);
        }
    }
    coop_angles_calibrate();
    if (world_empty && ctx.ready) coop_world_empty(ctx.now);
    world_no_law();
    unfreeze_stuck_player();
    spawn_tick();
    bot_tick(status);
    skin_tick(status);
    if (status.state != coop::State::Online) {
        if (!ghosts.empty()) clear_ghosts();
        return;
    }
    create_retries = 0;
    starter_weapon_tick();
    if (sync_body) coop_body_sample();
    const double fastest = 1.0 / coop::tuned(coop::TUNE_NEAR_RATE);
    if (coop::send_due(ctx.now, send_at, fastest, ctx.dt)) {
        send_at = coop::send_mark(ctx.now, send_at, fastest);
        auto mine = local_state();
        trace_sync(mine);
        if (mine.car_id) claims.accept(mine.car_id, mine.car_epoch, status.member);
        // Область интереса: рядом с игроками — до 30 кадров в секунду, дальше реже; стоим на месте — пульс 2 раза в секунду.
        nearest_player = 1e9f;
        const float* me = (mine.flags & coop::FLAG_VEHICLE) ? mine.car_pos : mine.pos;
        for (const auto& item : ghosts) {
            if (!item.second.has) continue;
            const auto& other = item.second.last.state;
            const float dx = other.pos[0] - me[0], dy = other.pos[1] - me[1], dz = other.pos[2] - me[2];
            nearest_player = std::min(nearest_player, std::sqrt(dx * dx + dy * dy + dz * dz));
        }
        const bool body_on = sync_body && coop_body_available();
        const coop::BodyState body = body_on ? coop_body_read() : coop::BodyState{};
        // Целится, стреляет, сменил оружие — тоже изменение: бой должен идти с полной частотой, даже стоя на месте.
        const bool body_changed = body_on && (body.flags != last_body.flags || body.weapon != last_body.weapon ||
                                              body.shots != last_body.shots || body.health != last_body.health);
        const bool changed = sent_at < 0 || body_changed || (body.flags & coop::BODY_AIM) || coop::state_changed(mine, last_sent);
        if (sent_at < 0 || coop::send_due(ctx.now, sent_at, coop::send_interval(nearest_player, changed), ctx.dt)) {
            mine.sent_ms = static_cast<uint32_t>(motion_clock() * 1000);  // по этим часам друг расставит наши кадры во времени
            // Ключевой кадр (модели и ник) — раз в секунду и сразу при их смене: новичок прочтёт нас не позже чем через 1 с.
            const bool key = sent_at < 0 || ctx.now >= key_at || coop::needs_key(mine, last_sent);
            if (key) key_at = ctx.now + 1;
            link.send(coop::encode_compact(mine, key), true);
            sent_at = coop::send_mark(ctx.now, sent_at, coop::send_interval(nearest_player, changed));
            last_sent = mine;
            ++diag.frames_out;
            if (body_on) {
                link.send(coop::encode_body(body), true);
                last_body = body;
            }
        }
    }
    // Одежда: проверяем раз в 2 с; новую рассылаем трижды подряд, затем повторяем раз в 5 с для тех, кто пропустил.
    if (ctx.now >= ping_send_at && status.rtt >= 0) {
        ping_send_at = ctx.now + 2;
        link.send(coop::encode_ping(status.rtt));
    }
    if (sync_look && coop_body_available() && ctx.now >= look_read_at) {
        look_read_at = ctx.now + 2;
        std::vector<uint32_t> items;
        if (coop_look_read(&items) && items != my_look.items) {
            my_look.items = std::move(items);
            ++my_look.revision;
            look_bursts = 3;
        }
    }
    if (sync_look && !my_look.items.empty() && (look_bursts > 0 || ctx.now >= look_send_at)) {
        if (look_bursts > 0) --look_bursts;
        look_send_at = ctx.now + 5;
        link.send(coop::encode_look(my_look));
        ++diag.events_out;
    }
    for (const auto& message : link.receive()) receive(message);
    for (auto it = ghosts.begin(); it != ghosts.end();) {
        if (std::find(status.members.begin(), status.members.end(), it->first) == status.members.end() && !status.members.empty()) {
            park_ghost_car(it->second);  // машина ушедшего — серверу: он отдаст её ближайшему или оставит ждать
            remove_entities(it->second);
            remove_blip(it->second);
            claims.forget(it->first);
            events_out.left(it->first);
            acks_due.erase(it->first);
            it = ghosts.erase(it);
        } else ++it;
    }
    track_driving();
    for (auto& item : ghosts) {
        std::vector<coop::Event> ready;
        const uint64_t skipped = item.second.events.skipped;
        item.second.events.flush(ctx.now, &ready);
        diag.event_skipped += item.second.events.skipped - skipped;
        for (const auto& event : ready) handle_event(item.first, item.second, event);
    }
    for (auto& item : acks_due) link.send(coop::encode_ack(item.first, item.second.first, item.second.second));
    acks_due.clear();
    local_events();
    send_damage();
    sync_world_state(status);
    sync_crowd_state(status);
    sync_registry(status);
    for (const auto& packet : events_out.due(ctx.now, status.rtt)) link.send(packet);
    for (auto& item : ghosts) {
        update(item.first, item.second);
        item.second.tint = static_cast<int>(static_cast<unsigned>(item.first) % std::size(PLAYER_TINTS));
        update_blip(item.second);
        draw_edge_marker(item.second);
    }
    map_click();
    bot_measure();
    bot_ride_watch();
    bot_ride_keep();
    // Проверка посадки без меню: coop_bot_ride_test=1 в preferences.ini — один раз сесть к боту.
    static bool ride_test = false;
    static double ride_test_at = 0;
    if (ctx.now >= ride_test_at) {  // раз в 2 с перечитываем файл настроек: можно включить, не перезагружая мод
        ride_test_at = ctx.now + 2;
        ride_test = preference_file_value("coop_bot_ride_test") == 1;
    }
    // Проверка запрета розыска: coop_wanted_test=1 — мод сам даёт 2 звезды и через 1 с пишет, что осталось.
    static double wanted_check_at = -1;
    // Проверка «персонаж не может сдвинуться»: coop_player_test=1 — 6 с, дважды в секунду, всё, что может держать игрока.
    static double player_test_at = 0;
    if (ctx.now < player_test_until && ctx.now >= player_test_at && exists(ctx.ped)) {
        player_test_at = ctx.now + 0.5;
        const Vector3 at = position(ctx.ped);
        float nearest = 1e9f;
        int close = 0;
        for (const auto& item : ghosts) {
            const Entity who = exists(item.second.ped) ? item.second.ped : Entity{};
            if (!exists(who)) continue;
            const float d = distance(position(who), at);
            nearest = std::min(nearest, d);
            if (d < 3.f) ++close;
        }
        mp_log(format("[LeoniX] player test: at %.2f %.2f %.2f speed %.2f | frozen %d ragdoll %d attached %d no collision %d "
                      "in car %d dead %d | riding %d ride cam %d hold %.1f s | copies %zu, nearest %.1f m, within 3 m %d",
                      at.x, at.y, at.z, ENTITY::GET_ENTITY_SPEED(ctx.ped), ENTITY::_IS_ENTITY_FROZEN(ctx.ped) ? 1 : 0,
                      PED::IS_PED_RAGDOLL(ctx.ped) ? 1 : 0,
                      ENTITY::IS_ENTITY_ATTACHED(ctx.ped) ? 1 : 0, ENTITY::GET_ENTITY_COLLISION_DISABLED(ctx.ped) ? 1 : 0,
                      exists(ctx.vehicle) ? 1 : 0, ENTITY::IS_ENTITY_DEAD(ctx.ped) ? 1 : 0, riding ? 1 : 0, ride_cam >= 0 ? 1 : 0,
                      std::max(0.0, spawn_hold_until - ctx.now), ghosts.size(), nearest, close));
    }
    if (wanted_check_at > 0 && ctx.now >= wanted_check_at) {
        wanted_check_at = -1;
        mp_log(format("[LeoniX] empty city test: 1 s later the wanted level is %d", PLAYER::GET_PLAYER_WANTED_LEVEL(ctx.ped)));
    }
    // Вернуть игрока в общую точку появления: coop_rescue=1 в preferences.ini (читается раз в 2 с).
    static double rescue_at = 0;
    if (ctx.now >= rescue_at) {
        rescue_at = ctx.now + 2;
        if (preference_file_value("coop_spawn_test") == 1) {
            remember("coop_spawn_test", 0);
            SetEnvironmentVariableW(L"LEONIX_SPAWN_DONE", nullptr);
            spawn_done = false, spawn_start = -1, spawn_tries = 0, spawn_held_from = -1, spawn_try_at = 0;
            entry_start = -1, jump_has_last = false, jump_at = -1, spawn_covered = false;
            mp_log("[LeoniX] spawn: test, entering the game again");
        }
        if (const int test = preference_file_value("coop_player_test"); test == 1 || test == 2) {
            remember("coop_player_test", 0);
            player_test_until = ctx.now + 6;
            if (test == 2 && exists(ctx.ped)) {  // 2 — ещё и снять заморозку: вернётся ли она сама
                ENTITY::FREEZE_ENTITY_POSITION(ctx.ped, FALSE);
                mp_log("[LeoniX] player test: unfroze the player once");
            }
        }
        // Показать список убийств без боя: coop_killfeed_test=1 — три примерные строки.
        if (preference_file_value("coop_killfeed_test") == 1) {
            remember("coop_killfeed_test", 0);
            const auto me = nickname.empty() ? std::string("Player") : nickname;
            killfeed_add("Bot 07", "Bot 12", 0xB6617F6Eu, false, false);
            killfeed_add(me, "Bot 03", 0x3053EF4Eu, true, false);
            killfeed_add("", "Bot 21", 0, false, false);
        }
        // Показать экран смерти без боя: coop_deathscreen_test=1.
        if (preference_file_value("coop_deathscreen_test") == 1) {
            remember("coop_deathscreen_test", 0);
            deathscreen_show("Knoxeer", 0x3053EF4Eu, 23.f, 64);
        }
        // Повтор записанной поездки без меню: coop_route_replay=1 — запустить бота, 2 — остановить.
        if (const int replay = preference_file_value("coop_route_replay"); replay == 1 || replay == 2) {
            remember("coop_route_replay", 0);
            if (bot.wanted) bot_stop();
            if (replay == 1) bot_program = 2, bot_start();
        }
        if (preference_file_value("coop_wanted_test") == 1) {
            remember("coop_wanted_test", 0);
            PLAYER::VI_RAISE_PLAYER_WANTED_LEVEL(ctx.ped, 2);
            mp_log(format("[LeoniX] empty city test: asked for 2 stars, now %d", PLAYER::GET_PLAYER_WANTED_LEVEL(ctx.ped)));
            wanted_check_at = ctx.now + 1;
        }
        if (preference_file_value("coop_rescue") == 1) {
            remember("coop_rescue", 0);
            riding = false;
            ride_camera_stop();
            if (exists(ctx.vehicle)) {
                // Сидим в машине — teleport_to перенёс бы её: сначала высаживаем и ставим самого персонажа.
                TASK::CLEAR_PED_TASKS_IMMEDIATELY(ctx.ped, FALSE, FALSE);
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ctx.ped, SPAWN_POINT, FALSE, FALSE, FALSE, 0.f);
                mp_log("[LeoniX] spawn: rescue, out of the car and placed at the spawn point");
            } else {
                spawn_place("rescue");
            }
            bot.route_set = false;  // маршрут бота — заново, от новой точки
        }
    }
    if (ride_test && bot_member() && ghosts.count(bot_member()) && exists(ghosts[bot_member()].car)) {
        ride_test = false;
        remember("coop_bot_ride_test", 0);
        bot_ride();
    }
    measure(status);
    log_diagnostics(status);  // в LeoniX.log раз в 10 с; окна на экране больше нет
    flush_quality(status);
    flush_reports(status);
}

}  // namespace

std::string coop_server() { return server_address; }
int coop_ping(const std::string& nick)
{
    const auto status = link.status();
    if (status.state != coop::State::Online) return -1;
    if (nick == coop_nick()) return status.rtt;
    for (const auto& item : ghosts)
        if (item.second.nick == nick && item.second.rtt >= 0 && ctx.now - item.second.rtt_at < 10) return item.second.rtt;
    return -1;
}
bool coop_spawn_point(Vector3& out)
{
    out = SPAWN_POINT;
    return own_spawn;
}
bool coop_online() { return link.status().state == coop::State::Online; }
std::string coop_nick() { return nickname.empty() ? std::string("Player") : nickname; }

void coop_shutdown()
{
    ride_camera_stop();
    // Поток сети живёт в коде модуля: перед выгрузкой его нужно остановить, а призраков убрать.
    // Горячая замена: подключение остаётся новой сборке, она войдёт в ту же сессию, как при запуске из лаунчера.
    const auto state = link.status().state;
    if ((state == coop::State::Online || state == coop::State::Connecting) && session_id) {
        coop::AutoConnect keep;
        keep.server = server_address;
        keep.nick = nickname;
        keep.password = password;
        keep.session = session_id;
        keep.create = creating;
        keep.publish = show_public;
        coop::put_auto_connect(keep);
        if (bot.wanted) {  // бот вернётся в новой сборке, в ту же сессию
            const std::string mark = std::string(bot.from_public ? "1" : "0") + (bot.made_session ? "1" : "0") + bot.saved_password;
            std::wstring wide(mark.begin(), mark.end());
            SetEnvironmentVariableW(L"LEONIX_COOP_BOT", wide.c_str());
        }
    }
    skin_wait();
    bot_clear_entities();
    bot_link.stop();
    bot = {};
    leave();
}

namespace {
void reset()
{
    // Кто убил и откуда — узнаём, пока копии игроков ещё на месте: ниже они убираются.
    // Кто убил: последний, кто ранил нас за KILL_CREDIT секунд, иначе — чья копия (человек или машина) по мнению игры.
    int killer = 0, killer_health = -1;
    uint32_t weapon = 0;
    float meters = -1;
    if (link.status().state == coop::State::Online && exists(ctx.ped) && ENTITY::IS_ENTITY_DEAD(ctx.ped) && !me_dead) {
        killer = ctx.now - last_hit_at <= KILL_CREDIT ? last_hitter : 0;
        weapon = killer ? last_hit_weapon : 0;
        if (!killer) {
            const Entity source = PED::GET_PED_SOURCE_OF_DEATH(ctx.ped);
            for (const auto& item : ghosts)
                if (exists(source) && (source == item.second.ped || source == item.second.car)) killer = item.first;
            if (killer) weapon = static_cast<uint32_t>(PED::GET_PED_CAUSE_OF_DEATH(ctx.ped));
        }
        const auto found = ghosts.find(killer);
        if (killer && found != ghosts.end()) {
            if (exists(found->second.ped)) meters = distance(position(ctx.ped), position(found->second.ped));
            if (found->second.has_body) killer_health = found->second.body.health;
        }
    }
    route_stop("reset or death");
    // F8 и смерть игрока убирают призраков; сессия остаётся, призраки вернутся сами.
    clear_parked(true);
    bot_clear_entities();  // бот тоже: появится снова через несколько секунд
    for (auto& item : ghosts) {
        remove_entities(item.second);
        remove_blip(item.second);  // вернутся через 0.1 с, если игрок жив и метки включены
    }
    coop_crowd_clear();
    riding = false;
    ride_camera_stop();
    // Пока игрок мёртв, модули не работают: о смерти сообщаем сразу — событием (дойдёт наверняка: повторы
    // продолжатся после возрождения) и кадром тела, трижды.
    const auto status = link.status();
    if (exists(ctx.ped) && ENTITY::IS_ENTITY_DEAD(ctx.ped)) spawn_was_dead = true;  // reset() зовётся и при смерти
    if (status.state == coop::State::Online && exists(ctx.ped) && ENTITY::IS_ENTITY_DEAD(ctx.ped) && !me_dead) {
        me_dead = true;
        const auto point = position(ctx.ped);
        const float here[3] = {point.x, point.y, point.z};
        post_event(coop::EV_DIED, coop::event_place(here));
        last_hitter = 0, last_hit_at = -100;
        post_event(coop::EV_KILL, coop::event_kill(killer, weapon));
        std::string killer_nick;
        if (killer) {
            const auto found = ghosts.find(killer);
            killer_nick = found != ghosts.end() && !found->second.nick.empty() ? found->second.nick : format("Player %d", killer);
        }
        deathscreen_show(killer_nick, weapon, meters, killer_health);
        // О своей смерти серверу сообщаем сами (каждая смерть — ровно одна строка списка); без чата — только у себя.
        const std::string me_nick = nickname.empty() ? "Player" : nickname;
        if (!lobby_report_kill(killer_nick, me_nick, weapon)) killfeed_add(killer_nick, me_nick, weapon, false, true);
        mp_log(format("[LeoniX] mp kill: we died, killer member %d (weapon %x)", killer, weapon));
        send_damage();  // погибли в машине: её взрыв тоже сообщаем сейчас, модули до возрождения не работают
        for (const auto& packet : events_out.due(ctx.now, status.rtt)) link.send(packet);
        if (sync_body && coop_body_available()) {
            const auto packet = coop::encode_body(coop_body_read());
            for (int i = 0; i < 3; ++i) link.send(packet);
        }
    }
}

std::string players_text()
{
    if (ghosts.empty()) return link.status().state == coop::State::Online ? tr("Waiting for players") : "—";
    std::string text;
    for (const auto& item : ghosts) {
        if (!item.second.has) continue;
        if (!text.empty()) text += ", ";
        text += item.second.nick;
        if (ctx.ready) text += format(" (%.0f m)", distance(position(ctx.ped), to_vec(item.second.last.state.pos)));
    }
    return text.empty() ? tr("Waiting for players") : text;
}

void teleport_to_player(int id)
{
    const auto found = ghosts.find(id);
    if (found == ghosts.end() || !found->second.has || !(found->second.last.state.flags & coop::FLAG_READY))
        return notice("No other players in the session yet");
    const auto& state = found->second.last.state;
    Vector3 point = to_vec((state.flags & coop::FLAG_VEHICLE) ? state.car_pos : state.pos);
    point.x += 2.f;
    teleport_to(point, state.heading, false);
}

void map_click()
{
    static double until = 0;  // карта ещё закрывается: метку берём в ближайшие секунды
    if (map_click_tick()) until = ctx.now + 3;
    if (!until || !ctx.ready) return;
    if (ctx.now > until) {
        until = 0;
        mp_log("[LeoniX] mp map: no marker to teleport to");
        return;
    }
    if (!MAP::IS_WAYPOINT_ACTIVE()) return;
    const Vector3 point = MAP::_GET_WAYPOINT_COORDS();
    MAP::SET_WAYPOINT_OFF();
    until = 0;
    mp_log(format("[LeoniX] mp map: teleport to %.1f %.1f", point.x, point.y));
    teleport_to(point, game_heading(ctx.mover), true);
}

// Меню — это список игроков: у каждого своя строка с расстоянием, Enter переносит именно к нему.
// Строки перестраиваются, только когда кто-то пришёл или ушёл.
void update_player_rows(Module& m)
{
    std::vector<std::pair<int, std::string>> found;
    for (const auto& item : ghosts)
        if (item.second.has && (item.second.last.state.flags & coop::FLAG_READY)) found.emplace_back(item.first, item.second.nick);
    static std::vector<std::pair<int, std::string>> shown;
    if (found == shown && !m.rows.empty()) return;
    shown = found;
    m.rows.clear();
    if (found.empty()) {
        m.rows.push_back({"Teleport to player", "Move to another player in the session.",
            [] { return players_text(); }, {}, [] { notice("No other players in the session yet"); }});
        return;
    }
    for (const auto& player : found) {
        const int id = player.first;
        m.rows.push_back({"→ " + player.second, "Move to another player in the session.",
            [id] {
                const auto ghost = ghosts.find(id);
                if (ghost == ghosts.end() || !ctx.ready) return std::string("—");
                return format("%.0f", distance(position(ctx.ped), to_vec(ghost->second.last.state.pos))) + tr(" m");
            },
            {}, [id] { teleport_to_player(id); }});
    }
}

void send_chat(const std::string& text)
{
    if (link.status().state != coop::State::Online) return notice("Join a session first");
    // Чат — надёжным событием: дойдёт один раз, по порядку, с повтором при потере.
    if (!post_event(coop::EV_CHAT, coop::clean_text(text, coop::CHAT_MAX))) return notice("Too many unsent messages, please wait");
    showNotification((nickname + ": " + coop::clean_text(text, coop::CHAT_MAX)).c_str());
}

std::string toggle_value(bool state) { return tr(state ? "ON" : "OFF"); }

}  // namespace

// ---- Отчёт о прошлом вылете ----
// Журнал мода переписывается при каждом запуске, а журнал эмулятора larp (папка logs рядом с bin) — нет: в нём
// сбои с полным стеком. При запуске игры берём прошлый журнал larp (второй по новизне: самый новый — этот запуск),
// вынимаем из него сбои, зависания и потерю видеокарты и кладём в журнал синхронизации — он уйдёт на сервер, как
// только мы окажемся в совместной игре. Стек с нашими адресами разбирается по карте той же сборки: её метку
// (время сборки DLL) прошлый запуск оставил в настройках.
uint32_t own_build_stamp()
{
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&own_build_stamp), &self) || !self)
        return 0;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(self);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const char*>(self) + dos->e_lfanew);
    return nt->FileHeader.TimeDateStamp;
}

std::string strip_colors(const std::string& line)
{
    std::string out;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\x1b') {  // ESC [ ... m
            while (i < line.size() && line[i] != 'm') ++i;
            continue;
        }
        if (line[i] != '\r') out += line[i];
    }
    return out;
}

void crash_report_previous()
{
    wchar_t mark[4];
    if (GetEnvironmentVariableW(L"LEONIX_CRASH_SENT", mark, 4)) return;  // горячая замена: уже отправлено в этом запуске
    SetEnvironmentVariableW(L"LEONIX_CRASH_SENT", L"1");
    const int previous_build = preference("crash_build", 0, 0, 0x7FFFFFFF);
    const uint32_t build = own_build_stamp();
    remember("crash_build", static_cast<int>(build & 0x7FFFFFFF));
    // Папка игры: ...\bin\larp.exe -> ...\logs
    wchar_t exe[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!length || length >= MAX_PATH) return;
    std::wstring folder(exe, length);
    const wchar_t slash = static_cast<wchar_t>(92);
    for (int up = 0; up < 2; ++up) {
        const auto cut = folder.find_last_of(slash);
        if (cut == std::wstring::npos) return;
        folder.resize(cut);
    }
    const std::wstring logs = folder + slash + L"logs";
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW found;
    const HANDLE search = FindFirstFileW((logs + slash + L"larp-*.log").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    do names.push_back(found.cFileName); while (FindNextFileW(search, &found));
    FindClose(search);
    if (names.size() < 2) return;
    std::sort(names.begin(), names.end());  // в имени — дата и время запуска
    const std::wstring name = names[names.size() - 2];
    FILE* file = _wfopen((logs + slash + name).c_str(), L"rb");
    if (!file) return;
    std::vector<std::string> picked;
    bool ended = false, in_stack = false, gpu_stack = false;
    int incidents = 0, frames = 0;
    char buffer[2048];
    while (fgets(buffer, sizeof buffer, file)) {
        const std::string line = strip_colors(buffer);
        // После строки сбоя — отступом регистры (их пропускаем) и кадры стека «  #N» (берём до 16).
        const bool indented = line.size() > 2 && line[0] == ' ' && line[1] == ' ';
        if (in_stack && indented) {
            if (!gpu_stack && line[2] == '#' && ++frames <= 16) picked.push_back(line);
            continue;
        }
        frames = 0;
        in_stack = false;
        if (line.find("title: ending") != std::string::npos) ended = true;
        const bool fault = line.rfind("larp: ", 0) == 0 &&
                           (line.find("exception") != std::string::npos || line.find("failure") != std::string::npos);
        const bool stall = line.find("larp_gpu::stall") != std::string::npos;
        if (!fault && !stall) continue;
        // Исключения в компиляторе шейдеров NVIDIA при запуске бывают каждый раз и ничего не роняют.
        gpu_stack = line.find("nvgpucomp64.dll") != std::string::npos || line.find("nvwgf2umx.dll") != std::string::npos;
        in_stack = fault;
        if (gpu_stack) continue;
        if (++incidents > 6) break;
        picked.push_back(line);
    }
    fclose(file);
    std::string log_name;
    for (const wchar_t c : name) log_name += c < 128 ? static_cast<char>(c) : '?';
    mp_log(format("[LeoniX] crash: last session %s %s, build %08x (now %08x)", log_name.c_str(),
                  ended ? "closed normally" : "did NOT close normally", static_cast<unsigned>(previous_build),
                  static_cast<unsigned>(build & 0x7FFFFFFF)));
    size_t sent = 0;
    for (auto line : picked) {
        while (!line.empty() && (line.back() == '\n' || line.back() == ' ')) line.pop_back();
        if (line.size() > 300) line.resize(300);
        sent += line.size();
        if (sent > 6000) break;
        mp_log("[LeoniX] crash| " + line);
    }
}

void build_coop(Module& m)
{
    load_settings();
#if !defined(THEVILD_TESTING)
    crash_report_previous();  // после настроек: отправлять ли журнал на сервер, решает «coop_reports»
#endif
    launcher_pending = coop::take_auto_connect(&launcher);
    if (launcher_pending) entry_log(format("Server %s: connecting once the game loads", launcher.server.c_str()));
    wchar_t mark[256]{};
    wchar_t skin_mark[4];
    if (GetEnvironmentVariableW(L"LEONIX_SKIN_DONE", skin_mark, 4)) skin_loaded = true;  // новая сборка: скин уже надет
    const DWORD length = GetEnvironmentVariableW(L"LEONIX_COOP_BOT", mark, 256);
    if (length >= 2 && length < 256) {
        SetEnvironmentVariableW(L"LEONIX_COOP_BOT", nullptr);
        bot_resume = true;
        bot_resume_public = mark[0] == L'1';
        bot_resume_made = mark[1] == L'1';
        for (DWORD i = 2; i < length; ++i) bot_resume_password += static_cast<char>(mark[i]);
    }
    // Сервер, ник и пароль выбираются в лаунчере: в меню только телепорт.
    update_player_rows(m);
    m.tick = [] {
        tick();
        update_player_rows(modules[0]);
    };
    m.reset = reset;
    m.active = [] { return link.status().state == coop::State::Online; };
}

}
