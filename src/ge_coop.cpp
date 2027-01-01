// ge_coop.cpp
//
// Co-op campaign spike (test-only, branch coop-spike): start a solo mission
// with more than one Bond on one PC, and find out what in the game breaks.
//
// How the game picks its players: the stage start (sub_820AE118, N64 boss.c)
// works out a player count and hands it to sub_820CB848 (N64
// init_player_data_ptrs_construct_viewports), which makes the player structs
// (table 0x82F1FA98[4]) and their viewports. In a solo mission the count is 1,
// unless the debug word at 0x82F1F104 (never written by the game) holds a
// count: then that is used, with the solo setup, objectives and briefing.
// ge_coop_players writes it.
//
// The game's player count (sub_820C9AF0, N64 getPlayerCount) is read at 130
// places. In some it is a loop bound (tick, draw and sound each player), in
// others "more than one player" means "multiplayer rules" (weapon sets in
// place of the solo weapons, no dual wield, respawns, scores, the MP end of
// game). With ge_coop_rules on, the places that compare it with 1 are told 1
// in a co-op mission (solo rules), the others get the real count. Each place
// is logged the first time it asks (GECOOP lines) so the spike can see which
// matter. ge_coop_real_sites / ge_coop_solo_sites move places between the two
// lists without a rebuild.

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "ge_mp_players.h"
#include "ge_coop.h"
#include "ge_speedrun.h"
#include "ge_names.h"
#include "ge_init.h"  // PPCRegister/PPCContext + generated function decls
#include <rex/cvar.h>
#include <rex/logging/api.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

REXCVAR_DEFINE_INT32(ge_coop_players, 1, "Debug",
                     "Test-only co-op spike: Bonds in a solo mission (1 = normal game)")
    .range(1, 4);
REXCVAR_DEFINE_BOOL(ge_coop_watch, true, "Debug",
                    "Online co-op: START raises the watch (objectives, briefing, equipment) instead of the match's "
                    "pause menu; the game goes on meanwhile");
REXCVAR_DEFINE_BOOL(ge_coop_rules, true, "Debug",
                    "Test-only co-op spike: places that compare the player count with 1 see 1 (solo rules)");
REXCVAR_DEFINE_BOOL(ge_coop_lobby_characters, true, "Debug",
                    "Online co-op: each Bond looks like the character its player picked on the lobby's player "
                    "card (Bond wears the mission's costume); off: every Bond wears the mission's costume");
REXCVAR_DEFINE_STRING(ge_coop_real_sites, "", "Debug",
                      "Test-only co-op spike: call sites (hex return addresses) that get the real player count");
REXCVAR_DEFINE_STRING(ge_coop_solo_sites, "", "Debug",
                      "Test-only co-op spike: call sites (hex return addresses) that see 1 player");
REXCVAR_DEFINE_INT32(ge_coop_net_stage, 0, "Debug",
                     "Test-only co-op network spike: a System Link match loads this stage (33 = Dam) with solo rules")
    .range(0, 60);
REXCVAR_DEFINE_INT32(ge_coop_test_difficulty, -1, "Debug",
                     "Co-op online, tests only: the difficulty (0-3) of a mission started by ge_coop_net_stage")
    .range(-1, 3);
REXCVAR_DEFINE_BOOL(ge_coop_net_spawns, true, "Debug",
                    "Test-only co-op network spike: add nearby pads as extra spawn points when a solo mission has one");
REXCVAR_DEFINE_BOOL(ge_coop_guard_once, true, "Debug",
                    "Co-op online: tick each guard once per frame (on the local Bond's pass)");
REXCVAR_DEFINE_BOOL(ge_help_natalya, true, "Gameplay",
                    "Solo: Natalya gets 15 more seconds in Train, and guards hurt her less in Jungle");
REXCVAR_DEFINE_BOOL(ge_coop_guard_targets, true, "Debug",
                    "Co-op online: on the host, each guard thinks with the nearest Bond as the player");
REXCVAR_DEFINE_INT32(ge_coop_test_target, -1, "Debug",
                     "Co-op online, tests only: every guard on the host targets this player (-1: the nearest Bond)")
    .range(-1, 3);
REXCVAR_DEFINE_BOOL(ge_coop_count_ticks, false, "Debug",
                    "Test-only co-op spike: log how often guards and objects are ticked per frame");
REXCVAR_DEFINE_BOOL(ge_coop_skip_intro, false, "Debug",
                    "Co-op online: start a mission in first person, without its intro (local co-op always does)");
REXCVAR_DECLARE(bool, ge_coop_test_god);  // ge_coop_net.cpp
REXCVAR_DEFINE_BOOL(ge_coop_test_end_complete, false, "Debug",
                    "Co-op online, tests only: the level's end counts as a completed mission");
REXCVAR_DEFINE_INT32(ge_coop_layout, 2, "Debug",
                     "Test-only co-op spike: screen layout in a co-op mission (MP menu value: 1/2 two views, 0/4 four)")
    .range(0, 4);

namespace ge::coop {
bool g_net = false;  // online co-op: a System Link match running a solo mission
}  // namespace ge::coop

namespace {

inline uint32_t LD32(uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}

std::map<uint32_t, int> g_guard_target;  // online host: guard chr -> the player index it targets
// Inside a guard's AI or gunfire (AsTarget), on any PC.
int g_guard_code = 0;
// Client: inside a guard's gunfire shown for the host (its shots do no damage
// here, and its hits on other guards are not sent).
int g_shown_fire = 0;
static uint32_t g_level_frames = 2;  // level frames run (sub_8209EC28)

inline void ST32(uint8_t* b, uint32_t ga, uint32_t val) {
  const uint32_t v = __builtin_bswap32(val);
  std::memcpy(b + ga, &v, 4);
}
inline float LDF(uint8_t* b, uint32_t ga) {
  const uint32_t v = LD32(b, ga);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
inline void STF(uint8_t* b, uint32_t ga, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  ST32(b, ga, v);
}

constexpr uint32_t kStageNum = 0x82423E00;       // current stage (90 = title / menus)
constexpr uint32_t kSelectedDifficulty = 0x82F1E724;  // 0 Agent .. 3 007 (AI test getter sub_8209F598)
constexpr uint32_t kGameMode = 0x8272B36C;       // 2 = multiplayer
constexpr uint32_t kDebugPlayerCount = 0x82F1F104;  // read only by the stage start
constexpr uint32_t kPlayerTable = ge::mp::kPlayerTable;    // player struct pointers [4]
constexpr uint32_t kNetGameActive = 0x8307C894;  // sub_82160588: a network match is on

// Call sites (the return address of the bl) that compare the count with 1.
constexpr uint32_t kRuleSites[] = {
    0x8209F764, 0x8209FA20, 0x820A1E28, 0x820A2788, 0x820A4CF4, 0x820A6704,
    0x820A6964, 0x820A6A5C, 0x820A6FB4, 0x820A75C4, 0x820A86D0, 0x820AB528,
    0x820AB68C, 0x820AB7AC, 0x820AB97C, 0x820ABF9C, 0x820ABFB8, 0x820AC020,
    0x820AC28C, 0x820AC2A8, 0x820ACD6C, 0x820ADE9C, 0x820AFC5C, 0x820B0838,
    0x820B08F8, 0x820B3ED8, 0x820B4168, 0x820B42C8, 0x820B4340, 0x820B43C4,
    0x820B4ECC, 0x820B5AC4, 0x820B5C40, 0x820B5E14, 0x820B5F1C, 0x820B6398,
    0x820B9E20, 0x820B9E9C, 0x820BA958, 0x820BB9F8, 0x820BBAA0, 0x820BBB0C,
    0x820BDE2C, 0x820BDE4C, 0x820BEDBC, 0x820BEE30, 0x820BEEA0, 0x820BEEE4,
    0x820BF004, 0x820BF514, 0x820BF628, 0x820BFA64, 0x820BFAAC, 0x820BFC3C,
    0x820C0638, 0x820C0850, 0x820C0D9C, 0x820C13F0, 0x820C1474, 0x820C2408,
    0x820CBA00, 0x820CBD78, 0x820CE3F0, 0x820CF730, 0x820D0B88, 0x820D14B8,
    0x820D1A84, 0x820D250C, 0x820D2A78, 0x820D2EB8, 0x820DBF80, 0x820DC09C,
    0x820E19D8, 0x820E21D4, 0x820E9180, 0x8211323C, 0x82117CAC, 0x82121F9C,
    0x82128704, 0x82129328, 0x82137DCC, 0x821380B4, 0x82139A48, 0x8213E87C,
};

bool g_coop_active = false;  // this stage was started as a co-op solo mission (or network spike)
std::mutex g_site_mutex;
std::set<uint32_t> g_sites_seen;
std::string g_real_text, g_solo_text;
std::set<uint32_t> g_real_extra, g_solo_extra;

void ParseSites(const std::string& text, std::set<uint32_t>& out) {
  out.clear();
  size_t i = 0;
  while (i < text.size()) {
    size_t j = text.find_first_of(", ;", i);
    if (j == std::string::npos) j = text.size();
    if (j > i) {
      unsigned v = 0;
      if (std::sscanf(text.substr(i, j - i).c_str(), "%x", &v) == 1) out.insert(v);
    }
    i = j + 1;
  }
}

// Every Bond in the stage is dead or dying (player+480).
bool g_mission_ended = false;  // online co-op: the host has ended this stage's match
bool g_host_left = false;   // the host's own game asked for the end in its closing scene
uint32_t g_left_frame = 0;  // when the first PC's did (SceneStillPlaying)
uint32_t g_scene_guard = 0;       // the guard whose script plays the closing scene (its commands go to the clients)
uint32_t g_scene_guard_left = 0;  // the frame that script ended the level

bool AllBondsDown(uint8_t* base) {
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = LD32(base, ge::mp::kPlayerTable + 4 * i);
    if (p != 0 && LD32(base, p + 480) == 0) return false;
  }
  return true;
}

bool IsRuleSite(uint32_t lr) {
  return std::binary_search(std::begin(kRuleSites), std::end(kRuleSites), lr);
}

}  // namespace

static void DebriefReset();  // the co-op mission's debrief, below
static void IntroReset();    // the co-op mission's intro, below
static void IntroFrame(uint8_t* base);
static void IntroKeepCameras(uint8_t* base);

// Stage start: ask for the co-op count before the players are made.
extern "C" REX_FUNC(sub_820AE118) {
  const int want = REXCVAR_GET(ge_coop_players);
  const uint32_t stage_in = LD32(base, kStageNum);
  const bool solo = LD32(base, kGameMode) != 2;
  const bool coop = want > 1 && stage_in != 90 && solo;
  // Online co-op: a System Link match whose host turned co-op on in the
  // lobby loads that mission with solo rules (ge_coop_net_stage: any match,
  // for tests).
  const int net_stage = REXCVAR_GET(ge_coop_net_stage);
  const bool net_game = !solo && stage_in != 90 && LD32(base, kNetGameActive) != 0;
  ge::coop::LobbyChoice lobby;
  if (net_game) lobby = ge::coop::ReadLobbyChoice(ctx, base);
  const bool net = net_game && (net_stage > 0 || lobby.on);
  if (net) ST32(base, kStageNum, net_stage > 0 ? uint32_t(net_stage) : lobby.stage);
  // The mission's difficulty (g_SelectedDifficulty: the AI's difficulty tests,
  // the setup's per-difficulty objects and objectives, the guards' accuracy
  // and damage). A match leaves it as it was; put that back after co-op.
  static int32_t saved_difficulty = -2;  // -2: nothing saved
  const int test_difficulty = REXCVAR_GET(ge_coop_test_difficulty);
  if (net && (net_stage <= 0 || test_difficulty >= 0)) {
    if (saved_difficulty == -2) saved_difficulty = int32_t(LD32(base, kSelectedDifficulty));
    ST32(base, kSelectedDifficulty, uint32_t(net_stage > 0 ? test_difficulty : lobby.difficulty));
  } else if (!net && saved_difficulty != -2) {
    ST32(base, kSelectedDifficulty, uint32_t(saved_difficulty));
    saved_difficulty = -2;
  }
  if (net_game)
    REXKRNL_INFO("GECOOP lobby choice: co-op {}, mission {} (stage {}), difficulty {}", lobby.on ? "on" : "off",
                 lobby.mission, lobby.stage, lobby.difficulty);
  const uint32_t stage = LD32(base, kStageNum);
  ST32(base, kDebugPlayerCount, coop ? uint32_t(want) : 0u);
  ge::coop::RulesStageStart(base, net, lobby);
  ge::coop::SpectateStageStart();
  // The whole stage load (setup, objects, guards) runs inside this call.
  g_coop_active = coop || net;
  g_mission_ended = false;
  g_host_left = false;
  g_left_frame = 0;
  g_scene_guard = g_scene_guard_left = 0;
  if (net) {
    DebriefReset();  // one left over from a match that never reached it
    IntroReset();
  }
  ge::coop::g_net = net;
  if (coop || net) {
    std::lock_guard lock(g_site_mutex);
    g_sites_seen.clear();
    REXKRNL_INFO("GECOOP stage {} start (asked for {}): {}", stage, stage_in,
                 net ? "network match with solo rules" : "local co-op");
  }
  __imp__sub_820AE118(ctx, base);
  int made = 0;
  for (uint32_t i = 0; i < 4; ++i) made += LD32(base, kPlayerTable + 4 * i) != 0;
  g_coop_active = (coop || net) && made > 1;
  if (coop || net)
    REXKRNL_INFO("GECOOP stage {} loaded: {} players, co-op {}", stage, made, g_coop_active ? "on" : "off");
  g_guard_target.clear();
  if (net) {  // doors: how many the session's door table (64 at most) keeps in step
    std::set<int32_t> ids;
    uint32_t doors = 0, prop;
    {
      ge::coop::GuestFrame call(ctx);
      sub_820CCA38(ctx, base);  // every prop
      prop = ctx.r3.u32;
    }
    uint32_t mortal = 0;
    for (int n = 0; prop != 0 && n < 8000; ++n, prop = LD32(base, prop + 40)) {
      if (base[prop] == 1 && LD32(base, prop + 8) != 0) {  // object: can it be damaged (sub_820DAE70)
        const uint32_t next = LD32(base, prop + 40);
        ge::coop::GuestFrame call(ctx);
        ctx.r3.u64 = LD32(base, prop + 8);
        sub_820DAE70(ctx, base);
        mortal += ctx.r3.u32 != 0;
        (void)next;
      }
      if (base[prop] != 2) continue;
      ++doors;
      ids.insert(int32_t(LD32(base, prop + 56)));
    }
    REXKRNL_INFO("GECOOP stage {} doors: {} ({} ids), {} in the network door table; objects that can be damaged: "
                 "{}, {} in the network damage table",
                 stage, doors, ids.size(), LD32(base, 0x830796A8 + 256), mortal, LD32(base, 0x83087900));
  }
  ge::coop::NetStageStart(base);
}

// Online co-op's mission end. The host ends the match as its match handler
// (sub_82180628) does at a network match's end: match state 8 (sub_8217F0D0,
// which the session sends to the other PCs; their handler sub_82180188 then
// ends theirs) and the match's end (sub_82139AD8; the level tick's own time
// and kill limits are off in a network match). Every PC then shows Game Over
// and leaves for the lobby together. Once per stage (g_mission_ended).
static void EndCoopMission(PPCContext& ctx, uint8_t* base, const char* why, int result) {
  if (g_mission_ended || !ge::coop::NetIsHost()) return;
  g_mission_ended = true;
  ge::coop::NetHostMissionResult(result);  // 1 complete, 2 failed: the end screen's title on every PC
  REXKRNL_INFO("GECOOP mission over ({}): the host ends the match for every PC", why);
  ge::coop::GuestFrame call(ctx);
  ctx.r3.u64 = 8;
  sub_8217F0D0(ctx, base);
  ctx.r3.u64 = 0;
  sub_82139AD8(ctx, base);
}

// The host's "is the match over?" (sub_8217FF98, from its match handler
// sub_82180628 in the playing state): the match's game length (a time limit,
// table 0x8272B8B8 by option 0x8272B420, real time since the match began; or
// a kill limit) or a forced end (byte 0x830878F4). A co-op mission ends by its
// own rules only (EndCoopMission): with the match's default game length of
// 10 minutes every co-op mission ended after 10 minutes on every PC (Game
// Over, tested 2026-12-20 on Dam). A forced end still ends it.
extern "C" REX_FUNC(sub_8217FF98) {
  if (ge::coop::g_net && base[0x830878F4u] == 0) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_8217FF98(ctx, base);
}

// A Bond that is down can still come back: the lobby's Respawns row leaves it
// one, and its player is still in the match (one who has left never will).
static bool AnyBondCanReturn(uint8_t* base) {
  for (int i = 0; i < 4; ++i)
    if (LD32(base, ge::mp::kPlayerTable + 4 * i) != 0 && !ge::coop::OutOfRespawns(i) && ge::coop::NetPlayerPresent(base, i))
      return true;
  return false;
}

// The closing scene. Every PC acts it by itself, and its shots wait for Bond's
// animations, which take longer on one PC than on another (Depot's gunfight 5
// to 9 s): the first PC through it ended the match, and the others' scene was
// cut short (2026-12-23). The host waits until every PC's scene is over, 6 s at
// most.
constexpr uint32_t kCameraModeAt = 0x82F1F920, kClosingSceneMode = 7;
static bool SceneStillPlaying(uint8_t* base) {
  if (LD32(base, kCameraModeAt) != kClosingSceneMode) return false;
  const uint32_t frame = LD32(base, 0x82F1E71Cu);
  if (g_left_frame == 0 || g_left_frame > frame) {
    g_left_frame = frame;
    REXKRNL_INFO("GECOOP the closing scene is over on {}; waiting for the others'", g_host_left ? "the host" : "a client");
  }
  // Egyptian's scene is Baron Samedi's script: it runs on the host only, and the
  // clients show its cameras and fades but never ask for the end themselves. Every
  // mission's end there was 6 s of black (2026-12-31). Half a second is left for the
  // clients' last fade.
  if (g_scene_guard_left != 0 && g_scene_guard_left <= frame) return frame - g_scene_guard_left < 30;
  if (g_host_left && ge::coop::NetAllLeftLevel(base)) return false;
  return frame - g_left_frame < 360;
}

// Failed: every Bond has been down for 3 s and none of them has a respawn left
// (with unlimited respawns, never this way).
static void MissionEndFrame(PPCContext& ctx, uint8_t* base) {
  static uint32_t down_since = 0;
  // A client whose host has gone: end the match here as a client does at the
  // host's end (sub_82180188: own state 8, then the end), so its player gets
  // the end screen and START back to the menus instead of a mission whose
  // guards no longer move.
  // And a client that has the mission's result but missed the match's end (its
  // connection was down then; the host is in the menus by now).
  constexpr uint32_t kMatchState = 0x830878DCu, kMatchOver = 11;
  static uint32_t result_since = 0;
  const uint32_t now = LD32(base, 0x82F1E71Cu);
  bool end_missed = false;
  if (!g_mission_ended && ge::coop::NetIsClient() && ge::coop::DebriefComing() && LD32(base, kMatchState) != kMatchOver) {
    if (result_since == 0 || result_since > now) result_since = std::max(now, 1u);
    end_missed = now - result_since > 180;
    if (end_missed) REXKRNL_INFO("GECOOP the match's end never came, but the mission's result: this PC ends it");
  } else {
    result_since = 0;
  }
  if (!g_mission_ended && (end_missed || ge::coop::NetClientHostLost(base))) {
    g_mission_ended = true;
    ge::coop::GuestFrame call(ctx);
    ctx.r3.u64 = 8;
    sub_8217F0D0(ctx, base);
    ctx.r3.u64 = 0;
    sub_82139AD8(ctx, base);
    return;
  }
  if (!ge::coop::NetIsHost() || g_mission_ended) return;
  if (ge::coop::NetPortGivenUp()) {
    EndCoopMission(ctx, base, "the co-op port could not be opened", 4);
    return;
  }
  // A client's game asked for the level's end (its Bond's exit): the host's
  // objectives decide the result, as the host's own call does.
  if (const int by = ge::coop::NetLevelLeftBy(); by >= 0 || g_host_left) {
    if (SceneStillPlaying(base)) return;
    bool complete;
    {
      ge::coop::GuestFrame call(ctx);
      sub_820CC338(ctx, base);  // every objective of this difficulty complete
      complete = ctx.r3.u32 != 0 || REXCVAR_GET(ge_coop_test_end_complete);
    }
    if (by >= 0) REXKRNL_INFO("GECOOP player {} ended the level on its PC", by);
    EndCoopMission(ctx, base, complete ? "mission complete" : "level left with objectives not complete",
                   complete ? 1 : 2);
    return;
  }
  const uint32_t frame = LD32(base, 0x82F1E71Cu);
  if (!AllBondsDown(base) || AnyBondCanReturn(base)) {
    down_since = 0;
    return;
  }
  if (down_since == 0 || down_since > frame) down_since = frame;
  if (frame - down_since >= 180) EndCoopMission(ctx, base, "every Bond is down, no respawns left", 2);
}

// The co-op mission's debrief. A solo mission ends on the debrief: menu 13,
// the report (the mission's status, each objective's), then menu 14, the
// statistics (time, best time, accuracy, a new cheat). Its end also records
// the mission in the player's save (sub_82108D50, from the mission's end
// sub_820AE4D0: the time as the best for that difficulty, the easier ones
// marked done, the stage's cheat when its target time is beaten; the next
// mission and difficulty unlock from those times). A System Link match ends
// on its score screen instead, and START there leaves the level
// (sub_820AE4C0); at menu 12's exit (the menu loop sub_82107970, the level
// no longer running) a match asks for the menu it was started from
// (0x8272B398, the lobby), where a solo game asks for menu 13. Online co-op ends as a solo mission does, on
// every PC and for every player: once the match is over and the result known
// (the score screen up), the PC leaves the level itself; at menu 12's exit
// the game mode is solo for the debrief, the menus' mission row and
// difficulty (0x8272B374/78) are the mission's, a completed mission is
// recorded in this PC's save (its own level timer, which every PC counts
// from the same start), and the debrief's way on (NEXT to the next mission's
// briefing, menu 11) goes back to the lobby as the match's exit does. A
// client shows the host's objective statuses (kept at the end). A client
// whose host is gone (result 3) keeps the score screen: there is no lobby.
REXCVAR_DEFINE_BOOL(ge_coop_debrief, true, "Debug",
                    "Co-op online: a mission's end shows the solo debrief and records the mission in the save");
namespace {
constexpr uint32_t kMenuCurrent = 0x8272B35Cu, kMenuRequested = 0x8272B360u;
constexpr uint32_t kMenuMission = 0x8272B374u, kMenuDifficulty = 0x8272B378u;
constexpr uint32_t kLobbyReturnMenu = 0x8272B398u;
constexpr uint32_t kMenuPageList = 0x82F60FD8u, kMenuPages = 15;  // the pages Back returns through, 0 = free
constexpr uint32_t kLevelRunning = 0x83063790u;   // sub_8213D730
constexpr uint32_t kMissionTable = 0x8272B570u;   // 28-byte rows: +8 stage, +20 the save's stage index
constexpr uint32_t kMatchStateAddr = 0x830878DCu;  // 11: the match is over (score screen)
constexpr uint32_t kObjectiveLast = 0x82424BB8u;   // objectives - 1
constexpr uint32_t kLeaveAfterFrames = 60;          // the end's fade has finished by then
struct Debrief {
  int state = 0;  // 0 none, 1 the match is over (leaving the level), 2 the debrief is up, 3 leaving it
  int result = 0;
  uint32_t stage = 0;
  int difficulty = 0;
  int status_count = 0;
  int status[10] = {};
  uint32_t frames = 0;
  bool entry0_saved = false;  // a client: player 0's statistics, replaced by its own Bond's for the debrief
  uint8_t entry0[112] = {};
  int me = -1;  // this PC's player
  uint32_t kills = 0;  // its kills: the match puts the host's back into word 7 every frame
};
Debrief g_debrief;
constexpr uint32_t kPlayerData = ge::mp::kPlayerStats;  // the players' statistics, 112 bytes each (N64 player data)

int MissionRow(uint8_t* base, uint32_t stage) {
  for (int row = 0; row < 40; ++row)
    if (LD32(base, kMissionTable + 28u * uint32_t(row) + 8u) == stage) return row;
  return -1;
}
}  // namespace

// The guards each Bond killed, counted on the host. The game's own count (word
// 7 of a player's statistics) is part of what the match sends round: every PC
// sends its own player's, so a guest's went back to 0 a frame later.
static uint32_t g_kills[4] = {};
uint32_t ge::coop::BondKills(int player) { return player >= 0 && player < 4 ? g_kills[player] : 0; }

bool ge::coop::DebriefComing() {
  const int result = NetMissionResult();
  return REXCVAR_GET(ge_coop_debrief) && (result == 1 || result == 2);
}

static void DebriefReset() {
  g_debrief = {};
  std::memset(g_kills, 0, sizeof(g_kills));
}

// The level's end: each player's "weapon of choice" for the report (the pair
// of weapons held longest: ten of right, left, time at player +4768) goes into
// a table by player. The report shows player 0's, on a guest's PC the host's
// Bond: its own goes there.
extern "C" REX_FUNC(sub_820C21D8) {
  __imp__sub_820C21D8(ctx, base);
  if (g_debrief.state != 1 || g_debrief.me <= 0) return;
  const uint32_t p = LD32(base, kPlayerTable + 4u * uint32_t(g_debrief.me));
  if (p == 0) return;
  constexpr uint32_t kHeldLongest = ge::mp::kFavourites;
  int32_t best = -1;
  for (uint32_t at = p + 4768; at < p + 4768 + 120; at += 12) {
    const int32_t time = int32_t(LD32(base, at + 8));
    if (time <= best) continue;
    best = time;
    ST32(base, kHeldLongest, LD32(base, at));
    ST32(base, kHeldLongest + 4, LD32(base, at + 4));
  }
  REXKRNL_INFO("GECOOP debrief: player {}'s weapon of choice {} {} ({} frames)", g_debrief.me, LD32(base, kHeldLongest),
               LD32(base, kHeldLongest + 4), best);
}

// The statistics page shows player 0's. A client's Bond is another: its
// shots are counted on its own PC, its hits and kills on guards on the
// host (which applies them), sent at the end (words 1-12: hits by body
// part, kills, kills of each player). Put that together in player 0's
// place for the debrief. Once: when the PC leaves the score screen, which its
// player can do sooner with START.
static void DebriefOwnStatistics(uint8_t* base) {
  const int me = g_debrief.me;
  if (me <= 0 || g_debrief.entry0_saved) return;
  uint8_t mine[112];
  std::memcpy(mine, base + kPlayerData + 112u * uint32_t(me), sizeof(mine));
  const uint8_t* host = ge::coop::NetHostStats(me);
  if (host != nullptr) std::memcpy(mine + 4, host + 4, 12 * 4);
  std::memcpy(g_debrief.entry0, base + kPlayerData, sizeof(g_debrief.entry0));
  std::memcpy(base + kPlayerData, mine, sizeof(mine));
  g_debrief.entry0_saved = true;
  g_debrief.kills = LD32(base, kPlayerData + 28u);
  REXKRNL_INFO("GECOOP debrief: player {}'s statistics shown ({} shots, kills {}){}", me, LD32(base, kPlayerData),
               LD32(base, kPlayerData + 28u), host != nullptr ? "" : "; the host's count of its hits never came");
}

static void DebriefFrame(PPCContext& ctx, uint8_t* base) {
  const int result = ge::coop::NetMissionResult();
  if (!REXCVAR_GET(ge_coop_debrief) || (result != 1 && result != 2) || LD32(base, kMatchStateAddr) != 11) return;
  if (g_debrief.state == 0) {
    g_debrief = {};
    g_debrief.state = 1;
    g_debrief.result = result;
    g_debrief.stage = LD32(base, kStageNum);
    g_debrief.difficulty = int32_t(LD32(base, kSelectedDifficulty));
    for (int i = 0; i < 4 && g_debrief.me < 0; ++i) {
      const uint32_t p = LD32(base, kPlayerTable + 4u * uint32_t(i));
      if (p != 0 && int32_t(LD32(base, p + 8528u)) >= 0) g_debrief.me = i;
    }
    const int count = std::min(int32_t(LD32(base, kObjectiveLast)) + 1, 10);
    for (int i = 0; i < count; ++i) {
      ge::coop::GuestFrame call(ctx);
      ctx.r3.s64 = i;
      sub_820CC0D0(ctx, base);  // a client: the host's status
      g_debrief.status[i] = ctx.r3.s32;
    }
    // "Killed in action" (kBondKia) is set by any Bond's death and only the
    // next level clears it: after one that came back the report of a finished
    // mission said it too (2026-12-23). It stays only when every Bond is down.
    bool all_down = result == 2;
    for (uint32_t i = 0; i < 4; ++i) {
      const uint32_t p = LD32(base, kPlayerTable + 4 * i);
      if (p != 0 && LD32(base, p + 480) == 0) all_down = false;
    }
    constexpr uint32_t kBondKia = 0x82F60FD4;
    if (!all_down) ST32(base, kBondKia, 0);
    g_debrief.status_count = std::max(count, 0);
    REXKRNL_INFO("GECOOP debrief: mission {} (stage {}, difficulty {}), {} objectives, time {} frames",
                 result == 1 ? "complete" : "failed", g_debrief.stage, g_debrief.difficulty, g_debrief.status_count,
                 LD32(base, 0x82F1F41Cu));
  }
  if (g_debrief.state == 1 && ++g_debrief.frames == kLeaveAfterFrames) {
    DebriefOwnStatistics(base);
    REXKRNL_INFO("GECOOP debrief: leaving the level for the debrief");
    ge::coop::GuestFrame call(ctx);
    sub_820AE4C0(ctx, base);  // as START on the score screen
  }
}

// The menu loop (every frame, in the menus and in a level: menu 12).
extern "C" REX_FUNC(sub_82107970) {
  if (g_debrief.state == 1 && LD32(base, kMenuCurrent) == 12 && LD32(base, kLevelRunning) == 0) {
    DebriefOwnStatistics(base);
    g_debrief.state = 2;
    const int row = MissionRow(base, g_debrief.stage);
    ST32(base, kGameMode, 1);
    ST32(base, kMenuMission, uint32_t(row));
    ST32(base, kMenuDifficulty, uint32_t(g_debrief.difficulty));
    REXKRNL_INFO("GECOOP debrief: menu 12's exit as a solo game's (mission row {}, difficulty {}, back to menu {})",
                 row, g_debrief.difficulty, int32_t(LD32(base, kLobbyReturnMenu)));
    if (g_debrief.result == 1 && row >= 0) {
      ge::coop::GuestFrame call(ctx);
      sub_82108D50(ctx, base);  // record it in this PC's save, as a solo mission's end does
      constexpr uint32_t kCheatsOn = 0x82F60FB8u;  // sub_82108D50 leaves the save alone then
      REXKRNL_INFO("GECOOP debrief: mission {} in this PC's save",
                   LD32(base, kCheatsOn) == 0 ? "recorded" : "not recorded, a cheat is on:");
    }
  }
  // Leaving the debrief: the game mode goes back to a match's as the lobby is
  // entered (its menu changes at the loop's start: the request becomes the
  // next menu after the fade, menu 24); the debrief's own pages and their exit
  // read a solo game's data (with the match's mode the game crashed there).
  if (g_debrief.state == 3) {
    const int32_t lobby = int32_t(LD32(base, kLobbyReturnMenu)) > 0 ? int32_t(LD32(base, kLobbyReturnMenu)) : 31;
    if (int32_t(LD32(base, 0x8272B364u)) == lobby || int32_t(LD32(base, kMenuCurrent)) == lobby) {
      ST32(base, kGameMode, 2);
      ST32(base, kMenuMission, 0xFFFFFFFFu);
      ST32(base, kMenuDifficulty, 0xFFFFFFFFu);
      // The pages come back to: the lobby alone, as after a match. The next
      // mission's briefing (menu 8) stayed under it, so Back from the match
      // settings went there instead of to Create or Join.
      const bool there = int32_t(LD32(base, kMenuCurrent)) == lobby;  // else the loop adds it now
      for (uint32_t i = 0; i < kMenuPages; ++i) ST32(base, kMenuPageList + 4 * i, there && i == 0 ? uint32_t(lobby) : 0);
      if (g_debrief.entry0_saved) std::memcpy(base + kPlayerData, g_debrief.entry0, sizeof(g_debrief.entry0));
      REXKRNL_INFO("GECOOP debrief: back to the lobby (menu {})", lobby);
      g_debrief = {};
    }
  }
  // The debrief's "Mission status" checks every objective of the level's
  // difficulty (sub_820CC338, g_SelectedDifficulty), which the menus' stage
  // start put back to what it was before the match: the mission's while the
  // debrief is up (as after a solo mission, it stays so in the menus).
  if (g_debrief.state == 2) {
    ST32(base, kSelectedDifficulty, uint32_t(g_debrief.difficulty));
    if (g_debrief.entry0_saved) ST32(base, kPlayerData + 28u, g_debrief.kills);
  }
  __imp__sub_82107970(ctx, base);
  if (g_debrief.state != 2) return;
  // The debrief's way on (NEXT on its last page: the next mission's briefing,
  // asked for at 0x8272B360, after a fade, or at once at 0x8272B364): back to
  // the lobby, as the match's own exit.
  constexpr uint32_t kMenuNext = 0x8272B364u;
  const int32_t menu = int32_t(LD32(base, kMenuCurrent));
  const int32_t requested = int32_t(LD32(base, kMenuRequested));
  const int32_t next = int32_t(LD32(base, kMenuNext));
  {
    static int32_t last[3] = {-9, -9, -9};
    if (last[0] != menu || last[1] != requested || last[2] != next) {
      REXKRNL_INFO("GECOOP debrief: menu {} requested {} next {}", menu, requested, next);
      last[0] = menu, last[1] = requested, last[2] = next;
    }
  }
  if (menu == 13 || menu == 14) g_debrief.frames = 0x10000u;  // the debrief is up
  if (g_debrief.frames != 0x10000u) return;
  const int32_t lobby = int32_t(LD32(base, kLobbyReturnMenu)) > 0 ? int32_t(LD32(base, kLobbyReturnMenu)) : 31;
  const auto onward = [&](int32_t m) { return m >= 0 && m != 13 && m != 14 && m != lobby; };
  const bool asked = onward(requested) || (onward(next) && next != menu) || onward(menu);
  if (!asked) return;
  // Through the request (after the fade), as the match's own exit asks for
  // the lobby; the next mission's briefing is cancelled.
  if (onward(next) && next != menu) ST32(base, kMenuNext, 0xFFFFFFFFu);
  ST32(base, kMenuRequested, uint32_t(lobby));
  REXKRNL_INFO("GECOOP debrief: done (menu {}, requested {}, next {}), asking for the lobby menu {}", menu,
               requested, next, lobby);
  g_debrief.state = 3;
}

// The mission's own end (sub_820AE4D0, the boss's return to the title: the AI's
// EndLevel command, an exit's fade): it marks a completed mission and asks for
// stage 90 on this PC alone. Online co-op ends the match for every PC instead,
// from the host, which runs the level's scripts; a client's own call is not
// the mission's end. Test: ge_coop_test_end_level on a PC calls it there.
extern "C" REX_FUNC(sub_820AE4D0) {
  const uint32_t from = uint32_t(ctx.lr);
  if (!ge::coop::g_net) {
    __imp__sub_820AE4D0(ctx, base);
    ge::speedrun::MissionEnd(ctx, base);
    return;
  }
  bool complete;
  {
    ge::coop::GuestFrame call(ctx);
    sub_820CC338(ctx, base);  // every objective of this difficulty complete
    complete = ctx.r3.u32 != 0 || REXCVAR_GET(ge_coop_test_end_complete);
  }
  if (!ge::coop::NetIsHost()) {
    static uint32_t logged_frame = 0;
    if (LD32(base, 0x82F1E71Cu) - logged_frame > 60) {
      logged_frame = LD32(base, 0x82F1E71Cu);
      REXKRNL_INFO("GECOOP the level's end asked on a client (objectives here {}): sent to the host",
                   complete ? "complete" : "not complete");
    }
    ge::coop::NetClientLevelEnd();
    return;
  }
  if (!g_mission_ended && LD32(base, kCameraModeAt) == kClosingSceneMode) {
    if (!g_host_left) {
      if (from == 0x8213530Cu && g_scene_guard != 0 && ctx.r22.u32 == g_scene_guard)  // the AI's EndLevel, that guard's
        g_scene_guard_left = std::max(LD32(base, 0x82F1E71Cu), 1u);
      REXKRNL_INFO("GECOOP the host's closing scene asked for the level's end{}",
                   g_scene_guard_left != 0 ? " (a guard's script, played for every PC)" : "");
    }
    g_host_left = true;  // MissionEndFrame ends it, once every PC's scene is over
    return;
  }
  EndCoopMission(ctx, base, complete ? "mission complete" : "level left with objectives not complete", complete ? 1 : 2);
}

// Doors. A network match keeps its doors in step itself: a player's use of a
// door (sub_820DF1B8) goes to the session's door table (0x830796A8: up to 64
// door ids, prop+56, linked doors sharing one; filled at the stage's start by
// sub_8215CBA0), whose state every PC applies each frame (sub_8215D2F8), the
// host's own doors too. A door that a guard (sub_821258F0) or the level's
// script (the AI's door commands) opens with doorActivate (sub_820DE8C0)
// changed on the host alone, and the table then closed it again. Online
// co-op sends those through the table too, from the host, as a player's use
// does (sub_8215CCB8: the table, 1 open / 0 close, the door id, the door's
// open-away bit, sub_820D8650 of the door). A door not in the table opens here
// only, as before.
// In a closing scene, which every PC acts by itself, a client's own script
// moves its doors, and the table leaves those alone: it follows the host's
// scene, and opened Depot's train door again after a client's scene ahead of
// the host's had shut it (2026-12-23).
static std::set<uint32_t> g_scene_doors;  // their ids
static void OwnSceneDoor(uint8_t* base, uint32_t door) {
  if (!ge::coop::NetIsClient() || LD32(base, kCameraModeAt) != kClosingSceneMode || door == 0) return;
  const uint32_t prop = LD32(base, door + 16), id = prop != 0 ? LD32(base, prop + 56) : 0xFFFFFFFFu;
  if (id != 0xFFFFFFFFu && g_scene_doors.insert(id).second)
    REXKRNL_INFO("GECOOP doors: door {:X} follows this PC's own closing scene", id);
}

extern "C" REX_FUNC(sub_820DE8C0) {
  constexpr uint32_t kDoorTable = 0x830796A8;
  const uint32_t door = ctx.r3.u32;
  if (uint32_t(ctx.lr) == 0x821336DCu || uint32_t(ctx.lr) == 0x82133714u) OwnSceneDoor(base, door);  // a script's
  const int32_t state = ctx.r4.s32;  // 1 opening, 2 closing
  const uint32_t prop = door != 0 ? LD32(base, door + 16) : 0;
  const int32_t id = prop != 0 ? int32_t(LD32(base, prop + 56)) : -1;
  bool listed = false;
  if (ge::coop::NetIsHost() && (state == 1 || state == 2) && id >= 0)
    for (uint32_t i = 0; i < 64 && !listed; ++i) listed = int32_t(LD32(base, kDoorTable + 4 * i)) == id;
  if (!listed) {
    __imp__sub_820DE8C0(ctx, base);
    return;
  }
  ge::coop::GuestFrame call(ctx);
  ctx.r3.u64 = door;
  sub_820D8650(ctx, base);
  const uint32_t side = ctx.r3.u32;
  ctx.r3.u64 = kDoorTable;
  ctx.r4.u64 = state == 1 ? 1 : 0;
  ctx.r5.s64 = id;
  ctx.r6.u64 = (LD32(base, door + 8) >> 29) & 1;
  ctx.r7.u64 = side;
  sub_8215CCB8(ctx, base);
}

// Doors that start open (Train's shutters, door flag 0x80000000). The table
// starts with every door closed, which is right for the multiplayer levels, so
// its first look shut them all; Trevelyan and Xenia stood behind a closed
// shutter in Train's last carriage. The host puts them into the table as open
// (sub_8215CB30: the table, the door's place in it, its state) at that first
// look; a client leaves them alone until the host's table says so.
// A script's "open door at once" (AI command at 0x821357AC, sub_82131968) sets
// the door itself in the same way, and the table's next look shut it again: the
// lift doors in Control's closing scene, with Bond behind them (2026-12-23;
// also in Caverns, Depot, Facility, Bunker 1 and Surface 2). The same is done
// for those doors, whatever their entry says.
namespace {
constexpr uint32_t kDoorTableIds = 0x830796A8;  // 64 door ids (prop+56)
constexpr uint32_t kDoorTableCount = kDoorTableIds + 256;
constexpr uint32_t kSessionDoors = 0x830771AC;  // -> the session; +1484 the doors' states, 52 bytes each
bool g_doors_new = false;      // the table was filled, not looked at yet
uint64_t g_doors_open = 0;     // the doors that started open and are not open in the table yet
uint64_t g_doors_script = 0;   // those of them that a script opened at once
uint32_t g_doors_wait = 0;     // looks left to wait for that
int g_doors_kept = 0;          // how many started open

float DoorOpenBy(uint8_t* b, uint32_t door) { return std::bit_cast<float>(LD32(b, door + 180)); }  // 0 closed

uint32_t DoorOfEntry(PPCContext& ctx, uint8_t* base, uint32_t i) {
  ge::coop::GuestFrame call(ctx);
  ctx.r3.u64 = LD32(base, kDoorTableIds + 4 * i);
  sub_820CF1A0(ctx, base);  // the prop with this id
  return ctx.r3.u32 != 0 ? LD32(base, ctx.r3.u32 + 8) : 0;
}

uint32_t DoorEntryState(PPCContext& ctx, uint8_t* base, uint32_t i) {  // 0 closed, 1 open, 2 opening, 3 closing
  ge::coop::GuestFrame call(ctx);
  ctx.r3.u64 = LD32(base, kSessionDoors) + 1484 + 52 * i;
  ctx.ctr.u64 = LD32(base, LD32(base, ctx.r3.u32) + 24);
  REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);
  return ctx.r3.u32 & 3;
}
}  // namespace

extern "C" REX_FUNC(sub_8215CBA0) {
  __imp__sub_8215CBA0(ctx, base);
  g_doors_new = ge::coop::g_net;
  g_doors_open = 0;
  g_doors_script = 0;
  g_doors_wait = 0;
  g_scene_doors.clear();
}

// The first of the calls that command makes for the door (r3) it has opened.
extern "C" REX_FUNC(sub_820DD278) {
  if (ge::coop::g_net && uint32_t(ctx.lr) == 0x821357ECu && LD32(base, kSessionDoors) != 0) {
    const uint32_t prop = LD32(base, ctx.r3.u32 + 16), id = prop != 0 ? LD32(base, prop + 56) : 0xFFFFFFFFu;
    const uint32_t count = std::min(LD32(base, kDoorTableCount), 64u);
    OwnSceneDoor(base, ctx.r3.u32);
    for (uint32_t i = 0; i < count; ++i) {
      if (id == 0xFFFFFFFFu || LD32(base, kDoorTableIds + 4 * i) != id) continue;
      g_doors_open |= uint64_t(1) << i;
      g_doors_script |= uint64_t(1) << i;
      g_doors_wait = 600;
      g_doors_kept = __builtin_popcountll(g_doors_open);
      REXKRNL_INFO("GECOOP doors: a script opened door {:X} at once", id);
    }
  }
  __imp__sub_820DD278(ctx, base);
}

extern "C" REX_FUNC(sub_8215D2F8) {
  if (ge::coop::g_net && LD32(base, kSessionDoors) != 0 && (g_doors_new || g_doors_wait != 0)) {
    // The game looks at the table only while the match runs, and refuses a
    // state written before that (about 10 seconds after the start).
    bool runs;
    {
      ge::coop::GuestFrame call(ctx);
      sub_820EBB98(ctx, base);
      runs = (ctx.r3.u32 & 0xFF) != 0;
      if (runs) {
        sub_820AE370(ctx, base);
        runs = (ctx.r3.u32 & 0xFF) == 0;
      }
    }
    const uint32_t table = ctx.r3.u32, count = std::min(LD32(base, kDoorTableCount), 64u);
    if (g_doors_new) {
      g_doors_new = false;
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t door = DoorOfEntry(ctx, base, i);
        if (door != 0 && (LD32(base, door + 8) & 0x80000000u) && DoorOpenBy(base, door) > 0.0f)
          g_doors_open |= uint64_t(1) << i;
      }
      if (g_doors_open != 0) g_doors_wait = 600;
      g_doors_kept = __builtin_popcountll(g_doors_open);
    }
    if (runs && g_doors_wait != 0) {
      for (uint32_t i = 0; i < count; ++i) {
        if (!(g_doors_open >> i & 1)) continue;
        const bool script = g_doors_script >> i & 1;
        const uint32_t was = DoorEntryState(ctx, base, i);
        if (ge::coop::NetIsHost() && (was == 0 || (script && was == 3))) {
          ge::coop::GuestFrame call(ctx);
          ctx.r3.u64 = table;
          ctx.r4.u64 = i;
          ctx.r5.u64 = 1;
          sub_8215CB30(ctx, base);
        }
        const uint32_t now = DoorEntryState(ctx, base, i);
        if (now == 0 || (script && now == 3)) continue;
        g_doors_open &= ~(uint64_t(1) << i);
        g_doors_script &= ~(uint64_t(1) << i);
      }
      if (g_doors_open == 0) {
        REXKRNL_INFO("GECOOP doors: the {} set open are open in the match's table", g_doors_kept);
        g_doors_wait = 0;
      } else if (--g_doors_wait == 0) {
        REXKRNL_WARN("GECOOP doors: {} of the {} set open never opened in the match's table",
                     __builtin_popcountll(g_doors_open), g_doors_kept);
      }
    }
  }
  __imp__sub_8215D2F8(ctx, base);
}

extern "C" REX_FUNC(sub_820DE7D8) {  // doorSetMode: the door, 1 opening / 2 closing
  if (!g_scene_doors.empty() && uint32_t(ctx.lr) == 0x8215DA7Cu && ctx.r3.u32 != 0) {
    const uint32_t prop = LD32(base, ctx.r3.u32 + 16);
    if (prop != 0 && g_scene_doors.count(LD32(base, prop + 56)) != 0) return;
  }
  if (g_doors_wait != 0 && uint32_t(ctx.lr) == 0x8215DA7Cu && ctx.r4.u32 == 2) {
    const uint32_t prop = LD32(base, ctx.r3.u32 + 16), id = prop != 0 ? LD32(base, prop + 56) : 0xFFFFFFFFu;
    for (uint32_t i = 0; i < 64; ++i)
      if ((g_doors_open >> i & 1) && LD32(base, kDoorTableIds + 4 * i) == id) return;
  }
  __imp__sub_820DE7D8(ctx, base);
}

// Objectives (sub_820CC0D0, N64 objectiveGetStatus: 0 incomplete, 1 complete,
// 2 failed). Online the host works them out with every Bond counting: a
// mission item any Bond carries (sub_820C1630, bondinvHasPropInInv, reads the
// current player's inventory), the key analyzer any Bond used (sub_820A4238),
// plus the rooms, photographs and deposits the clients report (ge_coop_net).
// The clients show the host's statuses (pause menu, mission end).
namespace {
bool g_obj_eval = false;  // the host is working out an objective's status
}  // namespace

extern "C" REX_FUNC(sub_820CC0D0) {
  if (g_debrief.state == 2 && ctx.r3.s32 >= 0 && ctx.r3.s32 < g_debrief.status_count) {
    ctx.r3.u64 = uint32_t(g_debrief.status[ctx.r3.s32]);  // the mission's end, the host's
    return;
  }
  if (ge::coop::NetIsClient()) {
    const int status = ge::coop::NetObjectiveStatus(ctx.r3.s32);
    if (status >= 0) {
      ctx.r3.u64 = uint32_t(status);
      return;
    }
  }
  const bool host = ge::coop::NetIsHost();
  const bool was = g_obj_eval;
  g_obj_eval = host;
  __imp__sub_820CC0D0(ctx, base);
  g_obj_eval = was;
}

// The floor's height at (x, z) on a tile. Asked without a tile it read address
// 6 and the game closed: seen once on a guest, a second after another player's
// connection was lost (2026-12-29). No height then.
extern "C" REX_FUNC(sub_821108B0) {
  if (ctx.r3.u32 == 0) {
    static int logged = 0;
    if (logged++ < ge::coop::LogLimit(20)) REXKRNL_WARN("GECOOP floor height asked without a tile (from {:08X})", uint32_t(ctx.lr));
    ctx.f1.f64 = 0;
    return;
  }
  __imp__sub_821108B0(ctx, base);
}

// Also the level script's "has Bond collected this object" (AI command 86,
// the call returning to 0x82133164), on every PC: any Bond counts.
extern "C" REX_FUNC(sub_820C1630) {
  const uint32_t prop = ctx.r3.u32;
  const bool script = ge::coop::g_net && ctx.lr == 0x82133164u;
  __imp__sub_820C1630(ctx, base);
  if ((!g_obj_eval && !script) || ctx.r3.u32 != 0) return;
  bool held = ge::coop::NetRemoteHolds(prop);
  for (int i = 0; i < 4 && !held; ++i) {
    const uint32_t player = LD32(base, ge::mp::kPlayerTable + 4 * i);
    if (player == 0) continue;
    const uint32_t head = LD32(base, player + 4744);
    uint32_t e = head;
    for (int n = 0; e != 0 && n < 200 && !held; ++n) {
      held = LD32(base, e) == 2 && LD32(base, e + 4) == prop;
      e = LD32(base, e + 12);
      if (e == head) break;
    }
  }
  if (held) {
    ctx.r3.u64 = 1;
    static int logged = 0;
    if (script && logged++ < ge::coop::LogLimit(20))
      REXKRNL_INFO("GECOOP script: object {:08X} counts as collected (another Bond has it)", prop);
  }
}

extern "C" REX_FUNC(sub_820A4238) {
  __imp__sub_820A4238(ctx, base);
  if (!g_obj_eval || ctx.r3.u32 != 0) return;
  bool used = ge::coop::NetRemoteKeyAnalyzer();
  for (int i = 0; i < 4 && !used; ++i) {
    const uint32_t player = LD32(base, ge::mp::kPlayerTable + 4 * i);
    used = player != 0 && LD32(base, player + 4376) != 0;
  }
  if (used) ctx.r3.u64 = 1;
}

// An explosion is made (sub_821427B8, N64 explosionCreate). The match reports
// each PC's explosions to the others. An object another PC broke is broken here
// too, and its own explosion came on top of the reported one: two on every PC,
// and what stood near took the damage of both (2026-12-24).
//
// Friendly fire: an item or object that no Bond has touched names player 0 as
// its owner, so a guard's grenade on the host reads as the host's Bond's blast.
// The guards' are kept apart here (host only), and hurt as they always did.
namespace {
constexpr uint32_t kBlasts = 0x83063B2Cu, kBlastSize = 992, kMaxBlasts = 12;  // the list; +4 its prop, 0 a free one
bool g_guards_blasts[kMaxBlasts] = {};
std::set<uint32_t> g_guards_items;  // thrown, dropped lit or launched by a guard: the objects
bool g_guards_item = false;         // one of them is being ticked
bool GuardsBlast(uint8_t* base, uint32_t prop) {
  const uint32_t at = prop != 0 ? LD32(base, prop + 8) - LD32(base, kBlasts) : ~0u;
  return at < kBlastSize * kMaxBlasts && g_guards_blasts[at / kBlastSize];
}
}  // namespace
extern "C" REX_FUNC(sub_821427B8) {
  if (ge::coop::NetApplyingObject()) {
    ctx.r3.u64 = 0;
    return;
  }
  if (const uint32_t list = LD32(base, kBlasts); ge::coop::g_net && list != 0) {
    for (uint32_t i = 0; i < kMaxBlasts; ++i) {
      if (LD32(base, list + kBlastSize * i + 4) != 0) continue;
      g_guards_blasts[i] = g_guard_code > 0 || g_guards_item;  // the game takes the first free one
      break;
    }
  }
  __imp__sub_821427B8(ctx, base);
}
// A grenade's, mine's or rocket's own tick (sub_820E0538, r3 the prop): goes off at the end of its fuse.
extern "C" REX_FUNC(sub_820E0538) {
  const uint32_t obj = LD32(base, ctx.r3.u32 + 8);
  const bool before = g_guards_item;
  g_guards_item = ge::coop::g_net && g_guards_items.count(obj) != 0;
  __imp__sub_820E0538(ctx, base);
  if (g_guards_item && (LD32(base, obj + 100) & 4) != 0) g_guards_items.erase(obj);  // gone off
  g_guards_item = before;
}
// A launched grenade or rocket leaves the gun (sub_820A16F8, r3 the object): a guard's here.
extern "C" REX_FUNC(sub_820A16F8) {
  if (g_guard_code > 0 && ge::coop::NetIsHost()) g_guards_items.insert(ctx.r3.u32);
  else g_guards_items.erase(ctx.r3.u32);
  __imp__sub_820A16F8(ctx, base);
}

// The match's report of an explosion (sub_8215E1C8, r3 = the message, +72 the
// id of the thrown item that went off). The game takes that item away here,
// but looks only at the props lying in the level: a mine stuck on an object
// stayed on everyone else's screen for good (2026-12-24).
extern "C" REX_FUNC(sub_8215E1C8) {
  const uint32_t id = LD32(base, ctx.r3.u32 + 72);
  __imp__sub_8215E1C8(ctx, base);
  ge::coop::NetThrownBlown(base, id);
}

// An explosion hurts what is near it (sub_8213E648, r3 = its prop).
static uint32_t g_blast = 0;
extern "C" REX_FUNC(sub_8213E648) {
  const uint32_t before = g_blast;
  g_blast = ctx.r3.u32;
  __imp__sub_8213E648(ctx, base);
  g_blast = before;
}

// Object damage (sub_820E3598, N64 objApplyDamage: r3 obj, f1 damage, r5 where
// it was hit, r6 weapon, r7 player). Online, objects outside the game's own
// damage table are kept in step by ge_coop_net.
extern "C" REX_FUNC(sub_820E3598) {
  if (!ge::coop::g_net) {
    __imp__sub_820E3598(ctx, base);
    return;
  }
  const uint32_t obj = ctx.r3.u32;
  const double damage = ctx.f1.f64;
  const uint32_t pos_at = ctx.r5.u32;
  const int32_t weapon = ctx.r6.s32, player = ctx.r7.s32;
  uint8_t pos[12];
  if (pos_at != 0) std::memcpy(pos, base + pos_at, 12);
  // On a client only what its own Bond does counts. A guard's shot (0x8212E11C),
  // a guard's grenade or a blast of somebody else's happens on the host too:
  // sent from here as well it counted twice, and Runway's plane was shot to
  // pieces while the guest stood by it (2026-12-23). The host's word comes back
  // through the match's table or the list of destroyed objects.
  if (ge::coop::NetGuestsBlast(base, g_blast, obj)) return;  // the guest's own word on it comes too
  if (ge::coop::NetIsClient() && !ge::coop::NetOwnObjectDamage(base, obj, player, uint32_t(ctx.lr) == 0x8212E11Cu)) return;
  __imp__sub_820E3598(ctx, base);
  ge::coop::NetObjectDamaged(base, obj, damage, pos_at != 0 ? pos : nullptr, weapon, player);
}

// An object's damage as the match's table brings it from the host
// (sub_820E16F0: r3 obj, f1 percent, r5 broken). It breaks the object, but
// leaves out what sub_820E3598 does next for a few types, which multiplayer
// levels don't have: a drone gun the host had destroyed went on turning and
// firing on the guests' PCs, a camera stayed at work, a monitor kept its
// picture, a gas tank gave no gas (2026-12-24).
extern "C" REX_FUNC(sub_820E16F0) {
  const uint32_t obj = ctx.r3.u32;
  const bool was_broken = (base[obj + 2] & 0x80) != 0;
  const uint32_t was_damage = LD32(base, obj + 112);
  __imp__sub_820E16F0(ctx, base);
  if (!ge::coop::g_net) return;
  const uint8_t type = base[obj + 3];
  const bool broken = !was_broken && (base[obj + 2] & 0x80) != 0;
  if (type == 13 && (broken || LD32(base, obj + 112) != was_damage))
    ST32(base, obj + 8, LD32(base, obj + 8) | 0x40000000u);  // a drone gun: shot at, so set off
  if (!broken) return;
  constexpr uint32_t kDeadScreen = 0x82425F64u;  // the picture of a broken monitor
  const auto screen_off = [&](uint32_t at) {
    ST32(base, at, kDeadScreen);
    base[at + 4] = base[at + 5] = 0;
  };
  if (type == 13 || type == 6) {
    ST32(base, obj + 8, LD32(base, obj + 8) | 0x10000000u);  // a drone gun, a camera: out of order
  } else if (type == 10) {
    screen_off(obj + 128);
  } else if (type == 11) {
    for (uint32_t i = 0; i < 4; ++i) screen_off(obj + 128 + 116 * i);
  } else if (type == 36) {
    ge::coop::GuestFrame call(ctx);
    ctx.r3.u64 = obj + 88;
    sub_820DF5C0(ctx, base);  // the gas starts here
  }
  if (type == 13 || type == 6 || type == 10 || type == 11 || type == 36)
    REXKRNL_INFO("GECOOP object {:08X} (type {}) broken by the host: out of order here too", obj, type);
}

// The match's message about an object damaged here (sub_821822C8, from the
// function above). A co-op client's hits go to the host as they are
// (NetObjectDamaged); the host's own go out through the match's table.
extern "C" REX_FUNC(sub_821822C8) {
  if (ge::coop::g_net && ge::coop::NetIsClient()) return;
  __imp__sub_821822C8(ctx, base);
}

// Animation frame lookup (sub_8211B010: r3 frame, r4 animation). Online on a
// client a model reached it with no animation (Surface 2); find out from where.
extern "C" REX_FUNC(sub_8211B010) {
  if (ctx.r4.u32 == 0) {
    static int logged = 0;
    if (logged++ < ge::coop::LogLimit(20))
      REXKRNL_WARN("GECOOP no animation: sub_8211B010 frame {} called from {:08X} (r31 {:08X} r30 {:08X} r29 {:08X})",
                   ctx.r3.s32, uint32_t(ctx.lr), ctx.r31.u32, ctx.r30.u32, ctx.r29.u32);
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_8211B010(ctx, base);
}

// The end screen. A network match's end (sub_82139AD8) shows each player's
// rank ("Rank: 1st".."Rank: 4th", texts A011-A014), "GAME OVER" (A016) and
// the scores over the game; a co-op mission's says whether the mission was
// completed in their place. ge_coop_dump_text logs the game's texts.
REXCVAR_DEFINE_STRING(ge_coop_dump_text, "", "Debug",
                      "Co-op online, tests only: log the game's texts with these ids (hex first-last)");
namespace ge {
bool SetGameText(uint8_t* base, uint32_t id, const std::string& text);
}
namespace ge::coop {
bool RemapEndText(uint8_t* base, uint32_t& id) {
  if (id == 0xA022u) return RemapRespawnText(base, id);
  if ((id < 0xA011u || id > 0xA014u) && id != 0xA016u) return false;
  // 5: a guest whose host ended the match without a channel (its own message 4).
  const int result = NetMissionResult() == 0 && NetNoAnswer() ? 5 : NetMissionResult();
  if (result == 0) return false;
  const bool title = id == 0xA016u;
  // 1 complete, 2 failed, 3 host lost (a client's own end, NetClientHostLost),
  // 4 the host's co-op port is taken by another program (NetPortGivenUp),
  // or cannot be opened for another reason.
  const uint32_t mine = result == 3 ? 0xF0B4u + (title ? 1u : 0u)
                        : result >= 4 ? 0xF0B8u + (title ? 1u : 0u)
                                    : 0xF0B0u + (result == 1 ? 0u : 1u) + (title ? 2u : 0u);
  // The title is centred: two leading spaces keep the longer one clear of the
  // screen's "<" (it touched the M).
  const char* text = result == 3   ? (title ? "  CONNECTION LOST" : "Host left")
                     : result == 4 ? (title ? "  NO CO-OP CONNECTION" : NetPortInUse() ? "Port in use" : "Port blocked")
                     : result == 5 ? (title ? "  NO CO-OP CONNECTION" : "No answer")
                     : result == 1 ? (title ? "  MISSION COMPLETE" : "Mission Complete")
                                   : (title ? "MISSION FAILED" : "Mission Failed");
  if (!ge::SetGameText(base, mine, text)) return false;
  id = mine;
  return true;
}
}  // namespace ge::coop

static void DumpTexts(PPCContext& ctx, uint8_t* base) {
  const std::string want = REXCVAR_GET(ge_coop_dump_text);
  if (want.empty()) return;
  REXCVAR_SET(ge_coop_dump_text, std::string());
  unsigned first = 0, last = 0;
  if (std::sscanf(want.c_str(), "%x-%x", &first, &last) != 2 || last < first || last - first > 0x800) return;
  for (unsigned id = first; id <= last; ++id) {
    uint32_t at;
    {
      ge::coop::GuestFrame call(ctx);
      ctx.r3.u64 = id;
      sub_82136AD8(ctx, base);
      at = ctx.r3.u32;
    }
    if (at == 0) continue;
    std::string text;
    for (int i = 0; i < 80; ++i) {
      const uint16_t c = uint16_t(base[at + 2 * i] << 8 | base[at + 2 * i + 1]);
      if (c == 0) break;
      text += c < 128 ? char(c) : '?';
    }
    if (!text.empty()) REXKRNL_INFO("GECOOP text {:04X}: {}", id, text);
  }
}


// The closing scene (camera mode 7). The level script hides every chr and then
// starts it: solo makes Bond's body at that moment, shown, but a match's Bonds
// have theirs already, so they were hidden with the guards, and a hidden chr's
// script doesn't run. Bond's is what fades the picture back in, acts the scene
// and ends the level: the screen stayed black until someone pressed a button
// (Surface 1, 2026-12-23; 18 missions end this way). This PC's Bond is shown.
static void ShowBondInEnding(uint8_t* base) {
  static int frames = 0;
  if (LD32(base, 0x82F1F920u) != 7) {
    frames = 0;
    return;
  }
  if (++frames > 30) return;  // later the script may hide it on purpose
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t player = LD32(base, kPlayerTable + 4 * i);
    if (player == 0 || int32_t(LD32(base, player + 8528u)) < 0) continue;  // not on this PC
    const uint32_t prop = LD32(base, player + 428);
    const uint32_t chr = prop != 0 ? LD32(base, prop + 8) : 0;
    if (chr == 0) continue;
    // Down when a teammate left: his body had faded away (+0x0C, 255 is solid)
    // and he saw the scene without himself (Caverns, 2026-12-23).
    if (LD32(base, player + 480) != 0 && base[chr + 0x0C] != 255) {
      base[chr + 0x0C] = 255;
      REXKRNL_INFO("GECOOP closing scene: player {}'s faded body made solid", i);
    }
    if (!(LD32(base, chr + 0x14) & 0x400)) continue;
    ST32(base, chr + 0x14, LD32(base, chr + 0x14) & ~0x400u);
    REXKRNL_INFO("GECOOP closing scene: player {}'s body shown", i);
  }
}

// The health display after a hit (sub_820BBC20, the current player's). While it
// shows, the countdown (hide bits 0x82424BC8, bit 8) and the scripts' lines
// (0x82F1F968, bit 4) are hidden, and both exist once on each PC: a teammate's
// hit hid them here too, and for as long as he was down (Streets, 2026-12-23).
// Only this PC's own Bond hides them, and not while he is down: he watches the
// others play and wants to know how much time they have.
extern "C" REX_FUNC(sub_820BBC20) {
  constexpr uint32_t kClockHidden = 0x82424BC8u, kLinesHidden = 0x82F1F968u;
  if (!ge::coop::g_net) {
    __imp__sub_820BBC20(ctx, base);
    return;
  }
  const uint32_t player = LD32(base, 0x82F1FAACu);
  const uint32_t clock = LD32(base, kClockHidden), lines = LD32(base, kLinesHidden);
  __imp__sub_820BBC20(ctx, base);
  if (int32_t(LD32(base, player + 8528u)) < 0) {  // a teammate, not on this PC
    ST32(base, kClockHidden, clock);
    ST32(base, kLinesHidden, lines);
  } else if (LD32(base, player + 480) != 0) {
    ST32(base, kClockHidden, LD32(base, kClockHidden) & ~8u);
    ST32(base, kLinesHidden, LD32(base, kLinesHidden) & ~4u);
  }
}

// A Bond's body tick (sub_820B4D48, r3 its prop). In a scene (camera modes 5 to
// 7) it works out the Bond's eyes (+1500), which the camera looks at, from the
// body as the current player's view has it. In a match every player's view
// ticks every body, and with another Bond's view it is a point somewhere else:
// the closing scene looked at trees and sky on the PC of the Bond who had
// walked out (Statue, 2026-12-23). Kept as the Bond's own view has it.
extern "C" REX_FUNC(sub_820B4D48) {
  const uint32_t mode = LD32(base, 0x82F1F920u), prop = ctx.r3.u32;
  uint32_t other = 0;
  if (ge::coop::g_net && mode >= 5 && mode <= 7)
    for (uint32_t i = 0; i < 4; ++i) {
      const uint32_t player = LD32(base, kPlayerTable + 4 * i);
      if (player != 0 && player != LD32(base, 0x82F1FAACu) && LD32(base, player + 428) == prop) other = player;
    }
  if (other == 0) {
    __imp__sub_820B4D48(ctx, base);
    return;
  }
  uint8_t eyes[12];
  std::memcpy(eyes, base + other + 1500, sizeof(eyes));
  __imp__sub_820B4D48(ctx, base);
  std::memcpy(base + other + 1500, eyes, sizeof(eyes));
}

// Level frame (sub_8209EC28: every player's tick and draw). Online co-op sends
// and receives the guard updates once it has run.
extern "C" REX_FUNC(sub_8209EC28) {
  DumpTexts(ctx, base);
  ++g_level_frames;
  ge::names::SceneBegin();
  __imp__sub_8209EC28(ctx, base);
  if (ge::coop::g_net) {
    ShowBondInEnding(base);
    ge::coop::NetFrame(ctx, base);
    IntroFrame(base);
    ge::coop::RulesFrame(ctx, base);
    MissionEndFrame(ctx, base);
    DebriefFrame(ctx, base);
    ge::coop::SpectateFrame(ctx, base);
  }
}

// A chr near this one becomes its "preset" (sub_82126D20: r3 the chr, f1 how
// near; returns 1 with chr+278 set). It looks through the chr slots and takes
// any living chr in the box in the same or a neighbouring room. The level
// scripts' allies ask it: Natalya in Jungle takes a chr near her for her
// target, and the AI's chr-hits-chr command (in sub_82131968, from 0x821324FC)
// shoots the preset with her gun. A solo Bond has no chr in the slots, but a
// match's players do (chrnum 5042 on), so in co-op Natalya took the nearest
// Bond for her target and shot him dead at the mission's start (each hit a
// full health bar), then went on shooting the body every few seconds (j saw
// her gun flash nonstop, 2026-12-23). In a co-op mission the Bonds' chrs are
// left out: shown as dead (action 5) to this search, put back after.
extern "C" REX_FUNC(sub_82126D20) {
  if (!g_coop_active) {
    __imp__sub_82126D20(ctx, base);
    return;
  }
  uint32_t chrs[4] = {};
  uint8_t actions[4] = {};
  int n = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t player = LD32(base, kPlayerTable + 4 * i);
    const uint32_t prop = player ? LD32(base, player + 428) : 0;
    const uint32_t chr = prop ? LD32(base, prop + 8) : 0;
    if (chr == 0) continue;
    chrs[n] = chr;
    actions[n] = base[chr + 7];
    base[chr + 7] = 5;  // ACT_DEAD: skipped
    ++n;
  }
  __imp__sub_82126D20(ctx, base);
  for (int k = 0; k < n; ++k) base[chrs[k] + 7] = actions[k];
}

// The game's damage function for a chr (sub_82128FA8: chr, hit part, direction
// vector, weapon, shooter-is-a-player). Online, a client's hit on a guard goes
// to the host, which owns the guards; returning 0 here (as for a guard that
// takes no damage) skips what the caller does after a hit that counts, such as
// shooting the gun out of the guard's hand: the host does that. The impact
// and blood, drawn before this call, still show at once.
extern "C" REX_FUNC(sub_82128FA8) {
  if (ge::coop::g_net) {
    static int logged = 0;
    if (logged < ge::coop::LogLimit(40)) {
      ++logged;
      const uint32_t prop = LD32(base, ctx.r3.u32 + 24);
      REXKRNL_INFO("GECOOP damage: chr {:08X} prop {:08X} type {} part {} weapon {} player {} (from {:08X})", ctx.r3.u32,
                   prop, prop ? base[prop] : 0, ctx.r4.s32, ctx.r6.s32, ctx.r7.s32, uint32_t(ctx.lr));
    }
  }
  if (ge::coop::g_net && ge::coop::NetIsClient()) {
    if (g_shown_fire > 0) {  // a host guard's shot shown here: the host did the damage
      ctx.r3.u64 = 0;
      return;
    }
    const uint32_t prop = LD32(base, ctx.r3.u32 + 24);  // chr->prop
    if (prop != 0 && base[prop] == 3) {                 // a guard (a Bond's body is type 6)
      ge::coop::NetClientHit(base, prop, ctx.r4.s32, ctx.r5.u32, ctx.r6.s32, ctx.r7.s32);
      // Its cry comes at once, as in a solo game (not for a hat, a guard that
      // takes no damage, or one dying or dead); the host's own is not sent back.
      const uint32_t chr = ctx.r3.u32;
      if (ctx.r4.s32 != 110 && !(LD32(base, chr + 20) & 0x10u) && base[chr + 7] != 4 && base[chr + 7] != 5) {
        ge::coop::GuestFrame frame(ctx);
        ctx.r3.u64 = chr;
        sub_82121F40(ctx, base);
      }
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_82128FA8(ctx, base);
}

REXCVAR_DEFINE_BOOL(ge_coop_cry_log, false, "GoldenEye", "Co-op online, tests only: log each cry of a guard that was hit");

// A guard that was hit cries out (sub_82121F40: r3 the chr). Guards are hit on
// the host only, so a client heard no cry at all, whoever shot (2026-12-30):
// the host tells the clients, and a client's own hits cry at once there
// (sub_82128FA8 above).
int ge::coop::g_hit_shooter = -1;
extern "C" REX_FUNC(sub_82121F40) {
  if (REXCVAR_GET(ge_coop_cry_log))
    REXKRNL_INFO("GECOOP cry: prop {:08X} (from {:08X})", LD32(base, ctx.r3.u32 + 24), uint32_t(ctx.lr));
  const uint32_t prop = LD32(base, ctx.r3.u32 + 24);
  if (ge::coop::g_net && prop != 0 && base[prop] == 3)
    ge::coop::NetHostGuardEvent(base, ctx.r3.u32, ge::coop::kEvCry, ge::coop::g_hit_shooter,
                                int32_t(LD32(base, 0x82F1E71Cu)), 0);
  __imp__sub_82121F40(ctx, base);
}

// A dying guard's tick (sub_8212AAD0, r3 the chr): its body's thuds play when
// the animation reaches chr+48 and +52, which are then set to -1. Only the
// host runs it: the clients saw guards fall without a sound (2026-12-30).
extern "C" REX_FUNC(sub_8212AAD0) {
  const uint32_t chr = ctx.r3.u32;
  const uint32_t before[2] = {LD32(base, chr + 48), LD32(base, chr + 52)};
  __imp__sub_8212AAD0(ctx, base);
  if (!ge::coop::g_net) return;
  for (uint32_t i = 0; i < 2; ++i)
    if (!(before[i] >> 31) && LD32(base, chr + 48 + 4 * i) >> 31)
      ge::coop::NetHostGuardEvent(base, chr, ge::coop::kEvThud, -1, int32_t(LD32(base, 0x82F1E71Cu)), 0);
}

// A guard caught by a blast (sub_82129610: chr, where, damage f1, r6), which
// always kills it: an explosion (sub_8213E648), a rocket that hits it
// (sub_820E4080) or a tank driven over it (sub_820BC030). The guards are the
// host's, so a client sends it there as a hit. An explosion another PC
// reported is only shown (prop+1 bit 0x40: it hurts nobody here), so on the
// host the clients' own hurt no guard: this is how they do.
extern "C" REX_FUNC(sub_82129610) {
  if (ge::coop::g_net && ge::coop::NetIsClient()) {
    const uint32_t prop = LD32(base, ctx.r3.u32 + 24);
    if (prop != 0 && base[prop] == 3) {
      const bool tank = uint32_t(ctx.lr) >= 0x820BC030u && uint32_t(ctx.lr) < 0x820BDC80u;
      static std::map<uint32_t, uint32_t> sent;  // a blast asks every frame it burns
      const auto last = sent.find(prop);
      if ((!tank || ge::coop::CurrentPlayerLocal(base)) &&
          base[ctx.r3.u32 + 7] != 4 && base[ctx.r3.u32 + 7] != 5 &&  // not dying or dead already
          (last == sent.end() || g_level_frames - last->second > 20)) {
        sent[prop] = g_level_frames;
        ge::coop::NetClientHit(base, prop, ge::coop::kBlastPart, ctx.r4.u32, int32_t(ctx.f1.f64 * 1000.0), 1);
      }
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_82129610(ctx, base);
}

// A chr is removed (sub_8211DE90, r3 = its prop): a dead guard's body has
// faded, or the level script removed the guard. The host tells the clients.
extern "C" REX_FUNC(sub_8211DE90) {
  const uint32_t prop = ctx.r3.u32;
  if (ge::coop::g_net && prop != 0 && base[prop] == 3) ge::coop::NetHostRemoved(base, prop);
  __imp__sub_8211DE90(ctx, base);
}

// A model is unlinked before it is freed (sub_820DC5F0, r3 the model: walks
// its nodes from its file, +8). Online, a model already freed (+8 cleared:
// something wrote over it) would crash the game there; skip it and say so.
extern "C" REX_FUNC(sub_820DC5F0) {
  if (ge::coop::g_net && (ctx.r3.u32 == 0 || LD32(base, ctx.r3.u32 + 8) == 0)) {
    static int logged = 0;
    if (logged++ < ge::coop::LogLimit(20))
      REXKRNL_WARN("GECOOP model {:08X} unlinked after it was freed (from {:08X}); skipped", ctx.r3.u32,
                   uint32_t(ctx.lr));
    return;
  }
  __imp__sub_820DC5F0(ctx, base);
}

// Guards made during play. chrAllocate (sub_82120E20: r3 the body's model
// header, r4 position, f1 facing, r6 floor tile, r7 AI list; returns the new
// chr's prop) makes every chr: the stage's own at its load, and later the
// clones and reinforcements the guards' and vehicles' scripts spawn
// (chrSpawnAtCoord sub_821272D0). The host numbers the later ones; a client
// makes its own copy of each when the host's updates name one it lacks.
namespace {
uint32_t g_chrs_made = 0;
// Cradle's closing scene of Trevelyan's fall spawns him and, if he isn't there
// two frames on, plays the short scene without the fall. A guest who got there
// first had no Trevelyan yet (the host makes him), so his PC played the other
// scene (2026-12-23). After a refused spawn the level's script on a client
// waits for the host's guard, a second at most.
constexpr uint32_t kCradleStage = 41;
uint32_t g_script_chr = 0;  // whose script the interpreter runs
uint32_t g_held_chr = 0, g_held_until = 0, g_held_made = 0;
}  // namespace

extern "C" REX_FUNC(sub_82120E20) {
  __imp__sub_82120E20(ctx, base);
  g_chrs_made += ctx.r3.u32 != 0;
  if (ge::coop::g_net && ctx.r3.u32 != 0) ge::coop::NetChrAllocated(base, ctx.r3.u32);
}

// chrSpawnAtCoord (sub_821272D0, called by chrSpawnAtPad sub_821273E8 and
// chrSpawnAtChr sub_82127498: the scripts' spawn and clone commands). The
// level's own scripts run on every PC, so a client's script spawned guards of
// its own beside its copies of the host's (Surface 2). Online only the host
// spawns; on a client the spawn fails (0), and its copies come from the host.
extern "C" REX_FUNC(sub_821272D0) {
  if (ge::coop::g_net && ge::coop::NetIsClient()) {
    const int body = ctx.r3.s32;  // 8 Trevelyan
    static int logged = 0;
    if (logged++ < ge::coop::LogLimit(20)) REXKRNL_INFO("GECOOP client: a script's guard spawn (body {}) left to the host", ctx.r3.s32);
    if (LD32(base, kStageNum) == kCradleStage && body == 8 && g_script_chr != 0 && LD32(base, g_script_chr + 24) == 0) {
      g_held_chr = g_script_chr;
      g_held_until = LD32(base, 0x82F1E71Cu) + 60;
      g_held_made = g_chrs_made;
    }
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_821272D0(ctx, base);
}

// What happens to a guard's guns, hat and carried items. On the host each is
// recorded for the clients (ge_coop_net.cpp replays the same call on their
// copy of the guard); calls made inside another of these (a drop that drops
// several things) are part of the outer one.
namespace {
int g_event_depth = 0;
struct EventDepth {
  EventDepth() { ++g_event_depth; }
  ~EventDepth() { --g_event_depth; }
};
bool RecordGuardEvent(uint8_t* base, uint32_t chr) {
  if (g_event_depth != 0 || chr == 0 || !ge::coop::NetIsHost()) return false;
  const uint32_t prop = LD32(base, chr + 24);
  return prop != 0 && base[prop] == 3;
}
}  // namespace

// chrGiveWeapon (r3 chr, r4 model, r5 item, r6 flags; returns the gun's prop).
extern "C" REX_FUNC(sub_820E2FF8) {
  const uint32_t chr = ctx.r3.u32;
  const int32_t model = ctx.r4.s32, item = ctx.r5.s32, flags = ctx.r6.s32;
  const bool record = RecordGuardEvent(base, chr);
  {
    EventDepth depth;
    __imp__sub_820E2FF8(ctx, base);
  }
  if (record && ctx.r3.u32 != 0) ge::coop::NetHostGuardEvent(base, chr, ge::coop::kEvGiveWeapon, model, item, flags);
}

// hatCreateForChr (r3 chr, r4 model, r5 flags).
extern "C" REX_FUNC(sub_820E3EA0) {
  const uint32_t chr = ctx.r3.u32;
  const int32_t model = ctx.r4.s32, flags = ctx.r5.s32;
  const bool record = RecordGuardEvent(base, chr);
  {
    EventDepth depth;
    __imp__sub_820E3EA0(ctx, base);
  }
  if (record && ctx.r3.u32 != 0) ge::coop::NetHostGuardEvent(base, chr, ge::coop::kEvGiveHat, model, flags, 0);
}

// The fuse of a weapon a guard holds (its object's +130, 60ths of a second; -1:
// none, it lies there as a pickup). A thrown grenade's is set just before it
// leaves the hand.
static int32_t HeldFuse(uint8_t* base, uint32_t held) {
  if (held == 0 || base[held] != 4) return -1;
  const uint32_t obj = LD32(base, held + 8);
  return obj != 0 ? int16_t((base[obj + 130] << 8) | base[obj + 131]) : -1;
}
// It leaves his hand lit: its blast is the guard's.
static void GuardsLit(uint8_t* base, uint32_t held, int32_t fuse) {
  if (fuse >= 0) g_guards_items.insert(LD32(base, held + 8));
}

// chrDropItems (r3 chr): a guard that dies or gives up drops what it carries
// (its guns fall on its next tick: hidden flag 1).
extern "C" REX_FUNC(sub_8211F190) {
  const uint32_t chr = ctx.r3.u32;
  const bool record = RecordGuardEvent(base, chr);
  // A guard killed with a grenade ready to throw drops it with its fuse lit.
  const int32_t right = record ? HeldFuse(base, LD32(base, chr + 352)) : -1;
  const int32_t left = record ? HeldFuse(base, LD32(base, chr + 356)) : -1;
  GuardsLit(base, LD32(base, chr + 352), right);
  GuardsLit(base, LD32(base, chr + 356), left);
  {
    EventDepth depth;
    __imp__sub_8211F190(ctx, base);
  }
  if (record) ge::coop::NetHostGuardEvent(base, chr, ge::coop::kEvDropItems, right, left, 0);
}

// chrDropItem (r3 chr, r4 model, r5 weapon): the script makes a guard drop an
// item it did not hold (a key, a card).
extern "C" REX_FUNC(sub_82127680) {
  const uint32_t chr = ctx.r3.u32;
  const int32_t model = ctx.r4.s32, weapon = ctx.r5.s32;
  const bool record = RecordGuardEvent(base, chr);
  {
    EventDepth depth;
    __imp__sub_82127680(ctx, base);
  }
  if (record && ctx.r3.u32 != 0) ge::coop::NetHostGuardEvent(base, chr, ge::coop::kEvDropItem, model, weapon, 0);
}

// A hat shot off a guard (drop mode 4) flies away from the game's current
// player with random speeds and turns (objDrop sub_820DA640, 0x820DA980), and
// from the guard's middle instead of his head where he isn't on screen. Each PC
// threw it away from its own Bond with its own random numbers: on Frigate hats
// lay up to 419 units apart. The host chooses the throw, away from the Bond
// whose shot it was, and every PC uses that one.
namespace {
constexpr int32_t kDropHat = 4;
constexpr float kHatOverGuard = 66.0f;  // a guard's hat over his prop's place, standing
std::map<uint32_t, uint32_t> g_hats;    // hat (its prop) -> how it flies

// 32 bits: the direction (9), the speeds along x and z (5 each) and up (4), the
// turns about the three axes (3 each), in the game's own ranges.
uint32_t ChooseHatThrow(PPCContext& ctx, uint8_t* base, uint32_t guard) {
  ge::coop::GuestFrame call(ctx);
  const uint32_t player = LD32(base, ge::mp::kPlayerTable + 4 * (LD32(base, 0x82F1FC70u) & 3));
  const uint32_t bond = player != 0 ? LD32(base, player + 428) : 0;
  const float dx = bond != 0 ? LDF(base, guard + 12) - LDF(base, bond + 12) : 0.0f;
  const float dz = bond != 0 ? LDF(base, guard + 20) - LDF(base, bond + 20) : 1.0f;
  float turn = std::atan2(dx, dz) / 6.2831853f;
  if (turn < 0) turn += 1.0f;
  sub_8238CE40(ctx, base);  // the game's random number
  return (uint32_t(turn * 512.0f) & 511u) << 23 | (ctx.r3.u32 & 0x7FFFFFu);
}
}  // namespace

namespace ge::coop {
void PlanHat(uint32_t hat, uint32_t bits) {
  if (hat != 0) g_hats[hat] = bits;
}
void HatsReset() {
  g_hats.clear();
  g_guards_items.clear();
}
}  // namespace ge::coop

// objDrop (r3 the item's prop): it leaves the guard.
extern "C" REX_FUNC(sub_820DA640) {
  const uint32_t hat = ctx.r3.u32;
  const auto planned = g_hats.find(hat);
  if (planned == g_hats.end()) {
    __imp__sub_820DA640(ctx, base);
    return;
  }
  const uint32_t bits = planned->second;
  g_hats.erase(planned);
  const uint32_t guard = LD32(base, hat + 32), obj = LD32(base, hat + 8);
  const bool from_head = (base[hat + 1] & 2) != 0;
  __imp__sub_820DA640(ctx, base);
  const uint32_t flight = obj != 0 ? LD32(base, obj + 108) : 0;
  if (ctx.r3.u32 == 0 || flight == 0 || !(LD32(base, obj + 100) & 0x80u) || LD32(base, flight + 184) != uint32_t(kDropHat))
    return;
  const float angle = float(bits >> 23) / 512.0f * 6.2831853f;
  const auto part = [&](int shift, int size) { return float(bits >> shift & ((1u << size) - 1)) / float((1u << size) - 1); };
  constexpr float kSpeed = 3.3333333f, kTurns = 0.19634954f;
  STF(base, flight + 4, (1.0f + part(18, 5)) * kSpeed * std::sin(angle));
  STF(base, flight + 8, part(9, 4) * kSpeed);
  STF(base, flight + 12, (1.0f + part(13, 5)) * kSpeed * std::cos(angle));
  if (!from_head && guard != 0) {
    const float y = LDF(base, guard + 16) + kHatOverGuard;
    STF(base, hat + 16, y);
    STF(base, obj + 92, y);
  }
  ge::coop::GuestFrame call(ctx);
  for (int k = 0; k < 3; ++k) STF(base, call.args + 4 * k, (part(3 * k, 3) - 0.5f) * kTurns);
  ctx.r3.u64 = call.args;
  ctx.r4.u64 = flight + 32;
  sub_8210BA08(ctx, base);
  static int logged = 0;
  if (logged++ < ge::coop::LogLimit(40))
    REXKRNL_INFO("GECOOP hat {:08X} flies {:08X} from {:.0f} {:.0f} {:.0f}{}", hat, bits, LDF(base, hat + 12),
                 LDF(base, hat + 16), LDF(base, hat + 20), from_head ? "" : " (off screen)");
}

// propobjSetDropped (r3 prop, r4 mode): how a held gun or hat leaves a guard
// (a gun shot out of a hand, a surrender, a hat knocked off). Only a guard's
// held guns (chr+352 right, +356 left) and hat (chr+472) are recorded here.
extern "C" REX_FUNC(sub_820E0E18) {
  const uint32_t item = ctx.r3.u32;
  const int32_t mode = ctx.r4.s32;
  uint32_t owner = 0;
  int slot = -1;
  if (g_event_depth == 0 && item != 0 && ge::coop::NetIsHost()) {
    uint32_t prop = LD32(base, 0x82F3038Cu);  // active props
    for (int n = 0; prop != 0 && n < 2000 && slot < 0; ++n, prop = LD32(base, prop + 40)) {
      if (base[prop] != 3) continue;
      const uint32_t chr = LD32(base, prop + 8);
      if (chr == 0) continue;
      if (LD32(base, chr + 352) == item) slot = 0;
      else if (LD32(base, chr + 356) == item) slot = 1;
      else if (LD32(base, chr + 472) == item) slot = 2;
      if (slot >= 0) owner = chr;
    }
  }
  int32_t fuse = slot >= 0 ? HeldFuse(base, item) : -1;
  GuardsLit(base, item, fuse);
  if (slot == 2 && mode == kDropHat) {
    const uint32_t bits = ChooseHatThrow(ctx, base, LD32(base, owner + 24));
    ge::coop::PlanHat(item, bits);
    fuse = int32_t(bits);
  }
  {
    EventDepth depth;
    __imp__sub_820E0E18(ctx, base);
  }
  if (slot >= 0) ge::coop::NetHostGuardEvent(base, owner, ge::coop::kEvSetDropped, slot, mode, fuse);
}

// The AI interpreter (sub_82131968: r3 the chr or object, r4 3 for a chr, 1
// for a vehicle or aircraft). A vehicle's or aircraft's script moves it,
// spawns guards and sets the level's flags: online it runs on the host only
// (the clients show the host's vehicles, NetApplyVehicle). Chrs' scripts are
// stopped on the clients by the sub_8212FFE8 override.
extern "C" REX_FUNC(sub_82131968) {
  if (ctx.r4.u32 == 1 && ge::coop::g_net && !ge::coop::NetIsHost()) return;
  if (g_held_chr != 0 && ctx.r3.u32 == g_held_chr) {
    const uint32_t frame = LD32(base, 0x82F1E71Cu);
    const bool there = g_chrs_made != g_held_made;
    if (ge::coop::g_net && !there && frame < g_held_until && g_held_until - frame <= 60) return;
    REXKRNL_INFO("GECOOP client: the level's script goes on, the host's guard {}", there ? "is here" : "did not come");
    g_held_chr = 0;
  }
  const uint32_t outer = g_script_chr;
  g_script_chr = ctx.r4.u32 == 3 ? ctx.r3.u32 : 0;
  __imp__sub_82131968(ctx, base);
  g_script_chr = outer;
}

// Scripts' "move object to pad" (AI command 0x65, sub_82131968 at 0x821335D8,
// calling this with r3 the object and r4 the pad). Level scripts run on every PC
// and each rolls its own random numbers: Statue's flight recorder lay at another
// of its nine places on each PC, and the guest took one the host still had
// (2026-12-23). Guards' scripts, which move objects too, run on the host only.
// Online co-op: the host's move counts, and is sent to the clients (vehicles
// and aircraft are sent every frame anyway).
extern "C" REX_FUNC(sub_820D5098) {
  constexpr uint32_t kScriptMove = 0x8213369C;
  const uint32_t obj = ctx.r3.u32, pad = ctx.r4.u32;
  const bool script = ge::coop::g_net && uint32_t(ctx.lr) == kScriptMove && obj != 0;
  const bool vehicle = script && (base[obj + 3] == 39 || base[obj + 3] == 40);
  if (script && !vehicle && ge::coop::NetIsClient()) return;
  __imp__sub_820D5098(ctx, base);
  if (!script || vehicle || !ge::coop::NetIsHost()) return;
  const uint32_t pads = LD32(base, 0x82F303B8u), bound = LD32(base, 0x82F303BCu);
  int32_t number = -1;
  if (pads != 0 && pad >= pads && (pad - pads) % 44u == 0 && (pad - pads) / 44u < 10000u)
    number = int32_t((pad - pads) / 44u);
  if (bound != 0 && pad >= bound && (pad - bound) % 68u == 0 && (pad - bound) / 68u < 1000u && (number < 0 || bound > pads))
    number = 10000 + int32_t((pad - bound) / 68u);
  if (number >= 0) ge::coop::NetHostObjectToPad(base, LD32(base, obj + 16), number);
}

// Things thrown (sub_820D6278: a projectile's path this frame against the
// props near it). An object or guard marked as on screen (prop+1 bit 2) is
// tested against its drawn matrices, which are in the view of the Bond whose
// pass drew it last; the path is turned into the CURRENT Bond's view. A PC
// that runs several Bonds draws with one and throws with another: on Surface 2
// the guest's mine stopped in mid-air on the host, 120 units from the
// helicopter it had "hit", and the objective failed (2026-12-23). In co-op the
// view each prop was last drawn with is kept, and the test uses that one. A
// prop the current pass doesn't see but another Bond's pass of the last frame
// did still has its matrices from then, and is tested with them: off screen
// only a box round the whole prop counts, which for the helicopter begins far
// out in the air.
struct DrawnView {
  uint32_t prop = 0, frame = 0;
  uint8_t to_view[64], to_world[64];  // the Bond's matrices (player +4484, +4492), as in guest memory
};
constexpr uint32_t kFirstProp = 0x82F1FCF0, kPropSize = 80, kPropCount = 1024;
constexpr uint32_t kToView = 4484, kToWorld = 4492;
static DrawnView g_drawn_view[kPropCount];

static DrawnView* DrawnViewOf(uint32_t prop) {
  const uint32_t n = (prop - kFirstProp) / kPropSize;
  return prop >= kFirstProp && n < kPropCount ? &g_drawn_view[n] : nullptr;
}

struct KeepDrawnView {  // after the prop's tick, on every way out of it
  uint8_t* base;
  uint32_t prop;
  ~KeepDrawnView() {
    if (!ge::coop::g_net) return;
    if (base[prop] == 4) ge::coop::NetItemTick(base, prop);
    DrawnView* d = DrawnViewOf(prop);
    if (d == nullptr) return;
    const uint32_t player = LD32(base, 0x82F1FAAC);
    const uint32_t view = player ? LD32(base, player + kToView) : 0, world = player ? LD32(base, player + kToWorld) : 0;
    if (!(base[prop + 1] & 2) || view == 0 || world == 0) return;
    d->prop = prop;
    d->frame = g_level_frames;
    std::memcpy(d->to_view, base + view, 64);
    std::memcpy(d->to_world, base + world, 64);
  }
};

// The test of one object (sub_820D5C08) or guard (sub_820D5F58): origin and
// dir are the path in the world, view_origin and view_dir the same in the
// Bond's view (the caller's, put back after).
template <void (*kTest)(PPCContext&, uint8_t*)>
static void TestInDrawnView(PPCContext& ctx, uint8_t* base, uint32_t prop, uint32_t origin, uint32_t dir,
                            uint32_t view_origin, uint32_t view_dir) {
  // A chr or object without a model (being removed): nothing to hit. The game
  // would read the model's size from address 8 and crash (seen once, a guest
  // that had just thrown Bunker 1's key, 2026-12-23).
  if (ge::coop::g_net && prop != 0) {
    const uint32_t thing = LD32(base, prop + 8);
    if (thing == 0 || LD32(base, thing + (base[prop] == 3 || base[prop] == 6 ? 28 : 20)) == 0) {
      ctx.r3.u64 = 0;
      return;
    }
  }
  const uint32_t player = LD32(base, 0x82F1FAAC);
  for (int k = 0; prop != 0 && LD32(base, prop + 32) != 0 && k < 8; ++k) prop = LD32(base, prop + 32);
  const DrawnView* d = ge::coop::g_net && prop != 0 ? DrawnViewOf(prop) : nullptr;
  if (d != nullptr && (d->prop != prop || d->frame + 1 < g_level_frames)) d = nullptr;
  if (d == nullptr || player == 0 || LD32(base, player + kToView) == 0 ||
      ((base[prop + 1] & 2) && std::memcmp(d->to_view, base + LD32(base, player + kToView), 64) == 0)) {
    kTest(ctx, base);
    return;
  }
  static uint32_t scratch = 0;
  if (scratch == 0) scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(128);
  if (scratch == 0) {
    kTest(ctx, base);
    return;
  }
  uint8_t saved_origin[12], saved_dir[12];
  std::memcpy(saved_origin, base + view_origin, 12);
  std::memcpy(saved_dir, base + view_dir, 12);
  const uint32_t saved_view = LD32(base, player + kToView), saved_world = LD32(base, player + kToWorld);
  std::memcpy(base + scratch, d->to_view, 64);
  std::memcpy(base + scratch + 64, d->to_world, 64);
  std::memcpy(base + view_origin, base + origin, 12);
  std::memcpy(base + view_dir, base + dir, 12);
  {
    ge::coop::GuestFrame call(ctx);
    ctx.r3.u64 = scratch;
    ctx.r4.u64 = view_origin;
    sub_8210B6E0(ctx, base);  // the point by the matrix
    ctx.r3.u64 = scratch;
    ctx.r4.u64 = view_dir;
    sub_8210B5C8(ctx, base);  // the direction by its rotation
  }
  ST32(base, player + kToView, scratch);
  ST32(base, player + kToWorld, scratch + 64);
  const uint8_t seen = base[prop + 1] & 2;
  base[prop + 1] |= 2;
  kTest(ctx, base);
  if (!seen) base[prop + 1] &= uint8_t(~2);
  ST32(base, player + kToView, saved_view);
  ST32(base, player + kToWorld, saved_world);
  std::memcpy(base + view_origin, saved_origin, 12);
  std::memcpy(base + view_dir, saved_dir, 12);
}

// A thrown item sticks to a prop (sub_820D7648: r3 the item, r4 the prop, r5
// its model, r6 the part; returns 1 if it did): only to one on screen, placed
// by the prop's drawn matrices. The same view as the test above, then.
extern "C" REX_FUNC(sub_820D7648) {
  uint32_t root = ctx.r4.u32;
  const uint32_t parent = root, player = LD32(base, 0x82F1FAAC);
  for (int k = 0; root != 0 && LD32(base, root + 32) != 0 && k < 8; ++k) root = LD32(base, root + 32);
  const DrawnView* d = ge::coop::g_net && root != 0 ? DrawnViewOf(root) : nullptr;
  if (d == nullptr || d->prop != root || d->frame + 1 < g_level_frames || player == 0) {
    __imp__sub_820D7648(ctx, base);
    return;
  }
  static uint32_t scratch = 0;
  if (scratch == 0) scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(64);
  if (scratch == 0) {
    __imp__sub_820D7648(ctx, base);
    return;
  }
  const uint32_t saved = LD32(base, player + kToWorld);
  const uint8_t seen = base[parent + 1] & 2;
  std::memcpy(base + scratch, d->to_world, 64);
  ST32(base, player + kToWorld, scratch);
  base[parent + 1] |= 2;
  __imp__sub_820D7648(ctx, base);
  if (!seen) base[parent + 1] &= uint8_t(~2);
  ST32(base, player + kToWorld, saved);
}

// "Item N lies still in the level" (sub_820DC8E0, AI command 0x57: returns the
// object). It looks at every prop and what hangs on it. A match's Bonds hold
// their weapon as such a prop: taking Surface 2's mine in hand counted as
// having thrown it away and failed the objective (2026-12-23). Solo's Bond has
// none, so in co-op the Bonds are left out; so is an item another PC threw
// until that PC has said where it stuck.
extern "C" REX_FUNC(sub_820DC8E0) {
  if (!ge::coop::g_net) {
    __imp__sub_820DC8E0(ctx, base);
    return;
  }
  const uint32_t item = ctx.r3.u32;
  uint32_t found = 0;
  uint32_t prop = LD32(base, 0x82F3038Cu);
  for (int n = 0; prop != 0 && n < 3000 && found == 0; ++n, prop = LD32(base, prop + 40)) {
    if (base[prop] == 6) continue;
    ge::coop::GuestFrame call(ctx);
    ctx.r3.u64 = item;
    ctx.r4.u64 = prop;
    sub_820DC860(ctx, base);
    const uint32_t obj = ctx.r3.u32;
    if (obj == 0 || (LD32(base, obj + 100) & 0x80)) continue;  // none, or still flying
    if (ge::coop::NetItemUnplaced(base, LD32(base, obj + 16))) continue;
    found = obj;
  }
  ctx.r3.u64 = found;
}

// r3 the object, r4 the path's start, r6 its direction, r8/r9 both in the view.
extern "C" REX_FUNC(sub_820D5C08) {
  TestInDrawnView<__imp__sub_820D5C08>(ctx, base, LD32(base, ctx.r3.u32 + 16), ctx.r4.u32, ctx.r6.u32, ctx.r8.u32,
                                       ctx.r9.u32);
}

// A bullet's test of one guard (sub_8211F7D0, r3 its prop): it reads the
// model's size first, as those two do.
extern "C" REX_FUNC(sub_8211F7D0) {
  if (ge::coop::g_net) {
    const uint32_t chr = LD32(base, ctx.r3.u32 + 8);
    if (chr == 0 || LD32(base, chr + 28) == 0) return;
  }
  __imp__sub_8211F7D0(ctx, base);
}

// r3 the chr, r4 the path's start, r5 its direction, r7/r8 both in the view.
extern "C" REX_FUNC(sub_820D5F58) {
  TestInDrawnView<__imp__sub_820D5F58>(ctx, base, LD32(base, ctx.r3.u32 + 24), ctx.r4.u32, ctx.r5.u32, ctx.r7.u32,
                                       ctx.r8.u32);
}

// "Is this guard on screen", "is my room on screen", "is that pad's room on
// screen" (AI commands 0x42-0x44, ge_config.toml and sub_8212B7F0): the
// scripts run on the host and only knew its own screen. In Control Natalya
// waited at the computer for as long as only the guest watched her
// (2026-12-23). A client's screen counts too.
void ge_coop_ai_chr_on_screen(PPCRegister& r22, PPCRegister& r11) {
  if (!ge::coop::g_net || (r11.u32 & 2)) return;
  uint8_t* base = REX_KERNEL_MEMORY()->virtual_membase();
  if (ge::coop::NetClientSeesGuard(LD32(base, r22.u32 + 24))) r11.u64 |= 2;
}
void ge_coop_ai_room_on_screen(PPCRegister& r3, PPCRegister& r11) {
  if (ge::coop::g_net && r11.u32 == 0 && ge::coop::NetClientSeesRoom(r3.u32)) r11.u64 = 1;
}
// "Is Bond dead" (AI command 0xEB, ge_config.toml). The levels' ending scripts
// ask it while they wait for Bond at the exit, and give up for good on a yes:
// solo's Bond never comes back. The scripts run on every PC and looked at that
// PC's own Bond, so once every Bond had died and come back no PC had a script
// left to end the mission (Jungle, 2026-12-23; 19 missions ask it), and one who
// had died saw no closing scene. Yes only when no Bond is up and none can come
// back: the mission has failed then (MissionEndFrame).
void ge_coop_ai_bond_dead(PPCRegister& r11) {
  if (!ge::coop::g_net || r11.u32 == 0) return;
  uint8_t* base = REX_KERNEL_MEMORY()->virtual_membase();
  if (!AllBondsDown(base)) {
    r11.u64 = 0;
    return;
  }
  for (int i = 0; i < 4; ++i)  // who is still in the match only the host knows
    if (LD32(base, ge::mp::kPlayerTable + 4 * i) != 0 && !ge::coop::OutOfRespawns(i) &&
        (!ge::coop::NetIsHost() || ge::coop::NetPlayerPresent(base, i)))
      r11.u64 = 0;
}
// A closing scene's camera switch (0xD5), fades (0xDA, 0xDB) and sounds (0xC4)
// in a guard's script, which runs on the host only: Egyptian's ends on Baron
// Samedi's own, and a guest's picture stayed on the shot before it
// (2026-12-23). Sent to the clients, whose copy of the guard runs that command.
// (Bond's own script in a scene runs on every PC.)
void ge_coop_ai_scene_command(PPCRegister& r22, PPCRegister& r31) {
  if (!ge::coop::g_net || r22.u32 == 0 || r31.u32 == 0) return;
  uint8_t* base = REX_KERNEL_MEMORY()->virtual_membase();
  if (LD32(base, 0x82F1F920u) == 7 && ge::coop::NetHostSceneCommand(base, r22.u32, r31.u32)) g_scene_guard = r22.u32;
}
// Silo's and Bunker 2's countdowns end with explosions around Bond that never
// stop: the mission is lost, solo ends it with his death. A Bond who came back
// was blown up again and again, and the mission never failed (2026-12-23).
void ge_coop_ai_blown_up(PPCRegister& r31) {
  (void)r31;
  if (ge::coop::g_net) ge::coop::RulesNoWayBack();
}
// The same explosions, from planted plastique that was hit (sub_820E0538's
// weapon tick, r3 = 120 frames): Silo is lost then too. Only the PC whose copy
// was hit had them, for ever, and its Bond came back into them each time
// (2026-12-24). Not in a closing scene, where nobody can be hurt.
extern "C" REX_FUNC(sub_820B5808) {
  constexpr uint32_t kPlastiqueReturn = 0x820E06B0u;
  const bool plastique = uint32_t(ctx.lr) == kPlastiqueReturn;
  __imp__sub_820B5808(ctx, base);
  if (!ge::coop::g_net || !plastique || LD32(base, 0x82F1F920u) == 7) return;
  ge::coop::RulesNoWayBack();
  ge::coop::NetShare(base, ge::coop::kShareBlownUp, {});
  REXKRNL_INFO("GECOOP plastique went off here; the others are told");
}
extern "C" REX_FUNC(sub_8212B7F0) {
  const uint32_t chr = ctx.r3.u32;
  int32_t pad = ctx.r4.s32;
  __imp__sub_8212B7F0(ctx, base);
  if (!ge::coop::g_net || ctx.r3.u32 != 0) return;
  if (pad == 9000) pad = int16_t((base[chr + 276] << 8) | base[chr + 277]);  // the chr's own pad
  if (pad < 0) return;
  const uint32_t rec = pad < 10000 ? LD32(base, 0x82F303B8u) + 44u * uint32_t(pad)
                                   : LD32(base, 0x82F303BCu) + 68u * uint32_t(pad - 10000);
  const uint32_t tile = LD32(base, rec + 40);
  if (tile != 0 && ge::coop::NetClientSeesRoom(base[tile + 3])) ctx.r3.u64 = 1;
}

// A model's size on screen (sub_82119330: its file's radius x its scale). A
// guest's PC crashed here twice right after throwing Bunker 1's key: the model
// asked about was gone, or already given back (its file, +8, 0). Nothing to
// see then: size 0, and a note of who asked (2026-12-23).
extern "C" REX_FUNC(sub_82119330) {
  const uint32_t model = ctx.r3.u32;
  if (model != 0 && LD32(base, model + 8) != 0) {
    __imp__sub_82119330(ctx, base);
    return;
  }
  static int logged = 0;
  if (logged < ge::coop::LogLimit(40)) {
    ++logged;
    const auto prop_of = [&](uint32_t p) {
      return p >= 0x82000000u && p < 0x84000000u && base[p] >= 1 && base[p] <= 8 ? int(base[p]) : -1;
    };
    REXKRNL_WARN("GECOOP: model {:08X} has no file, asked at {:08X} (r16 {:08X} type {}, r24 {:08X}, r29 {:08X}, r30 {:08X}, "
                 "r31 {:08X} type {})",
                 model, uint32_t(ctx.lr), ctx.r16.u32, prop_of(ctx.r16.u32), ctx.r24.u32, ctx.r29.u32, ctx.r30.u32,
                 ctx.r31.u32, prop_of(ctx.r31.u32));
  }
  ctx.f1.f64 = 0.0;
}

// The object tick (sub_820E4080, r3 = prop). Client: a vehicle or aircraft
// takes the host's position, facing, speeds and animation first, then ticks
// with the game clock at 0 (as the guards do) so that it moves no further on
// its own: it is drawn, and its collision and rooms follow, where the host
// has it, and its engine sound plays as there.
extern "C" REX_FUNC(sub_820E4080) {
  const uint32_t prop = ctx.r3.u32;
  const KeepDrawnView keep{base, prop};
  // Streets' tank driven on another PC: where that PC has it, its matrix,
  // collision and rooms worked out again as the driver's movement does.
  if (ge::coop::g_net && prop != 0 && ge::coop::NetApplyTank(ctx, base, prop)) {
    const uint32_t obj = LD32(base, prop + 8);
    {
      ge::coop::GuestFrame call(ctx);
      ctx.r3.u64 = obj;
      sub_820D4D08(ctx, base);
    }
    {
      ge::coop::GuestFrame call(ctx);
      ctx.r3.u64 = obj;
      sub_820D0458(ctx, base);
    }
  }
  if (ge::coop::g_net && ge::coop::NetIsClient() && prop != 0 && ge::coop::NetApplyVehicle(ctx, base, prop)) {
    constexpr uint32_t kClock[3] = {0x82F1E710, 0x82F1E714, 0x82F1E720};
    uint32_t saved[3];
    for (int k = 0; k < 3; ++k) {
      std::memcpy(&saved[k], base + kClock[k], 4);
      std::memset(base + kClock[k], 0, 4);
    }
    __imp__sub_820E4080(ctx, base);
    for (int k = 0; k < 3; ++k) std::memcpy(base + kClock[k], &saved[k], 4);
    return;
  }
  const uint32_t object = ge::coop::g_net && prop != 0 && base[prop] == 1 ? LD32(base, prop + 8) : 0;
  const bool drone_gun = object != 0 && base[object + 3] == 13;
  if (drone_gun) ge::coop::DroneGunBegin(base, prop);
  __imp__sub_820E4080(ctx, base);
  if (drone_gun) ge::coop::DroneGunEnd();
}

// The frame's player order (0x82F1FC78), shuffled every frame (sub_820C9FC8,
// N64 randomizePlayerOrder). Work the game does once a frame is done for the
// player that comes first (sub_820CA060 == 0: the level's fog for the frame
// among it), and in a solo game that is always the one player. In an online
// co-op game every PC simulates all the Bonds, so about every other frame the
// fog was worked out for a teammate somewhere else and this PC's picture got
// that player's fog: the walls and floor brightened and dimmed from frame to
// frame while the players were apart (j saw it 2026-12-20; both PCs, both
// renderers). The player this PC shows now always comes first.
namespace ge::coop { int SpectateShownPlayer(uint8_t* base); }  // ge_coop_spectate.cpp
REXCVAR_DEFINE_BOOL(ge_coop_shown_first, true, "Debug",
                    "Online co-op: the player this PC shows comes first in the frame's player order");
extern "C" REX_FUNC(sub_820C9FC8) {
  if (ge::mp::Large()) {
    ge::mp::ShuffleOrder(ctx, base);
    return;
  }
  __imp__sub_820C9FC8(ctx, base);
  if (!g_coop_active || !ge::coop::g_net || !REXCVAR_GET(ge_coop_shown_first)) return;
  int shown = ge::coop::SpectateShownPlayer(base);  // a teammate's view while spectating
  for (int i = 0; shown < 0 && i < 4; ++i) {
    const uint32_t p = LD32(base, kPlayerTable + 4u * static_cast<uint32_t>(i));
    if (p != 0 && static_cast<int32_t>(LD32(base, p + 8528u)) != -1) shown = i;  // this PC's own view
  }
  if (shown < 0) return;
  constexpr uint32_t kOrder = ge::mp::kPlayerOrder;
  for (uint32_t k = 1; k < 4; ++k) {
    if (static_cast<int32_t>(LD32(base, kOrder + 4u * k)) != shown) continue;
    ST32(base, kOrder + 4u * k, LD32(base, kOrder));
    ST32(base, kOrder, static_cast<uint32_t>(shown));
    break;
  }
}

// Dam's remastered fog. For this one level, in this one look, sub_82118168 moves
// the far end of the fog with the current player's place (0x82F1FAAC, +1468): the
// valley is closed in at the gate and opens up on the dam. It runs once a frame,
// after every Bond has been simulated, so with several players it read whoever
// came last: a teammate. With three players that changed from frame to frame and
// the far mountains flickered in and out of the fog (j, 2026-12-30). The fog now
// follows the player this PC shows (the first one here in split screen).
REXCVAR_DEFINE_BOOL(ge_dam_fog_own_player, true, "Debug",
                    "Dam's remastered fog follows the player this PC shows, not a teammate");
extern "C" REX_FUNC(sub_82118168) {
  constexpr uint32_t kCurrentPlayer = 0x82F1FAACu;
  const uint32_t current = LD32(base, kCurrentPlayer);
  uint32_t shown_player = 0;
  if (current != 0 && REXCVAR_GET(ge_dam_fog_own_player)) {
    int shown = g_coop_active && ge::coop::g_net ? ge::coop::SpectateShownPlayer(base) : -1;
    for (int i = 0; shown < 0 && i < 4; ++i) {
      const uint32_t p = LD32(base, kPlayerTable + 4u * static_cast<uint32_t>(i));
      if (p != 0 && static_cast<int32_t>(LD32(base, p + 8528u)) >= 0) shown = i;
    }
    if (shown >= 0) shown_player = LD32(base, kPlayerTable + 4u * static_cast<uint32_t>(shown));
  }
  if (shown_player != 0) ST32(base, kCurrentPlayer, shown_player);
  __imp__sub_82118168(ctx, base);
  if (shown_player != 0) ST32(base, kCurrentPlayer, current);
}

// The watch in online co-op. In a match START opens the match's short pause
// menu, which has no objectives, briefing or equipment (j, 2026-12-29). This
// PC's Bond now raises his watch as in a solo mission; a Bond who is down keeps
// the match's menu, and the scores (Back) stay with the match.
namespace {
constexpr uint32_t kWatchState = 744, kMatchMenuOpen = 8260, kBondDown = 480;
constexpr uint32_t kPadStart = 0x1000u, kPadBack = 0x100000u;

uint32_t ThisPcPlayer(uint8_t* base) {
  const int me = ge::coop::ThisPcBond(base);
  return me < 0 ? 0u : LD32(base, ge::mp::kPlayerTable + 4u * uint32_t(me));
}
bool CoopWatchOn(uint8_t* base) {
  return ge::coop::g_net && g_coop_active && REXCVAR_GET(ge_coop_watch) && !g_mission_ended;
}
// START also brings a dead Bond back. The same press then raised the watch while
// his guns were still being set up, which dropped the watch's request for his left
// hand: it waited for it for good, and he could not turn (audit, 2026-12-31).
constexpr uint32_t kLevelFrame = 0x82F1E71Cu, kStartAfterDeath = 30;
uint32_t g_down_frame = 0;  // the last frame this PC's Bond was down
bool g_was_down = false;
bool JustCameBack(uint8_t* base) {
  if (g_was_down && LD32(base, kLevelFrame) - g_down_frame >= kStartAfterDeath) g_was_down = false;
  return g_was_down;
}
// The input of the Bond being ticked (pressed: his new buttons) is the watch's.
bool CoopWatchTakesStart(uint8_t* base, uint32_t pressed) {
  const uint32_t player = LD32(base, 0x82F1FAACu);
  if (player == 0 || player != ThisPcPlayer(base) || JustCameBack(base)) return false;
  if (LD32(base, player + kWatchState) != 0) return true;  // up: lower it
  return CoopWatchOn(base) && LD32(base, player + kMatchMenuOpen) == 0 && (pressed & kPadStart) != 0;
}
}  // namespace

namespace ge::coop {
// The player whose view this PC shows.
int ThisPcBond(uint8_t* base) {
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = LD32(base, ge::mp::kPlayerTable + 4u * uint32_t(i));
    if (p != 0 && int32_t(LD32(base, p + 8528u)) >= 0) return i;  // has a viewport here
  }
  return -1;
}

uint32_t WatchReader(uint8_t* base) {
  if (!g_net || !g_coop_active) return 0;
  const uint32_t player = ThisPcPlayer(base);
  if (player == 0) return 0;
  const uint32_t state = LD32(base, player + kWatchState);
  return state == 5 || state == 12 ? player : 0;  // the states that stop a solo game
}
}  // namespace ge::coop

// Every frame: when this PC's Bond was last down (the watch's tick rests then).
void ge_coop_watch_tick(uint8_t* base) {
  const uint32_t player = ge::coop::g_net ? ThisPcPlayer(base) : 0;
  if (player == 0 || LD32(base, player + kBondDown) == 0) return;
  g_down_frame = LD32(base, kLevelFrame);
  g_was_down = true;
}

// The game stopped for the watch (0x82F1E70C, set by its tick sub_820B8738).
// Online it goes on: the host runs the guards for everyone.
extern "C" REX_FUNC(sub_8209F578) {
  if (ge::coop::g_net && (uint32_t(ctx.lr) == 0x820B90F0u || uint32_t(ctx.lr) == 0x820B9110u ||
                          uint32_t(ctx.lr) == 0x820B90ECu))
    ctx.r3.u64 = 0;
  __imp__sub_8209F578(ctx, base);
}

// The watch's tick. A Bond killed while he reads it lowers it (sub_820BEBD0),
// but its last step waits for the gun to come back up, which a dead Bond's never
// does: the watch stayed half open and he could not come back. Solo, the mission
// is over then. End it as that step does (0x820B8E34).
extern "C" REX_FUNC(sub_820B8738) {
  __imp__sub_820B8738(ctx, base);
  if (!ge::coop::g_net) return;
  const uint32_t player = LD32(base, 0x82F1FAACu);
  if (player == 0) return;
  const bool down = LD32(base, player + kBondDown) != 0;
  // Raising (1) and the short way down (9) each wait for a hand, a third of a
  // second at most. Whatever else drops that request must not hold him for good:
  // ask again, or put the watch away.
  constexpr uint32_t kWatchSteps = 736, kWatchTicks = 740, kStuckTicks = 120;
  const uint32_t state = LD32(base, player + kWatchState);
  const bool stuck = !down && (state == 1 || state == 9) && LD32(base, player + kWatchTicks) > kStuckTicks;
  if (stuck && state == 1) {
    ST32(base, player + kWatchSteps, 0);  // the next tick is its first again
    ST32(base, player + kWatchTicks, 0);
    REXKRNL_INFO("GECOOP watch: did not come up, asking again");
    return;
  }
  if (!(down && state == 8) && !stuck) return;
  ge::coop::GuestFrame call(ctx);
  const auto run = [&](PPCFunc* f, uint32_t a, uint32_t b) {
    ctx.r3.u64 = a;
    ctx.r4.u64 = b;
    f(ctx, base);
  };
  run(sub_820A64C0, 8, 1);
  run(sub_820A5560, 4, 1);
  ST32(base, player + 4736, LD32(base, player + 4736) & ~1u);
  ST32(base, 0x82F1F968u, LD32(base, 0x82F1F968u) & ~1u);
  run(sub_820DF8B0, 4, 1);
  for (const uint32_t at : {736u, 740u, kWatchState}) ST32(base, player + at, 0);
  REXKRNL_INFO("GECOOP watch: put away ({})", down ? "its Bond is down" : "it did not go down");
}

// Buttons just pressed (r3 the pad, r4 the buttons), as the match's pause menu
// (sub_8213BF80) asks to open: START is the watch's, and neither START nor Back
// opens the menu over a raised watch.
// (g_swallow_buttons: a page of the lobby whose press has been dealt with, ge_native_menu.cpp.)
namespace ge::coop { bool g_swallow_buttons = false; }
extern "C" REX_FUNC(sub_820A05B8) {
  const uint32_t lr = uint32_t(ctx.lr);
  __imp__sub_820A05B8(ctx, base);
  if (ge::coop::g_swallow_buttons) ctx.r3.u64 = 0;
  if (!ge::coop::g_net || (lr != 0x8213C5C4u && lr != 0x8213C608u)) return;
  const uint32_t player = LD32(base, 0x82F1FAACu);
  if (player == 0 || player != ThisPcPlayer(base)) return;
  if (LD32(base, player + kWatchState) != 0 ||
      (lr == 0x8213C5C4u && CoopWatchOn(base) && LD32(base, player + kBondDown) == 0))
    ctx.r3.u64 = 0;
}

// The watch's Abort Mission, confirmed: solo it goes to the menus on its own
// (stage 90, sub_820AE4C0) and marks the mission given up. Online it leaves the
// match, as Quit in the match's pause menu does (0x8213B894).
extern "C" REX_FUNC(sub_820AE4C0) {
  if (!ge::coop::g_net || uint32_t(ctx.lr) != 0x820C7548u) {
    __imp__sub_820AE4C0(ctx, base);
    return;
  }
  REXKRNL_INFO("GECOOP watch: mission aborted; this PC leaves the match");
  ge::coop::GuestFrame call(ctx);
  sub_82160588(ctx, base);
  if (ctx.r3.u32 == 0) {
    sub_82139AD8(ctx, base);
    return;
  }
  sub_82160DE0(ctx, base);
  ctx.r3.u64 = 27;
  sub_820EA498(ctx, base);
  ctx.r3.u64 = 90;
  sub_820AE350(ctx, base);
}
// ... and what solo does with the save after it.
extern "C" REX_FUNC(sub_82108EA8) {
  if (ge::coop::g_net && uint32_t(ctx.lr) == 0x820C7558u) {
    ST32(base, 0x82F60FD0u, 0);  // given up: read by the solo menus only
    return;
  }
  __imp__sub_82108EA8(ctx, base);
}

// The game's player count. ctx.lr is the caller's return address.
extern "C" REX_FUNC(sub_820C9AF0) {
  const uint32_t lr = static_cast<uint32_t>(ctx.lr);
  ctx.r3.u64 = ge::mp::PlayerCount(base);
  if (!g_coop_active) return;
  const int real = ctx.r3.s32;
  if (real <= 1) return;
  bool solo = REXCVAR_GET(ge_coop_rules) && IsRuleSite(lr);
  // A Bond's body and head (sub_820B5A38, for the current player). One player:
  // Bond in the mission's costume, so with 3 or 4 players every Bond looked the
  // same. More: the character the player picked on the lobby's player card
  // (sub_820EB968/sub_820EBA28: [0x8272B3EC + 4 * player], -1 = the player's
  // own number; the match's character table 0x8272BA80, 0 = Bond), made as a
  // match makes it (0x820B5C40: sub_82135F20, like a guard, hands not locked).
  // A player who picked Bond keeps the solo path: the mission's costume.
  if (ge::coop::g_net && (lr == 0x820B5AC4u || lr == 0x820B5C40u)) {
    const uint32_t player = LD32(base, 0x82F1FC70u);
    int32_t character = player < 4 ? static_cast<int32_t>(LD32(base, ge::mp::kCharacters + 4u * player)) : 0;
    if (character < 0) character = static_cast<int32_t>(player);
    const bool costume = !REXCVAR_GET(ge_coop_lobby_characters) || character == 0;
    solo = costume;
    if (lr == 0x820B5AC4u)
      REXKRNL_INFO("GECOOP player {} looks like character {}{}", player, character,
                   costume ? " (Bond: the mission's costume)" : "");
  }
  {
    std::lock_guard lock(g_site_mutex);
    const std::string real_text = REXCVAR_GET(ge_coop_real_sites);
    if (real_text != g_real_text) {
      g_real_text = real_text;
      ParseSites(real_text, g_real_extra);
    }
    const std::string solo_text = REXCVAR_GET(ge_coop_solo_sites);
    if (solo_text != g_solo_text) {
      g_solo_text = solo_text;
      ParseSites(solo_text, g_solo_extra);
    }
    if (g_real_extra.count(lr)) solo = false;
    if (g_solo_extra.count(lr)) solo = true;
    // Online co-op deaths: the per-frame death handler (sub_820BF968) asks
    // after the death fade (0x820BFC3C) and when a Bond falls (0x820BFAAC,
    // death tune). One player: the mission is failed; more: wait for START
    // and respawn, as in a match. Online the mission ends for every PC
    // together: the host ends the match when every Bond is down with no
    // respawns left (MissionEndFrame), not each PC's own mission-failed screen.
    if (ge::coop::g_net && (lr == 0x820BFC3Cu || lr == 0x820BFAACu)) solo = false;
    // A Bond's start (sub_820BF4A8, from the match's respawn): one player
    // skips the match's set-up of the Bond, and the match's code then crashed
    // (sub_8217E658: the player's body missing; seen in the first spike). The
    // test rig has always made this site real (--ge_coop_real_sites=820BF514);
    // a lobby-started mission now does the same.
    if (ge::coop::g_net && lr == 0x820BF514u) solo = false;
    // The intro's end (sub_820B5EF0, camera mode 4): one player removes the
    // body the intro showed Bond in; a match keeps it, for the other players
    // to see (removed, the game crashed drawing it: sub_8217E658).
    if (ge::coop::g_net && lr == 0x820B5F1Cu) solo = false;
    // START (sub_820B99E8, Bond's input): one player opens the watch; more
    // leave the button to the match's pause menu. This PC's Bond gets the watch
    // online too (CoopWatchTakesStart), and the game goes on while he reads it
    // (sub_8209F578 below).
    if (ge::coop::g_net && lr == 0x820B9E20u) solo = CoopWatchTakesStart(base, ctx.r28.u32 & ~ctx.r24.u32);
    // Another Bond's body (playerTick sub_820B4D48): one player hides it
    // (the onscreen flag cleared, never drawn), so co-op Bonds could not see
    // each other. More: the match's walk, fire and death animations for it.
    // Not while he drives the tank: solo, the driver has no body, and his legs
    // stuck out under the tank (j, 2026-12-29).
    if (ge::coop::g_net && lr == 0x820B4ECCu) solo = ge::coop::NetDrivesTank(ctx.r24.s32);  // r24: whose body
    // A Bond's gun in its body's hand (the gun tick sub_820AAE00). One player:
    // the gun is first-person only. More: when a gun is drawn the Bond's body
    // is given the weapon object to hold (sub_820C9F38, sites 0x820AC2A8 and
    // 0x820ACD6C), and it is taken away when the gun is put down (sub_820C9F20,
    // 0x820AC020); co-op Bonds were seen empty-handed by the others.
    if (ge::coop::g_net && (lr == 0x820AC2A8u || lr == 0x820ACD6Cu || lr == 0x820AC020u)) solo = false;
    // The tracers on a Bond's body (chr+384, chr+428), aged in the prop tick
    // (sub_820CF580). Another PC's shot sets one here (sub_8216E1D0)
    // whatever the count, but with one player nothing aged it: the tracer of a
    // teammate's last shot was drawn for good. j saw it with the watch laser on
    // Train, after the floor was cut (2026-12-24).
    if (ge::coop::g_net && lr == 0x820CF730u) solo = false;
    // One player: a Bond's shot counts double on Agent (0x82C86D48, meant for the
    // guards). A teammate takes the plain damage on every difficulty (r29 the prop
    // shot, 6 a Bond). Worked out on the shooter's PC only: the PC of the Bond that
    // is hit has no difficulty in its sum. (Blasts stay as in solo: a quarter on
    // Agent, all of it on 00 Agent.)
    if (ge::coop::g_net && lr == 0x82129328u && base[ctx.r29.u32] == 6) solo = false;
    if (g_sites_seen.insert(lr).second)
      REXKRNL_INFO("GECOOP count asked at {:08X} ({}): {} -> {}", lr, IsRuleSite(lr) ? "rule" : "loop/other",
                   real, solo ? 1 : real);
  }
  if (solo) ctx.r3.s64 = 1;
}

// A tracer's age (sub_820A34C8: r3 the tracer; +0 ticks so far, 128 and up =
// gone, +1 the weapon). The watch laser's lasts one picture: it is set after
// this frame's prop tick and gone at the next. A teammate's (chr+384, chr+428)
// comes in from the network before the tick, so it was gone before it was ever
// drawn. Its first tick only counts it, and the cut shows as it does for the
// player who is cutting.
extern "C" REX_FUNC(sub_820A34C8) {
  constexpr uint8_t kWatchLaser = 23;
  const uint32_t lr = static_cast<uint32_t>(ctx.lr), tracer = ctx.r3.u32;
  if (ge::coop::g_net && (lr == 0x820CF744u || lr == 0x820CF74Cu) && base[tracer] == 0 &&
      base[tracer + 1] == kWatchLaser) {
    base[tracer] = 1;
    return;
  }
  __imp__sub_820A34C8(ctx, base);
}

// Another PC's Bond fires (sub_8216E1D0: r3 the message, +64 0 = left hand; r4
// the player on the network; r5 the direction): his tracer, the bullet's mark
// and its sparks here, all from his gun's muzzle (hand+744, which his gun's
// first-person tick works out). A Bond in the mission's costume, as the host
// is unless he picks a character, has no gun model on the other PCs (his hands
// stay locked: his body lives in the gun's buffer, GiveStartKit), so the muzzle
// stayed 0, 0, 0 and the shot was dropped: nobody saw where he fired. It is
// worked out here from his eyes (+1500, look +1512, up +1524, the same on every
// PC), as measured on Bonds whose gun is there. The tracer of his body starts
// at the gun in its hand while that is on screen; off screen the game copies
// the muzzle there (player+8344), so that follows.
extern "C" REX_FUNC(sub_8216E1D0) {
  if (ge::coop::g_net && ctx.r4.u32 != 0) {
    const uint32_t hand = base[ctx.r3.u32 + 64] == 0 ? 1 : 0;
    const uint32_t weapon = LD32(base, ctx.r3.u32 + 68);
    uint32_t index = 4;
    {
      ge::coop::GuestFrame frame(ctx);
      ctx.r3.u64 = ctx.r4.u32;
      sub_82159128(ctx, base);
      index = ctx.r3.u32 & 0xFF;
    }
    const uint32_t player = index < 4 ? LD32(base, kPlayerTable + 4 * index) : 0;
    if (player != 0 && LD32(base, player + 8400 + 4 * hand) != 0) {
      const bool watch = weapon == 23;
      const float ahead = watch ? 28.f : 53.f, side = watch ? 0.f : hand ? -11.f : 11.f, down = watch ? 12.f : 14.f;
      float eye[3], look[3], up[3];
      for (uint32_t k = 0; k < 3; ++k) {
        eye[k] = LDF(base, player + 1500 + 4 * k);
        look[k] = LDF(base, player + 1512 + 4 * k);
        up[k] = LDF(base, player + 1524 + 4 * k);
      }
      const uint32_t muzzle = player + 2344 + 936 * hand + 744, body = player + 8344 + 12 * hand;
      const bool off_screen = std::memcmp(base + muzzle, base + body, 12) == 0;
      for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t a = (k + 1) % 3, b = (k + 2) % 3;
        const float right = look[a] * up[b] - look[b] * up[a];
        STF(base, muzzle + 4 * k, eye[k] + ahead * look[k] + side * right - down * up[k]);
      }
      if (off_screen) std::memcpy(base + body, base + muzzle, 12);
    }
  }
  __imp__sub_8216E1D0(ctx, base);
}

// Split screen. Solo missions keep the multiplayer screen layout (0x8272B424,
// read by sub_820EB800 / sub_820EB810) and the multiplayer player count
// (sub_820F6290, 1 outside multiplayer) out of the picture: sub_820CAB70 gives
// each player a viewport (player+8528) only for the first sub_820F6290()
// players, and the view size functions pick the split from the layout.
extern "C" REX_FUNC(sub_820EB800) {
  __imp__sub_820EB800(ctx, base);
  if (g_coop_active && !ge::coop::g_net) ctx.r3.s64 = REXCVAR_GET(ge_coop_layout);
}
extern "C" REX_FUNC(sub_820EB810) {
  __imp__sub_820EB810(ctx, base);
  if (g_coop_active && !ge::coop::g_net) {
    const int layout = REXCVAR_GET(ge_coop_layout);
    ctx.r3.s64 = layout < 1 || layout > 3 ? 4 : (layout < 3 ? 2 : 1);
  }
}
extern "C" REX_FUNC(sub_820F6290) {
  const uint32_t lr = static_cast<uint32_t>(ctx.lr);
  __imp__sub_820F6290(ctx, base);
  if (g_coop_active && !ge::coop::g_net && lr == 0x820CAB8C) {
    int made = 0;
    for (uint32_t i = 0; i < 4; ++i) made += LD32(base, kPlayerTable + 4 * i) != 0;
    ctx.r3.s64 = made;
  }
}

// Camera mode (sub_820B5F70, N64 bondviewSetCameraMode; one global mode at
// 0x82F1F920 for all players, while what each mode sets up is for the current
// player). The intro camera is one camera driven by whichever player ticks it;
// for now a co-op mission skips it and starts each player in first person.
// The intro modes are also where a solo mission sets up the level's sky, fog
// and Frigate's sea (sub_82117C90(stage, 0), the water record at 0x828587F0);
// mode 4 does it only when more than one player is counted, and that count
// site (0x820B6398) is a solo-rules site, so a co-op mission kept the title
// screen's fog and Frigate had no sea. Set it up here as the intro would.
extern "C" REX_FUNC(sub_820B5F70) {
  // The setup asks for the intro (mode 1) at the end of each player's call,
  // after a later player's call has started the fixed cameras' list again.
  if (ctx.r3.s32 == 1) IntroKeepCameras(base);
  bool skipped = false;
  if (g_coop_active && (!ge::coop::g_net || REXCVAR_GET(ge_coop_skip_intro)) && (ctx.r3.s32 == 1 || ctx.r3.s32 == 3)) {
    REXKRNL_INFO("GECOOP camera mode {} -> 4 (first person) for player {}", ctx.r3.s32, LD32(base, 0x82F1FC70));
    ctx.r3.s64 = 4;
    skipped = true;
  }
  __imp__sub_820B5F70(ctx, base);
  if (skipped) {
    sub_820AE360(ctx, base);  // the stage
    ctx.r4.s64 = 0;
    sub_82117C90(ctx, base);
  }
}

// The mission's intro in online co-op (j 2026-12-20: "could all players see
// the same cut scenes at the same time?"). A solo mission opens on its intro:
// camera mode 1, the fly-by (one of the setup's fixed cameras, the mission's
// name over it), mode 2, a fade, mode 3, the swirl round Bond, then mode 4,
// first person. START in the fly-by goes on to the fade; START in the swirl
// asks for its end (0x82F1F928 = 1; first person after a fade). The level
// timer counts from mode 4. The camera mode and the intro's counters are one
// set for all players (0x82F1F920..0x82F1F953), and every Bond's bondview tick
// (sub_820BDC80) runs them: a match ticks every Bond on every PC, so the intro
// ran once per Bond each frame and its swirl ran off into the sky. And the
// setup (sub_820BFF40, once per player, each call starting the lists again)
// keeps the fixed cameras for player 0 only, so a match had none and started
// on the swirl (and it spoilt the swirl: IntroKeepCameras). Online co-op plays
// the intro on every PC for its own Bond: player 0's fixed cameras are kept,
// the same one on every PC (the list's first, where a solo game picks one at
// random), so the fly-bys are the same length; the other Bonds' ticks run in
// first person, with the intro's globals and the level timer put back after;
// and the PCs keep in step: each tells the others how far its intro is, and
// one that is behind presses START for its Bond as its player would, so one
// player's START skips for everyone and nobody plays on while others watch.
// The match's spawn facing (FaceStartPad, ge_coop_rules.cpp), the intro's end
// (the count site 0x820B5F1C) and the match's pause menu (sub_8213BF80) are
// set to the solo intro's too.
namespace {
constexpr uint32_t kCameraMode = 0x82F1F920u;
constexpr uint32_t kIntroGlobals = 0x82F1F920u, kIntroGlobalsSize = 0x34u;
constexpr uint32_t kFixedCamList = 0x82F1F93Cu, kFixedCamCount = 0x82F1F940u, kFixedCam = 0x82F1F944u;
constexpr uint32_t kSwirlSkip = 0x82F1F928u;   // 1 once START asked for the swirl's end
constexpr uint32_t kSwirlPoint = 0x824240B8u;  // the swirl point it is at
constexpr uint32_t kLevelTimer = 0x82F1F41Cu;
constexpr uint32_t kIntroFrame = 0x82F1E71Cu;
constexpr uint32_t kStartButton = 0x1000u;  // the bondview tick's buttons (r5): N64 START
constexpr uint32_t kSwirl = 0x82F1F934u;  // the first swirl point (intro record type 3, 32 bytes each)
constexpr uint32_t kSwirlMax = 32;
struct Intro {
  bool kept = false;  // player 0's fixed cameras (list, count, the one shown)
  uint32_t cams[3] = {};
  uint32_t swirl = 0, swirl_points = 0;  // player 0's swirl points, as its setup left them
  uint8_t swirl_data[kSwirlMax * 32] = {};
  int last_progress = -1;
  uint32_t pressed_at = 0;   // the level frame of the last START pressed for this PC's Bond
  uint32_t others_done = 0;  // frames another PC has been past its intro while this one is in the swirl
} g_intro;

bool IntroPlays() { return g_coop_active && ge::coop::g_net && !REXCVAR_GET(ge_coop_skip_intro); }

// 0 not started, 1 fly-by, 2 its fade, 3 swirl, 4 swirl ending (START), 5 over.
int IntroProgress(uint8_t* base) {
  switch (LD32(base, kCameraMode)) {
    case 0: return 0;
    case 1: return 1;
    case 2: return 2;
    case 3: return LD32(base, kSwirlSkip) != 0 ? 4 : 3;
    default: return 5;
  }
}
}  // namespace

static void TankReset();
static void IntroReset() {
  g_intro = {};
  ge::coop::NetIntroReset();
  TankReset();
}

// The setup of each player's start (sub_820BFF40, the override below; it asks
// for mode 1 at its end): keep player 0's fixed cameras for the later players'
// calls. The setup also turns each swirl point's numbers from 16.16 fixed
// point into floats in place, in every player's call: the second call made
// them far too big (a point's 100 frames became 17096), so the swirl ran off
// and never ended. Put back what player 0's call made.
static void IntroKeepCameras(uint8_t* base) {
  if (!g_coop_active || !ge::coop::g_net) return;
  if (LD32(base, 0x82F1FC70u) == 0) {
    const uint32_t list = LD32(base, kFixedCamList);
    if (g_intro.kept && g_intro.cams[0] == list) return;
    g_intro.kept = true;
    g_intro.cams[0] = list;
    g_intro.cams[1] = LD32(base, kFixedCamCount);
    g_intro.cams[2] = list;  // the same on every PC
    ST32(base, kFixedCam, list);
    g_intro.swirl = LD32(base, kSwirl);
    g_intro.swirl_points = 0;
    if (g_intro.swirl != 0)
      while (g_intro.swirl_points < kSwirlMax && LD32(base, g_intro.swirl + 32u * g_intro.swirl_points) == 3)
        ++g_intro.swirl_points;
    std::memcpy(g_intro.swirl_data, base + g_intro.swirl, 32u * g_intro.swirl_points);
    REXKRNL_INFO("GECOOP intro: {} fixed cameras, showing {:08X}; {} swirl points at {:08X}", g_intro.cams[1], list,
                 g_intro.swirl_points, g_intro.swirl);
  } else if (g_intro.kept) {
    ST32(base, kFixedCamList, g_intro.cams[0]);
    ST32(base, kFixedCamCount, g_intro.cams[1]);
    ST32(base, kFixedCam, g_intro.cams[2]);
    if (g_intro.swirl != 0 && LD32(base, kSwirl) == g_intro.swirl)
      std::memcpy(base + g_intro.swirl, g_intro.swirl_data, 32u * g_intro.swirl_points);
  }
}

// Every frame (the frame hook): tell the others how far this PC's intro is.
static void IntroFrame(uint8_t* base) {
  if (!IntroPlays()) return;
  const int progress = IntroProgress(base);
  if (progress != g_intro.last_progress) {
    REXKRNL_INFO("GECOOP intro: this PC's at {} (camera mode {}, frame {})", progress, LD32(base, kCameraMode),
                 LD32(base, kIntroFrame));
    g_intro.last_progress = progress;
  }
  ge::coop::NetIntroReport(base, progress);
}

namespace ge::coop {
void IntroTickBegin(PPCContext& ctx, uint8_t* base, IntroTick& t) {
  t.swapped = false;
  if (!IntroPlays()) return;
  const uint32_t mode = LD32(base, kCameraMode);
  if (mode < 1 || mode > 3) return;
  const int me = ge::coop::ThisPcBond(base);
  if (me < 0) return;
  if (int(LD32(base, 0x82F1FC70u)) != me) {
    // Another PC's Bond: in first person; the intro stays this PC's Bond's.
    std::memcpy(t.globals, base + kIntroGlobals, kIntroGlobalsSize);
    t.timer = LD32(base, kLevelTimer);
    t.point = LD32(base, kSwirlPoint);
    ST32(base, kCameraMode, 4);
    t.swapped = true;
    return;
  }
  // This PC's Bond: keep up with the others.
  bool skipped = false;
  const int others = NetIntroOthers(skipped);
  const uint32_t frame = LD32(base, kIntroFrame);
  if (mode == 3 && others >= 5) ++g_intro.others_done;
  const char* why = nullptr;
  if (mode == 1 && others >= 2) why = "another PC is past the fly-by";
  else if (mode == 3 && LD32(base, kSwirlSkip) == 0 && skipped) why = "a player skipped the swirl";
  else if (mode == 3 && LD32(base, kSwirlSkip) == 0 && g_intro.others_done > 60) why = "another PC's intro is over";
  if (why != nullptr && frame - g_intro.pressed_at >= 10) {
    ctx.r5.u64 |= kStartButton;
    g_intro.pressed_at = frame;
    REXKRNL_INFO("GECOOP intro: START for this PC's Bond in camera mode {} ({}, frame {})", mode, why, frame);
  }
}

bool IntroBlocksPause(uint8_t* base) {
  if (!IntroPlays()) return false;
  const uint32_t mode = LD32(base, kCameraMode);
  return mode >= 1 && mode <= 3 && int(LD32(base, 0x82F1FC70u)) == ge::coop::ThisPcBond(base);
}

void IntroTickEnd(uint8_t* base, const IntroTick& t) {
  if (!t.swapped) return;
  std::memcpy(base + kIntroGlobals, t.globals, kIntroGlobalsSize);
  ST32(base, kLevelTimer, t.timer);
  ST32(base, kSwirlPoint, t.point);
}
}  // namespace ge::coop

// Streets' tank. Bond gets in by standing on it (sub_820B82A0: the tank his
// movement ran into, 0x82F1F8D8, and the one he stands on, 0x82F1F8DC) and
// pressing Use (bondmove sub_820B99E8: move mode 0x82F1F8D4 = 1); the tank's
// speed, turret and the rest follow it (0x82F1F8A0, 0x82F1F8D4..0x82F1F917).
// That state is one set for all players, but a match ticks every Bond on every
// PC: another PC's Bond's tick put it back each frame (the guest could not get
// in), and a Bond standing on the tank on another PC left this PC's Bond on it
// (Use would have put him in). Each other Bond's tick now runs with that Bond's
// own copy, this PC's Bond's put back after.
namespace {
constexpr uint32_t kTankGlobals = 0x82F1F8D4u, kTankGlobalsSize = 0x44u;
constexpr uint32_t kTankA0 = 0x82F1F8A0u;
constexpr uint32_t kMoveMode = 0x82F1F8D4u, kTankTouched = 0x82F1F8D8u, kTankUnder = 0x82F1F8DCu;
struct TankCopy {
  bool valid = false;
  uint8_t globals[kTankGlobalsSize] = {};
  uint32_t a0 = 0;
} g_tank[4];
}  // namespace

static bool g_tank_local_in = false;  // this PC's Bond was in the tank after its last tick

static void TankReset() {
  for (auto& t : g_tank) t = {};
  g_tank_local_in = false;
}

namespace ge::coop {
void TankTickBegin(uint8_t* base, TankTick& t) {
  t.swapped = false;
  if (!g_coop_active || !g_net) return;
  const int me = ge::coop::ThisPcBond(base);
  const uint32_t cur = LD32(base, 0x82F1FC70u);
  if (me < 0 || cur > 3 || int(cur) == me) return;
  std::memcpy(t.globals, base + kTankGlobals, kTankGlobalsSize);
  t.a0 = LD32(base, kTankA0);
  TankCopy& c = g_tank[cur];
  if (!c.valid) {  // first tick: on foot
    std::memcpy(c.globals, t.globals, kTankGlobalsSize);
    c.a0 = 0;
    ST32(c.globals, kMoveMode - kTankGlobals, 0);
    ST32(c.globals, kTankTouched - kTankGlobals, 0);
    ST32(c.globals, kTankUnder - kTankGlobals, 0);
    c.valid = true;
  }
  std::memcpy(base + kTankGlobals, c.globals, kTankGlobalsSize);
  ST32(base, kTankA0, c.a0);
  t.player = int(cur);
  t.swapped = true;
}

// After this PC's Bond's tick: once he has got in, his gun is the tank's
// cannon (item 32, the shells he took from the tank). Getting in gives him the
// item but left the pistol in his hand in co-op, firing it from the turret;
// next weapon found the cannon. Getting out puts his best gun back itself
// (bondmove does when the hand holds item 32).
void TankLocalAfterTick(PPCContext& ctx, uint8_t* base) {
  if (!g_coop_active || !g_net) return;
  const int me = ge::coop::ThisPcBond(base);
  if (me < 0 || int(LD32(base, 0x82F1FC70u)) != me) return;
  const uint32_t player = LD32(base, kPlayerTable + 4u * uint32_t(me));
  const bool in = player != 0 && LD32(base, kMoveMode) == 1 && LD32(base, kTankUnder) != 0;
  if (in && !g_tank_local_in && LD32(base, player + 2344u) != 32) {
    for (const auto [hand, item] : {std::pair<uint32_t, uint32_t>{1, 0}, {0, 32}}) {
      GuestFrame call(ctx);
      ctx.r3.u64 = hand;
      ctx.r4.u64 = item;
      sub_820A0CF8(ctx, base);
    }
    REXKRNL_INFO("GECOOP tank: player {} got in; the cannon asked for (gun in hand now {})", me,
                 int32_t(LD32(base, player + 2344u)));
  }
  g_tank_local_in = in;
}

void TankTickEnd(uint8_t* base, const TankTick& t) {
  if (!t.swapped) return;
  TankCopy& c = g_tank[t.player];
  std::memcpy(c.globals, base + kTankGlobals, kTankGlobalsSize);
  c.a0 = LD32(base, kTankA0);
  std::memcpy(base + kTankGlobals, t.globals, kTankGlobalsSize);
  ST32(base, kTankA0, t.a0);
}
}  // namespace ge::coop

// Bond's movement (sub_820B82A0): while another PC's Bond drives the tank,
// nobody here stands on it, so Use cannot put a second driver in.
extern "C" REX_FUNC(sub_820B82A0) {
  __imp__sub_820B82A0(ctx, base);
  if (ge::coop::g_net && g_coop_active && ge::coop::NetTankDrivenElsewhere()) {
    ST32(base, kTankUnder, 0);
    ST32(base, 0x82F1F90Cu, 0);  // standing over it
  }
}

// The match's pause menu for the current player (sub_8213BF80, after its
// bondview tick): START during the intro skips it, as solo; the match would
// also open its pause menu on that press. Not while this PC's intro runs.
extern "C" REX_FUNC(sub_8213BF80) {
  if (ge::coop::g_net && ge::coop::IntroBlocksPause(base)) return;
  __imp__sub_8213BF80(ctx, base);
}

// Measurement: how often each guard (chrTick, sub_8211E840, prop type 3) and
// object (sub_8213EA30) is ticked per level frame (0x82F1E71C), and for which
// current player (0x82F1FC70). Logged every 600 level frames in a co-op mission.
namespace {
uint32_t g_tick_frame = 0;
uint64_t g_chr_calls[4] = {}, g_obj_calls[4] = {};
std::set<uint32_t> g_chr_props;
uint32_t g_tick_frames = 0;
std::map<uint64_t, uint32_t> g_ctl_callers;  // (lr << 8 | player) -> calls since the last report

void CountTick(uint8_t* base, uint32_t prop, bool chr) {
  const uint32_t frame = LD32(base, 0x82F1E71C);
  if (frame != g_tick_frame) {
    g_tick_frame = frame;
    if (++g_tick_frames >= 600) {
      const double n = double(g_tick_frames);
      REXKRNL_INFO("GECOOP ticks per level frame over {} frames: {} guards; guard ticks P1 {:.1f} P2 {:.1f} "
                   "P3 {:.1f} P4 {:.1f}; object ticks P1 {:.1f} P2 {:.1f}",
                   g_tick_frames, g_chr_props.size(), g_chr_calls[0] / n, g_chr_calls[1] / n, g_chr_calls[2] / n,
                   g_chr_calls[3] / n, g_obj_calls[0] / n, g_obj_calls[1] / n);
      {
        std::lock_guard lock(g_site_mutex);
        std::string callers;
        for (auto& [key, calls] : g_ctl_callers)
          callers += fmt::format(" {:08X}/p{}:{:.2f}", uint32_t(key >> 8), int(key & 0xFF), calls / n);
        REXKRNL_INFO("GECOOP controller asked per level frame:{}", callers);
        g_ctl_callers.clear();
      }
      g_tick_frames = 0;
      std::memset(g_chr_calls, 0, sizeof g_chr_calls);
      std::memset(g_obj_calls, 0, sizeof g_obj_calls);
      g_chr_props.clear();
    }
  }
  const uint32_t cur = LD32(base, 0x82F1FC70) & 3;
  if (chr) {
    g_chr_calls[cur]++;
    g_chr_props.insert(prop);
  } else {
    g_obj_calls[cur]++;
  }
}
}  // namespace

// Client: the muzzle flash of a guard's guns off (sub_820DCE70: r3 the gun's
// prop, r4 on). The gunfire turns it on with every shot, and the guard's own
// action turns it off again, which only runs on the host: here it stayed lit
// after a guard's last shot, for seconds (j saw it on Xenia, 2026-12-29). Run
// before each tick, so it is lit for the frames the host's guard fired in.
static void GuardFlashOff(PPCContext& ctx, uint8_t* base, uint32_t prop) {
  const uint32_t chr = base[prop] == 3 ? LD32(base, prop + 8) : 0;
  if (chr == 0) return;
  for (uint32_t hand = 0; hand < 2; ++hand) {
    const uint32_t gun = LD32(base, chr + 352 + 4 * hand);
    if (gun == 0 || LD32(base, gun + 8) == 0) continue;
    ge::coop::GuestFrame frame(ctx);
    ctx.r3.u64 = gun;
    ctx.r4.u64 = 0;
    sub_820DCE70(ctx, base);
  }
}

// Guards (chrTick, sub_8211E840) are ticked inside propsTick, which the level
// frame runs once per player. With several Bonds that ticks every guard (AI
// script via sub_8212FFE8 -> sub_82131968, animation, movement) once per Bond.
// Online each PC draws only its own Bond's view, so a guard gets its one tick
// on the local Bond's pass (that pass also prepares the guard for drawing) and
// is skipped on the other Bonds' passes (5 = propsTick moves on). A Bond that
// spectates in first person shows its teammate's view: the guards tick on that
// view's pass instead (ge_coop_spectate.cpp).
extern "C" REX_FUNC(sub_8211E840) {
  const KeepDrawnView keep{base, ctx.r3.u32};
  if (ge::coop::g_net) {
    const uint32_t cur = LD32(base, 0x82F1FAAC);  // current player
    if (cur != 0 && ge::coop::SpectateSkipChrTick(base, cur, ctx.r3.u32, REXCVAR_GET(ge_coop_guard_once))) {
      ctx.r3.s64 = 5;
      return;
    }
  }
  if (REXCVAR_GET(ge_coop_count_ticks)) CountTick(base, ctx.r3.u32, true);
  if (ge::coop::g_net) ge::coop::NetKeepRooms(base, g_level_frames);
  if (ge::coop::g_net && ge::coop::NetTakeRemoval(ctx.r3.u32)) {
    // Client: the host removed this guard. Remove it as the end of chrTick
    // does (sub_8211DE90, then 1: the prop is gone), in its own tick and
    // without the rest of one: with its updates stopped, a tick of its own
    // would run with the real clock.
    const uint32_t prop = ctx.r3.u32;
    const uint32_t chr = LD32(base, prop + 8);
    if (base[prop] == 3 && chr != 0 && LD32(base, chr + 28) != 0) {
      base[chr + 0x13] |= 0x20;
      sub_8211DE90(ctx, base);
      ctx.r3.s64 = 1;
      return;
    }
  }
  if (ge::coop::g_net && ge::coop::NetIsClient()) GuardFlashOff(ctx, base, ctx.r3.u32);
  if (ge::coop::g_net && ge::coop::NetApplyGuard(ctx, base, ctx.r3.u32)) {
    // Client: the guard now has the host's pose and animation frame for this
    // frame. Tick it with the game clock at 0 (ClockTimer 0x82F1E710 and its
    // float copies) so it is prepared for drawing exactly as sent: no
    // animation step of its own (which could run past the end of an
    // animation the host has already left), no movement, no timers.
    constexpr uint32_t kClock[3] = {0x82F1E710, 0x82F1E714, 0x82F1E720};
    uint32_t saved[3];
    for (int k = 0; k < 3; ++k) {
      std::memcpy(&saved[k], base + kClock[k], 4);
      std::memset(base + kClock[k], 0, 4);
    }
    __imp__sub_8211E840(ctx, base);
    for (int k = 0; k < 3; ++k) std::memcpy(base + kClock[k], &saved[k], 4);
    return;
  }
  if (ge::coop::NetIsClient()) {
    // A guard the host has sent nothing for, whose animation was never set up
    // here (its AI only runs on the host): its tick would read the missing
    // animation (sub_8211B638 -> sub_8211B010, Surface 2). Leave it until the
    // host sends it.
    const uint32_t prop = ctx.r3.u32;
    const uint32_t chr = LD32(base, prop + 8);
    const uint32_t model = chr != 0 ? LD32(base, chr + 28) : 0;
    if (model != 0 && (base[chr + 0x13] & 0x20)) {
      // Being removed (hidden flag 0x20) with nothing from the host: remove
      // it as the end of chrTick does (sub_8211DE90, then 1: the prop is
      // gone), without a tick of its own.
      ctx.r3.u64 = prop;
      sub_8211DE90(ctx, base);
      ctx.r3.s64 = 1;
      return;
    }
    if (model != 0 && LD32(base, model + 0x20) == 0) {
      static std::set<uint32_t> logged;
      if (logged.size() < 64 && logged.insert(prop).second)
        REXKRNL_INFO("GECOOP client: guard {:08X} (chr {}) has no animation and nothing from the host yet; not ticked",
                     prop, LD32(base, chr) >> 16);
      ctx.r3.s64 = 5;
      return;
    }
  }
  __imp__sub_8211E840(ctx, base);
}

// A guard's AI script and action (sub_8212FFE8, N64 chrlvTick part: runs the
// AI list via sub_82131968, then the action's tick: walk, shoot, react...).
// Online, only the host thinks for guards; a client shows the host's guards.
//
// On the host, each guard thinks with one Bond as "the player": the game's AI
// only knows the current player (0x82F1FAAC: who it sees, chases, shoots), so
// the current player is switched to the guard's target for its AI and action
// and switched back after (sub_820C9B40 sets it). The target is the nearest
// living Bond; a guard keeps its target until another Bond is clearly nearer.
namespace {
float LDFc(uint8_t* b, uint32_t ga) {
  const uint32_t v = LD32(b, ga);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

int PickTarget(uint8_t* base, uint32_t chr) {
  const uint32_t prop = LD32(base, chr + 24);
  const float gx = LDFc(base, prop + 12), gz = LDFc(base, prop + 20);
  float dist[4];
  int best = -1;
  for (int i = 0; i < 4; ++i) {
    dist[i] = -1.f;
    const uint32_t player = LD32(base, ge::mp::kPlayerTable + 4 * i);
    const uint32_t bond = player != 0 ? LD32(base, player + 428) : 0;
    if (bond == 0 || LD32(base, player + 480) != 0) continue;  // none, or dead
    const float dx = LDFc(base, bond + 12) - gx, dz = LDFc(base, bond + 20) - gz;
    dist[i] = dx * dx + dz * dz;
    if (best < 0 || dist[i] < dist[best]) best = i;
  }
  const int forced = REXCVAR_GET(ge_coop_test_target);
  if (forced >= 0 && dist[forced] >= 0.f) best = forced;
  auto it = g_guard_target.find(chr);
  if (forced < 0 && best >= 0 && it != g_guard_target.end() && it->second != best && dist[it->second] >= 0.f &&
      dist[best] > 0.49f * dist[it->second])  // keep the old target unless the new one is 30% nearer
    best = it->second;
  if (best >= 0) {
    auto [slot, fresh] = g_guard_target.try_emplace(chr, best);
    if (fresh || slot->second != best) {
      static int logged = 0;
      if (logged++ < ge::coop::LogLimit(40))
        REXKRNL_INFO("GECOOP guard {:08X} now targets player {} ({:.0f} away)", prop, best, std::sqrt(dist[best]));
    }
    slot->second = best;
  }
  return best;
}
}  // namespace

// Runs Fn with player `target` as the current player (sub_820C9B40), then
// switches back. target < 0 or the current one: just runs Fn.
template <void (*Fn)(PPCContext&, uint8_t*)>
void AsPlayer(PPCContext& ctx, uint8_t* base, int target) {
  const uint32_t cur = LD32(base, 0x82F1FC70);
  if (target < 0 || target >= 4 || LD32(base, ge::mp::kPlayerTable + 4 * target) == 0 || uint32_t(target) == cur) {
    Fn(ctx, base);
    return;
  }
  {
    ge::coop::GuestFrame frame(ctx);
    ctx.r3.u64 = uint32_t(target);
    sub_820C9B40(ctx, base);
  }
  Fn(ctx, base);
  {
    ge::coop::GuestFrame frame(ctx);  // keeps what Fn returned
    ctx.r3.u64 = cur;
    sub_820C9B40(ctx, base);
  }
}

int g_guard_ai_depth = 0;  // inside a guard's AI script (sub_8212FFE8 for a type-3 prop)

// Messages from the level's script: the AI interpreter's TextPrintBottom and
// TextPrintTop (sub_82131968) look up the text (sub_82136AD8, the id in the
// command's bytes 1-2, r31 still at the command) and show it with
// sub_820B4260 (bottom: the current player's message line) or sub_820B4630
// (top: one line for the screen). Online, a bottom line went to whoever was
// the current player: on the host a guard's script runs as the guard's
// target, often another PC's Bond, so it was shown to nobody. The level's own
// scripts (chrs with no prop) run on every PC; the guards' scripts run on the
// host only, so the host sends their texts to the clients. Every PC shows a
// bottom line for its own Bond.
namespace {
constexpr uint32_t kAiTextBottomReturn = 0x82134D68, kAiTextTopReturn = 0x82134D88;
int LocalBond(uint8_t* base) {
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = LD32(base, ge::mp::kPlayerTable + 4 * i);
    if (p != 0 && int32_t(LD32(base, p + 8528)) >= 0) return i;  // has a viewport on this PC
  }
  return -1;
}
}  // namespace

// A line of the level's own scripts: every PC runs them, but some of what they
// count happens on the host only (Streets' dead civilians: the guest was never
// warned, 2026-12-23), so the host sends these too. A PC shows such a line
// once: whichever comes first of its own script's and the host's, the other
// within ten seconds is left out.
namespace {
std::map<uint32_t, uint32_t> g_own_line, g_host_line;  // text id -> the frame it was shown
bool ShownAlready(std::map<uint32_t, uint32_t>& other, std::map<uint32_t, uint32_t>& mine, uint32_t id, uint32_t frame) {
  if (const auto it = other.find(id); it != other.end()) {
    const bool recent = frame >= it->second && frame - it->second < 600;
    other.erase(it);
    if (recent) return true;
  }
  mine[id] = frame;
  return false;
}
}  // namespace

namespace ge::coop {
bool CoopMissionEnded() { return g_mission_ended; }

void HostLevelText(PPCContext& ctx, uint8_t* base, uint32_t id, bool top) {
  if (!ShownAlready(g_own_line, g_host_line, id, LD32(base, 0x82F1E71Cu))) ShowScriptText(ctx, base, id, top);
}

void ShowScriptText(PPCContext& ctx, uint8_t* base, uint32_t id, bool top) {
  GuestFrame frame(ctx);
  ctx.r3.u64 = id;
  sub_82136AD8(ctx, base);
  if (ctx.r3.u32 == 0) return;
  if (top) __imp__sub_820B4630(ctx, base);
  else AsPlayer<__imp__sub_820B4260>(ctx, base, LocalBond(base));
}
}  // namespace ge::coop

extern "C" REX_FUNC(sub_820B4260) {
  if (ge::coop::g_net && ctx.lr == kAiTextBottomReturn) {
    const uint32_t id = uint32_t(base[ctx.r31.u32 + 1]) << 8 | base[ctx.r31.u32 + 2];
    if (ge::coop::NetIsHost()) ge::coop::NetHostText(base, id, false, g_guard_ai_depth == 0);
    if (ge::coop::NetIsClient() && ShownAlready(g_host_line, g_own_line, id, LD32(base, 0x82F1E71Cu))) return;
    ge::coop::ShowScriptText(ctx, base, id, false);
    return;
  }
  __imp__sub_820B4260(ctx, base);
}

// The message line's clock (820BDC80's tick of a Bond). In a mission the PC has
// one queue of five texts, but every Bond's own tick took a finished text off
// it: with two Bonds every second text was lost, and an old one could show in
// its place (2026-12-23). Only this PC's Bond runs it.
extern "C" REX_FUNC(sub_820B4270) {
  if (ge::coop::g_net && g_coop_active) {
    const int own = LocalBond(base);
    if (own >= 0 && int(LD32(base, 0x82F1FC70u)) != own) return;
  }
  __imp__sub_820B4270(ctx, base);
}

// A text for the message line (r3), written into that queue.
extern "C" REX_FUNC(sub_820B4150) {
  if (ge::coop::g_net && g_coop_active) {
    const int cur = int(LD32(base, 0x82F1FC70u)), own = LocalBond(base);
    static int logged = 0;
    if (cur != own && logged++ < ge::coop::LogLimit(40)) {
      std::string text;
      for (uint32_t at = ctx.r3.u32; text.size() < 80 && base[at + 1] != 0; at += 2) text += char(base[at + 1]);
      REXKRNL_INFO("GECOOP message line: \"{}\" for player {} while player {} plays here (from {:08X})", text, cur, own,
                   uint32_t(ctx.lr));
    }
  }
  __imp__sub_820B4150(ctx, base);
}

extern "C" REX_FUNC(sub_820B4630) {
  if (ge::coop::g_net && ctx.lr == kAiTextTopReturn) {
    const uint32_t id = uint32_t(base[ctx.r31.u32 + 1]) << 8 | base[ctx.r31.u32 + 2];
    if (ge::coop::NetIsHost()) ge::coop::NetHostText(base, id, true, g_guard_ai_depth == 0);
    if (ge::coop::NetIsClient() && ShownAlready(g_host_line, g_own_line, id, LD32(base, 0x82F1E71Cu))) return;
  }
  __imp__sub_820B4630(ctx, base);
}

// Runs Fn (a guard's AI/action tick, or its gunfire) with the guard's target
// as the current player. pick: choose the target now (the AI tick, once per
// frame); otherwise use the one chosen this frame.
template <void (*Fn)(PPCContext&, uint8_t*)>
void AsTarget(PPCContext& ctx, uint8_t* base, bool pick) {
  const uint32_t chr = ctx.r3.u32;
  const uint32_t prop = LD32(base, chr + 24);
  int target = -1;
  if (prop != 0 && base[prop] == 3) {
    if (pick) {
      target = PickTarget(base, chr);
    } else if (auto it = g_guard_target.find(chr); it != g_guard_target.end()) {
      target = it->second;
    }
  }
  ++g_guard_code;
  struct Leave {
    ~Leave() { --g_guard_code; }
  } leave;
  AsPlayer<Fn>(ctx, base, target);
}

extern "C" REX_FUNC(sub_8212FFE8) {
  const uint32_t prop = LD32(base, ctx.r3.u32 + 24);  // chr->prop
  const bool guard = prop != 0 && base[prop] == 3;    // a guard (not a Bond's body, not a level script's chr)
  if (ge::coop::g_net && ge::coop::NetIsClient() && guard) return;
  struct GuardAi {
    bool on;
    explicit GuardAi(bool g) : on(g) { g_guard_ai_depth += on; }
    ~GuardAi() { g_guard_ai_depth -= on; }
  } in_guard_ai(guard);
  // In a closing scene a guard's script fades the picture of "the player": the
  // one at this PC, not the guard's target. The host's or a guest's picture was
  // black through Trevelyan's fall on Cradle (2026-12-23).
  if (ge::coop::g_net && guard && LD32(base, 0x82F1F920u) == 7) {
    AsPlayer<__imp__sub_8212FFE8>(ctx, base, LocalBond(base));
    return;
  }
  if (ge::coop::g_net && REXCVAR_GET(ge_coop_guard_targets)) {
    AsTarget<__imp__sub_8212FFE8>(ctx, base, true);
    return;
  }
  __imp__sub_8212FFE8(ctx, base);
}

// "Run to Bond" (sub_8212B980: r3 the chr, r4 the speed; returns whether he
// goes). Cradle's last stand (AI list 0418) sends Trevelyan after Bond on the
// lowest platform. In solo a Bond who falls there ends the mission; online he
// comes back on the bridge, and Trevelyan once ran after the living Bonds up
// across the whole level and stayed there (2026-12-23). He stays on his
// platform while none of them is on it.
extern "C" REX_FUNC(sub_8212B980) {
  constexpr uint32_t kLastStand = 0x82CF4570u, kLastStandEnd = 0x82CF4570u + 0x140;
  if (ge::coop::g_net && LD32(base, kStageNum) == kCradleStage) {
    const uint32_t list = LD32(base, ctx.r3.u32 + 260), prop = LD32(base, ctx.r3.u32 + 24);
    const uint32_t player = LD32(base, ge::mp::kPlayerTable + 4 * LD32(base, 0x82F1FC70u));
    const uint32_t bond = player != 0 ? LD32(base, player + 428) : 0;
    if (list >= kLastStand && list < kLastStandEnd && prop != 0 && bond != 0 &&
        std::fabs(LDFc(base, bond + 16) - LDFc(base, prop + 16)) > 300.f) {
      static int logged = 0;
      if (logged++ < ge::coop::LogLimit(10)) REXKRNL_INFO("GECOOP Trevelyan stays on the last platform: no Bond there");
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_8212B980(ctx, base);
}

// A guard's gunfire this frame (sub_8212E1C8, end of chrTick: fires the guns
// the action asked for and works out the hits on "the player"). On the host it
// runs with the guard's target as the current player, like its AI.
//
// The hands a guard fires are recorded for the clients first. A client fires
// them again for its copy of the guard (the shots the host sent, set as fire
// bits by NetApplyGuard), at the Bond the host's guard shot at: flash, sound,
// tracer and bullet marks show on every PC; the damage stays the host's.
extern "C" REX_FUNC(sub_8212E1C8) {
  const uint32_t chr = ctx.r3.u32;
  const uint32_t prop = LD32(base, chr + 24);
  const bool guard = prop != 0 && base[prop] == 3;
  if (ge::coop::g_net && guard && ge::coop::NetIsClient()) {
    // A guard only fires while it has seen its target in the last 2 seconds
    // (chr+0xE8, the frame it last saw it, against the frame counter
    // 0x82F1E718); its AI keeps that up on the host, not here. The host's
    // guard fired, so it saw its target.
    if (base[chr + 0x13] & 0x0C) std::memcpy(base + chr + 0xE8, base + 0x82F1E718, 4);
    ++g_shown_fire;
    struct Leave {
      ~Leave() { --g_shown_fire; }
    } leave;
    AsPlayer<__imp__sub_8212E1C8>(ctx, base, ge::coop::NetClientFireTarget(prop));
    return;
  }
  if (ge::coop::g_net && guard) {
    const auto it = g_guard_target.find(chr);
    ge::coop::NetHostGuardFire(base, chr, it != g_guard_target.end() ? it->second : -1);
  }
  if (ge::coop::g_net && !ge::coop::NetIsClient() && REXCVAR_GET(ge_coop_guard_targets)) {
    AsTarget<__imp__sub_8212E1C8>(ctx, base, false);
    return;
  }
  __imp__sub_8212E1C8(ctx, base);
}

// Does the current player carry these keys (sub_820C14C0: r3 the key flags a
// lock wants, all of them)? Online co-op: every Bond's keys count. A key exists
// once, and a lock that wants two (Bunker 2's safe) never opened when two Bonds
// had one each (2026-12-23).
extern "C" REX_FUNC(sub_820C14C0) {
  const uint32_t want = ctx.r3.u32;
  __imp__sub_820C14C0(ctx, base);
  if (ctx.r3.u32 != 0 || !ge::coop::g_net) return;
  uint32_t have = ge::coop::NetKeysHeld(base);
  const uint32_t first = LD32(base, LD32(base, 0x82F1FAACu) + 4744);
  uint32_t item = first;
  for (int n = 0; item != 0 && n < 200; ++n) {
    if (LD32(base, item) == 2) have |= ge::coop::KeyFlags(base, LD32(base, item + 4));
    item = LD32(base, item + 12);
    if (item == first) break;
  }
  if ((have & want) == want) ctx.r3.u64 = 1;
}

// Natalya gets a little help in solo (ge_help_natalya). Online co-op keeps the
// original script and damage.
//  - Train: its script gives 60 seconds on the clock before the blast. She needs
//    about 17 seconds to get clear once Bond moves on, and on 00 Agent she only
//    has the password some 5 seconds before the end. The clock starts at 75.
//  - Jungle: guards within 800 units shoot at her on purpose (AI list 041C), and
//    a round only hurts a character if the shooter has the script's flag 0x40.
//    One burst of six killed her in a third of a second. Now one round in one and
//    a half seconds hurts her, the others are the game's own harmless ones.
constexpr uint32_t kJungleStage = 37, kNatalyaChr = 1, kHurtsChrs = 0x40, kNatalyaPause = 90;
constexpr uint32_t kTrainClock = 0x82DC16F4u;  // hud_countdown_set: B7, seconds (16 bits)

void ge_help_natalya_tick(uint8_t* base) {
  const uint8_t seconds = base[kTrainClock + 2];
  if (base[kTrainClock] != 0xB7 || base[kTrainClock + 1] != 0 || (seconds != 60 && seconds != 75)) return;
  base[kTrainClock + 2] = REXCVAR_GET(ge_help_natalya) && !ge::coop::g_net ? 75 : 60;
}

static uint32_t JungleNatalya(uint8_t* base) {
  uint32_t prop = LD32(base, 0x82F3038Cu);  // active props
  for (int n = 0; prop != 0 && n < 1000; ++n, prop = LD32(base, prop + 40)) {
    const uint32_t chr = base[prop] == 3 ? LD32(base, prop + 8) : 0;
    if (chr != 0 && (LD32(base, chr) >> 16) == kNatalyaChr) return chr;
  }
  return 0;
}

// One hand of a guard's gunfire (r3 the chr, r4 the hand).
extern "C" REX_FUNC(sub_8212D5F0) {
  const uint32_t chr = ctx.r3.u32;
  const uint32_t natalya = !ge::coop::g_net && REXCVAR_GET(ge_help_natalya) &&
                                   LD32(base, kStageNum) == kJungleStage && (LD32(base, chr + 20) & kHurtsChrs) != 0
                               ? JungleNatalya(base)
                               : 0;
  if (natalya == 0 || natalya == chr) {
    __imp__sub_8212D5F0(ctx, base);
    return;
  }
  static uint32_t last_hurt = 0;  // the level frame a guard last hurt her
  const uint32_t frame = LD32(base, 0x82F1E71Cu);
  if (frame < last_hurt) last_hurt = 0;  // a new start of the level
  const bool harmless = last_hurt != 0 && frame - last_hurt < kNatalyaPause;
  if (harmless) ST32(base, chr + 20, LD32(base, chr + 20) & ~kHurtsChrs);
  const float before = LDFc(base, natalya + 252);
  __imp__sub_8212D5F0(ctx, base);
  if (harmless) ST32(base, chr + 20, LD32(base, chr + 20) | kHurtsChrs);
  if (LDFc(base, natalya + 252) > before) last_hurt = frame;
}

// A guard's bullet that hits a Bond (sub_8212D5F0) asks whether that Bond's
// player is on this PC (sub_820CA520, the call returning to 0x8212DFC4) and
// drops the hit if not: in a versus game each PC only hurts its own player.
// In co-op the guards run on the host, so there the answer is yes for every
// player, and the hit reaches the damage function below, which sends it on.
extern "C" REX_FUNC(sub_820CA520) {
  const uint32_t lr = uint32_t(ctx.lr);
  __imp__sub_820CA520(ctx, base);
  if (lr == 0x8212DFC4u && g_guard_code > 0 && ge::coop::g_net && !ge::coop::NetIsClient() &&
      (ctx.r3.u32 & 0xFF) == 0)
    ctx.r3.u64 = 1;
  // The kill count (sub_820A66B0) also only takes this PC's own player. The
  // host applies every Bond's hits on guards: a guest's kills were in no count
  // at all, the report said 0 (2026-12-23).
  if (lr == 0x820A66D0u && ge::coop::NetIsHost()) {
    ctx.r3.u64 = 1;
    const uint32_t player = LD32(base, 0x82F1FC70u);  // the current one
    if (player < 4) ++g_kills[player];
  }
}

// A Bond takes damage (sub_820BED38: the current player; f1 amount, f2/f3 the
// direction it came from, r6 the player it is credited to, r7). On the host a
// guard's hit on another PC's Bond goes to that PC (ge_coop_net.cpp), which
// applies it to its own Bond with this same function; the host's copy of that
// Bond is left alone.
extern "C" REX_FUNC(sub_820BED38) {
  if (ge::coop::g_net) {
    const int32_t player = int32_t(LD32(base, 0x82F1FC70));
    // A blast (0x8213E8B4) that is another Bond's: the PC of the one who caused it
    // works it out for everybody near it; the copies the match shows on the other
    // PCs (prop+1 bit 6) hurt nobody. Player 3's is left out: it may be nobody's,
    // see below, and then every PC has its own.
    const bool mates_blast = uint32_t(ctx.lr) == 0x8213E8B8u && ctx.r6.s32 >= 0 && ctx.r6.s32 < 3 &&
                             ctx.r6.s32 != player && LD32(base, ge::mp::kPlayerTable + 4 * ctx.r6.u32) != 0;
    if (mates_blast && !ge::coop::FriendlyFire()) return;
    const bool own_blast = mates_blast && ctx.r6.s32 == LocalBond(base);
    // A guard's hit is credited to nobody (-1). Online, credit it to the Bond
    // that took it: the match code then tells the other PCs about the Bond's
    // health and death (it only does for a hit credited to a player).
    // The same for a player who isn't in the game: an explosion nobody caused
    // (Train's carriages, blown up by the mission) reads as player 3's, and in
    // a match of two the Bond it killed was dead on its own PC only, for good
    // (2026-12-23).
    if (ctx.r6.s32 < 0 || ctx.r6.s32 > 3 || LD32(base, ge::mp::kPlayerTable + 4 * ctx.r6.u32) == 0) ctx.r6.s64 = player;
    static int logged = 0;
    if (logged < ge::coop::LogLimit(60)) {
      ++logged;
      REXKRNL_INFO("GECOOP bond damage: player {} takes {:.3f} (credited {}, from {:08X})", player, ctx.f1.f64,
                   ctx.r6.s32, uint32_t(ctx.lr));
    }
    // The same for a hit credited to another Bond, whose PC never applied it:
    // blown up by something the host had shot, a guest was dead on its own PC
    // only (Bunker 1). Co-op keeps no score between the Bonds.
    if (ge::coop::CurrentPlayerLocal(base)) ctx.r6.s64 = player;
    if (g_guard_code > 0 &&
        ge::coop::NetHostBondDamage(base, player, ctx.f1.f64, ctx.f2.f64, ctx.f3.f64, ctx.r6.s32, ctx.r7.s32))
      return;
    if (g_shown_fire > 0) return;  // client: a host guard's shot shown here; the host sends its damage
    // Friendly fire: this PC's Bond shot another PC's Bond (0x82129504, which only
    // the shooter's PC reaches), or its blast caught one. Not taken here but sent
    // to that Bond's own PC, so it is counted once, with that Bond's armour and
    // health.
    if ((uint32_t(ctx.lr) == 0x82129508u || own_blast) && g_guard_code == 0 && !ge::coop::CurrentPlayerLocal(base) &&
        ge::coop::FriendlyFire()) {
      if (own_blast && GuardsBlast(base, g_blast) &&
          ge::coop::NetHostBondDamage(base, player, ctx.f1.f64, ctx.f2.f64, ctx.f3.f64, player, 1))
        return;  // a guard's: no friendly fire, so nobody is safe from it
      REXKRNL_INFO("GECOOP friendly fire: this PC's Bond hits player {} for {:.3f}", player, ctx.f1.f64);
      ge::coop::NetBondShot(base, player, ctx.f1.f64, ctx.f2.f64, ctx.f3.f64);
      return;
    }
    // Damage this PC worked out for another PC's Bond (its copy here caught a
    // gun emplacement's shell, an explosion, a shot): that Bond's own PC works
    // out its own damage, and the host sends its guards' hits (above). Taken
    // here too, the match code passed it on as that Bond's real damage: on
    // Runway the guest's PC killed the host's Bond, far from any of it, and
    // with the guest down too the mission ended (2026-12-20).
    if (!ge::coop::CurrentPlayerLocal(base)) {
      static int dropped = 0;
      if (dropped++ < 20)
        REXKRNL_INFO("GECOOP bond damage: player {}'s {:.3f} (from {:08X}) left to its own PC", player, ctx.f1.f64,
                     uint32_t(ctx.lr));
      return;
    }
    if (REXCVAR_GET(ge_coop_test_god)) ctx.f1.f64 = std::min(ctx.f1.f64, 0.1);
    // What it really cost: as in solo, the game ignores a hit while the Bond
    // still shows the last one (player+508, -1 when not), so a second shot soon
    // after the first is logged above and takes nothing.
    const uint32_t bond = LD32(base, 0x82F1FAACu);
    const float health = LDFc(base, bond + 484), armour = LDFc(base, bond + 488);
    const bool hurting = LDFc(base, bond + 508) >= 0.f;
    __imp__sub_820BED38(ctx, base);
    static int losses = 0;
    if (losses++ < ge::coop::LogLimit(60))
      REXKRNL_INFO("GECOOP bond damage: player {} health {:.3f} -> {:.3f}, armour {:.3f} -> {:.3f}{}", player, health,
                   LDFc(base, bond + 484), armour, LDFc(base, bond + 488), hurting ? " (still hurt from the last hit)" : "");
    return;
  }
  __imp__sub_820BED38(ctx, base);
}
extern "C" REX_FUNC(sub_8213EA30) {
  if (REXCVAR_GET(ge_coop_count_ticks)) CountTick(base, ctx.r3.u32, false);
  __imp__sub_8213EA30(ctx, base);
}

// Network spike: begin-life (sub_820BFF40, N64 bondviewPlayerBeginLife) lists the
// setup's spawn pads at 0x82F1F150 (count 0x82F1F89C); the System Link spawn
// picker (sub_82182480) chooses from that list. A solo setup has one spawn, so
// add nearby pads (pad table [0x82F303B8], 44-byte pads: pos, up, look, plink, stan).
namespace {

// A clear line along the floor from one place to another (the game's line
// check sub_82112020, as guards use to see Bond) that ends on the floor tile
// `to_stan`: nothing such as a rock or a wall in between. from/to: x, y, z of
// guest floats; from_stan: the floor tile at `from`.
bool ClearLine(PPCContext& ctx, uint8_t* base, uint32_t from, uint32_t from_stan, uint32_t to, uint32_t to_stan) {
  if (from_stan == 0 || to_stan == 0) return false;
  ge::coop::GuestFrame frame(ctx);
  const uint32_t args = frame.args;
  ST32(base, args, from_stan);  // updated to the tile where the line ends
  ctx.r3.u64 = args;
  ctx.f1.f64 = LDF(base, from);
  ctx.f2.f64 = LDF(base, from + 8);
  ctx.f3.f64 = LDF(base, to);
  ctx.f4.f64 = LDF(base, to + 8);
  ctx.f5.f64 = ctx.f6.f64 = LDF(base, from + 4);
  ctx.f7.f64 = ctx.f8.f64 = LDF(base, to + 4);
  ctx.r8.u64 = 283;
  sub_82112020(ctx, base);
  return ctx.r3.s32 != 0 && LD32(base, args) == to_stan;
}

// The level's pads (pad table [0x82F303B8], 44 bytes each: position, look,
// up, link (+36; the table ends with a null one), floor tile (+40)) within
// min..max units of a place and from dy_below under it to dy_above over it,
// nearest first.
// The floor tile at the end of a clear straight line from a pad to (x, z) at
// the pad's height, or 0 when a wall is in the way.
uint32_t TileAlongLine(PPCContext& ctx, uint8_t* base, uint32_t from, uint32_t from_stan, float x, float z) {
  if (from_stan == 0) return 0;
  ge::coop::GuestFrame frame(ctx);
  const uint32_t args = frame.args;
  ST32(base, args, from_stan);
  ctx.r3.u64 = args;
  ctx.f1.f64 = LDF(base, from);
  ctx.f2.f64 = LDF(base, from + 8);
  ctx.f3.f64 = x;
  ctx.f4.f64 = z;
  ctx.f5.f64 = ctx.f6.f64 = ctx.f7.f64 = ctx.f8.f64 = LDF(base, from + 4);
  ctx.r8.u64 = 283;
  sub_82112020(ctx, base);
  return ctx.r3.s32 != 0 ? LD32(base, args) : 0u;
}

// The same from a place on a tile instead of a pad.
uint32_t TileAlongLineXZ(PPCContext& ctx, uint8_t* base, uint32_t from_stan, float x0, float y0, float z0, float x,
                         float z) {
  if (from_stan == 0) return 0;
  ge::coop::GuestFrame frame(ctx);
  const uint32_t args = frame.args;
  ST32(base, args, from_stan);
  ctx.r3.u64 = args;
  ctx.f1.f64 = x0;
  ctx.f2.f64 = z0;
  ctx.f3.f64 = x;
  ctx.f4.f64 = z;
  ctx.f5.f64 = ctx.f6.f64 = ctx.f7.f64 = ctx.f8.f64 = y0;
  ctx.r8.u64 = 283;
  sub_82112020(ctx, base);
  return ctx.r3.s32 != 0 ? LD32(base, args) : 0u;
}

// The floor's height on a tile at (x, z) (sub_820B2588, as the Bond's
// placement sub_820CA6D0 uses it).
float FloorAt(PPCContext& ctx, uint8_t* base, uint32_t tile, float x, float z) {
  ge::coop::GuestFrame frame(ctx);
  ctx.r3.u64 = tile;
  ctx.f1.f64 = x;
  ctx.f2.f64 = z;
  sub_820B2588(ctx, base);
  return static_cast<float>(ctx.f1.f64);
}

// Room for a Bond at a start spot (x, z on a floor tile at height y): no
// wall within 28 units any way (a Bond put by a wall sticks in it), and no
// guard, object or door within 60 (a guard's own pad is a level pad: Control's
// pad 224 put a Bond inside the guard standing on it, and neither could move).
bool SpotFree(PPCContext& ctx, uint8_t* base, float x, float y, float z, uint32_t tile, std::string* why) {
  for (int k = 0; k < 8; ++k) {
    const float a = float(k) * 0.785398f;
    if (TileAlongLineXZ(ctx, base, tile, x, y, z, x + 28.f * std::cos(a), z + 28.f * std::sin(a)) == 0) {
      if (why) *why = fmt::format("wall within 28 at {} deg", k * 45);
      return false;
    }
  }
  uint32_t prop = LD32(base, 0x82F3038Cu);  // active props
  for (int n = 0; prop != 0 && n < 4000; ++n, prop = LD32(base, prop + 40)) {
    const uint8_t type = base[prop];
    if (type != 1 && type != 2 && type != 3) continue;
    // (any height: a pad's height is not in the props' terms)
    if (std::hypot(LDF(base, prop + 12) - x, LDF(base, prop + 20) - z) < 60.f) {
      if (why) *why = fmt::format("prop {:08X} (type {}) in the way", prop, type);
      return false;
    }
  }
  return true;
}

std::vector<std::pair<float, uint32_t>> PadsNear(uint8_t* base, uint32_t at, float min, float max, float dy_below,
                                                float dy_above) {
  std::vector<std::pair<float, uint32_t>> near;
  const uint32_t pads = LD32(base, 0x82F303B8);
  if (pads == 0) return near;
  const float x0 = LDF(base, at), y0 = LDF(base, at + 4), z0 = LDF(base, at + 8);
  for (uint32_t k = 0; k < 4000; ++k) {
    const uint32_t pad = pads + k * 44;
    if (LD32(base, pad + 36) == 0) break;
    const float dx = LDF(base, pad) - x0, dy = LDF(base, pad + 4) - y0, dz = LDF(base, pad + 8) - z0;
    const float d = std::sqrt(dx * dx + dz * dz);
    if (d > min && d < max && dy > -dy_below && dy < dy_above && LD32(base, pad + 40) != 0) near.push_back({d, pad});
  }
  std::sort(near.begin(), near.end());
  return near;
}
// No spare pad by the start (Facility: the air vent): made-up start points
// a step behind, beside or ahead of the first, wherever a straight line from
// it is clear. Two Bonds placed on one spot are stuck in each other. Returns
// the new count of start points (kSpawnList).
uint32_t AddMadeUpStarts(PPCContext& ctx, uint8_t* base, uint32_t count, std::string& added) {
  // No spare pad by the start (Facility: the air vent): made-up start points
  // a step behind, beside or ahead of the first, wherever a straight line
  // from it is clear. Two Bonds placed on one spot are stuck in each other.
  constexpr uint32_t kSpawnList = 0x82F1F150;
  const uint32_t first = LD32(base, kSpawnList);
  static uint32_t made = 0;  // three pads in guest memory, kept for every stage
  if (count < 4 && made == 0) {
    made = rex::system::kernel_state()->memory()->SystemHeapAlloc(3 * 44);
    if (made) std::memset(base + made, 0, 3 * 44);
  }
  const float lx = LDF(base, first + 24), lz = LDF(base, first + 32);  // pad: pos, up, look
  const float ll = std::sqrt(lx * lx + lz * lz);
  if (count < 4 && made && ll > 0.01f && LD32(base, first + 40) != 0) {
    const float fx = lx / ll, fz = lz / ll;  // the start's facing, and across it
    const float floor0 = FloorAt(ctx, base, LD32(base, first + 40), LDF(base, first), LDF(base, first + 8));
    // (ahead, to the side) of the first start, nearest first
    const float spots[][2] = {{-80, 0}, {0, 80}, {0, -80}, {80, 0},   {-70, 70}, {-70, -70}, {70, 70},
                              {70, -70}, {-150, 0}, {0, 150}, {0, -150}, {150, 0}, {-130, 0}, {130, 0},
                              {220, 0},  {-220, 0}, {0, 220}, {0, -220}};
    uint32_t used = 0;  // made-up pads already in the list (an earlier call this stage)
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t q = LD32(base, kSpawnList + 4 * i);
      used += q >= made && q < made + 3 * 44;
    }
    const float x0 = LDF(base, first), y0 = LDF(base, first + 4), z0 = LDF(base, first + 8);
    const uint32_t tile0 = LD32(base, first + 40);
    // mode 0: the way there and a little past it clear of walls and on the
    // same floor (Facility's vent has the drop into the washroom ahead);
    // mode 1: a walkable way (stairs, a ramp: no rise or drop over 32 in 10
    // units; Frigate's stairs rise 27), the start raised to the floor there;
    // mode 2: as mode 1 for a close spot, which also needs room round it
    // (no wall within 28 units every way: a Bond put by a wall sticks in it).
    auto try_spot = [&](const float* sp, int mode) {
      if (count >= 4 || used >= 3) return;
      const float dx = sp[0] * fx - sp[1] * fz, dz = sp[0] * fz + sp[1] * fx;
      const float x = x0 + dx, z = z0 + dz;
      const float dist = std::hypot(sp[0], sp[1]);
      bool spaced = true;
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t q = LD32(base, kSpawnList + 4 * i);
        spaced = spaced && std::hypot(x - LDF(base, q), z - LDF(base, q + 8)) > std::min(60.f, dist - 5.f);
      }
      if (!spaced) return;
      bool ok = true;
      std::string why;
      float floor_at = floor0;
      if (mode == 0) {
        for (const float f : {0.5f, 1.0f, dist < 60.f ? 1.2f : 1.35f}) {
          const float sx = x0 + dx * f, sz = z0 + dz * f;
          const uint32_t t = TileAlongLine(ctx, base, first, tile0, sx, sz);
          const float fl = t != 0 ? FloorAt(ctx, base, t, sx, sz) : 0.f;
          ok = ok && t != 0 && std::fabs(fl - floor0) < 30.f;
          why += t == 0 ? fmt::format(" x{:.2f}:blocked", f) : fmt::format(" x{:.2f}:{:.0f}", f, fl - floor0);
        }
      } else {  // modes 1 and 2
        float prev = floor0;
        const int steps = int(dist * 1.25f / 10.f) + 1;
        for (int k = 1; k <= steps && ok; ++k) {
          const float f = std::min(1.25f, k * 10.f / dist);
          const float sx = x0 + dx * f, sz = z0 + dz * f;
          const uint32_t t = TileAlongLine(ctx, base, first, tile0, sx, sz);
          const float fl = t != 0 ? FloorAt(ctx, base, t, sx, sz) : prev;
          ok = t != 0 && std::fabs(fl - prev) < 32.f;
          if (!ok) why += t == 0 ? fmt::format(" blocked at {:.0f}", f * dist) : fmt::format(" step {:.0f} at {:.0f}", fl - prev, f * dist);
          if (f <= 1.0f) floor_at = fl;
          prev = fl;
        }
      }
      if (!ok) {
        static int logged = 0;
        if (logged++ < ge::coop::LogLimit(60)) REXKRNL_INFO("GECOOP start spot ({:.0f}, {:.0f}) refused (mode {}):{}", sp[0], sp[1], mode, why);
        return;
      }
      const uint32_t tile = TileAlongLine(ctx, base, first, tile0, x, z);
      if (tile == 0) return;
      {
        const float fy = y0 + (FloorAt(ctx, base, tile, x, z) - floor0);
        std::string room;
        if (!SpotFree(ctx, base, x, fy, z, tile, &room)) {
          static int logged = 0;
          if (logged++ < ge::coop::LogLimit(60))
            REXKRNL_INFO("GECOOP start spot ({:.0f}, {:.0f}) refused (mode {}): {}", sp[0], sp[1], mode, room);
          return;
        }
      }
      const uint32_t pad = made + used * 44;
      std::memcpy(base + pad, base + first, 44);
      STF(base, pad, x);
      STF(base, pad + 4, y0 + (FloorAt(ctx, base, tile, x, z) - floor0));
      STF(base, pad + 8, z);
      ST32(base, pad + 40, tile);
      ST32(base, kSpawnList + 4 * count, pad);
      ++count;
      ++used;
      added += fmt::format(" made-up ({:.0f} ahead, {:.0f} aside{})", sp[0], sp[1],
                           mode == 1 ? ", up/down" : mode == 2 ? ", close" : "");
    };
    for (const auto& sp : spots) try_spot(sp, 0);
    if (count < 4)
      for (const auto& sp : spots) try_spot(sp, 1);
    // Still fewer than four (Frigate: a narrow dock by the ship's stairs,
    // walls about 60 to the sides; Facility's vent): closer spots with room
    // round them, up the stairs or beside the first.
    if (count < 4) {
      const float close_spots[][2] = {{-45, 0}, {-55, 0}, {-40, 0}, {0, 34}, {0, -34}, {36, 0}, {-36, 0},
                                      {28, 28}, {28, -28}, {-32, 28}, {-32, -28}, {0, 40}, {0, -40},
                                      {40, 0},  {115, 0},  {-90, 0}, {-100, 0}};
      for (const auto& sp : close_spots) try_spot(sp, 2);
    }
  }
  return count;
}

}  // namespace

extern "C" REX_FUNC(sub_820BFF40) {
  __imp__sub_820BFF40(ctx, base);
  ge::speedrun::LevelBegin();
  ge::mp::AddStartPoints(ctx, base);
  IntroKeepCameras(base);
  if (!ge::coop::g_net || !REXCVAR_GET(ge_coop_net_spawns)) return;
  constexpr uint32_t kSpawnList = 0x82F1F150, kSpawnCount = 0x82F1F89C, kPadTable = 0x82F303B8;
  uint32_t count = LD32(base, kSpawnCount);
  const uint32_t pads = LD32(base, kPadTable);
  if (count == 0 || count >= 4 || pads == 0) return;
  const uint32_t first = LD32(base, kSpawnList);
  // A start must be in the open from the first one (ClearLine): rejects pads
  // behind rocks or walls.
  const auto near = PadsNear(base, first, 100.f, 700.f, 40.f, 40.f);
  std::string added;
  for (auto& [d, pad] : near) {
    if (count >= 4) break;
    if (LD32(base, first + 40) != 0 && !ClearLine(ctx, base, first, LD32(base, first + 40), pad, LD32(base, pad + 40)))
      continue;
    std::string room;
    if (!SpotFree(ctx, base, LDF(base, pad), LDF(base, pad + 4), LDF(base, pad + 8), LD32(base, pad + 40), &room)) {
      REXKRNL_INFO("GECOOP start pad {} refused: {}", (pad - pads) / 44, room);
      continue;
    }
    bool spaced = true;
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t q = LD32(base, kSpawnList + 4 * i);
      const float ex = LDF(base, pad) - LDF(base, q), ez = LDF(base, pad + 8) - LDF(base, q + 8);
      spaced = spaced && std::sqrt(ex * ex + ez * ez) > 120.f;
    }
    if (!spaced) continue;
    ST32(base, kSpawnList + 4 * count, pad);
    ++count;
    added += fmt::format(" pad {} ({:.0f} away)", (pad - pads) / 44, d);
  }
  count = AddMadeUpStarts(ctx, base, count, added);
  if (count == 1)
    REXKRNL_INFO("GECOOP no second start point: look ({:.2f}, {:.2f}), tile {:08X}", LDF(base, first + 24),
                 LDF(base, first + 32), LD32(base, first + 40));
  ST32(base, kSpawnCount, count);
  REXKRNL_INFO("GECOOP spawn points now {}:{}", count, added);
}

// Online co-op respawn. A dead Bond's START asks for a respawn; the match code
// (sub_82159660) takes a start point from the spawn list (sub_820AF838, the
// call returning to 0x8215978C) and puts the Bond there. In co-op the Bond
// comes back beside a living teammate instead (the one nearest to where it
// fell): a level pad 100-600 units from the teammate, in the open from it
// (ClearLine) and not on another Bond. No such pad: the start point.
// A match's start-point choice (sub_82182480: r3 = its table, a claimant id
// per start point with -1 for free; r4 = the player; returns the point, or -1
// for none yet: its caller sub_821827A8 asks again next frame and, given one,
// moves the player there with sub_82176E40). It picks at random among points
// away from other Bonds. At a co-op mission's start the Bonds all stand on the
// first point, and in a tight start (Facility's vent) every point is near
// them, so it picked none and two Bonds stayed stuck in each other. Online
// co-op gives player N start point N (of those sub_820BFF40 made).
extern "C" REX_FUNC(sub_82182480) {
  ge::mp::AddStartPoints(ctx, base);
  const uint32_t table = ctx.r3.u32, netplayer = ctx.r4.u32;
  constexpr uint32_t kSpawnCount = 0x82F1F89C;
  uint32_t count = LD32(base, kSpawnCount);
  if (ge::coop::g_net && table != 0 && netplayer != 0 && count == 1 && LD32(base, 0x82F1E71Cu) <= 300u &&
      LD32(base, ge::mp::kPlayerTable + 4) != 0) {
    // Only one start point was found when the Bonds began (Frigate: the
    // level's floor was not ready for the made-up ones yet): try again now.
    std::string added;
    count = AddMadeUpStarts(ctx, base, count, added);
    ST32(base, kSpawnCount, count);
    REXKRNL_INFO("GECOOP start points at the first choice: {}{}", count, added);
  }
  uint32_t before[16] = {};
  const bool fix = ge::coop::g_net && table != 0 && netplayer != 0 && count > 0 && count <= 16;
  if (fix)
    for (uint32_t k = 0; k < count; ++k) before[k] = LD32(base, table + 4 * k);
  __imp__sub_82182480(ctx, base);
  const int32_t picked = ctx.r3.s32;
  // It picks nothing (-1) while every point is near another Bond, which in a
  // vent they all are: at the mission's start (the first 5 s) that Bond would
  // stay on the first point with the others, and later a dead Bond could not
  // come back for as long as a teammate stood at the start (Control's lift,
  // 2026-12-23). A respawn takes the game's choice if it makes one, then goes
  // beside a teammate anyway (sub_820AF838 below).
  const bool start = LD32(base, 0x82F1E71Cu) <= 300u;
  if (!fix || (start ? count < 2 : picked >= 0)) return;
  int who;
  {
    ge::coop::GuestFrame frame(ctx);
    ctx.r3.u64 = netplayer;
    sub_82159128(ctx, base);  // its player index
    who = ctx.r3.s32;
  }
  if (who < 0) return;
  const int32_t mine = who % int32_t(count);
  if (mine != picked) {
    if (picked >= 0) ST32(base, table + 4 * uint32_t(picked), before[picked]);
    ST32(base, table + 4 * uint32_t(mine), LD32(base, netplayer + 104));
    ctx.r3.s64 = mine;
  }
  REXKRNL_INFO("GECOOP player {} {} at point {} (the match picked {})", who, start ? "starts" : "comes back", mine, picked);
}

// A place for a Bond who comes back, a step or two from a living teammate, for
// where no level pad is open near him: a walkable way there and a little past
// it (no wall, no rise or drop over 32 in 10 units, no more than 80 in all),
// with room round it. Returns a pad made for it, 0 for none.
static uint32_t SpotBeside(PPCContext& ctx, uint8_t* base, int who, uint32_t mate_prop) {
  static uint32_t made = 0;  // a pad per player in guest memory, kept for every stage
  if (made == 0) {
    made = rex::system::kernel_state()->memory()->SystemHeapAlloc(4 * 44);
    if (made == 0) return 0;
    std::memset(base + made, 0, 4 * 44);
  }
  const uint32_t tile0 = LD32(base, mate_prop + 24);
  if (tile0 == 0) return 0;
  const float x0 = LDF(base, mate_prop + 12), y0 = LDF(base, mate_prop + 16), z0 = LDF(base, mate_prop + 20);
  const float floor0 = FloorAt(ctx, base, tile0, x0, z0);
  if (y0 < floor0 - 50.f || y0 > floor0 + 300.f) return 0;  // falling, or not on this floor
  for (const float dist : {110.f, 150.f, 90.f, 200.f}) {
    for (int k = 0; k < 16; ++k) {
      const float a = float(k) * 0.392699f, ax = std::cos(a), az = std::sin(a);
      float prev = floor0, floor_at = floor0;
      bool ok = true;
      for (float d = 10.f; d <= dist + 25.f && ok; d += 10.f) {
        const float sx = x0 + ax * d, sz = z0 + az * d;
        const uint32_t t = TileAlongLineXZ(ctx, base, tile0, x0, y0, z0, sx, sz);
        const float fl = t != 0 ? FloorAt(ctx, base, t, sx, sz) : prev;
        ok = t != 0 && std::fabs(fl - prev) < 32.f && std::fabs(fl - floor0) < 80.f;
        if (d <= dist) floor_at = fl;
        prev = fl;
      }
      if (!ok) continue;
      const float x = x0 + ax * dist, z = z0 + az * dist;
      const uint32_t tile = TileAlongLineXZ(ctx, base, tile0, x0, y0, z0, x, z);
      if (tile == 0) continue;
      bool clear_of_bonds = true;
      for (int i = 0; i < 4 && clear_of_bonds; ++i) {
        const uint32_t p = LD32(base, ge::mp::kPlayerTable + 4 * i);
        const uint32_t prop = p != 0 ? LD32(base, p + 428) : 0;
        if (i == who || prop == 0) continue;
        clear_of_bonds = std::hypot(x - LDF(base, prop + 12), z - LDF(base, prop + 20)) > 80.f;
      }
      if (!clear_of_bonds || !SpotFree(ctx, base, x, floor_at, z, tile, nullptr)) continue;
      const uint32_t pad = made + 44 * uint32_t(who);
      const auto putf = [&](uint32_t at, float v) { ST32(base, at, std::bit_cast<uint32_t>(v)); };
      putf(pad, x), putf(pad + 4, floor_at), putf(pad + 8, z);
      putf(pad + 12, 0.f), putf(pad + 16, 1.f), putf(pad + 20, 0.f);     // up
      putf(pad + 24, -ax), putf(pad + 28, 0.f), putf(pad + 32, -az);     // looks at the teammate
      ST32(base, pad + 36, LD32(base, LD32(base, 0x82F303B8u) + 36));    // a name, as every pad has
      ST32(base, pad + 40, tile);
      return pad;
    }
  }
  return 0;
}

extern "C" REX_FUNC(sub_820AF838) {
  const uint32_t lr = uint32_t(ctx.lr);
  const uint32_t netplayer = ctx.r30.u32;  // sub_82159660's player being respawned
  ge::mp::AddStartPoints(ctx, base);
  __imp__sub_820AF838(ctx, base);
  if (!ge::coop::g_net || lr != 0x8215978Cu || ctx.r3.u32 == 0) return;
  int who;
  {
    ge::coop::GuestFrame frame(ctx);
    ctx.r3.u64 = netplayer;
    sub_82159128(ctx, base);  // its player index
    who = ctx.r3.s32;
  }
  if (who < 0 || who >= 4) return;
  const uint32_t me = LD32(base, ge::mp::kPlayerTable + 4 * who);
  const uint32_t me_prop = me != 0 ? LD32(base, me + 428) : 0;
  if (me_prop == 0) return;
  int mate = -1;
  float best = 1e30f;
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = LD32(base, ge::mp::kPlayerTable + 4 * i);
    const uint32_t prop = p != 0 ? LD32(base, p + 428) : 0;
    if (i == who || prop == 0 || LD32(base, p + 480) != 0) continue;  // not a living teammate
    const float dx = LDF(base, prop + 12) - LDF(base, me_prop + 12), dz = LDF(base, prop + 20) - LDF(base, me_prop + 20);
    if (dx * dx + dz * dz < best) best = dx * dx + dz * dz, mate = i;
  }
  if (mate < 0) return;
  const uint32_t mate_prop = LD32(base, LD32(base, ge::mp::kPlayerTable + 4 * mate) + 428);
  // A Bond's prop is at eye height (pads are on the floor): pads from 250
  // under it to 60 over it.
  const auto near = PadsNear(base, mate_prop + 12, 100.f, 600.f, 250.f, 60.f);
  int blocked = 0, crowded = 0, taken = 0;
  for (auto& [d, pad] : near) {
    if (!ClearLine(ctx, base, mate_prop + 12, LD32(base, mate_prop + 0x18), pad, LD32(base, pad + 40))) {
      ++blocked;
      continue;
    }
    bool clear_of_bonds = true;
    for (int i = 0; i < 4 && clear_of_bonds; ++i) {
      const uint32_t p = LD32(base, ge::mp::kPlayerTable + 4 * i);
      const uint32_t prop = p != 0 ? LD32(base, p + 428) : 0;
      if (i == who || prop == 0) continue;
      const float dx = LDF(base, pad) - LDF(base, prop + 12), dz = LDF(base, pad + 8) - LDF(base, prop + 20);
      clear_of_bonds = dx * dx + dz * dz > 80.f * 80.f;
    }
    if (!clear_of_bonds) {
      ++crowded;
      continue;
    }
    // Not inside a guard, an object or a wall (the pad of a guard or a crate).
    if (!SpotFree(ctx, base, LDF(base, pad), LDF(base, pad + 4), LDF(base, pad + 8), LD32(base, pad + 40), nullptr)) {
      ++taken;
      continue;
    }
    REXKRNL_INFO("GECOOP player {} respawns beside player {}: pad {:08X}, {:.0f} away", who, mate, pad, d);
    ctx.r3.u64 = pad;
    return;
  }
  // Cradle, Caverns and Frigate have hardly a pad near most places: a respawn
  // there was the whole way back from the start (2026-12-23).
  if (const uint32_t pad = SpotBeside(ctx, base, who, mate_prop); pad != 0) {
    REXKRNL_INFO("GECOOP player {} respawns a step from player {}: at {:.0f}, {:.0f}, {:.0f}, no pad was open ({} pads, "
                 "{} out of sight, {} on a Bond, {} with no room)",
                 who, mate, LDF(base, pad), LDF(base, pad + 4), LDF(base, pad + 8), near.size(), blocked, crowded, taken);
    ctx.r3.u64 = pad;
    return;
  }
  REXKRNL_INFO("GECOOP player {} respawns at a start point: no open pad near player {} ({} pads, {} out of sight, {} "
               "on a Bond, {} with no room)",
               who, mate, near.size(), blocked, crowded, taken);
}

// Controllers. sub_820CA110(player) gives the controller (XInput user) a player
// reads: outside multiplayer mode it is always the active controller
// (sub_820EA698, the pad that started the game), whatever the player. In a
// co-op mission player n reads user n instead (the pad left of P1's in the
// first free slot; the real feature would let players pick).
extern "C" REX_FUNC(sub_820CA110) {
  const int32_t player = ctx.r3.s32;
  if (REXCVAR_GET(ge_coop_count_ticks)) {
    std::lock_guard lock(g_site_mutex);
    g_ctl_callers[(uint64_t(uint32_t(ctx.lr)) << 8) | uint8_t(player)]++;
  }
  __imp__sub_820CA110(ctx, base);
  if (g_coop_active && !ge::coop::g_net && player >= 0 && player < 4) {
    const int32_t active = ctx.r3.s32;
    ctx.r3.s64 = player == 0 ? active : (player <= active ? player - 1 : player);
  }
}
