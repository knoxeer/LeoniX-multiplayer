// project: TheVild
#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <stdexcept>
#include <vector>
#if defined(THEVILD_STANDALONE) && !defined(VICEHOOK_BUILDING) && !defined(VICEHOOK_SHIM)
#define VICEHOOK_BUILDING
#endif
#include "sdk.h"

namespace tv {

constexpr uint32_t GAME_BUILD = 1794606036;
constexpr float PI = 3.14159265358979323846f;
struct Context {
    Ped ped{};
    Vehicle vehicle{};
    Entity mover{};
    double now = 0;
    float dt = 0;
    bool ready = false;
};
extern Context ctx;

struct Row {
    std::string name;
    std::string help;
    std::function<std::string()> value;
    std::function<void(int)> change;
    std::function<void()> run;
};
struct Module {
    std::string id;
    std::string name;
    std::string help;
    std::vector<Row> rows;
    std::function<void()> tick;
    std::function<void()> reset;
    std::function<bool()> active;
    bool available = true;
    bool enabled = true;
    std::string version = "1.1.0";
    std::string author = "TheVild";
    std::string description;
    std::string icon_path;
    int icon = -1;
};
extern std::vector<Module> modules;

std::string format(const char* pattern, ...);
std::string tr(const std::string& text);
std::string tr_log(const std::string& text);  // всегда по-английски
void locale_init();
void ui_text(const char* text, float x, float y, float size, uint32_t color, int align);
void notice(const std::string& text);
bool exists(Entity entity);
Vector3 position(Entity entity);
Vector3 vec(float x, float y, float z);
float distance(Vector3 a, Vector3 b);
Hash hash_name(const char* name);
bool key_down(int key);
bool key_pressed(int key);
// Набор текста: пока включён, нажатия превращаются в символы раскладки игрока; text_take забирает их в UTF-8.
void text_capture(bool on);
std::string text_take();
bool pad_used();
bool pad_playstation();
void keyboard(DWORD key, WORD, BYTE, BOOL, BOOL, BOOL previous, BOOL up);
void input_finish();
void input_start(HMODULE module, DWORD thread = 0);
void input_sync(bool focus);
void input_stop();
// ПКМ на большой карте (mapclick.cpp). tick зовётся каждым кадром; true — только что щёлкнули.
bool map_click_tick();
void map_click_stop();
// Миникарта на TestGround (radar.cpp). tick зовётся каждым кадром с персонажем; stop возвращает всё как было.
void radar_tick(Entity me);
void radar_stop();
bool on_testground();  // игрок на карте TestGround: чат, список игроков и убийства не показываются

void input_hide_key(int vk);  // игра перестаёт видеть эту клавишу (0 — никакую)
bool menu_open();
void menu_draw();
void status_bar_init();  // настройки нижней панели из preferences.ini
void status_bar_draw();  // нижняя панель и FPS, перед menu_draw: меню рисуется поверх
void menu_input();
void menu_hide();
void menu_show();
void menu_prompt(const std::string& title, const std::string& initial, std::function<void(std::string)> submit);
void menu_banner_load(HMODULE module);
uint64_t model_key(const std::string& name);
bool model_load(uint64_t key, int kind);
bool give_inventory_item(Ped actor, uint32_t item, uint64_t landing);
// Совместная игра: функции позы, оружия и одежды (coop_body.cpp); вызывает проверка функций игры при запуске.
void coop_body_missing(uint64_t id);
void coop_damage_missing(uint64_t id);
void coop_world_missing(uint64_t id);
void coop_crowd_missing(uint64_t id);
void pause_install();
void pause_tick();
std::wstring runtime_data_folder(const std::wstring& module_path);
void init(HMODULE module);
void frame(double now);
void panic();
// Перед выгрузкой горячего модуля: отменяет операцию, сбрасывает модули, закрывает сеть. Только на скрипте.
void shutdown();
void coop_shutdown();
std::string coop_server();  // адрес сервера из настроек совместной игры, пустой — не задан
// Счётчик онлайн (online.cpp): online_tick каждый кадр, число — -1, пока неизвестно; online_stop — перед выгрузкой.
namespace coop { struct PlayerEntry; }
// list — ещё и список ников игроков сервера (раз в 10 с); online_players — последний полученный список.
void online_tick(bool wanted, const std::string& server, bool list = false);
int online_count();
int online_max();  // мест на сервере для окна игроков, 0 — неизвестно или без ограничения
bool online_players(std::vector<coop::PlayerEntry>* players, int* total);
void online_stop();
std::string coop_nick();
bool coop_online();
int coop_ping(const std::string& nick);  // пинг игрока нашей сессии до сервера по нику, мс; -1 — неизвестен  // подключены ли мы сейчас к сессии совместной игры
// Общий чат и голос (lobby.cpp): lobby_input — до меню, true — идёт набор и клавиши заняты; lobby_draw — окно чата.
void lobby_init();  // настройки чата и голоса из preferences.ini
bool lobby_input();
void lobby_draw();
void lobby_stop();
// Голос для панели игроков: включён ли он и клавиша «говорить».
bool lobby_voice_on();
// Цвет ника — постоянный для каждого ника: одинаковый в чате и над головой игрока.
uint32_t nick_color(const std::string& nick);
// Список убийств слева вверху (killfeed.cpp): killer пустой — погиб сам. mine_* — это ты (подсветка строки).
void killfeed_add(const std::string& killer, const std::string& victim, uint32_t weapon, bool mine_killer, bool mine_victim);
void killfeed_draw();
float players_top();  // верх списка игроков: список убийств встаёт над ним (status_bar.cpp)
// Экран смерти (killfeed.cpp): killer пустой — погиб сам; meters и killer_health -1 — неизвестны.
void deathscreen_show(const std::string& killer, uint32_t weapon, float meters, int killer_health);
void deathscreen_scored(const std::string& victim);  // мы убили этого игрока: для счёта между вами
void deathscreen_draw(bool alive);
void welcome_show();
bool welcome_covering();      // идёт чёрная заставка входа
float welcome_cover_level();  // 1 — заставка, 0 — нет; между ними — гаснет
// Экран входа: заставка или выбор скина, пока не нажали Spawn. Чат, игроки, список убийств и полоса не рисуются.
// Строка в консоли вверху слева (как лог подключения в SA-MP). kind: EntryKind.
enum EntryKind { ENTRY_INFO, ENTRY_PENDING, ENTRY_GOOD, ENTRY_WARN, ENTRY_BAD };
void entry_log(const std::string& text, int kind = ENTRY_INFO);
// Выбор скина перед появлением (skins.cpp), как выбор класса в SA-MP. skins_begin — экран входа открылся;
// skins_input — true, пока идёт выбор (клавиши заняты).
void skins_begin();
bool skins_active();
bool coop_spawn_point(Vector3& out);  // общая точка появления; false — перенос туда выключен
bool skins_input();
void skins_tick();
void skins_draw();
std::string skins_where();  // /pos: координаты игрока и камеры
inline bool entry_screen() { return welcome_covering() || skins_active(); }
// Журнал входа вверху слева (console.cpp); после входа его строки показывает чат. console_shown — виден сейчас.
bool console_shown();
float console_bottom();  // низ консоли на экране (0 — не видна): список убийств встаёт под неё
void console_draw();
void lobby_system(const std::string& text, int kind);  // строка консоли мода в чате
bool lobby_chat_on();
void welcome_cover(bool on);  // чёрный экран под надписью на время переноса при входе  // огромная надпись LEONIX MULTIPLAYER при входе в игру (status_bar.cpp)
// Сообщить об убийстве серверу чата (он хранит список и рассылает всем); false — чат не подключён.
bool lobby_report_kill(const std::string& killer, const std::string& victim, uint32_t weapon);
bool lobby_online();
std::string weapon_name(uint32_t hash);  // название из таблицы игры, пусто — неизвестно
int lobby_talk_key();
bool hot_bind(HMODULE runtime);
void worker();
bool post(const std::string& name, std::function<void()> job);
bool task_cancelled();
bool busy();
void run_pending();
std::wstring data_path(const wchar_t* name);
bool write_text(const wchar_t* name, const std::string& text);
std::string read_text(const wchar_t* name);
int preference(const char* key, int fallback, int low, int high);
void remember(const char* key, int value);

void action(Module& module, const char* name, const char* help, std::function<void()> run);
void info(Module& module, const char* name, const char* help, std::function<std::string()> value);

void build_coop(Module& module);
bool motion_busy();
bool ground_at(Vector3 at, float* height);
void teleport_to(Vector3 destination, float heading, bool find_ground);
bool verify_natives();

}
