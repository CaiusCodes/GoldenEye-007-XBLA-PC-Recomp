// ge_new_art.cpp - see ge_new_art.h.

#include "ge_new_art.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#ifndef GE_NEW_ART_TEST
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sys/resource.h>
#include <unistd.h>
#endif
#include <rex/cvar.h>
REXCVAR_DEFINE_BOOL(ge_new_art, true, "GPU",
                    "Sharper pictures for the small N64 textures left in the remastered Depot, Cradle, Train and Aztec");
#endif

namespace ge::newart {
namespace {

// ---- the painter: a small picture made larger with clean edges ----
//
// Enlarged smoothly, then sharpened by a shock filter that works across the edges and
// smooths along them. Nothing is added: every pixel stays between the darkest and the
// lightest of the small picture's pixels around it.

struct Plane {
  int w = 0, h = 0;
  std::vector<float> v;
  Plane() = default;
  Plane(int w_, int h_) : w(w_), h(h_), v(size_t(w_) * h_) {}
  float& at(int x, int y) { return v[size_t(y) * w + x]; }
  float at(int x, int y) const { return v[size_t(y) * w + x]; }
};

int wrap(int i, int n, bool repeat) {
  if (repeat) return ((i % n) + n) % n;
  return std::clamp(i, 0, n - 1);
}

Plane enlarge(const Plane& a, int k, bool rx, bool ry) {
  const auto weights = [](float f, float w[4]) {
    w[0] = ((-.5f * f + 1) * f - .5f) * f;
    w[1] = (1.5f * f - 2.5f) * f * f + 1;
    w[2] = ((-1.5f * f + 2) * f + .5f) * f;
    w[3] = (.5f * f - .5f) * f * f;
  };
  Plane m(a.w * k, a.h), r(a.w * k, a.h * k);
  for (int x = 0; x < m.w; ++x) {
    const float t = (float(x) + .5f) / float(k) - .5f, i = std::floor(t);
    float w[4];
    weights(t - i, w);
    int s[4];
    for (int j = 0; j < 4; ++j) s[j] = wrap(int(i) + j - 1, a.w, rx);
    for (int y = 0; y < a.h; ++y) m.at(x, y) = w[0] * a.at(s[0], y) + w[1] * a.at(s[1], y) + w[2] * a.at(s[2], y) + w[3] * a.at(s[3], y);
  }
  for (int y = 0; y < r.h; ++y) {
    const float t = (float(y) + .5f) / float(k) - .5f, i = std::floor(t);
    float w[4];
    weights(t - i, w);
    int s[4];
    for (int j = 0; j < 4; ++j) s[j] = wrap(int(i) + j - 1, a.h, ry);
    for (int x = 0; x < r.w; ++x) r.at(x, y) = w[0] * m.at(x, s[0]) + w[1] * m.at(x, s[1]) + w[2] * m.at(x, s[2]) + w[3] * m.at(x, s[3]);
  }
  return r;
}

// Three box blurs, close to a Gaussian of this width.
void blur(Plane& p, float sigma, bool rx, bool ry) {
  const int r = std::max(1, int(std::sqrt(4 * sigma * sigma + 1) / 2));
  std::vector<float> line, out;
  const auto pass = [&](int n, bool repeat) {
    out.resize(n);
    for (int turn = 0; turn < 3; ++turn) {
      float sum = 0;
      for (int i = -r; i <= r; ++i) sum += line[wrap(i, n, repeat)];
      const float f = 1.f / float(2 * r + 1);
      for (int i = 0; i < n; ++i) {
        out[i] = sum * f;
        sum += line[wrap(i + r + 1, n, repeat)] - line[wrap(i - r, n, repeat)];
      }
      line.swap(out);
    }
  };
  line.resize(p.w);
  for (int y = 0; y < p.h; ++y) {
    std::memcpy(line.data(), &p.v[size_t(y) * p.w], size_t(p.w) * 4);
    pass(p.w, rx);
    std::memcpy(&p.v[size_t(y) * p.w], line.data(), size_t(p.w) * 4);
  }
  // Columns: turned over, so that the memory is read in order.
  Plane t(p.h, p.w);
  for (int y = 0; y < p.h; ++y)
    for (int x = 0; x < p.w; ++x) t.at(y, x) = p.at(x, y);
  line.resize(t.w);
  for (int y = 0; y < t.h; ++y) {
    std::memcpy(line.data(), &t.v[size_t(y) * t.w], size_t(t.w) * 4);
    pass(t.w, ry);
    std::memcpy(&t.v[size_t(y) * t.w], line.data(), size_t(t.w) * 4);
  }
  for (int y = 0; y < p.h; ++y)
    for (int x = 0; x < p.w; ++x) p.at(x, y) = t.at(y, x);
}

// Where a texture is cut out its colour is black: the colour beside it runs on there, so
// that the cut-out's new edge has no dark rim.
void fill_cut_out(Source& s) {
  std::vector<uint8_t> known(size_t(s.w) * s.h);
  for (size_t i = 0; i < known.size(); ++i) known[i] = s.rgba[i * 4 + 3] >= 128;
  for (int turn = 0; turn < 3; ++turn) {
    auto next = known;
    for (int y = 0; y < int(s.h); ++y)
      for (int x = 0; x < int(s.w); ++x) {
        const size_t i = size_t(y) * s.w + x;
        if (known[i]) continue;
        int n = 0, c[3] = {};
        for (int d = 0; d < 9; ++d) {
          const int u = x + d % 3 - 1, v = y + d / 3 - 1;
          if (u < 0 || v < 0 || u >= int(s.w) || v >= int(s.h) || !known[size_t(v) * s.w + u]) continue;
          ++n;
          for (int q = 0; q < 3; ++q) c[q] += s.rgba[(size_t(v) * s.w + u) * 4 + q];
        }
        if (!n) continue;
        for (int q = 0; q < 3; ++q) s.rgba[i * 4 + q] = uint8_t(c[q] / n);
        next[i] = 1;
      }
    known.swap(next);
  }
}

constexpr float kSoft = .2f, kSigma = .32f, kBack = .5f;
constexpr float kGrain = 14, kFaint = 9;

// `soft`: how much is smoothed away first, in the small picture's pixels.
Source paint(Source s, int k, bool rx, bool ry, float soft = kSoft) {
  bool cut = false;
  for (size_t i = 3; i < s.rgba.size(); i += 4) cut |= s.rgba[i] < 128;
  if (cut) fill_cut_out(s);
  const int channels = cut ? 4 : 3, W = int(s.w) * k, H = int(s.h) * k;
  Plane b[4], lo[4], hi[4], small[4];
  for (int c = 0; c < channels; ++c) {
    Plane a(int(s.w), int(s.h)), l(a.w, a.h), u(a.w, a.h);
    for (size_t i = 0; i < a.v.size(); ++i) a.v[i] = s.rgba[i * 4 + c];
    for (int y = 0; y < a.h; ++y)
      for (int x = 0; x < a.w; ++x) {
        float mn = 255, mx = 0;
        for (int d = 0; d < 9; ++d) {
          const float v = a.at(wrap(x + d % 3 - 1, a.w, rx), wrap(y + d / 3 - 1, a.h, ry));
          mn = std::min(mn, v);
          mx = std::max(mx, v);
        }
        l.at(x, y) = mn;
        u.at(x, y) = mx;
      }
    b[c] = enlarge(a, k, rx, ry);
    lo[c] = enlarge(l, k, rx, ry);
    hi[c] = enlarge(u, k, rx, ry);
    blur(b[c], soft * float(k), rx, ry);
    small[c] = std::move(a);
  }
  const float weight[4] = {.3f, .59f, .11f, .8f}, sigma = kSigma * float(k);
  Plane g[4], jxx(W, H), jyy(W, H), jxy(W, H);
  std::vector<int> xl(W), xr(W);
  for (int x = 0; x < W; ++x) xl[x] = wrap(x - 1, W, rx), xr[x] = wrap(x + 1, W, rx);
  for (int turn = 0; turn < 6 * k; ++turn) {
    for (int c = 0; c < channels; ++c) {
      g[c] = b[c];
      blur(g[c], sigma, rx, ry);
    }
    for (int y = 0; y < H; ++y) {
      const int yu = wrap(y - 1, H, ry), yd = wrap(y + 1, H, ry);
      for (int x = 0; x < W; ++x) {
        float xx = 0, yy = 0, xy = 0;
        for (int c = 0; c < channels; ++c) {
          const float gx = (g[c].at(xr[x], y) - g[c].at(xl[x], y)) * .5f, gy = (g[c].at(x, yd) - g[c].at(x, yu)) * .5f;
          xx += gx * gx;
          yy += gy * gy;
          xy += gx * gy;
        }
        jxx.at(x, y) = xx;
        jyy.at(x, y) = yy;
        jxy.at(x, y) = xy;
      }
    }
    blur(jxx, sigma, rx, ry);
    blur(jyy, sigma, rx, ry);
    blur(jxy, sigma, rx, ry);
    Plane next[4];
    for (int c = 0; c < channels; ++c) next[c] = Plane(W, H);
    for (int y = 0; y < H; ++y) {
      const int yu = wrap(y - 1, H, ry), yd = wrap(y + 1, H, ry);
      for (int x = 0; x < W; ++x) {
        // Across the edge: the main direction of the change, without an arctangent.
        const float d = jxx.at(x, y) - jyy.at(x, y), e = 2 * jxy.at(x, y), r = std::sqrt(d * d + e * e);
        float cc = .5f, ss = .5f, cs = 0;
        if (r > 1e-6f) {
          cc = .5f + .5f * d / r;
          ss = 1 - cc;
          cs = .5f * e / r;
        }
        float bend = 0;
        for (int c = 0; c < channels; ++c) {
          const Plane& q = g[c];
          const float m = 2 * q.at(x, y), gxx = q.at(xr[x], y) + q.at(xl[x], y) - m, gyy = q.at(x, yd) + q.at(x, yu) - m;
          const float gxy = (q.at(xr[x], yd) + q.at(xl[x], yu) - q.at(xl[x], yd) - q.at(xr[x], yu)) * .25f;
          bend += weight[c] * (cc * gxx + 2 * cs * gxy + ss * gyy);
        }
        // (Faint grain is left to blur away: sharpened, it would turn into worms.)
        const float edge = (jxx.at(x, y) + jyy.at(x, y)) * float(k * k);
        const float side = -std::clamp(bend * 1.4f, -1.f, 1.f) * edge / (edge + kGrain * kGrain);
        for (int c = 0; c < channels; ++c) {
          const Plane& q = b[c];
          const float m = q.at(x, y), l = q.at(xl[x], y), rr = q.at(xr[x], y), u = q.at(x, yu), dn = q.at(x, yd);
          const float bxx = l + rr - 2 * m, byy = u + dn - 2 * m;
          const float bxy = (q.at(xr[x], yd) + q.at(xl[x], yu) - q.at(xl[x], yd) - q.at(xr[x], yu)) * .25f;
          float a1, a2;
          if (side > 0) {
            a1 = std::max({l - m, rr - m, 0.f});
            a2 = std::max({u - m, dn - m, 0.f});
          } else {
            a1 = std::max({m - l, m - rr, 0.f});
            a2 = std::max({m - u, m - dn, 0.f});
          }
          const float v = m + .3f * side * std::sqrt(a1 * a1 + a2 * a2) + .2f * (ss * bxx - 2 * cs * bxy + cc * byy);
          next[c].at(x, y) = std::clamp(v, lo[c].at(x, y), std::max(lo[c].at(x, y), hi[c].at(x, y)));
        }
      }
    }
    for (int c = 0; c < channels; ++c) b[c] = std::move(next[c]);
    // Every so often what the small picture's pixels are, on the average, is put back: small
    // things (an eye, a letter's bar) would melt away otherwise.
    if (turn % 4 != 3 || turn > 6 * k - 6) continue;
    for (int c = 0; c < channels; ++c) {
      Plane gone = small[c];
      for (int y = 0; y < gone.h; ++y)
        for (int x = 0; x < gone.w; ++x) {
          float sum = 0;
          for (int v = 0; v < k; ++v)
            for (int u = 0; u < k; ++u) sum += b[c].at(x * k + u, y * k + v);
          gone.at(x, y) -= sum / float(k * k);
        }
      for (float& v : gone.v) v = v > kFaint ? v - kFaint : v < -kFaint ? v + kFaint : 0.f;
      const Plane back = enlarge(gone, k, rx, ry);
      for (size_t i = 0; i < b[c].v.size(); ++i) b[c].v[i] += kBack * back.v[i];
    }
  }
  Source o;
  o.w = W;
  o.h = H;
  o.rgba.assign(size_t(W) * H * 4, 255);
  for (int c = 0; c < channels; ++c)
    for (size_t i = 0; i < b[c].v.size(); ++i) o.rgba[i * 4 + c] = uint8_t(std::clamp(b[c].v[i] + .5f, 0.f, 255.f));
  // A firm cut-out edge, without the specks beside it.
  if (cut)
    for (size_t i = 3; i < o.rgba.size(); i += 4) o.rgba[i] = uint8_t(std::clamp(int(o.rgba[i]) * 2 - 128, 0, 255));
  return o;
}

#include "ge_new_art_draw.inc"

// ---- the table ----

enum Kind { kPaint, kSign, kLabel, kPlate, kLocker, kPage, kStar, kBraced, kTrim, kPost, kRough, kStripes, kCutOut, kFlat };
struct Recipe {
  uint64_t key;
  Kind kind;
  int group;  // kPaint: textures whose picture runs on from one to the next, left to right,
              // from 100 on top to bottom; 0 none. kSign, kLabel, kPlate, kLocker: which drawing
  int size;   // times the small one
  float amount = 0;  // kTrim, kPost: how strong the streaks are. kRough, kCutOut: the grain; kFlat: the rounding
};
constexpr Recipe kRecipes[] = {
#include "ge_new_art.inc"
};
constexpr int kCount = int(std::size(kRecipes));

std::mutex g_mutex;
Source g_sources[kCount];

}  // namespace

bool On() {
#ifdef GE_NEW_ART_TEST
  return true;
#else
  return REXCVAR_GET(ge_new_art);
#endif
}

int Find(uint64_t key) {
  for (int i = 0; i < kCount; ++i)
    if (kRecipes[i].key == key) return i;
  return -1;
}

bool Needs(int recipe) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_sources[recipe].rgba.empty();
}

void Give(int recipe, Source source) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_sources[recipe] = std::move(source);
}

bool Ready(int recipe) {
  const Recipe& r = kRecipes[recipe];
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_sources[recipe].rgba.empty()) return false;
  if (r.kind == kPaint && r.group)
    for (int i = 0; i < kCount; ++i)
      if (kRecipes[i].kind == kPaint && kRecipes[i].group == r.group && g_sources[i].rgba.empty()) return false;
  return true;
}

bool MakePixels(int recipe, Source& out) {
  if (!Ready(recipe)) return false;
  const Recipe& r = kRecipes[recipe];
  Source s;
  uint32_t left = 0, top = 0, width, height;
  int parts = 1;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const Source& own = g_sources[recipe];
    width = own.w;
    height = own.h;
    if (r.kind != kPaint || !r.group) {
      s = own;
    } else {
      const bool down = r.group >= 100;
      std::vector<int> all;
      for (int i = 0; i < kCount; ++i)
        if (kRecipes[i].kind == kPaint && kRecipes[i].group == r.group) {
          const Source& p = g_sources[i];
          if (down ? p.w != own.w : p.h != own.h) return false;
          if (i == recipe) (down ? top : left) = down ? s.h : s.w;
          (down ? s.h : s.w) += down ? p.h : p.w;
          all.push_back(i);
        }
      (down ? s.w : s.h) = down ? own.w : own.h;
      s.rgba.resize(size_t(s.w) * s.h * 4);
      parts = int(all.size());
      uint32_t x = 0, y = 0;
      for (const int i : all) {
        const Source& p = g_sources[i];
        for (uint32_t v = 0; v < p.h; ++v) std::memcpy(&s.rgba[(size_t(y + v) * s.w + x) * 4], &p.rgba[size_t(v) * p.w * 4], size_t(p.w) * 4);
        (down ? y : x) += down ? p.h : p.w;
      }
    }
  }
  switch (r.kind) {
    case kSign: out = sign(r.size, r.group); return true;
    case kLabel: out = label(r.size, r.group); return true;
    case kPlate: out = plate(std::move(s), r.size, r.group == 48); return true;
    case kLocker: out = locker(std::move(s), r.size, r.group == 16); return true;
    case kPage: out = page(r.size); return true;
    case kStar: out = star(r.size); return true;
    case kBraced: out = braced(s, r.size); return true;
    case kTrim: out = trim(s, r.size, false, r.amount); return true;
    case kPost: out = trim(s, r.size, true, r.amount); return true;
    case kRough: out = rough(s, r.size, true, true, r.amount); return true;
    case kStripes: out = stripes(s, r.size); return true;
    case kCutOut: out = cut_out(s, r.size, r.amount); return true;
    case kFlat: out = flat(s, r.size, r.amount); return true;
    case kPaint: break;
  }
  // A joined picture is made once and kept until its last texture has taken its part.
  static std::mutex joined_mutex;
  static std::map<int, std::pair<Source, int>> joined;
  std::unique_lock<std::mutex> joined_lock(joined_mutex, std::defer_lock);
  Source big;
  if (r.group) {
    joined_lock.lock();
    auto it = joined.find(r.group);
    if (it == joined.end()) it = joined.emplace(r.group, std::pair{paint(std::move(s), r.size, false, false), parts}).first;
    if (--it->second.second > 0) {
      big = it->second.first;
    } else {
      big = std::move(it->second.first);
      joined.erase(it);
    }
  } else {
    big = paint(std::move(s), r.size, false, false);
  }
  const uint32_t k = uint32_t(r.size);
  out.w = width * k;
  out.h = height * k;
  out.rgba.resize(size_t(out.w) * out.h * 4);
  for (uint32_t y = 0; y < out.h; ++y)
    std::memcpy(&out.rgba[size_t(y) * out.w * 4], &big.rgba[(size_t(y + top * k) * big.w + left * k) * 4], size_t(out.w) * 4);
  return true;
}

#ifndef GE_NEW_ART_TEST
bool Level(uint32_t stage) {
  return stage == 30 || stage == 41 || stage == 25 || stage == 28;  // Depot, Cradle, Train, Aztec
}

namespace {
struct Work {
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<int> queue;
  bool started = false, asked[kCount] = {}, done[kCount] = {};
  texpack::Picture made[kCount];
  void run() {
    // The game goes first.
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__linux__)
    setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 5);  // of this thread only
#endif
    for (;;) {
      int recipe;
      {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [this] { return !queue.empty(); });
        recipe = queue.front();
        queue.pop_front();
      }
      Source s;
      texpack::Picture p;
      if (!MakePixels(recipe, s)) continue;
      texpack::Build(std::move(s.rgba), s.w, s.h, p);
      std::lock_guard<std::mutex> lock(mutex);
      made[recipe] = std::move(p);
      done[recipe] = true;
    }
  }
};
Work& work() {
  static Work* w = new Work;  // its thread outlives everything
  return *w;
}
}  // namespace

bool Take(int recipe, texpack::Picture& out) {
  if (!Ready(recipe)) return false;
  Work& w = work();
  std::lock_guard<std::mutex> lock(w.mutex);
  if (w.done[recipe]) {
    out = std::move(w.made[recipe]);
    w.done[recipe] = w.asked[recipe] = false;
    return true;
  }
  if (!w.asked[recipe]) {
    w.asked[recipe] = true;
    w.queue.push_back(recipe);
    if (!w.started) {
      w.started = true;
      for (int i = 0; i < 2; ++i) std::thread([&w] { w.run(); }).detach();
    }
    w.cv.notify_one();
  }
  return false;
}
#endif

}  // namespace ge::newart
