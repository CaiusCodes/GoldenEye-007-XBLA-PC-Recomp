// The shader cache's check for damaged files (src/ge_shader_file.h).
#include "check.h"

#include <random>

#include "../src/ge_shader_file.h"

using namespace ge::shader_file;

static void Put(std::vector<uint8_t>& d, uint32_t v) {
  const auto* p = reinterpret_cast<const uint8_t*>(&v);
  d.insert(d.end(), p, p + 4);
}

static std::vector<uint8_t> Dxil() {
  std::vector<uint8_t> d = {'D', 'X', 'B', 'C'};
  for (uint32_t v : {1u, 2u, 3u, 4u, 1u, 0u, 2u, 40u, 64u}) Put(d, v);
  for (uint32_t v : {0x31u, 16u, 5u, 6u, 7u, 8u}) Put(d, v);          // part at 40
  for (uint32_t v : {0x32u, 32u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u}) Put(d, v);  // part at 64
  const uint32_t n = uint32_t(d.size());
  std::memcpy(d.data() + 24, &n, 4);
  return d;
}
static std::vector<uint8_t> Spirv() {
  std::vector<uint8_t> d;
  for (uint32_t v : {0x07230203u, 0x10500u, 0u, 9u, 0u, 0x00020011u, 1u, 0x0003000Eu, 0u, 1u, 0x000200F8u, 5u, 0x000100FDu,
                     0x00010038u})
    Put(d, v);
  return d;
}

int main() {
  std::mt19937 rng(7);
  for (bool spirv : {false, true}) {
    const std::vector<uint8_t> good = spirv ? Spirv() : Dxil();
    uint32_t cb = 4096;
    CHECK(Whole(good, spirv, "", cb));  // an older cache: accepted, the size left alone
    CHECK(cb == 4096);
    const std::string line = CheckLine(good, 304);
    CHECK(Whole(good, spirv, line, cb));
    CHECK(cb == 304);
    CHECK(!Whole(good, !spirv, "", cb));
    for (size_t n = 0; n < good.size(); ++n) {  // cut off anywhere, with or without a checksum
      const std::vector<uint8_t> cut(good.begin(), good.begin() + long(n));
      CHECK(!Whole(cut, spirv, "", cb));
      CHECK(!Whole(cut, spirv, line, cb));
    }
    for (size_t i = 0; i < good.size(); ++i) {  // any one byte
      std::vector<uint8_t> bad = good;
      bad[i] ^= uint8_t(1 + rng() % 255);
      CHECK(!Whole(bad, spirv, line, cb));
    }
    for (int i = 0; i < 20000; ++i) {  // junk never reads out of bounds
      std::vector<uint8_t> junk = i & 1 ? good : std::vector<uint8_t>(rng() % 200);
      for (int k = 0; k < 6 && !junk.empty(); ++k) junk[rng() % junk.size()] = uint8_t(rng());
      if (!(i & 1)) for (uint8_t& b : junk) b = uint8_t(rng());
      (void)Whole(junk, spirv, "", cb);
      CHECK(junk == good || !Whole(junk, spirv, line, cb));
    }
    for (const char* bad : {"304", "x", "304 zz", "305 0", " "}) CHECK(!Whole(good, spirv, bad, cb));
  }
  // Records of the pipeline list: any changed byte shows; one without a check goes by its fields.
  for (int i = 0; i < 2000; ++i) {
    uint8_t rec[176];
    for (uint8_t& b : rec) b = uint8_t(rng());
    const uint32_t check = RecordCheck(rec, sizeof(rec));
    std::memcpy(rec + 172, &check, 4);
    CHECK(check != 0 && RecordWhole(rec, sizeof(rec), false));
    const size_t at = rng() % 172;
    rec[at] ^= uint8_t(1 + rng() % 255);
    CHECK(!RecordWhole(rec, sizeof(rec), true));
    std::memset(rec + 172, 0, 4);
    CHECK(RecordWhole(rec, sizeof(rec), true) && !RecordWhole(rec, sizeof(rec), false));
  }
  return Finish("shader_file_test");
}
