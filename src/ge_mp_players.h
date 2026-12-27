// ge_mp_players.h - more than four players in a network match.
//
// The game's tables of players hold four. They live here now, with room for
// kMaxPlayers (native/mp_players_hooks.toml sends the game's own code to them);
// the port's code uses these addresses instead of the original ones.
#pragma once

#include <cstdint>

#include "ge_init.h"  // PPCContext + generated function decls

namespace ge::mp {

// One PC's split screen, and the match the game was made for.
inline constexpr uint32_t kClassicPlayers = 4;
// A network match. Eight is what fits the game: several masks and messages keep
// one bit per player in a byte.
inline constexpr uint32_t kMaxPlayers = 8;

// The tables, in 14 KB of the game's own data area that nothing uses.
inline constexpr uint32_t kPlayerTable = 0x830CC800u;    // player struct pointers (was 0x82F1FA98)
inline constexpr uint32_t kCharacters = 0x830CC820u;     // chosen character, -1 = own number (was 0x8272B3EC)
inline constexpr uint32_t kWishedCharacters = 0x830CC840u;  // 0x40 = none (was 0x8272B3FC)
inline constexpr uint32_t kHandicaps = 0x830CC860u;      // 5 = normal (was 0x8272B40C)
inline constexpr uint32_t kPlayerOrder = 0x830CC880u;    // the frame's order (was 0x82F1FC78)
inline constexpr uint32_t kMessageTimes = 0x830CC8A0u;   // (was 0x82F1F448, five entries)
inline constexpr uint32_t kPlayerStats = 0x830CC900u;    // 112 bytes each (was 0x82F1FAB0)
inline constexpr uint32_t kMessageTexts = 0x830CCC80u;   // 101 letters each (was 0x82F1F480, five entries)
inline constexpr uint32_t kItemFlagsA = 0x830CD2E0u;     // one byte each (was 0x830878A4)
inline constexpr uint32_t kItemFlagsB = 0x830CD2E8u;     // one byte each (was 0x830878A8)
inline constexpr uint32_t kTimersSent = 0x830CD300u;     // (was 0x830878AC)
inline constexpr uint32_t kTimers = 0x830CD320u;         // seconds, float (was 0x830878BC)
inline constexpr uint32_t kTimerTimes = 0x830CD340u;     // (was 0x830878CC)
inline constexpr uint32_t kFavourites = 0x830CD360u;     // two weapons each (was 0x82F60F70)
inline constexpr uint32_t kSlotsUsed = 0x830CD3A0u;      // scratch of sub_82158208
inline constexpr uint32_t kResults = 0x830CD400u;        // scratch of the medals (sub_82139AD8)
inline constexpr uint32_t kSendOrder = 0x830CD600u;      // the other PCs in the order they are served (sub_8214C700)
inline constexpr uint32_t kClearAreas = 0x830CD700u;     // 16 bytes each, scratch of sub_8209A090
inline constexpr uint32_t kTablesEnd = 0x830CD800u;
inline constexpr uint32_t kStatsSize = 112;

// Fills the tables from the game's own (their starting values) the first time.
void EnsureTables(uint8_t* base);

// The game's player count and per-frame order (sub_820C9AF0, sub_820C9FC8),
// for up to kMaxPlayers.
uint32_t PlayerCount(uint8_t* base);
void ShuffleOrder(PPCContext& ctx, uint8_t* base);

// A large match: a System Link match made for more than kClassicPlayers. The
// host decides while it is alone in the lobby. Everything the network sends in
// it has room for eight players; in any other match every byte is the original
// one, so those still work with older versions. Older versions see a large
// match as one of a newer version and stay out.
bool Large();
// A large match: more start points than the map's own (ge_mp_spawns.cpp).
void AddStartPoints(PPCContext& ctx, uint8_t* base);

// Each controller poll: the largest number the "Max Players" row offers.
void MenuTick(uint8_t* base, bool coop);

// The most players the level chosen on the host's page suits, when the host's
// limit is over it (it is only advice); 0: nothing to say.
uint32_t SuggestedPlayers(uint8_t* base);

// The lobby's name tabs in a large match, in menu units: four rows.
inline constexpr float kTabRow = 12.5f, kTabUp = 6.0f, kTabHeight = 11.0f, kTabPicture = 13.0f;

// The player's kills of a player, in either kind of match.
uint32_t Kills(uint8_t* base, uint32_t killer, uint32_t victim);

}  // namespace ge::mp
