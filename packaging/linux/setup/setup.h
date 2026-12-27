// GoldenEye 007 XBLA PC Recomp - setup on Linux ("GoldenEye 007 Setup" in resources/runtime).
//
// What the Windows launcher (packaging/launcher) does before the first start:
// "GoldenEye 007.sh" in the release root runs this program when no game data
// has been imported yet, or with --setup. It imports the player's own Xbox 360
// package into resources/assets with the same checks and the same result as
// on Windows, applies the optional extras and starts the game.
//
// Release folder (the layout of the Windows release):
//   GoldenEye 007.sh      starts the game, or this program first
//   README.txt, licenses/
//   resources/
//     runtime/            the game, this program, logs/
//     assets/             imported once from the player's own Xbox 360 package
//     userdata/           saves, caches and ge.toml (settings), unless
//                         userdata-location.txt names another folder
//
// Everything is found relative to this program, so the folder can be moved.
//
// core.cpp follows packaging/launcher/core.cpp function by function, with
// UTF-8 text in std::string; what is Windows only there (the firewall rule,
// the update, choosing the saves folder) has no counterpart here.
//
// This program is compiled together with packaging/launcher/stfs.cpp
// (GPL-3.0-only), so as a whole it is distributed under the GPL-3.0, as the
// Windows launcher is. The game is a separate program and is not.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace ge {

struct Paths {
  fs::path root;       // the release folder
  fs::path script;     // root/GoldenEye 007.sh
  fs::path resources;  // root/resources
  fs::path runtime;    // resources/runtime (this program is in it)
  fs::path game_exe;   // runtime/GoldenEye 007
  fs::path assets;     // resources/assets
  fs::path userdata;   // resources/userdata, or the folder userdata-location.txt names
  fs::path config;     // userdata/ge.toml
  fs::path logs;       // runtime/logs (the game's own logs go there too)
  fs::path staging;    // resources/.import        (an import in progress)
  fs::path previous;   // resources/.assets-previous (the old copy during the swap)
  bool release = false;  // this program runs from <release>/resources/runtime
};
Paths MakePaths();

extern const char* const kVersion;     // VERSION, set by the build
extern const char* const kMarkerName;  // assets/<marker> is written last by a good import

// ------------------------------------------------------------------ log --
void LogTo(const fs::path& logs_dir);
void Log(const std::string& line);  // <logs>/setup.log, once LogTo was called

// --------------------------------------------------------------- state --
// Cheap checks only (no hashing): the runtime files and a finished import.
// *missing names the first missing file.
bool IsInstalled(const Paths& p, std::string* missing);
// Puts back resources/assets from .assets-previous if an import was cut off
// in the middle of swapping the folders. Safe to call any time.
void RecoverInterruptedSwap(const Paths& p);
// True while the game from this folder is running.
bool GameRunning(const Paths& p);

// -------------------------------------------------------------- sources --
// Extracted: the package's files unpacked by another tool (default.xex and the
// rest at the top of the folder), as RecompLauncher's Easy Setup may pass it.
enum class SourceKind { Package, PreviousInstall, Extracted };
struct Source {
  SourceKind kind = SourceKind::Package;
  fs::path path;       // the package file, a previous install's resources (or Game) folder, or the extracted folder
  uint64_t bytes = 0;  // package size, or the size of the game data to copy
};
// The folder the game data is copied from (previous install or extracted folder).
fs::path SourceData(const Source& s);
std::string Describe(const Source& s);  // one line for the window

// Header check of one file: an Xbox 360 package of the GoldenEye 007 XBLA game.
// *why gets a sentence for the player when it is not.
bool CheckPackageHeader(const fs::path& file, std::string* why, uint64_t* bytes);
// Another release's resources folder (or a release folder holding one, of
// either system) with the game data in it.
bool CheckPreviousInstall(const fs::path& folder, fs::path* game_dir, uint64_t* bytes);
// An extracted copy of the package: every required game file at the top of the folder.
bool CheckExtracted(const fs::path& folder);

// What a file or folder the player chose (or dropped) contains. Folders are
// searched a few levels deep. Returns the usable sources; *why explains an
// empty result.
std::vector<Source> SourcesIn(const fs::path& chosen, std::string* why);
// Automatic detection: the release folder's files and the folders in it (a
// few levels deep), other releases in sibling folders, and, when that finds
// nothing, the places 0.9.8's script looked in (Downloads, Desktop, the home
// folder and the folder above this one). Never wider than that.
std::vector<Source> DetectSources(const Paths& p);
// Another release's resources folder found beside this one, for carrying saves
// over: the one played last (its newest save).
fs::path FindPreviousInstall(const Paths& p);

// --------------------------------------------------------------- import --
using Report = std::function<void(int percent, const std::string& phase, const std::string& detail)>;
struct ImportResult {
  bool ok = false;
  bool cancelled = false;
  bool bad_source = false;  // it failed because of the chosen copy (wrong build, damaged)
  std::string message;   // why it failed
  std::string migrated;  // what was carried over from a previous install
};
// Validates the source against the build this port was compiled from, then
// imports the game data into resources/assets through a staging folder. The
// source is only ever read. saves_from: a previous install whose saves and
// settings are copied into the saves folder where none exist yet (may be empty).
ImportResult Import(const Paths& p, const Source& source, const fs::path& saves_from,
                    const std::atomic<bool>& cancel, const Report& report);

// True when the player's chosen saves folder (userdata-location.txt) is not
// there: nothing may be written then, or the game would start with no saves.
bool UserDataMissing(const Paths& p);
std::string UserDataMissingText(const Paths& p);

// ------------------------------------------------------------- settings --
// ge.toml holds one "key = value" per line. Write replaces the key's line or
// appends one; every other line is left as it is.
bool ReadConfig(const Paths& p, const std::string& key, std::string* value);
bool WriteConfig(const Paths& p, const std::string& key, const std::string& value);
// Writes the default ge.toml when there is none, and picks a player name.
void EnsureSettings(const Paths& p);

// --------------------------------------------------------------- extras --
struct Extras {
  // Ticked on a first setup: on Linux the game starts in fullscreen unless
  // unticked (the Steam Deck in Game Mode, couch play). Windows starts windowed.
  bool fullscreen = true;
  bool shortcut = false;  // GoldenEye 007 in the desktop's application menu
  bool complete = false;  // 100% game completion
};
// shortcut_folder: where the application menu entry goes; empty for
// $XDG_DATA_HOME/applications (--shortcut-folder, testing).
Extras CurrentExtras(const Paths& p, const fs::path& shortcut_folder);
// Applies only what differs from `was`. ask_replace is asked before an
// existing menu entry that is not ours is replaced (nullptr: never).
// Returns a note for the player when something could not be done.
std::string ApplyExtras(const Paths& p, const Extras& want, const Extras& was, const fs::path& shortcut_folder,
                        const std::function<bool(const fs::path&)>& ask_replace);
// Points our menu entry at this folder again after the folder moved.
void RepairShortcut(const Paths& p, const fs::path& shortcut_folder);

// ----------------------------------------------------------------- game --
// Becomes the game: runs it from resources/runtime in place of this program,
// with args passed on unchanged. Only returns when that failed.
bool LaunchGame(const Paths& p, const std::vector<std::string>& args, std::string* error);

// ------------------------------------------------------------------- UI --
struct SetupOptions {
  fs::path package;                    // preselected (--package)
  fs::path shortcut_folder;            // where the menu entry goes (--shortcut-folder, testing)
  std::vector<std::string> game_args;  // passed to the game on Play
  std::string reason;                  // why setup opened (a missing file), for the log
};
enum class SetupEnd { Closed, Play, NoWindow };
// The setup window (window.cpp). Play: the player pressed Play and the window
// is gone, so the caller starts the game. NoWindow: it could not be opened.
SetupEnd RunSetupWindow(const Paths& p, const SetupOptions& options);

// ---------------------------------------------------------------- utils --
std::string FormatMB(uint64_t bytes);
bool SameFile(const fs::path& a, const fs::path& b);

}  // namespace ge
