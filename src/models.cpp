// project: TheVild
#include "suite.h"
#include <cstring>
#include <charconv>

namespace tv {
namespace {
uint64_t rotate(uint64_t value, int count) { return (value << count) | (value >> (64 - count)); }
uint64_t finish_hash(uint64_t value)
{
    value ^= value >> 33;
    value *= 0xff51afd7ed558ccdull;
    value ^= value >> 33;
    value *= 0xc4ceb9fe1a85ec53ull;
    return value ^ (value >> 33);
}
}
uint64_t model_key(const std::string& name)
{
    std::string text = name;
    for (auto& c : text) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    constexpr uint64_t a = 0x87c37b91114253d5ull, b = 0x4cf5ad432745937full;
    uint64_t h1 = 0, h2 = 0;
    size_t cursor = 0;
    for (; cursor + 16 <= text.size(); cursor += 16) {
        uint64_t k1 = 0, k2 = 0;
        std::memcpy(&k1, text.data() + cursor, 8);
        std::memcpy(&k2, text.data() + cursor + 8, 8);
        k1 *= a; k1 = rotate(k1, 31); k1 *= b; h1 ^= k1;
        h1 = rotate(h1, 27); h1 += h2; h1 = h1 * 5 + 0x52dce729;
        k2 *= b; k2 = rotate(k2, 33); k2 *= a; h2 ^= k2;
        h2 = rotate(h2, 31); h2 += h1; h2 = h2 * 5 + 0x38495ab5;
    }
    uint64_t k1 = 0, k2 = 0;
    for (size_t i = 0; cursor + i < text.size(); ++i) {
        const auto byte = static_cast<uint64_t>(static_cast<unsigned char>(text[cursor + i]));
        if (i < 8) k1 |= byte << (i * 8);
        else k2 |= byte << ((i - 8) * 8);
    }
    if (text.size() - cursor > 8) { k2 *= b; k2 = rotate(k2, 33); k2 *= a; h2 ^= k2; }
    if (text.size() - cursor) { k1 *= a; k1 = rotate(k1, 31); k1 *= b; h1 ^= k1; }
    h1 ^= text.size(); h2 ^= text.size();
    h1 += h2; h2 += h1;
    h1 = finish_hash(h1); h2 = finish_hash(h2);
    return h1 + h2;
}
bool model_load(uint64_t key, int kind)
{
    if (!key || task_cancelled()) return false;
    const bool valid = kind == 1 ? vh::invoke<bool>(0xD21824F5CAB09D98ull, key) :
        kind == 2 ? vh::invoke<bool>(0x292E82253C0F6216ull, key) : vh::invoke<bool>(0xF848F103C6D37271ull, key);
    if (!valid) { notice("Model unavailable in this build"); return false; }
    for (int i = 0; i < 100; ++i) {
        if (task_cancelled()) break;
        vh::invoke<void>(0x9DB903CF05D701C5ull, key, FALSE);
        if (vh::invoke<bool>(0x622A2E49ED7C4747ull, key)) return true;
        WAIT(50);
    }
    vh::invoke<void>(0xD742B065B5269106ull, key);
    notice("Model loading cancelled or timed out");
    return false;
}
bool give_inventory_item(Ped actor, uint32_t item, uint64_t landing)
{
    return giveInventoryItem(actor, item, landing) != FALSE;
}
}
