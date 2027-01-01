// ge_door_sounds.cpp
//
// Doors that slide for long, such as Aztec's shuttle doors (about 20 seconds). On
// the N64 their sliding sound is a short recording that loops until the door
// stops. The Xbox sound bank has no loops: it holds five to eight seconds of the
// looped sound instead, and nothing starts it again, so the rest of the move was
// silent. Here a door's sliding sound that ran out is started again, in its own
// place in the game's list of playing sounds, until the door stops it.

#include <bitset>
#include <cstdint>
#include <cstring>

#include "ge_coop.h"
#include "ge_init.h"  // PPCContext + generated function decls
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging/api.h>

REXCVAR_DEFINE_BOOL(ge_door_sound_loops, true, "Audio",
                    "A door's sliding sound lasts until the door stops, as on the N64");
REXCVAR_DEFINE_BOOL(ge_door_sound_log, false, "Audio", "Log each time a door's sliding sound is started again");

namespace {

// The game's list of playing sounds: 200 places of 32 bytes.
constexpr uint32_t kSounds = 0x83064E00u, kSoundSize = 32, kSoundCount = 200;
constexpr uint32_t kCue = 0, kOwner = 4, kFile = 8, kLine = 12;  // the caller's source file and line
constexpr uint32_t kDoorFile = 0x82004570u;                      // the door code's own file name
constexpr uint32_t kSfxBank = 0x83064DE8u;
constexpr uint32_t kCueStopped = 32;

// The lines that start a sliding sound (sub_820DDA18 opening, sub_820DDF68
// closing) and the sound each one asks for.
struct Slide {
  uint32_t open, close, sound;
};
constexpr Slide kSlides[] = {
    {12188, 12285, 216},  // heavy
    {12208, 12303, 194},  // shutter
    {12226, 12318, 218},  // hydraulic
    {12230, 12322, 225},  // stone
    {12242, 12334, 204},  // metal
};

std::bitset<kSoundCount> g_stopped;  // the game stopped it

uint32_t LD32(const uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
void ST32(uint8_t* b, uint32_t ga, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(b + ga, &v, 4);
}

uint32_t SlideSound(const uint8_t* base, uint32_t place) {
  if (LD32(base, place + kFile) != kDoorFile) return 0;
  const uint32_t line = LD32(base, place + kLine);
  for (const Slide& s : kSlides)
    if (line == s.open || line == s.close) return s.sound;
  return 0;
}

// Calls a cue's own function: +8 gives its state, +12 frees it.
uint32_t CallCue(PPCContext& ctx, uint8_t* base, uint32_t cue, uint32_t entry) {
  ge::coop::GuestFrame frame(ctx);
  ST32(base, frame.args, 0);
  ctx.r3.u64 = cue;
  ctx.r4.u64 = frame.args;
  ctx.ctr.u64 = LD32(base, LD32(base, cue) + entry);
  REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);
  return LD32(base, frame.args);
}

}  // namespace

// Stops a sound: r3 = its place in the list.
extern "C" REX_FUNC(sub_82144A08) {
  const uint32_t i = (ctx.r3.u32 - kSounds) / kSoundSize;
  if (ctx.r3.u32 >= kSounds && i < kSoundCount) g_stopped.set(i);
  __imp__sub_82144A08(ctx, base);
}

// Puts a new sound in the list; returns its place.
extern "C" REX_FUNC(sub_82144058) {
  __imp__sub_82144058(ctx, base);
  const uint32_t i = (ctx.r3.u32 - kSounds) / kSoundSize;
  if (ctx.r3.u32 >= kSounds && i < kSoundCount) g_stopped.reset(i);
}

namespace ge {

// Every frame, before the game clears the sounds that ended (sub_821445C0).
void RepeatDoorSounds(PPCContext& ctx, uint8_t* base) {
  if (REXCVAR_GET(ge_door_sound_loops)) {
    for (uint32_t i = 0; i < kSoundCount; ++i) {
      const uint32_t place = kSounds + kSoundSize * i;
      const uint32_t cue = LD32(base, place + kCue), owner = LD32(base, place + kOwner);
      if (!cue || !owner || g_stopped[i]) continue;
      const uint32_t sound = SlideSound(base, place);
      if (!sound || LD32(base, owner) != place || CallCue(ctx, base, cue, 8) != kCueStopped) continue;
      ge::coop::GuestFrame frame(ctx);
      ctx.r3.u64 = LD32(base, kSfxBank);
      ctx.r4.u64 = sound;
      sub_82090870(ctx, base);
      const uint32_t next = ctx.r3.u32;
      if (!next) continue;
      CallCue(ctx, base, cue, 12);
      ST32(base, place + kCue, next);
      if (REXCVAR_GET(ge_door_sound_log)) REXKRNL_INFO("GEDOORSOUND {} again", sound);
    }
  }
}

}  // namespace ge
