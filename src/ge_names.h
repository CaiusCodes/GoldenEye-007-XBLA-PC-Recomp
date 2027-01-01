// Teammate Names: in online co-op, a teammate's name above their head while the
// crosshair is on them.
// See ge_names.cpp.
#pragma once

#include <cstdint>

#include "ge_init.h"  // PPCContext

struct ImFont;

namespace ge::names {

// The game's thread.
void SceneBegin();                                // the level frame begins: its first view loop draws the scene
void SceneDone();                                 // ... and is over (the HUD and overlay loops follow)
void Capture(PPCContext& ctx, uint8_t* base);     // a shown view's turn in the scene loop ends
void Picture(uint32_t k, float alpha);            // shared frame k holds this frame, blended from the last one (1: as it is)
void FrameDone();                                 // every picture of this frame has been handed over

// The presenter's thread: shared frame k is the picture on the screen now.
void Showing(uint32_t k);

// The overlay (ge_postfx.cpp), in window pixels.
void Draw(float w, float h, ImFont* font);

}  // namespace ge::names
