// project: TheVild
#include "suite.h"

#include <atomic>
#include <mutex>

namespace tv {
static std::array<bool, 256> held{}, pressed{};
static VhPad controller{};
static bool using_pad = false;
static int pad_style = 0;
// Ввод текста (общий чат): символы с учётом раскладки, Shift и Caps Lock. Клавиатура приходит из окна игры,
// а читается на скрипте: между ними очередь под замком.
static std::mutex typed_lock;
static std::wstring typed;
static std::atomic<bool> typing{false};
// ===== Клавиша, которую не видит игра =====
// larp читает клавиатуру через GetAsyncKeyState и сырой ввод. Подменяем эти два импорта только у самой игры (larp.exe):
// для выбранной клавиши она получает «не нажата». Мод узнаёт о клавишах от своей среды и видит её как раньше.
// Нужно для клавиши голоса (K опускала камеру) и F9: у larp это панель статистики, она закрывала FPS мода.
// blockGameKey в нынешней среде нет.
namespace {
std::atomic<int> hidden_key{0};
constexpr int PANEL_KEY = VK_F9;  // спрятана всегда
constexpr int REPLAY_KEY = VK_F10;  // тоже: ею мод запускает повтор маршрута ботом
bool hidden(int vk) { return vk && (vk == PANEL_KEY || vk == REPLAY_KEY || vk == hidden_key); }
std::atomic<bool> hid_async{false}, hid_raw{false};
using AsyncKeyFn = SHORT(WINAPI*)(int);
using RawDataFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
AsyncKeyFn next_async = nullptr;
RawDataFn next_raw = nullptr;

SHORT WINAPI game_async_key(int vk)
{
    if (hidden(vk)) {
        if (vk == hidden_key) hid_async = true;
        return 0;
    }
    return next_async(vk);
}
UINT WINAPI game_raw_data(HRAWINPUT input, UINT command, LPVOID data, PUINT size, UINT header)
{
    const UINT read = next_raw(input, command, data, size, header);
    if (data && command == RID_INPUT && read != static_cast<UINT>(-1)) {
        auto* raw = static_cast<RAWINPUT*>(data);
        if (raw->header.dwType == RIM_TYPEKEYBOARD && hidden(raw->data.keyboard.VKey)) {
            if (raw->data.keyboard.VKey == hidden_key) hid_raw = true;
            raw->data.keyboard.VKey = 0xFF;  // «клавиши нет»
            raw->data.keyboard.MakeCode = 0;
        }
    }
    return read;
}
// Ячейка таблицы импорта игры с функцией name; nullptr — игра её не импортирует.
void** game_import(const char* name)
{
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto& table = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!table.VirtualAddress) return nullptr;
    for (auto* dll = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + table.VirtualAddress); dll->Name; ++dll) {
        if (!dll->OriginalFirstThunk) continue;
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + dll->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + dll->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const auto* by_name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (!std::strcmp(reinterpret_cast<const char*>(by_name->Name), name))
                return reinterpret_cast<void**>(&slots->u1.Function);
        }
    }
    return nullptr;
}
bool write_slot(void** slot, void* value)
{
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(slot, value);
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}
template <class F> void take_over(const char* name, F replacement, F* next)
{
    void** slot = game_import(name);
    if (!slot || *slot == reinterpret_cast<void*>(replacement)) return;
    *next = reinterpret_cast<F>(*slot);  // прежнее — до подмены: игра может позвать сразу
    write_slot(slot, reinterpret_cast<void*>(replacement));
}
template <class F> void give_back(const char* name, F replacement, F next)
{
    void** slot = game_import(name);
    if (slot && next && *slot == reinterpret_cast<void*>(replacement)) write_slot(slot, reinterpret_cast<void*>(next));
}
}  // namespace

void input_hide_key(int vk) { hidden_key = vk; }

void input_start(HMODULE, DWORD)
{
    held.fill(false);
    pressed.fill(false);
    pad_style = preference("controller.style", 0, 0, 2);
    take_over("GetAsyncKeyState", &game_async_key, &next_async);
    take_over("GetRawInputData", &game_raw_data, &next_raw);
    logLine("[LeoniX] input: ViceHook keyboard callback (1.0.1)");
    logLine(format("[LeoniX] input: F9 and the voice key are hidden from the game (async %d, raw %d)", next_async != nullptr, next_raw != nullptr)
                .c_str());
}
void input_stop()
{
    // Перед выгрузкой модуля игре возвращаются её функции.
    hidden_key = 0;
    give_back("GetAsyncKeyState", &game_async_key, next_async);
    give_back("GetRawInputData", &game_raw_data, next_raw);
    held.fill(false);
    pressed.fill(false);
}
void input_sync(bool focus)
{
    static bool said_async = false, said_raw = false;
    if (hid_async && !said_async) said_async = true, logLine("[LeoniX] input: the voice key was kept from GetAsyncKeyState");
    if (hid_raw && !said_raw) said_raw = true, logLine("[LeoniX] input: the voice key was kept from raw input");
    if (!focus) {
        held.fill(false);
        pressed.fill(false);
        controller = {};
        return;
    }
    VhPad next{};
    if (!getPadState(&next)) next = {};
    const int directions[] = {VK_GAMEPAD_DPAD_UP, VK_GAMEPAD_DPAD_DOWN, VK_GAMEPAD_DPAD_LEFT, VK_GAMEPAD_DPAD_RIGHT};
    const WORD bits[] = {1, 2, 4, 8};
    for (int i = 0; i < 4; ++i) {
        const bool stick = i == 0 ? next.thumbLY > 18000 : i == 1 ? next.thumbLY < -18000 : i == 2 ? next.thumbLX < -18000 : next.thumbLX > 18000;
        const bool down = (next.buttons & bits[i]) != 0 || stick;
        if (down && !held[directions[i]]) pressed[directions[i]] = true;
        held[directions[i]] = down;
    }
    if (next.buttons || next.leftTrigger > 40 || next.rightTrigger > 40 || std::abs(next.thumbLX) > 18000 || std::abs(next.thumbLY) > 18000)
        using_pad = true;
    controller = next;
}
void keyboard(DWORD key, WORD, BYTE scan, BOOL, BOOL, BOOL previous, BOOL up)
{
    if (key >= held.size()) return;
    // Кнопки геймпада — 0xC3..0xDA; сразу за ними обычные клавиши: [ ] ' \ (в русской раскладке х ъ э), их не отсекать.
    const bool pad_key = key >= VK_GAMEPAD_A && key <= VK_GAMEPAD_RIGHT_THUMBSTICK_LEFT;
    if (typing && !up && !pad_key) {
        BYTE state[256]{};
        // Модификаторы — и по своим нажатиям из этого же обработчика: GetAsyncKeyState у окна игры может не видеть Shift,
        // и тогда знаки с Shift (например, «?» — Shift+7 в русской раскладке) не набираются.
        for (const int k : {VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_CONTROL, VK_LCONTROL, VK_RCONTROL, VK_MENU, VK_LMENU, VK_RMENU})
            if ((GetAsyncKeyState(k) & 0x8000) || held[k]) state[k] = 0x80;
        if (state[VK_LSHIFT] || state[VK_RSHIFT]) state[VK_SHIFT] = 0x80;
        if (state[VK_LCONTROL] || state[VK_RCONTROL]) state[VK_CONTROL] = 0x80;
        if (state[VK_LMENU] || state[VK_RMENU]) state[VK_MENU] = 0x80;
        if (GetKeyState(VK_CAPITAL) & 1) state[VK_CAPITAL] = 1;
        wchar_t out[8]{};
        // Флаг 4: не трогать состояние «мёртвых» клавиш у раскладки окна игры.
        const HKL layout = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
        const int count = state[VK_CONTROL] && !state[VK_MENU] ? 0 : ToUnicodeEx(key, scan, state, out, 8, 4, layout);
        std::lock_guard<std::mutex> guard(typed_lock);
        for (int i = 0; i < count && typed.size() < 256; ++i)
            if ((out[i] >= 0x20 && out[i] != 0x7F) || out[i] == 0x08) typed += out[i];  // 0x08 — Backspace, с автоповтором
    }
    held[key] = !up;
    if (!up && !previous) pressed[key] = true;
    if (!up && !previous) using_pad = key >= VK_GAMEPAD_A && key <= VK_GAMEPAD_RIGHT_THUMBSTICK_LEFT;
}
bool pad_used() { return using_pad; }
bool pad_playstation() { return pad_style == 2 || (pad_style == 0 && getPadStyle() == 2); }
void text_capture(bool on)
{
    if (typing.exchange(on) != on) {
        std::lock_guard<std::mutex> guard(typed_lock);
        typed.clear();
    }
}
std::string text_take()
{
    std::wstring wide;
    {
        std::lock_guard<std::mutex> guard(typed_lock);
        wide.swap(typed);
    }
    if (wide.empty()) return {};
    std::string out(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    return out;
}
bool key_down(int key) { return key >= 0 && key < 256 && held[key]; }
bool key_pressed(int key) { return key >= 0 && key < 256 && pressed[key]; }
void input_finish() { pressed.fill(false); }
}
