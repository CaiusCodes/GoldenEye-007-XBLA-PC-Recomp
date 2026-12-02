// GoldenEye 007 XBLA PC Recomp - setup on Linux, entry point.
//
// "GoldenEye 007.sh" (the release root) runs this program with its own
// arguments when no game data has been imported yet, or with --setup:
//
//   GoldenEye 007 Setup [--setup] [--package <file or folder>]
//       the setup window; Play starts the game in place of this program
//
// For a terminal and for automated tests (no window, the game is not started):
//   --unattended [--package <file or folder>] [--extras fullscreen,shortcut,complete]
//                [--shortcut-folder <dir>]
//   Exit code 0 imported, 1 failed, 2 several packages found (pass --package), 3 none found.
//
// Any other arguments are passed on to the game.
#include "setup.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cstdio>

namespace ge {
const char* const kVersion = GE_VERSION;
}

namespace {

using namespace ge;

int RunUnattended(const Paths& p, const SetupOptions& options, const std::string& extras) {
  Log("Unattended setup");
  std::vector<Source> found;
  std::string why;
  if (!options.package.empty()) {
    found = SourcesIn(options.package, &why);
  } else {
    found = DetectSources(p);
    why = "no package found";
  }
  if (found.size() != 1) {
    const std::string text = found.empty() ? why : std::to_string(found.size()) + " candidates, pass --package";
    Log("Unattended: " + text);
    fprintf(stderr, "GoldenEye 007 Setup: %s\n", text.c_str());
    for (const Source& s : found) fprintf(stderr, "  %s\n", Describe(s).c_str());
    return found.empty() ? 3 : 2;
  }
  printf("Importing from %s\n", Describe(found[0]).c_str());
  std::atomic<bool> cancel{false};
  const fs::path saves_from = found[0].kind == SourceKind::PreviousInstall ? found[0].path : FindPreviousInstall(p);
  std::string shown;
  const ImportResult result =
      Import(p, found[0], saves_from, cancel, [&](int percent, const std::string& phase, const std::string&) {
        if (phase == shown) return;
        shown = phase;
        printf("%3d%%  %s\n", percent, phase.c_str());
        fflush(stdout);
      });
  if (!result.ok) {
    fprintf(stderr, "GoldenEye 007 Setup: %s\n", result.message.c_str());
    return 1;
  }
  if (!result.migrated.empty()) printf("%s\n", result.migrated.c_str());
  Extras want;
  want.fullscreen = extras.find("fullscreen") != std::string::npos;
  want.shortcut = extras.find("shortcut") != std::string::npos;
  want.complete = extras.find("complete") != std::string::npos;
  // As on a first setup: unticked extras change nothing; never replace a menu entry that is not ours.
  const std::string note = ApplyExtras(p, want, Extras{}, options.shortcut_folder, nullptr);
  if (!note.empty()) {
    Log("Unattended: " + note);
    printf("%s\n", note.c_str());
  }
  return 0;
}

// One setup per folder: a lock on the resources folder itself, held as long
// as this process runs (and not handed on to the game).
bool TakeSetupLock(const Paths& p) {
  const int fd = open(p.resources.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  return fd < 0 || flock(fd, LOCK_EX | LOCK_NB) == 0;
}

}  // namespace

int main(int argc, char** argv) {
  bool unattended = false;
  std::string extras;
  SetupOptions options;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--setup") {
      // What this program is for; the script passes its arguments on as they are.
    } else if (arg == "--unattended") {
      unattended = true;
    } else if (arg == "--package" && i + 1 < argc) {
      options.package = argv[++i];
    } else if (arg == "--extras" && i + 1 < argc) {
      extras = argv[++i];
    } else if (arg == "--shortcut-folder" && i + 1 < argc) {
      options.shortcut_folder = argv[++i];
    } else {
      options.game_args.push_back(arg);
    }
  }

  const Paths p = MakePaths();
  if (!p.release) {
    fprintf(stderr, "GoldenEye 007 Setup belongs in resources/runtime of a GoldenEye 007 folder, where "
                    "\"GoldenEye 007.sh\" starts it.\n");
    return 1;
  }
  if (!TakeSetupLock(p)) {
    fprintf(stderr, "GoldenEye 007 Setup is already open for this folder.\n");
    return 0;
  }
  LogTo(p.logs);
  std::string missing;
  bool installed = IsInstalled(p, &missing);
  if (!installed) {
    RecoverInterruptedSwap(p);
    installed = IsInstalled(p, &missing);
  }
  options.reason = installed ? "--setup" : "missing " + missing;
  RepairShortcut(p, options.shortcut_folder);
  if (unattended) return RunUnattended(p, options, extras);

  const SetupEnd end = RunSetupWindow(p, options);
  if (end == SetupEnd::NoWindow) {
    fprintf(stderr,
            "GoldenEye 007 Setup could not open its window. To import from a terminal:\n"
            "  \"%s\" --setup --unattended --package <your package>\n",
            p.script.c_str());
    return 1;
  }
  if (end == SetupEnd::Closed) return 0;
  std::string error;
  LaunchGame(p, options.game_args, &error);
  Log("FAILED to start the game: " + error);
  fprintf(stderr, "%s\n", error.c_str());
  return 1;
}
