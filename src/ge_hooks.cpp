// ge - project mid-ASM hooks: 0x830E0xxx fragment reconstruction.
#include <thread>
//
// 8 functions branch to 0x830E0xxx, ZERO in the static XEX (rexglue codegen
// stubs it) but at runtime real PPC code (identical to fragments IDA
// mis-coalesced into sub_821A9720). codegen prunes the code after the
// unconditional `b 0x830E0xxx`, so each continuation point is declared as its
// own ge_cont_* function. Each [[midasm_hook]] (return = true) replicates the
// fragment's register/memory effect, tail-invokes the continuation function,
// and the recompiled source function then returns.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <deque>
#include <unordered_map>
#include <vector>
#include <filesystem>
#include <fstream>
#include <functional>
#include <chrono>
#include <cstdint>
#include <cstring>

#include "ge_coop.h"
#include "ge_report.h"
#include "ge_speedrun.h"
#include "ge_names.h"
#include "ge_mp_players.h"
#include "ge_init.h"   // PPCRegister/PPCContext + generated function decls
#include "ge_gpu_detect.h"  // DisplayRefreshHz
#include <rex/cvar.h>  // REXCVAR_* (mouse-look settings)
#include <rex/audio/downmix.h>  // SetOutputFocused (Mute in Background)
#include <rex/logging/api.h>  // FlushLogging (crash / closing lines)
#include <rex/kernel/xam/ge_online_control.h>  // GeNetworkGameActive
#include <rex/ui/keybinds.h>     // ParseVirtualKey (keyboard rebinding)
#include <rex/ui/virtual_key.h>
#include <rex/hook.h>  // ThreadState, kernel_state, memory
#include <rex/runtime.h>
#include <rex/system/xmemory.h>
#include <rex/graphics/graphics_system.h>
#include <rex/graphics/command_processor.h>
#include <rex/ui/presenter.h>  // SetFatalGpuLossHook
#include <rex/system/xthread.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xam/user_profile.h>
#include <cstdio>
#include <csignal>
#include <cstdlib>
#include "ge_win32_compat.h"  // <windows.h>, or its SDL3 stand-in elsewhere
#include "ge_guest_memory.h"  // E0HostOffset
#include "ge_paths.h"         // DataRoot
#include "ge_texture_made.h"
#if defined(_WIN32)
#include <shellapi.h>  // ShellExecuteW (WIN32_LEAN_AND_MEAN excludes it)
#include <winevt.h>    // EvtQuery: Windows' crash records, copied into the log
#pragma comment(lib, "wevtapi.lib")
#else
#include <sys/mman.h>  // mincore (level-data searches)
#include <unistd.h>    // sysconf
#include <rex/filesystem.h>  // GetExecutablePath (relaunch)
extern char** environ;
#include "ge_update_posix.h"  // StartScript (Run Setup Again)
#endif
#include <string>
#include <set>
#include <rex/filesystem.h>
#include <rex/system.h>
#include <unordered_map>
#include <filesystem>

// Replaces the unsupported `bc 20,lt,0x820F285C` at 0x820F2838. BO=20 makes
// this an unconditional branch; ge_config.toml supplies the explicit target.
void ge_fix_mp_menu_branch() {
  static std::atomic_bool logged{false};
  if (!logged.exchange(true)) {
    REXKRNL_INFO("GEMP multiplayer menu branch fix executed");
  }
}

// The game window (found when it has focus); defined with the mouse code.
HWND g_game_hwnd_for_resize();
namespace ge { void ApplyPlayerName(const std::string& requested); }
namespace ge { void PersistSettings(); void FinishSaving(); }  // ge_native_menu.cpp: save ge.toml
namespace ge { bool NativeRendererActive(); }  // ge_native_menu.cpp: fixed for the run
namespace ge { void NativeRefreshTextures(uint32_t phys_lo, uint32_t phys_hi); }  // ge_native_gpu.cpp / ge_native_stubs.cpp
namespace ge { void TestEnterText(const std::string& text); }  // ge_native_menu.cpp
namespace ge { void TestToggleReady(); void LobbyPollTick(uint8_t* base, uint32_t menu); }  // ge_native_menu.cpp
namespace { void ge_rename_tick(PPCContext& ctx, uint8_t* base); }  // below: a new player name
namespace {
// Last controller poll in the multiplayer lobby (GetTickCount64 ms, 0 = not there).
std::atomic<uint64_t> g_lobby_poll_ms{0};
// When this machine's players were last marked ready to start (sub_8217D900(1):
// once by the host's START, every lobby frame on a client), 0 = never.
std::atomic<uint64_t> g_match_ready_ms{0};
// Guest presents so far (the game's own frames), for the Show FPS counter.
std::atomic<uint32_t> g_guest_presents{0};
// Host time (QueryPerformanceCounter) of the last kPresentRing guest presents,
// slot = present number % kPresentRing, for Show FPS frame times.
constexpr uint32_t kPresentRing = 1024;
std::atomic<int64_t> g_present_qpc[kPresentRing];
}  // namespace
void ge_match_ready(PPCRegister& r3) {
  if (r3.u32 & 0xFF) g_match_ready_ms.store(GetTickCount64(), std::memory_order_relaxed);
}
namespace ge {
// A multiplayer match is loading: the last poll was in the lobby and polls have
// stopped (the game loads the level without polling) for a moment.
bool MatchStarting() {
  const uint64_t last = g_lobby_poll_ms.load(std::memory_order_relaxed);
  const uint64_t ready = g_match_ready_ms.load(std::memory_order_relaxed);
  if (!last || !ready) return false;
  const uint64_t now = GetTickCount64();
  return now - last > 500 && now - last < 30000 && now - ready < 30000;
}
// Frames the game has presented since boot (Show FPS divides the change by time).
uint32_t GuestPresentCount() { return g_guest_presents.load(std::memory_order_relaxed); }
// Frame times (ms) of the game's frames presented in the last `window_ms`,
// newest last. Lock-free and approximate: a slot being rewritten is skipped.
void GuestFrameTimes(double window_ms, std::vector<double>& out) {
  out.clear();
  LARGE_INTEGER freq, now;
  QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&now);
  const uint32_t n = g_guest_presents.load(std::memory_order_acquire);
  const int64_t oldest = now.QuadPart - int64_t(window_ms * double(freq.QuadPart) / 1000.0);
  std::vector<double> rev;
  for (uint32_t k = 1; k + 1 < kPresentRing && k < n; ++k) {
    const int64_t t1 = g_present_qpc[(n - k) % kPresentRing].load(std::memory_order_relaxed);
    const int64_t t0 = g_present_qpc[(n - k - 1) % kPresentRing].load(std::memory_order_relaxed);
    if (t0 < oldest) break;
    if (t1 <= t0) continue;
    rev.push_back(double(t1 - t0) * 1000.0 / double(freq.QuadPart));
  }
  out.assign(rev.rbegin(), rev.rend());
}
}  // namespace ge
namespace ge {
void SetRebindCapturing(bool v);  // below
}
// Black cover over the very first frames: until the screen ratio has been set from
// the window's shape (the profile is not there yet at first) the first screens are
// drawn stretched, which is disorienting. The renderer paints the output black
// while ge_boot_cover is true (defined in ge_native_menu.cpp, cleared below).
namespace ge {
// The game starts itself again after a lost graphics device. A device that is
// lost at every start (a broken driver) would make it do so for ever: the third
// loss in a row, each within two minutes of its start, ends it with a message.
// The count goes to the next copy in its environment. False: the player has
// been told and the game is to end.
static const auto g_started_at = std::chrono::steady_clock::now();
static bool MayRestartAfterLoss() {
  constexpr const char* kLosses = "GE_DEVICE_LOSSES";
  constexpr int kMostInARow = 3;
  int losses = 1;
  if (std::chrono::steady_clock::now() - g_started_at < std::chrono::minutes(2)) {
    if (const char* before = std::getenv(kLosses)) losses += std::clamp(std::atoi(before), 0, kMostInARow);
  }
  if (losses >= kMostInARow) {
    REXLOG_ERROR("Graphics device lost {} times in a row: not restarting again", losses);
    rex::FlushLogging();
    rex::ShowSimpleMessageBox(rex::SimpleMessageBoxType::Error,
                              "GoldenEye 007 has to close: the graphics card stopped responding " +
                                  std::to_string(losses) +
                                  " times in a row.\n\nRestart the computer or update the graphics driver, then start "
                                  "the game again. If it keeps happening, please report it with the newest file from "
                                  "the game's logs folder.");
    return false;
  }
#if defined(_WIN32)
  _putenv_s(kLosses, std::to_string(losses).c_str());
#else
  setenv(kLosses, std::to_string(losses).c_str(), 1);
#endif
  return true;
}
// Relaunch this same executable as a fresh, detached process. Used by the ONLINE
// pause-menu tab's "Save & Restart": the new instance reads the just-written
// ge.toml (new username / server / online-enable) at boot, then the caller tears
// the current process down. Launching a second instance of a running exe is fine
// on Windows -- the image file is opened share-read.
#if !defined(_WIN32)
void LaunchSelfDetached(const char* arg) {
  const std::string exe = rex::filesystem::GetExecutablePath().string();
  const std::string dir = rex::filesystem::GetExecutableFolder().string();
  char* argv[] = {const_cast<char*>(exe.c_str()), const_cast<char*>(arg), nullptr};
  // Without this game's open files and sockets: the new copy would hold the LAN
  // and co-op ports it is about to open itself, and fail to.
  const pid_t pid = fork();
  if (pid == 0) {
    ge::update_posix::ChildReset();
    if (chdir(dir.c_str()) != 0) _exit(127);
    execv(argv[0], argv);
    _exit(127);
  }
}

// Windowed mode: make the game window's content w x h, keeping it centred where
// it was and inside the usable area of its display.
void ResizeGameWindow(int w, int h) {
  HWND win = g_game_hwnd_for_resize();
  if (!win || w <= 0 || h <= 0) return;
  const SDL_WindowFlags flags = SDL_GetWindowFlags(win);
  if (flags & SDL_WINDOW_FULLSCREEN) return;  // fullscreen: the display size applies
  if (flags & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(win);
  int x = 0, y = 0, cw = 0, ch = 0;
  SDL_GetWindowPosition(win, &x, &y);
  SDL_GetWindowSize(win, &cw, &ch);
#if defined(__linux__)
  // w x h is in pixels, as on Windows. SDL sizes a window in desktop units,
  // each more than a pixel on a scaled display (Wayland at 150%: 1.5), where a
  // 1920x1080 window came out at 2880x1620 pixels. A window that has the size
  // already (it is asked for at every start, see GeApp::OnCreateDialogs) is
  // left where it is.
  const float density = SDL_GetWindowPixelDensity(win);
  if (density > 0.0f) {
    w = std::max(1, static_cast<int>(std::lround(w / density)));
    h = std::max(1, static_cast<int>(std::lround(h / density)));
  }
  if (!(flags & SDL_WINDOW_MAXIMIZED) && cw == w && ch == h) return;
#endif
  SDL_Rect wa{};
  if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(win), &wa)) {
    w = std::min(w, wa.w);
    h = std::min(h, wa.h);
  } else {
    wa = {x, y, w, h};
  }
  const int cx = x + cw / 2, cy = y + ch / 2;
  SDL_SetWindowSize(win, w, h);
  SDL_SetWindowPosition(win, std::clamp(cx - w / 2, wa.x, std::max(wa.x, wa.x + wa.w - w)),
                        std::clamp(cy - h / 2, wa.y, std::max(wa.y, wa.y + wa.h - h)));
}

void RestartSelf(const char* arg) {
  LaunchSelfDetached(arg);
  _exit(0);
}

void RestartAfterDeviceLoss(const char* how) {
  static std::atomic<bool> restarting{false};
  if (restarting.exchange(true)) {
    for (;;) pause();  // the other thread is restarting the game
  }
  REXLOG_ERROR("Graphics device lost ({})", how);
  rex::FlushLogging();
  if (!MayRestartAfterLoss()) _exit(1);
  REXLOG_INFO("Restarting the game after the lost graphics device");
  rex::FlushLogging();
  RestartSelf(nullptr);
}

// The game's own Exit Game (and the pause menu's Quit): end the process here, as the window's
// close button does (ReXApp::OnClosing), instead of running the whole emulator teardown, which on
// Windows ended in a heap-corruption crash (0xc0000374) every time.
void ExitGame(const char* why) {
  FinishSaving();
  REXLOG_INFO("Game {}", why);
  rex::FlushLogging();
  _exit(0);
}

// No crash records to collect outside Windows.
void InstallCrashLog() {}

#if defined(__linux__)
// The release's launcher script, <release>/GoldenEye 007.sh, when this game
// runs from <release>/resources/runtime; empty in a dev build. It opens setup
// (packaging/linux/setup); updates go through it too (ge_update_posix.h).
std::wstring LauncherPath() {
  const std::filesystem::path runtime = rex::filesystem::GetExecutableFolder();
  const std::filesystem::path resources = runtime.parent_path();
  if (runtime.filename() != "runtime" || resources.filename() != "resources") return {};
  const std::filesystem::path script = resources.parent_path() / "GoldenEye 007.sh";
  std::error_code ec;
  return std::filesystem::is_regular_file(script, ec) ? script.wstring() : std::wstring();
}

// Help & Options > Run Setup Again: open setup through the
// script and end the game (settings are saved by the caller). Started like
// Update Now: none of the game's open files and sockets (its LAN ports) live on
// in setup, which becomes the game again when Play is pressed.
void RunSetupAgain() {
  const std::string script = std::filesystem::path(LauncherPath()).string();
  if (script.empty()) return;
  if (!ge::update_posix::StartScript(script, "--setup")) {
    REXLOG_ERROR("Run Setup Again: could not start {} --setup (errno {})", script, errno);
    return;
  }
  ExitGame("closing to run setup again");
}
#else
// No release launcher on macOS: the Run Setup Again row stays hidden and
// Check for Updates says where updates work (empty launcher path).
std::wstring LauncherPath() { return {}; }
void RunSetupAgain() {}
#endif
#else
void LaunchSelfDetached(const char* arg) {
  wchar_t exe_path[MAX_PATH];
  DWORD n = GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) {
    return;  // can't resolve our own path; skip relaunch (caller still quits)
  }
  // Start it from the exe's own directory so a normal boot's relative paths hold.
  std::wstring full(exe_path, exe_path + n);
  size_t slash = full.find_last_of(L"\\/");
  std::wstring workdir = (slash == std::wstring::npos) ? std::wstring() : full.substr(0, slash);
  const std::wstring args = arg ? std::wstring(arg, arg + std::strlen(arg)) : std::wstring();
  ShellExecuteW(nullptr, L"open", exe_path, args.empty() ? nullptr : args.c_str(),
                workdir.empty() ? nullptr : workdir.c_str(), SW_SHOWNORMAL);
}

// A normal shutdown (TerminateTitle + quit) could stall and leave the old
// window hanging next to the new one, so the old process ends immediately once
// the new one is launched. Settings are saved by the caller; game saves are
// written as they happen.
// Windowed mode: make the game window's client area w x h, keeping the window
// centred where it was (on the same monitor, inside its work area, and no
// bigger than it).
void ResizeGameWindow(int w, int h) {
  HWND hwnd = g_game_hwnd_for_resize();
  if (!hwnd || w <= 0 || h <= 0) return;
  const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
  const DWORD exstyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
  if (!(style & WS_CAPTION)) return;  // fullscreen: the display size applies
  if (IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
  RECT client;
  if (GetClientRect(hwnd, &client) && client.right == w && client.bottom == h) return;
  RECT want{0, 0, w, h};
  AdjustWindowRectEx(&want, style, FALSE, exstyle);
  int ww = want.right - want.left, wh = want.bottom - want.top;
  RECT cur;
  GetWindowRect(hwnd, &cur);
  MONITORINFO mi{sizeof(mi)};
  GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
  const RECT wa = mi.rcWork;
  ww = std::min<int>(ww, wa.right - wa.left);
  wh = std::min<int>(wh, wa.bottom - wa.top);
  const int cx = (cur.left + cur.right) / 2, cy = (cur.top + cur.bottom) / 2;
  const int x = std::clamp<int>(cx - ww / 2, wa.left, std::max<int>(wa.left, wa.right - ww));
  const int y = std::clamp<int>(cy - wh / 2, wa.top, std::max<int>(wa.top, wa.bottom - wh));
  SetWindowPos(hwnd, nullptr, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
}

// How the game ended, as the log's last line: a restart or setup (a normal
// close ends with the SDK's own lines), or (for a crash, which otherwise just cut the log off) the exception
// and where it happened. The SDK's own vectored handler sees faults first and
// handles the expected ones; this filter only runs for a real crash.
[[noreturn]] void RestartSelf(const char* arg = nullptr);
void NativeReportDeviceLost();  // ge_native_gpu.cpp
bool NativeDeviceLost();
void NativeEnableDred();
namespace {
// The device loss is seen by the presenter's hook and, when drawing faults on
// the lost device, by the crash filter: the first one restarts the game.
void restart_after_device_loss(const char* how) {
  static std::atomic<bool> restarting{false};
  if (restarting.exchange(true)) {
    Sleep(INFINITE);  // the other thread is restarting the game
  }
  REXLOG_ERROR("Graphics device lost ({})", how);
  rex::FlushLogging();
  NativeReportDeviceLost();
  if (!MayRestartAfterLoss()) TerminateProcess(GetCurrentProcess(), 1);
  REXLOG_INFO("Restarting the game after the lost graphics device");
  RestartSelf();
}
}  // namespace
void RestartAfterDeviceLoss(const char* how) { restart_after_device_loss(how); }  // ge_native_gpu.cpp's watchdog
namespace {
LONG WINAPI ge_crash_filter(EXCEPTION_POINTERS* ep) {
  const EXCEPTION_RECORD* r = ep->ExceptionRecord;
  HMODULE mod = nullptr;
  wchar_t path[MAX_PATH] = L"?";
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<LPCWSTR>(r->ExceptionAddress), &mod))
    GetModuleFileNameW(mod, path, MAX_PATH);
  const uintptr_t at = reinterpret_cast<uintptr_t>(r->ExceptionAddress);
  const std::string module = std::filesystem::path(path).filename().string();
  if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
    REXLOG_ERROR("Game crashed: access violation ({} address {:X}) at {}+0x{:X}, thread {}",
                 r->ExceptionInformation[0] == 1 ? "writing" : r->ExceptionInformation[0] == 8 ? "running" : "reading",
                 r->ExceptionInformation[1], module, at - reinterpret_cast<uintptr_t>(mod),
                 GetCurrentThreadId());
  } else {
    REXLOG_ERROR("Game crashed: exception {:08X} at {}+0x{:X}, thread {}", r->ExceptionCode, module,
                 at - reinterpret_cast<uintptr_t>(mod), GetCurrentThreadId());
  }
  rex::FlushLogging();
  if (NativeDeviceLost()) restart_after_device_loss("a fault while drawing on it");
  return EXCEPTION_CONTINUE_SEARCH;
}
void log_closing(const char* why) {
  REXLOG_INFO("Game {}", why);
  rex::FlushLogging();
}
// Ends the C runtime takes without an exception the filter above sees: abort()
// (std::terminate, an uncaught exception on a noexcept path), a bad argument to
// a CRT function, a pure virtual call. Each logs, then ends the game as before.
void ge_abort_signal(int) {
  REXLOG_ERROR("Game crashed: abort (std::terminate or a failed check), thread {}", GetCurrentThreadId());
  rex::FlushLogging();
}
void ge_invalid_parameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
  REXLOG_ERROR("Game crashed: invalid argument to a C runtime function, thread {}", GetCurrentThreadId());
  rex::FlushLogging();
  __fastfail(FAST_FAIL_INVALID_ARG);
}
void ge_purecall() {
  REXLOG_ERROR("Game crashed: pure virtual call, thread {}", GetCurrentThreadId());
  rex::FlushLogging();
  __fastfail(FAST_FAIL_FATAL_APP_EXIT);
}
// Windows' own records of earlier ends (the last 7 days), copied into this log so
// a player only has to send the log: Application Error / Windows Error
// Reporting entries naming the game (exception code, faulting module), and
// display driver resets (4101 "display driver stopped responding").
std::string event_summary(EVT_HANDLE ev) {
  DWORD used = 0, props = 0;
  EvtRender(nullptr, ev, EvtRenderEventXml, 0, nullptr, &used, &props);
  std::wstring xml(used / sizeof(wchar_t) + 1, L'\0');
  if (!EvtRender(nullptr, ev, EvtRenderEventXml, DWORD(xml.size() * sizeof(wchar_t)), xml.data(), &used, &props))
    return {};
  auto narrow = [](std::wstring_view w) {
    std::string s;
    for (wchar_t c : w) s += c < 128 ? char(c) : '?';
    return s;
  };
  auto attr = [&](std::wstring_view tag, std::wstring_view name) -> std::string {
    const size_t t = xml.find(tag);
    if (t == std::wstring::npos) return {};
    const size_t a = xml.find(std::wstring(name) + L"='", t);
    if (a == std::wstring::npos) return {};
    const size_t b = a + name.size() + 2, e = xml.find(L'\'', b);
    return narrow(std::wstring_view(xml).substr(b, e - b));
  };
  auto element = [&](std::wstring_view tag) -> std::string {
    const size_t t = xml.find(std::wstring(L"<") + std::wstring(tag) + L">");
    if (t == std::wstring::npos) return {};
    const size_t b = t + tag.size() + 2, e = xml.find(L'<', b);
    return narrow(std::wstring_view(xml).substr(b, e - b));
  };
  std::string out = attr(L"<TimeCreated", L"SystemTime") + " " + attr(L"<Provider", L"Name") + " event " +
                    element(L"EventID") + ":";
  for (size_t p = xml.find(L"<Data"); p != std::wstring::npos && out.size() < 900; p = xml.find(L"<Data", p + 1)) {
    const size_t gt = xml.find(L'>', p);
    if (gt == std::wstring::npos || xml[gt - 1] == L'/') continue;  // empty <Data/>
    const size_t end = xml.find(L"</Data>", gt);
    if (end == std::wstring::npos) break;
    std::string v = narrow(std::wstring_view(xml).substr(gt + 1, end - gt - 1));
    if (v.empty()) continue;
    if (v.size() > 160) v = v.substr(0, 160) + "...";
    out += " | " + v;
  }
  return out;
}

void log_windows_events(const wchar_t* channel, const wchar_t* query, const char* must_contain) {
  EVT_HANDLE q = EvtQuery(nullptr, channel, query, EvtQueryChannelPath | EvtQueryReverseDirection);
  if (!q) return;
  EVT_HANDLE evs[16];
  DWORD n = 0;
  int logged = 0;
  while (logged < 8 && EvtNext(q, 16, evs, 1000, 0, &n)) {
    for (DWORD i = 0; i < n; ++i) {
      if (logged < 8) {
        const std::string s = event_summary(evs[i]);
        if (!s.empty() && (!must_contain || s.find(must_contain) != std::string::npos)) {
          REXLOG_INFO("Windows log: {}", s);
          ++logged;
        }
      }
      EvtClose(evs[i]);
    }
  }
  EvtClose(q);
  if (!logged) REXLOG_INFO("Windows log: no matching {} entries in the last 7 days", must_contain ? "game crash" : "display driver");
}
}  // namespace

void InstallCrashLog() {
  // The graphics device lost (a GPU hang the driver reset, as on an HD 620 in
  // Dam): the presenter would abort with nothing in the log. Log why (the
  // native renderer adds D3D12's breadcrumbs), then start the game again.
  NativeEnableDred();
  rex::ui::Presenter::SetFatalGpuLossHook([](bool is_responsible) {
    restart_after_device_loss(is_responsible ? "reset by a bad command" : "removed");
  });
  std::thread([] {
    // 1000 Application Error, 1001 Windows Error Reporting, 1002 Application Hang.
    log_windows_events(L"Application",
                       L"*[System[(EventID=1000 or EventID=1001 or EventID=1002) and "
                       L"TimeCreated[timediff(@SystemTime) <= 604800000]]]",
                       "GoldenEye 007.exe");
    // 4101 display driver stopped responding and recovered; 4116/4117 it failed to.
    log_windows_events(L"System",
                       L"*[System[(EventID=4101 or EventID=4116 or EventID=4117) and "
                       L"TimeCreated[timediff(@SystemTime) <= 604800000]]]",
                       nullptr);
    rex::FlushLogging();
  }).detach();
  SetUnhandledExceptionFilter(ge_crash_filter);
  std::signal(SIGABRT, ge_abort_signal);
  _set_invalid_parameter_handler(ge_invalid_parameter);
  _set_purecall_handler(ge_purecall);
}

void RestartSelf(const char* arg) {
  LaunchSelfDetached(arg);
  log_closing("restarting (settings change)");
  TerminateProcess(GetCurrentProcess(), 0);
  for (;;) {
  }
}

// The game's own Exit Game (and the pause menu's Quit): end the process here, as the window's
// close button does (ReXApp::OnClosing), instead of running the whole emulator teardown, which
// ended in a heap-corruption crash (0xc0000374) every time.
void ExitGame(const char* why) {
  FinishSaving();
  log_closing(why);
  TerminateProcess(GetCurrentProcess(), 0);
  for (;;) {
  }
}

// The release launcher, <release>\GoldenEye 007.exe, when this game runs from
// <release>\resources\runtime; empty in a dev build (no launcher).
std::wstring LauncherPath() {
  wchar_t exe_path[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return {};
  const std::filesystem::path runtime = std::filesystem::path(exe_path).parent_path();
  const std::filesystem::path resources = runtime.parent_path();
  if (_wcsicmp(runtime.filename().c_str(), L"runtime") != 0 ||
      _wcsicmp(resources.filename().c_str(), L"resources") != 0)
    return {};
  const std::filesystem::path launcher = resources.parent_path() / L"GoldenEye 007.exe";
  std::error_code ec;
  return std::filesystem::is_regular_file(launcher, ec) ? launcher.wstring() : std::wstring();
}

// Help & Options > Run Setup Again: open the launcher's setup
// window and end the game (settings are saved by the caller).
void RunSetupAgain() {
  const std::wstring launcher = LauncherPath();
  if (launcher.empty()) return;
  const std::wstring folder = std::filesystem::path(launcher).parent_path().wstring();
  ShellExecuteW(nullptr, L"open", launcher.c_str(), L"--setup", folder.c_str(), SW_SHOWNORMAL);
  log_closing("closing to run setup again");
  TerminateProcess(GetCurrentProcess(), 0);
}
#endif  // _WIN32
}  // namespace ge

// Probe to read CommandProcessor's protected ring read pointer (legal: a
// derived class may touch protected base members; we only reinterpret an
// existing CP* and call a non-virtual accessor -- no construction, no
// vtable use, layout-compatible single inheritance).
REXCVAR_DECLARE(bool, gpu_native);  // ge_native_gpu.cpp

namespace {
struct CPProbe : rex::graphics::CommandProcessor {
  uint32_t rpi() const { return read_ptr_index_; }
  uint32_t wpi() const { return write_ptr_index_.load(std::memory_order_acquire); }
};
// rexglue CP swap counter sampled at the last guest present (sub_821996F8).
// "GPU finished the just-submitted frame" == counter advanced past this.
std::atomic<uint32_t> g_present_cpcnt{0};
// Guest tick at the last present, for a bounded completion wait.
std::atomic<uint32_t> g_present_tb{0};
// vblank_timing_log slow-frame report: GPU waits since the last present.
std::atomic<uint64_t> g_hitch_gpu_wait_us{0};
std::atomic<uint64_t> g_hitch_gpu_wait_max_us{0};
std::atomic<uint32_t> g_hitch_watchdog{0};
inline rex::graphics::CommandProcessor* ge_cp() {
  auto* ks = rex::system::kernel_state();
  if (!ks) return nullptr;
  auto* rt = ks->emulator();
  if (!rt) return nullptr;
  auto* igs = rt->graphics_system();
  // Native mode: the presenter-only graphics system has no command processor.
  if (!igs || ge::NativeRendererActive()) return nullptr;
  return static_cast<rex::graphics::GraphicsSystem*>(igs)->command_processor();
}
inline rex::graphics::GraphicsSystem* ge_gs() {
  auto* ks = rex::system::kernel_state();
  if (!ks) return nullptr;
  auto* rt = ks->emulator();
  if (!rt) return nullptr;
  auto* igs = rt->graphics_system();
  if (!igs || ge::NativeRendererActive()) return nullptr;
  return static_cast<rex::graphics::GraphicsSystem*>(igs);
}
}  // namespace

namespace {
inline void getcb(PPCContext*& ctx, uint8_t*& base) {
  ctx = rex::runtime::ThreadState::Get()->context();
  base = rex::system::kernel_state()->memory()->virtual_membase();
}
inline uint32_t LD32(uint8_t* b, uint32_t ga) {
  uint32_t v; std::memcpy(&v, b + ga, 4); return __builtin_bswap32(v);
}
inline uint64_t LD64(uint8_t* b, uint32_t ga) {
  uint64_t v; std::memcpy(&v, b + ga, 8); return __builtin_bswap64(v);
}
inline void ST32(uint8_t* b, uint32_t ga, uint32_t val) {
  uint32_t v = __builtin_bswap32(val); std::memcpy(b + ga, &v, 4);
}
inline void STF32(uint8_t* b, uint32_t ga, float f) {
  uint32_t v; std::memcpy(&v, &f, 4); v = __builtin_bswap32(v);
  std::memcpy(b + ga, &v, 4);
}
inline float LDF32(uint8_t* b, uint32_t ga) {
  uint32_t v; std::memcpy(&v, b + ga, 4); v = __builtin_bswap32(v);
  float f; std::memcpy(&f, &v, 4); return f;
}
// The view a player has on this console: 0, 1, ... in split screen, -1 for
// another console's player (set by sub_820CAB70). Not the view's position
// (+0x904): that is 0 only for a view in the top left corner, so with Letterbox
// on nobody was the local player (both turned with one mouse in split screen).
inline int32_t ge_player_view(uint8_t* b, uint32_t player) { return static_cast<int32_t>(LD32(b, player + 0x2150u)); }
// The player of this console's first view (the mouse and keyboard's player), or 0.
inline uint32_t ge_first_view_player(uint8_t* b) {
  for (uint32_t i = 0; i < ge::mp::kMaxPlayers; ++i) {
    const uint32_t p = LD32(b, ge::mp::kPlayerTable + i * 4u);
    if (p && ge_player_view(b, p) == 0) return p;
  }
  return 0;
}
// More than one player in the level.
inline bool ge_several_players(uint8_t* b) {
  for (uint32_t i = 1; i < ge::mp::kMaxPlayers; ++i) {
    if (LD32(b, ge::mp::kPlayerTable + i * 4u) != 0) return true;
  }
  return false;
}
inline uint16_t LD16(uint8_t* b, uint32_t ga) {
  uint16_t v; std::memcpy(&v, b + ga, 2); return __builtin_bswap16(v);
}
inline void ST16(uint8_t* b, uint32_t ga, uint16_t val) {
  uint16_t v = __builtin_bswap16(val); std::memcpy(b + ga, &v, 2);
}
}  // namespace

// sub_821898D0 obtains the display dimensions from these globals at startup,
// caches them at sp+120/sp+112, and later passes the cached pair to
// sub_82099B40 to create the full-frame color/depth resolve textures. The
// intervening initializer chain clobbers the cached slots in the recompiled
// path (0 and -1), which the XDK header builder encodes as 8192x8191 textures.
// Their resulting 4 KiB allocations overlap and break the stencil-based body
// fade composite. Reloading the original source values at the final consumer
// preserves the retail/Xenia behavior without altering renderer semantics.
void ge_fix_postfx_resolve_dimensions(PPCRegister& r3, PPCRegister& r4) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  r3.u32 = LD32(base, 0x83093434u);  // display width
  r4.u32 = LD32(base, 0x83093428u);  // display height
}

// ===========================================================================
// Freeze watchdog. Auto-detects the visual freeze (the guest keeps presenting
// -- present# advancing -- but the GPU command ring stops advancing) and logs
// the exact pipeline state ONCE per stall episode, so we can read the mechanism
// off the log instead of capturing a live process. Zero gameplay effect.
// ===========================================================================
namespace {
std::atomic<uint32_t> g_ge_device{0};   // device struct (dev) seen by ge_dbg_now
std::atomic<uint32_t> g_ge_idblk{0};    // id-block (idblk) seen by ge_dbg_now
std::atomic<uint32_t> g_dbgnow_calls{0};  // increments each ge_dbg_now (guest polling sub_82198C28)

// Game clock vs display. The game's clock is the 60 Hz guest vblank, but many
// "60 Hz" displays really run at 59.94 Hz or 60.1 Hz. The two then drift
// apart and every few seconds one frame is shown twice or skipped (a gap of
// 0.12 Hz is one hitch every 8-9 s). The display's exact refresh rate is
// logged (once, and when it changes) so a report shows it.
// ge_match_display_refresh (on by default; held at 60 during LAN / online
// games so every machine keeps the same clock): when the display
// runs within 1% of 60 Hz (or of 120, 180 or 240), run the vblank at its exact
// rate instead (a speed change of at most 1%, normally 0.1%). Other rates
// (144 Hz, G-Sync / FreeSync screens reporting their maximum) keep 60.
REXCVAR_DEFINE_BOOL(ge_match_display_refresh, true, "Video",
                    "Run the game clock at a ~60 Hz display's exact refresh rate (off: always 60 Hz)");
// performance_diagnostics (vblank_timing_log): log NVIDIA memory clock and
// performance-state changes, sampled every 250 ms. A driver that keeps
// switching the memory clock because the game loads the GPU lightly stalls the
// GPU briefly at each switch, which shows as a regular judder.
void ge_log_gpu_clock_changes() {
  static uint32_t poll = 0;
  static bool on = false;
  if ((poll++ % 8) == 0) on = rex::cvar::GetFlagByName("vblank_timing_log") == "true";
  if (!on) return;
  unsigned memory_mhz = 0, graphics_mhz = 0;
  int pstate = -1;
  if (!ge::NvidiaGpuClocks(memory_mhz, graphics_mhz, pstate)) return;
  static unsigned last_memory = 0;
  static int last_pstate = -1;
  static uint32_t changes = 0, window_start = 0, suppressed = 0;
  if (memory_mhz == last_memory && pstate == last_pstate) return;
  if (poll - window_start >= 240) {  // at most 40 lines a minute
    if (suppressed) REXKRNL_INFO("ge gpu clock: {} more changes not logged", suppressed);
    window_start = poll;
    changes = suppressed = 0;
  }
  if (++changes <= 40) {
    REXKRNL_INFO("ge gpu clock: memory {} MHz, graphics {} MHz, P{}", memory_mhz, graphics_mhz,
                 pstate);
  } else {
    ++suppressed;
  }
  last_memory = memory_mhz;
  last_pstate = pstate;
}

void ge_match_display_refresh() {
  static double logged_hz = -1.0, applied = -1.0;
  HWND hwnd = g_game_hwnd_for_resize();
  const double hz = hwnd ? ge::DisplayRefreshHz(hwnd) : 0.0;
  if (hz > 0.0 && std::fabs(hz - logged_hz) > 0.0005) {
    logged_hz = hz;
    REXKRNL_INFO("Display refresh: {:.3f} Hz", hz);
  }
  // Never during a LAN / online game: every machine in a match must run the
  // same 60 Hz clock, whatever its display.
  static bool logged_net = false;
  const bool net_game = rex::kernel::xam::GeNetworkGameActive();
  if (net_game != logged_net) {
    logged_net = net_game;
    REXKRNL_INFO("Network game {}: game clock {}", net_game ? "started" : "ended",
                 net_game ? "held at 60 Hz" : "may follow the display again");
  }
  double rate = 0.0;
  if (REXCVAR_GET(ge_match_display_refresh) && !net_game) {
    const double n = std::round(hz / 60.0);
    if (hz > 0.0 && n >= 1.0 && n <= 4.0 && std::fabs(hz / n - 60.0) <= 0.6) rate = hz / n;
  }
  if (std::fabs(rate - 60.0) < 0.0005) rate = 0.0;  // exactly 60: nothing to do
  if (rate == applied) return;
  applied = rate;
  rex::cvar::SetFlagByName("vblank_rate_hz", fmt::format("{:.6f}", rate));
  if (rate > 0.0) {
    REXKRNL_INFO("Game clock follows the display: {:.3f} Hz", rate);
  } else {
    REXKRNL_INFO("Game clock: 60 Hz");
  }
}

// npc_path_log (ge.toml, off by default): for bug reports about characters
// that get stuck. Once a second the watchdog thread reads every character
// (read only) and logs (a) each change of the AI script it runs, and (b) any
// character that has not moved for 15 seconds while it is running or walking
// to a position, with its position, action, script and step. XBLA layout: chr prop
// (type 3) +0x08 = chr, +0x0C position; chr +0x00 number, +0x07 action,
// +0x18 prop, +0x104 AI list, +0x108 step.
REXCVAR_DEFINE_BOOL(npc_path_log, false, "Diagnostics",
                    "Log characters that get stuck and the AI scripts they run (for bug reports)");

namespace {
uint32_t ge_level_ai_table(uint8_t* base, uint32_t stage) {
  // Level table records: +0x00 id, +0x04 name, +0x18 single-player setup;
  // the setup header's +0x14 is the AI list table ({list, id} pairs).
  for (uint32_t a = 0x82857E00u; a < 0x82858800u; a += 4) {
    if (LD32(base, a) != stage) continue;
    const uint32_t name = LD32(base, a + 4), setup = LD32(base, a + 0x18);
    if (name < 0x82000000u || name >= 0x82010000u) continue;
    if (setup < 0x82C00000u || setup >= 0x82E80000u) continue;
    return LD32(base, setup + 0x14);
  }
  return 0;
}
// AI list id containing `ptr` (the nearest list start at or below it).
uint32_t ge_ai_list_id(uint8_t* base, uint32_t table, uint32_t ptr, uint32_t* start) {
  uint32_t best = 0, best_id = 0xFFFFFFFFu;
  for (int i = 0; table && i < 512; ++i) {
    const uint32_t lp = LD32(base, table + i * 8), id = LD32(base, table + i * 8 + 4);
    if (!lp) break;
    if (lp <= ptr && lp > best) { best = lp; best_id = id; }
  }
  if (start) *start = best;
  return best_id;
}
}  // namespace

void ge_log_npc_paths(uint8_t* base) {
  static uint32_t poll = 0;
  static bool on = false;
  if ((poll++ % 16) == 0) on = REXCVAR_GET(npc_path_log);
  if (!on || (poll % 4) != 0) return;  // once a second
  struct Npc {
    float x = 0, y = 0, z = 0;
    uint32_t still = 0;     // seconds without moving
    uint32_t list = 0;      // AI list pointer last seen
    int reported = 0;       // stuck lines logged for this stop (at 15 s and 60 s)
  };
  static std::unordered_map<uint32_t, Npc> npcs;
  static uint32_t stage_seen = 0, table = 0;
  static uint32_t lines = 0, minute = 0;
  const uint32_t stage = LD32(base, 0x82423E00u);
  if (stage != stage_seen) {
    stage_seen = stage;
    npcs.clear();
    table = stage == 90u ? 0 : ge_level_ai_table(base, stage);
    if (table) REXKRNL_INFO("ge npc: stage {}, AI list table {:08X}", stage, table);
  }
  if (!table) return;
  if (++minute >= 60) { minute = 0; lines = 0; }
  const uint32_t pl = LD32(base, ge::mp::kPlayerTable);
  uint32_t prop = pl ? LD32(base, pl + 0x1ACu) : 0;
  // Props live in the game image's heap and characters in its 0x4xxxxxxx
  // heap; anything else (a list being changed under us) ends the walk.
  auto prop_ok = [](uint32_t p) { return p >= 0x82000000u && p < 0x83200000u; };
  if (!prop_ok(prop)) return;
  for (int i = 0; i < 2000 && prop_ok(LD32(base, prop + 0x2Cu)); ++i) prop = LD32(base, prop + 0x2Cu);
  for (int i = 0; i < 2000 && prop_ok(prop); ++i, prop = LD32(base, prop + 0x28u)) {
    if (base[prop] != 3) continue;
    const uint32_t chr = LD32(base, prop + 0x08u);
    if (chr < 0x40000000u || chr >= 0x50000000u || LD32(base, chr + 0x18u) != prop) continue;
    const int num = static_cast<int16_t>(LD16(base, chr));
    const uint32_t action = base[chr + 7];
    const uint32_t list = LD32(base, chr + 0x104u);
    const uint32_t step = LD16(base, chr + 0x108u);
    const float x = LDF32(base, prop + 0x0Cu), y = LDF32(base, prop + 0x10u),
                z = LDF32(base, prop + 0x14u);
    Npc& n = npcs[chr];
    uint32_t list_start = 0;
    if (list != n.list) {
      if (n.list && lines < 60) {
        ++lines;
        REXKRNL_INFO("ge npc: chr {} now on AI list {:04X} (action {}, at {:.0f},{:.0f},{:.0f})",
                     num, ge_ai_list_id(base, table, list, nullptr), action, x, y, z);
      }
      n.list = list;
    }
    const float moved = std::fabs(x - n.x) + std::fabs(y - n.y) + std::fabs(z - n.z);
    n.x = x; n.y = y; n.z = z;
    // Running or walking to a position (N64 action numbers 13 and 15, which
    // XBLA keeps). Patrols (14) are left out: a patrol out of view jumps from
    // point to point and sits still in between, which looked stuck.
    const bool moving_action = action == 13 || action == 15;
    if (moved > 2.f || !moving_action) {
      n.still = 0;
      n.reported = 0;
      continue;
    }
    // Out of view, the game moves characters from point to point with pauses,
    // so a 15 s stop can be normal; one still stopped at 60 s is stuck.
    ++n.still;
    if (((n.still >= 15 && n.reported == 0) || (n.still >= 60 && n.reported == 1)) && lines < 60) {
      ++n.reported;
      ++lines;
      const uint32_t id = ge_ai_list_id(base, table, list, &list_start);
        const uint32_t cmd = list >= 0x82000000u && list < 0x83200000u ? base[list + step] : 0;
      REXKRNL_INFO("ge npc stuck: chr {} has not moved for {} s at {:.0f},{:.0f},{:.0f}; action {}, "
                   "AI list {:04X} step {} (command {:02X})",
                   num, n.still, x, y, z, action, id, step, cmd);
    }
  }
}

// Dam, classic graphics: five triangles of the mountain model (original\
// background\dam\default.bin's first mesh, a triangle soup of 24-byte vertices)
// stand out of the ridges: triangle 22 (vertices at file offset 0x763C) as a
// long spike across the sky from the base below the tower, 19-21 as a thin fin
// above that peak, and the one at vertex 1395 as a flat blue band across the
// far mountains (its third point lies ~1800 units east of its neighbours).
// They are collapsed here once the level data is in memory: each one's second
// and third points are moved onto its first, so it covers no pixels. Found by
// hiding the frame's triangles one by one (gpu_native_hide) at each spot.
namespace {
constexpr uint8_t kDamSpike[4 * 72] = {
    0x45, 0x82, 0x3C, 0x00, 0x44, 0xAF, 0x00, 0x02, 0xC4, 0x1B, 0xF0, 0x01, 0x05, 0x42, 0x5A, 0x1F, 0x00, 0x71,
    0xFF, 0xFD, 0xFF, 0xB0, 0xC0, 0xCD, 0x45, 0x81, 0x60, 0x00, 0x44, 0xED, 0x80, 0x02, 0xC4, 0xCF, 0xF8, 0x01,
    0x05, 0x42, 0x5A, 0x1F, 0xFF, 0xFF, 0xFF, 0xCD, 0xFF, 0xFF, 0xFF, 0xFF, 0x45, 0x76, 0xB8, 0x00, 0x44, 0x3B,
    0x80, 0x02, 0xC4, 0x34, 0x50, 0x01, 0x05, 0x42, 0x5A, 0x1F, 0x00, 0x70, 0x00, 0x32, 0xFF, 0x6C, 0x75, 0x7D,
    0x45, 0x82, 0x3C, 0x00, 0x44, 0xAF, 0x00, 0x02, 0xC4, 0x1B, 0xF0, 0x01, 0x2B, 0x82, 0xA2, 0x9F, 0x00, 0x71,
    0xFF, 0xFD, 0xFF, 0xB0, 0xC0, 0xCD, 0x45, 0x76, 0xB8, 0x00, 0x44, 0x3B, 0x80, 0x02, 0xC4, 0x34, 0x50, 0x01,
    0x2B, 0x82, 0xA2, 0x9F, 0x00, 0x70, 0x00, 0x32, 0xFF, 0x6C, 0x75, 0x7D, 0x45, 0x67, 0x40, 0x00, 0x44, 0x8F,
    0xC0, 0x01, 0xC3, 0x7A, 0x00, 0x00, 0x2B, 0x82, 0xA2, 0x9F, 0x00, 0x9A, 0x00, 0x17, 0xFF, 0x33, 0x33, 0x33,
    0x45, 0x70, 0xA0, 0x00, 0x44, 0x61, 0x00, 0x00, 0x42, 0xFA, 0x00, 0x00, 0x11, 0xB6, 0xA4, 0x00, 0x00, 0x24,
    0x01, 0x6E, 0xFF, 0xEC, 0xEC, 0xEC, 0x45, 0x82, 0x3C, 0x00, 0x44, 0xAF, 0x00, 0x02, 0xC4, 0x1B, 0xF0, 0x01,
    0x11, 0xB6, 0xA4, 0x00, 0x00, 0xEF, 0x01, 0xFF, 0xFF, 0xB0, 0xC0, 0xCD, 0x45, 0x67, 0x40, 0x00, 0x44, 0x8F,
    0xC0, 0x01, 0xC3, 0x7A, 0x00, 0x00, 0x11, 0xB6, 0xA4, 0x00, 0x00, 0xA4, 0x01, 0x6E, 0xFF, 0x33, 0x33, 0x33,
    0x45, 0x70, 0xA0, 0x00, 0x44, 0x61, 0x00, 0x00, 0x42, 0xFA, 0x00, 0x00, 0x13, 0x95, 0x8F, 0x41, 0x00, 0x24,
    0x01, 0x6E, 0xFF, 0xEC, 0xEC, 0xEC, 0x45, 0x67, 0x40, 0x00, 0x44, 0x8F, 0xC0, 0x01, 0xC3, 0x7A, 0x00, 0x00,
    0x13, 0x95, 0x8F, 0x41, 0x00, 0xA4, 0x01, 0x6E, 0xFF, 0x33, 0x33, 0x33, 0x45, 0x43, 0x50, 0x00, 0x43, 0xC8,
    0x00, 0x00, 0x43, 0x7A, 0x00, 0x00, 0x13, 0x95, 0x8F, 0x41, 0x00, 0x00, 0x00, 0x81, 0xFF, 0x75, 0x80, 0x89};
constexpr uint8_t kDamBand[72] = {
    0x45, 0x87, 0x64, 0x00, 0x44, 0xEF, 0x60, 0x02, 0xC5, 0x41, 0x5C, 0x01, 0x11, 0x76, 0xAC, 0x13, 0x00, 0x2C,
    0x00, 0x1E, 0xFF, 0xFF, 0xFF, 0xFF, 0x45, 0x8F, 0x20, 0x00, 0x44, 0xA8, 0xC0, 0x02, 0xC5, 0x0C, 0x8C, 0x00,
    0x11, 0x76, 0xAC, 0x13, 0x00, 0x08, 0x00, 0x2F, 0xFF, 0x11, 0x11, 0x11, 0x45, 0xC6, 0x42, 0x42, 0x44, 0xB2,
    0x92, 0x59, 0xC5, 0x1B, 0xA2, 0x21, 0x11, 0x76, 0xAC, 0x13, 0x00, 0x0D, 0x00, 0x17, 0xFF, 0x11, 0x11, 0x11};
struct DamFix {
  const uint8_t* bytes;
  size_t size;  // a whole number of triangles (72 bytes each)
};
constexpr DamFix kDamFixes[] = {{kDamSpike, sizeof(kDamSpike)}, {kDamBand, sizeof(kDamBand)}};

// Calls fn(from, to) for each stretch of host memory in [p, end) that the
// level-data searches below may read. Windows: the committed, readable
// regions. Linux: the readable mappings (/proc/self/maps), and in them only
// the pages already in memory (mincore): guest memory is a shared memory file
// there, and reading a page nobody has written would add it to the file. Other
// systems: none, so those fixes don't run there. writable_only leaves out the
// parts that can't be written at the moment.
template <typename Fn>
void ge_for_each_readable(uint8_t* p, uint8_t* const end, Fn&& fn, bool writable_only = false) {
#if defined(_WIN32)
  while (p < end) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) break;
    uint8_t* const region_end = std::min(end, static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize);
    const bool readable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                          (mbi.Protect & (PAGE_READWRITE | (writable_only ? 0 : PAGE_READONLY) | PAGE_EXECUTE_READWRITE));
    if (readable) fn(p, region_end);
    p = region_end;
  }
#elif defined(__linux__)
  std::vector<std::pair<uintptr_t, uintptr_t>> ranges;
  if (FILE* maps = std::fopen("/proc/self/maps", "r")) {
    char line[256];
    bool line_start = true;
    while (std::fgets(line, sizeof(line), maps)) {
      const bool at_start = line_start;
      line_start = std::strchr(line, '\n') != nullptr;  // long lines come in parts
      unsigned long from = 0, to = 0;
      char perms[5] = {};
      if (at_start && std::sscanf(line, "%lx-%lx %4s", &from, &to, perms) == 3 && perms[0] == 'r' &&
          (!writable_only || perms[1] == 'w')) {
        // The GPU caches' write watches split the mapping: join the pieces again.
        if (!ranges.empty() && ranges.back().second == from) ranges.back().second = to;
        else ranges.emplace_back(from, to);
      }
    }
    std::fclose(maps);
  }
  const uintptr_t page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
  std::vector<unsigned char> resident;
  for (const auto& [from, to] : ranges) {
    const uintptr_t lo = std::max(reinterpret_cast<uintptr_t>(p), from) & ~(page - 1);
    const uintptr_t hi = std::min(reinterpret_cast<uintptr_t>(end), to);
    if (lo >= hi) continue;
    const size_t pages = (hi - lo + page - 1) / page;
    resident.resize(pages);
    if (mincore(reinterpret_cast<void*>(lo), hi - lo, resident.data()) != 0) continue;
    for (size_t i = 0; i < pages;) {
      if (!(resident[i] & 1)) {
        ++i;
        continue;
      }
      size_t j = i;
      while (j < pages && (resident[j] & 1)) ++j;
      fn(reinterpret_cast<uint8_t*>(lo + i * page), reinterpret_cast<uint8_t*>(std::min(hi, lo + j * page)));
      i = j;
    }
  }
#else
  (void)p;
  (void)end;
  (void)fn;
#endif
}

// Patches every copy of every run in the committed parts of [lo, lo + size) of
// guest memory; returns the number of runs patched.
int ge_patch_dam_spike_in(uint8_t* base, uint32_t lo, uint32_t size) {
  int patched = 0;
  ge_for_each_readable(base + lo, base + lo + size, [&](uint8_t* p, uint8_t* const region_end) {
    // Vertex data is 4-byte aligned; each run's first word is rare.
    for (uint8_t* q = p; q + 72 <= region_end; q += 4) {
      for (const DamFix& fix : kDamFixes) {
        if (std::memcmp(q, fix.bytes, 4) != 0 || q + fix.size > region_end) continue;
        if (std::memcmp(q, fix.bytes, fix.size) != 0) continue;
        for (size_t t = 0; t < fix.size; t += 72) {
          std::memcpy(q + t + 24, q + t, 12);
          std::memcpy(q + t + 48, q + t, 12);
        }
        ++patched;
      }
    }
  });
  return patched;
}

// Each time Dam (stage 33) is entered, the copy the GPU draws from (physical
// memory, seen at 0xA0000000+; the level loads both backgrounds) is searched
// every two seconds on a thread of its own until it is found and patched
// (a search takes ~0.2 s).
void ge_fix_dam_spike(uint8_t* base) {
  static uint32_t last_stage = 0;
  static int found = 0;  // runs patched since Dam was entered
  const uint32_t stage = LD32(base, 0x82423E00u);
  if (stage != last_stage) {
    last_stage = stage;
    found = 0;
  }
  if (stage != 33u || found >= int(std::size(kDamFixes))) return;
  const auto t0 = std::chrono::steady_clock::now();
  const int n = ge_patch_dam_spike_in(base, 0xA0000000u, 0x20000000u);
  if (n) {
    found += n;
    REXKRNL_INFO("GEDAMSPIKE collapsed {} of the mountain's stray triangle runs (search {:.0f} ms)", n,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
}

// Train (stage 25), remastered graphics (#42): the new bellows gangway between
// the last brown carriage and the blue one (new\background\train\default.bin)
// still holds the classic gangway's blue-black lining. A 16-vertex strip (file
// offset 0x79D8C) has its two side walls exactly on the bellows' walls (z
// -199.68 and -102.40, x -10618.88..-10531.84, y 128..317.44) and is drawn
// after them, so those walls flickered between the lining and the shiny black
// bellows as the player moved. The lining's ceiling (y 317.44) is the gangway's
// top as the player sees it, so the lining is kept on all sides: its side walls
// move 1 unit in from the bellows' walls, toward the middle of the gangway. The
// piece toward the brown carriage (runs at 0x52924, 0x531F4, 0x5482C) starts
// 15.36 units inside the bellows (x -10531.84): its wall vertices there move
// the same 1 unit in, so it meets the strip and leans away from the bellows to
// its own far end (x -10501.12, past the bellows), which stays. Classic mode
// draws the classic background's own copy (white vertex colours, other
// meshes), which doesn't match these bytes.
constexpr uint8_t kTrainStrip[16 * 24] = {
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x9E, 0xB8, 0x52, 0xC3, 0x47, 0xAE, 0x14, 0x00, 0x08, 0x04, 0x00, 0x00, 0xFD, 0x00, 0x80, 0xFF, 0x36, 0x36, 0x30,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x9E, 0xB8, 0x52, 0xC2, 0xCC, 0xCC, 0xCD, 0x00, 0x08, 0x04, 0x00, 0x00, 0xFD, 0xFF, 0x50, 0xFF, 0x35, 0x35, 0x30,
    0xC6, 0x25, 0xEB, 0x85, 0x43, 0x9E, 0xB8, 0x52, 0xC2, 0xCC, 0xCC, 0xCD, 0x00, 0x08, 0x04, 0x00, 0x00, 0x00, 0xFF, 0x50, 0xFF, 0x39, 0x33, 0x28,
    0xC6, 0x25, 0xEB, 0x85, 0x43, 0x9E, 0xB8, 0x52, 0xC3, 0x47, 0xAE, 0x14, 0x00, 0x08, 0x04, 0x00, 0x00, 0x00, 0x00, 0x80, 0xFF, 0x41, 0x38, 0x2A,
    0xC6, 0x25, 0xEB, 0x85, 0x43, 0x00, 0x00, 0x00, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xFF, 0x4E, 0x48, 0x3E,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x00, 0x00, 0x00, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0x01, 0x00, 0x00, 0x80, 0xFF, 0x42, 0x41, 0x3C,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x9E, 0xB8, 0x52, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0x00, 0xFD, 0xFE, 0x40, 0xFF, 0x7A, 0x79, 0x74,
    0xC6, 0x25, 0xEB, 0x85, 0x43, 0x9E, 0xB8, 0x52, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0xFF, 0xFE, 0xFE, 0x40, 0xFF, 0x59, 0x50, 0x43,
    0xC6, 0x26, 0x66, 0x66, 0x42, 0xCC, 0xCC, 0xCC, 0xC2, 0xCC, 0xCC, 0xCD, 0x00, 0x08, 0x04, 0x00, 0xFF, 0x80, 0xFF, 0xC0, 0xFF, 0x41, 0x3D, 0x36,
    0xC6, 0x26, 0x66, 0x66, 0x42, 0xCC, 0xCC, 0xCC, 0xC3, 0x47, 0xAE, 0x14, 0x00, 0x08, 0x04, 0x00, 0xFF, 0x80, 0x00, 0xBF, 0xFF, 0x4B, 0x45, 0x3C,
    0xC6, 0x24, 0x14, 0x7B, 0x42, 0xCC, 0xCC, 0xCC, 0xC3, 0x47, 0xAE, 0x14, 0x00, 0x08, 0x04, 0x00, 0x01, 0x00, 0x00, 0xBF, 0xFF, 0x44, 0x43, 0x3E,
    0xC6, 0x24, 0x14, 0x7B, 0x42, 0xCC, 0xCC, 0xCC, 0xC2, 0xCC, 0xCC, 0xCD, 0x00, 0x08, 0x04, 0x00, 0x01, 0x00, 0xFF, 0xC0, 0xFF, 0x46, 0x46, 0x42,
    0xC6, 0x25, 0xEB, 0x85, 0x43, 0x9E, 0xB8, 0x52, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0xFF, 0x06, 0x02, 0xAD, 0xFF, 0x44, 0x3E, 0x35,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x9E, 0xB8, 0x52, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0xFF, 0xFE, 0x02, 0xAD, 0xFF, 0x51, 0x51, 0x4E,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x00, 0x00, 0x00, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xFF, 0x3F, 0x3E, 0x3A,
    0xC6, 0x25, 0xEB, 0x85, 0x43, 0x00, 0x00, 0x00, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0xFF, 0x09, 0x00, 0x7F, 0xFF, 0x49, 0x45, 0x3E,
};
constexpr uint8_t kTrainEndA[4 * 24] = {
    0xC6, 0x24, 0x14, 0x7B, 0x43, 0x82, 0x8F, 0x5C, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0x00, 0x20, 0x00, 0x23, 0xFF, 0x95, 0x97, 0x93,
    0xC6, 0x24, 0x14, 0x7B, 0x43, 0x9E, 0xB8, 0x52, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0x00, 0x20, 0xFF, 0xFD, 0xFF, 0xFB, 0xFE, 0xF9,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x9E, 0xB8, 0x52, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0xFF, 0xFE, 0xFF, 0xFD, 0xFF, 0xCC, 0xCC, 0xC5,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x82, 0x8F, 0x5C, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x24, 0xFF, 0x73, 0x72, 0x6C,
};
constexpr uint8_t kTrainEndB[4 * 24] = {
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x00, 0x00, 0x00, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xFF, 0x44, 0x44, 0x40,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x4C, 0xCC, 0xCD, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0x00, 0x33, 0x00, 0x80, 0xFF, 0x55, 0x55, 0x51,
    0xC6, 0x24, 0x14, 0x7B, 0x43, 0x4C, 0xCC, 0xCD, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0x00, 0x33, 0x00, 0x77, 0xFF, 0x58, 0x5A, 0x58,
    0xC6, 0x24, 0x14, 0x7B, 0x43, 0x00, 0x00, 0x00, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x77, 0xFF, 0x43, 0x44, 0x42,
};
constexpr uint8_t kTrainEndC[8 * 24] = {
    0xC6, 0x24, 0x14, 0x7B, 0x43, 0x4C, 0xCC, 0xCD, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0x00, 0x21, 0x00, 0x4B, 0xFF, 0x5D, 0x5E, 0x5A,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x4C, 0xCC, 0xCD, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x4B, 0xFF, 0x60, 0x5F, 0x59,
    0xC6, 0x24, 0x14, 0x7B, 0x43, 0x00, 0x00, 0x00, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0x00, 0x22, 0x00, 0x7F, 0xFF, 0x45, 0x46, 0x43,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x00, 0x00, 0x00, 0xC3, 0x47, 0xAE, 0x14, 0x1F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7F, 0xFF, 0x42, 0x41, 0x3C,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x82, 0x8F, 0x5C, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0x00, 0x5A, 0x00, 0x80, 0xFF, 0x62, 0x62, 0x5D,
    0xC6, 0x24, 0x8F, 0x5C, 0x43, 0x9E, 0xB8, 0x52, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0x00, 0x80, 0x00, 0x80, 0xFF, 0xD3, 0xD4, 0xCF,
    0xC6, 0x24, 0x14, 0x7B, 0x43, 0x9E, 0xB8, 0x52, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0x00, 0x80, 0x00, 0x77, 0xFF, 0xFB, 0xFF, 0xFB,
    0xC6, 0x24, 0x14, 0x7B, 0x43, 0x82, 0x8F, 0x5C, 0xC2, 0xCC, 0xCC, 0xCD, 0x20, 0x10, 0x00, 0x00, 0x00, 0x5A, 0x00, 0x77, 0xFF, 0x92, 0x95, 0x91,
};
// One edit moves vertex v of the run by dz along z (toward the middle of the
// gangway, which lies between z -199.68 and -102.40).
struct TrainNudge {
  uint8_t v;
  int8_t dz;
};
struct TrainFix {
  const uint8_t* bytes;
  size_t size;  // whole 24-byte vertices: float3 position, normal, s16 u/v, colour
  TrainNudge nudges[8];
  int count;
};
constexpr TrainFix kTrainFixes[] = {
    {kTrainStrip, sizeof(kTrainStrip), {{4, 1}, {5, 1}, {6, 1}, {7, 1}, {12, -1}, {13, -1}, {14, -1}, {15, -1}}, 8},
    {kTrainEndA, sizeof(kTrainEndA), {{2, 1}, {3, 1}}, 2},
    {kTrainEndB, sizeof(kTrainEndB), {{0, -1}, {1, -1}}, 2},
    {kTrainEndC, sizeof(kTrainEndC), {{1, 1}, {3, 1}, {4, -1}, {5, -1}}, 4},
};

void ge_apply_train_fix(uint8_t* q, const TrainFix& fix) {
  for (int i = 0; i < fix.count; ++i) {
    uint8_t* const z = q + 24 * fix.nudges[i].v + 8;  // big-endian float
    uint32_t bits = (uint32_t(z[0]) << 24) | (uint32_t(z[1]) << 16) | (uint32_t(z[2]) << 8) | z[3];
    float f;
    std::memcpy(&f, &bits, 4);
    f += fix.nudges[i].dz;
    std::memcpy(&bits, &f, 4);
    z[0] = uint8_t(bits >> 24);
    z[1] = uint8_t(bits >> 16);
    z[2] = uint8_t(bits >> 8);
    z[3] = uint8_t(bits);
  }
}

// Same search as ge_patch_dam_spike_in, for the Train runs.
int ge_patch_train_gangway_in(uint8_t* base, uint32_t lo, uint32_t size) {
  int patched = 0;
  ge_for_each_readable(base + lo, base + lo + size, [&](uint8_t* p, uint8_t* const region_end) {
    for (uint8_t* q = p; q + 4 * 24 <= region_end; q += 4) {
      if (q[0] != 0xC6 || q[1] != 0x24) continue;
      for (const TrainFix& fix : kTrainFixes) {
        if (q + fix.size > region_end || std::memcmp(q, fix.bytes, fix.size) != 0) continue;
        ge_apply_train_fix(q, fix);
        ++patched;
      }
    }
  });
  return patched;
}

void ge_fix_train_gangway(uint8_t* base) {
  static uint32_t last_stage = 0;
  static int found = 0;  // runs patched since Train was entered
  const uint32_t stage = LD32(base, 0x82423E00u);
  if (stage != last_stage) {
    last_stage = stage;
    found = 0;
  }
  if (stage != 25u || found >= int(std::size(kTrainFixes))) return;
  const auto t0 = std::chrono::steady_clock::now();
  const int n = ge_patch_train_gangway_in(base, 0xA0000000u, 0x20000000u);
  if (n) {
    found += n;
    REXKRNL_INFO("GETRAINGANGWAY fixed {} of the blue carriage gangway's lining runs (#42, search {:.0f} ms)", n,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
}

// Bunker 1 (stage 9), remastered graphics (#41): outside the exit door, the new
// background leaves a hole round the helipad and fills it with a flat ring of
// 14 quads (56 vertices of 32 bytes at file offset 0x8DB08 of
// new\background\bunker\default.bin: float3 position, normal, s16 u/v /256,
// second u/v, two colours; all at y 850) that lays a ragged snow edge over the
// tarmac through a mask texture. The ring's first u/v set disagrees from quad
// to quad (mostly across the ring, some reversed, rotated or squashed), so
// each quad showed its own slice of the snow edge with straight cuts between
// them: white wedges over the tarmac. Here v runs from 0 on the outer edge to 1
// on the inner edge, the way the mask's snow edge runs, and u follows the ring
// (21 repeats round it), so the snow edge goes evenly round the helipad. The
// second u/v set (the tarmac) is left alone. The first colour (the snow's
// shade) also differed between two quads at the same corner, which left
// straight light and dark steps across the snow near the stairs; each corner
// now gets the average of its copies, so the shade runs smoothly.
// The new background also keeps a white, untextured fan of 12 triangles
// (13 vertices of 20 bytes at 0x7386C: position, normal, colour) lying exactly
// on the helipad, under the textured helipad drawn from the same corners. The
// two fought for the same pixels: a grey band of fine lines across the
// helipad. The fan is collapsed onto its first vertex, so it covers nothing.
// Classic mode uses the classic background, which has neither run.
constexpr int16_t kBunkerRingOldUV[56][2] = {
    {-11, 7},   {17, 240},  {224, 244}, {284, 13},  {-18, 33},  {25, 248},  {217, 252}, {256, 38},
    {-23, 49},  {17, 244},  {224, 244}, {272, 50},  {-23, 12},  {27, 244},  {237, 241}, {276, 8},
    {-27, 15},  {17, 236},  {239, 238}, {289, 18},  {-20, 9},   {26, 242},  {240, 239}, {284, 5},
    {-3, 14},   {14, 243},  {231, 242}, {306, 13},  {-39, 28},  {5, 239},   {83, 256},  {71, 53},
    {71, 53},   {83, 256},  {225, 227}, {274, 12},  {146, 11},  {154, 227}, {242, 228}, {271, 12},
    {-55, 10},  {15, 246},  {244, 246}, {271, 9},   {-38, 15},  {20, 239},  {255, 240}, {296, 16},
    {-17, 23},  {8, 243},   {190, 237}, {242, 15},  {255, 1},   {222, 243}, {3, 247},   {-57, 6}};
constexpr int16_t kBunkerRingNewUV[56][2] = {
    {1932, 0},   {1471, 0},   {1471, 256}, {1932, 256}, {2351, 0},   {1932, 0},   {1932, 256}, {2351, 256},
    {2816, 0},   {2351, 0},   {2351, 256}, {2816, 256}, {3224, 0},   {2816, 0},   {2816, 256}, {3224, 256},
    {3598, 0},   {3224, 0},   {3224, 256}, {3598, 256}, {4078, 0},   {3598, 0},   {3598, 256}, {4078, 256},
    {4366, 0},   {4078, 0},   {4078, 256}, {4366, 256}, {4465, 0},   {4366, 0},   {4465, 256}, {4366, 256},
    {4646, 0},   {4465, 0},   {4465, 256}, {4646, 256}, {4850, 0},   {4646, 0},   {4646, 256}, {4850, 256},
    {5376, 256}, {5376, 0},   {4850, 0},   {4850, 256}, {580, 0},    {0, 0},      {0, 256},    {580, 256},
    {965, 0},    {580, 0},    {580, 256},  {965, 256},  {1471, 0},   {965, 0},    {965, 256},  {1471, 256}};
constexpr uint8_t kBunkerRingFirst[12] = {0x45, 0x42, 0xC9, 0x54, 0x44, 0x54, 0x80, 0x02, 0xC6, 0x3B, 0xC2, 0x99};

// True if the 56 vertices at q are the ring as Rare left it: the first
// position, every vertex at y 850 (0x44548002 or 0x44548003) and the old u/v set.
bool ge_is_bunker_ring(const uint8_t* q) {
  if (std::memcmp(q, kBunkerRingFirst, sizeof(kBunkerRingFirst)) != 0) return false;
  for (int v = 0; v < 56; ++v) {
    const uint8_t* const p = q + 32 * v;
    if (p[4] != 0x44 || p[5] != 0x54 || p[6] != 0x80 || (p[7] & 0xFE) != 0x02) return false;
    const int16_t u = int16_t((p[16] << 8) | p[17]), w = int16_t((p[18] << 8) | p[19]);
    if (u != kBunkerRingOldUV[v][0] || w != kBunkerRingOldUV[v][1]) return false;
  }
  return true;
}

constexpr uint8_t kBunkerFan[13 * 20] = {
    0x44, 0x19, 0x8C, 0x38, 0x44, 0x54, 0x80, 0x01, 0xC6, 0x0A, 0xD8, 0x8D, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0xC4, 0x68, 0x85, 0x5A, 0x44, 0x54, 0x80, 0x02, 0xC6, 0x03, 0x6E, 0x99, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0xC4, 0x11, 0x05, 0x5A, 0x44, 0x54, 0x80, 0x02, 0xC5, 0xFB, 0x32, 0x88, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0xC3, 0x14, 0x6A, 0xC4, 0x44, 0x54, 0x80, 0x02, 0xC5, 0xF6, 0xD2, 0x89, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x44, 0xA5, 0x40, 0x5F, 0x44, 0x54, 0x80, 0x01, 0xC6, 0x03, 0x51, 0x50, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x44, 0x4A, 0xEA, 0x0D, 0x44, 0x54, 0x80, 0x02, 0xC6, 0x0B, 0x57, 0x7E, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x44, 0xE0, 0xDF, 0x98, 0x44, 0x54, 0x80, 0x02, 0xC6, 0x0D, 0xD2, 0x34, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x44, 0xF9, 0x8E, 0x82, 0x44, 0x54, 0x80, 0x02, 0xC6, 0x0E, 0x51, 0x27, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x45, 0x24, 0xFE, 0xA8, 0x44, 0x54, 0x80, 0x02, 0xC6, 0x02, 0x56, 0x99, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x45, 0x41, 0x6E, 0xA8, 0x44, 0x54, 0x80, 0x02, 0xC6, 0x10, 0xBD, 0x44, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x44, 0xEE, 0x1D, 0x50, 0x44, 0x54, 0x80, 0x02, 0xC5, 0xF2, 0x72, 0x88, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x44, 0x32, 0xBA, 0xA4, 0x44, 0x54, 0x80, 0x02, 0xC5, 0xEC, 0x3F, 0xDD, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x40, 0x4F, 0xF9, 0xA4, 0x44, 0x54, 0x80, 0x02, 0xC5, 0xF0, 0x9F, 0xDE, 0x00, 0x07, 0xFC, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
};

void ge_apply_bunker_ring_fix(uint8_t* q) {
  for (int v = 0; v < 56; ++v) {
    uint8_t* const uv = q + 32 * v + 16;
    for (int c = 0; c < 2; ++c) {
      const uint16_t s = uint16_t(kBunkerRingNewUV[v][c]);
      uv[2 * c] = uint8_t(s >> 8);
      uv[2 * c + 1] = uint8_t(s);
    }
  }
  // Snow shade (first colour, A B G R at +24): one value per corner.
  for (int v = 0; v < 56; ++v) {
    int same[4], n = 0;
    for (int w = 0; w < 56 && n < 4; ++w) {
      if (std::memcmp(q + 32 * v, q + 32 * w, 12) == 0) same[n++] = w;
    }
    if (same[0] != v || n < 2) continue;  // done from the corner's first copy
    for (int c = 1; c < 4; ++c) {
      int sum = 0;
      for (int i = 0; i < n; ++i) sum += q[32 * same[i] + 24 + c];
      const uint8_t avg = uint8_t((sum + n / 2) / n);
      for (int i = 0; i < n; ++i) q[32 * same[i] + 24 + c] = avg;
    }
  }
}

// Returns the rings fixed and adds the fans collapsed to *fans.
int ge_patch_bunker_ring_in(uint8_t* base, uint32_t lo, uint32_t size, int* fans) {
  int patched = 0;
  ge_for_each_readable(base + lo, base + lo + size, [&](uint8_t* p, uint8_t* const region_end) {
    for (uint8_t* q = p; q + sizeof(kBunkerFan) <= region_end; q += 4) {
      if (q[0] == 0x45 && q[1] == 0x42 && q + 56 * 32 <= region_end && ge_is_bunker_ring(q)) {
        ge_apply_bunker_ring_fix(q);
        ++patched;
      } else if (q[0] == 0x44 && q[1] == 0x19 && std::memcmp(q, kBunkerFan, sizeof(kBunkerFan)) == 0) {
        for (int v = 1; v < 13; ++v) std::memcpy(q + 20 * v, q, 12);
        ++*fans;
      }
    }
  });
  return patched;
}

void ge_fix_bunker_ring(uint8_t* base) {
  static uint32_t last_stage = 0;
  static int rings = 0, fans = 0;  // fixed since Bunker 1 was entered
  const uint32_t stage = LD32(base, 0x82423E00u);
  if (stage != last_stage) {
    last_stage = stage;
    rings = fans = 0;
  }
  if (stage != 9u || (rings && fans)) return;
  const auto t0 = std::chrono::steady_clock::now();
  int new_fans = 0;
  const int n = ge_patch_bunker_ring_in(base, 0xA0000000u, 0x20000000u, &new_fans);
  if (n || new_fans) {
    rings += n;
    fans += new_fans;
    REXKRNL_INFO("GEBUNKERRING fixed {} helipad snow ring(s) and {} helipad fan(s) (#41, search {:.0f} ms)", n, new_fans,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
}

// Aztec (stage 0x1C), remastered graphics (#44): the shuttle's red external
// tank (new\prop\shuttle\default.bin, 24-byte vertices at file offset 0x888:
// float3 position, normal, u/v, colour) narrows at the bottom to an octagon of
// radius 100 (vertices 72-80, y 666.67) and stops there: there is no bottom.
// The launch cutscene looks up at it from below, into the open tube, whose far
// inside wall is a back face and isn't drawn, so the wall behind showed through
// the tank. The ring's vertices move onto the tank's axis (x -1468.49,
// z 294.70), which closes the bottom with a shallow cone in the tank's own
// texture. The model is in memory from the level's start, before the ending.
// (The two boosters' bottoms are open too, but the cutscene never shows them.)
constexpr uint8_t kShuttleTankRing[9 * 24] = {
    0xC4, 0xC4, 0x0F, 0x99, 0x44, 0x26, 0xAA, 0xAB, 0x43, 0x93, 0x5A, 0x25, 0x00, 0x09, 0x17, 0x03, 0xF0, 0x01, 0x40, 0x00, 0xFF, 0x00, 0x11, 0x73,
    0xC4, 0xC0, 0x66, 0x57, 0x44, 0x26, 0xAA, 0xAB, 0x43, 0xB6, 0xB5, 0x1C, 0x0B, 0x39, 0x17, 0x4D, 0x00, 0x00, 0x40, 0x00, 0xFF, 0x00, 0x00, 0x62,
    0xC4, 0xB7, 0x8F, 0x99, 0x44, 0x26, 0xAA, 0xAB, 0x43, 0xC5, 0x5A, 0x25, 0x0F, 0xD9, 0x14, 0x00, 0x10, 0x00, 0x40, 0x00, 0xFF, 0x00, 0x00, 0x62,
    0xC4, 0xAE, 0xB8, 0xDB, 0x44, 0x26, 0xAA, 0xAB, 0x43, 0xB6, 0xB5, 0x1C, 0x0B, 0x39, 0x14, 0xB3, 0x20, 0x00, 0x40, 0x00, 0xFF, 0x00, 0x00, 0x62,
    0xC4, 0xAB, 0x0F, 0x99, 0x44, 0x26, 0xAA, 0xAB, 0x43, 0x93, 0x5A, 0x25, 0x00, 0x09, 0x14, 0xFD, 0x30, 0x00, 0x40, 0x00, 0xFF, 0x00, 0x11, 0x73,
    0xC4, 0xAE, 0xB8, 0xDB, 0x44, 0x26, 0xAA, 0xAB, 0x43, 0x5F, 0xFE, 0x5A, 0x34, 0xD9, 0x14, 0xB3, 0x40, 0x00, 0x40, 0x00, 0xFF, 0x00, 0x00, 0x51,
    0xC4, 0xB7, 0x8F, 0x99, 0x44, 0x26, 0xAA, 0xAB, 0x43, 0x42, 0xB4, 0x49, 0x30, 0x39, 0x14, 0x00, 0x50, 0x00, 0x40, 0x00, 0xFF, 0x00, 0x00, 0x2F,
    0xC4, 0xB7, 0x8F, 0x99, 0x44, 0x26, 0xAA, 0xAB, 0x43, 0x42, 0xB4, 0x49, 0x30, 0x39, 0x14, 0x00, 0xD0, 0x01, 0x40, 0x00, 0xFF, 0x00, 0x00, 0x2F,
    0xC4, 0xC0, 0x66, 0x57, 0x44, 0x26, 0xAA, 0xAB, 0x43, 0x5F, 0xFE, 0x5A, 0x34, 0xD9, 0x17, 0x4D, 0xE0, 0x01, 0x40, 0x00, 0xFF, 0x00, 0x00, 0x51,
};
constexpr uint8_t kShuttleTankAxisX[4] = {0xC4, 0xB7, 0x8F, 0x99};  // -1468.49 (big-endian float)
constexpr uint8_t kShuttleTankAxisZ[4] = {0x43, 0x93, 0x5A, 0x25};  // 294.70

int ge_patch_shuttle_tank_in(uint8_t* base, uint32_t lo, uint32_t size) {
  int patched = 0;
  ge_for_each_readable(base + lo, base + lo + size, [&](uint8_t* p, uint8_t* const region_end) {
    for (uint8_t* q = p; q + sizeof(kShuttleTankRing) <= region_end; q += 4) {
      if (q[0] != 0xC4 || q[1] != 0xC4 || std::memcmp(q, kShuttleTankRing, sizeof(kShuttleTankRing)) != 0) continue;
      for (int v = 0; v < 9; ++v) {
        std::memcpy(q + 24 * v, kShuttleTankAxisX, 4);
        std::memcpy(q + 24 * v + 8, kShuttleTankAxisZ, 4);
      }
      ++patched;
    }
  });
  return patched;
}

void ge_fix_shuttle_tank(uint8_t* base) {
  static uint32_t last_stage = 0;
  static int found = 0;  // tanks closed since Aztec was entered
  const uint32_t stage = LD32(base, 0x82423E00u);
  if (stage != last_stage) {
    last_stage = stage;
    found = 0;
  }
  if (stage != 0x1Cu || found) return;
  const auto t0 = std::chrono::steady_clock::now();
  const int n = ge_patch_shuttle_tank_in(base, 0xA0000000u, 0x20000000u);
  if (n) {
    found += n;
    REXKRNL_INFO("GESHUTTLETANK closed the bottom of {} shuttle tank(s) (#44, search {:.0f} ms)", n,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
}
// Control (stage 0x17), classic graphics (#49): beside the end lift's doors two
// wall pieces of original\background\control\default.bin (8 vertices at file
// offset 0xA4FF0, 24 bytes each: float3 position, normal, s/t, colour A R G B)
// have a black vertex colour, so their texture is shaded to black: a black
// panel behind the call buttons. The rest of that recess is 0x32 grey and the
// N64 lift room has no black vertices; they get the recess's grey. (The
// remastered background has the same positions with its own colour and other
// bytes, so it never matches.)
constexpr uint8_t kControlLiftWall[8][20] = {
    {0x44, 0xB6, 0x16, 0x2C, 0x00, 0x00, 0x00, 0x00, 0xC5, 0x18, 0xF8, 0x1A, 0x00, 0x00, 0x01, 0xFE, 0x00, 0x00, 0x01, 0x77},
    {0x44, 0xB6, 0x16, 0x2C, 0x35, 0x90, 0xC5, 0x78, 0xC5, 0x1B, 0x6E, 0x06, 0x00, 0x00, 0x01, 0xFE, 0x01, 0x00, 0x01, 0x77},
    {0x44, 0xB6, 0x13, 0xC4, 0x42, 0x90, 0x5B, 0x61, 0xC5, 0x1B, 0x6E, 0x06, 0x00, 0x00, 0x01, 0xFE, 0x01, 0x00, 0xFF, 0x89},
    {0x44, 0xB6, 0x13, 0xC4, 0x42, 0x90, 0x5B, 0x61, 0xC5, 0x18, 0xF8, 0x1A, 0x00, 0x00, 0x01, 0xFE, 0x00, 0x00, 0xFF, 0x89},
    {0x44, 0xB6, 0x16, 0x2C, 0x43, 0x09, 0xCB, 0x98, 0xC5, 0x18, 0xF8, 0x1A, 0x00, 0x00, 0x02, 0x02, 0x01, 0x1F, 0xFF, 0xE1},
    {0x44, 0xB6, 0x16, 0x2C, 0x43, 0x09, 0xCB, 0x98, 0xC5, 0x1B, 0x6E, 0x06, 0x00, 0x00, 0x02, 0x02, 0x01, 0x1F, 0xFF, 0xE1},
    {0x44, 0xB6, 0x13, 0xC4, 0x42, 0xAA, 0x9A, 0x8A, 0xC5, 0x1B, 0x6E, 0x06, 0x00, 0x00, 0x02, 0x02, 0xFF, 0xE1, 0x00, 0x59},
    {0x44, 0xB6, 0x16, 0x2C, 0x42, 0xAA, 0x9A, 0x8A, 0xC5, 0x18, 0xF8, 0x1A, 0x00, 0x00, 0x02, 0x02, 0x01, 0x1F, 0x00, 0x59},
};
constexpr uint8_t kControlLiftBlack[4] = {0xFF, 0x00, 0x00, 0x00};
constexpr uint8_t kControlLiftGrey[4] = {0xFF, 0x32, 0x32, 0x32};

bool ge_is_control_lift_wall(const uint8_t* q) {
  for (int v = 0; v < 8; ++v) {
    if (std::memcmp(q + 24 * v, kControlLiftWall[v], 20) != 0 ||
        std::memcmp(q + 24 * v + 20, kControlLiftBlack, 4) != 0) return false;
  }
  return true;
}

// The call-button panel beside that lift is one textured quad on the wall.
// Classic (file 0xBD22C) puts it on the hazard stripe like the N64 (y 69.55 to
// 87.93); the remastered background (new\background\control\default.bin,
// 0xBDCF8) has the same quad 16.18 units higher (85.73 to 104.10), so it
// jumped when graphics were toggled. The remastered quad gets the classic
// heights; it draws cleanly over the stripe there.
constexpr uint8_t kControlLiftPanelNew[4][24] = {
    {0x44, 0xB6, 0x13, 0xC4, 0x42, 0xD0, 0x33, 0x9A, 0xC5, 0x1A, 0x9C, 0x0C, 0x00, 0x00, 0x02, 0x01, 0x00, 0x01, 0x00, 0x01, 0xFF, 0x32, 0x32, 0x32},
    {0x44, 0xB6, 0x13, 0xC4, 0x42, 0xAB, 0x74, 0xC6, 0xC5, 0x1A, 0x9C, 0x0C, 0x00, 0x00, 0x02, 0x01, 0x00, 0x01, 0x01, 0x73, 0xFF, 0x32, 0x32, 0x32},
    {0x44, 0xB6, 0x13, 0xC4, 0x42, 0xAB, 0x74, 0xC6, 0xC5, 0x19, 0xCA, 0x13, 0x00, 0x00, 0x02, 0x01, 0x00, 0xFE, 0x01, 0x73, 0xFF, 0x32, 0x32, 0x32},
    {0x44, 0xB6, 0x13, 0xC4, 0x42, 0xD0, 0x33, 0x9A, 0xC5, 0x19, 0xCA, 0x13, 0x00, 0x00, 0x02, 0x01, 0x00, 0xFE, 0x00, 0x01, 0xFF, 0x32, 0x32, 0x32},
};
constexpr uint8_t kControlLiftPanelTop[4] = {0x42, 0xAF, 0xDA, 0x60};     // 87.93 (big-endian float)
constexpr uint8_t kControlLiftPanelBottom[4] = {0x42, 0x8B, 0x1B, 0x8C};  // 69.55

// Issue #48: the remastered floor of Trevelyan's storage room (512x512 BC1
// normal map, tiled, 16-bit swapped) stores its flat areas as one block
// repeated 14641 times: endpoints (132,126,255) / (123,130,255) with indices
// that alternate the 1/3 and 2/3 mixes, (129,127) and (126,128), in a fixed
// 4x4 clover. The floor's shiny highlight turns that tiny tilt into a visible
// dotted pattern when looking almost straight down. All sixteen texels get the
// 1/3 mix, the one most of them already had (the tile edges are other blocks).
constexpr uint8_t kControlFloorDither[8] = {0x83, 0xFF, 0x7C, 0x1F, 0xEE, 0xAA, 0xAE, 0xBA};
constexpr uint8_t kControlFloorFlat[8] = {0x83, 0xFF, 0x7C, 0x1F, 0xAA, 0xAA, 0xAA, 0xAA};

// The dithered blocks at [from, to), and those flattened already.
int ge_control_floor_blocks(const uint8_t* from, const uint8_t* to) {
  int n = 0;
  for (; from + 8 <= to; from += 8)
    n += std::memcmp(from, kControlFloorDither, 8) == 0 || std::memcmp(from, kControlFloorFlat, 8) == 0;
  return n;
}
constexpr int kControlFloorPage = 16;  // a 4 KB page with this many is the floor's

struct GeControlPatch {
  int walls = 0, panels = 0, floor_blocks = 0;
  uint32_t floor_lo = 0xFFFFFFFFu, floor_hi = 0;  // guest addresses of the floor blocks rewritten
};

// The lift's classic walls recoloured, its remastered panel moved, the storage floor's dither smoothed.
void ge_patch_control_in(uint8_t* base, uint32_t lo, uint32_t size, GeControlPatch& r) {
  const uint8_t* checked_page = nullptr;
  bool floor_page = false;
  ge_for_each_readable(base + lo, base + lo + size, [&](uint8_t* p, uint8_t* const region_end) {
    for (uint8_t* q = p; q + 8 * 24 <= region_end; q += 4) {
      if (q[0] == 0x83) {
        // A floor block (8-byte aligned) in a 4 KB page that holds at least 16 of them (or ones
        // done already): the texture itself, blocks beside the tile edges included.
        if (q[1] != 0xFF || ((q - base) & 7) != 0 || std::memcmp(q, kControlFloorDither, 8) != 0) continue;
        uint8_t* const page = base + ((q - base) & ~ptrdiff_t(0xFFF));
        if (page != checked_page) {
          checked_page = page;
          floor_page = ge_control_floor_blocks(std::max(page, p), std::min(page + 0x1000, region_end)) >= kControlFloorPage;
        }
        if (floor_page) {
          std::memcpy(q + 4, kControlFloorFlat + 4, 4);
          const uint32_t a = static_cast<uint32_t>(q - base);
          r.floor_lo = std::min(r.floor_lo, a);
          r.floor_hi = std::max(r.floor_hi, a + 8);
          ++r.floor_blocks;
        }
        continue;
      }
      if (q[0] != 0x44 || q[1] != 0xB6) continue;
      if (q[2] == 0x16 && q[3] == 0x2C && ge_is_control_lift_wall(q)) {
        for (int v = 0; v < 8; ++v) std::memcpy(q + 24 * v + 20, kControlLiftGrey, 4);
        ++r.walls;
      } else if (q[2] == 0x13 && q[3] == 0xC4 && std::memcmp(q, kControlLiftPanelNew, sizeof(kControlLiftPanelNew)) == 0) {
        for (int v = 0; v < 4; ++v) {
          std::memcpy(q + 24 * v + 4, (v == 0 || v == 3) ? kControlLiftPanelTop : kControlLiftPanelBottom, 4);
        }
        ++r.panels;
      }
    }
  });
}

void ge_fix_control_lift(uint8_t* base) {
  static uint32_t last_stage = 0;
  static int calls = 0;
  const uint32_t stage = LD32(base, 0x82423E00u);
  if (stage != last_stage) {
    last_stage = stage;
    calls = 0;
  }
  if (stage != 0x17u) return;
  // Every 2 s while the level loads, then every 10 s: a restart of the same
  // mission reloads the background without changing the stage.
  if (calls++ >= 5 && calls % 5 != 0) return;
  const auto t0 = std::chrono::steady_clock::now();
  GeControlPatch r;
  ge_patch_control_in(base, 0xA0000000u, 0x20000000u, r);
  // The native renderer keeps level textures for the whole stage: have it upload the floor again.
  if (r.floor_blocks) ge::NativeRefreshTextures(r.floor_lo & 0x1FFFFFFFu, ((r.floor_hi - 1) & 0x1FFFFFFFu) + 1);
  if (r.walls || r.panels || r.floor_blocks) {
    REXKRNL_INFO("GECONTROLLIFT recoloured {} classic lift wall(s), lowered {} remastered lift panel(s) (#49), "
                 "smoothed {} storage floor normal-map block(s) (#48, search {:.0f} ms)",
                 r.walls, r.panels, r.floor_blocks,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
}
// Cradle (stage 0x29): three things in Rare's level data, put right in the
// player's copy in memory. A block of vertices is only touched when all of it is
// what the game's own file holds (length and hash).
//  - Vertices that lost their colour and are drawn white. On the N64 the painted
//    shadows of the rails, ladders and pylons are black and some beams and floor
//    shadows grey. The classic graphics have white shadows; the remastered ones
//    black (04) except on the three far pylons.
//  - Remastered, the machine in each of the two houses: the underside of its
//    round foot lies exactly in the floor, so a grey fan came through and was
//    seen from below. Nobody can see that disc otherwise. It becomes
//  - the missing cover under the hollow outer walls of the same house: from below
//    you could look up between the wall's two sides at the light door frame, a
//    bright gap in the corner of the floor. The strip is as dark as the wall's inside.
struct GeCradleColour { uint16_t first, count; uint8_t grey; };
constexpr GeCradleColour kCradleClassicA[] = {{1513, 16, 0}, {1553, 5, 0},  {1562, 19, 0}, {1584, 1, 0},
                                              {1592, 4, 0},  {1602, 20, 0}, {1630, 16, 0}, {1654, 16, 0}};
constexpr GeCradleColour kCradleClassicB[] = {{88, 4, 85},  {92, 8, 167}, {1395, 12, 119}, {1794, 7, 85},
                                              {1802, 2, 85}, {1929, 6, 85}, {2154, 4, 85}};
constexpr GeCradleColour kCradleClassicC[] = {{11, 7, 136}, {19, 1, 136}, {21, 1, 136}, {23, 1, 136},
                                              {25, 1, 136}, {27, 1, 136}, {29, 1, 136}, {31, 4, 136}};
constexpr GeCradleColour kCradleRemastered[] = {{1514, 16, 4}, {1627, 16, 4}, {1651, 16, 4}};
struct GeCradleBlock {
  uint32_t first_word, size;
  uint64_t hash;  // FNV-1a
  const GeCradleColour* colours;
  size_t colour_runs;
};
constexpr GeCradleBlock kCradleBlocks[] = {
    {0x44F3C000u, 42960, 0x4EE490E5D5D09B1Aull, kCradleClassicA, std::size(kCradleClassicA)},
    {0x44C1C000u, 162552, 0xD3517EAF0F7E7436ull, kCradleClassicB, std::size(kCradleClassicB)},
    {0x45AABE63u, 1008, 0x15C56CC481D57DE9ull, kCradleClassicC, std::size(kCradleClassicC)},
    {0x44F3C000u, 42984, 0x53D214FC16C5FC97ull, kCradleRemastered, std::size(kCradleRemastered)},
};
// The two machines' feet: 13 vertices of 24 bytes each, the third one the middle of the disc.
constexpr uint32_t kCradleFootSize = 13 * 24;
constexpr uint32_t kCradleFootWord[2] = {0x440944C6u, 0xC40944C6u};
constexpr uint64_t kCradleFootHash[2] = {0x95E3C607930BA6D4ull, 0x80ED018A21545DD4ull};

uint64_t ge_fnv1a(const uint8_t* p, size_t n) {
  uint64_t h = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

// The rim in drawing order: each triangle is rim[i], rim[i + 1], middle.
constexpr uint8_t kCradleFootRing[12] = {4, 3, 0, 1, 12, 11, 10, 9, 8, 7, 6, 5};

// An L of two strips under the walls, a fan round the house's outer
// corner (the first house is the second one turned half round).
void ge_cradle_foot_to_cover(uint8_t* q, float side) {
  constexpr float kOuterX = -1116.6667f, kInnerX = -1108.3333f, kOuterZ = -241.6667f, kInnerZ = -233.3333f;
  constexpr float kDoorZ = -25.0f, kFarX = -466.6667f;
  constexpr float kRing[5][2] = {{kFarX, kOuterZ}, {kFarX, kInnerZ}, {kInnerX, kInnerZ}, {kInnerX, kDoorZ}, {kOuterX, kDoorZ}};
  auto put = [&](int v, float x, float z) {
    uint8_t* const p = q + 24 * v;
    const float xz[2] = {x * side, z * side};
    for (int c = 0; c < 2; ++c) {
      uint32_t w;
      std::memcpy(&w, &xz[c], 4);
      w = __builtin_bswap32(w);
      std::memcpy(p + 8 * c, &w, 4);
    }
    std::memcpy(p + 16, q + 24 * 2 + 16, 4);  // one point of the texture
    p[21] = p[22] = p[23] = 0x1F;             // the colour of the wall's inside
  };
  for (int i = 0; i < 12; ++i) {
    if (i < 5) put(kCradleFootRing[i], kRing[i][0], kRing[i][1]);
    else put(kCradleFootRing[i], kOuterX, kOuterZ);
  }
  put(2, kOuterX, kOuterZ);
}

struct GeCradlePatch { int blocks = 0, covers = 0; };

void ge_patch_cradle_in(uint8_t* base, uint32_t lo, uint32_t size, GeCradlePatch& r) {
  ge_for_each_readable(base + lo, base + lo + size, [&](uint8_t* p, uint8_t* const region_end) {
    for (uint8_t* q = p; q + kCradleFootSize <= region_end; q += 4) {
      if ((q[0] & 0x7F) < 0x44 || (q[0] & 0x7F) > 0x45) continue;
      uint32_t w;
      std::memcpy(&w, q, 4);
      w = __builtin_bswap32(w);
      for (const GeCradleBlock& b : kCradleBlocks) {
        if (w != b.first_word || static_cast<size_t>(region_end - q) < b.size || ge_fnv1a(q, b.size) != b.hash) continue;
        for (size_t i = 0; i < b.colour_runs; ++i) {
          const GeCradleColour& c = b.colours[i];
          for (uint32_t v = c.first; v < uint32_t(c.first) + c.count; ++v) std::memset(q + 24 * v + 21, c.grey, 3);
        }
        ++r.blocks;
      }
      for (int i = 0; i < 2; ++i) {
        if (w != kCradleFootWord[i] || ge_fnv1a(q, kCradleFootSize) != kCradleFootHash[i]) continue;
        ge_cradle_foot_to_cover(q, i ? 1.0f : -1.0f);
        ++r.covers;
      }
    }
  });
}

void ge_fix_cradle(uint8_t* base) {
  static uint32_t last_stage = 0;
  static int calls = 0;
  const uint32_t stage = LD32(base, 0x82423E00u);
  if (stage != last_stage) {
    last_stage = stage;
    calls = 0;
  }
  if (stage != 0x29u) return;
  if (calls++ >= 5 && calls % 5 != 0) return;  // as ge_fix_control_lift
  const auto t0 = std::chrono::steady_clock::now();
  GeCradlePatch r;
  ge_patch_cradle_in(base, 0xA0000000u, 0x20000000u, r);
  if (r.blocks || r.covers) {
    REXKRNL_INFO("GECRADLE recoloured {} block(s) of vertices drawn white, turned {} machine foot disc(s) into the "
                 "cover under the wall (search {:.0f} ms)",
                 r.blocks, r.covers,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
}
}  // namespace

// Started from the per-frame input hook, alongside the mouse thread. Also runs
// the Train gangway fix (#42), the Bunker 1 helipad ring fix (#41), the
// Aztec shuttle tank fix (#44), the Control lift and floor fixes (#49, #48) and
// the Cradle fixes.
void ge_start_dam_spike_fix_once(uint8_t* base) {
  static std::atomic<bool> started{false};
  bool expected = false;
  if (!started.compare_exchange_strong(expected, true)) return;
  std::thread([base] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::seconds(2));
      ge_fix_dam_spike(base);
      ge_fix_train_gangway(base);
      ge_fix_bunker_ring(base);
      ge_fix_shuttle_tank(base);
      ge_fix_control_lift(base);
      ge_fix_cradle(base);
    }
  }).detach();
}

void ge_watchdog_thread() {
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  uint32_t last_wpi = 0xFFFFFFFFu, last_rpi = 0, last_present = 0, last_submit = 0;
  uint32_t present_at_stall_start = 0, dbg_at_stall_start = 0, submit_at_stall_start = 0;
  uint32_t stall = 0;
  bool logged = false;
  bool recover_fired = false;
  uint32_t display_check = 0;
  for (;;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    if ((display_check++ % 8) == 0) ge_match_display_refresh();  // every 2 s
    ge_log_gpu_clock_changes();
    ge_log_npc_paths(base);
    auto* cp = ge_cp();
    if (!cp) continue;
    uint32_t wpi = static_cast<CPProbe*>(cp)->wpi();
    uint32_t rpi = static_cast<CPProbe*>(cp)->rpi();
    uint32_t present = g_present_cpcnt.load(std::memory_order_relaxed);
    uint32_t dbg = g_dbgnow_calls.load(std::memory_order_relaxed);
    uint32_t dev = g_ge_device.load(std::memory_order_relaxed);
    uint32_t idblk = g_ge_idblk.load(std::memory_order_relaxed);
    uint32_t submit = dev ? LD32(base, dev + 16544) : 0;

    bool present_alive = (present != last_present);
    bool ring_moved = (wpi != last_wpi) || (rpi != last_rpi);
    if (present_alive && !ring_moved) {
      if (stall == 0) {
        present_at_stall_start = present;
        dbg_at_stall_start = dbg;
        submit_at_stall_start = submit;
        recover_fired = false;
      }
      ++stall;
      // AUTO-RECOVERY for the CPU<->GPU semaphore deadlock. The CP parks in a
      // WAIT_REG_MEM polling idblk for ==0 (the semaphore the render writes 0 to
      // release the CP). The render is parked waiting on GPU completion ->
      // deadlock. Write 0 to release the CP: it drains the buffer, delivers the
      // completion, the render resumes. Memory-only, no interrupt (safe).
      if (stall >= 2 && dev && idblk && idblk < 0xFFFFFFFEu) {
        ST32(base, idblk, 0u);  // release the CP's WAIT_REG_MEM semaphore
        if (!recover_fired) {
          recover_fired = true;
          REXKRNL_INFO("GEWATCHDOG RECOVERY: released CP semaphore (idblk={:#x} := 0)", idblk);
        }
      }
      if (stall >= 6 && !logged) {  // ~1.5s of present-but-no-ring
        logged = true;
        uint32_t presented = dev ? LD32(base, dev + 16552) : 0;
        uint32_t target = dev ? LD32(base, dev + 10908) : 0;
        uint32_t completed = idblk ? LD32(base, idblk + 0) : 0;
        uint32_t skip = dev ? (base[dev + 10941] & 2) : 0;
        REXKRNL_INFO(
            "GEWATCHDOG STALL: ring rpi={:#x} wpi={:#x} [{}] | present#={} (+{}/stall) | "
            "dbgnow_polls={} (+{}/stall) | submit={} completed={} target={} presented={} skipbit={} "
            "| dev={:#x} idblk={:#x}",
            rpi, wpi, (rpi == wpi ? "DRAINED" : "PENDING"), present, present - present_at_stall_start,
            dbg, dbg - dbg_at_stall_start, submit, completed, target, presented, skip, dev, idblk);
        REXKRNL_INFO(
            "GEWATCHDOG -> completion={} | presenting={} | producer={} | polling={}",
            (submit > completed ? "GPU BEHIND (completion not delivered)" : "caught up"),
            (submit > presented ? "frames NOT presenting" : "caught up"),
            (submit != submit_at_stall_start ? "ALIVE (submitting)" : "STALLED (not submitting)"),
            (dbg != dbg_at_stall_start ? "guest spinning in sub_82198C28" : "guest NOT polling"));
        // Render gate: frame loop runs render+present only when dword_8242043C&2
        // (sub_8209E1C0). Set by sub_8209E1D0(mode): mode 3 at init (enabled),
        // mode 1 = bit clear = render skipped every frame = freeze.
        uint32_t rg = LD32(base, 0x8242043Cu);
        REXKRNL_INFO("GEWATCHDOG -> render-gate dword_8242043C={} -> render+present {}", rg,
                     (rg & 2u) ? "ENABLED" : "DISABLED (frame loop skips render = FREEZE)");
        // Device flags gating the present/submit (a1 = dev). +21516 != 0 => the
        // present SKIPS VdSwap (no screen update) and sub_821A4D50 takes its alt
        // path; +22280&4 gates the GPU-completion wait; +10941/+10943 = skip bits.
        if (dev) {
          uint32_t f21516 = LD32(base, dev + 21516u);
          uint32_t f22280 = LD32(base, dev + 22280u);
          uint32_t f22276 = LD32(base, dev + 22276u);
          uint32_t f21604 = LD32(base, dev + 21604u);
          uint32_t f21600 = LD32(base, dev + 21600u);
          uint32_t b10941 = base[dev + 10941u];
          uint32_t b10943 = base[dev + 10943u];
          REXKRNL_INFO(
              "GEWATCHDOG -> devflags +21516(VdSwap-skip if !=0)={:#x} | +22280&4(gpu-wait)={} | "
              "+22276={:#x} | +21604={} +21600={} (ring) | +10941={:#x} +10943={:#x}",
              f21516, (f22280 & 4u), f22276, f21604, f21600, b10941, b10943);
          uint32_t vbl = LD32(base, dev + 16532u);   // ctx[4133] vblank count
          uint32_t fr = LD32(base, dev + 16684u);    // ctx[4171] fence read idx
          uint32_t fw = LD32(base, dev + 16688u);    // ctx[4172] fence write idx
          REXKRNL_INFO("GEWATCHDOG -> vblank ctx[4133]={} | GPU fences read={} write={} [{}]", vbl,
                       fr, fw, (fr != fw ? "PENDING -- fences NOT retiring" : "drained"));
        }
        // Frame counter dword_8308851C is updated each frame AFTER the frame-
        // limiter (0x82189e64). Sample it twice: if FROZEN, the main thread never
        // exits the frame-limiter (clock/timebase not advancing for it); if it
        // ADVANCES, the main thread cycles and the render is skipped after.
        uint32_t fc1 = LD32(base, 0x8308851Cu);
        uint32_t tb1 = (uint32_t)REX_QUERY_TIMEBASE();
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        uint32_t fc2 = LD32(base, 0x8308851Cu);
        uint32_t tb2 = (uint32_t)REX_QUERY_TIMEBASE();
        REXKRNL_INFO(
            "GEWATCHDOG -> frameCounter 0x8308851C {}->{} [{}] | guestTimebase {}->{} [{}]", fc1, fc2,
            (fc1 != fc2 ? "ADVANCING (main thread cycles; render skipped after limiter)"
                        : "FROZEN (main thread STUCK in frame-limiter)"),
            tb1, tb2, (tb1 != tb2 ? "advancing" : "FROZEN"));
        // Dump every guest thread's jump state -- find WHERE the render workers
        // (guest entry 0x821A4A68) are wedged inside sub_821A4750. lr = return
        // addr, ctr = next indirect target, lastIndTgt = last REX_CALL_INDIRECT
        // target, msr bit 0x8000 = interrupts enabled.
        auto* ks2 = rex::system::kernel_state();
        if (ks2) {
          auto threads = ks2->object_table()->GetObjectsByType<rex::system::XThread>();
          for (auto& th : threads) {
            if (!th) continue;
            auto* ts = th->thread_state();
            if (!ts) continue;
            auto* c = ts->context();
            if (!c) continue;
            uint32_t sa = th->creation_params()->start_address;
            bool rw = (sa == 0x821A4A68u);
            REXKRNL_INFO(
                "GEWATCHDOG THREAD start={:#x}{} lr={:#x} ctr={:#x} lastIndTgt={:#x} msr={:#x} | "
                "r3={:#x} r11={:#x} r28={:#x} r29={:#x} r30={:#x} r31={:#x}",
                sa, rw ? " [RENDER-WORKER]" : "", (uint32_t)c->lr, c->ctr.u32,
                c->last_indirect_target, c->msr, c->r3.u32, c->r11.u32, c->r28.u32, c->r29.u32,
                c->r30.u32, c->r31.u32);
            // Guest stack walk: scan [r1, r1+0x2400) for guest code addresses
            // (0x82xxxxxx return addresses) -> the call chain, directly readable.
            {
              uint32_t sp = c->r1.u32;
              if (sp >= 0x10000u && sp < 0xC0000000u) {
                uint8_t* hsp = base + sp;
                MEMORY_BASIC_INFORMATION mbi;
                if (VirtualQuery(hsp, &mbi, sizeof(mbi)) == sizeof(mbi) &&
                    mbi.State == MEM_COMMIT &&
                    (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                    PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)) != 0) {
                  uint8_t* rend = static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
                  uint8_t* send = hsp + 0x2400u;
                  if (send > rend) send = rend;  // never read past the committed page
                  char sbuf[500];
                  int soff = 0;
                  sbuf[0] = 0;
                  for (uint8_t* pp = hsp; pp + 4 <= send && soff < 460; pp += 4) {
                    uint32_t val;
                    std::memcpy(&val, pp, 4);
                    val = __builtin_bswap32(val);
                    if (val >= 0x82000000u && val < 0x84000000u) {
                      int n = std::snprintf(sbuf + soff, sizeof(sbuf) - soff, "%x ", val);
                      if (n > 0) soff += n;
                    }
                  }
                  REXKRNL_INFO("GEWATCHDOG   STACK start={:#x} sp={:#x}: {}", sa, sp, sbuf);
                }
              }
            }
            if (rw) {
              // a1 (worker struct) = r28; event = a1[2] = a1+0x20 (= r29);
              // queue = a1[3]: Flink/submit = a1+0x38, Blink/processed = a1+0x3C.
              // wait is INFINITE when a1->SignalState(a1+4) != *(v3+368), v3 = *a1.
              uint32_t bw = c->r28.u32;
              auto sLD = [&](uint32_t ga) -> uint32_t {
                return (ga >= 0x1000u && ga < 0x50000000u) ? LD32(base, ga) : 0xDEADBEEFu;
              };
              uint32_t v3 = sLD(bw);
              uint32_t sig = sLD(bw + 4);
              uint32_t v3f = sLD(v3 + 368);
              uint32_t subq = sLD(bw + 0x38);
              uint32_t procq = sLD(bw + 0x3C);
              REXKRNL_INFO(
                  "GEWATCHDOG   WORKER a1={:#x} queue Flink/submit={} Blink/proc={} [{}] | "
                  "SignalState={} v3={:#x} *(v3+368)={} -> wait={}",
                  bw, subq, procq,
                  (subq == procq ? "EMPTY (producer stopped feeding)" : "PENDING (LOST WAKEUP!)"),
                  sig, v3, v3f, (sig != v3f ? "INFINITE" : "30ms-timeout"));
            }
          }
          // Rapid-sample the main game thread (start 0x8235e4a8): it spends most
          // time in the frame-limiter, so one snapshot misses the render path.
          // Sample lr many times (yielding so it keeps running) -> the set of
          // unique guest PCs = its per-frame code path, revealing which render
          // subsystem call it reaches/skips.
          for (auto& th : threads) {
            if (!th) continue;
            if (th->creation_params()->start_address != 0x8235E4A8u) continue;
            auto* ts = th->thread_state();
            if (!ts) continue;
            auto* mc = ts->context();
            if (!mc) continue;
            uint32_t seen[96];
            int ns = 0;
            for (int it = 0; it < 8000 && ns < 94; it++) {
              uint32_t pc = static_cast<uint32_t>(mc->lr);
              if (pc >= 0x82000000u && pc < 0x84000000u) {
                bool dup = false;
                for (int j = 0; j < ns; j++)
                  if (seen[j] == pc) { dup = true; break; }
                if (!dup) seen[ns++] = pc;
              }
              std::this_thread::yield();
            }
            char mb[760];
            int mo = 0;
            mb[0] = 0;
            for (int j = 0; j < ns && mo < 720; j++) {
              int n = std::snprintf(mb + mo, sizeof(mb) - mo, "%x ", seen[j]);
              if (n > 0) mo += n;
            }
            REXKRNL_INFO("GEWATCHDOG MAINPATH (unique lr x{}): {}", ns, mb);
            // Snapshot the main thread's full stack repeatedly with SLEEPS (no
            // spinning -> doesn't starve it, it keeps cycling). Log only snapshots
            // where it is OUTSIDE the frame-limiter -> in the per-frame render
            // path -> the render call chain + the skipped 3D-submit branch.
            {
              int logged = 0;
              for (int snap = 0; snap < 160 && logged < 12; snap++) {
                uint32_t pc = static_cast<uint32_t>(mc->lr);
                bool in_lim = (pc >= 0x823B3040u && pc <= 0x823B3540u) ||
                              (pc >= 0x82189DC0u && pc <= 0x82189E14u);
                if (!in_lim && pc >= 0x82000000u && pc < 0x84000000u) {
                  uint32_t sp = mc->r1.u32;
                  char fb[620];
                  int fo = std::snprintf(fb, sizeof(fb), "lr=%x | ", pc);
                  if (sp >= 0x10000u && sp < 0xC0000000u) {
                    uint8_t* hsp = base + sp;
                    MEMORY_BASIC_INFORMATION mbi;
                    if (VirtualQuery(hsp, &mbi, sizeof(mbi)) == sizeof(mbi) &&
                        mbi.State == MEM_COMMIT) {
                      uint8_t* rend = static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
                      uint8_t* send = hsp + 0x2800u;
                      if (send > rend) send = rend;
                      for (uint8_t* pp = hsp; pp + 4 <= send && fo < 580; pp += 4) {
                        uint32_t v;
                        std::memcpy(&v, pp, 4);
                        v = __builtin_bswap32(v);
                        if (v >= 0x82000000u && v < 0x84000000u) {
                          int n = std::snprintf(fb + fo, sizeof(fb) - fo, "%x ", v);
                          if (n > 0) fo += n;
                        }
                      }
                    }
                  }
                  REXKRNL_INFO("GEWATCHDOG FRAMEWORK[{}] {}", logged, fb);
                  logged++;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
              }
            }
            break;
          }
        }
      }
    } else {
      stall = 0;
      logged = false;
      recover_fired = false;
    }
    last_wpi = wpi; last_rpi = rpi; last_present = present; last_submit = submit;
  }
}

// vblank_timing_log: late-frame sampler. When the game has not shown a frame
// for 28 ms (a missed 60 Hz tick), sample the main game thread (start
// 0x8235E4A8) without stopping it: its last guest return address (lr) and the
// guest return addresses on its stack, i.e. the call chain it is stuck in.
// Up to three samples per late frame (at about +28, +53, +78 ms).
void ge_stall_sampler_thread() {
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  PPCContext* main_ctx = nullptr;
  uint32_t sampled_for = 0;
  int samples = 0;
  uint32_t flag_poll = 0;
  bool on = false;
  LARGE_INTEGER freq;
  QueryPerformanceFrequency(&freq);
  for (;;) {
    Sleep(1);
    if ((flag_poll++ % 500) == 0) on = rex::cvar::GetFlagByName("vblank_timing_log") == "true";
    if (!on) {
      // Diagnostics off: check again in half a second instead of waking up a
      // thousand times a second for nothing.
      Sleep(500);
      flag_poll = 0;
      continue;
    }
    if (!main_ctx) {
      auto* ks = rex::system::kernel_state();
      if (!ks) continue;
      for (auto& th : ks->object_table()->GetObjectsByType<rex::system::XThread>()) {
        if (th && th->creation_params()->start_address == 0x8235E4A8u && th->thread_state()) {
          main_ctx = th->thread_state()->context();
          break;
        }
      }
      if (!main_ctx) continue;
    }
    // Where the main thread spends its time: every 10 s, the most common
    // guest return addresses (lr) sampled once a millisecond.
    {
      static std::vector<std::pair<uint32_t, uint32_t>> hist;
      static LARGE_INTEGER hist_start{};
      LARGE_INTEGER t;
      QueryPerformanceCounter(&t);
      if (!hist_start.QuadPart) hist_start = t;
      const uint32_t lr_now = static_cast<uint32_t>(main_ctx->lr);
      bool found = false;
      for (auto& e : hist)
        if (e.first == lr_now) { ++e.second; found = true; break; }
      if (!found && hist.size() < 256) hist.push_back({lr_now, 1});
      if (t.QuadPart - hist_start.QuadPart >= 10 * freq.QuadPart) {
        std::sort(hist.begin(), hist.end(),
                  [](const auto& x, const auto& y) { return x.second > y.second; });
        uint32_t total = 0;
        for (auto& e : hist) total += e.second;
        char hb[400];
        int ho = 0;
        hb[0] = 0;
        for (size_t i = 0; i < hist.size() && i < 8 && ho < 360; ++i) {
          int k = std::snprintf(hb + ho, sizeof(hb) - ho, "%x:%u%% ", hist[i].first,
                                total ? hist[i].second * 100 / total : 0);
          if (k > 0) ho += k;
        }
        REXKRNL_INFO("ge main thread lr: {}", hb);
        hist.clear();
        hist_start = t;
      }
    }
    const uint32_t n = g_guest_presents.load(std::memory_order_acquire);
    if (n < 2) continue;
    if (n != sampled_for) {
      sampled_for = n;
      samples = 0;
    }
    if (samples >= 3) continue;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const int64_t last = g_present_qpc[(n - 1) % kPresentRing].load(std::memory_order_relaxed);
    const double age_ms = double(now.QuadPart - last) * 1000.0 / double(freq.QuadPart);
    if (age_ms < 28.0 + 25.0 * samples || age_ms > 2000.0) continue;
    ++samples;
    const uint32_t lr = static_cast<uint32_t>(main_ctx->lr);
    const uint32_t sp = main_ctx->r1.u32;
    char buf[400];
    int off = 0;
    buf[0] = 0;
    if (sp >= 0x10000u && sp < 0xC0000000u) {
      MEMORY_BASIC_INFORMATION mbi;
      uint8_t* hsp = base + sp;
      if (VirtualQuery(hsp, &mbi, sizeof(mbi)) == sizeof(mbi) && mbi.State == MEM_COMMIT) {
        uint8_t* end = std::min(hsp + 0x1800u,
                                static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize);
        int found = 0;
        for (uint8_t* pp = hsp; pp + 4 <= end && found < 14 && off < 360; pp += 4) {
          uint32_t v;
          std::memcpy(&v, pp, 4);
          v = __builtin_bswap32(v);
          if (v >= 0x82000000u && v < 0x84000000u) {
            int k = std::snprintf(buf + off, sizeof(buf) - off, "%x ", v);
            if (k > 0) off += k;
            ++found;
          }
        }
      }
    }
    REXKRNL_INFO("ge stall sample: no frame for {:.0f} ms; game thread lr={:#x} stack: {}", age_ms,
                 lr, buf);
  }
}

inline void ge_start_watchdog_once() {
  static std::atomic<bool> started{false};
  bool expected = false;
  if (started.compare_exchange_strong(expected, true)) {
    std::thread(ge_watchdog_thread).detach();
    std::thread(ge_stall_sampler_thread).detach();
  }
}
}  // namespace

// NOTE: no frame-limiter / intro-wait hook. The post-intro freeze is a
// SYMPTOM of the rexglue GPU command-processor not consuming the ring (GPU
// hung -> game stops presenting -> guest time stops -> wait never clears).
// Any hook writing that shared time counter corrupts per-frame timing and
// slows the intros without fixing the GPU hang -> net-harmful, removed.
// Intros run at full speed; post-intro hits the rexglue GPU ceiling.

// sub_82198C28 frame-wait reads now = *(r9+0x58) (r9 = *(r13+0x100)), waits
// while (now - last) < 0x1388. That field is a hardware/kernel time the game
// only READS (no guest writer); rexglue never ticks it -> frozen at 0 ->
// infinite spin. Feed it the real guest tick clock (REX_QUERY_TIMEBASE, the
// same ~49.875MHz source mftb uses): write the live value to both the loaded
// register (so this iteration's compare sees it) and the memory field (so
// other readers/sub_8235EAA8 see a consistent advancing clock). (now-last)
// then measures real elapsed ticks exactly like console -> correct pacing.
void ge_dbg_now(PPCRegister& r9, PPCRegister& r30) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  uint32_t t = (uint32_t)REX_QUERY_TIMEBASE();
  if (r9.u32) ST32(base, r9.u32 + 0x58, t);
  r30.u32 = t;

  uint32_t dev = ctx->r29.u32;
  uint32_t idblk = ctx->r11.u32;
  uint32_t ws = ctx->r31.u32;

  // Feed the freeze watchdog (stash device pointers, count polls, start thread).
  g_ge_device.store(dev, std::memory_order_relaxed);
  g_ge_idblk.store(idblk, std::memory_order_relaxed);
  g_dbgnow_calls.fetch_add(1, std::memory_order_relaxed);
  ge_start_watchdog_once();
  auto* cpp = ge_cp();
  uint32_t cpc = cpp ? cpp->counter() : 0;
  uint32_t rpi = cpp ? static_cast<CPProbe*>(cpp)->rpi() : 0;
  uint32_t wpi = cpp ? static_cast<CPProbe*>(cpp)->wpi() : 0;

  if (ws) ST32(base, ws + 12, t);

  // Clear the GPU-completion fence once the just-submitted frame is drawn.
  // Two race-free conditions:
  //  (a) CP swap counter advanced past the value sampled at the matching
  //      present -> the frame's swap executed; OR
  //  (b) the CP read pointer caught up to the write pointer -> the CP consumed
  //      every packet the game submitted (this frame's draws+resolve+swap), so
  //      it is drawn. (b) eliminates the cpc-sampling race (CP finishing before
  //      ge_diag_vdswap samples g_present_cpcnt) that intermittently left the
  //      wait spinning forever -> the random menu freeze. The CP advances rptr
  //      on its own worker thread and always catches up once the game stops
  //      feeding the ring, so (b) cannot deadlock.
  bool drawn = (cpc != g_present_cpcnt.load(std::memory_order_relaxed)) ||
               (wpi != 0u && rpi == wpi);

  //  (c) WATCHDOG. If the game has been stuck in this wait for a long stretch
  //      (~80 ms, far above any real frame), the GPU fence it waits for is not
  //      coming (the CP is stuck on this frame, or idle with the fence never
  //      written). Do what the game's own GPU-hang handler (sub_821A2D50) does
  //      to the fence, without its "GPU dead" mode: mark every fence issued so
  //      far as reached, *(dev+10896)[0] := target - 2 (dev+10908 = the next
  //      fence; sub_8219CEA0 keeps target = last fence + 2). The caller
  //      (sub_8219D060 and friends) then sees its fence passed and moves on;
  //      the GPU keeps processing the ring and later fences work normally.
  //      This turns a permanent freeze into a recoverable hitch.
  //      Do NOT set the skip bit *(dev+10941)&2 for this: that bit is the
  //      game's "GPU is hung" mode (sub_821A2D50 sets it, sub_821A4D50 then
  //      stops sending anything to the GPU, sub_8219CEA0 fakes fences on the
  //      CPU) and nothing ever clears it, so the picture froze for good while
  //      the sound played on (the 0.9.5e black-screen report; old builds too).
  //      The stretch is measured from the last sign of progress: the GPU fence
  //      or the game's present count changing, or this thread not polling
  //      for over ~2 ms (a new wait). It counts whether or not (a)/(b) say
  //      "drawn", because with the ring drained (b) holds while the fence
  //      still never arrives.
  const uint32_t fence_ptr = dev ? LD32(base, dev + 10896) : 0;
  const bool fence_ok = fence_ptr >= 0x1000u && fence_ptr < 0xFFFFFFF0u;
  const uint32_t fence = fence_ok ? LD32(base, fence_ptr) : 0;
  const uint32_t presents = g_guest_presents.load(std::memory_order_relaxed);
  static thread_local uint32_t s_ep_start = 0, s_ep_last = 0, s_ep_fence = 0, s_ep_presents = 0;
  static thread_local bool s_ep = false;
  if (!s_ep || (uint32_t)(t - s_ep_last) > 100000u ||  // ~2 ms @49.875MHz
      fence != s_ep_fence || presents != s_ep_presents) {
    s_ep = true;
    s_ep_start = t;
    s_ep_fence = fence;
    s_ep_presents = presents;
  }
  s_ep_last = t;
  if ((uint32_t)(t - s_ep_start) > 4000000u && fence_ok) {  // ~80 ms @49.875MHz
    s_ep_start = t;
    const uint32_t reached = LD32(base, dev + 10908) - 2u;
    if (static_cast<int32_t>(reached - fence) > 0) {
      ST32(base, fence_ptr, reached);
      s_ep_fence = reached;
    }
    drawn = true;
    g_hitch_watchdog.fetch_add(1, std::memory_order_relaxed);
    static std::atomic<uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 20) {
      REXKRNL_INFO("GE GPU wait timed out (over 80 ms); marked issued fences reached");
    }
  }
  static thread_local uint32_t s_wait_start = 0;
  static thread_local bool s_waiting = false;
  static thread_local LARGE_INTEGER s_wait_qpc{};
  if (!drawn) {
    if (!s_waiting) { s_waiting = true; s_wait_start = t; QueryPerformanceCounter(&s_wait_qpc); }
    // The six GPU-completion waits poll this routine in a TIGHT busy spin. With
    // dozens of guest threads that oversubscribes the cores and starves the
    // rexglue CP worker thread -- which is the very thread that must advance the
    // ring read pointer / swap counter to satisfy (a)/(b). Result: the fence
    // never advances, the spin never exits = freeze (visual stops, audio thread
    // keeps running on its own core). Yield here while still waiting so the CP
    // worker reliably gets CPU and can finish the frame.
    // The game waits here for most of each frame (87% of its main thread,
    // measured in Dam). Yield for the first ~0.5 ms, then sleep in 0.5 ms
    // high-resolution steps: a whole CPU core no longer spins at 100%, which
    // on power-limited handhelds leaves more power for the GPU. Sleeping also
    // gives the CP worker the CPU it needs.
    if (!drawn) {
      if ((uint32_t)(t - s_wait_start) < 25000u) {  // ~0.5 ms @49.875MHz
        std::this_thread::yield();
      } else {
#if defined(_WIN32)
        static thread_local HANDLE s_wait_timer =
            CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */,
                                   TIMER_ALL_ACCESS);
        LARGE_INTEGER due;
        due.QuadPart = -5000;  // 0.5 ms in 100 ns units
        if (s_wait_timer && SetWaitableTimer(s_wait_timer, &due, 0, nullptr, nullptr, FALSE)) {
          WaitForSingleObject(s_wait_timer, INFINITE);
        } else {
          std::this_thread::yield();
        }
#else
        std::this_thread::sleep_for(std::chrono::microseconds(500));
#endif
      }
    }
  }
  if (drawn && s_waiting) {
    // vblank_timing_log: how long the game waited for the GPU this frame.
    s_waiting = false;
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    const uint64_t us = uint64_t((now.QuadPart - s_wait_qpc.QuadPart) * 1000000 / freq.QuadPart);
    g_hitch_gpu_wait_us.fetch_add(us, std::memory_order_relaxed);
    uint64_t prev = g_hitch_gpu_wait_max_us.load(std::memory_order_relaxed);
    while (us > prev && !g_hitch_gpu_wait_max_us.compare_exchange_weak(prev, us)) {}
  }

  if (dev && idblk && idblk < 0xFFFFFFFEu && drawn) {
    // DO NOT write idblk+0 here. idblk+0 is the CPU<->GPU semaphore the CP polls
    // in WAIT_REG_MEM (waits for ==0; the render writes 0 to release the CP).
    // Writing a non-zero "completed" value here HELD the semaphore -> the CP
    // stalled in WAIT_REG_MEM -> CPU<->GPU deadlock -> the visual freeze. THIS
    // self-inflicted write was the freeze. (Confirmed via the WAIT_REG_MEM
    // >60ms deadlock-breaker log polling exactly this address.)
    ST32(base, dev + 16552, LD32(base, dev + 16544));   // presented := submit
    ST32(base, idblk + 60, rpi);                        // ring RPTR write-back
  }
}

// ---------------------------------------------------------------------------
// GPU-completion fence (the real fix). Wired at the present path
// sub_821996F8 @ 0x82199948 (right after the kernel VdSwap), r31 = a1 (D3D
// device struct), r30 = v21 (cmd-buffer swap slot).
//
// At each guest present, sample rexglue's CP swap counter. The poll hook
// (ge_dbg_now) then treats the frame as GPU-complete only once the CP's
// counter has moved past this -- i.e. the just-submitted frame was really
// drawn -- so the game blocks for the real render (visible) but no longer.
void ge_diag_vdswap(PPCRegister& r31, PPCRegister& r30) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx; (void)base;
  (void)r30;
  uint32_t a1 = r31.u32;
  auto* cpp = ge_cp();
  uint32_t cpc = cpp ? cpp->counter() : 0;
  g_present_cpcnt.store(cpc, std::memory_order_relaxed);
  g_present_tb.store((uint32_t)REX_QUERY_TIMEBASE(), std::memory_order_relaxed);
  {
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    const uint32_t slot = g_guest_presents.load(std::memory_order_relaxed) % kPresentRing;
    g_present_qpc[slot].store(qpc.QuadPart, std::memory_order_relaxed);
    g_guest_presents.fetch_add(1, std::memory_order_release);
    // vblank_timing_log: the game's own frame times every 10 seconds.
    static uint32_t poll = 0;
    static bool log_on = false;
    static int64_t log_start = 0;
    if ((poll++ & 0x3F) == 0)
      log_on = rex::cvar::GetFlagByName("vblank_timing_log") == "true";
    // Frames where the game's frame counter (0x8308851C) moved by more than one
    // step without a slow frame: the game's own clock ran ahead of the vblank
    // and the picture jumped. Counted for the 10-second line.
    static uint32_t last_counter = 0, double_steps = 0;
    {
      const uint32_t counter = LD32(base, 0x8308851Cu);
      const uint32_t n = g_guest_presents.load(std::memory_order_relaxed);
      if (log_on && last_counter && counter - last_counter >= 2 && counter - last_counter < 4 &&
          n >= 2) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        const int64_t prev = g_present_qpc[(n - 2) % kPresentRing].load(std::memory_order_relaxed);
        const double ms = double(qpc.QuadPart - prev) * 1000.0 / double(f.QuadPart);
        if (prev && ms < 20.0) ++double_steps;
      }
      last_counter = counter;
    }
    // Each slow frame (over 25 ms, i.e. a missed 60 Hz tick) on its own line,
    // with what the game thread waited on; file reads and new pipelines are
    // logged by the SDK at the same time stamps.
    {
      const uint64_t wait_us = g_hitch_gpu_wait_us.exchange(0, std::memory_order_relaxed);
      const uint64_t wait_max_us = g_hitch_gpu_wait_max_us.exchange(0, std::memory_order_relaxed);
      const uint32_t watchdog = g_hitch_watchdog.exchange(0, std::memory_order_relaxed);
      const uint32_t n = g_guest_presents.load(std::memory_order_relaxed);
      if (log_on && n >= 2) {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        const int64_t prev = g_present_qpc[(n - 2) % kPresentRing].load(std::memory_order_relaxed);
        const double ms = double(qpc.QuadPart - prev) * 1000.0 / double(freq.QuadPart);
        if (prev && ms > 25.0 && ms < 1000.0) {
          REXKRNL_INFO("ge slow frame: {:.1f} ms; GPU wait {:.1f} ms (longest {:.1f}){}; stage {}",
                       ms, wait_us / 1000.0, wait_max_us / 1000.0,
                       watchdog ? ", GPU wait timed out" : "", LD32(base, 0x82423E00u));  // stage number
        }
      }
    }
    if (log_on) {
      LARGE_INTEGER freq;
      QueryPerformanceFrequency(&freq);
      if (!log_start) log_start = qpc.QuadPart;
      if (qpc.QuadPart - log_start >= 10 * freq.QuadPart) {
        std::vector<double> ms;
        ge::GuestFrameTimes(10000.0, ms);
        if (!ms.empty()) {
          double sum = 0, sq = 0, mn = 1e9, mx = 0;
          for (double v : ms) {
            sum += v; sq += v * v; mn = std::min(mn, v); mx = std::max(mx, v);
          }
          const double mean = sum / ms.size();
          int hitches = 0;  // frames over 1.5x the average: a stutter you can feel
          for (double v : ms)
            if (v > mean * 1.5) ++hitches;
          REXKRNL_INFO("ge frames: {} frames, {:.2f} fps, frame time mean {:.3f} ms sd {:.3f} "
                       "min {:.3f} max {:.3f}, {} hitches (>1.5x mean), {} double steps",
                       ms.size(), 1000.0 / mean, mean,
                       std::sqrt(std::max(0.0, sq / ms.size() - mean * mean)), mn, mx, hitches,
                       double_steps);
          double_steps = 0;
        }
        log_start = qpc.QuadPart;
      }
    } else {
      log_start = 0;
    }
    // Always on, for bug reports: one line a minute with the frame rate, the
    // frames that missed a 60 Hz tick and the worst one. A few counters per
    // frame, no allocation; the stage number says where the player was.
    {
      static LARGE_INTEGER freq{};
      static int64_t minute_start = 0, prev = 0;
      static uint32_t frames = 0, slow = 0, very_slow = 0;
      static double worst = 0.0;
      if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
      if (prev) {
        const double ms = double(qpc.QuadPart - prev) * 1000.0 / double(freq.QuadPart);
        ++frames;
        if (ms > 25.0) ++slow;
        if (ms > 100.0) ++very_slow;
        if (ms < 5000.0) worst = std::max(worst, ms);
      }
      prev = qpc.QuadPart;
      if (!minute_start) minute_start = qpc.QuadPart;
      const double elapsed = double(qpc.QuadPart - minute_start) / double(freq.QuadPart);
      if (elapsed >= 60.0) {
        REXKRNL_INFO("ge minute: {:.1f} fps; {} frames over 25 ms ({} over 100 ms); worst {:.0f} ms; "
                     "stage {}",
                     frames / elapsed, slow, very_slow, worst, LD32(base, 0x82423E00u));
        minute_start = qpc.QuadPart;
        frames = slow = very_slow = 0;
        worst = 0.0;
      }
    }
  }

  static uint32_t n = 0;  // throttled present heartbeat (vblank_timing_log only)
  if ((n++ & 0x3F) == 0 && rex::cvar::GetFlagByName("vblank_timing_log") == "true")
    REXKRNL_INFO("GEGPU present#{} dev={:#x} cpcnt={}", n, a1, cpc);
}

// F3  0x830E0670 (site 0x8209F5F0 sub_8209F5D8 -> ge_cont_8209F5F4)
void ge_hook_830E0670(PPCRegister& r3, PPCRegister& r11, PPCRegister& r28) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  r11.u32 = r3.u32 ^ 0x2Bu;
  r28.u32 = 0x82420000u;
  base[0x82420239u] = static_cast<uint8_t>(r11.u32 & 0xFFu);
  r28.u32 = 0x82420239u;
  r11.u32 = 0x82000000u;
  ge_cont_8209F5F4(*ctx, base);
}

// F1  0x830E0630: the r30++ (with 3/6 skip) loop-increment fragment. Hooked at
// the branch site 0x820F774C; the config jump_address sends control back to
// 0x820F7750 (cmpwi r30,8 / blt loc_820F768C) IN THE PARENT sub_820F73F8, so the
// whole loop -- including the loop-back to 0x820F768C -- stays in one function
// and resolves. (Routing through a separate ge_cont_820F7750 left that loop-back
// branch cross-function -> REX_FATAL when the loop ran, e.g. at the main menu.)
bool ge_hook_830E0630(PPCRegister& r30) {
  r30.u32 = r30.u32 + 1;
  // Rows 3 (Leaderboards) and 6 (Unlock Full Game) were already hidden; row 4
  // (Achievements, a XAM stub on PC) is hidden too. PC settings live under
  // Help & Options instead.
  while (r30.s32 == 3 || r30.s32 == 4 || r30.s32 == 6) r30.u32 = r30.u32 + 1;
  // 0x820F7750: cmpwi r30,8 ; 0x820F7754: blt loc_820F768C (loop) else exit.
  return r30.s32 < 8;
}

// --- Hidden debug menu (TCRF: set byte 0x82189F2B 0x0F->0x00) ----------------
// In sub_821898D0: r30 = button mask, r11 = r30 & 0x100 (LB / LSHOULDER), then
//   0x82189F28  cmplwi cr6, r11, 0xF      ; r11 is only ever 0 or 0x100
//   0x82189F2C  beq    cr6, 0x82189F4C    ; so EQ never true -> dead branch
//   0x82189F30  ...LB-> debug-menu toggle handler (runs every frame in retail)
// Setting the 0xF immediate to 0 makes the compare "r11 == 0", so the beq is
// taken when LB is UP and the handler runs only when LB is PRESSED == LB toggles
// the debug menu. The recomp runs generated code (can't patch the byte), so we
// replace the branch decision here and read it live from a cvar (no restart).
// LB is Precise Aim (right mouse button) on PC, so the toggle is a keyboard key
// instead (ge_debug_menu_key, default F9; any key name the key bindings take).
//   debug ON : take branch (skip handler) unless the key was just pressed
//              (checked on the first pad's pass, r31 == 0)
//   debug OFF: never take branch                     -> identical to retail
// Hooked at 0x82189F2C with jump_on_true=0x82189F4C, jump_on_false=0x82189F30.
REXCVAR_DEFINE_BOOL(ge_debug_menu, false, "Input",
                    "Enable the hidden debug menu (toggled in-game with ge_debug_menu_key)");
REXCVAR_DEFINE_STRING(ge_debug_menu_key, "F9", "Input",
                      "Key that toggles the hidden debug menu when ge_debug_menu is on");
bool ge_debug_gate(PPCRegister& r30, PPCRegister& r31) {
  (void)r30;
  if (!REXCVAR_GET(ge_debug_menu)) return false;
  if (r31.u32 != 0u) return true;
  static bool was_down = false;
  bool down = false;
  if (HWND fg = GetForegroundWindow()) {
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    const rex::ui::VirtualKey vk =
        rex::ui::ParseVirtualKey(rex::cvar::GetFlagByName("ge_debug_menu_key"));
    down = pid == GetCurrentProcessId() && vk != rex::ui::VirtualKey::kNone &&
           (GeKeyState(static_cast<int>(vk)) & 0x8000) != 0;
  }
  const bool pressed = down && !was_down;
  was_down = down;
  return !pressed;
}

// F2  sub_820F7968: r26 0..8 loop. sub_820F7968 = prologue only (codegen sets
// constants + r26=0). ge_f2_driver fires after the last prologue instruction
// (0x820F79EC, after, return) and drives the loop:
//   do { body; r26++; if(r26==3||r26==6) r26++; } while (r26 < 8); epilogue
// ge_body_820F79F0 = 0x820F79F0..0x820F7CFC (one iteration). Its skip branch
// (0x820F7A2C: clrlwi r11,r3,24; cmplwi r11,0; beq loc_820F7D00) becomes a
// return from the body via ge_f2_skip (return_on_true).
void ge_main_menu_version();  // ge_native_menu.cpp
void ge_backdrop_tick(bool front_end);  // ge_native_menu.cpp
void ge_controller_tick();              // ge_native_menu.cpp
bool ge_f2_skip(PPCRegister& r3) {
  return (r3.u32 & 0xFFu) == 0u;  // beq loc_820F7D00 taken when (r3&0xFF)==0
}
void ge_f2_driver(PPCRegister& r26) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  for (;;) {
    ge_body_820F79F0(*ctx, base);                 // 0x820F79F0 one iteration
    r26.u32 = r26.u32 + 1;                         // 0x830E06B0 increment
    while (r26.s32 == 3 || r26.s32 == 4 || r26.s32 == 6) r26.u32 = r26.u32 + 1;
    if (r26.s32 >= 8) break;                       // 0x820F7D08 blt not taken
  }
  if (LD32(base, 0x8272B35Cu) == 7u) ge_main_menu_version();  // version, bottom left
  ge_epi_820F7D0C(*ctx, base);                     // 0x820F7D0C epilogue (ret)
}

// F4  0x830E0200: loop-increment fragment (same shape as F1). Hooked at the
// branch site 0x820C4914; the config jump_address sends control back to
// 0x820C4918 IN THE PARENT sub_820C4630 so the loop-back to 0x820C4858 resolves
// in-function instead of crossing into a ge_cont_820C4918 (-> REX_FATAL).
bool ge_hook_830E0200(PPCRegister& r31, PPCRegister& r29, PPCRegister& r28,
                      PPCRegister& r11, PPCRegister& r23, PPCRegister& r21) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  while (r31.s32 == 3 || r31.s32 == 4) { r31.u32 = r31.u32 + 1; r29.u32 = r29.u32 + 4; }
  r28.u32 = r11.u32 + r28.u32;
  // 0x820C4918: cmpw r31,r23 ; 0x820C491C: ble loc_820C4858 (loop) else exit.
  // The loop top 0x820C4858 (lwz r11,-0x684(r21)) is skipped on first entry
  // (0x820C4854 b loc_820C485C) -> only the loop-back reaches it, so it is not a
  // standalone block. Do its r11 reload here and jump to 0x820C485C (which IS
  // reachable / labeled) instead.
  if (r31.s32 <= r23.s32) {
    r11.u32 = LD32(base, r21.u32 - 0x684u);   // 0x820C4858: lwz r11,-0x684(r21)
    return true;                              // -> loc_820C485C (loop body)
  }
  return false;                               // -> loc_820C4920 (exit)
}

// F5  0x830E04D0 (site 0x820C7450 sub_820C7390 -> ge_cont_820C7454)
void ge_hook_830E04D0(PPCRegister& r11, PPCRegister& r10, PPCRegister& r9) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  // Watch rows 3 (Leaderboards) and 4 (Achievements) are hidden: skip them.
  while (r11.s32 == 3 || r11.s32 == 4) r11.u32 = r11.u32 - 1;
  ST32(base, r9.u32 - 0x644u, r10.u32);
  ge_cont_820C7454(*ctx, base);
}

// F6  0x830E0560 (site 0x820C742C sub_820C7390 -> ge_cont_820C7430)
void ge_hook_830E0560(PPCRegister& r11, PPCRegister& r10, PPCRegister& r9) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  while (r11.s32 == 3 || r11.s32 == 4) r11.u32 = r11.u32 + 1;
  ST32(base, r9.u32 - 0x644u, r10.u32);
  ge_cont_820C7430(*ctx, base);
}

// F7  0x830E0460 (site 0x820A3E50 sub_820A3C20 -> ge_cont_820A3E9C)
void ge_hook_830E0460(PPCRegister& r11, PPCRegister& r4, PPCRegister& r29,
                      PPCRegister& r7, PPCRegister& r28, PPCRegister& r6,
                      PPCRegister& r31, PPCRegister& r5, PPCRegister& r27,
                      PPCRegister& r3) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  r4.s64 = static_cast<int64_t>(static_cast<int16_t>(r11.u32 & 0xFFFFu));
  r7.u64 = r29.u64;
  r6.u32 = LD32(base, r28.u32 + 0x4DE8u);
  r5.u64 = r31.u64;
  r3.u32 = LD32(base, r27.u32 + 0x4DE0u);
  sub_82144920(*ctx, base);
  r3.u32 = 0;
  ge_cont_820A3E9C(*ctx, base);
}

// F8  0x830E0750 (site 0x820B40E4 sub_820B40C0, returns; code ends in blr)
void ge_hook_830E0750(PPCRegister& r7, PPCRegister& r8, PPCRegister& r11,
                      PPCRegister& f1) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  uint32_t v32 = LD32(base, r8.u32 - 0x564u);
  r7.u32 = v32;
  if (v32 != 0) return;
  uint64_t v64 = LD64(base, r8.u32 - 0x560u);
  r7.u64 = v64;
  if (v64 != 0) return;
  STF32(base, r11.u32 + 0x1F0u, f1.f32);
  uint32_t t = LD32(base, r11.u32 + 0x1E4u);
  r8.u32 = t;
  ST32(base, r11.u32 + 0x1ECu, t);
  r8.u32 = 0;
  ST32(base, r11.u32 + 0x200u, 0);
}

// ===========================================================================
// Mouse-look (real 1:1 keyboard/mouse looking, replacing the stick-emulation
// path). We inject raw mouse deltas straight into the guest's per-frame look
// state inside ge_bondview_control (sub_820B99E8), so the mouse drives the same
// heading/pitch the right stick does -- but without the analog deadzone/accel/
// turn-rate cap that makes the built-in MnK stick emulation feel terrible.
//
// YAW   @0x820bab6c : flt_82F1F914 (per-frame yaw delta, RADIANS) += mouse_dx.
// PITCH @0x820bb79c : bondview(+612) (pitch angle) += mouse_dy, +center suppress.
//
// Mouse and controller both work AT ONCE (additive) -- the mouse just adds to
// whatever the right stick contributes, so you can pick up or put down the pad
// freely, or play pure mouse+keyboard with no pad plugged in. Movement / buttons
// stay on rexglue's built-in keybinds -- only the *look* is custom here.
//
// While mouse-look is on we also capture the OS cursor (hidden + confined to the
// window) during play, and release it whenever the pause menu is open or the
// window loses focus.
// ===========================================================================

// Mouse-look tunables, ported from the xenia-canary mousehook cvars. The
// user-facing sensitivity multiplier is ge_mouse_sens (defined below).
REXCVAR_DEFINE_BOOL(ge_invert_x, false, "Input", "Invert mouse X (horizontal) look");
REXCVAR_DEFINE_BOOL(ge_invert_y, false, "Input", "Invert mouse Y (vertical) look");
// Off by default: the game's own Auto-Aim option (front-end Controls, watch)
// decides. On, mouse-look keeps auto-aim off whatever that option says.
REXCVAR_DEFINE_BOOL(ge_disable_autoaim, false, "Input",
                    "Keep auto-aim off while mouse-look is on, whatever the game's Auto-Aim "
                    "option says");
REXCVAR_DEFINE_DOUBLE(ge_menu_sensitivity, 1.0, "Input",
                      "Mouse sensitivity in menus").range(0.05, 20.0);
REXCVAR_DEFINE_DOUBLE(ge_aim_turn_distance, 0.4, "Input",
                      "Crosshair travel in aim-mode before the camera turns [0-1]").range(0.0, 1.0);
// Weapon Sway (Gameplay, one row for mouse and controller). On (the game's own
// feel): turning drifts the gun AND the aim point shots go to, so a fixed
// centre crosshair is not where shots land while turning. Off (issue #26): both
// stay centred when not aiming (mouse: ge_mouse_camera; controller:
// ge_gun_sway_target).
REXCVAR_DEFINE_BOOL(ge_gun_sway, true, "Input",
                    "Weapon sway: turning drifts the gun and where shots go (off = always centred)");
REXCVAR_DEFINE_BOOL(ge_debug_sway, false, "Debug",
                    "Test-only: log the weapon sway target, turn speeds and gun position each frame");
// Mouse weapon sway (issue #46). The game sways the gun itself: every tick it
// eases the gun and the aim point toward a point made from the look stick's
// turn speed (ge_gun_sway_target). Mouse-look turns the camera directly, so
// that point stayed at the centre and the game pulled any sway added to the
// gun straight back (tiny, brief, snapping back). Instead ge_mouse_camera
// adds up how far the mouse turned the view (degrees), and ge_gun_sway_target
// turns that into the same kind of point the stick makes, so the game's own
// easing (and each weapon's weight) moves the gun and brings it back.
static float g_mouse_turn_yaw = 0.f, g_mouse_turn_pitch = 0.f;
static uint32_t g_mouse_turn_player = 0;
static bool g_pad_stick_used = false;  // a controller stick is pushed (not the movement keys)
static bool g_mouse_steers = false;  // the mouse, not a stick, last looked around
static int g_mouse_turn_age = 0;  // ge_mouse_camera frames since ge_gun_sway_target used the sums
static void ge_mouse_turn_add(uint32_t player, float yaw_deg, float pitch_deg) {
  if (g_mouse_turn_age > 8 || player != g_mouse_turn_player) g_mouse_turn_yaw = g_mouse_turn_pitch = 0.f;
  g_mouse_turn_player = player;
  g_mouse_turn_yaw += yaw_deg;
  g_mouse_turn_pitch += pitch_deg;
}
// Vibration (the game's Gamepad Settings page, Gamepad Controls in the menu). The game sends every pad's motor speeds each
// frame through one XInputSetState wrapper (sub_824082F8, called from the pad
// loop in sub_823B2548), so zeroing the speeds just before its
// XamInputSetState call stops rumble for every pad and every input driver
// (XInput, SDL on Linux/Steam Deck); a pad that is rumbling stops on the next
// frame when the option is turned off.
REXCVAR_DEFINE_BOOL(ge_pad_vibration, true, "Input", "Controller vibration (rumble)");
// Vibration off (ge_pad_vibration): sub_824082F8 builds the XINPUT_VIBRATION
// at sp+80 (left motor u16, right motor u16) and passes it as r5 to
// XamInputSetState at 0x824083A4. Zero it there.
void ge_pad_vibration_gate(PPCRegister& r1) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  const uint32_t speeds = LD32(base, r1.u32 + 80);
  if (!speeds) return;
  static std::atomic<int> logged{0};  // bit 0 = passed once, bit 1 = blocked once
  const bool on = REXCVAR_GET(ge_pad_vibration);
  const int bit = on ? 1 : 2;
  if (!(logged.fetch_or(bit) & bit))
    REXLOG_INFO("[vibration] game asked for rumble {:04X}/{:04X}: {}", speeds >> 16, speeds & 0xFFFF,
                on ? "sent to the pad" : "dropped (Vibration off)");
  if (!on) ST32(base, r1.u32 + 80, 0);
}

REXCVAR_DEFINE_DOUBLE(ge_mouse_sens, 1.0, "Input", "Mouse look sensitivity").range(0.05, 20.0);
REXCVAR_DEFINE_INT32(ge_window_width, 1280, "Video", "Window width in windowed mode");
REXCVAR_DEFINE_INT32(ge_window_height, 720, "Video", "Window height in windowed mode");
REXCVAR_DEFINE_DOUBLE(ge_aim_sens, 0.8, "Input",
                      "Mouse sensitivity multiplier while holding precise aim")
    .range(0.1, 2.0);
REXCVAR_DEFINE_BOOL(ge_aim_zoom_scaling, true, "Input",
                    "While precise aim zooms in (sniper, zooming guns), slow the mouse in "
                    "step with the zoom so aiming feels the same at every zoom level");
// Mouse-look on/off. ON: the mouse looks (added on top of the pad -- both work
// at once, so you can put the controller down) and the cursor is captured during
// play. OFF: no mouse-look, cursor free, controller only.
REXCVAR_DEFINE_BOOL(ge_mouselook_enable, true, "Input",
                    "Mouse look (works alongside the controller; captures the cursor in-game)");

namespace {
std::atomic<int> g_mouse_dx{0};
std::atomic<int> g_mouse_dy{0};
std::atomic<bool> g_mouselook_suppressed{false};  // set true while the pause menu is open
// Mouse-wheel notches waiting to be turned into button presses (see
// ge_wheel_tick). GetAsyncKeyState cannot see the wheel, so the raw-input
// thread counts notches and each one becomes a short press of whatever is bound
// to "WheelUp" / "WheelDown".
std::atomic<int> g_wheel_up_queue{0};
std::atomic<int> g_wheel_down_queue{0};
// After the PC menu closes, keyboard input stays off until every key is up, so
// the Esc that closed the menu is not also read as Start by the game.
std::atomic<bool> g_wait_for_key_release{false};
std::atomic<bool> g_wait_for_pad_release{false};  // same for the controller
std::atomic<uint16_t> g_capture_pad{0};           // the first controller's buttons this poll
// Test pipe: KEY=<hex vk> holds a key or mouse button for the game only,
// KEYUP=<hex vk> lets it go, FOCUS=1 / 0 stands in for the window's focus where
// keys and buttons are read (the real pointer is never touched).
std::atomic<bool> g_test_keys[256];
std::atomic<int> g_test_focus{-1};
uint16_t g_test_capture_pad = 0;                  // test pipe: CAPPAD=<hex> holds these buttons
// True while the rebind menu is waiting for a key. We must swallow ALL game input
// (keyboard injection AND the real controller) so the key being bound doesn't also
// act on the game/menu -- the menu only listens for the capture.
std::atomic<bool> g_rebind_capturing{false};
// True while the in-mission pause menu (the watch) is open: the pointer is shown
// and free there so its tabs and rows can be clicked (ge_watch_mouse).
std::atomic<bool> g_watch_open{false};
// True while the front-end menus are up (title stage), set every frame by
// ge_menu_cursor_from_pointer. macOS confines the pointer there instead of
// switching to relative mode, so the crosshair can follow it.
std::atomic<bool> g_frontend_menus{false};

// Mouse buttons for the binds (issue #31). The game reads its pad once per
// frame, so a click that went down and up between two frames was never seen,
// and a release and re-press inside one frame looked like one long hold (no
// new trigger pull). The mouse thread records every press as it happens
// (ge_mouse_button_event); once per frame ge_mouse_buttons_tick turns that into
// the state the binds read: each press is down for at least one frame, and
// back-to-back presses get an up frame between them.
constexpr int kMouseButtons = 5;  // left, right, middle, X1, X2
int ge_mouse_button_index(int vk) {
  switch (vk) {
    case 0x01: return 0;  // VK_LBUTTON
    case 0x02: return 1;  // VK_RBUTTON
    case 0x04: return 2;  // VK_MBUTTON
    case 0x05: return 3;  // VK_XBUTTON1
    case 0x06: return 4;  // VK_XBUTTON2
    default: return -1;
  }
}
constexpr int kMouseButtonVk[kMouseButtons] = {0x01, 0x02, 0x04, 0x05, 0x06};
std::mutex g_mouse_btn_mutex;                 // guards the two arrays below
bool g_mouse_btn_down[kMouseButtons] = {};    // mouse thread: held now
int g_mouse_btn_presses[kMouseButtons] = {};  // mouse thread: presses since the last frame
// Game thread only.
bool g_mouse_btn_frame[kMouseButtons] = {};  // this frame's state, read by the binds
bool g_mouse_btn_seen[kMouseButtons] = {};   // that state came from a recorded press
int g_mouse_btn_pending[kMouseButtons] = {};  // presses not shown to the game yet
int g_mouse_btn_hold[kMouseButtons] = {};     // frames a shown press stays down
// A recorded press is shown down for at least this many frames. One frame was
// not enough: a pull of a single frame that lands while the gun is still
// recovering from the last shot is dropped by the game (PP7 in Dam: 4 pulls
// 12 frames apart fired 4 times at 4 frames each, 2 times at 1 frame each).
constexpr int kMouseMinHoldFrames = 4;
// Test pipe: "MCLICK=n[,gap]" makes n left clicks that go down and up between
// two frames, one every `gap` frames; "MBURST=n" makes n of them inside one
// frame. While they run, the left-button bind state drives RT even unfocused.
int g_test_mclicks = 0;
int g_test_mclick_gap = 6;
int g_test_mclick_phase = 0;
int g_test_mburst = 0;
int g_test_mouse_frames = 0;  // frames left in which the test drives RT

// From the mouse thread. `count_press` is false for a press that should not
// fire (the window is not focused: the click that brings it to the front).
void ge_mouse_button_event(int index, bool down, bool count_press) {
  if (index < 0 || index >= kMouseButtons) return;
  std::lock_guard lock(g_mouse_btn_mutex);
  if (down) {
    if (!g_mouse_btn_down[index] && count_press && g_mouse_btn_presses[index] < 8)
      ++g_mouse_btn_presses[index];
    g_mouse_btn_down[index] = true;
  } else {
    g_mouse_btn_down[index] = false;
  }
}

// Cursor-capture state (touched from the mouse thread + SetMouselookSuppressed).
HWND g_game_hwnd = nullptr;
#if defined(_WIN32)
HCURSOR g_arrow_cursor = nullptr;
HCURSOR g_blank_cursor = nullptr;
#endif
bool g_captured = false;

bool ge_mouselook_on() { return REXCVAR_GET(ge_mouselook_enable); }
}  // namespace
HWND g_game_hwnd_for_resize() {
  if (g_game_hwnd) return g_game_hwnd;
#if !defined(_WIN32)
  // Not focused yet: the app has a single SDL window.
  int count = 0;
  SDL_Window** windows = SDL_GetWindows(&count);
  HWND found = (windows && count > 0) ? windows[0] : nullptr;
  SDL_free(windows);
  return found;
#else
  // Not focused yet: take this process's visible top-level game window. By its
  // class, as in fullscreen it has no caption (started behind another program,
  // the picture stayed black until the game was clicked).
  HWND found = nullptr;
  EnumWindows(
      [](HWND h, LPARAM out) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        wchar_t name[16] = {};
        if (pid == GetCurrentProcessId() && IsWindowVisible(h) && !GetWindow(h, GW_OWNER) &&
            GetClassNameW(h, name, int(std::size(name))) && std::wcscmp(name, L"SDL_app") == 0) {
          *reinterpret_cast<HWND*>(out) = h;
          return FALSE;
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&found));
  return found;
#endif
}
namespace {

bool ge_game_has_focus();
bool ge_keys_have_focus() {
  const int t = g_test_focus.load(std::memory_order_relaxed);
  return t >= 0 ? t != 0 : ge_game_has_focus();
}
bool ge_game_has_focus() {
  HWND fg = GetForegroundWindow();
  if (!fg) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(fg, &pid);
  return pid == GetCurrentProcessId();
}

// The visible game window (the foreground window while it's ours). Cached so we
// can still restore the cursor after focus has moved elsewhere.
HWND ge_game_window() {
  HWND fg = GetForegroundWindow();
  if (fg) {
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) g_game_hwnd = fg;
  }
  return g_game_hwnd;
}

// The part of the client area the game picture fills. The presenter fits the
// display shape (16:9, or present_aspect_x:y when set) inside the window and
// fills the rest with bars.
struct PictureRect { float x, y, w, h; };
PictureRect ge_picture_rect(const RECT& client) {
  float ax = static_cast<float>(std::atoi(rex::cvar::GetFlagByName("present_aspect_x").c_str()));
  float ay = static_cast<float>(std::atoi(rex::cvar::GetFlagByName("present_aspect_y").c_str()));
  if (ax <= 0.f || ay <= 0.f) { ax = 16.f; ay = 9.f; }
  const float cw = static_cast<float>(client.right), ch = static_cast<float>(client.bottom);
  if (cw * ay > ch * ax) {  // window wider than the picture: bars left and right
    const float w = ch * ax / ay;
    return {(cw - w) * 0.5f, 0.f, w, ch};
  }
  const float h = cw * ay / ax;  // taller: bars top and bottom
  return {0.f, (ch - h) * 0.5f, cw, h};
}

// Where the front-end menus are drawn: the game lays its menus out for a 4:3
// TV and, with Screen Ratio 16:9 or 21:9, draws them as a 4:3 box in the
// middle of the wider picture (the sides show the folder background). With
// 4:3 the box is the whole picture.
PictureRect ge_menu_rect(const RECT& client) {
  PictureRect pic = ge_picture_rect(client);
  const float box_w = pic.h * 4.f / 3.f;
  if (box_w < pic.w) {
    pic.x += (pic.w - box_w) * 0.5f;
    pic.w = box_w;
  }
  return pic;
}

// Active = mouse-look on, no menu up, and we own focus. Drives both delta
// collection and cursor capture.
bool ge_mouse_active() {
  return ge_mouselook_on() && !g_mouselook_suppressed.load(std::memory_order_relaxed) &&
         !g_watch_open.load(std::memory_order_relaxed) && ge_game_has_focus();
}

#if defined(_WIN32)
HCURSOR ge_make_blank_cursor() {
  // 32x32 fully transparent cursor (AND=1 / XOR=0 == transparent everywhere).
  BYTE and_mask[32 * 32 / 8];
  BYTE xor_mask[32 * 32 / 8];
  std::memset(and_mask, 0xFF, sizeof(and_mask));
  std::memset(xor_mask, 0x00, sizeof(xor_mask));
  return CreateCursor(GetModuleHandleW(nullptr), 0, 0, 32, 32, and_mask, xor_mask);
}

// Capture (hide + confine) the cursor during play; release it in menus, when
// unfocused, or when mouse-look is off. Hiding is done by swapping the game
// window's class cursor (works cross-thread, unlike ShowCursor). Safe to call
// from any thread.
// True while Windows is moving or sizing the game window (title bar or border
// drag), or a button is held with the pointer outside the client area (the
// click that starts such a drag). Confining the pointer then would pull it into
// the window and drag the window down with it.
bool ge_window_drag_active(HWND hwnd) {
  GUITHREADINFO gti{};
  gti.cbSize = sizeof(gti);
  if (GetGUIThreadInfo(GetWindowThreadProcessId(hwnd, nullptr), &gti) &&
      (gti.flags & GUI_INMOVESIZE))
    return true;
  const bool button_down = (GeKeyState(VK_LBUTTON) & 0x8000) ||
                           (GeKeyState(VK_RBUTTON) & 0x8000);
  if (!button_down) return false;
  POINT pt;
  RECT rc;
  if (!GetCursorPos(&pt) || !GetClientRect(hwnd, &rc)) return false;
  ScreenToClient(hwnd, &pt);
  return !PtInRect(&rc, pt);
}

void ge_update_mouse_capture() {
  HWND hwnd = ge_game_window();
  const bool want = ge_mouse_active() && hwnd != nullptr && !ge_window_drag_active(hwnd);
  if (want) {
    if (!g_captured) {
      g_captured = true;
      if (g_blank_cursor) SetClassLongPtrW(hwnd, GCLP_HCURSOR, (LONG_PTR)g_blank_cursor);
      REXKRNL_INFO("GEMOUSE capture ON  hwnd={}", (void*)hwnd);
    }
    RECT rc;
    if (GetClientRect(hwnd, &rc)) {
      POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
      ClientToScreen(hwnd, &tl);
      ClientToScreen(hwnd, &br);
      RECT screen{tl.x, tl.y, br.x, br.y};
      ClipCursor(&screen);  // re-confine each tick (window may move/resize)
    }
  } else if (g_captured) {
    g_captured = false;
    if (hwnd && g_arrow_cursor) SetClassLongPtrW(hwnd, GCLP_HCURSOR, (LONG_PTR)g_arrow_cursor);
    ClipCursor(nullptr);
  }
}

LRESULT CALLBACK GeRawWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_INPUT) {
    RAWINPUT ri;
    UINT sz = sizeof(ri);
    if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
        ri.header.dwType == RIM_TYPEMOUSE &&
        (ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
      static std::atomic<bool> logged{false};
      bool exp = false;
      if (logged.compare_exchange_strong(exp, true))
        REXKRNL_INFO("GEMOUSE first WM_INPUT dx={} dy={} active={}", ri.data.mouse.lLastX,
                     ri.data.mouse.lLastY, ge_mouse_active());
      // Only collect while active, so deltas don't queue while alt-tabbed/paused
      // and snap the view on return.
      if (ge_mouse_active()) {
        g_mouse_dx.fetch_add(ri.data.mouse.lLastX, std::memory_order_relaxed);
        g_mouse_dy.fetch_add(ri.data.mouse.lLastY, std::memory_order_relaxed);
      }
    }
    if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
        ri.header.dwType == RIM_TYPEMOUSE && (ri.data.mouse.usButtonFlags & RI_MOUSE_WHEEL) &&
        !g_mouselook_suppressed.load(std::memory_order_relaxed) && ge_game_has_focus()) {
      const short delta = static_cast<short>(ri.data.mouse.usButtonData);
      std::atomic<int>& queue = delta > 0 ? g_wheel_up_queue : g_wheel_down_queue;
      if (delta != 0 && queue.load(std::memory_order_relaxed) < 4) {
        queue.fetch_add(1, std::memory_order_relaxed);
      }
    }
    // Buttons (#31): record each press as it arrives, so the once-per-frame
    // binds still see clicks shorter than a frame. Raw input reports the
    // physical buttons; with "switch primary and secondary buttons" on, the
    // left button is VK_RBUTTON, as GetAsyncKeyState reports it.
    sz = sizeof(ri);
    if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
        ri.header.dwType == RIM_TYPEMOUSE) {
      const USHORT flags = ri.data.mouse.usButtonFlags;
      if (flags & 0x03FFu) {
        static const USHORT kDown[kMouseButtons] = {RI_MOUSE_BUTTON_1_DOWN, RI_MOUSE_BUTTON_2_DOWN,
                                                    RI_MOUSE_BUTTON_3_DOWN, RI_MOUSE_BUTTON_4_DOWN,
                                                    RI_MOUSE_BUTTON_5_DOWN};
        static const USHORT kUp[kMouseButtons] = {RI_MOUSE_BUTTON_1_UP, RI_MOUSE_BUTTON_2_UP,
                                                  RI_MOUSE_BUTTON_3_UP, RI_MOUSE_BUTTON_4_UP,
                                                  RI_MOUSE_BUTTON_5_UP};
        const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
        const bool focused = ge_game_has_focus();
        for (int b = 0; b < kMouseButtons; ++b) {
          const int index = (swapped && b < 2) ? 1 - b : b;
          if (flags & kDown[b]) ge_mouse_button_event(index, true, focused);
          if (flags & kUp[b]) ge_mouse_button_event(index, false, false);
        }
      }
    }
    return 0;
  }
  if (msg == WM_TIMER) {
    rex::audio::SetOutputFocused(ge_game_has_focus());  // Mute in Background
    ge_update_mouse_capture();
    return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

// Dedicated thread: own a message-only window + RIDEV_INPUTSINK raw mouse so we
// get true mouse deltas without touching the SDK's window/message loop. A timer
// drives the cursor capture/release each ~15ms.
void ge_mouse_thread() {
  g_arrow_cursor = LoadCursorA(nullptr, IDC_ARROW);  // IDC_ARROW is an ANSI int-resource
  g_blank_cursor = ge_make_blank_cursor();
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = GeRawWndProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"GeRawMouseWnd";
  RegisterClassExW(&wc);
  HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                              wc.hInstance, nullptr);
  if (!hwnd) return;
  RAWINPUTDEVICE rid{};
  rid.usUsagePage = 0x01;  // generic desktop
  rid.usUsage = 0x02;      // mouse
  rid.dwFlags = RIDEV_INPUTSINK;
  rid.hwndTarget = hwnd;
  BOOL reg = RegisterRawInputDevices(&rid, 1, sizeof(rid));
  REXKRNL_INFO("GEMOUSE thread up: hwnd={} rawinput_register={} (err={})",
               (void*)hwnd, reg ? "OK" : "FAIL", reg ? 0u : GetLastError());
  if (!reg) return;
  SetTimer(hwnd, 1, 15, nullptr);  // ~60Hz capture-state poll
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) {
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
}

#else  // !_WIN32
// A button held with the pointer outside the window: the click that starts a
// title-bar drag. Moving the pointer onto the crosshair then would fight it.
bool ge_window_drag_active(HWND hwnd) {
  if (!(GeKeyState(VK_LBUTTON) & 0x8000) && !(GeKeyState(VK_RBUTTON) & 0x8000))
    return false;
  POINT pt;
  RECT rc;
  if (!GetCursorPos(&pt) || !GetClientRect(hwnd, &rc) || !ScreenToClient(hwnd, &pt)) return false;
  return pt.x < 0 || pt.y < 0 || pt.x >= rc.right || pt.y >= rc.bottom;
}

// macOS / Linux: SDL relative mouse mode hides and holds the pointer and turns
// motion into deltas, so it stands in for raw input and ClipCursor. The mode is
// switched on SDL's main thread; the events are read through an event watch.
// 0 = free, 1 = confined to the window (front-end menus: the crosshair follows
// the pointer, as with ClipCursor on Windows), 2 = relative (mouse-look).
void ge_set_capture_mode(HWND hwnd, int mode) {
  struct Req { HWND hwnd; int mode; };
  SDL_RunOnMainThread(
      [](void* p) {
        auto* r = static_cast<Req*>(p);
        SDL_SetWindowRelativeMouseMode(r->hwnd, r->mode == 2);
        SDL_SetWindowMouseGrab(r->hwnd, r->mode == 1);
        delete r;
      },
      new Req{hwnd, mode}, false);
}

void ge_update_mouse_capture() {
  static int mode = 0;
  HWND hwnd = ge_game_window();
  // The pointer stays free in the front-end menus (the crosshair follows it while
  // it is over the window) and while Cmd is held, so Cmd-Tab and clicks outside
  // the window always work.
  int want = 0;
  if (ge_mouse_active() && hwnd != nullptr && !g_frontend_menus.load(std::memory_order_relaxed) &&
      !(SDL_GetModState() & SDL_KMOD_GUI))
    want = 2;
  if (want == mode) return;
  mode = want;
  g_captured = want != 0;
  if (hwnd) ge_set_capture_mode(hwnd, want);
  REXKRNL_INFO("GEMOUSE capture mode {} window={}", want, (void*)hwnd);
}

bool ge_mouse_event_watch(void*, SDL_Event* e) {
  if (e->type == SDL_EVENT_MOUSE_MOTION && ge_mouse_active()) {
    g_mouse_dx.fetch_add(static_cast<int>(e->motion.xrel), std::memory_order_relaxed);
    g_mouse_dy.fetch_add(static_cast<int>(e->motion.yrel), std::memory_order_relaxed);
  } else if (e->type == SDL_EVENT_MOUSE_WHEEL &&
             !g_mouselook_suppressed.load(std::memory_order_relaxed) && ge_game_has_focus()) {
    int notches = e->wheel.integer_y;
    if (e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) notches = -notches;
    if (notches != 0) {
      std::atomic<int>& queue = notches > 0 ? g_wheel_up_queue : g_wheel_down_queue;
      if (queue.load(std::memory_order_relaxed) < 4) queue.fetch_add(1, std::memory_order_relaxed);
    }
  } else if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN || e->type == SDL_EVENT_MOUSE_BUTTON_UP) {
    // Buttons (#31): record each press as it arrives (see ge_mouse_button_event).
    int index = -1;
    switch (e->button.button) {
      case SDL_BUTTON_LEFT: index = 0; break;
      case SDL_BUTTON_RIGHT: index = 1; break;
      case SDL_BUTTON_MIDDLE: index = 2; break;
      case SDL_BUTTON_X1: index = 3; break;
      case SDL_BUTTON_X2: index = 4; break;
      default: break;
    }
    const bool down = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    ge_mouse_button_event(index, down, down && ge_game_has_focus());
  }
  return true;
}

void ge_mouse_thread() {
  SDL_AddEventWatch(ge_mouse_event_watch, nullptr);
  REXKRNL_INFO("GEMOUSE thread up: SDL event watch");
  for (;;) {  // ~60Hz capture-state poll, like the Windows timer
    rex::audio::SetOutputFocused(ge_game_has_focus());  // Mute in Background
    ge_update_mouse_capture();
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
}
#endif  // _WIN32

void ge_start_mouse_once() {
  static std::atomic<bool> started{false};
  bool expected = false;
  if (started.compare_exchange_strong(expected, true)) {
    std::thread(ge_mouse_thread).detach();
  }
}

// Once per game frame, before anything reads a bind: this frame's state of
// each mouse button (#31). A press the game has not seen yet is shown as down
// for kMouseMinHoldFrames frames even if the button is already up again (a
// longer press follows the button); when the button was
// already shown down from an earlier press, it is shown up for one frame first,
// so each click is a new trigger pull. With no recorded press it follows the
// button as held (raw state, or GetAsyncKeyState if raw input stopped).
void ge_mouse_buttons_tick() {
  if (g_test_mclicks > 0 && ++g_test_mclick_phase >= g_test_mclick_gap) {
    g_test_mclick_phase = 0;
    --g_test_mclicks;
    ge_mouse_button_event(0, true, true);
    ge_mouse_button_event(0, false, false);
  }
  for (; g_test_mburst > 0; --g_test_mburst) {
    ge_mouse_button_event(0, true, true);
    ge_mouse_button_event(0, false, false);
  }
  bool down[kMouseButtons];
  int presses[kMouseButtons];
  {
    std::lock_guard lock(g_mouse_btn_mutex);
    for (int i = 0; i < kMouseButtons; ++i) {
      down[i] = g_mouse_btn_down[i];
      presses[i] = g_mouse_btn_presses[i];
      g_mouse_btn_presses[i] = 0;
    }
  }
  // Clicks on the open watch are menu clicks; don't keep them for afterwards.
  const bool drop = g_watch_open.load(std::memory_order_relaxed);
  // A press that belongs to Windows is not a shot either: the click that brings
  // the window back to the front, one made while another window was in front, and
  // one on the title bar or border (which moves the window). Such a button does
  // nothing until it is let go. The window gets the focus a moment before or
  // after the press is seen, so presses right after it count as that click.
  static uint64_t focus_since = 0;
  static bool ignored[kMouseButtons] = {}, was_held[kMouseButtons] = {};
  const bool testing = g_test_mouse_frames > 0 || g_test_mclicks > 0;
  const uint64_t now_ms = GetTickCount64();
  const bool focused = ge_keys_have_focus();
  if (!focused) focus_since = 0;
  else if (focus_since == 0) focus_since = now_ms;
  const bool settled = testing || (focused && now_ms - focus_since > 150);
  for (int i = 0; i < kMouseButtons; ++i) {
    int& pending = g_mouse_btn_pending[i];
    bool held = down[i] || (GeKeyState(kMouseButtonVk[i]) & 0x8000) != 0;
    if (held && !was_held[i] && !testing &&
        (!settled || (g_test_focus < 0 && g_game_hwnd && ge_window_drag_active(g_game_hwnd))))
      ignored[i] = true;
    was_held[i] = held;
    const bool skip = drop || ignored[i] || !settled;
    if (!held) ignored[i] = false;
    pending = skip ? 0 : std::min(pending + presses[i], 8);
    if (skip) g_mouse_btn_hold[i] = 0;
    if (ignored[i]) held = false;
    if (g_mouse_btn_hold[i] > 0) {  // a short click, still shown down
      --g_mouse_btn_hold[i];
      g_mouse_btn_frame[i] = true;
      g_mouse_btn_seen[i] = true;
    } else if (pending > 0) {
      if (g_mouse_btn_frame[i] && g_mouse_btn_seen[i]) {
        g_mouse_btn_frame[i] = false;  // the up frame between two presses
      } else {
        // Also the case where GetAsyncKeyState showed this press a frame
        // before its event arrived: the same press, no up frame.
        g_mouse_btn_frame[i] = true;
        g_mouse_btn_seen[i] = true;
        g_mouse_btn_hold[i] = kMouseMinHoldFrames - 1;
        --pending;
      }
    } else {
      g_mouse_btn_frame[i] = held;
      g_mouse_btn_seen[i] = held && down[i];
    }
  }
}

// The bind state of a key for this frame: mouse buttons from the tick above,
// everything else as held now.
bool ge_bind_key_held(int vk) {
  const int i = ge_mouse_button_index(vk);
  if (i >= 0) return g_mouse_btn_frame[i];
  return (GeKeyState(vk) & 0x8000) != 0;
}

int ge_take_mouse_dx() { return g_mouse_dx.exchange(0, std::memory_order_relaxed); }
int ge_take_mouse_dy() { return g_mouse_dy.exchange(0, std::memory_order_relaxed); }

#if !defined(_WIN32)
// Steam Deck desktop mode with the game started outside Steam: SDL reads the
// Deck's own controller (28DE:1205), and at the same time Steam's desktop
// layout turns that right stick into a mouse ("joystick mouse"). The look stick
// then turned the camera twice, as a stick and as a mouse (j, 2026-11-29: the
// right stick far too fast after using the trackpad). Started through Steam,
// the game gets Steam's virtual pad and the Deck itself is hidden from SDL, so
// this never applies there. True while the Deck's right stick is off centre
// and for a few frames after: mouse motion then is Steam's copy of the stick.
// Called once a game frame. The trackpad still moves the view whenever the
// stick is at rest (one thumb can't use both).
bool ge_deck_stick_is_mouse() {
  constexpr int kRest = 2500;     // of 32767: above stick noise, below Steam's mouse
  constexpr int kAfterFrames = 6;  // Steam's mouse stops a moment after the stick does
  static int after = 0;
  static bool logged = false;
  bool pushed = false;
  int count = 0;
  if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
    for (int i = 0; i < count; ++i) {
      if (SDL_GetGamepadVendorForID(ids[i]) != 0x28DE || SDL_GetGamepadProductForID(ids[i]) != 0x1205)
        continue;
      SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i]);
      if (!pad) continue;
      const int x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX);
      const int y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY);
      if (x * x + y * y > kRest * kRest) pushed = true;
    }
    SDL_free(ids);
  }
  if (pushed) {
    after = kAfterFrames;
    if (!logged) {
      logged = true;
      REXKRNL_INFO("GEPAD Steam Deck read directly (started outside Steam): mouse motion is "
                   "ignored while the right stick is pushed (Steam's desktop layout mouses it)");
    }
    return true;
  }
  if (after > 0) {
    --after;
    return true;
  }
  return false;
}
#endif
}  // namespace

namespace ge {
// Start the raw-mouse + cursor-capture thread once, at app startup, so capture
// works regardless of whether the guest look hooks have fired yet.
void InitMouseLook() {
  REXKRNL_INFO("GEMOUSE InitMouseLook (enable={})", REXCVAR_GET(ge_mouselook_enable));
  ge_start_mouse_once();
}

// Called by the app when the pause menu opens/closes so mouse motion isn't
// turned into look while the player is in menus (the cursor is needed there).
void SetMouselookSuppressed(bool v) {
  g_mouselook_suppressed.store(v, std::memory_order_relaxed);
  if (v) {  // drop any queued motion so closing the menu doesn't snap the view
    g_mouse_dx.store(0, std::memory_order_relaxed);
    g_mouse_dy.store(0, std::memory_order_relaxed);
  } else {
    g_rebind_capturing.store(false, std::memory_order_relaxed);  // never stick on close
    g_wait_for_key_release.store(true, std::memory_order_relaxed);
  }
  ge_update_mouse_capture();  // release the cursor immediately when the menu opens
}

// Called by the rebind menu while it is waiting for a key. While true, all slot-0
// controller input is swallowed (ge_inject_keyboard) so the bound key can't act.
void SetRebindCapturing(bool v) {
  g_rebind_capturing.store(v, std::memory_order_relaxed);
  // The key just bound (or Esc / a click) must not also act once capture ends.
  if (!v) {
    g_wait_for_key_release.store(true, std::memory_order_relaxed);
    g_wait_for_pad_release = true;
  }
}
// The first controller's buttons while a capture is on (they are kept from the
// game then): B or Start ends it.
bool TestKeyDown(int vk) { return vk >= 0 && vk < 256 && g_test_keys[vk].load(std::memory_order_relaxed); }
uint32_t CapturePadButtons() { return g_capture_pad.load(std::memory_order_relaxed); }
bool GameKeysHaveFocus() { return ge_keys_have_focus(); }

namespace {
std::function<void()> g_pc_settings_opener;
std::function<void(bool)> g_pointer_visible;
}
void SetPcSettingsOpener(std::function<void()> opener) {
  g_pc_settings_opener = std::move(opener);
}
// The app shows or hides the Windows pointer over the game window (the watch
// shows it; elsewhere the game draws its own crosshair or none).
void SetPointerVisibleHandler(std::function<void(bool)> handler) {
  g_pointer_visible = std::move(handler);
}
}  // namespace ge

// The main menu's ACHIEVEMENTS item called XamShowAchievementsUI, a stub here, so
// it did nothing. The item is relabelled PC SETTINGS (Patch-MenuText.ps1) and
// this hook, on the game's one-line wrapper sub_8235D798, opens the PC menu
// instead. The wrapper returns at once, as the real XAM call would.
// Wider field of view. sub_8210D408 sets the current view's projection
// (f1 = ?, f2 = vertical FOV in degrees at player+0x115C, f3 = aspect); only
// the projection builder sub_8210D428 reads it back, so adjusting it here
// cannot compound. The normal 60 degree view gets the full extra; zoomed views
// (sniper, watch) blend back to their own value below 30 degrees, so zoom
// levels are unchanged.
REXCVAR_DEFINE_DOUBLE(ge_fov_extra, 0.0, "Video",
                      "Degrees added to the normal field of view (0 = original)")
    .range(0.0, 30.0);

void ge_fov_set(PPCRegister& f2) {
  // Off (#21): this widens only the fov the game keeps for its crosshair-to-
  // shot and culling maths (player+4444), not the one the picture is drawn with
  // (the viewport's own, passed to the projection in sub_8210DF98), so the view
  // never widened and every off-centre shot landed outside the crosshair. A
  // working FOV must widen both; until then the game keeps its own view, and a
  // value saved in ge.toml does nothing.
  constexpr bool kFovExtraEnabled = false;
  if (!kFovExtraEnabled) return;
  const double extra = REXCVAR_GET(ge_fov_extra);
  if (extra <= 0.0) return;
  const double fov = f2.f64;
  double blend = (fov - 30.0) / 30.0;
  if (blend < 0.0) blend = 0.0;
  if (blend > 1.0) blend = 1.0;
  f2.f64 = fov + extra * blend;
  static std::atomic<int> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 3) {
    REXKRNL_INFO("GEFOV {} -> {}", fov, f2.f64);
  }
}

// The Nintendo-logo joke boot screen draws nothing, so it never flashes up
// before the skip in ge_inject_keyboard moves on to the Rare logo.
bool ge_skip_joke_screen(PPCRegister& /*r3*/) { return true; }

// New saves start with Look Up/Down = Upright (option 3 set) instead of
// following the Xbox profile's Y inversion.
void ge_look_default(PPCRegister& r5) { r5.u64 = 1; }

// Camera Bob (Gameplay; the setting is ge_view_bob). The head update
// sub_820AEB80 (the N64's bheadUpdate) builds the eye's offset (r1+96), look
// (r1+112) and up (r1+80) vectors from
// Bond's walk animation and idle breathing, then hands them on at 0x820AF08C.
// The game's "Camera Roll While Walking" option only straightens the up
// vector, so the eye still bobs and sways. Off, the eye stays at the resting
// height (player+1656, the value it has standing still) looking straight ahead
// with no roll; the offset's x and z stay, as they are what moves Bond.
REXCVAR_DEFINE_BOOL(ge_view_bob, true, "Video",
                    "Camera bob while walking (off = the camera stays level and steady)");

void ge_view_bob_hold(PPCRegister& r1) {
  if (REXCVAR_GET(ge_view_bob)) return;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  const uint32_t player = LD32(base, 0x82F1FAACu);
  if (!player || LD32(base, player + 0x1E0u) != 0) return;  // (dying: the view falls and tilts with Bond)
  const uint32_t sp = r1.u32;
  // Only the height: the walk code (sub_820BC030, sub_820BDAC8) moves Bond by
  // the offset's x and z, so zeroing those stopped him walking.
  STF32(base, sp + 100, LDF32(base, player + 1656));
  STF32(base, sp + 112, 0.0f);
  STF32(base, sp + 116, 0.0f);
  STF32(base, sp + 120, 1.0f);
  STF32(base, sp + 80, 0.0f);
  STF32(base, sp + 84, 1.0f);
  STF32(base, sp + 88, 0.0f);
}

// The save routine's "Saving content. Please don't turn off your console."
// notice is console TCR text; skip showing it. Other notices still show.
// The same routine shows "Note: You are using a cheat. Your score will not be
// saved to the leaderboard." (0x9DA1) on entering mission select with a cheat
// on; there are no leaderboards on PC, so it is skipped too.
bool ge_skip_save_notice(PPCRegister& r3) { return r3.u32 == 0x9DA0u || r3.u32 == 0x9DA1u; }

// Player card (menu 37, draw sub_820FE9E8, update sub_82106358): View Gamercard
// (row 9) and Add To Friends List (row 10) open Xbox LIVE screens that do not
// exist on PC. The draw jumps past them (0x820FF754 -> 0x820FF8D4) and the
// pointer hit test stores "nothing selected" (-1) instead of 9 or 10.
// Shotgun (weapon 15) and automatic shotgun (16): the gun tick sub_820A9090
// runs the shot effect sub_820A2658(hand) through a jump table on the weapon
// that leaves out both shotguns. sub_820A2658 is also what sends the fire
// message to the other players, so they never saw or heard a shotgun fire.
// Call it for them too, at the join point 0x820AA634 where the table's other
// cases continue, but only on the frame the shot is fired: the gun state's
// flash byte (+13) is set then and cleared the next tick (sub_820AAE00). The
// table's own test, byte +12, stays set for the shotguns between shots, and a
// fire message every frame kept the shooter's muzzle flash lit on the other
// players' screens (the message sets that player's flash, +13 = 2, each time).
void ge_shotgun_fire_message(PPCRegister& r14, PPCRegister& r15, PPCRegister& r31) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if ((r15.u32 != 15u && r15.u32 != 16u) || base[r31.u32 + 13u] == 0) return;
  ctx->r3.u64 = r14.u64;
  sub_820A2658(*ctx, base);
}

void ge_card_skip_live_rows() {}
void ge_card_no_live_select(PPCRegister& r11) { r11.u64 = 0xFFFFFFFFFFFFFFFFull; }

void ge_open_pc_settings(PPCRegister& r3) {
  r3.u64 = 0;  // ERROR_SUCCESS
  if (ge::g_pc_settings_opener) ge::g_pc_settings_opener();
}

// ===========================================================================
// Mouse-look: faithful port of the xenia-canary mousehook
// (src/xenia/hid/winkey/hookables/goldeneye.cc, GoldeneyeGame::DoHooks) for the
// GoldenEye_Nov2007_Release build. Runs once per frame from ge_inject_keyboard,
// operating on the local player struct in guest RAM. Writes the game's own
// camera / crosshair / gun fields incrementally so it coexists with the
// controller, recoil, and the tank turret.
// ===========================================================================
namespace {
// RareGameBuildAddrs for GoldenEye_Nov2007_Release (from supported_builds[]).
constexpr uint32_t GE_MENU_XY       = 0x8272B37Cu;  // menu cursor X (Y at +4)
constexpr uint32_t GE_PAUSE_FLAG    = 0x82F1E70Cu;  // non-zero ~= game paused
constexpr uint32_t GE_SETTINGS_PTR  = 0x83088228u;  // -> settings struct pointer
constexpr uint32_t GE_SETTINGS_BITS = 0x298u;       // bitflags offset in struct
constexpr uint32_t GE_PLAYER_PTR    = ge::mp::kPlayerTable;  // -> players[0] (host's Bond)
constexpr uint32_t GE_BONDVIEW_CUR  = 0x82F1FAACu;  // -> currently-controlled view's player
constexpr uint32_t GE_MUSIC_STATE   = 0x83066750u;  // XBLA mission-music state (0..6)
constexpr uint32_t GE_STAGE_MUSIC_ID = 0x8306674Cu; // current stage music-table key
constexpr uint32_t GE_MUSIC_CUES    = 0x83064DF4u;  // three active native music-cue slots
constexpr uint32_t GE_PENDING_STAGE = 0x82423DFCu;  // boss g_MainStageNum
constexpr uint32_t GE_CURRENT_STAGE = 0x82423E00u;  // boss g_StageNum
constexpr uint32_t GE_TITLE_STAGE   = 90u;
constexpr uint32_t GE_OFF_WATCH     = 0x2E8u;       // watch status (!=0 -> input disabled)
constexpr uint32_t GE_OFF_DISABLED  = 0x80u;        // control-disabled flag (cutscene)
constexpr uint32_t GE_OFF_DEAD      = 0x1E0u;       // dead or dying
constexpr uint32_t GE_OFF_MP_MENU   = 0x2044u;      // the match's pause menu is open
constexpr uint32_t GE_OFF_CAM_X     = 0x254u;       // camera yaw
constexpr uint32_t GE_OFF_CAM_Y     = 0x264u;       // camera pitch
constexpr uint32_t GE_OFF_CH_X      = 0x10A8u;      // crosshair X
// Dead, or in the pause menu of a match: the game takes no look input then.
static bool ge_player_not_looking(uint8_t* base, uint32_t player) {
  return LD32(base, player + GE_OFF_DEAD) != 0 || LD32(base, player + GE_OFF_MP_MENU) != 0;
}
constexpr uint32_t GE_OFF_CH_Y      = 0x10ACu;      // crosshair Y
constexpr uint32_t GE_OFF_GUN_X     = 0x10BCu;      // gun X
constexpr uint32_t GE_OFF_GUN_Y     = 0x10C0u;      // gun Y
constexpr uint32_t GE_OFF_AIM_MODE  = 0x22Cu;       // aim-mode (1 = aiming)
constexpr uint32_t GE_OFF_AIM_MULT  = 0x11ACu;      // aim-turn multiplier (slows when zoomed)
constexpr uint32_t GE_OFF_FOV       = 0x115Cu;      // view's vertical FOV in degrees
constexpr uint32_t GE_NET_FLAG      = 0x830CAEA0u;  // byte: !=0 = network MP session
constexpr uint32_t GE_IN_TANK_FLAG  = 0x82F1F8D4u;  // authoritative mounted-state flag
constexpr uint32_t GE_PLAYER_TANK_PROP = 0x82F1F8DCu;
constexpr uint32_t GE_TANK_TURRET_RAD  = 0x82F1F900u;
constexpr uint32_t GE_TANK_TURRET_ACCUM = 0x82F1F904u;
constexpr uint32_t GE_TANK_TURRET_TARGET = 0x82F1F910u;
constexpr uint32_t GE_TANK_TURRET_RECIP = 0x82003C64u; // 1 / (1 - smoothing)
enum GESettingFlag {
  GE_SET_AutoAim   = 0x10,
  GE_SET_LookAhead = 0x80,
};

}  // namespace
namespace ge::music {  // ge_custom_music.cpp
void BeforeStart(PPCContext& ctx, uint8_t* base, uint32_t slot);
void AfterStart(PPCContext& ctx, uint8_t* base, uint32_t slot, uint32_t id);
bool PauseSlot(uint32_t slot, bool pause);
}  // namespace ge::music
namespace {

// The XBLA AI interpreter recognizes opcodes F4/F5, but its handlers only call
// printf. They are the original music_xtrack_play/music_xtrack_stop commands.
// Keep their four-slot timing semantics here, then drive the XBLA mission-music
// state machine (sub_82144C60), which already performs the native XACT lookup,
// Track 2 playback, and Track 1 cross-fades from music.xsb/music.xwb.
struct GEXTrackSlot {
  bool active = false;
  double minimum_seconds = 0.0;
  double total_seconds = 0.0;
};

std::array<GEXTrackSlot, 4> g_xtrack_slots{};
std::chrono::steady_clock::time_point g_xtrack_last_tick =
    std::chrono::steady_clock::now();
bool g_xtrack_had_player = false;
uint32_t g_xtrack_last_music_state = UINT32_MAX;
uint32_t g_xtrack_paused_primary_cue = 0;

bool ge_any_xtrack_slot_active() {
  for (const GEXTrackSlot& slot : g_xtrack_slots) {
    if (slot.total_seconds > 0.0 &&
        (slot.active || slot.minimum_seconds > 0.0)) {
      return true;
    }
  }
  return false;
}

void ge_stop_native_music_cue(PPCContext& ctx, uint8_t* base,
                              uint32_t slot) {
  ctx.r3.u32 = slot;
  sub_82144A80(ctx, base);
}

// IXACTCue vtable layout used by this 2007 XACT build:
//   +0x04 Stop(DWORD), +0x08 GetState(DWORD*), +0x30 Pause(BOOL).
// The game's music slot contains a small wrapper whose first word is the cue.
// Pause preserves the XACT playback cursor, unlike sub_82144A80 (Stop).
bool ge_pause_native_music_cue(PPCContext& source_ctx, uint8_t* base,
                               uint32_t slot, bool pause,
                               uint32_t expected_cue = 0u) {
  const uint32_t wrapper = LD32(base, GE_MUSIC_CUES + slot * 4u);
  if (!wrapper) return false;
  const uint32_t cue = LD32(base, wrapper);
  if (!cue || (expected_cue && cue != expected_cue)) return false;
  if (ge::music::PauseSlot(slot, pause)) return true;  // the player's own file plays there
  const uint32_t vtable = LD32(base, cue);
  const uint32_t pause_method = vtable ? LD32(base, vtable + 0x30u) : 0u;
  if (!pause_method) return false;

  PPCContext ctx = source_ctx;
  ctx.r3.u32 = cue;
  ctx.r4.u32 = pause ? 1u : 0u;
  ctx.ctr.u32 = pause_method;
  REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);
  return ctx.r3.s32 >= 0;
}

void ge_start_stage_primary_cue(PPCContext& ctx, uint8_t* base) {
  // This is the same lookup/play sequence used by sub_82144C60 for a normal
  // 0 -> 1 mission-music transition, kept here because its 2 -> 1 transition
  // assumes the (missing) fade code merely left Track 1 running silently.
  ctx.r3.u32 = LD32(base, GE_STAGE_MUSIC_ID);
  sub_821453C0(ctx, base);
  const uint32_t cue_id = ctx.r3.u32;
  if (static_cast<int32_t>(cue_id) < 0) return;
  ctx.r3.u32 = 0u;
  ctx.r4.u32 = cue_id;
  sub_82144BA8(ctx, base);
}

void ge_start_stage_secondary_cue(PPCContext& ctx, uint8_t* base) {
  ctx.r3.u32 = LD32(base, GE_STAGE_MUSIC_ID);
  // sub_82145518 is the stage-specific X-track lookup used by the native
  // 1 -> 2 and 4 -> 5 transitions. sub_821454C0 is ambience (slot 2), not the
  // elevator cue.
  sub_82145518(ctx, base);
  const uint32_t cue_id = ctx.r3.u32;
  if (static_cast<int32_t>(cue_id) < 0) return;
  ctx.r3.u32 = 1u;
  ctx.r4.u32 = cue_id;
  sub_82144BA8(ctx, base);
}

void ge_set_mission_music_state(PPCContext& source_ctx, uint8_t* base,
                                uint32_t target_state) {
  const uint32_t old_state = LD32(base, GE_MUSIC_STATE);
  if (old_state == target_state) return;

  const bool entering_xtrack =
      (old_state == 1u && target_state == 2u) ||
      (old_state == 4u && target_state == 5u);
  const bool leaving_xtrack =
      (old_state == 2u && target_state == 1u) ||
      (old_state == 5u && target_state == 4u);

  // Preserve the AI/input caller's registers. The native PPC function uses the
  // copied guest context and the real guest stack/memory, just like an ordinary
  // PPC call, and ultimately reaches the game's existing XACT music manager.
  PPCContext call_ctx = source_ctx;
  call_ctx.r3.u32 = target_state;
  sub_82144C60(call_ctx, base);

  if (entering_xtrack) {
    // N64 fades Track 1 to silence without replacing its sequence, then fades
    // that same player back in when Track 2 ends. Pause the XACT cue so its
    // playback cursor survives the elevator visit. Track 2 itself is still
    // created fresh by the native transition on every entry.
    const uint32_t primary_wrapper = LD32(base, GE_MUSIC_CUES);
    const uint32_t primary_cue =
        primary_wrapper ? LD32(base, primary_wrapper) : 0u;
    if (primary_cue && ge_pause_native_music_cue(
                           call_ctx, base, 0u, true, primary_cue)) {
      g_xtrack_paused_primary_cue = primary_cue;
      REXKRNL_INFO("GEXTRACK paused primary cue={:08X}", primary_cue);
    } else {
      // Retain the previous safe behavior if an unexpected cue layout is ever
      // encountered; leaving the elevator will recreate the primary track.
      g_xtrack_paused_primary_cue = 0;
      ge_stop_native_music_cue(call_ctx, base, 0u);
      REXKRNL_ERROR("GEXTRACK could not pause primary cue; using restart fallback");
    }
  } else if (leaving_xtrack) {
    // N64 ends the elevator/X-track here, but resumes the already-loaded main
    // sequence. Stop Track 2 and unpause the exact Track-1 cue saved on entry.
    ge_stop_native_music_cue(call_ctx, base, 1u);
    if (g_xtrack_paused_primary_cue &&
        ge_pause_native_music_cue(call_ctx, base, 0u, false,
                                  g_xtrack_paused_primary_cue)) {
      REXKRNL_INFO("GEXTRACK resumed primary cue={:08X}",
                   g_xtrack_paused_primary_cue);
    } else {
      ge_start_stage_primary_cue(call_ctx, base);
      REXKRNL_ERROR("GEXTRACK could not resume primary cue; used restart fallback");
    }
    g_xtrack_paused_primary_cue = 0;
  }

  g_xtrack_last_music_state = LD32(base, GE_MUSIC_STATE);
  REXKRNL_INFO("GEXTRACK state {} -> {} (native cue slot1={:08X})",
               old_state, LD32(base, GE_MUSIC_STATE),
               LD32(base, GE_MUSIC_CUES + 4u));
}

void ge_refresh_xtrack_state(PPCContext& ctx, uint8_t* base) {
  uint32_t state = LD32(base, GE_MUSIC_STATE);

  // State 6: a death's tune in a match. The game goes back to 1 only while the
  // dead still lie there, their screens red; in co-op a Bond can be up again
  // before that, and the X-tracks (the alarm's, an ending's) then never came
  // for the rest of the mission on that PC. Back to 1 once its Bond is up; an
  // X-track asked for meanwhile waits.
  if (state == 6u && ge::coop::g_net) {
    const uint32_t player = ge_first_view_player(base);
    if (!player || LD32(base, player + GE_OFF_DEAD) != 0u) return;
    PPCContext call_ctx = ctx;
    call_ctx.r3.u32 = 1u;
    sub_82144C60(call_ctx, base);
    state = LD32(base, GE_MUSIC_STATE);
    // Not a restart (below): an X-track that played when he died goes on.
    g_xtrack_last_music_state = state;
    REXKRNL_INFO("GEXTRACK state 6 -> {}: this PC's Bond is up again", state);
  }

  const bool supported_mission_state =
      state == 1u || state == 2u || state == 4u || state == 5u;
  const bool prior_state_was_xtrack =
      g_xtrack_last_music_state == 2u || g_xtrack_last_music_state == 5u;
  const bool state_was_reset_externally =
      prior_state_was_xtrack && (state == 1u || state == 4u);

  // Mission abort/restart can retain a valid player pointer while the native
  // music manager tears down and recreates its cues.  Treat an externally
  // observed X -> normal transition (or any non-mission music state) as the
  // lifecycle boundary it is. Otherwise Control's 255-second slot survives a
  // restart and immediately suppresses the next run's primary level theme.
  if (!supported_mission_state || state_was_reset_externally) {
    if (ge_any_xtrack_slot_active()) {
      g_xtrack_slots = {};
      REXKRNL_INFO("GEXTRACK cleared stale slots at native state {}", state);
    }
    g_xtrack_paused_primary_cue = 0;
    g_xtrack_last_music_state = state;
    return;
  }

  g_xtrack_last_music_state = state;
  const bool wants_xtrack = ge_any_xtrack_slot_active();

  // XBLA states mirror the shipped transition table: 1/4 are normal mission
  // music without/with ambience; 2/5 are their corresponding X-track states.
  if (wants_xtrack) {
    if (state == 1u) ge_set_mission_music_state(ctx, base, 2u);
    else if (state == 4u) ge_set_mission_music_state(ctx, base, 5u);
  } else {
    if (state == 2u) ge_set_mission_music_state(ctx, base, 1u);
    else if (state == 5u) ge_set_mission_music_state(ctx, base, 4u);
  }
}

void ge_xtrack_tick(PPCContext& ctx, uint8_t* base, bool player_active) {
  const auto now = std::chrono::steady_clock::now();
  double elapsed = std::chrono::duration<double>(now - g_xtrack_last_tick).count();
  g_xtrack_last_tick = now;

  if (!player_active) {
    if (g_xtrack_had_player) {
      g_xtrack_slots = {};
      g_xtrack_had_player = false;
    }
    g_xtrack_paused_primary_cue = 0;
    g_xtrack_last_music_state = LD32(base, GE_MUSIC_STATE);
    return;
  }
  g_xtrack_had_player = true;

  // The original uses its simulation ClockTimer, so timers do not advance while
  // paused. Clamp a long host stall as well; loading/alt-tab must not consume an
  // entire minimum-duration window in one input poll.
  if (LD32(base, GE_PAUSE_FLAG) != 0u) elapsed = 0.0;
  if (elapsed > 0.25) elapsed = 0.25;

  if (elapsed > 0.0) {
    for (GEXTrackSlot& slot : g_xtrack_slots) {
      if (!slot.active && slot.minimum_seconds <= 0.0) continue;
      if (slot.minimum_seconds > 0.0) {
        slot.minimum_seconds -= elapsed;
        if (slot.minimum_seconds < 0.0) slot.minimum_seconds = 0.0;
      }
      if (slot.total_seconds > 0.0) {
        slot.total_seconds -= elapsed;
        if (slot.total_seconds <= 0.0) {
          slot.total_seconds = 0.0;
          slot.active = false;
        }
      }
    }
  }

  ge_refresh_xtrack_state(ctx, base);
}

// The leaked XBLA build contains the authentic watch and Mission Select cues in
// music.xwb, but several N64 music-script transitions were never wired into
// this version. Supply those transitions through the game's native XACT music
// manager from the existing once-per-frame hook; no extracted audio is needed.
enum class GENativeRestoredMusic {
  None,
  MissionSelect,
  Watch,
};

GENativeRestoredMusic g_native_restored_music =
    GENativeRestoredMusic::None;
uint32_t g_native_restored_music_slot = UINT32_MAX;

// Values accepted by sub_82144BA8 are the game's logical music indices, not
// raw XACT cue indices. The runtime translation table maps 23 -> XACT 11
// (Mission Select) and 24 -> XACT 32 (watch theme).
constexpr uint32_t GE_LOGICAL_CUE_MISSION_SELECT = 23u;
constexpr uint32_t GE_LOGICAL_CUE_WATCH = 24u;

bool ge_start_native_restored_music(PPCContext& source_ctx, uint8_t* base,
                                    GENativeRestoredMusic kind,
                                    uint32_t slot, uint32_t logical_cue) {
  PPCContext call_ctx = source_ctx;
  call_ctx.r3.u32 = slot;
  call_ctx.r4.u32 = logical_cue;
  sub_82144BA8(call_ctx, base);
  if (LD32(base, GE_MUSIC_CUES + slot * 4u) == 0u) return false;
  g_native_restored_music = kind;
  g_native_restored_music_slot = slot;
  return true;
}

uint32_t ge_find_active_viewport_player(uint8_t* base) { return ge_first_view_player(base); }

uint32_t ge_find_active_player(uint8_t* base) {
  uint32_t player = ge_find_active_viewport_player(base);
  if (!player) player = LD32(base, GE_BONDVIEW_CUR);
  if (!player) player = LD32(base, GE_PLAYER_PTR);
  return player;
}

void ge_missing_music_tick(PPCContext& ctx, uint8_t* base) {
  static bool previous_watch_open = false;
  static bool saw_active_non_title_stage = false;
  static bool title_music_pending = false;
  static uint32_t title_settle_frames = 0;
  static uint32_t watch_saved_music_state = 0;
  static bool watch_stopped_native_tracks = false;
  static uint32_t watch_paused_native_slot = UINT32_MAX;
  static uint32_t watch_paused_native_cue = 0;
  const uint32_t active_viewport_player =
      ge_find_active_viewport_player(base);
  const uint32_t player = ge_find_active_player(base);
  const bool player_active = active_viewport_player != 0;
  const uint32_t music_state = LD32(base, GE_MUSIC_STATE);
  const uint32_t pending_stage = LD32(base, GE_PENDING_STAGE);
  const uint32_t current_stage = LD32(base, GE_CURRENT_STAGE);
  const bool title_requested = current_stage == GE_TITLE_STAGE ||
                               pending_stage == GE_TITLE_STAGE;

  // The outgoing mission's viewport/player pointers can remain valid while
  // stage 90 is loading.  Do not let that stale player keep an elevator
  // X-track timer alive behind Mission Select, where its eventual expiry would
  // restart the previous stage's primary music.
  if (title_requested && ge_any_xtrack_slot_active()) {
    REXKRNL_INFO("GEXTRACK clearing slots for Mission Select transition");
  }
  ge_xtrack_tick(ctx, base, player_active && !title_requested);

  // Some XBLA exits write the boss stage globals directly and never call the
  // N64-style setter. Arm only after an actual player is active in a non-title
  // stage, then observe either current or pending stage becoming title (90).
  // This covers abort, failure, and completion without playing on initial boot.
  if (player_active && current_stage != GE_TITLE_STAGE && !title_requested) {
    saw_active_non_title_stage = true;
  }

  if (saw_active_non_title_stage && title_requested) {
    saw_active_non_title_stage = false;
    title_music_pending = true;
    title_settle_frames = 0;
    REXKRNL_INFO("GEMISSINGMUSIC armed Mission Select cue at stage transition current={} pending={}",
                 current_stage, pending_stage);
  }

  // pending=90 is written while the outgoing level is still current. Starting
  // a cue at that point succeeds, but the subsequent title-stage audio reset
  // destroys it. Wait until stage 90 has been current for a few input ticks so
  // the title audio system has finished resetting its native cue slots.
  if (title_music_pending && current_stage == GE_TITLE_STAGE &&
      ++title_settle_frames >= 3u) {
    title_music_pending = false;
    ge_stop_native_music_cue(ctx, base, 0u);
    ge_stop_native_music_cue(ctx, base, 1u);
    g_native_restored_music = GENativeRestoredMusic::None;
    g_native_restored_music_slot = UINT32_MAX;
    watch_stopped_native_tracks = false;
    watch_paused_native_slot = UINT32_MAX;
    watch_paused_native_cue = 0;
    if (ge_start_native_restored_music(
            ctx, base, GENativeRestoredMusic::MissionSelect, 0u,
            GE_LOGICAL_CUE_MISSION_SELECT)) {
      REXKRNL_INFO("GEMISSINGMUSIC started native XACT Mission Select cue at stage transition current={} pending={}",
                   current_stage, pending_stage);
    } else {
      REXKRNL_ERROR("GEMISSINGMUSIC could not play native Mission Select current={} pending={}",
                    current_stage, pending_stage);
    }
  } else if (!title_requested &&
             (player_active || music_state != 0u) &&
             g_native_restored_music == GENativeRestoredMusic::MissionSelect) {
    // A level's own startup replaces slot 0, so relinquish ownership without
    // stopping the new stage cue.
    g_native_restored_music = GENativeRestoredMusic::None;
    g_native_restored_music_slot = UINT32_MAX;
  }

  const bool watch_open = player && LD32(base, GE_PAUSE_FLAG) != 0u &&
                          LD32(base, player + GE_OFF_WATCH) != 0u;
  if (watch_open == previous_watch_open) return;
  previous_watch_open = watch_open;

  if (watch_open) {
    watch_saved_music_state = music_state;
    const bool xtrack_active = music_state == 2u || music_state == 5u ||
                               ge_any_xtrack_slot_active();
    watch_paused_native_slot = xtrack_active ? 1u : 0u;
    const uint32_t native_wrapper =
        LD32(base, GE_MUSIC_CUES + watch_paused_native_slot * 4u);
    watch_paused_native_cue = native_wrapper ? LD32(base, native_wrapper) : 0u;
    watch_stopped_native_tracks = !ge_pause_native_music_cue(
        ctx, base, watch_paused_native_slot, true, watch_paused_native_cue);
    if (watch_stopped_native_tracks) {
      // Defensive fallback for a missing/invalid cue object. This retains the
      // old behavior rather than allowing level and watch music to overlap.
      ge_stop_native_music_cue(ctx, base, watch_paused_native_slot);
      watch_paused_native_cue = 0;
    }
    g_native_restored_music = GENativeRestoredMusic::None;
    g_native_restored_music_slot = UINT32_MAX;
    const uint32_t watch_slot = watch_paused_native_slot == 0u ? 1u : 0u;
    if (ge_start_native_restored_music(
            ctx, base, GENativeRestoredMusic::Watch, watch_slot,
            GE_LOGICAL_CUE_WATCH)) {
      REXKRNL_INFO("GEWATCHMUSIC paused slot {} cue={:08X}; watch in slot {}",
                   watch_paused_native_slot, watch_paused_native_cue,
                   watch_slot);
    } else {
      REXKRNL_ERROR("GEWATCHMUSIC could not play native watch cue");
    }
  } else {
    const bool had_native_watch =
        g_native_restored_music == GENativeRestoredMusic::Watch;
    if (had_native_watch) {
      ge_stop_native_music_cue(ctx, base, g_native_restored_music_slot);
      g_native_restored_music = GENativeRestoredMusic::None;
      g_native_restored_music_slot = UINT32_MAX;
    }
    if (!title_requested && watch_paused_native_cue &&
        ge_pause_native_music_cue(ctx, base, watch_paused_native_slot, false,
                                  watch_paused_native_cue)) {
      REXKRNL_INFO("GEWATCHMUSIC resumed slot {} cue={:08X}",
                   watch_paused_native_slot, watch_paused_native_cue);
    } else if (watch_stopped_native_tracks && !title_requested) {
      PPCContext restore_ctx = ctx;
      if (watch_saved_music_state == 2u || watch_saved_music_state == 5u ||
          ge_any_xtrack_slot_active()) {
        ge_start_stage_secondary_cue(restore_ctx, base);
        REXKRNL_INFO("GEWATCHMUSIC restored elevator/X-track cue");
      } else {
        ge_start_stage_primary_cue(restore_ctx, base);
        REXKRNL_INFO("GEWATCHMUSIC restored primary level cue");
      }
    }
    watch_stopped_native_tracks = false;
    watch_paused_native_slot = UINT32_MAX;
    watch_paused_native_cue = 0;
  }
}
}  // namespace

// Surface 2's capture scene (stage table, X-track 60 as on the N64) had no
// music: the Xbox music bank has no cue under 60. The recording is there, one
// place too early, under 59, which nothing asks for ("Captured! (surface)";
// it matches the N64's track 60).
extern "C" REX_FUNC(sub_82144BA8) {
  if (ctx.r4.u32 == 60u) ctx.r4.u64 = 59u;
  const uint32_t slot = ctx.r3.u32, id = ctx.r4.u32;
  ge::music::BeforeStart(ctx, base, slot);
  __imp__sub_82144BA8(ctx, base);
  ge::music::AfterStart(ctx, base, slot, id);
}

// AI opcode F4: music_xtrack_play(slot, minimum_seconds, total_seconds).
// The original XBLA block at 0x82135BF0 advances r30 by four bytes and then
// prints an unimplemented-command message. ge_config.toml skips that whole
// block, so this hook performs the cursor update as well as the missing action.
void ge_music_xtrack_play() {
  PPCContext* ctx;
  uint8_t* base;
  getcb(ctx, base);

  const uint32_t command = ctx->r31.u32;
  const int32_t slot_index = static_cast<int8_t>(base[command + 1u]);
  const uint8_t minimum_seconds = base[command + 2u];
  const uint8_t total_seconds = base[command + 3u];
  ctx->r30.u32 += 4u;

  if (slot_index < 0 || slot_index >= static_cast<int32_t>(g_xtrack_slots.size())) {
    REXKRNL_ERROR("GEXTRACK ignored F4 with invalid slot {}", slot_index);
    return;
  }

  GEXTrackSlot& slot = g_xtrack_slots[static_cast<size_t>(slot_index)];
  if (!slot.active) {
    slot.active = true;
    slot.minimum_seconds = static_cast<double>(minimum_seconds);
    slot.total_seconds = static_cast<double>(total_seconds);
    REXKRNL_INFO("GEXTRACK F4 play slot={} minimum={} total={}",
                 slot_index, minimum_seconds, total_seconds);
  }

  ge_refresh_xtrack_state(*ctx, base);
}

// AI opcode F5: music_xtrack_stop(slot). A negative slot means all four slots.
void ge_music_xtrack_stop() {
  PPCContext* ctx;
  uint8_t* base;
  getcb(ctx, base);

  const uint32_t command = ctx->r31.u32;
  const int32_t slot_index = static_cast<int8_t>(base[command + 1u]);
  ctx->r30.u32 += 2u;

  if (slot_index < 0) {
    g_xtrack_slots = {};
    REXKRNL_INFO("GEXTRACK F5 stopped all slots");
  } else if (slot_index < static_cast<int32_t>(g_xtrack_slots.size())) {
    // Match the original semantics: stopping clears the active flag but leaves
    // the minimum-duration timer running before the main track may return.
    g_xtrack_slots[static_cast<size_t>(slot_index)].active = false;
    REXKRNL_INFO("GEXTRACK F5 stop slot={}", slot_index);
  } else {
    REXKRNL_ERROR("GEXTRACK ignored F5 with invalid slot {}", slot_index);
  }

  ge_refresh_xtrack_state(*ctx, base);
}

// Test-only menu pointer from the pipe: "POINTER=x,y" in client pixels of a
// 1280x720 window, used by the menu crosshair instead of the real pointer.
bool g_test_pointer = false;
float g_test_pointer_x = 0.f, g_test_pointer_y = 0.f;

// Menu crosshair range. The game keeps the crosshair inside the menu view (440x330
// units, the 4:3 folder box) every frame (sub_820EC448, x at 0x820EC608, y at
// 0x820EC688). With a mouse it should go anywhere in the window, including over
// the desk beside the folder, so both clamps use the window instead: the
// pointer's own limits mapped into menu units. Without a window (or on a pad)
// the view stays the limit as before.
static bool ge_menu_cursor_limits(float& min_x, float& max_x, float& min_y, float& max_y) {
  HWND hwnd = g_game_hwnd_for_resize();
  RECT rc;
  if (!hwnd || !GetClientRect(hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0) return false;
  const PictureRect box = ge_menu_rect(rc);
  if (box.w < 1.f || box.h < 1.f) return false;
  min_x = 440.f * (0.f - box.x + 0.5f) / box.w;
  max_x = 440.f * (static_cast<float>(rc.right) - box.x - 0.5f) / box.w;
  min_y = 330.f * (0.f - box.y + 0.5f) / box.h;
  max_y = 330.f * (static_cast<float>(rc.bottom) - box.y - 0.5f) / box.h;
  return true;
}

// The mouse-driven menu crosshair (ge_menu_cursor_from_pointer, once a frame).
struct MenuPointer {
  POINT last{-1, -1};                     // pointer as we last left it (-1: not driving)
  float last_x = -1e9f, last_y = -1e9f;   // crosshair as we last left it
  float game_x = -1e9f, game_y = -1e9f;   // where the game last moved it against us
  uint32_t calls = 0, restored_at = 0;    // frames, and the frame of that restore
};
static MenuPointer g_menu_ptr;

// The game jumps the crosshair when a menu opens: put it back where the mouse
// left it, as a Windows pointer would stay. If the game puts it straight back
// to the same spot within a few frames, the mouse is outside the area the game
// allows (for example after the window shrank): that jump is accepted and the
// pointer moves there, so the two never lock up. Only straight away:
// re-entering a menu later jumps to the same spot as last time, and taking that
// as "insisting" moved the crosshair (Help & Options > back > Help & Options).
// Called from the game's own per-frame crosshair clamp too (before the menu is
// drawn), so the jumped crosshair never shows for a frame.
static bool ge_menu_cursor_restore_jump(uint8_t* base) {
  MenuPointer& m = g_menu_ptr;
  if (m.last.x < 0) return false;
  const float cx = LDF32(base, GE_MENU_XY);
  const float cy = LDF32(base, GE_MENU_XY + 4);
  const float jump = std::max(std::fabs(cx - m.last_x), std::fabs(cy - m.last_y));
  const bool game_insists = std::fabs(cx - m.game_x) <= 0.5f && std::fabs(cy - m.game_y) <= 0.5f &&
                            m.calls - m.restored_at <= 3;
  if (jump <= 12.f || game_insists) return false;
  m.game_x = cx;
  m.game_y = cy;
  m.restored_at = m.calls;
  STF32(base, GE_MENU_XY, m.last_x);
  STF32(base, GE_MENU_XY + 4, m.last_y);
  return true;
}

void ge_menu_cursor_clamp_x() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  float lo, hi, y0, y1;
  if (!ge_menu_cursor_limits(lo, hi, y0, y1)) { lo = 2.f; hi = 438.f; }
  float x = LDF32(base, GE_MENU_XY);
  x = std::clamp(x, lo, hi);
  STF32(base, GE_MENU_XY, x);
}

void ge_menu_cursor_clamp_y() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  float x0, x1, lo, hi;
  if (!ge_menu_cursor_limits(x0, x1, lo, hi)) { lo = 2.f; hi = 328.f; }
  float y = LDF32(base, GE_MENU_XY + 4);
  y = std::clamp(y, lo, hi);
  STF32(base, GE_MENU_XY + 4, y);
  if (LD32(base, GE_CURRENT_STAGE) == GE_TITLE_STAGE) ge_menu_cursor_restore_jump(base);
}


// Menu crosshair from the Windows pointer. Menu units are 440x330 (the
// front-end view rectangle 320x240 times 1.375), spread over the menu box
// (ge_menu_rect), so the crosshair sits where the hidden pointer is. When a gamepad (or the game's
// edge limit) nudges the crosshair, the pointer follows it; when a new menu
// jumps it elsewhere, it goes back under the pointer. Returns false when
// the pointer is not confined to the window (unfocused, mouse-look off) or a
// mission is running.
bool ge_menu_cursor_from_pointer(uint8_t* base) {
  g_frontend_menus.store(LD32(base, GE_CURRENT_STAGE) == GE_TITLE_STAGE, std::memory_order_relaxed);
  POINT& last = g_menu_ptr.last;
  float& last_x = g_menu_ptr.last_x;
  float& last_y = g_menu_ptr.last_y;
  // Follow the pointer whenever the game has focus in the front-end menus,
  // whatever state the in-mission mouse capture was left in (after Abort
  // Mission it could stay released, so the crosshair stopped moving).
  HWND hwnd = g_game_hwnd_for_resize();
  const bool test = g_test_pointer;
  if ((!test && (!hwnd || !ge_game_has_focus() || !REXCVAR_GET(ge_mouselook_enable) ||
                 g_mouselook_suppressed.load(std::memory_order_relaxed))) ||
      LD32(base, GE_CURRENT_STAGE) != GE_TITLE_STAGE) {
    last = {-1, -1};  // front-end menus only
    return false;
  }
  {
    static int n = 0;
    if (!test && !g_captured && (n++ % 120) == 0)
      REXKRNL_INFO("GEMENUMOUSE menus without capture: watch_open {} hwnd {}",
                   g_watch_open.load(), (void*)hwnd);
  }
  // Fixed menu space: after a split-screen match the current view is a
  // player's viewport (half the screen or less), not the menu rectangle.
  constexpr float vx = 0.f, vy = 0.f, vw = 440.f, vh = 330.f;
  RECT rc{0, 0, 1280, 720};
  if (!(vw > 1.f && vh > 1.f) ||
      (!test && (!GetClientRect(hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0)))
    return false;
  static int logged = 0;
  if (logged < 3) {
    ++logged;
    REXKRNL_INFO("GEMENUCURSOR view {}x{} at {},{} client {}x{}", vw, vh, vx, vy, rc.right,
                 rc.bottom);
  }
  const float cx = LDF32(base, GE_MENU_XY);
  const float cy = LDF32(base, GE_MENU_XY + 4);
  POINT pt;
  if (test) {
    pt = {static_cast<LONG>(g_test_pointer_x), static_cast<LONG>(g_test_pointer_y)};
  } else {
    if (!GetCursorPos(&pt)) return false;
    ScreenToClient(hwnd, &pt);
    // Leave the pointer alone while it is outside the picture or the window is
    // being moved: pulling it onto the crosshair then dragged the window down
    // with it (a click on the title bar starts a move).
    if (ge_window_drag_active(hwnd) || pt.x < 0 || pt.y < 0 || pt.x >= rc.right ||
        pt.y >= rc.bottom)
      return true;
  }
  const float jump = std::max(std::fabs(cx - last_x), std::fabs(cy - last_y));
  ++g_menu_ptr.calls;
  if (ge_menu_cursor_restore_jump(base)) return true;
  if (last.x < 0 || jump > 0.5f) {
    // Put the pointer on the crosshair.
    const PictureRect pic = ge_menu_rect(rc);
    POINT to{static_cast<LONG>(pic.x + (cx - vx) / vw * pic.w),
             static_cast<LONG>(pic.y + (cy - vy) / vh * pic.h)};
    to.x = std::clamp<LONG>(to.x, 0, rc.right - 1);
    to.y = std::clamp<LONG>(to.y, 0, rc.bottom - 1);
    if (test) {
      g_test_pointer_x = static_cast<float>(to.x);
      g_test_pointer_y = static_cast<float>(to.y);
    } else {
      POINT screen = to;
      ClientToScreen(hwnd, &screen);
      SetCursorPos(screen.x, screen.y);
    }
    last = to;
    last_x = cx;
    last_y = cy;
    return true;
  }
  if (pt.x == last.x && pt.y == last.y) return true;
  last = pt;
  const PictureRect pic = ge_menu_rect(rc);
  last_x = vx + vw * (static_cast<float>(pt.x) + 0.5f - pic.x) / pic.w;
  last_y = vy + vh * (static_cast<float>(pt.y) + 0.5f - pic.y) / pic.h;
  STF32(base, GE_MENU_XY, last_x);
  STF32(base, GE_MENU_XY + 4, last_y);
  return true;
}

namespace ge::coop { bool SpectateMouse(float dx, float dy); }  // ge_coop_spectate.cpp
void ge_mouse_camera(uint8_t* base) {
  // Persistent state (= GoldeneyeGame member vars in xenia).
  static uint32_t prev_pause = 0, prev_disabled = 0, prev_aim_mode = 0;

  const float sensitivity = static_cast<float>(REXCVAR_GET(ge_mouse_sens));
  const float menu_sensitivity = static_cast<float>(REXCVAR_GET(ge_menu_sensitivity));
  const bool invert_x = REXCVAR_GET(ge_invert_x);
  const bool invert_y = REXCVAR_GET(ge_invert_y);
  const bool disable_autoaim = REXCVAR_GET(ge_disable_autoaim);
  ++g_mouse_turn_age;

  // Consume this frame's raw mouse delta once; used for both menu and camera.
  float mdx = static_cast<float>(ge_take_mouse_dx());
  float mdy = static_cast<float>(ge_take_mouse_dy());
#if !defined(_WIN32)
  if (ge_deck_stick_is_mouse()) mdx = mdy = 0.f;  // Steam's mouse copy of the Deck's stick
#endif

  // Move the menu selection crosshair (the game's own menus read these). While
  // the (hidden) Windows pointer is confined to the window, the crosshair sits
  // where that pointer is, so it moves with the Windows pointer speed and
  // acceleration. Otherwise raw deltas nudge it as before.
  if (!ge_menu_cursor_from_pointer(base)) {
    float menuX = LDF32(base, GE_MENU_XY);
    float menuY = LDF32(base, GE_MENU_XY + 4);
    menuX += (mdx / 5.f) * menu_sensitivity;
    menuY += (mdy / 5.f) * menu_sensitivity;
    STF32(base, GE_MENU_XY, menuX);
    STF32(base, GE_MENU_XY + 4, menuY);
  }

  // Online co-op spectating: the mouse turns the camera behind a teammate and
  // the free camera (ge_coop_spectate.cpp).
  if (base[0x830CAEA0u] != 0 && ge::coop::SpectateMouse(mdx * sensitivity, (invert_y ? -mdy : mdy) * sensitivity))
    return;

  // Target the LOCAL player. Online uses Xbox System Link, where each console
  // controls its OWN Bond at a session-global index (host = players[0], clients =
  // players[1..3]). players[0] (GE_PLAYER_PTR) is therefore only the local player
  // on the host -- using it made mouse-look host-only. GE_BONDVIEW_CUR points at
  // the view the local console is actually driving, so it resolves to this
  // console's player in online play and to players[0] in single-player/the host.
  // Target the LOCAL player = the one with this console's first view
  // (ge_first_view_player). This is stable every frame and resolves to
  // players[0] on the host, players[1] on a joiner, etc., automatically.
  // (The old GE_BONDVIEW_CUR target flipped between local/remote each frame
  // because the bondview CONTROL loop cycles it across all players -- that was
  // the online jitter.)
  uint32_t player = ge_first_view_player(base);
  if (!player) player = LD32(base, GE_BONDVIEW_CUR);  // fallback (menus/boot)
  if (!player) player = LD32(base, GE_PLAYER_PTR);
  if (!player) return;

  const uint32_t game_pause_flag = LD32(base, GE_PAUSE_FLAG);

  // control-disabled (cutscene); fall back to watch-status (watch up/down).
  uint32_t game_control_disabled = LD32(base, player + GE_OFF_DISABLED);
  if (game_control_disabled == 0)
    game_control_disabled = LD32(base, player + GE_OFF_WATCH);

  // The mouse was the last thing used to look around: Look Ahead waits
  // (ge_pad_look_hold_pitch) until the controller's sticks are used again. The
  // option itself is left alone; it used to be cleared here, for good, also for
  // a controller player who only had Mouse Look on.
  if (mdx != 0.f || mdy != 0.f) g_mouse_steers = true;
  else if (g_pad_stick_used) g_mouse_steers = false;

  // Auto-aim is switched off (only with ge_disable_autoaim) when
  // the pause/control state changes -- xenia's exact behaviour. (Doing it
  // every frame oscillated against the game's per-frame auto-aim in
  // multiplayer and caused the camera jitter.) Auto-aim used to be cleared here
  // by default, so turning Auto-Aim on in the options or the watch was undone
  // at the next pause and did nothing.
  if (game_pause_flag != prev_pause || game_control_disabled != prev_disabled) {
    const uint32_t sp = LD32(base, GE_SETTINGS_PTR);
    if (sp) {
      const uint32_t sva = sp + GE_SETTINGS_BITS;
      uint32_t settings = LD32(base, sva);
      if (disable_autoaim && (settings & GE_SET_AutoAim))
        settings &= ~(uint32_t)GE_SET_AutoAim;
      ST32(base, sva, settings);
    }
    prev_pause = game_pause_flag;
    prev_disabled = game_control_disabled;
  }

  // A new stage: no mouse look until the player first has control. Mouse motion
  // queued while the level loads (the game thread is stuck, the raw-mouse
  // thread keeps adding) otherwise turns Bond in the frame between his spawn
  // facing being set and the intro locking the controls; the intro's pan is
  // built around that facing, so it swung through Dam's cliffs. Control means
  // the intro has ended (disabled -> enabled) or, with no intro (multiplayer),
  // 60 frames of play (frames, not time: the load itself can take seconds).
  static uint32_t look_stage = 0;
  static bool look_held = false, look_saw_intro = false;
  static int look_free_frames = 0;
  const uint32_t stage_now = LD32(base, GE_CURRENT_STAGE);
  if (stage_now != look_stage) {
    look_stage = stage_now;
    look_held = true;
    look_saw_intro = false;
    look_free_frames = 0;
  }
  if (look_held) {
    if (game_control_disabled) {
      look_saw_intro = true;
    } else if (look_saw_intro || ++look_free_frames > 60) {
      look_held = false;
    }
    if (look_held) return;
  }

  if (game_control_disabled || ge_player_not_looking(base, player)) return;

  // The ordinary camera yaw is rebuilt from the tank body + turret every
  // simulation tick, so writing player->vv_theta (the on-foot mouse path)
  // cannot turn the tank horizontally. Shift both the native turret target and
  // its smoothed current value by the same mouse delta instead. This preserves
  // the game's steering, collision rollback, controller input, and interpolation
  // while making mouse-X act on the same turret state that native tank controls
  // ultimately drive. The accumulator uses the reciprocal constant from this
  // exact XBLA build rather than assuming the N64 smoothing rate.
  const bool in_tank = LD32(base, GE_IN_TANK_FLAG) == 1u &&
                       LD32(base, GE_PLAYER_TANK_PROP) != 0u;
  float look_mdx = mdx;
  if (in_tank && mdx != 0.f) {
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kTau = 2.f * kPi;
    const float delta_rad =
        (invert_x ? -1.f : 1.f) * (mdx / 10.f) * sensitivity *
        (kPi / 180.f);
    auto wrap_tau = [kTau](float angle) {
      angle = std::fmod(angle, kTau);
      if (angle < 0.f) angle += kTau;
      return angle;
    };

    const float target =
        wrap_tau(LDF32(base, GE_TANK_TURRET_TARGET) + delta_rad);
    const float current =
        wrap_tau(LDF32(base, GE_TANK_TURRET_RAD) + delta_rad);
    STF32(base, GE_TANK_TURRET_TARGET, target);
    STF32(base, GE_TANK_TURRET_RAD, current);
    STF32(base, GE_TANK_TURRET_ACCUM,
          current * LDF32(base, GE_TANK_TURRET_RECIP));
    look_mdx = 0.f;  // do not also write the transient on-foot camera yaw
  }

  const uint32_t aim_mode = LD32(base, player + GE_OFF_AIM_MODE);
  // #21: who is aiming this time, the mouse or the controller's look stick.
  // Only mouse aim pins the crosshair to the middle (#61); with the stick the
  // game's own precise aim runs (the crosshair moves, the view turns near the
  // screen edge, as on the Xbox 360).
  static bool mouse_aim = false;
  if (aim_mode != prev_aim_mode) {
    mouse_aim = false;
    if (aim_mode != 0) {  // entering aim mode -> reset gun position
      STF32(base, player + GE_OFF_GUN_X, 0.f);
      STF32(base, player + GE_OFF_GUN_Y, 0.f);
    }
    // Always reset crosshair on enter/exit (else non-aim fires toward it).
    STF32(base, player + GE_OFF_CH_X, 0.f);
    STF32(base, player + GE_OFF_CH_Y, 0.f);
    prev_aim_mode = aim_mode;
  }

  if (aim_mode == 1) {
    // Precise aim turns slower (ge_aim_sens), and slower again the further
    // the weapon zooms in: the view's vertical FOV (player+0x115C) against the
    // normal 60 degrees, as tan(fov/2) / tan(30), so a notch of mouse moves
    // the aim the same distance on screen at every zoom level.
    float aim_sens = sensitivity * static_cast<float>(REXCVAR_GET(ge_aim_sens));
    if (REXCVAR_GET(ge_aim_zoom_scaling)) {
      const float fov = LDF32(base, player + GE_OFF_FOV);
      if (fov > 0.5f && fov < 60.f) {
        constexpr float kDegToRad = 3.14159265358979323846f / 180.f;
        aim_sens *= std::tan(fov * 0.5f * kDegToRad) / std::tan(30.f * kDegToRad);
      }
    }
    // #61: DIRECT 1:1 mouse aim. The old Xenia crosshair-travel mechanic moved a
    // free crosshair and only turned the camera past a threshold; the game's
    // native aim-mode auto-centering then sprang the crosshair/view back to the
    // screen centre the instant the mouse stopped (the "snaps to middle" bug).
    // Instead drive the camera straight from the mouse (same feel as hip-fire /
    // v1.2.2) and hold the crosshair + gun centred, so there is nothing for the
    // game to spring back to.
    if (look_mdx != 0.f || mdy != 0.f) {
      mouse_aim = true;
      float camX = LDF32(base, player + GE_OFF_CAM_X);
      float camY = LDF32(base, player + GE_OFF_CAM_Y);
      camX += (invert_x ? -1.f : 1.f) * (look_mdx / 10.f) * aim_sens;
      camY -= (invert_y ? -1.f : 1.f) * (mdy / 10.f) * aim_sens;
      STF32(base, player + GE_OFF_CAM_X, camX);
      STF32(base, player + GE_OFF_CAM_Y, camY);
    }
    // The slot-0 pad's right stick (RX +8, RY +10, s16 BE) past the game's
    // own deadzone hands the aim back to the controller.
    constexpr uint32_t kPad0 = 0x830C8B9Cu;  // GE_PAD0
    const int rx = static_cast<int16_t>(LD16(base, kPad0 + 8));
    const int ry = static_cast<int16_t>(LD16(base, kPad0 + 10));
    if (std::abs(rx) > 6000 || std::abs(ry) > 6000) mouse_aim = false;
    if (mouse_aim) {
      STF32(base, player + GE_OFF_CH_X, 0.f);
      STF32(base, player + GE_OFF_CH_Y, 0.f);
      STF32(base, player + GE_OFF_GUN_X, 0.f);
      STF32(base, player + GE_OFF_GUN_Y, 0.f);
    }
  } else {
    // #10: with the game's Auto-Aim on, the game itself moves the gun and the
    // crosshair onto the target, and shots go where the crosshair is. Our sway
    // and recentring below pulled them back every frame, so the gun swung
    // toward a guard but the crosshair stayed short of him and the shot missed.
    // With Auto-Aim on, the mouse only turns the camera here.
    const uint32_t settings_ptr = LD32(base, GE_SETTINGS_PTR);
    if (settings_ptr && (LD32(base, settings_ptr + GE_SETTINGS_BITS) & GE_SET_AutoAim)) {
      if (look_mdx != 0.f || mdy != 0.f) {
        float camX = LDF32(base, player + GE_OFF_CAM_X);
        float camY = LDF32(base, player + GE_OFF_CAM_Y);
        const float turn_x = (invert_x ? -1.f : 1.f) * (look_mdx / 10.f) * sensitivity;
        const float turn_y = -(invert_y ? -1.f : 1.f) * (mdy / 10.f) * sensitivity;
        STF32(base, player + GE_OFF_CAM_X, camX + turn_x);
        STF32(base, player + GE_OFF_CAM_Y, camY + turn_y);
        ge_mouse_turn_add(player, turn_x, turn_y);
      }
      return;
    }
    // Not aiming: the mouse turns the camera. The gun and the aim point are
    // the game's own: it eases them toward the sway point ge_gun_sway_target
    // makes from this turn (issue #46), and back to the centre when the mouse
    // stops, as with the look stick. (This used to add its own small sway to
    // the gun here and pull it back 0.0125 a frame, while the game pulled it
    // back too, so the sway was tiny and snapped back.)
    if (look_mdx != 0.f || mdy != 0.f) {
      const float camX = LDF32(base, player + GE_OFF_CAM_X);
      const float camY = LDF32(base, player + GE_OFF_CAM_Y);
      const float turn_x = (invert_x ? -1.f : 1.f) * (look_mdx / 10.f) * sensitivity;
      const float turn_y = -(invert_y ? -1.f : 1.f) * (mdy / 10.f) * sensitivity;
      STF32(base, player + GE_OFF_CAM_X, camX + turn_x);
      STF32(base, player + GE_OFF_CAM_Y, camY + turn_y);
      ge_mouse_turn_add(player, turn_x, turn_y);
    }
  }
}

// ---------------------------------------------------------------------------
// Modern stick look (issue #20, off by default). The game's own right-stick
// look has a large deadzone and turns with an acceleration ramp, and in aim
// mode the stick moves the crosshair, which springs back to the middle when
// the stick is let go. With ge_pad_modern_look the look stick turns the camera
// directly instead, at a speed in proportion to how far it is pushed (after a
// small adjustable deadzone), as mouse-look does.
//
// It works inside the game's per-player camera routine sub_820B99E8, which the
// game runs for each player with that player's own two sticks (N64 units,
// -80..80), so every pad in split-screen gets it independently, with that
// player's own Look Up/Down setting. At 0x820B9BFC the look stick (after the
// control style's swap: style 2 is southpaw) is at r1+548 / r1+556 and in
// f0 / f11; we read it, zero it so the game's own look does nothing, and turn
// that player's yaw/pitch (player+0x254 / +0x264, degrees, as mouse-look
// writes them). Control styles 1 and 3 turn and look up/down with the move
// stick instead, so they keep the game's own handling, as does the tank.
// ---------------------------------------------------------------------------
REXCVAR_DEFINE_BOOL(ge_pad_modern_look, false, "Input",
                    "Controller: the look stick turns the camera directly and linearly "
                    "(no acceleration, no spring back, own deadzone)");
REXCVAR_DEFINE_DOUBLE(ge_pad_look_sens, 1.0, "Input",
                      "Controller look speed with modern stick look (1 = 210 degrees a second "
                      "at full tilt)")
    .range(0.1, 4.0);
REXCVAR_DEFINE_DOUBLE(ge_pad_look_sens_y, 0.7, "Input",
                      "Controller look up/down speed, as a share of the left/right speed")
    .range(0.1, 2.0);
REXCVAR_DEFINE_DOUBLE(ge_pad_aim_sens, 0.5, "Input",
                      "Controller look speed while holding precise aim (share of the look speed)")
    .range(0.1, 2.0);
REXCVAR_DEFINE_DOUBLE(ge_pad_deadzone, 0.12, "Input",
                      "Controller look stick inner deadzone (share of full tilt)")
    .range(0.0, 0.6);
REXCVAR_DEFINE_DOUBLE(ge_pad_outer_deadzone, 0.05, "Input",
                      "Controller look stick outer deadzone: this much short of full tilt "
                      "already counts as full speed")
    .range(0.0, 0.4);
REXCVAR_DEFINE_DOUBLE(ge_pad_look_curve, 1.0, "Input",
                      "Controller look response: 1 = linear, higher = finer near the centre")
    .range(1.0, 3.0);
REXCVAR_DEFINE_BOOL(ge_debug_pad_look, false, "Debug",
                    "Test-only: log the look stick values the camera routine gets");
REXCVAR_DEFINE_DOUBLE(ge_deck_aim_scale, 0.9, "Input",
                      "Steam Deck only: look stick sensitivity while holding precise aim, as a share of "
                      "the usual (its short right stick felt too quick there); full tilt still reaches "
                      "the screen edge; 1 = as on a PC pad")
    .range(0.3, 1.5);

namespace ge { bool RunningUnderWine(); }  // ge_native_gpu.cpp
// A Steam Deck (LCD "Jupiter" or OLED "Galileo"): the board's DMI names, read
// directly on Linux or through Wine's Z: drive under Proton; Steam's own
// SteamDeck=1 as a fallback.
bool ge_on_steam_deck() {
  static const bool deck = [] {
    auto read = [](const char* path) {
      std::string s;
      if (FILE* f = std::fopen(path, "rb")) {
        char buf[64] = {};
        s.assign(buf, std::fread(buf, 1, sizeof(buf) - 1, f));
        std::fclose(f);
      }
      while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
      return s;
    };
#if defined(_WIN32)
    const char* dir = ge::RunningUnderWine() ? "Z:\\sys\\class\\dmi\\id\\" : nullptr;
#else
    const char* dir = "/sys/class/dmi/id/";
#endif
    bool found = false;
    if (dir) {
      const std::string vendor = read((std::string(dir) + "board_vendor").c_str());
      const std::string board = read((std::string(dir) + "board_name").c_str());
      found = vendor == "Valve" && (board == "Jupiter" || board == "Galileo");
    }
    if (!found) {
      const char* env = std::getenv("SteamDeck");
      found = env && std::string(env) == "1";
    }
    if (found) REXKRNL_INFO("GEPAD Steam Deck: precise aim with the look stick at {:.2f}x", REXCVAR_GET(ge_deck_aim_scale));
    return found;
  }();
  return deck;
}

namespace {
int g_pad_look_style = 0;  // the current player's control style (ge_pad_look_style)
bool g_pad_look_on = false;  // modern look drives the current player's camera this update
// The game's look stick at full tilt, in the units the camera routine gets.
constexpr float kPadStickMax = 80.0f;
constexpr float kPadYawPerSec = 210.f;  // degrees a second at full tilt, sens 1 (the game's own top speed)
constexpr float kPadTickSec = 1.f / 60.f;  // one tick of the game's clock
}  // namespace

void ge_pad_look_style(PPCRegister& r3) { g_pad_look_style = r3.s32; }

void ge_pad_look(PPCRegister& r1, PPCRegister& r18, PPCRegister& f0, PPCRegister& f11) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  const uint32_t ax = r1.u32 + 548u, ay = r1.u32 + 556u;
  const float sx = LDF32(base, ax), sy = LDF32(base, ay);
  if (REXCVAR_GET(ge_debug_pad_look)) {
    const float mx = LDF32(base, r1.u32 + 580u), my = LDF32(base, r1.u32 + 588u);
    static int n = 0, logged = 0;
    const uint32_t p = LD32(base, GE_BONDVIEW_CUR);
    if ((n++ % 6) == 0 && logged++ < 3000)
      REXKRNL_INFO("GEPADLOOK player {} style {} r18 {} look {:.3f} {:.3f} move {:.3f} {:.3f} "
                   "yaw {:.3f} pitch {:.3f} aim {} crosshair {:.3f} {:.3f}",
                   LD32(base, 0x82F1FC70u), g_pad_look_style, r18.u32, sx, sy, mx, my,
                   p ? LDF32(base, p + GE_OFF_CAM_X) : 0.f, p ? LDF32(base, p + GE_OFF_CAM_Y) : 0.f,
                   p ? LD32(base, p + GE_OFF_AIM_MODE) : 0u, p ? LDF32(base, p + GE_OFF_CH_X) : 0.f,
                   p ? LDF32(base, p + GE_OFF_CH_Y) : 0.f);
  }
  g_pad_look_on = false;
  if (!REXCVAR_GET(ge_pad_modern_look)) {
    // The game's own look: on a Steam Deck, precise aim gets a gentler stick.
    // The game places the aim crosshair by how far the stick is pushed, so the
    // scale eases off toward full tilt, which still reaches the screen edge.
    const uint32_t player = LD32(base, GE_BONDVIEW_CUR);
    if (player && g_pad_look_style != 1 && g_pad_look_style != 3 && ge_on_steam_deck() &&
        LD32(base, player + GE_OFF_AIM_MODE) == 1u) {
      const double k = REXCVAR_GET(ge_deck_aim_scale);
      const double tilt = std::min(1.0, std::sqrt(double(sx) * sx + double(sy) * sy) / kPadStickMax);
      const double f = k + (1.0 - k) * tilt;
      STF32(base, ax, static_cast<float>(sx * f));
      STF32(base, ay, static_cast<float>(sy * f));
      f0.f64 *= f;
      f11.f64 *= f;
    }
    return;
  }
  if (g_pad_look_style == 1 || g_pad_look_style == 3) return;
  const uint32_t player = LD32(base, GE_BONDVIEW_CUR);
  if (!player) return;
  if (LD32(base, GE_IN_TANK_FLAG) == 1u && LD32(base, GE_PLAYER_TANK_PROP) != 0u) return;
  g_pad_look_on = true;

  // The game's own look gets nothing from the stick from here on (both paths
  // to 0x820B9BFC have already loaded the pair into f0 / f11 too).
  STF32(base, ax, 0.f);
  STF32(base, ay, 0.f);
  f0.f64 = 0.0;
  f11.f64 = 0.0;
  if (LD32(base, player + GE_OFF_DISABLED) || LD32(base, player + GE_OFF_WATCH)) return;
  if (ge_player_not_looking(base, player)) return;

  // Radial deadzone: inside it nothing, then 0..1 from its edge to the outer
  // edge, shaped by the response curve (1 = linear).
  float x = sx / kPadStickMax, y = sy / kPadStickMax;
  const float mag = std::sqrt(x * x + y * y);
  const float inner = static_cast<float>(REXCVAR_GET(ge_pad_deadzone));
  const float outer = std::max(inner + 0.01f, 1.f - static_cast<float>(REXCVAR_GET(ge_pad_outer_deadzone)));
  const uint32_t aim_mode = LD32(base, player + GE_OFF_AIM_MODE);
  if (mag > inner) {
    float t = (std::min(mag, outer) - inner) / (outer - inner);
    t = std::pow(t, static_cast<float>(REXCVAR_GET(ge_pad_look_curve)));
    x = x / mag * t;
    y = y / mag * t;
    // The ticks this frame covers (2 at 30 fps), as the game's own look counts
    // them; a fixed 1/60 s turned at half speed there.
    const int32_t ticks = std::clamp(static_cast<int32_t>(LD32(base, 0x82F1E710u)), 0, 8);
    float speed = kPadYawPerSec * kPadTickSec * static_cast<float>(ticks) *
                  static_cast<float>(REXCVAR_GET(ge_pad_look_sens));
    if (aim_mode == 1) {
      // Precise aim: slower, and slower again the further the weapon zooms
      // (the same rule as the mouse, ge_aim_zoom_scaling).
      speed *= static_cast<float>(REXCVAR_GET(ge_pad_aim_sens));
      if (ge_on_steam_deck()) speed *= static_cast<float>(REXCVAR_GET(ge_deck_aim_scale));
      if (REXCVAR_GET(ge_aim_zoom_scaling)) {
        const float fov = LDF32(base, player + GE_OFF_FOV);
        if (fov > 0.5f && fov < 60.f) {
          constexpr float kDegToRad = 3.14159265358979323846f / 180.f;
          speed *= std::tan(fov * 0.5f * kDegToRad) / std::tan(30.f * kDegToRad);
        }
      }
    }
    // The game's Look Up/Down option still decides up/down: r18 is 0 for
    // Upright, where the game's own look raises the pitch with the stick up.
    const float invert = r18.u32 == 0 ? 1.f : -1.f;
    STF32(base, player + GE_OFF_CAM_X, LDF32(base, player + GE_OFF_CAM_X) + x * speed);
    const float pitch = LDF32(base, player + GE_OFF_CAM_Y) +
                        invert * y * speed * static_cast<float>(REXCVAR_GET(ge_pad_look_sens_y));
    STF32(base, player + GE_OFF_CAM_Y, std::clamp(pitch, -90.f, 90.f));  // the game's own limits
  }
  // Aim mode: the camera turns and the crosshair stays in the middle, so there
  // is nothing to spring back.
  if (aim_mode == 1) {
    STF32(base, player + GE_OFF_CH_X, 0.f);
    STF32(base, player + GE_OFF_CH_Y, 0.f);
    STF32(base, player + GE_OFF_GUN_X, 0.f);
    STF32(base, player + GE_OFF_GUN_Y, 0.f);
  }
}

// Later in the same update (0x820BB488, r11 = the player): the game's
// re-levelling flag. It is set when the game sees no look input, and then eases
// the pitch back toward level; with modern look the game never sees the look
// stick, so the view sprang back each time the stick was let go. Keep it off:
// the pitch stays where the player put it.
//
// Same for the mouse: Look Ahead levels the view while walking, which would
// pull against the mouse, so it waits while the mouse is what steers.
void ge_pad_look_hold_pitch(PPCRegister& r11) {
  if (!g_pad_look_on && !(g_mouse_steers && REXCVAR_GET(ge_mouselook_enable))) return;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  const uint32_t player = LD32(base, GE_BONDVIEW_CUR);
  if (!g_pad_look_on) {
    const uint32_t sp = LD32(base, GE_SETTINGS_PTR);
    if (!sp || !(LD32(base, sp + GE_SETTINGS_BITS) & GE_SET_LookAhead) || player != ge_first_view_player(base)) return;
  }
  if (player && player == r11.u32) ST32(base, player + 524u, 0);
}

// Weapon Sway off (issue #26, ge_gun_sway). Not aiming, the end of the same
// update hands sub_820A47D8 a point for the aim point (player+4264, where shots
// go) and the gun (+4284) to drift toward: the player's turn speed (+600 left/
// right, +620 up/down, from the look stick) scaled, unless Auto-Aim has locked
// on. Shots then went off the centre of the screen while turning. At 0x820BBB98
// (the call on the not-locked path) the point is put back to the centre, so
// the aim point and gun stay centred; Auto-Aim's own path and aim mode are left
// alone.
//
// Weapon Sway on, mouse (issue #46): the mouse's turn since the last call
// (ge_mouse_camera, degrees) is turned into a turn speed a tick and added to
// the point the same way the stick's is, so the gun swings out while the mouse
// turns and the game eases it back when it stops: the mouse gives the point
// the stick would give for the same turn speed, up to the stick's full tilt.
void ge_gun_sway_target(PPCRegister& f1, PPCRegister& f2) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  const uint32_t player = LD32(base, GE_BONDVIEW_CUR);
  const int32_t ticks = static_cast<int32_t>(LD32(base, 0x82F1E710u));  // ticks this frame
  const bool debug = REXCVAR_GET(ge_debug_sway);
  const double pad_x = f1.f64, pad_y = f2.f64;
  float mouse_yaw = 0.f, mouse_pitch = 0.f;
  // A frame with no game tick (frame rates above 60) eases nothing: keep the
  // mouse's turn for the next frame that has one.
  if (player && player == g_mouse_turn_player && ticks > 0) {
    if (g_mouse_turn_age <= 8) {
      mouse_yaw = g_mouse_turn_yaw;
      mouse_pitch = g_mouse_turn_pitch;
    }
    g_mouse_turn_yaw = g_mouse_turn_pitch = 0.f;
    g_mouse_turn_age = 0;
  }
  if (!REXCVAR_GET(ge_gun_sway)) {
    f1.f64 = 0.0;
    f2.f64 = 0.0;
  } else if (mouse_yaw != 0.f || mouse_pitch != 0.f) {
    // Measured with the stick (ge_debug_sway, 2026-12-11): full tilt turns
    // 3.5 degrees a tick either way and makes the point 0.3 (left/right) and
    // -0.1 (up/down; looking up makes it negative); part tilt is in proportion.
    constexpr float kMouseSwayYaw = 0.3f / 3.5f, kMouseSwayPitch = -0.1f / 3.5f;
    constexpr float kMouseSwayMaxX = 0.3f, kMouseSwayMaxY = 0.1f;
    const float per_tick = 1.f / static_cast<float>(ticks);
    const float x = std::clamp(static_cast<float>(pad_x) + kMouseSwayYaw * mouse_yaw * per_tick,
                               -kMouseSwayMaxX, kMouseSwayMaxX);
    const float y = std::clamp(static_cast<float>(pad_y) + kMouseSwayPitch * mouse_pitch * per_tick,
                               -kMouseSwayMaxY, kMouseSwayMaxY);
    f1.f64 = x;
    f2.f64 = y;
  }
  if (debug && player) {
    REXKRNL_INFO("[sway] ticks {} turn600 {:.4f} turn620 {:.4f} pad {:.4f} {:.4f} mouse {:.3f} {:.3f} "
                 "target {:.4f} {:.4f} gun {:.4f} {:.4f} ch {:.4f} {:.4f} yaw {:.3f} pitch {:.3f}",
                 ticks, LDF32(base, player + 600u), LDF32(base, player + 620u), pad_x, pad_y, mouse_yaw,
                 mouse_pitch, f1.f64, f2.f64, LDF32(base, player + GE_OFF_GUN_X),
                 LDF32(base, player + GE_OFF_GUN_Y), LDF32(base, player + GE_OFF_CH_X),
                 LDF32(base, player + GE_OFF_CH_Y), LDF32(base, player + GE_OFF_CAM_X),
                 LDF32(base, player + GE_OFF_CAM_Y));
  }
}


// ---------------------------------------------------------------------------
// 100% completion (Setup extra, ge_unlock_all). The save data inside the
// profile keeps the N64 layout at profile+792: +0 bit 0 = 007 mode unlocked,
// +6..+8 one bit per unlocked cheat (0..19, sub_820E9630), and from +10 the
// best times, 10 bits each, MSB first, for stage 0..19 x difficulty 0..2
// (index difficulty*20 + stage; sub_820E92C0), 0 = not completed. Missing
// times are set to the largest value (17:03), so any real run replaces it
// with a real best time. The profile is marked for saving (+1600, as
// sub_82183FC8 does).
// ---------------------------------------------------------------------------
REXCVAR_DEFINE_BOOL(ge_unlock_all, false, "Game",
                    "Mark every mission, difficulty, 007 mode and cheat as completed");

// ---------------------------------------------------------------------------
// In-game pause menu, Help & Options list (rows 6..9 of the watch's main page).
// How to Play (row 6) does not work on PC and is gone; Mission Briefing moves up,
// Controls is renamed Gamepad Controls and a Keyboard Controls row is added. The
// rows' texts come from a table of text ids (0x82424688, one per row) and A
// dispatches on the row in sub_820C7390 (0x820C74A4): row 6 now acts as Mission
// Briefing (7), row 7 as Controls (8), row 8 also opens the Controls tab but with
// ge::WatchKeyboardPage() set, which makes it draw the keyboard binds
// (ge_watch_keyboard_page in ge_native_menu.cpp, hooked in sub_820C8420).
// ---------------------------------------------------------------------------
namespace ge {
std::atomic<bool> g_kbd_page{false};
bool WatchKeyboardPage() { return g_kbd_page.load(std::memory_order_relaxed); }
void SetWatchHelpStrings(uint8_t* base);  // ge_native_menu.cpp
int WatchKbdRows();                       // ge_native_menu.cpp: rebinding on that page
int WatchKbdSelected();
void WatchKbdSelect(int row);
bool WatchKbdCapturing();
void WatchKbdBegin(int row);
void WatchKbdCaptureTick();
}

void ge_watch_help_dispatch(PPCRegister& r11) {
  switch (r11.u32) {
    case 6: r11.u32 = 7; break;                                     // Mission Briefing
    case 7: r11.u32 = 8; ge::g_kbd_page.store(false); break;        // Gamepad Controls
    case 8: ge::g_kbd_page.store(true); break;                      // Keyboard Controls
    default: break;
  }
}

// On the keyboard page the Controls tab's own input (choosing pad options) is off.
bool ge_watch_keyboard_page_input() { return ge::g_kbd_page.load(std::memory_order_relaxed); }

// The keyboard page lasts while the Controls tab (2) is up; leaving it (back to
// the main page or another tab) ends it.
static void ge_watch_keyboard_page_tick(uint32_t tab) {
  static bool seen = false;
  if (!ge::g_kbd_page.load()) {
    seen = false;
  } else if (tab == 2u) {
    seen = true;
  } else if (seen || tab > 2u) {
    ge::g_kbd_page.store(false);
    seen = false;
  }
}

static void ge_watch_help_rows(uint8_t* base) {
  constexpr uint32_t kTable = 0x82424688u + 6u * 4u;
  const uint32_t want[3] = {0xAC51u, 0xF0F0u, 0xF0F1u};
  ge::SetWatchHelpStrings(base);
  for (int i = 0; i < 3; ++i)
    if (LD32(base, kTable + i * 4u) != want[i]) ST32(base, kTable + i * 4u, want[i]);
}

// Auto-Aim is kept in ge.toml (ge_autoaim, off by default): applied to the
// first profile's option bit (+0x298 & 0x10) when the profile is loaded, and
// a change the player makes in the Controls options or the watch is saved
// back, so the choice lasts whether or not the game saves its profile.
REXCVAR_DEFINE_BOOL(ge_autoaim, false, "Input", "Auto-aim (the game's Auto-Aim option)");
void ge_autoaim_tick(uint8_t* base) {
  static uint32_t last_profile = 0, settle_word = 0;
  static int settle = 0;  // frames the profile's options have been unchanged
  static bool applied = false, last_on = false;
  const uint32_t profile = LD32(base, GE_SETTINGS_PTR);
  if (!profile || base[profile + 1358u] == 0) {
    last_profile = 0;
    return;
  }
  const uint32_t sva = profile + GE_SETTINGS_BITS;
  const uint32_t word = LD32(base, sva);
  const bool on = (word & GE_SET_AutoAim) != 0;
  if (profile != last_profile) {
    last_profile = profile;
    applied = false;
    settle = 0;
    settle_word = word;
    return;
  }
  // The game fills in the saved options a frame or so after the profile
  // appears: wait until they have stayed put for a second, then apply ours.
  if (!applied) {
    if (word != settle_word) {
      settle_word = word;
      settle = 0;
      return;
    }
    if (++settle < 60) return;
    const bool want = REXCVAR_GET(ge_autoaim);
    if (on != want) ST32(base, sva, want ? (word | GE_SET_AutoAim) : (word & ~(uint32_t)GE_SET_AutoAim));
    applied = true;
    last_on = want;
    return;
  }
  if (on != last_on) {
    last_on = on;
    rex::cvar::SetFlagByName("ge_autoaim", on ? "true" : "false");
    ge::PersistSettings();
    REXKRNL_INFO("GEAUTOAIM {}", on ? "on" : "off");
  }
}

// Jungle's broad-leaf plants: Rare's unfinished build has no texture for them,
// so the game hands D3D its missing-texture picture, a 16x16 DXT1 checker of
// magenta and dark magenta, and they show up purple. In
// Jungle, SetTexture is given one of the level's own leaf textures instead.
// Both renderers read the texture object they are handed, so both get it. The
// leaf is the nearest texture object of the level's table (objects 0x80 apart)
// with the size ge_jungle_plant_texture names.
REXCVAR_DEFINE_BOOL(ge_fix_jungle_plants, true, "Video",
                    "Jungle: draw the plants the game left untextured with a leaf texture");
REXCVAR_DEFINE_STRING(ge_jungle_plant_texture, "128x512", "Debug",
                      "Jungle: size (WxH) of the level texture used on the untextured plants");
constexpr uint32_t GE_STAGE_JUNGLE = 0x25u;

namespace {
struct GeTexInfo {
  uint32_t fmt = 0, width = 0, height = 0, data = 0;
};
// The texture object's fetch constant (+28): format, size and where the base
// level is. Textures loaded with the level sit at 0xE0000000+, read 4 KB on.
GeTexInfo ge_tex_info(uint8_t* base, uint32_t tex) {
  GeTexInfo t;
  const uint32_t f1 = LD32(base, tex + 32), f2 = LD32(base, tex + 36);
  t.fmt = f1 & 0x3F;
  t.width = (f2 & 0x1FFF) + 1;
  t.height = ((f2 >> 13) & 0x1FFF) + 1;
  const uint32_t phys = f1 & 0xFFFFF000u;
  // 0x1000 on Windows, 0 on Linux. Callers read up to 8 KB from data; an
  // object that isn't a texture can hold anything, so a base that would run
  // past the top of guest memory counts as none.
  const uint64_t data = uint64_t(phys) + ge::E0HostOffset();
  t.data = phys >= 0xE0000000u && data + 0x2000 <= 0x100000000ull ? uint32_t(data) : 0;
  return t;
}
// dxt5: also accept the DXT5 copy of the checker (16-byte blocks, colours
// after the 8 alpha bytes), which Aztec uses once.
bool ge_is_missing_texture(uint8_t* base, uint32_t tex, bool dxt5 = false) {
  const GeTexInfo t = ge_tex_info(base, tex);
  const bool is_dxt5 = dxt5 && t.fmt == 20;
  if ((t.fmt != 18 && !is_dxt5) || t.width != 16 || t.height != 16 || !t.data) return false;  // k_DXT1 / k_DXT4_5
  // A small base level sits at an offset in its tile (packed mips), which can
  // be shared with other textures: count checker blocks over the 8 KB tile.
  auto magenta = [](uint16_t c) {  // RGB565 with no green and red = blue
    const int r = c >> 11, g = (c >> 5) & 0x3F, b = c & 0x1F;
    return r > 0 && g <= 2 && std::abs(r - b) <= 2;
  };
  const uint32_t block = is_dxt5 ? 16 : 8, colours = is_dxt5 ? 8 : 0;
  int checker = 0;
  for (uint32_t off = 0; off < 0x2000; off += block) {
    const uint16_t c0 = LD16(base, t.data + off + colours), c1 = LD16(base, t.data + off + colours + 2);
    if (magenta(c0) && magenta(c1)) ++checker;
  }
  return checker >= 16;  // the 16x16 base level alone is 16 blocks; the tile can hold other data
}
}  // namespace

// Egyptian stone pieces (cryptdoor models, see ge_see_through_doors_tick) have
// only their N64 textures, in both graphics modes. With remastered graphics,
// SetTexture is given remastered temple textures of the same level instead:
// the 32x32 sandstone pair becomes the big sandstone blocks (the temple's wall on
// the door of three pieces, see stone_door_courses), the 64x64 carved
// panel becomes the carved relief panel. Textures are told apart by a hash of
// their first 256 bytes of picture data (the same in every load); the temple
// textures are picked up as the level sets them.
namespace {
uint32_t ge_tex_hash(uint8_t* base, const GeTexInfo& t) {
  uint32_t h = 0x811C9DC5u;
  for (uint32_t i = 0; i < 256; ++i) h = (h ^ base[t.data + i]) * 0x01000193u;
  return h;
}
}  // namespace
REXCVAR_DEFINE_BOOL(ge_egypt_stone_textures, true, "Video",
                    "Egyptian: remastered textures on the stone doors and panels with remastered graphics");
namespace ge { bool StoneDoorDrawn(); }  // ge_level_art.cpp: cryptdoor2a/2b's list is being drawn
bool ge_egypt_set_texture(uint8_t* base, PPCRegister& r5) {
  constexpr uint32_t kSandSmallA = 0x190BEAD6u, kSandSmallB = 0xA3CF8E73u, kPanel = 0x6717A4A1u;
  constexpr uint32_t kBlocks = 0x854BE3D1u, kRelief = 0x7081B850u, kWall = 0x9DF54A06u;  // remastered temple textures
  static std::unordered_map<uint32_t, uint32_t> hashes;               // object -> hash (0 = not a candidate)
  static uint32_t stage_seen = 0, blocks = 0, relief = 0, wall = 0;
  const uint32_t tex = r5.u32;
  const uint32_t stage = LD32(base, GE_CURRENT_STAGE);
  if (stage != stage_seen) {  // a new level: its textures are new objects
    stage_seen = stage;
    hashes.clear();
    blocks = relief = wall = 0;
  }
  if (stage != 0x20u || !REXCVAR_GET(ge_egypt_stone_textures)) return false;
  auto it = hashes.find(tex);
  if (it == hashes.end()) {
    const GeTexInfo t = ge_tex_info(base, tex);
    uint32_t h = 0;
    const bool is_small = t.width == t.height && (t.width == 32 || t.width == 64);
    const bool is_big = (t.width == 256 && t.height == 256) || (t.width == 1024 && t.height == 1024);
    if (t.fmt == 18 && t.data && (is_small || is_big)) h = ge_tex_hash(base, t);
    it = hashes.emplace(tex, h).first;
    if (h == kBlocks && !blocks) blocks = tex;
    if (h == kRelief && !relief) relief = tex;
    if (h == kWall && !wall) wall = tex;
  }
  if (base[0x82F0DF11u] != 0) return false;  // classic graphics: the N64 look
  const uint32_t h = it->second;
  const uint32_t to = (h == kSandSmallA || h == kSandSmallB) ? (wall && ge::StoneDoorDrawn() ? wall : blocks) : h == kPanel ? relief : 0;
  if (!to) return false;
  r5.u64 = to;
  return true;
}

// Egyptian's palm trees, remastered graphics: Rare's background has the leaves'
// texture but not the trunk's, only a stand-in: a 16x16 magenta checker, plain
// 32-bit colour this time. It shows as a purple top above the temple's walls. The
// multiplayer Temple has the same palm (Palm_Tall) with its bark, 256x512 and
// 32-bit too. That picture is read from the player's own copy of Temple's file
// and given to Egyptian's trunks. The file stores it as the GPU wants it, so it
// is only copied. Classic mode has no palms.
REXCVAR_DEFINE_BOOL(ge_egypt_palm_trunks, true, "Video",
                    "Egyptian: draw the palm trunks the game left untextured with the multiplayer Temple's bark");
namespace {
uint32_t ge_egypt_build_trunk_texture(uint8_t* base, uint32_t placeholder) {
  constexpr long kFileOffset = 0x2164C8;     // the bark in new\background\multitemple\default.bin
  constexpr uint32_t kBytes = 256 * 512 * 4;  // no smaller levels, as in Temple
  constexpr uint32_t kHash = 0x46D9A7A9u;    // ge_tex_hash of it
  const auto t0 = std::chrono::steady_clock::now();
  std::vector<uint8_t> bark(kBytes);
  const auto path = ge::DataRoot() / "assets" / "files" / "new" / "background" / "multitemple" / "default.bin";
  std::ifstream file(path, std::ios::binary);
  file.seekg(kFileOffset);
  file.read(reinterpret_cast<char*>(bark.data()), std::streamsize(kBytes));
  uint32_t hash = 0x811C9DC5u;
  for (uint32_t i = 0; i < 256; ++i) hash = (hash ^ bark[i]) * 0x01000193u;
  if (!file || hash != kHash) {
    REXKRNL_WARN("GEPALM no bark in the multiplayer Temple's file (hash {:08X})", hash);
    return 0;
  }
  auto* memory = rex::system::kernel_state()->memory();
  const uint32_t data = memory->SystemHeapAlloc(kBytes + 0x1000, 0x1000, rex::memory::kSystemHeapPhysical);
  const uint32_t obj = memory->SystemHeapAlloc(0x80);
  if (data < 0xE0000000u || !obj) {
    REXKRNL_WARN("GEPALM no memory for the bark ({:08X} {:08X})", data, obj);
    return 0;
  }
  std::memcpy(base + data + ge::E0HostOffset(), bark.data(), kBytes);
  // The placeholder's object (same format, no smaller levels), with Temple's
  // pitch (256 / 32, bits 22-30), the new address and the size.
  for (uint32_t i = 0; i < 64; i += 4) ST32(base, obj + i, LD32(base, placeholder + i));
  ST32(base, obj + 28, (LD32(base, placeholder + 28) & ~0x7FC00000u) | (8u << 22));
  ST32(base, obj + 32, data | (LD32(base, placeholder + 32) & 0xFFFu));
  ST32(base, obj + 36, (511u << 13) | 255u);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  REXKRNL_INFO("GEPALM trunk texture {:08X} (data {:08X}) for {:08X} in {:.1f} ms", obj, data, placeholder, ms);
  return obj;
}
}  // namespace
bool ge_egypt_palm_set_texture(uint8_t* base, PPCRegister& r5) {
  constexpr uint32_t kChecker = 0xA642DA85u;  // the stand-in
  static std::unordered_map<uint32_t, bool> is_trunk;  // object -> is it the stand-in
  static uint32_t stage_seen = 0, bark = 0;            // (built once, kept for later visits)
  static bool build_failed = false;
  const uint32_t tex = r5.u32;
  const uint32_t stage = LD32(base, GE_CURRENT_STAGE);
  if (stage != stage_seen) {  // a new level: its textures are new objects
    stage_seen = stage;
    is_trunk.clear();
  }
  if (stage != 0x20u || build_failed || !REXCVAR_GET(ge_egypt_palm_trunks)) return false;
  auto it = is_trunk.find(tex);
  if (it == is_trunk.end()) {
    const GeTexInfo t = ge_tex_info(base, tex);
    const bool match = t.fmt == 6 && t.data && t.width == 16 && t.height == 16 && ge_tex_hash(base, t) == kChecker;
    it = is_trunk.emplace(tex, match).first;
  }
  if (!it->second || base[0x82F0DF11u] != 0) return false;
  if (!bark) {
    bark = ge_egypt_build_trunk_texture(base, tex);
    build_failed = !bark;
    if (!bark) return false;
  }
  r5.u64 = bark;
  return true;
}

// Aztec, remastered graphics (#44): Rare's unfinished background left five
// materials without a texture, so the game binds its missing-texture checker
// (magenta) for them: the hanging plants over the corridors after the drop
// (leaves and stems) and the fluorescent lamps in the mural corridors (tube,
// end caps and one more part). Each placeholder sits at a fixed place in the
// level's texture table (objects 0x80 apart) next to the ivy leaf texture; it
// is given a texture of the same level instead. Textures are told apart by
// ge_tex_hash. Classic mode has neither the plants nor the lamps.
REXCVAR_DEFINE_BOOL(ge_fix_aztec_textures, true, "Video",
                    "Aztec: draw the plants and lamps the game left untextured with textures of the level");
constexpr uint32_t GE_STAGE_AZTEC = 0x1Cu;
bool ge_aztec_set_texture(uint8_t* base, PPCRegister& r5) {
  constexpr uint32_t kIvy = 0x948B6696u;  // 512x512 ivy leaves: the anchor and the plants' leaves
  constexpr uint32_t kRoots = 0x034C2B67u, kGlow = 0xB549D5DCu, kMetal = 0x6437DF5Bu;
  struct Slot { int offset; uint32_t hash; const char* what; };
  static constexpr Slot kSlots[] = {{1, kIvy, "plant leaves"},  {7, kRoots, "plant stems"},
                                    {8, kGlow, "lamp tubes"},  {-17, kMetal, "lamp ends"},
                                    {9, kMetal, "lamp parts"}};
  static std::unordered_map<uint32_t, uint32_t> swaps;  // object -> replacement (0 = keep)
  static uint32_t stage_seen = 0;
  const uint32_t tex = r5.u32;
  const uint32_t stage = LD32(base, GE_CURRENT_STAGE);
  if (stage != stage_seen) {  // a new level: its textures are new objects
    stage_seen = stage;
    swaps.clear();
  }
  if (stage != GE_STAGE_AZTEC || !REXCVAR_GET(ge_fix_aztec_textures)) return false;
  auto it = swaps.find(tex);
  if (it == swaps.end()) {
    uint32_t to = 0;
    if (ge_is_missing_texture(base, tex, true)) {
      auto find = [&](uint32_t from, uint32_t hash) -> uint32_t {  // (not "near": a Windows macro)
        for (int k = 0; k <= 64; ++k) {
          for (const int sign : {-1, 1}) {
            const uint32_t other = from + uint32_t(sign * k) * 0x80u;
            const GeTexInfo t = ge_tex_info(base, other);
            if (t.data && (t.fmt == 18 || t.fmt == 20) && t.width <= 1024 && t.height <= 1024 &&
                ge_tex_hash(base, t) == hash)
              return other;
            if (!k) break;
          }
        }
        return 0;
      };
      const uint32_t ivy = find(tex, kIvy);
      const char* what = "unknown";
      if (ivy) {
        const int offset = int(int32_t(tex - ivy) / 0x80);
        for (const Slot& slot : kSlots) {
          if (slot.offset == offset) {
            to = slot.hash == kIvy ? ivy : find(ivy, slot.hash);
            what = slot.what;
          }
        }
      }
      REXKRNL_INFO("GEAZTEC missing-texture object {:08X} ({}) -> {:08X} (#44)", tex, what, to);
    }
    it = swaps.emplace(tex, to).first;
  }
  if (!it->second || base[0x82F0DF11u] != 0) return false;  // classic graphics: left alone
  r5.u64 = it->second;
  return true;
}

// Aztec, remastered graphics: the two stone doors (new\prop\dooraztec) only
// have their N64 stone block (64x64, the same as with classic graphics), which
// stands out bright grey against the dark, blue-grey tunnel walls. With
// remastered graphics they are given a copy of the walls' own stone texture,
// made once from the game's texture: the walls map it about 3x larger than the
// door does, so the copy is a part of it enlarged 3x (mirror addressing keeps
// the repeats seamless), with its leaves turned to stone (the walls show only
// the dark branches), tinted to the walls' colour under the level's lighting
// and about 5% lighter than them, so the doors look like the wall but can still
// be spotted. (The tint was measured on screen against the tunnel walls by the
// second door; the first door's corridor is darker.) j's choice, 2026-12-12.
REXCVAR_DEFINE_BOOL(ge_aztec_stone_doors, true, "Video",
                    "Aztec: the stone doors look like the tunnel walls with remastered graphics");
namespace {
// Block index of block (x, y) in a tiled texture (Xenos 2D tiling).
uint32_t aztec_tiled(uint32_t x, uint32_t y, uint32_t pitch_blocks, uint32_t log_bpp) {
  const uint32_t aligned = (pitch_blocks + 31) & ~31u;
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (log_bpp + 7);
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << log_bpp;
  const uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + log_bpp)) + ((y & 1) << 4);
  return (((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) +
          (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >>
         log_bpp;
}
struct AztecRgb {
  uint8_t r, g, b;
};
AztecRgb aztec_565(uint16_t c) {
  return {uint8_t((c >> 11) * 255 / 31), uint8_t(((c >> 5) & 63) * 255 / 63), uint8_t((c & 31) * 255 / 31)};
}
uint16_t aztec_to565(const AztecRgb& p) {
  return uint16_t((std::min(31, (p.r * 31 + 127) / 255) << 11) | (std::min(63, (p.g * 63 + 127) / 255) << 5) |
                  std::min(31, (p.b * 31 + 127) / 255));
}
// A tiled, 8-in-16 DXT1 level (whole blocks) to RGB.
void aztec_decode_dxt1(const uint8_t* src, uint32_t w, uint32_t h, std::vector<AztecRgb>& out) {
  out.assign(size_t(w) * h, {});
  const uint32_t bw = w / 4;
  for (uint32_t by = 0; by < h / 4; ++by) {
    for (uint32_t bx = 0; bx < bw; ++bx) {
      const uint8_t* s = src + size_t(aztec_tiled(bx, by, bw, 3)) * 8;
      uint8_t blk[8];
      for (int j = 0; j < 8; ++j) blk[j] = s[j ^ 1];
      const uint16_t c0 = uint16_t(blk[0] | blk[1] << 8), c1 = uint16_t(blk[2] | blk[3] << 8);
      const uint32_t bits = uint32_t(blk[4] | blk[5] << 8 | blk[6] << 16 | uint32_t(blk[7]) << 24);
      AztecRgb pal[4] = {aztec_565(c0), aztec_565(c1)};
      if (c0 > c1) {
        pal[2] = {uint8_t((2 * pal[0].r + pal[1].r) / 3), uint8_t((2 * pal[0].g + pal[1].g) / 3),
                  uint8_t((2 * pal[0].b + pal[1].b) / 3)};
        pal[3] = {uint8_t((pal[0].r + 2 * pal[1].r) / 3), uint8_t((pal[0].g + 2 * pal[1].g) / 3),
                  uint8_t((pal[0].b + 2 * pal[1].b) / 3)};
      } else {
        pal[2] = {uint8_t((pal[0].r + pal[1].r) / 2), uint8_t((pal[0].g + pal[1].g) / 2),
                  uint8_t((pal[0].b + pal[1].b) / 2)};
        pal[3] = {0, 0, 0};
      }
      for (uint32_t j = 0; j < 16; ++j) out[size_t(by * 4 + j / 4) * w + bx * 4 + j % 4] = pal[(bits >> (2 * j)) & 3];
    }
  }
}
// One DXT1 block (range fit between the darkest and brightest texel), 8-in-16.
void aztec_encode_block(const AztecRgb (&px)[16], uint8_t* dst) {
  int hi = 0, lo = 0, hi_l = -1, lo_l = 1 << 30;
  for (int j = 0; j < 16; ++j) {
    const int l = px[j].r * 3 + px[j].g * 6 + px[j].b;
    if (l > hi_l) hi_l = l, hi = j;
    if (l < lo_l) lo_l = l, lo = j;
  }
  uint16_t c0 = aztec_to565(px[hi]), c1 = aztec_to565(px[lo]);
  uint32_t bits = 0;
  if (c0 != c1) {
    if (c0 < c1) std::swap(c0, c1);
    const AztecRgb p0 = aztec_565(c0), p1 = aztec_565(c1);
    const AztecRgb pal[4] = {p0, p1,
                             {uint8_t((2 * p0.r + p1.r) / 3), uint8_t((2 * p0.g + p1.g) / 3), uint8_t((2 * p0.b + p1.b) / 3)},
                             {uint8_t((p0.r + 2 * p1.r) / 3), uint8_t((p0.g + 2 * p1.g) / 3), uint8_t((p0.b + 2 * p1.b) / 3)}};
    for (int j = 0; j < 16; ++j) {
      int best = 0, best_d = 1 << 30;
      for (int i = 0; i < 4; ++i) {
        const int dr = px[j].r - pal[i].r, dg = px[j].g - pal[i].g, db = px[j].b - pal[i].b;
        const int d = dr * dr + dg * dg + db * db;
        if (d < best_d) best_d = d, best = i;
      }
      bits |= uint32_t(best) << (2 * j);
    }
  }
  const uint8_t blk[8] = {uint8_t(c0), uint8_t(c0 >> 8), uint8_t(c1), uint8_t(c1 >> 8),
                          uint8_t(bits), uint8_t(bits >> 8), uint8_t(bits >> 16), uint8_t(bits >> 24)};
  for (int j = 0; j < 8; ++j) dst[j] = blk[j ^ 1];
}
// A level into tiled DXT1 blocks at block offset (ox, oy) of a pitch_blocks-wide tile area.
void aztec_put_level(const std::vector<AztecRgb>& img, uint32_t w, uint32_t h, uint8_t* dst, uint32_t pitch_blocks,
                     uint32_t ox, uint32_t oy) {
  for (uint32_t by = 0; by < std::max(1u, h / 4); ++by) {
    for (uint32_t bx = 0; bx < std::max(1u, w / 4); ++bx) {
      AztecRgb px[16];
      for (uint32_t j = 0; j < 16; ++j)
        px[j] = img[size_t(std::min(h - 1, by * 4 + j / 4)) * w + std::min(w - 1, bx * 4 + j % 4)];
      aztec_encode_block(px, dst + size_t(aztec_tiled(bx + ox, by + oy, pitch_blocks, 3)) * 8);
    }
  }
}
// A 512x512 texture (consumed) as the game's level textures are stored: 0x30000 bytes.
void aztec_put_texture(std::vector<AztecRgb>& img, uint32_t kSize, uint8_t* raw) {
  // Base level, then the mips as the wall's are stored: levels 1-4 each in their own
  // 32x32-block tiles (4 KB aligned) from the mip address, levels 5-9 packed in one tile.
  aztec_put_level(img, kSize, kSize, raw, kSize / 4, 0, 0);
  uint8_t* level = raw + 0x20000;
  for (uint32_t l = 1, w = kSize / 2; w >= 1; ++l, w /= 2) {
    std::vector<AztecRgb> half(size_t(w) * w);
    const uint32_t pw = w * 2;
    for (uint32_t y = 0; y < w; ++y) {
      for (uint32_t x = 0; x < w; ++x) {
        const AztecRgb* q[4] = {&img[size_t(2 * y) * pw + 2 * x], &img[size_t(2 * y) * pw + 2 * x + 1],
                                &img[size_t(2 * y + 1) * pw + 2 * x], &img[size_t(2 * y + 1) * pw + 2 * x + 1]};
        half[size_t(y) * w + x] = {uint8_t((q[0]->r + q[1]->r + q[2]->r + q[3]->r + 2) / 4),
                                   uint8_t((q[0]->g + q[1]->g + q[2]->g + q[3]->g + 2) / 4),
                                   uint8_t((q[0]->b + q[1]->b + q[2]->b + q[3]->b + 2) / 4)};
      }
    }
    img.swap(half);
    const uint32_t blocks_w = std::max(1u, w / 4);
    if (l < 5) {
      aztec_put_level(img, w, w, level, blocks_w, 0, 0);
      level += size_t((blocks_w + 31) & ~31u) * ((blocks_w + 31) & ~31u) * 8;
    } else {  // the packed tail (square texture: 16 >> n along x, then 16 >> (n - 2) along y)
      const uint32_t n = l - 5;
      const uint32_t ox = n < 3 ? (16u >> n) / 4 : 0, oy = n < 3 ? 0 : (16u >> (n - 2)) / 4;
      aztec_put_level(img, w, w, level, 4, ox, oy);
    }
  }
}
// Bicubic (a = -0.5) resize of one axis, edges clamped to the source (as Pillow's).
void aztec_resize_axis(const std::vector<AztecRgb>& src, uint32_t sw, uint32_t sh, uint32_t dn, bool horizontal,
                       std::vector<AztecRgb>& dst) {
  const uint32_t sn = horizontal ? sw : sh;
  const double scale = double(sn) / dn;
  const auto cubic = [](double x) {
    constexpr double a = -0.5;
    x = std::fabs(x);
    if (x < 1.0) return ((a + 2.0) * x - (a + 3.0)) * x * x + 1.0;
    if (x < 2.0) return (((x - 5.0) * x + 8.0) * x - 4.0) * a;
    return 0.0;
  };
  const uint32_t dw = horizontal ? dn : sw, dh = horizontal ? sh : dn;
  dst.assign(size_t(dw) * dh, {});
  for (uint32_t i = 0; i < dn; ++i) {
    const double center = (i + 0.5) * scale;
    const int lo = std::max(0, int(center - 2.0 + 0.5)), hi = std::min(int(sn), int(center + 2.0 + 0.5));
    double w[8] = {}, sum = 0.0;
    for (int k = lo; k < hi && k - lo < 8; ++k) sum += w[k - lo] = cubic(k - center + 0.5);
    for (uint32_t o = 0; o < (horizontal ? sh : sw); ++o) {
      double r = 0, g = 0, b = 0;
      for (int k = lo; k < hi && k - lo < 8; ++k) {
        const AztecRgb& p = horizontal ? src[size_t(o) * sw + k] : src[size_t(k) * sw + o];
        r += p.r * w[k - lo];
        g += p.g * w[k - lo];
        b += p.b * w[k - lo];
      }
      const auto px = [&](double v) { return uint8_t(std::clamp(std::lround(v / sum), 0L, 255L)); };
      (horizontal ? dst[size_t(o) * dw + i] : dst[size_t(i) * dw + o]) = {px(r), px(g), px(b)};
    }
  }
}
// The doors' picture, made from the wall's (512x512 DXT1, tiled): 0x30000 bytes at `raw`.
void aztec_make_door(const uint8_t* wall, uint8_t* raw) {
  constexpr uint32_t kSize = 512, kCrop = 170, kCropX = 330, kCropY = 140;
  constexpr float kTint[3] = {0.219f, 0.268f, 0.290f};  // walls' colour x 1.05 on screen (measured)
  std::vector<AztecRgb> full, crop(size_t(kCrop) * kCrop), wide, img;
  aztec_decode_dxt1(wall, kSize, kSize, full);
  double full_mean[3] = {};
  for (const AztecRgb& p : full) full_mean[0] += p.r, full_mean[1] += p.g, full_mean[2] += p.b;
  for (uint32_t y = 0; y < kCrop; ++y)
    for (uint32_t x = 0; x < kCrop; ++x) crop[size_t(y) * kCrop + x] = full[size_t(kCropY + y) * kSize + kCropX + x];
  aztec_resize_axis(crop, kCrop, kCrop, kSize, true, wide);
  aztec_resize_axis(wide, kSize, kCrop, kSize, false, img);
  // Leaves to stone of the same brightness (the stone colour: the median of unleafy texels).
  std::vector<int> sr, sg, sb;
  for (uint32_t y = 0; y < kSize; y += 8) {
    for (uint32_t x = 0; x < kSize; x += 8) {
      const AztecRgb& p = img[size_t(y) * kSize + x];
      if (p.g <= std::max(p.r, p.b)) sr.push_back(p.r), sg.push_back(p.g), sb.push_back(p.b);
    }
  }
  const auto median = [](std::vector<int>& v) {
    std::sort(v.begin(), v.end());
    return v.empty() ? 128.0 : v.size() % 2 ? double(v[v.size() / 2]) : (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2.0;
  };
  const double stone[3] = {median(sr), median(sg), median(sb)};
  const double stone_l = (stone[0] * 3 + stone[1] * 6 + stone[2]) / 10;
  double part_mean[3] = {};
  for (AztecRgb& p : img) {
    const int mx = std::max({p.r, p.g, p.b}), mn = std::min({p.r, p.g, p.b});
    const double w = std::max(std::clamp((p.g - std::max(p.r, p.b)) / 12.0, 0.0, 1.0), std::clamp((mx - mn - 34) / 16.0, 0.0, 1.0));
    if (w > 0) {
      const double l = (p.r * 3 + p.g * 6 + p.b) / 10.0 / stone_l;
      const auto mix = [&](uint8_t c, double s) { return uint8_t(std::lround(c * (1 - w) + std::min(255.0, s * l) * w)); };
      p = {mix(p.r, stone[0]), mix(p.g, stone[1]), mix(p.b, stone[2])};
    }
    part_mean[0] += p.r, part_mean[1] += p.g, part_mean[2] += p.b;
  }
  // The tint, on the whole texture's average colour (the enlarged part's average differs).
  float gain[3];
  for (int c = 0; c < 3; ++c) gain[c] = float(kTint[c] * full_mean[c] / std::max(1.0, part_mean[c]));
  for (AztecRgb& p : img)
    p = {uint8_t(std::min(255L, std::lround(p.r * gain[0]))), uint8_t(std::min(255L, std::lround(p.g * gain[1]))),
         uint8_t(std::min(255L, std::lround(p.b * gain[2])))};
  aztec_put_texture(img, kSize, raw);
}
// The doors' texture: a new texture object in guest memory.
uint32_t ge_aztec_build_door_texture(uint8_t* base, uint32_t wall) {
  const auto t0 = std::chrono::steady_clock::now();
  const GeTexInfo wt = ge_tex_info(base, wall);
  auto* memory = rex::system::kernel_state()->memory();
  const uint32_t data = memory->SystemHeapAlloc(0x30000, 0x1000, rex::memory::kSystemHeapPhysical);
  const uint32_t obj = memory->SystemHeapAlloc(0x80);
  if (!wt.data || data < 0xE0000000u || !obj) {
    REXKRNL_WARN("GEAZTECDOOR no memory for the doors' texture ({:08X} {:08X})", data, obj);
    return 0;
  }
  aztec_make_door(base + wt.data, base + data + ge::E0HostOffset());
  // The object: the wall's, pointing at the new levels, mirrored addressing.
  for (uint32_t i = 0; i < 64; i += 4) ST32(base, obj + i, LD32(base, wall + i));
  ST32(base, obj + 28, LD32(base, wall + 28) | (1u << 10) | (1u << 13));
  ST32(base, obj + 32, data | (LD32(base, wall + 32) & 0xFFFu));
  ST32(base, obj + 48, (data + 0x20000) | (LD32(base, wall + 48) & 0xFFFu));
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  REXKRNL_INFO("GEAZTECDOOR doors' texture {:08X} (data {:08X}) from wall {:08X} in {:.1f} ms", obj, data, wall, ms);
  return obj;
}
}  // namespace
std::vector<uint8_t> ge::made::AztecDoors(const uint8_t* wall) {
  if (!REXCVAR_GET(ge_aztec_stone_doors)) return {};
  std::vector<uint8_t> raw(0x30000);
  aztec_make_door(wall, raw.data());
  return raw;
}
// 512x512 RGB texels as the game stores such a picture (ge_plastique.cpp).
std::vector<uint8_t> ge_encode_texture_512(const uint8_t* rgb) {
  std::vector<AztecRgb> img(size_t(512) * 512);
  std::memcpy(img.data(), rgb, img.size() * 3);
  std::vector<uint8_t> raw(0x30000);
  aztec_put_texture(img, 512, raw.data());
  return raw;
}
// A texture object of our own from 512x512 RGB texels (ge_plastique.cpp); 0 = no memory.
uint32_t ge_make_texture_512(uint8_t* base, const uint8_t* rgb) {
  auto* memory = rex::system::kernel_state()->memory();
  const uint32_t data = memory->SystemHeapAlloc(0x30000, 0x1000, rex::memory::kSystemHeapPhysical);
  const uint32_t obj = memory->SystemHeapAlloc(0x80);
  if (data < 0xE0000000u || !obj) return 0;
  const std::vector<uint8_t> raw = ge_encode_texture_512(rgb);
  std::memcpy(base + data + ge::E0HostOffset(), raw.data(), raw.size());
  // As the game's own 512x512 DXT1 objects, with ten levels.
  const uint32_t words[16] = {3, 1, 0, 0, 0, 0xFFFF0000u, 0xFFFF0000u, 0x84000002u, data | 0x52u, 0x003FE1FFu,
                              0x00000D10u, 9u << 6, (data + 0x20000u) | 0xA00u, 0, 0, 0};
  for (uint32_t i = 0; i < 16; ++i) ST32(base, obj + 4 * i, words[i]);
  return obj;
}
bool ge_aztec_door_set_texture(uint8_t* base, PPCRegister& r5) {
  constexpr uint32_t kDoorN64 = 0x8C86A9C3u;  // 64x64 N64 stone block (the door models)
  constexpr uint32_t kWall = 0x8363515Fu;     // 512x512 remastered stone wall with ivy
  enum : uint8_t { kOther, kDoor };
  static std::unordered_map<uint32_t, uint8_t> kinds;  // object -> kind
  static uint32_t stage_seen = 0, door_texture = 0;    // (built once, kept for later visits)
  static bool build_failed = false;
  const uint32_t tex = r5.u32;
  const uint32_t stage = LD32(base, GE_CURRENT_STAGE);
  if (stage != stage_seen) {  // a new level: its textures are new objects
    stage_seen = stage;
    kinds.clear();
  }
  if (stage != GE_STAGE_AZTEC || !REXCVAR_GET(ge_aztec_stone_doors)) return false;
  auto it = kinds.find(tex);
  if (it == kinds.end()) {
    const GeTexInfo t = ge_tex_info(base, tex);
    uint8_t kind = kOther;
    if (t.fmt == 18 && t.data && t.width == 64 && t.height == 64 && ge_tex_hash(base, t) == kDoorN64) {
      kind = kDoor;
    } else if (!door_texture && !build_failed && t.fmt == 18 && t.data && t.width == 512 && t.height == 512 &&
               ge_tex_hash(base, t) == kWall) {
      door_texture = ge_aztec_build_door_texture(base, tex);
      build_failed = !door_texture;
    }
    it = kinds.emplace(tex, kind).first;
  }
  if (it->second != kDoor || !door_texture || base[0x82F0DF11u] != 0) return false;  // classic graphics: the N64 look
  r5.u64 = door_texture;
  return true;
}

// Train, remastered graphics: the locomotive's lower inner walls, seen through
// the openings in its skirt on the way to the exit and in the ending, have no
// texture in Rare's data. The game binds its 4x4 stand-in (plain magenta) and
// never sets the material's UV scale. Classic has grey panels with an oval
// badge there. This gives the plate of the level's own remastered textures that
// looks like them (riveted steel with the badge) for that draw, or 0. `bound` is
// the texture set on sampler 0, `before` the one set before it: the walls are
// drawn with the level, so it leads to the level's table (objects 0x80 apart).
// The draw itself is in ge_native_gpu.cpp (sub_8219A6A0).
REXCVAR_DEFINE_BOOL(ge_fix_train_walls, true, "Video",
                    "Train: steel plates on the locomotive's lower walls, which the game left untextured (magenta)");
uint32_t ge_train_wall_plate(uint8_t* base, uint32_t bound, uint32_t before) {
  constexpr uint32_t kPlate = 0x7E60A0E0u;  // 128x128 DXT1
  static uint32_t stage_seen = 0, plate = 0, searched = 0;
  const uint32_t stage = LD32(base, GE_CURRENT_STAGE);
  if (stage != stage_seen) {  // a new level: its textures are new objects
    stage_seen = stage;
    plate = searched = 0;
  }
  if (stage != 0x19u || base[0x82F0DF11u] != 0 || !bound || !before || !REXCVAR_GET(ge_fix_train_walls)) return 0;
  const GeTexInfo t = ge_tex_info(base, bound);
  if (t.fmt != 6 || t.width != 4 || t.height != 4 || !t.data) return 0;
  for (uint32_t i = 0; i < 16; i += 4) {
    if (LD32(base, t.data + i) != 0xFFFF00FFu) return 0;
  }
  if (plate || searched == before) return plate;
  searched = before;
  for (int k = -64; k <= 64 && !plate; ++k) {
    const uint32_t other = before + uint32_t(k * 0x80);
    const GeTexInfo o = ge_tex_info(base, other);
    if (o.fmt == 18 && o.width == 128 && o.height == 128 && o.data && ge_tex_hash(base, o) == kPlate) plate = other;
  }
  if (plate) REXKRNL_INFO("GETRAINWALLS stand-in {:08X} -> plate {:08X}", bound, plate);
  return plate;
}

namespace ge { uint32_t PlastiqueTexture(); }  // ge_plastique.cpp: while it draws its block
namespace ge { uint32_t SharperTexture(uint8_t* base, uint32_t texture); }  // ge_sharper.cpp
namespace ge { uint32_t CaiusTexture(uint8_t* base, uint32_t texture); }  // ge_caius_crates.cpp: while it draws one of its crates

void ge_jungle_set_texture(PPCRegister& r5) {
  if (const uint32_t block = ge::PlastiqueTexture(); block && r5.u32) {
    r5.u64 = block;
    return;
  }
  if (const uint32_t word = ge::CaiusTexture(rex::system::kernel_state()->memory()->virtual_membase(), r5.u32)) {
    r5.u64 = word;
    return;
  }
  if (r5.u32 && ge_egypt_set_texture(rex::system::kernel_state()->memory()->virtual_membase(), r5)) return;
  if (r5.u32 && ge_egypt_palm_set_texture(rex::system::kernel_state()->memory()->virtual_membase(), r5)) return;
  if (r5.u32 && ge_aztec_door_set_texture(rex::system::kernel_state()->memory()->virtual_membase(), r5)) return;
  if (r5.u32 && ge_aztec_set_texture(rex::system::kernel_state()->memory()->virtual_membase(), r5)) return;
  if (const uint32_t big = ge::SharperTexture(rex::system::kernel_state()->memory()->virtual_membase(), r5.u32)) {
    r5.u64 = big;
    return;
  }
  // The level's checker objects (it has two) and the leaf each one becomes.
  struct Swap { uint32_t missing, leaf; };
  static Swap swaps[4];
  static uint32_t count = 0, stage_seen = 0, last_other = 0;
  const uint32_t tex = r5.u32;
  if (!tex || !REXCVAR_GET(ge_fix_jungle_plants)) return;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  const uint32_t stage = LD32(base, GE_CURRENT_STAGE);
  if (stage != stage_seen) {  // a new level: its textures are new objects
    stage_seen = stage;
    count = last_other = 0;
  }
  if (stage != GE_STAGE_JUNGLE || tex == last_other) return;
  for (uint32_t i = 0; i < count; ++i) {
    if (swaps[i].missing == tex) {
      if (swaps[i].leaf) r5.u64 = swaps[i].leaf;
      return;
    }
  }
  if (count == 4 || !ge_is_missing_texture(base, tex)) {
    last_other = tex;  // the cheap test above skips it next time in a row
    return;
  }
  uint32_t want_w = 0, want_h = 0, leaf = 0;
  std::sscanf(REXCVAR_GET(ge_jungle_plant_texture).c_str(), "%ux%u", &want_w, &want_h);
  for (uint32_t k = 1; k <= 64 && !leaf; ++k) {
    for (const uint32_t other : {tex - k * 0x80u, tex + k * 0x80u}) {
      const GeTexInfo t = ge_tex_info(base, other);
      if ((t.fmt == 18 || t.fmt == 19 || t.fmt == 20) && t.width == want_w && t.height == want_h && t.data) {
        leaf = other;
        break;
      }
    }
  }
  swaps[count++] = {tex, leaf};
  REXKRNL_INFO("GEJUNGLE missing-texture object {:08X} -> leaf {:08X} ({})", tex, leaf,
               REXCVAR_GET(ge_jungle_plant_texture));
  if (leaf) r5.u64 = leaf;
}

// Screen Ratio (the game's Other Settings row is hidden): profile option 12 =
// 16:9, 13 = 21:9, neither = 4:3. ge_screen_ratio (Help & Options > Display) picks
// it; on Auto it follows the window's shape: a window close to 4:3 gets 4:3,
// one about as wide as 21:9 (fullscreen on an ultrawide screen, or a window
// stretched that far) gets 21:9, one about as wide as 32:9 (a super-ultrawide
// screen) gets 32:9, anything else 16:9. The game shapes its 16:9 frame for the
// chosen TV, so the frame is presented at that shape too (4:3, 21:9 and 32:9;
// 16:9 is the frame's own), with bars where the window differs.
//
// Screens sold as 21:9 are a little wider than that (3440x1440 is 2.39,
// 2560x1080 2.37, 3840x1600 2.4), which left thin bars at the sides. So with
// 21:9, on Auto or chosen, a mission takes the window's own shape when the
// window is an ultrawide one (2.2 to 2.9), and fills it edge to edge.
//
// Those shapes and 32:9 are the game's own 21:9 mode made wider: the game keeps option 13 and
// takes its 21:9 code paths, and four hooks swap the one shape-specific
// number each of those paths uses (see ge_wide_*). The game asks for the
// picture's shape through one getter (sub_820C32B8: 4/3, 16/9 or 21/9), and the
// view, HUD and split-screen layouts all follow that number.
REXCVAR_DEFINE_STRING(ge_screen_ratio, "auto", "Video",
                      "Screen ratio: auto (follow the window's shape), 4:3, 16:9, 21:9 or 32:9");
// The picture's shape in a mission when the game's 21:9 mode is made wider (or
// narrower) than 21:9: 32/9, or an ultrawide window's own. 0 = the game's own numbers.
std::atomic<float> g_wide_shape{0.0f};
constexpr double kGameWideShape = 21.0 / 9.0;
// Window shape -> ratio for Auto: 0 4:3, 1 16:9, 2 21:9, 3 32:9. 2.9 sits
// between 21:9 screens (2.33 to 2.39) and 32:9 ones (3.56).
int ge_ratio_for_window(float aspect) {
  return aspect < 1.55f ? 0 : aspect < 2.2f ? 1 : aspect < 2.9f ? 2 : 3;
}

// The picture's shape, sub_820C32B8: its 21:9 return (lfs f1 at 0x820C330C)
// becomes the shape in use.
void ge_wide_aspect(PPCRegister& f1) {
  if (const float shape = g_wide_shape.load(std::memory_order_relaxed); shape > 0.0f) f1.f64 = static_cast<double>(shape);
}
// The pause watch's own perspective (sub_820C4A68 picks 4/3, 16/9 or 21/9
// inline; its 21:9 load is at 0x820C4C48).
void ge_wide_watch_aspect(PPCRegister& f2) {
  if (const float shape = g_wide_shape.load(std::memory_order_relaxed); shape > 0.0f) f2.f64 = static_cast<double>(shape);
}
// The pause watch at 32:9. Raising the watch brings Bond's arm up at the
// game's 60 degree view, then zooms in on the face. The arm model stops just
// past the elbow: 21:9 is wide enough to leave that end off the left of the
// picture, 32:9 is not. The game draws the hands in a second pass with their
// own projection (sub_8209EC28's second view loop sets it from the view's FOV
// at bondview+4728 through sub_8210E310, the call at 0x8209EEA4), so at 32:9
// that pass alone gets a narrower FOV while the arm is up: the arm looks held
// closer to the eye and reaches a little further across the 32:9 picture than
// it does across a 21:9 one, while the level keeps the full 32:9 view (no zoom). The
// view stays centred on the watch, so the watch keeps its place. Once the
// zoom is narrower than that (about 39 degrees) nothing changes, so the open
// watch is the game's own. Eased in and out over about an eighth of a second
// as the arm comes up (states 3-7, 12; 1, 2 and 8 move the gun).
//
// Weapon FOV (Display; ge_weapon_fov, issue #37) uses the same pass: the gun and
// hands alone are drawn with a wider view, so they look smaller and further off;
// the level, the crosshair and where shots go stay as they are. A zoomed view
// widens the gun by the same proportion. Not while the watch arm is up. The view
// also keeps the FOV for its crosshair and culling maths (player+4440..4552), so
// ge_view_turn_end sets the real one again once the hands are drawn.
REXCVAR_DEFINE_INT32(ge_weapon_fov, 60, "Video",
                     "Field of view the gun and hands are drawn with, in degrees (60 = original); the level's view stays")
    .range(60, 80);  // wider shows where some models end (D5K stock, watch laser arms)
static double g_hands_view_fov = 0.0;  // the view's own FOV while the hands are drawn with another

void ge_wide_watch_hands(PPCRegister& f1) {
  using clock = std::chrono::steady_clock;
  static double blend = 0.0;
  static clock::time_point last{};
  const clock::time_point now = clock::now();
  const double dt = last.time_since_epoch().count() == 0
                        ? 0.0
                        : std::min(0.1, std::chrono::duration<double>(now - last).count());
  last = now;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  const uint32_t player = LD32(base, 0x82F1FAACu);
  const uint32_t cam = LD32(base, 0x8272D54Cu);
  const uint32_t st = player ? LD32(base, player + 0x2E8u) : 0u;
  const bool arm_up = (st >= 3 && st <= 7) || st == 12;
  blend = arm_up ? std::min(1.0, blend + dt / 0.125) : std::max(0.0, blend - dt / 0.125);
  g_hands_view_fov = 0.0;
  if (const int weapon = REXCVAR_GET(ge_weapon_fov); weapon > 60 && blend < 1.0 && f1.f64 > 0.0) {
    constexpr double kHalfDegree = 3.14159265358979323846 / 360.0;
    const double wider = std::tan(std::min(weapon, 80) * kHalfDegree) / std::tan(60.0 * kHalfDegree);
    const double scale = 1.0 + (wider - 1.0) * (1.0 - blend);
    g_hands_view_fov = f1.f64;
    f1.f64 = static_cast<double>(static_cast<float>(std::atan(std::tan(f1.f64 * kHalfDegree) * scale) / kHalfDegree));
  }
  if (blend <= 0.0 || !cam || !(g_wide_shape.load(std::memory_order_relaxed) > 0.0f)) return;
  const double aspect = LDF32(base, cam + 12u);  // this view's shape (split-screen views are not this wide)
  if (!(aspect > 2.34)) return;
  constexpr double kHalf = 3.14159265358979323846 / 360.0;
  // 32:9: a little narrower than 21:9 (2.33), which itself only just hides the end.
  // An ultrawide screen's 2.37 to 2.4: exactly what 21:9 shows, so the arm looks as it does there.
  const double max_across = std::tan(60.0 * kHalf) * (aspect < 2.9 ? kGameWideShape : 2.15);
  const double across = std::tan(f1.f64 * kHalf) * aspect;
  if (across <= max_across) return;
  const double want = across + (max_across - across) * blend;
  f1.f64 = static_cast<double>(static_cast<float>(std::atan(want / aspect) / kHalf));
}
// Aiming with a gamepad (sub_820B99E8 -> sub_820A4828): the stick moves the
// crosshair across a part of the screen's width, 0.75 of it in 16:9 and 0.8333
// in 21:9 (lfs f0 at 0x820BBBFC). A wider shape keeps 21:9's reach in degrees (the same
// part of the view as 21:9), not in screen widths, so aiming feels the same
// and the crosshair does not wander off to the edges of a very wide screen.
void ge_wide_aim_reach(PPCRegister& f0) {
  if (const float shape = g_wide_shape.load(std::memory_order_relaxed); shape > 0.0f)
    f0.f64 = static_cast<double>(static_cast<float>(f0.f64 * (kGameWideShape / shape)));
}

// The health and armour bars shown when Bond is hit (sub_820B3338) are drawn
// in a fixed 1600x1200 view (left -800, right 800 in f3/f4 for sub_8238B608),
// whatever the screen's shape, so the game's wide modes stretch them with the
// picture: at 21:9 they are 1.3x as wide as at 16:9, and at 32:9 they would be
// 2x. That view is widened as the picture is (32/21 at 32:9), so the bars keep their 21:9 size and
// place (the same distance from the middle as on a 21:9 screen).
void ge_wide_health_bars(PPCRegister& f3, PPCRegister& f4) {
  const float shape = g_wide_shape.load(std::memory_order_relaxed);
  if (!(shape > 0.0f)) return;
  f3.f64 = static_cast<double>(static_cast<float>(f3.f64 * (shape / kGameWideShape)));
  f4.f64 = static_cast<double>(static_cast<float>(f4.f64 * (shape / kGameWideShape)));
}

void ge_screen_ratio_tick(uint8_t* base) {
  static int countdown = 0;
  static int shown = -1;
  static int polls = 0, applied_at = -1;
  ++polls;
  if (polls == 1) REXKRNL_INFO("GEBOOTCOVER first poll");
  // Lift the boot cover a few frames after the ratio is set (so the corrected
  // frame is what shows), or after about seven seconds whatever happens.
  if (rex::cvar::GetFlagByName("ge_boot_cover") == "true" &&
      ((applied_at >= 0 && polls - applied_at >= 45) || polls > 420)) {
    rex::cvar::SetFlagByName("ge_boot_cover", "false");
    REXKRNL_INFO("GEBOOTCOVER lifted at poll {} (ratio set at {})", polls, applied_at);
  }
  static std::string last_chosen;
  if (REXCVAR_GET(ge_screen_ratio) != last_chosen) {  // a new choice applies at once
    last_chosen = REXCVAR_GET(ge_screen_ratio);
    countdown = 0;
  }
  if (--countdown > 0) return;
  countdown = 30;
  const uint32_t profile = LD32(base, 0x83088228u);
  if (!profile || base[profile + 1358u] == 0) return;
  HWND hwnd = g_game_hwnd_for_resize();
  RECT rc;
  if (!hwnd || !GetClientRect(hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0) return;
  const float aspect = static_cast<float>(rc.right) / static_cast<float>(rc.bottom);
  int ratio = ge_ratio_for_window(aspect);  // 0 4:3, 1 16:9, 2 21:9, 3 32:9
  const std::string chosen = REXCVAR_GET(ge_screen_ratio);
  if (chosen == "4:3") ratio = 0;
  else if (chosen == "16:9") ratio = 1;
  else if (chosen == "21:9") ratio = 2;
  else if (chosen == "32:9") ratio = 3;
  // The game's own 21:9 front-end squeezes the menus into part of the frame
  // and leaves the rest black, so the menus stay 16:9 (with side bars on an
  // ultrawide window); missions use 21:9 or 32:9.
  if (ratio >= 2 && LD32(base, GE_CURRENT_STAGE) == GE_TITLE_STAGE) ratio = 1;
  const uint32_t word = LD32(base, profile + 0x298u);
  const uint32_t want = (word & ~0x3000u) | (ratio >= 2 ? 0x2000u : ratio == 1 ? 0x1000u : 0u);
  // 21:9 in an ultrawide window: the window's own shape (see above).
  const bool fill = ratio == 2 && ge_ratio_for_window(aspect) == 2;
  // The shape goes in with the option bit, so the game never sees one without
  // the other.
  g_wide_shape.store(ratio == 3 ? 32.0f / 9.0f : fill ? aspect : 0.0f, std::memory_order_relaxed);
  if (want != word) ST32(base, profile + 0x298u, want);
  static int fill_w = 0, fill_h = 0;  // the window the shape was taken from (0 = not taken from it)
  const int fw = fill ? static_cast<int>(rc.right) : 0, fh = fill ? static_cast<int>(rc.bottom) : 0;
  if (ratio == shown && fw == fill_w && fh == fill_h) return;
  shown = ratio;
  fill_w = fw;
  fill_h = fh;
  if (applied_at < 0) {
    applied_at = polls;
    REXKRNL_INFO("GEBOOTCOVER first ratio at poll {}", polls);
  }
  static const char* const kX[] = {"4", "0", "21", "32"};
  static const char* const kY[] = {"3", "0", "9", "9"};
  static const char* const kName[] = {"4:3", "16:9", "21:9", "32:9"};
  rex::cvar::SetFlagByName("present_aspect_x", fill ? std::to_string(fw) : std::string(kX[ratio]));
  rex::cvar::SetFlagByName("present_aspect_y", fill ? std::to_string(fh) : std::string(kY[ratio]));
  REXKRNL_INFO("GERATIO window {}x{} -> screen ratio {}{}", rc.right, rc.bottom, kName[ratio],
               fill ? " (the window's own shape)" : "");
}

// Watch Options tab: Crosshair is added as draw row 3 (selection 5) and the
// game's rows from Show Aim Crosshair down move one place (ge_native_menu.cpp);
// Screen Letterbox and Screen Ratio are not drawn (the row loop in sub_820C61A8,
// checked at 0x820C69F8, stops after draw row 8) and up/down wraps within
// selections 0..10 (sub_820C3780, 0x820C3840).
namespace ge { void WatchCrosshairRow(uint8_t* base); }
void ge_watch_hide_ratio_draw(PPCRegister& r27) {
  if (r27.s32 == 2) {
    uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
    ge::WatchCrosshairRow(base);
  } else if (r27.s32 == 8) {
    uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
    // Entering the tab from below selects 11 (Screen Ratio): use 10.
    if (LD32(base, 0x82F1F978u) == 11u) ST32(base, 0x82F1F978u, 10u);
  } else if (r27.s32 > 8) {
    r27.u64 = 10;
  }
}
void ge_watch_hide_ratio_nav(PPCRegister& r11) {
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  if (r11.s32 > 10) r11.u64 = 0;
  else if (r11.s32 < 0) r11.u64 = 10;
  else return;
  ST32(base, 0x82F1F978u, r11.u32);
}

// Watch fit (#34). The pause watch zooms its camera to a different vertical
// FOV per tab (rodata 0x82003D60 main 5.9, 0x82003D64 Controls/Options 3.95,
// 0x82003D68 Equipment/Briefing 4.6; set through sub_820B14A0, which eases
// bondview+4716 to the target in +4724), and the tab's page is drawn flat on
// top through three 2D transforms (the 640x480 ortho at 0x8308ED50 for tab bars
// and boxes, the clip matrix at 0x82F0E7A0 for text, and the per-draw copy at
// 0x830B7B30 for pictures, see below). Zoomed that far,
// the health and armour arcs on the bezel run off the top and bottom of the
// picture (on every renderer, graphics mode and screen ratio: the vertical
// view is the same in all of them; the 360 build did the same). With
// ge_watch_fit the watch never zooms closer than kWatchFitFov, where both arcs
// fit, and the 2D page is shrunk about the centre by the same amount, so it
// still sits on the face as the game laid it out.
REXCVAR_DEFINE_BOOL(ge_watch_fit, true, "Video",
                    "Pause watch: keep the health and armour arcs on screen on every tab "
                    "(off = the game's own closer zoom on Equipment, Controls, Options and Briefing)");
// Degrees; arcs fit with a small margin at any width. A float's 6.3:
// the menu only opens once the view, a float, equals its target exactly.
constexpr double kWatchFitFov = 6.3f;
float g_watch_fit_scale = 1.0f;        // 2D page scale in use (1 = the game's own)

// sub_820B14A0 sets the zoom target in f1 on a tab change. Only while the watch
// is up (bondview+0x2E8), so a zoom of any other kind is never touched.
void ge_watch_zoom_target(PPCRegister& f1) {
  if (!REXCVAR_GET(ge_watch_fit) || f1.f64 >= kWatchFitFov) return;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  const uint32_t player = LD32(base, 0x82F1FAACu);
  if (player && LD32(base, player + 0x2E8u) != 0u) f1.f64 = kWatchFitFov;
}

// Raising the watch zooms to the open tab's own view, which sub_820B1548 asks
// for here (its only caller). It has to end at the fit as well: it used to go on
// to the game's closer view, and the view then moved back out to the fit just as
// the menu came up (issue #64).
extern "C" REX_FUNC(sub_820C35E8) {
  __imp__sub_820C35E8(ctx, base);
  if (REXCVAR_GET(ge_watch_fit) && ctx.f1.f64 < kWatchFitFov) ctx.f1.f64 = kWatchFitFov;
}

// 2D matrices the watch page draws through that the game sets now and then
// (not every frame): the 640x480 ortho at 0x8308ED50 (boxes, tab bars).
// Row-major, clip = v * M, so scaling
// columns 0 and 1 shrinks the picture about its centre.
struct WatchFitMatrix {
  uint32_t addr;
  uint32_t original[8];  // columns 0 and 1 of the four rows, as the game set them
  uint32_t written[8];   // what we stored, to notice the game setting it again
  bool applied;
};
WatchFitMatrix g_watch_fit_mats[] = {{0x8308ED50u, {}, {}, false}};

void ge_watch_fit_matrix(uint8_t* base, WatchFitMatrix& mat, float k) {
  auto cell = [&](int i) { return mat.addr + static_cast<uint32_t>((i / 2) * 16 + (i % 2) * 4); };
  if (k >= 1.0f) {
    if (mat.applied) {
      for (int i = 0; i < 8; ++i)
        if (LD32(base, cell(i)) == mat.written[i]) ST32(base, cell(i), mat.original[i]);
      mat.applied = false;
    }
    return;
  }
  bool ours = mat.applied;
  for (int i = 0; ours && i < 8; ++i) ours = LD32(base, cell(i)) == mat.written[i];
  if (!ours)  // first time, or the game set it again: that is the original now
    for (int i = 0; i < 8; ++i) mat.original[i] = LD32(base, cell(i));
  for (int i = 0; i < 8; ++i) {
    float v;
    std::memcpy(&v, &mat.original[i], 4);
    v *= k;
    std::memcpy(&mat.written[i], &v, 4);
    ST32(base, cell(i), mat.written[i]);
  }
  mat.applied = true;
}

// Runs every input poll: works out the page scale while the single-player watch
// is open (1 otherwise) and applies it to the matrices above.
void ge_watch_fit_tick(uint8_t* base) {
  const bool single_player = LD32(base, ge::mp::kPlayerTable + 4u) == 0u;
  const uint32_t tab = LD32(base, 0x82F1F970u);
  const bool in_level = LD32(base, 0x82423E00u) != 90u;
  const uint32_t reader = in_level ? ge::coop::WatchReader(base) : 0u;  // online co-op
  const uint32_t player = reader ? reader : LD32(base, 0x82F1FAACu);
  const bool open = REXCVAR_GET(ge_watch_fit) && in_level && player && tab <= 4u &&
                    (reader || (single_player && LD32(base, 0x82F1E70Cu) == 1u));
  float k = 1.0f;
  if (open) {
    // The FOV the game laid this tab out for, read from its own table.
    const uint32_t slot = tab == 0u ? 0u : (tab == 2u || tab == 3u) ? 1u : 2u;
    const uint32_t bits = LD32(base, 0x82003D60u + slot * 4u);
    float design;
    std::memcpy(&design, &bits, 4);
    constexpr double kHalf = 3.14159265358979323846 / 360.0;
    if (design > 0.5f && design < kWatchFitFov)
      k = static_cast<float>(std::tan(design * kHalf) / std::tan(kWatchFitFov * kHalf));
  }
  if (k < 1.0f) {
    // Settled closer than the fit (a zoom set some other way): ease to the fit.
    auto f = [&](uint32_t a) { float v; const uint32_t b = LD32(base, a); std::memcpy(&v, &b, 4); return v; };
    const float t = f(player + 4708u), dur = f(player + 4712u), cur = f(player + 4716u);
    if (t >= dur && cur < static_cast<float>(kWatchFitFov) - 0.01f) {
      PPCContext* ctx; uint8_t* b2; getcb(ctx, b2); (void)b2;
      const PPCContext saved = *ctx;
      ctx->f1.f64 = kWatchFitFov;
      ctx->f2.f64 = 10.0;  // frames, like a short tab change
      const uint32_t current = LD32(base, 0x82F1FAACu);  // the Bond it zooms for
      ST32(base, 0x82F1FAACu, player);
      sub_820B14A0(*ctx, base);
      ST32(base, 0x82F1FAACu, current);
      *ctx = saved;
    }
  }
  g_watch_fit_scale = k;
  for (WatchFitMatrix& mat : g_watch_fit_mats) ge_watch_fit_matrix(base, mat, k);
}

// Text and pictures are drawn through another transform: the 2D clip matrix at
// 0x82F0E7A0 (row-major, 320x240 units in the 4:3 box), copied in every frame
// by sub_8209B7B8; each text draw hands it to the font (sub_8209B7D8) and the
// picture draws read it (sub_8209B7C8). Scaling its x and y columns after the
// copy shrinks text and pictures about the picture's centre like the boxes.
extern "C" REX_FUNC(sub_8209B7B8) {
  __imp__sub_8209B7B8(ctx, base);
  const float k = g_watch_fit_scale;
  if (k >= 1.0f) return;
  constexpr uint32_t m = 0x82F0E7A0u;
  for (uint32_t row = 0; row < 4u; ++row) {
    for (uint32_t col = 0; col < 2u; ++col) {
      const uint32_t a = m + (row * 4u + col) * 4u;
      float v;
      const uint32_t bits = LD32(base, a);
      std::memcpy(&v, &bits, 4);
      v *= k;
      uint32_t out;
      std::memcpy(&out, &v, 4);
      ST32(base, a, out);
    }
  }
}

// sub_820C4E38 draws the watch's own frame over every tab through the same 2D
// fallback, lined up with the watch model (it masks the bezel): leave it be.
bool g_watch_frame_drawing = false;
extern "C" REX_FUNC(sub_820C4E38) {
  g_watch_frame_drawing = true;
  __imp__sub_820C4E38(ctx, base);
  g_watch_frame_drawing = false;
}

// sub_820C4380 draws the watch model itself, health and armour arcs included
// (bondview+5000 / +6288), partly through the same 2D fallback: leave it be.
bool g_watch_model_drawing = false;
extern "C" REX_FUNC(sub_820C4380) {
  g_watch_model_drawing = true;
  __imp__sub_820C4380(ctx, base);
  g_watch_model_drawing = false;
}

// Boxes and pictures drawn through the game's own 2D draw (sub_820972F8 ->
// sub_82096BA8 and friends) set their transform with sub_8239C368, which copies
// the 64-byte matrix to 0x830B7B30 and applies it (0x8239C390, b sub_8239C180).
// While the watch fits, the page's own 2D transform is shrunk there before it is
// applied.
void ge_watch_fit_draw_matrix(PPCRegister& r3) {
  const float k = g_watch_fit_scale;
  if (k >= 1.0f || g_watch_model_drawing || g_watch_frame_drawing) return;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  constexpr uint32_t m = 0x830B7B30u;
  auto f = [&](uint32_t i) { float v; const uint32_t b = LD32(base, m + i * 4u); std::memcpy(&v, &b, 4); return v; };
  // Only the page's own 2D: the 320x240 ortho at 0x82F0CCC0 that the box and
  // picture draws fall back to. 0x82F0CD00 (0..1 full-picture quads, which put
  // the rendered watch on screen) and the 3D transforms are left alone.
  if (r3.u32 != 0x82F0CCC0u) return;
  for (uint32_t row = 0; row < 4u; ++row) {
    for (uint32_t col = 0; col < 2u; ++col) {
      const float v = f(row * 4u + col) * k;
      uint32_t out;
      std::memcpy(&out, &v, 4);
      ST32(base, m + (row * 4u + col) * 4u, out);
    }
  }
}

// The front-end menu crosshair in window pixels, for the overlay: on a window
// wider than 16:9 the front end is a 16:9 picture on our desk backdrop, and the
// game only draws the crosshair inside its picture, so the overlay draws the
// part that lies on the desk beside it (ge_postfx.cpp). The mouse may take the
// crosshair anywhere in the window (ge_menu_cursor_limits).
namespace ge {
// A place on the menus (440 x 330 units) as a point in a w x h window.
bool MenuPointInWindow(float w, float h, float menu_x, float menu_y, float& x, float& y) {
  const RECT rc{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
  const PictureRect box = ge_menu_rect(rc);
  if (box.w < 1.f || box.h < 1.f) return false;
  x = box.x + menu_x / 440.f * box.w;
  y = box.y + menu_y / 330.f * box.h;
  return true;
}
bool MenuCrosshairInWindow(float w, float h, float& x, float& y, float& unit_px) {
  auto* ks = rex::system::kernel_state();
  if (!ks || !ks->memory()) return false;
  uint8_t* base = ks->memory()->virtual_membase();
  if (LD32(base, GE_CURRENT_STAGE) != GE_TITLE_STAGE) return false;
  const RECT rc{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
  const PictureRect box = ge_menu_rect(rc);
  if (box.w < 1.f || box.h < 1.f) return false;
  // The game draws the crosshair's centre 6 units up and left of its position
  // (measured: 1280x360 window, crosshair at 470,60 -> centre at 906,59).
  constexpr float kCentreShift = 6.f;
  x = box.x + (LDF32(base, GE_MENU_XY) - kCentreShift) / 440.f * box.w;
  y = box.y + (LDF32(base, GE_MENU_XY + 4) - kCentreShift) / 330.f * box.h;
  unit_px = box.h / 330.f;
  return true;
}
}  // namespace ge

// The solo mission's time in 60ths of a second, for the speedrun timer
// (ge_speedrun.cpp); false when it is not to be drawn. It is the game's own level clock, the one the
// mission report gives in whole seconds: it starts when the player gets control
// (sub_820BDC80 counts it in first person only), stands still while the watch is
// up and in cutscenes, and starts again with the mission.
namespace ge {
bool MissionTime(uint32_t& ticks) {
  auto* ks = rex::system::kernel_state();
  if (!ks || !ks->memory()) return false;
  uint8_t* base = ks->memory()->virtual_membase();
  const uint32_t stage = LD32(base, GE_CURRENT_STAGE);
  if (stage == GE_TITLE_STAGE || stage >= 0x40u) return false;
  const uint32_t player = LD32(base, ge::mp::kPlayerTable);
  if (!player || LD32(base, ge::mp::kPlayerTable + 4u) != 0u || ge::coop::g_net) return false;  // solo only
  if (LD32(base, GE_PAUSE_FLAG) != 0u || LD32(base, player + GE_OFF_WATCH) != 0u) return false;  // under the watch
  ticks = LD32(base, 0x82F1F41Cu);
  return ticks != 0u;  // 0: the opening cutscene
}
}  // namespace ge

// Other Settings rows: see ge_other_rows_draw / ge_other_row_select in
// ge_native_menu.cpp (Screen Ratio hidden, Crosshair added).

// Crosshair (ge_crosshair): drawn by the overlay (ge_postfx.cpp) only while the
// local player is in control in a mission: not on the front end, paused (watch),
// in a cutscene or aiming (the game draws its own crosshair then).
namespace ge {
// One crosshair for each view of this PC (split screen has several), where that
// player's shots go, as fractions of the picture. Returns how many.
int Crosshairs(float (&at)[4][2]) {
  auto* ks = rex::system::kernel_state();
  if (!ks || !ks->memory()) return 0;
  uint8_t* base = ks->memory()->virtual_membase();
  const uint32_t stage = LD32(base, GE_CURRENT_STAGE);
  if (stage == GE_TITLE_STAGE || stage >= 0x40u) return 0;
  if (LD32(base, GE_PAUSE_FLAG) != 0u) return 0;
  const bool several = LD32(base, ge::mp::kPlayerTable + 4u) != 0u;  // players[1]
  if (several && (base[0x8272B3BDu] & 0x08u) != 0u) return 0;  // the match option Crosshairs Disabled
  int n = 0;
  for (uint32_t i = 0; i < ge::mp::kMaxPlayers && n < 4; ++i) {
    const uint32_t p = LD32(base, ge::mp::kPlayerTable + i * 4u);
    if (!p || ge_player_view(base, p) < 0) continue;
    if (LD32(base, p + GE_OFF_DISABLED) != 0u || LD32(base, p + GE_OFF_WATCH) != 0u ||
        LD32(base, p + GE_OFF_AIM_MODE) != 0u || LD32(base, p + GE_OFF_DEAD) != 0u || (several && LD32(base, p + 0x2044u) != 0u))  // +0x2044: paused
      continue;
    // Size at +0x900, top left corner at +0x904, in 320 x 240 units.
    const float w = LD16(base, p + 0x900u) / 320.f, h = LD16(base, p + 0x902u) / 240.f;
    const float x = LD16(base, p + 0x904u) / 320.f, y = LD16(base, p + 0x906u) / 240.f;
    const bool whole = !several || w <= 0.f || h <= 0.f || x + w > 1.01f || y + h > 1.02f ||
                       (w > 0.9f && x < 0.05f && std::fabs(y + h * 0.5f - 0.5f) < 0.02f);
    // Shots go to the game's own crosshair (sub_820A49A0), which it keeps when not
    // aiming too: -1..1 across the view, 0 in the middle. Weapon Sway drifts it as
    // the player turns, and auto-aim moves it to its target (issue #26).
    float ch_x = LDF32(base, p + GE_OFF_CH_X), ch_y = LDF32(base, p + GE_OFF_CH_Y);
    ch_x = std::isfinite(ch_x) ? std::clamp(ch_x, -1.f, 1.f) : 0.f;
    ch_y = std::isfinite(ch_y) ? std::clamp(ch_y, -1.f, 1.f) : 0.f;
    const float view_w = whole && w <= 0.9f ? 1.f : w, view_h = whole && h <= 0.5f ? 1.f : std::min(h, 1.f);
    at[n][0] = (whole ? 0.5f : x + w * 0.5f) + ch_x * 0.5f * view_w;
    at[n][1] = (whole ? 0.5f : y + h * 0.5f) + ch_y * 0.5f * view_h;
    ++n;
  }
  return n;
}
}  // namespace ge

void ge_unlock_all_tick(uint8_t* base) {
  // Checked about once a second: the save is read into the profile after it
  // appears, so a single early write would be overwritten.
  static int countdown = 0;
  if (!REXCVAR_GET(ge_unlock_all) || --countdown > 0) return;
  countdown = 60;
  const uint32_t profile = LD32(base, 0x83088228u);  // first signed-in profile
  if (!profile || base[profile + 1358u] == 0) return;
  const uint32_t save = profile + 792u;
  bool changed = false;
  for (uint32_t difficulty = 0; difficulty < 3; ++difficulty) {
    for (uint32_t stage = 0; stage < 20; ++stage) {
      const uint32_t bit = (difficulty * 20u + stage) * 10u;
      const uint32_t at = save + 10u + bit / 8u;
      const uint32_t shift = 16u - 10u - (bit % 8u);  // within a 16-bit window
      uint32_t window = (static_cast<uint32_t>(base[at]) << 8) | base[at + 1u];
      if (((window >> shift) & 0x3FFu) != 0) continue;  // already completed
      window |= 0x3FFu << shift;
      base[at] = static_cast<uint8_t>(window >> 8);
      base[at + 1u] = static_cast<uint8_t>(window);
      changed = true;
    }
  }
  if (!(base[save] & 1u)) { base[save] |= 1u; changed = true; }
  const uint8_t cheats[3] = {0xFF, 0xFF, 0x0F};
  for (uint32_t i = 0; i < 3; ++i) {
    if ((base[save + 6u + i] & cheats[i]) != cheats[i]) {
      base[save + 6u + i] |= cheats[i];
      changed = true;
    }
  }
  if (!changed) return;
  base[profile + 1600u] = 1;
  REXKRNL_INFO("GEUNLOCK profile {:08X}: all missions, 007 mode and cheats unlocked", profile);
}

// ===========================================================================
// Keyboard buttons -> guest gamepad. The right stick (look) is the mouse; every
// other controller input is mapped to a rebindable keyboard key here, injected
// into the polled gamepad buffer so it works alongside a real pad. We do this
// ourselves (not via the SDK's MnK driver) so it can't fight the mouse capture.
//
// Slot-0 gamepad buffer (filled by XamInputGetState in ge_input_poll_controllers,
// Xbox360 big-endian): +0 buttons(u16), +2 LT, +3 RT, +4 LX(s16), +6 LY(s16).
// ===========================================================================
namespace {
constexpr uint32_t GE_PAD0 = 0x830C8B9Cu;  // unk_830C8B9C, slot-0 gamepad

// XInput button bits (match the masks the guest unpacks).
constexpr uint16_t BTN_DPAD_UP = 0x0001, BTN_DPAD_DOWN = 0x0002, BTN_DPAD_LEFT = 0x0004,
                   BTN_DPAD_RIGHT = 0x0008, BTN_START = 0x0010, BTN_BACK = 0x0020,
                   BTN_LTHUMB = 0x0040, BTN_RTHUMB = 0x0080, BTN_LSHOULDER = 0x0100,
                   BTN_RSHOULDER = 0x0200, BTN_A = 0x1000, BTN_B = 0x2000, BTN_X = 0x4000,
                   BTN_Y = 0x8000;

// Test-only input pipe (ge_debug_input_file, empty = off). The game polls the
// named text file; each new line is one pad press (A B X Y START BACK UP DOWN
// LEFT RIGHT LB RB LT RT) or WAIT, played back one at a time as a press held
// for a few polls then a gap. Lines are read once, so appending more lines
// drives the game step by step. It writes the guest pad directly, so it works
// without focus and never sends keystrokes to Windows. Used to drive two
// copies of the game for multiplayer tests on one PC.
REXCVAR_DEFINE_STRING(ge_debug_input_file, "", "Debug",
                      "Test-only: text file of pad presses to play back (empty = off)");

int g_test_aim = 0;  // test pipe: "AIM=n" holds aim (left trigger) for n polls
bool g_test_menu_xy = false;  // test pipe: "MENUXY=x,y" places the menu crosshair
float g_test_menu_x = 0.f, g_test_menu_y = 0.f;
bool g_test_kill_other = false;
bool g_test_die = false;  // test pipe: "DIE" kills this PC's player (ge_view_turn_begin)
int g_test_hurt = 0;  // test pipe: "HURT=n" hits this PC's player for n/100 (ge_view_turn_begin)
float g_test_harm = 0.f;  // test pipe: "HARM=x" damages this PC's player as a guard's shot would (online: told to all)
int g_test_shoot = -1;  // test pipe: "SHOOT=n" this PC's player hits player n (0 = the first) with a deadly shot
int g_test_fire = 0;  // test pipe: "FIRE=n" pulls the right trigger n times (12 polls each)
int g_test_mouse_dx = 0, g_test_mouse_dy = 0, g_test_mouse_polls = 0;  // test pipe: "MOUSE=dx,dy,polls"

struct GeScriptPress {
  uint16_t buttons = 0;
  uint8_t lt = 0, rt = 0;
  int16_t lx = 0, ly = 0;
  int16_t rx = 0, ry = 0;
  int hold = 6;  // polls the press lasts
};
std::deque<GeScriptPress> g_script_queue;
// Test pads 2-4 (ge_debug_pads): words prefixed "P2:" .. "P4:" go to their
// own queue; XamInputGetState answers for those users from it (below).
REXCVAR_DEFINE_INT32(ge_debug_pads, 1, "Debug",
                     "Test-only: pads the input pipe drives (2-4 adds pads for users 2-4, words P2: .. P4:)")
    .range(1, 4);
struct GeExtraPad {
  std::deque<GeScriptPress> queue;
  GeScriptPress current;
  int phase = 0;
};
GeExtraPad g_extra_pads[3];
// Test-only watch click from the pipe: "CLICK=x,y" in 1280x720 units.
bool g_test_click = false;
bool g_test_menu_click = false;  // the same click, for front-end menus
float g_test_click_x = 0.f, g_test_click_y = 0.f;
uint64_t g_script_read_pos = 0;
int g_script_phase = 0;  // >0 holding, <0 gap
GeScriptPress g_script_current;
std::chrono::steady_clock::time_point g_script_last_read{};

// Test pipe "CAPTURE=<name>": the SDK presenter's latest guest output (what is
// on screen before scaling and the PC menus; either renderer, after the native
// renderer's hand-off to the presenter) -> <exe>\screenshots\<name>.bmp.
void ge_capture_presenter_output(const std::string& raw_name) {
  std::string name;
  for (char c : raw_name) name += (std::isalnum(uint8_t(c)) || c == '-' || c == '_') ? c : '_';
  auto* ks = rex::system::kernel_state();
  auto* gs = ks && ks->emulator() ? ks->emulator()->graphics_system() : nullptr;
  rex::ui::Presenter* presenter = gs ? gs->presenter() : nullptr;
  rex::ui::RawImage image;
  if (!presenter || !presenter->CaptureGuestOutput(image) || !image.width || !image.height) {
    REXLOG_WARN("GE capture {}: no presenter output to capture", name);
    return;
  }
#if defined(_WIN32)
  wchar_t exe[MAX_PATH];
  const std::filesystem::path exe_path(std::wstring(exe, exe + GetModuleFileNameW(nullptr, exe, MAX_PATH)));
#else
  std::error_code ec;
  const std::filesystem::path exe_path = std::filesystem::read_symlink("/proc/self/exe", ec);
#endif
  const std::filesystem::path dir = exe_path.parent_path() / "screenshots";
  std::error_code dir_ec;
  std::filesystem::create_directories(dir, dir_ec);
  const std::filesystem::path path = dir / (name + ".bmp");
#if defined(_WIN32)
  FILE* f = _wfopen(path.c_str(), L"wb");
#else
  FILE* f = std::fopen(path.c_str(), "wb");
#endif
  if (f) {
    const uint32_t w = image.width, h = image.height, line = (w * 3 + 3) & ~3u, size = line * h;
    uint8_t hd[54] = {'B', 'M'};
    auto put = [&](int at, uint32_t v) { std::memcpy(hd + at, &v, 4); };
    put(2, 54 + size); put(10, 54); put(14, 40); put(18, w); put(22, uint32_t(-int32_t(h)));
    hd[26] = 1; hd[28] = 24; put(34, size);
    std::fwrite(hd, 1, 54, f);
    std::vector<uint8_t> out(line, 0);
    for (uint32_t y = 0; y < h; ++y) {
      const uint8_t* src = image.data.data() + size_t(y) * image.stride;  // R8 G8 B8 X8
      for (uint32_t x = 0; x < w; ++x) {
        out[x * 3 + 0] = src[x * 4 + 2];
        out[x * 3 + 1] = src[x * 4 + 1];
        out[x * 3 + 2] = src[x * 4 + 0];
      }
      std::fwrite(out.data(), 1, line, f);
    }
    std::fclose(f);
  }
  REXLOG_INFO("GE capture {} {}x{}: {}", f ? "saved" : "FAILED", image.width, image.height, path.string());
}

void ge_frame_script_word(const std::string& word);  // below (frame script)

void ge_script_read_new_lines() {
  const std::string path = REXCVAR_GET(ge_debug_input_file);
  if (path.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  if (now - g_script_last_read < std::chrono::milliseconds(100)) return;
  g_script_last_read = now;
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return;
  std::fseek(f, 0, SEEK_END);
  const long size = std::ftell(f);
  if (size > 0 && static_cast<uint64_t>(size) > g_script_read_pos) {
    std::string text(static_cast<size_t>(size - g_script_read_pos), '\0');
    std::fseek(f, static_cast<long>(g_script_read_pos), SEEK_SET);
    const size_t got = std::fread(text.data(), 1, text.size(), f);
    text.resize(got);
    // Only consume complete lines.
    const size_t last_nl = text.rfind('\n');
    if (last_nl != std::string::npos) {
      text.resize(last_nl + 1);
      g_script_read_pos += text.size();
      size_t start = 0;
      while (start < text.size()) {
        size_t end = text.find('\n', start);
        std::string word = text.substr(start, end - start);
        start = end + 1;
        while (!word.empty() && (word.back() == '\r' || word.back() == ' ')) word.pop_back();
        GeScriptPress press;
        int pad = 0;  // "P2:A" = pad 2's A
        if (word.size() > 3 && word[0] == 'P' && word[1] >= '2' && word[1] <= '4' && word[2] == ':') {
          pad = word[1] - '1';
          word = word.substr(3);
        }
        if (word.rfind("POKE8=", 0) == 0) {  // test: POKE8=address,value (hex) writes one guest byte
          unsigned addr = 0, value = 0;
          if (std::sscanf(word.c_str() + 6, "%x,%x", &addr, &value) == 2 && addr >= 0x40000000u && addr < 0x84000000u) {  // heap (player structs) too
            rex::system::kernel_state()->memory()->virtual_membase()[addr] = uint8_t(value);
            REXKRNL_INFO("GESCRIPT poke {:08X} = {:02X}", addr, value);
          }
          continue;
        }
        if (word == "FARM" || word == "FEND" || word.rfind("FIN=", 0) == 0 || word.rfind("FPEEK=", 0) == 0 ||
            word.rfind("FSEED=", 0) == 0) {
          ge_frame_script_word(word);  // test: frame script (input and snapshots at exact level frames)
          continue;
        }
        if (word == "TRACE") {  // test: the native renderer logs the next frame's draws
          rex::cvar::SetFlagByName("gpu_native_trace_frame", "-1");
          continue;
        }
        if (word == "DIE") {  // test: this PC's player dies at its next view turn
          g_test_die = true;
          continue;
        }
        if (word.rfind("HURT=", 0) == 0) {  // test: a hit of n/100 on this PC's player (damage HUD)
          g_test_hurt = std::atoi(word.c_str() + 5);
          continue;
        }
        if (word.rfind("HARM=", 0) == 0) {  // test: this PC's player takes damage (1 = full health)
          g_test_harm = static_cast<float>(std::atof(word.c_str() + 5));
          continue;
        }
        if (word.rfind("SHOOT=", 0) == 0) {  // test: a deadly hit on player n by this PC's player
          g_test_shoot = std::atoi(word.c_str() + 6);
          continue;
        }
        if (word == "ENDMATCH") {  // test: the host's match ends now, as at the time limit (sub_8217FF98)
          REX_KERNEL_MEMORY()->virtual_membase()[0x830878F4u] = 1;
          continue;
        }
        if (word == "KILLOTHER") {  // test: the other PC's player dies here (as a kill would)
          g_test_kill_other = true;
          continue;
        }
        if (word == "READY") {  // test: toggle ready in the LAN lobby
          ge::TestToggleReady();
          continue;
        }
        if (word.rfind("STALL=", 0) == 0) {  // test: hold the game thread, like a level load
          Sleep(static_cast<DWORD>(std::atoi(word.c_str() + 6)));
          continue;
        }
        if (word.rfind("TEXT=", 0) == 0) {  // test: type into the text field being edited
          ge::TestEnterText(word.substr(5));
          continue;
        }
        if (word.rfind("NAME=", 0) == 0) {  // test: rename as the Online page does
          rex::cvar::SetFlagByName("ge_username", word.substr(5));
          ge::ApplyPlayerName(word.substr(5));
          continue;
        }
        if (word.rfind("MENUXY=", 0) == 0) {  // test: put the front-end menu crosshair at x,y (menu units, 440x330)
          if (std::sscanf(word.c_str() + 7, "%f,%f", &g_test_menu_x, &g_test_menu_y) == 2) g_test_menu_xy = true;
          continue;
        }
        if (word.rfind("POINTER=", 0) == 0) {
          if (std::sscanf(word.c_str() + 8, "%f,%f", &g_test_pointer_x, &g_test_pointer_y) == 2)
            g_test_pointer = true;
          continue;
        }
        if (word.rfind("KEY=", 0) == 0 || word.rfind("KEYUP=", 0) == 0) {
          const bool down = word[3] == '=';
          g_test_keys[std::strtoul(word.c_str() + (down ? 4 : 6), nullptr, 16) & 0xFF] = down;
          continue;
        }
        if (word.rfind("FOCUS=", 0) == 0) {
          g_test_focus = std::atoi(word.c_str() + 6);
          continue;
        }
        if (word.rfind("CAPPAD=", 0) == 0) {  // test: controller buttons a capture sees
          g_test_capture_pad = static_cast<uint16_t>(std::strtoul(word.c_str() + 7, nullptr, 16));
          continue;
        }
        if (word.rfind("MCLICK=", 0) == 0) {  // test: n sub-frame left clicks (#31)
          int n = 0, gap = 6;
          std::sscanf(word.c_str() + 7, "%d,%d", &n, &gap);
          g_test_mclicks = std::max(0, n);
          g_test_mclick_gap = std::clamp(gap, 1, 600);
          g_test_mclick_phase = 0;
          g_test_mouse_frames = g_test_mclicks * g_test_mclick_gap + 120;
          continue;
        }
        if (word.rfind("MBURST=", 0) == 0) {  // test: n left clicks inside one frame (#31)
          g_test_mburst = std::clamp(std::atoi(word.c_str() + 7), 0, 8);
          g_test_mouse_frames = 120;
          continue;
        }
        if (word.rfind("FIRE=", 0) == 0) {  // test: n trigger pulls, alongside any stick hold
          g_test_fire = std::atoi(word.c_str() + 5) * 12;
          continue;
        }
        if (word.rfind("MOUSE=", 0) == 0) {  // test: raw mouse motion dx,dy a poll for n polls
          int n = 1;
          if (std::sscanf(word.c_str() + 6, "%d,%d,%d", &g_test_mouse_dx, &g_test_mouse_dy, &n) >= 2)
            g_test_mouse_polls = std::clamp(n, 1, 6000);
          continue;
        }
        if (word.rfind("AIM=", 0) == 0) {  // test: hold aim (left trigger) for n polls
          g_test_aim = std::atoi(word.c_str() + 4);
          continue;
        }
        if (word == "WHEELUP" || word == "WHEELDOWN") {  // test: one wheel notch
          (word == "WHEELUP" ? g_wheel_up_queue : g_wheel_down_queue).fetch_add(1);
          continue;
        }
        if (word.rfind("CAPTURE=", 0) == 0) {  // test: the presenter's guest output -> screenshots\<name>.bmp
          ge_capture_presenter_output(word.substr(8));
          continue;
        }
        if (word.rfind("CVAR=", 0) == 0) {  // test: CVAR=name=value sets a setting mid-run
          const size_t eq = word.find('=', 5);
          if (eq != std::string::npos) rex::cvar::SetFlagByName(word.substr(5, eq - 5), word.substr(eq + 1));
          continue;
        }
        if (word.rfind("CLICK=", 0) == 0) {
          if (std::sscanf(word.c_str() + 6, "%f,%f", &g_test_click_x, &g_test_click_y) == 2)
            g_test_click = true;
          g_test_menu_click = true;
          continue;
        }
        if (word == "A") press.buttons = BTN_A;
        else if (word == "B") press.buttons = BTN_B;
        else if (word == "X") press.buttons = BTN_X;
        else if (word == "Y") press.buttons = BTN_Y;
        else if (word == "START") press.buttons = BTN_START;
        else if (word == "BACK") press.buttons = BTN_BACK;
        else if (word == "UP") press.buttons = BTN_DPAD_UP;
        else if (word == "DOWN") press.buttons = BTN_DPAD_DOWN;
        else if (word == "LEFT") press.buttons = BTN_DPAD_LEFT;
        else if (word == "RIGHT") press.buttons = BTN_DPAD_RIGHT;
        else if (word == "LB") press.buttons = BTN_LSHOULDER;
        else if (word == "RB") press.buttons = BTN_RSHOULDER;
        else if (word == "LT") press.lt = 0xFF;
        else if (word == "RT") press.rt = 0xFF;
        else if (word == "SUP") press.ly = 32767;
        else if (word == "SDOWN") press.ly = -32767;
        else if (word == "SLEFT") press.lx = -32767;
        else if (word == "SRIGHT") press.lx = 32767;
        else if (word.rfind("PAD=", 0) == 0) {  // test: hold buttons "PAD=hex,polls" (0040 = left stick press)
          unsigned b = 0; int n = 6;
          if (std::sscanf(word.c_str() + 4, "%x,%d", &b, &n) < 1) continue;
          press.buttons = static_cast<uint16_t>(b);
          press.hold = std::clamp(n, 1, 6000);
        }
        else if (word.rfind("L=", 0) == 0) {  // test: move stick "L=x,y,polls" (s16 values)
          int x = 0, y = 0, n = 6;
          if (std::sscanf(word.c_str() + 2, "%d,%d,%d", &x, &y, &n) < 2) continue;
          press.lx = static_cast<int16_t>(std::clamp(x, -32767, 32767));
          press.ly = static_cast<int16_t>(std::clamp(y, -32767, 32767));
          press.hold = std::clamp(n, 1, 6000);
        }
        else if (word.rfind("R=", 0) == 0) {  // test: look stick "R=x,y,polls" (s16 values)
          int x = 0, y = 0, n = 6;
          if (std::sscanf(word.c_str() + 2, "%d,%d,%d", &x, &y, &n) < 2) continue;
          press.rx = static_cast<int16_t>(std::clamp(x, -32767, 32767));
          press.ry = static_cast<int16_t>(std::clamp(y, -32767, 32767));
          press.hold = std::clamp(n, 1, 6000);
        }
        else if (word != "WAIT") continue;
        if (pad) g_extra_pads[pad - 1].queue.push_back(press);
        else g_script_queue.push_back(press);
      }
    }
  }
  std::fclose(f);
}

// Frame script (test pipe FARM / FIN / FPEEK / FEND; HIGHFPS-NOTES.md, the Frame Smoothing
// same-state checks): pad input and state snapshots at exact frames of the level, counted by the
// level's own frame number (0x82F1E71C: 0 at the level's start, +1 every frame it isn't paused).
// Two runs then see the same input on the same game frames, whatever the wall clock did, so their
// snapshots can be compared exactly (Frame Smoothing Off / 2x / 4x).
struct GeFrameInput { int64_t at, frames; uint16_t buttons; int16_t lx, ly, rx, ry; uint8_t lt, rt; };
struct GeFramePeek { int64_t at; std::string tag; bool done; };
struct GeFrameScript {
  bool on = false;
  std::vector<GeFrameInput> in;
  std::vector<GeFramePeek> peeks;
  int64_t seed_at = -1;  // FSEED: the game's random numbers start again from `seed` at this level frame
  uint32_t seed = 0;
  bool seeded = false;
} g_frame_script;

// The game's random numbers (rand = sub_8238CE40, 553 callers) come from an R250 generator, state
// at 0x83092FC8 (+4 seed, +8 and +12 the two indices, +16 250 words; seeded once at boot from the
// kernel's tick count by sub_8238D000 -> sub_8238CE80). For the same-state checks it is set as
// sub_8238CE80 sets it, from a fixed seed: an LCG fills the table, then 31 words get the diagonal
// bits that keep the generator full-period.
void ge_frame_script_reseed(uint8_t* base, uint32_t seed) {
  constexpr uint32_t kState = 0x83092FC8u;
  uint32_t s = seed;
  ST32(base, kState + 4, seed);
  ST32(base, kState + 8, 0);
  ST32(base, kState + 12, 103);
  for (int i = 249; i >= 0; --i) {
    const uint32_t lo = s & 0xFFFF, hi = uint32_t(int32_t(s) >> 16);
    s = s * 1103515245u + 12345u;
    const uint32_t v = ((lo * 20077u + 12345u) >> 16) + lo * 16838u + hi * 1103515245u;
    ST32(base, kState + 16 + uint32_t(i) * 4, v);
  }
  uint32_t mask = 0xFFFFFFFFu, msb = 0x80000000u;
  for (uint32_t j = 0; j < 31; ++j) {
    const uint32_t a = kState + 16 + (7 * j + 3) * 4;
    ST32(base, a, (LD32(base, a) & mask) | msb);
    mask >>= 1;
    msb >>= 1;
  }
}

void ge_frame_script_word(const std::string& word) {
  GeFrameScript& fs = g_frame_script;
  if (word == "FARM") {
    fs = {};
    fs.on = true;
    REXKRNL_INFO("[fstate] frame script armed");
  } else if (word == "FEND") {
    fs.on = false;
  } else if (word.rfind("FIN=", 0) == 0) {  // FIN=at,frames,buttons(hex),lx,ly,rx,ry[,lt,rt]
    long long at = 0, frames = 1;
    unsigned buttons = 0;
    int lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;
    if (std::sscanf(word.c_str() + 4, "%lld,%lld,%x,%d,%d,%d,%d,%d,%d", &at, &frames, &buttons, &lx, &ly, &rx, &ry,
                    &lt, &rt) >= 3)
      fs.in.push_back({at, frames, uint16_t(buttons), int16_t(lx), int16_t(ly), int16_t(rx), int16_t(ry), uint8_t(lt),
                       uint8_t(rt)});
  } else if (word.rfind("FSEED=", 0) == 0) {  // FSEED=at,seed
    long long at = 0;
    unsigned seed = 0;
    if (std::sscanf(word.c_str() + 6, "%lld,%u", &at, &seed) == 2) {
      fs.seed_at = at;
      fs.seed = seed;
      fs.seeded = false;
    }
  } else if (word.rfind("FPEEK=", 0) == 0) {  // FPEEK=at,tag
    long long at = 0;
    char tag[64] = {};
    if (std::sscanf(word.c_str() + 6, "%lld,%63s", &at, tag) == 2) fs.peeks.push_back({at, tag, false});
  }
}

// One [fstate] line: the level's clock and frame, the player's place and the place of every prop
// (guards, doors, objects), hashed (props: player +0x1AC, a list linked by +0x28 / +0x2C; type at
// +0, position at +0x0C).
void ge_frame_script_snapshot(uint8_t* base, const std::string& tag, int64_t frame) {
  std::string s = fmt::format("[fstate] {} frame {} clock {} stage {}", tag, frame, LD32(base, 0x82F1E718u),
                              LD32(base, 0x82423E00u));
  const uint32_t pl = LD32(base, ge::mp::kPlayerTable);
  uint32_t prop = pl ? LD32(base, pl + 0x1ACu) : 0;
  auto prop_ok = [](uint32_t p) { return p >= 0x82000000u && p < 0x83200000u; };
  uint64_t hash = 1469598103934665603ull;
  uint32_t props = 0, chrs = 0;
  if (prop_ok(prop)) {
    s += fmt::format(" pos {:.4f} {:.4f} {:.4f}", LDF32(base, prop + 0x0Cu), LDF32(base, prop + 0x10u),
                     LDF32(base, prop + 0x14u));
    for (int i = 0; i < 4000 && prop_ok(LD32(base, prop + 0x2Cu)); ++i) prop = LD32(base, prop + 0x2Cu);
    for (int i = 0; i < 4000 && prop_ok(prop); ++i, prop = LD32(base, prop + 0x28u)) {
      if (tag[0] == 'x')  // (a tag starting with x lists every prop)
        REXKRNL_INFO("[fstate] {} prop {} {:08X} type {} pos {:.4f} {:.4f} {:.4f} obj {:08X}", tag, i, prop, base[prop],
                     LDF32(base, prop + 0x0Cu), LDF32(base, prop + 0x10u), LDF32(base, prop + 0x14u),
                     LD32(base, prop + 0x08u));
      for (uint32_t b = 0; b < 1; ++b) hash = (hash ^ base[prop + b]) * 1099511628211ull;
      for (uint32_t b = 0x0C; b < 0x18; ++b) hash = (hash ^ base[prop + b]) * 1099511628211ull;
      ++props;
      chrs += base[prop] == 3 ? 1 : 0;
    }
  }
  uint64_t rng = 1469598103934665603ull;  // the random generator's state (ge_frame_script_reseed)
  for (uint32_t b = 0; b < 16 + 250 * 4; ++b) rng = (rng ^ base[0x83092FC8u + b]) * 1099511628211ull;
  s += fmt::format(" props {} chrs {} hash {:016X} rng {:016X}", props, chrs, hash, rng);
  REXKRNL_INFO("{}", s);
}

void ge_frame_script_apply(uint8_t* base) {
  GeFrameScript& fs = g_frame_script;
  if (!fs.on || LD32(base, 0x82423E00u) == 90u) return;  // (levels only: stage 90 is the front end)
  const int64_t frame = int64_t(LD32(base, 0x82F1E71Cu));
  if (fs.seed_at >= 0 && !fs.seeded && frame >= fs.seed_at) {
    fs.seeded = true;
    ge_frame_script_reseed(base, fs.seed);
    REXKRNL_INFO("[fstate] random numbers from seed {} at level frame {}", fs.seed, frame);
  }
  for (GeFramePeek& p : fs.peeks)
    if (!p.done && p.at == frame) {
      p.done = true;
      ge_frame_script_snapshot(base, p.tag, frame);
    }
  const GeFrameInput* cur = nullptr;
  for (const GeFrameInput& in : fs.in)
    if (frame >= in.at && frame < in.at + in.frames) cur = &in;
  if (!cur) return;
  ST16(base, GE_PAD0 + 0, LD16(base, GE_PAD0 + 0) | cur->buttons);
  if (cur->lt) base[GE_PAD0 + 2] = cur->lt;
  if (cur->rt) base[GE_PAD0 + 3] = cur->rt;
  if (cur->lx) ST16(base, GE_PAD0 + 4, uint16_t(cur->lx));
  if (cur->ly) ST16(base, GE_PAD0 + 6, uint16_t(cur->ly));
  if (cur->rx) ST16(base, GE_PAD0 + 8, uint16_t(cur->rx));
  if (cur->ry) ST16(base, GE_PAD0 + 10, uint16_t(cur->ry));
}

void ge_script_apply(uint8_t* base) {
  ge_script_read_new_lines();
  if (g_test_menu_xy) {  // test pipe MENUXY=x,y
    g_test_menu_xy = false;
    STF32(base, GE_MENU_XY, g_test_menu_x);
    STF32(base, GE_MENU_XY + 4, g_test_menu_y);
  }
  if (g_test_mouse_polls > 0) {  // consumed by ge_mouse_camera at the next poll
    --g_test_mouse_polls;
    g_mouse_dx.fetch_add(g_test_mouse_dx, std::memory_order_relaxed);
    g_mouse_dy.fetch_add(g_test_mouse_dy, std::memory_order_relaxed);
  }
  for (GeExtraPad& pad : g_extra_pads) {  // the same hold / gap rhythm as pad 1
    if (pad.phase > 0) {
      if (--pad.phase == 0) pad.phase = -8;
    } else if (pad.phase < 0) {
      ++pad.phase;
    } else if (!pad.queue.empty()) {
      pad.current = pad.queue.front();
      pad.queue.pop_front();
      pad.phase = pad.current.hold;
    }
  }
  if (g_script_phase > 0) {
    if (--g_script_phase == 0) g_script_phase = -8;
  } else if (g_script_phase < 0) {
    ++g_script_phase;
  } else if (!g_script_queue.empty()) {
    g_script_current = g_script_queue.front();
    g_script_queue.pop_front();
    g_script_phase = g_script_current.hold;
    REXKRNL_INFO("GESCRIPT press buttons={:04X} lt={} rt={} menu={}", g_script_current.buttons,
                 g_script_current.lt, g_script_current.rt, LD32(base, 0x8272B35Cu));
  }
  if (g_script_phase > 0) {
    if (g_script_current.buttons)
      ST16(base, GE_PAD0 + 0, LD16(base, GE_PAD0 + 0) | g_script_current.buttons);
    if (g_script_current.lt) base[GE_PAD0 + 2] = g_script_current.lt;
    if (g_script_current.rt) base[GE_PAD0 + 3] = g_script_current.rt;
    if (g_script_current.lx) ST16(base, GE_PAD0 + 4, static_cast<uint16_t>(g_script_current.lx));
    if (g_script_current.ly) ST16(base, GE_PAD0 + 6, static_cast<uint16_t>(g_script_current.ly));
    if (g_script_current.rx) ST16(base, GE_PAD0 + 8, static_cast<uint16_t>(g_script_current.rx));
    if (g_script_current.ry) ST16(base, GE_PAD0 + 10, static_cast<uint16_t>(g_script_current.ry));
  }
  ge_frame_script_apply(base);
}

// The game's XamInputGetState call (user index, XINPUT_STATE*). Test pads 2-4
// are "connected" while ge_debug_pads covers them and the pipe is set, and
// report the press being played back.
extern "C" REX_FUNC(sub_824082E8) {
  const uint32_t user = ctx.r3.u32;
  if (user >= 1 && user <= 3 && static_cast<int>(user) < REXCVAR_GET(ge_debug_pads) &&
      !REXCVAR_GET(ge_debug_input_file).empty() && ctx.r4.u32) {
    const GeExtraPad& pad = g_extra_pads[user - 1];
    const uint32_t state = ctx.r4.u32;
    static uint32_t packet = 0;
    ST32(base, state + 0, ++packet);
    const GeScriptPress none;
    const GeScriptPress& p = pad.phase > 0 ? pad.current : none;
    ST16(base, state + 4, p.buttons);
    base[state + 6] = p.lt;
    base[state + 7] = p.rt;
    ST16(base, state + 8, static_cast<uint16_t>(p.lx));
    ST16(base, state + 10, static_cast<uint16_t>(p.ly));
    ST16(base, state + 12, static_cast<uint16_t>(p.rx));  // right stick
    ST16(base, state + 14, static_cast<uint16_t>(p.ry));
    ctx.r3.u64 = 0;             // ERROR_SUCCESS
    return;
  }
  __imp__sub_824082E8(ctx, base);
}

// A wheel notch becomes a press held for a few polls, then a gap, so the game
// sees a clean button tap per notch. Driven once per controller poll.
constexpr int kWheelPressPolls = 4;
constexpr int kWheelGapPolls = 4;
int g_wheel_up_phase = 0;    // >0 pressed, <0 gap, 0 idle
int g_wheel_down_phase = 0;

void ge_wheel_step(std::atomic<int>& queue, int& phase) {
  if (phase > 0) {
    if (--phase == 0) phase = -kWheelGapPolls;
  } else if (phase < 0) {
    ++phase;
  } else if (queue.load(std::memory_order_relaxed) > 0) {
    queue.fetch_sub(1, std::memory_order_relaxed);
    phase = kWheelPressPolls;
  }
}

bool g_charsel_active = false;

// Sniper rifle: while aiming with it, the wheel zooms (up = in, down = out) as
// W / S do, instead of changing weapon. Each notch is the move-forward / back
// stick held for ge_sniper_wheel_polls polls (the game zooms while it is held).
REXCVAR_DEFINE_INT32(ge_sniper_wheel_polls, 6, "Input",
                     "Sniper rifle: polls of zoom per mouse wheel notch while aiming");
bool ge_key_down(const char* name);
constexpr uint32_t kWeaponSniperRifle = 17;  // player +0x928, the weapon in hand
int g_sniper_zoom = 0;     // polls of zoom still to give: > 0 in, < 0 out
bool g_sniper_aiming = false;

uint32_t ge_local_player(uint8_t* base) {
  const uint32_t p = ge_first_view_player(base);
  return p ? p : LD32(base, ge::mp::kPlayerTable);
}

void ge_sniper_aim_tick(uint8_t* base) {
  const uint32_t player = LD32(base, GE_CURRENT_STAGE) != GE_TITLE_STAGE ? ge_local_player(base) : 0u;
  const bool aiming = ge_key_down("ge_key_lt") || ge_key_down("ge_key_lb") || base[GE_PAD0 + 2] > 0x40 ||
                      g_test_aim > 0;
  g_sniper_aiming = player && aiming && LD32(base, player + 0x928u) == kWeaponSniperRifle;
  if (!g_sniper_aiming) g_sniper_zoom = 0;
}

void ge_wheel_tick() {
  // While a pause menu is up the watch's mouse handler takes the notches (list steps).
  if (g_watch_open.load(std::memory_order_relaxed)) return;
  if (g_charsel_active) return;  // character select: the wheel scrolls the portraits
  if (g_sniper_aiming) {
    const int up = g_wheel_up_queue.exchange(0, std::memory_order_relaxed);
    const int down = g_wheel_down_queue.exchange(0, std::memory_order_relaxed);
    const int polls = std::clamp(REXCVAR_GET(ge_sniper_wheel_polls), 1, 60);
    g_sniper_zoom = std::clamp(g_sniper_zoom + (up - down) * polls, -polls * 8, polls * 8);
    g_wheel_up_phase = g_wheel_down_phase = 0;  // no weapon change
    return;
  }
  ge_wheel_step(g_wheel_up_queue, g_wheel_up_phase);
  ge_wheel_step(g_wheel_down_queue, g_wheel_down_phase);
}

bool ge_any_key_down() {
  for (int vk = 0x01; vk <= 0xFE; ++vk) {
    if (GeKeyState(vk) & 0x8000) return true;
  }
  return false;
}

bool ge_input_active() {  // keyboard counts only when focused + not in the menu
  if (g_mouselook_suppressed.load(std::memory_order_relaxed) || !ge_keys_have_focus()) {
    return false;
  }
  if (g_wait_for_key_release.load(std::memory_order_relaxed)) {
    if (ge_any_key_down()) return false;
    g_wait_for_key_release.store(false, std::memory_order_relaxed);
  }
  return true;
}

// In the front-end menus Esc and right click are Back (the B button) and do
// nothing else; in a mission they keep their binds (Start, aim).
bool g_menu_back_keys = false;
bool ge_is_menu_back_key(rex::ui::VirtualKey vk) {
  return vk == rex::ui::VirtualKey::kEscape || vk == rex::ui::VirtualKey::kRButton;
}
// While the watch is open the mouse buttons click it instead of their binds.
bool g_watch_mouse_keys = false;
bool ge_is_mouse_button(rex::ui::VirtualKey vk) {
  return vk == rex::ui::VirtualKey::kLButton || vk == rex::ui::VirtualKey::kRButton ||
         vk == rex::ui::VirtualKey::kMButton;
}

// Is any key bound to cvar `name` held down? The bind may list SEVERAL keys
// separated by commas (#63 "multiple keys per function", e.g. "W,Up") -- held if
// ANY of them is down. Each key name parses to a virtual key (== Windows VK code).
bool ge_key_down(const char* name) {
  std::string binds = rex::cvar::GetFlagByName(name);
  if (binds.empty()) return false;
  size_t start = 0;
  while (start <= binds.size()) {
    size_t comma = binds.find(',', start);
    std::string one = binds.substr(start, comma == std::string::npos
                                              ? std::string::npos : comma - start);
    while (!one.empty() && (one.front() == ' ' || one.front() == '\t')) one.erase(one.begin());
    while (!one.empty() && (one.back() == ' ' || one.back() == '\t')) one.pop_back();
    if (one == "WheelUp" || one == "WheelDown") {
      if ((one == "WheelUp" ? g_wheel_up_phase : g_wheel_down_phase) > 0) return true;
    } else if (!one.empty()) {
      rex::ui::VirtualKey vk = rex::ui::ParseVirtualKey(one);
      if (vk != rex::ui::VirtualKey::kNone && !(g_menu_back_keys && ge_is_menu_back_key(vk)) &&
          !(g_watch_mouse_keys && ge_is_mouse_button(vk)) &&
          ge_bind_key_held(static_cast<int>(vk)))
        return true;
    }
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return false;
}

// Cycle Weapons Backward. The game has its own previous-weapon routine
// (sub_820A7150), but a pad only reaches it with a combination: hold Y and pull
// the trigger (A + Z on the N64). Its per-player input code (sub_820B99E8) keeps
// a "previous weapon" flag at r1+0xA4 beside "next weapon" at r1+0xA8; the hook
// sets that flag for a press of the bind, so no button has to be faked and the
// game's own rules for when a weapon can change still apply.
constexpr int kWeaponBackPolls = 4;  // a press the game cannot take is dropped after this
int g_weapon_back_pending = 0;       // polls left for the game to take the press

void ge_weapon_back_tick(bool input_active) {  // once per controller poll
  static bool was = false;
  const bool down = input_active && ge_key_down("ge_key_weapon_back");
  if (down && !was) g_weapon_back_pending = kWeaponBackPolls;
  else if (!input_active) g_weapon_back_pending = 0;
  else if (g_weapon_back_pending > 0) --g_weapon_back_pending;
  was = down;
}

// ---------------------------------------------------------------------------
// Watch (the in-mission pause menu) with the mouse. The pointer is shown while
// the watch is open. Clicking a tab bar goes to that tab (ge_watch_go_tab);
// pointing at a row selects it; clicking a row activates it (A) or,
// on a choice, steps the game's own left/right to it; dragging on the Music
// or FX bar holds left/right until the bar reaches the pointer; right click is
// B. Everything goes through the game's own input handling, so its sounds and
// saving apply. Layout was measured at 1280x720 and scales with the window.
// ---------------------------------------------------------------------------
constexpr uint32_t GE_WATCH_PAUSED = 0x82F1E70Cu;    // 1 while a mission is paused
constexpr uint32_t GE_WATCH_TAB = 0x82F1F970u;       // 0 main .. 4 briefing
constexpr uint32_t GE_WATCH_SEL_MAIN = 0x82F1F97Cu;  // main 0..5, help 6..9, abort 10..11
constexpr uint32_t GE_WATCH_SEL_EQUIP = 0x82F1F99Cu;
constexpr uint32_t GE_WATCH_EQUIP_SCROLL = 0x82F1F994u;
constexpr uint32_t GE_WATCH_SEL_CONTROLS = 0x82F1F974u;
constexpr uint32_t GE_WATCH_SEL_OPTIONS = 0x82F1F978u;
constexpr uint32_t GE_PROFILE_PTR = 0x83088228u;     // profile; +0x294 FX, +0x295 music (0..255)
constexpr uint32_t kWatchLT = 0x10000u, kWatchRT = 0x20000u;  // queue flags beside buttons

std::deque<uint32_t> g_watch_queue;  // presses to play into the watch (buttons | kWatchLT/RT)
int g_watch_phase = 0;               // >0 holding, <0 gap
uint32_t g_watch_current = 0;
int g_watch_slider = -1;             // options row being dragged (0 music, 1 FX)
bool g_watch_lmb = false, g_watch_rmb = false;
POINT g_watch_last{-1, -1};

void ge_watch_press(uint32_t press, int times = 1) {
  for (int i = 0; i < times; ++i) g_watch_queue.push_back(press);
}

// Issue #64: tabs and the equipment list, set the way the game's own input does.
constexpr uint32_t GE_WATCH_BUSY = 0x82F1F98Cu;          // the page takes no input while this is set
constexpr uint32_t GE_WATCH_EQUIP_CURSOR = 0x82F1F9A0u;  // float: the list's place, selection = its whole part
constexpr uint32_t GE_WATCH_EQUIP_STILL = 0x82F1F9A4u;   // 1 once the list has scrolled to the selection
constexpr uint32_t GE_WATCH_ROW_CENTRE = 0x82003D38u;    // float: what the game adds to a row for the cursor
int g_watch_goal_tab = -1, g_watch_goal_polls = 0;       // a clicked tab waiting for the page to take input
uint32_t g_watch_last_tab = UINT32_MAX;                  // the tab at the last poll (UINT32_MAX: watch closed)

// The tab change sound (with its flicker of static), sub_820C3558.
void ge_watch_tab_sound() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  const PPCContext saved = *ctx;
  sub_820C3558(*ctx, base);
  *ctx = saved;
}

// Goes straight to a tab, with what the game's own tab changes set (sub_820C76A8,
// 7790, 78C8, 79C0 and 7AB8). Stepping there with LT / RT showed every tab in
// between for a moment.
void ge_watch_go_tab(uint8_t* base, uint32_t tab) {
  switch (tab) {
    case 0:
      ST32(base, 0x82F1F988u, 0u);
      if (static_cast<int32_t>(LD32(base, GE_WATCH_SEL_MAIN)) >= 6) ST32(base, GE_WATCH_SEL_MAIN, 2u);
      break;
    case 2: ST32(base, GE_WATCH_SEL_CONTROLS, 0u); break;
    case 3: ST32(base, GE_WATCH_SEL_OPTIONS, 0u); break;
    default: break;
  }
  ST32(base, GE_WATCH_TAB, tab);
  ge_watch_tab_sound();
  PPCContext* ctx; uint8_t* b; getcb(ctx, b);
  const PPCContext saved = *ctx;
  const uint32_t current = LD32(base, 0x82F1FAACu);  // the Bond it zooms for
  if (const uint32_t reader = ge::coop::WatchReader(base)) ST32(base, 0x82F1FAACu, reader);
  sub_820C35E8(*ctx, b);  // f1 = the tab's view
  ctx->f2.f64 = LDF32(base, 0x82003864u);  // over the game's own time for a tab change
  sub_820B14A0(*ctx, b);
  ST32(base, 0x82F1FAACu, current);
  *ctx = saved;
}

struct WatchBars { float x0, pitch, y; };
// Tab bar centres per watch zoom: main; equipment and briefing; controls and options.
WatchBars ge_watch_bars(uint32_t tab) {
  if (tab == 0) return {409.f, 116.f, 584.f};
  if (tab == 1 || tab == 4) return {344.f, 149.f, 647.f};
  return {294.f, 174.f, 695.f};
}

// Choice columns (x centres) of a watch row, or empty.
std::vector<float> ge_watch_choices(uint32_t tab, int row) {
  if (tab == 2 && row == 0) return {543.f, 733.f, 937.f, 1103.f};  // control style
  if (tab == 2 && row == 2) return {802.f, 1000.f};                // look up/down
  if (tab == 3 && row >= 3 && row <= 10) return {803.f, 1002.f};
  return {};
}

// Row under (x, y) on the current tab, or -1.
int ge_watch_row(uint8_t* base, uint32_t tab, float x, float y) {
  switch (tab) {
    case 0: {  // one list at a time, like the game's own draw (sub_820C4630)
      static const int kMain[] = {0, 1, 2, 5};         // Resume, Equipment, Help & Options, Abort
      static const int kHelp[] = {6, 7, 8, 9};         // How to Play, Briefing, Controls, Settings
      static const int kAbort[] = {10, 11};            // No, don't quit / Yes, end this game
      const uint32_t sel = LD32(base, GE_WATCH_SEL_MAIN);
      const int* rows = sel >= 10 ? kAbort : sel >= 6 ? kHelp : kMain;
      const int count = sel >= 10 ? 2 : 4;
      if (x < 300.f || x > 730.f) return -1;
      for (int k = 0; k < count; ++k)
        if (std::fabs(y - (260.f + 36.f * k)) <= 18.f) return rows[k];
      return -1;
    }
    case 1: {  // equipment list: the selected item stays at y 506, the rest scroll past it
      if (x < 380.f || x > 610.f || y < 380.f || y > 640.f) return -1;
      const int sel_index = static_cast<int32_t>(LD32(base, GE_WATCH_SEL_EQUIP));
      const int offset = static_cast<int>(std::floor((y - 506.f + 18.f) / 36.f));
      const int target = sel_index + offset;
      // The list ends where the game's own item count says (sub_820C1688).
      PPCContext* ctx; uint8_t* b; getcb(ctx, b);
      const PPCContext saved = *ctx;
      sub_820C1688(*ctx, b);
      const int count = static_cast<int32_t>(ctx->r3.u32);
      *ctx = saved;
      return (target >= 0 && target < count) ? target : -1;
    }
    case 2:
      if (std::fabs(y - 553.f) <= 20.f) return 0;
      if (std::fabs(y - 598.f) <= 20.f) return 2;
      return -1;
    case 3:
      if (x < 230.f || x > 1160.f) return -1;
      if (y >= 88.f && y <= 136.f) return 0;
      if (y >= 150.f && y <= 200.f) return 1;
      for (int r = 3; r <= 10; ++r)  // 5 = Crosshair; 11 (ratio) is hidden
        if (std::fabs(y - (268.f + 45.f * (r - 3))) <= 22.f) return r;
      return -1;
    default:
      return -1;
  }
}

uint32_t ge_watch_sel_addr(uint32_t tab) {
  switch (tab) {
    case 0: return GE_WATCH_SEL_MAIN;
    case 1: return GE_WATCH_SEL_EQUIP;
    case 2: return GE_WATCH_SEL_CONTROLS;
    case 3: return GE_WATCH_SEL_OPTIONS;
    default: return 0;
  }
}

// ---------------------------------------------------------------------------
// Multiplayer pause menu. Its pages come from a table of 12-byte entries
// {item id, page, text id} at 0x82DEDC08 (count at 0x82DEDD04); the player's
// current item is player+0x214C and player+0x2044 is set while that player is
// paused (sub_8213B4D8 update, sub_8213B9D8 draw). A page lists the entries
// whose page matches the current item's, one row every 12 units of a 240-line
// layout from -33 units above the centre (so 274 + 36 per row at 720 lines),
// text starting at -30 units (-55 on rows with a value).
// ---------------------------------------------------------------------------
constexpr uint32_t GE_MP_MENU_TABLE = 0x82DEDC08u;
constexpr uint32_t GE_MP_MENU_COUNT = 0x82DEDD04u;
constexpr uint32_t GE_MP_OFF_PAUSED = 0x2044u;
constexpr uint32_t GE_MP_OFF_ITEM = 0x214Cu;
constexpr uint32_t GE_MP_HIDDEN_PAGE = 99u;

// Leaderboards (item 11) and Achievements (item 12) opened Xbox LIVE screens
// that do not exist on PC: move them to a page that is never shown, so the
// main page draws and steps through Resume, View Scores, Help & Options, Quit.
void ge_mp_menu_hide_live_rows(uint8_t* base) {
  const int32_t count = static_cast<int32_t>(LD32(base, GE_MP_MENU_COUNT));
  for (int32_t i = 0; i < count && i < 64; ++i) {
    const uint32_t e = GE_MP_MENU_TABLE + static_cast<uint32_t>(i) * 12u;
    const uint32_t item = LD32(base, e);
    if ((item == 11u || item == 12u) && LD32(base, e + 4u) == 0u) ST32(base, e + 4u, GE_MP_HIDDEN_PAGE);
  }
}

// The local player with the multiplayer pause menu open, or 0. Only the first
// local player: mouse presses go to controller slot 0.
uint32_t ge_mp_paused_player(uint8_t* base) {
  if (LD32(base, ge::mp::kPlayerTable + 4u) == 0u) return 0;  // single player: the watch
  const uint32_t p = ge_first_view_player(base);
  return p && LD32(base, p + GE_MP_OFF_PAUSED) != 0u ? p : 0u;
}

// Row under (x, y) on the pause menu's current page (1280x720 layout), as an
// item id, or -1.
int ge_mp_menu_row(uint8_t* base, uint32_t player, float x, float y) {
  const int32_t cur = static_cast<int32_t>(LD32(base, player + GE_MP_OFF_ITEM));
  const int32_t count = static_cast<int32_t>(LD32(base, GE_MP_MENU_COUNT));
  int32_t page = -1;
  for (int32_t i = 0; i < count && i < 64; ++i) {
    const uint32_t e = GE_MP_MENU_TABLE + static_cast<uint32_t>(i) * 12u;
    if (static_cast<int32_t>(LD32(base, e)) == cur) page = static_cast<int32_t>(LD32(base, e + 4u));
  }
  // The menu is centred in the player's own view (half the screen in split
  // screen): size at +0x900, top left corner at +0x904, in 320 x 240 units.
  const float vw = LD16(base, player + 0x900u) * 4.f, vh = LD16(base, player + 0x902u) * 3.f;
  const float vx = LD16(base, player + 0x904u) * 4.f, vy = LD16(base, player + 0x906u) * 3.f;
  float mid_x = 640.f, mid_y = 360.f;
  if (vw > 0.f && vh > 0.f && vx + vw <= 1290.f && vy + vh <= 730.f) {
    if (x < vx || x > vx + vw || y < vy || y > vy + vh) return -1;
    mid_x = vx + vw * 0.5f;
    mid_y = vy + vh * 0.5f;
  }
  if (page < 0 || x < mid_x - 200.f || x > mid_x + 260.f) return -1;
  const float top = static_cast<float>(static_cast<int32_t>(LD32(base, 0x82DF0000u - 8900u)));
  const float pitch = static_cast<float>(static_cast<int32_t>(LD32(base, 0x82DF0000u - 8896u)));
  int k = 0;
  for (int32_t i = 0; i < count && i < 64; ++i) {
    const uint32_t e = GE_MP_MENU_TABLE + static_cast<uint32_t>(i) * 12u;
    if (static_cast<int32_t>(LD32(base, e + 4u)) != page) continue;
    const float cy = mid_y + 3.f * (top + pitch * static_cast<float>(k)) + 13.f;
    if (std::fabs(y - cy) <= 18.f) return static_cast<int>(LD32(base, e));
    ++k;
  }
  return -1;
}

// Runs every controller poll: plays queued presses into the slot-0 pad buffer.
// Equipment list: goal row for the wheel / click.
int g_equip_goal = -1, g_equip_tries = 0;
bool g_equip_press_a = false;

int ge_equip_count() {  // the game's own item count for the Equipment page
  PPCContext* ctx; uint8_t* b; getcb(ctx, b);
  const PPCContext saved = *ctx;
  sub_820C1688(*ctx, b);
  const int count = static_cast<int32_t>(ctx->r3.u32);
  *ctx = saved;
  return count;
}

void ge_watch_mouse(uint8_t* base) {
  ge_mp_menu_hide_live_rows(base);
  ge_watch_help_rows(base);
  const bool single_player = LD32(base, ge::mp::kPlayerTable + 4u) == 0u;  // no players[1]
  const uint32_t tab = LD32(base, GE_WATCH_TAB);
  const bool in_level = LD32(base, GE_CURRENT_STAGE) != GE_TITLE_STAGE;
  const uint32_t mp_player = in_level ? ge_mp_paused_player(base) : 0u;
  const bool open = REXCVAR_GET(ge_mouselook_enable) && in_level &&
                    ((LD32(base, GE_WATCH_PAUSED) == 1u && single_player && tab <= 4u) ||
                     (tab <= 4u && ge::coop::WatchReader(base) != 0u) || mp_player != 0u);
  // The game gives a tab change its sound except between Controls and Options
  // (their views are the same, so it has no zoom to start): play it there, for a
  // controller with Mouse Look off as well.
  if (in_level && tab <= 4u && !mp_player &&
      ((LD32(base, GE_WATCH_PAUSED) == 1u && single_player) || ge::coop::WatchReader(base) != 0u)) {
    if ((g_watch_last_tab == 2u && tab == 3u) || (g_watch_last_tab == 3u && tab == 2u)) ge_watch_tab_sound();
    g_watch_last_tab = tab;
  } else {
    g_watch_last_tab = UINT32_MAX;
  }
  if (open != g_watch_open.load(std::memory_order_relaxed)) {
    g_watch_open.store(open, std::memory_order_relaxed);
    REXKRNL_INFO("GEWATCH {} (tab {})", open ? "open, pointer shown" : "closed", tab);
    if (ge::g_pointer_visible) ge::g_pointer_visible(open);
    g_watch_queue.clear();
    g_watch_phase = 0;
    g_watch_slider = -1;
    g_watch_goal_tab = -1;
    g_watch_last = {-1, -1};
    // Ignore a button that was already down as the watch opened.
    g_watch_lmb = (GeKeyState(VK_LBUTTON) & 0x8000) != 0;
    g_watch_rmb = (GeKeyState(VK_RBUTTON) & 0x8000) != 0;
  }
  g_watch_mouse_keys = open;
  ge_watch_keyboard_page_tick(tab);
  if (!open) {
    g_test_click = false;  // a test click only counts while a pause menu is up
    return;
  }

  // Mouse wheel: steps the list on the current page like the d-pad does (a notch
  // is one press). Notches are taken here so they are not also cycle-weapons.
  {
    const int up = g_wheel_up_queue.exchange(0, std::memory_order_relaxed);
    const int down = g_wheel_down_queue.exchange(0, std::memory_order_relaxed);
    const bool list_page = mp_player != 0u || tab <= 3u;
    const int net = down - up;
    if (!mp_player && tab == 1u) {
      // Equipment: the wheel and clicks set a goal row, and the list's own cursor
      // is put there below. (Tapping the d-pad there took a third of a second a row.)
      if (net != 0) {
        const int from = g_equip_goal >= 0 ? g_equip_goal : static_cast<int32_t>(LD32(base, GE_WATCH_SEL_EQUIP));
        g_equip_goal = std::clamp(from + net, 0, std::max(0, ge_equip_count() - 1));
        g_equip_press_a = false;
        g_equip_tries = 0;
      }
    } else if (list_page && net != 0 && g_watch_queue.size() < 4 && g_watch_phase == 0) {
      ge_watch_press(net > 0 ? BTN_DPAD_DOWN : BTN_DPAD_UP, std::min(std::abs(net), 2));
    }
  }
  if (tab != 1u || mp_player) {
    g_equip_goal = -1;
  } else if (g_equip_goal >= 0 && g_watch_queue.empty() && g_watch_phase == 0) {
    // The game takes the selection from the cursor at its next update and scrolls
    // the list to it. A clicked item is chosen once the list is there.
    const int sel = static_cast<int32_t>(LD32(base, GE_WATCH_SEL_EQUIP));
    const bool there = sel == g_equip_goal && (!g_equip_press_a || LD32(base, GE_WATCH_EQUIP_STILL) != 0u);
    if (there || ++g_equip_tries > 240) {
      if (there && g_equip_press_a) ge_watch_press(BTN_A);
      g_equip_goal = -1;
      g_equip_press_a = false;
    } else if (sel != g_equip_goal && LD32(base, GE_WATCH_BUSY) == 0u) {
      STF32(base, GE_WATCH_EQUIP_CURSOR, static_cast<float>(g_equip_goal) + LDF32(base, GE_WATCH_ROW_CENTRE));
    }
  }

  // A clicked tab.
  if (!mp_player && g_watch_goal_tab >= 0) {
    if (g_watch_goal_tab == static_cast<int>(tab) || ++g_watch_goal_polls > 120) {
      g_watch_goal_tab = -1;
    } else if (tab > 1u || LD32(base, GE_WATCH_BUSY) == 0u) {  // the main and equipment pages wait, as in the game
      ge_watch_go_tab(base, static_cast<uint32_t>(g_watch_goal_tab));
      g_watch_last_tab = static_cast<uint32_t>(g_watch_goal_tab);  // its sound has been played
      g_watch_goal_tab = -1;
    }
  }

  // Queued presses: 6 polls down, 6 up (shorter taps can fall between the
  // game's own input frames).
  uint32_t out = 0;
  if (g_watch_phase > 0) {
    if (--g_watch_phase == 0) g_watch_phase = -6;
  } else if (g_watch_phase < 0) {
    ++g_watch_phase;
  } else if (!g_watch_queue.empty()) {
    g_watch_current = g_watch_queue.front();
    g_watch_queue.pop_front();
    g_watch_phase = 6;
  }
  if (g_watch_phase > 0) out |= g_watch_current;

  HWND hwnd = g_game_hwnd;
  POINT pt;
  RECT rc;
  const bool test = g_test_click;
  g_test_click = false;
  if (test || (hwnd && ge_game_has_focus() && GetCursorPos(&pt) && GetClientRect(hwnd, &rc) &&
               rc.right > 0 && rc.bottom > 0)) {
    if (test) {
      rc = {0, 0, 1280, 720};
      pt = {static_cast<LONG>(g_test_click_x), static_cast<LONG>(g_test_click_y)};
      g_watch_lmb = false;  // every test click is a fresh press
    } else {
      ScreenToClient(hwnd, &pt);
    }
    const PictureRect pic = ge_picture_rect(rc);
    // The layout below was measured with the watch stretched to fill a 16:9
    // picture (Screen Ratio 4:3). The game draws it at its true shape for the
    // ratio in use, narrower by (4:3) / (picture shape), so undo that about
    // the centre.
    const float squeeze = (4.f / 3.f) / (pic.w / pic.h);
    float x = 640.f + ((static_cast<float>(pt.x) - pic.x) * 1280.f / pic.w - 640.f) / squeeze;
    float y = (static_cast<float>(pt.y) - pic.y) * 720.f / pic.h;
    // Watch fit (#34): the page is drawn shrunk about the centre; map back.
    const float fit = mp_player ? 1.0f : g_watch_fit_scale;
    x = 640.f + (x - 640.f) / fit;
    y = 360.f + (y - 360.f) / fit;
    const bool moved = pt.x != g_watch_last.x || pt.y != g_watch_last.y;
    g_watch_last = pt;
    const bool lmb = test || (GeKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool rmb = !test && (GeKeyState(VK_RBUTTON) & 0x8000) != 0;
    const bool click = lmb && !g_watch_lmb;
    const bool rclick = rmb && !g_watch_rmb;
    g_watch_lmb = lmb;
    g_watch_rmb = rmb;
    const bool busy = !g_watch_queue.empty() || g_watch_phase != 0;
    const bool inside = x >= 0.f && y >= 0.f && x < 1280.f && y < 720.f;

    if (rclick && !busy && inside) ge_watch_press(BTN_B);  // right click: back

    if (mp_player) {
      // Multiplayer pause menu: measured at its own shape, so no unsqueeze.
      const float mx = (static_cast<float>(pt.x) - pic.x) * 1280.f / pic.w;
      const int row = inside ? ge_mp_menu_row(base, mp_player, mx, y) : -1;
      const int sel = static_cast<int32_t>(LD32(base, mp_player + GE_MP_OFF_ITEM));
      if (row >= 0 && moved && row != sel && !busy)
        ST32(base, mp_player + GE_MP_OFF_ITEM, static_cast<uint32_t>(row));
      if (row >= 0 && click && !busy) {
        ST32(base, mp_player + GE_MP_OFF_ITEM, static_cast<uint32_t>(row));
        ge_watch_press(BTN_A);
      }
    } else if (g_watch_slider >= 0) {
      // Music / FX drag: hold left or right until the bar reaches the pointer.
      const uint32_t profile = LD32(base, GE_PROFILE_PTR);
      if (!lmb || tab != 3u || !profile) {
        g_watch_slider = -1;
      } else {
        const float target = std::clamp((x - 256.f) / 800.f, 0.f, 1.f) * 255.f;
        const float cur = base[profile + (g_watch_slider == 0 ? 0x295u : 0x294u)];
        if (cur < target - 8.f) out |= BTN_DPAD_RIGHT;
        else if (cur > target + 8.f) out |= BTN_DPAD_LEFT;
      }
    } else if (inside) {
      const WatchBars bars = ge_watch_bars(tab);
      const uint32_t sel_addr = ge_watch_sel_addr(tab);
      if (std::fabs(y - bars.y) <= 22.f) {
        // Tab bars: straight to the clicked one (from the next poll on).
        const int i = static_cast<int>(std::floor((x - bars.x0) / bars.pitch + 0.5f));
        if (click && !busy && i >= 0 && i <= 4 && i != static_cast<int>(tab)) {
          g_watch_goal_tab = i;
          g_watch_goal_polls = 0;
        }
      } else if (tab == 2u && ge::WatchKeyboardPage()) {
        // Keyboard Controls rows: 29.7 px apart from y 159 (720p), x about 330..830.
        const float px = 640.f + ((static_cast<float>(pt.x) - pic.x) * 1280.f / pic.w - 640.f) / fit;
        const int row = static_cast<int>(std::floor((y - 159.f) / 29.7f));
        if (row >= 1 && row < ge::WatchKbdRows() && px > 320.f && px < 900.f && !busy) {
          if (moved) ge::WatchKbdSelect(row);
          if (click) ge::WatchKbdBegin(row);
        }
      } else if (sel_addr) {
        const int row = ge_watch_row(base, tab, x, y);
        const int sel = static_cast<int32_t>(LD32(base, sel_addr));
        // Point at a row to select it (not on the equipment list, which scrolls).
        if (row >= 0 && moved && tab != 1u && row != sel && !busy)
          ST32(base, sel_addr, static_cast<uint32_t>(row));
        if (row >= 0 && click && !busy) {
          if (tab == 0u) {
            ST32(base, sel_addr, static_cast<uint32_t>(row));
            ge_watch_press(BTN_A);
          } else if (tab == 1u) {
            g_equip_goal = row;
            g_equip_press_a = true;
            g_equip_tries = 0;
          } else if (tab == 3u && row <= 1) {
            ST32(base, sel_addr, static_cast<uint32_t>(row));
            g_watch_slider = row;
          } else {
            ST32(base, sel_addr, static_cast<uint32_t>(row));
            const std::vector<float> cols = ge_watch_choices(tab, row);
            for (size_t k = 0; k < cols.size(); ++k) {
              if (std::fabs(x - cols[k]) <= 90.f) {
                ge_watch_press(BTN_DPAD_LEFT, static_cast<int>(cols.size()));
                ge_watch_press(BTN_DPAD_RIGHT, static_cast<int>(k));
                break;
              }
            }
          }
        }
      }
    }
  }

  if (out & 0xFFFFu)
    ST16(base, GE_PAD0 + 0, LD16(base, GE_PAD0 + 0) | static_cast<uint16_t>(out & 0xFFFFu));
  if (out & kWatchLT) base[GE_PAD0 + 2] = 0xFF;
  if (out & kWatchRT) base[GE_PAD0 + 3] = 0xFF;
}
}  // namespace

// Cycle Weapons Backward (ge_weapon_back_tick above). Hooked at 0x820BA370,
// only reached while the game takes input from this player. r28 =
// the buttons held; 0x2000 is fire, which also blocks the next-weapon press.
void ge_weapon_back(PPCRegister& r1, PPCRegister& r28) {
  if (g_weapon_back_pending <= 0) return;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  if (LD32(base, GE_BONDVIEW_CUR) != ge_local_player(base)) return;  // another player's view
  g_weapon_back_pending = 0;
  if (!(r28.u32 & 0x2000u)) ST32(base, r1.u32 + 0xA4u, 1u);
}

// Hold to Crouch (issue #37). The game's crouch button (a stick press, Ctrl on
// the keyboard) is a switch: a new press crouches (r21) or stands (r20) through
// sub_820B0000, which also marks a crouch made with the button (player+8520), so
// kneeling by aiming and pulling back doesn't undo it. With the setting on, the
// button's state decides instead: down = crouched, up = a crouch made with the
// button ends. Read from the current player's own buttons and state every
// update, so each split-screen player is separate and nothing is left over from
// a pause, a death or a script that moved Bond. The player's own stance is only
// asked for: under a low ceiling the game's automatic crouch (+8316) still holds
// him down, until there is room. In the tank the button does nothing, as sitting
// in it is a stance of its own (+416 = 1). Other PCs' players are left to what
// their own PC sends.
REXCVAR_DEFINE_BOOL(ge_hold_crouch, false, "Input",
                    "Crouch only while the crouch key or button is held (off = each press switches)");

void ge_hold_crouch_input(PPCRegister& r15, PPCRegister& r20, PPCRegister& r21, PPCRegister& r28) {
  if (!REXCVAR_GET(ge_hold_crouch)) return;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  const uint32_t player = LD32(base, GE_BONDVIEW_CUR);
  if (!player || (base[GE_NET_FLAG] != 0 && static_cast<int32_t>(LD32(base, player + 8528u)) == -1)) return;
  if (LD32(base, player + 744u) != 0) return;  // the watch is up: no buttons reach Bond, so he stays as he is
  constexpr uint32_t kCrouchButtons = 0xC0000u;
  const bool held = (r28.u32 & kCrouchButtons) != 0;
  const bool by_button = base[player + 8520u] != 0;
  const bool tank = LD32(base, GE_IN_TANK_FLAG) == 1u && player == ge_first_view_player(base);
  const bool crouch = held && !by_button && !tank, stand = !held && by_button && !tank;
  r21.u64 = crouch ? 1u : 0u;
  r20.u64 = stand ? 1u : 0u;
  r15.u64 = crouch || stand ? 1u : 0u;
}

// Faster Forward Run (issue #60). Bond's forward and sideways speeds are worked
// out apart (player+640 and +632, each at most 1 on the stick, forward times 1.08
// and up to 1.25 more after three seconds of running), so running diagonally is
// about 1.5 times as fast as straight ahead. With the setting on, straight ahead
// gets the speed of that diagonal, less of it the more he also strafes, so every
// forward direction is as fast as the old best one and none is faster. Not in
// multiplayer matches, where it would be an advantage over the others; online
// co-op has it. Just after the game has worked out the forward speed (r11 = its
// address, r10 = the player).
REXCVAR_DEFINE_BOOL(ge_fast_forward_run, false, "Gameplay",
                    "Run straight ahead as fast as running diagonally (off = the original speed; not in matches)");

void ge_fast_forward_run_speed(PPCRegister& r10, PPCRegister& r11) {
  if (!REXCVAR_GET(ge_fast_forward_run)) return;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  if (LD32(base, ge::mp::kPlayerTable + 4u) != 0u && !ge::coop::g_net) return;  // a match
  const uint32_t player = r10.u32;
  if (!player || (base[GE_NET_FLAG] != 0 && static_cast<int32_t>(LD32(base, player + 8528u)) == -1)) return;
  const float forward = LDF32(base, r11.u32);
  const float factor = 1.08f * LDF32(base, player + 644u);  // the game's own, with its run boost
  if (forward <= 0.f || factor <= 0.f) return;
  const float walk = std::min(1.f, forward / factor);  // the stick
  const float side = std::clamp(std::fabs(LDF32(base, player + 632u)), 0.f, 1.f);
  STF32(base, r11.u32, std::sqrt(forward * forward + walk * walk * (1.f - side * side)));
}

// Faster Pause (issue #37). Raising the watch takes about 1.7 s the first time
// and 1.2 s at the game's fastest, and the level runs on until it is up. All of
// that movement, and lowering it again, goes by one speed factor; with the
// setting on it reads as kFastPauseSpeed wherever the game uses it. The game's own
// factor in memory is left alone, so switching the setting off changes nothing.
// Matches and online co-op pause with their own menu, not the watch.
REXCVAR_DEFINE_BOOL(ge_fast_pause, false, "Gameplay",
                    "Raise and lower the pause watch faster (off = the game's own speed)");

void ge_fast_pause_speed(PPCRegister& f0) {
  constexpr double kFastPauseSpeed = 4.0;
  if (REXCVAR_GET(ge_fast_pause) && f0.f64 < kFastPauseSpeed) f0.f64 = kFastPauseSpeed;
}

// Dead guards (sub_82123C20, called each frame for a guard in the dead state):
// the game starts the fade at once (fade timer +44 goes from -1 to 0, then up to
// 90 = gone), so bodies vanished after about a second and a half. They now lie
// for ge_body_seconds first: the timer counts up from below -1 while they lie.
// Two things wait for a body to be gone, so lying bodies must not hold them back:
// - Mission scripts: if_chr_does_not_exist (AI command 0x31) is true only once a
//   character has died AND faded. Objectives, Baron Samedi's three lives in
//   Egyptian, Trevelyan in Cradle and some respawns wait on it (issues #13, #19).
//   Every character a stage's scripts test that way fades at once, as stock.
// - Reinforcements: a guard spawns only while 3 guard slots are free, and a body
//   holds its slot. When free slots run short, the oldest body starts fading.
REXCVAR_DEFINE_INT32(ge_body_seconds, 10, "Game", "Seconds a dead guard stays before fading");
// The game spawns a guard only with >= 3 free slots; keep 2 spare for bursts.
REXCVAR_DEFINE_INT32(ge_body_free_slots, 5, "Debug", "Free guard slots kept by fading the oldest body");
namespace {
constexpr uint32_t kSetupPtr = 0x82F30398u;  // current stage setup; +0x14 = AI list table {list, id}
constexpr uint32_t kChrSlots = 0x830612F4u;  // guard slots (0x2A4 bytes each), count at +4
constexpr uint32_t kChrSize = 0x2A4u;
// AI command lengths (n64decomp bondaicommands.h); 0xAD is a zero-terminated text.
constexpr uint8_t kAiLen[256] = {
    2, 2, 2, 1, 1, 4, 3, 1, 1, 1, 9, 2, 1, 1, 2, 2,
    2, 2, 2, 2, 6, 6, 6, 6, 4, 4, 2, 5, 3, 1, 3, 3,
    2, 1, 1, 2, 4, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 2,
    3, 3, 2, 1, 3, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    3, 2, 2, 2, 4, 2, 2, 3, 3, 3, 3, 4, 4, 7, 7, 5,
    5, 4, 6, 6, 5, 4, 3, 3, 4, 3, 3, 3, 3, 3, 2, 2,
    2, 2, 2, 2, 3, 4, 2, 2, 4, 3, 3, 3, 4, 3, 3, 3,
    3, 3, 4, 4, 4, 4, 3, 3, 3, 3, 3, 3, 4, 4, 3, 3,
    3, 2, 2, 2, 3, 2, 2, 2, 2, 3, 2, 3, 2, 2, 2, 3,
    3, 2, 2, 2, 2, 2, 3, 3, 3, 4, 5, 5, 6, 5, 5, 6,
    6, 6, 7, 6, 6, 7, 6, 6, 7, 2, 3, 3, 4, 50, 1, 1,
    1, 1, 2, 5, 5, 1, 1, 3, 1, 1, 2, 4, 4, 12, 11, 9,
    8, 5, 3, 3, 4, 5, 6, 6, 6, 2, 5, 2, 5, 5, 2, 2,
    4, 2, 1, 1, 3, 6, 4, 2, 1, 5, 1, 1, 2, 1, 1, 2,
    3, 3, 4, 2, 2, 3, 5, 2, 2, 1, 1, 2, 1, 1, 13, 1,
    2, 2, 3, 2, 4, 2, 1, 3, 3, 1, 1, 1, 2, 0, 0, 0};
std::array<bool, 256> g_scripted_chrs{};
uint32_t g_scripted_table = 0;  // the AI list table g_scripted_chrs was read from
std::vector<std::pair<uint32_t, int>> g_fading_for_slot;  // bodies we started fading, frames left
// Bodies lying on our timer: chr -> g_body_tick when ge_corpse_linger last kept it.
// +44 is not a timer while a guard lives, so only bodies seen here count.
std::unordered_map<uint32_t, uint32_t> g_lying;
uint32_t g_body_tick = 0;

bool in_ram(uint32_t a) { return a >= 0x40000000u && a < 0x9F000000u; }

// Reads every AI list of the current stage and notes the characters tested
// with if_chr_does_not_exist. Redone when the stage's setup changes.
void scan_scripted_chrs(uint8_t* base) {
  const uint32_t setup = LD32(base, kSetupPtr);
  const uint32_t table = in_ram(setup) ? LD32(base, setup + 0x14u) : 0u;
  if (table == g_scripted_table) return;
  g_scripted_table = table;
  g_scripted_chrs.fill(false);
  if (!in_ram(table)) return;
  int lists = 0, found = 0;
  for (uint32_t e = table; lists < 512; e += 8u, ++lists) {
    uint32_t o = LD32(base, e);
    if (!in_ram(o)) break;
    for (int n = 0; n < 100000; ++n) {
      const uint8_t c = base[o];
      if (c == 0x04u) break;  // end of list
      if (c == 0xADu) {       // debug text
        int k = 1;
        while (k < 256 && base[o + k] != 0) ++k;
        o += k + 1;
        continue;
      }
      if (kAiLen[c] == 0) {
        REXKRNL_WARN("GEBODIES unknown AI command {:02X} at {:08X}", c, o);
        break;
      }
      if (c == 0x31u && base[o + 1] < 0xF0u && !g_scripted_chrs[base[o + 1]]) {
        g_scripted_chrs[base[o + 1]] = true;
        ++found;
      }
      o += kAiLen[c];
    }
  }
  REXKRNL_INFO("GEBODIES stage {}: {} AI lists, {} characters fade at once", LD32(base, GE_CURRENT_STAGE),
               lists, found);
}
}  // namespace

// Called each frame (input poll): when fewer than ge_body_free_slots guard slots
// are free, the oldest lying body starts its fade so reinforcements can come.
void ge_corpse_slots_tick(uint8_t* base) {
  scan_scripted_chrs(base);
  const uint32_t slots = LD32(base, kChrSlots);
  const uint32_t count = LD32(base, kChrSlots + 4u);
  if (!in_ram(slots) || count == 0 || count > 200) {
    g_fading_for_slot.clear();
    return;
  }
  ++g_body_tick;
  int free_slots = 0;
  for (uint32_t i = 0; i < count; ++i)
    if (LD32(base, slots + i * kChrSize + 0x1Cu) == 0) ++free_slots;  // no model: free
  uint32_t oldest = 0;
  int32_t oldest_t = INT32_MIN;
  for (auto it = g_lying.begin(); it != g_lying.end();) {
    const uint32_t chr = it->first;
    const int32_t t = static_cast<int32_t>(LD32(base, chr + 44u));
    if (g_body_tick - it->second > 3u || LD32(base, chr + 0x1Cu) == 0 || t > -2) {
      it = g_lying.erase(it);
      continue;
    }
    if (t > oldest_t) {  // our timer counts up towards -1: the highest lay longest
      oldest_t = t;
      oldest = chr;
    }
    ++it;
  }
  int pending = 0;  // bodies already fading for a slot: their slots come free soon
  for (auto it = g_fading_for_slot.begin(); it != g_fading_for_slot.end();) {
    if (LD32(base, it->first + 0x1Cu) == 0 || --it->second <= 0) {
      it = g_fading_for_slot.erase(it);
    } else {
      ++pending;
      ++it;
    }
  }
  if (oldest && free_slots + pending < REXCVAR_GET(ge_body_free_slots)) {
    REXKRNL_INFO("GEBODIES {} guard slots free: chr {} fades now", free_slots + pending,
                 static_cast<int16_t>(LD16(base, oldest)));
    ST32(base, oldest + 44u, 0u);  // start the stock fade (90 frames)
    g_fading_for_slot.emplace_back(oldest, 180);
    g_lying.erase(oldest);
  }
}

bool ge_corpse_linger(PPCRegister& r3) {
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  const uint32_t chr = r3.u32;
  const int32_t t = static_cast<int32_t>(LD32(base, chr + 44u));
  if (t >= 0) return false;  // fading: the game's own code
  const int16_t num = static_cast<int16_t>(LD16(base, chr));
  if (num >= 0 && num < 256 && g_scripted_chrs[num]) {  // a script waits for it
    if (t == -1) REXKRNL_INFO("GEBODIES chr {} died: a script waits for it, fades at once", num);
    return false;
  }
  const int32_t linger = std::clamp(REXCVAR_GET(ge_body_seconds), 0, 600) * 60;
  if (t == -1) {  // just died
    REXKRNL_INFO("GEBODIES chr {} died: lies {} s", num, linger / 60);
    if (linger == 0) return false;
    ST32(base, chr + 44u, static_cast<uint32_t>(-2 - linger));
    g_lying[chr] = g_body_tick;
    return true;
  }
  const int32_t clock = static_cast<int32_t>(LD32(base, 0x82F1E710u));  // frames this tick
  const int32_t next = t + std::max(clock, 1);
  ST32(base, chr + 44u, static_cast<uint32_t>(next >= -1 ? 0 : next));
  g_lying[chr] = g_body_tick;
  return true;
}

// Multiplayer character select (menu 16, sub_820FBAB0). The game takes left /
// right and confirm, and B only takes back a confirmed choice. For the mouse and
// keyboard: a click on a side portrait scrolls to it, a click on the middle one
// (or its name) picks it, the wheel scrolls, and B / Esc / right click before
// confirming goes back with the character that was chosen before. The game
// drops left / right presses while the portraits slide, so moves go to a goal
// index and press again until it is reached. Player 1 only (the keyboard's).
void ge_charsel_tick(uint8_t* base) {
  constexpr uint32_t kIndex = 0x82F60C8Cu;    // player 1's character
  constexpr uint32_t kConfirmed = 0x82F60F30u;
  static int orig = -1, goal = -1, tries = 0, cap = 0, settle = 0, phase = 0;
  static bool press_a = false, b_was = true, lmb_was = true;
  static uint16_t current = 0;
  const bool here = LD32(base, GE_CURRENT_STAGE) == GE_TITLE_STAGE && LD32(base, 0x8272B35Cu) == 16u;
  if (!here) {
    orig = goal = -1;
    phase = 0;
    g_charsel_active = false;
    g_test_menu_click = false;
    return;
  }
  g_charsel_active = true;
  const int idx = static_cast<int32_t>(LD32(base, kIndex));
  const bool confirmed = LD32(base, kConfirmed) != 0;
  const bool lmb = ge_game_has_focus() && (GeKeyState(VK_LBUTTON) & 0x8000) != 0;
  if (orig < 0) {
    orig = idx;
    b_was = true;
    lmb_was = lmb;
    REXKRNL_INFO("GECHARSEL open, character {}", idx);
  }
  auto set_goal = [&](int g, bool a) {
    goal = std::max(0, g);
    press_a = a;
    tries = 0;
    cap = std::abs(goal - idx) * 4 + 4;
  };
  uint16_t buttons = LD16(base, GE_PAD0);
  const bool b = (buttons & BTN_B) != 0 ||
                 (ge_game_has_focus() && ((GeKeyState(VK_ESCAPE) & 0x8000) ||
                                          (GeKeyState(VK_RBUTTON) & 0x8000)));
  if (!confirmed) {
    if (b) ST16(base, GE_PAD0, static_cast<uint16_t>(buttons & ~BTN_B));
    if (b && !b_was && goal < 0) {
      REXKRNL_INFO("GECHARSEL back: return to character {}", orig);
      set_goal(orig, true);
    }
    const int up = g_wheel_up_queue.exchange(0, std::memory_order_relaxed);
    const int down = g_wheel_down_queue.exchange(0, std::memory_order_relaxed);
    const int net = down - up;
    if (net != 0 && !press_a) set_goal((goal >= 0 ? goal : idx) + net, false);
    const bool click = (lmb && !lmb_was) || g_test_menu_click;
    if (click) {
      // Menu units: portraits 84 apart, the middle one at x 213, y 57..144,
      // its name just below.
      const float x = LDF32(base, GE_MENU_XY), y = LDF32(base, GE_MENU_XY + 4);
      const int k = static_cast<int>(std::lround((x - 213.3f) / 83.9f));
      const bool hit = std::abs(k) <= 2 && std::fabs(x - (213.3f + 83.9f * k)) <= 36.f &&
                       y >= 55.f && y <= (k == 0 ? 165.f : 144.f);
      if (hit && k != 0) set_goal((goal >= 0 ? goal : idx) + k, false);
      else if (hit) set_goal(goal >= 0 ? goal : idx, true);
    }
  } else {
    goal = -1;
    g_wheel_up_queue.store(0, std::memory_order_relaxed);
    g_wheel_down_queue.store(0, std::memory_order_relaxed);
  }
  b_was = b;
  lmb_was = lmb;
  g_test_menu_click = false;

  // Presses: 6 polls down, 6 up, then a pause for the portraits to settle.
  if (phase > 0) {
    if (--phase == 0) phase = -6;
  } else if (phase < 0) {
    ++phase;
  } else if (goal >= 0) {
    if (settle > 0) {
      --settle;
    } else if (idx == goal || tries >= cap) {
      if (idx == goal && press_a) {
        current = BTN_A;
        phase = 6;
      }
      goal = -1;
      press_a = false;
    } else {
      ++tries;
      current = goal > idx ? BTN_DPAD_RIGHT : BTN_DPAD_LEFT;
      phase = 6;
      settle = 6;
    }
  }
  if (phase > 0) ST16(base, GE_PAD0, static_cast<uint16_t>(LD16(base, GE_PAD0) | current));
}

// The character select page draws no crosshair; draw it last, as other pages do
// (sub_820EC700), at the end of its draw (sub_820FB2D0, 0x820FB7B0).
void ge_charsel_cursor() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (!REXCVAR_GET(ge_mouselook_enable)) return;
  const PPCContext saved = *ctx;
  sub_820EC700(*ctx, base);
  *ctx = saved;
}

// Keyboard binds. Defaults are a placeholder layout; the user's preferred layout
// is hard-set at boot (ge_app OnConfigurePaths) and rebindable in the menu.
REXCVAR_DEFINE_BOOL(ge_keyboard_enable, true, "Input", "Map keyboard keys to controller buttons");
REXCVAR_DEFINE_BOOL(ge_debug_dump_image, false, "Debug",
                    "Write the loaded guest image to ge_guest_image.bin once (research aid)");
REXCVAR_DEFINE_STRING(ge_key_mv_up, "W", "Input/Keybinds", "Move forward (left stick up)");
REXCVAR_DEFINE_STRING(ge_key_mv_down, "S", "Input/Keybinds", "Move back (left stick down)");
REXCVAR_DEFINE_STRING(ge_key_mv_left, "A", "Input/Keybinds", "Move left (left stick left)");
REXCVAR_DEFINE_STRING(ge_key_mv_right, "D", "Input/Keybinds", "Move right (left stick right)");
REXCVAR_DEFINE_STRING(ge_key_a, "E", "Input/Keybinds", "Activate (A button)");
REXCVAR_DEFINE_STRING(ge_key_b, "Q", "Input/Keybinds", "Cycle gadgets (B button)");
REXCVAR_DEFINE_STRING(ge_key_x, "R", "Input/Keybinds", "Reload (X button)");
REXCVAR_DEFINE_STRING(ge_key_y, "WheelUp", "Input/Keybinds", "Cycle weapons forward (Y button)");
REXCVAR_DEFINE_STRING(ge_key_weapon_back, "WheelDown", "Input/Keybinds", "Cycle weapons backward");
REXCVAR_DEFINE_STRING(ge_key_lt, "RMB", "Input/Keybinds", "Left trigger");
REXCVAR_DEFINE_STRING(ge_key_rt, "LMB", "Input/Keybinds", "Right trigger");
REXCVAR_DEFINE_STRING(ge_key_lb, "RMB", "Input/Keybinds", "Precise aim (left shoulder)");
REXCVAR_DEFINE_STRING(ge_key_rb, "F", "Input/Keybinds", "Toggle graphics (right shoulder)");
REXCVAR_DEFINE_STRING(ge_key_l3, "Control", "Input/Keybinds", "Crouch (left stick press)");
// Not on the Keyboard & Mouse page; a gamepad's own R3 is unaffected.
REXCVAR_DEFINE_STRING(ge_key_r3, "", "Input/Keybinds", "Right stick press");
REXCVAR_DEFINE_STRING(ge_key_dup, "Up", "Input/Keybinds", "D-pad up");
REXCVAR_DEFINE_STRING(ge_key_ddown, "Down", "Input/Keybinds", "D-pad down");
REXCVAR_DEFINE_STRING(ge_key_dleft, "Left", "Input/Keybinds", "D-pad left");
REXCVAR_DEFINE_STRING(ge_key_dright, "Right", "Input/Keybinds", "D-pad right");
REXCVAR_DEFINE_STRING(ge_key_start, "Return,Escape", "Input/Keybinds", "Start button");
REXCVAR_DEFINE_STRING(ge_key_back, "Tab", "Input/Keybinds", "Back button");
// Right analog stick (look/aim) as keyboard binds (#63). Unbound by default so
// they never fight mouse-look; bind them (e.g. arrow keys) for keyboard-only look.
// They feed the guest's native right-stick, so they work alongside the mouse.
REXCVAR_DEFINE_STRING(ge_key_look_up, "", "Input/Keybinds", "Look up (right stick up)");
REXCVAR_DEFINE_STRING(ge_key_look_down, "", "Input/Keybinds", "Look down (right stick down)");
REXCVAR_DEFINE_STRING(ge_key_look_left, "", "Input/Keybinds", "Look left (right stick left)");
REXCVAR_DEFINE_STRING(ge_key_look_right, "", "Input/Keybinds", "Look right (right stick right)");
// Bumped when the default action keys change; older saved binds are reset once.
REXCVAR_DEFINE_INT32(ge_keymap_version, 0, "Input/Keybinds", "Key layout version (internal)");

namespace ge {
// The PC action layout (2026-09-27): Activate E, Cycle Gadgets Q, Reload R,
// Cycle Weapons wheel (up forward, down backward), Precise Aim right click,
// Toggle Graphics F, Crouch Ctrl.
// Saved binds from earlier layouts are put back to these defaults once.
// Returns true when ge.toml needs saving.
bool MigrateKeymap() {
  constexpr int32_t kVersion = 3;
  if (REXCVAR_GET(ge_keymap_version) >= kVersion) return false;
  static const std::pair<const char*, const char*> kDefaults[] = {
      {"ge_key_a", "E"},     {"ge_key_b", "Q"},   {"ge_key_x", "R"},
      {"ge_key_y", "WheelUp"},                    {"ge_key_weapon_back", "WheelDown"},
      {"ge_key_lb", "RMB"},
      {"ge_key_rb", "F"},    {"ge_key_l3", "Control"}, {"ge_key_r3", ""}};
  if (REXCVAR_GET(ge_keymap_version) < 1)
    for (const auto& [cvar, key] : kDefaults) rex::cvar::SetFlagByName(cvar, key);
  // Layout 2: right click is Precise Aim in a mission and Back in the menus, so
  // an older Back-on-right-click bind goes back to Tab.
  if (rex::cvar::GetFlagByName("ge_key_back") == "RMB") rex::cvar::SetFlagByName("ge_key_back", "Tab");
  // Layout 3: the wheel's two directions are separate binds. The old default is
  // split; a wheel-down the player put on another action stays there alone.
  if (rex::cvar::GetFlagByName("ge_key_y") == "WheelUp,WheelDown") rex::cvar::SetFlagByName("ge_key_y", "WheelUp");
  for (const char* cvar : {"ge_key_y", "ge_key_a", "ge_key_b", "ge_key_x", "ge_key_lb", "ge_key_rb", "ge_key_lt",
                           "ge_key_rt", "ge_key_l3", "ge_key_start", "ge_key_back"})
    if (rex::cvar::GetFlagByName(cvar).find("WheelDown") != std::string::npos)
      rex::cvar::SetFlagByName("ge_key_weapon_back", "");
  REXCVAR_SET(ge_keymap_version, kVersion);
  REXKRNL_INFO("GEKEYS action keys updated to layout {}", kVersion);
  return true;
}

// Centre Dot (ge_center_dot, up to v0.9.11) is now one of the Crosshair's shapes: a
// copy that had it on keeps its dot. Returns true when ge.toml needs saving.
bool MigrateCenterDot() {
  if (rex::cvar::GetFlagByName("ge_center_dot") != "true") return false;
  if (rex::cvar::GetFlagByName("ge_crosshair") == "off") rex::cvar::SetFlagByName("ge_crosshair", "dot");
  rex::cvar::SetFlagByName("ge_center_dot", "false");
  return true;
}

// Key capture in the Keyboard & Mouse page: a wheel notch since the last call,
// as "WheelUp" / "WheelDown" (GetAsyncKeyState cannot see the wheel).
std::string TakeWheelNotch() {
  if (g_wheel_up_queue.exchange(0, std::memory_order_relaxed) > 0) {
    g_wheel_down_queue.store(0, std::memory_order_relaxed);
    return "WheelUp";
  }
  if (g_wheel_down_queue.exchange(0, std::memory_order_relaxed) > 0) return "WheelDown";
  return {};
}
}  // namespace ge

// Runs once per controller poll, after XamInputGetState fills the slot-0 buffer
// and before the guest dispatches it. OR our keyboard buttons in, and set the
// left stick / triggers when their keys are held (pad input is preserved).
void ge_mouse_camera(uint8_t* base);  // defined above
void ge_apply_ce_data_patches(uint8_t* base);  // ge_ce_patches.cpp
void ge_help_natalya_tick(uint8_t* base);      // ge_coop.cpp
void ge_coop_watch_tick(uint8_t* base);        // ge_coop.cpp
void ge_fix_level_doorways(uint8_t* base);     // ge_level_doorways.cpp
void ge_multiplayer_level_titles(uint8_t* base);  // ge_native_menu.cpp
namespace ge { void ApplyPortraitTable(uint8_t* base); }  // ge_portraits.cpp

// Pause menu > Keyboard Controls page: up / down choose a bind, A (E, Enter, a
// pad's A) waits for a new key (ge::WatchKbdBegin). Runs after the keyboard has
// been mapped onto the pad, so the pad holds every source; Enter is the pad's
// Start here, which would close the pause menu, so it is taken as A instead.
static void ge_watch_kbd_input(uint8_t* base) {
  static uint16_t was = 0xFFFF;
  const bool active = ge::WatchKeyboardPage() && g_watch_open.load(std::memory_order_relaxed) &&
                      LD32(base, GE_WATCH_TAB) == 2u && !ge::WatchKbdCapturing();
  if (!active) {
    was = 0xFFFF;  // a button held as the page opens does not count
    return;
  }
  uint16_t buttons = LD16(base, GE_PAD0);
  if (ge_game_has_focus() && (GeKeyState(VK_RETURN) & 0x8000)) {
    buttons = static_cast<uint16_t>((buttons & ~BTN_START) | BTN_A);
  }
  const int16_t ly = static_cast<int16_t>(LD16(base, GE_PAD0 + 6));
  if (ly > 16000) buttons |= BTN_DPAD_UP;
  if (ly < -16000) buttons |= BTN_DPAD_DOWN;
  const uint16_t edge = static_cast<uint16_t>(buttons & ~was);
  was = buttons;
  const int rows = ge::WatchKbdRows();
  int sel = ge::WatchKbdSelected();
  if (edge & BTN_DPAD_UP) sel = sel <= 1 ? rows - 1 : sel - 1;
  if (edge & BTN_DPAD_DOWN) sel = sel >= rows - 1 ? 1 : sel + 1;
  ge::WatchKbdSelect(sel);
  if (edge & BTN_A) ge::WatchKbdBegin(sel);
  // The page's own pad input is off (ge_watch_keyboard_page_input); Start from Enter too.
  ST16(base, GE_PAD0, static_cast<uint16_t>(LD16(base, GE_PAD0) &
                                            ~(BTN_A | BTN_DPAD_UP | BTN_DPAD_DOWN |
                                              ((GeKeyState(VK_RETURN) & 0x8000) ? BTN_START : 0))));
}

// Keyboard and mouse buttons -> the slot-0 pad (ge_inject_keyboard, focused only).
static void ge_keyboard_buttons(uint8_t* base) {
  g_menu_back_keys = LD32(base, GE_CURRENT_STAGE) == GE_TITLE_STAGE;
  uint16_t add = 0;
  if (g_menu_back_keys &&
      ((GeKeyState(VK_ESCAPE) & 0x8000) || (GeKeyState(VK_RBUTTON) & 0x8000)))
    add |= BTN_B;
  if (ge_key_down("ge_key_a")) add |= BTN_A;
  if (ge_key_down("ge_key_b")) add |= BTN_B;
  if (ge_key_down("ge_key_x")) add |= BTN_X;
  if (ge_key_down("ge_key_y")) add |= BTN_Y;
  if (ge_key_down("ge_key_lb")) add |= BTN_LSHOULDER;
  if (ge_key_down("ge_key_rb")) add |= BTN_RSHOULDER;
  if (ge_key_down("ge_key_l3")) add |= BTN_LTHUMB;
  if (ge_key_down("ge_key_r3")) add |= BTN_RTHUMB;
  if (ge_key_down("ge_key_dup")) add |= BTN_DPAD_UP;
  if (ge_key_down("ge_key_ddown")) add |= BTN_DPAD_DOWN;
  if (ge_key_down("ge_key_dleft")) add |= BTN_DPAD_LEFT;
  if (ge_key_down("ge_key_dright")) add |= BTN_DPAD_RIGHT;
  if (ge_key_down("ge_key_start")) add |= BTN_START;
  if (ge_key_down("ge_key_back")) add |= BTN_BACK;
  // While the hidden debug menu is up (byte 0x82F0CB98, set by its F9 toggle
  // sub_82091FA0): Enter selects like E (instead of Start), Backspace backs out
  // like Escape, and the Up/Down arrows move like W/S (below).
  const bool debug_menu = base[0x82F0CB98u] != 0;
  if (debug_menu) {
    if (GeKeyState(VK_RETURN) & 0x8000) {
      add |= BTN_A;
      if (!(GeKeyState(VK_ESCAPE) & 0x8000)) add &= static_cast<uint16_t>(~BTN_START);
    }
    // Exactly what Escape does here: B on the front end, Start in a mission.
    if (GeKeyState(VK_BACK) & 0x8000) add |= g_menu_back_keys ? BTN_B : BTN_START;
  }
  if (add) ST16(base, GE_PAD0 + 0, LD16(base, GE_PAD0 + 0) | add);

  if (ge_key_down("ge_key_lt")) base[GE_PAD0 + 2] = 0xFF;
  if (ge_key_down("ge_key_rt")) base[GE_PAD0 + 3] = 0xFF;

  int16_t lx = 0, ly = 0;
  if (ge_key_down("ge_key_mv_left")) lx = -32767;
  if (ge_key_down("ge_key_mv_right")) lx = 32767;
  if (ge_key_down("ge_key_mv_up")) ly = 32767;
  if (ge_key_down("ge_key_mv_down")) ly = -32767;
  if (debug_menu && (GeKeyState(VK_UP) & 0x8000)) ly = 32767;
  if (debug_menu && (GeKeyState(VK_DOWN) & 0x8000)) ly = -32767;
  if (lx) ST16(base, GE_PAD0 + 4, static_cast<uint16_t>(lx));
  if (ly) ST16(base, GE_PAD0 + 6, static_cast<uint16_t>(ly));

  // Right stick (look/aim) -> slot-0 gamepad RX(+8)/RY(+10), s16 BE (#63). Feeds
  // the guest's native right-stick look, so it coexists with mouse-look.
  int16_t rx = 0, ry = 0;
  if (ge_key_down("ge_key_look_left")) rx = -32767;
  if (ge_key_down("ge_key_look_right")) rx = 32767;
  if (ge_key_down("ge_key_look_up")) ry = 32767;
  if (ge_key_down("ge_key_look_down")) ry = -32767;
  if (rx) ST16(base, GE_PAD0 + 8, static_cast<uint16_t>(rx));
  if (ry) ST16(base, GE_PAD0 + 10, static_cast<uint16_t>(ry));
}

// Multiplayer floor-collision edits. Floors are N64 "stan" tiles in the data
// segment; each tile point is {s16 x, y, z; u16 link}, where link names the tile
// across the edge to the next point and 0 makes that edge a wall. Both tiles of
// an edge carry a link, so a wall needs both set to 0; moving a point's
// coordinates reshapes every tile that shares it. The edits apply only in
// a multiplayer match on that stage (players[1] set) and are put back otherwise,
// so the solo missions keep the stock floors.
namespace {
struct StanEdge {
  uint32_t stage;
  uint32_t addr;    // guest address of the u16 (a link or a coordinate)
  uint16_t mp_value;
  uint16_t stock;   // read at boot
};
StanEdge g_stan_edges[] = {
    // Bunker: the doorway from the interior (room 4) to the snow outside
    // (room 68), tile 21 <-> tile 1274 of the Bunker II stan at 0x827FE5E0.
    {0x1Bu, 0x827FE8AEu, 0x0000u, 0},
    {0x1Bu, 0x82808ADEu, 0x0000u, 0},
    // Frigate: the two balcony doorways at (+-597, -158) are 31-32 stan units
    // wide, about the player collision circle, so players caught on the frame.
    // Move the threshold tiles' side points out 6 units each way (z -54/-55 ->
    // -48/-49, -86 -> -92) in the Frigate stan at 0x827B6DC8.
    {0x1Au, 0x827B7FE4u, 0xFFD0u, 0}, {0x1Au, 0x827B7FECu, 0xFFA4u, 0},
    {0x1Au, 0x827B7FF4u, 0xFFA4u, 0}, {0x1Au, 0x827B8004u, 0xFFD0u, 0},
    {0x1Au, 0x827B800Cu, 0xFFD0u, 0}, {0x1Au, 0x827B8014u, 0xFFA4u, 0},
    {0x1Au, 0x827B8034u, 0xFFA4u, 0}, {0x1Au, 0x827B803Cu, 0xFFD0u, 0},
    {0x1Au, 0x827B8F3Cu, 0xFFA4u, 0}, {0x1Au, 0x827B8F44u, 0xFFCFu, 0},
    {0x1Au, 0x827B8F4Cu, 0xFFCFu, 0}, {0x1Au, 0x827B8F5Cu, 0xFFA4u, 0},
    {0x1Au, 0x827B8F64u, 0xFFA4u, 0}, {0x1Au, 0x827B8F6Cu, 0xFFCFu, 0},
    {0x1Au, 0x827B8FE4u, 0xFFCFu, 0}, {0x1Au, 0x827B8FECu, 0xFFA4u, 0},
    {0x1Au, 0x827C5824u, 0xFFD0u, 0}, {0x1Au, 0x827C582Cu, 0xFFA4u, 0},
    {0x1Au, 0x827C5A74u, 0xFFA4u, 0}, {0x1Au, 0x827C5A7Cu, 0xFFCFu, 0},
    {0x1Au, 0x827C5B0Cu, 0xFFCFu, 0}, {0x1Au, 0x827C5B14u, 0xFFA4u, 0},
    {0x1Au, 0x827C5B1Cu, 0xFFA4u, 0}, {0x1Au, 0x827C5B2Cu, 0xFFCFu, 0},
    {0x1Au, 0x827C5B34u, 0xFFCFu, 0}, {0x1Au, 0x827C5B3Cu, 0xFFA4u, 0},
    {0x1Au, 0x827C5B4Cu, 0xFFCFu, 0}, {0x1Au, 0x827C5B54u, 0xFFA4u, 0},
    {0x1Au, 0x827C5B5Cu, 0xFFA4u, 0}, {0x1Au, 0x827C5B6Cu, 0xFFCFu, 0},
    {0x1Au, 0x827C5B74u, 0xFFCFu, 0}, {0x1Au, 0x827C5B7Cu, 0xFFA4u, 0},
    {0x1Au, 0x827C5B8Cu, 0xFFA4u, 0}, {0x1Au, 0x827C5B94u, 0xFFD0u, 0},
    {0x1Au, 0x827C5B9Cu, 0xFFD0u, 0}, {0x1Au, 0x827C5BACu, 0xFFA4u, 0},
    {0x1Au, 0x827C5BB4u, 0xFFA4u, 0}, {0x1Au, 0x827C5BBCu, 0xFFD0u, 0},
    {0x1Au, 0x827C5BCCu, 0xFFA4u, 0}, {0x1Au, 0x827C5BD4u, 0xFFD0u, 0},
    {0x1Au, 0x827C5BDCu, 0xFFD0u, 0}, {0x1Au, 0x827C5BECu, 0xFFA4u, 0},
    {0x1Au, 0x827C5BF4u, 0xFFA4u, 0}, {0x1Au, 0x827C5BFCu, 0xFFD0u, 0},
    // Frigate: let players drop off the upper deck's ledge at z -2126 (stan) onto
    // the deck below. The ledge tiles 904/917 link down to tile 842 and 842's
    // edge links back up to 904; the drop is too high to climb, so it stays
    // one-way.
    {0x1Au, 0x827BE24Eu, 0x0DA4u, 0}, {0x1Au, 0x827BE3DEu, 0x0DA4u, 0},
    {0x1Au, 0x827BDA86u, 0x0E9Cu, 0},
};
void ge_stan_edge_tick(uint8_t* base) {
  static bool read = false;
  if (!read) {
    read = true;
    for (StanEdge& e : g_stan_edges) e.stock = LD16(base, e.addr);
  }
  const uint32_t stage = LD32(base, GE_CURRENT_STAGE);
  const bool mp = LD32(base, GE_PLAYER_PTR + 4u) != 0u;
  for (const StanEdge& e : g_stan_edges) {
    const uint16_t want = (mp && stage == e.stage) ? e.mp_value : e.stock;
    if (LD16(base, e.addr) != want) ST16(base, e.addr, want);
  }
}
// See-through door models (issue #19). Some of Rare's converted N64 door models
// store vertex alpha 0 (some 0x3F/0x40) and near-black colours. The N64 ignored
// that alpha; the 360 prop shader multiplies the output alpha by it and blends,
// so those parts drew nothing while their collision worked:
// - Egyptian's stone models cryptdoor1a/2a/2b/3/4: the secret doors, the panels
//   over the four autoguns around the golden gun, the golden gun's pedestal
//   ("invisible walls", missing textures).
// - doordest2 (model 0x99, multiplayer Frigate): the door's back drew nothing,
//   so it looked one-sided.
// Their vertex buffers are copies of the file's vertex block in physical memory:
// find each block by the bytes in the player's own file and make the broken
// vertices opaque. Both graphics modes draw these blocks, so their colour follows
// the mode and is redone when it changes. Vertices that were opaque keep theirs.
namespace {
struct SeeThroughModel {
  const char* rel;  // under assets
  uint32_t size;    // stock file size, so other data is left alone
  uint32_t offset;  // vertex block in the file (24-byte vertices, colour A, B, G, R at +20)
  uint32_t count;
  bool stone;       // Egyptian stone (colour per graphics mode) or the Frigate door
};
constexpr SeeThroughModel kSeeThroughModels[] = {
    {"files/original/prop/cryptdoor1a/default.bin", 31704, 0x708, 24, true},
    {"files/new/prop/cryptdoor1a/default.bin", 31676, 0x6F4, 24, true},
    {"files/original/prop/cryptdoor2a/default.bin", 31704, 0x708, 24, true},
    {"files/new/prop/cryptdoor2a/default.bin", 31676, 0x6F4, 24, true},
    {"files/original/prop/cryptdoor2b/default.bin", 31704, 0x708, 24, true},
    {"files/new/prop/cryptdoor2b/default.bin", 31676, 0x6F4, 24, true},
    {"files/original/prop/cryptdoor3/default.bin", 41072, 0x84C, 48, true},
    {"files/new/prop/cryptdoor3/default.bin", 41044, 0x834, 48, true},
    {"files/original/prop/cryptdoor4/default.bin", 22284, 0x5B8, 24, true},
    {"files/new/prop/cryptdoor4/default.bin", 22268, 0x5AC, 24, true},
    {"files/original/prop/doordest2/default.bin", 72320, 0xE7C, 52, false},
    {"files/new/prop/doordest2/default.bin", 72280, 0xE58, 52, false},
};
constexpr uint32_t kVertexStride = 24u;

std::filesystem::path ge_assets_root() {
  std::filesystem::path root = rex::filesystem::GetExecutableFolder();
  std::string name = root.filename().string();
  for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (name == "runtime") root = root.parent_path();  // release: resources\runtime -> resources\assets
  return root / "assets";
}

// The stock vertex blocks (read once from the player's files; empty if a file differs).
const std::vector<std::vector<uint8_t>>& see_through_blocks() {
  static std::vector<std::vector<uint8_t>> blocks;
  static bool read = false;
  if (read) return blocks;
  read = true;
  const std::filesystem::path root = ge_assets_root();
  for (const SeeThroughModel& m : kSeeThroughModels) {
    std::vector<uint8_t> block;
    std::error_code ec;
    const std::filesystem::path p = root / m.rel;
    if (std::filesystem::file_size(p, ec) == m.size && !ec) {
      if (FILE* f = _wfopen(p.c_str(), L"rb")) {
        block.resize(m.count * kVertexStride);
        if (std::fseek(f, static_cast<long>(m.offset), SEEK_SET) != 0 ||
            std::fread(block.data(), 1, block.size(), f) != block.size())
          block.clear();
        std::fclose(f);
      }
    }
    if (block.empty()) REXKRNL_WARN("GEDOORS {} not as expected: left alone", m.rel);
    blocks.push_back(std::move(block));
  }
  return blocks;
}

// Blocks patched since the stage loaded: guest address, model index.
std::vector<std::pair<uint32_t, size_t>> g_see_through_found;

// Makes the broken vertices of a found block opaque in the colour for the mode.
// Egyptian stone, classic graphics: from Rare's per-face value (0x00-0x33), as
// 0xE0 - 2x with a slightly cool tint, which matches N64 footage: the carved
// panels darker blue-grey, the plain sides lighter.
// Remastered (with the temple textures swapped in): a flat warm stone grey.
// The Frigate door: the grey of its other side. Which vertices were broken
// comes from the stock block.
//
// The remastered cryptdoor2a and 2b (a stone door of three pieces: 2b over 2a over
// a 2b turned upside down) also get new texture coordinates: they were laid out for
// the N64's plain sand, so the temple wall's stones (see ge_egypt_set_texture) broke
// off at every joint. The wall's picture lies on its side: its upright joints, 0.13
// apart, are the courses here, and every piece's edges fall on one, whichever way
// up it is.
void stone_door_courses(uint8_t* base, const std::pair<uint32_t, size_t>& f) {
  const SeeThroughModel& m = kSeeThroughModels[f.second];
  const bool tall = std::strstr(m.rel, "new/prop/cryptdoor2a") != nullptr;
  if (!tall && !std::strstr(m.rel, "new/prop/cryptdoor2b")) return;
  const auto& stock = see_through_blocks()[f.second];
  const auto at = [&](size_t v, int axis) {
    uint32_t w;
    std::memcpy(&w, stock.data() + v * kVertexStride + axis * 4, 4);
    w = __builtin_bswap32(w);
    float value;
    std::memcpy(&value, &w, 4);
    return value;
  };
  constexpr float kJoint = 0.238f, kCourse = 0.130f, kEnd = 0.09f;  // in the wall's picture
  const float tile = tall ? 16384.0f : 8192.0f;                     // one picture in these coordinates
  float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
  for (size_t v = 0; v < m.count; ++v)
    for (int a = 0; a < 3; ++a) lo[a] = std::min(lo[a], at(v, a)), hi[a] = std::max(hi[a], at(v, a));
  for (size_t q = 0; q + 4 <= m.count; q += 4) {
    if (tall && q == 16) continue;  // the carved side
    int flat = 0;                   // the axis this face looks along
    for (int a = 1; a < 3; ++a)
      if (at(q, a) == at(q + 1, a) && at(q, a) == at(q + 2, a)) flat = a;
    for (size_t v = q; v < q + 4; ++v) {
      const int down = flat == 1 ? 2 : 1, along = flat == 0 ? 2 : 0;
      const float u = kJoint + kCourse * (hi[down] - at(v, down)) / 50.0f;  // four courses, two, or one
      const float w = kEnd + 0.0018f * (at(v, along) - lo[along]);
      const uint32_t uv = uint32_t(uint16_t(int16_t(u * tile))) << 16 | uint16_t(int16_t(w * tile));
      ST32(base, f.first + uint32_t(v) * kVertexStride + 16u, uv);
    }
  }
}

void see_through_colour(uint8_t* base, const std::pair<uint32_t, size_t>& f, bool classic) {
  const auto& stock = see_through_blocks()[f.second];
  const SeeThroughModel& m = kSeeThroughModels[f.second];
  uint8_t* q = base + f.first;
  bool courses = false;
  for (size_t v = 0; v < stock.size(); v += kVertexStride) {
    if (stock[v + 20] >= 0x80) continue;
    // Still our block (the game may have reused the memory): position unchanged.
    if (std::memcmp(q + v, stock.data() + v, 12) != 0) return;
    if (!courses) {
      stone_door_courses(base, f);
      courses = true;
    }
    uint8_t bgr[3] = {0xA0, 0xA0, 0xA0};
    if (m.stone && classic) {
      constexpr int tint[3] = {255, 240, 224};  // B, G, R: slightly cool, like the N64's
      for (int c = 0; c < 3; ++c)
        bgr[c] = static_cast<uint8_t>(std::clamp(0xE0 - stock[v + 21 + c] * 2, 0, 255) * tint[c] / 255);
    } else if (m.stone) {
      // The door of three pieces stands at the end of a dark passage.
      const bool passage = std::strstr(m.rel, "cryptdoor2") != nullptr;
      const uint8_t grey[2][3] = {{0x70, 0x7C, 0x88}, {0x36, 0x3C, 0x42}};
      std::memcpy(bgr, grey[passage], 3);
    }
    q[v + 20] = 0xFF;
    std::memcpy(q + v + 21, bgr, 3);
  }
}

// Scans [from, to) of the 0xA0000000 physical view (16-byte steps) for the
// stock blocks and patches them; a block may run on past `to`. Returns how
// many blocks it changed. The whole view is 512 MB: done in one go it held the
// game thread ~200 ms (a stutter after every graphics switch), so the tick
// below scans it a slice per frame.
int see_through_patch_range(uint8_t* base, bool classic, uint8_t* from, uint8_t* to) {
  const auto& blocks = see_through_blocks();
  uint32_t firsts[std::size(kSeeThroughModels)] = {};
  bool lead[256] = {};  // quick reject: the low byte of any block's first word
  bool any = false;
  for (size_t i = 0; i < blocks.size(); ++i) {
    if (blocks[i].empty()) continue;
    std::memcpy(&firsts[i], blocks[i].data(), 4);
    lead[firsts[i] & 0xFF] = true;
    any = true;
  }
  if (!any) return 0;
  int changed = 0;
  uint8_t* const lo = base + 0xA0000000ull;
  uint8_t* const hi = base + 0xC0000000ull;
  size_t longest = 0;
  for (const auto& b : blocks) longest = std::max(longest, b.size());
  // Read-only pages here are the GPU caches' write watches: a store into them is
  // caught and invalidates the cached copy, exactly as for the game's own stores.
  ge_for_each_readable(from, to + std::min(longest, size_t(hi - to)), [&](uint8_t* p, uint8_t* const end) {
    uint8_t* const first = lo + ((p - lo + 15) & ~uintptr_t(15));
    uint8_t* const stop = std::min(end, to);
    for (uint8_t* q = first; q < stop && q + 4 <= end; q += 16) {
      if (!lead[*q]) continue;
      uint32_t w;
      std::memcpy(&w, q, 4);
      for (size_t i = 0; i < blocks.size(); ++i) {
        const auto& b = blocks[i];
        if (b.empty() || w != firsts[i] || q + b.size() > end || std::memcmp(q, b.data(), b.size()) != 0)
          continue;
        const uint32_t at = static_cast<uint32_t>(q - base);
        const bool known = std::any_of(g_see_through_found.begin(), g_see_through_found.end(),
                                       [&](const auto& f) { return f.first == at; });
        if (!known) g_see_through_found.emplace_back(at, i);
        see_through_colour(base, {at, i}, classic);
        ++changed;
        break;
      }
    }
  });
  return changed;
}
}  // namespace

// Each frame (input poll): look for the blocks soon after a stage loads (and once
// more after a graphics mode switch), and recolour them when the mode changes.
// A look is a pass over the physical view, 16 MB per frame (32 frames).
void ge_see_through_doors_tick(uint8_t* base) {
  static uint32_t frames = 0, last_setup = 0;
  static int toggle_wait = -1;
  static uint8_t last_classic = 0xFF;
  static uint8_t* cursor = nullptr;  // the pass in progress (nullptr: none)
  static bool again = false;         // another pass asked for during this one
  static int pass_changed = 0;
  constexpr size_t kSlice = 16u << 20;
  if (LD32(base, GE_CURRENT_STAGE) == GE_TITLE_STAGE) {
    last_setup = 0;
    g_see_through_found.clear();
    cursor = nullptr;
    again = false;
    return;
  }
  const uint32_t setup = LD32(base, 0x82F30398u);
  if (setup != last_setup) {
    last_setup = setup;
    frames = 0;
    g_see_through_found.clear();
    cursor = nullptr;
    again = false;
  }
  const uint8_t classic = base[0x82F0DF11u];  // old graphics flag (1 = classic)
  if (classic != last_classic) {
    if (last_classic != 0xFF) {
      for (const auto& f : g_see_through_found) see_through_colour(base, f, classic != 0);
      toggle_wait = 10;
    }
    last_classic = classic;
  }
  ++frames;
  bool scan = frames == 2 || frames == 30 || frames == 120;
  if (toggle_wait >= 0 && toggle_wait-- == 0) scan = true;
  uint8_t* lo = base + 0xA0000000ull;
  uint8_t* hi = base + 0xC0000000ull;
  if (scan) {
    if (cursor) again = true;
    else cursor = lo, pass_changed = 0;
  }
  if (!cursor) return;
  uint8_t* next = cursor + std::min<size_t>(kSlice, size_t(hi - cursor));
  pass_changed += see_through_patch_range(base, classic != 0, cursor, next);
  cursor = next;
  if (cursor < hi) return;
  if (pass_changed) REXKRNL_INFO("GEDOORS {} see-through door blocks made solid", pass_changed);
  cursor = again ? lo : nullptr;
  again = false;
  pass_changed = 0;
}

// End credits jungle backdrop (stage 0x36): the wall around the clearing is six
// rings textured with dark jungle foliage. The background's command list draws
// them with material 0x4702 (blended, no depth write), whose pixel shader takes
// its alpha from the texture's blue channel. These foliage textures have almost
// no blue, so the rings came out ~3% opaque and the olive clear colour showed
// through as a flat wall (both renderers, both graphics modes; the N64 shows the
// foliage). Draw those rings with the ground's opaque material 0x4703, which
// also writes depth. Only the credits background's own list is changed: its 0x4702 op is
// found as the one 0x1BC bytes after the list's first op (state 0x148 = 0),
// as in both endofgamejungle files. The list is read each frame, so the edit
// applies at once. Searched in 16 MB slices after the stage loads.
namespace {
int credits_backdrop_patch_range(uint8_t* base, uint8_t* from, uint8_t* to) {
  static const uint8_t kXlu[16] = {0x00, 0x08, 0x1A, 0x00, 0x00, 0x00, 0x47, 0x02,
                                   0x00, 0x0C, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x50};
  static const uint8_t kFirst[8] = {0x00, 0x0C, 0x0C, 0x00, 0x00, 0x00, 0x01, 0x48};
  uint8_t* const lo = base + 0x40000000ull;
  int changed = 0;
  ge_for_each_readable(from, to, [&](uint8_t* p, uint8_t* const end) {
    uint8_t* q = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(p) + 3) & ~uintptr_t(3));
    for (; q + 48 <= end; q += 4) {
      if (q[2] != 0x1A || q[1] != 0x08 || std::memcmp(q, kXlu, 16) != 0) continue;
      if (q - 0x1BC < lo || std::memcmp(q - 0x1BC, kFirst, 8) != 0) continue;
      const uint32_t at = static_cast<uint32_t>(q - base);
      ST32(base, at + 4u, 0x4703u);  // opaque background material
      ++changed;
    }
  }, /*writable_only=*/true);
  return changed;
}
}  // namespace

void ge_credits_backdrop_tick(uint8_t* base) {
  static uint32_t frames = 0;
  static uint8_t* cursor = nullptr;
  static int found = 0;
  constexpr size_t kSlice = 16u << 20;
  if (LD32(base, GE_CURRENT_STAGE) != 0x36u) {
    frames = 0;
    cursor = nullptr;
    return;
  }
  uint8_t* const lo = base + 0x40000000ull;
  uint8_t* const hi = base + 0x50000000ull;
  ++frames;  // passes at 2, 60 and 180 frames in case the background loads late
  if (!cursor && (frames == 2 || frames == 60 || frames == 180)) cursor = lo, found = 0;
  if (!cursor) return;
  uint8_t* next = cursor + std::min<size_t>(kSlice, size_t(hi - cursor));
  found += credits_backdrop_patch_range(base, cursor, next);
  cursor = next;
  if (cursor < hi) return;
  cursor = nullptr;
  if (found) REXKRNL_INFO("GECE credits jungle: {} backdrop lists drawn opaque", found);
}

// Silo: the two missiles (model 93 on bound pads 10032/10033) reach up through
// the walkway rooms around their shafts, but the level has no portals between
// those rooms and the shafts, so each missile is only listed in its shaft's
// rooms and is culled while seen from the walkways (issue #18; the BeanTools
// Silo data adds those portals instead). List the walkway rooms on the missiles
// too: prop +0x30 holds up to 7 room ids ended by 0xFF.
// Egyptian: the golden gun's glass case is four sliding glass doors (model
// 0x146, doorwin) that drop into the stone pedestal. The 360 draws props with
// blending, so the pedestal doesn't hide the glass inside it: lowered, the
// panels stood just above the top and showed through the pedestal's sides.
// While all four are down (at least 90% of their travel), their draws are
// skipped (ge_model_draw_fixes), as the N64's pedestal hid them.
bool g_egypt_glass_down = false;
void ge_egypt_glass_tick(uint8_t* base) {
  static int countdown = 0;
  if (LD32(base, GE_CURRENT_STAGE) != 0x20u) {
    g_egypt_glass_down = false;
    return;
  }
  if (--countdown > 0) return;
  countdown = 4;
  const uint32_t player = LD32(base, GE_PLAYER_PTR);
  const uint32_t start = player ? LD32(base, player + 0x1ACu) : 0u;
  if (!start) return;
  uint32_t prop = start;
  for (int n = 0; n < 4096 && LD32(base, prop + 0x28u); ++n) prop = LD32(base, prop + 0x28u);
  int glass = 0, down = 0;
  for (int n = 0; prop && n < 4096; ++n, prop = LD32(base, prop + 0x2Cu)) {
    if (base[prop] != 2u) continue;  // doors only
    const uint32_t obj = LD32(base, prop + 8u);
    if (!obj || LD16(base, obj + 4u) != 0x146u) continue;
    ++glass;
    float max_frac, frac;
    const uint32_t mf = LD32(base, obj + 0x84u), f = LD32(base, obj + 0xB4u);
    std::memcpy(&max_frac, &mf, 4);
    std::memcpy(&frac, &f, 4);
    if (max_frac > 0.f && frac >= 0.9f * max_frac) ++down;
  }
  g_egypt_glass_down = glass > 0 && down == glass;
}

void ge_silo_missile_rooms_tick(uint8_t* base) {
  if (LD32(base, GE_CURRENT_STAGE) != 0x14u) return;
  const uint32_t player = LD32(base, GE_PLAYER_PTR);
  const uint32_t start = player ? LD32(base, player + 0x1ACu) : 0u;
  if (!start) return;
  // Active props are a list (prev +0x28, next +0x2C) that holds Bond.
  uint32_t prop = start;
  for (int n = 0; n < 4096 && LD32(base, prop + 0x28u); ++n) prop = LD32(base, prop + 0x28u);
  for (int n = 0; prop && n < 4096; ++n, prop = LD32(base, prop + 0x2Cu)) {
    if (base[prop] != 1u) continue;  // objects only
    const uint32_t obj = LD32(base, prop + 8u);
    if (!obj || LD16(base, obj + 4u) != 93u) continue;
    const uint16_t pad = LD16(base, obj + 6u);
    std::string_view add;  // walkway room ids
    if (pad == 10032u) add = std::string_view("\x1A\x1B\x1E", 3);  // shaft room 25 (by the start): 26, 27, 30
    else if (pad == 10033u) add = std::string_view("\x11\x12", 2);  // shaft room 15: 17, 18
    else continue;
    uint8_t* rooms = base + prop + 0x30u;
    int count = 0;
    while (count < 7 && rooms[count] != 0xFFu) ++count;
    for (const char c : add) {
      const uint8_t room = static_cast<uint8_t>(c);
      if (count >= 7 || std::memchr(rooms, room, count)) continue;
      rooms[count++] = room;
      rooms[count] = 0xFFu;
    }
  }
}
// Dam (stage 0x21), issue #33: the first of the two sliding doors on the truck
// road (model 178, at 17075, 8723) opens into a wall pocket whose face is only
// about 0.1 unit in front of the door's own face, in both graphics modes (Rare's
// placement). Some GPUs then show the door through the wall while it moves
// (z-fighting). Its twin further down (17060, 7822) has about 2.5 units and the
// pocket's other side tens of units, so move this door 2 units back along its
// own axis, away from the tight face. The door's position is the object's
// (+0x58/+0x5C/+0x60) and the prop's (+0xC/+0x10/+0x14); its slide is drawn
// from the open fraction on top of that. A restart puts it back, so check again
// each second; once moved it no longer matches.
void ge_dam_door_tick(uint8_t* base) {
  static uint32_t frames = 0;
  if (LD32(base, GE_CURRENT_STAGE) != 0x21u || (frames++ % 60u) != 0u) return;
  const uint32_t player = LD32(base, GE_PLAYER_PTR);
  const uint32_t start = player ? LD32(base, player + 0x1ACu) : 0u;
  if (!start) return;
  uint32_t prop = start;
  for (int n = 0; n < 4096 && LD32(base, prop + 0x28u); ++n) prop = LD32(base, prop + 0x28u);
  for (int n = 0; prop && n < 4096; ++n, prop = LD32(base, prop + 0x2Cu)) {
    if (base[prop] != 2u) continue;  // doors only
    const uint32_t obj = LD32(base, prop + 8u);
    if (!obj || LD16(base, obj + 4u) != 178u) continue;
    const float x = LDF32(base, obj + 0x58u), z = LDF32(base, obj + 0x60u);
    if (std::fabs(x - 17075.414f) > 0.05f || std::fabs(z - 8722.821f) > 0.05f) continue;
    // Local z axis (third matrix row at +0x18): the tight face is on its negative side.
    const float ax = LDF32(base, obj + 0x38u), az = LDF32(base, obj + 0x40u);
    const float len = std::sqrt(ax * ax + az * az);
    if (len < 0.1f) continue;
    const float dx = -2.f * ax / len, dz = -2.f * az / len;
    STF32(base, obj + 0x58u, x + dx);
    STF32(base, obj + 0x60u, z + dz);
    STF32(base, prop + 0xCu, LDF32(base, prop + 0xCu) + dx);
    STF32(base, prop + 0x14u, LDF32(base, prop + 0x14u) + dz);
    REXKRNL_INFO("GE Dam road door moved {:.1f},{:.1f} into its wall pocket (z-fighting, #33)", dx, dz);
  }
}
// Frigate multiplayer: five doors, at (+-206, -569), (-206, -2075) and the
// balconies (+-597, -158), were locked (key 0x80), most of them missing the
// open-away-from-player flag every other door has, and used door model 0x99,
// which shows its texture from one side only. They read as invisible walls.
// Make them ordinary doors like their neighbours: model 0x98, flag 0x08000000,
// no key. These are the multiplayer setup's own records (stride 0xFC), so solo
// Frigate is untouched; the level copies them at load.
void ge_frigate_mp_doors(uint8_t* base) {
  for (uint32_t door : {0x82DDD21Cu, 0x82DDD60Cu, 0x82DDD708u, 0x82DDE5CCu, 0x82DDE6C8u}) {
    if (LD16(base, door + 4u) != 0x0099u) continue;  // not the expected record
    ST16(base, door + 4u, 0x0098u);
    ST32(base, door + 8u, LD32(base, door + 8u) | 0x08000000u);
    ST32(base, door + 0x9Cu, 0u);
  }
}
// End credits jungle (stage 0x36, background endofgamejungle): the setup places
// 22 plants and palm trees (models 109 palm, 111 plant2b, 316 plant2, 317 plant3)
// around Bond and Natalya, all with flags2 0x00010000 ("always visible, in
// front"). N64 draws such objects in the alpha pass with the z-buffer off. XBLA
// moved that test to a new third argument of the object draw (sub_820D9F30):
// the room passes (sub_820CCD30) always pass 0, and the only caller that passes 1
// (sub_82188B48) handles fading objects (alpha < 255) only. So solid objects with
// the flag are never drawn and the credits show bare ground and the backdrop.
// Clear the flag in the credits setup's own records (0x80 bytes each, copied
// when the stage loads): the plants then draw as ordinary objects, depth-tested.
void ge_credits_jungle_plants(uint8_t* base) {
  constexpr uint32_t kFirst = 0x82D45BB8u;  // first of the credits setup's 22 objects
  int fixed = 0;
  for (uint32_t i = 0; i < 22u; ++i) {
    const uint32_t rec = kFirst + i * 0x80u;
    const uint16_t model = LD16(base, rec + 4u);
    if ((LD32(base, rec) & 0xFFu) != 3u) break;  // standard object records only
    if (model != 109u && model != 111u && model != 316u && model != 317u) break;
    const uint32_t flags2 = LD32(base, rec + 12u);
    if (!(flags2 & 0x00010000u)) continue;
    ST32(base, rec + 12u, flags2 & ~0x00010000u);
    ++fixed;
  }
  if (fixed) REXKRNL_INFO("GECE credits jungle: {} plants and palms made drawable", fixed);
}
}  // namespace

// vblank_timing_log: how often the input poll runs and how long this hook takes
// (it runs on the game thread, so its cost comes out of the frame).
namespace {
struct PollTimer {
  LARGE_INTEGER t0;
  PollTimer() { QueryPerformanceCounter(&t0); }
  ~PollTimer() {
    static uint32_t poll = 0;
    static bool on = false;
    if ((poll++ & 0x3F) == 0) on = rex::cvar::GetFlagByName("vblank_timing_log") == "true";
    if (!on) return;
    static LARGE_INTEGER freq{}, start{};
    static uint64_t count = 0;
    static double sum_us = 0.0, max_us = 0.0;
    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    if (!start.QuadPart) start = t1;
    const double us = double(t1.QuadPart - t0.QuadPart) * 1e6 / double(freq.QuadPart);
    ++count;
    sum_us += us;
    max_us = std::max(max_us, us);
    if (t1.QuadPart - start.QuadPart >= 10 * freq.QuadPart) {
      const double secs = double(t1.QuadPart - start.QuadPart) / double(freq.QuadPart);
      REXKRNL_INFO("ge input poll: {:.1f}/s, hook {:.1f} us avg, {:.1f} us max, {:.2f} ms/s total, focus {}",
                   double(count) / secs, sum_us / double(count), max_us, sum_us / 1000.0 / secs,
                   ge_game_has_focus());
      start = t1;
      count = 0;
      sum_us = max_us = 0.0;
    }
  }
};
}  // namespace

// Skip Intro (ge_skip_intro): the game starts on the main menu, without the legal
// screen (menu 1), the logos (3, 4), the title (5) and the cast (25). Once a run:
// the main menu goes back to menu 1 after 30 seconds without input, and that
// show plays as ever (any button ends it).
// Those screens each go to the main menu when a button is pressed (sub_820F68D0,
// 69E8, 6AB8, 6B98 and 6C60), but not in the first show after the start
// (0x8272B3A8 is 1 until the title has been): this does what they do then. The
// main menu starts its own music. Menu 1 stays (behind the boot cover) until the
// player's save has been read, or for as long as the game shows it.
REXCVAR_DEFINE_BOOL(ge_skip_intro, false, "Gameplay",
                    "Start on the main menu, without the logos and the gun barrel");
static void ge_skip_intro_tick(PPCContext& ctx, uint8_t* base) {
  static bool done = false;
  if (done) return;
  constexpr uint32_t kMenuCurrent = 0x8272B35Cu, kMenuRequested = 0x8272B360u;
  const int32_t menu = static_cast<int32_t>(LD32(base, kMenuCurrent));
  if (menu > 5 && menu != 24) {  // (24: between two screens)
    done = true;
    return;
  }
  if (!REXCVAR_GET(ge_skip_intro) || menu < 1 || menu > 5) return;
  if (LD32(base, kMenuRequested) != 0xFFFFFFFFu) return;
  const uint32_t profile = LD32(base, 0x83088228u);  // the first signed-in profile
  if (menu == 1 && (!profile || base[profile + 1358u] == 0)) return;  // its save is not read yet
  done = true;
  ST32(base, 0x8272B3A8u, 0);  // the first show is over: a button ends the next ones
  ST32(base, 0x82F61014u, 1);
  ST32(base, 0x82F61018u, 0);
  ST32(base, kMenuRequested, 7);
  const PPCContext saved = ctx;
  {
    ge::coop::GuestFrame call(ctx);
    ctx.r3.u64 = 0;
    sub_820EE118(ctx, base);  // the crosshair on the main menu's first row
  }
  ctx = saved;
  REXKRNL_INFO("GEBOOT intro skipped from menu {}", menu);
}

void ge_inject_keyboard(PPCRegister& /*r11*/) {
  PollTimer poll_timer;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);

  // Apply BeanTools community DATA bug-fixes once, before any level loads its
  // setup/fog/BG data. The data segment is live in guest RAM by the first input
  // poll (menu), which precedes any level load.
  // Research aid (off by default): write the loaded guest image to disk once,
  // so constants and tables can be searched outside the game.
  static bool image_dumped = false;
  if (!image_dumped && REXCVAR_GET(ge_debug_dump_image)) {
    image_dumped = true;
    if (FILE* f = std::fopen("ge_guest_image.bin", "wb")) {
      std::fwrite(base + 0x82000000u, 1, 0x01200000u, f);
      std::fclose(f);
      REXKRNL_INFO("GEDEBUG guest image 0x82000000..0x83200000 written to ge_guest_image.bin");
    }
  }

  static bool ce_patched = false;
  if (!ce_patched) {
    ce_patched = true;
    ge_apply_ce_data_patches(base);
    ge_fix_level_doorways(base);
    ge_multiplayer_level_titles(base);
    ge::ApplyPortraitTable(base);  // ge_portraits.cpp: picture numbers in that list
    ge_frigate_mp_doors(base);
    ge_credits_jungle_plants(base);
    REXKRNL_INFO("GECE community data bug-fixes applied");
  }
  ge_stan_edge_tick(base);
  ge_silo_missile_rooms_tick(base);
  ge_help_natalya_tick(base);
  ge_coop_watch_tick(base);
  ge::report::Tick(base, ge_keys_have_focus() && (GeKeyState(VK_F8) & 0x8000) != 0);
  ge_dam_door_tick(base);
  ge_corpse_slots_tick(base);
  ge_see_through_doors_tick(base);
  ge_egypt_glass_tick(base);
  ge_credits_backdrop_tick(base);

  ge_skip_intro_tick(*ctx, base);
  ge::speedrun::Tick(*ctx, base);
  // Skip the boot screen that jokes about the Nintendo logo (menu 2, drawn by
  // sub_820ED378). The current menu is at 0x8272B35C and a requested change at
  // 0x8272B360 (-1 = none). The screen's own timeout in sub_820F69E8 sets
  // 0x82F61014 = 1, 0x82F61018 = 0 and requests menu 3 (the Rare logo); do the
  // same at once.
  {
    constexpr uint32_t kMenuCurrent = 0x8272B35Cu;
    constexpr uint32_t kMenuRequested = 0x8272B360u;
    if (LD32(base, kMenuCurrent) == 2 && LD32(base, kMenuRequested) == 0xFFFFFFFFu) {
      ST32(base, 0x82F61014u, 1);
      ST32(base, 0x82F61018u, 0);
      ST32(base, kMenuRequested, 3);
      REXKRNL_INFO("GEBOOT skipped the Nintendo-logo joke screen");
    }
  }

  // Restore missing XBLA music transitions regardless of whether keyboard or
  // mouse-look support is enabled.
  ge_missing_music_tick(*ctx, base);
  ge_rename_tick(*ctx, base);  // a player name changed in a menu
  // Multiplayer lobby (menu 31) or player card (37): remembered so the
  // "STARTING MATCH" notice can show while the match loads (no polls then).
  {
    const uint32_t menu = LD32(base, 0x8272B35Cu);
    g_lobby_poll_ms.store(menu == 31u || menu == 37u ? GetTickCount64() : 0, std::memory_order_relaxed);
    ge::LobbyPollTick(base, menu);
  }

  // Rebind capture: the menu is listening for a key to bind. Swallow ALL slot-0
  // controller input (buttons, triggers, both sticks) so the key/button being
  // bound doesn't also drive the game, and skip keyboard injection + mouse-look.
  {  // the controller as it is, before anything is swallowed or added below
    const uint16_t pad = static_cast<uint16_t>(LD16(base, GE_PAD0) | g_test_capture_pad);
    g_capture_pad.store(pad, std::memory_order_relaxed);
    if (g_wait_for_pad_release && !g_rebind_capturing.load(std::memory_order_relaxed)) {
      // The button that ended a capture does nothing else until it is let go.
      if (pad == 0) g_wait_for_pad_release = false;
      else ST16(base, GE_PAD0, 0);
    }
  }
  ge::WatchKbdCaptureTick();  // pause menu Keyboard Controls: waiting for a key
  ge_start_mouse_once();
  ge_mouse_buttons_tick();  // this frame's mouse button state for the binds (#31)
  if (g_rebind_capturing.load(std::memory_order_relaxed)) {
    ge_script_read_new_lines();   // test pipe: a WHEELUP word can be the key
    if (g_script_phase > 0) g_script_phase = -8;  // test pipe: the press that began the capture is over
    ST16(base, GE_PAD0 + 0, 0);   // buttons
    base[GE_PAD0 + 2] = 0;        // LT
    base[GE_PAD0 + 3] = 0;        // RT
    ST16(base, GE_PAD0 + 4, 0);   // LX
    ST16(base, GE_PAD0 + 6, 0);   // LY
    ST16(base, GE_PAD0 + 8, 0);   // RX
    ST16(base, GE_PAD0 + 10, 0);  // RY
    return;
  }

  // Mouse look runs every frame here, independent of the keyboard toggle. The
  // raw-mouse thread only accumulates deltas while the game is focused and the
  // cursor is captured, so this is a no-op in menus / when unfocused.
  ge_start_mouse_once();
  ge_start_dam_spike_fix_once(base);
  if (REXCVAR_GET(ge_mouselook_enable)) {
    ge_mouse_camera(base);
  } else {
    // #21: Mouse Look switched off mid-run. Forget where the mouse left the
    // menu crosshair; otherwise ge_menu_cursor_restore_jump (run from the
    // game's own crosshair clamp) kept pulling it back there, so the
    // controller could not move it more than a few units and the menus were
    // stuck until a restart.
    g_menu_ptr.last = {-1, -1};
  }

  ge_script_apply(base);
  ge_watch_fit_tick(base);
  ge_watch_mouse(base);
  ge_unlock_all_tick(base);
  // The desk goes behind the folder menus only (menu 7 and up); the logos,
  // title and attract screens keep their own picture: menus 1-6 before the
  // main menu, and the agent showcase (menus 24 and 25) that plays after
  // the title screen is left alone.
  {
    const uint32_t menu = LD32(base, 0x8272B35Cu);
    ge_controller_tick();
    ge_backdrop_tick(LD32(base, GE_CURRENT_STAGE) == GE_TITLE_STAGE && menu >= 7u &&
                     menu != 12u && menu != 24u && menu != 25u);
  }
  ge_screen_ratio_tick(base);
  ge_autoaim_tick(base);
  ge_charsel_tick(base);

  if (g_test_aim > 0) {
    --g_test_aim;
    base[GE_PAD0 + 2] = 0xFF;
  }
  if (g_test_fire > 0) {
    --g_test_fire;
    if (g_test_fire % 12 >= 8) base[GE_PAD0 + 3] = 0xFF;
  }
  if (g_test_mouse_frames > 0) {  // test pipe MCLICK / MBURST: the left-button bind drives RT
    --g_test_mouse_frames;
    static uint32_t frame = 0;
    static bool was = false;
    ++frame;
    const bool rt = g_mouse_btn_frame[0];
    if (rt) base[GE_PAD0 + 3] = 0xFF;
    if (rt != was) REXKRNL_INFO("GECLICK frame {} rt {}", frame, rt ? 1 : 0);
    was = rt;
  }
  ge_sniper_aim_tick(base);
  // Keyboard Controls off is about playing: the menus always take the keyboard
  // (without a controller there was no way back in to turn it on again), and in
  // a mission the Start key still opens the pause menu.
  {
    const auto stick = [&](uint32_t at) { return std::abs(static_cast<int16_t>(LD16(base, GE_PAD0 + at))) > 12000; };
    g_pad_stick_used = stick(4) || stick(6) || stick(8) || stick(10);
  }
  const bool input_active = ge_input_active();
  const bool in_menu = LD32(base, GE_CURRENT_STAGE) == GE_TITLE_STAGE || LD32(base, GE_PAUSE_FLAG) != 0u ||
                       g_watch_open.load(std::memory_order_relaxed) || ge_mp_paused_player(base) != 0u;
  const bool keyboard_active = (REXCVAR_GET(ge_keyboard_enable) || in_menu) && input_active;
  if (keyboard_active) {
    ge_wheel_tick();
    ge_keyboard_buttons(base);
  } else if (input_active) {
    g_menu_back_keys = false;
    if (ge_key_down("ge_key_start")) ST16(base, GE_PAD0, static_cast<uint16_t>(LD16(base, GE_PAD0) | BTN_START));
  }
  ge_weapon_back_tick(keyboard_active);
  if (g_sniper_zoom != 0) {  // sniper zoom from the wheel: the move stick, as W / S
    ST16(base, GE_PAD0 + 6, static_cast<uint16_t>(g_sniper_zoom > 0 ? 32767 : -32767));
    g_sniper_zoom += g_sniper_zoom > 0 ? -1 : 1;
  }
  ge_watch_kbd_input(base);
  // Character select: left click is not Fire there (see ge_charsel_tick).
  if (g_charsel_active && (GeKeyState(VK_LBUTTON) & 0x8000)) base[GE_PAD0 + 3] = 0;
}

// ===========================================================================
// BeanTools Community Edition CODE fixes (instruction patches replicated as
// midasm hooks; the recomp runs generated C++ so the xex bytes can't be patched
// directly). Addresses/values 1:1 with finalizer.c. Data-only CE fixes live in
// ge_ce_patches.cpp.
// ===========================================================================

// fix_water_rendering_for_new_graphics @0x8209ECF4: CE NOOPs
// `lbz r11,-8431(r23)`, which otherwise reloads the HD-graphics flag before
// the following zero-test and suppresses sub_8214AFC8 (the Frigate water
// draw). The midasm hook skips that instruction, preserving r11 exactly as a
// PPC NOP would.
void ge_ce_water_render() {}

// fix_door_volume_clamp @0x820DD814: `li r3,0` -> `li r3,1` (min volume for
// distant doors; 0 overflows). After-hook forces r3 = 1.
void ge_ce_door_vol(PPCRegister& r3) { r3.u32 = 1; }

// Intro cast roll (sub_820EF8C8): r25 = the random pose's gun kind (0 none,
// 1 pistol, 2 rifle), loaded at 0x820EF9E0. Force none: the cast holds no
// weapons (an automatic shotgun could turn up in a character's hands).
void ge_intro_no_weapon(PPCRegister& r25) { r25.u64 = 0; }

// Bullets hitting objects (#35). objHit (sub_820E7F68) calls the shot-object
// sound sub_820A3C20(item, prop, hittype): a ricochet, then the surface sound
// g_HitTypeSounds[hittype] (table 0x82DEEC30, same as the N64's: 0 default =
// none, 1 stone, 2 wood, 3 metal, 4 glass, 7 dirt, 9 tile, 10 metal object).
// On the N64 the type came from the texture of the hit triangle; Bean's props
// arrive with 0 or -1, so only the ricochet plays (the alarm "pop" is
// HIT_METALOBJ). Bean has no per-triangle texture here, so each prop model
// gets one type from the N64 ROM (US 1.0): the non-default type with the most
// triangles, if non-default textures cover at least a third of the model's
// triangles (else silent, as on the N64 for mostly untyped models such as
// vehicles and guns). Made by issue35/rom/weights.py (dev folder) from the 007
// decomp's images.def + model parser. Index = model (PROP_ enum, obj +4).
namespace {
constexpr uint8_t kN64PropHitType[340] = {
    10, 10, 0, 2, 2, 2, 2, 2, 3, 0, 2, 10, 10, 10, 10, 10, 10, 10, 2, 2,  // 0
    2, 2, 2, 2, 3, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,  // 20
    0, 10, 10, 0, 3, 10, 10, 2, 10, 10, 10, 3, 3, 3, 3, 3, 3, 3, 3, 3,  // 40
    3, 3, 3, 0, 10, 10, 10, 10, 10, 3, 0, 0, 2, 10, 0, 10, 3, 0, 0, 2,  // 60
    2, 2, 2, 2, 2, 2, 0, 3, 3, 3, 3, 10, 3, 3, 10, 3, 10, 10, 7, 3,  // 80
    3, 10, 3, 3, 4, 4, 4, 4, 0, 2, 0, 0, 2, 3, 3, 0, 0, 3, 4, 3,  // 100
    1, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 2, 2, 0, 0, 3, 3, 0, 3, 1,  // 120
    3, 3, 3, 3, 10, 3, 0, 0, 0, 0, 0, 0, 10, 10, 3, 3, 3, 1, 3, 3,  // 140
    3, 2, 2, 2, 10, 3, 2, 3, 3, 3, 1, 1, 1, 1, 1, 1, 10, 0, 0, 3,  // 160
    0, 10, 2, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0,  // 180
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 200
    0, 0, 0, 0, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 3, 3, 0, 3,  // 220
    3, 3, 3, 0, 0, 0, 3, 0, 3, 0, 3, 3, 3, 0, 10, 3, 0, 3, 0, 0,  // 240
    0, 3, 0, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3,  // 260
    0, 0, 0, 0, 0, 0, 10, 0, 0, 0, 0, 0, 0, 10, 10, 3, 10, 1, 1, 0,  // 280
    3, 0, 0, 0, 0, 0, 1, 1, 10, 3, 10, 4, 4, 0, 0, 0, 0, 0, 2, 0,  // 300
    10, 10, 10, 10, 10, 0, 4, 1, 3, 9, 10, 1, 10, 3, 0, 0, 0, 10, 3, 1,  // 320
};
}  // namespace

// Hook after `extsh r5,r11` (r5 = hit type, r4 = prop): only hits Bean leaves
// silent (r5 <= 0) change; other callers of the sound (thrown knives, chrs)
// stay as they are, as on the N64.
void ge_prop_hit_sound(PPCRegister& r5, PPCRegister& r4) {
  if (r5.s32 > 0 || r4.u32 == 0) return;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  if (base[r4.u32] != 1) return;  // prop type 1 = object
  const uint32_t obj = LD32(base, r4.u32 + 8);
  if (obj == 0) return;
  if (base[obj + 3] == 5) { r5.s64 = 10; return; }  // alarm buttons: metal object
  const int model = (int16_t)((base[obj + 4] << 8) | base[obj + 5]);
  if (model < 0 || model >= (int)sizeof(kN64PropHitType)) return;
  if (const uint8_t t = kN64PropHitType[model]) r5.s64 = t;
}

// remove_beta_string_at_logo @0x820ED678: `ori r3,r3,0x9D97` -> `...0x9CE3`
// (point the GoldenEye-logo string id at the empty string). Replace low half.
void ge_ce_beta_str(PPCRegister& r3) {
  r3.u32 = (r3.u32 & 0xFFFF0000u) | 0x9CE3u;
}

// extend_audio_distance, store site 0x8214438C: original `stfs f0,0x5C(r31)`
// stored a small default scaler; CE makes X3DEmitter->CurveDistanceScaler =
// 6500.0f. Re-store 6500.0f (0x45CB2000) to r31+0x5C after the original store.
void ge_ce_audio_dist(PPCRegister& r31) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  ST32(base, r31.u32 + 0x5Cu, 0x45CB2000u);  // 6500.0f
}

// hardcode_near_clip_to_2, per-fog store site 0x82117B44: original
// `stfs f0,0x14(r11)` writes the fog entry's near-clip into the global. CE NOOPs
// it and pins the global to 2.0f. Can't NOOP a store in the recomp, so re-write
// the just-stored slot (r11+0x14 == the near-clip global) back to 2.0f each load.
void ge_ce_near_clip(PPCRegister& r11) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  ST32(base, r11.u32 + 0x14u, 0x40000000u);  // 2.0f
}

// Projection builder sub_8210DFA8 reloads the near clip into f3 immediately
// before sub_8238B530 constructs the matrix.  Pin the live argument as well as
// the fog global: captures showed the matrix still using 5.0, clipping the
// Frigate ocean wherever the low camera's view ray hits it within five units.
void ge_ce_near_clip_projection(PPCRegister& f3) { f3.f64 = 2.0; }

// Builds a projection matrix (r3 matrix, f1 field of view, f2 aspect, f3 near,
// f4 far). The native renderer needs the near and far distances to keep exact
// depth (g_reversed_z in ge_native_gpu.cpp).
namespace ge { double g_projection_near = 0.0, g_projection_far = 0.0; }
extern "C" REX_FUNC(__imp__sub_8238B530);
extern "C" REX_FUNC(sub_8238B530) {
  ge::g_projection_near = ctx.f3.f64;
  ge::g_projection_far = ctx.f4.f64;
  __imp__sub_8238B530(ctx, base);
}

// remove_original_graphics_mode_blur @0x82188E70: CE NOOPs `bne cr6,+0x19C` so
// the blur path is never taken. Branch-replace -> always fall through.
//   jump_on_true  = 0x8218900C (original target, never taken)
//   jump_on_false = 0x82188E74 (fall through)
bool ge_ce_blur(PPCRegister& /*r3*/) { return false; }

// remove_original_graphics_mode_from_intro @0x8209972C: CE turns
// `bne cr6,0x82099750` into an unconditional `b 0x82099750` so the intro reads
// the current graphics-mode flag. Branch-replace -> always take.
//   jump_on_true  = 0x82099750 (always)
//   jump_on_false = 0x82099730 (unused)
bool ge_ce_intro_gfx(PPCRegister& /*r3*/) { return true; }

// ===========================================================================
// BeanTools Community Edition MP / network hack-functions, re-implemented as
// midasm hooks (the recomp can't add the new 0x830E guest code, so each hack's
// logic is replicated in C++ -- the same pattern as ge_hook_830E0xxx). Game
// functions are called directly via their generated sub_ symbols. 1:1 with
// finalizer.c.
// ===========================================================================

// LAN / online lobby: View Layout starts on "single" (index 3), since each
// console shows only its own player. sub_82103300 picks the default layout
// (0x8272B424) from the player count; its three stores are hooked. Local
// split-screen games keep the game's own choice.
void ge_lan_default_layout(PPCRegister& r11) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  if (base[GE_NET_FLAG] != 0) r11.u64 = 3;
}

// The frame's draw loops (sub_8209EC28: scene pass, then HUD pass) run for
// every player in the match, also another PC's player, who has no view here
// (sub_820CAB70 sets player+8528 = -1 when the layout has fewer views than
// players and the player is not local). The game places that view off screen
// (sub_820B2EE8: y = 1000), where the 360 clips it; the native renderer draws
// with a full-screen viewport, so the other player's picture covered this
// PC's own every frame (issue #22: flicker, "the same spawn"). Each turn of
// both loops is marked (0x8209EC94 / 0x8209EE7C, after sub_820C9B40 picks the
// player) and unmarked at its end (0x8209EDFC / 0x8209EEDC); native_draw drops
// draws while marked. The frame's later overlay loop in sub_82188D50 (screen
// tint and death fade per player) is marked the same way (0x82189328 /
// 0x8218937C). Clears and game logic are untouched.
namespace ge { bool g_hidden_view = false; }
// A hidden view's turn still runs the game's draw code, which leaves its
// shader constants in the guest device. Level geometry sets none of its own
// shine constants (ps c13/c14 keep the last model's material), so this PC's
// next picture lit its walls with whatever the other player's view drew last,
// which changes as that player moves. The device's shader constants and bools
// (+1920 to +10132) are put back as they were when a hidden turn ends.
REXCVAR_DEFINE_BOOL(ge_lan_keep_hidden_consts, true, "Debug",
                    "Network matches: a hidden view's shader constants are put back when its turn ends");
namespace {
constexpr uint32_t kGuestDevicePtr = 0x8309342Cu;
constexpr uint32_t kDevConstBegin = 1920, kDevConstEnd = 10132;
uint8_t g_hidden_consts[kDevConstEnd - kDevConstBegin];
uint32_t g_hidden_consts_dev = 0;
}  // namespace
// Online co-op spectating in first person shows a teammate's view instead of
// this PC's own (ge_coop_spectate.cpp).
namespace ge::coop {
extern bool g_net;  // ge_coop.cpp
bool SpectateHideView(uint8_t* base, uint32_t player, bool hidden);
void SpectateTurnEnd(uint8_t* base);
int SpectateShownPlayer(uint8_t* base);
}  // namespace ge::coop
namespace {
void hidden_consts_keep(uint8_t* base) {
  const uint32_t dev = LD32(base, kGuestDevicePtr);
  if (dev == 0) return;
  std::memcpy(g_hidden_consts, base + dev + kDevConstBegin, sizeof(g_hidden_consts));
  g_hidden_consts_dev = dev;
}
void hidden_consts_restore(uint8_t* base) {
  if (g_hidden_consts_dev != 0 && LD32(base, kGuestDevicePtr) == g_hidden_consts_dev)
    std::memcpy(base + g_hidden_consts_dev + kDevConstBegin, g_hidden_consts, sizeof(g_hidden_consts));
  g_hidden_consts_dev = 0;
}
// The end of one player's turn in the loop that draws fading bodies (sub_820C9B40 below).
void ge_fade_turn_end(uint8_t* base) {
  ge::g_hidden_view = false;
  hidden_consts_restore(base);
  ge::coop::SpectateTurnEnd(base);
}
}  // namespace
void ge_view_turn_begin() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  const uint32_t player = LD32(base, 0x82F1FAACu);  // current player
  ge::g_hidden_view = base[GE_NET_FLAG] != 0 && player != 0 &&
                      static_cast<int32_t>(LD32(base, player + 8528u)) == -1;
  if (base[GE_NET_FLAG] != 0 && player != 0)
    ge::g_hidden_view = ge::coop::SpectateHideView(base, player, ge::g_hidden_view);
  g_hidden_consts_dev = 0;
  if (ge::g_hidden_view && REXCVAR_GET(ge_lan_keep_hidden_consts)) hidden_consts_keep(base);
  if (g_test_die && player != 0 && static_cast<int32_t>(LD32(base, player + 8528u)) == 0 &&
      LD32(base, player + 480u) == 0) {  // test only: health 0, then the game's death routine
    g_test_die = false;
    STF32(base, player + 484u, 0.f);
    STF32(base, player + 488u, 0.f);
    const PPCContext saved = *ctx;
    sub_820BEBD0(*ctx, base);
    *ctx = saved;
  }
  if (g_test_hurt > 0 && player != 0 && static_cast<int32_t>(LD32(base, player + 8528u)) == 0 &&
      LD32(base, player + 480u) == 0) {  // test only: a hit from in front, as a guard's
    const PPCContext saved = *ctx;
    ctx->f1.f64 = g_test_hurt / 100.0;
    ctx->f2.f64 = 0.0;
    ctx->r5.s64 = -1;
    ctx->r6.s64 = 0;
    g_test_hurt = 0;
    sub_820BF428(*ctx, base);
    *ctx = saved;
  }
  if (g_test_harm > 0.f && player != 0 && static_cast<int32_t>(LD32(base, player + 8528u)) == 0 &&
      LD32(base, player + 480u) == 0) {  // test only: the game's damage call, as for a fall (nobody's)
    const float amount = g_test_harm;
    g_test_harm = 0.f;
    const PPCContext saved = *ctx;
    ctx->f1.f64 = amount;
    ctx->f2.f64 = 0.0;
    ctx->f3.f64 = 0.0;
    // Nobody's in co-op; a normal match knows only a player's (its own here).
    ctx->r6.s64 = ge::coop::g_net ? -1 : static_cast<int32_t>(LD32(base, 0x82F1FC70u));
    ctx->r7.s64 = 0;
    sub_820BED38(*ctx, base);
    *ctx = saved;
  }
  if (g_test_shoot >= 0 && player != 0 && static_cast<int32_t>(LD32(base, player + 8528u)) == 0) {
    // test only: as a bullet that reaches a player (0x821294DC): the one hit is
    // made the current player for the damage call, the shooter is its r6.
    const uint32_t me = LD32(base, 0x82F1FC70u), who = static_cast<uint32_t>(g_test_shoot);
    g_test_shoot = -1;
    const PPCContext saved = *ctx;
    ctx->r3.u64 = who;
    sub_820C9B40(*ctx, base);
    ctx->f1.f64 = 100.0;
    ctx->f2.f64 = 0.0;
    ctx->f3.f64 = 0.0;
    ctx->r6.u64 = me;
    ctx->r7.s64 = 1;
    sub_820BED38(*ctx, base);
    ctx->r3.u64 = me;
    sub_820C9B40(*ctx, base);
    *ctx = saved;
  }
  if (g_test_kill_other && ge::g_hidden_view && LD32(base, player + 480u) == 0) {
    g_test_kill_other = false;
    STF32(base, player + 484u, 0.f);
    STF32(base, player + 488u, 0.f);
    const PPCContext saved = *ctx;
    sub_820BEBD0(*ctx, base);
    *ctx = saved;
  }
}
void ge_view_turn_end() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  ge::names::Capture(*ctx, base);  // Teammate Names: where the heads are in this view
  ge::g_hidden_view = false;
  if (g_hands_view_fov > 0.0) {  // Weapon FOV: the view's own again (ge_wide_watch_hands)
    const PPCContext saved = *ctx;
    ctx->f1.f64 = g_hands_view_fov;
    g_hands_view_fov = 0.0;
    sub_8210E310(*ctx, base);  // the FOV, for the crosshair and culling maths
    sub_8210DF98(*ctx, base);  // the picture's projection
    *ctx = saved;
  }
  hidden_consts_restore(base);
  if (base[GE_NET_FLAG] != 0) ge::coop::SpectateTurnEnd(base);
}

// Fading bodies and objects (alpha below 255) are drawn before the scene
// (sub_82188B48), once for every player's view, into a picture that is laid over the
// scene later. A teammate's view is off screen there too (see ge_view_turn_begin):
// without the mark the native renderer drew his fading bodies, from his camera, over
// this PC's walls, trees and smoke. Its loop picks the player at 0x82188B78; its last
// call (sub_82099FC0) copies the picture and its depth.
REXCVAR_DEFINE_BOOL(ge_lan_hide_fades, true, "Debug",
                    "Network matches: other players' views draw no fading bodies into this PC's picture");
extern "C" REX_FUNC(__imp__sub_820C9B40);
extern "C" REX_FUNC(sub_820C9B40) {
  const uint32_t from = static_cast<uint32_t>(ctx.lr);
  __imp__sub_820C9B40(ctx, base);
  if (from != 0x82188B7Cu || base[GE_NET_FLAG] == 0 || !REXCVAR_GET(ge_lan_hide_fades)) return;
  ge_fade_turn_end(base);
  const uint32_t player = LD32(base, 0x82F1FAACu);
  ge::g_hidden_view = ge::coop::SpectateHideView(
      base, player, player != 0 && static_cast<int32_t>(LD32(base, player + 8528u)) == -1);
  if (ge::g_hidden_view && REXCVAR_GET(ge_lan_keep_hidden_consts)) hidden_consts_keep(base);
}
extern "C" REX_FUNC(__imp__sub_82099FC0);
extern "C" REX_FUNC(sub_82099FC0) {
  if (base[GE_NET_FLAG] != 0) ge_fade_turn_end(base);
  __imp__sub_82099FC0(ctx, base);
}

// After the scene loop (0x8209EE08: sub_82099CD0 / sub_821974B8) and after the
// overlay loop (0x82189388) the game runs a full-screen effects pass (screen
// tint, death red, fade to black) for whichever player its loop handled last. In a LAN match that
// is often the other PC's player; the 360 clips its tint to that player's
// off-screen view, the native renderer draws it over this PC's whole screen
// (issue #22: the killer saw the victim's death screen until they respawned).
// In a network match the pass is given this PC's own player instead, as
// sub_820C9B40 would select it. Local games are untouched.
void ge_lan_effects_player() {
  ge::names::SceneDone();
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  if (base[GE_NET_FLAG] == 0) return;
  const uint32_t current = LD32(base, 0x82F1FAACu);
  if (const int shown = ge::coop::SpectateShownPlayer(base); shown >= 0) {  // a teammate's view is shown
    const uint32_t p = LD32(base, ge::mp::kPlayerTable + static_cast<uint32_t>(shown) * 4);
    if (p != 0 && p != current) {
      ST32(base, 0x82F1FAACu, p);
      ST32(base, 0x82F1FC70u, static_cast<uint32_t>(shown));
      ST32(base, 0x82F1FC74u, ge::mp::kPlayerStats + static_cast<uint32_t>(shown) * 112);
    }
    return;
  }
  if (current == 0 || static_cast<int32_t>(LD32(base, current + 8528u)) != -1) return;
  for (uint32_t i = 0; i < ge::mp::kMaxPlayers; ++i) {
    const uint32_t p = LD32(base, ge::mp::kPlayerTable + i * 4);
    if (p == 0 || static_cast<int32_t>(LD32(base, p + 8528u)) == -1) continue;
    ST32(base, 0x82F1FAACu, p);                  // current player
    ST32(base, 0x82F1FC70u, i);                  // its index
    ST32(base, 0x82F1FC74u, ge::mp::kPlayerStats + i * 112);  // its slot record
    return;
  }
}

// disable_doors_autoclosing_on_mp @0x820E4F1C (after `lwz r11,0xE8(r30)` loads
// the door open-tick): in a network session, force it to 0 so doors never
// auto-close. Outside a session, keep the loaded value.
void ge_ce_mp_door(PPCRegister& r11) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  if (base[GE_NET_FLAG] != 0) r11.u32 = 0;
}

// disable_player_collisions_for_network_mp @0x820CDFA4 (replaces `bl sub_820B3E90`,
// the player-collision-radius calc): run it normally outside a network session;
// in one, skip it so players pass through each other. The CE hack tail-returns
// from the enclosing function in both cases, so return=true.
void ge_ce_mp_collision() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (base[GE_NET_FLAG] == 0) sub_820B3E90(*ctx, base);
}

// fix_golden_gun_respawn_visiblity_flag @0x820CF940 (replaces cmpwi/bne): keep
// the respawning weapon's invisible flag only for the golden gun in the MWTGG
// scenario (so it stays hidden until grabbed); otherwise clear it so weapons
// reappear. MP scenario id @0x82F61084; weapon id in r11 (golden gun = 0x13).
//   jump_on_true  = 0x820CF948 (keep invisible: GG path)
//   jump_on_false = 0x820CF94C (clear flag: normal path)
bool ge_ce_golden_gun(PPCRegister& r11) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  return LD32(base, 0x82F61084u) == 3u && r11.u32 == 0x13u;
}

// make_mp_always_use_p2_fog @0x82117CB0 (after `cmpwi cr6,r3,1` @0x82117CAC; r3 =
// active player count): with 2+ players, force the fog index to 2 (P2 fog) for a
// consistent look; 1 player keeps the original path.
//   jump_on_true  = 0x82117CB8 (2+ players: continue with r3=2)
//   jump_on_false = 0x82117CB4 (1 player: original `li r3,0`)
bool ge_ce_p2_fog(PPCRegister& r3) {
  if (r3.s32 != 1) { r3.u32 = 2; return true; }
  return false;
}

// "Pickup taken" from another PC (sub_8216BB10; message + 8 = the connection it came by):
// it says which pickup, not who took it.
static uint32_t g_pickup_from = 0xFFFFFFFFu;
extern "C" REX_FUNC(sub_8216BB10) {
  g_pickup_from = LD32(base, ctx.r3.u32 + 8u);
  __imp__sub_8216BB10(ctx, base);
  g_pickup_from = 0xFFFFFFFFu;
}

// Is player i one of the PC's the message came from? Never one of this PC's own
// (this PC would have sent the message). known: the sender was found.
static bool ge_pickup_sender_has(PPCContext& ctx, uint8_t* base, uint32_t i, bool& known) {
  constexpr uint32_t kPeer = 12, kPeerLocal = 12, kPeerConnection = 16;
  known = false;
  uint32_t peer = 0;
  {
    ge::coop::GuestFrame frame(ctx);
    ctx.r3.u64 = i;
    sub_820CA3E8(ctx, base);  // the session's player with this number
    peer = ctx.r3.u32 != 0 ? LD32(base, ctx.r3.u32 + kPeer) : 0;
  }
  if (peer == 0 || base[peer + kPeerLocal] != 0) return false;
  known = g_pickup_from != 0xFFFFFFFFu && LD32(base, peer + kPeerConnection) == g_pickup_from;
  return true;
}

// fix_network_armor_bug @0x8216BC1C (after `stw r12,0x64(r30)`): re-implements
// the CE `cal_dam` armor hack (the patch ships its C source). When an armor prop
// is processed, award it to the player who took it -- fixes armor not being
// granted to remote players in network MP. That is the nearest one
// on the PC that sent the message (CE: of all players, so a player standing
// nearer than the one who took it got the armour here). r30 = armor prop.
// Offsets from armor_fix_code.h: prop.type@+3, prop.pos@+0x58, prop.armorval@+0x84;
// player coords ptr@+0x1AC, coord.pos@+0xC, player.armor@+0x1E8. Float consts:
// 50.0@0x82000B90, 1000.0@0x8200371C (=10m), 1e6@0x82003F0C.
void ge_ce_armor_fix(PPCRegister& r30) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  const uint32_t prop = r30.u32;
  if (base[prop + 3] != 0x15) return;  // not an armor prop
  const float f50 = LDF32(base, 0x82000B90u);
  const float f1000 = LDF32(base, 0x8200371Cu);
  float nearest = LDF32(base, 0x82003F0Cu);  // 1,000,000
  const float px = LDF32(base, prop + 0x58u);
  const float py = LDF32(base, prop + 0x5Cu);
  const float pz = LDF32(base, prop + 0x60u);
  int pick = -1;
  bool from_sender = false;
  for (int i = 0; i < static_cast<int>(ge::mp::kMaxPlayers); ++i) {
    const uint32_t pl = LD32(base, ge::mp::kPlayerTable + i * 4u);
    if (!pl) continue;
    bool known = false;
    if (!ge_pickup_sender_has(*ctx, base, static_cast<uint32_t>(i), known)) continue;
    if (known && !from_sender) {  // from here on only the sender's players
      from_sender = true;
      pick = -1;
      nearest = LDF32(base, 0x82003F0Cu);
    } else if (!known && from_sender) {
      continue;
    }
    const uint32_t coords = LD32(base, pl + 0x1ACu);
    const float dx = LDF32(base, coords + 0x0Cu) - px;
    const float dy = (LDF32(base, coords + 0x10u) - f50) - py;
    const float dz = LDF32(base, coords + 0x14u) - pz;
    const float test = sqrtf(dx * dx + dy * dy + dz * dz);
    if (test < nearest) { nearest = test; pick = i; }
  }
  if (pick < 0 || (!from_sender && nearest > f1000)) return;  // nobody, or only guessed and >10m away
  const uint32_t winner = LD32(base, ge::mp::kPlayerTable + pick * 4u);
  STF32(base, winner + 0x1E8u, LDF32(base, prop + 0x84u));  // grant armorval
  REXKRNL_INFO("GEARMOUR player {} took it on another PC{}", pick, from_sender ? "" : " (the nearest; sender not found)");
}

// increase_mp_characters: bump the unlocked MP character count from 0x21 to 0x32
// (`li r11,0x21` -> `li r11,0x32`) at the two unlock sites (0x820EF350 SP-clear,
// 0x82106C54 system-link). The new character struct data is written in
// ge_ce_patches.cpp (mpchars_altsandbonus -> 0x8272BA80).
void ge_ce_mp_charcount(PPCRegister& r11) { r11.u32 = 0x32u; }

// add_sfx_to_remote_player_weapons @0x8216E25C (runs BEFORE the original
// `add r11,r10,r11`): play the firing SFX for a REMOTE player's weapon so you
// hear other players shoot online. The CE hack saved/restored every register
// around the SFX calls; we snapshot/restore the whole PPC context so the
// remote-fire (tracer-spawn) function continues undisturbed -- the SFX is a pure
// side effect. r11 = remote player struct pointer.
//   paused flag @0x830633EC; remote-fire gate player+0x2044; old sound-buffer
//   slots player+0xAFC / +0xB00; current weapon player+0x928; weapon-stats array
//   @0x82421968 stride 0x38 (model flag +0x08, stats ptr +0x0C, sound id +0x26);
//   play=sub_82144920, free=sub_82144970/sub_82144A08, set-loc=sub_821448F8;
//   solo-fullscreen screen flag @0x8272B424; player coords player+0x1AC (+0xC).
void ge_ce_remote_weapon_sfx(PPCRegister& r11) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  const uint32_t player = r11.u32;
  if (!player) return;
  if (LD32(base, 0x830633ECu) != 0) return;        // game paused
  if (LD32(base, player + 0x2044u) != 0) return;   // remote-fire gate

  PPCContext saved = *ctx;  // the SFX calls clobber volatile regs; restore after

  auto deactivate = [&](uint32_t slot) {
    uint32_t buf = LD32(base, slot);
    if (!buf) return;
    ctx->r3.u32 = buf; sub_82144970(*ctx, base);
    if (ctx->r3.u32 == 0) return;
    ctx->r3.u32 = LD32(base, slot); sub_82144A08(*ctx, base);
  };
  deactivate(player + 0x0AFCu);   // free old sound buffer 1
  deactivate(player + 0x0B00u);   // free old sound buffer 2

  const uint32_t snd_slot = player + 0x0B00u;  // play into buffer-2 slot
  const uint32_t channel  = 0x1461u;

  const uint32_t weapon = LD32(base, player + 0x928u);
  const uint32_t entry  = 0x82421968u + weapon * 0x38u;  // weapon stats entry
  if (LD32(base, entry + 0x08u) != 0) { *ctx = saved; return; }  // no model -> no sfx
  const uint32_t stats = LD32(base, entry + 0x0Cu);
  if (stats == 0) { *ctx = saved; return; }                     // null stats
  const uint32_t sound_id = LD16(base, stats + 0x26u);          // weapon sound id
  if ((int32_t)sound_id > 0x105) { *ctx = saved; return; }      // illegal range

  ctx->r3.u32 = LD32(base, 0x83064DE0u);
  ctx->r4.u32 = sound_id;
  ctx->r5.u32 = snd_slot;
  ctx->r6.u32 = LD32(base, 0x83064DE8u);
  ctx->r7.u32 = 0x820036A8u;
  ctx->r8.u32 = channel;
  sub_82144920(*ctx, base);          // play sfx -> r3 = sound buffer
  const uint32_t buf = ctx->r3.u32;
  if (buf != 0 && LD32(base, 0x8272B424u) == 3u) {  // solo full-screen -> 3D pos
    const uint32_t coord = LD32(base, player + 0x01ACu);
    ctx->r3.u32 = buf;
    ctx->r4.u32 = coord + 0x0Cu;
    sub_821448F8(*ctx, base);        // set 3D location
  }

  *ctx = saved;  // restore -> remote-fire function continues unaffected
}

// set_mp_sfx_to_use_player_location: the 4 SFX call sites (gasp 0x820BF264,
// slapper 0x820CDC5C, knife 0x820ACF54, item-equip 0x820AC4D0) all originally
// `bl sub_82144920` (play sfx). CE redirects each through a helper that plays the
// sound AND positions it at the emitting player's 3D location, so in
// split-screen-solo/online you hear other players' actions directionally. This
// hook IS that helper: it plays the sfx (args already in ctx from the caller),
// then sets the 3D location -- but only when another player is the source (not
// the local/active-viewport player, whose own sounds stay centered). Registered
// at all 4 sites with jump_address = site+4 to replace the original bl. No reg
// save needed: the original was itself a bl, so volatiles are already clobbered.
// Shared helper: play the sfx (args already in ctx) and 3D-position it at the
// emitting player -- but only when the source is a NON-local player (the local/
// active-viewport player's own sounds stay centered).
static void ge_ce_play_at_location(PPCContext* ctx, uint8_t* base) {
  sub_82144920(*ctx, base);                    // play sfx (caller's args in ctx)
  const uint32_t buf = ctx->r3.u32;            // sound buffer handle
  if (buf == 0) return;                        // null buffer -> done
  if (LD32(base, 0x8272B424u) != 3u) return;   // not solo full-screen view
  if (!ge_several_players(base)) return;       // single-player -> no positioning
  const uint32_t cur = LD32(base, 0x82F1FAACu);  // current player
  if (ge_player_view(base, cur) >= 0) return;  // a player of this console -> centered
  const uint32_t coord = LD32(base, cur + 0x1ACu);
  ctx->r3.u32 = buf;
  ctx->r4.u32 = coord + 0x0Cu;                 // -> player world location
  sub_821448F8(*ctx, base);                    // set 3D location
  ctx->r3.u32 = buf;                           // leave buffer in r3 for downstream
}

void ge_ce_sfx_3d() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  ST32(base, 0x824203ACu, 0);  // your own sound -> your death -> death tune plays
  ge_ce_play_at_location(ctx, base);
}

// Trigger Gasps If Local Player Damaged, Else Argh (set_mp_sfx, gasp half) @
// 0x820BF408 (replaces `bl sub_82144920`). When the damaged player is a REMOTE
// player (solo-fullscreen + MP + not the local viewport + has a model), play a
// gender-appropriate "argh" at their 3D location and flag this death as NOT
// yours (0x824203AC=1) so the death tune is suppressed for it; otherwise it's
// your own gasp (flag=0 -> death tune plays). jump_address skips the original bl.
//   chr = player+0x1AC, model = chr+0x08, bodynum = model+0x0F; body-info array
//   0x82729020 stride 0x24, gender +0x18; argh index female 0x83062BF4 (0..2,
//   +0x0D) / male 0x83062BF8 (0..0x18, +0x86).
void ge_ce_gasp() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  uint32_t model = 0;
  if (LD32(base, 0x8272B424u) == 3u) {                       // solo full-screen
    if (ge_several_players(base)) {
      const uint32_t cur = LD32(base, 0x82F1FAACu);
      if (ge_player_view(base, cur) < 0) {                    // not the local viewport
        const uint32_t chr = LD32(base, cur + 0x1ACu);
        if (chr) model = LD32(base, chr + 0x08u);
      }
    }
  }
  if (model != 0) {                                          // remote player damaged
    ST32(base, 0x824203ACu, 1u);                             // not your death
    const uint32_t bodynum = base[model + 0x0Fu];
    const uint32_t gender = base[0x82729020u + bodynum * 0x24u + 0x18u];
    ctx->r5.u32 = 0;
    uint32_t arghid;
    if (gender == 0u) {                                      // female
      int32_t i = (int32_t)LD32(base, 0x83062BF4u) + 1;
      if (i > 2) i = 0;
      ST32(base, 0x83062BF4u, (uint32_t)i);
      arghid = (uint32_t)i + 0x0Du;
    } else {                                                 // male
      int32_t i = (int32_t)LD32(base, 0x83062BF8u) + 1;
      if (i > 0x18) i = 0;
      ST32(base, 0x83062BF8u, (uint32_t)i);
      arghid = (uint32_t)i + 0x86u;
    }
    ctx->r4.u32 = arghid;
    ge_ce_play_at_location(ctx, base);                       // argh at their location
  } else {                                                   // your own gasp
    ST32(base, 0x824203ACu, 0u);                             // your death -> death tune plays
    sub_82144920(*ctx, base);                                // play gasp (caller's args)
  }
}

// only_trigger_mp_death_tune_for_your_kills_and_yourself @0x820BFB04 (the
// `bl <play death tune>`; r3 already = 6 from the vanilla `li r3,6` at 0x820BFB00).
// Skip the death tune when 0x824203AC is set (the gasp hook flagged this death as
// another player's). jump_on_true skips the bl; no jump_on_false -> falls through
// and plays it for your own deaths.
bool ge_ce_death_tune() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  return LD32(base, 0x824203ACu) != 0u;
}

// reset_internal_cheat_state float relocation @0x8209D88C: the death-tune logic
// reads a 5.0f that originally lived at the address CE now repurposes as the
// bypass flag (0x824203AC). After the original `lfs f1,0x3AC(r11)`, reload f1
// from +0x3A8 instead (where ge_ce_patches stashes the 5.0f). r11 = 0x82420000.
void ge_ce_killtune_float(PPCRegister& r11, PPCRegister& f1) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  f1.f64 = (double)LDF32(base, r11.u32 + 0x3A8u);
}

// fix_watch_volume_sliders_range: the watch volume sliders only spanned half the
// real 0-100 range. CE reads the stored byte and halves it for display, and
// doubles the slider value before storing (entering the save routine past its
// clamp). READ hooks replace `bl <vol read>` (r3 = settings ptr -> vol byte >> 1);
// SAVE hooks replace `bl <vol save>` (double r4, then run the save routine from
// its mid-point continuation so the doubled value isn't clamped back). Music vol
// byte = settings+0x295, fx vol = settings+0x294. All use jump_address = site+4.
void ge_ce_watch_music_read(PPCRegister& r3) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  r3.u32 = (uint32_t)(base[r3.u32 + 0x295u] >> 1);
}
void ge_ce_watch_sfx_read(PPCRegister& r3) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base); (void)ctx;
  r3.u32 = (uint32_t)(base[r3.u32 + 0x294u] >> 1);
}
void ge_ce_watch_music_save() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  ctx->r4.u32 = ctx->r4.u32 + ctx->r4.u32;   // double the slider value
  ge_cont_82184E18(*ctx, base);              // save routine past its clamp
}
void ge_ce_watch_sfx_save() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  ctx->r4.u32 = ctx->r4.u32 + ctx->r4.u32;
  ge_cont_82184E48(*ctx, base);
}

// --- Player name changes ----------------------------------------------------
// The game handles a signed-in user's gamertag changing in sub_82185298(user):
// it reads XamUserGetName, compares it with the profile's copy (wide string at
// profile+1276), and for an Xbox LIVE profile renames the user's player
// (sub_82157FD8, name at player+768), sends every connected machine a rename
// message (built by sub_821841E8, handled by sub_82184410) and stores the new
// name in the profile. For any other profile it treats a different name as a
// different user signing in instead. The PC profile is not a LIVE one, so a
// rename runs that function with its two LIVE tests forced true: the XUID test
// (r11 before `clrlwi r27,r11,24` at 0x82185300) and the profile's online flag
// (byte +1360, tested at 0x82185364).
namespace {
std::atomic<bool> g_rename_pending{false};
bool g_rename_forced = false;
constexpr uint32_t kProfileSlots = 0x83088228u;  // 8 profile pointers (sub_821838B0)
}  // namespace

void ge_rename_as_live(PPCRegister& r11) {
  if (g_rename_forced) r11.u64 = 1;
}

namespace {
// Runs on the game thread (the input poll hook), once per requested rename.
void ge_rename_tick(PPCContext& ctx, uint8_t* base) {
  if (!g_rename_pending.exchange(false)) return;
  // Only with user 0 signed in (as sub_821838B0 finds it); otherwise the
  // game reads the new name when the user signs in.
  bool signed_in = false;
  for (uint32_t i = 0; i < 8 && !signed_in; ++i) {
    const uint32_t profile = LD32(base, kProfileSlots + i * 4);
    signed_in = profile && base[profile + 1358u] && LD32(base, profile + 1368u) == 0;
  }
  if (!signed_in) return;
  const PPCContext saved = ctx;
  ctx.r1.u64 = (ctx.r1.u32 - 0x400) & ~0xFu;
  ctx.r3.u64 = 0;
  g_rename_forced = true;
  sub_82185298(ctx, base);
  g_rename_forced = false;
  ctx = saved;
  REXKRNL_INFO("GENAME the game picked up the new player name");
}
}  // namespace

namespace ge {
// A new player name applies at once: the profile answers XamUserGetName with
// it, and on the next input poll the game's own rename (above) updates the
// profile, the player in a lobby or match, and every other player's copy.
void ApplyPlayerName(const std::string& requested) {
  const std::string name = requested.empty() ? "User" : requested.substr(0, 15);
  auto* ks = rex::system::kernel_state();
  if (!ks) return;
  if (auto* profile = ks->user_profile()) profile->set_name(name);
  g_rename_pending = true;
  REXKRNL_INFO("GENAME player name is now '{}'", name);
}
}  // namespace ge

// The remastered automatic shotgun (new\prop\chrautoshot) has a muzzle flash
// built into the gun model, behind the model's first part switch (bit 0 of the
// switch bits its rendergraph tests, *(params + 8)). Nothing in the game turns
// that switch off, so the flash showed all the time on held and dropped
// automatic shotguns. The game draws its own flash when the gun fires, so the
// built-in one is kept off: before each draw of that model (sub_8209D250(res),
// at 0x8209D270 with r31 = res; res + 16 holds its file path) the bit is cleared.
//
// Old graphics: an original body model made to wear a separate head has the
// attachment point CP_HEADCHILD; one without it has its head built in. The
// game adds a separate head when the body table (0x82729020, 36-byte entries,
// +25 the body has its own head) says it has none. That table follows the new
// graphics, and some original bodies it says that of have a head built in, so
// two faces cut through each other: Bond's four, greatguard2, blueman,
// bluewoman and greyman. A character draws its body, then its head, so an
// original head drawn right after an original body with its own head is left
// out (true jumps to the draw's return, 0x8209D3A4). (The new models attach
// their heads differently: CP_HEADCHILD says nothing there.)
namespace {
bool g_body_has_head = false;  // the last body drawn has its own head

// Whether the model file a draw names ("game:\\files\\...") has a head built
// in: no CP_HEADCHILD in it. Read once per file from the game data folder.
bool model_has_own_head(const char* guest_path) {
  static std::unordered_map<std::string, bool> cache;
  const auto it = cache.find(guest_path);
  if (it != cache.end()) return it->second;
  bool own_head = false;
  const char* rel = std::strchr(guest_path, ':');
  if (rel) {
    std::filesystem::path root = rex::filesystem::GetExecutableFolder();
    std::string name = root.filename().string();
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (name == "runtime") root = root.parent_path();  // release: resources\\runtime -> resources\\assets
    std::string tail = rel + 1;
    while (!tail.empty() && (tail[0] == '\\' || tail[0] == '/')) tail.erase(0, 1);
    if (FILE* f = _wfopen((root / "assets" / tail).c_str(), L"rb")) {
      std::string data;
      char buf[65536];
      for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) data.append(buf, n);
      std::fclose(f);
      own_head = !data.empty() && data.find("CP_HEADCHILD") == std::string::npos;
    }
  }
  cache.emplace(guest_path, own_head);
  return own_head;
}

// The pause watch arm (char\suitlfhand) holds every sleeve Bond can wear. The
// N64 showed one, picked by the player's outfit (bondviewSelectCuff and its
// switches SW_BOILER..SW_SNOW); both Xbox arm models lost those switches, so
// every sleeve was drawn at once and the bulky ones poked through. The outfit
// is still set from the stage setup (player +0x544, the N64 CUFF_* values:
// 0 blue suit, 1 Brosnan tuxedo, 2 jungle, 3 boiler suit, 4 snow, 5 Connery,
// 6 Dalton, 7 Moore, 8 folder). The arm's command list, loaded at res+8 ->
// +0xEC -> {start, end}, draws each texture's pieces in a block opened by an
// op 0x16 (3 render passes); a sleeve block of another outfit has its first
// 8 bytes turned into op 0x19 (goto) to the next block, restored on change.
struct CuffArm {
  uint32_t stream = 0;              // command list start, to notice a reload
  std::vector<uint32_t> blocks;     // every op 0x16 in order
  std::vector<std::pair<int, std::array<uint8_t, 8>>> saved;  // patched block -> original bytes
  int outfit = -2;
};
constexpr uint32_t kCurrentPlayer = 0x82F1FAACu;
constexpr uint32_t kPlayerCuff = 0x544u;

// Sleeve blocks (index into the op 0x16 list) and which of them each outfit wears.
// Classic: blocks 2.. are the arm's 22 textures in order; 10 is the shirt cuff
// shared by the three suits (checked against each sleeve's length in game). Remastered: blocks 6..10 are its five sleeves.
std::vector<int> cuff_blocks(bool remastered) {
  if (remastered) return {6, 7, 8, 9, 10};
  return {8, 9, 10, 11, 12, 13, 14, 15};
}
std::vector<int> cuff_worn(bool remastered, int outfit) {
  if (remastered) {
    switch (outfit) {
      case 0: return {10};      // blue suit, light blue shirt cuff
      case 2: return {7};       // jungle
      case 3: return {9};       // boiler suit, knitted cuff
      case 4: return {8};       // snow parka
      default: return {6};      // the tuxedos (no white jacket in this model)
    }
  }
  switch (outfit) {
    case 0: return {13, 10};    // blue suit + shirt cuff
    case 2: return {14};        // jungle (rolled sleeve)
    case 3: return {8, 9};      // boiler suit: knitted cuff + short sleeve
    case 4: return {15};        // snow parka
    case 5: return {12, 10};    // Connery's white jacket + shirt cuff
    default: return {11, 10};   // black tuxedo + shirt cuff
  }
}

// Classic watch winder knobs: the arm's last block (texture 21, two quads, one
// each side of the watch). Rare's conversion of the N64 picture lost its
// transparency (every DXT1 block is opaque, the background solid black) and
// the classic shader writes alpha 1, so neither a cut-out nor alpha blending
// can hide the black squares around the knobs on the pause watch. The knob's
// own colour is the mask instead:
//   - the picture is touched up once: the knob's darkest texels are lifted to
//     at least kKnobFloor, the background stays exactly black (knob_texture);
//   - the knob is drawn kKnobMaskPasses times blended ZERO / INVSRCCOLOR, each
//     pass scaling what is behind it by (1 - knob colour): behind the knob it
//     goes to black (at most (1 - floor)^passes, about 2%), around it nothing
//     changes;
//   - then once blended ONE / ONE: the knob lands on that black at full
//     strength and its black squares add nothing.
// Depth writes are off throughout. The block's bone/primitive ops are copied to
// a guest buffer between render-state ops (op 0x0C {offset, value}, Xbox 360
// D3DRS byte offsets) and the original bone op becomes a goto there. The states
// end on the values the game's own command lists use (blend off, SRCALPHA /
// INVSRCALPHA, depth writes on).
constexpr int kKnobFloor = 24;       // of 255, per channel
constexpr int kKnobMaskPasses = 40;  // (1 - 24/255)^40 = 2%

// DXT1, 8-in-16 byte order (as the CAFF textures are stored): lifts every
// non-black texel to kKnobFloor per channel and keeps black texels black,
// using the 3-colour mode (index 3 = black) where a block holds both.
void knob_texture(uint8_t* p, uint32_t bytes) {
  using Rgb = std::array<int, 3>;
  auto rgb = [](uint16_t c) {
    return Rgb{((c >> 11) & 31) * 255 / 31, ((c >> 5) & 63) * 255 / 63, (c & 31) * 255 / 31};
  };
  auto pack = [](const Rgb& c) {
    return static_cast<uint16_t>(((c[0] * 31 + 127) / 255) << 11 | ((c[1] * 63 + 127) / 255) << 5 |
                                 ((c[2] * 31 + 127) / 255));
  };
  auto black = [](const Rgb& c) { return c[0] == 0 && c[1] == 0 && c[2] == 0; };
  for (uint32_t i = 0; i + 8 <= bytes; i += 8) {
    uint8_t* b = p + i;
    const uint16_t c0 = static_cast<uint16_t>(b[1] | b[0] << 8), c1 = static_cast<uint16_t>(b[3] | b[2] << 8);
    const uint32_t idx = static_cast<uint32_t>(b[5] | b[4] << 8 | b[7] << 16 | b[6] << 24);
    if (c0 == 0 && c1 == 0) continue;  // all black: background
    std::array<Rgb, 4> pal{rgb(c0), rgb(c1), Rgb{}, Rgb{}};
    const bool four = c0 > c1;
    for (int k = 0; k < 3; ++k) {
      pal[2][k] = four ? (2 * pal[0][k] + pal[1][k]) / 3 : (pal[0][k] + pal[1][k]) / 2;
      pal[3][k] = four ? (pal[0][k] + 2 * pal[1][k]) / 3 : 0;
    }
    std::array<Rgb, 16> px;
    bool any_black = false;
    for (int j = 0; j < 16; ++j) {
      px[j] = pal[(idx >> (2 * j)) & 3];
      any_black |= black(px[j]);
    }
    Rgb lo{255, 255, 255}, hi{0, 0, 0};
    bool any_knob = false;
    for (Rgb& c : px) {
      if (black(c)) continue;
      any_knob = true;
      for (int k = 0; k < 3; ++k) {
        c[k] = std::max(c[k], kKnobFloor);
        lo[k] = std::min(lo[k], c[k]);
        hi[k] = std::max(hi[k], c[k]);
      }
    }
    if (!any_knob) continue;
    uint16_t e0 = pack(hi), e1 = pack(lo);
    std::array<Rgb, 4> out;
    int colours;
    if (any_black) {  // 3-colour mode: c0 <= c1, index 3 = black
      if (e0 > e1) std::swap(e0, e1);
      out = {rgb(e0), rgb(e1), Rgb{}, Rgb{}};
      for (int k = 0; k < 3; ++k) out[2][k] = (out[0][k] + out[1][k]) / 2;
      colours = 3;
    } else {  // 4-colour mode: c0 > c1
      if (e0 == e1) {
        if (e0 < 0xFFFF) ++e0; else --e1;
      }
      if (e0 < e1) std::swap(e0, e1);
      out = {rgb(e0), rgb(e1), Rgb{}, Rgb{}};
      for (int k = 0; k < 3; ++k) {
        out[2][k] = (2 * out[0][k] + out[1][k]) / 3;
        out[3][k] = (out[0][k] + 2 * out[1][k]) / 3;
      }
      colours = 4;
    }
    uint32_t ni = 0;
    for (int j = 0; j < 16; ++j) {
      int q = 3;
      if (!black(px[j])) {
        int best = INT32_MAX;
        for (int t = 0; t < colours; ++t) {
          int d = 0;
          for (int k = 0; k < 3; ++k) d += (px[j][k] - out[t][k]) * (px[j][k] - out[t][k]);
          if (d < best) { best = d; q = t; }
        }
      }
      ni |= static_cast<uint32_t>(q) << (2 * j);
    }
    b[0] = static_cast<uint8_t>(e0 >> 8); b[1] = static_cast<uint8_t>(e0);
    b[2] = static_cast<uint8_t>(e1 >> 8); b[3] = static_cast<uint8_t>(e1);
    b[4] = static_cast<uint8_t>(ni >> 8); b[5] = static_cast<uint8_t>(ni);
    b[6] = static_cast<uint8_t>(ni >> 24); b[7] = static_cast<uint8_t>(ni >> 16);
  }
}

}  // namespace
void ge::made::SmoothControlFloor(uint8_t* tiled, size_t bytes) {
  for (size_t page = 0; page + 0x1000 <= bytes; page += 0x1000) {
    uint8_t* const p = tiled + page;
    if (ge_control_floor_blocks(p, p + 0x1000) < kControlFloorPage) continue;
    for (size_t i = 0; i < 0x1000; i += 8)
      if (std::memcmp(p + i, kControlFloorDither, 8) == 0) std::memcpy(p + i, kControlFloorFlat, 8);
  }
}
void ge::made::LiftWatchKnob(uint8_t* tiled, size_t bytes) { knob_texture(tiled, static_cast<uint32_t>(bytes)); }
namespace {

void ge_watch_knob_blend(uint8_t* base, uint32_t rg, uint32_t block, uint32_t end) {
  uint32_t bones = 0, prim = 0, stop = 0;
  bool material = false;
  for (uint32_t p = block; p + 4 <= end;) {
    const uint32_t size = LD32(base, p) >> 16;
    const uint8_t op = base[p + 2];
    if (size < 4) return;
    if (op == 0x2D && !material) {  // the first pass's texture: the knob's is 21
      if (LD32(base, p + 12) != 21) return;
      material = true;
    }
    if (op == 0x13) bones = p;
    else if (op == 0x01 && bones && !prim) prim = p;
    else if (op == 0x1D) { stop = p; break; }
    else if (prim) return;  // more than one primitive: not the block we know
    p += size;
  }
  if (!bones || !prim || !stop || prim != bones + 16 || stop != prim + 16) {
    REXKRNL_WARN("GEKNOB classic watch knob block not as expected; left as it is");
    return;
  }
  // The knob picture: texture 21 of the arm (table at rendergraph +0x7C, each
  // entry a "texture" resource with its D3D texture object at +0x34; the
  // fetch constant at object +28). 64x64 DXT1, tiled, 8-in-16, CAFF-loaded
  // (0xE0000000 range, data 4 KB on).
  if (LD32(base, rg + 0x1C) != 22) return;
  const uint32_t tex_res = LD32(base, LD32(base, rg + 0x7C) + 21 * 4);
  const uint32_t tex_obj = tex_res ? LD32(base, tex_res + 0x34) : 0;
  if (!tex_obj) return;
  const uint32_t f0 = LD32(base, tex_obj + 28), f1 = LD32(base, tex_obj + 32), f2 = LD32(base, tex_obj + 36);
  const uint32_t phys = f1 & 0xFFFFF000u;
  if ((f1 & 0x3F) != 18 || ((f1 >> 6) & 3) != 1 || !(f0 >> 31) || phys < 0xE0000000u || (f2 & 0x1FFF) != 63 ||
      ((f2 >> 13) & 0x1FFF) != 63) {
    REXKRNL_WARN("GEKNOB classic watch knob picture not as expected; left as it is");
    return;
  }
  knob_texture(base + phys + ge::E0HostOffset(), 32 * 32 * 8);  // 16x16 blocks, tiled in a 32x32-block area
  static uint32_t cave = 0;
  constexpr uint32_t kCaveBytes = 4 * 12 + kKnobMaskPasses * 32 + 2 * 12 + 32 + 4 * 12 + 8;
  if (!cave) cave = rex::system::kernel_state()->memory()->SystemHeapAlloc(kCaveBytes);
  if (!cave) return;
  uint32_t w = cave;
  auto state = [&](uint32_t offset, uint32_t value) {
    ST32(base, w, 0x000C0C00u); ST32(base, w + 4, offset); ST32(base, w + 8, value); w += 12;
  };
  auto draw = [&]() {
    std::memcpy(base + w, base + bones, 32);  // the bone op and the primitive op
    const uint32_t bone_list = LD32(base, w + 4);  // points into the bone op itself
    if (bone_list >= bones && bone_list < bones + 16) ST32(base, w + 4, w + (bone_list - bones));
    w += 32;
  };
  state(0x3C, 1);  // D3DRS_ALPHABLENDENABLE
  state(0x30, 0);  // D3DRS_ZWRITEENABLE
  state(0x48, 0);  // D3DRS_SRCBLEND = ZERO
  state(0x4C, 5);  // D3DRS_DESTBLEND = INVSRCCOLOR
  for (int i = 0; i < kKnobMaskPasses; ++i) draw();
  state(0x48, 1);  // ONE
  state(0x4C, 1);  // ONE
  draw();
  state(0x3C, 0);
  state(0x48, 6);  // SRCALPHA
  state(0x4C, 7);  // INVSRCALPHA
  state(0x30, 1);
  ST32(base, w, 0x00081900u); ST32(base, w + 4, stop);  // goto the list's end
  // The bone op becomes a goto to the copy; its other 8 bytes another (never
  // reached) goto, so the list still walks op by op.
  for (uint32_t p = bones; p < prim; p += 8) { ST32(base, p, 0x00081900u); ST32(base, p + 4, cave); }
  REXKRNL_INFO("GEKNOB classic watch knobs drawn without their black squares");
}

// Classic watch arm, the line in Bond's skin beside the pause watch (issue #64).
// The arm and the hand have a picture each, photographs from different sides, and
// they meet in a ring round the wrist just clear of the watch. Their colours match
// at the ring's corners only, so close up it shows as a line. The three corners the
// pause view can see move 80 units up the arm, under the watch, straight on from the
// hand's faces and picture, so what shows of the hand stays as it was. (Up the arm's
// own faces the skin would rise out over the watch's edge: the wrist is narrowest at
// the ring.) Every copy of a corner moves, one for each face and picture. Checked at
// each draw, so an arm that was loaded again gets it too.
REXCVAR_DEFINE_BOOL(ge_fix_watch_arm_seam, true, "Video",
                    "Classic pause watch: no line in the skin beside the watch (the join is moved under the watch)");

void ge_watch_arm_seam(uint8_t* base, uint32_t start, uint32_t end) {
  constexpr uint32_t kStride = 32, kUv = 24, kBytes = 110944;  // vertices: position, bones, normal, uv, colour
  constexpr uint32_t kProbe = 1030;                            // a copy of the middle corner
  struct Corner { float at[3], to[3], uv[2][2], uv_to[2][2]; };  // uv: on the arm's picture, on the hand's
  static constexpr Corner kCorners[] = {
      {{1283.9f, -515.1f, 120.9f}, {1256.3f, -435.0f, 109.1f},
       {{0.4397f, 0.4390f}, {0.1168f, 0.4543f}}, {{0.4125f, 0.4541f}, {0.0538f, 0.4820f}}},
      {{1308.5f, -513.0f, 14.8f}, {1294.4f, -435.0f, 14.8f},
       {{0.4470f, 0.5736f}, {0.1289f, 0.6255f}}, {{0.4200f, 0.5789f}, {0.0680f, 0.6300f}}},
      {{1283.9f, -515.1f, -91.2f}, {1259.7f, -435.0f, -91.2f},
       {{0.4574f, 0.7076f}, {0.1411f, 0.7966f}}, {{0.4299f, 0.7167f}, {0.0762f, 0.7760f}}},
  };
  if (!REXCVAR_GET(ge_fix_watch_arm_seam)) return;
  uint32_t vbd = 0;
  for (uint32_t p = start; p + 12 <= end && !vbd;) {
    const uint32_t size = LD32(base, p) >> 16;
    if (size < 4 || base[p + 3] != 0) return;
    if (base[p + 2] == 0x2E && size >= 12) vbd = LD32(base, p + 8);
    p += size;
  }
  if (!vbd || LD32(base, vbd) != kStride || (LD32(base, vbd + 12) & ~3u) != kBytes) return;
  uint32_t vb = LD32(base, vbd + 8) & ~3u;
  if (vb >= 0xE0000000u) vb += ge::E0HostOffset();
  auto at = [&](uint32_t v, const Corner& c) {
    for (uint32_t k = 0; k < 3; ++k)
      if (std::fabs(LDF32(base, vb + v * kStride + 4 * k) - c.at[k]) > 0.1f) return false;
    return true;
  };
  if (!at(kProbe, kCorners[1])) return;  // done already, or not the arm we know
  constexpr float kUvUnit = 8192.0f;
  int moved = 0;
  for (uint32_t v = 0; v < kBytes / kStride; ++v) {
    for (const Corner& c : kCorners) {
      if (!at(v, c)) continue;
      const uint32_t a = vb + v * kStride;
      for (uint32_t k = 0; k < 3; ++k) STF32(base, a + 4 * k, c.to[k]);
      float uv[2];
      for (uint32_t k = 0; k < 2; ++k) uv[k] = static_cast<int16_t>(LD16(base, a + kUv + 2 * k)) / kUvUnit;
      for (uint32_t i = 0; i < 2; ++i) {
        if (std::fabs(uv[0] - c.uv[i][0]) > 0.002f || std::fabs(uv[1] - c.uv[i][1]) > 0.002f) continue;
        for (uint32_t k = 0; k < 2; ++k)
          ST16(base, a + kUv + 2 * k, static_cast<uint16_t>(std::lround(c.uv_to[i][k] * kUvUnit)));
        break;
      }
      ++moved;
      break;
    }
  }
  REXKRNL_INFO("GECUFF classic arm: the join in the skin moved under the watch ({} vertices)", moved);
}

void ge_select_cuff(uint8_t* base, uint32_t res, bool remastered) {
  static std::unordered_map<uint32_t, CuffArm> arms;
  const uint32_t player = LD32(base, kCurrentPlayer);
  if (!player) return;
  const int outfit = static_cast<int>(LD32(base, player + kPlayerCuff));
  if (outfit < 0 || outfit > 8) return;
  const uint32_t rg = LD32(base, res + 8);
  const uint32_t hdr = rg ? LD32(base, rg + 0xEC) : 0;
  const uint32_t start = hdr ? LD32(base, hdr) : 0;
  const uint32_t end = hdr ? LD32(base, hdr + 4) : 0;
  if (!start || end <= start || end - start > 0x10000) return;
  if (!remastered) ge_watch_arm_seam(base, start, end);
  CuffArm& arm = arms[res];
  if (arm.stream != start) {  // first draw, or the model was loaded again
    arm = CuffArm{};
    arm.stream = start;
    for (uint32_t p = start; p + 4 <= end;) {
      const uint32_t size = LD32(base, p) >> 16;
      const uint8_t op = base[p + 2];
      if (size < 4 || base[p + 3] != 0) { arm.blocks.clear(); break; }
      if (op == 0x16) arm.blocks.push_back(p);
      if (op == 0x1D) break;
      p += size;
    }
    const size_t expected = remastered ? 17 : 24;
    if (arm.blocks.size() != expected) {
      REXKRNL_WARN("GECUFF {} arm: {} blocks, expected {}; sleeves left as they are",
                   remastered ? "remastered" : "classic", arm.blocks.size(), expected);
      arm.blocks.clear();
    } else if (!remastered) {
      ge_watch_knob_blend(base, rg, arm.blocks.back(), end);
    }
  }
  if (arm.blocks.empty() || arm.outfit == outfit) return;
  for (const auto& [b, bytes] : arm.saved) std::memcpy(base + arm.blocks[b], bytes.data(), 8);
  arm.saved.clear();
  const std::vector<int> worn = cuff_worn(remastered, outfit);
  for (int b : cuff_blocks(remastered)) {
    if (std::find(worn.begin(), worn.end(), b) != worn.end()) continue;
    std::array<uint8_t, 8> bytes;
    std::memcpy(bytes.data(), base + arm.blocks[b], 8);
    arm.saved.emplace_back(b, bytes);
    ST32(base, arm.blocks[b], 0x00081900u);  // op 0x19, size 8: goto
    ST32(base, arm.blocks[b] + 4, arm.blocks[b + 1]);
  }
  arm.outfit = outfit;
  REXKRNL_INFO("GECUFF {} arm wears outfit {}", remastered ? "remastered" : "classic", outfit);
}
}  // namespace

// Old graphics: Rare's original\head\headdave (the Dr. Doak face, also in the
// random guard faces) was exported with rigid shaders (c_modelviewprojection)
// on a skinned head, so the face never reaches the neck: the guard is drawn
// headless with his hat floating. The new\head\headdave is fine. A model's
// files are named when it is set up (sub_8211DB38(model, name, kind): the
// original file first, at 0x8211DB78, sprintf "game:\files\original\%s\%s\..."
// with r6 = kind, r7 = name), so the original file of headdave is taken from
// headgrant, the closest classic face; the remastered file stays Dave's.
void ge_classic_head_swap(PPCRegister& r6, PPCRegister& r7) {
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  if (r6.u32 < 0x80000000u || r7.u32 < 0x80000000u) return;
  if (std::strcmp(reinterpret_cast<const char*>(base + r6.u32), "head") != 0) return;
  if (std::strcmp(reinterpret_cast<const char*>(base + r7.u32), "headdave") != 0) return;
  // The body/head table (0x82729020, 36-byte entries, name pointer at +4) names headgrant at entry 52.
  const uint32_t name = LD32(base, 0x82729020u + 36u * 52u + 4u);
  if (name < 0x80000000u || std::strcmp(reinterpret_cast<const char*>(base + name), "headgrant") != 0) return;
  r7.u64 = name;
  static bool logged = false;
  if (!logged) {
    logged = true;
    REXKRNL_INFO("GEHEADS classic headdave is drawn with headgrant (its own file has rigid shaders)");
  }
}

// A guard's missed shot is traced along its aim line to where it leaves the
// floor (a stan edge = a wall), and the N64 code (chraction.c) puts the bullet
// spark and impact 26 units back from that point along the shot. When Bond
// stands near a wall, a miss that passes him lands on that wall and its spark
// is pulled back to beside or into his head, so it looks like the shot burst
// in mid air on him. At 0x8212DDD8 (the guard fire code; this block only runs
// for a miss; r1 + 112 = spark position, r30 + 21268 = the prop the trace
// stopped at, 0 = a wall) true skips the spark and the wall impact (to
// 0x8212E128) when a wall miss lands within kNearBond units of Bond. Misses
// that hit other guards or objects, and all hits, are left alone.
bool ge_guard_miss_spark(PPCRegister& r1, PPCRegister& r30) {
  constexpr float kNearBond = 60.0f;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  if (LD32(base, r30.u32 + 21268u) != 0) return false;
  const uint32_t pl = LD32(base, ge::mp::kPlayerTable);  // current player
  const uint32_t bp = pl ? LD32(base, pl + 0x1ACu) : 0;  // Bond's prop, position at +0xC
  if (!bp) return false;
  auto f = [&](uint32_t a) { const uint32_t v = LD32(base, a); float r; std::memcpy(&r, &v, 4); return r; };
  const float dx = f(r1.u32 + 112) - f(bp + 0xC);
  const float dy = f(r1.u32 + 116) - f(bp + 0x10);
  const float dz = f(r1.u32 + 120) - f(bp + 0x14);
  // Bond's prop sits at eye height; his body reaches about 170 below it.
  if (dx * dx + dz * dz > kNearBond * kNearBond || dy > kNearBond || dy < -200.0f) return false;
  static bool logged = false;
  if (!logged) {
    logged = true;
    REXKRNL_INFO("GESHOTS a guard's miss landed beside Bond: its spark is left out");
  }
  return true;
}

// Remastered models, issue #36: some draw a coloured layer as extra faces lying
// exactly in the plane of the face they colour. Bunker's grey double doors
// (new\prop\sevdoor4wind) have a yellow panel behind each arrow and a 50%
// yellow tint over the hazard stripes made that way. With the game's LESS depth
// test the layer and the face win and lose pixel by pixel on one-ULP rounding,
// so the layer shows as a dotted fringe that flashes as the camera moves (both
// renderers; the classic models paint these into their textures instead).
// The first time such a model is drawn, each face that lies inside a bigger
// face of the same plane and facing is lifted kLift model units out along its
// normal, so it is always in front, as the layering means it to be. Mesh list:
// the rendergraph stream (as in ge_select_cuff), op 0x2E = vertex buffer
// (descriptor: stride, +8 address, +12 size), op 0x01 = draw (+4 primitive
// type, +8 index count, +12 index buffer descriptor: +0x18 address, +0x1C
// size). Vertices are 24 bytes: float3 position, DEC3N normal, uv, colour.
// Only the models listed are touched. A sweep over every solo mission (each
// loaded remastered model's faces checked this way) found an opaque layer drawn
// before the face it lies on, the case that flickers, on two doors: these
// Bunker double doors and a small patch near the edge of the Train's carriage
// doors. The Runway/Depot roller door's arrow is also a layer, but it is drawn
// after its face and shows clean, so it is left alone.
namespace {
constexpr const char* kLayeredModels[] = {
    "\\new\\prop\\sevdoor4wind\\",
    "\\new\\prop\\traindoor\\",
};
constexpr float kLift = 1.0f;

struct LayerFace {
  uint32_t mesh;
  uint16_t v[4];
  uint8_t n;
  float nx, ny, nz, d, area;
  int axis;  // dropped for the 2D overlap test
};

float poly_area2d(const std::vector<std::array<float, 2>>& p) {
  float a = 0.f;
  for (size_t i = 0; i < p.size(); ++i) {
    const auto& q = p[i];
    const auto& r = p[(i + 1) % p.size()];
    a += q[0] * r[1] - r[0] * q[1];
  }
  return 0.5f * a;
}

// Area shared by two convex polygons (Sutherland-Hodgman, both made CCW).
float overlap_area2d(std::vector<std::array<float, 2>> a, std::vector<std::array<float, 2>> b) {
  if (poly_area2d(a) < 0.f) std::reverse(a.begin(), a.end());
  if (poly_area2d(b) < 0.f) std::reverse(b.begin(), b.end());
  for (size_t e = 0; e < b.size() && a.size() >= 3; ++e) {
    const auto& s = b[e];
    const auto& t = b[(e + 1) % b.size()];
    auto side = [&](const std::array<float, 2>& p) {
      return (t[0] - s[0]) * (p[1] - s[1]) - (t[1] - s[1]) * (p[0] - s[0]);
    };
    std::vector<std::array<float, 2>> out;
    for (size_t i = 0; i < a.size(); ++i) {
      const auto& p = a[i];
      const auto& q = a[(i + 1) % a.size()];
      const float sp = side(p), sq = side(q);
      if (sp >= 0.f) out.push_back(p);
      if ((sp >= 0.f) != (sq >= 0.f)) {
        const float k = sp / (sp - sq);
        out.push_back({p[0] + k * (q[0] - p[0]), p[1] + k * (q[1] - p[1])});
      }
    }
    a.swap(out);
  }
  return a.size() >= 3 ? std::fabs(poly_area2d(a)) : 0.f;
}

void ge_lift_coplanar_layers(uint8_t* base, uint32_t res, const char* path) {
  const char* name = nullptr;
  for (const char* m : kLayeredModels)
    if (std::strstr(path, m)) name = m;
  if (!name) return;
  const uint32_t rg = LD32(base, res + 8);
  const uint32_t hdr = rg ? LD32(base, rg + 0xEC) : 0;
  const uint32_t start = hdr ? LD32(base, hdr) : 0;
  const uint32_t end = hdr ? LD32(base, hdr + 4) : 0;
  if (!start || end <= start || end - start > 0x10000) return;
  static std::unordered_map<uint32_t, uint32_t> checked;  // res -> stream it was checked with
  uint32_t& seen = checked[res];
  if (seen == start) return;
  seen = start;
  auto view = [](uint32_t a) { return a >= 0xE0000000u ? a + ge::E0HostOffset() : a; };
  struct Mesh { uint32_t vb, vcount; };
  std::vector<Mesh> meshes;
  std::vector<LayerFace> faces;
  auto pos = [&](const Mesh& m, uint32_t i, int c) { return LDF32(base, m.vb + 24u * i + 4u * c); };
  uint32_t vbd = 0;
  for (uint32_t p = start; p + 4 <= end;) {
    const uint32_t size = LD32(base, p) >> 16;
    const uint8_t op = base[p + 2];
    if (size < 4 || base[p + 3] != 0) return;
    if (op == 0x1D) break;
    if (op == 0x2E && size >= 12) vbd = LD32(base, p + 8);
    if (op == 0x01 && size >= 16 && vbd) {
      const uint32_t kind = LD32(base, p + 4), count = LD32(base, p + 8), ibd = LD32(base, p + 12);
      const uint32_t stride = LD32(base, vbd), va = LD32(base, vbd + 8) & ~3u, vsize = LD32(base, vbd + 12);
      const uint32_t ia = ibd ? LD32(base, ibd + 0x18) & ~3u : 0, isize = ibd ? LD32(base, ibd + 0x1C) : 0;
      const uint32_t per = kind == 0xDu ? 4u : kind == 4u ? 3u : 0u;  // quad list, triangle list
      if (per && stride == 24 && va >= 0xA0000000u && ia >= 0xA0000000u && vsize && vsize <= 0x100000 &&
          vsize % 24 == 0 && count && count % per == 0 && count * 2 <= isize) {
        const Mesh mesh{view(va), vsize / 24};
        const uint32_t mi = uint32_t(meshes.size());
        meshes.push_back(mesh);
        for (uint32_t f = 0; f < count; f += per) {
          LayerFace lf{};
          lf.mesh = mi;
          lf.n = uint8_t(per);
          bool ok = true;
          for (uint32_t k = 0; k < per; ++k) {
            lf.v[k] = LD16(base, view(ia) + 2 * (f + k));
            ok = ok && lf.v[k] < mesh.vcount;
          }
          if (!ok) continue;
          float P[4][3];
          for (uint32_t k = 0; k < per; ++k)
            for (int c = 0; c < 3; ++c) P[k][c] = pos(mesh, lf.v[k], c);
          const float ux = P[1][0] - P[0][0], uy = P[1][1] - P[0][1], uz = P[1][2] - P[0][2];
          const float wx = P[2][0] - P[0][0], wy = P[2][1] - P[0][1], wz = P[2][2] - P[0][2];
          float nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
          const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
          if (!(len > 1e-4f)) continue;
          lf.nx = nx / len; lf.ny = ny / len; lf.nz = nz / len;
          lf.d = lf.nx * P[0][0] + lf.ny * P[0][1] + lf.nz * P[0][2];
          const float an[3] = {std::fabs(lf.nx), std::fabs(lf.ny), std::fabs(lf.nz)};
          lf.axis = an[0] >= an[1] && an[0] >= an[2] ? 0 : an[1] >= an[2] ? 1 : 2;
          faces.push_back(lf);
        }
      }
    }
    p += size;
  }
  auto flat = [&](const LayerFace& f) {
    std::vector<std::array<float, 2>> out;
    const int u = f.axis == 0 ? 1 : 0, w = f.axis == 2 ? 1 : 2;
    for (uint32_t k = 0; k < f.n; ++k)
      out.push_back({pos(meshes[f.mesh], f.v[k], u), pos(meshes[f.mesh], f.v[k], w)});
    return out;
  };
  for (LayerFace& f : faces) f.area = std::fabs(poly_area2d(flat(f)));
  // A layer: a face covered by a bigger face of the same plane and facing.
  std::vector<bool> lift(faces.size(), false);
  for (size_t i = 0; i < faces.size(); ++i) {
    for (size_t j = 0; j < faces.size() && !lift[i]; ++j) {
      const LayerFace &a = faces[i], &b = faces[j];
      if (i == j || a.area < 1.f || a.area > 0.9f * b.area) continue;
      if (a.nx * b.nx + a.ny * b.ny + a.nz * b.nz < 0.9995f || std::fabs(a.d - b.d) > 0.05f) continue;
      if (overlap_area2d(flat(a), flat(b)) >= 0.9f * a.area) lift[i] = true;
    }
  }
  // Lift along the face's own (stored, DEC3N) vertex normal side; skip a layer
  // whose vertices other faces also use, or whose normal disagrees.
  std::set<std::pair<uint32_t, uint16_t>> used_by_others;
  for (size_t i = 0; i < faces.size(); ++i)
    if (!lift[i])
      for (uint32_t k = 0; k < faces[i].n; ++k) used_by_others.insert({faces[i].mesh, faces[i].v[k]});
  auto dec3n = [](uint32_t w, int c) {
    int32_t v = int32_t((w >> (10 * c)) & 0x3FFu);
    if (v & 0x200) v -= 0x400;
    return float(v) / 511.f;
  };
  std::set<std::pair<uint32_t, uint16_t>> moved;
  int lifted = 0, skipped = 0;
  for (size_t i = 0; i < faces.size(); ++i) {
    if (!lift[i]) continue;
    const LayerFace& f = faces[i];
    const Mesh& m = meshes[f.mesh];
    const uint32_t packed = LD32(base, m.vb + 24u * f.v[0] + 12u);
    const float dot = dec3n(packed, 0) * f.nx + dec3n(packed, 1) * f.ny + dec3n(packed, 2) * f.nz;
    bool shared = false;
    for (uint32_t k = 0; k < f.n; ++k) shared = shared || used_by_others.count({f.mesh, f.v[k]});
    if (std::fabs(dot) < 0.5f || shared) { ++skipped; continue; }
    const float s = dot > 0.f ? kLift : -kLift;
    for (uint32_t k = 0; k < f.n; ++k) {
      if (!moved.insert({f.mesh, f.v[k]}).second) continue;
      const uint32_t a = m.vb + 24u * f.v[k];
      STF32(base, a + 0, LDF32(base, a + 0) + s * f.nx);
      STF32(base, a + 4, LDF32(base, a + 4) + s * f.ny);
      STF32(base, a + 8, LDF32(base, a + 8) + s * f.nz);
    }
    ++lifted;
  }
  if (lifted || skipped)
    REXKRNL_INFO("GELAYERS {}: {} layer faces lifted {:.1f} out of the faces they lie on ({} skipped), #36", name,
                 lifted, kLift, skipped);
}
}  // namespace

bool ge_model_draw_fixes(PPCRegister& r31) {
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  const char* path = reinterpret_cast<const char*>(base + r31.u32 + 16);
  if (std::strstr(path, "\\new\\prop\\")) ge_lift_coplanar_layers(base, r31.u32, path);
  if (g_egypt_glass_down && std::strstr(path, "\\prop\\doorwin\\")) return true;  // see ge_egypt_glass_tick
  if (std::strstr(path, "\\char\\suitlfhand\\")) {  // the watch arm: one sleeve, not a body
    g_body_has_head = false;
    ge_select_cuff(base, r31.u32, std::strstr(path, "\\new\\") != nullptr);
    return false;
  }
  static std::string last_body;
  if (std::strstr(path, "\\original\\head\\")) {
    const bool skip = g_body_has_head;
    g_body_has_head = false;
    static std::set<std::string> logged;
    if (skip && logged.insert(last_body).second)
      REXKRNL_INFO("GEHEADS {} has its own head: the separate head is left out", last_body);
    return skip;
  }
  g_body_has_head = false;
  if (std::strstr(path, "\\original\\char\\")) {
    g_body_has_head = model_has_own_head(path);
    last_body = path;
    return false;
  }
  if (!std::strstr(path, "\\new\\prop\\chrautoshot\\")) return false;
  const uint32_t params = LD32(base, r31.u32 + 12);
  const uint32_t bits = params ? LD32(base, params + 8) : 0;
  if (bits) base[bits] &= 0x7F;
  return false;
}
