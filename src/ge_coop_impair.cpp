// Co-op online, tests only: a bad network made on this PC. Every packet this
// PC sends (the co-op channel's and the game's own System Link traffic: the
// Bonds, doors, the match state) is held for half the round trip (plus or
// minus half the jitter), dropped at the loss rate, or dropped for an outage.
// The other PCs do the same with their own packets, so the round trip is the
// set value. All off by default; set them on every PC while testing.
#include "ge_coop.h"
#include "ge_init.h"  // PPCContext + generated function decls

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging/api.h>
#include <rex/logging/macros.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

REXCVAR_DEFINE_INT32(ge_coop_test_rtt_ms, 0, "Debug",
                     "Co-op online, tests only: round trip to add (this PC holds what it sends for half of it)")
    .range(0, 2000);
REXCVAR_DEFINE_INT32(ge_coop_test_jitter_ms, 0, "Debug",
                     "Co-op online, tests only: each packet this PC sends is held up to half this longer or shorter")
    .range(0, 2000);
REXCVAR_DEFINE_INT32(ge_coop_test_loss_pct, 0, "Debug",
                     "Co-op online, tests only: percent of the packets this PC sends that are dropped")
    .range(0, 100);
REXCVAR_DEFINE_INT32(ge_coop_test_outage_ms, 0, "Debug",
                     "Co-op online, tests only: drop everything this PC sends for this long (starts when set)")
    .range(0, 600000);
REXCVAR_DEFINE_INT32(ge_coop_test_kbps, 0, "Debug",
                     "Co-op online, tests only: upload limit in kilobits a second (0 none); what does not fit waits")
    .range(0, 1000000);
REXCVAR_DEFINE_INT32(ge_coop_test_queue_ms, 15000, "Debug",
                     "Co-op online, tests only: the longest wait with ge_coop_test_kbps; after it packets are dropped")
    .range(0, 60000);

namespace ge::coop {
namespace {

using Clock = std::chrono::steady_clock;

struct Held {
  Clock::time_point due;
  uint32_t socket, flags, tolen;
  std::vector<uint8_t> data;
  uint8_t to[32];
};

std::mutex g_mutex;
std::deque<Held> g_held;  // System Link packets waiting
std::mt19937 g_rng{20261219u};
Clock::time_point g_outage_until{};
uint32_t g_scratch = 0;  // guest memory for a held packet when it goes
uint64_t g_dropped = 0, g_delayed = 0;
Clock::time_point g_link_free{};  // when the limited upload has sent all it was given
uint64_t g_bytes = 0;             // given to it, with the IP and UDP headers

inline uint32_t LD32(uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
inline void ST32(uint8_t* b, uint32_t ga, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(b + ga, &v, 4);
}

bool Active() {
  return REXCVAR_GET(ge_coop_test_rtt_ms) > 0 || REXCVAR_GET(ge_coop_test_jitter_ms) > 0 ||
         REXCVAR_GET(ge_coop_test_loss_pct) > 0 || REXCVAR_GET(ge_coop_test_kbps) > 0 || Clock::now() < g_outage_until;
}

// Under g_mutex. False: drop it.
bool Decide(double& delay_ms, size_t size) {
  if (Clock::now() < g_outage_until) return false;
  double queue = 0;
  g_bytes += size + 28;
  if (const int kbps = REXCVAR_GET(ge_coop_test_kbps); kbps > 0) {
    const auto now = Clock::now();
    if (g_link_free < now) g_link_free = now;
    queue = std::chrono::duration<double, std::milli>(g_link_free - now).count();
    if (queue > REXCVAR_GET(ge_coop_test_queue_ms)) return false;
    g_link_free += std::chrono::microseconds(int64_t(double(size + 28) * 8000.0 / kbps));
  }
  const int loss = REXCVAR_GET(ge_coop_test_loss_pct);
  if (loss > 0 && std::uniform_int_distribution<int>(0, 9999)(g_rng) < loss * 100) return false;
  const double jitter = REXCVAR_GET(ge_coop_test_jitter_ms);
  delay_ms = REXCVAR_GET(ge_coop_test_rtt_ms) / 2.0;
  if (jitter > 0) delay_ms += std::uniform_real_distribution<double>(-jitter / 2, jitter / 2)(g_rng);
  if (delay_ms < 0) delay_ms = 0;
  delay_ms += queue;
  return true;
}

// Under g_mutex: send the held packets that are due (all of them with
// everything off), on the calling guest thread.
void FlushHeld(PPCContext& ctx, uint8_t* base) {
  if (g_held.empty()) return;
  const bool all = !Active();
  const auto now = Clock::now();
  if (g_scratch == 0) g_scratch = rex::system::kernel_state()->memory()->SystemHeapAlloc(2048);
  if (g_scratch == 0) return;
  for (auto it = g_held.begin(); it != g_held.end();) {
    if (!all && it->due > now) {
      ++it;
      continue;
    }
    if (it->data.size() <= 1500) {
      GuestFrame frame(ctx);
      const uint32_t buf = g_scratch, wsabuf = g_scratch + 1536, to = g_scratch + 1552, sent = g_scratch + 1592;
      std::memcpy(base + buf, it->data.data(), it->data.size());
      ST32(base, wsabuf, uint32_t(it->data.size()));
      ST32(base, wsabuf + 4, buf);
      std::memcpy(base + to, it->to, it->tolen);
      ST32(base, ctx.r1.u32 + 84, 0);  // no completion routine (the wrapper reads it from the caller's frame)
      ctx.r3.u64 = it->socket;
      ctx.r4.u64 = wsabuf;
      ctx.r5.u64 = 1;
      ctx.r6.u64 = sent;
      ctx.r7.u64 = it->flags;
      ctx.r8.u64 = to;
      ctx.r9.u64 = it->tolen;
      ctx.r10.u64 = 0;
      __imp__sub_823BD588(ctx, base);
    }
    it = g_held.erase(it);
  }
}

}  // namespace

bool ImpairPacket(double& delay_ms, size_t size) {
  delay_ms = 0;
  std::lock_guard lock(g_mutex);
  if (!Active()) return true;
  const bool keep = Decide(delay_ms, size);
  ++(keep ? g_delayed : g_dropped);
  return keep;
}

bool ImpairOn() { return Active(); }

void ImpairFrame(PPCContext& ctx, uint8_t* base) {
  const int outage = REXCVAR_GET(ge_coop_test_outage_ms);
  if (outage > 0) {
    REXCVAR_SET(ge_coop_test_outage_ms, 0);
    std::lock_guard lock(g_mutex);
    g_outage_until = Clock::now() + std::chrono::milliseconds(outage);
    REXKRNL_INFO("GECOOP test: everything this PC sends is dropped for {} ms", outage);
  }
  std::lock_guard lock(g_mutex);
  FlushHeld(ctx, base);
  static auto last_log = Clock::now();
  if (Clock::now() - last_log > std::chrono::seconds(10) && (g_dropped || g_delayed)) {
    last_log = Clock::now();
    REXKRNL_INFO("GECOOP test network: {} packets held, {} dropped, {} waiting (rtt {} ms, jitter {} ms, loss {}%), "
                 "{} KB sent, upload queue {:.0f} ms",
                 g_delayed, g_dropped, g_held.size(), REXCVAR_GET(ge_coop_test_rtt_ms),
                 REXCVAR_GET(ge_coop_test_jitter_ms), REXCVAR_GET(ge_coop_test_loss_pct),
                 g_bytes / 1024, std::max(0.0, std::chrono::duration<double, std::milli>(g_link_free - Clock::now()).count()));
  }
}

}  // namespace ge::coop

// The game's one call of WSASendTo (its network library's packet send, from
// sub_823B4CB8): r3 socket, r4 buffers, r5 count, r6 bytes sent, r7 flags,
// r8 to, r9 its length, r10 overlapped. With a test network on, the packet is
// held or dropped here and reported as sent.
extern "C" REX_FUNC(sub_823BD588) {
  using namespace ge::coop;
  std::unique_lock lock(g_mutex);
  FlushHeld(ctx, base);
  if (!Active() || ctx.r5.u32 != 1 || ctx.r10.u32 != 0 || ctx.r8.u32 == 0 || ctx.r9.u32 > 32) {
    lock.unlock();
    __imp__sub_823BD588(ctx, base);
    return;
  }
  const uint32_t wsabuf = ctx.r4.u32;
  const uint32_t len = LD32(base, wsabuf), ptr = LD32(base, wsabuf + 4);
  if (len > 1500 || ptr == 0) {
    lock.unlock();
    __imp__sub_823BD588(ctx, base);
    return;
  }
  double delay = 0;
  const bool keep = Decide(delay, len);
  ++(keep ? g_delayed : g_dropped);
  if (keep) {
    Held h;
    h.due = Clock::now() + std::chrono::microseconds(int64_t(delay * 1000));
    h.socket = ctx.r3.u32;
    h.flags = ctx.r7.u32;
    h.tolen = ctx.r9.u32;
    h.data.assign(base + ptr, base + ptr + len);
    std::memcpy(h.to, base + ctx.r8.u32, h.tolen);
    g_held.push_back(std::move(h));
  }
  if (ctx.r6.u32 != 0) ST32(base, ctx.r6.u32, len);
  ctx.r3.u64 = 0;  // sent
}
