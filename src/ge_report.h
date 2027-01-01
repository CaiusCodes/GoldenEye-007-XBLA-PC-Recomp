// Bug reports: F8 marks a moment, and a play session is recorded beside the log.
// See ge_report.cpp.
#pragma once

#include <cstdint>

struct ImFont;

namespace ge::report {

void Tick(uint8_t* base, bool key_down);    // the game's thread, once an input poll
void Draw(float w, float h, ImFont* font);  // the overlay (ge_postfx.cpp), in window pixels

}  // namespace ge::report
