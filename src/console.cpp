// project: TheVild
// Журнал входа вверху слева, как чат SA-MP (без фона, «[чч:мм:сс] текст» с чёрной обводкой): пока идёт заставка входа
// и пока не выбран скин. Дальше отдельной консоли нет: те же строки идут в чат (lobby.cpp), команды «/» — тоже там.
// Если чат выключен, новая строка показывает журнал на несколько секунд.
#include "suite.h"
#include <deque>

namespace tv {
namespace {
struct Line {
    std::string text;
    int kind;
    ULONGLONG at;
    std::string stamp;  // «[чч:мм:сс] » — когда показана
    bool shown = false;
};
std::deque<Line> lines;
constexpr size_t KEEP = 60, SHOWN = 12;
constexpr ULONGLONG POP_MS = 6000, POP_OUT = 600;
constexpr float LEFT = .012f, TOP = .020f, WIDTH = .46f, SIZE = .0165f, ROW = .0215f;
constexpr uint32_t COLORS[] = {0xFFFFFFFF, 0xA9C4E4FF, 0x88EE88FF, 0xFFD35AFF, 0xFF6A5AFF};  // по EntryKind
ULONGLONG popped_at = 0;  // когда пришла последняя строка: при выключенном чате видна POP_MS
// При входе строки показываются по одной, раз в 1,5–2 секунды: видно, как идёт подключение. Позже — сразу.
constexpr ULONGLONG PACE_FOR = 60000, PACE_MIN = 1500, PACE_SPREAD = 501;
ULONGLONG pace_from = 0, next_line_at = 0;

size_t revealed()
{
    size_t count = 0;
    while (count < lines.size() && lines[count].shown) ++count;
    return count;
}
void reveal()
{
    const ULONGLONG now = GetTickCount64();
    for (auto& line : lines) {
        if (line.shown) continue;
        const bool paced = (!pace_from || now - pace_from < PACE_FOR);
        if (paced && now < next_line_at) return;
        if (!pace_from) pace_from = now;
        SYSTEMTIME t;
        GetLocalTime(&t);
        line.stamp = format("[%02u:%02u:%02u] ", t.wHour, t.wMinute, t.wSecond);
        line.shown = true;
        next_line_at = now + PACE_MIN + now % PACE_SPREAD;
        if (!welcome_covering() && !entry_screen()) popped_at = now;
        if (paced) return;
    }
}

size_t glyphs(const std::string& text)
{
    size_t count = 0;
    for (const unsigned char c : text) count += (c & 0xC0) != 0x80;
    return count;
}
void pop_glyph(std::string& text)
{
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
    if (!text.empty()) text.pop_back();
}
uint32_t faded(uint32_t color, float k)
{
    return (color & 0xFFFFFF00) | static_cast<uint32_t>(static_cast<float>(color & 0xFF) * std::clamp(k, 0.f, 1.f));
}
float level()
{
    // Видимость: заставка — вместе с ней; выбор скина — всегда; потом — только если чат выключен.
    const float cover = welcome_cover_level();
    if (cover > 0.f) return cover;
    if (skins_active()) return 1.f;  // пока не нажата «Spawn», журнал входа остаётся на экране
    if (lobby_chat_on() || entry_screen() || !popped_at) return 0.f;
    const ULONGLONG age = GetTickCount64() - popped_at;
    if (age >= POP_MS) return 0.f;
    return age > POP_MS - POP_OUT ? static_cast<float>(POP_MS - age) / POP_OUT : 1.f;
}
}  // namespace

void entry_log(const std::string& text, int kind)
{
    if (!lines.empty() && lines.back().text == text && lines.back().kind == kind) return;
    lines.push_back({text, kind, GetTickCount64(), {}});
    while (lines.size() > KEEP) lines.pop_front();
    lobby_system(text, kind);
    if (!welcome_covering() && !entry_screen()) popped_at = GetTickCount64();
}

bool console_shown() { return level() > 0.f; }
float console_bottom()
{
    if (level() <= 0.f) return 0.f;
    const size_t count = std::min(revealed(), SHOWN);
    return TOP + static_cast<float>(count) * ROW;
}

void console_draw()
{
    const float k = level();
    if (k <= 0.f || on_testground()) return;
    int width = 0, height = 0;
    getOverlaySize(&width, &height);
    if (width <= 0 || height <= 0) return;
    const float aspect = static_cast<float>(height) / static_cast<float>(width);
    const float glyph = .56f * SIZE * aspect;
    const auto columns = static_cast<size_t>(WIDTH / glyph);
    const ULONGLONG now = GetTickCount64();
    const float px = std::max(1.f, static_cast<float>(height) / 900.f) / static_cast<float>(height);  // толщина обводки

    reveal();
    const size_t ready = revealed();
    const size_t count = std::min(ready, SHOWN);
    float y = TOP;
    for (size_t i = ready - count; i < ready; ++i) {
        const auto& line = lines[i];
        std::string text = line.stamp + line.text;
        // Строка «идёт сейчас» — последняя и под заставкой: бегущие точки; прошлые — с многоточием.
        if (line.kind == ENTRY_PENDING) text += i + 1 == ready && welcome_covering() ? std::string(1 + now / 350 % 3, '.') : "...";
        while (glyphs(text) > columns && !text.empty()) pop_glyph(text);
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                if (dx || dy)
                    drawTextBold(text.c_str(), LEFT + static_cast<float>(dx) * px * aspect, y + static_cast<float>(dy) * px, SIZE,
                                 faded(0x000000FF, k), 0);
        drawTextBold(text.c_str(), LEFT, y, SIZE, faded(COLORS[std::clamp(line.kind, 0, 4)], k), 0);
        y += ROW;
    }
}
}  // namespace tv
