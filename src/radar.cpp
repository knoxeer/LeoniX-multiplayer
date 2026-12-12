// project: TheVild
// Миникарта не нужна до нажатия Spawn (экран входа и выбор скина) и на карте TestGround (F4). Команды скрыть её в игре нет, поэтому просим об этом саму прослойку
// (larp.exe): она узнаёт отрисовку миникарты среди остального интерфейса (так работает её настройка «HUD scale»,
// draw.rs и hud_layout.rs в larpcity/larp), а мы отдаём этим отрисовкам прямоугольник нулевого размера.
// Места в программе найдены в одной её сборке: если байты не те, миникарту не трогаем.
#include "suite.h"

#include <cmath>
#include <cstring>

namespace tv {
namespace {
constexpr uintptr_t GATE = 0x42370B;      // проверка «родного» вывода и масштаба: без неё прослойка сюда не доходит
constexpr uintptr_t CALL = 0x4238F1;      // вызов, который считает прямоугольник отрисовки
constexpr uintptr_t VIEWPORT = 0x424560;  // куда он ведёт
// Подложку миникарты прослойка узнаёт по ширине (620 точек из 1920), а здесь она 850: этот переход убираем,
// остаётся проверка отступа слева.
constexpr uintptr_t WIDTH = 0x42438D;
constexpr unsigned char WIDTH_CODE[2] = {0x76, 0x1E};  // jbe «не та ширина»
constexpr unsigned char GATE_CODE[48] = {
    0x8B,0x05,0xCF,0x41,0xBA,0x00,0x85,0xC0,0x0F,0x85,0x07,0x02,0x00,0x00,0x0F,0xB6,0x05,0x59,0xFC,0xBB,0x02,0x84,0xC0,0x75,
    0x17,0xF3,0x0F,0x10,0x05,0xF4,0x08,0xB9,0x00,0x0F,0x2E,0x05,0x61,0xEB,0x68,0x00,0x75,0x06,0x0F,0x8B,0xE5,0x01,0x00,0x00};
// Вместо вызова: r8b=1 — отрисовка миникарты, ей пустой прямоугольник; остальным «ничего не менять».
constexpr unsigned char STUB[] = {
    0x41,0xF6,0xC0,0x01,                     // test r8b, 1
    0x74,0x16,                               // jz   none
    0x0F,0x57,0xC0,                          // xorps xmm0, xmm0
    0x0F,0x11,0x41,0x04,                     // movups [rcx+4], xmm0     x, y, ширина, высота
    0x48,0x8B,0x42,0x10,                     // mov  rax, [rdx+10h]      глубина — как была
    0x48,0x89,0x41,0x14,                     // mov  [rcx+14h], rax
    0xC7,0x01,0x01,0x00,0x00,0x00,           // mov  dword [rcx], 1      Some
    0xC3,
    0xC7,0x01,0x00,0x00,0x00,0x00,           // none: mov dword [rcx], 0  None
    0xC3};

unsigned char* larp = nullptr;
unsigned char* stub = nullptr;
int state = 0;  // 0 — ещё не смотрели, 1 — можно, -1 — другая сборка прослойки
bool hidden = false;

int32_t rel32(const void* from, const void* to)
{
    return static_cast<int32_t>(static_cast<const unsigned char*>(to) - static_cast<const unsigned char*>(from));
}

// Поток отрисовки исполняет этот код прямо сейчас, поэтому меняем одним словом: не больше 8 байт в одной восьмёрке.
bool write_code(unsigned char* at, const void* bytes, size_t size)
{
    unsigned char* word = at - reinterpret_cast<uintptr_t>(at) % 8;
    DWORD old = 0, ignored = 0;
    if (!VirtualProtect(word, 8, PAGE_EXECUTE_READWRITE, &old)) return false;
    LONG64 value = 0;
    std::memcpy(&value, word, 8);
    std::memcpy(reinterpret_cast<unsigned char*>(&value) + (at - word), bytes, size);
    InterlockedExchange64(reinterpret_cast<volatile LONG64*>(word), value);
    VirtualProtect(word, 8, old, &ignored);
    FlushInstructionCache(GetCurrentProcess(), word, 8);
    return true;
}

// Память рядом с программой: вызов дотягивается только на ±2 ГБ.
unsigned char* near_memory()
{
    for (uintptr_t step = 1; step < 4000; ++step)
        if (void* got = VirtualAlloc(larp - step * 0x10000, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE))
            return static_cast<unsigned char*>(got);
    return nullptr;
}

bool prepare()
{
    larp = reinterpret_cast<unsigned char*>(GetModuleHandleW(L"larp.exe"));
    if (!larp) return false;
    const auto* head = reinterpret_cast<const IMAGE_NT_HEADERS*>(larp + reinterpret_cast<const IMAGE_DOS_HEADER*>(larp)->e_lfanew);
    if (head->OptionalHeader.SizeOfImage < VIEWPORT + 0x100) return false;
    int32_t target = 0;
    std::memcpy(&target, larp + CALL + 1, 4);
    if (std::memcmp(larp + GATE, GATE_CODE, sizeof GATE_CODE) || std::memcmp(larp + WIDTH, WIDTH_CODE, sizeof WIDTH_CODE) || larp[CALL] != 0xE8 || CALL + 5 + target != VIEWPORT) return false;
    stub = near_memory();
    if (!stub) return false;
    std::memcpy(stub, STUB, sizeof STUB);
    return true;
}

void hide(bool on)
{
    if (on == hidden) return;
    if (!state) {
        state = prepare() ? 1 : -1;
        if (state < 0) logLine("[LeoniX] radar: this larp build is different, the minimap stays");
    }
    if (state < 0) return;
    // Сначала подменяем вызов, потом открываем дорогу к нему; обратно — в обратном порядке.
    const int32_t offset = rel32(larp + CALL + 5, on ? stub : larp + VIEWPORT);
    const unsigned char skip[2] = {0xEB, 0x2E};  // jmp через обе проверки
    const unsigned char nops[2] = {0x90, 0x90};
    bool done = false;
    if (on) done = write_code(larp + CALL + 1, &offset, 4) && write_code(larp + WIDTH, nops, 2) && write_code(larp + GATE, skip, 2);
    else done = write_code(larp + GATE, GATE_CODE, 2) && write_code(larp + WIDTH, WIDTH_CODE, 2) && write_code(larp + CALL + 1, &offset, 4);
    if (!done) {
        state = -1;
        logLine("[LeoniX] radar: could not change larp's code");
        return;
    }
    hidden = on;
    logLine(on ? "[LeoniX] radar: minimap off" : "[LeoniX] radar: minimap back");
}
bool testground = false;
}  // namespace

bool on_testground() { return testground; }

// Каждый кадр: прячем на экране входа и на TestGround — это пол на высоте 2000 м вокруг начала координат.
void radar_tick(Entity me)
{
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(me, TRUE);
    testground = std::fabs(at.z - 2001.f) < 60.f && std::hypot(at.x, at.y) < 1500.f;
    hide(entry_screen() || testground);
}

void radar_stop() { hide(false); }
}  // namespace tv
