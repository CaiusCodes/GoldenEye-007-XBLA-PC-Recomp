// ge_coop_spectate.cpp - online co-op: a Bond with no respawns left watches a
// living teammate, as in Counter-Strike: through the teammate's eyes, from
// behind the teammate, or with a free camera (j 2026-12-20).
//
// It starts a few seconds after the death, once the Bond is out of respawns
// (the lobby's Respawns row) and while a teammate is alive; it ends when no
// teammate is up (it goes on when one respawns) or the mission ends. Fire / aim (or the D-pad's left and right) pick the next /
// previous teammate, A (E) changes the view; the free camera moves with the
// left stick (WASD) and turns with the right stick (the mouse), as does the
// camera behind the teammate.
//
// First person shows the teammate's own view. Every PC draws every player's
// view in turn (the scene, HUD and overlay loops of the level frame) and the
// native renderer drops the draws of the views that are not this PC's
// (ge_hooks.cpp ge_view_turn_begin); spectating keeps the teammate's view and
// drops this PC's, so the teammate's screen flashes come with it. Its gun
// is drawn too: its model gets memory of its own (GiveStartKit in
// ge_coop_rules.cpp). The game
// places a view that is not this PC's off screen (y 1000 at player+2310,
// sub_820B2EE8), which the 360 clips (and the old renderer, gpu_native off),
// so each turn of the two views swaps their places on screen
// (player+2304..2311: size, then x and y) for its length. The guards are
// ticked, which also prepares them for drawing, on the shown view's turn
// (ge_coop.cpp, sub_8211E840), and the full-screen effects pass uses the shown
// player (ge_lan_effects_player).
//
// Third person and the free camera use the game's external camera, the mode
// of the intro's fly-by and the solo death camera (player+128 == 1): the view
// is drawn from player+132 (position), +144 (the point looked at) and +156
// (up), its rooms come from the floor tile at +180 (sub_820B3D88), this Bond's
// HUD is left out and its body is drawn. sub_820B00A8 sets it as the game's
// cameras do; it is set again after each bondview tick (sub_820BDC80), whose
// first-person code clears player+128 (sub_820BC030). The death handler
// (sub_820BF968) takes its other branch when player+128 is 1, so it runs with
// 0 as before (deaths, the mission failing); the death's red screen and its
// fade to black (player+1272..1327) and the "press start" box (sub_8213C680)
// are left out.
// The level's floor tiles keep the cameras inside the level: the walk from a
// point to another (sub_8210F7C8) fails at a wall. Sounds are heard from the
// camera (sub_821445C0 takes the listeners from the players with a view).

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

#include "ge_mp_players.h"
#include "ge_coop.h"
#include "ge_init.h"
#include <rex/cvar.h>
#include <rex/logging/api.h>

REXCVAR_DECLARE(bool, gpu_native);
REXCVAR_DECLARE(bool, ge_hide_button_icons);

REXCVAR_DEFINE_BOOL(ge_coop_spectate, true, "Debug",
                    "Co-op online: a Bond with no respawns left watches a living teammate");
REXCVAR_DEFINE_BOOL(ge_coop_spectate_external_fp, false, "Debug",
                    "Co-op online, tests only: first-person spectating with the external camera, as with "
                    "the old renderer");

namespace {

inline uint32_t LD32(uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
inline void ST32(uint8_t* b, uint32_t ga, uint32_t val) {
  const uint32_t v = __builtin_bswap32(val);
  std::memcpy(b + ga, &v, 4);
}
inline float LDF(uint8_t* b, uint32_t ga) {
  const uint32_t v = LD32(b, ga);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
inline void STF(uint8_t* b, uint32_t ga, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  ST32(b, ga, v);
}

constexpr uint32_t kPlayerTable = ge::mp::kPlayerTable;
constexpr uint32_t kCurrentPlayer = 0x82F1FAAC;
constexpr uint32_t kLevelFrame = 0x82F1E71C;
constexpr uint32_t kCameraMode = 0x82F1F920;  // one camera mode for every player: 4 first person
constexpr uint32_t kPad = 0x82F1E760;         // per controller (+4 each): +0 left x, +16 left y, +64 right x,
                                              // +80 right y (-80..80), +128 buttons held
// Pad buttons (the game's own bits).
constexpr uint32_t kBtnA = 0x8000, kBtnFire = 0x2000, kBtnAim = 0x20, kBtnRight = 0x100, kBtnLeft = 0x200;

// Player fields.
constexpr uint32_t kDead = 480;
constexpr uint32_t kBondProp = 428;
constexpr uint32_t kViewport = 8528;     // view on this PC, -1 none
constexpr uint32_t kCamMode = 128;       // 1: the external camera below
constexpr uint32_t kExtPos = 132, kExtLook = 144, kExtUp = 156, kExtTile = 180;
constexpr uint32_t kCamPos = 1500, kCamLook = 1512, kCamUp = 1524, kCamTile = 1536;  // the first-person camera
constexpr uint32_t kTint = 1272;         // the screen's colour: r, g, b (0-255 words), +12 strength (float),
                                         // then its fade: +16 frames, +20, +24 from and to colours (2 x r, g, b),
                                         // +48 / +52 from and to strengths. The death: red, black 5 s later.
constexpr uint32_t kMpPaused = 0x2044;   // the multiplayer pause menu is open

constexpr uint32_t kStartDelay = 150;    // frames after the death (the fall and the red screen first)
constexpr uint32_t kTargetDownDelay = 120;
constexpr float kPi = 3.14159265f;

enum Mode { kFirst = 0, kThird = 1, kFree = 2 };
const char* const kModeNames[] = {"first person", "third person", "free camera"};
const char* const kModeTitles[] = {"First person", "Third person", "Free camera"};
constexpr uint32_t kViewRect = 2304;  // player: view size (2 halves), then its x and y on screen

// Player: the crosshair on screen, x and y, twice. The gun in the hand points at it, so with the view's place swapped
// and not the crosshair's, a teammate's gun was drawn far below the picture.
constexpr uint32_t kAimPoint[4] = {4256, 4260, 4276, 4280};

struct Vec {
  float x = 0, y = 0, z = 0;
};

struct State {
  bool active = false;
  int me = -1;
  int target = -1;
  Mode mode = kFirst;
  uint32_t dead_since = 0;
  uint32_t target_down_since = 0;
  uint32_t held_prev = 0;
  bool input_armed = false;  // the buttons held at the start are let go first
  // The camera for third person and the free camera (and first person with the old renderer).
  bool cam_ok = false;
  Vec pos, look_at, up;
  uint32_t tile = 0;
  // Third person: the teammate's facing, followed smoothly, and the player's turn around it.
  bool chase_ok = false;
  float chase_yaw = 0, orbit_yaw = 0, orbit_pitch = 0.22f;
  // Free camera.
  float yaw = 0, pitch = 0;
  // First person: the view turn whose place on screen is swapped.
  uint32_t turn_player = 0;
  uint8_t turn_saved[8] = {};
  uint8_t turn_aim[4][4] = {};
  // FP listener swap / external camera listener (sub_821445C0).
  bool listener_swapped = false, listener_moved = false;
  uint32_t saved_view_me = 0, saved_view_target = 0;
  uint32_t saved_cam[9] = {};
};
State g;

std::atomic<float> g_mouse_dx{0.f}, g_mouse_dy{0.f};

std::mutex g_hint_mutex;
std::string g_hint_title, g_hint_line;
bool g_hint_on = false;

// The view's turn is over: its place on screen, and its crosshair's, as they were.
void EndTurn(uint8_t* base) {
  std::memcpy(base + g.turn_player + kViewRect, g.turn_saved, 8);
  for (uint32_t k = 0; k < 4; ++k) std::memcpy(base + g.turn_player + kAimPoint[k], g.turn_aim[k], 4);
  g.turn_player = 0;
}

uint32_t Player(uint8_t* base, int i) { return i >= 0 && i < 4 ? LD32(base, kPlayerTable + 4 * i) : 0; }
bool IsLocal(uint8_t* base, uint32_t p) { return p != 0 && int32_t(LD32(base, p + kViewport)) >= 0; }
bool Alive(uint8_t* base, uint32_t p) { return p != 0 && LD32(base, p + kDead) == 0 && LD32(base, p + kBondProp) != 0; }
int LocalIndex(uint8_t* base) {
  for (int i = 0; i < 4; ++i)
    if (IsLocal(base, Player(base, i))) return i;
  return -1;
}
Vec LoadVec(uint8_t* base, uint32_t a) { return {LDF(base, a), LDF(base, a + 4), LDF(base, a + 8)}; }
void StoreVec(uint8_t* base, uint32_t a, const Vec& v) {
  STF(base, a, v.x);
  STF(base, a + 4, v.y);
  STF(base, a + 8, v.z);
}

float WrapAngle(float a) {
  while (a > kPi) a -= 2 * kPi;
  while (a < -kPi) a += 2 * kPi;
  return a;
}

// The camera kind now: the teammate's own view (first person) or this Bond's
// external camera.
bool OwnViewMode() { return g.mode == kFirst && !REXCVAR_GET(ge_coop_spectate_external_fp); }
bool ExternalMode() { return g.active && !OwnViewMode(); }

// The next living teammate after `from` in direction dir (+1 / -1), or -1.
int NextTarget(uint8_t* base, int from, int dir) {
  for (int k = 1; k <= 4; ++k) {
    const int i = ((from + dir * k) % 4 + 4) % 4;
    if (i != g.me && Alive(base, Player(base, i))) return i;
  }
  return -1;
}

// A walk over the level's floor tiles from (x1, z1) on `tile` to (x2, z2):
// true when nothing is in the way; tile becomes the tile reached.
bool Walk(PPCContext& ctx, uint8_t* base, uint32_t& tile, float x1, float z1, float x2, float z2) {
  if (tile == 0) return false;
  ge::coop::GuestFrame frame(ctx);
  ST32(base, frame.args, tile);
  ctx.r3.u64 = frame.args;
  ctx.f1.f64 = x1;
  ctx.f2.f64 = z1;
  ctx.f3.f64 = x2;
  ctx.f4.f64 = z2;
  sub_8210F7C8(ctx, base);
  const bool ok = ctx.r3.u32 != 0;
  const uint32_t reached = LD32(base, frame.args);
  if (reached != 0) tile = reached;
  return ok;
}

// The floor's height under (x, z) on a tile.
float FloorY(PPCContext& ctx, uint8_t* base, uint32_t tile, float x, float z) {
  ge::coop::GuestFrame frame(ctx);
  ctx.r3.u64 = tile;
  ctx.f1.f64 = x;
  ctx.f2.f64 = z;
  sub_821108B0(ctx, base);
  return float(ctx.f1.f64);
}

void SetHint(uint8_t* base) {
  std::string title, line;
  if (g.active) {
    title = "SPECTATING PLAYER " + std::to_string(g.target + 1);
    const bool pad = !REXCVAR_GET(ge_hide_button_icons);
    line = std::string(kModeTitles[g.mode]) + (pad ? "     RT / LT: next / previous player     A: change view"
                                                   : "     Left / right click: next / previous player     E: change view");
    if (g.mode == kThird) line += pad ? "     Right stick: turn" : "     Mouse: turn";
    if (g.mode == kFree) line += pad ? "     Sticks: fly" : "     WASD and mouse: fly";
  }
  (void)base;
  std::lock_guard<std::mutex> lock(g_hint_mutex);
  g_hint_on = g.active;
  g_hint_title = std::move(title);
  g_hint_line = std::move(line);
}

void Stop(uint8_t* base, const char* why) {
  if (g.active) REXKRNL_INFO("GECOOP spectate: player {} stops watching ({})", g.me, why);
  const uint32_t me = Player(base, g.me);
  if (me != 0 && LD32(base, me + kCamMode) == 1) ST32(base, me + kCamMode, 0);
  const int me_index = g.me;
  g = State{};
  g.me = me_index;
  SetHint(base);
}

void Log(const char* what) {
  REXKRNL_INFO("GECOOP spectate: player {} watches player {} ({}){}", g.me, g.target, kModeNames[g.mode], what);
}

// Third person: behind the teammate's view, raised a little, pulled in at a wall.
void ChaseCamera(PPCContext& ctx, uint8_t* base, uint32_t t, float rx, float ry, float mdx, float mdy) {
  const Vec eye = LoadVec(base, t + kCamPos);
  Vec look = LoadVec(base, t + kCamLook);
  float h = std::sqrt(look.x * look.x + look.z * look.z);
  if (h < 0.05f) {  // looking straight up or down: the body's facing (+0x25C cos, +0x260 sin)
    look.x = -LDF(base, t + 0x260);
    look.z = LDF(base, t + 0x25C);
    h = std::sqrt(look.x * look.x + look.z * look.z);
  }
  const float want = h > 0.0f ? std::atan2(look.x, look.z) : g.chase_yaw;
  if (!g.chase_ok) {
    g.chase_yaw = want;
    g.chase_ok = true;
  } else {
    g.chase_yaw = WrapAngle(g.chase_yaw + WrapAngle(want - g.chase_yaw) * 0.18f);
  }
  g.orbit_yaw = WrapAngle(g.orbit_yaw - rx * 0.05f - mdx * 0.004f);
  g.orbit_pitch = std::clamp(g.orbit_pitch - ry * 0.03f + mdy * 0.003f, -0.5f, 1.2f);
  const float yaw = g.chase_yaw + g.orbit_yaw;
  constexpr float kDist = 150.0f;
  const Vec back{-std::sin(yaw) * std::cos(g.orbit_pitch) * kDist, std::sin(g.orbit_pitch) * kDist,
                 -std::cos(yaw) * std::cos(g.orbit_pitch) * kDist};
  uint32_t tile = LD32(base, t + kCamTile);
  if (tile == 0) return;
  float reach = 1.0f;
  {
    uint32_t probe = tile;
    if (!Walk(ctx, base, probe, eye.x, eye.z, eye.x + back.x, eye.z + back.z)) {
      float lo = 0.0f, hi = 1.0f;
      for (int k = 0; k < 7; ++k) {
        const float mid = (lo + hi) * 0.5f;
        probe = tile;
        if (Walk(ctx, base, probe, eye.x, eye.z, eye.x + back.x * mid, eye.z + back.z * mid))
          lo = mid;
        else
          hi = mid;
      }
      reach = std::max(0.0f, lo - 24.0f / kDist);
    }
  }
  Vec pos{eye.x + back.x * reach, eye.y + back.y * reach, eye.z + back.z * reach};
  uint32_t at = tile;
  Walk(ctx, base, at, eye.x, eye.z, pos.x, pos.z);
  pos.y = std::max(pos.y, FloorY(ctx, base, at, pos.x, pos.z) + 15.0f);
  g.pos = pos;
  g.look_at = eye;
  g.up = {0.0f, 1.0f, 0.0f};
  g.tile = at;
  g.cam_ok = true;
}

void FreeCameraStart(uint8_t* base, uint32_t t) {
  Vec from, dir;
  if (g.cam_ok && g.mode == kFree) {  // from the third-person camera
    from = g.pos;
    dir = {g.look_at.x - g.pos.x, g.look_at.y - g.pos.y, g.look_at.z - g.pos.z};
  } else {
    from = LoadVec(base, t + kCamPos);
    dir = LoadVec(base, t + kCamLook);
    g.tile = LD32(base, t + kCamTile);
  }
  const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
  if (len > 0.001f) {
    g.yaw = std::atan2(dir.x, dir.z);
    g.pitch = std::asin(std::clamp(dir.y / len, -1.0f, 1.0f));
  }
  g.pos = from;
}

void FreeCamera(PPCContext& ctx, uint8_t* base, float lx, float ly, float rx, float ry, float mdx, float mdy) {
  g.yaw = WrapAngle(g.yaw - rx * 0.045f - mdx * 0.003f);
  g.pitch = std::clamp(g.pitch + ry * 0.03f - mdy * 0.003f, -1.45f, 1.45f);
  const Vec dir{std::sin(g.yaw) * std::cos(g.pitch), std::sin(g.pitch), std::cos(g.yaw) * std::cos(g.pitch)};
  const Vec right{-std::cos(g.yaw), 0.0f, std::sin(g.yaw)};
  constexpr float kSpeed = 12.0f;  // units a frame at full stick
  Vec next{g.pos.x + (dir.x * ly + right.x * lx) * kSpeed, g.pos.y + dir.y * ly * kSpeed,
           g.pos.z + (dir.z * ly + right.z * lx) * kSpeed};
  // A move: clear of walls, with room left before the next one (the picture's
  // near side would cut into a wall at the camera).
  auto clear = [&](float x, float z) {
    const float dx = x - g.pos.x, dz = z - g.pos.z, len = std::sqrt(dx * dx + dz * dz);
    if (len < 0.001f) return false;
    constexpr float kRoom = 24.0f;
    uint32_t probe = g.tile;
    if (!Walk(ctx, base, probe, g.pos.x, g.pos.z, x + dx / len * kRoom, z + dz / len * kRoom)) return false;
    uint32_t tile = g.tile;
    if (!Walk(ctx, base, tile, g.pos.x, g.pos.z, x, z)) return false;
    g.tile = tile;
    return true;
  };
  if (g.tile != 0 && (next.x != g.pos.x || next.z != g.pos.z)) {
    if (clear(next.x, next.z)) {
    } else if (clear(next.x, g.pos.z)) {
      next.z = g.pos.z;  // slide along the wall
    } else if (clear(g.pos.x, next.z)) {
      next.x = g.pos.x;
    } else {
      next.x = g.pos.x;
      next.z = g.pos.z;
    }
  }
  if (g.tile == 0) return;
  const float floor = FloorY(ctx, base, g.tile, next.x, next.z);
  next.y = std::clamp(next.y, floor + 30.0f, floor + 700.0f);
  g.pos = next;
  g.look_at = {next.x + dir.x * 100.0f, next.y + dir.y * 100.0f, next.z + dir.z * 100.0f};
  g.up = {0.0f, 1.0f, 0.0f};
  g.cam_ok = true;
}

}  // namespace

namespace ge::coop {

void SpectateStageStart() {
  g = State{};
  g_mouse_dx = 0.f;
  g_mouse_dy = 0.f;
  std::lock_guard<std::mutex> lock(g_hint_mutex);
  g_hint_on = false;
}

void SpectateFrame(PPCContext& ctx, uint8_t* base) {
  const int me = LocalIndex(base);
  const uint32_t mine = Player(base, me);
  const uint32_t frame = LD32(base, kLevelFrame);
  const bool want = g_net && REXCVAR_GET(ge_coop_spectate) && mine != 0 && LD32(base, mine + kDead) != 0 &&
                    OutOfRespawns(me) && LD32(base, kCameraMode) == 4 && !CoopMissionEnded() &&
                    NetMissionResult() == 0;
  if (!want) {
    if (g.active) Stop(base, mine != 0 && LD32(base, mine + kDead) == 0 ? "back in play" : "the mission's end");
    if (mine == 0 || LD32(base, mine + kDead) == 0) g.dead_since = 0;
    g.me = me;
    return;
  }
  g.me = me;
  if (g.dead_since == 0 || g.dead_since > frame) g.dead_since = frame;
  if (frame - g.dead_since < kStartDelay) return;

  // The teammate watched: the first living one, the next one some time after
  // the one watched goes down.
  if (!g.active) {
    g.target = NextTarget(base, me, 1);
    if (g.target < 0) return;
    g.active = true;
    g.mode = kFirst;
    Log(" (out of respawns)");
  }
  const uint32_t watched = Player(base, g.target);
  if (!Alive(base, watched)) {
    if (g.target_down_since == 0 || g.target_down_since > frame) g.target_down_since = frame;
    if (frame - g.target_down_since >= kTargetDownDelay || watched == 0) {
      const int next = NextTarget(base, g.target, 1);
      if (next < 0) {
        Stop(base, "no teammate left");
        g.dead_since = frame;  // not again until one is back
        return;
      }
      g.target = next;
      g.target_down_since = 0;
      g.chase_ok = false;
      Log(" (the last one went down)");
    }
  } else {
    g.target_down_since = 0;
  }

  // Input: this Bond's controller (sub_820CA110: a player's controller).
  int ctrl;
  {
    GuestFrame call(ctx);
    ctx.r3.u64 = uint32_t(me);
    sub_820CA110(ctx, base);
    ctrl = ctx.r3.s32;
  }
  if (ctrl < 0 || ctrl > 3) ctrl = 0;
  const uint32_t held = LD32(base, kPad + 128 + 4 * ctrl);
  const bool paused = LD32(base, mine + kMpPaused) != 0;
  if (!g.input_armed) {
    g.input_armed = (held & (kBtnA | kBtnFire | kBtnAim | kBtnLeft | kBtnRight)) == 0;
    g.held_prev = held;
  }
  const uint32_t pressed = g.input_armed && !paused ? held & ~g.held_prev : 0;
  g.held_prev = held;
  auto stick = [&](uint32_t off) {
    const float v = LDF(base, kPad + off + 4 * ctrl) / 80.0f;
    return paused || std::fabs(v) < 0.12f ? 0.0f : std::clamp(v, -1.0f, 1.0f);
  };
  const float lx = stick(0), ly = stick(16), rx = stick(64), ry = stick(80);
  const float mdx = g_mouse_dx.exchange(0.f), mdy = g_mouse_dy.exchange(0.f);

  if (pressed & (kBtnFire | kBtnRight)) {
    const int next = NextTarget(base, g.target, 1);
    if (next >= 0 && next != g.target) {
      g.target = next;
      g.chase_ok = false;
      Log("");
    }
  } else if (pressed & (kBtnAim | kBtnLeft)) {
    const int next = NextTarget(base, g.target, -1);
    if (next >= 0 && next != g.target) {
      g.target = next;
      g.chase_ok = false;
      Log("");
    }
  }
  const uint32_t t = Player(base, g.target);
  if (pressed & kBtnA) {
    const Mode was = g.mode;
    g.mode = Mode((g.mode + 1) % 3);
    if (g.mode == kThird) {
      g.chase_ok = false;
      g.orbit_yaw = 0.0f;
      g.orbit_pitch = 0.22f;
    }
    if (g.mode == kFree) {
      g.mode = kFree;
      if (was != kThird) g.cam_ok = false;
      FreeCameraStart(base, t);
    }
    Log("");
  }

  // This Bond's external camera for the next frame's views.
  g.cam_ok = g.cam_ok && g.mode == kFree;
  if (g.mode == kThird) {
    ChaseCamera(ctx, base, t, rx, ry, mdx, mdy);
  } else if (g.mode == kFree) {
    FreeCamera(ctx, base, lx, ly, rx, ry, mdx, mdy);
  } else if (!OwnViewMode()) {
    g.pos = LoadVec(base, t + kCamPos);
    const Vec look = LoadVec(base, t + kCamLook);
    g.look_at = {g.pos.x + look.x * 100.0f, g.pos.y + look.y * 100.0f, g.pos.z + look.z * 100.0f};
    g.up = LoadVec(base, t + kCamUp);
    g.tile = LD32(base, t + kCamTile);
    g.cam_ok = g.tile != 0;
  }
  SetHint(base);
}

// After a player's bondview tick (sub_820BDC80): this Bond's external camera.
void SpectateCamera(PPCContext& ctx, uint8_t* base) {
  if (!ExternalMode() || !g.cam_ok || g.tile == 0) return;
  const uint32_t mine = Player(base, g.me);
  if (mine == 0 || LD32(base, kCurrentPlayer) != mine) return;
  GuestFrame frame(ctx);
  StoreVec(base, frame.args, g.pos);
  StoreVec(base, frame.args + 16, g.look_at);
  StoreVec(base, frame.args + 32, g.up);
  ctx.r3.u64 = frame.args;       // position
  ctx.r4.u64 = frame.args + 16;  // the point looked at
  ctx.r5.u64 = frame.args + 32;  // up
  ctx.r6.u64 = g.tile;           // the floor tile the walk starts from
  ctx.r7.u64 = frame.args;       // ... and its point: the camera's own
  sub_820B00A8(ctx, base);
  ST32(base, mine + kCamMode, 1);
}

bool SpectateIsMe(uint8_t* base, uint32_t player) { return g.active && player != 0 && player == Player(base, g.me); }

// The death handler (sub_820BF968) for this Bond: as without the external
// camera, and no red screen.
void SpectateDeathBegin(uint8_t* base, uint32_t player, bool& restore) {
  restore = SpectateIsMe(base, player) && LD32(base, player + kCamMode) == 1;
  if (restore) ST32(base, player + kCamMode, 0);
}
void SpectateDeathEnd(uint8_t* base, uint32_t player, bool restore) {
  if (SpectateIsMe(base, player)) {  // the screen's colour of a living Bond
    for (uint32_t k = 0; k < 3; ++k) ST32(base, player + kTint + 4 * k, 255);
    STF(base, player + kTint + 12, 0.0f);
    ST32(base, player + kTint + 16, 0xFFFFFFFFu);
    ST32(base, player + kTint + 20, 0xFFFFFFFFu);
    for (uint32_t k = 0; k < 6; ++k) ST32(base, player + kTint + 24 + 4 * k, 255);
    STF(base, player + kTint + 48, 0.0f);
    STF(base, player + kTint + 52, 0.0f);
  }
  if (restore) ST32(base, player + kCamMode, 1);
}

// A view turn of the frame's loops begins (after the player is picked, before
// its view is placed): drop its draws? First person swaps the places on screen
// of this Bond's view and the teammate's for the turn.
bool SpectateHideView(uint8_t* base, uint32_t player, bool hidden) {
  if (g.turn_player != 0) {  // a turn that did not reach its end
    EndTurn(base);
  }
  if (!g.active || !OwnViewMode()) return hidden;
  const uint32_t mine = Player(base, g.me), t = Player(base, g.target);
  if (mine != 0 && t != 0 && (player == mine || player == t)) {
    const uint32_t other = player == mine ? t : mine;
    std::memcpy(g.turn_saved, base + player + kViewRect, 8);
    std::memcpy(base + player + kViewRect, base + other + kViewRect, 8);
    for (uint32_t k = 0; k < 4; ++k) {
      std::memcpy(g.turn_aim[k], base + player + kAimPoint[k], 4);
      const uint32_t at = 4 + 2 * (k & 1);  // the view's x or y on screen, big endian halves
      const int moved = int16_t(base[player + kViewRect + at] << 8 | base[player + kViewRect + at + 1]) -
                        int16_t(g.turn_saved[at] << 8 | g.turn_saved[at + 1]);
      STF(base, player + kAimPoint[k], LDF(base, player + kAimPoint[k]) + float(moved));
    }
    g.turn_player = player;
  }
  return player != t;
}
void SpectateTurnEnd(uint8_t* base) {
  if (g.turn_player == 0) return;
  EndTurn(base);
}

int SpectateShownPlayer(uint8_t* base) {
  (void)base;
  return g.active && OwnViewMode() ? g.target : -1;
}

// chrTick (r3 the prop) on `cur`'s turn: skip it? Guards tick on the shown
// view's turn only (guard_once); the external camera at a teammate's eyes
// leaves the teammate's body out.
bool SpectateSkipChrTick(uint8_t* base, uint32_t cur, uint32_t prop, bool guard_once) {
  const bool shown = g.active && OwnViewMode() ? cur == Player(base, g.target) : IsLocal(base, cur);
  if (guard_once && !shown) return true;
  if (g.active && g.mode == kFirst && !OwnViewMode() && cur == Player(base, g.me)) {
    const uint32_t t = Player(base, g.target);
    if (t != 0 && prop == LD32(base, t + kBondProp)) return true;
  }
  return false;
}

// Sounds (sub_821445C0 takes the listeners from the players with a view):
// heard where the camera is.
void SpectateListenerBegin(uint8_t* base) {
  g.listener_swapped = g.listener_moved = false;
  if (!g.active) return;
  const uint32_t mine = Player(base, g.me), t = Player(base, g.target);
  if (mine == 0) return;
  if (OwnViewMode()) {
    if (t == 0) return;
    g.saved_view_me = LD32(base, mine + kViewport);
    g.saved_view_target = LD32(base, t + kViewport);
    ST32(base, mine + kViewport, g.saved_view_target);
    ST32(base, t + kViewport, g.saved_view_me);
    g.listener_swapped = true;
  } else if (g.cam_ok) {
    for (uint32_t k = 0; k < 9; ++k) g.saved_cam[k] = LD32(base, mine + kCamPos + 4 * k);
    Vec look{g.look_at.x - g.pos.x, g.look_at.y - g.pos.y, g.look_at.z - g.pos.z};
    const float len = std::sqrt(look.x * look.x + look.y * look.y + look.z * look.z);
    if (len > 0.001f) look = {look.x / len, look.y / len, look.z / len};
    StoreVec(base, mine + kCamPos, g.pos);
    StoreVec(base, mine + kCamLook, look);
    StoreVec(base, mine + kCamUp, g.up);
    g.listener_moved = true;
  }
}
void SpectateListenerEnd(uint8_t* base) {
  const uint32_t mine = Player(base, g.me), t = Player(base, g.target);
  if (g.listener_swapped && mine != 0 && t != 0) {
    ST32(base, mine + kViewport, g.saved_view_me);
    ST32(base, t + kViewport, g.saved_view_target);
  }
  if (g.listener_moved && mine != 0)
    for (uint32_t k = 0; k < 9; ++k) ST32(base, mine + kCamPos + 4 * k, g.saved_cam[k]);
  g.listener_swapped = g.listener_moved = false;
}

// The mouse (ge_mouse_camera): it turns the camera behind a teammate and the
// free camera.
bool SpectateMouse(float dx, float dy) {
  if (!g.active || g.mode == kFirst) return false;
  g_mouse_dx = g_mouse_dx.load() + dx;
  g_mouse_dy = g_mouse_dy.load() + dy;
  return true;
}

// The line drawn over the picture (ge_postfx.cpp), from the UI thread.
bool SpectateHint(std::string& title, std::string& line) {
  std::lock_guard<std::mutex> lock(g_hint_mutex);
  if (!g_hint_on) return false;
  title = g_hint_title;
  line = g_hint_line;
  return true;
}

}  // namespace ge::coop

// The bondview tick of the current player (sub_820BDC80, from sub_8209F170
// with its controller's sticks and buttons; the intro's camera runs in it).
extern "C" REX_FUNC(sub_820BDC80) {
  ge::coop::IntroTick intro;
  ge::coop::TankTick tank;
  if (ge::coop::g_net) {
    ge::coop::IntroTickBegin(ctx, base, intro);
    ge::coop::TankTickBegin(base, tank);
  }
  __imp__sub_820BDC80(ctx, base);
  if (ge::coop::g_net) {
    ge::coop::TankTickEnd(base, tank);
    ge::coop::TankLocalAfterTick(ctx, base);
    ge::coop::IntroTickEnd(base, intro);
    ge::coop::SpectateCamera(ctx, base);
  }
}

// The death handler and screen effects of the current player (sub_820BF968,
// the frame's overlay loop).
extern "C" REX_FUNC(sub_820BF968) {
  const uint32_t cur = LD32(base, kCurrentPlayer);
  bool restore = false;
  if (ge::coop::g_net) ge::coop::SpectateDeathBegin(base, cur, restore);
  __imp__sub_820BF968(ctx, base);
  if (ge::coop::g_net) ge::coop::SpectateDeathEnd(base, cur, restore);
}

// The multiplayer overlay of the current player (sub_8213C680: the radar, the
// death screen's "press start" box): left out while this Bond spectates.
extern "C" REX_FUNC(sub_8213C680) {
  if (LD32(base, 0x830878DCu) != 11) ge::coop::ScoreDeathLine(ctx, base);
  // The match's menu (Back, Tab): kills and deaths, also for one who watches.
  if (LD32(base, 0x830878DCu) != 11 && ge::coop::ScoreTable(ctx, base)) return;
  if (ge::coop::g_net && ge::coop::SpectateIsMe(base, LD32(base, kCurrentPlayer))) return;
  // The match's scores (always 0 in a mission) for the second before the
  // report comes up: a solo mission has no such screen (2026-12-23).
  if (ge::coop::g_net && LD32(base, 0x830878DCu) == 11 && ge::coop::DebriefComing()) return;
  if (ge::coop::ScoreTable(ctx, base)) return;  // the match is over without a report
  __imp__sub_8213C680(ctx, base);
}

namespace ge { void RepeatDoorSounds(PPCContext& ctx, uint8_t* base); }  // ge_door_sounds.cpp
namespace ge::music {  // ge_custom_music.cpp
void SoundsBegin(PPCContext& ctx, uint8_t* base);
void SoundsEnd(uint8_t* base);
}

// The sound listeners (sub_821445C0).
extern "C" REX_FUNC(sub_821445C0) {
  ge::RepeatDoorSounds(ctx, base);
  if (ge::coop::g_net) ge::coop::SpectateListenerBegin(base);
  ge::music::SoundsBegin(ctx, base);
  __imp__sub_821445C0(ctx, base);
  ge::music::SoundsEnd(base);
  if (ge::coop::g_net) ge::coop::SpectateListenerEnd(base);
}
