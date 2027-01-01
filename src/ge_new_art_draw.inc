// ge_new_art_draw.inc - the drawn pictures of ge_new_art.cpp: signs, plates, trims.
// Positions are in the small picture's pixels, so a drawing lines up with it.

struct Colour {
  float r, g, b;
};

uint32_t scramble(uint32_t x, uint32_t y, uint32_t seed) {
  uint32_t h = x * 374761393u + y * 668265263u + seed * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
// Smooth noise, -1..1, that repeats every nx, ny cells.
float noise(float x, float y, int nx, int ny, uint32_t seed) {
  const float fx = std::floor(x), fy = std::floor(y);
  float u = x - fx, v = y - fy;
  u = u * u * (3 - 2 * u);
  v = v * v * (3 - 2 * v);
  const auto at = [&](int i, int j) { return float(scramble(wrap(int(fx) + i, nx, true), wrap(int(fy) + j, ny, true), seed) & 0xFFFF) / 32767.5f - 1; };
  return (at(0, 0) * (1 - u) + at(1, 0) * u) * (1 - v) + (at(0, 1) * (1 - u) + at(1, 1) * u) * v;
}

struct Canvas {
  int w, h, k;  // the small picture's size, and how many times larger this is
  std::vector<Colour> px;
  Canvas(int w_, int h_, int k_) : w(w_), h(h_), k(k_), px(size_t(w_) * k_ * h_ * k_) {}
  int W() const { return w * k; }
  int H() const { return h * k; }
  // Every pixel: f(x, y, colour&).
  template <class F>
  void each(F f) {
    for (int y = 0; y < H(); ++y)
      for (int x = 0; x < W(); ++x) f((float(x) + .5f) / float(k), (float(y) + .5f) / float(k), px[size_t(y) * W() + x]);
  }
  // A shape by its distance (negative inside), with a clean edge; `soft` widens it.
  template <class F>
  void fill(F distance, Colour c, float opacity = 1, float soft = 0) {
    const float edge = std::max(1.f / float(k), soft);
    each([&](float x, float y, Colour& p) {
      const float a = std::clamp(.5f - distance(x, y) / edge, 0.f, 1.f) * opacity;
      p.r += (c.r - p.r) * a;
      p.g += (c.g - p.g) * a;
      p.b += (c.b - p.b) * a;
    });
  }
  void rect(float x0, float y0, float x1, float y1, Colour c, float opacity = 1, float soft = 0) {
    fill([=](float x, float y) { return std::max({x0 - x, x - x1, y0 - y, y - y1}); }, c, opacity, soft);
  }
  void diamond(float cx, float cy, float r, Colour c, float opacity = 1) {
    fill([=](float x, float y) { return (std::fabs(x - cx) + std::fabs(y - cy) - r) * .7071f; }, c, opacity);
  }
  void disc(float cx, float cy, float r, Colour c, float opacity = 1, float soft = 0) {
    fill([=](float x, float y) { return std::hypot(x - cx, y - cy) - r; }, c, opacity, soft);
  }
  void ring(float cx, float cy, float r, float t, Colour c, float opacity = 1, float soft = 0) {
    fill([=](float x, float y) { return std::fabs(std::hypot(x - cx, y - cy) - r) - t / 2; }, c, opacity, soft);
  }
  void triangle(float ax, float ay, float bx, float by, float cx, float cy, Colour c, float opacity = 1) {
    const auto side = [](float x, float y, float x0, float y0, float x1, float y1) {
      return ((x - x0) * (y1 - y0) - (y - y0) * (x1 - x0)) / std::hypot(x1 - x0, y1 - y0);
    };
    fill([=](float x, float y) {
      const float a = side(x, y, ax, ay, bx, by), b = side(x, y, bx, by, cx, cy), d = side(x, y, cx, cy, ax, ay);
      return std::min(std::max({a, b, d}), std::max({-a, -b, -d}));
    }, c, opacity);
  }
  // Speckles and stains: the colours vary by `amount` (of 255), larger ones and fine ones.
  void grain(float amount, float cell, uint32_t seed, float fine = .5f) {
    const int nx = std::max(1, int(float(w) / cell + .5f)), ny = std::max(1, int(float(h) / cell + .5f));
    each([&](float x, float y, Colour& p) {
      float n = 0, a = 1;
      for (int o = 0; o < 5; ++o) {
        n += a * noise(x * float(nx << o) / float(w), y * float(ny << o) / float(h), nx << o, ny << o, seed + o);
        a *= fine + .15f;
      }
      n *= amount;
      p.r += n;
      p.g += n;
      p.b += n;
    });
  }
  Source finish() const {
    Source s;
    s.w = uint32_t(W());
    s.h = uint32_t(H());
    s.rgba.resize(px.size() * 4);
    for (size_t i = 0; i < px.size(); ++i) {
      const float c[3] = {px[i].r, px[i].g, px[i].b};
      for (int q = 0; q < 3; ++q) s.rgba[i * 4 + q] = uint8_t(std::clamp(c[q] + .5f, 0.f, 255.f));
      s.rgba[i * 4 + 3] = 255;
    }
    return s;
  }
};

// ---- lettering: our own capitals, as strokes in a box of 1 by 1 (M, L, and Q for a curve) ----
struct Glyph {
  char32_t c;
  float width;
  const char* path;
};
constexpr Glyph kGlyphs[] = {
    {U'А', 1, "M0 1L.5 0L1 1M.17 .68L.83 .68"},
    {U'Б', 1, "M.92 0L0 0L0 1L.6 1Q1 1 1 .72Q1 .44 .6 .44L0 .44"},
    {U'В', 1, "M0 0L.55 0Q.92 0 .92 .24Q.92 .47 .55 .47L0 .47M.55 .47Q1 .47 1 .74Q1 1 .6 1L0 1L0 0"},
    {U'Г', .85f, "M1 0L0 0L0 1"},
    {U'Д', 1.1f, "M.16 .84Q.28 .6 .28 0L.86 0L.86 .84M0 1.04L0 .84L1 .84L1 1.04"},
    {U'Е', .9f, "M1 0L0 0L0 1L1 1M0 .48L.85 .48"},
    {U'И', 1, "M0 0L0 1L1 0L1 1"},
    {U'К', 1, "M0 0L0 1M1 0L.08 .52M.3 .4L1 1"},
    {U'Л', 1, "M0 1Q.28 1 .28 .5L.28 0L1 0L1 1"},
    {U'М', 1.15f, "M0 1L0 0L.5 .62L1 0L1 1"},
    {U'Н', 1, "M0 0L0 1M1 0L1 1M0 .5L1 .5"},
    {U'О', 1, "M.5 0Q1 0 1 .3L1 .7Q1 1 .5 1Q0 1 0 .7L0 .3Q0 0 .5 0"},
    {U'П', 1, "M0 1L0 0L1 0L1 1"},
    {U'Р', 1, "M0 1L0 0L.6 0Q1 0 1 .29Q1 .58 .6 .58L0 .58"},
    {U'С', 1, "M1 .28Q1 0 .5 0Q0 0 0 .3L0 .7Q0 1 .5 1Q1 1 1 .72"},
    {U'Т', 1, "M0 0L1 0M.5 0L.5 1"},
    {U'Х', 1, "M0 0L1 1M1 0L0 1"},
    {U'Щ', 1.2f, "M0 0L0 .86L.86 .86L.86 0M.43 0L.43 .86M.86 .86L1 .86L1 1.06"},
    {U'Ь', .95f, "M0 0L0 1L.6 1Q1 1 1 .72Q1 .44 .6 .44L0 .44"},
    {U'№', 1.6f, "M0 1L0 0L.52 1L.52 0M.88 .3Q1 .3 1 .45Q1 .62 .88 .62Q.75 .62 .75 .45Q.75 .3 .88 .3M.75 .85L1 .85"},
    {U'0', 1, "M.5 0Q1 0 1 .3L1 .7Q1 1 .5 1Q0 1 0 .7L0 .3Q0 0 .5 0"},
    {U'1', .7f, "M.1 .2L.6 0L.6 1"},
    {U'2', 1, "M0 .28Q0 0 .5 0Q1 0 1 .28Q1 .48 .6 .68Q0 .92 0 1L1 1"},
    {U'3', 1, "M0 .24Q0 0 .5 0Q.95 0 .95 .24Q.95 .47 .45 .47M.45 .47Q1 .47 1 .74Q1 1 .5 1Q0 1 0 .74"},
    {U'4', 1, "M.74 1L.74 0L0 .7L1 .7"},
    {U'5', 1, "M.95 0L.05 0L.05 .42Q.2 .36 .5 .36Q1 .36 1 .68Q1 1 .5 1Q0 1 0 .76"},
    {U'6', 1, "M1 .24Q1 0 .5 0Q0 0 0 .4L0 .7Q0 1 .5 1Q1 1 1 .7Q1 .42 .5 .42Q0 .42 0 .7"},
    {U'7', 1, "M0 0L1 0L.35 1"},
    {U'8', 1, "M.5 0Q.93 0 .93 .24Q.93 .47 .5 .47Q.07 .47 .07 .24Q.07 0 .5 0M.5 .47Q1 .47 1 .74Q1 1 .5 1Q0 1 0 .74Q0 .47 .5 .47"},
    {U'9', 1, "M0 .76Q0 1 .5 1Q1 1 1 .6L1 .3Q1 0 .5 0Q0 0 0 .3Q0 .58 .5 .58Q1 .58 1 .3"},
    {U'-', .7f, "M0 .5L1 .5"},
    {U'!', .25f, "M.5 0L.5 .68M.5 .96L.5 1"},
    {U' ', .5f, ""},
};

// A line of text in a box, letters spread evenly; `t` = how thick the strokes are.
void text(Canvas& c, const std::u32string& s, float x0, float y0, float x1, float y1, float t, Colour col, float opacity = 1) {
  float units = 0;
  const float gap = .32f;
  const auto find = [](char32_t ch) -> const Glyph& {
    for (const Glyph& g : kGlyphs)
      if (g.c == ch) return g;
    return kGlyphs[std::size(kGlyphs) - 1];
  };
  for (const char32_t ch : s) units += find(ch).width + gap;
  units -= gap;
  const float unit = (x1 - x0) / units;
  struct Line {
    float ax, ay, bx, by;
  };
  std::vector<uint8_t> covered(c.px.size());
  float at = x0;
  for (const char32_t ch : s) {
    const Glyph& g = find(ch);
    const float bx = at + t / 2, bw = std::max(0.f, g.width * unit - t), by = y0 + t / 2, bh = y1 - y0 - t;
    std::vector<Line> lines;
    float px = 0, py = 0;
    const char* p = g.path;
    const auto number = [&] {
      while (*p == ' ') ++p;
      float v = 0, f = 0;
      for (; (*p >= '0' && *p <= '9') || *p == '.'; ++p) {
        if (*p == '.') { f = .1f; continue; }
        if (f > 0) { v += float(*p - '0') * f; f *= .1f; } else { v = v * 10 + float(*p - '0'); }
      }
      return v;
    };
    while (*p) {
      const char op = *p++;
      const float x = bx + number() * bw, y = by + number() * bh;
      if (op == 'L') lines.push_back({px, py, x, y});
      if (op == 'Q') {
        const float ex = bx + number() * bw, ey = by + number() * bh;
        float qx = px, qy = py;
        for (int i = 1; i <= 10; ++i) {
          const float u = float(i) / 10, nx = (1 - u) * (1 - u) * px + 2 * u * (1 - u) * x + u * u * ex, ny = (1 - u) * (1 - u) * py + 2 * u * (1 - u) * y + u * u * ey;
          lines.push_back({qx, qy, nx, ny});
          qx = nx;
          qy = ny;
        }
        px = ex;
        py = ey;
        continue;
      }
      px = x;
      py = y;
    }
    const float left = at, right = at + g.width * unit, k = float(c.k);
    for (int y = std::max(0, int((y0 - 1) * k)); y < std::min(c.H(), int((y1 + t + 1) * k)); ++y)
      for (int x = std::max(0, int((left - 1) * k)); x < std::min(c.W(), int((right + 1) * k)); ++x) {
        const float fx = (float(x) + .5f) / k, fy = (float(y) + .5f) / k;
        float d = 1e9f;
        for (const Line& l : lines) {
          const float vx = l.bx - l.ax, vy = l.by - l.ay, n = vx * vx + vy * vy;
          const float u = n > 0 ? std::clamp(((fx - l.ax) * vx + (fy - l.ay) * vy) / n, 0.f, 1.f) : 0;
          d = std::min(d, std::hypot(fx - l.ax - u * vx, fy - l.ay - u * vy));
        }
        d = std::max({d - t / 2, left - fx, fx - right, y0 - fy});
        const float a = std::clamp(.5f - d * k, 0.f, 1.f);
        uint8_t& was = covered[size_t(y) * c.W() + x];
        was = std::max(was, uint8_t(a * 255));
      }
    at = right + gap * unit;
  }
  for (size_t i = 0; i < covered.size(); ++i) {
    const float a = float(covered[i]) / 255 * opacity;
    Colour& p = c.px[i];
    p.r += (col.r - p.r) * a;
    p.g += (col.g - p.g) * a;
    p.b += (col.b - p.b) * a;
  }
}

// Worn paint: `under` shows through in patches, more towards the edges.
void wear(Canvas& c, Colour under, float amount, uint32_t seed) {
  c.each([&](float x, float y, Colour& p) {
    float n = 0, a = .6f;
    for (int o = 0; o < 5; ++o) {
      n += a * noise(x * float(2 << o) / 8, y * float(2 << o) / 8, 64 << o, 64 << o, seed + o);
      a *= .62f;
    }
    const float rim = std::min({x, y, float(c.w) - x, float(c.h) - y});
    const float t = std::clamp((n - .62f + amount + std::max(0.f, .22f - rim * .11f)) * 6, 0.f, 1.f) * .75f;
    p.r += (under.r - p.r) * t;
    p.g += (under.g - p.g) * t;
    p.b += (under.b - p.b) * t;
  });
}

// A domed rivet with its shadow.
void rivet(Canvas& c, float cx, float cy, float r, float bright = 1) {
  c.disc(cx + .25f, cy + .5f, r * 1.12f, {38, 38, 38}, .6f, r * .7f);
  const float k = float(c.k);
  c.each([&](float x, float y, Colour& p) {
    const float u = (x - cx) / r, v = (y - cy) / r, d = std::sqrt(u * u + v * v);
    const float a = std::clamp(.5f - (d - 1) * r * k, 0.f, 1.f);
    if (a <= 0) return;
    const float z = std::sqrt(std::max(0.f, 1 - d * d)), light = std::max(0.f, -.25f * u - .75f * v + .62f * z);
    const float g = bright * (26 + 125 * light + 95 * std::pow(std::max(0.f, light), 14.f));
    p.r += (g - p.r) * a;
    p.g += (g - p.g) * a;
    p.b += (g - p.b) * a;
  });
}

// The small picture enlarged smoothly: what the drawings of a material start from.
Canvas smooth(const Source& s, int k, float sigma, bool rx, bool ry) {
  Canvas c(int(s.w), int(s.h), k);
  for (int q = 0; q < 3; ++q) {
    Plane a(int(s.w), int(s.h));
    for (size_t i = 0; i < a.v.size(); ++i) a.v[i] = s.rgba[i * 4 + q];
    if (sigma > 0) blur(a, sigma, rx, ry);
    const Plane b = enlarge(a, k, rx, ry);
    for (size_t i = 0; i < b.v.size(); ++i) (q == 0 ? c.px[i].r : q == 1 ? c.px[i].g : c.px[i].b) = b.v[i];
  }
  return c;
}

// A steel plate with four rivets, and (48) a slotted plug in the middle.
Source plate(Source s, int k, bool plug) {
  // Without the old rivets and plug: the steel's own colour there.
  float mean[3] = {};
  int n = 0;
  const auto old = [&](int x, int y) {
    const bool corner = (x < 7 || x > 25) && (y < 8 || y > 25);
    return corner || (plug && std::hypot(float(x) - 15.5f, float(y) - 15.5f) < 9.5f);
  };
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x)
      if (!old(x, y)) {
        ++n;
        for (int q = 0; q < 3; ++q) mean[q] += s.rgba[(y * 32 + x) * 4 + q];
      }
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x)
      if (old(x, y))
        for (int q = 0; q < 3; ++q) s.rgba[(y * 32 + x) * 4 + q] = uint8_t(mean[q] / float(n));
  Canvas c = smooth(s, k, .5f, true, true);
  c.grain(13, 4, 71, .62f);
  for (const float x : {3.9f, 27.9f})
    for (const float y : {4.2f, 28.2f}) rivet(c, x, y, 1.75f);
  if (plug) {
    c.disc(16, 16.4f, 8.1f, {50, 52, 52}, .5f, 1.4f);
    c.disc(15.8f, 15.5f, 7.6f, {74, 77, 77});
    c.disc(15.9f, 15.8f, 6.3f, {132, 131, 131});
    c.ring(15.8f, 15.5f, 7.5f, .35f, {150, 151, 151}, .8f);
    for (const float y : {12.6f, 18.4f}) {
      const auto inside = [y](float x, float v) { return std::max({std::fabs(v - y) - 1.35f, std::fabs(x - 15.9f) - 4, std::hypot(x - 15.9f, v - 15.6f) - 5.6f}); };
      c.fill([&](float x, float v) { return inside(x, v - .3f); }, {172, 170, 168}, .7f);
      c.fill(inside, {42, 44, 43});
    }
    c.fill([](float x, float y) { return std::max(std::fabs(x - 16.5f) - 4.2f, std::fabs(y - 15.6f) - 1.2f); }, {165, 152, 145}, .4f, 1.5f);
  }
  return c.finish();
}

// Mouldings and pipes that run along the picture: the rows keep their colours, with
// clean steps between them, and streaks along the length.
Source trim(const Source& s, int k, bool upright, float streaks) {
  Source t = s;
  if (upright) {
    t.w = s.h;
    t.h = s.w;
    for (uint32_t y = 0; y < s.h; ++y)
      for (uint32_t x = 0; x < s.w; ++x) std::memcpy(&t.rgba[(x * t.w + y) * 4], &s.rgba[(y * s.w + x) * 4], 4);
  }
  // Along the length only slow changes stay; the rows are sharpened from one to the next.
  Source calm = t;
  for (int q = 0; q < 3; ++q) {
    Plane a(int(t.w), int(t.h));
    for (size_t i = 0; i < a.v.size(); ++i) a.v[i] = t.rgba[i * 4 + q];
    Plane b = a;
    for (int y = 0; y < a.h; ++y)
      for (int x = 0; x < a.w; ++x) {
        float sum = 0;
        for (int d = -4; d <= 4; ++d) sum += a.at(wrap(x + d, a.w, true), y) * float(5 - std::abs(d));
        b.at(x, y) = sum / 25;
      }
    for (size_t i = 0; i < b.v.size(); ++i) calm.rgba[i * 4 + q] = uint8_t(b.v[i] + .5f);
  }
  Source big;
  big.w = t.w * uint32_t(k);
  big.h = t.h * uint32_t(k);
  big.rgba.assign(size_t(big.w) * big.h * 4, 255);
  for (uint32_t y = 0; y < big.h; ++y) {
    const float at = (float(y) + .5f) / float(k) - .5f, row = std::floor(at);
    const float v = std::clamp((at - row - .5f) * 3.2f + .5f, 0.f, 1.f), fv = v * v * (3 - 2 * v);
    const int y0 = wrap(int(row), int(t.h), true), y1 = wrap(int(row) + 1, int(t.h), true);
    for (uint32_t x = 0; x < big.w; ++x) {
      const float ax = (float(x) + .5f) / float(k) - .5f, col = std::floor(ax), fx = ax - col;
      const int x0 = wrap(int(col), int(t.w), true), x1 = wrap(int(col) + 1, int(t.w), true);
      for (int q = 0; q < 3; ++q) {
        const auto c = [&](int u, int w) { return float(calm.rgba[(size_t(w) * t.w + u) * 4 + q]); };
        big.rgba[(size_t(y) * big.w + x) * 4 + q] =
            uint8_t((c(x0, y0) * (1 - fx) + c(x1, y0) * fx) * (1 - fv) + (c(x0, y1) * (1 - fx) + c(x1, y1) * fx) * fv + .5f);
      }
    }
  }
  for (uint32_t y = 0; y < big.h; ++y)
    for (uint32_t x = 0; x < big.w; ++x) {
      uint8_t* p = &big.rgba[(size_t(y) * big.w + x) * 4];
      const float fx = float(x) / float(k), fy = float(y) / float(k);
      const float n = .6f * noise(fx / 4, fy * 3, int(t.w) / 4, int(t.h) * 3, 5) + .4f * noise(fx, fy * 6, int(t.w), int(t.h) * 6, 6) +
                      .35f * noise(fx * 4, fy * 8, int(t.w) * 4, int(t.h) * 8, 7);
      const float f = 1 + n * streaks;
      for (int q = 0; q < 3; ++q) p[q] = uint8_t(std::clamp(float(p[q]) * f + .5f, 0.f, 255.f));
    }
  if (!upright) return big;
  Source o;
  o.w = big.h;
  o.h = big.w;
  o.rgba.resize(big.rgba.size());
  for (uint32_t y = 0; y < o.h; ++y)
    for (uint32_t x = 0; x < o.w; ++x) std::memcpy(&o.rgba[(size_t(y) * o.w + x) * 4], &big.rgba[(size_t(x) * big.w + y) * 4], 4);
  return o;
}

// Rust, stone, dark cloth: enlarged with clean shapes, and finer grain of the strength the
// small picture's own has.
Source rough(const Source& s, int k, bool rx, bool ry, float amount) {
  float sum = 0;
  int n = 0;
  for (uint32_t y = 0; y < s.h; ++y)
    for (uint32_t x = 0; x + 1 < s.w; ++x, ++n) sum += std::fabs(float(s.rgba[(y * s.w + x) * 4 + 1]) - float(s.rgba[(y * s.w + x + 1) * 4 + 1]));
  const float strength = amount * sum / float(std::max(1, n));
  Canvas c = smooth(s, k, 0, rx, ry);
  c.grain(strength, 2, 11, .6f);
  return c.finish();
}

// Stripes with straight edges at every 8 pixels: the same colours, only sharp.
Source stripes(const Source& s, int k) {
  Source o;
  o.w = s.w * uint32_t(k);
  o.h = s.h * uint32_t(k);
  o.rgba.resize(size_t(o.w) * o.h * 4);
  for (uint32_t y = 0; y < o.h; ++y)
    for (uint32_t x = 0; x < o.w; ++x) std::memcpy(&o.rgba[(size_t(y) * o.w + x) * 4], &s.rgba[(y / k * s.w + x / k) * 4], 4);
  return o;
}

// Depot's store label: a strip with small print and a number, a hazard diamond and a digit.
Source label(int k, int which) {
  Canvas c(32, 32, k);
  const bool yellow = which == 70;
  for (Colour& p : c.px) p = {150, 150, 148};
  c.grain(7, 8, 31);
  const Colour ink = {38, 40, 38}, bar = {92, 94, 92}, line = {70, 73, 70}, red = {196, 14, 14};
  const Colour main = yellow ? Colour{196, 160, 12} : Colour{186, 8, 10};
  const float top = which == 70 ? 0.f : 1.f, foot = which == 70 ? 12.f : 11.f;
  c.rect(yellow ? 0.f : 1.f, top, 8, foot - 1, main);
  // Small print beside a colour field.
  const auto print = [&](float x0, float x1, float y, Colour col, uint32_t seed) {
    for (float x = x0; x < x1;) {
      const float w = .7f + 1.6f * float(scramble(uint32_t(x * 8), uint32_t(y * 8), seed) & 255) / 255;
      c.rect(x, y, std::min(x + w, x1), y + .55f, col, .9f);
      x += w + .3f;
    }
  };
  for (int i = 0; i < 5; ++i) print(1.6f, 7.2f, top + 1.8f + float(i) * 1.5f, yellow ? Colour{196, 88, 20} : Colour{116, 6, 8}, 3);
  for (int i = 0; i < 4; ++i) print(9, i == 3 ? 14.f : 18.5f, top + 1.6f + float(i) * 1.45f, i == 2 && yellow ? Colour{140, 104, 104} : bar, 9);
  if (which == 71) text(c, U"880", 9, 8, 15.6f, 10.2f, .5f, ink);
  if (which == 70) text(c, U"275", 20, 2, 29, 7, .95f, ink);
  if (which == 71) text(c, U"650", 20, 4, 30, 8, .9f, {190, 158, 40});
  if (which == 74) text(c, U"183", 20.5f, 2, 30, 7, .95f, {182, 24, 26});
  // The lines between the fields.
  c.rect(1, foot - .5f, 31, foot + .3f, line);
  c.rect(18.05f, foot, 18.75f, 31, line, .85f);
  // The diamond, with a flame in it.
  const float cx = 9.5f, cy = which == 70 ? 21.4f : 20.8f, r = 7.6f;
  c.diamond(cx, cy, r, yellow ? Colour{26, 25, 8} : Colour{70, 6, 6});
  c.diamond(cx, cy, r - .75f, main);
  c.diamond(cx, cy, r - 1.35f, yellow ? Colour{60, 50, 8} : Colour{110, 6, 8}, .8f);
  c.diamond(cx, cy, r - 1.6f, main);
  const Colour mark = yellow ? Colour{48, 40, 8} : Colour{88, 4, 6};
  const auto flame = [&](float x, float y) {
    const float v = (cy + 1.1f - y) / 4.4f;  // 0 at its foot, 1 at the tip
    if (v < 0) return std::hypot(x - cx, y - cy - 1.1f) - 1.55f;
    const float half = 1.55f * (1 - v) * (1 + .9f * v), lean = .55f * std::sin(v * 4.2f);
    return std::max(std::fabs(x - cx - lean) - half, (v - 1) * 4.4f) * .8f;
  };
  c.fill(flame, mark);
  c.disc(cx + .1f, cy + 1.2f, .75f, main);
  c.rect(cx - 2.4f, cy + 3.3f, cx + 2.4f, cy + 3.8f, mark);
  // The digit.
  if (which == 70) text(c, U"6", 21.1f, 14, 28.1f, 28.2f, 1.7f, red);
  if (which == 71) text(c, U"2", 20.2f, 14, 29, 28, 1.7f, red);
  if (which == 74) text(c, U"4", 20, 14, 29.4f, 28, 1.7f, {46, 32, 158});
  wear(c, {120, 116, 110}, .04f, 90 + uint32_t(which));
  c.grain(3, 1, 41);
  return c.finish();
}

// Depot's word signs.
Source sign(int k, int which) {
  Canvas c(64, 32, k);
  if (which == 69) {
    c.each([](float x, float y, Colour& p) { p = {222 + x * .1f + y * .1f, 232 + x * .05f, 238 + y * .06f}; });
    c.grain(4, 8, 51);
    const Colour red = {206, 92, 96};
    text(c, U"ОПАСНО!", 8.8f, 5, 56, 19, 2.1f, red);
    text(c, U"НЕ ВХОДИТЬ", 1.2f, 23.3f, 63, 29.6f, 1.45f, red);
    wear(c, {214, 208, 206}, .02f, 52);
  } else if (which == 72) {
    c.each([](float x, float y, Colour& p) { p = {176 + y * .3f, 178 + y * .2f, 190 + y * .1f}; });
    c.grain(9, 8, 53);
    const Colour ink = {44, 48, 82};
    text(c, U"ХРАНИЛИЩЕ № 4", 3.2f, 2.2f, 60, 8.6f, 1.25f, {120, 30, 40});
    text(c, U"ПОСТОРОННИМ", 9.8f, 12, 53, 17, 1.05f, ink);
    text(c, U"ВХОД ВОСПРЕЩЕН", 4.8f, 19.4f, 58, 24.4f, 1.05f, ink);
    text(c, U"150-134-9634", 35.2f, 27, 60, 29.6f, .55f, {70, 72, 96});
    wear(c, {168, 124, 116}, .05f, 54);
  } else {
    c.each([](float x, float y, Colour& p) { p = {152 + x * .3f, 160 + x * .3f, 176 + x * .3f}; });
    c.grain(11, 8, 55);
    const Colour ink = {22, 26, 54};
    text(c, U"КАНАЛ", 23, 2.6f, 43, 9, 1.05f, ink);
    text(c, U"ГРИБОЕДОВА", 1.4f, 14.6f, 62.2f, 29.4f, 1.9f, ink);
    wear(c, {150, 134, 136}, .03f, 56);
  }
  c.grain(3, 1, 57);
  return c.finish();
}

// Depot's braced panel: a sheet of rusty steel with a pressed cross.
Source braced(const Source& s, int k) {
  Canvas c = smooth(s, k, 1.7f, true, true);
  // The cross took some light and dark with it into the smoothed colours: evened out a little.
  c.grain(13, 5, 61, .7f);
  const auto bar = [&](float ax, float ay, float bx, float by, float dark, float light) {
    const auto capsule = [=](float ox, float oy, float r) {
      return [=](float x, float y) {
        const float vx = bx - ax, vy = by - ay, u = std::clamp(((x - ax - ox) * vx + (y - ay - oy) * vy) / (vx * vx + vy * vy), 0.f, 1.f);
        return std::hypot(x - ax - ox - u * vx, y - ay - oy - u * vy) - r;
      };
    };
    c.fill(capsule(.9f, .9f, 1.2f), {168, 152, 140}, light, .8f);
    c.fill(capsule(1.f, 1.f, .55f), {205, 192, 180}, light * .7f, .6f);
    c.fill(capsule(-.35f, -.35f, 1.15f), {20, 15, 13}, dark, .7f);
  };
  bar(3, 2.6f, 12, 12.6f, .62f, .12f);
  bar(19.6f, 18.4f, 28.6f, 29, .6f, .1f);
  bar(28.6f, 3, 19.2f, 12.8f, .92f, .85f);
  bar(12.4f, 18.4f, 3, 28.8f, .92f, .85f);
  c.grain(4, 1, 62);
  return c.finish();
}

// Cradle's dark steel: a riveted sheet, with (16) a hatch and its slots.
Source locker(Source s, int k, bool hatch) {
  float mean = 0;
  int n = 0;
  const auto old = [&](int x, int y) {
    if (y < 11 || y > 52 || x < 8 || x > 57) return true;
    return hatch && x > 13 && (y < 18 || y > 47 || x > 31);
  };
  for (int y = 11; y <= 52; ++y)
    for (int x = 0; x < 64; ++x)
      if (!old(x, y)) mean += s.rgba[(y * 64 + x) * 4 + 1], ++n;
  mean /= float(n);
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x)
      if (old(x, y))
        for (int q = 0; q < 3; ++q) s.rgba[(y * 64 + x) * 4 + q] = uint8_t(mean);
  Canvas c = smooth(s, k, 1.1f, true, true);
  c.grain(9, 6, 81, .68f);
  const Colour dark = {14, 14, 14}, light = {92, 90, 90};
  c.rect(0, 0, 64, .9f, dark);
  c.rect(0, 0, .9f, 64, dark);
  c.rect(.9f, .9f, 64, 1.6f, light, .5f, .5f);
  c.rect(.9f, .9f, 1.6f, 64, light, .5f, .5f);
  c.rect(0, 62.2f, 64, 64, light, .75f, .5f);
  c.rect(62.2f, 0, 64, 64, light, .55f, .5f);
  for (const float x : {5.f, 18.7f, 32.f, 45.3f, 58.8f})
    for (const float y : {7.f, 57.f}) rivet(c, x, y, 1.25f, .85f);
  for (const float y : {24.f, 40.5f}) rivet(c, 5, y, 1.25f, .85f);
  if (hatch) {
    c.rect(15, 15.3f, 59.2f, 16.2f, light, .95f);
    c.rect(15, 16.2f, 59.2f, 16.9f, dark, .6f, .4f);
    c.rect(58.3f, 16, 59.2f, 50, dark, .85f);
    c.rect(59.2f, 16, 59.7f, 50, light, .5f);
    c.rect(15, 49.2f, 59.2f, 50, dark, .85f);
    c.rect(15, 50, 59.2f, 50.5f, light, .5f);
    c.rect(15, 16, 15.6f, 50, light, .35f);
    for (int i = 0; i < 8; ++i) {
      const float x = 33.6f + float(i) * 3.05f;
      c.rect(x - .5f, 20, x + 1.2f, 44, {10, 10, 10}, 1, .3f);
      c.rect(x + 1.15f, 20.2f, x + 1.85f, 43.8f, {104, 103, 103}, .9f, .25f);
    }
  }
  c.grain(3, 1, 82);
  return c.finish();
}

// A typed page.
Source page(int k) {
  Canvas c(32, 64, k);
  c.each([](float, float y, Colour& p) { p = {250 - y * .06f, 250 - y * .05f, 249 - y * .07f}; });
  c.grain(1.5f, 8, 91);
  const Colour ink = {112, 112, 114};
  const auto line = [&](float x0, float x1, float y, float opacity) {
    for (float x = x0; x < x1;) {
      const uint32_t h = scramble(uint32_t(x * 16), uint32_t(y * 16), 92);
      const float w = std::min(x1 - x, .7f + 2.1f * float(h & 255) / 255);
      // A word: letters of the typewriter, tall and short.
      for (float u = x; u + .16f <= x + w; u += .25f) {
        const uint32_t g = scramble(uint32_t(u * 64), uint32_t(y * 16), 93);
        c.rect(u, y - ((g & 3) == 0 ? .2f : 0.f), u + .15f, y + .42f, ink, opacity);
      }
      x += w + .3f;
    }
  };
  line(6, 25.5f, 5, .8f);
  const struct { float y; int lines; float last; } parts[] = {{8.4f, 4, 24}, {14, 6, 25}, {22, 3, 17}, {26, 5, 25}, {33.4f, 4, 20}, {38, 4, 25}, {44.4f, 6, 22}, {52, 6, 25}};
  for (const auto& p : parts)
    for (int i = 0; i < p.lines; ++i) line(5.2f, i == p.lines - 1 ? p.last : 26.4f, p.y + float(i) * 1.05f, .95f);
  line(22, 28.6f, 41.6f, .8f);
  c.rect(15, 61.4f, 27.6f, 61.7f, ink, .9f);
  line(15, 27.6f, 60.4f, .9f);
  return c.finish();
}

// The red star on Depot's and Train's engines: ten flat faces, lit from the upper right.
Source star(int k) {
  constexpr float kPi = 3.14159265f, cx = 16.1f, cy = 17.1f, outer = 15.6f, inner = 5.9f;
  float px[11], py[11];
  for (int i = 0; i <= 10; ++i) {
    const float a = -kPi / 2 + float(i) * kPi / 5, r = i % 2 ? inner : outer;
    px[i] = cx + r * std::cos(a);
    py[i] = cy + r * std::sin(a);
  }
  Canvas c(32, 32, k);
  for (Colour& p : c.px) p = {120, 8, 8};
  Source mask;
  std::vector<float> cover(c.px.size());
  for (int i = 0; i < 10; ++i) {
    // How the face leans: away from its ridge (the line from the middle to the tip).
    const int tip = i % 2 ? i + 1 : i, dent = i % 2 ? i : i + 1;
    const float rx = (px[tip] - cx) / outer, ry = (py[tip] - cy) / outer, dx = px[dent] - cx, dy = py[dent] - cy;
    const float along = dx * rx + dy * ry, nx = (dx - along * rx) / inner, ny = (dy - along * ry) / inner;
    const float light = std::clamp(.5f + 1.05f * (nx * .45f - ny * .9f), 0.f, 1.f);
    const Colour col = {62 + 180 * light, 2 + 24 * light, 4 + 22 * light};
    const float ax = px[i], ay = py[i], bx = px[i + 1], by = py[i + 1];
    c.triangle(cx, cy, ax, ay, bx, by, col);
    for (int y = 0; y < c.H(); ++y)
      for (int x = 0; x < c.W(); ++x) {
        const float fx = (float(x) + .5f) / float(k), fy = (float(y) + .5f) / float(k);
        const auto side = [&](float x0, float y0, float x1, float y1) { return ((fx - x0) * (y1 - y0) - (fy - y0) * (x1 - x0)) / std::hypot(x1 - x0, y1 - y0); };
        const float rim = side(ax, ay, bx, by), d = std::max({rim, side(cx, cy, ax, ay) - .06f, side(bx, by, cx, cy) - .06f});
        float& m = cover[size_t(y) * c.W() + x];
        m = std::max(m, std::clamp(.5f - d * float(k), 0.f, 1.f));
      }
  }
  c.grain(5, 4, 97);
  mask = c.finish();
  for (size_t i = 0; i < cover.size(); ++i) mask.rgba[i * 4 + 3] = uint8_t(cover[i] * 255);
  return mask;
}

// See-through steelwork: a clean outline, the colours only enlarged smoothly (the painter
// makes blotches of a post's worn steel).
Source cut_out(const Source& s, int k, float amount) {
  const Source outline = paint(s, k, true, true);
  Source filled = s;
  fill_cut_out(filled);
  Canvas c = smooth(filled, k, 0, true, true);
  c.grain(amount, 1, 101);
  Source o = c.finish();
  for (size_t i = 3; i < o.rgba.size(); i += 4) o.rgba[i] = outline.rgba[i];
  return o;
}

// A flat shape (a painted number, an arrow): its stepped outline rounded off over `soft` small pixels.
Source flat(const Source& s, int k, float soft) {
  // Without the outline's dark pixels: the colour beside them runs on there.
  Source filled = s;
  const auto light = [&](size_t i) { return s.rgba[i * 4] + s.rgba[i * 4 + 1] + s.rgba[i * 4 + 2]; };
  for (int y = 0; y < int(s.h); ++y)
    for (int x = 0; x < int(s.w); ++x) {
      const size_t i = size_t(y) * s.w + x;
      int top = 0;
      bool rim = false;
      for (int d = 0; d < 9; ++d) {
        const int u = x + d % 3 - 1, v = y + d / 3 - 1;
        if (u < 0 || v < 0 || u >= int(s.w) || v >= int(s.h)) continue;
        const size_t j = size_t(v) * s.w + u;
        if (s.rgba[j * 4 + 3] < 128) rim = true;
        else top = std::max(top, light(j));
      }
      if (rim && light(i) * 100 < top * 92) filled.rgba[i * 4 + 3] = 0;
    }
  fill_cut_out(filled);
  Source o = smooth(filled, k, 0, true, true).finish();
  const int w = int(s.w), h = int(s.h), reach = int(std::ceil(soft * 3));
  const auto solid = [&](int x, int y) {
    return s.rgba[(size_t(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)) * 4 + 3] / 255.0f;
  };
  // One direction at a time: across for every small row, then down.
  std::vector<float> across(size_t(o.w) * h);
  const auto blur = [&](float at, auto&& value) {
    const int c = int(std::floor(at));
    float sum = 0, weight = 0;
    for (int i = c - reach; i <= c + reach; ++i) {
      const float d = (float(i) - at) / soft, f = std::exp(-0.5f * d * d);
      sum += value(i) * f;
      weight += f;
    }
    return sum / weight;
  };
  for (int y = 0; y < h; ++y)
    for (uint32_t x = 0; x < o.w; ++x)
      across[size_t(y) * o.w + x] = blur((x + 0.5f) / k - 0.5f, [&](int i) { return solid(i, y); });
  for (uint32_t y = 0; y < o.h; ++y)
    for (uint32_t x = 0; x < o.w; ++x) {
      const float a = blur((y + 0.5f) / k - 0.5f, [&](int i) { return across[size_t(std::clamp(i, 0, h - 1)) * o.w + x]; });
      o.rgba[(size_t(y) * o.w + x) * 4 + 3] = uint8_t(std::clamp((a - 0.5f) * soft * 2.5f * k + 0.5f, 0.0f, 1.0f) * 255 + 0.5f);
    }
  return o;
}
