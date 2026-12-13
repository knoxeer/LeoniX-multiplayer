// project: TheVild
// FPS игры в правом верхнем углу, список игроков справа внизу и надпись при входе.
#include "suite.h"
#include "coop_net.h"
#include "parts.h"

namespace tv {
namespace {
bool fps_shown = true, players_shown = true;

constexpr float BAR = .034f, TEXT = .019f, EDGE = .006f;
constexpr uint32_t BACKGROUND = 0x00000066, LINE = 0xFFFFFF1C, NEUTRAL = 0xEBEBEBFF, SLOW = 0xFFB94CFF, SHADOW = 0x000000F5,
                   LIVE = 0x70F070FF;
// Закатные цвета: розовый, оранжевый, золотой, фиолетовый — и по кругу.
constexpr uint32_t SUNSET[] = {0xFF3E9AFF, 0xFF8A3DFF, 0xFFD35AFF, 0x9B5CFFFF};
constexpr ULONGLONG CYCLE_MS = 6000;  // полный круг цветов по надписи
constexpr int STEPS = 180;            // 30 сдвигов в секунду: плавно, а оверлей не перерисовывается каждый кадр

// FPS игры по её собственному счётчику кадров, усреднённый за полсекунды.
struct Rate {
    LARGE_INTEGER started{}, frequency{};
    int frame = 0, fps = -1;
    std::string text;
} rate;

void measure()
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!rate.frequency.QuadPart) QueryPerformanceFrequency(&rate.frequency);
    const int frame = MISC::GET_FRAME_COUNT();
    if (!rate.started.QuadPart || frame < rate.frame) {
        rate.started = now;
        rate.frame = frame;
        return;
    }
    const double seconds = static_cast<double>(now.QuadPart - rate.started.QuadPart) / static_cast<double>(rate.frequency.QuadPart);
    if (seconds < .5) return;
    const int fps = static_cast<int>(static_cast<double>(frame - rate.frame) / seconds + .5);
    rate.started = now;
    rate.frame = frame;
    if (fps != rate.fps) {
        rate.fps = fps;
        rate.text = format("%d FPS", fps);
    }
}

// Тень на пиксель вправо-вниз: надпись читается и на светлом небе.
void shadow(const char* text, float x, float y, int align, float aspect, float size = TEXT)
{
    const float px = 1.f / 1080.f;
    drawText(text, x + px * aspect, y + px, size, SHADOW, align);
}
// Игроки сервера: окно справа над нижней панелью. У каждого — микрофон (горит, когда говорит), ник и пинг
// с полосками связи; свой ник зелёным, свой микрофон красный, пока держите клавишу голоса.
std::string key_name(int key)
{
    wchar_t name[64]{};
    const UINT scan = MapVirtualKeyW(static_cast<UINT>(key), MAPVK_VK_TO_VSC);
    if (scan && GetKeyNameTextW(static_cast<LONG>(scan << 16), name, 64) > 0) {
        char out[128]{};
        WideCharToMultiByte(CP_UTF8, 0, name, -1, out, sizeof out, nullptr, nullptr);
        return out;
    }
    return std::string(1, static_cast<char>(key));
}
uint32_t ping_color(int ping) { return ping < 0 ? 0x8C96AAFF : ping < 80 ? 0x70F070FF : ping < 150 ? 0xFFD35AFF : 0xFF6450FF; }
// Огромная надпись при входе в игру: проявляется, держится и тает за WELCOME_MS.
constexpr ULONGLONG WELCOME_MS = 7000, WELCOME_IN = 900, WELCOME_OUT = 1500;
ULONGLONG welcome_at = 0, cover_off_at = 0;
bool covered = false;
constexpr ULONGLONG COVER_OUT = 700;
void welcome_draw()
{
    // Чёрный экран под надписью, пока игрока переносят в аэропорт: старое место из сохранения не видно.
    if (covered || cover_off_at) {
        float k = 1.f;
        if (!covered) {
            const ULONGLONG age = GetTickCount64() - cover_off_at;
            if (age >= COVER_OUT) cover_off_at = 0;
            k = 1.f - static_cast<float>(std::min<ULONGLONG>(age, COVER_OUT)) / COVER_OUT;
        }
        if (k > 0) drawRect(0, 0, 1, 1, static_cast<uint32_t>(255.f * k));
        if (covered) welcome_at = GetTickCount64() - WELCOME_IN;  // надпись держится полностью видимой
    }
    if (!welcome_at) return;
    const ULONGLONG age = GetTickCount64() - welcome_at;
    if (age >= WELCOME_MS) { welcome_at = 0; return; }
    float k = 1.f;
    if (age < WELCOME_IN) k = static_cast<float>(age) / WELCOME_IN;
    else if (age > WELCOME_MS - WELCOME_OUT) k = static_cast<float>(WELCOME_MS - age) / WELCOME_OUT;
    const auto alpha = [k](uint32_t color) { return (color & 0xFFFFFF00) | static_cast<uint32_t>(static_cast<float>(color & 0xFF) * k); };
    uint32_t colors[std::size(SUNSET)];
    for (size_t i = 0; i < std::size(SUNSET); ++i) colors[i] = alpha(SUNSET[i]);
    constexpr float BIG = .11f, SMALL = .028f;
    const float grow = .96f + .04f * k;  // чуть вырастает, пока проявляется
    const float y = .34f;
    drawRect(0, y - .03f, 1, BIG * grow + SMALL + .09f, alpha(0x05070E90));
    drawText("LEONIX MULTIPLAYER", .5f + .004f, y + .006f, BIG * grow, alpha(0x000000C0), 1);
    const auto step = static_cast<int>(GetTickCount64() % CYCLE_MS * STEPS / CYCLE_MS);
    drawTextGradient("LEONIX MULTIPLAYER", .5f, y, BIG * grow, colors, static_cast<int>(std::size(colors)), static_cast<float>(step) / STEPS, 1);
    drawText("V0.1B", .5f, y + BIG * grow + .02f, SMALL, alpha(0xF4F4F8E0), 1);
}

bool covering() { return covered || cover_off_at; }

float panel_top = 1.f;  // верх списка игроков на этом кадре
constexpr ULONGLONG TALK_SHOW_MS = 15000;

void draw_players(float aspect, float bottom)
{
    std::vector<coop::PlayerEntry> players;
    int total = 0;
    if (!online_players(&players, &total)) return;
    constexpr size_t SHOWN = 10;
    constexpr float ROW_H = .027f, SIZE = .0165f, HEAD = .032f, PAD = .008f, WIDTH = .225f;
    constexpr uint32_t GLASS = 0x0A0E18B8, GLASS_HEAD = 0x14192ACC, MIC_IDLE = 0x8C96AA90, MIC_TALK = 0x70F070FF, MIC_ME = 0xFF5A5AFF,
                       HINT = 0x9AA3B8FF, ROW_ME = 0x70F0701A, ROW_TALK = 0x70F07024;
    const auto me = coop_nick();
    const bool here = coop_online(), voice = lobby_voice_on();
    const ULONGLONG now = GetTickCount64();
    // Список нужен, чтобы видеть, кто говорит: в микрофон молчат дольше TALK_SHOW_MS — его нет.
    static ULONGLONG talked_at = 0;
    bool anyone = voice && voice_sending();
    for (const auto& player : players) anyone = anyone || (voice && voice_speaking(player.nick));
    if (anyone) talked_at = now;
    if (!talked_at || now - talked_at > TALK_SHOW_MS) {
        panel_top = bottom - EDGE;  // список убийств опускается на освободившееся место
        return;
    }
    size_t count = std::min(players.size(), SHOWN);
    const int unnamed = total - static_cast<int>(count);
    const size_t extra = (unnamed > 0 ? 1 : 0) + (here ? 0 : 1);
    const float foot = voice ? ROW_H : 0.f;
    const float height = HEAD + ROW_H * static_cast<float>(std::max<size_t>(count + extra, 1)) + foot + PAD;
    const float left = 1.f - WIDTH - EDGE, top = bottom - EDGE - height, right = left + WIDTH;
    panel_top = top;
    drawRect(left, top, WIDTH, height, GLASS);
    drawRect(left, top, WIDTH, HEAD, GLASS_HEAD);
    const float stripe = WIDTH / static_cast<float>(std::size(SUNSET));
    for (size_t i = 0; i < std::size(SUNSET); ++i) drawRect(left + stripe * static_cast<float>(i), top, stripe, .003f, SUNSET[i]);
    const float head_y = top + (HEAD - SIZE) * .5f;
    const auto step = static_cast<int>(now % CYCLE_MS * STEPS / CYCLE_MS);
    drawTextGradient(tr("PLAYERS").c_str(), left + PAD, head_y, SIZE, SUNSET, static_cast<int>(std::size(SUNSET)),
                     static_cast<float>(step) / STEPS, 0);
    // Сколько игроков на сервере из скольких мест: «31/40»; сервер без ограничения — «31 online».
    const int seats = online_max();
    drawText((seats > 0 ? format("%d/%d", total, seats) : format("%d ", total) + tr("online")).c_str(), right - PAD, head_y, SIZE * .9f, LIVE, 2);
    const float mic = SIZE * 1.05f, mic_w = mic * aspect;
    float y = top + HEAD + (ROW_H - SIZE) * .5f;
    for (size_t i = 0; i < count; ++i) {
        const auto& nick = players[i].nick;
        const bool mine = here && nick == me;
        const bool talking = voice && (mine ? voice_sending() : voice_speaking(nick));
        if (mine || talking) drawRect(left + .002f, y - (ROW_H - SIZE) * .5f, WIDTH - .004f, ROW_H, talking ? ROW_TALK : ROW_ME);
        // Говорит — микрофон зелёный и «дышит»; мы в эфире — красный.
        uint32_t mic_color = MIC_IDLE;
        if (talking) {
            const auto pulse = static_cast<uint32_t>(170 + 85 * std::sin(static_cast<double>(now % 1000) / 1000.0 * 6.2832));
            mic_color = ((mine ? MIC_ME : MIC_TALK) & 0xFFFFFF00) | pulse;
        }
        draw_mic(left + PAD, y - mic * .02f, mic, aspect, mic_color, !voice);
        const float name_x = left + PAD + mic_w + .006f;
        shadow(nick.c_str(), name_x, y, 0, aspect, SIZE);
        (mine ? drawTextBold : drawText)(nick.c_str(), name_x, y, SIZE, mine ? LIVE : NEUTRAL, 0);
        // Пинг: число и три полоски — зелёные до 80 мс, жёлтые до 150, дальше красные.
        const int ping = coop_ping(nick);
        const uint32_t color = ping_color(ping);
        const float bars_w = .0035f * aspect * 1.9f, gap = .0016f;
        const float bars_x = right - PAD - 3 * bars_w - 2 * gap;
        const int lit = ping < 0 ? 0 : ping < 80 ? 3 : ping < 150 ? 2 : 1;
        for (int b = 0; b < 3; ++b) {
            const float h = SIZE * (.45f + .27f * static_cast<float>(b));
            drawRect(bars_x + static_cast<float>(b) * (bars_w + gap), y + SIZE * 1.02f - h, bars_w, h, b < lit ? color : 0x8C96AA50);
        }
        const auto ping_text = ping >= 0 ? format("%d ms", ping) : std::string("—");
        shadow(ping_text.c_str(), bars_x - .005f, y, 2, aspect, SIZE);
        drawText(ping_text.c_str(), bars_x - .005f, y, SIZE, color, 2);
        y += ROW_H;
    }
    if (unnamed > 0) {
        drawText(format(players.size() > SHOWN ? "and %d more" : "no nickname: %d", unnamed).c_str(), left + PAD, y, SIZE * .9f, HINT, 0);
        y += ROW_H;
    }
    if (!here) {
        drawText(tr("You are not connected").c_str(), left + PAD, y, SIZE, SLOW, 0);
        y += ROW_H;
    }
    if (count + extra == 0) y += ROW_H;
    if (voice) {
        // Подсказка внизу: какая клавиша включает микрофон; пока держите — «Вы в эфире».
        drawLine(left + PAD, y - (ROW_H - SIZE) * .5f, right - PAD, y - (ROW_H - SIZE) * .5f, 1.f / 1080.f, LINE);
        const bool sending = voice_sending();
        draw_mic(left + PAD, y - mic * .02f, mic, aspect, sending ? MIC_ME : HINT, !voice_ready());
        const auto hint = sending ? tr("You are on air") : format("Hold %s to talk", key_name(lobby_talk_key()).c_str());
        drawText(hint.c_str(), left + PAD + mic_w + .006f, y, SIZE * .9f, sending ? MIC_ME : HINT, 0);
    }
}
}  // namespace

float players_top() { return panel_top; }

void status_bar_init()
{
    fps_shown = preference("status_fps", 1, 0, 1) != 0;
    players_shown = preference("status_players", 1, 0, 1) != 0;
}

void welcome_show() { welcome_at = GetTickCount64(); }
float welcome_cover_level()
{
    if (covered) return 1.f;
    if (!cover_off_at) return 0.f;
    return 1.f - static_cast<float>(std::min<ULONGLONG>(GetTickCount64() - cover_off_at, COVER_OUT)) / COVER_OUT;
}
bool welcome_covering() { return covering(); }
void welcome_cover(bool on)
{
    if (on == covered) return;
    covered = on;
    if (on) welcome_at = GetTickCount64();
    else {
        cover_off_at = GetTickCount64();
        welcome_at = cover_off_at - (WELCOME_MS - WELCOME_OUT);  // экран открылся — надпись сразу тает
    }
}

void status_bar_draw()
{
    if (fps_shown) measure();
    online_tick(true, coop_server(), players_shown);  // игра отмечается всегда: общий онлайн показывает лаунчер
    int width = 0, height = 0;
    getOverlaySize(&width, &height);
    if (width <= 0 || height <= 0) return;
    const float aspect = static_cast<float>(height) / static_cast<float>(width);
    welcome_draw();
    // Под чёрной заставкой и до нажатия Spawn — только надпись (и консоль): игроков и полосы нет.
    if (entry_screen()) return;
    panel_top = 1.f;
    if (players_shown && !on_testground()) draw_players(aspect, 1.f);
    if (!fps_shown || rate.text.empty()) return;
    // FPS — в правом верхнем углу; подложка только под цифрами (они не шире .62 высоты шрифта).
    const float w = static_cast<float>(rate.text.size()) * .62f * TEXT * aspect;
    drawRect(1.f - w - 2 * EDGE, 0, w + 2 * EDGE, BAR, BACKGROUND);
    const float y = (BAR - TEXT) * .5f - .002f;
    shadow(rate.text.c_str(), 1.f - EDGE, y, 2, aspect);
    drawText(rate.text.c_str(), 1.f - EDGE, y, TEXT, rate.fps < 30 ? SLOW : NEUTRAL, 2);
}
}  // namespace tv
