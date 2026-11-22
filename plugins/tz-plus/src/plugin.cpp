// TZ Plus: a bigger terror zone.
//   - Normal: the game's own terror zone, untouched.
//   - Nightmare: one whole act is terrorized, the act changing with the game's
//     30 minute rotation. 1 to 2 mods, tier 1 to 2.
//   - Hell: every non-town level is terrorized. 1 to 3 mods, tier 1 to 3. The
//     terror zone level goes up to 99 (the game stops at 96).
//   - The mods roll once per game and count for the whole game. How many, and
//     their tiers, grow with the terror zone level: a level 99 zone always has
//     3 tier 3 mods. Champions, uniques, minions and bosses get every mod one
//     tier higher (up to the difficulty's top tier).
//   - Rewards for the game: each mod gives its tier in points of gold find,
//     tier 2 and 3 mods also give (tier - 1) points of magic find, tier 3 mods
//     1 point of experience. A point is +25% gold find, +15% magic find, +5%
//     experience (on top of the game's +25%).
//   - No monster goes over level 99.
// Runs where the game's server runs: single player and games you host.
//
// Game code used (Steam 3.3.94995 / 3.4.95041, same RVAs):
//   Apply 0x4885F0 (game, zone, bool): applies a terror zone to one game (rolls
//     the game's monster mod, terrorizes each level of the zone). D2RCore calls
//     it through its own hook; ours sits on the function itself.
//   Desc 0x35B4F0 (zoneLevel, mode, difficulty) -> the level's settings for a
//     difficulty: +0 min level, +4 max level, +8 level boost, +0x10 experience %.
//   MonInit 0x49A7E0 (game, monster, room, flags), called once per monster at
//     the end of its creation (call at 0x543789): gives normal monsters the
//     game's terror zone mod. We call it, then add ours.
//   Monster mods: list 0x38E310 (9 bytes), record 0x4983C0 (mode, mod), check
//     0x4A1E50 (monster, record, any version), start table 0x2395FE0
//     (fn(monster, mod, unique)). Mod constants: record +0x1C.
//   Auras: add skill 0x433910 (unit, skill, level, 1), use it 0x438A70 (unit, 0, skill, -1).
//   Stats: get 0x2F5020 (unit, stat, layer), set 0x2F7D10 (unit, stat, value, layer).
//   Game: +0xF0 clients, +0x102 reference player level, +0x104 difficulty,
//     +0x106 mode (2 LoD, 3 RotW), +0x1A8 seed, +0x1A5C8 the game's mod,
//     +0x1A5CC rolled flag.

#include <map>
#include <D2RLPlugin/api.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <d2r_gui.h>
#include <d2r_gui/stash_window.h>
#include <d2r_gui/icons.h>
#include <d2r_gui/app.h>

#include "i_hate_tomls_client.h"

namespace {

constexpr const char* PluginId      = "tz-plus";
constexpr const char* PluginVersion = "0.0.123";

const D2RL::PluginInfo Info {
	.infoSize    = D2RL::PluginInfoSize,
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = PluginId,
	.name        = "TZ Plus",
	.version     = PluginVersion,
	.author      = "wild-healer",
	.description = "Bigger terror zones: whole acts in Nightmare, all of Hell, up to 3 mods with tiers, more loot.",
	.flags       = D2RL::PluginFlags::Shared | D2RL::PluginFlags::NativeHooks,
};

// ---- mods ----

enum class Kind : int { UMod, Aura, Tough, Vampiric, Regen, Poison };

struct Mod {
	const char* key;
	const char* name;
	Kind        kind;
	int         id;      // monster mod id, or aura skill id
	int         weight;
	int         divisor; // aura: level = monster level / divisor at tier 3
	bool        notOnBoss;
};

constexpr Mod Mods[] {
	{ "extra_strong", "Extra Strong", Kind::UMod, 5, 10, 0, false },
	{ "extra_fast", "Extra Fast", Kind::UMod, 6, 10, 0, false },
	{ "cursed", "Cursed", Kind::UMod, 7, 10, 0, false },
	{ "magic_resistant", "Magic Resistant", Kind::UMod, 8, 10, 0, false },
	{ "fire_enchanted", "Fire Enchanted", Kind::UMod, 9, 10, 0, false },
	{ "lightning_enchanted", "Lightning Enchanted", Kind::UMod, 17, 10, 0, false },
	{ "cold_enchanted", "Cold Enchanted", Kind::UMod, 18, 10, 0, false },
	{ "poison_enchanted", "Poison Enchanted", Kind::Poison, 0, 10, 0, false },
	{ "mana_burn", "Mana Burn", Kind::UMod, 25, 10, 0, false },
	{ "teleportation", "Teleportation", Kind::UMod, 26, 10, 0, true },
	{ "spectral_hit", "Spectral Hit", Kind::UMod, 27, 10, 0, false },
	{ "stone_skin", "Stone Skin", Kind::UMod, 28, 10, 0, false },
	{ "multiple_shots", "Multiple Shots", Kind::UMod, 29, 10, 0, true },
	{ "tough", "Tough", Kind::Tough, 0, 10, 0, false },
	{ "vampiric", "Vampiric", Kind::Vampiric, 0, 10, 0, false },
	{ "regenerating", "Regenerating", Kind::Regen, 0, 10, 0, false },
	{ "might", "Might", Kind::Aura, 98, 3, 6, false },
	{ "holy_fire", "Holy Fire", Kind::Aura, 368, 3, 6, false },
	{ "blessed_aim", "Blessed Aim", Kind::Aura, 108, 3, 5, false },
	{ "holy_freeze", "Holy Freeze", Kind::Aura, 365, 3, 7, false },
	{ "conviction", "Conviction", Kind::Aura, 123, 3, 8, false },
	{ "fanaticism", "Fanaticism", Kind::Aura, 122, 3, 8, false },
	{ "holy_shock", "Holy Shock", Kind::Aura, 369, 3, 8, false },
	{ "concentration", "Concentration", Kind::Aura, 113, 3, 6, false },
	{ "vigor", "Vigor", Kind::Aura, 115, 3, 6, false },
	{ "thorns", "Thorns", Kind::Aura, 428, 3, 10, false },
};
constexpr int ModCount = static_cast<int>(sizeof(Mods) / sizeof(Mods[0]));

// Stats
constexpr int StatHp = 6, StatMaxHp = 7, StatLevel = 12, StatDefense = 31, StatPhysRes = 36, StatMagicRes = 37, StatFireRes = 39, StatLightRes = 41,
              StatColdRes = 43, StatLifeSteal = 60, StatVelocity = 67, StatAttackRate = 68, StatRegen = 74, StatGoldFind = 79, StatMagicFind = 80, StatExperience = 85,
              StatPoisonMin = 57, StatPoisonMax = 58, StatPoisonLength = 59;
constexpr int PoisonPerLevel[3] { 2, 4, 6 }, PoisonFrames = 75;

// Per tier values (index = tier - 1).
constexpr int OwnResist[3]   { 50, 75, 100 }; // Fire/Lightning/Cold Enchanted
constexpr int ManaBurnRes[3] { 10, 20, 30 };
constexpr int SpectralRes[3] { 10, 20, 30 };
constexpr int MagicRes[3]    { 20, 40, 60 };
constexpr int StoneDefense[3] { 150, 200, 250 }; // % of defense
constexpr int StonePhys[3]   { 35, 50, 65 };
constexpr int ToughLife[3]   { 50, 100, 150 };
constexpr int LifeSteal[3]   { 5, 10, 15 };
constexpr int RegenPct[3]    { 2, 4, 6 };     // % of life per second
constexpr int AuraPct[3]     { 50, 75, 100 }; // of the game's elite aura level
// Mod constants (monumod.txt rows, the column the game reads: +0x1C).
constexpr int RowMinionAr = 12, RowMinionStrong = 14, RowMinionElemMin = 16, RowMinionElemMax = 19, RowCurse = 34;
constexpr int StrongDamage[3] { 75, 114, 152 }; // row 14: Hell +49% / +75% / +100% damage
constexpr int StrongAr[3]     { 50, 76, 114 };  // row 12: Hell +33% / +50% / +75% attack rating
constexpr int ElemScale[3]    { 100, 150, 200 }; // rows 16-21: 33-50% / 50-75% / 66-100% of base damage
constexpr int CurseLevelPct[3] { 50, 100, 150 }; // Amplify Damage level, % of the game's (monster level / 5 + 1)
constexpr int FastMove[3]     { 75, 100, 125 }; // % run/walk speed (replaces the game's Extra Fast 10-100% by monster)
constexpr int FastAttack[3]   { 0, 0, 10 };   // % attack speed

constexpr int GoldPerPoint = 25, MagicPerPoint = 15, XpPerPoint = 5;

struct Range {
	int minLevel, maxLevel, maxMods, maxTier;
};
constexpr Range Ranges[3] { { 0, 0, 0, 0 }, { 40, 71, 2, 2 }, { 70, 99, 3, 3 } };

// ---- settings ----

struct Settings {
	std::atomic<bool> enabled { true };
	std::atomic<bool> nightmare { true };
	std::atomic<bool> hell { true };
	std::atomic<bool> allowed[ModCount] {};
	std::atomic<bool>  show { true };
	Settings() {
		for (auto& on : allowed) on = true;
	}
} Config;

// ---- rune offerings (the window's Offering tab): each offered rune bans one mod or one monster ----
// The UI thread sets these from the runes in the cells; the game's thread reads them (mods when a game's mods roll,
// monsters when a zone's monsters are picked).
std::atomic<bool>         ModBanned[ModCount] {};
SRWLOCK                   BanLock = SRWLOCK_INIT;
std::vector<std::int16_t> BannedMonsters; // monstats ids (every class with a banned monster's name)

bool MonsterBanned(std::int16_t monster) noexcept {
	AcquireSRWLockShared(&BanLock);
	const bool banned = std::find(BannedMonsters.begin(), BannedMonsters.end(), monster) != BannedMonsters.end();
	ReleaseSRWLockShared(&BanLock);
	return banned;
}

// ---- native layout ----

using Code = std::array<std::uint8_t, 16>;

constexpr std::uint64_t ApplyRva = 0x4885F0;
constexpr Code ApplyBytes { 0x40, 0x55, 0x53, 0x41, 0x57, 0x48, 0x8D, 0xAC, 0x24, 0x70, 0xF9, 0xFF, 0xFF, 0x48, 0x81, 0xEC };
constexpr std::uint64_t DescRva = 0x35B4F0;
constexpr Code DescBytes { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x44, 0x89, 0x44, 0x24, 0x18, 0x55, 0x56, 0x57, 0x48, 0x8B, 0xEC };
constexpr std::uint64_t MonInitCallRva = 0x543789;
constexpr std::uint64_t MonInitRva     = 0x49A7E0;
constexpr std::uint64_t TerrorCheckCallRva = 0x54375B; // call 0x3AF200
constexpr std::uint64_t LevelUpCallRva     = 0x543775; // call 0x49AEB0
constexpr std::uint64_t ConfigAtRva    = 0x35DB10;
constexpr std::uint64_t UModTableRva   = 0x2395FE0;

struct Check {
	std::uint64_t rva;
	std::uint8_t  bytes[8];
};
// First bytes of each game function we call (the stat functions are jumps, checked by opcode only).
constexpr Check Calls[] {
	{ 0x49A7E0, { 0x4D, 0x85, 0xC0, 0x0F, 0x84, 0xEC, 0x02, 0x00 } }, // MonInit
	{ 0x38E310, { 0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B } }, // UModList
	{ 0x38E0E0, { 0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83 } }, // IsSpecial
	{ 0x4983C0, { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74 } }, // UModRecord
	{ 0x4A1E50, { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x54 } }, // UModAllowed
	{ 0x433910, { 0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0x56, 0x41 } }, // AddSkill
	{ 0x438A70, { 0x41, 0x83, 0xF8, 0x05, 0x0F, 0x84, 0x28, 0x02 } }, // UseSkill
	{ 0x2EFC10, { 0x48, 0x85, 0xC9, 0x75, 0x03, 0x33, 0xC0, 0xC3 } }, // RoomLevel
	{ 0x489B70, { 0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83 } }, // LevelTerrorized
	{ 0x48FE80, { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74 } }, // FindUnit
	{ 0x542EA0, { 0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83 } }, // GetLevelInfo
	{ 0x543A40, { 0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83 } }, // SetLevelInfo
	{ 0x3AEFF0, { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83 } }, // BossKind
	{ 0x35DB10, { 0x40, 0x53, 0x57, 0x41, 0x57, 0x48, 0x83, 0xEC } }, // ConfigAt
	{ 0x34B440, { 0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B } }, // UnitRoom
	{ 0x3AF200, { 0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B } }, // TerrorCheck
	{ 0x49AEB0, { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74 } }, // LevelUp
	{ 0x1475050, { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74 } }, // AppendChar (map text)
};
constexpr std::uint64_t GetStatRva = 0x2F5020, SetStatRva = 0x2F7D10; // jmp qword ptr [rip+x]

using ApplyFn         = std::uint64_t (*)(std::uint8_t* game, std::uint8_t* zone, std::uint8_t flag) noexcept;
using DescFn          = std::uint8_t* (*)(const void* zoneLevel, std::uint8_t mode, std::int32_t difficulty) noexcept;
using MonInitFn       = std::uint64_t (*)(std::uint8_t* game, std::uint8_t* unit, void* room, std::uint16_t flags) noexcept;
using UModListFn      = std::uint8_t* (*)(void* unit) noexcept;
using IsSpecialFn     = bool (*)(void* unit, bool any) noexcept;
using UModRecordFn    = void* (*)(std::uint8_t mode, std::int32_t mod) noexcept;
using UModAllowedFn   = std::int32_t (*)(void* unit, void* record, std::int32_t anyVersion) noexcept;
using UModStartFn     = void (*)(void* unit, std::int32_t mod, std::int32_t unique) noexcept;
using AddSkillFn      = void* (*)(void* unit, std::int32_t skill, std::int32_t level, std::int32_t one) noexcept;
using UseSkillFn      = void (*)(void* unit, std::int32_t hand, std::int32_t skill, std::int32_t minusOne) noexcept;
using UnitRoomFn      = void* (*)(void* unit) noexcept;
using RoomLevelFn     = std::int32_t (*)(void* room) noexcept;
using LevelTzFn       = bool (*)(void* game, std::int32_t level) noexcept;
using FindUnitFn      = void* (*)(void* game, std::int32_t type, std::uint32_t id) noexcept;
using LevelInfoFn     = bool (*)(void* unit, void* info) noexcept;
using BossKindFn      = std::int32_t (*)(void* unused, void* unit) noexcept;
using ConfigAtFn      = void* (*)(std::int64_t time, bool* changed) noexcept;
using GetStatFn       = std::int32_t (*)(void* unit, std::int32_t stat, std::uint16_t layer) noexcept;
using SetStatFn       = void (*)(void* unit, std::int32_t stat, std::int32_t value, std::uint16_t layer) noexcept;

const D2RL::PluginContext* Context {};
std::uintptr_t             Base {};
ApplyFn                    Apply {};
DescFn                     Desc {};
MonInitFn                  MonInit {};

template <typename T>
T At(std::uint64_t rva) noexcept {
	return reinterpret_cast<T>(Base + rva);
}

void Log(bool warn, const char* format, ...) noexcept {
	if (!Context) return;
	char    line[1024] {};
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	warn ? Context->LogWarn(line) : Context->LogInfo(line);
}

bool Read(std::uintptr_t address, void* output, std::size_t size) noexcept {
	if (address == 0) return false;
	MEMORY_BASIC_INFORMATION info {};
	if (VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) != sizeof(info) || info.State != MEM_COMMIT) return false;
	constexpr DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
	if (!(info.Protect & readable) || (info.Protect & PAGE_GUARD)) return false;
	const std::uintptr_t end = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
	if (address + size > end) return false;
	std::memcpy(output, reinterpret_cast<const void*>(address), size);
	return true;
}

template <typename T>
T Field(const void* base, std::uintptr_t offset) noexcept {
	T value {};
	std::memcpy(&value, static_cast<const std::uint8_t*>(base) + offset, sizeof(T));
	return value;
}

template <typename T>
void SetField(void* base, std::uintptr_t offset, T value) noexcept {
	std::memcpy(static_cast<std::uint8_t*>(base) + offset, &value, sizeof(T));
}

std::int32_t GetStat(void* unit, int stat) noexcept {
	return At<GetStatFn>(GetStatRva)(unit, stat, 0);
}
// Without the items and skills: what our rewards set.
std::int32_t GetBaseStat(void* unit, int stat) noexcept {
	return At<GetStatFn>(0x2F48C0)(unit, stat, 0);
}
void SetStat(void* unit, int stat, std::int32_t value) noexcept {
	At<SetStatFn>(SetStatRva)(unit, stat, value, 0);
}

// ---- game offsets ----

constexpr std::uintptr_t GameTerrorOn = 0x120, GameClients = 0x138, GameRefLevel = 0x102, GameDifficulty = 0x104, GameMode = 0x106, GameSeed = 0x1A8, GameUMod = 0x1A5C8,
                         GameUModRolled = 0x1A5CC;
constexpr std::uintptr_t ClientNext = 0x628, ClientFlags = 0x4E0, ClientUnit = 0x278, ClientGame = 0x2B0, ClientUnitType = 0x26C, ClientUnitId = 0x270;
constexpr std::uintptr_t ConfigStart = 0x00, ConfigZoneMin = 0x10, ConfigBreakMin = 0x14, ConfigZones = 0x250, ConfigZoneCount = 0x258;
constexpr std::size_t    ZoneSize = 0x3E8, LevelSize = 0x38, DescSize = 0x6F8;
constexpr std::uintptr_t ZoneLevels = 0x88, ZoneLevelCount = 0x90, ZoneLevelCap = 0x98;
constexpr std::uint64_t  NotOnHeap = 0x8000000000000000ull;
constexpr std::uintptr_t DescMax = 0x04, DescXp = 0x10;

// ---- the rolled mods of a game ----

struct Rolled {
	int mod;
	int tier;
};

struct GameMods {
	std::uint8_t*       game = nullptr;
	std::uint64_t       seed = 0;
	int                 difficulty = 0;
	int                 zoneLevel = 0;
	std::atomic<int>    act { 0 }; // Nightmare: the terrorized act (1-5); Hell: 0 (all)
	int                 count = 0;
	Rolled              mods[3] {};
	int                 gold = 0, magic = 0, xp = 0; // % bonuses
	// A superior zone (paid with the 5 Worldstone Shards): one more mod, for the zone's monsters only, and the rewards of all the
	// mods x1.5 for the players in it; twice the density.
	bool                superior = false;
	Rolled              extra {};
	int                 supGold = 0, supMagic = 0, supXp = 0;
	std::atomic<int>    monsters { 0 };
	std::atomic<int>    zoneCount[4] {}; // monsters of the open TZ Plus zone: trash, champions, uniques, minions
	int                 zonesUsed = 0; // TZ Plus zones opened in this game
	void*               portal    = nullptr; // the open zone portal in Harrogath (checked by its id before use)
	int                 safeLevel = 0, safeX = 0, safeY = 0; // the zone's entry portal spot (log only)
	int                 zoneId = 0, level2Id = 0;            // the open zone and its "level 2" (one empty room)
	void*               exitPortal = nullptr;                // a single-level zone's portal to level 2 (its farthest room)
	bool                single = false;
	int                 exitX = 0, exitY = 0; // the zone's exit area (subtiles): the farthest room from the entry, 3 golden chests
	bool                exitDone = false;
	bool                heraldDone = false; // the dungeon's herald (made once a player reaches the dungeon's end)
	void*               heraldRoom = nullptr; // its stairs room (Room2), picked when the first player comes into the dungeon
	std::uint32_t       heraldMissile = 0; // the herald's arrival (the game's herald spawner missile), its unit id
	int                 heraldWait = 0;    // frames until the herald comes out of it
	int                 heraldX = 0, heraldY = 0;
	// A superior zone's second herald: in the outdoor area, at the passage to the exit area (the chests).
	bool                passDone = true;
	int                 passWait = 0, passX = 0, passY = 0;
	std::uint32_t       passMissile = 0;
	std::uint32_t       exitPortalId = 0;
	bool                roranDone = false; // Roran Stronghammer is in Harrogath
	int                 roranTries = 0;
	std::uint32_t       portalId  = 0;
	SRWLOCK             modLock = SRWLOCK_INIT;
	std::unordered_map<void*, std::uint32_t> modded; // monsters given our mods (unit -> unit id): not mercs or summons
	// The open zone's monsters, each counted once (under modLock): id -> kind (0 trash, 1 champion, 2 unique, 3 minion),
	// generated = made by the game, met = came within MeetRadius of a player, killed = met and then died.
	std::unordered_map<std::uint32_t, std::uint8_t> zoneMons;
	std::unordered_map<std::uint32_t, std::uint8_t> zoneMet; // id -> kind | 0x80 once killed
	int                 zoneGen[4] {}, zoneSeen[4] {}, zoneKilled[4] {};
	int                 zoneGenPart[8] {}; // generated per zone level kind (outdoor, dungeon, ...)
	std::unordered_map<int, int> zoneClasses; // monster class -> generated
	std::uint64_t       meetTick = 0;
};

bool Modded(GameMods& g, void* unit) noexcept {
	AcquireSRWLockShared(&g.modLock);
	const auto it = g.modded.find(unit);
	const bool ok = it != g.modded.end() && it->second == Field<std::uint32_t>(unit, 8);
	ReleaseSRWLockShared(&g.modLock);
	return ok;
}

SRWLOCK               Lock = SRWLOCK_INIT;
std::vector<GameMods*> Games; // never freed (a few per session)
GameMods*             Last {};

std::uint64_t Mix(std::uint64_t& state) noexcept {
	std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
	z               = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z               = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}
double Unit(std::uint64_t& state) noexcept {
	return static_cast<double>(Mix(state) >> 11) / 9007199254740992.0;
}
int Grow(double value, std::uint64_t& state) noexcept {
	const int whole = static_cast<int>(std::floor(value));
	return whole + (Unit(state) < value - whole ? 1 : 0);
}

std::string Roman(int tier) {
	return tier == 1 ? "I" : tier == 2 ? "II" : "III";
}

std::string Describe(const GameMods& g) {
	std::string text;
	for (int i = 0; i < g.count; ++i) {
		if (!text.empty()) text += ", ";
		text += std::string(Mods[g.mods[i].mod].name) + " " + Roman(g.mods[i].tier);
	}
	char rewards[160];
	std::snprintf(rewards, sizeof(rewards), "; +%d%% gold find, +%d%% magic find, +%d%% experience", g.gold, g.magic, g.xp);
	return (text.empty() ? std::string("no mods") : text) + rewards;
}

void Roll(GameMods& g) noexcept {
	const Range& range = Ranges[g.difficulty];
	const int    ref   = Field<std::uint8_t>(g.game, GameRefLevel);
	g.zoneLevel        = std::clamp(ref == 0xFF ? range.minLevel : ref + 2, range.minLevel, range.maxLevel);
	const double p     = static_cast<double>(g.zoneLevel - range.minLevel) / (range.maxLevel - range.minLevel);
	std::uint64_t state = g.seed ^ (static_cast<std::uint64_t>(std::time(nullptr)) << 20) ^ reinterpret_cast<std::uintptr_t>(g.game);
	const int     want  = std::clamp(Grow(1.0 + (range.maxMods - 1) * p, state), 1, range.maxMods);
	bool          taken[ModCount] {};
	bool          aura = false;
	g.count            = 0;
	while (g.count < want) {
		int total = 0;
		for (int m = 0; m < ModCount; ++m)
			if (!taken[m] && Config.allowed[m] && !ModBanned[m] && !(aura && Mods[m].kind == Kind::Aura)) total += Mods[m].weight;
		if (total <= 0) break;
		int pick = static_cast<int>(Mix(state) % static_cast<std::uint64_t>(total));
		int chosen = -1;
		for (int m = 0; m < ModCount; ++m) {
			if (taken[m] || !Config.allowed[m] || ModBanned[m] || (aura && Mods[m].kind == Kind::Aura)) continue;
			if (pick < Mods[m].weight) {
				chosen = m;
				break;
			}
			pick -= Mods[m].weight;
		}
		if (chosen < 0) break;
		taken[chosen] = true;
		aura |= Mods[chosen].kind == Kind::Aura;
		const int tier          = std::clamp(Grow(1.0 + (range.maxTier - 1) * p, state), 1, range.maxTier);
		g.mods[g.count++]       = { chosen, tier };
	}
	int gold = 0, magic = 0, xp = 0;
	for (int i = 0; i < g.count; ++i) {
		gold += g.mods[i].tier;
		magic += std::max(0, g.mods[i].tier - 1);
		xp += std::max(0, g.mods[i].tier - 2);
	}
	g.gold  = gold * GoldPerPoint;
	g.magic = magic * MagicPerPoint;
	g.xp    = xp * XpPerPoint;
}

// A superior zone: one more mod (none of the game's, at most one aura), its tier as Roll's; the rewards of all the mods x1.5.
constexpr int SuperiorRewardPct = 150, SuperiorDensityPct = 200;
void RollSuperior(GameMods& g) noexcept {
	const Range& range = Ranges[g.difficulty];
	const double p     = static_cast<double>(g.zoneLevel - range.minLevel) / (range.maxLevel - range.minLevel);
	std::uint64_t state = g.seed ^ 0x5EB10E5ull ^ (static_cast<std::uint64_t>(std::time(nullptr)) << 24);
	bool taken[ModCount] {}, aura = false;
	for (int i = 0; i < g.count; ++i) taken[g.mods[i].mod] = true, aura |= Mods[g.mods[i].mod].kind == Kind::Aura;
	const auto ok = [&](int m) { return !taken[m] && Config.allowed[m] && !ModBanned[m] && !(aura && Mods[m].kind == Kind::Aura); };
	int total = 0;
	for (int m = 0; m < ModCount; ++m)
		if (ok(m)) total += Mods[m].weight;
	g.superior = total > 0;
	if (!g.superior) return;
	int pick = static_cast<int>(Mix(state) % static_cast<std::uint64_t>(total));
	for (int m = 0; m < ModCount; ++m) {
		if (!ok(m)) continue;
		if (pick < Mods[m].weight) {
			g.extra = { m, std::clamp(Grow(1.0 + (range.maxTier - 1) * p, state), 1, range.maxTier) };
			break;
		}
		pick -= Mods[m].weight;
	}
	int gold = g.extra.tier, magic = std::max(0, g.extra.tier - 1), xp = std::max(0, g.extra.tier - 2);
	for (int i = 0; i < g.count; ++i) gold += g.mods[i].tier, magic += std::max(0, g.mods[i].tier - 1), xp += std::max(0, g.mods[i].tier - 2);
	g.supGold = gold * GoldPerPoint * SuperiorRewardPct / 100, g.supMagic = magic * MagicPerPoint * SuperiorRewardPct / 100, g.supXp = xp * XpPerPoint * SuperiorRewardPct / 100;
}

GameMods* Find(const std::uint8_t* game) noexcept {
	// By the game's memory and difficulty (its seed at +0x1A8 is the game's random state, it changes).
	// Forgotten when the local player leaves a game (OnGameplayEvent).
	for (GameMods* g : Games)
		if (g->game == game && g->difficulty == Field<std::uint8_t>(game, GameDifficulty)) return g;
	return nullptr;
}

GameMods* ModsFor(std::uint8_t* game, int difficulty) noexcept {
	AcquireSRWLockExclusive(&Lock);
	GameMods* g = Find(game);
	if (!g) {
		for (auto it = Games.begin(); it != Games.end();) // the same game memory reused by a new game
			if ((*it)->game == game) it = Games.erase(it);
			else ++it;
		g             = new GameMods();
		g->game       = game;
		g->seed       = Field<std::uint64_t>(game, GameSeed);
		g->difficulty = difficulty;
		Roll(*g);
		Games.push_back(g);
		if (Games.size() > 64) Games.erase(Games.begin());
		Log(false, "%s game, terror zone level %d: %s", difficulty == 2 ? "Hell" : "Nightmare", g->zoneLevel, Describe(*g).c_str());
	}
	Last = g;
	ReleaseSRWLockExclusive(&Lock);
	return g;
}

GameMods* ModsOf(const std::uint8_t* game) noexcept {
	AcquireSRWLockShared(&Lock);
	GameMods* g = Find(game);
	ReleaseSRWLockShared(&Lock);
	return g;
}

bool InZoneLevel(void* unit) noexcept;

// A mod's tier in this game; a superior zone's own mod counts for a unit in the zone (or with no unit: the game's shared rows).
int TierOf(const GameMods& g, int id, Kind kind = Kind::UMod, void* unit = nullptr) noexcept {
	for (int i = 0; i < g.count; ++i)
		if (Mods[g.mods[i].mod].kind == kind && Mods[g.mods[i].mod].id == id) return g.mods[i].tier;
	if (g.superior && Mods[g.extra.mod].kind == kind && Mods[g.extra.mod].id == id && (!unit || InZoneLevel(unit))) return g.extra.tier;
	return 0;
}

// ---- mod constants (shared game data, set for each game's difficulty when it starts) ----

struct Saved {
	std::uint8_t  mode;
	int           row;
	std::int32_t  value;
};
std::vector<Saved> Originals;

std::int32_t* RowValue(std::uint8_t mode, int row) noexcept {
	auto* record = static_cast<std::uint8_t*>(At<UModRecordFn>(0x4983C0)(mode, row));
	return record ? reinterpret_cast<std::int32_t*>(record + 0x1C) : nullptr;
}

std::int32_t Original(std::uint8_t mode, int row) noexcept {
	for (const Saved& s : Originals)
		if (s.mode == mode && s.row == row) return s.value;
	std::int32_t* value = RowValue(mode, row);
	if (!value) return -1;
	Originals.push_back({ mode, row, *value });
	return *value;
}

void SetRow(std::uint8_t mode, int row, std::int32_t value) noexcept {
	if (Original(mode, row) < 0) return;
	if (std::int32_t* at = RowValue(mode, row)) *at = value;
}

void SetConstants(const GameMods& g, std::uint8_t mode) noexcept {
	const int strong = TierOf(g, 5);
	SetRow(mode, RowMinionStrong, strong ? StrongDamage[strong - 1] : Original(mode, RowMinionStrong));
	SetRow(mode, RowMinionAr, strong ? StrongAr[strong - 1] : Original(mode, RowMinionAr));
	int elem = 0;
	for (const int id : { 9, 17, 18, 25 }) elem = std::max(elem, TierOf(g, id));
	for (const int row : { RowMinionElemMin + g.difficulty, RowMinionElemMax + g.difficulty }) {
		const std::int32_t base = Original(mode, row);
		SetRow(mode, row, elem ? base * ElemScale[elem - 1] / 100 : base);
	}
	SetRow(mode, RowCurse, Original(mode, RowCurse)); // the game's chance; the tier scales the curse level (HookCurse)
}

// Back to the game's values (a game without TZ Plus).
void RestoreConstants() noexcept {
	for (const Saved& saved : Originals)
		if (std::int32_t* at = RowValue(saved.mode, saved.row)) *at = saved.value;
}

// ---- the terrorized levels ----

constexpr int Act1[] { 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39 };
constexpr int Act2[] { 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74 };
constexpr int Act3[] { 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 98, 99, 100, 101, 102 };
constexpr int Act4[] { 104, 105, 106, 107, 108 };
constexpr int Act5[] { 110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132 };

struct ActLevels {
	const int* ids;
	int        count;
};
constexpr ActLevels Acts[5] { { Act1, 38 }, { Act2, 34 }, { Act3, 27 }, { Act4, 5 }, { Act5, 22 } };

// TZ Plus zones (see "TZ Plus zones" below): hidden act 5 levels added after the game's own, always terrorized.
std::atomic<int> ZoneBase { 0 }; // the first one's level id (the game's level count), 0 = none
constexpr int    ZoneSlots = 10; // ZoneParts levels a zone; 0.0.118: two zones taken in turn (the last one unloads while the next is played; 0.0.111 had one)
// A zone's levels: its outdoor area, its dungeon, the dungeon's down stairs stand-in (sends you back outdoors), and two small
// outdoor areas joined to the outdoor one by the game's own passages: the entry (where the portal arrives) and the exit (chests).
constexpr int    ZoneParts = 5, KindMain = 0, KindDungeon = 1, KindStandIn = 2, KindEntry = 3, KindExit = 4;
constexpr int    MainWidth = 80, MainHeight = 40; // tiles, the outdoor area: 80 west-east (entry and exit on its short sides) x 40
constexpr int    PassageInset = 3; // tiles: a superior zone's passage herald, inside the outdoor area from the exit area
constexpr int    SmallArea = 24; // tiles, the entry and exit areas' size (levels come in 8-tile cells; border pieces that don't fit are skipped, HookBorderPlace)
thread_local int  BuildingKind = -1;   // the kind of zone level being built (outdoor build steps skipped for the small areas)
thread_local bool OwnObject    = false; // our own objects (golden chests), let through the small areas' object block
using GetLevelFn  = void* (*)(std::uint8_t mode, void* drlg, int level) noexcept; // D2R+0x3267C0: the act's level (made if new)
using BuildLevelFn = std::uint64_t (*)(std::uint8_t mode, void* level) noexcept;  // D2R+0x3271C0: builds a level's rooms
// 0.0.116: the way a zone runs, rolled when its portal opens: 0 west to east (entry west, exit east), 1 east to west, 2 north to
// south, 3 south to north. The outdoor area is MainWidth long that way, MainHeight across.
std::atomic<int> ZoneDir[ZoneSlots / ZoneParts] {};
constexpr const char* DirNames[4] { "west to east", "east to west", "north to south", "south to north" };
int  DirOf(int id) noexcept;
void DirStep(int dir, int& fx, int& fy) noexcept { fx = dir == 0 ? 1 : dir == 1 ? -1 : 0, fy = dir == 2 ? 1 : dir == 3 ? -1 : 0; }
std::atomic<std::uint32_t> ZoneSeed[ZoneSlots] {}; // each zone's layout seed, rolled when its portal opens (server and client build the same map)
std::atomic<int> ZoneTemplate[ZoneSlots] {}; // the template of each zone (0 = none, level 2s too): its stairs rooms (HookMazeBuild)
std::atomic<std::uint32_t> ZoneEntryBit[ZoneSlots] {}; // Room2 +0x50 flag of each zone's entry stairs room (0x10 << the template's Vis index)
std::atomic<bool> ZoneSingle[ZoneSlots] {};
std::atomic<bool> ZoneStandIn[ZoneSlots] {}; // arriving there sends you to Harrogath (the dungeon's down stairs)
// A zone's monsters, picked once for every bank (each bank's own pool differs, so picking per bank gave each its own monsters).
std::int16_t ForcedPicks[32] {};
int          ForcedCount = 0;
struct ZoneLink {
	std::int32_t from, to; // a template Vis target and what our copy's stairs lead to instead
}; // the template has one stairs room only: level 2 is reached by a portal in the farthest room
// Monsters made too close to a zone's entry portal, moved away on the next game frame (HookFrameCall).
struct SafeMove {
	std::uint8_t* game;
	void*         unit;
	std::uint32_t id;
};
SRWLOCK               SafeLock = SRWLOCK_INIT;
std::vector<SafeMove> SafeQueue;

struct BuiltZone {
	const void* real;
	const void* config;
	int         act; // 0 = every act
	void*       zone;
};
std::vector<BuiltZone> Built; // never freed: a game may keep reading one

// The config's zone level entry for a level id (each one carries its own settings).
const std::uint8_t* EntryFor(const void* config, int level) noexcept {
	if (!config) return nullptr;
	const auto*         zones = Field<const std::uint8_t*>(config, ConfigZones);
	const std::uint64_t count = Field<std::uint64_t>(config, ConfigZoneCount);
	if (!zones || count > 512) return nullptr;
	for (std::uint64_t z = 0; z < count; ++z) {
		const std::uint8_t* zone   = zones + z * ZoneSize;
		const auto*         levels = Field<const std::uint8_t*>(zone, ZoneLevels);
		const std::uint64_t n      = Field<std::uint64_t>(zone, ZoneLevelCount);
		if (!levels || n > 64) continue;
		for (std::uint64_t l = 0; l < n; ++l)
			if (Field<std::int32_t>(levels + l * LevelSize, 0) == level) return levels + l * LevelSize;
	}
	return nullptr;
}

std::int64_t SlotOf(const void* config, std::int64_t now) noexcept {
	if (!config) return now / 1800;
	const std::int64_t start  = Field<std::int64_t>(config, ConfigStart);
	const std::int64_t period = (static_cast<std::int64_t>(Field<std::int32_t>(config, ConfigZoneMin)) + Field<std::int32_t>(config, ConfigBreakMin)) * 60;
	if (period <= 0 || now < start) return now / 1800;
	return (now - start) / period;
}

void* BuildZone(const std::uint8_t* real, const void* config, int act) noexcept {
	for (const BuiltZone& b : Built)
		if (b.real == real && b.config == config && b.act == act) return b.zone;
	const auto*         realLevels = Field<const std::uint8_t*>(real, ZoneLevels);
	const std::uint64_t realCount  = Field<std::uint64_t>(real, ZoneLevelCount);
	if (!realLevels || realCount == 0 || realCount > 64) return nullptr;
	std::uint64_t total = 0;
	for (int a = 0; a < 5; ++a)
		if (act == 0 || act == a + 1) total += static_cast<std::uint64_t>(Acts[a].count);
	const int zoneBase = ZoneBase.load();
	if (zoneBase > 0) total += ZoneSlots;
	auto* zone   = static_cast<std::uint8_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ZoneSize));
	auto* levels = static_cast<std::uint8_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total * LevelSize));
	if (!zone || !levels) return nullptr;
	std::memcpy(zone, real, ZoneSize);
	std::uint64_t at = 0;
	for (int a = 0; a < 5; ++a) {
		if (act != 0 && act != a + 1) continue;
		for (int i = 0; i < Acts[a].count; ++i) {
			const int           id    = Acts[a].ids[i];
			const std::uint8_t* entry = EntryFor(config, id);
			std::memcpy(levels + at * LevelSize, entry ? entry : realLevels, LevelSize);
			SetField<std::int32_t>(levels + at * LevelSize, 0, id);
			++at;
		}
	}
	for (int i = 0; zoneBase > 0 && i < ZoneSlots; ++i, ++at) {
		std::memcpy(levels + at * LevelSize, realLevels, LevelSize);
		SetField<std::int32_t>(levels + at * LevelSize, 0, zoneBase + i);
	}
	SetField<void*>(zone, ZoneLevels, levels);
	SetField<std::uint64_t>(zone, ZoneLevelCount, total);
	SetField<std::uint64_t>(zone, ZoneLevelCap, total | NotOnHeap);
	Built.push_back({ real, config, act, zone });
	return zone;
}

// ---- level settings while a zone is applied (max level 99 in Hell, experience) ----

struct Override {
	std::atomic<DWORD> thread { 0 };
	int                maxLevel = 0;
	int                xp       = 0;
} Applying;

struct DescCopy {
	const std::uint8_t* real;
	int                 maxLevel, xp;
	std::uint8_t*       copy;
};
std::vector<DescCopy> Descs; // never freed

std::uint8_t* HookDesc(const void* zoneLevel, std::uint8_t mode, std::int32_t difficulty) noexcept {
	std::uint8_t* desc = Desc(zoneLevel, mode, difficulty);
	if (!desc || Applying.thread.load(std::memory_order_relaxed) != GetCurrentThreadId()) return desc;
	const int maxLevel = Applying.maxLevel ? Applying.maxLevel : Field<std::int32_t>(desc, DescMax);
	const int xp       = Field<std::int32_t>(desc, DescXp) + Applying.xp;
	for (const DescCopy& d : Descs)
		if (d.real == desc && d.maxLevel == maxLevel && d.xp == xp) return d.copy;
	auto* copy = static_cast<std::uint8_t*>(HeapAlloc(GetProcessHeap(), 0, DescSize));
	if (!copy) return desc;
	std::memcpy(copy, desc, DescSize);
	SetField<std::int32_t>(copy, DescMax, maxLevel);
	SetField<std::int32_t>(copy, DescXp, xp);
	Descs.push_back({ desc, maxLevel, xp, copy });
	return copy;
}

// ---- rewards (gold find and magic find on the players of the game; not saved with the character) ----

void* ClientUnitOf(const std::uint8_t* client) noexcept {
	if (Field<std::uint32_t>(client, ClientFlags) & 1) return Field<void*>(client, ClientUnit);
	if (!Field<void*>(client, ClientUnit)) return nullptr;
	void* game = Field<void*>(client, ClientGame);
	if (!game) return nullptr;
	return At<FindUnitFn>(0x48FE80)(game, Field<std::int32_t>(client, ClientUnitType), Field<std::uint32_t>(client, ClientUnitId));
}

// level < 0: every player. Else only the players in that level.
int RewardLogs = 0; // reward diagnostics, per game

int GiveRewards(std::uint8_t* game, const GameMods& g, bool on, int level = -1) noexcept {
	int players = 0, given = 0;
	for (auto* client = Field<std::uint8_t*>(game, GameClients); client && players < 64; client = Field<std::uint8_t*>(client, ClientNext), ++players) {
		void* unit = ClientUnitOf(client);
		if (RewardLogs < 2)
			++RewardLogs, Log(false, "rewards: client %p (state %u, flags 0x%X) -> player %p", client, Field<std::uint32_t>(client, 4),
			                  Field<std::uint32_t>(client, ClientFlags), unit);
		if (!unit) continue;
		if (level >= 0) {
			void* room = At<UnitRoomFn>(0x34B440)(unit);
			if (!room || At<RoomLevelFn>(0x2EFC10)(room) != level) continue;
		}
		const bool         sup  = g.superior && InZoneLevel(unit);
		const std::int32_t gold = on ? (sup ? g.supGold : g.gold) : 0, magic = on ? (sup ? g.supMagic : g.magic) : 0, xpBonus = on ? (sup ? g.supXp : g.xp) : 0;
		const std::int32_t gold0 = GetBaseStat(unit, StatGoldFind), magic0 = GetBaseStat(unit, StatMagicFind);
		const std::int32_t total0 = GetStat(unit, StatGoldFind), totalMagic0 = GetStat(unit, StatMagicFind);
		if (gold0 != gold) SetStat(unit, StatGoldFind, gold);
		if (magic0 != magic) SetStat(unit, StatMagicFind, magic);
		if (GetBaseStat(unit, StatExperience) != xpBonus) SetStat(unit, StatExperience, xpBonus);
		if ((gold0 != gold || magic0 != magic) && RewardLogs < 24)
			++RewardLogs, Log(false, "rewards on server player %p: gold find %d -> %d (bonus %d -> %d), magic find %d -> %d (bonus %d -> %d)", unit, total0,
			                  GetStat(unit, StatGoldFind), gold0, gold, totalMagic0, GetStat(unit, StatMagicFind), magic0, magic);
		++given;
	}
	return given;
}

// ---- applying a zone to a game ----

std::uint64_t HookApply(std::uint8_t* game, std::uint8_t* zone, std::uint8_t flag) noexcept {
	if (!game || !zone || !flag || !Config.enabled.load(std::memory_order_relaxed)) return Apply(game, zone, flag);
	const int          difficulty = Field<std::uint8_t>(game, GameDifficulty);
	const std::uint8_t mode       = Field<std::uint8_t>(game, GameMode);
	if (mode < 2 || difficulty < 1 || difficulty > 2 || (difficulty == 1 && !Config.nightmare) || (difficulty == 2 && !Config.hell)) return Apply(game, zone, flag);
	// Terror zones turned off for this game (the game's own setting, checked first thing in Apply).
	if (Field<std::int32_t>(game, GameTerrorOn) == 0) return Apply(game, zone, flag);

	const std::int64_t now     = static_cast<std::int64_t>(std::time(nullptr));
	bool               changed = false;
	const void*        config  = At<ConfigAtFn>(ConfigAtRva)(now, &changed);
	const int          act     = difficulty == 2 ? 0 : static_cast<int>(SlotOf(config, now) % 5) + 1;
	void*              ours    = BuildZone(zone, config, act);
	GameMods*          g       = ModsFor(game, difficulty);
	g->act.store(act);

	// No game mod: ours replace it, and it must not roll again on rotation.
	SetField<std::int32_t>(game, GameUMod, 0);
	SetField<std::uint8_t>(game, GameUModRolled, 1);

	Applying.maxLevel = Ranges[difficulty].maxLevel;
	Applying.xp       = 0; // the experience bonus is a player stat (see GiveRewards)
	Applying.thread.store(GetCurrentThreadId());
	const std::uint64_t result = Apply(game, static_cast<std::uint8_t*>(ours ? ours : zone), flag);
	Applying.thread.store(0);
	// The game may still refuse terror zones (its other checks: quests, game type). Then no TZ Plus either.
	const auto* used = static_cast<const std::uint8_t*>(ours ? ours : zone);
	const auto* levels = Field<const std::uint8_t*>(used, 0x88);
	const int   first  = levels && Field<std::uint64_t>(used, 0x90) ? Field<std::int32_t>(levels, 0) : 0;
	if (first > 0 && !At<LevelTzFn>(0x489B70)(game, first)) {
		GiveRewards(game, *g, false);
		RestoreConstants();
		AcquireSRWLockExclusive(&Lock);
		for (auto it = Games.begin(); it != Games.end(); ++it)
			if (*it == g) {
				Games.erase(it);
				break;
			}
		if (Last == g) Last = nullptr;
		ReleaseSRWLockExclusive(&Lock);
		Log(false, "terror zones are off in this game: no TZ Plus mods or rewards");
		return result;
	}
	SetConstants(*g, mode);
	// Hell: every level counts. Nightmare: set as the players reach a level (see AddMods).
	// At game creation the player may not be in yet: AddMods gives them again.
	const int players = GiveRewards(game, *g, difficulty == 2);
	if (RewardLogs < 24) ++RewardLogs, Log(false, "rewards at zone change: %d player(s) found", players);
	return result;
}

// The 30 minute rotation (the broadcast threads D2R+0x405B30 and 0x4073C0, for each game: 0x488DF0 (game, 1) clears its terror
// zone, 0x488C70 (game) checks terror zones are on, then the new zone is applied and 0x4F22C0 tells the players). In a TZ Plus
// Hell game every level stays terrorized: the rotation is skipped there (no "terror has spread" message every half hour).
constexpr std::uint64_t RotationClearCalls[2] { 0x405CCD, 0x4074DD }, RotationCheckCalls[2] { 0x405CD5, 0x4074E5 };
constexpr std::uint64_t RotationClearRva = 0x488DF0, RotationCheckRva = 0x488C70;
thread_local const void* SkipRotation = nullptr;
std::atomic<int>         RotationLogs { 0 };
bool HellTzPlus(const std::uint8_t* game) noexcept {
	return game && Config.enabled.load(std::memory_order_relaxed) && Config.hell && Field<std::uint8_t>(game, GameDifficulty) == 2 && Field<std::uint8_t>(game, GameMode) >= 2 &&
	       ModsOf(game);
}
void HookRotationClear(std::uint8_t* game, std::uint8_t flag) noexcept {
	if (HellTzPlus(game)) {
		SkipRotation = game;
		if (RotationLogs.fetch_add(1, std::memory_order_relaxed) < 10) Log(false, "rotation skipped in a Hell game: every level stays terrorized");
		return;
	}
	At<void (*)(std::uint8_t*, std::uint8_t) noexcept>(RotationClearRva)(game, flag);
}
std::uint8_t HookRotationCheck(std::uint8_t* game) noexcept {
	if (game && SkipRotation == game) {
		SkipRotation = nullptr;
		return 0;
	}
	return At<std::uint8_t (*)(std::uint8_t*) noexcept>(RotationCheckRva)(game);
}

// ---- monsters ----

constexpr int Resists[] { StatFireRes, StatLightRes, StatColdRes };

void ApplyUMod(void* unit, std::uint8_t mode, int id, int tier, bool elite) noexcept {
	std::uint8_t* list = At<UModListFn>(0x38E310)(unit);
	if (!list) return;
	int slot = -1;
	for (int i = 0; i < 9; ++i) {
		if (list[i] == id) return; // already has it
		if (list[i] == 0 && slot < 0) slot = i;
	}
	if (slot < 0) return;
	void* record = At<UModRecordFn>(0x4983C0)(mode, id);
	// Multiple Shots: the game's check keeps normal monsters out; ours may have it (it acts on their missiles only).
	if (!record || (id != 29 && !At<UModAllowedFn>(0x4A1E50)(unit, record, 1))) return;

	int before[6] {};
	constexpr int watched[6] { StatFireRes, StatLightRes, StatColdRes, StatMagicRes, StatPhysRes, StatDefense };
	for (int i = 0; i < 6; ++i) before[i] = GetStat(unit, watched[i]);
	const int velocityBefore = GetStat(unit, StatVelocity), attackBefore = GetStat(unit, StatAttackRate);

	list[slot] = static_cast<std::uint8_t>(id);
	const auto start = *reinterpret_cast<UModStartFn*>(Base + UModTableRva + static_cast<std::uint64_t>(id) * 8);
	// Teleportation only gives the teleport skill to "unique" monsters (its start skips the others).
	if (start) start(unit, id, elite || id == 26 ? 1 : 0);

	// Resist mods: our values replace the game's (no limit on new immunities).
	const int t = tier - 1;
	switch (id) {
	case 9: SetStat(unit, StatFireRes, before[0] + OwnResist[t]); break;
	case 17: SetStat(unit, StatLightRes, before[1] + OwnResist[t]); break;
	case 18: SetStat(unit, StatColdRes, before[2] + OwnResist[t]); break;
	case 25: SetStat(unit, StatMagicRes, before[3] + ManaBurnRes[t]); break;
	case 27:
		for (int i = 0; i < 3; ++i) SetStat(unit, Resists[i], before[i] + SpectralRes[t]);
		break;
	case 8:
		for (int i = 0; i < 3; ++i) SetStat(unit, Resists[i], before[i] + MagicRes[t]);
		break;
	case 6:
		SetStat(unit, StatVelocity, velocityBefore + FastMove[t]); // ours replaces the game's (2048 / MonStats velocity - 128, 10-100)
		SetStat(unit, StatAttackRate, attackBefore + FastAttack[t]);
		break;
	case 28:
		SetStat(unit, StatDefense, before[5] * StoneDefense[t] / 100);
		SetStat(unit, StatPhysRes, before[4] + StonePhys[t]);
		break;
	default: break;
	}
}

void ApplyAura(void* unit, const Mod& mod, int tier) noexcept {
	if (std::uint8_t* list = At<UModListFn>(0x38E310)(unit))
		for (int i = 0; i < 9; ++i)
			if (list[i] == 30) return; // has an aura of its own
	const int level = std::clamp(std::max(1, GetStat(unit, StatLevel)) / mod.divisor * AuraPct[tier - 1] / 100, 1, 99);
	At<AddSkillFn>(0x433910)(unit, mod.id, level, 1);
	At<UseSkillFn>(0x438A70)(unit, 0, mod.id, -1);
}

void CapLevel(void* unit) noexcept {
	const int level = GetStat(unit, StatLevel);
	if (level <= 99) return;
	alignas(16) std::uint8_t info[0x40] {};
	if (At<LevelInfoFn>(0x542EA0)(unit, info)) {
		SetField<std::int32_t>(info, 0x18, Field<std::int32_t>(info, 0x18) + (99 - level));
		At<LevelInfoFn>(0x543A40)(unit, info);
	}
	SetStat(unit, StatLevel, 99);
}

int  Traced = 0; // monsters logged so far (the first few of each game, to check the mods land)
const std::uint8_t* TracedGame {};

void Trace(const char* format, ...) noexcept {
	char    line[512] {};
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	Log(false, "%s", line);
}

// Every monster, once, at the end of its creation (where the game checks for its terror zone mod).
// Zone statistics, written when the zone portal closes: monster type flags (MonsterData +0x1A: 0x2 superunique,
// 0x4 champion, 0x8 unique, 0x10 minion) and the rooms the monsters spawned in. Room1 +0x18 = Room2, Room2 +0x90 = level.
struct ZoneStats {
	int                                  level = 0;
	std::map<std::uint16_t, int>         types;
	std::vector<std::uint8_t*>           rooms; // Room2s
	std::uint8_t*                        drlgLevel = nullptr;
};
SRWLOCK   StatsLock = SRWLOCK_INIT;
ZoneStats Stats;

std::string Hex(const std::uint8_t* p, std::size_t n) {
	std::string out;
	char        b[12];
	for (std::size_t i = 0; i < n; i += 4) {
		std::snprintf(b, sizeof(b), "%s%08X", i % 32 ? " " : (i ? " | " : ""), Field<std::uint32_t>(p, i));
		out += b;
	}
	return out;
}

void NoteZoneMonster(int level, std::uint16_t type, void* room) noexcept {
	AcquireSRWLockExclusive(&StatsLock);
	try {
		if (Stats.level != level) Stats = {}, Stats.level = level;
		++Stats.types[type];
		auto* room2 = room ? Field<std::uint8_t*>(room, 0x18) : nullptr;
		if (room2 && std::find(Stats.rooms.begin(), Stats.rooms.end(), room2) == Stats.rooms.end()) {
			Stats.rooms.push_back(room2);
			if (!Stats.drlgLevel) Stats.drlgLevel = Field<std::uint8_t*>(room2, 0x90);
			if (Stats.rooms.size() <= 4) Log(false, "zone level %d room2 %p: %s", level, room2, Hex(room2, 0xC0).c_str());
			if (Stats.rooms.size() == 1 && Stats.drlgLevel) Log(false, "zone level %d drlg level %p: %s", level, Stats.drlgLevel, Hex(Stats.drlgLevel, 0x240).c_str());
		}
	} catch (...) {}
	ReleaseSRWLockExclusive(&StatsLock);
}

constexpr int MeetRadius = 30; // subtiles (2/3 yard each): about the screen around you

void WriteZoneStats(GameMods& g, bool floor) noexcept {
	AcquireSRWLockExclusive(&StatsLock);
	try {
		if (Stats.level) {
			std::string types;
			for (const auto& [t, n] : Stats.types) {
				char item[32];
				std::snprintf(item, sizeof(item), "%s0x%X x%d", types.empty() ? "" : ", ", t, n);
				types += item;
			}
			AcquireSRWLockShared(&g.modLock);
			const auto line = [](const char* what, const int (&n)[4]) {
				Log(false, "  %s: %d monsters: %d trash, %d champions, %d uniques, %d minions", what, n[0] + n[1] + n[2] + n[3], n[0], n[1], n[2], n[3]);
			};
			Log(false, "zone level %d final stats (each monster once; met = came within %d yards of you):", Stats.level, MeetRadius * 2 / 3);
			line("generated", g.zoneGen);
			Log(false, "  generated by area: outdoor %d, dungeon %d", g.zoneGenPart[KindMain], g.zoneGenPart[KindDungeon]);
			line("met", g.zoneSeen);
			line("killed", g.zoneKilled);
			{
				std::vector<std::pair<int, int>> classes(g.zoneClasses.begin(), g.zoneClasses.end());
				std::sort(classes.begin(), classes.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
				std::string text;
				for (const auto& [c, n] : classes) text += (text.empty() ? "" : ", ") + std::to_string(c) + " x" + std::to_string(n);
				Log(false, "  generated by monster class: %s", text.c_str());
			}
			ReleaseSRWLockShared(&g.modLock);
			Log(false, "zone level %d: type flags [%s]; %zu rooms with monsters", Stats.level, types.c_str(), Stats.rooms.size());
			if (std::uint8_t* level = floor ? Stats.drlgLevel : nullptr) {
				int rooms = 0;
				long long tiles = 0;
				std::string sizes;
				for (auto* r = Field<std::uint8_t*>(level, 0x10); r && rooms < 4096; r = Field<std::uint8_t*>(r, 0x48), ++rooms) {
					const int w = Field<std::int32_t>(r, 0x68), h = Field<std::int32_t>(r, 0x6C);
					tiles += static_cast<long long>(w) * h;
					if (rooms < 64) {
						char item[48];
						if (const std::uint32_t vis = Field<std::uint32_t>(r, 0x50) & 0xFF0)
							std::snprintf(item, sizeof(item), "%s%dx%d@%d,%d(stairs 0x%X)", sizes.empty() ? "" : " ", w, h, Field<std::int32_t>(r, 0x60), Field<std::int32_t>(r, 0x64), vis);
						else std::snprintf(item, sizeof(item), "%s%dx%d", sizes.empty() ? "" : " ", w, h);
						sizes += item;
					}
				}
				Log(false, "zone level %d floor: %d rooms (level says %d), %lld tiles = %lld subtiles; level box %dx%d tiles at %d,%d; rooms [%s]", Stats.level, rooms,
				    Field<std::int32_t>(level, 8), tiles, tiles * 25, Field<std::int32_t>(level, 0x2C), Field<std::int32_t>(level, 0x30), Field<std::int32_t>(level, 0x24),
				    Field<std::int32_t>(level, 0x28), sizes.c_str());
			}
		}
		Stats = {};
	} catch (...) {}
	ReleaseSRWLockExclusive(&StatsLock);
}

int  LevelListHas(int mode, int level, int monster, std::string& list) noexcept; // 1 yes, 0 no, -1 unknown (zones section)
std::atomic<int> VanillaSpawnLogs { 0 };

void ApplyMods(std::uint8_t* game, void* unit, void* room) noexcept {
	if (!game || !unit || !Config.enabled.load(std::memory_order_relaxed)) return;
	static int entries = 0; // first calls logged, to see where it stops
	const bool first = entries < 3;
	if (first) ++entries;
	GameMods* g = ModsOf(game);
	if (!g) {
		// Not the game pointer we saw in Apply: one game at a time here, so take the last one of that difficulty.
		AcquireSRWLockExclusive(&Lock);
		if (Last && Last->difficulty == Field<std::uint8_t>(game, GameDifficulty)) {
			if (first) Log(false, "monster init: game %p not seen in Apply (that was %p), using its mods", game, Last->game);
			Last->game = game;
			g          = Last;
		}
		ReleaseSRWLockExclusive(&Lock);
	}
	if (!g) {
		if (first) Log(false, "monster init: no TZ Plus game for %p (difficulty %d)", game, Field<std::uint8_t>(game, GameDifficulty));
		return;
	}
	if (!room) room = At<UnitRoomFn>(0x34B440)(unit);
	const int level = room ? At<RoomLevelFn>(0x2EFC10)(room) : 0;
	if (level <= 0) {
		if (first) Log(false, "monster init: no level (room %p)", room);
		return;
	}
	const bool terrorized = At<LevelTzFn>(0x489B70)(game, level);
	// Hell: game-wide. Nightmare: only one act is terrorized, so the rewards follow the level the players are in
	// (monsters, town people included, are created as a player reaches a level).
	const int players = GiveRewards(game, *g, g->difficulty == 2 || terrorized, g->difficulty == 2 ? -1 : level);
	if (first) Log(false, "monster init: level %d, terrorized %d, rewards on %d player(s)", level, terrorized ? 1 : 0, players);
	static int quiet = 0; // monsters outside terror zones logged so far
	static int tracedElites = 0;
	if (TracedGame != game) TracedGame = game, Traced = 0, quiet = 0, tracedElites = 0;
	bool trace = Traced < 25;
	if (!terrorized) {
		if (quiet < 5) ++quiet, Trace("monster in level %d: not terrorized, no mods", level);
		return;
	}
	auto*              data  = Field<std::uint8_t*>(unit, 0x10); // MonsterData
	const std::uint16_t type = data ? Field<std::uint16_t>(data, 0x1A) : 0;
	const std::uint8_t mode  = Field<std::uint8_t>(game, GameMode);
	const bool         boss  = At<BossKindFn>(0x3AEFF0)(nullptr, unit) != 0;
	const bool         elite = boss || (type & 0x61E) != 0 || At<IsSpecialFn>(0x38E0E0)(unit, true);
	const int          top   = Ranges[g->difficulty].maxTier;
	if (elite && tracedElites < 15) ++tracedElites, trace = true;
	const int          cold0 = trace ? GetStat(unit, StatColdRes) : 0, fire0 = trace ? GetStat(unit, StatFireRes) : 0;
	Rolled list[4] {};
	int    listed = 0;
	for (int i = 0; i < g->count && listed < 3; ++i) list[listed++] = g->mods[i];
	if (g->superior && InZoneLevel(unit)) list[listed++] = g->extra; // the superior zone's own mod
	for (int i = 0; i < listed; ++i) {
		const Mod& mod  = Mods[list[i].mod];
		const int  tier = elite ? std::min(list[i].tier + 1, top) : list[i].tier;
		if (boss && mod.notOnBoss) continue;
		switch (mod.kind) {
		case Kind::UMod: ApplyUMod(unit, mode, mod.id, tier, elite); break;
		case Kind::Aura: ApplyAura(unit, mod, tier); break;
		case Kind::Tough: {
			const std::int32_t life = GetStat(unit, StatMaxHp);
			const std::int32_t more = static_cast<std::int32_t>(static_cast<std::int64_t>(life) * (100 + ToughLife[tier - 1]) / 100);
			SetStat(unit, StatMaxHp, more);
			SetStat(unit, StatHp, more);
			break;
		}
		case Kind::Vampiric: SetStat(unit, StatLifeSteal, GetStat(unit, StatLifeSteal) + LifeSteal[tier - 1]); break;
		case Kind::Poison: {
			// Poison on the monster's attacks: mlvl x 2 / 4 / 6 damage over 3 seconds.
			const std::int64_t total = static_cast<std::int64_t>(std::max(1, GetStat(unit, StatLevel))) * PoisonPerLevel[tier - 1];
			const std::int32_t perFrame = static_cast<std::int32_t>(total * 256 / PoisonFrames); // 1/256 per frame
			SetStat(unit, StatPoisonMin, GetStat(unit, StatPoisonMin) + perFrame * 4 / 5);
			SetStat(unit, StatPoisonMax, GetStat(unit, StatPoisonMax) + perFrame * 6 / 5);
			SetStat(unit, StatPoisonLength, std::max(GetStat(unit, StatPoisonLength), PoisonFrames));
			break;
		}
		case Kind::Regen: {
			const std::int64_t life = GetStat(unit, StatMaxHp); // 1/256 points
			SetStat(unit, StatRegen, GetStat(unit, StatRegen) + static_cast<std::int32_t>(life * RegenPct[tier - 1] / 100 / 25));
			break;
		}
		}
	}
	CapLevel(unit);
	g->monsters.fetch_add(1, std::memory_order_relaxed);
	if (const int zb = ZoneBase.load(); zb > 0 && level >= zb && level < zb + ZoneSlots) {
		const int kind = (type & 0x10) ? 3 : (type & 0x04) ? 1 : (type & 0x0A) ? 2 : 0; // minion, champion (spawned 0x4|0x8), unique/superunique, trash
		AcquireSRWLockExclusive(&g->modLock);
		bool fresh = false;
		try {
			fresh = g->zoneMons.emplace(Field<std::uint32_t>(unit, 8), static_cast<std::uint8_t>(kind)).second;
		} catch (...) {}
		int total = 0;
		if (fresh) {
			++g->zoneGen[kind];
			++g->zoneGenPart[((level - zb) % ZoneParts) & 7];
			try {
				++g->zoneClasses[static_cast<int>(Field<std::uint32_t>(unit, 4))];
			} catch (...) {}
			total = g->zoneGen[0] + g->zoneGen[1] + g->zoneGen[2] + g->zoneGen[3];
		}
		ReleaseSRWLockExclusive(&g->modLock);
		if (fresh) {
			g->zoneCount[kind].fetch_add(1, std::memory_order_relaxed);
			if (total % 50 == 0) Log(false, "zone level %d: %d monsters generated so far", level, total);
			NoteZoneMonster(level, type, room);
			{ // checked against the entry and exit areas on the next frame (the entry is known only once the portal is made)
				AcquireSRWLockExclusive(&SafeLock);
				try {
					SafeQueue.push_back({ game, unit, Field<std::uint32_t>(unit, 8) });
				} catch (...) {}
				ReleaseSRWLockExclusive(&SafeLock);
			}
		}
	} else if (g->zoneId && level > 0 && VanillaSpawnLogs.load(std::memory_order_relaxed) < 40) {
		// Diagnosis: monsters of vanilla levels after a zone portal opened, against the level's own lists.
		std::string list;
		const int   cls = static_cast<int>(Field<std::uint32_t>(unit, 4));
		const int   has = LevelListHas(Field<std::uint8_t>(game, GameMode), level, cls, list);
		VanillaSpawnLogs.fetch_add(1);
		Log(false, "vanilla spawn: level %d monster class %d type 0x%X: %s the level's lists [%s]", level, cls, type, has > 0 ? "IN" : has == 0 ? "NOT in" : "?", list.c_str());
	}
	AcquireSRWLockExclusive(&g->modLock);
	try {
		g->modded[unit] = Field<std::uint32_t>(unit, 8);
	} catch (...) {}
	ReleaseSRWLockExclusive(&g->modLock);
	if (trace) {
		++Traced;
		std::string mods;
		if (const std::uint8_t* list = At<UModListFn>(0x38E310)(unit))
			for (int i = 0; i < 9; ++i)
				if (list[i]) mods += (mods.empty() ? "" : ",") + std::to_string(list[i]);
		Trace("monster in level %d (mlvl %d, %s, type 0x%X): mods [%s], cold res %d -> %d, fire res %d -> %d, poison %d-%d/%d", level, GetStat(unit, StatLevel),
		      boss ? "boss" : elite ? "elite" : "normal", type, mods.c_str(), cold0, GetStat(unit, StatColdRes), fire0, GetStat(unit, StatFireRes),
		      GetStat(unit, StatPoisonMin), GetStat(unit, StatPoisonMax), GetStat(unit, StatPoisonLength));
	}
}

using TerrorCheckFn = bool (*)(void* unit) noexcept;
using LevelUpFn     = std::uint64_t (*)(void* unit, void* info, std::uint16_t flags) noexcept;

// 0x54375B: call 0x3AF200 (monster has the terror state?), reached by every monster.
// The stub passes the game (r14) and the room (the init's 2nd argument, saved at [rsp+0x30]).
// ---- champions, uniques, super uniques and minions ----
// Their spawn functions create a normal monster first (our hook above), then copy in their own mods
// (over ours) and set their type. So inside those functions we wait and add our mods when the outermost one returns.

struct Pending {
	std::uint8_t* game;
	void*         unit;
};
struct SpawnSlot {
	std::atomic<DWORD>   thread { 0 };
	int                  depth = 0;
	std::vector<Pending> pending;
};
SpawnSlot SpawnSlots[16];

SpawnSlot* SlotFor(DWORD thread, bool claim) noexcept {
	for (SpawnSlot& slot : SpawnSlots)
		if (slot.thread.load(std::memory_order_relaxed) == thread) return &slot;
	if (!claim) return nullptr;
	for (SpawnSlot& slot : SpawnSlots) {
		DWORD free = 0;
		if (slot.thread.compare_exchange_strong(free, thread)) return &slot;
	}
	return nullptr;
}

void AddMods(std::uint8_t* game, void* unit, void* room) noexcept {
	if (SpawnSlot* slot = SlotFor(GetCurrentThreadId(), false); slot && slot->depth > 0) {
		if (slot->pending.size() < 256) slot->pending.push_back({ game, unit });
		return;
	}
	ApplyMods(game, unit, room);
}

std::uint64_t SpawnOrig[9] {};
static int    GroupLogs = 0;

template <int I>
std::uint64_t HookSpawn(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d, std::uint64_t e, std::uint64_t f, std::uint64_t g,
                        std::uint64_t h, std::uint64_t i, std::uint64_t j, std::uint64_t k, std::uint64_t l, std::uint64_t m, std::uint64_t n) noexcept {
	using Fn            = std::uint64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t,
                                 std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t) noexcept;
	SpawnSlot* slot     = SlotFor(GetCurrentThreadId(), true);
	if (slot) ++slot->depth;
	const std::uint64_t result = reinterpret_cast<Fn>(SpawnOrig[I])(a, b, c, d, e, f, g, h, i, j, k, l, m, n);
	if (slot && --slot->depth == 0 && !slot->pending.empty()) {
		std::vector<Pending> units;
		units.swap(slot->pending);
		static int PackLogs = 0;
		if (I == 8 ? PackLogs++ < 20 : GroupLogs < 10) {
			if (I != 8) ++GroupLogs;
			Log(false, I == 8 ? "champion pack: %zu more champion(s) with the leader" : "group spawn %d: %zu monster(s), mods added now", I == 8 ? units.size() : static_cast<std::size_t>(I), units.size());
		}
		for (const Pending& p : units)
			if (Field<std::uint32_t>(p.unit, 0) == 1) ApplyMods(p.game, p.unit, nullptr); // still a monster
	}
	return result;
}

struct SpawnHook {
	std::uint64_t rva;
	Code          bytes;
	void*         hook;
};

// ---- Teleportation (TZ Plus mod only): a chance to blink away each time the monster is hit ----
// The game runs per-mod event handlers from a table (D2R+0x2396210, 6 per monster mod); event 4 is "was hit"
// (Lightning Enchanted's charged bolts). Teleportation has none: we add ours. The move is the game's own
// warp for the monster teleport skill (D2R+0x5A7510, skill 0xB8 to x, y; it checks the destination).
constexpr std::uint64_t TeleportHitSlotRva = 0x2396210 + (26 * 6 + 4) * 8, WarpRva = 0x5A7510;
constexpr int           TeleportChance[3] { 2, 5, 15 };
using WarpFn      = int (*)(void* game, void* unit, int skill, void* target, int x, int y) noexcept;
using CastFn      = int (*)(void* game, void* unit, int skill, void* target, int x, int y) noexcept;
constexpr std::uint64_t CastRva = 0x4A7CF0;
using PathCoordFn = int (*)(void* path) noexcept;
std::atomic<std::uint64_t> TeleportRandom { 0x9E3779B97F4A7C15ULL };

struct PendingTeleport {
	void*         unit;
	std::uint32_t id;
	std::uint8_t* game;
	std::uint64_t at;
};
SRWLOCK          TeleportLock = SRWLOCK_INIT;
PendingTeleport  Teleports[64] {};
std::atomic<int> PendingCount { 0 };

void TeleportWhenHit(std::uint8_t* game, void* unit, int, int hit) noexcept {
	if (!hit || !game || !unit || !Config.enabled.load(std::memory_order_relaxed)) return;
	GameMods* g = ModsOf(game);
	if (!g) return;
	int tier = TierOf(*g, 26, Kind::UMod, unit);
	if (!tier) return; // a monster's own Teleportation: the game's behaviour only
	void* room = At<UnitRoomFn>(0x34B440)(unit);
	const int level = room ? At<RoomLevelFn>(0x2EFC10)(room) : 0;
	if (level <= 0 || !At<LevelTzFn>(0x489B70)(game, level) || !Modded(*g, unit)) return;
	if (At<IsSpecialFn>(0x38E0E0)(unit, true)) tier = std::min(tier + 1, Ranges[g->difficulty].maxTier);
	std::uint64_t state = TeleportRandom.fetch_add(0x9E3779B97F4A7C15ULL) ^ reinterpret_cast<std::uintptr_t>(unit);
	static int logs = 0;
	if (logs < 20) ++logs, Log(false, "Teleportation: monster %p was hit (tier %d)", unit, tier);
	if (static_cast<int>(Mix(state) % 100) >= TeleportChance[tier - 1]) return;
	// Being hit is no time to start a cast (the hit recovery takes over and the clients lose track), so
	// the teleport waits for the monster's next AI think, where its own AI would cast it (HookThink).
	AcquireSRWLockExclusive(&TeleportLock);
	PendingTeleport* slot = nullptr;
	for (PendingTeleport& p : Teleports)
		if (p.unit == unit || !p.unit || GetTickCount64() - p.at > 3000) {
			slot = &p;
			if (p.unit == unit) break;
		}
	if (slot) *slot = { unit, Field<std::uint32_t>(unit, 8), game, GetTickCount64() }, PendingCount.store(1, std::memory_order_relaxed);
	ReleaseSRWLockExclusive(&TeleportLock);
}

bool InTzPlusZone(std::uint8_t* game, void* unit, GameMods** mods) noexcept;

// D2R+0x4346F0 (game, 3, monster, level, duration, callback): Cursed's Amplify Damage around the monster,
// only called by the Cursed handler (0x4A0970). The tier scales the level the game picked.
constexpr std::uint64_t CurseRva = 0x4346F0;
constexpr Code          CurseBytes { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18, 0x55 };
std::uint64_t           CurseOrig {};

std::uint64_t HookCurse(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d, std::uint64_t e, std::uint64_t f, std::uint64_t g7,
                        std::uint64_t h, std::uint64_t i, std::uint64_t j, std::uint64_t k, std::uint64_t l, std::uint64_t m, std::uint64_t n) noexcept {
	using Fn = std::uint64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t,
                                 std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t) noexcept;
	auto*     game = reinterpret_cast<std::uint8_t*>(a);
	void*     unit = reinterpret_cast<void*>(c);
	GameMods* mods = nullptr;
	if (InTzPlusZone(game, unit, &mods)) {
		if (int tier = TierOf(*mods, 7, Kind::UMod, unit)) {
			if (At<IsSpecialFn>(0x38E0E0)(unit, true)) tier = std::min(tier + 1, Ranges[mods->difficulty].maxTier);
			const int before = static_cast<int>(d), after = std::clamp(before * CurseLevelPct[tier - 1] / 100, 1, 99);
			d = static_cast<std::uint64_t>(after);
			static int logs = 0;
			if (logs < 10) ++logs, Log(false, "Cursed: monster %p, tier %d, Amplify Damage level %d -> %d", unit, tier, before, after);
		}
	}
	return reinterpret_cast<Fn>(CurseOrig)(a, b, c, d, e, f, g7, h, i, j, k, l, m, n);
}

// D2R+0x4A2A00 (game, monster, ...): a monster's AI think.
constexpr std::uint64_t ThinkRva = 0x4A2A00;
constexpr Code          ThinkBytes { 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48 };
std::uint64_t           ThinkOrig {};

// 0.0.118: a cast that did not move the monster (0.0.117 log: the same monster cast twice from the same spot, 15 s apart) is
// finished by hand a second later, as the skill would (0.0.16's move: D2R+0x491CA0 into the room at the spot, then
// D2R+0x34F490 (unit, 1) tells the clients).
using FindRoomFn   = void* (*)(void* room, int x, int y) noexcept;
using MoveToFn     = int (*)(void* game, void* unit, void* room, int x, int y, int, int) noexcept;
using UnitUpdateFn = void (*)(void* unit, int on) noexcept;
struct CastCheck {
	void*         unit = nullptr;
	std::uint32_t id = 0;
	std::uint8_t* game = nullptr;
	int           x = 0, y = 0, tx = 0, ty = 0;
	std::uint64_t at = 0;
};
CastCheck CastChecks[32] {};
std::atomic<int> CastChecksOpen { 0 };
bool MoveMonster(std::uint8_t* game, void* unit, int tx, int ty) noexcept {
	void* here  = At<UnitRoomFn>(0x34B440)(unit);
	void* there = here ? At<FindRoomFn>(0x38DFB0)(here, tx, ty) : nullptr;
	if (!there || !At<MoveToFn>(0x491CA0)(game, unit, there, tx, ty, 0, 0)) return false;
	At<UnitUpdateFn>(0x34F490)(unit, 1);
	return true;
}
void CheckCasts(std::uint8_t* game, void* unit) noexcept {
	const std::uint64_t now = GetTickCount64();
	for (CastCheck& c : CastChecks) {
		if (c.unit != unit || c.game != game) continue;
		if (now - c.at < 1000) return;
		c.unit = nullptr, CastChecksOpen.fetch_sub(1, std::memory_order_relaxed);
		if (Field<std::uint32_t>(unit, 8) != c.id) return;
		void* path = Field<void*>(unit, 0x38);
		if (!path || At<PathCoordFn>(0x341A20)(path) != c.x || At<PathCoordFn>(0x341A30)(path) != c.y) return; // it moved
		static int logs = 0;
		const bool moved = MoveMonster(game, unit, c.tx, c.ty);
		if (logs < 40) ++logs, Log(false, "Teleportation: monster %p did not move with its cast, %s to %d,%d", unit, moved ? "moved" : "could not be moved", c.tx, c.ty);
		return;
	}
}

bool CastTeleport(std::uint8_t* game, void* unit) noexcept {
	void* path = Field<void*>(unit, 0x38);
	if (!path) return false;
	const std::uint32_t mode = Field<std::uint32_t>(unit, 0x0C);
	if (mode != 1 && mode != 2 && mode != 15) return false; // neutral, walking, running
	static int logs = 0;
	const int x = At<PathCoordFn>(0x341A20)(path), y = At<PathCoordFn>(0x341A30)(path);
	std::uint64_t state = TeleportRandom.fetch_add(0x9E3779B97F4A7C15ULL) ^ reinterpret_cast<std::uintptr_t>(unit);
	for (int attempt = 0; attempt < 6; ++attempt) {
		const double angle    = static_cast<double>(Mix(state) % 6283) / 1000.0;
		const int    distance = 6 + static_cast<int>(Mix(state) % 7);
		const int    tx = x + static_cast<int>(std::lround(std::cos(angle) * distance)), ty = y + static_cast<int>(std::lround(std::sin(angle) * distance));
		// 0x5A7510 checks the skill can land there; 0x4A7CF0 casts it (sequence mode, the monster's cast speed,
		// the skill's sound), what the monster AIs do. The skill (0x57D6D0) then moves it.
		if (!At<WarpFn>(WarpRva)(game, unit, 0xB8, nullptr, tx, ty)) continue;
		const int cast = At<CastFn>(CastRva)(game, unit, 0xB8, nullptr, tx, ty);
		if (logs < 40) ++logs, Log(false, "Teleportation: monster %p at %d,%d casts to %d,%d (%d)", unit, x, y, tx, ty, cast);
		if (!cast) return MoveMonster(game, unit, tx, ty);
		for (CastCheck& c : CastChecks)
			if (!c.unit) {
				c = { unit, Field<std::uint32_t>(unit, 8), game, x, y, tx, ty, GetTickCount64() }, CastChecksOpen.fetch_add(1, std::memory_order_relaxed);
				break;
			}
		return true;
	}
	if (logs < 40) ++logs, Log(false, "Teleportation: monster %p found no spot around %d,%d", unit, x, y);
	return false;
}

std::uint64_t HookThink(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d, std::uint64_t e, std::uint64_t f, std::uint64_t g7,
                        std::uint64_t h, std::uint64_t i, std::uint64_t j, std::uint64_t k, std::uint64_t l, std::uint64_t m, std::uint64_t n) noexcept {
	using Fn  = std::uint64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t,
                                 std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t) noexcept;
	void* unit = reinterpret_cast<void*>(b);
	bool  due  = false;
	if (unit && PendingCount.load(std::memory_order_relaxed)) {
		AcquireSRWLockExclusive(&TeleportLock);
		const std::uint32_t mode  = Field<std::uint32_t>(unit, 0x0C);
		const bool          ready = mode == 1 || mode == 2 || mode == 15; // a think during hit recovery keeps it waiting
		for (PendingTeleport& p : Teleports)
			if (p.unit == unit) {
				const bool fresh = p.game == reinterpret_cast<std::uint8_t*>(a) && p.id == Field<std::uint32_t>(unit, 8) && GetTickCount64() - p.at < 2000;
				if (!fresh || ready) due = fresh, p.unit = nullptr;
			}
		ReleaseSRWLockExclusive(&TeleportLock);
	}
	if (unit && CastChecksOpen.load(std::memory_order_relaxed) > 0) CheckCasts(reinterpret_cast<std::uint8_t*>(a), unit);
	if (due && CastTeleport(reinterpret_cast<std::uint8_t*>(a), unit)) return 0;
	return reinterpret_cast<Fn>(ThinkOrig)(a, b, c, d, e, f, g7, h, i, j, k, l, m, n);
}

// ---- monster mod events (D2R+0x49D240: game, monster, other unit, event, ...) ----
// The game gives the mods' event handlers "is unique" (MonsterData flag 8) and most of them do nothing
// without it: Multiple Shots, Lightning Enchanted's bolts, our Teleportation... So for the monsters of a
// TZ Plus terror zone we raise that flag for the duration of the call.
constexpr std::uint64_t ModEventRva = 0x49D240;
constexpr Code          ModEventBytes { 0x48, 0x89, 0x6C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10, 0x57 };
constexpr int           RangedPoisonDivisor = 3;
std::uint64_t           ModEventOrig {};
int                     MissileLogs = 0;

bool InTzPlusZone(std::uint8_t* game, void* unit, GameMods** mods = nullptr) noexcept {
	if (!game || !unit || Field<std::uint32_t>(unit, 0) != 1 || !Config.enabled.load(std::memory_order_relaxed)) return false;
	GameMods* g = ModsOf(game);
	if (!g) return false;
	void* room = At<UnitRoomFn>(0x34B440)(unit);
	const int level = room ? At<RoomLevelFn>(0x2EFC10)(room) : 0;
	if (level <= 0 || !At<LevelTzFn>(0x489B70)(game, level) || !Modded(*g, unit)) return false;
	if (mods) *mods = g;
	return true;
}

std::uint64_t HookModEvent(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d, std::uint64_t e, std::uint64_t f, std::uint64_t g7,
                           std::uint64_t h, std::uint64_t i, std::uint64_t j, std::uint64_t k, std::uint64_t l, std::uint64_t m, std::uint64_t n) noexcept {
	using Fn      = std::uint64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t,
                                 std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t) noexcept;
	auto* game    = reinterpret_cast<std::uint8_t*>(a);
	void* unit    = reinterpret_cast<void*>(b);
	GameMods* mods = nullptr;
	std::uint8_t* data = nullptr;
	bool          raised = false;
	if (InTzPlusZone(game, unit, &mods)) {
		static int eventLogs = 0;
		if (eventLogs < 40) {
			++eventLogs;
			std::string list;
			if (const std::uint8_t* umods = At<UModListFn>(0x38E310)(unit))
				for (int x = 0; x < 9; ++x)
					if (umods[x]) list += (list.empty() ? "" : ",") + std::to_string(umods[x]);
			const void* other = reinterpret_cast<void*>(c);
			Log(false, "mod event %u: monster %p [%s], other %p (type %d)", static_cast<std::uint32_t>(d), unit, list.c_str(), other,
			    other ? static_cast<int>(Field<std::uint32_t>(other, 0)) : -1);
		}
		data = Field<std::uint8_t*>(unit, 0x10); // MonsterData, +0x1A type flags
		if (data && !(Field<std::uint16_t>(data, 0x1A) & 8)) SetField<std::uint16_t>(data, 0x1A, Field<std::uint16_t>(data, 0x1A) | 8), raised = true;
	}
	const std::uint64_t result = reinterpret_cast<Fn>(ModEventOrig)(a, b, c, d, e, f, g7, h, i, j, k, l, m, n);
	if (raised) SetField<std::uint16_t>(data, 0x1A, Field<std::uint16_t>(data, 0x1A) & ~std::uint16_t { 8 });
	return result;
}

// Poison: 0x4518C0(attacker, defender, damage, length, ...) puts the poison state on the defender (called at 0x44D21A,
// 0x44D262, 0x44D380 from the hit code). A hit weaker than the poison already running is dropped by the game, so it
// doesn't even refresh it. In TZ Plus games every hit refreshes the duration and the strongest damage stays: never more
// time than one hit's length, never more damage than one hit. A Poison Enchanted monster's hits last its poison length.
constexpr std::uint64_t PoisonRva = 0x4518C0;
constexpr std::uint64_t PoisonCallRvas[] { 0x44D21A, 0x44D262, 0x44D380 };
using PoisonFn     = void (*)(void* attacker, void* defender, int damage, int length, int a5, int a6, int a7) noexcept;
using GameOfUnitFn = std::uint8_t* (*)(void* unit) noexcept;
using StateListFn  = void* (*)(void* unit, int state) noexcept;
using ListStatFn   = std::int32_t (*)(std::uint8_t mode, void* list, int stat, int layer) noexcept;
int PoisonLogs = 0;

void HookPoison(void* attacker, void* defender, int damage, int length, int a5, int a6, int a7) noexcept {
	if (attacker && defender && damage > 0 && length > 0 && Config.enabled.load(std::memory_order_relaxed)) {
		std::uint8_t* game = At<GameOfUnitFn>(0x48FF00)(attacker);
		if (game && ModsOf(game)) {
			const int asked = length, rolled = damage;
			GameMods* mods  = nullptr;
			if (InTzPlusZone(game, attacker, &mods) && TierOf(*mods, 0, Kind::Poison, attacker)) {
				const int own = GetStat(attacker, StatPoisonLength);
				if (own > 0 && length > own) length = own;
			}
			int old = 0;
			if (void* list = At<StateListFn>(0x2F5940)(defender, 2)) {
				old = -At<ListStatFn>(0x2F5DF0)(Field<std::uint8_t>(game, GameMode), list, 0x4A, 0);
				if (old > damage) damage = old; // a weaker hit refreshes the running poison
			}
			if (PoisonLogs < 30) {
				++PoisonLogs;
				Log(false, "poison on %s (attacker type %d): damage %d (rolled %d, running %d), length %d (asked %d)",
				    Field<std::uint32_t>(defender, 0) == 0 ? "player" : "monster", static_cast<int>(Field<std::uint32_t>(attacker, 0)), damage, rolled, old, length, asked);
			}
		}
	}
	At<PoisonFn>(PoisonRva)(attacker, defender, damage, length, a5, a6, a7);
}

// Missiles take another way: 0x499160(game, monster, missile) runs the mods' event 5 (Multiple Shots)
// from missile creation (call at 0x537B96), with the same "is unique" rule. We raise the flag there too,
// and give the missiles of a Poison Enchanted monster a third of its poison (missiles hit with their own stats).
constexpr std::uint64_t MissileEventCallRva = 0x537B96;
constexpr std::uint64_t MissileEventRva     = 0x499160;
using MissileEventFn = void (*)(void* game, void* monster, void* missile) noexcept;

// Multiple Shots by tier: the game's handler (D2R+0x4A0C40, umod 29 event 5) adds 2 missiles beside the target (x -/+ dy sign,
// y +/- dx sign, dx/dy the shooter-to-target signs; none for the mummy missiles 0x3F-0x42), each with D2R+0x4333F0(game, class,
// owner, skill, level, a6, 0, 0, x, y, 0), the owner's monster flag 0x80 set meanwhile (D2R+0x38E710) so they shoot no more.
// Tier II adds a third at twice the offset on one side, tier III a fourth on the other: +2 / +3 / +4 missiles.
using CreateMissileFn = void* (*)(void* game, int missile, void* owner, int skill, int level, int a6, int a7, int a8, int x, int y, int a11) noexcept;
constexpr int MultiShotExtra[3] { 0, 1, 2 };

void ExtraShots(std::uint8_t* game, void* monster, void* missile, int tier) noexcept {
	const int extra = MultiShotExtra[std::clamp(tier, 1, 3) - 1];
	if (!extra) return;
	const int cls = At<int (*)(void*, const char*, int) noexcept>(0x349860)(missile, "tz-plus", 0);
	if (cls >= 0x3F && cls <= 0x42) return; // the mummies' missiles: no spread
	struct { std::int32_t x, y; } owner {}, target {};
	At<void (*)(void*, void*) noexcept>(0x34A040)(monster, &owner);
	if (void* aim = At<void* (*)(void*, void*) noexcept>(0x48FE20)(game, monster)) At<void (*)(void*, void*) noexcept>(0x34A040)(aim, &target);
	else return;
	const int dx = owner.x > target.x ? 1 : owner.x < target.x ? -1 : 0, dy = owner.y > target.y ? 1 : owner.y < target.y ? -1 : 0;
	const int skill = At<int (*)(void*) noexcept>(0x3BC450)(missile), level = At<int (*)(void*) noexcept>(0x3BB470)(missile), a6 = At<int (*)(void*) noexcept>(0x34B6C0)(missile);
	At<void (*)(void*, int, int) noexcept>(0x38E710)(monster, 0x80, 1);
	for (int k = 0; k < extra; ++k) {
		const int side = k == 0 ? 1 : -1;
		At<CreateMissileFn>(0x4333F0)(game, cls, monster, skill, level, a6, 0, 0, target.x - side * 2 * dy, target.y + side * 2 * dx, 0);
	}
	At<void (*)(void*, int, int) noexcept>(0x38E710)(monster, 0x80, 0);
}

void HookMissileEvent(std::uint8_t* game, void* monster, void* missile) noexcept {
	GameMods*     mods   = nullptr;
	std::uint8_t* data   = nullptr;
	bool          raised = false;
	const bool    ours   = InTzPlusZone(game, monster, &mods);
	if (ours) {
		data = Field<std::uint8_t*>(monster, 0x10);
		if (data && !(Field<std::uint16_t>(data, 0x1A) & 8)) SetField<std::uint16_t>(data, 0x1A, Field<std::uint16_t>(data, 0x1A) | 8), raised = true;
	}
	static thread_local int depth = 0;
	const bool extra = depth > 0; // created by a mod's handler (Multiple Shots) while the first missile is set up
	static thread_local int extrasSeen = 0; // missiles the game's Multiple Shots added for this first one
	if (extra) ++extrasSeen;
	else extrasSeen = 0;
	++depth;
	At<MissileEventFn>(MissileEventRva)(game, monster, missile);
	--depth;
	if (raised) SetField<std::uint16_t>(data, 0x1A, Field<std::uint16_t>(data, 0x1A) & ~std::uint16_t { 8 });
	if (!ours || !missile || Field<std::uint32_t>(missile, 0) != 3) return;
	if (!extra) { // the first missile of a shot (ours and the game's extra ones come back here with depth > 0)
		bool shots = false;
		if (const std::uint8_t* umods = At<UModListFn>(0x38E310)(monster))
			for (int x = 0; x < 9; ++x) shots = shots || umods[x] == 29;
		if (shots) {
			int tier = TierOf(*mods, 29, Kind::UMod, monster);
			const std::uint8_t* md = Field<std::uint8_t*>(monster, 0x10);
			if (md && (Field<std::uint16_t>(md, 0x1A) & 0xC)) tier = std::min(3, tier + 1); // champions and uniques: one tier higher
			if (tier && extrasSeen >= 2) ++depth, ExtraShots(game, monster, missile, tier), --depth; // only where the game's spread its own two
		}
	}
	const bool poison = TierOf(*mods, 0, Kind::Poison, monster) != 0;
	if (poison) {
		const std::int32_t low = GetStat(monster, StatPoisonMin), high = GetStat(monster, StatPoisonMax), length = GetStat(monster, StatPoisonLength);
		if (high > 0) {
			SetStat(missile, StatPoisonMin, std::max(1, low / RangedPoisonDivisor));
			SetStat(missile, StatPoisonMax, std::max(1, high / RangedPoisonDivisor));
			SetStat(missile, StatPoisonLength, length);
		}
	}
	if (MissileLogs < 30) {
		++MissileLogs;
		std::string list;
		if (const std::uint8_t* umods = At<UModListFn>(0x38E310)(monster))
			for (int x = 0; x < 9; ++x)
				if (umods[x]) list += (list.empty() ? "" : ",") + std::to_string(umods[x]);
		Log(false, "missile %p of monster %p [%s]%s%s: poison %d-%d/%d", missile, monster, list.c_str(), raised ? " (unique flag raised)" : "", extra ? " (extra shot)" : "",
		    GetStat(missile, StatPoisonMin), GetStat(missile, StatPoisonMax), GetStat(missile, StatPoisonLength));
	}
}

// The game client runs its own copy of the mods' missile handlers: 0x1E0410(monster, other, event) with
// event 4 = "fired a missile", passing the same "is unique" flag. Its Multiple Shots (0x1E1630) draws the two
// extra missiles, so for the monsters of a TZ Plus zone that have it we raise the flag there as well.
constexpr std::uint64_t ClientModEventRva = 0x1E0410;
constexpr Code          ClientModEventBytes { 0x48, 0x89, 0x6C, 0x24, 0x18, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x49, 0x63 };
std::uint64_t           ClientModEventOrig {};
bool                    ClientZone(void* unit) noexcept;

std::uint64_t HookClientModEvent(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d, std::uint64_t e, std::uint64_t f, std::uint64_t g7,
                                 std::uint64_t h, std::uint64_t i, std::uint64_t j, std::uint64_t k, std::uint64_t l, std::uint64_t m, std::uint64_t n) noexcept {
	using Fn = std::uint64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t,
                                 std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t) noexcept;
	void*         unit   = reinterpret_cast<void*>(a);
	std::uint8_t* data   = nullptr;
	bool          raised = false;
	if (static_cast<std::uint32_t>(c) == 4 && unit && Field<std::uint32_t>(unit, 0) == 1 && Config.enabled.load(std::memory_order_relaxed)) {
		bool shots = false;
		if (const std::uint8_t* umods = At<UModListFn>(0x38E310)(unit))
			for (int x = 0; x < 9; ++x) shots = shots || umods[x] == 29;
		data = shots ? Field<std::uint8_t*>(unit, 0x10) : nullptr;
		if (data && !(Field<std::uint16_t>(data, 0x1A) & 8) && ClientZone(unit)) {
			SetField<std::uint16_t>(data, 0x1A, Field<std::uint16_t>(data, 0x1A) | 8), raised = true;
			static int logs = 0;
			if (logs < 10) ++logs, Log(false, "client: Multiple Shots for monster %p's missile %p", unit, reinterpret_cast<void*>(b));
		}
	}
	const std::uint64_t result = reinterpret_cast<Fn>(ClientModEventOrig)(a, b, c, d, e, f, g7, h, i, j, k, l, m, n);
	if (raised) SetField<std::uint16_t>(data, 0x1A, Field<std::uint16_t>(data, 0x1A) & ~std::uint16_t { 8 });
	return result;
}

bool HookTerrorCheck(void* unit, std::uint8_t* game, void* room) noexcept {
	AddMods(game, unit, room);
	return At<TerrorCheckFn>(0x3AF200)(unit);
}

// 0x543789: the game's terror zone mod (its +3 level for bosses). 0x543775: the other branch.
std::uint64_t HookMonInit(std::uint8_t* game, std::uint8_t* unit, void* room, std::uint16_t flags) noexcept {
	const std::uint64_t result = MonInit(game, unit, room, flags);
	if (unit && ModsOf(game)) CapLevel(unit);
	return result;
}
std::uint64_t HookLevelUp(void* unit, void* info, std::uint16_t flags) noexcept {
	const std::uint64_t result = At<LevelUpFn>(0x49AEB0)(unit, info, flags);
	if (unit) CapLevel(unit); // only reached through monster init; the cap is a no-op under 100
	return result;
}

// ---- call site stub (the monster init call must reach our code within a rel32) ----

void* AllocNear(std::uintptr_t target, std::size_t size) noexcept {
	SYSTEM_INFO system {};
	GetSystemInfo(&system);
	const std::uintptr_t step = system.dwAllocationGranularity ? system.dwAllocationGranularity : 0x10000;
	for (std::uintptr_t distance = step; distance < 0x70000000; distance += step) {
		for (const std::uintptr_t at : { target - distance, target + distance }) {
			if (distance > target && at == target - distance) continue;
			const std::uintptr_t aligned = at / step * step;
			MEMORY_BASIC_INFORMATION info {};
			if (VirtualQuery(reinterpret_cast<const void*>(aligned), &info, sizeof(info)) != sizeof(info) || info.State != MEM_FREE) continue;
			if (void* memory = VirtualAlloc(reinterpret_cast<void*>(aligned), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) return memory;
		}
	}
	return nullptr;
}

std::uint8_t* StubPage {};
std::size_t   StubUsed = 0;

// Redirects "call target" at site to hook (through a jump near the game code).
// prefix: instructions run first (to pass more arguments), at most 16 bytes.
bool PatchCall(std::uint64_t siteRva, std::uint64_t targetRva, const void* hook, std::initializer_list<std::uint8_t> prefix = {}) noexcept {
	const std::uintptr_t site = Base + siteRva;
	if (!StubPage) StubPage = static_cast<std::uint8_t*>(AllocNear(site, 4096));
	if (prefix.size() > 16 || !StubPage || StubUsed + 32 > 4096) return false;
	std::uint8_t* stub = StubPage + StubUsed;
	StubUsed += 32;
	const auto         target = reinterpret_cast<std::uint64_t>(hook);
	const std::uint8_t jump[6] { 0xFF, 0x25, 0, 0, 0, 0 }; // jmp [rip]
	DWORD old = 0;
	if (!VirtualProtect(StubPage, 4096, PAGE_READWRITE, &old)) return false;
	std::size_t at = 0;
	for (const std::uint8_t byte : prefix) stub[at++] = byte;
	std::memcpy(stub + at, jump, 6);
	std::memcpy(stub + at + 6, &target, 8);
	if (!VirtualProtect(StubPage, 4096, PAGE_EXECUTE_READ, &old)) return false;
	FlushInstructionCache(GetCurrentProcess(), StubPage, 4096);
	const auto from = static_cast<std::int64_t>(targetRva) - static_cast<std::int64_t>(siteRva + 5);
	const auto to   = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(stub)) - static_cast<std::int64_t>(site + 5);
	if (to < INT32_MIN || to > INT32_MAX) return false;
	std::uint8_t expected[5] { 0xE8 }, call[5] { 0xE8 };
	const auto   from32 = static_cast<std::int32_t>(from), to32 = static_cast<std::int32_t>(to);
	std::memcpy(expected + 1, &from32, 4);
	std::memcpy(call + 1, &to32, 4);
	return Context->PatchBytes(siteRva, expected, 5, call, 5);
}

// Same as PatchCall for a tail "jmp target" (the hook returns straight to the caller's caller).
bool PatchJump(std::uint64_t siteRva, std::uint64_t targetRva, const void* hook) noexcept {
	const std::uintptr_t site = Base + siteRva;
	if (!StubPage) StubPage = static_cast<std::uint8_t*>(AllocNear(site, 4096));
	if (!StubPage || StubUsed + 32 > 4096) return false;
	std::uint8_t* stub = StubPage + StubUsed;
	StubUsed += 32;
	const auto         target = reinterpret_cast<std::uint64_t>(hook);
	const std::uint8_t jump[6] { 0xFF, 0x25, 0, 0, 0, 0 };
	DWORD old = 0;
	if (!VirtualProtect(StubPage, 4096, PAGE_READWRITE, &old)) return false;
	std::memcpy(stub, jump, 6);
	std::memcpy(stub + 6, &target, 8);
	if (!VirtualProtect(StubPage, 4096, PAGE_EXECUTE_READ, &old)) return false;
	FlushInstructionCache(GetCurrentProcess(), StubPage, 4096);
	const auto from = static_cast<std::int64_t>(targetRva) - static_cast<std::int64_t>(siteRva + 5);
	const auto to   = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(stub)) - static_cast<std::int64_t>(site + 5);
	if (to < INT32_MIN || to > INT32_MAX) return false;
	std::uint8_t expected[5] { 0xE9 }, jmp[5] { 0xE9 };
	const auto   from32 = static_cast<std::int32_t>(from), to32 = static_cast<std::int32_t>(to);
	std::memcpy(expected + 1, &from32, 4);
	std::memcpy(jmp + 1, &to32, 4);
	return Context->PatchBytes(siteRva, expected, 5, jmp, 5);
}

bool Locate() noexcept {
	for (const Check& check : Calls) {
		std::uint8_t code[8] {};
		if (!Read(Base + check.rva, code, 8) || std::memcmp(code, check.bytes, 8) != 0)
			return Log(true, "game code differs at D2R+0x%llX", static_cast<unsigned long long>(check.rva)), false;
	}
	for (const std::uint64_t rva : { GetStatRva, SetStatRva }) {
		std::uint8_t code[2] {};
		if (!Read(Base + rva, code, 2) || code[0] != 0xFF || code[1] != 0x25)
			return Log(true, "game code differs at D2R+0x%llX", static_cast<unsigned long long>(rva)), false;
	}
	MonInit = At<MonInitFn>(MonInitRva);
	return true;
}

// ---- config ----

std::string Trim(std::string_view text) {
	const auto first = text.find_first_not_of(" \t\r\n");
	if (first == std::string_view::npos) return {};
	const auto last = text.find_last_not_of(" \t\r\n");
	return std::string(text.substr(first, last - first + 1));
}

std::string Unquote(std::string value) {
	if (const auto hash = value.find('#'); hash != std::string::npos) value = Trim(value.substr(0, hash));
	if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
	return value;
}

int ModKey(const std::string& key) {
	for (int m = 0; m < ModCount; ++m)
		if (key == Mods[m].key) return m;
	return -1;
}

bool ApplySetting(const std::string& key, const std::string& value, std::string& error) {
	const auto flag = [&](std::atomic<bool>& target) {
		if (value != "true" && value != "false") return error = "true or false", false;
		target = value == "true";
		return true;
	};
	if (key == "enabled") return flag(Config.enabled);
	if (key == "nightmare") return flag(Config.nightmare);
	if (key == "hell") return flag(Config.hell);
	if (key == "show_mods") return flag(Config.show);
	if (const int m = ModKey(key); m >= 0) return flag(Config.allowed[m]);
	return error = "unknown setting", false;
}

std::string ValueOf(const std::string& key) {
	const auto flag = [](bool on) { return std::string(on ? "true" : "false"); };
	if (key == "enabled") return flag(Config.enabled);
	if (key == "nightmare") return flag(Config.nightmare);
	if (key == "hell") return flag(Config.hell);
	if (key == "show_mods") return flag(Config.show);
	if (const int m = ModKey(key); m >= 0) return flag(Config.allowed[m]);
	return {};
}

std::string Render() {
	std::string toml = R"(# TZ Plus
#
# Nightmare: one whole act is a terror zone, the act changing every 30 minutes.
# Hell: every level is a terror zone, up to level 99.
# The mods roll once per game. Changes apply from the next game.

[tz-plus]
enabled = )" + ValueOf("enabled") +
	                   "\nnightmare = " + ValueOf("nightmare") + "\nhell = " + ValueOf("hell") +
	                   "\n\n# The game's mods and rewards under \"Terrorized\" in the map's text.\nshow_mods = " + ValueOf("show_mods") +
	                   "\n\n# Mods that can roll\n";
	for (int m = 0; m < ModCount; ++m) toml += std::string(Mods[m].key) + " = " + ValueOf(Mods[m].key) + "\n";
	return toml;
}

void SaveConfig() {
	const std::string toml = Render();
	if (!Context->WriteConfig(toml.c_str())) Log(true, "config: could not write the config file");
}

void LoadConfig() {
	(void)Context->EnsureConfig();
	std::uint32_t     required = 0;
	std::vector<char> buffer(16384);
	if (!Context->ReadConfig(buffer.data(), static_cast<std::uint32_t>(buffer.size()), &required)) {
		if (required <= buffer.size()) return Log(true, "config: could not read the config file, using defaults");
		buffer.resize(required);
		if (!Context->ReadConfig(buffer.data(), static_cast<std::uint32_t>(buffer.size()), &required)) return;
	}
	const std::string_view text(buffer.data(), std::strlen(buffer.data()));
	std::size_t            lineStart = 0;
	while (lineStart < text.size()) {
		auto lineEnd = text.find('\n', lineStart);
		if (lineEnd == std::string_view::npos) lineEnd = text.size();
		const std::string line = Trim(text.substr(lineStart, lineEnd - lineStart));
		lineStart              = lineEnd + 1;
		const auto equals      = line.find('=');
		if (line.empty() || line[0] == '#' || line[0] == '[' || equals == std::string::npos) continue;
		std::string error;
		const std::string key = Trim(std::string_view(line).substr(0, equals));
		if (!ApplySetting(key, Unquote(Trim(std::string_view(line).substr(equals + 1))), error))
			Log(true, "config: %s ignored (%s)", key.c_str(), error.c_str());
	}
}

// ---- I Hate TOMLs ----

std::string BuildSchema() {
	std::string schema = R"toml(title = "TZ Plus"
[[setting]]
key = "enabled"
type = "bool"
label = "TZ Plus"
note = "Applies from the next game."
[[setting]]
key = "nightmare"
type = "bool"
label = "Nightmare: a whole act"
note = "One act at a time, changing every 30 minutes. 1 to 2 mods, tier 1 to 2."
[[setting]]
key = "hell"
type = "bool"
label = "Hell: every level"
note = "Up to level 99. 1 to 3 mods, tier 1 to 3."
[[setting]]
key = "show_mods"
type = "bool"
label = "Show the mods on the map"
note = "The game's mods and rewards under \"Terrorized\" in the map's text."
[[setting]]
type = "header"
label = "Mods that can roll"
)toml";
	for (int m = 0; m < ModCount; ++m)
		schema += std::string("[[setting]]\nkey = \"") + Mods[m].key + "\"\ntype = \"bool\"\nlabel = \"" + Mods[m].name + (Mods[m].kind == Kind::Aura ? " aura" : "") +
		          "\"\n";
	return schema;
}

std::string            Schema;
PluginMenu::Connection Menu;

bool __cdecl MenuGet(const char* key, char* out, std::uint32_t size, void*) noexcept {
	if (!key) return false;
	const std::string value = ValueOf(key);
	if (value.empty()) return false;
	std::snprintf(out, size, "%s", value.c_str());
	return true;
}

bool __cdecl MenuSet(const char* key, const char* value, char* error, std::uint32_t size, void*) noexcept {
	if (!key || !value) return false;
	std::string reason;
	if (!ApplySetting(key, Unquote(Trim(value)), reason)) {
		std::snprintf(error, size, "%s", reason.c_str());
		return false;
	}
	SaveConfig();
	return true;
}

// ---- on screen ----


const D2RL::LifecycleService* Lifecycle {};
std::atomic<bool>             InGame { false };
std::atomic<int>              CurrentLevel { -1 };
void ShowRewards(int level) noexcept;
void UseRoranLook() noexcept;
bool RoranMenuRow() noexcept;
extern bool MenuHooked;
std::atomic<void*> RoranServer { nullptr }; // his server unit (this game)
void ForgetClosingPortal() noexcept; // the game is gone
extern std::atomic<bool> PortalRequested, CloseRequested;
std::atomic<bool> ZoneUnloading { false }; // 0.0.113: the closed zone is not gone yet (Roran: "Closing previous zone")
std::atomic<bool> ZonePortalOpen { false }; // this game has an open TZ Plus zone portal (the barbarian offers to close it)

void __cdecl OnGameplayEvent(const D2RL::PluginContext*, const D2RL::Lifecycle::GameplayEvent* event, void*) noexcept {
	using EventKind = D2RL::Lifecycle::GameplayEventKind;
	if (!D2RL::Lifecycle::HasGameplayEventField(event, D2RL::Lifecycle::GameplayEventRequiredSize)) return;
	switch (event->kind) {
	case EventKind::GameJoined: InGame = true, CurrentLevel = -1, UseRoranLook(), (MenuHooked && RoranMenuRow()); break;
	case EventKind::GameLeft: {
		RoranServer = nullptr, ForgetClosingPortal(), PortalRequested = false, ZoneUnloading = false;
		InGame = false, CurrentLevel = -1, ZonePortalOpen = false;
		AcquireSRWLockExclusive(&Lock); // the game is gone: a new one in the same memory rolls again
		for (GameMods* g : Games)
			if (g->zoneId) WriteZoneStats(*g, false); // a zone left open: its counts (its floor is gone with the game)
		Games.clear();
		Last       = nullptr;
		RewardLogs = 0;
		RestoreConstants();
		ReleaseSRWLockExclusive(&Lock);
		break;
	}
	case EventKind::LevelChanged: CurrentLevel = event->currentValue, ShowRewards(CurrentLevel); break;
	default: break;
	}
}

// The map's text (top right, with the map open): after its "Terrorized: <level>" line,
// D2R+0x1475410 calls Append(text, '\n'). We add our lines there.
using AppendCharFn = void* (*)(void* text, char c) noexcept;
constexpr std::uint64_t MapLineCallRva = 0x1475410, AppendCharRva = 0x1475050;

void AppendText(void* text, const std::string& line) noexcept {
	for (const char c : line) At<AppendCharFn>(AppendCharRva)(text, c);
	At<AppendCharFn>(AppendCharRva)(text, '\n');
}

// The local player stands in the open superior zone (client side: its level id).
bool InSuperiorZone(const GameMods& g, int level) noexcept {
	const int base = ZoneBase.load(std::memory_order_relaxed);
	return g.superior && g.zoneId && base > 0 && level >= g.zoneId && level < g.zoneId + ZoneParts;
}

// Our lines: one per mod, then the rewards.
std::vector<std::string> ModLines() noexcept {
	std::vector<std::string> lines;
	if (!Config.show || !Config.enabled || !InGame) return lines;
	AcquireSRWLockShared(&Lock);
	if (const GameMods* g = Last; g && g->count > 0) {
		const bool sup = InSuperiorZone(*g, CurrentLevel);
		for (int i = 0; i < g->count; ++i) lines.push_back(std::string(Mods[g->mods[i].mod].name) + " " + Roman(g->mods[i].tier));
		if (sup) lines.push_back(std::string(Mods[g->extra.mod].name) + " " + Roman(g->extra.tier) + " (superior)");
		char line[64];
		std::snprintf(line, sizeof(line), "+%d%% Gold Find", sup ? g->supGold : g->gold), lines.push_back(line);
		std::snprintf(line, sizeof(line), "+%d%% Magic Find", sup ? g->supMagic : g->magic), lines.push_back(line);
		std::snprintf(line, sizeof(line), "+%d%% Experience", sup ? g->supXp : g->xp), lines.push_back(line);
	}
	ReleaseSRWLockShared(&Lock);
	return lines;
}

// The game sets the rewards on the server's player; the client's copy of the player (what Advanced Stats reads)
// does not get these stats, so we set them there too.
using LocalIndexFn    = int (*)() noexcept;
using PlayerByIndexFn = void* (*)(int index) noexcept;
using InZoneListFn    = bool (*)(int level) noexcept; // the client's terror zone list
constexpr std::uint64_t InZoneListRva = 0x90D20;

void ShowRewards(int level) noexcept {
	if (!Config.enabled || !InGame) return;
	const int index = At<LocalIndexFn>(0x8B2D0)();
	if (index < 0 || index >= 8) return;
	void* player = At<PlayerByIndexFn>(0x9A480)(index);
	if (!player) return;
	int difficulty = 0, gold = 0, magic = 0, xp = 0;
	AcquireSRWLockShared(&Lock);
	if (const GameMods* g = Last) {
		const bool sup = InSuperiorZone(*g, level);
		difficulty = g->difficulty, gold = sup ? g->supGold : g->gold, magic = sup ? g->supMagic : g->magic, xp = sup ? g->supXp : g->xp;
	}
	ReleaseSRWLockShared(&Lock);
	if (!difficulty) return;
	const bool on = difficulty == 2 || (level > 0 && At<InZoneListFn>(InZoneListRva)(level));
	const std::int32_t gold0 = GetBaseStat(player, StatGoldFind), magic0 = GetBaseStat(player, StatMagicFind);
	const std::int32_t total0 = GetStat(player, StatGoldFind), totalMagic0 = GetStat(player, StatMagicFind);
	if (gold0 != (on ? gold : 0)) SetStat(player, StatGoldFind, on ? gold : 0);
	if (magic0 != (on ? magic : 0)) SetStat(player, StatMagicFind, on ? magic : 0);
	if (GetBaseStat(player, StatExperience) != (on ? xp : 0)) SetStat(player, StatExperience, on ? xp : 0);
	static int logs = 0; // a change after the first one means something reset it
	if ((gold0 != (on ? gold : 0) || magic0 != (on ? magic : 0)) && logs < 30)
		++logs, Log(false, "rewards on client player %p (index %d, level %d): gold find %d -> %d (bonus %d), magic find %d -> %d (bonus %d)", player, index,
		            level, total0, GetStat(player, StatGoldFind), gold0, totalMagic0, GetStat(player, StatMagicFind), magic0);
}

void* HookMapLine(void* text, char c) noexcept {
	void* const result = At<AppendCharFn>(AppendCharRva)(text, c);
	ShowRewards(CurrentLevel);
	if (!text) return result;
	for (const std::string& line : ModLines()) AppendText(text, line);
	return result;
}

// Outside terror zones the map text goes to D2R+0x147542D: call InZoneList(level), the stub passes the text (r12).
// Towns get our lines there.
constexpr std::uint64_t TownCheckCallRva = 0x147542D;

bool HookTownCheck(int level, void* text) noexcept {
	const bool listed = At<InZoneListFn>(InZoneListRva)(level);
	ShowRewards(level);
	const bool town = level == 1 || level == 40 || level == 75 || level == 103 || level == 109;
	if (!listed && town && text)
		for (const std::string& line : ModLines()) AppendText(text, line);
	// Hell: every level is a terror zone, no list of them under the map (true = "this level is listed", the game adds none).
	AcquireSRWLockShared(&Lock);
	const bool hell = Last && Last->difficulty == 2 && Config.enabled.load() && Config.hell;
	ReleaseSRWLockShared(&Lock);
	return listed || hell;
}

// ---- monster names (the line of mods under the life bar) ----
// D2R+0x1DFAE0 writes the names of a 9-byte mod list in one color into a game string. Called at
// D2R+0xCF606 for normal monsters with the terror state (purple, color 0x1D) and at D2R+0x1DF7A5 for
// champions and uniques (gold, color 4). We let it write the mods that aren't ours, then add ours in
// purple with their tier, the stat mods and auras too.
struct GameString {
	char*         text;
	std::uint64_t size;
	std::uint64_t capacity; // top bit: the text is inside this object
	char          inside[0x118];
};
using UModNamesFn = GameString* (*)(GameString* out, std::uint8_t flag, const std::uint8_t* list, std::uint32_t count, std::int32_t color,
                                    const char* width) noexcept;
using AllocatorFn = void** (*)() noexcept;
constexpr std::uint64_t UModNamesRva = 0x1DFAE0, NormalNamesCallRva = 0xCF606, EliteNamesCallRva = 0x1DF7A5;
constexpr std::int32_t  Purple = 0x1D;

std::string Take(GameString& text) noexcept {
	std::string result(text.text ? text.text : "", text.text ? static_cast<std::size_t>(text.size) : 0);
	if (text.text && !(text.capacity & 0x8000000000000000ULL)) {
		void** allocator = At<AllocatorFn>(0x12063C0)();
		using FreeFn     = void (*)(void* self, void* memory) noexcept;
		reinterpret_cast<FreeFn>((*reinterpret_cast<void***>(allocator))[4])(allocator, text.text);
	}
	return result;
}

std::string NamesOf(std::uint8_t flag, std::initializer_list<std::uint8_t> ids, std::int32_t color) noexcept {
	std::uint8_t list[9] {};
	std::uint32_t n = 0;
	for (const std::uint8_t id : ids) list[n++] = id;
	GameString text {};
	At<UModNamesFn>(UModNamesRva)(&text, flag, list, n, color, nullptr);
	return Take(text);
}

struct NameParts {
	bool        ready = false;
	std::string color;     // the purple color code
	std::string separator; // between two mods
	std::string umod[45];  // purple names of the monster mods
} Names;

void LearnNames(std::uint8_t flag) noexcept {
	if (Names.ready) return;
	Names.ready         = true;
	const std::string a = NamesOf(flag, { 5 }, Purple), b = NamesOf(flag, { 8 }, Purple), ab = NamesOf(flag, { 5, 8 }, Purple);
	std::size_t common  = 0;
	while (common < a.size() && common < b.size() && a[common] == b[common]) ++common;
	Names.color             = a.substr(0, common);
	const std::string nameB = b.substr(common);
	Names.separator         = " ";
	if (ab.compare(0, a.size(), a) == 0) {
		const std::string rest = ab.substr(a.size());
		if (rest.size() >= b.size() && rest.compare(rest.size() - b.size(), b.size(), b) == 0) Names.separator = rest.substr(0, rest.size() - b.size());
		else if (rest.size() >= nameB.size() && rest.compare(rest.size() - nameB.size(), nameB.size(), nameB) == 0)
			Names.separator = rest.substr(0, rest.size() - nameB.size());
	}
	for (const Mod& mod : Mods)
		if (mod.kind == Kind::UMod && mod.id > 0 && mod.id < 45) Names.umod[mod.id] = NamesOf(flag, { static_cast<std::uint8_t>(mod.id) }, Purple);
	Log(false, "monster names: color code %zu byte(s), separator \"%s\"", Names.color.size(), Names.separator.c_str());
}

GameString* WriteNames(GameString* out, std::uint8_t flag, const std::uint8_t* list, std::uint32_t count, std::int32_t color, const char* width,
                       bool elite) noexcept {
	const auto original = At<UModNamesFn>(UModNamesRva);
	if (!out || !list || !Config.enabled || !InGame) return original(out, flag, list, count, color, width);
	struct Entry {
		int  mod;
		int  tier;
	};
	Entry entries[ModCount] {};
	int   n = 0, difficulty = 0;
	AcquireSRWLockShared(&Lock);
	if (const GameMods* g = Last) {
		difficulty = g->difficulty;
		for (int i = 0; i < g->count; ++i) entries[n++] = { g->mods[i].mod, g->mods[i].tier };
		if (InSuperiorZone(*g, CurrentLevel) && n < ModCount) entries[n++] = { g->extra.mod, g->extra.tier };
	}
	ReleaseSRWLockShared(&Lock);
	// Elites: only in terror zones (normal monsters only come here with the terror state).
	const int level = CurrentLevel;
	if (!n || (elite && !(level > 0 && At<InZoneListFn>(InZoneListRva)(level))))
		return original(out, flag, list, count, color, width);
	LearnNames(flag);
	std::uint8_t theirs[9] {};
	for (std::uint32_t i = 0; i < count && i < 9; ++i) {
		bool ours = false;
		for (int e = 0; e < n; ++e) ours |= Mods[entries[e].mod].kind == Kind::UMod && Mods[entries[e].mod].id == list[i];
		if (!ours) theirs[i] = list[i];
	}
	GameString* result = original(out, flag, theirs, count < 9 ? count : 9, color, width);
	const int   top    = Ranges[difficulty].maxTier;
	std::string more;
	for (int e = 0; e < n; ++e) {
		const Mod& mod  = Mods[entries[e].mod];
		const int  tier = elite ? std::min(entries[e].tier + 1, top) : entries[e].tier;
		std::string name = mod.kind == Kind::UMod && mod.id > 0 && mod.id < 45 && !Names.umod[mod.id].empty() ? Names.umod[mod.id] : Names.color + mod.name;
		if (!more.empty() || (result && result->size)) more += Names.separator;
		more += name + " " + Roman(tier);
	}
	if (result)
		for (const char c : more) At<AppendCharFn>(AppendCharRva)(result, c);
	return result;
}

// D2R+0xCF5AD: IsSpecial(unit, with minions) keeps champions, uniques and minions off the purple line.
// Minions have no line of their own: in a TZ Plus game they get the purple one (tiers as elites).
using IsSpecialCheckFn = bool (*)(void* unit, bool minions) noexcept;
constexpr std::uint64_t NameSpecialCallRva = 0xCF5AD, NameTerrorCallRva = 0xCF59B;

// D2R+0xCF59B: the purple line needs the terror state, which the game gives normal monsters only.
// In a TZ Plus terror zone, every monster passes (champions and uniques are still sent to their own line).
void NoteHover(void* unit) noexcept;

bool InClientZone(void* unit) noexcept {
	if (At<TerrorCheckFn>(0x3AF200)(unit)) return true;
	if (!Config.enabled || !InGame) return false;
	AcquireSRWLockShared(&Lock);
	const bool game = Last != nullptr;
	ReleaseSRWLockShared(&Lock);
	const int level = CurrentLevel;
	return game && level > 0 && At<InZoneListFn>(InZoneListRva)(level);
}
// The name bar of the monster under the mouse asks this (D2R+0xCF59B): that monster is the one hovered.
bool HookNameTerror(void* unit) noexcept {
	NoteHover(unit);
	return InClientZone(unit);
}
bool ClientZone(void* unit) noexcept { return InClientZone(unit); }
bool                    NameIsMinion       = false;

bool HookNameSpecial(void* unit, bool minions) noexcept {
	const auto special = At<IsSpecialCheckFn>(0x38E0E0);
	NameIsMinion       = false;
	const bool result  = special(unit, minions);
	if (!result || !minions || !Config.enabled || !InGame || special(unit, false)) return result;
	AcquireSRWLockShared(&Lock);
	const bool game = Last != nullptr;
	ReleaseSRWLockShared(&Lock);
	if (!game) return result;
	NameIsMinion = true;
	return false;
}

GameString* HookNormalNames(GameString* out, std::uint8_t flag, const std::uint8_t* list, std::uint32_t count, std::int32_t color, const char* width) noexcept {
	if (NameIsMinion) return NameIsMinion = false, WriteNames(out, flag, list, count, 4, width, true);
	return WriteNames(out, flag, list, count, color, width, false);
}
GameString* HookEliteNames(GameString* out, std::uint8_t flag, const std::uint8_t* list, std::uint32_t count, std::int32_t color, const char* width) noexcept {
	return WriteNames(out, flag, list, count, color, width, true);
}

template <typename Service>
const Service* Query(const char* name) {
	const Service* service = nullptr;
	if (Context->QueryService(&service) != D2RL::ServiceQueryResult::Success) {
		Log(true, "%s service unavailable: the mods are not shown on screen", name);
		return nullptr;
	}
	return service;
}

void StartDisplay(const D2RL::PluginContext* context) noexcept {
	Lifecycle  = Query<D2RL::LifecycleService>("lifecycle");
	if (!Lifecycle) return;
	using EventKind = D2RL::Lifecycle::GameplayEventKind;
	for (const EventKind kind : { EventKind::GameJoined, EventKind::GameLeft, EventKind::LevelChanged, EventKind::LocalPlayerReady }) {
		const D2RL::Lifecycle::GameplayEventListener listener {
			.structSize = D2RL::Lifecycle::GameplayEventListenerSize,
			.kind       = kind,
			.callback   = OnGameplayEvent,
		};
		D2RL::Lifecycle::ListenerHandle handle = D2RL::Lifecycle::InvalidHandle;
		if (Lifecycle->registerGameplayEventListener(context, &listener, &handle) != D2RL::Lifecycle::Result::Success)
			return Log(true, "could not listen to game events: the mods are not shown on the map");
	}
}

// ---- the TZ Plus window (D2R GUI App): Rules (this game, the rules, every mod with its numbers) and Offering ----
// Console "tzplus", the Controls menu (TZ Plus > Open TZ Plus) or Roran's menu.

namespace Gui = D2RGui;
namespace App = D2RGui::App;

void ProbeClientRecords() noexcept; // 0.0.108 recycle probe
void RecycleClientRecords() noexcept;
void RevealClientZone() noexcept;

// This game, as lines (UI thread).
std::vector<std::string> GameLines() {
	std::vector<std::string> lines;
	AcquireSRWLockShared(&Lock);
	if (const GameMods* g = Last; g && InGame) {
		char head[96];
		if (g->difficulty == 2) std::snprintf(head, sizeof(head), "Hell, terror zone level %d", g->zoneLevel);
		else std::snprintf(head, sizeof(head), "Nightmare act %d, terror zone level %d", g->act.load(), g->zoneLevel);
		lines.push_back(head);
		for (int i = 0; i < g->count; ++i) lines.push_back(std::string(Mods[g->mods[i].mod].name) + " " + Roman(g->mods[i].tier));
		char line[96];
		std::snprintf(line, sizeof(line), "+%d%% Gold Find, +%d%% Magic Find, +%d%% Experience", g->gold, g->magic, g->xp), lines.push_back(line);
		if (g->superior) {
			lines.push_back(std::string("Superior zone: ") + Mods[g->extra.mod].name + " " + Roman(g->extra.tier) + " too");
			std::snprintf(line, sizeof(line), "In it: +%d%% Gold Find, +%d%% Magic Find, +%d%% Experience", g->supGold, g->supMagic, g->supXp), lines.push_back(line);
		}
	} else lines.push_back(InGame ? "No TZ Plus mods in this game" : "Not in a game");
	ReleaseSRWLockShared(&Lock);
	return lines;
}

extern std::atomic<bool> PortalRequested, CloseRequested;

// ---- superior zones: paid with one of each of the 5 Worldstone Shards (inventory, cube or stashes) ----
// Checked on the UI thread when asked (Roran's menu); the shards are destroyed on the game thread once the portal is open.
const D2RL::InventoryService* InventoryApi {};
const D2RL::ItemService*      ItemsApi {};
const D2RL::ThreadService*    ThreadsApi {};
constexpr const char*         ShardCodes[5] { "xa1", "xa2", "xa3", "xa4", "xa5" };
constexpr const char*         ShardNames[5] { "Western", "Eastern", "Southern", "Deep", "Northern" };
std::atomic<bool>             SuperiorPending { false };
SRWLOCK                       ShardLock = SRWLOCK_INIT;
D2RL::PlayerHandle            ShardPlayer {};

struct ShardScan {
	D2RL::ItemHandle found[5] {};
};
D2RL::Inventory::IterationAction __cdecl ScanShard(const D2RL::PluginContext*, const D2RL::Items::ItemInfo* item, void* userData) noexcept {
	auto* scan = static_cast<ShardScan*>(userData);
	for (int i = 0; item && i < 5; ++i)
		if (!scan->found[i] && item->code == D2RL::Items::MakeItemCode(ShardCodes[i][0], ShardCodes[i][1], ShardCodes[i][2], ' ')) scan->found[i] = item->handle;
	return D2RL::Inventory::IterationAction::Continue;
}

std::atomic<std::uint8_t*> ServerGame { nullptr }; // the local game (HookFrameCall), for the shard payment's checks
std::string ZoneOpenProblem(std::uint8_t* game) noexcept;

void __cdecl ShowShardProblem(const D2RL::PluginContext*, void* text) noexcept {
	auto* problem = static_cast<std::string*>(text);
	App::Go(0), App::Open(), App::Notice(*problem, true);
	delete problem;
}

// Game thread: one of each shard found (inventory, cube, stashes) and destroyed, then the superior portal is asked for. Nothing
// is taken and nothing opens when a shard is missing, the zone cannot open, or a shard cannot be taken.
void __cdecl PayShards(const D2RL::PluginContext* context, void*) noexcept {
	AcquireSRWLockExclusive(&ShardLock);
	const D2RL::PlayerHandle player = ShardPlayer;
	ReleaseSRWLockExclusive(&ShardLock);
	std::string problem = InGame.load() ? ZoneOpenProblem(ServerGame.load()) : std::string("Superior zone: not in a game.");
	namespace Items = D2RL::Items;
	ShardScan scan;
	if (problem.empty()) {
		const D2RL::Inventory::ItemFilter filter {
			.structSize    = D2RL::Inventory::ItemFilterSize,
			.containerMask = Items::ContainerBit(Items::ItemContainer::Inventory) | Items::ContainerBit(Items::ItemContainer::Cube) |
			                 Items::ContainerBit(Items::ItemContainer::PersonalStash) | Items::ContainerBit(Items::ItemContainer::SharedStash),
		};
		if (InventoryApi->forEachInventoryItem(context, player, &filter, ScanShard, &scan) != D2RL::Inventory::Result::Success) problem = "Superior zone: your items could not be read.";
	}
	if (problem.empty()) {
		std::string missing;
		for (int i = 0; i < 5; ++i)
			if (!scan.found[i]) missing += (missing.empty() ? "" : ", ") + std::string(ShardNames[i]);
		if (!missing.empty()) problem = "A superior zone takes one of each Worldstone Shard. Missing: " + missing + ".";
	}
	int paid = 0;
	for (int i = 0; problem.empty() && i < 5; ++i) {
		const auto result = ItemsApi->destroyItem(context, player, scan.found[i], Items::SocketedItemPolicy::DestroyContents);
		if (result == Items::Result::Success) ++paid;
		else {
			Log(true, "superior zone: the %s Worldstone Shard could not be taken (result %u)", ShardNames[i], static_cast<unsigned>(result));
			problem = std::string("Superior zone: the ") + ShardNames[i] + " Worldstone Shard could not be taken" + (paid ? " (the others were)." : ".");
		}
	}
	if (!problem.empty()) {
		Log(false, "superior zone not opened: %s", problem.c_str());
		if (ThreadsApi->runOnUiThread(context, ShowShardProblem, new std::string(problem)) != D2RL::Threads::Result::Success) Log(true, "superior zone: %s", problem.c_str());
		return;
	}
	Log(false, "superior zone: 5 Worldstone Shards paid");
	SuperiorPending = true, PortalRequested = true;
}

// UI thread: asks for the payment (the game thread checks and takes the shards, then opens the portal).
bool AskSuperior(std::string& problem) noexcept {
	if (!D2RL::HasInventoryServiceField(InventoryApi, D2RL::InventoryServiceRequiredSize) || !D2RL::HasItemServiceField(ItemsApi, D2RL::ItemServiceRequiredSize) ||
	    !D2RL::HasThreadServiceField(ThreadsApi, D2RL::ThreadServiceRequiredSize))
		return problem = "Superior zones need a newer D2RLoader (inventory, item and thread services).", false;
	D2RL::PlayerHandle player {};
	if (InventoryApi->getLocalPlayer(Context, &player) != D2RL::Inventory::Result::Success) return problem = "Superior zone: no player.", false;
	AcquireSRWLockExclusive(&ShardLock);
	ShardPlayer = player;
	ReleaseSRWLockExclusive(&ShardLock);
	if (ThreadsApi->runOnGameThread(Context, PayShards, nullptr) != D2RL::Threads::Result::Success)
		return problem = "Superior zones only work in your own game.", false;
	return true;
}

std::string TierText(const int (&v)[3], const char* unit) {
	char line[64];
	std::snprintf(line, sizeof(line), "%d%s / %d%s / %d%s", v[0], unit, v[1], unit, v[2], unit);
	return line;
}

// The look of a mod: its icon, colour, a short description and each value it changes at tiers I / II / III.
struct ModLook {
	const char*                             icon;
	Gui::Rgb                                colour;
	std::string                             what;
	std::vector<std::array<std::string, 4>> values; // {value, I, II, III}
};

std::array<std::string, 4> Row(const char* name, const int (&v)[3], const char* before, const char* after) {
	std::array<std::string, 4> out { name };
	for (int i = 0; i < 3; ++i) out[static_cast<std::size_t>(i + 1)] = std::string(before) + std::to_string(v[i]) + after;
	return out;
}

// Values that follow the monster level, for a monster of `level` (0: shown as the rule).
std::array<std::string, 4> ByLevel(const char* name, int level, int (*value)(int level, int tier)) {
	std::array<std::string, 4> out { name };
	for (int t = 1; t <= 3; ++t) out[static_cast<std::size_t>(t)] = std::to_string(value(level, t));
	return out;
}
int CurseLevelAt(int level, int tier) { return std::clamp((level / 5 + 1) * CurseLevelPct[tier - 1] / 100, 1, 99); }
int PoisonAt(int level, int tier) { return std::max(1, level) * PoisonPerLevel[tier - 1]; }
int AuraLevelAt(int level, int tier, int divisor) { return std::clamp(std::max(1, level) / std::max(1, divisor) * AuraPct[tier - 1] / 100, 1, 99); }

ModLook LookOf(const Mod& m, int level = 0) {
	const std::string key = m.key;
	const Gui::Rgb gold { 215, 200, 150 }, red { 230, 90, 60 }, blue { 120, 170, 240 }, yellow { 240, 220, 90 }, green { 120, 210, 90 }, violet { 180, 130, 230 };
	using V = std::vector<std::array<std::string, 4>>;
	if (key == "extra_strong") return { "sword-clash", red, "Hits much harder and more often.", V { { "Damage", "+49%", "+75%", "+100%" }, { "Attack rating", "+33%", "+50%", "+75%" } } };
	if (key == "extra_fast") return { "stopwatch", yellow, "Runs you down and swings faster.", V { Row("Run and walk speed", FastMove, "+", "%"), Row("Attack speed", FastAttack, "+", "%") } };
	if (key == "cursed") return { "pentagram-rose", violet, "Casts Amplify Damage on the players it hits.",
		                          V { level ? ByLevel("Amplify Damage level", level, CurseLevelAt) : Row("Curse level (of the game's)", CurseLevelPct, "", "%") } };
	if (key == "magic_resistant") return { "bolt-shield", gold, "Shrugs off elemental damage.", V { Row("Fire, cold, lightning resistance", MagicRes, "+", "%") } };
	if (key == "fire_enchanted") return { "fire", red, "Burns with every hit, explodes in fire on death.",
		                                  V { Row("Fire resistance", OwnResist, "+", "%"), { "Damage added as fire", "33-50%", "50-75%", "66-100%" } } };
	if (key == "lightning_enchanted") return { "lightning-branches", yellow, "Hits with lightning, sends bolts when struck.",
		                                       V { Row("Lightning resistance", OwnResist, "+", "%"), { "Damage added as lightning", "33-50%", "50-75%", "66-100%" } } };
	if (key == "cold_enchanted") return { "ice-bolt", blue, "Chills with every hit, a frost nova on death.",
		                                  V { Row("Cold resistance", OwnResist, "+", "%"), { "Damage added as cold", "33-50%", "50-75%", "66-100%" } } };
	if (key == "poison_enchanted") return { "poison-bottle", green, "Poisons with every hit (a third with missiles), over 3 seconds.",
		                                    V { level ? ByLevel("Poison damage over 3 seconds", level, PoisonAt) : Row("Poison damage (x monster level)", PoisonPerLevel, "", "x") } };
	if (key == "mana_burn") return { "magic-potion", blue, "Drains your mana with every hit (the game's Mana Burn).", V { Row("Magic resistance", ManaBurnRes, "+", "%") } };
	if (key == "teleportation") return { "portal", violet, "Teleports away when hit (not bosses).", V { Row("Teleport chance when hit", TeleportChance, "", "%") } };
	if (key == "spectral_hit") return { "crystal-ball", violet, "Hits with random elements (the game's Spectral Hit).", V { Row("Fire, cold, lightning resistance", SpectralRes, "+", "%") } };
	if (key == "stone_skin") return { "breastplate", gold, "Tough to hit and to hurt.", V { { "Defense", "x1.5", "x2", "x2.5" }, Row("Physical resistance", StonePhys, "+", "%") } };
	if (key == "multiple_shots") return { "pocket-bow", gold, "Every missile comes with more beside it, normal monsters too (not bosses).",
		                                  V { { "Extra missiles", "+2", "+3", "+4" } } };
	if (key == "tough") return { "heart-bottle", red, "More life.", V { Row("Life", ToughLife, "+", "%") } };
	if (key == "vampiric") return { "vial", red, "Heals from the damage it deals.", V { Row("Life steal", LifeSteal, "", "%") } };
	if (key == "regenerating") return { "anticlockwise-rotation", green, "Heals itself quickly.", V { Row("Life back each second", RegenPct, "", "%") } };
	if (level) {
		std::array<std::string, 4> row { "Aura level" };
		for (int t = 1; t <= 3; ++t) row[static_cast<std::size_t>(t)] = std::to_string(AuraLevelAt(level, t, m.divisor));
		return { "sun", yellow, "An aura for the zone's monsters (one aura a game at most).", V { row } };
	}
	return { "sun", yellow, "An aura for the zone's monsters (one aura a game at most).", V { Row("Aura level (of the elites' level)", AuraPct, "", "%") } };
}

// Colour runs: the library's (App::Red...).
namespace Paint {
std::string Red(const std::string& t) { return App::Red(t); }
std::string Green(const std::string& t) { return App::Green(t); }
std::string Blue(const std::string& t) { return App::Blue(t); }
std::string Gold(const std::string& t) { return App::Gold(t); }
std::string Gray(const std::string& t) { return App::Gray(t); }
std::string Orange(const std::string& t) { return App::Orange(t); }
} // namespace Paint

std::string IconOf(const char* name, Gui::Rgb colour = { 215, 200, 150 }) { return Gui::Icons::Sprite(name, 40, colour); }

// Page 1: this game's terror zone, mods and rewards.
std::vector<App::Item> GameItems() {
	std::vector<App::Item> out;
	out.push_back(App::Card("This game"));
	AcquireSRWLockShared(&Lock);
	if (const GameMods* g = Last; g && InGame) {
		out.push_back(App::Bullet(g->difficulty == 2 ? Paint::Red("Hell") + ": every level terrorized, zone level " + Paint::Gold(std::to_string(g->zoneLevel))
		                                             : Paint::Orange("Nightmare") + ": act " + std::to_string(g->act.load()) + " terrorized, zone level " + Paint::Gold(std::to_string(g->zoneLevel)),
		                          IconOf(g->difficulty == 2 ? "horned-skull" : "death-skull", { 230, 90, 60 })));
		std::vector<std::vector<App::GridCell>> rows;
		for (int i = 0; i < g->count; ++i) {
			const Mod&    m    = Mods[g->mods[i].mod];
			const ModLook look = LookOf(m, g->zoneLevel);
			const int     t    = std::clamp(g->mods[i].tier, 1, 3);
			std::string values, tip = look.what;
			for (const auto& v : look.values) {
				values += (values.empty() ? "" : ", ") + v[static_cast<std::size_t>(t)];
				tip += "\n" + v[0] + ": " + v[static_cast<std::size_t>(t)];
			}
			rows.push_back({ { .text = std::string(m.name) + (m.kind == Kind::Aura ? " aura" : ""), .icon = IconOf(look.icon, look.colour), .tooltip = tip },
			                 { .text = Paint::Gold(Roman(t)), .tooltip = tip },
			                 { .text = values, .tooltip = tip } });
		}
		if (!rows.empty()) out.push_back(App::Grid("", { { "Mod", 0 }, { "Tier", 120 }, { "Value", 220 } }, std::move(rows)));
		out.push_back(App::Bullet("Rewards: " + Paint::Gold("+" + std::to_string(g->gold) + "% gold find") + ", " + Paint::Blue("+" + std::to_string(g->magic) + "% magic find") + ", "
		                              + Paint::Green("+" + std::to_string(g->xp) + "% experience"),
		                          IconOf("gold-stack", { 240, 200, 80 })));
		if (g->superior) {
			const Mod& m = Mods[g->extra.mod];
			out.push_back(App::Bullet(Paint::Orange("Superior zone") + " open: in it, " + Paint::Gold(std::string(m.name) + (m.kind == Kind::Aura ? " aura " : " ") + Roman(g->extra.tier)) +
			                              " too, twice the monsters, and " + Paint::Gold("+" + std::to_string(g->supGold) + "% gold find") + ", " +
			                              Paint::Blue("+" + std::to_string(g->supMagic) + "% magic find") + ", " + Paint::Green("+" + std::to_string(g->supXp) + "% experience"),
			                          IconOf("crystal-cluster", { 200, 120, 240 })));
		}
	} else out.push_back(App::Bullet(InGame ? "No TZ Plus mods in this game" : "Not in a game", IconOf("info")));
	ReleaseSRWLockShared(&Lock);
	out.push_back(App::CardEnd());
	return out;
}

// Page 2: the rules.
std::vector<App::Item> RuleItems() {
	std::vector<App::Item> out;
	out.push_back(App::Card("Terror zones"));
	const auto range = [](int d) { return std::to_string(Ranges[d].minLevel) + "-" + std::to_string(Ranges[d].maxLevel); };
	out.push_back(App::Grid("", { { "Difficulty", 0 }, { "Levels", 190 }, { "Mods", 120 }, { "Tiers", 140 } },
	                        { { { .text = "Normal", .icon = IconOf("castle") }, { .text = "-" }, { .text = "-" }, { .text = "-" } },
	                          { { .text = Paint::Orange("Nightmare"), .icon = IconOf("death-skull", { 230, 150, 60 }) }, { .text = range(1) },
	                            { .text = "1-" + std::to_string(Ranges[1].maxMods) }, { .text = "I-" + Roman(Ranges[1].maxTier) } },
	                          { { .text = Paint::Red("Hell"), .icon = IconOf("horned-skull", { 230, 90, 60 }) }, { .text = range(2) },
	                            { .text = "1-" + std::to_string(Ranges[2].maxMods) }, { .text = "I-" + Roman(Ranges[2].maxTier) } } }));
	out.push_back(App::Bullet("Normal: the game's own terror zone, untouched.", IconOf("castle")));
	out.push_back(App::Bullet("Nightmare: one whole act is terrorized, a new act every 30 minutes.", IconOf("death-skull", { 230, 150, 60 })));
	out.push_back(App::Bullet("Hell: every level is terrorized for the whole game, no rotation.", IconOf("horned-skull", { 230, 90, 60 })));
	out.push_back(App::Bullet("The mods roll once per game: the higher the zone level, the more mods and the higher their tiers.", IconOf("dice-six-faces-five")));
	out.push_back(App::Bullet(Paint::Gold("Champions, uniques, minions and bosses") + " get every mod one tier higher. No monster goes over level 99.", IconOf("rank-3", { 240, 200, 80 })));
	out.push_back(App::CardEnd());

	// rewards
	out.push_back(App::Card("Rewards per mod"));
	std::vector<std::vector<App::GridCell>> rewards;
	for (int t = 1; t <= 3; ++t) {
		const int g = t, m = t - 1, x = t == 3 ? 1 : 0;
		rewards.push_back({ { .text = "Tier " + Roman(t), .icon = IconOf(t == 1 ? "rank-1" : t == 2 ? "rank-2" : "rank-3", { 240, 200, 80 }) },
		                    { .text = Paint::Gold("+" + std::to_string(g * GoldPerPoint) + "%") },
		                    { .text = Paint::Blue(m ? "+" + std::to_string(m * MagicPerPoint) + "%" : "-") },
		                    { .text = Paint::Green(x ? "+" + std::to_string(x * XpPerPoint) + "%" : "-") } });
	}
	out.push_back(App::Grid("", { { "Tier", 0 }, { "Gold", 170 }, { "Magic", 170 }, { "XP", 140 } }, std::move(rewards)));
	out.push_back(App::Bullet("Three tier III mods: " + Paint::Gold("+" + std::to_string(9 * GoldPerPoint) + "% gold find") + ", " + Paint::Blue("+" + std::to_string(6 * MagicPerPoint) + "% magic find")
	                          + ", " + Paint::Green("+" + std::to_string(3 * XpPerPoint) + "% experience") + "."));
	out.push_back(App::CardEnd());

	// Roran
	out.push_back(App::Card("Roran Stronghammer's zones"));
	out.push_back(App::Bullet("At the fire in Harrogath, in Nightmare and Hell: " + Paint::Gold("as many zones as you like") + ", one portal at a time.", IconOf("campfire", { 240, 150, 60 })));
	out.push_back(App::Bullet("An outdoor area half the size of Cold Plains with " + Paint::Red("4x the monsters") + " and x1.5 elite packs, 8 monster types from every act.", IconOf("world")));
	out.push_back(App::Bullet("Its dungeon: x2.25 the density, x2 elite packs; its stairs lead back to Harrogath.", IconOf("castle")));
	out.push_back(App::Bullet("The exit area holds " + Paint::Gold("3 golden chests") + ".", IconOf("open-treasure-chest", { 240, 200, 80 })));
	out.push_back(App::Bullet("Every monster rolls its drops " + Paint::Gold("once more") + ", elites " + Paint::Gold("twice more") + ", and the dungeon's " + Paint::Orange("herald") +
	                              " (it appears when you reach the dungeon's end) " + Paint::Gold("four times more") + ".",
	                          IconOf("swap-bag", { 240, 200, 80 })));
	out.push_back(App::Bullet("Every monster has a " + Paint::Gold("1% chance") + " to drop a flawless gem or a rune (even odds; the rune at Hell's rune odds).", IconOf("gem-pendant", { 120, 170, 240 })));
	out.push_back(App::Bullet("No chipped, flawed or plain gems, no inferior items or throwing potions, only the best potions (Super Healing and Mana, Full Rejuvenation), and gold in fewer, 5x bigger piles; the extra rolls drop no potions.", IconOf("swap-bag")));
	out.push_back(App::Bullet(Paint::Orange("Superior zone") + ": pay Roran one of each of the 5 Worldstone Shards. Twice the monsters, one more mod (in that zone only), a second herald guarding the passage to the chests, and "
	                              + Paint::Gold("x1.5 rewards") + " there.",
	                          IconOf("crystal-cluster", { 200, 120, 240 })));
	out.push_back(App::Bullet("Offer runes (Offering tab) to ban a mod or a monster family from your zones.", IconOf("rune-stone")));
	out.push_back(App::Bullet(Paint::Red("Beware: ") + "these zones mix monsters from every act with this game's mods. Some combinations can be deadly, even for a strong character.",
	                          IconOf("hazard-sign", { 230, 90, 60 })));
	out.push_back(App::CardEnd());

	// every mod: a card each, with the values it changes by tier (level-based ones for this game's zone level)
	int level = 0;
	AcquireSRWLockShared(&Lock);
	if (const GameMods* g = Last; g && InGame) level = g->zoneLevel;
	ReleaseSRWLockShared(&Lock);
	if (level) out.push_back(App::Bullet("Curse, poison and aura values below are for this game's zone level " + Paint::Gold(std::to_string(level)) + ".", IconOf("info")));
	std::string auras;
	for (const Mod& m : Mods)
		if (m.kind == Kind::Aura) auras += (auras.empty() ? "" : ", ") + std::string(m.name);
	for (int i = 0; i < ModCount; ++i) {
		const Mod& m = Mods[i];
		if (m.kind == Kind::Aura && i != ModCount - 1) continue; // the auras: one card, at the end
		const ModLook look = LookOf(m, level);
		const bool    aura = m.kind == Kind::Aura;
		out.push_back(App::Card(aura ? std::string("Auras") : std::string(m.name)));
		out.push_back(App::Bullet(look.what + (aura ? " " + auras + "." : ""), IconOf(look.icon, look.colour)));
		std::vector<std::vector<App::GridCell>> rows;
		if (aura && level)
			for (const Mod& a : Mods) {
				if (a.kind != Kind::Aura) continue;
				std::vector<App::GridCell> row { { .text = a.name } };
				for (int t = 1; t <= 3; ++t) row.push_back({ .text = std::to_string(AuraLevelAt(level, t, a.divisor)) });
				rows.push_back(std::move(row));
			}
		else
			for (const auto& v : look.values) rows.push_back({ { .text = v[0], .tooltip = v[0] }, { .text = v[1] }, { .text = v[2] }, { .text = v[3] } });
		out.push_back(App::Grid("", { { aura && level ? "Aura level" : "Value", 0 }, { "I", 150 }, { "II", 150 }, { "III", 150 } }, std::move(rows)));
		out.push_back(App::CardEnd());
	}

	out.push_back(App::Bullet(Paint::Gray("Which mods can roll, and Nightmare and Hell on or off: the TOML config or I Hate TOMLs."), IconOf("cog")));
	return out;
}

// Offering: the runes, what each bans, the bans. The choices: "Nothing", then the mods, then every monster name of the zones' pool.
constexpr int RuneCount = 8;
const char* const RuneCodes[RuneCount] { "r26", "r27", "r28", "r29", "r30", "r31", "r32", "r33" };
const char* const RuneNames[RuneCount] { "Vex", "Ohm", "Lo", "Sur", "Ber", "Jah", "Cham", "Zod" };
std::vector<Gui::DropDown::Entry> OfferEntries; // UI thread
std::vector<std::string>          EntryIds;     // per entry: "", "mod:<key>", "mon:<name>"
std::string                       OfferTarget[RuneCount];
int                               OfferPick[RuneCount] {};
bool                              OfferHeld[RuneCount] {};
std::string                       OfferCharacter; // whose choices these are

void BuildChoices(); // after the zones' tables (needs their monster pool)
void ApplyBans();
void SaveOfferings();
void LoadOfferings(const std::string& character);
std::string CharacterName();

std::string ChoiceName(const std::string& id) {
	if (id.empty()) return "nothing";
	const auto at = id.find(':');
	return id.compare(0, 4, "mod:") == 0
	         ? [&] { for (const Mod& m : Mods) if (id.compare(4, std::string::npos, m.key) == 0) return std::string(m.name); return id.substr(at + 1); }()
	         : id.substr(at + 1);
}

void OnOfferChanged(int cell, bool held) {
	if (cell < 0 || cell >= RuneCount) return;
	OfferHeld[cell] = held;
	Log(false, "offering: %s Rune %s (%s)", RuneNames[cell], held ? "offered" : "taken back", OfferTarget[cell].empty() ? "nothing chosen" : OfferTarget[cell].c_str());
	ApplyBans();
	SaveOfferings();
	App::Refresh();
}

std::vector<App::Item> OfferingItems() {
	if (OfferEntries.size() < 3 && InGame.load()) BuildChoices();
	for (int i = 0; i < RuneCount; ++i) { // the choices as saved (they can change on loading another character)
		OfferPick[i] = 0;
		for (std::size_t k = 0; k < EntryIds.size(); ++k)
			if (!OfferTarget[i].empty() && EntryIds[k] == OfferTarget[i]) OfferPick[i] = static_cast<int>(k);
	}
	std::vector<App::Item> out;
	out.push_back(App::Text("Offer one of each rune, Vex to Zod. Each bans what you choose for it: a mod from the next game, a monster from the next zone. "
	                        "Take a rune back to lift its ban."));
	out.push_back(App::Cells([](int c) {
		if (c < 0 || c >= RuneCount) return std::string();
		const std::string what = ChoiceName(OfferTarget[c]);
		return std::string(RuneNames[c]) + " Rune: " + (OfferHeld[c] && !OfferTarget[c].empty() ? "bans " + what : OfferTarget[c].empty() ? "choose what it bans below" : "would ban " + what);
	}));
	out.push_back(App::Section("What each rune bans"));
	for (int i = 0; i < RuneCount; ++i)
		out.push_back(App::Entries(std::string(RuneNames[i]) + " Rune", &OfferPick[i], OfferEntries)
		                  .Filter()
		                  .Tip("Banned while the rune is offered")
		                  .OnChange([i] {
			                  const int k       = OfferPick[i];
			                  OfferTarget[i]    = k >= 0 && k < static_cast<int>(EntryIds.size()) ? EntryIds[static_cast<std::size_t>(k)] : std::string();
			                  for (int j = 0; j < RuneCount; ++j) // one rune a choice
				                  if (j != i && !OfferTarget[i].empty() && OfferTarget[j] == OfferTarget[i]) OfferTarget[j].clear();
			                  ApplyBans();
			                  SaveOfferings();
		                  }));
	return out;
}

// ---- the fire barbarian (an Act 5 Combatant in Harrogath): a click on him opens his menu ----
using HoveredUnitFn = void* (*)(int index) noexcept;     // the unit under the mouse of a local player (D2R+0xF1900)
int TalkLogs = 0;

// The label of the unit under the mouse (D2R+0xC0420 (unit), called at 0x880AA5/0x880AE3/0x880B0C): the last one seen.
using LabelFn = std::uint64_t (*)(void* unit, std::uint64_t, std::uint64_t, std::uint64_t) noexcept;
constexpr std::uint64_t LabelRva = 0xC0420, LabelCalls[] { 0x880AA5, 0x880AE3, 0x880B0C };
std::atomic<void*>         LastLabel { nullptr };
std::atomic<std::uint64_t> LastLabelTick { 0 };
int                        LabelLogs = 0;
std::uint32_t              LabelLogged[32] {};

void NoteHover(void* unit) noexcept {
	if (unit) {
		LastLabel = unit, LastLabelTick = GetTickCount64();
		const std::uint32_t key = (Field<std::uint32_t>(unit, 0) << 16) | (Field<std::uint32_t>(unit, 4) & 0xFFFF);
		if (Field<std::uint32_t>(unit, 0) == 1 && LabelLogs < 32 && std::find(LabelLogged, LabelLogged + LabelLogs, key) == LabelLogged + LabelLogs)
			LabelLogged[LabelLogs++] = key, Log(false, "hover: monster class %u (unit %u) shows its name", Field<std::uint32_t>(unit, 4), Field<std::uint32_t>(unit, 8));
	}
}

std::uint64_t HookLabel(void* unit, std::uint64_t b, std::uint64_t c, std::uint64_t d) noexcept {
	NoteHover(unit);
	return At<LabelFn>(LabelRva)(unit, b, c, d);
}

// Diagnostics: every fire barbarian the client knows, with each check of the game's "can be selected" test
// (0x9B840: 0x34F8D0 must be 0, 0x971E0 player-vs-unit, unit flags +0x124 bit 1 targetable, flagsEx +0x128 0x80).
int BarbDumps = 0;
void DumpBarbarians() noexcept {
	using UnitFlagFn   = int (*)(void* unit) noexcept;
	using UnitFlagExFn = int (*)(void* unit, std::uint32_t mask) noexcept;
	using CanFn        = int (*)(void* player, void* unit, int skill) noexcept;
	using SelectFn     = int (*)(void* unit, int x, int y, int mode, int a5) noexcept;
	using ClientPlayer = void* (*)(int index) noexcept;
	using ModeFn       = std::uint8_t (*)(void* unit) noexcept;
	using Ms2Fn        = std::uint8_t* (*)(std::uint8_t mode, int monster) noexcept;
	using CoordsFn = void (*)(void* unit, void* coord) noexcept;
	static std::uint32_t seen[512] {};
	static int           seenCount = 0;
	if (BarbDumps >= 200) return;
	++BarbDumps;
	const int index  = At<LocalIndexFn>(0x8B2D0)();
	void*     player = At<ClientPlayer>(0x9A480)(index);
	std::int32_t at[2] {};
	if (player) At<CoordsFn>(0x34A040)(player, at);
	Log(false, "barb dump %d: player at %d,%d", BarbDumps, at[0], at[1]);
	try {
		for (const std::uint32_t type : { 1u, 2u, 5u }) { // monsters, objects, tiles
			auto* table = reinterpret_cast<std::uint8_t*>(Base + 0x2A23910 + type * 0x400); // client units: 128 lists (next +0x158)
			for (int bucket = 0; bucket < 128; ++bucket) {
				int guard = 0;
				for (auto* u = Field<std::uint8_t*>(table, bucket * 8); u && guard < 256; u = Field<std::uint8_t*>(u, 0x158), ++guard) {
					if (Field<std::uint32_t>(u, 0) != type) continue;
					const std::uint32_t cls = Field<std::uint32_t>(u, 4);
					const std::uint32_t id  = Field<std::uint32_t>(u, 8);
					const std::uint32_t key = type << 28 | (id & 0x0FFFFFFF);
					if (std::find(seen, seen + seenCount, key) != seen + seenCount || seenCount >= 512) continue;
					std::int32_t xy[2] {};
					At<CoordsFn>(0x34A040)(u, xy);
					if (player && (std::abs(xy[0] - at[0]) > 40 || std::abs(xy[1] - at[1]) > 40)) continue; // log it once it's near
					seen[seenCount++] = key;
					if (type != 1) {
						Log(false, "barb dump %d: %s %u class %u at %d,%d anim %u flags 0x%08X ex 0x%08X", BarbDumps, type == 2 ? "object" : "tile", id, cls, xy[0], xy[1],
						    Field<std::uint32_t>(u, 0xC), Field<std::uint32_t>(u, 0x124), Field<std::uint32_t>(u, 0x128));
						continue;
					}
					const std::uint8_t  mode = At<ModeFn>(0x34A0E0)(u);
					const std::uint8_t* ms2  = At<Ms2Fn>(0x975B0)(mode, static_cast<int>(cls));
					Log(false, "barb dump %d: unit %u class %u at %d,%d anim %u flags 0x%08X ex 0x%08X | bank %u monstats2 flags 0x%X | 34F8D0 %d targetable %d ex80 %d canInteract %d selectable %d",
					    BarbDumps, id, cls, xy[0], xy[1], Field<std::uint32_t>(u, 0xC), Field<std::uint32_t>(u, 0x124), Field<std::uint32_t>(u, 0x128), mode,
					    ms2 ? Field<std::uint32_t>(ms2, 4) : 0xFFFFFFFFu, At<UnitFlagFn>(0x34F8D0)(u), At<UnitFlagFn>(0x3500E0)(u), At<UnitFlagExFn>(0x34FB00)(u, 0x80),
					    player ? At<CanFn>(0x971E0)(player, u, -1) : -1, At<SelectFn>(0x9B840)(u, 0, 0, -1, -1));
				}
			}
		}
	} catch (...) {
		Log(true, "barb dump: failed while reading the client units");
	}
}

// ---- Roran's menu: the game's own NPC menu (npcmenu.cpp), opened on the client alone ----
// The menu table: a vector at D2R+0x2A48830 {rows, count, capacity} of 0x48-byte rows {+0 word monster, +4 dword lines
// (with Cancel), +8 5 words string indexes, +0x18 5 callbacks bool(byte)}, built at start (D2R+0x360D0) with the allocator
// D2R+0x12063C0() (vtable +8 alloc(size, align)). The menu: D2R+0x1147A0(byte) builds it for the NPC in the globals
// (+0x2A4875C unit id, +0x2A48760 talking, +0x2A48764 monster), once UI state 8 (the NPC menu) is opened by D2R+0xCD7C0(8, 0).
// Its lines' texts come from D2R+0x3E2B730(index), called at D2R+0x114CDC: ours answer our indexes. The game's Cancel
// (D2R+0x112C30) ends the talk through D2R+0x10DE80, which tells the server (packet 0x30 at D2R+0x10E2AD): skipped for Roran,
// the server never started a talk with him.
constexpr std::uint64_t NpcMenusRva = 0x2A48830, NpcIdRva = 0x2A4875C, NpcTalkingRva = 0x2A48760, NpcClassRva = 0x2A48764, NpcMenuRva = 0x2A487B0;
constexpr std::uint64_t NpcMenuBuildRva = 0x1147A0, UiOpenRva = 0xCD7C0, NpcCancelRva = 0x112C30, AllocatorRva = 0x12063C0;
constexpr std::uint64_t MenuTextCall = 0x114CDC, StringByIndexRva = 0x3E2B730, NpcPacketCall = 0x10E2AD, SendPacket5Rva = 0xEC6E0;
constexpr std::size_t   NpcMenuRow = 0x48;
constexpr std::uint32_t RoranMenuClass = 534; // act5pow
constexpr std::uint16_t TextPortal = 0xF7A0, TextRules = 0xF7A1, TextSuperior = 0xF7A2, TextAct = 0xF7A3;
// The act of the next zone (0.0.121), picked on Roran's menu: 0 random, else ZonePairs[choice - 1].
std::atomic<int>      ZoneActChoice { 0 };
constexpr const char* ZoneActTexts[6] { "Act: random", "Act 1: Cold Plains and Cave", "Act 2: Rocky Waste and Stony Tomb", "Act 3: Upper Kurast and Sewers",
	                                    "Act 4: City of the Damned and River of Flame", "Act 5: Frozen Tundra and Glacial Trail" };
std::atomic<std::uint32_t> RoranUnitId { 0 }, RoranTalkId { 0 };
bool                       MenuHooked = false;

using MenuCallbackFn = bool (*)(std::uint8_t) noexcept;
using SendPacket5Fn  = void (*)(std::uint8_t command, std::uint32_t value) noexcept;

const char* HookMenuText(std::uint32_t index) noexcept {
	if (index == TextPortal) return ZonePortalOpen.load() ? "Close the portal" : ZoneUnloading.load() ? "Closing previous zone" : "Open a portal to a terror zone";
	if (index == TextRules) return "Rules and offerings";
	if (index == TextAct) return ZoneActTexts[ZoneActChoice.load() % 6];
	if (index == TextSuperior) return "Open a superior terror zone (5 Worldstone Shards)";
	return At<const char* (*)(std::uint32_t) noexcept>(StringByIndexRva)(index);
}

void HookNpcPacket(std::uint8_t command, std::uint32_t value) noexcept {
	if (command == 0x30 && value && value == RoranTalkId.load()) {
		RoranTalkId = 0;
		return Log(false, "Roran: menu closed (no server talk to end)");
	}
	At<SendPacket5Fn>(SendPacket5Rva)(command, value);
}

bool __cdecl RoranPortal(std::uint8_t a) noexcept {
	const bool result = At<MenuCallbackFn>(NpcCancelRva)(a);
	if (!ZonePortalOpen.load() && ZoneUnloading.load()) return result; // "Closing previous zone": nothing to do
	Gui::Commands::Post(ZonePortalOpen.load() ? "zone-close" : "zone-open");
	return result;
}

bool __cdecl RoranSuperior(std::uint8_t a) noexcept {
	const bool result = At<MenuCallbackFn>(NpcCancelRva)(a);
	Gui::Commands::Post("zone-open-superior");
	return result;
}

// The act line: the next act, the menu stays up (RefreshRoranMenu builds it again with the new text).
bool __cdecl RoranAct(std::uint8_t) noexcept {
	ZoneActChoice = (ZoneActChoice.load() + 1) % 6;
	Log(false, "Roran: next zone %s", ZoneActTexts[ZoneActChoice.load()]);
	return true;
}

bool __cdecl RoranRules(std::uint8_t a) noexcept {
	const bool result = At<MenuCallbackFn>(NpcCancelRva)(a);
	Gui::Commands::Post("a.toggle");
	return result;
}

// Roran's menu lines: no superior zone line while a zone portal is open (one portal at a time). UI thread, before a menu opens.
std::uint8_t* RoranRow = nullptr;
void SyncRoranMenu() noexcept {
	static int shown = -1;
	if (!RoranRow) return;
	const bool open = ZonePortalOpen.load() || ZoneUnloading.load(); // both: first line + Rules, no superior line
	if (shown == static_cast<int>(open)) return;
	shown = open;
	const std::uint16_t texts[4] { TextPortal, open ? TextRules : TextAct, open ? std::uint16_t(0) : TextSuperior, open ? std::uint16_t(0) : TextRules };
	const void* calls[4] { reinterpret_cast<const void*>(&RoranPortal), open ? reinterpret_cast<const void*>(&RoranRules) : reinterpret_cast<const void*>(&RoranAct),
		                   open ? nullptr : reinterpret_cast<const void*>(&RoranSuperior), open ? nullptr : reinterpret_cast<const void*>(&RoranRules) };
	for (int i = 0; i < 4; ++i) SetField<std::uint16_t>(RoranRow, 8 + i * 2, texts[i]), SetField<const void*>(RoranRow, 0x18 + i * 8, calls[i]);
	SetField<std::uint32_t>(RoranRow, 4, open ? 3 : 5); // lines + Cancel
}

// 0.0.116: Roran's menu, while it is up, follows the zone's state (portal open, closing previous zone, a zone can open):
// the game's menu widget (D2R+0x2A487B0) is destroyed as the game does before another dialog (D2R+0x1E9390, then the global
// cleared, D2R+0x112C80) and built again for the same talk (D2R+0x1147A0), so its lines change without talking again.
constexpr std::uint64_t MenuDestroyRva = 0x1E9390;
void RefreshRoranMenu() noexcept {
	static int built = -1; // the state the menu up was built for (-1: no Roran menu up)
	auto*      menu  = reinterpret_cast<void**>(Base + NpcMenuRva);
	const bool roran = *menu && Field<std::int16_t>(reinterpret_cast<void*>(Base + NpcClassRva), 0) == static_cast<std::int16_t>(RoranMenuClass) &&
	                   Field<std::uint32_t>(reinterpret_cast<void*>(Base + NpcTalkingRva), 0);
	const int  state = (ZonePortalOpen.load() ? 2 : 0) | (ZoneUnloading.load() ? 1 : 0) | ZoneActChoice.load() << 2;
	if (!roran) return void(built = -1);
	if (built < 0) return void(built = state);
	if (built == state) return;
	built = state;
	At<void (*)(void*) noexcept>(MenuDestroyRva)(*menu);
	*menu = nullptr;
	At<void (*)(std::uint8_t) noexcept>(NpcMenuBuildRva)(0);
	Log(!*menu, "Roran: menu %s for the zone's new state (%d)", *menu ? "rebuilt" : "could not be rebuilt", state);
}

// Our row in the game's menu table (once: a copy of the table one row longer, the old one left as it is).
bool RoranMenuRow() noexcept {
	static int state = 0; // 1 done, -1 failed
	if (state) return state > 0;
	state    = -1;
	auto* vec  = reinterpret_cast<std::uint8_t*>(Base + NpcMenusRva);
	auto* rows = Field<std::uint8_t*>(vec, 0);
	const auto count = Field<std::uint64_t>(vec, 8);
	if (!rows || count == 0 || count > 200 || Field<std::uint64_t>(vec, 0x10) < count) return Log(true, "Roran: the game's NPC menu table is not as expected (%llu rows)", static_cast<unsigned long long>(count)), false;
	const std::uint8_t* larzuk = nullptr;
	for (std::uint64_t i = 0; i < count; ++i) {
		const std::uint8_t* row = rows + i * NpcMenuRow;
		if (Field<std::int16_t>(row, 0) == static_cast<std::int16_t>(RoranMenuClass)) return state = 1, true;
		if (Field<std::int16_t>(row, 0) == 511) larzuk = row;
	}
	if (!larzuk) larzuk = rows;
	using AllocFn = void* (*)(void* self, std::uint64_t size, std::uint64_t align) noexcept;
	void* allocator = At<void* (*)() noexcept>(AllocatorRva)();
	auto* fresh     = allocator ? static_cast<std::uint8_t*>((*reinterpret_cast<AllocFn* const*>(allocator))[1](allocator, (count + 1) * NpcMenuRow, 0x10)) : nullptr;
	if (!fresh) return Log(true, "Roran: no memory for his menu row"), false;
	std::memcpy(fresh, rows, count * NpcMenuRow);
	std::uint8_t* row = fresh + count * NpcMenuRow;
	std::memcpy(row, larzuk, NpcMenuRow);
	SetField<std::int16_t>(row, 0, static_cast<std::int16_t>(RoranMenuClass));
	SetField<std::uint32_t>(row, 4, 5); // 4 lines + Cancel
	for (int i = 0; i < 5; ++i) SetField<std::uint16_t>(row, 8 + i * 2, 0), SetField<const void*>(row, 0x18 + i * 8, nullptr);
	SetField<std::uint16_t>(row, 8, TextPortal), SetField<std::uint16_t>(row, 10, TextAct), SetField<std::uint16_t>(row, 12, TextSuperior);
	SetField<std::uint16_t>(row, 14, TextRules);
	SetField<const void*>(row, 0x18, reinterpret_cast<const void*>(&RoranPortal));
	SetField<const void*>(row, 0x20, reinterpret_cast<const void*>(&RoranAct));
	SetField<const void*>(row, 0x28, reinterpret_cast<const void*>(&RoranSuperior));
	SetField<const void*>(row, 0x30, reinterpret_cast<const void*>(&RoranRules));
	RoranRow = row;
	SetField<std::uint8_t*>(vec, 0, fresh);
	SetField<std::uint64_t>(vec, 0x10, count + 1);
	SetField<std::uint64_t>(vec, 8, count + 1);
	Log(false, "Roran: menu row added to the game's NPC menus (row %llu)", static_cast<unsigned long long>(count));
	return state = 1, true;
}

// UI thread: the menu for Roran (unit id), as the game opens it when the server starts a talk.
bool OpenRoranMenu(std::uint32_t id) noexcept {
	if (!MenuHooked || !id || !RoranMenuRow()) return false;
	if (Field<void*>(reinterpret_cast<void*>(Base + NpcMenuRva), 0)) return true; // a menu is up
	if (Field<std::uint32_t>(reinterpret_cast<void*>(Base + NpcTalkingRva), 0)) return Log(true, "Roran: you are already talking to someone"), true;
	SetField<std::uint32_t>(reinterpret_cast<void*>(Base + NpcIdRva), 0, id);
	SetField<std::int16_t>(reinterpret_cast<void*>(Base + NpcClassRva), 0, static_cast<std::int16_t>(RoranMenuClass));
	SetField<std::uint32_t>(reinterpret_cast<void*>(Base + NpcTalkingRva), 0, 1);
	RoranTalkId = id;
	if (!At<bool (*)(int, std::uint8_t) noexcept>(UiOpenRva)(8, 0)) {
		SetField<std::uint32_t>(reinterpret_cast<void*>(Base + NpcTalkingRva), 0, 0), RoranTalkId = 0;
		return Log(true, "Roran: the game would not open its NPC menu"), false;
	}
	At<void (*)(std::uint8_t) noexcept>(NpcMenuBuildRva)(0);
	const bool open = Field<void*>(reinterpret_cast<void*>(Base + NpcMenuRva), 0) != nullptr;
	Log(!open, "Roran: menu %s (unit %u)", open ? "opened" : "not built", id);
	return open;
}

// The client's Roran: unit flag +0x124 bit 2 ("can be attacked") cleared, as on the town NPCs. With it set, the client's click
// (D2R+0x102490) takes him for a monster it cannot attack in town and does nothing; without it, it goes to the NPC path
// (D2R+0x101910): walk to him, then ask the server to talk (packet 0x2F), as for Larzuk.
void* ClientMonster(std::uint32_t cls) noexcept {
	auto* table = reinterpret_cast<std::uint8_t*>(Base + 0x2A23910 + 1 * 0x400); // client units: 128 lists (next +0x158)
	for (int bucket = 0; bucket < 128; ++bucket) {
		int guard = 0;
		for (auto* u = Field<std::uint8_t*>(table, bucket * 8); u && guard < 256; u = Field<std::uint8_t*>(u, 0x158), ++guard)
			if (Field<std::uint32_t>(u, 0) == 1 && Field<std::uint32_t>(u, 4) == cls) return u;
	}
	return nullptr;
}

void RoranTalkTick(bool now = false) noexcept {
	static ULONGLONG last = 0;
	if (!MenuHooked || !InGame.load() || CurrentLevel.load() != 109) return;
	if (const ULONGLONG tick = GetTickCount64(); now || tick - last > 250) last = tick;
	else return;
	if (void* roran = ClientMonster(RoranMenuClass); roran && (Field<std::uint32_t>(roran, 0x124) & 4)) {
		SetField<std::uint32_t>(roran, 0x124, Field<std::uint32_t>(roran, 0x124) & ~4u);
		static int logs = 0;
		if (logs < 10) ++logs, Log(false, "Roran: client unit %u marked as an NPC (not attackable)", Field<std::uint32_t>(roran, 8));
	}
}

bool OnGameMessage(UINT message, WPARAM, LPARAM) {
	if (message != WM_LBUTTONDOWN || !InGame.load()) return false;
	const int index = At<LocalIndexFn>(0x8B2D0)();
	void*     unit  = index >= 0 && index < 8 ? At<HoveredUnitFn>(0xF1900)(index) : nullptr;
	if (TalkLogs < 20 && CurrentLevel.load() == 109)
		++TalkLogs, Log(false, "click: level %d, player %d, unit under the mouse %p (type %d, class %d, id %u)", CurrentLevel.load(), index, unit,
		                unit ? static_cast<int>(Field<std::uint32_t>(unit, 0)) : -1, unit ? static_cast<int>(Field<std::uint32_t>(unit, 4)) : -1,
		                unit ? Field<std::uint32_t>(unit, 8) : 0u);
	if (CurrentLevel.load() == 109) DumpBarbarians();
	if (CurrentLevel.load() != 109 || !unit || Field<std::uint32_t>(unit, 0) != 1) return false;
	const std::uint32_t cls = Field<std::uint32_t>(unit, 4);
	if (cls != 534) return false; // act5pow: Roran Stronghammer
	RoranUnitId = Field<std::uint32_t>(unit, 8);
	if (!MenuHooked) Gui::Commands::Post("roran"); // no NPC: his click opens the window
	else RoranTalkTick(true); // an NPC to the client: it walks you over and asks the server to talk (packet 0x2F)
	return false; // the click goes on: you walk to him
}


// ---- Roran's look: heavy armor and the Horadric Malus at his belt ----
// His HD definition is ours (see HookDefName): "d2rloader/tz-plus/roran" for act5pow, registered with the resource service at
// load: act5pow's own skeleton, animations and body (act5pow/torso.model, as a base always shown), a Townguard's heavy torso (with
// its head look-at) and medium shoulder pieces over it, every piece on act5pow's one part code (torso "lit": a part-less
// piece is not drawn past the first, and an attachment without a part fails "Unknown part name"), and the Horadric Malus model (hammer/horadric_malus) on his right hip: grip at the knee (R_Calf), oriented on the foot (R_Foot): the model points away from that bone (0.0.95, oriented on R_Thigh, hung down from the knee), so head up. (0.0.83: act5barb1's body_young does not show on act5pow's
// skeleton; 0.0.84: act5barb1's skeleton and state machine left him in a T-pose.)
constexpr const char* RoranDefName = "d2rloader/tz-plus/roran";
constexpr const char* RoranDefPath = "data/hd/character/enemy/d2rloader/tz-plus/roran.json";
constexpr const char* RoranDef = R"JSON({"dependencies":{"particles":[],"models":[{"path":"data/hd/character/enemy/act5pow/torso.model"},{"path":"data/hd/character/enemy/act5barb1/special1_med.model"},{"path":"data/hd/character/enemy/act5barb1/special2_med.model"},{"path":"data/hd/character/enemy/act5barb1/torso_hvy.model"}],"skeletons":[{"path":"data/hd/character/npc/qual-kehk/skeleton/qual-kehk.skeleton"}],"animations":[],"textures":[{"path":"data/hd/character/common/common_hair1_FLOW.texture"},{"path":"data/hd/character/common/common_hair1_HRT.texture"},{"path":"data/hd/character/common/common_ktint.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_armor_hvy_alb.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_armor_hvy_nrm.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_armor_hvy_orm.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_armor_med_alb.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_armor_med_nrm.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_armor_med_orm.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_body_alb.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_body_nrm.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_body_orm.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_body_SSS.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_hair_ALB.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_head_SSS.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_head_young_alb.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_head_young_nrm.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_head_young_orm.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_armor_lit_alb.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_armor_lit_nrm.texture"},{"path":"data/hd/character/enemy/act5barb1/textures/act5barb_armor_lit_orm.texture"}],"physics":[],"json":[{"path":"data/hd/character/npc/qual-kehk/qual-kehk_state_machine.json"},{"path":"data/hd/items/weapon/hammer/horadric_malus.json"}],"variantdata":[{"path":"data/hd/character/enemy/act5pow/act5pow_variant.json"}],"objecteffects":[],"other":[]},"type":"UnitDefinition","name":"roran","entities":[{"type":"Entity","name":"entity_root","id":3706763854,"components":[{"type":"UnitRootComponent","name":"component_root","state_machine_filename":"data/hd/character/npc/qual-kehk/qual-kehk_state_machine.json","doNotInheritRotation":false,"rotationOverride":{"x":0.0,"y":0.3826834,"z":0.0,"w":0.9238795},"doNotUseHDHeight":false,"hideAllMeshWhenInOpenedMode":false,"onCreateEventName":"","animations":[]},{"type":"SkeletonDefinitionComponent","name":"component_skeleton","filename":"data/hd/character/npc/qual-kehk/skeleton/qual-kehk.skeleton","enableWeaponAttachInertialization":false},{"type":"VariantDefinitionComponent","name":"component_variant","filename":"data/hd/character/enemy/act5pow/act5pow_variant.json"},{"type":"IKComponent","name":"entity_root_IK","preset":{"type":"IKPreset","name":"Default_Biped_VV","footIKSetup":[{"type":"FootIKSetup","name":"Default_Biped_VV_footIKSetup_0","footBoneName":"R_Foot","kneeBoneName":"R_Calf","hipBoneName":"R_Thigh","locationTrackName":"R_IK_position","enabledTrackName":"R_FKIK","hyperExtensionStart":0.0,"hyperExtensionScale":1.0,"defaultEnabled":false,"kneeRotationAxis":2,"flipKneeRotationAxis":false},{"type":"FootIKSetup","name":"Default_Biped_VV_footIKSetup_1","footBoneName":"L_Foot","kneeBoneName":"L_Calf","hipBoneName":"L_Thigh","locationTrackName":"L_IK_position","enabledTrackName":"L_FKIK","hyperExtensionStart":0.0,"hyperExtensionScale":1.0,"defaultEnabled":false,"kneeRotationAxis":2,"flipKneeRotationAxis":false}]}},{"type":"FidgetAnimationComponent","name":"entity_root_FidgetAnimation","neutralSet":{"type":"FidgetAnimationSet","name":"entity_root_FidgetAnimation_neutralSet","options":[{"type":"FidgetAnimationOption","name":"entity_root_FidgetAnimation_neutralSet_options_0","stateName":"fidget01","weight":1.0,"cooldownMin":0.0,"cooldownMax":0.0}],"firstFidgetDelayMin":4.0,"firstFidgetDelayMax":7.0,"subsequentFidgetDelayMin":4.0,"subsequentFidgetDelayMax":7.0},"townNeutralSet":{},"frontendSet":{},"characterSelectSet":{}},{"type":"LookAtAnimationControlComponent","name":"entity_root_LookAtAnimationControl","controlOverrides":[],"aimLayerName":"Aim_Head","blendInTime":0.25,"blendOutTime":0.25},{"type":"AimLayersComponent","name":"entity_root_AimLayers","aimLayers":[{"type":"AimLayerSetup","name":"entity_root_AimLayers_aimLayers_0","layerName":"Aim_Head","yawAnimationState":"HeadAimLayer_Yaw","yawOutOfRangeBehavior":2,"yawAngleOffset":0.0,"pitchAnimationState":"HeadAimLayer_Pitch","pitchOutOfRangeBehavior":0,"pitchAngleOffset":0.0,"aimLocationTrackName":"aim_location","aimDampingFactor":0.15,"aimTarget":2}]}]},{"type":"Entity","name":"entity_basebody","id":3170002001,"components":[{"type":"ModelDefinitionComponent","name":"entity_basebody_ModelDefinition","filename":"data/hd/character/enemy/act5pow/torso.model","visibleLayers":1,"lightMask":19,"shadowMask":3,"ghostShadows":false,"floorModel":false,"terrainBlendEnableYUpBlend":false,"terrainBlendMode":1}]},{"type":"Entity","name":"entity_torso_hvy","id":3170002002,"components":[{"type":"UnitPartComponent","name":"entity_torso_hvy_part","part":"torso","variant":"lit"},{"type":"ModelDefinitionComponent","name":"component_model_torso_hvy","filename":"data/hd/character/enemy/act5barb1/torso_hvy.model","visibleLayers":1,"lightMask":19,"shadowMask":3,"ghostShadows":false,"floorModel":false,"terrainBlendEnableYUpBlend":false,"terrainBlendMode":1}]},{"type":"Entity","name":"entity_special1_med","id":3170002003,"components":[{"type":"UnitPartComponent","name":"entity_special1_med_part","part":"torso","variant":"lit"},{"type":"ModelDefinitionComponent","name":"component_model_special1_med","filename":"data/hd/character/enemy/act5barb1/special1_med.model","visibleLayers":1,"lightMask":19,"shadowMask":3,"ghostShadows":false,"floorModel":false,"terrainBlendEnableYUpBlend":false,"terrainBlendMode":1}]},{"type":"Entity","name":"entity_special2_med","id":3170002004,"components":[{"type":"UnitPartComponent","name":"entity_special2_med_part","part":"torso","variant":"lit"},{"type":"ModelDefinitionComponent","name":"component_model_special2_med","filename":"data/hd/character/enemy/act5barb1/special2_med.model","visibleLayers":1,"lightMask":19,"shadowMask":3,"ghostShadows":false,"floorModel":false,"terrainBlendEnableYUpBlend":false,"terrainBlendMode":1}]},{"type":"Entity","name":"entity_belt_maul","id":3170002005,"components":[{"type":"UnitPartComponent","name":"entity_belt_maul_part","part":"torso","variant":"lit"},{"type":"ModelDefinitionComponent","name":"component_model_belt_maul","filename":"","visibleLayers":1,"lightMask":19,"shadowMask":3,"ghostShadows":false,"floorModel":false,"terrainBlendEnableYUpBlend":false,"terrainBlendMode":1},{"type":"UnitAttachmentComponent","name":"entity_belt_maul_UnitAttachment","filename":"data/hd/items/weapon/hammer/horadric_malus.json","overrideBoneName":"R_Thigh","orientTowardBoneName":"","attachmentTransform":{"type":"Transform","name":"entity_belt_maul_UnitAttachment_attachmentTransform","translation":{"x":0.35,"y":0.0,"z":0.12},"rotation":{"x":0.0,"y":0.0,"z":90.0},"scale":{"x":1.0,"y":1.0,"z":1.0}},"attachmentStateMachineFilename":"","part":"torso","variant":"lit"}]}]})JSON";

void RegisterRoranLook(const D2RL::PluginContext* context) noexcept {
	const D2RL::ResourceService* resources = nullptr;
	if (context->QueryService(&resources) != D2RL::ServiceQueryResult::Success || !D2RL::HasResourceServiceField(resources, D2RL::ResourceServiceRequiredSize))
		return Log(true, "Roran keeps his look: no resource service");
	const D2RL::Resources::ResourceRegistration file { .structSize = D2RL::Resources::ResourceRegistrationSize, .flags = 0, .path = RoranDefPath, .bytes = RoranDef,
		                                               .byteCount = std::strlen(RoranDef) };
	D2RL::Resources::RegistrationHandle handle = D2RL::Resources::InvalidHandle;
	if (resources->registerResource(context, &file, &handle) != D2RL::Resources::Result::Success) return Log(true, "Roran keeps his look: %s was refused", RoranDefPath);
	// the same file for the npc folder (D2R+0x6631A0 picks "npc" over "enemy" by a MonStats2 flag)
	constexpr const char* npcPath = "data/hd/character/npc/d2rloader/tz-plus/roran.json";
	D2RL::Resources::ResourceRegistration npc = file;
	npc.path                                  = npcPath;
	D2RL::Resources::RegistrationHandle npcHandle = D2RL::Resources::InvalidHandle;
	if (resources->registerResource(context, &npc, &npcHandle) != D2RL::Resources::Result::Success) Log(true, "Roran look: %s was refused", npcPath);
}

// His definition's name: D2R+0x6631A0 builds "data/hd/character/enemy/<name>.json" with the name from D2R+0x662440(mapper, unit,
// unit type, class), called at D2R+0x6633EA. That call is chained (Merc Gear Models sends it to its own answer first, so whatever
// it calls now is called) and act5pow becomes ours. Patched on joining the first game: every plugin has loaded by then.
using DefNameFn = const char* (*)(void* mapper, void* unit, int unitType, int classId) noexcept;
constexpr std::uint64_t DefNameCallRva = 0x6633EA;
DefNameFn               PrevDefName = nullptr;

std::atomic<int> DefNameLogs { 0 };

const char* HookDefName(void* mapper, void* unit, int unitType, int classId) noexcept {
	const char* name = PrevDefName(mapper, unit, unitType, classId);
	const bool  his  = name && std::strcmp(name, "act5pow") == 0;
	if ((his || classId == 534) && DefNameLogs.fetch_add(1) < 12)
		Log(false, "Roran look: definition name asked (unit type %d, class %d): \"%s\"%s", unitType, classId, name ? name : "(none)", his ? " -> ours" : "");
	return his ? RoranDefName : name;
}

void UseRoranLook() noexcept {
	static bool done = false;
	if (done) return;
	done            = true;
	const auto* at  = reinterpret_cast<const std::uint8_t*>(Base + DefNameCallRva);
	if (at[0] != 0xE8) return Log(true, "Roran keeps his look: no call at D2R+0x%llX", static_cast<unsigned long long>(DefNameCallRva));
	std::int32_t rel = 0;
	std::memcpy(&rel, at + 1, 4);
	const std::uint64_t target = static_cast<std::uint64_t>(static_cast<std::int64_t>(DefNameCallRva) + 5 + rel);
	PrevDefName                = reinterpret_cast<DefNameFn>(Base + target);
	if (!PatchCall(DefNameCallRva, target, reinterpret_cast<const void*>(&HookDefName)))
		return Log(true, "Roran keeps his look: could not patch D2R+0x%llX", static_cast<unsigned long long>(DefNameCallRva));
	Log(false, "Roran: his look is %s (definition name call chained to D2R+0x%llX%s)", RoranDefPath, static_cast<unsigned long long>(target),
	    target == 0x662440 ? "" : ", another plugin's");
}

// ---- Roran, a real NPC: the game's NPC records ----
// D2R+0x3971A0(mode, class) returns the 28-byte record of a town NPC from the table at D2R+0x237EA60 (43 rows {+0 word class,
// +8/+9 trade flags, +0xA act, +0xC dword, +0x18 store index or -1}), or null: the server only starts a talk with a monster that has
// one (and its MonStats npc/interact flags). 18 callers, client and server; the table is read nowhere else. The function is
// replaced (jmp at its entry): act5pow gets a record like Tyrael's in Harrogath (act 5, no trade, no store), the rest the table's.
constexpr std::uint64_t NpcRecordRva = 0x3971A0, NpcTableRva = 0x237EA60;
constexpr int           NpcTableRows = 43;
alignas(8) std::int32_t RoranRecord[7] { 534, 0, 0x40000, 0, 0, 0, -1 };

std::atomic<int> NpcRecordLogs { 0 };

// Diagnostics: each (caller, class) once, to compare a talk with Larzuk to a click on Roran.
SRWLOCK                                        NpcSeenLock = SRWLOCK_INIT;
std::vector<std::pair<std::uint64_t, int>>     NpcSeen;

void* __cdecl HookNpcRecord(std::uint8_t, int monster) noexcept {
	const auto caller = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - Base);
	bool       fresh  = false;
	AcquireSRWLockExclusive(&NpcSeenLock);
	if (NpcSeen.size() < 200 && std::none_of(NpcSeen.begin(), NpcSeen.end(), [&](const auto& e) { return e.first == caller && e.second == monster; }))
		NpcSeen.push_back({ caller, monster }), fresh = true;
	ReleaseSRWLockExclusive(&NpcSeenLock);
	if (fresh && NpcRecordLogs.fetch_add(1) < 200) Log(false, "NPC record of class %d asked from D2R+0x%llX", monster, static_cast<unsigned long long>(caller));
	if (monster == static_cast<int>(RoranMenuClass)) return RoranRecord;
	auto* table = reinterpret_cast<std::uint8_t*>(Base + NpcTableRva);
	for (int i = 0; i < NpcTableRows; ++i)
		if (Field<std::int16_t>(table + i * 28, 0) == monster) return table + i * 28;
	return nullptr;
}

// Diagnostics: the server's talk target check D2R+0x53B8F0(player, unit id, range) (called at D2R+0x4C24C1 by the NPC talk
// handler D2R+0x4C2410): its answer, and for Roran each of its checks.
using FindTalkFn = void* (*)(void* player, std::uint32_t id, int range) noexcept;
constexpr std::uint64_t FindTalkRva = 0x53B8F0, FindTalkCall = 0x4C24C1;
std::atomic<int>        TalkCheckLogs { 0 };

void* HookFindTalk(void* player, std::uint32_t id, int range) noexcept {
	void* unit = At<FindTalkFn>(FindTalkRva)(player, id, range);
	if (TalkCheckLogs.fetch_add(1) >= 60) return unit;
	Log(false, "talk: the server checks unit %u (range %d): %s", id, range, unit ? "OK, the talk starts" : "refused");
	void* roran = RoranServer.load();
	if (!unit && roran && Field<std::uint32_t>(roran, 8) == id) {
		const int dist   = At<int (*)(void*, void*) noexcept>(0x325140)(roran, player);
		const int sight  = At<int (*)(void*, void*, int) noexcept>(0x350550)(player, roran, 0x804);
		const int dead   = At<int (*)(void*) noexcept>(0x3AF150)(roran);
		const int state  = At<int (*)(void*, int) noexcept>(0x3351B0)(roran, 0x36);
		const int flag   = At<int (*)(void*) noexcept>(0x3500E0)(roran);
		const int mode   = At<int (*)(void*) noexcept>(0x34AB60)(roran);
		Log(false, "talk: Roran: distance %d (max %d), 0x350550 %d (0 wanted), dead %d, state 54 %d, unit flag +0x124 bit 1 %d (1 wanted), flags 0x%X, mode %d",
		    dist, range, sight, dead, state, flag, Field<std::uint32_t>(roran, 0x124), mode);
	}
	return unit;
}

bool PatchNpcRecord() noexcept {
	if (!PatchCall(FindTalkCall, FindTalkRva, reinterpret_cast<const void*>(&HookFindTalk))) Log(true, "talk diagnostics off (D2R+0x%llX)", static_cast<unsigned long long>(FindTalkCall));
	static const std::uint8_t expected[14] { 0x45, 0x33, 0xC0, 0x4C, 0x8D, 0x15, 0xB6, 0x78, 0xFE, 0x01, 0x41, 0x8B, 0xC8, 0x4D };
	std::uint8_t              jump[14] { 0xFF, 0x25, 0, 0, 0, 0 };
	const auto                target = reinterpret_cast<std::uint64_t>(&HookNpcRecord);
	std::memcpy(jump + 6, &target, 8);
	return Context->PatchBytes(NpcRecordRva, expected, 14, jump, 14);
}

bool OnWindowCommand(const std::string& command) {
	if (command == "roran") {
		App::Go(0), App::Open(); // his menu: the TZ Plus window (the game's NPC menu is off, see MenuHooked)
		return true;
	}
	if (command == "zone-open") return ApplyBans(), PortalRequested = true, true; // the monster bans need the game's texts: resolved here
	if (command == "zone-close") return CloseRequested = true, true;
	if (command == "zone-open-superior") {
		std::string problem;
		if (ZonePortalOpen.load()) problem = "A zone portal is already open: close it first.";
		if (problem.empty() && AskSuperior(problem)) return ApplyBans(), true;
		App::Go(0), App::Open(), App::Notice(problem, true);
		return true;
	}
	return false;
}

void StartWindow(const D2RL::PluginContext* context) noexcept {
	App::Window window {
		.title    = "TZ Plus",
		.menus    = { { .tab = { "hourglass", "This game" }, .title = "This game", .content = GameItems },
		              { .tab = { "scroll-unfurled", "Rules" }, .title = "Rules", .content = RuleItems },
		              { .tab = { "rune-stone", "Offering" }, .title = "Offering", .content = OfferingItems } },
		.keybind  = "Open TZ Plus",
		.cells    = Gui::ItemCells::Options { .id = "offering", .label = "TZ Plus offering", .codes = { RuneCodes, RuneCodes + RuneCount }, .vertical = true,
		                                      .changed = OnOfferChanged, .problem = [](const char* what) { Log(true, "offering: %s", what); } },
		.mouseAlways = true,
		.command  = OnWindowCommand,
		.tick     = [] {
            if (!InGame.load()) return;
            SyncRoranMenu();
            RefreshRoranMenu();
            RoranTalkTick();
            ProbeClientRecords();
            RecycleClientRecords();
            RevealClientZone();
            if (const std::string name = CharacterName(); !name.empty() && name != OfferCharacter) LoadOfferings(name), App::Refresh();
		},
		.mouse = OnGameMessage,
	};
	RegisterRoranLook(context);
	InventoryApi = Query<D2RL::InventoryService>("inventory"), ItemsApi = Query<D2RL::ItemService>("item"), ThreadsApi = Query<D2RL::ThreadService>("thread");
	if (!App::Start(context, PluginId, std::move(window))) return Log(true, "the TZ Plus window is off: a service it needs is missing");
	LoadOfferings({});
}

// ---- TZ Plus zones: hidden act 5 levels added to the game's level tables ----
// When the tables are loaded, ZoneSlots levels are added after the game's own (ids 138+), in our own copies of the
// Levels, LevelDefs and LvlMaze rows (the game reads them by id: Levels/LevelDefs by index, LvlMaze by its Level field).
// Each portal takes the next unused one in the game and turns it into a copy of a random vanilla dungeon with random
// monsters from every act. No stairs (Vis/Warp cleared), no quest, no waypoint, act 5 (Pandemonium levels are made this way).

constexpr std::uint64_t  TablesRva = 0x2A9A580; // the data tables of each game mode (16 bytes each), see D2R+0x300A90
constexpr std::uintptr_t LevelsVec = 0x1460, DefsVec = 0x14A0, MazeVec = 0x18C0; // {rows, count, capacity}
constexpr std::size_t    LevelRow = 0x18C, DefRow = 0x9C, MazeRow = 0x1C;
constexpr std::uintptr_t LvId = 4, LvPal = 12, LvAct = 13, LvQuest = 56, LvNumMon = 58, LvMonCount = 59, LvMon = 62, LvNMon = 112, LvUMon = 162,
                         LvWaypoint = 236, LvName = 253, LvWarpName = 293, LvEntryName = 333, LvDen = 36;
constexpr int            ZoneDensity = 3000; // fallback density (a template without its own)
// A zone's density is its dungeon's own (Levels MonDen: Pit 600, Tower Cellar 1024, Stony Tomb 2200: tombs have more walls, so the
// game gives them more spawn tries for the same monsters per room) x DensityScale %, then scaled by the picks' group sizes.
constexpr int            DensityScale = 125;
constexpr int            DungeonDensity = 225; // a zone's dungeon vs its outdoor area (0.0.103: x1.5)
constexpr int            OutdoorDensity = 400; // the outdoor area: 4x the monsters (0.0.97: 40x40 area, density doubled again)
constexpr int            OutdoorElites = 150, DungeonElites = 200; // elite packs vs the template level's own (%)
constexpr int            GroupRef = 25;      // x10: the average group (with minions) ZoneDensity is tuned for; zones of bigger groups get fewer of them
constexpr std::uintptr_t MonStatsVec = 0xF58; // MonStats {rows, count}: row 0x1FC, minion1 word +0x5A, PartyMin/Max +0x62/+0x63, MinGrp/MaxGrp +0x65/+0x66
constexpr std::size_t    MonStatsRow = 0x1FC;
constexpr int            ZoneArea    = 2304; // map size of every zone: rooms x room width x room height (Pit, Crypt, Cave in Hell)
constexpr int            SafeRadius  = 30;   // no monster spawns this close to the zone's entry portal
constexpr std::uintptr_t DefSizeX = 12, DefSizeY = 24;
constexpr std::uintptr_t DefQuest = 0, DefQuestEx = 4, DefLayer = 8, DefDrlg = 48, DefType = 52, DefDepend = 44, DefVis = 72, DefWarp = 104, DefSubType = 0x38;
constexpr int            MonSlots = 25, ZoneMonsters = 8;
// Automap layers of our levels: past the game's 0-99 (the character's .map file has a 100-entry table, HookLayerSave/Load keep
// ours out of it), a new number for each zone opened so an old zone's map never shows up again.
std::atomic<int> NextLayer { 1000 };
std::atomic<bool> LayersSafe { false }; // our layer numbers only once the .map file hooks are in
std::atomic<int> ZoneLayer[30] {};
// Generic dungeons (no level-specific generation code, no quest): cave, crypt, jail, catacombs, tombs, lair, sewers,
// spider caves, swamp/flayer dungeons, Abaddon.
constexpr int ZoneTemplates[] { 9, 11, 12, 18, 21, 29, 34, 55, 56, 58, 62, 65, 84, 86, 88, 125 };
struct ZonePair {
	int outdoor, dungeon;
	int outdoorPct = 100, dungeonPct = 100; // density next to act 1's, so every act's areas get about as many monsters
	int outdoorExtra = 0;                    // % more monsters outdoors, as extra copies of each spawn (where density no longer adds any)
};
// One pair per act (0.0.119): Cold Plains + Cave, Rocky Waste + Stony Tomb, Upper Kurast + Sewers, City of the Damned + River of
// Flame, Frozen Tundra + Glacial Trail (in the game the trail leads to the tundra; here the tundra holds the trail's entrance).
// Density factors from test runs (0.0.122): act 1 (Hell) ~920 outdoor / ~660 cave; act 2 at x1 got ~580 / ~200.
// 0.0.122 run: act 2 at 7040/8167 got 469 outdoor / 774 tomb: the desert gets no more from density (fewer than at 4400), so
// it gets extra copies instead (0.0.123).
constexpr ZonePair ZonePairs[] { { 3, 9 }, { 41, 55, 160, 280, 95 }, { 81, 92 }, { 106, 107 }, { 117, 115 } };
std::atomic<int>   ZoneOutdoorExtra { 0 }; // the open zone's outdoorExtra
constexpr int TombDungeon = 55; // Stony Tomb: entered by its down stairs room (HookTombPrev)
constexpr int Kurast = 81; // act 3: its walls open at fixed spots (top middle, bottom right), so its zones run north to south
std::atomic<int> KurastLow { 1 }; // drlg +0x864: Upper Kurast's bottom opening is one cell from the right edge when set, else the left
constexpr int Harrogath = 109;

struct ZoneBank {
	std::uint8_t* tables  = nullptr;
	std::uint8_t* levels  = nullptr; // our copies: the game's rows, then ours
	std::uint8_t* defs    = nullptr;
	std::uint8_t* maze    = nullptr;
	int           count   = 0; // the game's levels
	std::uint64_t mazes   = 0; // the game's maze rows
	std::vector<std::int16_t> pool; // every monster of the game's level lists (Nightmare/Hell lists)
};
ZoneBank Banks[4];

using GetCoordsFn    = void (*)(void* unit, void* coord) noexcept;
using FindFreeSpotFn = std::uint64_t (*)(void* game, void* room, void* coord, int size, int mask, void** outRoom, int a7, int a8) noexcept;
using CreatePortalFn = int (*)(void* game, void* player, void* room, int x, int y, int destLevel, void** outPortal, int objectClass, int a9, int a10) noexcept;
using ClientPlayerFn = void* (*)(void* client, int flag) noexcept;
using FrameCallFn    = std::uint64_t (*)(void* game) noexcept;
constexpr std::uint64_t FrameCallRva = 0x40660B, FrameCallTarget = 0x404330; // UpdateGameFrame 0x406550: call 0x404330 (game), once a frame

struct Coord {
	std::int32_t x, y;
};

// A table vector replaced by our copy with `extra` more rows (the game keeps reading it in place; capacity marked not owned).
std::uint8_t* GrowVector(std::uint8_t* tables, std::uintptr_t at, std::size_t rowSize, std::uint64_t extra, std::uint64_t& count) noexcept {
	auto* rows = Field<std::uint8_t*>(tables, at);
	count      = Field<std::uint64_t>(tables, at + 8);
	if (!rows || count == 0 || count > 0x10000) return nullptr;
	auto* copy = static_cast<std::uint8_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (count + extra) * rowSize));
	if (!copy) return nullptr;
	std::memcpy(copy, rows, count * rowSize);
	for (std::uint64_t e = 0; e < extra; ++e) std::memcpy(copy + (count + e) * rowSize, rows + (count - 1) * rowSize, rowSize);
	SetField<std::uint8_t*>(tables, at, copy);
	SetField<std::uint64_t>(tables, at + 16, (count + extra) | NotOnHeap);
	SetField<std::uint64_t>(tables, at + 8, count + extra);
	return copy;
}

std::uint8_t* MazeOf(const ZoneBank& b, int level) noexcept {
	for (std::uint64_t i = 0; i < b.mazes; ++i)
		if (Field<std::int32_t>(b.maze + i * MazeRow, 0) == level) return b.maze + i * MazeRow;
	return nullptr;
}

std::string LevelName(const ZoneBank& b, int level) {
	char name[41] {};
	std::memcpy(name, b.levels + level * LevelRow + LvName, 40);
	return name;
}

int LevelListHas(int mode, int level, int monster, std::string& list) noexcept {
	if (mode < 1 || mode > 3 || !Banks[mode].levels || level <= 0 || level >= Banks[mode].count + ZoneSlots) return -1;
	const std::uint8_t* row = Banks[mode].levels + level * LevelRow;
	int                 has = 0;
	try {
		for (const std::uintptr_t at : { LvMon, LvNMon, LvUMon }) {
			list += at == LvMon ? "mon:" : at == LvNMon ? " nmon:" : " umon:";
			for (int i = 0; i < MonSlots; ++i) {
				const auto m = Field<std::int16_t>(row, at + i * 2);
				if (m < 0) break;
				list += std::to_string(m) + ",";
				if (m == monster) has = 1;
			}
		}
	} catch (...) {}
	return has;
}

// Level `id` (a TZ Plus zone) becomes a copy of `tmpl` with random monsters.
// vis0/vis1: the levels the entry and exit rooms lead to (Warp -1: rooms without stairs; a portal arrives in the
// entry room, D2R+0x3DA650). empty: no monsters, one room (the zone's "level 2").
void SetupZone(ZoneBank& b, int id, int tmpl, std::uint64_t& state, int vis0 = 0, int vis1 = 0, bool empty = false, const ZoneLink* links = nullptr,
               int linkCount = 0, std::int32_t entryFrom = 0) noexcept {
	if (!b.levels || id < b.count || id >= b.count + ZoneSlots || tmpl <= 0 || tmpl >= b.count) return;
	const int zoneBase = ZoneBase.load(), slot = zoneBase > 0 ? id - zoneBase : id - b.count; // the banks' level counts can differ
	if (slot < 0 || slot >= ZoneSlots) return;
	std::uint8_t* row = b.levels + id * LevelRow;
	std::memcpy(row, b.levels + tmpl * LevelRow, LevelRow);
	SetField<std::uint16_t>(row, LvId, static_cast<std::uint16_t>(id));
	SetField<std::uint8_t>(row, LvAct, 4);
	SetField<std::uint8_t>(row, LvQuest, 0);
	SetField<std::uint8_t>(row, LvWaypoint, 0xFF);
	std::int32_t baseDen[3] {};
	for (int i = 0; i < 3; ++i) {
		const std::int32_t own = Field<std::int32_t>(row, LvDen + i * 4);
		baseDen[i] = (own > 0 ? own : ZoneDensity) * DensityScale / 100;
		SetField<std::int32_t>(row, LvDen + i * 4, baseDen[i]);
	}
	// Our names: keys answered by HookStringByKey.
	const int n = slot + 1;
	char      key[40] {};
	std::snprintf(key, sizeof(key), "TZPlusZone%d", n);
	std::memcpy(row + LvName, key, 40);
	std::snprintf(key, sizeof(key), "TZPlusWarp%d", n);
	std::memcpy(row + LvWarpName, key, 40);
	std::snprintf(key, sizeof(key), "TZPlusEntry%d", n);
	std::memcpy(row + LvEntryName, key, 40);
	if (!b.pool.empty()) {
		std::int16_t picks[MonSlots];
		int          count = 0;
		if (ForcedCount > 0)
			for (int i = 0; i < ForcedCount && count < MonSlots; ++i) picks[count++] = ForcedPicks[i];
		else
			for (int tries = 0; count < ZoneMonsters && count < static_cast<int>(b.pool.size()) && tries < 200; ++tries) {
				const std::int16_t m = b.pool[Mix(state) % b.pool.size()];
				if (MonsterBanned(m)) continue; // offered away (a rune in the Offering tab)
				if (std::find(picks, picks + count, m) == picks + count) picks[count++] = m;
			}
		for (const std::uintptr_t list : { LvMon, LvNMon, LvUMon })
			for (int i = 0; i < MonSlots; ++i) SetField<std::int16_t>(row, list + i * 2, i < count ? picks[i] : static_cast<std::int16_t>(-1));
		for (int i = 0; i < 3; ++i) SetField<std::uint8_t>(row, LvMonCount + i, static_cast<std::uint8_t>(count));
		// The same number of monsters in every zone: density scaled by the average group size of the picks.
		const auto* stats = Field<std::uint8_t*>(b.tables, MonStatsVec);
		const auto  total = Field<std::uint64_t>(b.tables, MonStatsVec + 8);
		int         sum = 0, counted = 0;
		for (int i = 0; stats && i < count; ++i) {
			if (picks[i] < 0 || static_cast<std::uint64_t>(picks[i]) >= total) continue;
			const std::uint8_t* m     = stats + picks[i] * MonStatsRow;
			const int           lo    = Field<std::uint8_t>(m, 0x65), hi = std::max<int>(lo, Field<std::uint8_t>(m, 0x66));
			const std::uint16_t minion = Field<std::uint16_t>(m, 0x5A);
			int                 group = std::max(10, (lo + hi) * 5);
			if (minion != 0xFFFF && static_cast<std::uint64_t>(minion) < total) group += (Field<std::uint8_t>(m, 0x62) + Field<std::uint8_t>(m, 0x63)) * 5;
			sum += group, ++counted;
		}
		if (counted) {
			for (int i = 0; i < 3; ++i)
				SetField<std::int32_t>(row, LvDen + i * 4, std::clamp(baseDen[i] * GroupRef * counted / sum, baseDen[i], baseDen[i] * 2));
		}
	}
	std::uint8_t* def = b.defs + id * DefRow;
	std::memcpy(def, b.defs + tmpl * DefRow, DefRow);
	SetField<std::int32_t>(def, DefQuest, 0);
	SetField<std::int32_t>(def, DefQuestEx, 0);
	SetField<std::int32_t>(def, DefDepend, 0);
	// Keep the template's stair tiles at their own Vis index (the maze code places each stairs room by index: Stony Tomb's exit
	// is Vis 4, Room2 flag 0x100) so the maze builds real entry and exit rooms. Our empty levels (built under their own id) use index 0.
	int          index[2] { -1, -1 };
	std::int32_t warps[2] { -1, -1 };
	for (int i = 0, k = 0; i < 8 && k < 2; ++i)
		if (const std::int32_t w = Field<std::int32_t>(def, DefWarp + i * 4); w >= 0 && Field<std::int32_t>(def, DefVis + i * 4) > 0) index[k] = i, warps[k++] = w;
	if (empty && index[0] >= 0) index[0] = 0, index[1] = -1;
	for (int i = 0; i < 8; ++i) SetField<std::int32_t>(def, DefVis + i * 4, 0), SetField<std::int32_t>(def, DefWarp + i * 4, -1);
	if (vis0 && index[0] >= 0) SetField<std::int32_t>(def, DefVis + index[0] * 4, vis0), SetField<std::int32_t>(def, DefWarp + index[0] * 4, warps[0]);
	if (vis1 && index[1] >= 0) SetField<std::int32_t>(def, DefVis + index[1] * 4, vis1), SetField<std::int32_t>(def, DefWarp + index[1] * 4, warps[1]);
	// Links by where the template's stairs lead (an outdoor area's cave entrances, a dungeon's up and down stairs).
	int entryIndex = -1;
	if (links) {
		const std::uint8_t* from = b.defs + tmpl * DefRow;
		std::string         text;
		for (int i = 0; i < 8; ++i) {
			const std::int32_t target = Field<std::int32_t>(from, DefVis + i * 4), warp = Field<std::int32_t>(from, DefWarp + i * 4);
			std::int32_t       to     = 0;
			for (int k = 0; k < linkCount; ++k)
				if (links[k].from == target) to = links[k].to;
			if (!to || warp < 0) continue;
			SetField<std::int32_t>(def, DefVis + i * 4, to), SetField<std::int32_t>(def, DefWarp + i * 4, warp);
			if (entryIndex < 0 && entryFrom && target == entryFrom) entryIndex = i;
			text += (text.empty() ? "" : ", ") + std::string("Vis") + std::to_string(i) + " " + std::to_string(target) + "->" + std::to_string(to) + " (warp " + std::to_string(warp) + ")";
		}
		Log(false, "zones: level %d from template %d links: %s; entry stairs Vis%d", id, tmpl, text.c_str(), entryIndex);
	}
	// Each level its own automap layer (the template's is shared with the real dungeon and with our other levels).
	const int layer = !LayersSafe ? Field<std::int32_t>(b.defs + tmpl * DefRow, DefLayer) : ZoneLayer[slot].load() ? ZoneLayer[slot].load() : 900 + slot;
	SetField<std::int32_t>(def, DefLayer, layer);
	if (!empty) {
		ZoneEntryBit[slot] = links ? (entryIndex >= 0 ? 0x10u << entryIndex : 0) : index[0] >= 0 ? 0x10u << index[0] : 0;
		ZoneSingle[slot]   = false;
	}
	Log(false, "zones: level %d from template %d: vis %d (index %d, warp %d) / %d (index %d, warp %d), layer %d%s", id, tmpl, vis0, index[0], warps[0], vis1, index[1],
	    warps[1], layer, !empty && index[1] < 0 ? ", one stairs room: level 2 by portal" : "");
	if (empty) {
		for (const std::uintptr_t den : { LvDen, LvDen + 4, LvDen + 8 }) SetField<std::int32_t>(row, den, 0);
		for (int i = 0; i < 6; ++i) SetField<std::uint8_t>(row, 48 + i, 0); // MonUMin/MonUMax
		for (int i = 0; i < 3; ++i) SetField<std::uint8_t>(row, LvMonCount + i, 0);
		for (const std::uintptr_t list : { LvMon, LvNMon, LvUMon })
			for (int i = 0; i < MonSlots; ++i) SetField<std::int16_t>(row, list + i * 2, -1);
	}
	std::uint8_t* maze = b.maze + (b.mazes + (id - b.count)) * MazeRow;
	if (const std::uint8_t* from = MazeOf(b, tmpl)) std::memcpy(maze, from, MazeRow);
	SetField<std::int32_t>(maze, 0, id);
	const int roomArea = Field<std::int32_t>(maze, 16) * Field<std::int32_t>(maze, 20);
	if (roomArea > 0) {
		const int rooms = empty ? 1 : std::clamp((ZoneArea + roomArea / 2) / roomArea, 3, 40);
		for (const std::uintptr_t at : { 4, 8, 12 }) SetField<std::int32_t>(maze, at, rooms);
	}
}

// The Act 5 Townguards (act5barb3/4, the barbarians standing at Harrogath's fires) can't be selected (monstats2 noSel):
// made selectable like the Combatants, so they show their name and can be clicked. monstats2 flags: dword +4, isSel bit 3, noSel bit 5.
constexpr std::uint32_t Townguards[] { 534 }, Combatant = 522; // monstats ids: act5pow (Roran Stronghammer), act5barb1
constexpr std::uint32_t SelIs = 1u << 3, SelNo = 1u << 5;

// The monstats2 row of a monster: MonStats word +0x4C (the table skips the "Expansion" line, so ids and rows differ).
const void* MonStats2Row(const D2RL::PluginContext* context, const D2RL::DataTableService* service, int bank, std::uint32_t monster, std::uint32_t* index) noexcept {
	using namespace D2RL::DataTables;
	RowView stats { .structSize = RowViewSize };
	if (service->getRow(context, static_cast<Bank>(bank), TableId::MonStats, monster, &stats) != Result::Success || !stats.row || stats.rowSize < 0x4E) return nullptr;
	const std::int16_t row = Field<std::int16_t>(stats.row, 0x4C);
	RowView            view { .structSize = RowViewSize };
	if (row < 0 || service->getRow(context, static_cast<Bank>(bank), TableId::MonStats2, static_cast<std::uint32_t>(row), &view) != Result::Success || !view.row || view.rowSize < 8) return nullptr;
	*index = static_cast<std::uint32_t>(row);
	return view.row;
}

void MakeTownguardsSelectable(const D2RL::PluginContext* context, const D2RL::DataTableService* service, int bank) noexcept {
	std::uint32_t index = 0;
	const void*   combatant = MonStats2Row(context, service, bank, Combatant, &index);
	if (!combatant) return;
	const std::uint32_t known = Field<std::uint32_t>(combatant, 4);
	for (const std::uint32_t monster : Townguards) {
		const void* guard = MonStats2Row(context, service, bank, monster, &index);
		if (!guard) {
			Log(true, "zones: bank %d monster %u has no monstats2 row, the townguard stays unselectable", bank, monster);
			continue;
		}
		auto*               row   = const_cast<void*>(guard);
		const std::uint32_t flags = Field<std::uint32_t>(row, 4);
		if ((flags & SelIs) && !(flags & SelNo)) continue; // done already (banks can share tables)
		if (!(known & SelIs) || (known & SelNo)) {
			Log(true, "zones: bank %d monstats2 row %u flags 0x%X (combatant 0x%X) not as expected, the townguard stays unselectable", bank, index, flags, known);
			continue;
		}
		SetField<std::uint32_t>(row, 4, (flags | SelIs) & ~SelNo);
		Log(false, "zones: bank %d townguard %u (monstats2 %u) made selectable, flags 0x%X -> 0x%X", bank, monster, index, flags, Field<std::uint32_t>(row, 4));
	}
}

// Roran (act5pow): a town NPC (npc/interact flags, Larzuk's Npc AI) and not killable (no life bar).
// Found by comparing rows: the flags dword has npc/interact (bits 8, 9) on Larzuk, killable (bit 15) on the Townguard and none of
// them on the injured barbarian, inTown (bit 10) on all three; the AI word (+0x52) is the same for Larzuk and the Townguard (Npc).
void MakeRoranStill(const D2RL::PluginContext* context, const D2RL::DataTableService* service, int bank) noexcept {
	using namespace D2RL::DataTables;
	RowView larzuk { .structSize = RowViewSize }, guard { .structSize = RowViewSize }, injured { .structSize = RowViewSize };
	if (service->getRow(context, static_cast<Bank>(bank), TableId::MonStats, 511, &larzuk) != Result::Success || !larzuk.row ||
	    service->getRow(context, static_cast<Bank>(bank), TableId::MonStats, 535, &guard) != Result::Success || !guard.row ||
	    service->getRow(context, static_cast<Bank>(bank), TableId::MonStats, 567, &injured) != Result::Success || !injured.row || guard.rowSize < 0x60)
		return Log(true, "Roran: bank %d monstats rows missing, he keeps the Townguard's behaviour", bank);
	RowView pow { .structSize = RowViewSize };
	if (service->getRow(context, static_cast<Bank>(bank), TableId::MonStats, 534, &pow) != Result::Success || !pow.row || pow.rowSize < 0x60)
		return Log(true, "Roran: bank %d has no act5pow row", bank);
	const auto*              townguard = static_cast<const std::uint8_t*>(guard.row);
	auto*                    row  = static_cast<std::uint8_t*>(const_cast<void*>(pow.row));
	constexpr std::uint32_t  Npc = 1u << 8, Interact = 1u << 9, InTown = 1u << 10, Killable = 1u << 15;
	int                      flagsAt = -1, matches = 0;
	for (int at = 0; at < 0x4C; at += 4) {
		const std::uint32_t l = Field<std::uint32_t>(larzuk.row, at), g = Field<std::uint32_t>(townguard, at), i = Field<std::uint32_t>(injured.row, at);
		if ((l & (Npc | Interact)) == (Npc | Interact) && !(l & Killable) && (g & Killable) && !(g & (Npc | Interact)) && !(i & (Npc | Interact | Killable)) &&
		    (l & g & i & InTown))
			flagsAt = at, ++matches;
	}
	if (matches == 1) {
		const std::uint32_t before = Field<std::uint32_t>(row, flagsAt);
		SetField<std::uint32_t>(row, flagsAt, (before & ~Killable) | Npc | Interact); // a town NPC: talks, not killable
		Log(false, "Roran: bank %d monstats flags at +0x%X: 0x%X -> 0x%X (npc, interact, not killable)", bank, flagsAt, before, Field<std::uint32_t>(row, flagsAt));
	} else if (matches == 0 && !(Field<std::uint32_t>(row, 0x3C) & Killable)) {
		Log(true, "Roran: bank %d monstats flags not found (%d matches), he keeps his life bar", bank, matches);
	}
	const std::uint16_t ai = Field<std::uint16_t>(row, 0x52), aiLarzuk = Field<std::uint16_t>(larzuk.row, 0x52), aiIdle = Field<std::uint16_t>(injured.row, 0x52);
	// NpcStationary (MonAI 54, Tyrael in Harrogath, tyrael3 = 521): stands still and turns towards nearby players
	RowView tyrael { .structSize = RowViewSize };
	const std::uint16_t aiStationary = service->getRow(context, static_cast<Bank>(bank), TableId::MonStats, 521, &tyrael) == Result::Success && tyrael.row
	                                     ? Field<std::uint16_t>(tyrael.row, 0x52) : 0;
	(void)aiStationary;
	const std::uint16_t want = aiLarzuk; // the town NPCs' AI (Npc): faces you when you talk
	if (Field<std::uint16_t>(townguard, 0x52) == aiLarzuk && aiLarzuk != aiIdle) { // the AI word checked on the Townguard (Npc, like Larzuk)
		if (ai != want) SetField<std::uint16_t>(row, 0x52, want), Log(false, "Roran: bank %d AI %u -> %u (%s)", bank, ai, want, "Npc, like Larzuk");
	} else Log(true, "Roran: bank %d AI word not as expected (Townguard %u, Larzuk %u, injured %u), he keeps walking", bank, Field<std::uint16_t>(townguard, 0x52), aiLarzuk, aiIdle);
}

void __cdecl OnTablesLoaded(const D2RL::PluginContext* context, const D2RL::Lifecycle::DataTablesLoadedEvent*, void*) noexcept {
	const auto* service = Query<D2RL::DataTableService>("data table");
	if (service && D2RL::HasDataTableServiceField(service, D2RL::DataTableServiceRequiredSize))
		for (int bank = 1; bank <= 3; ++bank) MakeTownguardsSelectable(context, service, bank), MakeRoranStill(context, service, bank);
	int         base    = 0;
	for (int bank = 1; bank <= 3; ++bank) {
		auto* tables = Field<std::uint8_t*>(reinterpret_cast<void*>(Base + TablesRva), static_cast<std::uintptr_t>(bank) * 16);
		if (!tables) continue;
		ZoneBank& b = Banks[bank];
		bool      shared = false;
		for (int other = 1; other < bank; ++other)
			if (Banks[other].tables == tables) shared = true;
		if (shared || Field<std::uint8_t*>(tables, LevelsVec) == b.levels) continue; // already ours
		const std::uint64_t levels = Field<std::uint64_t>(tables, LevelsVec + 8), defs = Field<std::uint64_t>(tables, DefsVec + 8);
		if (service && D2RL::HasDataTableServiceField(service, D2RL::DataTableServiceRequiredSize)) {
			D2RL::DataTables::TableView view { .structSize = D2RL::DataTables::TableViewSize };
			if (service->getTable(context, static_cast<D2RL::DataTables::Bank>(bank), D2RL::DataTables::TableId::Levels, &view) == D2RL::DataTables::Result::Success &&
			    (view.rows != Field<void*>(tables, LevelsVec) || view.rowSize != LevelRow || view.rowCount != levels)) {
				Log(true, "zones: bank %d levels table not where expected (%p/%u/%u vs %p/%llu), no TZ Plus zones", bank, view.rows, view.rowCount, view.rowSize,
				    Field<void*>(tables, LevelsVec), static_cast<unsigned long long>(levels));
				continue;
			}
		}
		if (levels < 100 || levels != defs) {
			Log(true, "zones: bank %d has %llu levels and %llu level defs, no TZ Plus zones", bank, static_cast<unsigned long long>(levels),
			    static_cast<unsigned long long>(defs));
			continue;
		}
		std::uint64_t n = 0, nd = 0, nm = 0;
		b.levels = GrowVector(tables, LevelsVec, LevelRow, ZoneSlots, n);
		b.defs   = b.levels ? GrowVector(tables, DefsVec, DefRow, ZoneSlots, nd) : nullptr;
		b.maze   = b.defs ? GrowVector(tables, MazeVec, MazeRow, ZoneSlots, nm) : nullptr;
		if (!b.maze) {
			Log(true, "zones: bank %d tables could not be extended", bank);
			b = ZoneBank {};
			continue;
		}
		b.tables = tables;
		b.count  = static_cast<int>(n);
		b.mazes  = nm;
		b.pool.clear();
		for (int level = 1; level < b.count; ++level)
			for (int i = 0; i < MonSlots; ++i) {
				const auto m = Field<std::int16_t>(b.levels + level * LevelRow, LvNMon + i * 2);
				if (m < 0) break;
				if (std::find(b.pool.begin(), b.pool.end(), m) == b.pool.end()) b.pool.push_back(m);
			}
		std::uint64_t state = 0x5A17C0DEull;
		for (int i = 0; i < ZoneSlots; ++i) SetupZone(b, b.count + i, 125, state);
		base = b.count;
		Log(false, "zones: bank %d: %d levels, levels %d-%d added (%llu maze rows), %zu monster types to pick from", bank, b.count, b.count, b.count + ZoneSlots - 1,
		    static_cast<unsigned long long>(nm), b.pool.size());
	}
	if (base > 0) ZoneBase.store(base);
}

// ---- offerings: the choices, the bans, the saved state (Saved Games\Diablo II Resurrected\TZ Plus\<mod>\offerings.txt) ----
using StringByIndexFn = const char* (*)(std::uint32_t index) noexcept; // the game's text of a string index (D2R+0x3E2B730)
using LocalPlayerFn   = void* (*)(int index) noexcept;

// A monster's name: its MonStats row's NameStr index (+0x36, as the client's unit name D2R+0x9A1B0 reads it).
std::string MonsterName(std::int16_t monster) {
	for (int bank = 1; bank <= 3; ++bank) {
		const ZoneBank& b = Banks[bank];
		if (!b.tables) continue;
		const auto* stats = Field<std::uint8_t*>(b.tables, MonStatsVec);
		const auto  total = Field<std::uint64_t>(b.tables, MonStatsVec + 8);
		if (!stats || monster < 0 || static_cast<std::uint64_t>(monster) >= total) return {};
		const char* text = At<StringByIndexFn>(0x3E2B730)(Field<std::uint16_t>(stats + monster * MonStatsRow, 0x36));
		return text ? std::string(text) : std::string();
	}
	return {};
}

std::vector<std::pair<std::int16_t, std::string>> PoolNames() {
	std::vector<std::pair<std::int16_t, std::string>> out;
	for (int bank = 1; bank <= 3; ++bank)
		for (const std::int16_t m : Banks[bank].pool)
			if (std::none_of(out.begin(), out.end(), [m](const auto& e) { return e.first == m; }))
				if (std::string name = MonsterName(m); !name.empty() && name.size() < 64) out.push_back({ m, std::move(name) });
	return out;
}

// A monster's family: its MonStats BaseId (the first of its kind: Undead Stygian Doll .. Undead Soul Killer share bonefetish1).
// The column is found in the rows: the word where many rows are their own base, many others point to an earlier row that is.
int BaseColumn = -2; // -2 not looked for, -1 none found
std::vector<std::int16_t> FamilyBases;

void FindFamilies() {
	if (BaseColumn != -2) return;
	for (int bank = 1; bank <= 3; ++bank) {
		const ZoneBank& b = Banks[bank];
		if (!b.tables) continue;
		const auto* stats = Field<std::uint8_t*>(b.tables, MonStatsVec);
		const auto  total = static_cast<int>(Field<std::uint64_t>(b.tables, MonStatsVec + 8));
		if (!stats || total < 200) break;
		const auto word = [&](int row, int col) { return static_cast<int>(Field<std::int16_t>(stats + static_cast<std::size_t>(row) * MonStatsRow, col)); };
		for (int col = 0; col < 0x40 && BaseColumn < 0; col += 2) {
			int own = 0, other = 0;
			bool ok = true;
			for (int i = 0; i < total && ok; ++i) {
				const int v = word(i, col);
				if (v == i) ++own;
				else if (v >= 0 && v < i && word(v, col) == v) ++other;
				else ok = false;
			}
			if (ok && own > 100 && other > 100) BaseColumn = col;
		}
		if (BaseColumn >= 0) {
			FamilyBases.resize(static_cast<std::size_t>(total));
			for (int i = 0; i < total; ++i) FamilyBases[static_cast<std::size_t>(i)] = static_cast<std::int16_t>(word(i, BaseColumn));
		}
		Log(BaseColumn < 0, "offering: monster families %s", BaseColumn >= 0 ? ("from MonStats +0x" + [](int c) { char t[8]; std::snprintf(t, 8, "%X", c); return std::string(t); }(BaseColumn)).c_str() : "not found: bans by name");
		return;
	}
}

std::int16_t FamilyOf(std::int16_t monster) {
	FindFamilies();
	return monster >= 0 && static_cast<std::size_t>(monster) < FamilyBases.size() ? FamilyBases[static_cast<std::size_t>(monster)] : monster;
}

// The pool's families: {its first name (the choice's id), its label (every name in it, for the filter), its classes}.
struct Family {
	std::string               name, label;
	std::vector<std::int16_t> classes;
};

std::vector<Family> PoolFamilies() {
	auto pool = PoolNames();
	std::sort(pool.begin(), pool.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
	std::vector<std::pair<std::int16_t, Family>> by; // base -> family
	for (const auto& [m, name] : pool) {
		const std::int16_t base = FamilyOf(m);
		auto it = std::find_if(by.begin(), by.end(), [base](const auto& e) { return e.first == base; });
		if (it == by.end()) by.push_back({ base, Family { name, {}, {} } }), it = by.end() - 1;
		Family& f = it->second;
		f.classes.push_back(m);
		if (f.label.find(name) == std::string::npos) f.label += (f.label.empty() ? "" : ", ") + name;
	}
	// one choice a name: families that share a name (two bases named alike) are merged
	std::vector<Family> out;
	for (auto& [base, f] : by) {
		auto same = std::find_if(out.begin(), out.end(), [&](const Family& o) { return o.name == f.name; });
		if (same == out.end()) out.push_back(std::move(f));
		else same->classes.insert(same->classes.end(), f.classes.begin(), f.classes.end());
	}
	std::sort(out.begin(), out.end(), [](const Family& a, const Family& b) { return a.name < b.name; });
	return out;
}

void BuildChoices() {
	OfferEntries.clear(), EntryIds.clear();
	OfferEntries.push_back({ "Nothing" }), EntryIds.push_back({});
	OfferEntries.push_back({ "Mods", true }), EntryIds.push_back({});
	for (const Mod& m : Mods) OfferEntries.push_back({ std::string(m.name) + (m.kind == Kind::Aura ? " aura" : "") }), EntryIds.push_back(std::string("mod:") + m.key);
	OfferEntries.push_back({ "Monsters (every variant)", true }), EntryIds.push_back({});
	const auto families = PoolFamilies();
	for (const auto& f : families) OfferEntries.push_back({ f.label }), EntryIds.push_back("mon:" + f.name);
	Log(false, "offering: %zu choices (%d mods, %zu monster families)", OfferEntries.size(), ModCount, families.size());
}

bool MonstersResolved = false;

void ApplyBans() {
	bool mods[ModCount] {};
	std::vector<std::string> names;
	for (int i = 0; i < RuneCount; ++i) {
		if (!OfferHeld[i] || OfferTarget[i].empty()) continue;
		const std::string& t = OfferTarget[i];
		if (t.rfind("mod:", 0) == 0) {
			for (int m = 0; m < ModCount; ++m) mods[m] = mods[m] || t.compare(4, std::string::npos, Mods[m].key) == 0;
		} else if (t.rfind("mon:", 0) == 0) names.push_back(t.substr(4));
	}
	for (int m = 0; m < ModCount; ++m) ModBanned[m] = mods[m];
	std::vector<std::int16_t> monsters;
	const bool                tables = Banks[1].tables || Banks[2].tables || Banks[3].tables;
	if (tables && InGame.load()) { // the game's texts are there
		if (!names.empty()) // a name bans its whole family (an older save may name any of its variants)
			for (const Family& f : PoolFamilies())
				if (std::any_of(names.begin(), names.end(), [&](const std::string& n) { return n == f.name || (", " + f.label + ", ").find(", " + n + ", ") != std::string::npos; }))
					monsters.insert(monsters.end(), f.classes.begin(), f.classes.end());
		MonstersResolved = true;
	}
	AcquireSRWLockExclusive(&BanLock);
	if (MonstersResolved || names.empty()) BannedMonsters = std::move(monsters);
	ReleaseSRWLockExclusive(&BanLock);
	std::string text;
	for (int i = 0; i < RuneCount; ++i)
		if (OfferHeld[i] && !OfferTarget[i].empty()) text += (text.empty() ? "" : ", ") + OfferTarget[i];
	Log(false, "offering: bans [%s], %zu monster classes", text.c_str(), BannedMonsters.size());
}

std::string CharacterName() {
	void* player = At<LocalPlayerFn>(0x9A480)(At<LocalIndexFn>(0x8B2D0)());
	const auto* data = player ? Field<const char*>(player, 0x10) : nullptr;
	if (!data) return {};
	char name[17] {};
	std::memcpy(name, data, 16);
	return name;
}

std::wstring OfferingsPath() {
	static std::wstring path;
	if (!path.empty()) return path;
	std::wstring mod = L"base";
	if (Context && Context->pluginConfigPath) {
		const std::wstring config = Context->pluginConfigPath;
		std::wstring       lower  = config;
		for (auto& ch : lower) ch = static_cast<wchar_t>(towlower(ch));
		if (const auto at = lower.rfind(L"\\mods\\"); at != std::wstring::npos)
			if (const auto end = config.find_first_of(L"\\/", at + 6); end != std::wstring::npos && end > at + 6) mod = config.substr(at + 6, end - at - 6);
	}
	wchar_t profile[MAX_PATH] {};
	if (!GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH)) return {};
	std::wstring folder = std::wstring(profile) + L"\\Saved Games";
	for (const std::wstring& part : { std::wstring(L"Diablo II Resurrected"), std::wstring(L"TZ Plus"), mod }) folder += L"\\" + part, (void)CreateDirectoryW(folder.c_str(), nullptr);
	return path = folder + L"\\offerings.txt";
}

// The file: "last<TAB>name", then "name<TAB>cell<TAB>held<TAB>target" lines.
struct SavedOffer {
	std::string character, target;
	int         cell;
	bool        held;
};

std::vector<SavedOffer> ReadOfferings(std::string* last) {
	std::vector<SavedOffer> out;
	const std::wstring path = OfferingsPath();
	FILE* f = path.empty() ? nullptr : _wfopen(path.c_str(), L"rb");
	if (!f) return out;
	char line[512];
	while (std::fgets(line, sizeof(line), f)) {
		std::string l = line;
		while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
		std::vector<std::string> parts;
		for (std::size_t at = 0;;) {
			const auto tab = l.find('\t', at);
			parts.push_back(l.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
			if (tab == std::string::npos) break;
			at = tab + 1;
		}
		if (parts.size() == 2 && parts[0] == "last") {
			if (last) *last = parts[1];
		} else if (parts.size() == 4) out.push_back({ parts[0], parts[3], std::atoi(parts[1].c_str()), parts[2] == "1" });
	}
	std::fclose(f);
	return out;
}

void SaveOfferings() {
	if (OfferCharacter.empty()) return;
	auto saved = ReadOfferings(nullptr);
	saved.erase(std::remove_if(saved.begin(), saved.end(), [](const SavedOffer& o) { return o.character == OfferCharacter; }), saved.end());
	for (int i = 0; i < RuneCount; ++i)
		if (OfferHeld[i] || !OfferTarget[i].empty()) saved.push_back({ OfferCharacter, OfferTarget[i], i, OfferHeld[i] });
	const std::wstring path = OfferingsPath();
	FILE* f = path.empty() ? nullptr : _wfopen(path.c_str(), L"wb");
	if (!f) return Log(true, "offering: could not write %ls", path.c_str());
	std::fprintf(f, "last\t%s\n", OfferCharacter.c_str());
	for (const auto& o : saved) std::fprintf(f, "%s\t%d\t%d\t%s\n", o.character.c_str(), o.cell, o.held ? 1 : 0, o.target.c_str());
	std::fclose(f);
}

// A character's choices (empty: the last one saved, at load before any game).
void LoadOfferings(const std::string& character) {
	std::string last;
	const auto  saved = ReadOfferings(&last);
	OfferCharacter    = character.empty() ? last : character;
	for (int i = 0; i < RuneCount; ++i) OfferTarget[i].clear(), OfferHeld[i] = false;
	for (const auto& o : saved)
		if (o.character == OfferCharacter && o.cell >= 0 && o.cell < RuneCount) OfferTarget[o.cell] = o.target, OfferHeld[o.cell] = o.held;
	MonstersResolved = false;
	Log(false, "offering: choices of \"%s\" loaded", OfferCharacter.c_str());
	ApplyBans();
	if (!character.empty()) SaveOfferings(); // "last" follows the character in game
}

// ---- opening a zone portal (console "tzplus portal" for now), on the game's thread ----

std::atomic<bool> PortalRequested { false }, CloseRequested { false };
SRWLOCK           PortalLock = SRWLOCK_INIT;
std::string       PortalResult;
struct ZonePortal {
	std::uint32_t unit;
	int           level;
};
ZonePortal ZonePortals[64] {}; // our portals (unit id -> zone), for their name on the client (same ids in single player)
int        PortalCursor = 0;

// ---- names: the zones' LevelName/LevelWarp/LevelEntry keys (TZPlusZone<n>...), answered here ----
// D2R+0x3E2B736 is the game's string-by-key call (jmp [slot]); the slot is pointed at us, everything else goes on.

struct KeyView {
	const char* text;
	std::size_t length;
};
using StringByKeyFn = const char* (*)(const KeyView* key) noexcept;
constexpr std::uint64_t StringByKeyThunkRva = 0x3E2B736;
StringByKeyFn           StringByKeyOrig {};
char                    ZoneTexts[3][ZoneSlots][48] {};

std::atomic<int> RoranNameLogs { 0 };

const char* HookStringByKey(const KeyView* key) noexcept {
	if (key && key->text && (key->length == 9 || key->length == 15)) { // Roran's name: the Townguard's NameStr key
		const std::string_view k(key->text, key->length);
		if (k == "act5barb3" || k == "act5barb4" || k == "Act 5 Townguard") {
			if (RoranNameLogs.fetch_add(1) < 3) Log(false, "Roran Stronghammer: name asked by key \"%.*s\"", static_cast<int>(k.size()), k.data());
			return "Roran Stronghammer";
		}
	}
	if (key && key->text && key->length >= 11 && key->length <= 13 && std::memcmp(key->text, "TZPlus", 6) == 0) {
		const std::string_view k(key->text, key->length);
		for (int kind = 0; kind < 3; ++kind) {
			const std::string_view prefix = kind == 0 ? "TZPlusZone" : kind == 1 ? "TZPlusWarp" : "TZPlusEntry";
			if (k.substr(0, prefix.size()) != prefix) continue;
			const int n = std::atoi(std::string(k.substr(prefix.size())).c_str());
			if (n >= 1 && n <= ZoneSlots) {
				// 3 levels a zone: the zone, its stand-in (the entry stairs lead to Harrogath), its level 2.
				char*       text  = ZoneTexts[kind][n - 1];
				const int   slot  = n - 1, zone = slot / ZoneParts + 1;
				const char* verb  = kind == 0 ? "" : kind == 1 ? "To " : "Entering ";
				if (!text[0]) {
					std::snprintf(text, 48, slot % ZoneParts == KindDungeon ? "%sTerror Zone %d Dungeon" : "%sTerror Zone %d", verb, zone);
				}
				return text;
			}
		}
	}
	return StringByKeyOrig(key);
}

// The portal's level for its name (D2R+0xC1882: call 0x34AD40 (unit) in the client's object name code).
using ObjectLevelFn = std::uint64_t (*)(void* unit) noexcept;
constexpr std::uint64_t PortalNameCallRva = 0xC1882, ObjectLevelRva = 0x34AD40;
int                     PortalNameLogs = 0;

std::uint64_t HookPortalLevel(void* unit) noexcept {
	std::uint64_t level = At<ObjectLevelFn>(ObjectLevelRva)(unit);
	if (!unit || Field<std::uint32_t>(unit, 0) != 2) return level;
	const std::uint32_t id = Field<std::uint32_t>(unit, 8);
	AcquireSRWLockShared(&PortalLock);
	for (const ZonePortal& p : ZonePortals)
		if (p.level && p.unit == id) level = (level & ~0xFFFFull) | static_cast<std::uint16_t>(p.level);
	ReleaseSRWLockShared(&PortalLock);
	if (PortalNameLogs < 6 && Field<std::uint32_t>(unit, 4) == 60)
		++PortalNameLogs, Log(false, "client: red portal %u leads to level %u", id, static_cast<unsigned>(level & 0xFFFF));
	return level;
}

void SetPortalResult(const char* format, ...) noexcept {
	char    line[600] {};
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	Log(false, "%s", line);
	AcquireSRWLockExclusive(&PortalLock);
	try {
		PortalResult = line;
	} catch (...) {
	}
	ReleaseSRWLockExclusive(&PortalLock);
}

// The zone side of a portal being made (D2R+0x435FDF: call 0x2F0680 (room, x, y), with the spot it is placed at).
thread_local GameMods* Creating   = nullptr;
thread_local int       CreatingId = 0;
thread_local std::uint8_t* CreatingGame = nullptr;
using RoomHasFn = std::uint64_t (*)(void* room, std::int32_t x, std::int32_t y) noexcept;
constexpr std::uint64_t PortalSpotCallRva = 0x435FDF, RoomHasRva = 0x2F0680;

// The stub puts the caller's rbp in r9: the spot the caller goes on with is room [rbp-0x28], x [rbp-0x2C], y [rbp-0x30].
// A zone's portal is moved to its entry stairs room (the level's Vis0 room, Room2 flag 0x10).
using ActivateRoomFn = void (*)(std::uint8_t mode, void* room2) noexcept; // D2R+0x3289A0: loads a Room2's Room1
std::uint64_t HookPortalSpot(void* room, std::int32_t x, std::int32_t y, std::uint8_t* frame) noexcept {
	if (Creating && CreatingGame && room && frame && At<RoomLevelFn>(0x2EFC10)(room) == CreatingId) {
		const int fromX = x, fromY = y, slot = CreatingId - ZoneBase.load();
		const std::uint32_t entryBit = slot >= 0 && slot < ZoneSlots ? ZoneEntryBit[slot].load() : 0x10u;
		auto*     room2 = Field<std::uint8_t*>(room, 0x18);
		auto*     level = room2 ? Field<std::uint8_t*>(room2, 0x90) : nullptr;
		int       guard = 0;
		for (auto* r = level ? Field<std::uint8_t*>(level, 0x10) : nullptr; r && guard < 4096; r = Field<std::uint8_t*>(r, 0x48), ++guard) {
			if (!(Field<std::uint32_t>(r, 0x50) & entryBit)) continue;
			if (!Field<void*>(r, 0x58)) At<ActivateRoomFn>(0x3289A0)(Field<std::uint8_t>(CreatingGame, GameMode), r);
			void* entry = Field<void*>(r, 0x58);
			if (!entry) break;
			Coord spot { (Field<std::int32_t>(r, 0x60) + Field<std::int32_t>(r, 0x68) / 2) * 5, (Field<std::int32_t>(r, 0x64) + Field<std::int32_t>(r, 0x6C) / 2) * 5 };
			void* freeRoom = nullptr;
			At<FindFreeSpotFn>(0x517F90)(CreatingGame, entry, &spot, 3, 0x400, &freeRoom, 4, 100);
			if (!freeRoom) break;
			room = freeRoom, x = spot.x, y = spot.y;
			SetField<void*>(frame, static_cast<std::uintptr_t>(-0x28), room);
			SetField<std::int32_t>(frame, static_cast<std::uintptr_t>(-0x2C), x);
			SetField<std::int32_t>(frame, static_cast<std::uintptr_t>(-0x30), y);
			break;
		}
		Creating->safeLevel = CreatingId, Creating->safeX = x, Creating->safeY = y;
		Log(false, "zones: portal into level %d at %d,%d (game's pick %d,%d)%s", CreatingId, x, y, fromX, fromY,
		    x == fromX && y == fromY ? ", no entry stairs room found" : ", moved to the entry stairs");
	}
	return At<RoomHasFn>(RoomHasRva)(room, x, y);
}

// Monster spawns (the game's spawn core D2R+0x493CC0 (params: +0 game, +8 room, +0x18 monster)): none in a zone's level 2 or its
// town stand-in (our levels without a template), whatever spawns them (room population, presets, groups).
constexpr std::uint64_t SpawnCoreRva = 0x493CC0;
constexpr std::array<std::uint8_t, 15> SpawnCoreBytes { 0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7C, 0x24, 0x20 };
using SpawnCoreFn = void* (*)(void* params) noexcept;
SpawnCoreFn      SpawnCoreOrig {};
std::atomic<int> EmptyBlocked { 0 };

bool EmptyLevel(int level) noexcept {
	const int base = ZoneBase.load(std::memory_order_relaxed);
	return base > 0 && level >= base && level < base + ZoneSlots && ZoneTemplate[level - base].load() == 0;
}

// Monster type diagnosis (0.0.69): the zone's picks didn't spawn (0.0.68: picks 96,630,662... but 46,17,134... spawned). For the
// first spawns in each zone level: the monster asked for, the level row's lists in every bank and in the game's current table
// (datatables +0x1460), and the call stack (D2R RVAs) that asked for it.
std::atomic<int> SpawnDiagLogs { 0 };
void LogZoneSpawn(void* params, void* room) noexcept {
	const int level = At<RoomLevelFn>(0x2EFC10)(room), base = ZoneBase.load(std::memory_order_relaxed);
	if (level < base || level >= base + ZoneSlots) return;
	const int kind = (level - base) % ZoneParts;
	if (kind != KindMain && kind != KindDungeon) return;
	static std::atomic<int> perLevel[ZoneSlots] {};
	if (perLevel[level - base].fetch_add(1, std::memory_order_relaxed) >= 12 || SpawnDiagLogs.fetch_add(1, std::memory_order_relaxed) >= 120) return;
	const int mon = Field<std::int32_t>(params, 0x18);
	void* frames[12] {};
	const USHORT n = RtlCaptureStackBackTrace(1, 12, frames, nullptr);
	std::string stack;
	for (USHORT i = 0; i < n; ++i) {
		const auto a = reinterpret_cast<std::uintptr_t>(frames[i]);
		char buf[32];
		if (a >= Base && a < Base + 0x4000000) std::snprintf(buf, sizeof(buf), " D2R+%llX", static_cast<unsigned long long>(a - Base));
		else std::snprintf(buf, sizeof(buf), " %llX", static_cast<unsigned long long>(a));
		stack += buf;
	}
	Log(false, "spawn diag: level %d (kind %d) monster %d, params +0x10 %d +0x1C %d +0x20 %d; stack%s", level, kind, mon, Field<std::int32_t>(params, 0x10),
	    Field<std::int32_t>(params, 0x1C), Field<std::int32_t>(params, 0x20), stack.c_str());
	if (perLevel[level - base].load() != 1) return;
	for (int m = 0; m < 4; ++m) {
		const ZoneBank& b = Banks[m];
		if (!b.levels || !b.tables) continue;
		auto list = [&](const std::uint8_t* row, std::uintptr_t off) {
			std::string t;
			for (int i = 0; i < MonSlots; ++i) {
				const auto v = Field<std::int16_t>(row, off + i * 2);
				if (v < 0) break;
				t += (t.empty() ? "" : ",") + std::to_string(v);
			}
			return t;
		};
		const std::uint8_t* ours = b.levels + level * LevelRow;
		const auto*         live = Field<std::uint8_t*>(b.tables, LevelsVec);
		const auto          liveCount = Field<std::uint64_t>(b.tables, LevelsVec + 8);
		Log(false, "spawn diag: bank %d tables %p levels ours %p live %p (count %llu): row %d id %d mon [%s] nmon [%s] umon [%s] count %d/%d/%d",
		    m, b.tables, b.levels, live, static_cast<unsigned long long>(liveCount), level, Field<std::uint16_t>(ours, LvId), list(ours, LvMon).c_str(),
		    list(ours, LvNMon).c_str(), list(ours, LvUMon).c_str(), Field<std::uint8_t>(ours, LvMonCount), Field<std::uint8_t>(ours, LvMonCount + 1),
		    Field<std::uint8_t>(ours, LvMonCount + 2));
		if (live && live != b.levels && static_cast<std::uint64_t>(level) < liveCount) {
			const std::uint8_t* row = live + level * LevelRow;
			Log(false, "spawn diag: bank %d LIVE row %d id %d nmon [%s] umon [%s]", m, level, Field<std::uint16_t>(row, LvId), list(row, LvNMon).c_str(), list(row, LvUMon).c_str());
		}
	}
}

std::atomic<int> EntryBlocked { 0 };
void* HookSpawnCore(void* params) noexcept {
	void* room = params ? Field<void*>(params, 8) : nullptr;
	if (room && ZoneBase.load(std::memory_order_relaxed) > 0) {
		const int level = At<RoomLevelFn>(0x2EFC10)(room);
		if (EmptyLevel(level)) {
			if (EmptyBlocked.fetch_add(1) < 5) Log(false, "zones: no monster %d in level %d (empty)", Field<std::int32_t>(params, 0x18), level);
			return nullptr;
		}
		const int base = ZoneBase.load(std::memory_order_relaxed);
		// No monster in the entry and exit areas.
		if (level >= base && level < base + ZoneSlots && ((level - base) % ZoneParts == KindEntry || (level - base) % ZoneParts == KindExit)) {
			if (EntryBlocked.fetch_add(1) < 5) Log(false, "zones: no monster %d in level %d (entry or exit area)", Field<std::int32_t>(params, 0x18), level);
			return nullptr;
		}
		// No monster in a zone's entry stairs room, where you arrive.
		if (level >= base && level < base + ZoneSlots && ZoneTemplate[level - base].load()) {
			const auto* room2 = Field<std::uint8_t*>(room, 0x18);
			const std::uint32_t bit = ZoneEntryBit[level - base].load();
			if (room2 && bit && (Field<std::uint32_t>(room2, 0x50) & bit)) {
				if (EntryBlocked.fetch_add(1) < 5) Log(false, "zones: no monster %d in the entry stairs room of level %d", Field<std::int32_t>(params, 0x18), level);
				return nullptr;
			}
		}
	}
	if (room && ZoneBase.load(std::memory_order_relaxed) > 0) LogZoneSpawn(params, room);
	void* unit = SpawnCoreOrig(params);
	// The zone's outdoor area: extra copies of a plain spawn (params +0x20 flags 0: room population and groups), ZoneOutdoorExtra %.
	static thread_local bool     extra = false;
	static thread_local uint32_t roll  = 0x9E3779B9u ^ GetCurrentThreadId();
	if (const int pct = ZoneOutdoorExtra.load(std::memory_order_relaxed); unit && pct > 0 && !extra && Field<std::int32_t>(params, 0x20) == 0) {
		const int level = At<RoomLevelFn>(0x2EFC10)(room), base = ZoneBase.load(std::memory_order_relaxed);
		if (base > 0 && level >= base && level < base + ZoneSlots && (level - base) % ZoneParts == KindMain) {
			roll ^= roll << 13, roll ^= roll >> 17, roll ^= roll << 5;
			int copies = pct / 100 + (static_cast<int>(roll % 100) < pct % 100 ? 1 : 0), made = 0;
			alignas(16) std::uint8_t copy[0x48]; // the params as far as the core reads them (+0x20 flags and a little more)
			extra = true;
			for (int i = 0; i < copies; ++i) {
				std::memcpy(copy, params, sizeof(copy));
				if (SpawnCoreOrig(copy)) ++made;
			}
			extra = false;
			static std::atomic<int> tries { 0 }, done { 0 };
			const int t = tries.fetch_add(copies) + copies, d = done.fetch_add(made) + made;
			if (copies && (t <= 3 || t % 200 < copies)) Log(false, "zones: outdoor extra spawns: %d of %d made", d, t);
		}
	}
	return unit;
}

// Preset monsters (D2R+0x50A050 (game, room, preset, x, y, ...): the map's own monsters, camps, superuniques): none in our zones.
constexpr std::uint64_t PresetSpawnRva = 0x50A050, PresetSpawnCalls[6] { 0x452AEA, 0x45CFE5, 0x48DECD, 0x51835F, 0x54905B, 0x5950DA };
using PresetSpawnFn = void* (*)(void* game, void* room, std::uint64_t preset, std::uint64_t x, std::uint64_t y, std::uint64_t a6, std::uint64_t a7) noexcept;
std::atomic<int> PresetBlocked { 0 };
void* HookPresetSpawn(void* game, void* room, std::uint64_t preset, std::uint64_t x, std::uint64_t y, std::uint64_t a6, std::uint64_t a7) noexcept {
	if (room && ZoneBase.load(std::memory_order_relaxed) > 0) {
		const int level = At<RoomLevelFn>(0x2EFC10)(room), base = ZoneBase.load(std::memory_order_relaxed);
		if (level >= base && level < base + ZoneSlots) {
			if (PresetBlocked.fetch_add(1, std::memory_order_relaxed) < 30)
				Log(false, "zones: no preset monster %d in level %d (at %d,%d)", static_cast<int>(preset), level, static_cast<int>(x), static_cast<int>(y));
			return nullptr;
		}
	}
	return At<PresetSpawnFn>(PresetSpawnRva)(game, room, preset, x, y, a6, a7);
}

// A player arriving in a zone's town stand-in (behind the entry stairs) is sent on to Harrogath's waypoint (D2R+0x488180, reason 0xD).
using WarpUnitFn = std::uint64_t (*)(void* game, void* unit, int level, int reason) noexcept;
void SendStandInsToTown(std::uint8_t* game) noexcept {
	const int base = ZoneBase.load(std::memory_order_relaxed);
	if (base <= 0) return;
	auto* client = Field<std::uint8_t*>(game, GameClients);
	for (int guard = 0; client && guard < 64; ++guard, client = Field<std::uint8_t*>(client, ClientNext)) {
		void* player = Field<std::uint32_t>(client, 4) == 4 ? At<ClientPlayerFn>(0x484C90)(client, 0) : nullptr;
		void* room   = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
		if (!room) continue;
		const int level = At<RoomLevelFn>(0x2EFC10)(room);
		if (level < base || level >= base + ZoneSlots || !ZoneStandIn[level - base].load()) continue;
		static std::uint64_t last = 0; // one warp at a time: the move may finish on a later frame
		if (GetTickCount64() - last < 1500) continue;
		last = GetTickCount64();
		// The dungeon's down stairs (the zone's third level): back to the outdoor area, at the dungeon's entrance (WarpUnit's 4th
		// argument is the level to arrive next to: the game looks for the room of the outdoor area that leads to the dungeon).
		if (const GameMods* g = ModsOf(game); g && g->zoneId && level == g->zoneId + KindStandIn) {
			Log(false, "zones: player took the dungeon's down stairs (level %d): sent back to level %d, at the entrance of level %d", level, g->zoneId, g->zoneId + 1);
			At<WarpUnitFn>(0x488180)(game, player, g->zoneId, g->zoneId + 1);
			continue;
		}
		Log(false, "zones: player took the down stairs to level %d: sent to Harrogath", level);
		At<WarpUnitFn>(0x488180)(game, player, Harrogath, 0xD);
	}
}

// The game's monster regions (game +0x1D0: one per level id, built once at game creation by D2R+0x508750 from the level rows):
// the room population picks from the region (+0x10 count, +0x11 rarity sum, +0x14 entries of 0x34: word monster, byte rarity),
// not from the row. Our rows change when a zone opens, after the regions were built, so the zone got the previous picks
// (0.0.69 log). Rebuilt here from the new row like the game does: 0x509940 (mode, row, region, seed, hell lists) appends the
// entries, 0x4195E0 (mode, seed, entry, 3) sets each one up.
using RegionFillFn  = void (*)(std::uint8_t mode, const void* row, void* region, void* seed, int nightmareLists) noexcept;
using RegionEntryFn = void (*)(std::uint8_t mode, void* seed, void* entry, int flags) noexcept;
void RebuildRegion(std::uint8_t* game, std::uint8_t mode, int id, std::uint64_t& state) noexcept {
	auto** regions = Field<std::uint8_t**>(game, 0x1D0);
	if (!regions || mode > 3 || !Banks[mode].levels) return;
	std::uint8_t* region = regions[id];
	if (!region) return Log(true, "zones: level %d has no monster region", id);
	std::string before;
	for (int i = 0; i < region[0x10] && i < 13; ++i) before += (before.empty() ? "" : ",") + std::to_string(Field<std::int16_t>(region, 0x14 + i * 0x34));
	std::uint32_t seed[2] {};
	At<void (*)(void*, std::uint32_t) noexcept>(0x367110)(seed, static_cast<std::uint32_t>(Mix(state)) | 1);
	region[0x10] = 0, region[0x11] = 0;
	const std::uint8_t* row = Banks[mode].levels + id * LevelRow;
	At<RegionFillFn>(0x509940)(mode, row, region, seed, Field<std::uint8_t>(game, GameDifficulty) > 0 ? 1 : 0);
	// The density too: the game took it from the level row at game creation (D2R+0x508921), before this zone's row was written.
	const int difficulty = std::min<int>(Field<std::uint8_t>(game, GameDifficulty), 2);
	const std::int32_t density = Field<std::int32_t>(row, LvDen + difficulty * 4), oldDensity = Field<std::int32_t>(region, 0x2B8);
	if (density > 0) SetField<std::int32_t>(region, 0x2B8, density);
	Log(false, "zones: level %d density %d -> %d", id, oldDensity, Field<std::int32_t>(region, 0x2B8));
	std::string after;
	for (int i = 0; i < region[0x10] && i < 13; ++i) {
		At<RegionEntryFn>(0x4195E0)(mode, seed, region + 0x14 + i * 0x34, 3);
		after += (after.empty() ? "" : ",") + std::to_string(Field<std::int16_t>(region, 0x14 + i * 0x34));
	}
	Log(false, "zones: level %d monster region rebuilt: [%s] -> [%s] (row picks %d of %d)", id, before.c_str(), after.c_str(), row[0x3A], row[LvMonCount + 1]);
}

void ZoneBox(std::uint8_t mode, int id, int& x, int& y, int& w, int& h) noexcept;

// Why a zone portal cannot open now (empty: it can), the checks OpenZonePortal makes first.
// ---- zone slot recycling (0.0.110) ----
// A game has ZoneSlots / ZoneParts zone slots; once all are used, a new zone takes the oldest one. Its level records are deleted
// on both sides first, so the next GetLevel (D2R+0x3267C0) makes them again from the rewritten rows, with a new layout seed.
// The level list: drlg+0x868 (next +0x1B8, id +0x1F8, active +0xC, first room +0x10); link records drlg+0x118 (id +0, next +0x48).
// A record goes only when the game has already let go of its rooms (D2R+0x327370 frees an idle level's rooms ~10 frames after
// the last player left), the way DRLG_FreeDrlg (D2R+0x326600) frees them: FreeLevel (D2R+0x327C40, mode, level, 0) + pool free.
using FreeLevelFn = void (*)(std::uint8_t mode, void* level, int keep) noexcept;
using PoolLockFn  = void (*)(void* lock) noexcept;
using PoolFreeFn  = void (*)(void* pool, void* block) noexcept;
constexpr std::uint64_t LevelLockRva = 0x2A9A8A8, LevelPoolRva = 0x2A9A810, WarpLockRva = 0x2A9A808, WarpPoolRva = 0x2A9A770;

void RememberDrlgMode(std::uint8_t mode, void* level) noexcept;
void* DrlgOfUnit(void* unit) noexcept;
int  DrlgModeOf(void* drlg) noexcept; // -1 = not seen

// Levels first..first+count-1 in this drlg: how many have a record, and whether any is still in use (active or with rooms).
int ZoneRecords(void* drlg, int first, int count, bool& busy) noexcept {
	int held = 0;
	busy     = false;
	auto* level = drlg ? Field<std::uint8_t*>(drlg, 0x868) : nullptr;
	for (int guard = 0; level && guard < 1000; ++guard, level = Field<std::uint8_t*>(level, 0x1B8)) {
		const int id = Field<std::int32_t>(level, 0x1F8);
		if (id < first || id >= first + count) continue;
		++held;
		if (Field<std::int32_t>(level, 0xC) || Field<void*>(level, 0x10)) busy = true;
	}
	return held;
}

// Deletes those records (call only when ZoneRecords said none is busy). Returns how many went.
int FreeZoneRecords(std::uint8_t mode, void* drlg, int first, int count) noexcept {
	int freed = 0;
	auto** link = reinterpret_cast<std::uint8_t**>(static_cast<std::uint8_t*>(drlg) + 0x868);
	for (int guard = 0; *link && guard < 1000; ++guard) {
		std::uint8_t* level = *link;
		const int     id    = Field<std::int32_t>(level, 0x1F8);
		if (id < first || id >= first + count) {
			link = reinterpret_cast<std::uint8_t**>(level + 0x1B8);
			continue;
		}
		*link = Field<std::uint8_t*>(level, 0x1B8);
		At<FreeLevelFn>(0x327C40)(mode, level, 0);
		At<PoolLockFn>(0x122AD60)(reinterpret_cast<void*>(Base + LevelLockRva));
		At<PoolFreeFn>(0x1230490)(reinterpret_cast<void*>(Base + LevelPoolRva), level);
		At<PoolLockFn>(0x122AD90)(reinterpret_cast<void*>(Base + LevelLockRva));
		++freed;
	}
	auto** wlink = reinterpret_cast<std::uint8_t**>(static_cast<std::uint8_t*>(drlg) + 0x118);
	for (int guard = 0; *wlink && guard < 1000; ++guard) {
		std::uint8_t* warp = *wlink;
		const int     id   = Field<std::int32_t>(warp, 0);
		if (id < first || id >= first + count) {
			wlink = reinterpret_cast<std::uint8_t**>(warp + 0x48);
			continue;
		}
		*wlink = Field<std::uint8_t*>(warp, 0x48);
		At<PoolLockFn>(0x122AD60)(reinterpret_cast<void*>(Base + WarpLockRva));
		At<PoolFreeFn>(0x1230490)(reinterpret_cast<void*>(Base + WarpPoolRva), warp);
		At<PoolLockFn>(0x122AD90)(reinterpret_cast<void*>(Base + WarpLockRva));
	}
	return freed;
}

// The game keeps the units of a room it lets go (items on the ground, monsters left alive) in per-act lists by the room's
// position (game +0x1B0: vector of list heads per act; node +0 x, +4 y in subtiles, +0x20 next; D2R+0x503790 gives them back
// when a room at that spot comes back). A rebuilt zone has rooms at the same spots: the old zone's units came back in it
// (0.0.113). Its nodes are dropped (unlinked; their few bytes stay allocated) before the zone is rebuilt.
int PurgeInactiveUnits(std::uint8_t* game, void* drlg, int first, int count) noexcept {
	struct Box { int x0, y0, x1, y1; } boxes[8] {};
	int n = 0;
	auto* level = drlg ? Field<std::uint8_t*>(drlg, 0x868) : nullptr;
	for (int guard = 0; level && guard < 1000 && n < 8; ++guard, level = Field<std::uint8_t*>(level, 0x1B8)) {
		const int id = Field<std::int32_t>(level, 0x1F8);
		if (id < first || id >= first + count) continue;
		const int x = Field<std::int32_t>(level, 0x24), y = Field<std::int32_t>(level, 0x28), w = Field<std::int32_t>(level, 0x2C), h = Field<std::int32_t>(level, 0x30);
		if (w > 0 && h > 0) boxes[n++] = { x * 5, y * 5, (x + w) * 5, (y + h) * 5 };
	}
	if (!n || !game) return 0;
	auto**       heads = Field<std::uint8_t**>(game, 0x1B0);
	const auto   acts  = Field<std::uint64_t>(game, 0x1B8);
	int          purged = 0;
	for (std::uint64_t act = 0; heads && act < acts && act < 8; ++act) {
		std::uint8_t** link = &heads[act];
		for (int guard = 0; *link && guard < 100000; ++guard) {
			std::uint8_t* node = *link;
			const int     x = Field<std::int32_t>(node, 0), y = Field<std::int32_t>(node, 4);
			bool          inside = false;
			for (int i = 0; i < n && !inside; ++i) inside = x >= boxes[i].x0 && x < boxes[i].x1 && y >= boxes[i].y0 && y < boxes[i].y1;
			if (inside) *link = Field<std::uint8_t*>(node, 0x20), ++purged;
			else link = reinterpret_cast<std::uint8_t**>(node + 0x20);
		}
	}
	return purged;
}

// The client's copy: each closed zone's level records go as soon as the client has let go of their rooms (not the last opened
// zone: a player can still be on his way out of it). ClientHeld: a bit per zone slot whose records the client still has.
std::atomic<std::uint32_t> ClientHeld { 0 };
std::atomic<int>           CurrentZoneSlot { -1 };

void RecycleClientRecords() noexcept {
	static std::uint64_t next = 0;
	const std::uint64_t  now  = GetTickCount64();
	if (now < next) return;
	next = now + 250;
	const int base = ZoneBase.load(std::memory_order_relaxed);
	const int index = At<LocalIndexFn>(0x8B2D0)();
	if (base <= 0 || index < 0 || index >= 8) return;
	void* me   = At<PlayerByIndexFn>(0x9A480)(index);
	void* drlg = DrlgOfUnit(me);
	if (!drlg) return;
	void*     myRoom  = me ? At<UnitRoomFn>(0x34B440)(me) : nullptr;
	auto*     myRoom2 = myRoom ? Field<std::uint8_t*>(myRoom, 0x18) : nullptr;
	auto*     myLevel = myRoom2 ? Field<std::uint8_t*>(myRoom2, 0x90) : nullptr;
	const int myId    = myLevel ? Field<std::int32_t>(myLevel, 0x1F8) : 0;
	std::uint32_t held = 0;
	for (int slot = 0; slot < ZoneSlots / ZoneParts; ++slot) {
		bool      busy  = false;
		const int first = base + slot * ZoneParts;
		if (!ZoneRecords(drlg, first, ZoneParts, busy)) continue;
		const int mode = DrlgModeOf(drlg);
		// 0.0.117: the rooms the map reveal loaded (0.0.116) stay loaded on the client (closing hung on them): once the zone is
		// closed and the player is out of it, its records go even with rooms in them (FreeLevel keep 0 frees the rooms too).
		const bool away = myId < first || myId >= first + ZoneParts;
		if ((busy && !away) || (ZonePortalOpen.load() && slot == CurrentZoneSlot.load()) || mode < 0) { // the open zone stays (its records are being made or used)
			held |= 1u << slot;
			continue;
		}
		const int freed = FreeZoneRecords(static_cast<std::uint8_t>(mode), drlg, first, ZoneParts);
		Log(false, "recycle: client let go of zone levels %d-%d: %d level records deleted", first, first + ZoneParts - 1, freed);
	}
	ClientHeld = held;
}

// 0.0.116: a zone's maps are revealed from the start. Client, UI tick: the levels of the zone the player is in (the one he is in,
// and the outdoor area with its entry and exit areas, which share a map) are revealed a few rooms at a time: each Room2 is
// loaded (D2R+0x3289A0, as the game does near the player; it lets go of far ones itself) and its automap cells added the way
// the game reveals a whole room (D2R+0xD2240 (room): its level's layer, RevealRoom D2R+0xD6550 (mode, room, 1, cells)).
constexpr std::uint64_t RevealRoomRva = 0xD2240;
constexpr int           RevealPerTick = 4;
struct RevealState {
	void*         level = nullptr;
	std::uint32_t seed  = 0;
	int           next  = 0; // rooms done (in the level's list order)
	bool          done  = false;
};
RevealState Revealed[8];
int         RevealLogs = 0;
void RevealClientZone() noexcept {
	const int base = ZoneBase.load(std::memory_order_relaxed);
	const int index = At<LocalIndexFn>(0x8B2D0)();
	if (base <= 0 || index < 0 || index >= 8) return;
	void* player = At<PlayerByIndexFn>(0x9A480)(index);
	void* room   = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
	auto* room2  = room ? Field<std::uint8_t*>(room, 0x18) : nullptr;
	auto* here   = room2 ? Field<std::uint8_t*>(room2, 0x90) : nullptr;
	auto* drlg   = here ? Field<std::uint8_t*>(here, 0x1C8) : nullptr;
	const int id = here ? Field<std::int32_t>(here, 0x1F8) : 0;
	if (!drlg || id < base || id >= base + ZoneSlots) return;
	const int mode = DrlgModeOf(drlg);
	if (mode < 0) return;
	const int kind = (id - base) % ZoneParts, first = id - kind;
	int       budget = RevealPerTick;
	for (auto* level = Field<std::uint8_t*>(drlg, 0x868); level && budget > 0; level = Field<std::uint8_t*>(level, 0x1B8)) {
		const int lid = Field<std::int32_t>(level, 0x1F8);
		const bool mine = lid == id || (kind != KindDungeon && kind != KindStandIn && lid >= first && lid < first + ZoneParts &&
		                                (lid - first == KindMain || lid - first == KindEntry || lid - first == KindExit));
		if (!mine || !Field<void*>(level, 0x10)) continue;
		const std::uint32_t seed = Field<std::uint32_t>(level, 0x1E4);
		RevealState*        st   = nullptr;
		for (auto& r : Revealed)
			if (r.level == level && r.seed == seed) st = &r;
		if (!st) {
			static int cursor = 0;
			st  = &Revealed[cursor++ & 7];
			*st = { level, seed, 0, false };
		}
		if (st->done) continue;
		int i = 0;
		for (auto* r = Field<std::uint8_t*>(level, 0x10); r && budget > 0 && i < 4096; r = Field<std::uint8_t*>(r, 0x48), ++i) {
			if (i < st->next) continue;
			if (!Field<void*>(r, 0x58)) At<ActivateRoomFn>(0x3289A0)(static_cast<std::uint8_t>(mode), r);
			if (void* active = Field<void*>(r, 0x58)) At<void (*)(void*) noexcept>(RevealRoomRva)(active);
			st->next = i + 1, --budget;
		}
		if (budget > 0 || !Field<void*>(level, 0x10)) {
			st->done = true;
			if (RevealLogs < 40) ++RevealLogs, Log(false, "automap: level %d revealed (%d rooms)", lid, st->next);
		}
	}
}

// Server, game thread: the zone slot for the next zone (-1 + problem when none can be had now, -2 when the last zone has
// not unloaded yet: the portal waits for it).
int ZoneSlotFor(std::uint8_t* game, const GameMods& g, std::string& problem) noexcept {
	const int slots = ZoneSlots / ZoneParts, slot = (g.zonesUsed / ZoneParts) % slots;
	if (g.zonesUsed < ZoneSlots) return slot; // never used
	const int base = ZoneBase.load(), first = base + slot * ZoneParts;
	void* drlg = nullptr;
	for (auto* client = Field<std::uint8_t*>(game, GameClients); client; client = Field<std::uint8_t*>(client, ClientNext)) {
		void* player = Field<std::uint32_t>(client, 4) == 4 ? At<ClientPlayerFn>(0x484C90)(client, 0) : nullptr;
		void* room   = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
		const int at = room ? At<RoomLevelFn>(0x2EFC10)(room) : 0;
		if (at >= first && at < first + ZoneParts) return problem = "A player is still in the last zone: a new one opens once everyone is out.", -1;
		if (!drlg) drlg = DrlgOfUnit(player);
	}
	bool busy = false;
	ZoneRecords(drlg, first, ZoneParts, busy);
	if (!drlg || busy || (ClientHeld.load() & (1u << slot)))
		return problem = "the last zone is still loaded", -2;
	return slot;
}

constexpr int PortalWaitFrames = 25 * 30; // up to 30 s
std::atomic<int> PortalWait { 0 };

std::string ZoneOpenProblem(std::uint8_t* game) noexcept {
	if (!game) return "Superior zone: not in a game.";
	if (ZoneBase.load() <= 0) return "TZ Plus zones are not available (see the log).";
	const auto mode = Field<std::uint8_t>(game, GameMode);
	GameMods*  g    = ModsOf(game);
	if (!g || mode > 3 || !Banks[mode].levels) return "TZ Plus zones are only in Nightmare and Hell games.";
	void* player = nullptr;
	auto* client = Field<std::uint8_t*>(game, GameClients);
	for (int guard = 0; client && guard < 64 && !player; ++guard, client = Field<std::uint8_t*>(client, ClientNext))
		if (Field<std::uint32_t>(client, 4) == 4) player = At<ClientPlayerFn>(0x484C90)(client, 0);
	void* room = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
	if (!room || At<RoomLevelFn>(0x2EFC10)(room) != Harrogath) return "Stand in Harrogath to open a zone portal.";
	if (g->portal) return "A zone portal is already open: close it first.";
	if (PortalWait > 0 || PortalRequested.load()) return "A zone portal is already opening.";
	std::string problem;
	return ZoneSlotFor(game, *g, problem) == -2 ? std::string() : problem; // still loaded: the portal waits for it
}

void OpenZonePortal(std::uint8_t* game) noexcept {
	const bool superior = SuperiorPending.exchange(false); // paid: the shards go once the portal is open
	const int base = ZoneBase.load();
	if (base <= 0) return SetPortalResult("TZ Plus zones: not available (the level tables could not be extended, see the log)");
	const int  difficulty = Field<std::uint8_t>(game, GameDifficulty);
	const auto mode       = Field<std::uint8_t>(game, GameMode);
	GameMods*  g          = ModsOf(game);
	if (!g || mode > 3 || !Banks[mode].levels) return SetPortalResult("TZ Plus zones: only in Nightmare or Hell games with TZ Plus on");
	void* player = nullptr;
	auto* client = Field<std::uint8_t*>(game, GameClients);
	for (int guard = 0; client && guard < 64 && !player; ++guard, client = Field<std::uint8_t*>(client, ClientNext))
		if (Field<std::uint32_t>(client, 4) == 4) player = At<ClientPlayerFn>(0x484C90)(client, 0);
	void* room = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
	if (!room || At<RoomLevelFn>(0x2EFC10)(room) != Harrogath) return SetPortalResult("TZ Plus zones: stand in Harrogath to open a zone portal");
	if (g->portal) return SetPortalResult("TZ Plus zones: a zone portal is already open in this game, close it first");
	std::string problem;
	const int   slot = ZoneSlotFor(game, *g, problem);
	if (slot == -2) { // the last zone unloads a few seconds after everyone left it: ask again next frame, up to PortalWaitFrames
		if (superior) SuperiorPending = true;
		if (++PortalWait == 1) Log(false, "zones: %s, the portal waits for it", problem.c_str());
		if (PortalWait < PortalWaitFrames) return void(PortalRequested = true);
		PortalWait = 0;
		if (superior) Log(true, "zones: the superior zone could not open after the shards were paid (the last zone never unloaded)");
		return SetPortalResult("TZ Plus zones: the last zone did not unload, try again");
	}
	PortalWait = 0;
	if (slot < 0) return SetPortalResult("TZ Plus zones: %s", problem.c_str());
	const int id = base + slot * ZoneParts;
	if (g->zonesUsed >= ZoneSlots) {
		bool busy = false;
		void* drlg = nullptr;
		for (auto* c = Field<std::uint8_t*>(game, GameClients); c && !drlg; c = Field<std::uint8_t*>(c, ClientNext))
			if (Field<std::uint32_t>(c, 4) == 4) drlg = DrlgOfUnit(At<ClientPlayerFn>(0x484C90)(c, 0));
		const int held   = ZoneRecords(drlg, id, ZoneParts, busy);
		const int purged = drlg && !busy ? PurgeInactiveUnits(game, drlg, id, ZoneParts) : 0;
		const int freed  = drlg && !busy ? FreeZoneRecords(mode, drlg, id, ZoneParts) : 0;
		Log(false, "recycle: %d stored ground units of the last zone dropped", purged);
		Log(false, "recycle: zone levels %d-%d reused: %d of %d server level records deleted", id, id + ZoneParts - 1, freed, held);
	}
	CurrentZoneSlot = slot;
	std::uint64_t state = Field<std::uint64_t>(game, GameSeed) ^ (static_cast<std::uint64_t>(std::time(nullptr)) << 16) ^ static_cast<std::uint64_t>(id);
	// A zone = an outdoor area (where the portal arrives) + its dungeon, one level; the dungeon's down stairs lead to Harrogath
	// (through an empty stand-in level, the third slot).
	// The act picked on Roran's menu, else a random one.
	constexpr int  pairs  = static_cast<int>(sizeof(ZonePairs) / sizeof(ZonePairs[0]));
	const int      choice = ZoneActChoice.load();
	const ZonePair pair   = ZonePairs[choice > 0 && choice <= pairs ? choice - 1 : static_cast<int>(Mix(state) % pairs)];
	ZoneOutdoorExtra      = pair.outdoorExtra;
	const int      tmpl = pair.outdoor, dungeon = pair.dungeon;
	if (tmpl >= Banks[mode].count || dungeon >= Banks[mode].count || !MazeOf(Banks[mode], dungeon))
		return SetPortalResult("TZ Plus zones: the level tables have no %d / %d to copy", tmpl, dungeon);
	{
		const int layer = NextLayer.fetch_add(ZoneParts);
		for (int i = 0; i < ZoneParts; ++i) ZoneLayer[id + i - base] = layer + i;
		// The entry and exit areas share the outdoor area's automap layer (walking between them keeps the map, like the act's areas).
		ZoneLayer[id + KindEntry - base] = layer, ZoneLayer[id + KindExit - base] = layer;
	}
	// The zone's monsters, once for all banks.
	ForcedCount = 0;
	if (const auto& pool = Banks[mode].pool; !pool.empty())
		for (int tries = 0; ForcedCount < ZoneMonsters && ForcedCount < static_cast<int>(pool.size()) && tries < 200; ++tries) {
			const std::int16_t m = pool[Mix(state) % pool.size()];
			if (MonsterBanned(m)) continue; // offered away (a rune in the Offering tab)
			if (std::find(ForcedPicks, ForcedPicks + ForcedCount, m) == ForcedPicks + ForcedCount) ForcedPicks[ForcedCount++] = m;
		}
	{
		// The dungeon's template stairs: toward the outdoor area (its entry), and deeper (its down stairs).
		std::int32_t deeper = 0;
		const std::uint8_t* ddef = Banks[mode].defs + dungeon * DefRow;
		for (int i = 0; i < 8; ++i)
			if (const std::int32_t v = Field<std::int32_t>(ddef, DefVis + i * 4); v > 0 && v != tmpl && Field<std::int32_t>(ddef, DefWarp + i * 4) >= 0) deeper = v;
		const ZoneLink outdoorLinks[] { { dungeon, id + 1 } };
		// The dungeon's down stairs lead to an empty stand-in level (a stairs tile must lead to a level that links back, else the
		// client crashes reaching it, 0.0.55); a player arriving there is sent back to the outdoor area (SendStandInsToTown).
		// The Stony Tomb (0.0.121): its up stairs room has three openings (the game's only kind, a T), so the zone's way in is its
		// down stairs room (one opening, HookTombPrev): the down stairs lead up to the outdoor area, and there's no way on.
		const bool     nextEntry = dungeon == TombDungeon && deeper;
		const ZoneLink dungeonLinks[] { { nextEntry ? deeper : tmpl, id }, { deeper, id + 2 } };
		for (int bank = 1; bank <= 3; ++bank) {
			std::uint64_t copy = state, copy1 = state, copy2 = state;
			SetupZone(Banks[bank], id, tmpl, copy, 0, 0, false, outdoorLinks, 1, 0);
			SetupZone(Banks[bank], id + 1, dungeon, copy1, 0, 0, false, dungeonLinks, nextEntry ? 1 : deeper ? 2 : 1, nextEntry ? deeper : tmpl);
			SetupZone(Banks[bank], id + 2, dungeon, copy2, id + 1, 0, true);
			// The entry and exit areas: empty copies of the outdoor area; the outdoor area and they list each other as neighbours
			// (LevelDefs Vis with Warp -1, like the act's own outdoor areas), which the game turns into passages (BuildZoneLevel).
			std::uint64_t copy3 = state, copy4 = state;
			SetupZone(Banks[bank], id + KindEntry, tmpl, copy3, 0, 0, true);
			SetupZone(Banks[bank], id + KindExit, tmpl, copy4, 0, 0, true);
			if (std::uint8_t* defs = Banks[bank].defs; defs && id + KindExit < Banks[bank].count + ZoneSlots) {
				auto neighbour = [&](int level, int index, int other) {
					SetField<std::int32_t>(defs + level * DefRow, DefVis + index * 4, other);
					SetField<std::int32_t>(defs + level * DefRow, DefWarp + index * 4, -1);
				};
				for (const int small : { id + KindEntry, id + KindExit })
					for (int i = 0; i < 8; ++i) neighbour(small, i, 0);
				// The outdoor area's first two free Vis (its own stairs keep theirs: Upper Kurast's sewers are Vis 0/1).
				int freeVis[2] { -1, -1 };
				for (int i = 0, k = 0; i < 8 && k < 2; ++i)
					if (Field<std::int32_t>(defs + id * DefRow, DefVis + i * 4) <= 0) freeVis[k++] = i;
				if (freeVis[1] < 0) freeVis[0] = 6, freeVis[1] = 7;
				neighbour(id, freeVis[0], id + KindEntry), neighbour(id, freeVis[1], id + KindExit);
				neighbour(id + KindEntry, 0, id), neighbour(id + KindExit, 0, id);
			}
			// Elite packs (Levels MonUMin/MonUMax, a byte per difficulty at +48/+51): x1.5 outdoors, x2 in the dungeon.
			for (const auto [lvl, pct] : { std::pair { id, OutdoorElites }, std::pair { id + 1, DungeonElites } })
				if (Banks[bank].levels && lvl < Banks[bank].count + ZoneSlots)
					for (int i = 0; i < 6; ++i) {
						std::uint8_t* row = Banks[bank].levels + lvl * LevelRow;
						SetField<std::uint8_t>(row, 48 + i, static_cast<std::uint8_t>(std::min(60, (Field<std::uint8_t>(row, 48 + i) * pct + 50) / 100)));
					}
			// The dungeon: DungeonDensity % of the outdoor area's density.
			if (Banks[bank].levels && id + 1 < Banks[bank].count + ZoneSlots)
				for (int i = 0; i < 3; ++i)
					SetField<std::int32_t>(Banks[bank].levels + (id + 1) * LevelRow, LvDen + i * 4,
					                       Field<std::int32_t>(Banks[bank].levels + id * LevelRow, LvDen + i * 4) * DungeonDensity / 100 * pair.dungeonPct / 100);
			// The outdoor area: OutdoorDensity % (after the dungeon took its share, so the dungeon keeps its own).
			if (Banks[bank].levels)
				for (int i = 0; i < 3; ++i) {
					std::uint8_t* row = Banks[bank].levels + id * LevelRow;
					SetField<std::int32_t>(row, LvDen + i * 4, Field<std::int32_t>(row, LvDen + i * 4) * OutdoorDensity / 100 * pair.outdoorPct / 100);
				}
			// A superior zone: twice the density in the outdoor area and the dungeon.
			if (superior && Banks[bank].levels)
				for (const int lvl : { id, id + 1 })
					for (int i = 0; i < 3; ++i) {
						std::uint8_t* row = Banks[bank].levels + lvl * LevelRow;
						SetField<std::int32_t>(row, LvDen + i * 4, Field<std::int32_t>(row, LvDen + i * 4) * SuperiorDensityPct / 100);
					}
		}
	}
	ForcedCount = 0;
	(void)Mix(state);
	std::string monsters;
	for (int i = 0; i < MonSlots; ++i) {
		const auto m = Field<std::int16_t>(Banks[mode].levels + id * LevelRow, LvNMon + i * 2);
		if (m < 0) break;
		monsters += (monsters.empty() ? "" : ",") + std::to_string(m);
	}
	// New mods for the game when a zone opens.
	AcquireSRWLockExclusive(&Lock);
	g->seed ^= Mix(state);
	WriteZoneStats(*g, true);
	for (auto& c : g->zoneCount) c = 0;
	AcquireSRWLockExclusive(&g->modLock);
	g->zoneMons.clear(), g->zoneMet.clear(), g->zoneClasses.clear();
	VanillaSpawnLogs = 0;
	for (int i = 0; i < 4; ++i) g->zoneGen[i] = g->zoneSeen[i] = g->zoneKilled[i] = 0;
	for (int& n : g->zoneGenPart) n = 0;
	ReleaseSRWLockExclusive(&g->modLock);
	Roll(*g);
	g->superior = false;
	if (superior) RollSuperior(*g);
	const std::string mods = Describe(*g) + (g->superior ? std::string("; superior: ") + Mods[g->extra.mod].name + " " + Roman(g->extra.tier) : std::string());
	ReleaseSRWLockExclusive(&Lock);
	SetConstants(*g, mode);
	GiveRewards(game, *g, difficulty == 2);

	// The portal: always at the same spot, by Roran's fire (in Harrogath), or next to the player when that spot is not loaded.
	// 0.0.104: the 0.0.100 spot (5151,5110) turned 180 degrees around Roran (5145,5107), then half way back towards him.
	constexpr int PortalX = 5142, PortalY = 5105;
	Coord         spot { PortalX, PortalY };
	void*         fixedRoom = At<void* (*)(void*, int, int) noexcept>(0x38DFB0)(room, PortalX, PortalY);
	if (!fixedRoom || At<RoomLevelFn>(0x2EFC10)(fixedRoom) != 109) {
		Coord at {};
		At<GetCoordsFn>(0x34A040)(player, &at);
		spot = { at.x + 3, at.y + 3 }, fixedRoom = room;
		Log(true, "zones: the portal's spot by the fire is not loaded, the portal opens next to the player");
	}
	void* freeRoom = nullptr;
	At<FindFreeSpotFn>(0x517F90)(game, fixedRoom, &spot, 3, 0x400, &freeRoom, 4, 100);
	// a10 = 1: past the game's town check (only the cow level and Pandemonium from towns); the act must still match.
	void* portal = nullptr;
	g->safeLevel = 0;
	ZoneTemplate[id - base] = tmpl, ZoneTemplate[id + 1 - base] = dungeon, ZoneTemplate[id + 2 - base] = 0; // the stand-in keeps its id: one entry room
	ZoneTemplate[id + KindEntry - base] = tmpl, ZoneTemplate[id + KindExit - base] = tmpl;
	ZoneEntryBit[id + KindEntry - base] = 0, ZoneEntryBit[id + KindExit - base] = 0;
	ZoneStandIn[id - base] = false, ZoneStandIn[id + 1 - base] = false, ZoneStandIn[id + 2 - base] = true;
	ZoneStandIn[id + KindEntry - base] = false, ZoneStandIn[id + KindExit - base] = false;
	{
		std::uint64_t layout = Field<std::uint64_t>(game, GameSeed) ^ GetTickCount64() ^ (static_cast<std::uint64_t>(id) << 40);
		for (int i = 0; i < ZoneParts; ++i) ZoneSeed[id + i - base] = static_cast<std::uint32_t>(Mix(layout)) | 1;
		ZoneDir[(id - base) / ZoneParts] = static_cast<int>(Mix(layout) & 3);
		if (tmpl == Kurast) ZoneDir[(id - base) / ZoneParts] = 2; // its openings: north (entry) and south (exit)
		Log(false, "zones: zone at level %d runs %s", id, DirNames[ZoneDir[(id - base) / ZoneParts].load()]);
	}
	for (const int level : { id, id + KindDungeon }) RebuildRegion(game, mode, level, state);
	Creating     = g;
	CreatingId   = id + KindEntry; // the portal arrives in the entry area
	CreatingGame = game;
	// 0.0.113: a blue town portal (object 59, it has a closing animation) for a zone, the red one (60, none) for a superior zone.
	const int created = freeRoom ? At<CreatePortalFn>(0x432CE0)(game, player, freeRoom, spot.x, spot.y, id + KindEntry, &portal, superior ? 60 : 59, 0, 1) : 0;
	Creating = nullptr, CreatingGame = nullptr;
	if (!created)
		return SetPortalResult("TZ Plus zones: the game refused the portal to level %d (%s) at %d,%d%s", id, LevelName(Banks[mode], tmpl).c_str(), spot.x, spot.y,
		                       freeRoom ? "" : " (no free spot)");
	g->zonesUsed += ZoneParts;
	g->zoneId = id, g->level2Id = id + 2, g->exitPortal = nullptr, g->exitPortalId = 0, g->single = ZoneSingle[id - base].load();
	g->exitX = g->exitY = 0, g->exitDone = false, g->heraldDone = false, g->heraldRoom = nullptr, g->heraldX = g->heraldY = 0, g->heraldMissile = 0, g->heraldWait = 0;
	g->passDone = !g->superior, g->passWait = 0, g->passMissile = 0;
	{
		int ex = 0, ey = 0, ew = 0, eh = 0;
		ZoneBox(mode, id + KindExit, ex, ey, ew, eh);
		int fx = 0, fy = 0;
		DirStep(DirOf(id), fx, fy);
		// subtiles, just inside the outdoor area, before the exit area's passage
		g->passX = (ex + ew / 2 - fx * (ew / 2 + PassageInset)) * 5, g->passY = (ey + eh / 2 - fy * (eh / 2 + PassageInset)) * 5;
	}
	g->portal   = portal;
	g->portalId = portal ? Field<std::uint32_t>(portal, 8) : 0;
	ZonePortalOpen = portal != nullptr;
	if (portal) {
		AcquireSRWLockExclusive(&PortalLock);
		ZonePortals[PortalCursor++ % 64] = { Field<std::uint32_t>(portal, 8), id + KindEntry };
		ReleaseSRWLockExclusive(&PortalLock);
	}
	if (!portal && superior) Log(true, "zones: the superior zone's portal was refused after the shards were paid");
	SetPortalResult("TZ Plus zone %d opened: level %d, a copy of %s (level %d) with its %s (level %d, our %d), monsters [%s], density %d/%d, Hell elite packs %d-%d/%d-%d; new mods: %s",
	                g->zonesUsed / ZoneParts, id, LevelName(Banks[mode], tmpl).c_str(), tmpl, LevelName(Banks[mode], dungeon).c_str(), dungeon, id + 1,
	                monsters.c_str(), Field<std::int32_t>(Banks[mode].levels + id * LevelRow, LvDen + 8),
	                Field<std::int32_t>(Banks[mode].levels + (id + 1) * LevelRow, LvDen + 8), Field<std::uint8_t>(Banks[mode].levels + id * LevelRow, 50), Field<std::uint8_t>(Banks[mode].levels + id * LevelRow, 53),
	                Field<std::uint8_t>(Banks[mode].levels + (id + 1) * LevelRow, 50), Field<std::uint8_t>(Banks[mode].levels + (id + 1) * LevelRow, 53), mods.c_str());
}

using RemoveUnitFn   = void (*)(void* game, void* unit) noexcept;
using RoomUnitGoneFn = void (*)(void* room, int type, std::uint32_t id) noexcept; // D2R+0x48FAA0 (the game removes a portal it could not link this way)

// A closed zone portal first plays its closing animation (object mode 3, "S1", as the game's own portals when they collapse,
// D2R+0x34E5F0 = UNITS_ChangeAnimMode), then goes away PortalCloseFrames later.
using AnimModeFn = int (*)(void* unit, int mode) noexcept;
constexpr int PortalCloseFrames = 30;
struct ClosingPortal {
	void*         game = nullptr;
	std::uint32_t id = 0, partner = 0; // the town portal and its partner in the zone
	int           wait = 0;
} Closing;
using RoomPortalFlagFn = void (*)(void* room, int clear) noexcept; // D2R+0x2F0530: room flag 0x400000 "has a portal" (keeps it loaded)

void RemovePortalUnit(std::uint8_t* game, std::uint32_t id) noexcept {
	void* portal = At<FindUnitFn>(0x48FE80)(game, 2, id);
	if (!portal) return;
	// Like the game does for a portal its owner takes back (ObjMode town portal): tell the room's clients the unit is gone,
	// remove it, and the room no longer has a portal (that flag kept the zone's entry area loaded for good, 0.0.108 log).
	void* room = At<UnitRoomFn>(0x34B440)(portal);
	if (room) At<RoomUnitGoneFn>(0x2EF4D0)(room, 2, id);
	At<RemoveUnitFn>(0x48FAA0)(game, portal);
	if (room) At<RoomPortalFlagFn>(0x2F0530)(room, 1);
}

void ForgetClosingPortal() noexcept { Closing = {}; }

int ZoneSlotFor(std::uint8_t* game, const GameMods& g, std::string& problem) noexcept;

// "Closing previous zone" until the closed zone can be rebuilt (nobody in it, its records let go on both sides).
void UnloadingTick(std::uint8_t* game) noexcept {
	static int frames = 0;
	if (!ZoneUnloading.load() || ++frames % 10) return;
	const GameMods* g = ModsOf(game);
	std::string     problem;
	if (!g || Closing.id) return;
	const int slot = ZoneSlotFor(game, *g, problem);
	if (slot == -2) {
		// Still loaded: a portal left in it (a player's town portal cast there, ...) keeps its room loaded (room flag
		// 0x400000). 0.0.115: every portal object (59 blue, 60 red) standing in the zone's levels goes, with its partner.
		// (0.0.114 looked only at the players' own town portals, PlayerData +0xA4, and found none.) Objects: game +0x546*8,
		// 128 lists by id & 0x7F (D2R+0x4925B0), unit +4 class, +8 id, +0x158 next.
		const int     first = ZoneBase.load() + (g->zonesUsed / ZoneParts) % (ZoneSlots / ZoneParts) * ZoneParts; // the zone the next portal reuses
		std::uint32_t found[16] {};
		int           count = 0, seen = 0;
		for (int bucket = 0; bucket < 128 && count < 16; ++bucket)
			for (auto* unit = Field<std::uint8_t*>(game, (0x546 + bucket) * 8); unit && count < 16 && seen < 100000; unit = Field<std::uint8_t*>(unit, 0x158), ++seen) {
				const std::uint32_t cls = Field<std::uint32_t>(unit, 4);
				if (cls != 59 && cls != 60) continue;
				void*     room = At<UnitRoomFn>(0x34B440)(unit);
				const int at   = room ? At<RoomLevelFn>(0x2EFC10)(room) : 0;
				if (at >= first && at < first + ZoneParts) found[count++] = Field<std::uint32_t>(unit, 8);
			}
		for (int i = 0; i < count; ++i) {
			void* portal = At<FindUnitFn>(0x48FE80)(game, 2, found[i]);
			if (!portal) continue;
			void*               room    = At<UnitRoomFn>(0x34B440)(portal);
			const int           at      = room ? At<RoomLevelFn>(0x2EFC10)(room) : 0;
			const std::uint32_t cls     = Field<std::uint32_t>(portal, 4);
			const std::uint32_t partner = Field<std::uint32_t>(portal, 0xE8) == 2 ? Field<std::uint32_t>(portal, 0xEC) : 0;
			RemovePortalUnit(game, found[i]);
			if (partner) RemovePortalUnit(game, partner);
			Log(false, "zones: a portal (object %u, id %u, partner %u) left in the closed zone (level %d) is gone", cls, found[i], partner, at);
		}
		static int waitLogs = 0;
		if (!count && frames % 300 == 0 && waitLogs < 20) {
			++waitLogs;
			std::string tps;
			for (auto* client = Field<std::uint8_t*>(game, GameClients); client; client = Field<std::uint8_t*>(client, ClientNext)) {
				void* player = Field<std::uint32_t>(client, 4) == 4 ? At<ClientPlayerFn>(0x484C90)(client, 0) : nullptr;
				auto* data   = player ? static_cast<std::uint8_t*>(At<void* (*)(void*) noexcept>(0x34B240)(player)) : nullptr;
				const std::uint32_t id = data ? Field<std::uint32_t>(data, 0xA4) : 0;
				void* tp   = id ? At<FindUnitFn>(0x48FE80)(game, 2, id) : nullptr;
				void* room = tp ? At<UnitRoomFn>(0x34B440)(tp) : nullptr;
				char  line[96];
				std::snprintf(line, sizeof(line), " [town portal id %u %s level %d]", id, tp ? "found" : "not found", room ? At<RoomLevelFn>(0x2EFC10)(room) : 0);
				tps += line;
			}
			Log(false, "zones: still waiting for the closed zone (%s), %d objects looked at, no portal in it;%s", problem.c_str(), seen, tps.c_str());
		}
	}
	if (slot < 0) return;
	ZoneUnloading = false;
	Log(false, "zones: the previous zone is gone, a new one can open");
}

void ClosingPortalTick(std::uint8_t* game) noexcept {
	if (!Closing.id || Closing.game != game || --Closing.wait > 0) return;
	RemovePortalUnit(game, Closing.id);
	if (Closing.partner) RemovePortalUnit(game, Closing.partner);
	Closing = {};
}

void CloseZonePortal(std::uint8_t* game) noexcept {
	GameMods* g = ModsOf(game);
	if (!g || !g->portal) return ZonePortalOpen = false, SetPortalResult("TZ Plus zones: no zone portal is open in this game");
	void* portal = At<FindUnitFn>(0x48FE80)(game, 2, g->portalId);
	if (portal == g->portal) {
		if (Closing.id && Closing.game == game) Closing.wait = 1, ClosingPortalTick(game); // an older one still closing
		// Its partner in the zone (CreatePortal D2R+0x432CE0 links them both ways: unit +0xE8 type, +0xEC id).
		const std::uint32_t partner = Field<std::uint32_t>(portal, 0xE8) == 2 ? Field<std::uint32_t>(portal, 0xEC) : 0;
		void*               other   = partner ? At<FindUnitFn>(0x48FE80)(game, 2, partner) : nullptr;
		// The blue portal (59) collapses (mode 3, as the game's own town portals) and goes when that animation ends (its
		// objects.txt frame count, record D2R+0x38FD00 (mode, class) +0xA4 = FrameCnt3 x256). The red one (60) has no mode 3
		// (0.0.111 crashed: the client's Gfx.cpp:1554 check is fatal): both go at once.
		if (Field<std::uint32_t>(portal, 4) == 59) {
			const auto* record = static_cast<const std::uint8_t*>(At<void* (*)(std::uint8_t, int) noexcept>(0x38FD00)(Field<std::uint8_t>(game, GameMode), 59));
			const int   frames = std::clamp(record ? static_cast<int>(Field<std::uint32_t>(record, 0xA4) >> 8) + 1 : PortalCloseFrames, 5, 100);
			At<AnimModeFn>(0x34E5F0)(portal, 3);
			if (other && Field<std::uint32_t>(other, 4) == 59) At<AnimModeFn>(0x34E5F0)(other, 3);
			Closing = { game, g->portalId, other ? partner : 0, frames };
			Log(false, "zones: the zone portal collapses (%d frames)", frames);
		} else {
			RemovePortalUnit(game, g->portalId);
			if (other) RemovePortalUnit(game, partner);
		}
	}
	WriteZoneStats(*g, true);
	g->portal = nullptr, g->portalId = 0, ZonePortalOpen = false, ZoneUnloading = true;
	SetPortalResult(portal ? "TZ Plus zones: the zone portal is closed" : "TZ Plus zones: the zone portal was already gone");
}

// Monsters of a zone that ended up within SafeRadius of its entry portal: moved out to the edge of that area.
using MoveUnitFn = void (*)(void* game, void* unit, void* room, int x, int y, int a6, int a7) noexcept;
using MoveDoneFn = void (*)(void* unit, int flag) noexcept;
using RoomAtFn   = void* (*)(void* room, int x, int y) noexcept;
int SafeLogs = 0;

void MoveOutOfSafeArea(std::uint8_t* game) noexcept {
	std::vector<SafeMove> moves;
	AcquireSRWLockExclusive(&SafeLock);
	for (auto it = SafeQueue.begin(); it != SafeQueue.end();)
		if (it->game == game) moves.push_back(*it), it = SafeQueue.erase(it);
		else ++it;
	ReleaseSRWLockExclusive(&SafeLock);
	if (moves.empty()) return;
	GameMods* g = ModsOf(game);
	if (!g || !g->safeLevel) return;
	for (const SafeMove& m : moves) {
		if (At<FindUnitFn>(0x48FE80)(game, 1, m.id) != m.unit) continue;
		void* room = At<UnitRoomFn>(0x34B440)(m.unit);
		if (!room || At<RoomLevelFn>(0x2EFC10)(room) != g->safeLevel) continue;
		Coord at {};
		At<GetCoordsFn>(0x34A040)(m.unit, &at);
		// The entry area (the portal) or the exit area (the chests).
		int cx = g->safeX, cy = g->safeY;
		if (g->exitX && std::abs(at.x - g->exitX) <= SafeRadius && std::abs(at.y - g->exitY) <= SafeRadius) cx = g->exitX, cy = g->exitY;
		const int dx = at.x - cx, dy = at.y - cy;
		if (std::abs(dx) > SafeRadius || std::abs(dy) > SafeRadius) continue;
		// Out along the line from the portal through the monster (straight out on x if it stands on the portal).
		const double length = std::sqrt(static_cast<double>(dx * dx + dy * dy));
		// Each monster its own direction (a little turned by its id) so the moved ones don't end up in one heap.
		const double base = length > 0.5 ? std::atan2(static_cast<double>(dy), static_cast<double>(dx)) : 0.0;
		const double angle = base + ((static_cast<int>(m.id % 7) - 3) * 0.35);
		const double ux = std::cos(angle), uy = std::sin(angle);
		bool moved = false;
		for (int extra = 4 + static_cast<int>(m.id % 5) * 3; extra <= 40 && !moved; extra += 6) {
			Coord spot { cx + static_cast<int>(ux * (SafeRadius * 1.42 + extra)), cy + static_cast<int>(uy * (SafeRadius * 1.42 + extra)) };
			void* nearRoom = At<RoomAtFn>(0x38DFB0)(room, spot.x, spot.y);
			if (!nearRoom) continue;
			void* free = nullptr;
			At<FindFreeSpotFn>(0x517F90)(game, nearRoom, &spot, 3, 0x400, &free, 4, 100);
			if (!free || (std::abs(spot.x - g->safeX) <= SafeRadius && std::abs(spot.y - g->safeY) <= SafeRadius) ||
			    (g->exitX && std::abs(spot.x - g->exitX) <= SafeRadius && std::abs(spot.y - g->exitY) <= SafeRadius)) continue;
			At<MoveUnitFn>(0x491CA0)(game, m.unit, free, spot.x, spot.y, 0, 0);
			At<MoveDoneFn>(0x34F490)(m.unit, 1);
			moved = true;
			if (SafeLogs < 15) ++SafeLogs, Log(false, "zones: monster %u moved from %d,%d to %d,%d (out of the %s area)", m.id, at.x, at.y, spot.x, spot.y, cx == g->safeX && cy == g->safeY ? "entry" : "exit");
		}
		if (!moved && SafeLogs < 15) ++SafeLogs, Log(false, "zones: monster %u at %d,%d could not be moved out of the entry or exit area", m.id, at.x, at.y);
	}
}

// A zone copied from a one-stairs dungeon (Spider Cave, Crypt, Ancient Tunnels...) has no exit stairs: its farthest room from the
// entry gets a red portal to level 2 once a player is in the zone. Rooms: level +0x10, next +0x48, flags +0x50, Room1 +0x58,
// x, y, w, h +0x60 (tiles), level +0x90.
int ExitLogs = 0;
// ---- Loot in Roran's zones ----
// The game's monster drop (D2R+0x447B80 (game, monster, ignoreNoDrop, modeChange) = D2MOO MONSTERMODE_DropTreasure: picks the
// monster's TC (normal, champion, unique, quest) and rolls it once; reached from the death (D2R+0x447B24, ignoreNoDrop 0) or Find
// Item (D2R+0x446E80, 1)). In a zone a death rolls it again: once for any monster, twice for elites, four times for a herald
// (MonsterData +0x1A word bit 0x200, set by the herald maker). Then 1% for a flawless gem or a rune (half each; the rune at the
// game's own odds within Hell's "Runes 17"), dropped as the quests drop a given item: the monster's drop code (unit +0x118,
// D2R+0x34F390) set, D2R+0x43FBF0 (game, monster, quality 2 normal, &item level, 0, -1, 0), the code put back.
constexpr std::uint64_t DropTreasureRva = 0x447B80, DropByCodeRva = 0x43FBF0;
constexpr std::array<std::uint8_t, 15> DropTreasureBytes { 0x48, 0x8B, 0xC4, 0x44, 0x89, 0x40, 0x18, 0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56 };
using DropTreasureFn = std::uint64_t (*)(void* game, void* unit, int ignoreNoDrop, void* modeChange) noexcept;
using DropByCodeFn   = std::uint64_t (*)(void* game, void* unit, int quality, int* itemLevel, void* a5, int a6, int a7) noexcept;
DropTreasureFn DropTreasureOrig {};
constexpr int  ExtraDropsNormal = 1, ExtraDropsElite = 2, ExtraDropsHerald = 4, BonusDropPerMille = 10;
constexpr const char* FlawlessGems[] { "gzv", "glw", "glg", "glr", "glb", "skl", "gly" };
// Hell "Runes 17" odds per rune r01-r33 (parts per million, from the TC chain without NoDrop).
constexpr int RuneOdds[33] { 23057, 15371, 57642, 38428, 80699, 53799, 115284, 76856, 115284, 76856, 89083, 59389, 53450, 35633, 29694, 19796, 15672,
                             10448, 8054,  5369,  4083,  2722,  2777,   1851,  1958,   1305,  1375,  917,   1017,  678,   757,   505,   193 };
std::atomic<int> LootLogs { 0 };

std::uint64_t LootRandom() noexcept {
	thread_local std::uint64_t state = GetTickCount64() ^ reinterpret_cast<std::uintptr_t>(&state);
	return Mix(state);
}

bool InZoneLevel(void* unit) noexcept {
	void*     room = unit ? At<UnitRoomFn>(0x34B440)(unit) : nullptr;
	const int id   = room ? At<RoomLevelFn>(0x2EFC10)(room) : 0, base = ZoneBase.load(std::memory_order_relaxed);
	return base > 0 && id >= base && id < base + ZoneSlots;
}

void DropBonus(void* game, void* unit) noexcept {
	char code[5] {};
	if (LootRandom() % 2) std::snprintf(code, sizeof(code), "%s", FlawlessGems[LootRandom() % std::size(FlawlessGems)]);
	else {
		int total = 0;
		for (const int w : RuneOdds) total += w;
		int pick = static_cast<int>(LootRandom() % static_cast<std::uint64_t>(total)), rune = 0;
		while (rune < 32 && pick >= RuneOdds[rune]) pick -= RuneOdds[rune++];
		std::snprintf(code, sizeof(code), "r%02d", rune + 1);
	}
	const std::uint32_t value = static_cast<std::uint32_t>(static_cast<std::uint8_t>(code[0])) | static_cast<std::uint32_t>(static_cast<std::uint8_t>(code[1])) << 8 |
	                            static_cast<std::uint32_t>(static_cast<std::uint8_t>(code[2])) << 16 | 0x20u << 24;
	const std::uint32_t before = Field<std::uint32_t>(unit, 0x118);
	At<void (*)(void*, std::uint32_t) noexcept>(0x34F390)(unit, value);
	int itemLevel = 0;
	At<DropByCodeFn>(DropByCodeRva)(game, unit, 2, &itemLevel, nullptr, -1, 0);
	At<void (*)(void*, std::uint32_t) noexcept>(0x34F390)(unit, before);
	if (LootLogs.fetch_add(1) < 60) Log(false, "loot: bonus %s from monster %u (class %u)", code, Field<std::uint32_t>(unit, 8), Field<std::uint32_t>(unit, 4));
}

// The extra rolls drop no potions: the TC drop's item maker (D2R+0x444680 (game, monster, item id, ...), called at D2R+0x4410C7
// from the TC roll D2R+0x4404F0 = D2MOO D2GAME_DropTC; a null item is a skipped pick) returns nothing for a potion while they roll.
constexpr std::uint64_t TcItemCall = 0x4410C7, TcItemRva = 0x444680;
using TcItemFn = void* (*)(void* game, void* monster, int item, std::uint64_t a4, std::uint64_t a5, std::uint64_t a6) noexcept;
using ItemIdFn = int (*)(std::uint8_t mode, std::uint32_t code) noexcept; // D2R+0x313EF0
thread_local bool ExtraRolling = false;
constexpr const char* PotionCodes[] { "hp1", "hp2", "hp3", "hp4", "hp5", "mp1", "mp2", "mp3", "mp4", "mp5", "rvs", "rvl", "yps", "vps", "wms" };
std::atomic<int> PotionSkips { 0 };
// In the zones every roll also skips the chipped, flawed and plain gems and the potions below the best ones (0.0.104).
constexpr const char* ZoneBannedCodes[] { "gcv", "gcw", "gcg", "gcr", "gcb", "skc", "gcy", "gfv", "gfw", "gfg", "gfr", "gfb", "skf", "gfy",
                                          "gsv", "gsw", "gsg", "gsr", "gsb", "sku", "gsy", "hp1", "hp2", "hp3", "hp4", "mp1", "mp2", "mp3", "mp4", "rvs",
                                          "gpl", "gps", "gpm", "opl", "ops", "opm" }; // + throwing potions (0.0.106)
// Gold in the zones: 1 pile in GoldEvery, GoldEvery times bigger (the TC drop scales the pile after the maker, D2R+0x4410D8).
constexpr int GoldEvery = 5, StatGold = 14;
bool ItemIs(std::uint8_t mode, int item, const char* code) noexcept {
	const std::uint32_t value = static_cast<std::uint8_t>(code[0]) | static_cast<std::uint8_t>(code[1]) << 8 | static_cast<std::uint8_t>(code[2]) << 16 | 0x20u << 24;
	return At<ItemIdFn>(0x313EF0)(mode, value) == item;
}
void* HookTcItem(void* game, void* monster, int item, std::uint64_t a4, std::uint64_t a5, std::uint64_t a6) noexcept {
	if (game && (ExtraRolling || (monster && (Field<std::uint32_t>(monster, 0) == 1 || Field<std::uint32_t>(monster, 0) == 2) && InZoneLevel(monster)))) {
		const std::uint8_t mode = Field<std::uint8_t>(game, 0x106);
		if (ExtraRolling)
			for (const char* code : PotionCodes)
				if (ItemIs(mode, item, code)) {
					if (PotionSkips.fetch_add(1, std::memory_order_relaxed) < 10) Log(false, "loot: extra roll potion %s skipped", code);
					return nullptr;
				}
		for (const char* code : ZoneBannedCodes)
			if (ItemIs(mode, item, code)) {
				if (PotionSkips.fetch_add(1, std::memory_order_relaxed) < 20) Log(false, "loot: zone drop %s skipped", code);
				return nullptr;
			}
		// Inferior items (the TC roll's quality 1, D2MOO ITEMQUAL_INFERIOR: the maker's 4th argument, its drop's +0x40).
		if (static_cast<std::uint32_t>(a4) == 1) return nullptr;
		if (ItemIs(mode, item, "gld")) {
			if (LootRandom() % GoldEvery) return nullptr;
			void* pile = At<TcItemFn>(TcItemRva)(game, monster, item, a4, a5, a6);
			if (pile) SetStat(pile, StatGold, GetStat(pile, StatGold) * GoldEvery);
			return pile;
		}
	}
	return At<TcItemFn>(TcItemRva)(game, monster, item, a4, a5, a6);
}

// The rotation warnings in chat ("The tremors show signs of slowing." ...): the client (D2R+0x93A00) gets the warning list from
// the terror zone config (D2R+0x35BF00 (out): +0 entries, +8 count, +0x18 set; called at D2R+0x93A37) and posts the one for the
// time left. In a Hell game with TZ Plus nothing rotates: the list comes back empty.
constexpr std::uint64_t WarningsCall = 0x93A37, WarningsRva = 0x35BF00;
using WarningsFn = void* (*)(void* out) noexcept;
void* HookWarnings(void* out) noexcept {
	void* result = At<WarningsFn>(WarningsRva)(out);
	bool  hell   = false;
	AcquireSRWLockShared(&Lock);
	hell = InGame.load() && Last && Last->difficulty == 2 && Config.enabled.load(std::memory_order_relaxed) && Config.hell;
	ReleaseSRWLockShared(&Lock);
	if (hell && out && Field<std::uint8_t>(out, 0x18)) SetField<std::uint64_t>(out, 8, 0);
	return result;
}

// 0.0.118: the chat message listing the terrorized levels (D2R+0x13AEDA0, "CreateAndSendDesecratedLevelsMessage", reached from
// the loader's core) when a Hell game with TZ Plus loads: everything is terrorized there, the list says nothing.
constexpr std::uint64_t LevelsMessageRva = 0x13AEDA0;
constexpr std::array<std::uint8_t, 15> LevelsMessageBytes { 0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x57, 0x48, 0x8D, 0xAC, 0x24, 0x80, 0xED, 0xFF, 0xFF };
using LevelsMessageFn = void (*)(void*, void*, void*, void*) noexcept;
LevelsMessageFn LevelsMessageOrig {};
void HookLevelsMessage(void* a, void* b, void* c, void* d) noexcept {
	bool hell = false;
	AcquireSRWLockShared(&Lock);
	hell = Last && Last->difficulty == 2 && Config.enabled.load(std::memory_order_relaxed) && Config.hell;
	ReleaseSRWLockShared(&Lock);
	if (hell) {
		static int logs = 0;
		if (logs < 5) ++logs, Log(false, "Hell: the terrorized levels chat message skipped");
		return;
	}
	LevelsMessageOrig(a, b, c, d);
}

std::uint64_t HookDropTreasure(void* game, void* unit, int ignoreNoDrop, void* modeChange) noexcept {
	const std::uint64_t result = DropTreasureOrig(game, unit, ignoreNoDrop, modeChange);
	if (ignoreNoDrop || !game || !unit || Field<std::uint32_t>(unit, 0) != 1 || !InZoneLevel(unit)) return result;
	const auto* data   = Field<std::uint8_t*>(unit, 0x10);
	const bool  herald = data && (Field<std::uint16_t>(data, 0x1A) & 0x200);
	const int   extra  = herald ? ExtraDropsHerald : At<IsSpecialFn>(0x38E0E0)(unit, true) ? ExtraDropsElite : ExtraDropsNormal;
	ExtraRolling = true;
	for (int i = 0; i < extra; ++i) DropTreasureOrig(game, unit, ignoreNoDrop, modeChange);
	ExtraRolling = false;
	if (herald && LootLogs.fetch_add(1) < 60) Log(false, "loot: herald %u dropped %d more times", Field<std::uint32_t>(unit, 8), extra);
	if (static_cast<int>(LootRandom() % 1000) < BonusDropPerMille) DropBonus(game, unit);
	return result;
}

// The dungeon's herald: the game's herald maker (D2R+0x498810 (game, x, y, monster class, room), as its "heraldspawn" command
// does) at the dungeon's far stairs (the stairs room farthest from the first player in it), one of the zone's monster types.
// The maker needs the level's region to be terrorized (D2R+0x489B70) and a herald tier (game +0x1A5C4, 1 here when none).
using HeraldMakerFn = bool (*)(void* game, int x, int y, std::int16_t monster, void* room) noexcept;
constexpr std::uint64_t HeraldMakerRva = 0x498810, CreateMissileRva = 0x5371A0;
using SpotMissileFn = void* (*)(void* game, void* params) noexcept;

constexpr int HeraldSpawnerMissile = 737, HeraldDelay = 100; // frames (25 a second): after the arrival's orb (frame 95), before its end (125)
void ZoneHerald(std::uint8_t* game) noexcept;
void ZoneHeraldArrive(std::uint8_t* game) noexcept;

// A zone's exit area (its own small level, east of the outdoor area): 3 golden chests (Objects 397, sparkly chest) in its middle.
// Set up once, the first frame a player is in one of the zone's levels.
using SpawnUnitFn = void* (*)(int type, int cls, int x, int y, void* game, void* room, std::uint64_t flag, int mode, int a9, void* a10) noexcept;
constexpr int GoldenChest = 397, ExitChests = 3;
void ZoneExitArea(std::uint8_t* game) noexcept {
	GameMods* g = ModsOf(game);
	if (!g || !g->zoneId || g->exitDone) return;
	auto* client = Field<std::uint8_t*>(game, GameClients);
	for (int guard = 0; client && guard < 64; ++guard, client = Field<std::uint8_t*>(client, ClientNext)) {
		void* player = Field<std::uint32_t>(client, 4) == 4 ? At<ClientPlayerFn>(0x484C90)(client, 0) : nullptr;
		void* room   = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
		const int at = room ? At<RoomLevelFn>(0x2EFC10)(room) : 0;
		if (at < g->zoneId || at >= g->zoneId + ZoneParts) continue;
		g->exitDone = true;
		auto* room2 = Field<std::uint8_t*>(room, 0x18);
		auto* here  = room2 ? Field<std::uint8_t*>(room2, 0x90) : nullptr;
		void* drlg  = here ? Field<void*>(here, 0x1C8) : nullptr;
		const auto mode = Field<std::uint8_t>(game, GameMode);
		auto* level = drlg ? static_cast<std::uint8_t*>(At<GetLevelFn>(0x3267C0)(mode, drlg, g->zoneId + KindExit)) : nullptr;
		if (!level) return Log(true, "zones: the exit area (level %d) could not be found", g->zoneId + KindExit);
		if (!Field<void*>(level, 0x10)) At<BuildLevelFn>(0x3271C0)(mode, level); // not built yet: build it (as the game does, D2R+0x3DA6C3)
		// Its middle room.
		const long long cx = Field<std::int32_t>(level, 0x24) + Field<std::int32_t>(level, 0x2C) / 2, cy = Field<std::int32_t>(level, 0x28) + Field<std::int32_t>(level, 0x30) / 2;
		std::uint8_t*   mid = nullptr;
		long long       best = -1;
		int             rooms = 0;
		for (auto* r = Field<std::uint8_t*>(level, 0x10); r && rooms < 4096; r = Field<std::uint8_t*>(r, 0x48), ++rooms) {
			const long long dx = Field<std::int32_t>(r, 0x60) + Field<std::int32_t>(r, 0x68) / 2 - cx, dy = Field<std::int32_t>(r, 0x64) + Field<std::int32_t>(r, 0x6C) / 2 - cy;
			if (best < 0 || dx * dx + dy * dy < best) best = dx * dx + dy * dy, mid = r;
		}
		if (!mid) return Log(true, "zones: the exit area (level %d) has no rooms", g->zoneId + KindExit);
		g->exitX = static_cast<int>(cx) * 5, g->exitY = static_cast<int>(cy) * 5;
		if (!Field<void*>(mid, 0x58)) At<ActivateRoomFn>(0x3289A0)(mode, mid);
		void* exitRoom = Field<void*>(mid, 0x58);
		if (!exitRoom) return Log(true, "zones: the exit area's middle room (level %d) could not be loaded", g->zoneId + KindExit);
		int made = 0;
		for (int i = 0; i < ExitChests; ++i) {
			int fx = 0, fy = 0;
			DirStep(DirOf(g->zoneId), fx, fy);
			// a row across the area, toward its back (the zone's way), facing the passage
			Coord spot { g->exitX + 12 * fx - (i - 1) * 8 * fy, g->exitY + 12 * fy + (i - 1) * 8 * fx };
			void* free = nullptr;
			At<FindFreeSpotFn>(0x517F90)(game, exitRoom, &spot, 2, 0x400, &free, 4, 100);
			OwnObject   = true;
			void* chest = free ? At<SpawnUnitFn>(0x490410)(2, GoldenChest, spot.x, spot.y, game, free, 1, 0, 0, nullptr) : nullptr;
			OwnObject   = false;
			if (chest) ++made;
			Log(false, "zones: exit area (level %d): golden chest %d at %d,%d %s (unit id %u)", g->zoneId + KindExit, i + 1, spot.x, spot.y,
			    chest ? "made" : free ? "refused" : "(no free spot)", chest ? Field<std::uint32_t>(chest, 8) : 0);
		}
		Log(false, "zones: exit area (level %d, %d rooms) at %d,%d: %d of %d chests", g->zoneId + KindExit, rooms, g->exitX, g->exitY, made, ExitChests);
		return;
	}
}


constexpr int HeraldReach = 40; // subtiles from the end's stairs room centre: a player this close makes the herald

// 0.0.118: the herald's chat message ("a herald has appeared", packet 0x5A type 0x19 + the level, which the maker sends through
// D2R+0x3E2B448 (game, packet) at D2R+0x498C44) goes out when its arrival starts, not when it comes out of it; and the arrival
// gets its lightning (Missiles 739 heraldbolt, the bolts the spawner's own client function did not show) a few times on the way.
constexpr std::uint64_t HeraldMessageCall = 0x498C44, BroadcastRva = 0x3E2B448;
constexpr int           HeraldBoltMissile = 739;
using BroadcastFn = void (*)(void* game, void* packet) noexcept;
bool HeraldMessageOff = false; // game thread: the maker's own message is skipped (ours went out at the arrival)
void HookHeraldMessage(void* game, void* packet) noexcept {
	if (HeraldMessageOff) return;
	At<BroadcastFn>(BroadcastRva)(game, packet);
}
void SendHeraldMessage(std::uint8_t* game, int level) noexcept {
	alignas(8) std::uint8_t packet[0x24] {};
	packet[0] = 0x5A, packet[1] = 0x19;
	std::memcpy(packet + 3, &level, 4);
	At<BroadcastFn>(BroadcastRva)(game, packet);
}
void* AnyPlayer(std::uint8_t* game) noexcept {
	for (auto* c = Field<std::uint8_t*>(game, GameClients); c; c = Field<std::uint8_t*>(c, ClientNext))
		if (Field<std::uint32_t>(c, 4) == 4)
			if (void* p = At<ClientPlayerFn>(0x484C90)(c, 0)) return p;
	return nullptr;
}
void* SpotMissile(std::uint8_t* game, void* owner, int missile, int x, int y) noexcept {
	if (!owner) return nullptr;
	alignas(8) std::uint8_t params[0x100] {};
	SetField<std::uint32_t>(params, 0, 1), SetField<void*>(params, 8, owner), SetField<std::int32_t>(params, 0x20, missile);
	SetField<std::int32_t>(params, 0x24, x), SetField<std::int32_t>(params, 0x28, y);
	return At<SpotMissileFn>(CreateMissileRva)(game, params);
}
// While an arrival runs (wait counts down from HeraldDelay): a bolt every 20 frames, a little around the spot.
void HeraldBolts(std::uint8_t* game, int wait, int x, int y) noexcept {
	if (wait <= 0 || wait % 20 != 5) return;
	const std::uint64_t r = LootRandom();
	void* bolt = SpotMissile(game, AnyPlayer(game), HeraldBoltMissile, x + static_cast<int>(r % 7) - 3, y + static_cast<int>((r >> 8) % 7) - 3);
	static int logs = 0;
	if (logs < 10) ++logs, Log(!bolt, "zones: herald arrival bolt at %d,%d %s", x, y, bolt ? "made" : "refused");
}

// A herald of one of the level's own monster types (its monster region, game +0x1D0[level]: +0x10 count, +0x14 entries of 0x34,
// word monster first), else of the zone's.
void MakeZoneHerald(std::uint8_t* game, GameMods* g, int level, const Coord& spot, void* room, const char* where) noexcept {
	std::vector<int> classes;
	if (auto** regions = Field<std::uint8_t**>(game, 0x1D0); regions && regions[level])
		for (int i = 0; i < regions[level][0x10] && i < 13; ++i)
			if (const auto m = Field<std::int16_t>(regions[level], 0x14 + i * 0x34); m > 0) classes.push_back(m);
	if (classes.empty()) {
		AcquireSRWLockShared(&g->modLock);
		for (const auto& [cls, made] : g->zoneClasses)
			if (made > 0) classes.push_back(cls);
		ReleaseSRWLockShared(&g->modLock);
	}
	if (classes.empty()) return Log(true, "zones: herald %s: no monster type for it", where);
	const auto monster = static_cast<std::int16_t>(classes[LootRandom() % classes.size()]);
	auto&      tier    = *reinterpret_cast<std::int32_t*>(game + 0x1A5C4);
	const int  before  = tier;
	if (tier < 1) tier = 1;
	HeraldMessageOff = true;
	const bool made = At<HeraldMakerFn>(HeraldMakerRva)(game, spot.x, spot.y, monster, room);
	HeraldMessageOff = false;
	if (before < 1) tier = before;
	Log(!made, "zones: herald (monster %d) %s (level %d), %d,%d: %s", monster, where, level, spot.x, spot.y, made ? "made" : "refused by the game (level not terrorized?)");
}
void ZoneHerald(std::uint8_t* game) noexcept {
	GameMods* g = ModsOf(game);
	if (!g || !g->zoneId || g->heraldDone || g->heraldWait > 0) return;
	auto* client = Field<std::uint8_t*>(game, GameClients);
	for (int guard = 0; client && guard < 64; ++guard, client = Field<std::uint8_t*>(client, ClientNext)) {
		void* player = Field<std::uint32_t>(client, 4) == 4 ? At<ClientPlayerFn>(0x484C90)(client, 0) : nullptr;
		void* room   = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
		if (!room || At<RoomLevelFn>(0x2EFC10)(room) != g->zoneId + KindDungeon) continue;
		Coord at {};
		At<GetCoordsFn>(0x34A040)(player, &at);
		if (!g->heraldRoom) {
			// The dungeon's end: its stairs room farthest from where the first player came in.
			auto* room2 = Field<std::uint8_t*>(room, 0x18);
			auto* level = room2 ? Field<std::uint8_t*>(room2, 0x90) : nullptr;
			if (!level) return g->heraldDone = true, Log(true, "zones: herald: the dungeon level was not found");
			long long best  = -1;
			int       rooms = 0, stairs = 0;
			for (auto* r = Field<std::uint8_t*>(level, 0x10); r && stairs < 4096; r = Field<std::uint8_t*>(r, 0x48))
				if (Field<std::uint32_t>(r, 0x50) & 0xFF0) ++stairs;
			// No down stairs (River of Flame: its way on is an open passage, gone here): the farthest room of all.
			const bool anyRoom = stairs < 2;
			for (auto* r = Field<std::uint8_t*>(level, 0x10); r && rooms < 4096; r = Field<std::uint8_t*>(r, 0x48), ++rooms) {
				if (!anyRoom && !(Field<std::uint32_t>(r, 0x50) & 0xFF0)) continue; // stairs rooms only
				const int       cx = (Field<std::int32_t>(r, 0x60) + Field<std::int32_t>(r, 0x68) / 2) * 5, cy = (Field<std::int32_t>(r, 0x64) + Field<std::int32_t>(r, 0x6C) / 2) * 5;
				const long long dx = cx - at.x, dy = cy - at.y;
				if (dx * dx + dy * dy > best) best = dx * dx + dy * dy, g->heraldRoom = r, g->heraldX = cx, g->heraldY = cy;
			}
			if (!g->heraldRoom) return g->heraldDone = true, Log(true, "zones: herald: the dungeon (level %d) has no stairs room", g->zoneId + KindDungeon);
			Log(false, "zones: herald: waits at the dungeon's end, %d,%d (%d rooms)", g->heraldX, g->heraldY, rooms);
		}
		const long long dx = g->heraldX - at.x, dy = g->heraldY - at.y;
		if (dx * dx + dy * dy > static_cast<long long>(HeraldReach) * HeraldReach) continue;
		// Its arrival first, as the game's heralds come: the herald spawner missile (Missiles 737: mist, lightning bolts, then an
		// orb at its 95th frame), made like the game makes any missile (D2R+0x5371A0 (game, params) = D2MOO
		// MISSILES_CreateMissileFromParams; params +0 flags (1: at +0x24 x, +0x28 y), +8 owner, +0x20 missile). The herald comes
		// out at HeraldDelay frames and the missile is removed before its end (its end, D2RCore's hit function 49, would make a
		// herald of its own).
		g->heraldWait = HeraldDelay;
		alignas(8) std::uint8_t params[0x100] {};
		SetField<std::uint32_t>(params, 0, 1), SetField<void*>(params, 8, player), SetField<std::int32_t>(params, 0x20, HeraldSpawnerMissile);
		SetField<std::int32_t>(params, 0x24, g->heraldX), SetField<std::int32_t>(params, 0x28, g->heraldY);
		if (!Field<void*>(g->heraldRoom, 0x58)) At<ActivateRoomFn>(0x3289A0)(Field<std::uint8_t>(game, GameMode), g->heraldRoom);
		void* missile = At<SpotMissileFn>(CreateMissileRva)(game, params);
		g->heraldMissile = missile ? Field<std::uint32_t>(missile, 8) : 0;
		SendHeraldMessage(game, g->zoneId + KindDungeon);
		Log(!missile, "zones: herald: arriving at %d,%d%s", g->heraldX, g->heraldY, missile ? "" : " (no arrival missile)");
		return;
	}
}

// The herald comes out of its arrival (ZoneHerald started it), once a frame.
void ZoneHeraldArrive(std::uint8_t* game) noexcept {
	GameMods* g = ModsOf(game);
	if (!g || !g->zoneId || g->heraldDone || g->heraldWait <= 0) return;
	HeraldBolts(game, g->heraldWait, g->heraldX, g->heraldY);
	if (--g->heraldWait > 0) return;
	g->heraldDone = true;
	if (g->heraldMissile) {
		if (void* missile = At<FindUnitFn>(0x48FE80)(game, 3, g->heraldMissile)) {
			if (void* room = At<UnitRoomFn>(0x34B440)(missile)) At<RoomUnitGoneFn>(0x2EF4D0)(room, 3, g->heraldMissile);
			At<RemoveUnitFn>(0x48FAA0)(game, missile);
		}
		g->heraldMissile = 0;
	}
	auto*      stairs = static_cast<std::uint8_t*>(g->heraldRoom);
	const auto mode   = Field<std::uint8_t>(game, GameMode);
	if (!stairs) return;
	if (!Field<void*>(stairs, 0x58)) At<ActivateRoomFn>(0x3289A0)(mode, stairs);
	void* stairsRoom = Field<void*>(stairs, 0x58);
	if (!stairsRoom) return Log(true, "zones: herald: its room could not be loaded");
	Coord spot { g->heraldX, g->heraldY };
	void* free = nullptr;
	At<FindFreeSpotFn>(0x517F90)(game, stairsRoom, &spot, 2, 0x400, &free, 4, 100); // as for the chests
	if (!free) return Log(true, "zones: herald: no free spot near %d,%d", spot.x, spot.y);
	MakeZoneHerald(game, g, g->zoneId + KindDungeon, spot, free, "at the dungeon's end");
}

// A superior zone's second herald, at the outdoor area's passage to the exit area: the same arrival when a player comes near.
void PassageHerald(std::uint8_t* game) noexcept {
	GameMods* g = ModsOf(game);
	if (!g || !g->zoneId || !g->superior || g->passDone) return;
	auto* client = Field<std::uint8_t*>(game, GameClients);
	for (int guard = 0; client && guard < 64; ++guard, client = Field<std::uint8_t*>(client, ClientNext)) {
		void* player = Field<std::uint32_t>(client, 4) == 4 ? At<ClientPlayerFn>(0x484C90)(client, 0) : nullptr;
		void* room   = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
		if (!room || At<RoomLevelFn>(0x2EFC10)(room) != g->zoneId) continue;
		Coord at {};
		At<GetCoordsFn>(0x34A040)(player, &at);
		if (g->passWait <= 0) {
			const long long dx = g->passX - at.x, dy = g->passY - at.y;
			if (dx * dx + dy * dy > static_cast<long long>(HeraldReach) * HeraldReach) continue;
			g->passWait = HeraldDelay;
			alignas(8) std::uint8_t params[0x100] {};
			SetField<std::uint32_t>(params, 0, 1), SetField<void*>(params, 8, player), SetField<std::int32_t>(params, 0x20, HeraldSpawnerMissile);
			SetField<std::int32_t>(params, 0x24, g->passX), SetField<std::int32_t>(params, 0x28, g->passY);
			void* missile = At<SpotMissileFn>(CreateMissileRva)(game, params);
			g->passMissile = missile ? Field<std::uint32_t>(missile, 8) : 0;
			SendHeraldMessage(game, g->zoneId);
			Log(!missile, "zones: passage herald: arriving at %d,%d%s", g->passX, g->passY, missile ? "" : " (no arrival missile)");
			return;
		}
		HeraldBolts(game, g->passWait, g->passX, g->passY);
		if (--g->passWait > 0) return;
		g->passDone = true;
		if (g->passMissile) {
			if (void* missile = At<FindUnitFn>(0x48FE80)(game, 3, g->passMissile)) {
				if (void* mroom = At<UnitRoomFn>(0x34B440)(missile)) At<RoomUnitGoneFn>(0x2EF4D0)(mroom, 3, g->passMissile);
				At<RemoveUnitFn>(0x48FAA0)(game, missile);
			}
			g->passMissile = 0;
		}
		void* spotRoom = At<void* (*)(void*, int, int) noexcept>(0x38DFB0)(room, g->passX, g->passY);
		if (!spotRoom) return Log(true, "zones: passage herald: its room is not loaded");
		Coord spot { g->passX, g->passY };
		void* free = nullptr;
		At<FindFreeSpotFn>(0x517F90)(game, spotRoom, &spot, 2, 0x400, &free, 4, 100);
		if (!free) return Log(true, "zones: passage herald: no free spot near %d,%d", spot.x, spot.y);
		return MakeZoneHerald(game, g, g->zoneId, spot, free, "at the passage to the chests");
	}
}

void OpenExitPortal(std::uint8_t* game) noexcept {
	GameMods* g = ModsOf(game);
	if (!g || !g->zoneId || !g->single || g->exitPortal) return;
	const int slot = g->zoneId - ZoneBase.load();
	if (slot < 0 || slot >= ZoneSlots) return;
	auto* client = Field<std::uint8_t*>(game, GameClients);
	for (int guard = 0; client && guard < 64; ++guard, client = Field<std::uint8_t*>(client, ClientNext)) {
		void* player = Field<std::uint32_t>(client, 4) == 4 ? At<ClientPlayerFn>(0x484C90)(client, 0) : nullptr;
		void* room   = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
		if (!room || At<RoomLevelFn>(0x2EFC10)(room) != g->zoneId) continue;
		auto* room2 = Field<std::uint8_t*>(room, 0x18);
		auto* level = room2 ? Field<std::uint8_t*>(room2, 0x90) : nullptr;
		if (!level) return;
		const std::uint32_t entryBit = ZoneEntryBit[slot].load();
		// From the entry stairs room, else from the zone portal's spot.
		long long fromX = g->safeX / 5, fromY = g->safeY / 5;
		int       guardRooms = 0;
		for (auto* r = Field<std::uint8_t*>(level, 0x10); r && guardRooms < 4096; r = Field<std::uint8_t*>(r, 0x48), ++guardRooms)
			if (entryBit && (Field<std::uint32_t>(r, 0x50) & entryBit)) {
				fromX = Field<std::int32_t>(r, 0x60) + Field<std::int32_t>(r, 0x68) / 2, fromY = Field<std::int32_t>(r, 0x64) + Field<std::int32_t>(r, 0x6C) / 2;
				break;
			}
		std::uint8_t* farRoom = nullptr;
		long long     best = -1;
		guardRooms         = 0;
		for (auto* r = Field<std::uint8_t*>(level, 0x10); r && guardRooms < 4096; r = Field<std::uint8_t*>(r, 0x48), ++guardRooms) {
			const long long dx = Field<std::int32_t>(r, 0x60) + Field<std::int32_t>(r, 0x68) / 2 - fromX, dy = Field<std::int32_t>(r, 0x64) + Field<std::int32_t>(r, 0x6C) / 2 - fromY;
			if (dx * dx + dy * dy > best) best = dx * dx + dy * dy, farRoom = r;
		}
		if (!farRoom) {
			if (ExitLogs < 5) ++ExitLogs, Log(true, "zones: level %d has no rooms for its exit portal", g->zoneId);
			g->exitPortal = reinterpret_cast<void*>(1);
			return;
		}
		if (!Field<void*>(farRoom, 0x58)) At<ActivateRoomFn>(0x3289A0)(Field<std::uint8_t>(game, GameMode), farRoom);
		void* exitRoom = Field<void*>(farRoom, 0x58);
		if (!exitRoom) {
			if (ExitLogs < 5) ++ExitLogs, Log(true, "zones: the farthest room of level %d could not be loaded", g->zoneId);
			g->exitPortal = reinterpret_cast<void*>(1);
			return;
		}
		Coord spot { (Field<std::int32_t>(farRoom, 0x60) + Field<std::int32_t>(farRoom, 0x68) / 2) * 5, (Field<std::int32_t>(farRoom, 0x64) + Field<std::int32_t>(farRoom, 0x6C) / 2) * 5 };
		void* freeRoom = nullptr;
		At<FindFreeSpotFn>(0x517F90)(game, exitRoom, &spot, 3, 0x400, &freeRoom, 4, 100);
		void*     portal  = nullptr;
		const int created = freeRoom ? At<CreatePortalFn>(0x432CE0)(game, player, freeRoom, spot.x, spot.y, g->level2Id, &portal, 60, 0, 1) : 0;
		if (created && portal) {
			g->exitPortal = portal, g->exitPortalId = Field<std::uint32_t>(portal, 8);
			AcquireSRWLockExclusive(&PortalLock);
			ZonePortals[PortalCursor++ % 64] = { g->exitPortalId, g->level2Id };
			ReleaseSRWLockExclusive(&PortalLock);
			Log(false, "zones: level %d has one stairs room: exit portal at %d,%d (%lld tiles from the entry), leads to level 2 (level %d)", g->zoneId, spot.x,
			    spot.y, static_cast<long long>(std::sqrt(static_cast<double>(best))), g->level2Id);
		} else {
			if (ExitLogs < 5) ++ExitLogs, Log(true, "zones: the game refused the exit portal of level %d at %d,%d%s", g->zoneId, spot.x, spot.y, freeRoom ? "" : " (no free spot)");
			g->exitPortal = reinterpret_cast<void*>(1); // don't retry every frame
		}
		return;
	}
}

// Warps (D2R+0x488180 (game, unit, level, reason)): a zone's entry stairs lead to Harrogath; sent as a waypoint arrival
// (reason 0xD: the game puts you at Harrogath's waypoint) since Harrogath has no stairs back to the zone.
constexpr std::uint64_t LevelWarpRva = 0x488180;
constexpr std::array<std::uint8_t, 15> LevelWarpBytes { 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x68, 0x18, 0x56, 0x57, 0x41, 0x54 };
using LevelWarpFn = std::uint64_t (*)(void* game, void* unit, int level, int reason) noexcept;
LevelWarpFn           WarpOrig {};
std::atomic<int> WarpLogs { 0 };

std::uint64_t HookWarp(void* game, void* unit, int level, int reason) noexcept {
	const int base = ZoneBase.load(std::memory_order_relaxed);
	if (base > 0 && unit) {
		void*     room = At<UnitRoomFn>(0x34B440)(unit);
		const int from = room ? At<RoomLevelFn>(0x2EFC10)(room) : 0;
		// The entry stairs: toward a zone's stand-in level (the level after a zone, which has a template).
		const bool toTown = level >= base && level < base + ZoneSlots && ZoneStandIn[level - base].load();
		if (toTown || (from >= base && from < base + ZoneSlots) || Field<std::uint32_t>(unit, 0) == 0) {
			// A dungeon's down stairs: back to the zone's outdoor area, next to the dungeon's entrance (the 4th argument is the level
			// to arrive next to); other stand-ins: Harrogath's waypoint.
			const bool back = toTown && (level - base) % ZoneParts == KindStandIn;
			const int  main = level - KindStandIn;
			if (WarpLogs.fetch_add(1) < 40)
				Log(false, "warp: unit type %u from level %d to level %d (reason 0x%X)%s", Field<std::uint32_t>(unit, 0), from, level, reason,
				    back ? ", the dungeon's down stairs: back to the outdoor area" : toTown ? ", the entry stairs: sent to Harrogath's waypoint" : "");
			if (back) level = main, reason = main + KindDungeon;
			else if (toTown) level = Harrogath, reason = 0xD;
		}
	}
	return WarpOrig(game, unit, level, reason);
}

// Zone layouts: the level's random seed (D2R+0x326939: call 0x367110 (&level->seed, act seed + level id)) made random for our
// zones, so single player gets a new layout every time (the act seed is the character's map seed).
using SeedFn = std::uint64_t (*)(void* seed, std::uint32_t value) noexcept;
constexpr std::uint64_t LevelSeedCallRva = 0x326939, SeedInitRva = 0x367110;
std::atomic<std::uint64_t> SeedState { 0 };

std::uint64_t HookLevelSeed(void* seed, std::uint32_t value) noexcept {
	const int base = ZoneBase.load(std::memory_order_relaxed);
	const int id   = seed ? Field<std::int32_t>(static_cast<std::uint8_t*>(seed) - 0x1E4, 0x1F8) : 0;
	if (base > 0 && id >= base && id < base + ZoneSlots) {
		std::uint32_t random = ZoneSeed[id - base].load();
		if (!random) {
			std::uint64_t state = SeedState.fetch_add(0x9E3779B97F4A7C15ull) ^ GetTickCount64() ^ (static_cast<std::uint64_t>(id) << 32);
			random = static_cast<std::uint32_t>(Mix(state)) | 1;
			ZoneSeed[id - base] = random;
		}
		Log(false, "zones: level %d layout seed %u (the map seed would give %u)", id, random, value);
		value = random;
	}
	return At<SeedFn>(SeedInitRva)(seed, value);
}

// Maze stair rooms (D2R+0x3E69E0 (mode, level)): the game places the exit stairs room only for the level ids it knows
// (a switch on the level id per level type). Our zone is built under its template's id, then gets its own back.
constexpr std::uint64_t MazeBuildRva = 0x3E69E0;
constexpr std::array<std::uint8_t, 16> MazeBuildBytes { 0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x48, 0x8B, 0xEC, 0x48, 0x83, 0xEC, 0x28 };
using MazeBuildFn = std::uint64_t (*)(std::uint8_t mode, void* level) noexcept;
MazeBuildFn      MazeBuildOrig {};

constexpr std::uint64_t OutdoorBuildCall = 0x32720E, OutdoorBuildRva = 0x3E2B5CE;
std::uint64_t OutdoorBuild(std::uint8_t mode, void* level) noexcept { return At<MazeBuildFn>(OutdoorBuildRva)(mode, level); }
std::atomic<int> OutdoorTrace { 0 };

// Border piece placement (D2R+0x3F4F53 calls slot D2R+0x3E2B5EC (mode, ctx, preset, file), which jumps into the loader's
// secondary-border pass). On a small level the pass counts a negative area for a piece and stops the game ("the
// secondary-border area is negative"); same formula here: such a piece is skipped (not placed) instead.
constexpr std::uint64_t BorderPlaceCall = 0x3F4F53, BorderPlaceRva = 0x3E2B5EC;
using BorderPlaceFn = std::uint8_t (*)(std::uint8_t mode, void* ctx, void* preset, void* file) noexcept;
std::atomic<int> BorderLogs { 0 };
bool IsZoneId(int id) noexcept { const int b = ZoneBase.load(std::memory_order_relaxed); return b > 0 && id >= b && id < b + ZoneSlots; }
std::uint8_t HookBorderPlace(std::uint8_t mode, void* ctx, void* preset, void* file) noexcept {
	void* level = ctx ? Field<void*>(ctx, 0) : nullptr;
	void* grid  = ctx ? Field<void*>(ctx, 8) : nullptr;
	if (level && grid && preset && file) {
		const std::int64_t count = Field<std::int32_t>(preset, 0x4C), fw = Field<std::int32_t>(file, 8), fh = Field<std::int32_t>(file, 0xC);
		const std::int64_t gw = Field<std::int32_t>(grid, 8), gh = Field<std::int32_t>(grid, 0xC);
		const int          side = Field<std::int32_t>(ctx, 0x28);
		std::int64_t       adj  = 1;
		if (side == 1) {
			const auto* outdoor = Field<std::uint8_t*>(level, 0x18);
			adj = outdoor && (outdoor[0] & 0xC) ? -1 : 1;
		}
		const std::int64_t across = gw - fw * count + adj, down = gh - fh * count;
		const bool skip = count > 0 && fw > 0 && fh > 0 && across < 0 && down < -1;
		if (skip || (IsZoneId(Field<std::int32_t>(level, 0x1F8)) && BorderLogs.load(std::memory_order_relaxed) < 40)) {
			if (BorderLogs.fetch_add(1, std::memory_order_relaxed) < 40)
				Log(false, "zones: border piece level %d side %d grid %lldx%lld piece %lldx%lld x%lld -> %lld,%lld%s", Field<std::int32_t>(level, 0x1F8), side,
				    static_cast<long long>(gw), static_cast<long long>(gh), static_cast<long long>(fw), static_cast<long long>(fh), static_cast<long long>(count),
				    static_cast<long long>(across), static_cast<long long>(down), skip ? " (does not fit, skipped)" : "");
		}
		if (skip) return 0;
	}
	return At<BorderPlaceFn>(BorderPlaceRva)(mode, ctx, preset, file);
}

// Preset room files (D2R+0x3DE0E0 (mode, room2) loads the room's DS1 through 0x3DCF10 (mode, &cache, name) at 0x3DE138; the
// name is the preset row's File[index] (row +0x40, 60 bytes each), index at [room2+0x40]+8 -> +4). An empty or missing name gives
// an invalid file handle (Preset.cpp:395) and a crash reading it (0.0.63/0.0.64 at D2R+0x3E15xx on the 16x16 areas). Logged in
// zone levels; an empty name falls back to the row's first file.
constexpr std::uint64_t Ds1LoadCall = 0x3DE138, Ds1LoadRva = 0x3DCF10;
using Ds1LoadFn = std::uint64_t (*)(std::uint8_t mode, void* cache, const char* name, void* room2) noexcept;
std::atomic<int> Ds1Logs { 0 };
std::uint64_t HookDs1Load(std::uint8_t mode, void* cache, const char* name, void* room2) noexcept {
	void* level = room2 ? Field<void*>(room2, 0x90) : nullptr;
	const int id = level ? Field<std::int32_t>(level, 0x1F8) : -1;
	if (IsZoneId(id) && room2) {
		void*                data  = Field<void*>(room2, 0x40) ? Field<void*>(Field<void*>(room2, 0x40), 8) : nullptr;
		const std::uint8_t*  row   = data ? Field<const std::uint8_t*>(data, 8) : nullptr;
		const int            index = data ? Field<std::int32_t>(data, 4) : -1;
		// A real file name ends in .ds1; past the row's last file the column holds "0" (0.0.65: Wild Border 7, 1 file, asked for file 3).
		const std::size_t    len   = name ? std::strlen(name) : 0;
		const bool           empty = len < 4 || _stricmp(name + len - 4, ".ds1") != 0;
		if (Ds1Logs.fetch_add(1, std::memory_order_relaxed) < 200 || empty)
			Log(empty, "zones: level %d room at %d,%d (%dx%d): preset %d file %d '%s'%s", id, Field<std::int32_t>(room2, 0x60), Field<std::int32_t>(room2, 0x64),
			    Field<std::int32_t>(room2, 0x68), Field<std::int32_t>(room2, 0x6C), row ? Field<std::int32_t>(row, 0) : -1, index, name ? name : "(null)",
			    empty ? (row && row[0x40] ? ", not a file: the first file is used" : ", not a file") : "");
		if (empty && row && row[0x40]) name = reinterpret_cast<const char*>(row + 0x40), SetField<std::int32_t>(data, 4, 0);
	}
	return At<Ds1LoadFn>(Ds1LoadRva)(mode, cache, name, room2);
}

// Act 1 fill pieces (D2R+0x3FB1A0 (mode, level), the act 1 builder's last step, a tail jump at 0x3FAD8A): trees, ruins, camps,
// cottages... in the free blocks. None in the entry and exit areas (plain ground).
constexpr std::uint64_t FillJump = 0x3FAD8A, FillRva = 0x3FB1A0;
using FillFn = std::uint64_t (*)(std::uint8_t mode, void* level) noexcept;
std::uint64_t HookFill(std::uint8_t mode, void* level) noexcept {
	if (BuildingKind == KindEntry || BuildingKind == KindExit) {
		Log(false, "zones: no fill pieces in level %d (small area)", level ? Field<std::int32_t>(level, 0x1F8) : -1);
		return 0;
	}
	return At<FillFn>(FillRva)(mode, level);
}

// Objects (D2R+0x490410 SpawnUnit, type 2): none in the entry and exit areas (barrels, caches, chests from the tiles) except
// portals and our golden chests.
constexpr std::uint64_t SpawnUnitRva = 0x490410;
constexpr std::array<std::uint8_t, 19> SpawnUnitBytes { 0x40, 0x55, 0x53, 0x57, 0x48, 0x8D, 0xAC, 0x24, 0x70, 0xFC, 0xFF, 0xFF, 0x48, 0x81, 0xEC, 0x90, 0x04, 0x00, 0x00 };
using SpawnUnitHookFn = void* (*)(int type, int cls, int x, int y, void* game, void* room, std::uint64_t flag, std::uint64_t mode, std::uint64_t a9, void* a10) noexcept;
SpawnUnitHookFn  SpawnUnitOrig {};
std::atomic<int> ObjectBlocked { 0 };
void* HookSpawnUnit(int type, int cls, int x, int y, void* game, void* room, std::uint64_t flag, std::uint64_t mode, std::uint64_t a9, void* a10) noexcept {
	if (type == 2 && room && !OwnObject && cls != 59 && cls != 60 && ZoneBase.load(std::memory_order_relaxed) > 0) {
		const int level = At<RoomLevelFn>(0x2EFC10)(room), base = ZoneBase.load(std::memory_order_relaxed);
		// No waypoint in a zone (City of the Damned, River of Flame, Frozen Tundra and Glacial Trail have one: objects with
		// OperateFn 23 in Objects.txt).
		constexpr int Waypoints[] { 119, 145, 156, 157, 237, 238, 288, 323, 324, 398, 402, 429, 494, 496, 511, 539 };
		if (level >= base && level < base + ZoneSlots && std::find(std::begin(Waypoints), std::end(Waypoints), cls) != std::end(Waypoints)) {
			if (ObjectBlocked.fetch_add(1, std::memory_order_relaxed) < 20) Log(false, "zones: no waypoint %d in level %d", cls, level);
			return nullptr;
		}
		if (level >= base && level < base + ZoneSlots && ((level - base) % ZoneParts == KindEntry || (level - base) % ZoneParts == KindExit)) {
			if (ObjectBlocked.fetch_add(1, std::memory_order_relaxed) < 20) Log(false, "zones: no object %d in level %d (small area)", cls, level);
			return nullptr;
		}
	}
	return SpawnUnitOrig(type, cls, x, y, game, room, flag, mode, a9, a10);
}

// Where each of a zone's levels goes (tiles). The dungeon and the stand-in: their own slot's place. The outdoor area: its slot's
// place, the template's size; the entry area to its west and the exit area to its east, touching it (the game links levels
// whose boxes touch, D2R+0x326A10), SmallArea square, centred on its height.
void ZoneBox(std::uint8_t mode, int id, int& x, int& y, int& w, int& h) noexcept {
	const int base = ZoneBase.load(std::memory_order_relaxed), slot = id - base, kind = slot % ZoneParts, first = slot - kind;
	w = h = 0;
	if (kind == KindDungeon || kind == KindStandIn) {
		x = 3300 + (slot % 10) * 220, y = 3200 + (slot / 10) * 230;
		return;
	}
	const int mx = 3300 + (first % 10) * 220, my = 3200 + (first / 10) * 230;
	const int  dir = DirOf(id);
	const bool across = dir >= 2; // north-south: the outdoor area stands up
	const int  mw = across ? MainHeight : MainWidth, mh = across ? MainWidth : MainHeight; // half of Cold Plains (80x80)
	// The entry and exit areas: SmallArea squares centred on the outdoor area's short sides (8-tile cells).
	const int sx = mx + ((mw - SmallArea) / 2 & ~7), sy = my + ((mh - SmallArea) / 2 & ~7);
	const int west = mx - SmallArea, east = mx + mw, north = my - SmallArea, south = my + mh;
	w = h = SmallArea;
	if (kind == KindEntry || kind == KindExit) {
		// where the zone starts (the entry) and ends (the exit)
		const bool start = kind == KindEntry;
		if (dir == 0) x = start ? west : east, y = sy;
		else if (dir == 1) x = start ? east : west, y = sy;
		else if (dir == 2) {
			x = sx, y = start ? north : south;
			// Upper Kurast's bottom opening (D2R+0x3FCD20): the second cell from the right edge (or the left one); the exit area's
			// own top opening is its middle cell.
			if (!start && ZoneTemplate[first].load(std::memory_order_relaxed) == Kurast)
				x = mx + (KurastLow.load(std::memory_order_relaxed) ? (mw / 8 - 2) - 1 : 0) * 8; // its middle cell under main cell w-2 or 1
		}
		else x = sx, y = start ? south : north;
	} else x = mx, y = my, w = mw, h = mh;
}
int DirOf(int id) noexcept {
	const int base = ZoneBase.load(std::memory_order_relaxed), slot = (id - base) / ZoneParts;
	return slot >= 0 && slot < ZoneSlots / ZoneParts ? ZoneDir[slot].load(std::memory_order_relaxed) & 3 : 0;
}

using LinkLevelsFn = void (*)(std::uint8_t mode, void* drlg, int first, int last) noexcept; // D2R+0x3F1B40

void LinkNeighbours(std::uint8_t mode, void* level, int id) noexcept {
	auto* outdoor = Field<std::uint8_t*>(level, 0x18);
	void* drlg    = Field<void*>(level, 0x1C8);
	if (!outdoor || !drlg) return;
	if (Field<void*>(outdoor, 0x338)) return; // linked already (an earlier build of this level)
	const int base = ZoneBase.load(std::memory_order_relaxed), kind = (id - base) % ZoneParts, first = id - kind;
	int       others[2] { 0, 0 };
	if (kind == KindMain) others[0] = first + KindEntry, others[1] = first + KindExit;
	else others[0] = first;
	for (const int other : others) {
		if (!other) continue;
		void* n = At<GetLevelFn>(0x3267C0)(mode, drlg, other);
		if (!n) continue;
		int x = 0, y = 0, w = 0, h = 0;
		ZoneBox(mode, other, x, y, w, h);
		SetField<std::int32_t>(n, 0x24, x), SetField<std::int32_t>(n, 0x28, y);
		if (w > 0) SetField<std::int32_t>(n, 0x2C, w), SetField<std::int32_t>(n, 0x30, h);
	}
	At<LinkLevelsFn>(0x3F1B40)(mode, drlg, id, id);
	std::string text;
	int         count = 0;
	for (auto* o = Field<std::uint8_t*>(outdoor, 0x338); o && count < 16; o = Field<std::uint8_t*>(o, 0x20), ++count) {
		const auto* other = Field<std::uint8_t*>(o, 0);
		text += (text.empty() ? "" : ", ") + std::string("level ") + std::to_string(other ? Field<std::int32_t>(other, 0x1F8) : 0) + " side " +
		        std::to_string(Field<std::int32_t>(o, 8));
	}
	Log(false, "zones: level %d (mode %d) passages: %d [%s]", id, mode, count, text.c_str());
}

// Every build of one of our levels (the server's and the client's, and the client's again when you come back) starts from the
// zone's seed, so they all make the same map; each level gets its own place on the act's map (else their automaps overlap).
// While a zone is built under its template's id, the template's links (LevelDefs Vis) are ours, so its stairs lead to our levels.
// The tiles of an act 1 outdoor area's plain cells (D2R+0x3EE7D7: mov r12d, 0x44103 = the level type's tile files 1 Floor,
// 2 Trees, 9 Objects, 15 Stones, 19 puddle, D2MOO DRLGOUTDOORS_GenerateLevel): the entry and exit areas get the floor alone (1),
// no trees or rocks; the game's value is put back right after their build.
constexpr std::uint64_t WildTilesRva = 0x3EE7D9;
constexpr std::uint32_t WildTilesGame = 0x44103, WildTilesFloor = 0x1;
void SetWildTiles(std::uint32_t mask) noexcept {
	auto* at = reinterpret_cast<std::uint8_t*>(Base + WildTilesRva);
	const std::uint32_t now = Field<std::uint32_t>(at, 0);
	if (now != WildTilesGame && now != WildTilesFloor) return void(Log(true, "zones: the outdoor tile mask is not as expected (0x%X): entry/exit keep their trees", now));
	if (now == mask) return;
	DWORD old = 0;
	if (!VirtualProtect(at, 4, PAGE_EXECUTE_READWRITE, &old)) return;
	std::memcpy(at, &mask, 4);
	VirtualProtect(at, 4, old, &old);
	FlushInstructionCache(GetCurrentProcess(), at, 4);
}

std::uint64_t BuildZoneLevel(std::uint8_t mode, void* level, MazeBuildFn build, const char* what) noexcept {
	const int base = ZoneBase.load(std::memory_order_relaxed);
	const int id   = level ? Field<std::int32_t>(level, 0x1F8) : 0;
	if (base <= 0 || id < base || id >= base + ZoneSlots) return build(mode, level);
	const int slot = id - base, tmpl = ZoneTemplate[slot].load();
	if (const std::uint32_t seed = ZoneSeed[slot].load()) At<SeedFn>(SeedInitRva)(static_cast<std::uint8_t*>(level) + 0x1E4, seed);
	if (void* drlg = Field<void*>(level, 0x1C8)) KurastLow = Field<std::int32_t>(drlg, 0x864) != 0;
	// Tiles, past act 5's own levels (y up to ~3060); subtiles (x5) must stay under 32768: x 3300-5480, y 3200-3890.
	{
		int x = 0, y = 0, w = 0, h = 0;
		ZoneBox(mode, id, x, y, w, h);
		SetField<std::int32_t>(level, 0x24, x), SetField<std::int32_t>(level, 0x28, y);
		if (w > 0) SetField<std::int32_t>(level, 0x2C, w), SetField<std::int32_t>(level, 0x30, h); // outdoor levels: not sized by the game
	}
	if (!tmpl) {
		const std::uint64_t result = build(mode, level);
		Log(false, "zones: level %d built (%s) at %d,%d", id, what, Field<std::int32_t>(level, 0x24), Field<std::int32_t>(level, 0x28));
		return result;
	}
	std::uint8_t* defs = mode <= 3 ? Banks[mode].defs : nullptr;
	std::int32_t  saved[16] {};
	if (defs) {
		std::memcpy(saved, defs + tmpl * DefRow + DefVis, sizeof(saved)); // Vis[8] then Warp[8]
		std::memcpy(defs + tmpl * DefRow + DefVis, defs + id * DefRow + DefVis, sizeof(saved));
	}
	const bool outdoor = build == &OutdoorBuild; // linked under our own id (its Vis), built under the template's
	// The game's passages to the neighbouring areas: its list of them (outdoor data +0x338, made by D2R+0x3F1B40 from the level's
	// Vis with Warp -1 when the act is laid out, which never happens for ours), made here with the neighbours placed next to us.
	if (outdoor) LinkNeighbours(mode, level, id);
	BuildingKind = slot % ZoneParts;
	SetField<std::int32_t>(level, 0x1F8, tmpl);
	if (outdoor) {
		Log(false, "zones: level %d (outdoor, as level %d, mode %d) building at %d,%d, box %dx%d, type %d, outdoor data %p", id, tmpl, mode,
		    Field<std::int32_t>(level, 0x24), Field<std::int32_t>(level, 0x28), Field<std::int32_t>(level, 0x2C), Field<std::int32_t>(level, 0x30),
		    Field<std::int32_t>(level, 0), Field<void*>(level, 0x18));
		OutdoorTrace.fetch_add(1);
	}
	const bool bare = outdoor && (BuildingKind == KindEntry || BuildingKind == KindExit);
	// The area's tile substitutions (LevelDefs SubType +0x38, LvlSub.txt type 6 for act 1: Stone, Trees, Puddles, Swamp, Wild
	// Objects, D2MOO DRLGTILESUB_PickSubThemes) put rock and tree clusters on the plain ground: none in the entry and exit areas.
	std::int32_t* subType = bare && defs ? reinterpret_cast<std::int32_t*>(defs + tmpl * DefRow + DefSubType) : nullptr;
	const std::int32_t savedSub = subType ? *subType : -1;
	if (subType) *subType = -1;
	if (bare) SetWildTiles(WildTilesFloor);
	const std::uint64_t result = build(mode, level);
	if (bare) SetWildTiles(WildTilesGame);
	if (subType) *subType = savedSub;
	if (outdoor) OutdoorTrace.fetch_sub(1);
	BuildingKind = -1;
	SetField<std::int32_t>(level, 0x1F8, id);
	if (defs) std::memcpy(defs + tmpl * DefRow + DefVis, saved, sizeof(saved));
	int rooms = 0, stairs = 0;
	for (auto* r = Field<std::uint8_t*>(level, 0x10); r && rooms < 4096; r = Field<std::uint8_t*>(r, 0x48), ++rooms)
		if (Field<std::uint32_t>(r, 0x50) & 0xFF0) ++stairs;
	Log(false, "zones: level %d built (%s) as level %d at %d,%d, box %dx%d, %d rooms, %d with stairs", id, what, tmpl, Field<std::int32_t>(level, 0x24),
	    Field<std::int32_t>(level, 0x28), Field<std::int32_t>(level, 0x2C), Field<std::int32_t>(level, 0x30), rooms, stairs);
	return result;
}

// A linear dungeon: the game grows a maze (D2R+0x3E96D0) by adding a room next to a random room, in a random direction
// (call D2R+0x3E97C9 -> 0x3E77A0 (room, direction 0 W / 1 N / 2 E / 3 S, merge), null when the spot is taken or outside the
// level); rooms that touch are joined. For our dungeons every room goes after the newest one (level +0x10, the list head), in
// the game's random direction: one winding corridor, no side branches. When the newest room is boxed in (8 refusals in a row),
// the game's own random room is used once (a short branch). (0.0.98 went east/south only from a first room moved to the
// box's corner: the cave pieces opened onto nothing.)
constexpr std::uint64_t MazeAddCall = 0x3E97C9, MazeAddRva = 0x3E77A0, MazePickRva = 0x3EB960;
using MazeAddFn = void* (*)(void* room, int direction, int merge) noexcept;
// 0.0.113 (fully linear, no dead end but the stairs one): every caller of the add (the basic maze and the special rooms,
// MazeAddSites) grows from the newest room, without merging (merge 0: the new room joins only the one it grew from, no
// loops), and the room it grew from gets its tiles picked again.
constexpr std::uint64_t MazeAddSites[] { 0x3E753D, 0x3E7578, 0x3E7B23, 0x3E7B61, 0x3E7BAD, 0x3E7BEB, 0x3E7C25, 0x3E7C63, 0x3E7C9D, 0x3E7CF2, 0x3E7D2C,
	                                     0x3E7D62, 0x3E7DAB, 0x3E7DE9, 0x3E7E23, 0x3E7E59, 0x3E7E96, 0x3EA14B, 0x3EB577, 0x3EB5B8, 0x3EB8D9, 0x3EBD28 };
thread_local int LinearRefused = 0, LinearBranches = 0, LinearSiteLogs = 0;
thread_local bool SpecialAnyRoom = false; // a stairs room that fits at neither end of the corridor: anywhere (a short branch)
constexpr std::uint64_t SpecialAddSite = 0x3EB8D9; // ScanReplaceSpecial (D2R+0x3EB850) adds a stairs/special room next to a room
bool MazeFixed(void* room) noexcept {
	auto* maze = room ? Field<std::uint8_t*>(room, 0x40) : nullptr;
	return maze && (Field<std::uint32_t>(maze, 0x10) & 2);
}
void* HookMazeAdd(void* room, int direction, int merge) noexcept {
	auto* level = room ? Field<std::uint8_t*>(room, 0x90) : nullptr;
	if (BuildingKind == KindDungeon && level) {
		const auto site = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - Base - 5;
		merge = 0; // the new room joins only the one it grew from: no loops
		auto*      tip      = Field<std::uint8_t*>(level, 0x10); // the newest room (the list head)
		const bool tipFixed = MazeFixed(tip);
		void*      result   = nullptr;
		bool       branch   = false;
		if (Field<std::int32_t>(level, 8) == 1) LinearRefused = 0, LinearBranches = 0, LinearSiteLogs = 0; // the first room only: a new build
		if (site == SpecialAddSite) {
			// 0.0.115: the stairs rooms go only at the two ends of the corridor: the newest room (the list head, tried first)
			// or the first room (the list's last); every other room says no, so the game's scan moves on to the next one.
			const bool end = room == tip || !Field<void*>(room, 0x48);
			if (end || SpecialAnyRoom) result = At<MazeAddFn>(MazeAddRva)(room, direction, 0), branch = !end;
		} else if (tip && !tipFixed && LinearRefused < 8) {
			if ((result = At<MazeAddFn>(MazeAddRva)(tip, direction, 0))) {
				At<void (*)(void*, int) noexcept>(MazePickRva)(tip, 1);
				if (room != tip) At<void (*)(void*, int) noexcept>(MazePickRva)(room, 1);
				LinearRefused = 0;
			} else ++LinearRefused;
		} else {
			LinearRefused = 0;
			result = At<MazeAddFn>(MazeAddRva)(room, direction, merge), branch = result != nullptr;
		}
		if (LinearSiteLogs < 400 && (result || site != MazeAddCall))
			++LinearSiteLogs, Log(false, "dungeon trace: D2R+0x%llX rooms %d dir %d caller room %d,%d tip %d,%d%s -> %s%s", static_cast<unsigned long long>(site),
			                      Field<std::int32_t>(level, 8), direction, Field<std::int32_t>(room, 0x60), Field<std::int32_t>(room, 0x64),
			                      tip ? Field<std::int32_t>(tip, 0x60) : -1, tip ? Field<std::int32_t>(tip, 0x64) : -1, tipFixed ? " (fixed)" : "",
			                      result ? "added" : "refused", branch ? " (branch)" : "");
		return result;
	}
	return At<MazeAddFn>(MazeAddRva)(room, direction, merge);
}

// The act 1 cave's special rooms (D2R+0x3E69E0, cave case, D2MOO DRLGMAZE_GenerateLevel): ScanReplaceSpecial (level, {want,
// preset, file, direction} entry of a group of 4, &rand) for the previous stairs (call D2R+0x3E6AC3), the next stairs
// (0x3E6AED) and, for Cave Level 1 (our dungeons are built as it), Coldcrow's room (0x3E6B14). Ours: no Coldcrow room, and each
// stairs room tries the 4 entries of its group (each has its own direction) at the corridor's ends before going anywhere.
constexpr std::uint64_t ScanSpecialRva = 0x3EB850, ScanPrevCall = 0x3E6AC3, ScanNextCall = 0x3E6AED, ScanColdcrowCall = 0x3E6B14;
using ScanSpecialFn = void (*)(void* level, const std::uint8_t* entry, int* rand) noexcept;
// The River of Flame's own rooms (D2R+0x3EC820 (mode, level), called at D2R+0x3E75DD, D2MOO DRLGMAZE_PlaceAct4Lava): the
// stairs room up to the City (Lava Warp N, preset 852), the bridge to the Chaos Sanctuary and the Hellforge (ScanReplaceSpecial
// with a Forge W/E entry, table D2R+0x1D0FAE0, 16 bytes each), then the rooms moved next to the sanctuary. The game skips all of it
// in act 5 (drlg +0x870 == 4), where our zones are: ours makes the stairs room at the corridor's start (south of its first
// room, like the game) and the Hellforge at its end, no bridge, no sanctuary, and keeps the level where the zone put it.
constexpr std::uint64_t LavaCall = 0x3E75DD, LavaRva = 0x3EC820, ForgeIdsRva = 0x1D0FAE0;
constexpr int           LavaWarpPreset = 0x354, ForgeW = 0x355, ForgeE = 0x356;
using LavaFn = void (*)(std::uint8_t mode, void* level) noexcept;
void HookLava(std::uint8_t mode, void* level) noexcept {
	if (BuildingKind != KindDungeon || !level) return At<LavaFn>(LavaRva)(mode, level);
	auto* first = Field<std::uint8_t*>(level, 0x10);
	for (int guard = 0; first && Field<std::uint8_t*>(first, 0x48) && guard < 4096; ++guard) first = Field<std::uint8_t*>(first, 0x48); // the oldest
	std::uint8_t* warp = nullptr;
	for (auto* from : { first, Field<std::uint8_t*>(level, 0x10) }) {
		if (!from || warp) continue;
		for (int dir : { 3, 0, 2, 1 })
			if ((warp = static_cast<std::uint8_t*>(At<MazeAddFn>(MazeAddRva)(from, dir, 0)))) {
				At<void (*)(void*, int) noexcept>(MazePickRva)(from, 1);
				break;
			}
	}
	if (auto* maze = warp ? Field<std::uint8_t*>(warp, 0x40) : nullptr) {
		SetField<std::uint64_t>(maze, 0x10, Field<std::uint64_t>(maze, 0x10) | 2);
		SetField<std::int32_t>(maze, 0, LavaWarpPreset), SetField<std::int32_t>(maze, 4, -1);
	}
	std::uint32_t pick = 0;
	if (void* seed = static_cast<std::uint8_t*>(level) + 0x1E4) pick = Field<std::uint32_t>(seed, 0) & 1;
	At<ScanSpecialFn>(ScanSpecialRva)(level, reinterpret_cast<const std::uint8_t*>(Base + ForgeIdsRva + pick * 16), nullptr);
	int forge = 0, rooms = 0;
	for (auto* r = Field<std::uint8_t*>(level, 0x10); r && rooms < 4096; r = Field<std::uint8_t*>(r, 0x48), ++rooms)
		if (auto* maze = Field<std::uint8_t*>(r, 0x40); maze && (Field<std::int32_t>(maze, 0) == ForgeW || Field<std::int32_t>(maze, 0) == ForgeE)) ++forge;
	Log(!warp || !forge, "zones: River of Flame: stairs room %s, Hellforge %s (%d rooms)", warp ? "made" : "NOT made", forge ? "made" : "NOT made", rooms);
	At<void (*)(void*) noexcept>(0x327880)(level); // the rooms' coordinates, as the game does for every other maze
}

// The tomb's up stairs room (D2R+0x3EA0E0 (level), called at D2R+0x3E6DCE, D2MOO DRLGMAZE_PlaceAct2TombPrev): three rooms
// around the first one, which becomes a three-way stairs room. Not in our tombs: they are entered by their down stairs room
// (placed by the tomb's specials, D2R+0x3EB610, at an end of the corridor).
constexpr std::uint64_t TombPrevCall = 0x3E6DCE, TombPrevRva = 0x3EA0E0;
void HookTombPrev(void* level) noexcept {
	if (BuildingKind == KindDungeon && level) return Log(false, "zones: tomb: no three-way up stairs room, the zone comes in by the down stairs");
	At<void (*)(void*) noexcept>(TombPrevRva)(level);
}

// The tomb's specials (D2R+0x3EB610 (level), called at D2R+0x3E6DDE): its down stairs room from the 4 entries at D2R+0x1D0F3B0
// ({want, preset 448-451, -1, direction}). Ours get a second one, at the corridor's other end: both lead to the outdoor area.
constexpr std::uint64_t TombStuffCall = 0x3E6DDE, TombStuffRva = 0x3EB610, TombNextIdsRva = 0x1D0F3B0;
int TombNextRooms(void* level) noexcept {
	int n = 0, guard = 0;
	for (auto* r = Field<std::uint8_t*>(level, 0x10); r && guard < 4096; r = Field<std::uint8_t*>(r, 0x48), ++guard)
		if (auto* maze = Field<std::uint8_t*>(r, 0x40); maze && Field<std::int32_t>(maze, 0) >= 448 && Field<std::int32_t>(maze, 0) <= 451) ++n;
	return n;
}
void HookTombStuff(void* level) noexcept {
	At<void (*)(void*) noexcept>(TombStuffRva)(level);
	if (BuildingKind != KindDungeon || !level) return;
	const int before = TombNextRooms(level);
	for (int i = 0; i < 4 && TombNextRooms(level) == before; ++i) {
		int rand = i;
		At<ScanSpecialFn>(ScanSpecialRva)(level, reinterpret_cast<const std::uint8_t*>(Base + TombNextIdsRva + i * 16), &rand);
	}
	Log(TombNextRooms(level) < 2, "zones: tomb: %d stairs rooms (one at each end)", TombNextRooms(level));
}

int FixedRooms(void* level) noexcept {
	int n = 0, guard = 0;
	for (auto* r = Field<std::uint8_t*>(level, 0x10); r && guard < 4096; r = Field<std::uint8_t*>(r, 0x48), ++guard) n += MazeFixed(r);
	return n;
}
void ScanSpecial(void* level, const std::uint8_t* entry, int* rand) noexcept { At<ScanSpecialFn>(ScanSpecialRva)(level, entry, rand); }
template <std::uint64_t Site>
void HookScanSpecial(void* level, const std::uint8_t* entry, int* rand) noexcept {
	if (BuildingKind != KindDungeon || !level || !entry || !rand) return ScanSpecial(level, entry, rand);
	const int pick = *rand & 3, next = (pick + 1) & 3;
	if constexpr (Site == ScanColdcrowCall) {
		*rand = next; // what the game's scan does with it
		return Log(false, "dungeon: Coldcrow's room left out");
	}
	const std::uint8_t* group  = entry - pick * 16;
	const int           before = FixedRooms(level);
	bool                placed = false;
	for (int pass = 0; pass < 2 && !placed; ++pass) {
		SpecialAnyRoom = pass == 1;
		for (int i = 0; i < 4 && !placed; ++i) {
			int scratch = 0;
			ScanSpecial(level, group + ((pick + i) & 3) * 16, &scratch);
			placed = FixedRooms(level) > before;
		}
	}
	SpecialAnyRoom = false;
	*rand = next;
	Log(!placed, "dungeon: %s stairs room %s", Site == ScanPrevCall ? "previous" : "next", placed ? "placed" : "could not be placed");
}

// Which table bank (mode) each drlg (client's, server's) builds with: recycling frees a level with its drlg's mode.
std::atomic<void*> DrlgSeen[4] {};
std::atomic<int>   DrlgSeenMode[4] {};
void RememberDrlgMode(std::uint8_t mode, void* level) noexcept {
	void* drlg = level ? Field<void*>(level, 0x1C8) : nullptr;
	if (!drlg) return;
	for (int i = 0; i < 4; ++i)
		if (DrlgSeen[i].load() == drlg) return DrlgSeenMode[i].store(mode);
	static std::atomic<int> next { 0 };
	const int i = next.fetch_add(1) & 3;
	DrlgSeenMode[i] = mode, DrlgSeen[i] = drlg;
}
int DrlgModeOf(void* drlg) noexcept {
	for (int i = 0; i < 4; ++i)
		if (drlg && DrlgSeen[i].load() == drlg) return DrlgSeenMode[i].load();
	return -1;
}

std::uint64_t HookMazeBuild(std::uint8_t mode, void* level) noexcept { return RememberDrlgMode(mode, level), BuildZoneLevel(mode, level, MazeBuildOrig, "maze"); }

// Outdoor areas (D2R+0x32720E: call 0x3E2B5CE (mode, level), a slot the loader's core fills): our outdoor copies the same way.
std::uint64_t HookOutdoorBuild(std::uint8_t mode, void* level) noexcept { return RememberDrlgMode(mode, level), BuildZoneLevel(mode, level, &OutdoorBuild, "outdoor"); }

// The act 2-5 outdoor builders (the generic outdoor build calls one per act, D2R+0x3EE4A3..0x3EE4CD; act 1's is traced below).
// The entry and exit areas of acts 2 and 4: the act's base steps alone (D2R+0x3EFA20 the level's edges, 0x3EFAF0 the passages
// to the neighbours) and its border pieces on all four sides (D2R+0x3EE010 (mode, level, side, preset)): no dungeon entrance,
// no landmark. Their outdoor areas: the act's own build, plus the border on side 0 (the act leaves it open toward its town).
// Act 3 (Upper Kurast, D2R+0x3FCD20 walls with fixed openings) and act 5 (cliffs all around, D2R+0x3FF0E0 passages): the act's
// own build for every part.
struct ActBuild {
	std::uint64_t site, target;
	std::int32_t  border; // the act's border preset, 0 = the act's own build for every part
	int           act;
};
constexpr ActBuild ActBuilds[] { { 0x3EE4CD, 0x3FBD10, 0x16C, 2 }, { 0x3EE4BF, 0x3FCBE0, 0, 3 }, { 0x3EE4B1, 0x3FDC00, 0x31F, 4 }, { 0x3EE4A3, 0x3FE2E0, 0, 5 } };
using BorderSideFn = std::uint64_t (*)(std::uint8_t mode, void* level, int side, int preset) noexcept;
template <int N>
std::uint64_t HookActBuild(std::uint8_t mode, void* level) noexcept {
	const ActBuild& a = ActBuilds[N];
	if (BuildingKind < 0) return At<MazeBuildFn>(a.target)(mode, level);
	const bool small = BuildingKind == KindEntry || BuildingKind == KindExit;
	Log(false, "zones: act %d outdoor build of a zone %s (as level %d, mode %d, drlg +0x864 %d) start", a.act, small ? "entry/exit area" : "outdoor area",
	    Field<std::int32_t>(level, 0x1F8), mode, KurastLow.load() ? 1 : 0);
	std::uint64_t result = 0;
	if (a.border && small) {
		At<MazeBuildFn>(0x3EFA20)(mode, level);
		result = At<MazeBuildFn>(0x3EFAF0)(mode, level);
		for (int side = 0; side < 4; ++side) At<BorderSideFn>(0x3EE010)(mode, level, side, a.border);
	} else {
		result = At<MazeBuildFn>(a.target)(mode, level);
		if (a.border) At<BorderSideFn>(0x3EE010)(mode, level, 0, a.border);
	}
	Log(false, "zones: act %d outdoor build done", a.act);
	return result;
}
template <int... N>
void InstallActBuilds(std::integer_sequence<int, N...>) noexcept {
	const void* hooks[] { reinterpret_cast<const void*>(&HookActBuild<N>)... };
	for (int i = 0; i < static_cast<int>(sizeof...(N)); ++i)
		if (!PatchCall(ActBuilds[i].site, ActBuilds[i].target, hooks[i]))
			Log(true, "zones: act %d zones can't be built, could not patch D2R+0x%llX", ActBuilds[i].act, static_cast<unsigned long long>(ActBuilds[i].site));
}

// Diagnosis (0.0.50): each step of the outdoor build logged while one of our outdoor levels builds, to find the one that crashes.
struct TraceSite {
	std::uint64_t site, target;
	const char*   name;
};
constexpr TraceSite TraceSites[] {
	{ 0x3EE3B7, 0x3E2B5C8, "act of the level" },       { 0x3EE3D4, 0x3F9B80, "level box list" },
	{ 0x3EE4DB, 0x3FAC10, "act 1 outdoor builder" },  { 0x3EE4FA, 0x3277E0, "after the act builder" },
	{ 0x3FAC36, 0x3FAF60, "act 1 step A" },           { 0x3FAC42, 0x3EFA20, "act 1 step B" },
	{ 0x3FAC4E, 0x3EFAF0, "act 1 step C" },           { 0x3FAC79, 0x3EE010, "border side 0" },
	{ 0x3FAC85, 0x3FB710, "act 1 step D" },           { 0x3FAC9B, 0x3EE010, "border side 1" },
	{ 0x3FACB1, 0x3EE010, "border side 2" },          { 0x3FACBD, 0x3FB910, "act 1 step E" },
	{ 0x3FACD3, 0x3EE010, "border side 3" },          { 0x3FACDB, 0x3FF5C0, "act 1 step F" },
	{ 0x3FAD59, 0x3E2B5E6, "act 1 step G (core)" },   { 0x3FAD74, 0x3E2B5D4, "act 1 step H (core)" },
	{ 0x3EE52C, 0x32C360, "level lookup" },           { 0x3EE663, 0x3EDDA0, "room step" },
};
using Trace4Fn = std::uint64_t (*)(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d) noexcept;
template <int N>
std::uint64_t HookTrace(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d) noexcept {
	const bool on = OutdoorTrace.load(std::memory_order_relaxed) > 0;
	// Act 1 step G runs for Cold Plains, Stony Field, Dark Wood and Black Marsh only: the levels with a waypoint. Not in our copies.
	// Act 1 step H places the area's dungeon entrance (Vis with stairs): the entry and exit areas have none.
	// Step E (D2R+0x3FB910) places the act's features (cliffs/river at fixed cells from the far edges: grid width - 7, height - 6)
	// and the cave entrance: on a 2x2-cell area they land outside the grid (OutWild.cpp:595 'fAdded', then a bad preset crashed).
	if (on && (TraceSites[N].site == 0x3FAD74 || TraceSites[N].site == 0x3FACBD) && (BuildingKind == KindEntry || BuildingKind == KindExit)) {
		Log(false, "outdoor trace %d (%s): skipped (small area)", N, TraceSites[N].name);
		return 1;
	}
	if (on && TraceSites[N].site == 0x3FAD59) {
		Log(false, "outdoor trace %d (%s): skipped (the waypoint tile)", N, TraceSites[N].name);
		return 1;
	}
	if (on) Log(false, "outdoor trace %d (%s): start, args %llX %llX %llX %llX", N, TraceSites[N].name, static_cast<unsigned long long>(a),
	            static_cast<unsigned long long>(b), static_cast<unsigned long long>(c), static_cast<unsigned long long>(d));
	const std::uint64_t result = At<Trace4Fn>(TraceSites[N].target)(a, b, c, d);
	if (on) Log(false, "outdoor trace %d (%s): done, result %llX", N, TraceSites[N].name, static_cast<unsigned long long>(result));
	return result;
}
template <int... N>
void InstallTraces(std::integer_sequence<int, N...>) noexcept {
	const void* hooks[] { reinterpret_cast<const void*>(&HookTrace<N>)... };
	int         done = 0;
	for (int i = 0; i < static_cast<int>(sizeof...(N)); ++i)
		if (PatchCall(TraceSites[i].site, TraceSites[i].target, hooks[i])) ++done;
		else Log(true, "zones: outdoor trace %d: could not patch D2R+0x%llX", i, static_cast<unsigned long long>(TraceSites[i].site));
	Log(false, "zones: outdoor trace on (%d of %d steps)", done, static_cast<int>(sizeof...(N)));
}

// Client tile pass around the player (D2R+0x21D090 (self, tile, flag, x, ...)): reads the tile's graphics (+0x20) with no null
// check. In outdoor zones some tiles have none (0.0.51 crashed there a few seconds in): those are skipped.
constexpr std::uint64_t TilePassRva = 0x21D090, TilePassCalls[2] { 0x21CD9F, 0x21CFCE };
using TilePassFn = std::uint64_t (*)(void* self, void* tile, std::uint64_t a3, std::uint64_t a4, std::uint64_t a5, std::uint64_t a6, std::uint64_t a7) noexcept;
std::atomic<int> TileSkipLogs { 0 };
std::uint64_t HookTilePass(void* self, void* tile, std::uint64_t a3, std::uint64_t a4, std::uint64_t a5, std::uint64_t a6, std::uint64_t a7) noexcept {
	if (tile && !(Field<std::uint32_t>(tile, 0x18) & 0x408) && !Field<void*>(tile, 0x20)) {
		if (TileSkipLogs.fetch_add(1, std::memory_order_relaxed) < 20) {
			char raw[200] {};
			int  at = 0;
			for (int i = 0; i < 0x48 / 4 && at < 190; ++i) at += std::snprintf(raw + at, sizeof(raw) - at, "%08X ", Field<std::uint32_t>(tile, i * 4));
			Log(false, "zones: tile without graphics skipped at %d,%d (args %d %d %d), tile %p: %s", static_cast<int>(a4), static_cast<int>(a5),
			    static_cast<int>(a3), static_cast<int>(a6), static_cast<int>(a7), tile, raw);
		}
		return 0;
	}
	return At<TilePassFn>(TilePassRva)(self, tile, a3, a4, a5, a6, a7);
}

// Automap layers (client, D2R+0xD1710 switches the current layer, D2R+0x2A2CF68): the old layer is saved to the character's .map
// file (0xD6230) and cleared (0xD4D60 on its 4 lists), then the new one loaded from it (0xD5710). The file has a table of 100 layers;
// ours (>= 100) stay in memory instead: not saved, not cleared, not loaded.
constexpr std::uint64_t CurLayerRva = 0x2A2CF68, LayerSaveRva = 0xD6230, LayerLoadRva = 0xD5710, LayerClearRva = 0xD4D60;
constexpr std::uint64_t LayerSaveCall = 0xD1869, LayerLoadCall = 0xD18C8, LayerClearCalls[4] { 0xD187E, 0xD188E, 0xD189E, 0xD18AE };
using LayerTwoFn = void (*)(void* a, void* b) noexcept;
using LayerOneFn = void (*)(void* list) noexcept;
std::atomic<int> LayerLogs { 0 };

int CurrentLayerNo() noexcept {
	const auto* layer = *reinterpret_cast<const std::int32_t* const*>(Base + CurLayerRva);
	return layer ? *layer : -1;
}
void HookLayerSave(void* a, void* b) noexcept {
	if (const int no = CurrentLayerNo(); no >= 100) {
		if (LayerLogs.fetch_add(1) < 20) Log(false, "automap: layer %d kept in memory (not saved to the .map file)", no);
		return;
	}
	At<LayerTwoFn>(LayerSaveRva)(a, b);
}
void HookLayerClear(void* list) noexcept {
	if (CurrentLayerNo() >= 100) return;
	At<LayerOneFn>(LayerClearRva)(list);
}
void HookLayerLoad(void* a, void* b) noexcept {
	if (const int no = CurrentLayerNo(); no >= 100) {
		if (LayerLogs.fetch_add(1) < 20) Log(false, "automap: layer %d from memory (not loaded from the .map file)", no);
		return;
	}
	At<LayerTwoFn>(LayerLoadRva)(a, b);
}

// Roran's name (the client's unit name, D2R+0x9A1B0 (unit)).
constexpr std::uint64_t UnitNameRva = 0x9A1B0;
constexpr std::array<std::uint8_t, 12> UnitNameBytes { 0x40, 0x53, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x40, 0x4C, 0x8B, 0xF1 };
using UnitNameFn = const char* (*)(void* unit) noexcept;
UnitNameFn UnitNameOrig {};

const char* HookUnitName(void* unit) noexcept {
	if (unit && Field<std::uint32_t>(unit, 0) == 1 && Field<std::uint32_t>(unit, 4) == 534 && CurrentLevel.load(std::memory_order_relaxed) == 109) return "Roran Stronghammer";
	return UnitNameOrig(unit);
}

// Roran Stronghammer: an Act 5 Townguard (act5barb3) put at the fire south of Harrogath's waypoint once a player is near.
// Spawn: D2R+0x492CF0 (game, room, x, y, monster, mode, a7, a8), as the game's own calls do (a7 -1 then 4, a8 0x42).
// Room at a spot: D2R+0x38DFB0 (room near it, x, y).
constexpr std::uint32_t RoranClass = 534; // act5pow: a barbarian without weapons or helm
constexpr int           RoranX = 5145, RoranY = 5107;
using SpawnFn  = void* (*)(void* game, void* room, int x, int y, int monster, int mode, int a7, std::uint16_t a8) noexcept;
using RoomAtFn = void* (*)(void* room, int x, int y) noexcept;

void SpawnRoran(std::uint8_t* game) noexcept {
	GameMods* g = ModsOf(game);
	if (!g || g->roranDone) return;
	auto* client = Field<std::uint8_t*>(game, GameClients);
	for (int guard = 0; client && guard < 64; ++guard, client = Field<std::uint8_t*>(client, ClientNext)) {
		void* player = Field<std::uint32_t>(client, 4) == 4 ? At<ClientPlayerFn>(0x484C90)(client, 0) : nullptr;
		void* room   = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
		if (!room || At<RoomLevelFn>(0x2EFC10)(room) != 109) continue;
		void* spot = At<RoomAtFn>(0x38DFB0)(room, RoranX, RoranY);
		if (!spot) continue; // not loaded near this player yet
		void* roran = At<SpawnFn>(0x492CF0)(game, spot, RoranX, RoranY, RoranClass, 1, -1, 0x42);
		if (!roran) roran = At<SpawnFn>(0x492CF0)(game, spot, RoranX, RoranY, RoranClass, 1, 4, 0x42);
		if (roran) {
			g->roranDone = true;
			RoranServer  = roran;
			SetField<std::uint32_t>(roran, 0x124, Field<std::uint32_t>(roran, 0x124) & ~4u); // not attackable, like the town NPCs
			Coord at {};
			At<GetCoordsFn>(0x34A040)(roran, &at);
			Log(false, "Roran Stronghammer: unit %u in Harrogath at %d,%d (asked %d,%d)", Field<std::uint32_t>(roran, 8), at.x, at.y, RoranX, RoranY);
		} else if (++g->roranTries >= 5) {
			g->roranDone = true;
			Log(true, "Roran Stronghammer: the game refused to spawn him at %d,%d", RoranX, RoranY);
		}
		return;
	}
}

// Monsters of the open zone that come near a player (met) and die after that (killed), checked 5 times a second.
const char* const KindNames[4] { "monster", "champion", "unique", "minion" };
void TrackMeetings(std::uint8_t* game) noexcept {
	GameMods* g = ModsOf(game);
	if (!g || !g->zoneId || GetTickCount64() - g->meetTick < 200) return;
	g->meetTick = GetTickCount64();
	Coord players[8] {};
	int   count  = 0;
	auto* client = Field<std::uint8_t*>(game, GameClients);
	for (int guard = 0; client && guard < 64 && count < 8; ++guard, client = Field<std::uint8_t*>(client, ClientNext)) {
		void* player = Field<std::uint32_t>(client, 4) == 4 ? At<ClientPlayerFn>(0x484C90)(client, 0) : nullptr;
		void* room   = player ? At<UnitRoomFn>(0x34B440)(player) : nullptr;
		if (!room) continue;
		if (const int lv = At<RoomLevelFn>(0x2EFC10)(room); lv != g->zoneId && lv != g->zoneId + 1) continue;
		At<GetCoordsFn>(0x34A040)(player, &players[count++]);
	}
	if (!count) return;
	std::vector<std::pair<std::uint32_t, std::uint8_t>> mons;
	AcquireSRWLockShared(&g->modLock);
	try {
		mons.reserve(g->zoneMons.size());
		for (const auto& [id, kind] : g->zoneMons) {
			const auto met = g->zoneMet.find(id);
			if (met == g->zoneMet.end()) mons.emplace_back(id, kind);
			else if (!(met->second & 0x80)) mons.emplace_back(id, kind | 0x40); // met, alive so far
		}
	} catch (...) {}
	ReleaseSRWLockShared(&g->modLock);
	for (const auto& [id, flags] : mons) {
		void* unit = At<FindUnitFn>(0x48FE80)(game, 1, id);
		if (!unit) continue;
		const int  kind = flags & 3;
		const auto mode = Field<std::uint32_t>(unit, 0x0C);
		const bool dead = mode == 0 || mode == 12;
		if (flags & 0x40) {
			if (!dead) continue;
			AcquireSRWLockExclusive(&g->modLock);
			g->zoneMet[id] |= 0x80, ++g->zoneKilled[kind];
			ReleaseSRWLockExclusive(&g->modLock);
			if (kind == 1 || kind == 2) Log(false, "zone level %d: killed %s %u (class %u)", g->zoneId, KindNames[kind], id, Field<std::uint32_t>(unit, 4));
			continue;
		}
		if (dead) continue;
		Coord at {};
		At<GetCoordsFn>(0x34A040)(unit, &at);
		bool close = false;
		for (int i = 0; i < count && !close; ++i) close = std::abs(at.x - players[i].x) <= MeetRadius && std::abs(at.y - players[i].y) <= MeetRadius;
		if (!close) continue;
		AcquireSRWLockExclusive(&g->modLock);
		try {
			g->zoneMet[id] = static_cast<std::uint8_t>(kind), ++g->zoneSeen[kind];
		} catch (...) {}
		ReleaseSRWLockExclusive(&g->modLock);
		if (kind == 1 || kind == 2) Log(false, "zone level %d: met %s %u (class %u) at %d,%d", g->zoneId, KindNames[kind], id, Field<std::uint32_t>(unit, 4), at.x, at.y);
	}
}

// The superior zone's rewards follow the players in and out of it (Hell: the rewards are game-wide), twice a second.
void SuperiorRewards(std::uint8_t* game) noexcept {
	GameMods* g = ModsOf(game);
	static int frames = 0;
	if (!g || !g->superior || g->difficulty != 2 || ++frames % 12) return;
	GiveRewards(game, *g, true);
}

// 0.0.108 probe (slot recycling research): the act's level records of our zone levels (drlg+0x868 list, next +0x1B8, id +0x1F8,
// active +0xC, first room +0x10, inactive frames +0x1FC), logged when they change, for the server and the client copy.
std::string ZoneLevelRecords(void* drlg) noexcept {
	std::string out;
	const int base = ZoneBase.load(std::memory_order_relaxed);
	if (!drlg || base <= 0) return out;
	auto* level = Field<std::uint8_t*>(drlg, 0x868);
	for (int guard = 0; level && guard < 1000; ++guard, level = Field<std::uint8_t*>(level, 0x1B8)) {
		const int id = Field<std::int32_t>(level, 0x1F8);
		if (id < base || id >= base + ZoneSlots) continue;
		char part[48];
		std::snprintf(part, sizeof(part), "%s%d:%s%s", out.empty() ? "" : " ", id, Field<std::int32_t>(level, 0xC) ? "active" : "idle",
		              Field<void*>(level, 0x10) ? "+rooms" : "");
		out += part;
	}
	return out.empty() ? "none" : out;
}

void* DrlgOfUnit(void* unit) noexcept {
	void* room  = unit ? At<UnitRoomFn>(0x34B440)(unit) : nullptr;
	auto* room2 = room ? Field<std::uint8_t*>(room, 0x18) : nullptr;
	auto* level = room2 ? Field<std::uint8_t*>(room2, 0x90) : nullptr;
	return level ? Field<void*>(level, 0x1C8) : nullptr;
}

void ProbeRecords(const char* side, void* drlg, std::string& last) noexcept {
	if (!drlg) return;
	std::string now = ZoneLevelRecords(drlg);
	if (now == last) return;
	last = std::move(now);
	Log(false, "recycle probe, %s level records: %s", side, last.c_str());
}

void ProbeServerRecords(std::uint8_t* game) noexcept {
	static int frames = 0;
	static std::string last;
	if (++frames % 25) return;
	auto* client = Field<std::uint8_t*>(game, GameClients);
	void* player = client && Field<std::uint32_t>(client, 4) == 4 ? At<ClientPlayerFn>(0x484C90)(client, 0) : nullptr;
	ProbeRecords("server", DrlgOfUnit(player), last);
}

void ProbeClientRecords() noexcept {
	static std::uint64_t next = 0;
	static std::string last;
	const std::uint64_t now = GetTickCount64();
	if (now < next) return;
	next = now + 1000;
	const int index = At<LocalIndexFn>(0x8B2D0)();
	if (index < 0 || index >= 8) return;
	ProbeRecords("client", DrlgOfUnit(At<PlayerByIndexFn>(0x9A480)(index)), last);
}

std::uint64_t HookFrameCall(void* game) noexcept {
	if (game) ServerGame.store(static_cast<std::uint8_t*>(game)), ProbeServerRecords(static_cast<std::uint8_t*>(game)), ClosingPortalTick(static_cast<std::uint8_t*>(game)), UnloadingTick(static_cast<std::uint8_t*>(game));
	if (game) SpawnRoran(static_cast<std::uint8_t*>(game)), SendStandInsToTown(static_cast<std::uint8_t*>(game)), TrackMeetings(static_cast<std::uint8_t*>(game)),
		          ZoneExitArea(static_cast<std::uint8_t*>(game)), ZoneHerald(static_cast<std::uint8_t*>(game)), ZoneHeraldArrive(static_cast<std::uint8_t*>(game)), PassageHerald(static_cast<std::uint8_t*>(game)), SuperiorRewards(static_cast<std::uint8_t*>(game)), MoveOutOfSafeArea(static_cast<std::uint8_t*>(game));
	if (game && PortalRequested.exchange(false)) OpenZonePortal(static_cast<std::uint8_t*>(game));
	if (game && CloseRequested.exchange(false)) CloseZonePortal(static_cast<std::uint8_t*>(game));
	return At<FrameCallFn>(FrameCallTarget)(game);
}

void StartZones(const D2RL::PluginContext* context) noexcept {
	if (!Lifecycle) return Log(true, "zones: no lifecycle service, no TZ Plus zones");
	const D2RL::Lifecycle::DataTablesLoadedListener listener {
		.structSize = D2RL::Lifecycle::DataTablesLoadedListenerSize,
		.callback   = OnTablesLoaded,
	};
	D2RL::Lifecycle::ListenerHandle handle = D2RL::Lifecycle::InvalidHandle;
	if (Lifecycle->registerDataTablesLoadedListener(context, &listener, &handle) != D2RL::Lifecycle::Result::Success)
		return Log(true, "zones: could not listen to table loads, no TZ Plus zones");
	if (!PatchCall(FrameCallRva, FrameCallTarget, reinterpret_cast<const void*>(&HookFrameCall)))
		Log(true, "zones: could not patch the game update at D2R+0x%llX, no zone portals", static_cast<unsigned long long>(FrameCallRva));
	for (const std::uint64_t site : LabelCalls)
		if (!PatchCall(site, LabelRva, reinterpret_cast<const void*>(&HookLabel)))
			Log(true, "zones: could not patch D2R+0x%llX (hover)", static_cast<unsigned long long>(site));
	// Roran is a real NPC: the server has his record (HookNpcRecord) and starts the talk, the client opens its own NPC menu with his
	// row (RoranMenuRow, added on joining a game) and our line texts. (0.0.77 opened the menu on the client alone (OpenRoranMenu):
	// the talk state stuck; not used.)
	MenuHooked = PatchNpcRecord() && PatchCall(MenuTextCall, StringByIndexRva, reinterpret_cast<const void*>(&HookMenuText));
	if (!MenuHooked) Log(true, "Roran is no NPC: could not patch D2R+0x%llX / D2R+0x%llX, a click on him opens the TZ Plus window", static_cast<unsigned long long>(NpcRecordRva), static_cast<unsigned long long>(MenuTextCall));
	else Log(false, "Roran is a town NPC (record and menu texts patched)");
	(void)&HookNpcPacket, (void)&OpenRoranMenu;
	for (int i = 0; i < 2; ++i)
		if (!PatchCall(RotationClearCalls[i], RotationClearRva, reinterpret_cast<const void*>(&HookRotationClear)) ||
		    !PatchCall(RotationCheckCalls[i], RotationCheckRva, reinterpret_cast<const void*>(&HookRotationCheck)))
			Log(true, "could not patch the rotation at D2R+0x%llX: Hell games still get the half-hour terror zone message", static_cast<unsigned long long>(RotationClearCalls[i]));
	if (!PatchJump(FillJump, FillRva, reinterpret_cast<const void*>(&HookFill)))
		Log(true, "zones: could not patch D2R+0x%llX (fill pieces)", static_cast<unsigned long long>(FillJump));
	if (!PatchCall(Ds1LoadCall, Ds1LoadRva, reinterpret_cast<const void*>(&HookDs1Load), { 0x4D, 0x89, 0xF1 })) // mov r9, r14 (room2)
		Log(true, "zones: could not patch D2R+0x%llX (preset files)", static_cast<unsigned long long>(Ds1LoadCall));
	if (!PatchCall(BorderPlaceCall, BorderPlaceRva, reinterpret_cast<const void*>(&HookBorderPlace)))
		Log(true, "zones: could not patch D2R+0x%llX (border pieces)", static_cast<unsigned long long>(BorderPlaceCall));
	if (!PatchCall(OutdoorBuildCall, OutdoorBuildRva, reinterpret_cast<const void*>(&HookOutdoorBuild)))
		Log(true, "zones: outdoor zones can't be built, could not patch D2R+0x%llX", static_cast<unsigned long long>(OutdoorBuildCall));
	InstallActBuilds(std::make_integer_sequence<int, 4>());
	for (const std::uint64_t site : PresetSpawnCalls)
		if (!PatchCall(site, PresetSpawnRva, reinterpret_cast<const void*>(&HookPresetSpawn)))
			Log(true, "zones: could not patch D2R+0x%llX (preset monsters)", static_cast<unsigned long long>(site));
	for (const std::uint64_t site : TilePassCalls)
		if (!PatchCall(site, TilePassRva, reinterpret_cast<const void*>(&HookTilePass)))
			Log(true, "zones: could not patch D2R+0x%llX (tile pass)", static_cast<unsigned long long>(site));
	InstallTraces(std::make_integer_sequence<int, static_cast<int>(sizeof(TraceSites) / sizeof(TraceSites[0]))>());
	{
		bool cleared = true;
		for (const std::uint64_t site : LayerClearCalls) cleared = PatchCall(site, LayerClearRva, reinterpret_cast<const void*>(&HookLayerClear)) && cleared;
		const bool saved  = PatchCall(LayerSaveCall, LayerSaveRva, reinterpret_cast<const void*>(&HookLayerSave));
		const bool loaded = PatchCall(LayerLoadCall, LayerLoadRva, reinterpret_cast<const void*>(&HookLayerLoad));
		LayersSafe        = saved && loaded;
		if (!LayersSafe || !cleared)
			Log(true, "zones: automap layer hooks failed (save %d, load %d, clear %d): zones share their dungeon's map", saved, loaded, cleared);
	}
	if (!PatchCall(PortalSpotCallRva, RoomHasRva, reinterpret_cast<const void*>(&HookPortalSpot), { 0x49, 0x89, 0xE9 })) // mov r9, rbp
		Log(true, "zones: portal spot not logged, could not patch D2R+0x%llX", static_cast<unsigned long long>(PortalSpotCallRva));
	{
		void* original = nullptr;
		if (!context->InstallInlineHook(LevelWarpRva, LevelWarpBytes.data(), static_cast<std::uint32_t>(LevelWarpBytes.size()), reinterpret_cast<void*>(&HookWarp), &original) || !original)
			Log(true, "zones: the entry stairs lead nowhere safe, could not hook D2R+0x%llX", static_cast<unsigned long long>(LevelWarpRva));
		else WarpOrig = reinterpret_cast<LevelWarpFn>(original);
		original = nullptr;
		if (!context->InstallInlineHook(UnitNameRva, UnitNameBytes.data(), static_cast<std::uint32_t>(UnitNameBytes.size()), reinterpret_cast<void*>(&HookUnitName), &original) || !original)
			Log(true, "zones: Roran keeps the Townguard's name, could not hook D2R+0x%llX", static_cast<unsigned long long>(UnitNameRva));
		else UnitNameOrig = reinterpret_cast<UnitNameFn>(original);
		original = nullptr;
		if (!context->InstallInlineHook(SpawnUnitRva, SpawnUnitBytes.data(), static_cast<std::uint32_t>(SpawnUnitBytes.size()), reinterpret_cast<void*>(&HookSpawnUnit), &original) || !original)
			Log(true, "zones: objects not blocked in small areas, could not hook D2R+0x%llX", static_cast<unsigned long long>(SpawnUnitRva));
		else SpawnUnitOrig = reinterpret_cast<SpawnUnitHookFn>(original);
		original = nullptr;
		if (!context->InstallInlineHook(SpawnCoreRva, SpawnCoreBytes.data(), static_cast<std::uint32_t>(SpawnCoreBytes.size()), reinterpret_cast<void*>(&HookSpawnCore), &original) || !original)
			Log(true, "zones: level 2 gets monsters, could not hook D2R+0x%llX", static_cast<unsigned long long>(SpawnCoreRva));
		else SpawnCoreOrig = reinterpret_cast<SpawnCoreFn>(original);
		original = nullptr;
		if (!PatchCall(MazeAddCall, MazeAddRva, reinterpret_cast<const void*>(&HookMazeAdd))) Log(true, "zones: linear dungeons off (D2R+0x%llX)", static_cast<unsigned long long>(MazeAddCall));
		for (const std::uint64_t site : MazeAddSites)
			if (!PatchCall(site, MazeAddRva, reinterpret_cast<const void*>(&HookMazeAdd))) Log(true, "zones: dungeon room add at D2R+0x%llX not linear", static_cast<unsigned long long>(site));
		if (!PatchCall(TombStuffCall, TombStuffRva, reinterpret_cast<const void*>(&HookTombStuff)))
			Log(true, "zones: could not patch D2R+0x%llX: tomb zones get one stairs room", static_cast<unsigned long long>(TombStuffCall));
		if (!PatchCall(TombPrevCall, TombPrevRva, reinterpret_cast<const void*>(&HookTombPrev)))
			Log(true, "zones: could not patch D2R+0x%llX: tomb zones keep their three-way entry", static_cast<unsigned long long>(TombPrevCall));
		if (!PatchCall(LavaCall, LavaRva, reinterpret_cast<const void*>(&HookLava)))
			Log(true, "zones: could not patch D2R+0x%llX: River of Flame zones get no stairs", static_cast<unsigned long long>(LavaCall));
		if (!PatchCall(ScanPrevCall, ScanSpecialRva, reinterpret_cast<const void*>(&HookScanSpecial<ScanPrevCall>)) ||
		    !PatchCall(ScanNextCall, ScanSpecialRva, reinterpret_cast<const void*>(&HookScanSpecial<ScanNextCall>)) ||
		    !PatchCall(ScanColdcrowCall, ScanSpecialRva, reinterpret_cast<const void*>(&HookScanSpecial<ScanColdcrowCall>)))
			Log(true, "zones: dungeon stairs rooms not placed at the corridor ends");
		if (!context->InstallInlineHook(MazeBuildRva, MazeBuildBytes.data(), static_cast<std::uint32_t>(MazeBuildBytes.size()), reinterpret_cast<void*>(&HookMazeBuild), &original) || !original)
			Log(true, "zones: no exit stairs, could not hook D2R+0x%llX", static_cast<unsigned long long>(MazeBuildRva));
		else MazeBuildOrig = reinterpret_cast<MazeBuildFn>(original);
	}
	if (!PatchCall(LevelSeedCallRva, SeedInitRva, reinterpret_cast<const void*>(&HookLevelSeed)))
		Log(true, "zones: layouts follow the map seed, could not patch D2R+0x%llX", static_cast<unsigned long long>(LevelSeedCallRva));
	if (!PatchCall(PortalNameCallRva, ObjectLevelRva, reinterpret_cast<const void*>(&HookPortalLevel)))
		Log(true, "zones: portals keep the game's name, could not patch D2R+0x%llX", static_cast<unsigned long long>(PortalNameCallRva));
	std::uint8_t thunk[6] {};
	if (Read(Base + StringByKeyThunkRva, thunk, 6) && thunk[0] == 0xFF && thunk[1] == 0x25) {
		std::int32_t rel = 0;
		std::memcpy(&rel, thunk + 2, 4);
		const std::uint64_t slot = StringByKeyThunkRva + 6 + rel;
		std::uint8_t        current[8] {}, ours[8] {};
		const auto          hook = reinterpret_cast<std::uint64_t>(&HookStringByKey);
		std::memcpy(ours, &hook, 8);
		if (Read(Base + slot, current, 8)) {
			std::memcpy(&StringByKeyOrig, current, 8);
			if (!StringByKeyOrig || !Context->PatchBytes(slot, current, 8, ours, 8)) StringByKeyOrig = nullptr, Log(true, "zones: zone names off, could not patch D2R+0x%llX", static_cast<unsigned long long>(slot));
		}
	} else Log(true, "zones: zone names off, D2R+0x%llX differs", static_cast<unsigned long long>(StringByKeyThunkRva));
}

// ---- console: "tzplus" shows this game's mods ----

D2RL::ConsoleCommandResult __cdecl Command(D2R::Game::Client*, const D2RL::ConsoleCommandContext* command, void*) noexcept {
	const std::string_view args = command && command->args ? std::string_view(command->args, command->argsLength) : std::string_view();
	if (args.find("close") != std::string_view::npos) {
		CloseRequested.store(true);
		Context->WriteConsoleMessage("TZ Plus: closing the zone portal");
		return D2RL::ConsoleCommandResult::Handled;
	}
	if (args.find("portal") != std::string_view::npos) {
		AcquireSRWLockShared(&PortalLock);
		const std::string last = PortalResult;
		ReleaseSRWLockShared(&PortalLock);
		if (!last.empty()) Context->WriteConsoleMessage(("last time: " + last).c_str());
		PortalRequested.store(true);
		Context->WriteConsoleMessage("TZ Plus: opening a zone portal next to you (the result is in tz-plus.log and shown on the next \"tzplus portal\")");
		return D2RL::ConsoleCommandResult::Handled;
	}
	AcquireSRWLockShared(&Lock);
	std::string text = "TZ Plus: no Nightmare or Hell game yet";
	if (Last) {
		char head[96];
		std::snprintf(head, sizeof(head), "TZ Plus (%s, zone level %d, %d monsters): ", Last->difficulty == 2 ? "Hell" : "Nightmare", Last->zoneLevel,
		              Last->monsters.load());
		text = head + Describe(*Last);
	}
	ReleaseSRWLockShared(&Lock);
	Context->WriteConsoleMessage(text.c_str());
	Gui::Commands::Post("a.toggle");
	const int index = At<LocalIndexFn>(0x8B2D0)();
	if (void* player = index >= 0 && index < 8 ? At<PlayerByIndexFn>(0x9A480)(index) : nullptr) {
		char line[160];
		std::snprintf(line, sizeof(line), "You: gold find %d (TZ Plus %d), magic find %d (TZ Plus %d)", GetStat(player, StatGoldFind),
		              GetBaseStat(player, StatGoldFind), GetStat(player, StatMagicFind), GetBaseStat(player, StatMagicFind));
		Context->WriteConsoleMessage(line);
		Log(false, "%s", line);
	}
	return D2RL::ConsoleCommandResult::Handled;
}

} // namespace

D2RL_PLUGIN_EXPORT auto D2RLoaderGetPluginInfo() noexcept -> const D2RL::PluginInfo* {
	return &Info;
}

D2RL_PLUGIN_EXPORT auto D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept -> bool {
	if (!D2RL::HasContext(context) || !context->GetApi()) return false;
	Context = context;
	LoadConfig();
	Schema = BuildSchema();
	(void)Menu.Start(context, Schema.c_str(), MenuGet, MenuSet, nullptr);
	(void)context->RegisterConsoleCommand("tzplus", &Command, "Opens the TZ Plus window and shows this game's mods and rewards.");
	StartDisplay(context);
	StartWindow(context);
	Base = context->exeBase;
	if (!Base || !Locate()) {
		Log(true, "TZ Plus %s: inactive, this game build isn't supported (Steam 3.4.95041 is)", PluginVersion);
		return true;
	}
	if (!context->InstallInlineHook(DescRva, DescBytes.data(), static_cast<std::uint32_t>(DescBytes.size()), &HookDesc, &Desc) || !Desc) {
		Log(true, "TZ Plus %s: inactive, could not hook D2R+0x%llX (another plugin may hook it)", PluginVersion, static_cast<unsigned long long>(DescRva));
		return true;
	}
	if (!context->InstallInlineHook(ApplyRva, ApplyBytes.data(), static_cast<std::uint32_t>(ApplyBytes.size()), &HookApply, &Apply) || !Apply) {
		Log(true, "TZ Plus %s: inactive, could not hook D2R+0x%llX (another plugin may hook it)", PluginVersion, static_cast<unsigned long long>(ApplyRva));
		return true;
	}
	// mov rdx, r14 (game); mov r8, [rsp+0x38] (room: the init's [rsp+0x30], past our return address)
	if (!PatchCall(TerrorCheckCallRva, 0x3AF200, reinterpret_cast<const void*>(&HookTerrorCheck), { 0x4C, 0x89, 0xF2, 0x4C, 0x8B, 0x44, 0x24, 0x38 }))
		Log(true, "TZ Plus %s: monster mods off, could not patch D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(TerrorCheckCallRva));
	if (!PatchCall(MonInitCallRva, MonInitRva, reinterpret_cast<const void*>(&HookMonInit)) ||
	    !PatchCall(LevelUpCallRva, 0x49AEB0, reinterpret_cast<const void*>(&HookLevelUp)))
		Log(true, "TZ Plus %s: level 99 cap partly off, could not patch the monster level calls", PluginVersion);
	if (!PatchCall(MapLineCallRva, AppendCharRva, reinterpret_cast<const void*>(&HookMapLine)))
		Log(true, "TZ Plus %s: the mods are not shown on the map, could not patch D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(MapLineCallRva));
	{
		void* original = nullptr;
		if (!context->InstallInlineHook(ModEventRva, ModEventBytes.data(), static_cast<std::uint32_t>(ModEventBytes.size()), reinterpret_cast<void*>(&HookModEvent), &original) || !original)
			Log(true, "TZ Plus %s: mod events keep the game's rules (Multiple Shots, Teleportation on normal monsters), could not hook D2R+0x%llX", PluginVersion,
			    static_cast<unsigned long long>(ModEventRva));
		else ModEventOrig = reinterpret_cast<std::uint64_t>(original);
	}
	{
		const std::uint8_t empty[8] {};
		const auto         handler = reinterpret_cast<std::uint64_t>(&TeleportWhenHit);
		std::uint8_t       bytes[8];
		std::memcpy(bytes, &handler, 8);
		if (!Context->PatchBytes(TeleportHitSlotRva, empty, 8, bytes, 8))
			Log(true, "TZ Plus %s: Teleportation keeps the game's behaviour, could not patch D2R+0x%llX", PluginVersion,
			    static_cast<unsigned long long>(TeleportHitSlotRva));
	}
	{
		void* original = nullptr;
		if (!context->InstallInlineHook(DropTreasureRva, DropTreasureBytes.data(), static_cast<std::uint32_t>(DropTreasureBytes.size()), reinterpret_cast<void*>(&HookDropTreasure), &original) || !original)
			Log(true, "TZ Plus %s: no extra loot in the zones, could not hook D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(DropTreasureRva));
		else DropTreasureOrig = reinterpret_cast<DropTreasureFn>(original);
		if (!PatchCall(WarningsCall, WarningsRva, reinterpret_cast<const void*>(&HookWarnings))) Log(true, "TZ Plus %s: Hell games keep the rotation warnings (D2R+0x%llX)", PluginVersion, static_cast<unsigned long long>(WarningsCall));
		if (!PatchCall(HeraldMessageCall, BroadcastRva, reinterpret_cast<const void*>(&HookHeraldMessage))) Log(true, "TZ Plus %s: the herald message comes when it appears (D2R+0x%llX)", PluginVersion, static_cast<unsigned long long>(HeraldMessageCall));
		original = nullptr;
		if (!context->InstallInlineHook(LevelsMessageRva, LevelsMessageBytes.data(), static_cast<std::uint32_t>(LevelsMessageBytes.size()), reinterpret_cast<void*>(&HookLevelsMessage), &original) || !original)
			Log(true, "TZ Plus %s: Hell games keep the terrorized levels message (D2R+0x%llX)", PluginVersion, static_cast<unsigned long long>(LevelsMessageRva));
		else LevelsMessageOrig = reinterpret_cast<LevelsMessageFn>(original);
		if (!PatchCall(TcItemCall, TcItemRva, reinterpret_cast<const void*>(&HookTcItem))) Log(true, "TZ Plus %s: extra rolls may drop potions (D2R+0x%llX)", PluginVersion, static_cast<unsigned long long>(TcItemCall));
		original = nullptr;
		if (!context->InstallInlineHook(ThinkRva, ThinkBytes.data(), static_cast<std::uint32_t>(ThinkBytes.size()), reinterpret_cast<void*>(&HookThink), &original) || !original)
			Log(true, "TZ Plus %s: Teleportation off, could not hook D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(ThinkRva));
		else ThinkOrig = reinterpret_cast<std::uint64_t>(original);
		original = nullptr;
		if (!context->InstallInlineHook(CurseRva, CurseBytes.data(), static_cast<std::uint32_t>(CurseBytes.size()), reinterpret_cast<void*>(&HookCurse), &original) || !original)
			Log(true, "TZ Plus %s: Cursed keeps the game's curse level, could not hook D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(CurseRva));
		else CurseOrig = reinterpret_cast<std::uint64_t>(original);
		original = nullptr;
		if (!context->InstallInlineHook(ClientModEventRva, ClientModEventBytes.data(), static_cast<std::uint32_t>(ClientModEventBytes.size()), reinterpret_cast<void*>(&HookClientModEvent), &original) || !original)
			Log(true, "TZ Plus %s: Multiple Shots not drawn on normal monsters, could not hook D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(ClientModEventRva));
		else ClientModEventOrig = reinterpret_cast<std::uint64_t>(original);
	}
	for (const std::uint64_t site : PoisonCallRvas)
		if (!PatchCall(site, PoisonRva, reinterpret_cast<const void*>(&HookPoison)))
			Log(true, "TZ Plus %s: poison hits may stack, could not patch D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(site));
	if (!PatchCall(MissileEventCallRva, MissileEventRva, reinterpret_cast<const void*>(&HookMissileEvent)))
		Log(true, "TZ Plus %s: Multiple Shots and ranged poison off, could not patch D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(MissileEventCallRva));
	if (!PatchCall(NameTerrorCallRva, 0x3AF200, reinterpret_cast<const void*>(&HookNameTerror)))
		Log(true, "TZ Plus %s: minions show no mods line, could not patch D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(NameTerrorCallRva));
	if (!PatchCall(NameSpecialCallRva, 0x38E0E0, reinterpret_cast<const void*>(&HookNameSpecial)))
		Log(true, "TZ Plus %s: minions show no mods line, could not patch D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(NameSpecialCallRva));
	if (!PatchCall(NormalNamesCallRva, UModNamesRva, reinterpret_cast<const void*>(&HookNormalNames)) ||
	    !PatchCall(EliteNamesCallRva, UModNamesRva, reinterpret_cast<const void*>(&HookEliteNames)))
		Log(true, "TZ Plus %s: monster names show the game's mods only, could not patch their calls", PluginVersion);
	if (!PatchCall(TownCheckCallRva, InZoneListRva, reinterpret_cast<const void*>(&HookTownCheck), { 0x4C, 0x89, 0xE2 })) // mov rdx, r12
		Log(true, "TZ Plus %s: the mods are not shown on the town map, could not patch D2R+0x%llX", PluginVersion, static_cast<unsigned long long>(TownCheckCallRva));
	{
		const SpawnHook spawns[] {
			{ 0x499210, { 0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0x6C }, reinterpret_cast<void*>(&HookSpawn<0>) },
			{ 0x499880, { 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x57, 0x48, 0x8D, 0x6C, 0x24 }, reinterpret_cast<void*>(&HookSpawn<1>) },
			{ 0x499BA0, { 0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xAC, 0x24, 0x48, 0xFF, 0xFF }, reinterpret_cast<void*>(&HookSpawn<2>) },
			{ 0x49AB40, { 0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x6C, 0x24, 0x20, 0x56, 0x48, 0x83, 0xEC, 0x20, 0x41 }, reinterpret_cast<void*>(&HookSpawn<3>) },
			{ 0x49AC30, { 0x40, 0x55, 0x41, 0x54, 0x41, 0x57, 0x48, 0x8D, 0x6C, 0x24, 0xB9, 0x48, 0x81, 0xEC, 0xA0, 0x00 }, reinterpret_cast<void*>(&HookSpawn<4>) },
			{ 0x4996B0, { 0x40, 0x55, 0x57, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x4D, 0x8B, 0xF8, 0x48, 0x8B, 0xEA, 0x48 }, reinterpret_cast<void*>(&HookSpawn<5>) },
			{ 0x498810, { 0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0x6C }, reinterpret_cast<void*>(&HookSpawn<6>) },
			{ 0x49AF30, { 0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x5B, 0x08, 0x49, 0x89, 0x6B, 0x10, 0x56, 0x57, 0x41, 0x54, 0x41 }, reinterpret_cast<void*>(&HookSpawn<7>) },
			// A champion's pack (D2R+0x50B1B0 (game, leader, room, monster)): 1-3 more made as normal monsters (0x492BF0), then
			// turned into champions (0x49AB40): their mods and count wait until they are.
			{ 0x50B1B0, { 0x48, 0x89, 0x6C, 0x24, 0x18, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48, 0x8B }, reinterpret_cast<void*>(&HookSpawn<8>) },
		};
		int failed = 0;
		for (int i = 0; i < 9; ++i) {
			void* original = nullptr;
			if (!context->InstallInlineHook(spawns[i].rva, spawns[i].bytes.data(), static_cast<std::uint32_t>(spawns[i].bytes.size()), spawns[i].hook, &original) ||
			    !original)
				++failed, Log(true, "elite mods: could not hook D2R+0x%llX", static_cast<unsigned long long>(spawns[i].rva));
			else SpawnOrig[i] = reinterpret_cast<std::uint64_t>(original);
		}
		(void)failed;
	}
	StartZones(context);
	Log(false, "TZ Plus %s: %s (Nightmare %s, Hell %s)", PluginVersion, Config.enabled ? "active" : "turned off", Config.nightmare ? "on" : "off",
	    Config.hell ? "on" : "off");
	return true;
}

D2RL_PLUGIN_EXPORT void D2RLoaderUnloadPlugin() noexcept {
	Menu.Stop();
	App::Stop();
}
