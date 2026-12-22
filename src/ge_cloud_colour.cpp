// ge_cloud_colour.cpp
//
// The cloud layer, mixed the way the N64 game mixes it.
//
// Every level's sky is a flat colour with a scrolling cloud texture over it. On
// the N64 the clouds brighten the sky towards their own colour: a fully covered
// spot is sky + cloud * (1 - sky / 255), and the texture blends between that and
// the plain sky. The Xbox game keeps the same two colours per level but blends
// the raw cloud colour over the sky, with the texture counted twice (once in the
// colour, once in the alpha). Cradle's pale yellow clouds came out strong yellow
// with dark edges, Surface 1's pink ones orange, and thin clouds nearly vanished.
//
// Rare asks for additive blending before drawing the layer (sub_82097B10), but
// setting up the draw (sub_820976B0) puts normal blending back. Here the layer
// is added to the sky with the N64's cloud colour. sub_82097B50, which the game
// calls right after the layer, restores normal blending for what follows.
//
// Both modes: levels with a remastered skydome draw it over this layer, so only
// the remastered levels without one change. Frigate's water goes through the
// same functions with its own colour and is left alone.

#include <cstdint>
#include <cstring>

#include "ge_guest_memory.h"
#include "ge_init.h"  // PPCContext + generated function decls
#include <rex/hook.h>

namespace {

constexpr uint32_t kEnv = 0x828587F0u;        // the current level's sky settings
constexpr uint32_t kSkyRgb = kEnv + 8u;       // 3 bytes, 0-255
constexpr uint32_t kCloudRgb = kEnv + 40u;    // 3 floats, 0-255
constexpr uint32_t kDevicePtr = 0x8309342Cu;  // the D3D device
constexpr uint32_t kBlendOne = 1u;            // D3DBLEND_ONE

uint32_t Load32(const uint8_t* base, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, base + ga, 4);
  return __builtin_bswap32(v);
}

void Store32(uint8_t* base, uint32_t ga, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + ga, &v, 4);
}

bool g_drawing_clouds = false;  // only the render thread draws the sky

}  // namespace

// Draws one sky plane; r8 = its colour. The cloud layer is the one that passes
// the level's cloud colour (the water and the flat sky pass others).
extern "C" REX_FUNC(sub_8214AE90) {
  if (ctx.r8.u32 != kCloudRgb) {
    __imp__sub_8214AE90(ctx, base);
    return;
  }
  uint32_t saved[3];
  for (uint32_t i = 0; i < 3; ++i) {
    saved[i] = Load32(base, kCloudRgb + 4 * i);
    float cloud;
    std::memcpy(&cloud, &saved[i], 4);
    cloud *= 1.0f - base[kSkyRgb + i] / 255.0f;
    uint32_t bits;
    std::memcpy(&bits, &cloud, 4);
    Store32(base, kCloudRgb + 4 * i, bits);
  }
  g_drawing_clouds = true;
  __imp__sub_8214AE90(ctx, base);
  g_drawing_clouds = false;
  for (uint32_t i = 0; i < 3; ++i) Store32(base, kCloudRgb + 4 * i, saved[i]);
}

// Sets a draw's material states, including the blend factors. sub_82098748 calls
// it just before it begins the draw. The factors have to be in place by then: the
// Xbox D3D code writes them to the GPU commands when the draw begins, and the
// older renderer reads them there.
extern "C" REX_FUNC(sub_820976B0) {
  __imp__sub_820976B0(ctx, base);
  if (!g_drawing_clouds) return;
  const uint32_t device = Load32(base, kDevicePtr);
  ctx.r3.u64 = device;
  ctx.r4.u64 = kBlendOne;
  sub_82193108(ctx, base);  // SRCBLEND
  ctx.r3.u64 = device;
  ctx.r4.u64 = kBlendOne;
  sub_82193198(ctx, base);  // DESTBLEND
}
