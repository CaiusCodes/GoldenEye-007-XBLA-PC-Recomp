// Online co-op: the guards' and vehicles' state, squeezed for the network.
//
// A list of records (the same size each, whole 32-bit words, the first two a
// key) is written as what changed since an earlier list both PCs have: each
// word that changed, coded with an adaptive binary range coder. A record the
// earlier list does not have is written against the one before it, which is
// nearly as good (most guards of a level look alike).
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ge::coop {

struct PackList {
  const uint8_t* data = nullptr;
  size_t count = 0;
};

// Adds the packed form of the lists (one entry per record size) to out.
std::vector<uint8_t> PackLists(const PackList* now, const PackList* before, const size_t* record_size, size_t lists);

// The reverse. False if the bytes make no sense (never reads or writes out of
// bounds). At most max_count records per list.
bool UnpackLists(const uint8_t* in, size_t size, const PackList* before, const size_t* record_size, size_t lists,
                 size_t max_count, std::vector<uint8_t>* out);

uint32_t PackHash(const uint8_t* data, size_t size, uint32_t hash = 2166136261u);

}  // namespace ge::coop
