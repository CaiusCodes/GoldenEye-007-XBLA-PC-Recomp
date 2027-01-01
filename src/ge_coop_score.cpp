// ge_coop_score.cpp - online co-op: who died, and the match menu (Back / Tab)
// as a table of each Bond's guard kills and deaths.
//
// The match's own menu showed "Rank" and "Scores" there, the kills of one
// player by another: always 0 in a mission. In co-op it shows the mission, and
// for each player the guards killed and how often that Bond has died.
//
// Deaths: every PC sees every Bond go down (the match code tells them), so each
// one shows the line and counts by itself. Kills: only the host knows them
// (ge_coop.cpp, BondKills). The host sends both twice a second and at once on a
// change (HostSendScore), so the numbers are the same on every PC; without them
// (a host with v0.9.11 or older) the kills show as "-". All of it starts at 0
// with each mission.
//
// A player who leaves is taken out of the session by the game, which also takes
// his Bond down (sub_821610D8: sub_8217ED30, then off the session's list, in one
// go): no death then, "X left" instead, and no row in the table. A lost
// connection goes the same way once the game itself gives it up (about 14 s).

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#include "ge_coop.h"
#include "ge_init.h"
#include "ge_mp_players.h"
#include <rex/logging/api.h>

namespace ge {
bool SetGameText(uint8_t* base, uint32_t id, const std::string& text);
std::string CoopStageTitle(uint8_t* base);  // ge_native_menu.cpp: "Dam - Agent"
}  // namespace ge

namespace {

uint32_t LD32(const uint8_t* base, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, base + at, 4);
  return __builtin_bswap32(v);
}
void ST32(uint8_t* base, uint32_t at, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + at, &v, 4);
}
int LD16(const uint8_t* base, uint32_t at) { return int16_t(uint16_t(base[at] << 8 | base[at + 1])); }

constexpr uint32_t kCurrentPlayer = 0x82F1FAACu;
constexpr uint32_t kDead = 480;          // player: dead or dying
constexpr uint32_t kName = 8532;         // player: its name, 16-bit characters
constexpr uint32_t kMenuOpen = 8260;     // player: the match's menu is up
constexpr uint32_t kMenuStep = 8524;     // player: how far it has opened (28: all the way)
constexpr uint32_t kMatchOver = 0x830633F8u;
constexpr uint32_t kView = 0x8272D54Cu;  // the current view: +28 width, +30 height, +32 left, +34 top (16-bit)
constexpr uint32_t kFont = 0x830884C8u, kFontChars = 0x83063B10u;
constexpr uint32_t kTextFirst = 0xF0D0u;  // 0xF0D0..0xF0DE: the table's texts
constexpr uint32_t kDiedText = 0xF0CCu;   // 0xF0CC..0xF0CF: "X died", "X left"
constexpr uint32_t kGreen = 0x00FF00B0u, kDim = 0x00C000A0u;       // the menu's own green, and a darker one
constexpr uint32_t kBright = 0xA0FFA0F0u, kGlow = 0x007000A0u;     // its highlighted line
constexpr uint32_t kGameOver = 0xA016u, kRankFirst = 0xA011u;

bool g_up[4] = {};     // seen alive in this mission
bool g_down[4] = {};   // down now
uint32_t g_deaths[4] = {};
bool g_there[4] = {};        // in the session when last looked
bool g_gone[4] = {};         // not in it: no row in the table
bool g_taken_down[4] = {};   // down because the game took him out of the session, not a death
bool g_held[4] = {};         // another PC's Bond went down: a death, unless he leaves at once
std::chrono::steady_clock::time_point g_held_at[4];
constexpr auto kHold = std::chrono::milliseconds(250);
uint32_t g_line = 0;        // the last "X died" or "X left" text and when it came
std::chrono::steady_clock::time_point g_line_at;

uint32_t Player(const uint8_t* base, int i) { return LD32(base, ge::mp::kPlayerTable + 4 * uint32_t(i)); }

// The session still has this player (its list, which the game takes him off when
// he leaves or his connection is given up; a player who only lags stays on it).
bool InSession(PPCContext& ctx, uint8_t* base, int i) {
  ge::coop::GuestFrame call(ctx);
  ctx.r3.s64 = i;
  sub_82159590(ctx, base);
  return ctx.r3.u32 != 0;
}

// Text the game looks up by id: its address.
uint32_t TextAt(PPCContext& ctx, uint8_t* base, uint32_t id) {
  ctx.r3.u64 = id;
  sub_82136AD8(ctx, base);
  return ctx.r3.u32;
}

// (The menu's own measure, sub_8213E098, asks for the font at scale 1 and gets
// next to nothing; the same call without a scale has the size it is drawn in.)
int TextWidth(PPCContext& ctx, uint8_t* base, uint32_t args, uint32_t text) {
  ST32(base, args + 8, 0);
  ST32(base, args + 12, 0);
  ctx.r3.u64 = args;
  ctx.r4.u64 = LD32(base, kFont);
  ctx.r5.u64 = text;
  ctx.r6.u64 = args + 8;   // width
  ctx.r7.u64 = args + 12;  // height
  ctx.f1.f64 = -1.0;
  sub_8209BD50(ctx, base);
  ctx.r3.u64 = args;
  sub_8209B890(ctx, base);
  return int(int32_t(LD32(base, args + 8)));
}

// One text of the overlay, as the match's menu draws its own (sub_8213E0D8, or
// sub_8213E398 with a glow round it).
void Text(PPCContext& ctx, uint8_t* base, uint32_t args, uint32_t text, int x, int y, uint32_t colour, bool glow) {
  sub_8210E198(ctx, base);
  const int64_t h = int16_t(ctx.r3.u32);
  sub_8210E188(ctx, base);
  const int64_t w = int16_t(ctx.r3.u32);
  ST32(base, args, uint32_t(x));
  ST32(base, args + 4, uint32_t(y));
  ctx.r3.u64 = args;
  ctx.r4.u64 = args + 4;
  ctx.r5.u64 = text;
  ctx.r6.u64 = LD32(base, kFont);
  ctx.r7.u64 = LD32(base, kFontChars);
  const uint32_t sp = ctx.r1.u32;  // the arguments past the eighth
  if (glow) {
    ctx.r8.u64 = kBright;
    ctx.r9.u64 = kGlow;
    ctx.r10.s64 = w;
    ST32(base, sp + 84, uint32_t(h));
    ST32(base, sp + 92, 0);
    ST32(base, sp + 100, 0);
    ST32(base, sp + 108, 0xFFFFFFFFu);
    sub_8213E398(ctx, base);
  } else {
    ctx.r8.u64 = colour;
    ctx.r9.s64 = w;
    ctx.r10.s64 = h;
    ST32(base, sp + 84, 0);
    ST32(base, sp + 92, 0);
    ST32(base, sp + 100, 0xFFFFFFFFu);
    sub_8213E0D8(ctx, base);
  }
}

// A line for this PC's player, also for ScoreDeathLine.
void Line(PPCContext& ctx, uint8_t* base, const std::string& text) {
  static uint32_t next = 0;  // several at once: each its own text
  const uint32_t id = kDiedText + (next++ & 3);
  if (!ge::SetGameText(base, id, text)) return;
  ge::coop::ShowScriptText(ctx, base, id, false);
  g_line = id;
  g_line_at = std::chrono::steady_clock::now();
}

void Died(PPCContext& ctx, uint8_t* base, int i) {
  ++g_deaths[i];
  const std::string name = ge::coop::BondName(base, i);
  REXKRNL_INFO("GECOOP score: player {} ({}) died, {} so far", i, name, g_deaths[i]);
  Line(ctx, base, name + " died");
}

}  // namespace

// The game takes down the Bond of a player it is taking out of the session
// (r3: the session's player; its only caller is sub_821610D8).
extern "C" REX_FUNC(sub_8217ED30) {
  if (!ge::coop::g_net) {
    __imp__sub_8217ED30(ctx, base);
    return;
  }
  bool up[4];
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = Player(base, i);
    up[i] = p != 0 && LD32(base, p + kDead) == 0;
  }
  __imp__sub_8217ED30(ctx, base);
  for (int i = 0; i < 4; ++i)
    if (up[i] && LD32(base, Player(base, i) + kDead) != 0) g_taken_down[i] = true;
}

namespace ge::coop {

// A player's shown name (what the message font has: Latin letters).
std::string BondName(const uint8_t* base, int player) {
  const uint32_t p = player >= 0 && player < 4 ? Player(base, player) : 0;
  std::string name;
  for (uint32_t i = 0; p != 0 && i < 15; ++i) {
    const uint32_t c = uint32_t(base[p + kName + 2 * i]) << 8 | base[p + kName + 1 + 2 * i];
    if (c == 0) break;
    name += c >= 0x20 && c < 0x100 && c != 0x7F ? char(c) : '?';
  }
  while (!name.empty() && name.back() == ' ') name.pop_back();
  return name.empty() ? "Player " + std::to_string(player + 1) : name;
}

void ScoreStageStart() {
  std::fill(std::begin(g_up), std::end(g_up), false);
  std::fill(std::begin(g_down), std::end(g_down), false);
  std::fill(std::begin(g_deaths), std::end(g_deaths), 0u);
  for (auto* flags : {&g_there, &g_gone, &g_taken_down, &g_held}) std::fill(std::begin(*flags), std::end(*flags), false);
  g_line = 0;
}

uint32_t BondDeaths(int player) { return player >= 0 && player < 4 ? g_deaths[player] : 0; }

// Once a level frame: a Bond that was up and is down has died, or his player has left.
void ScoreFrame(PPCContext& ctx, uint8_t* base) {
  if (CoopMissionEnded() || NetMissionResult() != 0) return;  // the ending takes everybody down in some missions
  const auto now = std::chrono::steady_clock::now();
  const int me = ThisPcBond(base);
  // (Without this PC's own player the whole session is over: nobody else "left".)
  const bool session = me >= 0 && InSession(ctx, base, me);
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = Player(base, i);
    if (p == 0) continue;
    const bool down = LD32(base, p + kDead) != 0;
    if (!down) {
      g_up[i] = true;
      g_taken_down[i] = false;
    }
    if (down && !g_down[i] && g_up[i] && !g_taken_down[i] && !g_gone[i]) {
      if (i == me) {
        Died(ctx, base, i);
      } else {
        g_held[i] = true;
        g_held_at[i] = now;
      }
    }
    g_down[i] = down;
    if (session && i != me) {
      const bool there = InSession(ctx, base, i);
      if (!there && g_there[i]) {
        const std::string name = BondName(base, i);
        REXKRNL_INFO("GECOOP score: player {} ({}) left, {} deaths ({})", i, name, g_deaths[i],
                     g_taken_down[i] ? "taken down by the game"
                     : g_held[i]     ? "went down just before: not counted"
                                     : "was down already");
        g_held[i] = false;
        Line(ctx, base, name + " left");
      } else if (there && g_gone[i]) {
        REXKRNL_INFO("GECOOP score: player {} ({}) is in the match again", i, BondName(base, i));
      }
      g_there[i] = there;
      g_gone[i] = !there;
    }
    if (g_held[i] && (!down || now - g_held_at[i] >= kHold)) {
      g_held[i] = false;
      if (session) Died(ctx, base, i);
    }
  }
}

// The game shows no message line to a Bond who is down (the one who just died,
// or one who watches the others): the last line is drawn above the middle.
void ScoreDeathLine(PPCContext& ctx, uint8_t* base) {
  const uint32_t me = LD32(base, kCurrentPlayer), view = LD32(base, kView);
  if (!g_net || g_line == 0 || me == 0 || view == 0 || LD32(base, me + kDead) == 0) return;
  if (std::chrono::steady_clock::now() - g_line_at > std::chrono::seconds(4)) return;
  GuestFrame frame(ctx);
  const uint32_t text = TextAt(ctx, base, g_line);
  const int cx = LD16(base, view + 32) + LD16(base, view + 28) / 2;
  const int y = LD16(base, view + 34) + LD16(base, view + 30) * 40 / 100;
  Text(ctx, base, frame.args, text, cx - TextWidth(ctx, base, frame.args, text) / 2, y, 0xFFFFFFE0u, false);
}

// The match's menu of this PC's Bond, all the way open: ours in its place.
bool ScoreTable(PPCContext& ctx, uint8_t* base) {
  if (!g_net) return false;
  const uint32_t me = LD32(base, kCurrentPlayer);
  if (me == 0 || LD32(base, me + kMenuOpen) == 0 || LD32(base, me + kMenuStep) != 28) return false;
  GuestFrame frame(ctx);
  const uint32_t view = LD32(base, kView), args = frame.args;
  if (view == 0) return false;
  const int width = LD16(base, view + 28), height = LD16(base, view + 30);
  const int cx = LD16(base, view + 32) + width / 2, top = LD16(base, view + 34);
  // Between the health and armour arcs, which leave about 170 units free at the
  // top and more further down, at every screen shape.
  const int name_x = cx - 82, kills_x = cx + 32, deaths_x = cx + 76;  // left edge; the numbers' right edges
  const int title_y = top + height * 13 / 100, head_y = title_y + 24, row_y = head_y + 15, row_step = 14;

  uint32_t next = kTextFirst;
  const auto own = [&](const std::string& text) {
    const uint32_t id = next++;
    return ge::SetGameText(base, id, text) ? TextAt(ctx, base, id) : 0u;
  };
  const auto centre = [&](uint32_t text, int y, uint32_t colour) {
    if (text != 0) Text(ctx, base, args, text, cx - TextWidth(ctx, base, args, text) / 2, y, colour, false);
  };
  const auto right = [&](uint32_t text, int x, int y, uint32_t colour, bool glow) {
    if (text != 0) Text(ctx, base, args, text, x - TextWidth(ctx, base, args, text), y, colour, glow);
  };

  if (LD32(base, kMatchOver) != 0) {  // the match is over: what the game says about it (RemapEndText)
    centre(TextAt(ctx, base, kGameOver), title_y - 6, kGreen);
    centre(TextAt(ctx, base, kRankFirst), title_y + 6, kGreen);
  } else {
    centre(own(ge::CoopStageTitle(base)), title_y, kGreen);
  }
  right(own("kills"), kills_x, head_y, kDim, false);
  right(own("deaths"), deaths_x, head_y, kDim, false);
  uint32_t kills[4], deaths[4];
  const bool known = NetScore(kills, deaths);
  // A name ends clear of a kill count of three digits; a wider one is cut short.
  const uint32_t name_id = next;  // (the first name's own text, before it is set)
  const int room = kills_x - name_x - 5 - (ge::SetGameText(base, name_id, "000")
                                               ? TextWidth(ctx, base, args, TextAt(ctx, base, name_id)) : 19);
  const auto fitted = [&](const std::string& name) {
    uint32_t text = own(name);
    std::string part = name;
    while (text != 0 && part.size() > 1 && TextWidth(ctx, base, args, text) > room) {
      part.pop_back();
      while (part.size() > 1 && part.back() == ' ') part.pop_back();
      --next;  // the same text again
      text = own(part + "...");
    }
    return text;
  };
  int row = 0;
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = Player(base, i);
    if (p == 0 || (g_gone[i] && p != me)) continue;
    const int y = row_y + row_step * row++;
    const bool mine = p == me;
    if (const uint32_t t = fitted(BondName(base, i))) Text(ctx, base, args, t, name_x, y, kGreen, mine);
    right(own(known ? std::to_string(kills[i]) : "-"), kills_x, y, kGreen, mine);
    right(own(std::to_string(deaths[i])), deaths_x, y, kGreen, mine);
  }
  return true;
}

}  // namespace ge::coop
