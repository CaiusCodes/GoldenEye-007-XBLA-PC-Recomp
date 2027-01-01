// ge_lan_packets.cpp
//
// Packets that are not from GoldenEye on a System Link match's port.
//
// On the console System Link traffic is encrypted with the session's key, so
// the game only ever saw packets of its own players and does not check them.
// Here they are plain UDP on port 1000, which other System Link ports use too.
// A stray packet whose third byte happened to be 5 was taken for a player
// joining, and the next one with a message the game does not know crashed it
// (sub_82179148: the object it makes for the message is missing).

#include "ge_lan_packets.h"

#include <atomic>
#include <cstring>

#include "ge_init.h"  // PPCContext + generated function decls

#include <rex/logging.h>

namespace {

inline uint32_t LD32(const uint8_t* b, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, b + a, 4);
  return __builtin_bswap32(v);
}

constexpr int kMostDropped = 64;  // a frame's reading ends after this many strays

void NoteDropped(const uint8_t* base, uint32_t from, uint32_t size) {
  static std::atomic<int> logged{0};
  if (logged.load(std::memory_order_relaxed) >= 5 || logged.fetch_add(1) >= 5) return;
  const uint8_t* a = base + from + 4;
  REXLOG_WARN("[lan] ignored a packet of {} bytes from {}.{}.{}.{}: not from GoldenEye 007", size, from ? a[0] : 0,
              from ? a[1] : 0, from ? a[2] : 0, from ? a[3] : 0);
}

}  // namespace

// Reads one packet: r3 the socket, r4 the connection it is for, or -1 for the
// match's socket, where the sender's address decides. The other one is for the
// search for games on port 1001, whose packets have no length in front.
thread_local bool t_match_socket = false;
extern "C" REX_FUNC(sub_823B5E88) {
  t_match_socket = ctx.r4.s32 < 0;
  __imp__sub_823B5E88(ctx, base);
  t_match_socket = false;
}

// The receive in it (WSARecvFrom; only sub_823B5E88 calls it): r4 the buffer
// (length, address), r6 the bytes received, r8 the sender. 0 = a packet; for
// -1 the caller asks for the error and stops reading until the next frame.
extern "C" REX_FUNC(sub_823BD538) {
  if (!t_match_socket) return __imp__sub_823BD538(ctx, base);
  const PPCContext call = ctx;
  for (int dropped = 0;; ++dropped) {
    __imp__sub_823BD538(ctx, base);
    if (ctx.r3.s32 != 0) return;
    const uint32_t size = LD32(base, call.r6.u32), data = LD32(base, call.r4.u32 + 4);
    if (size <= LD32(base, call.r4.u32) && ge::lan::IsPlayPacket(base + data, size)) return;
    NoteDropped(base, call.r8.u32, size);
    if (dropped + 1 == kMostDropped) {
      ctx.r3.s64 = -1;
      return;
    }
    ctx = call;
  }
}

// A host's "may this new sender join?" (r4 = the packet's reader, whose data
// pointer is at +8): the game looks at the message type alone.
extern "C" REX_FUNC(sub_821606F8) {
  const uint8_t* data = base + LD32(base, ctx.r4.u32 + 8);
  if (!ge::lan::IsJoinRequest(data, ge::lan::PlayPacketLength(data) + 2u)) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_821606F8(ctx, base);
}
