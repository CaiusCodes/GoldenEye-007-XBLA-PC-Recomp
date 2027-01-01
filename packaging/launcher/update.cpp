// GoldenEye 007 XBLA PC Recomp - the update window (GoldenEye 007.exe --update).
//
// Opened by the game's Help & Options > Check for Updates
// once the player chose Update Now (the game closes itself first). It asks
// GitHub for the latest release (src/ge_update.h), downloads its ZIP into
// resources\.update, checks it against the SHA-256 GitHub gives for it,
// unpacks it, checks it is a GoldenEye 007 release of that version, and
// replaces the program files only:
//   GoldenEye 007.exe, README.txt, licenses\ and resources\runtime\ (not runtime\logs).
// resources\assets (the imported game data) and resources\userdata (saves,
// ge.toml settings, caches) are never touched, and nothing from the game
// package is ever downloaded: a release holds none.
//
// The replacement is two steps per file, so a failure can be undone: every new
// file is first written beside its target as <name>.update-new; then each
// target becomes <name>.update-old and the new file takes its name. Any error
// in the second step renames everything back. The old files are deleted
// afterwards; one still in use (this launcher's own exe) is moved into
// resources\.update and deleted when the game or the launcher starts next, where an update cut off half-way is also put back: while both
// *.update-new and *.update-old files are there, the second step had not
// finished, so every old file goes back (RecoverInterruptedUpdate). This
// launcher is replaced last. Adapted from the Perfect Dark XBLA PC port.
#include <algorithm>
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus

#include "launcher.h"

#include <objidl.h>
#include <gdiplus.h>
#include <windowsx.h>

#include <memory>
#include <mutex>
#include <thread>

#include "../../src/ge_update.h"
#include "resource.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_FAILURE_STRINGS
// stb_image (public domain / MIT, licenses\LICENSE-stb.txt): only its zlib
// inflate is used, for the release ZIP.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "stb_image.h"
#pragma clang diagnostic pop

namespace ge {
namespace {

const wchar_t kNewSuffix[] = L".update-new";
const wchar_t kOldSuffix[] = L".update-old";
const wchar_t kAsideSuffix[] = L".update-aside";
const wchar_t kGameExe[] = L"GoldenEye 007.exe";

// ---------------------------------------------------------------- ZIP --
uint32_t Crc32(const unsigned char* data, size_t size) {
  static uint32_t table[256];
  static bool ready = false;
  if (!ready) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
    ready = true;
  }
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

uint16_t Le16(const unsigned char* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t Le32(const unsigned char* p) { return uint32_t(p[0] | p[1] << 8 | p[2] << 16) | uint32_t(p[3]) << 24; }

bool ReadFileAll(const fs::path& path, std::vector<unsigned char>& out) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size{};
  bool ok = GetFileSizeEx(file, &size) && size.QuadPart < (1ll << 31);
  if (ok) {
    out.resize(size_t(size.QuadPart));
    DWORD got = 0;
    ok = ReadFile(file, out.data(), DWORD(out.size()), &got, nullptr) && got == out.size();
  }
  CloseHandle(file);
  return ok;
}

bool WriteFileAll(const fs::path& path, const unsigned char* data, size_t size) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const bool ok = WriteFile(file, data, DWORD(size), &written, nullptr) && written == size;
  CloseHandle(file);
  return ok;
}

// A ZIP entry name that stays inside the folder it is unpacked to: relative,
// no drive or device, no "." or ".." parts, no characters Windows treats
// specially.
bool SafeName(const std::string& name) {
  if (name.empty() || name[0] == '/' || name.size() > 400) return false;
  size_t start = 0;
  while (start <= name.size()) {
    size_t end = name.find('/', start);
    if (end == std::string::npos) end = name.size();
    const std::string part = name.substr(start, end - start);
    if (end == name.size() && part.empty()) break;  // a folder entry's trailing '/'
    if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ') return false;
    for (unsigned char c : part)
      if (c < 32 || std::strchr("<>:\"|?*\\", c)) return false;
    start = end + 1;
  }
  return true;
}

// Unpacks a ZIP (stored or deflated entries) under `dest`. Unsafe names are refused.
bool ExtractZip(const fs::path& zip, const fs::path& dest, std::wstring* error) {
  std::vector<unsigned char> data;
  if (!ReadFileAll(zip, data) || data.size() < 22) return *error = L"the download could not be read", false;
  size_t eocd = std::string::npos;
  for (size_t i = data.size() - 22;; --i) {
    if (Le32(&data[i]) == 0x06054B50) { eocd = i; break; }
    if (i == 0 || data.size() - i > 65557) break;
  }
  if (eocd == std::string::npos) return *error = L"the download is not a ZIP", false;
  const uint16_t count = Le16(&data[eocd + 10]);
  size_t at = Le32(&data[eocd + 16]);
  for (uint16_t n = 0; n < count; ++n) {
    if (at + 46 > data.size() || Le32(&data[at]) != 0x02014B50) return *error = L"the ZIP is damaged", false;
    const uint16_t flags = Le16(&data[at + 8]);
    const uint16_t method = Le16(&data[at + 10]);
    const uint32_t crc = Le32(&data[at + 16]);
    const uint32_t packed = Le32(&data[at + 20]), unpacked = Le32(&data[at + 24]);
    const uint16_t name_len = Le16(&data[at + 28]), extra_len = Le16(&data[at + 30]), note_len = Le16(&data[at + 32]);
    const uint32_t local = Le32(&data[at + 42]);
    if (at + 46 + name_len > data.size()) return *error = L"the ZIP is damaged", false;
    std::string name(reinterpret_cast<const char*>(&data[at + 46]), name_len);
    at += 46 + name_len + extra_len + note_len;
    if (flags & 1) return *error = L"the ZIP is encrypted", false;
    std::replace(name.begin(), name.end(), '\\', '/');
    if (!SafeName(name)) return *error = L"the ZIP holds an unsafe name", false;
    const fs::path out = dest / fs::path(update::Widen(name)).make_preferred();
    if (name.back() == '/') {
      std::error_code ec;
      fs::create_directories(out, ec);
      continue;
    }
    if (unpacked > (512u << 20)) return *error = L"the ZIP holds an unexpectedly large file", false;
    if (size_t(local) + 30 > data.size() || Le32(&data[local]) != 0x04034B50) return *error = L"the ZIP is damaged", false;
    const size_t start = size_t(local) + 30 + Le16(&data[local + 26]) + Le16(&data[local + 28]);
    if (start + packed > data.size()) return *error = L"the ZIP is damaged", false;
    std::vector<unsigned char> file(unpacked);
    if (method == 0) {
      if (packed != unpacked) return *error = L"the ZIP is damaged", false;
      std::copy(data.begin() + start, data.begin() + start + packed, file.begin());
    } else if (method == 8) {
      const int got = unpacked == 0 ? 0
                                    : stbi_zlib_decode_noheader_buffer(reinterpret_cast<char*>(file.data()), int(unpacked),
                                                                       reinterpret_cast<const char*>(&data[start]), int(packed));
      if (got != int(unpacked)) return *error = L"the ZIP is damaged", false;
    } else {
      return *error = L"the ZIP uses an unknown compression", false;
    }
    if (Crc32(file.data(), file.size()) != crc) return *error = L"the ZIP is damaged (checksum)", false;
    if (!WriteFileAll(out, file.data(), file.size())) return *error = L"could not unpack " + out.filename().wstring(), false;
  }
  return true;
}

// ------------------------------------------------------------- install --
fs::path WithSuffix(const fs::path& path, const wchar_t* suffix) { return fs::path(path.wstring() + suffix); }

bool EndsWith(const std::wstring& s, const wchar_t* tail) {
  const size_t n = wcslen(tail);
  return s.size() >= n && _wcsicmp(s.c_str() + s.size() - n, tail) == 0;
}

bool Is(const fs::path& part, const wchar_t* name) { return _wcsicmp(part.c_str(), name) == 0; }

// The program files of an unpacked release (relative paths), and nothing
// else: GoldenEye 007.exe and README.txt in the root, licenses\, and
// resources\runtime\ without runtime\logs. Never resources\assets or
// resources\userdata (and a release holds neither).
std::vector<fs::path> ProgramFiles(const fs::path& release) {
  std::vector<fs::path> files;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(release, ec), end; it != end; it.increment(ec)) {
    if (ec) break;
    if (!it->is_regular_file(ec)) continue;
    const fs::path rel = fs::relative(it->path(), release, ec);
    if (ec || rel.empty()) continue;
    std::vector<fs::path> parts(rel.begin(), rel.end());
    bool keep = false;
    if (parts.size() == 1) {
      keep = Is(parts[0], kGameExe) || Is(parts[0], L"README.txt");
    } else if (Is(parts[0], L"licenses")) {
      keep = true;
    } else if (parts.size() >= 3 && Is(parts[0], L"resources") && Is(parts[1], L"runtime")) {
      keep = !(parts.size() >= 4 && Is(parts[2], L"logs"));
    }
    if (keep && !EndsWith(rel.wstring(), kNewSuffix) && !EndsWith(rel.wstring(), kOldSuffix)) files.push_back(rel);
  }
  return files;
}

// The old file back over the new one. One in use (a running exe can be renamed,
// not replaced) is moved aside first; that copy goes at the next start.
bool PutBack(const fs::path& old, const fs::path& target) {
  if (MoveFileExW(old.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
  const fs::path aside = WithSuffix(target, kAsideSuffix);
  if (!MoveFileExW(target.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING)) return false;
  if (MoveFileExW(old.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
  MoveFileExW(aside.c_str(), target.c_str(), 0);
  return false;
}

bool Install(const Paths& p, const fs::path& release, std::wstring* error) {
  std::vector<fs::path> files = ProgramFiles(release);
  if (files.empty()) return *error = L"the release is empty", false;
  // The launcher last: until everything else is in place, the one that starts
  // next is this version's, which puts a cut-off update back.
  std::stable_partition(files.begin(), files.end(), [](const fs::path& f) { return f.has_parent_path() || !Is(f, kGameExe); });
  // 1. Every new file beside its target.
  std::vector<fs::path> staged;
  auto unstage = [&] {
    for (const fs::path& f : staged) DeleteFileW(f.c_str());
  };
  for (const fs::path& rel : files) {
    const fs::path target = p.root / rel;
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    const fs::path fresh = WithSuffix(target, kNewSuffix);
    if (!CopyFileW((release / rel).c_str(), fresh.c_str(), FALSE)) {
      unstage();
      return *error = L"could not write " + rel.wstring() + L" (is the folder read-only?); nothing was changed", false;
    }
    staged.push_back(fresh);
    // On the disk before anything is renamed, so a power cut can't leave an empty file in its place.
    HANDLE file = CreateFileW(fresh.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const bool flushed = file != INVALID_HANDLE_VALUE && FlushFileBuffers(file);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (!flushed) {
      unstage();
      return *error = L"could not write " + rel.wstring() + L" (is the disk full?); nothing was changed", false;
    }
  }
  // 2. Swap them in; undo everything on a failure.
  struct Done { fs::path target; bool had_old; };
  std::vector<Done> done;
  for (const fs::path& rel : files) {
    const fs::path target = p.root / rel, old = WithSuffix(target, kOldSuffix), fresh = WithSuffix(target, kNewSuffix);
    const bool had_old = GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES;
    bool ok = !had_old || MoveFileExW(target.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
    DWORD why = ok ? 0 : GetLastError();
    if (ok && !MoveFileExW(fresh.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) {
      why = GetLastError();
      if (had_old) PutBack(old, target);
      ok = false;
    }
    if (!ok) {
      bool undone = true;
      for (auto it = done.rbegin(); it != done.rend(); ++it) {
        if (it->had_old)
          undone = PutBack(WithSuffix(it->target, kOldSuffix), it->target) && undone;
        else
          DeleteFileW(it->target.c_str());
      }
      Log(L"Update: could not replace " + rel.wstring() + L" (error " + std::to_wstring(why) + L"); " +
          (undone ? L"everything was put back." : L"the next start puts the rest back."));
      // What could not be put back is finished at the next start, which knows
      // by the *.update-new files left that this update did not go through.
      if (!undone) return *error = L"could not replace " + rel.wstring() + L"; start GoldenEye 007 again to put the old version back", false;
      unstage();
      return *error = L"could not replace " + rel.wstring() + L" (is a file in use?); nothing was changed", false;
    }
    done.push_back({target, had_old});
  }
  // 3. The old files go (this exe's own copy stays until the next start).
  for (const Done& d : done)
    if (d.had_old) DeleteFileW(WithSuffix(d.target, kOldSuffix).c_str());
  Log(L"Update: replaced " + std::to_wstring(done.size()) + L" program files.");
  return true;
}

// This running exe's old copy can be renamed but not deleted: it goes into
// resources\.update, so the game's folder shows one GoldenEye 007.exe at once.
// The game (ge_update_cleanup.h) or the next start removes that folder.
void PutOldLauncherAway(const Paths& p) {
  const fs::path old = WithSuffix(p.root / kGameExe, kOldSuffix), work = p.resources / L".update";
  if (GetFileAttributesW(old.c_str()) == INVALID_FILE_ATTRIBUTES) return;
  std::error_code ec;
  fs::create_directories(work, ec);
  if (!MoveFileExW(old.c_str(), (work / L"old-launcher.tmp").c_str(), MOVEFILE_REPLACE_EXISTING))
    Log(L"Update: the old launcher stays until the next start (error " + std::to_wstring(GetLastError()) + L")");
}

}  // namespace

void RecoverInterruptedUpdate(const Paths& p) {
  // Not while an update window is at work (its mutex is held): its files are not leftovers.
  if (HANDLE busy = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\GoldenEye007Update")) {
    CloseHandle(busy);
    return;
  }
  std::error_code ec;
  const fs::path work = p.resources / L".update";
  std::vector<fs::path> leftovers;
  auto take = [&](const fs::path& path) {
    const std::wstring name = path.wstring();
    if (EndsWith(name, kOldSuffix) || EndsWith(name, kNewSuffix) || EndsWith(name, kAsideSuffix)) leftovers.push_back(path);
  };
  for (fs::directory_iterator it(p.root, ec), end; it != end; it.increment(ec)) {
    if (ec) break;
    take(it->path());
  }
  for (const fs::path& folder : {p.root / L"licenses", p.runtime}) {
    std::error_code e;
    for (fs::recursive_directory_iterator it(folder, e), end; it != end; it.increment(e)) {
      if (e) break;
      take(it->path());
    }
  }
  const bool work_left = GetFileAttributesW(work.c_str()) != INVALID_FILE_ATTRIBUTES;
  if (leftovers.empty() && !work_left) return;
  LogTo(p.logs);
  // Every new file is written before the first swap, and each swap uses one up:
  // both kinds left means the update stopped between two swaps, and the files
  // here are of two versions. All the old ones go back then, first; the new ones
  // are deleted only once that worked, so a second interruption changes nothing.
  bool any_new = false, any_old = false;
  for (const fs::path& f : leftovers) {
    any_new = any_new || EndsWith(f.wstring(), kNewSuffix);
    any_old = any_old || EndsWith(f.wstring(), kOldSuffix);
  }
  if (any_new && any_old) {
    // Its files can't be put back while the game runs; the next start does it.
    if (GameRunning(p)) return;
    int put_back = 0, stuck = 0;
    for (const fs::path& f : leftovers) {
      const std::wstring name = f.wstring();
      if (!EndsWith(name, kOldSuffix)) continue;
      if (PutBack(f, name.substr(0, name.size() - wcslen(kOldSuffix)))) {
        ++put_back;
      } else {
        ++stuck;
        Log(L"Update: could not put back " + f.filename().wstring() + L" (error " + std::to_wstring(GetLastError()) + L")");
      }
    }
    Log(L"Update: an update was cut off; put back " + std::to_wstring(put_back) + L" files of the version before.");
    if (stuck) return;
  }
  for (const fs::path& f : leftovers) {
    const std::wstring name = f.wstring();
    if (EndsWith(name, kNewSuffix) || EndsWith(name, kAsideSuffix)) {
      if (DeleteFileW(f.c_str())) Log(L"Update: removed the unused " + f.filename().wstring());
      continue;
    }
    if (GetFileAttributesW(f.c_str()) == INVALID_FILE_ATTRIBUTES) continue;  // put back above
    const fs::path base = name.substr(0, name.size() - wcslen(kOldSuffix));
    if (GetFileAttributesW(base.c_str()) == INVALID_FILE_ATTRIBUTES) {
      if (MoveFileExW(f.c_str(), base.c_str(), 0)) Log(L"Update: put back " + base.filename().wstring() + L" (an update was cut off).");
    } else if (DeleteFileW(f.c_str())) {
      Log(L"Update: removed the old " + base.filename().wstring());
    }
  }
  if (work_left) {
    fs::remove_all(work, ec);
    Log(L"Update: removed the download folder resources\\.update");
  }
}

// ============================================================= window ==
// The setup window's dossier look: a manila folder on a dark desk, a ruled
// sheet, typewriter text, red stamp ink for what matters.
namespace {

using namespace Gdiplus;

constexpr float kW = 620, kH = 400;
constexpr float kUiScale = 1.18f;
constexpr float kFolderX = 18, kFolderY = 34, kFolderW = 584, kFolderH = 350;
constexpr float kSheetX = 30, kSheetY = 46, kSheetW = 560, kSheetH = 326;
enum Control { kNone = -1, kLeft, kPlay };
enum class Stage { Waiting, Checking, Downloading, Verifying, Unpacking, Installing, Updated, UpToDate, Failed, Cancelled };
constexpr UINT WM_APP_STATE = WM_APP + 1;
const wchar_t* const kClassName = L"GoldenEye007Update";
const wchar_t kDot[] = L"·";

Color Hex(uint32_t rgb, BYTE alpha = 255) { return Color(alpha, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }
namespace ink {
const uint32_t Desk = 0x1E150E, DeskLight = 0x3A2A1C, Manila = 0xD8C38E, ManilaDark = 0xC3A96C, Paper = 0xF2EAD2,
               Text = 0x2B2418, Soft = 0x4A3F2A, Muted = 0x8A7A58, Phase = 0x6B5A38, Red = 0xAC1C22, Ok = 0x3F6B2A;
}

void RoundedPath(GraphicsPath& path, float x, float y, float w, float h, float r) {
  const float d = std::max(1.0f, r * 2);
  path.AddArc(x, y, d, d, 180, 90);
  path.AddArc(x + w - d, y, d, d, 270, 90);
  path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
  path.AddArc(x, y + h - d, d, d, 90, 90);
  path.CloseFigure();
}

std::unique_ptr<Font> MakeFont(const wchar_t* family, float points, int style) {
  return std::make_unique<Font>(family, points * 96.0f / 72.0f, style, UnitPixel);
}

std::wstring Megabytes(uint64_t bytes) {
  wchar_t text[32];
  swprintf(text, 32, L"%.1f", bytes / 1048576.0);
  return text;
}

class UpdateWindow {
 public:
  explicit UpdateWindow(const Paths& p) : p_(p) {}
  int Run(HINSTANCE instance);

 private:
  struct Shared {  // written by the worker, read by the window
    std::mutex lock;
    Stage stage = Stage::Waiting;
    std::wstring version, error;
    uint64_t done = 0, total = 0;
  };
  static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
  LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp);
  void ApplyScale(UINT dpi);
  void Paint(HDC dc);
  void PaintText(Graphics& g, const std::wstring& text, Font* font, uint32_t color, RectF rect,
                 StringAlignment align = StringAlignmentNear, bool wrap = false);
  void PaintStamp(Graphics& g, const wchar_t* text, float cx, float cy, float angle, BYTE alpha);
  void PaintButton(Graphics& g, Control id, const wchar_t* text, bool enabled, bool primary, Font* font);
  RectF ControlRect(Control id) const;
  bool Enabled(Control id) const;
  Control HitTest(float x, float y) const;
  void Click(Control id);
  void Work();
  void Set(Stage stage);
  Stage CurrentStage() const;
  void Invalidate() { InvalidateRect(hwnd_, nullptr, FALSE); }

  const Paths& p_;
  HWND hwnd_ = nullptr;
  HICON icon_ = nullptr;
  float scale_ = 1;
  mutable Shared shared_;
  std::atomic<bool> cancel_{false};
  std::thread worker_;
  Control hover_ = kNone, pressed_ = kNone;
  bool tracking_ = false;
  std::unique_ptr<Font> brand_, tag_, title_, caps_, small_, button_, play_, stamp_;
};

void UpdateWindow::Set(Stage stage) {
  {
    std::lock_guard<std::mutex> guard(shared_.lock);
    shared_.stage = stage;
  }
  PostMessageW(hwnd_, WM_APP_STATE, 0, 0);
}

Stage UpdateWindow::CurrentStage() const {
  std::lock_guard<std::mutex> guard(shared_.lock);
  return shared_.stage;
}

void UpdateWindow::Work() {
  auto fail = [this](const std::wstring& why) {
    Log(L"Update FAILED: " + why);
    {
      std::lock_guard<std::mutex> guard(shared_.lock);
      shared_.error = why;
    }
    Set(cancel_ ? Stage::Cancelled : Stage::Failed);
  };
  // The game closes itself before opening this; give it a moment.
  for (int i = 0; i < 100 && GameRunning(p_); ++i) {
    if (cancel_) return Set(Stage::Cancelled);
    Sleep(200);
  }
  if (GameRunning(p_)) return fail(L"GoldenEye 007 is still running from this folder. Close it, then try again.");
  Set(Stage::Checking);
  const std::string current = Narrow(kVersion);
  const std::wstring agent = update::Agent(current);
  Log(L"Update: asking " + update::ApiUrl());
  update::Release release;
  std::string error;
  const int newer = update::CheckForNewer(release, agent, current, error);
  if (newer < 0) return fail(L"Could not check for updates: " + update::Widen(error) + L".");
  {
    std::lock_guard<std::mutex> guard(shared_.lock);
    shared_.version = update::Widen(release.version);
    shared_.total = release.zip_size;
  }
  Log(L"Update: latest release v" + update::Widen(release.version) + L", this copy v" + kVersion);
  if (newer == 0) return Set(Stage::UpToDate);
  if (cancel_) return Set(Stage::Cancelled);

  const fs::path work = p_.resources / L".update";
  std::error_code ec;
  fs::remove_all(work, ec);
  fs::create_directories(work, ec);
  const fs::path zip = work / update::Widen(release.zip_name);
  Set(Stage::Downloading);
  HANDLE file = CreateFileW(zip.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return fail(L"Could not save the download in resources\\.update (is the folder read-only?).");
  DWORD last_post = 0;
  const bool got = update::HttpGet(update::Widen(release.zip_url), agent, nullptr, file,
                                   [this, &last_post](uint64_t done, uint64_t total) {
                                     {
                                       std::lock_guard<std::mutex> guard(shared_.lock);
                                       shared_.done = done;
                                       if (total) shared_.total = total;
                                     }
                                     if (GetTickCount() - last_post > 100) {
                                       last_post = GetTickCount();
                                       PostMessageW(hwnd_, WM_APP_STATE, 0, 0);
                                     }
                                     return !cancel_.load();
                                   },
                                   error);
  CloseHandle(file);
  if (!got) {
    fs::remove_all(work, ec);
    return fail(L"The download did not finish: " + update::Widen(error) + L". Nothing was changed.");
  }
  Set(Stage::Verifying);
  const std::string sha = update::FileSha256(zip.wstring());
  if (sha != release.sha256) {
    fs::remove_all(work, ec);
    Log(L"Update: SHA-256 " + update::Widen(sha) + L", expected " + update::Widen(release.sha256));
    return fail(L"The download did not match the release's checksum, so it was not used. Nothing was changed.");
  }
  Log(L"Update: downloaded " + zip.filename().wstring() + L", SHA-256 " + update::Widen(sha) + L" verified.");
  if (cancel_) {
    fs::remove_all(work, ec);
    return Set(Stage::Cancelled);
  }
  Set(Stage::Unpacking);
  std::wstring why;
  const fs::path unpacked = work / L"new";
  if (!ExtractZip(zip, unpacked, &why)) {
    fs::remove_all(work, ec);
    return fail(L"The download could not be unpacked: " + why + L". Nothing was changed.");
  }
  // It must be this game's release, of the version GitHub named.
  const fs::path release_root = unpacked / L"GoldenEye 007";
  std::string stamped;
  {
    std::vector<unsigned char> text;
    if (ReadFileAll(release_root / L"resources" / L"runtime" / L"version.txt", text) && text.size() < 64)
      stamped.assign(text.begin(), text.end());
    while (!stamped.empty() && (stamped.back() == '\r' || stamped.back() == '\n' || stamped.back() == ' ')) stamped.pop_back();
  }
  if (GetFileAttributesW((release_root / kGameExe).c_str()) == INVALID_FILE_ATTRIBUTES ||
      GetFileAttributesW((release_root / L"resources" / L"runtime" / kGameExe).c_str()) == INVALID_FILE_ATTRIBUTES ||
      stamped != release.version) {
    fs::remove_all(work, ec);
    return fail(L"The download is not a GoldenEye 007 v" + update::Widen(release.version) +
                L" release. Nothing was changed.");
  }
  Set(Stage::Installing);
  if (!Install(p_, release_root, &why)) {
    fs::remove_all(work, ec);
    return fail(L"The update could not be installed: " + why + L".");
  }
  fs::remove_all(work, ec);
  PutOldLauncherAway(p_);
  Log(L"Update: installed v" + update::Widen(release.version) + L".");
  Set(Stage::Updated);
}

void UpdateWindow::ApplyScale(UINT dpi) {
  HMONITOR monitor = hwnd_ ? MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST)
                           : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
  MONITORINFO info = {sizeof(info)};
  GetMonitorInfoW(monitor, &info);
  const RECT work = info.rcWork;
  const float fit = std::min((work.right - work.left) * 0.95f / kW, (work.bottom - work.top) * 0.95f / kH);
  scale_ = std::max(0.5f, std::min(dpi / 96.0f * kUiScale, fit));
  const int w = int(kW * scale_ + 0.5f), h = int(kH * scale_ + 0.5f);
  SetWindowPos(hwnd_, nullptr, work.left + ((work.right - work.left) - w) / 2, work.top + ((work.bottom - work.top) - h) / 2,
               w, h, SWP_NOZORDER | SWP_NOACTIVATE);
  const int r = int(12 * scale_);
  SetWindowRgn(hwnd_, CreateRoundRectRgn(0, 0, w + 1, h + 1, r * 2, r * 2), TRUE);
  Invalidate();
}

RectF UpdateWindow::ControlRect(Control id) const {
  return id == kLeft ? RectF(330, 318, 104, 40) : RectF(446, 313, 128, 50);
}

bool UpdateWindow::Enabled(Control id) const {
  const Stage s = CurrentStage();
  const bool busy = s == Stage::Verifying || s == Stage::Unpacking || s == Stage::Installing;
  if (id == kLeft) return !busy && !(cancel_.load() && s <= Stage::Downloading);
  std::wstring missing;
  return (s == Stage::Updated || s == Stage::UpToDate || s == Stage::Failed || s == Stage::Cancelled) &&
         IsInstalled(p_, &missing);
}

Control UpdateWindow::HitTest(float x, float y) const {
  for (Control id : {kLeft, kPlay}) {
    const RectF r = ControlRect(id);
    if (x >= r.X && x < r.X + r.Width && y >= r.Y && y < r.Y + r.Height && Enabled(id)) return id;
  }
  return kNone;
}

void UpdateWindow::Click(Control id) {
  const Stage s = CurrentStage();
  if (id == kLeft) {
    if (s <= Stage::Downloading) {
      cancel_ = true;  // the worker stops and reports Cancelled
      Invalidate();
    } else {
      DestroyWindow(hwnd_);
    }
  } else if (id == kPlay) {
    std::wstring error;
    if (!LaunchGame(p_, L"", &error)) {
      MessageBoxW(hwnd_, error.c_str(), L"GoldenEye 007", MB_OK | MB_ICONERROR);
      return;
    }
    Log(L"Update window: game started.");
    DestroyWindow(hwnd_);
  }
}

void UpdateWindow::PaintText(Graphics& g, const std::wstring& text, Font* font, uint32_t color, RectF rect,
                             StringAlignment align, bool wrap) {
  if (text.empty()) return;
  StringFormat format;
  format.SetAlignment(align);
  format.SetTrimming(wrap ? StringTrimmingWord : StringTrimmingEllipsisCharacter);
  if (!wrap) format.SetFormatFlags(StringFormatFlagsNoWrap);
  SolidBrush brush(Hex(color));
  g.DrawString(text.c_str(), -1, font, rect, &format, &brush);
}

void UpdateWindow::PaintStamp(Graphics& g, const wchar_t* text, float cx, float cy, float angle, BYTE alpha) {
  GraphicsState state = g.Save();
  g.TranslateTransform(cx, cy);
  g.RotateTransform(angle);
  RectF bounds;
  g.MeasureString(text, -1, stamp_.get(), PointF(0, 0), &bounds);
  const float w = bounds.Width + 16, h = bounds.Height + 4;
  Pen pen(Hex(ink::Red, alpha), 3);
  g.DrawRectangle(&pen, -w / 2, -h / 2, w, h);
  StringFormat center;
  center.SetAlignment(StringAlignmentCenter);
  center.SetLineAlignment(StringAlignmentCenter);
  SolidBrush brush(Hex(ink::Red, alpha));
  g.DrawString(text, -1, stamp_.get(), RectF(-w / 2, -h / 2, w, h), &center, &brush);
  g.Restore(state);
}

void UpdateWindow::PaintButton(Graphics& g, Control id, const wchar_t* text, bool enabled, bool primary, Font* font) {
  const RectF r = ControlRect(id);
  uint32_t back, fore, border;
  if (!enabled) {
    back = 0xE4DAC0, fore = 0xB2A585, border = 0xC8BA95;
  } else if (primary) {
    back = pressed_ == id ? 0xE3C2A9 : hover_ == id ? 0xEDD3BF : 0xF4E3D2, fore = ink::Red, border = ink::Red;
  } else {
    back = pressed_ == id ? 0xD1C29A : hover_ == id ? 0xDDD0AE : 0xEAE0C5, fore = ink::Text, border = 0x3D3322;
  }
  SolidBrush fill(Hex(back));
  g.FillRectangle(&fill, r.X, r.Y, r.Width, r.Height);
  Pen pen(Hex(border), primary && enabled ? 3.0f : 2.0f);
  g.DrawRectangle(&pen, r.X + 1, r.Y + 1, r.Width - 2, r.Height - 2);
  StringFormat center;
  center.SetAlignment(StringAlignmentCenter);
  center.SetLineAlignment(StringAlignmentCenter);
  center.SetFormatFlags(StringFormatFlagsNoWrap);
  SolidBrush brush(Hex(fore));
  g.DrawString(text, -1, font, RectF(r.X, r.Y + 1, r.Width, r.Height), &center, &brush);
}

void UpdateWindow::Paint(HDC dc) {
  Stage stage;
  std::wstring version, error;
  uint64_t done, total;
  {
    std::lock_guard<std::mutex> guard(shared_.lock);
    stage = shared_.stage, version = shared_.version, error = shared_.error;
    done = shared_.done, total = shared_.total;
  }
  RECT client;
  GetClientRect(hwnd_, &client);
  HDC memory = CreateCompatibleDC(dc);
  HBITMAP bitmap = CreateCompatibleBitmap(dc, client.right, client.bottom);
  HGDIOBJ old = SelectObject(memory, bitmap);
  {
    Graphics g(memory);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.ScaleTransform(scale_, scale_);
    LinearGradientBrush desk(RectF(0, 0, kW, kH), Hex(ink::DeskLight), Hex(ink::Desk), 60.0f);
    g.FillRectangle(&desk, RectF(-1, -1, kW + 2, kH + 2));
    GraphicsPath shadow;
    RoundedPath(shadow, kFolderX + 4, kFolderY + 7, kFolderW, kFolderH, 8);
    SolidBrush shadow_fill(Color(110, 0, 0, 0));
    g.FillPath(&shadow_fill, &shadow);
    GraphicsPath file_tab;
    RoundedPath(file_tab, kFolderX + 30, kFolderY - 22, 214, 30, 8);
    SolidBrush file_tab_fill(Hex(0xD0B87C));
    g.FillPath(&file_tab_fill, &file_tab);
    SolidBrush file_ink(Hex(0x5A4A2A));
    g.DrawString((std::wstring(L"FILE 584108A9  ") + kDot + L"  UPDATE").c_str(), -1, tag_.get(),
                 PointF(kFolderX + 44, kFolderY - 16), &file_ink);
    GraphicsPath board;
    RoundedPath(board, kFolderX, kFolderY, kFolderW, kFolderH, 8);
    LinearGradientBrush board_fill(RectF(kFolderX, kFolderY, kFolderW, kFolderH), Hex(ink::Manila),
                                   Hex(ink::ManilaDark), 80.0f);
    g.FillPath(&board_fill, &board);
    SolidBrush paper(Hex(ink::Paper));
    g.FillRectangle(&paper, kSheetX, kSheetY, kSheetW, kSheetH);
    Pen rule(Color(55, 150, 170, 200), 1);
    for (float y = kSheetY + 30; y < kSheetY + kSheetH - 6; y += 30) g.DrawLine(&rule, kSheetX, y, kSheetX + kSheetW, y);
    Pen margin(Color(70, 172, 28, 34), 1);
    g.DrawLine(&margin, kSheetX + 10, kSheetY, kSheetX + 10, kSheetY + kSheetH);
    Pen sheet_edge(Color(60, 60, 45, 20), 1);
    g.DrawRectangle(&sheet_edge, kSheetX, kSheetY, kSheetW, kSheetH);

    PaintText(g, L"GOLDENEYE 007", brand_.get(), ink::Text, RectF(50, 56, 400, 48));
    PaintText(g, std::wstring(L"PC CONVERSION  ") + kDot + L"  UPDATE  " + kDot + L"  THIS COPY V" + kVersion,
              tag_.get(), ink::Muted, RectF(56, 104, 400, 20));

    const std::wstring v = version.empty() ? L"" : L"V" + version;
    std::wstring title, phase, stats, detail;
    uint32_t phase_color = ink::Phase;
    float progress = -1;
    const wchar_t* stamp = nullptr;
    switch (stage) {
      case Stage::Waiting: title = L"RE: UPDATING YOUR GAME"; phase = L"WAITING FOR THE GAME TO CLOSE"; break;
      case Stage::Checking: title = L"RE: UPDATING YOUR GAME"; phase = L"ASKING GITHUB FOR THE LATEST RELEASE"; break;
      case Stage::Downloading:
        title = L"RE: UPDATING TO " + v;
        phase = L"DOWNLOADING";
        stats = Megabytes(done) + (total ? L" / " + Megabytes(total) : L"") + L" MB";
        progress = total ? float(double(done) / double(total)) : 0.0f;
        break;
      case Stage::Verifying: title = L"RE: UPDATING TO " + v; phase = L"CHECKING THE DOWNLOAD (SHA-256)"; progress = 1; break;
      case Stage::Unpacking: title = L"RE: UPDATING TO " + v; phase = L"UNPACKING"; progress = 1; break;
      case Stage::Installing: title = L"RE: UPDATING TO " + v; phase = L"INSTALLING"; progress = 1; break;
      case Stage::Updated:
        title = L"RE: UPDATED TO " + v;
        phase = L"READY FOR DUTY";
        phase_color = ink::Ok;
        detail = L"Press Play to start the new version.";
        stamp = L"APPROVED";
        break;
      case Stage::UpToDate:
        title = L"RE: NO NEWER VERSION";
        phase = L"UP TO DATE";
        phase_color = ink::Ok;
        detail = L"You have the latest version (v" + std::wstring(kVersion) + L").";
        break;
      case Stage::Failed:
        title = L"RE: THE UPDATE DID NOT COMPLETE";
        phase = L"UPDATE FAILED";
        phase_color = ink::Red;
        detail = error + L" Details: resources\\runtime\\logs\\setup.log";
        stamp = L"VOID";
        break;
      case Stage::Cancelled:
        title = L"RE: UPDATE CANCELLED";
        phase = L"NOTHING WAS CHANGED";
        phase_color = ink::Muted;
        break;
    }
    PaintText(g, title, title_.get(), ink::Text, RectF(56, 136, 520, 24));
    PaintText(g, phase, caps_.get(), phase_color, RectF(56, 182, 360, 22));
    PaintText(g, stats, small_.get(), ink::Muted, RectF(370, 182, 204, 22), StringAlignmentFar);
    if (progress >= 0) {
      Pen bar(Hex(ink::Text), 1.4f);
      g.DrawRectangle(&bar, 56.0f, 206.0f, 518.0f, 16.0f);
      const float width = 514.0f * std::min(1.0f, progress);
      if (width > 1) {
        HatchBrush fill(HatchStyleDarkUpwardDiagonal, Hex(ink::Text), Hex(0x3D3322));
        g.FillRectangle(&fill, 58.0f, 208.0f, width, 12.0f);
      }
    }
    if (detail.empty())
      detail = L"Only the program files change. Your saves, settings and imported game data are kept.";
    PaintText(g, detail, small_.get(), stage == Stage::Failed ? ink::Soft : ink::Muted, RectF(56, 232, 518, 66),
              StringAlignmentNear, true);
    if (stamp) PaintStamp(g, stamp, 500, 82, -8, 190);

    const bool cancelable = stage <= Stage::Downloading;
    PaintButton(g, kLeft, cancelable ? (cancel_ ? L"CANCELLING" : L"CANCEL") : L"CLOSE", Enabled(kLeft), false,
                button_.get());
    PaintButton(g, kPlay, L"PLAY", Enabled(kPlay), true, play_.get());
  }
  BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
  SelectObject(memory, old);
  DeleteObject(bitmap);
  DeleteDC(memory);
}

LRESULT CALLBACK UpdateWindow::Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  UpdateWindow* self = reinterpret_cast<UpdateWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (msg == WM_NCCREATE) {
    self = static_cast<UpdateWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  return self ? self->Handle(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT UpdateWindow::Handle(UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(hwnd_, &ps);
      Paint(dc);
      EndPaint(hwnd_, &ps);
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_DPICHANGED: ApplyScale(HIWORD(wp)); return 0;
    case WM_APP_STATE: {
      const Stage s = CurrentStage();
      if ((s == Stage::Updated || s == Stage::Failed) && GetForegroundWindow() != hwnd_) {
        FLASHWINFO flash = {sizeof(flash), hwnd_, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0};
        FlashWindowEx(&flash);
      }
      Invalidate();
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (!tracking_) {
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd_, 0};
        tracking_ = TrackMouseEvent(&track) != FALSE;
      }
      const Control hit = HitTest(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_);
      if (hit != hover_) hover_ = hit, Invalidate();
      return 0;
    }
    case WM_MOUSELEAVE:
      tracking_ = false;
      if (hover_ != kNone) hover_ = kNone, Invalidate();
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lp) == HTCLIENT) {
        SetCursor(LoadCursorW(nullptr, hover_ != kNone ? IDC_HAND : IDC_ARROW));
        return TRUE;
      }
      break;
    case WM_LBUTTONDOWN: {
      const Control hit = HitTest(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_);
      if (hit == kNone) {
        ReleaseCapture();
        SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        return 0;
      }
      pressed_ = hit;
      SetCapture(hwnd_);
      Invalidate();
      return 0;
    }
    case WM_LBUTTONUP: {
      const Control was = pressed_;
      pressed_ = kNone;
      ReleaseCapture();
      const Control hit = HitTest(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_);
      if (was != kNone && was == hit) Click(hit);
      Invalidate();
      return 0;
    }
    case WM_KEYDOWN:
      if (wp == VK_ESCAPE && Enabled(kLeft)) Click(kLeft);
      if (wp == VK_RETURN && Enabled(kPlay)) Click(kPlay);
      return 0;
    case WM_CLOSE:
      if (Enabled(kLeft)) {
        if (CurrentStage() <= Stage::Downloading) cancel_ = true;
        else DestroyWindow(hwnd_);
      }
      return 0;
    case WM_DESTROY:
      cancel_ = true;
      if (worker_.joinable()) worker_.join();
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd_, msg, wp, lp);
}

int UpdateWindow::Run(HINSTANCE instance) {
  ULONG_PTR token = 0;
  GdiplusStartupInput input;
  if (GdiplusStartup(&token, &input, nullptr) != Ok) return 1;
  const wchar_t* type = L"Courier New";
  brand_ = MakeFont(L"Arial Black", 24, FontStyleRegular);
  tag_ = MakeFont(type, 9, FontStyleBold);
  title_ = MakeFont(type, 11, FontStyleBold);
  caps_ = MakeFont(type, 9.5f, FontStyleBold);
  small_ = MakeFont(L"Segoe UI", 9.75f, FontStyleRegular);
  button_ = MakeFont(type, 9.5f, FontStyleBold);
  play_ = MakeFont(type, 14, FontStyleBold);
  stamp_ = MakeFont(L"Arial Black", 16, FontStyleRegular);
  icon_ = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
  WNDCLASSEXW wc = {sizeof(wc)};
  wc.style = CS_DROPSHADOW;
  wc.lpfnWndProc = Proc;
  wc.hInstance = instance;
  wc.hIcon = icon_;
  wc.hIconSm = icon_;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = kClassName;
  RegisterClassExW(&wc);
  hwnd_ = CreateWindowExW(WS_EX_APPWINDOW, kClassName, L"GoldenEye 007 Update", WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX,
                          0, 0, 100, 100, nullptr, nullptr, instance, this);
  if (!hwnd_) return 1;
  ApplyScale(GetDpiForWindow(hwnd_));
  ShowWindow(hwnd_, SW_SHOWNORMAL);
  SetForegroundWindow(hwnd_);
  ::UpdateWindow(hwnd_);
  worker_ = std::thread([this] { Work(); });
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  const Stage last = CurrentStage();
  const int code = last == Stage::Updated || last == Stage::UpToDate ? 0 : 1;
  brand_.reset(), tag_.reset(), title_.reset(), caps_.reset(), small_.reset(), button_.reset(), play_.reset();
  stamp_.reset();
  GdiplusShutdown(token);
  return code;
}

}  // namespace

int RunUpdateWindow(HINSTANCE instance, const Paths& p) {
  Log(std::wstring(L"Update opened (this copy v") + kVersion + L")");
  UpdateWindow window(p);
  return window.Run(instance);
}

}  // namespace ge
