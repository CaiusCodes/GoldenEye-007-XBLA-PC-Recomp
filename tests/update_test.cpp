// The Windows updater (packaging/launcher/update.cpp, src/ge_update.h) without a network: reading
// GitHub's answer, comparing versions, unpacking a ZIP (good, hostile and damaged ones), swapping
// the program files and putting back an update that was cut off at every possible point.
#include "../packaging/launcher/update.cpp"
#include "../src/ge_update_cleanup.h"

#include "check.h"

#include <fstream>

namespace ge {
// What update.cpp needs from the rest of the launcher.
const wchar_t* const kVersion = L"0.9.0";
void LogTo(const fs::path&) {}
void Log(const std::wstring&) {}
bool GameRunning(const Paths&) { return false; }
bool IsInstalled(const Paths&, std::wstring*) { return true; }
bool LaunchGame(const Paths&, const std::wstring&, std::wstring*) { return false; }
std::string Narrow(const std::wstring& s) { return std::string(s.begin(), s.end()); }

namespace {
void Put(const fs::path& p, const std::string& s) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << s;
}
std::string Get(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return f ? std::string(std::istreambuf_iterator<char>(f), {}) : std::string("(none)");
}

struct ZipFile { std::string name, data; };
std::vector<uint8_t> Zip(const std::vector<ZipFile>& files) {  // stored entries
  std::vector<uint8_t> z, dir;
  const auto put = [](std::vector<uint8_t>& v, uint32_t x, int n) { for (int i = 0; i < n; ++i) v.push_back(uint8_t(x >> 8 * i)); };
  for (const ZipFile& f : files) {
    const uint32_t at = uint32_t(z.size()), size = uint32_t(f.data.size());
    const uint32_t crc = Crc32(reinterpret_cast<const unsigned char*>(f.data.data()), size);
    const auto common = [&](std::vector<uint8_t>& v) {
      put(v, 20, 2), put(v, 0, 2), put(v, 0, 2), put(v, 0, 4), put(v, crc, 4), put(v, size, 4), put(v, size, 4);
      put(v, uint32_t(f.name.size()), 2), put(v, 0, 2);
    };
    put(z, 0x04034B50, 4), common(z);
    z.insert(z.end(), f.name.begin(), f.name.end());
    z.insert(z.end(), f.data.begin(), f.data.end());
    put(dir, 0x02014B50, 4), put(dir, 20, 2), common(dir);
    put(dir, 0, 2), put(dir, 0, 2), put(dir, 0, 2), put(dir, 0, 4), put(dir, at, 4);
    dir.insert(dir.end(), f.name.begin(), f.name.end());
  }
  const uint32_t at = uint32_t(z.size());
  z.insert(z.end(), dir.begin(), dir.end());
  put(z, 0x06054B50, 4), put(z, 0, 4), put(z, uint32_t(files.size()), 2), put(z, uint32_t(files.size()), 2);
  put(z, uint32_t(dir.size()), 4), put(z, at, 4), put(z, 0, 2);
  return z;
}

void Answers() {
  update::Json j;
  CHECK(update::JsonParser("{\"tag_name\":\"v1.2\",\"a\":[1,-2.5e3,true,null,\"\\u00e9\\ud83d\\ude00\"]}").Parse(j));
  CHECK(j.Str("tag_name") == "v1.2" && j.Get("a")->items.size() == 5);
  const std::string good = "{\"tag_name\":\"v1.2\",\"assets\":[{\"name\":\"x\\n\\u12aB\",\"size\":12}],\"b\":false}";
  Rng rng(5);
  for (int i = 0; i < 20000; ++i) {
    std::string s = good;
    for (uint32_t k = 1 + rng.below(4); k > 0; --k) s[rng.below(uint32_t(s.size()))] = char(rng.below(3) ? "{}[]\",:\\u0"[rng.below(10)] : rng());
    s.resize(rng.below(uint32_t(s.size()) + 1));
    s.shrink_to_fit();
    update::Json out;
    update::JsonParser(s).Parse(out);
  }
  CHECK(!update::JsonParser(std::string(100000, '[')).Parse(j));  // too deep, not a stack overflow
  const char* order[] = {"0.9.7-test2", "0.9.7-test10", "0.9.7", "0.9.7a", "0.9.8", "0.9.8b", "0.9.10", "0.10", "1.0-rc1", "1.0", "1.0.1"};
  for (int a = 0; a < 11; ++a)
    for (int b = 0; b < 11; ++b) {
      const int c = update::CompareVersions(order[a], std::string("v") + order[b]);
      CHECK((c < 0) == (a < b) && (c > 0) == (a > b));
    }
}

void Zips(const fs::path& dir) {
  std::wstring why;
  const auto extract = [&](const std::vector<uint8_t>& z, const wchar_t* to) {
    std::ofstream(dir / L"t.zip", std::ios::binary).write(reinterpret_cast<const char*>(z.data()), std::streamsize(z.size()));
    return ExtractZip(dir / L"t.zip", dir / to, &why);
  };
  const std::vector<uint8_t> good = Zip({{"top/a.txt", "hello"}, {"top/sub/b.bin", std::string(5000, 'x')}, {"top/empty", ""}});
  CHECK(extract(good, L"good"));
  CHECK(Get(dir / L"good/top/a.txt") == "hello" && Get(dir / L"good/top/sub/b.bin").size() == 5000 && Get(dir / L"good/top/empty").empty());
  for (const char* name : {"../out.txt", "a/../../out.txt", "/out.txt", "C:/out.txt", "a\\..\\..\\out.txt", "a/b:stream", "a./b", "a //b"})
    CHECK(!extract(Zip({{name, "bad"}}), L"bad"));
  CHECK(!fs::exists(dir / L"out.txt"));
  Rng rng(9);
  for (int i = 0; i < 1500; ++i) {
    std::vector<uint8_t> z = good;
    for (uint32_t k = 1 + rng.below(4); k > 0; --k) {  // mostly in the headers
      const uint32_t tail = 220, at = rng.below(3) ? uint32_t(z.size()) - 1 - rng.below(tail) : rng.below(uint32_t(z.size()));
      z[at] = uint8_t(rng());
    }
    if (rng.below(4) == 0) z.resize(22 + rng.below(uint32_t(z.size()) - 22));
    extract(z, L"fuzz");
    ++g_checks;
  }
}

Paths PathsAt(const fs::path& root) {
  Paths p;
  p.root = root, p.resources = root / L"resources", p.runtime = p.resources / L"runtime", p.logs = p.runtime / L"logs";
  p.launcher = root / kGameExe;
  return p;
}
const wchar_t* const kFiles[] = {L"README.txt", L"licenses/L.txt", L"resources/runtime/GoldenEye 007.exe",
                                 L"resources/runtime/textures/t.png", L"GoldenEye 007.exe"};
void Fresh(const fs::path& root) {
  fs::remove_all(root);
  for (const wchar_t* f : kFiles) Put(root / f, "old");
  Put(root / L"resources/assets/default.xex", "data");
  Put(root / L"resources/userdata/ge.toml", "mine");
}
bool AllAre(const fs::path& root, const std::string& what) {
  for (const wchar_t* f : kFiles)
    if (Get(root / f) != what) return false;
  return Get(root / L"resources/assets/default.xex") == "data" && Get(root / L"resources/userdata/ge.toml") == "mine";
}
int Leftovers(const fs::path& root) {
  int n = 0;
  for (const auto& e : fs::recursive_directory_iterator(root)) n += e.path().wstring().find(L".update") != std::wstring::npos;
  return n;
}

void Swaps(const fs::path& dir) {
  const fs::path release = dir / L"release", root = dir / L"game";
  for (const wchar_t* f : kFiles) Put(release / f, "new");
  Put(release / L"resources/assets/default.xex", "never");  // a release holds none; it would not be taken
  Put(release / L"resources/userdata/ge.toml", "never");
  const Paths p = PathsAt(root);
  std::wstring why;
  Fresh(root);
  CHECK(Install(p, release, &why) && AllAre(root, "new") && Leftovers(root) == 0);
  // A file that is in use: nothing changes.
  for (const wchar_t* f : kFiles) {
    Fresh(root);
    HANDLE held = CreateFileW((root / f).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(!Install(p, release, &why));
    CloseHandle(held);
    CHECK(AllAre(root, "old") && Leftovers(root) == 0);
  }
  // Cut off after `steps` renames (two for each file): the next start has one version only.
  for (int steps = 0; steps <= 10; ++steps) {
    Fresh(root);
    fs::create_directories(p.resources / L".update");
    for (const wchar_t* f : kFiles) fs::copy_file(release / f, WithSuffix(root / f, kNewSuffix));
    int left = steps;
    for (const wchar_t* f : kFiles) {
      if (left-- > 0) fs::rename(root / f, WithSuffix(root / f, kOldSuffix));
      if (left-- > 0) fs::rename(WithSuffix(root / f, kNewSuffix), root / f);
    }
    RecoverInterruptedUpdate(p);
    CHECK(AllAre(root, steps == 10 ? "new" : "old"));
    CHECK(Leftovers(root) == 0);
  }
}

// The game clears up after an update: the old launcher and the updater's folder, once the
// update window is gone, and nothing the player put there. A cut-off update is left alone.
void CleansUp(const fs::path& dir) {
  const Paths p = PathsAt(dir / L"clean");
  const fs::path exe = p.root / kGameExe, old = WithSuffix(exe, kOldSuffix), work = p.resources / L".update";
  const fs::path mine[] = {p.root / L"My mods" / L"a.txt", p.root / L"GoldenEye 007 - Copy.exe",
                           p.resources / L"music" / L"a.ogg", p.resources / L"userdata" / L"ge.toml",
                           p.resources / L"assets" / L"default.xex"};
  for (const fs::path& f : mine) Put(f, "mine");
  Put(exe, "new"), Put(old, "old");
  PutOldLauncherAway(p);
  CHECK(!fs::exists(old) && fs::exists(work));
  HANDLE running = CreateFileW((work / L"old-launcher.tmp").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  CHECK(!update::FinishUpdate(p.root));  // the old launcher still runs
  CloseHandle(running);
  CHECK(update::FinishUpdate(p.root) && !fs::exists(work));
  Put(old, "old");  // as v0.9.11's updater leaves it
  HANDLE window = CreateMutexW(nullptr, TRUE, L"Local\\GoldenEye007Update");
  CHECK(!update::FinishUpdate(p.root) && fs::exists(old));
  CloseHandle(window);
  CHECK(update::FinishUpdate(p.root) && !fs::exists(old) && Get(exe) == "new");
  Put(old, "old"), Put(WithSuffix(exe, kNewSuffix), "new");  // cut off before the last swap
  CHECK(update::FinishUpdate(p.root) && fs::exists(old));
  for (const fs::path& f : mine) CHECK(Get(f) == "mine");
}
}  // namespace
}  // namespace ge

int main() {
  const fs::path dir = fs::temp_directory_path() / L"ge_update_test \u00e9\u6f22";
  fs::remove_all(dir);
  fs::create_directories(dir);
  ge::Answers();
  ge::Zips(dir);
  ge::Swaps(dir);
  ge::CleansUp(dir);
  std::error_code ec;
  fs::remove_all(dir, ec);
  return Finish("update_test");
}
