// ge - the small part of Win32 the game code uses, for macOS and Linux.
//
// On Windows this just includes <windows.h>. Elsewhere it maps the handful of
// calls the hooks use (key state, cursor position, window rect, focus, timers)
// onto SDL3, which the SDK already uses for its window on every platform. HWND
// stands for the game's SDL_Window. Code that needs more than this (raw mouse
// input, cursor capture, relaunching) keeps its own #if _WIN32 branches.
#pragma once

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ge { bool TestKeyDown(int vk); }  // ge_hooks.cpp: keys held by the test pipe (KEY=)

// The character a held key types into a name (ge_native_menu.cpp), 0 = none. Windows
// numbers the letter keys by the keyboard's own layout already.
inline char GeKeyText(int vk, bool shift) {
  if (vk >= 'A' && vk <= 'Z') return static_cast<char>(shift ? vk : vk + 32);
  if (vk >= '0' && vk <= '9') return static_cast<char>(vk);
  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return static_cast<char>('0' + vk - VK_NUMPAD0);
  if (vk == VK_OEM_PERIOD || vk == VK_DECIMAL) return '.';
  if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) return shift ? '_' : '-';
  return vk == VK_SPACE ? ' ' : 0;
}

// GetAsyncKeyState by the button's meaning: it reports the physical buttons, so
// with Windows' "switch primary and secondary buttons" on (a left-handed mouse)
// the main button is VK_RBUTTON there.
inline SHORT GeKeyState(int vk) {
  if (ge::TestKeyDown(vk)) return SHORT(0x8000);
  if ((vk == VK_LBUTTON || vk == VK_RBUTTON) && GetSystemMetrics(SM_SWAPBUTTON)) vk = VK_LBUTTON + VK_RBUTTON - vk;
  return GetAsyncKeyState(vk);
}

#else  // !_WIN32

#include <SDL3/SDL.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <ctime>
#include <cwchar>
#include <filesystem>
#include <string>
#include <thread>

#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>  // _NSGetExecutablePath: macOS has no /proc/self/exe
#include <pthread.h>     // pthread_threadid_np: macOS has no gettid()
#endif

#include <rex/ui/sdl_virtual_key.h>
#include <rex/ui/virtual_key.h>

using HWND = SDL_Window*;
using DWORD = uint32_t;
using LONG = int32_t;
using BOOL = int;
struct RECT { LONG left, top, right, bottom; };
struct POINT { LONG x, y; };
union LARGE_INTEGER { int64_t QuadPart; };

// Win32 virtual-key codes, as rex::ui::VirtualKey numbers them.
#define GE_VK(name, key) constexpr int name = static_cast<int>(rex::ui::VirtualKey::key)
GE_VK(VK_LBUTTON, kLButton);
GE_VK(VK_RBUTTON, kRButton);
GE_VK(VK_MBUTTON, kMButton);
GE_VK(VK_XBUTTON1, kXButton1);
GE_VK(VK_XBUTTON2, kXButton2);
GE_VK(VK_BACK, kBack);
GE_VK(VK_TAB, kTab);
GE_VK(VK_RETURN, kReturn);
GE_VK(VK_SHIFT, kShift);
GE_VK(VK_CONTROL, kControl);
GE_VK(VK_MENU, kMenu);
GE_VK(VK_ESCAPE, kEscape);
GE_VK(VK_SPACE, kSpace);
GE_VK(VK_LEFT, kLeft);
GE_VK(VK_UP, kUp);
GE_VK(VK_RIGHT, kRight);
GE_VK(VK_DOWN, kDown);
GE_VK(VK_F8, kF8);
GE_VK(VK_NUMPAD0, kNumpad0);
GE_VK(VK_NUMPAD9, kNumpad9);
GE_VK(VK_SUBTRACT, kSubtract);
GE_VK(VK_DECIMAL, kDecimal);
GE_VK(VK_OEM_MINUS, kOemMinus);
GE_VK(VK_OEM_PERIOD, kOemPeriod);
#undef GE_VK

namespace ge::compat {

// Virtual key -> the SDL scancodes that produce it (built once from the SDK's
// own scancode table, so both directions agree). Generic Shift/Control/Alt
// also answer for their left and right keys, as on Windows.
struct KeyTable {
  SDL_Scancode codes[256][4];
  int count[256] = {};
  KeyTable() {
    for (int sc = 0; sc < SDL_SCANCODE_COUNT; ++sc) {
      const int vk = static_cast<int>(rex::ui::TranslateSDLScancode(static_cast<SDL_Scancode>(sc)));
      Add(vk, sc);
    }
    Add(VK_SHIFT, SDL_SCANCODE_LSHIFT);
    Add(VK_SHIFT, SDL_SCANCODE_RSHIFT);
    Add(VK_CONTROL, SDL_SCANCODE_LCTRL);
    Add(VK_CONTROL, SDL_SCANCODE_RCTRL);
    Add(VK_MENU, SDL_SCANCODE_LALT);
    Add(VK_MENU, SDL_SCANCODE_RALT);
  }
  void Add(int vk, int sc) {
    if (vk <= 0 || vk > 255 || count[vk] >= 4) return;
    for (int i = 0; i < count[vk]; ++i)
      if (codes[vk][i] == sc) return;
    codes[vk][count[vk]++] = static_cast<SDL_Scancode>(sc);
  }
};

inline const KeyTable& Keys() {
  static const KeyTable table;
  return table;
}

}  // namespace ge::compat

// High bit set while the key or mouse button is held (the only bit used here).
inline short GetAsyncKeyState(int vk) {
  if (vk <= 0 || vk > 255) return 0;
  SDL_MouseButtonFlags buttons = 0;
  switch (vk) {
    case VK_LBUTTON: buttons = SDL_BUTTON_LMASK; break;
    case VK_RBUTTON: buttons = SDL_BUTTON_RMASK; break;
    case VK_MBUTTON: buttons = SDL_BUTTON_MMASK; break;
    case VK_XBUTTON1: buttons = SDL_BUTTON_X1MASK; break;
    case VK_XBUTTON2: buttons = SDL_BUTTON_X2MASK; break;
    default: break;
  }
  if (buttons) return (SDL_GetGlobalMouseState(nullptr, nullptr) & buttons) ? short(0x8000) : 0;
  int numkeys = 0;
  const bool* state = SDL_GetKeyboardState(&numkeys);
  if (!state) return 0;
  const auto& keys = ge::compat::Keys();
  for (int i = 0; i < keys.count[vk]; ++i) {
    const int sc = keys.codes[vk][i];
    if (sc < numkeys && state[sc]) return short(0x8000);
  }
  return 0;
}

// The character a held key types into a name (ge_native_menu.cpp), 0 = none. The key
// codes above go by the key's place on a US keyboard, which suits the controls;
// text needs what the player's own layout has on that key (AZERTY's A is on Q).
inline char GeKeyText(int vk, bool shift) {
  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return static_cast<char>('0' + vk - VK_NUMPAD0);
  if (vk == VK_DECIMAL) return '.';
  if (vk == VK_SUBTRACT) return '-';
  if (vk == VK_SPACE) return ' ';
  if (vk <= 0 || vk > 255) return 0;
  const auto& keys = ge::compat::Keys();
  for (int i = 0; i < keys.count[vk]; ++i) {
    const SDL_Keycode key = SDL_GetKeyFromScancode(keys.codes[vk][i], shift ? SDL_KMOD_LSHIFT : SDL_KMOD_NONE, false);
    if ((key >= 'a' && key <= 'z') || (key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9') || key == '.' ||
        key == '-' || key == '_')
      return static_cast<char>(key);
  }
  // The digit row where digits need Shift (AZERTY): the digit without it too.
  return vk >= '0' && vk <= '9' ? static_cast<char>(vk) : 0;
}

// The game window while it has keyboard focus, else none.
inline HWND GetForegroundWindow() { return SDL_GetKeyboardFocus(); }
inline DWORD GetCurrentProcessId() { return static_cast<DWORD>(getpid()); }
inline DWORD GetWindowThreadProcessId(HWND hwnd, DWORD* pid) {
  if (pid) *pid = hwnd ? GetCurrentProcessId() : 0;
  return 0;
}

inline BOOL GetClientRect(HWND hwnd, RECT* rc) {
  int w = 0, h = 0;
  if (!hwnd || !SDL_GetWindowSize(hwnd, &w, &h)) return 0;
  *rc = {0, 0, w, h};
  return 1;
}
inline BOOL GetCursorPos(POINT* pt) {
  float x = 0.f, y = 0.f;
  SDL_GetGlobalMouseState(&x, &y);
  // Wayland tells a program nothing of the pointer outside its windows: SDL then
  // says 0,0, the window's corner. Report it as well outside instead.
  static const bool wayland = [] {
    const char* driver = SDL_GetCurrentVideoDriver();
    return driver && std::string(driver) == "wayland";
  }();
  if (wayland && !SDL_GetMouseFocus()) x = y = -30000.f;
  *pt = {static_cast<LONG>(x), static_cast<LONG>(y)};
  return 1;
}
inline BOOL ScreenToClient(HWND hwnd, POINT* pt) {
  int x = 0, y = 0;
  if (!hwnd || !SDL_GetWindowPosition(hwnd, &x, &y)) return 0;
  pt->x -= x;
  pt->y -= y;
  return 1;
}
inline BOOL ClientToScreen(HWND hwnd, POINT* pt) {
  int x = 0, y = 0;
  if (!hwnd || !SDL_GetWindowPosition(hwnd, &x, &y)) return 0;
  pt->x += x;
  pt->y += y;
  return 1;
}
inline BOOL SetCursorPos(int x, int y) {
  return SDL_WarpMouseGlobal(static_cast<float>(x), static_cast<float>(y)) ? 1 : 0;
}

inline uint64_t GetTickCount64() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
inline BOOL QueryPerformanceFrequency(LARGE_INTEGER* f) {
  f->QuadPart = 1000000000;  // steady_clock ticks: nanoseconds
  return 1;
}
inline BOOL QueryPerformanceCounter(LARGE_INTEGER* c) {
  using namespace std::chrono;
  c->QuadPart = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
  return 1;
}
// The watchdog's guest stack dumps check the pages with VirtualQuery first;
// without it they are simply left out.
constexpr DWORD MEM_COMMIT = 0x1000;
constexpr DWORD PAGE_NOACCESS = 0x01, PAGE_READONLY = 0x02, PAGE_READWRITE = 0x04,
                PAGE_WRITECOPY = 0x08, PAGE_EXECUTE_READ = 0x20, PAGE_EXECUTE_READWRITE = 0x40,
                PAGE_GUARD = 0x100;
struct MEMORY_BASIC_INFORMATION {
  void* BaseAddress;
  size_t RegionSize;
  DWORD State;
  DWORD Protect;
};
inline size_t VirtualQuery(const void*, MEMORY_BASIC_INFORMATION*, size_t) { return 0; }

inline void Sleep(DWORD ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// _wfopen(path.c_str(), L"rb") for std::filesystem paths, whose c_str() is a
// char string outside Windows. Modes are plain ASCII.
inline FILE* _wfopen(const char* path, const wchar_t* mode) {
  char narrow[8] = {};
  for (size_t i = 0; i + 1 < sizeof(narrow) && mode[i]; ++i) narrow[i] = static_cast<char>(mode[i]);
  return std::fopen(path, narrow);
}

// --- files and paths as the native renderer uses them (wide strings with '\'
// separators, as built on Windows): '\' becomes '/' on the way to the system.
#ifndef MAX_PATH
#define MAX_PATH 4096
#endif
#ifndef INFINITE
#define INFINITE 0xFFFFFFFFu
#endif
using HANDLE = void*;
using HMODULE = void*;

namespace ge::compat {
inline std::filesystem::path HostPath(const wchar_t* path) {
  std::wstring s(path);
  for (wchar_t& c : s)
    if (c == L'\\') c = L'/';
  return std::filesystem::path(s);
}
}  // namespace ge::compat

// The running executable's path (the module handle is ignored: always the exe).
inline DWORD GetModuleFileNameW(void*, wchar_t* out, DWORD size) {
  if (!size) return 0;
#if defined(__APPLE__)
  // macOS has no /proc/self/exe; _NSGetExecutablePath is the equivalent.
  char buf[4096];
  uint32_t bufsize = sizeof(buf);
  if (_NSGetExecutablePath(buf, &bufsize) != 0) return 0;
  const std::string narrow(buf);
  const std::wstring p(narrow.begin(), narrow.end());
#else
  std::error_code ec;
  const std::wstring p = std::filesystem::read_symlink("/proc/self/exe", ec).wstring();
#endif
  const DWORD n = static_cast<DWORD>(std::min<size_t>(p.size(), size - 1));
  std::wmemcpy(out, p.data(), n);
  out[n] = L'\0';
  return n;
}
inline BOOL CreateDirectoryW(const wchar_t* path, void*) {
  std::error_code ec;
  return std::filesystem::create_directory(ge::compat::HostPath(path), ec) ? 1 : 0;
}
inline FILE* _wfopen(const wchar_t* path, const wchar_t* mode) {
  return _wfopen(ge::compat::HostPath(path).c_str(), mode);
}
inline DWORD GetCurrentThreadId() {
#if defined(__APPLE__)
  // gettid() is Linux-only; pthread_threadid_np is the macOS equivalent.
  uint64_t tid = 0;
  pthread_threadid_np(nullptr, &tid);
  return static_cast<DWORD>(tid);
#else
  return static_cast<DWORD>(gettid());
#endif
}

struct SYSTEMTIME {
  uint16_t wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
};
inline void GetLocalTime(SYSTEMTIME* st) {
  const auto now = std::chrono::system_clock::now();
  const std::time_t t = std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
  localtime_r(&t, &tm);
  *st = {uint16_t(tm.tm_year + 1900), uint16_t(tm.tm_mon + 1), uint16_t(tm.tm_wday), uint16_t(tm.tm_mday),
         uint16_t(tm.tm_hour), uint16_t(tm.tm_min), uint16_t(tm.tm_sec),
         uint16_t(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000)};
}

// Sleeps until `us` microseconds from now on the monotonic clock (the native
// renderer's high-resolution waitable timers on Windows).
// Linux keeps the absolute clock_nanosleep the frame pacing was tuned with;
// elsewhere (macOS, no TIMER_ABSTIME) sleep_until on the same steady clock.
inline void PreciseSleepMicroseconds(uint64_t us) {
#if defined(__linux__)
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  ts.tv_sec += static_cast<time_t>(us / 1000000);
  ts.tv_nsec += static_cast<long>((us % 1000000) * 1000);
  if (ts.tv_nsec >= 1000000000L) {
    ts.tv_nsec -= 1000000000L;
    ++ts.tv_sec;
  }
  while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr) == EINTR) {
  }
#else
  std::this_thread::sleep_until(std::chrono::steady_clock::now() + std::chrono::microseconds(us));
#endif
}

namespace ge { bool TestKeyDown(int vk); }  // ge_hooks.cpp
inline short GeKeyState(int vk) { return ge::TestKeyDown(vk) ? short(0x8000) : GetAsyncKeyState(vk); }  // SDL reports the buttons by meaning
#endif  // _WIN32
