// ge_caius_crates.cpp
//
// Two crates with "CAIUS" on them, after the port's author: one in Depot (the
// stack in the corner by the roller door of the west warehouse) and one in Dam
// (the last crate at the end of the dock). Both already have a word stencilled on
// them, as a see-through picture of its own on top of the crate. While one of
// these two is drawn, that picture is changed for ours, so the place, size and
// light are the ones the game gave it, and no other crate is touched. Dam's has
// the colour of the game's word there; Depot's is black (the game's is red). The
// lettering is drawn here, in the style of each crate's own: worn stencil with
// remastered graphics, small blurred letters with classic graphics.
//
// Nothing else depends on this file: ge_caius_crates = false turns it off, and to
// take it out remove the file and the call in ge_jungle_set_texture (ge_hooks.cpp).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ge::caius {

constexpr int kSize = 256;  // our pictures are square; the crates stretch them as they do their own

struct Pixel { uint8_t r, g, b, a; };

// A look: the picture the letters are laid out in (w x h, the size of the game's
// own), where they stand in it, and how they are drawn.
struct Style {
  int w, h;
  float left, right, top, base;  // the letters go from top to base
  float thick_x, thick_y;        // of upright and level strokes
  float gap;                     // of the stencil's bridges, 0 = none
  float wear;                    // 0 = none
  uint8_t grey;
  bool sharp;                    // painted at full size; otherwise in w x h pixels and blurred
};

inline float Hash(int x, int y) {
  uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + 77u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return float((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
}
inline float Noise(float x, float y) {
  const float fx = std::floor(x), fy = std::floor(y);
  const int ix = int(fx), iy = int(fy);
  float u = x - fx, v = y - fy;
  u = u * u * (3 - 2 * u);
  v = v * v * (3 - 2 * v);
  return (Hash(ix, iy) * (1 - u) + Hash(ix + 1, iy) * u) * (1 - v) +
         (Hash(ix, iy + 1) * (1 - u) + Hash(ix + 1, iy + 1) * u) * v;
}

struct Box { float x0, y0, x1, y1; };
inline bool In(const Box& b, float x, float y) { return x >= b.x0 && x < b.x1 && y >= b.y0 && y < b.y1; }
// Inside an oval-cornered box (corner radii rx, ry).
inline bool InRound(const Box& b, float rx, float ry, float x, float y) {
  if (!In(b, x, y)) return false;
  const float dx = std::max({b.x0 + rx - x, x - (b.x1 - rx), 0.0f}) / rx;
  const float dy = std::max({b.y0 + ry - y, y - (b.y1 - ry), 0.0f}) / ry;
  return dx * dx + dy * dy <= 1.0f;
}
// A round stroke along the inside of a box.
inline bool Ring(const Box& b, float tx, float ty, float x, float y) {
  const float w = b.x1 - b.x0, h = b.y1 - b.y0, rx = w * 0.42f, ry = std::min(h * 0.5f, w * 0.46f);
  if (!InRound(b, rx, ry, x, y)) return false;
  const Box in{b.x0 + tx, b.y0 + ty, b.x1 - tx, b.y1 - ty};
  return !(in.x1 > in.x0 && in.y1 > in.y0 &&
           InRound(in, std::max(0.1f, rx - tx), std::max(0.1f, ry - ty), x, y));
}

// Is (x, y) inside letter c, which stands from x0 to x1?
inline bool Letter(char c, const Style& s, float x0, float x1, float x, float y) {
  if (x < x0 || x >= x1) return false;
  const float tx = s.thick_x, ty = s.thick_y, mid = (x0 + x1) / 2, t = s.top, b = s.base;
  const float half = (t + b) / 2;
  const bool bridge = std::fabs(x - mid) < s.gap / 2;
  if (y < t || y >= b) return false;
  switch (c) {
    case 'C':
      if (x > mid && std::fabs(y - half) < (b - t) * 0.16f) return false;
      return !bridge && Ring({x0, t, x1, b}, tx, ty, x, y);
    case 'A': {
      const float off = std::fabs(x - mid), down = (y - t) / (b - t);
      const float leg = tx * 0.55f + ((x1 - x0) / 2 - tx * 0.55f) * down;  // the outer edge, from the middle
      if (off >= leg) return false;
      const float inner = leg - tx;
      if (off >= inner) return !bridge || inner < 0;
      const float bar = t + (b - t) * 0.62f;
      return y >= bar && y < bar + ty && off < inner - s.gap / 2;
    }
    case 'I': return true;
    case 'U': return !bridge && Ring({x0, t - (b - t), x1, b}, tx, ty, x, y);
    case 'S': {
      const float u1 = half + ty / 2, l0 = half - ty / 2;
      if (bridge && std::fabs(y - half) > ty / 2) return false;
      const bool upper = Ring({x0, t, x1, u1}, tx, ty, x, y) && !(x > mid && y > t + (u1 - t) * 0.42f && y < l0);
      const bool lower = Ring({x0, l0, x1, b}, tx, ty, x, y) && !(x < mid && y < b - (b - l0) * 0.42f && y > u1);
      return (upper && !(x > mid && y >= l0 && x > x1 - tx * 0.6f)) || (lower && !(x < mid && y <= u1 && x < x0 + tx * 0.6f));
    }
  }
  return false;
}

// Is a point of the picture (in the style's own pixels) painted?
inline bool Painted(const Style& s, float x, float y) {
  // Letters and their widths against each other, with the space after each.
  static constexpr struct { char c; float w; } kWord[] = {{'C', 1.0f}, {'A', 1.1f}, {'I', 0.0f}, {'U', 1.0f}, {'S', 0.95f}};
  const float space = s.thick_x * 0.45f + (s.right - s.left) * 0.018f;
  float wide = 0;
  for (const auto& l : kWord) wide += l.w;
  const float unit = (s.right - s.left - 4 * space - s.thick_x) / wide;
  float at = s.left;
  for (const auto& l : kWord) {
    const float w = l.w > 0 ? l.w * unit : s.thick_x;
    if (Letter(l.c, s, at, at + w, x, y)) return true;
    at += w + space;
  }
  return false;
}

inline std::vector<Pixel> Paint(const Style& s) {
  std::vector<Pixel> out(size_t(kSize) * kSize);
  if (s.sharp) {
    for (int y = 0; y < kSize; ++y) {
      for (int x = 0; x < kSize; ++x) {
        const float px = (x + 0.5f) * s.w / kSize, py = (y + 0.5f) * s.h / kSize;
        // Worn paint: edges eaten away unevenly, specks missing, more of it in patches.
        const float patch = Noise(px / 17, py / 13);
        const float jx = (Noise(px / 2.1f, py / 2.1f + 50) - 0.5f) * 3.0f * s.wear * (0.4f + patch);
        const float jy = (Noise(px / 2.1f + 90, py / 2.1f) - 0.5f) * 3.0f * s.wear * (0.4f + patch);
        int hit = 0;
        for (int k = 0; k < 4; ++k)
          hit += Painted(s, px + jx + (k & 1 ? 0.25f : -0.25f) * s.w / kSize, py + jy + (k & 2 ? 0.25f : -0.25f) * s.h / kSize);
        const float speck = Noise(px / 1.5f + 200, py / 1.5f) * 0.75f + Noise(px / 5, py / 5 + 300) * 0.25f;
        const bool gone = speck > 0.90f - 0.36f * s.wear * patch;
        const uint8_t g = uint8_t(std::clamp(s.grey - 10 + 14 * Noise(px / 6, py / 6 + 400), 0.0f, 255.0f));
        if (hit && !gone) out[size_t(y) * kSize + x] = {g, g, g, uint8_t(hit * 255 / 4)};
      }
    }
    return out;
  }
  // Few pixels, as the N64's, then enlarged smoothly as the game would show them.
  std::vector<float> coarse(size_t(s.w) * s.h);
  for (int y = 0; y < s.h; ++y)
    for (int x = 0; x < s.w; ++x)
      for (int k = 0; k < 16; ++k)
        coarse[size_t(y) * s.w + x] += Painted(s, x + (k % 4 + 0.5f) / 4, y + (k / 4 + 0.5f) / 4) / 16.0f;
  for (int y = 0; y < kSize; ++y) {
    for (int x = 0; x < kSize; ++x) {
      const float px = (x + 0.5f) * s.w / kSize - 0.5f, py = (y + 0.5f) * s.h / kSize - 0.5f;
      const int x0 = int(std::floor(px)), y0 = int(std::floor(py));
      auto at = [&](int i, int j) { return coarse[size_t(std::clamp(j, 0, s.h - 1)) * s.w + std::clamp(i, 0, s.w - 1)]; };
      const float u = px - x0, v = py - y0;
      const float c = (at(x0, y0) * (1 - u) + at(x0 + 1, y0) * u) * (1 - v) + (at(x0, y0 + 1) * (1 - u) + at(x0 + 1, y0 + 1) * u) * v;
      const uint8_t g = uint8_t(s.grey * std::min(1.0f, c));  // (some crates add the colour, others use the alpha)
      out[size_t(y) * kSize + x] = {g, g, g, uint8_t(255 * std::min(1.0f, c))};
    }
  }
  return out;
}

constexpr Style kDepotNew{256, 128, 13, 236, 34, 101, 14, 10.5f, 4, 1.1f, 0, true};
constexpr Style kDepotClassic{64, 32, 1, 63, 3, 27, 3.4f, 3, 0, 0, 0, false};
constexpr Style kDamNew{256, 64, 31, 228, 12, 52, 16, 8, 4, 0.75f, 149, true};
constexpr Style kDamClassic{128, 16, 1, 127, 0, 15, 9.5f, 3, 1.6f, 0, 212, false};

}  // namespace ge::caius

#ifndef GE_CAIUS_PREVIEW

#include "ge_guest_memory.h"
#include "ge_init.h"  // PPCContext + generated function decls
#include "ge_texture_build.h"
#include "ge_texture_made.h"
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging/api.h>

REXCVAR_DEFINE_BOOL(ge_caius_crates, true, "Video", "One crate in Depot and one in Dam have \"CAIUS\" written on them");

namespace {

constexpr uint32_t kStage = 0x82423E00u;

uint32_t LD32(const uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
float LDF32(const uint8_t* b, uint32_t ga) {
  const uint32_t v = LD32(b, ga);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

struct Crate {
  uint32_t stage, model;  // the object's model number
  float x, z;             // where the level puts it
};
constexpr Crate kCrates[] = {{30, 88, -2932.0f, -3197.0f}, {33, 82, 727.6f, -6749.7f}};

// The words on them: told apart by size and by a hash of the picture's first 256
// bytes, as the other texture changes are.
struct Word {
  uint32_t width, height, hash;
  const ge::caius::Style* style;
  uint32_t texture;  // ours, made once and kept for the whole run
  bool tried;
};
Word g_words[] = {{256, 128, 0x7AA9AA05u, &ge::caius::kDepotNew, 0, false},
                  {64, 32, 0x523B8771u, &ge::caius::kDepotClassic, 0, false},
                  {256, 64, 0x7AA9AA05u, &ge::caius::kDamNew, 0, false},
                  {128, 16, 0x8991E01Eu, &ge::caius::kDamClassic, 0, false}};
bool g_drawing = false;  // one of the two crates is being drawn

std::vector<uint8_t> Painted(const ge::caius::Style& style) {
  static_assert(ge::caius::kSize == ge::texture::kSize);
  std::vector<ge::texture::Pixel> img;
  for (const ge::caius::Pixel& p : ge::caius::Paint(style)) img.push_back({p.r, p.g, p.b, p.a});
  return ge::texture::Encode(std::move(img));
}

// A texture object like `like` (the crate's own word) with our picture.
uint32_t Build(uint8_t* base, const ge::caius::Style& style, uint32_t like) {
  const uint32_t obj = ge::texture::Make(base, Painted(style), like, true);
  REXKRNL_INFO("GECAIUS lettering {:08X} in place of {:08X}", obj, like);
  return obj;
}

}  // namespace

std::vector<uint8_t> ge::made::CaiusWord(bool dam, bool classic) {
  using namespace ge::caius;
  if (!REXCVAR_GET(ge_caius_crates)) return {};
  return Painted(dam ? (classic ? kDamClassic : kDamNew) : (classic ? kDepotClassic : kDepotNew));
}

namespace ge {

// The texture to set in place of `texture` (0 = leave it).
uint32_t CaiusTexture(uint8_t* base, uint32_t texture) {
  if (!g_drawing || !texture) return 0;
  const uint32_t f1 = LD32(base, texture + 32), f2 = LD32(base, texture + 36);
  const uint32_t width = (f2 & 0x1FFF) + 1, height = ((f2 >> 13) & 0x1FFF) + 1, at = f1 & 0xFFFFF000u;
  if ((f1 & 0x3F) != 18 || at < 0xE0000000u || at > 0xFFFF0000u) return 0;
  uint32_t hash = 0;
  for (Word& word : g_words) {
    if (width != word.width || height != word.height) continue;
    if (!hash) {
      hash = 0x811C9DC5u;
      for (uint32_t i = 0; i < 256; ++i) hash = (hash ^ base[at + E0HostOffset() + i]) * 0x01000193u;
    }
    if (hash != word.hash) continue;
    if (!word.tried) {
      word.tried = true;
      word.texture = Build(base, *word.style, texture);
    }
    return word.texture;
  }
  return 0;
}

}  // namespace ge

// Draws an object (r3 = its prop).
extern "C" REX_FUNC(sub_820D9F30) {
  const uint32_t prop = ctx.r3.u32, stage = LD32(base, kStage);
  bool ours = false;
  for (const Crate& c : kCrates) {
    if (stage != c.stage || !prop || !REXCVAR_GET(ge_caius_crates)) continue;
    const uint32_t obj = LD32(base, prop + 8);
    ours = obj > 0x40000000u && (LD32(base, obj + 4) >> 16) == c.model && std::fabs(LDF32(base, prop + 12) - c.x) < 8.0f &&
           std::fabs(LDF32(base, prop + 20) - c.z) < 8.0f;
  }
  g_drawing = ours;
  __imp__sub_820D9F30(ctx, base);
  g_drawing = false;
}

#endif  // GE_CAIUS_PREVIEW
