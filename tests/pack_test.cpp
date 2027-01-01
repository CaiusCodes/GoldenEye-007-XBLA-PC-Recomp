// Co-op's delta coder (src/ge_coop_pack.cpp): what is packed comes back the same, and bytes
// that make no sense (cut short, changed, random) never read or write out of bounds. Run it
// with the address sanitizer (tests/CMakeLists.txt does).
#include "../src/ge_coop_pack.h"
#include "check.h"

#include <cstring>

using namespace ge::coop;

int main() {
  const size_t sizes[3] = {356, 40, 20};
  Rng rng(7);
  for (int round = 0; round < 3000; ++round) {
    std::vector<uint8_t> now[3], before[3];
    PackList a[3], b[3];
    for (int l = 0; l < 3; ++l) {
      const uint32_t n = rng.below(12), m = rng.below(12);
      now[l].resize(n * sizes[l]), before[l].resize(m * sizes[l]);
      for (auto& v : before[l]) v = rng.below(4) ? 0 : uint8_t(rng());
      for (uint32_t i = 0; i < m; ++i) std::memcpy(&before[l][i * sizes[l]], &i, 4);
      for (uint32_t i = 0; i < n; ++i) {
        uint8_t* r = &now[l][i * sizes[l]];
        if (i < m) std::memcpy(r, &before[l][i * sizes[l]], sizes[l]);
        const uint32_t key = i + (rng.below(5) == 0 ? 3 : 0);
        std::memcpy(r, &key, 4);
        for (uint32_t k = rng.below(20); k > 0; --k) r[4 + rng.below(uint32_t(sizes[l]) - 4)] = uint8_t(rng());
      }
      a[l] = {now[l].data(), n}, b[l] = {before[l].data(), m};
    }
    std::vector<uint8_t> packed = PackLists(a, b, sizes, 3), out[3];
    CHECK(UnpackLists(packed.data(), packed.size(), b, sizes, 3, 64, out));
    for (int l = 0; l < 3; ++l) CHECK(out[l] == now[l]);
    // Damaged on the way. (Heap copies of the exact size, so the sanitizer sees one byte too far.)
    for (int k = 0; k < 6; ++k) {
      std::vector<uint8_t> bad(packed);
      if (k < 2) bad.resize(rng.below(uint32_t(bad.size()) + 1));
      else if (k < 5) for (uint32_t n = 1 + rng.below(8); n > 0 && !bad.empty(); --n) bad[rng.below(uint32_t(bad.size()))] = uint8_t(rng());
      else for (auto& v : bad) v = uint8_t(rng());
      bad.shrink_to_fit();
      UnpackLists(bad.data(), bad.size(), b, sizes, 3, 64, out);
      for (int l = 0; l < 3; ++l) CHECK(out[l].size() <= 64 * sizes[l]);
    }
  }
  return Finish("pack_test");
}
