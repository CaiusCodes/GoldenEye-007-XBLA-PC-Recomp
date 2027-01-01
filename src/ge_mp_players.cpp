// ge_mp_players.cpp
//
// More than four players in a network match.
//
// The network layer of the game has room for 36 players; the four are in the
// game around it: tables with four entries, two and three bit fields in the
// synced state, and pages laid out for four. Split screen stays at four.
//
// 1. The tables are in a larger place (ge_mp_players.h). Every place in the
//    game's code that works out one of their addresses is hooked
//    (native/mp_players_hooks.toml) and gets the new address, always, so a
//    match of four runs the same code as a match of eight.

#include "ge_mp_players.h"

#include "ge_coop.h"  // GuestFrame

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <utility>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>

namespace {

inline uint32_t LD32(uint8_t* b, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, b + a, 4);
  return __builtin_bswap32(v);
}
inline void ST32(uint8_t* b, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(b + a, &v, 4);
}
inline uint8_t* Base() { return REX_KERNEL_MEMORY()->virtual_membase(); }

struct Table {
  uint32_t from, size, to;
};
constexpr Table kTables[] = {
    {0x82F1FA98u, 16, ge::mp::kPlayerTable},      {0x82F1FAB0u, 4 * 112, ge::mp::kPlayerStats},
    {0x82F1FC78u, 16, ge::mp::kPlayerOrder},      {0x8272B3ECu, 16, ge::mp::kCharacters},
    {0x8272B3FCu, 16, ge::mp::kWishedCharacters}, {0x8272B40Cu, 16, ge::mp::kHandicaps},
    {0x82F1F448u, 20, ge::mp::kMessageTimes},     {0x82F1F480u, 5 * 202, ge::mp::kMessageTexts},
    {0x82F60F70u, 32, ge::mp::kFavourites},
};

std::atomic<bool> g_ready{false};

}  // namespace

namespace ge::mp {

void EnsureTables(uint8_t* base) {
  if (g_ready.load(std::memory_order_acquire)) return;
  for (uint32_t a = kPlayerTable; a < kTablesEnd; a += 4) {
    if (LD32(base, a) == 0) continue;
    REXLOG_ERROR("GEMP: the players' table area is in use at {:08X}", a);
    break;
  }
  std::memset(base + kPlayerTable, 0, kTablesEnd - kPlayerTable);
  for (const Table& t : kTables) std::memcpy(base + t.to, base + t.from, t.size);
  for (uint32_t i = kClassicPlayers; i < kMaxPlayers; ++i) {
    for (uint32_t t : {kCharacters, kWishedCharacters, kHandicaps}) ST32(base, t + 4 * i, LD32(base, t));
    std::memcpy(base + kPlayerStats + kStatsSize * i, base + kPlayerStats, kStatsSize);
    std::memcpy(base + kFavourites + 8 * i, base + kFavourites, 8);
  }
  ST32(base, 0x82F1FC74u, kPlayerStats);  // the current player's statistics
  g_ready.store(true, std::memory_order_release);
}

uint32_t PlayerCount(uint8_t* base) {
  EnsureTables(base);
  uint32_t n = 0;
  for (uint32_t i = 0; i < kMaxPlayers; ++i) n += LD32(base, kPlayerTable + 4 * i) != 0;
  return n;
}

}  // namespace ge::mp

using namespace ge::mp;

// A table's address, just worked out by the game.
void ge_mp_table(PPCRegister& r) {
  if (!g_ready.load(std::memory_order_acquire)) EnsureTables(Base());
  for (const Table& t : kTables) {
    if (r.u32 - t.from < t.size) {
      r.u64 = t.to + (r.u32 - t.from);
      return;
    }
  }
}
// The players' table where sub_820CB848 (a stage's players) empties it: it
// clears four entries itself.
void ge_mp_table_clear(PPCRegister& r) {
  ge_mp_table(r);
  uint8_t* base = Base();
  for (uint32_t i = kClassicPlayers; i < kMaxPlayers; ++i) ST32(base, r.u32 + 4 * i, 0);
}
// r11 is the upper half of the address, the instruction adds the lower half.
void ge_mp_first_character(PPCRegister& r11) {
  EnsureTables(Base());
  r11.u64 = kCharacters + 19476u;
}
void ge_mp_first_handicap(PPCRegister& r11) {
  EnsureTables(Base());
  r11.u64 = kHandicaps + 19444u;
}
void ge_mp_stats_end(PPCRegister& r) { r.u64 = r.u32 + (kMaxPlayers - kClassicPlayers) * kStatsSize; }
void ge_mp_words_end(PPCRegister& r) { r.u64 = r.u32 + (kMaxPlayers - kClassicPlayers) * 4; }
bool ge_mp_is_player_index(PPCRegister& r3) { return r3.u32 < kMaxPlayers; }

// Sets a flag on every player's body; the game has the four written out.
extern "C" REX_FUNC(sub_820CA888) {
  EnsureTables(base);
  for (uint32_t i = 0; i < kMaxPlayers; ++i) {
    const uint32_t player = LD32(base, kPlayerTable + 4 * i);
    const uint32_t prop = player != 0 ? LD32(base, player + 428) : 0;
    const uint32_t body = prop != 0 ? LD32(base, prop + 8) : 0;
    if (body != 0) ST32(base, body + 20, LD32(base, body + 20) | 0x20000000u);
  }
}

// ============================================================ large match ===
// What a large match changes, all of it switched by g_large:
//
//  - The synced numbers' ranges (their descriptors are static): a player's
//    number and place, the match's player limit and its team bits.
//  - The network players' numbers and characters (sub_820FFC30), the first free
//    number (sub_82158208).
//  - Kills. A player's kills of each other player are four synced 32-bit
//    numbers. In a large match each holds two counts: the lower half player n,
//    the upper half player n + 4.
//  - An item's id holds its player in its lowest two bits, now three.
//  - A projectile message's player has two bits, now three; an object's owner
//    has two bits in its flags, the third is 0x100000, which nothing uses.
//  - The golden gun's / flag's times: two in each of the four synced numbers.
//  - The version in the "here is a match" answer, so that a PC that does not
//    know large matches stays out (it says the match has a newer version).
namespace {

constexpr uint32_t kGameVersion = 0x8307C844u;
constexpr uint32_t kLargeVersion = 0x01000000u;  // added to the game's version in the answer
constexpr uint32_t kSessionState = 0x8307C848u;  // 0 = none
constexpr uint32_t kMatchMax = 0x82F61080u;
constexpr uint32_t kMatchScenario = 0x82F61084u;
constexpr uint32_t kScenarioTable = 0x8272B554u;  // text (16 bit), least players, most players
constexpr uint32_t kIteratorVtable = 0x820039A4u;

struct Range {
  uint32_t at;
  uint8_t max[2], bits[2];  // original, large
};
constexpr Range kRanges[] = {
    {0x83078E70u, {3, 7}, {2, 3}},      // a player's number (player + 1336)
    {0x83079008u, {4, 8}, {3, 4}},      // its place when out (player + 1856)
    {0x83077454u, {4, 8}, {2, 3}},      // the match's player limit (session + 1100), from 1
    {0x830773F8u, {15, 255}, {4, 8}},   // each player's team (session + 932)
};

std::atomic<bool> g_large{false};
bool g_joined = false;  // this PC was in somebody else's match
uint32_t g_item_count[2][kMaxPlayers] = {};

inline PPCContext* Ctx() { return rex::runtime::ThreadState::Get()->context(); }

void SetLarge(uint8_t* base, bool large) {
  if (g_large.load() == large) return;
  for (const Range& r : kRanges) {
    if (base[r.at + 28 + 1] != r.max[!large] || LD32(base, r.at + 32) != r.bits[!large]) {
      REXLOG_ERROR("GEMP: the range at {:08X} is {}..{} in {} bits, not the expected one", r.at, base[r.at + 28],
                   base[r.at + 29], LD32(base, r.at + 32));
      return;
    }
  }
  for (const Range& r : kRanges) {
    base[r.at + 29] = r.max[large];
    ST32(base, r.at + 32, r.bits[large]);
  }
  std::memset(g_item_count, 0, sizeof g_item_count);
  g_large.store(large);
  REXLOG_INFO("GEMP: {} match", large ? "large (up to 8 players)" : "original (up to 4 players)");
}

// The network's players, in its list's order. Call inside a GuestFrame.
int NetPlayers(PPCContext& ctx, uint8_t* base, uint32_t frame_args, uint32_t which, uint32_t* out, int room) {
  const uint32_t it = frame_args;
  ST32(base, it, kIteratorVtable);
  ctx.r3.u64 = it;
  ctx.r4.u64 = which;  // 0 = all, 1 = the other PCs', 2 = this PC's
  ctx.r5.u64 = 0;
  ctx.r6.u64 = 2;
  sub_8216C178(ctx, base);
  int n = 0;
  while (LD32(base, it + 12) != 0 && LD32(base, it + 12) != LD32(base, it + 16) && n < room) {
    out[n++] = LD32(base, it + 12);
    ctx.r3.u64 = it;
    sub_8216C2A8(ctx, base);
  }
  return n;
}

uint32_t ReadVar(PPCContext& ctx, uint8_t* base, uint32_t var) {
  ctx.r3.u64 = var;
  ctx.ctr.u64 = LD32(base, LD32(base, var) + 24);
  REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);
  return ctx.r3.u32;
}
void WriteByteVar(PPCContext& ctx, uint8_t* base, uint32_t var, uint32_t value) {
  ctx.r3.u64 = var;
  ctx.r4.u64 = value;
  sub_82177218(ctx, base);
}

// Scenarios with places for more than four: not the two with fixed teams.
constexpr bool LargeScenario(uint32_t s) { return s < 5; }

uint32_t SumKillsOf(uint8_t* base, uint32_t victim, uint32_t count) {
  uint32_t n = 0;
  for (uint32_t k = 0; k < count && k < kMaxPlayers; ++k) n += Kills(base, k, victim);
  return n;
}
uint32_t PlayersAlive(uint8_t* base, uint32_t count) {
  uint32_t alive = 0;
  for (uint32_t i = 0; i < count && i < kMaxPlayers; ++i) {
    const uint32_t p = LD32(base, kPlayerTable + 4 * i);
    alive += p != 0 && LD32(base, p + 480) == 0;
  }
  return alive;
}
// You Only Live Twice: a player waiting for the second life is still in.
uint32_t PlayersIn(uint8_t* base, uint32_t count) {
  uint32_t in = 0;
  for (uint32_t i = 0; i < count && i < kMaxPlayers; ++i) {
    in += LD32(base, kPlayerTable + 4 * i) != 0 && SumKillsOf(base, i, count) < 2;
  }
  return in;
}
inline uint32_t KillWord(uint32_t killer, uint32_t victim) {
  return kPlayerStats + kStatsSize * killer + 36 + 4 * (victim & 3);
}

}  // namespace

namespace ge::mp {

bool Large() { return g_large.load(std::memory_order_relaxed); }

uint32_t Kills(uint8_t* base, uint32_t killer, uint32_t victim) {
  if (!Large()) return LD32(base, KillWord(killer, victim));
  const uint32_t word = LD32(base, KillWord(killer, victim));
  return victim < 4 ? word & 0xFFFF : word >> 16;
}

void ShuffleOrder(PPCContext& ctx, uint8_t* base) {
  // sub_820C9FC8's shuffle: each place swapped with one after it.
  for (uint32_t i = 0; i < kMaxPlayers; ++i) ST32(base, kPlayerOrder + 4 * i, i);
  for (uint32_t i = 0; i < kMaxPlayers; ++i) {
    sub_8238CE40(ctx, base);
    const uint32_t low = ctx.r3.u32 & 1;
    sub_8238CE40(ctx, base);
    const uint32_t j = i + (ctx.r3.u32 * 2 + low) % (kMaxPlayers - i);
    const uint32_t a = LD32(base, kPlayerOrder + 4 * i);
    ST32(base, kPlayerOrder + 4 * i, LD32(base, kPlayerOrder + 4 * j));
    ST32(base, kPlayerOrder + 4 * j, a);
  }
}

void MenuTick(uint8_t* base, bool coop) {
  if (LD32(base, kSessionState) == 0) {
    SetLarge(base, false);
    // The limit of a match this PC joined was not its own choice.
    if (g_joined) ST32(base, kMatchMax, kClassicPlayers);
    g_joined = false;
  }
  // The scenarios' most players, as the settings pages and the lobby's "enough
  // players" read them. Split screen and co-op keep four, and so does a match
  // somebody has joined as a small one. In a large match it is eight on every PC:
  // the guests' READY tab needs it, and one of them can become the host.
  const bool host = LD32(base, kSessionState) != 0 && !g_joined;
  const bool large = Large() || (host && LD32(base, 0x82F6107Cu) <= 1);
  const uint8_t most = large && !coop ? kMaxPlayers : kClassicPlayers;
  for (uint32_t s = 0; LargeScenario(s); ++s) base[kScenarioTable + 4 * s + 3] = most;
}

// From the floor within 1,000 units of the map's start points and pick-ups:
// 10.6 million square units on Complex, the smallest, to 28.8 on Depot. A
// player gets 2.5 million, about what each of four has on Complex.
uint32_t SuggestedPlayers(uint8_t* base) {
  const uint32_t limit = LD32(base, kMatchMax), level = LD32(base, 0x8272B41Cu);
  if (limit <= kClassicPlayers || limit > kMaxPlayers || level > 32) return 0;
  uint32_t suits = kMaxPlayers;
  switch (LD32(base, 0x8272B918u + 24 * level + 8)) {  // its stage
    case 24: case 31: case 34: suits = kClassicPlayers; break;  // Archives, Complex, Facility
    case 33: case 39: case 50: suits = 6; break;                // Dam, Caverns, Caves
    default: break;
  }
  return limit > suits ? suits : 0;
}

}  // namespace ge::mp

// --- the match's kind -------------------------------------------------------

// The version, for the "here is a match" answer (sub_8215EFA0) only.
extern "C" REX_FUNC(sub_8215F9D0) {
  const uint32_t lr = static_cast<uint32_t>(ctx.lr);
  __imp__sub_8215F9D0(ctx, base);
  if (lr == 0x8215F008u && Large()) ctx.r3.u64 = ctx.r3.u32 + kLargeVersion;
}

// Joining a match (r6 = its version).
extern "C" REX_FUNC(sub_82164120) {
  const uint32_t own = LD32(base, kGameVersion);
  const bool large = ctx.r6.u32 == own + kLargeVersion;
  if (large) ctx.r6.u64 = own;
  if (ctx.r6.u32 == own) SetLarge(base, large);
  __imp__sub_82164120(ctx, base);
  g_joined = LD32(base, kSessionState) != 0;
}

// Another scenario: the limit stays, unless the new one has fixed teams. (The
// game moves it to the new scenario's most when it was the old one's.)
namespace {
void KeepLimit(uint8_t* base, uint32_t limit, uint32_t scenario) {
  const uint32_t now = LD32(base, kMatchMax), s = LD32(base, kMatchScenario);
  if (s == scenario || s >= 7) return;
  const uint32_t most = base[kScenarioTable + 4 * s + 3];
  // (The game leaves the limit alone for "All vs 1".)
  if (now > kClassicPlayers && (limit <= kClassicPlayers || !LargeScenario(s))) ST32(base, kMatchMax, kClassicPlayers);
  if (LargeScenario(s) && limit > kClassicPlayers && limit <= most) ST32(base, kMatchMax, limit);
}
}  // namespace
extern "C" REX_FUNC(sub_820F6680) {
  const uint32_t limit = LD32(base, kMatchMax), scenario = LD32(base, kMatchScenario);
  __imp__sub_820F6680(ctx, base);
  KeepLimit(base, limit, scenario);
}
namespace ge {
void ScenarioListUpdate(PPCContext& ctx, uint8_t* base, void (*game_update)(PPCContext&, uint8_t*));  // ge_native_menu.cpp
}
extern "C" REX_FUNC(sub_82104AD0) {
  ge::ScenarioListUpdate(ctx, base, [](PPCContext& c, uint8_t* b) {
    const uint32_t limit = LD32(b, kMatchMax), scenario = LD32(b, kMatchScenario);
    __imp__sub_82104AD0(c, b);
    KeepLimit(b, limit, scenario);
  });
}
// "Max Players: 8" on the host's page as "5/8", how many are in: a System Link
// lobby only, split screen keeps the number.
void ge_mp_max_players_text(PPCRegister& r1) {
  uint8_t* base = Base();
  const uint32_t now = LD32(base, 0x82F6107Cu), most = LD32(base, kMatchMax);
  if (LD32(base, kSessionState) == 0 || now == 0 || now > 9 || most > 9) return;
  uint8_t* text = base + r1.u32 + 136;  // two bytes a letter
  const char letters[] = {static_cast<char>('0' + now), '/', static_cast<char>('0' + most), 0};
  for (int i = 0; i < 4; ++i) text[2 * i] = 0, text[2 * i + 1] = static_cast<uint8_t>(letters[i]);
}

// The "Max Players" row stores its next value: past four, 6 and 8.
void ge_mp_next_limit(PPCRegister& r11) {
  if (r11.u32 > kClassicPlayers) r11.u64 = r11.u32 <= 6 ? 6 : kMaxPlayers;
}

// --- the lobby --------------------------------------------------------------

// The host's part of the lobby's sync (sub_820FFC30), before anything is sent.
// The kind of match follows the limit while nobody else is in. True: done, on
// to the settings.
bool ge_mp_lobby_players() {
  uint8_t* base = Base();
  PPCContext* c = Ctx();
  bool done = false;
  {
    ge::coop::GuestFrame frame(*c);
    uint32_t players[16];
    if (NetPlayers(*c, base, frame.args, 1, players, 1) == 0) SetLarge(base, LD32(base, kMatchMax) > kClassicPlayers);
    if (Large()) {
      done = true;
      const int n = NetPlayers(*c, base, frame.args, 0, players, kMaxPlayers);
      uint8_t shown[kMaxPlayers], wished[kMaxPlayers];
      for (int i = 0; i < n; ++i) {
        WriteByteVar(*c, base, players[i] + 1336, static_cast<uint32_t>(i));
        shown[i] = static_cast<uint8_t>(ReadVar(*c, base, players[i] + 1960));
        wished[i] = static_cast<uint8_t>(ReadVar(*c, base, players[i] + 2012));
      }
      // As the game does it for four: a wish is granted unless somebody has that
      // character by wish; of two alike, the one that did not wish it moves on.
      for (int i = 0; i < n; ++i) {
        if (wished[i] != 64 && wished[i] != shown[i]) {
          bool taken = false;
          for (int j = 0; j < n; ++j) taken |= shown[j] == wished[i] && wished[j] == wished[i];
          if (!taken) {
            shown[i] = wished[i];
            WriteByteVar(*c, base, players[i] + 1960, shown[i]);
          }
        }
        for (int a = 0; a < n; ++a) {
          for (int b = 0; b < n; ++b) {
            if (a == b || shown[a] != shown[b]) continue;
            const int moves = wished[b] == shown[b] ? a : b;
            uint8_t free = 0;
            for (int j = 0; j < n; ++j) {
              if (shown[j] == free) ++free, j = -1;
            }
            shown[moves] = free;
            WriteByteVar(*c, base, players[moves] + 1960, free);
          }
        }
      }
    }
  }
  return done;
}

// The players' teams as one bit each: sent (r10), received (r3).
void ge_mp_team_bits(PPCRegister& r10) {
  if (!Large()) return;
  uint8_t* base = Base();
  uint32_t bits = 0;
  for (uint32_t i = 0; i < kMaxPlayers; ++i) bits |= (base[kPlayerStats + kStatsSize * i + 105] != 0 ? 1u : 0u) << i;
  r10.u64 = bits;
}
void ge_mp_team_bits_read(PPCRegister& r3) {
  if (!Large()) return;
  uint8_t* base = Base();
  for (uint32_t i = 4; i < kMaxPlayers; ++i) base[kPlayerStats + kStatsSize * i + 105] = (r3.u32 >> i) & 1;
}

// The first free number for a player (sub_82158208): the numbers in use go in
// a table with more room.
void ge_mp_slots_clear() { std::memset(Base() + kSlotsUsed, 0, 64); }
void ge_mp_slots(PPCRegister& r10, PPCRegister& r11) {
  r10.u64 = r11.u32 < 16 ? kSlotsUsed : kSlotsUsed + 60 - 4 * r11.u32;
}
void ge_mp_first_free(PPCRegister& r28) {
  uint8_t* base = Base();
  const uint32_t room = Large() ? kMaxPlayers : kClassicPlayers;
  r28.s64 = -1;
  for (uint32_t i = 0; i < room; ++i) {
    if (LD32(base, kSlotsUsed + 4 * i) != 0) continue;
    r28.u64 = i;
    break;
  }
}

// --- kills ------------------------------------------------------------------

// sub_820BED38, a player killed (r27 by whom, r30 who). True: counted here.
bool ge_mp_count_kill(PPCRegister& r27, PPCRegister& r30) {
  if (!Large()) return false;
  uint8_t* base = Base();
  const uint32_t at = KillWord(r27.u32, r30.u32);
  ST32(base, at, LD32(base, at) + (r30.u32 < 4 ? 1u : 0x10000u));
  return true;
}
// Same, sending the count (r31 = the killer's network player).
bool ge_mp_send_kill(PPCRegister& r27, PPCRegister& r30, PPCRegister& r31, PPCRegister& r3, PPCRegister& r4) {
  if (!Large()) return false;
  r3.u64 = r31.u32 + 1648 + 52 * (r30.u32 & 3);
  r4.u64 = LD32(Base(), KillWord(r27.u32, r30.u32));
  return true;
}
// How often a player was killed: count of players, who, the result.
bool ge_mp_deaths(PPCRegister& count, PPCRegister& who, PPCRegister& sum) {
  if (!Large()) return false;
  sum.u64 = SumKillsOf(Base(), who.u32, count.u32);
  return true;
}
// Same plus the players that are alive; r6 / r5 = 4 * who or the address of its count.
bool ge_mp_deaths_out_a(PPCRegister& r6, PPCRegister& r3, PPCRegister& r5, PPCRegister& r8) {
  if (!Large()) return false;
  r8.u64 = SumKillsOf(Base(), r6.u32 / 4, r3.u32);
  r5.u64 = PlayersAlive(Base(), r3.u32);
  return true;
}
// The host's, over the network, in matches of every size. The game counted the
// living, so players out while others waited to come back shared a place.
bool ge_mp_deaths_out_b(PPCRegister& r5, PPCRegister& r3, PPCRegister& r6, PPCRegister& r8) {
  r8.u64 = SumKillsOf(Base(), (r5.u32 - (kPlayerStats + 36)) / 4, r3.u32);
  r6.u64 = PlayersIn(Base(), r3.u32);
  return true;
}
// sub_820CAAA8, "is this player out" (r31 = 4 * who, r3 = players). True: out.
bool ge_mp_is_out(PPCRegister& r31, PPCRegister& r3) {
  return Large() && SumKillsOf(Base(), r31.u32 / 4, r3.u32) >= 2;
}
bool ge_mp_is_large() { return Large(); }
// sub_8217FF98: one killer's count (r11 the killer, r30 who).
bool ge_mp_kills_of(PPCRegister& r11, PPCRegister& r30, PPCRegister& r3, PPCRegister& r1) {
  if (!Large()) return false;
  r3.u64 = r1.u32 + 112;  // the iterator, for the call after the skipped code
  r11.u64 = Kills(Base(), r11.u32 & 7, r30.u32);
  return true;
}

// --- items and projectiles --------------------------------------------------

namespace {
uint32_t NextItem(int kind, uint32_t player) {
  uint32_t& n = g_item_count[kind][player & 7];
  const uint32_t now = n;
  n = n + 1 >= 500 ? 0 : n + 1;  // the ids stay as small as the game's (1000 per player, two bits)
  return now;
}
}  // namespace
extern "C" REX_FUNC(sub_8217EEA8) {
  if (!Large()) return __imp__sub_8217EEA8(ctx, base);
  const uint32_t player = ctx.r3.u32 & 7, flag = (ctx.r4.u32 & 0xFF) != 0;
  ctx.r3.u64 = (NextItem(0, player) * 2 | flag) * 8 | player;
}
extern "C" REX_FUNC(sub_8217EF18) {
  if (!Large()) return __imp__sub_8217EF18(ctx, base);
  const uint32_t player = ctx.r3.u32 & 7;
  ctx.r3.u64 = NextItem(1, player) * 8 | player;
}
extern "C" REX_FUNC(sub_8217EE88) {
  __imp__sub_8217EE88(ctx, base);
  std::memset(g_item_count[0], 0, sizeof g_item_count[0]);
}
extern "C" REX_FUNC(sub_8217EEF8) {
  __imp__sub_8217EEF8(ctx, base);
  std::memset(g_item_count[1], 0, sizeof g_item_count[1]);
}
void ge_mp_item_player(PPCRegister& r11, PPCRegister& r30) {  // 4 * the player in an id
  if (Large()) r11.u64 = 4 * (r30.u32 & 7);
}
void ge_mp_three_bits(PPCRegister& r) {
  if (Large()) r.u64 = 3;
}

// The special items of players that have left (sub_8217DA18, on the host):
// dropped for them once their player is gone.
extern "C" REX_FUNC(sub_8217DA18) {
  EnsureTables(base);
  ge::coop::GuestFrame frame(ctx);
  sub_8215FCA8(ctx, base);
  if (ctx.r3.u32 == 0 || LD32(base, kSessionState) != 4) return;
  for (uint32_t i = 0; i < kMaxPlayers; ++i) {
    const uint32_t id = i | (Large() ? 8u : 4u);
    for (const auto& [flags, item] : {std::pair{kItemFlagsA, 88u}, std::pair{kItemFlagsB, 19u}}) {
      if (base[flags + i] == 0) continue;
      ctx.r3.u64 = i;
      sub_82159590(ctx, base);
      if (ctx.r3.u32 != 0) continue;
      ctx.r3.u64 = id;
      ctx.r4.u64 = item;
      sub_820E34E0(ctx, base);
      ctx.r3.u64 = id;
      ctx.r4.u64 = item;
      sub_8215DAB8(ctx, base);
      base[flags + i] = 0;
    }
  }
}
void ge_mp_item_flags_b(PPCRegister& r29) { r29.u64 = kItemFlagsB; }
void ge_mp_item_flags_a(PPCRegister& r11) { r11.u64 = kItemFlagsA; }

// An object's owner in its flags: bits 17 and 18, the third one is 0x100000.
// bits = the two (value << 17), flags = the object's others.
void ge_mp_owner_set(PPCRegister& bits, PPCRegister& flags, PPCRegister& owner) {
  flags.u64 = flags.u32 & ~0x100000u;
  if (owner.u32 < kMaxPlayers) bits.u64 = (owner.u32 & 3) << 17 | (owner.u32 & 4) << 18;
}
void ge_mp_owner_get(PPCRegister& owner, PPCRegister& flags) { owner.u64 |= (flags.u32 >> 18) & 4; }
void ge_mp_owner_get_object(PPCRegister& owner, PPCRegister& object) {
  owner.u64 |= (LD32(Base(), object.u32 + 100) >> 18) & 4;
}

// --- times with the golden gun / the flag -----------------------------------

void ge_mp_timers_sent(PPCRegister& r) { r.u64 = kTimersSent; }
void ge_mp_timers(PPCRegister& r) { r.u64 = kTimers; }
void ge_mp_timer_times(PPCRegister& r) { r.u64 = kTimerTimes; }
extern "C" REX_FUNC(sub_8217E038) {
  __imp__sub_8217E038(ctx, base);
  EnsureTables(base);
  std::memset(base + kTimersSent, 0, kFavourites - kTimersSent);
}
// The host sends a time (r4 = milliseconds, r10 = 52 * who, r30 = who): two in
// one number, each in 32 ms steps, 34 minutes at most.
void ge_mp_timer_send(PPCRegister& r4, PPCRegister& r10, PPCRegister& r30) {
  if (!Large()) return;
  uint8_t* base = Base();
  const uint32_t pair = r30.u32 & 3;
  auto packed = [&](uint32_t who) { return std::min<uint32_t>(LD32(base, kTimersSent + 4 * who) >> 5, 0xFFFF); };
  r4.u64 = packed(pair) | packed(pair + 4) << 16;
  r10.u64 = 52 * pair;
}
// The others read them, one player after the other (r31 = 4 * who).
void ge_mp_timer_var(PPCRegister& r3, PPCRegister& r31) {
  if (r31.u32 >= 16) r3.u64 = r3.u32 - 208;
}
void ge_mp_timer_value(PPCRegister& r3, PPCRegister& r31) {
  if (Large()) r3.u64 = (r31.u32 < 16 ? r3.u32 & 0xFFFF : r3.u32 >> 16) << 5;
}
void ge_mp_timer_end(PPCRegister& r9) {
  if (Large()) r9.u64 = r9.u32 + 4 * kStatsSize;
}

// Guards' sight and a player's own shots leave out one player each by a bit in
// a mask (sub_820D24C8: 1 << (count + 20)); there are bits for four.
void ge_mp_mask_count(PPCRegister& r11) {
  if (r11.u32 > 24) r11.u64 = 24;
}

// ============================================ scores, results and medals ===
// The game keeps these in registers and stack arrays for four. In a large match
// they are worked out here, by the same rules.
namespace {

inline float LDF(uint8_t* b, uint32_t a) { return std::bit_cast<float>(LD32(b, a)); }

int32_t Score(PPCContext& ctx, uint8_t* base, uint32_t player) {
  ctx.r3.u64 = player;
  sub_8213A720(ctx, base);
  return ctx.r3.s32;
}

// One player's line of the medal table (56 bytes from kResults).
constexpr uint32_t kResultSize = 56;
inline uint32_t Result(uint32_t player, uint32_t field) { return kResults + kResultSize * player + field; }

// sub_821396D8, 82139798, 82139858, 82139948: the player with the most or the
// least; of two alike the later one half of the time.
template <typename Get>
uint32_t Pick(PPCContext& ctx, uint8_t* base, uint32_t count, bool most, Get get) {
  uint32_t best = 0;
  for (uint32_t i = 1; i < count; ++i) {
    const auto a = get(i), b = get(best);
    if (most ? a > b : a < b) {
      best = i;
    } else if (a == b) {
      sub_8238CE40(ctx, base);
      const uint32_t coin = ctx.r3.u32 & 1;
      sub_8238CE40(ctx, base);
      if (coin) best = i;
    }
  }
  return best;
}

}  // namespace

// The player's side in the two team scenarios (at most four play them, but the
// match may have been made for more before one was chosen).
inline uint32_t Side(uint8_t* base, uint32_t player) { return base[kPlayerStats + kStatsSize * player + 105]; }

// A player's score.
extern "C" REX_FUNC(sub_8213A720) {
  if (!Large()) return __imp__sub_8213A720(ctx, base);
  const uint32_t me = ctx.r3.u32, count = PlayerCount(base), scenario = LD32(base, kMatchScenario);
  const uint32_t stats = kPlayerStats + kStatsSize * me;
  int32_t score = 0;
  if (scenario == 1) {
    score = std::max<int32_t>(0, static_cast<int32_t>(count) - base[stats + 104]);
  } else if (scenario == 2) {
    score = static_cast<int32_t>(LD32(base, stats + 96));
  } else if (scenario == 5 || scenario == 6) {  // the side's: others killed less its own
    for (uint32_t k = 0; k < count; ++k) {
      if (Side(base, k) != Side(base, me)) continue;
      for (uint32_t v = 0; v < count; ++v) {
        const int32_t n = static_cast<int32_t>(Kills(base, k, v));
        score += Side(base, v) == Side(base, me) ? -n : n;
      }
    }
  } else {
    for (uint32_t v = 0; v < kMaxPlayers; ++v) {
      const int32_t n = static_cast<int32_t>(Kills(base, me, v));
      score += v == me ? -n : n;
    }
    score += (static_cast<int32_t>(count) - 2) * static_cast<int32_t>(LD32(base, stats + 32));
  }
  ctx.r3.s64 = score;
}

// A player's place as text ("1st" to "8th"; r3 = text, r4 = letters, r5 = who).
extern "C" REX_FUNC(sub_8213A8A8) {
  if (!Large()) return __imp__sub_8213A8A8(ctx, base);
  const uint32_t text = ctx.r3.u32, room = ctx.r4.u32, me = ctx.r5.u32, count = PlayerCount(base);
  ge::coop::GuestFrame frame(ctx);
  const int32_t mine = Score(ctx, base, me);
  uint32_t place = 0;
  for (uint32_t i = 0; i < count; ++i) place += Score(ctx, base, i) > mine;
  // The game's own words, "Rank: 1st" to "Rank: 4th" in the player's language.
  // It has none after them: the fourth's with another number.
  constexpr uint32_t kPlaces[] = {40977, 40978, 40979, 40980};
  const uint32_t scenario = LD32(base, kMatchScenario);
  if (place > 1 && (scenario == 5 || scenario == 6)) place = 1;  // there are two sides
  ctx.r3.u64 = kPlaces[std::min(place, 3u)];
  sub_82136AD8(ctx, base);
  ctx.r5.u64 = ctx.r3.u32;
  ctx.r3.u64 = text;
  ctx.r4.u64 = room;
  sub_823EDA88(ctx, base);
  for (uint32_t i = 0; place > 3 && i < room; ++i) {
    uint8_t* letter = base + text + 2 * i;
    if (letter[0] == 0 && letter[1] == 0) break;
    if (letter[0] == 0 && letter[1] == '4') letter[1] = static_cast<uint8_t>('1' + place);
  }
}

// A list of the players with a number each (r3 = the number's draw, r4 r5 = the
// page's corner, r6 = me, r7-r10 = numbers, the stack: the colours of me, my
// side, the others). The caller says which list; the numbers come from here.
extern "C" REX_FUNC(sub_8213ABA0) {
  if (!Large()) return __imp__sub_8213ABA0(ctx, base);
  const uint32_t from = static_cast<uint32_t>(ctx.lr);
  const uint32_t draw = ctx.r3.u32, x = ctx.r4.u32, y = ctx.r5.u32, me = ctx.r6.u32 & 7;
  const uint32_t own = LD32(base, ctx.r1.u32 + 84), side = LD32(base, ctx.r1.u32 + 92),
                 other = LD32(base, ctx.r1.u32 + 100);
  const uint32_t count = std::min(PlayerCount(base), kMaxPlayers);
  ge::coop::GuestFrame frame(ctx);
  int32_t number[kMaxPlayers] = {};
  uint32_t order[kMaxPlayers] = {}, width[kMaxPlayers] = {};
  for (uint32_t i = 0; i < count; ++i) {
    order[i] = i;
    number[i] = from == 0x8213CCDCu   ? static_cast<int32_t>(Kills(base, me, i))
                : from == 0x8213CF5Cu ? static_cast<int32_t>(Kills(base, i, me))
                                      : Score(ctx, base, i);
  }
  std::stable_sort(order, order + count, [&](uint32_t a, uint32_t b) { return number[a] > number[b]; });

  const uint32_t name = frame.args + 0x40, box = frame.args;
  auto put_name = [&](uint32_t i) {
    const uint32_t player = LD32(base, kPlayerTable + 4 * i);
    std::memset(base + name, 0, 36);
    if (player != 0) std::memcpy(base + name, base + player + 8532, 32);
  };
  constexpr uint32_t kLayout = 0x82DEDD00u;
  uint32_t widest = LD32(base, kLayout + 0x20);
  for (uint32_t i = 0; i < count; ++i) {
    put_name(i);
    ctx.r3.u64 = box;
    ctx.r4.u64 = LD32(base, 0x830884C8u);
    ctx.r5.u64 = name;
    ctx.r6.u64 = box + 8;
    ctx.r7.u64 = box + 12;
    ctx.f1.f64 = -1.0;
    sub_8209BD50(ctx, base);
    ctx.r3.u64 = box;
    sub_8209B890(ctx, base);
    width[i] = LD32(base, box + 8);
    widest = std::max(widest, width[i]);
  }
  const uint32_t column = widest + LD32(base, kLayout + 0x18) + LD32(base, kLayout + 0x2C) + x;
  uint32_t row = LD32(base, kLayout + 0x24) - LD32(base, kLayout + 0x28) + y;
  for (uint32_t k = 0; k < count; ++k) {
    const uint32_t i = order[k];
    const bool same = base[kPlayerStats + kStatsSize * i + 105] == base[kPlayerStats + kStatsSize * me + 105];
    const uint32_t colour = i == me ? own : same ? side : other;
    ctx.r3.u64 = column + LD32(base, kLayout + 0x0C);
    ctx.r4.u64 = row;
    ctx.r5.s64 = number[i];
    ctx.r6.u64 = colour;
    ctx.r7.s64 = -1;
    ctx.ctr.u64 = draw;
    REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);
    if ((ctx.r3.u32 & 0xFF) == 0) continue;
    put_name(i);
    ctx.r3.u64 = column - width[i] - LD32(base, kLayout + 0x0C);
    ctx.r4.u64 = row;
    ctx.r5.u64 = name;
    ctx.r6.u64 = colour;
    ctx.r7.u64 = 0;
    ctx.r8.u64 = width[i] > LD32(base, kLayout + 0x1C) ? 8 : 10;
    sub_8213A2D8(ctx, base);
    row += LD32(base, kLayout + 0x10);
  }
}

// The pages' own suicides (r21 = me).
void ge_mp_own_suicides(PPCRegister& r10, PPCRegister& r21) {
  if (Large()) r10.u64 = Kills(Base(), r21.u32 & 7, r21.u32 & 7);
}

// sub_82139AD8, the match's end: the table the medals are picked from.
void ge_mp_results(PPCRegister& r31) {
  if (!Large()) return;
  std::memset(Base() + kResults, 0, kResultSize * kMaxPlayers);
  r31.u64 = kResults + 16;
}
// One player's kills (r28 = who, r31 = its line + 16, r22 = players).
bool ge_mp_result_kills(PPCRegister& r28, PPCRegister& r31, PPCRegister& r22) {
  if (!Large()) return false;
  uint8_t* base = Base();
  uint32_t others = 0;
  for (uint32_t v = 0; v < kMaxPlayers; ++v) others += v == r28.u32 ? 0 : Kills(base, r28.u32, v);
  ST32(base, r31.u32 - 8, others);
  ST32(base, r31.u32 - 4, SumKillsOf(base, r28.u32, r22.u32));
  ST32(base, r31.u32, Kills(base, r28.u32, r28.u32));
  return true;
}
bool ge_mp_medals(PPCRegister& r22) {
  if (!Large()) return false;
  uint8_t* base = Base();
  PPCContext* ctx = Ctx();
  {
    ge::coop::GuestFrame frame(*ctx);
    const uint32_t count = r22.u32;
    auto whole = [&](uint32_t f) { return [=](uint32_t i) { return static_cast<int32_t>(LD32(base, Result(i, f))); }; };
    auto real = [&](uint32_t f) { return [=](uint32_t i) { return LDF(base, Result(i, f)); }; };
    auto give = [&](uint32_t i, uint32_t medal) {
      ST32(base, Result(i, 44), LD32(base, Result(i, 44)) | medal);
    };
    uint32_t i = Pick(*ctx, base, count, true, whole(16));
    if (whole(16)(i) > 0) give(i, 1);
    i = Pick(*ctx, base, count, false, whole(0));
    if (whole(0)(i) < 100) give(i, 2);
    i = Pick(*ctx, base, count, false, real(40));
    if (real(40)(i) <= LDF(base, 0x82000BF4u)) give(i, 4);
    i = Pick(*ctx, base, count, true, real(40));
    if (real(40)(i) > LDF(base, 0x82000AD4u)) give(i, 8);
    i = Pick(*ctx, base, count, true, whole(4));
    if (whole(4)(i) > 0) give(i, 16);
    i = Pick(*ctx, base, count, true, real(20));
    if (real(20)(i) > 0) give(i, 32);
    i = Pick(*ctx, base, count, true, real(24));
    if (real(24)(i) > 0) give(i, 64);
    give(Pick(*ctx, base, count, false, real(24)), 128);
    give(Pick(*ctx, base, count, false, whole(32)), 256);
    i = Pick(*ctx, base, count, true, real(36));
    if (real(36)(i) > LDF(base, 0x82000B88u)) give(i, 512);
    give(Pick(*ctx, base, count, false, whole(28)), 1024);
    i = Pick(*ctx, base, count, true, whole(28));
    if (whole(28)(i) > 0 && (LD32(base, Result(i, 44)) & 1024) == 0) give(i, 2048);
    i = Pick(*ctx, base, count, true, whole(48));
    if (whole(48)(i) > 0) give(i, 8192);
    i = Pick(*ctx, base, count, false, whole(52));
    if (whole(52)(i) > 0) give(i, 4096);
  }
  return true;
}
void ge_mp_result_flags(PPCRegister& r) {
  if (Large()) r.u64 = kResults + 44;
}

// ======================================================= the other PCs ====
// sub_8214C700 sends what changed to the PCs that have waited longest. It sorts
// them in three arrays of four on its stack, and a sixth PC's entry reached the
// place in the PCs' list it walks. In a large match the order is made here.
// (r1 + 112 = the list's place, already at the first; r21 = now.) True: r31 =
// how many, their order in kSendOrder.
bool ge_mp_send_order(PPCRegister& r1, PPCRegister& r21, PPCRegister& r31) {
  if (!Large()) return false;
  uint8_t* base = Base();
  PPCContext* c = Ctx();
  struct Entry {
    uint32_t pc, waited;
    int32_t turn;
  } list[kMaxPlayers];
  uint32_t n = 0;
  const uint32_t it = r1.u32 + 112, now = r21.u32;
  {
    ge::coop::GuestFrame frame(*c);
    while (const uint32_t pc = LD32(base, it + 8)) {
      if ((ReadVar(*c, base, pc + 468) & 0xFF) == 0 && n < kMaxPlayers) {
        list[n++] = {pc, now - LD32(base, pc + 168), static_cast<int32_t>(LD32(base, pc + 172))};
      }
      c->r3.u64 = it;
      sub_82152D08(*c, base);
    }
  }
  std::stable_sort(list, list + n, [](const Entry& a, const Entry& b) {
    return a.waited != b.waited ? a.waited > b.waited : a.turn < b.turn;
  });
  for (uint32_t i = 0; i < n; ++i) ST32(base, kSendOrder + 4 * i, list[i].pc);
  r31.u64 = n;
  return true;
}
void ge_mp_send_list(PPCRegister& r23) {
  if (Large()) r23.u64 = kSendOrder;
}

// sub_8217D318, the match's end: every player's rank and number, from an array
// of four on the stack. (r1 + 96 = the players' list's place, r30 = scenario.)
bool ge_mp_final_ranks(PPCRegister& r30) {
  if (!Large()) return false;
  uint8_t* base = Base();
  PPCContext* c = Ctx();
  const uint32_t scenario = r30.u32;
  ge::coop::GuestFrame frame(*c);
  uint32_t players[kMaxPlayers];
  int32_t score[kMaxPlayers];
  const int n = NetPlayers(*c, base, frame.args, 0, players, kMaxPlayers);
  if (scenario >= 5) return true;
  auto number = [&](int i) { return static_cast<uint32_t>(base[players[i] + 1336 + 12]); };
  for (int i = 0; i < n; ++i) score[i] = Score(*c, base, number(i));
  for (int i = 0; i < n; ++i) {
    int rank = n;  // one less for each better score
    for (int j = 0; j < n; ++j) {
      if (score[j] <= score[i]) continue;
      bool first = true;
      for (int k = 0; k < j; ++k) first &= score[k] != score[j];
      rank -= first;
    }
    ST32(base, players[i] + 852, static_cast<uint32_t>(rank));
    ST32(base, players[i] + 856, number(i));
  }
  return true;
}

// The host's numbers for the other players, on a guest. The game leaves out this
// PC's own, and its place when out comes from the host only: every guest had
// itself first after You Only Live Twice.
extern "C" REX_FUNC(sub_820CA958) {
  __imp__sub_820CA958(ctx, base);
  if (LD32(base, kMatchScenario) != 1) return;
  ge::coop::GuestFrame frame(ctx);
  sub_8215FCA8(ctx, base);
  if (ctx.r3.u32 != 0) return;  // the host
  uint32_t player = 0;
  if (NetPlayers(ctx, base, frame.args, 2, &player, 1) != 1) return;
  const uint32_t who = base[player + 1336 + 12];
  if (who < kMaxPlayers) {
    base[kPlayerStats + kStatsSize * who + 104] = static_cast<uint8_t>(ReadVar(ctx, base, player + 1856));
  }
}

// ======================================================== the name tabs ===
// sub_820F5978 draws the lobby pages' four name tabs, two columns of two. In a
// large match it runs twice, for players 0-3 and 4-7, with lower tabs closer
// together: four rows in the place of two and a bit.
namespace {
uint32_t g_tab_page = 0;
constexpr uint32_t kTabFloats = 0x8272C6C0u;
constexpr uint32_t kTabFloatsSize = 0x50;
}  // namespace

namespace ge { void DrawReadyMarks(PPCContext& ctx, uint8_t* base); }  // ge_native_menu.cpp
extern "C" REX_FUNC(sub_820F5978) {
  g_tab_page = 0;
  if (!Large()) {
    __imp__sub_820F5978(ctx, base);
    ge::DrawReadyMarks(ctx, base);
    return;
  }
  uint8_t kept[kTabFloatsSize];
  std::memcpy(kept, base + kTabFloats, sizeof kept);
  auto set = [&](uint32_t at, float v) { ST32(base, at, std::bit_cast<uint32_t>(v)); };
  auto was = [&](uint32_t at) { return std::bit_cast<float>(LD32(base, at)); };
  const float per_unit = was(0x8272C700u);  // scene units in a menu unit
  const float top = was(0x8272C6F4u), text_y = was(0x8272C704u);
  const PPCContext entry = ctx;
  for (uint32_t page = 0; page < 2; ++page) {
    ctx = entry;
    g_tab_page = page;
    const float down = page * 2 * kTabRow - kTabUp;  // menu units
    set(0x8272C6C0u, -kTabRow * per_unit);
    set(0x8272C6F0u, kTabHeight * per_unit);
    set(0x8272C6ECu, kTabPicture * per_unit);
    set(0x8272C6F4u, top - down * per_unit);
    set(0x8272C704u, text_y + down);
    __imp__sub_820F5978(ctx, base);
  }
  g_tab_page = 0;
  std::memcpy(base + kTabFloats, kept, sizeof kept);
  ge::DrawReadyMarks(ctx, base);
}
// On to the next player (r3 = the list's place, on the stack) without a tab.
bool ge_mp_tab_other_page(PPCRegister& r31, PPCRegister& r3, PPCRegister& r1) {
  if (!Large() || Base()[r31.u32 + 1336 + 12] / 4 == g_tab_page) return false;
  r3.u64 = r1.u32 + 256;
  return true;
}
void ge_mp_tab_number(PPCRegister& r3) {
  if (Large()) r3.u64 = r3.u32 & 3;
}
void ge_mp_tab_all(PPCRegister& r30) {
  if (Large()) r30.u64 = 0;
}
void ge_mp_tab_less(PPCRegister& r11) { r11.s64 = r11.s32 - static_cast<int32_t>(4 * g_tab_page); }
void ge_mp_tab_more(PPCRegister& r11) { r11.u64 = r11.u32 + 4 * g_tab_page; }
void ge_mp_tab_more4(PPCRegister& r11) { r11.u64 = r11.u32 + 16 * g_tab_page; }
void ge_mp_tab_stats(PPCRegister& r11) { r11.u64 = r11.u32 + 4 * kStatsSize * g_tab_page; }

// The tab under the cursor (sub_820EB5E8). True (r3) when it is over the tabs.
extern "C" REX_FUNC(sub_820EB5E8) {
  if (!Large()) return __imp__sub_820EB5E8(ctx, base);
  constexpr uint32_t kHovered = 0x8272B368u;
  constexpr float kTop = 45.0f;  // the rows as drawn: 45 to 95
  const float x = LDF(base, 0x8272B37Cu), y = LDF(base, 0x8272B380u);
  ST32(base, kHovered, 0xFFFFFFFFu);
  if (x >= LDF(base, 0x8272C65Cu) || y >= kTop + 4 * kTabRow) {
    ctx.r3.u64 = 0;
    return;
  }
  const uint32_t row = y <= kTop ? 0 : static_cast<uint32_t>((y - kTop) / kTabRow);
  const uint32_t slot = row * 2 + (x > LDF(base, 0x8272C654u) ? 1 : 0);
  ctx.r3.u64 = slot;
  sub_820CA3E8(ctx, base);
  if (ctx.r3.u32 != 0) ST32(base, kHovered, slot);
  ctx.r3.u64 = 1;
}

// sub_8209A090: the players' parts of the screen to clear (left, top, right,
// bottom), r31 = players; the window's size is at r1 + 88.
bool ge_mp_clear_areas(PPCRegister& r1, PPCRegister& r31) {
  if (!Large()) return false;
  uint8_t* base = Base();
  const float across = static_cast<float>(static_cast<int32_t>(LD32(base, r1.u32 + 88))) * LDF(base, 0x82002EECu);
  const float down = static_cast<float>(static_cast<int32_t>(LD32(base, r1.u32 + 92))) * LDF(base, 0x82002EE8u);
  uint32_t n = 0;
  for (uint32_t i = 0; i < kMaxPlayers; ++i) {
    const uint32_t player = LD32(base, kPlayerTable + 4 * i);
    if (player == 0) continue;
    const auto half = [&](uint32_t at) { return static_cast<int16_t>(base[player + at] << 8 | base[player + at + 1]); };
    const int w = half(2304), h = half(2306), x = half(2308), y = half(2310);
    const uint32_t area = kClearAreas + 16 * n++;
    ST32(base, area, static_cast<uint32_t>(static_cast<int32_t>(static_cast<float>(x) * across)));
    ST32(base, area + 4, static_cast<uint32_t>(static_cast<int32_t>(static_cast<float>(y) * down)));
    ST32(base, area + 8, static_cast<uint32_t>(static_cast<int32_t>(static_cast<float>(x + w) * across)));
    ST32(base, area + 12, static_cast<uint32_t>(static_cast<int32_t>(static_cast<float>(y + h) * down)));
  }
  r31.u64 = n;
  return true;
}
void ge_mp_clear_areas_at(PPCRegister& r5) {
  if (Large()) r5.u64 = kClearAreas;
}

// ================================================= the character page (37) ===
// "Somebody has this character" (r3). The game reads a flag a player for it, in
// an array for four; here they only leave out the player whose card it is.
extern "C" REX_FUNC(sub_820EF228) {
  if (!Large()) return __imp__sub_820EF228(ctx, base);
  const uint32_t character = ctx.r3.u32, players = std::min(LD32(base, 0x82F6107Cu), kMaxPlayers);
  bool taken = false;
  {
    ge::coop::GuestFrame frame(ctx);
    ctx.r3.u64 = LD32(base, 0x82F610CCu);  // the card's player
    sub_82159128(ctx, base);
    const uint32_t me = ctx.r3.u32;
    for (uint32_t i = 0; i < players; ++i)
      taken |= i != me && LD32(base, kCharacters + 4 * i) == character && LD32(base, kWishedCharacters + 4 * i) == character;
    sub_8209EA70(ctx, base);  // the game's own rule for the characters after the first four
    taken |= (ctx.r3.u32 & 0xFF) != 0 && static_cast<int32_t>(character) >= 4;
  }
  ctx.r3.u64 = taken ? 1 : 0;
}
// The flag of a player after the fourth would land in other data (r9 = 4 x player).
bool ge_mp_card_flag(PPCRegister& r9) { return r9.u32 >= 16; }
// The page waits until the host has confirmed the choice: the end of its search
// for the player with it (r11 = 4 x the next player); true goes on searching.
bool ge_mp_card_search(PPCRegister& r11) { return r11.u32 < 4 * (Large() ? kMaxPlayers : 4u); }
