// ge_coop.h - shared between the co-op files (ge_coop.cpp, ge_coop_net.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ge_init.h"  // PPCContext + generated function decls

namespace ge::coop {

// Calling game code from C++: use the guest thread's own context, not a copy.
// The port's mid-function hooks (getcb in ge_hooks.cpp) read their registers
// from the thread's context; with a copy they would read stale ones (a guard's
// hit on a client's Bond crashed in the pain-sound hook that way). Saves the
// context, leaves 0x200 bytes below the guest stack for arguments (args), and
// puts the whole context back when it goes out of scope.
struct GuestFrame {
  PPCContext& ctx;
  const PPCContext saved;
  uint32_t args;
  explicit GuestFrame(PPCContext& c) : ctx(c), saved(c), args((c.r1.u32 - 0x200u) & ~15u) {
    c.r1.u64 = args - 0x200u;  // the callees' frames go below the arguments
  }
  ~GuestFrame() { ctx = saved; }
  GuestFrame(const GuestFrame&) = delete;
  GuestFrame& operator=(const GuestFrame&) = delete;
};

// The co-op choice made on the host's System Link settings page (the lobby
// rows in ge_native_menu.cpp): on, which of the 20 solo missions (its stage
// number) and the difficulty (0 Agent, 1 Secret Agent, 2 00 Agent). The other
// PCs read it from the host's player in the match. Read at the stage start.
// Tests only (ge_coop_impair.cpp): a bad network made on this PC. False: drop
// the packet; else hold it delay_ms first. ImpairFrame starts outages and
// sends the System Link packets that are due.
bool ImpairPacket(double& delay_ms, size_t size);
bool ImpairOn();
void ImpairFrame(PPCContext& ctx, uint8_t* base);

struct LobbyChoice {
  bool on = false;
  int mission = 0;
  uint32_t stage = 0;
  int difficulty = 0;
  int respawns = -1;           // respawns per Bond: -1 unlimited
  bool shared_pickups = true;  // one copy of each pickup for every PC (false: each PC has its own)
  bool friendly_fire = false;  // the Bonds hurt each other (never with an older host: it doesn't send it)
};
LobbyChoice ReadLobbyChoice(PPCContext& ctx, uint8_t* base);

// This stage is an online co-op mission (a System Link match running a solo
// mission). Set by the stage start in ge_coop.cpp.
extern bool g_net;
// How often a kind of log line is written: n times, 50 times as often while bugs are recorded (ge_report.cpp).
int LogLimit(int n);

// Online co-op: this PC shows the host's guards instead of running its own.
bool NetIsClient();
// Client: the host removed the guard this prop shows; true once.
bool NetTakeRemoval(uint32_t prop);
bool NetIsHost();

// Called when a co-op stage has loaded, and once per level frame after every
// player's tick (sends and receives the guard updates, applies the clients'
// hits on the host). ctx is the level frame's guest context (for calling game
// functions).
void NetStageStart(uint8_t* base);
void NetMenuTick(bool starting);  // host, in the menus: the last mission's end again, for guests who missed it
void NetFrame(PPCContext& ctx, uint8_t* base);

// Client: put a guard where the host has it, just before its tick. False when
// the host has sent nothing for this prop yet.
bool NetApplyGuard(PPCContext& ctx, uint8_t* base, uint32_t prop);

// Client: this PC's Bond hit a guard (the arguments of the game's damage
// function sub_82128FA8: hit part, direction vector address or 0, weapon,
// shooter-is-a-player). Sent to the host, which applies it.
// Mines, bugs and the other things that stick where they are thrown. Each PC
// works out every throw itself, and only the thrower's is sure to be right (a
// hit on a prop is tested against its drawn model, which another PC may not
// have). The thrower's PC tells the others where its item stuck: NetItemTick
// after every tick of a weapon lying about; NetItemUnplaced: an item another
// PC threw, not heard of yet (the host's scripts leave it out until then).
bool StickyItem(int32_t item);
void RulesNoWayBack();  // the level blows up around the Bonds: nobody respawns any more
void NetItemTick(uint8_t* base, uint32_t prop);
bool NetItemUnplaced(uint8_t* base, uint32_t prop);
// What a client's screen shows, for the host's scripts: NetKeepRooms (client)
// takes the rooms its own Bond's pass sees, once a level frame.
void NetKeepRooms(uint8_t* base, uint32_t frame);
bool NetClientSeesGuard(uint32_t prop);
bool NetClientSeesRoom(uint32_t room);
// hitpart kBlastPart: run over or blown up (sub_82129610), vec where from, weapon the damage in thousandths.
constexpr int32_t kBlastPart = 1000;
// A hit on a Bond (friendly fire): prop the player hit, vec the damage and its direction (host floats).
constexpr int32_t kBondPart = 1001;
void NetClientHit(uint8_t* base, uint32_t prop, int32_t hitpart, uint32_t vec, int32_t weapon, int32_t isplayer);

// Host: a guard was removed (sub_8211DE90: dead body faded, or the level
// script removed it). Sent to the clients, which remove theirs.
void NetHostRemoved(uint8_t* base, uint32_t prop);
// Host: a guard's gunfire is about to run (sub_8212E1C8); records the hands it
// fires this frame and its target for the clients.
void NetHostGuardFire(uint8_t* base, uint32_t chr, int target);
// Client: the Bond (player index) a guard last shot at on the host, or -1.
int NetClientFireTarget(uint32_t prop);
// Host: a guard's hit on a Bond whose player is on another PC (sub_820BED38's
// arguments). Sent to that PC, which applies it to its own Bond. Returns false
// when the player is not a remote co-op player (apply it here as usual).
bool NetHostBondDamage(uint8_t* base, int player, double amount, double dir1, double dir2, int32_t credited,
                       int32_t kind);

// Objectives. The host works out every objective's status from what every
// Bond did (its own records, plus what the clients report: rooms entered,
// photographs, items put down in a room, the key analyzer, mission items a
// Bond carries); the clients show the host's statuses.
// Client: the host's status of objective index (0 incomplete, 1 complete,
// 2 failed), or -1 when none has come yet.
int NetObjectiveStatus(int index);
// Host, while the game works out an objective's status: a client's Bond
// carries this prop / has used the key analyzer.
bool NetRemoteHolds(uint32_t prop);
bool NetRemoteKeyAnalyzer();

// Objects. The game keeps up to 64 objects that can be damaged in step
// itself (its prop damage table, 0x83087900); levels have more (Dam 130).
// For the rest: a client's damage to one goes to the host too (it applies it
// as well), and the host sends which of them are destroyed. obj, the damage
// (f1), where it was hit (12 big-endian bytes, or null), weapon and player:
// sub_820E3598's arguments, after it ran here.
void NetObjectDamaged(uint8_t* base, uint32_t obj, double damage, const uint8_t* pos, int32_t weapon, int32_t player);
// A client: whether this damage to an object is applied (and sent) here: its own Bond's, one the host
// itself applies here, or an object the host has no number for.
bool NetOwnObjectDamage(uint8_t* base, uint32_t obj, int32_t player, bool guard_shot);
// This PC is breaking an object because another PC said so (its explosion comes as that PC's report).
bool NetApplyingObject();
// Another PC's thrown item went off there (its id): take it away here, also when it hangs on an object.
void NetThrownBlown(uint8_t* base, uint32_t id);
// The host: this blast (its explosion's prop) is one a guest reported, whose damage to this object the guest sends.
bool NetGuestsBlast(uint8_t* base, uint32_t explosion, uint32_t obj);

// Guards made during play (a clone, a reinforcement at a pad): the host
// numbers every chr it allocates after the stage start (chrAllocate,
// sub_82120E20), and the clients make their own copy of each from the host's
// updates. Called after every chr allocation in a co-op stage.
void NetChrAllocated(uint8_t* base, uint32_t prop);

// Host: something happened to a guard that the clients' copies must do too:
// a gun or hat given (by the guard's script, or a clone getting its
// original's), items dropped (death, surrender, a gun shot out of a hand, a
// hat knocked off). The clients replay the game's own call on their copy.
enum GuardEventKind : uint8_t {
  kEvGiveWeapon = 1,  // chrGiveWeapon sub_820E2FF8: a model, b item, c flags
  kEvGiveHat = 2,     // hatCreateForChr sub_820E3EA0: a model, b flags
  kEvDropItems = 3,   // chrDropItems sub_8211F190
  kEvSetDropped = 4,  // propobjSetDropped sub_820E0E18 on a held item: a slot (0 right, 1 left, 2 hat), b mode, c fuse
                      // (a hat shot off, mode 4: how it flies, PlanHat)
  kEvDropItem = 5,    // chrDropItem sub_82127680: a model, b weapon
  kEvText = 6,        // not a guard: a message from the level's script, a text id, b 1 top / 0 bottom
  kEvObjectToPad = 7,  // not a guard: a script put an object (prop) on a pad, a its number (10000 on: a bound pad)
  kEvGiveObject = 9,   // not a guard: a guard's script gives an object (prop) to a Bond, a the player
  kEvSceneCommand = 8,  // a guard's script's command for the picture in a closing scene: a, b its bytes, c their number
  kEvCry = 10,        // a guard that was hit cries out: a the client that hit it (it heard it already) or -1, b when
  kEvThud = 11,       // a dying guard's body hits the floor: a -1, b when
};
extern int g_hit_shooter;  // host: the client whose hit is being applied, else -1
void NetHostGuardEvent(uint8_t* base, uint32_t chr, GuardEventKind kind, int32_t a, int32_t b, int32_t c);
// A hat shot off: how it flies (HatThrow's bits, ge_coop.cpp), chosen by the host. The next drop of that hat uses it.
void PlanHat(uint32_t hat, uint32_t bits);
void HatsReset();

// Drone guns (object type 13): the host chooses the Bond each one aims at.
struct GunAim {
  uint32_t gun;    // its prop, one of the level's own objects: the same on every PC
  int32_t player;  // -1: nobody yet
};
void DroneGunBegin(uint8_t* base, uint32_t prop);  // around a gun's tick
void DroneGunEnd();
void DroneGunsReset();
const std::vector<GunAim>& DroneGunAims(PPCContext& ctx, uint8_t* base);  // host: chosen anew
void NetGunAims(uint8_t* base, std::vector<GunAim>& out);  // client: as last heard, empty if long ago

// A message the level's script prints (the AI's TextPrintBottom/Top: a text
// id). The host's scripts print it for the player they run as; every PC shows
// it for its own Bond. Host: send it to the clients. ShowScriptText shows it
// on this PC (ge_coop.cpp).
void NetHostText(uint8_t* base, uint32_t id, bool top, bool level);  // level: of the level's own script
void ShowScriptText(PPCContext& ctx, uint8_t* base, uint32_t id, bool top);
void HostLevelText(PPCContext& ctx, uint8_t* base, uint32_t id, bool top);  // client: the host's level script printed it

// Vehicles and aircraft (object types 39, 40) run a script of their own; online
// only the host runs it, and the clients show the host's. Client: put this
// object where the host has it, just before its tick. False when nothing has
// come for it.
bool NetApplyVehicle(PPCContext& ctx, uint8_t* base, uint32_t prop);

// The mission's end as the host decided it: 0 not over, 1 complete, 2 failed.
int NetMissionResult();
bool DebriefComing();  // the match is over and the solo report follows it
// A client: player `player`'s statistics as the host has them (112 bytes of
// player data), once the host has sent them at the mission's end; else null.
const uint8_t* NetHostStats(int player);
// The mission's intro (ge_coop.cpp): how far this PC's is (0 not started,
// 1 the fly-by, 2 its fade, 3 the swirl, 4 the swirl's end asked for with
// START, 5 over), sent to the others every 4 frames; the furthest another PC's
// is, and whether a player has skipped the swirl. Reset at a stage's start.
void NetIntroReset();
void NetIntroReport(uint8_t* base, int progress);
int NetIntroOthers(bool& skipped);
// Each Bond's bondview tick (sub_820BDC80): while this PC's intro runs, the
// other Bonds' ticks run in first person (the intro's globals are this PC's
// Bond's, put back after), and this PC's Bond presses START to keep up.
struct IntroTick {
  bool swapped = false;
  uint8_t globals[0x34] = {};
  uint32_t timer = 0, point = 0;
};
void IntroTickBegin(PPCContext& ctx, uint8_t* base, IntroTick& t);
void IntroTickEnd(uint8_t* base, const IntroTick& t);
bool IntroBlocksPause(uint8_t* base);  // this PC's Bond is in the intro: no pause menu
// Each other Bond's bondview tick runs with its own copy of the tank and move
// state (Streets' tank: 0x82F1F8A0, 0x82F1F8D4..), this PC's Bond's put back after.
struct TankTick {
  bool swapped = false;
  int player = -1;
  uint8_t globals[0x44] = {};
  uint32_t a0 = 0;
};
void TankTickBegin(uint8_t* base, TankTick& t);
void TankTickEnd(uint8_t* base, const TankTick& t);
void TankLocalAfterTick(PPCContext& ctx, uint8_t* base);  // this PC's Bond got in: the cannon in hand
// Streets' tank driven by a Bond on another PC (ge_coop_net.cpp): whether one
// is (heard in the last half second), and the object tick's copy of where that
// PC has it (prop matches: true once applied).
bool NetTankDrivenElsewhere();
bool NetDrivesTank(int player);  // another PC's Bond, in the tank now
// This PC's Bond while he reads his watch in online co-op, else 0.
uint32_t WatchReader(uint8_t* base);
int ThisPcBond(uint8_t* base);
bool NetApplyTank(PPCContext& ctx, uint8_t* base, uint32_t prop);
bool NetHostSceneCommand(uint8_t* base, uint32_t chr, uint32_t command);  // host: at a guard's script's command; true: sent
void NetHostObjectToPad(uint8_t* base, uint32_t prop, int32_t pad);  // host: a script moved a level object
bool NetPlayerPresent(uint8_t* base, int player);  // host: this PC's own Bond, or a client that still answers
bool NetClientHostLost(uint8_t* base);  // client: the host has been silent 20 s; ends the mission once
void NetHostMissionResult(int result);
// The level's end asked on a client (an exit after the end fade, the scripts'
// EndLevel): sent to the host with the objective reports; the host then ends
// the mission (-1: no client has asked).
void NetClientLevelEnd();
int NetLevelLeftBy();
bool NetAllLeftLevel(uint8_t* base);  // host: every client's game has asked for the level's end

// A text the game is about to look up (sub_82136AD8): on a co-op mission's end
// screen the match's rank line says Mission Complete / Mission Failed. True
// when id was changed.
bool RemapEndText(uint8_t* base, uint32_t& id);

// Co-op rules and inventories (ge_coop_rules.cpp). The host's lobby choice
// (respawns, pickups) is read on every PC at the stage start; tests without the
// lobby's co-op row take ge_coop_respawns / ge_coop_shared_pickups.
void RulesStageStart(uint8_t* base, bool net, const LobbyChoice& lobby);
void RulesFrame(PPCContext& ctx, uint8_t* base);  // once per level frame, after NetFrame
// The death screen's "press start" (text A022): how many respawns are left.
bool RemapRespawnText(uint8_t* base, uint32_t& id);
// The player who is the game's current player has a view on this PC.
bool CurrentPlayerLocal(uint8_t* base);
bool OutOfRespawns(int player);  // the lobby's respawn limit reached by that Bond
bool CoopMissionEnded();         // ge_coop.cpp: the host has ended this stage's match

// ge_coop_spectate.cpp: a Bond with no respawns left watches a living teammate.
void SpectateStageStart();
void SpectateFrame(PPCContext& ctx, uint8_t* base);  // once per level frame, after RulesFrame
// chrTick (r3 the prop) on cur's turn: skip it (5)? guard_once: guards tick on the shown view's turn only.
bool SpectateSkipChrTick(uint8_t* base, uint32_t cur, uint32_t prop, bool guard_once);

// Things a Bond did that the other PCs' worlds and level scripts must see:
// a pickup taken (gone for everyone with shared pickups; a mission item the
// Bond now carries is noted in both modes), a switch or other object used
// (its "activated" mark, which the level's scripts read and clear, its linked
// door, an alarm), a gadget used on an object (the "gadget used" mark). Sent
// by the PC whose Bond did it to the host, which passes it on to the others.
enum ShareKind : uint8_t {
  kSharePickup = 1, kShareHeld = 2, kShareActivate = 3, kShareGadget = 4,
  kShareBlownUp = 5,  // planted plastique went off: explosions around every Bond from now on
  // To the host only: how many of a limited weapon (weapon: a mine, a grenade,
  // the Golden Gun) this Bond has now (prop; holds: it has the item at all).
  kShareLimited = 6
};
struct ShareInfo {
  uint32_t prop = 0;
  uint8_t objtype = 0;  // obj+3
  int32_t weapon = -1;  // a weapon pickup's weapon (obj+0x80)
  uint8_t pos[12] = {};  // the prop's position, big-endian floats
  bool holds = false;    // the pickup is in the Bond's inventory as an item (a key, a mission item)
};
void NetShare(uint8_t* base, ShareKind kind, const ShareInfo& info);
bool MissionItemPickup(const ShareInfo& info);  // a weapon object that is a key, a gadget or a document
bool NetPortTaken();     // the co-op channel's port was taken; trying again
bool NetPortGivenUp();   // host: and given up on, the mission has to end
bool NetPortInUse();  // why it could not be opened
int NetSlow();        // the player whose connection cannot keep up (client: 0, its own to the host), -1 none
int NetNoChannel();   // 1: no answer from the host for a while, 2: another version of the game
bool NetNoAnswer();   // client: the host never answered
int NetPort();
// Host: what another PC's Bond took and carries (a prop, or below 0x10000 an item
// number, with how many of it above the low byte), with its player.
std::vector<std::pair<uint32_t, int>> NetCarriedElsewhere();
void NetCarriedMoved(uint32_t what, int from);  // host: that player has it no more
void NetHostGiveObject(uint8_t* base, uint32_t prop, int player);  // host: a guard's script gives a Bond an object
void ObjectGiven(PPCContext& ctx, uint8_t* base, uint32_t prop, int player);  // every PC: that happened
// Called by ge_coop_net for each entry that comes from another PC.
void ApplyShare(PPCContext& ctx, uint8_t* base, ShareKind kind, const ShareInfo& info, int origin);
// A Bond on another PC carries this prop (a pickup it took, as its PC said).
bool NetAnyoneHolds(uint32_t prop);
// The key flags of a key's prop (0: not a key), and of all the keys the Bonds
// on other PCs carry.
uint32_t KeyFlags(uint8_t* base, uint32_t prop);
uint32_t NetKeysHeld(uint8_t* base);
// The host: guards this player's Bond has killed in this mission.
uint32_t BondKills(int player);

// ge_coop_score.cpp: "X died" on every PC, and the match menu's table of guard
// kills and deaths.
void ScoreStageStart();
void ScoreFrame(PPCContext& ctx, uint8_t* base);  // once per level frame
void ScoreDeathLine(PPCContext& ctx, uint8_t* base);  // "X died" for a Bond who is down
bool ScoreTable(PPCContext& ctx, uint8_t* base);  // drawn in place of the match's menu: true
std::string BondName(const uint8_t* base, int player);
uint32_t BondDeaths(int player);  // as this PC saw them
// The numbers to show: the host's own, on a client the ones it sent. False: no
// kills known (an older host), deaths as this PC saw them.
bool NetScore(uint32_t (&kills)[4], uint32_t (&deaths)[4]);

// Friendly fire (the host's lobby choice): the Bonds' shots and blasts hurt each other.
bool FriendlyFire();
// That Bond is down, or came back less than 3 seconds ago: his teammates' shots and blasts do nothing to him.
bool SafeFromMates(uint8_t* base, int player);
// The shooter's PC found that its Bond's shot hit another PC's Bond (sub_820BED38's
// arguments): on to that Bond's PC, by way of the host.
void NetBondShot(uint8_t* base, int player, double amount, double dir1, double dir2);

}  // namespace ge::coop
