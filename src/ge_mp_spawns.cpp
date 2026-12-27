// More start points for a large match (ge_mp_players.h).
//
// The game's multiplayer maps have 4 (Frigate) to 8 start points. With more
// players than points two are put on one spot, where they stick in each other.
// A large match adds points from the map's own pads, the farthest from the ones
// there are first. Each PC makes the list itself and the host sends a point's
// number, so the choice uses only what is the same on all of them: the floor
// tiles, the pads and the setup's records, never where things are now.
#include "ge_mp_players.h"

#include "ge_coop.h"  // GuestFrame

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

#include <fmt/format.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

namespace ge::mp {
namespace {

constexpr uint32_t kSpawnList = 0x82F1F150u, kSpawnCount = 0x82F1F89Cu;
constexpr uint32_t kSetupObjects = 0x82F303ACu, kPads = 0x82F303B8u, kBoxPads = 0x82F303BCu;
constexpr uint32_t kPadSize = 44, kBoxPadSize = 68;  // position, up, look, link (+36), floor tile (+40)
constexpr uint32_t kWanted = 12;                     // the picker has room for 16

inline uint32_t LD32(uint8_t* base, uint32_t a) { return REX_LOAD_U32(a); }
inline uint32_t LD16(uint8_t* base, uint32_t a) { return REX_LOAD_U16(a); }
inline float LDF(uint8_t* b, uint32_t a) { return std::bit_cast<float>(LD32(b, a)); }

struct Point {
  float x, y, z;
  uint32_t tile;
};
Point At(uint8_t* base, uint32_t pad) {
  return {LDF(base, pad), LDF(base, pad + 4), LDF(base, pad + 8), LD32(base, pad + 40)};
}
float Flat(const Point& a, const Point& b) { return std::hypot(a.x - b.x, a.z - b.z); }
float Apart(const Point& a, const Point& b) { return std::hypot(a.x - b.x, a.z - b.z, 2.f * (a.y - b.y)); }

// The floor tile at the end of a straight walk along the floor, 0 when a wall
// is in the way (sub_82112020; no flags: walls only, no objects or players).
uint32_t Walk(PPCContext& ctx, uint8_t* base, const Point& from, float x, float y, float z) {
  if (from.tile == 0) return 0;
  ge::coop::GuestFrame frame(ctx);
  REX_STORE_U32(frame.args, from.tile);
  ctx.r3.u64 = frame.args;
  ctx.f1.f64 = from.x;
  ctx.f2.f64 = from.z;
  ctx.f3.f64 = x;
  ctx.f4.f64 = z;
  ctx.f5.f64 = ctx.f6.f64 = from.y;
  ctx.f7.f64 = ctx.f8.f64 = y;
  ctx.r8.u64 = 0;
  sub_82112020(ctx, base);
  return ctx.r3.s32 != 0 ? LD32(base, frame.args) : 0;
}

// How near a point comes to the straight line from a to b, seen from above.
float LineDistance(const Point& p, const Point& a, const Point& b) {
  const float dx = b.x - a.x, dz = b.z - a.z, l2 = dx * dx + dz * dz;
  const float t = l2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.z - a.z) * dz) / l2, 0.f, 1.f) : 0.f;
  return std::hypot(a.x + t * dx - p.x, a.z + t * dz - p.z);
}

// Every floor tile joined to those (a tile: its number of corners in the top 4
// bits at +6; each corner x, y, z and the tile across its side, in 8 bytes from
// +8). A pick-up may lie in a part of a mission's map that a match shuts off.
std::unordered_set<uint32_t> JoinedTiles(uint8_t* base, const std::vector<Point>& from) {
  const uint32_t tiles = LD32(base, 0x82F6531Cu);
  std::unordered_set<uint32_t> joined;
  std::vector<uint32_t> next;
  for (const Point& p : from) {
    if (p.tile != 0 && joined.insert(p.tile).second) next.push_back(p.tile);
  }
  while (!next.empty() && joined.size() < 20000) {
    const uint32_t tile = next.back();
    next.pop_back();
    const uint32_t corners = LD16(base, tile + 6) >> 12;
    for (uint32_t c = 0; c < corners; ++c) {
      const uint32_t link = LD16(base, tile + 8 + 8 * c + 6);  // under 16: a wall
      if (link >= 16 && joined.insert(tiles + 8 * link).second) next.push_back(tiles + 8 * link);
    }
  }
  return joined;
}

std::vector<uint32_t> Choose(PPCContext& ctx, uint8_t* base, uint32_t pads, uint32_t count) {
  std::vector<Point> starts, reached, things, doors;
  for (uint32_t i = 0; i < count; ++i) starts.push_back(At(base, LD32(base, kSpawnList + 4 * i)));
  reached = starts;
  const std::unordered_set<uint32_t> joined = JoinedTiles(base, {starts[0]});
  uint32_t apart_starts = 0, apart_pickups = 0;
  for (const Point& p : starts) apart_starts += !joined.contains(p.tile);
  // The setup's objects: pick-ups are where players can go, doors and glass
  // may be locked, and nobody starts on top of anything.
  uint32_t record = LD32(base, kSetupObjects);
  for (int n = 0; record != 0 && n < 2000; ++n) {
    const uint8_t type = base[record + 3];
    if (type == 48) break;
    const bool door = type == 1 || type == 36 || type == 42;
    const bool pickup = type == 4 || type == 7 || type == 8 || type == 20 || type == 21;
    const bool thing = door || pickup || type == 3 || type == 5 || type == 6 || (type >= 10 && type <= 13) ||
                       type == 39 || type == 40 || type == 43 || type == 45 || type == 47;
    const uint32_t pad = LD16(base, record + 6), boxes = LD32(base, kBoxPads);
    if (thing && (pad < 10000 || boxes != 0)) {
      const Point p = pad < 10000 ? At(base, pads + pad * kPadSize) : At(base, boxes + (pad - 10000) * kBoxPadSize);
      things.push_back(p);
      if (door) doors.push_back(p);
      if (pickup && p.tile != 0) joined.contains(p.tile) ? reached.push_back(p) : void(++apart_pickups);
    }
    ge::coop::GuestFrame frame(ctx);
    ctx.r3.u64 = record;
    sub_820D0010(ctx, base);  // the record's size in words
    if (ctx.r3.u32 == 0 || ctx.r3.u32 > 1000) break;
    record += 4 * ctx.r3.u32;
  }

  REXLOG_INFO("GEMP: {} floor tiles joined to the first start; not joined: {} starts, {} pick-ups", joined.size(),
              apart_starts, apart_pickups);

  struct Candidate {
    uint32_t pad;
    Point p;
    float lx, lz;  // a made-up one's look
  };
  const auto clear = [&](const Point& p) {  // nothing on it and no wall round it
    if (std::any_of(things.begin(), things.end(), [&](const Point& t) { return Flat(t, p) < 120.f; })) return false;
    for (int a = 0; a < 8; ++a) {
      const float r = float(a) * 0.785398f;
      if (Walk(ctx, base, p, p.x + 45.f * std::cos(r), p.y, p.z + 45.f * std::sin(r)) == 0) return false;
    }
    return true;
  };
  const auto door_between = [&](const Point& a, const Point& b) {
    return std::any_of(doors.begin(), doors.end(), [&](const Point& d) { return LineDistance(d, a, b) < 150.f; });
  };
  std::vector<uint32_t> chosen;
  // The farthest from all starts first; nearer than 300 is no use.
  const auto pick = [&](const std::vector<Candidate>& from) -> const Candidate* {
    const Candidate* best = nullptr;
    float best_apart = 300.f;
    for (const Candidate& c : from) {
      float apart = 1e9f;
      for (const Point& s : starts) apart = std::min(apart, Apart(s, c.p));
      if (apart > best_apart) best = &c, best_apart = apart;
    }
    return best;
  };

  std::vector<Candidate> open;
  for (uint32_t k = 0; k < 4000; ++k) {
    const uint32_t pad = pads + k * kPadSize;
    if (LD32(base, pad + 36) == 0) break;
    const Point p = At(base, pad);
    if (!joined.contains(p.tile) || !clear(p)) continue;
    // In the open from somewhere players are known to get to.
    if (std::any_of(reached.begin(), reached.end(), [&](const Point& r) {
          return Flat(r, p) < 2500.f && std::abs(r.y - p.y) < 300.f && !door_between(r, p) &&
                 Walk(ctx, base, r, p.x, p.y, p.z) == p.tile;
        })) {
      open.push_back({pad, p});
    }
  }
  while (count + chosen.size() < kWanted) {
    const Candidate* c = pick(open);
    if (c == nullptr) break;
    chosen.push_back(c->pad);
    starts.push_back(c->p);
  }

  // Few spare pads (Library: nearly every pad has a weapon on it): places on
  // the open floor round those players can get to, as pads of our own.
  static uint32_t own = 0;  // kept for every stage
  if (count + chosen.size() < kWanted && own == 0) {
    own = rex::system::kernel_state()->memory()->SystemHeapAlloc(kWanted * kPadSize);
  }
  if (count + chosen.size() < kWanted && own != 0) {
    open.clear();
    for (const Point& r : reached) {
      for (const float d : {300.f, 500.f, 800.f, 1200.f}) {
        for (int a = 0; a < 12; ++a) {
          const float cx = std::cos(float(a) * 0.523599f), cz = std::sin(float(a) * 0.523599f);
          Point p{r.x + d * cx, r.y, r.z + d * cz, 0};
          if (door_between(r, p) || (p.tile = Walk(ctx, base, r, p.x, p.y, p.z)) == 0) continue;
          // on the same floor only (sub_821108B0: a tile's height at x, z)
          const auto height = [&](const Point& q) {
            ge::coop::GuestFrame frame(ctx);
            ctx.r3.u64 = q.tile;
            ctx.f1.f64 = q.x;
            ctx.f2.f64 = q.z;
            sub_821108B0(ctx, base);
            return static_cast<float>(ctx.f1.f64);
          };
          if (std::abs(height(p) - height(r)) < 10.f && clear(p)) open.push_back({0, p, -cx, -cz});
        }
      }
    }
    for (uint32_t n = 0; n < kWanted && count + chosen.size() < kWanted; ++n) {
      const Candidate* c = pick(open);
      if (c == nullptr) break;
      const uint32_t pad = own + n * kPadSize;
      std::memcpy(base + pad, base + LD32(base, kSpawnList), kPadSize);  // up, link
      const float words[] = {c->p.x, c->p.y, c->p.z};
      for (uint32_t w = 0; w < 3; ++w) REX_STORE_U32(pad + 4 * w, std::bit_cast<uint32_t>(words[w]));
      REX_STORE_U32(pad + 24, std::bit_cast<uint32_t>(c->lx));
      REX_STORE_U32(pad + 28, 0u);
      REX_STORE_U32(pad + 32, std::bit_cast<uint32_t>(c->lz));
      REX_STORE_U32(pad + 40, c->p.tile);
      chosen.push_back(pad);
      starts.push_back(c->p);
    }
  }
  return chosen;
}

}  // namespace

void AddStartPoints(PPCContext& ctx, uint8_t* base) {
  static uint32_t made_for = 0, made_count = 0, made_stage = 0;
  static std::vector<uint32_t> made;
  if (!Large()) return;
  const uint32_t pads = LD32(base, kPads), stage = LD32(base, 0x82423E00u);
  uint32_t count = LD32(base, kSpawnCount);
  if (pads == 0 || count == 0 || count >= kWanted) return;
  if (made_for != pads || made_stage != stage || made_count != count) {
    // (a list that already has them has a larger count and an added pad last)
    if (made_for == pads && made_stage == stage && !made.empty() && count == made_count + made.size()) return;
    std::vector<uint32_t> found = Choose(ctx, base, pads, count);
    if (found.empty()) return;  // the floor is not ready yet: again at the next call
    made = std::move(found);
    made_for = pads, made_stage = stage, made_count = count;
    std::string list;
    for (uint32_t pad : made) list += fmt::format(" ({:.0f} {:.0f} {:.0f})", LDF(base, pad), LDF(base, pad + 4), LDF(base, pad + 8));
    REXLOG_INFO("GEMP: stage {} has {} start points, {} more:{}", stage, count, made.size(), list);
  }
  for (uint32_t pad : made) {  // (the macro reads its address twice: no ++ in it)
    REX_STORE_U32(kSpawnList + 4 * count, pad);
    ++count;
  }
  REX_STORE_U32(kSpawnCount, count);
}

}  // namespace ge::mp
