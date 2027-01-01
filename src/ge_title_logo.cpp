// ge_title_logo.cpp
//
// The GoldenEye logo in the opening. The ring through its letters is red on the N64
// (corner colour FF0000, unlit). The Xbox models, both looks, came with a modelling
// program's default grey for that part, so it was silver. This gives it the N64's red.

#include <cstdint>
#include <cstring>

#include "ge_guest_memory.h"
#include "ge_init.h"  // PPCContext + generated function decls
#include <rex/cvar.h>
#include <rex/logging/api.h>

REXCVAR_DEFINE_BOOL(ge_fix_title_logo, true, "Video",
                    "Opening: the ring of the GoldenEye logo is red, as on the N64 (off: grey)");

namespace {

constexpr uint32_t kHeader = 0x824D44D0u;  // ModelFileHeader of prop "goldeneyelogo"
constexpr uint32_t kRes[2] = {40u, 32u};   // its rendergraph resources: remastered, classic
constexpr uint32_t kOne = 0x3F800000u, kHalf = 0x3F000000u;

uint32_t LD32(const uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
void ST32(uint8_t* b, uint32_t ga, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(b + ga, &v, 4);
}

}  // namespace

namespace ge {

// Before a model is drawn (sub_8209AB98).
void PrepareTitleLogo(uint8_t* base, uint32_t model) {
  if (!model || LD32(base, model + 8) != kHeader || !REXCVAR_GET(ge_fix_title_logo)) return;
  // The ring's shader constants 12 (white) and 13 (the grey): one op per pass.
  constexpr uint32_t kOp[11] = {0x002C0600u, 0, 0x000C0002u, kOne, kOne, kOne, kOne, kHalf, kHalf, kHalf, kOne};
  for (int look = 0; look < 2; ++look) {
    const uint32_t res = LD32(base, kHeader + kRes[look]);
    const uint32_t rg = res ? LD32(base, res + 8) : 0;
    const uint32_t header = rg ? LD32(base, rg + 0xEC) : 0;
    uint32_t op = header ? LD32(base, header) : 0;
    if (!op) continue;
    int changed = 0;
    for (int i = 0; i < 64; ++i) {
      const uint32_t size = LD32(base, op) >> 16;
      if (size < 4 || size > 64 || (size & 3)) break;
      bool match = size == sizeof(kOp);
      for (uint32_t k = 0; match && k < 11; ++k) match = LD32(base, op + 4 * k) == kOp[k];
      if (match) {
        ST32(base, op + 28, kOne);
        ST32(base, op + 32, 0);
        ST32(base, op + 36, 0);
        ++changed;
      }
      op += size;
    }
    if (changed) REXKRNL_INFO("GETITLELOGO {}: the ring is red ({} passes)", look ? "classic" : "remastered", changed);
  }
}

}  // namespace ge
