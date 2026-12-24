/*
 * Game fixes: small patches to a game's own code that take out a bug that
 * makes the game run differently from PC to PC (on different plugins, say),
 * so a match or replay stays in sync. Unlike game options, nobody picks
 * them: they're on by default (SettingsID::Core_GameFixes), offline and in
 * the lobby matches this PC hosts. A synced session (lobby match, late join,
 * live replay, replay) applies only the fixes its match was played with,
 * whatever this PC's setting, so old replays still play as they did.
 *
 * Each fix finds its place in the ROM by the code there, so it covers a
 * game's releases and the hacks built on them. A fix whose code isn't there
 * does nothing. Stand-in coverage patches nothing: it's a way the emulator
 * runs any game that has a use for it.
 */
#ifndef CORE_GAMEFIXES_HPP
#define CORE_GAMEFIXES_HPP

#include "GameOptions.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Super Smash Bros. 64's VS character select screen looks up each player's
// controller in the game's list of connected ones, reading until a -1. With
// four controllers the list has no -1, so the search runs on through the
// controller state after it until some byte is 0xFF. How long that takes
// (and what it writes) changes with memory the game doesn't mean to read, so
// PCs drift apart. The fix ends the search at the game's controller count:
// with fewer than four controllers it runs exactly as before, instruction for
// instruction. The US and Japanese releases, Smash Remix (+EXTRA) and 19XX.
constexpr uint32_t CoreGameFixSmashControllerScan = 1u << 0;

// Some games smooth the still picture behind a pause menu on the CPU. They have
// the video chip draw the picture's coverage (how much of each pixel an edge
// covers) as a picture, read that, and filter each pixel it doesn't call
// fully covered. With the frame buffer kept out of the game's memory old bytes
// are read there, nearly every pixel is filtered, and the menu opens seconds
// late. The fix fills that picture with "fully covered" (M64CMD_ROM_COVERAGE).
// It goes for any game whose ROM has the render mode that draws coverage, in
// code or display lists, also in Yaz0 files, for the F3DEX2 microcodes. In
// other games nothing changes.
constexpr uint32_t CoreGameFixStandInCoverage = 1u << 1;

// Every fix this version has. A match or replay with any other is refused.
constexpr uint32_t CoreGameFixesAll = CoreGameFixSmashControllerScan | CoreGameFixStandInCoverage;

struct CoreGameFix
{
    // one of the CoreGameFix* bits
    uint32_t Id = 0;
    // where the code it fixes starts in the ROM (.z64 byte order), or the Yaz0
    // file that has it
    uint32_t Offset = 0;
    // its ROM patches, offsets in .z64 byte order, with the bytes each expects;
    // none for stand-in coverage
    std::vector<CoreGameOptionPatch> Patches;
};

// The fixes among `fixes` that have their place in this ROM image (the file's
// bytes, in .z64, .v64 or .n64 order), with their patches. A fix for one game
// is only searched where CoreGameFixesForGameId names it. A fix whose code is
// in the ROM more than once comes once for each copy, stand-in coverage once.
std::vector<CoreGameFix> CoreFindGameFixes(const void* image, size_t size, uint32_t fixes);

// The same for a ROM file (any format the emulator opens). Empty when the
// file can't be read or isn't a cartridge ROM.
std::vector<CoreGameFix> CoreFindGameFixes(const std::filesystem::path& rom, uint32_t fixes);

// The fixes that may have a place in a game with this header's ID: the same
// first filter Smash 64's camera smoothing and volumes use (cartridge ID
// "AL": Super Smash Bros. and hacks that keep its header). Stand-in coverage
// goes by the ROM's contents, not by this. 0 for other games.
uint32_t CoreGameFixesForGameId(const std::string& gameId);

// The fixes this PC turns on offline and asks for in the lobby matches it
// hosts: CoreGameFixesAll, or 0 with SettingsID::Core_GameFixes off.
uint32_t CoreGetGameFixesSetting(void);

// What a match on this ROM file asks for when this PC hosts it: the fixes
// the setting turns on that may have a place in the game (by its cached
// header; for stand-in coverage by the file itself, read once). Every player in
// the match plays with them, whatever their setting.
uint32_t CoreGetHostGameFixes(const std::filesystem::path& rom);

// Stages the fixes the next synced session (lobby match, late join, live
// replay, replay) plays with: its match's, from the pre-match manifest or the
// replay file. 0 until staged, and after a clear. Offline sessions go by the
// setting instead, and Kaillera server and direct games use none.
void CoreSetNetplayGameFixes(uint32_t fixes);
void CoreClearNetplayGameFixes(void);
uint32_t CoreGetNetplayGameFixes(void);

// The game fixes section of the pre-match manifest and a .krec's game fixes
// record ("RMGKFIX1" and a u32 of fix bits, little-endian). A section with a
// fix this version doesn't have is refused, with a message for a replay's
// record when replay is set: playing on without it would drift.
std::string CoreSerializeNetplayGameFixes(uint32_t fixes);
bool CoreDeserializeNetplayGameFixes(const std::string& in, uint32_t& fixes, bool replay = false);

#ifdef CORE_INTERNAL
// CoreOpenRom, with a cartridge open: finds the fixes the open ROM has a place
// for in the bytes it opened (image), before anything patches them. A disk
// (image null) has none.
void CoreFindOpenRomGameFixes(const void* image, size_t size);

// CoreStartEmulation, after the game options patched the ROM and before it
// runs: patches it with the fixes the session plays with (offline: the
// setting's; synced: the staged ones; other netplay: none), each one only
// where the ROM still has the code it expects. Logs each fix it applies.
void CoreApplyGameFixes(bool offline, bool synced);
#endif // CORE_INTERNAL

#endif // CORE_GAMEFIXES_HPP
