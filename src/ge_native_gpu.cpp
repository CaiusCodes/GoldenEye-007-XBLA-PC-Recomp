// ge - native renderer (milestone 1, checkpoint 4).
//
// With gpu_native = true the SDK loads no GPU plugin: there is no Xenos
// command processor, so nothing consumes the D3D ring buffer. The guest's own
// D3D library keeps running (device struct, shadows and bookkeeping stay
// valid; tested: the title runs at a steady 60 fps this way), and the native
// Plume (D3D12) backend draws from the D3D calls instead. Every hook here runs
// the original guest function (__imp__sub_*) too, so with gpu_native off
// nothing changes and Xenos stays the default.
//
// Shaders come from a local cache of XenosRecomp output (<exe>\native_shaders\
// <hash>.vs|ps.final.dxil, hash = FNV-1a of the shader container as the probe
// computes it), translated from the player's own files; nothing is shipped.
//
// What is drawn so far: indexed draws, DrawVerticesUP and Begin/EndVertices,
// with the guest's vertex declarations, streams, indices and constants; one
// scene target (resolves copy it into host textures that SetTexture binds);
// textures that weren't resolved sample white. Render states, guest textures
// and render-target switching come next.

// Direct3D 12 (and the Win32 around it) exists on Windows only; elsewhere the
// renderer runs on Plume's Vulkan backend and hands its frames to the SDK's
// Vulkan presenter (ge_native_vk_out.cpp).
#if defined(_WIN32)
#define GE_NATIVE_D3D12 1
#else
#define GE_NATIVE_D3D12 0
#endif

#include "ge_mp_players.h"
#include "ge_names.h"
#include "ge_win32_compat.h"  // <windows.h> on Windows; the few calls used here elsewhere
#include "ge_guarded_read.h"
#include "ge_guest_memory.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <bit>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>
#include <cmath>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#if !defined(_WIN32)
#include <sys/resource.h>  // setpriority: pipeline workers run at a lower priority
#endif

#include "ge_init.h"  // PPCContext, generated function declarations
#include "ge_native_shaders.h"
#include "ge_native_vk_out.h"
#include "ge_shader_file.h"
#include "ge_new_art.h"
#include "ge_texture_decode.h"
#include "ge_texture_packs.h"
#include <rex/ui/presenter_graphics_system.h>
#include <rex/kernel/xam/ge_online_control.h>  // GeNetworkGameActive (Frame Smoothing: split-screen check)
#include "ge_gpu_detect.h"                     // DisplayRefreshHz (Frame Smoothing: the screen's refresh rate)
namespace ge {
float ActiveRenderScale();  // ge_native_menu.cpp
bool BackdropActiveNow();  // ge_native_menu.cpp: the desk goes behind this frame
void PersistSettings();
[[noreturn]] void RestartSelf(const char* arg = nullptr);  // ge_hooks.cpp
void RestartAfterDeviceLoss(const char* how);
// Texture Filtering (anisotropic_override): set by the setting, which the
// native renderer registers itself (ge_app.h); sampler_slot reads it for every
// new sampler, so a change applies at once.
std::atomic<int> g_native_aniso{3};
void SetNativeAnisotropy(int value) { g_native_aniso.store(value, std::memory_order_relaxed); }
int NativeAnisotropy() { return g_native_aniso.load(std::memory_order_relaxed); }
// Wine / Proton (SteamOS, Steam Deck, CachyOS...): its ntdll exports wine_get_version.
bool RunningUnderWine() {
#if defined(_WIN32)
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  return ntdll && GetProcAddress(ntdll, "wine_get_version");
#else
  return false;  // a native build
#endif
}
// True while the game draws a player who has no view on this PC (another PC's
// player in a LAN match; ge_hooks.cpp ge_view_turn_begin). The game places that
// view off screen, where the 360 clips it; here its draws are dropped.
extern bool g_hidden_view;
extern double g_projection_near, g_projection_far;  // ge_hooks.cpp: the last projection built
}  // namespace ge
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging/api.h>
#include <rex/runtime.h>
#include <rex/system/interfaces/graphics.h>
#include <rex/system/kernel_state.h>
#if GE_NATIVE_D3D12
#include <rex/ui/d3d12/d3d12_presenter.h>
#include <rex/ui/d3d12/d3d12_provider.h>
#endif
#include <rex/ui/image_decode.h>
#include <rex/filesystem.h>
#include <rex/system/xmemory.h>

#include "plume_render_interface.h"
#if GE_NATIVE_D3D12
#include "plume_d3d12.h"
#endif
#include "plume_vulkan.h"

#if GE_NATIVE_D3D12
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <psapi.h>
#endif
#include <filesystem>
#include <fstream>
#include <iterator>

#define XXH_INLINE_ALL
#include <xxhash.h>

#if __has_include("renderdoc_app.h")  // test frame captures (renderdoc_tick)
#include "renderdoc_app.h"
#define GE_HAS_RENDERDOC 1
#else
#define GE_HAS_RENDERDOC 0
#endif

REXCVAR_DEFINE_BOOL(gpu_native, true, "GPU",
                    "Draw with the native renderer (false: the classic Xenos renderer of 0.9.6c and before)");
REXCVAR_DECLARE(bool, gpu_native_translate);  // ge_native_shaders.cpp
REXCVAR_DECLARE(bool, ge_hide_button_icons);  // ge_native_menu.cpp
REXCVAR_DEFINE_STRING(gpu_native_skip_ps, "", "GPU",
                      "Native renderer test: skip draws whose pixel shader has this cache hash (16 hex digits)");
REXCVAR_DEFINE_STRING(gpu_native_hide, "", "GPU",
                      "Native renderer test: hide draws ""a-b"" of each frame, or triangles ""d:a-b"" of draw d");
REXCVAR_DEFINE_STRING(gpu_native_api, "auto", "GPU",
                      "Native renderer API: auto (Direct3D 12, Vulkan if that cannot start), d3d12 or vulkan");
REXCVAR_DEFINE_STRING(gpu_native_adapter, "", "GPU",
                      "Native renderer on Vulkan: part of the graphics card's name to use (empty = the default)");
REXCVAR_DEFINE_BOOL(gpu_native_presenter, true, "GPU",
                    "Native renderer: show frames through the SDK presenter (ImGui overlays, FSR, window "
                    "scaling) instead of a swap chain of its own");
REXCVAR_DEFINE_BOOL(gpu_native_debug_layer, false, "GPU",
                    "Native renderer test: enable the D3D12 debug layer and log its messages");
REXCVAR_DEFINE_INT32(gpu_native_test_d3d12_fail, 0, "GPU",
                     "Native renderer test: act as if Direct3D 12 cannot start (1: as on Windows 10 1809, build 17763; "
                     "2: only when the renderer makes its device)");
REXCVAR_DEFINE_INT32(gpu_native_test_remove, 0, "GPU",
                     "Native renderer test: lose the graphics device (as a driver reset does) after this many frames");
REXCVAR_DEFINE_BOOL(gpu_native_dred, true, "GPU",
                    "Native renderer: D3D12 breadcrumbs and page-fault data, logged if the graphics device is lost");
REXCVAR_DEFINE_INT32(gpu_native_trace_frame, 0, "GPU",
                     "Native renderer test: log every draw, clear, resolve and target change of this frame (0 = off)");
REXCVAR_DEFINE_INT32(ge_texture_pack_memory, 1536, "GPU",
                     "Most graphics memory the pictures of texture packs may take, in MB");
REXCVAR_DEFINE_BOOL(gpu_native_dump_textures, false, "GPU",
                    "Native renderer test: save every decoded texture as a BMP in native_textures (game content: keep local)");
REXCVAR_DEFINE_BOOL(gpu_native_precise_depth, true, "GPU",
                    "Native renderer: a depth buffer that stays exact far away, so distant surfaces close to each other "
                    "do not flicker (read when the game starts)");
REXCVAR_DEFINE_BOOL(gpu_native_half_pixel, true, "GPU",
                    "Native renderer: shift geometry half a pixel to match the 360's pixel centres");
REXCVAR_DEFINE_BOOL(gpu_native_all_mips, false, "GPU",
                    "Native renderer test: build a full mip chain for every texture");
REXCVAR_DEFINE_INT32(gpu_native_msaa, 4, "GPU",
                     "Native renderer: scene MSAA samples, 1 (off, the lightest), 2 or 4 (as the Xbox 360, the default); "
                     "the Graphics page's Anti-Aliasing row, applied at once");
REXCVAR_DEFINE_BOOL(gpu_native_log_creation, false, "GPU",
                    "Native renderer test: log every pipeline and texture created");
REXCVAR_DEFINE_BOOL(gpu_native_bc_textures, true, "GPU",
                    "Native renderer: keep DXT textures compressed (BC1-3) with the game's own mips");
REXCVAR_DEFINE_BOOL(gpu_native_depth_copy, true, "GPU",
                    "Native renderer: copy the scene depth for depth resolves (off: the last clear value)");
REXCVAR_DEFINE_BOOL(gpu_native_depth_copy_intel, false, "GPU",
                    "Native renderer: copy the scene depth on Intel integrated graphics too (it hung an HD 620)");
REXCVAR_DEFINE_BOOL(gpu_native_skip_resolves, false, "GPU",
                    "Native renderer test: ignore resolves (wrong picture; for timing only)");
REXCVAR_DEFINE_INT32(gpu_native_profile_frame, 0, "GPU",
                     "Native renderer test: GPU-time every draw, clear and resolve of this frame and log the costliest");
REXCVAR_DEFINE_DOUBLE(gpu_native_long_frame_ms, 25.0, "GPU",
                      "Native renderer test: with gpu_native_frame_stats, log frames longer than this");
// Measured against the classic renderer (Dam, same frame and settings): the
// native renderer's textures came out ~0.5 mip level sharper (7% more fine
// detail, a more jagged PP7 highlight); +0.5 matches classic's detail.
REXCVAR_DEFINE_BOOL(gpu_native_rdc_capture, false, "GPU",
                    "Test: capture the next frame with RenderDoc when it is attached");
REXCVAR_DEFINE_DOUBLE(gpu_native_lod_bias, 0.5, "GPU",
                      "Native renderer: added to every texture's mip LOD bias (0.5 = classic's sharpness; 0 = sharper)")
    .range(-4.0, 4.0);
REXCVAR_DEFINE_STRING(gpu_native_fxaa, "none", "GPU",
                      "Native renderer: FXAA on top of the MSAA, as the classic renderer's swap_post_effect: none, "
                      "fxaa or fxaa_extreme (the Graphics page's FXAA row)");
REXCVAR_DEFINE_BOOL(gpu_native_warm_modes, true, "GPU",
                    "Native renderer: draw two hidden frames in the other graphics mode as a level starts, so the "
                    "first switch (F / RB) doesn't stutter");
REXCVAR_DEFINE_BOOL(gpu_native_warm_shaders, true, "GPU",
                    "Native renderer: translate a level's shaders while it loads, not at their first draw");
REXCVAR_DEFINE_BOOL(gpu_native_prebuild_pipelines, true, "GPU",
                    "Native renderer: remember the pipelines the game uses (native_shaders/pipelines.bin, plus the "
                    "release's native_pipelines.bin) and build them on worker threads as soon as their shaders are "
                    "known, so a first visit to an area doesn't stutter");
REXCVAR_DEFINE_INT32(gpu_native_pipeline_threads, 0, "GPU",
                     "Native renderer: worker threads that build remembered pipelines ahead (0 = automatic)");
REXCVAR_DEFINE_BOOL(gpu_native_stage_textures, true, "GPU",
                    "Native renderer: start the texture cache afresh on each new stage (level or front end)");
#if defined(__linux__)
REXCVAR_DEFINE_INT32(gpu_native_old_intel, 0, "GPU",
                     "Intel graphics from before Skylake: 0 = use the classic renderer there, 1 = try the native "
                     "renderer anyway, 2 = test: treat any card as one of these");
#endif
REXCVAR_DEFINE_INT32(gpu_native_texture_slots, 4096, "GPU",
                     "Native renderer: textures kept on the GPU at once in a stage (256-4096; lower only to test "
                     "how it makes room)");
REXCVAR_DECLARE(bool, ge_lan_hide_fades);  // ge_hooks.cpp
REXCVAR_DEFINE_BOOL(gpu_native_fades_in_order, true, "Debug",
                    "Native renderer: smoke, glass and other see-through things in front of a fading body cover it");
REXCVAR_DEFINE_INT32(gpu_native_level_start_frames, 60, "Debug",
                     "Native renderer: a level's opening, its closing scene and this many frames of play after the opening "
                     "wait for their textures instead of leaving things out for a moment (0: never wait)");
REXCVAR_DEFINE_BOOL(gpu_native_async_textures, true, "GPU",
                    "Native renderer: prepare new textures past ~1 ms a frame on a worker thread (in level)");
REXCVAR_DEFINE_BOOL(gpu_native_pace, true, "GPU",
                    "Native renderer: present each frame at a fixed moment after the frame's usual arrival");
REXCVAR_DEFINE_BOOL(gpu_native_present_direct, true, "GPU",
                    "Native renderer: the presenter shows each frame the moment it is handed over; off = its "
                    "own pacing thread times it a second time (as up to v0.9.8e)");
REXCVAR_DEFINE_INT32(gpu_native_pace_margin_us, 2000, "GPU",
                     "Native renderer: how long after a frame's usual arrival it is presented (paced presents)");
REXCVAR_DEFINE_INT32(gpu_native_frame_stats, 0, "GPU",
                     "Log guest frame times (Swap to Swap) every this many frames, native or Xenos (0 = off)");
REXCVAR_DEFINE_INT32(gpu_native_debug_clear, 0, "GPU",
                     "Native renderer test: clear to this 0xRRGGBB instead of the game's colour (0 = off)");
REXCVAR_DEFINE_STRING(gpu_native_screenshot, "", "GPU",
                      "Native renderer test: save the next picture the game shows to <exe>\\screenshots\\<name>.bmp "
                      "(then cleared). The test pipe sets it with CVAR=gpu_native_screenshot=<name>");
// Frame Rate (HIGHFPS-NOTES.md): see "Frame interpolation" below. Help & Options > Display.
// The game itself always runs at 60; above 60 the renderer draws extra pictures between its
// frames with every moving thing (camera, characters, doors) placed in between (interpolated).
REXCVAR_DEFINE_INT32(ge_frame_rate, 60, "Video",
                     "Pictures a second the new renderer shows: 60 = the game's own frames (default); 61-1000 = "
                     "that many, the extra ones drawn in between the game's 60 frames (interpolated, about one game "
                     "frame later); 0 = Unlimited (as many as the PC can draw; the screen's refresh rate with "
                     "V-Sync on); 1 = the screen's refresh rate. The game's speed and timing never change. With "
                     "V-Sync on never more than the screen refreshes. Off in split-screen")
    .range(0, 1000);
REXCVAR_DEFINE_DOUBLE(gpu_native_interp_lead_ms, 0.0, "GPU",
                      "Frame Rate test: if above 0, the time from a game frame's moment to its first in-between "
                      "picture is fixed at this (0 = learned from how long the GPU takes)");
REXCVAR_DEFINE_INT32(gpu_native_interp_dump, 0, "GPU",
                     "Frame Rate test: save the next this many pictures shown (in-between and real) to "
                     "<exe>\\screenshots\\interp-<frame>-<n>.bmp with their alpha in the log (then cleared)");
REXCVAR_DEFINE_INT32(gpu_native_interp_dump_at, 0, "GPU",
                     "Frame Rate test: gpu_native_interp_dump waits for this level frame (0 = at once); the frames it "
                     "saves also log every draw's pairing");
REXCVAR_DEFINE_DOUBLE(gpu_native_interp_vblank_phase, 0.5, "GPU",
                      "Frame Rate with V-Sync on at the screen's rate: where between two refreshes each picture is "
                      "presented (0-1 of a refresh after one; 0.5 = mid-way)")
    .range(0.0, 1.0);
REXCVAR_DEFINE_INT32(gpu_native_interp_max_pictures, 8, "GPU",
                     "Frame Rate: most pictures drawn for one game frame (2-8; 8 = 480 a second)")
    .range(2, 8);
REXCVAR_DEFINE_DOUBLE(gpu_native_interp_alpha, 0.0, "GPU",
                      "Frame Rate test: if above 0, every in-between picture is this far towards the newer "
                      "frame (1 = the newer frame's constants: a replay that should match it); 0 = evenly spaced");
REXCVAR_DEFINE_INT32(gpu_native_interp_debug, 0, "GPU",
                     "Frame Rate test: 1 = show only the in-between pictures, 2 = log every pairing decision "
                     "of the next frame, 3 = a line per frame (pairs, cuts)");
REXCVAR_DEFINE_BOOL(gpu_native_interp_keep_cadence, true, "GPU",
                    "Frame Rate: a frame without in-between pictures (a cut, loading, paused) is "
                    "presented on each of its picture times, so the screen's refreshes stay even");
REXCVAR_DEFINE_DOUBLE(gpu_native_interp_show_gap, 0.0, "GPU",
                      "Frame Rate test: if above 0, the present thread skips a picture that comes less than "
                      "this many ms after the last one shown while a newer one is queued");

HWND g_game_hwnd_for_resize();  // ge_hooks.cpp

namespace plume {
#if GE_NATIVE_D3D12
std::unique_ptr<RenderInterface> CreateD3D12Interface();
#endif
std::unique_ptr<RenderInterface> CreateVulkanInterface();
}

namespace ge {
namespace {
enum class NativeApi { kNone, kD3D12, kVulkan };

#if GE_NATIVE_D3D12
// Windows' build number (RtlGetVersion: GetVersionEx answers by the manifest).
uint32_t windows_build() {
  using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
  OSVERSIONINFOW v{};
  v.dwOSVersionInfoSize = sizeof(v);
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  auto fn = ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
  return fn && fn(&v) == 0 ? v.dwBuildNumber : 0;
}

// Whether Plume can make a Vulkan device: the same call the renderer makes
// later, done once at startup and thrown away. Only asked on old Windows.
bool vulkan_device_works() {
  const auto t0 = std::chrono::steady_clock::now();
  std::unique_ptr<plume::RenderInterface> api = plume::CreateVulkanInterface();
  std::unique_ptr<plume::RenderDevice> dev = api ? api->createDevice("") : nullptr;
  const std::string name = dev ? dev->getDescription().name : std::string();
  const bool ok = dev != nullptr;
  dev.reset();
  api.reset();
  REXLOG_INFO("GENATIVE Vulkan check: {} ({:.0f} ms)", ok ? "device up on " + name : std::string("no device"),
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  return ok;
}
#endif

// The native renderer's graphics API this run, decided once at startup, before
// the presenter is made: the presenter must use the same API, or the native
// frames never reach the window (Vulkan frames under a Direct3D 12 presenter
// showed a black screen with sound: RecompLauncher report on Windows 10 1809).
//  - "vulkan", or "auto" under Wine/Proton: Vulkan. There Direct3D 12 is
//    vkd3d-proton over Vulkan, which drew 16x16 stale/black tiles on AMD RDNA 4
//    (issue #25); Vulkan goes straight to the driver.
//  - "d3d12": Direct3D 12 as asked.
//  - "auto" on Windows: Direct3D 12 from Windows 10 version 2004 (build 19041)
//    on: Plume's device is an ID3D12Device8, which older Windows does not have.
//    Older Windows gets Vulkan, or the classic renderer when Vulkan cannot start
//    either. (A test device here cost 600 ms on every start, so only the build
//    is checked; a Direct3D 12 device that still fails later restarts the game
//    on Vulkan: ensure_device.)
NativeApi chosen_native_api() {
#if !GE_NATIVE_D3D12
  return NativeApi::kVulkan;  // the only API outside Windows
#else
  static const NativeApi chosen = [] {
    const std::string want = REXCVAR_GET(gpu_native_api);
    if (want == "vulkan" || (want == "auto" && RunningUnderWine())) return NativeApi::kVulkan;
    if (want != "auto") return NativeApi::kD3D12;
    const uint32_t build = REXCVAR_GET(gpu_native_test_d3d12_fail) == 1 ? 17763 : windows_build();
    if (build == 0 || build >= 19041) return NativeApi::kD3D12;
    REXLOG_WARN("GENATIVE Windows build {}: Direct3D 12 needs Windows 10 version 2004 (build 19041) or later, "
                "using Vulkan", build);
    if (vulkan_device_works()) return NativeApi::kVulkan;
    REXLOG_WARN("GENATIVE Vulkan cannot start either: using the classic renderer");
    return NativeApi::kNone;
  }();
  return chosen;
#endif
}
}  // namespace

bool NativeUsesVulkan() { return chosen_native_api() == NativeApi::kVulkan; }
// False when no graphics API the native renderer needs can start ("auto" only):
// ge_app.h then uses the classic renderer this run.
bool NativeRendererCanStart() { return chosen_native_api() != NativeApi::kNone; }
}  // namespace ge

using namespace plume;
using namespace ge::texdecode;

namespace {

// --- guest memory -----------------------------------------------------------

inline uint8_t* gmem() { return rex::system::kernel_state()->memory()->virtual_membase(); }
inline uint32_t g32(uint32_t a) {
  uint32_t v;
  std::memcpy(&v, gmem() + a, 4);
  return __builtin_bswap32(v);
}
inline uint16_t g16(uint32_t a) {
  uint16_t v;
  std::memcpy(&v, gmem() + a, 2);
  return __builtin_bswap16(v);
}
// Physical memory at 0xE0000000+ is seen 4 KB further on than the raw guest
// address reads (see ge_native_probe.cpp); shader microcode pointers need it.
// (Windows only: the offset is the host mapping's, see ge_guest_memory.h.)
inline uint32_t gpu_view(uint32_t a) { return a >= 0xE0000000u ? a + ge::E0HostOffset() : a; }

uint64_t fnv1a(const uint8_t* p, size_t n) {
  uint64_t h = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 0x100000001B3ull; }
  return h;
}

void create_scene_targets();
RenderSampleCounts pick_msaa();
// A shader hash this run has seen (created, registered or drawn): pipelines
// remembered with it can be built ahead (see "pipeline recipes" below).
void pipelines_shader_seen(uint64_t hash, bool vertex);
void lower_thread_priority();
void prebuild_device_ready();
void prebuild_collect();
void prebuild_check_stage();
void prebuild_scan();

// Device fields (offsets into the guest D3D device; see native/d3d_functions.toml).
constexpr uint32_t kDevVsConsts = 1920;     // 256 float4, big-endian
constexpr uint32_t kDevPsConsts = 6016;     // 256 float4
constexpr uint32_t kDevVsBools = 2528 * 4;  // dword index 2528
constexpr uint32_t kDevPsBools = 2532 * 4;
constexpr uint32_t kDevVertexDecl = 11812;
constexpr uint32_t kDevPixelShader = 12684;
constexpr uint32_t kDevVertexShader = 12688;
constexpr uint32_t kDevViewport = 12640;    // X, Y, W, H, MinZ, MaxZ (floats)
// The device's register shadows are the GPU packets back to back: values
// 0x2100-0x2114 at 10444, program 0x2180-0x2184, control 0x2200-0x220B at
// 10548, tessellator 0x2280-0x2294, misc from 0x2300 at 10680.
constexpr uint32_t kDevVtxCntl = 10688;     // PA_SU_VTX_CNTL (0x2302): bit 0 = pixel centre

// --- native device ----------------------------------------------------------

// Different textures a stage can have on the GPU at once. A long Aztec run with every weapon in both graphics
// modes used 1,100 (issue #59: at 1,024 the rest drew with one another's pictures).
constexpr uint32_t kTextureSlots = 4096;
constexpr uint32_t kReservedSlots = 32;  // the last ones are for resolves, which can't wait for a free slot
constexpr uint32_t kVolumeSlots = 64;   // layered textures (set 1); 0 = 1x1x1 white
constexpr uint32_t kSamplerSlots = 64;  // sampler descriptors (set 3); 0 = the default sampler
constexpr uint32_t kFrames = 3;  // frames in flight: a GPU clock stall doesn't block the game thread
constexpr uint64_t kUploadSize = 288ull << 20;  // system memory; a level load fills most of a 96 MB third
constexpr uint64_t kSlotUpload = kUploadSize / kFrames;
constexpr uint64_t kSlotConsts = 8ull << 20;        // shader constants per frame (~8 KB a draw; Dam ~5.3 MB)
// The game draws for a 1280x720 EDRAM frame (guest pixels); the scene targets
// are that times the Render Scale (ge::ActiveRenderScale, set at device start).
constexpr uint32_t kGuestW = 1280, kGuestH = 720;
// The native renderer's API this run: Vulkan when gpu_native_api says so, or
// when Direct3D 12 could not start on auto.
bool g_vulkan = false;
float g_scene_scale = 1.0f;  // 1, 1.5 (1920x1080), 2 or 3
uint32_t g_scene_w = kGuestW, g_scene_h = kGuestH;
constexpr RenderFormat kSceneFormat = RenderFormat::B8G8R8A8_UNORM;
// Scene depth with stencil: fading characters (issue #32) write their fade
// alpha into the stencil, which a later pass reads back through a texture.
constexpr RenderFormat kDepthFormat = RenderFormat::D32_FLOAT_S8_UINT;
// Depth is kept the other way round, 1 at the near plane and 0 far away (issue
// #63). A float is finest near 0. The game's way, depth is about 1 - near / w,
// and with near 2 and far 75000 everything beyond a few metres sits just under
// 1, where floats are 6e-8 apart: 0.75 units (centimetres) at 50 m, 7 at 150 m,
// so distant surfaces closer than that flickered. The shaders do the turn
// (precise_depth in ge_native_shaders.cpp); tests, clears, viewport depth
// ranges and the copies the game reads back follow here.
bool g_reversed_z = false;
float host_depth(float guest) { return g_reversed_z ? 1.0f - guest : guest; }

// A vertex input. For declarations: stream = D3D stream, type = D3DDECLTYPE.
// For a shader's own vertex fetches: stream = vertex fetch constant slot, type
// = Xenos format | signed << 8 | integer << 9 (the same bits D3DDECLTYPE uses).
constexpr uint16_t kIdentitySwizzle = 0x688;  // vfetch dst swizzle x,y,z,w (3 bits each)

// Vulkan matches vertex inputs by location: XenosRecomp's [[vk::location]] for
// a D3D declaration usage (USAGE_LOCATIONS in shader_recompiler.cpp).
uint32_t vk_location(uint32_t usage, uint32_t index) {
  switch (usage) {
    case 0: return index == 1 ? 15 : 0;                        // Position
    case 1: return 10;                                         // BlendWeight
    case 2: return 9;                                          // BlendIndices
    case 3: return 1;                                          // Normal
    case 5: return index < 4 ? 4 + index : 12 + (index - 4);   // TexCoord
    case 6: return 2;                                          // Tangent
    case 7: return 3;                                          // Binormal
    case 10: return index == 1 ? 11 : 8;                       // Color
    default: return 0;
  }
}

struct Element {
  uint16_t stream, offset;
  uint32_t type;
  uint8_t usage, index;
  int8_t exp = 0;  // vfetch exponent adjust: values scale by 2^exp
  // Destination swizzle D3D patched into the live vfetch (e.g. BGRA for a
  // D3DCOLOR) where the shader was compiled from an identity template:
  // applied while decoding, since the translated shader doesn't know it.
  uint16_t swizzle = kIdentitySwizzle;
};

struct HostShader {
  std::unique_ptr<RenderShader> shader;
  std::vector<Element> inputs;                  // vertex shaders: from the microcode
  std::vector<uint8_t> container;               // vertex shaders: for re-parsing live microcode
  uint32_t cb_bytes = 4096;                     // constant-buffer bytes the shader reads (<hash>.cbsize)
  uint64_t regs[4] = {~0ull, ~0ull, ~0ull, ~0ull};  // vertex shaders: the float registers its constant table declares
  uint16_t skin = 0, skin_n = 0;                // its matrices (c_skinning): first register, registers (3 a matrix)
  std::unordered_map<uint16_t, uint32_t> strides;  // fetch slot -> stride in bytes
  uint64_t hash = 0;
  bool missing = false;
};

struct TextureJob;
struct ResolvedTexture {
  std::unique_ptr<RenderTexture> texture;
  uint32_t slot = 0;
  std::shared_ptr<TextureJob> job;  // being prepared on the texture worker
  // Textures outside the CAFF heap can be rewritten by the game (classic Dam's
  // 4x4 sky colour ramp): their bytes are re-hashed once a frame when used.
  bool dynamic = false;
  uint32_t addr = 0, span = 0;
  uint64_t content = 0, checked_frame = 0;
  uint64_t used_frame = 0;  // last frame a draw used it (free_unused_textures)
  // Texture packs: which texture this is, and its picture in the packs of Graphics 1
  // and 2 (nullptr: none), as looked up when g_packs.serial was pack_serial.
  uint64_t key = 0;
  struct PackPicture* pack[2] = {};
  uint32_t pack_serial = 0;
  uint8_t dumped = 0;  // bit 0 while Remastered was shown, bit 1 Classic
  int art = -2;        // its recipe in ge_new_art.cpp: -1 none, -2 not looked up
  uint32_t width = 0, height = 0;  // the game's own
  // A / B / Start button picture: uploaded blank while no controller is
  // connected (ge_hide_button_icons), as the Xenos texture cache does it.
  bool icon = false, icon_hidden = false;
  // Full-size depth resolve not copied yet (copy_pending_depth), and the last
  // frame a draw sampled this depth texture (0: never).
  bool depth_pending = false;
  uint64_t depth_used_frame = 0;
  uint32_t made = 0;  // how often its texture was made: a new one can lie where the old one did
  // Depth resolve: its stencil as an RGBA8 texture (every channel = stencil /
  // 255), for the game's 8888 texture over the same memory (stencil_alias).
  std::unique_ptr<RenderTexture> stencil;
  uint32_t stencil_slot = 0;
  // The frame that last resolved into it (Frame Smoothing: a draw sampling an earlier frame's
  // resolve reads the last frame's picture, which the in-between pictures' replays rewrote).
  uint64_t written_frame = 0;
};

// A layered guest texture (volume_slot): its own copy, for the shaders' 3D fetches.
struct VolumeTexture {
  std::unique_ptr<RenderTexture> texture;
  uint32_t slot = 0;  // UINT32_MAX: can't be uploaded
  uint32_t addr = 0, span = 0;
  bool dynamic = false;  // outside the CAFF heap: re-hashed once a frame when used
  uint64_t content = 0, checked_frame = 0;
};

// A piece of a pooled GPU buffer (vertex or index cache entries). Each committed
// buffer costs 64 KB at least and ~0.5 ms to create: Dam's level load made 500
// of them in one frame.
struct GpuAlloc {
  RenderBuffer* buffer = nullptr;
  uint64_t offset = 0;
  uint32_t size_class = 0;  // capacity = class_bytes(size_class)
  explicit operator bool() const { return buffer != nullptr; }
};

// Size classes: four per doubling from 256 bytes (at most ~19% rounding,
// against up to 2x with powers of two).
constexpr uint32_t kSizeClasses = 128;
inline uint64_t class_bytes(uint32_t c) {
  const uint64_t base = 256ull << (c / 4);
  return base + (base / 4) * (c % 4);
}

struct BufferPool {
  uint64_t chunk = 32ull << 20;
  RenderBufferFlags flags = RenderBufferFlag::NONE;
  std::vector<std::unique_ptr<RenderBuffer>> chunks;
  uint64_t bump = UINT64_MAX;  // into chunks.back(); MAX = no chunk yet
  std::vector<GpuAlloc> free_lists[kSizeClasses];
};

struct Native {
  std::unique_ptr<RenderInterface> api;
  std::unique_ptr<RenderDevice> device;
  std::unique_ptr<RenderCommandQueue> queue;
  std::unique_ptr<RenderSwapChain> swapchain;
  // Two frames in flight: frame N records into slot N % 2 while the GPU may
  // still run frame N-1. A slot's list, fence and half of the upload ring are
  // reused only after waiting for its fence.
  std::unique_ptr<RenderCommandList> cmds[kFrames];
  std::unique_ptr<RenderCommandFence> fences[kFrames];
  RenderCommandList* cmd = nullptr;
  RenderCommandFence* fence = nullptr;
  uint32_t slot = 0;
  bool pending[kFrames] = {};  // a submission signalling that slot's fence not waited for yet (Plume's
                         // wait blocks on an event: never wait without one, or twice)
  struct Retired { uint64_t frame; BufferPool* pool; GpuAlloc alloc; };
  std::vector<Retired> retired;  // returned to their pool 2 frames later
  struct RetiredTexture { uint64_t frame; std::unique_ptr<RenderTexture> texture; uint32_t slot; bool volume = false; };
  std::vector<RetiredTexture> retired_textures;  // re-uploaded dynamic textures: freed kFrames frames later
  struct RetiredSet { uint64_t frame; std::unique_ptr<RenderDescriptorSet> set; };
  std::vector<RetiredSet> retired_sets;  // replaced depth-copy sets: a frame in flight may still use them
  std::vector<uint32_t> free_slots, free_volume_slots;
  BufferPool vertex_pool, index_pool;
  std::unique_ptr<RenderCommandSemaphore> acquire;
  std::vector<std::unique_ptr<RenderCommandSemaphore>> release;
  std::vector<std::unique_ptr<RenderFramebuffer>> swap_framebuffers;

  // Presenter output (gpu_native_presenter): finished frames go to the SDK
  // presenter, which has a D3D12 device of its own (window, ImGui overlays,
  // FSR), through textures and fences shared between the two devices. Ours:
  // copy frame k into tex[k], signal `ready`. The presenter's queue: wait for
  // `ready`, convert tex[k] into its guest output, signal `done`; tex[k] is
  // written again only after that.
  struct Out {
    rex::ui::Presenter* presenter = nullptr;
#if GE_NATIVE_D3D12
    ID3D12Device* pdev = nullptr;  // the presenter's device and direct queue
    ID3D12CommandQueue* pqueue = nullptr;
    // Shared frames: 3, or up to kOutMax with Frame Rate above 60 (each picture queued for the screen
    // needs one; made as they are needed, see interp_ensure_frames).
    static constexpr uint32_t kOutMax = 16;
    uint32_t count = 3;
    ID3D12Resource* tex[kOutMax] = {};   // shared frames, opened by our device ...
    ID3D12Resource* ptex[kOutMax] = {};  // ... and by the presenter's
    ID3D12Fence* ready = nullptr;  // created by ours
    ID3D12Fence* ready_p = nullptr;
    ID3D12Fence* done_p = nullptr;  // created by the presenter's
    ID3D12Fence* done = nullptr;
    uint64_t ready_value = 0, done_value = 0;
    uint64_t tex_ready[kOutMax] = {}, tex_done[kOutMax] = {}, list_done[kOutMax] = {};
    ID3D12CommandAllocator* alloc[kOutMax] = {};  // the presenter's lists (a ring: 4 pictures a frame need more than 3)
    // Frames and lists in turn: 3 as before Frame Smoothing; kOutMax while pictures go through the
    // present thread (present_via_thread).
    uint32_t ring = 3;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12RootSignature* root = nullptr;
    ID3D12PipelineState* pso = nullptr;
    ID3D12DescriptorHeap* heap = nullptr;
    UINT heap_step = 0;
    uint32_t next = 0, next_list = 0;
    // Menu backdrop pictures (16:9 and 21:9), loaded on first use.
    ID3D12Resource* backdrop[2] = {};
    ID3D12Resource* backdrop_upload[2] = {};
    uint32_t backdrop_w[2] = {}, backdrop_h[2] = {};
    bool backdrop_tried[2] = {};
    // The game's gamma ramp as a 256 x 1 texture (one upload buffer per list).
    ID3D12Resource* ramp = nullptr;
    ID3D12Resource* ramp_upload[kOutMax] = {};
    uint32_t ramp_version = 0;
    bool ramp_ready = false;
    HANDLE event = nullptr;
#endif
    bool vk = false;  // Vulkan: frames go through ge_native_vk_out.cpp
    uint64_t vk_handoff[kFrames] = {};  // per frame slot: its hand-off's number (ge::native_vk::WaitPresent)
  } out;
  // D3DDevice_SetGammaRamp: the display gamma ramp the Xenos path applies to
  // every frame on the way out (its 256-entry table, for 8_8_8_8 front buffers).
  uint16_t gamma_ramp[256 * 3] = {};  // R, G, B; 16-bit values
  uint32_t gamma_ramp_version = 0;

  std::unique_ptr<RenderPipelineLayout> layout;
  std::unique_ptr<RenderDescriptorSet> textures;
  std::unique_ptr<RenderDescriptorSet> volumes;
  std::unique_ptr<RenderDescriptorSet> samplers;
  std::unique_ptr<RenderSampler> default_sampler;
  std::unique_ptr<RenderTexture> white, white_volume;
  std::unique_ptr<RenderBuffer> upload;
  // Shader constants: written to a per-slot upload range, copied in one go into
  // a GPU-local buffer by a short list submitted just before the frame's list
  // (the draws' root CBVs point at the GPU-local copy, not at system memory).
  std::unique_ptr<RenderBuffer> const_upload;
  uint8_t* const_ptr = nullptr;
  std::unique_ptr<RenderBuffer> const_gpu[kFrames];
  std::unique_ptr<RenderCommandList> const_lists[kFrames];
  uint64_t const_used = 0;
  std::unordered_map<uint64_t, uint64_t> const_dedup;  // block hash -> offset, this submission
  std::unique_ptr<RenderQueryPool> timestamps;  // GPU time per frame: [0] frame start, [1] end
  // One-frame profile (gpu_native_profile_frame): a timestamp after every
  // operation; the time since the previous one is that operation's.
  std::unique_ptr<RenderQueryPool> prof_pool;
  std::vector<std::string> prof_labels;
  bool prof_active = false;
  double gpu_ms_sum = 0, gpu_ms_max = 0, copy_ms_sum = 0;
  uint32_t gpu_frames = 0;
  uint8_t* upload_ptr = nullptr;
  uint64_t upload_used = 0;  // within the current slot's half

  RenderMultisampling msaa;  // scene sample count (gpu_native_msaa)
  // Render targets. The game's scene target (bound with a depth surface) is
  // the MSAA scene above; a target bound without depth (the post-process pass
  // into 400076A0) gets a single-sample colour target of its own, per guest
  // surface. bind_target() makes the bound one match what the game has set.
  struct ColorTarget {
    std::unique_ptr<RenderTexture> color;
    std::unique_ptr<RenderFramebuffer> fb;
  };
  std::unordered_map<uint32_t, ColorTarget> color_targets;
  uint32_t guest_rt = 0, guest_depth = 0, front_buffer = 0, scene_surface = 0;
  RenderFramebuffer* bound_fb = nullptr;
  RenderTexture* bound_color = nullptr;
  bool bound_scene = true;
  uint32_t last_resolve_dest = 0;
  bool draws_since_resolve = true;
  bool resolve_clear_set = false;  // the last resolve asked for a clear to this
  float resolve_clear[4] = {0, 0, 0, 1};
  float resolve_clear_z = 1.0f;
  // Scene depth since its last clear: the clear value, and whether a draw has
  // written depth since (then a depth resolve would need the real contents).
  float depth_clear = 1.0f;
  uint32_t stencil_clear = 0;
  bool depth_written = true;  // or stencil
  // Bumped by every depth-writing draw and depth clear: a full depth resolve
  // whose destination already holds this generation is skipped (the game
  // resolves the same depth more than once a frame).
  uint64_t depth_gen = 1;
  uint32_t depth_copies = 0;  // full depth copies, for the 600-frame log line
  std::vector<uint32_t> depth_pending;  // destinations with ResolvedTexture::depth_pending
  // Depth resolve pass (native_depth_resolve): sample 0 of the scene depth
  // into an R32F texture per destination.
  std::unique_ptr<RenderPipelineLayout> depth_layout;
  std::unique_ptr<RenderShader> depth_shader;
  std::unique_ptr<RenderPipeline> depth_pipe;
  std::unique_ptr<RenderTextureView> depth_view;    // depth plane of the scene depth
  std::unique_ptr<RenderTextureView> stencil_view;  // its stencil plane (R8_UINT)
  bool depth_pass_failed = false;
  std::unordered_map<uint32_t, std::unique_ptr<RenderDescriptorSet>> depth_sets;
  // The game reads a depth resolve's stencil through another texture object
  // (8888) over the same memory: its base address -> the depth resolve's
  // destination (texture object).
  std::unordered_map<uint32_t, uint32_t> stencil_alias;
  // Fading bodies with what is in front of them (see "fading bodies" below).
  struct FadeLayer {
    uint32_t color_dest = 0, depth_dest = 0;  // the guest textures the bodies were resolved into
    bool bodies = false;  // this frame has some, and they are not laid over the scene yet
    bool filled = false;  // color / depth hold them, as does every see-through draw since
    bool shown = false;   // the game's draws read `color` in color_dest's place
    std::unique_ptr<RenderTexture> color, depth;  // single-sampled, the scene's size
    std::unique_ptr<RenderFramebuffer> fb;
    uint32_t slot = 0;
    std::unique_ptr<RenderPipelineLayout> layout;
    std::unique_ptr<RenderShader> vs, ps;
    std::unique_ptr<RenderPipeline> fill;
    std::unique_ptr<RenderDescriptorSet> set;
    const RenderTexture* set_color = nullptr;  // what `set` was made for
    const RenderTexture* set_depth = nullptr;
    uint32_t set_made = 0;
    bool failed = false;
    std::unordered_set<uint64_t> asked;  // pipelines given to the workers
    uint32_t asked_stage = ~0u;
  } fade;
  std::unique_ptr<RenderTexture> scene;
  std::unique_ptr<RenderTexture> scene_depth;
  std::unique_ptr<RenderFramebuffer> scene_fb;

  std::unordered_map<uint32_t, HostShader> shaders;            // guest shader object
  std::unordered_map<uint32_t, uint32_t> created_blobs;        // object -> container (boot shaders)
  // Shaders a level registered in place (warm_registered_shaders): object ->
  // vertex?, the hash its bytes had last frame and the frame it was registered.
  struct WarmEntry { bool vertex; uint64_t last_hash; uint64_t frame; };
  std::unordered_map<uint32_t, WarmEntry> warm;
  uint32_t warm_requested = 0;
  struct PipeEntry {
    std::unique_ptr<RenderPipeline> pipeline;  // null: creation failed (its draws are skipped)
    uint32_t stage = ~0u;                      // the stage it was last used in (pipeline recipes)
  };
  std::unordered_map<uint64_t, PipeEntry> pipelines;
  std::unordered_map<uint32_t, ResolvedTexture> resolved;      // guest texture -> host copy
  std::unordered_map<uint64_t, ResolvedTexture> textures_by_fetch;  // fetch constant hash -> upload
  std::unordered_map<uint64_t, VolumeTexture> volumes_by_fetch;     // the same for layered textures' 3D copies
  uint32_t textures_stage = 0;  // the stage textures_by_fetch was filled in (begin_frame)
  uint32_t stage_frames = 0;    // frames of that stage drawn so far
  uint32_t play_frames = 0;     // ... and since its opening ended (0x82F1F920, the camera: 1 to 3 the opening, 4 play, 7 the closing scene)
  uint32_t late_frames = 0, late_draws = 0, late_last = 0;  // up to 120 of those: frames and draws left out for a texture, the last one
  std::vector<std::unique_ptr<RenderSampler>> sampler_objects;
  std::unordered_map<uint64_t, uint32_t> sampler_slots;        // filter/clamp/mip key -> sampler slot
  bool samplers_full = false;                                  // (begin_frame empties the table)
  // Decoded vertex data kept on the GPU between frames (see cached_vertices).
  struct VertexCacheEntry {
    GpuAlloc buffer;
    uint64_t capacity = 0, content = 0, last_frame = 0;
    uint32_t misses = 0;  // content changes seen: past a few, decoded into the ring every time
  };
  std::unordered_map<uint64_t, VertexCacheEntry> vertex_cache;
  // Converted 32-bit index lists of indexed draws, the same way (index fetch from
  // the upload heap, i.e. system memory, made Dam's big draws slow on the GPU).
  struct IndexCacheEntry {
    GpuAlloc buffer;
    uint64_t capacity = 0, content = 0, last_frame = 0;
    uint32_t misses = 0, count = 0, vcount = 0;
    int64_t lo = 0;
    RenderPrimitiveTopology topo = RenderPrimitiveTopology::TRIANGLE_LIST;
  };
  std::unordered_map<uint64_t, IndexCacheEntry> index_cache;
  uint32_t vcache_hits = 0, vcache_misses = 0, last_vcache_hits = 0, last_vcache_misses = 0;
  uint32_t next_slot = 1, next_volume_slot = 1;
  uint64_t slots_checked_frame = 0;  // free_unused_textures

  bool failed = false;
  bool recording = false;
  bool layout_bound = false;  // root signature + descriptor tables set on the current list
  uint64_t frames = 0;
  uint32_t draws = 0, skipped = 0;
  uint32_t skip_reason[8] = {};  // shader, decl, prim, range, stream, pipeline, upload
  // Creation work on the game thread this frame (and the last presented one).
  double pipe_ms = 0, tex_ms = 0, last_pipe_ms = 0, last_tex_ms = 0;
  double sect[5] = {}, last_sect[5] = {};
  double present_ms[4] = {};  // last present: acquire, submit, present, fence wait
  double tex_decode_ms = 0, tex_mip_ms = 0, last_tex_decode_ms = 0, last_tex_mip_ms = 0;
  double vdecode_ms = 0, last_vdecode_ms = 0;
  double flush_ms = 0, alloc_ms = 0, hash_ms = 0, last_flush_ms = 0, last_alloc_ms = 0, last_hash_ms = 0;
  uint32_t flushes = 0, last_flushes = 0;  // draw path: parse, indices, decode, state+submit, total
  uint32_t pipe_n = 0, tex_n = 0, last_pipe_n = 0, last_tex_n = 0;
  uint32_t tex_requests = 0;  // new textures asked for this frame (many = a level load)
  // Present pacing and its statistics.
  double pace_period = 1000.0 / 60.0, pace_next = 0, pace_last_arrival = 0, pace_waited_ms = 0;
  double pace_last_present = 0, pace_wait_sum = 0;
  std::vector<double> present_intervals;
  uint32_t last_counter = 0, double_steps = 0;
};

Native g;

// --- Frame interpolation (ge_frame_rate; HIGHFPS-NOTES.md) ---- ---------------------------
//
// Ported from the Perfect Dark port's Frame Smoothing (pd-fps-wt FPS-NOTES.md, approach B).
// The game keeps stepping 60 times a second. Every command of a frame's list is recorded as it
// is made (RecList forwards it to the real list and keeps a copy), and with it, per draw, the
// vertex shader constants it was given (matrices among them). Once the frame is done, its
// recording is replayed into another list with each draw's constants blended towards the same
// draw of the frame before (paired by shaders, primitive, count, first texture and viewport),
// and those pictures are shown between the last frame and this one. Draws with no partner are
// drawn as the newer frame has them; a draw whose constants jumped (a cut, a respawn) is not
// blended; a frame where many did is shown as it is. Pixels only: gameplay, input, timing of
// the game and network play don't change.
struct RecList final : RenderCommandList {
  RenderCommandList* real = nullptr;
  bool rec = false;   // keep copies of the commands (Frame Smoothing on)
  bool bad = false;   // this frame can't be replayed (submitted part-way: flush_mid_frame)
  std::vector<std::function<void(RenderCommandList*)>> ops;

  template <class F> void keep(F&& f) { if (rec) ops.emplace_back(std::forward<F>(f)); }

  void begin() override { real->begin(); ops.clear(); bad = false; }
  void end() override { real->end(); }
  void barriers(RenderBarrierStages s, const RenderBufferBarrier* b, uint32_t nb, const RenderTextureBarrier* t,
                uint32_t nt) override {
    real->barriers(s, b, nb, t, nt);
    if (!rec) return;
    std::vector<RenderBufferBarrier> bb(b, b + nb);
    std::vector<RenderTextureBarrier> tb(t, t + nt);
    ops.emplace_back([s, bb = std::move(bb), tb = std::move(tb)](RenderCommandList* l) {
      l->barriers(s, bb.data(), uint32_t(bb.size()), tb.data(), uint32_t(tb.size()));
    });
  }
  void dispatch(uint32_t x, uint32_t y, uint32_t z) override {
    real->dispatch(x, y, z);
    keep([=](RenderCommandList* l) { l->dispatch(x, y, z); });
  }
  void traceRays(uint32_t w, uint32_t h, uint32_t d, RenderBufferReference t, const RenderShaderBindingGroupsInfo& i) override {
    real->traceRays(w, h, d, t, i);
    bad = true;
  }
  void drawInstanced(uint32_t a, uint32_t b, uint32_t c, uint32_t d) override {
    real->drawInstanced(a, b, c, d);
    keep([=](RenderCommandList* l) { l->drawInstanced(a, b, c, d); });
  }
  void drawIndexedInstanced(uint32_t a, uint32_t b, uint32_t c, int32_t d, uint32_t e) override {
    real->drawIndexedInstanced(a, b, c, d, e);
    keep([=](RenderCommandList* l) { l->drawIndexedInstanced(a, b, c, d, e); });
  }
  void setPipeline(const RenderPipeline* p) override {
    real->setPipeline(p);
    keep([=](RenderCommandList* l) { l->setPipeline(p); });
  }
  void setComputePipelineLayout(const RenderPipelineLayout* p) override {
    real->setComputePipelineLayout(p);
    keep([=](RenderCommandList* l) { l->setComputePipelineLayout(p); });
  }
  void setComputePushConstants(uint32_t r, const void* data, uint32_t off, uint32_t size) override {
    real->setComputePushConstants(r, data, off, size);
    if (!rec) return;
    std::vector<uint8_t> v(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    ops.emplace_back([=, v = std::move(v)](RenderCommandList* l) { l->setComputePushConstants(r, v.data(), off, size); });
  }
  void setComputeDescriptorSet(RenderDescriptorSet* s, uint32_t i) override {
    real->setComputeDescriptorSet(s, i);
    keep([=](RenderCommandList* l) { l->setComputeDescriptorSet(s, i); });
  }
  void setGraphicsPipelineLayout(const RenderPipelineLayout* p) override {
    real->setGraphicsPipelineLayout(p);
    keep([=](RenderCommandList* l) { l->setGraphicsPipelineLayout(p); });
  }
  void setGraphicsPushConstants(uint32_t r, const void* data, uint32_t off, uint32_t size) override;  // below (Vulkan: a draw's constants)
  void setGraphicsPushConstantsKept(uint32_t r, const void* data, uint32_t off, uint32_t size) {
    if (!rec) return;
    std::vector<uint8_t> v(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    ops.emplace_back([=, v = std::move(v)](RenderCommandList* l) { l->setGraphicsPushConstants(r, v.data(), off, size); });
  }
  void setGraphicsDescriptorSet(RenderDescriptorSet* s, uint32_t i) override {
    real->setGraphicsDescriptorSet(s, i);
    keep([=](RenderCommandList* l) { l->setGraphicsDescriptorSet(s, i); });
  }
  void setGraphicsRootDescriptor(RenderBufferReference ref, uint32_t i) override;  // below (a draw's constants)
  void setRaytracingPipelineLayout(const RenderPipelineLayout* p) override { real->setRaytracingPipelineLayout(p); bad = true; }
  void setRaytracingPushConstants(uint32_t r, const void* d, uint32_t o, uint32_t s) override {
    real->setRaytracingPushConstants(r, d, o, s);
    bad = true;
  }
  void setRaytracingDescriptorSet(RenderDescriptorSet* s, uint32_t i) override { real->setRaytracingDescriptorSet(s, i); bad = true; }
  void setIndexBuffer(const RenderIndexBufferView* v) override {
    real->setIndexBuffer(v);
    if (!rec) return;
    const bool has = v != nullptr;
    const RenderIndexBufferView copy = has ? *v : RenderIndexBufferView();
    ops.emplace_back([=](RenderCommandList* l) { l->setIndexBuffer(has ? &copy : nullptr); });
  }
  void setVertexBuffers(uint32_t start, const RenderVertexBufferView* v, uint32_t n, const RenderInputSlot* s) override {
    real->setVertexBuffers(start, v, n, s);
    if (!rec) return;
    std::vector<RenderVertexBufferView> vv(v, v + n);
    std::vector<RenderInputSlot> ss;
    if (s) ss.assign(s, s + n);
    ops.emplace_back([=, vv = std::move(vv), ss = std::move(ss)](RenderCommandList* l) {
      l->setVertexBuffers(start, vv.data(), n, ss.empty() ? nullptr : ss.data());
    });
  }
  void setViewports(const RenderViewport* v, uint32_t n) override {
    real->setViewports(v, n);
    if (!rec) return;
    std::vector<RenderViewport> vv(v, v + n);
    ops.emplace_back([vv = std::move(vv)](RenderCommandList* l) { l->setViewports(vv.data(), uint32_t(vv.size())); });
  }
  void setScissors(const RenderRect* r, uint32_t n) override {
    real->setScissors(r, n);
    if (!rec) return;
    std::vector<RenderRect> rr(r, r + n);
    ops.emplace_back([rr = std::move(rr)](RenderCommandList* l) { l->setScissors(rr.data(), uint32_t(rr.size())); });
  }
  void setFramebuffer(const RenderFramebuffer* f) override {
    real->setFramebuffer(f);
    keep([=](RenderCommandList* l) { l->setFramebuffer(f); });
  }
  void setDepthBias(float a, float b, float c) override {
    real->setDepthBias(a, b, c);
    keep([=](RenderCommandList* l) { l->setDepthBias(a, b, c); });
  }
  // (Not pure in the interface: without this the stencil reference never reached the list while
  // Frame Rate recorded, so draws with a stencil test, like Dam's road doors, went missing.)
  void setStencilReference(uint32_t ref) override {
    real->setStencilReference(ref);
    keep([=](RenderCommandList* l) { l->setStencilReference(ref); });
  }
  void clearColor(uint32_t i, RenderColor c, const RenderRect* r, uint32_t n) override {
    real->clearColor(i, c, r, n);
    if (!rec) return;
    std::vector<RenderRect> rr(r, r + n);
    ops.emplace_back([=, rr = std::move(rr)](RenderCommandList* l) {
      l->clearColor(i, c, rr.empty() ? nullptr : rr.data(), uint32_t(rr.size()));
    });
  }
  void clearDepthStencil(bool d, bool s, float dv, uint32_t sv, const RenderRect* r, uint32_t n) override {
    real->clearDepthStencil(d, s, dv, sv, r, n);
    if (!rec) return;
    std::vector<RenderRect> rr(r, r + n);
    ops.emplace_back([=, rr = std::move(rr)](RenderCommandList* l) {
      l->clearDepthStencil(d, s, dv, sv, rr.empty() ? nullptr : rr.data(), uint32_t(rr.size()));
    });
  }
  void copyBufferRegion(RenderBufferReference d, RenderBufferReference s, uint64_t n) override {
    real->copyBufferRegion(d, s, n);
    keep([=](RenderCommandList* l) { l->copyBufferRegion(d, s, n); });
  }
  void copyTextureRegion(const RenderTextureCopyLocation& d, const RenderTextureCopyLocation& s, uint32_t x, uint32_t y,
                         uint32_t z, const RenderBox* box) override {
    real->copyTextureRegion(d, s, x, y, z, box);
    if (!rec) return;
    const bool has = box != nullptr;
    const RenderBox b = has ? *box : RenderBox();
    ops.emplace_back([=](RenderCommandList* l) { l->copyTextureRegion(d, s, x, y, z, has ? &b : nullptr); });
  }
  void copyBuffer(const RenderBuffer* d, const RenderBuffer* s) override {
    real->copyBuffer(d, s);
    keep([=](RenderCommandList* l) { l->copyBuffer(d, s); });
  }
  void copyTexture(const RenderTexture* d, const RenderTexture* s) override {
    real->copyTexture(d, s);
    keep([=](RenderCommandList* l) { l->copyTexture(d, s); });
  }
  void resolveTexture(const RenderTexture* d, const RenderTexture* s) override {
    real->resolveTexture(d, s);
    keep([=](RenderCommandList* l) { l->resolveTexture(d, s); });
  }
  void resolveTextureRegion(const RenderTexture* d, uint32_t x, uint32_t y, const RenderTexture* s, const RenderRect* r,
                            RenderResolveMode m) override {
    real->resolveTextureRegion(d, x, y, s, r, m);
    if (!rec) return;
    const bool has = r != nullptr;
    const RenderRect rr = has ? *r : RenderRect();
    ops.emplace_back([=](RenderCommandList* l) { l->resolveTextureRegion(d, x, y, s, has ? &rr : nullptr, m); });
  }
  void buildBottomLevelAS(const RenderAccelerationStructure* a, RenderBufferReference b,
                          const RenderBottomLevelASBuildInfo& i) override { real->buildBottomLevelAS(a, b, i); bad = true; }
  void buildTopLevelAS(const RenderAccelerationStructure* a, RenderBufferReference b, RenderBufferReference c,
                       const RenderTopLevelASBuildInfo& i) override { real->buildTopLevelAS(a, b, c, i); bad = true; }
  void discardTexture(const RenderTexture* t) override {
    real->discardTexture(t);
    keep([=](RenderCommandList* l) { l->discardTexture(t); });
  }
  // Queries and timestamps belong to the real frame only.
  void resetQueryPool(const RenderQueryPool* p, uint32_t f, uint32_t n) override { real->resetQueryPool(p, f, n); }
  void writeTimestamp(const RenderQueryPool* p, uint32_t i) override { real->writeTimestamp(p, i); }
};
RecList g_rec;

// The API's own list under the recorder (raw D3D12 / Vulkan calls go to it).
inline RenderCommandList* real_cmd() { return g.cmd == &g_rec ? g_rec.real : g.cmd; }

// One draw of a recorded frame, for pairing and blending (set_common_state).
struct InterpDraw {
  uint64_t vs = 0, ps = 0;
  uint32_t prim = 0, count = 0, tex0 = 0;
  uint32_t vp = 0;            // the guest viewport's place and size, hashed
  bool up = false;            // vertices given with the draw (DrawVerticesUP, Begin/EndVertices)
  uint32_t op = 0;            // index in g_rec.ops of its vertex-constant root descriptor
  uint32_t bytes = 0;         // the constant block's size (what the shader reads)
  std::vector<float> c;       // the block, little-endian floats as uploaded
  uint64_t push[3] = {};      // Vulkan: the draw's push constants (vertex, pixel, shared constant addresses)
  uint64_t regs[4] = {~0ull, ~0ull, ~0ull, ~0ull};  // the float registers its vertex shader declares (HostShader::regs)
  bool declares(uint32_t r) const { return r >= 256 || ((regs[r >> 6] >> (r & 63)) & 1); }
  uint16_t skin = 0, skin_n = 0;  // its matrices' registers (HostShader::skin)
  uint64_t newer[4] = {};     // (pairing) registers of matrices that jumped: the newer frame's, carried in the replay
  uint32_t newer_n = 0;       // (pairing) such matrices
  bool is_newer(uint32_t r) const { return r < 256 && ((newer[r >> 6] >> (r & 63)) & 1); }
  float step = -1;            // its largest translation change from its partner (interp_pair_frame), which
                              // the next frame's jump test compares with; -1: not paired (not known)
  // How its first kMatchFloats constants changed since its partner (interp_pair_frame): the next
  // frame's pairing looks for it where this change would take it (interp_distance). vn = 0: not known.
  static constexpr uint32_t kMatchFloats = 36;
  float v[kMatchFloats];
  uint32_t vn = 0;
};
struct Interp {
  bool on = false;                     // this frame is being recorded for it (ge_frame_rate above 60)
  bool ready = false, failed = false;  // its lists, buffers and extra shared frames made (on first use)
  std::vector<InterpDraw> cur, prev;   // this frame's draws, the last frame's
  bool prev_ok = false;
  InterpDraw next;                     // filled by native_draw for the draw being set up
  bool next_pending = false;
  static constexpr uint32_t kSubMax = 8;  // in-between pictures per game frame (gpu_native_interp_max_pictures)
  uint32_t subs = 1;                      // in-between pictures a frame at most (interp_mode)
  // How a frame's pictures are timed (interp_mode, from Frame Rate; HIGHFPS-NOTES.md):
  // - kEven: n pictures a game frame, evenly spaced, the real one last (120 = 2, 180 = 3, 240 = 4 with
  //   V-Sync off or a faster screen; Unlimited with V-Sync off: n as many as fit). The real frame is
  //   shown (n - 1) / n of a frame plus the lead after its moment.
  // - kSnapped: the same on the screen's refreshes (V-Sync on, a 120/180/240 Hz screen at its rate):
  //   each frame's last picture lands mid-way between two refreshes.
  // - kMapped: pictures on a fixed grid of times (1 / rate, or the screen's refreshes with V-Sync on),
  //   each showing the game as it was a fixed time earlier (one frame plus the lead): 90, 144, 165, a
  //   100 Hz screen. Even motion at any rate, a frame's time more latency than kEven.
  enum Mode : uint8_t { kEven, kSnapped, kMapped };
  Mode mode = kEven;
  uint32_t frame_n = 2;        // kEven / kSnapped: pictures a frame
  double step_ms = 0;          // kSnapped / kMapped: the grid's spacing
  double grid_anchor = 0;      // ... and a time on it
  bool vblank_grid = false;    // the grid is the screen's refreshes (VblankClock)
  double window_end = 0;       // the last frame's window end (its last picture's time)
  double last_moment = 0;      // the last frame's paced moment
  double last_scheduled = 0;   // the latest picture time queued
  double lead_ms = 3.0;        // from a frame's moment to its first picture (learned: CPU + GPU work)
  uint64_t late_seen = 0;      // the present thread's GPU-late count at the window's start
  uint64_t lead_shown0 = 0;    // pictures shown at the window's start
  uint32_t lead_ok = 0;        // windows in a row without a late picture (the lead shrinks after 2)
  double target_hz = 60;       // what Frame Rate asks for now (logged)
  uint32_t unlimited_n = 2;    // Unlimited (V-Sync off): pictures a frame now, adapted to the PC
  uint32_t adapt_frames = 0, adapt_bad = 0, adapt_good = 0;
  // GPU time of the real frame and of each in-between picture (D3D12 timestamps), smoothed.
  std::unique_ptr<RenderQueryPool> gpu_times;  // per slot and picture: start, end
  double replay_gpu_ms = 1.0, real_gpu_ms = 1.0;
  uint32_t timed[kFrames] = {};  // pictures timed in that slot's last use
  // This frame's pictures (present_frame): time, blend amount (1 = the real frame), shared frame.
  // (repeat: the frame's real picture again, after its first showing; not counted by Show FPS)
  struct Picture { double at; float alpha; uint32_t k; bool real; uint32_t sub = 0; bool repeat = false; };
  // Statistics for the Frame Rate line (every 600 frames).
  uint64_t pics_made = 0, pics_skipped_late = 0, pics_trimmed = 0;
  double latency_sum = 0;
  std::unique_ptr<RenderCommandList> lists[kFrames][kSubMax];
  std::unique_ptr<RenderCommandFence> fences[kFrames][kSubMax];
  bool pending[kFrames][kSubMax] = {};
  std::vector<std::pair<uint32_t, uint32_t>> pairs;  // this frame's draw -> the last frame's, to blend
  std::unique_ptr<RenderBuffer> consts;  // blended constant blocks, kFrames x kSubMax parts (upload heap)
  uint8_t* consts_ptr = nullptr;
  uint64_t last_cut = UINT64_MAX - 1;  // g.frames at the last cut
  double last_frame_ms = 0, frame_interval_ms = 0;  // when the last frame was presented, and the interval
  uint64_t held = 0;                   // frames without blended pictures because the game was loading or late
  uint64_t busy = 0;                   // ... because the GPU hadn't finished the last frame's pictures yet
  uint64_t split = 0;                  // ... because of split-screen (two or more local players)
  uint64_t paused = 0;                 // ... because the game was paused (nothing moves)
  uint64_t overflow = 0;               // pictures whose blended constants didn't all fit kInterpConsts
  uint64_t feedback_frame = 0;         // the last frame whose draws sampled an earlier frame's resolve
  uint64_t feedback = 0;               // frames that did (statistics)
  // Colour resolves the real frame wrote: kept in a copy before the in-between pictures' replays and
  // put back after each, so the real picture is the last write (the next frame may read it).
  struct Written { RenderTexture* tex; uint32_t w, h; };
  struct Saved { RenderTexture* tex; std::unique_ptr<RenderTexture> copy; uint32_t w, h; };
  std::vector<Written> written;  // this frame's
  std::vector<Saved> saved;      // their copies (kept, by texture and size)
  double pair_ms = 0;                  // the last frame's pairing (CPU, game thread): counted in the budget
  double pair_sum = 0;                 // (and its total, for the 600-frame line)
  RenderCommandFence* last_fence = nullptr;  // the last frame's last submission (real or blended)
  // The game thread's own budget: its work for a frame (from the last present's end to Swap, less the
  // game's frame limiter wait) plus the in-between pictures' replays (CPU, measured per picture) must
  // leave room in the 16.7 ms.
  double swap_arrive_ms = 0, present_end_ms = 0, work_ms = 0, per_sub_ms = 1.0;
  // ... and its running average (the game thread's usual work), and whether this frame came a little
  // late (20 ms to 2.5 frames after the last: interp_hold).
  double work_avg_ms = 0;
  bool late = false;
  std::atomic<double> limiter_wait_ms{0};  // the frame limiter's wait this frame (ge_native_frame_wait)
  uint64_t trimmed = 0;                // pictures left out to stay within it
  // Statistics (every 600 frames).
  uint64_t frames = 0, shown = 0, cuts = 0, bad = 0, draws = 0, paired = 0, blended = 0, jumped = 0;
  uint64_t effects = 0;      // UP draws paired by their place (interp_match)
  uint64_t newer_draws = 0;  // blended draws with matrices that jumped (interp_leaps)
  uint64_t match_order = 0, match_nearest = 0;  // same-count key groups paired in draw order / by nearest
  double replay_ms = 0;
} g_interp;
// Per frame slot and in-between picture (Dam: ~550 draws, well under 1 MB; the most used is logged).
constexpr uint64_t kInterpConsts = 2ull << 20;
uint64_t g_interp_consts_most = 0;

double now_ms();
void precise_wait_until(double target_ms);
// Pictures that went to the screen (with Frame Rate above 60, more than the game's frames), and of
// those the different ones (Show FPS): a frame without in-between pictures is presented again on its
// window's other times (gpu_native_interp_keep_cadence), and those repeats show nothing new.
std::atomic<uint64_t> g_pictures{0};
std::atomic<uint64_t> g_pictures_new{0};
void note_picture(bool repeat = false) {
  g_pictures.fetch_add(1, std::memory_order_relaxed);
  if (!repeat) g_pictures_new.fetch_add(1, std::memory_order_relaxed);
}

#if GE_NATIVE_D3D12
// Presents at set moments on a thread of its own while Frame Rate is above 60 (all of them:
// present_to_presenter is not called from two threads): the game thread queues a frame's
// pictures with their times and goes on. The presenter shows each at once (SetGuestOutputUnpaced):
// its own pacing thread shows at most one a guest vblank.
void present_to_presenter(uint32_t k);
struct PresentQueue {
  struct Item { double at; uint32_t k; bool repeat = false; };
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<Item> items;
  bool started = false;  // (from then on every present goes through the thread)
  // Present spacing, logged every 1200 presents.
  double last = 0, sum = 0, sum2 = 0, lo = 1e9, hi = 0, late_sum = 0, late_hi = 0;
  uint32_t n = 0;
  // Shared frames queued or being presented (never written while so), whether the front item is
  // being presented, and pictures dropped (the thread fell behind: a later one was due already,
  // or the game thread needed its shared frame).
  int in_use[Native::Out::kOutMax] = {};
  bool busy = false;
  uint64_t dropped = 0;
  bool active = false;  // pictures go through it now (game thread only; Frame Rate on, or its last ones queued)
  // Pictures whose GPU work wasn't finished when their time came (Frame Rate's lead learns from it).
  std::atomic<uint64_t> gpu_late{0};
  uint64_t gpu_late_logged = 0;
} g_pq;
void present_thread_main() {
  SetThreadDescription(GetCurrentThread(), L"GE Plume presents");
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  for (;;) {
    PresentQueue::Item it;
    {
      std::unique_lock<std::mutex> lock(g_pq.mutex);
      g_pq.cv.wait(lock, [] { return !g_pq.items.empty(); });
      it = g_pq.items.front();
      g_pq.busy = true;
    }
    precise_wait_until(it.at);
    const double t = now_ms();
    bool skip = false;
    {
      std::lock_guard<std::mutex> lock(g_pq.mutex);
      // Behind (the presenter or the system held this thread up): the next picture is due already,
      // so this one would only be on screen for a moment - shown is the newer one.
      if (g_pq.items.size() > 1 && g_pq.items[1].at <= t) skip = true;
      if (const double gap = REXCVAR_GET(gpu_native_interp_show_gap); gap > 0 && g_pq.last > 0 && t - g_pq.last < gap)
        skip = skip || g_pq.items.size() > 1;
    }
    if (!skip) {
      if (g.out.ready && g.out.ready->GetCompletedValue() < g.out.tex_ready[it.k])
        g_pq.gpu_late.fetch_add(1, std::memory_order_relaxed);
      present_to_presenter(it.k);
      note_picture(it.repeat);
    }
    {
      std::lock_guard<std::mutex> lock(g_pq.mutex);
      g_pq.items.pop_front();
      --g_pq.in_use[it.k];
      g_pq.busy = false;
      if (skip) {
        ++g_pq.dropped;
      } else if (g_pq.last > 0 && t - g_pq.last < 100.0) {
        const double iv = t - g_pq.last, late = it.at > 0 ? std::max(0.0, t - it.at) : 0.0;
        g_pq.sum += iv;
        g_pq.sum2 += iv * iv;
        g_pq.lo = std::min(g_pq.lo, iv);
        g_pq.hi = std::max(g_pq.hi, iv);
        g_pq.late_sum += late;
        g_pq.late_hi = std::max(g_pq.late_hi, late);
        if (++g_pq.n == 1200) {
          const double mean = g_pq.sum / g_pq.n;
          const uint64_t gl = g_pq.gpu_late.load(std::memory_order_relaxed);
          REXKRNL_INFO("GENATIVE presents: {} spaced {:.2f} ms on average (sd {:.2f}, {:.2f}-{:.2f}) = {:.1f} a second; "
                       "{:.2f} ms after their moment on average, {:.2f} at most; {} dropped (behind), {} GPU work not "
                       "done at their moment",
                       g_pq.n, mean, std::sqrt(std::max(0.0, g_pq.sum2 / g_pq.n - mean * mean)), g_pq.lo, g_pq.hi,
                       mean > 0 ? 1000.0 / mean : 0.0, g_pq.late_sum / g_pq.n, g_pq.late_hi, g_pq.dropped,
                       gl - g_pq.gpu_late_logged);
          g_pq.gpu_late_logged = gl;
          g_pq.sum = g_pq.sum2 = g_pq.late_sum = g_pq.late_hi = g_pq.hi = 0;
          g_pq.lo = 1e9;
          g_pq.n = 0;
          g_pq.dropped = 0;
        }
      }
      if (!skip) g_pq.last = t;
    }
    g_pq.cv.notify_all();
  }
}
void present_at(double at, uint32_t k, bool repeat = false) {
  {
    std::lock_guard<std::mutex> lock(g_pq.mutex);
    if (!g_pq.started) {
      g_pq.started = true;
      std::thread(present_thread_main).detach();
    }
    g_pq.items.push_back({at, k, repeat});
    ++g_pq.in_use[k];
  }
  g_pq.cv.notify_all();
}
// A shared frame no queued or showing picture uses, from start on and not in `taken`. If every one
// is in use, the oldest picture still waiting gives up its frame (it is dropped): the game thread
// never waits for the presenter. Only if that finds none either (all taken this frame) it waits.
uint32_t free_frame(uint32_t start, uint32_t taken) {
  std::unique_lock<std::mutex> lock(g_pq.mutex);
  const uint32_t count = g.out.count;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t k = (start + i) % count;
    if (g_pq.in_use[k] == 0 && !(taken & (1u << k))) return k;
  }
  for (size_t j = g_pq.busy ? 1 : 0; j < g_pq.items.size(); ++j) {
    const uint32_t k = g_pq.items[j].k;
    if (taken & (1u << k)) continue;
    g_pq.items.erase(g_pq.items.begin() + ptrdiff_t(j));
    ++g_pq.dropped;
    if (--g_pq.in_use[k] == 0) return k;
    --j;
  }
  for (int round = 0; round < 2; ++round) {
    g_pq.cv.wait_for(lock, std::chrono::milliseconds(50));
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t k = (start + i) % count;
      if (g_pq.in_use[k] == 0 && !(taken & (1u << k))) return k;
    }
  }
  return start % count;
}
// Whether this frame's pictures go through the present thread: while Frame Rate is above 60; once
// it's back at 60 and the thread has shown what it had, back to the path from before it (presented
// from the game thread, paced by the presenter, 3 shared frames and presenter lists in turn).
bool present_via_thread() {
  Native::Out& o = g.out;
  if (g_interp.on) {
    if (!g_pq.active) {
      g_pq.active = true;
      o.ring = Native::Out::kOutMax;
      if (o.presenter) o.presenter->SetGuestOutputUnpaced(true);
    }
    return true;
  }
  if (!g_pq.active) return false;
  std::lock_guard<std::mutex> lock(g_pq.mutex);
  if (!g_pq.items.empty() || g_pq.busy) return true;
  g_pq.active = false;
  o.ring = 3;
  o.next %= 3;
  o.next_list %= 3;
  if (o.presenter) o.presenter->SetGuestOutputUnpaced(REXCVAR_GET(gpu_native_present_direct));
  REXKRNL_INFO("GENATIVE frame rate back to the game's own: pictures presented as before");
  return false;
}
#endif  // GE_NATIVE_D3D12

// Vulkan passes a draw's three constant buffers as device addresses in push constants.
void RecList::setGraphicsPushConstants(uint32_t r, const void* data, uint32_t off, uint32_t size) {
  real->setGraphicsPushConstants(r, data, off, size);
  if (!rec) return;
  if (g_interp.next_pending && size >= 24) {
    std::memcpy(g_interp.next.push, data, 24);
    g_interp.next.op = uint32_t(ops.size());
    g_interp.cur.push_back(std::move(g_interp.next));
    g_interp.next = {};
    g_interp.next_pending = false;
  }
  setGraphicsPushConstantsKept(r, data, off, size);
}

void RecList::setGraphicsRootDescriptor(RenderBufferReference ref, uint32_t i) {
  real->setGraphicsRootDescriptor(ref, i);
  if (!rec) return;
  if (i == 0 && g_interp.next_pending) {  // a draw's vertex constants: remember where
    g_interp.next.op = uint32_t(ops.size());
    g_interp.cur.push_back(std::move(g_interp.next));
    g_interp.next = {};
    g_interp.next_pending = false;
  }
  ops.emplace_back([=](RenderCommandList* l) { l->setGraphicsRootDescriptor(ref, i); });
}

inline bool tracing() {
  const int32_t f = REXCVAR_GET(gpu_native_trace_frame);
  return f > 0 && g.frames + 1 == uint64_t(f);
}
#define NTRACE(...) do { if (tracing()) REXKRNL_INFO("GENATIVE trace " __VA_ARGS__); } while (0)

struct Stream {
  uint32_t vb = 0, offset = 0, stride = 0;
};
Stream g_streams[16];
uint32_t g_textures[32];                                   // guest texture per sampler
std::atomic<uint32_t> g_clear_color{0xFF000000u};
uint32_t g_spec_bits = 2;
uint32_t g_vs_cb_bytes = 4096, g_ps_cb_bytes = 3584;  // what the current draw's shaders read  // shared c17.y: bit 0 R11G11B10 normals, bit 1 alpha test
uint32_t g_up_prim = 0, g_up_count = 0, g_up_stride = 0, g_up_data = 0;  // Begin/EndVertices

std::wstring exe_dir() {
  wchar_t path[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring s(path, path + n);
  const size_t slash = s.find_last_of(L"\\/");
  return slash == std::wstring::npos ? L"." : s.substr(0, slash);
}

void flush_mid_frame();

// Makes room for `size` more bytes of upload data, submitting the frame so far
// and waiting for it if the ring is too full. Only call it where no command
// state for the current draw has been recorded yet (the start of a draw, or a
// texture upload done before the draw's own allocations).
void ensure_room(uint64_t size) {
  if (g.upload_used + size + 4096 > kSlotUpload || g.const_used + 16384 > kSlotConsts) flush_mid_frame();
}

uint64_t const_alloc(uint64_t size) {
  const uint64_t off = (g.const_used + 255) & ~255ull;
  if (off + size > kSlotConsts) return UINT64_MAX;
  g.const_used = off + size;
  return off;
}

// Submits the current slot's list, preceded by the copy of this submission's
// constants into the GPU-local constant buffer.
void submit_frame_lists(RenderCommandSemaphore** waits, uint32_t wait_count, RenderCommandSemaphore** signals,
                        uint32_t signal_count) {
  const RenderCommandList* lists[2];
  uint32_t n = 0;
  if (g.const_used) {
    RenderCommandList* c = g.const_lists[g.slot].get();
    RenderBuffer* dst = g.const_gpu[g.slot].get();
    c->begin();
    if (g.timestamps) c->writeTimestamp(g.timestamps.get(), 2 * kFrames + g.slot);
    c->barriers(RenderBarrierStage::COPY, RenderBufferBarrier(dst, RenderBufferAccess::WRITE));
    c->copyBufferRegion(RenderBufferReference(dst, 0), RenderBufferReference(g.const_upload.get(), g.slot * kSlotConsts),
                        g.const_used);
    c->barriers(RenderBarrierStage::GRAPHICS, RenderBufferBarrier(dst, RenderBufferAccess::READ));
    c->end();
    lists[n++] = c;
  }
  lists[n++] = real_cmd();
  g.queue->executeCommandLists(lists, n, waits, wait_count, signals, signal_count, g.fence);
}

double now_ms() {
  static LARGE_INTEGER freq{};
  if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return double(t.QuadPart) * 1000.0 / double(freq.QuadPart);
}

GpuAlloc pool_alloc_impl(BufferPool& pool, uint64_t size);
GpuAlloc pool_alloc(BufferPool& pool, uint64_t size) {
  const double t0 = now_ms();
  const GpuAlloc a = pool_alloc_impl(pool, size);
  g.alloc_ms += now_ms() - t0;
  return a;
}

GpuAlloc pool_alloc_impl(BufferPool& pool, uint64_t size) {
  uint32_t cls = 0;
  while (cls + 1 < kSizeClasses && class_bytes(cls) < size) ++cls;
  if (!pool.free_lists[cls].empty()) {
    const GpuAlloc a = pool.free_lists[cls].back();
    pool.free_lists[cls].pop_back();
    return a;
  }
  const uint64_t bytes = class_bytes(cls);
  if (bytes > pool.chunk) {  // larger than a chunk: a buffer of its own
    pool.chunks.insert(pool.chunks.begin(), g.device->createBuffer(RenderBufferDesc::DefaultBuffer(bytes, pool.flags)));
    return GpuAlloc{pool.chunks.front().get(), 0, cls};
  }
  if (pool.bump == UINT64_MAX || pool.bump + bytes > pool.chunk) {
    pool.chunks.push_back(g.device->createBuffer(RenderBufferDesc::DefaultBuffer(pool.chunk, pool.flags)));
    pool.bump = 0;
  }
  const GpuAlloc a{pool.chunks.back().get(), pool.bump, cls};
  pool.bump += bytes;
  return a;
}

// Back to its pool's free list once no frame in flight can use it.
// Converted vertex and index data kept on the GPU (see end_frame) up to this.
constexpr uint64_t kGeometryBudget = 256ull << 20;

void retire(BufferPool& pool, GpuAlloc& a) {
  if (!a) return;
  g.retired.push_back({g.frames, &pool, a});
  a = GpuAlloc{};
}

uint64_t upload_alloc(uint64_t size, uint64_t align = 256) {
  uint64_t off = (g.upload_used + align - 1) & ~(align - 1);
  if (off + size > kSlotUpload) return UINT64_MAX;
  g.upload_used = off + size;
  return g.slot * kSlotUpload + off;
}


// D3D12 debug layer (gpu_native_debug_layer): messages are copied to the game log.
void drain_debug_messages(const char* where) {
#if !GE_NATIVE_D3D12
  (void)where;
#else
  if (!REXCVAR_GET(gpu_native_debug_layer) || !g.device || g_vulkan) return;
  auto* dev = static_cast<D3D12Device*>(g.device.get())->d3d;
  ID3D12InfoQueue* q = nullptr;
  if (FAILED(dev->QueryInterface(IID_PPV_ARGS(&q)))) return;
  const UINT64 n = q->GetNumStoredMessages();
  for (UINT64 i = 0; i < n && i < 20; ++i) {
    SIZE_T len = 0;
    q->GetMessage(i, nullptr, &len);
    std::vector<uint8_t> buf(len);
    auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
    if (SUCCEEDED(q->GetMessage(i, m, &len)) && m->Severity <= D3D12_MESSAGE_SEVERITY_WARNING)
      REXKRNL_WARN("GENATIVE d3d12 ({}): {}", where, std::string(m->pDescription, m->DescriptionByteLength));
  }
  q->ClearStoredMessages();
  q->Release();
  rex::FlushLogging();
#endif
}

void create_swap_framebuffers() {
  g.swap_framebuffers.clear();
  for (uint32_t i = 0; i < g.swapchain->getTextureCount(); i++) {
    const RenderTexture* color = g.swapchain->getTexture(i);
    g.swap_framebuffers.push_back(g.device->createFramebuffer(RenderFramebufferDesc(&color, 1)));
  }
}

#if GE_NATIVE_D3D12
rex::ui::d3d12::D3D12Provider* sdk_provider() {
  auto* ks = rex::system::kernel_state();
  auto* rt = ks ? ks->emulator() : nullptr;
  auto* gs = rt ? rt->graphics_system() : nullptr;
  if (!gs || !gs->presenter() || !gs->provider()) return nullptr;
  // ge_app.h installs the SDK's PresenterGraphicsSystem in native mode: D3D12.
  return static_cast<rex::ui::d3d12::D3D12Provider*>(gs->provider());
}

// The presenter's adapter by name, so Plume opens its device on the same GPU
// (shared textures only work within one adapter).
std::string sdk_adapter_name() {
  auto* provider = REXCVAR_GET(gpu_native_presenter) ? sdk_provider() : nullptr;
  if (!provider) return {};
  IDXGIFactory4* factory = nullptr;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return {};
  std::string name;
  IDXGIAdapter1* adapter = nullptr;
  if (SUCCEEDED(factory->EnumAdapterByLuid(provider->GetDevice()->GetAdapterLuid(), IID_PPV_ARGS(&adapter)))) {
    DXGI_ADAPTER_DESC1 desc{};
    if (SUCCEEDED(adapter->GetDesc1(&desc))) {
      char utf8[256] = {};
      WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
      name = utf8;
    }
    adapter->Release();
  }
  factory->Release();
  return name;
}
#endif  // GE_NATIVE_D3D12

// The output pass on the presenter's device: converts a shared B8G8R8A8 frame
// into its R10G10B10A2 guest output, with the port's own touches that the
// Xenos path applies after its swap: the menu backdrop (the desk behind the
// front-end folder, the boot cover) and the colour grade (postfx_*). Per pixel
// the same as the SDK's ge_backdrop.cs.hlsl and ge_grade.cs.hlsl, in one pass.
constexpr char kOutputShader[] = R"(
#ifdef __spirv__
// Vulkan (ge_native_vk_out.cpp): push constants and bindings 0-4.
struct PushConsts {
  uint2 size;
  float uv_scale_x, uv_scale_y, uv_offset_x, uv_offset_y;
  float key_r, key_g, key_b, key_tolerance;
  uint layout_4x3;
  uint mode;
  float brightness, contrast, saturation, vibrance, temperature, gamma_;
  float tint_r, tint_g, tint_b, tint_strength;
};
[[vk::push_constant]] ConstantBuffer<PushConsts> pc;
#define size pc.size
#define uv_scale_x pc.uv_scale_x
#define uv_scale_y pc.uv_scale_y
#define uv_offset_x pc.uv_offset_x
#define uv_offset_y pc.uv_offset_y
#define key_r pc.key_r
#define key_g pc.key_g
#define key_b pc.key_b
#define key_tolerance pc.key_tolerance
#define layout_4x3 pc.layout_4x3
#define mode pc.mode
#define brightness pc.brightness
#define contrast pc.contrast
#define saturation pc.saturation
#define vibrance pc.vibrance
#define temperature pc.temperature
#define gamma_ pc.gamma_
#define tint_r pc.tint_r
#define tint_g pc.tint_g
#define tint_b pc.tint_b
#define tint_strength pc.tint_strength
[[vk::binding(0)]] Texture2D<float4> src;
[[vk::binding(1)]] Texture2D<float4> image;
[[vk::binding(2)]] Texture2D<float4> ramp;
[[vk::binding(3)]] SamplerState image_sampler;
[[vk::binding(4)]] [[vk::image_format("rgb10a2")]] RWTexture2D<float4> dst;
#else
cbuffer push_consts : register(b0) {
  uint2 size;
  float uv_scale_x, uv_scale_y, uv_offset_x, uv_offset_y;
  float key_r, key_g, key_b, key_tolerance;
  uint layout_4x3;
  uint mode;  // 1 backdrop, 2 boot cover (all black), 4 colour grade, 8 gamma ramp, 16 FXAA, 32 FXAA extreme
  float brightness, contrast, saturation, vibrance, temperature, gamma_;
  float tint_r, tint_g, tint_b, tint_strength;
};
Texture2D<float4> src : register(t0);
Texture2D<float4> image : register(t1);
Texture2D<float4> ramp : register(t2);  // the game's gamma ramp: 256 x 1, R/G/B tables
SamplerState image_sampler : register(s0);
RWTexture2D<float4> dst : register(u0);
#endif

static const float kCoverLeft = 28.0;
static const float kCoverTop = 22.0;
static const float kSpineEnd = 148.0;
static const float kBoardTop = 28.0;
static const float kBoardRight = 1065.0;
static const float kChamferX = 1016.0;
static const float kFolderBottom = 100000.0;
static const float kCorner = 22.0;
static const float2 kShadowShift = float2(5.0, 7.0);
static const float kShadowReach = 22.0;
static const float kShadowStrength = 0.55;
static const float kFar = 100000.0;

float sd_round_box(float2 p, float2 lo, float2 hi, float r) {
  float2 centre = 0.5 * (lo + hi);
  float2 half_size = 0.5 * (hi - lo) - r;
  float2 q = abs(p - centre) - half_size;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float3 backdrop(float3 c, uint2 id) {
  float2 pos = (float2(id) + 0.5) / float2(size);
  bool key = c.g <= key_tolerance && abs(c.r - c.b) <= key_tolerance && c.r >= key_r && c.r <= key_b;
  float hi = max(c.r, max(c.g, c.b));
  float lo = min(c.r, min(c.g, c.b));
  bool clip = hi > 0.25 && hi - lo < 0.08;
  bool crosshair = c.r > 0.6 && c.g < c.r * 0.3 && c.b < c.r * 0.3;
  float2 p = pos * float2(1280.0, 720.0);
  // A 4:3 front end is the middle 960 units of the 16:9 one, stretched to the
  // frame: map back so the folder outline measured for 16:9 trims it the same.
  [branch] if (layout_4x3 != 0u) p.x = 160.0 + p.x * 0.75;
  float px_per_unit = float(size.y) / 720.0;
  // Only where the main menu's (left) or a briefing's (right) photo clip is.
  bool clip_area = (p.x > 320.0 && p.x < 370.0) || (p.x > 744.0 && p.x < 794.0);
  bool keep_clip = clip && clip_area && p.y < 40.0;
  bool left_zone = p.x < kSpineEnd;
  float edge_d;
  [branch] if (left_zone) {
    edge_d = sd_round_box(p, float2(kCoverLeft, kCoverTop), float2(kFar, kFolderBottom), kCorner);
  } else {
    edge_d = sd_round_box(p, float2(-kFar, -kFar), float2(kBoardRight, kFolderBottom), kCorner);
    edge_d = max(edge_d, (p.x - p.y - kChamferX) * 0.7071);
  }
  bool soft_edge = !crosshair && !keep_clip && edge_d * px_per_unit > -2.5;
  bool top_left = p.x > kSpineEnd && p.x < 232.0;
  float top_edge = top_left ? 27.5 : kBoardTop;
  bool top_cut = !left_zone && p.y < top_edge && !crosshair && !keep_clip;
  [branch] if (!key && !top_cut && !soft_edge) {
    return c;
  }
  float2 q = p - kShadowShift;
  float dist = min(sd_round_box(q, float2(kCoverLeft, kCoverTop), float2(232.0, kFolderBottom), kCorner),
                   sd_round_box(q, float2(150.0, kBoardTop), float2(kBoardRight, kFolderBottom), kCorner));
  float shadow = 1.0 - kShadowStrength * (1.0 - smoothstep(0.0, kShadowReach, dist)) *
                           (1.0 - smoothstep(704.0, 719.0, p.y));
  float alpha = 1.0;
  float3 base = c;
  [branch] if (!key) {
    [branch] if (top_cut) {
      [branch] if (top_left) {
        float n = dot(c, float3(0.3, 0.59, 0.11));
        alpha = p.y < 20.0 ? 1.0 : smoothstep(0.11, 0.16, n);
      }
    } else {
      alpha = saturate(edge_d * px_per_unit + 0.5);
      float rim = saturate(1.0 + edge_d * px_per_unit * 0.5);
      base = c * (1.0 - 0.3 * rim);
    }
  }
  float2 uv = pos * float2(uv_scale_x, uv_scale_y) + float2(uv_offset_x, uv_offset_y);
  float3 desk = image.SampleLevel(image_sampler, uv, 0.0).rgb * shadow;
  return lerp(base, desk, alpha);
}

float3 grade(float3 c) {
  c.r += temperature * 0.10;
  c.b -= temperature * 0.10;
  c += brightness;
  c = (c - 0.5) * contrast + 0.5;
  float3 tint = float3(tint_r, tint_g, tint_b);
  c = lerp(c, c * tint, tint_strength);
  float luma = dot(max(c, 0.0), float3(0.2126, 0.7152, 0.0722));
  c = lerp(float3(luma, luma, luma), c, saturation);
  float mx = max(c.r, max(c.g, c.b));
  float mn = min(c.r, min(c.g, c.b));
  c = lerp(float3(luma, luma, luma), c, 1.0 + vibrance * (1.0 - saturate(mx - mn)));
  c = pow(max(c, 0.0001), 1.0 / gamma_);
  return saturate(c);
}

// FXAA as the classic renderer's (the SDK's swap FXAA: 16 = normal, 32 =
// extreme), on the frame before the gamma ramp.
float fxaa_luma(float2 uv) { return dot(src.SampleLevel(image_sampler, uv, 0.0).rgb, float3(0.299, 0.587, 0.114)); }

float3 fxaa(uint2 id, bool extreme) {
  float edge = extreme ? 0.063 : 0.166, edge_min = extreme ? 0.0312 : 0.0833, span_max = extreme ? 12.0 : 8.0;
  float2 texel = 1.0 / float2(size);
  float2 uv = (float2(id) + 0.5) * texel;
  float3 rgbm = src.SampleLevel(image_sampler, uv, 0.0).rgb;
  float luma_m = dot(rgbm, float3(0.299, 0.587, 0.114));
  float luma_nw = fxaa_luma(uv + float2(-texel.x, -texel.y));
  float luma_ne = fxaa_luma(uv + float2(texel.x, -texel.y));
  float luma_sw = fxaa_luma(uv + float2(-texel.x, texel.y));
  float luma_se = fxaa_luma(uv + float2(texel.x, texel.y));
  float luma_min = min(luma_m, min(min(luma_nw, luma_ne), min(luma_sw, luma_se)));
  float luma_max = max(luma_m, max(max(luma_nw, luma_ne), max(luma_sw, luma_se)));
  [branch] if (luma_max - luma_min < max(edge_min, luma_max * edge)) return rgbm;
  float2 dir;
  dir.x = -((luma_nw + luma_ne) - (luma_sw + luma_se));
  dir.y = ((luma_nw + luma_sw) - (luma_ne + luma_se));
  float reduce = max((luma_nw + luma_ne + luma_sw + luma_se) * (0.25 * 0.125), 1.0 / 128.0);
  float rcp_min = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
  dir = clamp(dir * rcp_min, -span_max, span_max) * texel;
  float3 rgb_a = 0.5 * (src.SampleLevel(image_sampler, uv + dir * (1.0 / 3.0 - 0.5), 0.0).rgb +
                        src.SampleLevel(image_sampler, uv + dir * (2.0 / 3.0 - 0.5), 0.0).rgb);
  float3 rgb_b = rgb_a * 0.5 + 0.25 * (src.SampleLevel(image_sampler, uv + dir * -0.5, 0.0).rgb +
                                       src.SampleLevel(image_sampler, uv + dir * 0.5, 0.0).rgb);
  float luma_b = dot(rgb_b, float3(0.299, 0.587, 0.114));
  return (luma_b < luma_min || luma_b > luma_max) ? rgb_a : rgb_b;
}

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {
  [branch] if (id.x >= size.x || id.y >= size.y) return;
  [branch] if (mode & 2u) {
    dst[id.xy] = float4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  float3 c = (mode & 48u) ? fxaa(id.xy, (mode & 32u) != 0u) : src[id.xy].rgb;
  // The game's display gamma ramp, as the Xenos path applies its 256-entry
  // table before the port's own passes (the desk picture is not ramped).
  [branch] if (mode & 8u) {
    uint3 i = uint3(round(saturate(c) * 255.0));
    c = float3(ramp.Load(int3(i.r, 0, 0)).r, ramp.Load(int3(i.g, 0, 0)).g, ramp.Load(int3(i.b, 0, 0)).b);
  }
  // The Xenos path keys the backdrop on its 10-bit output: same precision here.
  c = round(c * 1023.0) / 1023.0;
  [branch] if (mode & 1u) c = backdrop(c, id.xy);
  [branch] if (mode & 4u) c = grade(c);
  dst[id.xy] = float4(c, 1.0);
}
)";

struct OutputConstants {  // kOutputShader's push_consts
  uint32_t size[2];
  float uv_scale[2], uv_offset[2];
  float key[3], key_tolerance;
  uint32_t layout_4x3, mode;
  float brightness, contrast, saturation, vibrance, temperature, gamma;
  float tint_r, tint_g, tint_b, tint_strength;
};

#if GE_NATIVE_D3D12
bool share_handle(ID3D12Device* from, ID3D12DeviceChild* object, ID3D12Device* to, REFIID iid, void** opened) {
  HANDLE h = nullptr;
  if (FAILED(from->CreateSharedHandle(object, nullptr, GENERIC_ALL, nullptr, &h))) return false;
  const bool ok = SUCCEEDED(to->OpenSharedHandle(h, iid, opened));
  CloseHandle(h);
  return ok;
}

// Shared frames up to `count` (3 at start; Frame Smoothing asks for Out::kOutMax once it is on).
bool make_shared_frames(uint32_t count) {
  Native::Out& o = g.out;
  ID3D12Device* dev = static_cast<D3D12Device*>(g.device.get())->d3d;
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC rd{};
  rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  rd.Width = g_scene_w;
  rd.Height = g_scene_h;
  rd.DepthOrArraySize = 1;
  rd.MipLevels = 1;
  rd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  rd.SampleDesc.Count = 1;
  for (uint32_t i = o.count; i < std::min(count, Native::Out::kOutMax); ++i) {
    if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                            IID_PPV_ARGS(&o.tex[i]))))
      return false;
    if (!share_handle(dev, o.tex[i], o.pdev, IID_PPV_ARGS(&o.ptex[i]))) {
      o.tex[i]->Release();
      o.tex[i] = nullptr;
      return false;
    }
    o.count = i + 1;
  }
  return true;
}

bool setup_presenter_output() {
  rex::ui::d3d12::D3D12Provider* provider = REXCVAR_GET(gpu_native_presenter) ? sdk_provider() : nullptr;
  if (!provider) return false;
  Native::Out& o = g.out;
  ID3D12Device* dev = static_cast<D3D12Device*>(g.device.get())->d3d;
  o.pdev = provider->GetDevice();
  o.pqueue = provider->GetDirectQueue();
  const LUID a = dev->GetAdapterLuid(), b = o.pdev->GetAdapterLuid();
  if (a.LowPart != b.LowPart || a.HighPart != b.HighPart) {
    REXKRNL_WARN("GENATIVE the presenter is on another GPU: using a swap chain of our own");
    return false;
  }
  o.count = 0;
  if (!make_shared_frames(3)) return false;
  if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&o.ready))) ||
      !share_handle(dev, o.ready, o.pdev, IID_PPV_ARGS(&o.ready_p)) ||
      FAILED(o.pdev->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&o.done_p))) ||
      !share_handle(o.pdev, o.done_p, dev, IID_PPV_ARGS(&o.done)))
    return false;

  ID3DBlob* code = nullptr;
  ID3DBlob* errors = nullptr;
  if (FAILED(D3DCompile(kOutputShader, sizeof(kOutputShader) - 1, "ge_native_output", nullptr, nullptr, "main",
                        "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors))) {
    REXKRNL_ERROR("GENATIVE output shader: {}",
                  errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : "");
    if (errors) errors->Release();
    return false;
  }
  D3D12_DESCRIPTOR_RANGE ranges[2] = {};
  ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
  ranges[0].NumDescriptors = 3;
  ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
  ranges[1].NumDescriptors = 1;
  ranges[1].OffsetInDescriptorsFromTableStart = 3;
  D3D12_ROOT_PARAMETER params[2] = {};
  params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
  params[0].Constants.Num32BitValues = sizeof(OutputConstants) / 4;
  params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
  params[1].DescriptorTable.NumDescriptorRanges = 2;
  params[1].DescriptorTable.pDescriptorRanges = ranges;
  D3D12_STATIC_SAMPLER_DESC sampler{};
  sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
  sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
  sampler.MaxLOD = D3D12_FLOAT32_MAX;
  D3D12_ROOT_SIGNATURE_DESC rs{};
  rs.NumParameters = 2;
  rs.pParameters = params;
  rs.NumStaticSamplers = 1;
  rs.pStaticSamplers = &sampler;
  ID3DBlob* rs_blob = nullptr;
  bool ok = SUCCEEDED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &rs_blob, nullptr)) &&
            SUCCEEDED(o.pdev->CreateRootSignature(0, rs_blob->GetBufferPointer(), rs_blob->GetBufferSize(),
                                                  IID_PPV_ARGS(&o.root)));
  if (rs_blob) rs_blob->Release();
  if (ok) {
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = o.root;
    pd.CS = {code->GetBufferPointer(), code->GetBufferSize()};
    ok = SUCCEEDED(o.pdev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&o.pso)));
  }
  code->Release();
  D3D12_DESCRIPTOR_HEAP_DESC hd{};
  hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  hd.NumDescriptors = 4 * Native::Out::kOutMax;  // frame, backdrop, gamma ramp and output per command list
  hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  ok = ok && SUCCEEDED(o.pdev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&o.heap)));
  o.heap_step = o.pdev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  for (uint32_t i = 0; ok && i < Native::Out::kOutMax; ++i)
    ok = SUCCEEDED(o.pdev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&o.alloc[i])));
  ok = ok && SUCCEEDED(o.pdev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, o.alloc[0], nullptr,
                                                 IID_PPV_ARGS(&o.list))) &&
       SUCCEEDED(o.list->Close());
  o.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (!ok || !o.event) return false;
  o.presenter = static_cast<rex::system::IGraphicsSystem*>(rex::system::kernel_state()->emulator()->graphics_system())
                    ->presenter();
  return true;
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition.pResource = r;
  b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore = from;
  b.Transition.StateAfter = to;
  return b;
}

// The menu backdrop picture of one shape (0 = 16:9, 1 = 21:9), as the Xenos
// path loads it: from <exe>\resources, else beside the exe. The upload is
// recorded into `list`; the upload buffer is kept for the rest of the run.
bool ensure_backdrop(int kind, ID3D12GraphicsCommandList* list) {
  Native::Out& o = g.out;
  if (o.backdrop[kind]) return true;
  if (o.backdrop_tried[kind]) return false;
  o.backdrop_tried[kind] = true;
  const std::filesystem::path exe = rex::filesystem::GetExecutableFolder();
  std::vector<uint8_t> bytes;
  for (const std::filesystem::path& dir : {exe / "resources", exe}) {
    for (const char* name : {kind ? "menu-backdrop-219.png" : "menu-backdrop-169.png", "menu-backdrop.png"}) {
      std::ifstream file(dir / name, std::ios::binary);
      if (file) {
        bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        break;
      }
    }
    if (!bytes.empty()) break;
  }
  int w = 0, h = 0;
  std::vector<uint8_t> pixels = bytes.empty() ? std::vector<uint8_t>() : rex::ui::DecodeImageRGBA(bytes.data(), bytes.size(), w, h);
  if (pixels.empty() || w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC td{};
  td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  td.Width = UINT64(w);
  td.Height = UINT(h);
  td.DepthOrArraySize = 1;
  td.MipLevels = 1;
  td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1;
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
  UINT64 upload_size = 0;
  o.pdev->GetCopyableFootprints(&td, 0, 1, 0, &fp, nullptr, nullptr, &upload_size);
  D3D12_HEAP_PROPERTIES upload_heap{};
  upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
  D3D12_RESOURCE_DESC bd{};
  bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  bd.Width = upload_size;
  bd.Height = 1;
  bd.DepthOrArraySize = 1;
  bd.MipLevels = 1;
  bd.SampleDesc.Count = 1;
  bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  uint8_t* mapped = nullptr;
  if (FAILED(o.pdev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                             IID_PPV_ARGS(&o.backdrop[kind]))) ||
      FAILED(o.pdev->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                             nullptr, IID_PPV_ARGS(&o.backdrop_upload[kind]))) ||
      FAILED(o.backdrop_upload[kind]->Map(0, nullptr, reinterpret_cast<void**>(&mapped)))) {
    if (o.backdrop[kind]) o.backdrop[kind]->Release();
    if (o.backdrop_upload[kind]) o.backdrop_upload[kind]->Release();
    o.backdrop[kind] = o.backdrop_upload[kind] = nullptr;
    return false;
  }
  for (int y = 0; y < h; ++y)
    std::memcpy(mapped + fp.Offset + size_t(y) * fp.Footprint.RowPitch, pixels.data() + size_t(y) * w * 4, size_t(w) * 4);
  o.backdrop_upload[kind]->Unmap(0, nullptr);
  D3D12_TEXTURE_COPY_LOCATION to{}, from{};
  to.pResource = o.backdrop[kind];
  to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  from.pResource = o.backdrop_upload[kind];
  from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
  from.PlacedFootprint = fp;
  list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
  D3D12_RESOURCE_BARRIER b = transition(o.backdrop[kind], D3D12_RESOURCE_STATE_COPY_DEST,
                                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
  list->ResourceBarrier(1, &b);
  o.backdrop_w[kind] = uint32_t(w);
  o.backdrop_h[kind] = uint32_t(h);
  rex::cvar::SetFlagByName("ge_backdrop_ready", "true");
  REXKRNL_INFO("GENATIVE menu backdrop picture {}x{} loaded", w, h);
  return true;
}
#endif  // GE_NATIVE_D3D12

float cvar_float(const char* name, float def) {
  const std::string v = rex::cvar::GetFlagByName(name);
  return v.empty() ? def : float(std::atof(v.c_str()));
}

// The output pass's settings for this frame, as the Xenos swap sets up its
// backdrop and grade passes. Returns the backdrop picture to bind (or none).
// The backdrop picture of a shape (0 = 16:9, 1 = 21:9) for the API in use:
// made ready and its size given, or false.
using BackdropFn = std::function<bool(int kind, uint32_t& width, uint32_t& height)>;
int fill_output_constants(OutputConstants& c, const BackdropFn& backdrop);

#if GE_NATIVE_D3D12
ID3D12Resource* output_constants(OutputConstants& c, ID3D12GraphicsCommandList* list) {
  Native::Out& o = g.out;
  const int kind = fill_output_constants(c, [&](int k, uint32_t& w, uint32_t& h) {
    if (!ensure_backdrop(k, list)) return false;
    w = o.backdrop_w[k];
    h = o.backdrop_h[k];
    return true;
  });
  return kind >= 0 ? o.backdrop[kind] : nullptr;
}
#endif

int fill_output_constants(OutputConstants& c, const BackdropFn& backdrop) {
  int used = -1;
  c = {};
  c.size[0] = g_scene_w;
  c.size[1] = g_scene_h;
  if (rex::cvar::GetFlagByName("ge_boot_cover") == "true") {
    c.mode |= 2;
  } else if (ge::BackdropActiveNow()) {
    const float window = cvar_float("ge_backdrop_window_aspect", 0.0f);
    int kind = window >= 2.05f ? 1 : 0;
    uint32_t bw = 0, bh = 0;
    if (!backdrop(kind, bw, bh)) kind = 1 - kind;
    if (backdrop(kind, bw, bh)) {
      used = kind;
      c.mode |= 1;
      float shown = float(g_scene_w) / float(g_scene_h);
      const float ax = cvar_float("present_aspect_x", 0.0f), ay = cvar_float("present_aspect_y", 0.0f);
      if (ax > 0.0f && ay > 0.0f) shown = ax / ay;
      const float win = window > 0.1f && window < 10.0f ? window : shown;
      float out_scale[2] = {1.0f, 1.0f};
      if (win > shown) out_scale[0] = shown / win; else out_scale[1] = win / shown;
      const float image = float(bw) / float(std::max(1u, bh));
      float img_scale[2] = {1.0f, 1.0f};
      if (win > image) img_scale[1] = image / win; else img_scale[0] = win / image;
      for (int i = 0; i < 2; ++i) {
        c.uv_scale[i] = out_scale[i] * img_scale[i];
        c.uv_offset[i] = (1.0f - out_scale[i]) * 0.5f * img_scale[i] + (1.0f - img_scale[i]) * 0.5f;
      }
      // The game paints RGB (16, 0, 16) behind its folder: a dark (k, 0, k).
      c.key[0] = 0.5f / 1023.0f;
      c.key[1] = 0.0f;
      c.key[2] = 96.0f / 1023.0f;
      c.key_tolerance = 0.5f / 1023.0f;
      // The game lays the front end out for the Screen Ratio it was given, which is the
      // presented shape, not the window's: 4:3 in a wider window or fullscreen kept the
      // 16:9 folder outline, and the desk covered the 4:3 folder's right side.
      c.layout_4x3 = shown < 1.55f ? 1u : 0u;
    }
  }
  // FXAA on top of the scene's MSAA, as the classic renderer's Anti-Aliasing
  // setting: not on the front end's desk (its colour key needs exact pixels).
  if (!(c.mode & 3u)) {
    const std::string fxaa = REXCVAR_GET(gpu_native_fxaa);
    if (fxaa == "fxaa") c.mode |= 16;
    else if (fxaa == "fxaa_extreme") c.mode |= 32;
  }
  if (rex::cvar::GetFlagByName("postfx_enabled") == "true") {
    c.mode |= 4;
    c.brightness = cvar_float("postfx_brightness", 0.0f);
    c.contrast = cvar_float("postfx_contrast", 1.0f);
    c.saturation = cvar_float("postfx_saturation", 1.0f);
    c.vibrance = cvar_float("postfx_vibrance", 0.0f);
    c.temperature = cvar_float("postfx_temperature", 0.0f);
    c.gamma = cvar_float("postfx_gamma", 1.0f);
    c.tint_r = cvar_float("postfx_tint_r", 1.0f);
    c.tint_g = cvar_float("postfx_tint_g", 1.0f);
    c.tint_b = cvar_float("postfx_tint_b", 1.0f);
    c.tint_strength = cvar_float("postfx_tint", 0.0f);
  }
  return used;
}

// The 360's D3D adjusts every gamma ramp for the display it is told about
// (VdGetCurrentDisplayGamma; the SDK reports a BT.709 HDTV) before writing it
// to the GPU: sRGB-encoded in, BT.709-encoded out. Under Xenos this is what
// turns GoldenEye's identity ramp into the darker table it shows with (entry
// 64 -> 194 of 1023); the native renderer applies the same.
uint16_t for_display(uint16_t value) {
  const double v = value / 65535.0;
  const double linear = v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  const double out = linear < 0.018 ? 4.5 * linear : 1.099 * std::pow(linear, 0.45) - 0.099;
  return uint16_t(std::clamp(out, 0.0, 1.0) * 65535.0 + 0.5);
}

#if GE_NATIVE_D3D12
// Uploads the game's gamma ramp when it changed (recorded into `list`; list
// slot `a` owns the upload buffer). Returns whether the ramp texture exists.
bool update_gamma_ramp(ID3D12GraphicsCommandList* list, uint32_t a) {
  Native::Out& o = g.out;
  if (!g.gamma_ramp_version) return false;  // never set: identity, nothing to do
  if (!o.ramp) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = 256;
    td.Height = 1;
    td.DepthOrArraySize = 1;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
    td.SampleDesc.Count = 1;
    if (FAILED(o.pdev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                               IID_PPV_ARGS(&o.ramp))))
      return false;
    o.ramp_version = 0;
  }
  if (o.ramp_version != g.gamma_ramp_version) {
    if (!o.ramp_upload[a]) {
      D3D12_HEAP_PROPERTIES heap{};
      heap.Type = D3D12_HEAP_TYPE_UPLOAD;
      D3D12_RESOURCE_DESC bd{};
      bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      bd.Width = 256 * 8;
      bd.Height = 1;
      bd.DepthOrArraySize = 1;
      bd.MipLevels = 1;
      bd.SampleDesc.Count = 1;
      bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      if (FAILED(o.pdev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                 nullptr, IID_PPV_ARGS(&o.ramp_upload[a]))))
        return o.ramp_ready;
    }
    uint16_t* mapped = nullptr;
    if (FAILED(o.ramp_upload[a]->Map(0, nullptr, reinterpret_cast<void**>(&mapped)))) return o.ramp_ready;
    for (int i = 0; i < 256; ++i) {
      mapped[i * 4 + 0] = for_display(g.gamma_ramp[i]);
      mapped[i * 4 + 1] = for_display(g.gamma_ramp[256 + i]);
      mapped[i * 4 + 2] = for_display(g.gamma_ramp[512 + i]);
      mapped[i * 4 + 3] = 0xFFFF;
    }
    o.ramp_upload[a]->Unmap(0, nullptr);
    if (o.ramp_ready) {
      D3D12_RESOURCE_BARRIER b = transition(o.ramp, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
      list->ResourceBarrier(1, &b);
    }
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = o.ramp;
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    from.pResource = o.ramp_upload[a];
    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint.Footprint = {DXGI_FORMAT_R16G16B16A16_UNORM, 256, 1, 1, 256 * 8};
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    D3D12_RESOURCE_BARRIER b = transition(o.ramp, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    list->ResourceBarrier(1, &b);
    o.ramp_version = g.gamma_ramp_version;
    o.ramp_ready = true;
  }
  return o.ramp_ready;
}

// Hands shared frame k to the presenter: its queue waits for our copy, then
// converts the frame into the guest output it paints (with FSR, the overlays).
void present_to_presenter(uint32_t k) {
  Native::Out& o = g.out;
  o.presenter->RefreshGuestOutput(g_scene_w, g_scene_h, g_scene_w, g_scene_h,
                                  [k, &o](rex::ui::Presenter::GuestOutputRefreshContext& context) {
    auto& c = static_cast<rex::ui::d3d12::D3D12Presenter::D3D12GuestOutputRefreshContext&>(context);
    context.SetIs8bpc(true);
    const uint32_t a = o.next_list;
    o.next_list = (a + 1) % o.ring;
    if (o.list_done[a] && o.done_p->GetCompletedValue() < o.list_done[a]) {
      o.done_p->SetEventOnCompletion(o.list_done[a], o.event);
      WaitForSingleObject(o.event, INFINITE);
    }
    o.alloc[a]->Reset();
    o.list->Reset(o.alloc[a], o.pso);
    ID3D12Resource* dst = c.resource_uav_capable();
    OutputConstants constants;
    ID3D12Resource* picture = output_constants(constants, o.list);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = o.heap->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T(a) * 4 * o.heap_step;
    D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Texture2D.MipLevels = 1;
    o.pdev->CreateShaderResourceView(o.ptex[k], &sv, cpu);
    cpu.ptr += o.heap_step;
    sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    o.pdev->CreateShaderResourceView(picture, &sv, cpu);
    cpu.ptr += o.heap_step;
    sv.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
    o.pdev->CreateShaderResourceView(update_gamma_ramp(o.list, a) ? o.ramp : nullptr, &sv, cpu);
    if (o.ramp_ready) constants.mode |= 8;
    cpu.ptr += o.heap_step;
    D3D12_UNORDERED_ACCESS_VIEW_DESC uv{};
    uv.Format = rex::ui::d3d12::D3D12Presenter::kGuestOutputFormat;
    uv.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    o.pdev->CreateUnorderedAccessView(dst, nullptr, &uv, cpu);
    constexpr auto kOutState = rex::ui::d3d12::D3D12Presenter::kGuestOutputInternalState;
    D3D12_RESOURCE_BARRIER in[2] = {
        transition(o.ptex[k], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        transition(dst, kOutState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)};
    o.list->ResourceBarrier(2, in);
    o.list->SetComputeRootSignature(o.root);
    o.list->SetDescriptorHeaps(1, &o.heap);
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = o.heap->GetGPUDescriptorHandleForHeapStart();
    gpu.ptr += UINT64(a) * 4 * o.heap_step;
    o.list->SetComputeRoot32BitConstants(0, sizeof(constants) / 4, &constants, 0);
    o.list->SetComputeRootDescriptorTable(1, gpu);
    o.list->Dispatch((g_scene_w + 7) / 8, (g_scene_h + 7) / 8, 1);
    D3D12_RESOURCE_BARRIER back[2] = {
        transition(o.ptex[k], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
        transition(dst, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kOutState)};
    o.list->ResourceBarrier(2, back);
    o.list->Close();
    o.pqueue->Wait(o.ready_p, o.tex_ready[k]);
    ID3D12CommandList* lists[] = {o.list};
    o.pqueue->ExecuteCommandLists(1, lists);
    o.pqueue->Signal(o.done_p, ++o.done_value);
    o.list_done[a] = o.tex_done[k] = o.done_value;
    ge::names::Showing(k);
    return true;
  });
}
#endif  // GE_NATIVE_D3D12

void prof_mark(std::string label);

// Vulkan: frames to the SDK's Vulkan presenter (ge_native_vk_out.cpp).
bool setup_presenter_output_vk() {
  auto* gs = static_cast<rex::system::IGraphicsSystem*>(rex::system::kernel_state()->emulator()->graphics_system());
  rex::ui::Presenter* presenter = gs ? gs->presenter() : nullptr;
  auto* pgs = dynamic_cast<rex::ui::PresenterGraphicsSystem*>(gs);
  if (!REXCVAR_GET(gpu_native_presenter) || !presenter || !pgs ||
      pgs->api() != rex::ui::PresenterGraphicsSystem::Api::kVulkan)
    return false;
  std::string source = kOutputShader;
  std::vector<uint8_t> spirv;
  std::string errors;
  if (!ge::native_shaders::CompileDxil(source, L"cs_6_0", spirv, errors)) {
    REXKRNL_WARN("GENATIVE Vulkan output pass: {}", errors.substr(0, 400));
    return false;
  }
  auto* dev = static_cast<VulkanDevice*>(g.device.get());
  ge::native_vk::Renderer r;
  r.instance = static_cast<VulkanInterface*>(g.api.get())->instance;
  r.physical_device = dev->physicalDevice;
  r.device = dev->vk;
  r.get_instance_proc_addr = reinterpret_cast<void*>(vkGetInstanceProcAddr);
  r.queue_family = static_cast<VulkanCommandQueue*>(g.queue.get())->familyIndex;
  if (!ge::native_vk::Setup(r, presenter, g_scene_w, g_scene_h, spirv, sizeof(OutputConstants))) return false;
  g.out.presenter = presenter;
  g.out.vk = true;
  return true;
}

// Vulkan: the frame's picture into the next shared frame; returns it (or
// UINT32_MAX when there is no picture).
uint32_t copy_to_presenter_vk() {
  const auto front = g.resolved.find(g.front_buffer);
  if (front == g.resolved.end() || !front->second.texture) return UINT32_MAX;
  const uint32_t k = ge::native_vk::NextFrame();
  RenderTexture* src = front->second.texture.get();
  g.cmd->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(src, RenderTextureLayout::COPY_SOURCE));
  ge::native_vk::RecordCopy(static_cast<VulkanCommandList*>(real_cmd())->vk, static_cast<VulkanTexture*>(src)->vk, k);
  g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(src, RenderTextureLayout::SHADER_READ));
  return k;
}

// Tells the presenter a frame was just handed over. Its pacing thread shows a
// frame at "vblank + present_pacing_offset_us"; reporting the vblank as now
// minus the offset put that moment exactly at the frame's arrival, so the
// thread often woke a hair before the frame, found none, and replaced it with
// the next one a tick later: only ~45 of the game's 60 frames a second reached
// the screen (the logo spin, intro and videos looked uneven). The moment is now
// `margin_us` after `paced` (the frame's paced present moment on the game
// thread): Direct3D 12 hands the frame over right then (2 ms is plenty);
// Vulkan hands it over on a worker after waiting for the GPU, up to ~5 ms
// after the paced moment: anchoring to that jittery hand-over lost ~6 frames
// a second, and the paced moment plus the 5 ms offset still lost ~2 (frames
// arriving just after it), so Vulkan anchors to the steady paced moment with
// 9 ms (the reported vblank may then lie a little in the future).
void report_frame_to_presenter(rex::ui::Presenter* presenter, std::chrono::steady_clock::time_point paced,
                               int64_t margin_us) {
  static const int64_t offset_us = [] {
    const std::string v = rex::cvar::GetFlagByName("present_pacing_offset_us");
    return v.empty() ? int64_t(5000) : std::atoll(v.c_str());
  }();
  const int64_t lead_us = margin_us < offset_us ? offset_us - margin_us : -(margin_us - offset_us);
  presenter->OnGuestVblank(paced - std::chrono::microseconds(lead_us));
}

// gpu_done / at (Frame Smoothing): the picture's own fence instead of the frame's, and the moment the
// worker shows it at (the presenter then shows it at once: SetGuestOutputUnpaced).
void present_to_presenter_vk(uint32_t k, RenderCommandFence* gpu_done = nullptr, double at = 0.0) {
  OutputConstants c;
  const int kind = fill_output_constants(c, [](int kind, uint32_t& w, uint32_t& h) {
    return ge::native_vk::Backdrop(kind, w, h);
  });
  static uint16_t ramp[768];
  static uint32_t ramp_version = 0;
  if (g.gamma_ramp_version) {
    if (ramp_version != g.gamma_ramp_version) {
      for (int i = 0; i < 768; ++i) ramp[i] = for_display(g.gamma_ramp[i]);
      ramp_version = g.gamma_ramp_version;
    }
    c.mode |= 8;
  }
  // The frame's fence, waited for on the worker without resetting it (the
  // game thread still waits for and resets it before reusing the slot, after
  // ge::native_vk::WaitPresents).
  VkDevice dev = static_cast<VulkanDevice*>(g.device.get())->vk;
  VkFence fence = static_cast<VulkanCommandFence*>(gpu_done ? gpu_done : g.fence)->vk;
  rex::ui::Presenter* presenter = g.out.presenter;
  const auto paced = std::chrono::steady_clock::now();
  g.out.vk_handoff[g.slot] = ge::native_vk::PresentAsync(
      k, &c, kind, g.gamma_ramp_version ? ramp : nullptr, ramp_version,
      [dev, fence, at] {
        vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX);
        if (at > 0) precise_wait_until(at);
      },
      [presenter, paced, at] {
        if (at <= 0) report_frame_to_presenter(presenter, paced, 9000);
      });
}

#if GE_NATIVE_D3D12
// Copies the frame Swap was given into shared frame k (recorded at the end of
// the frame's command list).
bool copy_to_presenter_texture(uint32_t k) {
  const auto front = g.resolved.find(g.front_buffer);
  if (front == g.resolved.end() || !front->second.texture) {
    static uint32_t missing = 0;
    if ((missing++ % 60) == 0)
      REXKRNL_INFO("GENATIVE no resolved image for front buffer {:08X} ({} frames so far)", g.front_buffer, missing);
    return false;
  }
  RenderTexture* src = front->second.texture.get();
  g.cmd->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(src, RenderTextureLayout::COPY_SOURCE));
  ID3D12GraphicsCommandList* l = static_cast<D3D12CommandList*>(real_cmd())->d3d;
  D3D12_RESOURCE_BARRIER b = transition(g.out.tex[k], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
  l->ResourceBarrier(1, &b);
  l->CopyResource(g.out.tex[k], static_cast<D3D12Texture*>(src)->d3d);
  b = transition(g.out.tex[k], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
  l->ResourceBarrier(1, &b);
  g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(src, RenderTextureLayout::SHADER_READ));
  prof_mark("present copy");
  return true;
}
#endif  // GE_NATIVE_D3D12

// Last-gasp diagnostics. A lost graphics device (a driver reset after a GPU
// hang, or the GPU running out of memory) can end the game without an
// exception the crash log sees: a watchdog thread logs frame stalls, video
// memory use, and the device-removed reason with D3D12's breadcrumbs (the
// command list the GPU was in) and page-fault data, flushing each line.
std::atomic<double> g_last_present_ms{0};
std::atomic<uint64_t> g_present_count{0};

#if GE_NATIVE_D3D12
const char* removed_reason_name(HRESULT hr) {
  switch (hr) {
    case DXGI_ERROR_DEVICE_HUNG: return "device hung (GPU stopped responding)";
    case DXGI_ERROR_DEVICE_REMOVED: return "device removed";
    case DXGI_ERROR_DEVICE_RESET: return "device reset (bad command)";
    case DXGI_ERROR_DRIVER_INTERNAL_ERROR: return "driver internal error";
    case DXGI_ERROR_INVALID_CALL: return "invalid call";
    case E_OUTOFMEMORY: return "out of memory";
    default: return "?";
  }
}

void log_dred(ID3D12Device* dev) {
  ID3D12DeviceRemovedExtendedData* dred = nullptr;
  if (FAILED(dev->QueryInterface(IID_PPV_ARGS(&dred)))) {
    REXKRNL_ERROR("GENATIVE lost: no breadcrumb data (gpu_native_dred off or unsupported)");
    return;
  }
  static const char* const kOps[] = {"SetMarker", "BeginEvent", "EndEvent", "DrawInstanced", "DrawIndexedInstanced",
                                     "ExecuteIndirect", "Dispatch", "CopyBufferRegion", "CopyTextureRegion",
                                     "CopyResource", "CopyTiles", "ResolveSubresource", "ClearRenderTargetView",
                                     "ClearUnorderedAccessView", "ClearDepthStencilView", "ResourceBarrier",
                                     "ExecuteBundle", "Present", "ResolveQueryData", "BeginSubmission", "EndSubmission"};
  auto op_name = [&](D3D12_AUTO_BREADCRUMB_OP op) {
    return uint32_t(op) < std::size(kOps) ? std::string(kOps[op]) : fmt::format("op{}", uint32_t(op));
  };
  D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT crumbs = {};
  if (const HRESULT hr = dred->GetAutoBreadcrumbsOutput(&crumbs); FAILED(hr)) {
    REXKRNL_ERROR("GENATIVE lost: no breadcrumbs ({:08X})", uint32_t(hr));
  } else {
    int n = 0;
    for (const D3D12_AUTO_BREADCRUMB_NODE* node = crumbs.pHeadAutoBreadcrumbNode; node && n < 16; node = node->pNext) {
      const uint32_t done = node->pLastBreadcrumbValue ? *node->pLastBreadcrumbValue : 0;
      if (done >= node->BreadcrumbCount) continue;  // finished command lists say nothing
      ++n;
      std::string ops;
      for (uint32_t i = done > 3 ? done - 3 : 0; i < std::min(node->BreadcrumbCount, done + 4); ++i)
        ops += fmt::format("{}{}{}", i == done ? " [" : " ", op_name(node->pCommandHistory[i]), i == done ? "]" : "");
      REXKRNL_ERROR("GENATIVE lost: command list {} finished {} of {} operations; around the stop:{}",
                    node->pCommandListDebugNameA ? node->pCommandListDebugNameA : "(unnamed)", done,
                    node->BreadcrumbCount, ops);
    }
    if (!n) REXKRNL_ERROR("GENATIVE lost: every recorded command list had finished");
  }
  D3D12_DRED_PAGE_FAULT_OUTPUT fault = {};
  if (const HRESULT hr = dred->GetPageFaultAllocationOutput(&fault); FAILED(hr) || !fault.PageFaultVA) {
    REXKRNL_ERROR("GENATIVE lost: no GPU page fault recorded ({:08X})", uint32_t(hr));
  } else {
    std::string live, freed;
    int k = 0;
    for (auto* a = fault.pHeadExistingAllocationNode; a && k < 8; a = a->pNext, ++k)
      live += fmt::format(" {}(type {})", a->ObjectNameA ? a->ObjectNameA : "?", uint32_t(a->AllocationType));
    k = 0;
    for (auto* a = fault.pHeadRecentFreedAllocationNode; a && k < 8; a = a->pNext, ++k)
      freed += fmt::format(" {}(type {})", a->ObjectNameA ? a->ObjectNameA : "?", uint32_t(a->AllocationType));
    REXKRNL_ERROR("GENATIVE lost: GPU page fault at {:X}; live there:{}; recently freed there:{}", fault.PageFaultVA,
                  live.empty() ? " none" : live, freed.empty() ? " none" : freed);
  }
  dred->Release();
}
using WatchAdapter = IDXGIAdapter3;
using WatchDevice = ID3D12Device;
#else
using WatchAdapter = void;
using WatchDevice = void;
#endif  // GE_NATIVE_D3D12

#if !GE_NATIVE_D3D12
// The process's resident memory (no per-heap video memory query here).
std::string memory_line(WatchAdapter*) {
  long rss_kb = 0;
  if (FILE* f = std::fopen("/proc/self/status", "r")) {
    char line[128];
    while (std::fgets(line, sizeof(line), f))
      if (std::sscanf(line, "VmRSS: %ld kB", &rss_kb) == 1) break;
    std::fclose(f);
  }
  return fmt::format("resident {} MB", rss_kb >> 10);
}
#else
std::string memory_line(IDXGIAdapter3* adapter) {
  PROCESS_MEMORY_COUNTERS_EX pmc = {sizeof(pmc)};
  K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
  std::string s = fmt::format("private {} MB", pmc.PrivateUsage >> 20);
  DXGI_QUERY_VIDEO_MEMORY_INFO local = {}, shared = {};
  if (adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local)) &&
      SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared)))
    s += fmt::format(", video local {}/{} MB, shared {}/{} MB (used/budget)", local.CurrentUsage >> 20,
                     local.Budget >> 20, shared.CurrentUsage >> 20, shared.Budget >> 20);
  return s;
}
#endif

// Depth resolves get the real scene depth (a compute copy). Not on Intel
// integrated graphics: an HD 620 (driver 31.0.101.2145) hung every 5-30 minutes
// in Dam on the draw that reads that copy back; the depth is cleared right
// after it, so the resolve's clear value draws the same.
bool g_depth_copy = true;

void choose_depth_copy() {
  const RenderDeviceDescription& d = g.device->getDescription();
  const bool intel_igpu = d.vendor == RenderDeviceVendor::INTEL &&
                          (d.type == RenderDeviceType::INTEGRATED || d.dedicatedVideoMemory < (1ull << 30));
  g_depth_copy = REXCVAR_GET(gpu_native_depth_copy) && (!intel_igpu || REXCVAR_GET(gpu_native_depth_copy_intel));
  if (intel_igpu) REXKRNL_INFO("GENATIVE Intel integrated graphics: depth copy {}", g_depth_copy ? "on" : "off");
}

WatchDevice* g_watch_dev = nullptr;
WatchAdapter* g_watch_adapter = nullptr;
std::mutex g_lost_mutex;
bool g_lost_reported = false;

// Logs the device-removed reason and the breadcrumbs once, from whichever
// thread notices first (the watchdog, or the presenter's loss callback,
// which ends the process right after).
void report_device_lost() {
#if GE_NATIVE_D3D12
  std::lock_guard<std::mutex> lock(g_lost_mutex);
  if (g_lost_reported || !g_watch_dev) return;
  const HRESULT hr = g_watch_dev->GetDeviceRemovedReason();
  if (hr == S_OK) return;
  g_lost_reported = true;
  REXKRNL_ERROR("GENATIVE graphics device lost: {:08X} {} after {} frames, stage {}; {}", uint32_t(hr),
                removed_reason_name(hr), g_present_count.load(), g32(0x82423E00u), memory_line(g_watch_adapter));
  rex::FlushLogging();
  log_dred(g_watch_dev);
  rex::FlushLogging();
#endif
}

void start_watchdog() {
  WatchDevice* dev = nullptr;
  WatchAdapter* adapter = nullptr;
#if GE_NATIVE_D3D12
  if (!g_vulkan) {
    dev = static_cast<D3D12Device*>(g.device.get())->d3d;
    IDXGIFactory4* factory = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
      factory->EnumAdapterByLuid(dev->GetAdapterLuid(), IID_PPV_ARGS(&adapter));
      factory->Release();
    }
  }
#endif
  g_watch_dev = dev;
  g_watch_adapter = adapter;
  VkDevice vk_dev = g_vulkan ? static_cast<VulkanDevice*>(g.device.get())->vk : VK_NULL_HANDLE;
  VkFence vk_fence = VK_NULL_HANDLE;  // never submitted
  if (vk_dev) {
    VkFenceCreateInfo info = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(vk_dev, &info, nullptr, &vk_fence) != VK_SUCCESS) vk_fence = VK_NULL_HANDLE;
  }
  std::thread([dev, adapter, vk_dev, vk_fence] {
    double stall_logged = 0;
    double last_mem = 0;
    for (;;) {
      Sleep(250);
      const double now = now_ms(), last = g_last_present_ms.load();
#if GE_NATIVE_D3D12
      if (const int at = REXCVAR_GET(gpu_native_test_remove); dev && at > 0 && g_present_count.load() >= uint64_t(at)) {
        static bool removed = false;
        ID3D12Device5* d5 = nullptr;
        if (!removed && SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&d5)))) {
          REXKRNL_WARN("GENATIVE test: removing the graphics device");
          rex::FlushLogging();
          d5->RemoveDevice();
          d5->Release();
        }
        removed = true;
      }
      if (dev && dev->GetDeviceRemovedReason() != S_OK) {
        report_device_lost();
        // The presenter restarts the game when it next draws. It doesn't draw while
        // minimised or stuck in a resize: the game stood still for good then.
        Sleep(2000);
        ge::RestartAfterDeviceLoss("the presenter did not notice");
        return;
      }
#endif
      // Vulkan has no reason to ask for. The renderer's calls note a lost device
      // (Plume), and a fence's state tells too while they are waiting.
      if (vk_dev && (plume::VulkanDeviceLost.load(std::memory_order_relaxed) ||
                     (vk_fence && vkGetFenceStatus(vk_dev, vk_fence) == VK_ERROR_DEVICE_LOST))) {
        REXKRNL_ERROR("GENATIVE graphics device lost (Vulkan) after {} frames, stage {}; {}", g_present_count.load(),
                      g32(0x82423E00u), memory_line(adapter));
        rex::FlushLogging();
        Sleep(2000);
        ge::RestartAfterDeviceLoss("Vulkan");
        return;
      }
      if (last > 0 && now - last > 1500 && stall_logged != last) {
        stall_logged = last;
        REXKRNL_WARN("GENATIVE no frame for {:.0f} ms (after {} frames, stage {}); {}", now - last,
                     g_present_count.load(), g32(0x82423E00u), memory_line(adapter));
        rex::FlushLogging();
      }
      if (now - last_mem > 60000) {
        last_mem = now;
        REXKRNL_INFO("GENATIVE memory: {}", memory_line(adapter));
      }
    }
  }).detach();
}

bool ensure_device() {
  if (g.swapchain || g.out.presenter) return true;
  if (g.failed) return false;
  HWND hwnd = g_game_hwnd_for_resize();
  if (!hwnd) return false;  // window not up yet; try again next frame
#if GE_NATIVE_D3D12
  if (REXCVAR_GET(gpu_native_debug_layer)) {
    ID3D12Debug* dbg = nullptr;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) { dbg->EnableDebugLayer(); dbg->Release(); }
  }
#endif
  g_vulkan = ge::NativeUsesVulkan();
  REXKRNL_INFO("GENATIVE graphics API: {} (gpu_native_api {}{})", g_vulkan ? "Vulkan" : "Direct3D 12",
               REXCVAR_GET(gpu_native_api), ge::RunningUnderWine() ? ", running under Wine/Proton" : "");
#if GE_NATIVE_D3D12
  if (!g_vulkan) {
    g.api = CreateD3D12Interface();
    if (g.api) g.device = g.api->createDevice(sdk_adapter_name());
    if (REXCVAR_GET(gpu_native_test_d3d12_fail) == 2) g.device.reset();
    if (!g.device && REXCVAR_GET(gpu_native_api) == "auto") {
      // The startup check (chosen_native_api) made a device, this one failed.
      // The presenter was made for Direct3D 12 then: Vulkan frames could not
      // reach it (black screen), so restart with Vulkan for both.
      auto* gs = static_cast<rex::system::IGraphicsSystem*>(rex::system::kernel_state()->emulator()->graphics_system());
      auto* pgs = dynamic_cast<rex::ui::PresenterGraphicsSystem*>(gs);
      if (pgs && pgs->api() != rex::ui::PresenterGraphicsSystem::Api::kVulkan) {
        g.failed = true;
        REXKRNL_ERROR("GENATIVE could not create a D3D12 device: switching to Vulkan and restarting");
        // For that start only (as the classic renderer below): the next one tries
        // Direct3D 12 again, which a driver update may only have held up.
        ge::RestartSelf("--gpu_native_api=vulkan");
      }
      REXKRNL_WARN("GENATIVE could not create a D3D12 device: trying Vulkan");
      g.api.reset();
      g_vulkan = true;
    }
  }
#endif
  if (g_vulkan) {
    ge::native_shaders::SetSpirv(true);
    g.api = plume::CreateVulkanInterface();
    if (g.api) {
      // gpu_native_adapter: any part of the card's name (Plume wants it whole).
      std::string want = REXCVAR_GET(gpu_native_adapter);
      if (want.empty()) {  // the presenter's GPU, so frames can be shared with it
        auto* gs = static_cast<rex::system::IGraphicsSystem*>(rex::system::kernel_state()->emulator()->graphics_system());
        auto* pgs = dynamic_cast<rex::ui::PresenterGraphicsSystem*>(gs);
        if (pgs && pgs->api() == rex::ui::PresenterGraphicsSystem::Api::kVulkan)
          want = ge::native_vk::PresenterDeviceName(pgs->presenter());
      }
      if (!want.empty()) {
        auto lower = [](std::string t) { for (char& c : t) c = char(std::tolower(uint8_t(c))); return t; };
        for (const std::string& name : g.api->getDeviceNames())
          if (lower(name).find(lower(want)) != std::string::npos) { want = name; break; }
      }
      g.device = g.api->createDevice(want);
    }
    if (g.device) REXKRNL_INFO("GENATIVE Vulkan device up: {}", g.device->getDescription().name);
  }
  if (!g.device) {
    g.failed = true;
    REXKRNL_ERROR("GENATIVE could not create a {} device: switching to the classic renderer and restarting",
                  g_vulkan ? "Vulkan" : "D3D12");
    // For that start only (a command line option is never saved): a driver that
    // was busy or being updated must not leave the classic renderer on for good.
    ge::RestartSelf("--gpu_native=false");
  }
  g.queue = g.device->createCommandQueue(RenderCommandListType::DIRECT);
  // Present wait on (never waited on here): Plume then presents with sync
  // interval 0 and no tearing flag while V-Sync stays on, like the SDK's own
  // presenter. Present(1) left frames queued behind vblanks: the game thread
  // waited 13-36 ms for a frame whose GPU work took 0.5 ms. Three buffers so
  // rendering never waits for the one being scanned out.
  g_scene_scale = std::clamp(ge::ActiveRenderScale(), 1.0f, 3.0f);
  g_scene_w = uint32_t(std::lround(kGuestW * g_scene_scale));
  g_scene_h = uint32_t(std::lround(kGuestH * g_scene_scale));
  REXKRNL_INFO("GENATIVE scene {}x{} (render scale {}x)", g_scene_w, g_scene_h, g_scene_scale);
#if GE_NATIVE_D3D12
  const bool presenter_output = g_vulkan ? setup_presenter_output_vk() : setup_presenter_output();
#else
  const bool presenter_output = setup_presenter_output_vk();
#endif
  if (!presenter_output) {
    g.out = {};
    g.swapchain = g.queue->createSwapChain(RenderSwapChainDesc(hwnd, kSceneFormat, 3, true, 2));
    g.swapchain->resize();
  }
  for (uint32_t i = 0; i < kFrames; ++i) {
    g.cmds[i] = g.queue->createCommandList();
    g.fences[i] = g.device->createCommandFence();
  }
  g.cmd = g.cmds[0].get();
  g.fence = g.fences[0].get();
  g.acquire = g.device->createCommandSemaphore();
  choose_depth_copy();
  start_watchdog();
  if (g.swapchain) create_swap_framebuffers();

  // Binding model expected by XenosRecomp's shader_common.h: bindless
  // Texture2D/3D/Cube arrays in spaces 0-2, samplers in space 3, and the
  // vertex / pixel / shared constant buffers as root CBVs b0-b2 in space 4.
  RenderPipelineLayoutBuilder lb;
  lb.begin(false, true);
  RenderDescriptorSetBuilder tb;
  tb.begin();
  tb.addTexture(0, kTextureSlots);
  tb.end(true, kTextureSlots);
  g.textures = tb.create(g.device.get());
  RenderDescriptorSetBuilder vb;  // the Texture3D array
  vb.begin();
  vb.addTexture(0, kVolumeSlots);
  vb.end(true, kVolumeSlots);
  g.volumes = vb.create(g.device.get());
  lb.addDescriptorSet(tb);
  lb.addDescriptorSet(vb);
  lb.addDescriptorSet(tb);
  RenderDescriptorSetBuilder sb;
  sb.begin();
  sb.addSampler(0, kSamplerSlots);
  sb.end(true, kSamplerSlots);
  g.samplers = sb.create(g.device.get());
  lb.addDescriptorSet(sb);
  if (g_vulkan) {
    // XenosRecomp's Vulkan shaders read their constants through three buffer
    // addresses in push constants (vertex, pixel, shared).
    lb.addPushConstant(0, 0, 24, RenderShaderStageFlag::VERTEX | RenderShaderStageFlag::PIXEL);
  } else {
    lb.addRootDescriptor(0, 4, RenderRootDescriptorType::CONSTANT_BUFFER);
    lb.addRootDescriptor(1, 4, RenderRootDescriptorType::CONSTANT_BUFFER);
    lb.addRootDescriptor(2, 4, RenderRootDescriptorType::CONSTANT_BUFFER);
  }
  lb.end();
  g.layout = lb.create(g.device.get());

  RenderSamplerDesc sd;
  sd.minFilter = RenderFilter::LINEAR;
  sd.magFilter = RenderFilter::LINEAR;
  sd.mipmapMode = RenderMipmapMode::LINEAR;
  sd.addressU = sd.addressV = sd.addressW = RenderTextureAddressMode::CLAMP;
  g.default_sampler = g.device->createSampler(sd);
  for (uint32_t i = 0; i < 16; ++i) g.samplers->setSampler(i, g.default_sampler.get());

  g.timestamps = g.device->createQueryPool(3 * kFrames);  // per slot: start, end; then constants-copy starts
  g.vertex_pool.flags = RenderBufferFlag::VERTEX;
  g.index_pool.flags = RenderBufferFlag::INDEX;
  g.index_pool.chunk = 4ull << 20;  // Dam's index lists come to ~1 MB
  g.prof_pool = g.device->createQueryPool(4096);
  g.upload = g.device->createBuffer(RenderBufferDesc::UploadBuffer(kUploadSize));
  g.const_upload = g.device->createBuffer(RenderBufferDesc::UploadBuffer(kSlotConsts * kFrames));
  g.const_ptr = static_cast<uint8_t*>(g.const_upload->map());
  for (uint32_t i = 0; i < kFrames; ++i) {
    g.const_gpu[i] = g.device->createBuffer(RenderBufferDesc::DefaultBuffer(
        kSlotConsts, RenderBufferFlag::CONSTANT | (g_vulkan ? RenderBufferFlag::DEVICE_ADDRESSABLE : 0)));
    g.const_lists[i] = g.queue->createCommandList();
  }
  g.upload_ptr = static_cast<uint8_t*>(g.upload->map());

  // The game's scene target is 4x multisampled (RB_SURFACE_INFO, mirrored at
  // device+10940, has msaa_samples = 2): the scene and its depth match, and
  // resolves / present average the samples.
  g.msaa.sampleCount = pick_msaa();
  REXKRNL_INFO("GENATIVE anti-aliasing: {}x MSAA (gpu_native_msaa {})", uint32_t(g.msaa.sampleCount),
               REXCVAR_GET(gpu_native_msaa));
  create_scene_targets();

  // Slot 0 of the texture heaps: 1x1 white, sampled by anything not yet supported.
  g.white = g.device->createTexture(RenderTextureDesc::Texture2D(1, 1, 1, RenderFormat::R8G8B8A8_UNORM));
  g.white_volume = g.device->createTexture(RenderTextureDesc::Texture3D(1, 1, 1, 1, RenderFormat::R8G8B8A8_UNORM));
  {
    const uint64_t off = upload_alloc(256, 512);
    std::memset(g.upload_ptr + off, 0xFF, 4);
    g.cmd->begin();
    for (RenderTexture* white : {g.white.get(), g.white_volume.get()}) {
      g.cmd->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(white, RenderTextureLayout::COPY_DEST));
      g.cmd->copyTextureRegion(
          RenderTextureCopyLocation::Subresource(white),
          RenderTextureCopyLocation::PlacedFootprint(g.upload.get(), RenderFormat::R8G8B8A8_UNORM, 1, 1, 1, 64, off));
      g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(white, RenderTextureLayout::SHADER_READ));
    }
    g.cmd->end();
    const RenderCommandList* l = g.cmd;
    g.queue->executeCommandLists(&l, 1, nullptr, 0, nullptr, 0, g.fence);
    g.queue->waitForCommandFence(g.fence);
    g.upload_used = 0;
  }
  for (uint32_t i = 0; i < kTextureSlots; ++i) g.textures->setTexture(i, g.white.get(), RenderTextureLayout::SHADER_READ);
  for (uint32_t i = 0; i < kVolumeSlots; ++i)
    g.volumes->setTexture(i, g.white_volume.get(), RenderTextureLayout::SHADER_READ);

  if (g.swapchain)
    REXKRNL_INFO("GENATIVE {} device up, swap chain of its own {}x{}", g_vulkan ? "Vulkan" : "D3D12",
                 g.swapchain->getWidth(), g.swapchain->getHeight());
  else
    REXKRNL_INFO("GENATIVE {} device up, frames go to the SDK presenter", g_vulkan ? "Vulkan" : "D3D12");
  prebuild_device_ready();
  return true;
}


// The scene's sample count from gpu_native_msaa (1, 2 or 4), as far as the GPU
// supports it for both the colour and depth formats.
RenderSampleCounts pick_msaa() {
  const int32_t want = REXCVAR_GET(gpu_native_msaa);
  const RenderSampleCounts supported = g.device->getSampleCountsSupported(kSceneFormat) &
                                       g.device->getSampleCountsSupported(kDepthFormat);
  for (RenderSampleCounts c : {RenderSampleCount::COUNT_4, RenderSampleCount::COUNT_2})
    if (want >= int32_t(c) && (supported & c)) return c;
  return RenderSampleCount::COUNT_1;
}

// The scene colour and depth targets at the current size and sample count.
void create_scene_targets() {
  g.scene = g.device->createTexture(RenderTextureDesc::ColorTarget(g_scene_w, g_scene_h, kSceneFormat, g.msaa));
  // D32 + S8, which the depth resolve reads back (Plume makes it typeless on
  // D3D12: depth and stencil views of the two planes).
  g_reversed_z = REXCVAR_GET(gpu_native_precise_depth);
  g.scene_depth = g.device->createTexture(RenderTextureDesc::DepthTarget(g_scene_w, g_scene_h, kDepthFormat, g.msaa));
  const RenderTexture* sc = g.scene.get();
  g.scene_fb = g.device->createFramebuffer(RenderFramebufferDesc(&sc, 1, g.scene_depth.get()));
}

// --- shaders ----------------------------------------------------------------

// Rebuilds the contiguous container (virtual part + physical part) exactly as
// the probe saved it, so the hash matches the translated cache.
bool container_at(uint32_t container, uint32_t physical, std::vector<uint8_t>& out) {
  const uint32_t flags = g32(container), vsize = g32(container + 4), psize = g32(container + 8);
  if ((flags & 0xFFFFFF00u) != 0x102A1100u || vsize < 36 || vsize > 65536 || psize > 65536) return false;
  out.resize(vsize + psize);
  std::memcpy(out.data(), gmem() + container, vsize);
  std::memcpy(out.data() + vsize, gmem() + (physical ? physical : container + vsize), psize);
  return true;
}

// The blob a shader was created from (it may since have been freed: then the
// copy kept in the object, with its microcode at the object's GPU address).
bool container_bytes(uint32_t object, bool vertex, std::vector<uint8_t>& out) {
  const auto created = g.created_blobs.find(object);
  if (created != g.created_blobs.end() && container_at(created->second, 0, out)) return true;
  return container_at(object + (vertex ? 872 : 40), gpu_view(g32(object + (vertex ? 32 : 24))), out);
}


// The float registers (c0-c255) a shader's constant table declares, as a mask: the container's
// D3DXSHADER_CONSTANTTABLE (at the offset in its header's fifth word; XenosRecomp's constant_table.h),
// which lists the constants the compiled shader uses. False (mask left all set) when it can't be read.
// skin/skin_n: where c_skinning is, a skinned model's matrices (3 rows each; typed as plain vectors).
bool declared_float_regs(const std::vector<uint8_t>& blob, uint64_t (&mask)[4], uint16_t& skin, uint16_t& skin_n) {
  auto be32 = [&](size_t o) { return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(&blob[o])); };
  auto be16 = [&](size_t o) { return uint16_t(blob[o] << 8 | blob[o + 1]); };
  if (blob.size() < 36) return false;
  const size_t table = size_t(be32(16)) + 4;  // (past the table container's own size word)
  if (table + 28 > blob.size()) return false;
  const uint32_t count = be32(table + 12), info = be32(table + 16);
  if (count > 1024 || table + size_t(info) + size_t(count) * 20 > blob.size()) return false;
  uint64_t m[4] = {};
  for (uint32_t i = 0; i < count; ++i) {
    const size_t c = table + info + size_t(i) * 20;
    const uint32_t set = be16(c + 4), reg = be16(c + 6), n = be16(c + 8);
    if (set == 2)  // RegisterSet::Float4
      for (uint32_t r = reg; r < reg + n && r < 256; ++r) m[r >> 6] |= 1ull << (r & 63);
    static constexpr char kSkin[] = "c_skinning";
    const size_t nm = table + be32(c);
    if (set == 2 && n >= 6 && n % 3 == 0 && reg + n <= 256 && nm + sizeof(kSkin) <= blob.size() &&
        std::memcmp(&blob[nm], kSkin, sizeof(kSkin)) == 0) {
      skin = uint16_t(reg);
      skin_n = uint16_t(n);
    }
  }
  std::memcpy(mask, m, sizeof(m));
  return true;
}

// Vertex shaders registered with XGRegisterVertexShader carry their own vertex
// fetch: each vertex element (usage, index, microcode address) points at a
// vfetch instruction giving the fetch constant slot, offset, stride and format
// (layout as XenosRecomp's VertexFetchInstruction). Mini fetches reuse the
// previous full fetch's slot and stride.
// live_micro: guest address of the microcode the GPU runs (D3D patches the
// vfetch format/stride/offset there when a declaration is bound; boot shaders'
// original blobs keep zeroed templates). 0 = use the container's own copy.
void parse_vertex_inputs(const std::vector<uint8_t>& blob, HostShader& hs, uint32_t live_micro = 0) {
  auto be = [&](size_t o) { return o + 4 <= blob.size() ? __builtin_bswap32(*reinterpret_cast<const uint32_t*>(&blob[o])) : 0u; };
  const uint32_t vsize = be(4), shader = be(24);
  const uint32_t phys_off = be(shader), field18 = be(shader + 24), count = be(shader + 28);
  const size_t micro = size_t(vsize) + phys_off;
  auto mc = [&](size_t o) { return live_micro ? g32(live_micro + uint32_t(o - micro)) : be(o); };
  hs.inputs.clear();
  hs.strides.clear();
  uint16_t last_slot = 0;
  uint32_t last_stride = 0;
  for (uint32_t i = 0; i < count && i < 32; ++i) {
    const uint32_t e = be(shader + 36 + (field18 + i) * 4);
    const uint32_t address = e & 0xFFF, usage = (e >> 12) & 0xF, index = (e >> 16) & 0xF;
    const size_t at = micro + size_t(address) * 12;
    const uint32_t d0 = mc(at), d1 = mc(at + 4), d2 = mc(at + 8);
    if ((d0 & 0x1F) != 0) continue;  // not a vertex fetch
    const bool mini = (d1 >> 30) & 1;
    if (!mini) {
      last_slot = uint16_t(((d0 >> 20) & 0x1F) * 3 + ((d0 >> 25) & 3));
      last_stride = (d2 & 0xFF) * 4;
    }
    const int32_t offset = (int32_t(d2 << 1) >> 9) * 4;
    // d1: bit 12 signed (format_comp_all), bit 13 integer (num_format_all);
    // bit 14 is only the signed rounding mode.
    const uint32_t type = ((d1 >> 16) & 0x3F) | (((d1 >> 12) & 1) << 8) | (((d1 >> 13) & 1) << 9);
    const int8_t exp = int8_t(int32_t((d1 >> 24) & 0x3F) << 26 >> 26);
    const uint16_t templ = uint16_t(be(at + 4) & 0xFFF), live = uint16_t(d1 & 0xFFF);
    hs.inputs.push_back({last_slot, uint16_t(offset), type, uint8_t(usage), uint8_t(index), exp,
                         (templ == kIdentitySwizzle || templ == 0) && live ? live : kIdentitySwizzle});
    hs.strides[last_slot] = last_stride;
  }
}

// The translated shader and the constant bytes it reads, from the shader cache.
RenderShader* load_cached_shader(HostShader& hs, bool vertex) {
  std::vector<uint8_t> code;
  uint32_t cb_bytes = vertex ? 4096 : 3584;
  if (!ge::native_shaders::ReadCached(hs.hash, vertex, code, cb_bytes)) return nullptr;
  hs.shader = g.device->createShader(code.data(), code.size(), "main",
                                     g_vulkan ? RenderShaderFormat::SPIRV : RenderShaderFormat::DXIL);
  if (hs.shader) hs.cb_bytes = cb_bytes;
  return hs.shader.get();
}

// Level shaders are registered in place while the level loads, and their
// microcode streams in a little later. Once an object's bytes read the same
// two frames running, its translation starts (ge::native_shaders::Request does
// nothing for one already cached), so a first run translates a level's shaders
// during its loading instead of at their first draw. A shader drawn before
// that is translated then, as before; the hash is the same either way.
void warm_registered_shaders() {
  for (auto it = g.warm.begin(); it != g.warm.end();) {
    auto& [object, w] = *it;
    std::vector<uint8_t> blob;
    if (g.frames - w.frame > 600 || !container_bytes(object, w.vertex, blob)) {
      if (g.frames - w.frame > 600) it = g.warm.erase(it); else ++it;
      continue;
    }
    // Microcode not streamed in yet: all zeros past the container's header.
    const uint32_t vsize = (uint32_t(blob[4]) << 24) | (uint32_t(blob[5]) << 16) | (uint32_t(blob[6]) << 8) | blob[7];
    bool filled = false;
    for (size_t i = vsize; i < blob.size() && !filled; ++i) filled = blob[i] != 0;
    const uint64_t hash = fnv1a(blob.data(), blob.size());
    if (!filled || hash != w.last_hash) {
      w.last_hash = hash;
      ++it;
      continue;
    }
    ge::native_shaders::Request(hash, std::move(blob));
    pipelines_shader_seen(hash, w.vertex);
    ++g.warm_requested;
    it = g.warm.erase(it);
  }
}

// A shader the game just created: start translating it if it isn't cached,
// so it is usually ready by the time a draw needs it.
void request_translation(uint32_t object, bool vertex) {
  std::vector<uint8_t> blob;
  if (!container_bytes(object, vertex, blob)) return;
  const uint64_t hash = fnv1a(blob.data(), blob.size());  // before the move: argument order is unspecified
  ge::native_shaders::Request(hash, std::move(blob));
  pipelines_shader_seen(hash, vertex);
}

// --- shaders registered during a level load -----------------------------------
//
// A level registers its shaders in place while it loads (one long game-thread
// call: 0.5-1.3 s on a Steam Deck), and their microcode streams in during that
// load. warm_registered_shaders only runs at a frame's first draw, i.e. after
// the load: on a new install a level's translations then all started at its
// first frame, which waited 1.5-2 s for them. This thread watches the shaders
// registered since, and sends each to translation once its bytes are filled in
// and have read the same for 25 ms, while the game thread is still loading.
// It only reads guest memory; the per-frame pass stays as the fallback.
struct LoadWatch {
  struct Entry {
    uint32_t object;
    bool vertex;
    uint64_t last = 0;  // XXH3 of the bytes at the last look
    double since = 0;   // when registered
    double steady = 0;  // since when the bytes have read the same
  };
  std::mutex m;
  std::condition_variable wake;
  std::vector<Entry> pending;
  bool started = false;
  uint32_t requested = 0;
  double first_ms = 0, last_ms = 0;
  // Bytes already sent (watcher thread only): the game registers some shaders
  // again and again (the front end every frame); those are let go at once.
  std::unordered_set<uint64_t> sent;
};
LoadWatch& load_watch() {
  static LoadWatch* w = new LoadWatch;  // never destroyed: its thread runs for the life of the process
  return *w;
}

void load_watch_run() {
  LoadWatch& w = load_watch();
  std::vector<uint8_t> blob;
  for (;;) {
    std::vector<LoadWatch::Entry> entries;
    {
      std::unique_lock lock(w.m);
      w.wake.wait(lock, [&] { return !w.pending.empty(); });
      entries = w.pending;
    }
    const double now = now_ms();
    std::vector<uint32_t> done;  // objects requested or given up this pass
    std::vector<std::pair<uint32_t, uint64_t>> seen;  // changed (or not filled yet): look again
    for (const LoadWatch::Entry& e : entries) {
      if (now - e.since > 20000) { done.push_back(e.object); continue; }  // never filled: the frame pass may still
      if (!container_at(e.object + (e.vertex ? 872 : 40), gpu_view(g32(e.object + (e.vertex ? 32 : 24))), blob))
        continue;
      const uint32_t vsize = (uint32_t(blob[4]) << 24) | (uint32_t(blob[5]) << 16) | (uint32_t(blob[6]) << 8) | blob[7];
      bool filled = false;
      for (size_t i = vsize; i < blob.size() && !filled; ++i) filled = blob[i] != 0;
      const uint64_t look = filled ? XXH3_64bits(blob.data(), blob.size()) : 0;
      if (filled && w.sent.count(look)) { done.push_back(e.object); continue; }
      if (!filled || look != e.last) { seen.emplace_back(e.object, look); continue; }
      if (now - e.steady < 25) continue;
      const uint64_t hash = fnv1a(blob.data(), blob.size());  // the cache's key, as host_shader computes it
      ge::native_shaders::Request(hash, blob);
      w.sent.insert(look);
      done.push_back(e.object);
      std::lock_guard lock(w.m);
      if (w.requested++ == 0) w.first_ms = now;
      w.last_ms = now;
    }
    {
      std::lock_guard lock(w.m);
      for (LoadWatch::Entry& e : w.pending)
        for (const auto& [object, look] : seen)
          if (e.object == object) { e.last = look; e.steady = now; }
      std::erase_if(w.pending, [&](const LoadWatch::Entry& e) {
        return std::find(done.begin(), done.end(), e.object) != done.end();
      });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

// Game thread, at each in-place registration.
void load_watch_add(uint32_t object, bool vertex) {
  if (!REXCVAR_GET(gpu_native_warm_shaders) || !REXCVAR_GET(gpu_native_translate)) return;
  LoadWatch& w = load_watch();
  {
    std::lock_guard lock(w.m);
    if (!w.started) {
      w.started = true;
      std::thread([] {
        lower_thread_priority();
        load_watch_run();
      }).detach();
    }
    for (LoadWatch::Entry& e : w.pending)
      if (e.object == object) { e.vertex = vertex; e.last = 0; e.since = e.steady = now_ms(); return; }
    w.pending.push_back({object, vertex, 0, now_ms(), now_ms()});
  }
  w.wake.notify_one();
}

// Logged at a stage's first frame: how many translations the load started.
void load_watch_report(uint32_t stage) {
  LoadWatch& w = load_watch();
  std::lock_guard lock(w.m);
  if (w.requested)
    REXKRNL_INFO("GENATIVE stage {}: {} shaders sent to translation during the load ({:.0f} ms from first to last), "
                 "{} still unread", stage, w.requested, w.last_ms - w.first_ms, w.pending.size());
  w.requested = 0;
}

RenderShader* host_shader(uint32_t object, bool vertex) {
  if (!object) return nullptr;
  HostShader& hs = g.shaders[object];
  if (hs.shader) return hs.shader.get();
  if (hs.missing) return nullptr;
  std::vector<uint8_t> blob;
  // Not cached as missing: the post-process PS is bound on frame 1 before its
  // container is filled in, and becomes valid a few frames later.
  if (!container_bytes(object, vertex, blob)) return nullptr;
  hs.hash = fnv1a(blob.data(), blob.size());
  if (vertex) {
    parse_vertex_inputs(blob, hs);
    hs.container = blob;
    declared_float_regs(blob, hs.regs, hs.skin, hs.skin_n);
  }
  // From the cache (native_shaders); a shader not there yet is translated now
  // (usually already started when the game created it, see request_translation)
  // and this draw waits for it, so nothing is drawn with pieces missing.
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (RenderShader* shader = load_cached_shader(hs, vertex)) {
      pipelines_shader_seen(hs.hash, vertex);
      return shader;
    }
    if (attempt == 0) {
      ge::native_shaders::Request(hs.hash, blob);
      if (!ge::native_shaders::Wait(hs.hash)) break;
    }
  }
  hs.missing = true;
  if (!REXCVAR_GET(gpu_native_translate)) {
    // Leave the container for the local translation step (native/translate_shaders.ps1).
    const std::wstring missing = ge::native_shaders::CacheDir() + L"\\missing";
    CreateDirectoryW(missing.c_str(), nullptr);
    wchar_t name[64];
    swprintf(name, 64, L"\\%016llX.%ls.bin", static_cast<unsigned long long>(hs.hash), vertex ? L"vs" : L"ps");
    if (FILE* f = _wfopen((missing + name).c_str(), L"wb")) {
      std::fwrite(blob.data(), 1, blob.size(), f);
      std::fclose(f);
    }
  }
  REXKRNL_WARN("GENATIVE no shader {:016X} ({}) for object {:08X} ({} bytes)", hs.hash, vertex ? "vs" : "ps", object,
               blob.size());
  return nullptr;
}

// --- vertex input -----------------------------------------------------------

const char* kSemantics[] = {"POSITION", "BLENDWEIGHT", "BLENDINDICES", "NORMAL", "PSIZE", "TEXCOORD",
                            "TANGENT", "BINORMAL", "TESSFACTOR", "POSITIONT", "COLOR", "FOG", "DEPTH",
                            "SAMPLE"};


// D3DDECLTYPE on Xbox 360: low 6 bits = Xenos vertex format, bit 8 = signed,
// bit 9 = integer (not normalised); the rest is the component swizzle, which
// the vertex fetch in the microcode applies itself.
RenderFormat element_format(uint32_t type, uint32_t& component_bytes) {
  const uint32_t fmt = type & 0x3F;
  const bool sign = (type >> 8) & 1, integer = (type >> 9) & 1;
  component_bytes = 4;
  switch (fmt) {
    case 6: component_bytes = 1;
      return integer ? (sign ? RenderFormat::R8G8B8A8_SINT : RenderFormat::R8G8B8A8_UINT)
                     : (sign ? RenderFormat::R8G8B8A8_SNORM : RenderFormat::R8G8B8A8_UNORM);
    case 25: component_bytes = 2;
      return integer ? (sign ? RenderFormat::R16G16_SINT : RenderFormat::R16G16_UINT)
                     : (sign ? RenderFormat::R16G16_SNORM : RenderFormat::R16G16_UNORM);
    case 26: component_bytes = 2;
      return integer ? (sign ? RenderFormat::R16G16B16A16_SINT : RenderFormat::R16G16B16A16_UINT)
                     : (sign ? RenderFormat::R16G16B16A16_SNORM : RenderFormat::R16G16B16A16_UNORM);
    case 31: component_bytes = 2; return RenderFormat::R16G16_FLOAT;
    case 32: component_bytes = 2; return RenderFormat::R16G16B16A16_FLOAT;
    case 36: return RenderFormat::R32_FLOAT;
    case 37: return RenderFormat::R32G32_FLOAT;
    case 38: return RenderFormat::R32G32B32A32_FLOAT;
    case 57: return RenderFormat::R32G32B32_FLOAT;
    case 7: return RenderFormat::UNKNOWN;  // 2:10:10:10 - Plume has no such format yet
    default: return RenderFormat::UNKNOWN;
  }
}

std::vector<Element> read_decl(uint32_t decl) {
  std::vector<Element> els;
  if (!decl) return els;
  const uint32_t n = std::min<uint32_t>(g32(decl + 24), 32);
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t e = decl + 52 + i * 12;
    Element el{g16(e), g16(e + 2), g32(e + 4), gmem()[e + 9], gmem()[e + 10]};
    if (el.stream == 0xFF) break;
    els.push_back(el);
  }
  return els;
}

// Vertex decoding, done on the CPU the way the Xenos vertex fetch does it: read
// the dwords with the fetch constant's endian mode (0 none, 1 8in16, 2 8in32,
// 3 16in32), take components from the low bits up, then normalise (or not,
// for integer formats), apply the sign and scale by 2^exp. Every element is
// written as 16 bytes: float4, or for XenosRecomp's uint4 inputs (BLENDINDICES,
// NORMAL, TANGENT, BINORMAL) the raw bits (float formats as asuint, packed
// 11:11:10 normals as the dword in .x with spec bit 0).
struct Source {
  uint32_t addr = 0, stride = 0, endian = 2;
};

// 16-bit pairs. Vertex buffers follow the fetch constant's swap as is, but the
// game's own memory passed to DrawVerticesUP / Begin+EndVertices has the first
// value as X (the menu font's U and V came out crossed): those sources carry
// endian bit 2, which swaps the halves back.
inline uint32_t fetch_pair(uint32_t addr, uint32_t endian);

inline uint32_t fetch_dword(uint32_t addr, uint32_t endian) {
  uint32_t w;
  std::memcpy(&w, gmem() + addr, 4);
  switch (endian & 3) {
    case 1: return ((w & 0x00FF00FFu) << 8) | ((w >> 8) & 0x00FF00FFu);
    case 2: return __builtin_bswap32(w);
    case 3: return (w << 16) | (w >> 16);
    default: return w;
  }
}

inline bool uint_usage(uint8_t usage) { return usage == 2 || usage == 3 || usage == 6 || usage == 7; }

float half_to_float(uint16_t h) {
  const uint32_t sign = uint32_t(h & 0x8000) << 16, e = (h >> 10) & 0x1F, m = h & 0x3FF;
  uint32_t bits;
  if (e == 0) {
    if (m == 0) bits = sign;
    else { float f = std::ldexp(float(m), -24); std::memcpy(&bits, &f, 4); bits |= sign; }
  } else if (e == 31) bits = sign | 0x7F800000u | (m << 13);
  else bits = sign | ((e + 112) << 23) | (m << 13);
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

inline uint32_t fetch_pair(uint32_t addr, uint32_t endian) {
  const uint32_t w = fetch_dword(addr, endian);
  return (endian & 4) ? (w << 16) | (w >> 16) : w;
}

// Host vertex format per element: as small as the source allows (a vertex
// used to be 16 bytes per element: ~100 MB of cached vertices in Dam).
enum class HostKind : uint8_t { kRecord, kF32, kU32, kU8x4, kU16x2, kU16x4, kRaw };
struct HostFmt {
  RenderFormat format;
  uint32_t size;
  HostKind kind;
};

HostFmt host_format(const Element& el) {
  const uint32_t fmt = el.type & 0x3F;
  const bool sign = (el.type >> 8) & 1, integer = (el.type >> 9) & 1, plain = !integer && el.exp == 0;
  if (uint_usage(el.usage)) {
    if ((fmt == 16 || fmt == 17) && el.usage != 2) return {RenderFormat::R32_UINT, 4, HostKind::kU32};  // shader reads .x
    if (el.usage == 2 && fmt == 6) return {RenderFormat::R8G8B8A8_UINT, 4, HostKind::kU8x4};
    return {RenderFormat::R32G32B32A32_UINT, 16, HostKind::kRecord};
  }
  switch (fmt) {
    case 57: return {RenderFormat::R32G32B32_FLOAT, 12, HostKind::kF32};
    case 37: return {RenderFormat::R32G32_FLOAT, 8, HostKind::kF32};
    case 36: return {RenderFormat::R32_FLOAT, 4, HostKind::kF32};
    case 6:
      if (plain) return {sign ? RenderFormat::R8G8B8A8_SNORM : RenderFormat::R8G8B8A8_UNORM, 4, HostKind::kU8x4};
      break;
    case 25:
      if (plain) return {sign ? RenderFormat::R16G16_SNORM : RenderFormat::R16G16_UNORM, 4, HostKind::kU16x2};
      return {RenderFormat::R32G32_FLOAT, 8, HostKind::kF32};
    case 26:
      if (plain) return {sign ? RenderFormat::R16G16B16A16_SNORM : RenderFormat::R16G16B16A16_UNORM, 8, HostKind::kU16x4};
      break;
    case 31: return {RenderFormat::R16G16_FLOAT, 4, HostKind::kRaw};
    case 32: return {RenderFormat::R16G16B16A16_FLOAT, 8, HostKind::kRaw};
    default: break;
  }
  return {RenderFormat::R32G32B32A32_FLOAT, 16, HostKind::kRecord};
}

void decode_element(const Element& el, uint32_t addr, uint32_t endian, uint8_t* out, const HostFmt& hf) {
  const uint32_t fmt = el.type & 0x3F;
  const bool sign = (el.type >> 8) & 1, integer = (el.type >> 9) & 1;
  const float scale = std::ldexp(1.0f, el.exp);
  float f[4] = {0, 0, 0, 1};
  uint32_t u[4] = {0, 0, 0, 1};
  bool is_float = false;
  auto fixed = [&](uint32_t raw, int bits, int c) {
    int64_t v = raw;
    if (sign && ((raw >> (bits - 1)) & 1)) v -= int64_t(1) << bits;
    u[c] = uint32_t(v);
    float x = float(v);
    if (!integer) x =sign ? std::max(x / float((1 << (bits - 1)) - 1), -1.0f) : x / float((int64_t(1) << bits) - 1);
    f[c] = x * scale;
  };
  switch (fmt) {
    case 6: { const uint32_t w = fetch_dword(addr, endian); for (int c = 0; c < 4; ++c) fixed((w >> (8 * c)) & 0xFF, 8, c); break; }
    case 7: { const uint32_t w = fetch_dword(addr, endian);
      fixed(w & 0x3FF, 10, 0); fixed((w >> 10) & 0x3FF, 10, 1); fixed((w >> 20) & 0x3FF, 10, 2); fixed(w >> 30, 2, 3); break; }
    case 16: case 17: { const uint32_t w = fetch_dword(addr, endian);
      if (uint_usage(el.usage)) { u[0] = w; u[1] = u[2] = u[3] = 0; break; }
      fixed(w & 0x7FF, 11, 0); fixed((w >> 11) & 0x7FF, 11, 1); fixed(w >> 22, 10, 2); break; }
    case 25: { const uint32_t w = fetch_pair(addr, endian); fixed(w & 0xFFFF, 16, 0); fixed(w >> 16, 16, 1); break; }
    case 26: { for (int d = 0; d < 2; ++d) { const uint32_t w = fetch_pair(addr + 4 * d, endian);
        fixed(w & 0xFFFF, 16, 2 * d); fixed(w >> 16, 16, 2 * d + 1); } break; }
    case 31: { const uint32_t w = fetch_pair(addr, endian); f[0] = half_to_float(w & 0xFFFF); f[1] = half_to_float(w >> 16);
      u[0] = w; is_float = true; break; }
    case 32: { for (int d = 0; d < 2; ++d) { const uint32_t w = fetch_pair(addr + 4 * d, endian);
        f[2 * d] = half_to_float(w & 0xFFFF); f[2 * d + 1] = half_to_float(w >> 16); u[d] = w; } is_float = true; break; }
    case 36: case 37: case 38: case 57: {
      const int n = fmt == 36 ? 1 : fmt == 37 ? 2 : fmt == 57 ? 3 : 4;
      for (int c = 0; c < n; ++c) { const uint32_t w = fetch_dword(addr + 4 * c, endian); std::memcpy(&f[c], &w, 4); }
      is_float = true; break; }
    default: {
      static uint64_t logged = 0;
      if (fmt < 64 && !(logged & (1ull << fmt))) {
        logged |= 1ull << fmt;
        REXKRNL_WARN("GENATIVE vertex format {} (type {:08X}, usage {}) not decoded yet", fmt, el.type, el.usage);
      }
      break;
    }
  }
  if (el.swizzle != kIdentitySwizzle) {  // the live vfetch's dst swizzle: 0-3 = x..w, 4 = 0, 5 = 1
    const float sf[4] = {f[0], f[1], f[2], f[3]};
    const uint32_t su[4] = {u[0], u[1], u[2], u[3]};
    for (int c = 0; c < 4; ++c) {
      const uint32_t sel = (el.swizzle >> (3 * c)) & 7;
      if (sel < 4) { f[c] = sf[sel]; u[c] = su[sel]; }
      else if (sel == 4) { f[c] = 0.0f; u[c] = 0; }
      else if (sel == 5) { f[c] = 1.0f; u[c] = 1; }
    }
  }
  switch (hf.kind) {
    case HostKind::kF32: std::memcpy(out, f, hf.size); return;
    case HostKind::kU32: std::memcpy(out, &u[0], 4); return;
    case HostKind::kRaw: std::memcpy(out, u, hf.size); return;
    case HostKind::kU8x4: for (int c = 0; c < 4; ++c) out[c] = uint8_t(u[c]); return;
    case HostKind::kU16x2:
    case HostKind::kU16x4:
      for (uint32_t c = 0; c < hf.size / 2; ++c) { const uint16_t v = uint16_t(u[c]); std::memcpy(out + 2 * c, &v, 2); }
      return;
    case HostKind::kRecord: break;
  }
  if (uint_usage(el.usage)) {
    // Normals, tangents and binormals reach the shader through
    // tfetchR11G11B10, which unpacks 11_11_10 bits (spec bit 0) and otherwise
    // reinterprets the input as floats: every other format goes over as float
    // bits (the Rare logo's 2_10_10_10 normals were arriving as raw integers).
    // Blend indices are used as numbers and stay integers.
    const bool packed = fmt == 16 || fmt == 17;
    if (is_float || (el.usage != 2 && !packed)) for (int c = 0; c < 4; ++c) std::memcpy(&u[c], &f[c], 4);
    std::memcpy(out, u, 16);
  } else {
    std::memcpy(out, f, 16);
  }
}

// Physical address -> a guest address the CPU can read. Physical memory shows
// up through several aliases and not every page is mapped in every one: the
// 0xA0000000, 0xE0000000 and 0xC0000000 views, all at view + phys in the
// membase. (Guest pointers into the 0xE0000000 view are 4 KB behind: that is
// gpu_view's +0x1000, not this.) Pick the first whose first and last bytes of
// [phys, phys+size) can be read. A vertex buffer running past the A view's
// mapped pages used to fall back to view + phys - 4 KB: the Rare logo read
// from 4 KB early and drew as a flat sliver.
bool readable_seh(uint32_t a, uint32_t b) {
  GE_GUARD_BEGIN
    volatile uint8_t x = gmem()[a];
    volatile uint8_t y = gmem()[b];
    (void)x; (void)y;
  GE_GUARD_FAULT
    return false;
  GE_GUARD_END
  return true;
}

uint32_t cpu_view_of_physical(uint32_t phys, uint32_t size) {
  if (!phys) return 0;
  const uint32_t last = size ? size - 1 : 0;
  // The 0xE0000000 view itself starts 4 KB into physical memory where the host
  // maps it at that offset (Linux, macOS; ge_guest_memory.h): phys sits 4 KB earlier there.
  const uint32_t e_shift = 0x1000u - ge::E0HostOffset();
  const uint32_t e_view = phys >= e_shift ? 0xE0000000u + phys - e_shift : 0xA0000000u + phys;
  for (uint32_t base : {0xA0000000u + phys, e_view, 0xC0000000u + phys})
    if (readable_seh(base, base + last)) return base;
  return 0;
}

// --- guest textures -----------------------------------------------------------
//
// A texture's 24-byte fetch constant sits at +28 in its D3D object (the same
// bytes SetTexture copies into the device). Decoded fields (Xenos layout):
//   d0: bits 10-18 clamp x/y/z, 22-30 pitch / 32 texels, 31 tiled
//   d1: bits 0-5 format, 6-7 endian, 12-31 base address / 4 KB (physical)
//   d2: (2D) bits 0-12 width-1, 13-25 height-1
//   d3: bits 1-12 swizzle (3 bits per component: 0-3 = x,y,z,w, 4 = 0, 5 = 1),
//       19-20 mag filter, 21-22 min filter
//   d5: bits 9-10 dimension (1 = 2D)
// Only the base level of 2D textures is uploaded for now (no mips), converted to
// RGBA8 on the CPU with the swizzle applied, since the translated shaders
// leave the fetch-constant swizzle to the hardware.

// Decodes a whole 2D level into RGBA8 (with the swizzle); false on a fault.
bool decode_texture_seh(uint32_t addr, uint32_t fmt, uint32_t endian, bool tiled, uint32_t width, uint32_t height,
                        uint32_t pitch, uint32_t swizzle, uint8_t* out, uint32_t row_bytes, uint32_t ox = 0,
                        uint32_t oy = 0) {
  bool ok = false;
  GE_GUARD_BEGIN
    ok = decode_level(gmem() + addr, SIZE_MAX, fmt, endian, tiled, width, height, pitch, swizzle, out, row_bytes, ox, oy);
  GE_GUARD_FAULT
    return false;
  GE_GUARD_END
  return ok;
}

// Debug: decoded RGBA texture -> <exe>\native_textures\<object>_f<fmt>_<w>x<h>.bmp.
void dump_texture(uint32_t tex, uint32_t fmt, uint32_t width, uint32_t height, const uint8_t* rgba, uint32_t row_bytes) {
  const std::wstring dir = exe_dir() + L"\\native_textures";
  CreateDirectoryW(dir.c_str(), nullptr);
  wchar_t name[96];
  swprintf(name, 96, L"\\%08X_f%u_%ux%u.bmp", tex, fmt, width, height);
  FILE* f = _wfopen((dir + name).c_str(), L"wb");
  if (!f) return;
  const uint32_t image = width * height * 4;
  uint8_t h[54] = {'B', 'M'};
  auto put = [&](int at, uint32_t v) { std::memcpy(h + at, &v, 4); };
  put(2, 54 + image); put(10, 54); put(14, 40); put(18, width); put(22, uint32_t(-int32_t(height)));
  h[26] = 1; h[28] = 32; put(34, image);
  std::fwrite(h, 1, 54, f);
  std::vector<uint8_t> row(width * 4);
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* src = rgba + size_t(y) * row_bytes;
    for (uint32_t x = 0; x < width; ++x) {
      row[x * 4 + 0] = src[x * 4 + 2]; row[x * 4 + 1] = src[x * 4 + 1];
      row[x * 4 + 2] = src[x * 4 + 0]; row[x * 4 + 3] = src[x * 4 + 3];
    }
    std::fwrite(row.data(), 1, row.size(), f);
  }
  std::fclose(f);
}

// Untiles one level of DXT blocks into rows of `row_pitch` bytes, swapping
// each 16-bit word (DXT data is 8in16): the result is a little-endian BCn level.
bool untile_blocks_seh(uint32_t addr, uint32_t endian, bool tiled, uint32_t bw, uint32_t bh, uint32_t pitch_blocks,
                       uint32_t bpb, uint8_t* out, uint32_t row_pitch, uint32_t ox = 0, uint32_t oy = 0) {
  bool ok = false;
  GE_GUARD_BEGIN
    ok = untile_level(gmem() + addr, SIZE_MAX, endian, tiled, bw, bh, pitch_blocks, bpb, out, row_pitch, ox, oy);
  GE_GUARD_FAULT
    return false;
  GE_GUARD_END
  return ok;
}

// A guest texture made ready in ordinary memory, on the game thread or on the
// texture worker: its levels laid out with the row pitch the upload footprint
// needs (256-byte aligned), so committing it is a copy.
struct PreparedTexture {
  bool ok = false;
  RenderFormat format = RenderFormat::R8G8B8A8_UNORM;
  uint32_t width = 0, height = 0;
  uint32_t block_bytes = 4, block = 1;  // footprint row width (texels) = row_pitch / block_bytes * block
  struct Level {
    uint32_t w, h, rows, row_pitch;
    size_t offset;
  };
  std::vector<Level> levels;
  std::vector<uint8_t> data;
  uint32_t own_width = 0, own_height = 0;  // of the game's texture, when this is a picture for it
  uint64_t key = 0;  // of the game's own base level: which texture this is (ge_texture_packs.h)
};

// DXT1/3/5 textures go to the GPU compressed (BC1/2/3), with the game's own mip
// chain: level 0 at the base address, levels 1.. one after another from the mip
// address, each padded to 32x32-block tiles and 4 KB. From the first level
// with a side of 16 texels or less they're packed together into one tile (the
// mip tail), each at its own offset, as the classic renderer reads them. They
// used to be left out, so small textures had no mips at all: the PP7's 64x32
// texture sampled only its sharp top level on the slide's edge-on bevel and
// drew a bright dotted line (issue #17). Sizes that aren't powers of two (the
// PP7's 24x64 and 64x24 parts) store their mips as levels of the size rounded
// up to powers of two, as the SDK's GetGuestTextureLayout reads them; they used
// to go to the RGBA path, whose box-filtered mips differ from the game's and
// broke the slide's thin side line into dashes. The plain swizzle and a base
// level of whole blocks only; returns false to leave the texture to the RGBA path.
bool prepare_bc(const uint32_t* f, uint32_t addr, uint32_t tex, PreparedTexture& p) {
  constexpr uint32_t swizzle_identity = 0x688;
  const uint32_t fmt = f[1] & 0x3F, endian = (f[1] >> 6) & 3;
  const bool tiled = (f[0] >> 31) & 1;
  const uint32_t width = (f[2] & 0x1FFF) + 1, height = ((f[2] >> 13) & 0x1FFF) + 1;
  const uint32_t pitch = ((f[0] >> 22) & 0x1FF) * 32, swizzle = (f[3] >> 1) & 0xFFF;
  if ((fmt != 18 && fmt != 19 && fmt != 20) || swizzle != swizzle_identity || !REXCVAR_GET(gpu_native_bc_textures))
    return false;
  if (width % 4 || height % 4) return false;  // the host's BCn base level is whole blocks
  const bool pow2 = (width & (width - 1)) == 0 && (height & (height - 1)) == 0;
  if (!pow2 && !tiled) return false;  // (linear mips: the RGBA path's rebuilt chain, as before)
  const uint32_t bpb = fmt == 18 ? 8 : 16;
  p.format = fmt == 18 ? RenderFormat::BC1_UNORM : fmt == 19 ? RenderFormat::BC2_UNORM : RenderFormat::BC3_UNORM;
  p.width = width; p.height = height; p.block_bytes = bpb; p.block = 4;
  const uint32_t mip_phys = f[5] & 0xFFFFF000u, guest_last = (f[4] >> 6) & 0xF;
  const auto log2_ceil = [](uint32_t v) { uint32_t l = 0; while ((1u << l) < v) ++l; return l; };
  const auto blocks = [](uint32_t texels) { return std::max(1u, (texels + 3) / 4); };
  // Mips are stored (pitch, tiles, size) as levels of the base size rounded up to powers of two.
  const uint32_t pow2_w = 1u << log2_ceil(width), pow2_h = 1u << log2_ceil(height);
  // The packed mip tail: from the first level whose shorter side is 16 texels or
  // less, the remaining levels share one 32x32-block tile at the address that
  // level would have, each at its own offset (the SDK's GetPackedMipOffset).
  const bool packed_mips = (f[5] >> 11) & 1;
  const uint32_t min_log = std::min(log2_ceil(width), log2_ceil(height));
  const uint32_t packed_level = packed_mips ? (min_log > 4 ? min_log - 4 : 0) : 32;
  uint32_t levels = 1;
  if (tiled && mip_phys)
    while (levels <= guest_last && std::max(width >> levels, height >> levels) >= 1) ++levels;
  const uint32_t mip_addr = levels > 1 ? (mip_phys >= 0xE0000000u ? gpu_view(mip_phys) : cpu_view_of_physical(mip_phys & 0x1FFFFFFFu, 4096))
                                       : 0;
  if (levels > 1 && !mip_addr) levels = 1;
  // Block offset of level l inside the packed tail.
  const auto packed_offset = [&](uint32_t l, uint32_t& bx, uint32_t& by) {
    const uint32_t lw = log2_ceil(width), lh = log2_ceil(height);
    const uint32_t base = min_log > 4 ? min_log - 4 : 0, pm = l - base;
    uint32_t x = 0, y = 0;
    if (pm < 3) {
      if (lw > lh) y = 16 >> pm; else x = 16 >> pm;
    } else {
      if (lw > lh) x = (1u << (lw - base)) >> (pm - 2); else y = (1u << (lh - base)) >> (pm - 2);
    }
    bx = x / 4;
    by = y / 4;
  };
  size_t total = 0;
  for (uint32_t l = 0; l < levels; ++l) {
    const uint32_t w = std::max(1u, width >> l), h = std::max(1u, height >> l), bw = blocks(w), bh = blocks(h);
    const uint32_t row_pitch = (bw * bpb + 255) & ~255u;
    p.levels.push_back({w, h, bh, row_pitch, total});
    total += size_t(row_pitch) * bh;
  }
  p.data.resize(total);
  uint32_t level_addr = addr;
  for (uint32_t l = 0; l < levels; ++l) {
    const PreparedTexture::Level& lv = p.levels[l];
    const uint32_t bw = blocks(lv.w), bh = lv.rows;
    const uint32_t stored_bw = blocks(pow2_w >> l), stored_bh = blocks(pow2_h >> l);
    const bool in_tail = l >= 1 && l >= packed_level;
    // A level in the packed tail is addressed within the tail level's tiles.
    const uint32_t tail = std::max(packed_level, 1u);
    uint32_t pitch_blocks = l == 0 ? std::max(pitch / 4, bw) : in_tail ? blocks(pow2_w >> tail) : stored_bw;
    if (l == 1) level_addr = mip_addr;
    uint32_t ox = 0, oy = 0;
    if (l == 0) packed_base_offset(f, width, height, 4, ox, oy);
    else if (in_tail) packed_offset(l, ox, oy);
    if (!untile_blocks_seh(level_addr, endian, tiled, bw, bh, pitch_blocks, bpb, p.data.data() + lv.offset, lv.row_pitch,
                           ox, oy)) {
      if (l == 0) return true;  // handled, failed
      p.levels.resize(l);       // the chain so far is still usable
      break;
    }
    if (l == 0) p.key = texture_key(p.data.data(), lv.rows, size_t(bw) * bpb, lv.row_pitch, width, height);
    if (REXCVAR_GET(gpu_native_dump_textures)) {
      std::vector<uint8_t> rgba(size_t(lv.w) * lv.h * 4);
      if (decode_texture_seh(level_addr, fmt, endian, tiled, lv.w, lv.h, pitch_blocks * 4, swizzle_identity, rgba.data(),
                             lv.w * 4, ox, oy))
        dump_texture(tex + l * 0x10000000u, fmt, lv.w, lv.h, rgba.data(), lv.w * 4);
    }
    if (l >= 1 && !in_tail) {  // next level: this one's 32x32-block tiles, 4 KB aligned (the tail stays put)
      const uint64_t size = uint64_t((stored_bw + 31) & ~31u) * ((stored_bh + 31) & ~31u) * bpb;
      level_addr += uint32_t((size + 4095) & ~4095ull);
    }
  }
  p.ok = true;
  if (REXCVAR_GET(gpu_native_log_creation))
    REXKRNL_INFO("GENATIVE texture {:08X}: BC{} {}x{} {} levels (mips at {:08X})", tex, fmt - 17, width, height,
                 p.levels.size(), mip_phys);
  return true;
}

// Everything else is decoded to RGBA8; mip levels the guest texture has (fetch
// dword 4 bits 6-9 = last level) are rebuilt from level 0 with a box filter.
void fill_rgba_levels(PreparedTexture& p, std::vector<uint8_t> prev, uint32_t width, uint32_t height, uint32_t levels);

void prepare_rgba(const uint32_t* f, uint32_t addr, uint32_t tex, PreparedTexture& p) {
  const uint32_t fmt = f[1] & 0x3F, endian = (f[1] >> 6) & 3;
  const bool tiled = (f[0] >> 31) & 1;
  const uint32_t width = (f[2] & 0x1FFF) + 1, height = ((f[2] >> 13) & 0x1FFF) + 1;
  const uint32_t pitch = ((f[0] >> 22) & 0x1FF) * 32, swizzle = (f[3] >> 1) & 0xFFF;
  uint32_t levels = 1;
  const uint32_t guest_last = REXCVAR_GET(gpu_native_all_mips) ? 15 : (f[4] >> 6) & 0xF;
  while (levels <= guest_last && std::max(width, height) >> levels) ++levels;
  std::vector<uint8_t> prev(size_t(width) * height * 4);
  TexFormat tf{};
  tex_format(fmt, tf);
  uint32_t ox = 0, oy = 0;
  packed_base_offset(f, width, height, std::max(1u, tf.block), ox, oy);
  if (!decode_texture_seh(addr, fmt, endian, tiled, width, height, std::max(pitch, width), swizzle, prev.data(), width * 4,
                          ox, oy))
    return;
  if (REXCVAR_GET(gpu_native_log_creation))
    REXKRNL_INFO("GENATIVE texture {:08X}: d0 {:08X} d3 {:08X} fmt {} {}x{} pitch {} tiled {} endian {} swizzle {:03X} d4 {:08X} d5 {:08X} "
                 "levels {}", tex, f[0], f[3], fmt, width, height, pitch, tiled, endian, swizzle, f[4], f[5], levels);
  if (REXCVAR_GET(gpu_native_dump_textures)) dump_texture(tex, fmt, width, height, prev.data(), width * 4);
  p.key = texture_key(prev.data(), height, size_t(width) * 4, size_t(width) * 4, width, height);
  fill_rgba_levels(p, std::move(prev), width, height, levels);
}

// `prev`: the base level, RGBA8 rows of width * 4 bytes. Fills `p` with it and
// `levels - 1` box-filtered mips.
void fill_rgba_levels(PreparedTexture& p, std::vector<uint8_t> prev, uint32_t width, uint32_t height, uint32_t levels) {
  std::vector<uint8_t> cur;
  p.format = RenderFormat::R8G8B8A8_UNORM;
  p.width = width; p.height = height; p.block_bytes = 4; p.block = 1;
  size_t total = 0;
  for (uint32_t l = 0, w = width, h = height; l < levels; ++l, w = std::max(1u, w / 2), h = std::max(1u, h / 2)) {
    const uint32_t row_pitch = (w * 4 + 255) & ~255u;
    p.levels.push_back({w, h, h, row_pitch, total});
    total += size_t(row_pitch) * h;
  }
  p.data.resize(total);
  uint32_t w = width, h = height;
  for (uint32_t l = 0; l < levels; ++l) {
    const PreparedTexture::Level& lv = p.levels[l];
    if (l) {  // box-filter the previous level
      cur.resize(size_t(lv.w) * lv.h * 4);
      const size_t sp = size_t(w) * 4;
      for (uint32_t y = 0; y < lv.h; ++y) {
        const uint8_t* r0 = prev.data() + std::min(y * 2, h - 1) * sp;
        const uint8_t* r1 = prev.data() + std::min(y * 2 + 1, h - 1) * sp;
        uint8_t* d = cur.data() + size_t(y) * lv.w * 4;
        for (uint32_t x = 0; x < lv.w; ++x) {
          const uint32_t a = std::min(x * 2, w - 1) * 4, b = std::min(x * 2 + 1, w - 1) * 4;
          for (int c = 0; c < 4; ++c) d[x * 4 + c] = uint8_t((r0[a + c] + r0[b + c] + r1[a + c] + r1[b + c] + 2) >> 2);
        }
      }
      prev.swap(cur);
      w = lv.w; h = lv.h;
    }
    for (uint32_t y = 0; y < lv.h; ++y)
      std::memcpy(p.data.data() + lv.offset + size_t(y) * lv.row_pitch, prev.data() + size_t(y) * lv.w * 4, size_t(lv.w) * 4);
  }
  p.ok = true;
}

// Replacement pictures (textures\<name>.png beside the exe or in resources\,
// exactly the original size), as the Xenos texture cache swaps them: a few
// tiled DXT1 menu textures recognised by size, mip count and the XXH3 of their
// base level. The Xenos path rewrites guest memory with DXT1; here the PNG is
// uploaded directly as RGBA with box-filtered mips.
struct Replacement {
  uint64_t hash;
  uint32_t width, height, max_level;
  const char* name;
};
constexpr Replacement kReplacements[] = {
    {0x36A2FEDF41BB63E8ull, 1124, 714, 9, "folder_cover"},
    {0xECEC23D24447D8BAull, 512, 512, 9, "page_crest"},
    {0xA3EEE5B70378A508ull, 512, 512, 9, "page_plain"},
    {0x26B888F8ABAB91B4ull, 32, 64, 0, "paperclip"},
};

// The PNG for `name` (RGBA8), loaded once; empty if missing or the wrong size.
const std::vector<uint8_t>& replacement_image(const char* name, uint32_t w, uint32_t h) {
  static std::mutex mutex;
  static std::unordered_map<std::string, std::vector<uint8_t>> images;
  std::lock_guard<std::mutex> lock(mutex);
  auto it = images.find(name);
  if (it != images.end()) return it->second;
  std::vector<uint8_t>& img = images[name];
  const std::filesystem::path exe = rex::filesystem::GetExecutableFolder();
  for (const auto& path : {exe / "resources" / "textures" / (std::string(name) + ".png"),
                           exe / "textures" / (std::string(name) + ".png")}) {
    std::ifstream file(path, std::ios::binary);
    if (!file) continue;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    int iw = 0, ih = 0;
    std::vector<uint8_t> rgba = rex::ui::DecodeImageRGBA(bytes.data(), bytes.size(), iw, ih);
    if (rgba.empty() || uint32_t(iw) != w || uint32_t(ih) != h) {
      REXKRNL_WARN("GENATIVE texture {} must be a PNG of exactly {}x{} (it is {}x{}), not used", name, w, h, iw, ih);
      break;
    }
    img = std::move(rgba);
    REXKRNL_INFO("GENATIVE replacement texture {} loaded ({}x{})", name, w, h);
    break;
  }
  return img;
}

bool hash_bytes_seh(uint32_t addr, uint32_t bytes, uint64_t* out);

bool prepare_replacement(const uint32_t* f, uint32_t addr, PreparedTexture& p) {
  const uint32_t fmt = f[1] & 0x3F, max_level = (f[4] >> 6) & 0xF;
  const bool tiled = (f[0] >> 31) & 1;
  const uint32_t width = (f[2] & 0x1FFF) + 1, height = ((f[2] >> 13) & 0x1FFF) + 1;
  if (fmt != 18 || !tiled) return false;  // k_DXT1
  const Replacement* match = nullptr;
  uint64_t hash = 0;
  for (const Replacement& r : kReplacements) {
    if (r.width != width || r.height != height || r.max_level != max_level) continue;
    if (!hash) {
      // The base level as the Xenos cache hashes it: whole 32x32-block tiles.
      const uint32_t pitch = std::max(((f[0] >> 22) & 0x1FF) * 32, width);
      const uint32_t bytes = ((pitch / 4 + 31) & ~31u) * (((height + 3) / 4 + 31) & ~31u) * 8;
      if (!hash_bytes_seh(addr, bytes, &hash)) return false;
      if (REXCVAR_GET(gpu_native_log_creation))
        REXKRNL_INFO("GENATIVE replacement candidate {}x{} hash {:016X}", width, height, hash);
    }
    if (r.hash == hash) match = &r;
  }
  if (!match) return false;
  std::vector<uint8_t> img = replacement_image(match->name, width, height);
  if (img.empty()) return false;
  uint32_t levels = 1;
  while (levels <= max_level && std::max(width, height) >> levels) ++levels;
  fill_rgba_levels(p, std::move(img), width, height, levels);
  return true;
}

// Thread-safe: reads guest memory only (under SEH) and fills `p`.
void prepare_texture(const uint32_t* f, uint32_t addr, uint32_t tex, PreparedTexture& p) {
  if (prepare_replacement(f, addr, p)) {
    PreparedTexture own;  // a pack can cover the port's own pictures too: known by the game's
    if (!prepare_bc(f, addr, tex, own)) prepare_rgba(f, addr, tex, own);
    p.key = own.key;
    p.own_width = own.width;
    p.own_height = own.height;
    return;
  }
  if (!prepare_bc(f, addr, tex, p)) prepare_rgba(f, addr, tex, p);
}

// Game thread, at the start of a draw (may flush the upload ring): creates the
// host texture and records the copies of its levels.
// Descriptor slots: a slot freed by a re-uploaded texture is reused only once
// no frame in flight can still read it.
uint32_t texture_slot_limit() {
  return uint32_t(std::clamp(REXCVAR_GET(gpu_native_texture_slots), 256, int32_t(kTextureSlots)));
}

uint32_t texture_slots_left() {
  const uint32_t limit = texture_slot_limit();
  return uint32_t(g.free_slots.size()) + (g.next_slot < limit ? limit - g.next_slot : 0);
}

// 0 = none left. Slot 0 is the shared white picture: it must never be written.
uint32_t alloc_texture_slot() {
  if (!g.free_slots.empty()) {
    const uint32_t slot = g.free_slots.back();
    g.free_slots.pop_back();
    return slot;
  }
  return g.next_slot < texture_slot_limit() ? g.next_slot++ : 0;
}

void set_texture_slot(uint32_t slot, RenderTexture* texture) {
  if (slot) g.textures->setTexture(slot, texture, RenderTextureLayout::SHADER_READ);
}

// At the start of a frame: when the slots run low, the level's textures that
// were not drawn with for longest go (they upload again when they are next
// needed). Their slots come back once the frames in flight are done, and the
// last second's are never touched (Frame Smoothing draws the last frame again).
void free_unused_textures() {
  const uint32_t limit = texture_slot_limit(), low = limit / 8;
  if (texture_slots_left() >= low + kReservedSlots || g.frames < g.slots_checked_frame + 30) return;
  g.slots_checked_frame = g.frames;
  std::vector<std::pair<uint64_t, uint64_t>> old;  // last use, key
  for (const auto& [key, t] : g.textures_by_fetch)
    if (t.texture && t.used_frame + 60 < g.frames) old.push_back({t.used_frame, key});
  const size_t n = std::min<size_t>(old.size(), limit / 4);
  std::partial_sort(old.begin(), old.begin() + n, old.end());
  for (size_t i = 0; i < n; ++i) {
    const auto it = g.textures_by_fetch.find(old[i].second);
    g.retired_textures.push_back({g.frames, std::move(it->second.texture), it->second.slot});
    g.textures_by_fetch.erase(it);
  }
  if (n)
    REXKRNL_INFO("GENATIVE texture slots low ({} of {} left): {} unused textures released, {} kept", texture_slots_left(),
                 limit, n, g.textures_by_fetch.size());
}

uint32_t commit_texture(ResolvedTexture& t, const PreparedTexture& p) {
  if (!p.ok || p.levels.empty()) { t.slot = UINT32_MAX; return 0; }
  t.key = p.key;
  t.width = p.own_width ? p.own_width : p.width;
  t.height = p.own_height ? p.own_height : p.height;
  t.pack_serial = 0;
  t.art = -2;
  t.slot = alloc_texture_slot();
  if (!t.slot) return 0;  // white until a slot is free: made again then
  uint64_t total = 0;
  for (const auto& lv : p.levels) total += uint64_t(lv.row_pitch) * lv.rows + 512;
  ensure_room(total);
  t.texture = g.device->createTexture(
      RenderTextureDesc::Texture2D(p.width, p.height, uint32_t(p.levels.size()), p.format));
  g.cmd->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(t.texture.get(), RenderTextureLayout::COPY_DEST));
  for (uint32_t l = 0; l < p.levels.size(); ++l) {
    const auto& lv = p.levels[l];
    const uint64_t bytes = uint64_t(lv.row_pitch) * lv.rows;
    const uint64_t off = upload_alloc(bytes, 512);
    if (off == UINT64_MAX) break;
    std::memcpy(g.upload_ptr + off, p.data.data() + lv.offset, bytes);
    g.cmd->copyTextureRegion(RenderTextureCopyLocation::Subresource(t.texture.get(), l),
                             RenderTextureCopyLocation::PlacedFootprint(g.upload.get(), p.format, lv.w, lv.h, 1,
                                                                        lv.row_pitch / p.block_bytes * p.block, off));
  }
  g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(t.texture.get(), RenderTextureLayout::SHADER_READ));
  set_texture_slot(t.slot, t.texture.get());
  return t.slot;
}

// A button icon: blanked (transparent) while ge_hide_button_icons is set.
uint32_t commit_icon(ResolvedTexture& t, PreparedTexture& p) {
  t.icon_hidden = REXCVAR_GET(ge_hide_button_icons);
  if (t.icon_hidden) std::fill(p.data.begin(), p.data.end(), uint8_t(0));
  return commit_texture(t, p);
}

// Texture worker: prepares textures the game thread had no time for this
// frame (gpu_native_async_textures); the game thread commits them later.
struct TextureJob {
  uint32_t f[6] = {}, addr = 0, tex = 0;
  PreparedTexture result;
  std::atomic<bool> done{false};
};

struct TextureWorker {
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<std::shared_ptr<TextureJob>> queue;
  bool started = false;

  void push(std::shared_ptr<TextureJob> job) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      queue.push_back(std::move(job));
      if (!started) {
        started = true;
        std::thread([this] { run(); }).detach();
      }
    }
    cv.notify_one();
  }

  void run() {
    for (;;) {
      std::shared_ptr<TextureJob> job;
      {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [this] { return !queue.empty(); });
        job = std::move(queue.front());
        queue.pop_front();
      }
      prepare_texture(job->f, job->addr, job->tex, job->result);
      job->done.store(true, std::memory_order_release);
    }
  }
};
TextureWorker g_texture_worker;

// Host texture slot for a guest texture object (0 = white when unsupported or
// still being prepared). may_commit: the caller is at the start of a draw,
// where new textures may be created (their uploads can flush the ring).
bool hash_bytes_seh(uint32_t addr, uint32_t bytes, uint64_t* out);

void copy_pending_depth(uint32_t dest, ResolvedTexture& r);
void depth_will_change();

// `own`: set to the cached texture when the slot is that of one of the game's own textures.
uint32_t game_texture_slot(uint32_t tex, bool may_commit, ResolvedTexture** own) {
  if (!tex) return 0;
  const auto r = g.resolved.find(tex);
  if (r != g.resolved.end()) {
    if (g.fade.shown && tex == g.fade.color_dest) return g.fade.slot;
    if (r->second.depth_pending && may_commit) {
      r->second.depth_used_frame = g.frames + 1;
      copy_pending_depth(tex, r->second);
    }
    // (Frame Smoothing: a draw reading a picture resolved in an earlier frame - feedback.)
    if (may_commit && g_interp.on && r->second.written_frame && r->second.written_frame != g.frames + 1) {
      g_interp.feedback_frame = g.frames + 1;
      static int logged = 0;
      if (logged < 3) {
        ++logged;
        REXKRNL_INFO("GENATIVE frame smoothing: frame {} draw {} samples {:08X} resolved in frame {}", g.frames + 1,
                     g.draws, tex, r->second.written_frame);
      }
    }
    return r->second.slot;
  }
  uint32_t f[6];
  for (int i = 0; i < 6; ++i) f[i] = g32(tex + 28 + i * 4);
  // An 8888 texture over a depth resolve's memory, of the same size: the
  // stencil as the game reads it (fade pass), from the depth resolve.
  if ((f[1] & 0x3F) == 6 && !g.stencil_alias.empty()) {
    const auto a = g.stencil_alias.find(f[1] & 0xFFFFF000u);
    if (a != g.stencil_alias.end() && g32(a->second + 28 + 8) == f[2]) {
      const auto d = g.resolved.find(a->second);
      if (d != g.resolved.end() && d->second.stencil) {
        if (d->second.depth_pending && may_commit) {
          d->second.depth_used_frame = g.frames + 1;
          copy_pending_depth(a->second, d->second);
        }
        return d->second.stencil_slot;
      }
    }
  }
  const uint64_t key = fnv1a(reinterpret_cast<const uint8_t*>(f), sizeof(f));
  ResolvedTexture& t = g.textures_by_fetch[key];
  *own = &t;
  if (may_commit) t.used_frame = g.frames + 1;
  // No slot free (free_unused_textures makes room): white for now, and the
  // texture is made in a later frame.
  if (may_commit && !t.texture && t.slot != UINT32_MAX && texture_slots_left() <= kReservedSlots) return 0;
  if (t.job) {  // on the worker
    if (!may_commit || !t.job->done.load(std::memory_order_acquire)) return 0;
    const std::shared_ptr<TextureJob> job = std::move(t.job);
    return commit_texture(t, job->result);
  }
  if (t.texture && t.dynamic && may_commit && t.checked_frame != g.frames + 1) {
    t.checked_frame = g.frames + 1;
    uint64_t h = 0;
    if (hash_bytes_seh(t.addr, t.span, &h) && h != t.content) {
      // Rewritten by the game: upload again (the old copy and its slot stay
      // until the frames in flight are done with them).
      g.retired_textures.push_back({g.frames, std::move(t.texture), t.slot});
      t.content = h;
      PreparedTexture p;
      prepare_texture(f, t.addr, tex, p);
      return commit_texture(t, p);
    }
  }
  if (t.texture && t.icon && may_commit && REXCVAR_GET(ge_hide_button_icons) != t.icon_hidden) {
    g.retired_textures.push_back({g.frames, std::move(t.texture), t.slot});
    PreparedTexture p;
    prepare_texture(f, t.addr, tex, p);
    return commit_icon(t, p);
  }
  if (t.texture || t.slot == UINT32_MAX || !may_commit) return t.texture ? t.slot : 0;
  struct Timer {
    double t0 = now_ms();
    ~Timer() { g.tex_ms += now_ms() - t0; ++g.tex_n; }
  } timer;
  const uint32_t fmt = f[1] & 0x3F, dim = (f[5] >> 9) & 3;
  const bool tiled = (f[0] >> 31) & 1;
  const uint32_t width = (f[2] & 0x1FFF) + 1, height = ((f[2] >> 13) & 0x1FFF) + 1;
  const uint32_t pitch = ((f[0] >> 22) & 0x1FF) * 32;
  const uint32_t phys = f[1] & 0xFFFFF000u;
  TexFormat tf;
  if (dim != 1 || !tex_format(fmt, tf) || width > 4096 || height > 4096) {
    t.slot = UINT32_MAX;
    static uint64_t logged = 0;
    if (fmt < 64 && !(logged & (1ull << fmt))) {
      logged |= 1ull << fmt;
      REXKRNL_WARN("GENATIVE texture format {} dim {} {}x{} not uploaded yet", fmt, dim, width, height);
    }
    return 0;
  }
  const uint32_t bh = (height + tf.block - 1) / tf.block, pitch_blocks = std::max<uint32_t>(pitch, width) / tf.block;
  const uint32_t span = tiled ? ((pitch_blocks + 31) & ~31u) * ((bh + 31) & ~31u) * tf.bpb : pitch_blocks * bh * tf.bpb;
  // Base addresses stored in the 0xE0000000 range (CAFF-loaded textures) are
  // read 4 KB on, like shader microcode (tested: the title logo only decodes
  // there); true physical addresses go through the mapped alias.
  const uint32_t addr = phys >= 0xE0000000u ? gpu_view(phys) : cpu_view_of_physical(phys & 0x1FFFFFFFu, span);
  if (!addr) { t.slot = UINT32_MAX; return 0; }
  t.dynamic = phys < 0xE0000000u;
  t.addr = addr;
  t.span = span;
  if (fmt == 6 && tiled && width == 64 && height == 64) {  // k_8_8_8_8
    // XXH3 of the original data of the icons (the hashes the SDK's cache keeps).
    static const uint64_t kIconHashes[] = {0x7F9DFBB82F6FC4ADull, 0x43542A8F53233947ull, 0xDD2A7EFD20DE3A6Aull};
    uint64_t h = 0;
    if (hash_bytes_seh(addr, span, &h)) t.icon = std::find(std::begin(kIconHashes), std::end(kIconHashes), h) != std::end(kIconHashes);
    if (t.icon) {
      PreparedTexture p;
      prepare_texture(f, addr, tex, p);
      return commit_icon(t, p);
    }
  }
  if (t.dynamic) {
    hash_bytes_seh(addr, span, &t.content);
    t.checked_frame = g.frames + 1;
  } else if (!REXCVAR_GET(gpu_native_stage_textures)) {
    hash_bytes_seh(addr, span, &t.content);  // (test: kept to count stale ones in begin_frame)
  }
  // In level, a burst of new textures (new objects coming into view) used to
  // cost a 25 ms frame: past ~1 ms of texture work in a frame they go to the
  // worker, and the draws using them wait a frame or two. Frames that ask for
  // many at once are level loads, which are long anyway: those stay here, so
  // a level doesn't open with missing textures.
  // The front end (stage 90) loads in the frame, as the Xenos path does: on
  // the worker, the main menu's first frame or two drew without its pages and
  // photo, showing the bare green folder for a moment.
  // A level's opening, its first second of play and a closing scene load in the frame
  // too: at each cut of the camera, and when play began, things popped in some frames
  // late (2026-12-31). A longer frame doesn't show at a cut.
  ++g.tex_requests;
  if (REXCVAR_GET(gpu_native_async_textures) && g32(0x82423E00u) != 90u &&
      g.play_frames >= uint32_t(std::max(REXCVAR_GET(gpu_native_level_start_frames), 0)) &&
      g.tex_ms + (now_ms() - timer.t0) > 1.0 && g.tex_requests <= 24) {
    auto job = std::make_shared<TextureJob>();
    std::memcpy(job->f, f, sizeof(f));
    job->addr = addr;
    job->tex = tex;
    t.job = job;
    g_texture_worker.push(std::move(job));
    return 0;
  }
  const double t_dec = now_ms();
  PreparedTexture p;
  prepare_texture(f, addr, tex, p);
  g.tex_decode_ms += now_ms() - t_dec;
  return commit_texture(t, p);
}

// ---- texture packs (ge_texture_packs.h) ----
// A pack's picture is drawn in place of the game's texture once it is ready: read,
// compressed and given its mips on threads of its own, then uploaded, a few a frame.
// Until then the game's own texture is drawn.
struct PackJob {
  ge::texpack::File file;
  ge::texpack::Picture picture;
  std::string problem;
  bool ok = false;
  std::atomic<bool> done{false};
};
struct PackPicture {
  ResolvedTexture t;
  std::shared_ptr<PackJob> job;
  const ge::texpack::File* file = nullptr;  // in its pack, which g_packs.slots keeps
  bool failed = false;
  uint64_t bytes = 0, used_frame = 0;
  uint32_t width = 0, height = 0;
};
struct PackWorkers {
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<std::shared_ptr<PackJob>> queue[2];  // shown now; the other of Graphics 1 and 2
  bool started = false;
  void push(std::shared_ptr<PackJob> job, bool shown) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      queue[shown ? 0 : 1].push_back(std::move(job));
      if (!started) {
        started = true;
        const unsigned n = std::clamp(std::thread::hardware_concurrency() / 3, 1u, 4u);
        for (unsigned i = 0; i < n; ++i) std::thread([this] { run(); }).detach();
      }
    }
    cv.notify_one();
  }
  void clear() {
    std::lock_guard<std::mutex> lock(mutex);
    queue[0].clear();
    queue[1].clear();
  }
  void run() {
    for (;;) {
      std::shared_ptr<PackJob> job;
      {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [this] { return !queue[0].empty() || !queue[1].empty(); });
        auto& q = queue[0].empty() ? queue[1] : queue[0];
        job = std::move(q.front());
        q.pop_front();
      }
      job->ok = ge::texpack::Load(job->file, job->picture, job->problem);
      job->done.store(true, std::memory_order_release);
    }
  }
};
PackWorkers& pack_workers() {
  static PackWorkers* w = new PackWorkers;  // its threads outlive everything
  return *w;
}
struct Packs {
  std::shared_ptr<const ge::texpack::Slots> slots;
  uint32_t serial = 1;  // new when a looked-up PackPicture may be gone
  int shown = 0;        // Graphics 1 (0) or 2 (1): what Toggle Graphics is on
  std::map<std::pair<uint32_t, uint64_t>, PackPicture> pictures;  // pack id, texture
  uint64_t bytes = 0, frame_bytes = 0, checked_frame = 0;
  uint32_t loaded = 0, reported = 0;
  bool any = false;
} g_packs;

void drop_pack_picture(PackPicture& p) {
  if (p.t.texture) g.retired_textures.push_back({g.frames, std::move(p.t.texture), p.t.slot});
  g_packs.bytes -= p.bytes;
}

// Once a frame: the choices as they are now, and what has not been seen for longest
// goes when the pictures take more memory than they may.
void packs_begin_frame() {
  Packs& k = g_packs;
  k.frame_bytes = 0;
  auto now = ge::texpack::Current();
  if (now != k.slots) {
    pack_workers().clear();
    const auto kept = [&](uint32_t id) {
      return (now->slot[0].pack && now->slot[0].pack->id == id) || (now->slot[1].pack && now->slot[1].pack->id == id);
    };
    for (auto it = k.pictures.begin(); it != k.pictures.end();) {
      // (One still waiting is asked for again when it is next drawn.)
      if (kept(it->first.first) && it->second.t.texture) {
        ++it;
      } else {
        drop_pack_picture(it->second);
        it = k.pictures.erase(it);
      }
    }
    k.slots = std::move(now);
    k.any = k.slots->slot[0].pack || k.slots->slot[1].pack;
    ++k.serial;
  }
  if (!k.any) return;
  if (k.loaded != k.reported && g.frames % 300 == 0) {
    k.reported = k.loaded;
    REXKRNL_INFO("GETEX {} pictures drawn so far, {} MB of them kept", k.loaded, k.bytes >> 20);
  }
  const uint64_t limit = uint64_t(std::clamp(REXCVAR_GET(ge_texture_pack_memory), 128, 16384)) << 20;
  if (k.bytes <= limit || g.frames < k.checked_frame + 60) return;
  k.checked_frame = g.frames;
  std::vector<std::pair<uint64_t, std::pair<uint32_t, uint64_t>>> old;
  for (const auto& [id, p] : k.pictures)
    if (p.t.texture && p.used_frame + 120 < g.frames) old.push_back({p.used_frame, id});
  std::sort(old.begin(), old.end());
  size_t n = 0;
  for (; n < old.size() && k.bytes > limit * 3 / 4; ++n) {
    const auto it = k.pictures.find(old[n].second);
    drop_pack_picture(it->second);
    k.pictures.erase(it);
  }
  if (n) {
    ++k.serial;
    REXKRNL_INFO("GETEX {} pictures not drawn lately released, {} MB kept", n, k.bytes >> 20);
  }
}

// The last texture_slot(): -1 the game's own texture, else a pack's picture this many
// times (as a power of two) the size of the game's.
int g_pack_scale = -1;

uint32_t pack_slot(ResolvedTexture& t, uint32_t own_slot, bool may_commit) {
  Packs& k = g_packs;
  if (t.pack_serial != k.serial) {
    t.pack_serial = k.serial;
    for (int i = 0; i < 2; ++i) {
      t.pack[i] = nullptr;
      const auto& pack = k.slots->slot[i].pack;
      if (!pack || !t.key) continue;
      const auto it = pack->pictures.find(t.key);
      if (it == pack->pictures.end()) continue;
      t.pack[i] = &k.pictures[{pack->id, t.key}];
      t.pack[i]->file = &it->second;
    }
  }
  if (may_commit) {
    // The other one's picture too, so that Toggle Graphics switches at once.
    for (const int i : {k.shown, 1 - k.shown}) {
      PackPicture* p = t.pack[i];
      if (!p || p->failed) continue;
      p->used_frame = g.frames + 1;
      if (p->t.texture) continue;
      if (!p->job) {
        p->job = std::make_shared<PackJob>();
        p->job->file = *p->file;
        pack_workers().push(p->job, i == k.shown);
        continue;
      }
      if (!p->job->done.load(std::memory_order_acquire)) continue;
      const uint64_t bytes = p->job->picture.data.size();
      if (!p->job->ok || bytes > kSlotUpload / 2) {
        const std::u8string name = p->file->path.filename().u8string();
        REXKRNL_WARN("GETEX \"{}\" is not used: {}", std::string(name.begin(), name.end()),
                     p->job->ok ? "it is too large" : p->job->problem);
        p->failed = true;
        p->job.reset();
        continue;
      }
      // At most this much a frame, and one picture whatever its size.
      if (k.frame_bytes && k.frame_bytes + bytes > (16ull << 20)) continue;
      if (texture_slots_left() <= kReservedSlots) continue;
      PreparedTexture ready;
      const ge::texpack::Picture& pic = p->job->picture;
      ready.ok = true;
      constexpr RenderFormat kFormats[] = {RenderFormat::R8G8B8A8_UNORM, RenderFormat::BC1_UNORM, RenderFormat::BC2_UNORM,
                                           RenderFormat::BC3_UNORM, RenderFormat::BC7_UNORM};
      ready.format = kFormats[pic.format];
      ready.width = pic.width;
      ready.height = pic.height;
      ready.block_bytes = pic.block_bytes();
      ready.block = pic.block();
      for (const auto& lv : pic.levels) ready.levels.push_back({lv.w, lv.h, lv.rows, lv.row_pitch, lv.offset});
      ready.data = std::move(p->job->picture.data);
      commit_texture(p->t, ready);
      p->job.reset();
      if (!p->t.texture) continue;
      p->bytes = bytes;
      p->width = ready.width;
      p->height = ready.height;
      k.bytes += bytes;
      k.frame_bytes += bytes;
      ++k.loaded;
    }
  }
  const PackPicture* p = t.pack[k.shown];
  if (!p || !p->t.texture) return own_slot;
  const auto log2 = [](uint32_t v) { int n = 0; while (v >>= 1) ++n; return n; };
  g_pack_scale = std::max(0, std::max(log2(p->width) - log2(t.width), log2(p->height) - log2(t.height)));
  return p->t.slot;
}

// A texture's base level as the game's shaders read it.
bool read_base_level(uint32_t tex, const ResolvedTexture& t, std::vector<uint8_t>& rgba, uint32_t& width, uint32_t& height) {
  uint32_t f[6];
  for (int i = 0; i < 6; ++i) f[i] = g32(tex + 28 + i * 4);
  const uint32_t fmt = f[1] & 0x3F;
  width = (f[2] & 0x1FFF) + 1;
  height = ((f[2] >> 13) & 0x1FFF) + 1;
  const uint32_t pitch = std::max(((f[0] >> 22) & 0x1FF) * 32, width);
  TexFormat tf{};
  if (!tex_format(fmt, tf)) return false;
  uint32_t ox = 0, oy = 0;
  packed_base_offset(f, width, height, std::max(1u, tf.block), ox, oy);
  rgba.resize(size_t(width) * height * 4);
  return decode_texture_seh(t.addr, fmt, (f[1] >> 6) & 3, (f[0] >> 31) & 1, width, height, pitch, (f[3] >> 1) & 0xFFF,
                            rgba.data(), width * 4, ox, oy);
}

// Dump Textures.
void dump_for_packs(uint32_t tex, ResolvedTexture& t) {
  const bool classic = gmem()[0x82F0DF11u] != 0;
  if (t.dumped >> classic & 1) return;
  t.dumped |= uint8_t(1u << classic);
  if (!t.key || t.icon_hidden || !ge::texpack::WantDump(t.key, classic)) return;
  std::vector<uint8_t> rgba;
  uint32_t width = 0, height = 0;
  if (read_base_level(tex, t, rgba, width, height))
    ge::texpack::Dump(t.key, classic, g32(0x82423E00u), std::move(rgba), width, height);
}

// The port's own larger pictures for the small N64 textures left in some remastered
// levels (ge_new_art.h). `own_slot` until one is ready, and in every other case.
uint32_t new_art_slot(uint32_t tex, ResolvedTexture& t, uint32_t own_slot, bool may_commit) {
  static auto& made = *new std::map<int, ResolvedTexture>;
  if (t.art == -2) t.art = t.key ? ge::newart::Find(t.key) : -1;
  if (t.art < 0 || gmem()[0x82F0DF11u] || !ge::newart::On() || !ge::newart::Level(g32(0x82423E00u))) return own_slot;
  auto it = made.find(t.art);
  if (it == made.end()) {
    if (!may_commit) return own_slot;
    if (ge::newart::Needs(t.art)) {
      ge::newart::Source s;
      if (!read_base_level(tex, t, s.rgba, s.w, s.h)) {
        t.art = -1;
        return own_slot;
      }
      ge::newart::Give(t.art, std::move(s));
    }
    ge::texpack::Picture pic;
    if (texture_slots_left() <= kReservedSlots || !ge::newart::Take(t.art, pic)) return own_slot;
    PreparedTexture ready;
    ready.ok = true;
    ready.format = pic.format == ge::texpack::Picture::kBc7 ? RenderFormat::BC7_UNORM : RenderFormat::R8G8B8A8_UNORM;
    ready.width = pic.width;
    ready.height = pic.height;
    ready.block_bytes = pic.block_bytes();
    ready.block = pic.block();
    for (const auto& lv : pic.levels) ready.levels.push_back({lv.w, lv.h, lv.rows, lv.row_pitch, lv.offset});
    ready.data = std::move(pic.data);
    it = made.try_emplace(t.art).first;
    commit_texture(it->second, ready);
  }
  if (!it->second.texture) return own_slot;
  const auto log2 = [](uint32_t v) { int n = 0; while (v >>= 1) ++n; return n; };
  g_pack_scale = std::max(0, log2(it->second.width) - log2(t.width));
  return it->second.slot;
}

uint32_t texture_slot(uint32_t tex, bool may_commit = false) {
  g_pack_scale = -1;
  ResolvedTexture* own = nullptr;
  const uint32_t slot = game_texture_slot(tex, may_commit, &own);
  if (!own || !own->texture) return slot;
  if (may_commit && ge::texpack::Dumping()) dump_for_packs(tex, *own);
  if (own->icon_hidden) return slot;
  if (g_packs.any) {
    const uint32_t from_pack = pack_slot(*own, slot, may_commit);
    if (own->pack[g_packs.shown]) return from_pack;  // a pack's picture comes first
  }
  return new_art_slot(tex, *own, slot, may_commit);
}

// Layered textures (fetch dword 1 bit 10; layers - 1 in dword 2 bits 26-31, each
// layer a 2D level on its own 4 KB pages), read by the shaders' 3D fetches from a
// heap of their own. The Cradle helicopter's rotor blades are one: without it
// they sampled a 2D texture there and drew nothing (issue #51). The layers go
// into a 3D texture, base level only. Returns its slot, 0 = white.
uint32_t volume_slot(uint32_t tex, bool may_commit = false) {
  if (!tex) return 0;
  const uint32_t f1 = g32(tex + 28 + 4);
  if (!((f1 >> 10) & 1)) return 0;
  uint32_t f[6];
  for (int i = 0; i < 6; ++i) f[i] = g32(tex + 28 + i * 4);
  if (((f[5] >> 9) & 3) != 1) return 0;
  VolumeTexture& t = g.volumes_by_fetch[fnv1a(reinterpret_cast<const uint8_t*>(f), sizeof(f))];
  if (t.slot == UINT32_MAX) return 0;
  if (t.texture) {
    if (!t.dynamic || !may_commit || t.checked_frame == g.frames + 1) return t.slot;
    t.checked_frame = g.frames + 1;
    uint64_t h = 0;
    if (!hash_bytes_seh(t.addr, t.span, &h) || h == t.content) return t.slot;
    g.retired_textures.push_back({g.frames, std::move(t.texture), t.slot, true});  // rewritten: upload again
    t.slot = 0;
  }
  if (!may_commit) return 0;
  const uint32_t fmt = f[1] & 0x3F, layers = (f[2] >> 26) + 1;
  const bool tiled = (f[0] >> 31) & 1;
  const uint32_t width = (f[2] & 0x1FFF) + 1, height = ((f[2] >> 13) & 0x1FFF) + 1;
  const uint32_t pitch = std::max(((f[0] >> 22) & 0x1FF) * 32, width);
  const uint32_t phys = f[1] & 0xFFFFF000u;
  TexFormat tf;
  t.slot = UINT32_MAX;  // unless the rest works out
  if (!tex_format(fmt, tf) || width > 2048 || height > 2048) return 0;
  const uint32_t pitch_blocks = (pitch + tf.block - 1) / tf.block, rows = (height + tf.block - 1) / tf.block;
  const uint32_t layer_bytes =
      (((pitch_blocks + 31) & ~31u) * ((rows + 31) & ~31u) * tf.bpb + 4095) & ~4095u;
  t.span = layer_bytes * layers;
  t.addr = phys >= 0xE0000000u ? gpu_view(phys) : cpu_view_of_physical(phys & 0x1FFFFFFFu, t.span);
  if (!t.addr) return 0;
  t.dynamic = phys < 0xE0000000u;
  if (t.dynamic) hash_bytes_seh(t.addr, t.span, &t.content);
  t.checked_frame = g.frames + 1;
  uint32_t base[6];
  std::memcpy(base, f, sizeof(f));
  base[4] &= ~(0xFu << 6);  // no mips: a 3D texture's would mix the layers
  std::vector<PreparedTexture> prepared(layers);
  for (uint32_t l = 0; l < layers; ++l) {
    prepare_rgba(base, t.addr + l * layer_bytes, tex + l * 0x10000000u, prepared[l]);
    if (!prepared[l].ok) return 0;
  }
  uint32_t slot = 0;
  if (!g.free_volume_slots.empty()) {
    slot = g.free_volume_slots.back();
    g.free_volume_slots.pop_back();
  } else if (g.next_volume_slot < kVolumeSlots) {
    slot = g.next_volume_slot++;
  }
  if (!slot) return 0;
  const PreparedTexture::Level& lv = prepared[0].levels[0];
  const uint64_t bytes = uint64_t(lv.row_pitch) * lv.rows;
  ensure_room((bytes + 512) * layers);
  t.texture = g.device->createTexture(RenderTextureDesc::Texture3D(width, height, layers, 1, prepared[0].format));
  g.cmd->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(t.texture.get(), RenderTextureLayout::COPY_DEST));
  for (uint32_t l = 0; l < layers; ++l) {
    const uint64_t off = upload_alloc(bytes, 512);
    if (off == UINT64_MAX) break;
    std::memcpy(g.upload_ptr + off, prepared[l].data.data(), bytes);
    g.cmd->copyTextureRegion(RenderTextureCopyLocation::Subresource(t.texture.get()),
                             RenderTextureCopyLocation::PlacedFootprint(g.upload.get(), prepared[l].format, width, height,
                                                                        1, lv.row_pitch / 4, off),
                             0, 0, l);
  }
  g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(t.texture.get(), RenderTextureLayout::SHADER_READ));
  t.slot = slot;
  g.volumes->setTexture(slot, t.texture.get(), RenderTextureLayout::SHADER_READ);
  REXKRNL_INFO("GENATIVE layered texture {:08X}: fmt {} {}x{}x{} -> volume slot {}", tex, fmt, width, height, layers, slot);
  return slot;
}

// True while the texture's data is still being prepared on the worker: draws
// using it wait (the object appears a frame or two later instead of white).
bool texture_pending(uint32_t tex) {
  if (!tex || g.resolved.count(tex)) return false;
  uint32_t f[6];
  for (int i = 0; i < 6; ++i) f[i] = g32(tex + 28 + i * 4);
  const auto it = g.textures_by_fetch.find(fnv1a(reinterpret_cast<const uint8_t*>(f), sizeof(f)));
  return it != g.textures_by_fetch.end() && it->second.job != nullptr;
}

// Sampler slot from the texture's fetch constant (filters, clamp modes, mip
// filter, anisotropy, LOD bias and mip range), as the SDK's Xenos texture
// cache sets its samplers up. Clamp and filter come from the device's copy of
// the fetch constant (device+1152 + sampler*24: SetTexture copies the
// texture's in, and SetSamplerState patches it there), not the texture header.
//   d3: 19-20 mag, 21-22 min, 23-24 mip filter (0 point, 1 linear, 2 base map),
//       25-27 aniso (0 off, n = 2^(n-1):1)
//   d4: 2-5 / 6-9 mip min / max level, 12-21 LOD bias (signed, 1/32 units)
// The Texture Filtering setting (anisotropic_override, -1 = the game's own; the
// Xenos plugin's default 3 = 4x when that cvar isn't loaded) applies as there:
// to linear, mipmapped sampling only.
// `pack_scale`: g_pack_scale. A pack's picture has all its mips. Over a texture without
// any, only those down to the texture's own size are used, so that it stays as sharp.
uint32_t sampler_slot(uint32_t dev, uint32_t sampler, uint32_t tex, int pack_scale = -1) {
  if (!tex) return 0;
  const uint32_t fetch = dev + 1152 + sampler * 24;
  const uint32_t d0 = g32(fetch), d3 = g32(fetch + 12), d4 = g32(fetch + 16), d5 = g32(fetch + 20);
  const uint32_t clamp_x = (d0 >> 10) & 7, clamp_y = (d0 >> 13) & 7, mag = (d3 >> 19) & 3, min = (d3 >> 21) & 3;
  uint32_t mip = (d3 >> 23) & 3, mip_min = (d4 >> 2) & 0xF, mip_max = std::max((d4 >> 6) & 0xF, mip_min);
  if (pack_scale >= 0) {
    const bool own = (d5 >> 12) != 0 && mip != 2 && mip_max > mip_min;
    if (!own) mip = min == 0 ? 0 : 1;
    mip_min = own && mip_min ? std::min(mip_min + uint32_t(pack_scale), 15u) : 0;
    mip_max = own ? 15 : std::min(uint32_t(pack_scale), 15u);
  }
  const int32_t bias = int32_t(d4 << 10) >> 22;  // bits 12-21, sign-extended
  const int32_t override_aniso = ge::g_native_aniso.load(std::memory_order_relaxed);
  uint32_t aniso = (d3 >> 25) & 7;
  // As the classic renderer: the Texture Filtering setting applies only to a
  // texture that really has mips (a mip address; without one the fetch
  // constant's mip range is ignored and the game's own anisotropy stays).
  const bool has_mips = ((d5 >> 12) != 0 || pack_scale >= 0) && mip_max > mip_min;
  if (override_aniso > -1 && override_aniso < 6 && mip != 2 && mag == 1 && min == 1 && has_mips) aniso = uint32_t(override_aniso);
  aniso = std::min<uint32_t>(aniso, 5);
  const uint64_t key = uint64_t(clamp_x) | clamp_y << 3 | mag << 6 | min << 8 | mip << 10 | aniso << 12 | mip_min << 15 |
                       mip_max << 19 | uint64_t(uint32_t(bias) & 0x3FF) << 23;
  const auto it = g.sampler_slots.find(key);
  if (it != g.sampler_slots.end()) return it->second;
  if (g.sampler_objects.size() >= kSamplerSlots - 1) {
    g.samplers_full = true;  // the default one for now; the next frame starts the table afresh
    return 0;
  }
  auto addr = [](uint32_t c) {
    switch (c) {
      case 0: return RenderTextureAddressMode::WRAP;
      case 1: return RenderTextureAddressMode::MIRROR;
      case 2: case 3: case 5: return RenderTextureAddressMode::CLAMP;
      default: return RenderTextureAddressMode::BORDER;
    }
  };
  RenderSamplerDesc sd;
  sd.magFilter = mag == 0 ? RenderFilter::NEAREST : RenderFilter::LINEAR;
  sd.minFilter = min == 0 ? RenderFilter::NEAREST : RenderFilter::LINEAR;
  sd.mipmapMode = mip == 0 ? RenderMipmapMode::NEAREST : RenderMipmapMode::LINEAR;
  if (aniso) {
    sd.anisotropyEnabled = true;
    sd.maxAnisotropy = 1u << (aniso - 1);
  }
  // Direct3D 12 allows -16 to 15.99; past that the graphics device is lost.
  sd.mipLODBias = std::clamp(float(bias) / 32.0f + float(REXCVAR_GET(gpu_native_lod_bias)), -15.99f, 15.99f);
  sd.minLOD = float(mip_min);
  sd.maxLOD = mip == 2 ? float(mip_min) : float(mip_max);  // base map: no mips
  sd.addressU = addr(clamp_x);
  sd.addressV = addr(clamp_y);
  sd.addressW = RenderTextureAddressMode::CLAMP;
  g.sampler_objects.push_back(g.device->createSampler(sd));
  const uint32_t slot = uint32_t(g.sampler_objects.size());  // slot 0 = default
  g.samplers->setSampler(slot, g.sampler_objects.back().get());
  g.sampler_slots[key] = slot;
  return slot;
}

bool hash_bytes_seh(uint32_t addr, uint32_t bytes, uint64_t* out) {
  GE_GUARD_BEGIN
    *out = XXH3_64bits(gmem() + addr, bytes);
  GE_GUARD_FAULT
    return false;
  GE_GUARD_END
  return true;
}

// xxHash of every source's bytes for vertices [first, first + vcount).
bool hash_sources_seh(const Source* srcs, size_t n, uint32_t first, uint32_t vcount, uint64_t* out) {
  GE_GUARD_BEGIN
    uint64_t h = 0;
    for (size_t i = 0; i < n; ++i)
      h = XXH3_64bits_withSeed(gmem() + srcs[i].addr + size_t(first) * srcs[i].stride, size_t(vcount) * srcs[i].stride, h);
    *out = h;
  GE_GUARD_FAULT
    return false;
  GE_GUARD_END
  return true;
}

// --- render states from the device shadows --------------------------------
// Field locations come from the D3D render-state getters (d3d_functions.toml):
// RB_DEPTHCONTROL (+10548), PA_SU_SC_MODE_CNTL (+10568), RB_BLENDCONTROL
// (+11840), blend enables (+11844), RB_COLORCONTROL (+10556), ZEnable (+11868),
// ColorWriteEnable (+11852), AlphaRef float (+10500), RB_STENCILREFMASK (+10496:
// D3DDevice_SetRenderState_StencilRef stores its byte at +10499).
struct DrawState {
  bool z_enable, z_write, blend;
  // Stencil: RB_DEPTHCONTROL's stencil bits (0 when the test is off: enable,
  // back-face enable, front func/fail/zpass/zfail, the same for back faces),
  // and RB_STENCILREFMASK's reference, read mask and write mask.
  uint32_t stencil_ctl;
  uint8_t stencil_ref, stencil_read, stencil_write;
  bool writes_stencil() const { return stencil_ctl && stencil_write; }
  uint8_t z_func, cull, src, dst, op, src_a, dst_a, op_a, write_mask;
  bool alpha_test;
  uint8_t alpha_func;
  float alpha_ref;
  bool alpha_to_mask;  // RB_COLORCONTROL bit 4: alpha also sets the MSAA coverage (soft text edges)
};

DrawState read_state(uint32_t dev) {
  DrawState st{};
  const uint32_t depth = g32(dev + 10548), mode = g32(dev + 10568), blend = g32(dev + 11840);
  const uint32_t enables = g32(dev + 11844), color = g32(dev + 10556);
  st.z_enable = g32(dev + 11868) != 0;
  st.z_write = (depth >> 2) & 1;
  st.z_func = (depth >> 4) & 7;
  if (depth & 1) {
    st.stencil_ctl = depth & 0xFFFFFF81u;
    const uint32_t refmask = g32(dev + 10496);
    st.stencil_ref = uint8_t(refmask);
    st.stencil_read = uint8_t(refmask >> 8);
    st.stencil_write = uint8_t(refmask >> 16);
  }
  st.cull = mode & 7;
  st.blend = (enables >> 31) & 1;
  st.src = blend & 0x1F; st.op = (blend >> 5) & 7; st.dst = (blend >> 8) & 0x1F;
  st.src_a = (blend >> 16) & 0x1F; st.op_a = (blend >> 21) & 7; st.dst_a = (blend >> 24) & 0x1F;
  if (!((enables >> 30) & 1)) { st.src_a = st.src; st.dst_a = st.dst; st.op_a = st.op; }
  st.write_mask = uint8_t(g32(dev + 11852) & 0xF);
  st.alpha_test = (color >> 3) & 1;
  st.alpha_func = color & 7;
  st.alpha_to_mask = (color >> 4) & 1;
  uint32_t ref = g32(dev + 10500);
  std::memcpy(&st.alpha_ref, &ref, 4);
  return st;
}
DrawState g_draw_state{};  // state of the draw being prepared (pipeline key + desc)

RenderBlend to_blend(uint8_t b) {
  switch (b) {
    case 0: return RenderBlend::ZERO;
    case 1: return RenderBlend::ONE;
    case 4: return RenderBlend::SRC_COLOR;
    case 5: return RenderBlend::INV_SRC_COLOR;
    case 6: return RenderBlend::SRC_ALPHA;
    case 7: return RenderBlend::INV_SRC_ALPHA;
    case 8: return RenderBlend::DEST_COLOR;
    case 9: return RenderBlend::INV_DEST_COLOR;
    case 10: return RenderBlend::DEST_ALPHA;
    case 11: return RenderBlend::INV_DEST_ALPHA;
    case 12: return RenderBlend::BLEND_FACTOR;
    case 13: return RenderBlend::INV_BLEND_FACTOR;
    case 16: return RenderBlend::SRC_ALPHA_SAT;
    default: return RenderBlend::ONE;
  }
}
// D3D12/Vulkan reject colour factors in the alpha blend; on the Xbox 360 a
// colour factor used for alpha reads that colour's alpha, so it is the same.
RenderBlend to_blend_alpha(uint8_t b) {
  switch (b) {
    case 4: return RenderBlend::SRC_ALPHA;
    case 5: return RenderBlend::INV_SRC_ALPHA;
    case 8: return RenderBlend::DEST_ALPHA;
    case 9: return RenderBlend::INV_DEST_ALPHA;
    default: return to_blend(b);
  }
}
RenderBlendOperation to_blend_op(uint8_t o) {
  switch (o) {
    case 1: return RenderBlendOperation::SUBTRACT;
    case 2: return RenderBlendOperation::MIN;
    case 3: return RenderBlendOperation::MAX;
    case 4: return RenderBlendOperation::REV_SUBTRACT;
    default: return RenderBlendOperation::ADD;
  }
}
RenderComparisonFunction to_cmp(uint8_t c) {
  switch (c) {
    case 0: return RenderComparisonFunction::NEVER;
    case 1: return RenderComparisonFunction::LESS;
    case 2: return RenderComparisonFunction::EQUAL;
    case 3: return RenderComparisonFunction::LESS_EQUAL;
    case 4: return RenderComparisonFunction::GREATER;
    case 5: return RenderComparisonFunction::NOT_EQUAL;
    case 6: return RenderComparisonFunction::GREATER_EQUAL;
    default: return RenderComparisonFunction::ALWAYS;
  }
}

// Decodes vcount vertices into out; returns false if guest memory faulted.
// Kept free of C++ objects so it can use SEH.
bool decode_vertices_seh(const Element* els, size_t n_els, const Source* srcs, const uint16_t* keys,
                         size_t n_keys, uint32_t first, uint32_t vcount, uint8_t* out, uint32_t host_stride,
                         const HostFmt* fmts, const uint32_t* offsets) {
  GE_GUARD_BEGIN
    for (uint32_t v = 0; v < vcount; ++v) {
      uint8_t* dst = out + uint64_t(v) * host_stride;
      for (size_t e = 0; e < n_els; ++e) {
        size_t k = 0;
        while (k < n_keys && keys[k] != els[e].stream) ++k;
        const Source& src = srcs[k];
        decode_element(els[e], src.addr + (first + v) * src.stride + els[e].offset, src.endian, dst + offsets[e], fmts[e]);
      }
    }
  GE_GUARD_FAULT
    return false;
  GE_GUARD_END
  return true;
}

// Helper threads for converting big meshes: the game thread waits for them in
// the draw, so nothing else touches guest memory meanwhile. A level's big
// meshes (17-43k vertices in Dam) cost ~10 ms each on one core; the first
// switch to the other graphics mode converted dozens in one frame.
class DecodeWorkers {
 public:
  static DecodeWorkers& get() {
    static DecodeWorkers* w = new DecodeWorkers;  // never destroyed: threads live as long as the process
    return *w;
  }
  uint32_t count() const { return uint32_t(threads_.size()) + 1; }
  // Runs fn(0..jobs-1) on the helpers and this thread; returns when all are done.
  void run(uint32_t jobs, const std::function<void(uint32_t)>& fn) {
    if (threads_.empty() || jobs < 2) {
      for (uint32_t i = 0; i < jobs; ++i) fn(i);
      return;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      fn_ = &fn;
      jobs_ = jobs;
      next_ = 0;
      left_ = jobs;
      ++generation_;
    }
    wake_.notify_all();
    work();
    std::unique_lock<std::mutex> lock(mutex_);
    done_.wait(lock, [&] { return left_ == 0; });
    fn_ = nullptr;
  }

 private:
  DecodeWorkers() {
    const uint32_t hw = std::max(1u, std::thread::hardware_concurrency());
    const uint32_t helpers = std::min(7u, hw > 2 ? hw - 2 : 0u);
    for (uint32_t i = 0; i < helpers; ++i)
      threads_.emplace_back([this] {
        uint64_t seen = 0;
        for (;;) {
          {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return generation_ != seen; });
            seen = generation_;
          }
          work();
        }
      });
    for (auto& t : threads_) t.detach();
  }
  // Jobs are claimed under the lock with the function they belong to, so a
  // helper late from one run can never call it for another.
  void work() {
    for (;;) {
      const std::function<void(uint32_t)>* fn;
      uint32_t i;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!fn_ || next_ >= jobs_) return;
        fn = fn_;
        i = next_++;
      }
      (*fn)(i);
      std::lock_guard<std::mutex> lock(mutex_);
      if (--left_ == 0) done_.notify_all();
    }
  }
  std::vector<std::thread> threads_;
  std::mutex mutex_;
  std::condition_variable wake_, done_;
  const std::function<void(uint32_t)>* fn_ = nullptr;
  uint32_t jobs_ = 0, left_ = 0, next_ = 0;
  uint64_t generation_ = 0;
};

// decode_vertices_seh, split across the helper threads for big meshes.
bool decode_vertices(const Element* els, size_t n_els, const Source* srcs, const uint16_t* keys, size_t n_keys,
                     uint32_t first, uint32_t vcount, uint8_t* out, uint32_t host_stride, const HostFmt* fmts,
                     const uint32_t* offsets) {
  constexpr uint32_t kChunk = 2048;
  if (vcount < 2 * kChunk)
    return decode_vertices_seh(els, n_els, srcs, keys, n_keys, first, vcount, out, host_stride, fmts, offsets);
  const uint32_t jobs = (vcount + kChunk - 1) / kChunk;
  std::atomic<bool> ok{true};
  DecodeWorkers::get().run(jobs, [&](uint32_t j) {
    const uint32_t a = j * kChunk, n = std::min(kChunk, vcount - a);
    if (!decode_vertices_seh(els, n_els, srcs, keys, n_keys, first + a, n, out + uint64_t(a) * host_stride, host_stride,
                             fmts, offsets))
      ok.store(false);
  });
  return ok.load();
}

// --- frame ------------------------------------------------------------------

void copy_scene_to(RenderTexture* dst);

void bind_target() {
  const bool scene = g.guest_depth != 0 || g.guest_rt == 0;
  if (scene) {
    if (g.guest_rt) g.scene_surface = g.guest_rt;
    if (g.bound_fb == g.scene_fb.get()) return;
    g.cmd->barriers(RenderBarrierStage::GRAPHICS,
                    {RenderTextureBarrier(g.scene.get(), RenderTextureLayout::COLOR_WRITE),
                     RenderTextureBarrier(g.scene_depth.get(), RenderTextureLayout::DEPTH_WRITE)});
    g.cmd->setFramebuffer(g.scene_fb.get());
    g.bound_fb = g.scene_fb.get();
    g.bound_color = g.scene.get();
    g.bound_scene = true;
    return;
  }
  Native::ColorTarget& t = g.color_targets[g.guest_rt];
  if (!t.color) {
    t.color = g.device->createTexture(RenderTextureDesc::ColorTarget(g_scene_w, g_scene_h, kSceneFormat));
    const RenderTexture* c = t.color.get();
    t.fb = g.device->createFramebuffer(RenderFramebufferDesc(&c, 1));
  }
  if (g.bound_fb == t.fb.get()) return;
  // EDRAM aliasing: a surface at the same EDRAM base as the scene starts out
  // holding the scene's pixels on the 360 (the title's post pass blends onto
  // them: without this the never-cleared target smeared old frames). The base
  // is the low 12 bits of the surface's colour info word (+24).
  const uint32_t base_rt = g32(g.guest_rt + 24) & 0xFFF;
  if (g.bound_scene && g.scene_surface && base_rt == (g32(g.scene_surface + 24) & 0xFFF)) {
    copy_scene_to(t.color.get());
    g.cmd->barriers(RenderBarrierStage::GRAPHICS,
                    {RenderTextureBarrier(g.scene.get(), RenderTextureLayout::COLOR_WRITE),
                     RenderTextureBarrier(g.scene_depth.get(), RenderTextureLayout::DEPTH_WRITE)});
  }
  g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(t.color.get(), RenderTextureLayout::COLOR_WRITE));
  g.cmd->setFramebuffer(t.fb.get());
  g.bound_fb = t.fb.get();
  g.bound_color = t.color.get();
  g.bound_scene = false;
}

// Texture bytes a fix rewrote in guest memory after the level loaded
// (ge::NativeRefreshTextures, from ge_hooks.cpp's level fixes): level textures
// are cached for the whole stage without looking at their bytes again, so the
// cached copies over that physical range [lo, hi) are dropped and upload again.
std::mutex g_refresh_mutex;
uint32_t g_refresh_lo = 0, g_refresh_hi = 0;  // hi 0: nothing asked

void refresh_patched_textures() {
  uint32_t lo, hi;
  {
    std::lock_guard<std::mutex> lock(g_refresh_mutex);
    lo = g_refresh_lo;
    hi = g_refresh_hi;
    g_refresh_hi = 0;
  }
  if (!hi) return;
  size_t n = 0;
  for (auto it = g.textures_by_fetch.begin(); it != g.textures_by_fetch.end();) {
    ResolvedTexture& t = it->second;
    // Every guest view of physical memory (0xA0, 0xC0, 0xE0) keeps the physical
    // address in its low 29 bits; the 0xE0000000 view can sit a page off it.
    const uint32_t p = t.addr & 0x1FFFFFFFu;
    if (t.addr && !t.icon && p < hi + 0x1000u && p + t.span + 0x1000u > lo) {
      if (t.texture) g.retired_textures.push_back({g.frames, std::move(t.texture), t.slot});
      it = g.textures_by_fetch.erase(it);  // (one on the worker is dropped with its job)
      ++n;
    } else {
      ++it;
    }
  }
  std::erase_if(g.volumes_by_fetch, [&](auto& e) {
    VolumeTexture& t = e.second;
    const uint32_t p = t.addr & 0x1FFFFFFFu;
    if (!t.addr || p >= hi + 0x1000u || p + t.span + 0x1000u <= lo) return false;
    if (t.texture) g.retired_textures.push_back({g.frames, std::move(t.texture), t.slot, true});
    ++n;
    return true;
  });
  REXKRNL_INFO("GENATIVE {} cached texture(s) over rewritten memory {:08X}-{:08X} upload again", n, lo, hi);
}

// Waits until the GPU is done with every frame handed to it.
void wait_frames_in_flight() {
  for (uint32_t i = 0; i < kFrames; ++i) {
    if (!g.pending[i]) continue;
    if (g.out.vk) ge::native_vk::WaitPresent(g.out.vk_handoff[i]);  // (the worker is done with the fence)
    g.queue->waitForCommandFence(g.fences[i].get());
    g.pending[i] = false;
  }
  // (Frame Smoothing's in-between pictures replay the scene targets after their frame's fence.)
  for (uint32_t i = 0; i < kFrames; ++i)
    for (uint32_t s = 0; s < Interp::kSubMax; ++s)
      if (g_interp.pending[i][s]) {
        g.queue->waitForCommandFence(g_interp.fences[i][s].get());
        g_interp.pending[i][s] = false;
      }
  g_interp.prev_ok = false;  // (the last frame's draws used what is about to be replaced)
}

void begin_frame() {
  if (g.recording) return;
  prebuild_check_stage();
  if (!g.warm.empty() && REXCVAR_GET(gpu_native_warm_shaders)) warm_registered_shaders();
  prebuild_collect();
  // The Anti-Aliasing setting changed: wait for the frames in flight, then new
  // scene targets with the new sample count (pipelines are keyed by it, and
  // the depth resolve pass is rebuilt for it).
  if (const RenderSampleCounts want = pick_msaa(); g.scene && want != g.msaa.sampleCount) {
    wait_frames_in_flight();
    g.msaa.sampleCount = want;
    g.bound_fb = nullptr;
    g.bound_color = nullptr;
    g.scene_fb.reset();
    create_scene_targets();
    for (auto& [dest, r] : g.resolved) {  // full-size depth resolves: made again with the new pass
      if (!g.depth_sets.count(dest) || !r.texture || r.span != 0) continue;
      g.retired_textures.push_back({g.frames, std::move(r.texture), r.slot});
      if (r.stencil) g.retired_textures.push_back({g.frames, std::move(r.stencil), r.stencil_slot});
      r.depth_pending = false;
    }
    g.depth_pending.clear();
    g.depth_sets.clear();
    g.depth_pipe.reset();
    g.depth_shader.reset();
    g.depth_layout.reset();
    g.depth_view.reset();
    g.stencil_view.reset();
    g.depth_pass_failed = false;
    REXKRNL_INFO("GENATIVE anti-aliasing: {}x MSAA", uint32_t(want));
    prebuild_scan();  // the scene's pipelines again, for the new sample count
  }
  // A new stage (a level, or the front end) loads its textures where the last
  // one's were: the same fetch constants can then name a different picture
  // (Cradle after a run of levels showed red from an earlier one), and the
  // old ones would stay in video memory. Start the texture cache afresh.
  if (const uint32_t stage = g32(0x82423E00u); stage != g.textures_stage && !REXCVAR_GET(gpu_native_stage_textures)) {
    // Test (cache kept across stages): how many cached pictures the new stage
    // has overwritten in memory, i.e. would be drawn with the old picture.
    g.textures_stage = stage;
    g.stage_frames = g.play_frames = g.late_frames = g.late_draws = g.late_last = 0;
    size_t cached = 0, stale = 0;
    for (const auto& [key, t] : g.textures_by_fetch) {
      if (!t.texture || t.dynamic || t.icon) continue;
      ++cached;
      uint64_t h = 0;
      if (hash_bytes_seh(t.addr, t.span, &h) && h != t.content) ++stale;
    }
    REXKRNL_INFO("GENATIVE stage {}: {} cached level textures, {} now hold a different picture", stage, cached, stale);
  } else if (const uint32_t stage = g32(0x82423E00u); stage != g.textures_stage) {
    g.textures_stage = stage;
    g.stage_frames = g.play_frames = g.late_frames = g.late_draws = g.late_last = 0;
    size_t n = 0;
    for (auto& [key, t] : g.textures_by_fetch) {
      if (!t.texture) continue;
      g.retired_textures.push_back({g.frames, std::move(t.texture), t.slot});
      ++n;
    }
    g.textures_by_fetch.clear();  // (a texture still on the worker is dropped with its job)
    for (auto& [key, t] : g.volumes_by_fetch)
      if (t.texture) g.retired_textures.push_back({g.frames, std::move(t.texture), t.slot, true});
    g.volumes_by_fetch.clear();
    if (n) REXKRNL_INFO("GENATIVE stage {}: {} textures from the last stage released", stage, n);
    // The last stage's converted geometry too (see the geometry budget in end_frame).
    const size_t geometry = g.vertex_cache.size() + g.index_cache.size();
    for (auto& [key, e] : g.vertex_cache) retire(g.vertex_pool, e.buffer);
    for (auto& [key, e] : g.index_cache) retire(g.index_pool, e.buffer);
    g.vertex_cache.clear();
    g.index_cache.clear();
    if (geometry) REXKRNL_INFO("GENATIVE stage {}: {} cached geometry buffers released", stage, geometry);
  }
  // Every Texture Filtering value makes its own samplers, and they were kept for
  // the run: once the table was full, new ones drew with the default sampler.
  if (g.samplers_full) {
    wait_frames_in_flight();
    REXKRNL_INFO("GENATIVE sampler table full ({}): started afresh", g.sampler_objects.size());
    g.sampler_slots.clear();
    g.sampler_objects.clear();
    g.samplers_full = false;
  }
  free_unused_textures();
  packs_begin_frame();
  refresh_patched_textures();
  if (g_interp.on) {
    g_interp.cur.clear();
    g_interp.next_pending = false;
  }
  g.cmd->begin();
  g.layout_bound = false;
  g.bound_fb = nullptr;
  bind_target();
  if (g.timestamps) g.cmd->writeTimestamp(g.timestamps.get(), g.slot * 2);
  g.prof_active = g.prof_pool && REXCVAR_GET(gpu_native_profile_frame) > 0 &&
                  g.frames + 1 == uint64_t(REXCVAR_GET(gpu_native_profile_frame));
  g.prof_labels.clear();
  if (g.prof_active) { g.cmd->writeTimestamp(g.prof_pool.get(), 0); g.prof_labels.push_back("start"); }
  g.recording = true;
  g.draws = g.skipped = 0;
  g.fade.bodies = g.fade.filled = g.fade.shown = false;
  std::memset(g.skip_reason, 0, sizeof(g.skip_reason));
}

void prof_mark(std::string label) {
  if (!g.prof_active || g.prof_labels.size() >= 4096) return;
  g.cmd->writeTimestamp(g.prof_pool.get(), uint32_t(g.prof_labels.size()));
  g.prof_labels.push_back(std::move(label));
}

void set_common_state(uint32_t dev) {
  // The root signature and the bindless tables stay bound for the whole
  // command list (re-setting them every draw reset all root bindings).
  if (!g.layout_bound) {
    g.cmd->setGraphicsPipelineLayout(g.layout.get());
    g.cmd->setGraphicsDescriptorSet(g.textures.get(), 0);
    g.cmd->setGraphicsDescriptorSet(g.volumes.get(), 1);
    g.cmd->setGraphicsDescriptorSet(g.textures.get(), 2);
    g.cmd->setGraphicsDescriptorSet(g.samplers.get(), 3);
    g.layout_bound = true;
  }
  const uint32_t vp = dev + kDevViewport;
  float f[6];
  for (int i = 0; i < 6; ++i) {
    const uint32_t u = g32(vp + i * 4);
    std::memcpy(&f[i], &u, 4);
  }
  if (f[2] <= 0 || f[3] <= 0 || (g32(dev + 10572) & 0x3F) == 0) {
    f[0] = f[1] = 0; f[2] = float(kGuestW); f[3] = float(kGuestH); f[4] = 0; f[5] = 1;
  }
  for (int i = 0; i < 4; ++i) f[i] *= g_scene_scale;  // guest pixels -> scene pixels
  const float z0 = f[4], z1 = f[5] > f[4] ? f[5] : 1.0f;
  RenderViewport viewport(f[0], f[1], f[2], f[3], g_reversed_z ? 1.0f - z1 : z0, g_reversed_z ? 1.0f - z0 : z1);
  g.cmd->setViewports(&viewport, 1);
  RenderRect scissor(0, 0, g_scene_w, g_scene_h);
  g.cmd->setScissors(&scissor, 1);

  // Constants: guest big-endian floats -> little-endian.
  // Each shader's constants are only the bytes it reads (<hash>.cbsize), and a
  // block identical to one already uploaded for this submission is reused:
  // copying full 4 KB + 3.5 KB blocks per draw took ~3.7 ms of GPU time a frame.
  uint8_t* cbase = g.const_ptr + g.slot * kSlotConsts;
  auto swap_copy = [](uint8_t* dst, uint32_t src, uint32_t bytes) {
    const uint8_t* s = gmem() + src;
    for (uint32_t i = 0; i < bytes; i += 4) {
      uint32_t w;
      std::memcpy(&w, s + i, 4);
      w = __builtin_bswap32(w);
      std::memcpy(dst + i, &w, 4);
    }
  };
  auto upload_block = [&](uint32_t src, uint32_t bytes) -> uint64_t {
    alignas(16) uint8_t tmp[4096];
    bytes = std::max<uint32_t>(16, std::min<uint32_t>(bytes, 4096));
    swap_copy(tmp, src, bytes);
    const uint64_t key = XXH3_64bits_withSeed(tmp, bytes, bytes);
    const auto it = g.const_dedup.find(key);
    if (it != g.const_dedup.end()) return it->second;
    const uint64_t off = const_alloc(bytes);
    if (off != UINT64_MAX) { std::memcpy(cbase + off, tmp, bytes); g.const_dedup[key] = off; }
    return off;
  };
  const uint64_t vs = upload_block(dev + kDevVsConsts, g_vs_cb_bytes);
  const uint64_t ps = upload_block(dev + kDevPsConsts, g_ps_cb_bytes);
  if (g_interp.next_pending) {  // Frame Smoothing: the draw's vertex constants, as uploaded
    const uint32_t bytes = std::max<uint32_t>(16, std::min<uint32_t>(g_vs_cb_bytes, 4096));
    g_interp.next.bytes = bytes;
    g_interp.next.c.resize(bytes / 4);
    swap_copy(reinterpret_cast<uint8_t*>(g_interp.next.c.data()), dev + kDevVsConsts, bytes);
  }
  const uint64_t shared = const_alloc(512);
  if (vs == UINT64_MAX || ps == UINT64_MAX || shared == UINT64_MAX) return;
  alignas(16) uint32_t sh[128] = {};
  for (uint32_t s = 0; s < 16; ++s) {
    sh[s] = texture_slot(g_textures[s]);       // Texture2D descriptor index
    const int pack_scale = g_pack_scale;
    sh[16 + s] = volume_slot(g_textures[s]);   // Texture3D descriptor index
    sh[48 + s] = sampler_slot(dev, s, g_textures[s], pack_scale);  // sampler descriptor index
  }
  // Alpha test: the translated pixel shaders clip(alpha - threshold); only
  // GREATER / GREATER_EQUAL tests map onto that, others draw untested.
  const DrawState st = read_state(dev);
  float threshold = 0.0f;
  if (st.alpha_test && (st.alpha_func == 4 || st.alpha_func == 6)) {
    threshold = st.alpha_ref > 1.0f ? st.alpha_ref / 255.0f : st.alpha_ref;
    if (st.alpha_func == 4) threshold += 1.0f / 512.0f;
  }
  std::memcpy(&sh[68], &threshold, 4);  // g_AlphaThreshold (c17.x)
  sh[64] = (g32(dev + kDevVsBools) & 0xFFFF) | ((g32(dev + kDevPsBools) & 0xFFFF) << 16);  // g_Booleans
  sh[65] = 0;  // g_SwappedTexcoords (16-bit components are fixed on upload)
  sh[69] = g_spec_bits;  // g_NativeSpecConstants (c17.y)
  NTRACE("  bools {:08X} alpha ref {} threshold {} sampler0 slot {} fetch d0 {:08X} d3 {:08X}", sh[64], st.alpha_ref,
         threshold, sh[48], g32(dev + 1152), g32(dev + 1152 + 12));
  if (tracing()) {
    std::string fs;
    for (uint32_t t = 0; t < 4; ++t)
      fs += fmt::format(" s{} d0 {:08X} d3 {:08X} d4 {:08X}", t, g32(dev + 1152 + t * 24), g32(dev + 1152 + t * 24 + 12),
                        g32(dev + 1152 + t * 24 + 16));
    NTRACE("  fetch{}", fs);
    const float* c = reinterpret_cast<const float*>(cbase + vs);
    NTRACE("  vs c0-3 [{} {} {} {}] [{} {} {} {}] [{} {} {} {}] [{} {} {} {}]", c[0], c[1], c[2], c[3], c[4], c[5], c[6],
           c[7], c[8], c[9], c[10], c[11], c[12], c[13], c[14], c[15]);
    NTRACE("  vs c4-6 [{} {} {} {}] [{} {} {} {}] [{} {} {} {}] near {} far {}", c[16], c[17], c[18], c[19], c[20], c[21],
           c[22], c[23], c[24], c[25], c[26], c[27], ge::g_projection_near, ge::g_projection_far);
    const float* pc = reinterpret_cast<const float*>(cbase + ps);
    NTRACE("  ps c0-1 [{} {} {} {}] [{} {} {} {}] ({} bytes)", pc[0], pc[1], pc[2], pc[3], pc[4], pc[5], pc[6], pc[7],
           g_ps_cb_bytes);
  }
  // c18: position scale / offset. PA_CL_VTE_CNTL (+10572, written by the
  // VIEWPORTENABLE setter: 0x43F on, 0x400 off). With the viewport transform off
  // the shader outputs window coordinates, mapped here to NDC for the target.
  const bool vte = (g32(dev + 10572) & 0x3F) != 0;
  // With PA_SU_VTX_CNTL's pixel centre at 0 (D3D9) the 360 puts pixel centres
  // on whole coordinates, D3D12 half a pixel on: those draws move right and
  // down by half a pixel, as XenosRecomp's g_HalfPixelOffset intends (without
  // it text lands on texel centres and comes out thinner than on Xenos).
  // Draws with the centre at 0.5 already match D3D12 and stay put, as on the
  // classic renderer: offsetting them made the copy of the resolved frame
  // into the HUD pass point-sample exactly between texels, dropping and
  // doubling pixel columns and rows across the whole picture.
  const bool half = REXCVAR_GET(gpu_native_half_pixel) && (g32(dev + kDevVtxCntl) & 1) == 0;
  float pos[4] = {1.0f, 1.0f, half ? 1.0f / kGuestW : 0.0f, half ? -1.0f / kGuestH : 0.0f};
  if (!vte) { pos[0] = 2.0f / kGuestW; pos[1] = -2.0f / kGuestH; pos[2] = -1.0f + pos[2]; pos[3] = 1.0f + pos[3]; }
  std::memcpy(&sh[72], pos, sizeof(pos));
  if (g_reversed_z) {  // c19: see precise_depth in ge_native_shaders.cpp
    const double n = ge::g_projection_near, f = ge::g_projection_far;
    const bool known = n > 0.0 && f > n;
    const float d[4] = {1.0f, known ? float(n / (f - n)) : 0.0f, known ? float(n * f / (f - n)) : 0.0f,
                        known ? 1e-6f : -1.0f};
    std::memcpy(&sh[76], d, sizeof(d));
  }
  std::memcpy(cbase + shared, sh, sizeof(sh));
  if (g_vulkan) {
    const uint64_t at = g.const_gpu[g.slot]->getDeviceAddress();
    const uint64_t addrs[3] = {at + vs, at + ps, at + shared};
    g.cmd->setGraphicsPushConstants(0, addrs, 0, sizeof(addrs));
  } else {
    g.cmd->setGraphicsRootDescriptor(RenderBufferReference(g.const_gpu[g.slot].get(), vs), 0);
    g.cmd->setGraphicsRootDescriptor(RenderBufferReference(g.const_gpu[g.slot].get(), ps), 1);
    g.cmd->setGraphicsRootDescriptor(RenderBufferReference(g.const_gpu[g.slot].get(), shared), 2);
  }
}

// --- pipeline recipes and pre-building ----------------------------------------
//
// A pipeline made the first time costs ~10 ms on a Steam Deck (the driver
// compiles its shaders for that exact state), and a new area or effect wants a
// few at once: 30-80 ms freezes while a level is played the first time. So a
// pipeline is described by a recipe that is the same in every run (shader
// hashes, the host vertex layout, blend / depth / cull state; no guest
// addresses or object pointers). Recipes the game thread makes are appended to
// native_shaders\pipelines.bin, and the release brings the ones recorded
// playing the game (native_pipelines.txt beside the exe), each with the stages
// (levels, front end) it was used in. When a stage starts loading, worker
// threads build that stage's pipelines from the translated shaders in the
// cache, while the game thread loads the level; recipes first used elsewhere
// follow once this run has seen both their shaders. Draws then find their
// pipelines ready. Equal pipelines also share one now: alpha test values and
// guest addresses made duplicates before.

constexpr uint32_t kRecipeMaxInputs = 32;  // as parse_vertex_inputs / read_decl
struct PipeRecipe {
  uint64_t vs = 0, ps = 0;  // shader container hashes (HostShader::hash)
  uint8_t topo = 0;         // RenderPrimitiveTopology
  uint8_t scene = 0;        // 1: the multisampled scene target with depth; 0: single-sample, no depth
  uint8_t a2c = 0;          // alpha to coverage (scene only; on when MSAA is)
  uint8_t cull = 0;         // 0 none, 1 front, 2 back
  uint8_t blend = 0, src = 0, dst = 0, op = 0, src_a = 0, dst_a = 0, op_a = 0, write_mask = 0;
  uint8_t z_enable = 0, z_write = 0, z_func = 0, inputs = 0;
  // Scene only: DrawState::stencil_ctl (0: no stencil test), and the stencil
  // read mask | write mask << 8 (the reference is set per draw).
  uint32_t stencil_ctl = 0, stencil_masks = 0;
  struct Input {
    uint8_t usage, index, format, size;  // host RenderFormat and its bytes, as host_format
  } in[kRecipeMaxInputs] = {};
};
static_assert(sizeof(PipeRecipe) == 168, "recipe files depend on this layout");
// Bump when the pipeline made from a recipe changes (old recipes are then dropped).
constexpr uint32_t kRecipeVersion = 1;

PipeRecipe make_recipe(uint64_t vs, uint64_t ps, const std::vector<Element>& els, RenderPrimitiveTopology topo,
                       bool scene, const DrawState& st) {
  PipeRecipe r{};
  r.vs = vs;
  r.ps = ps;
  r.topo = uint8_t(topo);
  r.scene = scene;
  r.a2c = scene && st.alpha_to_mask;
  r.cull = (st.cull & 3) == 0 ? 0 : st.cull == 2 ? 1 : 2;
  if (st.blend) {
    r.blend = 1;
    r.src = st.src; r.dst = st.dst; r.op = st.op;
    r.src_a = st.src_a; r.dst_a = st.dst_a; r.op_a = st.op_a;
  }
  r.write_mask = st.write_mask;
  if (scene && st.z_enable) {
    r.z_enable = 1;
    r.z_write = st.z_write;
    r.z_func = st.z_func;
  }
  if (scene && st.stencil_ctl) {
    r.stencil_ctl = st.stencil_ctl;
    r.stencil_masks = st.stencil_read | (uint32_t(st.stencil_write) << 8);
  }
  r.inputs = uint8_t(std::min<size_t>(els.size(), kRecipeMaxInputs));
  for (uint32_t i = 0; i < r.inputs; ++i) {
    const HostFmt hf = host_format(els[i]);
    r.in[i] = {els[i].usage, els[i].index, uint8_t(hf.format), uint8_t(hf.size)};
  }
  return r;
}

uint64_t recipe_id(const PipeRecipe& r) { return XXH3_64bits(&r, sizeof(r)); }
// The pipeline's key this run: scene pipelines also by the MSAA sample count.
uint64_t pipe_key(const PipeRecipe& r, RenderSampleCounts samples) {
  return r.scene ? XXH3_64bits_withSeed(&r, sizeof(r), uint64_t(samples)) : recipe_id(r);
}

struct PipeDescStorage {
  std::vector<RenderInputElement> inputs;
  RenderInputSlot slot{0, 0};
};
// fade_layer: the pipeline for the same draw into the fading bodies' picture.
constexpr RenderFormat kFadeDepthFormat = RenderFormat::D32_FLOAT;
RenderGraphicsPipelineDesc recipe_desc(const PipeRecipe& r, RenderShader* vs, RenderShader* ps,
                                       const RenderMultisampling& msaa, PipeDescStorage& s, bool fade_layer = false) {
  s.inputs.clear();
  uint32_t offset = 0;
  for (uint32_t i = 0; i < r.inputs; ++i) {
    const PipeRecipe::Input& in = r.in[i];
    if (in.usage < std::size(kSemantics))
      s.inputs.emplace_back(kSemantics[in.usage], in.index, vk_location(in.usage, in.index), RenderFormat(in.format), 0,
                            offset);
    offset += in.size;
  }
  s.slot = RenderInputSlot(0, offset);
  RenderGraphicsPipelineDesc d;
  d.pipelineLayout = g.layout.get();
  d.vertexShader = vs;
  d.pixelShader = ps;
  d.primitiveTopology = RenderPrimitiveTopology(r.topo);
  d.renderTargetFormat[0] = kSceneFormat;
  d.multisampling = r.scene ? msaa : RenderMultisampling();
  d.alphaToCoverageEnabled = r.scene && r.a2c && msaa.sampleCount > 1;
  RenderBlendDesc blend = RenderBlendDesc::Copy();
  blend.blendEnabled = r.blend != 0;
  blend.srcBlend = to_blend(r.src); blend.dstBlend = to_blend(r.dst); blend.blendOp = to_blend_op(r.op);
  blend.srcBlendAlpha = to_blend_alpha(r.src_a); blend.dstBlendAlpha = to_blend_alpha(r.dst_a); blend.blendOpAlpha = to_blend_op(r.op_a);
  blend.renderTargetWriteMask = r.write_mask;
  d.renderTargetBlend[0] = blend;
  d.depthEnabled = r.z_enable != 0;
  d.depthWriteEnabled = r.z_enable && r.z_write;
  // Reversed depth: less <-> greater (Xenos: 1 less, 2 equal, 4 greater).
  d.depthFunction = to_cmp(g_reversed_z ? uint8_t((r.z_func & 2) | ((r.z_func & 1) << 2) | ((r.z_func >> 2) & 1)) : r.z_func);
  d.frontFace = RenderFrontFace::CLOCKWISE;
  d.cullMode = r.cull == 0 ? RenderCullMode::NONE : r.cull == 1 ? RenderCullMode::FRONT : RenderCullMode::BACK;
  if (r.stencil_ctl) {
    // Xenos stencil ops 0-7 are keep, zero, replace, incr_sat, decr_sat,
    // invert, incr_wrap, decr_wrap: RenderStencilOp's order after UNKNOWN.
    auto face = [](uint32_t f) {  // func 0-2, fail 3-5, zpass 6-8, zfail 9-11
      RenderStencilFaceDesc s;
      s.compareFunction = to_cmp(uint8_t(f & 7));
      s.failOp = RenderStencilOp(((f >> 3) & 7) + 1);
      s.passOp = RenderStencilOp(((f >> 6) & 7) + 1);
      s.depthFailOp = RenderStencilOp(((f >> 9) & 7) + 1);
      return s;
    };
    d.stencilEnabled = true;
    d.stencilReadMask = r.stencil_masks & 0xFF;
    d.stencilWriteMask = (r.stencil_masks >> 8) & 0xFF;
    d.stencilFrontFace = face(r.stencil_ctl >> 8);
    d.stencilBackFace = (r.stencil_ctl & 0x80) ? face(r.stencil_ctl >> 20) : d.stencilFrontFace;
  }
  d.renderTargetCount = 1;
  d.depthTargetFormat = r.scene ? kDepthFormat : RenderFormat::UNKNOWN;
  d.inputSlots = &s.slot;
  d.inputSlotsCount = 1;
  d.inputElements = s.inputs.data();
  d.inputElementsCount = uint32_t(s.inputs.size());
  if (fade_layer) {
    d.multisampling = RenderMultisampling();
    d.alphaToCoverageEnabled = false;
    d.stencilEnabled = false;
    d.depthTargetFormat = kFadeDepthFormat;
    d.renderTargetBlend[0].renderTargetWriteMask = r.write_mask & 7;  // its alpha belongs to the bodies
  }
  return d;
}

// A pipeline Plume could not create still comes back, holding no native object
// (each backend's own type: a D3D12 cast of a Vulkan pipeline reads garbage).
bool pipeline_valid(RenderPipeline* p) {
  if (!p) return false;
#if GE_NATIVE_D3D12
  if (!g_vulkan) return static_cast<D3D12GraphicsPipeline*>(p)->d3d != nullptr;
#endif
  return static_cast<VulkanGraphicsPipeline*>(p)->vk != VK_NULL_HANDLE;
}

struct PipeJob {
  PipeRecipe r;
  RenderMultisampling msaa;
  uint64_t key = 0;
  bool fade_layer = false;
  enum State : uint8_t { kQueued, kRunning, kDone } state = kQueued;
  std::unique_ptr<RenderPipeline> pipeline;
  double ms = 0;
};

// File: header, then records (recipe + the stage it was first used in).
struct RecipeFileHeader {
  char magic[8];
  uint32_t version, record_bytes;
};
struct RecipeRecord {
  PipeRecipe r;
  uint32_t stage = 0, check = 0;  // shader_file::RecordCheck (0: written before it)
};
static_assert(sizeof(RecipeRecord) == 176);
RecipeRecord make_record(const PipeRecipe& r, uint32_t stage) {
  RecipeRecord rec;
  rec.r = r;
  rec.stage = stage;
  rec.check = ge::shader_file::RecordCheck(reinterpret_cast<const uint8_t*>(&rec), sizeof(rec));
  return rec;
}
// Every field a value make_recipe can write.
bool plausible_recipe(const RecipeRecord& rec) {
  const PipeRecipe& r = rec.r;
  if (r.inputs > kRecipeMaxInputs || rec.stage > 0xFFFF || !r.topo ||
      r.topo > uint8_t(RenderPrimitiveTopology::TRIANGLE_FAN) || r.cull > 2 || r.write_mask > 15 || r.z_func > 7 ||
      (r.scene | r.a2c | r.blend | r.z_enable | r.z_write) > 1 || (r.src | r.dst | r.src_a | r.dst_a) > 31 ||
      (r.op | r.op_a) > 7 || r.stencil_masks > 0xFFFF)
    return false;
  for (uint32_t i = 0; i < kRecipeMaxInputs; ++i) {
    const PipeRecipe::Input& in = r.in[i];
    if (i >= r.inputs) {
      if (in.usage | in.index | in.format | in.size) return false;
      continue;
    }
    uint32_t bytes = 0;  // the formats of host_format
    switch (RenderFormat(in.format)) {
      case RenderFormat::R32_UINT: case RenderFormat::R32_FLOAT: case RenderFormat::R8G8B8A8_UINT:
      case RenderFormat::R8G8B8A8_SNORM: case RenderFormat::R8G8B8A8_UNORM: case RenderFormat::R16G16_SNORM:
      case RenderFormat::R16G16_UNORM: case RenderFormat::R16G16_FLOAT: bytes = 4; break;
      case RenderFormat::R32G32_FLOAT: case RenderFormat::R16G16B16A16_SNORM: case RenderFormat::R16G16B16A16_UNORM:
      case RenderFormat::R16G16B16A16_FLOAT: bytes = 8; break;
      case RenderFormat::R32G32B32_FLOAT: bytes = 12; break;
      case RenderFormat::R32G32B32A32_FLOAT: case RenderFormat::R32G32B32A32_UINT: bytes = 16; break;
      default: return false;
    }
    if (in.size != bytes || in.usage > 15 || in.index > 15) return false;
  }
  return true;
}
constexpr char kRecipeMagic[8] = {'G', 'E', 'P', 'I', 'P', 'E', 'S', '\0'};

struct Prebuild {
  // Game thread only.
  bool loaded = false, ready = false, user_file_ok = false;
  std::vector<PipeRecipe> recipes;
  std::unordered_map<uint64_t, uint32_t> ids;             // recipe_id -> index in recipes
  std::unordered_set<uint64_t> stage_ids;                 // (recipe, stage) pairs known
  std::unordered_map<uint32_t, std::vector<uint32_t>> by_stage;  // stage -> recipes used there
  uint32_t stage = ~0u;                                   // the stage being loaded or played
  std::unordered_multimap<uint64_t, uint32_t> by_shader;  // shader hash -> recipe (as its vs or ps)
  std::unordered_set<uint64_t> live_vs, live_ps;          // shader hashes seen this run
  std::unordered_set<uint64_t> handed;                    // pipeline keys given to the workers
  FILE* record = nullptr;
  uint32_t shipped = 0, user = 0, recorded = 0;
  uint32_t waits = 0, taken_over = 0, game_thread_builds = 0, missing = 0;
  double wait_ms = 0;
  uint32_t batch = 0;        // jobs handed out since the workers were last idle
  double batch_start = 0;
  // Shared with the workers (under m).
  std::mutex m;
  std::condition_variable work, done;
  std::deque<std::shared_ptr<PipeJob>> queue;
  std::unordered_map<uint64_t, std::shared_ptr<PipeJob>> jobs;  // queued or running
  std::vector<std::shared_ptr<PipeJob>> finished;               // for the game thread to pick up
  std::unordered_map<uint64_t, std::unique_ptr<RenderShader>> modules;  // the workers' shaders, by hash
  uint32_t threads = 0, running = 0, busy = 0, built = 0, failed = 0;
  double build_ms = 0;
  bool stopping = false;
};
Prebuild& prebuild() {
  static Prebuild* p = new Prebuild;  // never destroyed: its threads may outlive static destruction
  return *p;
}

std::wstring user_recipes_path() {
  std::wstring dir = ge::native_shaders::CacheDir();  // ...\native_shaders\v<translation>
  const size_t slash = dir.find_last_of(L"\\/");
  if (slash != std::wstring::npos) dir.resize(slash);  // recipes don't depend on the translation
  return dir + L"\\pipelines.bin";
}

// A recipe used in a stage; false if that pair is known already.
bool add_record(const PipeRecipe& r, uint32_t stage) {
  Prebuild& p = prebuild();
  const uint64_t id = recipe_id(r);
  if (!p.stage_ids.insert(id ^ (uint64_t(stage) + 1) * 0x9E3779B97F4A7C15ull).second) return false;
  auto [it, added] = p.ids.try_emplace(id, uint32_t(p.recipes.size()));
  if (added) {
    p.recipes.push_back(r);
    p.by_shader.emplace(r.vs, it->second);
    if (r.ps != r.vs) p.by_shader.emplace(r.ps, it->second);
  }
  p.by_stage[stage].push_back(it->second);
  return true;
}

// Reads a recipe file; false if it is missing or not this version's.
bool load_recipe_file(const std::wstring& path, uint32_t& added) {
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (!f) return false;
  RecipeFileHeader h{};
  bool ok = std::fread(&h, sizeof(h), 1, f) == 1 && std::memcmp(h.magic, kRecipeMagic, 8) == 0 &&
            h.version == kRecipeVersion && h.record_bytes == sizeof(RecipeRecord);
  RecipeRecord rec;
  std::vector<RecipeRecord> good;
  size_t damaged = 0, got = 0;
  while (ok && (got = std::fread(&rec, 1, sizeof(rec), f)) == sizeof(rec)) {
    if (!ge::shader_file::RecordWhole(reinterpret_cast<const uint8_t*>(&rec), sizeof(rec), plausible_recipe(rec))) {
      ++damaged;
      continue;
    }
    good.push_back(rec);
    if (add_record(rec.r, rec.stage)) ++added;
  }
  std::fclose(f);
  if (!ok || (!damaged && !got)) return ok;
  // Written again without them (a cut-off last record would shift all that follow).
  REXKRNL_WARN("GENATIVE pipeline list: {} damaged records left out, {} kept", damaged + (got ? 1 : 0), good.size());
  f = _wfopen(path.c_str(), L"wb");
  if (!f) return false;
  ok = std::fwrite(&h, sizeof(h), 1, f) == 1 &&
       (good.empty() || std::fwrite(good.data(), sizeof(rec), good.size(), f) == good.size());
  return std::fclose(f) == 0 && ok;
}

// The release's list (native_pipelines.txt, tools/export_pipeline_recipes.py):
// a "GEPIPES <version> <record bytes>" line, then one record a line in hex.
bool load_recipe_text(const std::wstring& path, uint32_t& added) {
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (!f) return false;
  auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
  char line[512];
  bool header = false;
  while (std::fgets(line, sizeof(line), f)) {
    if (line[0] == '#' || line[0] == '\r' || line[0] == '\n') continue;
    if (!header) {
      unsigned version = 0, bytes = 0;
      header = std::sscanf(line, "GEPIPES %u %u", &version, &bytes) == 2 && version == kRecipeVersion &&
               bytes == sizeof(RecipeRecord);
      if (!header) break;
      continue;
    }
    RecipeRecord rec;
    uint8_t* out = reinterpret_cast<uint8_t*>(&rec);
    size_t i = 0;
    for (; i < sizeof(rec); ++i) {
      const int hi = hex(line[2 * i]), lo = hi < 0 ? -1 : hex(line[2 * i + 1]);
      if (lo < 0) break;
      out[i] = uint8_t(hi << 4 | lo);
    }
    if (i == sizeof(rec) && rec.r.inputs <= kRecipeMaxInputs && add_record(rec.r, rec.stage)) ++added;
  }
  std::fclose(f);
  return header;
}

void load_recipes() {
  Prebuild& p = prebuild();
  if (p.loaded) return;
  p.loaded = true;
  const std::wstring exe = exe_dir();
  for (const std::wstring& file : {exe + L"\\resources\\native_pipelines.txt", exe + L"\\native_pipelines.txt"})
    if (load_recipe_text(file, p.shipped)) break;
  p.user_file_ok = load_recipe_file(user_recipes_path(), p.user);
  REXKRNL_INFO("GENATIVE pipeline recipes: {} from the release, {} recorded on this PC ({} pipelines, {} stages)",
               p.shipped, p.user, p.recipes.size(), p.by_stage.size());
}

// A pipeline used in a stage for the first time this run: remembered for the
// next runs (if that pair is new).
void record_recipe(const PipeRecipe& r, uint32_t stage) {
  Prebuild& p = prebuild();
  if (!p.loaded || !add_record(r, stage)) return;
  if (!p.record) {
    // A file from another recipe version (or none) starts again.
    p.record = _wfopen(user_recipes_path().c_str(), p.user_file_ok ? L"ab" : L"wb");
    if (!p.record) return;
    if (!p.user_file_ok) {
      RecipeFileHeader h{};
      std::memcpy(h.magic, kRecipeMagic, 8);
      h.version = kRecipeVersion;
      h.record_bytes = sizeof(RecipeRecord);
      std::fwrite(&h, sizeof(h), 1, p.record);
      p.user_file_ok = true;
    }
  }
  const RecipeRecord rec = make_record(r, stage);
  std::fwrite(&rec, sizeof(rec), 1, p.record);
  std::fflush(p.record);
  ++p.recorded;
}

void lower_thread_priority() {
#if defined(_WIN32)
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__APPLE__)
  // macOS has no gettid() and no per-thread nice; leave the thread as-is.
#else
  setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 5);  // a per-thread nice on Linux
#endif
}

// The workers' copy of a translated shader (waiting for its translation if
// that is still running).
RenderShader* worker_shader(uint64_t hash, bool vertex) {
  Prebuild& p = prebuild();
  const uint64_t id = hash ^ (vertex ? 0x9E3779B97F4A7C15ull : 0);
  {
    std::lock_guard lock(p.m);
    if (const auto it = p.modules.find(id); it != p.modules.end()) return it->second.get();
  }
  std::vector<uint8_t> code;
  auto read = [&] {
    uint32_t cb_bytes = 4096;
    return ge::native_shaders::ReadCached(hash, vertex, code, cb_bytes);
  };
  // On a new install a stage's recipes reach the workers before the load has
  // sent their shaders to translation (load_watch_run): give each shader up to
  // 2 s to be requested, then wait for its translation. A shader that never
  // turns up is remembered, so the next job using it fails at once.
  static std::mutex gone_m;
  static std::unordered_set<uint64_t> gone;
  {
    std::lock_guard lock(gone_m);
    if (gone.count(id)) return nullptr;
  }
  bool have = read() || (ge::native_shaders::Wait(hash) && read());
  for (int tries = 0; !have && tries < 100; ++tries) {
    {
      std::lock_guard lock(p.m);
      if (p.stopping) return nullptr;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    have = read() || (ge::native_shaders::Wait(hash) && read());
  }
  if (!have) {
    std::lock_guard lock(gone_m);
    gone.insert(id);
  }
  {
    std::lock_guard lock(p.m);
    if (!have) return nullptr;  // not translated (yet): handed out again once this run sees it
    if (p.stopping) return nullptr;
    ++p.busy;
  }
  std::unique_ptr<RenderShader> shader = g.device->createShader(
      code.data(), code.size(), "main", g_vulkan ? RenderShaderFormat::SPIRV : RenderShaderFormat::DXIL);
  std::lock_guard lock(p.m);
  --p.busy;
  auto& slot = p.modules[id];
  if (!slot) slot = std::move(shader);
  return slot.get();
}

void prebuild_worker() {
  lower_thread_priority();
  Prebuild& p = prebuild();
  for (;;) {
    std::shared_ptr<PipeJob> job;
    {
      std::unique_lock lock(p.m);
      p.work.wait(lock, [&] { return p.stopping || !p.queue.empty(); });
      if (p.stopping) return;
      job = std::move(p.queue.front());
      p.queue.pop_front();
      job->state = PipeJob::kRunning;
      ++p.running;
    }
    const double t0 = now_ms();
    std::unique_ptr<RenderPipeline> pipe;
    RenderShader* vs = worker_shader(job->r.vs, true);
    RenderShader* ps = vs ? worker_shader(job->r.ps, false) : nullptr;
    if (vs && ps) {
      bool go = false;
      {
        std::lock_guard lock(p.m);
        if (!p.stopping) { ++p.busy; go = true; }
      }
      if (go) {
        PipeDescStorage s;
        pipe = g.device->createGraphicsPipeline(recipe_desc(job->r, vs, ps, job->msaa, s, job->fade_layer));
        if (!pipeline_valid(pipe.get())) pipe.reset();
        std::lock_guard lock(p.m);
        --p.busy;
      }
    }
    {
      std::lock_guard lock(p.m);
      job->ms = now_ms() - t0;
      job->pipeline = std::move(pipe);
      job->state = PipeJob::kDone;
      ++(job->pipeline ? p.built : p.failed);
      p.build_ms += job->ms;
      p.jobs.erase(job->key);
      p.finished.push_back(std::move(job));
      --p.running;
      if (p.queue.empty() && p.running == 0) p.modules.clear();  // nothing left that needs them
    }
    p.done.notify_all();
  }
}

// Exit: no worker may still be using the device when it is destroyed.
void prebuild_stop() {
  Prebuild& p = prebuild();
  std::unique_lock lock(p.m);
  p.stopping = true;
  p.queue.clear();
  p.work.notify_all();
  p.done.wait_for(lock, std::chrono::seconds(3), [&] { return p.busy == 0; });
}

uint64_t fade_pipe_key(const PipeRecipe& r) { return recipe_id(r) ^ 0xFADE1A7E4FADE1A7ull; }

void hand_to_workers(const PipeRecipe& r, bool fade_layer = false) {
  Prebuild& p = prebuild();
  const uint64_t key = fade_layer ? fade_pipe_key(r) : pipe_key(r, g.msaa.sampleCount);
  if (g.pipelines.count(key) || !p.handed.insert(key).second) return;
  auto job = std::make_shared<PipeJob>();
  job->r = r;
  job->msaa = g.msaa;
  job->key = key;
  job->fade_layer = fade_layer;
  {
    std::lock_guard lock(p.m);
    if (p.stopping) return;
    if (!p.threads) {
      int32_t n = REXCVAR_GET(gpu_native_pipeline_threads);
      if (n <= 0) {
        const unsigned hc = std::thread::hardware_concurrency();
        n = hc >= 16 ? 4 : hc >= 8 ? 3 : hc >= 4 ? 2 : 1;  // the Deck (8): 3; shader translation has its own
      }
      p.threads = uint32_t(std::min(n, 8));
      for (uint32_t i = 0; i < p.threads; ++i) std::thread(prebuild_worker).detach();
      std::atexit(prebuild_stop);
    }
    if (p.batch == 0) p.batch_start = now_ms();
    ++p.batch;
    p.jobs[key] = job;
    p.queue.push_back(std::move(job));
  }
  p.work.notify_one();
}

// Every known recipe whose shaders this run has seen (device up, or a new
// sample count).
void prebuild_scan() {
  Prebuild& p = prebuild();
  if (!p.ready) return;
  for (const PipeRecipe& r : p.recipes)
    if (p.live_vs.count(r.vs) && p.live_ps.count(r.ps)) hand_to_workers(r);
}

// The stage changed (checked as the game registers a level's shaders, early in
// its load, and at each frame's first draw): its pipelines go to the workers.
void prebuild_check_stage() {
  Prebuild& p = prebuild();
  const uint32_t stage = g32(0x82423E00u);
  if (stage == p.stage) return;
  p.stage = stage;
  if (!p.ready) return;
  const auto it = p.by_stage.find(stage);
  if (it == p.by_stage.end()) return;
  for (uint32_t index : it->second) hand_to_workers(p.recipes[index]);
  REXKRNL_INFO("GENATIVE stage {}: building its {} remembered pipelines on worker threads", stage, it->second.size());
}

void prebuild_device_ready() {
  Prebuild& p = prebuild();
  if (!REXCVAR_GET(gpu_native_prebuild_pipelines)) return;
  load_recipes();
  p.ready = true;
  p.stage = ~0u;
  prebuild_check_stage();
  prebuild_scan();
}

void pipelines_shader_seen(uint64_t hash, bool vertex) {
  if (!REXCVAR_GET(gpu_native_prebuild_pipelines)) return;
  Prebuild& p = prebuild();
  if (!(vertex ? p.live_vs : p.live_ps).insert(hash).second || !p.ready) return;
  const auto [first, last] = p.by_shader.equal_range(hash);
  for (auto it = first; it != last; ++it) {
    const PipeRecipe& r = p.recipes[it->second];
    if ((vertex ? r.vs : r.ps) == hash && p.live_vs.count(r.vs) && p.live_ps.count(r.ps)) hand_to_workers(r);
  }
}

// Once a frame: pipelines the workers finished go into the game thread's map.
void prebuild_collect() {
  Prebuild& p = prebuild();
  if (p.batch == 0) return;
  std::vector<std::shared_ptr<PipeJob>> got;
  bool idle;
  uint32_t built;
  double build_ms;
  {
    std::lock_guard lock(p.m);
    got.swap(p.finished);
    idle = p.queue.empty() && p.running == 0;
    built = p.built; build_ms = p.build_ms;
  }
  for (const std::shared_ptr<PipeJob>& job : got) {
    if (job->pipeline) {
      g.pipelines.try_emplace(job->key).first->second.pipeline = std::move(job->pipeline);
    } else {
      // Not built there (a shader not translated yet, or creation failed): its
      // draw makes it (and says why), or it is handed out again once both its
      // shaders have been seen.
      p.handed.erase(job->key);
      ++p.missing;
    }
  }
  if (idle) {
    REXKRNL_INFO("GENATIVE pre-built {} pipelines in {:.0f} ms on {} threads (this run: {} built, {} not, {:.0f} ms "
                 "of work; draws waited for {} ({:.1f} ms), took {} back from the queue, built {} unknown ones; {} "
                 "recipes known)",
                 p.batch, now_ms() - p.batch_start, p.threads, built, p.missing, build_ms, p.waits, p.wait_ms,
                 p.taken_over, p.game_thread_builds, p.recipes.size());
    p.batch = 0;
  }
}

// The draw's pipeline from the workers, if they have it: waited for while
// being built; a queued one is taken back (false: build it here).
bool prebuild_take(uint64_t key, std::unique_ptr<RenderPipeline>& out) {
  Prebuild& p = prebuild();
  if (!p.handed.count(key)) return false;
  std::unique_lock lock(p.m);
  if (const auto it = p.jobs.find(key); it != p.jobs.end()) {
    std::shared_ptr<PipeJob> job = it->second;
    if (job->state == PipeJob::kQueued) {
      p.queue.erase(std::find(p.queue.begin(), p.queue.end(), job));
      p.jobs.erase(it);
      ++p.taken_over;
      return false;
    }
    const double t0 = now_ms();
    p.done.wait(lock, [&] { return job->state == PipeJob::kDone; });
    const double waited = now_ms() - t0;
    ++p.waits;
    p.wait_ms += waited;
    g.pipe_ms += waited;  // (the long-frame log's pipeline time on the game thread)
    ++g.pipe_n;
  }
  for (auto it = p.finished.begin(); it != p.finished.end(); ++it) {
    if ((*it)->key != key) continue;
    out = std::move((*it)->pipeline);
    p.finished.erase(it);
    break;
  }
  return out != nullptr;
}

RenderPipeline* pipeline_for(RenderShader* vs, RenderShader* ps, uint64_t vs_hash, uint64_t ps_hash,
                             const std::vector<Element>& els, RenderPrimitiveTopology topo) {
  const PipeRecipe r = make_recipe(vs_hash, ps_hash, els, topo, g.bound_scene, g_draw_state);
  const uint64_t key = pipe_key(r, g.msaa.sampleCount);
  const uint32_t stage = prebuild().stage;
  if (const auto it = g.pipelines.find(key); it != g.pipelines.end()) {
    Native::PipeEntry& e = it->second;
    if (e.stage != stage && e.pipeline) record_recipe(r, stage);  // first use in this stage
    e.stage = stage;
    return e.pipeline.get();  // null: failed before
  }
  std::unique_ptr<RenderPipeline> p;
  if (prebuild_take(key, p)) {
    record_recipe(r, stage);
    Native::PipeEntry& e = g.pipelines[key];
    e.pipeline = std::move(p);
    e.stage = stage;
    return e.pipeline.get();
  }
  PipeDescStorage s;
  const RenderGraphicsPipelineDesc d = recipe_desc(r, vs, ps, g.msaa, s);
  if (REXCVAR_GET(gpu_native_log_creation)) {
    std::string desc;
    for (const RenderInputElement& in : s.inputs)
      desc += fmt::format(" {}{}:slot{}+{}:fmt{}", in.semanticName, in.semanticIndex, in.slotIndex,
                          in.alignedByteOffset, int(in.format));
    desc += fmt::format(" [slot {} stride {}]", s.slot.index, s.slot.stride);
    REXKRNL_INFO("GENATIVE pipeline {:016X} (vs {:016X} ps {:016X}):{}", key, vs_hash, ps_hash, desc);
  }
  const double t0 = now_ms();
  p = g.device->createGraphicsPipeline(d);
  g.pipe_ms += now_ms() - t0;
  ++g.pipe_n;
  drain_debug_messages("pipeline");
  ++prebuild().game_thread_builds;
  if (!pipeline_valid(p.get())) {
    REXKRNL_WARN("GENATIVE pipeline {:016X} failed to create; its draws are skipped", key);
    ge::native_shaders::Refused(vs_hash, true);
    ge::native_shaders::Refused(ps_hash, false);
    p.reset();
  } else {
    record_recipe(r, stage);
  }
  Native::PipeEntry& e = g.pipelines[key];
  e.pipeline = std::move(p);
  e.stage = stage;
  return e.pipeline.get();
}

// --- fading bodies ------------------------------------------------------------
//
// The game draws fading bodies and objects (alpha below 255) first, into a picture
// of their own: colour, depth, and the alpha in stencil. When the scene is done it
// lays that picture over it, tested against the scene's depth. Smoke, glass and
// other blended draws write no depth, so a body behind them landed on top of them.
// Here every blended draw of the scene goes into the bodies' picture as well, tested
// against the bodies' own depth: what is in front of a body covers it there, what is
// behind it does not. Laid over the scene, alpha * (front over body) + (1 - alpha) *
// (front over the rest) is exactly front over (the body over the rest).
// Costs nothing in a frame without fading bodies.
constexpr uint32_t kFadeColorTexture = 0x82F0DF0Cu, kFadeDepthTexture = 0x82F0DD60u;  // sub_82099FC0's resolves

// The bodies' depth was resolved (sub_82099FC0, before the scene).
void fade_begin(uint32_t depth_dest, ResolvedTexture& depth) {
  Native::FadeLayer& f = g.fade;
  f.color_dest = g32(kFadeColorTexture);
  f.depth_dest = depth_dest;
  f.filled = f.shown = false;
  // Nothing else is drawn before it in a frame.
  f.bodies = g.draws != 0 && g.depth_written && g_depth_copy && !f.failed && f.color_dest &&
             REXCVAR_GET(gpu_native_fades_in_order);
  if (f.bodies) depth.depth_used_frame = g.frames + 1;  // copied before the scene's first clear or draw
}

constexpr char kFadeFillVs[] = R"(
float4 main(uint id : SV_VertexID) : SV_Position {
  return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.5, 1.0);
}
)";
constexpr char kFadeFillPs[] = R"(
Texture2D<float4> color : register(t0);
Texture2D<float> depth : register(t1);
struct Out { float4 color : SV_Target0; float depth : SV_Depth; };
Out main(float4 pos : SV_Position) {
  Out o;
  o.color = color.Load(int3(pos.xy, 0));
  o.depth = DEPTH(depth.Load(int3(pos.xy, 0)));
  return o;
}
)";

bool fade_ensure() {
  Native::FadeLayer& f = g.fade;
  if (f.fill) return true;
  if (f.failed) return false;
  f.failed = true;  // until it is up
  RenderDescriptorSetBuilder sb;
  sb.begin();
  sb.addTexture(0);
  sb.addTexture(1);
  sb.end();
  RenderPipelineLayoutBuilder lb;
  lb.begin();
  lb.addDescriptorSet(sb);
  lb.end();
  f.layout = lb.create(g.device.get());
  const RenderShaderFormat format = g_vulkan ? RenderShaderFormat::SPIRV : RenderShaderFormat::DXIL;
  std::vector<uint8_t> code;
  std::string errors;
  if (!ge::native_shaders::CompileDxil(kFadeFillVs, L"vs_6_0", code, errors)) {
    REXKRNL_WARN("GENATIVE fading bodies: {}", errors.substr(0, 300));
    return false;
  }
  f.vs = g.device->createShader(code.data(), code.size(), "main", format);
  const std::string ps = (g_reversed_z ? "#define DEPTH(d) (1.0 - (d))\n" : "#define DEPTH(d) (d)\n") + std::string(kFadeFillPs);
  if (!ge::native_shaders::CompileDxil(ps, L"ps_6_0", code, errors)) {
    REXKRNL_WARN("GENATIVE fading bodies: {}", errors.substr(0, 300));
    return false;
  }
  f.ps = g.device->createShader(code.data(), code.size(), "main", format);
  RenderGraphicsPipelineDesc d;
  d.pipelineLayout = f.layout.get();
  d.vertexShader = f.vs.get();
  d.pixelShader = f.ps.get();
  d.renderTargetFormat[0] = kSceneFormat;
  d.renderTargetBlend[0] = RenderBlendDesc::Copy();
  d.renderTargetCount = 1;
  d.depthTargetFormat = kFadeDepthFormat;
  d.depthEnabled = d.depthWriteEnabled = true;
  d.depthFunction = RenderComparisonFunction::ALWAYS;
  f.fill = g.device->createGraphicsPipeline(d);
  if (!pipeline_valid(f.fill.get())) {
    f.fill.reset();
    REXKRNL_WARN("GENATIVE fading bodies: no pipeline, smoke will not cover them");
    return false;
  }
  f.color = g.device->createTexture(RenderTextureDesc::ColorTarget(g_scene_w, g_scene_h, kSceneFormat));
  f.depth = g.device->createTexture(RenderTextureDesc::DepthTarget(g_scene_w, g_scene_h, kFadeDepthFormat));
  const RenderTexture* c = f.color.get();
  f.fb = g.device->createFramebuffer(RenderFramebufferDesc(&c, 1, f.depth.get()));
  f.failed = false;
  return true;
}

// The bodies' resolved colour and depth into the layer (rects: only there).
void fade_fill(const RenderRect* rects, uint32_t count) {
  Native::FadeLayer& f = g.fade;
  const auto c = g.resolved.find(f.color_dest), d = g.resolved.find(f.depth_dest);
  if (c == g.resolved.end() || !c->second.texture || d == g.resolved.end() || !fade_ensure()) {
    f.bodies = false;
    return;
  }
  if (!f.slot) {
    f.slot = alloc_texture_slot();
    set_texture_slot(f.slot, f.color.get());
  }
  if (!f.slot) { f.bodies = false; return; }  // the table is full
  if (d->second.depth_pending) copy_pending_depth(f.depth_dest, d->second);
  if (!d->second.texture || d->second.span != 0) { f.bodies = false; return; }
  if (!f.set || f.set_color != c->second.texture.get() || f.set_depth != d->second.texture.get() ||
      f.set_made != d->second.made) {
    f.set_made = d->second.made;
    if (f.set) g.retired_sets.push_back({g.frames, std::move(f.set)});
    RenderDescriptorSetBuilder sb;
    sb.begin();
    sb.addTexture(0);
    sb.addTexture(1);
    sb.end();
    f.set = sb.create(g.device.get());
    f.set_color = c->second.texture.get();
    f.set_depth = d->second.texture.get();
    f.set->setTexture(0, f.set_color, RenderTextureLayout::SHADER_READ);
    f.set->setTexture(1, f.set_depth, RenderTextureLayout::SHADER_READ);
  }
  g.cmd->barriers(RenderBarrierStage::GRAPHICS, {RenderTextureBarrier(f.color.get(), RenderTextureLayout::COLOR_WRITE),
                                                 RenderTextureBarrier(f.depth.get(), RenderTextureLayout::DEPTH_WRITE)});
  g.cmd->setFramebuffer(f.fb.get());
  const RenderViewport viewport(0.0f, 0.0f, float(g_scene_w), float(g_scene_h));
  g.cmd->setViewports(&viewport, 1);
  g.cmd->setGraphicsPipelineLayout(f.layout.get());
  g.cmd->setPipeline(f.fill.get());
  g.cmd->setGraphicsDescriptorSet(f.set.get(), 0);
  const RenderRect whole(0, 0, g_scene_w, g_scene_h);
  for (uint32_t i = 0; i < (count ? count : 1u); ++i) {
    g.cmd->setScissors(count ? &rects[i] : &whole, 1);
    g.cmd->drawInstanced(3, 1, 0, 0);
  }
  f.filled = true;
  NTRACE("fading bodies: their picture filled ({} areas)", count);
  g.layout_bound = false;  // the next draw sets its own again
  g.bound_fb = nullptr;
  bind_target();
}

// The scene's depth was cleared there: what the layer holds from before the clear
// (the sky's clouds, drawn first) is behind everything.
void fade_depth_cleared(bool whole, const std::vector<RenderRect>& rects) {
  if (!g.fade.bodies || !g.fade.filled) return;
  if (whole) g.fade.filled = false;  // filled again at the next see-through draw
  else if (!rects.empty()) fade_fill(rects.data(), uint32_t(rects.size()));
}

bool see_through(const DrawState& st) {
  return st.blend && !(st.src == 1 && st.dst == 0) && (st.write_mask & 7) != 0;
}

// Before a draw's own state is set: the layer is made ready if the draw will go into it.
void fade_before_draw() {
  Native::FadeLayer& f = g.fade;
  if (!f.bodies) return;
  for (uint32_t s = 0; s < 4; ++s)
    if (g_textures[s] == f.color_dest) {  // the bodies are laid over the scene now
      f.bodies = false;
      if (!f.filled) return;
      g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(f.color.get(), RenderTextureLayout::SHADER_READ));
      f.shown = true;
      return;
    }
  if (g.bound_scene && !f.filled && see_through(g_draw_state)) fade_fill(nullptr, 0);
}

// The draw just made, again into the bodies' picture (its buffers and constants are still set).
void fade_draw(RenderShader* vs, RenderShader* ps, uint64_t vs_hash, uint64_t ps_hash, const std::vector<Element>& els,
               RenderPrimitiveTopology topo, uint32_t icount) {
  Native::FadeLayer& f = g.fade;
  if (!f.bodies || !f.filled || !g.bound_scene || !see_through(g_draw_state)) return;
  PipeRecipe r = make_recipe(vs_hash, ps_hash, els, topo, true, g_draw_state);
  const uint64_t key = fade_pipe_key(r);
  auto it = g.pipelines.find(key);
  if (it == g.pipelines.end()) {
    Prebuild& p = prebuild();
    const bool asked = !f.asked.insert(key).second;
    // Asked for and no longer with the workers: they could not build it (its shaders were not
    // translated yet, as on a new install), so it is built here, as the scene's own draws are.
    if (p.ready && !(asked && !p.handed.count(key))) {
      // Built on the workers: the draw joins a few frames later instead of holding this one up. The
      // stage's other see-through pipelines follow at once.
      if (!asked) hand_to_workers(r, true);
      if (f.asked_stage != p.stage) {
        f.asked_stage = p.stage;
        if (const auto known = p.by_stage.find(p.stage); known != p.by_stage.end())
          for (uint32_t index : known->second) {
            const PipeRecipe& k = p.recipes[index];
            if (k.scene && k.blend && !(k.src == 1 && k.dst == 0) && (k.write_mask & 7) && p.live_vs.count(k.vs) &&
                p.live_ps.count(k.ps) && f.asked.insert(fade_pipe_key(k)).second)
              hand_to_workers(k, true);
          }
      }
      return;
    }
    PipeDescStorage s;
    std::unique_ptr<RenderPipeline> made = g.device->createGraphicsPipeline(recipe_desc(r, vs, ps, g.msaa, s, true));
    if (!pipeline_valid(made.get())) made.reset();
    it = g.pipelines.try_emplace(key).first;
    it->second.pipeline = std::move(made);
  }
  if (!it->second.pipeline) return;
  NTRACE("fading bodies: draw goes into their picture too");
  g.cmd->setFramebuffer(f.fb.get());
  g.cmd->setPipeline(it->second.pipeline.get());
  g.cmd->drawIndexedInstanced(icount, 1, 0, 0, 0);
  g.cmd->setFramebuffer(g.scene_fb.get());
}

// One draw. indices == nullptr: non-indexed, `count` vertices from `first`.
// up_data != 0: vertices come from guest memory directly (DrawVerticesUP /
// Begin/EndVertices) with stride up_stride, as stream 0.
// idx_addr != 0: indexed draw, `count` indices from guest memory at idx_addr
// (32-bit when idx_wide, else 16-bit), read only when the cached list is stale.
void native_draw(uint32_t dev, uint32_t prim, uint32_t count, const uint32_t* indices,
                 int32_t base_vertex, uint32_t first, uint32_t up_data, uint32_t up_stride,
                 bool restart_16 = true, uint32_t idx_addr = 0, bool idx_wide = false) {
  if (ge::g_hidden_view) { NTRACE("hidden-view draw dropped (player {:08X})", g32(0x82F1FAACu)); return; }
  if (!ensure_device() || count == 0) return;
  begin_frame();
  const double t_start = now_ms();
  struct Total {
    double t0;
    ~Total() { g.sect[4] += now_ms() - t0; }
  } total{t_start};
  const uint32_t vs_obj = g32(dev + kDevVertexShader);
  RenderShader* vs = host_shader(vs_obj, true);
  RenderShader* ps = host_shader(g32(dev + kDevPixelShader), false);
  if (!vs || !ps) {
    NTRACE("skip prim {} n {}: vs {:08X} {} ps {:08X} {}", prim, count, vs_obj, vs != nullptr,
           g32(dev + kDevPixelShader), ps != nullptr);
    if (tracing() && !ps) {
      const uint32_t o = g32(dev + kDevPixelShader);
      std::string w;
      for (uint32_t i = 0; i < 24; ++i) w += fmt::format(" {:08X}", g32(o + i * 4));
      NTRACE("ps object{}", w);
    }
    ++g.skipped; ++g.skip_reason[0]; return;
  }
  {  // gpu_native_skip_ps: leave out draws with that pixel shader (debugging)
    static const std::string skip = REXCVAR_GET(gpu_native_skip_ps);
    if (!skip.empty() && fmt::format("{:016X}", g.shaders[g32(dev + kDevPixelShader)].hash) == skip) return;
  }
  HostShader& vsh = g.shaders[vs_obj];
  if (!vsh.container.empty()) {
    const uint32_t shader_off = __builtin_bswap32(*reinterpret_cast<const uint32_t*>(&vsh.container[24]));
    const uint32_t phys_off = __builtin_bswap32(*reinterpret_cast<const uint32_t*>(&vsh.container[shader_off]));
    const uint32_t live = gpu_view(g32(vs_obj + 32));
    if (live) parse_vertex_inputs(vsh.container, vsh, live + phys_off);
  }
  const bool from_shader = !vsh.inputs.empty();
  const double t_parsed = now_ms();
  g.sect[0] += t_parsed - t_start;
  const uint32_t decl = from_shader ? 0 : g32(dev + kDevVertexDecl);
  std::vector<Element> els = from_shader ? vsh.inputs : read_decl(decl);
  if (els.empty()) {
    static int logged = 0;
    if (logged++ < 4)
      REXKRNL_WARN("GENATIVE empty decl {:08X}: +0 {:08X} +24 {:08X} +28 {:08X} +52 {:08X} {:08X} {:08X}", decl,
                   decl ? g32(decl) : 0, decl ? g32(decl + 24) : 0, decl ? g32(decl + 28) : 0,
                   decl ? g32(decl + 52) : 0, decl ? g32(decl + 56) : 0, decl ? g32(decl + 60) : 0);
    ++g.skipped; ++g.skip_reason[1]; return;
  }

  // Index list (rebased to the vertex range actually used); fans -> lists.
  // Indexed draws keep the converted list on the GPU between frames, checked
  // against an xxHash of the guest indices.
  Native::IndexCacheEntry* ientry = nullptr;
  uint64_t icontent = 0;
  if (idx_addr) {
    const uint32_t bytes = count * (idx_wide ? 4 : 2);
    if (!hash_bytes_seh(idx_addr, bytes, &icontent)) { ++g.skipped; ++g.skip_reason[3]; return; }
    const uint64_t key = XXH3_64bits_withSeed(&idx_addr, 4, (uint64_t(count) << 32) ^ (uint64_t(prim) << 8) ^ idx_wide) ^
                         uint64_t(uint32_t(base_vertex)) * 0x9E3779B97F4A7C15ull;
    ientry = &g.index_cache[key];
    ientry->last_frame = g.frames;
  }
  // A traced frame decodes every draw afresh (the geometry log below needs the indices and vertices).
  const std::string hide = REXCVAR_GET(gpu_native_hide);  // test: see gpu_native_hide
  const bool ihit = !tracing() && hide.empty() && ientry && ientry->buffer && ientry->content == icontent;
  std::vector<uint32_t> idx;
  std::vector<uint32_t> hidden_tris;  // gpu_native_hide's triangles, traced below
  int64_t lo = 0;
  uint32_t vcount = 0, icount = 0;
  RenderPrimitiveTopology topo = RenderPrimitiveTopology::TRIANGLE_LIST;
  if (ihit) {
    lo = ientry->lo; vcount = ientry->vcount; icount = ientry->count; topo = ientry->topo;
  } else {
  if (idx_addr) {
    idx.resize(count);
    for (uint32_t i = 0; i < count; ++i) idx[i] = idx_wide ? g32(idx_addr + i * 4) : g16(idx_addr + i * 2);
  } else if (indices) idx.assign(indices, indices + count);
  else for (uint32_t i = 0; i < count; ++i) idx.push_back(first + i);
  // Everything becomes a triangle (or point/line) list. Index 0xFFFF / 0xFFFFFFFF
  // is the primitive-restart cut (D3DRS_PRIMITIVERESETINDEX): strips and fans
  // restart there, list triangles touching it are dropped.
  const uint32_t restart = ((indices || idx_addr) && restart_16) ? 0xFFFFu : 0xFFFFFFFFu;
  std::vector<uint32_t> list;
  switch (prim) {
    case 4:
      for (size_t i = 0; i + 2 < idx.size(); i += 3)
        if (idx[i] != restart && idx[i + 1] != restart && idx[i + 2] != restart)
          list.insert(list.end(), {idx[i], idx[i + 1], idx[i + 2]});
      break;
    case 5: case 6: {  // fan / strip, split at restart
      size_t start = 0;
      for (size_t i = 0; i <= idx.size(); ++i) {
        if (i < idx.size() && idx[i] != restart) continue;
        for (size_t k = start; k + 2 < i; ++k) {
          if (prim == 5) list.insert(list.end(), {idx[start], idx[k + 1], idx[k + 2]});
          else if (((k - start) & 1) == 0) list.insert(list.end(), {idx[k], idx[k + 1], idx[k + 2]});
          else list.insert(list.end(), {idx[k + 1], idx[k], idx[k + 2]});
        }
        start = i + 1;
      }
      break;
    }
    case 13:  // quad list
      // Split along the 1-3 diagonal, as the classic renderer does (its quad
      // geometry shader emits the strip 0, 1, 3, 2), so a quad that isn't flat
      // or evenly lit shades the same in both.
      for (size_t i = 0; i + 3 < idx.size(); i += 4)
        list.insert(list.end(), {idx[i], idx[i + 1], idx[i + 3], idx[i + 1], idx[i + 2], idx[i + 3]});
      break;
    case 1: topo = RenderPrimitiveTopology::POINT_LIST; list = idx; break;
    case 2: topo = RenderPrimitiveTopology::LINE_LIST; list = idx; break;
    case 3: topo = RenderPrimitiveTopology::LINE_STRIP; list = idx; break;
    default: ++g.skipped; ++g.skip_reason[2]; return;  // rect lists etc.: not yet
  }
  idx.swap(list);
  if (idx.empty()) return;
  if (!hide.empty()) {  // gpu_native_hide: "a-b" draws, or "d:a-b" triangles of draw d
    unsigned d = 0, a = 0, b = 0;
    if (std::sscanf(hide.c_str(), "%u:%u-%u", &d, &a, &b) == 3) {
      if (g.draws == d && prim != 1 && prim != 2 && prim != 3) {
        std::vector<uint32_t> kept;
        hidden_tris.clear();
        for (size_t t = 0; t + 2 < idx.size(); t += 3)
          if (t / 3 < a || t / 3 > b) kept.insert(kept.end(), {idx[t], idx[t + 1], idx[t + 2]});
          else hidden_tris.insert(hidden_tris.end(), {idx[t], idx[t + 1], idx[t + 2]});
        if (kept.empty()) { ++g.draws; return; }
        idx.swap(kept);
      }
    } else if (std::sscanf(hide.c_str(), "%u-%u", &a, &b) == 2 && g.draws >= a && g.draws <= b) {
      ++g.draws;
      return;
    }
  }
  lo = INT64_MAX;
  int64_t hi = INT64_MIN;
  for (uint32_t i : idx) { lo = std::min<int64_t>(lo, int64_t(i) + base_vertex); hi = std::max<int64_t>(hi, int64_t(i) + base_vertex); }
  if (lo < 0 || hi - lo > 1'000'000) { ++g.skipped; ++g.skip_reason[3]; return; }
  vcount = uint32_t(hi - lo + 1);
  icount = uint32_t(idx.size());
  }
  const double t_indexed = now_ms();
  g.sect[1] += t_indexed - t_parsed;

  // Sources per fetch slot / stream. The shader path reads the device's vertex
  // fetch constants (device+1152 + slot*8: physical address | type, size |
  // endian); fetch constants hold physical addresses, which the CPU sees at
  // 0xA0000000+. The declaration path uses SetStreamSource; UP draws read
  // up_data. Everything is decoded into one interleaved host stream.
  std::vector<uint16_t> keys;
  std::vector<Source> sources;
  for (const Element& el : els) {
    if (std::find(keys.begin(), keys.end(), el.stream) != keys.end()) continue;
    keys.push_back(el.stream);
    Source src;
    if (up_data) { src.addr = up_data; src.stride = up_stride; src.endian = 2 | 4; }
    else if (from_shader) {
      const uint32_t d0 = g32(dev + 1152 + el.stream * 8), d1 = g32(dev + 1152 + el.stream * 8 + 4);
      const uint32_t phys = d0 & 0x1FFFFFFCu;
      src.endian = d1 & 3;
      const auto st = vsh.strides.find(el.stream);
      src.stride = st != vsh.strides.end() ? st->second : 0;
      src.addr = cpu_view_of_physical(phys, (uint32_t(lo) + vcount) * src.stride);
    } else if (el.stream < 16 && g_streams[el.stream].vb) {
      const uint32_t vb = g_streams[el.stream].vb;
      src.addr = gpu_view(g32(vb + 24) & ~3u) + g_streams[el.stream].offset;  // 0xE0000000+: 4 KB on, as index buffers
      src.stride = g_streams[el.stream].stride;
      src.endian = g32(vb + 28) & 3;
    }
    if (!src.addr || !src.stride) { ++g.skipped; ++g.skip_reason[4]; return; }
    sources.push_back(src);
  }
  std::vector<HostFmt> hfmts;
  std::vector<uint32_t> hoffsets;
  uint32_t host_stride = 0;
  for (const Element& el : els) {
    hfmts.push_back(host_format(el));
    hoffsets.push_back(host_stride);
    host_stride += hfmts.back().size;
  }
  // Textures first (their uploads may flush the ring), then room for this
  // draw's vertices, indices and constants in one go.
  for (uint32_t s = 0; s < 16; ++s) {
    texture_slot(g_textures[s], true);
    volume_slot(g_textures[s], true);
  }
  for (uint32_t s = 0; s < 16; ++s)
    if (texture_pending(g_textures[s])) { ++g.skipped; ++g.skip_reason[6]; return; }
  ensure_room(uint64_t(host_stride) * vcount + uint64_t(icount) * 4 + 16384);
  // Static geometry is decoded once and kept in a GPU buffer, found again by
  // the draw's layout and source range and checked against an xxHash of the
  // guest bytes (decoding every draw every frame cost ~47 ms a frame in Dam).
  // Data that keeps changing, and UP draws, go through the upload ring.
  const uint64_t vbytes = uint64_t(host_stride) * vcount;
  uint64_t layout = XXH3_64bits(sources.data(), sources.size() * sizeof(Source));
  for (const Element& el : els)  // field by field: Element has a padding byte
    layout = layout * 0x100000001B3ull ^ (uint64_t(el.stream) | uint64_t(el.offset) << 16 | uint64_t(el.type) << 32) ^
             (uint64_t(el.usage) << 8 | el.index | uint64_t(uint8_t(el.exp)) << 16 | uint64_t(el.swizzle) << 24) *
                 0xC2B2AE3D27D4EB4Full;
  layout ^= (uint64_t(lo) << 32 | vcount) * 0x9E3779B97F4A7C15ull;
  Native::VertexCacheEntry* entry = up_data ? nullptr : &g.vertex_cache[layout];
  uint64_t content = 0;
  const double t_h = now_ms();
  const bool hashed = !entry || hash_sources_seh(sources.data(), sources.size(), uint32_t(lo), vcount, &content);
  g.hash_ms += now_ms() - t_h;
  if (!hashed) {
    ++g.skipped; ++g.skip_reason[4]; return;
  }
  RenderBufferReference vref;
  const bool hit = !tracing() && entry && entry->buffer && entry->content == content;
  if (entry) entry->last_frame = g.frames;
  if (hit) ++g.vcache_hits; else ++g.vcache_misses;
  const uint64_t voff = hit ? 0 : upload_alloc(vbytes, 16);
  if (voff == UINT64_MAX) return;
  const double t_vd = now_ms();
  const bool decoded = hit || decode_vertices(els.data(), els.size(), sources.data(), keys.data(), keys.size(),
                                              uint32_t(lo), vcount, g.upload_ptr + voff, host_stride, hfmts.data(),
                                              hoffsets.data());
  g.vdecode_ms += now_ms() - t_vd;
  if (!decoded) {
    static int logged = 0;
    if (logged++ < 8)
      REXKRNL_WARN("GENATIVE vertex read faulted: {} sources, first {:08X} stride {} endian {}, vertices {}..{} ({})",
                   sources.size(), sources[0].addr, sources[0].stride, sources[0].endian, lo, lo + vcount - 1,
                   up_data ? "UP" : from_shader ? "fetch" : "decl");
    ++g.skipped; ++g.skip_reason[4];
    return;
  }
  if (hit) {
    vref = RenderBufferReference(entry->buffer.buffer, entry->buffer.offset);
  } else if (entry && (!entry->buffer || entry->misses < 4)) {
    if (entry->buffer) ++entry->misses;
    if (!entry->buffer || entry->capacity < vbytes) {
      retire(g.vertex_pool, entry->buffer);
      entry->buffer = pool_alloc(g.vertex_pool, vbytes);
      entry->capacity = class_bytes(entry->buffer.size_class);
    }
    g.cmd->barriers(RenderBarrierStage::COPY, RenderBufferBarrier(entry->buffer.buffer, RenderBufferAccess::WRITE));
    g.cmd->copyBufferRegion(RenderBufferReference(entry->buffer.buffer, entry->buffer.offset),
                            RenderBufferReference(g.upload.get(), voff), vbytes);
    g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderBufferBarrier(entry->buffer.buffer, RenderBufferAccess::READ));
    entry->content = content;
    vref = RenderBufferReference(entry->buffer.buffer, entry->buffer.offset);
  } else {
    vref = RenderBufferReference(g.upload.get(), voff);
  }
  const double t_decoded = now_ms();
  g.sect[2] += t_decoded - t_indexed;
  std::vector<RenderInputSlot> slots{RenderInputSlot(0, host_stride)};
  std::vector<RenderVertexBufferView> views{RenderVertexBufferView(vref, uint32_t(vbytes))};
  RenderBufferReference iref;
  if (ihit) {
    iref = RenderBufferReference(ientry->buffer.buffer, ientry->buffer.offset);
  } else {
    const uint64_t ibytes = uint64_t(icount) * (vcount < 0xFFFF ? 2 : 4);
    const uint64_t ioff = upload_alloc(ibytes, 16);
    if (ioff == UINT64_MAX) return;
    if (vcount < 0xFFFF) {  // rebased indices fit 16 bits: half the size and bandwidth
      uint16_t* id = reinterpret_cast<uint16_t*>(g.upload_ptr + ioff);
      for (size_t i = 0; i < idx.size(); ++i) id[i] = uint16_t(int64_t(idx[i]) + base_vertex - lo);
    } else {
      uint32_t* id = reinterpret_cast<uint32_t*>(g.upload_ptr + ioff);
      for (size_t i = 0; i < idx.size(); ++i) id[i] = uint32_t(int64_t(idx[i]) + base_vertex - lo);
    }
    if (ientry && (!ientry->buffer || ientry->misses < 4)) {
      if (ientry->buffer) ++ientry->misses;
      if (!ientry->buffer || ientry->capacity < ibytes) {
        retire(g.index_pool, ientry->buffer);
        ientry->buffer = pool_alloc(g.index_pool, ibytes);
        ientry->capacity = class_bytes(ientry->buffer.size_class);
      }
      g.cmd->barriers(RenderBarrierStage::COPY, RenderBufferBarrier(ientry->buffer.buffer, RenderBufferAccess::WRITE));
      g.cmd->copyBufferRegion(RenderBufferReference(ientry->buffer.buffer, ientry->buffer.offset),
                              RenderBufferReference(g.upload.get(), ioff), ibytes);
      g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderBufferBarrier(ientry->buffer.buffer, RenderBufferAccess::READ));
      ientry->content = icontent; ientry->lo = lo; ientry->vcount = vcount; ientry->count = icount; ientry->topo = topo;
      iref = RenderBufferReference(ientry->buffer.buffer, ientry->buffer.offset);
    } else {
      iref = RenderBufferReference(g.upload.get(), ioff);
    }
  }

  g_spec_bits = 2;
  for (const Element& el : els) {
    uint32_t cb = 4;
    (void)cb;
    if ((el.usage == 3 || el.usage == 6 || el.usage == 7) && ((el.type & 0x3F) == 16 || (el.type & 0x3F) == 17))
      g_spec_bits |= 1;
  }
  g_draw_state = read_state(dev);
  bind_target();
  fade_before_draw();
  g.draws_since_resolve = true;
  if (g.bound_scene && ((g_draw_state.z_enable && g_draw_state.z_write) || g_draw_state.writes_stencil())) {
    depth_will_change();
    g.depth_written = true;
    ++g.depth_gen;
  }
  RenderPipeline* pipe = pipeline_for(vs, ps, vsh.hash, g.shaders[g32(dev + kDevPixelShader)].hash, els, topo);
  if (!pipe) { ++g.skipped; ++g.skip_reason[5]; return; }
  g_vs_cb_bytes = g.shaders[vs_obj].cb_bytes;
  g_ps_cb_bytes = g.shaders[g32(dev + kDevPixelShader)].cb_bytes;
  if (g_interp.on) {  // Frame Smoothing: what pairs this draw with the last frame's
    g_interp.next = {};
    g_interp.next.vs = vsh.hash;
    g_interp.next.ps = g.shaders[g32(dev + kDevPixelShader)].hash;
    g_interp.next.prim = prim;
    g_interp.next.count = count;
    g_interp.next.tex0 = g_textures[0];
    g_interp.next.up = up_data != 0;
    uint32_t vph = 0x811C9DC5u;  // (FNV-1a over the viewport's x, y, width, height as the game set them)
    for (uint32_t i = 0; i < 4; ++i) vph = (vph ^ g32(dev + kDevViewport + i * 4)) * 0x01000193u;
    g_interp.next.vp = vph;
    std::memcpy(g_interp.next.regs, vsh.regs, sizeof(g_interp.next.regs));
    g_interp.next.skin = vsh.skin;
    g_interp.next.skin_n = vsh.skin_n;
    g_interp.next_pending = true;
  }
  set_common_state(dev);
  g_interp.next_pending = false;
  if (tracing()) {
    const DrawState& st = g_draw_state;
    std::string tex;
    for (uint32_t t = 0; t < 8; ++t)
      if (g_textures[t]) tex += fmt::format(" s{}={:08X}->{} sign {:02X} fmt {}", t, g_textures[t], texture_slot(g_textures[t]), (g32(dev + 1152 + t * 24) >> 2) & 0xFF, g32(dev + 1152 + t * 24 + 4) & 0x3F);
    NTRACE("draw#{} prim {} n {} verts {} vs {:016X} ps {:016X} z {}{} f{} cull {} blend {} {}/{}/{} mask {:X} at {} {}{} "
           "| rt {:08X} depth {:08X} {} | stencil {:08X} ref {} masks {:02X}/{:02X}",
           g.draws, prim, count, vcount, g.shaders[vs_obj].hash, g.shaders[g32(dev + kDevPixelShader)].hash,
           st.z_enable, st.z_write ? "w" : "", st.z_func, st.cull, st.blend, st.src, st.dst, st.op, st.write_mask,
           st.alpha_test, st.alpha_func, tex, g.guest_rt, g.guest_depth, g.bound_scene ? "scene" : "single-sample",
           st.stencil_ctl, st.stencil_ref, st.stencil_read, st.stencil_write);
    float vp[6];
    for (int i = 0; i < 6; ++i) { const uint32_t u = g32(dev + kDevViewport + i * 4); std::memcpy(&vp[i], &u, 4); }
    const float* p0 = reinterpret_cast<const float*>(g.upload_ptr + voff);
    NTRACE("  player {:08X}", g32(0x82F1FAACu));
    NTRACE("  vte {:X} viewport {} {} {} {} {} {} pos0 {} {} {} {} (el0 usage {} fmt {})", g32(dev + 10572), vp[0], vp[1],
           vp[2], vp[3], vp[4], vp[5], p0[0], p0[1], p0[2], p0[3], els[0].usage, els[0].type & 0x3F);
    float vps[2], gb[4];
    for (int i = 0; i < 2; ++i) { const uint32_t u = g32(dev + 10504 + i * 8); std::memcpy(&vps[i], &u, 4); }
    for (int i = 0; i < 4; ++i) { const uint32_t u = g32(dev + kDevVtxCntl + 4 + i * 4); std::memcpy(&gb[i], &u, 4); }
    NTRACE("  vport scale {} {} | line {:X} aa {:X} vtx_cntl {:X} gb {} {} {} {} | copy {:X} {:08X}", vps[0], vps[1],
           g32(dev + kDevVtxCntl - 8), g32(dev + kDevVtxCntl - 4), g32(dev + kDevVtxCntl), gb[0], gb[1], gb[2], gb[3],
           g32(dev + kDevVtxCntl + 0x16 * 4), g32(dev + kDevVtxCntl + 0x17 * 4));
    std::string e;
    for (size_t i = 0; i < els.size() * std::min<size_t>(vcount, 4); ++i) {
      const float* v = p0 + i * 4;
      if (i % els.size() == 0 && i) e += " |";
      const Element& el = els[i % els.size()];
      e += fmt::format(" [u{}.{} t{:X} exp{} off{} = {:.3f} {:.3f} {:.3f} {:.3f}]", el.usage, el.index,
                       el.type, int(el.exp), el.offset, v[0], v[1], v[2], v[3]);
    }
    NTRACE("  elements{} {}", e, from_shader ? "fetch" : "decl");
    std::string raw;
    for (uint32_t i = 0; !sources.empty() && i < 8; ++i)
      raw += fmt::format(" {:08X}", g32(sources[0].addr + uint32_t(lo) * sources[0].stride + i * 4));
    NTRACE("  source0 {:08X} stride {} endian {} {} first vertex:{}", sources[0].addr, sources[0].stride,
           sources[0].endian, up_data ? "UP" : "", raw);
    // Stretched triangles (one edge far longer than the draw's usual edge):
    // a vertex out of place in the data, e.g. a spike across the sky.
    size_t pe = els.size();
    for (size_t e = 0; e < els.size(); ++e)
      if (els[e].usage == 0 && hfmts[e].size >= 12 && pe == els.size()) pe = e;
    // Triangles hidden by gpu_native_hide, with their vertices' guest addresses.
    if (pe < els.size() && !sources.empty())
      for (size_t t = 0; t + 2 < hidden_tris.size(); t += 3) {
        uint32_t src_addr = 0, src_stride = 0;
        for (size_t k = 0; k < keys.size(); ++k)
          if (keys[k] == els[pe].stream) { src_addr = sources[k].addr; src_stride = sources[k].stride; }
        std::string vs;
        for (int k = 0; k < 3; ++k) {
          const uint32_t gv = uint32_t(int64_t(hidden_tris[t + k]) + base_vertex);
          const uint32_t ga = src_addr ? src_addr + gv * src_stride + els[pe].offset : 0;
          vs += fmt::format(" v{} at {:08X}: {:08X} {:08X} {:08X}", gv, ga, ga ? g32(ga) : 0, ga ? g32(ga + 4) : 0,
                            ga ? g32(ga + 8) : 0);
        }
        NTRACE("  HIDDEN tri of draw#{}:{}", g.draws, vs);
      }
    if (pe < els.size() && topo == RenderPrimitiveTopology::TRIANGLE_LIST && idx.size() >= 3) {
      auto pos = [&](uint32_t i) {
        const float* f = reinterpret_cast<const float*>(g.upload_ptr + voff +
                                                        uint64_t(int64_t(i) + base_vertex - lo) * host_stride +
                                                        hoffsets[pe]);
        return std::array<float, 3>{f[0], f[1], f[2]};
      };
      auto dist = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
      };
      std::vector<float> edges;
      for (size_t t = 0; t + 2 < idx.size(); t += 3)
        for (int k = 0; k < 3; ++k) edges.push_back(dist(pos(idx[t + k]), pos(idx[t + (k + 1) % 3])));
      std::vector<float> sorted = edges;
      std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
      const float median = std::max(sorted[sorted.size() / 2], 1e-3f);
      int reported = 0;
      uint32_t src_addr = 0, src_stride = 0;
      for (size_t k = 0; k < keys.size(); ++k)
        if (keys[k] == els[pe].stream) { src_addr = sources[k].addr; src_stride = sources[k].stride; }
      for (size_t t = 0; t + 2 < idx.size() && reported < 8; t += 3) {
        const float m = std::max({edges[t], edges[t + 1], edges[t + 2]});
        if (m < median * 8.0f) continue;
        ++reported;
        std::string vs;
        for (int k = 0; k < 3; ++k) {
          const auto q = pos(idx[t + k]);
          const uint32_t gv = uint32_t(int64_t(idx[t + k]) + base_vertex);
          const uint32_t ga = src_addr ? src_addr + gv * src_stride + els[pe].offset : 0;
          vs += fmt::format(" v{} ({:.1f} {:.1f} {:.1f}) at {:08X}: {:08X} {:08X} {:08X}", gv, q[0], q[1], q[2], ga,
                            ga ? g32(ga) : 0, ga ? g32(ga + 4) : 0, ga ? g32(ga + 8) : 0);
        }
        NTRACE("  STRETCHED tri {} of draw#{}: longest edge {:.1f} vs median {:.1f}, fmt {:X}:{}", t / 3, g.draws, m,
               median, els[pe].type, vs);
      }
    }
  }
  g.cmd->setPipeline(pipe);
  if (g.bound_scene && g_draw_state.stencil_ctl) g.cmd->setStencilReference(g_draw_state.stencil_ref);
  g.cmd->setVertexBuffers(0, views.data(), uint32_t(views.size()), slots.data());
  const bool narrow = vcount < 0xFFFF;
  RenderIndexBufferView ib(iref, icount * (narrow ? 2 : 4), narrow ? RenderFormat::R16_UINT : RenderFormat::R32_UINT);
  g.cmd->setIndexBuffer(&ib);
  g.cmd->drawIndexedInstanced(icount, 1, 0, 0, 0);
  if (g.fade.bodies) fade_draw(vs, ps, vsh.hash, g.shaders[g32(dev + kDevPixelShader)].hash, els, topo, icount);
  if (g.prof_active)
    prof_mark(fmt::format("draw#{} prim {} idx {} verts {} vs {:016X} ps {:016X} blend {}", g.draws, prim, icount, vcount,
                          g.shaders[vs_obj].hash, g.shaders[g32(dev + kDevPixelShader)].hash, g_draw_state.blend));
  ++g.draws;
}

// Scene -> a single-sampled texture of the same size and format: a copy, or
// a resolve (sample average) when the scene is multisampled.
void copy_scene_to(RenderTexture* dst) {
  if (g.msaa.sampleCount == RenderSampleCount::COUNT_1) {
    g.cmd->barriers(RenderBarrierStage::COPY, {RenderTextureBarrier(g.scene.get(), RenderTextureLayout::COPY_SOURCE),
                                               RenderTextureBarrier(dst, RenderTextureLayout::COPY_DEST)});
    g.cmd->copyTexture(dst, g.scene.get());
  } else {
    g.cmd->barriers(RenderBarrierStage::COPY, {RenderTextureBarrier(g.scene.get(), RenderTextureLayout::RESOLVE_SOURCE),
                                               RenderTextureBarrier(dst, RenderTextureLayout::RESOLVE_DEST)});
    g.cmd->resolveTexture(dst, g.scene.get());
  }
}

// Paced presents (gpu_native_pace): like the SDK presenter's pacing, each frame
// is presented at a fixed moment instead of whenever the game thread gets to
// Swap. Without a GPU plugin there is no guest vblank tick to anchor to, so the
// moments run on the game's own frame period (smoothed from Swap arrivals) and
// sit gpu_native_pace_margin_us after the typical arrival; a slow phase lock
// keeps them there. Frames arriving after their moment present at once (and
// the schedule re-anchors after a real hitch).
void precise_wait_until(double target_ms) {
  const double ahead = 0.7;
  const double now = now_ms();
#if defined(_WIN32)
  // One timer per thread: the game thread (pace_present) and Frame Smoothing's present thread wait
  // at once, and a shared timer's due time would be overwritten by the other.
  thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
  if (timer && target_ms - now > ahead) {
    LARGE_INTEGER due;
    due.QuadPart = -int64_t((target_ms - now - ahead) * 10000.0);
    if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, INFINITE);
  }
#else
  if (target_ms - now > ahead) PreciseSleepMicroseconds(uint64_t((target_ms - now - ahead) * 1000.0));
#endif
  while (now_ms() < target_ms) std::this_thread::yield();
}

// Returns the moment the frame is presented (now if not paced). `wait` false (Frame Smoothing: the
// present thread waits instead): the moment only, the game thread goes on.
double pace_present(bool wait = true) {
  const double now = now_ms();
  if (g.pace_last_arrival > 0) {
    const double iv = now - g.pace_last_arrival;
    if (iv > 12.0 && iv < 22.0) g.pace_period += (iv - g.pace_period) * 0.01;
  }
  g.pace_last_arrival = now;
  if (!REXCVAR_GET(gpu_native_pace)) { g.pace_waited_ms = 0; return now; }
  const double margin = REXCVAR_GET(gpu_native_pace_margin_us) / 1000.0;
  double target = g.pace_next;
  if (target <= 0 || now > target + g.pace_period * 0.5 || target - now > g.pace_period * 1.5) {
    target = now + margin;  // (re)anchor
  } else {
    target += (now + margin - target) * 0.02;  // keep the moment `margin` after the usual arrival
  }
  g.pace_waited_ms = wait ? std::max(0.0, target - now) : 0.0;
  if (wait && target > now) precise_wait_until(target);
  g.pace_next = std::max(target, now) + g.pace_period;
  return std::max(target, now);
}

// Present-to-present intervals and the game's sim steps per frame, for the
// frame stats line (double steps as in the 0.9.6c "ge frames" line).
void note_present() {
  const double now = now_ms();
  g_last_present_ms.store(now);
  g_present_count.fetch_add(1);
  if (const int at = REXCVAR_GET(gpu_native_test_remove); g_vulkan && at > 0 && g_present_count.load() >= uint64_t(at)) {
    // Test: a lost Vulkan device. The game's thread waits for good for a frame that never ends, as after a
    // refused submit; the watchdog has to restart the game.
    REXKRNL_WARN("GENATIVE test: acting as if the graphics device was lost (Vulkan)");
    rex::FlushLogging();
    VkDevice dev = static_cast<VulkanDevice*>(g.device.get())->vk;
    VkFenceCreateInfo info = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence never = VK_NULL_HANDLE;
    plume::VulkanDeviceLost = true;
    if (vkCreateFence(dev, &info, nullptr, &never) == VK_SUCCESS) vkWaitForFences(dev, 1, &never, VK_TRUE, UINT64_MAX);
  }
  if (g.pace_last_present > 0) g.present_intervals.push_back(now - g.pace_last_present);
  g.pace_last_present = now;
  g.pace_wait_sum += g.pace_waited_ms;
  const uint32_t counter = g32(0x8308851Cu);
  if (g.last_counter && counter - g.last_counter >= 2 && counter - g.last_counter < 4 && !g.present_intervals.empty() &&
      g.present_intervals.back() < 20.0)
    ++g.double_steps;
  g.last_counter = counter;
}

// Hidden warm-up of the other graphics mode. The first switch (F / RB) in a
// level drew the other mode's models and textures for the first time, all in
// one frame (a 30-65 ms hitch). Once per stage, when it first draws a real
// scene, two frames are drawn in the other mode and not shown, so that work is
// done while the level starts. The game copies its graphics setting into the
// render flag every frame (sub_82099708, from the main loop); those two frames
// the copy is inverted afterwards.
struct ModeWarm {
  uint32_t stage = 0;
  bool done = true;
  int left = 0;  // frames still to draw in the other mode (and hide)
} g_mode_warm;
constexpr uint32_t kRenderModeFlag = 0x82F0DF11u;  // 1 = classic graphics
constexpr uint32_t kFrontEndStage = 90u;
constexpr int kWarmFrames = 2;
constexpr uint32_t kWarmMinDraws = 100;  // a level scene, not a loading picture

// Test screenshots (gpu_native_screenshot): the picture Swap was given (the
// game's final 1280x720-times-scale image, before the presenter scales it and
// draws the PC menus) is copied to a readback buffer in this frame's command
// list, then written as a 24-bit BMP once the frame's fence passes. Works on
// D3D12 and Vulkan, under Wine/Proton too, where desktop screenshots from a
// remote shell are refused.
struct ScreenshotJob {
  std::unique_ptr<RenderBuffer> buffer;
  uint64_t bytes = 0;
  std::string name;
  uint32_t w = 0, h = 0, row = 0;  // row = texels per buffer row (256-byte aligned)
  bool pending = false;
} g_shot;

void screenshot_record() {
  const std::string name = REXCVAR_GET(gpu_native_screenshot);
  if (name.empty() || g_shot.pending) return;
  const auto front = g.resolved.find(g.front_buffer);
  if (front == g.resolved.end() || !front->second.texture) return;  // try again next frame
  rex::cvar::SetFlagByName("gpu_native_screenshot", "");
  g_shot.name.clear();
  for (char c : name)  // a file name only
    g_shot.name += (std::isalnum(uint8_t(c)) || c == '-' || c == '_') ? c : '_';
  g_shot.w = g_scene_w;
  g_shot.h = g_scene_h;
  g_shot.row = (g_shot.w + 63) & ~63u;
  const uint64_t bytes = uint64_t(g_shot.row) * g_shot.h * 4;
  if (!g_shot.buffer || g_shot.bytes != bytes) {
    g_shot.buffer = g.device->createBuffer(RenderBufferDesc::ReadbackBuffer(bytes));
    g_shot.bytes = bytes;
  }
  RenderTexture* src = front->second.texture.get();
  g.cmd->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(src, RenderTextureLayout::COPY_SOURCE));
  // Texture -> buffer straight through the API: Plume's copyTextureRegion only
  // copies buffer -> texture (on D3D12 it reads the destination as a texture).
  if (g_vulkan) {
    VkBufferImageCopy region{};
    region.bufferRowLength = g_shot.row;
    region.bufferImageHeight = g_shot.h;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {g_shot.w, g_shot.h, 1};
    VkCommandBuffer cb = static_cast<VulkanCommandList*>(real_cmd())->vk;
    vkCmdCopyImageToBuffer(cb, static_cast<VulkanTexture*>(src)->vk, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           static_cast<VulkanBuffer*>(g_shot.buffer.get())->vk, 1, &region);
    VkMemoryBarrier to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, nullptr, 0,
                         nullptr);
  } else {
#if GE_NATIVE_D3D12
    D3D12_TEXTURE_COPY_LOCATION dst{}, from{};
    dst.pResource = static_cast<D3D12Buffer*>(g_shot.buffer.get())->d3d;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, g_shot.w, g_shot.h, 1, g_shot.row * 4};
    from.pResource = static_cast<D3D12Texture*>(src)->d3d;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    from.SubresourceIndex = 0;
    static_cast<D3D12CommandList*>(real_cmd())->d3d->CopyTextureRegion(&dst, 0, 0, 0, &from, nullptr);
#endif
  }
  g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(src, RenderTextureLayout::SHADER_READ));
  g_shot.pending = true;
}

// A 24-bit BMP from B8G8R8A8 rows of `row` texels.
bool write_bmp(const std::wstring& path, const uint8_t* px, uint32_t w, uint32_t h, uint32_t row) {
  FILE* f = _wfopen(path.c_str(), L"wb");
  if (!f) return false;
  const uint32_t line = (w * 3 + 3) & ~3u, image = line * h;
  uint8_t hd[54] = {'B', 'M'};
  auto put = [&](int at, uint32_t v) { std::memcpy(hd + at, &v, 4); };
  put(2, 54 + image); put(10, 54); put(14, 40); put(18, w); put(22, uint32_t(-int32_t(h)));
  hd[26] = 1; hd[28] = 24; put(34, image);
  std::fwrite(hd, 1, 54, f);
  std::vector<uint8_t> out(line, 0);
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t* src = px + size_t(y) * row * 4;  // B8G8R8A8: BMP's own order
    for (uint32_t x = 0; x < w; ++x) std::memcpy(&out[x * 3], src + x * 4, 3);
    std::fwrite(out.data(), 1, line, f);
  }
  std::fclose(f);
  return true;
}

// After the frame is submitted: waits for it (once) and writes the file.
void screenshot_write() {
  if (!g_shot.pending) return;
  g_shot.pending = false;
  if (g_vulkan) {
    // Wait without resetting: Plume's Vulkan wait resets the fence, which the
    // presenter hand-off worker (present_to_presenter_vk) and the next use of
    // this slot still wait for.
    VkFence fence = static_cast<VulkanCommandFence*>(g.fence)->vk;
    vkWaitForFences(static_cast<VulkanDevice*>(g.device.get())->vk, 1, &fence, VK_TRUE, UINT64_MAX);
  } else if (g.pending[g.slot]) {
    g.queue->waitForCommandFence(g.fence);  // D3D12: an auto-reset event, waited for once
    g.pending[g.slot] = false;
  }
  const std::wstring dir = exe_dir() + L"\\screenshots";
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring path = dir + L"\\" + std::wstring(g_shot.name.begin(), g_shot.name.end()) + L".bmp";
  const uint8_t* px = static_cast<const uint8_t*>(g_shot.buffer->map());
  if (px && g_vulkan) {  // host-cached memory may not be coherent
    auto* vb = static_cast<VulkanBuffer*>(g_shot.buffer.get());
    vmaInvalidateAllocation(static_cast<VulkanDevice*>(g.device.get())->allocator, vb->allocation, 0, VK_WHOLE_SIZE);
  }
  const bool saved = px && write_bmp(path, px, g_shot.w, g_shot.h, g_shot.row);
  if (px) g_shot.buffer->unmap();
  REXKRNL_INFO("GENATIVE screenshot {}: {}", saved ? "saved" : "FAILED", std::string(path.begin(), path.end()));
}

// --- Frame interpolation: pairing, blending and the replay (see RecList) ----------------------

uint64_t interp_key(const InterpDraw& d) {
  uint64_t k = d.vs * 0x9E3779B97F4A7C15ull ^ (d.ps + 0x632BE59BD9B4E019ull);
  k ^= (uint64_t(d.prim) << 56) ^ (uint64_t(d.count) << 24) ^ uint64_t(d.tex0) * 0xC2B2AE3D27D4EB4Full;
  // The viewport too: each view draws the same models with its own camera.
  k ^= uint64_t(d.vp) * 0x165667B19E3779F9ull;
  return d.up ? ~k : k;  // (UP draws never pair with the others)
}

// The registers a draw is matched by (interp_distance): a skinned model's own matrix, the first of its
// c_skinning, else the first 9 (their matrices' translations dominate). first: the first float.
inline void interp_match_range(const InterpDraw& d, size_t* first, size_t* n) {
  *first = d.skin_n ? size_t(d.skin) * 4 : 0;
  *n = std::min<size_t>(d.c.size() > *first ? d.c.size() - *first : 0, d.skin_n ? 12 : InterpDraw::kMatchFloats);
}

// How far apart two draws' constants are, for draws that share a key: the registers of
// interp_match_range that the vertex shader declares (the others hold whatever an earlier draw left
// there). The last frame's draw is first moved on by its own last change (InterpDraw::v), so a steady
// turn doesn't count: while the camera turns, a far object's constants change more in a frame than the
// gap to the next one of its kind (Surface 1's trees), and without this it would pair with its
// neighbour and slide between the two in the pictures.
float interp_distance(const InterpDraw& a, const InterpDraw& b) {
  if (a.c.size() != b.c.size()) return std::numeric_limits<float>::infinity();
  size_t first, n;
  interp_match_range(b, &first, &n);
  const bool moving = a.vn == n;
  float d2 = 0;
  for (size_t j = 0; j < n; ++j) {
    if (!b.declares(uint32_t((first + j) / 4))) continue;
    const float d = b.c[first + j] - (moving ? a.c[first + j] + a.v[j] : a.c[first + j]);
    if (std::isfinite(d)) d2 += d * d;
  }
  return d2;
}

// Where the camera is in a UP draw's own space (its worldViewProj, c0-c3: the point its x, y and w rows
// take to 0), and that space's scale (the w row's length). It moves only as the camera walks, however
// fast it turns. False for a flat matrix (the HUD's).
bool interp_eye(const InterpDraw& d, std::array<float, 4>& eye) {
  if (d.c.size() < 16 || !d.declares(0) || !d.declares(3)) return false;
  const float *x = &d.c[0], *y = &d.c[4], *w = &d.c[12];
  const double cx[3] = {double(y[1]) * w[2] - double(y[2]) * w[1], double(y[2]) * w[0] - double(y[0]) * w[2],
                        double(y[0]) * w[1] - double(y[1]) * w[0]};
  const double cy[3] = {double(w[1]) * x[2] - double(w[2]) * x[1], double(w[2]) * x[0] - double(w[0]) * x[2],
                        double(w[0]) * x[1] - double(w[1]) * x[0]};
  const double cw[3] = {double(x[1]) * y[2] - double(x[2]) * y[1], double(x[2]) * y[0] - double(x[0]) * y[2],
                        double(x[0]) * y[1] - double(x[1]) * y[0]};
  const double det = x[0] * cx[0] + x[1] * cx[1] + x[2] * cx[2];
  auto len = [](const float* r) { return std::sqrt(double(r[0]) * r[0] + double(r[1]) * r[1] + double(r[2]) * r[2]); };
  const double size = len(x) * len(y) * len(w);
  if (!(size > 0) || !(std::fabs(det) > 1e-3 * size)) return false;
  for (int k = 0; k < 3; ++k) eye[k] = float(-(cx[k] * x[3] + cy[k] * y[3] + cw[k] * w[3]) / det);
  eye[3] = float(len(w));
  return true;
}

// Each of this frame's draws' partner in the last frame (UINT32_MAX: none), by key. A key's only draw
// pairs with the last frame's only one; when several draws share a key (one guard type, pickups,
// glass), they pair by the nearest constants (greedy: the closest pairs first), not by draw order -
// one of them culled or added earlier in the order would otherwise shift every later one onto
// another's partner and blend two guards into a ghost between them. With as many as the last frame
// they pair in draw order unless that is far worse than the nearest pairs (see below). (Over 64 x 64
// draws in a key: draw order.) Reused buffers: no allocation a frame.
void interp_match(std::vector<uint32_t>& partner) {
  Interp& I = g_interp;
  static std::vector<std::pair<uint64_t, uint32_t>> pk, ck;  // (key, index), sorted
  static std::vector<std::tuple<float, uint32_t, uint32_t>> cand;
  static std::vector<uint8_t> taken;
  pk.clear();
  ck.clear();
  for (uint32_t i = 0; i < I.prev.size(); ++i) pk.emplace_back(interp_key(I.prev[i]), i);
  for (uint32_t i = 0; i < I.cur.size(); ++i) ck.emplace_back(interp_key(I.cur[i]), i);
  std::sort(pk.begin(), pk.end());
  std::sort(ck.begin(), ck.end());
  partner.assign(I.cur.size(), UINT32_MAX);
  taken.assign(I.prev.size(), 0);
  size_t p = 0;
  for (size_t c = 0; c < ck.size();) {
    const uint64_t k = ck[c].first;
    size_t c_end = c;
    while (c_end < ck.size() && ck[c_end].first == k) ++c_end;
    while (p < pk.size() && pk[p].first < k) ++p;
    size_t p_end = p;
    while (p_end < pk.size() && pk[p_end].first == k) ++p_end;
    const size_t nc = c_end - c, np = p_end - p;
    if (np == 0) {
    } else if ((nc == 1 && np == 1) || nc * np > 64 * 64) {  // (in order)
      for (size_t j = 0; j < nc && j < np; ++j) partner[ck[c + j].second] = pk[p + j].second;
    } else {
      cand.clear();
      for (size_t a = p; a < p_end; ++a)
        for (size_t b = c; b < c_end; ++b)
          cand.emplace_back(interp_distance(I.prev[pk[a].second], I.cur[ck[b].second]), pk[a].second, ck[b].second);
      std::sort(cand.begin(), cand.end());
      size_t left = std::min(nc, np);
      double greedy_cost = 0;
      for (const auto& [d, ai, bi] : cand) {
        if (!left) break;
        if (taken[ai] || partner[bi] != UINT32_MAX || !std::isfinite(d)) continue;
        taken[ai] = 1;
        partner[bi] = ai;
        greedy_cost += d;
        --left;
      }
      // As many as the last frame: the game usually drew them in the same order (its object list), so
      // pair in order unless that costs far more than the nearest pairs - one culled and another added
      // in the same frame. Nearest pairs alone can cross two neighbours when a turn moves them more
      // than their gap and the turn's change isn't known yet (its first frame).
      if (nc == np) {
        double order_cost = 0;
        for (size_t j = 0; j < nc && std::isfinite(order_cost); ++j)
          order_cost += interp_distance(I.prev[pk[p + j].second], I.cur[ck[c + j].second]);
        if (std::isfinite(order_cost) && order_cost <= 4.0 * greedy_cost + 1.0) {
          for (size_t j = 0; j < nc; ++j) {
            partner[ck[c + j].second] = pk[p + j].second;
            taken[pk[p + j].second] = 1;
          }
          ++I.match_order;
        } else {
          ++I.match_nearest;
        }
      }
    }
    c = c_end;
    p = p_end;
  }
  // UP draws' texture is no safe part of their key: explosions, smoke and muzzle flashes change theirs
  // every frame, and an untextured one's is whatever was set last (a lift door's edge took the other
  // leaf's). Their constants are the matrix of the place they are in with the camera's, so what tells
  // two places apart is where the camera is in each (interp_eye): one with no partner, or a partner
  // from another place, pairs with a UP draw of the last frame from its own place.
  static std::vector<std::array<float, 4>> eyes;
  eyes.clear();
  auto apart = [](const std::array<float, 4>& a, const std::array<float, 4>& b) {  // in the camera's units
    if (std::fabs(a[3] - b[3]) > 0.02f * b[3]) return std::numeric_limits<float>::infinity();
    return b[3] * std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
  };
  constexpr float kSamePlace = 100.0f;  // (the camera's move in a frame at most: running is about 20)
  for (uint32_t i = 0; i < I.cur.size(); ++i) {
    const InterpDraw& b = I.cur[i];
    std::array<float, 4> eb, ea;
    if (!b.up || !interp_eye(b, eb)) continue;
    if (partner[i] != UINT32_MAX && (!interp_eye(I.prev[partner[i]], ea) || apart(ea, eb) < kSamePlace)) continue;
    if (eyes.empty()) {
      eyes.resize(I.prev.size());
      for (uint32_t j = 0; j < I.prev.size(); ++j)
        if (!I.prev[j].up || !interp_eye(I.prev[j], eyes[j])) eyes[j][3] = 0;
    }
    float best = kSamePlace;
    for (uint32_t j = 0; j < I.prev.size(); ++j) {
      const InterpDraw& a = I.prev[j];
      if (!eyes[j][3] || a.vs != b.vs || a.vp != b.vp || a.bytes != b.bytes) continue;
      const float d = apart(eyes[j], eb);
      if (d < best) best = d, partner[i] = j;
    }
    if (best < kSamePlace) ++I.effects;
  }
}

// A skinned model's matrices (c_skinning) are judged one at a time: past those a model fills are an
// earlier model's, and a part can spin or snap on its own (the Frigate helicopter's rotor). One that
// jumped is left out here (InterpDraw::newer) and carried with the model's first matrix in the replay
// (interp_carry), so the rest of the model still blends. The first matrix goes by interp_pair_frame's rules.
void interp_leaps(const InterpDraw& a, InterpDraw& b, uint32_t regs) {
  for (uint32_t m = b.skin + 3u; b.skin_n && m + 3 <= uint32_t(b.skin) + b.skin_n && m + 3 <= regs; m += 3) {
    bool leap = false;
    float na = 0, nb = 0, dw = 0;
    for (uint32_t r = m; r < m + 3; ++r) {
      const float* pa = &a.c[r * 4];
      const float* pb = &b.c[r * 4];
      float d2 = 0, ma = 0, mb = 0;
      for (int c = 0; c < 3; ++c) {
        d2 += (pb[c] - pa[c]) * (pb[c] - pa[c]);
        ma += pa[c] * pa[c];
        mb += pb[c] * pb[c];
      }
      na += pa[3] * pa[3];
      nb += pb[3] * pb[3];
      dw = std::max(dw, std::fabs(pb[3] - pa[3]));
      const float d = std::sqrt(d2);
      leap |= d > 0.5f * std::sqrt(std::max(ma, mb)) && d > 0.05f;
    }
    leap |= dw > 300.0f && dw > 0.5f * std::sqrt(std::max(na, nb));
    if (!leap) continue;
    for (uint32_t r = m; r < m + 3; ++r) b.newer[r >> 6] |= 1ull << (r & 63);
    ++b.newer_n;
  }
}

// The matrices interp_leaps left out, in a blended block (out): moved with the model's first matrix M0 as
// the replay blended it, R = blended(M0) * inverse(newer(M0)), so each keeps its newer place on the
// model instead of standing where the newer frame has it. (Perfect Dark port 5dc4b6f.)
void interp_carry(const InterpDraw& b, float* out) {
  const uint32_t base = b.skin, end = std::min<uint32_t>(base + b.skin_n, uint32_t(b.c.size() / 4));
  if (base + 3 > end) return;
  const float* n = &b.c[base * 4];
  const float* o = &out[base * 4];
  for (int i = 0; i < 12; ++i)
    if (!std::isfinite(n[i]) || !std::isfinite(o[i])) return;
  // The newer M0's rows' inverse (a double: its rows are the model's scale times a rotation).
  const double c0 = double(n[5]) * n[10] - double(n[6]) * n[9], c1 = double(n[6]) * n[8] - double(n[4]) * n[10],
               c2 = double(n[4]) * n[9] - double(n[5]) * n[8];
  const double det = n[0] * c0 + n[1] * c1 + n[2] * c2;
  double size = 1;
  for (int r = 0; r < 3; ++r)
    size *= std::sqrt(double(n[r * 4]) * n[r * 4] + double(n[r * 4 + 1]) * n[r * 4 + 1] + double(n[r * 4 + 2]) * n[r * 4 + 2]);
  if (!(std::fabs(det) > 1e-6 * size) || !(size > 0)) return;
  const double inv[9] = {c0 / det, (double(n[2]) * n[9] - double(n[1]) * n[10]) / det, (double(n[1]) * n[6] - double(n[2]) * n[5]) / det,
                         c1 / det, (double(n[0]) * n[10] - double(n[2]) * n[8]) / det, (double(n[2]) * n[4] - double(n[0]) * n[6]) / det,
                         c2 / det, (double(n[1]) * n[8] - double(n[0]) * n[9]) / det, (double(n[0]) * n[5] - double(n[1]) * n[4]) / det};
  double R[9], T[3];
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) R[r * 3 + c] = o[r * 4] * inv[c] + o[r * 4 + 1] * inv[3 + c] + o[r * 4 + 2] * inv[6 + c];
    T[r] = o[r * 4 + 3] - (R[r * 3] * n[3] + R[r * 3 + 1] * n[7] + R[r * 3 + 2] * n[11]);
  }
  for (uint32_t q = base + 3; q + 3 <= end; q += 3) {
    if (!b.is_newer(q)) continue;
    const float* m = &b.c[q * 4];
    bool ok = true;
    for (int i = 0; i < 12; ++i) ok &= std::isfinite(m[i]);
    if (!ok) continue;
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 4; ++c)
        out[(q + r) * 4 + c] =
            float(R[r * 3] * m[c] + R[r * 3 + 1] * m[4 + c] + R[r * 3 + 2] * m[8 + c] + (c == 3 ? T[r] : 0.0));
  }
}
// Whether gpu_native_interp_dump is saving this frame's pictures (from gpu_native_interp_dump_at on).
bool interp_dumping() {
  return REXCVAR_GET(gpu_native_interp_dump) > 0 &&
         (REXCVAR_GET(gpu_native_interp_dump_at) <= 0 ||
          (g32(0x82423E00u) != 90u && int32_t(g32(0x82F1E71Cu)) >= REXCVAR_GET(gpu_native_interp_dump_at)));
}

// Pairs this frame's draws with the last frame's (interp_match) into g_interp.pairs: the pairs
// whose vertex constants differ and didn't jump. A draw jumps (drawn as recorded) when a
// register its vertex shader declares (the others hold whatever an earlier draw left there: judged too, one
// of those made still props shake, drawn unblended in a room that blends) has rows that turned more than
// about 30 degrees, or its translation (w) stepped more than 300 units and more than half the draw's largest translation (what a turn of 30 degrees would do: a
// turn moves a translation by about its size times the angle) and, when its partner's own step the
// frame before is known, more than 2x that plus 300 (a teleport or camera cut: steady moves, even
// fast ones past near things, step about the same every frame).
// False when many pairs jumped (a cut: the frame is shown as it is) or nothing paired.
bool interp_pair_frame() {
  Interp& I = g_interp;
  I.pairs.clear();
  if (!I.prev_ok || I.prev.empty() || I.cur.empty()) return false;
  static std::vector<uint32_t> partner;
  interp_match(partner);
  uint32_t paired = 0, jumped = 0, jumped_turn = 0, jumped_far = 0, jumped_sudden = 0;
  float max_turn = 0, max_move = 0, max_kept = 0;  // (for debug 3: largest row change, step, step blended)
  const bool dumping = interp_dumping();  // (its frames log the draws that jumped or have no partner)
  const bool dbg = REXCVAR_GET(gpu_native_interp_debug) == 2 || dumping;
  if (dbg) REXKRNL_INFO("GENATIVE interp draws of frame {} level frame {}", g.frames + 1, g32(0x82F1E71Cu));
  if (REXCVAR_GET(gpu_native_interp_debug) == 2) rex::cvar::SetFlagByName("gpu_native_interp_debug", "0");  // (one frame)
  for (uint32_t i = 0; i < I.cur.size(); ++i) {
    InterpDraw& b = I.cur[i];
    auto unpaired = [&](const char* why) {
      if (dbg)
        REXKRNL_INFO("GENATIVE interp draw {} vs {:016X} ps {:016X} prim {} n {} tex {:08X}{}: {}", i, b.vs, b.ps, b.prim,
                     b.count, b.tex0, b.up ? " UP" : "", why);
    };
    // UP draws (vertices given with the draw: the HUD, text, sprites) pair too, among themselves:
    // the HUD's constants don't change (nothing to blend), while world-space sprites carry the
    // camera in theirs. What their vertices hold stays as the newer frame has it.
    const uint32_t ai = partner[i];
    if (ai == UINT32_MAX) { unpaired("no partner (or more than the last frame had)"); continue; }
    const InterpDraw& a = I.prev[ai];
    if (a.bytes != b.bytes || a.c.size() != b.c.size()) { unpaired("constants of another size"); continue; }
    ++paired;
    bool jump = false, differs = false;
    const uint32_t regs = b.bytes / 16;
    float reach = 0;  // the largest translation either frame has (how far from the camera, roughly)
    interp_leaps(a, b, regs);
    for (uint32_t r = 0; r < regs; ++r) {
      if (!b.declares(r) || b.is_newer(r)) continue;
      const float wa = std::fabs(a.c[r * 4 + 3]), wb = std::fabs(b.c[r * 4 + 3]);
      if (std::isfinite(wa) && std::isfinite(wb)) reach = std::max(reach, std::max(wa, wb));
    }
    float step = 0;
    std::string why;
    uint32_t bad_regs = 0;
    for (uint32_t r = 0; r < regs; ++r) {
      if (!b.declares(r) || b.is_newer(r)) continue;
      const float* pa = &a.c[r * 4];
      const float* pb = &b.c[r * 4];
      float d2 = 0, ma = 0, mb = 0;
      for (int c = 0; c < 3; ++c) {
        const float d = pb[c] - pa[c];
        d2 += d * d;
        ma += pa[c] * pa[c];
        mb += pb[c] * pb[c];
      }
      const float d = std::sqrt(d2), m = std::sqrt(std::max(ma, mb)), dw = std::fabs(pb[3] - pa[3]);
      if (d > 0 || dw > 0) differs = true;
      if (!std::isfinite(d) || !std::isfinite(dw)) continue;  // (garbage lanes: taken from the newer)
      if (d > 0.5f * m && d > 0.05f) {
        jump = true;
        if (dbg && ++bad_regs <= 8)
          why += fmt::format("\n      c{} ({:.3f} {:.3f} {:.3f} {:.2f}) -> ({:.3f} {:.3f} {:.3f} {:.2f})", r,
                             pa[0], pa[1], pa[2], pa[3], pb[0], pb[1], pb[2], pb[3]);
      } else if (dbg && dw > 300.0f && dw > 0.5f * reach && ++bad_regs <= 8) {
        why += fmt::format("\n      step c{} {:.2f} -> {:.2f}", r, pa[3], pb[3]);
      }
      if (m > 1e-6f) max_turn = std::max(max_turn, d / m);
      step = std::max(step, dw);
    }
    b.step = step;
    // (Every change was a matrix that jumped: the model moved on its own.)
    if (b.newer_n && !differs) jump = true;
    if (jump) {
      ++jumped_turn;
    } else if (step > 300.0f && step > 0.5f * reach) {
      // (Both tests need a step of over half the draw's reach: a turn that starts or speeds up - the
      // first frame of every mouse or stick turn - steps far things by far more than their own last
      // step, yet only by their reach times the angle, and is blended. Camera cuts turn the rows.)
      if (a.step < 0 || step > 2.0f * a.step + 300.0f) {
        jump = true;
        ++(a.step >= 0 ? jumped_sudden : jumped_far);
      }
    }
    max_move = std::max(max_move, step);
    if (!jump) max_kept = std::max(max_kept, step);
    if (dbg && (!dumping || jump))
      REXKRNL_INFO("GENATIVE interp draw {} vs {:016X} ps {:016X} prim {} n {} tex {:08X}{}: paired with {}, {} regs,{} "
                   "(step {:.1f}, last {:.1f}, translation {:.1f}){}{}", i, b.vs, b.ps, b.prim, b.count, b.tex0,
                   b.up ? " UP" : "", ai, regs, jump ? " JUMP" : differs ? " blended" : " same", step, a.step, reach,
                   b.newer_n ? fmt::format(" {} matrices jumped", b.newer_n) : std::string(), why);
    if (jump) { ++jumped; continue; }
    if (b.newer_n) ++I.newer_draws;
    // Its change, for the next frame's pairing (interp_distance; a jump leaves it unknown).
    size_t vfirst, vn;
    interp_match_range(b, &vfirst, &vn);
    b.vn = uint32_t(vn);
    for (uint32_t j = 0; j < b.vn; ++j) {
      const float d = b.c[vfirst + j] - a.c[vfirst + j];
      b.v[j] = std::isfinite(d) ? d : 0.0f;
    }
    if (differs) I.pairs.emplace_back(i, ai);
  }
  I.draws += I.cur.size();
  I.paired += paired;
  I.blended += I.pairs.size();
  I.jumped += jumped;
  // A cut: a quarter of the pairs jumped, or most of this frame's draws (UP ones aside) have no
  // partner at all; the frame after a cut is one too from a tenth.
  uint32_t solid = 0;
  for (const InterpDraw& d : I.cur) solid += d.up ? 0 : 1;
  const bool after_cut = I.last_cut + 1 == g.frames;
  const bool cut = paired == 0 || jumped * 4 > paired || paired * 2 < solid || (after_cut && jumped * 10 > paired);
  if (cut) I.last_cut = g.frames;
  if (REXCVAR_GET(gpu_native_interp_debug) == 3 || dbg)
    REXKRNL_INFO("GENATIVE interp frame {}: {} draws ({} not UP), {} paired, {} jumped ({} turned, {} far, {} sudden), "
                 "{} blended; largest row change {:.3f}, step {:.1f} ({:.1f} blended); groups paired in order {}, "
                 "by nearest {} (so far){}", g.frames + 1, I.cur.size(), solid, paired, jumped, jumped_turn, jumped_far,
                 jumped_sudden, I.pairs.size(), max_turn, max_move, max_kept, I.match_order, I.match_nearest,
                 cut ? ": CUT" : "");
  if (cut) {
    ++I.cuts;
    return false;
  }
  return true;
}
bool interp_pair() {  // (timed: the game thread's pairing time counts in its budget, interp_budget_subs)
  const double t0 = now_ms();
  const bool ok = interp_pair_frame();
  g_interp.pair_ms = now_ms() - t0;
  g_interp.pair_sum += g_interp.pair_ms;
  return ok;
}

// The real frame's colour resolves copied (save) before the first replay, and back (!save) after each
// replay, in list l: the replays rewrite them, and the next real frame may sample them.
void interp_keep_resolves(RenderCommandList* l, bool save) {
  Interp& I = g_interp;
  for (const Interp::Written& w : I.written) {
    Interp::Saved* s = nullptr;
    for (auto& e : I.saved)
      if (e.tex == w.tex) { s = &e; break; }
    if (!s) {
      if (!save) continue;
      I.saved.push_back({w.tex, nullptr, 0, 0});
      s = &I.saved.back();
    }
    if (save && (!s->copy || s->w != w.w || s->h != w.h)) {
      if (s->copy) g.retired_textures.push_back({g.frames, std::move(s->copy), 0});
      s->copy = g.device->createTexture(RenderTextureDesc::Texture2D(w.w, w.h, 1, kSceneFormat));
      s->w = w.w;
      s->h = w.h;
    }
    if (!s->copy || s->w != w.w || s->h != w.h) continue;
    RenderTexture* from = save ? w.tex : s->copy.get();
    RenderTexture* to = save ? s->copy.get() : w.tex;
    l->barriers(RenderBarrierStage::COPY, {RenderTextureBarrier(from, RenderTextureLayout::COPY_SOURCE),
                                           RenderTextureBarrier(to, RenderTextureLayout::COPY_DEST)});
    l->copyTexture(to, from);
    l->barriers(RenderBarrierStage::GRAPHICS, {RenderTextureBarrier(from, RenderTextureLayout::SHADER_READ),
                                               RenderTextureBarrier(to, RenderTextureLayout::SHADER_READ)});
  }
}

// Replays this frame's recording into in-between picture `sub`'s list with every pair's constants
// blended `alpha` of the way from the last frame's to this frame's, and copies its picture into
// shared frame k (Vulkan: the hand-off's next, returned in k_out). False: nothing was made.
bool interp_replay(uint32_t sub, float alpha, uint32_t k, uint32_t* k_out = nullptr) {
  Interp& I = g_interp;
  const double t0 = now_ms();
  const auto front = g.resolved.find(g.front_buffer);
  if (front == g.resolved.end() || !front->second.texture) return false;
  const uint64_t part = (uint64_t(g.slot) * Interp::kSubMax + sub) * kInterpConsts;
  uint8_t* base = I.consts_ptr + part;
  uint64_t at = 0;
  const uint32_t s = g.slot;
  if (I.pending[s][sub]) {  // (this part of the constants is read by its replay three frames ago until then)
    g.queue->waitForCommandFence(I.fences[s][sub].get());
    I.pending[s][sub] = false;
  }
  // Op -> its blended block's offset, and (Vulkan) its draw for the other two addresses; reused.
  static std::vector<uint64_t> at_op;
  static std::vector<uint32_t> op_draw;
  at_op.assign(g_rec.ops.size(), UINT64_MAX);
  op_draw.resize(g_rec.ops.size());
  for (const auto& [bi, ai] : I.pairs) {
    const InterpDraw& a = I.prev[ai];
    const InterpDraw& b = I.cur[bi];
    at = (at + 255) & ~255ull;
    if (at + b.bytes > kInterpConsts) {  // (the rest are drawn as recorded)
      static bool logged = false;
      if (!logged) {
        REXKRNL_WARN("GENATIVE frame rate: {} draws' constants fill a picture's {} MB part; the rest step", I.pairs.size(),
                     kInterpConsts >> 20);
        logged = true;
      }
      ++I.overflow;
      break;
    }
    float* out = reinterpret_cast<float*>(base + at);
    // The newer block, then the registers that changed blended.
    std::memcpy(out, b.c.data(), b.c.size() * 4);
    for (size_t r = 0; r + 4 <= b.c.size(); r += 4) {
      if (!b.declares(uint32_t(r / 4)) || b.is_newer(uint32_t(r / 4))) continue;
      if (std::memcmp(&a.c[r], &b.c[r], 16) == 0) continue;
      for (size_t j = r; j < r + 4; ++j) {
        const float x = a.c[j], y = b.c[j];
        if (std::isfinite(x) && std::isfinite(y) && std::fabs(x) < 1e7f && std::fabs(y) < 1e7f) out[j] = x + (y - x) * alpha;
      }
    }
    if (b.newer_n) interp_carry(b, out);
    if (b.op < at_op.size()) {
      at_op[b.op] = part + at;
      op_draw[b.op] = bi;
    }
    at += b.bytes;
  }
  RenderCommandList* l = I.lists[s][sub].get();
  l->begin();
  const bool timed = !g_vulkan && I.gpu_times;  // (D3D12: its GPU time, for the lead and Unlimited)
  if (timed) l->writeTimestamp(I.gpu_times.get(), (s * Interp::kSubMax + sub) * 2);
  if (sub == 0) interp_keep_resolves(l, true);
  for (uint32_t i = 0; i < g_rec.ops.size(); ++i) {
    const uint64_t off = at_op[i];
    if (off == UINT64_MAX) {
      g_rec.ops[i](l);
    } else if (g_vulkan) {  // the blended block's address in place of the vertex constants'
      const uint64_t push[3] = {I.consts->getDeviceAddress() + off, I.cur[op_draw[i]].push[1], I.cur[op_draw[i]].push[2]};
      l->setGraphicsPushConstants(0, push, 0, sizeof(push));
    } else {
      l->setGraphicsRootDescriptor(RenderBufferReference(I.consts.get(), off), 0);
    }
  }
  RenderTexture* src = front->second.texture.get();
  l->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(src, RenderTextureLayout::COPY_SOURCE));
  if (g_vulkan) {  // into the Vulkan hand-off's next shared frame
    k = ge::native_vk::NextFrame();
    if (k_out) *k_out = k;
    ge::native_vk::RecordCopy(static_cast<VulkanCommandList*>(l)->vk, static_cast<VulkanTexture*>(src)->vk, k);
    l->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(src, RenderTextureLayout::SHADER_READ));
    interp_keep_resolves(l, false);
    l->end();
    const RenderCommandList* vlists[] = {l};
    g.queue->executeCommandLists(vlists, 1, nullptr, 0, nullptr, 0, I.fences[s][sub].get());
    I.pending[s][sub] = true;
    I.replay_ms += now_ms() - t0;
    return true;
  }
#if GE_NATIVE_D3D12
  ID3D12GraphicsCommandList* dl = static_cast<D3D12CommandList*>(l)->d3d;
  D3D12_RESOURCE_BARRIER b = transition(g.out.tex[k], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
  dl->ResourceBarrier(1, &b);
  dl->CopyResource(g.out.tex[k], static_cast<D3D12Texture*>(src)->d3d);
  b = transition(g.out.tex[k], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
  dl->ResourceBarrier(1, &b);
  l->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(src, RenderTextureLayout::SHADER_READ));
  interp_keep_resolves(l, false);
  if (timed) {
    l->writeTimestamp(I.gpu_times.get(), (s * Interp::kSubMax + sub) * 2 + 1);
    I.timed[s] = std::max(I.timed[s], sub + 1);
  }
  l->end();
  ID3D12CommandQueue* q = static_cast<D3D12CommandQueue*>(g.queue.get())->d3d;
  if (g.out.tex_done[k]) q->Wait(g.out.done, g.out.tex_done[k]);  // the presenter has read it
  const RenderCommandList* lists[] = {l};
  g.queue->executeCommandLists(lists, 1, nullptr, 0, nullptr, 0, I.fences[s][sub].get());
  I.pending[s][sub] = true;
  q->Signal(g.out.ready, ++g.out.ready_value);
  g.out.tex_ready[k] = g.out.ready_value;
  I.replay_ms += now_ms() - t0;
  return true;
#else
  l->end();
  return false;
#endif
}

// The refresh rate of the screen the game's window is on (ge::DisplayRefreshHz), looked up every
// 2 s on a thread of its own (it can take milliseconds: never on the game thread). 60 until the
// first look.
double display_refresh_hz() {
  static std::atomic<double> hz{0.0};
  static std::once_flag started;
  std::call_once(started, [] {
    std::thread([] {
#if defined(_WIN32)
      SetThreadDescription(GetCurrentThread(), L"GE Plume refresh rate");
#endif
      double logged = 0;
      for (;;) {
        HWND hwnd = g_game_hwnd_for_resize();
        const double v = hwnd ? ge::DisplayRefreshHz(hwnd) : 0.0;
        if (v > 0) {
          hz.store(v, std::memory_order_relaxed);
          if (std::fabs(v - logged) > 0.5) {
            REXKRNL_INFO("GENATIVE frame rate: the game's screen refreshes at {:.3f} Hz", v);
            logged = v;
          }
        }
        std::this_thread::sleep_for(std::chrono::seconds(2));
      }
    }).detach();
  });
  const double v = hz.load(std::memory_order_relaxed);
  return v > 0 ? v : 60.0;
}

// A cvar read by name every 30 frames (SDK cvars: vsync, vblank_rate_hz).
struct CvarPoll {
  const char* name;
  std::string value;
  uint64_t at = UINT64_MAX;
  const std::string& get() {
    if (at == UINT64_MAX || g.frames - at >= 30) { value = rex::cvar::GetFlagByName(name); at = g.frames; }
    return value;
  }
};
CvarPoll g_vsync_cvar{"vsync"}, g_vblank_rate_cvar{"vblank_rate_hz"};

#if GE_NATIVE_D3D12
// The screen's refreshes, for Frame Rate with V-Sync on at the screen's own rate: a thread waits for
// each vertical blank of the output the game's window is on (IDXGIOutput::WaitForVBlank) and keeps
// a refresh's time (phase-locked: its own wake-up delays are smoothed out) and the period. Started
// when first wanted; it idles while no setting uses it.
struct VblankClock {
  std::atomic<double> phase{0};   // a refresh's time (now_ms)
  std::atomic<double> period{0};  // ms; 0 until steady (or no output found)
  std::atomic<bool> wanted{false};
  std::once_flag started;
} g_vblank;
void vblank_thread_main() {
  SetThreadDescription(GetCurrentThread(), L"GE Plume vblanks");
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
  IDXGIFactory1* factory = nullptr;
  IDXGIOutput* output = nullptr;
  HMONITOR monitor = nullptr;
  double next_look = 0, phase = 0, period = 0, last = 0;
  uint32_t steady = 0, fast = 0;
  auto reset = [&] {
    phase = period = last = 0;
    steady = fast = 0;
    g_vblank.period.store(0);
  };
  for (;;) {
    if (!g_vblank.wanted.load(std::memory_order_relaxed)) {
      if (last > 0) reset();
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }
    const double t = now_ms();
    if (t >= next_look) {  // (the window may have moved to another screen, or the screens changed)
      next_look = t + 2000;
      if (factory && !factory->IsCurrent()) {
        if (output) output->Release();
        output = nullptr;
        monitor = nullptr;
        factory->Release();
        factory = nullptr;
      }
      if (!factory && FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) factory = nullptr;
      HWND hwnd = g_game_hwnd_for_resize();
      HMONITOR m = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
      if (factory && m && m != monitor) {
        if (output) output->Release();
        output = nullptr;
        IDXGIAdapter1* adapter = nullptr;
        for (UINT a = 0; !output && factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
          IDXGIOutput* o = nullptr;
          for (UINT i = 0; !output && adapter->EnumOutputs(i, &o) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_OUTPUT_DESC d{};
            if (SUCCEEDED(o->GetDesc(&d)) && d.Monitor == m) output = o;
            else o->Release();
          }
          adapter->Release();
        }
        monitor = output ? m : nullptr;
        reset();
        REXKRNL_INFO("GENATIVE frame rate: {} the screen's refreshes", output ? "following" : "could not follow");
      }
    }
    if (!output || FAILED(output->WaitForVBlank())) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    const double v = now_ms();
    const double nominal = 1000.0 / display_refresh_hz();
    if (period <= 0) period = nominal;
    if (last > 0 && v - last < period * 0.5) {  // (returned at once: no real refreshes to follow)
      if (++fast > 8) {
        steady = 0;
        g_vblank.period.store(0);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      continue;
    }
    fast = 0;
    if (last > 0) {
      const double iv = v - last;
      if (std::fabs(iv - period) < period * 0.25) period += (iv - period) * 0.02;
    }
    last = v;
    const double predicted = phase > 0 ? phase + std::round((v - phase) / period) * period : v;
    const double err = v - predicted;
    if (phase > 0 && std::fabs(err) < period * 0.25) {
      phase = predicted + err * 0.05;
      ++steady;
    } else {
      phase = v;
      steady = 0;
    }
    g_vblank.phase.store(phase, std::memory_order_relaxed);
    // (Only a period near the screen's own: a variable-refresh screen or a missed wake-up otherwise.)
    g_vblank.period.store(steady >= 60 && std::fabs(period - nominal) < nominal * 0.05 ? period : 0.0,
                          std::memory_order_relaxed);
  }
}
#endif

// The game's own frame rate: 60, or the screen's exact rate near it (ge_match_display_refresh).
double game_rate_hz() {
  const double r = std::atof(g_vblank_rate_cvar.get().c_str());
  return r > 1.0 ? r : 60.0;
}

// What Frame Rate (ge_frame_rate) asks for now, set in g_interp (mode, pictures a frame, grid); returns
// the most pictures a game frame (1: none blended, as at 60). Never more than the screen shows with
// V-Sync on (its refresh rate), never more than gpu_native_interp_max_pictures a frame (8: 480 a
// second; Vulkan 4, its hand-off has 12 shared frames).
uint32_t interp_mode() {
  Interp& I = g_interp;
  I.target_hz = 60;
  if (I.failed || (!g.out.presenter && !g.out.vk)) return 1;  // (the renderer's own swap chain: not done)
  const int setting = REXCVAR_GET(ge_frame_rate);
  if (setting != 0 && setting != 1 && setting <= 60) return 1;
  const bool vsync = g_vsync_cvar.get() == "true";
  const double refresh = display_refresh_hz();
  const double game = game_rate_hz();
  const uint32_t most = g.out.vk ? 4u : uint32_t(std::clamp(REXCVAR_GET(gpu_native_interp_max_pictures), 2, int(Interp::kSubMax)));
  // Display Refresh Rate, Unlimited with V-Sync on, or a rate the screen can't show with V-Sync on.
  const bool display = setting == 1 || (vsync && (setting == 0 || setting >= refresh * 0.97));
  bool want_vblank = false;
  uint32_t pictures = 1;
  if (setting == 0 && !display) {  // Unlimited, V-Sync off: as many as fit (adapted, interp_adapt)
    I.mode = Interp::kEven;
    I.frame_n = std::clamp(I.unlimited_n, 2u, most);
    I.target_hz = game * I.frame_n;
    pictures = I.frame_n;
  } else {
    const double rate = std::min(display ? refresh : double(setting), game * most);
    if (rate < game * 1.1) return 1;  // (a 60 Hz screen with V-Sync on: nothing to add)
    I.target_hz = rate;
    const double ratio = rate / game;
    const uint32_t n = uint32_t(std::lround(ratio));
#if GE_NATIVE_D3D12
    if (vsync && display && !g.out.vk) {
      // On the screen's refreshes. A whole multiple of the game's rate (a 120/180/240 Hz screen the game's
      // clock follows): snapped, n a frame. Otherwise mapped onto them (a 100 or 144 Hz screen).
      want_vblank = true;
      std::call_once(g_vblank.started, [] { std::thread(vblank_thread_main).detach(); });
      const double period = g_vblank.period.load(std::memory_order_relaxed);
      if (period > 0) {
        I.vblank_grid = true;
        I.step_ms = period;
        I.grid_anchor = g_vblank.phase.load(std::memory_order_relaxed) + period * REXCVAR_GET(gpu_native_interp_vblank_phase);
        const double r = 1000.0 / period / game;
        if (std::fabs(r - std::round(r)) < 0.002 * r && std::lround(r) >= 2) {
          I.mode = Interp::kSnapped;
          I.frame_n = uint32_t(std::lround(r));
        } else {
          I.mode = Interp::kMapped;
        }
        pictures = uint32_t(std::ceil(1000.0 / game / period - 1e-6));
      }
    }
#endif
    if (!want_vblank || !I.vblank_grid) {
      I.vblank_grid = false;
      if (std::fabs(ratio - n) < 0.01 * ratio && n >= 2) {  // 120, 180, 240 (a whole multiple)
        I.mode = Interp::kEven;
        I.frame_n = std::min(n, most);
        pictures = I.frame_n;
      } else {  // 90, 144, 165, ...: mapped onto a grid of 1 / rate
        I.mode = Interp::kMapped;
        I.step_ms = 1000.0 / rate;
        I.grid_anchor = 0;
        pictures = uint32_t(std::ceil(ratio - 1e-6));
      }
    }
  }
#if GE_NATIVE_D3D12
  if (!want_vblank) g_vblank.wanted.store(false, std::memory_order_relaxed);
  else g_vblank.wanted.store(true, std::memory_order_relaxed);
#endif
  return std::clamp(pictures, 2u, most);
}

// The grid's first time at or after t, and its time nearest t.
double grid_at_or_after(double t) {
  const Interp& I = g_interp;
  return I.grid_anchor + std::ceil((t - I.grid_anchor) / I.step_ms - 1e-6) * I.step_ms;
}
double grid_nearest(double t) {
  const Interp& I = g_interp;
  return I.grid_anchor + std::round((t - I.grid_anchor) / I.step_ms) * I.step_ms;
}

// This frame's pictures in time order: each picture's time and blend amount (alpha 1: the real frame);
// at most `replays` blended ones (the CPU / GPU budget). `blend` false (held: loading, paused, a late
// frame...): the real one only, at the time it maps to (the picture times stay even). Returns how
// many (at least 1); keeps the window for the next frame.
uint32_t interp_schedule(double moment, bool blend, uint32_t replays, Interp::Picture* pics) {
  Interp& I = g_interp;
  const bool keep_cadence = REXCVAR_GET(gpu_native_interp_keep_cadence);
  const double P = 1000.0 / game_rate_hz();
  const double now = now_ms();
  // (A frame after a gap, or the first: its window is one frame long.)
  const bool joined = I.last_moment > 0 && moment - I.last_moment > P * 0.4 && moment - I.last_moment < P * 3.0;
  const double prev_moment = joined ? I.last_moment : moment - P;
  I.last_moment = moment;
  struct Slot { double at; float alpha; };
  Slot slots[64];
  uint32_t count = 0;
  double end = -1;  // the real picture's time (kMapped: -1 if no grid time lands on it)
  double latency = 0;  // from the moment to when the game as it was then is shown
  switch (I.mode) {
    case Interp::kEven: {
      const uint32_t n = I.frame_n;
      end = moment + P * (n - 1) / n + I.lead_ms;
      const double start = joined && I.window_end > 0 && end - I.window_end > P * 0.4 && end - I.window_end < P * 3.0
                               ? I.window_end : end - P;
      // Fewer in-between pictures than asked (the CPU / GPU budget): the ones made are spread evenly
      // over the frame's window (3 a frame at 240 is an even 180, not pictures at 1/4 and 3/4 and the
      // real one: 4, 8 and 4 ms apart, a judder).
      // (None at all: the window's times stay, for keep_cadence below.)
      const uint32_t m = blend && replays > 0 ? std::clamp(replays + 1, 2u, n) : n;
      for (uint32_t i = 1; i < m; ++i) slots[count++] = {start + (end - start) * i / m, float(i) / float(m)};
      latency = end - moment;
      break;
    }
    case Interp::kSnapped: {
      const uint32_t n = I.frame_n;
      const double want = moment + P * (n - 1) / n + I.lead_ms;
      // Keep the last frame's spacing (n refreshes on) while that isn't too early or over a refresh
      // late for this frame; otherwise snap anew (the moments moved).
      const double cand = I.window_end > 0 ? grid_nearest(I.window_end + n * I.step_ms) : 0;
      end = joined && cand >= want - 0.25 * I.step_ms && cand <= want + I.step_ms * 1.25 ? cand : grid_at_or_after(want);
      const double start = joined && I.window_end > 0 && end - I.window_end > P * 0.4 && end - I.window_end < P * 3.0
                               ? grid_nearest(I.window_end) : end - n * I.step_ms;
      for (double t = start + I.step_ms; t < end - I.step_ms * 0.5 && count < 63; t += I.step_ms)
        slots[count++] = {t, float((t - start) / (end - start))};
      latency = end - moment;
      break;
    }
    case Interp::kMapped: {
      // Grid times in (last moment, moment] + D, each showing the game D earlier. D = a frame + the
      // lead: the earliest is due at least the lead after this frame came.
      const double D = P + I.lead_ms;
      const double to = moment + D;
      latency = D;
      if (!blend) {
        end = grid_at_or_after(std::max(to, I.window_end + I.step_ms * 0.5));
        // (The grid times before it, for keep_cadence below.)
        for (double t = grid_at_or_after(std::max(prev_moment + D + 0.01, I.window_end + I.step_ms * 0.5));
             t < end - I.step_ms * 0.5 && count < 63; t += I.step_ms)
          slots[count++] = {t, 1.0f};
        break;
      }
      // (Half a step past the last picture: the screen's grid moves a little as it is followed.)
      const double from = std::max(prev_moment + D + 0.01, I.window_end + I.step_ms * 0.5);
      for (double t = grid_at_or_after(from); t <= to + 1e-6 && count < 63; t += I.step_ms) {
        const float alpha = float(std::clamp((t - D - prev_moment) / (moment - prev_moment), 0.0, 1.0));
        if (alpha >= 0.97f) {  // (all but the real frame: shown as it)
          end = t;
          break;
        }
        slots[count++] = {t, alpha};
      }
      break;
    }
  }
  // Blended pictures: only those still ahead, at most `replays` (spread evenly when fewer).
  uint32_t n = 0;
  if (blend) {
    uint32_t idx[64];
    uint32_t ok = 0;
    for (uint32_t i = 0; i < count; ++i) {
      if (slots[i].at < now + 0.3) {
        ++I.pics_skipped_late;
        continue;
      }
      idx[ok++] = i;
    }
    const uint32_t keep = std::min(ok, replays);
    I.pics_trimmed += ok - keep;
    for (uint32_t j = 0; j < keep; ++j) {
      const Slot& s = slots[idx[keep == ok ? j : ((2 * j + 1) * ok) / (2 * keep)]];
      pics[n++] = {s.at, s.alpha, 0, false};
    }
  }
  if (n == 0 && keep_cadence && end >= 0) {
    // A frame without in-between pictures (a cut, loading, a late frame, paused, none in the budget):
    // the real frame on each of its window's times still ahead, so the screen keeps getting a picture at the asked rate
    // rather than one after a gap of a whole game frame (a G-Sync / FreeSync screen would otherwise
    // drop to 60 Hz for that frame: an uneven refresh). Shown from the window's first time, it is the
    // game's newer frame a little early, not a hold of the older one. (The same shared frame is
    // presented again: Direct3D 12 counts its queued uses; Vulkan's hand-off frame is read again
    // and its last read is what NextFrame waits for before rewriting it.)
    for (uint32_t i = 0; i < count && n < Interp::kSubMax; ++i)
      if (slots[i].at >= now + 0.3) pics[n++] = {slots[i].at, 1.0f, 0, true};
  }
  if (end < 0 && n == 0)  // (nothing else this frame: the real one at the next free time)
    end = I.mode == Interp::kEven ? std::max(now + 0.3, I.window_end + 0.5)
                                  : grid_at_or_after(std::max(now + 0.3, I.window_end + I.step_ms * 0.5));
  if (end >= 0) pics[n++] = {end, 1.0f, 0, true};
  // The frame's real picture shown again (keep_cadence) is a repeat: Show FPS counts only new pictures.
  for (uint32_t i = 0, seen = 0; i < n; ++i)
    if (pics[i].real) pics[i].repeat = seen++ > 0;
  I.window_end = pics[n - 1].at;
  // (Never before a picture already queued: the present thread shows them in order.)
  for (uint32_t i = 0; i < n; ++i) {
    if (pics[i].at < I.last_scheduled + 0.05) pics[i].at = I.last_scheduled + 0.05;
    I.last_scheduled = pics[i].at;
  }
  I.latency_sum += latency;
  return n;
}

// Once a frame: the lead (a frame's moment to its first picture) follows how many pictures came
// before their GPU work was done (the present thread checks each): over 1% of 600 pictures, a
// little more; at most 1 in 1200, a little less (down to the measured GPU and CPU work). A rare late
// picture (the GPU held up by something else) shows only a moment late, so it isn't chased.
// Unlimited's pictures a frame follow what fits.
void interp_adapt() {
  Interp& I = g_interp;
  const double fixed = REXCVAR_GET(gpu_native_interp_lead_ms);
  const double floor = std::clamp(I.real_gpu_ms + I.replay_gpu_ms + I.per_sub_ms + 0.75, 1.5, 10.0);
#if GE_NATIVE_D3D12
  const uint64_t late = g_pq.gpu_late.load(std::memory_order_relaxed);
#else
  const uint64_t late = 0;
#endif
  const uint64_t shown = g_pictures.load(std::memory_order_relaxed);
  if (I.lead_shown0 == 0 || shown < I.lead_shown0) {
    I.lead_shown0 = shown;
    I.late_seen = late;
  } else if (shown - I.lead_shown0 >= 600) {
    const uint64_t l = late - I.late_seen;
    if (l > 6) {
      I.lead_ms = std::min(I.lead_ms + 0.5 * double(std::min<uint64_t>(l / 6, 4)), 12.0);
      I.lead_ok = 0;
      ++I.adapt_bad;
    } else if (l <= 1 && ++I.lead_ok >= 2) {  // (faster from far above the floor: after a stall)
      I.lead_ms = std::max(floor, I.lead_ms - std::max(0.25, (I.lead_ms - floor) * 0.2));
      I.lead_ok = 1;
    } else if (l > 1) {
      I.lead_ok = 0;
    }
    I.lead_shown0 = shown;
    I.late_seen = late;
  }
  if (I.lead_ms < floor) I.lead_ms = floor;
  if (fixed > 0) I.lead_ms = fixed;
  // Unlimited: one more picture a frame after 2 s without trouble if the GPU and the game thread have
  // room for it; one fewer at once on trouble (the GPU still busy, pictures over the budget or late).
  if (REXCVAR_GET(ge_frame_rate) == 0 && I.mode == Interp::kEven) {
    const double P = 1000.0 / game_rate_hz();
    const uint32_t most = g.out.vk ? 4u : uint32_t(std::clamp(REXCVAR_GET(gpu_native_interp_max_pictures), 2, int(Interp::kSubMax)));
    if (++I.adapt_frames >= 60) {
      // (More than 6 frames in the 60 with trouble: a few trims from a busy moment on the PC no longer
      // drop it a step at once, which showed as 120 for a few seconds, then back up.)
      if (I.adapt_bad > 6 && I.unlimited_n > 2) {
        --I.unlimited_n;
        I.adapt_good = 0;
      } else if (I.adapt_bad == 0 && ++I.adapt_good >= 2 && I.unlimited_n < most &&
                 I.real_gpu_ms + I.replay_gpu_ms * I.unlimited_n < P * 0.7 &&
                 I.work_avg_ms + I.pair_ms + I.per_sub_ms * I.unlimited_n < 9.0) {
        ++I.unlimited_n;
        I.adapt_good = 0;
      } else if (I.adapt_bad) {
        I.adapt_good = 0;
      }
      I.adapt_frames = I.adapt_bad = 0;
    }
  }
}

// Its lists, constant buffer and extra shared frames, made the first time it's wanted.
bool interp_ensure() {
  Interp& I = g_interp;
  if (I.ready) return true;
  if (I.failed) return false;
  bool made = true;
  for (uint32_t i = 0; i < kFrames; ++i)
    for (uint32_t s = 0; s < Interp::kSubMax; ++s) {
      I.lists[i][s] = g.queue->createCommandList();
      I.fences[i][s] = g.device->createCommandFence();
      made = made && I.lists[i][s] && I.fences[i][s];
    }
  I.consts = g.device->createBuffer(RenderBufferDesc::UploadBuffer(kInterpConsts * kFrames * Interp::kSubMax,
      g_vulkan ? RenderBufferFlag::DEVICE_ADDRESSABLE : RenderBufferFlag::NONE));
  I.consts_ptr = I.consts ? static_cast<uint8_t*>(I.consts->map()) : nullptr;
  if (!g_vulkan) I.gpu_times = g.device->createQueryPool(kFrames * Interp::kSubMax * 2);
  if (!made || !I.consts_ptr) {
    I.failed = true;
    REXKRNL_WARN("GENATIVE frame rate: could not make its buffers; staying at 60");
    return false;
  }
  I.ready = true;
  REXKRNL_INFO("GENATIVE frame rate: blending ready");
  return true;
}

// Direct3D 12: enough shared frames for `pictures` a frame (made as needed, kept): a frame's own, the
// last frame's still queued, the one being shown. False if none could be made (Frame Rate stays at 60).
bool interp_ensure_frames(uint32_t pictures) {
#if GE_NATIVE_D3D12
  if (g_vulkan || !g.out.presenter) return true;
  const uint32_t want = std::min(Native::Out::kOutMax, pictures * 2 + 3);
  if (g.out.count >= want) return true;
  const uint32_t had = g.out.count;
  make_shared_frames(want);
  if (g.out.count != had) REXKRNL_INFO("GENATIVE frame rate: {} shared frames", g.out.count);
  return g.out.count >= std::min(want, pictures + 3);
#else
  (void)pictures;
  return true;
#endif
}

// After each frame: its draws become the ones the next frame pairs with; a line every 600 frames.
void interp_frame_done(bool hidden) {
  Interp& I = g_interp;
  I.written.clear();
  if (!I.on) return;
  I.prev = std::move(I.cur);
  I.cur.clear();
  I.prev_ok = !hidden;  // (a hidden warm-up frame is drawn in the other graphics mode)
  if (++I.frames % 600 == 0) {
    REXKRNL_INFO("GENATIVE interp: {} of {} frames had blended pictures ({} cuts, {} not replayable, {} held: loading "
                 "or late, {} paused, {} GPU busy, {} split-screen, {} frames trimmed to the CPU/GPU budget); draws {} a "
                 "frame, {:.1f}% paired ({} effects by place), {:.1f}% blended ({} with matrices that jumped), {:.1f}% "
                 "jumped; replay {:.2f} ms a frame on the CPU, "
                 "pairing {:.3f} ms{}",
                 I.shown, 600, I.cuts, I.bad, I.held, I.paused, I.busy, I.split, I.trimmed, I.draws / 600,
                 I.draws ? 100.0 * I.paired / I.draws : 0.0, I.effects, I.draws ? 100.0 * I.blended / I.draws : 0.0,
                 I.newer_draws,
                 I.draws ? 100.0 * I.jumped / I.draws : 0.0, I.shown ? I.replay_ms / I.shown : 0.0,
                 I.pair_sum / 600.0,
                 (I.overflow ? fmt::format(", {} pictures over the constants part", I.overflow) : std::string()) +
                     (I.feedback ? fmt::format(", {} frames read the last frame's picture (kept real)", I.feedback)
                                 : std::string()));
    {  // pictures made and shown, and their timing
      static double last_t = 0;
      static uint64_t last_pics = 0, last_new = 0;
      const double t = now_ms();
      const uint64_t pics = g_pictures.load(std::memory_order_relaxed);
      const uint64_t fresh = g_pictures_new.load(std::memory_order_relaxed);
#if GE_NATIVE_D3D12
      const uint64_t dropped = g_pq.dropped;
#else
      const uint64_t dropped = 0;
#endif
      if (last_t > 0)
        REXKRNL_INFO("GENATIVE frame rate: {:.1f} pictures a second shown, {:.1f} of them new (Show FPS; {:.1f} game "
                     "frames), {} blended made, {} "
                     "not made (due already: {}, over the budget: {}), lead {:.2f} ms, game shown {:.2f} ms after "
                     "its moment on average; GPU {:.2f} ms a frame + {:.2f} a blended picture{}",
                     (pics - last_pics) * 1000.0 / (t - last_t), (fresh - last_new) * 1000.0 / (t - last_t),
                     600 * 1000.0 / (t - last_t), I.pics_made,
                     I.pics_skipped_late + I.pics_trimmed, I.pics_skipped_late, I.pics_trimmed, I.lead_ms,
                     I.latency_sum / 600.0, I.real_gpu_ms, I.replay_gpu_ms,
                     REXCVAR_GET(ge_frame_rate) == 0 ? fmt::format(", Unlimited at {} a frame", I.unlimited_n)
                                                     : std::string());
      (void)dropped;
      last_t = t;
      last_pics = pics;
      last_new = fresh;
      I.pics_made = I.pics_skipped_late = I.pics_trimmed = 0;
      I.latency_sum = 0;
    }
    I.shown = I.cuts = I.bad = I.held = I.paused = I.busy = I.split = I.trimmed = I.draws = I.paired = I.blended =
        I.jumped = I.effects = I.newer_draws = 0;
    I.overflow = I.feedback = 0;
    I.replay_ms = I.pair_sum = 0;
  }
}

// How many blended pictures fit this frame: the game thread's own work last frame plus the replays'
// measured CPU cost must stay under 11 ms of the 16.7 (a heavy frame is never made late by blending;
// the picture count drops instead), and the GPU's frame plus replays under 85% of a frame.
uint32_t interp_budget_subs() {
  Interp& I = g_interp;
  uint32_t subs = I.subs;
  if (interp_dumping()) return subs;
  // (A late frame's own work includes the time the PC held the game thread up: its usual work counts.)
  while (subs > 0 && (I.late ? I.work_avg_ms : I.work_ms) + I.pair_ms + I.per_sub_ms * subs > 11.0) --subs;
  const double P = 1000.0 / game_rate_hz();
  while (subs > 1 && I.real_gpu_ms + I.replay_gpu_ms * subs > P * 0.85) --subs;
  if (subs < I.subs) {
    ++I.trimmed;
    ++I.adapt_bad;
  }
  return subs;
}

// Whether this frame's blended pictures are left out: the first 2 s of a stage (loading: shaders,
// textures), a frame that came very late (over 2.5 frames after the last one: a real hitch, whose
// window isn't joined to the last), the game paused (nothing moves), split-screen, or the GPU still
// busy with the last frame's pictures.
// A frame a little late (20 ms to 2.5 frames: the PC busy with something else for a moment) is
// blended over its longer window while the game thread usually has plenty of room (its average work
// plus the pictures under 8 ms of the 16.7). Until 0.9.8c every frame over 20 ms was held, so on a
// busy PC a frame in ten or so showed a 60 fps step (a stutter) while the real frame was repeated in
// its slots and Show FPS read the full rate. Short of CPU all the time, late frames are still held:
// their pictures would make the game thread later still (blending every late frame slowed the game
// to 52-54 fps with the CPU loaded; this way it stayed at 59-60, as before).
bool interp_hold() {
  Interp& I = g_interp;
  const double now = now_ms();
  I.frame_interval_ms = I.last_frame_ms > 0 ? now - I.last_frame_ms : 0;
  const double limiter = I.limiter_wait_ms.exchange(0.0, std::memory_order_relaxed);
  I.work_ms = I.present_end_ms > 0 && I.swap_arrive_ms > I.present_end_ms
                  ? std::max(0.0, I.swap_arrive_ms - I.present_end_ms - limiter) : 0;
  if (I.work_ms > 0) I.work_avg_ms += (std::min(I.work_ms, 50.0) - I.work_avg_ms) * 0.1;
  I.last_frame_ms = now;
  static uint32_t stage_seen = ~0u;
  static uint64_t stage_frame = 0;
  const uint32_t stage = g32(0x82423E00u);
  if (stage != stage_seen) {
    stage_seen = stage;
    stage_frame = g.frames;
  }
  I.late = I.frame_interval_ms > 20.0;
  const bool hold = interp_dumping() ? false : g.frames - stage_frame < 120 || I.frame_interval_ms > 2.5 * 1000.0 / game_rate_hz() ||
                    (I.late && I.work_avg_ms + I.pair_ms + I.per_sub_ms * I.subs > 8.0);
  if (hold) { ++I.held; return true; }
  // Paused in a level (the watch, the pause menu): the game's clock (the N64's g_ClockTimer,
  // HIGHFPS-NOTES.md) is 0, nothing moves. (The front end, stage 90, runs no level clock.)
  if (stage != kFrontEndStage && g32(0x82F1E710u) == 0) { ++I.paused; return true; }
  if (I.feedback_frame == g.frames + 1) ++I.feedback;
  // Split-screen: off (not checked with real pads). Players are the four slots at 0x82F1FA98
  // (sub_820C9AF0 counts them); in a network match the other PCs' players are there too, drawn in
  // no view of this one (their views are hidden), so it counts only outside one.
  uint32_t players = 0;
  for (uint32_t i = 0; i < ge::mp::kMaxPlayers; ++i) players += g32(ge::mp::kPlayerTable + i * 4) != 0 ? 1 : 0;
  if (players > 1 && !rex::kernel::xam::GeNetworkGameActive()) {
    static bool logged = false;
    if (!logged) {
      REXKRNL_INFO("GENATIVE frame smoothing: off in split-screen ({} local players)", players);
      logged = true;
    }
    ++I.split;
    return true;
  }
  // Only on spare GPU time: if the last frame's pictures aren't finished yet, blending more would make the
  // GPU fall behind and, three frames on, hold up the game thread (the frame-slot wait): a late frame.
  if (RenderCommandFence* f = I.last_fence) {
    bool done = true;
    if (g_vulkan) {
      done = vkGetFenceStatus(static_cast<VulkanDevice*>(g.device.get())->vk, static_cast<VulkanCommandFence*>(f)->vk) ==
             VK_SUCCESS;
    }
#if GE_NATIVE_D3D12
    else {
      // (Plume signals fenceValue, then adds 1.)
      done = static_cast<D3D12CommandFence*>(f)->d3d->GetCompletedValue() + 1 >= static_cast<D3D12CommandFence*>(f)->fenceValue;
    }
#endif
    if (!done && !interp_dumping()) {
      ++I.busy;
      ++I.adapt_bad;
      return true;
    }
  }
  return false;
}

// A line when what Frame Rate does changes.
void interp_log_mode(uint32_t want) {
  const Interp& I = g_interp;
  static std::string logged;
  const bool vsync = g_vsync_cvar.get() == "true";
  std::string s;
  if (want <= 1) {
    s = fmt::format("game frames only (setting {}, screen {:.2f} Hz, V-Sync {})", REXCVAR_GET(ge_frame_rate),
                    display_refresh_hz(), vsync ? "on" : "off");
  } else {
    const std::string how =
        I.mode == Interp::kEven      ? fmt::format("{} pictures a game frame, evenly spaced", I.frame_n)
        : I.mode == Interp::kSnapped ? fmt::format("{} pictures a game frame on the screen's refreshes", I.frame_n)
                                     : fmt::format("a picture every {:.1f} ms{}, each the game a fixed time before",
                                                   I.step_ms, I.vblank_grid ? " (the screen's refreshes)" : "");
    s = fmt::format("{:.0f} pictures a second: {} (setting {}, screen {:.2f} Hz, V-Sync {}, game {:.3f} Hz)",
                    I.target_hz, how, REXCVAR_GET(ge_frame_rate), display_refresh_hz(), vsync ? "on" : "off",
                    game_rate_hz());
  }
  if (s != logged) {
    REXKRNL_INFO("GENATIVE frame rate: {}", s);
    logged = s;
  }
}

// Frame Rate test (gpu_native_interp_dump = N): the pictures of frames with blended ones, read back
// and saved as <exe>\screenshots\interp-<frame>-<i>-a<alpha x 1000>.bmp (real one: a1000), each
// logged with its alpha and time, until N are saved. Waits for the GPU (a test only).
void interp_dump(const Interp::Picture* pics, uint32_t n, double moment) {
#if GE_NATIVE_D3D12
  const int left = REXCVAR_GET(gpu_native_interp_dump);
  struct Kept { std::string name; std::vector<uint8_t> px; };
  static std::vector<Kept> kept;
  if (left <= 0 && kept.empty()) return;
  if (g_vulkan || !g.out.presenter || !interp_dumping()) return;
  static std::unique_ptr<RenderCommandList> list;
  static std::unique_ptr<RenderCommandFence> fence;
  static std::unique_ptr<RenderBuffer> bufs[Interp::kSubMax + 2];
  static uint64_t buf_bytes = 0;
  if (!list) {
    list = g.queue->createCommandList();
    fence = g.device->createCommandFence();
  }
  const uint32_t w = g_scene_w, h = g_scene_h, row = (w + 63) & ~63u;
  const uint64_t bytes = uint64_t(row) * h * 4;
  if (buf_bytes != bytes) {
    for (auto& buf : bufs) buf.reset();
    buf_bytes = bytes;
  }
  list->begin();
  ID3D12GraphicsCommandList* dl = static_cast<D3D12CommandList*>(list.get())->d3d;
  uint32_t m = 0;
  uint32_t which[Interp::kSubMax + 2];
  for (uint32_t i = 0; i < n && m < Interp::kSubMax + 2; ++i) {
    if (pics[i].k == UINT32_MAX) continue;
    if (!bufs[m]) bufs[m] = g.device->createBuffer(RenderBufferDesc::ReadbackBuffer(bytes));
    ID3D12Resource* tex = g.out.tex[pics[i].k];
    D3D12_RESOURCE_BARRIER rb = transition(tex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
    dl->ResourceBarrier(1, &rb);
    D3D12_TEXTURE_COPY_LOCATION dst{}, from{};
    dst.pResource = static_cast<D3D12Buffer*>(bufs[m].get())->d3d;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, w, h, 1, row * 4};
    from.pResource = tex;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dl->CopyTextureRegion(&dst, 0, 0, 0, &from, nullptr);
    rb = transition(tex, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    dl->ResourceBarrier(1, &rb);
    which[m++] = i;
  }
  list->end();
  const RenderCommandList* lists[] = {list.get()};
  g.queue->executeCommandLists(lists, 1, nullptr, 0, nullptr, 0, fence.get());
  g.queue->waitForCommandFence(fence.get());
  const std::wstring dir = exe_dir() + L"\\screenshots";
  CreateDirectoryW(dir.c_str(), nullptr);
  for (uint32_t j = 0; j < m; ++j) {
    const Interp::Picture& pic = pics[which[j]];
    const int a = int(std::lround(pic.alpha * 1000.0f));
    const std::string name = fmt::format("interp-{}-{}-a{}", g.frames + 1, j, a);
    const uint8_t* px = static_cast<const uint8_t*>(bufs[j]->map());
    const bool saved = px != nullptr;  // (written once the last one is in: a frame isn't held up by the disk)
    if (px) {
      kept.push_back({name, std::vector<uint8_t>(px, px + bytes)});
      bufs[j]->unmap();
    }
    REXKRNL_INFO("GENATIVE frame rate dump: {} {} (alpha {:.3f}, {}, due {:.2f} ms after the frame's moment)", name,
                 saved ? "saved" : "FAILED", pic.alpha, pic.real ? "the game's frame" : "blended", pic.at - moment);
  }
  if (left - int(m) <= 0) {
    for (const Kept& p : kept) write_bmp(dir + L"\\" + std::wstring(p.name.begin(), p.name.end()) + L".bmp", p.px.data(), w, h, row);
    REXKRNL_INFO("GENATIVE frame rate dump done: {} pictures", kept.size());
    kept.clear();
  }
  rex::cvar::SetFlagByName("gpu_native_interp_dump", std::to_string(std::max(0, left - int(m))));
#else
  (void)pics;
  (void)n;
  (void)moment;
#endif
}

// This frame's pictures (Frame Rate above 60): times from interp_schedule; the blended ones replayed
// into free shared frames (Direct3D 12, not in `taken`) or the hand-off's next ones (Vulkan); the
// real one is in `real_k`. A picture whose replay failed gets k = UINT32_MAX (left out).
uint32_t interp_make_pictures(double moment, bool held, Interp::Picture* pics, uint32_t real_k, uint32_t taken,
                              uint32_t* made, uint32_t* last_sub) {
  Interp& I = g_interp;
  const bool blend = !held && I.subs > 0 && !g_rec.bad && !g_rec.ops.empty() && interp_pair();
  if (!held && g_rec.bad) ++I.bad;
  const uint32_t n = interp_schedule(moment, blend, blend ? interp_budget_subs() : 0, pics);
  const double fixed = REXCVAR_GET(gpu_native_interp_alpha);  // (a test: every blended picture at it)
  uint32_t sub = 0;
  for (uint32_t i = 0; i < n; ++i) {
    Interp::Picture& pic = pics[i];
    if (pic.real) {
      pic.k = real_k;
      continue;
    }
    const double t_sub = now_ms();
    uint32_t k = 0;
#if GE_NATIVE_D3D12
    if (!g_vulkan) {
      k = free_frame((real_k + 1 + sub) % g.out.count, taken);
      taken |= 1u << k;
    }
#endif
    const float alpha = fixed > 0.0 ? float(std::min(fixed, 1.0)) : pic.alpha;
    if (sub >= Interp::kSubMax || !interp_replay(sub, alpha, k, &k)) {
      pic.k = UINT32_MAX;
      continue;
    }
    pic.k = k;
    pic.sub = sub;
    *last_sub = sub;
    ++sub;
    I.per_sub_ms += (now_ms() - t_sub - I.per_sub_ms) * 0.05;
  }
  *made = sub;
  if (sub) ++I.shown;
  I.pics_made += sub;
  interp_dump(pics, n, moment);
  return n;
}

void present_frame() {
  if (!ensure_device()) return;
  const bool hide = g_mode_warm.left > 0;
  const bool interp_held = g_interp.on && (hide || interp_hold());
  if (REXCVAR_GET(gpu_native_trace_frame) == -1)  // the test pipe's TRACE: the next frame
    rex::cvar::SetFlagByName("gpu_native_trace_frame", std::to_string(g.frames + 2));
  if (const int32_t pf = REXCVAR_GET(gpu_native_profile_frame); pf < 0)  // test: -n = the frame n from now
    rex::cvar::SetFlagByName("gpu_native_profile_frame", std::to_string(g.frames + 1 - pf));
  begin_frame();
  const int32_t debug = REXCVAR_GET(gpu_native_debug_clear);
  if (g.draws == 0 && debug) {
    const uint32_t c = uint32_t(debug);
    g.cmd->clearColor(0, RenderColor(((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, (c & 0xFF) / 255.0f, 1.0f));
  }
  if (!hide) screenshot_record();
  uint32_t index = 0;
  bool have_image = false;
  uint32_t vk_frame = UINT32_MAX;  // Vulkan presenter: the shared frame written
  RenderCommandSemaphore* signal = nullptr;
  // Frame Rate above 60: this frame's pictures (blended ones and the real one), timed by interp_schedule
  // from the frame's paced moment; each in a shared frame (Direct3D 12) or hand-off frame (Vulkan).
  Interp::Picture pics[Interp::kSubMax + 2];
  uint32_t npics = 0;
  bool scheduled = false;
  double moment = 0;
  uint32_t interp_made_n = 0;  // blended pictures made
  uint32_t last_sub = 0;       // (the last one's list, whose fence ends this frame's GPU work)
  uint32_t real_k = 0;         // (Direct3D 12: the real frame's shared frame)
  bool via_thread = false;     // (Direct3D 12: presented through the present thread)
  const double p0 = now_ms();
  double p1 = p0, p2 = p0, p3 = p0;
  if (g.out.vk) {
    // The presenter's device reads the shared frame once its GPU work is done:
    // a worker waits for that (present_to_presenter_vk), not the game thread.
    vk_frame = hide ? UINT32_MAX : copy_to_presenter_vk();
    have_image = vk_frame != UINT32_MAX;
    if (g.timestamps) g.cmd->writeTimestamp(g.timestamps.get(), g.slot * 2 + 1);
    g.cmd->end();
    g.recording = false;
    p1 = p2 = now_ms();
    submit_frame_lists(nullptr, 0, nullptr, 0);
    // Frame Rate on Vulkan: the blended pictures into the hand-off's next shared frames.
    if (have_image && g_interp.on) {
      moment = pace_present(false);
      scheduled = true;
      npics = interp_make_pictures(moment, interp_held, pics, vk_frame, 0, &interp_made_n, &last_sub);
    }
    p3 = now_ms();
#if GE_NATIVE_D3D12
  } else if (g.out.presenter) {
    // Frame Rate above 60: the shared frames written are ones nothing queued or showing uses (the game
    // thread never waits for the presenter). At 60: as before it.
    via_thread = present_via_thread();
    const uint32_t k = via_thread ? free_frame(g.out.next, 0) : g.out.next;
    real_k = k;
    have_image = !hide && copy_to_presenter_texture(k);
    if (g.timestamps) g.cmd->writeTimestamp(g.timestamps.get(), g.slot * 2 + 1);
    g.cmd->end();
    g.recording = false;
    p1 = p2 = now_ms();
    ID3D12CommandQueue* q = static_cast<D3D12CommandQueue*>(g.queue.get())->d3d;
    if (have_image && g.out.tex_done[k]) q->Wait(g.out.done, g.out.tex_done[k]);  // the presenter has read it
    submit_frame_lists(nullptr, 0, nullptr, 0);
    if (have_image) {
      q->Signal(g.out.ready, ++g.out.ready_value);
      g.out.tex_ready[k] = g.out.ready_value;
    }
    if (have_image && via_thread && g_interp.on) {
      moment = pace_present(false);
      scheduled = true;
      npics = interp_make_pictures(moment, interp_held, pics, k, 1u << k, &interp_made_n, &last_sub);
    }
    p3 = now_ms();
#endif
  } else {
  if (g.swapchain->needsResize()) {
    for (uint32_t i = 0; i < kFrames; ++i)
      if (g.pending[i]) { g.queue->waitForCommandFence(g.fences[i].get()); g.pending[i] = false; }
    g.swap_framebuffers.clear();
    if (g.swapchain->resize()) create_swap_framebuffers();
  }
  have_image = g.swapchain->acquireTexture(g.acquire.get(), &index);
  p1 = now_ms();
  RenderTexture* target = have_image ? g.swapchain->getTexture(index) : nullptr;
  const auto front = g.resolved.find(g.front_buffer);
  if (target && g.swapchain->getWidth() == g_scene_w && g.swapchain->getHeight() == g_scene_h &&
      front != g.resolved.end() && front->second.texture) {
    // The texture Swap was given: what the game resolved its final picture to.
    RenderTexture* src = front->second.texture.get();
    g.cmd->barriers(RenderBarrierStage::COPY, {RenderTextureBarrier(src, RenderTextureLayout::COPY_SOURCE),
                                               RenderTextureBarrier(target, RenderTextureLayout::COPY_DEST)});
    g.cmd->copyTexture(target, src);
    g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(src, RenderTextureLayout::SHADER_READ));
    prof_mark("present copy");
  } else if (target && g.swapchain->getWidth() == g_scene_w && g.swapchain->getHeight() == g_scene_h) {
    copy_scene_to(target);
    prof_mark("present copy");
  } else if (target) {
    g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(target, RenderTextureLayout::COLOR_WRITE));
    g.cmd->setFramebuffer(g.swap_framebuffers[index].get());
    g.cmd->clearColor(0, RenderColor(0.3f, 0.0f, 0.3f, 1.0f));  // window not 1280x720: scaling comes later
  }
  if (target) g.cmd->barriers(RenderBarrierStage::NONE, RenderTextureBarrier(target, RenderTextureLayout::PRESENT));
  if (g.timestamps) g.cmd->writeTimestamp(g.timestamps.get(), g.slot * 2 + 1);
  g.cmd->end();
  g.recording = false;
  while (g.release.size() < g.swapchain->getTextureCount()) g.release.emplace_back(g.device->createCommandSemaphore());
  RenderCommandSemaphore* wait = g.acquire.get();
  signal = have_image ? g.release[index].get() : nullptr;
  p2 = now_ms();
  submit_frame_lists(have_image ? &wait : nullptr, have_image ? 1 : 0, signal ? &signal : nullptr, signal ? 1 : 0);
  p3 = now_ms();
  }
  g.pending[g.slot] = true;
  if (g.prof_active) {  // wait for this frame now and log where its GPU time went
    g.queue->waitForCommandFence(g.fence);
    g.pending[g.slot] = false;
    g.prof_pool->queryResults();
    const uint64_t* ts = g.prof_pool->getResults();
    std::vector<std::pair<double, size_t>> ops;
    std::unordered_map<std::string, std::pair<double, int>> kinds;
    for (size_t i = 1; i < g.prof_labels.size(); ++i) {
      const double ms = ts[i] > ts[i - 1] ? double(ts[i] - ts[i - 1]) / 1e6 : 0.0;
      ops.emplace_back(ms, i);
      const std::string& l = g.prof_labels[i];
      std::string kind = l.rfind("draw#", 0) == 0 ? l.substr(l.find(" vs ")) : l.substr(0, l.find(' '));
      kinds[kind].first += ms;
      ++kinds[kind].second;
    }
    const double total = g.prof_labels.size() > 1 ? double(ts[g.prof_labels.size() - 1] - ts[0]) / 1e6 : 0.0;
    REXKRNL_INFO("GENATIVE profile frame {}: {} operations, {:.3f} ms GPU", g.frames + 1, ops.size(), total);
    std::sort(ops.begin(), ops.end(), [](auto& a, auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < ops.size() && i < 25; ++i)
      REXKRNL_INFO("GENATIVE profile op {:.3f} ms {}", ops[i].first, g.prof_labels[ops[i].second]);
    std::vector<std::pair<double, std::string>> ks;
    for (auto& [k, v] : kinds) ks.emplace_back(v.first, fmt::format("{} x{}", k, v.second));
    std::sort(ks.begin(), ks.end(), [](auto& a, auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < ks.size() && i < 20; ++i)
      REXKRNL_INFO("GENATIVE profile kind {:.3f} ms {}", ks[i].first, ks[i].second);
    g.prof_active = false;
  }
  screenshot_write();
  if (have_image) {
    // Teammate Names: which moment each picture shows.
    if (scheduled) {
      const double fixed = REXCVAR_GET(gpu_native_interp_alpha);
      for (uint32_t i = 0; i < npics; ++i)
        if (pics[i].k != UINT32_MAX)
          ge::names::Picture(pics[i].k, pics[i].real ? 1.0f : fixed > 0.0 ? float(std::min(fixed, 1.0)) : pics[i].alpha);
    } else {
#if GE_NATIVE_D3D12
      ge::names::Picture(g.out.vk ? vk_frame : via_thread ? real_k : g.out.next, 1.0f);
#else
      ge::names::Picture(vk_frame, 1.0f);
#endif
    }
    if (!scheduled) moment = pace_present(!via_thread);
    // (gpu_native_interp_debug 1, a test: blended pictures only.)
    const bool show_real = REXCVAR_GET(gpu_native_interp_debug) != 1 || interp_made_n == 0;
    if (scheduled && g.out.vk) {
      // Through the hand-off's worker: each picture waits for its own GPU work and its time there; the
      // presenter shows it at once (SetGuestOutputUnpaced while Frame Rate is above 60).
      for (uint32_t i = 0; i < npics; ++i) {
        const Interp::Picture& pic = pics[i];
        if (pic.k == UINT32_MAX || (pic.real && !show_real)) continue;
        present_to_presenter_vk(pic.k, pic.real ? nullptr : g_interp.fences[g.slot][pic.sub].get(), std::max(pic.at, 1.0));
        note_picture(pic.repeat);
      }
    } else if (g.out.vk) {
      // Frame Rate 60. The frame is timed once (gpu_native_present_direct, #52), not again by the
      // presenter's pacing thread: that one looks for a frame at fixed moments, so a frame a little late
      // for its moment was missed (the old picture stayed for two refreshes and a frame was dropped,
      // though the game ran at a steady 60). The hand-off's worker waits for the GPU, then shows the
      // frame kVkDirectLeadMs after its paced moment; one that is later than that is shown at once.
      if (REXCVAR_GET(gpu_native_present_direct)) {
        constexpr double kVkDirectLeadMs = 9.0;  // (GPU work ends up to ~5 ms after the paced moment)
        if (g.out.presenter) g.out.presenter->SetGuestOutputUnpaced(true);
        present_to_presenter_vk(vk_frame, nullptr, moment + kVkDirectLeadMs);
      } else {
        if (g.out.presenter) g.out.presenter->SetGuestOutputUnpaced(false);
        present_to_presenter_vk(vk_frame);  // (reports the vblank itself, once handed over)
      }
#if GE_NATIVE_D3D12
    } else if (via_thread) {
      // On the present thread, each picture at its time (interp_schedule). The presenter shows each at
      // once (SetGuestOutputUnpaced while the thread is in use). Back at 60 with pictures still queued:
      // the real frame at its moment, after them.
      uint32_t last_k = real_k;
      if (scheduled) {
        for (uint32_t i = 0; i < npics; ++i) {
          const Interp::Picture& pic = pics[i];
          if (pic.k == UINT32_MAX || (pic.real && !show_real)) continue;
          present_at(pic.at, pic.k, pic.repeat);
          last_k = pic.k;
        }
      } else {
        g_interp.last_scheduled = std::max(moment, g_interp.last_scheduled + 0.05);
        present_at(g_interp.last_scheduled, real_k);
      }
      g.out.next = (last_k + 1) % g.out.count;
    } else if (g.out.presenter) {
      // Frame Rate 60: pace_present has waited for this frame's moment, so the presenter shows it now
      // (gpu_native_present_direct, #52: see the Vulkan path above).
      const bool direct = REXCVAR_GET(gpu_native_present_direct);
      g.out.presenter->SetGuestOutputUnpaced(direct);
      present_to_presenter(g.out.next);
      g.out.next = (g.out.next + 1) % g.out.ring;  // (3, as before Frame Smoothing)
      // Not direct: the presenter shows a refreshed frame on its pacing thread at "guest
      // vblank + present_pacing_offset_us"; without the Xenos vsync worker
      // nothing reported vblanks, so frames only reached the screen when
      // something else repainted the window (the black main menu). This frame
      // is already paced: report a vblank that puts its moment just after now.
      if (!direct) report_frame_to_presenter(g.out.presenter, std::chrono::steady_clock::now(), 2000);
#endif
    } else {
      g.swapchain->present(index, &signal, 1);
    }
    if (!via_thread && !scheduled) note_picture();
    note_present();
  }
  // (What the next frame checks before blending: this frame's last submission.)
  g_interp.last_fence = !g_interp.on ? nullptr : interp_made_n ? g_interp.fences[g.slot][last_sub].get() : g.fence;
  g_interp.present_end_ms = now_ms();
  ge::names::FrameDone();
  interp_frame_done(hide);
  // Next frame records into the next slot once the GPU is done with the frame
  // that used it last (kFrames frames ago): the game thread doesn't wait for
  // this frame's GPU work, nor for one GPU clock stall.
  g.slot = (g.slot + 1) % kFrames;
  g.cmd = g.cmds[g.slot].get();
  {  // Frame Rate for the next frame: recorded through g_rec while it's above 60.
    const uint32_t want = interp_mode();
    interp_log_mode(want);
    bool rec = want > 1 && interp_ensure() && interp_ensure_frames(want);
    // Vulkan: 12 shared frames in the hand-off while it's on, 3 (as before) while it's off; the presenter
    // shows each picture at once while it's on (the worker waits for its time).
    if (g.out.vk && rec != g_interp.on) {
      if (!ge::native_vk::SetFrames(rec ? 12 : 3)) rec = false;
      if (g.out.presenter) g.out.presenter->SetGuestOutputUnpaced(rec || REXCVAR_GET(gpu_native_present_direct));
    }
    if (rec && !g_interp.on) {
      g_interp.prev_ok = false;  // (the last frame's draws weren't kept)
      g_interp.last_moment = g_interp.window_end = 0;
    }
    if (rec) interp_adapt();
    g_interp.subs = !rec ? 0 : std::min(Interp::kSubMax, g_interp.mode == Interp::kMapped ? want + 1 : want - 1);
    g_interp.on = rec;
    g_rec.rec = rec;
    if (rec) {
      g_rec.real = g.cmd;
      g.cmd = &g_rec;
    }
  }
  g.fence = g.fences[g.slot].get();
  const bool finished = g.pending[g.slot];
  // (Vulkan: the worker is done with that frame's fence before it is reset.)
  if (g.out.vk && finished) ge::native_vk::WaitPresent(g.out.vk_handoff[g.slot]);
  const double p4 = now_ms();
  if (finished) { g.queue->waitForCommandFence(g.fence); g.pending[g.slot] = false; }
  // (The slot's in-between pictures read its upload ring and constants after the real list.)
  for (uint32_t s = 0; s < Interp::kSubMax; ++s)
    if (g_interp.pending[g.slot][s]) {
      g.queue->waitForCommandFence(g_interp.fences[g.slot][s].get());
      g_interp.pending[g.slot][s] = false;
    }
  if (g_interp.timed[g.slot] && g_interp.gpu_times) {  // their GPU time (Direct3D 12)
    g_interp.gpu_times->queryResults();
    const uint64_t* ts = g_interp.gpu_times->getResults() + g.slot * Interp::kSubMax * 2;  // nanoseconds
    for (uint32_t s = 0; s < g_interp.timed[g.slot]; ++s) {
      const double ms = ts[2 * s + 1] > ts[2 * s] ? double(ts[2 * s + 1] - ts[2 * s]) / 1e6 : -1.0;
      if (ms >= 0 && ms < 50.0) g_interp.replay_gpu_ms += (ms - g_interp.replay_gpu_ms) * 0.05;
    }
    g_interp.timed[g.slot] = 0;
  }
  g.present_ms[0] = p1 - p0; g.present_ms[1] = p3 - p2; g.present_ms[2] = p4 - p3; g.present_ms[3] = now_ms() - p4;
  g.const_used = 0;
  g.const_dedup.clear();
  drain_debug_messages("frame");
  // GPU time of that finished frame's work (submitted at once, so no CPU gaps
  // inside), logged like the Xenos backend's "ge gpu time" line every 600 frames.
  if (g.timestamps && finished) {
    g.timestamps->queryResults();
    const uint64_t* ts = g.timestamps->getResults() + g.slot * 2;  // nanoseconds
    const double ms = ts[1] > ts[0] ? double(ts[1] - ts[0]) / 1e6 : 0.0;
    if (ms > 0 && ms < 50.0) g_interp.real_gpu_ms += (ms - g_interp.real_gpu_ms) * 0.05;
    const uint64_t copy_start = g.timestamps->getResults()[2 * kFrames + g.slot];  // constants copy, just before the frame
    g.copy_ms_sum += ts[0] > copy_start && ts[0] - copy_start < 100000000ull ? double(ts[0] - copy_start) / 1e6 : 0.0;
    g.gpu_ms_sum += ms;
    g.gpu_ms_max = std::max(g.gpu_ms_max, ms);
    if (++g.gpu_frames >= 600) {
      REXKRNL_INFO("GENATIVE gpu time per frame: {:.2f} ms (max {:.2f}) + constants copy {:.2f} ms",
                   g.gpu_ms_sum / g.gpu_frames, g.gpu_ms_max, g.copy_ms_sum / g.gpu_frames);
      g.gpu_ms_sum = g.gpu_ms_max = g.copy_ms_sum = 0;
      g.gpu_frames = 0;
    }
  }
  g.upload_used = 0;
  for (int i = 0; i < 5; ++i) { g.last_sect[i] = g.sect[i]; g.sect[i] = 0; }
  g.last_vdecode_ms = g.vdecode_ms; g.vdecode_ms = 0;
  g.last_flush_ms = g.flush_ms; g.last_alloc_ms = g.alloc_ms; g.last_hash_ms = g.hash_ms; g.flush_ms = g.alloc_ms = g.hash_ms = 0; g.last_flushes = g.flushes; g.flushes = 0;
  g.last_tex_decode_ms = g.tex_decode_ms; g.last_tex_mip_ms = g.tex_mip_ms; g.tex_decode_ms = g.tex_mip_ms = 0;
  g.last_vcache_hits = g.vcache_hits; g.last_vcache_misses = g.vcache_misses; g.vcache_hits = g.vcache_misses = 0;
  // Buffers dropped two or more frames ago are no longer used by the GPU.
  std::erase_if(g.retired_textures, [](const auto& r) {
    if (r.frame + kFrames > g.frames) return false;
    if (r.slot) (r.volume ? g.free_volume_slots : g.free_slots).push_back(r.slot);
    return true;
  });
  std::erase_if(g.retired_sets, [](const auto& r) { return r.frame + kFrames <= g.frames; });
  std::erase_if(g.retired, [](const auto& r) {
    if (r.frame + kFrames > g.frames) return false;
    r.pool->free_lists[r.alloc.size_class].push_back(r.alloc);
    return true;
  });
  // Converted geometry stays while the stage lasts (dropped at a stage change,
  // begin_frame): each graphics mode has its own models, and dropping the other
  // mode's after 10 s unused made a switch after a while convert them all again
  // in one frame (a stutter). Past a budget, geometry unused for 10 s goes.
  if ((g.frames % 600) == 0) {
    uint64_t bytes = 0;
    for (const auto& [key, e] : g.vertex_cache) bytes += e.capacity;
    for (const auto& [key, e] : g.index_cache) bytes += e.capacity;
    const bool over = bytes > kGeometryBudget;
    if (over) REXKRNL_INFO("GENATIVE geometry cache {} MB over budget: unused entries released", bytes >> 20);
    else if (REXCVAR_GET(gpu_native_frame_stats) > 0)
      REXKRNL_INFO("GENATIVE geometry cache {} MB ({} vertex, {} index buffers)", bytes >> 20, g.vertex_cache.size(),
                   g.index_cache.size());
    for (auto it = g.vertex_cache.begin(); it != g.vertex_cache.end();) {
      if (!over || g.frames - it->second.last_frame <= 600) { ++it; continue; }
      retire(g.vertex_pool, it->second.buffer);
      it = g.vertex_cache.erase(it);
    }
    for (auto it = g.index_cache.begin(); it != g.index_cache.end();) {
      if (!over || g.frames - it->second.last_frame <= 600) { ++it; continue; }
      retire(g.index_pool, it->second.buffer);
      it = g.index_cache.erase(it);
    }
  }
  ++g.stage_frames;
  const uint32_t camera = g32(0x82F1F920u);
  const bool scene = (camera >= 1 && camera <= 3) || camera == 7;  // the opening, the closing scene
  if (!scene) ++g.play_frames;
  else if (REXCVAR_GET(gpu_native_level_start_frames) > 0) g.play_frames = 0;
  if (g.play_frames <= 120 && g.skip_reason[6]) {
    ++g.late_frames;
    g.late_draws += g.skip_reason[6];
    g.late_last = g.stage_frames;
    if (g.late_frames <= 40) REXKRNL_INFO("GENATIVE late textures: frame {} camera {} draws {}", g.stage_frames, camera, g.skip_reason[6]);
  }
  if (g.play_frames == 120 && !scene && g.textures_stage != 90)
    REXKRNL_INFO("GENATIVE stage {}: from its start to 2 s of play ({} frames), {} left out {} draws whose texture was not "
                 "ready (the last at {})", g.textures_stage, g.stage_frames, g.late_frames, g.late_draws, g.late_last);
  g.last_pipe_ms = g.pipe_ms; g.last_tex_ms = g.tex_ms; g.last_pipe_n = g.pipe_n; g.last_tex_n = g.tex_n;
  g.pipe_ms = g.tex_ms = 0; g.pipe_n = g.tex_n = 0; g.tex_requests = 0;
  if ((g.frames % 600) == 599) {
    auto used = [](const BufferPool& p) {
      uint64_t free_bytes = 0;
      for (uint32_t c = 0; c < kSizeClasses; ++c) free_bytes += p.free_lists[c].size() * class_bytes(c);
      return fmt::format("{} chunks, {:.1f} MB free-listed, {:.1f} MB bump left", p.chunks.size(), free_bytes / 1048576.0,
                         p.bump == UINT64_MAX ? 0.0 : (p.chunk - std::min(p.bump, p.chunk)) / 1048576.0);
    };
    REXKRNL_INFO("GENATIVE pools: vertex {} ({} entries); index {} ({} entries); constants {:.1f} MB last frame; "
                 "{} textures, {} slots left",
                 used(g.vertex_pool), g.vertex_cache.size(), used(g.index_pool), g.index_cache.size(),
                 g.const_used / 1048576.0, g.textures_by_fetch.size(), texture_slots_left());
  }
  if (++g.frames == 1 || (g.frames % 600) == 0)
    REXKRNL_INFO("GENATIVE frame {}: {} draws, {} skipped (shader {} decl {} prim {} range {} stream {} pipeline {}), "
                 "{} depth copies in all",
                 g.frames, g.draws, g.skipped, g.skip_reason[0], g.skip_reason[1], g.skip_reason[2],
                 g.skip_reason[3], g.skip_reason[4], g.skip_reason[5], g.depth_copies);
}

// Submits what has been recorded this frame, waits, and carries on with an
// empty upload ring (level loads upload far more texture data than fits).
void flush_mid_frame() {
  if (!g.recording) { g.upload_used = 0; return; }
  const double t0 = now_ms();
  struct T { double t0; ~T() { g.flush_ms += now_ms() - t0; } } timer{t0};
  g.cmd->end();
  submit_frame_lists(nullptr, 0, nullptr, 0);
  g.queue->waitForCommandFence(g.fence);
  g.upload_used = 0;
  g.const_used = 0;
  g.const_dedup.clear();
  g.cmd->begin();
  g_rec.bad = true;  // (Frame Smoothing: the first part is gone; this frame isn't replayed)
  g.layout_bound = false;
  g.bound_fb = nullptr;
  bind_target();
  ++g.flushes;
}

// Textures a compute pass writes: UNORDERED_ACCESS is D3D12's flag, STORAGE Vulkan's.
constexpr RenderTextureFlags kStorageTexture = RenderTextureFlag::UNORDERED_ACCESS | RenderTextureFlag::STORAGE;

// Depth resolve (D3DRESOLVE_DEPTHSTENCIL, flag 0x4): the scene's depth into an
// R32F texture the game samples (the ZSprite pass reads it back as depth), and
// its stencil into an RGBA8 texture (every channel = stencil / 255) for the
// game's 8888 texture over the same memory (the fade pass's alpha, #32).
// Sample 0 of each pixel, as the game asks for one fragment. While nothing has
// written depth or stencil since the last clear, 1x1 textures of the clear
// values are enough (and cheaper); otherwise a compute pass copies the target.
constexpr char kDepthCopyShader[] = R"(
#ifdef MSAA
Texture2DMS<float> src : register(t0);
Texture2DMS<uint2> src_stencil : register(t2);
#else
Texture2D<float> src : register(t0);
Texture2D<uint2> src_stencil : register(t2);
#endif
RWTexture2D<float> dst : register(u1);
// (SPIR-V would take float4 as rgba32f; the texture is RGBA8.)
[[vk::image_format("rgba8")]] RWTexture2D<float4> dst_stencil : register(u3);
[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {
  uint w, h;
  dst.GetDimensions(w, h);
  if (id.x >= w || id.y >= h) return;
#ifdef MSAA
  dst[id.xy] = DEPTH(src.Load(int2(id.xy), 0));
  const uint2 s = src_stencil.Load(int2(id.xy), 0);
#else
  dst[id.xy] = DEPTH(src.Load(int3(id.xy, 0)));
  const uint2 s = src_stencil.Load(int3(id.xy, 0));
#endif
#ifdef STENCIL_IN_Y
  const float v = float(s.y & 0xFF) / 255.0;  // D3D12: the stencil plane reads as (0, stencil)
#else
  const float v = float(s.x & 0xFF) / 255.0;  // Vulkan: the stencil aspect reads as (stencil, ...)
#endif
  dst_stencil[id.xy] = float4(v, v, v, v);
}
)";

RenderDescriptorSetBuilder depth_set_builder() {
  RenderDescriptorSetBuilder sb;
  sb.begin();
  sb.addTexture(0);
  sb.addReadWriteTexture(1);
  sb.addTexture(2);
  sb.addReadWriteTexture(3);
  sb.end();
  return sb;
}

bool ensure_depth_pass() {
  if (g.depth_pipe) return true;
  if (g.depth_pass_failed) return false;
  g.depth_pass_failed = true;  // until it is up
  std::string source = kDepthCopyShader;
  if (g.msaa.sampleCount > 1) source = "#define MSAA 1\n" + source;
  if (!g_vulkan) source = "#define STENCIL_IN_Y 1\n" + source;
  source = (g_reversed_z ? "#define DEPTH(d) (1.0 - (d))\n" : "#define DEPTH(d) (d)\n") + source;
  std::vector<uint8_t> dxil;
  std::string errors;
  if (!ge::native_shaders::CompileDxil(source, L"cs_6_0", dxil, errors)) {
    REXKRNL_WARN("GENATIVE depth copy shader: {}", errors.substr(0, 300));
    return false;
  }
  RenderPipelineLayoutBuilder lb;
  lb.begin();
  lb.addDescriptorSet(depth_set_builder());
  lb.end();
  g.depth_layout = lb.create(g.device.get());
  g.depth_shader = g.device->createShader(dxil.data(), dxil.size(), "main",
                                         g_vulkan ? RenderShaderFormat::SPIRV : RenderShaderFormat::DXIL);
  g.depth_view = g.scene_depth->createTextureView(RenderTextureViewDesc::Texture2D(kDepthFormat));
  g.stencil_view = g.scene_depth->createTextureView(RenderTextureViewDesc::Texture2D(RenderFormat::R8_UINT));
  g.depth_pipe = g.device->createComputePipeline(RenderComputePipelineDesc(g.depth_layout.get(), g.depth_shader.get(), 8, 8, 1));
  if (!g.depth_pipe) return false;
  g.depth_pass_failed = false;
  return true;
}

// A 1x1 texture of `bytes` (4) in `format`, recorded now.
void upload_1x1(std::unique_ptr<RenderTexture>& tex, uint32_t& slot, RenderFormat format,
                const void* bytes) {
  if (tex) g.retired_textures.push_back({g.frames, std::move(tex), slot});
  tex = g.device->createTexture(RenderTextureDesc::Texture2D(1, 1, 1, format));
  slot = alloc_texture_slot();
  ensure_room(512);
  const uint64_t off = upload_alloc(256, 512);
  if (off == UINT64_MAX) return;
  std::memcpy(g.upload_ptr + off, bytes, 4);
  g.cmd->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(tex.get(), RenderTextureLayout::COPY_DEST));
  g.cmd->copyTextureRegion(RenderTextureCopyLocation::Subresource(tex.get(), 0),
                           RenderTextureCopyLocation::PlacedFootprint(g.upload.get(), format, 1, 1, 1, 64, off));
  g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(tex.get(), RenderTextureLayout::SHADER_READ));
  set_texture_slot(slot, tex.get());
}

void native_depth_resolve(uint32_t dest) {
  ResolvedTexture& r = g.resolved[dest];
  // The texture the game reads the stencil through has the same base address.
  g.stencil_alias[g32(dest + 28 + 4) & 0xFFFFF000u] = dest;
  r.written_frame = g.frames + 1;
  if (dest == g32(kFadeDepthTexture)) fade_begin(dest, r);
  if (!g.depth_written || !g_depth_copy) {  // every texel is the clear value
    const float value = g.depth_clear;
    const uint64_t content = std::bit_cast<uint32_t>(value) | (uint64_t(g.stencil_clear) << 32);
    if (r.depth_pending) std::erase(g.depth_pending, dest);
    r.depth_pending = false;
    if (r.texture && r.span == 1 && r.content == content) return;
    upload_1x1(r.texture, r.slot, RenderFormat::R32_FLOAT, &value);
    ++r.made;
    const uint8_t s = uint8_t(g.stencil_clear);
    const uint8_t sb[4] = {s, s, s, s};
    upload_1x1(r.stencil, r.stencil_slot, RenderFormat::R8G8B8A8_UNORM, sb);
    r.span = 1;
    r.content = content;
    g.bound_fb = nullptr;
    bind_target();
    return;
  }
  if (!ensure_depth_pass()) return;
  if (r.texture && r.span == 0 && r.content == g.depth_gen) return;  // already holds this depth
  if (!r.texture || !r.stencil || r.span != 0) {  // full size
    if (r.texture) g.retired_textures.push_back({g.frames, std::move(r.texture), r.slot});
    if (r.stencil) g.retired_textures.push_back({g.frames, std::move(r.stencil), r.stencil_slot});
    r.texture = g.device->createTexture(RenderTextureDesc::Texture2D(g_scene_w, g_scene_h, 1, RenderFormat::R32_FLOAT,
                                                                    kStorageTexture));
    ++r.made;
    r.slot = alloc_texture_slot();
    r.stencil = g.device->createTexture(RenderTextureDesc::Texture2D(g_scene_w, g_scene_h, 1,
                                                                    RenderFormat::R8G8B8A8_UNORM,
                                                                    kStorageTexture));
    r.stencil_slot = alloc_texture_slot();
    r.span = 0;
    r.content = 0;
    std::unique_ptr<RenderDescriptorSet>& set = g.depth_sets[dest];
    if (set) g.retired_sets.push_back({g.frames, std::move(set)});
    set = depth_set_builder().create(g.device.get());
    set->setTexture(0, g.scene_depth.get(), RenderTextureLayout::SHADER_READ, g.depth_view.get());
    set->setTexture(1, r.texture.get(), RenderTextureLayout::GENERAL);
    set->setTexture(2, g.scene_depth.get(), RenderTextureLayout::SHADER_READ, g.stencil_view.get());
    set->setTexture(3, r.stencil.get(), RenderTextureLayout::GENERAL);
  }
  if (!r.depth_pending) {
    r.depth_pending = true;
    g.depth_pending.push_back(dest);
  }
}

// The copy of a recorded depth resolve: the scene depth as it is now.
void copy_pending_depth(uint32_t dest, ResolvedTexture& r) {
  r.depth_pending = false;
  std::erase(g.depth_pending, dest);
  if (r.content == g.depth_gen) return;
  g.cmd->barriers(RenderBarrierStage::COMPUTE, {RenderTextureBarrier(g.scene_depth.get(), RenderTextureLayout::SHADER_READ),
                                                RenderTextureBarrier(r.texture.get(), RenderTextureLayout::GENERAL),
                                                RenderTextureBarrier(r.stencil.get(), RenderTextureLayout::GENERAL)});
  g.cmd->setComputePipelineLayout(g.depth_layout.get());
  g.cmd->setPipeline(g.depth_pipe.get());
  g.cmd->setComputeDescriptorSet(g.depth_sets[dest].get(), 0);
  g.cmd->dispatch((g_scene_w + 7) / 8, (g_scene_h + 7) / 8, 1);
  r.content = g.depth_gen;
  ++g.depth_copies;
  g.cmd->barriers(RenderBarrierStage::GRAPHICS, {RenderTextureBarrier(g.scene_depth.get(), RenderTextureLayout::DEPTH_WRITE),
                                                 RenderTextureBarrier(r.texture.get(), RenderTextureLayout::SHADER_READ),
                                                 RenderTextureBarrier(r.stencil.get(), RenderTextureLayout::SHADER_READ)});
  set_texture_slot(r.slot, r.texture.get());
  set_texture_slot(r.stencil_slot, r.stencil.get());
  g.bound_fb = nullptr;
  bind_target();
}

// Before a draw or clear changes the scene depth: recorded depth resolves are
// copied now if their texture has been sampled lately (so it gets the depth as
// it was at the resolve); the rest stay recorded and cost nothing unless a
// draw samples them later (then they get the depth of that moment).
void depth_will_change() {
  for (size_t i = 0; i < g.depth_pending.size();) {
    const uint32_t dest = g.depth_pending[i];
    ResolvedTexture& r = g.resolved[dest];
    if (r.depth_used_frame && r.depth_used_frame + 120 > g.frames + 1)
      copy_pending_depth(dest, r);  // erases it from the list
    else
      ++i;
  }
}

// Resolve: the bound target's colour into a texture keyed by the guest
// destination (depth: native_depth_resolve); the game resolves each EDRAM tile
// separately, so repeats with no draws in between are skipped. Flags (XDK):
// 0x4 depth/stencil, 0x8 all fragments, 0x10.. one fragment, 0x100 / 0x200
// clear colour / depth afterwards (the game clears explicitly as well).
void native_resolve_copy(uint32_t dest) {
  if (dest == g.last_resolve_dest && !g.draws_since_resolve) return;
  g.last_resolve_dest = dest;
  g.draws_since_resolve = false;
  ResolvedTexture& r = g.resolved[dest];
  if (!r.texture) {
    r.texture = g.device->createTexture(RenderTextureDesc::Texture2D(g_scene_w, g_scene_h, 1, kSceneFormat));
    r.slot = alloc_texture_slot();
    set_texture_slot(r.slot, r.texture.get());
  }
  if (g.bound_scene) {
    copy_scene_to(r.texture.get());
  } else {
    g.cmd->barriers(RenderBarrierStage::COPY, {RenderTextureBarrier(g.bound_color, RenderTextureLayout::COPY_SOURCE),
                                               RenderTextureBarrier(r.texture.get(), RenderTextureLayout::COPY_DEST)});
    g.cmd->copyTexture(r.texture.get(), g.bound_color);
  }
  g.cmd->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(r.texture.get(), RenderTextureLayout::SHADER_READ));
  g.bound_fb = nullptr;  // the source left COLOR_WRITE: bind it again
  bind_target();
  r.written_frame = g.frames + 1;
  if (g_interp.on) {  // (Frame Smoothing: the textures this frame resolves into, saved around its replays)
    bool known = false;
    for (const auto& w : g_interp.written) known = known || w.tex == r.texture.get();
    if (!known) g_interp.written.push_back({r.texture.get(), g_scene_w, g_scene_h});
  }
  prof_mark(fmt::format("resolve {:08X}", dest));
}

// clear_color: four floats, read in full by this call.
void native_resolve(uint32_t dest, uint32_t flags, uint32_t clear_color, float clear_z) {
  if (!dest || !ensure_device() || REXCVAR_GET(gpu_native_skip_resolves)) return;
  begin_frame();
  if (flags & 0x4) {
    native_depth_resolve(dest);
    return;
  }
  bind_target();
  native_resolve_copy(dest);
  // The resolve's own clear (flags 0x100 colour, 0x200 depth) waits until the next
  // picture starts with a clear of its own that leaves part of the screen alone
  // (sub_821974B8): the game still reads the last picture at the start of a frame.
  if (g.bound_scene && (flags & 0x100) && clear_color) {
    for (int i = 0; i < 4; ++i) {
      const uint32_t u = g32(clear_color + i * 4);
      std::memcpy(&g.resolve_clear[i], &u, 4);
    }
    g.resolve_clear_z = clear_z;
    g.resolve_clear_set = true;
  }
}

}  // namespace

namespace ge { bool NativeRendererActive(); }  // ge_native_menu.cpp: fixed for the run
namespace ge {  // ge_hooks.cpp: GPU loss hook and crash log
void NativeReportDeviceLost() { report_device_lost(); }
// D3D12 breadcrumbs and page-fault data for the devices made from here on. Called
// before the presenter makes its device: the native renderer's D3D12CreateDevice
// on the same GPU gets that same device back.
#if GE_NATIVE_D3D12
void NativeEnableDred() {
  if (!REXCVAR_GET(gpu_native_dred)) return;
  ID3D12DeviceRemovedExtendedDataSettings* dred = nullptr;
  if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dred)))) {
    dred->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
    dred->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
    dred->Release();
  }
}
bool NativeDeviceLost() { return g_watch_dev && g_watch_dev->GetDeviceRemovedReason() != S_OK; }
#else
void NativeEnableDred() {}
bool NativeDeviceLost() { return false; }
#endif
// Pictures shown so far (Show FPS), whether Frame Rate is drawing in-between pictures, the screen's rate.
uint64_t NativePicturesShown() { return g_pictures_new.load(std::memory_order_relaxed); }  // (repeats left out)
bool NativeFrameRateOn() { return g_interp.on; }
double NativeDisplayRefreshHz() { return display_refresh_hz(); }
// A level fix rewrote texture bytes at guest physical [lo, hi): the native
// renderer's cached copies there upload again at its next frame (any thread).
void NativeRefreshTextures(uint32_t phys_lo, uint32_t phys_hi) {
  std::lock_guard<std::mutex> lock(g_refresh_mutex);
  if (g_refresh_hi) {
    g_refresh_lo = std::min(g_refresh_lo, phys_lo);
    g_refresh_hi = std::max(g_refresh_hi, phys_hi);
  } else {
    g_refresh_lo = phys_lo;
    g_refresh_hi = phys_hi;
  }
}
}  // namespace ge
#define NATIVE_ON() ge::NativeRendererActive()

// The game's frame limiter (native/native_hooks.toml): it spins until
// (now - last) * 60 reaches `limit` (1000000: 1/60 s in microseconds). Sleep
// through all but the last ~1.5 ms of that on a high-resolution timer; the
// game's own loop then waits out the rest, so its timing is unchanged.
// The frame's length in 60ths of a second (sub_821898D0 at 0x82189E60: r29 = the
// length, r10 = the last frame's time, r11 = this one's; the game keeps r10 + r29
// for the next frame). It has no upper limit: after the PC slept in a mission, the
// game caught up with the whole night. More than five seconds is taken as a quarter
// of one. Not in a network game, whose clocks run together.
void ge_long_frame(PPCRegister& r10, PPCRegister& r11, PPCRegister& r29) {
  if (r29.s32 <= 300 || rex::kernel::xam::GeNetworkGameActive()) return;
  REXKRNL_INFO("GECLOCK {:.1f} s without a frame: left out of the game's time", r29.s32 / 60.0);
  r29.s64 = 15;
  r10.u64 = r11.u32 - 15u;
}

void ge_native_frame_wait(PPCRegister& r3, PPCRegister& r31, PPCRegister& r23) {
  if (!NATIVE_ON()) return;
  const uint64_t elapsed = r3.u64 - r31.u64;
  const uint64_t frame_us = r23.u64 / 60;
  constexpr uint64_t kMarginUs = 1500;
  // Frame Smoothing's budget: the limiter's wait is spare time, not the game thread's work.
  if (r3.u64 >= r31.u64 && elapsed < frame_us && frame_us <= 100000)
    g_interp.limiter_wait_ms.store(double(frame_us - elapsed) / 1000.0, std::memory_order_relaxed);
  if (r3.u64 < r31.u64 || elapsed >= frame_us || frame_us - elapsed <= kMarginUs || frame_us > 100000) return;
#if defined(_WIN32)
  static thread_local HANDLE timer =
      CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
  LARGE_INTEGER due;
  due.QuadPart = -int64_t(frame_us - elapsed - kMarginUs) * 10;  // 100 ns units
  if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, INFINITE);
#else
  PreciseSleepMicroseconds(frame_us - elapsed - kMarginUs);
#endif
}

// D3DDevice_SetGammaRamp(pDevice, Flags, pRamp): D3DGAMMARAMP, 256 big-endian
// WORDs per channel (R, G, B). GoldenEye sets a non-linear one after startup
// (Xenos: entry 64 -> 193 of 1023); the output pass applies it.
extern "C" REX_FUNC(sub_821955C8) {
  if (NATIVE_ON() && ctx.r5.u32) {
    for (uint32_t i = 0; i < 256 * 3; ++i) g.gamma_ramp[i] = uint16_t(g32(ctx.r5.u32 + (i & ~1u) * 2) >> ((i & 1) ? 0 : 16));
    ++g.gamma_ramp_version;
    REXKRNL_INFO("GENATIVE gamma ramp set: R 8:{:04X} 64:{:04X} 128:{:04X} 192:{:04X} 255:{:04X}", g.gamma_ramp[8],
                 g.gamma_ramp[64], g.gamma_ramp[128], g.gamma_ramp[192], g.gamma_ramp[255]);
  }
  __imp__sub_821955C8(ctx, base);
}

// D3DDevice_CreateVertexShader / CreatePixelShader(pFunction) -> shader object.
extern "C" REX_FUNC(sub_8218F930) {
  const uint32_t blob = ctx.r3.u32;
  __imp__sub_8218F930(ctx, base);
  if (NATIVE_ON() && ctx.r3.u32) {
    g.created_blobs[ctx.r3.u32] = blob;
    g.shaders.erase(ctx.r3.u32);
    request_translation(ctx.r3.u32, true);
  }
}
extern "C" REX_FUNC(sub_8218F820) {
  const uint32_t blob = ctx.r3.u32;
  __imp__sub_8218F820(ctx, base);
  if (NATIVE_ON() && ctx.r3.u32) {
    g.created_blobs[ctx.r3.u32] = blob;
    g.shaders.erase(ctx.r3.u32);
    request_translation(ctx.r3.u32, false);
  }
}
// In-place shader registration: forget any host shader cached for that object,
// and watch it for translating ahead (warm_registered_shaders).
extern "C" REX_FUNC(sub_8218DFF8) {
  const uint32_t object = ctx.r3.u32;
  if (NATIVE_ON()) { g.shaders.erase(object); g.created_blobs.erase(object); prebuild_check_stage(); }
  __imp__sub_8218DFF8(ctx, base);
  if (NATIVE_ON() && object) { g.warm[object] = {true, 0, g.frames}; load_watch_add(object, true); }
}
extern "C" REX_FUNC(sub_8218DE00) {
  const uint32_t object = ctx.r3.u32;
  if (NATIVE_ON()) { g.shaders.erase(object); g.created_blobs.erase(object); prebuild_check_stage(); }
  __imp__sub_8218DE00(ctx, base);
  if (NATIVE_ON() && object) { g.warm[object] = {false, 0, g.frames}; load_watch_add(object, false); }
}

// D3DDevice_SetStreamSource(pDevice, Stream, pVB, Offset, Stride).
extern "C" REX_FUNC(sub_821953D8) {
  if (NATIVE_ON() && ctx.r4.u32 < 16) g_streams[ctx.r4.u32] = {ctx.r5.u32, ctx.r6.u32, ctx.r7.u32};
  __imp__sub_821953D8(ctx, base);
}

// D3DDevice_SetTexture(pDevice, Sampler, pTexture). Jungle's untextured plants
// get their leaf texture first (ge_hooks.cpp). On this branch the probe's
// midasm hook holds the function's address, so this call is the one that runs.
void ge_jungle_set_texture(PPCRegister& r5);
struct {
  uint32_t texture = 0, before = 0;  // on sampler 0 now, and the one before it
  uint64_t dirty = 0;                // the call's r6: sampler 0's bit in the device's dirty mask
} g_sampler0;
extern "C" REX_FUNC(sub_8218BE00) {
  ge_jungle_set_texture(ctx.r5);
  if (NATIVE_ON() && ctx.r4.u32 < 32) g_textures[ctx.r4.u32] = ctx.r5.u32;
  if (ctx.r4.u32 == 0) {
    if (ctx.r5.u32 != g_sampler0.texture) g_sampler0.before = g_sampler0.texture;
    g_sampler0.texture = ctx.r5.u32;
    g_sampler0.dirty = ctx.r6.u64;
  }
  __imp__sub_8218BE00(ctx, base);
}

// D3DDevice_DrawIndexedVertices(pDevice, PrimType, BaseVertexIndex, StartIndex, IndexCount).
void draw_indexed_vertices(PPCContext& ctx, uint8_t* base);
// Train's untextured locomotive walls (18 quads): drawn with a plate texture that
// repeats and the UV scale the material lacks (c28, c_uvscaleDynamic; 128 UV units
// = one plate), then everything is put back. Both renderers read the device's
// state, so both get it. See ge_train_wall_plate in ge_hooks.cpp.
uint32_t ge_train_wall_plate(uint8_t* base, uint32_t bound, uint32_t before);
extern "C" REX_FUNC(sub_8219A6A0) {
  const uint32_t bound = g_sampler0.texture;
  const uint32_t plate = ctx.r4.u32 == 13 && ctx.r7.u32 == 72 ? ge_train_wall_plate(base, bound, g_sampler0.before) : 0;
  if (!plate) {
    draw_indexed_vertices(ctx, base);
    return;
  }
  constexpr uint32_t kUvScale = 28, kClampXY = 0xFC00u;  // fetch constant dword 0, bits 10-15: 0 = repeat
  const PPCContext call = ctx;
  const uint32_t dev = ctx.r3.u32, before = g_sampler0.before;
  uint8_t* const fetch0 = base + dev + 1152;
  uint8_t* const scale = base + dev + kDevVsConsts + kUvScale * 16;
  auto set_texture = [&](uint32_t tex) {
    ctx = call;
    ctx.r4.u64 = 0;
    ctx.r5.u64 = tex;
    ctx.r6.u64 = g_sampler0.dirty;
    sub_8218BE00(ctx, base);
  };
  auto set_clamp = [&](uint32_t bits) {
    const uint32_t v = __builtin_bswap32((g32(dev + 1152) & ~kClampXY) | bits);
    std::memcpy(fetch0, &v, 4);
  };
  auto set_scale = [&](const uint8_t* bytes) {
    std::memcpy(scale, bytes, 16);
    base[dev + kUvScale / 32] |= uint8_t(0x80u >> (kUvScale / 4 % 8));  // dirty: one bit for 4 constants, from the top
  };
  const uint32_t clamp = g32(dev + 1152) & kClampXY;
  uint8_t old_scale[16];
  std::memcpy(old_scale, scale, 16);
  const uint8_t plates[16] = {0x40, 0, 0, 0, 0x3F, 0x80, 0, 0, 0x3F, 0x80, 0, 0, 0x3F, 0x80, 0, 0};  // 2, 1, 1, 1
  set_texture(plate);
  set_clamp(0);
  set_scale(plates);
  ctx = call;
  draw_indexed_vertices(ctx, base);
  const PPCContext done = ctx;
  set_clamp(clamp);
  set_scale(old_scale);
  set_texture(bound);
  g_sampler0.before = before;
  ctx = done;
}
void draw_indexed_vertices(PPCContext& ctx, uint8_t* base) {
  if (NATIVE_ON()) {
    const uint32_t dev = ctx.r3.u32, prim = ctx.r4.u32, count = ctx.r7.u32, start = ctx.r6.u32;
    const int32_t base_vertex = ctx.r5.s32;
    const uint32_t ibo = g32(dev + 12428);
    if (ibo && count) {
      const bool wide = (g32(ibo) & 0x80000000u) != 0;
      const uint32_t addr = gpu_view(g32(ibo + 24) & ~3u);  // 0xE0000000+ buffers: data is 4 KB on
      native_draw(dev, prim, count, nullptr, base_vertex, 0, 0, 0, !wide, addr + start * (wide ? 4 : 2), wide);
    }
  }
  __imp__sub_8219A6A0(ctx, base);
}

// D3DDevice_DrawVertices(pDevice, PrimType, StartVertex, VertexCount).
extern "C" REX_FUNC(sub_8219A2B8) {
  if (NATIVE_ON()) native_draw(ctx.r3.u32, ctx.r4.u32, ctx.r6.u32, nullptr, 0, ctx.r5.u32, 0, 0);
  __imp__sub_8219A2B8(ctx, base);
}

// D3DDevice_DrawVerticesUP(pDevice, PrimType, VertexCount, pData, Stride).
extern "C" REX_FUNC(sub_8219A270) {
  if (NATIVE_ON()) native_draw(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, nullptr, 0, 0, ctx.r6.u32, ctx.r7.u32);
  __imp__sub_8219A270(ctx, base);
  g_up_data = 0;  // it draws through BeginVertices but ends inline, never calling EndVertices
}

// D3DDevice_BeginVertices(pDevice, PrimType, VertexCount, Stride) -> data pointer;
// the game fills it and calls EndVertices, which draws it here.
extern "C" REX_FUNC(sub_82199DC0) {
  const uint32_t prim = ctx.r4.u32, count = ctx.r5.u32, stride = ctx.r6.u32;
  __imp__sub_82199DC0(ctx, base);
  if (NATIVE_ON()) { g_up_prim = prim; g_up_count = count; g_up_stride = stride; g_up_data = ctx.r3.u32; }
}
extern "C" REX_FUNC(sub_8219A260) {
  if (NATIVE_ON() && g_up_data) {
    native_draw(ctx.r3.u32, g_up_prim, g_up_count, nullptr, 0, 0, g_up_data, g_up_stride);
    g_up_data = 0;
  }
  __imp__sub_8219A260(ctx, base);
}

// What D3DDevice_Clear covers, in scene pixels: the rects given (4 ints each),
// or with none the viewport, always kept inside the viewport. False when that is
// the whole picture. Letterbox gives the scene a smaller viewport; clearing the
// whole picture with its sky colour made the bars blue.
bool clear_rects(uint32_t dev, uint32_t count, uint32_t rects_at, std::vector<RenderRect>& out) {
  if (!g.bound_scene) return false;  // small targets: always cleared whole
  float f[4];
  for (int i = 0; i < 4; ++i) {
    const uint32_t u = g32(dev + kDevViewport + i * 4);
    std::memcpy(&f[i], &u, 4);
  }
  if (!(f[2] > 0) || !(f[3] > 0)) f[0] = f[1] = 0, f[2] = float(kGuestW), f[3] = float(kGuestH);
  const float x0 = std::max(f[0], 0.0f), y0 = std::max(f[1], 0.0f);
  const float x1 = std::min(f[0] + f[2], float(kGuestW)), y1 = std::min(f[1] + f[3], float(kGuestH));
  auto add = [&](float l, float t, float r, float b) {
    l = std::max(l, x0); t = std::max(t, y0); r = std::min(r, x1); b = std::min(b, y1);
    if (r <= l || b <= t) return;
    out.emplace_back(int32_t(std::lround(l * g_scene_scale)), int32_t(std::lround(t * g_scene_scale)),
                     std::min(int32_t(std::lround(r * g_scene_scale)), int32_t(g_scene_w)),
                     std::min(int32_t(std::lround(b * g_scene_scale)), int32_t(g_scene_h)));
  };
  if (count == 0 || rects_at == 0) {
    if (x0 <= 0 && y0 <= 0 && x1 >= float(kGuestW) && y1 >= float(kGuestH)) return false;
    add(x0, y0, x1, y1);
    return true;
  }
  for (uint32_t i = 0; i < std::min(count, 64u); ++i) {
    const uint32_t at = rects_at + i * 16;
    add(float(int32_t(g32(at))), float(int32_t(g32(at + 4))), float(int32_t(g32(at + 8))), float(int32_t(g32(at + 12))));
  }
  return !(out.size() == 1 && out[0] == RenderRect(0, 0, g_scene_w, g_scene_h));
}

// D3DDevice_Clear(pDevice, Count, pRects, Flags, Color, Z, Stencil).
// Another player's view (ge::g_hidden_view) is off screen: its clears would wipe this
// PC's depth before the fading bodies are laid over the scene, which then showed through
// walls and trees in co-op.
extern "C" REX_FUNC(sub_821974B8) {
  if (NATIVE_ON() && ge::g_hidden_view && REXCVAR_GET(ge_lan_hide_fades)) {
    NTRACE("hidden-view clear dropped (flags {:X})", ctx.r6.u32);
  } else if (NATIVE_ON() && ensure_device()) {
    begin_frame();
    bind_target();
    const bool starts_picture = !g.draws_since_resolve;
    g.draws_since_resolve = true;
    const uint32_t flags = ctx.r6.u32, c = ctx.r7.u32;
    std::vector<RenderRect> rects;  // empty: the whole target
    const bool whole = !clear_rects(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, rects);
    const RenderRect* rp = whole ? nullptr : rects.data();
    const uint32_t rn = whole ? 0 : uint32_t(rects.size());
    // A new picture that covers part of the screen: the rest is what the last
    // resolve cleared it to (Letterbox's bars), not the old picture.
    if (starts_picture && !whole && g.bound_scene && g.resolve_clear_set) {
// Another player's view (ge::g_hidden_view) is off screen: its clears would wipe this
// PC's depth before the fading bodies are laid over the scene, which then showed through
// walls and trees in co-op.
      const float* k = g.resolve_clear;
      g.cmd->clearColor(0, RenderColor(k[0], k[1], k[2], k[3]));
      depth_will_change();
      g.cmd->clearDepthStencil(true, true, host_depth(g.resolve_clear_z), 0);
      g.depth_written = true;
      ++g.depth_gen;
    }
    g.resolve_clear_set = false;
    if ((flags & 1) && (whole || rn != 0)) {
      if (whole) g_clear_color.store(c);
      g.cmd->clearColor(0, RenderColor(((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f,
                                       (c & 0xFF) / 255.0f, ((c >> 24) & 0xFF) / 255.0f), rp, rn);
    }
    if ((flags & 0x30) && g.bound_scene && (whole || rn != 0)) {
      depth_will_change();
      g.cmd->clearDepthStencil(true, true, host_depth(float(ctx.f1.f64)), ctx.r9.u32 & 0xFF, rp, rn);
      if (whole) {
        g.depth_clear = float(ctx.f1.f64);
        g.stencil_clear = ctx.r9.u32 & 0xFF;
        g.depth_written = false;
      } else {
        g.depth_written = true;  // not one value everywhere any more
      }
      ++g.depth_gen;
      fade_depth_cleared(whole, rects);
    }
    prof_mark(fmt::format("clear {:X}", flags));
    NTRACE("clear flags {:X} color {:08X} z {} rects given {}: {}", flags, c, ctx.f1.f64, ctx.r4.u32,
           whole ? std::string("whole")
           : rn == 0 ? std::string("nothing")
                     : fmt::format("{} from {},{} to {},{}", rn, rects[0].left, rects[0].top, rects[0].right, rects[0].bottom));
  }
  __imp__sub_821974B8(ctx, base);
}

// D3DDevice_Resolve(pDevice, Flags, pSourceRect, pDestTexture, ...): copy the scene.
extern "C" REX_FUNC(sub_82197C48) {
  if (NATIVE_ON()) {
    NTRACE("resolve flags {:X} dest {:08X} clear colour at {:08X} z {}", ctx.r4.u32, ctx.r6.u32, ctx.r10.u32, ctx.f1.f64);
    native_resolve(ctx.r6.u32, ctx.r4.u32, ctx.r10.u32, float(ctx.f1.f64));
  }
  __imp__sub_82197C48(ctx, base);
}

// D3DDevice_SetRenderTarget / SetDepthStencilSurface: traced only (one scene target for now).
extern "C" REX_FUNC(sub_82195C00) {
  if (NATIVE_ON() && tracing()) {
    std::string w;
    for (uint32_t i = 0; ctx.r5.u32 && i < 16; ++i) w += fmt::format(" {:08X}", g32(ctx.r5.u32 + i * 4));
    NTRACE("set rt{} {:08X}:{}", ctx.r4.u32, ctx.r5.u32, w);
  }
  const uint32_t dev = ctx.r3.u32;
  if (NATIVE_ON() && ctx.r4.u32 == 0) g.guest_rt = ctx.r5.u32;
  __imp__sub_82195C00(ctx, base);
  if (NATIVE_ON()) NTRACE("  after set rt: dev+10936 {:08X} {:08X} {:08X}", g32(dev + 10936), g32(dev + 10940), g32(dev + 10944));
}
extern "C" REX_FUNC(sub_82195F68) {
  if (NATIVE_ON()) { NTRACE("set depth {:08X}", ctx.r4.u32); g.guest_depth = ctx.r4.u32; }
  __imp__sub_82195F68(ctx, base);
}

// D3DDevice_Swap(pDevice, pFrontBuffer, pParameters).
// Frame-time log for comparing the renderers: guest Swap-to-Swap intervals and
// the time spent inside Swap (guest D3D + native present) on the game thread.
void frame_stats(double interval_ms, double swap_ms) {
  static std::vector<double> intervals;
  static double swap_total = 0, swap_max = 0;
  const int32_t every = REXCVAR_GET(gpu_native_frame_stats);
  // (A quarter of a second is a freeze a player sees: always in the log, with where its time went.)
  if (interval_ms > (every <= 0 ? 250.0 : double(REXCVAR_GET(gpu_native_long_frame_ms))))
    REXKRNL_INFO("GENATIVE long frame {:.1f} ms (swap {:.1f}; present: acquire {:.1f} submit {:.1f} present {:.1f} "
                 "fence {:.1f}): {} pipelines {:.1f} ms, {} textures {:.1f} ms; draws: "
                 "parse {:.1f} indices {:.1f} decode {:.1f} total {:.1f} ms; vertex cache {} hits {} misses; texture decode {:.1f} "
                 "mips {:.1f} ms; vertex decode {:.1f} ms; {} mid-frame flushes {:.1f} ms; pool alloc {:.1f} ms; vertex hash {:.1f} ms",
                 interval_ms,
                 swap_ms, g.present_ms[0], g.present_ms[1], g.present_ms[2], g.present_ms[3], g.last_pipe_n, g.last_pipe_ms, g.last_tex_n, g.last_tex_ms, g.last_sect[0], g.last_sect[1],
                 g.last_sect[2], g.last_sect[4], g.last_vcache_hits, g.last_vcache_misses, g.last_tex_decode_ms,
                 g.last_tex_mip_ms, g.last_vdecode_ms, g.last_flushes, g.last_flush_ms, g.last_alloc_ms, g.last_hash_ms);
  if (every <= 0) return;
  if (interval_ms > 0) intervals.push_back(interval_ms);
  swap_total += swap_ms;
  swap_max = std::max(swap_max, swap_ms);
  if (intervals.size() < size_t(every)) return;
  std::vector<double> v = intervals;
  std::sort(v.begin(), v.end());
  double sum = 0;
  for (double x : v) sum += x;
  const auto pct = [&](double q) { return v[std::min(v.size() - 1, size_t(q * double(v.size())))]; };
  REXKRNL_INFO("GENATIVE frame_stats {} {} frames: avg {:.3f} ms p50 {:.3f} p99 {:.3f} max {:.3f} | swap avg {:.3f} "
               "max {:.3f} ms | thread {}", NATIVE_ON() ? "native" : "xenos", v.size(), sum / double(v.size()),
               pct(0.5), pct(0.99), v.back(), swap_total / double(v.size()), swap_max, GetCurrentThreadId());
  // Spread of the intervals: <15.7, 15.7-16.2, 16.2-16.7, 16.7-17.2, 17.2-17.7, 17.7-19, 19-25, >25 ms.
  int hist[8] = {};
  for (double x : v) {
    const double edges[] = {15.7, 16.2, 16.7, 17.2, 17.7, 19.0, 25.0};
    int b = 0;
    while (b < 7 && x >= edges[b]) ++b;
    ++hist[b];
  }
  REXKRNL_INFO("GENATIVE frame_hist {} {} {} {} {} {} {} {}", hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6],
               hist[7]);
  if (!g.present_intervals.empty()) {
    int phist[8] = {};
    double pmax = 0;
    for (double x : g.present_intervals) {
      const double edges[] = {15.7, 16.2, 16.7, 17.2, 17.7, 19.0, 25.0};
      int b = 0;
      while (b < 7 && x >= edges[b]) ++b;
      ++phist[b];
      pmax = std::max(pmax, x);
    }
    double psum = 0, psq = 0;
    for (double x : g.present_intervals) { psum += x; psq += x * x; }
    const double pmean = psum / g.present_intervals.size();
    REXKRNL_INFO("GENATIVE present_hist {} {} {} {} {} {} {} {} | interval mean {:.3f} sd {:.3f} max {:.2f} ms | pacing "
                 "wait avg {:.2f} ms, period {:.3f} ms | {} double steps", phist[0], phist[1], phist[2], phist[3], phist[4],
                 phist[5], phist[6], phist[7], pmean, std::sqrt(std::max(0.0, psq / g.present_intervals.size() - pmean * pmean)),
                 pmax, g.pace_wait_sum / g.present_intervals.size(), g.pace_period, g.double_steps);
    g.present_intervals.clear();
    g.pace_wait_sum = 0;
    g.double_steps = 0;
  }
  intervals.clear();
  swap_total = swap_max = 0;
}

// Test: with RenderDoc attached (renderdoccmd capture), CVAR=gpu_native_rdc_capture=true
// on the pipe captures the next whole frame: the native renderer's device Swap to
// Swap in native mode, the next presented frame (the Xenos path's) otherwise.
// (Windows only: the capture test runs against renderdoc.dll.)
#if GE_HAS_RENDERDOC && GE_NATIVE_D3D12
RENDERDOC_API_1_0_1* renderdoc_api() {
  static RENDERDOC_API_1_0_1* api = []() -> RENDERDOC_API_1_0_1* {
    HMODULE m = GetModuleHandleA("renderdoc.dll");
    if (!m) return nullptr;
    auto get = reinterpret_cast<pRENDERDOC_GetAPI>(GetProcAddress(m, "RENDERDOC_GetAPI"));
    RENDERDOC_API_1_0_1* a = nullptr;
    if (!get || get(eRENDERDOC_API_Version_1_0_1, reinterpret_cast<void**>(&a)) != 1) return nullptr;
    return a;
  }();
  return api;
}

void renderdoc_tick() {
  static bool capturing = false;
  static void* device = nullptr;
  RENDERDOC_API_1_0_1* api = renderdoc_api();
  if (!api) return;
  if (capturing) {
    const uint32_t ok = api->EndFrameCapture(device, nullptr);
    capturing = false;
    REXKRNL_INFO("GENATIVE RenderDoc capture {}", ok ? "written" : "FAILED");
  }
  if (!REXCVAR_GET(gpu_native_rdc_capture)) return;
  rex::cvar::SetFlagByName("gpu_native_rdc_capture", "false");
  api->MaskOverlayBits(0, 0);  // keep RenderDoc's overlay out of test screenshots
  device = NATIVE_ON() && g.device && !g_vulkan ? static_cast<void*>(static_cast<D3D12Device*>(g.device.get())->d3d) : nullptr;
  if (device) {
    api->StartFrameCapture(device, nullptr);
    capturing = true;
  } else {
    api->TriggerCapture();  // the Xenos path draws on its own thread: next present to present
  }
  REXKRNL_INFO("GENATIVE RenderDoc capture started ({})", device ? "native device, swap to swap" : "next presented frame");
}
#else
void renderdoc_tick() {}
#endif

// The game's per-frame copy of its graphics setting into the render flag (see
// ModeWarm): inverted while a hidden warm-up frame is drawn.
// Then what Graphics 1 or 2 stands for: that look, and maybe a pack over it.
extern "C" REX_FUNC(sub_82099708) {
  __imp__sub_82099708(ctx, base);
  if (NATIVE_ON() && g_mode_warm.left > 0) base[kRenderModeFlag] ^= 1;
  const int shown = base[kRenderModeFlag] ? 1 : 0;
  g_packs.shown = shown;
  base[kRenderModeFlag] = ge::texpack::Current()->slot[shown].classic ? 1 : 0;
}

extern "C" REX_FUNC(sub_821996F8) {
  static LARGE_INTEGER freq{}, last{};
  if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
  LARGE_INTEGER t0, t1;
  QueryPerformanceCounter(&t0);
  // No GPU plugin: nothing ever retires the game's GPU fences. Put the game's
  // own "GPU hung" mode on (device+10941 bit 2: it fakes its fences on the CPU
  // and stops kicking the ring; sub_821A2D50 / sub_8219CEA0) - harmless here,
  // since the native renderer takes the frame at the D3D calls. 0.9.6c stopped
  // setting it from the GPU-wait watchdog because under Xenos it froze the
  // picture; native mode has to set it itself or the game waits forever.
  if (NATIVE_ON() && ctx.r3.u32) gmem()[ctx.r3.u32 + 10941] |= 0x02;
  if (NATIVE_ON()) g.front_buffer = ctx.r4.u32;
  if (NATIVE_ON()) g_interp.swap_arrive_ms = now_ms();  // (Frame Smoothing: the game thread's work ends here)
  __imp__sub_821996F8(ctx, base);
  if (NATIVE_ON()) {
    present_frame();
    ModeWarm& w = g_mode_warm;
    const uint32_t stage = g32(0x82423E00u);
    if (stage != w.stage) {
      w.stage = stage;
      load_watch_report(stage);
      w.done = stage == kFrontEndStage || !REXCVAR_GET(gpu_native_warm_modes);
      w.left = 0;
    }
    if (w.left > 0) {
      --w.left;  // that frame was drawn in the other mode and not shown
    } else if (!w.done && g.draws >= kWarmMinDraws) {
      w.done = true;
      w.left = kWarmFrames;
      REXKRNL_INFO("GENATIVE stage {}: drawing {} hidden frames in the other graphics mode", stage, kWarmFrames);
    }
  }
  renderdoc_tick();
  QueryPerformanceCounter(&t1);
  const auto ms = [&](int64_t ticks) { return double(ticks) * 1000.0 / double(freq.QuadPart); };
  frame_stats(last.QuadPart ? ms(t0.QuadPart - last.QuadPart) : 0.0, ms(t1.QuadPart - t0.QuadPart));
  last = t0;
}
