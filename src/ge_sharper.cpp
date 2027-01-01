// ge_sharper.cpp
//
// Remastered graphics: some of Rare's remastered levels still use the N64's own
// little pictures (graffiti, signs, stencils). They are shown as large as the rest
// of the level and look like stairs and smears beside it. The player's own picture
// is enlarged here to 256 x 256 with its outline rounded and its colours' edges
// kept hard, once, as it is first used, and set in its place. No picture comes with
// the port. Which pictures: kPictures, told apart by size and by a hash of their
// first 256 bytes. Classic graphics keep theirs.
//
// The work (some 50 ms a picture) is done on a thread of its own; until it is
// ready the game's picture is shown.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#ifndef GE_SHARPER_PREVIEW
#include "ge_texture_build.h"
#include "ge_texture_made.h"
#include <rex/cvar.h>
#include <rex/logging/api.h>
#endif

namespace ge::sharper {

// A picture in floats, `n` channels.
struct Plane {
  int w = 0, h = 0, n = 0;
  std::vector<float> v;
  Plane(int w, int h, int n) : w(w), h(h), n(n), v(size_t(w) * h * n) {}
  float* at(int x, int y) { return &v[(size_t(y) * w + x) * n]; }
  const float* at(int x, int y) const { return &v[(size_t(y) * w + x) * n]; }
};

inline int Edge(int i, int n, bool repeat) { return repeat ? ((i % n) + n) % n : std::clamp(i, 0, n - 1); }

// Resized with a bell of `sigma` source pixels, one direction at a time.
inline Plane Across(const Plane& in, int w, float sigma, bool repeat) {
  Plane out(w, in.h, in.n);
  const float ratio = float(in.w) / w;
  const int reach = int(3 * sigma + 1.5f);
  std::vector<float> weight(size_t(2 * reach + 1));
  for (int x = 0; x < w; ++x) {
    const float at = (x + 0.5f) * ratio - 0.5f;
    const int mid = int(std::floor(at + 0.5f));
    float sum = 0;
    for (int k = -reach; k <= reach; ++k) {
      const float d = (mid + k - at) / sigma;
      sum += weight[size_t(k + reach)] = std::exp(-0.5f * d * d);
    }
    for (int k = -reach; k <= reach; ++k) {
      const float part = weight[size_t(k + reach)] / sum;
      const int from = Edge(mid + k, in.w, repeat);
      for (int y = 0; y < in.h; ++y) {
        const float* p = in.at(from, y);
        float* q = out.at(x, y);
        for (int c = 0; c < in.n; ++c) q[c] += part * p[c];
      }
    }
  }
  return out;
}
inline Plane Turned(const Plane& in) {
  Plane out(in.h, in.w, in.n);
  for (int y = 0; y < in.h; ++y)
    for (int x = 0; x < in.w; ++x) std::memcpy(out.at(y, x), in.at(x, y), sizeof(float) * in.n);
  return out;
}
inline Plane Resized(const Plane& in, int w, int h, float sigma, bool repeat) {
  return Turned(Across(Turned(Across(in, w, sigma, repeat)), h, sigma, repeat));
}

inline float Bright(const float* p) { return p[0] * 0.35f + p[1] * 0.5f + p[2] * 0.15f; }

// Colours: each step a little blur, then a move away from every edge's middle.
inline void Harder(Plane* big, int passes, bool repeat) {
  const int w = big->w, h = big->h;
  for (int pass = 0; pass < passes; ++pass) {
    const Plane soft = pass < passes - 2 ? Resized(*big, w, h, 0.95f, repeat) : *big;
    for (int y = 0; y < h; ++y) {
      const int y0 = Edge(y - 1, h, repeat), y1 = Edge(y + 1, h, repeat);
      for (int x = 0; x < w; ++x) {
        const float* c = soft.at(x, y);
        const float* l = soft.at(Edge(x - 1, w, repeat), y);
        const float* r = soft.at(Edge(x + 1, w, repeat), y);
        const float* t = soft.at(x, y0);
        const float* b = soft.at(x, y1);
        const float bl = Bright(l), br = Bright(r), bt = Bright(t), bb = Bright(b);
        const float gx = br - bl, gy = bb - bt, len = std::sqrt(gx * gx + gy * gy) + 1e-6f;
        const float turn = std::tanh((bl + br + bt + bb - 4 * Bright(c)) / 0.012f);
        // On the dark side of an edge take from the darker neighbour, on the light side from the lighter.
        const float mx = std::fabs(gx * turn) / len, my = std::fabs(gy * turn) / len;
        const float* fx = (gx > 0) == (turn > 0) ? l : r;
        const float* fy = (gy > 0) == (turn > 0) ? t : b;
        float* q = big->at(x, y);
        for (int n = 0; n < 3; ++n) q[n] = std::clamp(c[n] + 0.45f * (mx * (fx[n] - c[n]) + my * (fy[n] - c[n])), 0.0f, 1.0f);
      }
    }
  }
}

// `rgba`: w x h pixels, alpha 0 or 255. Returns size x size of them.
inline std::vector<uint8_t> Sharper(const std::vector<uint8_t>& rgba, int w, int h, int size, bool repeat, float grain, bool plain) {
  Plane colour(w, h, 3), cover(w, h, 1);
  Plane part(w, h, 4);  // colour x cover, cover
  bool holes = false;
  for (int i = 0; i < w * h; ++i) {
    const float a = rgba[size_t(i) * 4 + 3] >= 128 ? 1.0f : 0.0f;
    holes = holes || a == 0;
    cover.v[size_t(i)] = part.v[size_t(i) * 4 + 3] = a;
    for (int c = 0; c < 3; ++c) part.v[size_t(i) * 4 + c] = a * (colour.v[size_t(i) * 3 + c] = rgba[size_t(i) * 4 + c] / 255.0f);
  }
  if (plain) {  // lettering in one paint: its edge pixels, darker than the rest, take the paint from further in
    std::vector<float> inner(size_t(w) * h);
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x)
        inner[size_t(y) * w + x] = std::min({*cover.at(x, y), *cover.at(Edge(x - 1, w, repeat), y), *cover.at(Edge(x + 1, w, repeat), y),
                                            *cover.at(x, Edge(y - 1, h, repeat)), *cover.at(x, Edge(y + 1, h, repeat))});
    for (int i = 0; i < w * h; ++i) {
      if (cover.v[size_t(i)] == 0 || inner[size_t(i)] > 0) continue;
      for (int c = 0; c < 4; ++c) part.v[size_t(i) * 4 + c] *= 0.03f;
      cover.v[size_t(i)] = -1;  // to be coloured below
    }
  }
  if (holes) {  // the empty part takes its neighbours' colours, so none of its own shows at the rounded edge
    const Plane close = Resized(part, w, h, 0.8f, repeat), wide = Resized(part, w, h, 4.0f, repeat);
    for (int i = 0; i < w * h; ++i) {
      if (cover.v[size_t(i)] > 0) continue;
      const float* p = &close.v[size_t(i) * 4];
      const float* q = &wide.v[size_t(i) * 4];
      const float share = std::min(1.0f, p[3] * (plain ? 5 : 20));
      for (int c = 0; c < 3; ++c)
        colour.v[size_t(i) * 3 + c] = share * p[c] / std::max(p[3], 1e-3f) + (1 - share) * q[c] / std::max(q[3], 1e-3f);
    }
  }
  for (float& f : cover.v) f = f != 0 ? 1.0f : 0.0f;
  const float up = float(size) / std::max(w, h);
  // A bell this narrow still softens the picture: give it that much more contrast first.
  const Plane blur = Resized(colour, w, h, 0.85f, repeat);
  for (size_t i = 0; i < colour.v.size(); ++i) colour.v[i] = std::clamp(colour.v[i] + 0.35f * (colour.v[i] - blur.v[i]), 0.0f, 1.0f);
  Plane big = Resized(colour, size / 2, size / 2, 0.66f, repeat);
  Harder(&big, 9, repeat);
  // Thin light lines have lost some of their light: measured against the game's picture and given back.
  Plane lost = Resized(big, w, h, 0.4f * size / 2 / std::max(w, h), repeat);
  for (size_t i = 0; i < lost.v.size(); ++i) lost.v[i] = colour.v[i] - lost.v[i];
  const Plane back = Resized(lost, size / 2, size / 2, 0.5f, repeat);
  for (size_t i = 0; i < big.v.size(); ++i) big.v[i] = std::clamp(big.v[i] + 0.7f * back.v[i], 0.0f, 1.0f);
  Harder(&big, 4, repeat);
  big = Resized(big, size, size, 0.6f, repeat);
  Harder(&big, 5, repeat);
  const Plane shape = holes ? Resized(cover, size, size, 1.12f, repeat) : Plane(size, size, 1);
  std::vector<uint8_t> out(size_t(size) * size * 4);
  uint32_t seed = 12345;
  std::vector<float> noise(size_t(size) * size);
  for (float& f : noise) seed = seed * 1664525u + 1013904223u, f = float(seed >> 16) / 65535.0f - 0.5f;
  for (int i = 0; i < size * size; ++i) {
    // Fine grain: each pixel's own, and its neighbour's.
    const float speck = 1 + grain * (noise[size_t(i)] + noise[size_t((i + 1) % (size * size))] + noise[size_t((i + size) % (size * size))]);
    for (int c = 0; c < 3; ++c) out[size_t(i) * 4 + c] = uint8_t(std::clamp(big.v[size_t(i) * 3 + c] * speck, 0.0f, 1.0f) * 255 + 0.5f);
    out[size_t(i) * 4 + 3] = holes ? uint8_t(std::clamp((shape.v[size_t(i)] - 0.44f) * up * 1.1f + 0.5f, 0.0f, 1.0f) * 255 + 0.5f) : 255;
  }
  return out;
}

}  // namespace ge::sharper

#ifndef GE_SHARPER_PREVIEW

REXCVAR_DEFINE_BOOL(ge_sharper_pictures, true, "Video",
                    "Remastered graphics: the N64 pictures left in some levels are shown sharper");

namespace {

using ge::texture::Load;

struct Picture {
  uint8_t stage;
  uint16_t width, height;
  uint32_t hash;
  float grain;  // 0 = none
  bool plain;   // lettering in one paint
};
constexpr Picture kPictures[] = {
    // Aztec: the shuttle bay's sign on the floor and on the walls, and its lettering.
    {0x1C, 76, 76, 0xAA625DFEu, 0.03f, false},
    {0x1C, 76, 76, 0x7FDC23DAu, 0.03f, false},
    {0x1C, 64, 64, 0x396A4276u, 0.03f, true},
    {0x1C, 128, 24, 0xDCA5478Fu, 0.03f, true},
    {0x1C, 125, 23, 0x5A5A8A1Cu, 0.03f, true},
    {0x1C, 125, 23, 0x2B9CE159u, 0.03f, true},
};

// The enlarged picture as the GPU reads it.
std::vector<uint8_t> Enlarged(const std::vector<uint8_t>& rgba, int w, int h, bool repeat, float grain, bool plain) {
  const std::vector<uint8_t> big = ge::sharper::Sharper(rgba, w, h, int(ge::texture::kSize), repeat, grain, plain);
  std::vector<ge::texture::Pixel> img(big.size() / 4);
  std::memcpy(img.data(), big.data(), big.size());
  return ge::texture::Encode(std::move(img));
}

// One picture's work and its result, shared with the thread.
struct Job {
  std::vector<uint8_t> rgba;
  int w = 0, h = 0;
  bool repeat = false;
  float grain = 0;
  bool plain = false;
  std::vector<uint8_t> bytes;
  std::atomic<bool> ready{false};
};
struct Entry {
  std::shared_ptr<Job> job;
  uint32_t texture = 0;  // ours, kept for the whole run
  bool failed = false;
};
Entry g_entries[sizeof(kPictures) / sizeof(kPictures[0])];

void Queue(std::shared_ptr<Job> job) {
  struct Work {
    std::mutex lock;
    std::deque<std::shared_ptr<Job>> jobs;
    bool running = false;
  };
  static Work* const work = new Work;  // outlives the thread
  std::lock_guard<std::mutex> guard(work->lock);
  work->jobs.push_back(std::move(job));
  if (work->running) return;
  work->running = true;
  std::thread([] {
    for (;;) {
      std::shared_ptr<Job> next;
      {
        std::lock_guard<std::mutex> hold(work->lock);
        if (work->jobs.empty()) {
          work->running = false;
          return;
        }
        next = work->jobs.front();
        work->jobs.pop_front();
      }
      next->bytes = Enlarged(next->rgba, next->w, next->h, next->repeat, next->grain, next->plain);
      next->rgba.clear();
      next->ready.store(true, std::memory_order_release);
    }
  }).detach();
}

// The pixels of a tiled DXT1 or DXT5 picture. (ox, oy): where its blocks start.
std::vector<uint8_t> ReadPicture(const uint8_t* src, int w, int h, bool dxt5, uint32_t ox, uint32_t oy) {
  std::vector<uint8_t> out(size_t(w) * h * 4);
  const uint32_t bw = uint32_t(w + 3) / 4, bh = uint32_t(h + 3) / 4, bytes = dxt5 ? 16 : 8;
  for (uint32_t by = 0; by < bh; ++by) {
    for (uint32_t bx = 0; bx < bw; ++bx) {
      const uint8_t* s = src + ge::texture::Tiled(bx + ox, by + oy, bw, dxt5 ? 4 : 3);
      uint8_t all[16];
      for (uint32_t i = 0; i < bytes; ++i) all[i] = s[i ^ 1];
      const uint8_t* b = all + bytes - 8;
      const uint16_t c[2] = {uint16_t(b[0] | b[1] << 8), uint16_t(b[2] | b[3] << 8)};
      const bool four = dxt5 || c[0] > c[1];
      int pal[4][4];
      for (int k = 0; k < 2; ++k)
        pal[k][0] = (c[k] >> 11) * 255 / 31, pal[k][1] = ((c[k] >> 5) & 63) * 255 / 63, pal[k][2] = (c[k] & 31) * 255 / 31;
      for (int n = 0; n < 3; ++n) {
        pal[2][n] = four ? (2 * pal[0][n] + pal[1][n]) / 3 : (pal[0][n] + pal[1][n]) / 2;
        pal[3][n] = four ? (pal[0][n] + 2 * pal[1][n]) / 3 : 0;
      }
      for (int k = 0; k < 4; ++k) pal[k][3] = k < 3 || four ? 255 : 0;
      uint64_t alpha = 0;
      for (int i = 0; dxt5 && i < 6; ++i) alpha |= uint64_t(all[2 + i]) << (8 * i);
      const int a0 = all[0], a1 = all[1];
      for (int i = 0; i < 16; ++i) {
        const int x = int(bx) * 4 + i % 4, y = int(by) * 4 + i / 4;
        if (x >= w || y >= h) continue;
        const int* p = pal[(b[4 + i / 4] >> (2 * (i % 4))) & 3];
        uint8_t* q = &out[(size_t(y) * w + x) * 4];
        for (int n = 0; n < 4; ++n) q[n] = uint8_t(p[n]);
        if (!dxt5) continue;
        const int k = int(alpha >> (3 * i)) & 7;
        q[3] = uint8_t(k == 0 ? a0 : k == 1 ? a1 : a0 > a1 ? ((8 - k) * a0 + (k - 1) * a1) / 7 : k == 6 ? 0 : k == 7 ? 255 : ((6 - k) * a0 + (k - 1) * a1) / 5);
      }
    }
  }
  return out;
}

uint32_t Hash256(const uint8_t* p) {
  uint32_t hash = 0x811C9DC5u;
  for (uint32_t k = 0; k < 256; ++k) hash = (hash ^ p[k]) * 0x01000193u;
  return hash;
}

}  // namespace

// (The game's objects for all of these pictures repeat.)
std::vector<uint8_t> ge::made::Sharper(const uint8_t* tiled, size_t bytes, uint32_t w, uint32_t h, bool dxt5, bool smaller_levels) {
  const size_t tile = size_t((w + 127) / 128) * ((h + 127) / 128) * 32 * 32 * (dxt5 ? 16 : 8);
  if (!REXCVAR_GET(ge_sharper_pictures) || w > 128 || h > 128 || bytes < tile) return {};
  for (const Picture& p : kPictures) {
    if (p.width != w || p.height != h || p.hash != Hash256(tiled)) continue;
    const bool inside = std::min(w, h) <= 16 && smaller_levels;
    return Enlarged(ReadPicture(tiled, int(w), int(h), dxt5, inside && w <= h ? 4 : 0, inside && w > h ? 4 : 0), int(w), int(h), true,
                    p.grain, p.plain);
  }
  return {};
}

namespace ge {

// The texture to set in place of `texture` (0 = leave it).
uint32_t SharperTexture(uint8_t* base, uint32_t texture) {
  // What each texture object was found to be: the entry + 1, or 0. Checked by
  // the picture's address and first bytes, as a new load can reuse an object.
  struct Seen { uint32_t address, first, entry; };
  static std::unordered_map<uint32_t, Seen> seen;
  static uint32_t stage_seen = 0;
  static bool listed = false;
  const uint32_t stage = Load(base, 0x82423E00u);
  if (stage != stage_seen) {
    stage_seen = stage;
    seen.clear();
    listed = false;
    for (const Picture& p : kPictures) listed = listed || p.stage == stage;
  }
  if (!listed || !texture || base[0x82F0DF11u] != 0 || !REXCVAR_GET(ge_sharper_pictures)) return 0;
  const uint32_t f1 = Load(base, texture + 32), f2 = Load(base, texture + 36), at = f1 & 0xFFFFF000u;
  const uint32_t w = (f2 & 0x1FFF) + 1, h = ((f2 >> 13) & 0x1FFF) + 1;
  const uint32_t format = f1 & 0x3F;
  if ((format != 18 && format != 20) || w > 128 || h > 128 || at < 0xE0000000u || at > 0xFFFE0000u) return 0;
  const uint32_t first = Load(base, at + E0HostOffset() + 4);
  Seen& s = seen[texture];
  if (s.address != at || s.first != first) {
    s = {at, first, 0};
    uint32_t hash = 0;
    for (uint32_t i = 0; i < sizeof(kPictures) / sizeof(kPictures[0]); ++i) {
      const Picture& p = kPictures[i];
      if (p.stage != stage || p.width != w || p.height != h) continue;
      if (!hash) hash = Hash256(base + at + E0HostOffset());
      if (hash == p.hash) s.entry = i + 1;
    }
  }
  if (!s.entry) return 0;
  Entry& e = g_entries[s.entry - 1];
  if (e.texture || e.failed) return e.texture;
  const Picture& p = kPictures[s.entry - 1];
  if (!e.job) {
    e.job = std::make_shared<Job>();
    e.job->w = int(w), e.job->h = int(h);
    e.job->grain = p.grain;
    e.job->plain = p.plain;
    e.job->repeat = ((Load(base, texture + 28) >> 10) & 7) == 0;
    // A picture 16 pixels high or wide sits inside its tile, beside its smaller levels.
    const bool inside = std::min(w, h) <= 16 && ((Load(base, texture + 44) >> 6) & 15) != 0;
    e.job->rgba = ReadPicture(base + at + E0HostOffset(), int(w), int(h), format == 20, inside && w <= h ? 4 : 0, inside && w > h ? 4 : 0);
    Queue(e.job);
  } else if (e.job->ready.load(std::memory_order_acquire)) {
    e.texture = texture::Make(base, e.job->bytes, texture, false);
    e.failed = !e.texture;
    e.job.reset();
    REXKRNL_INFO("GESHARPER {}x{} {:08X}: {:08X} in place of {:08X}", w, h, p.hash, e.texture, texture);
  }
  return e.texture;
}

}  // namespace ge

#endif  // GE_SHARPER_PREVIEW
