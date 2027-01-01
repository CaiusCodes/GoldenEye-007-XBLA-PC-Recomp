// Speedrun timer (Help & Options > Speedrun, off by default), after the one in the
// same author's Breakdown port (MIT, CaiusCodes/Breakdown-Xbox-PC-Recomp).
//
// The time is the game's own level clock (0x82F1F41C, 60ths of a second), the one
// the mission report gives in whole seconds: it runs while the player is in
// control and stands still in cutscenes and under the watch.
//
// An attempt starts when that clock leaves 0 and ends when the mission does. Only
// a completed one (every objective done, Bond alive: when the game itself records
// the mission) gives a time. Kept beside the saves, never in the game's save:
//   speedrun-times.txt    the best time of each mission and difficulty
//   speedrun-history.txt  every completed mission, one line each
// Times with a cheat on, in 007 mode or with the debug menu enabled are shown and
// go into the history, marked, but are never a best. Faster Forward Run is faster
// than the original game, so its bests are kept apart. Natalya's help (Train and
// Jungle) is only noted in the history. Co-op and multiplayer have no timer.
//
// A full run (Show: Full Run) is Dam to Cradle in order at one difficulty:
//  - Starting Dam always begins a new run, so restarting Dam is the reset.
//  - After that every attempt counts: the time of a failed, restarted or left
//    attempt is added to its mission's split, as a real run would lose it.
//  - Other missions and difficulties played in between are not part of it.
//  - It lasts until the game closes; only a finished run is kept.
//  - Real time runs from Dam's first moment of control to the end of Cradle.

#include "ge_speedrun.h"

#include "ge_coop.h"  // GuestFrame, g_net
#include "ge_mp_players.h"
#include "ge_paths.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

REXCVAR_DEFINE_STRING(ge_speedrun_show, "off", "Gameplay",
                      "Speedrun timer on solo missions: off, timer, best (with your best time and the cheat target) or run "
                      "(a full run, Dam to Cradle, with a split a mission)");
REXCVAR_DEFINE_STRING(ge_speedrun_compare, "run", "Gameplay",
                      "What a full run is compared with: run (your best run) or missions (your best missions)");
REXCVAR_DEFINE_STRING(ge_speedrun_size, "medium", "Gameplay", "Speedrun timer size: small, medium or large");
REXCVAR_DECLARE(bool, ge_fast_forward_run);
REXCVAR_DECLARE(bool, ge_help_natalya);
REXCVAR_DECLARE(bool, ge_debug_menu);

namespace ge {
bool MissionTime(uint32_t& ticks);  // ge_hooks.cpp: false when the timer is not to be drawn
}

namespace ge::speedrun {
namespace {

inline uint32_t LD32(uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}

constexpr uint32_t kStage = 0x82423E00u, kTitleStage = 90u;
constexpr uint32_t kClock = 0x82F1F41Cu;
constexpr uint32_t kDifficulty = 0x82F1E724u;    // 0 Agent .. 3 007
constexpr uint32_t kMenu = 0x8272B35Cu;          // 12 in a level, 13 the report, 14 the statistics
constexpr uint32_t kMissionTable = 0x8272B570u;  // 28-byte rows: +8 stage, +20 the save's index
constexpr uint32_t kCheatTimes = 0x8272BE28u;    // seconds (u16) by save index * 3 + difficulty, 0 = no cheat
constexpr uint32_t kCheatsOn = 0x82F60FB8u;      // the mission was started with a cheat on
constexpr uint32_t kCheatChosen = 0x82F60DD8u;   // one byte a cheat, 1..80
constexpr uint32_t kBondKia = 0x82F60FD4u;

struct Mission {
  const char* name;
  const char* key;  // in the files
};
constexpr Mission kNames[kMissions] = {
    {"Dam", "dam"},           {"Facility", "facility"}, {"Runway", "runway"},     {"Surface", "surface"},
    {"Bunker", "bunker"},     {"Silo", "silo"},         {"Frigate", "frigate"},   {"Surface 2", "surface2"},
    {"Bunker 2", "bunker2"},  {"Statue", "statue"},     {"Archives", "archives"}, {"Streets", "streets"},
    {"Depot", "depot"},       {"Train", "train"},       {"Jungle", "jungle"},     {"Control", "control"},
    {"Caverns", "caverns"},   {"Cradle", "cradle"},     {"Aztec", "aztec"},       {"Egyptian", "egyptian"}};
constexpr int kTrain = 13, kJungle = 14;
constexpr const char* kDifficultyNames[] = {"Agent", "Secret Agent", "00 Agent"};
constexpr const char* kDifficultyKeys[] = {"agent", "secret", "00"};
constexpr const char* kSpeedKeys[] = {"original", "forward"};  // [1]: Faster Forward Run

// What was on during an attempt; letters in the history.
enum : uint32_t { kCheats = 1, k007 = 2, kDebug = 4, kForward = 8, kNatalya = 16, kBest = 32 };
constexpr struct { uint32_t flag; char letter; } kLetters[] = {{kCheats, 'c'},  {k007, '7'},     {kDebug, 'd'},
                                                               {kForward, 'f'}, {kNatalya, 'n'}, {kBest, 'b'}};
bool Counts(uint32_t flags) { return (flags & (kCheats | k007 | kDebug)) == 0; }

struct Reference {  // a time to beat
  uint32_t ticks = 0;  // 0 none
  bool whole = false;  // the save's: whole seconds only
};

struct Attempt {
  int mission = -1;  // -1 none
  int difficulty = 0;
  uint32_t ticks = 0;
  uint32_t flags = 0;
  bool finished = false;
  Reference best[2];    // before this attempt: at the original speed, and with Faster Forward Run
  uint32_t target = 0;  // the cheat's time in seconds, 0 none
  bool in_run = false;  // part of the full run
};

using Splits = uint32_t[kRunMissions];  // each mission's own ticks, failed attempts included
uint32_t Sum(const Splits& s, int count = kRunMissions) {  // 0 when one is missing
  uint32_t sum = 0;
  for (int i = 0; i < count; ++i) {
    if (!s[i]) return 0;
    sum += s[i];
  }
  return sum;
}

struct KeptRun {
  Splits split = {};
  double real = 0;  // seconds
  int64_t when = 0;
};

struct Run {
  bool active = false, finished = false, best = false;
  int difficulty = 0;
  int current = 0;    // the mission to play next (kRunMissions when finished)
  Splits split = {};
  uint32_t lost = 0;  // failed attempts at the current mission
  uint32_t flags = 0;
  std::chrono::steady_clock::time_point start{};
  double real = 0;          // finished: seconds
  Splits before_run[2] = {};       // the best run and the best missions as the run began,
  Splits before_missions[2] = {};  // by speed
};

struct Past {
  int64_t when = 0;
  int mission = 0, difficulty = 0;
  uint32_t ticks = 0, flags = 0;
  KeptRun run;  // mission -1: a full run, ticks its total
};

std::mutex g_lock;
Attempt g_now;
bool g_armed = false;  // the clock was put back to 0: the next time it runs is a new attempt
uint32_t g_best[2][kDifficulties][kMissions] = {};  // ticks, 0 none
uint32_t g_save_best[kDifficulties][kMissions] = {};  // seconds, 0 none (the game's save)
uint32_t g_save_mark[kDifficulties][kMissions] = {};  // the save's time when it is not a solo best's (SavedByGame)
Run g_run;
KeptRun g_best_run[2][kDifficulties];
std::vector<Past> g_history;  // oldest first
bool g_loaded = false;
bool g_keep = true;  // false: the times file is there but could not be read; it is left alone

// ------------------------------------------------------------------ text ---
std::string Time(uint32_t ticks, bool hundredths = true) {
  char b[40];
  const uint32_t s = ticks / 60u, c = ticks % 60u * 100u / 60u;
  int n = s >= 3600u ? std::snprintf(b, sizeof b, "%u:%02u:%02u", s / 3600u, s / 60u % 60u, s % 60u)
                     : std::snprintf(b, sizeof b, "%02u:%02u", s / 60u, s % 60u);
  if (hundredths) std::snprintf(b + n, sizeof b - size_t(n), ".%02u", c);
  return b;
}
std::string Difference(int64_t ticks) {
  const uint64_t a = uint64_t(ticks < 0 ? -ticks : ticks);
  char b[40];
  const char* sign = ticks < 0 ? "-" : "+";
  if (a >= 3600u)
    std::snprintf(b, sizeof b, "%s%llu:%02llu.%02llu", sign, (unsigned long long)(a / 3600u),
                  (unsigned long long)(a / 60u % 60u), (unsigned long long)(a % 60u * 100u / 60u));
  else
    std::snprintf(b, sizeof b, "%s%llu.%02llu", sign, (unsigned long long)(a / 60u),
                  (unsigned long long)(a % 60u * 100u / 60u));
  return b;
}
template <size_t N>
int KeyIndex(const char* const (&keys)[N], const std::string& key) {
  for (size_t i = 0; i < N; ++i)
    if (key == keys[i]) return int(i);
  return -1;
}
int MissionIndex(const std::string& key) {
  for (int i = 0; i < kMissions; ++i)
    if (key == kNames[i].key) return i;
  return -1;
}
std::string Letters(uint32_t flags) {
  std::string s;
  for (const auto& l : kLetters)
    if (flags & l.flag) s += l.letter;
  return s.empty() ? "-" : s;
}
uint32_t FlagsOf(const std::string& letters) {
  uint32_t flags = 0;
  for (const auto& l : kLetters)
    if (letters.find(l.letter) != std::string::npos) flags |= l.flag;
  return flags;
}
std::string Seconds(uint32_t ticks) {  // three decimals: comes back as the same 60th
  char b[32];
  std::snprintf(b, sizeof b, "%.3f", double(ticks) / 60.0);
  return b;
}
bool ReadSeconds(std::istream& in, uint32_t& ticks) {
  double s = 0;
  if (!(in >> s) || !(s >= 0) || s > 360000.0) return false;
  ticks = uint32_t(std::lround(s * 60.0));
  return true;
}

bool ReadRun(std::istream& in, KeptRun& r) {  // real time, then the 18 splits
  if (!(in >> r.real)) return false;
  for (uint32_t& s : r.split)
    if (!ReadSeconds(in, s) || !s) return false;
  return true;
}
void WriteRun(std::ostream& f, const KeptRun& r) {
  char b[32];
  std::snprintf(b, sizeof b, "%.2f", r.real);
  f << b;
  for (uint32_t s : r.split) f << ' ' << Seconds(s);
}

// ----------------------------------------------------------------- files ---
std::filesystem::path TimesFile() { return UserDataRoot() / "speedrun-times.txt"; }
std::filesystem::path HistoryFile() { return UserDataRoot() / "speedrun-history.txt"; }

// What speedrun-times.txt holds.
struct Kept {
  uint32_t best[2][kDifficulties][kMissions] = {};
  KeptRun run[2][kDifficulties];
  uint32_t mark[kDifficulties][kMissions] = {};
};

// The file ends with a line "end", so one cut short is noticed. False: damaged
// (what could be read is in out).
bool ReadTimes(std::istream& f, Kept& out) {
  bool damaged = false, ended = false;
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;
    if (line == "end") {
      ended = true;
      continue;
    }
    std::istringstream in(line);
    std::string kind, speed, difficulty, mission;
    uint32_t ticks = 0;
    if (line.rfind("run ", 0) == 0) {
      KeptRun r;
      if (in >> kind >> speed >> difficulty >> r.when && ReadRun(in, r)) {
        const int s = KeyIndex(kSpeedKeys, speed), d = KeyIndex(kDifficultyKeys, difficulty);
        if (s >= 0 && d >= 0) {
          out.run[s][d] = r;
          continue;
        }
      }
    } else if (line.rfind("save ", 0) == 0) {
      if (in >> kind >> difficulty >> mission >> ticks && ticks && ticks < 1023u) {
        const int d = KeyIndex(kDifficultyKeys, difficulty), m = MissionIndex(mission);
        if (d >= 0 && m >= 0) {
          out.mark[d][m] = ticks;
          continue;
        }
      }
    } else if (in >> kind >> speed >> difficulty >> mission && kind == "best" && ReadSeconds(in, ticks) && ticks) {
      const int s = KeyIndex(kSpeedKeys, speed), d = KeyIndex(kDifficultyKeys, difficulty), m = MissionIndex(mission);
      if (s >= 0 && d >= 0 && m >= 0) {
        out.best[s][d][m] = ticks;
        continue;
      }
    }
    damaged = true;
  }
  return !damaged && ended;
}

void Lower(uint32_t& mine, uint32_t other) {
  if (other && (!mine || other < mine)) mine = other;
}
void Lower(KeptRun& mine, const KeptRun& other) {
  const uint32_t a = Sum(mine.split), b = Sum(other.split);
  if (b && (!a || b < a)) mine = other;
}
void Merge(const Kept& k) {
  for (int s = 0; s < 2; ++s)
    for (int d = 0; d < kDifficulties; ++d) {
      Lower(g_best_run[s][d], k.run[s][d]);
      for (int m = 0; m < kMissions; ++m) Lower(g_best[s][d][m], k.best[s][d][m]);
    }
  for (int d = 0; d < kDifficulties; ++d)
    for (int m = 0; m < kMissions; ++m) Lower(g_save_mark[d][m], k.mark[d][m]);
}

// A damaged file is copied aside before it is written again; what could be read is
// kept.
void LoadTimes() {
  std::error_code ec;
  const auto path = TimesFile();
  if (!std::filesystem::exists(path, ec)) return;
  std::ifstream f(path);
  if (!f) {
    g_keep = false;
    REXKRNL_WARN("GESPEEDRUN speedrun-times.txt cannot be read: it is left alone, new bests are not kept");
    return;
  }
  Kept kept;
  const bool whole = ReadTimes(f, kept);
  f.close();
  Merge(kept);
  if (!whole) {
    auto aside = UserDataRoot() / "speedrun-times-damaged.txt";
    std::filesystem::copy_file(path, aside, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) g_keep = false;
    REXKRNL_WARN("GESPEEDRUN speedrun-times.txt is damaged: what could be read is used, the file is copied to "
                 "speedrun-times-damaged.txt{}", ec ? " (failed: new bests are not kept)" : "");
  }
}

void LoadHistory() {
  std::ifstream f(HistoryFile());
  std::string line;
  while (std::getline(f, line)) {
    if (f.eof()) break;  // cut short as it was written: its time may be too
    std::istringstream in(line);
    std::string kind, flags, difficulty, mission;
    Past p;
    if (line.rfind("run ", 0) == 0) {
      if (!(in >> kind >> p.when >> flags >> difficulty) || !ReadRun(in, p.run)) continue;
      p.flags = FlagsOf(flags);
      p.mission = -1;
      p.difficulty = KeyIndex(kDifficultyKeys, difficulty);
      p.ticks = Sum(p.run.split);
      if (p.difficulty >= 0) g_history.push_back(p);
      continue;
    }
    if (!(in >> kind >> p.when >> flags >> difficulty >> mission) || kind != "mission" || !ReadSeconds(in, p.ticks))
      continue;
    p.flags = FlagsOf(flags);
    p.mission = MissionIndex(mission);
    p.difficulty = difficulty == "007" ? 3 : KeyIndex(kDifficultyKeys, difficulty);
    if (p.mission >= 0 && p.difficulty >= 0) g_history.push_back(p);
  }
}

void Load() {
  if (g_loaded) return;
  g_loaded = true;
  LoadTimes();
  LoadHistory();
  // A best that is only in the history: the times file was lost or not written.
  for (const Past& p : g_history) {
    if (!Counts(p.flags) || p.difficulty >= kDifficulties) continue;
    const int s = (p.flags & kForward) ? 1 : 0;
    if (p.mission < 0) Lower(g_best_run[s][p.difficulty], p.run);
    else Lower(g_best[s][p.difficulty][p.mission], p.ticks);
  }
}

// Written to a file of its own first, then put in the old one's place.
void SaveTimes() {
  if (!g_keep) return;
  const auto path = TimesFile();
  if (std::ifstream f(path); f) {  // another copy of the game may have written since
    Kept kept;
    ReadTimes(f, kept);
    Merge(kept);
  }
  auto temp = path;
  temp += ".tmp";
  bool ok = false;
  {
    std::ofstream f(temp, std::ios::trunc);
    f << "# GoldenEye 007 best times (Help & Options > Speedrun): original speed or with Faster Forward Run,\n"
         "# difficulty, mission, seconds. run: the best full run, when (unix time), real time, each mission.\n"
         "# save: a time in the game's own save that is not a solo best (co-op, debug menu, Faster Forward Run).\n";
    for (int s = 0; s < 2; ++s)
      for (int d = 0; d < kDifficulties; ++d)
        for (int m = 0; m < kMissions; ++m)
          if (g_best[s][d][m])
            f << "best " << kSpeedKeys[s] << ' ' << kDifficultyKeys[d] << ' ' << kNames[m].key << ' '
              << Seconds(g_best[s][d][m]) << '\n';
    for (int s = 0; s < 2; ++s)
      for (int d = 0; d < kDifficulties; ++d)
        if (Sum(g_best_run[s][d].split)) {
          f << "run " << kSpeedKeys[s] << ' ' << kDifficultyKeys[d] << ' ' << g_best_run[s][d].when << ' ';
          WriteRun(f, g_best_run[s][d]);
          f << '\n';
        }
    for (int d = 0; d < kDifficulties; ++d)
      for (int m = 0; m < kMissions; ++m)
        if (g_save_mark[d][m]) f << "save " << kDifficultyKeys[d] << ' ' << kNames[m].key << ' ' << g_save_mark[d][m] << '\n';
    f << "end\n";
    f.flush();
    ok = f.good();
  }
  std::error_code ec;
  if (ok) std::filesystem::rename(temp, path, ec);
  if (!ok || ec) REXKRNL_WARN("GESPEEDRUN speedrun-times.txt could not be written");
}

void AppendHistory(const Past& p) {
  g_history.push_back(p);
  std::error_code ec;
  const bool fresh = !std::filesystem::exists(HistoryFile(), ec);
  bool cut = false;  // the last line was cut short: not to be joined to this one
  if (std::ifstream last(HistoryFile(), std::ios::binary | std::ios::ate); last && last.tellg() > 0) {
    last.seekg(-1, std::ios::end);
    cut = last.get() != '\n';
  }
  std::ofstream f(HistoryFile(), std::ios::app);
  if (cut) f << '\n';
  if (fresh)
    f << "# GoldenEye 007 completed missions (Help & Options > Speedrun): when (unix time), notes (b a new best,\n"
         "# c cheats, 7 007 mode, d debug menu, f Faster Forward Run, n Natalya's help), difficulty, mission, seconds.\n"
         "# run: a finished full run, when, notes, difficulty, real time, then each mission from Dam to Cradle.\n";
  if (p.mission < 0) {
    f << "run " << p.when << ' ' << Letters(p.flags) << ' ' << kDifficultyKeys[p.difficulty] << ' ';
    WriteRun(f, p.run);
    f << '\n';
  } else {
    f << "mission " << p.when << ' ' << Letters(p.flags) << ' ' << (p.difficulty == 3 ? "007" : kDifficultyKeys[p.difficulty])
    << ' ' << kNames[p.mission].key << ' ' << Seconds(p.ticks) << '\n';
  }
  if (!f.flush()) REXKRNL_WARN("GESPEEDRUN speedrun-history.txt could not be written");
}

// ------------------------------------------------------------------ game ---
// The solo mission being played, or -1.
int SoloMission(uint8_t* base) {
  const uint32_t stage = LD32(base, kStage);
  if (stage == kTitleStage || stage >= 0x40u || ge::coop::g_net) return -1;
  if (LD32(base, ge::mp::kPlayerTable) == 0 || LD32(base, ge::mp::kPlayerTable + 4u) != 0) return -1;
  if (LD32(base, 0x8272B36Cu) == 2) return -1;  // a match
  for (uint32_t row = 0; row < 40; ++row) {
    if (LD32(base, kMissionTable + 28u * row + 8u) != stage) continue;
    const int index = int32_t(LD32(base, kMissionTable + 28u * row + 20u));
    if (index >= 0 && index < kMissions) return index;
  }
  return -1;
}

uint32_t FlagsNow(uint8_t* base, int mission, int difficulty) {
  uint32_t flags = 0;
  bool cheats = LD32(base, kCheatsOn) != 0;
  for (uint32_t i = 1; i <= 80 && !cheats; ++i) cheats = base[kCheatChosen + i] != 0;
  if (cheats) flags |= kCheats;
  if (difficulty > 2) flags |= k007;
  if (REXCVAR_GET(ge_debug_menu)) flags |= kDebug;
  if (REXCVAR_GET(ge_fast_forward_run)) flags |= kForward;
  if (REXCVAR_GET(ge_help_natalya) && (mission == kTrain || mission == kJungle)) flags |= kNatalya;
  return flags;
}

// The time to beat: ours, or the save's where that is better (or ours is not there
// yet). The save does not say how its time was made, so only the original speed
// takes it, and not when co-op, the debug menu or Faster Forward Run left it there.
Reference BestOf(int speed, int difficulty, int mission) {
  Reference r;
  r.ticks = g_best[speed][difficulty][mission];
  const uint32_t fast = g_best[1][difficulty][mission];
  uint32_t save = speed == 0 ? g_save_best[difficulty][mission] : 0;
  if (save && ((fast && fast / 60u == save) || save == g_save_mark[difficulty][mission])) save = 0;
  if (save && (!r.ticks || r.ticks / 60u > save)) {
    r.ticks = save * 60u;
    r.whole = true;
  }
  return r;
}

double RealTime(const Run& r) {
  if (!r.active) return 0;
  return r.finished ? r.real : std::chrono::duration<double>(std::chrono::steady_clock::now() - r.start).count();
}

void BeginRun(int difficulty) {
  if (g_run.active && !g_run.finished && g_run.current > 0)
    REXKRNL_INFO("GESPEEDRUN the run before was given up after {} missions", g_run.current);
  g_run = {};
  g_run.active = true;
  g_run.difficulty = difficulty;
  g_run.start = std::chrono::steady_clock::now();
  for (int s = 0; s < 2; ++s) {
    std::memcpy(g_run.before_run[s], g_best_run[s][difficulty].split, sizeof(Splits));
    std::memcpy(g_run.before_missions[s], g_best[s][difficulty], sizeof(Splits));  // (the first 18)
  }
  REXKRNL_INFO("GESPEEDRUN a full run begins ({})", kDifficultyNames[difficulty]);
}

// The attempt ended without the mission complete: its time is lost to the run.
void DropAttempt() {
  if (g_now.mission >= 0 && !g_now.finished && g_now.in_run) {
    g_run.lost += g_now.ticks;
    REXKRNL_INFO("GESPEEDRUN {} not completed: {} added to the run", kNames[g_now.mission].name, Time(g_now.ticks));
  }
  g_now = {};
}

// The run's current mission is complete.
void Split(uint32_t ticks) {
  Run& r = g_run;
  r.split[r.current++] = r.lost + ticks;
  r.lost = 0;
  if (r.current < kRunMissions) return;
  r.real = RealTime(r);
  r.finished = true;
  Past p;
  p.when = int64_t(std::time(nullptr));
  p.mission = -1;
  p.difficulty = r.difficulty;
  p.ticks = Sum(r.split);
  std::memcpy(p.run.split, r.split, sizeof(Splits));
  p.run.real = r.real;
  p.run.when = p.when;
  KeptRun& kept = g_best_run[(r.flags & kForward) ? 1 : 0][r.difficulty];
  const uint32_t before = Sum(kept.split);
  if (Counts(r.flags) && (!before || p.ticks < before)) {
    r.best = true;
    r.flags |= kBest;
    kept = p.run;
    SaveTimes();
  }
  p.flags = r.flags;
  AppendHistory(p);
  REXKRNL_INFO("GESPEEDRUN full run ({}) finished in {} [{}]", kDifficultyNames[r.difficulty], Time(p.ticks),
               Letters(r.flags));
}

void Finish(uint32_t ticks) {
  Attempt& a = g_now;
  a.finished = true;
  a.ticks = ticks;
  const int speed = (a.flags & kForward) ? 1 : 0;
  if (Counts(a.flags)) {
    uint32_t& kept = g_best[speed][a.difficulty][a.mission];
    const Reference& was = a.best[speed];
    if (!was.ticks || (was.whole ? ticks / 60u * 60u <= was.ticks : ticks < was.ticks)) a.flags |= kBest;
    if (!kept || ticks < kept) {
      kept = ticks;
      SaveTimes();
    }
  }
  AppendHistory({int64_t(std::time(nullptr)), a.mission, a.difficulty, ticks, a.flags});
  REXKRNL_INFO("GESPEEDRUN {} ({}) completed in {} [{}]", kNames[a.mission].name, a.difficulty, Time(ticks),
               Letters(a.flags));
  if (a.in_run) Split(ticks);
}

}  // namespace

void ReadSaveBests(PPCContext& ctx, uint8_t* base) {
  uint32_t seconds[kDifficulties][kMissions] = {};
  for (int d = 0; d < kDifficulties; ++d)
    for (int m = 0; m < kMissions; ++m) {
      ge::coop::GuestFrame call(ctx);
      sub_820EA630(ctx, base);  // the player's save
      ctx.r4.s64 = m;
      ctx.r5.s64 = d;
      sub_820E92C0(ctx, base);
      const uint32_t s = ctx.r3.u32;
      seconds[d][m] = s < 1023u ? s : 0u;  // 1023: done, without a time
    }
  std::lock_guard l(g_lock);
  Load();
  std::memcpy(g_save_best, seconds, sizeof seconds);
}

// The game records a mission in the player's save (co-op's end does it too): a time
// that is not a solo best is remembered, so it is not taken for one.
void SavedByGame(PPCContext& ctx, uint8_t* base, void (*record)(PPCContext&, uint8_t*)) {
  const uint32_t row = LD32(base, 0x8272B374u), difficulty = LD32(base, 0x8272B378u);
  const int mission = row < 40 ? int32_t(LD32(base, kMissionTable + 28u * row + 20u)) : -1;
  auto saved = [&]() -> uint32_t {
    ge::coop::GuestFrame call(ctx);
    sub_820EA630(ctx, base);  // the player's save
    ctx.r4.s64 = mission;
    ctx.r5.u64 = difficulty;
    sub_820E92C0(ctx, base);
    return ctx.r3.u32;
  };
  if (mission < 0 || mission >= kMissions || difficulty >= uint32_t(kDifficulties)) return record(ctx, base);
  const uint32_t before = saved();
  record(ctx, base);
  const uint32_t after = saved();
  if (after == before || after == 0 || after >= 1023u) return;
  std::lock_guard l(g_lock);
  Load();
  const bool solo = g_now.mission == mission && g_now.difficulty == int(difficulty);
  if (solo && Counts(g_now.flags) && !(g_now.flags & kForward)) return;
  g_save_mark[difficulty][mission] = after;
  SaveTimes();
  REXKRNL_INFO("GESPEEDRUN the save's time for {} ({} s) is not a solo best", kNames[mission].name, after);
}

void LevelBegin() {
  std::lock_guard l(g_lock);
  DropAttempt();  // restarted
  g_armed = true;
}

void Tick(PPCContext& ctx, uint8_t* base) {
  const int mission = SoloMission(base);
  if (mission < 0) {
    std::lock_guard l(g_lock);
    // The time stays up on the mission's report (menus 13 and 14; 24 is between two).
    const uint32_t menu = LD32(base, kMenu);
    if (g_now.mission >= 0 && (!g_now.finished || (menu < 12 || menu > 14) && menu != 24)) DropAttempt();
    return;
  }
  const uint32_t clock = LD32(base, kClock);
  const int difficulty = int32_t(LD32(base, kDifficulty));
  bool begin = false;
  {
    std::lock_guard l(g_lock);
    begin = g_armed && clock != 0 && difficulty >= 0 && difficulty <= 3;
  }
  if (begin) {
    ReadSaveBests(ctx, base);
    std::lock_guard l(g_lock);
    g_armed = false;
    g_now = {};
    g_now.mission = mission;
    g_now.difficulty = difficulty;
    if (difficulty < kDifficulties) {
      for (int s = 0; s < 2; ++s) g_now.best[s] = BestOf(s, difficulty, mission);
      const uint32_t at = kCheatTimes + uint32_t(mission * 3 + difficulty) * 2u;
      g_now.target = uint32_t(base[at] << 8 | base[at + 1]);
    }
  }
  std::lock_guard l(g_lock);
  if (begin) {
    if (mission == 0 && difficulty < kDifficulties && rex::cvar::GetFlagByName("ge_speedrun_show") == "run")
      BeginRun(difficulty);
    g_now.in_run = g_run.active && !g_run.finished && mission == g_run.current && difficulty == g_run.difficulty;
  }
  if (g_now.mission != mission || g_now.finished) return;
  g_now.ticks = clock;
  g_now.flags |= FlagsNow(base, mission, difficulty);
  if (g_now.in_run) g_run.flags |= g_now.flags;
}

void MissionEnd(PPCContext& ctx, uint8_t* base) {
  if (SoloMission(base) < 0) return;
  bool complete;
  {
    ge::coop::GuestFrame call(ctx);
    sub_820CC338(ctx, base);  // every objective of this difficulty
    complete = ctx.r3.u32 != 0 && LD32(base, kBondKia) == 0;
  }
  std::lock_guard l(g_lock);
  if (complete && g_now.mission >= 0 && !g_now.finished) Finish(LD32(base, kClock));
}

// --------------------------------------------------------------- overlay ---
namespace {

constexpr ImU32 kText = IM_COL32(236, 222, 180, 255);  // as Show FPS
constexpr ImU32 kMuted = IM_COL32(176, 168, 146, 255);
constexpr ImU32 kAhead = IM_COL32(110, 210, 120, 255);
constexpr ImU32 kBehind = IM_COL32(240, 90, 74, 255);
constexpr ImU32 kGold = IM_COL32(245, 196, 70, 255);

float Width(ImFont* font, float size, const std::string& s) {
  return font->CalcTextSizeA(size, FLT_MAX, 0.0f, s.c_str()).x;
}
// Right-aligned, every digit as wide as a 0, so a running time does not jiggle.
void Digits(ImDrawList* dl, ImFont* font, float size, float right, float y, ImU32 color, const std::string& s,
            float shadow) {
  const float digit = Width(font, size, "0");
  float w = 0;
  auto step = [&](char c) { return c >= '0' && c <= '9' ? digit : Width(font, size, std::string(1, c)); };
  for (char c : s) w += step(c);
  float x = right - w;
  for (char c : s) {
    const std::string one(1, c);
    const float at = x + (step(c) - Width(font, size, one)) * 0.5f;
    if (shadow > 0) dl->AddText(font, size, ImVec2(at + shadow, y + shadow), IM_COL32(0, 0, 0, 200), one.c_str());
    dl->AddText(font, size, ImVec2(at, y), color, one.c_str());
    x += step(c);
  }
}

struct Line {
  std::string label, value;
  ImU32 color = kText;
};

const char* NotKept(uint32_t flags) {
  return (flags & kCheats) ? "CHEATS: NOT KEPT" : (flags & k007) ? "007 MODE: NOT KEPT" : (flags & kDebug) ? "DEBUG MENU: NOT KEPT" : "";
}

// The full run's panel: the run's time, this mission's, five splits and what the
// run is measured against.
void DrawRun(float w, float margin, float top, float size, ImFont* font, const Attempt& a, const Run& r, bool report) {
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  const int speed = (r.flags & kForward) ? 1 : 0;
  const bool by_missions = rex::cvar::GetFlagByName("ge_speedrun_compare") == "missions";
  const Splits& aim = by_missions ? r.before_missions[speed] : r.before_run[speed];
  uint32_t total = r.lost + (a.in_run && !a.finished ? a.ticks : 0);
  for (int i = 0; i < r.current; ++i) total += r.split[i];

  const float small = std::max(11.0f, size * 0.62f), pad = size * 0.4f, row = small * 1.25f;
  const float time_w = Width(font, small, "0:00:00.00"), diff_w = Width(font, small, "+00:00.00");
  const float width = Width(font, small, "Surface 2") + time_w + diff_w + small * 1.6f;
  constexpr int kRows = 5;
  const bool failed_time = r.lost != 0;
  const char* why = NotKept(r.flags);
  const int extra = (failed_time ? 1 : 0) + (*why ? 1 : 0) + (r.best ? 1 : 0);
  const float height = pad + row + size * 1.15f + row + pad * 0.6f + row * float(kRows + extra) + pad * 0.4f + row + pad;
  const ImVec2 lo(w - margin * 0.5f - width - pad * 2.0f, top), hi(w - margin * 0.5f, top + height);
  dl->AddRectFilled(lo, hi, IM_COL32(12, 12, 10, report ? 225 : 160), size * 0.15f);
  const float x = lo.x + pad, right = hi.x - pad;
  float y = lo.y + pad * 0.7f;
  auto text = [&](const std::string& s, ImU32 c) { dl->AddText(font, small, ImVec2(x, y), c, s.c_str()); };

  text(std::string("FULL RUN, ") + kDifficultyNames[r.difficulty], kMuted);
  y += row;
  Digits(dl, font, size, right, y, r.best ? kGold : kText, Time(total), 0);
  y += size * 1.15f;
  text("Real time", kMuted);
  Digits(dl, font, small, right, y, kMuted, Time(uint32_t(RealTime(r) * 60.0)), 0);
  y += row + pad * 0.6f;

  uint32_t sum = 0;
  const int first = std::clamp(r.current - kRows / 2, 0, kRunMissions - kRows);
  for (int i = 0; i < kRunMissions; ++i) {
    const bool done = i < r.current, current = i == r.current;
    if (done) sum += r.split[i];
    const uint32_t target = Sum(aim, i + 1);  // the comparison's time after this mission
    if (i < first || i >= first + kRows) continue;
    if (current) dl->AddRectFilled(ImVec2(lo.x, y - small * 0.1f), ImVec2(hi.x, y + row - small * 0.1f), IM_COL32(236, 222, 180, 34));
    text(kNames[i].name, done || current ? kText : kMuted);
    Digits(dl, font, small, right, y, done ? kText : kMuted, done ? Time(sum) : target ? Time(target) : "-", 0);
    // The difference once done, and for the current one from ten seconds before.
    const uint32_t mine = done ? sum : total;
    if (target && (done || (current && total + 600u > target))) {
      const int64_t d = int64_t(mine) - int64_t(target);
      const uint32_t alone = r.before_missions[speed][i];
      const bool gold = done && Counts(r.flags) && alone && r.split[i] < alone;  // the mission's best yet
      Digits(dl, font, small, right - time_w - small * 0.5f, y, gold ? kGold : d <= 0 ? kAhead : kBehind, Difference(d), 0);
    }
    y += row;
  }
  if (failed_time) {
    text("Failed attempts", kMuted);
    Digits(dl, font, small, right, y, kBehind, Time(r.lost), 0);
    y += row;
  }
  if (*why) text(why, kBehind), y += row;
  if (r.best) text("NEW BEST RUN", kGold), y += row;
  y += pad * 0.4f;
  const uint32_t goal = Sum(aim);
  text(by_missions ? "Best missions" : r.best ? "Previous best" : "Best run", kMuted);
  Digits(dl, font, small, right, y, kMuted, goal ? Time(goal) : "-", 0);
}

}  // namespace

void Draw(float w, float h, ImFont* font) {
  const std::string show = rex::cvar::GetFlagByName("ge_speedrun_show");
  if (show != "timer" && show != "best" && show != "run") return;
  Attempt a;
  Run run;
  {
    std::lock_guard l(g_lock);
    a = g_now;
    run = g_run;
  }
  if (a.mission < 0) return;
  uint32_t shown = 0;
  auto* ks = rex::system::kernel_state();
  const bool report = a.finished && ks && ks->memory() &&
                      LD32(ks->memory()->virtual_membase(), kStage) == kTitleStage;
  if (!report && !ge::MissionTime(shown)) return;

  const std::string size_name = rex::cvar::GetFlagByName("ge_speedrun_size");
  const float size = std::max(13.0f, h * 0.034f) * (size_name == "small" ? 0.75f : size_name == "large" ? 1.4f : 1.0f);
  const float margin = std::max(8.0f, h * 0.018f);
  // Below Show FPS's place, whether or not that is on, so it never moves.
  const float top = std::max(16.0f, h * 0.03f) * 1.5f;
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  if (show == "run" && run.active && a.in_run) {
    DrawRun(w, margin, top, size, font, a, run, report);
    return;
  }
  const int speed = (a.flags & kForward) ? 1 : 0;
  const bool best_now = (a.flags & kBest) != 0;
  const ImU32 time_color = best_now ? kGold : kText;
  if (show == "timer" && !report) {
    Digits(dl, font, size, w - margin, top, time_color, Time(a.ticks), std::max(1.0f, size * 0.06f));
    return;
  }

  std::vector<Line> lines;
  const Reference& best = a.best[speed];
  if (const char* why = NotKept(a.flags); *why) lines.push_back({why, "", kBehind});
  if (best_now) lines.push_back({"NEW BEST", "", kGold});
  if (show == "run") lines.push_back({run.active && !run.finished ? "Not part of the run" : "Start Dam to begin a run", "", kMuted});
  if (a.difficulty < kDifficulties) {
    if (best.ticks || !a.finished)
      lines.push_back({std::string(a.finished ? "Previous best" : "Best") + (speed ? " (fast run)" : ""), best.ticks ? Time(best.ticks, !best.whole) : "-", kMuted});
    // The difference, from ten seconds before the best on and at the end.
    if (best.ticks && (a.finished || a.ticks + 600u > best.ticks)) {
      const int64_t d = int64_t(a.ticks) - int64_t(best.ticks);
      lines.push_back({"", Difference(d), d <= 0 ? kAhead : kBehind});
    }
    if (a.target) {
      const bool made = a.ticks / 60u <= a.target;  // the game's own test
      lines.push_back({"Cheat target", Time(a.target * 60u, false), a.finished && made ? kAhead : made ? kMuted : kBehind});
    }
  }
  const float small = std::max(11.0f, size * 0.62f), pad = size * 0.4f, row = small * 1.25f;
  float width = Width(font, size, "00:00.00") * 1.05f;
  for (const Line& l : lines) width = std::max(width, Width(font, small, l.label) + Width(font, small, l.value) + small);
  const ImVec2 hi(w - margin * 0.5f, top + pad + size * 1.05f + row * float(lines.size()) + pad);
  const ImVec2 lo(hi.x - width - pad * 2.0f, top);
  dl->AddRectFilled(lo, hi, IM_COL32(12, 12, 10, report ? 225 : 150), size * 0.15f);
  Digits(dl, font, size, hi.x - pad, lo.y + pad * 0.7f, time_color, Time(a.ticks), 0);
  float y = lo.y + pad * 0.7f + size * 1.1f;
  for (const Line& l : lines) {
    dl->AddText(font, small, ImVec2(lo.x + pad, y), l.value.empty() ? l.color : kMuted, l.label.c_str());
    Digits(dl, font, small, hi.x - pad, y, l.color, l.value, 0);
    y += row;
  }
}

// ----------------------------------------------------------------- pages ---
const char* MissionName(int mission) { return kNames[std::clamp(mission, 0, kMissions - 1)].name; }
const char* DifficultyName(int difficulty) { return kDifficultyNames[std::clamp(difficulty, 0, kDifficulties - 1)]; }

std::string BestText(int mission, int difficulty) {
  std::lock_guard l(g_lock);
  Load();
  const Reference r = BestOf(REXCVAR_GET(ge_fast_forward_run) ? 1 : 0, difficulty, mission);
  return r.ticks ? Time(r.ticks, !r.whole) : "-";
}

FullRun BestRun(int difficulty) {
  std::lock_guard l(g_lock);
  Load();
  const int speed = REXCVAR_GET(ge_fast_forward_run) ? 1 : 0;
  FullRun out;
  const KeptRun& r = g_best_run[speed][difficulty];
  if (const uint32_t total = Sum(r.split)) {
    out.total = Time(total);
    out.real = Time(uint32_t(r.real * 60.0));
    const std::time_t t = std::time_t(r.when);
    char day[24] = "-";
    if (const std::tm* tm = std::localtime(&t)) std::strftime(day, sizeof day, "%d %b %Y", tm);
    out.when = day;
  }
  uint32_t sum = 0;
  int have = 0;
  for (int m = 0; m < kRunMissions; ++m)
    if (const uint32_t t = g_best[speed][difficulty][m]) sum += t, ++have;
  if (have) out.together = Time(sum);
  if (have && have < kRunMissions) out.together += "  (" + std::to_string(have) + " of 18)";
  return out;
}

std::string RunSplitText(int mission, int difficulty) {
  std::lock_guard l(g_lock);
  Load();
  const KeptRun& r = g_best_run[REXCVAR_GET(ge_fast_forward_run) ? 1 : 0][difficulty];
  if (mission < 0 || mission >= kRunMissions || !Sum(r.split)) return "-";
  return Time(r.split[mission]) + "   " + Time(Sum(r.split, mission + 1));
}

std::vector<Recent> RecentTimes(int count) {
  std::lock_guard l(g_lock);
  Load();
  std::vector<Recent> out;
  for (size_t i = g_history.size(); i-- > 0 && int(out.size()) < count;) {
    const Past& p = g_history[i];
    Recent r;
    r.what = std::string(p.mission < 0 ? "Full Run" : kNames[p.mission].name) + ", " + (p.difficulty == 3 ? "007" : kDifficultyNames[p.difficulty]);
    std::string note = (p.flags & kCheats) ? "cheats" : (p.flags & kDebug) ? "debug" : (p.flags & kBest) ? "best" : "";
    if (note.empty()) {
      const std::time_t t = std::time_t(p.when);
      char day[16] = "";
      if (const std::tm* tm = std::localtime(&t)) std::strftime(day, sizeof day, "%d %b", tm);
      note = day;
    }
    r.time = Time(p.ticks) + "  " + note + ((p.flags & kForward) ? " F" : "");
    out.push_back(r);
  }
  return out;
}

bool AnyTimes() {
  std::lock_guard l(g_lock);
  Load();
  if (!g_history.empty()) return true;
  for (const auto& s : g_best)
    for (const auto& d : s)
      for (uint32_t t : d)
        if (t) return true;
  return false;
}

// The files are set aside, not deleted: one reset can be taken back by hand. What
// the game's save holds from co-op and the like stays noted.
bool ResetTimes() {
  std::lock_guard l(g_lock);
  Load();
  const auto times = TimesFile(), history = HistoryFile();
  auto old = [](const std::filesystem::path& p) { return p.parent_path() / (p.stem().string() + "-old.txt"); };
  std::error_code ec, back;
  const bool had = std::filesystem::exists(times, ec);
  if (had) std::filesystem::rename(times, old(times), ec);
  if (!ec && std::filesystem::exists(history, ec)) {
    std::filesystem::rename(history, old(history), ec);
    if (ec && had) std::filesystem::rename(old(times), times, back);
  }
  if (ec) {
    REXKRNL_WARN("GESPEEDRUN the files could not be set aside: the times are kept");
    return false;
  }
  std::memset(g_best, 0, sizeof g_best);
  for (auto& speed : g_best_run)
    for (auto& r : speed) r = {};
  g_history.clear();
  g_keep = true;
  bool marked = false;
  for (const auto& d : g_save_mark)
    for (uint32_t m : d) marked |= m != 0;
  if (marked) SaveTimes();
  REXKRNL_INFO("GESPEEDRUN times reset (the old files are speedrun-times-old.txt and speedrun-history-old.txt)");
  return true;
}

}  // namespace ge::speedrun

// Records the mission in the player's save, at its end.
extern "C" REX_FUNC(sub_82108D50) {
  ge::speedrun::SavedByGame(ctx, base, [](PPCContext& c, uint8_t* b) { __imp__sub_82108D50(c, b); });
}
