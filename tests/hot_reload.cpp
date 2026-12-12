// project: TheVild
// Горячая замена без игры: эта программа играет роль среды (экспортирует функции ViceHook, крутит скрипты на
// волокнах), трижды загружает копию LeoniX Multiplayer.dll, гоняет кадры, просит остановиться и выгружает её.
// Без игры getGameVersion() = 0: модули недоступны, но запуск, меню, остановка и выгрузка проходят по-настоящему.
#define VICEHOOK_BUILDING
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "sdk.h"

namespace {
struct Script {
    HMODULE module;
    void (*main)();
    LPVOID fiber = nullptr;
    bool dead = false;
};
std::vector<Script*> scripts;
std::vector<KeyboardHandler> keyboard;
Script* current = nullptr;
LPVOID tick_fiber = nullptr;
uint64_t results[32];
int failures = 0, checks = 0;

void check(bool ok, const char* what)
{
    ++checks;
    if (!ok) ++failures;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
}

void WINAPI entry(void* data)
{
    static_cast<Script*>(data)->main();
    static_cast<Script*>(data)->dead = true;
    for (;;) SwitchToFiber(tick_fiber);
}

void frame()
{
    for (size_t i = 0; i < scripts.size(); ++i) {
        Script* s = scripts[i];
        if (s->dead) continue;
        if (!s->fiber) s->fiber = CreateFiber(1 << 20, entry, s);
        current = s;
        SwitchToFiber(s->fiber);
        current = nullptr;
    }
}

void purge()
{
    for (auto it = scripts.begin(); it != scripts.end();) {
        if (!(*it)->dead) { ++it; continue; }
        if ((*it)->fiber) DeleteFiber((*it)->fiber);
        delete *it;
        it = scripts.erase(it);
    }
}

size_t live(HMODULE module)
{
    return static_cast<size_t>(std::count_if(scripts.begin(), scripts.end(), [&](Script* s) { return s->module == module && !s->dead; }));
}
}  // namespace

VH_API void scriptRegister(HMODULE module, void (*main)()) { scripts.push_back(new Script{module, main}); }
VH_API void scriptUnregister(HMODULE module)
{
    for (auto s : scripts) if (s->module == module) s->dead = true;
}
VH_API void scriptWait(DWORD) { if (current) SwitchToFiber(tick_fiber); }
VH_API void nativeInit(uint64_t) { std::fill(std::begin(results), std::end(results), 0ull); }
VH_API void nativePush64(uint64_t) {}
VH_API uint64_t* nativeCall() { return results; }
VH_API BOOL nativeExists(uint64_t) { return FALSE; }
VH_API void keyboardHandlerRegister(KeyboardHandler handler) { keyboard.push_back(handler); }
VH_API void keyboardHandlerUnregister(KeyboardHandler handler)
{
    keyboard.erase(std::remove(keyboard.begin(), keyboard.end(), handler), keyboard.end());
}
VH_API void blockGameInput(uint32_t) {}
VH_API BOOL getPadState(VhPad* out) { if (out) *out = {}; return FALSE; }
VH_API int getPadStyle() { return 1; }
VH_API void drawRect(float, float, float, float, uint32_t) {}
VH_API void drawLine(float, float, float, float, float, uint32_t) {}
VH_API void drawEllipse(float, float, float, float, float, uint32_t, BOOL) {}
VH_API void getOverlaySize(int* width, int* height) { if (width) *width = 1920; if (height) *height = 1080; }
VH_API void drawText(const char*, float, float, float, uint32_t, int) {}
VH_API void drawTextBold(const char*, float, float, float, uint32_t, int) {}
VH_API void drawTextGradient(const char*, float, float, float, const uint32_t*, int, float, int) {}
VH_API int createTexture(const char*) { return -1; }
VH_API int createTextureResource(HMODULE, int) { return -1; }
VH_API void drawImage(int, float, float, float, float, float) {}
VH_API void showNotification(const char*) {}
VH_API BOOL spawnObject(uint64_t, Vector3, Object*) { return FALSE; }
VH_API BOOL spawnVehicle(uint64_t, Vector3, float, Vehicle*) { return FALSE; }
VH_API BOOL spawnPed(uint64_t, Vector3, float, Ped*) { return FALSE; }
VH_API BOOL giveInventoryItem(Ped, uint32_t, uint64_t) { return FALSE; }
VH_API uint32_t getGameVersion() { return 0; }
VH_API uint32_t getHookVersion() { return 0x000302; }
VH_API void logLine(const char*) {}
VH_API void* getGameBase() { return nullptr; }

int wmain()
{
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    dir.resize(dir.find_last_of(L"\\/"));
    const std::wstring source = dir + L"\\LeoniX Multiplayer.dll";
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring data = std::wstring(temp) + L"leonix-hot-test";
    CreateDirectoryW(data.c_str(), nullptr);
    SetEnvironmentVariableW(L"THEVILD_TEST_DATA", data.c_str());
    {
        // Счётчик онлайн запускает свой поток: направляем его на закрытый локальный порт, чтобы тест не ходил
        // в сеть, но проверил, что поток останавливается перед выгрузкой.
        const std::wstring coop = data + L"\\coop.ini";
        if (FILE* file = _wfopen(coop.c_str(), L"wb")) {
            std::fputs("server=127.0.0.1:9\n", file);
            std::fclose(file);
        }
    }

    tick_fiber = ConvertThreadToFiber(nullptr);
    HMODULE self = GetModuleHandleW(nullptr);
    for (int round = 1; round <= 3; ++round) {
        std::printf("-- round %d\n", round);
        const std::wstring copy = data + L"\\LeoniX." + std::to_wstring(round) + L".dll";
        check(CopyFileW(source.c_str(), copy.c_str(), FALSE) != 0, "the build is copied");
        HMODULE module = LoadLibraryExW(copy.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        check(module != nullptr, "the copy loads");
        if (!module) break;
        auto attach = reinterpret_cast<int (*)(HMODULE, HMODULE)>(GetProcAddress(module, "leonixHotAttach"));
        auto stop = reinterpret_cast<void (*)()>(GetProcAddress(module, "leonixHotStop"));
        auto stopped = reinterpret_cast<int (*)()>(GetProcAddress(module, "leonixHotStopped"));
        check(attach && stop && stopped, "the hot exports are there");
        if (!attach || !stop || !stopped) break;
        check(attach(self, module) == 1, "the module binds to the runtime and registers");
        frame();
        check(live(module) == 2, "both scripts run");
        check(keyboard.size() == 1, "its keyboard handler is registered");
        for (int i = 0; i < 120; ++i) {
            if (i == 10) for (auto h : keyboard) { h(VK_F4, 1, 0, FALSE, FALSE, FALSE, FALSE); h(VK_F4, 1, 0, FALSE, FALSE, TRUE, TRUE); }
            frame();
        }
        check(stopped() == 0, "not stopped before asked");
        stop();
        int frames = 0;
        while (!stopped() && frames < 600) { frame(); ++frames; }
        check(stopped() != 0, "stops within 600 frames when asked");
        check(keyboard.empty(), "its keyboard handler is gone");
        frame();  // a stopped module only waits
        scriptUnregister(module);
        purge();
        check(scripts.empty(), "its fibers are removed");
        check(FreeLibrary(module) != 0, "the copy unloads");
        check(GetModuleHandleW(copy.c_str()) == nullptr, "nothing keeps the copy loaded");
        check(DeleteFileW(copy.c_str()) != 0, "the copy can be deleted");
    }
    std::printf("RESULT %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
