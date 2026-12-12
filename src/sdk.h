#pragma once
// ===== types.h =====
// ViceHook SDK: value types of the game's script VM.
//
// Every native argument and result is made of 8-byte cells. Entities are
// 16-byte script references and a Vector3 is x,y packed in one cell and z in
// the next, so both take two cells.
#include <cstdint>

typedef uint64_t Any;      // one raw cell
typedef uint32_t Hash;     // joaat-style 32-bit hash
typedef int BOOL;

#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

#pragma pack(push, 1)
// A script entity reference (ped, vehicle, object, ...). Opaque: compare it,
// store it, pass it back. All zero means "none".
struct Entity {
    uint64_t a = 0, b = 0;
    bool valid() const { return a != 0 || b != 0; }
    bool operator==(const Entity& o) const { return a == o.a && b == o.b; }
    bool operator!=(const Entity& o) const { return !(*this == o); }
};
typedef Entity Ped;
typedef Entity Vehicle;
typedef Entity Object;

struct Vector3 {
    float x = 0, y = 0, z = 0;
    float _w = 0;  // fourth lane of the VM's 16-byte vector; ignored
};
#pragma pack(pop)

static_assert(sizeof(Entity) == 16, "two cells");
static_assert(sizeof(Vector3) == 16, "two cells");

// ===== main.h =====
// ViceHook SDK: the functions ViceHook.dll exports to plugins (.asi).
//
// The shape follows Script Hook V's SDK on purpose: register a script, loop
// with WAIT, call natives by their 64-bit id. Link against ViceHook.lib.
#include <windows.h>
#include <cstdint>

#ifdef VICEHOOK_BUILDING
#define VH_API extern "C" __declspec(dllexport)
#elif defined(VICEHOOK_SHIM)
// LeoniX hot module: the functions are thunks in the module itself, bound to the running runtime.
#define VH_API extern "C"
#else
#define VH_API extern "C" __declspec(dllimport)
#endif

// ---- Scripts --------------------------------------------------------------
// A script's main function runs as a fiber on the game's script update
// thread. It must loop forever and call scriptWait() every iteration.
VH_API void scriptRegister(HMODULE module, void (*main)());
VH_API void scriptUnregister(HMODULE module);
// Gives the frame back to the game; resumes after at least `ms` milliseconds
// (0 = next frame). Only valid inside a script's main fiber.
VH_API void scriptWait(DWORD ms);
#define WAIT(ms) scriptWait(ms)

// ---- Natives --------------------------------------------------------------
// Natives are called by their 64-bit id (see natives.h). Only from a script
// fiber. nativeCall returns the result cells (up to 16).
VH_API void nativeInit(uint64_t id);
VH_API void nativePush64(uint64_t cell);
VH_API uint64_t* nativeCall();
// TRUE when the id was found in the running game.
VH_API BOOL nativeExists(uint64_t id);

// ---- Keyboard and pad -----------------------------------------------------
// Called on the script thread for each key transition while the game window
// has focus. Same signature as Script Hook V's KeyboardHandler. Pad buttons
// (see getPadState: XInput, and SDL 3 under larp) arrive here too, as VK_GAMEPAD_A ... VK_GAMEPAD_VIEW
// (winuser.h): A B X Y, the shoulders, the triggers, the d-pad, Menu and View.
// No keys reach plugins while ViceHook's console is open.
typedef void (*KeyboardHandler)(DWORD key, WORD repeats, BYTE scanCode, BOOL isExtended,
                                BOOL isWithAlt, BOOL wasDownBefore, BOOL isUpNow);
VH_API void keyboardHandlerRegister(KeyboardHandler handler);
VH_API void keyboardHandlerUnregister(KeyboardHandler handler);
// Keeps input from the game for this frame: call it every frame you need it
// (it lapses on its own). The game reads the keyboard through the layer, which
// is blocked for every key; for pads only the d-pad, A and B are blocked: Xbox
// pads read through XInput, and under larp every pad it reads through SDL 3.
#define VH_BLOCK_KEYBOARD 1
#define VH_BLOCK_PAD_NAV 2
#define VH_BLOCK_PAD_ALL 4
VH_API void blockGameInput(uint32_t what);
// Hides one key (virtual-key code) from the game for this tick, like blockGameInput does for the whole keyboard:
// ask every tick while it should stay hidden. Older runtimes lack it: resolve with GetProcAddress.
VH_API void blockGameKey(int vk);
// Every pad ViceHook reads, merged: XInput pads (Xbox pads, and anything
// DS4Windows or Steam shows as one) and, under a layer that reads controllers
// through SDL 3 (larp), the pads it sees, PlayStation pads included. Same layout
// as XINPUT_GAMEPAD: XINPUT_GAMEPAD_* button bits (A is cross, B circle), sticks
// -32768..32767 with up and right positive, triggers 0..255. Never blocked.
// FALSE, all zero, without a pad. From a script fiber. Newer than ViceHook
// 0.3.2: a plugin that should also run under older builds looks it up with
// GetProcAddress(GetModuleHandleW(L"ViceHook.dll"), "getPadState").
typedef struct VhPad {
    WORD buttons;
    BYTE leftTrigger, rightTrigger;
    SHORT thumbLX, thumbLY, thumbRX, thumbRY;
} VhPad;
VH_API BOOL getPadState(VhPad* out);
VH_API int getPadStyle(); // 1: Xbox; 2: PlayStation

// ---- Overlay drawing ------------------------------------------------------
// The game has no script drawing natives, so ViceHook draws a 2D overlay on top
// of the game window. Coordinates are 0..1 of the window, origin top left.
// Draw every frame you want it shown; the list is cleared each frame.
// rgba = 0xRRGGBBAA (alpha 0 = skip, anything else is drawn).
VH_API void drawRect(float x, float y, float w, float h, uint32_t rgba);
VH_API void drawLine(float x, float y, float end_x, float end_y, float thickness, uint32_t rgba);
VH_API void drawEllipse(float x, float y, float w, float h, float thickness, uint32_t rgba, BOOL fill);
VH_API void getOverlaySize(int* width, int* height);
// size: text height as a fraction of window height. align: 0 left, 1 centre, 2 right.
VH_API void drawText(const char* utf8, float x, float y, float size, uint32_t rgba, int align);
VH_API void drawTextBold(const char* utf8, float x, float y, float size, uint32_t rgba, int align);
// Text filled with a gradient of 1..8 colours (0xRRGGBBAA) repeating along it; phase 0..1 shifts the colours
// by that part of the text's width, so a phase that grows over time makes them flow. Newer than ViceHook 0.3.2.
VH_API void drawTextGradient(const char* utf8, float x, float y, float size, const uint32_t* colors, int count,
                             float phase, int align);
// A PNG, JPEG, BMP, GIF or TIFF file; a relative path is relative to ViceHook's
// folder. Returns a texture id for drawImage, or -1 when the file isn't there.
// Load once, draw every frame.
VH_API int createTexture(const char* utf8Path);
VH_API int createTextureResource(HMODULE module, int resource);
// h <= 0 keeps the image's aspect ratio. opacity 0..1.
VH_API void drawImage(int texture, float x, float y, float w, float h, float opacity);
// A message in the corner of the screen for a few seconds; up to five stack.
// Any thread.
VH_API void showNotification(const char* utf8);

// ---- Spawning -------------------------------------------------------------
// Creates an object, vehicle or ped and waits for it (a few frames): only from a script fiber, as it calls
// scriptWait. Model keys are the game's 64-bit keys (GET_ENTITY_MODEL in the console shows one), not 32-bit
// hashes. FALSE when the game refused it or this game build is unknown; ViceHook.log says why.
VH_API BOOL spawnObject(uint64_t modelKey, Vector3 pos, Object* out);
VH_API BOOL spawnVehicle(uint64_t modelKey, Vector3 pos, float heading, Vehicle* out);
VH_API BOOL spawnPed(uint64_t modelKey, Vector3 pos, float heading, Ped* out);
VH_API BOOL giveInventoryItem(Ped ped, uint32_t item, uint64_t landing);

// ---- Misc -----------------------------------------------------------------
// The game executable's PE timestamp (1794606036 = Xbox Series 1.0.2.1).
VH_API uint32_t getGameVersion();
// ViceHook's own version, 0xMMmmpp.
VH_API uint32_t getHookVersion();
// Writes a line to ViceHook.log.
VH_API void logLine(const char* utf8);
// Address of the mapped game image (for advanced plugins).
VH_API void* getGameBase();

// ===== nativecaller.h =====
// ViceHook SDK: typed native invocation on top of nativeInit/Push/Call.
#include <cstring>
#include <type_traits>

namespace vh {

template <typename T>
inline void push(const T& v) {
    static_assert(sizeof(T) <= 16, "an argument is one or two cells");
    if constexpr (std::is_same_v<T, bool>) {
        nativePush64(v ? 1 : 0);
    } else if constexpr (sizeof(T) <= 8) {
        uint64_t c = 0;
        std::memcpy(&c, &v, sizeof(T));
        nativePush64(c);
    } else {
        uint64_t c[2] = {0, 0};
        std::memcpy(c, &v, sizeof(T));
        nativePush64(c[0]);
        nativePush64(c[1]);
    }
}

template <typename R, typename... A>
inline R invoke(uint64_t id, A... args) {
    nativeInit(id);
    (push(args), ...);
    uint64_t* ret = nativeCall();
    if constexpr (!std::is_void_v<R>) {
        R out{};
        if constexpr (std::is_same_v<R, bool>) {
            out = (ret[0] & 0xFF) != 0;
        } else {
            std::memcpy(&out, ret, sizeof(R));
        }
        return out;
    }
}

}  // namespace vh

// ===== natives.h =====
// Generated by tools/gen_natives.py, then cut down to the natives LeoniX calls.
// The full list (6829 natives) is in git history: git show 8da7cfb:sdk/vicehook/inc/natives.h
//
// NativeDB from ScriptHook VI (https://github.com/modpapi/scripthook-vi),
// licensed under CC BY 4.0 (https://creativecommons.org/licenses/by/4.0/).
// Changed: turned into C++ wrappers for ViceHook; ids are the handlers' own 64-bit ids.
//
// confidence per native: verified-* = checked in game; corroborated / inferred-* = name
// from code layout; guide = third-party name, unchecked; unnamed = _0x<id>.
// Build: game_scarlett_master.exe 1.0.2.1 (PE timestamp 1794606036).

namespace AUDIO {
	// corroborated
	static inline void CANCEL_ALL_POLICE_REPORTS() { vh::invoke<void>(0x898F4E904B06F050ull); }
}

namespace CAM {
	// corroborated
	static inline int CREATE_CAMERA(Hash p0, BOOL p1) { return vh::invoke<int>(0x15B993B9A8320786ull, p0, p1); }
	// corroborated
	static inline void DESTROY_CAM(int p0, BOOL p1) { vh::invoke<void>(0x2802AEBAB1981F49ull, p0, p1); }
	// corroborated
	static inline Vector3 GET_GAMEPLAY_CAM_COORD() { return vh::invoke<Vector3>(0xF467A691A6ACDFDFull); }
	// corroborated
	static inline float GET_GAMEPLAY_CAM_FOV() { return vh::invoke<float>(0x311391AF095691A5ull); }
	// corroborated
	static inline Vector3 GET_GAMEPLAY_CAM_ROT(int p0) { return vh::invoke<Vector3>(0xA7D6A859FDAD2D4Aull, p0); }
	// corroborated
	static inline BOOL IS_AIM_CAM_ACTIVE() { return vh::invoke<BOOL>(0x46F61F889670BA90ull); }
	// corroborated
	static inline BOOL IS_GAMEPLAY_CAM_RENDERING() { return vh::invoke<BOOL>(0xB7CB1BED799F158Eull); }
	// corroborated
	static inline BOOL IS_SCREEN_FADED_IN() { return vh::invoke<BOOL>(0x0430B50DC8065BD9ull); }
	// corroborated
	static inline BOOL IS_SCREEN_FADED_OUT() { return vh::invoke<BOOL>(0x20D007B80AB8D37Full); }
	// corroborated
	static inline BOOL IS_SCREEN_FADING_IN() { return vh::invoke<BOOL>(0x005D10DBF313339Cull); }
	// corroborated
	static inline BOOL IS_SCREEN_FADING_OUT() { return vh::invoke<BOOL>(0x184772FFFD0C6410ull); }
	// corroborated
	static inline void RENDER_SCRIPT_CAMS(BOOL p0, BOOL p1, int p2, BOOL p3, BOOL p4, int p5) { vh::invoke<void>(0x1B6BD1B0CCD7EE98ull, p0, p1, p2, p3, p4, p5); }
	// corroborated
	static inline void SET_CAM_ACTIVE(int p0, BOOL p1) { vh::invoke<void>(0x9EC7FF3778D6A435ull, p0, p1); }
	// corroborated
	static inline void SET_CAM_COORD(int p0, Vector3 p1, BOOL p2) { vh::invoke<void>(0x611B6219061182BEull, p0, p1, p2); }
	// corroborated
	static inline void SET_CAM_FOV(int p0, float p1) { vh::invoke<void>(0x77262BD6D89991A6ull, p0, p1); }
	// corroborated
	static inline void SET_CAM_ROT(int p0, Vector3 p1, int p2, BOOL p3) { vh::invoke<void>(0xF52878E69C20597Eull, p0, p1, p2, p3); }
}

namespace CLOCK {
	// verified-high
	static inline int GET_CLOCK_HOURS() { return vh::invoke<int>(0x3D4E6E6637D30DF7ull); }
	// verified-high
	static inline int GET_CLOCK_MINUTES() { return vh::invoke<int>(0x47DC2440B1E9DDCEull); }
	// verified-high
	static inline int GET_CLOCK_SECONDS() { return vh::invoke<int>(0x9D4A0F7F49EFE541ull); }
	// verified-high
	static inline void SET_CLOCK_TIME(int p0, int p1, int p2, BOOL p3) { vh::invoke<void>(0x04D21127C5AD3A60ull, p0, p1, p2, p3); }
}

namespace DLC {
	// corroborated
	static inline BOOL GET_IS_LOADING_SCREEN_ACTIVE() { return vh::invoke<BOOL>(0x6F9A64F38E2B40A7ull); }
}

namespace ENTITY {
	// corroborated
	static inline void CLEAR_ENTITY_LAST_DAMAGE_ENTITY(Entity p0) { vh::invoke<void>(0xB23102F044E65382ull, p0); }
	// corroborated
	static inline void DELETE_ENTITY(Any p0) { vh::invoke<void>(0x42E65B68B32C7387ull, p0); }
	// corroborated
	static inline BOOL DOES_ENTITY_EXIST(Entity p0) { return vh::invoke<BOOL>(0xD1F0E9882BD42914ull, p0); }
	// corroborated
	static inline void FREEZE_ENTITY_POSITION(Entity p0, BOOL p1) { vh::invoke<void>(0x294E68AB82610485ull, p0, p1); }
	// corroborated
	static inline BOOL GET_ENTITY_COLLISION_DISABLED(Entity p0) { return vh::invoke<BOOL>(0xF0BA562555D0522Cull, p0); }
	// verified-medium
	static inline Vector3 GET_ENTITY_COORDS(Entity p0, BOOL p1) { return vh::invoke<Vector3>(0x6C660BB25792A0F9ull, p0, p1); }
	// corroborated
	static inline Vector3 GET_ENTITY_FORWARD_VECTOR(Entity p0) { return vh::invoke<Vector3>(0xA44F6468DBED263Full, p0); }
	// corroborated
	static inline float GET_ENTITY_HEADING(Entity p0) { return vh::invoke<float>(0x91D0AAF83DCF226Aull, p0); }
	// verified-high
	static inline int GET_ENTITY_HEALTH(Entity p0) { return vh::invoke<int>(0x158C3F087DC97878ull, p0); }
	// verified-high
	static inline int GET_ENTITY_MAX_HEALTH(Entity p0, BOOL p1) { return vh::invoke<int>(0x92E8F3C3EA28A89Full, p0, p1); }
	// corroborated
	static inline Hash GET_ENTITY_MODEL(Entity p0) { return vh::invoke<Hash>(0x6DEF2C9A2589560Cull, p0); }
	// corroborated
	static inline Hash GET_ENTITY_POPULATION_TYPE(Entity p0) { return vh::invoke<Hash>(0x492847A4521D779Dull, p0); }
	// verified-medium
	static inline Vector3 GET_ENTITY_ROTATION(Entity p0, int p1) { return vh::invoke<Vector3>(0x3CD34B701F635079ull, p0, p1); }
	// corroborated
	static inline float GET_ENTITY_SPEED(Entity p0) { return vh::invoke<float>(0x5ACC207E04945AEFull, p0); }
	// corroborated
	static inline BOOL HAS_COLLISION_LOADED_AROUND_ENTITY(Entity p0) { return vh::invoke<BOOL>(0xAD4630A3414E9FF6ull, p0); }
	// corroborated
	static inline BOOL HAS_ENTITY_BEEN_DAMAGED_BY_ANY_PED(Entity p0) { return vh::invoke<BOOL>(0xD2AD278166CB163Bull, p0); }
	// corroborated
	static inline BOOL HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(Entity p0, Entity p1, BOOL p2, BOOL p3) { return vh::invoke<BOOL>(0xEEBC537984918413ull, p0, p1, p2, p3); }
	// corroborated
	static inline BOOL IS_ENTITY_ATTACHED(Entity p0) { return vh::invoke<BOOL>(0x40A63F48119529C5ull, p0); }
	// corroborated
	static inline BOOL IS_ENTITY_A_MISSION_ENTITY(Entity p0) { return vh::invoke<BOOL>(0xB24B442EEC7E6F09ull, p0); }
	// corroborated
	static inline BOOL IS_ENTITY_DEAD(Entity p0) { return vh::invoke<BOOL>(0x18AFB44582A4E077ull, p0); }
	// corroborated
	static inline BOOL IS_ENTITY_IN_AIR(Entity p0) { return vh::invoke<BOOL>(0xB68DFF497791C813ull, p0); }
	// corroborated
	static inline BOOL IS_ENTITY_VISIBLE(Entity p0) { return vh::invoke<BOOL>(0x805BFB3500369134ull, p0); }
	// corroborated
	static inline void SET_ENTITY_ALPHA(Entity p0, int p1, BOOL p2) { vh::invoke<void>(0xE2618458F20896D4ull, p0, p1, p2); }
	// inferred-medium
	static inline void SET_ENTITY_ANGULAR_VELOCITY(Entity p0, Vector3 p1) { vh::invoke<void>(0x6C024422F1CAC1EAull, p0, p1); }
	// corroborated
	static inline void SET_ENTITY_AS_MISSION_ENTITY(Entity p0, BOOL p1, BOOL p2) { vh::invoke<void>(0xF7D1A79123E63D77ull, p0, p1, p2); }
	// corroborated
	static inline void SET_ENTITY_COLLISION(Entity p0, BOOL p1, BOOL p2, BOOL p3) { vh::invoke<void>(0xF6BAC47309907DF6ull, p0, p1, p2, p3); }
	// verified-medium
	static inline void SET_ENTITY_COORDS(Entity p0, Vector3 p1, BOOL p2, BOOL p3, BOOL p4, BOOL p5, float p6) { vh::invoke<void>(0xF9F5FD94F97BC258ull, p0, p1, p2, p3, p4, p5, p6); }
	// corroborated
	static inline void SET_ENTITY_COORDS_NO_OFFSET(Entity p0, Vector3 p1, BOOL p2, BOOL p3, BOOL p4, float p5) { vh::invoke<void>(0x53E25C7ADC65CCAEull, p0, p1, p2, p3, p4, p5); }
	// corroborated
	static inline void SET_ENTITY_HEADING(Entity p0, float p1) { vh::invoke<void>(0xBA3B9AE430D463F9ull, p0, p1); }
	// verified-medium
	static inline void SET_ENTITY_HEALTH(Entity p0, int p1, Entity p2, BOOL p3, BOOL p4) { vh::invoke<void>(0x742054EA53D89812ull, p0, p1, p2, p3, p4); }
	// verified-medium
	static inline void SET_ENTITY_INVINCIBLE(Entity p0, BOOL p1) { vh::invoke<void>(0x3BD903475A3C78C9ull, p0, p1); }
	// corroborated
	static inline void SET_ENTITY_MAX_HEALTH(Entity p0, int p1) { vh::invoke<void>(0x7A68274AE9918309ull, p0, p1); }
	// corroborated
	static inline void SET_ENTITY_NO_COLLISION_ENTITY(Entity p0, Entity p1, BOOL p2) { vh::invoke<void>(0x7DDC3C721FC840F9ull, p0, p1, p2); }
	// corroborated
	static inline void SET_ENTITY_ROTATION(Entity p0, Vector3 p1, int p2, BOOL p3) { vh::invoke<void>(0x0121BBE16337CEB2ull, p0, p1, p2, p3); }
	// corroborated
	static inline void SET_ENTITY_VELOCITY(Entity p0, Vector3 p1) { vh::invoke<void>(0x91692E90E3664484ull, p0, p1); }
	// corroborated
	static inline void SET_ENTITY_VISIBLE(Entity p0, BOOL p1) { vh::invoke<void>(0x37B27ED0E86B4B03ull, p0, p1); }
	// guide
	static inline BOOL _IS_ENTITY_FROZEN(Entity p0) { return vh::invoke<BOOL>(0xA848BFF0F7C2B682ull, p0); }
}

namespace GRAPHICS {
	// corroborated
	static inline BOOL GET_SCREEN_COORD_FROM_WORLD_COORD(Vector3 p0, Any p1, Any p2) { return vh::invoke<BOOL>(0x3374F13934AF2850ull, p0, p1, p2); }
}

namespace HUD {
	// corroborated
	static inline BOOL DOES_BLIP_EXIST(int p0) { return vh::invoke<BOOL>(0xBF7F4C4E327D05E8ull, p0); }
	// corroborated
	static inline void REMOVE_BLIP(Any p0) { vh::invoke<void>(0xB8555AB50D3C3625ull, p0); }
	// corroborated
	static inline BOOL SET_BLIP_COORDS(int p0, Vector3 p1) { return vh::invoke<BOOL>(0x1DC2B631B0098B0Aull, p0, p1); }
	// corroborated
	static inline BOOL SET_BLIP_SCALE(int p0, float p1) { return vh::invoke<BOOL>(0x84D05DA82C78BBE9ull, p0, p1); }
	// corroborated
	static inline void SET_BLIP_SPRITE(int p0, Hash p1, BOOL p2) { vh::invoke<void>(0xF812ADA38B08B2CDull, p0, p1, p2); }
}

namespace INTERIOR {
	// corroborated
	static inline int GET_INTERIOR_FROM_ENTITY(Entity p0) { return vh::invoke<int>(0xA89B909E4BE89767ull, p0); }
}

namespace MAP {
	// corroborated
	static inline BOOL IS_WAYPOINT_ACTIVE() { return vh::invoke<BOOL>(0x3954A11BDFD4E440ull); }
	// corroborated
	static inline void SET_WAYPOINT_OFF() { vh::invoke<void>(0xFDF2CBC60573BE17ull); }
	// corroborated
	static inline Vector3 _GET_WAYPOINT_COORDS() { return vh::invoke<Vector3>(0x3C0878C4D64CF2F8ull); }
	// corroborated
	static inline BOOL BLIP_ADD_MODIFIER(int p0, Hash p1) { return vh::invoke<BOOL>(0x40E921D099D2C9B5ull, p0, p1); }
	// corroborated
	static inline int BLIP_ADD_FOR_COORDS(Hash p0, Vector3 p1) { return vh::invoke<int>(0x09692FFDAAB262ACull, p0, p1); }
}

namespace MISC {
	// corroborated
	static inline void CLEAR_AREA(Vector3 p0, float p1, int p2) { vh::invoke<void>(0x15882A4EC477D569ull, p0, p1, p2); }
	// corroborated
	static inline void GET_CURR_WEATHER_STATE(Any p0, Any p1, Any p2) { vh::invoke<void>(0xCBD0EB0DF539864Dull, p0, p1, p2); }
	// corroborated
	static inline int GET_FRAME_COUNT() { return vh::invoke<int>(0x030EFF3E882056A7ull); }
	// corroborated
	static inline BOOL GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD(Vector3 p0, Any p1, Any p2) { return vh::invoke<BOOL>(0x9CE61954D5D63565ull, p0, p1, p2); }
	// corroborated
	static inline void SET_CURR_WEATHER_STATE(Hash p0, Hash p1, float p2, BOOL p3) { vh::invoke<void>(0x5E2192A205C1C357ull, p0, p1, p2, p3); }
	// corroborated
	static inline void SHOOT_SINGLE_BULLET_BETWEEN_COORDS_IGNORE_ENTITY(Vector3 p0, Vector3 p1, int p2, BOOL p3, Hash p4, Entity p5, BOOL p6, float p7, BOOL p8, Entity p9, Entity p10) { vh::invoke<void>(0xF485D0741C588BD1ull, p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10); }
}

namespace PED {
	// corroborated
	static inline BOOL GET_CLOSEST_PED(Vector3 p0, float p1, BOOL p2, BOOL p3, Any p4, BOOL p5, BOOL p6, BOOL p7, BOOL p8) { return vh::invoke<BOOL>(0x58807E9B3CC54789ull, p0, p1, p2, p3, p4, p5, p6, p7, p8); }
	// corroborated
	static inline Hash GET_PED_CAUSE_OF_DEATH(Entity p0) { return vh::invoke<Hash>(0x4D2D23A6E9001BD5ull, p0); }
	// corroborated
	static inline Hash GET_PED_RELATIONSHIP_GROUP_HASH(Entity p0) { return vh::invoke<Hash>(0x9D26A0FB82422FB7ull, p0); }
	// corroborated
	static inline Entity GET_PED_SOURCE_OF_DEATH(Entity p0) { return vh::invoke<Entity>(0x147B8D736C3749B2ull, p0); }
	// corroborated
	static inline Hash GET_RELATIONSHIP_BETWEEN_PEDS(Entity p0, Entity p1) { return vh::invoke<Hash>(0xF1508EDE145A52C5ull, p0, p1); }
	// corroborated
	static inline Entity GET_VEHICLE_PED_IS_USING(Entity p0, BOOL p1) { return vh::invoke<Entity>(0xE5D157829F6B52FEull, p0, p1); }
	// corroborated
	static inline int IS_PED_AIMING_FROM_COVER(Entity p0) { return vh::invoke<int>(0x95CCFF1AC6674ED8ull, p0); }
	// corroborated
	static inline BOOL IS_PED_A_PLAYER(Entity p0) { return vh::invoke<BOOL>(0x73934974EDACB3CBull, p0); }
	// corroborated
	static inline BOOL IS_PED_DEAD_OR_DYING(Entity p0, BOOL p1) { return vh::invoke<BOOL>(0x7736AFC7CCE82124ull, p0, p1); }
	// inferred-medium
	static inline BOOL IS_PED_DUCKING(Entity p0) { return vh::invoke<BOOL>(0x4A3A181499F79EF6ull, p0); }
	// corroborated
	static inline int IS_PED_GOING_INTO_COVER(Entity p0) { return vh::invoke<int>(0xC81A652A609A243Aull, p0); }
	// corroborated
	static inline BOOL IS_PED_IN_ANY_VEHICLE(Entity p0, BOOL p1, BOOL p2, BOOL p3) { return vh::invoke<BOOL>(0xE2DA35F466854298ull, p0, p1, p2, p3); }
	// corroborated
	static inline BOOL IS_PED_IN_VEHICLE(Entity p0, Entity p1, BOOL p2, BOOL p3, BOOL p4) { return vh::invoke<BOOL>(0xD86446245C11B5F8ull, p0, p1, p2, p3, p4); }
	// corroborated
	static inline BOOL IS_PED_RAGDOLL(Entity p0) { return vh::invoke<BOOL>(0xA7E3A4AAB81B1688ull, p0); }
	// corroborated
	static inline BOOL IS_PED_RELOADING(Entity p0) { return vh::invoke<BOOL>(0x739BA6AEDB4EFF39ull, p0); }
	// corroborated
	static inline BOOL IS_PED_SHOOTING(Entity p0) { return vh::invoke<BOOL>(0x32F80E5ECB9E97D7ull, p0); }
	// corroborated
	static inline void SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(Entity p0, BOOL p1) { vh::invoke<void>(0x9268240B607556B2ull, p0, p1); }
	// corroborated
	static inline void SET_CREATE_RANDOM_COPS(BOOL p0) { vh::invoke<void>(0xFDB2AC92EFD1974Dull, p0); }
	// corroborated
	static inline void SET_DRIVER_ABILITY(Entity p0, float p1) { vh::invoke<void>(0xFBD03A3C4E6A0057ull, p0, p1); }
	// inferred-medium
	static inline void SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(float p0) { vh::invoke<void>(0x20E10293D13ADD21ull, p0); }
	// corroborated
	static inline void SET_PED_INTO_VEHICLE(Entity p0, Entity p1, int p2) { vh::invoke<void>(0x61E3F9C208A4F29Dull, p0, p1, p2); }
	// corroborated
	static inline void SET_PED_MOVE_RATE_OVERRIDE(Entity p0, float p1) { vh::invoke<void>(0x5AF5C62EF7A407F0ull, p0, p1); }
	// corroborated
	static inline void SET_PED_RELATIONSHIP_GROUP_HASH(Entity p0, Hash p1) { vh::invoke<void>(0x7D62226D37F58B53ull, p0, p1); }
	// corroborated
	static inline void SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(float p0) { vh::invoke<void>(0x5E3FC76785AA9EBCull, p0); }
	// guide
	static inline void _SET_AMBIENT_PED_DENSITY_MULTIPLIER_THIS_FRAME(float p0) { vh::invoke<void>(0x1DF591DA54F2AAC0ull, p0); }
}

namespace PERSCHAR {
	// verified-descriptive
	static inline int VI_GET_PERSCHAR_CHARACTER_HASH(Entity p0) { return vh::invoke<int>(0xE14D40F7F7B2B95Dull, p0); }
	// guide
	static inline Entity _GET_PERSCHAR_INDEX_FROM_PED_INDEX(Entity p0) { return vh::invoke<Entity>(0xC2AFEF69CD5E1C47ull, p0); }
	// guide
	static inline Entity _GET_PERSCHAR_PED_INDEX(Entity p0) { return vh::invoke<Entity>(0x9351E011CE38F58Eull, p0); }
	// guide
	static inline BOOL _IS_PERSISTENT_CHARACTER_VALID(Entity p0) { return vh::invoke<BOOL>(0x6ECCAA0C7FF20C03ull, p0); }
}

namespace PLAYER {
	// corroborated
	static inline int GET_MAX_WANTED_LEVEL() { return vh::invoke<int>(0x1D4867B52FB3052Eull); }
	// corroborated
	static inline int GET_PLAYER_INDEX() { return vh::invoke<int>(0x26A8372BB81C7A4Full); }
	// verified-medium
	static inline int GET_PLAYER_WANTED_LEVEL(Entity p0) { return vh::invoke<int>(0xF6740262543ACD06ull, p0); }
	// corroborated
	static inline BOOL IS_PLAYER_FREE_AIMING_AT_ENTITY(int p0, Entity p1) { return vh::invoke<BOOL>(0x978EC2DA73983EE3ull, p0, p1); }
	// corroborated
	static inline BOOL IS_PLAYER_PLAYING(int p0) { return vh::invoke<BOOL>(0x93551A734004CA67ull, p0); }
	// verified-medium
	static inline Entity PLAYER_PED_ID() { return vh::invoke<Entity>(0x6471F11FF69D8A77ull); }
	// verified-high
	static inline void SET_MAX_WANTED_LEVEL(int p0) { vh::invoke<void>(0x11DC91E6D75B42D3ull, p0); }
	// inferred-high
	static inline void SET_POLICE_IGNORE_PLAYER(Entity p0, BOOL p1) { vh::invoke<void>(0x3CDC5451252F7504ull, p0, p1); }
	// inferred-medium
	static inline void VI_RAISE_PLAYER_WANTED_LEVEL(Entity p0, int p1) { vh::invoke<void>(0x88C97E5E37D82C5Full, p0, p1); }
	// guide
	static inline void _SET_DISABLE_PLAYER_WANTED_LEVEL(Entity p0, BOOL p1) { vh::invoke<void>(0xC6E004E4798B2EC7ull, p0, p1); }
}

namespace POPULATION {
	// corroborated
	static inline void ENABLE_AMBIENT_ROAD_POPULATION() { vh::invoke<void>(0x1ADD715E436F420Bull); }
}

namespace STREAMING {
	// guide-order-conflict
	static inline BOOL IS_LOAD_SCENE_ACTIVE() { return vh::invoke<BOOL>(0x3888A0D530BA20AFull); }
	// corroborated
	static inline BOOL IS_PLAYER_SWITCH_IN_PROGRESS() { return vh::invoke<BOOL>(0xAD6886E212DF34E0ull); }
	// corroborated
	static inline void REQUEST_COLLISION_AT_COORD(Vector3 p0) { vh::invoke<void>(0x9D5FCC36F5C8DF0Eull, p0); }
}

namespace TASK {
	// corroborated
	static inline void CLEAR_PED_TASKS(Entity p0, BOOL p1, BOOL p2) { vh::invoke<void>(0xE9500D321E10C3EDull, p0, p1, p2); }
	// corroborated
	static inline void CLEAR_PED_TASKS_IMMEDIATELY(Entity p0, BOOL p1, BOOL p2) { vh::invoke<void>(0x834CDF67555CB075ull, p0, p1, p2); }
	// corroborated
	static inline BOOL IS_PED_RUNNING(Entity p0) { return vh::invoke<BOOL>(0xE890D75D3AD79003ull, p0); }
	// corroborated
	static inline BOOL IS_PED_SPRINTING(Entity p0) { return vh::invoke<BOOL>(0xD3F03E97A81BA832ull, p0); }
	// corroborated
	static inline BOOL IS_PED_WALKING(Entity p0) { return vh::invoke<BOOL>(0xD464F8E521B3E7B4ull, p0); }
	// corroborated
	static inline void SET_DRIVE_TASK_CRUISE_SPEED(Entity p0, float p1) { vh::invoke<void>(0x82CE26F7A3647B42ull, p0, p1); }
	// corroborated
	static inline void TASK_FOLLOW_TO_OFFSET_OF_ENTITY(Entity p0, Entity p1, Vector3 p2, float p3, int p4, float p5, BOOL p6, BOOL p7, BOOL p8, BOOL p9, BOOL p10) { vh::invoke<void>(0xCA847381CFB51BD1ull, p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10); }
	// corroborated
	static inline void TASK_GO_STRAIGHT_TO_COORD(Entity p0, float p1, float p2, float p3, float p4, Any p5, int p6, Any p7, float p8, float p9, int p10) { vh::invoke<void>(0xB0E190742894A84Bull, p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10); }
	// corroborated
	static inline void TASK_GO_TO_COORD_ANY_MEANS(Entity p0, Vector3 p1, float p2, Entity p3, BOOL p4, Hash p5, float p6) { vh::invoke<void>(0x8705C177A43BB734ull, p0, p1, p2, p3, p4, p5, p6); }
	// corroborated
	static inline void TASK_GO_TO_ENTITY(Entity p0, Entity p1, int p2, float p3, float p4) { vh::invoke<void>(0x14F2E77D95F8EDBAull, p0, p1, p2, p3, p4); }
	// corroborated
	static inline void TASK_LEAVE_ANY_VEHICLE(Entity p0, int p1, int p2) { vh::invoke<void>(0xC090DDB8AFB2AB20ull, p0, p1, p2); }
	// corroborated
	static inline void TASK_STAND_STILL(Entity p0, int p1) { vh::invoke<void>(0x126CE6A66E641EC1ull, p0, p1); }
	// corroborated
	static inline void TASK_VEHICLE_DRIVE_TO_COORD(Entity p0, Entity p1, Vector3 p2, float p3, int p4, Hash p5, int p6, float p7, float p8) { vh::invoke<void>(0x9A6288581D5D55D0ull, p0, p1, p2, p3, p4, p5, p6, p7, p8); }
	// corroborated
	static inline void TASK_VEHICLE_DRIVE_WANDER(Entity p0, Entity p1, float p2, Hash p3, BOOL p4) { vh::invoke<void>(0x62CC82FFB7FEBD6Aull, p0, p1, p2, p3, p4); }
	// corroborated
	static inline void TASK_WANDER_STANDARD(Entity p0, float p1, int p2) { vh::invoke<void>(0xD8B095E444631F88ull, p0, p1, p2); }
}

namespace UIEVENTS {
	// guide-order-conflict
	static inline BOOL EVENTS_UI_IS_PENDING(Hash p0) { return vh::invoke<BOOL>(0x9C0D08DD9812A586ull, p0); }
	// guide-order-conflict
	static inline void EVENTS_UI_POP_MESSAGE(Hash p0) { vh::invoke<void>(0x0B7137C67175DC96ull, p0); }
}

namespace VEHICLE {
	// corroborated
	static inline void EXPLODE_VEHICLE(Entity p0, BOOL p1, BOOL p2, Entity p3) { vh::invoke<void>(0x13A896288A231261ull, p0, p1, p2, p3); }
	// corroborated
	static inline Entity GET_PED_IN_VEHICLE_SEAT(Entity p0, int p1) { return vh::invoke<Entity>(0x8F49AC9944BF22DDull, p0, p1); }
	// corroborated
	static inline float GET_VEHICLE_BODY_HEALTH(Entity p0) { return vh::invoke<float>(0x81CC3E91BDEEC47Aull, p0); }
	// corroborated
	static inline float GET_VEHICLE_ENGINE_HEALTH(Entity p0) { return vh::invoke<float>(0xBC4DDF7E6F240053ull, p0); }
	// corroborated
	static inline int GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS(Entity p0) { return vh::invoke<int>(0xEA19D1F9563AA0E3ull, p0); }
	// corroborated
	static inline float GET_VEHICLE_PETROL_TANK_HEALTH(Entity p0) { return vh::invoke<float>(0x92AF6741E1A564CAull, p0); }
	// corroborated
	static inline BOOL IS_VEHICLE_ON_ALL_WHEELS(Entity p0) { return vh::invoke<BOOL>(0xD69AB11FF2A2EE6Aull, p0); }
	// corroborated
	static inline BOOL IS_VEHICLE_SEAT_FREE(Entity p0, int p1) { return vh::invoke<BOOL>(0x355B131B1FAD3E4Eull, p0, p1); }
	// inferred-medium
	static inline BOOL IS_VEHICLE_TYRE_BURST(Entity p0, int p1, BOOL p2) { return vh::invoke<BOOL>(0x0522993D57192214ull, p0, p1, p2); }
	// corroborated
	static inline BOOL IS_VEHICLE_WINDOW_INTACT(Entity p0, int p1) { return vh::invoke<BOOL>(0xC1FA4ED3F186EF59ull, p0, p1); }
	// inferred-medium
	static inline BOOL IS_VEHICLE_WRECKED(Entity p0) { return vh::invoke<BOOL>(0x3F617F44825B0699ull, p0); }
	// corroborated
	static inline void REMOVE_VEHICLE_WINDOW(Entity p0, int p1) { vh::invoke<void>(0xEA0D220E8BA0EA5Dull, p0, p1); }
	// inferred-medium
	static inline void SET_AMBIENT_VEHICLE_RANGE_MULTIPLIER_THIS_FRAME(float p0) { vh::invoke<void>(0xFA3FF61B2CBDA50Cull, p0); }
	// corroborated
	static inline void SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(float p0) { vh::invoke<void>(0xC729E2B501205689ull, p0); }
	// corroborated
	static inline void SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(float p0) { vh::invoke<void>(0x6F1E15F3E06E2BBBull, p0); }
	// corroborated
	static inline void SET_VEHICLE_BODY_HEALTH(Entity p0, float p1) { vh::invoke<void>(0x0D73985FAA33551Bull, p0, p1); }
	// corroborated
	static inline void SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(float p0) { vh::invoke<void>(0x03D84ECC9F9C8B14ull, p0); }
	// corroborated
	static inline void SET_VEHICLE_ENGINE_HEALTH(Entity p0, float p1) { vh::invoke<void>(0x74B9AB107423A466ull, p0, p1); }
	// corroborated
	static inline void SET_VEHICLE_ENGINE_ON(Entity p0, BOOL p1, BOOL p2, BOOL p3) { vh::invoke<void>(0x3465D18749B305EBull, p0, p1, p2, p3); }
	// corroborated
	static inline void SET_VEHICLE_FIXED(Entity p0) { vh::invoke<void>(0x562E51A9867EED7Dull, p0); }
	// corroborated
	static inline void SET_VEHICLE_FORWARD_SPEED(Entity p0, float p1, BOOL p2) { vh::invoke<void>(0x60ED09180606D50Bull, p0, p1, p2); }
	// corroborated
	static inline void SET_VEHICLE_HANDBRAKE(Entity p0, BOOL p1) { vh::invoke<void>(0x3B1668EF6E41AE51ull, p0, p1); }
	// corroborated
	static inline void SET_VEHICLE_PETROL_TANK_HEALTH(Entity p0, float p1) { vh::invoke<void>(0x1C4136B3954D6E71ull, p0, p1); }
	// corroborated
	static inline void SET_VEHICLE_STEER_BIAS(Entity p0, float p1) { vh::invoke<void>(0x1611B03C7B2551EEull, p0, p1); }
	// inferred-medium
	static inline void SET_VEHICLE_TYRE_BURST(Entity p0, int p1, BOOL p2, float p3) { vh::invoke<void>(0x7EBEF0D1E7E88C8Dull, p0, p1, p2, p3); }
}

namespace WEAPON {
	// corroborated
	static inline BOOL GET_CURRENT_PED_WEAPON(Entity p0, Any p1, int p2, BOOL p3) { return vh::invoke<BOOL>(0x465FE2ABC5781BB4ull, p0, p1, p2, p3); }
	// corroborated
	static inline BOOL IS_PED_CARRYING_WEAPON(Entity p0, Hash p1) { return vh::invoke<BOOL>(0x2BD74AAD0D65E791ull, p0, p1); }
	// corroborated
	static inline BOOL IS_WEAPON_VALID(Hash p0) { return vh::invoke<BOOL>(0xA30CCB4C6C838EE9ull, p0); }
	// corroborated
	static inline BOOL MAKE_PED_RELOAD(Entity p0) { return vh::invoke<BOOL>(0x008104EC861E1AEEull, p0); }
	// corroborated
	static inline void SET_CURRENT_PED_WEAPON(Entity p0, Hash p1, BOOL p2, int p3, BOOL p4, BOOL p5, int p6) { vh::invoke<void>(0xAB6883F352096D4Dull, p0, p1, p2, p3, p4, p5, p6); }
}

