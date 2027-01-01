// The Xbox 360 package reader (packaging/launcher/stfs.cpp) with made-up packages: a good one,
// one with a deleted entry in its file table, and thousands of damaged ones, which must be
// refused or read without going out of bounds.
#include "../packaging/launcher/stfs.h"
#include "check.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
constexpr uint32_t kHeader = 0xB000, kBlocks = 60;
struct Made { std::vector<uint8_t> data; };

// shift 0 (one hash table before each 0xAA blocks), the file table in block 0.
size_t BlockAt(uint32_t block) { return kHeader + (size_t(block) + 1) * 0x1000; }
void Name(uint8_t* e, const char* name, bool folder, bool consecutive, uint32_t blocks, uint32_t first, int parent, uint32_t size) {
  std::memset(e, 0, 0x40);
  std::memcpy(e, name, std::strlen(name));
  e[0x28] = uint8_t(std::strlen(name) | (folder ? 0x80 : 0) | (consecutive ? 0x40 : 0));
  for (int i = 0; i < 3; ++i) e[0x29 + i] = uint8_t(blocks >> 8 * i), e[0x2F + i] = uint8_t(first >> 8 * i);
  e[0x32] = uint8_t(parent >> 8), e[0x33] = uint8_t(parent);
  for (int i = 0; i < 4; ++i) e[0x34 + i] = uint8_t(size >> (24 - 8 * i));
}
std::vector<uint8_t> Package(bool deleted_first) {
  std::vector<uint8_t> d(BlockAt(kBlocks));
  std::memcpy(d.data(), "LIVE", 4);
  d[0x342] = kHeader >> 8;
  d[0x37B] = 1, d[0x37C] = 1;
  for (uint32_t b = 0; b < kBlocks; ++b) {  // each block's record: the next one
    uint8_t* r = &d[kHeader + b * 0x18];
    const uint32_t next = b + 2 < kBlocks ? b + 2 : 0xFFFFFF;
    r[0x15] = uint8_t(next >> 16), r[0x16] = uint8_t(next >> 8), r[0x17] = uint8_t(next);
    std::memset(&d[BlockAt(b)], int(b), 0x1000);
  }
  uint8_t* t = &d[BlockAt(0)];
  std::memset(t, 0, 0x1000);
  int n = 0;
  if (deleted_first) ++n;  // an entry with no name: its place in the table still counts
  const int files = n;
  Name(t + 0x40 * n++, "files", true, false, 0, 0, -1, 0);
  const int sub = n;
  Name(t + 0x40 * n++, "sub", true, false, 0, 0, files, 0);
  Name(t + 0x40 * n++, "default.xex", false, true, 3, 5, -1, 0x2345);
  Name(t + 0x40 * n++, "a.bin", false, false, 3, 10, sub, 0x2800);
  for (uint32_t b = 0; b < kBlocks; ++b) {
    const auto hash = stfs::Sha1(&d[BlockAt(b)], 0x1000);
    std::copy(hash.begin(), hash.end(), &d[kHeader + b * 0x18]);
  }
  return d;
}
std::filesystem::path g_file;
bool Load(stfs::Package& p, const std::vector<uint8_t>& d) {
  p.Close();
  std::ofstream(g_file, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
  std::wstring why;
  return p.Open(g_file.wstring(), &why);
}
}  // namespace

int main() {
  g_file = std::filesystem::temp_directory_path() / "ge_stfs_test.bin";
  std::wstring why;
  for (const bool deleted : {false, true}) {
    stfs::Package p;
    CHECK(Load(p, Package(deleted)));
    const stfs::Entry* xex = p.Find(L"default.xex");
    const stfs::Entry* a = p.Find(L"files\\sub\\a.bin");
    CHECK(xex != nullptr);
    CHECK(a != nullptr);
    if (!xex || !a) continue;
    std::vector<uint8_t> got;
    const auto take = [&](const uint8_t* b, size_t n) { return got.insert(got.end(), b, b + n), true; };
    CHECK(p.Read(*xex, take, &why) && got.size() == 0x2345 && got[0] == 5 && got[0x1000] == 6 && got.back() == 7);
    got.clear();
    CHECK(p.Read(*a, take, &why) && got.size() == 0x2800 && got[0] == 10 && got[0x1000] == 12 && got.back() == 14);
  }
  // SHA-1's published examples, one and two blocks long.
  const auto sha = [](const char* t) { return stfs::Sha1(reinterpret_cast<const uint8_t*>(t), std::strlen(t)); };
  CHECK((sha("abc") == std::array<uint8_t, 20>{0xA9, 0x99, 0x3E, 0x36, 0x47, 0x06, 0x81, 0x6A, 0xBA, 0x3E,
                                               0x25, 0x71, 0x78, 0x50, 0xC2, 0x6C, 0x9C, 0xD0, 0xD8, 0x9D}));
  CHECK((sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
         std::array<uint8_t, 20>{0x84, 0x98, 0x3E, 0x44, 0x1C, 0x3B, 0xD2, 0x6E, 0xBA, 0xAE,
                                 0x4A, 0xA1, 0xF9, 0x51, 0x29, 0xE5, 0xE5, 0x46, 0x70, 0xF1}));
  const std::vector<uint8_t> good = Package(false);
  for (const uint32_t block : {10u, 12u, 14u}) {  // one wrong byte anywhere in a file's blocks: the file is refused
    std::vector<uint8_t> d = good;
    d[BlockAt(block) + 0x7FF] ^= 1;
    stfs::Package p;
    CHECK(Load(p, d));
    const stfs::Entry* a = p.Find(L"files\\sub\\a.bin");
    const stfs::Entry* xex = p.Find(L"default.xex");
    const auto skip = [](const uint8_t*, size_t) { return true; };
    CHECK(a && !p.Read(*a, skip, &why));
    CHECK(xex && p.Read(*xex, skip, &why));
  }
  Rng rng(3);
  for (int round = 0; round < 1500; ++round) {
    std::vector<uint8_t> d = good;
    for (uint32_t k = 1 + rng.below(6); k > 0; --k) {
      const uint32_t where = rng.below(4);
      const size_t at = where == 0 ? 0x340 + rng.below(0x50) : where == 1 ? kHeader + rng.below(kBlocks * 0x18)
                                 : where == 2 ? BlockAt(0) + rng.below(0x140) : rng.below(uint32_t(d.size()));
      d[at] = uint8_t(rng());
    }
    if (rng.below(3) == 0) d.resize(0xC000 + rng.below(uint32_t(d.size() - 0xC000)));
    stfs::Package p;
    if (!Load(p, d)) continue;
    for (const auto& e : p.entries()) {
      size_t sum = 0;
      uint32_t bytes = 0;
      p.Read(e, [&](const uint8_t* b, size_t n) { for (size_t i = 0; i < n; ++i) sum += b[i]; return (bytes += uint32_t(n)) < (1u << 22); }, &why);
      CHECK(e.path.find(L"..") == std::wstring::npos);
    }
    ++g_checks;
  }
  std::error_code ec;
  std::filesystem::remove(g_file, ec);
  return Finish("stfs_test");
}
