// ge_host_change.cpp
//
// A System Link match goes on when its host leaves: another PC becomes the
// host, and sub_8214F570 (r3 the session, r4 the new owner) hands every shared
// value over to it. The 64 states of the level's breakable objects (session
// +5020, 52 bytes each) are set up by a loop of 64 (sub_8214F228), but handed
// over by a loop of 4. The other 60 were left without an owner, so the new host
// waited for ever for the others to confirm them: the match reached its end
// (state 7) and never got to the results, on every PC still in it.
//
// A co-op lobby ends with its host instead. sub_821603F0 is where a PC starts to
// look for the new host, once the old one has said goodbye or has been silent for
// too long (called from the network update sub_82162528 alone). For a PC that is
// not fully in the session yet the game leaves there: it asks for that with
// the word at 0x8307C858, which ends the session at the end of the same
// update (sub_82161B80), and sets a message's byte (0x8307C880 + its number). The
// menus then show the message and go back to Multiplayer Modes. The same here.

#include <cstring>

#include <rex/logging.h>

#include "ge_init.h"  // PPCContext + generated function decls

namespace ge { bool CoopLobbyHostGone(uint8_t* base); }  // ge_native_menu.cpp

namespace {
constexpr uint32_t kHostChangeStep = 0x8307C860;  // 0 = no change of host going on
constexpr uint32_t kLeaveSession = 0x8307C858;
constexpr uint32_t kMessages = 0x8307C880, kMessageLost = 14;  // "Lost connection to match"
constexpr uint32_t kObjectStates = 5020, kStateSize = 52;
constexpr uint32_t kHandedOver = 4, kStates = 64;
}  // namespace

extern "C" REX_FUNC(sub_821603F0) {
  uint32_t step;
  std::memcpy(&step, base + kHostChangeStep, 4);
  if (step == 0 && ge::CoopLobbyHostGone(base)) {
    const uint32_t leave = __builtin_bswap32(1u);
    std::memcpy(base + kLeaveSession, &leave, 4);
    base[kMessages + kMessageLost] = 1;
    REXKRNL_INFO("GECOOP lobby: the host has gone, this PC leaves the session");
    return;
  }
  __imp__sub_821603F0(ctx, base);
  std::memcpy(&step, base + kHostChangeStep, 4);
  if (step == __builtin_bswap32(1u)) REXKRNL_INFO("GELOBBY the host has gone: another PC becomes the host");
}

extern "C" REX_FUNC(sub_8214F570) {
  const uint32_t session = ctx.r3.u32, owner = ctx.r4.u32;
  __imp__sub_8214F570(ctx, base);
  for (uint32_t i = kHandedOver; i < kStates; ++i) {
    ctx.r3.u64 = session + kObjectStates + kStateSize * i;
    ctx.r4.u64 = base[owner + 12];  // is it this PC
    ctx.r5.u64 = owner;
    sub_82179C60(ctx, base);
  }
}
