// project: TheVild
#pragma once
#include "suite.h"
#include "coop_net.h"
#include <condition_variable>
#include <set>

// ===== lobby_net =====
// project: TheVild
// Общий чат и голос LeoniX: клиент сервера-посредника для мода и лаунчера. Свой поток и свой сокет: игровой
// тик и окно лаунчера только кладут сообщения и забирают пришедшее, сеть их не задерживает.


namespace tv::coop {

struct LobbyLine {
    uint32_t seq = 0, time = 0;  // номер строки на сервере (по нему порядок) и время Unix; у своих подсказок 0
    std::string nick, text;
};
struct VoicePacket {
    uint16_t speaker = 0, seq = 0;
    std::string nick, frame;  // кадр Opus 20 мс
};
struct LobbyKill {
    uint32_t seq = 0, time = 0;
    std::string killer, victim;  // killer пустой — погиб сам
    uint32_t weapon = 0;
};
enum class LobbyState { Off, Connecting, Online };

class Lobby {
public:
    ~Lobby() { stop(); }
    // Подписаться на общий чат сервера; voice — ещё и на голос. Повторный вызов с тем же сервером ничего не
    // делает, с другим — переподключается.
    void start(const std::string& server, bool voice);
    void stop();
    LobbyState state() const { return state_; }
    // false — ещё не подписаны: сообщение не отправлено.
    bool say(const std::string& nick, const std::string& text);
    void send_voice(uint16_t seq, const std::string& nick, const std::string& frame);
    // Сообщить серверу об убийстве: он хранит список и рассылает его всем. false — ещё не подписаны.
    bool report_kill(const std::string& killer, const std::string& victim, uint32_t weapon);
    std::vector<LobbyKill> take_kills();
    std::vector<LobbyLine> take_lines();
    std::vector<VoicePacket> take_voice();
    int take_denied();  // 0 — нет, 1 слишком часто, 2 эфир занят
    // Подгрузить до 50 строк старше before; пришедшие строки отдаёт take_lines (порядок — по seq).
    bool request_history(uint32_t before);
    // Номера самой старой и самой новой строки истории на сервере; 0 — ещё неизвестно или пусто.
    uint32_t history_first() const { return first_; }
    uint32_t history_last() const { return last_; }
private:
    void run();
    void deliver(const std::string& packet);
    std::mutex lock_;
    std::condition_variable wake_;
    std::thread thread_;
    bool quit_ = false;
    std::atomic<LobbyState> state_{LobbyState::Off};
    std::atomic<uintptr_t> socket_{~uintptr_t(0)};
    std::string server_;
    bool voice_ = false;
    uint8_t id_[16]{}, cookie_[4]{};
    std::deque<LobbyLine> lines_;
    std::deque<VoicePacket> voice_in_;
    std::deque<LobbyKill> kills_;
    std::set<uint32_t> kills_seen_;
    std::set<uint32_t> seen_;  // номера полученных строк: повтор истории после переподписки не дублируется
    std::atomic<uint32_t> first_{0}, last_{0};
    int denied_ = 0;
};

}  // namespace tv::coop

// ===== voice =====
// project: TheVild
// Голосовой чат: микрофон открывается, только пока держат клавишу; Opus 20 мс, 24 кбит/с моно 48 кГц.
// Свой поток для звука: игровой тик только сообщает, держат ли клавишу, и рисует, кто говорит.

namespace tv {
// Каждый кадр: enabled — голос включён (слушать других); говорить — пока key зажата и can_talk.
void voice_tick(coop::Lobby& lobby, bool enabled, bool can_talk, int key, const std::string& nick);
void voice_volume(int percent);
// Микрофон по имени из Windows ("" — по умолчанию) и его усиление в процентах.
void voice_input(const std::string& device, int gain);
void voice_stop();
// Для панели игроков: идёт ли сейчас наш голос в эфир и говорит ли игрок с этим ником.
bool voice_ready();
bool voice_sending();
bool voice_speaking(const std::string& nick);
// Значок микрофона высотой h (доля высоты экрана), левый верхний угол x, y. muted — перечёркнутый.
void draw_mic(float x, float y, float h, float aspect, uint32_t color, bool muted = false);
}  // namespace tv

// ===== coop_body =====
// project: TheVild
// Совместная игра, этап «персонаж»: поза, оружие, прицел, здоровье, розыск и одежда. Свои функции игры — отдельно
// от coop.cpp: если какой-то из них в игре нет, отключается только это, а призраки друзей остаются.

namespace tv {
// Что уже сделано с призраком: применяем только изменения, а не каждый кадр заново.
struct BodyApplied {
    uint32_t weapon = 0;
    int weapon_tries = 0;
    double weapon_check_at = 0;
    bool dead = false, reloading = false;
    uint16_t shots = 0;
    bool shots_known = false;
    uint32_t look_revision = 0;
    bool look_done = false;
};
bool coop_body_available();
// Сколько игровых задач (выдача оружия и одежды) запущено — для сетевой диагностики.
uint64_t coop_body_tasks();
void coop_body_missing(uint64_t id);
// Свой персонаж. sample — каждый кадр (считает выстрелы), read — когда отправляем.
void coop_body_sample();
coop::BodyState coop_body_read();
// Надетые вещи своего персонажа; false — прочитать не удалось.
bool coop_look_read(std::vector<uint32_t>* items);
// Призрак друга. combat — выстрелы и перезарядка (экспериментально).
void coop_body_apply(Ped ped, const coop::BodyState& body, BodyApplied& applied, bool combat);
void coop_look_apply(Ped ped, const coop::LookState& look, BodyApplied& applied);
}

// ===== coop_damage =====
// project: TheVild
// Совместная игра, этап «повреждения машин»: здоровье двигателя, кузова и бака, шины, стёкла, взрыв.
// Свои функции игры — отдельно от coop.cpp: если какой-то из них в игре нет, отключается только это.

namespace tv {
// Что уже сделано с копией машины: применяем только изменения.
struct DamageApplied {
    coop::CarDamage last;
    bool known = false, exploded = false;
};
bool coop_damage_available();
void coop_damage_missing(uint64_t id);
// Своя машина: прочитать её состояние (номер и ревизию ставит вызывающий).
coop::CarDamage coop_damage_read(Vehicle car);
// Копия машины друга: привести к присланному состоянию.
void coop_damage_apply(Vehicle car, const coop::CarDamage& damage, DamageApplied& applied);
// Взорвать копию (событие «машина взорвана»). Повторный вызов ничего не делает.
void coop_damage_explode(Vehicle car, DamageApplied& applied);
}  // namespace tv

// ===== coop_world =====
// project: TheVild
// Совместная игра, этап «мир»: время суток и погода от хоста сессии.
// Свои функции игры — отдельно от coop.cpp: если какой-то из них в игре нет, отключается только это.

namespace tv {
bool coop_world_available();
void coop_world_missing(uint64_t id);
// Хост: прочитать время и погоду своей игры (seq ставит вызывающий).
coop::WorldState coop_world_read();
// Остальные: подтянуться к хосту. Часы переставляются при расхождении больше минуты игрового времени,
// погода ставится та же, с той же стадией перехода. Возвращает true, если часы пришлось переставить.
bool coop_world_apply(const coop::WorldState& host);
}  // namespace tv

// ===== coop_crowd =====
// project: TheVild
// Совместная игра, этап «общий трафик»: прохожие и машины на дорогах одни и те же у игроков, стоящих рядом.
// Свои функции игры — отдельно от coop.cpp: если какой-то из них в игре нет, отключается только это.

namespace tv {
// Повороты в совместной игре — в градусах. Эта сборка игры читает и задаёт их в радианах (GET_ENTITY_HEADING даёт
// 0…6,28, GET_ENTITY_ROTATION — ±3,14): мод сам определяет единицу по направлению персонажа и переводит. Без этого
// поворот, переданный как ±3,14, сглаживался как градусы, и копия машины на ±180° делала полный оборот.
void coop_angles_calibrate();
float game_angle_scale();                    // градусов в единице игры: 1 или 57,3
float to_game_angle(float degrees);
float game_heading(Entity entity);           // градусы
void set_game_heading(Entity entity, float degrees);
Vector3 game_rotation(Entity entity);        // градусы, порядок 2
void set_game_rotation(Entity entity, Vector3 degrees);
bool coop_crowd_available();
void coop_crowd_missing(uint64_t id);

// Источник. scan — каждый кадр: по одной пробе «ближайший прохожий / ближайшая машина» у точек вокруг нас и
// ведомых, найденное запоминается. collect — то, что известно и ещё существует, с текущими позициями.
void coop_crowd_scan(const std::vector<coop::CrowdPlace>& points);
std::vector<coop::CrowdItem> coop_crowd_collect(const std::vector<coop::CrowdPlace>& points);

// Ведомый. suppress — каждый кадр: свой трафик не появляется, уже бывший рядом убирается понемногу.
void coop_crowd_suppress(double now);
void coop_world_empty(double now);  // пустой город: без прохожих, трафика и полиции
void coop_crowd_receive(int source, const std::vector<coop::CrowdItem>& items, double now);
// Создать недостающие копии, двигать живые, убрать пропавшие у источника.
void coop_crowd_update(int source, double now, float dt);
// Убрать все копии и забыть найденное (вышли из сессии, источник сменился, выключили).
void coop_crowd_clear();

struct CrowdStats {
    int known = 0;              // источник: сколько прохожих знаем рядом
    int peds = 0, pending = 0;  // ведомый: копии
    uint64_t spawned = 0, removed = 0, cleared_local = 0, hidden_local = 0;
};
CrowdStats coop_crowd_stats();
}  // namespace tv

// ===== wardrobe =====
// project: TheVild

namespace tv {
struct ItemGuid {
    uint64_t a = 0, b = 0;
    bool valid() const { return a && b; }
    bool operator==(const ItemGuid& other) const { return a == other.a && b == other.b; }
    bool operator!=(const ItemGuid& other) const { return !(*this == other); }
    bool operator<(const ItemGuid& other) const { return a == other.a ? b < other.b : a < other.a; }
};
static_assert(sizeof(ItemGuid) == 16, "inventory GUID must occupy 16 bytes");
struct WardrobeItem {
    ItemGuid guid;
    uint32_t key = 0, slot = 0;
    bool worn = false;
};
struct WardrobeContents {
    Ped ped;
    Entity character;
    uint32_t character_key = 0;
    int inventory = -1;
    ItemGuid wardrobe;
    std::vector<WardrobeItem> items;
};
bool wardrobe_read(Ped ped, WardrobeContents* out);
}
