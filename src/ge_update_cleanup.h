// GoldenEye 007 XBLA PC Recomp - what an update leaves behind (Windows).
//
// The updater is the launcher, and Windows deletes no program that runs: its old
// exe stayed beside the new one as "GoldenEye 007.exe.update-old". The launcher
// removes it at its next start, but Play in the update window starts the game
// itself, so players saw two programs in their folder (j, 2026-12-31). The game
// takes it away too: an update is done by the OLD version's launcher, so this is
// what clears up after the first one.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <system_error>

namespace ge::update {

// Removes the old launcher and the updater's own folder (resources\.update) from
// the release folder `root`, and nothing else. True once there is nothing left to
// do here; false to try again (the update window is still closing).
inline bool FinishUpdate(const std::filesystem::path& root) {
  const auto there = [](const std::filesystem::path& p) {
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
  };
  const std::filesystem::path exe = root / L"GoldenEye 007.exe", old = root / L"GoldenEye 007.exe.update-old";
  const std::filesystem::path work = root / L"resources" / L".update";
  if (!there(old) && !there(work)) return true;
  if (HANDLE busy = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\GoldenEye007Update")) {
    CloseHandle(busy);
    return false;
  }
  // The launcher is swapped last. Without it, or with its new file still waiting,
  // the update was cut off: the launcher's next start needs these files.
  if (!there(exe) || there(root / L"GoldenEye 007.exe.update-new")) return true;
  DeleteFileW(old.c_str());
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  return !there(old) && !there(work);
}

}  // namespace ge::update
