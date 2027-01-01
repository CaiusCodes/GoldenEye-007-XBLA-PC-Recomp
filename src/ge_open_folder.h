// Opens a folder in the file manager (made first when missing). On Windows from a thread of
// its own: starting Explorer takes as long as it takes, and the game would stand still meanwhile.
#pragma once

#include <filesystem>
#include <string>
#include <system_error>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#else
#include "ge_update_posix.h"  // ChildReset
#endif

namespace ge {

inline void OpenFolder(const std::filesystem::path& folder) {
  std::error_code ec;
  std::filesystem::create_directories(folder, ec);
  if (!std::filesystem::is_directory(folder, ec)) return;
#ifdef _WIN32
  std::thread([folder] {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (SUCCEEDED(com)) CoUninitialize();
  }).detach();
#else
#ifdef __APPLE__
  const char* const opener = "open";
#else
  const char* const opener = "xdg-open";
#endif
  const std::string path = folder.string();
  const pid_t pid = fork();
  if (pid == 0) {
    ge::update_posix::ChildReset();
    // Twice, so that the file manager is nobody's child to wait for.
    if (fork() == 0) {
      execlp(opener, opener, path.c_str(), static_cast<char*>(nullptr));
      _exit(127);
    }
    _exit(0);
  }
  if (pid > 0) waitpid(pid, nullptr, 0);
#endif
}

}  // namespace ge
