// project: TheVild
// Горячий модуль (LeoniX.hot.dll): функции среды здесь — переходники к xinput1_4.dll, найденные по имени.
// Импорт по имени DLL ненадёжен: в процессе загружены и прокси xinput1_4.dll, и системная с тем же именем.
#include "suite.h"

#define TV_RUNTIME_FUNCTIONS(X)                                                                                  \
    X(void, scriptRegister, (HMODULE module, void (*main)()), (module, main))                                    \
    X(void, scriptUnregister, (HMODULE module), (module))                                                        \
    X(void, scriptWait, (DWORD ms), (ms))                                                                        \
    X(void, nativeInit, (uint64_t id), (id))                                                                     \
    X(void, nativePush64, (uint64_t cell), (cell))                                                               \
    X(uint64_t*, nativeCall, (), ())                                                                             \
    X(BOOL, nativeExists, (uint64_t id), (id))                                                                   \
    X(void, keyboardHandlerRegister, (KeyboardHandler handler), (handler))                                       \
    X(void, keyboardHandlerUnregister, (KeyboardHandler handler), (handler))                                     \
    X(void, blockGameInput, (uint32_t what), (what))                                                             \
    X(BOOL, getPadState, (VhPad* out), (out))                                                                    \
    X(int, getPadStyle, (), ())                                                                                  \
    X(void, drawRect, (float x, float y, float w, float h, uint32_t rgba), (x, y, w, h, rgba))                  \
    X(void, drawLine, (float x, float y, float end_x, float end_y, float thickness, uint32_t rgba),              \
      (x, y, end_x, end_y, thickness, rgba))                                                                     \
    X(void, drawEllipse, (float x, float y, float w, float h, float thickness, uint32_t rgba, BOOL fill),         \
      (x, y, w, h, thickness, rgba, fill))                                                                       \
    X(void, getOverlaySize, (int* width, int* height), (width, height))                                          \
    X(void, drawText, (const char* utf8, float x, float y, float size, uint32_t rgba, int align),                \
      (utf8, x, y, size, rgba, align))                                                                           \
    X(void, drawTextBold, (const char* utf8, float x, float y, float size, uint32_t rgba, int align),            \
      (utf8, x, y, size, rgba, align))                                                                           \
    X(int, createTexture, (const char* utf8Path), (utf8Path))                                                    \
    X(int, createTextureResource, (HMODULE module, int resource), (module, resource))                           \
    X(void, drawImage, (int texture, float x, float y, float w, float h, float opacity), (texture, x, y, w, h, opacity)) \
    X(void, showNotification, (const char* utf8), (utf8))                                                        \
    X(BOOL, spawnObject, (uint64_t modelKey, Vector3 pos, Object* out), (modelKey, pos, out))                    \
    X(BOOL, spawnVehicle, (uint64_t modelKey, Vector3 pos, float heading, Vehicle* out), (modelKey, pos, heading, out)) \
    X(BOOL, spawnPed, (uint64_t modelKey, Vector3 pos, float heading, Ped* out), (modelKey, pos, heading, out))  \
    X(BOOL, giveInventoryItem, (Ped ped, uint32_t item, uint64_t landing), (ped, item, landing))                \
    X(uint32_t, getGameVersion, (), ())                                                                          \
    X(uint32_t, getHookVersion, (), ())                                                                          \
    X(void, logLine, (const char* utf8), (utf8))                                                                 \
    X(void*, getGameBase, (), ())

namespace {
#define TV_POINTER(ret, name, params, args) ret(*p_##name) params = nullptr;
TV_RUNTIME_FUNCTIONS(TV_POINTER)
#undef TV_POINTER
}  // namespace

#define TV_THUNK(ret, name, params, args) extern "C" ret name params { return p_##name args; }
TV_RUNTIME_FUNCTIONS(TV_THUNK)
#undef TV_THUNK

// Новее остальных: среда до горячей замены её не знает, тогда надпись рисуется первым цветом.
namespace {
void (*p_drawTextGradient)(const char*, float, float, float, const uint32_t*, int, float, int) = nullptr;
}
extern "C" void drawTextGradient(const char* utf8, float x, float y, float size, const uint32_t* colors, int count,
                                 float phase, int align)
{
    if (p_drawTextGradient) return p_drawTextGradient(utf8, x, y, size, colors, count, phase, align);
    drawText(utf8, x, y, size, colors && count > 0 ? colors[0] : 0xFFFFFFFF, align);
}

namespace tv {
// Привязывает переходники к среде, которая загрузила модуль. false — если чего-то не хватает: тогда модуль не стартует.
bool hot_bind(HMODULE runtime)
{
    const char* missing = nullptr;
#define TV_BIND(ret, name, params, args)                                                              \
    p_##name = reinterpret_cast<decltype(p_##name)>(reinterpret_cast<void*>(GetProcAddress(runtime, #name))); \
    if (!p_##name && !missing) missing = #name;
    TV_RUNTIME_FUNCTIONS(TV_BIND)
#undef TV_BIND
    p_drawTextGradient = reinterpret_cast<decltype(p_drawTextGradient)>(
        reinterpret_cast<void*>(GetProcAddress(runtime, "drawTextGradient")));
    if (missing) {
        if (p_logLine) p_logLine((std::string("[LeoniX] hot: the runtime has no ") + missing).c_str());
        return false;
    }
    return true;
}
}  // namespace tv
