// ge_texture_packs.cpp - see ge_texture_packs.h.

#include "ge_texture_packs.h"

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_thread.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_set>

#include "ge_open_folder.h"
#include "ge_paths.h"
#include "ge_texture_decode.h"
#include "ge_texture_files.h"
#include "ge_texture_made.h"
#include <rex/cvar.h>
#include <rex/logging/macros.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/ui/image_decode.h>

REXCVAR_DEFINE_STRING(ge_graphics_1, "Remastered", "Video",
                      "What Toggle Graphics shows first: Remastered, Classic or a texture pack's folder name");
REXCVAR_DEFINE_STRING(ge_graphics_2, "Classic", "Video",
                      "What Toggle Graphics shows second: Remastered, Classic or a texture pack's folder name");
REXCVAR_DEFINE_BOOL(ge_dump_textures, false, "Debug", "Test-only: Dump Textures on from the start");

namespace ge {
void PersistSettings();  // ge_native_menu.cpp
}

namespace ge::texpack {
namespace {

struct N64Texture {
  uint32_t sum;
  uint64_t key;
  uint8_t rank, how, opacity;
};
constexpr N64Texture kN64Textures[] = {  // in the order of their sums
#include "ge_n64_textures.inc"
};
static_assert(std::is_sorted(std::begin(kN64Textures), std::end(kN64Textures),
                             [](const N64Texture& a, const N64Texture& b) { return a.sum < b.sum; }));

struct RecompTexture {
  uint64_t name, key;
  uint8_t rank, looks;  // looks: 1 Remastered + 2 Classic
};
constexpr RecompTexture kRecompTextures[] = {  // in the order of their names
#include "ge_recomp_textures.inc"
};
static_assert(std::is_sorted(std::begin(kRecompTextures), std::end(kRecompTextures),
                             [](const RecompTexture& a, const RecompTexture& b) { return a.name < b.name; }));

constexpr const char* kLooks[] = {"Remastered", "Classic"};

std::string Lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
std::string Utf8(const std::filesystem::path& p) {
  const std::u8string s = p.u8string();
  return {s.begin(), s.end()};
}
std::filesystem::path FromUtf8(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

bool IsDds(const std::filesystem::path& file) { return Lower(Utf8(file.extension())) == ".dds"; }
bool IsPicture(const std::filesystem::path& file) {
  const std::string e = Lower(Utf8(file.extension()));
  return e == ".dds" || e == ".png" || e == ".jpg" || e == ".jpeg";
}

int LookNamed(const std::string& s) {
  const std::string l = Lower(s);
  return l == "remastered" ? 0 : l == "classic" ? 1 : -1;
}

const RecompTexture* FirstRecomp(uint64_t name) {
  return std::lower_bound(std::begin(kRecompTextures), std::end(kRecompTextures), name,
                          [](const RecompTexture& a, uint64_t n) { return a.name < n; });
}

std::shared_ptr<const Pack> ReadPack(const std::string& name) {
  static std::atomic<uint32_t> next_id{1};
  const std::filesystem::path folder = PacksFolder() / FromUtf8(name);
  std::error_code ec;
  // One folder name in the packs folder, never a path out of it.
  if (name.empty() || name.find_first_of("/\\:") != std::string::npos || name[0] == '.' ||
      !std::filesystem::is_directory(folder, ec))
    return nullptr;
  auto pack = std::make_shared<Pack>();
  pack->id = next_id++;
  pack->name = name;
  int count[2] = {};
  size_t others = 0;
  struct N64File {
    std::filesystem::path picture, colours, alpha;
  };
  std::map<uint32_t, N64File> n64;
  std::map<uint64_t, std::filesystem::path> recomp;
  std::filesystem::recursive_directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    std::error_code file_ec;
    if (!it->is_regular_file(file_ec) || !IsPicture(it->path())) continue;
    const uint64_t key = KeyInName(Utf8(it->path().stem()));
    if (N64Name name64; !key && !IsDds(it->path()) && ReadN64Name(Utf8(it->path().stem()), name64)) {
      N64File& f = n64[name64.sum];
      std::filesystem::path& have = name64.kind == N64Name::kPicture   ? f.picture
                                    : name64.kind == N64Name::kColours ? f.colours
                                                                       : f.alpha;
      if (have.empty() || it->path() < have) have = it->path();
      continue;
    }
    if (!key) {
      ++others;
      continue;
    }
    if (const RecompTexture* t = FirstRecomp(key); t != std::end(kRecompTextures) && t->name == key) {
      std::filesystem::path& have = recomp[key];
      if (have.empty() || it->path() < have) have = it->path();
      continue;
    }
    // Two pictures for one texture: always the same one, whatever order the folder is in.
    std::filesystem::path& have = pack->pictures[key].path;
    if (have.empty() || it->path() < have) have = it->path();
    for (const auto& part : it->path().lexically_relative(folder).parent_path()) {
      if (const int look = LookNamed(Utf8(part)); look >= 0) ++count[look];
    }
  }
  // The N64 pictures, for the textures the pack has none of its own for.
  std::unordered_map<uint64_t, int> rank;
  size_t used = 0;
  for (const auto& [sum, f] : n64) {
    const bool whole = !f.picture.empty();
    if (!whole && f.colours.empty()) continue;
    bool any = false;
    const N64Texture* t = std::lower_bound(std::begin(kN64Textures), std::end(kN64Textures), sum,
                                           [](const N64Texture& a, uint32_t s) { return a.sum < s; });
    for (; t != std::end(kN64Textures) && t->sum == sum; ++t) {
      any = true;
      const auto r = rank.find(t->key);
      if (r == rank.end() ? pack->pictures.count(t->key) != 0 : r->second <= t->rank) continue;
      rank[t->key] = t->rank;
      pack->pictures[t->key] = {whole ? f.picture : f.colours, whole ? std::filesystem::path() : f.alpha, (t->how & 1) != 0, t->opacity,
                               (t->how & 2) != 0};
    }
    used += any;
  }
  if (!n64.empty()) {
    count[1] += static_cast<int>(rank.size());
    REXKRNL_INFO("GETEX pack \"{}\": {} N64 textures, {} of them known here, for {} Classic ones", name, n64.size(), used,
                 rank.size());
  }
  if (count[0] != count[1]) pack->look = count[1] > count[0] ? 1 : 0;
  // The other recompilation's, the same way.
  if (!recomp.empty()) {
    std::unordered_map<uint64_t, int> recomp_rank;
    int looks[2] = {};
    for (const auto& [sum, path] : recomp) {
      for (const RecompTexture* t = FirstRecomp(sum); t != std::end(kRecompTextures) && t->name == sum; ++t) {
        const auto r = recomp_rank.find(t->key);
        if (r == recomp_rank.end() ? pack->pictures.count(t->key) != 0 : r->second <= t->rank) continue;
        if (r == recomp_rank.end()) looks[0] += t->looks & 1, looks[1] += t->looks >> 1;
        recomp_rank[t->key] = t->rank;
        pack->pictures[t->key] = {path};
      }
    }
    if (!count[0] && !count[1] && looks[0] != looks[1]) {
      // Made for both looks: over the one the slot is for.
      if (std::min(looks[0], looks[1]) * 4 < std::max(looks[0], looks[1])) pack->look = looks[1] > looks[0] ? 1 : 0;
    }
    REXKRNL_INFO("GETEX pack \"{}\": {} names of the other recompilation, for {} Remastered and {} Classic textures", name,
                 recomp.size(), looks[0], looks[1]);
  }
  std::ifstream in(folder / "pack.txt");
  for (std::string line; std::getline(in, line);) {
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const auto trim = [](std::string s) {
      std::erase_if(s, [](unsigned char c) { return std::isspace(c) || c == '"'; });
      return Lower(s);
    };
    if (trim(line.substr(0, eq)) == "look") {
      if (const int look = LookNamed(trim(line.substr(eq + 1))); look >= 0) pack->look = look;
    }
  }
  REXKRNL_INFO("GETEX pack \"{}\": {} pictures{}, over {}", name, pack->pictures.size(),
               others ? " (and " + std::to_string(others) + " without a texture's name)" : std::string(),
               pack->look < 0 ? "either look" : kLooks[pack->look]);
  return pack;
}

std::mutex g_mutex;
std::shared_ptr<const Slots> g_slots;

const char* SlotCvar(int slot) { return slot ? "ge_graphics_2" : "ge_graphics_1"; }

}  // namespace

std::filesystem::path PacksFolder() { return DataRoot() / "texture-packs"; }
std::filesystem::path DumpFolder() { return DataRoot() / "texture-dump"; }

std::string Chosen(int slot) { return slot ? REXCVAR_GET(ge_graphics_2) : REXCVAR_GET(ge_graphics_1); }

void Refresh() {
  static uint32_t serial = 0;
  auto next = std::make_shared<Slots>();
  for (int i = 0; i < 2; ++i) {
    const std::string name = Chosen(i);
    const int look = LookNamed(name);
    next->slot[i].classic = look >= 0 ? look == 1 : i == 1;
    if (look >= 0) continue;
    next->slot[i].pack = i == 1 && name == Chosen(0) ? next->slot[0].pack : ReadPack(name);
    if (!next->slot[i].pack) {
      REXKRNL_WARN("GETEX Graphics {}: the pack \"{}\" is not there; {} is shown", i + 1, name, kLooks[i]);
    } else if (next->slot[i].pack->look >= 0) {
      next->slot[i].classic = next->slot[i].pack->look == 1;
    }
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  next->serial = ++serial;
  g_slots = std::move(next);
}

std::shared_ptr<const Slots> Current() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_slots) return g_slots;
  }
  Refresh();
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_slots;
}

std::vector<std::string> Choices() {
  std::vector<std::string> packs;
  std::error_code ec;
  std::filesystem::directory_iterator it(PacksFolder(), ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    std::error_code dir_ec;
    const std::string name = Utf8(it->path().filename());
    if (it->is_directory(dir_ec) && !name.empty() && name[0] != '.' && LookNamed(name) < 0) packs.push_back(name);
  }
  std::sort(packs.begin(), packs.end());
  packs.insert(packs.begin(), std::begin(kLooks), std::end(kLooks));
  return packs;
}

void Choose(int slot, const std::string& name) {
  rex::cvar::SetFlagByName(SlotCvar(slot), name);
  PersistSettings();
  Refresh();
}

// ---- names ----

std::string PictureName(uint64_t key, uint32_t w, uint32_t h) {
  char text[48];
  std::snprintf(text, sizeof(text), "%ux%u_%016llx", w, h, static_cast<unsigned long long>(key));
  return text;
}

uint64_t KeyInName(const std::string& stem) {
  if (stem.size() < 16) return 0;
  const size_t at = stem.size() - 16;
  if (at && std::isalnum(static_cast<unsigned char>(stem[at - 1]))) return 0;  // part of a longer word
  uint64_t key = 0;
  for (size_t i = at; i < stem.size(); ++i) {
    const auto c = static_cast<unsigned char>(stem[i]);
    if (!std::isxdigit(c)) return 0;
    key = key << 4 | static_cast<uint64_t>(std::isdigit(c) ? c - '0' : std::tolower(c) - 'a' + 10);
  }
  return key;
}

bool ReadN64Name(const std::string& stem, N64Name& out) {
  // <game>#<checksum>#<format>#<size>[#<palette's checksum>]_<kind>
  const size_t at = stem.find('#');
  if (at == std::string::npos || stem.size() < at + 13 || stem[at + 9] != '#') return false;
  out.sum = 0;
  for (size_t i = at + 1; i < at + 9; ++i) {
    const auto c = static_cast<unsigned char>(stem[i]);
    if (!std::isxdigit(c)) return false;
    out.sum = out.sum << 4 | static_cast<uint32_t>(std::isdigit(c) ? c - '0' : std::tolower(c) - 'a' + 10);
  }
  const size_t line = stem.rfind('_');
  if (line == std::string::npos || line < at + 12) return false;
  const std::string kind = Lower(stem.substr(line + 1));
  if (kind == "all" || kind == "cibyrgba" || kind == "allcibyrgba") return out.kind = N64Name::kPicture, true;
  if (kind == "rgb") return out.kind = N64Name::kColours, true;
  if (kind == "a") return out.kind = N64Name::kAlpha, true;
  return false;
}

// ---- pictures ----

namespace {

// BC7, mode 6 only: one pair of RGBA end colours (7 bits and a shared low bit each)
// and 16 steps between them. A quarter of RGBA8's size, close to it in quality.
void EncodeBlock(const uint8_t* px, uint8_t* out) {
  float mean[4] = {}, c[16][4];
  for (int i = 0; i < 16; ++i) {
    for (int k = 0; k < 4; ++k) mean[k] += c[i][k] = px[i * 4 + k];
  }
  for (float& m : mean) m /= 16;
  float cov[4][4] = {};
  for (int i = 0; i < 16; ++i) {
    for (int a = 0; a < 4; ++a) {
      for (int b = a; b < 4; ++b) cov[a][b] += (c[i][a] - mean[a]) * (c[i][b] - mean[b]);
    }
  }
  for (int a = 0; a < 4; ++a) {
    for (int b = 0; b < a; ++b) cov[a][b] = cov[b][a];
  }
  // The direction the colours spread in most.
  float axis[4] = {1, 1, 1, 1};
  int big = 0;
  for (int k = 1; k < 4; ++k) {
    if (cov[k][k] > cov[big][big]) big = k;
  }
  for (int k = 0; k < 4; ++k) axis[k] = cov[big][k];
  for (int n = 0; n < 6; ++n) {
    float next[4], top = 0;
    for (int a = 0; a < 4; ++a) {
      next[a] = cov[a][0] * axis[0] + cov[a][1] * axis[1] + cov[a][2] * axis[2] + cov[a][3] * axis[3];
      top = std::max(top, std::abs(next[a]));
    }
    if (top < 1e-6f) break;
    for (int a = 0; a < 4; ++a) axis[a] = next[a] / top;
  }
  const float length = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2] + axis[3] * axis[3];
  float lo = 0, hi = 0;
  if (length > 1e-6f) {
    for (int i = 0; i < 16; ++i) {
      float t = 0;
      for (int k = 0; k < 4; ++k) t += (c[i][k] - mean[k]) * axis[k];
      t /= length;
      lo = std::min(lo, t);
      hi = std::max(hi, t);
    }
  }
  float e[2][4];
  for (int k = 0; k < 4; ++k) e[0][k] = mean[k] + axis[k] * lo, e[1][k] = mean[k] + axis[k] * hi;

  static constexpr int kWeights[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
  int best_q[2][4] = {}, best_p[2] = {}, best_index[16] = {};
  float best = 1e30f;
  for (int pass = 0; pass < 2; ++pass) {
    int q[2][4], p[2];
    float value[2][4];
    for (int s = 0; s < 2; ++s) {
      float least = 1e30f;
      // Solid stays exactly solid (alpha 255 needs the low bit): the game cuts out at nearly 1,
      // so 254 made holes in large see-through pictures.
      for (int bit = e[s][3] > 254.5f ? 1 : 0; bit < 2; ++bit) {
        int t[4];
        float error = 0;
        for (int k = 0; k < 4; ++k) {
          t[k] = std::clamp(static_cast<int>(std::lround((e[s][k] - bit) / 2)), 0, 127);
          const float d = static_cast<float>(t[k] * 2 + bit) - e[s][k];
          error += d * d;
        }
        if (error >= least) continue;
        least = error;
        p[s] = bit;
        for (int k = 0; k < 4; ++k) q[s][k] = t[k], value[s][k] = static_cast<float>(t[k] * 2 + bit);
      }
    }
    float d[4], dd = 0;
    for (int k = 0; k < 4; ++k) d[k] = value[1][k] - value[0][k], dd += d[k] * d[k];
    int index[16];
    float error = 0;
    for (int i = 0; i < 16; ++i) {
      float t = 0;
      if (dd > 0) {
        for (int k = 0; k < 4; ++k) t += (c[i][k] - value[0][k]) * d[k];
        t = std::clamp(t / dd, 0.0f, 1.0f);
      }
      index[i] = static_cast<int>(t * 15 + 0.5f);
      const float w = static_cast<float>(kWeights[index[i]]) / 64;
      for (int k = 0; k < 4; ++k) {
        const float x = value[0][k] + d[k] * w - c[i][k];
        error += x * x;
      }
    }
    if (error < best) {
      best = error;
      std::memcpy(best_q, q, sizeof(q));
      std::memcpy(best_p, p, sizeof(p));
      std::memcpy(best_index, index, sizeof(index));
    }
    // Better end colours for these steps (least squares), once.
    float aa = 0, ab = 0, bb = 0, xa[4] = {}, xb[4] = {};
    for (int i = 0; i < 16; ++i) {
      const float w = static_cast<float>(kWeights[index[i]]) / 64, v = 1 - w;
      aa += v * v, ab += v * w, bb += w * w;
      for (int k = 0; k < 4; ++k) xa[k] += v * c[i][k], xb[k] += w * c[i][k];
    }
    const float det = aa * bb - ab * ab;
    if (std::abs(det) < 1e-4f) break;
    for (int k = 0; k < 4; ++k) {
      e[0][k] = std::clamp((xa[k] * bb - xb[k] * ab) / det, 0.0f, 255.0f);
      e[1][k] = std::clamp((xb[k] * aa - xa[k] * ab) / det, 0.0f, 255.0f);
    }
  }
  if (best_index[0] > 7) {  // the first step is stored without its top bit
    for (int& i : best_index) i = 15 - i;
    for (int k = 0; k < 4; ++k) std::swap(best_q[0][k], best_q[1][k]);
    std::swap(best_p[0], best_p[1]);
  }
  uint64_t bits[2] = {};
  int at = 0;
  const auto put = [&](uint32_t v, int n) {
    for (int i = 0; i < n; ++i, ++at) bits[at >> 6] |= static_cast<uint64_t>(v >> i & 1) << (at & 63);
  };
  put(1u << 6, 7);
  for (int k = 0; k < 4; ++k) put(static_cast<uint32_t>(best_q[0][k]), 7), put(static_cast<uint32_t>(best_q[1][k]), 7);
  put(static_cast<uint32_t>(best_p[0]), 1);
  put(static_cast<uint32_t>(best_p[1]), 1);
  put(static_cast<uint32_t>(best_index[0]), 3);
  for (int i = 1; i < 16; ++i) put(static_cast<uint32_t>(best_index[i]), 4);
  std::memcpy(out, bits, 16);
}

}  // namespace

void Build(std::vector<uint8_t> rgba, uint32_t w, uint32_t h, Picture& out) {
  out = {};
  out.width = w;
  out.height = h;
  const bool bc7 = w % 4 == 0 && h % 4 == 0 && w * h > 256 * 256;  // (sharp little pictures stay exact)
  out.format = bc7 ? Picture::kBc7 : Picture::kRgba8;
  size_t total = 0;
  for (uint32_t lw = w, lh = h;; lw = std::max(1u, lw / 2), lh = std::max(1u, lh / 2)) {
    const uint32_t rows = bc7 ? (lh + 3) / 4 : lh, bytes = bc7 ? (lw + 3) / 4 * 16 : lw * 4;
    const uint32_t pitch = (bytes + 255) & ~255u;
    out.levels.push_back({lw, lh, rows, pitch, total});
    total += size_t{pitch} * rows;
    if (lw == 1 && lh == 1) break;
  }
  out.data.resize(total);
  std::vector<uint8_t> next;
  for (size_t l = 0; l < out.levels.size(); ++l) {
    const Picture::Level& lv = out.levels[l];
    if (l) {
      const Picture::Level& up = out.levels[l - 1];
      next.resize(size_t{lv.w} * lv.h * 4);
      for (uint32_t y = 0; y < lv.h; ++y) {
        const uint8_t* a = &rgba[size_t{std::min(y * 2, up.h - 1)} * up.w * 4];
        const uint8_t* b = &rgba[size_t{std::min(y * 2 + 1, up.h - 1)} * up.w * 4];
        uint8_t* d = &next[size_t{y} * lv.w * 4];
        for (uint32_t x = 0; x < lv.w; ++x) {
          const uint32_t i = std::min(x * 2, up.w - 1) * 4, k = std::min(x * 2 + 1, up.w - 1) * 4;
          for (uint32_t n = 0; n < 4; ++n) d[x * 4 + n] = static_cast<uint8_t>((a[i + n] + a[k + n] + b[i + n] + b[k + n] + 2) >> 2);
        }
      }
      rgba.swap(next);
    }
    uint8_t* to = &out.data[lv.offset];
    if (!bc7) {
      for (uint32_t y = 0; y < lv.h; ++y) std::memcpy(to + size_t{y} * lv.row_pitch, &rgba[size_t{y} * lv.w * 4], size_t{lv.w} * 4);
      continue;
    }
    for (uint32_t by = 0; by < lv.rows; ++by) {
      for (uint32_t bx = 0; bx < (lv.w + 3) / 4; ++bx) {
        uint8_t px[64];
        for (uint32_t y = 0; y < 4; ++y) {
          for (uint32_t x = 0; x < 4; ++x)
            std::memcpy(px + (y * 4 + x) * 4,
                        &rgba[(size_t{std::min(by * 4 + y, lv.h - 1)} * lv.w + std::min(bx * 4 + x, lv.w - 1)) * 4], 4);
        }
        EncodeBlock(px, to + size_t{by} * lv.row_pitch + bx * 16);
      }
    }
  }
}

// A DDS file's blocks and mips go to the graphics card as they are.
bool ReadDds(const std::vector<uint8_t>& file, Picture& out, std::string& problem) {
  out = {};
  const auto u32 = [&](size_t at) {
    return static_cast<uint32_t>(file[at]) | static_cast<uint32_t>(file[at + 1]) << 8 | static_cast<uint32_t>(file[at + 2]) << 16 |
           static_cast<uint32_t>(file[at + 3]) << 24;
  };
  if (file.size() < 128 || std::memcmp(file.data(), "DDS ", 4) != 0 || u32(4) != 124) return problem = "it is not a DDS picture", false;
  uint32_t h = u32(12), w = u32(16), said = std::max(1u, u32(28));
  const std::string code(reinterpret_cast<const char*>(&file[84]), 4);
  const bool coded = (u32(80) & 4) != 0;  // DDPF_FOURCC
  size_t at = 128;
  int format = -1;
  if (coded && code == "DXT1") format = Picture::kBc1;
  if (coded && (code == "DXT2" || code == "DXT3")) format = Picture::kBc2;
  if (coded && (code == "DXT4" || code == "DXT5")) format = Picture::kBc3;
  if (coded && code == "DX10" && file.size() >= 148) {
    at = 148;
    const uint32_t dxgi = u32(128);
    if (u32(132) == 3 && u32(140) <= 1) {  // one 2D picture
      if (dxgi >= 70 && dxgi <= 72) format = Picture::kBc1;
      if (dxgi >= 73 && dxgi <= 75) format = Picture::kBc2;
      if (dxgi >= 76 && dxgi <= 78) format = Picture::kBc3;
      if (dxgi >= 97 && dxgi <= 99) format = Picture::kBc7;
    }
  }
  if (format < 0) return problem = "its kind of DDS is not known here (DXT1, DXT3, DXT5 and BC7 are)", false;
  if (!w || !h || w > 65536 || h > 65536) return problem = "it is not a DDS picture", false;
  out.format = static_cast<Picture::Format>(format);
  const uint32_t block = out.block_bytes();
  // One larger than it may be starts at its first mip that fits.
  size_t read = at;
  for (; (w > kLargestSide || h > kLargestSide) && said > 1; --said) {
    read += size_t{(w + 3) / 4} * ((h + 3) / 4) * block;
    w = std::max(1u, w / 2), h = std::max(1u, h / 2);
  }
  if (read > file.size()) return problem = "the file is cut short", false;
  if (w > kLargestSide || h > kLargestSide) return problem = "it is larger than 4096 on a side", false;
  if (w % 4 || h % 4) return problem = "its sides are not multiples of 4", false;
  out.width = w;
  out.height = h;
  // As many of its mips as there are and as the file really holds.
  size_t total = 0;
  for (uint32_t lw = w, lh = h; out.levels.size() < said; lw = std::max(1u, lw / 2), lh = std::max(1u, lh / 2)) {
    const uint32_t rows = (lh + 3) / 4, bytes = (lw + 3) / 4 * block, pitch = (bytes + 255) & ~255u;
    if (file.size() - read < size_t{bytes} * rows) break;
    out.data.resize(total + size_t{pitch} * rows);
    for (uint32_t y = 0; y < rows; ++y) std::memcpy(&out.data[total + size_t{y} * pitch], &file[read + size_t{y} * bytes], bytes);
    out.levels.push_back({lw, lh, rows, pitch, total});
    total += size_t{pitch} * rows;
    read += size_t{bytes} * rows;
    if (lw == 1 && lh == 1) break;
  }
  if (out.levels.empty()) return problem = "the file is cut short", false;
  return true;
}

namespace {
bool ReadFile(const std::filesystem::path& file, std::vector<uint8_t>& bytes, std::string& problem) {
  std::error_code ec;
  const uintmax_t size = std::filesystem::file_size(file, ec);
  if (ec || !size || size > (uintmax_t{256} << 20)) return problem = "it cannot be read", false;
  bytes.resize(static_cast<size_t>(size));
  std::ifstream in(file, std::ios::binary);
  if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
    return problem = "it cannot be read", false;
  return true;
}
bool ReadPicture(const std::filesystem::path& file, std::vector<uint8_t>& rgba, int& w, int& h, std::string& problem) {
  std::vector<uint8_t> bytes;
  if (!ReadFile(file, bytes, problem)) return false;
  rgba = rex::ui::DecodeImageRGBA(bytes.data(), bytes.size(), w, h);
  if (rgba.empty() || w < 1 || h < 1) return problem = "it is not a PNG or JPEG picture", false;
  if (static_cast<uint32_t>(w) > kLargestSide || static_cast<uint32_t>(h) > kLargestSide)
    return problem = "it is larger than 4096 on a side", false;
  return true;
}
}  // namespace

bool Load(const File& file, Picture& out, std::string& problem) {
  std::vector<uint8_t> rgba, alpha;
  int w = 0, h = 0, aw = 0, ah = 0;
  if (IsDds(file.path)) {
    std::vector<uint8_t> bytes;
    return ReadFile(file.path, bytes, problem) && ReadDds(bytes, out, problem);
  }
  if (!ReadPicture(file.path, rgba, w, h, problem)) return false;
  if (!file.alpha.empty() && ReadPicture(file.alpha, alpha, aw, ah, problem) && aw == w && ah == h) {
    for (size_t i = 0; i < rgba.size(); i += 4) rgba[i + 3] = alpha[i];
  }
  if (file.opacity != 255) {
    for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = static_cast<uint8_t>(rgba[i] * file.opacity / 255);
  }
  if (file.solid) {
    for (size_t i = 0; i < rgba.size(); i += 4) {
      const uint32_t a = rgba[i + 3];
      if (a == 255) continue;
      for (size_t k = 0; k < 3; ++k) rgba[i + k] = static_cast<uint8_t>(rgba[i + k] * a / 255);
      rgba[i + 3] = 255;
    }
  }
  if (file.flip) {
    const size_t row = static_cast<size_t>(w) * 4;
    for (int y = 0; y < h / 2; ++y)
      std::swap_ranges(rgba.begin() + static_cast<ptrdiff_t>(row * y), rgba.begin() + static_cast<ptrdiff_t>(row * (y + 1)),
                       rgba.begin() + static_cast<ptrdiff_t>(row * (h - 1 - y)));
  }
  Build(std::move(rgba), static_cast<uint32_t>(w), static_cast<uint32_t>(h), out);
  return true;
}

// ---- the dump ----

namespace {

struct DumpJob {
  std::filesystem::path file;
  std::vector<uint8_t> rgba;
  uint32_t w, h;
  uint64_t key;
  bool classic;
};
struct Dumper {
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<DumpJob> jobs;
  // In the folder, or on the way there.
  std::unordered_set<uint64_t> have[2];
  std::filesystem::path writing;  // by the thread, now
  bool ready = false, started = false;
};
Dumper& D() {
  static Dumper* d = new Dumper;  // its thread outlives everything
  return *d;
}
std::atomic<bool> g_dumping{false};

const char* StageName(uint32_t stage) {
  switch (stage) {
    case 9: return "Bunker 1";
    case 20: return "Silo";
    case 22: return "Statue";
    case 23: return "Control";
    case 24: return "Archives";
    case 25: return "Train";
    case 26: return "Frigate";
    case 27: return "Bunker 2";
    case 28: return "Aztec";
    case 29: return "Streets";
    case 30: return "Depot";
    case 32: return "Egyptian";
    case 33: return "Dam";
    case 34: return "Facility";
    case 35: return "Runway";
    case 36: return "Surface 1";
    case 37: return "Jungle";
    case 39: return "Caverns";
    case 41: return "Cradle";
    case 43: return "Surface 2";
    case 54: return "Credits";
    case 90: return "Menus";
    default: return nullptr;
  }
}

constexpr const char* kUnfinished = ".part";  // a file still being written

// What an earlier run saved stays, wherever it was moved to in the folder. (Locked.)
void ReadDumpFolder(Dumper& d) {
  d.ready = true;
  for (int look = 0; look < 2; ++look) {
    std::unordered_set<uint64_t>& have = d.have[look];
    have.clear();
    for (const DumpJob& job : d.jobs)
      if (job.classic == (look == 1)) have.insert(job.key);
    std::vector<std::filesystem::path> unfinished;
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(DumpFolder() / kLooks[look], ec), end;
    for (; !ec && it != end; it.increment(ec)) {
      if (it->path().extension() == kUnfinished) {
        unfinished.push_back(it->path());
      } else if (const uint64_t key = KeyInName(Utf8(it->path().stem()))) {
        have.insert(key);
      }
    }
    for (const auto& file : unfinished)  // of a game that was closed meanwhile
      if (file != d.writing) std::filesystem::remove(file, ec);
  }
}

// Written beside its place and then moved there, so that the folder never holds half a picture.
bool SavePicture(const std::filesystem::path& file, std::vector<uint8_t>& rgba, uint32_t w, uint32_t h) {
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  SDL_Surface* s = SDL_CreateSurfaceFrom(static_cast<int>(w), static_cast<int>(h), SDL_PIXELFORMAT_RGBA32, rgba.data(),
                                         static_cast<int>(w * 4));
  SDL_IOStream* png = SDL_IOFromDynamicMem();
  bool ok = s && png && SDL_SavePNG_IO(s, png, false);
  if (s) SDL_DestroySurface(s);
  if (ok) {
    const auto* bytes = static_cast<const char*>(
        SDL_GetPointerProperty(SDL_GetIOProperties(png), SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, nullptr));
    const Sint64 size = SDL_GetIOSize(png);
    std::filesystem::path part = file;
    part += kUnfinished;
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    ok = bytes && size > 0 && out.write(bytes, static_cast<std::streamsize>(size));
    out.close();
    ok = ok && !out.fail();
    if (ok) {
      std::filesystem::rename(part, file, ec);
      ok = !ec;
    }
    if (!ok) std::filesystem::remove(part, ec);
  }
  if (png) SDL_CloseIO(png);
  if (!ok) REXKRNL_WARN("GETEX could not save {}", Utf8(file));
  return ok;
}

std::filesystem::path DumpFile(int look, const std::string& folder, uint64_t key, uint32_t w, uint32_t h) {
  return DumpFolder() / kLooks[look] / folder / (PictureName(key, w, h) + ".png");
}

void DumpThread() {
  Dumper& d = D();
  for (;;) {
    DumpJob job;
    {
      std::unique_lock<std::mutex> lock(d.mutex);
      d.writing.clear();
      d.wake.wait(lock, [&] { return !d.jobs.empty(); });
      job = std::move(d.jobs.front());
      d.jobs.pop_front();
      d.writing = job.file;
      d.writing += kUnfinished;
    }
    if (SavePicture(job.file, job.rgba, job.w, job.h)) continue;
    std::lock_guard<std::mutex> lock(d.mutex);
    d.have[job.classic].erase(job.key);
  }
}

}  // namespace

bool Dumping() { return g_dumping.load(std::memory_order_relaxed) || REXCVAR_GET(ge_dump_textures); }
void SetDumping(bool on) { g_dumping = on; }

bool WantDump(uint64_t key, bool classic) {
  Dumper& d = D();
  std::lock_guard<std::mutex> lock(d.mutex);
  if (!d.ready) ReadDumpFolder(d);
  return d.have[classic].insert(key).second;
}

void Dump(uint64_t key, bool classic, uint32_t stage, std::vector<uint8_t> rgba, uint32_t w, uint32_t h) {
  const char* level = StageName(stage);
  Dumper& d = D();
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    d.jobs.push_back({DumpFile(classic, level ? std::string(level) : "Level " + std::to_string(stage), key, w, h),
                      std::move(rgba), w, h, key, classic});
    if (!d.started) {
      d.started = true;
      std::thread(DumpThread).detach();
    }
  }
  d.wake.notify_one();
}

// ---- Dump All Textures ----

namespace {

struct AllDumper {
  std::mutex mutex;  // for `state`, but not its numbers:
  DumpAllState state;
  std::atomic<uint32_t> total{0}, done{0}, saved{0}, unread{0};
  std::atomic<uint64_t> work{0}, work_done{0};      // texels
  std::atomic<uint64_t> bytes{1}, bytes_read{0};    // of the game's files, in the first look through them
  std::atomic<bool> stop{false};
};
AllDumper& A() {
  static AllDumper* a = new AllDumper;  // its threads outlive everything
  return *a;
}

// The pictures of the game's that the port touches up when it loads them (ge_texture_made.h),
// by the checksum the files have them under.
bool TouchUp(uint64_t key, std::vector<uint8_t>& file, const texfiles::Texture& t) {
  uint8_t* const data = file.data() + t.data;
  const size_t bytes = size_t{(t.width / 4 + 31) & ~31u} * ((t.height / 4 + 31) & ~31u) * 8;  // (all are DXT1)
  if (bytes > t.size) return false;
  switch (key) {
    case 0xDDAEFEA420939778ull: made::SmoothControlFloor(data, bytes); return true;
    case 0xFF90B701E6EBEAE2ull: made::LiftWatchKnob(data, bytes); return true;
    case 0x25FA62BAC9500BA5ull:
    case 0xBAC3BDE9674B3668ull: made::ClearVinesCorner(data, t.width); return true;
    default: return false;
  }
}

// A picture of the port's own, which it draws in place of one of the game's.
struct Own {
  int looks = 0;
  std::string folder;
  uint64_t key = 0;
  uint32_t width = 0, height = 0;
  std::vector<uint8_t> rgba;
};
// `data`: as the game stores DXT pictures (empty: that one is switched off).
void AddOwn(std::vector<Own>& out, int looks, const char* folder, const std::vector<uint8_t>& data, uint32_t side, bool dxt5) {
  if (data.empty()) return;
  texfiles::Texture t;
  t.width = t.height = side;
  t.format = dxt5 ? 20 : 18;
  t.endian = 1;
  t.swizzle = 0x688;
  t.tiled = true;
  t.levels = 9;
  t.size = data.size();
  Own own{looks, folder};
  own.width = own.height = side;
  if (texfiles::Key(data.data(), t, own.key) && texfiles::Pixels(data.data(), t, own.rgba)) out.push_back(std::move(own));
}

// One picture of the game's files, and where it goes for each look (-1: not for it).
struct Item {
  uint32_t texture;
  uint32_t width, height;
  uint64_t key;
  uint64_t touched = 0;      // its checksum before the port touched it up
  int folder[2] = {-1, -1};  // the package whose folder it gets
};

bool ReadWhole(const std::filesystem::path& file, std::vector<uint8_t>& bytes) {
  std::string problem;
  return ReadFile(file, bytes, problem);
}

// How much work a picture is, for the progress bar: its texels, and some for the file itself.
uint64_t Work(uint32_t w, uint32_t h) { return uint64_t{w} * h + 20000; }

// Runs `work(0..count-1)` on some of the PC's cores, out of the game's way.
void OnThreads(size_t count, const std::function<void(size_t)>& work) {
  std::atomic<size_t> next{0};
  const auto run = [&] {
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    for (size_t i; !A().stop.load() && (i = next++) < count;) work(i);
  };
  std::vector<std::thread> threads;
  const unsigned n = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u);
  for (unsigned i = 0; i < n; ++i) threads.emplace_back(run);
  for (std::thread& t : threads) t.join();
}

// The disk's own reason when a picture could not be written.
std::string WhyNotSaved() {
  std::error_code ec;
  const auto space = std::filesystem::space(DumpFolder(), ec);
  return !ec && space.available < (uintmax_t{16} << 20) ? "The disk is full." : "Cannot write to the dump folder.";
}

void DumpAllThread(int looks) {
  AllDumper& a = A();
  const auto began = std::chrono::steady_clock::now();
  const auto finish = [&](DumpAllState::What what, std::string problem = {}) {
    REXKRNL_INFO("GETEX Dump All Textures {}: {} of {} done, {} saved, {} unread, {:.1f} s{}{}",
                 what == DumpAllState::kDone ? "finished" : what == DumpAllState::kStopped ? "stopped" : "failed", a.done.load(),
                 a.total.load(), a.saved.load(), a.unread.load(),
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(), problem.empty() ? "" : ": ", problem);
    std::lock_guard<std::mutex> lock(a.mutex);
    a.state.what = what;
    a.state.problem = std::move(problem);
  };
  {
    Dumper& d = D();
    std::lock_guard<std::mutex> lock(d.mutex);
    ReadDumpFolder(d);  // as it is now: the player may have emptied it
  }
  std::filesystem::path assets = DataRoot() / "assets";
  if (auto* kernel = rex::system::kernel_state(); kernel && kernel->emulator() && !kernel->emulator()->game_data_root().empty())
    assets = kernel->emulator()->game_data_root();
  std::vector<texfiles::Package> packages = texfiles::List(assets / "files");
  std::erase_if(packages, [&](const texfiles::Package& p) { return !(p.looks & looks); });
  if (packages.empty()) return finish(DumpAllState::kFailed, "The game's files were not found.");

  // First which pictures there are. Many are in several files: each look gets one of each.
  uint64_t bytes = 0;
  for (const auto& p : packages) bytes += p.bytes;
  a.bytes = std::max<uint64_t>(bytes, 1);
  std::vector<std::vector<Item>> items(packages.size());
  std::vector<Own> own;
  std::mutex own_mutex;
  OnThreads(packages.size(), [&](size_t i) {
    std::vector<uint8_t> file;
    std::vector<texfiles::Texture> textures;
    int unread = 0;
    if (!ReadWhole(packages[i].path, file) || !texfiles::Read(file, textures, unread)) {
      REXKRNL_WARN("GETEX {} could not be read", Utf8(packages[i].path));
      ++unread;
    }
    for (size_t t = 0; t < textures.size() && !a.stop; ++t) {
      Item item{static_cast<uint32_t>(t), textures[t].width, textures[t].height, 0};
      if (!texfiles::Key(file.data(), textures[t], item.key)) {
        ++unread;
        continue;
      }
      if (packages[i].name == "new/background/aztec" && packages[i].looks & looks) {
        const texfiles::Texture& from = textures[t];
        const uint8_t* const data = file.data() + from.data;
        const bool wall = item.key == 0x7C05E8F092AD2B53ull && from.size >= 0x20000;
        const std::vector<uint8_t> made =
            wall ? made::AztecDoors(data)
            : from.format == 18 || from.format == 20
                ? made::Sharper(data, from.size, from.width, from.height, from.format == 20, from.levels > 1)
                : std::vector<uint8_t>();
        std::lock_guard<std::mutex> lock(own_mutex);
        AddOwn(own, 1, "Aztec", made, wall ? 512 : 256, !wall);
      }
      if (const uint64_t was = item.key; TouchUp(was, file, textures[t])) {
        items[i].push_back(item);  // (the game can show it for a moment before the change)
        item.touched = was;
        if (!texfiles::Key(file.data(), textures[t], item.key)) continue;
      }
      items[i].push_back(item);
    }
    if (unread) REXKRNL_WARN("GETEX {}: {} not read", packages[i].name, unread);
    a.unread += static_cast<uint32_t>(unread);
    a.bytes_read += packages[i].bytes;
  });
  if (a.stop) return finish(DumpAllState::kStopped);
  for (const bool classic : {false, true}) {
    AddOwn(own, classic ? 2 : 1, "Dam", made::CaiusWord(true, classic), 256, true);
    AddOwn(own, classic ? 2 : 1, "Depot", made::CaiusWord(false, classic), 256, true);
  }
  AddOwn(own, 3, "Weapons", made::Plastique(), 512, false);
  for (std::vector<uint8_t>& rgba : made::Portraits()) {
    constexpr uint32_t kWidth = 129, kHeight = 133;
    Own picture{3, "Menus", texdecode::texture_key(rgba.data(), kHeight, kWidth * 4, kWidth * 4, kWidth, kHeight), kWidth, kHeight};
    picture.rgba = std::move(rgba);
    own.push_back(std::move(picture));
  }
  std::unordered_map<uint64_t, Item*> first;
  uint32_t total = 0;
  uint64_t work = 0;
  for (Own& picture : own) {
    picture.looks &= looks;
    total += static_cast<uint32_t>((picture.looks & 1) + (picture.looks >> 1));
    work += Work(picture.width, picture.height);
  }
  std::vector<std::pair<uint64_t, size_t>> order;  // the packages with the most work first
  for (size_t i = 0; i < packages.size(); ++i) {
    for (Item& item : items[i]) {
      Item* const to = first.try_emplace(item.key, &item).first->second;
      for (int look = 0; look < 2; ++look) {
        if (!(packages[i].looks & looks & 1 << look) || to->folder[look] >= 0) continue;
        to->folder[look] = static_cast<int>(i);
        ++total;
      }
    }
  }
  for (size_t i = 0; i < packages.size(); ++i) {
    std::erase_if(items[i], [](const Item& item) { return item.folder[0] < 0 && item.folder[1] < 0; });
    uint64_t texels = 0;
    for (const Item& item : items[i]) texels += Work(item.width, item.height);
    work += texels;
    if (texels) order.push_back({texels, i});
  }
  std::sort(order.begin(), order.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
  a.work = std::max<uint64_t>(work, 1);
  a.total = total;

  // Saves one picture for the looks it has a folder for; `pixels` gives it, when it is needed.
  const auto save = [&](uint64_t key, uint32_t width, uint32_t height, const std::string* const (&folder)[2],
                        const std::function<std::vector<uint8_t>*()>& pixels) {
    bool wanted[2] = {};
    for (int look = 0; look < 2; ++look) {
      if (!folder[look]) continue;
      wanted[look] = WantDump(key, look == 1);
      if (!wanted[look]) ++a.done;
    }
    std::vector<uint8_t>* const rgba = wanted[0] || wanted[1] ? pixels() : nullptr;
    for (int look = 0; look < 2; ++look) {
      if (!wanted[look]) continue;
      if (rgba && SavePicture(DumpFile(look, *folder[look], key, width, height), *rgba, width, height)) {
        ++a.done;
        ++a.saved;
        continue;
      }
      {
        std::lock_guard<std::mutex> lock(D().mutex);
        D().have[look].erase(key);
      }
      if (!rgba) {
        ++a.unread;
        ++a.done;
        continue;
      }
      std::lock_guard<std::mutex> lock(a.mutex);
      if (a.state.problem.empty()) a.state.problem = WhyNotSaved();
      a.stop = true;
    }
    a.work_done += Work(width, height);
  };
  OnThreads(order.size(), [&](size_t at) {
    const size_t i = order[at].second;
    std::vector<uint8_t> file, rgba;
    std::vector<texfiles::Texture> textures;
    int unread = 0;
    for (const Item& item : items[i]) {
      if (a.stop) return;
      const std::string* folder[2] = {};
      for (int look = 0; look < 2; ++look)
        if (item.folder[look] >= 0) folder[look] = &packages[static_cast<size_t>(item.folder[look])].folder;
      save(item.key, item.width, item.height, folder, [&]() -> std::vector<uint8_t>* {
        if (file.empty() && !(ReadWhole(packages[i].path, file) && texfiles::Read(file, textures, unread))) return nullptr;
        if (item.texture >= textures.size()) return nullptr;
        if (item.touched) TouchUp(item.touched, file, textures[item.texture]);
        return texfiles::Pixels(file.data(), textures[item.texture], rgba) ? &rgba : nullptr;
      });
    }
  });
  OnThreads(own.size(), [&](size_t i) {
    const std::string* folder[2] = {own[i].looks & 1 ? &own[i].folder : nullptr, own[i].looks & 2 ? &own[i].folder : nullptr};
    save(own[i].key, own[i].width, own[i].height, folder, [&] { return &own[i].rgba; });
  });
  std::string problem;
  {
    std::lock_guard<std::mutex> lock(a.mutex);
    problem = a.state.problem;
  }
  finish(!problem.empty() ? DumpAllState::kFailed : a.stop ? DumpAllState::kStopped : DumpAllState::kDone, problem);
}

}  // namespace

DumpAllState DumpAll() {
  AllDumper& a = A();
  DumpAllState s;
  {
    std::lock_guard<std::mutex> lock(a.mutex);
    s = a.state;
  }
  s.total = a.total;
  s.done = a.done;
  s.saved = a.saved;
  s.unread = a.unread;
  s.part = static_cast<float>(0.1 * static_cast<double>(a.bytes_read) / static_cast<double>(a.bytes));
  if (s.total) s.part = static_cast<float>(0.1 + 0.9 * static_cast<double>(a.work_done) / static_cast<double>(a.work));
  return s;
}

void StartDumpAll() {
  AllDumper& a = A();
  std::lock_guard<std::mutex> lock(a.mutex);
  if (a.state.what == DumpAllState::kRunning || a.state.what == DumpAllState::kStopping) return;
  a.state = {};
  a.state.what = DumpAllState::kRunning;
  a.total = a.done = a.saved = a.unread = 0;
  a.work_done = a.bytes_read = 0;
  a.work = a.bytes = 1;
  a.stop = false;
  // A pack's slot counts as the look it is drawn over. The same look twice is one.
  const auto slots = Current();
  const int looks = (slots->slot[0].classic ? 2 : 1) | (slots->slot[1].classic ? 2 : 1);
  std::thread(DumpAllThread, looks).detach();
}

void StopDumpAll() {
  AllDumper& a = A();
  std::lock_guard<std::mutex> lock(a.mutex);
  if (a.state.what != DumpAllState::kRunning) return;
  a.state.what = DumpAllState::kStopping;
  a.stop = true;
}

// ---- the folders ----

void OpenPacksFolder() {
  std::error_code ec;
  std::filesystem::create_directories(PacksFolder(), ec);
  const char kText[] =
      "TEXTURE PACKS\r\n"
      "=============\r\n\r\n"
      "Put each texture pack in a folder of its own here, then choose it in the\r\n"
      "game: Help & Options > Graphics > Texture Packs, for Graphics 1 or\r\n"
      "Graphics 2. Toggle Graphics switches between the two while you play.\r\n\r\n"
      "PACKS MADE FOR THE N64 GAME\r\n"
      "---------------------------\r\n"
      "Packs of PNG pictures for N64 emulators (named like\r\n"
      "GOLDENEYE#0123ABCD#0#2_all.png) work too, over the Classic look. Most Classic\r\n"
      "textures are known by their N64 names; effects, lettering and menus are not.\r\n"
      "Packs in one .hts or .htc file have to be unpacked to PNG first.\r\n\r\n"
      "PACKS MADE FOR THE OTHER GOLDENEYE RECOMPILATION\r\n"
      "------------------------------------------------\r\n"
      "Packs of DDS pictures named like 0123456789ABCDEF.dds (a \"replace\" folder)\r\n"
      "work too. One that has both looks is drawn over Remastered in Graphics 1 and\r\n"
      "over Classic in Graphics 2, so it can be chosen for both.\r\n\r\n"
      "MAKING A PACK\r\n"
      "-------------\r\n"
      "1. Choose Dump All Textures (same page). Every texture of the looks chosen in\r\n"
      "   Graphics 1 and Graphics 2 is saved as a PNG in resources\\texture-dump, in the\r\n"
      "   folders Remastered and Classic, sorted by level and kind. It takes a few\r\n"
      "   seconds. To get only what you see, set Dump Textures to While you play.\r\n"
      "2. Copy the ones you want to change into a folder here, for example\r\n"
      "   texture-packs\\My Pack\\Remastered\\Dam\\, and repaint them. Any size up to\r\n"
      "   4096 x 4096 works, as PNG, JPEG or DDS (DXT1, DXT3, DXT5, BC7). Keep the file\r\n"
      "   names: the 16 characters at the end say which texture a picture is for.\r\n"
      "   Folders inside the pack are yours to arrange. Some pictures are not colours\r\n"
      "   but data (lettering, lighting and bump maps): keep the colours of those as\r\n"
      "   they are.\r\n"
      "3. A pack is drawn over the look its pictures' Remastered or Classic folder\r\n"
      "   names. To choose yourself, put a file pack.txt in the pack with the line\r\n"
      "   look = remastered   or   look = classic\r\n";
  const auto file = PacksFolder() / "READ ME.txt";
  if (!std::filesystem::exists(file, ec)) std::ofstream(file, std::ios::binary) << kText;
  OpenFolder(PacksFolder());
}
void OpenDumpFolder() { OpenFolder(DumpFolder()); }

}  // namespace ge::texpack
