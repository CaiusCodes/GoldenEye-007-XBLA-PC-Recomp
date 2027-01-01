// ge_cradle_heli.cpp
//
// Cradle's helicopter in the closing cutscene (issue #51), the only place the
// game uses this model (header 0x824EBC40). The N64 game is the reference.
//
//  - Remastered rotors: both modes place the two rotor hubs with the same joint
//    positions, which are the N64 model's. The remastered helicopter has another
//    shape, so its rotors stood away from their masts. The joints now follow the
//    mode, with the positions measured on the remastered model.
//  - Remastered windows: solid, a picture of the sky; see-through now, so that
//    the pilot shows.
//  - Classic: the cabin's inside faces, the back of the rotor discs, and the
//    windows. Rare's conversion culls the back faces of every part and draws the
//    windows solid; the N64 model draws them two-sided and see-through.
//  - The pilot: on the N64 the helicopter model holds a seated figure, Natalya
//    in her Jungle fatigues with her hands on the controls. The XBLA models have
//    an empty cockpit. Here the game's own Natalya (body 79, "spicebond", from
//    the player's files) is drawn in the seat in the N64 figure's pose: a model
//    only, not a character, so nothing in the level can see, hit or move her.
// (The remastered rotor blades themselves needed layered textures in the native
// renderer: volume_slot in ge_native_gpu.cpp.)

#include <cstdint>
#include <cstring>
#include <unordered_map>

#include "ge_guest_memory.h"
#include "ge_init.h"  // PPCContext + generated function decls
#include <rex/hook.h>
#include <rex/logging/api.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

namespace ge {
bool DrawPlastique(PPCContext& ctx, uint8_t* base);      // ge_plastique.cpp
void PrepareSatellite(uint8_t* base, uint32_t model);  // ge_satellite.cpp
void PrepareTitleLogo(uint8_t* base, uint32_t model);  // ge_title_logo.cpp
bool LiftHeldGun(uint8_t* base, uint32_t model, float (&kept)[8][3], uint32_t& count);  // ge_held_guns.cpp
void PutHeldGunBack(uint8_t* base, uint32_t model, const float (&kept)[8][3], uint32_t count);
}

namespace {

constexpr uint32_t kClassicFlag = 0x82F0DF11u;  // byte: 1 = classic graphics
constexpr uint32_t kDevicePtr = 0x8309342Cu;    // the D3D device
constexpr uint32_t kHeliHeader = 0x824EBC40u;   // ModelFileHeader of prop "helicopter"
constexpr uint32_t kHeaderClassicRes = 32u;     // the header's two rendergraph resources
constexpr uint32_t kHeaderNewRes = 40u;
constexpr uint32_t kModelHeader = 8u;           // model instance
constexpr uint32_t kModelMatrices = 12u;

uint32_t LD32(const uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
void ST32(uint8_t* b, uint32_t ga, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(b + ga, &v, 4);
}
uint16_t LD16(const uint8_t* b, uint32_t ga) { return uint16_t(b[ga] << 8 | b[ga + 1]); }
float LDF32(const uint8_t* b, uint32_t ga) {
  const uint32_t v = LD32(b, ga);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void STF32(uint8_t* b, uint32_t ga, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  ST32(b, ga, v);
}

bool IsHeli(const uint8_t* base, uint32_t model) {
  return model && LD32(base, model + kModelHeader) == kHeliHeader;
}

// --- rotor hubs -------------------------------------------------------------

struct Hub {
  uint32_t joint;       // the model node's position (three floats)
  uint32_t classic[3];  // the game's own, bit for bit: 0.05, 1109.1, 22.7 and 97.5, 1103.9, -4071.7
  float remastered[3];
};
constexpr Hub kHubs[] = {
    {0x824DD674u, {0x3D45425Fu, 0x448AA37Eu, 0x41B5F090u}, {16.9975f, 897.195f, 838.37f}},   // main
    {0x824DD688u, {0x42C30000u, 0x4489FE55u, 0xC57E7B2Eu}, {97.5f, 378.95f, -2521.545f}},  // tail
};

void PlaceHubs(uint8_t* base) {
  const bool classic = base[kClassicFlag] != 0;
  for (const Hub& h : kHubs)
    for (uint32_t i = 0; i < 3; ++i) {
      if (classic) ST32(base, h.joint + 4 * i, h.classic[i]);
      else STF32(base, h.joint + 4 * i, h.remastered[i]);
    }
}

// --- classic model ----------------------------------------------------------

// Its rendergraph is a list of ops: 16-bit size, op, 0, then the arguments.
// 0C = render state (offset, value); 0D = render state from the model's
// parameters; 2D = texture (its number at +12); 06 = shader arguments, which these
// parts look the same without (that is where the new states go); 01 = draw
// indexed; 2E = vertex buffer.
void FixClassic(uint8_t* base) {
  constexpr uint32_t kSetState = 0x000C0C00u, kCull = 0x38u;
  static uint32_t patched = 0;  // the cull op of the model loaded now
  const uint32_t res = LD32(base, kHeliHeader + kHeaderClassicRes);
  const uint32_t rg = res ? LD32(base, res + 8) : 0;
  const uint32_t hdr = rg ? LD32(base, rg + 0xEC) : 0;
  const uint32_t start = hdr ? LD32(base, hdr) : 0;
  const uint32_t end = hdr ? LD32(base, hdr + 4) : 0;
  if (!start || end <= start || end - start > 0x10000) return;
  if (patched >= start && patched < end && LD32(base, patched) == kSetState && LD32(base, patched + 4) == kCull) return;

  uint32_t cull = 0, material[7] = {}, vbd = 0;
  std::unordered_map<uint32_t, uint32_t> verts;  // vertex -> texture, windows (5) and blades (6)
  auto view = [](uint32_t a) { return a >= 0xE0000000u ? a + ge::E0HostOffset() : a; };
  uint32_t tex = ~0u;
  bool first_vb = true;
  for (uint32_t p = start; p + 4 <= end;) {
    const uint32_t size = LD32(base, p) >> 16;
    const uint8_t op = base[p + 2];
    if (size < 4 || base[p + 3] != 0) return;
    if (op == 0x1D) break;
    if (op == 0x0D && size == 12 && LD32(base, p + 4) == kCull && !cull) cull = p;
    if (op == 0x2E && size >= 12) {
      if (!vbd) vbd = LD32(base, p + 8);
      else if (LD32(base, p + 8) != vbd) first_vb = false;
    }
    if (op == 0x2D && size == 20) {
      tex = LD32(base, p + 12);
      const uint32_t next = p + size;
      if (tex >= 4 && tex <= 6 && !material[tex] && next + 28 <= end && LD32(base, next) == 0x001C0600u)
        material[tex] = next;
    }
    if (op == 0x01 && size >= 16 && first_vb && (tex == 5 || tex == 6)) {
      const uint32_t count = LD32(base, p + 8), ibd = LD32(base, p + 12);
      const uint32_t ia = ibd ? view(LD32(base, ibd + 0x18) & ~1u) : 0;
      if (ia >= 0xA0000000u && count < 0x10000)
        for (uint32_t i = 0; i < count; ++i) verts[LD16(base, ia + 2 * i)] = tex;
    }
    p += size;
  }
  const uint32_t stride = vbd ? LD32(base, vbd) : 0, va = vbd ? view(LD32(base, vbd + 8) & ~3u) : 0;
  const uint32_t vsize = vbd ? LD32(base, vbd + 12) : 0;
  if (!cull || !material[4] || !material[5] || !material[6] || stride < 32 || va < 0xA0000000u || verts.empty()) {
    static bool warned = false;
    if (!warned) REXKRNL_WARN("GEHELI classic helicopter model not as expected; left as it is");
    warned = true;
    return;
  }
  // Two render states in the place of a 28-byte material op.
  auto states = [&](uint32_t p, uint32_t reg_a, uint32_t a, uint32_t reg_b, uint32_t b) {
    ST32(base, p, kSetState); ST32(base, p + 4, reg_a); ST32(base, p + 8, a);
    ST32(base, p + 12, 0x00100C00u); ST32(base, p + 16, reg_b); ST32(base, p + 20, b); ST32(base, p + 24, 0);
  };
  constexpr uint32_t kBlend = 0x3Cu, kSrc = 0x48u, kDst = 0x4Cu, kZero = 0, kOne = 1, kInvSrcColor = 5;
  states(material[4], kSrc, kOne, kDst, kInvSrcColor);   // the windows come next: tinted glass
  states(material[5], kBlend, 1, kBlend, 1);
  states(material[6], kSrc, kZero, kDst, kInvSrcColor);  // the blades: darken what is behind them
  for (const auto& [v, t] : verts) {
    const uint32_t colour = va + stride * v + 28;
    if (stride * (v + 1) > vsize) continue;
    if (t == 5) base[colour] = 0x7F;
    else ST32(base, colour, 0x7F7F7F7Fu);
  }
  ST32(base, cull, kSetState); ST32(base, cull + 4, kCull); ST32(base, cull + 8, 0);  // cull none
  patched = cull;
  REXKRNL_INFO("GEHELI classic helicopter: two-sided cabin and rotors, see-through windows (#51)");
}

// --- remastered model -------------------------------------------------------

// The windows are the draws with texture 2: opaque, a picture of the sky mapped
// by the surface's direction. Their pixel shader's alpha is c12.w (op 06, 1.0),
// so a lower one and blending on around those draws make them glass. The hull's
// back faces are culled, so its far side would be missing behind clear windows:
// draw both of the hull's faces.
void FixRemastered(uint8_t* base) {
  constexpr float kGlass = 0.35f;  // how much of the sky picture is left
  constexpr uint32_t kCave = 3 * 12 + 16 + 8 + 16 + 12 + 8;
  static uint32_t cave = 0, patched = 0;
  const uint32_t res = LD32(base, kHeliHeader + kHeaderNewRes);
  const uint32_t rg = res ? LD32(base, res + 8) : 0;
  const uint32_t hdr = rg ? LD32(base, rg + 0xEC) : 0;
  const uint32_t start = hdr ? LD32(base, hdr) : 0;
  const uint32_t end = hdr ? LD32(base, hdr + 4) : 0;
  if (!start || end <= start || end - start > 0x10000) return;
  if (cave && patched >= start && patched < end && LD32(base, patched) == 0x00081900u && LD32(base, patched + 4) == cave) return;

  uint32_t glass_at[3] = {}, first = 0, last = 0, draws = 0, hull = 0, tex = ~0u, found = 0;
  for (uint32_t p = start; p + 4 <= end;) {
    const uint32_t size = LD32(base, p) >> 16;
    const uint8_t op = base[p + 2];
    if (size < 4 || base[p + 3] != 0) return;
    if (op == 0x1D) break;
    if (op == 0x0D && size == 12 && LD32(base, p + 4) == 0x38u && !hull) hull = p;
    if (op == 0x2D) tex = LD32(base, p + (size == 28 && LD32(base, p + 12) == 0x1B ? 20 : 12));
    if (tex == 2 && op == 0x06 && size == 28 && LD32(base, p + 8) == 0x000C0001u && found < 3) glass_at[found++] = p + 24;
    if (tex == 2 && op == 0x01 && size == 16) {
      if (!first) first = p;
      last = p;
      ++draws;
    }
    p += size;
  }
  if (draws < 2 || last - first != (draws - 1) * 16 || found != 3 || !hull || hull > first) {
    static bool warned = false;
    if (!warned) REXKRNL_WARN("GEHELI remastered helicopter model not as expected; left as it is ({} {} {:X} {:X})", found, draws, first, hull);
    warned = true;
    return;
  }
  if (!cave) cave = rex::system::kernel_state()->memory()->SystemHeapAlloc(kCave);
  if (!cave) return;
  uint32_t w = cave;
  auto state = [&](uint32_t reg, uint32_t v) { ST32(base, w, 0x000C0C00u); ST32(base, w + 4, reg); ST32(base, w + 8, v); w += 12; };
  auto jump = [&](uint32_t at, uint32_t to) { ST32(base, at, 0x00081900u); ST32(base, at + 4, to); };
  // Both ends of the run of draws move out of line, with the states around them.
  state(0x48, 6);  // SRCALPHA
  state(0x4C, 7);  // INVSRCALPHA
  state(0x3C, 1);  // blending on
  std::memcpy(base + w, base + first, 16); w += 16;
  jump(w, first + 16); w += 8;
  const uint32_t tail = w;
  std::memcpy(base + w, base + last, 16); w += 16;
  state(0x3C, 0);
  jump(w, last + 16);
  jump(first, cave); jump(first + 8, cave);  // (both halves of the 16 bytes: the list stays walkable)
  jump(last, tail); jump(last + 8, tail);
  for (uint32_t a : glass_at) STF32(base, a, kGlass);
  ST32(base, hull, 0x000C0C00u); ST32(base, hull + 8, 0);
  patched = first;
  REXKRNL_INFO("GEHELI remastered helicopter: see-through windows, {} parts (#51)", draws);
}

// --- the pilot --------------------------------------------------------------

constexpr int32_t kPilotBody = 79;              // "spicebond": Natalya in Jungle, head included
constexpr uint32_t kPilotHeader = 0x825CFC60u;
constexpr uint32_t kPilotJoints = 21;
constexpr uint32_t kCharFolder = 0x82003680u;   // "char", as the game passes it when it loads a body

// The N64 pilot's joints, measured on the N64 helicopter, in its units: where
// each joint is and where its x, y and z axes point (the elbows and knees half
// way between the limbs they join, as the game's animations have them; the
// thighs a little short, as the figure's are).
struct Joint { float pos[3], axis[3][3]; };
constexpr Joint kPose[kPilotJoints] = {
    {{188.8f, 10.5f, 1978.3f}, {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}},  // head
    {{189.6f, -162.6f, 1978.4f}, {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}},  // chest
    {{238.4f, -40.1f, 1971.9f}, {{-0.3251f, -0.7057f, 0.6295f}, {0.9098f, -0.4149f, 0.0047f}, {0.2579f, 0.5743f, 0.7770f}}},  // left shoulder
    {{140.5f, -41.6f, 1980.5f}, {{-0.2746f, 0.7273f, -0.6290f}, {-0.9351f, -0.3544f, -0.0016f}, {-0.2240f, 0.5877f, 0.7774f}}},  // right shoulder
    {{189.1f, -180.0f, 1978.2f}, {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}},  // root
    {{189.1f, -180.0f, 1978.2f}, {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}},  // hips
    {{228.4f, -119.1f, 2032.7f}, {{-0.1389f, -0.3158f, 0.9386f}, {0.9121f, -0.4100f, -0.0030f}, {0.3858f, 0.8557f, 0.3450f}}},  // left forearm
    {{221.0f, -149.7f, 2121.4f}, {{-0.1522f, -0.3261f, 0.9330f}, {0.9069f, -0.4212f, 0.0007f}, {0.3928f, 0.8463f, 0.3599f}}},  // left hand
    {{228.4f, -119.1f, 2032.7f}, {{-0.2406f, -0.5298f, 0.8133f}, {0.9112f, -0.4120f, 0.0012f}, {0.3344f, 0.7413f, 0.5819f}}},  // left elbow
    {{145.8f, -122.7f, 2038.7f}, {{-0.1360f, 0.3259f, -0.9356f}, {-0.9337f, -0.3578f, 0.0110f}, {-0.3311f, 0.8751f, 0.3530f}}},  // right forearm
    {{153.1f, -155.7f, 2125.9f}, {{-0.1244f, 0.3317f, -0.9352f}, {-0.9330f, -0.3600f, -0.0035f}, {-0.3378f, 0.8720f, 0.3542f}}},  // right hand
    {{145.8f, -122.7f, 2038.7f}, {{-0.2124f, 0.5458f, -0.8106f}, {-0.9341f, -0.3569f, 0.0045f}, {-0.2868f, 0.7581f, 0.5856f}}},  // right elbow
    {{189.6f, -162.6f, 1978.4f}, {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}},  // chest
    {{157.3f, -215.7f, 1978.2f}, {{-0.0199f, 0.4286f, -0.8082f}, {-0.9998f, -0.0102f, 0.0192f}, {0.0f, 0.8835f, 0.4685f}}},  // right thigh
    {{160.3f, -280.4f, 2100.2f}, {{-0.0001f, 0.9998f, -0.0210f}, {-0.9999f, 0.0001f, 0.0130f}, {0.0130f, 0.0210f, 0.9997f}}},  // right shin
    {{162.2f, -443.1f, 2103.5f}, {{-0.0001f, 0.9998f, -0.0210f}, {-0.9999f, 0.0001f, 0.0130f}, {0.0130f, 0.0210f, 0.9997f}}},  // right foot
    {{160.3f, -280.4f, 2100.2f}, {{-0.0127f, 0.8514f, -0.5244f}, {-0.9999f, -0.0059f, 0.0147f}, {0.0094f, 0.5245f, 0.8514f}}},  // right knee
    {{223.3f, -214.9f, 1978.2f}, {{-0.0214f, -0.4053f, 0.8200f}, {0.9997f, -0.0104f, 0.0210f}, {0.0f, 0.8965f, 0.4431f}}},  // left thigh
    {{220.1f, -275.4f, 2100.6f}, {{-0.0110f, -0.9998f, 0.0160f}, {0.9999f, -0.0110f, -0.0009f}, {0.0011f, 0.0160f, 0.9999f}}},  // left shin
    {{217.5f, -442.7f, 2103.4f}, {{-0.0110f, -0.9998f, 0.0160f}, {0.9999f, -0.0110f, -0.0009f}, {0.0011f, 0.0160f, 0.9999f}}},  // left foot
    {{220.1f, -275.4f, 2100.6f}, {{-0.0171f, -0.8451f, 0.5344f}, {0.9999f, -0.0138f, 0.0101f}, {-0.0012f, 0.5345f, 0.8452f}}},  // left knee
};
constexpr float kPilotScale = 0.3637f;
// Where she sits from there. The N64 figure's face and hands touch the windscreen;
// a little further back they don't, and higher up she can be seen over the doors.
constexpr float kSeatClassic[3] = {0.0f, 60.0f, -90.0f};
constexpr float kSeatRemastered[3] = {0.0f, 60.0f, -110.0f};

uint32_t g_pilot = 0;           // her model instance, made at the first draw of a mission
bool g_pilot_tried = false;

// Runs game code on the guest thread from inside a hook: room for `bytes` below
// the stack, and every register put back afterwards.
struct Frame {
  PPCContext& ctx;
  const PPCContext saved;
  uint32_t area;
  Frame(PPCContext& c, uint32_t bytes) : ctx(c), saved(c), area((c.r1.u32 - bytes - 0x100u) & ~15u) {
    c.r1.u64 = area - 0x200u;
  }
  ~Frame() { ctx = saved; }
  Frame(const Frame&) = delete;
  Frame& operator=(const Frame&) = delete;
};

void DrawPilot(PPCContext& ctx, uint8_t* base) {
  uint32_t heli = LD32(base, ctx.r3.u32 + kModelMatrices);
  if (!heli) return;
  heli += 64;  // the hull's own matrix: 0 is only where the model stands, 1 tilts with its flight
  const bool classic = base[kClassicFlag] != 0;
  const uint32_t res = LD32(base, kPilotHeader + (classic ? kHeaderClassicRes : kHeaderNewRes));
  if (!res) return;
  // Replaying the mission keeps the files loaded, but clears the models.
  if (g_pilot && LD32(base, g_pilot + kModelHeader) != kPilotHeader) {
    g_pilot = 0;
    g_pilot_tried = false;
  }
  if (!g_pilot) {
    if (g_pilot_tried) return;
    g_pilot_tried = true;
    Frame frame(ctx, 0);
    ctx.r3.s64 = kPilotBody;
    ctx.r4.s64 = -1;  // no separate head
    ctx.r5.u64 = 0;
    sub_821360F0(ctx, base);  // a new character model
    g_pilot = ctx.r3.u32;
    REXKRNL_INFO("GEHELI pilot model {:08X}", g_pilot);
    if (!g_pilot) return;
  }

  // Her joints, by the hull's matrix (rows: the images of its axes, then its place).
  float h[4][3];
  for (uint32_t r = 0; r < 4; ++r)
    for (uint32_t c = 0; c < 3; ++c) h[r][c] = LDF32(base, heli + 16 * r + 4 * c);
  Frame frame(ctx, 64 * kPilotJoints);
  const float* seat = classic ? kSeatClassic : kSeatRemastered;
  for (uint32_t j = 0; j < kPilotJoints; ++j) {
    const uint32_t m = frame.area + 64 * j;
    for (uint32_t r = 0; r < 4; ++r) {
      float v[3];
      for (uint32_t c = 0; c < 3; ++c) v[c] = r < 3 ? kPose[j].axis[r][c] * kPilotScale : kPose[j].pos[c] + seat[c];
      for (uint32_t c = 0; c < 3; ++c)
        STF32(base, m + 16 * r + 4 * c, v[0] * h[0][c] + v[1] * h[1][c] + v[2] * h[2][c] + (r < 3 ? 0.0f : h[3][c]));
      STF32(base, m + 16 * r + 12, r < 3 ? 0.0f : 1.0f);
    }
  }
  const uint32_t old = LD32(base, g_pilot + kModelMatrices);
  ST32(base, g_pilot + kModelMatrices, frame.area);
  const uint32_t pass = ctx.r4.u32, alpha = ctx.r5.u32;
  for (uint32_t part : {0x82002F20u, 0x82002F10u}) {  // "SW_allhead", "CP_HEADCHILD": as the game draws a character
    ctx.r3.u64 = res;
    ctx.r4.u64 = part;
    ctx.r5.u64 = 0;
    sub_8209D4E8(ctx, base);
  }
  ctx.r3.u64 = g_pilot;
  ctx.r4.u64 = pass;
  ctx.r5.s64 = int32_t(alpha);
  ctx.r6.u64 = 1;
  ctx.r7.u64 = 0;
  ctx.r8.u64 = 0;
  ctx.r9.u64 = 0x40;  // a character's draw flags, without its shadow (0x10)
  __imp__sub_8209AB98(ctx, base);
  ST32(base, g_pilot + kModelMatrices, old);
}

}  // namespace

// Loads a model's files (header, name, folder, ...), once per stage: with the
// helicopter, the pilot's too, so the cutscene doesn't stop for them.
extern "C" REX_FUNC(sub_8211DB38) {
  const bool heli = ctx.r3.u32 == kHeliHeader;
  __imp__sub_8211DB38(ctx, base);
  if (!heli) return;
  g_pilot = 0;
  g_pilot_tried = false;
  Frame frame(ctx, 0);
  ctx.r3.s64 = kPilotBody;
  ctx.r4.u64 = kCharFolder;
  sub_82135EA8(ctx, base);
}

// Works out a model's joint matrices (render data, model).
extern "C" REX_FUNC(sub_8211D328) {
  if (IsHeli(base, ctx.r4.u32)) PlaceHubs(base);
  __imp__sub_8211D328(ctx, base);
}

// Draws a model (model, pass, alpha, ...).
extern "C" REX_FUNC(sub_8209AB98) {
  if (ge::DrawPlastique(ctx, base)) return;
  ge::PrepareSatellite(base, ctx.r3.u32);
  ge::PrepareTitleLogo(base, ctx.r3.u32);
  if (IsHeli(base, ctx.r3.u32)) {
    if (base[kClassicFlag]) FixClassic(base);
    else FixRemastered(base);
    DrawPilot(ctx, base);  // before the helicopter: its glass blends over her
    __imp__sub_8209AB98(ctx, base);
    if (!base[kClassicFlag]) return;
    // Back to the game's usual blend factors: models set blending on or off for
    // themselves, but not always the factors, so the blades' would carry over.
    Frame frame(ctx, 0);
    const uint32_t device = LD32(base, kDevicePtr);
    ctx.r3.u64 = device;
    ctx.r4.u64 = 6;  // SRCALPHA
    sub_82193108(ctx, base);
    ctx.r3.u64 = device;
    ctx.r4.u64 = 7;  // INVSRCALPHA
    sub_82193198(ctx, base);
    return;
  }
  float kept[8][3];  // a pistol in a character's hand: drawn a little higher
  uint32_t held = 0;
  const uint32_t model = ctx.r3.u32;
  const bool lifted = ge::LiftHeldGun(base, model, kept, held);
  __imp__sub_8209AB98(ctx, base);
  if (lifted) ge::PutHeldGunBack(base, model, kept, held);
}
