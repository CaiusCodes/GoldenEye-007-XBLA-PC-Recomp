// ge_names.cpp - Teammate Names (ge_coop_names): in online co-op, each
// teammate's name above their head.
//
// Only in a co-op mission (ge::coop::g_net), never in a multiplayer match, where
// it would give positions away; not under the watch or the match menu, in
// cutscenes, on the report, or for a dead teammate or one who left. A name shows
// while this player's crosshair is on that teammate (the point his shots go to,
// from the hip, aiming or through a scope), with a small margin around the body,
// and the head is in sight: not through walls, closed doors or large objects.
// Of several under the crosshair, only the nearest.
//
// The place comes from the game's own numbers at the end of the shown view's
// turn: the head joint's position in view space (as the
// model's matrices are) and the view's projection, so zoom, 21:9 and 32:9 need
// nothing special. With Frame Rate above 60 the renderer blends each picture from the
// last frame to this one; the name is blended the same way, with the alpha of
// the picture that is on the screen (Picture / Showing), so it moves with the
// drawn body.

#include "ge_names.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/logging/api.h>

#include "ge_coop.h"
#include "ge_mp_players.h"

REXCVAR_DEFINE_BOOL(ge_coop_names, false, "Gameplay",
                    "Teammate Names: in online co-op, a teammate's name above their head while the crosshair is on them");
REXCVAR_DEFINE_BOOL(ge_coop_names_log, false, "Debug", "Test: log where the teammates' names are");

namespace ge {
extern bool g_hidden_view;  // ge_hooks.cpp: this turn's view is not on this PC's screen
bool LevelBetween(PPCContext& ctx, uint8_t* base, const float from[3], const float to[3]);  // ge_bullet_holes.cpp
}  // namespace ge
namespace ge::coop {
bool SpectateHint(std::string& title, std::string& line);  // ge_coop_spectate.cpp: this PC watches a teammate
}

namespace ge::names {
namespace {

constexpr uint32_t kCurrent = 0x82F1FAACu;     // the player whose turn it is
constexpr uint32_t kStage = 0x82423E00u;       // 90: the menus
constexpr uint32_t kCameraMode = 0x82F1F920u;  // 4: first person (1-3 the opening, 5-7 closing scenes)
constexpr uint32_t kMatchState = 0x830878DCu;  // 11: over
constexpr uint32_t kLineProp = 0x82F65314u;    // what the last floor line stopped at (0: a wall)
constexpr int kPlayers = 4;
constexpr float kAboveHead = 26.0f;  // world units (cm) over the head joint, to clear the hair or a hat
constexpr float kFadeIn = 0.08f, kFadeOut = 0.3f;  // seconds
constexpr float kAround = 28.0f;     // cm around each joint that count as the body (they are up to 50 apart)
constexpr float kMargin = 2.5f;      // and this much of the picture (320 x 240 units), for a distant one

uint32_t LD32(const uint8_t* base, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, base + at, 4);
  return __builtin_bswap32(v);
}
void ST32(uint8_t* base, uint32_t at, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + at, &v, 4);
}
float LDF(const uint8_t* base, uint32_t at) {
  const uint32_t v = LD32(base, at);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
bool Address(uint32_t a) { return a >= 0x40000000u && a < 0xF0000000u; }

struct Tag {
  bool on = false;
  float at[3] = {};  // view space: right, up, backwards
  float fade = 0;
  char name[64] = {};
};
struct View {
  bool on = false;
  uint32_t frame = 0;
  float left = 0, top = 0, half_w = 0, half_h = 0, scale_x = 0, scale_y = 0;  // 320 x 240 units
  Tag tag[kPlayers];
};
struct Shown {
  View from, to;
  float alpha = 1;
};

// The game's thread only.
bool g_scene = false;
View g_last, g_now;
float g_fade[kPlayers] = {};
std::chrono::steady_clock::time_point g_fade_at;

std::mutex g_lock;  // the rest
constexpr uint32_t kPictures = 32;
Shown g_pictures[kPictures];
Shown g_shown;
View g_newest;             // for the classic renderer, which reports no pictures
bool g_reported = false;  // the renderer reports its pictures

// The name (player+8532, 16-bit characters) for the overlay's font.
void ReadName(const uint8_t* base, uint32_t player, char (&out)[64]) {
  size_t n = 0;
  for (uint32_t i = 0; i < 15 && n + 4 < sizeof out; ++i) {
    const uint32_t c = uint32_t(base[player + 8532 + 2 * i]) << 8 | base[player + 8533 + 2 * i];
    if (c == 0) break;
    if (c < 0x20 || (c >= 0x7F && c < 0xA0) || (c >= 0xD800 && c < 0xE000)) {
      out[n++] = '?';
    } else if (c < 0x80) {
      out[n++] = char(c);
    } else if (c < 0x800) {
      out[n++] = char(0xC0 | c >> 6);
      out[n++] = char(0x80 | (c & 63));
    } else {
      out[n++] = char(0xE0 | c >> 12);
      out[n++] = char(0x80 | (c >> 6 & 63));
      out[n++] = char(0x80 | (c & 63));
    }
  }
  while (n > 0 && out[n - 1] == ' ') --n;
  out[n] = 0;
}

// The head joint, the first of a body's joints, in view space; false when what is
// there is not near the top of this body (at: the prop, about at the eyes of a
// standing Bond and too low for a crouching one).
bool HeadInView(const uint8_t* base, uint32_t prop, const float (&at)[3], float (&out)[3]) {
  const uint32_t chr = LD32(base, prop + 8);
  const uint32_t model = Address(chr) ? LD32(base, chr + 28) : 0;
  const uint32_t joints = Address(model) ? LD32(base, model + 12) : 0;
  if (!Address(joints)) return false;
  float away = 0;
  for (uint32_t c = 0; c < 3; ++c) {
    out[c] = LDF(base, joints + 48 + 4 * c);
    away += (out[c] - at[c]) * (out[c] - at[c]);
  }
  return away < 120.0f * 120.0f;  // (not finite: false)
}

// Whether a door or a large object stands between two points: the game's floor
// line, as the guards' sight, from a floor tile. It also stops at the edge of
// the floor (a railing, a ledge), which hides nothing: only a thing counts.
bool ThingBetween(PPCContext& ctx, uint8_t* base, uint32_t tile, const float from[3], const float to[3]) {
  if (!Address(tile)) return false;
  ge::coop::GuestFrame call(ctx);
  ST32(base, call.args, tile);
  ctx.r3.u64 = call.args;
  ctx.f1.f64 = from[0];
  ctx.f2.f64 = from[2];
  ctx.f3.f64 = to[0];
  ctx.f4.f64 = to[2];
  ctx.f5.f64 = ctx.f6.f64 = from[1];
  ctx.f7.f64 = ctx.f8.f64 = to[1];
  ctx.r8.u64 = 0x103;  // objects and doors, not what can be seen through
  sub_82112020(ctx, base);
  return ctx.r3.u32 == 0 && LD32(base, kLineProp) != 0;
}

// Whether a point of the picture (x, y) is on a body: near one of its joints as
// they are drawn, or around the head's place when they are not drawn
// (in the tank: about its size), and the margins.
bool Under(const uint8_t* base, const View& v, uint32_t prop, const float (&place)[3], bool drawn, bool tank,
           float x, float y) {
  auto near = [&](const float (&p)[3], float around) {
    if (!(p[2] < -20.0f)) return false;  // behind the camera, or in it
    const float sx = -v.scale_x / p[2], sy = -v.scale_y / p[2];
    if (!(sx > 0.0f && sy > 0.0f)) return false;
    const float dx = (x - (v.left + v.half_w + p[0] * sx)) / (around * sx + kMargin);
    const float dy = (y - (v.top + v.half_h - p[1] * sy)) / (around * sy + kMargin);
    return dx * dx + dy * dy <= 1.0f;
  };
  if (drawn) {
    const uint32_t model = LD32(base, LD32(base, prop + 8) + 28);
    const uint32_t head = LD32(base, model + 8), joints = LD32(base, model + 12);
    const uint32_t count = Address(head) ? uint32_t(base[head + 14]) << 8 | base[head + 15] : 0;
    for (uint32_t k = 0; k < std::min(count, 32u); ++k) {
      const uint32_t at = joints + 64 * k + 48;
      const float p[3] = {LDF(base, at), LDF(base, at + 4), LDF(base, at + 8)};
      // (a joint this body does not use can hold anything)
      if (std::fabs(p[0] - place[0]) < 250.0f && std::fabs(p[1] - place[1]) < 250.0f && std::fabs(p[2] - place[2]) < 250.0f &&
          near(p, kAround))
        return true;
    }
    return false;
  }
  return near(place, tank ? 150.0f : 60.0f);
}

bool Finite(const float (&v)[3]) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

}  // namespace

void SceneBegin() {
  g_scene = true;
  g_now = {};
}
void SceneDone() {
  if (!g_scene) return;
  g_scene = false;
  std::lock_guard l(g_lock);
  g_newest = g_now;  // nothing, when no view was captured
}

void Capture(PPCContext& ctx, uint8_t* base) {
  if (!g_scene || !ge::coop::g_net || ge::g_hidden_view || !REXCVAR_GET(ge_coop_names)) return;
  if (LD32(base, kStage) == 90 || LD32(base, kCameraMode) != 4 || LD32(base, kMatchState) == 11 ||
      ge::coop::CoopMissionEnded() || ge::coop::NetMissionResult() != 0)
    return;
  const int me = ge::coop::ThisPcBond(base);
  const uint32_t cur = LD32(base, kCurrent);
  if (me < 0 || !Address(cur)) return;
  const uint32_t mine = LD32(base, ge::mp::kPlayerTable + 4u * uint32_t(me));
  if (LD32(base, mine + 744) != 0 || LD32(base, mine + 8260) != 0) return;  // the watch, the match's menu
  std::string title, line;
  if (LD32(base, mine + 480) != 0 && !ge::coop::SpectateHint(title, line)) return;  // dead, and not watching a teammate
  const uint32_t to_view = LD32(base, cur + 4484), to_world = LD32(base, cur + 4492);
  if (!Address(to_view) || !Address(to_world)) return;

  const auto now = std::chrono::steady_clock::now();
  const float dt = std::clamp(std::chrono::duration<float>(now - g_fade_at).count(), 0.0f, 0.1f);
  g_fade_at = now;

  static uint32_t frames = 0;
  View v;
  v.on = true;
  v.frame = ++frames;
  v.left = LDF(base, cur + 4432);
  v.top = LDF(base, cur + 4436);
  v.half_w = LDF(base, cur + 4452);
  v.half_h = LDF(base, cur + 4456);
  v.scale_x = LDF(base, cur + 4468);
  v.scale_y = LDF(base, cur + 4472);
  float eye[3], view[4][3], world[4][3];
  for (uint32_t r = 0; r < 4; ++r)
    for (uint32_t c = 0; c < 3; ++c) {
      view[r][c] = LDF(base, to_view + 16 * r + 4 * c);
      world[r][c] = LDF(base, to_world + 16 * r + 4 * c);
    }
  std::memcpy(eye, world[3], sizeof eye);
  // The floor under the eye: the external camera's while it is on (spectating).
  const uint32_t my_prop = LD32(base, cur + 428);
  const uint32_t tile = LD32(base, cur + 128) == 1 ? LD32(base, cur + 180) : Address(my_prop) ? LD32(base, my_prop + 24) : 0;

  // The point of the picture his shots go to: the game's crosshair (see
  // ge::Crosshairs); the middle while he watches a teammate.
  float aim_x = LD32(base, mine + 480) == 0 ? LDF(base, cur + 0x10A8) : 0.0f;
  float aim_y = LD32(base, mine + 480) == 0 ? LDF(base, cur + 0x10AC) : 0.0f;
  aim_x = v.left + v.half_w * (1.0f + (std::isfinite(aim_x) ? std::clamp(aim_x, -1.0f, 1.0f) : 0.0f));
  aim_y = v.top + v.half_h * (1.0f + (std::isfinite(aim_y) ? std::clamp(aim_y, -1.0f, 1.0f) : 0.0f));

  struct Mate {
    bool there = false, drawn = false, tank = false, under = false, aimed = false;
    uint32_t player = 0, prop = 0;
    float head[3] = {};
  } mates[kPlayers];
  const bool in_tank = LD32(base, 0x82F1F8D4u) == 1;  // this PC's Bond: the move mode (see ge_coop.cpp)
  for (int i = 0; i < kPlayers; ++i) {
    const uint32_t p = LD32(base, ge::mp::kPlayerTable + 4u * uint32_t(i));
    const uint32_t prop = p ? LD32(base, p + 428) : 0;
    // Not this PC's own Bond, the one whose eyes are shown, or a dead one.
    bool there = p != 0 && p != cur && int32_t(LD32(base, p + 8528)) < 0 && LD32(base, p + 480) == 0 && Address(prop);
    if (there) {
      ge::coop::GuestFrame call(ctx);
      ctx.r3.s64 = i;
      sub_82159590(ctx, base);  // the player's place in the session: none once they left
      there = ctx.r3.u32 != 0;
    }
    if (!there) continue;
    // In the picture's view this turn (the game's own test, set by the body's tick).
    const bool ticked = (base[prop + 1] & 2) != 0;
    const bool tank = ge::coop::NetDrivesTank(i);  // its driver is not drawn: the name is over the place itself
    float head[3] = {}, eyes[3];
    const float place[3] = {LDF(base, prop + 12), LDF(base, prop + 16), LDF(base, prop + 20)};
    for (int c = 0; c < 3; ++c)
      eyes[c] = place[0] * view[0][c] + place[1] * view[1][c] + place[2] * view[2][c] + view[3][c];
    const bool joint = ticked && !tank && HeadInView(base, prop, eyes, head);
    if (!joint) std::memcpy(head, eyes, sizeof head);
    if (!(ticked || tank) || !Finite(head)) continue;
    Mate& m = mates[i];
    m.there = true;
    m.drawn = joint;
    m.tank = tank;
    m.player = p;
    m.prop = prop;
    std::memcpy(m.head, head, sizeof head);
    m.under = m.aimed = Under(base, v, prop, head, joint, tank, aim_x, aim_y);
  }
  // The nearest one under the crosshair that is in sight.
  int shown = -1;
  for (;;) {
    int next = -1;
    for (int i = 0; i < kPlayers; ++i)
      if (mates[i].under && (next < 0 || mates[i].head[2] > mates[next].head[2])) next = i;
    if (next < 0) break;
    Mate& m = mates[next];
    float at[3];
    for (int c = 0; c < 3; ++c)
      at[c] = m.head[0] * world[0][c] + m.head[1] * world[1][c] + m.head[2] * world[2][c] + world[3][c];
    // Things from both ends: a line that starts on a ledge ends at its edge. A tank
    // is around its driver's eyes: only the level counts then.
    if (!ge::LevelBetween(ctx, base, eye, at) &&
        (m.tank || in_tank ||
         (!ThingBetween(ctx, base, tile, eye, at) && !ThingBetween(ctx, base, LD32(base, m.prop + 24), at, eye)))) {
      shown = next;
      break;
    }
    m.under = false;
  }
  for (int i = 0; i < kPlayers; ++i) {
    const Mate& m = mates[i];
    if (i == shown) g_fade[i] = std::min(g_fade[i] + dt / kFadeIn, 1.0f);
    else if (shown >= 0 || !m.there) g_fade[i] = 0;  // another name takes over at once
    else g_fade[i] = std::max(g_fade[i] - dt / kFadeOut, 0.0f);
    Tag& t = v.tag[i];
    t.on = m.there && g_fade[i] > 0.0f;
    if (t.on) {
      for (int c = 0; c < 3; ++c) t.at[c] = m.head[c] + view[1][c] * kAboveHead;
      t.fade = g_fade[i];
      ReadName(base, m.player, t.name);
    }
    if (m.there && REXCVAR_GET(ge_coop_names_log) && v.frame % 15 == 0)
      REXKRNL_INFO("GENAMES player {} joint {} head {:.0f} {:.0f} {:.0f} aim {:.0f} {:.0f} aimed {} shown {} fade {:.2f}", i, m.drawn,
                   m.head[0], m.head[1], m.head[2], aim_x, aim_y, m.aimed, i == shown, g_fade[i]);
  }
  g_now = v;
}

void Picture(uint32_t k, float alpha) {
  if (k >= kPictures) return;
  std::lock_guard l(g_lock);
  g_pictures[k] = {g_last, g_now, alpha};
}

void FrameDone() {
  g_last = g_now;
  g_now = {};
}

void Showing(uint32_t k) {
  if (k >= kPictures) return;
  std::lock_guard l(g_lock);
  g_shown = g_pictures[k];
  g_reported = true;
}

void Draw(float w, float h, ImFont* font) {
  if (!ge::coop::g_net || !REXCVAR_GET(ge_coop_names)) return;
  Shown s;
  {
    std::lock_guard l(g_lock);
    if (g_reported) s = g_shown;
    else s.to = g_newest;
  }
  if (!s.to.on) return;
  const bool pair = s.from.on && s.from.frame + 1 == s.to.frame;
  const float a = pair ? s.alpha : 1.0f;
  auto mix = [a](float from, float to) { return from + (to - from) * a; };
  // The picture inside the window (bars where the shapes differ).
  float ax = static_cast<float>(std::atoi(rex::cvar::GetFlagByName("present_aspect_x").c_str()));
  float ay = static_cast<float>(std::atoi(rex::cvar::GetFlagByName("present_aspect_y").c_str()));
  if (ax <= 0.0f || ay <= 0.0f) { ax = 16.0f; ay = 9.0f; }
  const float pw = std::min(w, h * ax / ay), ph = std::min(h, w * ay / ax);
  const View& f = pair ? s.from : s.to;
  const float scale_x = mix(f.scale_x, s.to.scale_x), scale_y = mix(f.scale_y, s.to.scale_y);
  struct Label {
    const Tag* tag;
    float depth, size, x, y;
    ImVec2 ts;
  } labels[kPlayers];
  int count = 0;
  for (int i = 0; i < kPlayers; ++i) {
    const Tag& t = s.to.tag[i];
    const Tag& b = f.tag[i];
    if (!t.on || !t.name[0]) continue;
    float at[3], moved = 0;
    for (int c = 0; c < 3; ++c) moved += (t.at[c] - b.at[c]) * (t.at[c] - b.at[c]);
    // Moved elsewhere (a respawn, a cut): drawn where it is, as the renderer does.
    const bool blend = b.on && moved < 300.0f * 300.0f;
    for (int c = 0; c < 3; ++c) at[c] = blend ? mix(b.at[c], t.at[c]) : t.at[c];
    if (at[2] > -20.0f) continue;  // behind the camera, or in it
    const float x = s.to.left + s.to.half_w - at[0] * scale_x / at[2];
    const float y = s.to.top + s.to.half_h + at[1] * scale_y / at[2];
    if (x < s.to.left || x > s.to.left + s.to.half_w * 2 || y < s.to.top || y > s.to.top + s.to.half_h * 2) continue;
    // Smaller with the distance, never too small to read.
    const float near_size = ph * 0.021f, far_size = std::max(ph * 0.0145f, 13.0f);
    const float size = std::max(far_size, near_size * std::clamp(900.0f / -at[2], 0.0f, 1.0f));
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, t.name);
    const float px = (w - pw) * 0.5f + pw * x / 320.0f - ts.x * 0.5f;
    const float py = std::max((h - ph) * 0.5f + ph * y / 240.0f - ts.y, (h - ph) * 0.5f);
    labels[count++] = {&t, -at[2], size, px, py, ts};
  }
  // Teammates in a line: the nearest name keeps its place, the others go above it.
  std::sort(labels, labels + count, [](const Label& a, const Label& b) { return a.depth < b.depth; });
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  for (int i = 0; i < count; ++i) {
    Label& l = labels[i];
    for (int again = 0; again < i; ++again)
      for (int k = 0; k < i; ++k) {
        const Label& o = labels[k];
        if (l.x < o.x + o.ts.x && o.x < l.x + l.ts.x && l.y < o.y + o.ts.y && o.y < l.y + l.ts.y) l.y = o.y - l.ts.y;
      }
    const float shadow = std::max(1.0f, l.size * 0.07f);
    const int alpha = int(l.tag->fade * 235.0f);
    dl->AddText(font, l.size, ImVec2(l.x + shadow, l.y + shadow), IM_COL32(0, 0, 0, alpha * 4 / 5), l.tag->name);
    dl->AddText(font, l.size, ImVec2(l.x, l.y), IM_COL32(150, 215, 255, alpha), l.tag->name);
  }
}

}  // namespace ge::names
