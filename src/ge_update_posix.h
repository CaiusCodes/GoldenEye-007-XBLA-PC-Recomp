// GoldenEye 007 XBLA PC Recomp - Check for Updates outside Windows.
//
// The Windows build asks GitHub itself (src/ge_update.h, WinHTTP) and hands Update Now to the
// launcher exe. The Linux release does both through resources/runtime/ge_update.py (Python 3; only
// updating needs it, setup is a program of its own):
//   CheckForNewer: runs "python3 ge_update.py check <version>" and reads its answer;
//   StartUpdate:   starts "<release>/GoldenEye 007.sh --update", which shows the download's
//                  progress, installs the release and starts the game again.
// Both only in the release layout (<release>/resources/runtime/<game>, with the script and
// ge_update.py there); a dev build has neither and the page says updates need the release.
#pragma once

#include <fcntl.h>
#include <signal.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <rex/filesystem.h>  // GetExecutableFolder

namespace ge::update_posix {

// <release>/GoldenEye 007.sh when this game runs from <release>/resources/runtime with
// ge_update.py beside it; empty otherwise.
inline std::string UpdaterScript() {
  namespace fs = std::filesystem;
  const fs::path runtime = rex::filesystem::GetExecutableFolder();
  if (runtime.filename() != "runtime" || runtime.parent_path().filename() != "resources") return {};
  const fs::path script = runtime.parent_path().parent_path() / "GoldenEye 007.sh";
  std::error_code ec;
  if (!fs::is_regular_file(script, ec) || !fs::is_regular_file(runtime / "ge_update.py", ec)) return {};
  return script.string();
}

inline std::string UpdaterPython() {
  return (rex::filesystem::GetExecutableFolder() / "ge_update.py").string();
}

// In a forked child, before exec: nothing of the game's (its guest memory, GPU and audio
// handles) may live on in the new program, and signals start out as usual. Async-signal-safe.
inline void ChildReset() {
#if defined(SYS_close_range)
  if (syscall(SYS_close_range, 3u, ~0u, 0u) != 0)
#endif
  {
    const long max = sysconf(_SC_OPEN_MAX);
    for (int fd = 3; fd < (max > 0 && max < 65536 ? max : 65536); ++fd) close(fd);
  }
  sigset_t none;
  sigemptyset(&none);
  sigprocmask(SIG_SETMASK, &none, nullptr);
  signal(SIGPIPE, SIG_DFL);
}

// Runs argv (argv[0] looked up in PATH) and returns its standard output; false if it could not
// be started or did not end normally.
inline bool RunCapture(const std::vector<std::string>& args, std::string& out) {
  std::vector<char*> argv;
  for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  int pipe_fd[2];
  if (pipe(pipe_fd) != 0) return false;
  const pid_t pid = fork();
  if (pid < 0) {
    close(pipe_fd[0]);
    close(pipe_fd[1]);
    return false;
  }
  if (pid == 0) {
    dup2(pipe_fd[1], 1);
    const int null_fd = open("/dev/null", O_RDONLY);
    if (null_fd >= 0) dup2(null_fd, 0);
    ChildReset();
    execvp(argv[0], argv.data());
    _exit(127);
  }
  close(pipe_fd[1]);
  char buffer[4096];
  for (;;) {
    const ssize_t n = read(pipe_fd[0], buffer, sizeof(buffer));
    if (n > 0) {
      if (out.size() < (1u << 20)) out.append(buffer, size_t(n));
    } else if (n == 0 || errno != EINTR) {
      break;
    }
  }
  close(pipe_fd[0]);
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// The answer to "is there a newer release?": 1 newer, 0 not newer, -1 could not tell (error says
// why); latest/size as the release reports them.
inline int CheckForNewer(const std::string& current, std::string& latest, uint64_t& size, std::string& error) {
  std::string out;
  if (!RunCapture({"python3", UpdaterPython(), "check", current}, out) && out.empty()) {
    error = "Python 3 (python3) was not found";
    return -1;
  }
  int result = -1;
  error = "the update checker gave no answer";
  size_t start = 0;
  while (start < out.size()) {
    size_t end = out.find('\n', start);
    if (end == std::string::npos) end = out.size();
    const std::string line = out.substr(start, end - start);
    start = end + 1;
    if (line.rfind("latest ", 0) == 0) latest = line.substr(7);
    else if (line.rfind("size ", 0) == 0) size = std::strtoull(line.c_str() + 5, nullptr, 10);
    else if (line == "result newer") result = 1;
    else if (line == "result current") result = 0;
    else if (line.rfind("result error ", 0) == 0) result = -1, error = line.substr(13);
  }
  if (result >= 0) error.clear();
  return result;
}

// Starts "<script> <arg>" on its own; the caller then ends the game. The script stays in the
// game's process tree (no new session), so Steam keeps counting the game as running.
inline bool StartScript(const std::string& script, const char* arg) {
  const std::string arg0 = script, arg1 = arg;
  char* argv[] = {const_cast<char*>(arg0.c_str()), const_cast<char*>(arg1.c_str()), nullptr};
  if (access(argv[0], X_OK) != 0) return false;
  const pid_t pid = fork();
  if (pid < 0) return false;
  if (pid == 0) {
    ChildReset();
    execv(argv[0], argv);
    _exit(127);
  }
  return true;
}

// Starts "<script> --update" (Update Now).
inline bool StartUpdate(const std::string& script) { return StartScript(script, "--update"); }

}  // namespace ge::update_posix
