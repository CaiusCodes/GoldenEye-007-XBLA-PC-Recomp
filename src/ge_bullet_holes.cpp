// ge_bullet_holes.cpp
//
// Bullet holes (every impact mark the game leaves on walls and objects) show in
// both graphics modes.
//
// Rare's XBLA code keeps two lists of holes, one per graphics mode, picked by
// the old-graphics byte (0x82F0DF11): sub_82143A68 allocates both at stage start
// (100 entries of 124 bytes each, pointers at 0x83063B20 remastered /
// 0x83063B24 classic, next-slot counters at 0x83063B8C / 0x83063B90), and the
// create (sub_82141A98, N64 explosionCreateBulletImpact), draw, fade and clear
// functions all use the list of the mode the game is in. A wall shot is traced
// against that mode's own collision mesh (sub_821131A8: classic *0x82F6D970,
// remastered *0x82F6D97C, both loaded the whole level), so each list fits the
// walls its own mode draws. Toggle Graphics hides the other list's holes; they
// come back on toggling back. The original XBLA release does the same.
//
// Here every new hole is also put in the other mode's list:
//  - a hole on an object (a door, a crate, a held gun) is copied as it is: it
//    is kept in the object's own space (the object's _hits mesh, the same in
//    both modes) and each mode maps it onto its own model when drawing;
//  - a hole on a wall is moved onto the other mode's surface: a short ray
//    through the hit, along the hit's normal, is traced against the other mode's
//    collision mesh with the game's own trace (sub_8209BED8), and the hole is
//    rebuilt there, facing that surface, exactly as the create builds it. If the
//    other mode has no surface facing the same way close by (geometry only one
//    mode has), that mode gets no copy, so no hole floats in the air. The
//    copy takes the picture that mode's surface gives (the two modes can give
//    the same wall different marks), at the same place in the surface's list
//    of pictures as the original took at random.
// The copy keeps the hole's colours and uses no random numbers, and
// nothing about the shot itself changes (what it hits, damage, sound), so it is
// purely what each player sees on their own screen (LAN players can be in
// different modes; nothing here is sent over the network). Nothing happens when
// the mode is toggled.
//
// Clearing holes (sub_821414D8, used when glass breaks, including the door
// windows of ge_hit_fixes.cpp) clears both lists, so a broken window leaves no
// holes floating in the other mode (the original left them there).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "ge_guest_memory.h"
#include "ge_init.h"  // PPCRegister/PPCContext + generated function decls
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging/api.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

REXCVAR_DEFINE_BOOL(ge_shared_holes, true, "Gameplay",
                    "Bullet holes made in one graphics mode (classic or remastered) show in the other one too");
REXCVAR_DEFINE_BOOL(ge_hole_log, false, "Diagnostics",
                    "Test-only: log each bullet hole copied to the other graphics mode");

namespace {

inline uint32_t LD32(uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
inline uint64_t LD64(uint8_t* b, uint32_t ga) {
  uint64_t v;
  std::memcpy(&v, b + ga, 8);
  return __builtin_bswap64(v);
}
inline uint16_t LD16(uint8_t* b, uint32_t ga) {
  uint16_t v;
  std::memcpy(&v, b + ga, 2);
  return __builtin_bswap16(v);
}
inline float LDF(uint8_t* b, uint32_t ga) {
  const uint32_t v = LD32(b, ga);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
inline void ST32(uint8_t* b, uint32_t ga, uint32_t val) {
  const uint32_t v = __builtin_bswap32(val);
  std::memcpy(b + ga, &v, 4);
}
inline void ST16(uint8_t* b, uint32_t ga, uint16_t val) {
  const uint16_t v = __builtin_bswap16(val);
  std::memcpy(b + ga, &v, 2);
}
inline void STF(uint8_t* b, uint32_t ga, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  ST32(b, ga, v);
}
// The same, on a 124-byte entry copied out of guest memory (big-endian).
inline float EF(const uint8_t* e, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, e + at, 4);
  v = __builtin_bswap32(v);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
inline void ESF(uint8_t* e, uint32_t at, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(e + at, &v, 4);
}

constexpr uint32_t kOldGraphics = 0x82F0DF11u;  // byte: nonzero = classic
constexpr uint32_t kLists = 0x83063B20u;        // u32[2]: hole list per mode (0 remastered, 1 classic)
constexpr uint32_t kNextSlot = 0x83063B8Cu;     // u32[2]: next slot to fill per mode
constexpr uint32_t kCollision[2] = {0x82F6D97Cu, 0x82F6D970u};  // u32: level collision per mode
constexpr uint32_t kImpactTypes = 0x82DEE3E8u;  // 12 bytes per type: f32 width, f32 height, ...
constexpr uint32_t kRoomScale = 0x82857F40u;    // f32: world units -> room units
constexpr uint32_t kRooms = 0x82F6539Cu;        // u32: rooms, 24 bytes each, position at +12
constexpr uint32_t kTraceUnit = 0x82000F40u;    // f32: times sub_821130E0(), one trace unit in world units
constexpr uint32_t kTinyNormal = 0x82016178u;   // f64: the create's "too short" limit
// u32 per surface kind (the byte the trace reports, HIT_DEFAULT, HIT_STONE ...
// in the game's own names): a record with +4 the address of that surface's
// hole pictures (u8 each) and +10 their count (s16, 0 = no holes, as water).
// The fire code (sub_820CD078) picks one of them at random for a wall hole.
constexpr uint32_t kSurfaceHoles = 0x82DEEC30u;
constexpr uint32_t kSurfaceKinds = 13;

constexpr uint32_t kEntrySize = 124, kEntries = 100;
// Entry: +0 s16 room (negative = empty), +2 s16 impact type, +4 four vertices of
// 28 bytes (f32 x, y, z, then texture coordinates and colour; the last byte is
// alpha), +116 object prop (0 = wall), +120 s8 model node, +121 s8 clear group.
constexpr uint32_t kVerts = 4, kVertSize = 28, kProp = 116, kClearGroup = 121;

// How far either side of a wall hit the other mode's surface may be, in hole
// widths, and how far its facing may turn (cosine).
constexpr float kReachWidths = 6.0f;
constexpr float kMinFacing = 0.5f;

// The create's quad on a wall: centre +-width along u, +-height along v, where
// u lies flat and v runs up the surface (sub_82141A98, N64 explosion.c).
// Vertex order: -u-v, -u+v, +u+v, +u-v.
void BuildQuad(uint8_t* e, const float c[3], const float n[3], float w, float h, double tiny) {
  float u[3], v[3];
  const float hor = std::sqrt(n[0] * n[0] + n[2] * n[2]);
  if (hor < tiny) {
    u[0] = 1.0f, u[1] = 0.0f, u[2] = 0.0f;
    v[0] = 0.0f, v[1] = 0.0f, v[2] = 1.0f;
  } else {
    const float k = 1.0f / hor;
    const float a = n[0] * k, b = n[2] * k;
    u[0] = b, u[1] = 0.0f, u[2] = -a;
    v[0] = a * n[1], v[1] = -hor, v[2] = b * n[1];
  }
  const float su[4] = {-1, -1, 1, 1}, sv[4] = {-1, 1, 1, -1};
  for (uint32_t i = 0; i < kVerts; ++i)
    for (int j = 0; j < 3; ++j) ESF(e, kVerts + i * kVertSize + 4u * j, c[j] + su[i] * w * u[j] + sv[i] * h * v[j]);
}

// The game's fade of the oldest holes (sub_82141610), on any list: the ten
// slots from `next` on get alpha 0, 25, 51 ... 229.
void FadeOldest(uint8_t* base, uint32_t list, uint32_t next) {
  static constexpr uint8_t kAlpha[10] = {0, 25, 51, 76, 102, 127, 153, 178, 204, 229};
  for (uint32_t k = 0; k < 10; ++k) {
    const uint32_t e = list + ((next + k) % kEntries) * kEntrySize;
    for (uint32_t i = 0; i < kVerts; ++i) base[e + kVerts + i * kVertSize + 27u] = kAlpha[k];
  }
}

// Traces from `from` to `to` (world units) against the given collision; the hit
// point (world units), the surface normal and the surface kind (0-255).
bool Trace(PPCContext& ctx, uint8_t* base, uint32_t coll, const float from[3], const float to[3], float hit[3],
           float normal[3], uint32_t* surface) {
  PPCContext c = ctx;
  const uint32_t args = (ctx.r1.u32 - 0x200u) & ~15u;  // below the guest stack pointer
  c.r1.u64 = args - 0x200u;                           // the callees' frames go below the args
  sub_821130E0(c, base);
  const float unit = static_cast<float>(c.f1.f64) * LDF(base, kTraceUnit);
  if (!(unit > 0.0f)) return false;
  for (int j = 0; j < 3; ++j) {
    STF(base, args + 4u * j, from[j] / unit);
    STF(base, args + 16u + 4u * j, to[j] / unit);
  }
  c.r1.u64 = args - 0x200u;
  c.r3.u64 = coll;
  c.r4.u64 = args;
  c.r5.u64 = args + 16u;
  c.r6.u64 = args + 32u;  // hit point
  c.r7.u64 = args + 48u;  // surface normal
  c.r8.u64 = 0;
  c.r9.u64 = 0;
  c.r10.u64 = args + 64u;  // surface kind (u32), as the fire code asks for it
  ST32(base, args + 64u, 0xFFFFFFFFu);
  sub_8209BED8(c, base);
  if (!(c.r3.u32 & 0xFFu)) return false;
  for (int j = 0; j < 3; ++j) {
    hit[j] = LDF(base, args + 32u + 4u * j) * unit;
    normal[j] = LDF(base, args + 48u + 4u * j);
  }
  *surface = LD32(base, args + 64u);
  return true;
}

// The hole picture the other mode would give the same shot: the picture keeps
// its place in its surface's list (the fire code's random pick), moved to the
// other surface's list. No random numbers. -1: that surface takes no holes
// (water). Anything unknown: the picture as it is.
int16_t OtherPicture(uint8_t* base, int16_t type, uint32_t from_surface, uint32_t to_surface) {
  if (from_surface >= kSurfaceKinds || to_surface >= kSurfaceKinds) return type;
  const uint32_t from = LD32(base, kSurfaceHoles + 4u * from_surface);
  const uint32_t to = LD32(base, kSurfaceHoles + 4u * to_surface);
  if (!from || !to) return type;
  const int16_t from_count = static_cast<int16_t>(LD16(base, from + 10u));
  const int16_t to_count = static_cast<int16_t>(LD16(base, to + 10u));
  const uint32_t from_list = LD32(base, from + 4u), to_list = LD32(base, to + 4u);
  if (to_count == 0) return -1;
  if (from_count <= 0 || to_count < 0 || !from_list || !to_list) return type;
  for (int16_t i = 0; i < from_count; ++i)
    if (base[from_list + static_cast<uint32_t>(i)] == static_cast<uint32_t>(type))
      return static_cast<int16_t>(base[to_list + static_cast<uint32_t>(i % to_count)]);
  return type;
}

// The two surface kinds the last Reproject found (made in, copied to), for the log.
uint32_t g_last_surfaces[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};

// Moves a wall hole (entry e, made in the other mode at world point p with
// normal n) onto this mode's surface, with the picture this mode's surface
// gives. False: this mode has no surface there, or one that takes no holes.
bool Reproject(PPCContext& ctx, uint8_t* base, uint32_t mode, uint8_t* e, const float p[3], const float n[3],
               float* moved) {
  const uint32_t coll = LD32(base, kCollision[mode]);
  const uint32_t made_coll = LD32(base, kCollision[1u - mode]);
  const uint32_t rooms = LD32(base, kRooms);
  g_last_surfaces[0] = g_last_surfaces[1] = 0xFFFFFFFFu;
  if (!coll || !rooms) return false;
  const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
  if (!(len > 0.0f)) return false;
  const float d[3] = {n[0] / len, n[1] / len, n[2] / len};
  int16_t type = static_cast<int16_t>((e[2] << 8) | e[3]);
  const int16_t room = static_cast<int16_t>((e[0] << 8) | e[1]);
  if (type < 0 || room < 0) return false;
  const float reach = kReachWidths * std::max(std::max(LDF(base, kImpactTypes + 12u * type),
                                                       LDF(base, kImpactTypes + 12u * type + 4u)),
                                              1.0f);
  const float from[3] = {p[0] + d[0] * reach, p[1] + d[1] * reach, p[2] + d[2] * reach};
  const float to[3] = {p[0] - d[0] * reach, p[1] - d[1] * reach, p[2] - d[2] * reach};
  float q[3], m[3];
  uint32_t surface = 0xFFFFFFFFu;
  if (!Trace(ctx, base, coll, from, to, q, m, &surface)) return false;
  const float mlen = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
  if (!(mlen > 0.0f)) return false;
  for (float& x : m) x /= mlen;
  if (m[0] * d[0] + m[1] * d[1] + m[2] * d[2] < kMinFacing) return false;  // a back face, or turned away
  *moved = (q[0] - p[0]) * d[0] + (q[1] - p[1]) * d[1] + (q[2] - p[2]) * d[2];
  // The surface the hole was made on, for its place in that surface's list.
  float q0[3], m0[3];
  uint32_t made_surface = 0xFFFFFFFFu;
  if (made_coll && Trace(ctx, base, made_coll, from, to, q0, m0, &made_surface))
    type = OtherPicture(base, type, made_surface, surface);
  g_last_surfaces[0] = made_surface;
  g_last_surfaces[1] = surface;
  if (type < 0) return false;  // this mode's surface takes no holes
  e[2] =static_cast<uint8_t>(static_cast<uint16_t>(type) >> 8);
  e[3] = static_cast<uint8_t>(type);
  const float w = LDF(base, kImpactTypes + 12u * type), h = LDF(base, kImpactTypes + 12u * type + 4u);
  // As the create: room units = world * scale - the room's position.
  const float s = LDF(base, kRoomScale);
  const uint32_t at = rooms + 24u * static_cast<uint32_t>(room) + 12u;
  const float c[3] = {q[0] * s - LDF(base, at), q[1] * s - LDF(base, at + 4u), q[2] * s - LDF(base, at + 8u)};
  double tiny;
  const uint64_t bits = LD64(base, kTinyNormal);
  std::memcpy(&tiny, &bits, 8);
  BuildQuad(e, c, m, w * s, h * s, tiny);
  return true;
}

// Test-only check that BuildQuad matches the game's own quad (the hole just
// made in this mode, rebuilt from the same hit): largest vertex difference.
float QuadError(uint8_t* base, const uint8_t* made, const float p[3], const float n[3]) {
  uint8_t e[kEntrySize];
  std::memcpy(e, made, kEntrySize);
  const uint32_t rooms = LD32(base, kRooms);
  const int16_t type = static_cast<int16_t>((e[2] << 8) | e[3]);
  const int16_t room = static_cast<int16_t>((e[0] << 8) | e[1]);
  if (!rooms || type < 0 || room < 0) return -1.0f;
  const float s = LDF(base, kRoomScale);
  const uint32_t at = rooms + 24u * static_cast<uint32_t>(room) + 12u;
  const float c[3] = {p[0] * s - LDF(base, at), p[1] * s - LDF(base, at + 4u), p[2] * s - LDF(base, at + 8u)};
  const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
  const float d[3] = {n[0] / len, n[1] / len, n[2] / len};
  double tiny;
  const uint64_t bits = LD64(base, kTinyNormal);
  std::memcpy(&tiny, &bits, 8);
  BuildQuad(e, c, d, LDF(base, kImpactTypes + 12u * type) * s, LDF(base, kImpactTypes + 12u * type + 4u) * s, tiny);
  float worst = 0.0f;
  for (uint32_t i = 0; i < kVerts * kVertSize; i += kVertSize)
    for (uint32_t j = 0; j < 12u; j += 4u)
      worst = std::max(worst, std::fabs(EF(e, kVerts + i + j) - EF(made, kVerts + i + j)));
  return worst;
}

}  // namespace

// explosionCreateBulletImpact(pos, normal, type, room, prop, node, clear group):
// the game's hole in this mode's list, then the copy in the other mode's.
extern "C" REX_FUNC(sub_82141A98) {
  if (!REXCVAR_GET(ge_shared_holes)) {
    __imp__sub_82141A98(ctx, base);
    return;
  }
  // The hit as the caller passed it (in the caller's own frame).
  float p[3], n[3];
  for (int j = 0; j < 3; ++j) {
    p[j] = LDF(base, ctx.r3.u32 + 4u * j);
    n[j] = LDF(base, ctx.r4.u32 + 4u * j);
  }
  const uint32_t prop = ctx.r7.u32;
  const uint32_t mode = base[kOldGraphics] ? 1u : 0u;
  const uint32_t slot = LD32(base, kNextSlot + 4u * mode);
  __imp__sub_82141A98(ctx, base);

  const uint32_t list = LD32(base, kLists + 4u * mode);
  const uint32_t other = 1u - mode;
  const uint32_t olist = LD32(base, kLists + 4u * other);
  if (!list || !olist || slot >= kEntries || LD32(base, kNextSlot + 4u * mode) == slot) return;  // none made
  uint8_t e[kEntrySize];
  std::memcpy(e, base + list + slot * kEntrySize, kEntrySize);
  const bool log = REXCVAR_GET(ge_hole_log);
  float moved = 0.0f;
  if (!prop) {
    if (log) {
      REXKRNL_INFO("GEHOLES made in {}: type {} room {} at {:.1f} {:.1f} {:.1f}, rebuild check {:.4f}",
                   mode ? "classic" : "remastered", static_cast<int16_t>((e[2] << 8) | e[3]),
                   static_cast<int16_t>((e[0] << 8) | e[1]), p[0], p[1], p[2], QuadError(base, e, p, n));
    }
    if (!Reproject(ctx, base, other, e, p, n, &moved)) {
      if (log)
        REXKRNL_INFO("GEHOLES   no {} surface for it there (surface {} -> {}): not copied",
                     other ? "classic" : "remastered", static_cast<int32_t>(g_last_surfaces[0]),
                     static_cast<int32_t>(g_last_surfaces[1]));
      return;
    }
  }
  uint32_t next = LD32(base, kNextSlot + 4u * other) % kEntries;
  std::memcpy(base + olist + next * kEntrySize, e, kEntrySize);
  next = (next + 1u) % kEntries;
  ST32(base, kNextSlot + 4u * other, next);
  FadeOldest(base, olist, next);
  ST16(base, olist + next * kEntrySize, 0xFFFFu);  // as the game: the slot after the newest is free
  if (log) {
    if (prop)
      REXKRNL_INFO("GEHOLES made in {} on object {:08X} node {}: copied to {}", mode ? "classic" : "remastered", prop,
                   static_cast<int8_t>(e[120]), other ? "classic" : "remastered");
    else
      REXKRNL_INFO("GEHOLES   copied to {}, moved {:.2f} along the normal, picture {} (surface {} -> {})",
                   other ? "classic" : "remastered", moved, static_cast<int16_t>((e[2] << 8) | e[3]),
                   static_cast<int32_t>(g_last_surfaces[0]), static_cast<int32_t>(g_last_surfaces[1]));
  }
}

// explosionClearBulletImpactRoomByFlag(prop, group): the game clears this mode's
// list; the other mode's list loses the same holes.
extern "C" REX_FUNC(sub_821414D8) {
  const uint32_t prop = ctx.r3.u32;
  const int8_t group = static_cast<int8_t>(ctx.r4.u8);
  const uint32_t mode = base[kOldGraphics] ? 1u : 0u;
  __imp__sub_821414D8(ctx, base);
  const uint32_t olist = LD32(base, kLists + 4u * (1u - mode));
  if (!olist) return;
  for (uint32_t i = 0; i < kEntries; ++i) {
    const uint32_t e = olist + i * kEntrySize;
    if (LD32(base, e + kProp) == prop && static_cast<int8_t>(base[e + kClearGroup]) == group) ST16(base, e, 0xFFFFu);
  }
}

// Bullets through Dam's grate. The N64 tests a bullet against a room's solid
// surfaces only, never its see-through list, and the grate over the light shaft
// (room 114, above the guards in room 109) is on that list: from the top you
// can shoot a guard below. Rare's Xbox collision has the grate as a solid
// sheet in both looks, and the marks hung in its openings (j, 2026-12-30). A
// player's bullet that lands on the grate now goes on from just below it.
//
// Cradle's trusses and the open undersides of its walkways are the same case
// (j, 2026-12-31): see-through pictures on the N64's second list, solid sheets
// in the Xbox collision. (Its rails and cables are in neither.) The sheets are
// the triangles of five draws of the level, so they are read from there: the
// collision has the same numbers. Behind each walkway's underside the floor is
// 15 units further, and still stops the bullet.
REXCVAR_DEFINE_BOOL(ge_shoot_through_grates, true, "Gameplay",
                    "Bullets go through Dam's grate over the light shaft and Cradle's open steelwork, as on the N64");
namespace ge { uint32_t CradleList(bool classic); }  // ge_picture_edges.cpp
namespace {
thread_local bool g_player_shot = false;
constexpr uint32_t kTeammateTrace = 0x8216E3E8u;  // return address of the trace in sub_8216E1D0

struct Grate {
  uint32_t stage;
  float y;
  float corner[3][2];  // x, z: one corner, then its two neighbours
};
// World units, from the N64 level (picture 809).
constexpr Grate kGrates[] = {{33, -132.7f, {{14432.5f, 1472.4f}, {14368.3f, 1558.0f}, {14518.1f, 1532.3f}}}};

bool OnGrate(uint32_t stage, float x, float y, float z) {
  for (const Grate& g : kGrates) {
    if (g.stage != stage || std::fabs(y - g.y) > 4.0f) continue;
    const float ax = g.corner[1][0] - g.corner[0][0], az = g.corner[1][1] - g.corner[0][1];
    const float bx = g.corner[2][0] - g.corner[0][0], bz = g.corner[2][1] - g.corner[0][1];
    const float px = x - g.corner[0][0], pz = z - g.corner[0][1];
    const float det = ax * bz - az * bx;
    const float u = (px * bz - pz * bx) / det, v = (ax * pz - az * px) / det;
    if (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f) return true;
  }
  return false;
}

// Cradle: the draws of its open steelwork, the same in both looks. at = the draw
// op from the list's start ({0x00100100, kind, count, index buffer}).
struct LatticeDraw { uint16_t at; uint8_t kind; uint16_t count; };
constexpr uint32_t kCradle = 41, kTriangles = 4, kQuads = 13;
constexpr LatticeDraw kLattices[] = {{0x3D0, kTriangles, 0x6C}, {0x3E0, kQuads, 0xF8}, {0x4C4, kQuads, 0x10},
                                     {0x5A8, kQuads, 0x80}, {0x68C, kQuads, 0x60}};
constexpr uint32_t kVertexOp = 0x7C;  // {0x001C2E00, -, vertex buffer, ...}
constexpr uint32_t kVertexSize[2] = {42984, 42960}, kVertexStride = 24;  // remastered, classic

// Host address of a buffer the game holds by its physical address.
const uint8_t* Buffer(uint8_t* base, uint32_t address) {
  address &= ~3u;
  return base + address + (address >= 0xE0000000u ? ge::E0HostOffset() : 0u);
}

// p in the level's own units, as the trace gives it.
bool OnLattice(uint8_t* base, const float p[3]) {
  const int look = base[kOldGraphics] ? 1 : 0;
  const uint32_t list = ge::CradleList(look != 0);
  if (!list || LD32(base, list + kVertexOp) != 0x001C2E00u) return false;
  const uint32_t vertices = LD32(base, list + kVertexOp + 8u);
  if (!vertices || LD32(base, vertices + 12u) != kVertexSize[look]) return false;
  const uint8_t* const v = Buffer(base, LD32(base, vertices + 8u));
  constexpr float kNear = 0.5f, kEdge = -0.01f;
  for (const LatticeDraw& d : kLattices) {
    if (LD32(base, list + d.at) != 0x00100100u || LD32(base, list + d.at + 4u) != d.kind ||
        LD32(base, list + d.at + 8u) != d.count) return false;
    const uint32_t indices = LD32(base, list + d.at + 12u);
    if (!indices || LD32(base, indices + 28u) < d.count * 2u) return false;
    const uint8_t* const ix = Buffer(base, LD32(base, indices + 24u));
    const uint32_t step = d.kind == kQuads ? 4 : 3;
    for (uint32_t i = 0; i + step <= d.count; i += step) {
      float c[4][3];
      for (uint32_t k = 0; k < step; ++k) {
        const uint32_t n = static_cast<uint32_t>(ix[2 * (i + k)] << 8 | ix[2 * (i + k) + 1]);
        if ((n + 1) * kVertexStride > kVertexSize[look]) return false;
        for (uint32_t j = 0; j < 3; ++j) {
          uint32_t w;
          std::memcpy(&w, v + n * kVertexStride + 4 * j, 4);
          w = __builtin_bswap32(w);
          std::memcpy(&c[k][j], &w, 4);
        }
      }
      for (uint32_t t = 0; t + 3 <= step; ++t) {  // a quad: 0 1 2 and 0 2 3
        float a[3], b[3], q[3], m[3];
        for (int j = 0; j < 3; ++j) {
          a[j] = c[1 + t][j] - c[0][j];
          b[j] = c[2 + t][j] - c[0][j];
          q[j] = p[j] - c[0][j];
        }
        m[0] = a[1] * b[2] - a[2] * b[1], m[1] = a[2] * b[0] - a[0] * b[2], m[2] = a[0] * b[1] - a[1] * b[0];
        const float mm = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
        const float dist = m[0] * q[0] + m[1] * q[1] + m[2] * q[2];
        if (!(mm > 0.0f) || dist * dist > kNear * kNear * mm) continue;
        const float u = ((q[1] * b[2] - q[2] * b[1]) * m[0] + (q[2] * b[0] - q[0] * b[2]) * m[1] +
                         (q[0] * b[1] - q[1] * b[0]) * m[2]) / mm;
        const float w = ((a[1] * q[2] - a[2] * q[1]) * m[0] + (a[2] * q[0] - a[0] * q[2]) * m[1] +
                         (a[0] * q[1] - a[1] * q[0]) * m[2]) / mm;
        if (u >= kEdge && w >= kEdge && u + w <= 1.0f - kEdge) return true;
      }
    }
  }
  return false;
}
}  // namespace

namespace ge {
// Whether a wall or floor of the level stands between two points: a bullet's own
// trace, so grates that can be shot through do not count.
bool LevelBetween(PPCContext& ctx, uint8_t* base, const float from[3], const float to[3]) {
  const uint32_t coll = LD32(base, kCollision[base[kOldGraphics] != 0 ? 1 : 0]);
  if (!coll) return false;
  const bool before = g_player_shot;
  g_player_shot = true;
  float hit[3], normal[3];
  uint32_t surface;
  const bool blocked = Trace(ctx, base, coll, from, to, hit, normal, &surface);
  g_player_shot = before;
  return blocked;
}
}  // namespace ge

// The player's gun: finds what the bullet hits.
extern "C" REX_FUNC(sub_820CD078) {
  const bool before = g_player_shot;
  g_player_shot = true;
  __imp__sub_820CD078(ctx, base);
  g_player_shot = before;
}

// The trace against a level's collision: r4 from, r5 to, r6 the hit point, all
// in trace units; r3 on return: hit or not.
extern "C" REX_FUNC(sub_8209BED8) {
  // Online, a teammate's shot is traced again here (sub_8216E1D0) for its mark.
  const bool teammate = static_cast<uint32_t>(ctx.lr) == kTeammateTrace;
  if ((!g_player_shot && !teammate) || !REXCVAR_GET(ge_shoot_through_grates)) {
    __imp__sub_8209BED8(ctx, base);
    return;
  }
  const PPCContext entry = ctx;
  __imp__sub_8209BED8(ctx, base);
  if (!(ctx.r3.u32 & 0xFFu)) return;
  PPCContext c = entry;
  c.r1.u64 = (entry.r1.u32 - 0x100u) & ~15u;
  sub_820AE360(c, base);
  const uint32_t stage = c.r3.u32;
  if (stage != kCradle && stage != kGrates[0].stage) return;
  c.r1.u64 = (entry.r1.u32 - 0x100u) & ~15u;
  sub_821130E0(c, base);
  const float unit = static_cast<float>(c.f1.f64) * LDF(base, kTraceUnit);
  if (!(unit > 0.0f)) return;
  float dir[3], len = 0.0f;
  for (int j = 0; j < 3; ++j) {
    dir[j] = LDF(base, entry.r5.u32 + 4u * j) - LDF(base, entry.r4.u32 + 4u * j);
    len += dir[j] * dir[j];
  }
  len = std::sqrt(len);
  if (!(len > 0.0f)) return;
  // A line across Cradle can meet several sheets.
  for (int sheet = 0; sheet < 16; ++sheet) {
    float hit[3], left = 0.0f;
    for (int j = 0; j < 3; ++j) {
      hit[j] = LDF(base, entry.r6.u32 + 4u * j);
      left += (LDF(base, entry.r5.u32 + 4u * j) - hit[j]) * dir[j];
    }
    const bool open = OnGrate(stage, hit[0] * unit, hit[1] * unit, hit[2] * unit) ||
                      (stage == kCradle && OnLattice(base, hit));
    if (REXCVAR_GET(ge_hole_log)) {
      REXKRNL_INFO("GEHOLES {} shot meets {} at {:.1f} {:.1f} {:.1f}", teammate ? "a teammate's" : "the player's",
                   open ? "open steelwork" : "the level", hit[0] * unit, hit[1] * unit, hit[2] * unit);
    }
    if (!open) return;
    const float past = 2.0f / unit;  // go on 2 world units further
    if (left / len <= past) {        // the line ends in the sheet
      ctx.r3.u64 = 0;
      return;
    }
    // The new start lies below the guest stack.
    const uint32_t from = (entry.r1.u32 - 0x40u) & ~15u;
    for (int j = 0; j < 3; ++j) STF(base, from + 4u * j, hit[j] + dir[j] / len * past);
    c = entry;
    c.r1.u64 = from - 0x100u;
    c.r4.u64 = from;
    __imp__sub_8209BED8(c, base);
    const uint64_t r1 = ctx.r1.u64;
    ctx = c;
    ctx.r1.u64 = r1;
    if (!(ctx.r3.u32 & 0xFFu)) return;
  }
}
