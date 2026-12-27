// GoldenEye 007 XBLA PC Recomp - launcher: paths, install state, package
// detection and import, settings and extras. No window code here (setup_window.cpp).
#include "launcher.h"

#include <bcrypt.h>
#include <netfw.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <random>
#include <set>

#include "../../src/ge_fw_ports.h"
#include "resource.h"
#include "stfs.h"

namespace ge {

const char* const kMarkerName = ".ge-import-ok";

namespace {

// The port is a static recompilation of one specific build of the game
// program: its code is compiled into the game exe and the package supplies
// the data that build expects. Only a package carrying that exact build works.
constexpr uint32_t kTitleId = 0x584108A9;
constexpr uint32_t kContentType = 0x000D0000;  // Xbox LIVE Arcade title
constexpr const char* kXexSha256 = "00B9197180CB044142DD78F2591FF721B1884F1B87ACA5B566A325770054B8FA";
const wchar_t* const kRequiredGameFiles[] = {L"default.xex", L"ArcadeInfo.xml", L"music.xwb", L"sfx.xwb",
                                             L"files\\loc\\english\\title\\default.str"};
const wchar_t* const kRuntimeFiles[] = {L"GoldenEye 007.exe", L"rexruntime.dll", L"rexgpu-xenos.dll",
                                        L"msvcp140.dll", L"vcruntime140.dll", L"vcruntime140_1.dll"};
const wchar_t* const kShortcutName = L"GoldenEye 007.lnk";
const wchar_t* const kShortcutDescription = L"GoldenEye 007 (XBLA PC Recomp)";

// Folder searches stay small: a few levels below the starting folder and a
// bounded number of entries, so a dropped drive root cannot stall setup.
constexpr int kSearchDepth = 6;
constexpr int kSearchEntryLimit = 20000;
constexpr int kHeaderCheckLimit = 400;

// Saves replaced when the saves folder is changed go to <folder>\saves-backup <date>.
const wchar_t* const kBackupPrefix = L"saves-backup ";

fs::path g_log_dir;

bool FileExists(const fs::path& path) {
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const fs::path& path) {
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

uint64_t FileSize(const fs::path& path) {
  WIN32_FILE_ATTRIBUTE_DATA data = {};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
  return (uint64_t(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
}

uint32_t BE32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

// --------------------------------------------------------------- SHA-256 --
class Sha256 {
 public:
  Sha256() {
    if (BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0)
      BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0);
  }
  ~Sha256() {
    if (hash_) BCryptDestroyHash(hash_);
    if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
  }
  void Add(const uint8_t* data, size_t size) {
    if (hash_) BCryptHashData(hash_, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0);
  }
  std::string Hex() {
    uint8_t digest[32] = {};
    if (!hash_ || BCryptFinishHash(hash_, digest, sizeof(digest), 0) != 0) return {};
    char text[65] = {};
    for (int i = 0; i < 32; ++i) snprintf(text + i * 2, 3, "%02X", digest[i]);
    return text;
  }

 private:
  BCRYPT_ALG_HANDLE algorithm_ = nullptr;
  BCRYPT_HASH_HANDLE hash_ = nullptr;
};

std::string HashFile(const fs::path& path) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (file == INVALID_HANDLE_VALUE) return {};
  Sha256 sha;
  std::vector<uint8_t> buffer(1 << 20);
  DWORD got = 0;
  while (ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) && got > 0)
    sha.Add(buffer.data(), got);
  CloseHandle(file);
  return sha.Hex();
}

// ------------------------------------------------------- embedded files --
std::string LoadText(int id) {
  HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));  // RT_RCDATA
  if (!found) return {};
  HGLOBAL loaded = LoadResource(nullptr, found);
  const char* data = loaded ? static_cast<const char*>(LockResource(loaded)) : nullptr;
  return data ? std::string(data, SizeofResource(nullptr, found)) : std::string();
}

std::vector<std::string> SplitLines(const std::string& text) {
  std::vector<std::string> lines;
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    lines.push_back(line);
    start = end + 1;
  }
  return lines;
}

bool ReadAll(const fs::path& path, std::string* out) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  const uint64_t size = FileSize(path);
  out->resize(static_cast<size_t>(size));
  DWORD got = 0;
  const bool ok = size == 0 || (ReadFile(file, out->data(), static_cast<DWORD>(size), &got, nullptr) && got == size);
  CloseHandle(file);
  return ok;
}

// Written to a temporary file first, then moved over the target, so a
// failure never leaves a half-written file behind.
bool WriteAll(const fs::path& path, const std::string& data) {
  const fs::path temp = path.wstring() + L".tmp";
  HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const bool ok = data.empty() ||
                  (WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
                   written == data.size());
  CloseHandle(file);
  if (!ok || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temp.c_str());
    return false;
  }
  return true;
}

// ------------------------------------------------------------ menu text --
// Rewrites a few Xbox LIVE Arcade strings in files\loc\english\title\default.str
// so the menus read right on PC (ported from the earlier Patch-MenuText.ps1):
//   ACHIEVEMENTS -> PC SETTINGS, View your achievements -> PC graphics & controls,
//   RETURN TO ARCADE -> EXIT GAME, System Link -> LAN or Virtual LAN,
//   CREATE/JOIN SYSTEM LINK GAME: -> CREATE LAN GAME: / JOIN LAN OR VIRTUAL LAN GAME:
// The file is an LSB2 string bank: (u16 id, u32 offset in UTF-16 characters)
// entries, then one block of NUL-terminated UTF-16BE strings. Every original
// string is checked before anything is written, so another build's file is left
// alone, and an already patched file is recognised.
std::wstring PatchMenuText(const fs::path& assets) {
  const fs::path path = assets / L"files\\loc\\english\\title\\default.str";
  std::string bytes;
  if (!ReadAll(path, &bytes)) return L"menu text: default.str not found";
  constexpr int kBlobStart = 3198;
  struct Text {
    int entry;
    std::wstring text;
    int at = 0;
  };
  struct Region {
    int start;
    std::vector<Text> old_texts, new_texts;
    int size = 0;
  };
  std::vector<Region> regions = {
      {10618, {{2274, L"ACHIEVEMENTS\n"}}, {{2274, L"PC SETTINGS\n"}}},
      {10714, {{2292, L"RETURN TO ARCADE\n"}}, {{2292, L"EXIT GAME\n"}}},
      {19510, {{3096, L"View your achievements"}}, {{3096, L"PC graphics & controls"}}},
      {10860,
       {{2328, L"CREATE SYSTEM LINK GAME:"}, {2334, L"JOIN SYSTEM LINK GAME:"}},
       {{2328, L"CREATE LAN GAME:"}, {2334, L"JOIN LAN OR VIRTUAL LAN GAME:"}}},
      {12628, {{2688, L"System Link"}, {2694, L"Xbox Live"}}, {{2688, L"LAN or Virtual LAN"}, {2694, L""}}},
  };
  auto encoded = [](const std::wstring& text) {
    std::string out;
    for (wchar_t c : text + L'\0') {
      out.push_back(static_cast<char>((c >> 8) & 0xFF));
      out.push_back(static_cast<char>(c & 0xFF));
    }
    return out;
  };
  auto text_at = [&](int offset, const std::wstring& text) {
    const std::string want = encoded(text);
    return offset + want.size() <= bytes.size() && bytes.compare(offset, want.size(), want) == 0;
  };
  auto entry_offset = [&](int entry) {
    if (entry + 6 > static_cast<int>(bytes.size())) return -1;
    return static_cast<int>(BE32(reinterpret_cast<const uint8_t*>(bytes.data()) + entry + 2));
  };
  bool all_old = true, all_new = true;
  for (Region& region : regions) {
    int at = region.start;
    for (Text& t : region.old_texts) {
      if (!text_at(at, t.text) || entry_offset(t.entry) != (at - kBlobStart) / 2) all_old = false;
      at += static_cast<int>(encoded(t.text).size());
    }
    region.size = at - region.start;
    at = region.start;
    for (Text& t : region.new_texts) {
      t.at = at;
      if (!text_at(at, t.text) || entry_offset(t.entry) != (at - kBlobStart) / 2) all_new = false;
      at += static_cast<int>(encoded(t.text).size());
    }
    if (at - region.start > region.size) return L"menu text: replacement does not fit";
  }
  if (all_new) return L"menu text: already patched";
  if (!all_old) return L"menu text: not the expected build, left unchanged";
  for (const Region& region : regions) {
    std::fill(bytes.begin() + region.start, bytes.begin() + region.start + region.size, '\0');
    for (const Text& t : region.new_texts) {
      const std::string data = encoded(t.text);
      std::copy(data.begin(), data.end(), bytes.begin() + t.at);
      const uint32_t offset = static_cast<uint32_t>((t.at - kBlobStart) / 2);
      for (int k = 0; k < 4; ++k) bytes[t.entry + 2 + k] = static_cast<char>((offset >> (24 - 8 * k)) & 0xFF);
    }
  }
  return WriteAll(path, bytes) ? L"menu text: patched 7 strings" : L"menu text: could not write default.str";
}

// --------------------------------------------------------- folder search --
struct Search {
  int entries = 0;
  int headers = 0;
};

void FindPackages(const fs::path& folder, int depth, Search& search, std::vector<Source>& out) {
  if (depth > kSearchDepth) return;
  std::error_code ec;
  fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec);
  std::vector<fs::path> subfolders;
  for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
    if (++search.entries > kSearchEntryLimit) return;
    const fs::directory_entry& entry = *it;
    std::error_code type_ec;
    if (entry.is_symlink(type_ec)) continue;  // never follow links out of the folder
    if (entry.is_directory(type_ec)) {
      subfolders.push_back(entry.path());
    } else if (entry.is_regular_file(type_ec) && search.headers < kHeaderCheckLimit) {
      const uint64_t size = entry.file_size(type_ec);
      if (size < 0xC000) continue;
      ++search.headers;
      std::wstring why;
      uint64_t bytes = 0;
      if (CheckPackageHeader(entry.path(), &why, &bytes)) out.push_back({SourceKind::Package, entry.path(), bytes});
    }
  }
  for (const fs::path& sub : subfolders) FindPackages(sub, depth + 1, search, out);
}

void AddUnique(std::vector<Source>& list, const Source& source) {
  for (const Source& s : list) {
    if (s.kind == source.kind && SameFile(s.path, source.path)) return;
  }
  list.push_back(source);
}

uint64_t FolderBytes(const fs::path& folder) {
  uint64_t total = 0;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
       !ec && it != end; it.increment(ec)) {
    std::error_code type_ec;
    if (it->is_regular_file(type_ec)) total += it->file_size(type_ec);
  }
  return total;
}

std::wstring UnreachableText(const fs::path& install, const fs::path& saves) {
  return L"Your previous install in " + install.wstring() + L" keeps its saves in\n\n" + saves.wstring() +
         L"\n\nwhich can't be found right now, so they were not carried over. Connect the drive it is on, then choose that "
         L"folder for your saves in setup.";
}

// ------------------------------------------------------------------ copy --
// Copies one file in 1 MB pieces so a cancel is noticed quickly.
bool CopyOne(const fs::path& from, const fs::path& to, const std::atomic<bool>* cancel,
             const std::function<void(uint64_t)>& progress) {
  HANDLE in = CreateFileW(from.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                          FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (in == INVALID_HANDLE_VALUE) return false;
  HANDLE out = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (out == INVALID_HANDLE_VALUE) {
    CloseHandle(in);
    return false;
  }
  std::vector<uint8_t> buffer(1 << 20);
  bool ok = true;
  while (ok) {
    DWORD got = 0, written = 0;
    if (!ReadFile(in, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
      ok = false;  // a read error is not the end of the file
      break;
    }
    if (got == 0) break;
    ok = WriteFile(out, buffer.data(), got, &written, nullptr) && written == got;
    if (progress) progress(got);
    if (cancel && cancel->load()) ok = false;
  }
  // The copy keeps its date: saves are compared by when they were last written.
  FILETIME modified = {};
  if (ok && GetFileTime(in, nullptr, nullptr, &modified)) SetFileTime(out, nullptr, nullptr, &modified);
  CloseHandle(in);
  CloseHandle(out);
  if (!ok) DeleteFileW(to.c_str());
  return ok;
}

bool AllHex(const std::wstring& name) {
  return !name.empty() && std::all_of(name.begin(), name.end(), [](wchar_t c) { return c < 128 && isxdigit(c); });
}

// When the newest save in a saves folder was written (0: it holds none). The
// game keeps saves below a folder named after the player's 16-digit profile id,
// so other files in a folder the player shares with something else don't count.
uint64_t NewestSave(const fs::path& userdata) {
  uint64_t newest = 0;
  std::error_code ec;
  for (fs::directory_iterator top(userdata, fs::directory_options::skip_permission_denied, ec), end; !ec && top != end;
       top.increment(ec)) {
    const std::wstring name = top->path().filename().wstring();
    std::error_code type_ec;
    if (name.size() != 16 || !AllHex(name) || !top->is_directory(type_ec)) continue;
    std::error_code walk_ec;
    for (fs::recursive_directory_iterator it(top->path(), fs::directory_options::skip_permission_denied, walk_ec), stop;
         !walk_ec && it != stop; it.increment(walk_ec)) {
      WIN32_FILE_ATTRIBUTE_DATA data = {};
      if (!GetFileAttributesExW(it->path().c_str(), GetFileExInfoStandard, &data) ||
          (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        continue;
      newest = std::max(newest, (uint64_t(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime);
    }
  }
  return newest;
}

// "12 October 2026, 21:05" in the player's own format and time zone.
std::wstring DateText(uint64_t file_time) {
  const FILETIME utc = {DWORD(file_time), DWORD(file_time >> 32)};
  SYSTEMTIME system = {}, local = {};
  if (!FileTimeToSystemTime(&utc, &system) || !SystemTimeToTzSpecificLocalTime(nullptr, &system, &local)) return L"?";
  wchar_t date[80] = {}, time[80] = {};
  GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &local, nullptr, date, 80, nullptr);
  GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, time, 80);
  return std::wstring(date) + L", " + time;
}

bool SameContent(const fs::path& a, const fs::path& b) {
  if (FileSize(a) != FileSize(b)) return false;
  const std::string hash = HashFile(a);
  return !hash.empty() && hash == HashFile(b);
}

// A previous install's saves and settings, copied into resources\userdata
// only when this folder has none yet (cache folders are left behind).
// *warning says what could not be carried over.
std::wstring MigrateUserData(const Paths& p, const fs::path& from, std::wstring* warning) {
  std::error_code ec;
  fs::create_directories(p.userdata, ec);
  bool have_saves = false;
  for (fs::directory_iterator it(p.userdata, ec), end; !ec && it != end; it.increment(ec)) {
    if (_wcsicmp(it->path().filename().c_str(), L"cache") != 0 &&
        _wcsicmp(it->path().filename().c_str(), L"ge.toml") != 0)
      have_saves = true;
  }
  int copied = 0;
  const fs::path saves = UserDataIn(from);  // that install's chosen saves folder, if it had one
  int failed = 0;
  if (!have_saves && !DirExists(saves) && !SameFile(saves, from / L"userdata")) *warning = UnreachableText(from, saves);
  if (!have_saves && DirExists(saves)) {
    for (fs::recursive_directory_iterator it(saves, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
      const fs::path relative = it->path().lexically_relative(saves);
      if (!relative.empty() && _wcsicmp(relative.begin()->c_str(), L"cache") == 0) {
        if (it->is_directory()) it.disable_recursion_pending();
        continue;
      }
      const fs::path target = p.userdata / relative;
      std::error_code item_ec;
      if (it->is_directory(item_ec)) {
        fs::create_directories(target, item_ec);
      } else if (it->is_regular_file(item_ec) && !FileExists(target)) {
        fs::create_directories(target.parent_path(), item_ec);
        if (CopyOne(it->path(), target, nullptr, nullptr)) {
          ++copied;
        } else {
          ++failed;
          Log(L"Could not carry over " + it->path().wstring());
        }
      }
    }
    if (ec || failed)
      *warning = L"Not all of your saves could be carried over from " + saves.wstring() +
                 L". They are still there, unchanged. Details: resources\\runtime\\logs\\setup.log";
  }
  bool settings = false;
  if (!FileExists(p.config)) {
    for (const fs::path& old : {from / L"ge.toml", saves / L"ge.toml"}) {
      if (FileExists(old) && CopyOne(old, p.config, nullptr, nullptr)) {
        settings = true;
        break;
      }
    }
  }
  Log(L"Carried over from " + from.wstring() + L": " + std::to_wstring(copied) + L" save files" +
      (settings ? L" and ge.toml" : L""));
  if (copied == 0 && !settings) return L"";
  if (copied > 0 && settings) return L"Your saves and settings were carried over from your previous install.";
  return copied > 0 ? L"Your saves were carried over from your previous install."
                    : L"Your settings were carried over from your previous install.";
}

std::wstring Stats(int files, int total_files, uint64_t done, uint64_t total) {
  return std::to_wstring(files) + L" of " + std::to_wstring(total_files) + L" files  ·  " +
         FormatMB(done) + L" of " + FormatMB(total);
}

}  // namespace

// ================================================================ paths ==
namespace {
// The folder named in <resources>\userdata-location.txt; empty when there is none.
fs::path ReadUserDataPointer(const fs::path& resources) {
  HANDLE file = CreateFileW((resources / L"userdata-location.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return {};
  char buffer[4096] = {};
  DWORD got = 0;
  ReadFile(file, buffer, sizeof(buffer) - 1, &got, nullptr);
  CloseHandle(file);
  std::string line(buffer, got);
  if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF) line.erase(0, 3);  // BOM
  const size_t end = line.find_first_of("\r\n");
  if (end != std::string::npos) line.resize(end);
  while (!line.empty() && line.back() == ' ') line.pop_back();
  return line.empty() ? fs::path() : fs::path(Widen(line));
}

bool IsInside(const fs::path& path, const fs::path& folder) {
  std::error_code ec;
  const std::wstring a = fs::weakly_canonical(path, ec).wstring() + L"\\";
  const std::wstring b = fs::weakly_canonical(folder, ec).wstring() + L"\\";
  return a.size() >= b.size() && _wcsnicmp(a.c_str(), b.c_str(), b.size()) == 0;
}
}  // namespace

fs::path UserDataIn(const fs::path& resources) {
  const fs::path custom = ReadUserDataPointer(resources);
  return custom.empty() ? resources / L"userdata" : custom;
}

bool UserDataMissing(const Paths& p) { return p.custom_userdata && !DirExists(p.userdata); }

std::wstring UserDataMissingText(const Paths& p) {
  return L"GoldenEye 007 can't find your saves and settings folder:\n\n" + p.userdata.wstring() +
         L"\n\nConnect the drive it is on, or choose another folder for your saves.";
}

bool SetUserDataLocation(Paths& p, const fs::path& folder, const AskSaves& ask, std::wstring* message) {
  const fs::path target = folder.empty() ? p.resources / L"userdata" : fs::path(folder).make_preferred();
  if (!folder.empty()) {
    if (!target.is_absolute()) return *message = L"Choose a full folder path for your saves.", false;
    if (IsInside(target, p.runtime) || IsInside(target, p.assets) || IsInside(p.resources, target) ||
        IsInside(target, p.staging) || IsInside(target, p.previous) || IsInside(target, p.resources / L".update"))
      return *message = L"That folder holds the game itself. Choose a folder of its own for your saves.", false;
    if (IsInside(target, p.userdata) && !SameFile(target, p.userdata))
      return *message = L"That folder is inside your current saves folder. Choose one outside " + p.userdata.wstring() + L".",
             false;
  }
  std::error_code ec;
  fs::create_directories(target, ec);
  const fs::path probe = target / L".ge-write-test";
  HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
  if (file == INVALID_HANDLE_VALUE)
    return *message = L"GoldenEye 007 can't write to " + target.wstring() + L". Choose a folder you can save files in.",
           false;
  CloseHandle(file);
  DeleteFileW(probe.c_str());

  // What is there now (not the caches, which rebuild themselves, nor earlier backups).
  struct Item {
    fs::path from, to;
    fs::path fresh;       // the finished copy, beside `to` until everything is copied
    fs::path backup;      // where the file already at `to` went
    bool placed = false;
  };
  std::vector<Item> items;
  int copied = 0;
  bool kept_there = false;
  fs::path backup_folder;
  const bool old_reachable = DirExists(p.userdata);
  if (!SameFile(target, p.userdata) && old_reachable) {
    auto unreadable = [&]() {
      Log(L"Saves folder: could not read all of " + p.userdata.wstring());
      *message = L"Your saves in " + p.userdata.wstring() + L" could not all be read, so nothing was changed. " +
                 L"They are still in use there.";
      return false;
    };
    ec.clear();
    for (fs::recursive_directory_iterator it(p.userdata, ec), end; it != end; it.increment(ec)) {
      if (ec) break;
      const fs::path relative = it->path().lexically_relative(p.userdata);
      const std::wstring top = relative.empty() ? L"" : relative.begin()->wstring();
      if (_wcsicmp(top.c_str(), L"cache") == 0 || _wcsicmp(top.c_str(), L"native_shaders") == 0 ||
          top.rfind(kBackupPrefix, 0) == 0) {
        if (it->is_directory()) it.disable_recursion_pending();
        continue;
      }
      std::error_code item_ec;
      if (it->is_regular_file(item_ec)) items.push_back({it->path(), target / relative});
    }
    if (ec) return unreadable();

    // Both folders hold saves, and not the same ones: which are used from now on?
    const uint64_t saves_now = NewestSave(p.userdata), saves_there = NewestSave(target);
    bool use_there = false;
    if (saves_there) {
      if (!saves_now) {
        use_there = true;  // a new copy pointed at the player's existing saves
      } else {
        bool differ = false;
        for (const Item& item : items) {
          const std::wstring top = item.to.lexically_relative(target).begin()->wstring();
          if (top.size() == 16 && AllHex(top) && !(FileExists(item.to) && SameContent(item.from, item.to))) differ = true;
        }
        if (differ) {
          use_there = saves_there > saves_now;
          if (ask) {
            const std::wstring question =
                L"Both folders hold saves:\n\nIn use now (" + DateText(saves_now) + L"):\n" + p.userdata.wstring() +
                L"\n\nAlready in the new folder (" + DateText(saves_there) + L"):\n" + target.wstring() +
                L"\n\nKeep the saves you use now?\n\nYes: they are copied over, and the ones already there are kept in a "
                L"backup folder beside them.\nNo: the ones already in the new folder are used instead.\n"
                L"Cancel: nothing is changed.";
            const int answer = ask(question, !use_there);
            if (answer < 0) return *message = L"", false;
            use_there = answer == 0;
          }
          Log(L"Saves folder: both hold saves (now " + DateText(saves_now) + L", there " + DateText(saves_there) +
              L"); using " + (use_there ? L"the ones there" : L"the current ones"));
        }
      }
    }
    kept_there = use_there;
    if (use_there) {
      // Their saves and settings as they are; only what is missing there is added.
      std::vector<Item> missing;
      for (const Item& item : items) {
        const std::wstring top = item.to.lexically_relative(target).begin()->wstring();
        const bool save = top.size() == 16 && AllHex(top);
        if (!save && !FileExists(item.to)) missing.push_back(item);
      }
      items = missing;
    } else {
      items.erase(std::remove_if(items.begin(), items.end(),
                                 [](const Item& i) { return FileExists(i.to) && SameContent(i.from, i.to); }),
                  items.end());
    }

    // Every file is copied in full before anything in the new folder changes,
    // so a file that can't be read or written leaves both folders as they were.
    auto undo = [&]() {
      for (auto it = items.rbegin(); it != items.rend(); ++it) {
        if (it->placed) DeleteFileW(it->to.c_str());
        if (!it->backup.empty()) MoveFileExW(it->backup.c_str(), it->to.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (!it->fresh.empty()) DeleteFileW(it->fresh.c_str());
      }
      if (!backup_folder.empty()) {
        std::error_code remove_ec;
        std::vector<fs::path> dirs{backup_folder};
        for (fs::recursive_directory_iterator it(backup_folder, remove_ec), end; !remove_ec && it != end; it.increment(remove_ec))
          if (it->is_directory(remove_ec)) dirs.push_back(it->path());
        for (auto d = dirs.rbegin(); d != dirs.rend(); ++d) RemoveDirectoryW(d->c_str());  // empty ones only
      }
    };
    auto failed = [&](const fs::path& file) {
      const DWORD error = GetLastError();
      undo();
      Log(L"Saves folder: could not copy " + file.wstring() + L" (error " + std::to_wstring(error) + L"); nothing was changed");
      *message = L"This file could not be copied, so your saves folder was not changed:\n\n" + file.wstring() +
                 L"\n\nYour saves are still used from " + p.userdata.wstring() + L". Close anything using them and try again.";
      return false;
    };
    for (Item& item : items) {
      std::error_code item_ec;
      fs::create_directories(item.to.parent_path(), item_ec);
      const fs::path fresh = item.to.wstring() + L".ge-new";
      if (!CopyOne(item.from, fresh, nullptr, nullptr)) return failed(item.from);
      item.fresh = fresh;
    }
    for (Item& item : items) {
      if (FileExists(item.to)) {
        if (backup_folder.empty()) {
          SYSTEMTIME now;
          GetLocalTime(&now);
          wchar_t stamp[64];
          swprintf(stamp, 64, L"%ls%04d-%02d-%02d %02d%02d%02d", kBackupPrefix, now.wYear, now.wMonth, now.wDay, now.wHour,
                   now.wMinute, now.wSecond);
          backup_folder = target / stamp;
        }
        const fs::path backup = backup_folder / item.to.lexically_relative(target);
        std::error_code item_ec;
        fs::create_directories(backup.parent_path(), item_ec);
        if (!MoveFileExW(item.to.c_str(), backup.c_str(), 0)) return failed(item.to);
        item.backup = backup;
      }
      if (!MoveFileExW(item.fresh.c_str(), item.to.c_str(), MOVEFILE_WRITE_THROUGH)) return failed(item.to);
      item.fresh.clear();
      item.placed = true;
      ++copied;
    }
  }
  if (folder.empty()) {
    DeleteFileW(p.userdata_pointer.c_str());
  } else {
    const std::string line = Narrow(target.wstring()) + "\r\n";
    HANDLE out = CreateFileW(p.userdata_pointer.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                             nullptr);
    DWORD written = 0;
    const bool ok = out != INVALID_HANDLE_VALUE && WriteFile(out, line.data(), DWORD(line.size()), &written, nullptr) &&
                    written == line.size();
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!ok) return *message = L"Could not record the saves folder in resources (is the folder read-only?).", false;
  }
  const fs::path from = p.userdata;
  p.userdata = target;
  p.custom_userdata = !folder.empty();
  p.config = p.userdata / L"ge.toml";
  Log(L"Saves and settings folder: " + target.wstring() + L" (" + std::to_wstring(copied) + L" files copied from " +
      from.wstring() + L")");
  if (kept_there) {
    *message = L"The saves already in " + target.wstring() + L" are used from now on. The ones in " + from.wstring() +
               L" were left as they were.";
  } else if (copied) {
    *message = L"Your saves and settings were copied to " + target.wstring() + L". The old copy in " + from.wstring() +
               L" was left as it was.";
  } else {
    *message = L"Saves and settings will be kept in " + target.wstring() + L".";
  }
  if (!backup_folder.empty())
    *message += L"\n\nWhat was in the new folder before is kept in:\n" + backup_folder.wstring();
  if (!old_reachable && !SameFile(target, from)) {
    Log(L"The old saves folder can't be found: " + from.wstring());
    *message += L"\n\nYour earlier saves are in " + from.wstring() +
                L", which can't be found right now, so they were not copied. Connect the drive it is on and choose that "
                L"folder in setup to use them again.";
  }
  return true;
}

Paths MakePaths() {
  std::vector<wchar_t> buffer(32768);
  const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
  Paths p;
  p.launcher = fs::path(std::wstring(buffer.data(), length));
  p.root = p.launcher.parent_path();
  p.resources = p.root / L"resources";
  p.runtime = p.resources / L"runtime";
  p.game_exe = p.runtime / L"GoldenEye 007.exe";
  p.assets = p.resources / L"assets";
  p.userdata_pointer = p.resources / L"userdata-location.txt";
  p.userdata = UserDataIn(p.resources);
  p.custom_userdata = !ReadUserDataPointer(p.resources).empty();
  p.config = p.userdata / L"ge.toml";
  p.logs = p.runtime / L"logs";
  p.staging = p.resources / L".import";
  p.previous = p.resources / L".assets-previous";
  return p;
}

// ================================================================== log ==
void LogTo(const fs::path& logs_dir) { g_log_dir = logs_dir; }

void Log(const std::wstring& line) {
  if (g_log_dir.empty()) return;
  std::error_code ec;
  fs::create_directories(g_log_dir, ec);
  const fs::path file = g_log_dir / L"setup.log";
  if (FileSize(file) > (1u << 20)) MoveFileExW(file.c_str(), (g_log_dir / L"setup.old.log").c_str(), MOVEFILE_REPLACE_EXISTING);
  SYSTEMTIME now;
  GetLocalTime(&now);
  char stamp[64];
  snprintf(stamp, sizeof(stamp), "%04d-%02d-%02d %02d:%02d:%02d  ", now.wYear, now.wMonth, now.wDay, now.wHour,
           now.wMinute, now.wSecond);
  const std::string text = stamp + Narrow(line) + "\r\n";
  HANDLE handle = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
  CloseHandle(handle);
}

// ================================================================ state ==
bool IsInstalled(const Paths& p, std::wstring* missing) {
  for (const wchar_t* name : kRuntimeFiles) {
    if (!FileExists(p.runtime / name)) {
      *missing = L"resources\\runtime\\" + std::wstring(name);
      return false;
    }
  }
  if (!FileExists(p.assets / kMarkerName)) {
    *missing = L"resources\\assets (no finished import)";
    return false;
  }
  for (const wchar_t* name : kRequiredGameFiles) {
    if (!FileExists(p.assets / name)) {
      *missing = L"resources\\assets\\" + std::wstring(name);
      return false;
    }
  }
  return true;
}

void RecoverInterruptedSwap(const Paths& p) {
  if (!DirExists(p.previous)) return;
  if (!FileExists(p.assets / kMarkerName) && FileExists(p.previous / kMarkerName)) {
    std::error_code ec;
    if (DirExists(p.assets)) fs::remove_all(p.assets, ec);
    if (MoveFileExW(p.previous.c_str(), p.assets.c_str(), 0)) Log(L"Restored resources\\assets from an interrupted import.");
    return;
  }
  if (FileExists(p.assets / kMarkerName)) {
    std::error_code ec;
    fs::remove_all(p.previous, ec);
  }
}

bool GameRunning(const Paths& p) {
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return false;
  PROCESSENTRY32W entry = {sizeof(entry)};
  bool running = false;
  for (BOOL more = Process32FirstW(snapshot, &entry); more && !running; more = Process32NextW(snapshot, &entry)) {
    if (_wcsicmp(entry.szExeFile, L"GoldenEye 007.exe") != 0) continue;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
    if (!process) continue;
    wchar_t image[32768];
    DWORD size = 32768;
    if (QueryFullProcessImageNameW(process, 0, image, &size) && _wcsicmp(image, p.game_exe.c_str()) == 0)
      running = true;
    CloseHandle(process);
  }
  CloseHandle(snapshot);
  return running;
}

// ============================================================== sources ==
std::wstring Describe(const Source& s) {
  if (s.kind == SourceKind::PreviousInstall) return L"Previous install: " + s.path.wstring();
  if (s.kind == SourceKind::Extracted) return L"Extracted folder: " + s.path.wstring();
  return s.path.wstring();
}

fs::path SourceData(const Source& s) { return s.kind == SourceKind::Extracted ? s.path : s.path / L"assets"; }

bool CheckPackageHeader(const fs::path& file, std::wstring* why, uint64_t* bytes) {
  HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    *why = L"The selected file could not be opened.";
    return false;
  }
  uint8_t header[0x1000] = {};
  DWORD got = 0;
  LARGE_INTEGER size = {};
  const bool read = GetFileSizeEx(handle, &size) && ReadFile(handle, header, sizeof(header), &got, nullptr);
  CloseHandle(handle);
  *bytes = static_cast<uint64_t>(size.QuadPart);
  if (!read || got < sizeof(header) || size.QuadPart < 0xC000) {
    *why = L"This file is too small to be an Xbox 360 package.";
    return false;
  }
  if (memcmp(header, "LIVE", 4) != 0 && memcmp(header, "PIRS", 4) != 0 && memcmp(header, "CON ", 4) != 0) {
    *why = L"This is not an Xbox 360 package. Choose the GoldenEye 007 package file itself (30BA9271...).";
    return false;
  }
  const uint32_t title = BE32(header + 0x360);
  if (title != kTitleId) {
    wchar_t text[160];
    swprintf(text, 160, L"This package is for a different game (title ID %08X). GoldenEye 007 is 584108A9.", title);
    *why = text;
    return false;
  }
  if (BE32(header + 0x344) != kContentType) {
    *why = L"This GoldenEye 007 package is not the game itself (it may be a title update, save or theme).";
    return false;
  }
  return true;
}

bool CheckPreviousInstall(const fs::path& folder, fs::path* game_dir, uint64_t* bytes) {
  // A previous release folder, its Game folder (0.4.41 to 0.9.x), or another
  // copy of this release (its resources folder).
  for (const fs::path& dir : {folder, folder / L"Game", folder / L"resources"}) {
    if (!FileExists(dir / L"assets" / L"default.xex")) continue;
    bool complete = true;
    for (const wchar_t* name : kRequiredGameFiles) complete = complete && FileExists(dir / L"assets" / name);
    if (!complete) continue;
    *game_dir = dir;
    *bytes = 0;
    return true;
  }
  return false;
}

bool CheckExtracted(const fs::path& folder) {
  for (const wchar_t* name : kRequiredGameFiles) {
    if (!FileExists(folder / name)) return false;
  }
  return true;
}

std::vector<Source> SourcesIn(const fs::path& chosen, std::wstring* why) {
  std::vector<Source> found;
  std::error_code ec;
  const fs::path path = fs::absolute(chosen, ec);
  if (FileExists(path)) {
    uint64_t bytes = 0;
    if (CheckPackageHeader(path, why, &bytes)) found.push_back({SourceKind::Package, path, bytes});
    return found;
  }
  if (!DirExists(path)) {
    *why = L"The selected file or folder could not be found.";
    return found;
  }
  fs::path game_dir;
  uint64_t bytes = 0;
  if (CheckPreviousInstall(path, &game_dir, &bytes)) {
    if (SameFile(game_dir, MakePaths().resources)) {
      *why = L"That is this copy's own game data. Choose your Xbox 360 package instead.";
      return found;
    }
    found.push_back({SourceKind::PreviousInstall, game_dir, FolderBytes(game_dir / L"assets")});
    return found;
  }
  // The package's files extracted by another tool: the folder itself, or one
  // folder inside it (an archive unpacked into a folder of its own).
  std::vector<fs::path> extracted;
  if (CheckExtracted(path)) {
    extracted.push_back(path);
  } else {
    int checked = 0;
    for (fs::directory_iterator it(path, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end && checked < 200; it.increment(ec), ++checked) {
      std::error_code type_ec;
      if (it->is_directory(type_ec) && !it->is_symlink(type_ec) && CheckExtracted(it->path()))
        extracted.push_back(it->path());
    }
  }
  for (const fs::path& dir : extracted) {
    if (SameFile(dir, MakePaths().assets)) {
      *why = L"That is this copy's own game data. Choose your Xbox 360 package instead.";
      continue;
    }
    found.push_back({SourceKind::Extracted, dir, FolderBytes(dir)});
  }
  if (!found.empty() || !extracted.empty()) return found;
  Search search;
  std::vector<Source> packages;
  FindPackages(path, 0, search, packages);
  for (const Source& s : packages) AddUnique(found, s);
  if (found.empty()) *why = L"No GoldenEye 007 package or extracted game folder was found in that folder.";
  return found;
}

std::vector<Source> DetectSources(const Paths& p) {
  std::vector<Source> found;
  Search search;
  std::error_code ec;
  // The launcher's own folder: its files, then every folder beside the
  // launcher ("Game Package" and the like) a few levels deep.
  std::vector<fs::path> folders;
  for (fs::directory_iterator it(p.root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
       it.increment(ec)) {
    std::error_code type_ec;
    if (it->is_symlink(type_ec)) continue;
    const std::wstring name = it->path().filename().wstring();
    if (it->is_directory(type_ec)) {
      if (_wcsicmp(name.c_str(), L"resources") == 0 || _wcsicmp(name.c_str(), L"licenses") == 0) continue;
      if (_wcsicmp(name.c_str(), L"Game Package") == 0)
        folders.insert(folders.begin(), it->path());
      else
        folders.push_back(it->path());
    } else if (it->is_regular_file(type_ec) && it->file_size(type_ec) >= 0xC000) {
      std::wstring why;
      uint64_t bytes = 0;
      if (CheckPackageHeader(it->path(), &why, &bytes)) AddUnique(found, {SourceKind::Package, it->path(), bytes});
    }
  }
  for (const fs::path& folder : folders) {
    fs::path game_dir;
    uint64_t bytes = 0;
    if (CheckPreviousInstall(folder, &game_dir, &bytes)) {
      AddUnique(found, {SourceKind::PreviousInstall, game_dir, 0});
      continue;  // an install's own files are not searched for packages
    }
    if (CheckExtracted(folder)) {
      AddUnique(found, {SourceKind::Extracted, folder, FolderBytes(folder)});
      continue;
    }
    std::vector<Source> packages;
    FindPackages(folder, 1, search, packages);
    for (const Source& s : packages) AddUnique(found, s);
  }
  // Previous releases in sibling folders (extracted next to this one).
  const fs::path previous = FindPreviousInstall(p);
  if (!previous.empty()) AddUnique(found, {SourceKind::PreviousInstall, previous, 0});
  for (Source& s : found) {
    if (s.kind == SourceKind::PreviousInstall && s.bytes == 0) s.bytes = FolderBytes(s.path / L"assets");
  }
  return found;
}

std::vector<fs::path> PreviousInstalls(const Paths& p) {
  std::vector<fs::path> found;
  fs::path game_dir;
  uint64_t bytes = 0;
  auto add = [&](const fs::path& dir) {
    for (const fs::path& have : found)
      if (SameFile(have, dir)) return;
    found.push_back(dir);
  };
  if (CheckPreviousInstall(p.root / L"Game", &game_dir, &bytes)) add(game_dir);
  const fs::path parent = p.root.parent_path();
  if (parent.empty() || parent == p.root) return found;
  // This release extracted inside an old release folder (beside its Setup and Game).
  if (FileExists(parent / L"Setup GoldenEye 007.exe") && CheckPreviousInstall(parent / L"Game", &game_dir, &bytes))
    add(game_dir);
  std::error_code ec;
  int checked = 0;
  for (fs::directory_iterator it(parent, fs::directory_options::skip_permission_denied, ec), end;
       !ec && it != end && checked < 200; it.increment(ec), ++checked) {
    std::error_code type_ec;
    if (!it->is_directory(type_ec) || it->is_symlink(type_ec) || SameFile(it->path(), p.root)) continue;
    // Only release folders: an old one has Setup beside Game, a new one this launcher.
    const bool old_release = FileExists(it->path() / L"Setup GoldenEye 007.exe");
    const bool new_release = FileExists(it->path() / L"GoldenEye 007.exe");
    if (!old_release && !new_release) continue;
    for (const fs::path& dir : {it->path() / L"Game", it->path() / L"resources"}) {
      if (FileExists(dir / L"assets" / L"default.xex") && CheckPreviousInstall(dir, &game_dir, &bytes)) {
        add(game_dir);
        break;
      }
    }
  }
  return found;
}

// The one the player used last: with the newest save, not the first by name.
fs::path FindPreviousInstall(const Paths& p) {
  fs::path best;
  uint64_t best_time = 0;
  const std::vector<fs::path> found = PreviousInstalls(p);
  for (const fs::path& dir : found) {
    const uint64_t time = NewestSave(UserDataIn(dir));
    if (found.size() > 1)
      Log(L"Previous install: " + dir.wstring() + (time ? L", last save " + DateText(time) : std::wstring(L", no saves")));
    if (best.empty() || time > best_time) {
      best = dir;
      best_time = time;
    }
  }
  return best;
}

// =============================================================== import ==
ImportResult Import(const Paths& p, const Source& source, const fs::path& saves_from,
                    const std::atomic<bool>& cancel, const Report& report) {
  ImportResult result;
  auto step = [&](int percent, const wchar_t* phase, const std::wstring& detail) {
    if (report) report(percent, phase, detail);
  };
  auto fail = [&](const std::wstring& message) {
    result.message = message;
    Log(L"FAILED: " + message);
    return result;
  };
  // A failure caused by the chosen copy itself (not this folder or the disk).
  auto bad_source = [&](const std::wstring& message) {
    result.bad_source = true;
    return fail(message);
  };
  Log(std::wstring(L"Import ") + kVersion + L" from " + Describe(source));

  for (const wchar_t* name : kRuntimeFiles) {
    if (!FileExists(p.runtime / name))
      return fail(L"This download is incomplete (resources\\runtime\\" + std::wstring(name) +
                  L" is missing). Extract the whole ZIP again.");
  }
  if (GameRunning(p)) return fail(L"GoldenEye 007 is running from this folder. Close the game, then try again.");
  RecoverInterruptedSwap(p);

  std::error_code ec;
  fs::remove_all(p.staging, ec);
  fs::create_directories(p.staging, ec);
  if (ec) return fail(L"Could not create resources\\.import. Make sure this folder is writable (not inside Program Files).");

  // Anything that stops before the swap leaves only the staging folder, removed here.
  struct Cleanup {
    const fs::path& staging;
    bool keep = false;
    ~Cleanup() {
      if (!keep) {
        std::error_code ignored;
        fs::remove_all(staging, ignored);
      }
    }
  } cleanup{p.staging};

  auto cancelled = [&]() {
    result.cancelled = true;
    result.message = L"Import cancelled. Nothing was changed.";
    Log(L"Cancelled.");
    return result;
  };

  // 1. Is this the build the port was compiled from? Checked before anything is unpacked.
  step(1, L"CHECKING YOUR PACKAGE", L"Checking the game build" + std::wstring(L"…"));
  std::unique_ptr<stfs::Package> package;
  uint64_t total = 0;
  int total_files = 0;
  std::vector<fs::path> previous_files;
  const fs::path previous_assets = SourceData(source);
  const wchar_t* const copy_name = source.kind == SourceKind::Extracted ? L"extracted folder" : L"previous install";
  if (source.kind == SourceKind::Package) {
    std::wstring why;
    uint64_t bytes = 0;
    if (!CheckPackageHeader(source.path, &why, &bytes)) return bad_source(why);
    package = std::make_unique<stfs::Package>();
    if (!package->Open(source.path.wstring(), &why)) return bad_source(why);
    for (const wchar_t* name : kRequiredGameFiles) {
      if (!package->Find(name))
        return bad_source(L"This package does not contain " + std::wstring(name) + L". It may be damaged or incomplete.");
    }
    Sha256 sha;
    if (!package->Read(*package->Find(L"default.xex"), [&](const uint8_t* d, size_t n) { sha.Add(d, n); return true; }, &why))
      return bad_source(why);
    const std::string hash = sha.Hex();
    Log(L"default.xex SHA-256 " + Widen(hash));
    if (hash != kXexSha256)
      return bad_source(L"This GoldenEye 007 package carries a different build of the game program than the one this port "
                  L"was made from, so it cannot be used. Nothing was changed.");
    total = package->total_file_bytes();
    for (const stfs::Entry& e : package->entries()) total_files += e.directory ? 0 : 1;
  } else {
    for (const wchar_t* name : kRequiredGameFiles) {
      if (!FileExists(previous_assets / name))
        return bad_source(L"The " + std::wstring(copy_name) + L" is missing " + std::wstring(name) +
                          L". Choose your Xbox 360 package instead.");
    }
    const std::string hash = HashFile(previous_assets / L"default.xex");
    Log(std::wstring(copy_name) + L" default.xex SHA-256 " + Widen(hash));
    if (hash != kXexSha256)
      return bad_source(L"The " + std::wstring(copy_name) +
                        L" holds a different build of the game program than the one this port was made from. "
                        L"Choose your Xbox 360 package instead.");
    for (fs::recursive_directory_iterator it(previous_assets, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
      std::error_code type_ec;
      if (it->is_regular_file(type_ec) && it->path().filename() != kMarkerName) {
        previous_files.push_back(it->path());
        total += it->file_size(type_ec);
      }
    }
    total_files = static_cast<int>(previous_files.size());
  }
  if (cancel.load()) return cancelled();

  ULARGE_INTEGER free_bytes = {};
  if (GetDiskFreeSpaceExW(p.resources.c_str(), &free_bytes, nullptr, nullptr) &&
      free_bytes.QuadPart < total + (64ull << 20))
    return fail(L"There is not enough free disk space here. The game data needs about " + FormatMB(total) +
                L"; " + FormatMB(free_bytes.QuadPart) + L" is free.");

  // 2. Unpack (or copy) into the staging folder.
  uint64_t done = 0;
  int files = 0;
  uint64_t last_report = 0;
  auto progress = [&](uint64_t add) {
    done += add;
    if (done - last_report >= (4u << 20) || done == total) {
      last_report = done;
      const int percent = 5 + static_cast<int>(80.0 * (total ? double(done) / double(total) : 1.0));
      step(percent, L"IMPORTING YOUR GAME DATA", Stats(files, total_files, done, total));
    }
  };
  step(5, L"IMPORTING YOUR GAME DATA", Stats(0, total_files, 0, total));
  if (package) {
    std::vector<uint8_t> buffer;
    buffer.reserve(1 << 20);
    for (const stfs::Entry& entry : package->entries()) {
      const fs::path target = p.staging / entry.path;
      if (entry.directory) {
        fs::create_directories(target, ec);
        continue;
      }
      fs::create_directories(target.parent_path(), ec);
      HANDLE out = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (out == INVALID_HANDLE_VALUE) return fail(L"Could not write " + target.wstring() + L".");
      bool write_ok = true;
      auto flush = [&]() {
        DWORD written = 0;
        write_ok = write_ok && (buffer.empty() ||
                                (WriteFile(out, buffer.data(), static_cast<DWORD>(buffer.size()), &written, nullptr) &&
                                 written == buffer.size()));
        buffer.clear();
      };
      std::wstring why;
      const bool read_ok = package->Read(
          entry,
          [&](const uint8_t* data, size_t size) {
            buffer.insert(buffer.end(), data, data + size);
            if (buffer.size() >= (1u << 20)) flush();
            progress(size);
            return write_ok && !cancel.load();
          },
          &why);
      flush();
      CloseHandle(out);
      if (cancel.load()) return cancelled();
      if (!read_ok) return fail(why.empty() ? L"Could not unpack " + entry.path + L"." : why);
      if (!write_ok) return fail(L"Could not write " + target.wstring() + L". Is the disk full?");
      ++files;
    }
    package.reset();  // the package is closed before anything else happens
  } else {
    for (const fs::path& file : previous_files) {
      const fs::path target = p.staging / file.lexically_relative(previous_assets);
      fs::create_directories(target.parent_path(), ec);
      if (!CopyOne(file, target, &cancel, progress)) {
        if (cancel.load()) return cancelled();
        return fail(L"Could not copy " + file.wstring() + L".");
      }
      ++files;
    }
  }
  if (cancel.load()) return cancelled();

  // 3. The unpacked copy must still be the right build.
  step(88, L"CHECKING THE GAME DATA", L"Verifying the imported files" + std::wstring(L"…"));
  for (const wchar_t* name : kRequiredGameFiles) {
    if (!FileExists(p.staging / name)) return fail(L"After importing, " + std::wstring(name) + L" is missing.");
  }
  if (HashFile(p.staging / L"default.xex") != kXexSha256)
    return fail(L"The imported default.xex does not match the package. The disk may be failing; try again.");

  // 4. PC wording in the menus. A failure only leaves the Xbox wording.
  step(92, L"PREPARING THE MENUS", L"PC SETTINGS, EXIT GAME and LAN wording");
  Log(PatchMenuText(p.staging));

  // 5. The marker goes in last, so only a complete copy is ever "installed".
  const std::string marker = "version = " + Narrow(kVersion) + "\nsource = " + Narrow(Describe(source)) +
                             "\ndefault_xex_sha256 = " + kXexSha256 + "\n";
  if (!WriteAll(p.staging / kMarkerName, marker)) return fail(L"Could not write to resources\\.import.");
  if (cancel.load()) return cancelled();

  // 6. Swap the folders. From here on cancelling is no longer offered.
  step(96, L"MOVING THE GAME DATA INTO PLACE", L"");
  fs::remove_all(p.previous, ec);
  if (DirExists(p.assets) && !MoveFileExW(p.assets.c_str(), p.previous.c_str(), 0))
    return fail(L"The old game data in resources\\assets could not be replaced. Close anything using it and try again.");
  if (!MoveFileExW(p.staging.c_str(), p.assets.c_str(), 0)) {
    if (DirExists(p.previous)) MoveFileExW(p.previous.c_str(), p.assets.c_str(), 0);
    return fail(L"The imported game data could not be moved into resources\\assets.");
  }
  cleanup.keep = true;
  fs::remove_all(p.previous, ec);

  // 7. Saves and settings. Never into a chosen folder that is not there (its
  // drive not connected): the game would start with no saves in it.
  if (UserDataMissing(p)) {
    result.warning = UserDataMissingText(p);
    Log(L"The saves folder is missing: " + p.userdata.wstring());
  } else {
    fs::create_directories(p.userdata, ec);
    if (!saves_from.empty()) {
      const bool had_saves = NewestSave(p.userdata) != 0;
      result.migrated = MigrateUserData(p, saves_from, &result.warning);
      // Another copy may hold newer saves in a folder that can't be reached now.
      for (const fs::path& other : had_saves || !result.warning.empty() ? std::vector<fs::path>() : PreviousInstalls(p)) {
        const fs::path saves = UserDataIn(other);
        if (SameFile(other, saves_from) || DirExists(saves) || SameFile(saves, other / L"userdata")) continue;
        result.warning = UnreachableText(other, saves);
        break;
      }
    }
    EnsureSettings(p);
  }

  step(100, L"READY FOR DUTY", L"");
  Log(L"Import finished.");
  result.ok = true;
  return result;
}

// ============================================================= settings ==
bool ReadConfig(const Paths& p, const std::string& key, std::string* value) {
  std::string text;
  if (!ReadAll(p.config, &text)) return false;
  for (const std::string& line : SplitLines(text)) {
    size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos || line.compare(i, key.size(), key) != 0) continue;
    size_t j = line.find_first_not_of(" \t", i + key.size());
    if (j == std::string::npos || line[j] != '=') continue;
    std::string v = line.substr(j + 1);
    v.erase(0, v.find_first_not_of(" \t"));
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
    *value = v;
    return true;
  }
  return false;
}

bool WriteConfig(const Paths& p, const std::string& key, const std::string& value) {
  if (UserDataMissing(p)) return false;
  std::string text;
  // A ge.toml that can't be read just now keeps its settings: never replace it with one line.
  if (!ReadAll(p.config, &text) && FileExists(p.config)) {
    Log(L"ge.toml could not be read, so " + Widen(key) + L" was not changed.");
    return false;
  }
  std::vector<std::string> lines = SplitLines(text);
  bool found = false;
  for (std::string& line : lines) {
    size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos || line.compare(i, key.size(), key) != 0) continue;
    size_t j = line.find_first_not_of(" \t", i + key.size());
    if (j == std::string::npos || line[j] != '=') continue;
    line = key + " = " + value;
    found = true;
  }
  if (!found) lines.push_back(key + " = " + value);
  std::string out;
  for (const std::string& line : lines) out += line + "\n";
  std::error_code ec;
  fs::create_directories(p.config.parent_path(), ec);
  return WriteAll(p.config, out);
}

void EnsureSettings(const Paths& p) {
  if (UserDataMissing(p)) {
    Log(L"The saves folder is missing: " + p.userdata.wstring());
    return;
  }
  std::error_code ec;
  fs::create_directories(p.userdata, ec);
  if (!FileExists(p.config)) {
    std::string defaults = LoadText(IDR_DEFAULT_CONFIG);
    if (!defaults.empty() && WriteAll(p.config, defaults)) Log(L"Wrote the default ge.toml.");
  }
  // A player name for LAN and online play, picked at random, unless there is one.
  std::string name;
  if (!ReadConfig(p, "ge_username", &name) || name.empty() || name == "User") {
    std::vector<std::string> names;
    for (std::string line : SplitLines(LoadText(IDR_PLAYER_NAMES))) {
      line.erase(0, line.find_first_not_of(" \t"));
      while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.pop_back();
      if (!line.empty() && line.size() <= 15 && line.find_first_of("\"\\") == std::string::npos) names.push_back(line);
    }
    if (!names.empty()) {
      std::random_device seed;
      const std::string picked = names[std::uniform_int_distribution<size_t>(0, names.size() - 1)(seed)];
      if (WriteConfig(p, "ge_username", "\"" + picked + "\"")) Log(L"Player name: " + Widen(picked));
    }
  }
}

// =============================================================== extras ==
namespace {

fs::path ShortcutPath(const fs::path& folder) {
  if (!folder.empty()) return folder / kShortcutName;
  PWSTR desktop = nullptr;
  fs::path path;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop))) path = fs::path(desktop) / kShortcutName;
  CoTaskMemFree(desktop);
  return path;
}

// Reads a shortcut's target and description. False if it cannot be read.
bool ReadShortcut(const fs::path& link, std::wstring* target, std::wstring* description) {
  IShellLinkW* shell_link = nullptr;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell_link)))) return false;
  IPersistFile* file = nullptr;
  bool ok = false;
  if (SUCCEEDED(shell_link->QueryInterface(IID_PPV_ARGS(&file)))) {
    if (SUCCEEDED(file->Load(link.c_str(), STGM_READ))) {
      wchar_t buffer[MAX_PATH * 4] = {};
      // SLGP_RAWPATH: the stored path, without resolving (and searching for) a moved target.
      if (SUCCEEDED(shell_link->GetPath(buffer, MAX_PATH * 4, nullptr, SLGP_RAWPATH))) *target = buffer;
      buffer[0] = 0;
      shell_link->GetDescription(buffer, MAX_PATH * 4);
      *description = buffer;
      ok = true;
    }
    file->Release();
  }
  shell_link->Release();
  return ok;
}

bool WriteShortcut(const Paths& p, const fs::path& link) {
  IShellLinkW* shell_link = nullptr;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell_link)))) return false;
  shell_link->SetPath(p.launcher.c_str());
  shell_link->SetWorkingDirectory(p.root.c_str());
  shell_link->SetIconLocation(p.launcher.c_str(), 0);
  shell_link->SetDescription(kShortcutDescription);
  IPersistFile* file = nullptr;
  bool ok = false;
  if (SUCCEEDED(shell_link->QueryInterface(IID_PPV_ARGS(&file)))) {
    ok = SUCCEEDED(file->Save(link.c_str(), TRUE));
    file->Release();
  }
  shell_link->Release();
  return ok;
}

bool OurShortcut(const Paths& p, const fs::path& link) {
  std::wstring target, description;
  return FileExists(link) && ReadShortcut(link, &target, &description) &&
         _wcsicmp(target.c_str(), p.launcher.c_str()) == 0;
}

}  // namespace

Extras CurrentExtras(const Paths& p, const fs::path& shortcut_folder) {
  Extras e;
  std::string value;
  // fullscreen defaults to true in the runtime; ge.toml says false until changed.
  e.fullscreen = FileExists(p.config) ? (!ReadConfig(p, "fullscreen", &value) || value == "true") : false;
  e.complete = ReadConfig(p, "ge_unlock_all", &value) && value == "true";
  e.shortcut = OurShortcut(p, ShortcutPath(shortcut_folder));
  e.lan = FirewallAllowsLan(p);
  return e;
}

std::wstring ApplyExtras(const Paths& p, const Extras& want, const Extras& was, const fs::path& shortcut_folder,
                         const std::function<bool(const fs::path&)>& ask_replace) {
  std::wstring note;
  EnsureSettings(p);
  // Only the one key per extra is written; every other setting stays as it is.
  if (want.fullscreen != was.fullscreen) {
    WriteConfig(p, "fullscreen", want.fullscreen ? "true" : "false");
    Log(std::wstring(L"Extra fullscreen: ") + (want.fullscreen ? L"on" : L"off"));
  }
  if (want.complete != was.complete) {
    // The game re-applies the unlocks to the save while this is on; the save
    // keeps them, so switching it off later does not take anything away.
    WriteConfig(p, "ge_unlock_all", want.complete ? "true" : "false");
    Log(std::wstring(L"Extra 100% completion: ") + (want.complete ? L"on" : L"off"));
  }
  if (want.shortcut != was.shortcut) {
    const fs::path link = ShortcutPath(shortcut_folder);
    if (link.empty()) {
      note = L"The desktop folder could not be found, so no shortcut was made.";
    } else if (want.shortcut) {
      bool write = true;
      if (FileExists(link) && !OurShortcut(p, link)) write = ask_replace && ask_replace(link);
      if (!write) {
        note = L"A different GoldenEye 007 shortcut is already on your desktop, so it was left as it is.";
        Log(L"Desktop shortcut: kept the existing one at " + link.wstring());
      } else if (!WriteShortcut(p, link)) {
        note = L"The desktop shortcut could not be created.";
      } else {
        Log(L"Desktop shortcut: " + link.wstring());
      }
    } else if (OurShortcut(p, link)) {
      DeleteFileW(link.c_str());
      Log(L"Desktop shortcut removed.");
    }
  }
  if (want.lan != was.lan) {
    const std::wstring fw = RequestFirewall(p, want.lan);
    if (!fw.empty()) note += (note.empty() ? L"" : L"\n\n") + fw;
  }
  return note;
}

// ============================================================ firewall ==
// "Allow LAN play": an inbound Windows Firewall rule for resources\runtime\GoldenEye 007.exe,
// UDP ports 1000-1001 (System Link: game data and the match search) and 41007 (co-op
// missions, on the host), on Private and Public networks. Before 0.9.9 it had 1000-1001
// only: such a rule counts as not there, so the tick is off and ticking it replaces it.
// Changing firewall rules needs administrator rights, so the launcher runs
// itself elevated with --firewall on|off (one Windows permission prompt) and waits.
// Reading the rules needs no rights.
namespace {

const wchar_t* const kFwRulePrefix = L"GoldenEye 007 LAN play - ";
const wchar_t* const kFwGroup = L"GoldenEye 007 XBLA PC Recomp";
constexpr long kFwProfiles = NET_FW_PROFILE2_PRIVATE | NET_FW_PROFILE2_PUBLIC;

// One rule per folder, named after its exe, so another copy's rule is never touched.
std::wstring FwRuleName(const Paths& p) { return kFwRulePrefix + p.game_exe.wstring(); }

struct FwRule {
  std::wstring name, app;
  bool inbound = false, allow = false, enabled = false;
  long profiles = 0, protocol = 0;
  std::wstring ports;
};

template <class T>
void ReleaseCom(T*& ptr) {
  if (ptr) ptr->Release();
  ptr = nullptr;
}

std::wstring TakeBstr(BSTR b) {
  std::wstring s = b ? std::wstring(b, SysStringLen(b)) : std::wstring();
  if (b) SysFreeString(b);
  return s;
}

INetFwPolicy2* FwPolicy() {
  INetFwPolicy2* policy = nullptr;
  if (FAILED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwPolicy2),
                              reinterpret_cast<void**>(&policy))))
    return nullptr;
  return policy;
}

// Calls f(rule, info) for every rule; f may change the rule (it stays valid during the call).
template <class F>
bool ForEachFwRule(INetFwPolicy2* policy, F f) {
  INetFwRules* rules = nullptr;
  IUnknown* enum_unknown = nullptr;
  IEnumVARIANT* it = nullptr;
  bool ok = SUCCEEDED(policy->get_Rules(&rules)) && rules && SUCCEEDED(rules->get__NewEnum(&enum_unknown)) &&
            enum_unknown && SUCCEEDED(enum_unknown->QueryInterface(IID_PPV_ARGS(&it)));
  if (ok) {
    VARIANT item;
    VariantInit(&item);
    ULONG fetched = 0;
    while (it->Next(1, &item, &fetched) == S_OK && fetched == 1) {
      INetFwRule* rule = nullptr;
      if (item.vt == VT_DISPATCH && item.pdispVal &&
          SUCCEEDED(item.pdispVal->QueryInterface(__uuidof(INetFwRule), reinterpret_cast<void**>(&rule)))) {
        FwRule r;
        BSTR b = nullptr;
        if (SUCCEEDED(rule->get_Name(&b))) r.name = TakeBstr(b);
        b = nullptr;
        if (SUCCEEDED(rule->get_ApplicationName(&b))) r.app = TakeBstr(b);
        b = nullptr;
        if (SUCCEEDED(rule->get_LocalPorts(&b))) r.ports = TakeBstr(b);
        NET_FW_RULE_DIRECTION direction = NET_FW_RULE_DIR_OUT;
        NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
        VARIANT_BOOL on = VARIANT_FALSE;
        rule->get_Direction(&direction);
        rule->get_Action(&action);
        rule->get_Enabled(&on);
        rule->get_Profiles(&r.profiles);
        rule->get_Protocol(&r.protocol);
        r.inbound = direction == NET_FW_RULE_DIR_IN;
        r.allow = action == NET_FW_ACTION_ALLOW;
        r.enabled = on != VARIANT_FALSE;
        f(rule, r);
        rule->Release();
      }
      VariantClear(&item);
    }
  }
  ReleaseCom(it);
  ReleaseCom(enum_unknown);
  ReleaseCom(rules);
  return ok;
}

bool ForGameExe(const Paths& p, const FwRule& r) { return !r.app.empty() && SameFile(r.app, p.game_exe); }

// A Windows-made block rule (the player said no, or closed, the first-time prompt) beats any allow rule.
bool BlocksLan(const Paths& p, const FwRule& r) {
  return r.inbound && !r.allow && r.enabled && (r.profiles & kFwProfiles) && ForGameExe(p, r) &&
         (r.protocol == NET_FW_IP_PROTOCOL_UDP || r.protocol == NET_FW_IP_PROTOCOL_ANY);
}

}  // namespace

bool FirewallAllowsLan(const Paths& p) {
  INetFwPolicy2* policy = FwPolicy();
  if (!policy) return false;
  const std::wstring name = FwRuleName(p);
  bool ours = false, blocked = false;
  ForEachFwRule(policy, [&](INetFwRule*, const FwRule& r) {
    if (BlocksLan(p, r)) blocked = true;
    if (_wcsicmp(r.name.c_str(), name.c_str()) == 0 && r.inbound && r.allow && r.enabled &&
        (r.profiles & kFwProfiles) == kFwProfiles && ForGameExe(p, r) && ge::FwPortsCoverLan(r.ports))
      ours = true;
  });
  ReleaseCom(policy);
  return ours && !blocked;
}

// The elevated half (--firewall on|off). 0 done, 1 failed.
int RunFirewallHelper(const Paths& p, bool allow) {
  Log(std::wstring(L"Firewall helper: ") + (allow ? L"allow" : L"remove") + L" LAN play for " + p.game_exe.wstring());
  INetFwPolicy2* policy = FwPolicy();
  if (!policy) {
    Log(L"Firewall helper: Windows Firewall settings could not be opened.");
    return 1;
  }
  const std::wstring name = FwRuleName(p);
  std::vector<std::wstring> remove;  // ours for this folder, and ours for folders that are gone
  int disabled = 0;
  ForEachFwRule(policy, [&](INetFwRule* rule, const FwRule& r) {
    if (r.name.rfind(kFwRulePrefix, 0) == 0 &&
        (_wcsicmp(r.name.c_str(), name.c_str()) == 0 || (!r.app.empty() && !FileExists(r.app))))
      remove.push_back(r.name);
    if (allow && BlocksLan(p, r) && SUCCEEDED(rule->put_Enabled(VARIANT_FALSE))) {
      ++disabled;
      Log(L"Firewall helper: switched off the block rule '" + r.name + L"'");
    }
  });
  INetFwRules* rules = nullptr;
  bool ok = SUCCEEDED(policy->get_Rules(&rules)) && rules;
  for (const std::wstring& n : remove) {
    BSTR b = SysAllocString(n.c_str());
    if (rules && SUCCEEDED(rules->Remove(b))) Log(L"Firewall helper: removed '" + n + L"'");
    SysFreeString(b);
  }
  if (ok && allow) {
    INetFwRule* rule = nullptr;
    ok = SUCCEEDED(CoCreateInstance(__uuidof(NetFwRule), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwRule),
                                    reinterpret_cast<void**>(&rule))) && rule;
    if (ok) {
      BSTR bname = SysAllocString(name.c_str());
      BSTR desc = SysAllocString(L"Lets other PCs on your network join GoldenEye 007 System Link matches.");
      BSTR app = SysAllocString(p.game_exe.c_str());
      BSTR ports = SysAllocString(ge::kLanPortsRule);
      BSTR group = SysAllocString(kFwGroup);
      ok = SUCCEEDED(rule->put_Name(bname)) && SUCCEEDED(rule->put_Description(desc)) &&
           SUCCEEDED(rule->put_ApplicationName(app)) && SUCCEEDED(rule->put_Protocol(NET_FW_IP_PROTOCOL_UDP)) &&
           SUCCEEDED(rule->put_LocalPorts(ports)) && SUCCEEDED(rule->put_Direction(NET_FW_RULE_DIR_IN)) &&
           SUCCEEDED(rule->put_Action(NET_FW_ACTION_ALLOW)) && SUCCEEDED(rule->put_Profiles(kFwProfiles)) &&
           SUCCEEDED(rule->put_Grouping(group)) && SUCCEEDED(rule->put_Enabled(VARIANT_TRUE)) &&
           SUCCEEDED(rules->Add(rule));
      for (BSTR b : {bname, desc, app, ports, group}) SysFreeString(b);
    }
    ReleaseCom(rule);
    Log(ok ? L"Firewall helper: added '" + name + L"' (inbound UDP " + ge::kLanPortsRule + L", Private and Public)"
           : std::wstring(L"Firewall helper: FAILED to add the rule"));
  }
  ReleaseCom(rules);
  ReleaseCom(policy);
  (void)disabled;
  return ok ? 0 : 1;
}

std::wstring RequestFirewall(const Paths& p, bool allow) {
  SHELLEXECUTEINFOW info{};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
  info.lpVerb = L"runas";
  info.lpFile = p.launcher.c_str();
  info.lpParameters = allow ? L"--firewall on" : L"--firewall off";
  info.nShow = SW_HIDE;
  DWORD code = 1;
  if (!ShellExecuteExW(&info)) {
    const DWORD error = GetLastError();
    Log(L"Firewall: the elevated helper did not start (error " + std::to_wstring(error) + L")");
    if (error == ERROR_CANCELLED)
      return allow ? L"Windows Firewall was not changed, so other PCs may not be able to join your LAN matches. "
                     L"Open setup again (hold Shift while starting the game) to try again."
                   : L"Windows Firewall was not changed: the LAN play rule is still there.";
  } else if (info.hProcess) {
    WaitForSingleObject(info.hProcess, INFINITE);
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
  }
  const bool now = FirewallAllowsLan(p);
  Log(std::wstring(L"Firewall: LAN play is now ") + (now ? L"allowed" : L"not allowed") + L" (helper exit " +
      std::to_wstring(code) + L")");
  if (now != allow) return L"Windows Firewall could not be changed. See the setup log in resources\\runtime\\logs.";
  return L"";
}

void RepairShortcut(const Paths& p, const fs::path& shortcut_folder) {
  const fs::path link = ShortcutPath(shortcut_folder);
  std::wstring target, description;
  if (link.empty() || !FileExists(link) || !ReadShortcut(link, &target, &description)) return;
  // Ours (by its description), aimed at a GoldenEye 007.exe that is no longer there:
  // the folder was moved, so point it here.
  if (description != kShortcutDescription || FileExists(target)) return;
  if (_wcsicmp(fs::path(target).filename().c_str(), L"GoldenEye 007.exe") != 0) return;
  if (WriteShortcut(p, link)) Log(L"Desktop shortcut updated for the moved folder.");
}

// ================================================================= game ==
bool LaunchGame(const Paths& p, const std::wstring& args, std::wstring* error) {
  std::wstring command = Quote(p.game_exe.wstring());
  if (!args.empty()) command += L" " + args;
  STARTUPINFOW startup = {sizeof(startup)};
  PROCESS_INFORMATION process = {};
  if (!CreateProcessW(p.game_exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, p.runtime.c_str(),
                      &startup, &process)) {
    *error = L"GoldenEye 007 could not be started (error " + std::to_wstring(GetLastError()) + L").";
    return false;
  }
  // Let the game take the foreground from the launcher.
  AllowSetForegroundWindow(process.dwProcessId);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}

// ================================================================ utils ==
std::wstring FormatMB(uint64_t bytes) {
  std::wstring digits = std::to_wstring((bytes + (1u << 19)) >> 20);
  for (int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3) digits.insert(i, L",");
  return digits + L" MB";
}

std::wstring Quote(const std::wstring& s) {
  std::wstring out = L"\"";
  size_t slashes = 0;
  for (wchar_t c : s) {
    if (c == L'\\') {
      ++slashes;
      continue;
    }
    out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    slashes = 0;
    out += c;
  }
  out.append(slashes * 2, L'\\');
  return out + L"\"";
}

std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

std::string Narrow(const std::wstring& s) {
  if (s.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
  std::string out(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
  return out;
}

bool SameFile(const fs::path& a, const fs::path& b) {
  std::error_code ec;
  if (fs::equivalent(a, b, ec)) return true;
  return _wcsicmp(fs::absolute(a, ec).lexically_normal().c_str(), fs::absolute(b, ec).lexically_normal().c_str()) == 0;
}

}  // namespace ge
