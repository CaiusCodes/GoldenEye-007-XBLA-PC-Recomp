// ge_held_guns.cpp
//
// Pistols in other characters' hands, Remastered graphics (j, 2026-12-31: a
// teammate's PP7 sat too low in co-op). The game puts a held gun where the
// classic model wants it, on top of the classic fist. The remastered hands are
// higher and the remastered pistols have a whole grip, so the grip came out
// below the fist. The remastered models are drawn a little higher in the hand:
// the picture only, the gun itself (its shots, its place when dropped) stays.
// Held guns are made by the same game code for guards, players in a match and
// co-op teammates (sub_820E2AD8), so all of them are covered.

#include <cstdint>
#include <cstring>

#include "ge_guest_memory.h"
#include "ge_init.h"

namespace {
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
void STF32(uint8_t* b, uint32_t ga, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  ST32(b, ga, v);
}
constexpr uint32_t kClassicFlag = 0x82F0DF11u;  // byte: 1 = classic graphics

// How far up (a pistol's own z axis, about 11 of its units to one of the
// level's), chosen from pictures of each gun in Bond's and in a woman's hand. The
// Golden Gun and the long guns sit well as they are.
struct Lift {
  const char* folder;
  float up;
};
constexpr Lift kLifts[] = {
    {"\\chrwppk\\", 28.0f},     // PP7
    {"\\chrwppksil\\", 28.0f},  // silenced PP7
    {"\\chrtt33\\", 28.0f},     // DD44
    {"\\chrruger\\", 10.0f},    // Cougar Magnum
};
}  // namespace

namespace ge {
// Around a model's draw (sub_8209AB98): moves the matrices of a gun that hangs on
// another model (+24, a character), and puts them back.
bool LiftHeldGun(uint8_t* base, uint32_t model, float (&kept)[8][3], uint32_t& count) {
  count = 0;
  if (!model || base[kClassicFlag] != 0 || LD32(base, model + 24) == 0) return false;
  const uint32_t header = LD32(base, model + 8), matrices = LD32(base, model + 12);
  const uint32_t res = header ? LD32(base, header + 40) : 0;
  if (!res || !matrices) return false;
  const char* path = reinterpret_cast<const char*>(base + res + 16);
  if (!std::strstr(path, "\\new\\prop\\chr")) return false;
  float up = 0;
  for (const Lift& l : kLifts)
    if (std::strstr(path, l.folder)) up = l.up;
  count = up != 0 ? uint32_t(base[header + 14]) << 8 | base[header + 15] : 0;
  if (count == 0 || count > 8) return count = 0, false;
  for (uint32_t m = 0; m < count; ++m)
    for (uint32_t c = 0; c < 3; ++c) {
      const uint32_t at = matrices + 64 * m + 48 + 4 * c;
      kept[m][c] = LDF32(base, at);
      STF32(base, at, kept[m][c] + up * LDF32(base, matrices + 32 + 4 * c));
    }
  return true;
}
void PutHeldGunBack(uint8_t* base, uint32_t model, const float (&kept)[8][3], uint32_t count) {
  const uint32_t matrices = LD32(base, model + 12);
  for (uint32_t m = 0; m < count; ++m)
    for (uint32_t c = 0; c < 3; ++c) STF32(base, matrices + 64 * m + 48 + 4 * c, kept[m][c]);
}
}  // namespace ge
