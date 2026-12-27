// GoldenEye 007 XBLA PC Recomp - the launcher ("GoldenEye 007.exe" in the release root).
//
// Release folder:
//   GoldenEye 007.exe     this program: starts the game, or shows setup first
//   README.txt, licenses\
//   resources\
//     runtime\            the game (GoldenEye 007.exe, DLLs, the port's pictures), logs\
//     assets\             imported once from the player's own Xbox 360 package
//     userdata\           saves, caches and ge.toml (settings), unless
//                         userdata-location.txt names another folder
//
// Everything is found relative to this exe, so the folder can be moved.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace ge {

struct Paths {
  fs::path root;       // the folder holding this launcher
  fs::path launcher;   // root\GoldenEye 007.exe
  fs::path resources;  // root\resources
  fs::path runtime;    // resources\runtime
  fs::path game_exe;   // runtime\GoldenEye 007.exe
  fs::path assets;     // resources\assets
  fs::path userdata;   // resources\userdata, or the folder the player chose (custom_userdata)
  fs::path config;     // userdata\ge.toml
  fs::path userdata_pointer;     // resources\userdata-location.txt: the chosen folder, if any
  bool custom_userdata = false;  // saves and settings live in a folder the player chose
  fs::path logs;       // runtime\logs (the game's own logs go there too)
  fs::path staging;    // resources\.import        (an import in progress)
  fs::path previous;   // resources\.assets-previous (the old copy during the swap)
};
Paths MakePaths();

extern const wchar_t* const kVersion;  // VERSION, set by the build
extern const char* const kMarkerName;  // assets\<marker> is written last by a good import

// ------------------------------------------------------------------ log --
void LogTo(const fs::path& logs_dir);
void Log(const std::wstring& line);

// --------------------------------------------------------------- state --
// Cheap checks only (no hashing): the runtime files and a finished import.
// *missing names the first missing file.
bool IsInstalled(const Paths& p, std::wstring* missing);
// Puts back resources\assets from .assets-previous if an import was cut off
// in the middle of swapping the folders. Safe to call any time.
void RecoverInterruptedSwap(const Paths& p);
// Puts back every program file from an update cut off half-way (*.update-old
// beside unused *.update-new files), and clears what an update left behind (the
// old launcher exe, resources\.update). update.cpp; safe to call any time.
void RecoverInterruptedUpdate(const Paths& p);
// True while the game from this folder is running (its exe cannot be opened
// for writing then).
bool GameRunning(const Paths& p);

// -------------------------------------------------------------- sources --
// Extracted: the package's files unpacked by another tool (default.xex and the
// rest at the top of the folder), as RecompLauncher's Easy Setup may pass it.
enum class SourceKind { Package, PreviousInstall, Extracted };
struct Source {
  SourceKind kind = SourceKind::Package;
  fs::path path;        // the package file, a previous install's Game folder, or the extracted folder
  uint64_t bytes = 0;   // package size, or the size of the game data to copy
};
// The folder the game data is copied from (previous install or extracted folder).
fs::path SourceData(const Source& s);
std::wstring Describe(const Source& s);  // one line for the window

// Header check of one file: an Xbox 360 package of the GoldenEye 007 XBLA game.
// *why gets a sentence for the player when it is not.
bool CheckPackageHeader(const fs::path& file, std::wstring* why, uint64_t* bytes);
// A previous release's Game folder (or a release folder holding one) with the
// game data in it.
bool CheckPreviousInstall(const fs::path& folder, fs::path* game_dir, uint64_t* bytes);
// An extracted copy of the package: every required game file at the top of the folder.
bool CheckExtracted(const fs::path& folder);

// What a file or folder the player chose (or dropped) contains. Folders are
// searched a few levels deep. Returns the usable sources; *why explains an
// empty result.
std::vector<Source> SourcesIn(const fs::path& chosen, std::wstring* why);
// Automatic detection beside the launcher: the root's files, "Game Package"
// and the other folders beside the launcher (a few levels deep), and previous
// releases' Game folders here or in sibling folders. Never wider than that.
std::vector<Source> DetectSources(const Paths& p);
// The previous releases' Game (or resources) folders found beside this one.
std::vector<fs::path> PreviousInstalls(const Paths& p);
// The one of those played last (its newest save), for carrying saves over.
fs::path FindPreviousInstall(const Paths& p);

// --------------------------------------------------------------- import --
using Report = std::function<void(int percent, const std::wstring& phase, const std::wstring& detail)>;
struct ImportResult {
  bool ok = false;
  bool cancelled = false;
  bool bad_source = false; // it failed because of the chosen copy (wrong build, damaged)
  std::wstring message;    // why it failed
  std::wstring migrated;   // what was carried over from a previous install
  std::wstring warning;    // saves that could not be carried over, or a missing saves folder
};
// Validates the source against the build this port was compiled from, then
// imports the game data into resources\assets through a staging folder. The
// source is only ever read. saves_from: a previous Game folder whose saves and
// settings are copied into resources\userdata where none exist yet (may be empty).
ImportResult Import(const Paths& p, const Source& source, const fs::path& saves_from,
                    const std::atomic<bool>& cancel, const Report& report);

// ---------------------------------------------------- saves and settings --
// Where saves, settings and caches live: resources\userdata by default, or a
// folder the player chose in setup, recorded (absolute, UTF-8) in
// resources\userdata-location.txt, which the game reads too. Updates never
// touch either. The saves folder named by a resources folder (its pointer
// file, else its userdata folder); used for previous installs too.
fs::path UserDataIn(const fs::path& resources);
// True when the player's chosen folder is not there (a drive not connected):
// nothing may be written then, or the game would start with no saves in it.
bool UserDataMissing(const Paths& p);
std::wstring UserDataMissingText(const Paths& p);
// Asked when both folders hold different saves. yes_is_newer: the saves in use
// now are the newer ones. 1: keep the current saves, 0: use the ones already in
// the new folder, -1: change nothing.
using AskSaves = std::function<int(const std::wstring& question, bool yes_is_newer)>;
// Moves to `folder` (empty: back to resources\userdata): checks it can be
// written and is not inside the program, game data or current saves folders,
// copies the current saves and settings there, then writes or removes the
// pointer file and updates p. The old copy is left as it was; files replaced in
// the new folder go to a "saves-backup <date>" folder there. When both folders
// hold different saves `ask` decides (nullptr: the newest saves win). A file
// that can't be copied leaves everything as it was. *message gets a sentence
// for the player either way (empty when the player cancelled).
bool SetUserDataLocation(Paths& p, const fs::path& folder, const AskSaves& ask, std::wstring* message);

// ------------------------------------------------------------- settings --
// ge.toml holds one "key = value" per line. Set replaces the key's line or
// appends one; every other line is left as it is.
bool ReadConfig(const Paths& p, const std::string& key, std::string* value);
bool WriteConfig(const Paths& p, const std::string& key, const std::string& value);
// Writes the default ge.toml when there is none, and picks a player name.
void EnsureSettings(const Paths& p);

// --------------------------------------------------------------- extras --
struct Extras {
  bool fullscreen = false;
  bool shortcut = false;
  bool complete = false;  // 100% game completion
  bool lan = false;       // Windows Firewall lets other PCs reach this copy (LAN play)
};
// LAN play through Windows Firewall (core.cpp): our inbound rule for the game exe
// is there and no block rule beats it.
bool FirewallAllowsLan(const Paths& p);
// Runs this launcher elevated with --firewall on|off (Windows asks for permission)
// and waits. Returns a note for the player when the firewall was not changed.
std::wstring RequestFirewall(const Paths& p, bool allow);
// The elevated side of RequestFirewall. 0 done, 1 failed.
int RunFirewallHelper(const Paths& p, bool allow);
Extras CurrentExtras(const Paths& p, const fs::path& shortcut_folder);
// Applies only what differs from `was`. ask_replace is asked before an
// existing desktop shortcut that is not ours is replaced (nullptr: never).
// Returns a note for the player when something could not be done.
std::wstring ApplyExtras(const Paths& p, const Extras& want, const Extras& was,
                         const fs::path& shortcut_folder,
                         const std::function<bool(const fs::path&)>& ask_replace);
// Points our desktop shortcut at this folder again after the folder moved.
void RepairShortcut(const Paths& p, const fs::path& shortcut_folder);

// ----------------------------------------------------------------- game --
// Starts the game from resources\runtime. args are passed on unchanged.
bool LaunchGame(const Paths& p, const std::wstring& args, std::wstring* error);

// ------------------------------------------------------------------- UI --
struct SetupOptions {
  fs::path package;          // preselected (--package)
  fs::path shortcut_folder;  // where the desktop shortcut goes (--shortcut-folder, testing)
  std::wstring game_args;    // passed to the game on Play
  bool forced = false;       // --setup on a complete install
  std::wstring reason;       // why setup opened (a missing file), for the log
};
int RunSetupWindow(HINSTANCE instance, const Paths& p, const SetupOptions& options);
// --update (the game's Check for Updates > Update Now): downloads, verifies and
// installs the latest release's program files (update.cpp). 0 when updated or
// already up to date.
int RunUpdateWindow(HINSTANCE instance, const Paths& p);

// ---------------------------------------------------------------- utils --
std::wstring FormatMB(uint64_t bytes);
std::wstring Quote(const std::wstring& s);
std::wstring Widen(const std::string& s);   // UTF-8 -> UTF-16
std::string Narrow(const std::wstring& s);  // UTF-16 -> UTF-8
bool SameFile(const fs::path& a, const fs::path& b);

}  // namespace ge
