// ge_monitor_screens.cpp
//
// The picture on a monitor or computer console fades with the level's fog and
// stays behind walls.
//
// The game draws a monitor's picture as one extra quad on the glass (sub_820D8D20,
// N64 process_monitor_animation_microcode), with two faults seen on Cradle from
// far away as a tiny black-green square on the outside of the house (j,
// 2026-12-31), the screen of the console inside it:
//  - to lie on top of the glass the quad is moved 0.1 nearer in clip depth
//    (sub_820976B0). With the near plane at 2 that is 5% of the distance: a few
//    units close by, but 500 units from the end of a bridge, so the picture came
//    out in front of the wall between. Here it is never moved more than 20 units.
//    (The N64 has no such offset, so there the wall hides the picture; it has no
//    fog on it either.)
//  - its shader has no fog, so a dark picture stood out of the haze that hides
//    the monitor around it. Here the picture fades out as the fog comes in; what
//    is behind it is the monitor's own glass, in fog colour.
// Every level with a monitor uses the same code, in both graphics modes.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "ge_init.h"  // PPCContext + generated function decls
#include <rex/cvar.h>
#include <rex/hook.h>

REXCVAR_DEFINE_BOOL(ge_monitor_fog, true, "Debug",
                    "Pictures on monitors fade with the level's fog and do not show through walls from far away");

namespace {

constexpr uint32_t kModelView = 12;             // model: its matrix (model to view), as 16 floats
constexpr uint32_t kFogOn = 0x82420242u;        // byte
constexpr uint32_t kFogNear = 0x824202F8u;      // f32 distance where the fog starts (can be negative)
constexpr uint32_t kFogFar = 0x824202FCu;       // f32 distance where only fog is left
constexpr uint32_t kDecalOffset = 0x82420288u;  // f32 clip depth added to a decal: -0.1
constexpr uint32_t kVertSize = 28, kVertAlpha = 27;
constexpr float kNearPlane = 2.0f;
constexpr float kMaxNearer = 20.0f;  // world units

float LoadF(const uint8_t* base, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, base + ga, 4);
  v = __builtin_bswap32(v);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void StoreF(uint8_t* base, uint32_t ga, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(base + ga, &v, 4);
}

float g_screen_distance = 0.0f;  // > 0 while a monitor's picture is drawn; only the render thread draws

}  // namespace

// Runs a monitor's little animation and draws its picture; r3 = the model.
extern "C" REX_FUNC(sub_820D8D20) {
  float d = 0.0f;
  if (ctx.r3.u32 != 0 && REXCVAR_GET(ge_monitor_fog)) {
    uint32_t m;
    std::memcpy(&m, base + ctx.r3.u32 + kModelView, 4);
    m = __builtin_bswap32(m);
    if (m != 0) {
      const float x = LoadF(base, m + 48u), y = LoadF(base, m + 52u), z = LoadF(base, m + 56u);
      d = std::sqrt(x * x + y * y + z * z);
    }
  }
  g_screen_distance = std::isfinite(d) ? d : 0.0f;
  __imp__sub_820D8D20(ctx, base);
  g_screen_distance = 0.0f;
}

// Draws up to four triangles; r6 = the vertices. The monitor's quad has four.
extern "C" REX_FUNC(sub_82098E58) {
  const float d = g_screen_distance;
  if (!(d > 0.0f)) {
    __imp__sub_82098E58(ctx, base);
    return;
  }
  const float fog_near = LoadF(base, kFogNear), fog_far = LoadF(base, kFogFar);
  if (base[kFogOn] && fog_far > fog_near) {
    const float clear = std::clamp((fog_far - d) / (fog_far - fog_near), 0.0f, 1.0f);
    for (uint32_t i = 0; i < 4; ++i) {
      uint8_t& alpha = base[ctx.r6.u32 + i * kVertSize + kVertAlpha];
      alpha = static_cast<uint8_t>(std::lround(alpha * clear));
    }
  }
  // Moving a point nearer by clip depth o is the same as by o / near of its distance.
  const float offset = LoadF(base, kDecalOffset);
  const float limit = -kMaxNearer * kNearPlane / d;
  if (offset < limit) StoreF(base, kDecalOffset, limit);
  __imp__sub_82098E58(ctx, base);
  StoreF(base, kDecalOffset, offset);
}
