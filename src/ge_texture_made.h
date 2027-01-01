// ge_texture_made.h
//
// The pictures the port touches up or makes itself, as plain data. The game's memory
// gets them where each fix is (the files named below); Dump All Textures, which reads the
// game's files instead, asks for them here, so that its pictures are the ones that are
// drawn. All are as the game stores pictures: tiled DXT blocks in swapped byte pairs.
// Any thread.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ge::made {

// Changes to a picture of the game's, in place: its whole base level of `bytes`.
void SmoothControlFloor(uint8_t* tiled, size_t bytes);  // ge_hooks.cpp, #48
void LiftWatchKnob(uint8_t* tiled, size_t bytes);       // ge_hooks.cpp, the classic watch's winder
void ClearVinesCorner(uint8_t* tiled, uint32_t size);   // ge_level_art.cpp, Jungle; `size` pixels wide and high

// Pictures of our own; empty when the setting for them is off.
std::vector<uint8_t> AztecDoors(const uint8_t* wall);  // ge_hooks.cpp: 512 x 512 DXT1, from the 512 x 512 wall
std::vector<uint8_t> Plastique();                      // ge_plastique.cpp: 512 x 512 DXT1
std::vector<uint8_t> CaiusWord(bool dam, bool classic);  // ge_caius_crates.cpp: 256 x 256 DXT5
// ge_sharper.cpp: 256 x 256 DXT5, from one of the small pictures it knows by size and content.
std::vector<uint8_t> Sharper(const uint8_t* tiled, size_t bytes, uint32_t w, uint32_t h, bool dxt5, bool smaller_levels);
// ge_portraits.cpp: the added multiplayer characters' pictures, RGBA8, 129 x 133.
std::vector<std::vector<uint8_t>> Portraits();

}  // namespace ge::made
