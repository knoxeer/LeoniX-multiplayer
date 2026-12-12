// project: TheVild
// Выбор скина перед появлением, как выбор класса в SA-MP: камера смотрит на персонажа у общей точки появления,
// внизу кнопки « << », « >> » и « Spawn ». Выбранный скин — отдельный персонаж игры, которым игрок управляет;
// свой персонаж игры остаётся невидимым рядом (его держат скрипты игры), модель видят все через синхронизацию.
#include "suite.h"
#include "parts.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace tv {
namespace {
struct SkinChoice {
    const char* model;  // nullptr — свой персонаж игры
    const char* name;
};
constexpr SkinChoice SKINS[] = {
    {nullptr, "Your character"},
    {"ag_beu_player01_m_00", "Drifter"},
    {"ag_beu_player02_f_00", "Hustler"},
    {"ag_beu_player03_m_00", "Wildcard"},
    {"ag_tss_player01_m_00", "Outsider"},
    {"ag_tss_player02_f_00", "Runaway"},
    {"a_m_x_aa_hiphop_casual_mixed_mid_00", "Hip-hop"},
    {"a_m_x_aa_criminalcity_casual_mixed_mid_00", "Street thug"},
    {"a_m_x_aa_localbeachpop_mixed_mixed_high_00", "Beach local"},
    {"a_m_m_aa_bigshot_nightlife_mixed_high_00", "Big shot"},
    {"a_m_m_aa_corporate_formal_mixed_high_00", "Businessman"},
    {"a_m_x_aa_activewear_casual_mixed_mid_00", "Runner"},
    {"a_m_x_aa_gladesmen_casual_mixed_low_00", "Gladesman"},
    {"a_m_x_aa_hiker_casual_mixed_mid_00", "Hiker"},
    {"a_m_x_aa_genpopcuban_casual_mixed_mid_00", "Cuban"},
    {"a_m_o_aa_tourist_mixed_mixed_high_00", "Tourist"},
    {"a_m_x_aa_homelessbeachbum_mixed_mixed_low_00", "Beach bum"},
    {"a_f_y_aa_hypebeast_casual_mixed_high_00", "Hypebeast"},
    {"a_f_y_aa_streetwear_casual_mixed_mid_00", "Streetwear"},
    {"a_f_x_aa_localbeachpop_mixed_mixed_mid_00", "Beach girl"},
    {"a_f_x_aa_cellericaexecutive_mixed_mixed_mid_00", "Executive"},
    {"a_f_x_aa_touristbeachrefined_mixed_mixed_high_00", "Rich tourist"},
    {"a_f_x_aa_genpop_casual_mixed_low_00", "Local girl"},
    {"g_f_m_cashcity_00", "Cash City"},
    {"g_m_m_kingfishers_ldr_00", "Kingfishers boss"},
    {"g_m_m_polillanegra_ldr_00", "Polilla Negra boss"},
    {"s_m_x_aa_parkranger_00", "Park ranger"},
    {"s_m_x_vd_policeairport_00", "Airport cop"},
    {"s_m_x_aa_armoredswat_00", "SWAT"},
};
constexpr int COUNT = static_cast<int>(std::size(SKINS));
constexpr uint32_t SUNSET[] = {0xFF3E9AFF, 0xFF8A3DFF, 0xFFD35AFF, 0x9B5CFFFF};

enum class Phase { Off, Wanted, Choosing, Spawning, Returning };
Phase phase = Phase::Off;
int choice = 0, direction = 1;
bool broken[COUNT]{};       // модель не загрузилась: пропускаем
Ped original, preview;      // свой персонаж игры и показываемый скин
int preview_choice = -1, loading_choice = -1;
int camera = -1;
Vector3 spot{}, facing{0, 1, 0};
float heading = 0;  // в единицах игры: отдаём ей же
// Место выбора скина: где стоит персонаж и с какой стороны на него смотрит камера (от этого зависит фон).
constexpr float SPOT_X = 2410.6104f, SPOT_Y = 1058.9080f, SPOT_Z = 148.5211f;
constexpr float SIDE_X = 2411.8806f, SIDE_Y = 1060.6941f;
constexpr float SPAWN_HEADING = 6.2733f;  // куда смотрит игрок после «Spawn», в единицах игры (радианы)
Vector3 back{};          // куда вернуть игрока после выбора (точка появления), если выбор шёл в другом месте
float back_heading = 0;
bool moved = false;
double return_from = 0;
uint64_t chosen = 0;        // модель выбранного скина (0 — свой персонаж)
int restore_tries = 0;
double restore_at = 0, follow_at = 0;
ULONGLONG flash_at[3]{};    // когда нажали кнопку: подсветка

uint64_t key_of(int index) { return SKINS[index].model ? model_key(SKINS[index].model) : 0; }
uint64_t model_of(Entity entity) { return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, entity); }

// Тихая загрузка модели (без уведомлений): только из post().
bool load(uint64_t key)
{
    if (!key || !vh::invoke<bool>(0x292E82253C0F6216ull, key)) return false;
    for (int i = 0; i < 100 && !task_cancelled(); ++i) {
        vh::invoke<void>(0x9DB903CF05D701C5ull, key, FALSE);
        if (vh::invoke<bool>(0x622A2E49ED7C4747ull, key)) return true;
        WAIT(50);
    }
    vh::invoke<void>(0xD742B065B5269106ull, key);
    return false;
}
void release(uint64_t key) { if (key) vh::invoke<void>(0xD742B065B5269106ull, key); }
bool take(Ped ped) { return vh::invoke<BOOL>(0x0AB768C90340657Cull, PLAYER::GET_PLAYER_INDEX(), ped, TRUE, FALSE, FALSE) != FALSE; }
void drop(Ped& ped)
{
    if (exists(ped) && ped != PLAYER::PLAYER_PED_ID()) {
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(ped, TRUE, TRUE);
        ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ped));
    }
    ped = {};
}
void hide(Ped ped, bool hidden)
{
    if (!exists(ped)) return;
    ENTITY::SET_ENTITY_VISIBLE(ped, !hidden);
    ENTITY::FREEZE_ENTITY_POSITION(ped, hidden);
    ENTITY::SET_ENTITY_COLLISION(ped, !hidden, TRUE, FALSE);
    ENTITY::SET_ENTITY_INVINCIBLE(ped, hidden);
}
// Свой персонаж игры между перезагрузками мода (горячая замена): номер в переменной окружения процесса.
void remember_original()
{
    char text[64];
    std::snprintf(text, sizeof text, "%llx:%llx", static_cast<unsigned long long>(original.a), static_cast<unsigned long long>(original.b));
    SetEnvironmentVariableA("LEONIX_SKIN_ORIGINAL", original.valid() ? text : nullptr);
    char model[32];
    std::snprintf(model, sizeof model, "%llx", static_cast<unsigned long long>(chosen));
    SetEnvironmentVariableA("LEONIX_SKIN_MODEL", chosen ? model : nullptr);
}
void recall_original()
{
    char text[64]{};
    unsigned long long a = 0, b = 0, model = 0;
    if (GetEnvironmentVariableA("LEONIX_SKIN_ORIGINAL", text, sizeof text) && std::sscanf(text, "%llx:%llx", &a, &b) == 2) {
        original.a = a, original.b = b;
        if (!exists(original)) original = {};
    }
    if (GetEnvironmentVariableA("LEONIX_SKIN_MODEL", text, sizeof text) && std::sscanf(text, "%llx", &model) == 1) chosen = model;
}

// Показанный персонаж тоже переживает перезагрузку мода: иначе после горячей замены он остаётся висеть в кадре.
void remember_preview()
{
    char text[64];
    std::snprintf(text, sizeof text, "%llx:%llx", static_cast<unsigned long long>(preview.a), static_cast<unsigned long long>(preview.b));
    SetEnvironmentVariableA("LEONIX_SKIN_PREVIEW", preview.valid() ? text : nullptr);
}
void drop_old_preview()
{
    char text[64]{};
    unsigned long long a = 0, b = 0;
    if (!GetEnvironmentVariableA("LEONIX_SKIN_PREVIEW", text, sizeof text) || std::sscanf(text, "%llx:%llx", &a, &b) != 2) return;
    Ped old;
    old.a = a, old.b = b;
    drop(old);
    SetEnvironmentVariableA("LEONIX_SKIN_PREVIEW", nullptr);
}

void camera_on()
{
    // Камера прямо перед персонажем и смотрит на него: он лицом в камеру, в нижней части кадра, целиком над кнопками.
    // spot — центр персонажа (около метра над землёй). Поворот камеры — в единицах этой сборки (см. game_angle_scale).
    const float rad = std::atan2(-facing.x, facing.y);
    const Vector3 at = vec(spot.x + facing.x * 3.4f, spot.y + facing.y * 3.4f, spot.z + .35f);
    if (camera < 0) {
        camera = CAM::CREATE_CAMERA(hash_name("DEFAULT_SCRIPTED_CAMERA"), FALSE);
        if (camera < 0) return;
        CAM::SET_CAM_ACTIVE(camera, TRUE);
        CAM::RENDER_SCRIPT_CAMS(TRUE, FALSE, 0, TRUE, FALSE, 0);
    }
    const float yaw = rad * 57.29578f + 180.f;  // смотрим назад, на персонажа
    CAM::SET_CAM_COORD(camera, at, FALSE);
    CAM::SET_CAM_ROT(camera, vec(to_game_angle(-6.f), 0, to_game_angle(yaw)), 2, FALSE);
    CAM::SET_CAM_FOV(camera, 50.f);
    static bool logged = false;
    if (!logged) {
        logged = true;
        logLine(format("[LeoniX] skins: camera at %.1f %.1f %.1f looking %.0f deg at the player at %.1f %.1f %.1f", at.x, at.y, at.z,
                       std::fmod(yaw, 360.f), spot.x, spot.y, spot.z).c_str());
    }
}
void camera_off()
{
    if (camera < 0) return;
    CAM::SET_CAM_ACTIVE(camera, FALSE);
    CAM::RENDER_SCRIPT_CAMS(FALSE, FALSE, 0, TRUE, FALSE, 0);
    CAM::DESTROY_CAM(camera, FALSE);
    camera = -1;
}

// Показать скин choice: свой персонаж — сразу, другой — новый персонаж игры на том же месте (в post()).
void show_choice()
{
    if (preview_choice == choice || loading_choice >= 0) return;
    if (!SKINS[choice].model) {
        drop(preview);
        preview_choice = choice;
        if (exists(original)) {
            ENTITY::SET_ENTITY_VISIBLE(original, TRUE);
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(original, spot, FALSE, FALSE, FALSE, 0.f);
            ENTITY::SET_ENTITY_HEADING(original, heading);
        }
        return;
    }
    if (busy()) return;  // другая операция мода: следующий тик
    const int wanted = choice;
    const uint64_t key = key_of(wanted);
    loading_choice = wanted;
    const bool posted = post("Skin preview", [wanted, key] {
        Ped made;
        const bool ok = load(key) && spawnPed(key, spot, heading, &made) != FALSE && exists(made);
        release(key);
        loading_choice = -1;
        if (!ok) {
            broken[wanted] = true;
            logLine(("[LeoniX] skins: model " + std::string(SKINS[wanted].model) + " is not available").c_str());
            if (phase == Phase::Choosing && choice == wanted) {
                for (int i = 0; i < COUNT && broken[choice]; ++i) choice = (choice + direction + COUNT) % COUNT;
            }
            return;
        }
        if (phase != Phase::Choosing || choice != wanted) {  // успели перелистнуть
            drop(made);
            return;
        }
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(made, TRUE, TRUE);
        // spawnPed считает точку землёй и поднимает персонажа на метр — ставим ровно туда, где стоит свой.
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(made, spot, FALSE, FALSE, FALSE, 0.f);
        ENTITY::SET_ENTITY_HEADING(made, heading);
        ENTITY::FREEZE_ENTITY_POSITION(made, TRUE);
        ENTITY::SET_ENTITY_INVINCIBLE(made, TRUE);
        ENTITY::SET_ENTITY_VISIBLE(made, TRUE);
        drop(preview);
        preview = made;
        remember_preview();
        const Vector3 got = position(made);
        logLine(format("[LeoniX] skins: showing %s at %.1f %.1f %.1f", SKINS[wanted].name, got.x, got.y, got.z).c_str());
        preview_choice = wanted;
        if (exists(original)) ENTITY::SET_ENTITY_VISIBLE(original, FALSE);
    });
    if (!posted) loading_choice = -1;
}

void start()
{
    original = PLAYER::PLAYER_PED_ID();
    back = position(original);
    back_heading = ENTITY::GET_ENTITY_HEADING(original);
    spot = vec(SPOT_X, SPOT_Y, SPOT_Z);
    const float dx = SIDE_X - SPOT_X, dy = SIDE_Y - SPOT_Y, length = std::hypot(dx, dy);
    facing = vec(dx / length, dy / length, 0);
    heading = to_game_angle(std::atan2(-facing.x, facing.y) * 57.29578f);  // лицом к камере
    moved = distance(spot, back) > 3.f;
    STREAMING::REQUEST_COLLISION_AT_COORD(spot);
    logLine(format("[LeoniX] skins: choosing at %.1f %.1f %.1f", spot.x, spot.y, spot.z).c_str());
    hide(original, true);
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(original, spot, FALSE, FALSE, FALSE, 0.f);  // мир грузится вокруг игрока
    ENTITY::SET_ENTITY_HEADING(original, heading);
    ENTITY::SET_ENTITY_VISIBLE(original, TRUE);  // свой персонаж виден, пока выбран он
    choice = std::clamp(preference("skin", 0, 0, COUNT - 1), 0, COUNT - 1);
    preview_choice = loading_choice = -1;
    phase = Phase::Choosing;
    SetEnvironmentVariableW(L"LEONIX_SKIN_SELECTING", L"1");
    camera_on();
    entry_log("Choose your skin", ENTRY_PENDING);
    logLine("[LeoniX] skins: choosing");
}
void finish_choosing()
{
    camera_off();
    SetEnvironmentVariableW(L"LEONIX_SKIN_SELECTING", nullptr);
    SetEnvironmentVariableW(L"LEONIX_SKIN_PICKED", L"1");
    remember_original();
    // После «Spawn» игрок сразу в общей точке появления (аэропорт), где бы ни шёл выбор.
    Vector3 point;
    if (coop_spawn_point(point)) {
        back = point;
        back_heading = SPAWN_HEADING;
        moved = distance(position(PLAYER::PLAYER_PED_ID()), back) > 3.f;
    }
    // Выбор шёл в своём месте: под чёрным экраном (пока грузится земля) перенести игрока.
    if (moved) {
        phase = Phase::Returning;
        return_from = ctx.now;
        const Ped me = PLAYER::PLAYER_PED_ID();
        STREAMING::REQUEST_COLLISION_AT_COORD(back);
        ENTITY::FREEZE_ENTITY_POSITION(me, TRUE);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(me, back, FALSE, FALSE, FALSE, 0.f);
        ENTITY::SET_ENTITY_HEADING(me, back_heading);
        return;
    }
    // На экране выбора персонаж стоял лицом к камере: развернуть, как надо в игре.
    ENTITY::SET_ENTITY_HEADING(PLAYER::PLAYER_PED_ID(), back_heading);
    phase = Phase::Off;
}
// Стать выбранным скином: управление переходит к показанному персонажу, свой прячется рядом.
void become(Ped ped, bool quiet)
{
    const Ped mine = original;
    post("Skin", [ped, mine, quiet] {
        Ped target = ped;
        bool ok = exists(target) && take(target);
        for (int i = 0; ok && PLAYER::PLAYER_PED_ID() != target && i < 30 && !task_cancelled(); ++i) WAIT(50);
        ok = ok && PLAYER::PLAYER_PED_ID() == target;
        if (!ok) {
            drop(target);
            if (preview == ped) preview = {};
            hide(mine, false);
            chosen = 0;
            if (!quiet) notice("The game refused the skin, you play your own character");
        } else {
            if (preview == ped) preview = {};
            ENTITY::FREEZE_ENTITY_POSITION(target, FALSE);
            ENTITY::SET_ENTITY_INVINCIBLE(target, FALSE);
            ENTITY::SET_ENTITY_VISIBLE(target, TRUE);
            ENTITY::SET_ENTITY_COLLISION(target, TRUE, TRUE, FALSE);
            hide(mine, true);
            ctx.ped = ctx.mover = target;
            ctx.vehicle = {};
        }
        if (phase == Phase::Spawning) finish_choosing();
        else remember_original();
    });
}
void spawn()
{
    if (loading_choice >= 0 || busy()) return;  // скин ещё грузится — нажмут снова
    remember("skin", choice);
    if (!SKINS[choice].model) {
        drop(preview);
        hide(original, false);
        chosen = 0;
        finish_choosing();
        entry_log("Spawned as your character", ENTRY_GOOD);
        return;
    }
    if (preview_choice != choice || !exists(preview)) return;
    chosen = key_of(choice);
    phase = Phase::Spawning;
    entry_log(std::string("Spawned as ") + SKINS[choice].name, ENTRY_GOOD);
    become(preview, false);
}
}  // namespace

bool skins_active() { return phase != Phase::Off; }

// /pos: где игрок и куда смотрит камера.
std::string skins_where()
{
    const Ped me = PLAYER::PLAYER_PED_ID();
    if (!exists(me)) return "The character is not loaded yet";
    const Vector3 at = position(me), cam = CAM::GET_GAMEPLAY_CAM_COORD(), rot = CAM::GET_GAMEPLAY_CAM_ROT(2);
    const float scale = game_angle_scale();
    return format("You: %.2f %.2f %.2f, facing %.0f deg | camera %.2f %.2f %.2f, turn %.0f deg, tilt %.0f deg", at.x, at.y, at.z,
                  ENTITY::GET_ENTITY_HEADING(me) * scale, cam.x, cam.y, cam.z, rot.z * scale, rot.x * scale);
}
void skins_begin()
{
    wchar_t mark[4];
    if (phase == Phase::Off && !GetEnvironmentVariableW(L"LEONIX_SKIN_PICKED", mark, 4)) phase = Phase::Wanted;
}

bool skins_input()
{
    if (phase != Phase::Choosing) return phase == Phase::Spawning || phase == Phase::Returning;
    const ULONGLONG now = GetTickCount64();
    const auto step = [&](int by) {
        direction = by;
        int next = choice;
        for (int i = 0; i < COUNT; ++i) {
            next = (next + by + COUNT) % COUNT;
            if (!broken[next]) break;
        }
        choice = next;
        flash_at[by < 0 ? 0 : 1] = now;
    };
    if (key_pressed(VK_LEFT) || key_pressed('A') || key_pressed(VK_GAMEPAD_DPAD_LEFT) || key_pressed(VK_GAMEPAD_LEFT_SHOULDER)) step(-1);
    if (key_pressed(VK_RIGHT) || key_pressed('D') || key_pressed(VK_GAMEPAD_DPAD_RIGHT) || key_pressed(VK_GAMEPAD_RIGHT_SHOULDER)) step(1);
    if (key_pressed(VK_RETURN) || key_pressed(VK_SPACE) || key_pressed(VK_GAMEPAD_A)) {
        flash_at[2] = now;
        spawn();
    }
    return true;  // меню и чат ждут, пока скин не выбран
}

void skins_tick()
{
    static bool recalled = false;
    if (!recalled) {
        recalled = true;
        recall_original();
        wchar_t mark[4];
        if (GetEnvironmentVariableW(L"LEONIX_SKIN_SELECTING", mark, 4)) {
            // Мод перезагрузился посреди выбора: вернуть игровую камеру и персонажа, выбор — заново.
            CAM::RENDER_SCRIPT_CAMS(FALSE, FALSE, 0, TRUE, FALSE, 0);
            hide(PLAYER::PLAYER_PED_ID(), false);
            SetEnvironmentVariableW(L"LEONIX_SKIN_SELECTING", nullptr);
            drop_old_preview();
            phase = Phase::Wanted;
        }
    }
    if (!ctx.ready) return;
    const Ped player = PLAYER::PLAYER_PED_ID();
    if (phase == Phase::Wanted) {
        if (PED::GET_VEHICLE_PED_IS_USING(player, FALSE).valid()) return;
        return start();
    }
    // Задачу мода отменили (F8) до её начала: не ждать её вечно.
    if (loading_choice >= 0 && !busy()) loading_choice = -1;
    if (phase == Phase::Spawning && !busy()) phase = Phase::Choosing;
    if (phase == Phase::Returning) {
        const Ped me = PLAYER::PLAYER_PED_ID();
        if (distance(position(me), back) > 5.f) ENTITY::SET_ENTITY_COORDS_NO_OFFSET(me, back, FALSE, FALSE, FALSE, 0.f);
        const bool ground = ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(me) != FALSE;
        if ((ground && ctx.now - return_from > .5) || ctx.now - return_from > 6) {
            ENTITY::FREEZE_ENTITY_POSITION(me, FALSE);
            phase = Phase::Off;
        }
        return;
    }
    if (phase == Phase::Choosing) {
        if (exists(original)) ENTITY::SET_ENTITY_COORDS_NO_OFFSET(original, spot, FALSE, FALSE, FALSE, 0.f);
        if (camera < 0) camera_on();
        return show_choice();
    }
    if (phase != Phase::Off || !original.valid() || !exists(original)) return;
    if (player != original) {
        // Свой персонаж игры невидим и ходит следом (далеко — игра может его выгрузить).
        if (ctx.now >= follow_at) {
            follow_at = ctx.now + 2;
            hide(original, true);
            const Vector3 at = position(player);
            if (distance(position(original), at) > 30.f) ENTITY::SET_ENTITY_COORDS_NO_OFFSET(original, vec(at.x, at.y, at.z - 30.f), FALSE, FALSE, FALSE, 0.f);
        }
        restore_tries = 0;
        return;
    }
    // Игра вернула управление своему персонажу (например, после смерти): снова надеть выбранный скин.
    if (!chosen || model_of(player) == chosen || restore_tries >= 3 || ctx.now < restore_at || busy() ||
        PED::GET_VEHICLE_PED_IS_USING(player, FALSE).valid())
        return;
    ++restore_tries;
    restore_at = ctx.now + 5;
    const uint64_t key = chosen;
    const Vector3 at = position(player);
    const float face = ENTITY::GET_ENTITY_HEADING(player);
    post("Skin", [key, at, face] {
        Ped made;
        const bool ok = load(key) && spawnPed(key, at, face, &made) != FALSE && exists(made);
        release(key);
        if (!ok) return;
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(made, TRUE, TRUE);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(made, at, FALSE, FALSE, FALSE, 0.f);
        preview = made;
        Ped target = made;
        const Ped mine = original;
        if (!take(target)) return drop(target);
        for (int i = 0; PLAYER::PLAYER_PED_ID() != target && i < 30 && !task_cancelled(); ++i) WAIT(50);
        if (PLAYER::PLAYER_PED_ID() != target) return drop(target);
        preview = {};
        hide(mine, true);
        ctx.ped = ctx.mover = target;
    });
}

void skins_draw()
{
    if (phase == Phase::Returning) return drawRect(0, 0, 1, 1, 0x000000FF);
    if (phase != Phase::Choosing && phase != Phase::Spawning) return;
    int width = 0, height = 0;
    getOverlaySize(&width, &height);
    if (width <= 0 || height <= 0) return;
    const float aspect = static_cast<float>(height) / static_cast<float>(width);
    const float px = 1.f / static_cast<float>(height);  // один пиксель в долях высоты
    const ULONGLONG now = GetTickCount64();
    const bool waiting = loading_choice >= 0 || preview_choice != choice || phase == Phase::Spawning;
    // Все размеры — в долях высоты экрана; по горизонтали переводим через wide(), чтобы круги оставались кругами.
    const auto wide = [&](float v) { return v * aspect; };

    // Затемнение снизу: плавное, чтобы меню читалось на любом фоне.
    constexpr float SHADE_TOP = .62f;
    constexpr int BANDS = 48;
    for (int i = 0; i < BANDS; ++i) {
        const float k = static_cast<float>(i + 1) / BANDS;
        const float step = (1.f - SHADE_TOP) / BANDS;
        drawRect(0, SHADE_TOP + step * static_cast<float>(i), 1, step, 0x0A061400 | static_cast<uint32_t>(225.f * k * k * (3.f - 2.f * k)));
    }

    // Имя скина — крупно, переливается закатом. У своего персонажа игры подписи нет.
    if (SKINS[choice].model) {
        const char* title = SKINS[choice].name;
        const float shift = static_cast<float>(now % 6000) / 6000.f;
        drawTextBold(title, .5f + wide(.003f), .763f + .003f, .05f, 0x000000A0, 1);
        drawTextGradient(title, .5f, .763f, .05f, SUNSET, static_cast<int>(std::size(SUNSET)), shift, 1);
    }

    // Полоса положения в списке и номер.
    constexpr float TRACK = .30f, TRACK_Y = .826f, TRACK_H = .005f;
    const float track = wide(TRACK);
    drawRect(.5f - track * .5f, TRACK_Y, track, TRACK_H, 0xFFFFFF28);
    const float thumb = std::max(track / COUNT, wide(.022f));
    const float thumb_x = .5f - track * .5f + (track - thumb) * static_cast<float>(choice) / static_cast<float>(COUNT - 1);
    drawRect(thumb_x, TRACK_Y - px, thumb, TRACK_H + 2 * px, 0xFFD35AFF);
    char count[16];
    std::snprintf(count, sizeof count, "%d / %d", choice + 1, COUNT);
    drawText(count, .5f + track * .5f + wide(.014f), TRACK_Y - .0065f, .016f, 0xFFFFFFA0, 0);

    // Скруглённый прямоугольник из горизонтальных полосок (без наложений, поэтому прозрачность ровная).
    // Цвет плавно переходит слева направо от from к to.
    const auto pill = [&](float cx, float y, float w, float h, uint32_t from, uint32_t to) {
        const float radius = h * .5f;
        const int columns = from == to ? 1 : 40;
        const int rows = std::max(8, static_cast<int>(h / px / 2.f));
        const float row = h / static_cast<float>(rows);
        for (int r = 0; r < rows; ++r) {
            const float dy = std::fabs((static_cast<float>(r) + .5f) * row - radius);
            const float inset = radius - std::sqrt(std::max(0.f, radius * radius - dy * dy));
            const float left = cx - wide(w * .5f - inset), span = wide(w - 2 * inset);
            for (int c = 0; c < columns; ++c) {
                const float k = columns == 1 ? 0.f : static_cast<float>(c) / static_cast<float>(columns - 1);
                uint32_t color = 0;
                for (int s = 0; s < 32; s += 8) {
                    const float a = static_cast<float>((from >> s) & 255), b = static_cast<float>((to >> s) & 255);
                    color |= static_cast<uint32_t>(a + (b - a) * k + .5f) << s;
                }
                drawRect(left + span / static_cast<float>(columns) * static_cast<float>(c), y + row * static_cast<float>(r),
                         span / static_cast<float>(columns), row, color);
            }
        }
    };

    constexpr float BY = .853f, BH = .066f, SPAWN_W = .30f, ARROW_GAP = .062f;
    // Большая кнопка «SPAWN» с мягким пульсирующим свечением.
    const bool pressed = now - flash_at[2] < 160;
    if (!waiting) {
        const float pulse = .5f + .5f * std::sin(static_cast<float>(now % 2000) / 2000.f * 6.2831853f);
        for (int i = 3; i >= 1; --i) {
            const float grow = .005f * static_cast<float>(i) + .003f * pulse;
            const uint32_t alpha = static_cast<uint32_t>((22.f + 14.f * pulse) / static_cast<float>(i));
            pill(.5f, BY - grow, SPAWN_W + grow * 2, BH + grow * 2, 0xFF3E9A00 | alpha, 0xFF8A3D00 | alpha);
        }
    }
    if (waiting) pill(.5f, BY, SPAWN_W, BH, 0x3A2F4EE0, 0x3A2F4EE0);
    else if (pressed) pill(.5f, BY, SPAWN_W, BH, 0xFFFFFFFF, 0xFFFFFFFF);
    else pill(.5f, BY, SPAWN_W, BH, 0xFF3E9AFF, 0xFF9C3CFF);
    const char* label = waiting && phase == Phase::Choosing ? "LOADING..." : "SPAWN";
    if (!waiting && !pressed) drawTextBold(label, .5f + wide(.002f), BY + (BH - .028f) * .5f + .002f, .028f, 0x00000050, 1);
    drawTextBold(label, .5f, BY + (BH - .028f) * .5f, .028f, waiting ? 0xCFC6E0FF : pressed ? 0xFF3E9AFF : 0xFFFFFFFF, 1);

    // Круглые стрелки.
    for (int side = -1; side <= 1; side += 2) {
        const int button = side < 0 ? 0 : 1;
        const bool lit = now - flash_at[button] < 160;
        const float cx = .5f + wide(static_cast<float>(side) * (SPAWN_W * .5f + ARROW_GAP));
        const uint32_t ring = lit ? 0xFFD35AFF : 0xFFFFFF70;
        pill(cx, BY, BH, BH, ring, ring);
        const uint32_t fill = lit ? 0x9B5CFFFF : 0x1A1228F0;
        pill(cx, BY + 2 * px, BH - 4 * px, BH - 4 * px, fill, fill);
        const float tip = cx + wide(.009f * static_cast<float>(side)), tail = cx - wide(.007f * static_cast<float>(side));
        const float mid = BY + BH * .5f;
        drawLine(tail, mid - .014f, tip, mid, 4 * px, 0xFFFFFFFF);
        drawLine(tip, mid, tail, mid + .014f, 4 * px, 0xFFFFFFFF);
    }

}
}  // namespace tv
