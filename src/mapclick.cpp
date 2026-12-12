// project: TheVild
// ПКМ на большой карте — переместиться к своей метке. Метку ставит сам игрок, ПКМ игра сама закрывает карту.
// Пока карта открыта, скрипты мода стоят, поэтому щелчок ловит отдельный поток, а ожившему скрипту остаётся взять
// координаты метки (coop.cpp).
#include "suite.h"

#include <atomic>
#include <thread>
#include <vector>

namespace tv {
namespace {
constexpr ULONGLONG STALLED_MS = 300;  // скрипт столько молчит — открыто меню игры
constexpr ULONGLONG FRESH_MS = 10000;

std::atomic<ULONGLONG> beat{0}, clicked_at{0};
std::atomic<bool> quit{false};
std::thread watcher;

// Открыта ли вкладка карты: розовое слово «MAP» в верхней строке меню.
bool map_tab_shown()
{
    HWND window = GetForegroundWindow();
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    RECT area{};
    POINT corner{};
    if (process != GetCurrentProcessId() || !GetClientRect(window, &area) || !ClientToScreen(window, &corner)) return false;
    // Картинка игры — 16:9 внутри окна, вокруг чёрные поля.
    int width = area.right, height = area.right * 9 / 16;
    if (height > area.bottom) height = area.bottom, width = height * 16 / 9;
    const int left = corner.x + (area.right - width) / 2 + static_cast<int>(width * .465f);
    const int top = corner.y + (area.bottom - height) / 2 + static_cast<int>(height * .025f);
    const int wide = static_cast<int>(width * .04f), tall = static_cast<int>(height * .035f);
    if (wide <= 0 || tall <= 0) return false;
    std::vector<uint32_t> pixels(static_cast<size_t>(wide) * static_cast<size_t>(tall));
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), wide, -tall, 1, 32, BI_RGB};
    const HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
    const HBITMAP bitmap = CreateCompatibleBitmap(screen, wide, tall);
    const HGDIOBJ old = SelectObject(memory, bitmap);
    const bool copied = BitBlt(memory, 0, 0, wide, tall, screen, left, top, SRCCOPY) != FALSE;
    SelectObject(memory, old);
    const bool read = copied && GetDIBits(memory, bitmap, 0, static_cast<UINT>(tall), pixels.data(), &info, DIB_RGB_COLORS) == tall;
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    if (!read) return false;
    int pink = 0;
    for (const uint32_t p : pixels) {
        const int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
        pink += r > 180 && g < 130 && b > 80 && b < 210;
    }
    return pink >= 30;
}

void watch()
{
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    bool held = false, on_map = false;
    ULONGLONG looked_at = 0;
    while (!quit) {
        const ULONGLONG now = GetTickCount64();
        // Смотрим на экран заранее: после нажатия карта уже закрывается.
        if (now - looked_at >= 100) {
            looked_at = now;
            on_map = now - beat > STALLED_MS && map_tab_shown();
        }
        const bool down = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        if (down && !held && on_map) clicked_at = now;
        held = down;
        Sleep(8);
    }
}
}  // namespace

bool map_click_tick()
{
    const ULONGLONG now = GetTickCount64();
    beat = now;
#if !defined(THEVILD_TESTING)
    if (!watcher.joinable()) {
        quit = false;
        watcher = std::thread(watch);
    }
#endif
    const ULONGLONG at = clicked_at.exchange(0);
    if (!at || now - at > FRESH_MS) return false;
    logLine("[LeoniX] mp map: right click on the world map");
    return true;
}

void map_click_stop()
{
    quit = true;
    if (watcher.joinable()) watcher.join();
}
}  // namespace tv
