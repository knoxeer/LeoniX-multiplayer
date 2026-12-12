// project: TheVild
// Список убийств слева вверху: «убийца [оружие] жертва». Табличка видна всё время совместной игры, хранит последние
// ROWS_MAX убийств; новая строка въезжает справа.
// Строки, где убил ты или убили тебя, подсвечены. Ширина текста у оверлея не меряется — оценка по числу знаков.
#include "suite.h"
#include <deque>
#include <map>

// GENERATED from the game's English weapon text table (data.rpf, table 8756a159d58e61f7). 0xHASH, name.
static const struct { uint32_t hash; const char* name; } kWeaponTable[] = {
    {0x7D031916u, ".22 LR"},
    {0xD733B1A7u, ".338 Magnum"},
    {0x92F5E3A1u, ".357 Magnum"},
    {0x3CCE9A46u, ".38 Special"},
    {0xFF62BC03u, ".380 Cal"},
    {0x88DF12FDu, ".44 Magnum"},
    {0x48E84F9Cu, ".45 Cal"},
    {0xECD5BD09u, ".50 BFG"},
    {0x3053EF4Eu, ".50 Cal Pistol"},
    {0x9CC2B16Eu, ".50 Magnum"},
    {0x2107ACB4u, "12-Gauge"},
    {0x01A40E9Bu, "3-Round Burst"},
    {0x6D5E5545u, "40mm Grenade"},
    {0x2677C539u, "5.56×45mm"},
    {0x3C4658E4u, "5.7×28mm"},
    {0xA92F0EF8u, "6.5mm"},
    {0xC9112B30u, "66mm Rocket"},
    {0x592042F5u, "7.62×39mm"},
    {0x3E023216u, "7.62×51mm"},
    {0x7B7A2465u, "9mm"},
    {0xD20C3144u, "AdB FRA"},
    {0xD1882243u, "AdB M350"},
    {0x78F78BADu, "AdB PD-90"},
    {0x534C170Au, "Advanced Sniper Rifle"},
    {0xA856495Au, "Aluminum Bat"},
    {0x61C6EF2Du, "Armurerie de Belgique"},
    {0x2AC4081Fu, "Arras"},
    {0x9C7767FEu, "Arras Bullhead"},
    {0xCECD88ABu, "Arras Flasher"},
    {0xA8E92E55u, "Assault Machine Gun"},
    {0xA13BCF8Eu, "Assault Rifle"},
    {0xB935906Bu, "Assault Rifle"},
    {0xE9203A47u, "Assault Rifle"},
    {0xDBF16A2Eu, "Assault SMG"},
    {0x886950ECu, "Auto Shotgun"},
    {0xB6617F6Eu, "Automatic Pistol"},
    {0x5EA6E528u, "BZI Vatra"},
    {0x185AE7B8u, "Baseball Bat"},
    {0x29E48687u, "Baseball Bat"},
    {0x665A20B5u, "Basketball"},
    {0x304358EDu, "Baton"},
    {0x433E022Du, "Battle Rifle"},
    {0x9B1C613Cu, "Binoculars"},
    {0x848F20FBu, "Bohemia Zbraň Industries"},
    {0x74C2BED3u, "Bolt Action"},
    {0x901E5FDCu, "Boomer Launcher"},
    {0xE9578D10u, "Brass Knuckles"},
    {0x318E1251u, "Break Action"},
    {0xA50E7DA7u, "Bullhead Speargun"},
    {0xCD64ED9Fu, "Bullpup Rifle"},
    {0xBB05E17Eu, "Burst Pistol"},
    {0x8D6185FCu, "Bushcraft Knife"},
    {0xA6023444u, "Camera"},
    {0xB4CEB6BDu, "Carbine Rifle"},
    {0x98E79C22u, "Chef's Knife"},
    {0x3BB4EDF6u, "Claw Hammer"},
    {0x573FE73Au, "Claw Hammer"},
    {0xF59F9D17u, "Claw Hammer"},
    {0xD5B28DE0u, "Cleaver"},
    {0x92B24A47u, "Club Hammer"},
    {0x0EF7F5B4u, "Coil"},
    {0xF591E1D5u, "Coil Shocker"},
    {0x4969611Cu, "Combat Knife"},
    {0xB2051B12u, "Combat Machine Gun"},
    {0x0A1A9ED3u, "Combat Rifle"},
    {0x5C8D3FBBu, "Combat SMG"},
    {0xF83634D3u, "Combat Shotgun"},
    {0xDE4AFAD0u, "Combat Sniper Rifle"},
    {0x88996B66u, "Compact Assault Rifle"},
    {0xC92DC245u, "Compact Grenade Launcher"},
    {0x23046C43u, "Compact Military SMG"},
    {0xC911BFE8u, "Compact Pistol"},
    {0x7351511Cu, "Compact Revolver"},
    {0x820C695Bu, "Comshot 12 Shotgun"},
    {0xD39BACD9u, "Crowbar"},
    {0xCC393D09u, "Deever Tech"},
    {0x3B209582u, "Deever Tech DSG"},
    {0xF8633A63u, "Deever Tech DSG SMG"},
    {0x7115D13Au, "Deever Tech GLR40"},
    {0xEC26DA4Au, "Diving Knife"},
    {0x9BADFC50u, "Double Action Revolver"},
    {0xB4465A0Du, "Double Barrel Sawed-Off"},
    {0xD5CBE3C6u, "Double Barrel Shotgun"},
    {0x6B44EFE1u, "Driver"},
    {0x2F756162u, "Duke"},
    {0x63701876u, "Duke 1922"},
    {0x79ED8F18u, "Duke 1922 Pistol"},
    {0x298D4E30u, "Duke 556"},
    {0x54BE4720u, "Duke 556 Assault Rifle"},
    {0x63900E61u, "Duke Mustang .357"},
    {0x98FD64C0u, "Duke Mustang .357 Revolver"},
    {0xBB98E9A9u, "EDC Knife"},
    {0xB77A8708u, "Easter Egg"},
    {0x9A4E3D8Bu, "FF-50 Sniper"},
    {0xE41ED6A6u, "FF-SR Sniper"},
    {0xF6850EB5u, "FRA Assault Rifle"},
    {0xF6F083A9u, "Fairview FF-50"},
    {0x2F824957u, "Fairview FF-SR"},
    {0x06A216BDu, "Fairview Firearms"},
    {0x29EB8AE0u, "Fairview Kalinga .50"},
    {0x1F1A340Cu, "Fillet Knife"},
    {0xCCCA787Du, "Fishing Rod"},
    {0x82ACE2D4u, "Flash Grenade"},
    {0xE2256499u, "Flasher Flare Gun"},
    {0xEBA4BBDEu, "Flashlight"},
    {0x300AEA9Fu, "Football"},
    {0x322939EDu, "Fortune & Son"},
    {0x73C0E6BDu, "Fortune & Son Gorse 425"},
    {0x13A8DC79u, "Fortune & Son Laird 350"},
    {0xF238661Cu, "Fortune & Son Moreland 850"},
    {0xC24E18BFu, "Frag Grenade"},
    {0x900714B7u, "Full Auto"},
    {0xBC1A27DBu, "GLR40 Launcher"},
    {0xA2FB1CAEu, "Gas Can"},
    {0x3AA9EF96u, "Girardi"},
    {0x2E40179Cu, "Girardi AZ1200"},
    {0xDA8C5BF2u, "Girardi AZ1200 Shotgun"},
    {0xB46F4EFEu, "Girardi ES18"},
    {0xBA57F42Au, "Girardi ES18 Pistol"},
    {0x362C337Eu, "Girardi ES9"},
    {0x7A06F871u, "Girardi ES9 Pistol"},
    {0xA4C51AAEu, "Girardi Super400"},
    {0x90617EE6u, "Girardi Super400 Shotgun"},
    {0x218CBD7Du, "Girardi Verro"},
    {0x1E83BCDBu, "Girardi Verro Shotgun"},
    {0x0208AC5Fu, "Golf Club"},
    {0x1D1EABBBu, "Golf Club"},
    {0x2B14D923u, "Golf Club"},
    {0x6D3C24F6u, "Golf Club"},
    {0x74FBF8D2u, "Golf Club"},
    {0x7C9988A1u, "Goodwin"},
    {0x8A47693Cu, "Goodwin Comshot 12"},
    {0xF2FB85F4u, "Goodwin LMG 6"},
    {0x57B99612u, "Gorse 425 Shotgun"},
    {0x29A36C83u, "H&L .38 Revolver"},
    {0xFA94B2A7u, "H&L Mediator Rifle"},
    {0x57F8C9B6u, "H&L Morgan Revolver"},
    {0x86F4CC1Du, "H-AT Launcher"},
    {0xC9B42369u, "Hammer"},
    {0x1FEF3CBDu, "Hauners H-AT"},
    {0xE62BE403u, "Hauners Industries"},
    {0xC46868A4u, "Hawk & Little"},
    {0xB0942FB7u, "Hawk & Little .38"},
    {0xE685E32Fu, "Hawk & Little Mediator"},
    {0x796A1F2Au, "Hawk & Little Morgan"},
    {0xEF095C0Cu, "Heathen Assault Rifle"},
    {0x8FC7EF8Au, "Heavy Pistol"},
    {0x3058D715u, "Heavy Revolver"},
    {0x4CAA58EAu, "Heavy SMG"},
    {0x3FE3E5E2u, "Heavy Shotgun"},
    {0xBD56DB74u, "Heavy Sniper Rifle"},
    {0x9DCF0EA2u, "Hillinger"},
    {0x9A605B86u, "Hillinger Boomer"},
    {0x1CDD313Eu, "Hillinger Heathen"},
    {0xACBF3E81u, "Hillinger M306"},
    {0xCF339C0Du, "Hillinger M306 TMR"},
    {0x6B992EEEu, "Hunting Knife"},
    {0xD9B59571u, "Hunting Sniper Rifle"},
    {0xC85C8AB8u, "Iron"},
    {0xA4C79BDEu, "KVGA-12 Shotgun"},
    {0xE1697765u, "KZ-59 Assault Rifle"},
    {0x83E01A9Bu, "Kalinga .50 Pistol"},
    {0x247975D7u, "Klose"},
    {0x5875B5DCu, "Klose K17"},
    {0x58A6DAA2u, "Klose K17 MCD"},
    {0xA3A53E1Cu, "Klose K17 MCD Pistol"},
    {0x857A5CD9u, "Klose K17 Pistol"},
    {0x6A3089E9u, "Knife"},
    {0xC856ABDFu, "Kozlov"},
    {0x01B42DD9u, "Kozlov Hind"},
    {0xFE23E55Bu, "Kozlov Hind Assault Rifle"},
    {0x62315124u, "Kozlov KVGA-12"},
    {0x5DD5E66Du, "Kozlov KZ-59"},
    {0x331E81BDu, "LMG 6 Machine Gun"},
    {0x55230E04u, "Laird 350 Sniper"},
    {0x9232EFABu, "Launcher"},
    {0xFE4F1686u, "M306 Rifle"},
    {0x260E29A8u, "M306 TMR Rifle"},
    {0xA1A410AFu, "M350 LMG"},
    {0x731A673Bu, "MK Longshot Shotgun"},
    {0xAFA633BBu, "MK Shortstraw Shotgun"},
    {0xED6E6008u, "Machete"},
    {0xAA6E1BABu, "Machine Gun"},
    {0x91565D94u, "Machine Pistol"},
    {0xEAF37D56u, "Magnum Revolver"},
    {0x72E7B75Cu, "Mallet"},
    {0x49C9C264u, "Marksman Elite Rifle"},
    {0x5CDDCF5Fu, "Marksman Rifle"},
    {0x49B20F3Cu, "Mason & Keen"},
    {0x6EE185ACu, "Mason & Keen Longshot"},
    {0xDD26FA33u, "Mason & Keen Shortstraw"},
    {0xD17E2826u, "Metal Detector"},
    {0x34AF1DB6u, "Micro SMG"},
    {0x72D1DA9Du, "Military Pistol"},
    {0xD993F28Bu, "Military SMG"},
    {0x9BFBEA47u, "Mini Football"},
    {0x5B5C4885u, "Mini Putter"},
    {0x517AB3F0u, "Molotov"},
    {0x0CFB4649u, "Moreland 850 Shotgun"},
    {0xBD7738E4u, "Nipper .38 Pistol"},
    {0xE8200B5Du, "PD-90 SMG"},
    {0x2EDAFB4Bu, "Pipe"},
    {0x2ADA4BA0u, "Pipe Wrench"},
    {0xDC972F17u, "Pipe Wrench"},
    {0x7F0243FEu, "Pistol"},
    {0xBA5C92A6u, "Pistol"},
    {0x25DCBACCu, "Pool Cue"},
    {0x015ED820u, "Pump Action"},
    {0xF802B279u, "Pump Action Shotgun"},
    {0x2874E26Du, "Putter"},
    {0x0D8D730Au, "Revolver"},
    {0xFFE8A461u, "Rocket Launcher"},
    {0xBCE93FE3u, "Rotary Grenade Launcher"},
    {0x062A5E7Fu, "SM-69 Sniper"},
    {0xBCD8E602u, "SMG"},
    {0x7B06C824u, "SMS-01 Sniper"},
    {0xF0322204u, "Schlamm"},
    {0x9FCAD864u, "Schlamm DRX"},
    {0x61608186u, "Schlamm DRX Pistol"},
    {0x42A2194Au, "Schlamm DW-9"},
    {0x457BFA09u, "Schlamm DW-9 SMG"},
    {0xE1FD32E0u, "Scorpio"},
    {0xA96D4140u, "Scorpio Akulus"},
    {0x0905EDB5u, "Scorpio Akulus Revolver"},
    {0xA0F6D6A7u, "Scorpio Nipper .38"},
    {0xD8C4E146u, "Semi-Auto"},
    {0x47DA1DB2u, "Semi-Auto Shotgun"},
    {0xD75ABF0Bu, "Semi-Auto Stubby Shotgun"},
    {0xC79AFBE5u, "Service Pistol"},
    {0x5BCC9B46u, "Shocker Stun Gun"},
    {0x4ACFC529u, "Shotgun"},
    {0xE33BF980u, "Shotgun"},
    {0xFB1F3128u, "Shovel"},
    {0xF8F8C23Cu, "Shrewsbury"},
    {0x3A7F4DE1u, "Shrewsbury Drifter"},
    {0xCF54BB17u, "Shrewsbury Drifter Shotgun"},
    {0xF6A49C8Cu, "Shrewsbury Hobo"},
    {0x07CF1F5Au, "Shrewsbury Hobo Shotgun"},
    {0x3DB03763u, "Shrewsbury SM-69"},
    {0xC4E9D4EDu, "Shrewsbury SMS-01"},
    {0x862CAD44u, "Single Shot"},
    {0x027DF103u, "Sledgehammer"},
    {0x369B15FBu, "Small Game Rifle"},
    {0xF31CA13Au, "Small Game Rifle"},
    {0xC5377222u, "Sniper Rifle"},
    {0x44B3E022u, "Spade"},
    {0xD25BA34Bu, "Special Carbine"},
    {0x1EA1A5F8u, "Special Revolver"},
    {0x3A06D479u, "Sporting Sawed-Off"},
    {0x9FEF19BCu, "Sporting Shotgun"},
    {0x40A09237u, "Sporting Sniper Rifle"},
    {0x25EAE03Cu, "Sticky Bomb"},
    {0x632318ECu, "Stubby Shotgun"},
    {0xA17B7528u, "Survival Knife"},
    {0x3DEF9F33u, "Switchblade"},
    {0x3AE85D33u, "Tactical Pistol"},
    {0x0E1E5FB9u, "Tactical Rifle"},
    {0x8B79A666u, "Tactical Rifle"},
    {0xD61F5F2Du, "Tactical SMG"},
    {0x7B806ACEu, "Tennis Racket"},
    {0xC64CC482u, "Torque Wrench"},
    {0x7DA48F3Fu, "Type 9 SMG"},
    {0x5595784Fu, "Unarmed"},
    {0xAC7C117Bu, "VF-G1 Assault Rifle"},
    {0x4BEF5D10u, "VF5 SMG"},
    {0x7074FFEFu, "VF5C SMG"},
    {0x24784CF6u, "Vatra SMG"},
    {0x8A545EC9u, "Vegetable Knife"},
    {0xC35C9BF1u, "Volleyball"},
    {0xF52B6B10u, "Vom Feuer"},
    {0xB371B958u, "Vom Feuer VF-G1"},
    {0x9B877501u, "Vom Feuer VF5"},
    {0xEDDA1BF8u, "Vom Feuer VF5C"},
    {0x243A8090u, "W-10 SMG"},
    {0x7537DA1Au, "W-14 Rifle"},
    {0x2B9F448Bu, "W-22 Small Game Rifle"},
    {0xF30B0622u, "WCR1 Compact Revolver"},
    {0x83B39584u, "Wedge"},
    {0x48281305u, "Wheee Disc"},
    {0x2E304DF6u, "Wortham"},
    {0x241C85A2u, "Wortham W-10"},
    {0x77080F3Eu, "Wortham W-14"},
    {0x5694B416u, "Wortham W-22"},
    {0x40C2BFB8u, "Wortham WCR1"},
    {0x4F9E6ACEu, "Wrench"},
    {0x535741A4u, "Wrench"},
    {0x6531E559u, "Wrench"},
    {0xE39FFE2Cu, "Zhang Wu"},
    {0x817F229Bu, "Zhang Wu Type 9"},
};

namespace tv {
std::string weapon_name(uint32_t hash)
{
    if (!hash) return {};
    for (const auto& weapon : kWeaponTable)
        if (weapon.hash == hash) return weapon.name;
    return {};
}

namespace {
// Справа внизу, над списком игроков и той же ширины (status_bar.cpp).
constexpr float EDGE = .006f, GAP = .01f, WIDTH = .225f, TEXT = .0160f, ROW = .0245f, HEAD = .026f, PAD = .007f;
constexpr uint32_t GLASS = 0x0A0E18B8, GLASS_HEAD = 0x14192AD0, MINE_KILL = 0x3A1A2EE0, MINE_DEATH = 0x2A0E12E0,
                   WEAPON = 0xB4BCCCFF, SKULL = 0xFF5A6EFF;
constexpr uint32_t SUNSET[] = {0xFF3E9AFF, 0xFF8A3DFF, 0xFFD35AFF, 0x9B5CFFFF};
constexpr size_t ROWS_MAX = 4;
constexpr ULONGLONG SLIDE_MS = 220;

struct Kill {
    std::string killer, victim, weapon;
    bool mine_killer = false, mine_victim = false;
    ULONGLONG at = 0;
};
std::deque<Kill> kills;

size_t glyphs(const std::string& text)
{
    size_t count = 0;
    for (const unsigned char c : text) count += (c & 0xC0) != 0x80;
    return count;
}
uint32_t alpha(uint32_t color, float k)
{
    const auto a = static_cast<uint32_t>(static_cast<float>(color & 0xFF) * std::clamp(k, 0.f, 1.f));
    return (color & 0xFFFFFF00) | a;
}
}  // namespace

void killfeed_add(const std::string& killer, const std::string& victim, uint32_t weapon, bool mine_killer, bool mine_victim)
{
    Kill kill;
    kill.killer = killer;
    kill.victim = victim;
    kill.weapon = weapon_name(weapon);
    kill.mine_killer = mine_killer;
    kill.mine_victim = mine_victim;
    kill.at = GetTickCount64();
    kills.push_back(kill);
    while (kills.size() > ROWS_MAX) kills.pop_front();
}

void killfeed_draw()
{
    const ULONGLONG now = GetTickCount64();
    // Табличка не пропадает: в совместной игре она видна всегда, последние ROWS_MAX убийств остаются в ней.
    if ((kills.empty() && !coop_online()) || entry_screen() || on_testground()) return;
    int width = 0, height = 0;
    getOverlaySize(&width, &height);
    if (width <= 0 || height <= 0) return;
    const float aspect = static_cast<float>(height) / static_cast<float>(width);
    const float LEFT = 1.f - WIDTH - EDGE;
    const size_t lines = std::max<size_t>(kills.size(), 1);
    const float TOP = players_top() - GAP - HEAD - static_cast<float>(lines) * (ROW + .002f);  // растёт вверх

    const float panel = 1.f;
    drawRect(LEFT, TOP, WIDTH, HEAD, alpha(GLASS_HEAD, panel));
    const float stripe = WIDTH / static_cast<float>(std::size(SUNSET));
    for (size_t i = 0; i < std::size(SUNSET); ++i)
        drawRect(LEFT + stripe * static_cast<float>(i), TOP, stripe, .003f, alpha(SUNSET[i], panel));
    const auto step = static_cast<int>(now % 6000 * 180 / 6000);
    drawTextGradient("KILL FEED", LEFT + PAD, TOP + (HEAD - TEXT) * .5f, TEXT, SUNSET, static_cast<int>(std::size(SUNSET)),
                     static_cast<float>(step) / 180.f, 0);

    float y = TOP + HEAD;
    if (kills.empty()) {
        drawRect(LEFT, y, WIDTH, ROW, GLASS);
        drawText(tr("No kills yet").c_str(), LEFT + PAD, y + (ROW - TEXT) * .45f, TEXT * .9f, WEAPON, 0);
    }
    for (auto it = kills.rbegin(); it != kills.rend(); ++it) {  // новые сверху
        const auto& kill = *it;
        const ULONGLONG age = now - kill.at;
        const float fade = 1.f;
        const float slide = age < SLIDE_MS ? 1.f - static_cast<float>(age) / SLIDE_MS : 0.f;
        const float shift = 0.f;  // у правого края въезжать неоткуда: новая строка только проявляется
        const float k = fade * (1.f - slide * .6f);
        const uint32_t glass = kill.mine_killer ? MINE_KILL : kill.mine_victim ? MINE_DEATH : GLASS;
        drawRect(LEFT + shift, y, WIDTH, ROW, alpha(glass, k));
        if (kill.mine_killer || kill.mine_victim)  // полоса слева: розовая — ты убил, красная — убили тебя
            drawRect(LEFT + shift, y, .003f, ROW, alpha(kill.mine_killer ? SUNSET[0] : SKULL, k));
        float x = LEFT + PAD + shift;
        const float ty = y + (ROW - TEXT) * .45f;
        // Длинные ники и оружие не должны вылезать из узкой таблички: такая строка пишется мельче.
        const std::string with = "[" + (kill.weapon.empty() ? std::string("kill") : kill.weapon) + "]";
        const float signs = kill.killer.empty()
                                ? 2.f + static_cast<float>(glyphs(kill.victim) + 1) + .88f * static_cast<float>(glyphs(tr("died")))
                                : static_cast<float>(glyphs(kill.killer) + 1) + .88f * static_cast<float>(glyphs(with) + 1) +
                                      static_cast<float>(glyphs(kill.victim));
        const float fit = std::min(1.f, (WIDTH - 2 * PAD) / (.56f * TEXT * aspect * signs));
        const float size = TEXT * fit, glyph = .56f * size * aspect;
        if (!kill.killer.empty()) {
            drawText(kill.killer.c_str(), x, ty, size, alpha(nick_color(kill.killer), k), 0);
            x += glyph * static_cast<float>(glyphs(kill.killer) + 1);
            drawText(with.c_str(), x, ty + size * .06f, size * .88f, alpha(WEAPON, k), 0);
            x += glyph * .88f * static_cast<float>(glyphs(with) + 1);
            drawText(kill.victim.c_str(), x, ty, size, alpha(nick_color(kill.victim), k), 0);
        } else {
            drawText("X", x, ty, size, alpha(SKULL, k), 0);
            x += glyph * 2;
            drawText(kill.victim.c_str(), x, ty, size, alpha(nick_color(kill.victim), k), 0);
            x += glyph * static_cast<float>(glyphs(kill.victim) + 1);
            drawText(tr("died").c_str(), x, ty + size * .06f, size * .88f, alpha(WEAPON, k), 0);
        }
        y += ROW + .002f;
    }
}
// ===== Экран смерти =====
// Кто убил, чем, с какого расстояния, сколько у него осталось здоровья и счёт между вами. Появляется в момент
// смерти и тает после возрождения (но виден не меньше DEATH_MIN_MS).
namespace {
constexpr ULONGLONG DEATH_MIN_MS = 4000, DEATH_MAX_MS = 30000, DEATH_OUT_MS = 500;
constexpr uint32_t WHITE = 0xFFFFFFFF, MUTED = 0xA79FC0FF, CARD = 0x110B1FE8, TILE = 0xFFFFFF10, RED = 0xFF3B5CFF;

struct Death {
    std::string killer, weapon;
    float meters = -1;
    int health = -1;
    ULONGLONG at = 0, out_at = 0;
} death;
std::map<std::string, std::pair<int, int>> duels;  // ник: сколько раз убили мы, сколько раз убили нас

float ease(float t)  // быстро в начале, мягко в конце
{
    t = 1.f - std::clamp(t, 0.f, 1.f);
    return 1.f - t * t * t;
}
uint32_t mix(uint32_t a, uint32_t b, float t)
{
    uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const float from = static_cast<float>((a >> shift) & 0xFF), to = static_cast<float>((b >> shift) & 0xFF);
        out |= static_cast<uint32_t>(from + (to - from) * std::clamp(t, 0.f, 1.f)) << shift;
    }
    return out;
}
// Прямоугольник со скруглёнными углами из полосок, которые не накладываются: прозрачность везде ровная.
void round_rect(float x, float y, float w, float h, float radius, float aspect, uint32_t color)
{
    constexpr int SLICES = 7;
    const float step = radius / SLICES;
    for (int i = 0; i < SLICES; ++i) {
        const float d = 1.f - (static_cast<float>(i) + .5f) / SLICES;
        const float inset = radius * (1.f - std::sqrt(1.f - d * d)) * aspect;
        drawRect(x + inset, y + step * static_cast<float>(i), w - inset * 2, step, color);
        drawRect(x + inset, y + h - step * static_cast<float>(i + 1), w - inset * 2, step, color);
    }
    drawRect(x, y + radius, w, h - radius * 2, color);
}
// Полоса закатных цветов: розовый → оранжевый → золотой.
void sunset_line(float x, float y, float w, float h, float k)
{
    constexpr int PARTS = 36;
    for (int i = 0; i < PARTS; ++i) {
        const float t = (static_cast<float>(i) + .5f) / PARTS;
        const uint32_t color = t < .5f ? mix(SUNSET[0], SUNSET[1], t * 2) : mix(SUNSET[1], SUNSET[2], t * 2 - 1);
        drawRect(x + w * static_cast<float>(i) / PARTS, y, w / PARTS, h, alpha(color, k));
    }
}
void shadowed(const std::string& text, float x, float y, float size, uint32_t color, int align, float k)
{
    drawText(text.c_str(), x + size * .035f, y + size * .06f, size, alpha(0x000000C0, k), align);
    drawTextBold(text.c_str(), x, y, size, alpha(color, k), align);
}
// Размер текста, при котором он помещается в ширину room (в долях высоты экрана).
float fitted(const std::string& text, float size, float room)
{
    return std::min(size, room / (.58f * static_cast<float>(std::max<size_t>(glyphs(text), 1))));
}
std::string first_letter(const std::string& text)
{
    if (text.empty()) return "?";
    size_t length = 1;
    while (length < text.size() && (static_cast<unsigned char>(text[length]) & 0xC0) == 0x80) ++length;
    auto letter = text.substr(0, length);
    if (length == 1 && letter[0] >= 'a' && letter[0] <= 'z') letter[0] = static_cast<char>(letter[0] - 'a' + 'A');
    return letter;
}
}  // namespace

void deathscreen_show(const std::string& killer, uint32_t weapon, float meters, int killer_health)
{
    death = {};
    death.killer = killer;
    death.weapon = weapon_name(weapon);
    death.meters = meters;
    death.health = killer_health;
    death.at = GetTickCount64();
    if (!killer.empty()) ++duels[killer].second;
}

void deathscreen_scored(const std::string& victim) { ++duels[victim].first; }

void deathscreen_draw(bool alive)
{
    if (!death.at) return;
    const ULONGLONG now = GetTickCount64(), age = now - death.at;
    if (!death.out_at && ((alive && age >= DEATH_MIN_MS) || age >= DEATH_MAX_MS)) death.out_at = now;
    if (entry_screen() || (death.out_at && now - death.out_at >= DEATH_OUT_MS)) {
        death.at = 0;
        return;
    }
    int width = 0, height = 0;
    getOverlaySize(&width, &height);
    if (width <= 0 || height <= 0) return;
    const float aspect = static_cast<float>(height) / static_cast<float>(width);
    const float out = death.out_at ? 1.f - static_cast<float>(now - death.out_at) / DEATH_OUT_MS : 1.f;
    const float ms = static_cast<float>(age);
    const bool murdered = !death.killer.empty();

    // Фон непрозрачный с первого же кадра: под ним идёт родная анимация смерти игры (WASTED), её не должно быть видно.
    const float dim = out;
    drawRect(0, 0, 1, 1, alpha(0x0B0514FF, dim));
    // Закатное зарево снизу и поднимающиеся искры.
    constexpr int GLOW = 40;
    for (int i = 0; i < GLOW; ++i) {
        const float t = static_cast<float>(i + 1) / GLOW;
        drawRect(0, .55f + .45f * static_cast<float>(i) / GLOW, 1, .45f / GLOW,
                 alpha(mix(0x7A1FA250, 0xFF4F7850, t), t * t * ease(ms / 900.f) * dim));
    }
    for (int i = 0; i < 28; ++i) {
        const float life = static_cast<float>((age + static_cast<ULONGLONG>(i) * 977) % (3800 + i * 90)) / static_cast<float>(3800 + i * 90);
        const float x = .02f + .96f * static_cast<float>((i * 61) % 97) / 97.f + .008f * std::sin(life * 9.f + static_cast<float>(i));
        const float d = .003f + .0012f * static_cast<float>(i % 4);
        drawEllipse(std::clamp(x, 0.f, .98f), .98f - life * .62f, d * aspect, d, .001f,
                    alpha(i % 3 ? 0xFF8A3DB0 : 0xFF3E9AB0, std::sin(life * 3.1416f) * dim), TRUE);
    }
    // Тёмно-красные края и вспышка в первый миг.
    constexpr int BANDS = 16;
    constexpr float BAND = .016f;
    for (int i = 0; i < BANDS; ++i) {
        const float edge = 1.f - static_cast<float>(i) / BANDS;
        const uint32_t color = alpha(0x4A0016D0, edge * edge * dim);
        drawRect(0, BAND * static_cast<float>(i), 1, BAND, color);
        drawRect(0, 1.f - BAND * static_cast<float>(i + 1), 1, BAND, color);
    }
    if (ms < 500) drawRect(0, 0, 1, 1, alpha(0xFF1E4696, (1.f - ms / 500.f) * out));

    // Заголовок «падает» на место, вначале двоится красным и голубым.
    const float land = ease(ms / 450.f);
    const float title = .082f * (1.f + (1.f - land) * .55f), title_y = .15f - (title - .082f) * .5f;
    const char* words = murdered ? "YOU WERE KILLED" : "YOU DIED";
    const float shown = std::clamp(ms / 200.f, 0.f, 1.f) * out;
    const float split = (1.f - land) * .02f * aspect + .0018f * aspect;
    drawTextBold(words, .5f - split, title_y, title, alpha(0xFF1E46B0, shown), 1);
    drawTextBold(words, .5f + split, title_y, title, alpha(0x35D0FF70, shown), 1);
    drawTextBold(words, .5f, title_y + .006f, title, alpha(0x000000C0, shown), 1);
    drawTextBold(words, .5f, title_y, title, alpha(WHITE, shown), 1);
    const float line = .52f * aspect * ease((ms - 200.f) / 600.f);
    if (line > .001f) sunset_line(.5f - line * .5f, .258f, line, .004f, out);

    // Карточка выезжает снизу.
    const float rise = ease((ms - 250.f) / 500.f);
    const float k = rise * out;
    if (k <= 0) return;
    const float card_w = .66f * aspect, card_h = murdered ? .43f : .19f;
    const float left = .5f - card_w * .5f, top = .30f + (1.f - rise) * .07f;
    const uint32_t tint = murdered ? nick_color(death.killer) : RED;
    round_rect(left - .004f * aspect, top - .004f, card_w + .008f * aspect, card_h + .008f, .022f, aspect, alpha((tint & 0xFFFFFF00) | 0x38, k));
    round_rect(left, top, card_w, card_h, .019f, aspect, alpha(CARD, k));
    sunset_line(left + .02f * aspect, top, card_w - .04f * aspect, .004f, k);

    if (!murdered) {
        shadowed("NO ONE TO BLAME", .5f, top + .052f, .036f, WHITE, 1, k);
        drawText("The city got you this time.", .5f, top + .115f, .021f, alpha(MUTED, k), 1);
    } else {
        // Значок убийцы: первая буква ника в круге его цвета, от круга расходятся волны.
        const float centre = top + .077f, size = .098f;
        const auto circle = [&](float d, uint32_t color, float thickness, BOOL fill) {
            drawEllipse(.5f - d * aspect * .5f, centre - d * .5f, d * aspect, d, thickness, color, fill);
        };
        for (int i = 0; i < 2; ++i) {
            const float wave = static_cast<float>((age + static_cast<ULONGLONG>(i) * 800) % 1600) / 1600.f;
            circle(size + wave * .04f, alpha(tint, (1.f - wave) * .55f * k), .002f, FALSE);
        }
        circle(size, alpha(tint, k), .001f, TRUE);
        circle(size - .011f, alpha(0x1A1230FF, k), .001f, TRUE);
        shadowed(first_letter(death.killer), .5f, centre - .029f, .055f, tint, 1, k);

        drawText("K I L L E D   B Y", .5f, top + .143f, .016f, alpha(MUTED, k), 1);
        shadowed(death.killer, .5f, top + .168f, fitted(death.killer, .054f, .6f), tint, 1, k);

        // Три плитки: оружие, расстояние, здоровье убийцы.
        const float gap = .012f * aspect, pad = .022f * aspect;
        const float tile_w = (card_w - pad * 2 - gap * 2) / 3, tile_y = top + .248f, tile_h = .092f;
        const auto tile = [&](int i, const char* label, const std::string& value, uint32_t color) {
            const float x = left + pad + (tile_w + gap) * static_cast<float>(i);
            round_rect(x, tile_y, tile_w, tile_h, .011f, aspect, alpha(TILE, k));
            drawText(label, x + tile_w * .5f, tile_y + .015f, .0145f, alpha(MUTED, k), 1);
            const float text = fitted(value, .028f, tile_w / aspect - .018f);
            shadowed(value, x + tile_w * .5f, tile_y + .044f + (.028f - text) * .5f, text, color, 1, k);
            return x;
        };
        tile(0, "WEAPON", death.weapon.empty() ? std::string("Unknown") : death.weapon, 0xFFD35AFF);
        tile(1, "DISTANCE", death.meters < 0 ? std::string("-") : std::to_string(static_cast<int>(death.meters + .5f)) + " m", WHITE);
        const int hp = std::clamp(death.health, 0, 100);
        const uint32_t hp_color = hp > 60 ? 0x5CE69AFF : hp > 25 ? 0xFFC14DFF : RED;
        const float x = tile(2, "KILLER HEALTH", death.health < 0 ? std::string("-") : std::to_string(hp) + "%", death.health < 0 ? WHITE : hp_color);
        if (death.health >= 0) {
            const float bar = tile_w - .03f * aspect, bar_x = x + .015f * aspect;
            drawRect(bar_x, tile_y + .079f, bar, .005f, alpha(0xFFFFFF20, k));
            const float full = bar * static_cast<float>(hp) / 100.f * ease((ms - 600.f) / 700.f);
            if (full > .0005f) drawRect(bar_x, tile_y + .079f, full, .005f, alpha(hp_color, k));
        }

        // Счёт между вами за эту игру.
        const auto duel = duels[death.killer];
        const float score_y = top + .372f;
        drawRect(left + pad, top + .357f, card_w - pad * 2, .0012f, alpha(0xFFFFFF1C, k));
        shadowed(std::to_string(duel.first) + " : " + std::to_string(duel.second), .5f, score_y, .031f, WHITE, 1, k);
        drawTextBold("YOU", .5f - .075f * aspect, score_y + .007f, .019f, alpha(0x5CE69AFF, k), 2);
        const float name = fitted(death.killer, .019f, .22f);
        drawTextBold(death.killer.c_str(), .5f + .075f * aspect, score_y + .007f, name, alpha(tint, k), 0);
    }

    // Внизу: ждём возрождения — по дорожке бегает огонёк.
    const float wait_y = top + card_h + .045f;
    drawText(alive ? "BACK IN THE GAME" : "RESPAWNING...", .5f, wait_y, .019f, alpha(MUTED, k), 1);
    const float track = .24f * aspect, spot = track * .3f;
    const float swing = .5f - .5f * std::cos(static_cast<float>(age % 1800) / 1800.f * 6.2832f);
    drawRect(.5f - track * .5f, wait_y + .036f, track, .004f, alpha(0xFFFFFF1C, k));
    sunset_line(.5f - track * .5f + (track - spot) * swing, wait_y + .036f, spot, .004f, k);
}
}  // namespace tv
