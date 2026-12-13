// project: TheVild
// behavioral tests with a deterministic ViceHook/game double, not a game-compatibility claim.
#include "suite.h"
#include "parts.h"
#include "coop_net.h"
#include <opus.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <filesystem>
#include <fstream>
#include <iomanip>

using namespace tv;
static uint64_t native_id;
static std::vector<uint64_t> arguments;
static std::array<uint64_t, 16> result{};
static Entity player{101, 0x1122334455667788ull};
static uint64_t next_entity = 1000;
static std::map<uint64_t, Vector3> positions{{101, {10, 20, 5, 0}}};
static std::map<int, Vector3> blips;
static int next_blip = 5000;
static std::vector<std::string> drawn_text;
static double now = 10;
static int checks = 0, rectangles = 0, texts = 0;
static FILE* drawing = nullptr;

static void check(bool condition, const char* name)
{
    ++checks;
    if (!condition) { std::fprintf(stderr, "FAIL %s\n", name); std::exit(1); }
    std::printf("PASS %s\n", name);
}
template<class T> static T arg(size_t index)
{
    T value{};
    std::memcpy(&value, arguments.data()+index, sizeof value);
    return value;
}
template<class T> static void ret(T value) { std::memcpy(result.data(), &value, sizeof value); }

VH_API void nativeInit(uint64_t id) { native_id = id; arguments.clear(); }
VH_API void nativePush64(uint64_t value) { arguments.push_back(value); }
VH_API uint64_t* nativeCall()
{
    result.fill(0);
    // Мир игры для проверок: игрок стоит на месте, метки на карте создаются и убираются. Остальные вызовы возвращают 0.
    switch (native_id) {
    case 0xD1F0E9882BD42914ull: ret(positions.count(arg<Entity>(0).a) != 0); break;  // DOES_ENTITY_EXIST
    case 0x6C660BB25792A0F9ull: ret(positions[arg<Entity>(0).a]); break;             // GET_ENTITY_COORDS
    case 0x53E25C7ADC65CCAEull: positions[arg<Entity>(0).a] = arg<Vector3>(2); break; // SET_ENTITY_COORDS
    case 0x42E65B68B32C7387ull: positions.erase(arg<Entity*>(0)->a); break;          // DELETE_ENTITY
    case 0x6471F11FF69D8A77ull: ret(player); break;                                  // PLAYER_PED_ID
    case 0xF467A691A6ACDFDFull: ret(vec(10, 18, 6)); break;                          // GET_GAMEPLAY_CAM_COORD
    case 0x158C3F087DC97878ull:                                                      // здоровье
    case 0x92E8F3C3EA28A89Full: ret(100); break;
    case 0x09692FFDAAB262ACull: {                                                    // метка на карте
        const int handle = next_blip++;
        blips[handle] = arg<Vector3>(1);
        ret(handle);
        break;
    }
    case 0xBF7F4C4E327D05E8ull: ret(blips.count(arg<int>(0)) != 0); break;
    case 0xB8555AB50D3C3625ull: blips.erase(static_cast<int>(*arg<uint64_t*>(0))); *arg<uint64_t*>(0) = 0; break;
    case 0x1DC2B631B0098B0Aull: ret(blips.count(arg<int>(0)) != 0); break;
    case 0x9CE61954D5D63565ull: *arg<float*>(2) = 4; ret(TRUE); break;            // высота земли
    default: break;
    }
    return result.data();
}
VH_API BOOL nativeExists(uint64_t) { return TRUE; }
VH_API void scriptWait(DWORD)
{
    now += 0.05;
    ctx.now = now;
}
VH_API void scriptRegister(HMODULE, void(*)()) {}
VH_API void scriptUnregister(HMODULE) {}
VH_API void keyboardHandlerRegister(KeyboardHandler) {}
VH_API void keyboardHandlerUnregister(KeyboardHandler) {}
VH_API void blockGameInput(uint32_t) {}
VH_API BOOL getPadState(VhPad* out) { *out = {}; return TRUE; }
VH_API int getPadStyle() { return 1; }
VH_API void drawRect(float x, float y, float w, float h, uint32_t color)
{
    if (!std::isfinite(x+y+w+h) || x < 0 || y < 0 || x+w > 1.001f || y+h > 1.001f) std::abort();
    ++rectangles;
    if (drawing) std::fprintf(drawing, "rect\t%f\t%f\t%f\t%f\t%08X\n", x,y,w,h,color);
}
VH_API void drawText(const char* text, float x, float y, float size, uint32_t color, int align)
{
    if (!std::isfinite(x+y+size) || x < 0 || y < 0 || x > 1 || y > 1 || size <= 0) std::abort();
    ++texts;
    drawn_text.emplace_back(text);
    if (drawing) std::fprintf(drawing, "text\t%f\t%f\t%f\t%d\t%08X\t%s\n", x,y,size,align,color,text);
}
VH_API void drawTextBold(const char* text, float x, float y, float size, uint32_t color, int align)
{
    FILE* output = drawing;
    drawing = nullptr;
    drawText(text, x, y, size, color, align);
    drawing = output;
    if (drawing) std::fprintf(drawing, "text-bold\t%f\t%f\t%f\t%d\t%08X\t%s\n", x,y,size,align,color,text);
}
VH_API void drawTextGradient(const char* text, float x, float y, float size, const uint32_t* colors, int count, float phase, int align)
{
    if (!colors || count < 2 || count > 8 || !std::isfinite(phase)) std::abort();
    FILE* output = drawing;
    drawing = nullptr;
    drawText(text, x, y, size, colors[0], align);
    drawing = output;
    if (drawing) std::fprintf(drawing, "text-gradient\t%f\t%f\t%f\t%d\t%d\t%f\t%s\n", x,y,size,align,count,phase,text);
}
VH_API void getOverlaySize(int* width, int* height) { *width = 1920; *height = 1080; }
VH_API void drawLine(float x, float y, float end_x, float end_y, float thickness, uint32_t color)
{
    if (!std::isfinite(x+y+end_x+end_y+thickness) || x < 0 || y < 0 || end_x < 0 || end_y < 0 ||
        x > 1 || y > 1 || end_x > 1 || end_y > 1 || thickness <= 0) std::abort();
    if (drawing) std::fprintf(drawing, "line\t%f\t%f\t%f\t%f\t%f\t%08X\n", x,y,end_x,end_y,thickness,color);
}
VH_API void drawEllipse(float x, float y, float w, float h, float thickness, uint32_t color, BOOL fill)
{
    if (!std::isfinite(x+y+w+h) || x < 0 || y < 0 || x+w > 1.001f || y+h > 1.001f || w <= 0 || h <= 0) std::abort();
    if (drawing) std::fprintf(drawing, "ellipse\t%f\t%f\t%f\t%f\t%f\t%08X\t%d\n", x,y,w,h,thickness,color,fill);
}
VH_API int createTexture(const char*) { return -1; }
VH_API int createTextureResource(HMODULE, int resource) { return resource; }
VH_API void drawImage(int texture, float x, float y, float w, float h, float alpha)
{
    if (!std::isfinite(x+y+w+h+alpha) || x < 0 || y < 0 || x+w > 1.001f || y+h > 1.001f) std::abort();
    if (drawing) std::fprintf(drawing, "image\t%d\t%f\t%f\t%f\t%f\t%f\n", texture,x,y,w,h,alpha);
}
VH_API void showNotification(const char*) {}
VH_API void logLine(const char*) {}
VH_API uint32_t getGameVersion() { return GAME_BUILD; }
VH_API uint32_t getHookVersion() { return 0x302; }
VH_API void* getGameBase() { return nullptr; }
VH_API BOOL spawnObject(uint64_t, Vector3 point, Object* out)
{
    *out = {next_entity++, 0xAABBCCDDEEFF0011ull};
    positions[out->a] = point;
    return TRUE;
}
VH_API BOOL spawnVehicle(uint64_t key, Vector3 p, float, Vehicle* out) { return spawnObject(key, p, out); }
VH_API BOOL spawnPed(uint64_t key, Vector3 point, float, Ped* out) { return spawnObject(key, point, out); }
VH_API BOOL giveInventoryItem(Ped, uint32_t, uint64_t) { return TRUE; }
static Module& mod(const char* id)
{
    for (auto& m : modules) if (m.id == id) return m;
    std::abort();
}
static void press(int key)
{
    keyboard(key, 1, 0, FALSE, FALSE, FALSE, FALSE);
    menu_input();
    keyboard(key, 1, 0, FALSE, FALSE, TRUE, TRUE);
    input_finish();
}


int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    namespace fs = std::filesystem;
    const auto test_data = fs::absolute(fs::path("build") / ("test-data-" + std::to_string(GetCurrentProcessId())));
    fs::create_directories(test_data);
    SetEnvironmentVariableW(L"THEVILD_TEST_DATA", test_data.c_str());
    check(runtime_data_folder(L"C:\\Launchers\\Larp\\bin\\xinput1_4.dll") == L"C:\\Launchers\\Larp\\mods\\TheVild\\",
        "bin loader layout keeps the existing user data folder");
    check(runtime_data_folder(L"C:\\Launchers\\Other\\xinput1_4.dll") == L"C:\\Launchers\\Other\\mods\\TheVild\\",
        "flat launcher layout stores data beside the launcher");
    check(runtime_data_folder(L"C:\\Launchers\\Other\\BIN\\xinput1_4.dll") == L"C:\\Launchers\\Other\\mods\\TheVild\\",
        "bin directory matching ignores case");
    // Мод по умолчанию на английском; проверки ниже сверяют русские надписи — язык как у пользователя, выбравшего русский.
    std::ofstream(test_data / "preferences.ini") << "language=0\n";
    SetEnvironmentVariableW(L"LEONIX_SPAWN_DONE", L"1");  // вход в игру уже был: перенос при входе держит игрока под чёрным экраном
    init(nullptr);
    ctx = {player, {}, player, now, 0.05f, true};
    check(modules.size() == 1 && modules[0].id == "coop", "only the multiplayer module is registered");
    const size_t rows = modules[0].rows.size();
    press(VK_F5);
    check(!menu_open(), "F5 no longer opens the menu");
    press(VK_F11);
    check(menu_open(), "F11 opens the menu");
    drawn_text.clear();
    drawing = std::fopen("build/menu-draw.tsv", "wb");
    menu_draw();
    if (drawing) std::fclose(drawing);
    drawing = nullptr;
    const auto drawn = [](const char* text) { return std::find(drawn_text.begin(), drawn_text.end(), text) != drawn_text.end(); };
    check(rectangles >= 4 && texts >= 3 && drawn("COOP") && drawn("Teleport to player") && !drawn("Status") && !drawn("Window settings") && !drawn("Язык / Language"),
        "the menu shows only the Coop tab");
    for (size_t i = 0; i < rows + 2; ++i) { press(VK_DOWN); menu_draw(); }
    press(VK_F11);
    check(!menu_open(), "F11 closes the menu");
    {
        drawing = std::fopen("build/status-bar.tsv", "wb");
        status_bar_draw();
        Sleep(550);  // FPS считается за полсекунды
        if (drawing) std::fclose(drawing);
        drawing = std::fopen("build/status-bar.tsv", "wb");
        status_bar_draw();
        if (drawing) std::fclose(drawing);
        drawing = nullptr;
        std::ifstream bar_file("build/status-bar.tsv", std::ios::binary);
        const std::string bar((std::istreambuf_iterator<char>(bar_file)), std::istreambuf_iterator<char>());
        check(bar.find("rect\t0.000000\t0.966000\t1.000000") == std::string::npos && bar.find("Leonix multiplayer V0.1B") == std::string::npos,
            "there is no bottom bar and no project title");
        check(bar.find("\t2\t") != std::string::npos && bar.find(" FPS\n") != std::string::npos && bar.find("\t0.000000\t") != std::string::npos,
            "frame rate is shown right-aligned in the top right corner");
    }
    {
        using namespace tv::coop;
        PlayerState sent;
        sent.flags = FLAG_READY | FLAG_VEHICLE | FLAG_DRIVER;
        sent.ped_model = 0x0123456789ABCDEFull;
        sent.pos[0] = -1155.5f, sent.pos[1] = 127.25f, sent.pos[2] = 2.f;
        sent.heading = 90, sent.speed = 12;
        sent.car_model = 0x1122334455667788ull;
        sent.car_vel[0] = 30;
        sent.nick = "Игрок\x01 One";
        PlayerState got;
        check(decode_state(encode_state(sent), &got) && got.ped_model == sent.ped_model && got.pos[1] == 127.25f &&
            got.car_model == sent.car_model && got.seat == -1 && got.nick == "Игрок One", "co-op state survives encoding and strips control characters");
    {
        const float car[3] = {0, 0, 0}, beside[3] = {5, 0, 0}, apart[3] = {12, 0, 0}, lagging[3] = {20, 0, 0}, other[3] = {60, 0, 0};
        check(tv::coop::same_ride(beside, car, 0.f, false) && !tv::coop::same_ride(lagging, car, 0.f, false),
              "a passenger of a standing car must be next to it");
        check(tv::coop::same_ride(lagging, car, 30.f, false), "a passenger who lags behind a fast car still rides in it");
        check(!tv::coop::same_ride(apart, car, 0.f, false) && tv::coop::same_ride(apart, car, 0.f, true), "a seated passenger is not thrown out by a short gap");
        check(!tv::coop::same_ride(other, car, 30.f, false), "a car far away is a different car");
    }
        auto broken = encode_state(sent);
        check(!decode_state(broken.substr(0, broken.size() - 1), &got) && !decode_state(broken + "x", &got), "co-op state rejects truncated or padded packets");
        sent.pos[0] = std::nanf("");
        check(!decode_state(encode_state(sent), &got), "co-op state rejects non-finite coordinates");
        {
            PlayerState timed;
            timed.sent_ms = 0xFFFFFFF0u;
            auto packet = encode_state(timed);
            PlayerState read;
            const bool with_time = decode_state(packet, &read) && read.timed && read.sent_ms == 0xFFFFFFF0u;
            packet.resize(packet.size() - 10);  // как шлёт старая версия мода: без времени и владения
            const bool without = decode_state(packet, &read) && !read.timed;
            check(with_time && without && !decode_state(packet + "xy", &read),
                "co-op state carries the send clock and still reads packets of older builds");
            PlayerState driver;
            driver.flags = FLAG_READY | FLAG_VEHICLE | FLAG_DRIVER;
            driver.ped_model = 1;
            driver.car_model = 2;
            driver.car_id = make_car_id(3, 7);
            driver.car_epoch = 4;
            PlayerState owned;
            const bool kept = decode_state(encode_state(driver), &owned) && owned.car_id == driver.car_id && owned.car_epoch == 4;
            driver.flags = FLAG_READY | FLAG_VEHICLE;  // пассажир машиной не владеет
            check(kept && decode_state(encode_state(driver), &owned) && owned.car_id == 0 && owned.car_epoch == 0,
                "co-op state carries the car owner claim only for the driver");
            check(make_car_id(3, 7) != make_car_id(4, 7) && make_car_id(3, 7) != make_car_id(3, 8) && make_car_id(0, 0) != 0,
                "co-op car numbers differ between players and cars and are never zero");
            check(claim_wins(5, 9, 4, 1) && !claim_wins(4, 1, 5, 9) && claim_wins(3, 1, 3, 2) && !claim_wins(3, 2, 3, 1) &&
                claim_wins(1, 9, 65535, 1) && !claim_wins(65535, 1, 1, 9),
                "co-op car_number claims: newer epoch wins, a tie goes to the lower member, epochs wrap around");
            ClaimBook book;
            const uint32_t car_number = make_car_id(2, 1);
            const bool first = book.accept(car_number, 3, 2) && book.owner(car_number) == 2;
            const bool weaker = !book.accept(car_number, 2, 5) && !book.accept(car_number, 3, 5) && book.owner(car_number) == 2;
            const bool stronger = book.accept(car_number, 4, 5) && book.owner(car_number) == 5 && book.accept(car_number, 4, 1) && book.owner(car_number) == 1;
            book.forget(1);
            check(first && weaker && stronger && book.owner(car_number) == -1 && book.accept(0, 0, 9) && book.size() == 0,
                "co-op claim book keeps the strongest driver of each car_number and forgets players who left");
            const float here[3] = {0, 0, 0}, close_by[3] = {20, 0, 0}, across[3] = {500, 0, 0};
            check(!is_teleport(here, close_by, 0.07) && is_teleport(here, across, 0.07) && !is_teleport(here, across, 10) &&
                !is_teleport(here, close_by, 0.0), "co-op teleport check: fast cars are not teleports, a jump across the map is");
            LifeGuard life;
            bool fixed = false;
            const bool died = !life.update(false, 1.0) && life.update(true, 2.0);
            const bool held = life.update(false, 2.5, &fixed) && fixed;
            const bool back = !life.update(false, 3.6, &fixed) && !fixed;
            check(died && held && back, "co-op life guard ignores a late 'alive' right after death and lets a real respawn through");
            RttHistory history;
            for (int i = 0; i < 70; ++i) history.add(i * 0.5, 40 + i % 3);
            history.add(34.9, 999);  // раньше чем через полсекунды — не записывается
            check(history.values().size() == RttHistory::KEEP && history.min() == 40 && history.max() == 42 && history.average() == 41,
                "co-op ping history keeps 30 s of samples with min, average and max");
            {
                PlayerState walker;
                walker.flags = FLAG_READY;
                walker.ped_model = 0xABCDEF0123456789ull;
                walker.pos[0] = -5123.47f, walker.pos[1] = 8191.01f, walker.pos[2] = 31.5f;
                walker.heading = -91.3f, walker.speed = 6.25f;
                walker.nick = "Друг";
                walker.sent_ms = 777;
                PlayerState framed;
                const auto key = encode_compact(walker, true), plain = encode_compact(walker, false);
                const bool keyed = decode_state(key, &framed) && framed.ped_model == walker.ped_model && framed.nick == "Друг" &&
                    std::fabs(framed.pos[0] - walker.pos[0]) < 0.006f && std::fabs(framed.pos[1] - walker.pos[1]) < 0.006f &&
                    std::fabs(framed.heading - walker.heading) < 0.01f && std::fabs(framed.speed - 6.25f) < 0.006f && framed.sent_ms == 777;
                PlayerState later;
                const bool needs_previous = !decode_state(plain, &later) && decode_state(plain, &later, &framed) &&
                    later.ped_model == walker.ped_model && later.nick == "Друг";
                check(keyed && needs_previous && plain.size() == 19 && !decode_state(plain + "x", &later, &framed) &&
                    !decode_state(plain.substr(0, 10), &later, &framed),
                    "co-op compact frame keeps centimetres, is 19 bytes on foot and reads models from the last key frame");
                PlayerState racer = walker;
                racer.flags = FLAG_READY | FLAG_VEHICLE | FLAG_DRIVER;
                racer.car_model = 0x1234;
                racer.car_pos[0] = 15000.5f, racer.car_pos[1] = -12000.25f, racer.car_pos[2] = 2.f;
                racer.car_rot[2] = 179.9f;
                racer.car_vel[0] = -55.55f;
                racer.car_id = make_car_id(2, 3), racer.car_epoch = 9;
                PlayerState seen_car;
                const auto drive = encode_compact(racer, false);
                const bool drove = decode_state(encode_compact(racer, true), &seen_car) && seen_car.car_model == 0x1234 &&
                    std::fabs(seen_car.car_pos[0] - 15000.5f) < 0.006f && std::fabs(seen_car.car_rot[2] - 179.9f) < 0.01f &&
                    std::fabs(seen_car.car_vel[0] + 55.55f) < 0.006f && seen_car.car_id == racer.car_id && seen_car.car_epoch == 9 &&
                    seen_car.pos[0] == seen_car.car_pos[0];
                PlayerState no_car_known;
                check(drove && drive.size() == 34 && !decode_state(drive, &no_car_known, &framed),
                    "co-op compact frame in a car is 34 bytes, keeps the owner claim and waits for the car model");
                PlayerState moved = walker;
                moved.pos[0] += 0.01f;
                const bool still = !state_changed(moved, walker);
                moved.pos[0] += 0.05f;
                const bool walked = state_changed(moved, walker);
                moved = walker;
                moved.heading += 359.5f;
                check(still && walked && !state_changed(moved, walker) && needs_key(racer, walker) && !needs_key(walker, walker),
                    "co-op change check ignores centimetre noise and a full turn, and asks for a key frame when the car changes");
                check(send_interval(50, true) < 0.07 && send_interval(300, true) == 0.2 && send_interval(5000, true) == 0.5 &&
                    send_interval(10, false) == 0.5, "co-op send rate drops with distance and when standing still");
                // Отправка по расписанию при 17 и 60 FPS: частота близка к 15 в секунду, а не падает вдвое.
                auto rate = [](double fps) {
                    double last = -1, clock = 0;
                    int sent = 0;
                    for (int i = 0; i < static_cast<int>(fps * 10); ++i, clock += 1 / fps)
                        if (last < 0 || send_due(clock, last, 1.0 / 15, 1 / fps)) last = send_mark(clock, last, 1.0 / 15), ++sent;
                    return sent / 10.0;
                };
                auto near_rate = [](double fps) {
                    double last = -1, clock = 0;
                    int sent = 0;
                    for (int i = 0; i < static_cast<int>(fps * 10); ++i, clock += 1 / fps)
                        if (last < 0 || send_due(clock, last, send_interval(50, true), 1 / fps)) last = send_mark(clock, last, send_interval(50, true)), ++sent;
                    return sent / 10.0;
                };
                check(near_rate(18) >= 17.5 && near_rate(18) <= 18.1 && near_rate(144) >= 29 && near_rate(144) <= 30.5,
                      "near other players frames go out up to 30 times a second, but not more often than the game's frames");
                check(rate(17.3) >= 14.5 && rate(17.3) <= 15.5 && rate(60) >= 14.5 && rate(60) <= 15.5 && rate(144) >= 14.5 && rate(144) <= 15.5,
                      "co-op frames go out about 15 times a second at low and high FPS");
            }
            {
                // Надёжные события: отправитель (участник 1) и двое получателей (2 и 3), сеть теряет и переставляет пакеты.
                EventOut sender(0xBEEF);
                const float spot[3] = {100.25f, -50.5f, 3.f};
                check(sender.post(EV_DIED, event_place(spot), {2, 3}, 0) && sender.post(EV_RESPAWNED, event_place(spot), {2, 3}, 0) &&
                    sender.post(EV_CHAT, "привет", {2, 3}, 0), "co-op events are queued");
                auto burst = sender.due(0, 40);
                check(burst.size() == 3 && sender.due(0.1, 40).empty(), "co-op events go out at once and wait before a resend");
                EventIn second, third;
                std::vector<Event> got2, got3;
                uint32_t stream = 0, oldest = 0;
                Event decoded;
                // Участник 2 получает 3-е и 1-е, 2-е потеряно; участник 3 — всё, с дублем первого.
                std::vector<uint32_t> acks2, acks3;
                for (int i : {2, 0}) {
                    decode_event(burst[i], &stream, &oldest, &decoded);
                    if (second.accept(stream, oldest, decoded, 0.05, &got2)) acks2.push_back(decoded.seq);
                }
                for (int i : {0, 0, 1, 2}) {
                    decode_event(burst[i], &stream, &oldest, &decoded);
                    if (third.accept(stream, oldest, decoded, 0.05, &got3)) acks3.push_back(decoded.seq);
                }
                const bool ordered3 = got3.size() == 3 && got3[0].type == EV_DIED && got3[2].payload == "привет" && third.duplicates == 1;
                const bool held2 = got2.size() == 1 && got2[0].type == EV_DIED;
                int to = 0;
                std::vector<uint32_t> seqs;
                const bool ack_ok = decode_ack(encode_ack(1, 0xBEEF, acks3), &to, &stream, &seqs) && to == 1 && seqs.size() == 4;  // дубль тоже подтверждается
                for (uint32_t seq : acks3) sender.ack(3, 0xBEEF, seq);
                for (uint32_t seq : acks2) sender.ack(2, 0xBEEF, seq);
                auto again = sender.due(0.3, 40);  // повтор только второго: его не подтвердил участник 2
                check(ordered3 && held2 && ack_ok && again.size() == 1 && sender.resent == 1 && sender.pending() == 1,
                    "co-op events arrive once and in order, and only the unconfirmed one is resent");
                decode_event(again[0], &stream, &oldest, &decoded);
                second.accept(stream, oldest, decoded, 0.35, &got2);
                float spot_back[3]{};
                check(got2.size() == 3 && got2[1].type == EV_RESPAWNED && read_place(got2[1].payload, spot_back) &&
                    std::fabs(spot_back[0] - 100.25f) < 0.006f && got2[2].payload == "привет",
                    "co-op events held behind a lost one are delivered once it arrives");
                sender.ack(2, 0xBEEF, decoded.seq);
                check(sender.pending() == 0 && sender.due(5, 40).empty(), "co-op events leave the queue once everyone confirmed");
                // Пропуск: событие так и не пришло — через GAP_WAIT идём дальше.
                EventIn gap;
                std::vector<Event> flow;
                Event later{5, EV_CHAT, "x"};
                Event fifth{6, EV_CHAT, "y"};
                gap.accept(7, 1, Event{1, EV_CHAT, "a"}, 0, &flow);
                gap.accept(7, 1, later, 0.1, &flow);
                gap.accept(7, 1, fifth, 0.1, &flow);
                gap.flush(1, &flow);
                const bool waited = flow.size() == 1;
                gap.flush(3.2, &flow);
                check(waited && flow.size() == 3 && gap.skipped == 3, "co-op events skip a lost one after waiting 3 s");
                // Новый поток (мод перезапущен) начинается заново; запоздавший пакет старого потока поток не сбивает.
                flow.clear();
                gap.accept(8, 1, Event{1, EV_CHAT, "new"}, 4, &flow);
                gap.accept(7, 1, Event{9, EV_CHAT, "old"}, 4, &flow);
                gap.accept(8, 1, Event{2, EV_CHAT, "next"}, 4, &flow);
                check(flow.size() == 2 && flow[1].payload == "next", "co-op events start over on a new stream and ignore the old one");
                // Переполнение: старые не выбрасываются, новое не принимается; ушедший игрок очередь не держит.
                EventOut full(1);
                for (size_t i = 0; i < EventOut::QUEUE; ++i) full.post(EV_CHAT, "m", {2}, 0);
                const bool refused = !full.post(EV_CHAT, "late", {2}, 0) && full.refused == 1;
                full.due(0, 0);
                full.left(2);
                EventOut lonely(2);
                lonely.post(EV_CHAT, "m", {4}, 0);
                lonely.due(0, 0);
                lonely.due(20, 0);
                check(refused && full.pending() == 0 && lonely.expired == 1 && lonely.pending() == 0,
                    "co-op events: a full queue refuses new ones, a player who left frees it, 15 s without an answer expires");
                LifeGuard guard;
                guard.force(true, 10);
                const bool locked = guard.update(false, 10.5);
                guard.force(false, 12);
                check(locked && !guard.update(true, 12.5) && guard.update(true, 13.5),
                    "co-op life events override late body frames for a second");
                CarDamage hurt;
                hurt.car_id = make_car_id(4, 2);
                hurt.revision = 65535;
                hurt.engine = -3990, hurt.body = 420, hurt.tank = 650;
                hurt.tyres = 0x05, hurt.windows = 0x82;
                CarDamage copy;
                const auto damage_packet = encode_damage(hurt);
                const bool damage_ok = decode_damage(damage_packet, &copy) && copy.engine == -3990 && copy.body == 420 &&
                    copy.tank == 650 && copy.tyres == 0x05 && copy.windows == 0x82 && !copy.wrecked && copy.revision == 65535;
                auto bad_damage = damage_packet;
                bad_damage[bad_damage.size() - 1] = 2;
                check(damage_ok && !decode_damage(bad_damage, &copy) && !decode_damage(damage_packet + "x", &copy),
                    "co-op car damage survives encoding and rejects broken packets");
                CarDamage later_damage = hurt;
                later_damage.revision = 1;  // через переполнение 65535 → 1 — новее
                CarDamage next_car_damage = hurt;
                next_car_damage.car_id = make_car_id(4, 3);
                check(damage_newer(later_damage, hurt) && !damage_newer(hurt, later_damage) && damage_newer(next_car_damage, hurt),
                    "co-op car damage: a newer revision wins, a late old one does not roll it back");
                CarDamage scratch = hurt;
                scratch.body = 417;
                CarDamage fixed_tyre = hurt;
                fixed_tyre.tyres = 0x01;
                CarDamage repaired = hurt;
                repaired.engine = 1000;
                CarDamage worse = hurt;
                worse.windows = 0x83;
                check(!damage_changed(scratch, hurt) && damage_changed(worse, hurt) && damage_repaired(fixed_tyre, hurt) &&
                    damage_repaired(repaired, hurt) && !damage_repaired(worse, hurt),
                    "co-op car damage ignores scratches and notices repairs that the copy must undo first");
                WorldState sky;
                sky.seq = 65535;
                sky.hour = 23, sky.minute = 59, sky.second = 30;
                sky.weather_from = 0x11223344u, sky.weather_to = 0x55667788u, sky.blend = 40000;
                WorldState sky_copy;
                const auto sky_packet = encode_world(sky);
                auto bad_sky = sky_packet;
                bad_sky[3] = 24;  // час 24 — такого нет
                WorldState next_sky = sky;
                next_sky.seq = 0;
                check(decode_world(sky_packet, &sky_copy) && sky_copy.hour == 23 && sky_copy.second == 30 && sky_copy.weather_to == 0x55667788u &&
                    sky_copy.blend == 40000 && !decode_world(bad_sky, &sky_copy) && !decode_world(sky_packet + "x", &sky_copy) &&
                    world_newer(next_sky, sky) && !world_newer(sky, next_sky),
                    "co-op world time and weather survive encoding, and an old packet does not roll them back");
                check(clock_difference(23 * 3600 + 59 * 60, 10 * 60) == 11 * 60 && clock_difference(10 * 60, 23 * 3600 + 59 * 60) == -11 * 60 &&
                    !clock_needs_set(12 * 3600, 12 * 3600 + 50) && clock_needs_set(12 * 3600, 12 * 3600 + 61) &&
                    !clock_needs_set(86399, 20),
                    "co-op clock is corrected only past a game minute, across midnight by the short way");
                std::vector<CrowdItem> street(2);
                street[0].id = 7, street[0].model = 0x1234567890ull, street[0].pos[0] = 10.25f, street[0].heading = 90;
                street[1].id = 8, street[1].model = 0xABCDEFull;
                street[1].pos[1] = -2000.5f, street[1].heading = -45;
                uint16_t street_seq = 0;
                std::vector<CrowdItem> street_copy;
                const auto street_packet = encode_crowd(300, street);
                const bool street_ok = decode_crowd(street_packet, &street_seq, &street_copy) && street_seq == 300 && street_copy.size() == 2 &&
                    std::fabs(street_copy[0].pos[0] - 10.25f) < 0.011f && std::fabs(street_copy[0].heading - 90) < 0.01f &&
                    std::fabs(street_copy[1].pos[1] + 2000.5f) < 0.011f && std::fabs(street_copy[1].heading + 45) < 0.01f;
                std::vector<CrowdItem> crowded(40, street[0]);
                std::vector<CrowdItem> crowded_copy;
                check(street_ok && !decode_crowd(street_packet + "x", &street_seq, &street_copy) &&
                    decode_crowd(encode_crowd(1, crowded), &street_seq, &crowded_copy) && crowded_copy.size() == CROWD_MAX &&
                    encode_crowd(1, crowded).size() < 1100,
                    "co-op crowd packets carry pedestrians and fit one message");
                auto place = [](int member, float x) { CrowdPlace p; p.member = member; p.pos[0] = x; return p; };
                // 1 и 2 рядом; 3 рядом с 2, но далеко от 1 — сам источник (2 уже ведомый); 4 далеко от всех.
                const auto sources = crowd_sources({place(3, 250), place(1, 0), place(2, 120), place(4, 5000)}, CROWD_RADIUS);
                check(sources.at(1) == 1 && sources.at(2) == 1 && sources.at(3) == 3 && sources.at(4) == 4,
                    "co-op crowd source is the lowest player nearby, and a follower never leads others");
                std::vector<CrowdItem> scattered(3);
                scattered[0].id = 1, scattered[0].pos[0] = 300;
                scattered[1].id = 2, scattered[1].pos[0] = 50;
                scattered[2].id = 3, scattered[2].pos[0] = 130;
                const auto picked = crowd_pick(scattered, {place(1, 0), place(2, 200)}, CROWD_RANGE, 2);
                check(picked.size() == 2 && picked[0].id == 2 && picked[1].id == 3,
                    "co-op crowd sends the nearest to any player first and nothing out of range");
                ParkedCar lot_car;
                lot_car.id = make_car_id(3, 9), lot_car.epoch = 65534, lot_car.model = 0x1122334455ull;
                lot_car.pos[0] = -1234.56f, lot_car.pos[2] = 31.5f, lot_car.rot[0] = -3, lot_car.rot[2] = 170;
                ParkedCar standing_copy;
                const auto standing_packet = encode_parked(lot_car);
                const bool standing_ok = decode_parked(standing_packet, &standing_copy) && standing_copy.id == lot_car.id &&
                    standing_copy.epoch == 65534 && standing_copy.model == lot_car.model && std::fabs(standing_copy.pos[0] + 1234.56f) < 0.011f &&
                    std::fabs(standing_copy.rot[2] - 170) < 0.01f && std::fabs(standing_copy.rot[0] + 3) < 0.01f;
                ClaimBook registry;
                registry.accept(lot_car.id, 5, 2);
                registry.force(lot_car.id, 1, 4);  // сервер рассудил: эпоха ниже, но решение окончательное
                const bool forced = registry.owner(lot_car.id) == 4 && !registry.accept(lot_car.id, 0, 2);
                registry.forget_object(lot_car.id);
                check(standing_ok && !decode_parked(standing_packet + "x", &standing_copy) && forced && registry.owner(lot_car.id) == -1,
                    "co-op registry: parked cars survive encoding and the server's owner overrides local claims");
            }
        }
        {
            // Буфер интерполяции: друг идёт по X со скоростью 3 м/с, кадры 15 в секунду, сеть дёргает приход на 0..40 мс.
            auto walk = [](int i) {
                PlayerState s;
                s.flags = FLAG_READY;
                s.ped_model = 1;
                s.pos[0] = 3.f * i / 15.f;
                s.heading = i < 30 ? 350.f : 10.f;
                s.speed = 3;
                return s;
            };
            Interpolator buffer;
            const double jitter[] = {0.0, 0.04, 0.01, 0.03, 0.0, 0.02};
            double worst = 0, last_x = -1;
            bool forward = true;
            int fed = 0;
            for (double clock = 5.0; clock < 9.0; clock += 1.0 / 60) {
                while (fed < 60 && 5.0 + fed / 15.0 + 0.05 + jitter[fed % 6] <= clock) {
                    buffer.push(walk(fed), 1000u + static_cast<uint32_t>(fed * 1000 / 15), clock);
                    ++fed;
                }
                Pose pose;
                if (!buffer.sample(clock, 1.f / 60, &pose)) continue;
                if (fed < 60 && clock > 6.0) {
                    // Где друг был на самом деле в показанный момент: по сглаженной кривой ошибки быть не должно.
                    const double shown = clock - 5.0 - 0.05 - buffer.delay();
                    worst = std::max(worst, std::fabs(pose.pos[0] - 3.0 * shown));
                    forward = forward && pose.pos[0] >= last_x - 1e-4;
                    last_x = pose.pos[0];
                }
            }
            check(worst < 0.05 && forward && buffer.delay() >= Interpolator::DELAY_MIN && buffer.delay() < 0.2,
                "co-op interpolation follows the real path through network jitter without stepping back");
            Pose end;
            buffer.sample(20.0, 1.f / 60, &end);
            check(end.pos[0] <= 3.f * 59 / 15 + 3.f * PREDICT_MAX + 1e-3, "co-op interpolation stops guessing after the friend goes quiet");
            Pose turn;
            Interpolator spin;
            spin.push(walk(29), 0, 1.0);
            spin.push(walk(30), 100, 1.1);
            spin.sample(1.0, 0, &turn);                   // первая выборка задаёт задержку буфера
            spin.sample(1.05 + spin.delay(), 0, &turn);  // посередине между кадрами
            check(turn.heading > 355.f || turn.heading < 5.f, "co-op interpolation turns through north, not the long way round");
            // Машина поворачивает, а новые кадры задерживаются: поворот продолжается, а не замирает до следующего кадра.
            auto turning = [](float yaw, float x) {
                PlayerState driving;
                driving.flags = FLAG_VEHICLE;
                driving.car_model = 77;
                driving.car_rot[2] = yaw;
                driving.car_pos[0] = x;
                driving.car_vel[0] = 10;
                return driving;
            };
            Interpolator drift;
            drift.push(turning(170, 0), 0, 1.0);
            drift.push(turning(-170, 1), 100, 1.1);
            Pose ahead;
            drift.sample(1.0, 0, &ahead);  // первая выборка задаёт задержку буфера
            drift.sample(1.15 + drift.delay(), 0, &ahead);
            check(ahead.extrapolated && ahead.car_rot[2] > -165.f && ahead.car_rot[2] < -155.f && ahead.car_pos[0] > 1.2f,
                  "co-op car copy keeps turning while it guesses ahead, through the ±180° seam");
            // Вращение через кватернионы: концы точно, середина по кратчайшей дуге, перевёрнутая машина не кувыркается.
            {
                const float tilt[3] = {30.f, -45.f, 120.f};
                float back[3]{};
                rotation_slerp(tilt, tilt, 0.f, back);
                const float yaw_a[3] = {0, 0, 170.f}, yaw_b[3] = {0, 0, -170.f};
                float mid[3]{};
                rotation_slerp(yaw_a, yaw_b, 0.5f, mid);
                const float roll_a[3] = {0, 170.f, 90.f}, roll_b[3] = {0, -170.f, 90.f};
                float roll_mid[3]{};
                rotation_slerp(roll_a, roll_b, 0.5f, roll_mid);
                check(std::fabs(back[0] - 30.f) < 0.01f && std::fabs(back[1] + 45.f) < 0.01f && std::fabs(back[2] - 120.f) < 0.01f &&
                          std::fabs(std::fabs(mid[2]) - 180.f) < 0.01f && std::fabs(std::fabs(roll_mid[1]) - 180.f) < 0.5f &&
                          std::fabs(std::fabs(roll_mid[2]) - 90.f) < 0.5f,
                      "co-op car rotation blends by the shortest arc, also for a car on its roof");
            }
            // Пешеход на повороте идёт дугой по соседним кадрам, а не ломаной через угол.
            {
                auto step = [](float x, float y) {
                    PlayerState on_foot;
                    on_foot.pos[0] = x, on_foot.pos[1] = y;
                    return on_foot;
                };
                Interpolator corner;
                corner.push(step(0, 0), 0, 1.0);
                corner.push(step(1, 0), 100, 1.1);
                corner.push(step(1, 1), 200, 1.2);
                corner.push(step(1, 2), 300, 1.3);
                Pose bend;
                corner.sample(1.0, 0, &bend);                    // первая выборка задаёт задержку буфера
                corner.sample(1.15 + corner.delay(), 0, &bend);  // посередине между (1, 0) и (1, 1)
                check(bend.pos[0] > 1.01f && bend.pos[1] > 0.4f && bend.pos[1] < 0.6f, "co-op walking copy rounds a corner along a curve");
            }
            // Буфер подстраивается: при неровной сети запас растёт, при ровной — возвращается к минимуму.
            {
                Interpolator adapt;
                Pose shown;
                uint32_t seed = 7;
                auto noise = [&seed]() { seed = seed * 1664525u + 1013904223u; return static_cast<double>(seed >> 8) / 16777216.0; };
                double tick = 1.0;
                int frame = 0;
                auto feed = [&](double seconds, double spread) {
                    for (const double end = tick + seconds; tick < end; tick += 1.0 / 60) {
                        while (frame / 15.0 + 1.0 + 0.03 + spread <= tick) {
                            adapt.push(walk(frame % 25), static_cast<uint32_t>(frame * 1000 / 15), frame / 15.0 + 1.0 + 0.03 + noise() * spread);
                            ++frame;
                        }
                        adapt.sample(tick, 1.0 / 60, &shown);
                    }
                };
                feed(20, 0.08);
                const double rough = adapt.delay();
                feed(40, 0.0);
                const double calm = adapt.delay();
                check(rough > 0.15 && calm < 0.11 && rough > calm + 0.06, "co-op buffer grows on a rough network and shrinks back when it calms down");
            }
            // Время прихода из сетевого потока, а не по кадру игры: при 18 FPS запас буфера меньше.
            {
                auto settle = [&walk](bool by_frame) {
                    Interpolator one;
                    Pose shown;
                    double tick = 1.0;
                    int frame = 0;
                    for (; tick < 30; tick += 1.0 / 18) {
                        while (frame / 15.0 + 1.03 <= tick) {
                            const double exact = frame / 15.0 + 1.03;
                            one.push(walk(frame % 25), static_cast<uint32_t>(frame * 1000 / 15), by_frame ? tick : exact);
                            ++frame;
                        }
                        one.sample(tick, 1.0 / 18, &shown);
                    }
                    return one.delay();
                };
                const double exact = settle(false), framed = settle(true);
                check(exact + 0.04 < framed && exact < 0.1, "co-op exact arrival times keep the buffer short at low FPS");
            }
            // Настройки от сервера: значения зажимаются в границы, чужие номера и NaN не применяются, сброс — по умолчанию.
            {
                set_tuning({{uint8_t{TUNE_CAR_SNAP}, 100.f}, {uint8_t{TUNE_NEAR_RATE}, 20.f}, {uint8_t{200}, 1.f}, {uint8_t{TUNE_CAR_GAIN}, std::nanf("")}}, 7);
                const bool applied = tuning_set() == 7 && tuned(TUNE_CAR_SNAP) == tune_range(TUNE_CAR_SNAP).high &&
                                     std::fabs(send_interval(50, true) - 1.0 / 20) < 1e-6 && tuned(TUNE_CAR_GAIN) == tune_range(TUNE_CAR_GAIN).value &&
                                     car_snap_distance(0) == tune_range(TUNE_CAR_SNAP).high;
                reset_tuning();
                check(applied && tuning_set() == 0 && tuned(TUNE_CAR_SNAP) == tune_range(TUNE_CAR_SNAP).value &&
                          std::fabs(send_interval(50, true) - 1.0 / 30) < 1e-6,
                      "co-op sync settings from the server stay within bounds and reset to defaults");
            }
            {
                int who = 0, much = 0;
                uint32_t gun = 0;
                const bool read = read_hit(event_hit(3, 57, 0x1B06D571u), &who, &much, &gun) && who == 3 && much == 57 && gun == 0x1B06D571u;
                const bool capped = read_hit(event_hit(2, 99999, 0), &who, &much, &gun) && much == HIT_MAX;
                check(read && capped && !read_hit(event_hit(0, 10, 0), &who, &much, &gun) && !read_hit(event_hit(2, 0, 0), &who, &much, &gun) &&
                          !read_hit(event_hit(2, 10, 0) + "x", &who, &much, &gun),
                      "co-op hit events carry the target, damage and weapon and refuse broken ones");
            }
            {
                // Скин: запрос — 256 байт (ответ сервера не больше), сохранение несёт модель и вещи.
                uint8_t key[16];
                for (int i = 0; i < 16; ++i) key[i] = static_cast<uint8_t>(i + 1);
                Skin skin;
                skin.model = 0x17E47FD641C94862ull;
                skin.look = {7, 9};
                const auto get = encode_skin_get(key), save = encode_skin_save(key, skin);
                std::string reply = std::string("LXC1") + static_cast<char>(0x91) + static_cast<char>(1);
                reply.append(reinterpret_cast<const char*>(&skin.model), 8);
                reply += static_cast<char>(2);
                const uint32_t items[2] = {7, 9};
                reply.append(reinterpret_cast<const char*>(items), 8);
                bool found = false;
                Skin back;
                const bool read = decode_skin(reply, &found, &back) && found && back.model == skin.model && back.look == skin.look;
                check(get.size() == 256 && save.size() == 256 && static_cast<uint8_t>(save[5]) == 5 && read &&
                          !decode_skin(reply + "x", &found, &back),
                      "co-op skin requests fit the server's sizes and the remembered skin is read back");
            }
            Interpolator restart;
            restart.push(walk(1), 500000, 1.0);
            check(!restart.push(walk(1), 500000, 1.0) && restart.push(walk(2), 100, 2.0) && restart.size() == 1,
                "co-op interpolation drops duplicates and starts over when the friend's clock restarts");
        }
        BodyState pose;
        pose.flags = BODY_AIM | BODY_SHOOT | BODY_CROUCH;
        pose.weapon = 0x1B06D571u;
        pose.aim[0] = 10.5f, pose.aim[1] = -20.f, pose.aim[2] = 3.f;
        pose.health = 75, pose.wanted = 3, pose.shots = 65535;
        BodyState body_got;
        check(decode_body(encode_body(pose), &body_got) && body_got.flags == pose.flags && body_got.weapon == pose.weapon &&
            body_got.aim[0] == 10.5f && body_got.health == 75 && body_got.wanted == 3 && body_got.shots == 65535, "co-op pose survives encoding");
        const auto body_packet = encode_body(pose);
        check(!decode_body(body_packet.substr(0, body_packet.size() - 1), &body_got) && !decode_body(body_packet + "x", &body_got) &&
            !decode_state(body_packet, &got), "co-op pose rejects truncated, padded and foreign packets");
        pose.health = 101;
        check(!decode_body(encode_body(pose), &body_got), "co-op pose rejects health over 100%");
        pose.health = 50, pose.wanted = 7;
        check(!decode_body(encode_body(pose), &body_got), "co-op pose rejects more than six wanted stars");
        pose.wanted = 0, pose.aim[2] = std::nanf("");
        check(!decode_body(encode_body(pose), &body_got), "co-op pose rejects a non-finite aim point");
        check(loss_gap(10, 11) == 0 && loss_gap(10, 14) == 3 && loss_gap(10, 10) == 0 && loss_gap(10, 5) == 0 && loss_gap(0, 5000) == 0,
            "co-op diagnostics counts only plausible gaps in the packet counter as lost");
        check(jitter_step(0, -1, 50) == 0 && jitter_step(0, 50, 90) == 5 && jitter_step(16, 50, 50) == 14,
            "co-op diagnostics smooths ping jitter by one eighth");
        RateMeter meter;
        meter.update(10.0, 100);
        meter.update(10.5, 150);
        const bool rate_waits = meter.value() == 0;
        meter.update(11.0, 130 + 70);
        const bool counts = meter.value() == 100;
        meter.update(11.2, 5);
        check(rate_waits && counts && meter.value() == 0, "co-op diagnostics rate updates once a second and restarts after a reset");
        {
            const float at[3] = {10, 20, 5}, moving[3] = {10, 0, -2};
            float ahead[3]{};
            predict(at, moving, 0.2, false, ahead);
            const bool walk = ahead[0] == 12 && ahead[1] == 20 && ahead[2] == 5;
            predict(at, moving, 3.0, true, ahead);
            check(walk && std::fabs(ahead[0] - (10 + 10 * PREDICT_MAX)) < 1e-4f && std::fabs(ahead[2] - (5 - 2 * PREDICT_MAX)) < 1e-4f,
                "co-op prediction keeps a walker's height and never looks further than PREDICT_MAX");
            {
                CarDrive d;
                const float zero[3] = {0, 0, 0}, ahead_of_us[3] = {1, 0, 0};
                const auto first = car_drive(d, ahead_of_us, zero, zero, 1.0, 0.05f);
                // Цель уезжает на 20 м/с, копия отстаёт на метр: скорость цели плюс поправка вперёд.
                CarDrive run;
                const float t0[3] = {0, 0, 0}, t1[3] = {1, 0, 0}, v[3] = {20, 0, 0}, behind[3] = {0, 0, 0}, start[3] = {-1, 0, 0};
                car_drive(run, t0, v, t0, 1.0, 0.05f);
                const auto pull = car_drive(run, t1, v, start, 1.05, 0.05f);
                check(first.place && !first.snap && !pull.place && pull.velocity[0] > 23.f && pull.velocity[0] < 29.1f &&
                          std::fabs(pull.velocity[1]) < 0.01f,
                    "car copy is driven at the friend's speed plus a bounded correction towards him");
                (void)behind;
            }
            {
                CarDrive d;
                const float zero[3] = {0, 0, 0}, far_away[3] = {30, 0, 0};
                car_drive(d, zero, zero, zero, 1.0, 0.05f);
                const auto jump = car_drive(d, far_away, zero, zero, 1.05, 0.05f);
                const auto again = car_drive(d, far_away, zero, zero, 1.10, 0.05f);
                const auto later = car_drive(d, far_away, zero, zero, 1.70, 0.05f);
                check(jump.place && jump.snap && !again.snap && later.snap && std::fabs(car_snap_distance(30) - 10.f) < 1e-4f,
                    "car copy is moved at once when far off, but not more than twice a second");
            }
            {
                CarDrive d;
                const float spot[3] = {5, 5, 1}, zero[3] = {0, 0, 0}, near_it[3] = {5.05f, 5, 1}, nudged[3] = {5.4f, 5, 1}, pushed[3] = {6.0f, 5, 1};
                car_drive(d, spot, zero, near_it, 1.0, 0.05f);
                const auto settle = car_drive(d, spot, zero, near_it, 1.05, 0.05f);
                const auto quiet = car_drive(d, spot, zero, nudged, 1.10, 0.05f);
                const auto back = car_drive(d, spot, zero, pushed, 1.15, 0.05f);
                check(settle.rest && settle.place && quiet.rest && !quiet.place && !back.rest && back.velocity[0] < -0.5f,
                    "a parked car copy is left alone until it is really pushed away");
            }
            {
                CarDrive d;
                const float v[3] = {10, 0, 0};
                float target[3] = {0, 0, 0};
                const float stuck[3] = {0, 0, 0};
                DriveCommand held;
                for (int i = 0; i < 10; ++i) {
                    target[0] = .5f * i;
                    held = car_drive(d, target, v, stuck, 1.0 + .05 * i, 0.05f);
                }
                // Один неровный кадр — не удар: игра то отдаёт вдвое больше, то ничего, а в среднем всё как просили.
                CarDrive rough;
                float copy[3] = {0, 0, 0}, goal[3] = {0, 0, 0}, asked = 0;
                bool false_alarm = false;
                for (int i = 0; i < 40; ++i) {
                    copy[0] += asked * (i % 2 ? 1.7f : 0.3f) * 0.07f;
                    goal[0] = 10 * .07f * i;
                    const auto step = car_drive(rough, goal, v, copy, 5.0 + .07 * i, 0.07f);
                    if (step.place) copy[0] = goal[0];
                    asked = step.velocity[0];
                    false_alarm = false_alarm || step.contact;
                }
                check(!false_alarm, "an uneven frame is not taken for a collision");
                check(held.contact && held.velocity[0] <= 12.01f, "a car copy blocked by something is not forced through it");
            }
            check(!car_beyond_physics(false, 80) && car_beyond_physics(false, 95) && car_beyond_physics(true, 80) && !car_beyond_physics(true, 70),
                "far car copies are placed instead of driven, without flickering at the edge");
            check(motion_step(0.045, 0.049) == 0.049 && motion_step(0.045, 0.0) == 0.045 && motion_step(0.045, 2.0) == 0.045,
                "movement is timed by the game clock, and by the real one when the game clock stops or jumps");
            {
                CarStall hang, wall;
                const float spot[3] = {1, 2, 3};
                bool early = false, hung = false, blocked = false;
                for (int frame = 0; frame < 20; ++frame) {
                    const double moment = 100 + frame * 0.05;
                    const bool now_hung = car_stalled(hang, spot, 20.f, false, moment, 0.05f);
                    if (frame < 9) early = early || now_hung;
                    hung = hung || now_hung;
                    blocked = blocked || car_stalled(wall, spot, 20.f, true, moment, 0.05f);
                }
                check(hung && !early, "a copy hanging without physics is placed by coordinates after half a second");
                check(!blocked, "a copy held by a wall on its wheels is not teleported");
                check(!car_stalled(hang, spot, 20.f, false, 103, 0.05f), "physics is tried again after a second");
            }
            // Физика отдаёт только 90% заданной скорости: копия всё равно держится у цели и при 18, и при 120 FPS.
            for (const float fps : {18.f, 120.f}) {
                CarDrive d;
                float copy[3] = {0, 0, 0}, command[3] = {0, 0, 0};
                const float dt = 1.f / fps, v[3] = {25, 0, 0};
                float worst = 0;
                for (float clock = 0; clock < 8; clock += dt) {
                    copy[0] += command[0] * 0.9f * dt;
                    const float target[3] = {25 * clock, 0, 0};
                    const auto step = car_drive(d, target, v, copy, 10 + clock, dt);
                    if (step.place) copy[0] = target[0];
                    command[0] = step.velocity[0];
                    if (clock > 4) worst = std::max(worst, std::fabs(target[0] - copy[0]));
                }
                check(worst < 0.6f, fps < 60 ? "car copy keeps up at 18 FPS when the game gives less speed than asked"
                                             : "car copy keeps up at 120 FPS when the game gives less speed than asked");
            }
        }
        {
            AutoConnect kept;
            kept.server = "144.202.29.74";
            kept.nick = "Игрок";
            kept.password = PUBLIC_PASSWORD;
            kept.session = PUBLIC_SESSION;
            kept.create = true;
            kept.publish = false;
            put_auto_connect(kept);
            AutoConnect again;
            const bool taken = take_auto_connect(&again);
            AutoConnect twice;
            check(taken && again.server == kept.server && again.nick == "Игрок" && again.password == kept.password &&
                again.session == PUBLIC_SESSION && again.create && !again.publish && !take_auto_connect(&twice),
                "co-op hot reload hands the current session to the next build once");
        }
        {
            int rtt = -1;
            const auto ping = encode_ping(42);
            check(decode_ping(ping, &rtt) && rtt == 42 && decode_ping(encode_ping(50000), &rtt) && rtt == 9999 &&
                !decode_ping(ping + "x", &rtt) && !decode_ping(ping.substr(0, 2), &rtt) && !decode_state(ping, &got),
                "co-op ping survives encoding, is capped and rejects foreign or broken packets");
        }
        LookState look;
        look.revision = 7;
        for (uint32_t i = 1; i <= 60; ++i) look.items.push_back(0xA0000000u + i);
        LookState look_got;
        check(decode_look(encode_look(look), &look_got) && look_got.revision == 7 && look_got.items.size() == LOOK_MAX &&
            look_got.items.front() == 0xA0000001u, "co-op outfit keeps at most LOOK_MAX items");
        const auto look_packet = encode_look(look);
        check(!decode_look(look_packet.substr(0, look_packet.size() - 1), &look_got) && !decode_look(look_packet + "x", &look_got),
            "co-op outfit rejects truncated or padded packets");
        LookState zero;
        zero.items = {5u, 0u};
        check(!decode_look(encode_look(zero), &look_got), "co-op outfit rejects an empty item key");
        uint32_t id = 0;
        std::string text;
        check(decode_chat(encode_chat(42, "  привет, world  "), &id, &text) && id == 42 && text == "привет, world", "co-op chat round trip trims spaces");
        check(clean_text(std::string(200, 'a'), CHAT_MAX).size() == CHAT_MAX && clean_text("\xD0\x9F\xD1", 10) == "\xD0\x9F",
            "co-op text keeps whole UTF-8 characters within its byte limit");
        std::string host;
        uint16_t port = 0;
        check(parse_server("relay.example.net", &host, &port) && host == "relay.example.net" && port == DEFAULT_PORT &&
            parse_server("10.0.0.5:4000", &host, &port) && port == 4000 && !parse_server("bad host", &host, &port) &&
            !parse_server("h:70000", &host, &port) && !parse_server("h:", &host, &port), "co-op server address accepts host[:port] only");
        uint8_t key[32], verifier[32], other_key[32], other_verifier[32];
        check(derive_key("secret", 123456, key, verifier) && derive_key("secret", 654321, other_key, other_verifier) &&
            std::memcmp(key, other_key, 32) != 0 && std::memcmp(verifier, key, 32) != 0 && !derive_key("", 1, key, verifier),
            "co-op key depends on password and session; the server verifier is not the key");
        derive_key("secret", 123456, key, verifier);
        derive_key("guess", 123456, other_key, other_verifier);
        Cipher cipher, wrong;
        std::string blob, plain;
        uint32_t epoch = 0;
        uint64_t counter = 0;
        check(cipher.init(key) && wrong.init(other_key) && cipher.seal("LXC1head", 7, 99, "payload", &blob) && blob.find("payload") == std::string::npos &&
            cipher.open("LXC1head", blob, &epoch, &counter, &plain) && plain == "payload" && epoch == 7 && counter == 99,
            "co-op packets are encrypted and authenticated with the session key");
        auto tampered = blob;
        tampered[14] ^= 1;
        check(!cipher.open("LXC1head", tampered, &epoch, &counter, &plain) && !cipher.open("LXC1HEAD", blob, &epoch, &counter, &plain) &&
            !wrong.open("LXC1head", blob, &epoch, &counter, &plain), "co-op rejects tampered packets, foreign headers and wrong passwords");
    }
    const auto has_row = [](const char* name) {
        return std::any_of(modules[0].rows.begin(), modules[0].rows.end(), [name](const Row& item) { return item.name == name; });
    };
    check(has_row("Teleport to player") && modules[0].rows.size() == 1, "co-op menu offers only teleport to a player");
    check(!mod("coop").active(), "co-op is offline until the launcher connects it");
    mod("coop").tick();
    check(!busy(), "co-op tick stays idle while offline");
    {
        using namespace tv::coop;
        std::string info("LXC1\x86\x01\x04\x02\x00\x05\x00\x06Server", 18);
        ServerInfo server;
        check(decode_info(info, &server) && server.name == "Server" && server.max_members == 4 && server.sessions == 2 && server.players == 5,
            "launcher reads server name and player counts");
        check(!decode_info(info.substr(0, 17), &server) && !decode_info(info + "x", &server), "launcher rejects malformed server info");
        std::string info2("LXC1\x86\x02\x04\x02\x00\x05\x00\x06" "Server\x04" "Free\x02" "ru", 26);
        check(decode_info(info2, &server) && server.name == "Server" && server.mode == "Free" && server.language == "ru" && server.players == 5,
            "launcher reads mode and language of a v2 server");
        check(!decode_info(info2.substr(0, 25), &server), "launcher rejects a truncated v2 server info");
        std::string info3("LXC1\x86\x03\x05\x01\x00\x05\x00\x06" "Server\x04" "Free\x02" "ru" "\x05\x00", 28);
        check(decode_info(info3, &server) && server.players == 5 && server.max_players == 5 && server.max_members == 5 &&
            !decode_info(info3.substr(0, 27), &server), "launcher reads the server-wide player limit");
        check(decode_info(info2, &server) && server.max_players == 0, "an older server has no player limit");
        std::string players("LXC1\x87\x03\x00\x01\x04" "Vild\x5a\x00\x00\x00", 17);
        int total = 0;
        std::vector<PlayerEntry> list;
        check(decode_players(players, &total, &list) && total == 3 && list.size() == 1 && list[0].nick == "Vild" && list[0].seconds == 90,
            "launcher reads the public player list");
        check(!decode_players(players.substr(0, 16), &total, &list) && !decode_players(players + "x", &total, &list),
            "launcher rejects a malformed player list");
        std::string rules("LXC1\x88\x01\x04" "game\x03" "ABC", 15);
        Rules read_rules;
        check(decode_rules(rules, &read_rules) && read_rules.size() == 1 && read_rules[0].first == "game" && read_rules[0].second == "ABC",
            "launcher reads server rules");
        check(!decode_rules(rules.substr(0, 14), &read_rules), "launcher rejects malformed server rules");
        int online = -1;
        check(decode_online(std::string("LXC1\x89\x2a\x00\x00\x00", 9), &online) && online == 42, "the bar reads the online count");
        check(!decode_online(std::string("LXC1\x89\x2a\x00\x00", 8), &online) && !decode_online(std::string("LXC1\x86\x2a\x00\x00\x00", 9), &online),
            "a malformed or foreign reply is not an online count");
        {
            uint8_t id[16]{}, cookie[4] = {9, 8, 7, 6};
            id[0] = 1;
            const auto listen = encode_listen(id, cookie, true), quiet = encode_listen(id, cookie, false);
            check(listen.size() == 32 && listen.compare(0, 5, std::string("LXC1\x09", 5)) == 0 && listen.compare(21, 4, std::string("\x09\x08\x07\x06", 4)) == 0 &&
                listen[25] == 1 && quiet[25] == 0, "the lobby subscription carries id, cookie and the voice flag");
            uint8_t got[4]{};
            bool listening = false;
            check(decode_hello(std::string("LXC1\x8a\x01\x02\x03\x04\x01", 10), got, &listening) && listening && got[3] == 4 &&
                !decode_hello(std::string("LXC1\x8a\x01\x02\x03\x04", 9), got, &listening), "the lobby reads the server cookie");
            const auto say = encode_say(id, cookie, "Vild", "привет\x07");
            check(say.size() == 25 + 1 + 4 + 1 + 12 && say[25] == 4 && say[30] == 12, "a chat line is sent with its nick and without control characters");
            uint32_t seq = 0, stamp = 0;
            std::string nick, text;
            check(decode_line(std::string("LXC1\x8b\x05\x00\x00\x00\x10\x20\x30\x40\x04Vild\x02hi", 21), &seq, &stamp, &nick, &text) && seq == 5 &&
                stamp == 0x40302010 && nick == "Vild" && text == "hi", "the lobby reads a chat line with its server time");
            check(!decode_line(std::string("LXC1\x8b\x05\x00\x00\x00\x10\x20\x30\x40\x04Vild\x03hi", 21), &seq, &stamp, &nick, &text) &&
                !decode_line(std::string("LXC1\x8b\x05\x00\x00\x00\x10\x20\x30\x40\x04Vild\x00", 19), &seq, &stamp, &nick, &text),
                "a truncated or empty chat line is dropped");
            const auto history = encode_history(id, cookie, 0x12345678, 50);
            check(history.size() == 32 && static_cast<uint8_t>(history[4]) == 0x0C && history.compare(25, 5, std::string("\x78\x56\x34\x12\x32", 5)) == 0,
                "a history page request carries the boundary and the count");
            uint32_t first = 0, last = 0;
            check(decode_range(std::string("LXC1\x8e\x01\x00\x00\x00\x09\x00\x00\x00", 13), &first, &last) && first == 1 && last == 9 &&
                !decode_range(std::string("LXC1\x8e\x09\x00\x00\x00\x01\x00\x00\x00", 13), &first, &last), "the lobby reads the history range");
            uint16_t speaker = 0, frame_seq = 0;
            std::string frame;
            check(decode_voice(std::string("LXC1\x8c\x02\x00\x07\x00\x01X\xfc\xff", 13), &speaker, &frame_seq, &nick, &frame) && speaker == 2 &&
                frame_seq == 7 && nick == "X" && frame == std::string("\xfc\xff", 2), "the lobby reads a voice frame");
            check(!decode_voice(std::string("LXC1\x8c\x02\x00\x07\x00\x01X", 11), &speaker, &frame_seq, &nick, &frame) &&
                !decode_voice(std::string("LXC1\x8c\x02\x00\x07\x00\x01X", 11) + std::string(401, 'a'), &speaker, &frame_seq, &nick, &frame),
                "an empty or oversized voice frame is dropped");
            int denied = 0;
            check(decode_denied(std::string("LXC1\x8d\x02", 6), &denied) && denied == 2, "the lobby reads a refusal");
            int error = 0;
            OpusEncoder* encoder = opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, &error);
            OpusDecoder* decoder = opus_decoder_create(48000, 1, &error);
            std::vector<opus_int16> tone(960), back(960);
            for (int i = 0; i < 960; ++i) tone[static_cast<size_t>(i)] = static_cast<opus_int16>(8000 * std::sin(i * 2 * 3.14159265 * 440 / 48000));
            unsigned char packet[400];
            const int size = encoder ? opus_encode(encoder, tone.data(), 960, packet, sizeof packet) : -1;
            const int samples = decoder && size > 0 ? opus_decode(decoder, packet, size, back.data(), 960, 0) : -1;
            check(size > 0 && size <= 400 && samples == 960, "Opus encodes and decodes a 20 ms voice frame");
            if (encoder) opus_encoder_destroy(encoder);
            if (decoder) opus_decoder_destroy(decoder);
        }
        SetEnvironmentVariableW(L"LEONIX_COOP_SERVER", L"relay.example.net:4000");
        SetEnvironmentVariableW(L"LEONIX_COOP_NICK", L"Vild");
        SetEnvironmentVariableW(L"LEONIX_COOP_PASSWORD", L"secret");
        SetEnvironmentVariableW(L"LEONIX_COOP_SESSION", L"482913");
        SetEnvironmentVariableW(L"LEONIX_COOP_CREATE", L"1");
        SetEnvironmentVariableW(L"LEONIX_COOP_PUBLIC", L"0");
        AutoConnect launch;
        wchar_t left[8];
        check(take_auto_connect(&launch) && launch.server == "relay.example.net:4000" && launch.nick == "Vild" && launch.password == "secret" &&
            launch.session == 482913 && launch.create && !launch.publish && !GetEnvironmentVariableW(L"LEONIX_COOP_PASSWORD", left, 8),
            "game takes the launcher's connection once and clears the password from its environment");
        SetEnvironmentVariableW(L"LEONIX_COOP_SERVER", L"relay.example.net");
        SetEnvironmentVariableW(L"LEONIX_COOP_PASSWORD", L"secret");
        SetEnvironmentVariableW(L"LEONIX_COOP_SESSION", L"12");
        check(!take_auto_connect(&launch), "a malformed launcher session number is ignored");
    }
    {
        // Список убийств: заголовок, убийца, оружие из таблицы игры и жертва; смерть без убийцы — «погиб».
        drawn_text.clear();
        killfeed_add("Vild", "Бот 03", 0x3053EF4Eu, true, false);
        killfeed_add("", "Бот 21", 0, false, false);
        killfeed_draw();
        const auto has = [](const char* text) { return std::find(drawn_text.begin(), drawn_text.end(), text) != drawn_text.end(); };
        check(has("KILL FEED") && has("Vild") && has("[.50 Cal Pistol]") && has("Бот 03") && has("Бот 21") && has(tr("погиб").c_str()),
            "the kill feed shows killer, weapon and victim, and a death without a killer");
        Sleep(15800);  // никто никого не убивает — табличка погасла
        drawn_text.clear();
        killfeed_draw();
        check(drawn_text.empty(), "the kill feed is hidden after 15 seconds without kills");
        killfeed_add("Vild", "Бот 03", 0x3053EF4Eu, true, false);
        drawn_text.clear();
        killfeed_draw();
        check(has("KILL FEED"), "a new kill brings the kill feed back");
    }
    {
        // Экран смерти: убийца, оружие, расстояние, здоровье и счёт; смерть без убийцы — свой текст.
        const auto has = [](const char* text) { return std::find(drawn_text.begin(), drawn_text.end(), text) != drawn_text.end(); };
        deathscreen_scored("Knoxeer");
        deathscreen_show("Knoxeer", 0x3053EF4Eu, 23.4f, 64);
        Sleep(1500);  // все части успевают появиться
        drawn_text.clear();
        drawing = std::fopen("build/death-screen.tsv", "wb");
        deathscreen_draw(false);
        if (drawing) std::fclose(drawing);
        drawing = nullptr;
        check(has("Killed by") && has("Knoxeer") && has(".50 Cal Pistol  ·  23 m  ·  64% health") && has(":") && !has("YOU WERE KILLED"),
            "the death screen shows the killer, weapon, distance, health and the score between you");
        deathscreen_show("", 0, -1.f, -1);
        Sleep(900);
        drawn_text.clear();
        deathscreen_draw(false);
        check(has("You died") && has("No one to blame") && !has("Killed by"), "a death without a killer has its own screen");
    }
    {
        // Запись поездки: сохраняется и читается без потерь, между точками — плавно, поворот — по короткой стороне.
        std::vector<tv::coop::RoutePoint> route(3), back;
        route[1].t = 1, route[1].pos[0] = 10, route[0].rot[2] = 179, route[1].rot[2] = -179;
        route[2].t = 2, route[2].pos[0] = 30, route[2].rot[2] = -179;
        uint64_t model = 0;
        float velocity[3]{};
        check(tv::coop::route_parse(tv::coop::route_text(0xABCDEF0123ull, route), &model, &back) && model == 0xABCDEF0123ull && back.size() == 3,
            "a recorded route survives saving and loading");
        const auto half = tv::coop::route_at(back, 0.5, velocity);
        check(std::fabs(half.pos[0] - 5.f) < .01f && std::fabs(std::fabs(half.rot[2]) - 180.f) < .01f && std::fabs(velocity[0] - 10.f) < .01f,
            "route replay moves smoothly between points and turns the short way");
        check(std::fabs(tv::coop::route_at(back, 99, velocity).pos[0] - 30.f) < .01f && !tv::coop::route_parse("not a route", &model, &back),
            "route replay stops at the last point and rejects a wrong file");
    }
    std::printf("RESULT %d checks passed, %zu controls\n", checks, rows);
    return 0;
}