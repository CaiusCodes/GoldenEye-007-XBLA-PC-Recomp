// ge - native PC settings pages inside the game's own Help & Options menu.
//
// Help & Options (menu 33) normally lists five rows from a table of text ids at
// 0x8272C344. We give it twelve:
//   How to Play | Controls | Display | Graphics | Audio | Gameplay |
//   Speedrun | LAN Play | Check for Updates | Run Setup Again | Credits | Done
// (Run Setup Again only where there is a launcher to open), and Controls shows a
// second list on the same menu:
//   Keyboard & Mouse | Gamepad Controls | Gamepad Sticks | Done
// The PC rows open the game's Other Settings page (menu 35) with a page
// flag set; while the flag is set, the Other Settings draw and update
// functions are skipped and our own rows are drawn with the game's own text,
// highlight and sound routines, and driven by the game's menu cursor and
// buttons, so the pages look and behave like the rest of the menus.
// Audio and Gameplay are both the game's own Other Settings page: Audio shows
// only its two volume bars, Gameplay only the rows below them (see "Other
// Settings" further down). Gamepad Controls is the game's Gamepad Settings page.
//
// New text uses ids 0xF000 and up, answered by a hook on the game's string
// lookup (sub_82136AD8) from UTF-16 strings kept in guest memory.

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "ge_mp_players.h"
#include "ge_coop.h"  // the co-op lobby choice (ReadLobbyChoice)
#include "ge_gpu_detect.h"
#include "ge_speedrun.h"
#include "ge_init.h"  // PPCRegister/PPCContext + generated function decls

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/virtual_key.h>
#include <rex/kernel/xam/ge_online_control.h>
#include <rex/system/xam/user_profile.h>

#include <filesystem>

#include <rex/filesystem.h>  // GetExecutableFolder

#if defined(__APPLE__)
#include <sys/sysctl.h>  // the log header's system details
#elif defined(__linux__)
#include <sys/utsname.h>  // the log header's system details
#include <unistd.h>
#include <fstream>
#endif

#include "ge_win32_compat.h"  // <windows.h>, or its SDL3 stand-in elsewhere

#include <atomic>
#include <mutex>

#include "ge_lan_adapters.h"  // LAN Play's LAN Address
#include "ge_texture_packs.h"
#if defined(_WIN32)
#include "ge_update_cleanup.h"
#include "ge_update.h"      // Check for Updates (WinHTTP; the launcher exe installs)
#else
#include "ge_update_posix.h"  // Check for Updates (ge_update.py; GoldenEye 007.sh installs)
#endif
#include "ge_version_rc.h"  // GE_VERSION_STR, from VERSION

namespace ge {
bool RunningUnderWine();   // ge_native_gpu.cpp
bool NativeUsesVulkan();   // ge_native_gpu.cpp: the native renderer's API this run
double NativeDisplayRefreshHz();  // ge_native_gpu.cpp: the game window's screen's refresh rate
void SetRebindCapturing(bool v);  // ge_hooks.cpp: swallow pad input while capturing
std::string TakeWheelNotch();      // ge_hooks.cpp: "WheelUp"/"WheelDown" since last call
void ApplyPlayerName(const std::string& name);  // ge_hooks.cpp
void ApplyUpscaling();                          // below
std::wstring LauncherPath();                    // ge_hooks.cpp
void CleanUpAfterUpdate();
void RunSetupAgain();                           // ge_hooks.cpp
void PersistSettings();                         // below: asks for a save
void FinishSaving();                            // below: waits for it
uint32_t CapturePadButtons();                   // ge_hooks.cpp
bool GameKeysHaveFocus();                       // ge_hooks.cpp
}

namespace {

// ---------------------------------------------------------------- memory ---
inline void getcb(PPCContext*& ctx, uint8_t*& base) {
  ctx = rex::runtime::ThreadState::Get()->context();
  base = rex::system::kernel_state()->memory()->virtual_membase();
}
inline uint32_t LD32(uint8_t* b, uint32_t ga) {
  uint32_t v; std::memcpy(&v, b + ga, 4); return __builtin_bswap32(v);
}
inline uint16_t LD16(uint8_t* b, uint32_t ga) {
  uint16_t v; std::memcpy(&v, b + ga, 2); return __builtin_bswap16(v);
}
inline void ST16(uint8_t* b, uint32_t ga, uint16_t val) {
  uint16_t v = __builtin_bswap16(val); std::memcpy(b + ga, &v, 2);
}
inline void ST32(uint8_t* b, uint32_t ga, uint32_t val) {
  uint32_t v = __builtin_bswap32(val); std::memcpy(b + ga, &v, 4);
}
inline float LDF32(uint8_t* b, uint32_t ga) {
  uint32_t v; std::memcpy(&v, b + ga, 4); v = __builtin_bswap32(v);
  float f; std::memcpy(&f, &v, 4); return f;
}
inline void STF32(uint8_t* b, uint32_t ga, float f) {
  uint32_t v; std::memcpy(&v, &f, 4); v = __builtin_bswap32(v); std::memcpy(b + ga, &v, 4);
}

// Game addresses (see the header comment).
constexpr uint32_t kHelpTable = 0x8272C344;     // 5 text ids (original)
constexpr uint32_t kHelpY0 = 0x8272C35C;        // first row y (float)
constexpr uint32_t kHelpSpacing = 0x8272C360;   // row spacing (float)
constexpr uint32_t kCursorX = 0x8272B37C;       // menu cursor (floats)
constexpr uint32_t kCursorY = 0x8272B380;
constexpr uint32_t kCtrlIndex = 0x82F61070;     // controller driving the menus
constexpr uint32_t kFontPtr = 0x830884BC;       // menu font
constexpr uint32_t kTextScale = 0x820019B4;     // f24 in the Other Settings draw
constexpr uint32_t kHighlightPad = 0x82000BF4;  // f25 in the Other Settings draw
constexpr uint32_t kSoundArg3 = 0x83064DE0;
constexpr uint32_t kSoundArg6 = 0x83064DE8;
constexpr uint32_t kSelectMask = 0xA000;        // "select" as the menus test it
constexpr uint32_t kBackMask = 0x4000;
constexpr uint32_t kStartMask = 0x1000;      // Start (Enter on the keyboard)

// -------------------------------------------------------- custom strings ---
constexpr uint32_t kCustomBase = 0xF000;
constexpr uint32_t kCustomCount = 256;
constexpr uint32_t kCustomChars = 64;
uint32_t g_string_block = 0;  // guest address of kCustomCount * kCustomChars UTF-16 chars
uint32_t g_help_table = 0;    // guest address of our Help & Options table (HelpRows() ids)
std::vector<std::string> g_custom_text(kCustomCount);

bool EnsureGuestBlocks(uint8_t* base) {
  if (g_string_block) return true;
  auto* mem = rex::system::kernel_state()->memory();
  g_string_block = mem->SystemHeapAlloc(kCustomCount * kCustomChars * 2);
  g_help_table = mem->SystemHeapAlloc(16 * 4);  // Help & Options rows (twelve at most)
  if (!g_string_block || !g_help_table) return false;
  std::memset(base + g_string_block, 0, kCustomCount * kCustomChars * 2);
  return true;
}

void SetCustomText(uint8_t* base, uint32_t id, const std::string& text) {
  const uint32_t slot = id - kCustomBase;
  if (slot >= kCustomCount || g_custom_text[slot] == text) return;
  g_custom_text[slot] = text;
  const uint32_t at = g_string_block + slot * kCustomChars * 2;
  const size_t n = std::min<size_t>(text.size(), kCustomChars - 1);
  for (size_t i = 0; i < n; ++i) {
    base[at + i * 2] = 0;
    base[at + i * 2 + 1] = static_cast<uint8_t>(text[i]);
  }
  base[at + n * 2] = 0;
  base[at + n * 2 + 1] = 0;
}

// Fixed text ids.
enum : uint32_t {
  kTxtGamepad = kCustomBase,
  kTxtKeyboard,
  kTxtDisplay,
  kTxtOnline,
  kTxtRefresh,
  kTxtVersion,
  kTxtUpdates,
  kTxtGamepadLook,
  kTxtAudio,
  kTxtLevelTitles,  // three: Dam, Frigate, Depot
  kTxtControls = kTxtLevelTitles + 3,
  kTxtGameplay,
  kTxtSetup,
  kTxtHoldCrouch,
  kTxtGraphics,
  kTxtSpeedrun,
  kTxtFirstDynamic = kCustomBase + 18,  // page labels and values, rewritten per frame
};

// ------------------------------------------------------------ callbacks ---
std::function<void(bool)> g_request_fullscreen;
std::function<void()> g_persist;  // asks for a save (SetNativeMenuCallbacks)
std::function<void()> g_save_now;
// Never destroyed: the saving thread still waits on them when the program ends.
std::mutex& g_save_mutex = *new std::mutex;  // for the lines below
std::condition_variable& g_save_wake = *new std::condition_variable;
std::condition_variable& g_save_done = *new std::condition_variable;
bool g_save_wanted = false, g_saving = false;
std::function<void()> g_restart;
std::function<void(int, int)> g_window_size;

// ---------------------------------------------------------------- pages ---
enum class Page { None, Keyboard, Display, PostFx, Online, Bindings1, Bindings2, Update, Gamepad, Graphics, TexturePacks,
                  Setup, Crosshair, Speedrun, SpeedrunBests, SpeedrunRuns, SpeedrunSplits, SpeedrunRecent, SpeedrunReset };
Page g_page = Page::None;
int g_speedrun_difficulty = 0;  // the Best Times page
int g_speedrun_first = 0;       // its first mission
bool g_speedrun_reset_failed = false;
bool g_leave_page = false;  // a Done row asked to go back to Help & Options

enum class RowKind { Toggle, Choice, Slider, Action, Text, Key, Label };

struct Choice {
  const char* label;
  const char* value;
};

struct Row {
  RowKind kind;
  std::string label;
  const char* cvar = nullptr;
  std::vector<Choice> choices;          // Choice
  float min = 0, max = 1, step = 0.1f;  // Slider
  std::function<void()> action;         // Action; Toggle / Choice / Slider: after the change
  std::function<std::string()> value;   // Label / custom value text
  int max_len = 15;                     // Text
  bool off = false;                     // does nothing now: drawn faint, not selectable
  float bar = -1;                       // Label: a progress bar this full (0..1) in place of the text
};

std::string GetS(const char* cvar) { return rex::cvar::GetFlagByName(cvar); }
bool GetB(const char* cvar) { return GetS(cvar) == "true"; }
// Frame Rate asks for more pictures than the screen refreshes: Unlimited, or a rate over the refresh
// rate (a 144 on a 143.9 Hz screen is not: within 3%).
bool FrameRateAboveScreen() {
  const int v = std::atoi(GetS("ge_frame_rate").c_str());
  return v == 0 || (v > 60 && v > ge::NativeDisplayRefreshHz() * 1.03);
}
// Online settings apply without a restart: the name goes straight to the
// profile, and the online client reconnects with the new server on next use.
std::function<void()> g_upscaling_changed;  // reloads the presenter's effect (UI thread)
void ApplyLive(const char* cvar, const std::string& v) {
  if (std::strcmp(cvar, "ge_upscaling") == 0) {
    ge::ApplyUpscaling();
    if (g_upscaling_changed) g_upscaling_changed();
  } else if (std::strcmp(cvar, "ge_username") == 0) {
    ge::ApplyPlayerName(v);
  } else if (std::strncmp(cvar, "ge_online_", 10) == 0) {
    rex::kernel::xam::GeOnlineReconnect();
  }
}
void SetS(const char* cvar, const std::string& v) {
  rex::cvar::SetFlagByName(cvar, v);
  ApplyLive(cvar, v);
  if (g_persist) g_persist();
}
float GetF(const char* cvar) { return static_cast<float>(std::atof(GetS(cvar).c_str())); }

// Render Scale (see ge::ApplyRenderScale below).
float g_render_scale_active = 0;  // the scale this run uses (0 = not set yet)
ge::GpuForScale g_scale_gpu;      // read once at start
// 1x unless the player chose 1.5x, 2x or 3x ("auto" from an older ge.toml is 1x).
float DesiredRenderScale() {
  const std::string v = GetS("ge_render_scale");
  return v == "1.5" ? 1.5f : v == "2" ? 2.0f : v == "3" ? 3.0f : 1.0f;
}
// "1", "1.5", "2", "3": the ge_render_scale value and the row's text.
std::string RenderScaleText(float scale) {
  return scale == 1.5f ? "1.5" : std::to_string(static_cast<int>(scale));
}

// Window sizes for the Resolution row, each with its Screen Ratio shape. The
// row offers only the sizes of the chosen Screen Ratio, so the window and the
// picture keep the same shape.
struct WindowSize {
  int w, h;
  const char* ratio;
};
constexpr WindowSize kWindowSizes[] = {
    {1024, 768, "4:3"},   {1440, 1080, "4:3"},  {1280, 720, "16:9"},
    {1600, 900, "16:9"},  {1920, 1080, "16:9"}, {2560, 1440, "16:9"},
    {3840, 2160, "16:9"}, {2560, 1080, "21:9"}, {3440, 1440, "21:9"},
    {3840, 1080, "32:9"}, {5120, 1440, "32:9"}};
// The Screen Ratio in use: the chosen one, or for "auto" (the default, and
// older ge.toml files) the shape of the window, or of the screen in
// fullscreen, by the same rule as ge_screen_ratio_tick. The Display page offers
// only 4:3, 16:9, 21:9 and 32:9, starting from this one.
std::string EffectiveScreenRatio() {
  const std::string chosen = GetS("ge_screen_ratio");
  if (chosen != "auto") return chosen;
  int w = std::atoi(GetS("ge_window_width").c_str());
  int h = std::atoi(GetS("ge_window_height").c_str());
  if (GetB("fullscreen")) {
#if defined(_WIN32)
    MONITORINFO mi{sizeof(mi)};
    HMONITOR mon = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    if (mon && GetMonitorInfoW(mon, &mi)) {
      w = mi.rcMonitor.right - mi.rcMonitor.left;
      h = mi.rcMonitor.bottom - mi.rcMonitor.top;
    }
#else
    SDL_Rect r{};
    HWND win = GetForegroundWindow();
    const SDL_DisplayID display = win ? SDL_GetDisplayForWindow(win) : SDL_GetPrimaryDisplay();
    if (display && SDL_GetDisplayBounds(display, &r)) {
      w = r.w;
      h = r.h;
    }
#endif
  }
  if (w <= 0 || h <= 0) return "16:9";
  const float aspect = static_cast<float>(w) / static_cast<float>(h);
  return aspect < 1.55f ? "4:3" : aspect < 2.2f ? "16:9" : aspect < 2.9f ? "21:9" : "32:9";
}

// Every size of the shape, whether or not it fits on this screen: a size bigger
// than the screen is the player's choice (Windows then trims the window to it).
std::vector<WindowSize> OfferedWindowSizes(const std::string& ratio) {
  std::vector<WindowSize> shape;
  for (const WindowSize& s : kWindowSizes)
    if (ratio == "auto" || ratio == s.ratio) shape.push_back(s);
  return shape;
}void SetWindowSize(const WindowSize& s) {
  rex::cvar::SetFlagByName("ge_window_width", std::to_string(s.w));
  rex::cvar::SetFlagByName("ge_window_height", std::to_string(s.h));
  if (g_persist) g_persist();
  if (g_window_size) g_window_size(s.w, s.h);
}
// The renderer this run started with: -1 not known yet, 0 classic, 1 native.
int g_renderer_active = -1;
// Leaving the Graphics page with a different Render Scale: save and restart now
// (the emulated GPU reads the scale only when it starts).
void RestartIfRenderScaleChanged() {
  if (g_render_scale_active && DesiredRenderScale() != g_render_scale_active && g_restart) {
    g_restart();
  }
}

// ----------------------------------------------- LAN Play: LAN Address ---
// LAN Address picks net_address: Automatic ("") or one of this PC's networks.
// The LAN code reads net_address once, so leaving the page with a different
// choice restarts the game, as Render Scale does.
std::string g_net_address_at_start;
bool g_net_address_captured = false;
std::vector<ge::LanAdapter> g_lan_adapters;
std::chrono::steady_clock::time_point g_lan_adapters_at{};

const std::vector<ge::LanAdapter>& LanAdapters() {
  const auto now = std::chrono::steady_clock::now();
  if (g_lan_adapters_at == std::chrono::steady_clock::time_point{} ||
      now - g_lan_adapters_at > std::chrono::seconds(3)) {
    g_lan_adapters = ge::ListLanAdapters();
    g_lan_adapters_at = now;
  }
  return g_lan_adapters;
}

void CaptureNetAddressAtStart() {
  if (g_net_address_captured) return;
  g_net_address_captured = true;
  g_net_address_at_start = GetS("net_address");
}

// The menu font is wide: long adapter names are cut so the value stays clear
// of the crest picture.
std::string ShortName(std::string name) {
  constexpr size_t kMax = 13;
  if (name.size() > kMax) name = name.substr(0, kMax - 1) + ".";
  return name;
}

std::string LanAddressText() {
  const std::string cur = GetS("net_address");
  if (cur.empty()) return "Automatic";
  for (const auto& a : LanAdapters())
    if (ge::FormatIPv4(a.address) == cur) return ShortName(a.name.empty() ? cur : a.name);
  return cur;  // a network that is not connected now, or 127.x for tests
}

void CycleLanAddress() {
  const std::string cur = GetS("net_address");
  std::vector<std::string> values{""};
  for (const auto& a : LanAdapters()) values.push_back(ge::FormatIPv4(a.address));
  size_t idx = values.size();  // not in the list: next is Automatic
  for (size_t i = 0; i < values.size(); ++i)
    if (values[i] == cur) idx = i;
  SetS("net_address", values[(idx + 1) % values.size()]);
}

std::string AddressInUseText() {
  // After a change the new address applies once the game restarts (on Done).
  if (g_net_address_captured && GetS("net_address") != g_net_address_at_start)
    return "after restart";
  return ge::FormatIPv4(rex::kernel::xam::GeLanAddressInUse());
}

void RestartIfNetAddressChanged() {
  if (g_net_address_captured && GetS("net_address") != g_net_address_at_start && g_restart) {
    g_restart();
  }
}

std::vector<Row> BuildPage(Page page);
// Display's Screen Letterbox row: the game's own option, read and changed by its own
// functions in UpdatePage / DrawPage, where the guest registers are at hand.
bool g_cycle_letterbox = false;
std::string g_letterbox_text;
void ReadLetterbox(PPCContext& ctx, uint8_t* base);
void CycleName(int dir);  // the player card's name list (below)
int g_name_arrow = 0;     // LAN Play's Player Name arrow pointed at: -1, 1, 0 none


// Editing state.
const char* g_capture_cvar = nullptr;  // key capture or text entry target
bool g_capture_text = false;
int g_capture_max = 15;
std::string g_text_buffer;
bool g_capture_armed = false;  // all keys released since capture began
int g_slider_row = -1;         // slider being dragged
int g_hover = -1;

// Layout (menu units, as the game's own pages).
constexpr float kLabelX = 70.0f;
constexpr float kValueX = 245.0f;
constexpr float kRowY0 = 88.0f;
constexpr float kRowSpacing = 24.0f;
constexpr int kRowsAtFullSpacing = 10;  // more rows are drawn closer, so the last stays on screen
constexpr float kSliderW = 60.0f;  // short enough for the value to fit the 4:3 page
constexpr float kSliderH = 12.0f;
constexpr float kBarW = kValueX + kSliderW - kLabelX;  // a progress bar, from the labels to where the sliders end

// LAN Play's Player Name row: "<" and ">" either side of the name step
// through the same name list as the player card. The ">" stays where a
// 15-character name ends, so it does not move as names change length.
// Menu units, as the page's rows.
constexpr float kNameArrowLeftX = kValueX - 18.0f;
constexpr float kNameArrowRightX = kValueX + 112.0f;
int NameArrowAt(uint8_t* base) {
  const float cx = LDF32(base, kCursorX);
  if (cx >= kNameArrowLeftX - 4.0f && cx < kValueX - 3.0f) return -1;
  if (cx >= kNameArrowRightX - 4.0f && cx <= kNameArrowRightX + 16.0f) return 1;
  return 0;
}
constexpr float kVersionX = 42.0f;   // main menu version label (menu space 440x330)
constexpr float kVersionY = 309.0f;
constexpr uint32_t kVersionAlpha = 105;  // black at this opacity over the paper
constexpr float kVersionScale = 0.85f;  // of the menu font's size
constexpr uint32_t kBackdropColor = 0x2B2117FFu;  // RGBA, the desk behind the folder
constexpr uint32_t kBackdropKey = 0x100010FFu;    // RGBA 16,0,16: the renderer's picture key

// Bind names as a PC player reads them ("RMB,Control" -> "Right Click, Ctrl").
std::string KeyText(const char* cvar) {
  const std::string v = GetS(cvar);
  std::string out;
  size_t start = 0;
  while (start <= v.size()) {
    const size_t comma = v.find(',', start);
    std::string one = v.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    while (!one.empty() && one.front() == ' ') one.erase(one.begin());
    while (!one.empty() && one.back() == ' ') one.pop_back();
    if (one == "LMB") one = "Left Click";
    else if (one == "RMB") one = "Right Click";
    else if (one == "MMB") one = "Middle Click";
    else if (one == "Mouse4") one = "Mouse 4";
    else if (one == "Mouse5") one = "Mouse 5";
    else if (one == "Control") one = "Ctrl";
    else if (one == "WheelUp") one = "Wheel Up";
    else if (one == "WheelDown") one = "Wheel Down";
    if (!one.empty()) out += (out.empty() ? "" : ", ") + one;
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return out.empty() ? "(none)" : out;
}

// Every key on the Key Bindings pages (the watch's page shows the same ones).
constexpr const char* kKeyCvars[] = {"ge_key_mv_up", "ge_key_mv_down", "ge_key_mv_left",     "ge_key_mv_right",
                                     "ge_key_rt",    "ge_key_lt",      "ge_key_start",       "ge_key_back",
                                     "ge_key_a",     "ge_key_b",       "ge_key_x",           "ge_key_y",
                                     "ge_key_lb",    "ge_key_rb",      "ge_key_weapon_back", "ge_key_l3"};
bool KeysAreDefault() {
  for (const char* name : kKeyCvars)
    if (rex::cvar::HasNonDefaultValue(name)) return false;
  return true;
}
void ResetKeys() {
  for (const char* name : kKeyCvars) rex::cvar::ResetToDefault(name);
  if (g_persist) g_persist();
}

void BindingRows(std::vector<Row>& rows, std::initializer_list<std::pair<const char*, const char*>> list) {
  for (const auto& b : list) {
    Row r{RowKind::Key, b.first, b.second};
    rows.push_back(r);
  }
}

void AddChoice(std::vector<Row>& rows, const char* label, const char* cvar,
               std::vector<Choice> choices) {
  Row r{RowKind::Choice, label, cvar};
  r.choices = std::move(choices);
  rows.push_back(r);
}

void AddSlider(std::vector<Row>& rows, const char* label, const char* cvar, float mn, float mx,
               float step) {
  Row r{RowKind::Slider, label, cvar};
  r.min = mn;
  r.max = mx;
  r.step = step;
  rows.push_back(r);
}

void AddAction(std::vector<Row>& rows, const char* label, std::function<void()> fn,
               std::function<std::string()> value = nullptr) {
  Row r{RowKind::Action, label};
  r.action = std::move(fn);
  r.value = std::move(value);
  rows.push_back(r);
}

// ---------------------------------------------------- Check for Updates ---
// Help & Options > Check for Updates opens Page::Update, and only then is
// GitHub asked (on a worker thread, src/ge_update.h) whether a newer release
// exists; nothing is checked at start or in the background. "Update Now"
// (front end only, never in a LAN / online game) starts the launcher with
// --update and ends the game; the launcher downloads, verifies and installs
// the release and offers Play. Under RecompLauncher (RECOMPLAUNCHER=1), which
// installs every release itself, nothing is checked and the page says so.
enum class UpdateState { Idle, Checking, UpToDate, Failed, NoLauncher, Available, Blocked, RecompLauncher };
struct UpdateStatus {
  UpdateState state = UpdateState::Idle;
  std::string latest, error;  // the latest release's version; why a check failed
  uint64_t size = 0;          // its ZIP's size in bytes (0 unknown)
};
std::mutex g_update_mutex;
UpdateStatus g_update;
uint32_t g_update_check = 0;  // which check the worker's answer belongs to

UpdateStatus CurrentUpdate() {
  std::lock_guard<std::mutex> lock(g_update_mutex);
  return g_update;
}

void StartUpdateCheck() {
  uint32_t check;
  {
    std::lock_guard<std::mutex> lock(g_update_mutex);
    g_update = UpdateStatus{};
    const char* recomplauncher = std::getenv("RECOMPLAUNCHER");
    if (recomplauncher && std::strcmp(recomplauncher, "1") == 0)
      g_update.state = UpdateState::RecompLauncher;
    else
#if defined(_WIN32)
      g_update.state = ge::LauncherPath().empty() ? UpdateState::NoLauncher : UpdateState::Checking;
#else
      g_update.state = ge::update_posix::UpdaterScript().empty() ? UpdateState::NoLauncher : UpdateState::Checking;
#endif
    if (g_update.state != UpdateState::Checking) return;
    check = ++g_update_check;
  }
#if defined(_WIN32)
  REXLOG_INFO("[update] asking {} for the latest release", ge::update::Narrow(ge::update::ApiUrl()));
  std::thread([check] {
    ge::update::Release release;
    std::string error;
    const int newer = ge::update::CheckForNewer(release, ge::update::Agent(GE_VERSION_STR), GE_VERSION_STR, error);
    std::lock_guard<std::mutex> lock(g_update_mutex);
    if (check != g_update_check || g_update.state != UpdateState::Checking) return;  // left meanwhile
    g_update.latest = release.version;
    g_update.size = release.zip_size;
    g_update.error = error;
    g_update.state = newer > 0 ? UpdateState::Available : newer == 0 ? UpdateState::UpToDate : UpdateState::Failed;
    REXLOG_INFO("[update] latest release {} (this copy {}): {}", release.version.empty() ? "?" : release.version,
                GE_VERSION_STR, newer > 0 ? "newer" : newer == 0 ? "not newer" : error);
  }).detach();
#else
  REXLOG_INFO("[update] asking GitHub for the latest release (ge_update.py)");
  std::thread([check] {
    std::string latest, error;
    uint64_t size = 0;
    const int newer = ge::update_posix::CheckForNewer(GE_VERSION_STR, latest, size, error);
    std::lock_guard<std::mutex> lock(g_update_mutex);
    if (check != g_update_check || g_update.state != UpdateState::Checking) return;  // left meanwhile
    g_update.latest = latest;
    g_update.size = size;
    g_update.error = error;
    g_update.state = newer > 0 ? UpdateState::Available : newer == 0 ? UpdateState::UpToDate : UpdateState::Failed;
    REXLOG_INFO("[update] latest release {} (this copy {}): {}", latest.empty() ? "?" : latest, GE_VERSION_STR,
                newer > 0 ? "newer" : newer == 0 ? "not newer" : error);
  }).detach();
#endif
}

// Back to Help & Options, where Check for Updates is.
void LeaveUpdatePage() {
  {
    std::lock_guard<std::mutex> lock(g_update_mutex);
    g_update.state = UpdateState::Idle;
  }
  g_leave_page = true;
}

// Restarting is safe on the front end only, and never in a LAN / online game.
bool UpdateIsSafeNow() {
  auto* ks = rex::system::kernel_state();
  if (!ks || !ks->memory()) return false;
  uint8_t* base = ks->memory()->virtual_membase();
  return LD32(base, 0x82423E00u) == 90u && !rex::kernel::xam::GeNetworkGameActive();
}

}  // namespace

// At start, after an update: its leftovers go once the update window has closed.
void ge::CleanUpAfterUpdate() {
#if defined(_WIN32)
  const std::filesystem::path root = std::filesystem::path(ge::LauncherPath()).parent_path();
  if (root.empty() || update::FinishUpdate(root)) return;
  std::thread([root] {
    for (int i = 0; i < 60; ++i) {
      Sleep(1000);
      if (!update::FinishUpdate(root)) continue;
      REXLOG_INFO("[update] cleared up after the update");
      return;
    }
  }).detach();
#endif
}

namespace {
// Opens the launcher's update window and ends the game (settings saved first).
void StartUpdater() {
  if (!UpdateIsSafeNow()) {
    std::lock_guard<std::mutex> lock(g_update_mutex);
    g_update.state = UpdateState::Blocked;
    return;
  }
#if defined(_WIN32)
  const std::wstring launcher = ge::LauncherPath();
  if (launcher.empty()) return;
  ge::PersistSettings();
  ge::FinishSaving();
  const std::wstring folder = std::filesystem::path(launcher).parent_path().wstring();
  std::wstring command = L"\"" + launcher + L"\" --update";
  STARTUPINFOW startup = {sizeof(startup)};
  PROCESS_INFORMATION process = {};
  if (!CreateProcessW(launcher.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(),
                      &startup, &process)) {
    REXLOG_ERROR("[update] could not start the launcher (error {})", GetLastError());
    std::lock_guard<std::mutex> lock(g_update_mutex);
    g_update.state = UpdateState::Failed;
    g_update.error = "the launcher (GoldenEye 007.exe) could not be started";
    return;
  }
  AllowSetForegroundWindow(process.dwProcessId);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  REXLOG_INFO("Game closing for the launcher to install an update");
  rex::FlushLogging();
  TerminateProcess(GetCurrentProcess(), 0);
#else
  const std::string script = ge::update_posix::UpdaterScript();
  if (script.empty()) return;
  ge::PersistSettings();
  ge::FinishSaving();
  if (!ge::update_posix::StartUpdate(script)) {
    REXLOG_ERROR("[update] could not start {} --update (errno {})", script, errno);
    std::lock_guard<std::mutex> lock(g_update_mutex);
    g_update.state = UpdateState::Failed;
    g_update.error = "GoldenEye 007.sh could not be started";
    return;
  }
  REXLOG_INFO("Game closing for GoldenEye 007.sh to install an update");
  rex::FlushLogging();
  _exit(0);
#endif
}

// The page's text, in lines short enough for the page (the game's own font
// and size; the text slots hold 63 characters).
constexpr size_t kUpdateLineChars = 38;
void AddTextLines(std::vector<Row>& rows, const std::string& text) {
  size_t start = 0;
  while (start < text.size()) {
    size_t end = std::min(text.size(), start + kUpdateLineChars);
    if (end < text.size()) {
      const size_t space = text.rfind(' ', end);
      if (space != std::string::npos && space > start) end = space;
    }
    rows.push_back(Row{RowKind::Label, text.substr(start, end - start)});
    start = end;
    while (start < text.size() && text[start] == ' ') ++start;
  }
}

void BuildUpdatePage(std::vector<Row>& rows) {
  const UpdateStatus s = CurrentUpdate();
  const std::string current = GE_VERSION_STR;
  rows.push_back(Row{RowKind::Label, "CHECK FOR UPDATES"});
  switch (s.state) {
    case UpdateState::Idle:
    case UpdateState::Checking:
      AddTextLines(rows, "Asking GitHub for the latest release...");
      AddAction(rows, "Cancel", [] { LeaveUpdatePage(); });
      break;
    case UpdateState::UpToDate:
      AddTextLines(rows, "GoldenEye 007 is up to date (v" + current + ").");
      AddAction(rows, "Done", [] { LeaveUpdatePage(); });
      break;
    case UpdateState::Failed:
      AddTextLines(rows, "Could not check for updates: " + s.error + ".");
      AddTextLines(rows, "Please try again later.");
      AddAction(rows, "Done", [] { LeaveUpdatePage(); });
      break;
    case UpdateState::RecompLauncher:
      AddTextLines(rows, "RecompLauncher keeps GoldenEye 007 up to date (v" + current + ").");
      AddAction(rows, "Done", [] { LeaveUpdatePage(); });
      break;
    case UpdateState::NoLauncher:
#if defined(_WIN32)
      AddTextLines(rows, "Updates work in the release folder, with GoldenEye 007.exe beside the resources folder.");
#else
      AddTextLines(rows, "Updates work in the release folder, with GoldenEye 007.sh beside the resources folder.");
#endif
      AddAction(rows, "Done", [] { LeaveUpdatePage(); });
      break;
    case UpdateState::Available: {
      AddTextLines(rows, "v" + s.latest + " is available. You have v" + current + ".");
      char size[32] = "";
      if (s.size) std::snprintf(size, sizeof(size), " (%.0f MB)", s.size / 1048576.0);
#if defined(_WIN32)
      AddTextLines(rows, std::string("The game closes, the update downloads") + size +
                             " and installs, then you can play. Saves and settings are kept.");
#else
      AddTextLines(rows, std::string("The game closes, the update downloads") + size +
                             " and installs, then the game starts again. Saves and settings are kept.");
#endif
      AddAction(rows, "Update Now", [] { StartUpdater(); });
      AddAction(rows, "Not Now", [] { LeaveUpdatePage(); });
      break;
    }
    case UpdateState::Blocked:
      AddTextLines(rows, "Updating closes the game. Quit to the main menu (and leave any network game) first, "
                         "then try again.");
      AddAction(rows, "Done", [] { LeaveUpdatePage(); });
      break;
  }
}

// Speedrun pages: the next missions, `count` at a time, then the first again.
void AddMoreMissions(std::vector<Row>& rows, int count, int all) {
  const int next = g_speedrun_first + count < all ? g_speedrun_first + count : 0;
  AddAction(rows, next ? "More Missions" : "First Missions", [next] { g_speedrun_first = next; });
}

std::string Thousands(uint32_t n) {
  std::string s = std::to_string(n);
  for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), ",");
  return s;
}

// Dump All Textures, and below it how far it is (by size, as the big ones take longest) or how
// it ended (a line that is always
// there, so the rows under it stay in place).
void AddDumpAllRows(std::vector<Row>& rows) {
  using ge::texpack::DumpAllState;
  const DumpAllState s = ge::texpack::DumpAll();
  if (s.what == DumpAllState::kRunning || s.what == DumpAllState::kStopping) {
    AddAction(rows, s.what == DumpAllState::kStopping ? "Cancelling..." : "Cancel Dumping", [] { ge::texpack::StopDumpAll(); }, [s] {
      return std::string(s.total ? "" : "Looking for textures");
    });
    Row bar{RowKind::Label, ""};
    bar.bar = std::clamp(s.part, 0.0f, 1.0f);
    bar.value = [part = bar.bar] { return std::to_string(static_cast<int>(part * 100)) + "%"; };
    rows.push_back(std::move(bar));
    return;
  }
  AddAction(rows, "Dump All Textures", [] { ge::texpack::StartDumpAll(); });
  const std::string saved = Thousands(s.saved) + (s.saved == 1 ? " texture saved" : " textures saved");
  std::string text;
  switch (s.what) {
    case DumpAllState::kDone:
      text = s.saved ? "Done: " + saved : "Done: all " + Thousands(s.total) + " were there already";
      if (s.unread) text = "Done: " + Thousands(s.saved) + " saved, " + Thousands(s.unread) + " not readable";
      break;
    case DumpAllState::kStopped: text = "Cancelled: " + saved; break;
    case DumpAllState::kFailed: text = s.problem; break;
    default: break;
  }
  rows.push_back(Row{RowKind::Label, text});
}

std::vector<Row> BuildPage(Page page) {
  std::vector<Row> rows;
  switch (page) {
    case Page::Keyboard: {
      // The two switches first; that also keeps the sliders' numbers clear of the
      // crest picture beside the first two rows.
      rows.push_back(Row{RowKind::Toggle, "Mouse Look:", "ge_mouselook_enable"});
      rows.push_back(Row{RowKind::Toggle, "Keyboard Controls:", "ge_keyboard_enable"});
      AddSlider(rows, "Mouse Sensitivity:", "ge_mouse_sens", 0.1f, 5.0f, 0.05f);
      AddSlider(rows, "Precise Aim Sensitivity:", "ge_aim_sens", 0.1f, 1.5f, 0.05f);
      rows.push_back(Row{RowKind::Toggle, "Invert Look Up/Down:", "ge_invert_y"});
      rows.push_back(Row{RowKind::Toggle, "Invert Look Left/Right:", "ge_invert_x"});
      // (Hold to Crouch, one setting for keyboard and controller, and
      // Weapon Sway, one for mouse and controller, are on Gameplay.)
      AddAction(rows, "Keys: Movement & Menus", [] { g_page = Page::Bindings1; });
      AddAction(rows, "Keys: Weapons", [] { g_page = Page::Bindings2; });
      // The way back to the keys a row can't take: the wheel pair, two keys on one
      // action, and Esc for the pause menu (Esc cancels "Press a key...").
      AddAction(
          rows, "Reset Keys:", [] { ResetKeys(); },
          [] { return std::string(KeysAreDefault() ? "Default Keys" : "Changed"); });
      AddAction(rows, "Done", [] { g_leave_page = true; });
      break;
    }
    case Page::Gamepad: {
      // Modern stick look (ge_hooks.cpp, ge_pad_look): the look stick turns the
      // camera directly, for every pad. The speed and deadzone rows only matter
      // with it on, and are faint until then. Up/down inversion stays the game's own
      // Look Up/Down option (Gamepad Controls), so each player keeps their own.
      rows.push_back(Row{RowKind::Toggle, "Modern Stick Look:", "ge_pad_modern_look"});
      // Second row: a short value, clear of the crest picture at the top right.
      AddAction(
          rows, "Response:",
          [] {
            const float c = GetF("ge_pad_look_curve");
            SetS("ge_pad_look_curve", c < 1.25f ? "1.5" : c < 1.75f ? "2" : "1");
          },
          [] {
            const float c = GetF("ge_pad_look_curve");
            return std::string(c < 1.25f ? "Linear" : c < 1.75f ? "Smooth" : "Fine Centre");
          });
      AddSlider(rows, "Look Speed:", "ge_pad_look_sens", 0.25f, 3.0f, 0.05f);
      AddSlider(rows, "Up/Down Speed:", "ge_pad_look_sens_y", 0.25f, 1.5f, 0.05f);
      AddSlider(rows, "Precise Aim Speed:", "ge_pad_aim_sens", 0.1f, 1.5f, 0.05f);
      AddSlider(rows, "Deadzone:", "ge_pad_deadzone", 0.0f, 0.5f, 0.01f);
      AddSlider(rows, "Outer Deadzone:", "ge_pad_outer_deadzone", 0.0f, 0.3f, 0.01f);
      if (!GetB("ge_pad_modern_look"))
        for (size_t i = 1; i < rows.size(); ++i) rows[i].off = true;
      // (Weapon Sway is on Gameplay, Vibration on the game's Gamepad Controls page.)
      AddAction(rows, "Done", [] { g_leave_page = true; });
      break;
    }
    case Page::Bindings1:
      BindingRows(rows, {{"Move Forward:", "ge_key_mv_up"},
                         {"Move Back:", "ge_key_mv_down"},
                         {"Move Left:", "ge_key_mv_left"},
                         {"Move Right:", "ge_key_mv_right"},
                         {"Crouch:", "ge_key_l3"},
                         {"Activate:", "ge_key_a"},
                         {"Pause:", "ge_key_start"},
                         {"Objectives / Scores:", "ge_key_back"}});
      AddAction(rows, "Done", [] { g_page = Page::Keyboard; });
      break;
    case Page::Bindings2:
      // Each key still drives its controller button (RT, LT, LB, X, Y, B, RB)
      // underneath, except Cycle Weapons Backward (ge_weapon_back).
      BindingRows(rows, {{"Fire:", "ge_key_rt"},
                         {"Aim:", "ge_key_lt"},
                         {"Precise Aim:", "ge_key_lb"},
                         {"Reload:", "ge_key_x"},
                         {"Cycle Weapons Forward:", "ge_key_y"},
                         {"Cycle Weapons Backward:", "ge_key_weapon_back"},
                         {"Cycle Gadgets:", "ge_key_b"},
                         {"Toggle Graphics:", "ge_key_rb"}});
      AddAction(rows, "Done", [] { g_page = Page::Keyboard; });
      break;
    case Page::Display: {
      // The screen and the frame rate; picture quality is on Graphics, colours have their own page.
      AddAction(
          rows, "Display Mode:",
          [] {
            const bool fs = !GetB("fullscreen");
            rex::cvar::SetFlagByName("fullscreen", fs ? "true" : "false");
            if (g_request_fullscreen) g_request_fullscreen(fs);
            if (g_persist) g_persist();
          },
          [] { return std::string(GetB("fullscreen") ? "Fullscreen" : "Windowed"); });
      // Window size in windowed mode (fullscreen always uses the display). The
      // game keeps rendering the same way; the picture is scaled to the window.
      AddAction(
          rows, "Resolution:",
          [] {
            if (GetB("fullscreen")) return;  // fullscreen always uses the screen's size
            const std::vector<WindowSize> sizes = OfferedWindowSizes(EffectiveScreenRatio());
            const int w = std::atoi(GetS("ge_window_width").c_str());
            const int h = std::atoi(GetS("ge_window_height").c_str());
            size_t next = 0;  // the first size unless the current one is offered
            for (size_t i = 0; i < sizes.size(); ++i)
              if (sizes[i].w == w && sizes[i].h == h) next = (i + 1) % sizes.size();
            SetWindowSize(sizes[next]);
          },
          [] {
            if (GetB("fullscreen")) {  // the size of the screen the game is on
#if !defined(_WIN32)
              SDL_Rect r{};
              HWND win = GetForegroundWindow();
              const SDL_DisplayID display = win ? SDL_GetDisplayForWindow(win) : SDL_GetPrimaryDisplay();
              if (display && SDL_GetDisplayBounds(display, &r))
                return std::to_string(r.w) + "x" + std::to_string(r.h);
#else
              MONITORINFO mi{sizeof(mi)};
              HMONITOR mon = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
              if (mon && GetMonitorInfoW(mon, &mi))
                return std::to_string(mi.rcMonitor.right - mi.rcMonitor.left) + "x" +
                       std::to_string(mi.rcMonitor.bottom - mi.rcMonitor.top);
#endif
              return std::string("Screen size");
            }
            return GetS("ge_window_width") + "x" + GetS("ge_window_height");
          });
      // The game's TV shape (ge_hooks.cpp): 4:3, 16:9, 21:9 or 32:9 (an "auto"
      // setting shows as the shape it follows). Choosing a shape in a window
      // also moves the window to the nearest size of that shape, so the picture
      // fills it (fullscreen keeps the screen's shape, with bars where the two
      // differ).
      AddAction(
          rows, "Screen Ratio:",
          [] {
            static const char* const kOrder[] = {"4:3", "16:9", "21:9", "32:9"};
            const std::string cur = EffectiveScreenRatio();
            int i = 0;
            for (int k = 0; k < 4; ++k)
              if (cur == kOrder[k]) i = k;
            const std::string next = kOrder[(i + 1) % 4];
            SetS("ge_screen_ratio", next);
            if (GetB("fullscreen")) return;
            const int w = std::atoi(GetS("ge_window_width").c_str());
            const int h = std::atoi(GetS("ge_window_height").c_str());
            const std::vector<WindowSize> sizes = OfferedWindowSizes(next);
            const WindowSize* best = &sizes.front();
            for (const WindowSize& s : sizes) {
              if (s.w == w && s.h == h) return;  // already this shape
              if (std::abs(s.h - h) < std::abs(best->h - h)) best = &s;
            }
            SetWindowSize(*best);
          },
          [] { return EffectiveScreenRatio(); });
      // Screen Letterbox: the game's own option (kept in the player's profile).
      AddAction(rows, "Screen Letterbox:", [] { g_cycle_letterbox = true; }, [] { return g_letterbox_text; });
      rows.push_back(Row{RowKind::Toggle, "V-Sync:", "vsync"});
      // V-Sync on holds the pictures to the screen's refresh rate, so turning it on while Frame Rate asks
      // for more (Unlimited, or a rate above the refresh rate) sets Frame Rate to Display: the two rows
      // never disagree about what runs.
      if (g_renderer_active == 1)
        rows.back().action = [] {
          SetS("ge_vsync_off_for_rate", "false");  // the player's own choice from here on
          if (GetB("vsync") && FrameRateAboveScreen()) SetS("ge_frame_rate", "1");
        };
      // No Renderer row: the classic Xenos renderer stays a ge.toml fallback
      // (gpu_native = false), read when the game starts.
      // No Field of View row (#21): ge_fov_extra never widened the picture, only
      // the game's shot maths, so off-centre shots missed the crosshair. Off for now.
      // No Frame Limit row: the game always runs at its own 60 FPS (its clock
      // is the 60 Hz vblank; a lower cap slowed the game itself down).
      // Frame Rate (ge_frame_rate, ge_native_gpu.cpp; the native renderer's, so not shown with the
      // classic one): pictures a second, still being tested. The game itself still runs at its own 60
      // frames a second (its clock, movement, AI and network play don't change); above 60 the extra
      // pictures are drawn between its frames with Frame Smoothing, everything where it was at that
      // moment. The rate picked is the rate that runs: Unlimited or a rate above the screen's refresh
      // rate turns V-Sync off (with it on the screen would show only its refresh rate; off, the extra
      // pictures can tear). Applies at once (V-Sync with Vulkan: on the next start or window resize).
      if (g_renderer_active == 1) {
        AddChoice(rows, "Frame Rate (Experimental):", "ge_frame_rate",
                  {{"60", "60"}, {"90", "90"}, {"120", "120"}, {"144", "144"}, {"240", "240"}, {"Unlimited", "0"},
                   {"Display", "1"}});
        rows.back().value = [] {
          const int v = std::atoi(GetS("ge_frame_rate").c_str());
          // Display names the screen's refresh rate, e.g. "Display (100)" (59.94 Hz shows as 60).
          if (v == 1) return "Display (" + std::to_string(std::lround(ge::NativeDisplayRefreshHz())) + ")";
          return v == 0 ? std::string("Unlimited") : v <= 60 ? std::string("60 (Default)") : std::to_string(v);
        };
        rows.back().action = [] {
          // Stepping past Unlimited to another choice puts V-Sync back on, if it
          // was this row that turned it off.
          if (FrameRateAboveScreen()) {
            if (GetB("vsync")) {
              SetS("vsync", "false");
              SetS("ge_vsync_off_for_rate", "true");
            }
          } else if (GetB("ge_vsync_off_for_rate")) {
            SetS("ge_vsync_off_for_rate", "false");
            SetS("vsync", "true");
          }
        };
      }
      // Weapon FOV (ge_hooks.cpp, ge_wide_watch_hands): the gun and hands only.
      AddChoice(rows, "Weapon FOV:", "ge_weapon_fov",
                {{"60 (Default)", "60"}, {"65", "65"}, {"70", "70"}, {"75", "75"}, {"80", "80"}});
      rows.push_back(Row{RowKind::Toggle, "Show FPS:", "ge_show_fps"});
      AddAction(rows, "Brightness & Colour", [] { g_page = Page::PostFx; });
      AddAction(rows, "Done", [] { g_leave_page = true; });
      break;
    }
    case Page::Graphics:
      // (As on LAN Play: Render Scale's value is long, so it starts below the crest picture.)
      rows.push_back(Row{RowKind::Label, "GRAPHICS"});
      rows.push_back(Row{RowKind::Label, ""});
      // No Graphics API row: Auto picks it (NVIDIA -> Direct3D 12, other GPUs
      // -> Vulkan); gpu = "d3d12" / "vulkan" in ge.toml still overrides it.
      AddAction(
          rows, "Render Scale:",
          [] {
            // 1x -> 1.5x -> 2x -> 3x -> 1x. 1.5x (1920x1080) is the native
            // renderer's; the classic one scales by whole numbers only.
            const float cur = DesiredRenderScale();
            const float next = cur >= 3.0f   ? 1.0f
                               : cur >= 2.0f ? 3.0f
                               : cur >= 1.5f || g_renderer_active != 1 ? 2.0f
                                                                        : 1.5f;
            SetS("ge_render_scale", RenderScaleText(next));
          },
          [] {
            // Any change restarts the game on Done; above 1x always says so.
            const float scale = DesiredRenderScale();
            std::string text = RenderScaleText(scale) + "x";
            if (g_render_scale_active && scale != g_render_scale_active)
              text += " - restarts";
            else if (scale > 1)
              text += " (restart)";
            return text;
          });
      // FSR (FSR 1 / CAS) or plain bilinear for stretching the Render Scale
      // picture to the window; applies at once.
      AddChoice(rows, "Upscaling:", "ge_upscaling", {{"FSR", "on"}, {"OFF", "off"}});
      // Texture Filtering: anisotropic filtering of the game's mipmapped
      // textures, applied at once. The native renderer registers the setting
      // itself (it is the classic renderer's), see ge_app.h.
      AddChoice(rows, "Texture Filtering:", "anisotropic_override",
                {{"Bilinear", "0"}, {"4x", "3"}, {"8x", "4"}, {"16x", "5"}});
      // Native renderer: the scene's MSAA, applied at once (4x by default, as the
      // Xbox 360 renders); the classic renderer's FXAA post effect does nothing there.
      if (g_renderer_active == 1) {
        AddChoice(rows, "Anti-Aliasing:", "gpu_native_msaa", {{"OFF", "1"}, {"2x", "2"}, {"4x", "4"}});
        // FXAA on top, as the classic renderer's Anti-Aliasing row (applies at once).
        AddChoice(rows, "FXAA:", "gpu_native_fxaa", {{"OFF", "none"}, {"ON", "fxaa"}, {"EXTREME", "fxaa_extreme"}});
      } else
        AddChoice(rows, "Anti-Aliasing:", "swap_post_effect",
                  {{"OFF", "none"}, {"FXAA", "fxaa"}, {"FXAA Extreme", "fxaa_extreme"}});
      AddAction(rows, "Texture Packs", [] { g_page = Page::TexturePacks; });
      AddAction(rows, "Done", [] {
        RestartIfRenderScaleChanged();
        g_leave_page = true;
      });
      break;
    case Page::TexturePacks: {
      // What Toggle Graphics switches between (ge_texture_packs.h). The values
      // start on the third row, below the crest picture.
      rows.push_back(Row{RowKind::Label, "TEXTURE PACKS"});
      rows.push_back(Row{RowKind::Label, ""});
      static constexpr const char* kSlotRows[] = {"Graphics 1:", "Graphics 2:"};
      for (int slot = 0; slot < 2; ++slot) {
        AddAction(
            rows, kSlotRows[slot],
            [slot] {
              // The packs as they are in the folder now: one just put there is found.
              const std::vector<std::string> all = ge::texpack::Choices();
              const auto at = std::find(all.begin(), all.end(), ge::texpack::Chosen(slot));
              ge::texpack::Choose(slot, at == all.end() || at + 1 == all.end() ? all.front() : *(at + 1));
            },
            [slot] {
              std::string name;
              for (const unsigned char c : ge::texpack::Chosen(slot))
                if (c < 0x80) name += static_cast<char>(c);
              if (name.size() > 20) name = name.substr(0, 18) + "...";
              const auto now = ge::texpack::Current();
              const bool own = name == "Remastered" || name == "Classic";
              return own || now->slot[slot].pack ? name : name + " (missing)";
            });
      }
      if (g_renderer_active != 1)
        AddTextLines(rows, "Packs are drawn by the new renderer only (gpu_native in ge.toml).");
      AddAction(rows, "Texture Pack Folder:", [] { ge::texpack::OpenPacksFolder(); }, [] { return std::string("Open"); });
      AddAction(
          rows, "Dump Textures:", [] { ge::texpack::SetDumping(!ge::texpack::Dumping()); },
          [] { return std::string(ge::texpack::Dumping() ? "While you play" : "Off"); });
      AddDumpAllRows(rows);
      AddAction(rows, "Dump Folder:", [] { ge::texpack::OpenDumpFolder(); }, [] { return std::string("Open"); });
      AddAction(rows, "Done", [] { g_page = Page::Graphics; });
      break;
    }
    case Page::PostFx:
      // (The heading keeps Brightness's number clear of the crest picture.)
      rows.push_back(Row{RowKind::Label, "BRIGHTNESS & COLOUR"});
      rows.push_back(Row{RowKind::Toggle, "Use These Settings:", "postfx_enabled"});
      AddSlider(rows, "Brightness:", "postfx_brightness", -1.0f, 1.0f, 0.02f);
      AddSlider(rows, "Contrast:", "postfx_contrast", 0.0f, 2.0f, 0.02f);
      AddSlider(rows, "Gamma:", "postfx_gamma", 0.3f, 3.0f, 0.02f);
      AddSlider(rows, "Saturation:", "postfx_saturation", 0.0f, 2.0f, 0.02f);
      AddSlider(rows, "Vibrance:", "postfx_vibrance", -1.0f, 1.0f, 0.02f);
      AddSlider(rows, "Temperature:", "postfx_temperature", -1.0f, 1.0f, 0.02f);
      AddSlider(rows, "Vignette:", "postfx_vignette", 0.0f, 1.0f, 0.02f);
      AddSlider(rows, "Scanlines:", "postfx_scanlines", 0.0f, 1.0f, 0.02f);
      // The sliders do nothing while that row is off, so moving one turns it on.
      for (Row& r : rows)
        if (r.kind == RowKind::Slider)
          r.action = [] {
            if (!GetB("postfx_enabled")) SetS("postfx_enabled", "true");
          };
      AddAction(rows, "Done", [] { g_page = Page::Display; });
      break;
    case Page::Crosshair: {
      // Opened from Gameplay. ge_postfx.cpp draws the crosshair and, while this page is
      // up, a sample of it below the rows (CrosshairPageOpen).
      rows.push_back(Row{RowKind::Label, "CROSSHAIR"});
      AddChoice(rows, "Shape:", "ge_crosshair", {{"Off", "off"}, {"Dot", "dot"}, {"Cross", "cross"}, {"Circle", "circle"}});
      AddChoice(rows, "Colour:", "ge_crosshair_color",
                {{"White", "white"}, {"Green", "green"}, {"Red", "red"}, {"Yellow", "yellow"}, {"Cyan", "cyan"},
                 {"Pink", "pink"}, {"Orange", "orange"}});
      AddSlider(rows, "Size:", "ge_crosshair_size", 0.5f, 3.0f, 0.1f);
      AddSlider(rows, "Thickness:", "ge_crosshair_thickness", 0.5f, 3.0f, 0.1f);
      rows.push_back(Row{RowKind::Toggle, "Dark Outline:", "ge_crosshair_outline"});
      const std::string shape = GetS("ge_crosshair");
      if (shape == "dot") rows[4].off = true;  // a dot has no lines
      if (shape == "off")
        for (size_t i = 2; i < rows.size(); ++i) rows[i].off = true;
      AddAction(rows, "Done", [] { g_page = Page::None; });  // Gameplay
      break;
    }
    case Page::Speedrun:
      // The values start on the third row, clear of the crest (as on LAN Play).
      rows.push_back(Row{RowKind::Label, "SPEEDRUN"});
      rows.push_back(Row{RowKind::Label, ""});
      AddChoice(rows, "Show:", "ge_speedrun_show", {{"Off", "off"}, {"Timer", "timer"}, {"Timer and Best", "best"}, {"Full Run", "run"}});
      AddChoice(rows, "Size:", "ge_speedrun_size", {{"Small", "small"}, {"Medium", "medium"}, {"Large", "large"}});
      if (GetS("ge_speedrun_show") == "off") rows.back().off = true;
      AddChoice(rows, "Compare Run With:", "ge_speedrun_compare", {{"Best Run", "run"}, {"Best Missions", "missions"}});
      if (GetS("ge_speedrun_show") != "run") rows.back().off = true;
      AddAction(rows, "Best Times", [] {
        g_page = Page::SpeedrunBests;
        g_speedrun_first = 0;
      });
      AddAction(rows, "Full Runs", [] { g_page = Page::SpeedrunRuns; });
      AddAction(rows, "Recent Times", [] { g_page = Page::SpeedrunRecent; });
      AddAction(rows, "Reset All Times", [] {
        g_page = Page::SpeedrunReset;
        g_speedrun_reset_failed = false;
      });
      if (!ge::speedrun::AnyTimes()) rows.back().off = true;
      AddAction(rows, "Done", [] { g_leave_page = true; });
      break;
    case Page::SpeedrunBests: {
      // Seven missions at a time, the values clear of the crest. Hundredths: ours;
      // whole seconds: the save's.
      rows.push_back(Row{RowKind::Label, GetB("ge_fast_forward_run") ? "BEST TIMES, FASTER RUN" : "BEST TIMES"});
      rows.push_back(Row{RowKind::Label, ""});
      AddAction(rows, "Difficulty:", [] { g_speedrun_difficulty = (g_speedrun_difficulty + 1) % 3; },
                [] { return std::string(ge::speedrun::DifficultyName(g_speedrun_difficulty)); });
      for (int m = g_speedrun_first; m < std::min(g_speedrun_first + 7, ge::speedrun::kMissions); ++m)
        rows.push_back(Row{RowKind::Label, ge::speedrun::MissionName(m), nullptr, {}, 0, 1, 0.1f, nullptr,
                           [m] { return ge::speedrun::BestText(m, g_speedrun_difficulty); }});
      AddMoreMissions(rows, 7, ge::speedrun::kMissions);
      AddAction(rows, "Done", [] { g_page = Page::Speedrun; });
      break;
    }
    case Page::SpeedrunRuns: {
      rows.push_back(Row{RowKind::Label, GetB("ge_fast_forward_run") ? "FULL RUNS, FASTER RUN" : "FULL RUNS"});
      rows.push_back(Row{RowKind::Label, ""});
      AddAction(rows, "Difficulty:", [] { g_speedrun_difficulty = (g_speedrun_difficulty + 1) % 3; },
                [] { return std::string(ge::speedrun::DifficultyName(g_speedrun_difficulty)); });
      const ge::speedrun::FullRun best = ge::speedrun::BestRun(g_speedrun_difficulty);
      const std::pair<const char*, std::string> lines[] = {{"Best Run:", best.total}, {"Real Time:", best.real},
                                                           {"Date:", best.when}, {"Best Missions:", best.together}};
      for (const auto& [label, value] : lines)
        rows.push_back(Row{RowKind::Label, label, nullptr, {}, 0, 1, 0.1f, nullptr, [v = value] { return v; }});
      AddAction(rows, "Best Run by Mission", [] {
        g_page = Page::SpeedrunSplits;
        g_speedrun_first = 0;
      });
      if (best.total == "-") rows.back().off = true;
      AddAction(rows, "Done", [] { g_page = Page::Speedrun; });
      break;
    }
    case Page::SpeedrunSplits:
      rows.push_back(Row{RowKind::Label, "BEST RUN BY MISSION"});
      rows.push_back(Row{RowKind::Label, ""});
      for (int m = g_speedrun_first; m < g_speedrun_first + 6; ++m)
        rows.push_back(Row{RowKind::Label, ge::speedrun::MissionName(m), nullptr, {}, 0, 1, 0.1f, nullptr,
                           [m] { return ge::speedrun::RunSplitText(m, g_speedrun_difficulty); }});
      AddMoreMissions(rows, 6, ge::speedrun::kRunMissions);
      AddAction(rows, "Done", [] { g_page = Page::SpeedrunRuns; });
      break;
    case Page::SpeedrunRecent: {
      rows.push_back(Row{RowKind::Label, "RECENT TIMES"});
      rows.push_back(Row{RowKind::Label, ""});
      const auto times = ge::speedrun::RecentTimes(7);
      if (times.empty()) AddTextLines(rows, "None yet. A mission's time is kept here when you complete it.");
      for (const auto& t : times)
        rows.push_back(Row{RowKind::Label, t.what, nullptr, {}, 0, 1, 0.1f, nullptr, [v = t.time] { return v; }});
      AddAction(rows, "Done", [] { g_page = Page::Speedrun; });
      break;
    }
    case Page::SpeedrunReset:
      rows.push_back(Row{RowKind::Label, "RESET ALL TIMES"});
      AddTextLines(rows, "Forget every best and recent time of the speedrun timer? The game's own save is not touched.");
      AddAction(rows, "Reset All Times", [] {
        g_speedrun_reset_failed = !ge::speedrun::ResetTimes();
        if (!g_speedrun_reset_failed) g_page = Page::Speedrun;
      });
      AddAction(rows, "Keep Them", [] { g_page = Page::Speedrun; });
      if (g_speedrun_reset_failed) AddTextLines(rows, "The files could not be moved, so all times are kept. Another program may be using them.");
      break;
    case Page::Online: {
      // No Online Server Play / Server Address / Server Port rows (#22): they
      // routed System Link through a relay server (GoldeneyeServer) that was
      // never published, so turning them on only broke LAN play.
      // ge_online_enable is forced off in ge_app.h OnPreSetup.
      CaptureNetAddressAtStart();
      // The values start on the third row: higher up they run into the crest
      // picture at the page's top right.
      rows.push_back(Row{RowKind::Label, "LAN PLAY"});
      rows.push_back(Row{RowKind::Label, ""});
      Row name{RowKind::Text, "Player Name:", "ge_username"};
      name.max_len = 15;
      rows.push_back(name);
      AddAction(rows, "LAN Address:", [] { CycleLanAddress(); }, [] { return LanAddressText(); });
      rows.push_back(Row{RowKind::Label, "This PC's Address:", nullptr, {}, 0, 1, 0.1f, nullptr,
                         [] { return AddressInUseText(); }});
      rows.push_back(Row{RowKind::Toggle, "Teammate Names:", "ge_coop_names"});
      AddAction(rows, "Done", [] {
        RestartIfNetAddressChanged();
        g_leave_page = true;
      });
      break;
    }
    case Page::Update:
      BuildUpdatePage(rows);
      break;
    case Page::Setup:
      // Asked first: setup is the launcher's window, so the game has to close.
      rows.push_back(Row{RowKind::Label, "RUN SETUP AGAIN"});
      AddTextLines(rows, "The game closes and setup opens. Your saves and settings are kept.");
      AddAction(rows, "Close and Run Setup", [] {
        ge::PersistSettings();
        ge::FinishSaving();
        ge::RunSetupAgain();
      });
      AddAction(rows, "Not Now", [] { g_leave_page = true; });
      break;
    case Page::None:
      break;
  }
  return rows;
}

std::string ValueText(const Row& r, int index) {
  switch (r.kind) {
    case RowKind::Toggle:
      return GetB(r.cvar) ? "ON" : "OFF";
    case RowKind::Choice: {
      if (r.value) return r.value();  // (its own text)
      const std::string cur = GetS(r.cvar);
      for (const auto& c : r.choices)
        if (cur == c.value) return c.label;
      return r.choices.empty() ? "" : r.choices.front().label;
    }
    case RowKind::Slider: {
      char buf[32];
      std::snprintf(buf, sizeof(buf), "%.2f", GetF(r.cvar));
      if (std::strcmp(r.cvar, "ge_fov_extra") == 0)
        std::snprintf(buf, sizeof(buf), "+%d", static_cast<int>(std::lround(GetF(r.cvar))));
      return buf;
    }
    case RowKind::Text:
      if (g_capture_text && g_capture_cvar == r.cvar) return g_text_buffer + "_";
      return GetS(r.cvar);
    case RowKind::Key:
      if (!g_capture_text && g_capture_cvar == r.cvar) return "Press a key...";
      return KeyText(r.cvar);
    case RowKind::Action:
    case RowKind::Label:
      return r.value ? r.value() : "";
  }
  (void)index;
  return "";
}

// --------------------------------------------------------- guest drawing ---
struct GuestFrame {
  PPCContext& ctx;
  uint64_t saved_r1;
  uint32_t sp;
  GuestFrame(PPCContext& c) : ctx(c), saved_r1(c.r1.u64) {
    sp = (c.r1.u32 - 0x600) & ~0xFu;
    ctx.r1.u64 = sp;
  }
  ~GuestFrame() { ctx.r1.u64 = saved_r1; }
};

uint32_t LookupText(PPCContext& ctx, uint8_t* base, uint32_t id) {
  ctx.r3.u64 = id;
  sub_82136AD8(ctx, base);
  return ctx.r3.u32;
}

void MeasureText(PPCContext& ctx, uint8_t* base, uint32_t sp, uint32_t str, int& w, int& h, float scale = 0.0f) {
  ctx.r3.u64 = sp + 0x100;
  ctx.r4.u64 = LD32(base, kFontPtr);
  ctx.r5.u64 = str;
  ctx.f1.f64 = scale != 0.0f ? scale : LDF32(base, kTextScale);
  ctx.r6.u64 = sp + 0x110;
  ctx.r7.u64 = sp + 0x114;
  sub_8209BD50(ctx, base);
  ctx.r3.u64 = sp + 0x100;
  sub_8209B890(ctx, base);
  w = static_cast<int32_t>(LD32(base, sp + 0x110));
  h = static_cast<int32_t>(LD32(base, sp + 0x114));
}

void DrawBox(PPCContext& ctx, uint8_t* base, uint32_t alpha, float x0, float y0, float x1,
             float y1) {
  ctx.r3.u64 = alpha;
  ctx.f1.f64 = x0;
  ctx.f2.f64 = y0;
  ctx.f3.f64 = x1;
  ctx.f4.f64 = y1;
  ctx.r8.u64 = 0;
  ctx.r9.u64 = 0;
  sub_820972F8(ctx, base);
}

void DrawText(PPCContext& ctx, uint8_t* base, uint32_t sp, uint32_t str, float x, float y,
              uint32_t alpha, float scale = 0.0f) {
  ctx.r3.u64 = sp + 0x120;
  ctx.r4.u64 = LD32(base, kFontPtr);
  ctx.r5.u64 = str;
  sub_8209BCD8(ctx, base);
  ctx.r4.u64 = ctx.r3.u64;
  ctx.r3.u64 = sp + 0x130;
  ctx.f1.f64 = x;
  ctx.f2.f64 = y;
  sub_8209BA00(ctx, base);
  ctx.r3.u64 = sp + 0x140;
  ctx.r4.u64 = sp + 0x130;
  ctx.r5.u64 = alpha;
  sub_8209BB58(ctx, base);
  if (scale > 0.0f) {
    // Like the game's own text draws: set the font's scale before drawing.
    ctx.r4.u64 = ctx.r3.u64;
    ctx.r3.u64 = sp + 0x150;
    ctx.f1.f64 = scale;
    sub_8209BBB8(ctx, base);
    ctx.r3.u64 = sp + 0x150;
    sub_8209B890(ctx, base);
  }
  for (uint32_t off : {0x140u, 0x130u, 0x120u}) {
    ctx.r3.u64 = sp + off;
    sub_8209B890(ctx, base);
  }
}

void PlaySelectSound(PPCContext& ctx, uint8_t* base) {
  ctx.r3.u64 = LD32(base, kSoundArg3);
  ctx.r4.u64 = 199;
  ctx.r5.u64 = 0;
  ctx.r6.u64 = LD32(base, kSoundArg6);
  ctx.r7.u64 = 0x820061A4;
  ctx.r8.u64 = 0;
  sub_82144920(ctx, base);
}

bool ButtonPressed(PPCContext& ctx, uint8_t* base, uint32_t mask) {
  ctx.r3.u64 = LD32(base, kCtrlIndex);
  ctx.r4.u64 = mask;
  sub_820A05B8(ctx, base);
  return ctx.r3.u32 != 0;
}

bool ButtonHeld(PPCContext& ctx, uint8_t* base, uint32_t mask) {
  ctx.r3.u64 = LD32(base, kCtrlIndex);
  ctx.r4.u64 = mask;
  sub_820A0548(ctx, base);
  return ctx.r3.u32 != 0;
}

// Row spacing of the page being shown: pages longer than ten rows squeeze
// them into the height of ten (the game's text stays its own size).
float g_row_spacing = kRowSpacing;
void SetRowCount(size_t count) {
  g_row_spacing = count > kRowsAtFullSpacing
                      ? kRowSpacing * (kRowsAtFullSpacing - 1) / static_cast<float>(count - 1)
                      : kRowSpacing;
}

float RowY(int i) { return kRowY0 + g_row_spacing * static_cast<float>(i); }

// Text drawn at row y has its middle this far below it, where the crosshair
// sits when it points at the text (measured on Other Settings: 12-14 units).
// A row is hovered over the band one row spacing tall centred there, so the
// next row only lights up once the crosshair is past the gap between them.
constexpr float kTextMiddle = 13.0f;
bool InRowBand(float cursor_y, float row_y, float spacing) {
  const float top = row_y + kTextMiddle - spacing * 0.5f;
  return cursor_y >= top && cursor_y < top + spacing;
}

// The crosshair on the folder's PREVIOUS tab, by the game's own test (Other
// Settings, sub_820F1DA8: x and y past its two constants). Its update sets the
// flag that lights the tab up; it is skipped for our pages, so they do it.
constexpr uint32_t kPrevTab = 0x82F60FA8;  // the crosshair is on the PREVIOUS tab
bool OnPreviousTab(uint8_t* base) {
  return LDF32(base, kCursorX) > LDF32(base, 0x820060E0u) && LDF32(base, kCursorY) > LDF32(base, 0x820060DCu);
}

int RowAtCursor(uint8_t* base, int count) {
  const float y = LDF32(base, kCursorY);
  for (int i = 0; i < count; ++i) {
    if (InRowBand(y, RowY(i), g_row_spacing)) return i;
  }
  return -1;
}

// ------------------------------------------------------ key/text capture ---
std::string CaptureKey() {
  std::string wheel = ge::TakeWheelNotch();
  if (!wheel.empty()) return wheel;
  // Shift/Ctrl/Alt come back as the generic keys; their L/R forms have no names.
  for (int vk = 1; vk <= 0xFE; ++vk) {
    if (GeKeyState(vk) & 0x8000) {
      std::string name = rex::ui::VirtualKeyToString(static_cast<rex::ui::VirtualKey>(vk));
      if (!name.empty()) return name;
    }
  }
  return {};
}

// Ends a capture with the controller: without a keyboard at hand there was no way
// out of "Press a key..." or of typing a name. B leaves everything as it was;
// Start (or A) keeps a typed name. Not the press that opened it: UpdateCapture
// waits until every button is up first.
constexpr uint32_t kPadStart = 0x0010, kPadBack = 0x0020, kPadA = 0x1000, kPadB = 0x2000;

bool g_capture_focused = false;  // the game had the focus since the capture began

bool AnyKeyDown() {
  for (int vk = 1; vk <= 0xFE; ++vk)
    if (GeKeyState(vk) & 0x8000) return true;
  return false;
}

void EndCapture() {
  g_capture_cvar = nullptr;
  g_capture_text = false;
  ge::SetRebindCapturing(false);
}

void UpdateCapture() {
  if (!g_capture_cvar) return;
  // The key state is the whole PC's: once the player has gone to another program,
  // what is typed there is not for this row. Ends it, everything as it was.
  if (ge::GameKeysHaveFocus()) {
    g_capture_focused = true;
  } else if (g_capture_focused) {
    EndCapture();
    g_capture_armed = false;
    return;
  }
  if (!g_capture_armed) {
    if (!AnyKeyDown() && ge::CapturePadButtons() == 0) g_capture_armed = true;
    if (!g_capture_text) ge::TakeWheelNotch();
    return;
  }
  const uint32_t pad = ge::CapturePadButtons();
  if (g_capture_text && (pad & (kPadStart | kPadA | kPadB | kPadBack))) {
    if (!(pad & (kPadB | kPadBack))) SetS(g_capture_cvar, g_text_buffer);
    EndCapture();
    g_capture_armed = false;
    return;
  }
  if (!g_capture_text) {
    if ((GeKeyState(VK_ESCAPE) & 0x8000) || (pad & (kPadStart | kPadB | kPadBack))) {  // cancels, bind unchanged
      EndCapture();
      g_capture_armed = false;
      return;
    }
    std::string key = CaptureKey();
    if (!key.empty()) {
      SetS(g_capture_cvar, key);
      EndCapture();
      g_capture_armed = false;
    }
    return;
  }
  // Text entry: letters, digits, . - _ and space; Backspace; Enter or Esc ends.
  static bool was_down[256] = {};
  for (int vk = 1; vk <= 0xFE; ++vk) {
    const bool down = (GeKeyState(vk) & 0x8000) != 0;
    const bool edge = down && !was_down[vk];
    was_down[vk] = down;
    if (!edge) continue;
    if (vk == VK_RETURN || vk == VK_ESCAPE) {
      if (vk == VK_RETURN) SetS(g_capture_cvar, g_text_buffer);
      EndCapture();
      g_capture_armed = false;
      std::memset(was_down, 0, sizeof(was_down));
      return;
    }
    if (vk == VK_BACK) {
      if (!g_text_buffer.empty()) g_text_buffer.pop_back();
      continue;
    }
    const char c = GeKeyText(vk, (GeKeyState(VK_SHIFT) & 0x8000) != 0);
    if (c && static_cast<int>(g_text_buffer.size()) < g_capture_max) g_text_buffer.push_back(c);
  }
}

void BeginCapture(const Row& r) {
  g_capture_cvar = r.cvar;
  g_capture_text = (r.kind == RowKind::Text);
  g_capture_max = r.max_len;
  g_capture_armed = false;
  g_capture_focused = ge::GameKeysHaveFocus();
  ge::TakeWheelNotch();  // drop notches from before the capture
  if (g_capture_text) g_text_buffer = GetS(r.cvar);
  ge::SetRebindCapturing(true);
}

// ------------------------------------------------------------ the page ---
constexpr uint32_t kOffAlpha = 112;  // a row that does nothing now (as the co-op rows' notes)

// The game's Screen Letterbox: its value (0..2) and texts, as its own row (6) of
// Other Settings shows them.
constexpr uint32_t kLetterboxTexts = 0x8272C500u + 6u * 16u + 4u;
void ReadLetterbox(PPCContext& ctx, uint8_t* base) {
  sub_820C30E8(ctx, base);
  const uint32_t value = std::min<uint32_t>(ctx.r3.u32, 2u);
  const uint32_t text = LookupText(ctx, base, LD32(base, kLetterboxTexts + value * 4u));
  g_letterbox_text.clear();
  for (uint32_t i = 0; text && i < 24; ++i) {
    const uint16_t c = LD16(base, text + i * 2);
    if (!c) break;
    if (c != '\n') g_letterbox_text.push_back(static_cast<char>(c));
  }
}
// As the game's row does on select (0x820F21B0).
void CycleLetterbox(PPCContext& ctx, uint8_t* base) {
  sub_820C30E8(ctx, base);
  ctx.r3.u64 = (ctx.r3.u32 + 1) % 3;
  sub_820C3158(ctx, base);
}

void DrawPage(PPCContext& ctx, uint8_t* base) {
  if (!EnsureGuestBlocks(base)) return;
  GuestFrame frame(ctx);
  if (g_page == Page::Display) ReadLetterbox(ctx, base);
  static Page last_drawn = Page::None;
  if (g_page == Page::SpeedrunBests && last_drawn != g_page) ge::speedrun::ReadSaveBests(ctx, base);
  last_drawn = g_page;
  const std::vector<Row> rows = BuildPage(g_page);
  SetRowCount(rows.size());
  const uint32_t sp = frame.sp;
  for (size_t i = 0; i < rows.size(); ++i) {
    const Row& r = rows[i];
    const uint32_t label_id = kTxtFirstDynamic + static_cast<uint32_t>(i) * 2;
    const uint32_t value_id = label_id + 1;
    SetCustomText(base, label_id, r.label);
    SetCustomText(base, value_id, ValueText(r, static_cast<int>(i)));
    const float y = RowY(static_cast<int>(i));
    const uint32_t label = LookupText(ctx, base, label_id);
    const uint32_t alpha = r.off ? kOffAlpha : 255u;
    if (static_cast<int>(i) == g_hover && r.kind != RowKind::Label && !r.off) {
      int w = 0, h = 0;
      MeasureText(ctx, base, sp, label, w, h);
      const float pad = LDF32(base, kHighlightPad);
      DrawBox(ctx, base, 50, kLabelX - pad, y - pad, kLabelX - pad + w + 4, y - pad + h + 4);
    }
    DrawText(ctx, base, sp, label, kLabelX, y, alpha);
    if (r.cvar && std::strcmp(r.cvar, "ge_username") == 0 && !(g_capture_text && g_capture_cvar == r.cvar)) {
      SetCustomText(base, kTxtFirstDynamic + 120, "<");
      SetCustomText(base, kTxtFirstDynamic + 121, ">");
      const float pad = LDF32(base, kHighlightPad);
      if (static_cast<int>(i) == g_hover && g_name_arrow) {
        const float ax = g_name_arrow < 0 ? kNameArrowLeftX : kNameArrowRightX;
        DrawBox(ctx, base, 50, ax - pad, y - pad, ax - pad + 14.0f, y - pad + 20.0f);
      }
      DrawText(ctx, base, sp, LookupText(ctx, base, kTxtFirstDynamic + 120), kNameArrowLeftX, y, 255);
      DrawText(ctx, base, sp, LookupText(ctx, base, kTxtFirstDynamic + 121), kNameArrowRightX, y, 255);
    }
    if (r.bar >= 0) {
      DrawBox(ctx, base, 60, kLabelX, y + 2, kLabelX + kBarW, y + 2 + kSliderH);
      DrawBox(ctx, base, 200, kLabelX, y + 2, kLabelX + kBarW * r.bar, y + 2 + kSliderH);
      DrawText(ctx, base, sp, LookupText(ctx, base, value_id), kLabelX + kBarW + 10, y, alpha);
    } else if (r.kind == RowKind::Slider) {
      const float t = std::clamp((GetF(r.cvar) - r.min) / (r.max - r.min), 0.0f, 1.0f);
      DrawBox(ctx, base, r.off ? 30 : 60, kValueX, y + 2, kValueX + kSliderW, y + 2 + kSliderH);
      DrawBox(ctx, base, r.off ? 80 : 200, kValueX, y + 2, kValueX + kSliderW * t, y + 2 + kSliderH);
      DrawText(ctx, base, sp, LookupText(ctx, base, value_id), kValueX + kSliderW + 10, y, alpha);
    } else {
      DrawText(ctx, base, sp, LookupText(ctx, base, value_id), kValueX, y, alpha);
    }
  }
}

void Activate(Row& r) {
  switch (r.kind) {
    case RowKind::Toggle:
      SetS(r.cvar, GetB(r.cvar) ? "false" : "true");
      if (r.action) r.action();
      break;
    case RowKind::Choice: {
      const std::string cur = GetS(r.cvar);
      size_t idx = 0;
      for (size_t i = 0; i < r.choices.size(); ++i)
        if (cur == r.choices[i].value) idx = i;
      idx = (idx + 1) % r.choices.size();
      SetS(r.cvar, r.choices[idx].value);
      if (r.action) r.action();
      break;
    }
    case RowKind::Action:
      if (r.action) r.action();
      break;
    case RowKind::Key:
    case RowKind::Text:
      BeginCapture(r);
      break;
    case RowKind::Slider:
    case RowKind::Label:
      break;
  }
}

// Returns true when the page asks to go back to Help & Options.
bool UpdatePage(PPCContext& ctx, uint8_t* base) {
  UpdateCapture();
  std::vector<Row> rows = BuildPage(g_page);
  SetRowCount(rows.size());
  if (g_capture_cvar) {  // typing: the menu waits
    ST32(base, kPrevTab, 0);
    return false;
  }
  const bool on_tab = g_slider_row < 0 && OnPreviousTab(base);  // (not while a slider is dragged past it)
  ST32(base, kPrevTab, on_tab ? 1 : 0);
  g_hover = on_tab ? -1 : RowAtCursor(base, static_cast<int>(rows.size()));
  if (g_hover >= 0 && rows[g_hover].off) g_hover = -1;

  // Sliders follow the cursor while select is held, like the game's volume bars.
  if (g_slider_row >= 0) {
    if (ButtonHeld(ctx, base, kSelectMask) && g_slider_row < static_cast<int>(rows.size())) {
      Row& r = rows[g_slider_row];
      float t = (LDF32(base, kCursorX) - kValueX) / kSliderW;
      t = std::clamp(t, 0.0f, 1.0f);
      float v = r.min + t * (r.max - r.min);
      v = std::round(v / r.step) * r.step;
      char buf[32];
      std::snprintf(buf, sizeof(buf), "%.3f", v);
      rex::cvar::SetFlagByName(r.cvar, buf);
      if (r.action) r.action();
      return false;
    }
    g_slider_row = -1;
    if (g_persist) g_persist();
  }

  if (ButtonPressed(ctx, base, kBackMask) || (on_tab && ButtonPressed(ctx, base, kSelectMask))) {
    const Page parent = g_page == Page::PostFx                                     ? Page::Display
                        : g_page == Page::TexturePacks                             ? Page::Graphics
                        : (g_page >= Page::Bindings1 && g_page <= Page::Bindings2) ? Page::Keyboard
                        : g_page == Page::SpeedrunSplits                           ? Page::SpeedrunRuns
                        : g_page >= Page::SpeedrunBests                            ? Page::Speedrun
                                                                                   : Page::None;
    PlaySelectSound(ctx, base);
    if (g_page == Page::Update) {
      LeaveUpdatePage();
      g_leave_page = false;
      return true;
    }
    if (parent != Page::None || g_page == Page::Crosshair) {  // (Crosshair: back to Gameplay)
      g_page = parent;
      return false;
    }
    if (g_page == Page::Graphics) RestartIfRenderScaleChanged();
    if (g_page == Page::Online) RestartIfNetAddressChanged();
    return true;
  }
  g_name_arrow = 0;
  if (g_hover >= 0 && rows[g_hover].cvar && std::strcmp(rows[g_hover].cvar, "ge_username") == 0) {
    g_name_arrow = NameArrowAt(base);
    int step = 0;
    if (g_name_arrow && ButtonPressed(ctx, base, kSelectMask)) step = g_name_arrow;
    if (ButtonPressed(ctx, base, 0x0202)) step = -1;  // left / right on the row
    if (ButtonPressed(ctx, base, 0x0101)) step = 1;
    if (step) {
      PlaySelectSound(ctx, base);
      CycleName(step);
      return false;
    }
  }
  // Sliders also step with left / right, so a pad can set them without
  // dragging: a twentieth of the range a press, on the slider's own steps.
  if (g_hover >= 0 && rows[g_hover].kind == RowKind::Slider) {
    const Row& r = rows[g_hover];
    const int dir = ButtonPressed(ctx, base, 0x0202) ? -1 : ButtonPressed(ctx, base, 0x0101) ? 1 : 0;
    if (dir) {
      const float step = std::max(r.step, std::round((r.max - r.min) / 20.0f / r.step) * r.step);
      float v = std::clamp(GetF(r.cvar) + dir * step, r.min, r.max);
      v = std::round(v / r.step) * r.step;
      char buf[32];
      std::snprintf(buf, sizeof(buf), "%.3f", v);
      PlaySelectSound(ctx, base);
      SetS(r.cvar, buf);
      if (r.action) r.action();
      return false;
    }
  }
  if (g_hover >= 0 && rows[g_hover].kind != RowKind::Label && ButtonPressed(ctx, base, kSelectMask)) {
    Row& r = rows[g_hover];
    PlaySelectSound(ctx, base);
    if (r.kind == RowKind::Slider) {
      g_slider_row = g_hover;
    } else {
      Activate(r);
      if (g_cycle_letterbox) {
        g_cycle_letterbox = false;
        const PPCContext saved = ctx;
        {
          GuestFrame frame(ctx);
          CycleLetterbox(ctx, base);
        }
        ctx = saved;
      }
    }
  }
  if (g_leave_page) {
    g_leave_page = false;
    return true;
  }
  return false;
}

}  // namespace

namespace ge {
void SetNativeMenuCallbacks(std::function<void(bool)> fullscreen, std::function<void()> persist,
                            std::function<void()> restart) {
  g_request_fullscreen = std::move(fullscreen);
  // The menus only ask for a save: the file is written, read back and renamed on a thread of its
  // own. A virus scanner can hold each of those for a third of a second.
  g_save_now = std::move(persist);
  g_persist = [] {
    std::lock_guard lock(g_save_mutex);
    g_save_wanted = true;
    static const bool started = [] {
      std::thread([] {
        std::unique_lock lock(g_save_mutex);
        for (;;) {
          g_save_wake.wait(lock, [] { return g_save_wanted; });
          g_save_wanted = false;
          g_saving = true;
          lock.unlock();
          if (g_save_now) g_save_now();
          lock.lock();
          g_saving = false;
          g_save_done.notify_all();
        }
      }).detach();
      return true;
    }();
    (void)started;
    g_save_wake.notify_one();
  };
  g_restart = std::move(restart);
}
void PersistSettings() {
  if (g_persist) g_persist();
}
// Before the program ends: a save that was asked for is written first (at most two seconds).
void FinishSaving() {
  std::unique_lock lock(g_save_mutex);
  g_save_done.wait_for(lock, std::chrono::seconds(2), [] { return !g_save_wanted && !g_saving; });
}
void SetActiveRenderer(bool native) { g_renderer_active = native ? 1 : 0; }
// The renderer is fixed for the run (gpu_native may change in the menu: it
// applies after the restart).
bool NativeRendererActive() { return g_renderer_active == 1; }
void SetWindowSizeHandler(std::function<void(int, int)> handler) {
  g_window_size = std::move(handler);
}
}  // namespace ge

// ================================================================ hooks ===

namespace ge { bool SetGameText(uint8_t* base, uint32_t id, const std::string& text); }

// String lookup (sub_82136AD8 entry): our ids come from guest memory.
bool ge_str_lookup(PPCRegister& r3) {
  {  // a co-op mission's end screen (ge_coop.cpp)
    uint32_t id = r3.u32;
    if (ge::coop::RemapEndText(rex::system::kernel_state()->memory()->virtual_membase(), id)) r3.u64 = id;
  }
  if (r3.u32 == 0x9D8Fu) {  // "View Layout:" on the multiplayer pages
    uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
    if (ge::SetGameText(base, 0xF0C7u, "Screen Layout:")) r3.u64 = 0xF0C7u;
  }
  const uint32_t id = r3.u32;
  if (id < kCustomBase || id >= kCustomBase + kCustomCount || !g_string_block) return false;
  r3.u64 = g_string_block + (id - kCustomBase) * kCustomChars * 2;
  return true;
}

// --- Help & Options (menu 33) ---------------------------------------------
// Two lists on the one menu: the main list, and Controls. The pages opened from
// Controls come back to this menu, and so to Controls; its Done, B or PREVIOUS
// goes to the main list, and only from there does back leave Help & Options.
namespace {
enum class HelpRow { HowTo, Controls, Display, Graphics, Audio, Gameplay, Speedrun, Lan, Update, Setup, Credits, Done,
                     Keyboard, GamepadControls, GamepadSticks };
bool g_help_controls = false;  // the Controls list is up
const std::vector<HelpRow>& HelpList() {
  static const std::vector<HelpRow> main = [] {
    std::vector<HelpRow> rows{HelpRow::HowTo, HelpRow::Controls, HelpRow::Display, HelpRow::Graphics,
                              HelpRow::Audio, HelpRow::Gameplay, HelpRow::Speedrun, HelpRow::Lan,
                              HelpRow::Update};
    if (!ge::LauncherPath().empty()) rows.push_back(HelpRow::Setup);  // no launcher: nothing to run
    rows.push_back(HelpRow::Credits);
    rows.push_back(HelpRow::Done);
    return rows;
  }();
  static const std::vector<HelpRow> controls{HelpRow::Keyboard, HelpRow::GamepadControls, HelpRow::GamepadSticks,
                                             HelpRow::Done};
  return g_help_controls ? controls : main;
}
int HelpRows() { return static_cast<int>(HelpList().size()); }
uint32_t HelpText(HelpRow row) {
  switch (row) {
    case HelpRow::HowTo: return 0x9D55;
    case HelpRow::Controls: return kTxtControls;
    case HelpRow::Display: return kTxtDisplay;
    case HelpRow::Graphics: return kTxtGraphics;
    case HelpRow::Audio: return kTxtAudio;
    case HelpRow::Gameplay: return kTxtGameplay;
    case HelpRow::Speedrun: return kTxtSpeedrun;
    case HelpRow::Lan: return kTxtOnline;
    case HelpRow::Update: return kTxtUpdates;
    case HelpRow::Setup: return kTxtSetup;
    case HelpRow::Credits: return 0x9D67;
    case HelpRow::Keyboard: return kTxtKeyboard;
    case HelpRow::GamepadControls: return kTxtGamepad;
    case HelpRow::GamepadSticks: return kTxtGamepadLook;
    case HelpRow::Done: break;
  }
  return 0x9D66;
}
// Which part of the game's Other Settings page (menu 35) is shown, while no
// page of ours is (g_page == Page::None): Audio = its two volume bars,
// Gameplay = the rows below them.
enum class OtherMode { Settings, Audio };
OtherMode g_other_mode = OtherMode::Settings;
void PrepareHelpTable(uint8_t* base) {
  if (!EnsureGuestBlocks(base)) return;
  SetCustomText(base, kTxtControls, "Controls");
  SetCustomText(base, kTxtKeyboard, "Keyboard & Mouse");
  SetCustomText(base, kTxtGamepad, "Gamepad Controls");
  SetCustomText(base, kTxtGamepadLook, "Gamepad Sticks");
  SetCustomText(base, kTxtDisplay, "Display");
  SetCustomText(base, kTxtGraphics, "Graphics");
  SetCustomText(base, kTxtAudio, "Audio");
  SetCustomText(base, kTxtGameplay, "Gameplay");
  SetCustomText(base, kTxtSpeedrun, "Speedrun");
  SetCustomText(base, kTxtOnline, "LAN Play");
  SetCustomText(base, kTxtUpdates, "Check for Updates");
  SetCustomText(base, kTxtSetup, "Run Setup Again");
  const std::vector<HelpRow>& rows = HelpList();
  for (size_t i = 0; i < rows.size(); ++i) ST32(base, g_help_table + static_cast<uint32_t>(i) * 4, HelpText(rows[i]));
  // The main list needs a tighter, higher column than the original five rows
  // (98 + 11 * 18 = 296); Controls keeps the original places.
  STF32(base, kHelpY0, g_help_controls ? 112.0f : 98.0f);
  STF32(base, kHelpSpacing, g_help_controls ? 24.0f : 18.0f);
  // Gamepad Controls (only opened from here) has a sixth row, Vibration: its
  // rows go 18 apart instead of 20, so the last stays clear of the screen's
  // bottom edge (205 + 5 * 18 = 295). Its draw and hover both read this.
  STF32(base, 0x8272C3DCu, 18.0f);
}
// Shows the other list, with nothing lit up until the crosshair has been read
// again, and the menu sound.
void ShowHelpList(PPCContext& ctx, uint8_t* base, bool controls) {
  g_help_controls = controls;
  PrepareHelpTable(base);
  const PPCContext saved = ctx;
  {
    GuestFrame frame(ctx);
    PlaySelectSound(ctx, base);
  }
  ctx = saved;
}
}  // namespace

// Draw (sub_820FDD50): after `addi r26,r11,-15548` point r26 at our table.
void ge_help_draw_table(PPCRegister& r26) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  PrepareHelpTable(base);
  if (g_help_table) r26.u64 = g_help_table;
}
// Draw loop end: after `addi r11,r26,20` make it our number of entries.
void ge_help_draw_end(PPCRegister& r11, PPCRegister& r26) {
  r11.u64 = r26.u32 + HelpRows() * 4;
}
// Update (sub_820F1248): the default row when the cursor is below the list.
void ge_help_default_row(PPCRegister& r11) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  PrepareHelpTable(base);
  r11.u64 = HelpRows() - 1;
}
// Update: the hover loop runs over all our rows (was `cmpwi r11,5`).
bool ge_help_row_loop(PPCRegister& r11) { return r11.s32 < HelpRows(); }
// Update: the chosen row (r9) is mapped onto the original handlers; the PC
// rows use the Other Settings path with our page flag set. 4 = back; more than
// 4 = nothing for the game to do.
void ge_help_route(PPCRegister& r9) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  const std::vector<HelpRow>& rows = HelpList();
  const HelpRow row = r9.u32 < rows.size() ? rows[r9.u32] : HelpRow::Done;
  constexpr uint64_t kPage = 2, kNothing = 5;
  switch (row) {
    case HelpRow::HowTo: r9.u64 = 0; break;
    case HelpRow::GamepadControls: r9.u64 = 1; break;            // the game's own page
    case HelpRow::Credits: r9.u64 = 3; break;
    case HelpRow::Done: r9.u64 = 4; break;                      // (ge_help_back)
    case HelpRow::Keyboard: g_page = Page::Keyboard; r9.u64 = kPage; break;
    case HelpRow::GamepadSticks: g_page = Page::Gamepad; r9.u64 = kPage; break;
    case HelpRow::Display: g_page = Page::Display; r9.u64 = kPage; break;
    case HelpRow::Graphics: g_page = Page::Graphics; r9.u64 = kPage; break;
    case HelpRow::Speedrun: g_page = Page::Speedrun; r9.u64 = kPage; break;
    case HelpRow::Lan: g_page = Page::Online; r9.u64 = kPage; break;
    case HelpRow::Setup: g_page = Page::Setup; r9.u64 = kPage; break;
    case HelpRow::Update:
      g_page = Page::Update;
      StartUpdateCheck();
      r9.u64 = kPage;
      break;
    case HelpRow::Audio:
    case HelpRow::Gameplay:
      g_page = Page::None;
      g_other_mode = row == HelpRow::Audio ? OtherMode::Audio : OtherMode::Settings;
      r9.u64 = kPage;
      break;
    case HelpRow::Controls:
      ShowHelpList(*ctx, base, true);
      r9.u64 = kNothing;
      break;
  }
  g_hover = -1;
  g_slider_row = -1;
}
// Update, going back (0x820F1484: B, PREVIOUS or Done): Controls goes to the
// main list; true = the game's own way out of Help & Options is skipped.
bool ge_help_back() {
  if (!g_help_controls) return false;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  ShowHelpList(*ctx, base, false);
  return true;
}

void ge_other_rows_draw();  // below

// --- Other Settings (menu 35) draw/update take our page when one is set ---
// Draw (sub_820FE1B8) after its two common calls; true = skip to its end.
// Other Settings itself skips the game's two volume bars and draws only the
// rows below them (moved up into the bars' place).
bool ge_other_draw(PPCRegister& r3) {
  (void)r3;
  if (g_page == Page::None) {
    if (g_other_mode == OtherMode::Audio) return false;
    ge_other_rows_draw();
    return true;
  }
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  DrawPage(*ctx, base);
  return true;
}
// Update (sub_820F1DA8) after `li r25,1`; true = skip to its common tail.
bool ge_other_update(PPCRegister& r25) {
  if (g_page == Page::None) return false;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  const uint64_t keep25 = r25.u64;
  const bool back = UpdatePage(*ctx, base);
  r25.u64 = keep25;
  if (back) {
    ST32(base, kPrevTab, 0);
    // As the game's own Other Settings does on B: 0x82F61014 = 1, 0x82F61018 = 7.
    ST32(base, 0x82F61014u, 1);
    ST32(base, 0x82F61018u, 7);
  }
  return true;
}

// --- Other Settings (the game's own page) -----------------------------------
// The game draws rows 0-1 (Music and Sound Effects volume bars) and rows 2-7 in
// a loop (sub_820FE1B8 from 0x820FE53C): y = 122 + 23 * row, label/value texts
// from the row table. Help & Options opens this page twice:
//   - Audio: the game's own volume bars, then five rows of ours below
//     them (the game's rows 2-7 are not drawn, and their hover and select are
//     dropped): Speakers (audio_speakers: Surround / Stereo / Mono), Bass in
//     Stereo (audio_stereo_bass) and Mute in Background (audio_mute_unfocused),
//     all in the SDK's SDL audio driver, then Custom Music (ge_custom_music) and
//     Music Folder (ge_custom_music.cpp). All live.
//   - Gameplay: the volume bars are not drawn (ge_other_draw) and the rows below
//     them move up into their place: Crosshair
//     (ge_crosshair, shown when not aiming; opens a page of its own),
//     the game's rows 2-5 (some under shorter names), Camera Bob (ge_view_bob,
//     ge_hooks.cpp), Weapon Sway (ge_gun_sway, ge_hooks.cpp), Hold to Crouch
//     (ge_hold_crouch), Faster Pause (ge_fast_pause), Faster Forward Run
//     (ge_fast_forward_run) and Skip Intro (ge_skip_intro, all ge_hooks.cpp),
//     each one setting for mouse or keyboard and controller. The game's row 6 (Screen Letterbox) is on Display, and
//     its row 7 (Screen Ratio, set from the window shape) is gone.
//     The rows are hovered by our own cursor test (ge_other_hover keeps the
//     game's hover off the volume bars), and ge_other_row_select maps a chosen
//     row back to the game's row.
namespace ge::music { void OpenFolder(); }  // ge_custom_music.cpp
// Saved, so that it still counts after a restart.
REXCVAR_DEFINE_BOOL(ge_vsync_off_for_rate, false, "Video",
                    "Set by the game: the Frame Rate row turned V-Sync off, and turns it on again with the rate");
REXCVAR_DEFINE_BOOL(ge_center_dot, false, "Controls",
                    "Older versions' Centre Dot: read once at start, then kept as ge_crosshair = \"dot\"");
namespace {
constexpr uint32_t kOtherText = 0x8272C500;   // 16 bytes a row: label id, value ids
constexpr uint32_t kOtherPos = 0x8272C580;    // label x, value x, first y, row spacing, row 0 y
constexpr uint32_t kOtherHover = 0x8272C4FC;  // hovered row (the game's, or our screen position)
constexpr int kCrosshairRow = 2;              // screen positions of our rows
constexpr int kCameraBobRow = 7;
constexpr int kWeaponSwayRow = 8;
constexpr int kHoldCrouchRow = 9;
constexpr int kFastPauseRow = 10;
constexpr int kForwardRunRow = 11;
constexpr int kSkipIntroRow = 12;
constexpr int kOtherLastRow = kSkipIntroRow;

// The game's row shown at a screen position (-1: one of ours).
int OtherGameRow(int pos) {
  if (pos > kCrosshairRow && pos < kCameraBobRow) return pos - 1;  // rows 2..5
  return -1;
}
// Rows from where Music Volume's label is (row 0), a little closer together than
// what fills the page down to the other pages' last row.
float OtherRowStep(uint8_t* base) {
  const float room = kRowY0 + kRowSpacing * (kRowsAtFullSpacing - 1) - LDF32(base, kOtherPos + 16);
  return std::min(LDF32(base, kOtherPos + 12), 0.9f * room / static_cast<float>(kOtherLastRow - 2));
}
float OtherRowY(uint8_t* base, int pos) {
  return LDF32(base, kOtherPos + 16) + OtherRowStep(base) * static_cast<float>(pos - 2);
}
// The row under the crosshair (2..kOtherLastRow), or -1 (off the rows, or on the
// PREVIOUS tab).
int OtherHoverRow(uint8_t* base) {
  if (LD32(base, kPrevTab) != 0) return -1;
  const float step = OtherRowStep(base);
  const float cy = LDF32(base, kCursorY);
  for (int pos = 2; pos <= kOtherLastRow; ++pos) {
    if (InRowBand(cy, OtherRowY(base, pos), step)) return pos;
  }
  return -1;
}

// The game's value for its row 2..5 (the getters its own draw calls).
uint32_t OtherRowValue(PPCContext& ctx, uint8_t* base, int row) {
  ctx.r3.u64 = LD32(base, 0x82F61070u);
  sub_820CA240(ctx, base);  // -> profile
  const uint64_t profile = ctx.r3.u64;
  ctx.r3.u64 = profile;
  switch (row) {
    case 2: sub_820C2E88(ctx, base); break;
    case 3: sub_820C2F20(ctx, base); break;
    case 4: sub_820C2FB8(ctx, base); break;
    case 5: sub_820C3050(ctx, base); break;
    default: return 0;
  }
  return ctx.r3.u32;
}

// The crosshair's shapes: ge_crosshair's values and their names.
constexpr const char* kCrosshairShapes[][2] = {{"off", "Off"}, {"dot", "Dot"}, {"cross", "Cross"}, {"circle", "Circle"}};
int CrosshairShape() {
  const std::string shape = GetS("ge_crosshair");
  for (int i = 1; i < 4; ++i)
    if (shape == kCrosshairShapes[i][0]) return i;
  return 0;
}

// The game's ON / OFF texts (its own toggle rows').
uint32_t OnOffText(uint8_t* base, bool on) { return LD32(base, kOtherText + 2 * 16 + 4 + (on ? 4 : 0)); }

// Audio: our rows under the volume bars (each bar is a label line and
// a bar line, so the first free row is 4 rows below Music Volume's label).
constexpr int kAudioRowCount = 5;  // Speakers, Bass in Stereo, Mute in Background, Custom Music, Music Folder
float AudioRowY(uint8_t* base, int i) {
  return LDF32(base, kOtherPos + 16) + LDF32(base, kOtherPos + 12) * static_cast<float>(4 + i);
}
// The audio row under the crosshair (0..4), or -1.
int AudioHoverRow(uint8_t* base) {
  if (LD32(base, kPrevTab) != 0) return -1;
  const float step = LDF32(base, kOtherPos + 12);
  const float cy = LDF32(base, kCursorY);
  for (int i = 0; i < kAudioRowCount; ++i) {
    if (InRowBand(cy, AudioRowY(base, i), step)) return i;
  }
  return -1;
}
int SpeakersValue() { return std::clamp(std::atoi(GetS("audio_speakers").c_str()), 0, 2); }

void DrawAudioRows(PPCContext& ctx, uint8_t* base, uint32_t sp) {
  const float label_x = LDF32(base, kOtherPos);
  const float value_x = LDF32(base, kOtherPos + 4);
  static const char* const kSpeakers[] = {"Surround", "Stereo", "Mono"};
  SetCustomText(base, kTxtFirstDynamic + 127, "Speakers:");
  SetCustomText(base, kTxtFirstDynamic + 128, kSpeakers[SpeakersValue()]);
  SetCustomText(base, kTxtFirstDynamic + 129, "Bass in Stereo:");
  SetCustomText(base, kTxtFirstDynamic + 130, "Mute in Background:");
  SetCustomText(base, kTxtFirstDynamic + 133, "Custom Music:");
  SetCustomText(base, kTxtFirstDynamic + 134, "Music Folder:");
  SetCustomText(base, kTxtFirstDynamic + 135, "Open");
  static const uint32_t kLabels[] = {127, 129, 130, 133, 134};
  const int hover_now = AudioHoverRow(base);
  for (int i = 0; i < kAudioRowCount; ++i) {
    const float y = AudioRowY(base, i);
    const uint32_t label_id = kTxtFirstDynamic + kLabels[i];
    const uint32_t value_id = i == 0   ? kTxtFirstDynamic + 128
                              : i == 1 ? OnOffText(base, GetB("audio_stereo_bass"))
                              : i == 2 ? OnOffText(base, GetB("audio_mute_unfocused"))
                              : i == 3 ? OnOffText(base, GetB("ge_custom_music"))
                                       : kTxtFirstDynamic + 135;
    const uint32_t label = LookupText(ctx, base, label_id);
    if (i == hover_now) {
      int w = 0, h = 0;
      MeasureText(ctx, base, sp, label, w, h);
      const float pad = LDF32(base, kHighlightPad);
      DrawBox(ctx, base, 50, label_x - pad, y - pad, label_x - pad + w + 4, y - pad + h + 4);
    }
    DrawText(ctx, base, sp, label, label_x, y, 255);
    DrawText(ctx, base, sp, LookupText(ctx, base, value_id), value_x, y, 255);
  }
}
}  // namespace

// Draws the Gameplay rows (from ge_other_draw), and stands in for the
// game's loop over rows 2-7 (0x820FE53C): Audio shows our audio rows
// there instead.
void ge_other_rows_draw() {
  if (g_page != Page::None) return;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (!EnsureGuestBlocks(base)) return;
  const PPCContext saved = *ctx;
  if (g_other_mode == OtherMode::Audio) {
    {
      GuestFrame frame(*ctx);
      DrawAudioRows(*ctx, base, frame.sp);
    }
    *ctx = saved;
    return;
  }
  {
    GuestFrame frame(*ctx);
    const uint32_t sp = frame.sp;
    const float label_x = LDF32(base, kOtherPos);
    const float value_x = LDF32(base, kOtherPos + 4);
    SetCustomText(base, kTxtFirstDynamic + 122, "Crosshair:");
    SetCustomText(base, kTxtFirstDynamic + 135, kCrosshairShapes[CrosshairShape()][1]);
    SetCustomText(base, kTxtFirstDynamic + 123, "Aiming Crosshair:");
    SetCustomText(base, kTxtFirstDynamic + 119, "Aiming Border:");
    SetCustomText(base, kTxtFirstDynamic + 118, "Camera Roll:");
    SetCustomText(base, kTxtFirstDynamic + 124, "Camera Bob:");
    SetCustomText(base, kTxtFirstDynamic + 125, "Weapon Sway:");
    SetCustomText(base, kTxtHoldCrouch, "Hold to Crouch:");
    SetCustomText(base, kTxtFirstDynamic + 131, "Faster Pause:");
    SetCustomText(base, kTxtFirstDynamic + 132, "Faster Forward Run:");
    SetCustomText(base, kTxtFirstDynamic + 133, "Skip Intro:");
    const int hover_now = OtherHoverRow(base);
    for (int pos = 2; pos <= kOtherLastRow; ++pos) {
      const float y = OtherRowY(base, pos);
      uint32_t label_id, value_id = 0;
      const int row = OtherGameRow(pos);
      if (pos == kCrosshairRow) {
        label_id = kTxtFirstDynamic + 122;
        value_id = CrosshairShape() == 0 ? OnOffText(base, false) : kTxtFirstDynamic + 135;
      } else if (pos == kCameraBobRow) {
        label_id = kTxtFirstDynamic + 124;
        value_id = OnOffText(base, GetB("ge_view_bob"));
      } else if (pos == kWeaponSwayRow) {
        label_id = kTxtFirstDynamic + 125;
        value_id = OnOffText(base, GetB("ge_gun_sway"));
      } else if (pos == kHoldCrouchRow) {
        label_id = kTxtHoldCrouch;
        value_id = OnOffText(base, GetB("ge_hold_crouch"));
      } else if (pos == kFastPauseRow) {
        label_id = kTxtFirstDynamic + 131;
        value_id = OnOffText(base, GetB("ge_fast_pause"));
      } else if (pos == kForwardRunRow) {
        label_id = kTxtFirstDynamic + 132;
        value_id = OnOffText(base, GetB("ge_fast_forward_run"));
      } else if (pos == kSkipIntroRow) {
        label_id = kTxtFirstDynamic + 133;
        value_id = OnOffText(base, GetB("ge_skip_intro"));
      } else {
        const uint32_t entry = kOtherText + static_cast<uint32_t>(row) * 16u;
        const uint32_t value = std::min<uint32_t>(OtherRowValue(*ctx, base, row), 2u);
        // Shorter names than the game's for its rows 2, 4 and 5 (Show Crosshair in Aim
        // Mode, Show Border in Aim Mode, Camera Roll While Walking); 3 is Show Ammo Counter.
        label_id = row == 2   ? kTxtFirstDynamic + 123
                   : row == 4 ? kTxtFirstDynamic + 119
                   : row == 5 ? kTxtFirstDynamic + 118
                              : LD32(base, entry);
        value_id = LD32(base, entry + 4 + value * 4);
      }
      const uint32_t label = LookupText(*ctx, base, label_id);
      if (pos == hover_now) {
        int w = 0, h = 0;
        MeasureText(*ctx, base, sp, label, w, h);
        const float pad = LDF32(base, kHighlightPad);
        DrawBox(*ctx, base, 50, label_x - pad, y - pad, label_x - pad + w + 4, y - pad + h + 4);
      }
      DrawText(*ctx, base, sp, label, label_x, y, 255);
      if (value_id) DrawText(*ctx, base, sp, LookupText(*ctx, base, value_id), value_x, y, 255);
    }
  }
  *ctx = saved;
}

// Update (sub_820F1DA8 at 0x820F1E3C), once the game has worked out which row
// the crosshair is on (it does while select is up) and before it reads select:
// a volume bar is dragged while select is held over row 0 or 1. Other Settings
// has no bars, so the hovered row is ours (or none); on Audio the
// game's rows 2-7 are never hovered, and our audio rows below the bars are
// hovered as rows 2-6. On the PREVIOUS tab the game keeps
// the last row it hovered (lit up); both pages hover nothing there instead.
// (While select is held the game works out neither, so a bar being dragged
// keeps its row.)
void ge_other_hover() {
  if (g_page != Page::None) return;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  const int32_t hover = static_cast<int32_t>(LD32(base, kOtherHover));
  if (g_other_mode == OtherMode::Audio) {
    const int audio = AudioHoverRow(base);
    if (audio >= 0) {
      ST32(base, kOtherHover, static_cast<uint32_t>(2 + audio));
    } else if ((hover != 0 && hover != 1) || LD32(base, kPrevTab) != 0) {
      ST32(base, kOtherHover, 0xFFFFFFFFu);
    }
    return;
  }
  const int ours = OtherHoverRow(base);
  ST32(base, kOtherHover, ours >= 0 ? static_cast<uint32_t>(ours) : 0xFFFFFFFFu);
}

// A row was chosen (r11 = the hovered row): on Other Settings the row is the
// one under the crosshair. Crosshair opens its page; Camera Bob, Weapon Sway, Hold to
// Crouch, Faster Pause, Faster Forward Run and Skip Intro toggle here;
// the game's rows are passed on as their own row numbers.
void ge_other_row_select(PPCRegister& r11) {
  if (g_other_mode == OtherMode::Audio) {
    if (r11.s32 == 0 || r11.s32 == 1) return;  // the volume bars: the game's
    PPCContext* ctx; uint8_t* base; getcb(ctx, base);
    const int audio = AudioHoverRow(base);
    if (audio == 0) {
      SetS("audio_speakers", std::to_string((SpeakersValue() + 1) % 3));
    } else if (audio == 4) {
      ge::music::OpenFolder();
    } else if (audio > 0) {
      const char* cvar = audio == 1   ? "audio_stereo_bass"
                         : audio == 2 ? "audio_mute_unfocused"
                                      : "ge_custom_music";
      SetS(cvar, GetB(cvar) ? "false" : "true");
    }
    if (audio >= 0) {
      const PPCContext saved = *ctx;
      {
        GuestFrame frame(*ctx);
        PlaySelectSound(*ctx, base);
      }
      *ctx = saved;
    }
    r11.u64 = 0xFFFFFFFFu;  // nothing for the game to do
    return;
  }
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  const int pos = OtherHoverRow(base);
  if (pos < 0) {  // off the rows (never the volume bars): nothing
    r11.u64 = 0xFFFFFFFFu;
    return;
  }
  if (pos == kCrosshairRow || pos >= kCameraBobRow) {
    const char* cvar = pos == kCameraBobRow    ? "ge_view_bob"
                       : pos == kWeaponSwayRow ? "ge_gun_sway"
                       : pos == kHoldCrouchRow ? "ge_hold_crouch"
                       : pos == kFastPauseRow  ? "ge_fast_pause"
                       : pos == kForwardRunRow ? "ge_fast_forward_run"
                                               : "ge_skip_intro";
    if (pos == kCrosshairRow) {
      g_page = Page::Crosshair;
      g_hover = -1;
      g_slider_row = -1;
    } else {
      SetS(cvar, GetB(cvar) ? "false" : "true");
    }
    const PPCContext saved = *ctx;
    {
      GuestFrame frame(*ctx);
      PlaySelectSound(*ctx, base);
    }
    *ctx = saved;
    r11.u64 = 0xFFFFFFFFu;  // nothing for the game to do
  } else {
    r11.u64 = static_cast<uint32_t>(OtherGameRow(pos));
  }
}

// The page's sound once a row is chosen (0x820F2288, bl sub_82144920 with the
// id in r4): the game's own toggle rows play its option click (18), the rows
// added here the menu sound (199). On Other Settings they all play 199, so the
// list sounds the same all the way down; Audio' volume bars keep 18.
void ge_other_option_sound(PPCRegister& r4) {
  if (g_other_mode == OtherMode::Settings && r4.u32 == 18u) r4.u64 = 199;
}

// --- Gamepad Controls (the game's own page, menu 34): Vibration -------------
// The page (draw sub_820FDEB8, update sub_820F15B8) lists five rows (Control
// Style, Look Up/Down, Autoaim, Aim Control, Look Ahead) from a table at
// 0x8272C368 under the controller picture: label x, value x, first y and row
// spacing at 0x8272C3D0.., hovered row at 0x8272C3CC (the last row also takes
// everything below the list). Vibration (ge_pad_vibration, every controller's
// rumble, ge_hooks.cpp) is a sixth row after Look Ahead: drawn after the
// game's rows, hovered below Look Ahead and toggled by select, with the game's
// own ON / OFF texts, highlight and option sound. The rows are drawn a little
// closer together to make room (PrepareHelpTable).
namespace {
constexpr uint32_t kPadHover = 0x8272C3CC;
constexpr uint32_t kPadPos = 0x8272C3D0;  // label x, value x, first y, row spacing
constexpr int kPadVibrationRow = 5;

float PadRowY(uint8_t* base, int row) { return LDF32(base, kPadPos + 8) + LDF32(base, kPadPos + 12) * row; }

// As the game's own option change on this page (sound 18).
void PlayOptionSound(PPCContext& ctx, uint8_t* base) {
  ctx.r3.u64 = LD32(base, kSoundArg3);
  ctx.r4.u64 = 18;
  ctx.r5.u64 = 0;
  ctx.r6.u64 = LD32(base, kSoundArg6);
  ctx.r7.u64 = 0x820061A4;
  ctx.r8.u64 = 0;
  sub_82144920(ctx, base);
}
}  // namespace

// Draw, after the game's five rows (0x820FE120, before the controller picture).
void ge_pad_settings_draw() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (!EnsureGuestBlocks(base)) return;
  const PPCContext saved = *ctx;
  {
    GuestFrame frame(*ctx);
    const uint32_t sp = frame.sp;
    SetCustomText(base, kTxtFirstDynamic + 126, "Vibration:");
    const float y = PadRowY(base, kPadVibrationRow);
    const float label_x = LDF32(base, kPadPos), value_x = LDF32(base, kPadPos + 4);
    const uint32_t label = LookupText(*ctx, base, kTxtFirstDynamic + 126);
    if (static_cast<int32_t>(LD32(base, kPadHover)) == kPadVibrationRow) {
      int w = 0, h = 0;
      MeasureText(*ctx, base, sp, label, w, h);
      const float pad = LDF32(base, kHighlightPad);
      DrawBox(*ctx, base, 50, label_x - pad, y - pad, label_x - pad + w + 4, y - pad + h + 4);
    }
    DrawText(*ctx, base, sp, label, label_x, y, 255);
    DrawText(*ctx, base, sp, LookupText(*ctx, base, OnOffText(base, GetB("ge_pad_vibration"))), value_x, y, 255);
  }
  *ctx = saved;
}

// Update (0x820F1680), once the game has worked out the hovered row (r3 = select
// held: then it keeps last frame's): below Look Ahead is Vibration.
void ge_pad_settings_hover(PPCRegister& r3) {
  if (r3.u32 != 0) return;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  if (LD32(base, kPrevTab) != 0 || static_cast<int32_t>(LD32(base, kPadHover)) != kPadVibrationRow - 1) return;
  if (LDF32(base, kCursorY) > PadRowY(base, kPadVibrationRow)) ST32(base, kPadHover, kPadVibrationRow);
}

// Update, select on a row (0x820F16D8, r11 = the hovered row): Vibration
// toggles here; r11 = -1 then leaves the game nothing to do.
void ge_pad_settings_select(PPCRegister& r11) {
  if (r11.s32 != kPadVibrationRow) return;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  SetS("ge_pad_vibration", GetB("ge_pad_vibration") ? "false" : "true");
  const PPCContext saved = *ctx;
  {
    GuestFrame frame(*ctx);
    PlayOptionSound(*ctx, base);
  }
  *ctx = saved;
  r11.u64 = 0xFFFFFFFFu;
}

// The Crosshair page is on the screen (its sample is drawn then).
namespace ge {
bool CrosshairPageOpen() {
  if (g_page != Page::Crosshair) return false;
  auto* ks = rex::system::kernel_state();
  if (!ks || !ks->memory()) return false;
  uint8_t* base = ks->memory()->virtual_membase();
  return LD32(base, 0x82423E00u) == 90u && LD32(base, 0x8272B35Cu) == 35u;
}
}  // namespace ge

// --- Watch Options tab: Crosshair --------------------------------------
// The tab (draw sub_820C61A8) draws rows 1..9 (selection = draw row + 2) from a
// table of 8-byte entries {label, value 0, value 1, value 2} (u16 text ids) at
// 0x824245E8, shows each row's value (sub_820C5B28 getters) and passes the
// highlighted row to sub_820C5BA0, which reads left/right/A and changes it.
// Crosshair (its shape) goes in as draw row 3, above Show Aim Crosshair: the game's
// rows 3..7 move down one place (their table entries, values and input are
// shifted by one), and rows 8/9 (Screen Letterbox, Screen Ratio) are not drawn.
namespace {
constexpr uint32_t kWatchOptTable = 0x824245E8;
constexpr uint32_t kWatchTab = 0x82F1F970;
constexpr int kWatchDotRow = 3;   // draw row of Crosshair (selection 5)
constexpr int kWatchLastRow = 8;  // last draw row shown (the game's row 7)

void WatchToggleSound(PPCContext& ctx, uint8_t* base) {
  // As the game's own option change (sub_820C5BA0's tail).
  ctx.r3.u64 = LD32(base, kSoundArg3);
  ctx.r4.u64 = 43;
  ctx.r5.u64 = 0;
  ctx.r6.u64 = LD32(base, kSoundArg6);
  ctx.r7.u64 = 0x82003D48;
  ctx.r8.u64 = 4219;
  sub_82144920(ctx, base);
}

// The value shown on a draw row.
uint32_t WatchRowValue(int row, uint32_t profile, uint32_t value) {
  if (row == kWatchDotRow) return CrosshairShape() != 0 ? 1u : 0u;
  if (row < kWatchDotRow || row > kWatchLastRow) return value;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  const PPCContext saved = *ctx;
  uint32_t v;
  {
    GuestFrame frame(*ctx);
    ctx->r3.u64 = profile;
    ctx->r4.u64 = static_cast<uint32_t>(row - 1);  // the game's row shown here
    sub_820C5B28(*ctx, base);
    v = ctx->r3.u32;
  }
  *ctx = saved;
  return v;
}
}  // namespace

namespace ge {
// Called as the tab draws row 2: lay out rows 3..8 in the table (from the
// game's own entries, saved the first time).
void WatchCrosshairRow(uint8_t* base) {
  static uint16_t original[10][4];
  static bool saved = false;
  if (!saved) {
    for (uint32_t r = 0; r < 10; ++r)
      for (uint32_t i = 0; i < 4; ++i)
        original[r][i] = LD16(base, kWatchOptTable + r * 8u + i * 2u);
    saved = true;
  }
  // The row offers "off" and the shape in use (or a dot); left and right step
  // through the shapes. Lower case = small caps.
  if (!SetGameText(base, 0xF0F2u, "crosshair")) return;
  SetGameText(base, 0xF0F3u, kCrosshairShapes[std::max(1, CrosshairShape())][0]);
  for (int row = kWatchDotRow; row <= kWatchLastRow; ++row) {
    uint16_t want[4];
    if (row == kWatchDotRow) {
      // Camera Roll's OFF text (row 7).
      want[0] = 0xF0F2u;
      want[1] = original[7][1];
      want[2] = 0xF0F3u;
      want[3] = 0;
    } else {
      for (int i = 0; i < 4; ++i) want[i] = original[row - 1][i];
    }
    const uint32_t entry = kWatchOptTable + static_cast<uint32_t>(row) * 8u;
    for (uint32_t i = 0; i < 4; ++i)
      if (LD16(base, entry + i * 2) != want[i]) ST16(base, entry + i * 2, want[i]);
  }
}
}  // namespace ge

// The value a draw row shows: the highlighted row at 0x820C63C4 (in r29), the
// other rows at 0x820C67A4 (in r3); r17 = profile, r27 = draw row.
void ge_watch_value_sel(PPCRegister& r29, PPCRegister& r27, PPCRegister& r17) {
  r29.u64 = WatchRowValue(r27.s32, r17.u32, r29.u32);
}
void ge_watch_value_row(PPCRegister& r3, PPCRegister& r27, PPCRegister& r17) {
  r3.u64 = WatchRowValue(r27.s32, r17.u32, r3.u32);
}

// Entry of sub_820C5BA0 (r4 = highlighted draw row): Crosshair's input is
// handled here; the game's rows below it are passed on as their own rows.
bool ge_watch_dot_input(PPCRegister& r4) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (LD32(base, kWatchTab) != 3u) return false;
  if (r4.s32 > kWatchDotRow && r4.s32 <= kWatchLastRow) {
    r4.u64 = static_cast<uint32_t>(r4.s32 - 1);
    return false;
  }
  if (r4.s32 != kWatchDotRow) return false;
  const PPCContext saved = *ctx;
  {
    GuestFrame frame(*ctx);
    sub_820CA110(*ctx, base);  // the controller reading the watch
    const uint32_t pad = ctx->r3.u32;
    auto pressed = [&](uint32_t mask) {
      ctx->r3.u64 = pad;
      ctx->r4.u64 = mask;
      sub_820A05B8(*ctx, base);
      return ctx->r3.u32 != 0;
    };
    auto stick = [&](bool right) {
      if (right) sub_820C3388(*ctx, base); else sub_820C3320(*ctx, base);
      return ctx->r3.s32 != 0;
    };
    const int shape = CrosshairShape();
    int want = shape;
    if (pressed(514) || stick(false)) want = std::max(0, shape - 1);      // left: towards OFF
    else if (pressed(257) || stick(true)) want = std::min(3, shape + 1);  // right
    else if (pressed(0x8000)) want = (shape + 1) % 4;                     // A: the next one, round again
    if (want != shape) {
      SetS("ge_crosshair", kCrosshairShapes[want][0]);
      WatchToggleSound(*ctx, base);
    }
  }
  *ctx = saved;
  return true;
}

// --- LAN join screen: a Refresh row ------------------------------------------
// The join screen (draw sub_821019F8, update sub_820F3310) searches once when
// it opens: state 0x82F610D4 goes 0 (start search) -> 1 (searching) -> 2
// (results). Refresh puts it back to 0, the same thing its own "search again"
// does after a failed join. The row sits under Create Match, or under the list
// of games, and is pointed at and clicked like the game's own rows.
namespace {
constexpr uint32_t kLanState = 0x82F610D4;
constexpr float kLanRefreshX = 50.0f;     // lines up with Create Match
constexpr uint32_t kLanHoveredGame = 0x8272C614;  // game row under the crosshair (-1 none)
int g_lan_refresh_w = 60;  // width of the Refresh label, measured when drawn

float LanRefreshY(PPCContext& ctx, uint8_t* base) {
  sub_8215E5B0(ctx, base);  // number of games found
  int count = static_cast<int32_t>(ctx.r3.u32);
  if (count > 9) count = 9;
  return count > 0 ? 114.0f + 20.0f * static_cast<float>(count) + 10.0f : 175.0f;
}

bool LanRefreshHover(uint8_t* base, float y, int w) {
  const float cx = LDF32(base, kCursorX);
  const float cy = LDF32(base, kCursorY);
  return cx >= kLanRefreshX - 6.0f && cx <= kLanRefreshX + static_cast<float>(w) + 10.0f &&
         cy >= y - 6.0f && cy < y + 18.0f;
}
}  // namespace

// Main menu: the release version in the bottom left corner, from version.txt
// in Game\resources (written by Make-Release). Dev builds have none and
// show nothing. Called by the main menu's row draw (ge_f2_driver).
namespace {
std::string ReadVersionText() {
  const std::filesystem::path dir = rex::filesystem::GetExecutableFolder();
  for (const std::filesystem::path& file : {dir / "resources" / "version.txt", dir / "version.txt"}) {
#if defined(_WIN32)
    FILE* f = _wfopen(file.c_str(), L"rb");
#else
    FILE* f = std::fopen(file.c_str(), "rb");
#endif
    if (!f) continue;
    char buf[32] = {};
    const size_t got = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    std::string v(buf, got);
    while (!v.empty() && (v.back() == '\r' || v.back() == '\n' || v.back() == ' ')) v.pop_back();
    if (!v.empty()) return "v" + v;
  }
  return {};
}
}  // namespace

// --- Render Scale -------------------------------------------------------------
// The SDK's resolution_scale multiplies the game's 1280x720 render targets
// (2x = 2560x1440). It is read once when the emulated GPU starts, so a change
// applies by restarting the game (done for the player on leaving the Graphics
// page). 1x by default; 1.5x, 2x and 3x are the player's choice. The native
// renderer sizes its own targets by the scale (1.5x = 1920x1080).
// Upscaling (see ge::ApplyUpscaling).
REXCVAR_DEFINE_STRING(ge_upscaling, "on", "Video", "Upscaling: on (FSR 1 / CAS) or off (bilinear)")
    .allowed({"on", "off"});
REXCVAR_DEFINE_STRING(ge_render_scale, "1", "Video",
                      "Render scale: 1 (1280x720, the default), 1.5 (1920x1080, native renderer; "
                      "2 on the classic one), 2 (2560x1440) or 3 (3840x2160)")
    .allowed({"auto", "1", "1.5", "2", "3"});  // "auto" (older ge.toml files) now means 1
namespace ge {
void ApplyRenderScale() {
  g_scale_gpu = DetectGpuForScale();
  const std::string choice = GetS("ge_render_scale");
  g_render_scale_active = DesiredRenderScale();
  // resolution_scale belongs to the GPU plugin, which is not loaded yet:
  // ApplyRenderScaleToGpu sets it once the plugin is in (setting it here was
  // silently rejected, so every scale drew at the plugin's default 2x).
  REXLOG_INFO("Render scale {}x (setting {}; GPU {}, {}, {} MB video memory)",
              g_render_scale_active, choice, g_scale_gpu.name,
              g_scale_gpu.integrated ? "integrated" : "dedicated", g_scale_gpu.video_memory_mb);
}
// performance_diagnostics (ge.toml, off by default): the one setting players
// change to send a detailed log. It turns on the existing detailed timing,
// vblank_timing_log (slow frames with what the game waited on, GPU waits,
// input/SDL/file timers, the stall sampler, frame and present statistics),
// which is never saved itself. Off, only the header, the minute line and
// warnings/errors are logged. Called once the GPU plugin is loaded.
REXCVAR_DEFINE_BOOL(performance_diagnostics, false, "Diagnostics",
                    "Detailed performance logging for bug reports (restart to apply)");
void ApplyDiagnostics() {
  if (GetB("performance_diagnostics")) {
    rex::cvar::SetFlagByName("vblank_timing_log", "true");
    // Write the log out every 2 s, so a game that freezes and is closed from
    // Task Manager still leaves the lines that lead up to it.
    spdlog::flush_every(std::chrono::seconds(2));
  }
  // Keep the 20 newest session logs (each run starts a new ge_NNN.log).
#if !defined(_WIN32)
  {
    namespace fs = std::filesystem;
    const fs::path dir = rex::filesystem::GetExecutableFolder() / "logs";
    std::vector<std::pair<int, fs::path>> logs;
    std::error_code ec;
    for (const fs::directory_entry& entry : fs::directory_iterator(dir, ec)) {
      const std::string name = entry.path().filename().string();
      if (name.rfind("ge_", 0) != 0 || entry.path().extension() != ".log") continue;
      const int seq = std::atoi(name.c_str() + 3);
      if (seq > 0) logs.emplace_back(seq, entry.path());
    }
    if (logs.size() <= 20) return;
    std::sort(logs.begin(), logs.end());
    for (size_t i = 0; i + 20 < logs.size(); ++i) fs::remove(logs[i].second, ec);
    return;
  }
#else
  wchar_t exe[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return;
  std::wstring dir(exe, n);
  dir = dir.substr(0, dir.find_last_of(L"\\/") + 1) + L"logs\\";
  std::vector<std::pair<int, std::wstring>> logs;
  WIN32_FIND_DATAW fd;
  HANDLE find = FindFirstFileW((dir + L"ge_*.log").c_str(), &fd);
  if (find == INVALID_HANDLE_VALUE) return;
  do {
    const int seq = _wtoi(fd.cFileName + 3);
    if (seq > 0) logs.emplace_back(seq, fd.cFileName);
  } while (FindNextFileW(find, &fd));
  FindClose(find);
  if (logs.size() <= 20) return;
  std::sort(logs.begin(), logs.end());
  for (size_t i = 0; i + 20 < logs.size(); ++i) DeleteFileW((dir + logs[i].second).c_str());
#endif
}

// The top of every log: what a bug report needs to know about the player's
// PC and settings, once at start-up (nothing runs per frame).
void LogSessionHeader() {
#if defined(_WIN32)
  std::string windows = "unknown";
  if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    if (auto rtl_get_version =
            reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))) {
      RTL_OSVERSIONINFOW vi{};
      vi.dwOSVersionInfoSize = sizeof(vi);
      if (rtl_get_version(&vi) == 0) {
        windows = std::to_string(vi.dwMajorVersion) + "." + std::to_string(vi.dwMinorVersion) +
                  " build " + std::to_string(vi.dwBuildNumber);
      }
    }
  }
  std::string cpu = "unknown";
  {
    wchar_t name[128] = {};
    DWORD size = sizeof(name);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, name, &size) == ERROR_SUCCESS) {
      char utf8[256] = {};
      WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
      cpu = utf8;
      while (!cpu.empty() && cpu.back() == ' ') cpu.pop_back();
    }
  }
  MEMORYSTATUSEX mem{};
  mem.dwLength = sizeof(mem);
  GlobalMemoryStatusEx(&mem);
  const std::string os = "Windows " + windows;
  const uint64_t ram = mem.ullTotalPhys;
#elif defined(__APPLE__)
  auto sysctl_string = [](const char* name) {
    char value[256] = {};
    size_t size = sizeof(value) - 1;
    return sysctlbyname(name, value, &size, nullptr, 0) == 0 ? std::string(value) : std::string("unknown");
  };
  const std::string os = "macOS " + sysctl_string("kern.osproductversion");
  const std::string cpu = sysctl_string("machdep.cpu.brand_string");
  uint64_t ram = 0;
  size_t ram_size = sizeof(ram);
  sysctlbyname("hw.memsize", &ram, &ram_size, nullptr, 0);
#else  // Linux (os-release / cpuinfo reading as in PR #14's ge_platform.cpp)
  std::string os = "Linux";
  {
    std::ifstream f("/etc/os-release");
    for (std::string line; std::getline(f, line);) {
      if (line.rfind("PRETTY_NAME=", 0) != 0) continue;
      std::string v = line.substr(12);
      if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front())
        v = v.substr(1, v.size() - 2);
      if (!v.empty()) os = v;
      break;
    }
    utsname un{};
    if (uname(&un) == 0) os += std::string(", kernel ") + un.release;
  }
  std::string cpu = "unknown";
  {
    std::ifstream f("/proc/cpuinfo");
    for (std::string line; std::getline(f, line);) {
      if (line.rfind("model name", 0) != 0) continue;
      const size_t colon = line.find(':');
      if (colon == std::string::npos) continue;
      std::string v = line.substr(colon + 1);
      while (!v.empty() && v.front() == ' ') v.erase(v.begin());
      while (!v.empty() && (v.back() == ' ' || v.back() == '\r')) v.pop_back();
      if (!v.empty()) {
        cpu = v;
        break;
      }
    }
  }
  const long pages = sysconf(_SC_PHYS_PAGES), page_size = sysconf(_SC_PAGE_SIZE);
  const uint64_t ram = pages > 0 && page_size > 0 ? uint64_t(pages) * uint64_t(page_size) : 0;
#endif
  const std::string version = ReadVersionText();
  REXLOG_INFO("==== GoldenEye 007 XBLA PC Recomp {} ====", version.empty() ? "dev build" : version);
  REXLOG_INFO("PC: {}; {} ({} threads); {} GB RAM", os, cpu,
              std::thread::hardware_concurrency(), (ram + (512ull << 20)) >> 30);
  REXLOG_INFO("GPU: {} ({}, {} MB video memory), driver {}",
              g_scale_gpu.name.empty() ? "unknown" : g_scale_gpu.name,
              g_scale_gpu.integrated ? "integrated" : "dedicated", g_scale_gpu.video_memory_mb,
              g_scale_gpu.driver.empty() ? "unknown" : g_scale_gpu.driver);
  REXLOG_INFO("Display: {}; {} {}x{}", StartupDisplayMode(std::atoi(GetS("monitor").c_str())),
              GetB("fullscreen") ? "fullscreen, window" : "windowed", GetS("ge_window_width"),
              GetS("ge_window_height"));
  REXLOG_INFO("Settings: renderer {}, render scale {} ({}x), V-Sync {}, mouse look {}",
              g_renderer_active == 1 ? std::string("native (graphics API ") +
                                           (NativeUsesVulkan() ? "Vulkan" : "Direct3D 12") + ", gpu_native_api " +
                                           GetS("gpu_native_api") + (RunningUnderWine() ? ", Wine/Proton)" : ")")
                                     : "classic (graphics API " + GetS("gpu") + ")",
              GetS("ge_render_scale"), g_render_scale_active, GetS("vsync"),
              GetS("ge_mouselook_enable"));
  REXLOG_INFO("Performance diagnostics: {}",
              GetB("performance_diagnostics") ? "on" : "off (set performance_diagnostics = true "
                                                       "in ge.toml for a detailed log)");
}
// Upscaling (ge_upscaling, on by default): AMD FidelityFX Super Resolution 1
// when the game's picture is smaller than the window or screen (1x on a
// 1080p or 1440p display), Contrast Adaptive Sharpening when it is the same
// size or larger. One or two full-screen passes, at the final output only, so
// the HUD and text are sharpened with the scene and our own overlays (FPS,
// crosshair dot) are drawn after it. Off is the plain bilinear stretch.
void ApplyUpscaling() {
  rex::cvar::SetFlagByName("present_effect", GetS("ge_upscaling") == "off" ? "bilinear" : "fsr");
}
void SetUpscalingChangedHandler(std::function<void()> handler) {
  g_upscaling_changed = std::move(handler);
}
// The scale this run draws at (the native renderer sizes its targets by it).
float ActiveRenderScale() { return g_render_scale_active > 0 ? g_render_scale_active : 2.0f; }
void ApplyRenderScaleToGpu() {
  // resolution_scale is the Xenos plugin's; the native renderer reads the
  // scale itself (ActiveRenderScale), so there's nothing to set (and no
  // "could not set" warning in every player's log).
  if (NativeRendererActive()) return;
  // The classic renderer scales by whole numbers: 1.5x draws at 2x there.
  const float scale = g_render_scale_active > 0 ? g_render_scale_active : 2.0f;
  const std::string want = std::to_string(static_cast<int>(std::ceil(scale)));
  // Worked out at every start, so it is not saved (as a command line option isn't).
  const bool ok = rex::cvar::SetFlagFromCommandLine("resolution_scale", want);
  const std::string now = rex::cvar::GetFlagByName("resolution_scale");
  if (ok && now == want) {
    REXLOG_INFO("Render scale: resolution_scale = {}", now);
  } else {
    REXLOG_WARN("Render scale: could not set resolution_scale to {} (it is {})", want, now);
  }
}
}  // namespace ge

// Run-time state shared with the renderer (never saved to ge.toml).
REXCVAR_DEFINE_BOOL(ge_backdrop_active, false, "Transient",
                    "The front end is up: the renderer shows the menu backdrop picture");
REXCVAR_DEFINE_BOOL(ge_backdrop_ready, false, "Transient",
                    "Set by the renderer once menu-backdrop.png is loaded");

// Called every controller poll: tell the renderer when the front end is up.
void ge_backdrop_tick(bool front_end) {
  static int last = -1;
  if (last == static_cast<int>(front_end)) return;
  last = static_cast<int>(front_end);
  rex::cvar::SetFlagByName("ge_backdrop_active", front_end ? "true" : "false");
}

namespace ge {
// Whether the desk goes behind the frame being presented, from the game's state
// at that moment (the same test as ge_backdrop_tick's caller): the folder menus
// of the front end, menu 7 and up, but not the mission black-out (12) or the
// agent showcase (24, 25). ge_backdrop_active follows the controller polls,
// which can come a frame after the main menu first shows: that frame had no
// desk, the folder filling the screen for a moment between logo and menu.
bool BackdropActiveNow() {
  auto* ks = rex::system::kernel_state();
  if (!ks || !ks->memory()) return false;
  uint8_t* base = ks->memory()->virtual_membase();
  const uint32_t stage = LD32(base, 0x82423E00u), menu = LD32(base, 0x8272B35Cu);
  return stage == 90u && menu >= 7u && menu != 12u && menu != 24u && menu != 25u;
}
}  // namespace ge

// Front-end menus: the open folder is a 3D model (sub_820F5898, drawn first by
// every menu) framed for a 4:3 screen, so a wide window showed black where the
// model ends. Draw the desk it lies on first: a full-screen box in the
// Setup's desk brown, which the model then covers.
void ge_frontend_backdrop() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  // Starting a mission: the game blacks out the folder (menu 12) and loads the
  // stage with no controller polls, so the desk goes too here, all at once.
  const uint32_t menu = LD32(base, 0x8272B35Cu);
  const uint32_t stage = LD32(base, 0x82423E00u);
  if (menu == 12u || stage != 90u) {
    static uint32_t logged = 0;
    if (logged != (menu << 8 | stage)) {
      logged = menu << 8 | stage;
      REXKRNL_INFO("GEBACKDROP off: menu {} stage {}", menu, stage);
    }
    ge_backdrop_tick(false);
    return;
  }
  const PPCContext saved = *ctx;  // entry hook: keep lr and argument registers
  {
    GuestFrame frame(*ctx);
    // With menu-backdrop.png loaded by the renderer, paint the key colour it
    // replaces with the picture; otherwise the plain desk brown.
    const uint32_t color = REXCVAR_GET(ge_backdrop_ready) ? kBackdropKey : kBackdropColor;
    DrawBox(*ctx, base, color, -400.0f, -200.0f, 840.0f, 530.0f);
  }
  *ctx = saved;
}

// Text for other files (ge_portraits.cpp: character names), id 0xF000 + slot.
namespace ge {
bool SetGameText(uint8_t* base, uint32_t id, const std::string& text) {
  if (!EnsureGuestBlocks(base)) return false;
  SetCustomText(base, id, text);
  return true;
}
}  // namespace ge

// Pause menu Help & Options rows (text ids 0xF0F0 / 0xF0F1, see ge_hooks.cpp).
namespace ge {
bool WatchKeyboardPage();  // ge_hooks.cpp
void SetWatchHelpStrings(uint8_t* base) {
  if (!EnsureGuestBlocks(base)) return;
  // Lower case: the watch font draws lower case as small capitals, which is how the
  // game's own rows look; capitals would come out larger.
  SetCustomText(base, 0xF0F0u, "gamepad controls");
  SetCustomText(base, 0xF0F1u, "keyboard controls");
}
}  // namespace ge

// The keyboard binds on the watch page; rows 1.. can be rebound there (pick a
// row, press a key; Esc cancels), as on the main menu's Key Bindings pages.
struct WatchKbdItem {
  const char* label;
  const char* cvar;
};
const WatchKbdItem kWatchKbdItems[] = {
    {"Look", nullptr},
    {"Move Forward", "ge_key_mv_up"},   {"Move Back", "ge_key_mv_down"},
    {"Move Left", "ge_key_mv_left"},    {"Move Right", "ge_key_mv_right"},
    {"Fire", "ge_key_rt"},              {"Aim", "ge_key_lt"},
    {"Precise Aim", "ge_key_lb"},       {"Activate", "ge_key_a"},
    {"Cycle Gadgets", "ge_key_b"},      {"Reload", "ge_key_x"},
    {"Cycle Weapons Forward", "ge_key_y"},
    {"Cycle Weapons Backward", "ge_key_weapon_back"},
    {"Toggle Graphics", "ge_key_rb"},   {"Crouch", "ge_key_l3"},
    {"Pause", "ge_key_start"},          {"Objectives", "ge_key_back"},
};
constexpr int kWatchKbdRows = static_cast<int>(std::size(kWatchKbdItems));
int g_wk_sel = 1;
bool g_wk_capture = false;  // the capture below belongs to the watch page

namespace ge {
int WatchKbdRows() { return kWatchKbdRows; }
int WatchKbdSelected() { return g_wk_sel; }
void WatchKbdSelect(int row) {
  if (row >= 1 && row < kWatchKbdRows && !g_wk_capture) g_wk_sel = row;
}
bool WatchKbdCapturing() { return g_wk_capture; }
void WatchKbdBegin(int row) {
  if (g_wk_capture || row < 1 || row >= kWatchKbdRows) return;
  g_wk_sel = row;
  Row r{RowKind::Key, kWatchKbdItems[row].label, kWatchKbdItems[row].cvar};
  BeginCapture(r);
  g_wk_capture = true;
}
// Each controller poll (also while capturing, when the rest of the poll is skipped).
void WatchKbdCaptureTick() {
  if (!g_wk_capture) return;
  UpdateCapture();
  if (!g_capture_cvar) {
    g_wk_capture = false;
    if (g_persist) g_persist();
  }
}
}  // namespace ge

// Pause menu > Help & Options > Keyboard Controls: the watch's Controls page
// (tab 2, drawn by sub_820C8420) shows the keyboard binds instead of the pad
// diagram while ge::WatchKeyboardPage() is set. Hooked right after the page's
// setup (0x820C8444); returning true skips the pad diagram (jumps to the epilogue).
// The watch face is drawn in a smaller space than the menus: about 427 x 240,
// where x 160 is the middle of the face (one unit is three pixels at 720p).
bool ge_watch_keyboard_page() {
  if (!ge::WatchKeyboardPage()) return false;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (!EnsureGuestBlocks(base)) return false;
  const PPCContext saved = *ctx;
  {
    GuestFrame frame(*ctx);
    const uint32_t sp = frame.sp;
    const uint32_t font = LD32(base, 0x830884C8u);  // the watch's text font
    const float text_scale = LDF32(base, kTextScale);
    // The watch's own colours (0x8242463C): light green labels, white values.
    constexpr uint32_t kLabelColour = 0xA0FFA0F0u, kValueColour = 0xFFFFFFFFu;
    auto measure = [&](uint32_t str) {
      ctx->r3.u64 = sp + 0x100;
      ctx->r4.u64 = font;
      ctx->r5.u64 = str;
      ctx->f1.f64 = text_scale;
      ctx->r6.u64 = sp + 0x110;
      ctx->r7.u64 = sp + 0x114;
      sub_8209BD50(*ctx, base);
      ctx->r3.u64 = sp + 0x100;
      sub_8209B890(*ctx, base);
      return static_cast<int32_t>(LD32(base, sp + 0x110));
    };
    auto draw = [&](uint32_t str, float x, float y, uint32_t colour) {
      ctx->r3.u64 = sp + 0x120;
      ctx->r4.u64 = font;
      ctx->r5.u64 = str;
      sub_8209BCD8(*ctx, base);
      ctx->r4.u64 = ctx->r3.u64;
      ctx->r3.u64 = sp + 0x130;
      ctx->f1.f64 = x;
      ctx->f2.f64 = y;
      sub_8209BA00(*ctx, base);
      ctx->r3.u64 = sp + 0x140;
      ctx->r4.u64 = sp + 0x130;
      ctx->r5.u64 = colour;
      sub_8209BB58(*ctx, base);
      for (uint32_t off : {0x140u, 0x130u, 0x120u}) {
        ctx->r3.u64 = sp + off;
        sub_8209B890(*ctx, base);
      }
    };
    constexpr uint32_t kSlotTitle = kCustomBase + 100, kSlotItems = kCustomBase + 102;
    // Lower case is drawn as small capitals by this font, like the game's own text.
    SetCustomText(base, kSlotTitle, "Keyboard Controls");
    const uint32_t title = LookupText(*ctx, base, kSlotTitle);
    draw(title, 160.0f - measure(title) * 0.5f, 34.0f, kValueColour);
    constexpr float kLabelX = 62.0f, kValueX = 190.0f, kFirstY = 54.0f, kStep = 9.9f;
    // The chosen row: a soft bar like the watch's own lists.
    DrawBox(*ctx, base, 0x50C05050u, kLabelX - 4.0f, kFirstY + kStep * g_wk_sel - 1.5f, 268.0f,
            kFirstY + kStep * g_wk_sel + 8.0f);
    int n = 0;
    for (const WatchKbdItem& it : kWatchKbdItems) {
      std::string value = it.cvar ? KeyText(it.cvar) : "Mouse";
      if (value == "Wheel Up, Wheel Down") value = "Mouse Wheel";
      if (g_wk_capture && n == g_wk_sel) value = "Press a key";
      SetCustomText(base, kSlotItems + n * 2, it.label);
      SetCustomText(base, kSlotItems + n * 2 + 1, value);
      const float y = kFirstY + kStep * n;
      draw(LookupText(*ctx, base, kSlotItems + n * 2), kLabelX, y, kLabelColour);
      draw(LookupText(*ctx, base, kSlotItems + n * 2 + 1), kValueX, y, kValueColour);
      ++n;
    }
  }
  *ctx = saved;
  return true;
}

REXCVAR_DEFINE_BOOL(ge_boot_cover, true, "Transient",
                    "Paint the output black until the screen ratio is set (first frames of the run)");
REXCVAR_DEFINE_BOOL(ge_hide_button_icons, false, "Transient",
                    "No controller is connected: the renderer blanks the A / B button icons");

// Testing aid: a file named fakepad.txt beside the exe stands for a controller.
static bool FakePad() {
  std::error_code ec;
  return std::filesystem::exists(rex::filesystem::GetExecutableFolder() / "fakepad.txt", ec);
}
#if defined(_WIN32)
// Whether a gamepad is connected, looked up once a second: -1 not known yet. On a thread of its own,
// as XInput and the file check ask Windows, and the game would stand still for as long as it took.
static std::atomic<int> g_gamepad{-1};
static void GamepadWatch() {
  typedef DWORD(WINAPI * GetStateFn)(DWORD, void*);
  static GetStateFn get_state = [] {
    HMODULE m = LoadLibraryW(L"xinput1_4.dll");
    if (!m) m = LoadLibraryW(L"xinput9_1_0.dll");
    return m ? reinterpret_cast<GetStateFn>(GetProcAddress(m, "XInputGetState")) : nullptr;
  }();
  if (!get_state) return;  // cannot tell: leave the icons alone
  for (;;) {
    bool connected = false;
    alignas(8) unsigned char state[16] = {};
    for (DWORD i = 0; i < 4 && !connected; ++i) connected = get_state(i, state) == ERROR_SUCCESS;
    g_gamepad = (connected || FakePad()) ? 1 : 0;
    Sleep(1000);
  }
}
#endif

// Called every controller poll: once a second, tell the renderer whether a gamepad is
// connected (it blanks the menus' A / B icons when there is none).
void ge_controller_tick() {
#if defined(_WIN32)
  static const bool started = [] {
    std::thread(GamepadWatch).detach();
    return true;
  }();
  (void)started;
  const int known = g_gamepad.load(std::memory_order_relaxed);
  if (known < 0) return;
  const bool connected = known == 1;
#else
  static int countdown = 0;
  if (--countdown > 0) return;
  countdown = 60;
  const bool connected = SDL_HasGamepad() || FakePad();
#endif
  static int last = -1;
  if (last == static_cast<int>(connected)) return;
  last = static_cast<int>(connected);
  rex::cvar::SetFlagByName("ge_hide_button_icons", connected ? "false" : "true");
  REXKRNL_INFO("GECONTROLLER {}", connected ? "connected: button icons shown" : "none: button icons hidden");
}

// The multiplayer level list (24 bytes a level: name id, title id, ...) uses the
// plain name as the title of Dam, Frigate and Depot, where every other level has
// its title in capitals. Once at boot. The order stays Rare's: the number of the
// chosen level is what a LAN host sends to the other PCs.
void ge_multiplayer_level_titles(uint8_t* base) {
  constexpr uint32_t kLevelList = 0x8272B918u;
  struct Title { uint32_t row; uint16_t name; const char* text; };
  static constexpr Title kTitles[] = {{7, 0x9C79, "DAM"}, {10, 0x9C83, "FRIGATE"}, {12, 0x9C8A, "DEPOT"}};
  if (!EnsureGuestBlocks(base)) return;
  uint32_t id = kTxtLevelTitles;
  for (const Title& t : kTitles) {
    const uint32_t at = kLevelList + 24 * t.row;
    if (LD16(base, at) == t.name && LD16(base, at + 2) == t.name) {
      SetCustomText(base, id, t.text);
      ST16(base, at + 2, static_cast<uint16_t>(id));
    }
    ++id;
  }
}

void ge_main_menu_version() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  static const std::string text = ReadVersionText();
  if (text.empty() || !EnsureGuestBlocks(base)) return;
  GuestFrame frame(*ctx);
  SetCustomText(base, kTxtVersion, text);
  // The menu font, a little smaller, in translucent black so it reads as a
  // quiet grey on the paper. The font's scale is state the menu pages rely on
  // (they never set it), so the draw restores it. The size the game asks the
  // font for is its own 16 (+8 of the font object); 8238E0D0 turns a size into
  // the scale kept at +6540 / +6544 of the font data.
  const uint32_t font = LD32(base, kFontPtr);
  const uint32_t font_data = LD32(base, font);
  const float saved_x = LDF32(base, font_data + 6540), saved_y = LDF32(base, font_data + 6544);
  const float size = LDF32(base, font + 8);
  DrawText(*ctx, base, frame.sp, LookupText(*ctx, base, kTxtVersion), kVersionX, kVersionY,
           kVersionAlpha, size > 1.0f ? size * kVersionScale : 0.0f);
  STF32(base, font_data + 6540, saved_x);
  STF32(base, font_data + 6544, saved_y);
}

// Draw: before the crosshair is drawn at the end of the results screen
// (0x82101C50 with games listed, 0x82101D70 with none).
void ge_lan_draw_refresh(PPCRegister& /*r3*/) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (!EnsureGuestBlocks(base) || LD32(base, kLanState) != 2) return;
  const uint64_t keep3 = ctx->r3.u64, keep4 = ctx->r4.u64, keep5 = ctx->r5.u64;
  GuestFrame frame(*ctx);
  const uint32_t sp = frame.sp;
  SetCustomText(base, kTxtRefresh, "Refresh");
  const float y = LanRefreshY(*ctx, base);
  const uint32_t label = LookupText(*ctx, base, kTxtRefresh);
  int w = 0, h = 0;
  MeasureText(*ctx, base, sp, label, w, h);
  g_lan_refresh_w = w;
  if (LanRefreshHover(base, y, w)) {
    const float pad = LDF32(base, kHighlightPad);
    DrawBox(*ctx, base, 50, kLanRefreshX - pad, y - pad, kLanRefreshX - pad + w + 4,
            y - pad + h + 4);
  }
  DrawText(*ctx, base, sp, label, kLanRefreshX, y, 255);
  ctx->r3.u64 = keep3;
  ctx->r4.u64 = keep4;
  ctx->r5.u64 = keep5;
}

// The list of games found: 120 bytes each, the host's address at +32. The game
// only ever adds to it. The search goes on while the screen is open (the SDK's
// net_search_repeat) and every host answers again, so a game that has not
// answered for a while is closed or has started: off the list.
static std::map<std::array<uint8_t, 36>, uint64_t> g_lan_answered;
extern "C" REX_FUNC(sub_8215EDF0) {  // a host's answer (r3; its address at +88)
  std::array<uint8_t, 36> host;
  std::memcpy(host.data(), base + ctx.r3.u32 + 88u, host.size());
  g_lan_answered[host] = GetTickCount64();
  __imp__sub_8215EDF0(ctx, base);
}
static void DropClosedGames(uint8_t* base) {
  constexpr uint32_t kFound = 0x8307C78Cu, kGames = 0x83079898u, kGameSize = 120, kHost = 32;
  constexpr uint64_t kSilentMs = 13000;  // three answers missed at the slowest
  if (LD32(base, kLanState) != 2 || rex::cvar::GetFlagByName("net_search_repeat") != "true") return;
  const uint64_t now = GetTickCount64();
  uint32_t count = LD32(base, kFound);
  if (count > 100) return;
  for (uint32_t i = 0; i < count;) {
    uint8_t* game = base + kGames + kGameSize * i;
    std::array<uint8_t, 36> host;
    std::memcpy(host.data(), game + kHost, host.size());
    const uint64_t last = g_lan_answered.try_emplace(host, now).first->second;
    if (now - last < kSilentMs) {
      ++i;
      continue;
    }
    std::memmove(game, game + kGameSize, kGameSize * (count - i - 1));
    ST32(base, kFound, --count);
    ST32(base, kLanHoveredGame, 0xFFFFFFFFu);
    g_lan_answered.erase(host);
    REXKRNL_INFO("GELAN join screen: a game stopped answering, off the list ({} left)", count);
  }
}

// Update (sub_820F3310 entry): a select press on Refresh restarts the search
// and skips this frame's update, so the press does not also join or create.
bool ge_lan_refresh_update(PPCRegister& /*r3*/) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  DropClosedGames(base);
  if (!g_string_block || LD32(base, kLanState) != 2) return false;
  const uint64_t keep3 = ctx->r3.u64;
  GuestFrame frame(*ctx);
  const uint32_t sp = frame.sp;
  const float y = LanRefreshY(*ctx, base);
  int w = 0, h = 0;
  MeasureText(*ctx, base, sp, LookupText(*ctx, base, kTxtRefresh), w, h);
  // With no games listed the screen treats a select anywhere (except on the
  // Previous tab) as Create Match, so while the crosshair is on Refresh the
  // screen's own update is skipped (after moving the crosshair and letting Back
  // through).
  bool skip = false;
  if (LanRefreshHover(base, y, w) && !ButtonPressed(*ctx, base, kBackMask)) {
    skip = true;
    if (ButtonPressed(*ctx, base, kSelectMask)) {
      PlaySelectSound(*ctx, base);
      ST32(base, kLanState, 0);
      REXKRNL_INFO("GELAN join screen: refresh");
    } else {
      ctx->r3.u64 = 0;
      sub_820EC448(*ctx, base);  // the screen's crosshair update
      ST32(base, kLanHoveredGame, 0xFFFFFFFFu);  // no game row highlighted
    }
  }
  ctx->r3.u64 = keep3;
  return skip;
}

// Draw: with no games, Create Match is highlighted whenever the crosshair is
// not on the Previous tab; not while it is on Refresh (0x82101CD4, jumps past
// the highlight to 0x82101D34).
bool ge_lan_skip_create_highlight(PPCRegister& /*r11*/) {
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  return LD32(base, kLanState) == 2 && LanRefreshHover(base, 175.0f, g_lan_refresh_w);
}

// --- Player card (menu 37): the local player's name can be changed ---------
// In the LAN lobby, selecting your own name opens your player card (draw
// sub_820FE9E8, update sub_82106358), which shows the name in large letters
// above Character, Control Style, Look Up/Down and Autoaim. Pointing at the
// name highlights it like a row; selecting it types a new one there (Enter
// keeps it, Esc cancels), the same Player Name the LAN Play page edits.
// Arrows either side of the name (or left / right while on it) step through
// the names the launcher picks a first name from (packaging/player-names.txt),
// so a controller can change it too. Saving goes through ge_username, so the
// profile, ge.toml and (through the game's own rename message) the other
// players all get it.
#include "ge_player_names.h"
namespace {
constexpr uint32_t kCardPlayer = 0x82F610CCu;  // the player the card shows
constexpr uint32_t kCardState = 0x8272C5DCu;   // row / sub-page: 4 handicap, 6 and 7 character list
constexpr uint32_t kCardNameX = 0x8272C608u;   // where the name is drawn (ints, menu units)
constexpr uint32_t kCardNameY = 0x8272C60Cu;
bool g_card_capture = false;   // typing a name on the card
int g_card_release = 0;        // capture over: frames left before the card takes input again
bool g_card_hover = false;
bool g_card_local = false;
int g_card_name_w = 100;       // measured when the name is drawn
int g_card_name_h = 16;
int g_card_arrow = 0;          // arrow pointed at: -1 left, 1 right, 0 none
int g_card_arrow_w = 10;       // measured "<" width
constexpr uint32_t kTextArrowLeft = 0xF0C5u;
constexpr uint32_t kTextArrowRight = 0xF0C6u;
constexpr uint32_t kLeftMask = 0x0202;   // the card's own left / right tests
constexpr uint32_t kRightMask = 0x0101;
constexpr float kArrowGap = 8.0f;        // between the name and an arrow

// Arrow boxes (menu units) for the name at (x, y).
float ArrowLeftX(float x) { return x - kArrowGap - static_cast<float>(g_card_arrow_w); }
// The right arrow stays put while names change length (a click on it must not
// land on the next, shorter name): far enough right for a 15-character name.
constexpr float kNameRoom = 105.0f;
float ArrowRightX(float x) { return x + std::max(kNameRoom, static_cast<float>(g_card_name_w) + kArrowGap); }

// The next (dir 1) or previous (-1) name in the list after the current one.
void CycleName(int dir) {
  constexpr int count = static_cast<int>(sizeof(kGePlayerNames) / sizeof(kGePlayerNames[0]));
  if (count == 0) return;
  const std::string current = GetS("ge_username");
  int index = dir > 0 ? -1 : 0;
  for (int i = 0; i < count; ++i)
    if (current == kGePlayerNames[i]) index = i;
  index = (index + dir + count) % count;
  SetS("ge_username", kGePlayerNames[index]);
  REXKRNL_INFO("GENAME picked '{}' from the name list", kGePlayerNames[index]);
}

// A player is this machine's own when byte +12 of the object at +12 is set (sub_8216C140).
bool LocalPlayer(uint8_t* base, uint32_t player) {
  const uint32_t info = LD32(base, player + 12u);
  return info && base[info + 12u] != 0;
}
}  // namespace

// Is the player the card shows still in the session's list of players (as
// sub_8216C178 goes through it)? The game keeps the pointer when one leaves.
static bool CardPlayerThere(uint8_t* base) {
  constexpr uint32_t kPlayers = 0x8307E930u, kNext = 4;
  const uint32_t shown = LD32(base, kCardPlayer);
  uint32_t p = LD32(base, kPlayers);
  for (int n = 0; p != 0 && n < 64; ++n, p = LD32(base, p + kNext))
    if (p == shown) return true;
  return false;
}

// The card's page (update and draw) when that player has left: the game used
// what was there before and crashed. Back to the lobby page.
extern "C" REX_FUNC(sub_82106358) {
  if (!CardPlayerThere(base)) {
    constexpr uint32_t kNextMenu = 0x8272B364u;
    if (static_cast<int32_t>(LD32(base, kNextMenu)) < 0) {
      REXKRNL_INFO("GELOBBY the player on the card has left: back to the lobby");
      ST32(base, kNextMenu, 31);
    }
    return;
  }
  __imp__sub_82106358(ctx, base);
}
extern "C" REX_FUNC(sub_820FE9E8) {
  if (!CardPlayerThere(base)) return;
  __imp__sub_820FE9E8(ctx, base);
}

// Update, hooked at 0x82106430 (before the card's row handling); true skips the
// rest of the update (jumps to its epilogue).
bool ge_card_update() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (g_card_capture) {
    UpdateCapture();
    if (!g_capture_cvar) {
      // Enter or Esc ended it; keep the pad input swallowed for a moment and
      // until the key is up, so it does not also press Start, A or Back on the card.
      g_card_capture = false;
      g_card_release = 20;  // about a third of a second, and until the keys are up
      ge::SetRebindCapturing(true);
    }
    return true;
  }
  if (g_card_release > 0) {
    if (--g_card_release > 0 || AnyKeyDown()) {
      g_card_release = std::max(g_card_release, 1);
      return true;
    }
    ge::SetRebindCapturing(false);
  }
  g_card_hover = false;
  g_card_arrow = 0;
  const uint32_t player = LD32(base, kCardPlayer);
  g_card_local = player && LocalPlayer(base, player);
  if (!g_card_local || g_capture_cvar) return false;
  const int32_t state = static_cast<int32_t>(LD32(base, kCardState));
  if (state == 4 || state == 6 || state == 7) return false;  // a sub-page is open
  const float x = static_cast<float>(static_cast<int32_t>(LD32(base, kCardNameX)));
  const float y = static_cast<float>(static_cast<int32_t>(LD32(base, kCardNameY)));
  const float cx = LDF32(base, kCursorX), cy = LDF32(base, kCursorY);
  const bool in_row = cy >= y - 6.0f && cy <= y + static_cast<float>(g_card_name_h) + 4.0f;
  if (in_row && cx >= ArrowLeftX(x) - 4.0f && cx < x - 2.0f) g_card_arrow = -1;
  if (in_row && cx > ArrowRightX(x) - 2.0f && cx <= ArrowRightX(x) + g_card_arrow_w + 4.0f) g_card_arrow = 1;
  g_card_hover = !g_card_arrow && in_row && cx >= x - 2.0f && cx <= x + static_cast<float>(g_card_name_w) + 2.0f;
  if ((!g_card_hover && !g_card_arrow) || ButtonPressed(*ctx, base, kBackMask)) return false;
  int step = 0;
  if (g_card_arrow && ButtonPressed(*ctx, base, kSelectMask)) step = g_card_arrow;
  if (ButtonPressed(*ctx, base, kLeftMask)) step = -1;
  if (ButtonPressed(*ctx, base, kRightMask)) step = 1;
  if (step) {
    PlaySelectSound(*ctx, base);
    CycleName(step);
    return true;
  }
  if (g_card_arrow || !ButtonPressed(*ctx, base, kSelectMask)) {
    // On the name: no card row is highlighted (the card would otherwise pick
    // Character), and only the crosshair moves.
    ST32(base, kCardState, 0xFFFFFFFFu);
    ctx->r3.u64 = 0;
    sub_820EC448(*ctx, base);  // the card's crosshair update (its update's tail)
    return true;
  }
  PlaySelectSound(*ctx, base);
  Row r{RowKind::Text, "Player Name:", "ge_username"};
  r.max_len = 15;
  BeginCapture(r);
  g_card_capture = true;
  REXKRNL_INFO("GENAME typing a new name on the player card");
  return true;
}

// Draw, hooked at 0x820FECAC: the card has just turned the player's name
// (player+768) into the wide string it draws, at r1+240 (17 characters).
// While typing, that string shows the name being typed; the name gets the row
// highlight when pointed at or being typed.
void ge_card_name_draw() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (!g_card_local) return;
  const uint32_t text = ctx->r1.u32 + 240u;
  if (g_card_capture) {
    const std::string shown = g_text_buffer.substr(0, 15) + "_";
    for (size_t i = 0; i < shown.size(); ++i) {
      base[text + i * 2] = 0;
      base[text + i * 2 + 1] = static_cast<uint8_t>(shown[i]);
    }
    base[text + shown.size() * 2] = 0;
    base[text + shown.size() * 2 + 1] = 0;
  }
  const PPCContext saved = *ctx;
  {
    GuestFrame frame(*ctx);
    int w = 0, h = 0;
    MeasureText(*ctx, base, frame.sp, text, w, h);
    if (w > 0) g_card_name_w = w;
    if (h > 0) g_card_name_h = h;
    const float x = static_cast<float>(static_cast<int32_t>(LD32(base, kCardNameX)));
    const float y = static_cast<float>(static_cast<int32_t>(LD32(base, kCardNameY)));
    const float pad = LDF32(base, kHighlightPad);
    if (g_card_hover || g_card_capture)
      DrawBox(*ctx, base, 50, x - pad, y - pad, x - pad + g_card_name_w + 4, y - pad + g_card_name_h + 4);
    if (!g_card_capture && EnsureGuestBlocks(base)) {
      SetCustomText(base, kTextArrowLeft, "<");
      SetCustomText(base, kTextArrowRight, ">");
      const uint32_t left = LookupText(*ctx, base, kTextArrowLeft);
      const uint32_t right = LookupText(*ctx, base, kTextArrowRight);
      int aw = 0, ah = 0;
      MeasureText(*ctx, base, frame.sp, left, aw, ah);
      if (aw > 0) g_card_arrow_w = aw;
      const float lx = ArrowLeftX(x), rx = ArrowRightX(x);
      if (g_card_arrow)
        DrawBox(*ctx, base, 50, (g_card_arrow < 0 ? lx : rx) - pad, y - pad,
                (g_card_arrow < 0 ? lx : rx) - pad + g_card_arrow_w + 4, y - pad + g_card_name_h + 4);
      DrawText(*ctx, base, frame.sp, left, lx, y, 255);
      DrawText(*ctx, base, frame.sp, right, rx, y, 255);
    }
  }
  *ctx = saved;
}

// Test pipe (ge_debug_input_file): "TEXT=name" types into the text field being
// edited and presses Enter, without touching the real keyboard.
namespace ge {
void TestEnterText(const std::string& text) {
  if (!g_capture_cvar || !g_capture_text) return;
  g_text_buffer = text.substr(0, static_cast<size_t>(g_capture_max));
  SetS(g_capture_cvar, g_text_buffer);
  EndCapture();
  g_capture_armed = false;
}
}  // namespace ge


// ===================================================== LAN lobby (menu 31) ===
// The page after a match's settings (update sub_82106F50, draw sub_82107690):
// the players' name tabs, the red status line, and on the host a START tab.
//
// What the original game does: a joining player is marked ready to start every
// lobby frame (sub_8217D900(1) at 0x821003C8), and the host's START marks the
// host ready, after which the session starts the match at once. The START tab
// was hard to press (most of it lies under the name tabs' hit area) and there
// was no sign of anything until the level had loaded.
//
// What it does now:
//   - Joining players start not ready. Start (Enter), or the READY tab drawn
//     where the host has START, toggles it. A player's ready flag is the
//     player's synced byte (player+1232, value at +12), so every machine sees it.
//   - Each name tab shows READY, NOT READY or HOST beside the name, here and on
//     the other pages with the names (the host's settings, the player cards).
//   - The host's START works anywhere on the tab, or with Start anywhere on the
//     page, but only once every joining player is ready. It marks the host
//     ready as before, but the session's start (sub_8217FAF0) is held back for
//     3 seconds, so every machine shows "Starting match in 3, 2, 1": the other
//     machines see the host's player become ready (its synced ready byte).
//   - The status line says what is being waited for.
//   - Every machine plays the same music. Most multiplayer levels have no track
//     of their own, and each machine picked one at random (sub_821453C0). Now
//     the host picks it when its countdown starts and sends it in a shared
//     number of its player (player+1804, value at +12, set through
//     sub_82177480) that nothing uses in the lobby; it is set back to 0 a
//     second before the match starts. The other machines read it during the
//     countdown, and every machine plays that track (ge_match_music). A host
//     that sends nothing (an older version) leaves the pick random.
namespace {
constexpr uint32_t kTabHover = 0x82F60FA0u;       // START tab highlighted (set by the page each frame)
constexpr uint32_t kTextLobbyStatus = 0xF0C0u;    // custom texts (see SetCustomText)
constexpr uint32_t kTextReadyTab = 0xF0C1u;
constexpr uint32_t kTextReadyMark = 0xF0C2u;
constexpr uint32_t kTextHostMark = 0xF0C3u;
constexpr uint32_t kTextLayoutHint = 0xF0C8u;    // (0xF0C7 is "Screen Layout:", see ge_str_lookup)
// Under the layout buttons (menu units), clear of the CONFIDENTIAL stamp.
constexpr float kLayoutHintX = 50.0f, kLayoutHintY = 310.0f;
constexpr uint32_t kTextNotReadyMark = 0xF0C4u;
constexpr uint32_t kTextMoreWaiting = 0x9D3Fu;    // the game's "Waiting for more players"
constexpr uint64_t kCountdownMs = 3000;

bool g_client_ready = false;      // this machine's joining player is ready
uint64_t g_countdown_ms = 0;      // host: when its countdown began (0 = none)
uint64_t g_countdown_seen_ms = 0; // joining player: when the countdown bit appeared
uint64_t g_start_refused_ms = 0;  // host: when START was last pressed with somebody not ready
int g_match_track = -1;           // index into the random-music list for the starting match, -1 = random
bool g_track_sent = false;        // host: the track is in its shared number (cleared before the start)
constexpr uint32_t kTrackVar = 1804u;               // host player's shared number carrying the track + 1
constexpr uint32_t kRandomMusicList = 0x82DEEAF0u;  // the multiplayer track ids, ending with 0
bool g_ready_tab_label = false;   // the START tab draw should say READY

uint32_t CustomTextAddr(uint32_t id) { return g_string_block + (id - kCustomBase) * kCustomChars * 2; }

bool IsHost(PPCContext& ctx, uint8_t* base) {
  sub_8215FCA8(ctx, base);
  return ctx.r3.u32 != 0;
}
bool CanStart(PPCContext& ctx, uint8_t* base) {  // enough players for the scenario
  sub_82103278(ctx, base);
  return (ctx.r3.u32 & 0xFF) != 0;
}
uint32_t SlotPlayer(PPCContext& ctx, uint8_t* base, uint32_t slot) {
  ctx.r3.u64 = slot;
  sub_820CA3E8(ctx, base);
  return ctx.r3.u32;
}
uint32_t HostPlayer(PPCContext& ctx, uint8_t* base) {  // as the "Waiting for %s" line finds it
  sub_82151C30(ctx, base);
  return ctx.r3.u32 ? LD32(base, ctx.r3.u32 + 20u) : 0;
}
bool InNetSession(PPCContext& ctx, uint8_t* base);  // below
bool PlayerReady(uint8_t* base, uint32_t player) { return base[player + 1232u + 12u] != 0; }

// Host, after a change of the co-op choice: every guest's READY goes off on its
// own PC (UpdateCoopSeen), and until that has arrived the READY seen here is for
// the choice before. A player who was ready counts again once seen not ready, or
// after kOldGuestMs: v0.9.11 leaves its READY on. One who was not may have pressed
// it just before the change reached him: not for kReadySettleMs.
constexpr uint64_t kReadySettleMs = 1500, kOldGuestMs = 3000;
struct ReadyWait {
  uint32_t player = 0;
  bool was_ready = false;
  uint64_t until = 0;
};
std::array<ReadyWait, ge::mp::kMaxPlayers> g_ready_wait{};

bool ReadyCounts(uint8_t* base, uint32_t player) {
  const bool ready = PlayerReady(base, player);
  for (ReadyWait& w : g_ready_wait) {
    if (w.player != player || GetTickCount64() >= w.until) continue;
    if (!ready && w.was_ready) w.until = 0;  // the change has reached him
    return false;
  }
  return ready;
}

// Joining players (players of the other machines than the host's) not ready yet.
int PlayersNotReady(PPCContext& ctx, uint8_t* base) {
  const bool host = IsHost(ctx, base);
  const uint32_t host_player = HostPlayer(ctx, base);
  int count = 0;
  for (uint32_t slot = 0; slot < ge::mp::kMaxPlayers; ++slot) {
    const uint32_t p = SlotPlayer(ctx, base, slot);
    if (!p || p == host_player) continue;
    if (host && LocalPlayer(base, p)) continue;  // a second player on the host's machine
    if (!ReadyCounts(base, p)) ++count;
  }
  return count;
}

bool CoopLobbyPage(PPCContext& ctx, uint8_t* base, bool& host);  // below
bool OnCoopStart(uint8_t* base);                                 // below
bool g_coop_lobby_page = false;  // the lobby (31) is up as the co-op lobby, with START on the page itself

bool OnStartTab(uint8_t* base) {  // the tab at the page's right edge (menu units)
  if (g_coop_lobby_page) return false;
  const float cx = LDF32(base, kCursorX), cy = LDF32(base, kCursorY);
  return cx >= 383.0f && cy >= 42.0f && cy <= 128.0f;
}

// The host's players ready or not (sub_8217D900): what the other machines see.
void SetHostReady(PPCContext& ctx, uint8_t* base, bool ready) {
  ctx.r3.u64 = ready ? 1 : 0;
  sub_8217D900(ctx, base);
}

// The host's shared number carrying the match's music (track index + 1, 0 = none).
void SetTrackVar(PPCContext& ctx, uint8_t* base, uint32_t value) {
  const uint32_t hp = HostPlayer(ctx, base);
  if (!hp) return;
  ctx.r3.u64 = hp + kTrackVar;
  ctx.r4.u64 = value;
  sub_82177480(ctx, base);
}

void CancelCountdown(PPCContext& ctx, uint8_t* base, const char* why) {
  REXKRNL_INFO("GELOBBY countdown cancelled ({})", why);
  g_countdown_ms = 0;
  SetHostReady(ctx, base, false);
  if (g_track_sent) SetTrackVar(ctx, base, 0);
  g_track_sent = false;
}

// Seconds left to show, 0 = no countdown on this machine.
int CountdownSeconds(PPCContext& ctx, uint8_t* base, bool host) {
  uint64_t began = 0;
  const uint32_t hp = HostPlayer(ctx, base);
  if (host) {
    began = g_countdown_ms;
    if (!began && hp && PlayerReady(base, hp)) return 1;  // counted down; the match is starting
    if (!began) g_match_track = -1;
  } else if (hp && PlayerReady(base, hp)) {
    if (!g_countdown_seen_ms) g_countdown_seen_ms = GetTickCount64();
    began = g_countdown_seen_ms;
    const uint32_t sent = LD32(base, hp + kTrackVar + 12u);
    if (sent != 0 && sent < 1000u && g_match_track != static_cast<int>(sent) - 1) {
      g_match_track = static_cast<int>(sent) - 1;  // kept once the host has cleared it
      REXKRNL_INFO("GELOBBY the host picked music track {}", g_match_track);
    }
  } else {
    g_countdown_seen_ms = 0;
    g_match_track = -1;
  }
  if (!began) return 0;
  const uint64_t elapsed = GetTickCount64() - began;
  return elapsed >= kCountdownMs ? 1 : static_cast<int>((kCountdownMs - elapsed + 999) / 1000);
}

// Text in a colour (RGBA) and size, as the lobby draws its status line: the
// text object gets a position, a colour, a size (sub_8209BBB8; the status line
// is 17) and a wrap width (sub_8209BC18, 400) before it is released, which
// draws it.
void DrawSmallText(PPCContext& ctx, uint8_t* base, uint32_t sp, uint32_t str, float x, float y,
                   uint32_t rgba, float size) {
  ctx.r3.u64 = sp + 0x120;
  ctx.r4.u64 = LD32(base, kFontPtr);
  ctx.r5.u64 = str;
  sub_8209BCD8(ctx, base);
  ctx.r4.u64 = ctx.r3.u64;
  ctx.r3.u64 = sp + 0x130;
  ctx.f1.f64 = x;
  ctx.f2.f64 = y;
  sub_8209BA00(ctx, base);
  ctx.r4.u64 = ctx.r3.u64;
  ctx.r3.u64 = sp + 0x140;
  ctx.r5.u64 = rgba;
  sub_8209BB58(ctx, base);
  ctx.r4.u64 = ctx.r3.u64;
  ctx.r3.u64 = sp + 0x150;
  ctx.f1.f64 = size;
  sub_8209BBB8(ctx, base);
  ctx.r4.u64 = ctx.r3.u64;
  ctx.r3.u64 = sp + 0x160;
  ctx.f1.f64 = 400.0;
  sub_8209BC18(ctx, base);
  for (uint32_t off : {0x160u, 0x150u, 0x140u, 0x130u, 0x120u}) {
    ctx.r3.u64 = sp + off;
    sub_8209B890(ctx, base);
  }
}

// Multiplayer menus: the LAN pages (27 Multiplayer Modes -> 28 Create or Join
// -> 30 the games found -> 29 Create LAN Game, with its option lists in 20) and
// the step from Multiplayer Modes into the local lobby (15) change page without
// a sound, while the local lobby plays its menu sound (199) both ways and the
// game's back steps out of them do too. A page change among these with no sound
// from the game in the last quarter second gets that sound.
std::atomic<uint32_t> g_sounds_played{0};
void MultiplayerMenuSoundTick(uint8_t* base, uint32_t menu) {
  static uint32_t last_menu = 0xFFFFFFFFu;
  static uint32_t last_sounds = 0;
  static int quiet_polls = 0;
  const uint32_t sounds = g_sounds_played.load(std::memory_order_relaxed);
  quiet_polls = sounds != last_sounds ? 0 : quiet_polls + 1;
  last_sounds = sounds;
  auto mp_page = [](uint32_t m) { return m == 15u || m == 20u || (m >= 27u && m <= 30u); };
  const bool silent_change = menu != last_menu && mp_page(menu) && mp_page(last_menu) && quiet_polls >= 15;
  last_menu = menu;
  if (!silent_change || LD32(base, 0x82423E00u) != 90u) return;  // front end only
  PPCContext* ctx; uint8_t* b; getcb(ctx, b); (void)b;
  const PPCContext saved = *ctx;
  {
    GuestFrame frame(*ctx);
    PlaySelectSound(*ctx, base);
  }
  *ctx = saved;
}

void ToggleClientReady(PPCContext& ctx, uint8_t* base) {
  g_client_ready = !g_client_ready;
  PlaySelectSound(ctx, base);
  REXKRNL_INFO("GELOBBY this player is {}", g_client_ready ? "ready" : "not ready");
}
}  // namespace

namespace ge {
// Each controller poll: outside the lobby nothing is pending.
void MatchOptionsTableTick(uint8_t* base);  // below
void MaxPlayersTick(uint8_t* base);         // below
void LobbyNetTick(uint8_t* base, uint32_t menu);  // below
void LobbyPollTick(uint8_t* base, uint32_t menu) {
  MatchOptionsTableTick(base);
  MaxPlayersTick(base);
  MultiplayerMenuSoundTick(base, menu);
  LobbyNetTick(base, menu);
  ge::coop::NetMenuTick(g_countdown_ms != 0);
  // The card went away under a name being typed (the match started): the
  // typing ends as with Esc. It swallows all input, so nothing could be done
  // in the match.
  if ((g_card_capture || g_card_release > 0) && (menu != 37u || LD32(base, 0x82423E00u) != 90u)) {
    if (g_card_capture) REXKRNL_INFO("GENAME the card has closed: the name being typed is dropped");
    EndCapture();
    g_capture_armed = false;
    g_card_capture = false;
    g_card_release = 0;
  }
  if (menu == 31u || menu == 37u) return;
  g_client_ready = false;
  g_countdown_ms = 0;
  g_countdown_seen_ms = 0;
  (void)base;
}
// Test pipe "READY": toggles this machine's ready, as Start does in the lobby.
void TestToggleReady() {
  g_client_ready = !g_client_ready;
  REXKRNL_INFO("GELOBBY this player is {} (test)", g_client_ready ? "ready" : "not ready");
}
}  // namespace ge

// Joining player's every-frame "ready" (0x821003C8, r3 = 1 there): only when the
// player said so.
void ge_client_ready(PPCRegister& r3) { r3.u64 = g_client_ready ? 1 : 0; }

// The host's countdown, every frame of the lobby page and of a player's card.
static void HostCountdownTick(PPCContext& ctx, uint8_t* base) {
  if (!g_countdown_ms) return;
  if (!CanStart(ctx, base)) {
    CancelCountdown(ctx, base, "not enough players");
  } else if (PlayersNotReady(ctx, base) > 0) {
    CancelCountdown(ctx, base, "a player is no longer ready");
  } else if (g_track_sent && GetTickCount64() - g_countdown_ms >= kCountdownMs - 1000) {
    SetTrackVar(ctx, base, 0);  // the others have it; the match starts with the number as it was
    g_track_sent = false;
  } else if (GetTickCount64() - g_countdown_ms >= kCountdownMs) {
    g_countdown_ms = 0;  // the session may start the match now (ge_session_start_gate)
    REXKRNL_INFO("GELOBBY countdown over: starting the match");
  }
}

// Host page, every frame (0x821070E4, before the name-tab test). Runs the
// countdown; true jumps to the page's START handling (0x82107210), which
// highlights the tab and, on select, asks to start (ge_lobby_start_request).
// Start pressed anywhere counts as select there: Start (0x1000 in the menus'
// button bits) is added to the select mask it tests (r17, normally 0xA000).
bool ge_lobby_host_start(PPCRegister& r17) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  HostCountdownTick(*ctx, base);
  if (!OnStartTab(base) && !ButtonPressed(*ctx, base, kStartMask)) return false;
  r17.u64 = r17.u32 | kStartMask;
  return true;
}

// Host page, the name-tab test's answer (0x821070E8, r3 = the cursor is on a
// player's name): the page then only looks at select, so Back did nothing. After
// a co-op mission's debrief the cursor is left on the names, and the host's Back
// seemed dead. True jumps to the page's own Back (0x821071EC). A joining
// player's page and the settings page look at Back there already.
bool ge_lobby_name_back(PPCRegister& r3) {
  if ((r3.u32 & 0xFFu) == 0) return false;
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  const PPCContext saved = *ctx;
  const bool back = ButtonPressed(*ctx, base, kBackMask) && !ButtonPressed(*ctx, base, kSelectMask);
  *ctx = saved;
  return back;
}

// May the host's START be pressed yet (sub_820F3640, asked only there)? The game
// said no for the first 5 seconds of the lobby page: joining players were always
// ready, and START began the match at once. Now it waits for their READY and
// counts down, so a press counts from the start.
extern "C" REX_FUNC(sub_820F3640) {
  (void)base;
  ctx.r3.u64 = 1;
}

// The START handling's start (0x821072C0, before `li r3,1; bl 0x8217D900`):
// enough players and select pressed. True skips the immediate start; the
// countdown starts instead, once every joining player is ready.
bool ge_lobby_start_request() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (g_countdown_ms) return true;
  const int waiting = PlayersNotReady(*ctx, base);
  if (waiting > 0) {
    g_start_refused_ms = GetTickCount64();
    REXKRNL_INFO("GELOBBY START: {} player(s) not ready", waiting);
    return true;
  }
  {  // a co-op mission (the shared number holds the co-op choice) plays its own music
    const uint32_t hp = HostPlayer(*ctx, base);
    if (hp && (LD32(base, hp + kTrackVar + 12u) & 0xF000u) == 0x4000u) {
      g_match_track = -1;
      g_countdown_ms = GetTickCount64();
      SetHostReady(*ctx, base, true);
      REXKRNL_INFO("GELOBBY countdown started (co-op mission)");
      return true;
    }
  }
  int tracks = 0;
  while (tracks < 250 && LD16(base, kRandomMusicList + tracks * 2u) != 0) ++tracks;
  g_match_track = tracks > 0 ? static_cast<int>(GetTickCount64() % static_cast<uint64_t>(tracks)) : -1;
  g_countdown_ms = GetTickCount64();
  SetHostReady(*ctx, base, true);
  if (g_match_track >= 0) {
    SetTrackVar(*ctx, base, static_cast<uint32_t>(g_match_track) + 1u);
    g_track_sent = true;
  }
  REXKRNL_INFO("GELOBBY countdown started (music track {})", g_match_track);
  return true;
}

// Joining player's page, every frame (0x821072D8, before the name-tab test).
// The READY tab (where the host has START) and Start toggle ready; true skips
// the rest of the page's handling for this frame (jumps to 0x8210737C).
bool ge_lobby_client_ready() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (OnStartTab(base)) {
    ST32(base, kTabHover, 1);
    if (ButtonPressed(*ctx, base, kSelectMask) || ButtonPressed(*ctx, base, kStartMask)) ToggleClientReady(*ctx, base);
    return true;
  }
  if (ButtonPressed(*ctx, base, kStartMask)) {
    ToggleClientReady(*ctx, base);
    return true;
  }
  return false;
}

// Status line (draw, 0x8210777C: r28 = the text the page chose). The game's
// "Waiting for more players" stays; otherwise it says what the page waits for.
void ge_lobby_status_text(PPCRegister& r28) {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (!EnsureGuestBlocks(base)) return;
  const PPCContext saved = *ctx;
  std::string text;
  {
    GuestFrame frame(*ctx);
    if (r28.u32 != LookupText(*ctx, base, kTextMoreWaiting)) {
      const bool host = IsHost(*ctx, base);
      const int seconds = CountdownSeconds(*ctx, base, host);
      const int waiting = PlayersNotReady(*ctx, base);
      if (seconds > 0) {
        text = "Starting match in " + std::to_string(seconds);
      } else if (host) {
        if (waiting > 0)
          text = "Waiting for " + std::to_string(waiting) + (waiting == 1 ? " player" : " players") + " to get ready";
      } else if (!g_client_ready) {
        text = "Waiting for you to ready up";
      } else {
        text = waiting > 0 ? "Ready - waiting for the others" : "Ready - waiting for the host to start";
      }
    }
  }
  *ctx = saved;
  if (text.empty()) return;
  SetCustomText(base, kTextLobbyStatus, text);
  r28.u64 = CustomTextAddr(kTextLobbyStatus);
}

// The START tab's label (0x820EACFC: r3 = the "START" text just looked up).
void ge_lobby_tab_label(PPCRegister& r3) {
  if (g_ready_tab_label && g_string_block) r3.u64 = CustomTextAddr(kTextReadyTab);
}

// Draw, after the name tabs of any page that has them (sub_820F5978, in
// ge_mp_players.cpp): READY / NOT READY / HOST on each name. The host sits on
// the match's settings page (29) while the others get ready in the lobby (31),
// so the marks are on every page with the names, not in the lobby alone.
namespace ge {
void DrawReadyMarks(PPCContext& ctx, uint8_t* base) {
  if (!EnsureGuestBlocks(base)) return;
  const PPCContext saved = ctx;
  {
    GuestFrame frame(ctx);
    sub_8215FC88(ctx, base);
    if (ctx.r3.u32 == 4 && InNetSession(ctx, base)) {
      SetCustomText(base, kTextReadyMark, "READY");
      SetCustomText(base, kTextHostMark, "HOST");
      SetCustomText(base, kTextNotReadyMark, "NOT READY");
      const uint32_t host_player = HostPlayer(ctx, base);
      // Name tabs (menu units): two columns, two rows; the mark sits at the
      // left end of the tab, in small letters level with the name, leaving room
      // for long names.
      static const float kTabX[2] = {64.0f, 218.0f};
      static const float kTabY[2] = {47.5f, 69.5f};  // centred on the names
      for (uint32_t slot = 0; slot < ge::mp::kMaxPlayers; ++slot) {
        const uint32_t p = SlotPlayer(ctx, base, slot);
        if (!p) continue;
        uint32_t id = kTextNotReadyMark, color = 0xC83232FFu;  // the status line's red
        if (p == host_player) {
          id = kTextHostMark, color = 0x5A4A2AFFu;
        } else if (ReadyCounts(base, p)) {
          id = kTextReadyMark, color = 0x2E7D32FFu;
        }
        const float y = ge::mp::Large() ? kTabY[0] - ge::mp::kTabUp + ge::mp::kTabRow * (slot >> 1) : kTabY[(slot >> 1) & 1];
        DrawSmallText(ctx, base, frame.sp, LookupText(ctx, base, id), kTabX[slot & 1], y, color, 6.0f);
      }
    }
  }
  ctx = saved;
}
}  // namespace ge

namespace {
void DrawCoopStart(PPCContext& ctx, uint8_t* base, uint32_t sp, bool host);  // below
}
// Draw, after the status line (0x821078B0): the joining player's READY tab, or
// the co-op lobby's START / READY button.
void ge_lobby_draw_extras() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (!EnsureGuestBlocks(base)) return;
  SetCustomText(base, kTextReadyTab, g_client_ready ? "NOT READY" : "READY");
  SetCustomText(base, kTextLayoutHint, "Split requires 2 local players.");
  const PPCContext saved = *ctx;
  {
    GuestFrame frame(*ctx);
    sub_8215FC88(*ctx, base);
    const bool lobby = ctx->r3.u32 == 4;
    const bool host = lobby && IsHost(*ctx, base);
    if (g_coop_lobby_page) {
      DrawCoopStart(*ctx, base, frame.sp, host);
    } else if (lobby && !host && CanStart(*ctx, base)) {
      g_ready_tab_label = true;
      sub_820EACD8(*ctx, base);  // the START tab, labelled READY
      g_ready_tab_label = false;
    }
    if (lobby && !g_coop_lobby_page) {
      // Under "Screen Layout:": the layouts only split the screen between
      // players at this PC; the other PCs' players are never shown here.
      DrawSmallText(*ctx, base, frame.sp, LookupText(*ctx, base, kTextLayoutHint), kLayoutHintX, kLayoutHintY,
                    0x3A3020FFu, 10.0f);
    }
  }
  *ctx = saved;
}

// The session's match start (sub_8217FAF0 entry): held back while the host's
// countdown runs; true jumps to its return (0x8217FB74).
bool ge_session_start_gate() {
  return g_countdown_ms != 0 && GetTickCount64() - g_countdown_ms < kCountdownMs;
}

// A multiplayer level's music (sub_821453C0, at its random pick 0x82145438:
// r30 = the track list, r31 = its length): in a match started from the LAN
// lobby, the track the host picked, so every machine plays the same one.
// True returns r3 (0x82145468).
bool ge_match_music(PPCRegister& r3, PPCRegister& r30, PPCRegister& r31) {
  // A match quit midway leaves the host's track behind: not for a match on this PC.
  if (!rex::kernel::xam::GeNetworkGameActive()) g_match_track = -1;
  if (g_match_track < 0 || static_cast<uint32_t>(g_match_track) >= r31.u32) return false;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  r3.s64 = static_cast<int16_t>(LD16(base, r30.u32 + static_cast<uint32_t>(g_match_track) * 2u));
  REXKRNL_INFO("GELOBBY match music: track {} of {} (id {})", g_match_track, r31.u32, r3.s64);
  return true;
}

// ============================================ Additional Match Options (menu 43) ===
// The host's page of match options (draw sub_820FAD98 -> rows sub_820F2F40,
// update sub_82105308) lists the flags of the match settings byte 0x8272B3BD
// (row i = bit i, texts from the u16 table at 0x8272BDF8), then the
// multiplayer cheats the player has unlocked. The byte and the cheats are
// sent to every machine every lobby frame (sub_820FFC30: the match object's
// +820 = the byte, +876 = cheats 11/12/15/23/24 as bits), so whatever the host
// picks here is what every machine plays with.
//
// Two of its options were out of reach:
//   - Handicaps Allowed (bit 4, 0x10). The game still has it all: with the bit
//     set each player card gets a Handicap row (Health -10 .. +10, the player's
//     synced number player+2064, read into 0x8272B40C[slot] on every machine),
//     match start turns it into each player's damage factor (sub_820EBA68,
//     table 0x8272BD80), and Jaws, Oddjob and Mayday keep their own size
//     (sub_8211E840 shrinks or grows them to the others' size when it is off).
//     The release blanked the row's text id in the table and skips row 4 in the
//     draw and the update; both are put back. Off unless the host turns it on.
//   - No Radar (cheat 23) shows only for players who unlocked the cheat. It is
//     always offered on this page now. Off unless the host turns it on.
// A handicap left over from a match that allowed them counts as Health +0
// while the host does not allow them.
namespace {
constexpr uint32_t kMatchFlags = 0x8272B3BDu;       // match settings byte
constexpr uint8_t kHandicapsAllowed = 0x10u;
constexpr uint32_t kOptionTextTable = 0x8272BDF8u;  // u16 text ids, row i = bit i
constexpr uint16_t kTextHandicapsAllowed = 0x9D46u;
constexpr uint32_t kCheatNoRadar = 23u;
constexpr uint32_t kMenuMatchOptions = 43u;
}  // namespace

namespace ge {
// Each controller poll: the Handicaps Allowed row's text is in the table.
void MatchOptionsTableTick(uint8_t* base) {
  const uint32_t at = kOptionTextTable + 4u * 2u;
  if (LD16(base, at) != kTextHandicapsAllowed) ST16(base, at, kTextHandicapsAllowed);
}
}  // namespace ge

// The rows' draw (sub_820F2F40 entry: r3 = highlighted row, r4 = the page can
// change them). The lobby lists the options read-only and passes row 6 when
// nothing on it is pointed at, which is the first cheat row: a No Radar (or any
// cheat) the host picked showed highlighted there. Read-only rows are never
// highlighted.
void ge_match_option_rows_draw(PPCRegister& r3, PPCRegister& r4) {
  if ((r4.u32 & 0xFFu) == 0) r3.s64 = -1;
}

// Draw (0x820F2FA0) and update (0x82105490): the `beq` after `cmpwi rN,4`
// that skipped the Handicaps Allowed row; true steps over it.
bool ge_match_option_row4() { return true; }

// The page's cheat list (menu init sub_820EF058 / sub_820EF798, after
// `bl 0x820ECD28` = cheat unlocked: r3, cheat r31): No Radar always counts as
// unlocked for the multiplayer match options page.
void ge_match_option_cheat(PPCRegister& r3, PPCRegister& r31) {
  if (r31.u32 != kCheatNoRadar || r3.u32 != 0) return;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  const uint32_t current = LD32(base, 0x8272B35Cu), requested = LD32(base, 0x8272B360u);
  if (current != kMenuMatchOptions && requested != kMenuMatchOptions) return;
  r3.u64 = 1;
}

// A player's damage factor at match start (sub_820EBA68, after its `lfsx f1`):
// Health +0 unless the match allows handicaps.
void ge_match_handicap_factor(PPCRegister& f1) {
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  const bool allowed = (base[kMatchFlags] & kHandicapsAllowed) != 0;
  if (!allowed) f1.f64 = 1.0;
  REXKRNL_INFO("GEMATCH player damage factor {:.3f} (handicaps {})", f1.f64, allowed ? "allowed" : "off");
}

// Every sound the game starts (sub_82144920) is counted for
// MultiplayerMenuSoundTick.
extern "C" REX_FUNC(sub_82144920) {
  g_sounds_played.fetch_add(1, std::memory_order_relaxed);
  __imp__sub_82144920(ctx, base);
}

// ======================================== Online co-op: the lobby choice ===
// The System Link settings page (menu 29: update sub_82100738; its rows are
// drawn by sub_82100E00 with r4 = 1) and the lobby that follows (menu 31: the
// same rows with r4 = 0, read-only).
//
// Co-op is the last choice on the host's Scenario list (menu 20, below). With it
// picked there is one page for everything, the lobby (31): the settings page
// passes on to it at once, and a mission comes back to it. The host changes the
// settings there: Max Players, Scenario, Mission (the 20 solo missions: select or
// right for the next, left for the one before), Difficulty, Respawns, Pickups and
// Friendly Fire, in place of Game Length, Level, Weapons and the match options,
// which a co-op mission does not use. Everybody else sees the same page and can
// only ready up. START (the others: READY) is at the page's bottom right, grey
// until everybody is ready; Start on a pad and Enter press it from anywhere.
// Scenario opens the list again; any other choice there turns co-op off and goes
// to the settings page. To the game itself co-op is Normal with No Limit, so no
// match clock or kill limit can end a mission.
//
// The other PCs learn the choice from the host's player in the match: its
// shared number (player+1804, value at +12, set with sub_82177480), the one
// that carries the match music during the LAN lobby's countdown (above). While
// co-op is on it holds 0x4000 | respawns << 9 | mission << 4 | separate
// pickups << 2 | friendly fire << 3 | difficulty (respawns: the index in
// kCoopRespawns, 0 = unlimited; 0 in a field is the default, as before those
// rows. Friendly fire is the other way round: v0.9.11 sends 0 there and has none,
// and leaves the bit alone when it comes). Music track numbers
// are under 1000 and a co-op match sends none (each mission has its own music),
// so the two never meet. The stage start reads it on every PC (ge_coop.cpp).
namespace {
struct CoopMission {
  const char* name;
  uint32_t stage;
};
constexpr CoopMission kCoopMissions[] = {
    {"Dam", 33},      {"Facility", 34}, {"Runway", 35},  {"Surface", 36},  {"Bunker", 9},
    {"Silo", 20},     {"Frigate", 26},  {"Surface 2", 43}, {"Bunker 2", 27}, {"Statue", 22},
    {"Archives", 24}, {"Streets", 29},  {"Depot", 30},   {"Train", 25},    {"Jungle", 37},
    {"Control", 23},  {"Caverns", 39},  {"Cradle", 41},  {"Aztec", 28},    {"Egyptian", 32},
};
constexpr int kCoopMissionCount = static_cast<int>(sizeof(kCoopMissions) / sizeof(kCoopMissions[0]));
constexpr const char* kCoopDifficulties[] = {"Agent", "Secret Agent", "00 Agent"};
constexpr int kCoopDifficultyCount = 3;
// Respawns per Bond (-1 unlimited); a Bond with none left stays down.
struct CoopRespawns {
  const char* name;
  int count;
};
constexpr CoopRespawns kCoopRespawns[] = {{"Unlimited", -1}, {"None", 0}, {"1", 1}, {"2", 2},
                                          {"3", 3},          {"5", 5},    {"10", 10}};
constexpr int kCoopRespawnCount = static_cast<int>(sizeof(kCoopRespawns) / sizeof(kCoopRespawns[0]));
constexpr const char* kCoopPickups[] = {"Shared", "Separate"};
constexpr const char* kCoopFriendlyFire[] = {"Off", "On"};
constexpr uint32_t kCoopVarTag = 0x4000u, kCoopVarTagMask = 0xF000u;
constexpr uint32_t kMatchMaxPlayers = 0x82F61080u;  // synced to the other PCs by the lobby
constexpr uint32_t kMatchScenario = 0x82F61084u;
constexpr uint32_t kPlayersHere = 0x82F6107Cu;      // players in the lobby
constexpr uint32_t kMatchLength = 0x8272B420u;      // game length row (0 = No Limit)
constexpr uint32_t kLobbyHover = 0x82F610D0u;       // settings page: the game's hovered row
constexpr float kLobbyRowY0 = 115.0f, kLobbyRowStep = 20.0f;
constexpr float kLobbyLabelX = 50.0f, kLobbyValueX = 160.0f;
constexpr float kLobbyValueGap = 12.0f;    // least space between a label and its value
constexpr float kLobbyRowsRight = 388.0f;  // right of it: the NEXT / PREVIOUS tabs
constexpr float kLobbyRowsTop = 95.0f;     // above it: the players' name tabs
constexpr int kMatchNoteRow = 6;           // "Recommended Max:": under "N More Options Selected"
constexpr const char* kCoopScenario = "Co-op Campaign (Experimental)";  // on the Scenario list
constexpr const char* kCoopScenarioShort = "Co-op (Experimental)";       // on the page and in the lobby, clear of the crest
constexpr uint32_t kMenuRequest = 0x8272B364u;  // the page to open next
constexpr uint32_t kMenuScenario = 20u;         // the Scenario list
constexpr uint32_t kTxtCoopFirst = 0xF0A0u;  // 0xF0A0..0xF0AF: the co-op rows' texts
constexpr uint32_t kTxtMaxPlayers = 0x9D37u;  // the game's "Max Players:"

bool g_coop_on = false;  // the host's choice (kept for the next match)
int g_coop_mission = 0, g_coop_difficulty = 0;
int g_coop_respawns = 0;            // index in kCoopRespawns
bool g_coop_separate_pickups = false;
bool g_coop_friendly_fire = true;
uint32_t g_coop_seen = 0;  // the host's shared number as this PC last read it
uint32_t g_coop_last = 0;      // ... the last co-op choice in it, kept through a mission (g_coop_seen is not)
bool g_coop_session = false;   // joining player: this session is a co-op one, also in a mission's debrief
uint32_t g_host_choice = 0;    // host: the choice as last published, kept through a mission
bool g_host_gone = false;      // the host of a co-op lobby went away: this PC has left it too
constexpr uint32_t kTextHostGone = 0xF0C9u;
constexpr uint32_t kSessionState = 0x8307C848u;   // 0 none, 4 in a session (sub_8215FC88)
constexpr uint32_t kSessionLeave = 0x8307C858u;   // leave at the end of this network update (see ge_host_change.cpp)
constexpr uint32_t kSessionLost = 0x82F61020u;    // byte: the LAN pages go back to Multiplayer Modes (sub_820FFC30)
constexpr uint32_t kMessageLost = 14u;            // the game's message "Lost connection to match"

enum CoopAction { kActNone, kActMaxPlayers, kActScenario, kActMission, kActDifficulty, kActRespawns, kActPickups, kActFriendlyFire };
struct CoopRow {
  std::string label;   // empty: the game's own text kTxtMaxPlayers
  std::string value;
  CoopAction action;
};

uint32_t CoopVarValue() {
  return g_coop_on ? kCoopVarTag | static_cast<uint32_t>(g_coop_respawns) << 9 |
                         static_cast<uint32_t>(g_coop_mission) << 4 | (g_coop_separate_pickups ? 4u : 0u) |
                         (g_coop_friendly_fire ? 8u : 0u) |
                         static_cast<uint32_t>(g_coop_difficulty)
                   : 0u;
}
bool CoopVarOn(uint32_t v) { return (v & kCoopVarTagMask) == kCoopVarTag; }
int CoopVarMission(uint32_t v) { return std::clamp(static_cast<int>((v >> 4) & 0x1F), 0, kCoopMissionCount - 1); }
int CoopVarDifficulty(uint32_t v) { return std::clamp(static_cast<int>(v & 0x3), 0, kCoopDifficultyCount - 1); }
int CoopVarRespawns(uint32_t v) { return std::clamp(static_cast<int>((v >> 9) & 0x7), 0, kCoopRespawnCount - 1); }
bool CoopVarSeparatePickups(uint32_t v) { return (v & 4u) != 0; }
bool CoopVarFriendlyFire(uint32_t v) { return (v & 8u) != 0; }

bool InNetSession(PPCContext& ctx, uint8_t* base) {
  sub_82160588(ctx, base);
  return ctx.r3.u32 != 0;
}
uint32_t ReadHostVar(PPCContext& ctx, uint8_t* base, bool& ok) {
  const uint32_t hp = HostPlayer(ctx, base);
  ok = hp != 0;
  return hp ? LD32(base, hp + kTrackVar + 12u) : 0u;
}

// Joining player, every frame of the lobby page and of a player's card: the
// host's co-op choice. The match's start sets the host's number back to 0 (and
// its "ready" with it) while this PC may still be on the page for a frame or
// two; taken as "co-op off", this PC loaded another level than the others and
// the games crashed (2026-12-27). So a 0 counts only once the host has not been
// ready for a while. (A match without co-op has its music track there then.)
void UpdateCoopSeen(PPCContext& ctx, uint8_t* base) {
  static uint64_t host_ready_ms = 0;
  constexpr uint64_t kStartResetMs = 3000;
  const uint32_t hp = HostPlayer(ctx, base);
  if (hp == 0) return;
  const uint64_t now = GetTickCount64();
  if (PlayerReady(base, hp)) host_ready_ms = now;
  const uint32_t read = LD32(base, hp + kTrackVar + 12u);
  if (read == 0 && CoopVarOn(g_coop_seen) && host_ready_ms != 0 && now - host_ready_ms < kStartResetMs) return;
  if (read != g_coop_seen && (CoopVarOn(read) || CoopVarOn(g_coop_seen))) {
    REXKRNL_INFO("GECOOP lobby: the host's choice is now co-op {} ({}, {}, respawns {}, pickups {}, friendly fire {})",
                 CoopVarOn(read) ? "on" : "off", kCoopMissions[CoopVarMission(read)].name,
                 kCoopDifficulties[CoopVarDifficulty(read)], kCoopRespawns[CoopVarRespawns(read)].name,
                 kCoopPickups[CoopVarSeparatePickups(read) ? 1 : 0], kCoopFriendlyFire[CoopVarFriendlyFire(read) ? 1 : 0]);
  }
  if (CoopVarOn(read)) {
    // Ready for another mission than this one. (The first choice read after a
    // mission is no change if it is the same one.)
    if (read != g_coop_last && g_client_ready) {
      g_client_ready = false;
      REXKRNL_INFO("GECOOP lobby: the host's choice changed, this player is not ready any more");
    }
    g_coop_last = read;
    g_coop_session = true;
  } else if (CoopVarOn(g_coop_seen)) {
    g_coop_last = 0;
    g_coop_session = false;
  }
  g_coop_seen = read;
}

// suggested: the player count the chosen level suits when the host's limit is
// over it (0: nothing to say).
std::vector<CoopRow> BuildCoopRows(bool editable, uint32_t v, uint32_t max_players, uint32_t suggested) {
  std::vector<CoopRow> rows;
  const bool on = CoopVarOn(v);
  if (editable && !on) {
    if (suggested != 0) rows.push_back({"Recommended Max:", fmt::format("{}", suggested), kActNone});
    return rows;
  }
  if (!on) return rows;
  const std::string mission = kCoopMissions[CoopVarMission(v)].name;
  const std::string difficulty = kCoopDifficulties[CoopVarDifficulty(v)];
  const std::string respawns = kCoopRespawns[CoopVarRespawns(v)].name;
  const std::string pickups = kCoopPickups[CoopVarSeparatePickups(v) ? 1 : 0];
  rows.push_back({"", std::to_string(max_players), kActMaxPlayers});
  rows.push_back({"Scenario:", kCoopScenarioShort, kActScenario});
  rows.push_back({"Mission:", mission, kActMission});
  rows.push_back({"Difficulty:", difficulty, kActDifficulty});
  rows.push_back({"Respawns:", respawns, kActRespawns});
  rows.push_back({"Pickups:", pickups, kActPickups});
  rows.push_back({"Friendly Fire:", kCoopFriendlyFire[CoopVarFriendlyFire(v) ? 1 : 0], kActFriendlyFire});
  if (!editable)
    for (CoopRow& r : rows) r.action = kActNone;
  return rows;
}

// Row y of row i of a list: without co-op, the note sits under the game's rows.
float CoopRowY(bool on, int i) {
  return kLobbyRowY0 + kLobbyRowStep * static_cast<float>(on ? i : kMatchNoteRow + i);
}

// The row the cursor points at, as the game's page decides it: a row reaches
// from the previous row's text to its own text's bottom (row y + 20).
int CoopRowAtCursor(uint8_t* base, bool on, int count) {
  const float x = LDF32(base, kCursorX), y = LDF32(base, kCursorY);
  if (x > kLobbyRowsRight || y < kLobbyRowsTop) return -1;
  for (int i = 0; i < count; ++i) {
    const float row = CoopRowY(on, i);
    const float top = (on && i == 0) ? kLobbyRowsTop : row;
    if (y > top && y <= row + kLobbyRowStep) return i;
  }
  return -1;
}

void DrawCoopRows(PPCContext& ctx, uint8_t* base, const std::vector<CoopRow>& rows, bool on, int hover,
                  uint32_t alpha) {
  if (!EnsureGuestBlocks(base)) return;
  GuestFrame frame(ctx);
  // The values move right of the widest label if one is wider than the game's label column.
  float value_x = kLobbyValueX;
  std::vector<float> widths;
  for (size_t i = 0; i < rows.size(); ++i) {
    const CoopRow& r = rows[i];
    const uint32_t label_id = kTxtCoopFirst + static_cast<uint32_t>(i) * 2;
    if (!r.label.empty()) SetCustomText(base, label_id, r.label);
    SetCustomText(base, label_id + 1, r.value);
    int w = 0, h = 0;
    MeasureText(ctx, base, frame.sp, LookupText(ctx, base, r.label.empty() ? kTxtMaxPlayers : label_id), w, h);
    widths.push_back(static_cast<float>(w));
    value_x = std::max(value_x, kLobbyLabelX + widths.back() + kLobbyValueGap);
  }
  for (size_t i = 0; i < rows.size(); ++i) {
    const uint32_t label_id = kTxtCoopFirst + static_cast<uint32_t>(i) * 2;
    const uint32_t label = LookupText(ctx, base, rows[i].label.empty() ? kTxtMaxPlayers : label_id);
    const float y = CoopRowY(on, static_cast<int>(i));
    if (static_cast<int>(i) == hover && rows[i].action != kActNone) {  // as the page highlights its rows (sub_8213E018 there)
      DrawBox(ctx, base, 50, 48.0f, y - 1.0f, 53.0f + widths[i], y + 14.0f);
    }
    const uint32_t shade = rows[i].action == kActNone ? 112u : alpha;  // a note, not a setting
    DrawText(ctx, base, frame.sp, label, kLobbyLabelX, y, shade);
    DrawText(ctx, base, frame.sp, LookupText(ctx, base, label_id + 1), value_x, y, shade);
  }
}

// Host: the choice is another one than before. The guests' READY was for that
// one (ReadyCounts), and so was a countdown.
void CheckChoiceChanged(PPCContext& ctx, uint8_t* base) {
  const uint32_t want = CoopVarValue();
  if (want == g_host_choice) return;
  g_host_choice = want;
  if (!CoopVarOn(want)) return;
  const PPCContext saved = ctx;
  {
    GuestFrame frame(ctx);
    const uint64_t now = GetTickCount64();
    const uint32_t host_player = HostPlayer(ctx, base);
    int ready = 0;
    for (uint32_t slot = 0; slot < ge::mp::kMaxPlayers; ++slot) {
      const uint32_t p = SlotPlayer(ctx, base, slot);
      g_ready_wait[slot] = {};
      if (!p || p == host_player) continue;
      const bool was = PlayerReady(base, p);
      g_ready_wait[slot] = {p, was, now + (was ? kOldGuestMs : kReadySettleMs)};
      if (was) ++ready;
    }
    if (ready > 0) REXKRNL_INFO("GECOOP lobby: the choice changed, {} ready player(s) have to ready up again", ready);
    if (g_countdown_ms) CancelCountdown(ctx, base, "the co-op choice changed");
  }
  ctx = saved;
}

// The host's shared number, which the other PCs read (left alone while co-op
// is off). A match resets it: the lobby after one sets it again.
void PublishCoopChoice(PPCContext& ctx, uint8_t* base) {
  CheckChoiceChanged(ctx, base);
  bool ok = false;
  const uint32_t cur = ReadHostVar(ctx, base, ok);
  const uint32_t want = CoopVarValue();
  if (ok && (g_coop_on ? cur != want : CoopVarOn(cur))) {
    SetTrackVar(ctx, base, want);
    // The shared number takes values in its range only (sub_82177480 checks
    // it): log the range with what now reads back.
    const uint32_t hp = HostPlayer(ctx, base);
    const uint32_t desc = hp ? LD32(base, hp + kTrackVar + 20u) : 0u;
    REXKRNL_INFO("GECOOP lobby: co-op {} ({}, {}, respawns {}, pickups {}, friendly fire {}): sent {:04X}, reads {:04X} (range {}..{})",
                 g_coop_on ? "on" : "off", kCoopMissions[g_coop_mission].name, kCoopDifficulties[g_coop_difficulty],
                 kCoopRespawns[g_coop_respawns].name, kCoopPickups[g_coop_separate_pickups ? 1 : 0],
                 kCoopFriendlyFire[g_coop_friendly_fire ? 1 : 0], want,
                 hp ? LD32(base, hp + kTrackVar + 12u) : 0u, desc ? int32_t(LD32(base, desc + 32u)) : 0,
                 desc ? int32_t(LD32(base, desc + 36u)) : 0);
  }
}

// Co-op on: a Normal match with no time or kill limit (sub_820F6680 sets the
// scenario and its rules, as the Scenario list does).
void KeepCoopMatchRules(PPCContext& ctx, uint8_t* base) {
  if (LD32(base, kMatchScenario) != 0) {
    ctx.r3.u64 = 0;
    sub_820F6680(ctx, base);
  }
  // No cheats of a match (No Radar and the like) either: with one on, the game
  // does not save a finished mission. The other PCs take the host's.
  constexpr uint32_t kCheatsOn = 0x82F60FB8u;
  if (LD32(base, kCheatsOn) != 0) {
    ctx.r3.u64 = 0;
    sub_820EB1C0(ctx, base);
    REXKRNL_INFO("GECOOP lobby: the match cheats are off for co-op");
  }
  if (LD32(base, kMatchLength) != 0) ST32(base, kMatchLength, 0);
  if (LD32(base, kMatchMaxPlayers) > ge::mp::kClassicPlayers) ST32(base, kMatchMaxPlayers, ge::mp::kClassicPlayers);
}

// The match's own settings from before co-op was turned on, put back when it is
// turned off again.
struct MatchBefore {
  bool kept = false;
  uint32_t scenario = 0, length = 0, max_players = 0, cheats = 0;
} g_before_coop;
void KeepMatchBefore(PPCContext& ctx, uint8_t* base) {
  sub_820EB128(ctx, base);  // the match cheats that are on, as bits
  g_before_coop = {true, LD32(base, kMatchScenario), LD32(base, kMatchLength), LD32(base, kMatchMaxPlayers),
                   ctx.r3.u32};
}
void PutMatchBack(PPCContext& ctx, uint8_t* base) {
  if (!g_before_coop.kept) return;
  g_before_coop.kept = false;
  if (LD32(base, kMatchScenario) != g_before_coop.scenario) {
    ctx.r3.u64 = g_before_coop.scenario;
    sub_820F6680(ctx, base);
  }
  ST32(base, kMatchLength, g_before_coop.length);
  // More than four only while nobody else is here: the ones who joined co-op
  // are in a match made for four.
  const uint32_t here = LD32(base, kPlayersHere);
  uint32_t most = std::max(g_before_coop.max_players, here);
  if (here > 1) most = std::min<uint32_t>(most, std::max<uint32_t>(ge::mp::kClassicPlayers, here));
  ST32(base, kMatchMaxPlayers, most);
  ctx.r3.u64 = g_before_coop.cheats;
  sub_820EB1C0(ctx, base);
}
}  // namespace

// Rows of the System Link settings page and lobby (r3 = the hovered row,
// r4 = editable). Outside a network session (split screen) they stay as they were.
namespace ge {
void MaxPlayersTick(uint8_t* base) { ge::mp::MenuTick(base, g_coop_on); }

// Each controller poll, in the menus: the parts of the lobby that have to run
// whichever of its pages is open.
void LobbyNetTick(uint8_t* base, uint32_t menu) {
  if (LD32(base, 0x82423E00u) != 90u) return;
  if (LD32(base, kSessionState) == 0) {  // in no session: nothing of the last one counts for the next
    g_coop_seen = g_coop_last = g_host_choice = 0;
    g_coop_session = false;
    g_ready_wait.fill({});
  } else if (LD32(base, kSessionLeave) == 0) {
    g_host_gone = false;  // in another one
  }
  const bool lobby = menu == 31u || menu == 37u;
  if (!lobby && !g_countdown_ms) return;
  PPCContext* ctx; uint8_t* b; getcb(ctx, b); (void)b;
  const PPCContext saved = *ctx;
  {
    GuestFrame frame(*ctx);
    if (InNetSession(*ctx, base)) {
      const bool host = IsHost(*ctx, base);
      if (host && !lobby) {
        // Back on the lobby page. The host's "ready" stayed and the match
        // started at once.
        CancelCountdown(*ctx, base, "the host has left the lobby page");
      } else if (host && menu == 37u) {
        HostCountdownTick(*ctx, base);
      } else if (!host) {
        UpdateCoopSeen(*ctx, base);
        // Co-op left on from a match this PC hosted earlier: if it becomes the
        // host of this one, the lobby stays what it was.
        if (g_coop_on) REXKRNL_INFO("GECOOP lobby: in another host's match, this PC's own co-op choice is off");
        g_coop_on = false;
      }
    }
  }
  *ctx = saved;
}

// The host of this session is gone and the game is about to make another PC its
// host (ge_host_change.cpp). True: it was a co-op lobby (or the debrief before
// it), which ends with its host; this PC leaves it, and says why.
bool CoopLobbyHostGone(uint8_t* base) {
  const bool coop = g_coop_session || CoopVarOn(g_coop_seen);
  if (!coop || LD32(base, 0x82423E00u) != 90u) {  // in a mission the host is replaced, and the lobby after it is the new host's
    g_coop_session = false;
    g_coop_last = 0;
    return false;
  }
  g_host_gone = true;
  if (EnsureGuestBlocks(base)) SetCustomText(base, kTextHostGone, "The host has left");
  return true;
}
}  // namespace ge

// The text of a network message (r3 = its number; shown for 4 seconds over any
// menu by sub_820F4610): what became of the connection is known here.
extern "C" REX_FUNC(sub_820F31C8) {
  if (ctx.r3.u32 == kMessageLost && g_host_gone && g_string_block) {
    ctx.r3.u64 = kTextHostGone;
    return;
  }
  __imp__sub_820F31C8(ctx, base);
}

extern "C" REX_FUNC(sub_82100E00) {
  const PPCContext entry = ctx;
  const bool settings_page = (ctx.r4.u32 & 0xFFu) != 0;
  const bool net = InNetSession(ctx, base);
  const bool host = net && IsHost(ctx, base);
  const bool editable = settings_page || (host && g_coop_on);  // the co-op lobby is the host's settings page too
  uint32_t v = 0;
  if (host) {
    v = CoopVarValue();
    PublishCoopChoice(ctx, base);  // the lobby page (menu 31) too
  } else if (net) {
    UpdateCoopSeen(ctx, base);
    v = g_coop_seen;
  }
  const uint32_t max_players = LD32(base, kMatchMaxPlayers);
  ctx = entry;
  if (!net || (!CoopVarOn(v) && !(editable && host))) {
    __imp__sub_82100E00(ctx, base);
    return;
  }
  const std::vector<CoopRow> rows = BuildCoopRows(editable && host, v, max_players, ge::mp::SuggestedPlayers(base));
  const bool on = CoopVarOn(v);
  if (!on) __imp__sub_82100E00(ctx, base);  // the game's rows, then the note under them
  const int hover = editable ? CoopRowAtCursor(base, on, static_cast<int>(rows.size())) : -1;
  DrawCoopRows(ctx, base, rows, on, hover, editable ? 255u : 112u);
  ctx = entry;
}

// ---------------------------------------------------------- the co-op lobby ---
namespace ge::coop { extern bool g_swallow_buttons; }  // ge_coop.cpp: the game's page sees no button this frame
namespace {
constexpr uint32_t kMenuLobby = 31u;
constexpr uint32_t kTxtCoopStart = 0xF0CAu, kTxtCoopStartNote = 0xF0CBu;
constexpr uint32_t kPopPages = 0x82F61014u, kPopTo = 0x82F61018u, kPopOver = 0x82F6101Cu;  // back: how many pages, else where
constexpr uint32_t kLayoutShown = 0x82F60AD8u;  // four bytes: which screen layouts the page offers
// The button: the page's bottom right corner (menu units).
constexpr float kStartX0 = 262.0f, kStartX1 = 380.0f, kStartY0 = 284.0f, kStartY1 = 310.0f;
constexpr float kStartNoteY = 263.0f;
constexpr uint64_t kStartNoteMs = 3500, kLeaveAskMs = 3500;
bool g_coop_start_hover = false;
bool g_coop_page_was = false;    // host: the co-op lobby was up (co-op turned off: back to the settings page)
uint64_t g_leave_asked_ms = 0;   // host: Back pressed once with others here

bool CoopLobbyPage(PPCContext& ctx, uint8_t* base, bool& host) {
  host = false;
  if (!InNetSession(ctx, base)) return false;
  sub_8215FC88(ctx, base);
  if (ctx.r3.u32 != 4) return false;  // still connecting
  host = IsHost(ctx, base);
  if (!host) UpdateCoopSeen(ctx, base);
  return host ? g_coop_on : CoopVarOn(g_coop_seen);
}
bool OnCoopStart(uint8_t* base) {
  const float x = LDF32(base, kCursorX), y = LDF32(base, kCursorY);
  return x >= kStartX0 && x <= kStartX1 && y >= kStartY0 && y <= kStartY1;
}

// START on the host, READY on the others.
void DrawCoopStart(PPCContext& ctx, uint8_t* base, uint32_t sp, bool host) {
  const bool counting = CountdownSeconds(ctx, base, host) > 0;
  const bool enough = CanStart(ctx, base);
  const bool lit = host ? counting || (enough && PlayersNotReady(ctx, base) == 0) : !counting;
  SetCustomText(base, kTxtCoopStart, host ? "START" : g_client_ready ? "CANCEL READY" : "READY");
  const uint32_t text = LookupText(ctx, base, kTxtCoopStart);
  int w = 0, h = 0;
  MeasureText(ctx, base, sp, text, w, h);
  DrawBox(ctx, base, lit ? (g_coop_start_hover ? 110 : 60) : 25, kStartX0, kStartY0, kStartX1, kStartY1);
  const uint32_t edge = lit ? 200 : 60;
  DrawBox(ctx, base, edge, kStartX0, kStartY0, kStartX1, kStartY0 + 1.0f);
  DrawBox(ctx, base, edge, kStartX0, kStartY1 - 1.0f, kStartX1, kStartY1);
  DrawBox(ctx, base, edge, kStartX0, kStartY0, kStartX0 + 1.0f, kStartY1);
  DrawBox(ctx, base, edge, kStartX1 - 1.0f, kStartY0, kStartX1, kStartY1);
  DrawText(ctx, base, sp, text, (kStartX0 + kStartX1 - static_cast<float>(w)) * 0.5f, kStartY0 + 6.0f, lit ? 255u : 90u);
  // What a press that did nothing was about, over the button for a moment.
  const uint64_t now = GetTickCount64();
  std::string note;
  if (host && g_leave_asked_ms != 0 && now - g_leave_asked_ms < kLeaveAskMs)
    note = "Press Back again to close the lobby";
  else if (host && !counting && g_start_refused_ms != 0 && now - g_start_refused_ms < kStartNoteMs && !lit)
    note = enough ? "Waiting for players to be ready" : "Waiting for more players";
  if (note.empty()) return;
  SetCustomText(base, kTxtCoopStartNote, note);
  const uint32_t line = LookupText(ctx, base, kTxtCoopStartNote);
  const float size = LDF32(base, 0x8272C7D8u);  // the status line's
  MeasureText(ctx, base, sp, line, w, h, size);
  const float x = kStartX1 - 6.0f - static_cast<float>(w);
  DrawBox(ctx, base, 215, x - 5.0f, kStartNoteY - 3.0f, kStartX1, kStartNoteY + static_cast<float>(h) + 3.0f);
  DrawSmallText(ctx, base, sp, line, x, kStartNoteY, 0xF0E8D0FFu, size);
}

void ChangeCoopRow(PPCContext& ctx, uint8_t* base, CoopAction action, int dir, bool select) {
  switch (action) {
    case kActScenario:  // left and right do nothing here
      if (!select) return;
      ST32(base, kMenuRequest, kMenuScenario);
      break;
    case kActMaxPlayers: {
      const uint32_t n = LD32(base, kMatchMaxPlayers);
      const uint32_t least = std::clamp(LD32(base, kPlayersHere), 2u, 4u);  // not below who is here
      ST32(base, kMatchMaxPlayers, dir > 0 ? (n >= 4 ? least : n + 1) : (n <= least ? 4 : n - 1));
      break;
    }
    case kActMission:
      g_coop_mission = (g_coop_mission + dir + kCoopMissionCount) % kCoopMissionCount;
      break;
    case kActDifficulty:
      g_coop_difficulty = (g_coop_difficulty + dir + kCoopDifficultyCount) % kCoopDifficultyCount;
      break;
    case kActRespawns:
      g_coop_respawns = (g_coop_respawns + dir + kCoopRespawnCount) % kCoopRespawnCount;
      break;
    case kActPickups:
      g_coop_separate_pickups = !g_coop_separate_pickups;
      break;
    case kActFriendlyFire:
      g_coop_friendly_fire = !g_coop_friendly_fire;
      break;
    case kActNone:
      return;
  }
  PlaySelectSound(ctx, base);
}

// Back on the host: ends the match for everybody, as Back on the settings page
// does (0x82100978), so it asks when others are here.
void LeaveCoopLobby(PPCContext& ctx, uint8_t* base) {
  if (g_countdown_ms) {
    CancelCountdown(ctx, base, "Back pressed");
    PlaySelectSound(ctx, base);
    return;
  }
  const uint64_t now = GetTickCount64();
  if (LD32(base, kPlayersHere) > 1 && (g_leave_asked_ms == 0 || now - g_leave_asked_ms > kLeaveAskMs)) {
    g_leave_asked_ms = now;
    PlaySelectSound(ctx, base);
    return;
  }
  g_leave_asked_ms = 0;
  g_coop_page_was = false;
  REXKRNL_INFO("GECOOP lobby: the host closes it");
  sub_82160DE0(ctx, base);
  sub_82160588(ctx, base);
  ST32(base, kPopPages, 2);  // the settings page and this one
  ST32(base, kPopTo, ctx.r3.u32 == 2 ? 38u : 28u);
}

// A press the co-op lobby takes itself. False: the game's page may have it (the
// names open a player card, PREVIOUS and Back leave a match someone joined).
bool CoopLobbyInput(PPCContext& ctx, uint8_t* base, bool host) {
  const bool select = ButtonPressed(ctx, base, kSelectMask);
  const bool start = ButtonPressed(ctx, base, kStartMask);
  const bool back = ButtonPressed(ctx, base, kBackMask) && !select;
  g_coop_start_hover = OnCoopStart(base);
  if (start || (select && g_coop_start_hover)) {
    g_leave_asked_ms = 0;
    if (!host) {
      ToggleClientReady(ctx, base);
    } else if (!CanStart(ctx, base)) {
      g_start_refused_ms = GetTickCount64();
      PlaySelectSound(ctx, base);
    } else {
      ge_lobby_start_request();
      PlaySelectSound(ctx, base);
    }
    return true;
  }
  const bool previous = select && OnPreviousTab(base);
  if (back || previous) {
    if (host) LeaveCoopLobby(ctx, base);
    return host;
  }
  if (select || !host) {
    sub_820EB5E8(ctx, base);  // the cursor is on the names
    if ((ctx.r3.u32 & 0xFFu) != 0) return false;
  }
  if (!host || g_countdown_ms) return true;
  const std::vector<CoopRow> rows = BuildCoopRows(true, CoopVarValue(), LD32(base, kMatchMaxPlayers), 0);
  const int row = CoopRowAtCursor(base, true, static_cast<int>(rows.size()));
  if (row < 0) return true;
  const int step = select ? 1 : ButtonPressed(ctx, base, 0x0202) ? -1 : ButtonPressed(ctx, base, 0x0101) ? 1 : 0;
  if (step != 0) ChangeCoopRow(ctx, base, rows[row].action, step, select);
  return true;
}
}  // namespace

// The lobby's update (menu 31).
extern "C" REX_FUNC(sub_82106F50) {
  // The host went away while this PC was in the debrief: the page's start has
  // cleared the mark that takes it back to Multiplayer Modes.
  if (g_host_gone && LD32(base, kSessionState) == 0) base[kSessionLost] = 1;
  const PPCContext entry = ctx;
  bool host = false;
  const bool coop = CoopLobbyPage(ctx, base, host);
  g_coop_lobby_page = coop;
  if (!coop) {
    if (host && g_coop_page_was) {  // another scenario picked on the list opened from here
      g_coop_page_was = false;
      ST32(base, kPopPages, 1);
      ST32(base, kPopTo, 29);
      ST32(base, kPopOver, 29);
    }
    ctx = entry;
    __imp__sub_82106F50(ctx, base);
    return;
  }
  g_coop_page_was = host;
  if (host) KeepCoopMatchRules(ctx, base);
  const bool taken = CoopLobbyInput(ctx, base, host);
  if (host) PublishCoopChoice(ctx, base);
  ge::coop::g_swallow_buttons = taken;
  ctx = entry;
  __imp__sub_82106F50(ctx, base);
  ge::coop::g_swallow_buttons = false;
  ST32(base, kTabHover, 0);  // no START on the folder's tab
}

// Its draw: no START tab and no screen layouts (one player at each PC), the rows
// from sub_82100E00 above and the button from ge_lobby_draw_extras.
extern "C" REX_FUNC(sub_82107690) {
  if (!g_coop_lobby_page) return __imp__sub_82107690(ctx, base);
  const uint32_t layouts = LD32(base, kLayoutShown);
  ST32(base, kLayoutShown, 0);
  __imp__sub_82107690(ctx, base);
  ST32(base, kLayoutShown, layouts);
}
extern "C" REX_FUNC(sub_820EACD8) {
  if (g_coop_lobby_page && LD32(base, 0x8272B35Cu) == kMenuLobby) return;
  __imp__sub_820EACD8(ctx, base);
}

// The settings page's update (menu 29). With co-op on, the lobby is the page.
extern "C" REX_FUNC(sub_82100738) {
  const PPCContext entry = ctx;
  bool host = false;
  const bool coop = CoopLobbyPage(ctx, base, host) && host;
  g_coop_page_was = false;
  if (coop) {
    KeepCoopMatchRules(ctx, base);
    PublishCoopChoice(ctx, base);
  }
  ge::coop::g_swallow_buttons = coop;
  ctx = entry;
  __imp__sub_82100738(ctx, base);
  ge::coop::g_swallow_buttons = false;
  if (coop) {
    ST32(base, kLobbyHover, 0xFFFFFFFFu);
    ST32(base, kMenuRequest, kMenuLobby);
  }
}

// The Scenario list (menu 20: draw sub_820FA7F0, update sub_82104AD0): seven
// rows from y 131, 22 apart; the hovered one is the last whose top the cursor
// is below. Co-op is an eighth row under them, for the host of a network match.
namespace {
constexpr uint32_t kScenarioHover = 0x8272C2E0u;    // -1 none, 0..6 the game's rows
constexpr uint32_t kScenarioBackTab = 0x82F60FA8u;  // the cursor is on PREVIOUS
constexpr int kGameScenarios = 7;
constexpr int kCoopScenarioRow = kGameScenarios;
constexpr float kScenarioX = 57.0f, kScenarioY0 = 131.0f, kScenarioStep = 22.0f;
constexpr uint32_t kTxtCoopScenario = kTxtCoopFirst;

// Not once others are in a match made for more than four.
bool CoopCanBePicked(uint8_t* base) { return g_coop_on || !ge::mp::Large() || LD32(base, kPlayersHere) <= 1; }

int ScenarioRowAtCursor(uint8_t* base) {
  const float row = (LDF32(base, kCursorY) - kScenarioY0) / kScenarioStep;
  return std::clamp(static_cast<int>(row), 0, kCoopScenarioRow);
}
}  // namespace

// Draw, after the game's rows and before the page's tabs and cursor (0x820FAB6C).
void ge_scenario_draw_coop() {
  PPCContext* ctx; uint8_t* base; getcb(ctx, base);
  if (!EnsureGuestBlocks(base)) return;
  const PPCContext saved = *ctx;
  {
    GuestFrame frame(*ctx);
    if (InNetSession(*ctx, base) && IsHost(*ctx, base)) {
      SetCustomText(base, kTxtCoopScenario, kCoopScenario);
      const uint32_t text = LookupText(*ctx, base, kTxtCoopScenario);
      const float y = kScenarioY0 + kScenarioStep * kCoopScenarioRow;
      if (static_cast<int32_t>(LD32(base, kScenarioHover)) == kCoopScenarioRow) {
        int w = 0, h = 0;
        MeasureText(*ctx, base, frame.sp, text, w, h);
        DrawBox(*ctx, base, 50, kScenarioX - 2.0f, y - 1.0f, kScenarioX + 3.0f + static_cast<float>(w), y + 14.0f);
      }
      DrawText(*ctx, base, frame.sp, text, kScenarioX, y, CoopCanBePicked(base) ? 255u : 112u);
    }
  }
  *ctx = saved;
}

// Update, around the game's own (from ge_mp_players.cpp's sub_82104AD0).
namespace ge {
void ScenarioListUpdate(PPCContext& ctx, uint8_t* base, void (*game_update)(PPCContext&, uint8_t*)) {
  const PPCContext entry = ctx;
  if (!InNetSession(ctx, base) || !IsHost(ctx, base)) {
    ctx = entry;
    game_update(ctx, base);
    return;
  }
  // The game acts on the row it found the frame before, and knows seven.
  const bool on_coop = static_cast<int32_t>(LD32(base, kScenarioHover)) == kCoopScenarioRow;
  const bool select = LD32(base, kScenarioBackTab) == 0 && ButtonPressed(ctx, base, kSelectMask);
  if (select && on_coop) {
    if (CoopCanBePicked(base)) {
      if (!g_coop_on) KeepMatchBefore(ctx, base);
      g_coop_on = true;
      ST32(base, kScenarioHover, 0);  // for the game it is Normal: it sets that and leaves the page
      ctx = entry;
      game_update(ctx, base);
      const PPCContext after = ctx;
      KeepCoopMatchRules(ctx, base);
      PublishCoopChoice(ctx, base);
      ctx = after;
    } else {
      ctx = entry;  // greyed out: nothing happens
    }
    return;
  }
  if (select && g_coop_on && LD32(base, kScenarioHover) < kGameScenarios) {
    // Another scenario: the match is what it was before co-op, then the game
    // changes its scenario as it always does.
    g_coop_on = false;
    PutMatchBack(ctx, base);
    ge::mp::MenuTick(base, false);  // its most players
    PublishCoopChoice(ctx, base);
  }
  if (on_coop) ST32(base, kScenarioHover, kGameScenarios - 1);
  ctx = entry;
  game_update(ctx, base);
  const PPCContext after = ctx;
  if (LD32(base, kScenarioBackTab) == 0 && LD32(base, kScenarioHover) == kGameScenarios - 1 &&
      ScenarioRowAtCursor(base) == kCoopScenarioRow) {
    ST32(base, kScenarioHover, kCoopScenarioRow);
  }
  ctx = after;
}
}  // namespace ge

namespace ge {
// This mission and its difficulty, for the match menu's table (ge_coop_score.cpp).
std::string CoopStageTitle(uint8_t* base) {
  const uint32_t stage = LD32(base, 0x82423E00u), difficulty = LD32(base, 0x82F1E724u);
  for (const CoopMission& m : kCoopMissions)
    if (m.stage == stage)
      return std::string(m.name) + (difficulty < kCoopDifficultyCount ? std::string(" - ") + kCoopDifficulties[difficulty] : "");
  return "Co-op";
}
}  // namespace ge

namespace ge::coop {
LobbyChoice ReadLobbyChoice(PPCContext& ctx, uint8_t* base) {
  const PPCContext entry = ctx;
  LobbyChoice c;
  if (InNetSession(ctx, base)) {
    uint32_t v;
    if (IsHost(ctx, base)) {
      v = CoopVarValue();
    } else {
      // What the lobby last showed here: by the stage start the host's number
      // may be gone (seen: 0 there while the lobby said co-op).
      bool ok = false;
      const uint32_t read = ReadHostVar(ctx, base, ok);
      v = ok && CoopVarOn(read) ? read : g_coop_seen;
      g_coop_seen = 0;  // the next lobby reads it again
    }
    c.on = CoopVarOn(v);
    c.mission = CoopVarMission(v);
    c.stage = kCoopMissions[c.mission].stage;
    c.difficulty = CoopVarDifficulty(v);
    c.respawns = kCoopRespawns[CoopVarRespawns(v)].count;
    c.shared_pickups = !CoopVarSeparatePickups(v);
    c.friendly_fire = CoopVarFriendlyFire(v);
    g_coop_session = c.on;
  }
  ctx = entry;
  return c;
}
}  // namespace ge::coop
