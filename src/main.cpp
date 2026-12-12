// project: TheVild
#include "suite.h"
#include <chrono>

static HMODULE instance;
static HANDLE singleton;
static bool registered;

#if defined(THEVILD_HOT)
#include <atomic>
// Горячая замена: среда просит остановиться, модуль сам всё сбрасывает на своём скрипте (natives работают
// только там) и отвечает «готов», после чего среда снимает его скрипты и выгружает DLL.
static std::atomic<bool> stop_requested{false}, stopped{false};
#endif

static void script_main()
{
    tv::init(instance);
    for (;;) {
#if defined(THEVILD_HOT)
        if (stop_requested && !stopped) {
            tv::shutdown();
            keyboardHandlerUnregister(tv::keyboard);
            stopped = true;
        }
        if (stopped) { WAIT(0); continue; }
#endif
        // Точные часы: GetTickCount64 шагает по 15,6 мс, а на 35 м/с это полметра ошибки в каждом кадре.
        tv::frame(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
        WAIT(0);
    }
}

#if defined(THEVILD_STANDALONE)
void thevildRegister(HMODULE module)
{
    instance = module;
    tv::pause_install();
    scriptRegister(module, script_main);
    scriptRegister(module, tv::worker);
    keyboardHandlerRegister(tv::keyboard);
}
#if defined(THEVILD_HOT)
extern "C" __declspec(dllexport) int leonixHotAttach(HMODULE runtime, HMODULE self)
{
    if (!tv::hot_bind(runtime)) return 0;
    thevildRegister(self);
    return 1;
}
extern "C" __declspec(dllexport) void leonixHotStop() { stop_requested = true; }
extern "C" __declspec(dllexport) int leonixHotStopped() { return stopped ? 1 : 0; }
#endif
#else
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        instance = module;
        DisableThreadLibraryCalls(module);
        wchar_t name[96];
        swprintf_s(name, L"Local\\TheVildCNF_%lu", GetCurrentProcessId());
        singleton = CreateMutexW(nullptr, FALSE, name);
        if (!singleton || GetLastError() == ERROR_ALREADY_EXISTS) return TRUE;
        scriptRegister(module, script_main);
        scriptRegister(module, tv::worker);
        keyboardHandlerRegister(tv::keyboard);
        registered = true;
    } else if (reason == DLL_PROCESS_DETACH) {
        // native calls are valid only on the script fiber, never under the loader lock.
        if (registered) {
            tv::input_stop();
            keyboardHandlerUnregister(tv::keyboard);
            scriptUnregister(module);
        }
        if (singleton) CloseHandle(singleton);
    }
    return TRUE;
}
#endif
