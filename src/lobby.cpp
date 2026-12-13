// project: TheVild
// Общий чат LeoniX поверх игры: все игроки с модом и лаунчером на сервере LeoniX. Окно с последними
// сообщениями всегда слева внизу, над нижней панелью. T — написать, Enter — отправить, Esc — отмена.
// Сервер получает только ник и текст сообщения; выключенный чат к серверу не обращается.
#include "suite.h"
#include "parts.h"

#include <cctype>
#include <cstdio>
#include <ctime>
#include <deque>
#include <sstream>

namespace tv {
namespace {
bool chat_on = true, voice_on = true;
constexpr size_t MESSAGES = 4;  // сколько последних сообщений в окне; длинное занимает несколько строк
int talk_key = 'K';
coop::Lobby* lobby = nullptr;  // создаётся при первом включении; при горячей замене поток останавливается

// Голос настраивается в лаунчере: он пишет voice.ini, мод перечитывает его раз в 2 с, прямо во время игры.
// Отдельный файл, а не preferences.ini: тот мод переписывает целиком и затёр бы выбранное в лаунчере.
void voice_settings()
{
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 2000;
    std::istringstream input(read_text(L"voice.ini"));
    std::string line, device;
    int volume = -1, gain = 100;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto split = line.find('=');
        if (split == std::string::npos || line.size() > 256) continue;
        const std::string key = line.substr(0, split), value = line.substr(split + 1);
        if (key == "device") { device = value; continue; }
        const int number = std::atoi(value.c_str());
        if (key == "enabled") voice_on = number != 0;
        else if (key == "key") talk_key = std::clamp(number, 1, 254);
        else if (key == "volume") volume = std::clamp(number, 0, 200);
        else if (key == "gain") gain = std::clamp(number, 0, 300);
    }
    if (volume < 0) return;  // файла нет: остаётся то, что в preferences.ini
    voice_volume(volume);
    voice_input(device, gain);
}

struct Shown {
    std::string nick, text;
    ULONGLONG at = 0;
    uint32_t seq = 0;   // порядок: номер строки на сервере; подсказки мода встают после последней строки
    uint32_t time = 0;  // время Unix (у подсказок мода — когда показали)
    int kind = -1;      // строка консоли мода (EntryKind); -1 — сообщение чата или подсказка
};
std::deque<Shown> history;
bool typing = false;
std::string draft;
constexpr size_t HISTORY_MAX = 60, DRAFT_MAX = 120;  // знаков, как у сервера
// Окно: тёмное стекло, сверху полоса закатных цветов и заголовок, у каждого сообщения время и ник своего цвета.
constexpr float TEXT = .0155f, ROW = .022f, HEAD = .03f, PAD = .006f, BOTTOM = .672f;  // ниже — миникарта игры, чат её не закрывает
// Окно — ровно по ширине миникарты; её левый край и ширина заданы долями высоты экрана.
constexpr float MAP_LEFT = .0213f, MAP_WIDTH = .277f;
// Строки консоли мода — цветом по EntryKind.
constexpr uint32_t KINDS[] = {0xFFFFFFFF, 0xA9C4E4FF, 0x88EE88FF, 0xFFD35AFF, 0xFF6A5AFF};
constexpr uint32_t GLASS = 0x0A0E18B0, GLASS_HEAD = 0x14192ACC, INK = 0xF4F4F8FF, OLD = 0xF4F4F8A0,
                   SYSTEM = 0xFFC86EFF, SHADOW = 0x000000D0, FIELD = 0x05070EE0, FIELD_EDGE = 0xFF3E9AFF,
                   HINT = 0x9AA3B8FF;
constexpr uint32_t SUNSET[] = {0xFF3E9AFF, 0xFF8A3DFF, 0xFFD35AFF, 0x9B5CFFFF};
// Ник — постоянным цветом по самому нику: в длинном разговоре сразу видно, кто пишет.
constexpr uint32_t NICKS[] = {0xFF6EB0FF, 0x6EC8FFFF, 0xFFB45AFF, 0x8CE68CFF, 0xC896FFFF, 0xFF8C78FF, 0x5AE6D2FF, 0xFFE164FF};
constexpr ULONGLONG FADE_MS = 45000;  // старые сообщения бледнее, но не исчезают
constexpr ULONGLONG QUIET_MS = 15000, QUIET_FADE_MS = 600;

size_t glyphs(const std::string& text)
{
    size_t count = 0;
    for (const unsigned char c : text) count += (c & 0xC0) != 0x80;
    return count;
}
void pop_glyph(std::string& text)
{
    while (!text.empty()) {
        const auto c = static_cast<unsigned char>(text.back());
        text.pop_back();
        if ((c & 0xC0) != 0x80) break;
    }
}
void add(const std::string& nick, const std::string& text, uint32_t seq = 0)
{
    if (!seq) seq = history.empty() ? 0 : history.back().seq;
    // История после подписки может прийти позже новых строк: вставляем по номеру.
    const auto at = std::upper_bound(history.begin(), history.end(), seq, [](uint32_t value, const Shown& item) { return value < item.seq; });
    history.insert(at, {nick, text, GetTickCount64(), seq, static_cast<uint32_t>(::time(nullptr))});
    while (history.size() > HISTORY_MAX) history.pop_front();
}
std::string server() { return coop_server().empty() ? std::string(coop::DEFAULT_SERVER) : coop_server(); }

// Перенос по словам: ширина знака — оценка (у оверлея нет замера текста), с запасом.
std::vector<std::string> wrap(const std::string& text, size_t width)
{
    std::vector<std::string> out;
    std::string line, word;
    auto flush_word = [&] {
        while (glyphs(word) > width) {  // слово длиннее строки режем по знакам
            std::string head;
            size_t taken = 0, i = 0;
            for (; i < word.size() && taken < width; ++taken) {
                size_t n = 1;
                while (i + n < word.size() && (static_cast<unsigned char>(word[i + n]) & 0xC0) == 0x80) ++n;
                head.append(word, i, n);
                i += n;
            }
            if (!line.empty()) { out.push_back(line); line.clear(); }
            out.push_back(head);
            word.erase(0, i);
        }
        if (word.empty()) return;
        if (!line.empty() && glyphs(line) + 1 + glyphs(word) > width) { out.push_back(line); line.clear(); }
        line += (line.empty() ? "" : " ") + word;
        word.clear();
    };
    for (const char c : text) {
        if (c == ' ') flush_word();
        else word += c;
    }
    flush_word();
    if (!line.empty()) out.push_back(line);
    return out;
}

void connect_tick()
{
#if !defined(THEVILD_TESTING)
    if (!chat_on) {
        voice_stop();
        if (lobby) lobby->stop();
        return;
    }
    if (!lobby) lobby = new coop::Lobby;
    lobby->start(server(), voice_on);
    static coop::LobbyState logged = coop::LobbyState::Off;
    if (lobby->state() != logged) {
        logged = lobby->state();
        if (logged == coop::LobbyState::Online) entry_log("Chat and voice connected", ENTRY_GOOD);
    }
    for (auto& line : lobby->take_lines()) {
        add(line.nick, line.text, line.seq);
        for (auto& item : history)  // время — серверное: история за прошлые дни покажет своё время, а не «сейчас»
            if (item.seq == line.seq && item.nick == line.nick && item.text == line.text && line.time) item.time = line.time;
    }
    // Список убийств хранит сервер: после перезапуска игры (и сервера) последние убийства приходят сразу.
    const auto me = coop_nick();
    for (const auto& kill : lobby->take_kills())
        killfeed_add(kill.killer, kill.victim, kill.weapon, !kill.killer.empty() && kill.killer == me, kill.victim == me);
    switch (lobby->take_denied()) {
    case 1: add({}, tr("Server: not so often — wait a couple of seconds")); break;
    case 2: add({}, tr("Server: four people are already talking, please wait")); break;
    default: break;
    }
    voice_settings();
    voice_tick(*lobby, voice_on, !typing, talk_key, coop_nick());
#endif
}

// Команды консоли: строка с «/» на сервер не уходит.
void command(const std::string& text)
{
    std::string name = text.substr(1);
    for (auto& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (name == "clear") {
        history.clear();
    } else if (name == "pos") {
        lobby_system(skins_where(), ENTRY_INFO);
    } else if (name == "help") {
        lobby_system("/clear - clear the chat", ENTRY_INFO);
        lobby_system("/pos - where you and the camera are", ENTRY_INFO);
    } else {
        lobby_system("Unknown command " + text + ", try /help", ENTRY_WARN);
    }
}

void send_draft()
{
    const auto text = coop::clean_text(draft, 255);
    draft.clear();
    if (text.empty()) return;
    if (text[0] == '/') return command(text);
    if (!lobby || !lobby->say(coop_nick(), text)) add({}, tr("No connection to the chat server, message not sent"));
}
}  // namespace

bool lobby_report_kill(const std::string& killer, const std::string& victim, uint32_t weapon)
{
    return lobby && lobby->state() == coop::LobbyState::Online && lobby->report_kill(killer, victim, weapon);
}
bool lobby_online() { return lobby && lobby->state() == coop::LobbyState::Online; }


void lobby_init()
{
    chat_on = preference("lobby_chat", 1, 0, 1) != 0;
    voice_on = preference("lobby_voice", 1, 0, 1) != 0;
    talk_key = preference("lobby_voice_key", 'K', 1, 254);
    voice_volume(preference("lobby_voice_volume", 100, 0, 200));
}

bool lobby_voice_on() { return chat_on && voice_on; }
bool lobby_chat_on() { return chat_on; }
int lobby_talk_key() { return talk_key; }

bool lobby_input()
{
    if (!chat_on) {
        if (typing) { typing = false; text_capture(false); }
        return false;
    }
    if (!typing) {
        if (menu_open() || entry_screen() || on_testground() || !key_pressed('T')) return false;
        typing = true;
        draft.clear();
        text_capture(true);
        blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_ALL);
        return true;
    }
    blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_ALL);
    for (const char c : text_take()) {
        if (c == '\b') pop_glyph(draft);
        else if (glyphs(draft) < DRAFT_MAX || (static_cast<unsigned char>(c) & 0xC0) == 0x80) draft += c;
    }
    if (glyphs(draft) > DRAFT_MAX) pop_glyph(draft);
    if (key_pressed(VK_RETURN) || key_pressed(VK_ESCAPE)) {
        if (key_pressed(VK_RETURN)) send_draft();
        typing = false;
        draft.clear();
        text_capture(false);
    }
    return true;
}

void lobby_system(const std::string& text, int kind)
{
    add({}, text);
    // add ставит строку без номера после всех с таким же номером — это последняя из них.
    for (auto it = history.rbegin(); it != history.rend(); ++it)
        if (it->nick.empty() && it->text == text && it->kind < 0) {
            it->kind = kind;
            break;
        }
}

uint32_t nick_color(const std::string& nick)
{
    uint32_t hash = 2166136261u;
    for (const unsigned char c : nick) hash = (hash ^ c) * 16777619u;
    return NICKS[hash % std::size(NICKS)];
}
namespace {
uint32_t faded(uint32_t color, bool old) { return old ? (color & 0xFFFFFF00) | 0xA0 : color; }
}  // namespace

void lobby_draw()
{
    connect_tick();
    if (!chat_on || entry_screen() || on_testground()) return;
    int width = 0, height = 0;
    getOverlaySize(&width, &height);
    if (width <= 0 || height <= 0) return;
    const float aspect = static_cast<float>(height) / static_cast<float>(width);
    const float LEFT = MAP_LEFT * aspect, WIDTH = MAP_WIDTH * aspect;
    const float glyph = .56f * TEXT * aspect;  // ширина знака — оценка: у оверлея нет замера текста
    const auto columns = static_cast<size_t>(std::max(16.f, (WIDTH - 2 * PAD) / glyph));
    const ULONGLONG now = GetTickCount64();
    // Никто не пишет дольше QUIET_MS — чат гаснет целиком; новое сообщение или клавиша T возвращают его.
    float opacity = 1.f;
    if (!typing) {
        if (history.empty()) return;
        const ULONGLONG quiet = now - history.back().at;
        if (quiet >= QUIET_MS + QUIET_FADE_MS) return;
        if (quiet > QUIET_MS) opacity = 1.f - static_cast<float>(quiet - QUIET_MS) / QUIET_FADE_MS;
    }
    const auto seen = [opacity](uint32_t color) {
        return (color & 0xFFFFFF00) | static_cast<uint32_t>(static_cast<float>(color & 0xFF) * opacity);
    };

    // Строки снизу вверх: у первой строки сообщения — ник. Времени отправки нет.
    struct Out { std::string text; size_t nick; uint32_t nick_color, color; };
    std::vector<Out> rows;
    size_t messages = 0;
    for (auto it = history.rbegin(); it != history.rend() && messages < MESSAGES; ++it, ++messages) {
        const bool system = it->nick.empty();
        const bool old = now - it->at > FADE_MS && !typing;
        const std::string more = it->kind == ENTRY_PENDING ? "..." : "";
        const auto parts = wrap(system ? "•  " + it->text + more : it->nick + ": " + it->text, columns);
        for (size_t i = parts.size(); i-- > 0;)
            rows.push_back({parts[i], i == 0 && !system ? it->nick.size() + 1 : 0,
                            faded(nick_color(it->nick), old), faded(it->kind >= 0 ? KINDS[std::min(it->kind, 4)] : system ? SYSTEM : INK, old)});
    }
    const bool connected = lobby && lobby->state() == coop::LobbyState::Online;
    // Окно видно и без сообщений: на только что созданном сервере история пустая. Подсказка переносится, как сообщения.
    if (rows.empty()) {
        const auto parts = wrap(tr(connected ? "Be the first to write — everyone on the server will see it" : "Connecting to LeoniX chat…"), columns);
        for (size_t i = parts.size(); i-- > 0;) rows.push_back({parts[i], 0, 0, OLD});
    }
    const float field = typing ? ROW + .01f : 0.f;
    const float body = static_cast<float>(std::max<size_t>(rows.size(), 1)) * ROW;
    const float top = BOTTOM - field - body - HEAD - PAD;

    // Стекло, полоса закатных цветов, заголовок.
    drawRect(LEFT, top, WIDTH, BOTTOM - top, seen(GLASS));
    drawRect(LEFT, top, WIDTH, HEAD, seen(GLASS_HEAD));
    const float stripe = WIDTH / static_cast<float>(std::size(SUNSET));
    for (size_t i = 0; i < std::size(SUNSET); ++i) drawRect(LEFT + stripe * static_cast<float>(i), top, stripe, .003f, seen(SUNSET[i]));
    const float head_y = top + (HEAD - TEXT) * .5f;
    const auto step = static_cast<int>(now % 6000 * 180 / 6000);
    uint32_t title[std::size(SUNSET)];
    for (size_t i = 0; i < std::size(SUNSET); ++i) title[i] = seen(SUNSET[i]);
    drawTextGradient("LEONIX MULTIPLAYER", LEFT + PAD, head_y, TEXT, title, static_cast<int>(std::size(SUNSET)), static_cast<float>(step) / 180.f, 0);
    drawEllipse(LEFT + WIDTH - PAD - .006f * aspect, head_y + TEXT * .3f, .006f * aspect, .006f, 0, seen(connected ? 0x70F070FF : 0xFFB94CFF), TRUE);
    drawText((typing ? std::string("Enter · Esc") : tr("T — write")).c_str(), LEFT + WIDTH - PAD - .012f * aspect, head_y + TEXT * .1f,
             TEXT * .82f, seen(HINT), 2);

    const float shadow = 1.f / 1080.f;
    float y = BOTTOM - field - ROW - .002f;
    for (const auto& row : rows) {
        const float x = LEFT + PAD;
        drawText(row.text.c_str(), x + shadow * aspect, y + shadow, TEXT, seen(SHADOW), 0);
        // Ник — тем же шрифтом поверх начала строки: знаки совпадают точно. Жирный шрифт шире обычного и
        // наезжал на текст, а отдельно поставить текст после ника нельзя — у оверлея нет замера ширины текста.
        drawText(row.text.c_str(), x, y, TEXT, seen(row.color), 0);
        if (row.nick) {
            const std::string nick = row.text.substr(0, row.nick);
            drawText(nick.c_str(), x, y, TEXT, seen(row.nick_color), 0);
            drawText(nick.c_str(), x, y, TEXT, seen(row.nick_color), 0);  // второй раз — чтобы белые края под ником не просвечивали
        }
        y -= ROW;
    }
    if (typing) {
        const float fy = BOTTOM - field + .003f, fx = LEFT + PAD * .6f, fw = WIDTH - PAD * 1.2f;
        drawRect(fx, fy, fw, ROW + .002f, FIELD);
        drawLine(fx, fy + ROW + .002f, fx + fw, fy + ROW + .002f, 2.f / 1080.f, FIELD_EDGE);
        // Длинный черновик показываем с конца: видно то, что сейчас печатается.
        std::string shown = draft;
        while (glyphs(shown) + 7 > columns) {
            shown.erase(0, 1);
            while (!shown.empty() && (static_cast<unsigned char>(shown[0]) & 0xC0) == 0x80) shown.erase(0, 1);
        }
        const bool caret = now / 500 % 2 == 0;
        if (draft.empty()) drawText(tr("Message…").c_str(), fx + PAD * .6f, fy + .003f, TEXT, HINT, 0);
        drawText((shown + (caret ? "|" : " ")).c_str(), fx + PAD * .6f, fy + .003f, TEXT, INK, 0);
        const auto count = format("%d/%d", static_cast<int>(glyphs(draft)), static_cast<int>(DRAFT_MAX));
        drawText(count.c_str(), fx + fw - PAD * .6f, fy + .004f, TEXT * .8f, glyphs(draft) > DRAFT_MAX - 10 ? SYSTEM : HINT, 2);
    }
}

void lobby_stop()
{
    if (typing) { typing = false; text_capture(false); }
    voice_stop();
    if (!lobby) return;
    lobby->stop();
    delete lobby;
    lobby = nullptr;
}
}  // namespace tv
