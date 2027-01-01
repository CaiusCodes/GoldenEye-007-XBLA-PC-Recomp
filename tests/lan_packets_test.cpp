// The rules for System Link match packets (src/ge_lan_packets.h), on packets
// captured from real joins and on random ones.
#include "../src/ge_lan_packets.h"

#include <random>
#include <vector>

#include "check.h"

using Bytes = std::vector<uint8_t>;

int main() {
  const Bytes join = {0x00, 0x0F, 0x05, 0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
  const Bytes ack = {0x00, 0x05, 0x01, 0x06, 0x00, 0x00, 0x00};
  const Bytes search = {0x03, 0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0x16, 0x20, 0x70, 0x00};
  CHECK(ge::lan::IsPlayPacket(join.data(), join.size()));
  CHECK(ge::lan::IsJoinRequest(join.data(), join.size()));
  CHECK(ge::lan::IsPlayPacket(ack.data(), ack.size()));
  CHECK(!ge::lan::IsJoinRequest(ack.data(), ack.size()));
  CHECK(!ge::lan::IsPlayPacket(search.data(), search.size()));
  CHECK(!ge::lan::IsPlayPacket(join.data(), join.size() - 1));  // cut short
  for (size_t n = 0; n < 3; ++n) CHECK(!ge::lan::IsPlayPacket(join.data(), n));
  std::mt19937 rng(7);
  int taken = 0;
  for (int i = 0; i < 100000; ++i) {
    Bytes b(3 + rng() % 1400);
    for (uint8_t& v : b) v = static_cast<uint8_t>(rng());
    taken += ge::lan::IsPlayPacket(b.data(), b.size());
  }
  CHECK(taken < 20);  // about 1.5 expected (1 in 65536)
  return Finish("lan_packets_test");
}
