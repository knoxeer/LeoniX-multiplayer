// project: TheVild
// Меню мода: одна вкладка Coop. F11 (или RB + → на геймпаде) открывает и закрывает её.
#include "suite.h"
#include <filesystem>
#include <sstream>

namespace tv {
namespace {
bool opened = false;
int row = 0;
// Ввод текста (адрес, ник, пароль, номер сессии): пока prompting, строки меню заменяет поле ввода.
bool prompting = false;
std::string prompt_title, prompt_text;
std::function<void(std::string)> prompt_submit;
bool pad_text_focus = false;  // ввод с геймпада: буквы выбираются крестовиной
int pad_letter = 0;
const std::string pad_letters = "abcdefghijklmnopqrstuvwxyz0123456789_- .";
int banner = -1;
int repeat_key = 0;
double repeat_at = 0;
constexpr float X = .02f, Y = .02f, W = .28f, ROW = .0345f;
constexpr int VISIBLE = 12;
constexpr uint32_t WHITE = 0xFFFFFFFF, MUTED = 0xA7ADB6FF;

std::vector<Row>& rows() { return modules[0].rows; }
bool hit(int key, int pad = 0) { return key_pressed(key) || (pad && key_pressed(pad)); }
bool repeat(int key, int pad = 0)
{
    if (hit(key, pad)) {
        repeat_key = key;
        repeat_at = ctx.now + .35;
        return true;
    }
    if (repeat_key != key || (!key_down(key) && !(pad && key_down(pad))) || ctx.now < repeat_at) return false;
    repeat_at = ctx.now + .075;
    return true;
}
std::string shortened(const std::string& text, size_t limit)
{
    size_t count = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) continue;
        if (++count > limit) return text.substr(0, i) + "…";
    }
    return text;
}
std::vector<std::string> help_lines(const std::string& text)
{
    std::vector<std::string> lines;
    std::istringstream input(text);
    std::string word, line;
    size_t letters = 0;
    while (input >> word) {
        const size_t count = static_cast<size_t>(std::count_if(word.begin(), word.end(), [](unsigned char c) { return (c & 0xC0) != 0x80; }));
        if (!line.empty() && letters + count + 1 > 51) {
            lines.push_back(line);
            line.clear();
            letters = 0;
            if (lines.size() == 3) return lines;
        }
        if (!line.empty()) {
            line += ' ';
            ++letters;
        }
        line += word;
        letters += count;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}
void submit_prompt()
{
    auto submit = std::move(prompt_submit);
    const auto value = prompt_text;
    prompting = pad_text_focus = false;
    if (submit && !value.empty()) submit(value);
}
// Ввод текста с клавиатуры или геймпада; true — клавиши заняты вводом.
void prompt_input()
{
    if (pad_text_focus && !pad_used()) pad_text_focus = false;
    if (pad_text_focus) {
        const int change = (repeat(VK_GAMEPAD_DPAD_RIGHT) ? 1 : 0) - (repeat(VK_GAMEPAD_DPAD_LEFT) ? 1 : 0) +
            (repeat(VK_GAMEPAD_DPAD_DOWN) ? 8 : 0) - (repeat(VK_GAMEPAD_DPAD_UP) ? 8 : 0);
        const int count = static_cast<int>(pad_letters.size());
        pad_letter = (pad_letter + change + count) % count;
        if (hit(VK_GAMEPAD_A) && prompt_text.size() < 96) prompt_text += pad_letters[pad_letter];
        if (hit(VK_GAMEPAD_X) && !prompt_text.empty()) prompt_text.pop_back();
        if (hit(VK_GAMEPAD_B)) prompting = pad_text_focus = false;
        if (hit(VK_GAMEPAD_MENU)) submit_prompt();
        return;
    }
    if (hit(VK_ESCAPE, VK_GAMEPAD_B)) {
        prompting = false;
        return;
    }
    for (int key = 'A'; key <= 'Z'; ++key) if (key_pressed(key)) prompt_text += static_cast<char>(key + 'a' - 'A');
    for (int key = '0'; key <= '9'; ++key) if (key_pressed(key)) prompt_text += static_cast<char>(key);
    if (key_pressed(VK_SPACE)) prompt_text += ' ';
    if (key_pressed(VK_OEM_MINUS)) prompt_text += key_down(VK_SHIFT) ? '_' : '-';
    if (key_pressed(VK_OEM_PERIOD)) prompt_text += '.';
    if (key_pressed(VK_OEM_COMMA)) prompt_text += ',';
    if (key_pressed(VK_OEM_1) && key_down(VK_SHIFT)) prompt_text += ':';
    if (repeat(VK_BACK) && !prompt_text.empty()) prompt_text.pop_back();
    prompt_text.resize(std::min<size_t>(prompt_text.size(), 96));
    if (hit(VK_RETURN, VK_GAMEPAD_A)) submit_prompt();
}
void rectangle(float x, float y, float width, float height, uint32_t color) { drawRect(x, y, width, height, color); }
void text(const char* value, float x, float y, float size, uint32_t color, int align) { ui_text(value, x, y, size, color, align); }
}

void menu_prompt(const std::string& name, const std::string& initial, std::function<void(std::string)> submit)
{
    prompt_title = name;
    prompt_text = initial;
    prompt_submit = std::move(submit);
    prompting = true;
    pad_text_focus = pad_used();
}
void menu_banner_load(HMODULE module)
{
    const HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10));
    const HGLOBAL loaded = resource ? LoadResource(module, resource) : nullptr;
    const auto* bytes = loaded ? static_cast<const char*>(LockResource(loaded)) : nullptr;
    const DWORD size = resource ? SizeofResource(module, resource) : 0;
    if (bytes && size) write_text(L"banner.png", std::string(bytes, size));
    const auto path = std::filesystem::path(data_path(L"banner.png")).u8string();
    banner = createTexture(path.c_str());
}
bool menu_open() { return opened; }
void menu_hide() { opened = prompting = false; }
void menu_show()
{
    opened = true;
    repeat_key = 0;
}
void menu_input()
{
    if (modules.empty()) return;
    const bool chord = key_down(VK_GAMEPAD_RIGHT_SHOULDER) && key_down(VK_GAMEPAD_DPAD_RIGHT) &&
        (key_pressed(VK_GAMEPAD_RIGHT_SHOULDER) || key_pressed(VK_GAMEPAD_DPAD_RIGHT));
    if (hit(VK_F11) || chord) {
        if (opened) menu_hide();
        else menu_show();
        if (chord) { blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_ALL); return; }
    }
    if (!opened) return;
    blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_ALL);
    if (prompting) return prompt_input();
    if (hit(VK_ESCAPE, VK_GAMEPAD_B) || hit(VK_BACK)) {
        opened = false;
        return;
    }
    const int count = static_cast<int>(rows().size());
    if (!count) return;
    const int move = (repeat(VK_DOWN, VK_GAMEPAD_DPAD_DOWN) ? 1 : 0) - (repeat(VK_UP, VK_GAMEPAD_DPAD_UP) ? 1 : 0);
    row = (std::clamp(row, 0, count - 1) + move + count) % count;
    if (hit(VK_HOME)) row = 0;
    if (hit(VK_END)) row = count - 1;
    if (hit(VK_NEXT, VK_GAMEPAD_RIGHT_SHOULDER)) row = std::min(count - 1, row + VISIBLE);
    if (hit(VK_PRIOR, VK_GAMEPAD_LEFT_SHOULDER)) row = std::max(0, row - VISIBLE);
    const int change = (repeat(VK_RIGHT, VK_GAMEPAD_DPAD_RIGHT) ? 1 : 0) - (repeat(VK_LEFT, VK_GAMEPAD_DPAD_LEFT) ? 1 : 0);
    const bool run = hit(VK_RETURN, VK_GAMEPAD_A);
    if (!change && !run) return;
    if (!ctx.ready || !modules[0].available) {
        notice(!modules[0].available ? "API unavailable for this build" : "Wait for the player to load");
        return;
    }
    const auto current = rows()[row];  // копия: действие может перестроить строки
    if (change && current.change) current.change(change);
    if (run && current.run) current.run();
    else if (change > 0 && !current.change && current.run) current.run();
}
void menu_draw()
{
    if (!opened || modules.empty()) return;
    rectangle(X, Y, W, .105f, 0xA475A0FF);
    if (banner >= 0) drawImage(banner, X, Y, W, .105f, 1.f);
    text("LeoniX", X + .014f, Y + .026f, .038f, 0x3A264BFF, 0);
    text("LeoniX", X + .012f, Y + .024f, .038f, WHITE, 0);
    rectangle(X, Y + .105f, W, ROW, 0x000000FF);
    text(shortened(tr(prompting ? prompt_title : "COOP"), 29).c_str(), X + .006f, Y + .112f, .017f, WHITE, 0);
    if (prompting) {
        rectangle(X, Y + .14f, W, pad_text_focus ? .36f : .14f, 0x000000DC);
        ui_text((prompt_text + "_").c_str(), X + .01f, Y + .16f, .020f, WHITE, 0);
        if (!pad_text_focus) {
            const auto lines = help_lines(tr("English letters, digits, spaces, - and _. Enter to confirm, Esc to cancel."));
            for (size_t i = 0; i < lines.size(); ++i) text(lines[i].c_str(), X, Y + .225f + static_cast<float>(i) * .017f, .013f, WHITE, 0);
            return;
        }
        for (size_t index = 0; index < pad_letters.size(); ++index) {
            const float x = X + .01f + static_cast<float>(index % 8) * .032f;
            const float y = Y + .22f + static_cast<float>(index / 8) * .045f;
            const bool selected = static_cast<int>(index) == pad_letter;
            if (selected) rectangle(x - .004f, y - .002f, .029f, .038f, WHITE);
            const std::string letter(1, pad_letters[index] == ' ' ? '.' : pad_letters[index]);
            ui_text(letter.c_str(), x, y, .021f, selected ? 0x000000FF : WHITE, 0);
        }
        ui_text(pad_playstation() ? "×: character · □: delete · Options: done" : "A: character · X: delete · Menu: done", X, Y + .52f, .014f, WHITE, 0);
        return;
    }
    const auto& items = rows();
    const int count = static_cast<int>(items.size());
    row = std::clamp(row, 0, std::max(0, count - 1));
    const int first = std::max(0, row - VISIBLE + 1);
    const int visible = std::min(VISIBLE, count - first);
    for (int i = 0; i < visible; ++i) {
        const auto& item = items[first + i];
        const bool selected = first + i == row;
        const uint32_t color = selected ? 0x000000FF : modules[0].available ? WHITE : MUTED;
        const float top = Y + .1395f + i * ROW;
        rectangle(X, top, W, ROW, selected ? 0xFFFFFFE8 : 0x000000B8);
        const std::string value = item.value ? item.value() : "";
        text(shortened(tr(item.name), value.size() > 3 ? 28 : 39).c_str(), X + .006f, top + .006f, .017f, color, 0);
        const auto shown = item.change ? "< " + shortened(tr(value), 16) + " >" : shortened(tr(value), 16);
        text(shown.c_str(), X + W - .007f, top + .007f, .015f, color, 2);
    }
    const float counter_top = Y + .1395f + visible * ROW;
    rectangle(X, counter_top, W, .026f, 0x000000D0);
    text(format("%d / %d", count ? row + 1 : 0, count).c_str(), X + W - .007f, counter_top + .004f, .014f, MUTED, 2);
    const auto lines = help_lines(tr(count ? items[row].help : ""));
    const float footer = counter_top + .031f;
    const float help_height = .017f * static_cast<float>(std::max<size_t>(1, lines.size())) + .016f;
    rectangle(X, footer, W, help_height, 0x000000B8);
    for (size_t i = 0; i < lines.size(); ++i)
        text(lines[i].c_str(), X + .006f, footer + .007f + static_cast<float>(i) * .017f, .013f, WHITE, 0);
    const float hints = footer + help_height + .012f;
    if (pad_used()) {
        text(pad_playstation() ? "D-pad / L: select · ×: action · ○: back" : "D-pad / L: select · A: action · B: back", X, hints, .014f, WHITE, 0);
    } else {
        text("↑↓ select   ←→ value   Enter action", X, hints, .014f, WHITE, 0);
        text("F11: close   F8: reset", X, hints + .029f, .014f, WHITE, 0);
    }
}
}
