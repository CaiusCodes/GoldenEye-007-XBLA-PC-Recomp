// ge - where guest physical memory at 0xE0000000+ sits in the host mapping.
//
// The SDK maps the 0xE0000000 physical view 4 KB further on than the guest
// address only when the host's allocation granularity is bigger than a page
// (PhysicalHeap::Initialize, host_address_offset): on Windows (64 KB) a guest
// pointer into that view is read at +0x1000 from the membase; on Linux and
// macOS (4 KB) at +0. Code that reads or patches 0xE0000000+ memory directly
// (shader microcode, CAFF textures) adds this instead of a fixed 0x1000.
//
// The other side of the same thing: where the offset is 0 here, the SDK maps
// the 0xE0000000 view itself 4 KB into physical memory, so physical address p
// is at 0xE0000000 + p - 0x1000 in that view (A/C views: at view + p always).
#pragma once

#include <cstdint>

#include <rex/memory/utils.h>

namespace ge {

inline uint32_t E0HostOffset() {
  static const uint32_t offset = rex::memory::allocation_granularity() > 0x1000 ? 0x1000u : 0u;
  return offset;
}

}  // namespace ge
