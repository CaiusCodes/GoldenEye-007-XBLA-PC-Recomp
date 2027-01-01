// ge_report.cpp - bug reports for a play session (ge_bug_reports, off by default).
//
// F8 marks the moment: a number on the screen, a picture, and in the record
// what every Bond and guard was doing. The record goes on all the time, so the
// seconds before the key are in it too:
//
//   <exe>\reports\<date time>\session.txt   four lines a second in a mission, with
//                                           the marks and what was noticed by itself
//   <exe>\screenshots\bug-NN-<time>.bmp     the picture of mark NN
//
// Noticed by itself (lines "AUTO"): a frame that took long, a Bond or guard who
// jumped from one place to another, a place that is no number.
//
// When the game's thread stands still for a quarter of a second in a mission or a menu, the log
// says where: the game's own call chain, a few times (Watch).
//
// Only reads the game's memory; the game and what goes over the network are the
// same with and without it.

#include "ge_report.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <excpt.h>
#include <windows.h>
#endif

#include <imgui.h>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging/api.h>
#include <rex/system/thread_state.h>

#include "ge_coop.h"
#include "ge_guarded_read.h"
#include "ge_init.h"  // PPCContext
#include "ge_mp_players.h"

REXCVAR_DEFINE_BOOL(ge_bug_reports, false, "Debug",
                    "F8 marks a bug (picture and state), and the session is recorded in <exe>\\reports");

namespace ge::report {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kStage = 0x82423E00u, kLevelFrame = 0x82F1E71Cu, kCameraMode = 0x82F1F920u;
constexpr uint32_t kMenu = 0x8272B35Cu, kPropList = 0x82F3038Cu, kAlarmTimer = 0x82F34354u;
constexpr uint32_t kObjectiveStatus = 0x82F1FCBCu, kClassic = 0x82F0DF11u;
constexpr int kPlayers = 4;
constexpr float kBondJump = 150.f, kGuardJump = 200.f;  // units (cm) between two looks a frame or so apart

std::mutex g_lock;  // the message on the screen (the overlay draws on another thread)
std::string g_text;
Clock::time_point g_text_at{};

std::FILE* g_file = nullptr;  // written by a thread of its own: a busy disk or a virus scanner can
                              // hold a write for a second, and the game must not wait for it
struct Lines {  // never destroyed: that thread still waits on them when the program ends
  std::mutex lock;
  std::condition_variable wake;
  std::string text;
};
Lines& g_lines = *new Lines;
int g_marks = 0;

uint32_t LD32(const uint8_t* base, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, base + at, 4);
  return __builtin_bswap32(v);
}
float LDF(const uint8_t* base, uint32_t at) {
  const uint32_t v = LD32(base, at);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
bool Ok(uint32_t at) { return at >= 0x40000000u && at < 0xC0000000u && (at & 3) == 0; }

std::string Now(const char* format) {
  const std::time_t t = std::time(nullptr);
  std::tm tm{};
#if defined(_WIN32)
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  char text[40];
  std::strftime(text, sizeof(text), format, &tm);
  return text;
}

void Write(const std::string& line) {
  if (!g_file) return;
  std::lock_guard l(g_lines.lock);
  g_lines.text += Now("%H:%M:%S") + " " + line + "\n";
  g_lines.wake.notify_one();
}

void WriteLines() {
  for (;;) {
    std::string text;
    {
      std::unique_lock l(g_lines.lock);
      g_lines.wake.wait(l, [] { return !g_lines.text.empty(); });
      text.swap(g_lines.text);
    }
    std::fwrite(text.data(), 1, text.size(), g_file);
    std::fflush(g_file);
  }
}

void Open() {
  static bool tried = false;
  if (tried) return;
  tried = true;
  std::error_code ec;
  const auto dir = rex::filesystem::GetExecutableFolder() / "reports" / Now("%Y-%m-%d %H-%M-%S");
  std::filesystem::create_directories(dir, ec);
#if defined(_WIN32)
  g_file = _wfopen((dir / "session.txt").c_str(), L"w");
#else
  g_file = std::fopen((dir / "session.txt").c_str(), "w");
#endif
  if (!g_file) {
    REXLOG_WARN("GEREPORT cannot write the session's record");
    return;
  }
  std::thread(WriteLines).detach();
  Write("record starts; F8 marks a bug");
  REXLOG_INFO("GEREPORT the session is recorded; F8 marks a bug");
}

std::string Place(const uint8_t* base, uint32_t prop) {
  return fmt::format("({:.0f} {:.0f} {:.0f})", LDF(base, prop + 12), LDF(base, prop + 16), LDF(base, prop + 20));
}

uint32_t Player(const uint8_t* base, int i) {
  const uint32_t p = LD32(base, ge::mp::kPlayerTable + 4u * uint32_t(i));
  return Ok(p) ? p : 0;
}
uint32_t PlayerProp(const uint8_t* base, int i) {
  const uint32_t p = Player(base, i), prop = p ? LD32(base, p + 428) : 0;
  return Ok(prop) ? prop : 0;
}

template <class F>
void EachGuard(const uint8_t* base, F&& f) {
  uint32_t prop = LD32(base, kPropList);
  for (int n = 0; Ok(prop) && n < 1000; ++n, prop = LD32(base, prop + 40)) {
    if (base[prop] != 3) continue;
    const uint32_t chr = LD32(base, prop + 8);
    if (Ok(chr)) f(prop, chr);
  }
}

std::string State(const uint8_t* base, bool all) {
  int guards = 0, dead = 0;
  EachGuard(base, [&](uint32_t, uint32_t chr) { ++(base[chr + 7] == 4 || base[chr + 7] == 5 ? dead : guards); });
  std::string s = fmt::format("mission {} frame {} camera {} {} {} guards {} dying {} alarm {} objectives", LD32(base, kStage),
                              LD32(base, kLevelFrame), LD32(base, kCameraMode), base[kClassic] ? "classic" : "remastered",
                              ge::coop::g_net ? (ge::coop::NetIsHost() ? "co-op host" : "co-op guest") : "no co-op", guards,
                              dead, int32_t(LD32(base, kAlarmTimer)) > 0 ? "on" : "off");
  for (uint32_t i = 0; i < 6; ++i) s += fmt::format(" {}", int32_t(LD32(base, kObjectiveStatus + 4 * i)));
  for (int i = 0; i < kPlayers; ++i) {
    const uint32_t p = Player(base, i), prop = PlayerProp(base, i);
    if (!p || !prop) continue;
    s += fmt::format(" | P{}{} {} health {:.2f}{} watch {}", i + 1,
                     int32_t(LD32(base, p + 8528)) >= 0 ? " (here)" : "", Place(base, prop), LDF(base, p + 484), LD32(base, p + 480) ? " DOWN" : "", LD32(base, p + 744));
  }
  if (all)
    EachGuard(base, [&](uint32_t prop, uint32_t chr) {
      s += fmt::format("\n    guard {:08X} number {} body {} {} action {} flags {:08X} damage {:.2f} shown {}", prop,
                       LD32(base, chr) >> 16, base[chr + 15], Place(base, prop), base[chr + 7], LD32(base, chr + 20),
                       LDF(base, chr + 252), (base[prop + 1] & 2) != 0 ? 1 : 0);
    });
  return s;
}

struct Seen {
  float x, y, z;
  Clock::time_point at;
};
std::map<uint32_t, Seen> g_seen;  // a Bond's or guard's prop -> where it was at the last look

void Look(const uint8_t* base, uint32_t prop, float most, const std::string& who, Clock::time_point now) {
  const Seen s{LDF(base, prop + 12), LDF(base, prop + 16), LDF(base, prop + 20), now};
  static int told = 0;
  const auto it = g_seen.find(prop);
  if (it != g_seen.end() && told < 2000 && now - it->second.at < std::chrono::milliseconds(120)) {
    const float d = std::sqrt((s.x - it->second.x) * (s.x - it->second.x) + (s.y - it->second.y) * (s.y - it->second.y) +
                              (s.z - it->second.z) * (s.z - it->second.z));
    if (!(d < most)) {  // (also for no number)
      ++told;
      Write(fmt::format("AUTO {} jumped {:.0f} from ({:.0f} {:.0f} {:.0f}) to {}", who, d, it->second.x, it->second.y,
                        it->second.z, Place(base, prop)));
    }
  }
  g_seen[prop] = s;
}

void Mark(const uint8_t* base) {
  ++g_marks;
  const std::string name = fmt::format("bug-{:02}-{}", g_marks, Now("%H-%M-%S"));
  rex::cvar::SetFlagByName("gpu_native_screenshot", name);
  Write(fmt::format("==== BUG {} marked, picture {} ====\n    {}", g_marks, name, State(base, LD32(base, kStage) != 90)));
  REXLOG_WARN("GEREPORT ==== BUG {} marked ({}): mission {}, level frame {} ====", g_marks, name, LD32(base, kStage),
              LD32(base, kLevelFrame));
  std::lock_guard l(g_lock);
  g_text = fmt::format("BUG {} MARKED  {}", g_marks, Now("%H:%M"));
  g_text_at = Clock::now();
}

// A 1.2 s freeze in Depot (2026-12-31) left no trace: nothing was loaded and the picture's
// thread went on. This thread looks at the game's one while it stands still.
std::atomic<int64_t> g_beat{0};  // the game thread's last Tick in a mission or menu (ms), 0: none
std::atomic<uint32_t> g_beat_stage{0};  // and the stage then: another one now is a mission loading
std::atomic<const PPCContext*> g_game{nullptr};

bool GuardedRead(void* to, const void* from, size_t bytes) {
  GE_GUARD_BEGIN
    std::memcpy(to, from, bytes);
    return true;
  GE_GUARD_FAULT
    return false;
  GE_GUARD_END
}

#if defined(_WIN32)
HANDLE g_game_thread = nullptr;  // set before g_beat

// Where the game's thread is in this program or a Windows DLL ("GoldenEye 007.exe+1234"), innermost
// first. The thread is held only while its registers are read; its stack is walked afterwards, which
// is right as long as it stands still or stays in the same loop.
bool Unwind(CONTEXT* c, DWORD64* out, int most, int* n) {
  GE_GUARD_BEGIN
    while (*n < most && c->Rip != 0) {
      out[(*n)++] = c->Rip;
      DWORD64 image = 0, frame = 0;
      void* data = nullptr;
      if (const auto f = RtlLookupFunctionEntry(c->Rip, &image, nullptr)) {
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c->Rip, f, c, &data, &frame, nullptr);
      } else {  // a leaf function: only its return address is on the stack
        c->Rip = *reinterpret_cast<const DWORD64*>(c->Rsp);
        c->Rsp += 8;
      }
    }
    return true;
  GE_GUARD_FAULT
    return false;
  GE_GUARD_END
}

std::string NativeChain() {
  alignas(16) CONTEXT c{};
  c.ContextFlags = CONTEXT_FULL;
  if (!g_game_thread || SuspendThread(g_game_thread) == DWORD(-1)) return "?";
  const BOOL got = GetThreadContext(g_game_thread, &c);
  ResumeThread(g_game_thread);
  if (!got) return "?";
  DWORD64 at[24];
  int n = 0;
  Unwind(&c, at, 24, &n);
  std::string s;
  for (int i = 0; i < n; ++i) {
    HMODULE m = nullptr;
    wchar_t path[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(at[i]), &m))
      GetModuleFileNameW(m, path, MAX_PATH);
    std::string name;
    for (const wchar_t* p = path; *p; ++p) {
      if (*p == L'\\') name.clear();
      else name += *p < 128 ? char(*p) : '?';
    }
    s += fmt::format("{}{}+{:X}", i ? " " : "", name, at[i] - reinterpret_cast<DWORD64>(m));
  }
  return s;
}

// What the game's thread has used of the processor so far (ms): a wait adds nothing.
double CpuMs() {
  FILETIME made, ended, kernel, user;
  if (!g_game_thread || !GetThreadTimes(g_game_thread, &made, &ended, &kernel, &user)) return 0;
  const auto t = [](const FILETIME& f) { return double(uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 1e4; };
  return t(kernel) + t(user);
}
#else
std::string NativeChain() { return "(not on this system)"; }
double CpuMs() { return 0; }
#endif
std::atomic<double> g_beat_cpu{0};

int64_t Ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

void Watch(const uint8_t* base) {
  int64_t told = 0;
  int looks = 0;
  for (;;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    const int64_t beat = g_beat.load(), still = Ms() - beat;
    if (beat == 0 || still < 250 || LD32(base, kStage) != g_beat_stage.load()) continue;
    if (beat != told) told = beat, looks = 0;
    if (++looks > 12) continue;
    const double at_work = CpuMs() - g_beat_cpu.load();
    const std::string native = NativeChain();  // first: what follows could wait for a lock the game waits for
    const PPCContext* game = g_game.load();
    uint64_t sp = 0, lr = 0;
    if (!GuardedRead(&sp, &game->r1.u64, 8) || !GuardedRead(&lr, &game->lr, 8)) continue;
    std::string chain = fmt::format("{:08X}", uint32_t(lr));
    uint32_t at = uint32_t(sp);
    for (int i = 0; i < 14; ++i) {  // the back chain: a frame's return address is 8 below the one before it
      uint32_t up = 0, from = 0;
      if (!GuardedRead(&up, base + at, 4)) break;
      up = __builtin_bswap32(up);
      if (up <= at || up - at > 0x10000u || !GuardedRead(&from, base + up - 8, 4)) break;
      // The thread's first frame. Reading above it would fault, and the fault handler takes the SDK's
      // global lock: a freeze on that lock would hold this thread too.
      if (from == 0) break;
      chain += fmt::format(" {:08X}", __builtin_bswap32(from));
      at = up;
    }
    REXLOG_WARN("GEREPORT no frame for {} ms ({:.0f} ms of it at work); the game is in {}; native {}", still,
                at_work, chain, native);
  }
}

void Beat(const uint8_t* base, bool playing) {
  g_game = rex::runtime::ThreadState::Get()->context();
#if defined(_WIN32)
  if (!g_game_thread)
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_game_thread, 0, FALSE,
                    DUPLICATE_SAME_ACCESS);
#endif
  g_beat_cpu = CpuMs();
  g_beat_stage = LD32(base, kStage);
  g_beat = playing ? Ms() : 0;
  static bool started = false;
  if (!started) std::thread(Watch, base).detach();
  started = true;
}

}  // namespace

void Tick(uint8_t* base, bool key_down) {
  if (!REXCVAR_GET(ge_bug_reports)) return;
  Open();
  Beat(base, LD32(base, kStage) == 90 || LD32(base, kLevelFrame) > 60);
  const auto now = Clock::now();
  static bool was_down = false;
  static Clock::time_point last_mark{};
  if (key_down && !was_down && now - last_mark > std::chrono::milliseconds(700)) {
    last_mark = now;
    Mark(base);
  }
  was_down = key_down;

  static uint32_t last_stage = 0, last_menu = 0, last_frame = 0;
  const uint32_t stage = LD32(base, kStage), menu = LD32(base, kMenu), frame = LD32(base, kLevelFrame);
  if (stage != last_stage || (stage == 90 && menu != last_menu)) {
    Write(fmt::format("mission {} menu {} (before: {} {})", stage, menu, last_stage, last_menu));
    g_seen.clear();
    last_stage = stage;
    last_menu = menu;
    last_frame = frame;
  }
  if (stage == 90 || frame == last_frame) return;
  static Clock::time_point frame_at{}, told_at{};
  static double longest = 0;
  static int frames = 0;
  const double took = std::chrono::duration<double, std::milli>(now - frame_at).count();
  // (Not a mission's first frames, which follow its loading.)
  if (frame > last_frame && last_frame > 60 && frame_at != Clock::time_point{}) {
    longest = std::max(longest, took);
    if (took > 80) Write(fmt::format("AUTO a frame took {:.0f} ms (level frame {})", took, frame));
  } else {
    g_seen.clear();
  }
  last_frame = frame;
  frame_at = now;
  ++frames;
  if (LD32(base, kCameraMode) == 4) {
    for (int i = 0; i < kPlayers; ++i)
      if (const uint32_t prop = PlayerProp(base, i)) Look(base, prop, kBondJump, fmt::format("P{}", i + 1), now);
    // Guards on the screen only: the game moves the others along their way in leaps.
    EachGuard(base, [&](uint32_t prop, uint32_t chr) {
      if (!(base[prop + 1] & 2)) {
        g_seen.erase(prop);
        return;
      }
      Look(base, prop, kGuardJump, fmt::format("guard {}", LD32(base, chr) >> 16), now);
    });
  }
  const double since = std::chrono::duration<double>(now - told_at).count();
  if (since < 0.25) return;
  Write(fmt::format("{:.0f} frames/s, longest {:.0f} ms; {}", since < 5 ? frames / since : 0.0, longest, State(base, false)));
  told_at = now;
  longest = 0;
  frames = 0;
}

void Draw(float w, float h, ImFont* font) {
  std::string text;
  {
    std::lock_guard l(g_lock);
    if (g_text.empty() || Clock::now() - g_text_at > std::chrono::milliseconds(2500)) return;
    // Not in the picture that is being taken.
    if (Clock::now() - g_text_at < std::chrono::milliseconds(150)) return;
    text = g_text;
  }
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  const float size = std::max(16.0f, h * 0.034f), pad = size * 0.5f;
  const ImVec2 t = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str());
  const ImVec2 at(w * 0.5f - t.x * 0.5f, h * 0.06f);
  dl->AddRectFilled(ImVec2(at.x - pad, at.y - pad * 0.6f), ImVec2(at.x + t.x + pad, at.y + t.y + pad * 0.6f),
                    IM_COL32(12, 12, 10, 190), pad * 0.4f);
  dl->AddText(font, size, at, IM_COL32(245, 196, 70, 255), text.c_str());
}

}  // namespace ge::report

int ge::coop::LogLimit(int n) { return REXCVAR_GET(ge_bug_reports) ? n * 50 : n; }
