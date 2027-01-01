// ge_coop_net.cpp
//
// Online co-op: the host runs the guards, the other PCs show them.
//
// The game's own netcode (System Link) already carries the Bonds, their shots
// and the lobby, but it has no messages for guards: in a multiplayer match
// there are none. Each PC in a co-op mission therefore loads the same guards
// (same prop records, same places) and, left alone, runs its own AI for them,
// so they drift apart as soon as anyone is seen or shoots. Here the host sends
// its guards' state 30 times a second over a small UDP channel of our own, beside
// the game's, and the other PCs (clients) stop thinking for their guards and
// place them where the host has them.
//
// Channel: one UDP socket on ge_coop_net_port, on every network of this PC
// (or on net_address when that is set). The host is the PC whose address is
// the session host's; a host with several networks announces them all and the
// SDK gives the one its packets come from (the current session's
// XSESSION_INFO host XNADDR; ina at 0x8307D07C for the first session, and in
// the second one after the game moved a session whose host left to another
// PC). Clients send HELLO to
// the host until it answers; the host remembers each client's address and
// sends it GUARDS packets. Works wherever the game's own System Link traffic
// works (LAN, virtual LAN such as Radmin VPN, two copies on one PC).
//
// Updates: each one (kGuards) holds every guard and vehicle, written as what
// changed since the last update that client said it has (kGot), and squeezed
// (ge_coop_pack.cpp). Dam's 36 guards take about 0.1 Mbit/s that way. Until
// v0.9.10 every guard went out whole every frame, 6.6 Mbit/s to each client:
// more than many connections can send, so packets waited in the upload for
// seconds, the game's own among them, and the match broke (2026-12-28, over
// Radmin VPN). A client shows the guards a moment late and fills in the
// frames between two updates (PlayFrame, NetApplyGuard). The host sends less
// often to a client whose answers take longer than they did (LinkAnswer).
//
// Shots: when a client's Bond hits a guard, the client does not apply the
// damage itself (the game's damage function sub_82128FA8 is stopped there);
// it sends the hit (3 times, numbered) and the host applies it with the
// shooter as the current player, as the shooter's own game would. The guard's
// reaction then reaches every PC through the guard updates. When the host
// removes a guard (a dead body that has faded), it tells the clients, which
// let the game remove theirs the same way (chr hidden flag 0x20).

#include "ge_mp_players.h"
#include "ge_coop.h"
#include "ge_coop_pack.h"
#include "ge_init.h"  // PPCContext + generated function decls

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <rex/cvar.h>
#include <rex/kernel/xam/ge_online_control.h>  // GeLan...
#include <rex/logging/api.h>
#include <rex/logging/macros.h>

REXCVAR_DEFINE_INT32(ge_coop_net_port, 41007, "Debug", "Co-op online: UDP port for the host's guard updates")
    .range(1024, 65535);
REXCVAR_DEFINE_INT32(ge_coop_test_hit, 0, "Debug",
                     "Co-op online, tests only: this PC's Bond hits the nearest guard this many times, one a second, "
                     "through the game's damage function (as a shot that hit would)")
    .range(0, 100);
REXCVAR_DEFINE_BOOL(ge_coop_test_hit_hat, false, "Debug",
                    "Co-op online tests: ge_coop_test_hit hits the hat of the nearest guard who wears one");
REXCVAR_DEFINE_INT32(ge_coop_test_bond_hit, -1, "Debug",
                     "Co-op online tests: the host hits this player's Bond once, as a guard's bullet (sent to its PC)")
    .range(-1, 3);
REXCVAR_DEFINE_INT32(ge_coop_test_bond_hit_pct, 2, "Debug", "Co-op online tests: size of a ge_coop_test_bond_hit hit, in hundredths")
    .range(1, 400);
REXCVAR_DEFINE_INT32(ge_coop_test_bond_hit_credit, -2, "Debug",
                     "Co-op online tests: player a ge_coop_test_bond_hit hit is credited to (-2 the victim, -1 none)")
    .range(-2, 3);
REXCVAR_DEFINE_INT32(ge_coop_test_door, -1, "Debug",
                     "Co-op online, tests only: activate the door with this network id (prop+56) on this PC");
REXCVAR_DEFINE_BOOL(ge_coop_test_door_direct, false, "Debug",
                    "Co-op online, tests only: ge_coop_test_door opens it as a guard or script does (doorActivate), "
                    "not as a player does");
REXCVAR_DEFINE_INT32(ge_coop_test_obj, -1, "Debug",
                     "Co-op online, tests only: destroy the n-th object that can be damaged (prop list order) on this PC");
REXCVAR_DEFINE_INT32(ge_coop_test_obj_tag, -1, "Debug",
                     "Co-op online, tests only: destroy the object with this setup tag on this PC");
REXCVAR_DEFINE_BOOL(ge_coop_test_end_level, false, "Debug",
                    "Co-op online, tests only: this PC runs the level's end (as the AI's EndLevel command does)");
REXCVAR_DEFINE_INT32(ge_coop_test_spawn, 0, "Debug",
                     "Co-op online, tests only: the host makes this many copies of the guard nearest its Bond, with "
                     "its gun and hat, as a clone is made (one a second)")
    .range(0, 20);
REXCVAR_DEFINE_INT32(ge_coop_test_text, -1, "Debug",
                     "Co-op online, tests only: the host shows this text id as a guard's script message (bottom line) "
                     "on every PC");
REXCVAR_DEFINE_BOOL(ge_coop_test_spawn_unseen, false, "Debug",
                    "Co-op online tests: ge_coop_test_spawn's guards only come where nobody sees them");
REXCVAR_DEFINE_BOOL(ge_coop_test_spawn_at_bond, false, "Debug",
                    "Co-op online, tests only: ge_coop_test_spawn makes its copies beside the host's Bond");
REXCVAR_DEFINE_INT32(ge_coop_test_firewall, 0, "Debug",
                     "Co-op online, tests only: 1 drops packets from addresses this PC has not sent to, as a firewall "
                     "that has no rule for the co-op port does; 2 the same, and the host does not send first")
    .range(0, 2);
REXCVAR_DEFINE_BOOL(ge_coop_test_god, false, "Debug",
                    "Co-op online, tests only: keep this PC's Bond at full health (an idle test Bond is not killed)");

namespace ge::coop {
namespace {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket kNoSocket = INVALID_SOCKET;
void CloseSocket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket kNoSocket = -1;
void CloseSocket(Socket s) { close(s); }
#endif

inline uint32_t LD32(uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}

constexpr uint32_t kPlayerDataBase = ge::mp::kPlayerStats;  // the players' statistics, 112 bytes each
constexpr uint32_t kSessionHostIna = 0x8307D07C;  // XNADDR.ina of the first session's host (big-endian)
// The current session (one of the game's session records, 0x7E0 bytes each from
// 0x8307CF70) and its host XNADDR.ina. When the host leaves, the game moves
// the session to a second record (0x8307D750) whose host is another PC; the
// first record keeps the old host (seen: a co-op mission started from that
// lobby treated the departed PC as its host and nobody ran the guards).
constexpr uint32_t kCurrentSession = 0x8307C86C;
constexpr uint32_t kSessionHostInaOffset = 0x10C;

const uint8_t* SessionHostXnAddr(uint8_t* base) {
  const uint32_t session = LD32(base, kCurrentSession);
  if (session >= 0x8307C000u && session < 0x8307F000u) return base + session + kSessionHostInaOffset;
  return base + kSessionHostIna;
}
constexpr uint32_t kPropList = 0x82F3038C;        // active prop list head (prop+40 = next)
constexpr uint32_t kLevelFrame = 0x82F1E71C;
constexpr uint32_t kStageNum = 0x82423E00;
constexpr uint32_t kPlayerTable = ge::mp::kPlayerTable;
constexpr uint32_t kCurrentPlayerIndex = 0x82F1FC70;
constexpr uint32_t kObjectivePtrs = 0x82F1FC94;   // the 10 objectives' setup records (START, criteria.., END)
constexpr uint32_t kObjectiveMaxIndex = 0x82424BB8;
constexpr uint32_t kAlarmTimer = 0x82F34354u;     // > 0 while the alarm rings (sub_820DF4E0 on, sub_820DF548 off)
constexpr uint32_t kStageFlags = 0x83062BC4;      // the level script's objective flags (N64 objectiveregisters1)
constexpr uint32_t kInventory = 4744;             // player: inventory list (entry: +0 type, 2 = prop; +4 prop; +12 next)
constexpr uint32_t kKeyAnalyzer = 4376;           // player: key analyzer used (COPY_ITEM objectives)

constexpr char kMagic[4] = {'G', 'E', 'C', 'O'};
constexpr uint8_t kVersion = 17;
enum : uint8_t { kHello = 1, kAck = 2, kGuards = 3, kHits = 4, kRemoved = 5, kBondDamage = 6, kObjState = 7, kObjReport = 8,
                 kObjHits = 9, kObjDestroyed = 10, kEvents = 11, kVehicles = 12, kResult = 13, kShare = 14,
                 kStats = 15, kIntro = 16, kTank = 17, kView = 18, kStuck = 19,
                 kGuns = 20, kGot = 21, kScore = 22 };
constexpr uint32_t kSceneCameraMode = 0x82F1F920;  // 7 in a closing scene
constexpr uint32_t kGoldenEyeKey = 61;
constexpr uint32_t kThrowingKnife = 3;
constexpr uint32_t kRoomInfo = 0x82F6D980, kRoomInfoSize = 156;  // the level's rooms: +0 on screen

#pragma pack(push, 1)
struct Header {
  char magic[4];
  uint8_t version;
  uint8_t type;
  uint16_t count;  // GUARDS/HITS/REMOVED: entries that follow; HELLO: the sender's player index
  uint32_t frame;  // sender's level frame
  uint32_t stage;
  // The sender's number for this run of the mission (random), and the
  // receiver's as the sender last heard it (SendTo). A late packet from the
  // run before, of the same mission, has another one: its numbers start at 1
  // too, so it would pass for a new one.
  uint16_t run, echo;
};
constexpr int kOldHeader = 16;  // up to `stage`: all of it until version 16
// One guard: its prop record (the same address on every PC) and its state as
// raw guest bytes (big-endian, copied as they are). What a client needs to
// draw the guard where the host has it, in the same pose:
// - prop: position (+0x0C), floor tile (+0x18, static level data), rooms
//   (+0x30, room ids ending in 0xFF; decides where the guard is drawn);
// - model root data (*(model+0x10), N64 ModelRwData chrinfo): ground, the
//   position the model is drawn at and its copies, facing (radians);
// - model animation (model+0x20..0xBB, the whole animation state that
//   sub_8211C960 sets up: two animation slots of 0x34 bytes - animation,
//   frame, step, key frame data, end, speed - then the blend weight 0x84 and
//   the speed/blend ramps up to 0xB8; its pointers are into the game's static
//   animation data, the same on every PC);
// - chr record: action (+7: dying, dead...), fade (+0x0C: a dead body fading
//   out), damage taken and the most it can take (+0xFC, +0x100), what it aims
//   at (+0x4C flags, +0x50 target);
// - gunfire: the hands it fired (volley; hidden bits 0x08 right, 0x04 left,
//   which sub_8212E1C8 turns into shots), each hand's shot counter before it
//   fired (+4, +5: a gun shoots every few calls) and the Bond it shot at.
// - which guard it is: the stage's own (spawn 0, the same prop on every PC) or
//   one the host made during play (its number), with its body and head, so
//   a client can make its own copy of a new one;
// - its chr flags (the ones that show: hidden, no shadow, ...);
// - its ground (chr+0xA4: sumground, manground, ground, fall speed, previous
//   position), which the client's tick puts it on (only the host's movement
//   code updates it: a guard that climbed or dropped was drawn at its old
//   height, Cradle), and its floor colour (chr+0xF4: shade, next shade).
// No heap pointers are sent: heap layouts can differ by a few bytes per PC.
constexpr uint32_t kRootDataSize = 0x58;
constexpr uint32_t kAnimOffset = 0x20, kAnimSize = 0x9C;
// Chr flags a client takes from the host: hidden (a script shows or hides a
// guard), no autoaim, no shadow, culled by its hitbox, and 0x04000000.
constexpr uint32_t kSharedChrFlags = 0x00000400u | 0x00000800u | 0x00002000u | 0x00800000u | 0x04000000u;
struct GuardEntry {
  uint32_t prop;
  uint32_t spawn;  // 0: one of the stage's own guards; else the host's number for a guard made during play
  uint8_t pos[12];
  uint8_t stan[4];
  uint8_t rooms[8];
  uint8_t root[kRootDataSize];
  uint8_t anim[kAnimSize];
  uint8_t action, fade, fire, target;  // target: player index, 0xFF none
  uint8_t damage[8];
  uint8_t counters[2], body, head;
  uint8_t aim[8];
  uint32_t action_anim;  // chr+0x2C while attacking: its animation settings (static game data);
                         // while a script's animation plays: kAnimMoves, kAnimStays
  uint32_t chrflags;     // chr+0x14
  uint8_t ground[0x24];  // chr+0xA4
  uint8_t shade[8];      // chr+0xF4
  // chr+0 when a script gave it (AI command "set chr number", 0-255), else
  // kNoNumber. A guard made during play gets its number from its own script,
  // which runs on the host only; the level's scripts run on every PC and ask for
  // guards by it. Without it "chr does not exist" was true at once on a client:
  // Egyptian's script there saw the third Baron Samedi as dead 2 s after he
  // appeared and completed the objective (2026-12-23, found by reading).
  uint16_t number;
  // The frames it fired in since the last update, 2 bits each from its first
  // shot on (1 right hand, 2 left; 0 a frame between two shots). A gun fires a
  // bullet only every few of them, by its counter (+4, +5: here as they were
  // before the first), so a client goes through them one by one.
  uint16_t volley;
};
constexpr int kVolley = 8;
constexpr uint16_t kNoNumber = 0xFFFF;
// A guard in a script's animation (action 3): chr+0x2C and +0x3C say whether it
// moves the guard. Without them a client moved one that stays: Trevelyan,
// hiding in Cradle's shaft high over his floor, went up and down every frame.
constexpr uint8_t kScriptAnim = 3;
constexpr uint32_t kAnimMoves = 1, kAnimStays = 2;
constexpr size_t kMaxGuns = 64;  // drone guns in one packet (GunAim)
static_assert(sizeof(GuardEntry) == 356);
// A client's hit on a guard: sub_82128FA8's arguments, the shooter's player
// index and a number per shooter (each hit is sent 3 times; the host applies
// it once).
struct HitEntry {
  uint32_t seq;
  uint32_t prop;   // the host's prop of the guard
  uint32_t spawn;  // and its spawn number (GuardEntry)
  int32_t hitpart, weapon, isplayer;
  uint8_t shooter, has_vec, pad[2];
  uint8_t vec[12];  // big-endian floats, as in guest memory
};
// A thrown item that came to rest on its thrower's PC (NetItemTick).
struct StuckEntry {
  uint32_t id;      // prop+64: the match's number for it, the thrower in the low 2 bits
  uint32_t weapon;
  uint32_t prop;    // Bunker 1's key: the level's own object, thrown away; else 0
  uint32_t parent;  // the prop it stuck to (a level object, the same on every PC), 0 none
  uint32_t node;    // the part of its model, from the start of the model's file
  uint8_t pos[12], mtx[64], stan[4], rooms[8];
  uint8_t embed[64];  // where it sits on that part
};
struct ScoreEntry {
  uint16_t kills[4], deaths[4];
};
struct RemovedEntry {
  uint32_t prop;
  uint32_t frame;  // host level frame it was removed on
  uint32_t spawn;
};
// Something that happened to a guard on the host (GuardEventKind), numbered;
// sent for 3 seconds, replayed once on each client's copy of the guard.
struct EventEntry {
  uint32_t seq;
  uint32_t prop, spawn;  // the guard, as in GuardEntry
  uint8_t kind, pad[3];
  int32_t a, b, c;
};
// A vehicle (object type 39) or aircraft (40), host -> clients with the guards:
// its prop's position, floor tile and rooms; the object's matrix (+0x18) and
// position (+0x58); its speeds and turn (vehicle +0x88..+0xAF: speed, wheel
// turns, speed aim and time, turn speed, facing; aircraft +0x88..+0xA7: rotor
// turn and speed, speed, facing); the model's root data and animation as for
// guards (an aircraft flying an animated path); and its second flags word
// (+0x0C): its script shows and hides it (Cradle's ending helicopter starts
// hidden, 0x00080000, and only the host runs that script: the guest saw the
// ending without it). Its path and sound pointers stay each PC's own.
constexpr uint32_t kVehicleTail = 0x88, kVehicleTailSize = 0x28, kAircraftTailSize = 0x20;
struct VehicleEntry {
  uint32_t prop;
  uint32_t spare;  // 0 (a record's first 8 bytes are its key: ge_coop_pack.h)
  uint8_t pos[12], stan[4], rooms[8];
  uint8_t mtx[64];
  uint8_t rpos[12];
  uint8_t tail[kVehicleTailSize];
  uint8_t root[kRootDataSize];
  uint8_t anim[kAnimSize];
  uint8_t type, has_model, pad[2];
  uint8_t flags2[4];  // the object's +0x0C
};
static_assert(sizeof(VehicleEntry) == 400);
// An update of the guards and vehicles (kGuards), in one or more packets
// (Header::count: this part's number, and the parts in all << 8). `before` is
// the update it was written against, 0 none.
struct UpdateHead {
  uint32_t number, before;
  uint32_t time;      // the host's clock, ms
  uint32_t hash;      // of the records, to notice a PC that has another `before`
  uint16_t interval;  // ms to the next one, about
  uint8_t slow;       // the host finds this connection too slow
  uint8_t pad;
};
constexpr size_t kPartSize = 1200;
// The client's answer to an update (kGot): it has it (or needs one that is
// written against nothing), and every guard event up to `events`.
struct GotEntry {
  uint32_t number, events;
  uint8_t need_whole, pad[3];
};
// How long the host keeps sending a guard's removal and its events: they are
// sent again every 10 frames for this many frames (20 s).
constexpr uint32_t kResendFrames = 1200;
// A guard's hit on a client's Bond: sub_820BED38's arguments (f1 amount, f2/f3
// the direction it came from, r6 the player it is credited to, r7). Numbered by
// the host; each is sent 3 times, the client applies it once.
struct DamageEntry {
  uint32_t seq;
  uint8_t player, pad[3];
  float amount, dir1, dir2;
  int32_t credited, kind;
};
// Objectives, host -> clients every 10 frames: the level script's flags, the
// status of each objective as the host works it out, and the criteria flags
// that any Bond has set (bit k = the k-th room / photograph / deposit-in-room
// flag of the objective records, in their order).
struct ObjStateEntry {
  uint32_t stage_flags;
  uint32_t flags;
  uint8_t status[10];
  uint8_t count;
  uint8_t alarm;  // the host's alarm: 1 silent, 2 ringing (0: a host that does not say)
};
// Client -> host every 10 frames (header count = the client's player index):
// the criteria flags its Bond set, the mission items (collect/deposit
// objectives, bit k = k-th such criterion) it carries, the key analyzer, the
// level script flags its own copy of the level's scripts set that the host has
// not got yet (a gadget the client's Bond threw onto an object: the covert
// modem on Dam's monitor exists on that PC only), and whether its game has
// asked for the level's end (an exit: Dam's bungee jump ends on a black screen
// until a player presses a button, and a guest's press was heard on its own PC
// only, so the mission never ended).
struct ObjReportEntry {
  uint32_t flags;
  uint32_t held;
  uint8_t key, left;
  uint8_t alarm;  // 1: the alarm rings on this PC only (a camera saw its Bond)
  uint8_t pad;
  uint32_t script_set;
};
// A client's damage to an object outside the game's damage table (sent 3
// times, numbered per shooter like guard hits).
struct ObjHitEntry {
  uint32_t seq;
  uint32_t prop;
  float damage;
  int32_t weapon;
  uint8_t player, has_pos, pad[2];
  uint8_t pos[12];  // big-endian floats
};
// Something a Bond did that the other PCs must see (ShareKind, ge_coop.h):
// numbered per player who did it, sent 4 times (every 4 frames); the host
// takes a client's and passes it on to the other clients.
struct ShareEntry {
  uint32_t seq;
  uint32_t prop;
  uint8_t origin, kind, objtype, holds;
  int32_t weapon;
  uint8_t pos[12];
};
// Streets' tank while a Bond drives it, from that Bond's PC every frame (a
// client's to the host, which passes it on): the prop's position, floor tile
// and rooms; the object's matrix (+0x18) and position (+0x58); and the tank's
// own part (+0xC8..: turret and gun turns, the shells left in it). After its
// driver gets out, 60 more with driving 0 (where it stopped, its shells).
constexpr uint32_t kTankTail = 0xC8, kTankTailSize = 0x18;
struct TankEntry {
  uint32_t prop;
  uint8_t origin, driving, pad[2];
  uint8_t pos[12], stan[4], rooms[8];
  uint8_t mtx[64];
  uint8_t rpos[12];
  uint8_t tail[kTankTailSize];
};
#pragma pack(pop)

// The objective records' parts that change while playing, found once a stage.
struct ObjTable {
  bool built = false;
  std::vector<uint32_t> flags;  // guest addresses of the criteria flag words
  std::vector<uint32_t> items;  // props of the collect/deposit objectives' items (0: none)
  // Level script flags a client's scripts may hand to the host: those an
  // objective completes on, and none an objective fails on.
  uint32_t script_ok = 0;
};

// The guards and vehicles at one moment.
struct Update {
  uint32_t number = 0, time = 0, frame = 0;
  std::vector<uint8_t> records[2];  // GuardEntry, VehicleEntry
  std::map<std::pair<uint32_t, uint32_t>, size_t> guard_at;  // client: (prop, spawn) -> index
  const GuardEntry* Guard(const std::pair<uint32_t, uint32_t>& key) const {
    const auto it = guard_at.find(key);
    return it == guard_at.end() ? nullptr : reinterpret_cast<const GuardEntry*>(records[0].data()) + it->second;
  }
  const VehicleEntry* Vehicle(uint32_t prop) const {
    const auto* v = reinterpret_cast<const VehicleEntry*>(records[1].data());
    for (size_t i = 0; i < records[1].size() / sizeof(VehicleEntry); ++i)
      if (v[i].prop == prop) return v + i;
    return nullptr;
  }
};
constexpr size_t kRecordSize[2] = {sizeof(GuardEntry), sizeof(VehicleEntry)};
constexpr double kFastest = 1000.0 / 30, kSlowest = 500;  // ms between a client's updates

struct State {
  Socket sock = kNoSocket;
  bool role_known = false;
  bool host = false;
  uint32_t host_ip = 0;  // host byte order
  bool acked = false;
  std::chrono::steady_clock::time_point asked{};  // client: its first HELLO
  bool other_version = false;  // a PC of this match speaks another version of this channel
  std::map<int, sockaddr_in> clients;  // host: player index -> address
  std::vector<uint8_t> result_packet, stats_packet;  // host: the mission's end as last sent (NetMenuTick)
  std::map<uint32_t, GuardEntry> guards;  // client: latest state per prop
  uint32_t guards_frame = 0;
  uint32_t sent = 0, received = 0;
  // client: hits waiting to be sent (each goes out 3 times)
  struct PendingHit {
    HitEntry e;
    int sends_left;
  };
  std::vector<PendingHit> hits_out;
  std::vector<DamageEntry> shots_in;  // host: teammates' shots that hit its own Bond
  uint32_t next_seq = 1;
  std::set<std::pair<uint32_t, uint32_t>> removals_done;  // client: (prop, host frame)
  // host: hits to apply this frame, hits already applied, guards removed lately
  std::vector<HitEntry> hits_in;
  std::set<std::pair<int, uint32_t>> hits_seen;  // (shooter, seq)
  std::vector<RemovedEntry> removed;
  uint32_t hits_applied = 0, removals = 0;
  // Client: copies the host has removed, removed by their next chrTick here.
  std::set<uint32_t> remove_now;
  // The first level frame after the host was not heard for a moment, and the
  // removals held back since (HoldRemovals).
  uint32_t gap_frame = 0;
  std::vector<RemovedEntry> removals_held;
  // host: damage to clients' Bonds waiting to go out (each 3 times)
  struct PendingDamage {
    DamageEntry e;
    int sends_left;
  };
  std::vector<PendingDamage> damage_out;
  uint32_t next_damage_seq = 1;
  // client: damage to apply this frame, and what was already applied
  std::vector<DamageEntry> damage_in;
  std::set<uint32_t> damage_seen;
  uint32_t damage_sent = 0, damage_applied = 0;
  // gunfire: host, the guards that fired this frame; client, shots received
  // and not yet shown (several packets in one frame add up), and the Bond
  // each guard last shot at
  struct Fire {
    uint8_t bits, c0, c1, target;
  };
  std::map<uint32_t, Fire> fire_now;
  struct Volley {  // several frames of it (GuardEntry::volley)
    uint16_t frames = 0;
    uint32_t first = 0;  // host: the frame of the first
    uint8_t c0 = 0, c1 = 0, target = 0xFF;
  };
  std::map<std::pair<uint32_t, uint32_t>, std::deque<Volley>> volleys;  // client: to show, by host prop and spawn
  // host: the updates to one client and how its connection does
  struct Link {
    struct Sent {
      std::shared_ptr<const Update> update;
      std::chrono::steady_clock::time_point at;
    };
    std::deque<Sent> sent;                 // not answered yet
    std::shared_ptr<const Update> before;  // the last one the client has
    std::map<uint32_t, Volley> fire;       // shots since the last one
    std::chrono::steady_clock::time_point next{}, answered{}, changed{}, base_at{}, late_since{}, calm_since{};
    double interval = kFastest;
    double base = 1e9, base_new = 1e9;     // the shortest round trip lately (ms), and since base_at
    double lately = 1e9, before_that = 1e9;  // the shortest of the last 2 s, and of the 2 s before
    std::chrono::steady_clock::time_point lately_at{};
    double wait = 0;                       // the round trip beyond it, smoothed: waiting in a queue
    uint32_t events = 0;                   // it has every event up to this one
    bool slow = false;
  };
  std::map<int, Link> links;
  uint32_t next_update = 1;
  uint64_t sent_bytes = 0, logged_bytes = 0;
  std::chrono::steady_clock::time_point logged_at{};
  // client: updates here, a part of one, and the moment shown
  std::map<uint32_t, std::shared_ptr<const Update>> updates;
  struct Parts {
    std::vector<std::vector<uint8_t>> part;
    size_t have = 0;
  };
  std::map<uint32_t, Parts> parts;
  uint32_t newest = 0, played = 0;
  uint32_t last_before = 0;
  bool host_slow = false;
  double interval = kFastest;
  bool clock_known = false;
  double clock_offset = 0, jitter = 0;  // this PC's clock less the host's when its updates come, and how unevenly
  double play = 0;                      // the host's time shown now, ms
  std::chrono::steady_clock::time_point lost{};  // when an update last did not come
  std::chrono::steady_clock::time_point play_at{};
  std::shared_ptr<const Update> from, to;  // the updates around it
  float between = 0;
  std::map<std::pair<uint32_t, uint32_t>, uint32_t> removed_at;  // (prop, spawn) -> host frame
  uint32_t events_done = 0;  // every event up to this one has come
  std::map<uint32_t, uint8_t> fire_target;
  uint32_t shots = 0;
  // objectives
  ObjTable obj;
  std::map<int, ObjReportEntry> reports;  // host: the latest report of each client
  std::set<uint32_t> remote_held;          // host: props the clients' Bonds carry
  bool remote_key = false;
  std::vector<GunAim> gun_aims;            // client: whom the host has each drone gun aim at
  uint32_t gun_frame = 0;                  // and this PC's level frame when that came
  bool obj_known = false;                  // client: the host's objective state has come
  ObjStateEntry obj_state{};
  uint32_t script_written = 0;             // client: the level script flags as last written here
  uint8_t alarm_host = 0;                  // client: the host's alarm as last taken over
  bool alarm_ask = false;                  // client: rings here only, the host is asked to start it too
  std::chrono::steady_clock::time_point alarm_differs{};  // client: since when it differs from the host's
  uint32_t script_pending = 0;             // client: flags this PC's scripts set, until the host has them
  bool level_left = false;                 // client: its game asked for the level's end
  int level_left_by = -1;                  // host: the first client whose game did
  bool level_left_from[4] = {};            // host: every client whose game did
  // objects outside the game's damage table
  bool damage_table_read = false;
  std::set<int32_t> damage_table;          // net ids (prop+56) the game keeps in step
  bool applying_object = false;            // applying another PC's object damage here
  std::vector<std::pair<ObjHitEntry, int>> obj_hits_out;  // client: (hit, sends left)
  uint32_t next_obj_seq = 1;
  std::vector<ObjHitEntry> obj_hits_in;    // host: to apply this frame
  std::set<std::pair<int, uint32_t>> obj_hits_seen;
  std::set<uint32_t> host_destroyed;       // client: props the host says are destroyed
  std::map<uint32_t, int> destroy_tries;   // client: props destroyed here on the host's word
  std::map<uint32_t, uint32_t> recent_destroyed;  // host: prop -> level frame it was destroyed on
  uint32_t obj_hits_applied = 0, objects_destroyed = 0;
  uint32_t obj_logged_flags = 0, obj_logged_stage_flags = 0;
  uint8_t obj_logged_status[10] = {};
  // guards made during play
  std::map<uint32_t, uint32_t> spawn_of;  // every PC: prop -> spawn number of the chr allocated there
  uint32_t next_spawn = 0;
  using GuardKey = std::pair<uint32_t, uint32_t>;  // client: (host prop, spawn number)
  std::map<GuardKey, uint32_t> local_of;  // client: host guard -> this PC's copy
  std::map<uint32_t, GuardKey> host_of;   // client: this PC's copy -> host guard
  struct View {
    uint8_t rooms[32] = {};
    std::set<uint32_t> guards;
    std::chrono::steady_clock::time_point at{};
  };
  std::map<int, View> views;  // host: what each client's screen shows
  // thrown items that stuck: this PC's still flying, waiting to go out, come
  // in, and the other PCs' already put in their place here
  struct PendingStuck {
    StuckEntry e;
    int sends_left;
  };
  std::set<uint32_t> stuck_flying, stuck_seen, stuck_placed;
  std::vector<PendingStuck> stuck_out, stuck_in;
  std::map<uint32_t, std::chrono::steady_clock::time_point> stuck_waiting;
  uint8_t rooms[32] = {};     // client: the rooms its Bond's pass saw
  uint32_t rooms_frame = 0;
  std::map<GuardKey, uint32_t> spawn_retry;  // client: level frame to try making a copy again
  std::map<GuardKey, uint32_t> last_seen;    // client: level frame the host last sent it
  uint32_t copies_made = 0;
  // guard events
  std::vector<std::pair<EventEntry, uint32_t>> events_out;  // host: (event, level frame)
  uint32_t next_event_seq = 1;
  bool events_new = false;
  std::set<uint32_t> events_seen;                       // client
  std::vector<std::pair<EventEntry, uint32_t>> events_in;  // client: (event, frame it came)
  uint32_t events_applied = 0;
  bool removed_new = false;  // host: send the removals this frame
  // the mission's end: 1 complete, 2 failed
  int result = 0;
  uint32_t result_sends = 0;
  // The players' statistics as the host has them at the mission's end (the
  // player data, 112 bytes each from 0x82F1FAB0): a client's hits and kills
  // on guards are counted there, its shots on its own PC.
  uint8_t host_stats[4][112] = {};
  // The mission's intro (header only, count = progress | 0x100 once a player
  // skipped the swirl): client -> host its own, host -> clients the furthest.
  int intro_progress[4] = {};
  bool intro_skipped[4] = {};
  int intro_group = 0;
  bool intro_group_skipped = false;
  uint32_t intro_after = 0;  // frames this PC's intro has been over
  bool stats_known = false;
  // Guard kills and deaths for the match menu's table (host -> clients, kScore).
  ScoreEntry score{};
  bool score_known = false;
  uint32_t score_sent_at = 0;  // host: the level frame
  uint32_t rejected = 0;  // packets or entries refused (wrong sender, bad values)
  // when each PC (0 = the host, on a client) was last heard, and whether its
  // silence was reported
  std::map<int, std::pair<std::chrono::steady_clock::time_point, bool>> heard;
  // test network (ge_coop_impair.cpp): packets held back
  struct HeldPacket {
    std::chrono::steady_clock::time_point due;
    sockaddr_in to;
    std::vector<uint8_t> data;
  };
  std::vector<HeldPacket> held;
  // shared pickups, switches and gadgets (ShareEntry)
  struct PendingShare {
    ShareEntry e;
    int sends_left;
  };
  std::vector<PendingShare> share_out;
  uint32_t next_share_seq = 1;
  std::set<std::pair<int, uint32_t>> share_seen;  // (origin, seq)
  std::vector<ShareEntry> share_in;
  std::set<std::pair<uint32_t, int>> items_of;  // mission item number, the player on another PC whose Bond took it
  // the limited weapons of the other PCs' Bonds: (player, item) -> the message's number, how many (-1: not carried)
  std::map<std::pair<int, uint32_t>, std::pair<uint32_t, int>> limited;
  std::map<uint32_t, int> held_by;  // prop -> the player on another PC whose Bond took it
  uint32_t shares_sent = 0, shares_applied = 0;
  // Streets' tank (TankEntry): the latest from another PC's driver, and when
  // it came; this PC's driving (the tank, frames of "got out" left to send)
  TankEntry tank_in{};
  bool tank_in_valid = false;
  std::chrono::steady_clock::time_point tank_in_at;
  uint32_t tank_out = 0;
  int tank_out_left = 0;
  uint32_t tanks_sent = 0, tanks_applied = 0;
  std::set<uint64_t> sent_to;  // ge_coop_test_firewall
  uint16_t run = 0;                      // this PC's number for this run (Header::run)
  std::map<uint64_t, uint16_t> run_of;   // the other PCs', by address
};
State g;

void Close() {
  if (g.sock != kNoSocket) CloseSocket(g.sock);
  g = State{};
}

// any_port: a guest's channel can be on any port (the host answers to where a
// packet came from), so a taken port does not matter there.
int g_open_error = 0;  // why the channel's port could not be opened (0: it was)
constexpr int kResends = 300;  // times a share or a thrown item may go out (see ResendNow)

bool Open(bool any_port = false) {
  // Every network of this PC, as the game's own sockets: the others may not be
  // on the one whose address it announces (Radmin VPN and a home network).
  const uint32_t ip = rex::kernel::xam::GeLanBindAddress();
  Socket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kNoSocket) return false;
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_port = any_port ? 0 : htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
  local.sin_addr.s_addr = htonl(ip);
  if (bind(s, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
    REXKRNL_WARN("GECOOP net: cannot bind {}.{}.{}.{}:{}", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255,
                 REXCVAR_GET(ge_coop_net_port));
#ifdef _WIN32
    g_open_error = WSAGetLastError();
#else
    g_open_error = errno;
#endif
    CloseSocket(s);
    return false;
  }
#ifdef _WIN32
  u_long nb = 1;
  ioctlsocket(s, FIONBIO, &nb);
  // No error to read for a packet sent to a PC whose game has closed (below).
  BOOL report = FALSE;
  DWORD got = 0;
  WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &report, sizeof(report), nullptr, 0, &got, nullptr,
           nullptr);
#else
  fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
  g.sock = s;
  g_open_error = 0;
  REXKRNL_INFO("GECOOP net: channel open on {}.{}.{}.{}:{}", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255,
               any_port ? std::string("any port") : std::to_string(REXCVAR_GET(ge_coop_net_port)));
  return true;
}

uint64_t AddressKey(const sockaddr_in& a) { return uint64_t(a.sin_addr.s_addr) << 16 | a.sin_port; }

uint16_t Run() {
  while (g.run == 0) g.run = uint16_t(std::random_device{}());
  return g.run;
}

void SendTo(const sockaddr_in& to, const void* data, size_t size) {
  std::array<uint8_t, 2048> stamped;
  if (size >= sizeof(Header) && size <= stamped.size()) {
    std::memcpy(stamped.data(), data, size);
    const auto theirs = g.run_of.find(AddressKey(to));
    const uint16_t run[2] = {Run(), theirs == g.run_of.end() ? uint16_t(0) : theirs->second};
    std::memcpy(stamped.data() + offsetof(Header, run), run, sizeof(run));
    data = stamped.data();
  }
  ++g.sent;
  g.sent_bytes += size + 28;
  if (REXCVAR_GET(ge_coop_test_firewall) != 0) g.sent_to.insert(AddressKey(to));
  double delay = 0;
  if (!ImpairPacket(delay, size)) return;  // a test network lost it
  if (delay > 0) {
    State::HeldPacket p;
    p.due = std::chrono::steady_clock::now() + std::chrono::microseconds(int64_t(delay * 1000));
    p.to = to;
    p.data.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    g.held.push_back(std::move(p));
    return;
  }
  sendto(g.sock, static_cast<const char*>(data), int(size), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
}

void SendHeld() {
  if (g.held.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  const bool all = !ImpairOn();
  auto keep = g.held.begin();
  for (auto it = g.held.begin(); it != g.held.end(); ++it) {
    if (all || it->due <= now) {
      sendto(g.sock, reinterpret_cast<const char*>(it->data.data()), int(it->data.size()), 0,
             reinterpret_cast<const sockaddr*>(&it->to), sizeof(it->to));
      continue;
    }
    if (keep != it) *keep = std::move(*it);  // (moved onto itself it is empty on Linux)
    ++keep;
  }
  g.held.erase(keep, g.held.end());
}

Header MakeHeader(uint8_t* base, uint8_t type, uint16_t count) {
  Header h{};
  std::memcpy(h.magic, kMagic, 4);
  h.version = kVersion;
  h.type = type;
  h.count = count;
  h.frame = LD32(base, kLevelFrame);
  h.stage = LD32(base, kStageNum);
  return h;
}

int LocalPlayerIndex(uint8_t* base) {
  for (int i = 0; i < 4; ++i) {
    const uint32_t p = LD32(base, kPlayerTable + 4 * i);
    if (p != 0 && int32_t(LD32(base, p + 8528)) >= 0) return i;  // has a viewport here
  }
  return -1;
}

void UnmapGuard(const State::GuardKey& key) {
  const auto it = g.local_of.find(key);
  if (it == g.local_of.end()) return;
  g.host_of.erase(it->second);
  g.local_of.erase(it);
}

void MapGuard(const State::GuardKey& key, uint32_t local) {
  UnmapGuard(key);
  if (const auto old = g.host_of.find(local); old != g.host_of.end()) g.local_of.erase(old->second);
  g.local_of[key] = local;
  g.host_of[local] = key;
}

// A guest address (prop, chr) a packet names: inside the game's image, where
// reading never faults.
inline bool GuestAddrOk(uint32_t a) { return a >= 0x82000000u && a < 0x84000000u; }

// The player a client registered with HELLO from this address, or -1.
int ClientPlayer(const sockaddr_in& from) {
  for (const auto& [player, addr] : g.clients)
    if (addr.sin_addr.s_addr == from.sin_addr.s_addr && addr.sin_port == from.sin_port) return player;
  return -1;
}

// Client: the host removed this guard: this PC's copy of it goes too.
void RemoveGuard(uint8_t* base, const RemovedEntry& e) {
  if (!g.removals_done.insert({e.prop, e.frame}).second) return;
  g.removed_at[{e.prop, e.spawn}] = e.frame;
  if (const auto it = g.guards.find(e.prop); it != g.guards.end() && it->second.spawn == e.spawn) g.guards.erase(it);
  // This PC's copy of it: the one made for it, or the stage's own guard.
  const State::GuardKey key{e.prop, e.spawn};
  uint32_t local = 0;
  if (const auto m = g.local_of.find(key); m != g.local_of.end()) local = m->second;
  else if (e.spawn == 0 && g.host_of.find(e.prop) == g.host_of.end()) local = e.prop;
  UnmapGuard(key);
  if (!GuestAddrOk(local)) return;
  // Let this PC's game remove the guard as the host's did: chrTick sees
  // hidden flag 0x20, removes the chr (sub_8211DE90) and frees the prop.
  if (local == 0 || base[local] != 3) return;
  const uint32_t chr = LD32(base, local + 8);
  if (chr == 0 || LD32(base, chr + 28) == 0) return;
  // Removed in its own next tick (NetTakeRemoval, the chrTick
  // override), as the host's chrTick removed it there.
  g.remove_now.insert(local);
  ++g.removals;
  REXKRNL_INFO("GECOOP net: host removed guard {:08X} (spawn {}); removing {:08X} here", e.prop, e.spawn, local);
}

// Client: after a break in the connection a guard's removal can come before what
// the guard did last (a dropped weapon or key: ApplyEvents needs the guard, and
// the drop comes with its next tick). Removals wait until the host has sent its
// events again (every 10 frames).
bool HoldRemovals(uint8_t* base) { return g.gap_frame != 0 && LD32(base, kLevelFrame) - g.gap_frame < 30; }

double Ms(std::chrono::steady_clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }
uint32_t ClockMs() {
  static const auto start = std::chrono::steady_clock::now();
  return uint32_t(Ms(std::chrono::steady_clock::now() - start)) + 1;
}

// Host: a client has this update. How long its answer took, against the
// shortest lately, is time spent waiting in a queue somewhere: more than a
// moment of it means this PC sends more than the connection takes.
void LinkAnswer(State::Link& l, const GotEntry& e) {
  const auto now = std::chrono::steady_clock::now();
  l.answered = now;
  l.events = std::max(l.events, std::min(e.events, g.next_event_seq - 1));
  if (e.need_whole) {
    l.before.reset();
    return;
  }
  const auto it = std::find_if(l.sent.begin(), l.sent.end(),
                               [&](const State::Link::Sent& s) { return s.update->number == e.number; });
  if (it == l.sent.end()) return;
  const double took = Ms(now - it->at);
  l.before = it->update;
  l.sent.erase(l.sent.begin(), it + 1);
  if (now - l.base_at > std::chrono::seconds(20)) {
    if (l.base_new < 1e9) l.base = l.base_new;
    l.base_new = 1e9;
    l.base_at = now;
  }
  l.base_new = std::min(l.base_new, took);
  l.base = std::min(l.base, took);
  // A round trip that got longer and stays the same, however little is sent, is
  // no queue but a longer way (another route): measured from there on.
  l.lately = std::min(l.lately, took);
  if (now - l.lately_at > std::chrono::seconds(2)) {
    if (l.interval >= 100 && l.lately - l.base > 80 && std::fabs(l.lately - l.before_that) < 10 + l.lately * 0.05) {
      REXKRNL_INFO("GECOOP net: round trip now {:.0f} ms (was {:.0f})", l.lately, l.base);
      l.base = l.base_new = l.lately;
      l.base_at = now;
      l.wait = 0;
    }
    l.before_that = l.lately;
    l.lately = 1e9;
    l.lately_at = now;
  }
  l.wait += (took - l.base - l.wait) * 0.2;
}

// Host, every frame: how often this client gets an update.
void LinkPace(State::Link& l, int player) {
  const auto now = std::chrono::steady_clock::now();
  const auto none = std::chrono::steady_clock::time_point{};
  const double oldest = l.sent.empty() ? 0 : Ms(now - l.sent.front().at);
  const double base = l.base < 1e9 ? l.base : 200;
  const bool late = l.wait > 120 || oldest > base + 500;
  if (late) {
    l.calm_since = now;
    if (now - l.changed > std::chrono::milliseconds(int(std::clamp(base + l.wait, 200.0, 1000.0)))) {
      l.interval = std::min(l.interval * 1.5, kSlowest);
      l.changed = now;
    }
  } else if (l.wait < 90 && now - l.calm_since > std::chrono::milliseconds(1500) &&
             now - l.changed > std::chrono::milliseconds(600) && l.interval > kFastest) {
    l.interval = std::max(l.interval * 0.7, kFastest);
    l.changed = now;
  }
  // The players are told once it has been so for 3 s, until it is nearly well again.
  if (l.interval < (l.slow ? 60 : 100)) l.late_since = none;
  else if (l.late_since == none) l.late_since = now;
  const bool slow = l.late_since != none && now - l.late_since > std::chrono::seconds(3);
  if (slow != l.slow) {
    l.slow = slow;
    REXKRNL_WARN("GECOOP net: player {}'s connection {} (round trip {:.0f} ms and {:.0f} ms waiting, an update every "
                 "{:.0f} ms)", player, slow ? "cannot keep up" : "keeps up again", base, std::max(l.wait, oldest - base),
                 l.interval);
  }
}

// Client: tell the host which update and events are here.
void SendGot(uint8_t* base, uint32_t number, bool need_whole) {
  uint8_t pkt[sizeof(Header) + sizeof(GotEntry)];
  const Header h = MakeHeader(base, kGot, 1);
  GotEntry e{};
  e.number = number;
  e.events = g.events_done;
  e.need_whole = need_whole;
  std::memcpy(pkt, &h, sizeof(h));
  std::memcpy(pkt + sizeof(h), &e, sizeof(e));
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
  to.sin_addr.s_addr = htonl(g.host_ip);
  SendTo(to, pkt, sizeof(pkt));
}

// Client: one packet of an update.
void ReceiveUpdate(uint8_t* base, const Header& h, const uint8_t* data, size_t size) {
  const size_t part = h.count & 0xFF, parts = h.count >> 8;
  if (size < sizeof(UpdateHead) || parts == 0 || part >= parts) return;
  UpdateHead u;
  std::memcpy(&u, data, sizeof(u));
  if (u.number <= g.newest) return;  // older than what we have
  auto& p = g.parts[u.number];
  if (p.part.empty()) p.part.resize(parts);
  if (p.part.size() != parts || !p.part[part].empty()) return;
  p.part[part].assign(data + sizeof(u), data + size);
  if (p.part[part].empty()) p.part[part].push_back(0);  // (missing bytes are read as 0)
  if (++p.have < parts) {
    while (g.parts.size() > 16) g.parts.erase(g.parts.begin());
    return;
  }
  std::vector<uint8_t> packed;
  for (const auto& b : p.part) packed.insert(packed.end(), b.begin(), b.end());
  g.parts.erase(g.parts.begin(), g.parts.upper_bound(u.number));

  std::shared_ptr<const Update> before;
  if (u.before != 0) {
    const auto it = g.updates.find(u.before);
    if (it == g.updates.end()) return SendGot(base, u.number, true);
    before = it->second;
  }
  PackList old[2] = {};
  for (int l = 0; before && l < 2; ++l) old[l] = {before->records[l].data(), before->records[l].size() / kRecordSize[l]};
  auto now = std::make_shared<Update>();
  if (!UnpackLists(packed.data(), packed.size(), old, kRecordSize, 2, 400, now->records) ||
      PackHash(now->records[1].data(), now->records[1].size(),
               PackHash(now->records[0].data(), now->records[0].size())) != u.hash) {
    ++g.rejected;
    return SendGot(base, u.number, true);
  }
  now->number = g.newest = u.number;
  now->time = u.time;
  now->frame = h.frame;
  g.guards_frame = h.frame;
  g.interval = std::clamp(double(u.interval), 10.0, 1000.0);
  g.host_slow = u.slow != 0;
  if (!g.updates.empty() && double(u.time - g.updates.rbegin()->second->time) > g.interval * 1.7 + 8)
    g.lost = std::chrono::steady_clock::now();
  const uint32_t frame = LD32(base, kLevelFrame);
  for (size_t i = 0; i < now->records[0].size() / sizeof(GuardEntry); ++i) {
    GuardEntry e;
    std::memcpy(&e, now->records[0].data() + i * sizeof(e), sizeof(e));
    if (!GuestAddrOk(e.prop)) {
      ++g.rejected;
      continue;
    }
    // Removed since (its removal overtook this update).
    if (const auto r = g.removed_at.find({e.prop, e.spawn}); r != g.removed_at.end() && r->second >= h.frame) continue;
    now->guard_at[{e.prop, e.spawn}] = i;
    g.guards[e.prop] = e;
    g.last_seen[{e.prop, e.spawn}] = frame;
  }
  // When it came, against the host's clock.
  const double offset = double(ClockMs()) - double(u.time);
  if (!g.clock_known || std::fabs(offset - g.clock_offset) > 1000) {
    g.clock_known = true;
    g.clock_offset = offset;
    g.jitter = 5;
  } else {
    g.jitter += (std::fabs(offset - g.clock_offset) - g.jitter) * 0.05;
    g.clock_offset += (offset - g.clock_offset) * 0.05;
  }
  g.updates[now->number] = now;
  // The host writes against updates it knows are here, never older ones again;
  // on a quick network that is one newer than the moment shown still needs.
  g.updates.erase(g.updates.begin(), g.updates.lower_bound(g.from ? std::min(u.before, g.from->number) : u.before));
  while (g.updates.size() > 200) g.updates.erase(g.updates.begin());
  SendGot(base, u.number, false);
}

// Client, every frame: the host's moment to show now, a little more than one
// update behind the newest, so that the next one is nearly always here. While
// updates get lost, one more behind: the one after a lost one is in time then.
void PlayFrame() {
  if (g.updates.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  const double behind = std::min(g.interval * (now - g.lost < std::chrono::seconds(8) ? 2.25 : 1.25) + 2 * g.jitter + 5, 600.0);
  const double want = double(ClockMs()) - g.clock_offset - behind;
  const double passed = Ms(now - g.play_at);
  if (g.from == nullptr || passed > 500 || std::fabs(want - g.play) > 400) g.play = want;
  else g.play += std::max(0.0, passed + std::clamp((want - g.play - passed) * 0.05, -0.3 * passed, 0.3 * passed));
  g.play_at = now;
  std::shared_ptr<const Update> a, b;
  for (const auto& [n, u] : g.updates) {
    if (double(u->time) <= g.play) a = u;
    else {
      b = u;
      break;
    }
  }
  if (!a) a = b;
  if (!b) b = a;
  g.from = a;
  g.to = b;
  g.between = a == b ? 0.f : float(std::clamp((g.play - a->time) / double(b->time - a->time), 0.0, 1.0));
  // The shots of every update whose moment has come.
  for (auto it = g.updates.upper_bound(g.played); it != g.updates.end() && it->first <= a->number; ++it) {
    const Update& u = *it->second;
    for (const auto& [key, i] : u.guard_at) {
      const GuardEntry& e = reinterpret_cast<const GuardEntry*>(u.records[0].data())[i];
      if (e.volley == 0) continue;
      auto& q = g.volleys[key];
      q.push_back({e.volley, 0, e.counters[0], e.counters[1], e.target});
      if (q.size() > 3) q.pop_front();
    }
  }
  g.played = std::max(g.played, a->number);
}

float BeFloat(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return std::bit_cast<float>(__builtin_bswap32(v));
}
void PutFloat(uint8_t* p, float f) {
  const uint32_t v = __builtin_bswap32(std::bit_cast<uint32_t>(f));
  std::memcpy(p, &v, 4);
}
// Between two values of a guest float (now `at`, then `to`). Words that are no
// floats of an ordinary size stay; angles go the short way round.
void Between(uint8_t* at, const uint8_t* to, float t, size_t words, bool angles = false) {
  for (size_t i = 0; i < words; ++i, at += 4, to += 4) {
    if (std::memcmp(at, to, 4) == 0) continue;
    const float a = BeFloat(at), b = BeFloat(to);
    const auto ordinary = [](float f) { return f == 0.f || (std::fabs(f) > 1e-9f && std::fabs(f) < 1e6f); };
    if (!ordinary(a) || !ordinary(b)) continue;
    constexpr float kPi = 3.14159265f;
    float d = b - a;
    // Past a full turn: near one end to near the other (a vehicle's data has
    // speeds and times among its angles).
    if (angles && std::fabs(a) < 7 && std::fabs(b) < 7 && std::fabs(d) > 2 * kPi - 0.6f) d += d > 0 ? -2 * kPi : 2 * kPi;
    float v = a + d * t;
    if (angles && d != b - a) v = v < 0 ? v + 2 * kPi : v >= 2 * kPi ? v - 2 * kPi : v;
    PutFloat(at, v);
  }
}
bool Near(const uint8_t* a, const uint8_t* b) {  // not moved to another place at once
  for (int i = 0; i < 3; ++i)
    if (!(std::fabs(BeFloat(a + 4 * i) - BeFloat(b + 4 * i)) < 200.f)) return false;
  return true;
}
// An animation's frame between two updates; as it is when the animation changed or
// its frame jumped. The slot: the animation, then flags and the frame for a
// model's first one, the frame at once for the second (the one it comes from:
// read at +8 like the first, its place between two frames was taken for the
// frame, and every change of movement began with a jump; 2026-12-30).
float FrameBetween(uint8_t* base, const uint8_t* at, const uint8_t* to, float t, uint32_t frame = 8) {
  const float a = BeFloat(at + frame), b = BeFloat(to + frame);
  uint32_t anim;
  std::memcpy(&anim, at, 4);
  anim = __builtin_bswap32(anim);
  if (std::memcmp(at, to, frame) != 0 || a == b || !std::isfinite(a) || !std::isfinite(b) || !GuestAddrOk(anim)) return a;
  const float length = float(LD32(base, anim + 4) >> 16);
  float d = b - a;
  if ((base[anim + 7] & 1) && length > 0 && std::fabs(d) > length / 2) d += d > 0 ? -length : length;
  if (std::fabs(d) > 30.f) return a;
  float v = a + d * t;
  if (length > 0 && v < 0) v += length;
  if (length > 0 && v >= length) v -= length;
  return v;
}

// The game works out a guard's place anew from his root data: between the places
// of the two key frames round his animation's frame (+0x34 to +0x24, facing +0x30
// to +0x20; +0x4C to +0x40 for the animation he comes from), height from the
// ground. Those belong to the update's own frame: on a frame between two updates
// they put him a key frame back every other picture, so he shook (Boris in
// Bunker 1, everyone who walks; 2026-12-30). Both ends on the place between the
// updates: it comes out as that, whatever the frame.
void RootAt(uint8_t* root) {
  const float ground = BeFloat(root + 0x04), y = BeFloat(root + 0x0C);
  if (!std::isfinite(ground) || !std::isfinite(y)) return;
  for (const uint32_t at : {0x24u, 0x34u, 0x40u, 0x4Cu}) {
    std::memcpy(root + at, root + 0x08, 12);
    PutFloat(root + at + 4, y - ground);
  }
  std::memcpy(root + 0x20, root + 0x14, 4);
  std::memcpy(root + 0x30, root + 0x14, 4);
}

void Receive(uint8_t* base) {
  std::array<uint8_t, 2048> buf;
  // A packet sent to a PC whose game has closed comes back here on Windows as an
  // error (WSAECONNRESET), one for each. Taken for "nothing more", it ended the
  // reading on the first one, nearly every frame: with 3-4 players, once one of
  // them had left, the host missed most of what the others did (2026-12-23).
  [[maybe_unused]] int errors = 0;
  for (;;) {
    sockaddr_in from{};
#ifdef _WIN32
    int len = sizeof(from);
#else
    socklen_t len = sizeof(from);
#endif
    const int n = recvfrom(g.sock, reinterpret_cast<char*>(buf.data()), int(buf.size()), 0,
                           reinterpret_cast<sockaddr*>(&from), &len);
    if (n >= 0 && REXCVAR_GET(ge_coop_test_firewall) != 0 && g.sent_to.count(AddressKey(from)) == 0) continue;
    if (n < kOldHeader) {
#ifdef _WIN32
      if (n < 0 && WSAGetLastError() != WSAEWOULDBLOCK && ++errors < 2000) continue;
#endif
      if (n < 0) return;  // nothing more (or an error: try again next frame)
      continue;
    }
    Header h{};
    std::memcpy(&h, buf.data(), std::min(size_t(n), sizeof(h)));
    if (std::memcmp(h.magic, kMagic, 4) != 0) continue;
    if (h.version != kVersion) {
      // Another release of the game: neither side takes anything from the other. The
      // host's answer to a HELLO is all that says so (the header is the same in every
      // version so far); each side then tells its player (NetNoChannel).
      if (g.host ? h.type == kHello : ntohl(from.sin_addr.s_addr) == g.host_ip) {
        if (!g.other_version)
          REXKRNL_WARN("GECOOP net: {} speaks version {}, this game {}", g.host ? "a guest" : "the host", h.version,
                       kVersion);
        g.other_version = true;
        if (g.host) {
          const Header answer = MakeHeader(base, kAck, 0);
          SendTo(from, &answer, sizeof(answer));
        }
      }
      continue;
    }
    if (n < int(sizeof(Header))) continue;
    if (h.stage != LD32(base, kStageNum)) continue;  // another stage (still loading, or old packets)
    // A client takes only the host's packets; the host takes a client's only
    // after its HELLO, and only about its own player.
    if (!g.host && (ntohl(from.sin_addr.s_addr) != g.host_ip ||
                    ntohs(from.sin_port) != uint16_t(REXCVAR_GET(ge_coop_net_port)))) {
      ++g.rejected;
      continue;
    }
    const int sender = g.host ? ClientPlayer(from) : 0;
    if (g.host && h.type != kHello && sender < 0) {
      ++g.rejected;
      continue;
    }
    // Meant for this run of the mission, not the one before (Header::run).
    if (h.type != kHello && h.echo != Run()) {
      ++g.rejected;
      continue;
    }
    // A HELLO only for a player this match has (players table), and not for
    // one another address has already joined as: anyone who could reach the
    // port could otherwise join as a player who is not in the match, or take
    // over a guest's player (fuzz test: an outsider joined as player 3).
    if (g.host && h.type == kHello) {
      const int player = h.count;
      const auto known = g.clients.find(player);
      if (player < 1 || player > 3 || LD32(base, kPlayerTable + 4 * player) == 0 ||
          (known != g.clients.end() && (known->second.sin_addr.s_addr != from.sin_addr.s_addr ||
                                        known->second.sin_port != from.sin_port))) {
        ++g.rejected;
        static int logged = 0;
        const uint32_t ip = ntohl(from.sin_addr.s_addr);
        if (logged++ < ge::coop::LogLimit(10))
          REXKRNL_WARN("GECOOP net: join as player {} from {}.{}.{}.{} refused", player, ip >> 24, (ip >> 16) & 255,
                       (ip >> 8) & 255, ip & 255);
        continue;
      }
    }
    ++g.received;
    auto& run_of = g.run_of[AddressKey(from)];
    const bool new_run = run_of != h.run;
    run_of = h.run;
    {
      auto& heard = g.heard[g.host ? (h.type == kHello ? int(h.count) : sender) : 0];
      if (!g.host && heard.first != std::chrono::steady_clock::time_point{} &&
          std::chrono::steady_clock::now() - heard.first > std::chrono::milliseconds(400))
        g.gap_frame = std::max(LD32(base, kLevelFrame), 1u);
      if (heard.second)
        REXKRNL_INFO("GECOOP net: {} heard again", g.host ? fmt::format("player {}", sender) : std::string("the host"));
      heard = {std::chrono::steady_clock::now(), false};
    }
    if (g.host && h.type == kHello) {
      const int player = h.count;
      const bool fresh = g.clients.find(player) == g.clients.end();
      g.clients[player] = from;
      if (fresh || new_run) g.links.erase(player);
      const Header ack = MakeHeader(base, kAck, 0);
      SendTo(from, &ack, sizeof(ack));
      if (fresh) {
        const uint32_t ip = ntohl(from.sin_addr.s_addr);
        REXKRNL_INFO("GECOOP net: player {} joined from {}.{}.{}.{}", player, ip >> 24, (ip >> 16) & 255,
                     (ip >> 8) & 255, ip & 255);
      }
    } else if (!g.host && h.type == kAck) {
      if (!g.acked) REXKRNL_INFO("GECOOP net: host answered");
      g.acked = true;
    } else if (g.host && h.type == kHits) {
      const size_t need = sizeof(Header) + size_t(h.count) * sizeof(HitEntry);
      if (size_t(n) < need) continue;
      for (uint16_t i = 0; i < h.count; ++i) {
        HitEntry e;
        std::memcpy(&e, buf.data() + sizeof(Header) + i * sizeof(HitEntry), sizeof(e));
        if (e.shooter != sender || (e.hitpart == kBondPart ? e.prop > 3 : !GuestAddrOk(e.prop))) {
          ++g.rejected;
          continue;
        }
        if (g.hits_seen.insert({e.shooter, e.seq}).second) g.hits_in.push_back(e);
      }
    } else if (!g.host && h.type == kRemoved) {
      const size_t need = sizeof(Header) + size_t(h.count) * sizeof(RemovedEntry);
      if (size_t(n) < need) continue;
      for (uint16_t i = 0; i < h.count; ++i) {
        RemovedEntry e;
        std::memcpy(&e, buf.data() + sizeof(Header) + i * sizeof(RemovedEntry), sizeof(e));
        if (HoldRemovals(base)) {
          if (g.removals_done.count({e.prop, e.frame}) == 0) g.removals_held.push_back(e);
        } else {
          RemoveGuard(base, e);
        }
      }
    } else if (!g.host && h.type == kEvents) {
      if (size_t(n) < sizeof(Header) + size_t(h.count) * sizeof(EventEntry) + 4) continue;
      for (uint16_t i = 0; i < h.count; ++i) {
        EventEntry e;
        std::memcpy(&e, buf.data() + sizeof(Header) + i * sizeof(EventEntry), sizeof(e));
        if (e.seq <= g.events_done || !g.events_seen.insert(e.seq).second) continue;
        // A script text the host printed more than 5 s ago (sent again after
        // the connection stopped for a while): too late to show.
        if (e.kind == kEvText && h.frame - uint32_t(e.c) > 300) continue;
        // A cry of its own hits this PC played at once; one half a second old is too late.
        if ((e.kind == kEvCry || e.kind == kEvThud) && (e.a == LocalPlayerIndex(base) || h.frame - uint32_t(e.b) > 30)) continue;
        g.events_in.push_back({e, LD32(base, kLevelFrame)});
      }
      // Every one before `oldest` is no longer sent; then those that have come.
      uint32_t oldest;
      std::memcpy(&oldest, buf.data() + sizeof(Header) + h.count * sizeof(EventEntry), 4);
      if (oldest > 0) g.events_done = std::max(g.events_done, oldest - 1);
      while (g.events_seen.count(g.events_done + 1) != 0) ++g.events_done;
    } else if (h.type == kShare) {
      if (size_t(n) < sizeof(Header) + size_t(h.count) * sizeof(ShareEntry)) continue;
      for (uint16_t i = 0; i < h.count; ++i) {
        ShareEntry e;
        std::memcpy(&e, buf.data() + sizeof(Header) + i * sizeof(ShareEntry), sizeof(e));
        // The host takes a client's own entries only; a client the host's
        // (its own or passed on), never one about its own player.
        if ((g.host && e.origin != sender) || e.origin > 3 || e.kind < kSharePickup || e.kind > kShareLimited ||
            (!g.host && int(e.origin) == LocalPlayerIndex(base))) {
          ++g.rejected;
          continue;
        }
        if (!g.share_seen.insert({e.origin, e.seq}).second) continue;
        g.share_in.push_back(e);
        if (g.host && e.kind != kShareLimited) g.share_out.push_back({e, kResends});  // pass it on to the other clients
      }
    } else if (h.type == kStuck) {
      if (size_t(n) < sizeof(Header) + size_t(h.count) * sizeof(StuckEntry)) continue;
      for (uint16_t i = 0; i < h.count; ++i) {
        StuckEntry e;
        std::memcpy(&e, buf.data() + sizeof(Header) + i * sizeof(StuckEntry), sizeof(e));
        const int thrower = int(e.id & 3);
        if (int32_t(e.id) < 0 || (g.host && thrower != sender) || (!g.host && thrower == LocalPlayerIndex(base)) ||
            (e.parent != 0 && !GuestAddrOk(e.parent)) || (e.prop != 0 && !GuestAddrOk(e.prop))) {
          ++g.rejected;
          continue;
        }
        if (g.stuck_seen.count(e.id)) continue;
        g.stuck_seen.insert(e.id);
        g.stuck_in.push_back({e, 300});
        if (g.host) g.stuck_out.push_back({e, kResends});  // pass it on to the other clients
      }
    } else if (g.host && h.type == kView) {
      if (h.count > 256 || size_t(n) < sizeof(Header) + 32 + size_t(h.count) * 4) continue;
      auto& v = g.views[sender];
      std::memcpy(v.rooms, buf.data() + sizeof(Header), 32);
      v.guards.clear();
      for (uint16_t i = 0; i < h.count; ++i) {
        uint32_t prop;
        std::memcpy(&prop, buf.data() + sizeof(Header) + 32 + 4 * i, 4);
        v.guards.insert(prop);
      }
      v.at = std::chrono::steady_clock::now();
    } else if (h.type == kTank) {
      if (size_t(n) < sizeof(Header) + sizeof(TankEntry)) continue;
      TankEntry e;
      std::memcpy(&e, buf.data() + sizeof(Header), sizeof(e));
      // The host takes a client's own; a client the host's (its own or passed on).
      if (e.origin > 3 || (g.host && e.origin != sender) || (!g.host && int(e.origin) == LocalPlayerIndex(base))) {
        ++g.rejected;
        continue;
      }
      g.tank_in = e;
      g.tank_in_valid = true;
      g.tank_in_at = std::chrono::steady_clock::now();
      if (g.host)
        for (auto& [player, addr] : g.clients)
          if (player != int(e.origin)) SendTo(addr, buf.data(), sizeof(Header) + sizeof(TankEntry));
    } else if (h.type == kIntro) {
      const int progress = std::min(int(h.count & 0xFF), 5);
      const bool skipped = (h.count & 0x100) != 0;
      if (g.host && sender >= 1 && sender <= 3) {
        g.intro_progress[sender] = progress;
        g.intro_skipped[sender] = g.intro_skipped[sender] || skipped;
      } else if (!g.host) {
        g.intro_group = progress;
        g.intro_group_skipped = g.intro_group_skipped || skipped;
      }
    } else if (!g.host && h.type == kScore) {
      if (size_t(n) < sizeof(Header) + sizeof(g.score)) continue;
      std::memcpy(&g.score, buf.data() + sizeof(Header), sizeof(g.score));
      g.score_known = true;
    } else if (!g.host && h.type == kStats) {
      if (size_t(n) < sizeof(Header) + sizeof(g.host_stats)) continue;
      std::memcpy(g.host_stats, buf.data() + sizeof(Header), sizeof(g.host_stats));
      g.stats_known = true;
    } else if (!g.host && h.type == kResult) {
      if (h.count != g.result && h.count <= 2) {
        g.result = h.count;
        REXKRNL_INFO("GECOOP net: the host says the mission is {}", h.count == 1 ? "complete" : "failed");
      }
    } else if (!g.host && h.type == kBondDamage) {
      const size_t need = sizeof(Header) + size_t(h.count) * sizeof(DamageEntry);
      if (size_t(n) < need) continue;
      for (uint16_t i = 0; i < h.count; ++i) {
        DamageEntry e;
        std::memcpy(&e, buf.data() + sizeof(Header) + i * sizeof(DamageEntry), sizeof(e));
        if (g.damage_seen.insert(e.seq).second) g.damage_in.push_back(e);
      }
    } else if (g.host && h.type == kObjReport) {
      if (size_t(n) < sizeof(Header) + sizeof(ObjReportEntry) || h.count != sender) continue;
      std::memcpy(&g.reports[h.count], buf.data() + sizeof(Header), sizeof(ObjReportEntry));
    } else if (!g.host && h.type == kGuns) {
      if (h.count > kMaxGuns || size_t(n) < sizeof(Header) + size_t(h.count) * sizeof(GunAim)) continue;
      g.gun_aims.clear();
      for (uint16_t i = 0; i < h.count; ++i) {
        GunAim e;
        std::memcpy(&e, buf.data() + sizeof(Header) + i * sizeof(GunAim), sizeof(e));
        if (e.player >= -1 && e.player < 4) g.gun_aims.push_back(e);  // the prop is only compared with this PC's guns
      }
      g.gun_frame = LD32(base, kLevelFrame);
    } else if (!g.host && h.type == kObjState) {
      if (size_t(n) < sizeof(Header) + sizeof(ObjStateEntry)) continue;
      std::memcpy(&g.obj_state, buf.data() + sizeof(Header), sizeof(ObjStateEntry));
      g.obj_known = true;
    } else if (g.host && h.type == kObjHits) {
      if (size_t(n) < sizeof(Header) + size_t(h.count) * sizeof(ObjHitEntry)) continue;
      for (uint16_t i = 0; i < h.count; ++i) {
        ObjHitEntry e;
        std::memcpy(&e, buf.data() + sizeof(Header) + i * sizeof(ObjHitEntry), sizeof(e));
        if (e.player != sender || !std::isfinite(e.damage)) {
          ++g.rejected;
          continue;
        }
        if (g.obj_hits_seen.insert({e.player, e.seq}).second) g.obj_hits_in.push_back(e);
      }
    } else if (!g.host && h.type == kObjDestroyed) {
      if (size_t(n) < sizeof(Header) + size_t(h.count) * 4) continue;
      for (uint16_t i = 0; i < h.count; ++i) {
        uint32_t prop;
        std::memcpy(&prop, buf.data() + sizeof(Header) + 4 * i, 4);
        g.host_destroyed.insert(prop);
      }
    } else if (!g.host && h.type == kGuards) {
      ReceiveUpdate(base, h, buf.data() + sizeof(Header), size_t(n) - sizeof(Header));
    } else if (g.host && h.type == kGot) {
      if (size_t(n) < sizeof(Header) + sizeof(GotEntry)) continue;
      GotEntry e;
      std::memcpy(&e, buf.data() + sizeof(Header), sizeof(e));
      if (const auto l = g.links.find(sender); l != g.links.end()) LinkAnswer(l->second, e);
    }
  }
}

// A model record (16-bit counts big-endian at +0): +2 its node data block's
// size in words (the block at +0x10); +0 0xFFFF for an object's model, which
// is a 0x20-byte record with no animation after it (a guard's model has its
// animation at +0x20). Vehicles' models are objects' models: the next record
// in the pool follows at +0x20.
uint32_t ModelDataBytes(uint8_t* base, uint32_t model) { return (LD32(base, model) & 0xFFFF) * 4; }
bool ModelHasAnim(uint8_t* base, uint32_t model) { return (LD32(base, model) >> 16) != 0xFFFF; }

uint32_t GuardModel(uint8_t* base, uint32_t prop) {
  const uint32_t chr = LD32(base, prop + 8);
  return chr != 0 ? LD32(base, chr + 28) : 0;
}

// Host: every guard as it is now (without its shots: they differ per client).
std::vector<GuardEntry> HostGuards(uint8_t* base) {
  std::vector<GuardEntry> all;
  uint32_t prop = LD32(base, kPropList);
  for (int n = 0; prop != 0 && n < 1000; ++n, prop = LD32(base, prop + 40)) {
    if (base[prop] != 3) continue;  // chr
    const uint32_t model = GuardModel(base, prop);
    const uint32_t root = model != 0 ? LD32(base, model + 0x10) : 0;
    if (root == 0) continue;
    GuardEntry e;
    e.prop = prop;
    const auto sp = g.spawn_of.find(prop);
    e.spawn = sp != g.spawn_of.end() ? sp->second : 0;
    std::memcpy(e.pos, base + prop + 0x0C, 12);
    std::memcpy(e.stan, base + prop + 0x18, 4);
    std::memcpy(e.rooms, base + prop + 0x30, 8);
    std::memcpy(e.root, base + root, kRootDataSize);
    std::memcpy(e.anim, base + model + kAnimOffset, kAnimSize);
    const uint32_t chr = LD32(base, prop + 8);
    e.action = base[chr + 7];
    e.fade = base[chr + 0x0C];
    std::memcpy(e.damage, base + chr + 0xFC, 8);
    std::memcpy(e.aim, base + chr + 0x4C, 8);
    e.action_anim = LD32(base, chr + 0x2C);
    if (e.action == kScriptAnim)
      e.action_anim = (e.action_anim != 0 ? kAnimMoves : 0) | (LD32(base, chr + 0x3C) != 0 ? kAnimStays : 0);
    e.body = base[chr + 15];
    e.head = base[chr + 6];
    e.chrflags = LD32(base, chr + 0x14);
    std::memcpy(e.ground, base + chr + 0xA4, sizeof(e.ground));
    std::memcpy(e.shade, base + chr + 0xF4, sizeof(e.shade));
    e.number = base[chr] == 0 ? base[chr + 1] : kNoNumber;
    e.volley = 0;
    e.fire = 0;
    e.counters[0] = base[chr + 4];
    e.counters[1] = base[chr + 5];
    e.target = 0xFF;
    all.push_back(e);
  }
  return all;
}

// Host: the vehicles and aircraft.
std::vector<VehicleEntry> HostVehicles(uint8_t* base) {
  std::vector<VehicleEntry> cars;
  uint32_t prop = LD32(base, kPropList);
  for (int n = 0; prop != 0 && n < 4000; ++n, prop = LD32(base, prop + 40)) {
    if (base[prop] != 1) continue;
    const uint32_t obj = LD32(base, prop + 8);
    if (obj == 0 || (base[obj + 3] != 39 && base[obj + 3] != 40)) continue;
    VehicleEntry e{};
    e.prop = prop;
    e.type = base[obj + 3];
    std::memcpy(e.pos, base + prop + 0x0C, 12);
    std::memcpy(e.stan, base + prop + 0x18, 4);
    std::memcpy(e.rooms, base + prop + 0x30, 8);
    std::memcpy(e.mtx, base + obj + 0x18, 64);
    std::memcpy(e.rpos, base + obj + 0x58, 12);
    std::memcpy(e.tail, base + obj + kVehicleTail, e.type == 39 ? kVehicleTailSize : kAircraftTailSize);
    std::memcpy(e.flags2, base + obj + 0x0C, 4);
    // Its model's node data (wheels, rotors), as much as there is, and an
    // animation only if the model has one: copying 0x9C bytes from +0x20 of
    // a vehicle's 0x20-byte model sent the next models in the pool, and the
    // clients wrote them over their own (a guard's hat was freed that way on
    // Dam when the host's was, and the guard's removal then crashed there).
    const uint32_t model = LD32(base, obj + 0x14);
    const uint32_t root = model != 0 ? LD32(base, model + 0x10) : 0;
    if (root != 0) {
      e.has_model = 1;
      std::memcpy(e.root, base + root, std::min(kRootDataSize, ModelDataBytes(base, model)));
      if (ModelHasAnim(base, model)) {
        e.has_model |= 2;
        std::memcpy(e.anim, base + model + kAnimOffset, kAnimSize);
      }
    }
    cars.push_back(e);
  }
  return cars;
}

// Host: an update to each client whose turn it is.
void HostSendUpdates(uint8_t* base) {
  const auto now = std::chrono::steady_clock::now();
  const uint32_t frame = LD32(base, kLevelFrame);
  std::vector<GuardEntry> guards;
  std::vector<VehicleEntry> cars;
  bool made = false;
  for (auto& [player, addr] : g.clients) {
    auto& l = g.links[player];
    for (const auto& [prop, f] : g.fire_now) {
      State::Volley& v = l.fire[prop];
      if (v.frames == 0) v.first = frame;
      const uint32_t at = frame - v.first;
      if (at >= uint32_t(kVolley)) continue;
      const uint16_t hands = uint16_t((f.bits & 8 ? 1 : 0) | (f.bits & 4 ? 2 : 0));
      if ((hands & 1) && !(v.frames & 0x5555)) v.c0 = f.c0;
      if ((hands & 2) && !(v.frames & 0xAAAA)) v.c1 = f.c1;
      v.frames |= uint16_t(hands << 2 * at);
      v.target = f.target;
    }
    LinkPace(l, player);
    if (now < l.next) continue;
    // Nothing answered yet, or for a second: an update now and then until it is.
    double interval = l.interval;
    if (l.answered == std::chrono::steady_clock::time_point{}) interval = 150;
    else if (now - l.answered > std::chrono::seconds(1)) interval = kSlowest;
    l.next += std::chrono::microseconds(int64_t(interval * 1000));
    if (l.next < now) l.next = now + std::chrono::microseconds(int64_t(interval * 500));
    if (!made) {
      guards = HostGuards(base);
      cars = HostVehicles(base);
      made = true;
    }
    auto u = std::make_shared<Update>();
    u->number = g.next_update++;
    u->time = ClockMs();
    const auto* gb = reinterpret_cast<const uint8_t*>(guards.data());
    const auto* cb = reinterpret_cast<const uint8_t*>(cars.data());
    u->records[0].assign(gb, gb + guards.size() * sizeof(GuardEntry));
    u->records[1].assign(cb, cb + cars.size() * sizeof(VehicleEntry));
    for (size_t i = 0; !l.fire.empty() && i < guards.size(); ++i) {
      const auto f = l.fire.find(guards[i].prop);
      if (f == l.fire.end()) continue;
      auto& e = reinterpret_cast<GuardEntry*>(u->records[0].data())[i];
      e.volley = f->second.frames;
      e.counters[0] = f->second.c0;
      e.counters[1] = f->second.c1;
      e.target = f->second.target;
    }
    l.fire.clear();
    PackList is[2], was[2] = {};
    for (int k = 0; k < 2; ++k) {
      is[k] = {u->records[k].data(), u->records[k].size() / kRecordSize[k]};
      if (l.before) was[k] = {l.before->records[k].data(), l.before->records[k].size() / kRecordSize[k]};
    }
    const std::vector<uint8_t> packed = PackLists(is, was, kRecordSize, 2);
    UpdateHead head{};
    head.number = u->number;
    head.before = l.before ? l.before->number : 0;
    head.time = u->time;
    head.hash = PackHash(u->records[1].data(), u->records[1].size(),
                         PackHash(u->records[0].data(), u->records[0].size()));
    head.interval = uint16_t(interval);
    head.slow = l.slow;
    const size_t parts = std::max<size_t>(1, (packed.size() + kPartSize - 1) / kPartSize);
    if (parts > 255) continue;
    for (size_t k = 0; k < parts; ++k) {
      const size_t at = k * kPartSize, size = std::min(kPartSize, packed.size() - at);
      uint8_t pkt[sizeof(Header) + sizeof(UpdateHead) + kPartSize];
      const Header h = MakeHeader(base, kGuards, uint16_t(k | parts << 8));
      std::memcpy(pkt, &h, sizeof(h));
      std::memcpy(pkt + sizeof(h), &head, sizeof(head));
      if (size != 0) std::memcpy(pkt + sizeof(h) + sizeof(head), packed.data() + at, size);
      SendTo(addr, pkt, sizeof(h) + sizeof(head) + size);
    }
    l.sent.push_back({std::move(u), now});
    while (l.sent.size() > 100) l.sent.pop_front();
  }
  g.fire_now.clear();
}

void HostSend(uint8_t* base) {
  if (g.clients.empty()) {
    g.fire_now.clear();
    return;
  }
  HostSendUpdates(base);
  // Guards removed in the last 20 seconds, every 10 frames: UDP may drop
  // some, and a connection can stop for a few seconds (a 5 s stop of the
  // host's sends left a dead guard's body on the guest with 3 seconds).
  const uint32_t frame = LD32(base, kLevelFrame);
  g.removed.erase(std::remove_if(g.removed.begin(), g.removed.end(),
                                 [&](const RemovedEntry& r) { return frame - r.frame > kResendFrames; }),
                  g.removed.end());
  if (!g.removed.empty() && (frame % 10 == 0 || g.removed_new)) {
    for (size_t first = 0; first < g.removed.size(); first += 100) {
      const size_t count = std::min<size_t>(g.removed.size() - first, 100);
      std::vector<uint8_t> pkt(sizeof(Header) + count * sizeof(RemovedEntry));
      const Header h = MakeHeader(base, kRemoved, uint16_t(count));
      std::memcpy(pkt.data(), &h, sizeof(h));
      std::memcpy(pkt.data() + sizeof(h), g.removed.data() + first, count * sizeof(RemovedEntry));
      for (auto& [player, addr] : g.clients) SendTo(addr, pkt.data(), pkt.size());
    }
  }
  g.removed_new = false;
  // Guard events of the last 20 seconds: at once when there is a new one, and
  // every 10 frames until the client has them (GotEntry::events).
  g.events_out.erase(std::remove_if(g.events_out.begin(), g.events_out.end(),
                                    [&](const auto& ev) { return frame - ev.second > kResendFrames; }),
                     g.events_out.end());
  if (!g.events_out.empty() && (g.events_new || frame % 10 == 0)) {
    const uint32_t oldest = g.events_out.front().first.seq;
    for (auto& [player, addr] : g.clients) {
      std::vector<EventEntry> mine;
      for (const auto& ev : g.events_out)
        if (ev.first.seq > g.links[player].events) mine.push_back(ev.first);
      for (size_t first = 0; first < mine.size(); first += 40) {
        const size_t count = std::min<size_t>(40, mine.size() - first);
        std::vector<uint8_t> pkt(sizeof(Header) + count * sizeof(EventEntry) + 4);
        const Header h = MakeHeader(base, kEvents, uint16_t(count));
        std::memcpy(pkt.data(), &h, sizeof(h));
        std::memcpy(pkt.data() + sizeof(h), &mine[first], count * sizeof(EventEntry));
        std::memcpy(pkt.data() + sizeof(h) + count * sizeof(EventEntry), &oldest, 4);
        SendTo(addr, pkt.data(), pkt.size());
      }
    }
  }
  g.events_new = false;
  // The mission's end: every frame for 2 seconds once decided, then every 10th
  // (the level's frame counter stops at the end screen).
  if (g.result != 0 && (g.result_sends++ < 120 || g.result_sends % 10 == 0)) {
    const Header h = MakeHeader(base, kResult, uint16_t(g.result));
    for (auto& [player, addr] : g.clients) SendTo(addr, &h, sizeof(h));
    if (g.result <= 2) g.result_packet.assign(reinterpret_cast<const uint8_t*>(&h), reinterpret_cast<const uint8_t*>(&h + 1));
    std::vector<uint8_t> pkt(sizeof(Header) + sizeof(g.host_stats));
    const Header hs = MakeHeader(base, kStats, 4);
    std::memcpy(pkt.data(), &hs, sizeof(hs));
    std::memcpy(pkt.data() + sizeof(hs), base + kPlayerDataBase, sizeof(g.host_stats));
    for (int i = 1; i < 4; ++i) {
      const uint32_t kills = __builtin_bswap32(BondKills(i));  // word 7
      std::memcpy(pkt.data() + sizeof(hs) + 112 * i + 28, &kills, 4);
    }
    g.stats_packet = pkt;
    for (auto& [player, addr] : g.clients) SendTo(addr, pkt.data(), pkt.size());
  }
}

// Host: apply a client's hit with the game's damage function, the shooter as
// the current player (damage scaling, stats and kill credit go to them).
void HostApplyHit(PPCContext& frame_ctx, uint8_t* base, const HitEntry& hit) {
  const uint32_t prop = hit.prop;
  if (hit.hitpart == kBondPart) {  // friendly fire
    if (!FriendlyFire() || prop > 3 || prop == hit.shooter) return;
    float v[3];
    std::memcpy(v, hit.vec, sizeof(v));
    if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]) || v[0] <= 0.f) return;
    NetBondShot(base, int(prop), v[0], v[1], v[2]);
    return;
  }
  if (prop < 0x82000000u || prop >= 0x84000000u || base[prop] != 3) return;
  const auto sp = g.spawn_of.find(prop);
  if ((sp != g.spawn_of.end() ? sp->second : 0u) != hit.spawn) return;  // another guard there now
  const uint32_t chr = LD32(base, prop + 8);
  if (chr == 0 || LD32(base, chr + 28) == 0) return;  // already removed
  if (hit.shooter >= 4 || LD32(base, kPlayerTable + 4 * hit.shooter) == 0) return;
  GuestFrame frame(frame_ctx);
  PPCContext& ctx = frame_ctx;
  const uint32_t args = frame.args;
  std::memcpy(base + args, hit.vec, 12);
  const uint32_t saved_player = LD32(base, kCurrentPlayerIndex);
  ctx.r3.u64 = hit.shooter;
  sub_820C9B40(ctx, base);  // current player = the shooter
  ctx.r3.u64 = chr;
  ctx.r4.s64 = hit.hitpart;
  ctx.r5.u64 = hit.has_vec ? args : 0;
  ctx.r6.s64 = hit.weapon;
  ctx.r7.s64 = hit.isplayer;
  if (hit.hitpart == kBlastPart) {  // that client plays no cry of its own for a blast
    ctx.r4.u64 = args;
    ctx.f1.f64 = double(hit.weapon) / 1000.0;
    ctx.r6.s64 = 1;
    sub_82129610(ctx, base);
  } else {
    g_hit_shooter = hit.shooter;
    sub_82128FA8(ctx, base);
    g_hit_shooter = -1;
  }
  ctx.r3.u64 = saved_player;
  sub_820C9B40(ctx, base);
  ++g.hits_applied;
}

// Host: send the damage waiting for each client (one packet per client).
void HostSendDamage(uint8_t* base) {
  if (g.damage_out.empty()) return;
  for (auto& [player, addr] : g.clients) {
    std::vector<DamageEntry> mine;
    for (const auto& d : g.damage_out)
      if (d.e.player == player) mine.push_back(d.e);
    if (mine.empty()) continue;
    std::vector<uint8_t> pkt(sizeof(Header) + mine.size() * sizeof(DamageEntry));
    const Header h = MakeHeader(base, kBondDamage, uint16_t(mine.size()));
    std::memcpy(pkt.data(), &h, sizeof(h));
    std::memcpy(pkt.data() + sizeof(h), mine.data(), mine.size() * sizeof(DamageEntry));
    SendTo(addr, pkt.data(), pkt.size());
  }
  for (auto& d : g.damage_out) --d.sends_left;
  g.damage_out.erase(std::remove_if(g.damage_out.begin(), g.damage_out.end(),
                                    [](const State::PendingDamage& d) { return d.sends_left <= 0; }),
                     g.damage_out.end());
}

// Host: the players' guard kills and deaths, twice a second and at a change.
// A client with an older version leaves the packet alone.
void HostSendScore(uint8_t* base) {
  ScoreEntry now{};
  for (int i = 0; i < 4; ++i) {
    now.kills[i] = uint16_t(std::min(BondKills(i), 65535u));
    now.deaths[i] = uint16_t(std::min(BondDeaths(i), 65535u));
  }
  const uint32_t frame = LD32(base, kLevelFrame);
  if (std::memcmp(&now, &g.score, sizeof(now)) == 0 && frame - g.score_sent_at < 30) return;
  g.score = now;
  g.score_sent_at = frame;
  uint8_t pkt[sizeof(Header) + sizeof(now)];
  const Header h = MakeHeader(base, kScore, 1);
  std::memcpy(pkt, &h, sizeof(h));
  std::memcpy(pkt + sizeof(h), &now, sizeof(now));
  for (auto& [player, addr] : g.clients) SendTo(addr, pkt, sizeof(pkt));
}

// Client: a guard on the host hit this PC's Bond. Apply it with the game's own
// damage function (armour, difficulty, hit flash, death all follow from it),
// this PC's player as the current one.
void ClientApplyDamage(PPCContext& frame_ctx, uint8_t* base, const DamageEntry& d) {
  const int me = LocalPlayerIndex(base);
  if (me < 0 || me != d.player) return;
  GuestFrame frame(frame_ctx);
  PPCContext& ctx = frame_ctx;
  const uint32_t saved_player = LD32(base, kCurrentPlayerIndex);
  ctx.r3.u64 = uint32_t(me);
  sub_820C9B40(ctx, base);
  ctx.f1.f64 = d.amount;
  ctx.f2.f64 = d.dir1;
  ctx.f3.f64 = d.dir2;
  ctx.r6.s64 = d.credited;
  ctx.r7.s64 = d.kind;
  sub_820BED38(ctx, base);
  ctx.r3.u64 = saved_player;
  sub_820C9B40(ctx, base);
  ++g.damage_applied;
}

float LDF(uint8_t* b, uint32_t ga) {
  const uint32_t v = LD32(b, ga);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

// Tests only (ge_coop_test_hit): this PC's Bond hits the nearest living guard
// through sub_82128FA8 (hit part 1, weapon 4), as a bullet that hit would.
// On a client that goes to the host like a real hit; on the host it applies.
void TestHit(PPCContext& frame_ctx, uint8_t* base) {
  const int left = REXCVAR_GET(ge_coop_test_hit);
  if (left <= 0 || LD32(base, kLevelFrame) % 60 != 0) return;
  REXCVAR_SET(ge_coop_test_hit, left - 1);
  const int me = LocalPlayerIndex(base);
  const uint32_t player = me >= 0 ? LD32(base, kPlayerTable + 4 * me) : 0;
  const uint32_t bond = player != 0 ? LD32(base, player + 428) : 0;
  if (bond == 0) return;
  const float bx = LDF(base, bond + 12), by = LDF(base, bond + 16), bz = LDF(base, bond + 20);
  const bool hat = REXCVAR_GET(ge_coop_test_hit_hat);
  uint32_t best = 0;
  float best_d = 1e30f;
  uint32_t prop = LD32(base, kPropList);
  for (int n = 0; prop != 0 && n < 1000; ++n, prop = LD32(base, prop + 40)) {
    if (base[prop] != 3) continue;
    const uint32_t chr = LD32(base, prop + 8);
    if (chr == 0 || LD32(base, chr + 28) == 0 || base[chr + 7] == 4 || base[chr + 7] == 5) continue;
    if (hat && LD32(base, chr + 472) == 0) continue;
    const float dx = LDF(base, prop + 12) - bx, dz = LDF(base, prop + 20) - bz;
    const float d = dx * dx + dz * dz;
    if (d < best_d) best_d = d, best = prop;
  }
  if (best == 0) return;
  const uint32_t chr = LD32(base, best + 8);
  float v[3] = {LDF(base, best + 12) - bx, LDF(base, best + 16) - by, LDF(base, best + 20) - bz};
  const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  GuestFrame frame(frame_ctx);
  PPCContext& ctx = frame_ctx;
  const uint32_t args = frame.args;
  for (int i = 0; i < 3; ++i) {
    const float f = len > 0 ? v[i] / len : 0.f;
    uint32_t u;
    std::memcpy(&u, &f, 4);
    u = __builtin_bswap32(u);
    std::memcpy(base + args + 4 * i, &u, 4);
  }
  REXKRNL_INFO("GECOOP test: player {} hits guard {:08X} ({:.0f} away), {} more", me, best, std::sqrt(best_d), left - 1);
  const uint32_t saved_player = LD32(base, kCurrentPlayerIndex);
  ctx.r3.u64 = uint32_t(me);
  sub_820C9B40(ctx, base);
  ctx.r3.u64 = chr;
  ctx.r4.s64 = hat ? 110 : 1;  // the part hit
  ctx.r5.u64 = args;
  ctx.r6.s64 = 4;
  ctx.r7.s64 = 1;
  sub_82128FA8(ctx, base);
  ctx.r3.u64 = saved_player;
  sub_820C9B40(ctx, base);
}

// Tests only (ge_coop_test_spawn, host): copy the living guard nearest this
// PC's Bond as the AI's clone command does: chrSpawnAtCoord (sub_821272D0: r3
// body, r4 head, r5 position, r6 floor tile, f1 facing, r8 AI list, r9 flags;
// 0x10 lets it appear in view), then its gun (chrGiveWeapon: the gun object's
// model +4 and weapon number +0x80) and hat (hatCreateForChr).
void TestSpawn(PPCContext& frame_ctx, uint8_t* base) {
  const int left = REXCVAR_GET(ge_coop_test_spawn);
  if (left <= 0 || LD32(base, kLevelFrame) % 60 != 30) return;
  REXCVAR_SET(ge_coop_test_spawn, left - 1);
  const int me = LocalPlayerIndex(base);
  const uint32_t player = me >= 0 ? LD32(base, kPlayerTable + 4 * me) : 0;
  const uint32_t bond = player != 0 ? LD32(base, player + 428) : 0;
  if (bond == 0) return;
  uint32_t best = 0;
  float best_d = 1e30f;
  uint32_t prop = LD32(base, kPropList);
  for (int n = 0; prop != 0 && n < 1000; ++n, prop = LD32(base, prop + 40)) {
    if (base[prop] != 3) continue;
    const uint32_t chr = LD32(base, prop + 8);
    if (chr == 0 || LD32(base, chr + 28) == 0 || base[chr + 7] == 4 || base[chr + 7] == 5) continue;
    const float dx = LDF(base, prop + 12) - LDF(base, bond + 12), dz = LDF(base, prop + 20) - LDF(base, bond + 20);
    if (dx * dx + dz * dz < best_d) best_d = dx * dx + dz * dz, best = prop;
  }
  if (best == 0) return;
  const uint32_t src = LD32(base, best + 8);
  GuestFrame frame(frame_ctx);
  PPCContext& ctx = frame_ctx;
  const uint32_t at_prop = REXCVAR_GET(ge_coop_test_spawn_at_bond) ? bond : best;
  std::memcpy(base + frame.args, base + at_prop + 12, 12);
  ctx.r3.s64 = int8_t(base[src + 15]);
  ctx.r4.s64 = int8_t(base[src + 6]);
  ctx.r5.u64 = frame.args;
  ctx.r6.u64 = LD32(base, at_prop + 0x18);
  ctx.f1.f64 = 0.0;
  ctx.r7.u64 = 0;
  // The AI list: the first copied guard's, kept for the level. A guard's
  // current list (chr+260) can be one it only runs for a while (after being
  // shot): its return command then jumps to the clone's empty return list,
  // and the AI reads address 0 (a crash of this test only: the game's clone
  // commands name their list).
  static uint32_t test_list = 0, test_frame = 0;
  if (LD32(base, kLevelFrame) < test_frame) test_list = 0;
  test_frame = LD32(base, kLevelFrame);
  if (test_list == 0) test_list = LD32(base, src + 260);
  ctx.r8.u64 = test_list;
  ctx.r9.u64 = REXCVAR_GET(ge_coop_test_spawn_unseen) ? 0 : 0x10;
  sub_821272D0(ctx, base);
  const uint32_t made = ctx.r3.u32;
  REXKRNL_INFO("GECOOP test: copy of guard {:08X} (body {}) made at {:08X}, {} more", best, base[src + 15], made,
               left - 1);
  if (made == 0) return;
  const uint32_t clone = LD32(base, made + 8);
  for (const uint32_t at : {352u, 356u}) {
    const uint32_t gun = LD32(base, src + at);
    const uint32_t obj = gun != 0 ? LD32(base, gun + 8) : 0;
    if (obj == 0) continue;
    ctx.r3.u64 = clone;
    ctx.r4.s64 = int16_t(base[obj + 4] << 8 | base[obj + 5]);
    ctx.r5.s64 = base[obj + 0x80];
    ctx.r6.u64 = at == 356 ? 0x10000000u : 0u;
    sub_820E2FF8(ctx, base);
  }
  const uint32_t hat = LD32(base, src + 472);
  const uint32_t hat_obj = hat != 0 ? LD32(base, hat + 8) : 0;
  if (hat_obj != 0) {
    ctx.r3.u64 = clone;
    ctx.r4.s64 = int16_t(base[hat_obj + 4] << 8 | base[hat_obj + 5]);
    ctx.r5.u64 = 0;
    sub_820E3EA0(ctx, base);
  }
}

void ClientSendHits(uint8_t* base) {
  if (g.hits_out.empty()) return;
  std::vector<uint8_t> pkt(sizeof(Header) + g.hits_out.size() * sizeof(HitEntry));
  const Header h = MakeHeader(base, kHits, uint16_t(g.hits_out.size()));
  std::memcpy(pkt.data(), &h, sizeof(h));
  for (size_t i = 0; i < g.hits_out.size(); ++i)
    std::memcpy(pkt.data() + sizeof(h) + i * sizeof(HitEntry), &g.hits_out[i].e, sizeof(HitEntry));
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
  to.sin_addr.s_addr = htonl(g.host_ip);
  SendTo(to, pkt.data(), pkt.size());
  for (auto& p : g.hits_out) --p.sends_left;
  g.hits_out.erase(std::remove_if(g.hits_out.begin(), g.hits_out.end(),
                                  [](const State::PendingHit& p) { return p.sends_left <= 0; }),
                   g.hits_out.end());
}

// The objective records' flag words and mission items (static setup data, the
// same on every PC), in record order.
void BuildObjTable(PPCContext& frame_ctx, uint8_t* base) {
  g.obj = ObjTable{};
  g.obj.built = true;
  GuestFrame frame(frame_ctx);
  PPCContext& ctx = frame_ctx;
  uint32_t completes = 0, fails = 0;
  for (uint32_t i = 0; i < 10; ++i) {
    uint32_t rec = LD32(base, kObjectivePtrs + 4 * i);
    for (int step = 0; rec != 0 && step < 64; ++step) {
      const uint8_t type = base[rec + 3];
      if (type == 24) break;  // END
      if (type == 26) completes |= LD32(base, rec + 4);  // complete when these flags are set
      if (type == 27) fails |= LD32(base, rec + 4);      // fail when these flags are set
      if (type == 30 || type == 32) g.obj.flags.push_back(rec + 8);  // photograph, enter room
      if (type == 33) g.obj.flags.push_back(rec + 12);               // deposit in room
      if (type == 28 || type == 29) {                                 // collect, deposit
        ctx.r3.u64 = LD32(base, rec + 4);
        sub_820CBF58(ctx, base);  // the object with this tag
        g.obj.items.push_back(ctx.r3.u32 != 0 ? LD32(base, ctx.r3.u32 + 16) : 0);
      }
      ctx.r3.u64 = rec;
      sub_820D0010(ctx, base);  // the record's size in words
      const uint32_t words = ctx.r3.u32;
      if (words == 0 || words > 256) break;
      rec += 4 * words;
    }
  }
  g.obj.script_ok = completes & ~fails;
  REXKRNL_INFO("GECOOP objectives: {} objectives, {} room/photo/deposit flags, {} mission items, script flags a "
               "client may set {:08X}",
               int32_t(LD32(base, kObjectiveMaxIndex)) + 1, g.obj.flags.size(), g.obj.items.size(), g.obj.script_ok);
}

bool InventoryHas(uint8_t* base, uint32_t player, uint32_t prop) {
  if (player == 0 || prop == 0) return false;
  const uint32_t head = LD32(base, player + kInventory);
  uint32_t e = head;
  for (int n = 0; e != 0 && n < 200; ++n) {
    if (LD32(base, e) == 2 && LD32(base, e + 4) == prop) return true;
    e = LD32(base, e + 12);
    if (e == head) break;
  }
  return false;
}

uint32_t LocalObjFlags(uint8_t* base) {
  uint32_t bits = 0;
  for (size_t k = 0; k < g.obj.flags.size() && k < 32; ++k)
    if (LD32(base, g.obj.flags[k]) != 0) bits |= 1u << k;
  return bits;
}

void SetObjFlags(uint8_t* base, uint32_t bits) {
  for (size_t k = 0; k < g.obj.flags.size() && k < 32; ++k) {
    if (!(bits & (1u << k)) || LD32(base, g.obj.flags[k]) != 0) continue;
    const uint32_t one = __builtin_bswap32(1u);
    std::memcpy(base + g.obj.flags[k], &one, 4);
  }
}

// Client: tell the host what this PC's Bond did for the objectives.
void ClientSendObjectives(uint8_t* base) {
  const int me = LocalPlayerIndex(base);
  const uint32_t player = me >= 0 ? LD32(base, kPlayerTable + 4 * me) : 0;
  if (player == 0) return;
  ObjReportEntry r{};
  r.flags = LocalObjFlags(base);
  for (size_t k = 0; k < g.obj.items.size() && k < 32; ++k)
    if (InventoryHas(base, player, g.obj.items[k])) r.held |= 1u << k;
  r.key = LD32(base, player + kKeyAnalyzer) != 0;
  r.script_set = g.script_pending;
  r.left = g.level_left ? 1 : 0;
  r.alarm = g.alarm_ask ? 1 : 0;
  std::array<uint8_t, sizeof(Header) + sizeof(ObjReportEntry)> pkt;
  const Header h = MakeHeader(base, kObjReport, uint16_t(me));
  std::memcpy(pkt.data(), &h, sizeof(h));
  std::memcpy(pkt.data() + sizeof(h), &r, sizeof(r));
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
  to.sin_addr.s_addr = htonl(g.host_ip);
  SendTo(to, pkt.data(), pkt.size());
}

// Client: take the host's objective state (flags and level script flags).
// The level's own scripts run on every PC, but the host's flags are the ones
// that count: a flag this PC's scripts set since the host's were last written
// here (the script saw this PC's Bond do something the host never sees, such
// as a gadget it threw landing on the right object) is kept here and sent to
// the host until the host's flags have it. Only flags an objective completes
// on: the rest (a fail, a script's own progress) are the host's to decide. A
// client's scripts see guards that only the host makes and runs (Facility's
// Dr. Doak, spawned by the host: the client's own spawn is refused, so its
// script took him for dead and failed his objective for everyone).
void ClientApplyObjectives(uint8_t* base) {
  if (!g.obj_known) return;
  const ObjStateEntry& e = g.obj_state;
  if (const uint32_t mine = LD32(base, kStageFlags) & ~g.script_written & ~g.script_pending & g.obj.script_ok) {
    g.script_pending |= mine;
    REXKRNL_INFO("GECOOP objectives: this PC's level script set flags {:08X}; sent to the host", mine);
  }
  g.script_pending &= ~e.stage_flags;
  if (e.flags != g.obj_logged_flags || e.stage_flags != g.obj_logged_stage_flags ||
      std::memcmp(e.status, g.obj_logged_status, 10) != 0) {
    std::string st;
    for (int i = 0; i < e.count && i < 10; ++i) st += char('0' + e.status[i]);
    REXKRNL_INFO("GECOOP objectives from the host: status {}, script flags {:08X}, room/photo flags {:X}", st,
                 e.stage_flags, e.flags);
    g.obj_logged_flags = e.flags;
    g.obj_logged_stage_flags = e.stage_flags;
    std::memcpy(g.obj_logged_status, e.status, 10);
  }
  g.script_written = g.obj_state.stage_flags | g.script_pending;
  const uint32_t be = __builtin_bswap32(g.script_written);
  std::memcpy(base + kStageFlags, &be, 4);
  SetObjFlags(base, g.obj_state.flags);
}

// Client: ring the alarm when the host's rings. Guards press the buttons on
// the host only, so a client heard no siren, and scripts that wait for the
// alarm (Bunker 1's music) never went on there. A Bond's press of a button is
// used on every PC by itself (kShareSwitch); one second is left for it.
void ClientAlarm(PPCContext& ctx, uint8_t* base) {
  if (!g.obj_known || g.obj_state.alarm == 0) return;
  const bool here = int32_t(LD32(base, kAlarmTimer)) > 0, there = g.obj_state.alarm == 2;
  const auto now = std::chrono::steady_clock::now();
  if (here == there) {
    g.alarm_host = g.obj_state.alarm;
    g.alarm_differs = {};
    g.alarm_ask = false;
    return;
  }
  if (g.alarm_differs == std::chrono::steady_clock::time_point{}) g.alarm_differs = now;
  const bool changed = g.obj_state.alarm != g.alarm_host;
  // (An alarm that stops by itself after 30 s may do so here a moment earlier.)
  if (!changed && now - g.alarm_differs < std::chrono::seconds(there ? 3 : 1)) return;
  if (here && !changed) {
    if (!g.alarm_ask) REXKRNL_INFO("GECOOP alarm: rings on this PC only; the host is asked to start it");
    g.alarm_ask = true;
    return;
  }
  GuestFrame frame(ctx);
  if (there) sub_820DF4E0(ctx, base);
  else sub_820DF548(ctx, base);
  g.alarm_host = g.obj_state.alarm;
  g.alarm_differs = {};
  g.alarm_ask = false;
  REXKRNL_INFO("GECOOP alarm: {} here, as on the host", there ? "rings" : "silent");
}

// Host: fold the clients' reports in, work out every objective and send it all.
void HostObjectives(PPCContext& frame_ctx, uint8_t* base) {
  g.remote_held.clear();
  g.remote_key = false;
  for (auto& [player, r] : g.reports) {
    SetObjFlags(base, r.flags);
    // Level script flags that client's scripts set (each report's once).
    if (const uint32_t add = r.script_set & ~LD32(base, kStageFlags) & g.obj.script_ok) {
      const uint32_t be = __builtin_bswap32(LD32(base, kStageFlags) | add);
      std::memcpy(base + kStageFlags, &be, 4);
      REXKRNL_INFO("GECOOP objectives: player {}'s level script set flags {:08X}; set here too", player, add);
    }
    r.script_set = 0;
    if (r.alarm && int32_t(LD32(base, kAlarmTimer)) <= 0) {
      GuestFrame frame(frame_ctx);
      sub_820DF4E0(frame_ctx, base);
      REXKRNL_INFO("GECOOP alarm: player {} set it off; rings here too", player);
    }
    r.alarm = 0;
    if (r.left && player >= 0 && player < 4) g.level_left_from[player] = true;
    if (r.left && g.level_left_by < 0) {
      g.level_left_by = player;
      REXKRNL_INFO("GECOOP objectives: player {}'s game asked for the level's end", player);
    }
    for (size_t k = 0; k < g.obj.items.size() && k < 32; ++k)
      if ((r.held & (1u << k)) && g.obj.items[k] != 0) g.remote_held.insert(g.obj.items[k]);
    g.remote_key = g.remote_key || r.key;
  }
  ObjStateEntry e{};
  e.stage_flags = LD32(base, kStageFlags);
  e.flags = LocalObjFlags(base);
  const int32_t count = std::clamp(int32_t(LD32(base, kObjectiveMaxIndex)) + 1, 0, 10);
  e.count = uint8_t(count);
  e.alarm = int32_t(LD32(base, kAlarmTimer)) > 0 ? 2 : 1;
  {
    GuestFrame frame(frame_ctx);
    PPCContext& ctx = frame_ctx;
    for (int32_t i = 0; i < count; ++i) {
      ctx.r3.u64 = uint32_t(i);
      sub_820CC0D0(ctx, base);  // the objective's status (the co-op override: every Bond counts)
      e.status[i] = uint8_t(ctx.r3.u32);
    }
  }
  if (e.flags != g.obj_logged_flags || e.stage_flags != g.obj_logged_stage_flags ||
      std::memcmp(e.status, g.obj_logged_status, 10) != 0) {
    std::string st;
    for (int32_t i = 0; i < count; ++i) st += char('0' + e.status[i]);
    REXKRNL_INFO("GECOOP objectives: status {} (0 to do, 1 done, 2 failed), script flags {:08X}, room/photo flags {:X}",
                 st, e.stage_flags, e.flags);
    g.obj_logged_flags = e.flags;
    g.obj_logged_stage_flags = e.stage_flags;
    std::memcpy(g.obj_logged_status, e.status, 10);
  }
  if (g.clients.empty()) return;
  std::array<uint8_t, sizeof(Header) + sizeof(ObjStateEntry)> pkt;
  const Header h = MakeHeader(base, kObjState, 1);
  std::memcpy(pkt.data(), &h, sizeof(h));
  std::memcpy(pkt.data() + sizeof(h), &e, sizeof(e));
  for (auto& [player, addr] : g.clients) SendTo(addr, pkt.data(), pkt.size());
}

// The objects the game's own prop damage table keeps in step (filled at the
// stage start by sub_82181D98: count, then up to 64 net ids).
bool InDamageTable(uint8_t* base, uint32_t prop) {
  if (!g.damage_table_read) {
    g.damage_table_read = true;
    const uint32_t count = std::min<uint32_t>(LD32(base, 0x83087900), 64);
    for (uint32_t i = 0; i < count; ++i) g.damage_table.insert(int32_t(LD32(base, 0x83087904 + 4 * i)));
  }
  return g.damage_table.count(int32_t(LD32(base, prop + 56))) != 0;
}

bool ObjectProp(uint8_t* base, uint32_t prop) {
  return prop >= 0x82000000u && prop < 0x84000000u && base[prop] == 1 && LD32(base, prop + 8) != 0;
}

// Apply an object's damage with the game's function, as the other PC did.
void ApplyObjectDamage(PPCContext& frame_ctx, uint8_t* base, uint32_t prop, double damage, const uint8_t* pos,
                       int32_t weapon, int32_t player) {
  const uint32_t obj = LD32(base, prop + 8);
  GuestFrame frame(frame_ctx);
  PPCContext& ctx = frame_ctx;
  std::memcpy(base + frame.args, pos != nullptr ? pos : base + prop + 12, 12);
  ctx.r3.u64 = obj;
  ctx.f1.f64 = damage;
  ctx.r5.u64 = frame.args;
  ctx.r6.s64 = weapon;
  ctx.r7.s64 = player;
  g.applying_object = true;
  sub_820E3598(ctx, base);
  g.applying_object = false;
}

// Client: the guards and rooms on this PC's screen, ten times a second, while
// its Bond is alive.
void ClientSendView(uint8_t* base) {
  if (!g.acked) return;
  const uint32_t player = LD32(base, kPlayerTable + 4 * uint32_t(std::max(LocalPlayerIndex(base), 0)));
  if (player == 0 || LD32(base, player + 480) != 0) return;
  std::vector<uint32_t> seen;
  for (const auto& [local, key] : g.host_of)
    if (base[local] == 3 && (base[local + 1] & 2) && seen.size() < 256) seen.push_back(key.first);
  std::vector<uint8_t> pkt(sizeof(Header) + 32 + 4 * seen.size());
  const Header h = MakeHeader(base, kView, uint16_t(seen.size()));
  std::memcpy(pkt.data(), &h, sizeof(h));
  std::memcpy(pkt.data() + sizeof(h), g.rooms, 32);
  if (!seen.empty()) std::memcpy(pkt.data() + sizeof(h) + 32, seen.data(), 4 * seen.size());
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
  to.sin_addr.s_addr = htonl(g.host_ip);
  SendTo(to, pkt.data(), pkt.size());
}

void ClientSendObjectHits(uint8_t* base) {
  if (g.obj_hits_out.empty()) return;
  const size_t count = std::min<size_t>(g.obj_hits_out.size(), 40);
  std::vector<uint8_t> pkt(sizeof(Header) + count * sizeof(ObjHitEntry));
  const Header h = MakeHeader(base, kObjHits, uint16_t(count));
  std::memcpy(pkt.data(), &h, sizeof(h));
  for (size_t i = 0; i < count; ++i)
    std::memcpy(pkt.data() + sizeof(h) + i * sizeof(ObjHitEntry), &g.obj_hits_out[i].first, sizeof(ObjHitEntry));
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
  to.sin_addr.s_addr = htonl(g.host_ip);
  SendTo(to, pkt.data(), pkt.size());
  for (size_t i = 0; i < count; ++i) --g.obj_hits_out[i].second;
  g.obj_hits_out.erase(std::remove_if(g.obj_hits_out.begin(), g.obj_hits_out.end(),
                                      [](const auto& p) { return p.second <= 0; }),
                       g.obj_hits_out.end());
}

// Host: which objects outside the damage table are destroyed (every 10 frames).
void HostSendDestroyed(uint8_t* base) {
  if (g.clients.empty()) return;
  std::vector<uint32_t> props;
  uint32_t prop = LD32(base, kPropList);
  for (int n = 0; prop != 0 && n < 4000; ++n, prop = LD32(base, prop + 40)) {
    if (!ObjectProp(base, prop)) continue;
    const uint32_t obj = LD32(base, prop + 8);
    if ((base[obj + 2] & 0x80) == 0 || InDamageTable(base, prop)) continue;
    props.push_back(prop);
  }
  // Recently destroyed ones too: broken glass leaves the prop list at once.
  const uint32_t frame = LD32(base, kLevelFrame);
  for (auto it = g.recent_destroyed.begin(); it != g.recent_destroyed.end();) {
    if (frame - it->second > 90) {
      it = g.recent_destroyed.erase(it);
      continue;
    }
    if (std::find(props.begin(), props.end(), it->first) == props.end()) props.push_back(it->first);
    ++it;
  }
  for (size_t first = 0; first < props.size(); first += 250) {
    const size_t count = std::min<size_t>(250, props.size() - first);
    std::vector<uint8_t> pkt(sizeof(Header) + count * 4);
    const Header h = MakeHeader(base, kObjDestroyed, uint16_t(count));
    std::memcpy(pkt.data(), &h, sizeof(h));
    std::memcpy(pkt.data() + sizeof(h), props.data() + first, count * 4);
    for (auto& [player, addr] : g.clients) SendTo(addr, pkt.data(), pkt.size());
  }
}

// Client: destroy here what the host has destroyed (once each).
void ClientApplyDestroyed(PPCContext& ctx, uint8_t* base) {
  // Only what the latest lists said (a prop can be reused for a new object
  // later), and a few tries each.
  const std::set<uint32_t> now = std::move(g.host_destroyed);
  g.host_destroyed.clear();
  for (const uint32_t prop : now) {
    if (!ObjectProp(base, prop)) continue;
    const uint32_t obj = LD32(base, prop + 8);
    if (base[obj + 2] & 0x80) continue;  // destroyed here already
    if (g.destroy_tries[prop]++ >= 3) continue;
    ApplyObjectDamage(ctx, base, prop, 100.0, nullptr, 0, 0);
    ++g.objects_destroyed;
    REXKRNL_INFO("GECOOP net: object {:08X} destroyed on the host; destroyed here too (state {:02X})", prop,
                 base[obj + 2]);
  }
}

// Tests only: damage an object as a shot that destroys it would.
void TestDestroy(PPCContext& frame_ctx, uint8_t* base, uint32_t prop, int which) {
  const uint32_t obj = LD32(base, prop + 8);
  const int32_t id = int32_t(LD32(base, prop + 56));
  bool listed = false;
  for (uint32_t i = 0; i < 64 && !listed; ++i) listed = id >= 0 && int32_t(LD32(base, 0x83087904 + 4 * i)) == id;
  GuestFrame call(frame_ctx);
  PPCContext& ctx = frame_ctx;
  std::memcpy(base + call.args, base + prop + 12, 12);  // where it was hit: the object's own position
  ctx.r3.u64 = obj;
  ctx.f1.f64 = 100.0;
  ctx.r5.u64 = call.args;
  ctx.r6.s64 = 4;  // weapon
  ctx.r7.s64 = LocalPlayerIndex(base);
  sub_820E3598(ctx, base);  // objApplyDamage
  REXKRNL_INFO("GECOOP test: object {} (prop {:08X}, obj {:08X}, type {}, net id {}{}) damaged; state {:02X}", which,
               prop, obj, base[obj + 3], id, listed ? ", in the damage table" : ", not in the damage table",
               base[obj + 2]);
}

// Client: this PC's copy of a host guard is still that guard (a chr with a
// model, the same body, not being removed).
bool LocalGuardValid(uint8_t* base, uint32_t local, const GuardEntry& e) {
  if (local < 0x82000000u || local >= 0x84000000u || base[local] != 3) return false;
  const uint32_t chr = LD32(base, local + 8);
  if (chr == 0 || LD32(base, chr + 28) == 0 || (base[chr + 0x13] & 0x20)) return false;
  const uint32_t model = LD32(base, chr + 28);
  return LD32(base, model + 0x10) != 0 && base[chr + 15] == e.body;
}

// Client: a guard's number as the host's script set it (GuardEntry::number).
void SetChrNumber(uint8_t* base, uint32_t chr, uint16_t number) {
  if (number > 255 || (base[chr] == 0 && base[chr + 1] == number)) return;
  base[chr] = 0;
  base[chr + 1] = uint8_t(number);
}

// Client: make this PC's copy of a guard the host made during play, as the
// game's chrSpawnAtCoord (sub_821272D0) does but exactly where the host's is
// (no search for a free spot out of sight): the body's model
// (sub_821360F0: body, head, flags), chrAllocate (sub_82120E20: model,
// position, facing f1, floor tile, AI list), then active and enabled
// (sub_820CCB68, sub_820CCA18), its head and body numbers set. Its AI list
// never runs here; any guard's will do.
uint32_t SpawnLocalGuard(PPCContext& frame_ctx, uint8_t* base, const GuardEntry& e) {
  uint32_t ailist = 0;
  uint32_t prop = LD32(base, kPropList);
  for (int n = 0; prop != 0 && n < 2000 && ailist == 0; ++n, prop = LD32(base, prop + 40)) {
    if (base[prop] != 3) continue;
    const uint32_t chr = LD32(base, prop + 8);
    if (chr != 0) ailist = LD32(base, chr + 260);
  }
  GuestFrame frame(frame_ctx);
  PPCContext& ctx = frame_ctx;
  ctx.r3.s64 = int8_t(e.body);
  ctx.r4.s64 = int8_t(e.head);
  ctx.r5.u64 = 0;
  sub_821360F0(ctx, base);
  const uint32_t header = ctx.r3.u32;
  if (header == 0) return 0;
  std::memcpy(base + frame.args, e.pos, 12);
  uint32_t facing_bits, stan;
  std::memcpy(&facing_bits, e.root + 0x14, 4);
  facing_bits = __builtin_bswap32(facing_bits);
  float facing;
  std::memcpy(&facing, &facing_bits, 4);
  std::memcpy(&stan, e.stan, 4);
  stan = __builtin_bswap32(stan);
  ctx.r3.u64 = header;
  ctx.r4.u64 = frame.args;
  ctx.r5.u64 = 0;
  ctx.r6.u64 = stan;
  ctx.r7.u64 = ailist;
  ctx.f1.f64 = std::isfinite(facing) ? facing : 0.0;
  sub_82120E20(ctx, base);
  const uint32_t made = ctx.r3.u32;
  if (made == 0) return 0;
  ctx.r3.u64 = made;
  sub_820CCB68(ctx, base);
  ctx.r3.u64 = made;
  sub_820CCA18(ctx, base);
  const uint32_t chr = LD32(base, made + 8);
  if (chr != 0) {
    base[chr + 6] = e.head;
    base[chr + 15] = e.body;
    SetChrNumber(base, chr, e.number);
  }
  return made;
}

// Client: find or make this PC's copy of every guard the host sends.
void ResolveGuards(PPCContext& ctx, uint8_t* base) {
  const uint32_t frame = LD32(base, kLevelFrame);
  for (auto& [hp, e] : g.guards) {
    const State::GuardKey key{hp, e.spawn};
    if (const auto it = g.local_of.find(key); it != g.local_of.end()) {
      if (LocalGuardValid(base, it->second, e)) continue;
      UnmapGuard(key);
    }
    // One of the stage's own guards: the same prop here.
    if (e.spawn == 0 && g.host_of.find(hp) == g.host_of.end() && LocalGuardValid(base, hp, e)) {
      MapGuard(key, hp);
      continue;
    }
    auto& retry = g.spawn_retry[key];
    if (retry > frame) continue;
    retry = frame + 30;
    const uint32_t local = SpawnLocalGuard(ctx, base, e);
    if (local == 0) {
      REXKRNL_WARN("GECOOP net: could not make a copy of the host's guard {:08X} (spawn {}, body {})", hp, e.spawn,
                   e.body);
      continue;
    }
    MapGuard(key, local);
    ++g.copies_made;
    REXKRNL_INFO("GECOOP net: host guard {:08X} (spawn {}, body {}, head {}) shown here as {:08X}", hp, e.spawn,
                 e.body, int8_t(e.head), local);
  }
  // A copy whose host guard's prop now holds a newer guard, and that no
  // removal reached: remove it after a second.
  for (auto it = g.local_of.begin(); it != g.local_of.end();) {
    const auto cur = g.guards.find(it->first.first);
    const bool replaced = cur == g.guards.end() || cur->second.spawn != it->first.second;
    const auto seen = g.last_seen.find(it->first);
    if (!replaced || it->first.second == 0 || seen == g.last_seen.end() || frame - seen->second < 60) {
      ++it;
      continue;
    }
    const uint32_t local = it->second;
    if (base[local] == 3) {
      const uint32_t chr = LD32(base, local + 8);
      if (chr != 0 && LD32(base, chr + 28) != 0) g.remove_now.insert(local);
    }
    g.host_of.erase(local);
    it = g.local_of.erase(it);
  }
}

// Client: a weapon leaves a guard with its fuse lit on the host (a thrown
// grenade): lit here too, it is no pickup and goes off beside this PC's Bond
// as it does for the host's. Its blast hurts only this PC's own Bond here (the
// guards' damage is the host's, sub_82129610 in ge_coop.cpp).
void LightFuse(uint8_t* base, uint32_t held, int32_t fuse) {
  if (fuse < 0 || held == 0 || base[held] != 4) return;
  const uint32_t obj = LD32(base, held + 8);
  if (obj == 0) return;
  base[obj + 130] = uint8_t(fuse >> 8);
  base[obj + 131] = uint8_t(fuse);
  base[obj + 102] &= uint8_t(~0x08);  // flag 0x800, as chrTickThrowGrenade clears it before the throw
}

// Client: a script moved a level object to a pad on the host; moved here as the
// script's command does it (0x65, 0x821335D8 in sub_82131968).
void PlaceObjectOnPad(PPCContext& frame_ctx, uint8_t* base, uint32_t prop, int32_t number) {
  if (!GuestAddrOk(prop) || base[prop] != 1 || number < 0 || number >= 11000) return;
  const uint32_t obj = LD32(base, prop + 8);
  const uint32_t pads = LD32(base, number < 10000 ? 0x82F303B8u : 0x82F303BCu);
  if (obj == 0 || LD32(base, obj + 16) != prop || pads == 0) return;
  const uint32_t pad = pads + (number < 10000 ? 44u * uint32_t(number) : 68u * uint32_t(number - 10000));
  if (LD32(base, pad + 40) == 0) return;  // no floor tile: not a pad
  GuestFrame call(frame_ctx);
  PPCContext& ctx = frame_ctx;
  const uint32_t mtx = call.args;
  const auto f = [&](uint32_t at) { return double(std::bit_cast<float>(LD32(base, at))); };
  ctx.r3.u64 = mtx;
  ctx.f1.f64 = ctx.f2.f64 = ctx.f3.f64 = 0.0;
  ctx.f4.f64 = -f(pad + 24);
  ctx.f5.f64 = -f(pad + 28);
  ctx.f6.f64 = -f(pad + 32);
  ctx.f7.f64 = f(pad + 12);
  ctx.f8.f64 = f(pad + 16);
  ctx.f9.f64 = f(pad + 20);
  sub_8210C040(ctx, base);
  if (const uint32_t model = LD32(base, obj + 20); model != 0) {
    ctx.r4.u64 = mtx;
    ctx.f1.f64 = f(model + 20);
    sub_8210BCC8(ctx, base);
  }
  ctx.r3.u64 = obj;
  ctx.r4.u64 = pad;
  ctx.r5.u64 = mtx;
  ctx.r6.u64 = LD32(base, pad + 40);
  ctx.r7.u64 = pad;
  sub_820D5098(ctx, base);
  ctx.r3.u64 = obj;
  sub_820D0458(ctx, base);
  REXKRNL_INFO("GECOOP net: the host's script put object {:08X} on pad {}", prop, number);
}

// Host: the Bond each drone gun aims at, to the clients (10 times a second).
void HostGuns(PPCContext& ctx, uint8_t* base) {
  const std::vector<GunAim>& aims = DroneGunAims(ctx, base);
  if (g.clients.empty() || aims.empty()) return;
  const size_t count = std::min(aims.size(), kMaxGuns);
  std::array<uint8_t, sizeof(Header) + kMaxGuns * sizeof(GunAim)> pkt;
  const Header h = MakeHeader(base, kGuns, uint16_t(count));
  std::memcpy(pkt.data(), &h, sizeof(h));
  std::memcpy(pkt.data() + sizeof(h), aims.data(), count * sizeof(GunAim));
  for (auto& [player, addr] : g.clients) SendTo(addr, pkt.data(), sizeof(h) + count * sizeof(GunAim));
}

// Client: replay the host's guard events on this PC's copies.
void ApplyEvents(PPCContext& frame_ctx, uint8_t* base) {
  if (g.events_in.empty()) return;
  const uint32_t frame = LD32(base, kLevelFrame);
  std::vector<std::pair<EventEntry, uint32_t>> waiting;
  for (const auto& [e, came] : g.events_in) {
    if (e.kind == kEvText) {
      if (frame - came < 300) {  // stale ones are dropped
        if (e.b & 2) HostLevelText(frame_ctx, base, uint32_t(e.a), (e.b & 1) != 0);
        else ShowScriptText(frame_ctx, base, uint32_t(e.a), (e.b & 1) != 0);
      }
      ++g.events_applied;
      continue;
    }
    if (e.kind == kEvObjectToPad) {
      PlaceObjectOnPad(frame_ctx, base, e.prop, e.a);
      ++g.events_applied;
      continue;
    }
    if (e.kind == kEvGiveObject) {
      ObjectGiven(frame_ctx, base, e.prop, e.a);
      ++g.events_applied;
      continue;
    }
    const auto m = g.local_of.find({e.prop, e.spawn});
    if (m == g.local_of.end()) {
      if (frame - came < 600) waiting.push_back({e, came});  // its copy is not made yet
      continue;
    }
    const uint32_t chr = LD32(base, m->second + 8);
    if (chr == 0) continue;
    GuestFrame call(frame_ctx);
    PPCContext& ctx = frame_ctx;
    switch (e.kind) {
      case kEvSceneCommand: {
        // Run by the copy's own interpreter: a script of that command and
        // "yield" (0x03) in place of its own for one call.
        const uint8_t first = uint8_t(e.a & 0xFF);
        if (e.c < 1 || e.c > 6 || (first != 0xC4 && first != 0xD5 && first != 0xDA && first != 0xDB)) break;
        if (LD32(base, kSceneCameraMode) != 7) {
          // This PC's scene begins a moment later than the host's: Cradle's
          // first fade in came 0.03 s early, and the guest's picture stayed
          // black through Trevelyan's fall (2026-12-23). Run once it has begun.
          if (frame - came < 600) waiting.push_back({e, came});
          break;
        }
        uint8_t bytes[8] = {};
        std::memcpy(bytes, &e.a, 4);
        std::memcpy(bytes + 4, &e.b, 4);
        bytes[e.c] = 0x03;
        std::memcpy(base + call.args, bytes, 8);
        uint8_t list[6];  // chr+260 its script, +264 the place in it
        std::memcpy(list, base + chr + 260, sizeof(list));
        const uint32_t script = __builtin_bswap32(call.args);
        std::memcpy(base + chr + 260, &script, 4);
        std::memset(base + chr + 264, 0, 2);
        const uint32_t cur = LD32(base, kCurrentPlayerIndex);
        ctx.r3.s64 = std::max(LocalPlayerIndex(base), 0);
        sub_820C9B40(ctx, base);  // the picture that fades is this PC's
        ctx.r3.u64 = chr;
        ctx.r4.u64 = 3;
        sub_82131968(ctx, base);
        ctx.r3.u64 = cur;
        sub_820C9B40(ctx, base);
        std::memcpy(base + chr + 260, list, sizeof(list));
        REXKRNL_INFO("GECOOP net: closing scene command {:02X} run here", first);
        break;
      }
      case kEvGiveWeapon:
        ctx.r3.u64 = chr;
        ctx.r4.s64 = e.a;
        ctx.r5.s64 = e.b;
        ctx.r6.s64 = e.c;
        sub_820E2FF8(ctx, base);
        break;
      case kEvGiveHat:
        ctx.r3.u64 = chr;
        ctx.r4.s64 = e.a;
        ctx.r5.s64 = e.b;
        sub_820E3EA0(ctx, base);
        break;
      case kEvDropItems:
        LightFuse(base, LD32(base, chr + 352), e.a);
        LightFuse(base, LD32(base, chr + 356), e.b);
        ctx.r3.u64 = chr;
        sub_8211F190(ctx, base);
        break;
      case kEvSetDropped: {
        const uint32_t held = e.a == 0 ? LD32(base, chr + 352) : e.a == 1 ? LD32(base, chr + 356) : LD32(base, chr + 472);
        if (held == 0) break;
        if (e.a == 2 && e.b == 4) PlanHat(held, uint32_t(e.c));
        else LightFuse(base, held, e.c);
        ctx.r3.u64 = held;
        ctx.r4.s64 = e.b;
        sub_820E0E18(ctx, base);
        base[chr + 0x13] |= 1;  // drop it on the next tick (hidden flag 1)
        break;
      }
      case kEvDropItem:
        ctx.r3.u64 = chr;
        ctx.r4.s64 = e.a;
        ctx.r5.s64 = e.b;
        sub_82127680(ctx, base);
        break;
      case kEvCry:
        ctx.r3.u64 = chr;
        sub_82121F40(ctx, base);
        break;
      case kEvThud: {  // as sub_8212AAD0 plays it: the next of 11 sounds, at the guard
        static uint32_t next = 0;
        ctx.r3.u64 = LD32(base, 0x83064DE0u);
        ctx.r4.u64 = 123 + next++ % 11;
        ctx.r5.u64 = 0;
        ctx.r6.u64 = LD32(base, 0x83064DE8u);
        ctx.r7.u64 = 0x82006F44u;  // the game's source file and line
        ctx.r8.u64 = 4776;
        sub_82144920(ctx, base);
        ctx.r4.u64 = m->second + 12;
        sub_820DD8D8(ctx, base);
        break;
      }
      default:
        break;
    }
    ++g.events_applied;
    static int logged = 0;
    if (logged++ < ge::coop::LogLimit(80))
      REXKRNL_INFO("GECOOP net: guard event {} ({}, {}, {}) from the host done on {:08X}", int(e.kind), e.a, e.b, e.c,
                   m->second);
  }
  g.events_in = std::move(waiting);
}

}  // namespace

void NetChrAllocated(uint8_t* base, uint32_t prop) {
  if (!g_net || g.sock == kNoSocket || base[prop] != 3) return;
  g.spawn_of[prop] = ++g.next_spawn;
}

void NetHostGuardEvent(uint8_t* base, uint32_t chr, GuardEventKind kind, int32_t a, int32_t b, int32_t c) {
  if (!NetIsHost() || chr == 0) return;
  const uint32_t prop = LD32(base, chr + 24);
  EventEntry e{};
  e.seq = g.next_event_seq++;
  e.prop = prop;
  const auto sp = g.spawn_of.find(prop);
  e.spawn = sp != g.spawn_of.end() ? sp->second : 0;
  e.kind = kind;
  e.a = a;
  e.b = b;
  e.c = c;
  g.events_out.push_back({e, LD32(base, kLevelFrame)});
  g.events_new = true;
  static int logged = 0;
  if (logged++ < ge::coop::LogLimit(80))
    REXKRNL_INFO("GECOOP net: guard {:08X} (spawn {}) event {} ({}, {}, {})", prop, e.spawn, int(kind), a, b, c);
}

void NetHostText(uint8_t* base, uint32_t id, bool top, bool level) {
  if (!NetIsHost()) return;
  EventEntry e{};
  e.seq = g.next_event_seq++;
  e.kind = kEvText;
  e.a = int32_t(id);
  e.b = (top ? 1 : 0) | (level ? 2 : 0);
  e.c = int32_t(LD32(base, kLevelFrame));  // when: a text that comes late is not shown
  g.events_out.push_back({e, LD32(base, kLevelFrame)});
  g.events_new = true;
  REXKRNL_INFO("GECOOP net: a {} script prints text {:04X} ({}), sent to the clients", level ? "level" : "guard's", id,
               top ? "top" : "bottom");
}

bool NetHostSceneCommand(uint8_t* base, uint32_t chr, uint32_t command) {
  const uint32_t prop = LD32(base, chr + 24);
  if (!NetIsHost() || prop == 0 || base[prop] != 3) return false;  // a level script, or a Bond's
  uint32_t size;
  switch (base[command]) {
    case 0xC4: size = 4; break;
    case 0xD5: size = 6; break;
    case 0xDA:
    case 0xDB: size = 1; break;
    default: return false;
  }
  EventEntry e{};
  e.seq = g.next_event_seq++;
  e.prop = prop;
  if (const auto sp = g.spawn_of.find(prop); sp != g.spawn_of.end()) e.spawn = sp->second;
  e.kind = kEvSceneCommand;
  uint8_t bytes[8] = {};
  std::memcpy(bytes, base + command, size);
  std::memcpy(&e.a, bytes, 4);
  std::memcpy(&e.b, bytes + 4, 4);
  e.c = int32_t(size);
  g.events_out.push_back({e, LD32(base, kLevelFrame)});
  g.events_new = true;
  REXKRNL_INFO("GECOOP net: closing scene command {:02X} of guard {:08X}, sent to the clients", bytes[0], prop);
  return true;
}

void NetHostObjectToPad(uint8_t* base, uint32_t prop, int32_t pad) {
  if (!NetIsHost() || prop == 0) return;
  EventEntry e{};
  e.seq = g.next_event_seq++;
  e.prop = prop;
  e.kind = kEvObjectToPad;
  e.a = pad;
  g.events_out.push_back({e, LD32(base, kLevelFrame)});
  g.events_new = true;
  REXKRNL_INFO("GECOOP net: a script put object {:08X} on pad {}, sent to the clients", prop, pad);
}

void NetHostGiveObject(uint8_t* base, uint32_t prop, int player) {
  if (!NetIsHost() || prop == 0) return;
  if (player != LocalPlayerIndex(base)) {
    if (prop < 0x100u) g.items_of.insert({prop, player});
    else if (prop < 0x10000u) {}  // a limited weapon: that PC tells what it has now (kShareLimited)
    else g.held_by[prop] = player;
  }
  EventEntry e{};
  e.seq = g.next_event_seq++;
  e.prop = prop;
  e.kind = kEvGiveObject;
  e.a = player;
  g.events_out.push_back({e, LD32(base, kLevelFrame)});
  g.events_new = true;
  REXKRNL_INFO("GECOOP net: a guard's script gives object {:08X} to player {}, sent to the clients", prop, player);
}

// The rooms a prop is in (+0x30, up to 7 and 255) as its own PC has them. Each
// room keeps a list of its props: taken off the old rooms' and put on the new
// ones'. Written over without that, a guest's PC kept guards on the lists of
// every room they had ever been in, and bullets and thrown things tested them
// there after they were gone: it crashed on one's missing model (Bunker 1's
// key, 2026-12-23; tools/coop-test/roomlist.py looks for such entries).
static void SetRooms(PPCContext& frame_ctx, uint8_t* base, uint32_t prop, const uint8_t* from) {
  uint8_t rooms[8];
  std::memcpy(rooms, from, 8);
  rooms[7] = 0xFF;
  const uint8_t* now = base + prop + 0x30;
  for (int i = 0; now[i] == rooms[i]; ++i)
    if (rooms[i] == 0xFF) return;
  GuestFrame call(frame_ctx);
  frame_ctx.r3.u64 = prop;
  sub_820CED38(frame_ctx, base);
  std::memcpy(base + prop + 0x30, rooms, 8);
  frame_ctx.r3.u64 = prop;
  sub_820CED98(frame_ctx, base);
}

// A model's two animations put on these frames, as the game does it (sub_8211B4A0:
// model, f1, f2; works out the key frames on both sides of each).
constexpr uint32_t kAnimSlot = 0x34, kAnimBlend = 0x64;  // from the model's +0x20
static void SetFrames(PPCContext& frame_ctx, uint8_t* base, uint32_t model, const float* frames) {
  if (LD32(base, model + 0x20) == 0) return;
  GuestFrame call(frame_ctx);
  frame_ctx.r3.u64 = model;
  frame_ctx.f1.f64 = frames[0];
  frame_ctx.f2.f64 = frames[1];
  sub_8211B4A0(frame_ctx, base);
}

bool NetApplyVehicle(PPCContext& ctx, uint8_t* base, uint32_t prop) {
  if (!NetIsClient() || base[prop] != 1) return false;
  float next[2] = {};
  bool moved = false;
  if (!g.from) return false;
  const VehicleEntry* from = g.from->Vehicle(prop);
  const VehicleEntry* to = g.to->Vehicle(prop);
  if (!from) from = to;
  const uint32_t obj = LD32(base, prop + 8);
  if (!from || obj == 0 || base[obj + 3] != from->type) return false;
  VehicleEntry e = *from;
  if (const float t = g.between; to && to != from && t > 0 && to->type == e.type && Near(e.pos, to->pos)) {
    Between(e.pos, to->pos, t, 3);
    Between(e.mtx, to->mtx, t, 16);
    Between(e.rpos, to->rpos, t, 3);
    Between(e.tail, to->tail, t, sizeof(e.tail) / 4, true);
    Between(e.root, to->root, t, sizeof(e.root) / 4, true);
    if ((e.has_model & 2) && (to->has_model & 2)) {
      next[0] = FrameBetween(base, e.anim, to->anim, t);
      next[1] = FrameBetween(base, e.anim + kAnimSlot, to->anim + kAnimSlot, t, 4);
      if (std::memcmp(e.anim + kAnimSlot, to->anim + kAnimSlot, 4) == 0) Between(e.anim + kAnimBlend, to->anim + kAnimBlend, t, 1);
      moved = true;
    }
  }
  std::memcpy(base + prop + 0x0C, e.pos, 12);
  std::memcpy(base + prop + 0x18, e.stan, 4);
  SetRooms(ctx, base, prop, e.rooms);
  std::memcpy(base + obj + 0x18, e.mtx, 64);
  std::memcpy(base + obj + 0x58, e.rpos, 12);
  std::memcpy(base + obj + kVehicleTail, e.tail, e.type == 39 ? kVehicleTailSize : kAircraftTailSize);
  std::memcpy(base + obj + 0x0C, e.flags2, 4);
  const uint32_t model = LD32(base, obj + 0x14);
  const uint32_t root = model != 0 ? LD32(base, model + 0x10) : 0;
  if ((e.has_model & 1) && root != 0) {
    std::memcpy(base + root, e.root, std::min(kRootDataSize, ModelDataBytes(base, model)));
    if ((e.has_model & 2) && ModelHasAnim(base, model)) {
      std::memcpy(base + model + kAnimOffset, e.anim, kAnimSize);
      if (moved) SetFrames(ctx, base, model, next);
    }
  }
  return true;
}

int NetMissionResult() { return g_net ? g.result : 0; }

void NetGunAims(uint8_t* base, std::vector<GunAim>& out) {
  out.clear();
  if (g.gun_aims.empty() || LD32(base, kLevelFrame) - g.gun_frame > 60) return;
  out = g.gun_aims;
}

bool NetPlayerPresent(uint8_t* base, int player) {
  const uint32_t p = player >= 0 && player < 4 ? LD32(base, ge::mp::kPlayerTable + 4u * uint32_t(player)) : 0;
  if (p == 0) return false;
  return player == LocalPlayerIndex(base) || g.clients.find(player) != g.clients.end();
}

// A client that has heard nothing from the host for 20 s in a mission (the
// host left or crashed): its guards stand still and the mission can no longer
// end, so the client ends it itself (result 3: the end screen says so).
bool NetClientHostLost(uint8_t* base) {
  if (!NetIsClient() || !g.acked || g.result != 0) return false;
  const auto it = g.heard.find(0);
  if (it == g.heard.end()) return false;
  const auto quiet =
      std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - it->second.first).count();
  if (quiet < 20) return false;  // a 15 s stall of the host still recovers (tested)
  g.result = 3;
  REXKRNL_WARN("GECOOP net: nothing from the host for {} s; this PC ends the mission (host lost)", quiet);
  return true;
}
void NetHostMissionResult(int result) {
  if (NetIsHost()) g.result = result;
}

void NetIntroReset() {
  for (int i = 0; i < 4; ++i) g.intro_progress[i] = 0, g.intro_skipped[i] = false;
  g.intro_group = 0;
  g.intro_group_skipped = false;
  g.intro_after = 0;
}

void NetIntroReport(uint8_t* base, int progress) {
  if (!g_net || g.sock == kNoSocket || !g.role_known) return;
  const int me = LocalPlayerIndex(base);
  if (me >= 0 && me < 4) {
    g.intro_progress[me] = progress;
    g.intro_skipped[me] = g.intro_skipped[me] || progress == 4;
  }
  // Every 4th frame while an intro may still run (3 s after this PC's).
  if (progress >= 5 && g.intro_after++ > 180) return;
  if (progress < 5) g.intro_after = 0;
  if (LD32(base, kLevelFrame) % 4 != 0) return;
  if (g.host) {
    int furthest = 0;
    bool skipped = false;
    for (int i = 0; i < 4; ++i) furthest = std::max(furthest, g.intro_progress[i]), skipped |= g.intro_skipped[i];
    const Header h = MakeHeader(base, kIntro, uint16_t(furthest | (skipped ? 0x100 : 0)));
    for (auto& [player, addr] : g.clients) SendTo(addr, &h, sizeof(h));
  } else if (me >= 0) {
    const Header h = MakeHeader(base, kIntro, uint16_t(progress | (g.intro_skipped[me] ? 0x100 : 0)));
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
    to.sin_addr.s_addr = htonl(g.host_ip);
    SendTo(to, &h, sizeof(h));
  }
}

int NetIntroOthers(bool& skipped) {
  skipped = false;
  if (!g_net) return 0;
  if (!g.host) {
    skipped = g.intro_group_skipped;
    return g.intro_group;  // the host's furthest (this PC's own included)
  }
  int furthest = 0;
  for (auto& [player, addr] : g.clients)
    if (player >= 1 && player <= 3) furthest = std::max(furthest, g.intro_progress[player]), skipped |= g.intro_skipped[player];
  return furthest;
}

const uint8_t* NetHostStats(int player) {
  if (!NetIsClient() || !g.stats_known || player < 0 || player > 3) return nullptr;
  return g.host_stats[player];
}

int NetObjectiveStatus(int index) {
  if (!NetIsClient() || !g.obj_known || index < 0 || index >= 10 || index >= g.obj_state.count) return -1;
  return g.obj_state.status[index];
}

bool NetOwnObjectDamage(uint8_t* base, uint32_t obj, int32_t player, bool guard_shot) {
  if (!NetIsClient() || g.applying_object || obj == 0) return true;
  const uint32_t prop = LD32(base, obj + 16);
  if (!ObjectProp(base, prop) || int32_t(LD32(base, prop + 56)) < 0) return true;
  return !guard_shot && (player < 0 || player == LocalPlayerIndex(base));
}

bool NetApplyingObject() { return g_net && g.applying_object; }

bool NetGuestsBlast(uint8_t* base, uint32_t explosion, uint32_t obj) {
  if (!NetIsHost() || g.applying_object || explosion == 0 || obj == 0 || !(base[explosion + 1] & 0x40)) return false;
  const uint32_t prop = LD32(base, obj + 16);
  return ObjectProp(base, prop) && int32_t(LD32(base, prop + 56)) >= 0;
}

void NetObjectDamaged(uint8_t* base, uint32_t obj, double damage, const uint8_t* pos, int32_t weapon,
                      int32_t player) {
  if (obj == 0) return;
  const uint32_t prop = LD32(base, obj + 16);
  if (NetIsHost()) {
    if (ObjectProp(base, prop) && (base[obj + 2] & 0x80) && !InDamageTable(base, prop))
      g.recent_destroyed.emplace(prop, LD32(base, kLevelFrame));
    return;
  }
  if (!NetIsClient() || g.applying_object) return;
  if (!ObjectProp(base, prop)) return;
  if (int32_t(LD32(base, prop + 56)) < 0) {
    static int logged = 0;
    if (logged++ < ge::coop::LogLimit(20))
      REXKRNL_WARN("GECOOP net: hit on object {:08X} (type {}) has no number for the host; it stays here only", prop,
                   base[obj + 3]);
    return;
  }
  // The objects of the game's own damage table too: its message (a client's
  // sub_821822C8) says how damaged the object is now, and an object that just
  // broke says 0, which the host never takes as more than it has. The host's
  // copy stayed whole and the objective open (Surface 2's cameras, Train's
  // brakes, 2026-12-23), so that message is not sent in co-op.
  ObjHitEntry e{};
  e.seq = g.next_obj_seq++;
  e.prop = prop;
  e.damage = float(damage);
  e.weapon = weapon;
  e.player = uint8_t(player >= 0 && player < 4 ? player : std::max(LocalPlayerIndex(base), 0));
  e.has_pos = pos != nullptr;
  if (pos != nullptr) std::memcpy(e.pos, pos, 12);
  g.obj_hits_out.push_back({e, 3});
}

bool NetRemoteHolds(uint32_t prop) {
  return (NetIsHost() && g.remote_held.count(prop) != 0) || NetAnyoneHolds(prop);
}
std::vector<std::pair<uint32_t, int>> NetCarriedElsewhere() {
  std::vector<std::pair<uint32_t, int>> out(g.held_by.begin(), g.held_by.end());
  for (const auto& [item, player] : g.items_of) out.push_back({item, player});
  for (const auto& [who, has] : g.limited)
    if (has.second >= 0) out.push_back({who.second | uint32_t(std::min(has.second, 255)) << 8, who.first});
  return out;
}
void NetCarriedMoved(uint32_t what, int from) {
  if (what < 0x10000u) {
    g.items_of.erase({what, from});
    g.limited.erase({from, what & 0xFFu});
  } else if (const auto it = g.held_by.find(what); it != g.held_by.end() && it->second == from) {
    g.held_by.erase(it);
  }
}
bool NetAnyoneHolds(uint32_t prop) { return g_net && g.held_by.count(prop) != 0; }

uint32_t KeyFlags(uint8_t* base, uint32_t prop) {
  const uint32_t obj = prop != 0 && base[prop] == 1 ? LD32(base, prop + 8) : 0;
  return obj != 0 && base[obj + 3] == 4 ? LD32(base, obj + 128) : 0;
}
uint32_t NetKeysHeld(uint8_t* base) {
  uint32_t flags = 0;
  for (const auto& [prop, player] : g.held_by) flags |= KeyFlags(base, prop);
  return flags;
}

void NetShare(uint8_t* base, ShareKind kind, const ShareInfo& info) {
  if (!g_net || g.sock == kNoSocket) return;
  const int me = LocalPlayerIndex(base);
  if (me < 0) return;
  ShareEntry e{};
  e.seq = g.next_share_seq++;
  e.prop = info.prop;
  e.origin = uint8_t(me);
  e.kind = kind;
  e.objtype = info.objtype;
  e.holds = info.holds ? 1 : 0;
  e.weapon = info.weapon;
  std::memcpy(e.pos, info.pos, 12);
  g.share_out.push_back({e, kResends});
  ++g.shares_sent;
}
bool NetRemoteKeyAnalyzer() { return NetIsHost() && g.remote_key; }

bool NetIsClient() { return g_net && g.role_known && !g.host; }

bool NetTakeRemoval(uint32_t prop) { return NetIsClient() && g.remove_now.erase(prop) != 0; }
bool NetIsHost() { return g_net && g.role_known && g.host; }
void NetClientLevelEnd() {
  if (g_net && g.role_known && !g.host) g.level_left = true;
}
int NetLevelLeftBy() { return NetIsHost() ? g.level_left_by : -1; }
bool NetAllLeftLevel(uint8_t* base) {
  if (!NetIsHost()) return false;
  for (int i = 0; i < 4; ++i)
    if (i != LocalPlayerIndex(base) && NetPlayerPresent(base, i) && !g.level_left_from[i]) return false;
  return true;
}

uint32_t FindThrown(uint8_t* base, uint32_t id, uint32_t prop, int depth) {
  for (int n = 0; prop != 0 && n < 3000; ++n, prop = LD32(base, prop + 40)) {
    if (base[prop] == 4 && LD32(base, prop + 64) == id) return prop;
    if (depth < 3 && LD32(base, prop + 36) != 0)
      if (const uint32_t child = FindThrown(base, id, LD32(base, prop + 36), depth + 1)) return child;
  }
  return 0;
}

// The match's message about a throw knows three items, the mines: any other
// gadget (Silo's plastique, Frigate's tracker) came here as a timed mine, and
// the scripts that ask for the item found none: on Agent Silo's countdown began
// on the thrower's PC only (2026-12-23). The copy is made again as the item it
// is, with the model and the time to arm of the throw's code (sub_820A8248).
uint32_t RemakeThrown(PPCContext& frame_ctx, uint8_t* base, uint32_t prop, uint32_t item) {
  const uint32_t old = LD32(base, prop + 8);
  if (old == 0 || base[old + 128] == item) return prop;
  int model;
  uint8_t arm = 180;
  switch (item) {
    case 27: model = 201; break;
    case 28: model = 200; break;
    case 29: model = 199; break;
    case 33: model = 226; break;
    case 34: model = 273; arm = 1; break;
    case 47: model = 245; arm = 1; break;
    case 48: model = 246; arm = 1; break;
    default: return prop;
  }
  GuestFrame call(frame_ctx);
  PPCContext& ctx = frame_ctx;
  ctx.r3.s64 = model;
  ctx.r4.u64 = item;
  sub_820E2BE8(ctx, base);  // makes a weapon object and its prop
  const uint32_t obj = ctx.r3.u32, made = obj != 0 ? LD32(base, obj + 16) : 0;
  if (made == 0) return prop;
  base[obj + 130] = 0;
  base[obj + 131] = arm;
  const auto put32 = [&](uint32_t at, uint32_t v) {
    v = __builtin_bswap32(v);
    std::memcpy(base + at, &v, 4);
  };
  put32(obj + 100, (LD32(base, obj + 100) & 0x1FFFFu) | (LD32(base, old + 100) & ~0x1FFFFu));  // its thrower
  std::memcpy(base + obj + 136, base + old + 136, 4);
  std::memcpy(base + made + 64, base + prop + 64, 4);  // its id
  std::memcpy(base + made + 12, base + prop + 12, 16);  // place and floor tile
  put32(prop + 64, 0xFFFFFFFFu);
  const int was = base[old + 128];
  ctx.r3.u64 = made;
  sub_820CCB68(ctx, base);  // into the prop list
  ctx.r3.u64 = made;
  sub_820CCA18(ctx, base);  // enabled
  ctx.r3.u64 = old;
  ctx.r4.u64 = 1;
  sub_820E0358(ctx, base);  // the copy goes, its prop too
  REXKRNL_INFO("GECOOP net: thrown item {} was a copy of item {} here; made again ({:08X} for {:08X})", item, was, made, prop);
  return made;
}

// Put this PC's copy of a thrown item where the thrower's PC has it. False:
// no copy here (yet).
bool ApplyStuck(PPCContext& frame_ctx, uint8_t* base, const StuckEntry& e) {
  uint32_t prop = FindThrown(base, e.id, LD32(base, kPropList), 0);
  if (e.prop != 0) {
    // The key: the match's message about the throw makes no copy of it. The
    // level's own was taken out here when that Bond picked it up; it is no
    // longer carried, and comes back where it was thrown.
    if (base[e.prop] != 4 || LD32(base, e.prop + 8) == 0 || base[LD32(base, e.prop + 8) + 128] != e.weapon) return false;
    prop = e.prop;
    g.held_by.erase(prop);
    bool active = false;
    uint32_t p = LD32(base, kPropList);
    for (int n = 0; p != 0 && n < 4000 && !active; ++n, p = LD32(base, p + 40)) active = p == prop;
    if (!active) {
      GuestFrame call(frame_ctx);
      frame_ctx.r3.u64 = prop;
      sub_820CCB68(frame_ctx, base);  // into the prop list
      frame_ctx.r3.u64 = prop;
      sub_820CCA18(frame_ctx, base);  // enabled
    }
  }
  else if (prop != 0) {
    prop = RemakeThrown(frame_ctx, base, prop, e.weapon);
  }
  const uint32_t obj = prop != 0 ? LD32(base, prop + 8) : 0;
  if (obj == 0 || LD32(base, obj + 20) == 0) return false;
  const uint32_t was_flags = LD32(base, obj + 100), was_parent = LD32(base, prop + 32);
  const auto put32 = [&](uint32_t at, uint32_t v) {
    v = __builtin_bswap32(v);
    std::memcpy(base + at, &v, 4);
  };
  GuestFrame call(frame_ctx);
  PPCContext& ctx = frame_ctx;
  if ((was_flags & 0x40) && was_parent != e.parent) {
    REXKRNL_WARN("GECOOP net: item {} (id {:X}) hangs on {:08X} here, on {:08X} on its thrower's PC; left", e.weapon, e.id,
                 was_parent, e.parent);
    return true;
  }
  if (!(was_flags & 0x40)) {
    if (was_flags & 0x80) {  // still flying here
      ctx.r3.u64 = LD32(base, obj + 108);
      if (ctx.r3.u32 != 0) sub_820D4870(ctx, base);  // projectileFree
      put32(obj + 108, 0);
      put32(obj + 100, was_flags & ~0x80u);
    }
    std::memcpy(base + obj + 24, e.mtx, 64);
    std::memcpy(base + obj + 88, e.pos, 12);
    std::memcpy(base + prop + 12, e.pos, 12);
    // One that hangs on a prop has no floor tile of its own.
    uint32_t stan;
    std::memcpy(&stan, e.stan, 4);
    if (stan != 0) std::memcpy(base + prop + 24, e.stan, 4);
    if (e.parent == 0 && LD32(base, prop + 24) != 0) {
      ctx.r3.u64 = obj;
      sub_820D4D08(ctx, base);  // its collision and rooms, as for a moved tank
      ctx.r3.u64 = obj;
      sub_820D0458(ctx, base);
    }
    const uint32_t pobj = e.parent != 0 && (base[e.parent] == 1 || base[e.parent] == 2) ? LD32(base, e.parent + 8) : 0;
    const uint32_t model = pobj != 0 ? LD32(base, pobj + 20) : 0;
    if (model != 0 && LD32(base, model + 8) != 0) {
      // objEmbed (sub_820D7648) wants the prop on screen and reads its drawn
      // matrices (model+12), which may not exist here: plain ones for the
      // call, then the thrower's own result.
      static uint32_t plain = 0;
      constexpr uint32_t kParts = 128;
      if (plain == 0) {
        plain = rex::system::kernel_state()->memory()->SystemHeapAlloc(kParts * 64);
        if (plain == 0) return true;
        std::memset(base + plain, 0, kParts * 64);
        for (uint32_t k = 0; k < kParts; ++k)
          for (uint32_t d = 0; d < 4; ++d) put32(plain + 64 * k + 20 * d, 0x3F800000u);
      }
      const uint32_t drawn = LD32(base, model + 12);
      const uint8_t seen = base[e.parent + 1] & 2;
      put32(model + 12, plain);
      base[e.parent + 1] |= 2;
      ctx.r3.u64 = prop;
      ctx.r4.u64 = e.parent;
      ctx.r5.u64 = model;
      ctx.r6.u64 = LD32(base, model + 8) + e.node;
      __imp__sub_820D7648(ctx, base);
      const bool stuck = ctx.r3.u32 != 0;
      put32(model + 12, drawn);
      if (!seen) base[e.parent + 1] &= uint8_t(~2);
      if (!stuck) REXKRNL_WARN("GECOOP net: item {} (id {:X}) could not be put on {:08X}", e.weapon, e.id, e.parent);
    }
  }
  if ((LD32(base, obj + 100) & 0x40) && LD32(base, obj + 108) != 0) std::memcpy(base + LD32(base, obj + 108) + 4, e.embed, 64);
  REXKRNL_INFO("GECOOP net: item {} (id {:X}, prop {:08X}) put where its thrower has it, on {:08X} (here: {} {:08X})",
               e.weapon, e.id, prop, e.parent, (was_flags & 0x80) ? "flying" : "still, on", was_parent);
  return true;
}

// Shares and thrown items have no answer that says they came; the receiver
// drops the ones it knows. They go out every 4 frames: four times at once, then
// every 12 frames for 20 s, so a network that drops out for a while doesn't
// lose a key for good (they went out for 0.27 s in all until 2026-12-27).
bool ResendNow(int left) { return left > kResends - 4 || left % 3 == 0; }

template <typename Entry>
void SendEntries(uint8_t* base, const sockaddr_in& to, int type, const std::vector<Entry>& list, size_t per_packet) {
  std::vector<uint8_t> pkt;
  for (size_t at = 0; at < list.size(); at += per_packet) {
    const size_t n = std::min(per_packet, list.size() - at);
    const Header h = MakeHeader(base, decltype(kShare)(type), uint16_t(n));
    pkt.resize(sizeof(h) + n * sizeof(Entry));
    std::memcpy(pkt.data(), &h, sizeof(h));
    std::memcpy(pkt.data() + sizeof(h), list.data() + at, n * sizeof(Entry));
    SendTo(to, pkt.data(), pkt.size());
  }
}

void StuckFrame(PPCContext& ctx, uint8_t* base) {
  for (auto it = g.stuck_in.begin(); it != g.stuck_in.end();) {
    if (ApplyStuck(ctx, base, it->e)) {
      g.stuck_placed.insert(it->e.id);
      it = g.stuck_in.erase(it);
    } else if (--it->sends_left <= 0) {
      REXKRNL_WARN("GECOOP net: item {} (id {:X}) thrown by player {} was never seen here", it->e.weapon, it->e.id,
                   it->e.id & 3);
      it = g.stuck_in.erase(it);
    } else {
      ++it;
    }
  }
  if (g.stuck_out.empty() || LD32(base, kLevelFrame) % 4 != 0 || (g.host && g.clients.empty())) return;
  const auto send = [&](const sockaddr_in& to, int skip) {
    std::vector<StuckEntry> list;
    for (const auto& p : g.stuck_out)
      if (int(p.e.id & 3) != skip && ResendNow(p.sends_left)) list.push_back(p.e);
    SendEntries(base, to, kStuck, list, 7);
  };
  if (g.host) {
    for (auto& [player, addr] : g.clients) send(addr, player);
  } else {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
    to.sin_addr.s_addr = htonl(g.host_ip);
    send(to, -1);
  }
  for (auto& p : g.stuck_out) --p.sends_left;
  g.stuck_out.erase(std::remove_if(g.stuck_out.begin(), g.stuck_out.end(),
                                   [](const State::PendingStuck& p) { return p.sends_left <= 0; }),
                    g.stuck_out.end());
}

// Shares waiting to go out, every 4 frames: a client's to the host; the
// host's own and the ones it passes on to every client but the one it came from.
void SendShares(uint8_t* base) {
  if (g.share_out.empty() || LD32(base, kLevelFrame) % 4 != 0 || !g.role_known) return;
  if (g.host && g.clients.empty()) return;  // nobody has joined yet: they wait
  auto send = [&](const sockaddr_in& to, int skip) {
    std::vector<ShareEntry> list;
    for (const auto& p : g.share_out)
      if (int(p.e.origin) != skip && ResendNow(p.sends_left)) list.push_back(p.e);
    SendEntries(base, to, kShare, list, 32);
  };
  if (g.host) {
    for (auto& [player, addr] : g.clients) send(addr, player);
  } else {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
    to.sin_addr.s_addr = htonl(g.host_ip);
    send(to, -1);
  }
  for (auto& p : g.share_out) --p.sends_left;
  g.share_out.erase(std::remove_if(g.share_out.begin(), g.share_out.end(),
                                   [](const State::PendingShare& p) { return p.sends_left <= 0; }),
                    g.share_out.end());
}

static int g_port_tries = 0;  // times the channel could not be opened again this mission
static std::chrono::steady_clock::time_point g_port_next;

// Host, back in the menus: the mission's end goes out for a while longer. A
// guest whose connection was down just then got the match's end from the game
// but not the result: Game Over instead of its report, and nothing saved.
struct Ending {
  Socket sock = kNoSocket;
  struct Guest {
    sockaddr_in addr;
    uint16_t run[2];  // Header::run and echo: without them the guest takes it for an old packet
  };
  std::vector<Guest> to;
  std::vector<uint8_t> result, stats;
  std::chrono::steady_clock::time_point until, next;
} g_ending;
static void EndEnding() {
  if (g_ending.sock != kNoSocket) CloseSocket(g_ending.sock);
  g_ending = {};
}
void NetMenuTick(bool starting) {
  if (g_ending.sock == kNoSocket) return;
  const auto now = std::chrono::steady_clock::now();
  // Not once the next mission's countdown runs: the same mission again would
  // take it for its own end.
  if (starting || now >= g_ending.until) return EndEnding();
  if (now < g_ending.next) return;
  g_ending.next = now + std::chrono::milliseconds(150);
  double delay = 0;
  for (const auto& to : g_ending.to)
    for (auto* pkt : {&g_ending.stats, &g_ending.result}) {
      if (pkt->size() < sizeof(Header) || !ImpairPacket(delay, pkt->size())) continue;
      std::memcpy(pkt->data() + offsetof(Header, run), to.run, sizeof(to.run));
      sendto(g_ending.sock, reinterpret_cast<const char*>(pkt->data()), int(pkt->size()), 0,
             reinterpret_cast<const sockaddr*>(&to.addr), sizeof(to.addr));
    }
}

void NetStageStart(uint8_t* base) {
  (void)base;
  EndEnding();  // (the port is this mission's)
  if (!g_net && g.host && g.sock != kNoSocket && !g.clients.empty() && !g.result_packet.empty()) {
    const auto now = std::chrono::steady_clock::now();
    g_ending = {g.sock, {}, g.result_packet, g.stats_packet, now + std::chrono::seconds(20), now};
    for (const auto& [player, addr] : g.clients) g_ending.to.push_back({addr, {Run(), g.run_of[AddressKey(addr)]}});
    g.sock = kNoSocket;
  }
  Close();
  g_port_tries = 0;
  if (g_net && !Open()) g_port_next = std::chrono::steady_clock::now() + std::chrono::seconds(1);
}

// The channel's port was taken when the mission began (another program, or a
// game still closing). Without the channel nothing passes between the PCs and the
// mission could never end. Tried again every second; a guest takes any other
// port, and a host that still has none after 15 s ends the mission.
bool NetPortRetry() {
  const auto now = std::chrono::steady_clock::now();
  if (now < g_port_next) return false;
  g_port_next = now + std::chrono::seconds(1);
  ++g_port_tries;
  const bool ok = Open() || (g.role_known && !g.host && Open(true));
  if (ok) REXKRNL_INFO("GECOOP net: the channel opened at try {}", g_port_tries + 1);
  return ok;
}
bool NetPortTaken() { return g_net && g.sock == kNoSocket && g_port_tries >= 1; }
bool NetPortGivenUp() { return NetIsHost() && g.sock == kNoSocket && g_port_tries >= 15; }
// Taken by another program, or refused for another reason (Windows keeps some
// ports for itself).
bool NetPortInUse() {
#ifdef _WIN32
  return g_open_error == WSAEADDRINUSE;
#else
  return g_open_error == EADDRINUSE;
#endif
}
// Client: the host never answered on the channel (it could not open its own, or
// a firewall is in between).
bool NetNoAnswer() { return NetIsClient() && !g.acked; }
// 0: nothing to say; 1: the host has not answered for 12 s (a slower PC takes a
// few seconds longer to load the level); 2: another version of the game.
int NetNoChannel() {
  if (!g_net || g.sock == kNoSocket || !g.role_known) return 0;
  if (g.other_version && (g.host || !g.acked)) return 2;
  if (!NetNoAnswer() || g.asked == std::chrono::steady_clock::time_point{}) return 0;
  return std::chrono::steady_clock::now() - g.asked >= std::chrono::seconds(12) ? 1 : 0;
}
int NetSlow() {
  if (!g_net || !g.role_known || g.result != 0) return -1;  // (at the end the host may already have left)
  if (!g.host) {
    if (!g.acked) return -1;
    const auto it = g.heard.find(0);
    const bool quiet = it != g.heard.end() && std::chrono::steady_clock::now() - it->second.first > std::chrono::seconds(3);
    return g.host_slow || quiet ? 0 : -1;
  }
  for (const auto& [player, l] : g.links) {
    // Not one that has gone quiet: it left, or its game closed.
    const auto it = g.heard.find(player);
    const bool quiet = it == g.heard.end() || std::chrono::steady_clock::now() - it->second.first > std::chrono::seconds(3);
    if (l.slow && !quiet) return player;
  }
  return -1;
}
int NetPort() { return REXCVAR_GET(ge_coop_net_port); }

// This PC's Bond in Streets' tank (move mode 0x82F1F8D4 = 1, the tank under
// him 0x82F1F8DC; this PC's Bond's own after every tick, TankTickEnd): the
// tank to the others every frame, then where it stopped for 60 frames.
void TankSend(uint8_t* base) {
  if (!g.role_known) return;
  const int me = LocalPlayerIndex(base);
  if (me < 0) return;
  uint32_t prop = 0;
  uint8_t driving = 0;
  if (LD32(base, 0x82F1F8D4u) == 1 && LD32(base, 0x82F1F8DCu) != 0) {
    prop = LD32(base, 0x82F1F8DCu);
    driving = 1;
    g.tank_out = prop;
    g.tank_out_left = 60;
  } else if (g.tank_out_left > 0) {
    prop = g.tank_out;
    --g.tank_out_left;
  }
  if (prop == 0 || base[prop] != 1) return;
  const uint32_t obj = LD32(base, prop + 8);
  if (obj == 0 || base[obj + 3] != 45) return;
  TankEntry e{};
  e.prop = prop;
  e.origin = uint8_t(me);
  e.driving = driving;
  std::memcpy(e.pos, base + prop + 0x0C, 12);
  std::memcpy(e.stan, base + prop + 0x18, 4);
  std::memcpy(e.rooms, base + prop + 0x30, 8);
  std::memcpy(e.mtx, base + obj + 0x18, 64);
  std::memcpy(e.rpos, base + obj + 0x58, 12);
  std::memcpy(e.tail, base + obj + kTankTail, kTankTailSize);
  uint8_t pkt[sizeof(Header) + sizeof(TankEntry)];
  const Header h = MakeHeader(base, kTank, 1);
  std::memcpy(pkt, &h, sizeof(h));
  std::memcpy(pkt + sizeof(h), &e, sizeof(e));
  if (g.host) {
    for (auto& [player, addr] : g.clients) SendTo(addr, pkt, sizeof(pkt));
  } else {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
    to.sin_addr.s_addr = htonl(g.host_ip);
    SendTo(to, pkt, sizeof(pkt));
  }
  if (g.tanks_sent++ % 600 == 0)
    REXKRNL_INFO("GECOOP net: this PC's Bond {} the tank {:08X} ({} sent)", driving ? "drives" : "got out of", prop,
                 g.tanks_sent);
}

namespace {
double TankAge() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - g.tank_in_at).count();
}
}  // namespace

void NetThrownBlown(uint8_t* base, uint32_t id) {
  if (!g_net || int32_t(id) < 0) return;
  const uint32_t prop = FindThrown(base, id, LD32(base, kPropList), 0);
  if (prop == 0 || LD32(base, prop + 32) == 0) return;
  const uint32_t obj = LD32(base, prop + 8);
  if (obj == 0 || (LD32(base, obj + 100) & 4)) return;
  const uint32_t flags = __builtin_bswap32(LD32(base, obj + 100) | 4u);  // removed at its next update
  std::memcpy(base + obj + 100, &flags, 4);
  REXKRNL_INFO("GECOOP net: item id {:X} on {:08X} went off on its thrower's PC; removed here", id, LD32(base, prop + 32));
}

bool NetTankDrivenElsewhere() {
  return g_net && g.tank_in_valid && g.tank_in.driving != 0 && TankAge() < 0.5;
}

bool NetDrivesTank(int player) { return NetTankDrivenElsewhere() && int(g.tank_in.origin) == player; }

bool NetApplyTank(PPCContext& ctx, uint8_t* base, uint32_t prop) {
  if (!g_net || !g.tank_in_valid || g.tank_in.prop != prop || base[prop] != 1) return false;
  if (TankAge() > (g.tank_in.driving ? 0.5 : 1.5)) return false;
  const uint32_t obj = LD32(base, prop + 8);
  if (obj == 0 || base[obj + 3] != 45) return false;
  const TankEntry& e = g.tank_in;
  std::memcpy(base + prop + 0x0C, e.pos, 12);
  std::memcpy(base + prop + 0x18, e.stan, 4);
  SetRooms(ctx, base, prop, e.rooms);
  std::memcpy(base + obj + 0x18, e.mtx, 64);
  std::memcpy(base + obj + 0x58, e.rpos, 12);
  std::memcpy(base + obj + kTankTail, e.tail, kTankTailSize);
  if (g.tanks_applied++ % 600 == 0)
    REXKRNL_INFO("GECOOP net: tank {:08X} from player {}'s PC ({}, {} applied)", prop, e.origin,
                 e.driving ? "driving" : "stopped", g.tanks_applied);
  return true;
}

void NetFrame(PPCContext& ctx, uint8_t* base) {
  ImpairFrame(ctx, base);
  if (!g_net) {
    if (g.sock != kNoSocket) Close();
    return;
  }
  if (!g.role_known) {
    g.host_ip = rex::kernel::xam::GeLanReachableAddress(SessionHostXnAddr(base));
    if (g.host_ip == 0) return;
    g.host = g.host_ip == rex::kernel::xam::GeLanAddressInUse();
    g.role_known = true;
    REXKRNL_INFO("GECOOP net: this PC is the {} (session host {}.{}.{}.{}, session record {:08X})",
                 g.host ? "host" : "client", g.host_ip >> 24, (g.host_ip >> 16) & 255, (g.host_ip >> 8) & 255,
                 g.host_ip & 255, LD32(base, kCurrentSession));
  }
  if (g.sock == kNoSocket && !NetPortRetry()) return;
  SendHeld();
  Receive(base);
  const uint32_t frame = LD32(base, kLevelFrame);
  if (REXCVAR_GET(ge_coop_test_god)) {
    const int me = LocalPlayerIndex(base);
    const uint32_t player = me >= 0 ? LD32(base, kPlayerTable + 4 * me) : 0;
    if (player != 0) {
      const uint32_t one = __builtin_bswap32(0x3F800000u);  // 1.0f, big-endian
      std::memcpy(base + player + 484, &one, 4);             // health
    }
  }
  TestHit(ctx, base);
  if (REXCVAR_GET(ge_coop_test_door) >= 0) {
    const int32_t id = REXCVAR_GET(ge_coop_test_door);
    REXCVAR_SET(ge_coop_test_door, -1);
    uint32_t prop;
    {
      ge::coop::GuestFrame call(ctx);
      sub_820CCA38(ctx, base);  // every prop
      prop = ctx.r3.u32;
    }
    int n = 0;
    while (prop != 0 && n++ < 4000 && !(base[prop] == 2 && int32_t(LD32(base, prop + 56)) == id))
      prop = LD32(base, prop + 40);
    if (prop != 0 && base[prop] == 2) {
      const bool direct = REXCVAR_GET(ge_coop_test_door_direct);
      ge::coop::GuestFrame call(ctx);
      if (direct) {
        ctx.r3.u64 = LD32(base, prop + 8);
        ctx.r4.u64 = 1;  // opening
        sub_820DE8C0(ctx, base);  // doorActivate, as the AI's door commands and guards call it
      } else {
        ctx.r3.u64 = prop;
        sub_820DF1B8(ctx, base);
      }
      REXKRNL_INFO("GECOOP test: door {} (prop {:08X}) activated {}", id, prop, direct ? "as a script does" : "as a player does");
    } else {
      REXKRNL_INFO("GECOOP test: no door {}", id);
    }
  }
  if (REXCVAR_GET(ge_coop_test_obj) >= 0) {
    const int want = REXCVAR_GET(ge_coop_test_obj);
    REXCVAR_SET(ge_coop_test_obj, -1);
    uint32_t prop = LD32(base, kPropList), found = 0;
    int k = 0;
    for (int n = 0; prop != 0 && n < 4000 && found == 0; ++n, prop = LD32(base, prop + 40)) {
      if (base[prop] != 1 || LD32(base, prop + 8) == 0) continue;
      GuestFrame call(ctx);
      ctx.r3.u64 = LD32(base, prop + 8);
      sub_820DAE70(ctx, base);  // can be damaged
      if (ctx.r3.u32 != 0 && k++ == want) found = prop;
    }
    if (want >= 0x10000 && ObjectProp(base, 0x82000000u + uint32_t(want))) found = 0x82000000u + uint32_t(want);
    if (found != 0) TestDestroy(ctx, base, found, want);
    else REXKRNL_INFO("GECOOP test: no object {}", want);
  }
  if (REXCVAR_GET(ge_coop_test_obj_tag) >= 0) {
    const int tag = REXCVAR_GET(ge_coop_test_obj_tag);
    REXCVAR_SET(ge_coop_test_obj_tag, -1);
    uint32_t found = 0;
    {
      GuestFrame call(ctx);
      ctx.r3.u64 = uint32_t(tag);
      sub_820CBF58(ctx, base);  // the object with this tag
      found = ctx.r3.u32 != 0 ? LD32(base, ctx.r3.u32 + 16) : 0;
    }
    if (found != 0) TestDestroy(ctx, base, found, tag);
    else REXKRNL_INFO("GECOOP test: no object with tag {}", tag);
  }
  if (REXCVAR_GET(ge_coop_test_end_level)) {
    REXCVAR_SET(ge_coop_test_end_level, false);
    ge::coop::GuestFrame call(ctx);
    sub_820AE4D0(ctx, base);
  }
  if (g.host) {
    const int bond = REXCVAR_GET(ge_coop_test_bond_hit);
    if (bond >= 0) {
      REXCVAR_SET(ge_coop_test_bond_hit, -1);
      // As a guard's bullet does (sub_8212D5F0): credited to the player it hit, r7 1.
      const double amount = REXCVAR_GET(ge_coop_test_bond_hit_pct) / 100.0;
      const int credit = REXCVAR_GET(ge_coop_test_bond_hit_credit);
      const bool sent = NetHostBondDamage(base, bond, amount, 0.0, 1.0, credit == -2 ? bond : credit, 1);
      if (!sent && bond == LocalPlayerIndex(base)) {  // the host's own Bond: apply here
        DamageEntry d{};
        d.player = uint8_t(bond);
        d.amount = float(amount);
        d.dir2 = 1.f;
        d.credited = credit == -2 ? bond : credit;
        d.kind = 1;
        ClientApplyDamage(ctx, base, d);
      }
      REXKRNL_INFO("GECOOP test: host hits player {} for {:.2f}: {}", bond, amount,
                   sent ? "sent to its PC" : "applied here");
    }
    for (const HitEntry& hit : g.hits_in) HostApplyHit(ctx, base, hit);
    for (const DamageEntry& d : g.shots_in) ClientApplyDamage(ctx, base, d);  // on the host's own Bond
    g.shots_in.clear();
    g.hits_in.clear();
    TestSpawn(ctx, base);
    if (REXCVAR_GET(ge_coop_test_text) >= 0) {
      const uint32_t id = uint32_t(REXCVAR_GET(ge_coop_test_text));
      REXCVAR_SET(ge_coop_test_text, -1);
      NetHostText(base, id, false, false);
      ShowScriptText(ctx, base, id, false);
    }
    HostSend(base);
    HostSendDamage(base);
    HostSendScore(base);
  } else {
    PlayFrame();
    ResolveGuards(ctx, base);
    ApplyEvents(ctx, base);
    if (!g.removals_held.empty() && !HoldRemovals(base)) {
      for (const RemovedEntry& e : g.removals_held) RemoveGuard(base, e);  // (repeats are known)
      g.removals_held.clear();
    }
    ClientSendHits(base);
    for (const DamageEntry& d : g.damage_in) ClientApplyDamage(ctx, base, d);
    g.damage_in.clear();
  }
  if (g.host) {
    for (const ObjHitEntry& e : g.obj_hits_in) {
      if (!ObjectProp(base, e.prop)) continue;
      ApplyObjectDamage(ctx, base, e.prop, e.damage, e.has_pos ? e.pos : nullptr, e.weapon, e.player);
      ++g.obj_hits_applied;
    }
    g.obj_hits_in.clear();
    if (frame % 10 == 3) HostSendDestroyed(base);
  } else {
    ClientSendObjectHits(base);
    ClientApplyDestroyed(ctx, base);
    if (frame % 6 == 2) ClientSendView(base);
  }
  TankSend(base);
  StuckFrame(ctx, base);
  for (const ShareEntry& e : g.share_in) {
    if (e.kind == kShareLimited) {
      auto& has = g.limited[{int(e.origin), uint32_t(e.weapon) & 0xFFu}];
      if (e.seq > has.first) has = {e.seq, e.holds ? int(e.prop) : -1};
      continue;
    }
    ShareInfo info;
    info.prop = e.prop;
    info.objtype = e.objtype;
    info.weapon = e.weapon;
    std::memcpy(info.pos, e.pos, 12);
    info.holds = e.holds != 0;
    if (info.holds && (e.kind == kSharePickup || e.kind == kShareHeld)) g.held_by[e.prop] = e.origin;
    if (!info.holds && MissionItemPickup(info) && (e.kind == kSharePickup || e.kind == kShareHeld))
      g.items_of.insert({uint32_t(info.weapon), int(e.origin)});
    ApplyShare(ctx, base, ShareKind(e.kind), info, e.origin);
    ++g.shares_applied;
  }
  g.share_in.clear();
  SendShares(base);
  if (!g.obj.built) BuildObjTable(ctx, base);
  if (g.host) {
    if (frame % 10 == 0) HostObjectives(ctx, base);
    if (frame % 6 == 3) HostGuns(ctx, base);
  } else {
    ClientApplyObjectives(base);
    ClientAlarm(ctx, base);
    if (frame % 10 == 5) ClientSendObjectives(base);
  }
  if (!g.host && (!g.acked ? frame % 15 == 0 : frame % 120 == 0)) {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
    to.sin_addr.s_addr = htonl(g.host_ip);
    const Header h = MakeHeader(base, kHello, uint16_t(LocalPlayerIndex(base)));
    SendTo(to, &h, sizeof(h));
    if (g.asked == std::chrono::steady_clock::time_point{}) g.asked = std::chrono::steady_clock::now();
  }
  // The host sends to each PC of the match first (four bytes the guest ignores)
  // until it has joined: a firewall that has no rule for this port lets in the
  // guest's HELLO only as the answer to something this PC sent. Setup's rule
  // had only the game's own ports before 0.9.9.
  if (g.host && frame % 30 == 0 && REXCVAR_GET(ge_coop_test_firewall) != 2) {
    for (uint32_t ip : rex::kernel::xam::GeLanPlayingPeers()) {
      sockaddr_in to{};
      to.sin_family = AF_INET;
      to.sin_port = htons(uint16_t(REXCVAR_GET(ge_coop_net_port)));
      to.sin_addr.s_addr = htonl(ip);
      const bool joined = std::any_of(g.clients.begin(), g.clients.end(), [&](const auto& c) {
        return c.second.sin_addr.s_addr == to.sin_addr.s_addr;
      });
      if (!joined) SendTo(to, kMagic, sizeof(kMagic));
    }
  }
  if (frame % 600 == 0) {
    const auto t = std::chrono::steady_clock::now();
    const double ms = Ms(t - g.logged_at);
    std::string links;
    for (const auto& [player, l] : g.links)
      links += fmt::format("; player {}: an update every {:.0f} ms, round trip {:.0f} ms, {:.0f} ms waiting", player,
                           l.interval, l.base < 1e9 ? l.base : 0.0, l.wait);
    if (!g.host && g.newest != 0)
      links = fmt::format("; update {}, shown {:.0f} ms after it came, jitter {:.0f} ms", g.newest,
                          double(ClockMs()) - g.clock_offset - g.play, g.jitter);
    if (g.logged_at != std::chrono::steady_clock::time_point{})
      REXKRNL_INFO("GECOOP net: {:.0f} kbit/s sent{}", double(g.sent_bytes - g.logged_bytes) * 8 / ms, links);
    g.logged_bytes = g.sent_bytes;
    g.logged_at = t;
    REXKRNL_INFO("GECOOP net: {} sent, {} received, {} clients, {} guards from host (frame {}), {} hits applied, "
                 "{} guards removed, {} Bond hits {}, {} guard shots {}, {} guards made during play {}, {} guard "
                 "events {}, {} vehicles, {} refused",
                 g.sent, g.received, g.clients.size(), g.guards.size(), g.guards_frame, g.hits_applied,
                 g.host ? g.removed.size() : g.removals, g.host ? g.damage_sent : g.damage_applied,
                 g.host ? "sent" : "applied", g.shots, g.host ? "fired" : "shown",
                 g.host ? g.next_spawn : g.copies_made, g.host ? "numbered" : "copied",
                 g.host ? g.next_event_seq - 1 : g.events_applied, g.host ? "sent" : "replayed", g.to ? g.to->records[1].size() / sizeof(VehicleEntry) : 0,
                 g.rejected);
  }
  // Silence: a PC that stopped answering (left, crashed, or a broken link).
  const auto now = std::chrono::steady_clock::now();
  if (g.host) {
    for (auto it = g.clients.begin(); it != g.clients.end();) {
      const int player = it->first;
      auto& heard = g.heard[player];
      const auto quiet = std::chrono::duration_cast<std::chrono::seconds>(now - heard.first).count();
      if (quiet >= 5 && !heard.second) {
        heard.second = true;
        REXKRNL_WARN("GECOOP net: nothing from player {} for {} s", player, quiet);
      }
      // Gone for 30 s (left or crashed): stop sending it every guard each
      // frame. Its next HELLO (every 2 s while it runs) joins it again.
      if (quiet >= 30) {
        REXKRNL_WARN("GECOOP net: player {} silent for {} s; no longer sent to (it joins again when it answers)",
                     player, quiet);
        g.links.erase(player);
        it = g.clients.erase(it);
      } else {
        ++it;
      }
    }
  } else if (g.acked) {
    auto& heard = g.heard[0];
    const auto quiet = std::chrono::duration_cast<std::chrono::seconds>(now - heard.first).count();
    if (quiet >= 5 && !heard.second) {
      heard.second = true;
      REXKRNL_WARN("GECOOP net: nothing from the host for {} s", quiet);
    }
  }
}

bool NetApplyGuard(PPCContext& ctx, uint8_t* base, uint32_t prop) {
  if (!NetIsClient()) return false;
  const auto key = g.host_of.find(prop);  // the host guard this PC's guard shows
  if (key == g.host_of.end()) return false;
  const auto it = g.guards.find(key->second.first);
  if (it == g.guards.end() || it->second.spawn != key->second.second) return false;
  // As the host had it at the moment shown (PlayFrame).
  const GuardEntry* from = g.from ? g.from->Guard(key->second) : nullptr;
  const GuardEntry* to = g.to ? g.to->Guard(key->second) : nullptr;
  if (!from) from = to;
  GuardEntry e = from ? *from : it->second;
  float next[2] = {};
  bool moved = false;
  if (const float t = g.between; from && to && to != from && t > 0) {
    if (Near(e.pos, to->pos)) {
      Between(e.pos, to->pos, t, 3);
      Between(e.root + 0x04, to->root + 0x04, t, 4);        // ground, position
      Between(e.root + 0x14, to->root + 0x14, t, 1, true);  // facing
      RootAt(e.root);
      Between(e.ground, to->ground, t, sizeof(e.ground) / 4);
    }
    next[0] = FrameBetween(base, e.anim, to->anim, t);
    next[1] = FrameBetween(base, e.anim + kAnimSlot, to->anim + kAnimSlot, t, 4);
    if (std::memcmp(e.anim, to->anim, 8) == 0 && std::memcmp(e.anim + kAnimSlot, to->anim + kAnimSlot, 4) == 0)
      Between(e.anim + kAnimBlend, to->anim + kAnimBlend, t, 1);
    moved = true;
  }
  if (const uint32_t c = LD32(base, prop + 8); c != 0) SetChrNumber(base, c, e.number);
  const uint32_t model = GuardModel(base, prop);
  // A guard the host made this frame has no animation yet (its AI sets one on
  // its first tick): its model must not be ticked without one (sub_8211A338
  // reads model+0x20). Wait for a later packet.
  uint32_t host_anim;
  std::memcpy(&host_anim, e.anim, 4);
  if (model == 0 || host_anim == 0) return false;
  std::memcpy(base + prop + 0x0C, e.pos, 12);
  std::memcpy(base + prop + 0x18, e.stan, 4);
  SetRooms(ctx, base, prop, e.rooms);
  const uint32_t root = LD32(base, model + 0x10);
  if (root != 0) {
    std::memcpy(base + root, e.root, kRootDataSize);
    std::memcpy(base + model + kAnimOffset, e.anim, kAnimSize);
    if (moved) SetFrames(ctx, base, model, next);
  }
  const uint32_t chr = LD32(base, prop + 8);
  base[chr + 7] = e.action;
  base[chr + 0x0C] = e.fade;
  const uint32_t flags = (LD32(base, chr + 0x14) & ~kSharedChrFlags) | (e.chrflags & kSharedChrFlags);
  const uint32_t flags_be = __builtin_bswap32(flags);
  std::memcpy(base + chr + 0x14, &flags_be, 4);
  std::memcpy(base + chr + 0xFC, e.damage, 8);
  std::memcpy(base + chr + 0x4C, e.aim, 8);
  std::memcpy(base + chr + 0xA4, e.ground, sizeof(e.ground));
  std::memcpy(base + chr + 0xF4, e.shade, sizeof(e.shade));
  if (e.action == kScriptAnim) {
    const uint32_t moves = __builtin_bswap32(e.action_anim & kAnimMoves ? 1u : 0u);
    const uint32_t stays = __builtin_bswap32(e.action_anim & kAnimStays ? 1u : 0u);
    std::memcpy(base + chr + 0x2C, &moves, 4);
    std::memcpy(base + chr + 0x3C, &stays, 4);
  }
  // The attack's animation settings (read when a guard aims: sub_82123F28).
  // Only a pointer into the game's static data is the same on every PC.
  if (e.action_anim >= 0x82000000u && e.action_anim < 0x83000000u) {
    const uint32_t be = __builtin_bswap32(e.action_anim);
    std::memcpy(base + chr + 0x2C, &be, 4);
  }
  // Shots the host's guard fired: set the hands' fire bits so this tick's
  // gunfire (sub_8212E1C8) fires them here too (flash, sound, tracer, bullet
  // marks; the damage they do comes from the host). One frame of a volley per
  // frame here; the gun's own counter goes on from the first.
  if (const auto q = g.volleys.find({e.prop, e.spawn}); q != g.volleys.end()) {
    State::Volley& v = q->second.front();
    if (v.first == 0) {
      v.first = 1;  // begun
      if (v.frames & 0x5555) base[chr + 4] = v.c0;
      if (v.frames & 0xAAAA) base[chr + 5] = v.c1;
      g.fire_target[prop] = v.target;
    }
    if (v.frames & 3) {
      base[chr + 0x13] |= uint8_t((v.frames & 1 ? 8 : 0) | (v.frames & 2 ? 4 : 0));  // hidden: big-endian 16-bit at +0x12
      ++g.shots;
    }
    v.frames >>= 2;
    if (v.frames == 0) q->second.pop_front();
    if (q->second.empty()) g.volleys.erase(q);
  }
  return true;
}

void NetHostGuardFire(uint8_t* base, uint32_t chr, int target) {
  if (!g_net || !g.role_known || !g.host) return;
  const uint8_t bits = base[chr + 0x13] & 0x0C;
  if (bits == 0) return;
  const uint32_t prop = LD32(base, chr + 24);
  g.fire_now[prop] = State::Fire{bits, base[chr + 4], base[chr + 5], uint8_t(target >= 0 && target < 4 ? target : 0xFF)};
  ++g.shots;
}

int NetClientFireTarget(uint32_t prop) {
  const auto it = g.fire_target.find(prop);
  return it == g.fire_target.end() || it->second >= 4 ? -1 : it->second;
}

bool StickyItem(int32_t item) {  // as the object tick's list (0x820E45C0)
  return item == 27 || item == 28 || item == 29 || item == 33 || item == 34 || item == 47 || item == 48 ||
         item == int32_t(kGoldenEyeKey);  // thrown away in Bunker 1 (the level's own object)
}

void NetItemTick(uint8_t* base, uint32_t prop) {
  if (!g_net || !g.role_known) return;
  const uint32_t obj = LD32(base, prop + 8), id = LD32(base, prop + 64);
  if (obj == 0 || int32_t(id) < 0 || int(id & 3) != LocalPlayerIndex(base)) return;
  // Throwing knives too: each PC let them slide its own way over the floor, so
  // they lay in different places to pick up (2026-12-23).
  if (!StickyItem(int8_t(base[obj + 128])) && base[obj + 128] != kThrowingKnife) return;
  const uint32_t flags = LD32(base, obj + 100);
  if (flags & 0x80) {
    g.stuck_flying.insert(id);
    return;
  }
  if (g.stuck_flying.erase(id) == 0) return;
  // A knife in a guard falls with him; the guard is the host's.
  if (const uint32_t on = LD32(base, prop + 32); (flags & 0x40) && on != 0 && (base[on] == 3 || base[on] == 6)) return;
  StuckEntry e{};
  e.id = id;
  e.weapon = base[obj + 128];
  if (e.weapon == kGoldenEyeKey) e.prop = prop;
  std::memcpy(e.pos, base + obj + 88, 12);
  std::memcpy(e.mtx, base + obj + 24, 64);
  std::memcpy(e.stan, base + prop + 24, 4);
  std::memcpy(e.rooms, base + prop + 48, 8);
  const uint32_t parent = LD32(base, prop + 32), own = LD32(base, obj + 20);
  if ((flags & 0x40) && parent != 0 && (base[parent] == 1 || base[parent] == 2) && LD32(base, obj + 108) != 0 && own != 0) {
    const uint32_t model = LD32(base, own + 24), node = LD32(base, own + 28);
    const uint32_t file = model != 0 ? LD32(base, model + 8) : 0;
    if (file != 0 && model == LD32(base, LD32(base, parent + 8) + 20)) {
      e.parent = parent;
      e.node = node - file;
      std::memcpy(e.embed, base + LD32(base, obj + 108) + 4, 64);
    }
  }
  g.stuck_out.push_back({e, kResends});
  REXKRNL_INFO("GECOOP net: item {} (id {:X}) came to rest on {:08X}; the others are told", e.weapon, id, e.parent);
}

bool NetItemUnplaced(uint8_t* base, uint32_t prop) {
  const int32_t id = prop != 0 ? int32_t(LD32(base, prop + 64)) : -1;
  if (!g_net || !g.role_known || id < 0 || (id & 3) == LocalPlayerIndex(base)) return false;
  const uint32_t obj = LD32(base, prop + 8);
  if (obj == 0 || !StickyItem(int8_t(base[obj + 128])) || g.stuck_placed.count(uint32_t(id))) return false;
  if (LD32(base, kPlayerTable + 4 * uint32_t(id & 3)) == 0) return false;
  // If the message never comes it counts as it lies after 5 seconds.
  const auto now = std::chrono::steady_clock::now();
  const auto first = g.stuck_waiting.emplace(uint32_t(id), now).first->second;
  return now - first < std::chrono::seconds(5);
}

void NetKeepRooms(uint8_t* base, uint32_t frame) {
  if (!NetIsClient() || g.rooms_frame == frame) return;
  g.rooms_frame = frame;
  std::memset(g.rooms, 0, sizeof(g.rooms));
  for (uint32_t r = 0; r < 256; ++r)
    if (base[kRoomInfo + kRoomInfoSize * r] != 0) g.rooms[r / 8] |= uint8_t(1u << (r % 8));
}

bool NetClientSeesGuard(uint32_t prop) {
  if (!NetIsHost()) return false;
  const auto now = std::chrono::steady_clock::now();
  for (const auto& [player, v] : g.views)
    if (now - v.at < std::chrono::seconds(1) && v.guards.count(prop)) return true;
  return false;
}

bool NetClientSeesRoom(uint32_t room) {
  if (!NetIsHost() || room > 255) return false;
  const auto now = std::chrono::steady_clock::now();
  for (const auto& [player, v] : g.views)
    if (now - v.at < std::chrono::seconds(1) && (v.rooms[room / 8] & (1u << (room % 8)))) return true;
  return false;
}

void NetClientHit(uint8_t* base, uint32_t prop, int32_t hitpart, uint32_t vec, int32_t weapon, int32_t isplayer) {
  if (!NetIsClient()) return;
  const auto key = g.host_of.find(prop);
  if (key == g.host_of.end()) return;  // not one of the host's guards (yet)
  State::PendingHit p{};
  p.e.seq = g.next_seq++;
  p.e.prop = key->second.first;
  p.e.spawn = key->second.second;
  p.e.hitpart = hitpart;
  p.e.weapon = weapon;
  p.e.isplayer = isplayer;
  const uint32_t shooter = LD32(base, kCurrentPlayerIndex);
  p.e.shooter = uint8_t(shooter < 4 ? shooter : LocalPlayerIndex(base));
  p.e.has_vec = vec != 0;
  if (vec != 0) std::memcpy(p.e.vec, base + vec, 12);
  p.sends_left = 3;
  g.hits_out.push_back(p);
  REXKRNL_INFO("GECOOP net: hit guard {:08X} (part {}, weapon {}) sent to the host", prop, hitpart, weapon);
}

void NetHostRemoved(uint8_t* base, uint32_t prop) {
  if (!g_net || !g.role_known || !g.host) return;
  RemovedEntry r;
  r.prop = prop;
  r.frame = LD32(base, kLevelFrame);
  const auto sp = g.spawn_of.find(prop);
  r.spawn = sp != g.spawn_of.end() ? sp->second : 0;
  g.removed.push_back(r);
  g.removed_new = true;
  REXKRNL_INFO("GECOOP net: guard {:08X} removed", prop);
}

bool NetHostBondDamage(uint8_t* base, int player, double amount, double dir1, double dir2, int32_t credited,
                       int32_t kind) {
  if (!g_net || !g.role_known || !g.host || player < 0 || player >= 4) return false;
  if (g.clients.find(player) == g.clients.end()) return false;
  State::PendingDamage d{};
  d.e.seq = g.next_damage_seq++;
  d.e.player = uint8_t(player);
  d.e.amount = float(amount);
  d.e.dir1 = float(dir1);
  d.e.dir2 = float(dir2);
  d.e.credited = credited;
  d.e.kind = kind;
  d.sends_left = 3;
  g.damage_out.push_back(d);
  ++g.damage_sent;
  static int logged = 0;
  if (logged++ < ge::coop::LogLimit(40)) REXKRNL_INFO("GECOOP net: guard hit player {} for {:.3f}, sent to its PC", player, amount);
  return true;
}

// Friendly fire: this PC's Bond shot another PC's Bond, or (on the host) a guest's
// shot arrived. The hit is worked out once, on the shooter's PC; the damage is
// taken once, on the PC of the Bond that was hit, with the call a guard's hit
// uses. That message is as old as co-op, so a Bond on v0.9.11 is hurt too; its
// own shots at the others are dropped on its PC, as in that version.
void NetBondShot(uint8_t* base, int player, double amount, double dir1, double dir2) {
  if (!g_net || !g.role_known || player < 0 || player > 3) return;
  if (g.host) {
    // Every Bond's shots and blasts at another come through here. A guest's PC
    // can't tell them from a guard's hit, so the host leaves them out.
    if (SafeFromMates(base, player)) return;
    if (player == LocalPlayerIndex(base)) {
      DamageEntry d{};
      d.player = uint8_t(player);
      d.amount = float(amount), d.dir1 = float(dir1), d.dir2 = float(dir2);
      d.credited = player;  // as a guard's hit: the match then tells the others about it
      d.kind = 1;
      g.shots_in.push_back(d);
    } else {
      NetHostBondDamage(base, player, amount, dir1, dir2, player, 1);
    }
    return;
  }
  State::PendingHit p{};
  p.e.seq = g.next_seq++;
  p.e.prop = uint32_t(player);
  p.e.hitpart = kBondPart;
  p.e.shooter = uint8_t(LocalPlayerIndex(base));
  p.e.has_vec = 1;
  const float v[3] = {float(amount), float(dir1), float(dir2)};
  std::memcpy(p.e.vec, v, sizeof(v));
  p.sends_left = 3;
  g.hits_out.push_back(p);
}

bool NetScore(uint32_t (&kills)[4], uint32_t (&deaths)[4]) {
  const bool sent = g.role_known && !g.host && g.score_known;
  for (int i = 0; i < 4; ++i) {
    kills[i] = sent ? g.score.kills[i] : BondKills(i);
    deaths[i] = sent ? g.score.deaths[i] : BondDeaths(i);
  }
  return sent || NetIsHost();
}

}  // namespace ge::coop
