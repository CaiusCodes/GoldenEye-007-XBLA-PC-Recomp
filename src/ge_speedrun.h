// Speedrun timer: a solo mission's time on the screen, the best time of every
// mission and difficulty, and the times finished lately. See ge_speedrun.cpp.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ge_init.h"  // PPCContext

struct ImFont;

namespace ge::speedrun {

constexpr int kMissions = 20;     // the save's order: Dam .. Cradle, Aztec, Egyptian
constexpr int kDifficulties = 3;  // Agent, Secret Agent, 00 Agent (007 has no times)

// The game's side, on its own thread.
void LevelBegin();                                // the level clock was put back to 0
void Tick(PPCContext& ctx, uint8_t* base);        // once per controller poll, menus and missions
void MissionEnd(PPCContext& ctx, uint8_t* base);  // a solo mission's own end (not left or failed)
void ReadSaveBests(PPCContext& ctx, uint8_t* base);

constexpr int kRunMissions = 18;  // a full run: Dam to Cradle

// The overlay (ge_postfx.cpp), in window pixels.
void Draw(float w, float h, ImFont* font);

// The Speedrun pages (ge_native_menu.cpp).
const char* MissionName(int mission);
const char* DifficultyName(int difficulty);
std::string BestText(int mission, int difficulty);  // "01:05.32", the save's "01:05", or "-"
struct FullRun {  // the best full run at a difficulty, and the best missions put together
  std::string total = "-", real = "-", when = "-", together = "-";
};
FullRun BestRun(int difficulty);
std::string RunSplitText(int mission, int difficulty);  // the time there and the run's time after it
struct Recent {
  std::string what, time;
};
std::vector<Recent> RecentTimes(int count);  // newest first
bool AnyTimes();
bool ResetTimes();  // sets the files aside (…-old.txt); false when that failed

}  // namespace ge::speedrun
