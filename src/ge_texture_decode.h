// ge_texture_decode.h
//
// The Xbox 360's pictures in memory (or in the game's files) as plain pixels, and the
// checksum that names each one (ge_texture_packs.h). One copy for the native renderer,
// which reads them from the game's memory, and for Dump All Textures, which reads them
// from the files: both must give the same names and the same pixels.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#endif
#include <xxhash.h>

namespace ge::texdecode {

// XGAddress2DTiledOffset: texel (block) offset of (x, y) in a tiled surface.
inline uint32_t tiled_offset(uint32_t x, uint32_t y, uint32_t pitch, uint32_t bpb) {
  const uint32_t aligned = (pitch + 31) & ~31u;
  const uint32_t log_bpp = (bpb >> 2) + ((bpb >> 1) >> (bpb >> 2));
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (log_bpp + 7);
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << log_bpp;
  const uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + log_bpp)) + ((y & 1) << 4);
  return (((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) +
          (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> log_bpp;
}

struct TexFormat {
  uint32_t bpb, block;  // bytes per block, block size in texels (1 or 4)
};
inline bool tex_format(uint32_t fmt, TexFormat& f) {
  switch (fmt) {
    case 2: f = {1, 1}; return true;                       // k_8
    case 3: case 4: case 10: case 15: f = {2, 1}; return true;  // 1555, 565, 8_8, 4444
    case 6: f = {4, 1}; return true;                       // 8888
    case 18: f = {8, 4}; return true;                      // DXT1
    case 19: case 20: f = {16, 4}; return true;            // DXT2/3, DXT4/5
    default: return false;
  }
}

inline uint32_t swap_by_endian(uint32_t w, uint32_t endian) {
  switch (endian & 3) {
    case 1: return ((w & 0x00FF00FFu) << 8) | ((w >> 8) & 0x00FF00FFu);
    case 2: return __builtin_bswap32(w);
    case 3: return (w << 16) | (w >> 16);
    default: return w;
  }
}

inline void rgb565(uint16_t c, uint8_t* o) {
  o[0] = uint8_t(((c >> 11) & 31) * 255 / 31);
  o[1] = uint8_t(((c >> 5) & 63) * 255 / 63);
  o[2] = uint8_t((c & 31) * 255 / 31);
}

// Decodes one block (already endian-swapped to little-endian) into RGBA texels
// laid out as x,y,z,w components (Xenos component order: x = lowest bits).
inline void decode_block(uint32_t fmt, const uint8_t* b, uint8_t out[16][4]) {
  switch (fmt) {
    case 2: out[0][0] = out[0][1] = out[0][2] = out[0][3] = b[0]; break;
    case 10: out[0][0] = b[0]; out[0][1] = b[1]; out[0][2] = 0; out[0][3] = 255; break;
    case 4: { uint16_t c = uint16_t(b[0] | b[1] << 8); out[0][2] = uint8_t((c & 31) * 255 / 31);
      out[0][1] = uint8_t(((c >> 5) & 63) * 255 / 63); out[0][0] = uint8_t(((c >> 11) & 31) * 255 / 31); out[0][3] = 255; break; }
    case 3: { uint16_t c = uint16_t(b[0] | b[1] << 8); out[0][0] = uint8_t((c & 31) * 255 / 31);
      out[0][1] = uint8_t(((c >> 5) & 31) * 255 / 31); out[0][2] = uint8_t(((c >> 10) & 31) * 255 / 31); out[0][3] = (c >> 15) ? 255 : 0; break; }
    case 15: { uint16_t c = uint16_t(b[0] | b[1] << 8);
      for (int k = 0; k < 4; ++k) out[0][k] = uint8_t(((c >> (4 * k)) & 15) * 17); break; }
    case 6: for (int k = 0; k < 4; ++k) out[0][k] = b[k]; break;
    case 18: case 19: case 20: {
      const uint8_t* cb = fmt == 18 ? b : b + 8;
      uint8_t pal[4][4];
      const uint16_t c0 = uint16_t(cb[0] | cb[1] << 8), c1 = uint16_t(cb[2] | cb[3] << 8);
      rgb565(c0, pal[0]); rgb565(c1, pal[1]);
      pal[0][3] = pal[1][3] = pal[2][3] = pal[3][3] = 255;
      if (fmt != 18 || c0 > c1) {
        for (int k = 0; k < 3; ++k) { pal[2][k] = uint8_t((2 * pal[0][k] + pal[1][k]) / 3); pal[3][k] = uint8_t((pal[0][k] + 2 * pal[1][k]) / 3); }
      } else {
        for (int k = 0; k < 3; ++k) { pal[2][k] = uint8_t((pal[0][k] + pal[1][k]) / 2); pal[3][k] = 0; }
        pal[3][3] = 0;
      }
      const uint32_t bits = uint32_t(cb[4]) | uint32_t(cb[5]) << 8 | uint32_t(cb[6]) << 16 | uint32_t(cb[7]) << 24;
      for (int t = 0; t < 16; ++t) std::memcpy(out[t], pal[(bits >> (2 * t)) & 3], 4);
      if (fmt == 19) {
        for (int t = 0; t < 16; ++t) out[t][3] = uint8_t(((b[t / 2] >> (4 * (t & 1))) & 15) * 17);
      } else if (fmt == 20) {
        uint8_t a[8] = {b[0], b[1]};
        if (a[0] > a[1]) for (int k = 2; k < 8; ++k) a[k] = uint8_t(((8 - k) * a[0] + (k - 1) * a[1]) / 7);
        else { for (int k = 2; k < 6; ++k) a[k] = uint8_t(((6 - k) * a[0] + (k - 1) * a[1]) / 5); a[6] = 0; a[7] = 255; }
        uint64_t ab = 0;
        for (int k = 0; k < 6; ++k) ab |= uint64_t(b[2 + k]) << (8 * k);
        for (int t = 0; t < 16; ++t) out[t][3] = a[(ab >> (3 * t)) & 7];
      }
      break;
    }
  }
}

// A whole 2D level as RGBA8 (with the swizzle). False when it does not fit in the `size`
// bytes at `data`. (Not inlined: the renderer calls it inside a guarded block.)
[[gnu::noinline]] inline bool decode_level(const uint8_t* data, size_t size, uint32_t fmt, uint32_t endian, bool tiled,
                                           uint32_t width, uint32_t height, uint32_t pitch, uint32_t swizzle, uint8_t* out,
                                           uint32_t row_bytes, uint32_t ox = 0, uint32_t oy = 0) {
  TexFormat tf;
  if (!tex_format(fmt, tf)) return false;
  const uint32_t bw = (width + tf.block - 1) / tf.block, bh = (height + tf.block - 1) / tf.block;
  const uint32_t pitch_blocks = std::max<uint32_t>(pitch / tf.block, bw);
  for (uint32_t by = 0; by < bh; ++by) {
    for (uint32_t bx = 0; bx < bw; ++bx) {
      const uint32_t idx = tiled ? tiled_offset(bx + ox, by + oy, pitch_blocks, tf.bpb)
                                 : (by + oy) * pitch_blocks + bx + ox;
      uint8_t raw[16];
      if (size_t(idx) * tf.bpb + tf.bpb > size) return false;
      std::memcpy(raw, data + size_t(idx) * tf.bpb, tf.bpb);
      for (uint32_t k = 0; k + 3 < tf.bpb + 3 && k < tf.bpb; k += 4) {
        uint32_t w = 0;
        std::memcpy(&w, raw + k, std::min<uint32_t>(4, tf.bpb - k));
        w = tf.bpb >= 4 ? swap_by_endian(w, endian) : (endian == 1 || endian == 2 ? ((w & 0xFF) << 8 | (w >> 8 & 0xFF)) : w);
        std::memcpy(raw + k, &w, std::min<uint32_t>(4, tf.bpb - k));
      }
      uint8_t texels[16][4];
      decode_block(fmt, raw, texels);
      const uint32_t n = tf.block;
      for (uint32_t ty = 0; ty < n; ++ty)
        for (uint32_t tx = 0; tx < n; ++tx) {
          const uint32_t x = bx * n + tx, y = by * n + ty;
          if (x >= width || y >= height) continue;
          const uint8_t* src = texels[ty * n + tx];
          uint8_t* dst = out + size_t(y) * row_bytes + size_t(x) * 4;
          for (int c = 0; c < 4; ++c) {
            const uint32_t sel = (swizzle >> (3 * c)) & 7;
            dst[c] = sel < 4 ? src[sel] : sel == 4 ? 0 : 255;
          }
        }
    }
  }
  return true;
}

// Packed mips (fetch dword 5 bit 11): a base level whose shorter side (rounded
// up to a power of two) is 16 texels or less lies inside the 32x32 mip-tail
// tile, 16 texels across (taller than wide or square) or down (wider), as in
// the SDK's TextureInfo::GetPackedTileOffset. Offsets are in blocks.
inline void packed_base_offset(const uint32_t* f, uint32_t width, uint32_t height, uint32_t block, uint32_t& ox, uint32_t& oy) {
  ox = oy = 0;
  if (!((f[5] >> 11) & 1)) return;
  const auto log2_ceil = [](uint32_t v) { uint32_t l = 0; while ((1u << l) < v) ++l; return l; };
  const uint32_t lw = log2_ceil(width), lh = log2_ceil(height);
  if (std::min(lw, lh) > 4) return;
  if (lw > lh) oy = 16 / block; else ox = 16 / block;
}

// One level of DXT blocks in rows of `row_pitch` bytes, each 16-bit word swapped (DXT data
// is 8in16): a little-endian BCn level. False when it does not fit, as above.
[[gnu::noinline]] inline bool untile_level(const uint8_t* data, size_t size, uint32_t endian, bool tiled, uint32_t bw,
                                           uint32_t bh, uint32_t pitch_blocks, uint32_t bpb, uint8_t* out, uint32_t row_pitch,
                                           uint32_t ox = 0, uint32_t oy = 0) {
  for (uint32_t by = 0; by < bh; ++by) {
    uint8_t* row = out + size_t(by) * row_pitch;
    for (uint32_t bx = 0; bx < bw; ++bx) {
      const uint32_t idx = tiled ? tiled_offset(bx + ox, by + oy, pitch_blocks, bpb) : (by + oy) * pitch_blocks + bx + ox;
      if (size_t(idx) * bpb + bpb > size) return false;
      const uint8_t* src = data + size_t(idx) * bpb;
      uint8_t* dst = row + size_t(bx) * bpb;
      if (endian == 1 || endian == 2)
        for (uint32_t k = 0; k < bpb; k += 2) { dst[k] = src[k + 1]; dst[k + 1] = src[k]; }
      else
        std::memcpy(dst, src, bpb);
    }
  }
  return true;
}

// The base level's bytes without the padding of its rows, and its size.
inline uint64_t texture_key(const uint8_t* data, uint32_t rows, size_t row_bytes, size_t row_pitch, uint32_t w, uint32_t h) {
  uint64_t key = uint64_t(w) << 32 | h;
  for (uint32_t y = 0; y < rows; ++y) key = XXH3_64bits_withSeed(data + y * row_pitch, row_bytes, key);
  return key ? key : 1;
}

}  // namespace ge::texdecode
