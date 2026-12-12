// project: TheVild
#include "parts.h"
#include <cstring>
#include <set>

namespace tv {
namespace {
constexpr uint32_t CHARACTER_ITEM = 0x4F31C2D3u, WARDROBE_ITEM = 0x350BCC77u, WARDROBE_SLOT = 0x3DABBFA7u;
constexpr uint32_t JASON = 0x072B3FF4u, LUCIA = 0xD058819Fu;
constexpr uint32_t MALE_BODY = 0x28B9713Fu, FEMALE_BODY = 0xF31883A7u;
struct Record {
    alignas(16) unsigned char bytes[128]{};
    template<class T> T at(size_t offset) const
    {
        T value{};
        std::memcpy(&value, bytes + offset, sizeof value);
        return value;
    }
    ItemGuid guid() const { return at<ItemGuid>(0); }
    ItemGuid parent() const { return at<ItemGuid>(0x14); }
    uint32_t key() const { return at<uint32_t>(0x10); }
    uint32_t slot() const { return at<uint32_t>(0x24); }
    uint32_t children() const { return at<uint32_t>(0x38); }
};
bool get(int inventory, ItemGuid guid, Record* out)
{
    *out = {};
    alignas(16) const ItemGuid aligned = guid;
    return vh::invoke<BOOL>(0x3B546F7668FF1710ull, inventory, &aligned, out->bytes) && out->guid() == guid;
}
bool child(int inventory, ItemGuid parent, unsigned index, Record* out)
{
    *out = {};
    alignas(16) const ItemGuid aligned = parent;
    return vh::invoke<BOOL>(0xD4C7C4BB3265B7A0ull, inventory, &aligned, index, out->bytes) &&
        out->guid().valid() && out->parent() == parent;
}
}

bool wardrobe_read(Ped ped, WardrobeContents* out)
{
    if (!out) return false;
    *out = {};
    if (!exists(ped)) return false;
    const Entity character = PERSCHAR::_GET_PERSCHAR_INDEX_FROM_PED_INDEX(ped);
    if (!character.valid() || !PERSCHAR::_IS_PERSISTENT_CHARACTER_VALID(character) || PERSCHAR::_GET_PERSCHAR_PED_INDEX(character) != ped) return false;
    const uint32_t key = static_cast<uint32_t>(PERSCHAR::VI_GET_PERSCHAR_CHARACTER_HASH(character));
    if (key != JASON && key != LUCIA) return false;
    const int inventory = vh::invoke<int>(0x5C09919CEC2DCB5Dull, ped);
    if (inventory < 0) return false;
    alignas(16) ItemGuid zero, start;
    if (!vh::invoke<BOOL>(0xE7A37576779202C1ull, inventory, &zero, WARDROBE_ITEM, WARDROBE_SLOT, &start) || !start.valid()) return false;
    Record root;
    std::set<ItemGuid> ancestors;
    for (unsigned depth = 0;; ++depth) {
        if (depth >= 8 || !ancestors.insert(start).second || !get(inventory, start, &root)) return false;
        const auto parent = root.parent();
        if (!parent.a && !parent.b) break;
        if (!parent.valid()) return false;
        start = parent;
    }
    if (root.children() > 64) return false;
    WardrobeContents match;
    unsigned matches = 0;
    std::set<ItemGuid> seen;
    seen.insert(root.guid());
    for (unsigned i = 0; i < root.children(); ++i) {
        Record person;
        if (!child(inventory, root.guid(), i, &person) || !seen.insert(person.guid()).second) return false;
        if (person.key() != CHARACTER_ITEM) continue;
        if (person.children() > 256) return false;
        for (unsigned j = 0; j < person.children(); ++j) {
            if (seen.size() >= 20000) return false;
            Record wardrobe;
            if (!child(inventory, person.guid(), j, &wardrobe) || !seen.insert(wardrobe.guid()).second) return false;
            if (wardrobe.key() != WARDROBE_ITEM) continue;
            if (wardrobe.children() > 8192) return false;
            WardrobeContents contents;
            contents.ped = ped;
            contents.character = character;
            contents.character_key = key;
            contents.inventory = inventory;
            contents.wardrobe = wardrobe.guid();
            bool male = false, female = false;
            for (unsigned n = 0; n < wardrobe.children(); ++n) {
                if (seen.size() >= 20000) return false;
                Record item;
                if (!child(inventory, wardrobe.guid(), n, &item) || !seen.insert(item.guid()).second) return false;
                male = male || item.key() == MALE_BODY;
                female = female || item.key() == FEMALE_BODY;
                contents.items.push_back({item.guid(), item.key(), item.slot(), item.bytes[0x28] != 0});
            }
            if (male && female) return false;
            if ((key == JASON && male) || (key == LUCIA && female)) {
                match = std::move(contents);
                ++matches;
            }
        }
    }
    if (matches != 1 || PERSCHAR::_GET_PERSCHAR_PED_INDEX(character) != ped) return false;
    *out = std::move(match);
    return true;
}

}
