// ge - ReXGlue Recompiled Project
//
// Post-processing filter overlay implementation. See ge_postfx.h.
//
// The filter is built from standard alpha-blended full-screen primitives (the
// only blend mode ImGui exposes), so it covers tint / brightness / vignette /
// scanlines. Per-pixel curve ops (contrast / saturation / gamma) would need a
// dedicated shader pass and are intentionally out of scope here.

#include "ge_postfx.h"
#include "ge_speedrun.h"
#include "ge_names.h"
#include "ge_report.h"

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/ui/image_decode.h>

#include "ge_win32_compat.h"  // <windows.h>, or its SDL3 stand-in elsewhere

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// --- Tunable cvars (category "PostFX"; persisted via the menu's Save) ---
REXCVAR_DEFINE_BOOL(postfx_enabled, false, "PostFX", "Enable the post-processing filter");
REXCVAR_DEFINE_DOUBLE(postfx_brightness, 0.0, "PostFX", "Brightness offset (-1 dark .. +1 bright)")
    .range(-1.0, 1.0);
REXCVAR_DEFINE_DOUBLE(postfx_tint_r, 1.0, "PostFX", "Tint colour red (0..1)").range(0.0, 1.0);
REXCVAR_DEFINE_DOUBLE(postfx_tint_g, 1.0, "PostFX", "Tint colour green (0..1)").range(0.0, 1.0);
REXCVAR_DEFINE_DOUBLE(postfx_tint_b, 1.0, "PostFX", "Tint colour blue (0..1)").range(0.0, 1.0);
REXCVAR_DEFINE_DOUBLE(postfx_tint, 0.0, "PostFX", "Tint strength (0..1)").range(0.0, 1.0);
REXCVAR_DEFINE_DOUBLE(postfx_vignette, 0.0, "PostFX", "Vignette strength (0..1)").range(0.0, 1.0);
REXCVAR_DEFINE_DOUBLE(postfx_scanlines, 0.0, "PostFX", "Scanline strength (0..1)").range(0.0, 1.0);
// Shader colour-grade params (applied by the GPU grade pass in the D3D12 swap).
REXCVAR_DEFINE_DOUBLE(postfx_contrast, 1.0, "PostFX", "Contrast (1=none)").range(0.0, 2.0);
REXCVAR_DEFINE_DOUBLE(postfx_saturation, 1.0, "PostFX", "Saturation (1=none)").range(0.0, 2.0);
REXCVAR_DEFINE_DOUBLE(postfx_vibrance, 0.0, "PostFX", "Vibrance (-1..1)").range(-1.0, 1.0);
REXCVAR_DEFINE_DOUBLE(postfx_temperature, 0.0, "PostFX", "Temperature, warm/cool (-1..1)")
    .range(-1.0, 1.0);
REXCVAR_DEFINE_DOUBLE(postfx_gamma, 1.0, "PostFX", "Gamma (1=none)").range(0.3, 3.0);

// Run-time state for the renderer (never saved to ge.toml): the window's
// width:height, so it places the menu desk picture the same way as below.
REXCVAR_DEFINE_DOUBLE(ge_backdrop_window_aspect, 0.0, "Transient",
                      "Window width:height, for placing the menu desk picture");

REXCVAR_DEFINE_BOOL(ge_show_fps, false, "Video",
                    "Show the game's frame rate in the top-left corner");
// Crosshair (Gameplay page): shown when not aiming.
REXCVAR_DEFINE_STRING(ge_crosshair, "off", "Gameplay", "Crosshair when not aiming: off, dot, cross or circle")
    .allowed({"off", "dot", "cross", "circle"});
REXCVAR_DEFINE_STRING(ge_crosshair_color, "white", "Gameplay",
                      "Crosshair colour: white, green, red, yellow, cyan, pink or orange")
    .allowed({"white", "green", "red", "yellow", "cyan", "pink", "orange"});
REXCVAR_DEFINE_DOUBLE(ge_crosshair_size, 1.0, "Gameplay", "Crosshair size (1 = normal)").range(0.5, 3.0);
REXCVAR_DEFINE_DOUBLE(ge_crosshair_thickness, 1.0, "Gameplay", "Crosshair line thickness (1 = normal)")
    .range(0.5, 3.0);
REXCVAR_DEFINE_BOOL(ge_crosshair_outline, true, "Gameplay", "Dark edge around the crosshair, for bright places");

namespace ge {
bool BackdropActiveNow();  // ge_native_menu.cpp: the desk goes behind this frame


namespace {

struct Preset {
  const char* name;
  bool enabled;
  float brightness, contrast, saturation, vibrance, temperature, gamma;  // shader grade
  float r, g, b, tint;                                                   // shader tint
  float vignette, scanlines;                                            // overlay
};

// Index 0 must be the neutral "Off" default.
const Preset kPresets[] = {
    // name        en    bri    con   sat   vib   tmp   gam   r     g     b    tint  vig  scan
    {"Off", false, 0.f, 1.f, 1.f, 0.f, 0.f, 1.f, 1.f, 1.f, 1.f, 0.f, 0.f, 0.f},
    {"Cinematic", true, -0.04f, 1.15f, 1.05f, 0.15f, -0.10f, 1.0f, 1.0f, 0.95f, 0.85f, 0.12f, 0.40f,
     0.f},
    {"Sepia", true, -0.02f, 1.05f, 0.20f, 0.f, 0.25f, 1.0f, 1.0f, 0.82f, 0.55f, 0.50f, 0.30f, 0.f},
    {"Noir", true, -0.03f, 1.35f, 0.0f, 0.f, 0.f, 1.0f, 1.f, 1.f, 1.f, 0.f, 0.55f, 0.f},
    {"Cold", true, 0.f, 1.05f, 1.0f, 0.10f, -0.55f, 1.0f, 0.70f, 0.85f, 1.0f, 0.15f, 0.18f, 0.f},
    {"Warm", true, 0.02f, 1.05f, 1.05f, 0.15f, 0.55f, 1.0f, 1.0f, 0.85f, 0.60f, 0.12f, 0.18f, 0.f},
    {"Vibrant", true, 0.f, 1.10f, 1.20f, 0.50f, 0.f, 1.0f, 1.f, 1.f, 1.f, 0.f, 0.f, 0.f},
    {"Matrix", true, -0.03f, 1.10f, 0.85f, 0.20f, 0.f, 1.0f, 0.55f, 1.0f, 0.60f, 0.30f, 0.30f,
     0.25f},
    {"CRT", true, -0.02f, 1.05f, 1.10f, 0.10f, 0.f, 1.0f, 0.90f, 1.0f, 0.90f, 0.10f, 0.20f, 0.50f},
};
constexpr int kPresetCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));

void SetD(const char* name, float v) { rex::cvar::SetFlagByName(name, std::to_string(v)); }

}  // namespace

int PostFxPresetCount() { return kPresetCount; }

const char* PostFxPresetName(int index) {
  if (index < 0 || index >= kPresetCount) return "";
  return kPresets[index].name;
}

void ApplyPostFxPreset(int index) {
  if (index < 0 || index >= kPresetCount) return;
  const Preset& p = kPresets[index];
  rex::cvar::SetFlagByName("postfx_enabled", p.enabled ? "true" : "false");
  SetD("postfx_brightness", p.brightness);
  SetD("postfx_contrast", p.contrast);
  SetD("postfx_saturation", p.saturation);
  SetD("postfx_vibrance", p.vibrance);
  SetD("postfx_temperature", p.temperature);
  SetD("postfx_gamma", p.gamma);
  SetD("postfx_tint_r", p.r);
  SetD("postfx_tint_g", p.g);
  SetD("postfx_tint_b", p.b);
  SetD("postfx_tint", p.tint);
  SetD("postfx_vignette", p.vignette);
  SetD("postfx_scanlines", p.scanlines);
}

void ResetPostFx() { ApplyPostFxPreset(0); }

PostFxOverlay::PostFxOverlay(rex::ui::ImGuiDrawer* drawer) : rex::ui::ImGuiDialog(drawer) {}
PostFxOverlay::~PostFxOverlay() = default;

void PostFxOverlay::OnDraw(ImGuiIO& io) {
  if (!REXCVAR_GET(postfx_enabled)) return;

  const float W = io.DisplaySize.x, H = io.DisplaySize.y;
  if (W <= 0.0f || H <= 0.0f) return;

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                           ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground |
                           ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                           ImGuiWindowFlags_NoBringToFrontOnFocus |
                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings;
  if (!ImGui::Begin("##ge_postfx", nullptr, flags)) {
    ImGui::End();
    ImGui::PopStyleVar();
    return;
  }
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 p0(0, 0), p1(W, H);

  auto a8 = [](float f) {
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    return static_cast<int>(f * 255.0f + 0.5f);
  };

  // NOTE: brightness / contrast / saturation / vibrance / temperature / gamma /
  // tint are all done per-pixel by the GPU grade shader (ge_grade.cs.hlsl) in
  // the D3D12 swap. This overlay only adds the spatial effects ImGui can do:
  // vignette and scanlines.

  // Vignette: four edge gradients (transparent inner -> dark edge) stack at the
  // corners to approximate a radial darkening.
  const float vig = static_cast<float>(REXCVAR_GET(postfx_vignette));
  if (vig > 0.001f) {
    const ImU32 dark = IM_COL32(0, 0, 0, a8(vig));
    const ImU32 clear = IM_COL32(0, 0, 0, 0);
    const float ext = 0.42f;  // fraction of the screen each edge band covers
    const float bw = W * ext, bh = H * ext;
    // top (dark at top edge -> clear downward)
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, bh), dark, dark, clear, clear);
    // bottom
    dl->AddRectFilledMultiColor(ImVec2(0, H - bh), ImVec2(W, H), clear, clear, dark, dark);
    // left
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(bw, H), dark, clear, clear, dark);
    // right
    dl->AddRectFilledMultiColor(ImVec2(W - bw, 0), ImVec2(W, H), clear, dark, dark, clear);
  }

  // Scanlines (CRT): thin dark horizontal lines every few pixels.
  const float scan = static_cast<float>(REXCVAR_GET(postfx_scanlines));
  if (scan > 0.001f) {
    const ImU32 line = IM_COL32(0, 0, 0, a8(scan * 0.7f));
    for (float y = 0.0f; y < H; y += 3.0f) {
      dl->AddRectFilled(ImVec2(0, y), ImVec2(W, y + 1.0f), line);
    }
  }

  ImGui::End();
  ImGui::PopStyleVar();
}

// Smooth font for the FPS counter (the SDK's own is a small pixel font).
static ImFont* g_overlay_font = nullptr;

void AddOverlayFont(ImFontAtlas* atlas) {
  if (!atlas) return;
  static const ImWchar kRanges[] = {0x0020, 0x007E, 0x00A0, 0x017F, 0x2013, 0x201D, 0};  // and accented letters
  ImFontConfig config;
  config.OversampleH = config.OversampleV = 2;
#if defined(_WIN32)
  for (const char* path : {"C:\\Windows\\Fonts\\segoeuib.ttf", "C:\\Windows\\Fonts\\arialbd.ttf"}) {
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
#else
  for (const char* path : {"/System/Library/Fonts/Supplemental/Arial Bold.ttf",
                           "/System/Library/Fonts/Helvetica.ttc",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",   // Debian, Ubuntu
                           "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf", // Fedora
                           "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"}) {             // Arch
    if (access(path, R_OK) != 0) continue;
#endif
    g_overlay_font = atlas->AddFontFromFileTTF(path, 48.0f, &config, kRanges);
    if (g_overlay_font) return;
  }
}

BackdropBars::BackdropBars(rex::ui::ImGuiDrawer* drawer) : rex::ui::ImGuiDialog(drawer) {}
BackdropBars::~BackdropBars() = default;
bool MatchStarting();  // ge_hooks.cpp: the lobby's match is loading
bool BackdropBars::WantsContinuousRedraw() const { return MatchStarting(); }

bool MatchStarting();  // ge_hooks.cpp: the lobby's match is loading
uint32_t GuestPresentCount();  // ge_hooks.cpp: frames the game has presented
void GuestFrameTimes(double window_ms, std::vector<double>& out);  // ge_hooks.cpp
uint64_t NativePicturesShown();  // ge_native_gpu.cpp: new pictures sent to the screen so far (repeats left out)
bool NativeFrameRateOn();        // ge_native_gpu.cpp: Frame Rate above 60 now
int Crosshairs(float (&at)[4][2]);  // ge_hooks.cpp: where the shots of the players in control go
bool CrosshairPageOpen();           // ge_native_menu.cpp
bool MenuPointInWindow(float w, float h, float menu_x, float menu_y, float& x, float& y);  // ge_hooks.cpp
bool MenuCrosshairInWindow(float w, float h, float& x, float& y, float& unit_px);  // ge_hooks.cpp
namespace coop {
bool SpectateHint(std::string& title, std::string& line);  // ge_coop_spectate.cpp: who this PC watches
}

namespace {
// "STARTING MATCH" across the middle of the screen while a multiplayer match
// loads (a few seconds of black on every machine, which looked like nothing
// had happened). Drawn on top of everything.
void DrawMatchStarting(float W, float H) {
  if (!ge::MatchStarting()) return;
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  ImFont* font = ImGui::GetFont();
  const float size = std::max(18.0f, H * 0.06f);
  const char* text = "STARTING MATCH";
  const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
  const float band = size * 2.2f;
  const float y0 = (H - band) * 0.5f;
  dl->AddRectFilled(ImVec2(0, y0), ImVec2(W, y0 + band), IM_COL32(0, 0, 0, 200));
  dl->AddText(font, size, ImVec2((W - ts.x) * 0.5f, (H - ts.y) * 0.5f), IM_COL32(236, 222, 180, 255), text);
}

// Show FPS: the game's own frames per second (guest presents, not the window's
// repaints) over the last second, in the top-right corner, refreshed twice a
// second. (vblank_timing_log in ge.toml logs the detailed frame times.)
void DrawFps(float W, float H) {
  static uint64_t last_ms = 0;
  static char line[32] = "";
  if (!REXCVAR_GET(ge_show_fps)) {
    last_ms = 0;
    return;
  }
  const uint64_t now = GetTickCount64();
  if (!last_ms || now - last_ms >= 500) {
    last_ms = now;
    std::vector<double> ms;
    ge::GuestFrameTimes(1000.0, ms);
    double sum = 0.0;
    for (double v : ms) sum += v;
    const double mean = ms.empty() ? 0.0 : sum / double(ms.size());
    const double game = mean > 0.0 ? 1000.0 / mean : 0.0;
    // Frame Rate above 60: the pictures shown a second (each a different moment: blended in-between
    // pictures and the game's own). One number only: the game's own 60 is not shown beside it.
    static uint64_t last_pics = 0, last_pics_ms = 0;
    const uint64_t pics = ge::NativePicturesShown();
    if (ge::NativeFrameRateOn() && last_pics_ms && pics >= last_pics && now > last_pics_ms)
      std::snprintf(line, sizeof(line), "%.0f FPS", double(pics - last_pics) * 1000.0 / double(now - last_pics_ms));
    else
      std::snprintf(line, sizeof(line), "%.0f FPS", game);
    last_pics = pics;
    last_pics_ms = now;
  }
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  ImFont* font = g_overlay_font ? g_overlay_font : ImGui::GetFont();
  const float size = std::max(16.0f, H * 0.03f);
  const float margin = size * 0.6f;
  const float shadow = std::max(1.0f, size * 0.06f);
  const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, line);
  const ImVec2 pos(W - ts.x - margin, margin * 0.6f);
  dl->AddText(font, size, ImVec2(pos.x + shadow, pos.y + shadow), IM_COL32(0, 0, 0, 200), line);
  dl->AddText(font, size, pos, IM_COL32(236, 222, 180, 255), line);
}

// Online co-op spectating: who is watched and the buttons, near the bottom of
// the picture, as the game's own messages sit.
void DrawSpectate(float W, float H) {
  std::string title, line;
  if (!ge::coop::SpectateHint(title, line)) return;
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  ImFont* font = g_overlay_font ? g_overlay_font : ImGui::GetFont();
  const float big_size = std::max(16.0f, H * 0.032f), small_size = std::max(12.0f, H * 0.021f);
  const ImVec2 ts = font->CalcTextSizeA(big_size, FLT_MAX, 0.0f, title.c_str());
  const ImVec2 ls = font->CalcTextSizeA(small_size, FLT_MAX, 0.0f, line.c_str());
  const float pad = small_size * 0.6f;
  const float y1 = H * 0.955f, y0 = y1 - ts.y - ls.y - pad * 2.5f;
  const float half = std::max(ts.x, ls.x) * 0.5f + pad * 2.0f;
  dl->AddRectFilled(ImVec2(W * 0.5f - half, y0), ImVec2(W * 0.5f + half, y1), IM_COL32(0, 0, 0, 150), pad);
  const float shadow = std::max(1.0f, big_size * 0.06f);
  const ImVec2 tp((W - ts.x) * 0.5f, y0 + pad);
  dl->AddText(font, big_size, ImVec2(tp.x + shadow, tp.y + shadow), IM_COL32(0, 0, 0, 200), title.c_str());
  dl->AddText(font, big_size, tp, IM_COL32(236, 222, 180, 255), title.c_str());
  dl->AddText(font, small_size, ImVec2((W - ls.x) * 0.5f, tp.y + ts.y + pad * 0.5f), IM_COL32(220, 220, 220, 235),
              line.c_str());
}

// Crosshair: a dot, a cross or a circle where the shots go when not aiming, with a
// dark edge so it shows on snow and sky.
void DrawCrosshairAt(ImDrawList* dl, ImVec2 c, float H, const std::string& shape) {
  static constexpr struct { const char* name; ImU32 color; } kColors[] = {
      {"white", IM_COL32(255, 255, 255, 235)}, {"green", IM_COL32(60, 255, 80, 235)},
      {"red", IM_COL32(255, 50, 40, 235)},     {"yellow", IM_COL32(255, 230, 40, 235)},
      {"cyan", IM_COL32(60, 235, 255, 235)},   {"pink", IM_COL32(255, 90, 220, 235)},
      {"orange", IM_COL32(255, 150, 30, 235)}};
  ImU32 color = kColors[0].color;
  const std::string chosen = rex::cvar::GetFlagByName("ge_crosshair_color");
  for (const auto& k : kColors)
    if (chosen == k.name) color = k.color;
  const float unit = std::max(2.0f, H * 0.0025f);  // the dot's radius
  const float size = unit * static_cast<float>(REXCVAR_GET(ge_crosshair_size));
  const float thick = unit * static_cast<float>(REXCVAR_GET(ge_crosshair_thickness));
  const float edge = REXCVAR_GET(ge_crosshair_outline) ? std::max(1.0f, H / 1080.0f) : 0.0f;
  c = ImVec2(std::floor(c.x) + 0.5f, std::floor(c.y) + 0.5f);
  if (shape == "dot") {
    if (edge > 0.0f) dl->AddCircleFilled(c, size + edge, IM_COL32(0, 0, 0, 110), 16);
    dl->AddCircleFilled(c, size, color, size > 5.0f ? 32 : 16);
  } else if (shape == "cross") {
    // Whole pixels, an odd number across, so the four arms are alike and sharp.
    const float half = std::floor(thick * 0.4f) + 0.5f;
    const float gap = std::max(half + 1.0f, std::round(size * 1.6f) + 0.5f);
    const float end = gap + std::max(3.0f, std::round(size * 3.2f));
    const ImVec2 arms[4][2] = {{{c.x - end, c.y - half}, {c.x - gap, c.y + half}},
                               {{c.x + gap, c.y - half}, {c.x + end, c.y + half}},
                               {{c.x - half, c.y - end}, {c.x + half, c.y - gap}},
                               {{c.x - half, c.y + gap}, {c.x + half, c.y + end}}};
    if (edge > 0.0f)
      for (const auto& a : arms)
        dl->AddRectFilled(ImVec2(a[0].x - edge, a[0].y - edge), ImVec2(a[1].x + edge, a[1].y + edge),
                          IM_COL32(0, 0, 0, 160));
    for (const auto& a : arms) dl->AddRectFilled(a[0], a[1], color);
  } else if (shape == "circle") {
    const float radius = size * 4.0f, line = std::max(1.0f, thick * 0.8f);
    if (edge > 0.0f) dl->AddCircle(c, radius, IM_COL32(0, 0, 0, 160), 48, line + edge * 2.0f);
    dl->AddCircle(c, radius, color, 48, line);
  }
}

void DrawCrosshairs(float W, float H) {
  const std::string shape = rex::cvar::GetFlagByName("ge_crosshair");
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  if (ge::CrosshairPageOpen()) {  // its settings page: how it looks, on half dark, half bright
    float x0, y0, x1, y1;
    if (!ge::MenuPointInWindow(W, H, 110.0f, 256.0f, x0, y0) || !ge::MenuPointInWindow(W, H, 250.0f, 318.0f, x1, y1))
      return;
    const float mid = std::floor((x0 + x1) * 0.5f);
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(mid, y1), IM_COL32(52, 56, 60, 255));
    dl->AddRectFilled(ImVec2(mid, y0), ImVec2(x1, y1), IM_COL32(205, 210, 215, 255));
    DrawCrosshairAt(dl, ImVec2((x0 + mid) * 0.5f, (y0 + y1) * 0.5f), H, shape);
    DrawCrosshairAt(dl, ImVec2((mid + x1) * 0.5f, (y0 + y1) * 0.5f), H, shape);
    return;
  }
  if (shape == "off") return;
  float at[4][2];
  const int count = ge::Crosshairs(at);
  if (count == 0) return;
  // The picture inside the window (bars where the shapes differ).
  float ax = static_cast<float>(std::atoi(rex::cvar::GetFlagByName("present_aspect_x").c_str()));
  float ay = static_cast<float>(std::atoi(rex::cvar::GetFlagByName("present_aspect_y").c_str()));
  if (ax <= 0.0f || ay <= 0.0f) { ax = 16.0f; ay = 9.0f; }
  const float pw = std::min(W, H * ax / ay), ph = std::min(H, W * ay / ax);
  for (int i = 0; i < count; ++i)
    DrawCrosshairAt(dl, ImVec2((W - pw) * 0.5f + pw * at[i][0], (H - ph) * 0.5f + ph * at[i][1]), H, shape);
}
}  // namespace

void BackdropBars::OnDraw(ImGuiIO& io) {
  const float W = io.DisplaySize.x, H = io.DisplaySize.y;
  if (W <= 0.0f || H <= 0.0f) return;
  DrawMatchStarting(W, H);
  DrawFps(W, H);
  ge::speedrun::Draw(W, H, g_overlay_font ? g_overlay_font : ImGui::GetFont());
  ge::names::Draw(W, H, g_overlay_font ? g_overlay_font : ImGui::GetFont());
  DrawCrosshairs(W, H);
  DrawSpectate(W, H);
  ge::report::Draw(W, H, g_overlay_font ? g_overlay_font : ImGui::GetFont());
  const float window = W / H;
  // Where the presenter shows the front end's picture (16:9, or the
  // present_aspect_x/y override), centred with bars on the long side.
  float shown = 16.0f / 9.0f;
  {
    const float ax = float(std::atof(rex::cvar::GetFlagByName("present_aspect_x").c_str()));
    const float ay = float(std::atof(rex::cvar::GetFlagByName("present_aspect_y").c_str()));
    if (ax > 0.0f && ay > 0.0f) shown = ax / ay;
  }
  // The desk fills the bars only where the menus are narrower than the game's
  // own picture: Screen Ratio 21:9 or 32:9, whose menus stay 16:9. With 4:3 or
  // 16:9 on a wider screen the game itself has black bars, so the menus keep
  // them too, and the desk inside the picture is laid out for the picture's
  // shape (as on a screen of that shape), not cropped from a window-wide desk.
  const std::string ratio = rex::cvar::GetFlagByName("ge_screen_ratio");
  const float game_shape = ratio == "4:3"    ? 4.0f / 3.0f
                           : ratio == "16:9" ? 16.0f / 9.0f
                           : ratio == "21:9" ? 21.0f / 9.0f
                           : ratio == "32:9" ? 32.0f / 9.0f
                           : window < 1.55f  ? 4.0f / 3.0f  // auto: the window's shape
                           : window < 2.2f   ? 16.0f / 9.0f
                           : window < 2.9f   ? 21.0f / 9.0f
                                             : 32.0f / 9.0f;
  const bool desk_bars = game_shape > shown + 0.01f && std::fabs(window - shown) >= 0.01f;
  // The shape the renderers lay the desk out for (ge_backdrop_window_aspect).
  const float desk_shape = desk_bars ? window : shown;
  if (std::fabs(desk_shape - reported_aspect_) > 0.0005f) {
    reported_aspect_ = desk_shape;
    rex::cvar::SetFlagByName("ge_backdrop_window_aspect", std::to_string(desk_shape));
  }
  if (!desk_bars) return;
  if (!ge::BackdropActiveNow() ||
      rex::cvar::GetFlagByName("ge_backdrop_ready") != "true" ||
      rex::cvar::GetFlagByName("present_letterbox") != "true") {
    return;
  }
  // The picture for this window's shape, as the renderer picks it.
  int kind = window >= 2.05f ? 1 : 0;
  auto load = [&](int k) {
    if (texture_[k]) return true;
    if (load_tried_[k]) return false;
    load_tried_[k] = true;
    rex::ui::ImmediateDrawer* immediate = imgui_drawer()->immediate_drawer();
    if (!immediate) {
      load_tried_[k] = false;  // not attached yet: try again next frame
      return false;
    }
    // Game\resources (beside the exe in older layouts).
    const auto exe_folder = rex::filesystem::GetExecutableFolder();
    std::ifstream file;
    for (const auto& folder : {exe_folder / "resources", exe_folder}) {
      for (const char* name : {k ? "menu-backdrop-219.png" : "menu-backdrop-169.png",
                               "menu-backdrop.png"}) {
        file.open(folder / name, std::ios::binary);
        if (file.is_open()) break;
        file.clear();  // clear() makes the stream test true again, so test is_open()
      }
      if (file.is_open()) break;
    }
    if (!file.is_open()) return false;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),
                               std::istreambuf_iterator<char>());
    int w = 0, h = 0;
    std::vector<uint8_t> pixels = rex::ui::DecodeImageRGBA(bytes.data(), bytes.size(), w, h);
    if (pixels.empty() || w <= 0 || h <= 0) return false;
    texture_[k] = immediate->CreateTexture(uint32_t(w), uint32_t(h),
                                           rex::ui::ImmediateTextureFilter::kLinear, false,
                                           pixels.data());
    if (!texture_[k]) return false;
    image_aspect_[k] = float(w) / float(h);
    return true;
  };
  if (!load(kind)) {
    kind = 1 - kind;
    if (!load(kind)) return;
  }
  const float image_aspect = image_aspect_[kind];


  // The picture covers the whole window, cropped evenly (as the renderer does).
  float scale_x = 1.0f, scale_y = 1.0f;
  if (window > image_aspect) {
    scale_y = image_aspect / window;
  } else {
    scale_x = window / image_aspect;
  }
  const float off_x = (1.0f - scale_x) * 0.5f, off_y = (1.0f - scale_y) * 0.5f;
  auto uv = [&](float x, float y) {
    return ImVec2(x / W * scale_x + off_x, y / H * scale_y + off_y);
  };

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                           ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground |
                           ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                           ImGuiWindowFlags_NoBringToFrontOnFocus |
                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings;
  if (ImGui::Begin("##ge_backdrop_bars", nullptr, flags)) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImTextureID tex = reinterpret_cast<ImTextureID>(texture_[kind].get());
    auto bar = [&](float x0, float y0, float x1, float y1) {
      if (x1 - x0 < 1.0f || y1 - y0 < 1.0f) return;
      dl->AddImage(tex, ImVec2(x0, y0), ImVec2(x1, y1), uv(x0, y0), uv(x1, y1));
    };
    // The menu crosshair where it lies on the desk: the game draws it only
    // inside its own picture, and the mouse may take it anywhere in the
    // window. Drawn like the game's (a red ring crossed by four ticks; sizes
    // in menu units, measured from the game's at 1280x360), clipped to the
    // bars so the two halves meet at the picture's edge.
    float cx = 0.0f, cy = 0.0f, u = 0.0f;
    const bool crosshair = MenuCrosshairInWindow(W, H, cx, cy, u);
    auto draw_crosshair = [&](float x0, float y0, float x1, float y1) {
      if (!crosshair || x1 - x0 < 1.0f || y1 - y0 < 1.0f) return;
      if (cx + 16.0f * u < x0 || cx - 16.0f * u > x1 || cy + 16.0f * u < y0 || cy - 16.0f * u > y1) return;
      const ImU32 red = IM_COL32(190, 1, 1, 255);
      const ImVec2 c(cx + 0.5f, cy + 0.5f);
      const float reach = 14.7f * u, gap = 3.2f * u;
      dl->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), false);
      dl->AddCircle(c, 9.6f * u, red, 48, std::max(1.0f, 1.4f * u));
      const float th = std::max(1.0f, 1.8f * u), tv = std::max(1.0f, 1.0f * u);
      dl->AddLine(ImVec2(c.x - reach, c.y), ImVec2(c.x - gap, c.y), red, th);
      dl->AddLine(ImVec2(c.x + gap, c.y), ImVec2(c.x + reach, c.y), red, th);
      dl->AddLine(ImVec2(c.x, c.y - reach), ImVec2(c.x, c.y - gap), red, tv);
      dl->AddLine(ImVec2(c.x, c.y + gap), ImVec2(c.x, c.y + reach), red, tv);
      dl->PopClipRect();
    };
    // One pixel of overlap hides any rounding seam against the picture.
    if (window > shown) {
      const float bar_w = std::floor((W - H * shown) * 0.5f) + 1.0f;
      bar(0.0f, 0.0f, bar_w, H);
      bar(W - bar_w, 0.0f, W, H);
      draw_crosshair(0.0f, 0.0f, bar_w, H);
      draw_crosshair(W - bar_w, 0.0f, W, H);
    } else {
      const float bar_h = std::floor((H - W / shown) * 0.5f) + 1.0f;
      bar(0.0f, 0.0f, W, bar_h);
      bar(0.0f, H - bar_h, W, H);
      draw_crosshair(0.0f, 0.0f, W, bar_h);
      draw_crosshair(0.0f, H - bar_h, W, H);
    }
  }
  ImGui::End();
  ImGui::PopStyleVar();
}

}  // namespace ge
