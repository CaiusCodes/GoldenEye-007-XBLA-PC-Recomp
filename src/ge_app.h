
// ge - ReXGlue Recompiled Project
//
// This file is yours to edit. 'rexglue migrate' will NOT overwrite it.
// Customize your app by overriding virtual hooks from rex::ReXApp.

#pragma once

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/system.h>
#include <rex/rex_app.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xam/user_profile.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/presenter_graphics_system.h>
#include <rex/ui/window.h>
#include <rex/ui/windowed_app_context.h>

#include <cctype>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>

#include "ge_lan_diagnostics.h"
#include "ge_menu.h"
#include "ge_postfx.h"
#include "ge_native_shaders.h"
#include "ge_paths.h"
#include "ge_setup.h"

// Relaunch the current executable as a fresh process (implemented in
// ge_hooks.cpp, which owns the Win32 includes). Used by the ONLINE menu's
// "Save & Restart" so username/server/enable changes take effect on a clean
// boot -- they are read at startup (UserProfile ctor, online client start).
// Native renderer (src/ge_native_gpu.cpp): when on, no GPU plugin is loaded
// and the game is drawn by the native Plume backend instead of Xenos.
REXCVAR_DECLARE(bool, gpu_native);
REXCVAR_DECLARE(bool, gpu_native_presenter);
REXCVAR_DECLARE(std::string, gpu_native_api);
#if defined(__linux__)
REXCVAR_DECLARE(int32_t, gpu_native_old_intel);
#include "ge_gpu_detect.h"  // OldIntelGpu
#endif

namespace ge {
void LaunchSelfDetached(const char* arg = nullptr);
// Start a fresh copy of the game and end this one at once (settings saved first).
[[noreturn]] void RestartSelf(const char* arg = nullptr);
// End the game at once (its own Exit Game, the pause menu's Quit), logging `why`; skips the
// emulator teardown as the window's close button does (ge_hooks.cpp).
[[noreturn]] void ExitGame(const char* why);
// A crash's exception and place as the log's last line (a filter installed at
// start; ge_hooks.cpp). A normal close already ends with the SDK's "Window
// closing" / "Title terminated" lines.
void InstallCrashLog();
// The native renderer's Texture Filtering (anisotropic_override; ge_native_gpu.cpp).
void SetNativeAnisotropy(int value);
int NativeAnisotropy();
// Wine/Proton, and the native renderer's API this run (ge_native_gpu.cpp).
bool RunningUnderWine();
bool NativeUsesVulkan();
bool NativeRendererCanStart();  // false: no graphics API it needs starts here (gpu_native_api auto)
// The release launcher's path (empty in a dev build), and "Run Setup Again":
// open its setup window and end the game.
std::wstring LauncherPath();
void RunSetupAgain();
// Removes what an update left behind (the old launcher; ge_native_menu.cpp).
void CleanUpAfterUpdate();
// The renderer this run uses (changing it restarts; ge_native_menu.cpp).
void SetActiveRenderer(bool native);
bool NativeRendererActive();
// Render Scale: sets resolution_scale from ge_render_scale (ge_native_menu.cpp).
void ApplyRenderScale();
void ApplyRenderScaleToGpu();
void LogSessionHeader();
void ApplyUpscaling();
void SetUpscalingChangedHandler(std::function<void()> handler);
void ApplyDiagnostics();
// Windowed mode: resize the game window's client area (call on the UI thread).
void ResizeGameWindow(int w, int h);
// Native Display page: resize the window for a chosen resolution.
void SetWindowSizeHandler(std::function<void(int, int)> handler);
// Start the raw-mouse + cursor-capture thread at startup. Implemented in
// ge_hooks.cpp.
void InitMouseLook();
bool MigrateKeymap();  // ge_hooks.cpp: true when saved action keys were reset
bool MigrateCenterDot();  // ge_hooks.cpp: true when Centre Dot became the Crosshair setting
// Suppress mouse-look while the pause menu is open (cursor is needed for the
// menu, and motion shouldn't turn into look). Implemented in ge_hooks.cpp.
void SetMouselookSuppressed(bool suppressed);
// Lets the main menu's PC SETTINGS item (ge_open_pc_settings) open the menu.
void SetPcSettingsOpener(std::function<void()> opener);
// Show or hide the Windows pointer over the game (the watch pause menu shows it).
void SetPointerVisibleHandler(std::function<void(bool)> handler);
// Native PC settings pages (ge_native_menu.cpp): switch fullscreen, save the
// config, and save-and-restart for settings read at startup.
void SetNativeMenuCallbacks(std::function<void(bool)> fullscreen, std::function<void()> persist,
                            std::function<void()> restart);
void FinishSaving();  // waits for a save the menus asked for (ge_native_menu.cpp)
}


class GeApp : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<GeApp>(new GeApp(ctx, "ge",
        PPCImageConfig));
  }

  // GoldenEye boot defaults. Runs before the config file is loaded, so these
  // are just defaults -- ge.toml (written by the in-game menu) overrides them.
  void OnConfigurePaths(rex::PathConfig& paths) override {
    // The release keeps the game data in resources\assets (dev builds: beside
    // the exe). Retain an explicit --game_data_root override, but make Explorer
    // double-click launches work without requiring a command-line argument.
    const auto data_root = ge::DataRoot();
    if (paths.game_data_root.empty()) {
      const auto local_assets = data_root / "assets";
      if (std::filesystem::is_directory(local_assets)) {
        paths.game_data_root = local_assets;
      } else {
        // Say what to do instead of the SDK's "--game_data_root" message,
        // which names a command-line flag the player never typed.
        rex::ShowSimpleMessageBox(
            rex::SimpleMessageBoxType::Error,
            "GoldenEye 007's game data has not been imported yet.\n\n"
#if defined(_WIN32)
            "Open \"GoldenEye 007.exe\" in the main GoldenEye 007 folder and select "
            "your Xbox 360 GoldenEye 007 package.");
#else
            // No launcher outside Windows: tools/extract_stfs.py unpacks the package.
            "Extract your Xbox 360 GoldenEye 007 package with tools/extract_stfs.py and "
            "link it as \"assets\" next to the game (see the README).");
#endif
      }
    }
    // Portable install: saves, caches and settings live in the release folder
    // (resources\userdata), like the PD and Hexic ports, instead of in the
    // Windows user profile -- or in the folder the player chose in setup.
    const auto custom = ge::CustomUserDataRoot();
    std::error_code exists_ec;
    if (!custom.empty() && !std::filesystem::is_directory(custom, exists_ec)) {
      // A chosen saves folder that is gone (a drive not connected, say): never
      // start with empty saves in its place.
      rex::ShowSimpleMessageBox(
          rex::SimpleMessageBoxType::Error,
          "GoldenEye 007 can't find your saves and settings folder:\n\n" +
              std::string(reinterpret_cast<const char*>(custom.u8string().c_str())) +
              "\n\nConnect the drive it is on, or open \"GoldenEye 007.exe\" while holding Shift "
              "to choose another folder.");
      std::exit(1);
    }
    const auto user_data = ge::UserDataRoot();
    paths.user_data_root = user_data;
    paths.cache_root = user_data / "cache";
    paths.config_path = ge::ConfigPath();
    // NOTE: vsync is NOT forced here. Its SDK default is true (on: the presenter
    // waits for the display, no tearing), so the in-menu toggle persists: OFF
    // differs from default -> written to ge.toml. Forcing it here would re-assert
    // it every boot and the choice would never survive a restart (SaveConfig
    // only writes cvars that differ from their default).
    // SDK 0.9+: the Xenos GPU lives in a plugin DLL and is off unless named.
    rex::cvar::SetFlagByName("gpu_plugin", "xenos");
    // max_fps is no longer applied: the game always runs at its own 60 FPS.
    // Windowed mode opens at 720p; fullscreen uses the display's own size.
    rex::cvar::SetFlagByName("window_width", "1280");
    rex::cvar::SetFlagByName("window_height", "720");
    // NOTE: fullscreen is NOT forced here. Its default is set to true at the
    // framework level (window.cpp) instead. That makes "windowed" the
    // non-default value, so toggling to windowed actually saves to ge.toml --
    // SaveConfig only writes cvars that differ from their default. Forcing
    // fullscreen=true here would re-assert it every boot and the windowed
    // choice would never persist. The throttle is the same story: its default
    // lives in its REXCVAR_DEFINE and it is tuned live from the pause menu, so
    // it is never written here (writing default==default is a no-op anyway).
  }

  void OnConfigureFonts(ImFontAtlas* atlas) override { ge::AddOverlayFont(atlas); }

  // The setup window (ge_setup.h) comes before the game: the runtime and GPU
  // are only created once Play is pressed, so everything chosen there applies
  // to this start.
  std::optional<rex::PathConfig> OnFinalizePaths(
      const rex::PathConfig& defaults, std::function<void(rex::PathConfig)> resume) override {
    if (!ge::ShowSetupAtStart() || !imgui_drawer()) return defaults;
    ge::SetMouselookSuppressed(true);  // the pointer is needed here
    if (window()) window()->SetCursorVisibility(rex::ui::Window::CursorVisibility::kVisible);
    GeSetupDialog::Callbacks cb;
    cb.persist_config = [this] { PersistConfig(); };
    cb.resize_window = [this](int w, int h) {
      app_context().CallInUIThreadDeferred([w, h] { ge::ResizeGameWindow(w, h); });
    };
    cb.play = [this, defaults, resume] {
      app_context().CallInUIThreadDeferred([this, defaults, resume] {
        if (window()) window()->SetCursorVisibility(rex::ui::Window::CursorVisibility::kHidden);
        ge::SetMouselookSuppressed(false);
        // The Render Scale was applied before this window (OnCreateDialogs);
        // the emulated GPU starts with resume, so a scale chosen here counts now.
        ge::ApplyRenderScale();
        ge::ApplyRenderScaleToGpu();
        resume(defaults);
      });
    };
    cb.quit = [this] { app_context().CallInUIThreadDeferred([this] { app_context().QuitFromUIThread(); }); };
    new GeSetupDialog(imgui_drawer(), std::move(cb));  // deletes itself on close
    return std::nullopt;
  }

  // Render Scale (ge_render_scale): picks the scale once the config is loaded;
  // OnCreateDialogs hands it to the GPU plugin before the emulated GPU starts.
  void OnPreSetup(rex::RuntimeConfig& config) override {
    ge::InstallCrashLog();
    ge::CleanUpAfterUpdate();
    // ge.toml could not be read in full (a hand edit gone wrong, a damaged
    // file): say so, and save what was read so the next start is clean.
    if (const std::string problem = rex::cvar::ConfigProblem(); !problem.empty()) {
      rex::ShowSimpleMessageBox(rex::SimpleMessageBoxType::Warning, problem);
      PersistConfig();
    }
    ge::StartLanDiagnostics();  // [lan-check] lines: networks + firewall rules
    // Online Server Play is gone (#22): its relay server was never published,
    // and with it on LAN matches could not be found. Forced off here, after
    // ge.toml is loaded, so a copy that had it on gets LAN back; off is the
    // default, so the next save drops it from ge.toml.
    rex::cvar::SetFlagByName("ge_online_enable", "false");
    // gpu_native (the default): run detached ("bring your own renderer") - no GPU
    // plugin, the native backend (src/ge_native_gpu.cpp) draws the guest; false
    // loads the classic Xenos plugin.
    // With gpu_native_presenter the SDK's presenter-only graphics system shows
    // its frames, so the ImGui overlays, PC menu and FSR work as with Xenos.
    // Without Microsoft's shader compiler (dxcompiler.dll beside the exe) the
    // native renderer could not translate the game's shaders: classic this run.
    // Set like a command line option: SaveConfig keeps the player's own setting, so
    // the next start tries the native renderer again.
    const auto classic_this_run = [] { rex::cvar::SetFlagFromCommandLine("gpu_native", "false"); };
    if (REXCVAR_GET(gpu_native)) {
#if defined(_WIN32)
      if (HMODULE dxc = LoadLibraryW(L"dxcompiler.dll")) {
        FreeLibrary(dxc);
      } else {
        REXLOG_WARN("dxcompiler.dll not found: using the classic renderer this run");
        classic_this_run();
      }
      // Neither Direct3D 12 nor Vulkan can start (ge_native_gpu.cpp
      // chosen_native_api): classic this run, before the presenter is made.
      if (REXCVAR_GET(gpu_native) && !ge::NativeRendererCanStart())
        classic_this_run();
#elif defined(__linux__)
      // Linux: the native renderer on Vulkan, with libdxcompiler.so beside the
      // game (SPIR-V needs no dxil). Without it: classic this run.
      std::error_code dxc_ec;
      if (!std::filesystem::exists(rex::filesystem::GetExecutableFolder() / "libdxcompiler.so", dxc_ec)) {
        REXLOG_WARN("libdxcompiler.so not found beside the game: using the classic renderer this run");
        classic_this_run();
      } else if (const int old_intel = REXCVAR_GET(gpu_native_old_intel);
                 old_intel == 2 || (old_intel == 0 && ge::OldIntelGpu())) {
        // The native renderer hangs on a black screen there (ge_gpu_detect.h).
        REXLOG_WARN("Intel graphics from before Skylake ({}): the native renderer hangs on its driver, using the "
                    "classic renderer this run (gpu_native_old_intel = 1 tries the native one)",
                    ge::DetectGpuForScale().name);
        classic_this_run();
      }
#else
      // No native renderer on macOS yet: the classic Xenos renderer (Vulkan on MoltenVK).
      classic_this_run();
#endif
    }
    ge::SetActiveRenderer(REXCVAR_GET(gpu_native));
    if (REXCVAR_GET(gpu_native)) {
      config.gpu_plugin.clear();
      // Settings the Xenos plugin owns but the presenter and this game read by
      // name; this run doesn't load the plugin, so register them here (ge.toml
      // and command-line values waiting for them apply now). Without vsync the
      // presenter tore every frame and the Display page's V-Sync row could not
      // change; without vblank_timing_log performance_diagnostics logged
      // nothing about presents.
      static bool native_vsync = true, native_timing_log = false;
      auto register_bool = [](const char* name, const char* category, const char* description,
                              bool* value) {
        rex::cvar::FlagEntry flag;
        flag.name = name;
        flag.type = rex::cvar::FlagType::Boolean;
        flag.category = category;
        flag.description = description;
        flag.default_value = *value ? "true" : "false";
        flag.setter = [value](std::string_view v) {
          if (v == "true" || v == "1") *value = true;
          else if (v == "false" || v == "0") *value = false;
          else return false;
          return true;
        };
        flag.getter = [value] { return std::string(*value ? "true" : "false"); };
        rex::cvar::RegisterFlag(std::move(flag));
      };
      register_bool("vsync", "GPU", "Enable vertical sync", &native_vsync);
      register_bool("vblank_timing_log", "Transient", "Log frame and present timing",
                    &native_timing_log);
      // Texture Filtering (anisotropic_override, -1 = the game's own, 0 off,
      // n = 2^(n-1)x): the renderer reads it live (ge_native_gpu.cpp).
      {
        rex::cvar::FlagEntry flag;
        flag.name = "anisotropic_override";
        flag.type = rex::cvar::FlagType::Int32;
        flag.category = "GPU";
        flag.description = "Texture filtering: -1 the game's own, 0 off, 3 4x, 4 8x, 5 16x";
        flag.default_value = "3";
        flag.setter = [](std::string_view v) {
          const std::string s(v);
          char* end = nullptr;
          const long n = std::strtol(s.c_str(), &end, 10);
          if (s.empty() || *end != '\0' || n < -1 || n > 5) return false;
          ge::SetNativeAnisotropy(static_cast<int>(n));
          return true;
        };
        flag.getter = [] { return std::to_string(ge::NativeAnisotropy()); };
        rex::cvar::RegisterFlag(std::move(flag));
      }
      // Vulkan: SPIR-V shaders and the SDK's Vulkan presenter (ge_native_vk_out.cpp).
      const bool vulkan = ge::NativeUsesVulkan();  // "vulkan", or "auto" under Wine/Proton
      ge::native_shaders::SetSpirv(vulkan);
      using PresenterApi = rex::ui::PresenterGraphicsSystem::Api;
      const PresenterApi api = vulkan ? PresenterApi::kVulkan : PresenterApi::kD3D12;
      if (REXCVAR_GET(gpu_native_presenter) && rex::ui::PresenterGraphicsSystem::IsAvailable(api))
        config.graphics = std::make_unique<rex::ui::PresenterGraphicsSystem>(api);
    }
    // The game counts its simulation steps in timebase ticks at the Xbox 360's
    // 49.875 MHz. At the SDK's 50 MHz it stepped 0.25% faster than the 60 Hz
    // vblank, so every ~6.8 s one frame advanced two steps: a visible jump.
    rex::cvar::SetFlagByName("guest_timebase_hz", "49875000");
    ge::ApplyRenderScale();
    ge::ApplyUpscaling();  // present_effect, read when the presenter starts
  }

  // Register the ESC pause-menu keybind and create the always-on Post-FX
  // filter overlay once the ImGui drawer exists.
  void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {
    // The GPU plugin (and its resolution_scale cvar) is loaded by now and the
    // emulated GPU is not created yet: apply the Render Scale chosen above.
    ge::ApplyRenderScaleToGpu();
    ge::ApplyDiagnostics();
    ge::LogSessionHeader();
    // Window/taskbar title shown while running. Overrides the SDK default
    // ("ge <build stamp>"); the internal app name stays "ge" so ge.toml and the
    // user data dir are unchanged.
    if (window()) window()->SetTitle("GoldenEye 007");
    // The PC menu opens from the main menu's PC SETTINGS item. Esc is the
    // game's Start button now, so here it only closes the PC menu.
    rex::ui::RegisterBind("bind_pause_menu", "Escape", "Close PC menu", [this] {
      if (menu_) menu_->RequestClose();
    });
    ge::SetPcSettingsOpener([this] {
      app_context().CallInUIThreadDeferred([this] {
        if (!menu_) TogglePauseMenu();
      });
    });
    // Upscaling changed on the Graphics page: the presenter re-reads its effect.
    ge::SetUpscalingChangedHandler([this] {
      app_context().CallInUIThreadDeferred([this] {
        auto* gs = runtime() ? runtime()->graphics_system() : nullptr;
        if (auto* presenter = gs ? gs->presenter() : nullptr)
          presenter->ReloadGuestOutputPaintConfigFromCVarsFromUIThread();
      });
    });
    ge::SetWindowSizeHandler([this](int w, int h) {
      app_context().CallInUIThreadDeferred([w, h] { ge::ResizeGameWindow(w, h); });
    });
    ge::SetPointerVisibleHandler([this](bool visible) {
      app_context().CallInUIThreadDeferred([this, visible] {
        if (window() && !menu_)
          window()->SetCursorVisibility(visible ? rex::ui::Window::CursorVisibility::kVisible
                                                : rex::ui::Window::CursorVisibility::kHidden);
      });
    });
    ge::SetNativeMenuCallbacks(
        [this](bool fs) {
          app_context().CallInUIThreadDeferred([this, fs] {
            if (window()) window()->SetFullscreen(fs);
            if (!fs) {
              // Back to windowed: use the Resolution chosen on the Display page.
              const int w = std::atoi(rex::cvar::GetFlagByName("ge_window_width").c_str());
              const int h = std::atoi(rex::cvar::GetFlagByName("ge_window_height").c_str());
              app_context().CallInUIThreadDeferred([w, h] { ge::ResizeGameWindow(w, h); });
            }
          });
        },
        [this] { PersistConfig(); },
        [this] {
          app_context().CallInUIThreadDeferred([this] {
            PersistConfig();
            ge::RestartSelf();
          });
        });
    // The game draws its own crosshair cursor in menus, so the Windows pointer
    // stays hidden except while the PC menu is open.
    if (window()) window()->SetCursorVisibility(rex::ui::Window::CursorVisibility::kHidden);
    if (ge::MigrateKeymap()) PersistConfig();
    if (ge::MigrateCenterDot()) PersistConfig();
    // Windowed size chosen on the Display page. The SDK's own
    // window_width/height stay 1280x720: it also uses them as the guest video
    // mode, which must not change.
    {
      const int w = std::atoi(rex::cvar::GetFlagByName("ge_window_width").c_str());
      const int h = std::atoi(rex::cvar::GetFlagByName("ge_window_height").c_str());
      // At 1280x720 too: the SDK opens the window in desktop units, more pixels
      // than that on a scaled display (150%: 1920x1080). ResizeGameWindow makes it
      // pixels and leaves a window of the right size alone.
      if (window() && !window()->IsFullscreen())
        app_context().CallInUIThreadDeferred([w, h] { ge::ResizeGameWindow(w, h); });
    }  // older saved action keys -> new layout
    ge::InitMouseLook();  // start raw-mouse capture/look thread
    backdrop_bars_ = std::make_unique<ge::BackdropBars>(drawer);  // under the filter
    postfx_ = std::make_unique<ge::PostFxOverlay>(drawer);
    // Username/server are set in the ONLINE pause-menu tab now -- no first-boot
    // prompt. They apply on the Save & Restart the ONLINE tab triggers.
  }

  // The game's own Exit Game (main menu) ended its main thread. Without this the SDK quits the
  // app normally and runs the whole emulator teardown, which ended in a heap-corruption crash
  // (0xc0000374) every time; end the process here instead, as the window's close button does.
  void OnGuestThreadExit(rex::system::XThread* thread) override {
    (void)thread;
    ge::ExitGame("closing (Exit Game)");
  }

  // The close button ends the process: settings changed just before it are written first.
  bool OnWindowCloseRequested() override {
    ge::FinishSaving();
    return true;
  }

  // Tear down the menu, overlay and keybind before the drawer is destroyed.
  void OnShutdown() override {
    rex::ui::UnregisterBind("bind_pause_menu");
    if (menu_) {
      // Direct delete (not Close()) so we don't re-enter pause bookkeeping
      // during shutdown; removes itself from the drawer in its destructor.
      delete menu_;
      menu_ = nullptr;
    }
    postfx_.reset();
    backdrop_bars_.reset();
  }

 private:
  void PersistConfig() {
    rex::cvar::SaveConfig(ge::ConfigPath());
  }

  // ESC handler: open or close the menu. The game keeps running underneath.
  void TogglePauseMenu() {
    if (menu_) {
      menu_->RequestClose();  // on_closed clears menu_
      return;
    }
    GeMenuDialog::Callbacks cb;
    cb.on_closed = [this] {
      menu_ = nullptr;
      ge::SetMouselookSuppressed(false);  // re-enable mouse-look on menu close
      app_context().CallInUIThreadDeferred([this] {
        if (window()) window()->SetCursorVisibility(rex::ui::Window::CursorVisibility::kHidden);
      });
    };
    cb.on_quit = [] {
      // As the window's close button: no emulator teardown (it crashed at the end, 0xc0000374).
      ge::ExitGame("closing (pause menu Quit)");
    };
    cb.get_fullscreen = [this] { return window() && window()->IsFullscreen(); };
    cb.request_fullscreen = [this](bool v) {
      // Persist the choice: update the cvar (so SaveConfig writes it) and flush
      // ge.toml now. Without this the window changes but reverts next boot.
      rex::cvar::SetFlagByName("fullscreen", v ? "true" : "false");
      PersistConfig();
      // Defer off the paint thread: applying a window/surface change from inside
      // the ImGui draw (which runs during the presenter's paint) tears down the
      // surface being painted and crashes. Running it from the UI loop between
      // frames is the same safe path as a normal window resize.
      app_context().CallInUIThreadDeferred([this, v] {
        if (window()) window()->SetFullscreen(v);
      });
    };
    cb.persist_config = [this] { PersistConfig(); };
    cb.request_restart = [this] {
      // ONLINE tab "Save & Restart": the menu has already persisted the cvars;
      // launch a fresh process (which reads the new ge.toml at boot) then tear
      // this one down. Deferred to the UI thread -- never quit/relaunch from
      // inside the paint (same reason as request_fullscreen).
      app_context().CallInUIThreadDeferred([this] {
        PersistConfig();
        ge::RestartSelf();
      });
    };
    ge::SetMouselookSuppressed(true);  // freeze mouse-look while the menu is up
    if (window()) window()->SetCursorVisibility(rex::ui::Window::CursorVisibility::kVisible);
    menu_ = new GeMenuDialog(imgui_drawer(), std::move(cb));
  }

  GeMenuDialog* menu_ = nullptr;  // non-owning; self-deletes via the drawer
  std::unique_ptr<ge::BackdropBars> backdrop_bars_;  // menu desk picture in side bars
  std::unique_ptr<ge::PostFxOverlay> postfx_;       // always-on filter layer
};
