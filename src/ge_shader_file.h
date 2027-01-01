// ge_shader_file.h
//
// Is a compiled shader read from the cache whole? A damaged one (a disk fault,
// a power cut before the data reached the disk) must not reach the graphics
// driver: a cut-off DXIL file crashed the game at every start, and other damage
// left the picture blank for good. No dependencies, so tests/ can build it.

#pragma once

#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace ge::shader_file {

inline uint64_t Checksum(const uint8_t* p, size_t n, uint32_t cb_bytes) {
  uint64_t h = 0xCBF29CE484222325ull ^ cb_bytes;
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

// The container's own sizes add up (files from before the checksums).
inline bool LooksWhole(const std::vector<uint8_t>& d, bool spirv) {
  auto u32 = [&](size_t at) {
    uint32_t v;
    std::memcpy(&v, d.data() + at, 4);
    return v;
  };
  if (spirv) {  // a header of five words, then instructions, each with its length
    if (d.size() < 20 || d.size() % 4 || u32(0) != 0x07230203u) return false;
    size_t at = 20;
    while (at < d.size()) {
      const size_t words = u32(at) >> 16;
      if (!words || words * 4 > d.size() - at) return false;
      at += words * 4;
    }
    // The last function ends the module: a cut between two instructions shows.
    return d.size() >= 24 && u32(d.size() - 4) == 0x00010038u;  // OpFunctionEnd
  }
  if (d.size() < 32 || std::memcmp(d.data(), "DXBC", 4) != 0 || u32(24) != d.size()) return false;
  const uint32_t parts = u32(28);
  if (!parts || parts > 64 || 32 + size_t(parts) * 4 > d.size()) return false;
  for (uint32_t i = 0; i < parts; ++i) {
    const size_t at = u32(32 + 4 * i);
    if (at + 8 > d.size() || u32(at + 4) > d.size() - at - 8) return false;
  }
  return true;
}

// The line kept beside a shader: the constant-buffer bytes it reads and the checksum.
inline std::string CheckLine(const std::vector<uint8_t>& d, uint32_t cb_bytes) {
  char line[48];
  std::snprintf(line, sizeof(line), "%u %016" PRIX64, cb_bytes, Checksum(d.data(), d.size(), cb_bytes));
  return line;
}

// `check` = that line, empty when there is none (older caches). Sets cb_bytes from it.
inline bool Whole(const std::vector<uint8_t>& d, bool spirv, const std::string& check, uint32_t& cb_bytes) {
  if (!LooksWhole(d, spirv)) return false;
  if (check.empty()) return true;
  unsigned cb = 0;
  uint64_t sum = 0;
  if (std::sscanf(check.c_str(), "%u %" SCNx64, &cb, &sum) != 2 || sum != Checksum(d.data(), d.size(), cb)) return false;
  cb_bytes = cb;
  return true;
}

// The pipeline list beside the shaders: fixed-size records whose last word is this check of
// the rest (0 in files from before it). A damaged record made the Vulkan driver crash at every start.
inline uint32_t RecordCheck(const uint8_t* rec, size_t bytes) {
  const uint64_t h = Checksum(rec, bytes - 4, 0);
  const uint32_t v = uint32_t(h ^ (h >> 32));
  return v ? v : 1;
}

// Whether a record can be used: its check fits, or it has none and `plausible` says so.
inline bool RecordWhole(const uint8_t* rec, size_t bytes, bool plausible) {
  uint32_t check;
  std::memcpy(&check, rec + bytes - 4, 4);
  return check ? check == RecordCheck(rec, bytes) : plausible;
}

}  // namespace ge::shader_file
