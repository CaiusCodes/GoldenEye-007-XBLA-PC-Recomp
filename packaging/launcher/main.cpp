// GoldenEye 007 XBLA PC Recomp - launcher entry point.
//
//   GoldenEye 007.exe                 start the game; shows setup first when the
//                                     game data has not been imported (or a
//                                     needed file is missing)
//   GoldenEye 007.exe --setup         open the setup window (as does holding
//                                     Shift while opening it, or the game's
//                                     Video Settings > Run Setup Again)
//   GoldenEye 007.exe --update        the update window (the game's Online
//                                     Settings > Check for Updates > Update Now):
//                                     installs the latest release's program files
//
// GE_UPDATE_API (environment, for testing) points --update and the game's
// check at another releases URL (https, or http on 127.0.0.1).
//
// For automated tests (no window):
//   --setup --unattended [--package <file or folder>] [--extras fullscreen,shortcut,complete,lan]
//           [--shortcut-folder <dir>] [--saves-folder <dir>]
//   (--saves-folder: saves and settings in that folder instead of resources\userdata)
//   Exit code 0 imported, 1 failed, 2 several packages found (pass --package), 3 none found.
//   (lan: the Windows Firewall rule for LAN play; Windows asks for permission)
//
// RecompLauncher's setup step (recomplauncher.json "prepare"; no window):
//   --prepare [--package=<file or folder>]
//   Imports the game data like --setup --unattended, printing "progress <0..1> <text>"
//   lines on stdout. Already imported: prints "progress 1 Already built" and needs no
//   package (RecompLauncher runs the step again after every release). A wrong package:
//   "wrong-input game <reason>". Exit code 0 ready, 1 failed, 3 no package given.
//
//   GoldenEye 007.exe --firewall on|off   (run elevated by setup's "Allow LAN play"):
//                                     adds or removes this folder's firewall rule, no window
//
// Any other arguments are passed on to the game.
//
// A GUI-subsystem program, so starting it never flashes a console.
#include "launcher.h"

#include <objbase.h>
#include <shellapi.h>

#define GE_WIDEN2(x) L##x
#define GE_WIDEN(x) GE_WIDEN2(x)
#define GE_STRINGIZE2(x) #x
#define GE_STRINGIZE(x) GE_STRINGIZE2(x)

namespace ge {
const wchar_t* const kVersion = GE_WIDEN(GE_STRINGIZE(GE_VERSION));
}

namespace {

using namespace ge;

int RunUnattended(Paths& p, const SetupOptions& options, const std::wstring& extras, const fs::path& saves_folder) {
  Log(L"Unattended setup");
  std::vector<Source> found;
  std::wstring why;
  if (!options.package.empty()) {
    found = SourcesIn(options.package, &why);
  } else {
    found = DetectSources(p);
    why = L"no package found";
  }
  if (found.size() != 1) {
    Log(L"Unattended: " + (found.empty() ? why : std::to_wstring(found.size()) + L" candidates, pass --package"));
    return found.empty() ? 3 : 2;
  }
  if (UserDataMissing(p) && saves_folder.empty()) {
    Log(L"Unattended: the saves folder is missing: " + p.userdata.wstring() + L" (pass --saves-folder)");
    return 1;
  }
  std::atomic<bool> cancel{false};
  const fs::path saves_from = found[0].kind == SourceKind::PreviousInstall ? found[0].path : FindPreviousInstall(p);
  ImportResult result = Import(p, found[0], saves_from, cancel, nullptr);
  if (!result.ok) return 1;
  if (!result.warning.empty()) Log(L"Unattended: " + result.warning);
  // The saves folder first, so the extras (fullscreen, 100%) are written there.
  if (!saves_folder.empty()) {
    std::wstring message;
    const bool ok = SetUserDataLocation(p, saves_folder, nullptr, &message);
    Log(L"Unattended: " + message);
    if (!ok) return 1;
  }
  Extras want;
  want.fullscreen = extras.find(L"fullscreen") != std::wstring::npos;
  want.shortcut = extras.find(L"shortcut") != std::wstring::npos;
  want.complete = extras.find(L"complete") != std::wstring::npos;
  want.lan = extras.find(L"lan") != std::wstring::npos;
  // As on a first setup: unticked extras change nothing; never replace a shortcut that is not ours.
  const std::wstring note = ApplyExtras(p, want, Extras{}, options.shortcut_folder, nullptr);
  if (!note.empty()) Log(L"Unattended: " + note);
  return 0;
}

// A line on stdout (UTF-8) for RecompLauncher, which reads the step's output
// through a pipe. This is a GUI-subsystem program, so with no pipe there is
// nowhere to write and the line only goes to the log.
void Print(const std::wstring& line) {
  Log(L"prepare: " + line);
  HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (!out || out == INVALID_HANDLE_VALUE) return;
  const std::string text = Narrow(line) + "\n";
  DWORD written = 0;
  WriteFile(out, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

// "IMPORTING YOUR GAME DATA" -> "Importing your game data".
std::wstring Sentence(const std::wstring& caps) {
  std::wstring s = caps;
  for (size_t i = 1; i < s.size(); ++i) s[i] = static_cast<wchar_t>(towlower(s[i]));
  return s;
}

// --prepare: RecompLauncher's setup step (see the top of this file).
int RunPrepare(Paths& p, const fs::path& package) {
  Log(L"RecompLauncher setup step");
  RecoverInterruptedSwap(p);
  std::wstring missing;
  if (IsInstalled(p, &missing)) {
    // Imported before (the game data stays through updates): nothing to do.
    if (GetFileAttributesW(p.config.c_str()) == INVALID_FILE_ATTRIBUTES) EnsureSettings(p);
    Print(L"progress 1 Already built");
    return 0;
  }
  if (package.empty()) {
    Print(L"Choose your GoldenEye 007 Xbox Live Arcade package (the file named "
          L"30BA92710985645EF623D4A6BA9E8EFFAEC62617, or the folder you extracted it to) and set up again.");
    return 3;
  }
  std::wstring why;
  const std::vector<Source> found = SourcesIn(package, &why);
  if (found.size() != 1) {
    Print(L"wrong-input game " +
          (found.empty() ? why : L"That folder holds more than one GoldenEye 007 package. Choose the package file itself."));
    return 1;
  }
  Print(L"progress 0 Checking your package");
  std::atomic<bool> cancel{false};
  int last_percent = -1;
  const ImportResult result =
      Import(p, found[0], {}, cancel, [&](int percent, const std::wstring& phase, const std::wstring& detail) {
        if (percent == last_percent) return;
        last_percent = percent;
        wchar_t fraction[16];
        swprintf(fraction, 16, L"%.2f", percent / 100.0);
        Print(L"progress " + std::wstring(fraction) + L" " + Sentence(phase) + (detail.empty() ? L"" : L": " + detail));
      });
  if (!result.ok) {
    Print((result.bad_source ? L"wrong-input game " : L"") + result.message);
    return 1;
  }
  EnsureSettings(p);
  Print(L"progress 1 Game data imported");
  return 0;
}

// Setup (window, unattended or --prepare) runs once at a time per folder.
std::wstring SetupMutexName(const Paths& p) {
  std::wstring name = L"Local\\GoldenEye007Setup-";
  for (wchar_t c : p.root.wstring()) name += (c == L'\\' || c == L':') ? L'_' : static_cast<wchar_t>(towlower(c));
  if (name.size() > 250) name.resize(250);
  return name;
}

// RecompLauncher sets RECOMPLAUNCHER=1 for the game and its setup step: it
// installs every release itself, so this copy must never update itself then.
bool UnderRecompLauncher() {
  wchar_t value[8] = {};
  const DWORD n = GetEnvironmentVariableW(L"RECOMPLAUNCHER", value, 8);
  return n == 1 && value[0] == L'1';
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  bool setup = false, unattended = false, update = false, prepare = false;
  int firewall = -1;  // --firewall on (1) / off (0)
  std::wstring extras;
  fs::path saves_folder;
  SetupOptions options;
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    if (arg == L"--setup") {
      setup = true;
    } else if (arg == L"--update") {
      update = true;
    } else if (arg == L"--prepare") {
      prepare = true;
    } else if (arg.rfind(L"--package=", 0) == 0) {
      options.package = arg.substr(10);
    } else if (arg == L"--firewall" && i + 1 < argc) {
      firewall = std::wstring(argv[++i]) == L"on" ? 1 : 0;
    } else if (arg == L"--unattended") {
      unattended = true;
    } else if (arg == L"--package" && i + 1 < argc) {
      options.package = argv[++i];
    } else if (arg == L"--extras" && i + 1 < argc) {
      extras = argv[++i];
    } else if (arg == L"--saves-folder" && i + 1 < argc) {
      saves_folder = argv[++i];
    } else if (arg == L"--shortcut-folder" && i + 1 < argc) {
      options.shortcut_folder = argv[++i];
    } else {
      options.game_args += (options.game_args.empty() ? L"" : L" ") + Quote(arg);
    }
  }
  if (argv) LocalFree(argv);
  // Holding Shift while opening the launcher (or its shortcut) opens setup,
  // so players can re-run it without the command line, even when the game
  // itself won't start.
  if (GetAsyncKeyState(VK_SHIFT) & 0x8000) setup = true;

  Paths p = MakePaths();
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

  // The elevated helper for setup's "Allow LAN play": change the rule and go.
  if (firewall >= 0) {
    LogTo(p.logs);
    const int code = RunFirewallHelper(p, firewall == 1);
    CoUninitialize();
    return code;
  }

  // What an update cut off half-way (or the old launcher exe it could not
  // delete while running) left behind is put back or cleared first: a cheap
  // look at the program folders only.
  RecoverInterruptedUpdate(p);
  // --update: the latest release replaces the program files. One window at a time.
  // Never under RecompLauncher, which installs every release itself.
  if (update && UnderRecompLauncher()) {
    MessageBoxW(nullptr, L"RecompLauncher keeps GoldenEye 007 up to date. Check for updates there.", L"GoldenEye 007",
                MB_OK | MB_ICONINFORMATION);
    CoUninitialize();
    return 1;
  }
  if (update) {
    HANDLE update_mutex = CreateMutexW(nullptr, TRUE, L"Local\\GoldenEye007Update");
    if (update_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
      if (HWND other = FindWindowW(L"GoldenEye007Update", nullptr)) {
        ShowWindow(other, SW_RESTORE);
        SetForegroundWindow(other);
      }
      CloseHandle(update_mutex);
      CoUninitialize();
      return 0;
    }
    LogTo(p.logs);
    const int code = RunUpdateWindow(instance, p);
    if (update_mutex) {
      ReleaseMutex(update_mutex);
      CloseHandle(update_mutex);
    }
    CoUninitialize();
    return code;
  }

  // RecompLauncher's setup step: no window, one at a time per folder like setup.
  if (prepare) {
    LogTo(p.logs);
    HANDLE prepare_mutex = CreateMutexW(nullptr, TRUE, SetupMutexName(p).c_str());
    int code;
    if (prepare_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
      Print(L"GoldenEye 007's setup is already open for this folder. Close it, then set up again.");
      code = 1;
    } else {
      code = RunPrepare(p, options.package);
      if (prepare_mutex) ReleaseMutex(prepare_mutex);
    }
    if (prepare_mutex) CloseHandle(prepare_mutex);
    CoUninitialize();
    return code;
  }

  // The normal case: everything is in place, so start the game at once.
  std::wstring missing;
  bool installed = IsInstalled(p, &missing);
  if (!installed) {
    RecoverInterruptedSwap(p);
    installed = IsInstalled(p, &missing);
  }
  if (installed && !setup && options.package.empty() && p.custom_userdata &&
      GetFileAttributesW(p.userdata.c_str()) == INVALID_FILE_ATTRIBUTES) {
    // A saves folder chosen in setup that is gone (a drive not connected):
    // never start the game with empty saves in its place.
    LogTo(p.logs);
    Log(L"The saves folder is missing: " + p.userdata.wstring());
    const std::wstring text = L"GoldenEye 007 can't find your saves and settings folder:\n\n" + p.userdata.wstring() +
                              L"\n\nConnect the drive it is on and try again, or press OK to open setup "
                              L"and choose another folder.";
    if (MessageBoxW(nullptr, text.c_str(), L"GoldenEye 007", MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
      CoUninitialize();
      return 1;
    }
    setup = true;
  }
  if (installed && !setup && options.package.empty()) {
    if (GetFileAttributesW(p.config.c_str()) == INVALID_FILE_ATTRIBUTES) {
      LogTo(p.logs);
      EnsureSettings(p);
    }
    RepairShortcut(p, options.shortcut_folder);
    std::wstring error;
    int code = 0;
    if (!LaunchGame(p, options.game_args, &error)) {
      LogTo(p.logs);
      Log(L"FAILED to start the game: " + error);
      MessageBoxW(nullptr, error.c_str(), L"GoldenEye 007", MB_OK | MB_ICONERROR);
      code = 1;
    }
    CoUninitialize();
    return code;
  }

  // Setup. One window per folder: a second launch brings the first to the front.
  HANDLE mutex = CreateMutexW(nullptr, TRUE, SetupMutexName(p).c_str());
  if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
    if (HWND other = FindWindowW(L"GoldenEye007Setup", nullptr)) {
      ShowWindow(other, SW_RESTORE);
      SetForegroundWindow(other);
    }
    CloseHandle(mutex);
    CoUninitialize();
    return 0;
  }

  LogTo(p.logs);
  options.forced = installed;
  options.reason = installed ? L"--setup" : L"missing " + missing;
  const int code = unattended ? RunUnattended(p, options, extras, saves_folder) : RunSetupWindow(instance, p, options);
  if (mutex) {
    ReleaseMutex(mutex);
    CloseHandle(mutex);
  }
  CoUninitialize();
  return code;
}
