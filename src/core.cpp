// project: TheVild
#include "suite.h"
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace tv {
Context ctx;
std::vector<Module> modules;
static std::wstring folder;
static std::map<std::string, int> preferences;
static std::function<void()> pending;
static std::string pending_name;
static unsigned generation = 0, job_generation = 0;
static bool running = false, supported = false;
static double last_time = 0;

// Рядом в том же процессе может работать другой мод LeoniX (Mod Menu). Пока открыт чей-то интерфейс,
// остальные не читают клавиши: владелец записан в переменной окружения процесса LEONIX_UI_OWNER.
static bool ui_taken_by_other()
{
    wchar_t owner[16]{};
    return GetEnvironmentVariableW(L"LEONIX_UI_OWNER", owner, 16) && wcscmp(owner, L"multiplayer") != 0;
}
static void ui_claim(bool mine)
{
    if (!ui_taken_by_other()) SetEnvironmentVariableW(L"LEONIX_UI_OWNER", mine ? L"multiplayer" : nullptr);
}

std::string format(const char* pattern, ...)
{
    char text[1024];
    va_list args;
    va_start(args, pattern);
    const auto translated = tr(pattern);
    vsnprintf(text, sizeof text, translated.c_str(), args);
    va_end(args);
    return text;
}

void notice(const std::string& text)
{
    entry_log(tr(text));  // в консоль вверху слева, а не уведомлением игры внизу слева
    logLine(("[LeoniX] " + tr_log(text)).c_str());
}

bool exists(Entity entity) { return entity.valid() && ENTITY::DOES_ENTITY_EXIST(entity); }
Vector3 position(Entity entity) { return ENTITY::GET_ENTITY_COORDS(entity, TRUE); }
Vector3 vec(float x, float y, float z) { return {x, y, z, 0}; }
float distance(Vector3 a, Vector3 b)
{
    return std::sqrt((a.x-b.x)*(a.x-b.x) + (a.y-b.y)*(a.y-b.y) + (a.z-b.z)*(a.z-b.z));
}

Hash hash_name(const char* name)
{
    uint32_t hash = 0;
    for (; *name; ++name) {
        unsigned char c = static_cast<unsigned char>(*name);
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        hash += c;
        hash += hash << 10;
        hash ^= hash >> 6;
    }
    hash += hash << 3;
    hash ^= hash >> 11;
    return hash + (hash << 15);
}


std::wstring data_path(const wchar_t* name) { return folder + name; }
std::string read_text(const wchar_t* name)
{
    std::ifstream file{std::filesystem::path(data_path(name)), std::ios::binary};
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
bool write_text(const wchar_t* name, const std::string& text)
{
    std::wstring target = data_path(name), temp = target + L".tmp";
    std::ofstream file{std::filesystem::path(temp), std::ios::binary | std::ios::trunc};
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    if (!file) return false;
    return MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}
int preference(const char* key, int fallback, int low, int high)
{
    auto found = preferences.find(key);
    return std::clamp(found == preferences.end() ? fallback : found->second, low, high);
}
void remember(const char* key, int value)
{
    preferences[key] = value;
    std::string text = "# TheVild preferences; active effects start disabled.\n";
    for (const auto& item : preferences) text += item.first + "=" + std::to_string(item.second) + "\n";
    if (!write_text(L"preferences.ini", text)) notice("Could not save settings");
}

void action(Module& m, const char* name, const char* help, std::function<void()> run)
{
    m.rows.push_back({name, help, [] { return ">"; }, {}, std::move(run)});
}
void info(Module& m, const char* name, const char* help, std::function<std::string()> value)
{
    m.rows.push_back({name, help, std::move(value), {}, {}});
}

bool post(const std::string& name, std::function<void()> job)
{
    if (busy()) {
        notice("Wait for: " + pending_name);
        return false;
    }
    pending_name = name;
    job_generation = generation;
    pending = std::move(job);
    return true;
}
bool busy() { return running || static_cast<bool>(pending); }
bool task_cancelled() { return generation != job_generation || !ctx.ready; }
void run_pending()
{
    if (!pending || running) return;
    auto job = std::move(pending);
    pending = {};
    running = true;
    try {
        if (!task_cancelled()) job();
    } catch (const std::exception& e) {
        notice(std::string("Operation failed: ") + e.what());
    }
    running = false;
    pending_name.clear();
}
void worker()
{
    for (;;) {
        run_pending();
        WAIT(0);
    }
}

void panic()
{
    ++generation;
    pending = {};
    if (supported) {
        for (auto it = modules.rbegin(); it != modules.rend(); ++it) {
            if (it->available && it->reset) it->reset();
        }
    }
    notice("Effects disabled. Any running operation was cancelled.");
}

void shutdown()
{
    ++generation;
    pending = {};
    // Операция в работе ждёт кадров через WAIT: даём ей заметить отмену и выйти, но не дольше ~10 секунд.
    for (int frame = 0; running && frame < 600; ++frame) WAIT(0);
    if (running) logLine("[LeoniX] hot: an operation did not finish; unloading anyway");
    if (supported) {
        for (auto it = modules.rbegin(); it != modules.rend(); ++it) {
            if (it->available && it->reset) it->reset();
        }
    }
    map_click_stop();
    radar_stop();
    coop_shutdown();
    online_stop();
    lobby_stop();
    input_stop();
    ui_claim(false);
    SetEnvironmentVariableW(L"LEONIX_MP_ACTIVE", nullptr);
}


std::wstring runtime_data_folder(const std::wstring& module_path)
{
    auto root = std::filesystem::path(module_path).parent_path();
#if defined(THEVILD_HOT)
    // Горячий модуль работает из копии в <игра>\hot\: данные — те же, что у встроенного набора.
    if (_wcsicmp(root.filename().c_str(), L"hot") == 0) root = root.parent_path();
#endif
    if (_wcsicmp(root.filename().c_str(), L"bin") == 0) root = root.parent_path();
#if defined(THEVILD_HOT)
    // LeoniX Launcher грузит DLL из временной копии и сообщает папку игры. Своя папка данных: Mod Menu пишет
    // в mods\TheVild, и общий preferences.ini они затирали бы друг другу.
    wchar_t game[32768]{};
    if (GetEnvironmentVariableW(L"LEONIX_GAME_DIR", game, static_cast<DWORD>(std::size(game)))) {
        root = std::filesystem::path(game);
        if (_wcsicmp(root.filename().c_str(), L"bin") == 0) root = root.parent_path();
        return (root / L"mods" / L"LeoniXMultiplayer").wstring() + L"\\";
    }
#endif
    return (root / L"mods" / L"TheVild").wstring() + L"\\";
}

void init(HMODULE module)
{
    wchar_t path[32768]{};
    GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
    folder = std::filesystem::path(path).parent_path().wstring() + L"\\TheVild\\";
#if defined(THEVILD_STANDALONE)
    folder = runtime_data_folder(path);
#endif
    wchar_t test_data[32768]{};
    if (GetEnvironmentVariableW(L"THEVILD_TEST_DATA", test_data, static_cast<DWORD>(std::size(test_data)))) {
        folder = std::wstring(test_data) + L"\\";
    }
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    std::istringstream input(read_text(L"preferences.ini"));
    std::string line;
    while (std::getline(input, line)) {
        auto split = line.find('=');
        if (split == std::string::npos || line.size() > 128) continue;
        try { preferences[line.substr(0, split)] = std::stoi(line.substr(split + 1)); }
        catch (const std::exception&) {}
    }
    locale_init();
    modules = {{"coop", "Co-op", "Play with friends through your own server"}};
    build_coop(modules[0]);
    status_bar_init();
    lobby_init();
    menu_banner_load(module);
    supported = getGameVersion() == GAME_BUILD;
    if (supported) supported = verify_natives();
    else for (auto& m : modules) m.available = false;
    input_start(module);
    SetEnvironmentVariableW(L"LEONIX_MP_ACTIVE", L"1");
    entry_log(supported ? "LEONIX MULTIPLAYER V0.1B started" : "This game version is not supported", supported ? ENTRY_INFO : ENTRY_BAD);
    if (!supported) notice("Unsupported game version; functions disabled");
    logLine(format("[LeoniX] version=0.1B build=%u modules=%zu standalone=%d", getGameVersion(), modules.size(),
#if defined(THEVILD_STANDALONE)
        1
#else
        0
#endif
    ).c_str());
}

void frame(double now)
{
    ctx.dt = last_time ? static_cast<float>(std::clamp(now-last_time, 0.0, 0.1)) : 0;
    ctx.now = now;
    last_time = now;
    DWORD foreground_pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground_pid);
    input_sync(foreground_pid == GetCurrentProcessId() && !ui_taken_by_other());
    if (supported) {
        ctx.ped = PLAYER::PLAYER_PED_ID();
        bool was_ready = ctx.ready;
        ctx.ready = exists(ctx.ped) && !ENTITY::IS_ENTITY_DEAD(ctx.ped);
        if (was_ready && !ctx.ready) {
            panic();
        }
        ctx.vehicle = ctx.ready ? PED::GET_VEHICLE_PED_IS_USING(ctx.ped, FALSE) : Vehicle{};
        if (!exists(ctx.vehicle)) ctx.vehicle = {};
        ctx.mover = ctx.vehicle.valid() ? ctx.vehicle : ctx.ped;
    }
    const bool pad_reset = key_down(VK_GAMEPAD_LEFT_SHOULDER) && key_down(VK_GAMEPAD_RIGHT_SHOULDER) && key_pressed(VK_GAMEPAD_Y);
    if (key_pressed(VK_F8) || pad_reset) panic();
    if (supported) pause_tick();
    const bool choosing = supported && skins_input();
    const bool chatting = !choosing && lobby_input();
    if (!chatting && !choosing && !pad_reset) menu_input();
    ui_claim(choosing || chatting || menu_open());
    if (supported) skins_tick();
    if (supported && exists(ctx.ped)) radar_tick(ctx.ped);
    if (ctx.ready) {
        for (auto& module : modules)
            if (module.enabled && module.available && module.tick) module.tick();
    }
    status_bar_draw();
    skins_draw();
    lobby_draw();
    killfeed_draw();
    deathscreen_draw(ctx.ready);
    menu_draw();
    console_draw();

    input_finish();
}
}
