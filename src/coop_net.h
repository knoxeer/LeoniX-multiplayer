// project: TheVild
// Совместная игра: сеть, шифрование и формат пакетов. Здесь нет вызовов игры: поток сети работает сам по себе,
// а игровой тик (coop.cpp) только кладёт и забирает сообщения.
#pragma once
#include <windows.h>
#include <bcrypt.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tv::coop {

constexpr uint16_t DEFAULT_PORT = 27015;
// Общая игра сервера: все, кто подключается к серверу из лаунчера, попадают в эту сессию без номера и пароля.
// Ключ шифрования из общеизвестного пароля защищает только от случайных пакетов, не от чужих глаз.
// Сервер на CREATE существующей сессии с тем же ключом просто добавляет игрока: первый создаёт её, остальные входят.
constexpr uint32_t PUBLIC_SESSION = 100000;
constexpr const char* PUBLIC_PASSWORD = "LeoniX public server game";
// Сервер LeoniX (тот же, что первым в servers.txt): к нему обращается счётчик онлайн, если в coop.ini нет своего.
constexpr char DEFAULT_SERVER[] = "play.leonix-multiplayer.com";
constexpr size_t NICK_MAX = 24;
constexpr size_t CHAT_MAX = 120;

// Записанная поездка (F9): где и как стояла машина в каждый кадр. Тестовый бот повторяет её — так синхронизацию
// машин можно мерить на настоящей езде, раз за разом на одной и той же.
struct RoutePoint {
    double t = 0;  // секунды от начала записи
    float pos[3]{}, rot[3]{};  // повороты в градусах
};
std::string route_text(uint64_t model, const std::vector<RoutePoint>& points);
// false — это не запись поездки или в ней меньше двух точек.
bool route_parse(const std::string& text, uint64_t* model, std::vector<RoutePoint>* points);
// Место и скорость в момент t (между точками — плавно, за краями — крайняя точка). points — не меньше двух.
RoutePoint route_at(const std::vector<RoutePoint>& points, double t, float velocity[3]);

// Ключ сессии из пароля и номера (PBKDF2-SHA256) и проверочный хеш для сервера: сам пароль на сервер не уходит.
bool derive_key(const std::string& password, uint32_t session, uint8_t key[32], uint8_t verifier[32]);

// AES-256-GCM. blob = epoch u32 | counter u64 | шифротекст | тег 16 байт; aad — заголовок пакета.
class Cipher {
public:
    ~Cipher();
    bool init(const uint8_t key[32]);
    bool seal(const std::string& aad, uint32_t epoch, uint64_t counter, const std::string& plain, std::string* blob) const;
    bool open(const std::string& aad, const std::string& blob, uint32_t* epoch, uint64_t* counter, std::string* plain) const;
private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_KEY_HANDLE key_ = nullptr;
};

// Виды сообщений игроков. Версия мода, которая не знает вида, пропускает его: BODY и LOOK добавлены позже,
// со старой версией друзья по-прежнему видят друг друга, только без позы, оружия и одежды.
enum Kind : uint8_t { KIND_STATE = 1, KIND_CHAT = 2, KIND_BODY = 3, KIND_LOOK = 4, KIND_PING = 5, KIND_COMPACT = 6, KIND_EVENT = 7, KIND_ACK = 8, KIND_DAMAGE = 9, KIND_WORLD = 10, KIND_CROWD = 11, KIND_PARKED = 12 };
enum Flags : uint8_t { FLAG_READY = 1, FLAG_VEHICLE = 2, FLAG_DRIVER = 4 };

struct PlayerState {
    uint8_t flags = 0;
    uint64_t ped_model = 0;
    float pos[3]{}, heading = 0, speed = 0;
    uint64_t car_model = 0;
    float car_pos[3]{}, car_rot[3]{}, car_vel[3]{};
    int8_t seat = -1;
    std::string nick;
    // Часы отправителя, мс (растут, по кругу). timed = false — пакет старой версии мода без времени.
    uint32_t sent_ms = 0;
    bool timed = false;
    // Владение машиной: общий номер машины у всех игроков и эпоха — сколько раз она переходила из рук в руки.
    // car_id = 0 — водитель не за рулём или старая версия мода.
    uint32_t car_id = 0;
    uint16_t car_epoch = 0;
};
// Номер машины: кто её первым повёл (номер участника сессии) и его счётчик машин. Ноль не бывает.
uint32_t make_car_id(int member, uint16_t counter);
// Спор за одну машину: побеждает большая эпоха (через переполнение — по кругу), при равной — меньший номер участника.
// true — заявка A сильнее заявки B.
bool claim_wins(uint16_t epoch_a, int member_a, uint16_t epoch_b, int member_b);
std::string encode_state(const PlayerState& state);
// Читает и полный кадр (KIND_STATE), и сжатый (KIND_COMPACT). Сжатый без модели и ника берёт их из previous;
// если previous нет — кадр не читается (ждём ключевой, он приходит раз в секунду).
bool decode_state(const std::string& data, PlayerState* state, const PlayerState* previous = nullptr);
// Сжатый кадр: координаты в сантиметрах (24 бита на ось, ±83 км), углы в 16 бит, скорости в см/с.
// Пешком — 19 байт, за рулём — 34 вместо ~100. Модели и ник — только в ключевом кадре (key) или при их смене.
// Пешеход в машине не передаётся отдельно: его место — место машины.
std::string encode_compact(const PlayerState& state, bool key);
// Full, self-contained float snapshots for vehicles; legacy compact format for walking.
std::string encode_motion(const PlayerState& state, bool key);
// Область интереса: как часто слать свой кадр. Рядом с кем-то (до 150 м) — 15 раз в секунду, до 500 м — 5,
// дальше или никого нет — 2. Стоим на месте и ничего не меняется — тоже 2 (кадр-пульс, чтобы копия не пропала).
double send_interval(float nearest, bool changed);
// Пора ли слать: прошло interval с прошлой отправки с точностью до полкадра. Без этого при низком FPS отправка
// съезжает на следующий кадр и частота падает: при 17 FPS вместо 15 кадров в секунду уходило 8,6.
bool send_due(double now, double last, double interval, double frame);
// Что запомнить как время отправки: по расписанию (last + interval), чтобы в среднем выходило ровно 1/interval в секунду
// при любом FPS; после долгой паузы — текущее время.
double send_mark(double now, double last, double interval);
// Изменилось ли что-то заметное с прошлого отправленного кадра: место больше 2 см, поворот больше 1°, флаги, модели, машина.
bool state_changed(const PlayerState& now, const PlayerState& sent);
// Нужен ли ключевой кадр: сменились модель, ник, машина или посадка — получатель не сможет прочесть сжатый без них.
bool needs_key(const PlayerState& now, const PlayerState& sent);
// Поза и бой: присел, целится, стреляет, перезаряжает, в укрытии, ragdoll, мёртв; оружие в руках, точка прицела,
// здоровье в процентах и звёзды розыска. shots — счётчик выстрелов: получатель видит, сколько было новых.
enum BodyFlags : uint16_t {
    BODY_CROUCH = 1, BODY_AIM = 2, BODY_SHOOT = 4, BODY_RELOAD = 8, BODY_COVER = 16, BODY_RAGDOLL = 32, BODY_DEAD = 64,
};
struct BodyState {
    uint16_t flags = 0;
    uint32_t weapon = 0;
    float aim[3]{};
    uint8_t health = 100, wanted = 0;
    uint16_t shots = 0;
};
std::string encode_body(const BodyState& body);
bool decode_body(const std::string& data, BodyState* body);
// Внешность: ключи надетых вещей. revision растёт при каждой смене одежды.
constexpr size_t LOOK_MAX = 48;
struct LookState {
    uint32_t revision = 0;
    std::vector<uint32_t> items;
};
std::string encode_look(const LookState& look);
bool decode_look(const std::string& data, LookState* look);
// Свой пинг до сервера, мс: игроки сессии показывают его рядом с ником.
std::string encode_ping(int rtt);
bool decode_ping(const std::string& data, int* rtt);
// Надёжные события. Кадры состояния можно терять — следующий кадр их заменит. События — нет: смерть, возрождение,
// посадка, чат должны дойти ровно один раз и по порядку. У каждого события номер в потоке отправителя; поток
// помечен случайной эпохой (перезапуск мода — новый поток). Получатель подтверждает номера (ACK), отправитель
// повторяет событие, пока не подтвердят все, кто был в сессии в момент отправки, но не дольше EXPIRE секунд.
// Очередь не выбрасывает старые события при переполнении: новое просто не принимается (post вернёт false).
enum EventType : uint8_t { EV_CHAT = 1, EV_DIED = 2, EV_RESPAWNED = 3, EV_ENTER = 4, EV_EXIT = 5, EV_WRECKED = 6, EV_HIT = 7, EV_KILL = 8 };
struct Event {
    uint32_t seq = 0;
    uint8_t type = 0;
    std::string payload;
};
constexpr size_t EVENT_PAYLOAD_MAX = 200;
// first — самый старый номер, ещё ждущий подтверждения у отправителя: новичок начинает поток с него.
std::string encode_event(uint32_t stream, uint32_t first, const Event& event);
bool decode_event(const std::string& data, uint32_t* stream, uint32_t* first, Event* event);
std::string encode_ack(int to, uint32_t stream, const std::vector<uint32_t>& seqs);
bool decode_ack(const std::string& data, int* to, uint32_t* stream, std::vector<uint32_t>* seqs);
// Содержимое событий: место (смерть, возрождение) и машина с местом в ней (посадка, выход).
std::string event_place(const float pos[3]);
bool read_place(const std::string& payload, float pos[3]);
std::string event_car(uint32_t car_id, int8_t seat);
bool read_car(const std::string& payload, uint32_t* car_id, int8_t* seat);
// Попадание по копии игрока: кто ранен (номер участника), сколько здоровья отнять, чем (оружие; 0 — машиной или неизвестно).
// Урон отнимает мод раненого у себя: его здоровье ведёт только он.
constexpr int HIT_MAX = 1000;
std::string event_hit(int target, int amount, uint32_t weapon);
bool read_hit(const std::string& payload, int* target, int* amount, uint32_t* weapon);
// Кто убил отправителя (для списка убийств): номер участника (0 — никто: разбился, утонул, сам) и оружие (0 — неизвестно).
std::string event_kill(int killer, uint32_t weapon);
bool read_kill(const std::string& payload, int* killer, uint32_t* weapon);

class EventOut {
public:
    static constexpr size_t QUEUE = 64;
    static constexpr double EXPIRE = 15;
    explicit EventOut(uint32_t stream = 0) : stream_(stream) {}
    uint32_t stream() const { return stream_; }
    // waiters — кто должен подтвердить (участники сессии, кроме нас). false — очередь полна.
    bool post(uint8_t type, const std::string& payload, const std::vector<int>& waiters, double now);
    void ack(int from, uint32_t stream, uint32_t seq);
    void left(int member);  // ушедший игрок больше не держит события в очереди
    // Пакеты, которые пора отправить: новые сразу, неподтверждённые — повторно через max(0.25 с, 1.5 пинга), с растущим шагом.
    std::vector<std::string> due(double now, int rtt_ms);
    size_t pending() const { return queue_.size(); }
    uint64_t resent = 0, expired = 0, refused = 0;
private:
    struct Pending {
        Event event;
        std::vector<int> waiters;
        double posted = 0, next = 0, step = 0;
        bool sent = false;
    };
    uint32_t stream_, seq_ = 0;
    std::vector<Pending> queue_;
};
class EventIn {
public:
    static constexpr double GAP_WAIT = 3;  // столько ждём пропущенное событие, потом идём дальше без него
    // Принять событие. true — подтвердить (в том числе дубль: наше прошлое подтверждение могло потеряться).
    // Готовые по порядку события добавляются в deliver.
    bool accept(uint32_t stream, uint32_t first, const Event& event, double now, std::vector<Event>* deliver);
    // Пропущенное событие так и не пришло за GAP_WAIT: отдать то, что ждёт за ним.
    void flush(double now, std::vector<Event>* deliver);
    uint64_t duplicates = 0, skipped = 0;
private:
    uint32_t stream_ = 0, next_ = 1;
    bool started_ = false;
    std::vector<uint32_t> retired_;
    std::vector<Event> held_;
    double gap_since_ = 0;
};
// Повреждения машины. Решает владелец: его настоящая машина сталкивается и получает урон в его игре, а копии у
// остальных неуязвимы и только повторяют присланное состояние — урон не считается дважды и не расходится.
// revision растёт при каждом изменении: запоздавший пакет со старым состоянием не откатывает новое.
struct CarDamage {
    uint32_t car_id = 0;
    uint16_t revision = 0;
    int16_t engine = 1000;  // -4000..1000: ниже нуля двигатель дымит и глохнет, -4000 — горит
    uint16_t body = 1000;   // 0..1000
    int16_t tank = 1000;    // -1000..1000
    uint8_t tyres = 0;      // проколотые колёса, по биту на колесо 0..7
    uint8_t windows = 0;    // разбитые стёкла, по биту на стекло 0..7
    bool wrecked = false;   // машина взорвана
};
std::string encode_damage(const CarDamage& damage);
bool decode_damage(const std::string& data, CarDamage* damage);
// Заметно ли изменилось: здоровье больше чем на 5 единиц, шины, стёкла, взрыв.
bool damage_changed(const CarDamage& now, const CarDamage& sent);
// Новее ли b, чем a, для той же машины (номер ревизии по кругу).
bool damage_newer(const CarDamage& b, const CarDamage& a);
// Нужно ли сначала починить копию: у владельца стало лучше (починил), а копию «испортить обратно» нельзя.
bool damage_repaired(const CarDamage& now, const CarDamage& applied);
// Мир сессии: время суток и погода. Ведёт хост (его назначает сервер; ушёл — сервер назначает следующего),
// остальные подтягиваются к нему. seq растёт с каждым пакетом: запоздавший старый не откатывает новый.
struct WorldState {
    uint16_t seq = 0;
    uint8_t hour = 12, minute = 0, second = 0;
    uint32_t weather_from = 0, weather_to = 0;  // погода «была» и «станет», хеши названий
    uint16_t blend = 0;                         // переход между ними, 0..65535
};
std::string encode_world(const WorldState& world);
bool decode_world(const std::string& data, WorldState* world);
bool world_newer(const WorldState& b, const WorldState& a);
// Разница часов в игровых секундах, хост минус мы, по кратчайшей стороне суток: -43200..43199.
int clock_difference(int ours_seconds, int host_seconds);
// Нужно ли переставить часы: расхождение больше CLOCK_SLACK игровых секунд (это 2 реальные секунды).
constexpr int CLOCK_SLACK = 60;
bool clock_needs_set(int ours_seconds, int host_seconds);
// Общие прохожие и машины. Игроки ближе CROWD_RADIUS друг к другу видят один трафик: его ведёт «источник» —
// игрок с наименьшим номером в группе. Его игра создаёт прохожих и машины как обычно и рассылает, где они;
// у остальных свой трафик погашен, а вместо него стоят копии трафика источника.
constexpr float CROWD_RADIUS = 150.f;
constexpr float CROWD_RANGE = 120.f;  // источник шлёт то, что ближе этого к нему или к кому-то из ведомых
constexpr size_t CROWD_MAX = 24;      // столько влезает в один пакет
struct CrowdItem {
    uint16_t id = 0;            // номер у источника, постоянный, пока сущность жива
    uint64_t model = 0;
    float pos[3]{}, heading = 0;
};
std::string encode_crowd(uint16_t seq, const std::vector<CrowdItem>& items);
bool decode_crowd(const std::string& data, uint16_t* seq, std::vector<CrowdItem>* items);
struct CrowdPlace {
    int member = 0;
    float pos[3]{};
};
// Кто для кого источник: по возрастанию номера; игрок рядом (ближе radius) с источником меньшего номера —
// его ведомый, иначе сам источник. Одинаково у всех, кто видит одни и те же позиции.
std::map<int, int> crowd_sources(std::vector<CrowdPlace> players, float radius);
// Что отправить: до limit штук, сначала ближайшие к кому-то из points; дальше range — не отправляем.
std::vector<CrowdItem> crowd_pick(std::vector<CrowdItem> items, const std::vector<CrowdPlace>& points, float range, size_t limit);
// Стоящая машина из реестра: её владелец (за рулём никого) шлёт, где она, раз в секунду и сразу, когда её сдвинули.
struct ParkedCar {
    uint32_t id = 0;
    uint16_t epoch = 0;
    uint64_t model = 0;
    float pos[3]{}, rot[3]{};
};
std::string encode_parked(const ParkedCar& car);
bool decode_parked(const std::string& data, ParkedCar* car);
std::string encode_chat(uint32_t id, const std::string& text);
bool decode_chat(const std::string& data, uint32_t* id, std::string* text);
// Ник и чат: печатный UTF-8 без управляющих символов, не длиннее limit байт (по целым символам).
std::string clean_text(const std::string& text, size_t limit);
bool parse_server(const std::string& text, std::string* host, uint16_t* port);

// Информация о сервере для списка в лаунчере: имя и число игроков, без номеров сессий.
struct ServerInfo {
    std::string name, mode, language;
    int max_members = 0, sessions = 0, players = 0, ping = -1;
    int max_players = 0;  // игроков на весь сервер, 0 — без ограничения
};
struct PlayerEntry {
    std::string nick;
    uint32_t seconds = 0;
};
using Rules = std::vector<std::pair<std::string, std::string>>;
bool decode_info(const std::string& packet, ServerInfo* info);
bool decode_players(const std::string& packet, int* total, std::vector<PlayerEntry>* players);
bool decode_rules(const std::string& packet, Rules* rules);
// Блокирующие запросы: ждут ответа не дольше timeout_ms. Для фонового потока, не для игрового тика.
bool query_server(const std::string& server, int timeout_ms, ServerInfo* info);
bool query_players(const std::string& server, int timeout_ms, int* total, std::vector<PlayerEntry>* players);
bool query_rules(const std::string& server, int timeout_ms, Rules* rules);
// Счётчик онлайн: отмечает эту игру случайным номером запуска id и узнаёт, сколько игр с модом сейчас отмечено.
bool decode_online(const std::string& packet, int* online);
// Общий чат и голос (lobby_net.cpp): подписка по cookie от сервера, строки чата, кадры Opus.
// voice: слушать и говорить голосом (лаунчер подписывается без голоса).
std::string encode_listen(const uint8_t id[16], const uint8_t cookie[4], bool voice);
bool decode_hello(const std::string& packet, uint8_t cookie[4], bool* listening);
std::string encode_say(const uint8_t id[16], const uint8_t cookie[4], const std::string& nick, const std::string& text);
bool decode_line(const std::string& packet, uint32_t* seq, uint32_t* time, std::string* nick, std::string* text);
// Список убийств на сервере: KILL — сообщить (killer пустой — погиб сам), KILLED — строка списка от сервера.
std::string encode_kill_report(const uint8_t id[16], const uint8_t cookie[4], const std::string& killer, const std::string& victim,
                               uint32_t weapon);
bool decode_killed(const std::string& packet, uint32_t* seq, uint32_t* time, std::string* killer, std::string* victim, uint32_t* weapon);
// История: строки с номерами меньше before (0xFFFFFFFF — самые новые); сервер отвечает строками и RANGE.
std::string encode_history(const uint8_t id[16], const uint8_t cookie[4], uint32_t before, uint8_t count);
bool decode_range(const std::string& packet, uint32_t* first, uint32_t* last);
bool decode_denied(const std::string& packet, int* what);  // 1 слишком часто, 2 эфир занят
std::string encode_voice(const uint8_t id[16], const uint8_t cookie[4], uint16_t seq, const std::string& nick, const std::string& frame);
bool decode_voice(const std::string& packet, uint16_t* speaker, uint16_t* seq, std::string* nick, std::string* frame);
bool query_online(const std::string& server, const uint8_t id[16], int timeout_ms, int* online);
// Скин игрока на сервере: модель персонажа и надетые вещи по постоянному ключу игрока (секрет из настроек мода).
struct Skin {
    uint64_t model = 0;
    std::vector<uint32_t> look;
};
std::string encode_skin_get(const uint8_t key[16]);
std::string encode_skin_save(const uint8_t key[16], const Skin& skin);
bool decode_skin(const std::string& packet, bool* found, Skin* skin);
bool decode_saved(const std::string& packet, bool* ok);
// Блокирующие (для фонового потока): found — сервер помнит скин за этим ключом.
bool query_skin(const std::string& server, const uint8_t key[16], int timeout_ms, bool* found, Skin* skin);
bool save_skin(const std::string& server, const uint8_t key[16], const Skin& skin, int timeout_ms);

// Автоподключение из лаунчера: переменные окружения процесса игры, пароль не пишется на диск.
struct AutoConnect {
    std::string server, nick, password;
    uint32_t session = 0;
    bool create = false, publish = true;
};
bool take_auto_connect(AutoConnect* out);
// Обратное: положить подключение в переменные окружения процесса. Так горячая замена кода передаёт текущую
// сессию новой сборке, и та подключается заново (take_auto_connect сразу их стирает).
void put_auto_connect(const AutoConnect& in);

enum class State { Off, Connecting, Online, Failed };
enum Error { ERR_NONE, ERR_TAKEN, ERR_WRONG, ERR_FULL, ERR_RATE, ERR_GONE, ERR_ADDRESS, ERR_SOCKET, ERR_TIMEOUT, ERR_CRYPTO, ERR_LOST, ERR_SERVER_FULL, ERR_NICK, ERR_NICK_TAKEN };

// Сетевая диагностика: всё считается с начала подключения, скорость «в секунду» получает RateMeter.
struct Traffic {
    uint64_t packets_in = 0, packets_out = 0, bytes_in = 0, bytes_out = 0;
    uint64_t lost = 0;         // пропуски в счётчике пакетов друзей: пакет потерялся по дороге
    uint64_t dropped = 0;      // отброшены: повтор, опоздавший, не расшифровался
    uint64_t queue_drops = 0;  // не влезли в очередь отправки или приёма
    int jitter = 0;            // разброс пинга, мс
};
// Сколько пакетов пропало между двумя подряд принятыми номерами одного отправителя (больше 1000 — считаем 0: это сбой счёта).
uint64_t loss_gap(uint64_t previous, uint64_t next);
// Новый разброс пинга по новому замеру (сглаживание 1/8, как в RTP).
int jitter_step(int jitter, int previous_rtt, int rtt);
// Скорость по растущему счётчику: обновляется раз в секунду.
class RateMeter {
public:
    double update(double now, uint64_t total);
    double value() const { return rate_; }
private:
    double at_ = -1, rate_ = 0;
    uint64_t total_ = 0;
};
// История пинга для диагностики: точка раз в полсекунды, последние 60 (30 с). Минимум — путь без очередей,
// среднее — что игрок чувствует, разброс — насколько оно скачет.
class RttHistory {
public:
    static constexpr size_t KEEP = 60;
    void add(double now, int rtt);
    int min() const;
    int average() const;
    int max() const;
    const std::vector<int>& values() const { return values_; }
private:
    std::vector<int> values_;
    double next_ = 0;
};
// Проверки входящих данных. Шифрование отсекает чужие и повторённые пакеты, а эти — неправдоподобное содержимое.
// Телепорт: так быстро не ездят (больше 150 м/с и дальше 30 м). Это не ошибка — меню телепортирует, —
// но плавно вести копию через полкарты нельзя: буфер сбрасывается, копия переносится сразу.
bool is_teleport(const float from[3], const float to[3], double seconds);
// Учёт заявок на машины: кто сейчас ведёт машину с этим номером. Заявка слабее известной (claim_wins) отклоняется:
// копию машины ведёт только победитель спора, пока проигравший не уступит у себя.
class ClaimBook {
public:
    bool accept(uint32_t car_id, uint16_t epoch, int member);
    // Решение сервера: записывается как есть, без спора — сервер видит заявки всех и уже рассудил.
    void force(uint32_t car_id, uint16_t epoch, int member);
    void forget_object(uint32_t car_id);
    void forget(int member);
    int owner(uint32_t car_id) const;
    size_t size() const { return claims_.size(); }
private:
    struct Claim { uint32_t id; uint16_t epoch; int member; };
    std::vector<Claim> claims_;
};
// Жизнь копии: «мёртв» принимается сразу, «жив» после смерти — только через RESPAWN_MIN секунд.
// UDP может переставить пакеты: запоздавший «жив» не должен поднимать только что погибшую копию.
class LifeGuard {
public:
    static constexpr double RESPAWN_MIN = 1.5;
    // Подтверждённое событием (смерть, возрождение) — сразу, без ожидания: его порядок гарантирует поток событий.
    // Ещё секунду после события запоздавшие кадры тела с обратным состоянием не учитываются.
    void force(bool dead, double now)
    {
        dead_ = dead;
        since_ = dead ? now : now - RESPAWN_MIN;
        locked_ = now + 1.0;
    }
    // Возвращает, мёртв ли игрок для нас. *corrected = true — пакет говорил другое.
    bool update(bool reported_dead, double now, bool* corrected = nullptr);
private:
    bool dead_ = false;
    double since_ = 0, locked_ = 0;
};
// Движение призраков. Своя модель: предсказание по скорости (dead reckoning) и для машин регулятор скорости
// с пропорциональной частью и накопленной поправкой. Резкий перенос (snap) — только при большом расхождении.
// Параметры синхронизации, которые сервер может подбирать на ходу (автоподбор по рывкам у игроков).
// У каждого — значение по умолчанию и жёсткие границы: что бы ни прислал сервер, мод выйдет за них не может.
enum TuneId : uint8_t {
    TUNE_DELAY_MIN,     // наименьший запас буфера копии, с
    TUNE_JITTER_K,      // во сколько раз неровность сети добавляется к запасу
    TUNE_PREDICT_CAR,   // сколько машина идёт наугад, когда кадров нет, с
    TUNE_WALK_GLIDE,    // насколько далеко пешеход «докатывается» наугад: путь до v·τ, τ в с
    TUNE_BLEND_TIME,    // за сколько копия сходится к верному месту после движения наугад, с
    TUNE_CAR_GAIN,      // как сильно машину тянет к нужной точке, 1/с
    TUNE_CAR_BIAS,      // как быстро набирается поправка на постоянное отставание машины, 1/с²
    TUNE_CAR_SNAP,      // при какой ошибке машину переносят сразу (плюс 0,3 м на каждый м/с), м
    TUNE_NEAR_RATE,     // кадров в секунду рядом с другими игроками
    TUNE_WALK_LEAD,     // насколько вперёд по скорости ставится цель шага пешехода, с
    TUNE_WALK_STUCK,    // сколько пешеход может отставать больше 2,5 м, прежде чем его перенесут, с
    TUNE_WALK_PULL,     // как быстро стоящий пешеход подтягивается к точке, 1/с
    TUNE_COUNT
};
struct TuneRange {
    const char* name;
    float value, low, high;
};
const TuneRange& tune_range(int id);
// Текущее значение (в границах). Меняется только в потоке игры: при приходе настроек от сервера.
float tuned(TuneId id);
// Применить присланные сервером значения: каждое зажимается в свои границы; set — номер набора у сервера.
void set_tuning(const std::vector<std::pair<uint8_t, float>>& values, uint32_t set);
void reset_tuning();
uint32_t tuning_set();

constexpr float PREDICT_MAX = 0.25f;  // дальше 0.25 с вперёд не угадываем: на повороте копия уедет не туда и вернётся рывком
// Где объект сейчас по последнему кадру возрастом age секунд. vertical = false: высоту не продолжаем (пешеход идёт по земле).
void predict(const float pos[3], const float vel[3], double age, bool vertical, float out[3]);
// Буфер интерполяции: копия друга показывается чуть в прошлом, между двумя настоящими снимками, а не догоняет
// последний. Задержка подстраивается под неровность прихода пакетов (джиттер): ровная сеть — 70 мс, рваная — до 250 мс.
// Если новых снимков нет дольше задержки, положение продолжается по скорости, но не дальше PREDICT_MAX.
// Поворот машины между двумя положениями (углы игры, градусы) по кратчайшей дуге; t > 1 — продолжение с той же
// скоростью вращения.
void rotation_slerp(const float from[3], const float to[3], float t, float out[3]);
struct Pose {
    float pos[3]{}, vel[3]{}, heading = 0, speed = 0;
    float car_pos[3]{}, car_rot[3]{}, car_vel[3]{};
    bool extrapolated = false;
    bool in_car = false;
    uint32_t car_id = 0;
    uint16_t car_epoch = 0;
    uint64_t car_model = 0;
    float car_yaw_rate = 0; // radians/second on the snapshot timeline
    bool car_yaw_valid = false;
};
class Interpolator {
public:
    static constexpr size_t KEEP = 32;
    static constexpr double DELAY_MIN = 0.05, DELAY_MAX = 0.25;
    // sent_ms — часы отправителя; arrived — наши часы, с. Возвращает false для дубля или кадра старше буфера.
    bool push(const PlayerState& state, uint32_t sent_ms, double arrived);
    bool sample(double now, double dt, Pose* out);
    void reset();
    double delay() const { return delay_; }
    double jitter() const { return jitter_; }
    size_t size() const { return frames_.size(); }

private:
    struct Frame {
        double sent = 0;  // часы отправителя, развёрнутые из 32 бит, с
        PlayerState state;
    };
    std::vector<Frame> frames_;
    double base_ = 0, offset_ = 0, jitter_ = 0, interval_ = 1.0 / 15, delay_ = DELAY_MIN;
    double used_offset_ = 0;  // смещение часов, по которому показываем: догоняет offset_ плавно
    uint32_t last_ms_ = 0;
    bool started_ = false, sampled_ = false;
    std::vector<double> offsets_;  // последние (arrived - sent): минимум — путь без задержек в очередях
    double target_delay() const;
    bool sample_raw(double now, double dt, Pose* out);
    // Сглаживание после движения наугад: где копия была, и поправка, которая гаснет за ~0,1 с.
    static constexpr float BLEND_MAX = 3.f;
    bool shown_ = false, shown_extra_ = false, shown_car_ = false;
    double last_playback_ = -1e30;
    double newest_ = -1;  // новейший кадр при прошлой выборке: поправку берём, только когда пришли новые кадры
    float shown_pos_[3]{}, shown_heading_ = 0, shown_rot_[3]{};
    float fix_pos_[3]{}, fix_heading_ = 0, fix_rot_[3]{};
    float shown_car_pos_[3]{}, shown_car_vel_[3]{}, fix_car_pos_[3]{};
    float shown_car_yaw_rate_ = 0;
    uint32_t shown_car_id_ = 0;
    uint16_t shown_car_epoch_ = 0;
    uint64_t shown_car_model_ = 0;
};
// Ведение копии машины скоростью: машину двигает физика игры (колёса крутятся, подвеска работает), а мы каждый
// кадр говорим ей скорость. Место ставим сами только при большом расхождении и когда машина встала.
// Основа формулы — из разбора ViceOnline v0.6 (0x869ff–0x86a83): скорость друга + поправка к месту, ограниченная
// ±(4 + 0.25·скорость). Наше: накопленная поправка по ошибке места (вместо их фильтра по скорости), всё не зависит
// от FPS, режим покоя с гистерезисом, слабая поправка во время удара, пауза между переносами.
struct CarDrive {
    bool started = false, resting = false;
    float last_pos[3]{}, last_target[3]{}, last_velocity[3]{}, command[3]{};
    float correction[3]{}, correction_rate[3]{}, measured_velocity[3]{};
    bool correction_valid = false;
    float carry[2]{};            // накопленная поправка вдоль и поперёк хода, м/с
    float lost[2]{};             // сколько скорости игра в среднем не отдаёт, м/с
    float pace = 1;              // 1 — цель идёт; к 0 — цель замерла, копия сбрасывает ход
    bool command_valid = false;  // прошлый кадр вёл скоростью (а не переносил) — его можно сравнить с фактом
    double contact_until = 0, snapped_at = -100;
};
struct DriveCommand {
    bool place = false;    // поставить копию в точку цели (первый кадр, перенос, остановка)
    bool snap = false;     // это перенос из-за большого расхождения
    bool rest = false;     // машина стоит: физику не трогаем
    bool contact = false;  // копию что-то держит или толкнуло: поправляем мягче
    float velocity[3]{};
    float error = 0;       // расстояние копии до цели, м
};
constexpr float REST_ENTER_SPEED = 0.3f, REST_LEAVE_SPEED = 0.6f, REST_ENTER_GAP = 0.2f, REST_LEAVE_GAP = 0.6f;
constexpr double SNAP_PAUSE = 0.5, CONTACT_HOLD = 0.4;
// Самый длинный кадр, который считаем как есть: игра за такой кадр и правда проезжает всё это время, и если его
// обрезать, копия «пролетает» больше заказанного — это выглядит как удар.
constexpr float DRIVE_STEP_MAX = 0.4f;
// Сила поправки к месту (1/с) и доля скорости цели, взятая по её пути. Подобраны прогоном записи из игры
// (sync-tests --replay). Car Sync 2.0 uses tuned(TUNE_CAR_GAIN) instead of the old fixed gain.
constexpr float DRIVE_GAIN = 3.f, DRIVE_PATH_SHARE = 0.4f;
float car_snap_distance(float speed);
// Копия дальше, чем игра считает физику? С гистерезисом, чтобы на границе не переключаться каждый кадр.
constexpr float PHYSICS_LEAVE = 90.f, PHYSICS_ENTER = 75.f;
bool car_beyond_physics(bool was_beyond, float distance);
// Пассажир и водитель едут в одной машине? seen — где машину видит пассажир, real — где она у водителя (или у нас).
// Пассажир присылает место своей копии, а она отстаёт на задержку сети туда и обратно, поэтому допуск растёт со
// скоростью. Уже посаженного высаживаем только при заметно большем расхождении — чтобы не мигала вторая машина.
bool same_ride(const float seen[3], const float real[3], float speed, bool seated);
// Шаг «часов движения» за кадр. Физика игры двигает всё по игровому таймеру, а он расходится с настоящими часами на
// ±8% в каждом кадре — по ним и меряем движение. Таймер стоит или прыгнул (пауза, загрузка) — берём настоящий шаг.
double motion_step(double wall, double game);
// Копии задали скорость, а она висит на месте и не на колёсах: игра ещё не считает физику вокруг неё. Тогда на секунду
// ведём её координатами, потом пробуем физику снова. Упор в стену сюда не попадает — там машина стоит на колёсах.
struct CarStall {
    bool seen = false;
    float last[3]{};
    float still = 0;   // сколько секунд подряд не двигается
    double until = 0;  // до этого момента вести координатами
};
constexpr float STALL_AFTER = 0.5f;
constexpr double STALL_HOLD = 1.0;
bool car_stalled(CarStall& stall, const float current[3], float asked_speed, bool on_wheels, double now, float dt);
// target и target_velocity — из буфера на момент показа (задержка сети там уже учтена), current — где копия сейчас.
DriveCommand car_drive(CarDrive& drive, const float target[3], const float target_velocity[3], const float current[3], double now, float dt);
struct Status {
    State state = State::Off;
    Error error = ERR_NONE;
    uint32_t session = 0;
    int member = 0, host = 0, rtt = -1;
    bool server_alive = true;
    std::vector<int> members;
    Traffic traffic;
};
struct Message {
    int member = 0;
    std::string data;
    // Когда пакет пришёл — по часам steady_clock сетевого потока, в секундах (0 — неизвестно). Игра забирает пакеты
    // раз в кадр, и при 18 FPS время прихода по кадру ошибается до 55 мс: буфер копии принимал это за неровность сети.
    double arrived = 0;
    bool reordered = false;
};
// Сейчас по тем же часам, что Message::arrived.
double steady_seconds();
// Решение сервера о владельце объекта реестра (машины). owner 0 — ничья (рядом никого), 255 — удалена.
struct OwnerNote {
    uint32_t object = 0;
    int owner = 0;
    uint16_t epoch = 0;
};
constexpr int OWNER_NONE = 0, OWNER_REMOVED = 255;
enum ClaimFlag : uint8_t { CLAIM_REPORT = 0, CLAIM_DRIVE = 1, CLAIM_GONE = 2 };

class Link {
public:
    ~Link() { stop(); }
    // create: создать сессию с этим номером (хост) или войти в существующую. public_nick не пустой —
    // показать этот ник в списке игроков сервера (сервер видит только его, не данные игры).
    bool start(const std::string& server, bool create, uint32_t session, const std::string& password,
               const std::string& public_nick = {});
    void stop();
    Status status();
    // near — кадр движения: сервер перешлёт его целиком только тем, кто ближе 424 м, дальним — раз в секунду.
    void send(const std::string& plain, bool nearby = false);
    std::vector<Message> receive();
    // Где мы (для области интереса на сервере): отправляется раз в секунду, в целых метрах.
    void where(const float pos[3]);
    // Заявка в реестр объектов сервера: о машине, которой мы владеем или за рулём которой сидим.
    void claim(uint32_t object, uint8_t flags, uint16_t epoch, const float pos[3]);
    // Решения сервера о владельцах с прошлого вызова.
    std::vector<OwnerNote> owners();
    // Новые настройки синхронизации от сервера (false — не было). Забирает их.
    bool tuning(uint32_t* set, std::vector<std::pair<uint8_t, float>>* values);
    // Кусок журнала синхронизации — серверу (он сохраняет его для разбора), до 1000 байт.
    void report(const std::string& text);
private:
    void run();
    void finish(Error error);
    std::mutex lock_;
    std::thread thread_;
    std::atomic<bool> quit_{false};
    Status status_;
    std::deque<std::pair<std::string, bool>> outgoing_;
    std::deque<Message> incoming_;
    std::deque<std::pair<uint8_t, std::string>> control_;  // служебные пакеты серверу: тип и тело без заголовка
    std::vector<OwnerNote> owners_;
    bool tune_new_ = false;
    uint32_t tune_set_ = 0;
    std::vector<std::pair<uint8_t, float>> tune_;
    int32_t where_[3]{};
    bool where_set_ = false;
    std::string host_, public_nick_;
    uint16_t port_ = DEFAULT_PORT;
    bool create_ = false;
    uint8_t key_[32]{}, verifier_[32]{};
};

}
