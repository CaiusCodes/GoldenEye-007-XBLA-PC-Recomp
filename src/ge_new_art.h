// ge_new_art.h
//
// Larger pictures for the small N64 ones that Rare left in the remastered levels
// (Depot's graffiti and signs, and some of Cradle's, Train's and Aztec's), so that
// those surfaces look the same in both graphics modes no longer.
//
// No picture is shipped: each is made when the level first draws the small one, from
// that small picture (the player's own data) and the code in ge_new_art.cpp. They go
// through the texture packs' path in the native renderer (ge_native_gpu.cpp), after a
// pack's own picture, and only over the remastered look. Off: ge_new_art = false.
#pragma once

#include <cstdint>
#include <vector>

#include "ge_texture_packs.h"

namespace ge::newart {

struct Source {
  uint32_t w = 0, h = 0;
  std::vector<uint8_t> rgba;
};

// The setting.
bool On();
// The recipe for a texture (its checksum, as the texture packs use), or -1.
int Find(uint64_t key);
// True until Give was called for this texture.
bool Needs(int recipe);
void Give(int recipe, Source source);
// A picture that runs on over several textures is made from all of them: true when all
// of them have been given.
bool Ready(int recipe);
// The levels it is for (stage number).
bool Level(uint32_t stage);
// The larger picture, once: false while it is not ready. The first call has it made on
// threads of its own, two at a time.
bool Take(int recipe, texpack::Picture& out);
// The same as pixels, for the test program.
bool MakePixels(int recipe, Source& out);

}  // namespace ge::newart
