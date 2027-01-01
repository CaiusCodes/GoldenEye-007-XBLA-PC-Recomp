// ge_picture_edges.cpp
//
// Classic graphics: pictures that must stop at their edge. The N64 says for
// every wall picture whether it repeats past its edge, stops there or is
// mirrored. The Xbox files of the original levels lost most of that: nearly
// every picture repeats. Where a surface is larger than its picture the wrong
// side of it shows again, such as the bright end of the light beam in Dam's
// underground room as a white band above the floor.
//
// The table holds each surface that needs it, found by matching the triangles
// of the level files with the N64's: the picture's number in the level's draw
// list, the sampler the file gives it and the N64's rule for both directions.
// Surfaces that share a draw with ones that must repeat are not in it. A draw
// list picks a sampler (addressing and filter states) by number for each
// picture (op 0x2D), so the level gets a longer sampler table with the missing
// kinds, and those ops their number.
//
// The same files draw some surfaces from one side only that the N64 draws from
// both, such as the grate over that light shaft: its bars were missing from
// below. Those lists switch culling by the draw's own setting (op 0x0D, state
// 0x38); for these it becomes "off" (op 0x0C, value 0), as Rare has it for others.
// Cradle's remastered list has one of these too: the four white cables from the
// bridge's towers to the far pylons were there, but only showed from above.

#include <atomic>
#include <cstdint>
#include <cstring>

#include "ge_guest_memory.h"
#include <rex/cvar.h>
#include <rex/logging/api.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

REXCVAR_DEFINE_BOOL(ge_fix_picture_edges, true, "Video",
                    "Wall pictures end (classic graphics) and show from both sides where they do on the N64 (Dam's light beam and grate, Cradle's cables)");

namespace {

enum : uint8_t { kRepeat = 0, kMirror = 1, kStop = 2 };  // D3DTADDRESS_ values
struct Surface {
  const char* level;  // folder in original\background
  uint16_t picture;
  uint8_t sampler;    // the file's
  uint8_t u, v;
  uint16_t at[3];     // its sampler words, from the list's start (one per look of the shader)
};
constexpr Surface kSurfaces[] = {
    // dam
    {"dam", 53, 0, 2, 2, {0x31DC, 0x31F8, 0x321C}},
    // silo
    {"silo", 50, 0, 2, 2, {0x3598, 0x35D8, 0x3620}},
    {"silo", 35, 0, 2, 2, {0x3F78, 0x3FB8, 0x4000}},
    {"silo", 57, 0, 2, 2, {0x4428, 0x4468, 0x44B0}},
    // depot
    {"depot", 7, 0, 0, 2, {0x70C, 0x744, 0x784}},
    {"depot", 13, 0, 2, 2, {0xCC4, 0xCFC, 0xD3C}},
    {"depot", 52, 0, 2, 2, {0x2F24, 0x2F5C, 0x2F9C}},
    {"depot", 71, 0, 2, 2, {0x3EE0, 0x3EFC, 0x3F20}},
    {"depot", 86, 0, 1, 1, {0x4D34, 0x4D74, 0x4DBC}},
    {"depot", 89, 0, 0, 2, {0x5014, 0x5054, 0x509C}},
    {"depot", 137, 0, 2, 2, {0x7E18, 0x7E58, 0x7EA0}},
    {"depot", 141, 0, 2, 2, {0x81A8, 0x81E8, 0x8230}},
    {"depot", 89, 0, 0, 2, {0x8F04, 0x8F44, 0x8F8C}},
    // statuepark
    {"statuepark", 0, 0, 0, 2, {0x104, 0x144, 0x18C}},
    {"statuepark", 1, 0, 0, 2, {0x1F4, 0x234, 0x27C}},
    {"statuepark", 2, 0, 0, 2, {0x2E4, 0x324, 0x36C}},
    {"statuepark", 3, 0, 0, 2, {0x3D4, 0x414, 0x45C}},
    {"statuepark", 4, 0, 0, 2, {0x4C4, 0x504, 0x54C}},
    {"statuepark", 5, 0, 0, 2, {0x5B4, 0x5F4, 0x63C}},
    {"statuepark", 6, 0, 0, 2, {0x6A4, 0x6E4, 0x72C}},
    {"statuepark", 7, 0, 0, 2, {0x794, 0x7D4, 0x81C}},
    {"statuepark", 23, 0, 2, 2, {0x1738, 0x1770, 0x17B0}},
    {"statuepark", 61, 0, 2, 2, {0x39E4, 0x3A1C, 0x3A5C}},
    {"statuepark", 120, 0, 2, 2, {0x7C34, 0x7C74, 0x7CBC}},
    // archives
    {"archives", 61, 0, 2, 2, {0x3B9C, 0x3BDC, 0x3C24}},
    {"archives", 65, 0, 2, 2, {0x40DC, 0x40F8, 0x411C}},
    {"archives", 85, 0, 0, 2, {0x4E48, 0x4E64, 0x4E88}},
    {"archives", 62, 2, 2, 2, {0x515C, 0x519C, 0x51E4}},
    {"archives", 94, 2, 0, 2, {0x5798, 0x57D8, 0x5820}},
    // streets
    {"streets", 7, 0, 0, 2, {0x790, 0x7C8, 0x808}},
    {"streets", 63, 0, 0, 2, {0x3DA0, 0x3DBC, 0x3DE0}},
    {"streets", 64, 0, 0, 2, {0x3E18, 0x3E34, 0x3E58}},
    {"streets", 70, 2, 2, 2, {0x4278, 0x42B8, 0x4300}},
    {"streets", 89, 0, 0, 2, {0x5364, 0x53A4, 0x53EC}},
    {"streets", 55, 0, 2, 2, {0x58CC, 0x590C, 0x5954}},
    // train
    {"train", 50, 0, 2, 2, {0x2FD8, 0x3018, 0x3060}},
    // control
    {"control", 99, 0, 0, 2, {0x60BC, 0x60D8, 0x60FC}},
    {"control", 109, 0, 2, 0, {0x656C, 0x6588, 0x65AC}},
    // facility
    {"facility", 65, 0, 2, 2, {0x3E98, 0x3EB4, 0x3ED8}},
    {"facility", 66, 0, 0, 2, {0x3F10, 0x3F2C, 0x3F50}},
    // frigate
    {"frigate", 8, 0, 2, 2, {0x8F8, 0x938, 0x980}},
    {"frigate", 28, 0, 2, 2, {0x1C34, 0x1C74, 0x1CBC}},
    {"frigate", 64, 0, 0, 2, {0x3DE4, 0x3E1C, 0x3E5C}},
    // aztec
    {"aztec", 9, 0, 0, 2, {0x86C, 0x8A4, 0x8E4}},
    {"aztec", 10, 0, 0, 2, {0x938, 0x970, 0x9B0}},
    {"aztec", 12, 0, 0, 2, {0xAE0, 0xB18, 0xB58}},
    {"aztec", 13, 0, 0, 2, {0xBBC, 0xBF4, 0xC34}},
    {"aztec", 14, 0, 0, 2, {0xC88, 0xCC0, 0xD00}},
    {"aztec", 16, 0, 0, 2, {0xE30, 0xE68, 0xEA8}},
    {"aztec", 17, 0, 0, 2, {0xEFC, 0xF34, 0xF74}},
    {"aztec", 18, 0, 0, 2, {0xFC8, 0x1000, 0x1040}},
    {"aztec", 19, 0, 0, 2, {0x10A4, 0x10DC, 0x111C}},
    {"aztec", 20, 0, 0, 2, {0x1170, 0x11A8, 0x11E8}},
    {"aztec", 22, 0, 0, 2, {0x1318, 0x1350, 0x1390}},
    {"aztec", 23, 0, 0, 2, {0x13E4, 0x141C, 0x145C}},
    {"aztec", 25, 0, 0, 2, {0x157C, 0x15B4, 0x15F4}},
    {"aztec", 26, 0, 0, 2, {0x1648, 0x1680, 0x16C0}},
    {"aztec", 28, 0, 0, 2, {0x1800, 0x1838, 0x1878}},
    {"aztec", 29, 0, 0, 2, {0x18CC, 0x1904, 0x1944}},
    {"aztec", 30, 0, 0, 2, {0x1998, 0x19D0, 0x1A10}},
    {"aztec", 31, 0, 0, 2, {0x1A74, 0x1AAC, 0x1AEC}},
    {"aztec", 32, 0, 0, 2, {0x1B50, 0x1B88, 0x1BC8}},
    {"aztec", 55, 0, 0, 2, {0x2DD4, 0x2E0C, 0x2E4C}},
    {"aztec", 72, 0, 0, 2, {0x3B90, 0x3BC8, 0x3C08}},
    // bunker2
    {"bunker2", 69, 0, 2, 2, {0x47C0, 0x47DC, 0x4800}},
    // runway
    {"runway", 53, 0, 0, 2, {0x30DC, 0x30F8, 0x311C}},
    {"runway", 61, 0, 2, 2, {0x3804, 0x3820, 0x3844}},
    // jungle
    {"jungle", 54, 0, 2, 2, {0x35AC, 0x35EC, 0x3634}},
    // cradle
    {"cradle", 6, 0, 0, 2, {0x6C0, 0x700, 0x748}},
    {"cradle", 23, 0, 0, 2, {0x1830, 0x1868, 0x18A8}},
};
struct BothSides {
  const char* level;
  uint16_t at[8];  // the ops, from the list's start
  bool remastered = false;
};
constexpr BothSides kBothSides[] = {
    {"dam", {0x18DC, 0x2C88, 0x32B4}},
    {"silo", {0xFAC, 0x3918, 0x52E8}},
    {"depot", {0x225C, 0x2B74, 0x2D24, 0x3188, 0x3900, 0x3D14, 0x3D98, 0x4254}},
    {"statuepark", {0x1D00}},
    {"archives", {0x1D5C, 0x28C0}},
    {"streets", {0x3240}},
    {"train", {0x149C, 0x21B4}},
    {"control", {0x27F8, 0x29A8}},
    {"frigate", {0x16E8, 0x343C}},
    {"jungle", {0x16D4, 0x2BB0, 0x2E80}},
    {"cradle", {0xB54, 0x249C}},
    {"cavern", {0x23D8}},
    {"cradle", {0x1EF4}, true},
};
constexpr uint32_t kCullByDraw = 0x000C0D00u, kCullSet = 0x000C0C00u, kCullState = 0x38u;
constexpr uint8_t kKinds[][2] = {{kRepeat, kStop}, {kStop, kStop}, {kStop, kRepeat}, {kMirror, kMirror}};
constexpr uint32_t kKindCount = sizeof(kKinds) / sizeof(kKinds[0]);
constexpr uint32_t kMaxSamplers = 16, kSamplerSize = 80;  // {pointer to the states, count 9}, then {state, value} x 9
constexpr uint32_t kStateU = 0, kStateV = 4;

uint32_t LD32(const uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + (ga >= 0xE0000000u ? ge::E0HostOffset() : 0u) + ga, 4);
  return __builtin_bswap32(v);
}
void ST32(uint8_t* b, uint32_t ga, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(b + (ga >= 0xE0000000u ? ge::E0HostOffset() : 0u) + ga, &v, 4);
}

struct Level {
  uint32_t res = 0, list = 0;
  char path[64] = {};
  const Surface* first = nullptr;
  uint32_t count = 0, samplers = 0;
  const BothSides* both = nullptr;
};
Level g_level;           // the level drawn now
std::atomic<uint32_t> g_cradle_list[2];  // Cradle's draw list per look (1 = classic), once it was drawn
uint32_t g_table = 0;    // our sampler table: pointers, then the added samplers

bool IsLevel(const char* path, const char* level, bool remastered = false) {
  const char* const folder = remastered ? "\\new\\background\\" : "\\original\\background\\";
  const char* name = std::strstr(path, folder);
  if (!name) return false;
  name += std::strlen(folder);
  const size_t n = std::strlen(level);
  return std::strncmp(name, level, n) == 0 && name[n] == '\\';
}

const Surface* FindLevel(const char* path, uint32_t* count) {
  const Surface* first = nullptr;
  *count = 0;
  for (const Surface& s : kSurfaces) {
    if (!IsLevel(path, s.level)) continue;
    if (!first) first = &s;
    ++*count;
  }
  return first;
}

// The file must be the one the table was made from.
bool Matches(const uint8_t* base, const Level& l) {
  for (uint32_t i = 0; i < l.count; ++i) {
    const Surface& s = l.first[i];
    for (uint16_t at : s.at)
      if (LD32(base, l.list + at - 4u) != s.picture || LD32(base, l.list + at) != s.sampler) return false;
  }
  return true;
}

// Copies the level's sampler pointers and adds the four kinds, made from its first sampler.
bool MakeSamplers(uint8_t* base, uint32_t table, uint32_t* count) {
  const uint32_t sampler = LD32(base, table);
  if (sampler <= table || sampler - table > 4 * kMaxSamplers || LD32(base, sampler + 4u) != 9u) return false;
  *count = (sampler - table) / 4u;
  if (!g_table) g_table = rex::system::kernel_state()->memory()->SystemHeapAlloc(4 * (kMaxSamplers + kKindCount) + kKindCount * kSamplerSize);
  if (!g_table) return false;
  for (uint32_t i = 0; i < *count; ++i) ST32(base, g_table + 4 * i, LD32(base, table + 4 * i));
  const uint32_t states = LD32(base, sampler);
  for (uint32_t k = 0; k < kKindCount; ++k) {
    const uint32_t mine = g_table + 4 * (kMaxSamplers + kKindCount) + k * kSamplerSize;
    ST32(base, g_table + 4 * (*count + k), mine);
    ST32(base, mine, mine + 8u);
    ST32(base, mine + 4u, 9u);
    for (uint32_t i = 0; i < 9; ++i) {
      const uint32_t state = LD32(base, states + 8 * i);
      ST32(base, mine + 8 + 8 * i, state);
      ST32(base, mine + 12 + 8 * i, state == kStateU ? kKinds[k][0] : state == kStateV ? kKinds[k][1] : LD32(base, states + 8 * i + 4));
    }
  }
  return true;
}

}  // namespace

namespace ge {
uint32_t CradleList(bool classic) { return g_cradle_list[classic ? 1 : 0].load(std::memory_order_relaxed); }
}  // namespace ge

// Before each draw list (ge_door_draw_begin).
void ge_picture_edges(uint8_t* base, uint32_t res) {
  if (!res) return;
  const uint32_t rg = LD32(base, res + 8u);
  const uint32_t hdr = rg ? LD32(base, rg + 0xECu) : 0;
  const uint32_t list = hdr ? LD32(base, hdr) : 0;
  if (!list) return;
  const char* path = reinterpret_cast<const char*>(base + res + 16u);
  if (std::strncmp(path, g_level.path, sizeof(g_level.path)) != 0 || g_level.res != res || g_level.list != list) {
    uint32_t count = 0;
    const Surface* first = FindLevel(path, &count);
    const BothSides* both = nullptr;
    for (const BothSides& b : kBothSides)
      if (IsLevel(path, b.level, b.remastered)) both = &b;
    if (!first && !both) return;  // another model: keep the level's
    g_level = Level{};
    g_level.res = res;
    g_level.list = list;
    std::memcpy(g_level.path, path, sizeof(g_level.path));
    g_level.first = first;
    g_level.count = count;
    g_level.both = both;
    for (int classic = 0; classic < 2; ++classic)
      if (IsLevel(path, "cradle", !classic)) g_cradle_list[classic].store(list, std::memory_order_relaxed);
  }
  Level& l = g_level;
  if (!l.count && !l.both) return;
  const bool on = REXCVAR_GET(ge_fix_picture_edges);
  const bool set = l.count ? LD32(base, list + l.first->at[0]) != l.first->sampler
                           : LD32(base, list + l.both->at[0]) == kCullSet;
  if (set == on) return;
  if (on && l.count) {
    const uint32_t table = LD32(base, hdr + 4u);
    if (!Matches(base, l) || (table != g_table && !MakeSamplers(base, table, &l.samplers))) {
      REXKRNL_WARN("GEEDGES {}: not the file expected, left alone", l.path);
      l.count = 0;
      l.both = nullptr;
      return;
    }
    ST32(base, hdr + 4u, g_table);  // stays when switched off: the file's samplers come first in it
  }
  for (uint32_t i = 0; i < l.count; ++i) {
    const Surface& s = l.first[i];
    uint32_t sampler = s.sampler;
    for (uint32_t k = 0; on && k < kKindCount; ++k)
      if (kKinds[k][0] == s.u && kKinds[k][1] == s.v) sampler = l.samplers + k;
    for (uint16_t at : s.at) ST32(base, list + at, sampler);
  }
  uint32_t both = 0;
  for (uint32_t i = 0; l.both && i < sizeof(l.both->at) / sizeof(l.both->at[0]) && l.both->at[i]; ++i) {
    const uint32_t op = list + l.both->at[i];
    if (LD32(base, op) != (on ? kCullByDraw : kCullSet) || LD32(base, op + 4u) != kCullState || LD32(base, op + 8u)) continue;
    ST32(base, op, on ? kCullSet : kCullByDraw);
    ++both;
  }
  REXKRNL_INFO("GEEDGES {}: {} surfaces {}, {} drawn from {}", l.path, l.count, on ? "stop at their picture's edge" : "as in the file", both,
               on ? "both sides" : "one side");
}
