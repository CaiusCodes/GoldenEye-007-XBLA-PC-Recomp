// The checks' tiny test helper: CHECK counts and prints failures, Finish() is main's result.
#pragma once
#include <cstdio>
#include <cstdint>

inline int g_checks = 0, g_failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    ++g_checks;                                                               \
    if (!(x)) ++g_failed, std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); \
  } while (0)
inline int Finish(const char* name) {
  std::printf("%s: %d checks, %d failed\n", name, g_checks, g_failed);
  return g_failed ? 1 : 0;
}
// The same numbers on every PC, so a failure can be run again.
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
  uint32_t operator()() {
    s ^= s << 13, s ^= s >> 7, s ^= s << 17;
    return uint32_t(s >> 16);
  }
  uint32_t below(uint32_t n) { return n ? (*this)() % n : 0; }
};
