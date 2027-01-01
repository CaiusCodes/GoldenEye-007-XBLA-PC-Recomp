// ge - making a texture of our own while the game runs: a 256 x 256 DXT5 picture
// with its smaller levels, in memory of our own, behind a texture object copied
// from one of the game's. Used by ge_caius_crates.cpp and ge_sharper.cpp.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "ge_guest_memory.h"
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

namespace ge::texture {

struct Pixel { uint8_t r, g, b, a; };

constexpr uint32_t kSize = 256;                        // width and height
constexpr uint32_t kTile = 32 * 32 * 16;               // one 32 x 32-block tile
constexpr uint32_t kBytes = kSize * kSize + 4 * kTile; // the picture and its smaller levels

inline uint32_t Load(const uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
inline void Store(uint8_t* b, uint32_t ga, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(b + ga, &v, 4);
}

// Block (x, y)'s place in a tiled texture `blocks` blocks wide, in bytes; a block
// is 1 << log bytes (DXT1 3, DXT5 4).
inline uint32_t Tiled(uint32_t x, uint32_t y, uint32_t blocks, uint32_t log) {
  const uint32_t aligned = (blocks + 31) & ~31u;
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (log + 7);
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << log;
  const uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + log)) + ((y & 1) << 4);
  return ((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

// One DXT5 block, stored in swapped byte pairs.
inline void EncodeBlock(const Pixel (&px)[16], uint8_t* dst) {
  uint8_t blk[16] = {};
  int a0 = 0, a1 = 255;
  for (const Pixel& p : px) a0 = std::max<int>(a0, p.a), a1 = std::min<int>(a1, p.a);
  uint64_t alpha = 0;
  if (a0 > a1) {
    for (int i = 0; i < 16; ++i) {  // steps from a0 (0) down to a1 (7)
      const int step = ((a0 - px[i].a) * 7 + (a0 - a1) / 2) / (a0 - a1);
      alpha |= uint64_t(step == 0 ? 0 : step == 7 ? 1 : step + 1) << (3 * i);
    }
  }
  // The colours' ends: the two pixels furthest apart.
  int e0 = 0, e1 = 0, far_apart = -1;
  for (int i = 0; i < 16; ++i) {
    for (int j = i + 1; j < 16; ++j) {
      const int dr = px[i].r - px[j].r, dg = px[i].g - px[j].g, db = px[i].b - px[j].b;
      const int d = 2 * dr * dr + 4 * dg * dg + db * db;
      if (d > far_apart) far_apart = d, e0 = i, e1 = j;
    }
  }
  auto pack = [](const Pixel& p) { return uint16_t((p.r * 31 + 127) / 255 << 11 | (p.g * 63 + 127) / 255 << 5 | (p.b * 31 + 127) / 255); };
  uint16_t c0 = pack(px[e0]), c1 = pack(px[e1]);
  if (c0 < c1) std::swap(c0, c1);
  int pal[4][3];
  for (int k = 0; k < 2; ++k) {
    const uint16_t c = k ? c1 : c0;
    pal[k][0] = (c >> 11) * 255 / 31, pal[k][1] = ((c >> 5) & 63) * 255 / 63, pal[k][2] = (c & 31) * 255 / 31;
  }
  for (int n = 0; n < 3; ++n) pal[2][n] = (2 * pal[0][n] + pal[1][n]) / 3, pal[3][n] = (pal[0][n] + 2 * pal[1][n]) / 3;
  uint32_t bits = 0;
  if (c0 > c1) {
    for (int i = 0; i < 16; ++i) {
      int best = 0, least = 1 << 30;
      for (int k = 0; k < 4; ++k) {
        const int dr = px[i].r - pal[k][0], dg = px[i].g - pal[k][1], db = px[i].b - pal[k][2];
        const int d = 2 * dr * dr + 4 * dg * dg + db * db;
        if (d < least) least = d, best = k;
      }
      bits |= uint32_t(best) << (2 * i);
    }
  }
  blk[0] = uint8_t(a0), blk[1] = uint8_t(a1);
  for (int i = 0; i < 6; ++i) blk[2 + i] = uint8_t(alpha >> (8 * i));
  blk[8] = uint8_t(c0), blk[9] = uint8_t(c0 >> 8), blk[10] = uint8_t(c1), blk[11] = uint8_t(c1 >> 8);
  for (int i = 0; i < 4; ++i) blk[12 + i] = uint8_t(bits >> (8 * i));
  for (int i = 0; i < 16; ++i) dst[i] = blk[i ^ 1];
}

inline void PutLevel(const std::vector<Pixel>& img, uint32_t w, uint8_t* dst, uint32_t ox, uint32_t oy) {
  const uint32_t blocks = std::max(1u, w / 4);
  for (uint32_t by = 0; by < blocks; ++by) {
    for (uint32_t bx = 0; bx < blocks; ++bx) {
      Pixel px[16];
      for (uint32_t i = 0; i < 16; ++i) px[i] = img[size_t(std::min(w - 1, by * 4 + i / 4)) * w + std::min(w - 1, bx * 4 + i % 4)];
      EncodeBlock(px, dst + Tiled(bx + ox, by + oy, blocks, 4));
    }
  }
}

// The kBytes of a kSize x kSize picture as the GPU reads it. Touches no game memory.
inline std::vector<uint8_t> Encode(std::vector<Pixel> img) {
  std::vector<uint8_t> out(kBytes);
  PutLevel(img, kSize, out.data(), 0, 0);
  // 128, 64 and 32 wide in tiles of their own; 16 and below share one.
  uint8_t* level = out.data() + kSize * kSize;
  for (uint32_t l = 1, w = kSize / 2; w >= 1; ++l, w /= 2) {
    std::vector<Pixel> half(size_t(w) * w);
    for (uint32_t y = 0; y < w; ++y) {
      for (uint32_t x = 0; x < w; ++x) {
        int sum[4] = {}, plain[3] = {};
        for (uint32_t k = 0; k < 4; ++k) {
          const Pixel& p = img[size_t(2 * y + k / 2) * w * 2 + 2 * x + k % 2];
          sum[0] += p.r * p.a, sum[1] += p.g * p.a, sum[2] += p.b * p.a, sum[3] += p.a;
          plain[0] += p.r, plain[1] += p.g, plain[2] += p.b;
        }
        auto c = [&](int n) { return uint8_t(sum[3] ? sum[n] / sum[3] : plain[n] / 4); };
        half[size_t(y) * w + x] = {c(0), c(1), c(2), uint8_t((sum[3] + 2) / 4)};
      }
    }
    img.swap(half);
    if (l < 4) {
      PutLevel(img, w, level, 0, 0);
      level += kTile;
    } else {
      const uint32_t n = l - 4;
      PutLevel(img, w, level, n < 3 ? (16u >> n) / 4 : 0, n < 3 ? 0 : (16u >> (n - 2)) / 4);
    }
  }
  return out;
}

// A texture object like `like`, with the encoded picture. `hold`: the picture's
// edges are held instead of repeated. 0 = no memory. Kept for the whole run.
inline uint32_t Make(uint8_t* base, const std::vector<uint8_t>& bytes, uint32_t like, bool hold) {
  auto* memory = rex::system::kernel_state()->memory();
  const uint32_t data = memory->SystemHeapAlloc(kBytes, 0x1000, rex::memory::kSystemHeapPhysical);
  const uint32_t obj = data >= 0xE0000000u ? memory->SystemHeapAlloc(0x80) : 0;
  if (!obj || bytes.size() != kBytes) return 0;
  std::memcpy(base + data + E0HostOffset(), bytes.data(), kBytes);
  for (uint32_t i = 0; i < 64; i += 4) Store(base, obj + i, Load(base, like + i));
  uint32_t f0 = (Load(base, like + 28) & ~0x7FC00000u) | 0x80000000u | (kSize / 32) << 22;
  if (hold) f0 = (f0 & ~0xFC00u) | 2u << 10 | 2u << 13;
  Store(base, obj + 28, f0);
  Store(base, obj + 32, data | (Load(base, like + 32) & 0xFC0u) | 20u);  // DXT5
  Store(base, obj + 36, (kSize - 1) << 13 | (kSize - 1));
  Store(base, obj + 44, (Load(base, like + 44) & ~0x3FCu) | 8u << 6);  // eight smaller levels
  Store(base, obj + 48, (data + kSize * kSize) | 0xA00u);
  return obj;
}

}  // namespace ge::texture
