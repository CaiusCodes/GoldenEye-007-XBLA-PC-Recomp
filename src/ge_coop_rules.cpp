// ge_coop_rules.cpp - online co-op: the rules the host chooses in the lobby
// (respawns, pickups), what a Bond carries when it starts and respawns, and
// what the level's scripts see when there is more than one Bond.
//
// Start kit. A co-op mission is a System Link match running a solo mission.
// The match spawns every Bond at its start, and again on each respawn, with
// its respawn handler (sub_820BF568, N64 mp_respawn_handler), which empties
// the inventory and gives the setup's intro items again. Its loop over the
// intro records knows types 0-6 only and steps 4 bytes over the others; a solo
// setup has a watch record (type 7, 12 bytes), so it lost its place and gave
// nothing: every Bond started with no weapons at all (Runway: solo gives fists
// and a silenced PP7, co-op had none for one frame on). Online co-op gives the
// kit after the handler as begin-life (sub_820BFF40) does: the intro's items
// and ammo, fists, the starting weapon in hand. The solo set-up of Bond's
// body also locked both hands' models (see GiveStartKit): this PC's Bond gets
// them back, or it never saw its gun or hands.
//
// Mission items. A respawn empties the inventory: a key or another mission
// item a Bond carried (inventory entries of type 2, the item's prop) was gone,
// detached from the level for good, which could leave an objective that no
// one can complete. Online co-op gives a respawned Bond back the items it
// carried (type 2 entries, and gadgets/keys/documents carried as weapons,
// items 33-83), and its death leaves those out of the weapons it drops.
//
// Respawns. Unlimited by default; with a limit a Bond's START no longer
// respawns it once it has used them all (the death handler's START check,
// sub_820A0548 at 0x820BFD04 online / 0x820BFD2C), and the death screen's
// "press start" says how many are left. The mission
// fails once every Bond is down and none has a respawn left (ge_coop.cpp).
//
// Pickups. Each PC has its own copy of the level's pickups, and only the
// Bonds' own PC takes them (a Bond's pickup on another PC's copy is refused
// here). Shared (default): the first Bond there gets it, and it is gone for
// the others. The match itself sends a pickup walked over and used up (ammo,
// guns, armour: those with a match id, sub_8216BCE8); the rest (a key or
// another item a Bond carries, a gun a guard dropped, which each PC makes for
// itself) is sent here and the other PCs take the same pickup out of their
// level (TICKOP_DISABLE). Separate: the match's message is cut and each PC
// keeps its own; a mission item a Bond took is still noted to the others for
// the level's scripts and objectives.
//
// Level scripts. On the host they run as one Bond (a guard's target, ge_coop.cpp);
// a level's own scripts run on every PC. Their checks of where Bond is and what
// he carries count any living Bond: distance to a pad (AI commands 82/83), in
// the room with a pad (85), has collected an object (86, ge_coop.cpp), has an
// item in hand (89), below a height (214). A switch a Bond uses (propobjInteract)
// and a gadget used on an object (door decoder, data thief...) are sent to the
// other PCs, which set the object's marks that the scripts read (activated,
// runtime bit 0x4000; gadget used, state bit 0x40) and work its link (a door).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "ge_mp_players.h"
#include "ge_coop.h"
#include "ge_init.h"
#include <rex/cvar.h>
#include <rex/logging/api.h>

REXCVAR_DEFINE_INT32(ge_coop_respawns, -1, "Debug",
                     "Co-op online without the lobby's co-op row (tests): respawns per Bond, -1 unlimited")
    .range(-1, 99);
REXCVAR_DEFINE_BOOL(ge_coop_shared_pickups, true, "Debug",
                    "Co-op online without the lobby's co-op row (tests): one copy of each pickup for every PC");
REXCVAR_DEFINE_BOOL(ge_coop_log_inventory, false, "Debug",
                    "Co-op online, tests only: log every change to a Bond's inventory");
REXCVAR_DEFINE_INT32(ge_coop_test_pickup, -1, "Debug",
                     "Co-op online, tests only: this PC's Bond takes the nearest pickup within this many units")
    .range(-1, 100000);
REXCVAR_DEFINE_INT32(ge_coop_test_pickup_type, -1, "Debug",
                     "Co-op online, tests only: ge_coop_test_pickup takes only objects of this type")
    .range(-1, 255);
REXCVAR_DEFINE_INT32(ge_coop_test_activate_type, -1, "Debug",
                     "Co-op online, tests only: this PC's Bond uses the nearest object of this type (as a switch)")
    .range(-1, 255);
REXCVAR_DEFINE_INT32(ge_coop_test_gadget_type, -1, "Debug",
                     "Co-op online, tests only: as if this PC's Bond used a gadget on the nearest object of this type")
    .range(-1, 255);
REXCVAR_DEFINE_INT32(ge_coop_test_set_flag, -1, "Debug",
                     "Co-op online tests: sets this bit (0-31) of the mission's script flags on this PC")
    .range(-1, 31);
REXCVAR_DEFINE_INT32(ge_coop_test_give_item, -1, "Debug",
                     "Co-op online, tests only: give this PC's Bond this item (N64 item number; + 100: a pair of them)")
    .range(-1, 188);
REXCVAR_DEFINE_INT32(ge_coop_test_warp_pad, -1, "Debug",
                     "Co-op online, tests only: move this PC's Bond onto this level pad (as a start puts it there)")
    .range(-1, 9999);
REXCVAR_DEFINE_INT32(ge_coop_test_warp_yaw, -1, "Debug",
                     "Co-op online, tests only: ge_coop_test_warp_pad turns the Bond to this heading (degrees)")
    .range(-1, 359);
REXCVAR_DEFINE_INT32(ge_coop_test_warp_chr, -1, "Debug",
                     "Co-op online, tests only: move this PC's Bond beside the living chr with this body number, on its floor")
    .range(-1, 255);
REXCVAR_DEFINE_INT32(ge_coop_test_list_tags, 0, "Debug",
                     "Co-op online, tests only: log the objects with setup tags 0..n-1 (type, position, pad)")
    .range(0, 512);
REXCVAR_DEFINE_BOOL(ge_coop_friendly_fire, true, "Debug",
                    "Co-op online without the lobby's co-op row (tests): the Bonds' shots hurt each other");
REXCVAR_DEFINE_BOOL(ge_coop_test_inventory, false, "Debug",
                    "Co-op online, tests only: log every Bond's inventory once");

namespace ge {
bool SetGameText(uint8_t* base, uint32_t id, const std::string& text);
}

namespace {

inline uint32_t LD32(uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
inline void ST32(uint8_t* b, uint32_t ga, uint32_t val) {
  const uint32_t v = __builtin_bswap32(val);
  std::memcpy(b + ga, &v, 4);
}
float LDF(uint8_t* b, uint32_t ga) {
  const uint32_t v = LD32(b, ga);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void STF(uint8_t* b, uint32_t ga, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  ST32(b, ga, v);
}

constexpr uint32_t kPlayerTable = ge::mp::kPlayerTable;
constexpr uint32_t kCurrentPlayerIndex = 0x82F1FC70;
constexpr uint32_t kCurrentPlayer = 0x82F1FAAC;  // g_CurrentPlayer
constexpr uint32_t kLevelFrame = 0x82F1E71C;
constexpr uint32_t kLevelClock = 0x82F1E718;     // 60ths of a second, at any frame rate; stands still while paused
constexpr uint32_t kPropList = 0x82F3038C;       // active props (prop+40 = next)
constexpr uint32_t kSetupIntro = 0x82F303A8;     // g_CurrentSetup.intro
constexpr uint32_t kStartWeapons = 0x82F1F42C;   // begin-life's starting weapon: right hand, left hand
constexpr uint32_t kInventory = 4744;            // player: inventory ring (entry +0 type, +4 value, +12 next)
constexpr uint32_t kAmmoHeld = 4580, kAmmoHeldEnd = 4700;  // player: ammo held per type
constexpr uint32_t kDead = 480;                  // player: dead or dying
constexpr uint32_t kViewport = 8528;             // player: viewport on this PC, -1 for none
constexpr uint32_t kBondProp = 428;              // player: Bond's prop
constexpr uint32_t kHandLock = 8400;             // player: hand model locked, right hand, left hand
constexpr uint32_t kHandBuffer = 2328;           // player: memory for the right hand's gun model

// Item numbers (N64 ITEM_IDS): fists; gadgets, keys and documents a Bond
// keeps through a respawn (bomb case .. bolt key).
constexpr uint32_t kItemFist = 1;
constexpr uint32_t kFirstMissionItem = 33, kLastMissionItem = 83;
// Grenades, the three kinds of mine and the detonator, with their ammo types:
// a mission has only so many of them, and some objectives need them.
constexpr uint32_t kFirstExplosive = 26, kLastExplosive = 30;
// The ammo a Bond keeps when he comes back: grenade, remote, proximity, timed,
// and the Golden Gun's. Egyptian has one Golden Gun and one set of bullets, and
// they were gone for the team with the Bond who carried them (2026-12-23).
constexpr uint32_t kKeptAmmo[] = {5, 7, 8, 9, 13};
constexpr uint32_t kGoldenGun = 19, kGoldenAmmo = 4;  // its place in kKeptAmmo
constexpr uint32_t kHandSize = 936, kHandItem = 2344, kHandMagazine = 2388;  // player: per hand
// Object types (obj+3) a Bond picks up.
constexpr uint8_t kObjKey = 4, kObjMagazine = 7, kObjWeapon = 8, kObjAmmo = 20, kObjArmour = 21;
constexpr int32_t kTickOpDisable = 2;

// Call sites (return addresses).
constexpr uint32_t kWalkOverPickup = 0x820E2348;   // sub_820E1E08: Bond walks over a pickup
constexpr uint32_t kScriptPickup = 0x82133530;    // sub_82131968: a script's "Bond collects object"
constexpr uint32_t kInteractPickup = 0x820E3E78;   // propobjInteract: an object picked up when used
constexpr uint32_t kPlayerInteract = 0x820CF538;   // bond_interact_object -> propobjInteract
constexpr uint32_t kGadgetFind = 0x820AD4F8;       // a gadget used: the object it is used on
constexpr uint32_t kDropHasItem = 0x820E3448;      // drop_inventory: does Bond carry this item
constexpr uint32_t kRespawnStart = 0x820BFD04, kRespawnStartSolo = 0x820BFD2C;
constexpr uint32_t kAiPadDistance1 = 0x82133044, kAiPadDistance2 = 0x821330A8;
constexpr uint32_t kAiInRoomWithPad = 0x82133124;
constexpr uint32_t kAiHandItem1 = 0x8213322C, kAiHandItem2 = 0x82133240;
constexpr uint32_t kAiBondProp = 0x82135418;

struct Rules {
  int respawns = -1;
  bool shared_pickups = true;
  bool friendly_fire = false;
};
Rules g_rules;
int g_respawns_used[4] = {};
bool g_respawned[4] = {};           // came back at least once in this mission
uint32_t g_respawn_clock[4] = {};   // ... and when last (kLevelClock)
bool g_no_way_back = false;  // RulesNoWayBack
constexpr uint32_t kCameraMode = 0x82F1F920;  // one for every player: 4 first person
constexpr uint32_t kClosingScene = 7;
bool g_player_interact = false;  // inside a Bond's own use of an object (sub_820CF4F0)
bool g_applying = false;         // working another PC's share here
std::set<std::string> g_script_logged;

bool LogInv() { return ge::coop::g_net && REXCVAR_GET(ge_coop_log_inventory); }

uint32_t Player(uint8_t* base, int i) { return i >= 0 && i < 4 ? LD32(base, kPlayerTable + 4 * i) : 0; }
bool IsLocal(uint8_t* base, uint32_t player) { return player != 0 && int32_t(LD32(base, player + kViewport)) >= 0; }
bool Alive(uint8_t* base, uint32_t player) {
  return player != 0 && LD32(base, player + kDead) == 0 && LD32(base, player + kBondProp) != 0;
}
int LocalBond(uint8_t* base) {
  for (int i = 0; i < 4; ++i)
    if (IsLocal(base, Player(base, i))) return i;
  return -1;
}

// Runs Fn with player `target` as the current player (sub_820C9B40), then
// switches back; Fn's results (r3, f1) are kept.
template <void (*Fn)(PPCContext&, uint8_t*)>
void RunAs(PPCContext& ctx, uint8_t* base, int target) {
  const uint32_t cur = LD32(base, kCurrentPlayerIndex);
  if (uint32_t(target) == cur) {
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
    ge::coop::GuestFrame frame(ctx);
    ctx.r3.u64 = cur;
    sub_820C9B40(ctx, base);
  }
}

// Inventory entries: (type, value).
std::vector<std::pair<uint32_t, uint32_t>> Inventory(uint8_t* base, uint32_t player) {
  std::vector<std::pair<uint32_t, uint32_t>> out;
  if (player == 0) return out;
  const uint32_t head = LD32(base, player + kInventory);
  uint32_t e = head;
  for (int n = 0; e != 0 && n < 100; ++n) {
    out.push_back({LD32(base, e), LD32(base, e + 4)});
    e = LD32(base, e + 12);
    if (e == head) break;
  }
  return out;
}
bool Carries(uint8_t* base, uint32_t player, uint32_t type, uint32_t value) {
  for (const auto& [t, v] : Inventory(base, player))
    if (t == type && v == value) return true;
  return false;
}
std::string InventoryText(uint8_t* base, uint32_t player) {
  std::string out;
  for (const auto& [t, v] : Inventory(base, player))
    out += t == 1 ? fmt::format(" w{}", v) : t == 2 ? fmt::format(" p{:08X}", v) : fmt::format(" t{}:{}", t, v);
  return out.empty() ? " (empty)" : out;
}

// What a pickup is, before it is taken (a weapon taken may be freed).
ge::coop::ShareInfo DescribeProp(uint8_t* base, uint32_t prop) {
  ge::coop::ShareInfo info;
  info.prop = prop;
  const uint32_t obj = prop != 0 ? LD32(base, prop + 8) : 0;
  if (obj != 0) {
    info.objtype = base[obj + 3];
    if (info.objtype == kObjWeapon) info.weapon = base[obj + 0x80];
  }
  if (prop != 0) std::memcpy(info.pos, base + prop + 12, 12);
  return info;
}

// The pickup another PC's Bond took, in this PC's level: the same prop if it is
// still there and the same kind of thing, else the nearest such one (a gun a
// guard dropped is made on each PC and has its own prop on each).
uint32_t FindPickup(uint8_t* base, const ge::coop::ShareInfo& info) {
  float px, py, pz;
  {
    uint32_t v[3];
    std::memcpy(v, info.pos, 12);
    float f[3];
    for (int k = 0; k < 3; ++k) {
      v[k] = __builtin_bswap32(v[k]);
      std::memcpy(&f[k], &v[k], 4);
    }
    px = f[0], py = f[1], pz = f[2];
  }
  uint32_t best = 0;
  float best_d = 100.f;
  uint32_t prop = LD32(base, kPropList);
  for (int n = 0; prop != 0 && n < 4000; ++n, prop = LD32(base, prop + 40)) {
    if (base[prop] != 1 && base[prop] != 4) continue;
    const uint32_t obj = LD32(base, prop + 8);
    if (obj == 0 || base[obj + 3] != info.objtype) continue;
    if (info.objtype == kObjWeapon && int32_t(base[obj + 0x80]) != info.weapon) continue;
    const float dx = LDF(base, prop + 12) - px, dy = LDF(base, prop + 16) - py, dz = LDF(base, prop + 20) - pz;
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (prop == info.prop && d < 60.f) return prop;
    if (d < best_d) {
      best_d = d;
      best = prop;
    }
  }
  return best;
}

// A Bond takes a pickup: the game's pickup (sub_820E1868), then the others hear
// of it. A pickup walked over and used up (TICKOP_FREE) that has a match id
// (prop+56 / +60) the match itself sends to the other PCs (sub_8216BCE8, cut
// in Separate below); the others (a key or another item a Bond carries, a
// gun a guard dropped: each PC makes its own) are sent here.
void PickupShared(PPCContext& ctx, uint8_t* base, const ge::coop::ShareInfo& info, bool walked) {
  const bool has_match_id = int32_t(LD32(base, info.prop + 56)) != -1 || int32_t(LD32(base, info.prop + 60)) != -1;
  __imp__sub_820E1868(ctx, base);
  const uint32_t op = ctx.r3.u32;
  if (op == 0) return;
  const bool match_sends = walked && op == 1 && has_match_id;
  ge::coop::ShareInfo sent = info;
  sent.holds = Carries(base, LD32(base, kCurrentPlayer), 2, info.prop);
  // The match's own message does not say who took it: the host has to know who
  // carries a mission item (HandOverFrame).
  if (match_sends && ge::coop::MissionItemPickup(info)) ge::coop::NetShare(base, ge::coop::kShareHeld, sent);
  if (g_rules.shared_pickups && !match_sends) ge::coop::NetShare(base, ge::coop::kSharePickup, sent);
  else if (!g_rules.shared_pickups && sent.holds) ge::coop::NetShare(base, ge::coop::kShareHeld, sent);
  static int logged = 0;
  if (logged++ < ge::coop::LogLimit(60))
    REXKRNL_INFO("GECOOP pickup: player {} took {:08X} (object type {}, weapon {}){}{}", LD32(base, kCurrentPlayerIndex),
                 info.prop, info.objtype, info.weapon, sent.holds ? ", carried" : "",
                 !g_rules.shared_pickups ? ", still there for the others"
                 : match_sends           ? ", gone for everyone (the match's message)"
                                         : ", gone for everyone");
}

// The setup's intro records (N64 SetupIntro*): sizes by type.
void GiveStartKit(PPCContext& ctx, uint8_t* base, uint32_t player) {
  ge::coop::GuestFrame frame(ctx);
  // A co-op Bond's start takes the solo set-up of Bond's body (sub_820B5A38
  // with one player: the level's Bond, his body made in the right hand's
  // weapon buffer for the intro), which locks both hands' models
  // (remove_item_in_hand); solo unlocks them when the intro ends, which a
  // match has none of, so a co-op Bond never saw his gun or hands (the HUD and
  // firing worked). This PC's own Bond is never drawn here, so its hands are
  // unlocked and its weapon models load into that buffer as in solo. Another
  // PC's Bond has its body here in that buffer: its gun gets a buffer of its
  // own, so that who watches it in first person sees the gun (j, 2026-12-31).
  if (IsLocal(base, player)) {
    if (LogInv() && (LD32(base, player + kHandLock) || LD32(base, player + kHandLock + 4)))
      REXKRNL_INFO("GECOOP start kit: hands unlocked (were {} {})", LD32(base, player + kHandLock),
                   LD32(base, player + kHandLock + 4));
    ST32(base, player + kHandLock, 0);
    ST32(base, player + kHandLock + 4, 0);
  } else if (LD32(base, player + kHandLock) != 0) {
    ctx.r3.u64 = LD32(base, 0x8242049Cu);  // the right hand's size, as the setup of the hands asks for (sub_820ADBE0)
    ctx.r4.u64 = 1;                        // the level's memory, where the player's record is too
    sub_8209CBC8(ctx, base);
    if (const uint32_t buffer = ctx.r3.u32; buffer != 0) {
      ST32(base, player + kHandBuffer, buffer);
      ST32(base, player + kHandLock, 0);
      ST32(base, player + kHandLock + 4, 0);
    }
    REXKRNL_INFO("GECOOP a teammate's gun buffer: {:08X}", LD32(base, player + kHandBuffer));
  }
  sub_820C08D8(ctx, base);  // empty the inventory
  for (uint32_t off = kAmmoHeld; off < kAmmoHeldEnd; off += 4) ST32(base, player + off, 0);
  sub_8213D740(ctx, base);  // the demo flag the intro records carry
  const uint32_t demo = ctx.r3.u32;
  uint32_t rec = LD32(base, kSetupIntro);
  for (int n = 0; rec != 0 && n < 256; ++n) {
    const uint32_t type = LD32(base, rec);
    if (type == 9) break;  // end
    switch (type) {
      case 0: rec += 12; break;  // spawn
      case 1:                    // item: right hand, left hand (-1 none)
        if (LD32(base, rec + 12) == demo) {
          ctx.r3.u64 = LD32(base, rec + 4);
          sub_820BFE00(ctx, base);  // the item's thrown model (grenade, mine...), as begin-life does
          if (int32_t(LD32(base, rec + 8)) >= 0) {
            ctx.r3.u64 = LD32(base, rec + 8);
            sub_820BFE00(ctx, base);
          }
          ctx.r3.u64 = LD32(base, rec + 4);
          if (int32_t(LD32(base, rec + 8)) >= 0) {
            ctx.r4.u64 = LD32(base, rec + 8);
            sub_820C0EA0(ctx, base);  // bondinvAddDoublesInvItem
          } else {
            sub_820C0E00(ctx, base);  // bondinvAddInvItem
          }
        }
        rec += 16;
        break;
      case 2:  // ammo: type, amount
        if (LD32(base, rec + 12) == demo) {
          ctx.r3.u64 = LD32(base, rec + 4);
          ctx.r4.u64 = LD32(base, rec + 8);
          sub_820AA8E8(ctx, base);
        }
        rec += 16;
        break;
      case 3: rec += 32; break;            // swirl
      case 4: case 5: rec += 8; break;     // animation, cuff
      case 6: rec += 40; break;            // camera
      case 7: rec += 12; break;            // watch
      case 8: rec += 8; break;             // credits
      default:
        REXKRNL_WARN("GECOOP start kit: unknown intro record type {} at {:08X}", type, rec);
        rec = 0;
        break;
    }
  }
  ctx.r3.u64 = kItemFist;
  sub_820C0E00(ctx, base);
  ctx.r3.u64 = 1;
  ctx.r4.u64 = LD32(base, kStartWeapons + 4);
  sub_820A0CF8(ctx, base);  // left hand
  ctx.r3.u64 = 0;
  ctx.r4.u64 = LD32(base, kStartWeapons);
  sub_820A0CF8(ctx, base);  // right hand
}

void ShowLine(PPCContext& ctx, uint8_t* base, const std::string& text) {
  if (!ge::SetGameText(base, 0xF0B7u, text)) return;
  ge::coop::ShowScriptText(ctx, base, 0xF0B7u, false);
}

}  // namespace

namespace ge::coop {

bool MissionItemPickup(const ShareInfo& info) {
  return info.objtype == kObjWeapon && info.weapon >= int32_t(kFirstMissionItem) && info.weapon <= int32_t(kLastMissionItem);
}

bool FriendlyFire() { return g_net && g_rules.friendly_fire; }

// Every PC runs every Bond's respawn. Another PC's comes a moment later here,
// but until then that Bond is still down here, so there is no gap.
bool SafeFromMates(uint8_t* base, int player) {
  constexpr uint32_t kSafeTicks = 180;
  const uint32_t p = Player(base, player);
  if (!g_net || p == 0) return false;
  const bool down = LD32(base, p + kDead) != 0;
  const uint32_t ticks = LD32(base, kLevelClock) - g_respawn_clock[player];
  if (!down && (!g_respawned[player] || ticks >= kSafeTicks)) return false;
  static int logged = 0;
  if (logged++ < LogLimit(40))
    REXKRNL_INFO("GECOOP friendly fire: player {} not hurt ({})", player,
                 down ? std::string("down") : fmt::format("back for {:.2f} s", ticks / 60.0));
  return true;
}

bool CurrentPlayerLocal(uint8_t* base) { return IsLocal(base, LD32(base, kCurrentPlayer)); }

void RulesNoWayBack() {
  if (!g_no_way_back) REXKRNL_INFO("GECOOP rules: the level blows up around the Bonds: no respawns any more");
  g_no_way_back = true;
}

bool OutOfRespawns(int player) {
  if (g_net && g_no_way_back) return true;
  return g_net && g_rules.respawns >= 0 && player >= 0 && player < 4 && g_respawns_used[player] >= g_rules.respawns;
}

// A Bond who has just come back isn't in the room he came back in, as far as
// the level's scripts can tell, until he has left it once. Frigate's start is
// its exit too (the boat): a respawn there ended the mission as failed one
// second later (2026-12-23). In any other room than the ones the mission starts
// in this lasts 15 s at most, and not at all where a teammate is already.
struct CameBack {
  bool on = false;      // down, or back and still there
  bool placed = false;  // back: room, x, z and frame are set
  bool start = false;   // it is a room the mission starts in
  uint32_t room = 0, frame = 0;
  float x = 0, z = 0;
};
static CameBack g_came_back[4];
static std::set<uint32_t> g_start_rooms;
static bool g_seen_up[4] = {};

static int BondRoom(uint8_t* base, uint32_t player) {
  const uint32_t tile = LD32(base, LD32(base, player + kBondProp) + 24);
  return tile != 0 ? int(base[tile + 3]) : -1;
}

static void CameBackFrame(uint8_t* base) {
  const uint32_t now = LD32(base, 0x82F1E71Cu);
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = Player(base, i);
    CameBack& b = g_came_back[i];
    if (p == 0) continue;
    if (!Alive(base, p)) {
      if (g_seen_up[i]) b = CameBack{.on = true};
      continue;
    }
    const int room = BondRoom(base, p);
    if (room < 0) continue;
    if (!g_seen_up[i]) {
      g_seen_up[i] = true;
      g_start_rooms.insert(uint32_t(room));
    }
    if (!b.on) continue;
    const uint32_t prop = LD32(base, p + kBondProp);
    const float x = LDF(base, prop + 12), z = LDF(base, prop + 20);
    if (!b.placed) {
      b.placed = true;
      b.room = uint32_t(room), b.frame = now, b.x = x, b.z = z;
      b.start = g_start_rooms.count(b.room) != 0;
      for (int k = 0; k < 4; ++k)
        if (k != i && !g_came_back[k].on && Alive(base, Player(base, k)) && BondRoom(base, Player(base, k)) == room) b.on = false;
      if (b.on) REXKRNL_INFO("GECOOP player {} is back in room {}{}: not there for the scripts until it has left", i, room,
                             b.start ? " (a start)" : "");
      continue;
    }
    const bool gone = uint32_t(room) != b.room && std::hypot(x - b.x, z - b.z) > 200.0f;
    if (gone || (!b.start && now - b.frame > 900)) {
      b.on = false;
      REXKRNL_INFO("GECOOP player {} counts for room {} again", i, b.room);
    }
  }
}

// The room check of a script, r4 its pad: not this Bond's answer.
static bool JustCameBack(uint8_t* base, int player, uint32_t pad) {
  if (player < 0 || player >= 4 || !g_came_back[player].on) return false;
  if (!g_came_back[player].placed) return true;
  const uint32_t tile = LD32(base, LD32(base, 0x82F303B8u) + 44u * pad + 40);
  return tile == 0 || base[tile + 3] == g_came_back[player].room;
}

// The weapons a mission has only so many of (kKeptAmmo's order), with
// their ammo types.
struct LimitedWeapon {
  uint32_t item, ammo;
};
constexpr LimitedWeapon kLimited[] = {{26, 5}, {27, 9}, {28, 8}, {29, 7}, {30, 0}, {kGoldenGun, 13}};
static int g_limited_told[std::size(kLimited)];  // what the host knows of this PC's Bond

// Objects a guard's script gave this PC's Bond, taken once he is up.
static std::vector<uint32_t> g_gifts;

void RulesStageStart(uint8_t* base, bool net, const LobbyChoice& lobby) {
  (void)base;
  std::fill(std::begin(g_respawns_used), std::end(g_respawns_used), 0);
  std::fill(std::begin(g_respawned), std::end(g_respawned), false);
  DroneGunsReset();
  HatsReset();
  g_script_logged.clear();
  g_gifts.clear();
  std::fill(std::begin(g_limited_told), std::end(g_limited_told), -1);
  std::fill(std::begin(g_came_back), std::end(g_came_back), CameBack{});
  std::fill(std::begin(g_seen_up), std::end(g_seen_up), false);
  g_start_rooms.clear();
  g_no_way_back = false;
  ScoreStageStart();
  g_rules = Rules{};
  if (!net) return;
  if (lobby.on) {
    g_rules.respawns = lobby.respawns;
    g_rules.shared_pickups = lobby.shared_pickups;
    g_rules.friendly_fire = lobby.friendly_fire;
  } else {
    g_rules.respawns = REXCVAR_GET(ge_coop_respawns);
    g_rules.shared_pickups = REXCVAR_GET(ge_coop_shared_pickups);
    g_rules.friendly_fire = REXCVAR_GET(ge_coop_friendly_fire);
  }
  REXKRNL_INFO("GECOOP rules: respawns {}, pickups {}, friendly fire {}{}",
               g_rules.respawns < 0 ? std::string("unlimited") : std::to_string(g_rules.respawns),
               g_rules.shared_pickups ? "shared" : "separate", g_rules.friendly_fire ? "on" : "off",
               lobby.on ? " (the lobby's choice)" : " (test cvars)");
}

bool RemapRespawnText(uint8_t* base, uint32_t& id) {
  if (!g_net) return false;
  const int cur = int(LD32(base, kCurrentPlayerIndex));
  const uint32_t player = Player(base, cur);
  if (!IsLocal(base, player) || LD32(base, player + kDead) == 0) return false;
  if (LD32(base, kCameraMode) == kClosingScene) {  // the mission is over: no line over its scene
    if (!SetGameText(base, 0xF0B6u, " ")) return false;
    id = 0xF0B6u;
    return true;
  }
  if (g_rules.respawns < 0 && !g_no_way_back) return false;
  const int left = g_no_way_back ? 0 : std::max(0, g_rules.respawns - g_respawns_used[cur]);
  const std::string text = left == 0 ? "no respawns left" : fmt::format("press start ({} left)", left);
  if (!SetGameText(base, 0xF0B6u, text)) return false;
  id = 0xF0B6u;
  return true;
}

void ApplyShare(PPCContext& ctx, uint8_t* base, ShareKind kind, const ShareInfo& info, int origin) {
  if (kind == kSharePickup || kind == kShareHeld) {
    if (kind != kSharePickup) return;
    const uint32_t prop = FindPickup(base, info);
    if (prop == 0) {
      REXKRNL_INFO("GECOOP pickup: player {} took {:08X} (object type {}, weapon {}); already gone here",
                   origin, info.prop, info.objtype, info.weapon);
      return;
    }
    {
      GuestFrame frame(ctx);
      ctx.r3.u64 = prop;
      ctx.r4.u64 = uint32_t(kTickOpDisable);
      sub_820CF358(ctx, base);  // propExecuteTickOperation: out of the rooms and the prop list
    }
    REXKRNL_INFO("GECOOP pickup: player {} took {:08X} (object type {}, weapon {}); {:08X} taken out here", origin,
                 info.prop, info.objtype, info.weapon, prop);
    return;
  }
  if (kind == kShareBlownUp) {
    REXKRNL_INFO("GECOOP plastique went off on player {}'s PC: the explosions come here too", origin);
    GuestFrame frame(ctx);
    ctx.r3.u64 = 120;  // frames until the first, as the plastique has it
    __imp__sub_820B5808(ctx, base);
    RulesNoWayBack();
    return;
  }
  // A switch or a gadget: a level object, the same prop on every PC.
  uint32_t prop = LD32(base, kPropList), found = 0;
  for (int n = 0; prop != 0 && n < 4000 && found == 0; ++n, prop = LD32(base, prop + 40))
    if (prop == info.prop) found = prop;
  const uint32_t obj = found != 0 ? LD32(base, found + 8) : 0;
  // (A gadget also works on a door, prop type 2: Facility's decoder.)
  if (obj == 0 || (base[found] != 1 && base[found] != 4 && !(kind == kShareGadget && base[found] == 2))) {
    REXKRNL_INFO("GECOOP {}: player {} used {:08X}; no such object here", kind == kShareGadget ? "gadget" : "switch",
                 origin, info.prop);
    return;
  }
  if (kind == kShareGadget) {
    base[obj + 2] |= 0x40;  // PROPSTATE_ACTIVATED: IFBondUsedGadgetOnObject
    REXKRNL_INFO("GECOOP gadget: player {} used a gadget on {:08X}", origin, found);
    return;
  }
  // propobjInteract here, as the Bond's use: its alarm, its "activated" mark
  // and its linked door. Its pickup (an object taken when used) came as a
  // pickup of its own.
  const uint32_t flags = LD32(base, obj + 8);
  if (flags & 0x00080000u) ST32(base, obj + 8, flags & ~0x00080000u);
  {
    GuestFrame frame(ctx);
    g_applying = true;
    ctx.r3.u64 = found;
    sub_820E3DF0(ctx, base);
    g_applying = false;
  }
  if (flags & 0x00080000u) ST32(base, obj + 8, LD32(base, obj + 8) | 0x00080000u);
  REXKRNL_INFO("GECOOP switch: player {} used {:08X} (object type {}); used here too", origin, found, base[obj + 3]);
}

// Is this prop on the level's list of active props? One a Bond carries is not.
static bool InLevel(uint8_t* base, uint32_t prop) {
  uint32_t p = LD32(base, kPropList);
  for (int n = 0; p != 0 && n < 4000; ++n, p = LD32(base, p + 40))
    if (p == prop) return true;
  return false;
}

// How many of it this Bond has, the one in the hand too (it is off the count);
// -1 without the item.
static int LimitedHeld(uint8_t* base, uint32_t player, const LimitedWeapon& w) {
  if (!Carries(base, player, 1, w.item)) return -1;
  int n = w.ammo != 0 ? int(LD32(base, player + kAmmoHeld + 4 * w.ammo)) : 0;
  for (uint32_t hand = 0; hand < 2 && w.ammo != 0; ++hand)
    if (LD32(base, player + kHandItem + kHandSize * hand) == w.item)
      n += std::max(0, int32_t(LD32(base, player + kHandMagazine + kHandSize * hand)));
  return std::clamp(n, 0, 255);
}
static const LimitedWeapon* Limited(uint32_t item) {
  for (const auto& w : kLimited)
    if (w.item == item) return &w;
  return nullptr;
}

// A client tells the host what its Bond has of them, when that changes: the
// host cannot see another PC's Bond's inventory, and has to hand it over when
// that Bond is out of the mission (HandOverFrame). Not while he is down.
static void TellLimited(uint8_t* base, int me) {
  if (NetIsHost() || LD32(base, kLevelFrame) % 30 != 11 || !Alive(base, Player(base, me))) return;
  for (size_t i = 0; i < std::size(kLimited); ++i) {
    const int n = LimitedHeld(base, Player(base, me), kLimited[i]);
    if (n == g_limited_told[i]) continue;
    g_limited_told[i] = n;
    ShareInfo info;
    info.weapon = int32_t(kLimited[i].item);
    info.holds = n >= 0;
    info.prop = uint32_t(std::max(n, 0));
    NetShare(base, kShareLimited, info);
  }
}

// Host: a Bond who is out of respawns, or whose PC has gone, carries mission
// items nobody could get any more, and the mission could not be finished: a
// Bond who is up gets them (over the message a guard's gift uses).
static void HandOverFrame(PPCContext& ctx, uint8_t* base) {
  static uint32_t down_since[4] = {};
  const uint32_t now = LD32(base, kLevelFrame);
  if (!NetIsHost() || now % 60 != 17 || NetMissionResult() != 0 || LD32(base, kCameraMode) == kClosingScene) return;
  bool lost[4] = {}, any = false;
  int to = -1;
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = Player(base, i);
    const bool gone = p != 0 && !NetPlayerPresent(base, i) && now > 60 * 60;  // (a guest has a minute to join)
    const bool down = p != 0 && LD32(base, p + kDead) != 0 && OutOfRespawns(i);
    if (!down) down_since[i] = 0;
    else if (down_since[i] == 0 || down_since[i] > now) down_since[i] = now;
    lost[i] = gone || (down && now - down_since[i] >= 180);
    any = any || lost[i];
    if (to < 0 && !gone && p != 0 && Alive(base, p)) to = i;
  }
  if (!any || to < 0) return;
  std::vector<std::pair<uint32_t, int>> carried = NetCarriedElsewhere();
  const int me = LocalBond(base);
  static uint32_t own_given = 0;  // the frame this PC's own were handed over
  if (me >= 0 && lost[me] && down_since[me] != own_given) {
    own_given = down_since[me];
    for (const auto& [t, v] : Inventory(base, Player(base, me)))
      if ((t == 2 && v != 0) || (t == 1 && v >= kFirstMissionItem && v <= kLastMissionItem)) carried.push_back({v, me});
    for (const auto& w : kLimited)
      if (const int n = LimitedHeld(base, Player(base, me), w); n >= 0) carried.push_back({w.item | uint32_t(n) << 8, me});
  }
  for (const auto& [what, from] : carried) {
    if (from < 0 || from > 3 || !lost[from] || from == to) continue;
    // No mines left of the one he had: nothing to hand over. (The Golden Gun
    // and the detonator are worth having without.)
    if (what < 0x10000u && (what & 0xFFu) >= kFirstExplosive && (what & 0xFFu) < kLastExplosive && what >> 8 == 0) {
      NetCarriedMoved(what, from);
      continue;
    }
    REXKRNL_INFO("GECOOP hand-over: player {} is out of the mission and carried {:X}: player {} gets it", from, what, to);
    NetCarriedMoved(what, from);
    NetHostGiveObject(base, what, to);
    ObjectGiven(ctx, base, what, to);
  }
}

void TakeGifts(PPCContext& ctx, uint8_t* base, int me) {
  if (g_gifts.empty()) return;
  const uint32_t player = Player(base, me);
  if (player == 0 || LD32(base, player + kDead) != 0) return;
  const std::vector<uint32_t> gifts = std::move(g_gifts);
  g_gifts.clear();
  const uint32_t cur = LD32(base, kCurrentPlayerIndex);
  GuestFrame frame(ctx);
  ctx.r3.u64 = uint32_t(me);
  sub_820C9B40(ctx, base);  // this PC's Bond is the current player
  bool handed_over = false;
  for (const uint32_t prop : gifts) {
    // From a Bond who is out of the mission (HandOverFrame): an item by its
    // number, or an object that is on no list of the level any more. Straight
    // into the inventory, as a respawn puts back what a Bond keeps.
    if (prop < 0x10000u) {
      const uint32_t item = prop & 0xFFu;
      if (const LimitedWeapon* w = Limited(item); w != nullptr && w->ammo != 0 && prop >> 8 != 0) {
        const uint32_t at = player + kAmmoHeld + 4 * w->ammo;
        ST32(base, at, std::min(LD32(base, at) + (prop >> 8), 999u));
        handed_over = true;
      }
      if (Carries(base, player, 1, item)) continue;
      ctx.r3.u64 = item;
      sub_820C0E00(ctx, base);
      handed_over = true;
      continue;
    }
    if (LD32(base, prop + 8) == 0 || Carries(base, player, 2, prop)) continue;
    if (LD32(base, prop + 32) == 0 && !InLevel(base, prop)) {
      ctx.r3.u64 = prop;
      sub_820C10B0(ctx, base);  // bondinvAddPropToInv
      handed_over = true;
      continue;
    }
    ctx.r3.u64 = prop;
    ctx.r4.u64 = 0;
    PickupShared(ctx, base, DescribeProp(base, prop), false);
    ctx.r4.u64 = ctx.r3.u32;
    ctx.r3.u64 = prop;
    sub_820CF358(ctx, base);  // as the script's command does with the pickup's answer
  }
  if (handed_over) {
    ShowLine(ctx, base, "You carry your teammate's mission items now");
    REXKRNL_INFO("GECOOP hand-over: player {} carries{}", me, InventoryText(base, player));
  }
  ctx.r3.u64 = cur;
  sub_820C9B40(ctx, base);
}

// A guard's script gave a Bond an object (NetHostGiveObject): that Bond's PC
// takes it, on the others it leaves the guard.
void ObjectGiven(PPCContext& ctx, uint8_t* base, uint32_t prop, int player) {
  const uint32_t item = prop & 0xFFu;
  if ((prop >= kFirstMissionItem && prop <= kLastMissionItem) ||
      (prop < 0x10000u && Limited(item) != nullptr)) {  // an item by its number (HandOverFrame)
    if (player == LocalBond(base)) g_gifts.push_back(prop);
    return;
  }
  if (prop < 0x82000000u || (base[prop] != 1 && base[prop] != 4) || LD32(base, prop + 8) == 0) {
    REXKRNL_INFO("GECOOP gift: object {:08X} for player {} is not here", prop, player);
    return;
  }
  if (player == LocalBond(base)) {
    g_gifts.push_back(prop);
    return;
  }
  GuestFrame frame(ctx);
  if (LD32(base, prop + 32) != 0) {
    ctx.r3.u64 = prop;
    sub_820DA578(ctx, base);  // off the guard who carries it
  } else if (!g_rules.shared_pickups || !InLevel(base, prop)) {
    return;  // another Bond carried it: out of the level here, or (Separate) still there for this one
  }
  ctx.r3.u64 = prop;
  ctx.r4.u64 = uint32_t(kTickOpDisable);
  sub_820CF358(ctx, base);
}

// This PC's Bond has fallen off Cradle: see sub_820B3C98 below.
static void CradleFall(PPCContext& ctx, uint8_t* base, int me) {
  constexpr uint32_t kCradleStage = 41;
  constexpr float kDeadBelow = -4070.0f;
  const uint32_t p = Player(base, me);
  if (LD32(base, 0x82423E00u) != kCradleStage || !Alive(base, p) || LD32(base, kCameraMode) == kClosingScene) return;
  if (LDF(base, LD32(base, p + kBondProp) + 16) >= kDeadBelow) return;
  static uint32_t logged = 0;
  if (const uint32_t now = LD32(base, 0x82F1E71Cu); now - logged > 120) {
    logged = now;
    REXKRNL_INFO("GECOOP player {} fell off Cradle", me);
  }
  GuestFrame frame(ctx);
  ctx.f1.f64 = 1000.0;
  ctx.f2.f64 = 0.0;
  ctx.f3.f64 = 0.0;
  ctx.r6.s64 = me;
  ctx.r7.s64 = 0;
  RunAs<sub_820BED38>(ctx, base, me);
}

void RulesFrame(PPCContext& ctx, uint8_t* base) {
  if (!g_net) return;
  CameBackFrame(base);
  ScoreFrame(ctx, base);
  if (REXCVAR_GET(ge_coop_test_inventory)) {
    REXCVAR_SET(ge_coop_test_inventory, false);
    for (int i = 0; i < 4; ++i)
      if (const uint32_t p = Player(base, i))
        REXKRNL_INFO("GECOOP test: player {} ({}, {}) carries{}", i, IsLocal(base, p) ? "here" : "remote",
                     LD32(base, p + kDead) ? "down" : "up", InventoryText(base, p));
  }
  const int me = LocalBond(base);
  if (me < 0) return;
  if (NetPortTaken()) {
    static uint32_t shown = 0;
    if (const uint32_t now = LD32(base, kLevelFrame); shown > now || now - shown > 300 || shown == 0) {
      shown = now;
      ShowLine(ctx, base, fmt::format("No co-op: UDP port {} {}", NetPort(),
                                      NetPortInUse() ? "is in use" : "cannot be opened"));
    }
  }
  // The others' guards, hits and objectives never arrive then: say so rather than
  // leave the player in a mission that looks alive but can't be finished together.
  // (Longer lines run into the ammunition count.)
  if (const int why = NetNoChannel(); why != 0) {
    static uint32_t shown = 0;
    if (const uint32_t now = LD32(base, kLevelFrame); shown > now || now - shown > 600 || shown == 0) {
      shown = now;
      ShowLine(ctx, base, why == 1      ? "No answer from the host: no co-op"
                          : NetIsHost() ? "A player has another game version"
                                        : "The host has another game version");
    }
  }
  // Guards stand still or jump then; say that it is the network.
  if (const int slow = NetSlow(); slow >= 0) {
    static uint32_t shown = 0;
    if (const uint32_t now = LD32(base, kLevelFrame); shown > now || now - shown > 900 || shown == 0) {
      shown = now;
      ShowLine(ctx, base, NetIsHost() ? "A player's connection is too slow" : "Slow connection to the host");
    }
  }
  TellLimited(base, me);
  HandOverFrame(ctx, base);
  TakeGifts(ctx, base, me);
  CradleFall(ctx, base, me);
  if (const int tags = REXCVAR_GET(ge_coop_test_list_tags); tags > 0) {
    REXCVAR_SET(ge_coop_test_list_tags, 0);
    for (int t = 0; t < tags; ++t) {
      uint32_t obj;
      {
        GuestFrame frame(ctx);
        ctx.r3.u64 = uint32_t(t);
        sub_820CBF58(ctx, base);  // the object with this tag
        obj = ctx.r3.u32;
      }
      if (obj == 0) continue;
      const uint32_t prop = LD32(base, obj + 16);
      const int16_t pad = int16_t((base[obj + 6] << 8) | base[obj + 7]);
      REXKRNL_INFO("GECOOP test: tag {} object {:08X} type {} model {} pad {} prop {:08X} at ({:.0f}, {:.0f}, {:.0f}) "
                   "flags {:08X} state {:08X}",
                   t, obj, base[obj + 3], int16_t((base[obj + 4] << 8) | base[obj + 5]), pad, prop,
                   prop ? LDF(base, prop + 12) : 0.f, prop ? LDF(base, prop + 16) : 0.f,
                   prop ? LDF(base, prop + 20) : 0.f, LD32(base, obj + 8), LD32(base, obj + 100));
    }
  }
  if (const int pad_index = REXCVAR_GET(ge_coop_test_warp_pad); pad_index >= 0) {
    // The game's own "put the Bond here" (sub_820CA6D0, used by the exits and
    // cut-scenes that move Bond to a pad): position, heading and pitch, floor
    // tile (by its room and id, as those callers pass the pad's tile), the
    // walk state, the body and the prop's rooms.
    REXCVAR_SET(ge_coop_test_warp_pad, -1);
    const uint32_t player = Player(base, me);
    const uint32_t pad = LD32(base, 0x82F303B8u) + 44u * uint32_t(pad_index);
    const uint32_t tile = LD32(base, pad + 40);
    if (player != 0 && tile != 0 && Alive(base, player)) {
      const int want = REXCVAR_GET(ge_coop_test_warp_yaw);
      const float yaw = want >= 0 ? float(want) : LDF(base, player + 596);
      GuestFrame frame(ctx);
      for (int k = 0; k < 3; ++k) ST32(base, frame.args + 4 * k, LD32(base, pad + 4 * k));
      ctx.r3.u64 = frame.args;
      ctx.f1.f64 = yaw;
      ctx.f2.f64 = 0.0;
      ctx.r6.u64 = base[tile + 2];
      ctx.r7.u64 = uint32_t(base[tile] << 8 | base[tile + 1]);
      RunAs<sub_820CA6D0>(ctx, base, me);
      const uint32_t prop = LD32(base, player + 428);
      REXKRNL_INFO("GECOOP test: player {} moved to pad {} ({:.0f}, {:.0f}, {:.0f}), floor tile {:08X}, prop tile {:08X}",
                   me, pad_index, LDF(base, prop + 12), LDF(base, prop + 16), LDF(base, prop + 20), tile,
                   LD32(base, prop + 24));
    }
  }
  if (const int body = REXCVAR_GET(ge_coop_test_warp_chr); body >= 0) {
    // Beside a chr (a boss on a ledge no pad reaches: Cradle's Trevelyan): 60
    // units from it toward this Bond, on the chr's own floor tile, facing it.
    REXCVAR_SET(ge_coop_test_warp_chr, -1);
    const uint32_t player = Player(base, me);
    uint32_t chr_prop = 0;
    uint32_t prop = LD32(base, kPropList);
    for (int n = 0; prop != 0 && n < 4000; ++n, prop = LD32(base, prop + 40)) {
      const uint32_t chr = base[prop] == 3 ? LD32(base, prop + 8) : 0;
      if (chr != 0 && base[chr + 15] == body && base[chr + 7] != 4 && base[chr + 7] != 5) {
        chr_prop = prop;
        break;
      }
    }
    const uint32_t tile = chr_prop != 0 ? LD32(base, chr_prop + 24) : 0;
    if (player != 0 && tile != 0 && Alive(base, player)) {
      const uint32_t me_prop = LD32(base, player + 428);
      const float cx = LDF(base, chr_prop + 12), cy = LDF(base, chr_prop + 16), cz = LDF(base, chr_prop + 20);
      float dx = LDF(base, me_prop + 12) - cx, dz = LDF(base, me_prop + 20) - cz;
      const float d = std::sqrt(dx * dx + dz * dz);
      dx = d > 1.f ? dx / d : 1.f;
      dz = d > 1.f ? dz / d : 0.f;
      const float yaw = std::fmod(std::atan2(dx, -dz) * 57.29578f + 360.f, 360.f);  // facing (-dx, -dz)
      GuestFrame frame(ctx);
      STF(base, frame.args + 0, cx + 60.f * dx);
      STF(base, frame.args + 4, cy);
      STF(base, frame.args + 8, cz + 60.f * dz);
      ctx.r3.u64 = frame.args;
      ctx.f1.f64 = yaw;
      ctx.f2.f64 = 0.0;
      ctx.r6.u64 = base[tile + 2];
      ctx.r7.u64 = uint32_t(base[tile] << 8 | base[tile + 1]);
      RunAs<sub_820CA6D0>(ctx, base, me);
      REXKRNL_INFO("GECOOP test: player {} moved beside chr body {} (prop {:08X} at {:.0f}, {:.0f}, {:.0f}), now at {:.0f}, {:.0f}, {:.0f}",
                   me, body, chr_prop, cx, cy, cz, LDF(base, me_prop + 12), LDF(base, me_prop + 16),
                   LDF(base, me_prop + 20));
    } else {
      REXKRNL_INFO("GECOOP test: no living chr with body {}", body);
    }
  }
  if (const int bit = REXCVAR_GET(ge_coop_test_set_flag); bit >= 0) {
    REXCVAR_SET(ge_coop_test_set_flag, -1);
    ST32(base, 0x83062BC4u, LD32(base, 0x83062BC4u) | 1u << bit);
    REXKRNL_INFO("GECOOP test: script flags now {:08X}", LD32(base, 0x83062BC4u));
  }
  if (const int item = REXCVAR_GET(ge_coop_test_give_item); item >= 0) {
    REXCVAR_SET(ge_coop_test_give_item, -1);
    {
      GuestFrame frame(ctx);
      ctx.r3.u64 = uint32_t(item % 100);
      ctx.r4.u64 = uint32_t(item % 100);
      if (item >= 100) RunAs<sub_820C0EA0>(ctx, base, me);  // a pair
      else RunAs<sub_820C0E00>(ctx, base, me);
    }
    REXKRNL_INFO("GECOOP test: player {} given item {}: carries{}", me, item, InventoryText(base, Player(base, me)));
  }
  if (REXCVAR_GET(ge_coop_test_pickup) >= 0) {
    const float range = float(REXCVAR_GET(ge_coop_test_pickup));
    REXCVAR_SET(ge_coop_test_pickup, -1);
    const uint32_t bond = LD32(base, Player(base, me) + kBondProp);
    uint32_t best = 0;
    float best_d = range > 0 ? range : 1e9f;
    uint32_t prop = LD32(base, kPropList);
    for (int n = 0; bond != 0 && prop != 0 && n < 4000; ++n, prop = LD32(base, prop + 40)) {
      if (base[prop] != 1 && base[prop] != 4) continue;
      const uint32_t obj = LD32(base, prop + 8);
      if (obj == 0) continue;
      const uint8_t t = base[obj + 3];
      if (REXCVAR_GET(ge_coop_test_pickup_type) >= 0 ? t != REXCVAR_GET(ge_coop_test_pickup_type)
                                                    : (t != kObjKey && t != kObjMagazine && t != kObjWeapon &&
                                                       t != kObjAmmo && t != kObjArmour))
        continue;
      const float dx = LDF(base, prop + 12) - LDF(base, bond + 12), dz = LDF(base, prop + 20) - LDF(base, bond + 20);
      const float d = std::sqrt(dx * dx + dz * dz);
      if (d < best_d) {
        best_d = d;
        best = prop;
      }
    }
    if (best == 0) {
      REXKRNL_INFO("GECOOP test: no pickup in range");
    } else {
      const ShareInfo info = DescribeProp(base, best);
      uint32_t op;
      {
        GuestFrame frame(ctx);
        ctx.r3.u64 = best;
        ctx.r4.u64 = 1;
        RunAs<__imp__sub_820E1868>(ctx, base, me);  // as below, but by hand
        op = ctx.r3.u32;
      }
      if (op != 0) {
        {
          GuestFrame frame(ctx);
          ctx.r3.u64 = best;
          ctx.r4.u64 = op;
          sub_820CF358(ctx, base);  // what the prop tick does with the pickup's answer
        }
        ShareInfo sent = info;
        sent.holds = Carries(base, Player(base, me), 2, best);
        if (g_rules.shared_pickups) NetShare(base, kSharePickup, sent);
        else if (sent.holds) NetShare(base, kShareHeld, sent);
      }
      REXKRNL_INFO("GECOOP test: player {} picks up {:08X} ({:.0f} away, object type {}, weapon {}): {}", me, best,
                   best_d, info.objtype, info.weapon, op != 0 ? "taken" : "refused");
    }
  }
  for (int which = 0; which < 2; ++which) {
    const int type = which == 0 ? REXCVAR_GET(ge_coop_test_activate_type) : REXCVAR_GET(ge_coop_test_gadget_type);
    if (type < 0) continue;
    if (which == 0) REXCVAR_SET(ge_coop_test_activate_type, -1);
    else REXCVAR_SET(ge_coop_test_gadget_type, -1);
    const uint32_t bond = LD32(base, Player(base, me) + kBondProp);
    uint32_t prop = LD32(base, kPropList), best = 0;
    float best_d = 1e9f;
    for (int n = 0; bond != 0 && prop != 0 && n < 4000; ++n, prop = LD32(base, prop + 40)) {
      if (base[prop] != 1) continue;
      const uint32_t obj = LD32(base, prop + 8);
      if (obj == 0 || base[obj + 3] != type) continue;
      const float dx = LDF(base, prop + 12) - LDF(base, bond + 12), dz = LDF(base, prop + 20) - LDF(base, bond + 20);
      const float d = std::sqrt(dx * dx + dz * dz);
      if (d < best_d) {
        best_d = d;
        best = prop;
      }
    }
    if (best == 0) {
      REXKRNL_INFO("GECOOP test: no object of type {}", type);
      continue;
    }
    const uint32_t obj = LD32(base, best + 8);
    if (which == 0) {
      GuestFrame frame(ctx);
      g_player_interact = true;
      ctx.r3.u64 = best;
      RunAs<sub_820E3DF0>(ctx, base, me);  // the override below shares it
      g_player_interact = false;
    } else {
      base[obj + 2] |= 0x40;
      NetShare(base, kShareGadget, DescribeProp(base, best));
    }
    REXKRNL_INFO("GECOOP test: player {} {} object {:08X} (type {}, {:.0f} away): state {:02X}, runtime flags {:08X}",
                 me, which == 0 ? "uses" : "uses a gadget on", best, type, best_d, base[obj + 2], LD32(base, obj + 100));
  }
}

}  // namespace ge::coop

// ---------------------------------------------------------------- hooks ---

// bondinvAddInvItem (r3 the item).
extern "C" REX_FUNC(sub_820C0E00) {
  const uint32_t item = ctx.r3.u32, lr = uint32_t(ctx.lr);
  __imp__sub_820C0E00(ctx, base);
  if (LogInv())
    REXKRNL_INFO("GECOOP inv item {} added: player {} lr {:08X} frame {} now{}", item, LD32(base, kCurrentPlayerIndex),
                 lr, LD32(base, kLevelFrame), InventoryText(base, LD32(base, kCurrentPlayer)));
}

// A match's spawn faces a random way (mp_respawn_handler); a solo start faces
// the way its start point does (the setup sub_820BFF40: yaw = c - atan2 of the
// pad's look). The intro's swirl is drawn round Bond's start and facing, so
// with a random facing it went round the far side of Dam's cliffs, and co-op
// Bonds started facing away from where the level begins. Face the start point
// the Bond was put on (the spawn list's pad at its position), as solo does.
static void FaceStartPad(PPCContext& ctx, uint8_t* base, uint32_t player) {
  constexpr uint32_t kSpawnList = 0x82F1F150u, kSpawnCount = 0x82F1F89Cu;
  constexpr uint32_t kYawBase = 0x820019BCu, kRadToDeg = 0x820037E4u;  // the setup's constants
  const float x = LDF(base, player + 1328u), z = LDF(base, player + 1336u);
  const uint32_t count = std::min<uint32_t>(LD32(base, kSpawnCount), 64u);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t pad = LD32(base, kSpawnList + 4u * i);
    if (pad == 0 || std::fabs(LDF(base, pad) - x) > 1.f || std::fabs(LDF(base, pad + 8u) - z) > 1.f) continue;
    const float lx = LDF(base, pad + 24u), lz = LDF(base, pad + 32u);
    if (lx == 0.f && lz == 0.f) return;
    float yaw;
    {
      ge::coop::GuestFrame call(ctx);
      ctx.f1.f64 = lx;
      ctx.f2.f64 = lz;
      sub_8210AE20(ctx, base);  // as the setup turns a start's look into its yaw
      yaw = LDF(base, kYawBase) - float(ctx.f1.f64);
    }
    STF(base, player + 596u, yaw * LDF(base, kRadToDeg));
    STF(base, player + 1472u, -std::sin(yaw));
    STF(base, player + 1480u, std::cos(yaw));
    return;
  }
}

// The respawn makes the Bond's body first (sub_820BF4A8 -> sub_820B5A38), at his old place and facing his old way, and
// only then moves him to his start. The intro plays its walk on this PC's own body as it stands: on Train it was the
// wrong way round, and the walk took the three Bonds backwards into the wall behind them, where they were stuck for
// seconds (j, 2026-12-31). Put the body where the Bond is, facing his way, as sub_820B5A38 does.
static void TurnBodyToStart(PPCContext& ctx, uint8_t* base, uint32_t player) {
  const uint32_t prop = LD32(base, player + 428u), model = LD32(base, player + 476u);
  if (prop == 0 || model == 0 || LD32(base, prop + 8u) == 0) return;
  float turn = std::fmod(360.f - LDF(base, player + 596u), 360.f);
  if (turn < 0.f) turn += 360.f;
  ge::coop::GuestFrame frame(ctx);
  ctx.r3.u64 = model;
  ctx.r4.u64 = prop + 12u;
  sub_82119118(ctx, base);  // the model's place
  ctx.r3.u64 = model;
  ctx.f1.f64 = turn * 0.0174532925f;
  sub_82119178(ctx, base);  // its facing
}

// bondinvReinitInv: empties the current player's inventory. It drops the level's list of names
// (+4764) too: records that say what an object of this level is called and
// which item it is in the hand. The level's load puts them there; solo never
// empties the inventory after that, a match does at every spawn, so in co-op
// Aztec's tape could not be taken in hand, nor used (2026-12-23). The load
// gives the list to one player; every Bond has it.
extern "C" REX_FUNC(sub_820C08D8) {
  constexpr uint32_t kNames = 4764;
  if (LogInv())
    REXKRNL_INFO("GECOOP inv emptied: player {} lr {:08X} frame {} had{}", LD32(base, kCurrentPlayerIndex),
                 uint32_t(ctx.lr), LD32(base, kLevelFrame), InventoryText(base, LD32(base, kCurrentPlayer)));
  uint32_t names = 0;
  if (ge::coop::g_net) {
    names = LD32(base, LD32(base, kCurrentPlayer) + kNames);
    for (int i = 0; i < 4 && names == 0; ++i)
      if (const uint32_t p = Player(base, i)) names = LD32(base, p + kNames);
  }
  __imp__sub_820C08D8(ctx, base);
  if (names != 0) ST32(base, LD32(base, kCurrentPlayer) + kNames, names);
}

// The match's spawn and respawn of the current player (N64 mp_respawn_handler).
extern "C" REX_FUNC(sub_820BF568) {
  if (!ge::coop::g_net) {
    __imp__sub_820BF568(ctx, base);
    return;
  }
  const int cur = int(LD32(base, kCurrentPlayerIndex));
  const uint32_t player = LD32(base, kCurrentPlayer);
  const bool respawn = player != 0 && LD32(base, player + kDead) != 0;
  // What it carried that it keeps.
  std::vector<uint32_t> keep_props, keep_items;
  uint32_t keep_ammo[std::size(kKeptAmmo)] = {};
  if (respawn) {
    for (const auto& [t, v] : Inventory(base, player)) {
      if (t == 2 && v != 0) keep_props.push_back(v);
      if (t == 1 && ((v >= kFirstMissionItem && v <= kLastMissionItem) ||
                     (v >= kFirstExplosive && v <= kLastExplosive) || v == kGoldenGun))
        keep_items.push_back(v);
    }
    // The explosives left, the one in the hand too (it is off the count).
    // Control's only mines went with the Bond that carried them, and its
    // mainframes could not be destroyed any more (2026-12-23).
    for (size_t k = 0; k < std::size(kKeptAmmo); ++k) keep_ammo[k] = LD32(base, player + kAmmoHeld + 4 * kKeptAmmo[k]);
    for (uint32_t hand = 0; hand < 2; ++hand) {
      const uint32_t item = LD32(base, player + kHandItem + kHandSize * hand);
      const int32_t loaded = int32_t(LD32(base, player + kHandMagazine + kHandSize * hand));
      constexpr int kOf[] = {0, 3, 2, 1};  // items 26-29: grenade, timed, proximity, remote
      if (item >= kFirstExplosive && item < kLastExplosive && loaded > 0) keep_ammo[kOf[item - kFirstExplosive]] += loaded;
      if (item == kGoldenGun && loaded > 0) keep_ammo[kGoldenAmmo] += loaded;
    }
  }
  __imp__sub_820BF568(ctx, base);
  if (player == 0) return;
  FaceStartPad(ctx, base, player);
  TurnBodyToStart(ctx, base, player);
  GiveStartKit(ctx, base, player);
  std::string kept;
  {
    ge::coop::GuestFrame frame(ctx);
    for (const uint32_t prop : keep_props) {
      if (Carries(base, player, 2, prop)) continue;
      ctx.r3.u64 = prop;
      sub_820C10B0(ctx, base);  // bondinvAddPropToInv
      kept += fmt::format(" p{:08X}", prop);
    }
    for (const uint32_t item : keep_items) {
      if (Carries(base, player, 1, item)) continue;
      ctx.r3.u64 = item;
      sub_820C0E00(ctx, base);
      kept += fmt::format(" w{}", item);
    }
  }
  for (size_t k = 0; k < std::size(kKeptAmmo); ++k)
    if (keep_ammo[k] != 0 && keep_ammo[k] < 1000) {
      const uint32_t at = player + kAmmoHeld + 4 * kKeptAmmo[k];
      if (LD32(base, at) >= keep_ammo[k]) continue;
      ST32(base, at, keep_ammo[k]);
      kept += fmt::format(" ammo{}x{}", kKeptAmmo[k], keep_ammo[k]);
    }
  const bool local = IsLocal(base, player);
  // Every PC counts every Bond's (the other PCs' Bonds respawn here too): the
  // host ends the mission by them.
  if (respawn && cur >= 0 && cur < 4) {
    ++g_respawns_used[cur];
    g_respawned[cur] = true;
    g_respawn_clock[cur] = LD32(base, kLevelClock);
  }
  REXKRNL_INFO("GECOOP {} player {} ({}): carries{}{}{}", respawn ? "respawn" : "spawn", cur,
               local ? "here" : "remote", InventoryText(base, player), kept.empty() ? "" : "; kept:", kept);
  if (respawn && local && g_rules.respawns >= 0) {
    const int left = std::max(0, g_rules.respawns - g_respawns_used[cur]);
    ShowLine(ctx, base,
             left == 0 ? std::string("Last life: no respawns left")
                       : fmt::format("{} respawn{} left", left, left == 1 ? "" : "s"));
  }
}

// A button just pressed (r3 controller, r4 mask). The death handler's START
// check: no respawn once a Bond has used its respawns.
extern "C" REX_FUNC(sub_820A0548) {
  const uint32_t lr = uint32_t(ctx.lr);
  if (ge::coop::g_net && (lr == kRespawnStart || lr == kRespawnStartSolo) && LD32(base, kCameraMode) == kClosingScene) {
    ctx.r3.u64 = 0;  // nor in the closing scene
    return;
  }
  if (ge::coop::g_net && (lr == kRespawnStart || lr == kRespawnStartSolo)) {
    const int cur = int(LD32(base, kCurrentPlayerIndex));
    if (cur >= 0 && cur < 4 && IsLocal(base, Player(base, cur)) && ge::coop::OutOfRespawns(cur)) {
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_820A0548(ctx, base);
}

// bondinvHasInvItem (r3 the item). A co-op death drops the Bond's weapons
// (drop_inventory) but not the mission items it keeps.
extern "C" REX_FUNC(sub_820C0C08) {
  if (ge::coop::g_net && ctx.lr == kDropHasItem && ctx.r3.u32 >= kFirstMissionItem && ctx.r3.u32 <= kLastMissionItem) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_820C0C08(ctx, base);
}

// The gun put down (sub_820C9F20, r3 the hand; the gun tick at 0x820AC020):
// the weapon object the Bond's body holds is only marked to go (object
// runtime bit 4); chrTick (sub_8211E840) frees it (sub_820E0358(obj, 1)) the
// next time it ticks the body. This PC's own Bond's body is not ticked while
// it plays in first person, so it kept the old gun (a Bond on fists still held
// its gun when seen from outside, and a gun drawn again was not given back, the
// old one being freed later). Free it now, as chrTick would.
extern "C" REX_FUNC(sub_820C9F20) {
  const uint32_t hand = ctx.r3.u32;
  __imp__sub_820C9F20(ctx, base);
  if (!ge::coop::g_net || hand > 1 || !ge::coop::CurrentPlayerLocal(base)) return;
  const uint32_t player = LD32(base, kCurrentPlayer);
  const uint32_t prop = player ? LD32(base, player + 428) : 0;
  const uint32_t chr = prop ? LD32(base, prop + 8) : 0;
  const uint32_t held = chr ? LD32(base, chr + 352 + 4 * hand) : 0;
  const uint32_t obj = held ? LD32(base, held + 8) : 0;
  if (!obj || !(LD32(base, obj + 100) & 4u)) return;
  ge::coop::GuestFrame frame(ctx);
  ctx.r3.u64 = obj;
  ctx.r4.u64 = 1;
  sub_820E0358(ctx, base);
}

// bondinvHasDoubleInvItems (r3 the right hand's weapon, r4 the left's). The gun tick (sub_820AAE00) asks it as a
// gun comes up, and empties the left hand when the Bond has no such pair. Which guns he holds comes from his own PC;
// his inventory here does not know of his pairs, so a teammate with two guns was seen with one (j, 2026-12-31).
extern "C" REX_FUNC(sub_820C0D48) {
  const uint32_t lr = uint32_t(ctx.lr);
  if (ge::coop::g_net && (lr == 0x820AC17Cu || lr == 0x820AC1B0u) && !ge::coop::CurrentPlayerLocal(base)) {
    ctx.r3.u64 = 1;
    return;
  }
  __imp__sub_820C0D48(ctx, base);
}

// Whether a new guard's place (r3 the point, r4 its floor tile) is out of sight: 1 = nobody sees it. The game looks
// at the rooms and the picture of the PC it runs on, the host's, so guards came up in front of the other players
// (j, 2026-12-31). A teammate sees it when it is before him and no wall or door is between.
extern "C" REX_FUNC(sub_82127050) {
  const uint32_t at = ctx.r3.u32;
  __imp__sub_82127050(ctx, base);
  if (!ge::coop::NetIsHost() || ctx.r3.u32 == 0) return;
  constexpr uint32_t kEye = 1500, kLook = 1512, kEyeTile = 1536;
  const float x = LDF(base, at), y = LDF(base, at + 4), z = LDF(base, at + 8);
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = Player(base, i);
    if (!Alive(base, p) || IsLocal(base, p) || !ge::coop::NetPlayerPresent(base, i)) continue;
    const float ex = LDF(base, p + kEye), ey = LDF(base, p + kEye + 4), ez = LDF(base, p + kEye + 8);
    const float dx = x - ex, dz = z - ez, away = std::hypot(dx, dz);
    const float lx = LDF(base, p + kLook), lz = LDF(base, p + kLook + 8), level = std::hypot(lx, lz);
    const uint32_t tile = LD32(base, p + kEyeTile);
    if (tile == 0 || !(away < 6000.f)) continue;
    // 60 degrees to each side (a wide screen's picture and a little more); close by, any way.
    if (away > 150.f && level > 0.05f && dx * lx + dz * lz < 0.5f * away * level) continue;
    bool clear;
    {
      ge::coop::GuestFrame frame(ctx);
      ST32(base, frame.args, tile);
      ctx.r3.u64 = frame.args;
      ctx.f1.f64 = ex;
      ctx.f2.f64 = ez;
      ctx.f3.f64 = x;
      ctx.f4.f64 = z;
      ctx.f5.f64 = ctx.f6.f64 = ey;
      ctx.f7.f64 = ctx.f8.f64 = y + 100.f;
      ctx.r8.u64 = 2;  // walls and doors
      sub_82112020(ctx, base);
      clear = ctx.r3.u32 != 0;
    }
    if (!clear) continue;
    static int said = 0;
    if (said++ < ge::coop::LogLimit(20))
      REXKRNL_INFO("GECOOP a new guard's place ({:.0f} {:.0f} {:.0f}) is in player {}'s sight, {:.0f} away: not there",
                   x, y, z, i, away);
    ctx.r3.u64 = 0;
    return;
  }
}

// propPickupByPlayer (r3 prop, r4 show the message). Online only the PC whose
// Bond it is takes a pickup; the others hear of it.
extern "C" REX_FUNC(sub_820E1868) {
  const uint32_t lr = uint32_t(ctx.lr);
  // A guard's script gives the Bond an object (command 0x63: Mishkin's safe key
  // in Archives, Dr. Doak's decoder in Facility; r22 the guard). It runs on the
  // host only, for the Bond the guard deals with: another PC's Bond never had
  // it, and nobody could open the safe (2026-12-23). A Bond who is down gets
  // nothing in the game: the next one who is up does.
  if (ge::coop::NetIsHost() && lr == kScriptPickup && ctx.r22.u32 != 0) {
    const uint32_t prop = ctx.r3.u32;
    int to = int(LD32(base, kCurrentPlayerIndex));
    const auto up = [&](int i) { const uint32_t p = Player(base, i); return p != 0 && LD32(base, p + kDead) == 0; };
    for (int i = 0; i < 4 && !up(to); ++i)
      if (up(i)) to = i;
    ge::coop::NetHostGiveObject(base, prop, to);
    ge::coop::ObjectGiven(ctx, base, prop, to);
    ctx.r3.u64 = 0;  // nothing left to do for the command
    return;
  }
  const bool by_bond = lr == kWalkOverPickup || (lr == kInteractPickup && g_player_interact);
  if (!ge::coop::g_net || !by_bond) {
    __imp__sub_820E1868(ctx, base);
    return;
  }
  if (!ge::coop::CurrentPlayerLocal(base)) {
    static int logged = 0;
    if (logged++ < ge::coop::LogLimit(10))
      REXKRNL_INFO("GECOOP pickup: player {} (another PC's Bond) at {:08X} here: left to its own PC",
                   LD32(base, kCurrentPlayerIndex), ctx.r3.u32);
    ctx.r3.u64 = 0;
    return;
  }
  PickupShared(ctx, base, DescribeProp(base, ctx.r3.u32), lr == kWalkOverPickup);
}

// The match's message that a pickup walked over is gone (r3 its match id). In
// Separate each PC keeps its own.
extern "C" REX_FUNC(sub_8216BCE8) {
  if (ge::coop::g_net && !g_rules.shared_pickups && (ctx.lr == 0x820E2378u || ctx.lr == 0x820E2398u)) return;
  __imp__sub_8216BCE8(ctx, base);
}

// propobjInteract (r3 prop): a Bond's own use of an object goes to the other PCs.
extern "C" REX_FUNC(sub_820E3DF0) {
  const uint32_t prop = ctx.r3.u32;
  const bool by_bond = ge::coop::g_net && !g_applying && (ctx.lr == kPlayerInteract || g_player_interact) &&
                       ge::coop::CurrentPlayerLocal(base);
  if (!by_bond) {
    __imp__sub_820E3DF0(ctx, base);
    return;
  }
  const ge::coop::ShareInfo info = DescribeProp(base, prop);
  const bool was = g_player_interact;
  g_player_interact = true;
  __imp__sub_820E3DF0(ctx, base);
  g_player_interact = was;
  ge::coop::NetShare(base, ge::coop::kShareActivate, info);
  REXKRNL_INFO("GECOOP switch: player {} used {:08X} (object type {})", LD32(base, kCurrentPlayerIndex), prop,
               info.objtype);
}

// The object in front of this PC's Bond. The game looks for it in the list of
// what is on the screen, which every player's own pass makes anew
// (sub_820CF1D8). A gadget is used at the start of a player's turn, from the
// list its last pass left; in a match the last pass was another Bond's, with no
// view here, and gadgets found nothing to work on: Aztec's floppy and tape
// (2026-12-23). So it is looked for right after this PC's Bond's own pass.
namespace { uint32_t g_in_front = 0; }
extern "C" REX_FUNC(sub_820CF1D8) {
  __imp__sub_820CF1D8(ctx, base);
  if (!ge::coop::g_net || !ge::coop::CurrentPlayerLocal(base)) return;
  constexpr uint32_t kFound = 0x82F30388u;
  const uint32_t was = LD32(base, kFound);
  ge::coop::GuestFrame frame(ctx);
  __imp__sub_820CDE10(ctx, base);
  g_in_front = ctx.r3.u32;
  ST32(base, kFound, was);
}

// propFindForInteract: at a gadget's use, the object the gadget is used on (the
// caller then sets its state bit 0x40).
extern "C" REX_FUNC(sub_820CDE10) {
  const bool gadget = ge::coop::g_net && ctx.lr == kGadgetFind;
  if (!gadget || !ge::coop::CurrentPlayerLocal(base)) {
    __imp__sub_820CDE10(ctx, base);
    return;
  }
  uint32_t prop = LD32(base, kPropList);
  for (int n = 0; prop != 0 && prop != g_in_front && n < 4000; ++n) prop = LD32(base, prop + 40);
  if (prop != g_in_front || (prop != 0 && LD32(base, prop + 8) == 0)) prop = 0;  // gone since
  ctx.r3.u64 = prop;
  if (prop == 0) return;
  ge::coop::NetShare(base, ge::coop::kShareGadget, DescribeProp(base, prop));
  REXKRNL_INFO("GECOOP gadget: player {} used a gadget on {:08X}", LD32(base, kCurrentPlayerIndex), prop);
}

// ---- the level scripts' checks of Bond, with every living Bond counting ----

namespace {
// Each different answer once per stage (a check runs every frame).
void LogScript(const std::string& what, int player, int cur) {
  if (g_script_logged.size() >= 200 || !g_script_logged.insert(fmt::format("{}/{}/{}", what, player, cur)).second) return;
  REXKRNL_INFO("GECOOP script: {} by player {} (the script's Bond, player {}, is not)", what, player, cur);
}
}  // namespace

// chrGetDistanceFromBondToPad (r3 chr, r4 pad) -> f1: the nearest living Bond's.
// But Statue brings Mishkin and his men to the car park (pad 9) once Bond, at
// the flight recorder, is over 5000 from it, and one teammate who waited at the
// start, 1900 from it, kept them away: no talk and no arrest scene
// (2026-12-23). The farthest living Bond counts there.
extern "C" REX_FUNC(sub_82126600) {
  const uint32_t lr = uint32_t(ctx.lr);
  if (!ge::coop::g_net || (lr != kAiPadDistance1 && lr != kAiPadDistance2)) {
    __imp__sub_82126600(ctx, base);
    return;
  }
  const uint32_t r3 = ctx.r3.u32, r4 = ctx.r4.u32;
  const int cur = int(LD32(base, kCurrentPlayerIndex));
  __imp__sub_82126600(ctx, base);
  double best = ctx.f1.f64;
  int who = cur;
  const bool farthest = r4 == 9 && LD32(base, 0x82423E00u) == 22;
  if (!Alive(base, Player(base, cur))) best = farthest ? -1.0 : 1e30;
  for (int i = 0; i < 4; ++i) {
    if (i == cur || !Alive(base, Player(base, i))) continue;
    double d;
    {
      ge::coop::GuestFrame frame(ctx);
      ctx.r3.u64 = r3;
      ctx.r4.u64 = r4;
      RunAs<__imp__sub_82126600>(ctx, base, i);
      d = ctx.f1.f64;
    }
    if (farthest ? d > best : d < best) {
      best = d;
      who = i;
    }
  }
  if (best >= 1e30 || best < 0.0) return;  // no living Bond: the game's own answer
  if (who != cur) LogScript(fmt::format("{} pad {}", farthest ? "far from" : "near", r4), who, cur);
  ctx.f1.f64 = best;
}

// Egyptian's floor puzzle (level script 0x1001): the last tile (pad 166) opens
// the Golden Gun's case, and a Bond in the room before it (pad 69) shuts it and
// starts the puzzle again. Solo's Bond has left by then; a teammate waiting in
// that room shut it at once, over and over, and the gun could not be taken
// (2026-12-23). While the case is open, or opening, that room counts only once
// no living Bond is with the puzzle or the gun.
namespace {
constexpr uint32_t kFacility = 34;
constexpr uint32_t kFacilityDoorPad = 99;  // by the bottling room's decoder door
constexpr uint32_t kEgyptian = 32, kPuzzleDoorPad = 69, kPuzzlePad = 151, kPuzzleLastPad = 166;
constexpr uint32_t kGunCaseTag = 1, kGoldenGunTag = 4;

bool GoldenGunStillWanted(PPCContext& ctx, uint8_t* base) {
  uint32_t obj[2];
  for (int k = 0; k < 2; ++k) {
    ge::coop::GuestFrame frame(ctx);
    ctx.r3.u64 = k == 0 ? kGunCaseTag : kGoldenGunTag;
    sub_820CBF58(ctx, base);  // the object with this tag
    obj[k] = ctx.r3.u32;
  }
  if (obj[0] == 0 || obj[1] == 0 || base[obj[0] + 3] != 1) return false;
  if (!(LDF(base, obj[0] + 180) > 0.0f) && int8_t(base[obj[0] + 188]) != 1) return false;  // shut, not opening
  std::set<uint8_t> rooms;
  for (const uint32_t pad : {kPuzzlePad, kPuzzleLastPad})
    if (const uint32_t tile = LD32(base, LD32(base, 0x82F303B8u) + 44u * pad + 40)) rooms.insert(base[tile + 3]);
  const uint32_t gun = LD32(base, obj[1] + 16);
  if (gun == 0) return false;  // taken
  if (const uint32_t tile = LD32(base, gun + 24)) rooms.insert(base[tile + 3]);
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = Player(base, i);
    if (!Alive(base, p)) continue;
    const uint32_t tile = LD32(base, LD32(base, p + kBondProp) + 24);
    if (tile != 0 && rooms.count(base[tile + 3])) return true;
  }
  return false;
}
}  // namespace

// IFBondInRoomWithPad (r3 chr, r4 pad) -> r3.
extern "C" REX_FUNC(sub_821275D0) {
  if (!ge::coop::g_net || ctx.lr != kAiInRoomWithPad) {
    __imp__sub_821275D0(ctx, base);
    return;
  }
  if (ctx.r4.u32 == kPuzzleDoorPad && LD32(base, 0x82423E00u) == kEgyptian && GoldenGunStillWanted(ctx, base)) {
    ctx.r3.u64 = 0;
    return;
  }
  const uint32_t r3 = ctx.r3.u32, r4 = ctx.r4.u32;
  const int cur = int(LD32(base, kCurrentPlayerIndex));
  __imp__sub_821275D0(ctx, base);
  if (ge::coop::JustCameBack(base, cur, r4)) ctx.r3.u64 = 0;
  if (ctx.r3.u32 != 0 && Alive(base, Player(base, cur))) return;
  // Facility: Trevelyan asks at every step of his talk whether the Bond he
  // talks to has walked off to the decoder door, and starts over if so. A
  // teammate waiting there kept him at his first line for ever.
  if (r4 == kFacilityDoorPad && LD32(base, 0x82423E00u) == kFacility) return;
  for (int i = 0; i < 4; ++i) {
    if (i == cur || !Alive(base, Player(base, i)) || ge::coop::JustCameBack(base, i, r4)) continue;
    bool in;
    {
      ge::coop::GuestFrame frame(ctx);
      ctx.r3.u64 = r3;
      ctx.r4.u64 = r4;
      RunAs<__imp__sub_821275D0>(ctx, base, i);
      in = ctx.r3.u32 != 0;
    }
    if (in) {
      LogScript(fmt::format("in the room with pad {}", r4), i, cur);
      ctx.r3.u64 = 1;
      return;
    }
  }
}

// The current player's item in a hand (r3 0 right, 1 left). IFBondHasItemEquipped
// (r31 at the command, its item at +1): any living Bond's.
extern "C" REX_FUNC(sub_820A0D30) {
  const uint32_t lr = uint32_t(ctx.lr);
  if (!ge::coop::g_net || (lr != kAiHandItem1 && lr != kAiHandItem2)) {
    __imp__sub_820A0D30(ctx, base);
    return;
  }
  const uint32_t hand = ctx.r3.u32;
  const uint32_t want = base[ctx.r31.u32 + 1];
  const int cur = int(LD32(base, kCurrentPlayerIndex));
  __imp__sub_820A0D30(ctx, base);
  if (ctx.r3.u32 == want) return;
  const uint32_t mine = ctx.r3.u32;
  for (int i = 0; i < 4; ++i) {
    if (i == cur || !Alive(base, Player(base, i))) continue;
    uint32_t item;
    {
      ge::coop::GuestFrame frame(ctx);
      ctx.r3.u64 = hand;
      RunAs<__imp__sub_820A0D30>(ctx, base, i);
      item = ctx.r3.u32;
    }
    if (item == want) {
      LogScript(fmt::format("item {} in hand", want), i, cur);
      ctx.r3.u64 = want;
      return;
    }
  }
  ctx.r3.u64 = mine;
}

// Civilians killed (the current player's data, +108). The scripts that fail an
// objective when too many are (Caverns, Facility) saw this PC's own kills only,
// so a guest could shoot them all; the host has every Bond's count and its
// flags are the ones that count (2026-12-23).
extern "C" REX_FUNC(sub_820A66A0) {
  if (!ge::coop::g_net) {
    __imp__sub_820A66A0(ctx, base);
    return;
  }
  uint32_t all = 0;
  for (uint32_t i = 0; i < 4; ++i)
    if (Player(base, int(i)) != 0) all += LD32(base, ge::mp::kPlayerStats + 112 * i + 108);
  // Not the ones killed while a scene plays: Silo's closing scene blows up the
  // last tank with the plastique on it, and the two scientists beside it failed
  // a mission that was already won (2026-12-24).
  static uint32_t counted = 0;
  if (LD32(base, kCameraMode) != 7 || all < counted) counted = all;
  ctx.r3.u64 = counted;
}

// Cradle: a Bond who falls off. The level script (0x1005) takes the controls
// away below -2550 and below -4070 has Bond killed and leaves the level, on
// every PC: one Bond's fall failed the mission for all of them (2026-12-23).
// While another Bond is up there, or one can come back, the script doesn't see
// the fall; that Bond dies of it on his own PC (CradleFall) and respawns.
namespace {
constexpr uint32_t kCradle = 41;
constexpr float kCradleFalling = -2550.0f;

bool CradleGoesOn(uint8_t* base) {
  if (LD32(base, 0x82423E00u) != kCradle) return false;
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = Player(base, i);
    if (p == 0 || !ge::coop::NetPlayerPresent(base, i)) continue;
    if (!ge::coop::OutOfRespawns(i)) return true;
    if (Alive(base, p) && LDF(base, LD32(base, p + kBondProp) + 16) >= kCradleFalling) return true;
  }
  return false;
}
}  // namespace

// Drone guns (object type 13). A gun turns to and fires at the game's current
// player, on each PC its own Bond: a gun with two Bonds near it shot at both at
// once, and looked still on the PC of the one it was not shooting at. Online
// co-op: the host chooses, 10 times a second, one Bond for each gun, and every
// PC turns it to him; that Bond's own PC does the damage. The gun stays with
// him until he is down, has been out of its sight for 2 s (as long as the game's
// gun keeps firing where it last saw Bond), or another Bond has come much
// nearer. A gun that can aim at nobody is given the nearest Bond. Without a
// choice (nothing heard) a gun does as the game has it.
namespace {
constexpr uint32_t kGunAim = 0x820E5710, kGunFire = 0x820E798C, kGunDamage = 0x820E7C0C;
constexpr uint8_t kDroneGun = 13;
constexpr uint32_t kGunForgets = 120, kGunSettles = 180;  // frames
struct GunChoice {
  int player = -1;
  uint32_t seen = 0, since = 0;  // the frame it last could aim at him, and the one it chose him in
};
std::map<uint32_t, GunChoice> g_gun_choices;  // host, by the gun's prop
std::vector<ge::coop::GunAim> g_gun_aims;
int g_gun_target = -1;  // during a gun's tick: the Bond it aims at

// The gun's own checks (0x820E5830 to 0x820E5A08): in its range (obj+168,
// unless it was set off already), within its turn (obj+132 where it stands,
// +136 and +140 how far to each side), and a clear line to the Bond's floor
// tile (flags 27, the Bond himself not in the way).
bool GunCanAim(PPCContext& ctx, uint8_t* base, uint32_t gun, uint32_t bond) {
  const uint32_t obj = LD32(base, gun + 8), flags = LD32(base, obj + 8);
  const float x = LDF(base, bond + 12) - LDF(base, obj + 88), z = LDF(base, bond + 20) - LDF(base, obj + 96);
  const float y = (flags & 0x08000000u) ? LDF(base, bond + 16) - LDF(base, obj + 92) - 20.0f : 0.0f;
  if ((!(flags & 0x60000000u) || (flags & 0x80000000u)) && std::sqrt(x * x + y * y + z * z) > LDF(base, obj + 168))
    return false;
  constexpr float kTurn = 6.2831853f;
  float off = std::atan2(x, z) - LDF(base, obj + 132);
  while (off < -kTurn / 2) off += kTurn;
  while (off >= kTurn / 2) off -= kTurn;
  if (off > LDF(base, obj + 136) || off < LDF(base, obj + 140)) return false;
  ge::coop::GuestFrame frame(ctx);
  ctx.r3.u64 = bond;
  ctx.r4.u64 = 0;
  sub_820B3E10(ctx, base);
  ST32(base, frame.args, LD32(base, gun + 24));
  ctx.r3.u64 = frame.args;
  ctx.f1.f64 = LDF(base, gun + 12);
  ctx.f2.f64 = LDF(base, gun + 20);
  ctx.f3.f64 = LDF(base, bond + 12);
  ctx.f4.f64 = LDF(base, bond + 20);
  ctx.f5.f64 = ctx.f6.f64 = LDF(base, gun + 16);
  ctx.f7.f64 = ctx.f8.f64 = LDF(base, bond + 16);
  ctx.r8.u64 = 27;
  sub_82112020(ctx, base);
  const bool clear = ctx.r3.s32 != 0 && LD32(base, frame.args) == LD32(base, bond + 24);
  ctx.r3.u64 = bond;
  ctx.r4.u64 = 1;
  sub_820B3E10(ctx, base);
  return clear;
}
}  // namespace

namespace ge::coop {
const std::vector<GunAim>& DroneGunAims(PPCContext& ctx, uint8_t* base) {
  g_gun_aims.clear();
  const uint32_t now = LD32(base, 0x82F1E71Cu);
  uint32_t prop = LD32(base, kPropList);
  for (int n = 0; prop != 0 && n < 3000 && g_gun_aims.size() < 64; ++n, prop = LD32(base, prop + 40)) {
    if (base[prop] != 1 || LD32(base, prop + 24) == 0) continue;
    const uint32_t obj = LD32(base, prop + 8);
    if (obj == 0 || base[obj + 3] != kDroneGun || (base[obj + 2] & 0x80)) continue;  // not a gun, or broken
    GunChoice& c = g_gun_choices[prop];
    int nearest = -1, any = -1;  // of the Bonds it can aim at, and of all who are up
    float away[4] = {};
    bool can[4] = {};
    for (int i = 0; i < 4; ++i) {
      const uint32_t p = Player(base, i);
      const uint32_t bond = Alive(base, p) ? LD32(base, p + kBondProp) : 0;
      if (bond == 0 || LD32(base, bond + 24) == 0) continue;
      away[i] = std::hypot(LDF(base, bond + 12) - LDF(base, prop + 12), LDF(base, bond + 20) - LDF(base, prop + 20));
      if (any < 0 || away[i] < away[any]) any = i;
      can[i] = GunCanAim(ctx, base, prop, bond);
      if (can[i] && (nearest < 0 || away[i] < away[nearest])) nearest = i;
    }
    if (c.player >= 0 && can[c.player]) c.seen = now;
    const bool lost = c.player < 0 || !Alive(base, Player(base, c.player)) || now - c.seen > kGunForgets;
    const bool nearer = !lost && nearest >= 0 && now - c.since > kGunSettles && away[nearest] < 0.5f * away[c.player];
    if (nearest >= 0 && nearest != c.player && (lost || nearer)) {
      c = GunChoice{nearest, now, now};
      static int logged = 0;
      if (logged++ < ge::coop::LogLimit(60))
        REXKRNL_INFO("GECOOP drone gun {:08X} aims at player {} ({:.0f} away)", prop, nearest, away[nearest]);
    } else if (any >= 0 && (c.player < 0 || !Alive(base, Player(base, c.player)))) {
      // It can aim at nobody: the nearest Bond, so that no PC's gun turns to
      // its own Bond on its own account.
      c = GunChoice{any, 0, 0};
    }
    g_gun_aims.push_back({prop, c.player});
  }
  return g_gun_aims;
}

void DroneGunBegin(uint8_t* base, uint32_t prop) {
  if (NetIsClient()) NetGunAims(base, g_gun_aims);
  g_gun_target = -1;
  for (const GunAim& a : g_gun_aims)
    if (a.gun == prop && a.player >= 0 && Player(base, a.player) != 0 &&
        LD32(base, Player(base, a.player) + kBondProp) != 0)
      g_gun_target = a.player;
}
void DroneGunEnd() { g_gun_target = -1; }
void DroneGunsReset() {
  g_gun_aims.clear();
  g_gun_choices.clear();
}
}  // namespace ge::coop

// "Is Bond being hit?" (the current player's damage time, +508): asked before a
// drone gun's hit is counted. Not this PC's own Bond aimed at: no hit here.
extern "C" REX_FUNC(sub_820B3CA8) {
  if (g_gun_target >= 0 && uint32_t(ctx.lr) == kGunDamage) {
    const uint32_t aimed = Player(base, g_gun_target);
    if (aimed != LD32(base, kCurrentPlayer) || !IsLocal(base, aimed)) {
      ctx.r3.u64 = 1;
      return;
    }
  }
  __imp__sub_820B3CA8(ctx, base);
}

// getCurrentPlayerProp. IFBondYPosLessThan: the lowest living Bond. A drone
// gun's tick: the Bond it aims at (above).
extern "C" REX_FUNC(sub_820B3C98) {
  if (g_gun_target >= 0 && (uint32_t(ctx.lr) == kGunAim || uint32_t(ctx.lr) == kGunFire)) {
    ctx.r3.u64 = LD32(base, Player(base, g_gun_target) + kBondProp);
    return;
  }
  if (!ge::coop::g_net || ctx.lr != kAiBondProp) {
    __imp__sub_820B3C98(ctx, base);
    return;
  }
  if (CradleGoesOn(base)) {
    // The command reads the prop's height (+16) only: a pad's of the level.
    const uint32_t pads = LD32(base, 0x82F303B8u);
    for (uint32_t k = 0; k < 100; ++k)
      if (LDF(base, pads + 44 * k + 4) > -1000.0f) {
        ctx.r3.u64 = pads + 44 * k + 4 - 16;
        return;
      }
  }
  __imp__sub_820B3C98(ctx, base);
  const int cur = int(LD32(base, kCurrentPlayerIndex));
  uint32_t best = Alive(base, Player(base, cur)) ? ctx.r3.u32 : 0;
  int who = cur;
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = Player(base, i);
    if (i == cur || !Alive(base, p)) continue;
    const uint32_t prop = LD32(base, p + kBondProp);
    if (best == 0 || LDF(base, prop + 16) < LDF(base, best + 16)) {
      best = prop;
      who = i;
    }
  }
  if (best == 0) return;
  if (who != cur) LogScript("lowest Bond (height check)", who, cur);
  ctx.r3.u64 = best;
}
