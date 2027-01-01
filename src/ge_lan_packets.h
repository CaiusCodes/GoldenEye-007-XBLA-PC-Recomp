// ge_lan_packets.h
// What a packet of a System Link match looks like, for ge_lan_packets.cpp and
// tests/lan_packets_test.cpp.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ge::lan {

inline uint16_t PlayPacketLength(const uint8_t* data) { return static_cast<uint16_t>(data[0] << 8 | data[1]); }

// Every packet of a match starts with the number of bytes that follow (big
// endian), then a message type. Checked on the packets of two- and four-player matches.
inline bool IsPlayPacket(const uint8_t* data, size_t size) {
  return size >= 3 && PlayPacketLength(data) == size - 2;
}

// The packet that asks a host to let a new player in: type 5, 14 bytes of data.
inline bool IsJoinRequest(const uint8_t* data, size_t size) {
  return IsPlayPacket(data, size) && size == 17 && data[2] == 5;
}

}  // namespace ge::lan
