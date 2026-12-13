// project: TheVild
#include "suite.h"
#include <cstring>
#include <unordered_map>

namespace tv {
namespace {
struct Translation { const char* source; const char* text; };
// Мод всегда на английском: исходная строка и её перевод.
static const Translation en_strings[] = {
    {" км/ч", " km/h"},
    {" м", " m"},
    {" м/с", " m/s"},
    {"%.2f м", "%.2f m"},
    {"API этой сборки недоступен", "API unavailable for this build"},
    {"ВКЛ", "ON"},
    {"ВЫКЛ", "OFF"},
    {"Вращение ", "Rotation "},
    {"Время", "Time"},
    {"Выдача оружия", "Giving weapon"},
    {"Выключен", "Off"},
    {"Дождись окончания: ", "Wait for: "},
    {"Дождись персонажа", "Wait for the player to load"},
    {"Загрузка модели отменена или истекло время ожидания", "Model loading cancelled or timed out"},
    {"Заморозить на месте", "Freeze in place"},
    {"Здоровье", "Health"},
    {"Координаты", "Coordinates"},
    {"Модель недоступна в этой сборке", "Model unavailable in this build"},
    {"Не удалось сохранить настройки", "Could not save settings"},
    {"Оружие", "Weapons"},
    {"Оружие в руках", "Equipped weapon"},
    {"Ошибка операции: ", "Operation failed: "},
    {"Персонаж", "Character"},
    {"Применить", "Apply"},
    {"Припаркованные машины", "Parked vehicles"},
    {"Пусто", "Empty"},
    {"Скорость", "Speed"},
    {"Скорость машины", "Vehicle speed"},
    {"Телепорт отменён: возвращён в исходную точку", "Teleport cancelled: returned to starting point"},
    {"Телепортация завершена", "Teleport complete"},
    {"Телепортация…", "Teleporting…"},
    {"Точка прицела", "Crosshair"},
    {"Час", "Hour"},
    {"Эта версия игры не поддерживается; функции отключены", "Unsupported game version; functions disabled"},
    {"Эффекты выключены. Операция отменена, если ещё выполнялась.", "Effects disabled. Any running operation was cancelled."},
    {"км/ч", "km/h"},
    {"↑↓ выбор   ←→ значение   Enter действие", "↑↓ select   ←→ value   Enter action"},
    {"code", "code"},
    {"tools", "tools"},
    {"vendor", "vendor"},
    {"A — буква · X — стереть · Menu — готово", "A: character · X: delete · Menu: done"},
    {"× — буква · □ — стереть · Options — готово", "×: character · □: delete · Options: done"},
    {"Авто", "Auto"},
    {"Кнопки геймпада", "Controller buttons"},
    {"Вкл", "On"},
    {"Выкл", "Off"},
    {"Водитель", "Driver"},
    {"Повреждения машины", "Vehicle Damage"},
    {" с", " s"},
    {"Остальные", "Other"},
    {"Стоя", "Standing"},
    {"Надетые вещи", "Worn items"},
    {"Цель", "Objective"},
    {"Мод", "Mod"},
    {"Игрок", "Player"},
    {"Готово", "Done"},
    {"Колёса", "Wheels"},
    {"Машина", "Machine"},
    {"Третий", "Third"},
    {"Чёрный", "Black"},
    {"Не подключено", "Not connected"},
    {"Подключение…", "Connecting…"},
    {"Нет связи с сервером…", "No connection to the server…"},
    {"Сессия %06u, игроков: %d, пинг %d мс", "Session %06u, players: %d, ping %d ms"},
    {"Номер сессии занят", "Session number is taken"},
    {"Неверный номер или пароль", "Wrong number or password"},
    {"Сессия заполнена", "Session is full"},
    {"Слишком много попыток, подожди минуту", "Too many attempts, wait a minute"},
    {"Сессия закрыта", "Session closed"},
    {"Сервер не найден, проверь адрес", "Server not found, check the address"},
    {"Ошибка сети Windows", "Windows network error"},
    {"Сервер не отвечает", "Server is not responding"},
    {"Ошибка шифрования", "Encryption error"},
    {"Связь с сервером потеряна", "Connection to the server lost"},
    {"Ошибка подключения", "Connection error"},
    {"Сначала укажи адрес сервера", "Set the server address first"},
    {"Задай пароль сессии: не короче 4 символов", "Set a session password: at least 4 characters"},
    {"Сессия %06u создаётся. Сообщи другу номер и пароль.", "Session %06u is being created. Give your friend the number and password."},
    {"Вход в сессию %06u…", "Joining session %06u…"},
    {"Игрок %d", "Player %d"},
    {"Совместная игра: машина игрока", "Co-op: player's car"},
    {"Совместная игра: игрок", "Co-op: player"},
    {"%.0f м", "%.0f m"},
    {"Ждём игроков", "Waiting for players"},
    {" (%.0f м)", " (%.0f m)"},
    {"В сессии пока нет других игроков", "No other players in the session yet"},
    {"Сначала подключись к сессии", "Join a session first"},
    {"Состояние", "Status"},
    {"Подключение к серверу совместной игры.", "Connection to the co-op server."},
    {"Адрес сервера", "Server address"},
    {"Сервер-посредник LeoniX: адрес или адрес:порт (порт по умолчанию 27015). Хранится в coop.ini.", "LeoniX relay server: address or address:port (default port 27015). Stored in coop.ini."},
    {"не задан", "not set"},
    {"Адрес сервера не подходит", "Server address is not valid"},
    {"Ник", "Nickname"},
    {"Имя над вашим персонажем у других игроков.", "Name shown above your character to other players."},
    {"Пароль сессии", "Session password"},
    {"Общий пароль: из него получается ключ шифрования, на сервер он не передаётся и не сохраняется.", "Shared password: it derives the encryption key, is never sent to the server and never saved."},
    {"Создать сессию", "Create session"},
    {"Новая закрытая сессия. Номер появится в строке «Состояние»: передай его другу вместе с паролем.", "New private session. Its number appears in the Status row: give it to your friend with the password."},
    {"Войти в сессию", "Join session"},
    {"Ввести номер сессии друга. Пароль должен совпадать.", "Enter your friend's session number. The password must match."},
    {"Номер сессии", "Session number"},
    {"Номер сессии — 6 цифр", "Session number is 6 digits"},
    {"Выйти из сессии", "Leave session"},
    {"Отключиться и убрать персонажей других игроков.", "Disconnect and remove other players' characters."},
    {"Вы вышли из сессии", "You left the session"},
    {"Игроки", "Players"},
    {"Другие игроки сессии и расстояние до них.", "Other players in the session and the distance to them."},
    {"Отправить сообщение", "Send message"},
    {"Сообщение увидят все игроки сессии.", "All players in the session will see the message."},
    {"Сообщение", "Message"},
    {"Телепорт к игроку", "Teleport to player"},
    {"Переместиться к другому игроку сессии.", "Move to another player in the session."},
    {"Ник над игроком", "Nickname above player"},
    {"Имя и расстояние над персонажами других игроков.", "Name and distance above other players' characters."},
    {"Метка на карте", "Map marker"},
    {"Анимация ходьбы", "Walking animation"},
    {"Персонаж друга идёт шагом с анимацией. Выключи, если он двигается рывками: тогда он будет просто перемещаться.", "Your friend's character walks with animation. Turn off if it moves in jerks: it will then just move into place."},
    {"Совместная игра", "Co-op"},
    {"Игра с друзьями через свой сервер", "Play with friends through your own server"},
    {"Ник в списке игроков сервера", "Nickname in server player list"},
    {"Лаунчер показывает ваш ник в списке игроков сервера. Действует со следующего подключения.", "The launcher shows your nickname in the server's player list. Takes effect from the next connection."},
    {"погиб", "died"},
    {"здоровье", "health"},
    {"Совместная игра: оружие игрока", "Co-op: player's weapon"},
    {"Совместная игра: одежда игрока", "Co-op: player's outfit"},
    {"Поза, оружие, здоровье", "Pose, weapon, health"},
    {"Друг держит то же оружие, разворачивается туда, куда целится, падает, когда погибает. Под ником — здоровье и звёзды розыска.", "Your friend holds the same weapon, turns where they aim and falls when they die. Health and wanted stars show under the nickname."},
    {"Одежда друга", "Friend's outfit"},
    {"Персонаж друга одет так же, как у него в игре. Обновляется, когда он переодевается.", "Your friend's character wears the same outfit as in their game. Updates when they change clothes."},
    {"Выстрелы и перезарядка (эксперимент)", "Shots and reloading (experimental)"},
    {"Персонаж друга видимо стреляет (без урона) и перезаряжает оружие. Экспериментально: выключи, если игра ведёт себя странно.", "Your friend's character visibly shoots (no damage) and reloads. Experimental: turn it off if the game acts strangely."},
    {"Сеть", "Network"},
    {"Пинг до сервера, потери пакетов и трафик совместной игры.", "Ping to the server, packet loss and co-op traffic."},
    {"%d мс, потери %.1f%%, %.1f КБ/с", "%d ms, loss %.1f%%, %.1f KB/s"},
    {"Сетевая диагностика", "Network diagnostics"},
    {"Общая игра сервера", "Server-wide game"},
    {"Все игроки этого сервера в одной игре: без номера сессии и пароля. Так подключает лаунчер.", "All players of this server in one game: no session number or password. This is how the launcher connects."},
    {"Подключение к общей игре сервера…", "Connecting to the server-wide game…"},
    {"Общая игра сервера, игроков: %d, пинг %d мс", "Server-wide game, players: %d, ping %d ms"},
    {"только что", "just now"},
    {"и ещё %d", "and %d more"},
    {"без ника: %d", "no nickname: %d"},
    {"Вы не подключены", "You are not connected"},
    {"%d мс", "%d ms"},
    {"нет", "none"},
    {"Слишком много неотправленных сообщений, подожди", "Too many unsent messages, please wait"},
    {"ты", "you"},
    {"Время и погода хоста", "Host's time and weather"},
    {"У всех в сессии одно время суток и одна погода — как у хоста. Хост уходит — время и погоду ведёт следующий. Выключи, чтобы менять время у себя.", "Everyone in the session has the same time of day and weather as the host. If the host leaves, the next player takes over. Turn off to change the time on your own."},
    {"Общие прохожие и машины (эксперимент)", "Shared pedestrians (experimental)"},
    {"Игроки рядом (ближе 150 м) видят одних и тех же прохожих и одни и те же машины на дорогах: их ведёт игра одного из вас, у остальных свой трафик убирается. Включите оба. Экспериментально: выключи, если игра ведёт себя странно.", "Players close together (within 150 m) see the same pedestrians and the same cars on the roads: one player's game runs them, and the others' own traffic is removed. Both of you turn it on. Experimental: turn off if the game behaves oddly."},
    {"Совместная игра: машина на дороге", "Co-op: car on the road"},
    {"Совместная игра: прохожий", "Co-op: pedestrian"},
    {"Метки других игроков на карте и мини-карте — на любом расстоянии, даже если персонаж друга ещё не появился рядом.", "Other players' markers on the map and minimap, at any distance, even before your friend's character appears nearby."},
    {"ЧАТ LEONIX", "LEONIX CHAT"},
    {"Enter — отправить · Esc — отмена", "Enter — send · Esc — cancel"},
    {"T — написать", "T — write"},
    {"Напишите первым — сообщение увидят все на сервере", "Be the first to write — everyone on the server will see it"},
    {"Сообщение…", "Message…"},
    {"ИГРОКИ", "PLAYERS"},
    {"Удерживайте %s — говорить", "Hold %s to talk"},
    {"Журнал синхронизации на сервер", "Send sync log to the server"},
    {"Раз в 10 с мод пишет в LeoniX.log состояние сети и синхронизации (пинг, потери, буфер, ошибки позиции, машины, события). С этим включено тот же журнал уходит на сервер совместной игры, чтобы по нему улучшать синхронизацию. Чат и пароль туда не попадают.", "Every 10 s the mod writes the network and sync state (ping, loss, buffer, position errors, cars, events) to LeoniX.log. With this on, the same log is sent to the co-op server to improve sync. Chat and password are never included."},
    {"Сервер заполнен: все места заняты", "Server is full: all slots are taken"},
    {"Чтобы зайти на сервер, придумайте свой ник", "Choose your own nickname to join this server"},
    {"Этот ник на сервере уже занят", "This nickname is already taken on the server"},
    {"Машину ведёт %s", "%s is driving this car"},
    {"шаг", "walk"},
    {"бег", "run"},
    {"спринт зигзагом", "zigzag sprint"},
    {"бег с остановками", "run with stops"},
    {"стрельба", "shooting"},
    {"машина", "car"},
    {"проба ходьбы", "walk test"},
    {"Бот сейчас не в машине: включи тестового бота с программой «машина»", "The bot is not in a car: start the test bot with the \"car\" program"},
    {"Выходишь из машины бота", "Getting out of the bot's car"},
    {"Ты пассажир в машине бота", "You are a passenger in the bot's car"},
    {"В машине бота нет свободного места", "There is no free seat in the bot's car"},
    {"%s: ошибка %.2f м, отставание %.0f мс", "%s: error %.2f m, lag %.0f ms"},
    {"Персонаж ещё не загрузился", "The character has not loaded yet"},
    {"Тестовый бот входит в твою сессию…", "The test bot is joining your session…"},
    {"Тестовый бот: своя сессия, другие игроки его не увидят", "Test bot: own session, other players will not see it"},
    {"Тестовый бот остановлен", "Test bot stopped"},
    {"Совместная игра: тестовый бот", "Co-op: test bot"},
    {"Совместная игра: машина бота", "Co-op: bot's car"},
    {"Бот", "Bot"},
    {"подключается…", "connecting…"},
    {"Совместная игра: одежда скина", "Co-op: skin clothes"},
    {"Тестовый бот", "Test bot"},
    {"Бот бегает рядом по программе: шаг, бег, зигзаг, остановки, стрельба, езда на машине. Он входит в сессию как отдельный игрок, ", "The bot runs next to you through a program: walking, running, zigzags, stops, shooting, driving. It joins the session as a separate player, "},
    {"а его копия, пришедшая через сервер, идёт рядом полупрозрачной. Мод точно меряет, насколько копия отстаёт и дёргается, и отправляет замеры ", "and its copy, received through the server, moves next to it semi-transparent. The mod measures exactly how much the copy lags and jerks and sends the measurements "},
    {"на сервер для подбора настроек — можно оставить на ночь. Из общей игры мод временно переходит в свою закрытую сессию и вернётся после ", "to the server to tune the settings — you can leave it overnight. From the public game the mod temporarily moves to its own private session and comes back after "},
    {"выключения. Включай на открытом ровном месте; чтобы бот ездил, перед включением посиди в машине, чтобы стрелял — возьми оружие.", "it is turned off. Turn it on in an open flat place; for the bot to drive, sit in a car before turning it on; for it to shoot, take a weapon."},
    {"Программа бота", "Bot program"},
    {"Что делает тестовый бот: всё по кругу, только пешком, только езду на машине или мишень — бегает перед тобой, а ты стреляешь ", "What the test bot does: everything in turn, only on foot, only driving, or a target — it runs in front of you and you shoot "},
    {"в него: попадания засчитываются, как по настоящему игроку, здоровье видно над головой. Не сидел в машине — бот поедет на обычном седане.", "at it: hits count as on a real player, its health is shown above its head. If you have not sat in a car, the bot drives a regular sedan."},
    {"пешком", "on foot"},
    {"мишень", "target"},
    {"всё", "everything"},
    {"Сесть к боту пассажиром", "Ride with the bot as a passenger"},
    {"Садишься пассажиром в машину тестового бота — в её копию, как друг садится к тебе. ", "You sit as a passenger in the test bot's car — in its copy, the way a friend sits in yours. "},
    {"Видно изнутри, ровно ли едет машина. Ещё раз — выйти.", "You can see from inside whether the car drives smoothly. Press again to get out."},
    {"Пустой город", "Empty city"},
    {"Ни прохожих, ни машин с водителями, ни полиции: игра их не создаёт, а уже появившихся мод убирает. Звёзд розыска не бывает. Пустые стоящие машины остаются. Пока включено, «Общие прохожие и машины» не работают.", "No pedestrians, no cars with drivers, no police: the game does not create them, and the mod removes those already there. No wanted stars. Empty parked cars stay. While on, \"Shared pedestrians and cars\" does not work."},
    {"Общее место появления", "Shared spawn point"},
    {"При запуске игры и после смерти игрок появляется в общей точке сервера.", "When the game starts and after death, the player appears at the server's shared point."},
    {"Урон между игроками", "Damage between players"},
    {"Попадания по другу (оружие, кулаки, машина) отнимают у него здоровье, его — у тебя. Урон принимается, только если у раненого это включено.", "Hits on a friend (weapons, fists, car) take their health, and theirs take yours. Damage counts only if the wounded player has this on."},
    {"Сервер: не так часто — подождите пару секунд", "Server: not so often — wait a couple of seconds"},
    {"Сервер: в эфире уже четверо, подождите", "Server: four people are already talking, please wait"},
    {"Нет связи с сервером чата, сообщение не отправлено", "No connection to the chat server, message not sent"},
    {"Общий чат", "Public chat"},
    {"Голосовой чат", "Voice chat"},
    {"Подключение к чату LeoniX…", "Connecting to LeoniX chat…"},
    {"Вы в эфире", "You are on air"},
    {"Нижняя панель", "Bottom bar"},
    {"онлайн", "online"},
    {"Микрофон недоступен: проверьте Параметры Windows → Конфиденциальность → Микрофон", "Microphone unavailable: check Windows Settings → Privacy → Microphone"},
    {"Пока никого не убили", "No kills yet"},
    {"Готово. F11 — меню / F8 — выключить эффекты", "Ready. F11: menu / F8: reset effects"},
    {"F11 закрыть   F8 сброс", "F11: close   F8: reset"},
    {"Английские буквы, цифры, пробел, - и _. Enter — подтвердить, Esc — отменить.", "English letters, digits, spaces, - and _. Enter to confirm, Esc to cancel."},
    {"Крестовина / L: выбор · ×: действие · ○: назад", "D-pad / L: select · ×: action · ○: back"},
    {"D-pad / L: выбор · A: действие · B: назад", "D-pad / L: select · A: action · B: back"},
};
std::unordered_map<std::string, std::string> selected, english;
// Ключи, которые могут быть префиксом динамической строки (оканчиваются на ' ' или ':'), от длинных к коротким:
// при промахе tr() проверяет только их, а не весь словарь.
std::vector<const std::pair<const std::string, std::string>*> prefixes;
void load_language()
{
    selected.clear();
    prefixes.clear();
    selected.reserve(std::size(en_strings));
    for (const auto& item : en_strings) selected.emplace(item.source, item.text);
    for (const auto& item : selected)
        if (!item.first.empty() && (item.first.back() == ' ' || item.first.back() == ':')) prefixes.push_back(&item);
    std::stable_sort(prefixes.begin(), prefixes.end(), [](const auto* a, const auto* b) { return a->first.size() > b->first.size(); });
}
}
void locale_init()
{
    english.clear();
    for (const auto& item : en_strings) english.emplace(item.source, item.text);
    load_language();
}
std::string tr(const std::string& text)
{
    const auto& table = selected;
    const auto found = table.find(text);
    if (found != table.end()) return found->second;
    // динамические строки сохраняют имя модели, ID и значения после переведённого префикса.
    // Первый совпавший префикс — самый длинный, как и раньше.
    for (const auto* item : prefixes)
        if (item->first.size() <= text.size() && text.compare(0, item->first.size(), item->first) == 0)
            return item->second + text.substr(item->first.size());
    // Строки, собранные из частей, переводятся по кускам: на экране не остаётся русского.
    return tr_log(text);
}
// Журнал LeoniX.log всегда на английском, какой бы язык ни был выбран в меню. Строки, собранные из частей,
// переводятся по кускам из того же словаря.
std::string tr_log(const std::string& text)
{
    const auto cyrillic = [](const std::string& s) {
        return std::any_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) == 0xD0 || static_cast<unsigned char>(c) == 0xD1; });
    };
    if (!cyrillic(text)) return text;
    const auto exact = english.find(text);
    if (exact != english.end()) return exact->second;
    static std::vector<std::pair<std::string, std::string>> parts;
    if (parts.empty() && !english.empty()) {
        // «Машину ведёт %s» — куски между подстановками.
        const auto split = [](const std::string& s) {
            std::vector<std::string> out(1);
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] != '%') { out.back() += s[i]; continue; }
                if (i + 1 < s.size() && s[i + 1] == '%') { out.back() += '%'; ++i; continue; }
                while (i + 1 < s.size() && !std::strchr("sdiufxX", s[++i])) {}
                out.emplace_back();
            }
            return out;
        };
        const auto add = [&](const std::string& source, const std::string& target) {
            const auto from = split(source), to = split(target);
            if (from.size() != to.size()) return;
            for (size_t i = 0; i < from.size(); ++i)
                if (from[i].size() >= 8 && cyrillic(from[i])) parts.emplace_back(from[i], to[i]);
        };
        for (const auto& item : english) add(item.first, item.second);
        std::stable_sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
    }
    std::string out = text;
    for (const auto& part : parts)
        for (size_t at = out.find(part.first); at != std::string::npos; at = out.find(part.first, at + part.second.size()))
            out.replace(at, part.first.size(), part.second);
    return out;
}
void ui_text(const char* text, float x, float y, float size, uint32_t color, int align)
{
    const auto translated = tr(text ? text : "");
    drawText(translated.c_str(), x, y, size, color, align);
}
}
