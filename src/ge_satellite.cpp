// ge_satellite.cpp
//
// Silo's satellite. Its blue solar panels mirror a picture of the sky (N64 texture
// 1184), looked up by each corner's normal as the camera sees it. On the N64 the
// normals of a panel's corners differ, as if it bulged a little, so the sky runs
// over it in a gradient that moves with the camera. The Xbox models have the same
// normal at all corners, so a panel is one flat blue. This puts the N64's in.

#include <cmath>
#include <cstdint>
#include <cstring>

#include "ge_guest_memory.h"
#include "ge_init.h"  // PPCContext + generated function decls
#include <rex/cvar.h>
#include <rex/logging/api.h>

REXCVAR_DEFINE_BOOL(ge_fix_satellite, true, "Video",
                    "Silo: the sky runs over the satellite's solar panels, as on the N64 (off: flat blue)");

namespace {

constexpr uint32_t kHeader = 0x82541E4Cu;  // ModelFileHeader of prop 69
constexpr uint32_t kRes[2] = {40u, 32u};   // its rendergraph resources: remastered, classic
constexpr uint32_t kBufferOp[2] = {0xB98u, 0x97Cu};  // the panels' vertex buffer op, from the op list's start
constexpr uint32_t kVertices[2] = {16u, 32u};
constexpr uint32_t kStride = 20;           // position, normal, colour

uint32_t LD32(const uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
void ST32(uint8_t* b, uint32_t ga, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(b + ga, &v, 4);
}
float LDF32(const uint8_t* b, uint32_t ga) {
  const uint32_t v = LD32(b, ga);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

// A corner's normal on the N64, where the four panels bulge a little: both sides
// of a panel have the same one. The Xbox models have them flat (straight along x).
void Normal(float x, float y, float z, float* n) {
  constexpr float kLow = 12, kHigh = 488, kMiddleZ = 67;  // the panels, in the Xbox models' units
  const float up = std::fmin(std::fmax((y - kLow) / (kHigh - kLow), 0.0f), 1.0f);
  n[1] = 21 + 49 * up;
  n[2] = (z > kMiddleZ ? 1.0f : -1.0f) * (22 - 4 * up);
  n[0] = (x > 0 ? -1.0f : 1.0f) * std::sqrt(127 * 127 - n[1] * n[1] - n[2] * n[2]);
}

}  // namespace

namespace ge {

// Before a model is drawn (sub_8209AB98).
void PrepareSatellite(uint8_t* base, uint32_t model) {
  if (!model || LD32(base, model + 8) != kHeader || !REXCVAR_GET(ge_fix_satellite)) return;
  for (int look = 0; look < 2; ++look) {
    const uint32_t res = LD32(base, kHeader + kRes[look]);
    const uint32_t rg = res ? LD32(base, res + 8) : 0;
    const uint32_t header = rg ? LD32(base, rg + 0xEC) : 0;
    const uint32_t list = header ? LD32(base, header) : 0;
    if (!list || LD32(base, list + kBufferOp[look]) != 0x001C2E00u) continue;
    const uint32_t vbd = LD32(base, list + kBufferOp[look] + 8);
    const uint32_t data = LD32(base, vbd + 8) & ~3u;
    if (LD32(base, vbd) != kStride || LD32(base, vbd + 12) != kStride * kVertices[look] || !data) continue;
    const uint32_t host = data + (data >= 0xE0000000u ? ge::E0HostOffset() : 0u);
    const uint32_t first = LD32(base, host + 12);
    if (first != 0x1FFu && first != 0x201u) continue;  // done, or not flat
    for (uint32_t i = 0; i < kVertices[look]; ++i) {
      const uint32_t v = host + kStride * i;
      float n[3];
      Normal(LDF32(base, v), LDF32(base, v + 4), LDF32(base, v + 8), n);
      uint32_t packed = 0;
      for (int k = 0; k < 3; ++k) packed |= (uint32_t(int32_t(std::lround(n[k] / 127 * 511))) & 0x3FFu) << (10 * k);
      ST32(base, v + 12, packed);
    }
    REXKRNL_INFO("GESATELLITE {} panels: the N64's normals", look ? "classic" : "remastered");
  }
}

}  // namespace ge
