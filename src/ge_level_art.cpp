// ge_level_art.cpp
//
// Small faults in the pictures and colours of single models, put right in the
// player's own data as the model is first drawn (and again after a level is
// loaded anew). Each change looks for exactly the data it was made for and does
// nothing with any other.
//
//  - Depot's stacked containers: the panel with the picture in the bottom row is
//    painted full white in the remastered models, while the wall round it darkens
//    towards the floor. It now gets the wall's own shade.
//  - Jungle's big trees: the hanging vines' picture has a few stray pixels in its
//    empty bottom corner, which hung in mid-air as a small dark sprig.

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "ge_guest_memory.h"
#include "ge_init.h"  // PPCContext + generated function decls
#include "ge_texture_made.h"
#include <rex/hook.h>
#include <rex/logging/api.h>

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
// Vertices and pictures sit in the 0xE0000000 view.
uint32_t Data(uint32_t ga) { return ga >= 0xE0000000u ? ga + ge::E0HostOffset() : 0; }

// One word: what the file has and what it should be.
struct Word {
  uint32_t at, was, now;
};
struct Model {
  uint32_t list = 0;   // its draw list
  char path[48] = {};  // and its file
  std::vector<Word> words;
  bool stone_door = false;
};
std::unordered_map<uint32_t, Model> g_models;  // res -> its changes
bool g_stone_door = false;

// --- Depot's containers -----------------------------------------------------

// The panel: four corners at z, x from 0 to -100, y from -200 (floor) to -100.
struct Panel {
  const char* path;
  float z;
  uint32_t low, high;  // the wall's shade at the floor and at the panel's top
};
constexpr Panel kPanels[] = {{"game:\\files\\new\\prop\\boxes3x4\\", 0.0f, 0xFF555555u, 0xFF8D8D8Du},
                             {"game:\\files\\new\\prop\\boxes4x4\\", 200.0f, 0xFF555555u, 0xFFA9A9A9u}};
constexpr uint32_t kStride = 24, kColour = 20, kWhite = 0xFFFEFEFEu;

uint32_t Bits(float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  return v;
}

void FindPanel(const uint8_t* base, uint32_t start, uint32_t end, const Panel& panel, std::vector<Word>& words) {
  static constexpr float kCorner[4][2] = {{0, -200}, {0, -100}, {-100, -100}, {-100, -200}};
  for (uint32_t at = start, size = 0; at + 12 <= end; at += size) {
    const uint32_t op = LD32(base, at);
    size = op >> 16;
    if (size < 4) return;
    if (((op >> 8) & 0xFF) != 0x2E) continue;  // a vertex buffer
    const uint32_t vb = LD32(base, at + 8);
    if (vb < 0x40000000u || vb >= 0x50000000u || LD32(base, vb) != kStride) continue;
    const uint32_t data = Data(LD32(base, vb + 8) & ~3u), bytes = LD32(base, vb + 12);
    if (!data || bytes > 0x100000u) continue;
    for (uint32_t v = 0; v + 4 * kStride <= bytes; v += kStride) {
      bool same = true;
      for (uint32_t c = 0; same && c < 4; ++c) {
        const uint32_t p = data + v + c * kStride;
        same = LD32(base, p) == Bits(kCorner[c][0]) && LD32(base, p + 4) == Bits(kCorner[c][1]) &&
               LD32(base, p + 8) == Bits(panel.z) && LD32(base, p + kColour) == kWhite;
      }
      if (!same) continue;
      for (uint32_t c = 0; c < 4; ++c)
        words.push_back({data + v + c * kStride + kColour, kWhite, kCorner[c][1] < -150 ? panel.low : panel.high});
      return;
    }
  }
}

// --- Jungle's vines ---------------------------------------------------------

struct Vines {
  const char* path;
  uint32_t size, hash;  // the picture: its width and height, and its first 256 bytes
};
constexpr Vines kVines[] = {{"game:\\files\\new\\prop\\jungle3tree\\", 256, 0xF958B8C2u},
                            {"game:\\files\\original\\prop\\jungle3tree\\", 64, 0x77EC95F4u}};
constexpr uint32_t kVinesTexture = 4;

// Block (x, y)'s place in a tiled DXT1 texture `blocks` blocks wide.
uint32_t Tiled(uint32_t x, uint32_t y, uint32_t blocks) {
  constexpr uint32_t kLog = 3;
  const uint32_t aligned = (blocks + 31) & ~31u;
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (kLog + 7);
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << kLog;
  const uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + kLog)) + ((y & 1) << 4);
  return ((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

// A block of the corner that still has something in it: `ends` and `pixels` are its words.
bool InSprig(uint32_t ends, uint32_t pixels) { return pixels != 0xFFFFFFFFu || (ends >> 16) > (ends & 0xFFFF); }

void FindSprig(const uint8_t* base, uint32_t rg, const Vines& vines, std::vector<Word>& words) {
  const uint32_t table = LD32(base, rg + 0x7Cu);
  const uint32_t ref = table ? LD32(base, table + 4 * kVinesTexture) : 0;
  const uint32_t texture = ref ? LD32(base, ref + 0x34u) : 0;
  if (!texture) return;
  const uint32_t f1 = LD32(base, texture + 32), data = Data(f1 & ~0xFFFu), mips = Data(LD32(base, texture + 48) & ~0xFFFu);
  if ((f1 & 0x3F) != 18 || !data || !mips || LD32(base, texture + 36) != ((vines.size - 1) << 13 | (vines.size - 1))) return;
  uint32_t hash = 0x811C9DC5u;
  for (uint32_t i = 0; i < 256; ++i) hash = (hash ^ base[data + i]) * 0x01000193u;
  if (hash != vines.hash) return;
  // The corner's last sixteenth, in the picture and in its smaller copies down to
  // 32 wide (each fills a 32 x 32-block tile); the vines end well above it. A see-
  // through block is {00000000, FFFFFFFF} however its bytes are swapped.
  uint32_t level = data;
  for (uint32_t w = vines.size, l = 0; w >= 32; w /= 2, ++l) {
    const uint32_t blocks = w / 4, corner = blocks > 16 ? blocks / 16 : 1;
    for (uint32_t y = blocks - corner; y < blocks; ++y) {
      for (uint32_t x = blocks - corner; x < blocks; ++x) {
        const uint32_t at = level + Tiled(x, y, blocks);
        const uint32_t ends = LD32(base, at), pixels = LD32(base, at + 4);
        if (!InSprig(ends, pixels)) continue;  // empty already
        words.push_back({at, ends, 0});
        words.push_back({at + 4, pixels, 0xFFFFFFFFu});
      }
    }
    level = mips + l * 0x2000u;
  }
}

}  // namespace

void ge::made::ClearVinesCorner(uint8_t* tiled, uint32_t size) {
  const uint32_t blocks = size / 4, corner = blocks > 16 ? blocks / 16 : 1;
  for (uint32_t y = blocks - corner; y < blocks; ++y) {
    for (uint32_t x = blocks - corner; x < blocks; ++x) {
      const uint32_t at = Tiled(x, y, blocks);
      if (!InSprig(LD32(tiled, at), LD32(tiled, at + 4))) continue;
      ST32(tiled, at, 0);
      ST32(tiled, at + 4, 0xFFFFFFFFu);
    }
  }
}

namespace ge {

// Egyptian's stone door of three pieces is being drawn (its textures: ge_egypt_set_texture).
bool StoneDoorDrawn() { return g_stone_door; }

// Called before a model's draw list is run (ge_door_draw_begin).
void LevelArt(uint8_t* base, uint32_t res) {
  g_stone_door = false;
  if (!res) return;
  const uint32_t rg = LD32(base, res + 8u);
  const uint32_t hdr = rg ? LD32(base, rg + 0xECu) : 0;
  const uint32_t list = hdr ? LD32(base, hdr) : 0;
  if (!list) return;
  const char* path = reinterpret_cast<const char*>(base + res + 16u);
  Model& m = g_models[res];
  if (m.list != list || std::strncmp(m.path, path, sizeof(m.path)) != 0) {
    m = Model{};
    m.list = list;
    std::memcpy(m.path, path, sizeof(m.path));
    m.stone_door = std::strstr(path, "\\new\\prop\\cryptdoor2") != nullptr;
    const uint32_t end = LD32(base, hdr + 4u);
    if (end > list && end - list < 0x100000u)
      for (const Panel& p : kPanels)
        if (std::strncmp(path, p.path, std::strlen(p.path)) == 0) FindPanel(base, list, end, p, m.words);
    for (const Vines& v : kVines)
      if (std::strncmp(path, v.path, std::strlen(v.path)) == 0) FindSprig(base, rg, v, m.words);
    if (!m.words.empty()) REXKRNL_INFO("GELEVELART {}: {} words", path, m.words.size());
  }
  g_stone_door = m.stone_door;
  // Done already, unless the same file was read in again and has its own data back.
  bool done = true, whole = true;
  for (const Word& w : m.words) {
    const uint32_t v = LD32(base, w.at);
    done = done && v == w.now;
    whole = whole && v == w.was;
  }
  if (done || !whole) return;
  for (const Word& w : m.words) ST32(base, w.at, w.now);
}

}  // namespace ge
