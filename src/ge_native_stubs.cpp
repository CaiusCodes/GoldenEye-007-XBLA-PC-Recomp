// ge - ReXGlue Recompiled Project
//
// Stand-ins outside Windows for the Windows-only native renderer and the GPU
// detection behind Render Scale "Auto" (see CMakeLists.txt): the classic
// renderer runs, and the display values come from SDL.

#include <SDL3/SDL.h>

#include <cmath>
#include <cstdint>
#include <string>

#include <rex/cvar.h>
#include <rex/kernel/xam/ge_online_control.h>

#include "ge_gpu_detect.h"
#include "ge_lan_diagnostics.h"
#include "ge_init.h"  // PPCRegister
#include "ge_native_shaders.h"
#include "ge_texture_packs.h"

// GE_NATIVE_STUBS: the native renderer isn't built here (macOS). Linux builds it
// (ge_native_gpu.cpp and friends) and uses only the display stand-ins below;
// its GPU detection is ge_gpu_detect_linux.cpp.
#if !defined(__linux__)
#define GE_NATIVE_STUBS 1
#else
#define GE_NATIVE_STUBS 0
#endif

#if GE_NATIVE_STUBS
// The native renderer's settings, so ge.toml and the menus find them; the
// classic renderer always runs here.
REXCVAR_DEFINE_BOOL(gpu_native, false, "GPU",
                    "Draw with the native renderer (Windows only; false: the classic Xenos renderer)");
REXCVAR_DEFINE_STRING(gpu_native_api, "auto", "GPU", "Native renderer API (Windows only)");
REXCVAR_DEFINE_BOOL(gpu_native_presenter, true, "GPU",
                    "Native renderer: show frames through the SDK presenter (Windows only)");
REXCVAR_DEFINE_STRING(gpu_native_fxaa, "none", "GPU",
                      "Native renderer: FXAA on top of the MSAA: none, fxaa or fxaa_extreme (Windows only)");

// Mid-function hooks the recompiled game calls (native/native_hooks.toml,
// native/probe_hooks.toml): nothing to do without the native renderer.
void ge_native_frame_wait(PPCRegister&, PPCRegister&, PPCRegister&) {}

// The game's frame limiter has no upper limit: after a stall over five
// seconds it would catch up with the whole gap. Take it as a quarter second,
// except in a network game, whose clocks run together.
void ge_long_frame(PPCRegister& r10, PPCRegister& r11, PPCRegister& r29) {
  if (r29.s32 <= 300 || rex::kernel::xam::GeNetworkGameActive()) return;
  r29.s64 = 15;
  r10.u64 = r11.u32 - 15u;
}

namespace {
struct NpFn {
  uint32_t address;
  const char* name;
};
void ge_np_hit(uint32_t) {}
void ge_np_frame(uint32_t) {}
void ge_np_draw(uint32_t, uint32_t, uint32_t, bool) {}
void ge_np_compile(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
void ge_np_create_shader(uint32_t, uint32_t, bool) {}
void ge_np_inplace_shader(uint32_t, uint32_t, uint32_t) {}
void ge_np_bind_shader(uint32_t, uint32_t, bool) {}
void ge_np_query(uint32_t, uint32_t, uint32_t) {}
void ge_np_target(uint32_t, uint32_t, uint32_t) {}
void ge_np_resolve(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
void ge_np_set_texture(uint32_t, uint32_t, uint32_t, uint32_t) {}
void ge_np_tiling(uint32_t, uint32_t) {}
}  // namespace

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-variable"
#include "ge_native_probe_table.inc"
#pragma clang diagnostic pop

namespace ge::native_shaders {
void SetSpirv(bool) {}
}  // namespace ge::native_shaders
#endif  // GE_NATIVE_STUBS

namespace ge {
// [lan-check] log lines: Windows Firewall rules and network profiles only.
void StartLanDiagnostics() {}
}  // namespace ge

namespace ge {
namespace {

const SDL_DisplayMode* ModeOf(SDL_DisplayID display) {
  return display ? SDL_GetCurrentDisplayMode(display) : nullptr;
}

// The game opens on the primary display (no monitor choice outside Windows).
const SDL_DisplayMode* StartupMode() { return ModeOf(SDL_GetPrimaryDisplay()); }

int PixelHeight(const SDL_DisplayMode* mode) {
  if (!mode) return 0;
  const float density = mode->pixel_density > 0.0f ? mode->pixel_density : 1.0f;
  return static_cast<int>(std::lround(mode->h * density));
}

}  // namespace

#if !defined(__linux__)
GpuForScale DetectGpuForScale() { return {}; }  // unknown: Render Scale "Auto" stays at its default
#endif

int StartupDisplayHeight(int /*monitor_option*/) { return PixelHeight(StartupMode()); }

int WindowDisplayHeight(GeDisplayWindow window) {
  return PixelHeight(ModeOf(window ? SDL_GetDisplayForWindow(window) : SDL_GetPrimaryDisplay()));
}

double DisplayRefreshHz(GeDisplayWindow window) {
  const SDL_DisplayMode* mode = ModeOf(window ? SDL_GetDisplayForWindow(window) : 0);
  if (!mode) return 0.0;
  if (mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0)
    return double(mode->refresh_rate_numerator) / double(mode->refresh_rate_denominator);
  return mode->refresh_rate;
}

std::string StartupDisplayMode(int /*monitor_option*/) {
  const SDL_DisplayMode* mode = StartupMode();
  if (!mode) return "unknown";
  const float density = mode->pixel_density > 0.0f ? mode->pixel_density : 1.0f;
  return std::to_string(std::lround(mode->w * density)) + "x" + std::to_string(PixelHeight(mode)) +
         " @ " + std::to_string(std::lround(mode->refresh_rate)) + " Hz";
}

#if !defined(__linux__)
bool NvidiaGpuClocks(unsigned&, unsigned&, int&) { return false; }
#endif

#if GE_NATIVE_STUBS
void SetNativeAnisotropy(int) {}
int NativeAnisotropy() { return -1; }
// No native renderer here; not running under Wine (ge_native_gpu.cpp on Windows / Linux).
bool RunningUnderWine() { return false; }
bool NativeUsesVulkan() { return false; }
bool NativeRendererCanStart() { return false; }
// No native renderer here, so it shows no pictures and never interpolates
// above 60 fps; the screen rate is the primary display's (SDL), the same
// display the game opens on outside Windows. (ge_native_gpu.cpp defines
// these on Windows / Linux, where the native renderer is built.)
uint64_t NativePicturesShown() { return 0; }
bool NativeFrameRateOn() { return false; }
double NativeDisplayRefreshHz() {
  const SDL_DisplayMode* mode = StartupMode();
  if (!mode) return 0.0;
  if (mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0)
    return double(mode->refresh_rate_numerator) / double(mode->refresh_rate_denominator);
  return mode->refresh_rate;
}
// No native texture cache to refresh (the classic renderer sees guest writes itself).
void NativeRefreshTextures(uint32_t, uint32_t) {}
#endif

}  // namespace ge

#if GE_NATIVE_STUBS
// What Graphics 1 or 2 stands for (ge_native_gpu.cpp elsewhere): its look only, no pack here.
extern "C" REX_FUNC(sub_82099708) {
  __imp__sub_82099708(ctx, base);
  constexpr uint32_t kRenderModeFlag = 0x82F0DF11u;
  base[kRenderModeFlag] = ge::texpack::Current()->slot[base[kRenderModeFlag] ? 1 : 0].classic ? 1 : 0;
}
#endif
