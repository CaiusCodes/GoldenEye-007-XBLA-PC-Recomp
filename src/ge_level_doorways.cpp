// ge_level_doorways.cpp
//
// Aztec's shuttle vanished when Bond looked up at it from the high walkway or its
// ladder, both graphics modes.
//
// The game draws an object only when the room it is in is drawn, and it works out
// the camera's room by following the line from Bond's feet to his eyes through the
// level's doorways (flat shapes, each joining two rooms). The shuttle bay's lower
// room (66, with the shuttle) and upper room (67) meet in one big level doorway at
// height 365, which is exactly the floor height of both ledges up there. Feet at
// precisely that height count as below it, so on the walkway (a floor of room 66)
// the camera was put in room 67, from which the shuttle's room was only drawn when
// the doorway itself was on screen: when looking down.
//
// The doorway is tilted by a hair: 2 units lower at the walkway's end, 2 higher at
// the end with the small second ledge (a floor of room 67, where passing through
// it is right). The camera is then in the shuttle's room on both. The Community
// Edition (github.com/Graslu/BeanTools) pointed at the problem; its own doorways
// cut the walkway out instead, and lose the shuttle on the second ledge.

#include <cstdint>
#include <cstring>

#include <rex/logging.h>

namespace {

uint32_t Load32(const uint8_t* base, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, base + ga, 4);
  return __builtin_bswap32(v);
}

void StoreFloat(uint8_t* base, uint32_t ga, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(base + ga, &v, 4);
}

}  // namespace

// Once at boot, before any level loads (ge_hooks.cpp).
void ge_fix_level_doorways(uint8_t* base) {
  constexpr uint32_t kAztec = 0x828E8340u;    // the level's room data: +8 = its doorway list
  constexpr uint32_t kSegment = 0x0F000000u;  // addresses in the data count from this until it is loaded
  constexpr uint32_t kDoorway = 66;           // its number in the list (rooms 66 and 67)
  constexpr uint32_t kHeight = 0x43B68000u;   // 365.0
  constexpr uint32_t kFarEnd = 0x447F0000u;   // z 1020, the second ledge's end; the other two corners are at z 87
  const uint32_t list = Load32(base, kAztec + 8) - kSegment;
  const uint32_t entry = kAztec + list + 8 * kDoorway;
  const uint32_t shape = list < 0x10000u ? Load32(base, entry) - kSegment : ~0u;
  const uint32_t corners = kAztec + shape + 4;  // 4 x (x, y, z)
  bool expected = shape < 0x10000u && base[corners - 4] == 4 && base[entry + 4] == 66 && base[entry + 5] == 67;
  for (uint32_t c = 0; expected && c < 4; ++c) expected = Load32(base, corners + 12 * c + 4) == kHeight;
  if (!expected) {
    REXKRNL_WARN("GEDOORWAYS Aztec: not as expected, left as it is");
    return;
  }
  for (uint32_t c = 0; c < 4; ++c) {
    StoreFloat(base, corners + 12 * c + 4, Load32(base, corners + 12 * c + 8) == kFarEnd ? 367.0f : 363.0f);
  }
  REXKRNL_INFO("GEDOORWAYS Aztec: shuttle bay doorway tilted");
}
