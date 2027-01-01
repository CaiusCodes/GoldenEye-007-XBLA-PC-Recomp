// ge_plastique.cpp
//
// Silo's plastique. On the N64 it is a yellow block of C4 with a black timer
// knob on a metal plate. The Xbox files have none: prop "chrplastique" is a copy
// of the covert modem's model ("chrbug") in both looks, and gun "plastique",
// the one in Bond's hand, is missing, so the hand is empty. This draws a block of
// our own in the N64 model's size for both, with a texture made here. It takes the
// place of the first part of the wrong classic model, whose other parts are
// skipped; both looks and the hand draw that one.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "ge_guest_memory.h"
#include "ge_init.h"  // PPCContext + generated function decls
#include "ge_texture_made.h"
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging/api.h>

REXCVAR_DEFINE_BOOL(ge_fix_plastique, true, "Video",
                    "Silo: the plastique is a block of C4 with a timer, in the hand too (the game's files have the covert modem)");

uint32_t ge_make_texture_512(uint8_t* base, const uint8_t* rgb);  // ge_hooks.cpp
std::vector<uint8_t> ge_encode_texture_512(const uint8_t* rgb);

namespace {

constexpr uint32_t kPropHeader = 0x82489014u;  // ModelFileHeader of prop "chrplastique"
constexpr uint32_t kGunHeader = 0x82ED5B54u;   // and of gun "plastique"
constexpr int32_t kPropNumber = 273;
constexpr uint32_t kClassicRes = 32u, kNewRes = 40u;  // a header's rendergraph resources
constexpr float kModelScale = 4.71f;                  // the Xbox models' units against the N64's (the modem in both)
constexpr float kGunScale = 1.775f;                   // the N64's hand model is the same block, larger
constexpr uint32_t kDrawOp = 0x00100100u, kJumpOp = 0x00081900u;
constexpr uint32_t kMaxIndices = 160;  // of the part it replaces

uint32_t g_texture = 0;      // our texture object, kept for the whole run
bool g_texture_tried = false;
bool g_drawing = false;

uint32_t LD32(const uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
void ST32(uint8_t* b, uint32_t ga, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(b + ga, &v, 4);
}
void ST16(uint8_t* b, uint32_t ga, uint16_t v) {
  v = __builtin_bswap16(v);
  std::memcpy(b + ga, &v, 2);
}
void STF32(uint8_t* b, uint32_t ga, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  ST32(b, ga, v);
}
float LDF32(const uint8_t* b, uint32_t ga) {
  const uint32_t v = LD32(b, ga);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

// --- the texture ------------------------------------------------------------

// Areas of the 512x512 picture: the label for the block's top, the one for its
// sides, brushed metal, the knob's ribs, and the dial.
struct Area { float x, y, w, h; };
constexpr Area kTop{0, 0, 256, 256}, kSide{256, 0, 256, 128}, kMetal{256, 128, 128, 128}, kRibs{384, 128, 128, 128},
    kDial{0, 256, 256, 256};

float Hash(int x, int y) {
  uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return float((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
}
float Noise(float x, float y) {
  const float fx = std::floor(x), fy = std::floor(y);
  const int ix = int(fx), iy = int(fy);
  float u = x - fx, v = y - fy;
  u = u * u * (3 - 2 * u);
  v = v * v * (3 - 2 * v);
  return (Hash(ix, iy) * (1 - u) + Hash(ix + 1, iy) * u) * (1 - v) + (Hash(ix, iy + 1) * (1 - u) + Hash(ix + 1, iy + 1) * u) * v;
}
float Segment(float px, float py, float ax, float ay, float bx, float by) {
  const float dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy;
  const float t = l > 0 ? std::clamp(((px - ax) * dx + (py - ay) * dy) / l, 0.0f, 1.0f) : 0.0f;
  return std::hypot(px - ax - t * dx, py - ay - t * dy);
}

// How dark the printing is at (x, y) of a label w x h: a frame, "C4", a line of small print.
float Print(float x, float y, float w, float h) {
  const float s = std::min(w, h) / 128.0f;               // the label is drawn for a 128 square
  const float lx = (x - w / 2) / s, ly = (y - h / 2) / s;  // from its middle
  static constexpr float kStroke[][4] = {
      {-8, -24, -38, -24}, {-38, -24, -44, -18}, {-44, -18, -44, 12}, {-44, 12, -38, 18}, {-38, 18, -8, 18},  // C
      {26, -24, 6, 4}, {6, 4, 44, 4}, {30, -10, 30, 18}};                                                    // 4
  float d = 1e9f;
  for (const auto& k : kStroke) d = std::min(d, Segment(lx, ly, k[0], k[1], k[2], k[3]));
  float ink = std::clamp(4.6f - d + 0.5f, 0.0f, 1.0f);
  // Frame, with gaps.
  const float ex = std::fabs(lx) - 54, ey = std::fabs(ly) - 40;
  const float frame = std::fabs(std::max(ex, ey));
  if (std::max(ex, ey) < 1.2f && std::fabs(lx) > 14) ink = std::max(ink, 0.55f * std::clamp(1.6f - frame, 0.0f, 1.0f));
  // "EXPLOSIVE" in a 5x5 font.
  static constexpr uint8_t kFont[9][5] = {
      {0x1F, 0x10, 0x1E, 0x10, 0x1F}, {0x11, 0x0A, 0x04, 0x0A, 0x11}, {0x1E, 0x11, 0x1E, 0x10, 0x10},
      {0x10, 0x10, 0x10, 0x10, 0x1F}, {0x0E, 0x11, 0x11, 0x11, 0x0E}, {0x0F, 0x10, 0x0E, 0x01, 0x1E},
      {0x0E, 0x04, 0x04, 0x04, 0x0E}, {0x11, 0x11, 0x11, 0x0A, 0x04}, {0x1F, 0x10, 0x1E, 0x10, 0x1F}};
  const float cx = (lx + 43.2f) / 1.6f, cy = (ly - 26) / 1.6f;
  if (cx >= 0 && cx < 54 && cy >= 0 && cy < 5) {
    const int c = int(cx) / 6, col = int(cx) % 6, row = int(cy);
    if (col < 5 && (kFont[c][row] >> (4 - col) & 1)) ink = std::max(ink, 0.8f);
  }
  return ink;
}

void Paint(std::vector<uint8_t>& rgb) {
  rgb.assign(512 * 512 * 3, 0);
  for (int y = 0; y < 512; ++y) {
    for (int x = 0; x < 512; ++x) {
      const float fx = x + 0.5f, fy = y + 0.5f;
      float r = 0, g = 0, b = 0;
      auto in = [&](const Area& a) { return fx >= a.x && fx < a.x + a.w && fy >= a.y && fy < a.y + a.h; };
      if (in(kTop) || in(kSide)) {
        // Clay: soft dents and a little grain. The yellow is in the vertex colours.
        const float clay = 0.80f + 0.16f * (Noise(fx / 22, fy / 14) - 0.5f) + 0.10f * (Noise(fx / 7, fy / 5) - 0.5f) +
                           0.05f * (Hash(x, y) - 0.5f);
        const Area& a = in(kTop) ? kTop : kSide;
        const float ink = Print(fx - a.x, fy - a.y, a.w, a.h) * (0.86f + 0.14f * Noise(fx / 3, fy / 3));
        r = g = b = 255 * clay * (1 - 0.82f * ink);
      } else if (in(kMetal)) {
        const float v = 0.50f + 0.34f * std::sin((fx + fy) / 17) * std::sin((fx - fy) / 41) + 0.16f * (Noise(fx / 40, fy / 1.6f) - 0.5f);
        r = 238 * v, g = 244 * v, b = 255 * v;
      } else if (in(kRibs)) {
        const float v = 0.10f + 0.30f * std::pow(0.5f + 0.5f * std::sin(fx * 6.2832f / 16), 6.0f);
        r = 250 * v, g = 250 * v, b = 255 * v;
      } else if (in(kDial)) {
        const float dx = fx - 128, dy = fy - 384, rr = std::hypot(dx, dy);
        const float turn = std::atan2(dy, dx) / 6.2832f * 60;
        const float off = std::fabs(turn - std::round(turn)) * rr * 6.2832f / 60;
        const int minute = (int(std::lround(turn)) + 60) % 60;
        const bool hour = minute % 5 == 0;
        float v = 0.05f + 0.03f * Noise(fx / 9, fy / 9);
        if (rr > (hour ? 84 : 94) && rr < 106) v = std::max(v, std::clamp((hour ? 3.4f : 1.4f) - off + 0.5f, 0.0f, 1.0f) * 0.85f);
        r = g = b = 255 * v;
        const float hand = Segment(dx, dy, -14, 8, 58, -34);  // the timer's hand, red
        const float red = std::clamp(3.4f - hand, 0.0f, 1.0f);
        r = r * (1 - red) + 200 * red, g = g * (1 - red) + 24 * red, b = b * (1 - red) + 16 * red;
      }
      uint8_t* p = &rgb[(size_t(y) * 512 + x) * 3];
      p[0] = uint8_t(std::clamp(r, 0.0f, 255.0f));
      p[1] = uint8_t(std::clamp(g, 0.0f, 255.0f));
      p[2] = uint8_t(std::clamp(b, 0.0f, 255.0f));
    }
  }
}

// --- the block --------------------------------------------------------------

struct Vertex { float p[3], n[3], u, v; uint32_t colour; };

uint32_t Shade(float s) {  // white, darker
  const uint32_t c = uint32_t(std::clamp(s, 0.0f, 1.0f) * 255 + 0.5f);
  return 0xFF000000u | c << 16 | c << 8 | c;
}

class Mesh {
 public:
  std::vector<Vertex> quads;  // four each, counter-clockwise from outside
  // A quad from corners a, b, c, d; the picture's top left is at a, its top right at b.
  void Quad(const float (&a)[3], const float (&b)[3], const float (&c)[3], const float (&d)[3], const Area& t,
            const uint32_t (&colour)[4]) {
    constexpr float kInset = 3;  // off the edges, for the smaller mips
    const float u0 = t.x + kInset, u1 = t.x + t.w - kInset, v0 = t.y + kInset, v1 = t.y + t.h - kInset;
    const float* corner[4] = {a, b, c, d};
    const float uv[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
    float e[3], f[3], n[3];
    for (int i = 0; i < 3; ++i) e[i] = b[i] - d[i], f[i] = c[i] - a[i];
    n[0] = f[1] * e[2] - f[2] * e[1], n[1] = f[2] * e[0] - f[0] * e[2], n[2] = f[0] * e[1] - f[1] * e[0];
    const float l = std::max(1e-6f, std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]));
    for (int i : {0, 3, 2, 1}) {  // the picture's order is clockwise
      Vertex q{};
      for (int k = 0; k < 3; ++k) q.p[k] = corner[i][k], q.n[k] = n[k] / l;
      q.u = uv[i][0], q.v = uv[i][1], q.colour = colour[i];
      quads.push_back(q);
    }
  }
};

Mesh BuildBlock() {
  Mesh m;
  // The N64 block's colours: yellow on top, uneven, and dark at the bottom.
  constexpr uint32_t kBright = 0xFFFBE37Bu, kYellow = 0xFFDCC66Bu, kDull = 0xFFB4A35Au, kDark = 0xFF403A1Du;
  constexpr float X = 120, Z = 60, T = 8, B = -52;  // half length, half width, top, bottom
  for (int i = 0; i < 2; ++i) {  // each face has the label twice, one on either half
    const float x0 = i ? 0 : -X, x1 = i ? X : 0;
    const uint32_t l = i ? kYellow : kDull, r = i ? kDull : kYellow;
    if (i == 0) m.Quad({x0, T, Z}, {x0, T, -Z}, {x1, T, -Z}, {x1, T, Z}, kTop, {l, kBright, kYellow, r});
    else m.Quad({x1, T, -Z}, {x1, T, Z}, {x0, T, Z}, {x0, T, -Z}, kTop, {r, kYellow, l, kYellow});
    m.Quad({x0, B, Z}, {x1, B, Z}, {x1, B, -Z}, {x0, B, -Z}, kTop, {kDark, kDark, kDark, kDark});
    m.Quad({x0, T, Z}, {x1, T, Z}, {x1, B, Z}, {x0, B, Z}, kSide, {l, r, kDark, kDark});
    m.Quad({x1, T, -Z}, {x0, T, -Z}, {x0, B, -Z}, {x1, B, -Z}, kSide, {r, l, kDark, kDark});
  }
  m.Quad({X, T, Z}, {X, T, -Z}, {X, B, -Z}, {X, B, Z}, kSide, {kYellow, kDull, kDark, kDark});
  m.Quad({-X, T, -Z}, {-X, T, Z}, {-X, B, Z}, {-X, B, -Z}, kSide, {kBright, kDull, kDark, kDark});
  // The metal plate.
  constexpr float P = 42, Q = 25;
  const uint32_t light = Shade(1.0f), side = Shade(0.75f), low = Shade(0.4f);
  m.Quad({-P, Q, -P}, {P, Q, -P}, {P, Q, P}, {-P, Q, P}, kMetal, {light, light, light, light});
  m.Quad({-P, Q, P}, {P, Q, P}, {P, T, P}, {-P, T, P}, kMetal, {side, light, low, low});
  m.Quad({P, Q, -P}, {-P, Q, -P}, {-P, T, -P}, {P, T, -P}, kMetal, {light, side, low, low});
  m.Quad({P, Q, P}, {P, Q, -P}, {P, T, -P}, {P, T, P}, kMetal, {side, light, low, low});
  m.Quad({-P, Q, -P}, {-P, Q, P}, {-P, T, P}, {-P, T, -P}, kMetal, {light, side, low, low});
  // The knob: a sloping foot, ribbed sides and the dial, eight-sided.
  constexpr float R0 = 40, R1 = 31, H1 = 31, H2 = 52;
  float c[9], s[9];
  for (int i = 0; i <= 8; ++i) c[i] = std::cos((i + 0.5f) * 0.7853982f), s[i] = std::sin((i + 0.5f) * 0.7853982f);
  for (int i = 0; i < 8; ++i) {  // (from i to i + 1 runs clockwise seen from above, so i + 1 is on the left)
    const int j = i + 1;
    const uint32_t f = Shade(0.8f), k = Shade(0.45f);
    m.Quad({R1 * c[j], H1, R1 * s[j]}, {R1 * c[i], H1, R1 * s[i]}, {R0 * c[i], Q, R0 * s[i]}, {R0 * c[j], Q, R0 * s[j]}, kRibs, {k, k, f, f});
    m.Quad({R1 * c[j], H2, R1 * s[j]}, {R1 * c[i], H2, R1 * s[i]}, {R1 * c[i], H1, R1 * s[i]}, {R1 * c[j], H1, R1 * s[j]}, kRibs, {light, light, f, f});
  }
  auto dial = [&](int i) {
    Vertex q{};
    q.p[0] = R1 * c[i], q.p[1] = H2, q.p[2] = R1 * s[i];
    q.n[1] = 1;
    q.u = kDial.x + 128 + 118 * c[i], q.v = kDial.y + 128 + 118 * s[i];
    q.colour = light;
    m.quads.push_back(q);
  };
  for (int i : {7, 6, 5, 4, 7, 4, 3, 0, 3, 2, 1, 0}) dial(i);
  return m;
}

// --- putting it in the game's model -------------------------------------------

// Rewrites the loaded classic model once (again after each load): its first draw
// becomes the block, and the list ends there.
bool Patch(uint8_t* base, uint32_t res) {
  static uint32_t patched_draw = 0;
  static bool warned = false;
  const uint32_t rg = res ? LD32(base, res + 8) : 0;
  const uint32_t hdr = rg ? LD32(base, rg + 0xEC) : 0;
  const uint32_t start = hdr ? LD32(base, hdr) : 0;
  const uint32_t end = hdr ? LD32(base, hdr + 4) : 0;
  if (!start || end <= start || end - start > 0x10000) return false;
  if (patched_draw >= start && patched_draw + 24 < end && LD32(base, patched_draw) == kDrawOp &&
      LD32(base, patched_draw + 16) == kJumpOp)
    return true;
  uint32_t draw = 0, last = 0, vbd = 0;
  for (uint32_t p = start; p + 4 <= end;) {
    const uint32_t word = LD32(base, p), size = word >> 16;
    const uint8_t op = base[p + 2];
    if (size < 4 || base[p + 3] != 0) return false;
    if (op == 0x2E && size >= 12 && !vbd) vbd = LD32(base, p + 8);
    if (op == 0x01 && size == 16 && !draw) draw = p;
    if (op == 0x1D) {
      last = p;
      break;
    }
    p += size;
  }
  const uint32_t ibd = draw ? LD32(base, draw + 12) : 0;
  const uint32_t stride = vbd ? LD32(base, vbd) : 0;
  const uint32_t va = vbd ? LD32(base, vbd + 8) & ~3u : 0, vsize = vbd ? LD32(base, vbd + 12) : 0;
  const uint32_t ia = ibd ? LD32(base, ibd + 0x18) & ~1u : 0;
  static const Mesh mesh = BuildBlock();
  const uint32_t count = uint32_t(mesh.quads.size());
  if (!last || LD32(base, draw + 4) != 13 || LD32(base, draw + 8) < count || count > kMaxIndices || stride != 24 ||
      vsize < stride * count || va < 0xE0000000u || ia < 0xE0000000u || (LD32(base, draw + 16) >> 16) < 8) {
    if (!warned) REXKRNL_WARN("GEPLASTIQUE model not as expected; left as it is ({:X} {} {:X} {:X})", draw, stride, va, ia);
    warned = true;
    return false;
  }
  if (!g_texture && !g_texture_tried) {
    g_texture_tried = true;
    std::vector<uint8_t> rgb;
    Paint(rgb);
    g_texture = ge_make_texture_512(base, rgb.data());
  }
  if (!g_texture) return false;
  const uint32_t v = va + ge::E0HostOffset(), x = ia + ge::E0HostOffset();
  for (uint32_t i = 0; i < count; ++i) {
    const Vertex& q = mesh.quads[i];
    const uint32_t at = v + 24 * i;
    uint32_t normal = 0;  // 10 bits signed each
    for (int k = 0; k < 3; ++k) {
      STF32(base, at + 4 * k, q.p[k] * kModelScale);
      normal |= (uint32_t(int32_t(std::lround(q.n[k] * 511))) & 0x3FF) << (10 * k);
    }
    ST32(base, at + 12, normal);
    ST16(base, at + 16, uint16_t(std::lround(q.u * 8)));  // 4096 = the whole texture
    ST16(base, at + 18, uint16_t(std::lround(q.v * 8)));
    const uint32_t c = q.colour;  // red, green, blue here; blue first in the model
    ST32(base, at + 20, (c & 0xFF00FF00u) | (c >> 16 & 0xFFu) | (c & 0xFFu) << 16);
    ST16(base, x + 2 * i, uint16_t(i));
  }
  ST32(base, draw + 8, count);
  ST32(base, draw + 16, kJumpOp);
  ST32(base, draw + 20, last);
  patched_draw = draw;
  REXKRNL_INFO("GEPLASTIQUE the plastique is a block of C4 ({} faces)", count / 4);
  return true;
}

}  // namespace

namespace ge {

std::vector<uint8_t> made::Plastique() {
  if (!REXCVAR_GET(ge_fix_plastique)) return {};
  std::vector<uint8_t> rgb;
  Paint(rgb);
  return ge_encode_texture_512(rgb.data());
}

uint32_t PlastiqueTexture() { return g_drawing ? g_texture : 0; }

// Draws the plastique in place of `model`, if it is one (sub_8209AB98's arguments
// are in ctx). False: not a plastique, or its model couldn't be used.
bool DrawPlastique(PPCContext& ctx, uint8_t* base) {
  const uint32_t model = ctx.r3.u32;
  const uint32_t header = model ? LD32(base, model + 8) : 0;
  if (header != kPropHeader && header != kGunHeader) return false;
  if (!REXCVAR_GET(ge_fix_plastique)) return false;
  const PPCContext saved = ctx;
  constexpr uint32_t kRoom = 0x200u;
  if (!LD32(base, kPropHeader + kClassicRes)) {  // in the hand before any is in the level
    ctx.r1.u64 = saved.r1.u32 - kRoom;
    ctx.r3.s64 = kPropNumber;
    sub_820D03E8(ctx, base);  // loads a prop's model once per level
    ctx = saved;
  }
  const uint32_t res = LD32(base, kPropHeader + kClassicRes);
  if (!Patch(base, res)) return false;
  const uint32_t old_classic = LD32(base, header + kClassicRes), old_new = LD32(base, header + kNewRes);
  const uint32_t matrices = LD32(base, model + 12);
  ST32(base, header + kClassicRes, res);
  ST32(base, header + kNewRes, res);
  if (header == kGunHeader && matrices) {
    const uint32_t m = (saved.r1.u32 - kRoom) & ~15u;
    std::memcpy(base + m, base + matrices, 64);
    for (uint32_t r = 0; r < 3; ++r)
      for (uint32_t c = 0; c < 3; ++c) STF32(base, m + 16 * r + 4 * c, kGunScale * LDF32(base, m + 16 * r + 4 * c));
    ST32(base, model + 12, m);
    ctx.r1.u64 = m - kRoom;
  }
  g_drawing = true;
  __imp__sub_8209AB98(ctx, base);
  g_drawing = false;
  const PPCRegister result = ctx.r3;
  ctx = saved;
  ctx.r3 = result;
  ST32(base, model + 12, matrices);
  ST32(base, header + kClassicRes, old_classic);
  ST32(base, header + kNewRes, old_new);
  return true;
}

}  // namespace ge
