// ge_texture_files.cpp - see ge_texture_files.h.
//
// The game's files are Rare's "CAFF" packages, big-endian. After a header come the
// sections' sizes (.data, .gpu, .stream), the parts' names, and a table that says
// which piece of which section belongs to which part; then the sections themselves,
// one after another. A texture is a piece of .data that begins with "texture"; its
// picture is the .gpu piece of the same part, or, where a model or a level keeps all of
// its pictures together, a place in the .gpu piece of the part named "texture pairs".

#include "ge_texture_files.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <map>
#include <string_view>

#include "ge_texture_decode.h"

namespace ge::texfiles {
namespace {

using namespace ge::texdecode;

constexpr const char* kLevels[][2] = {
    {"archives", "Archives"}, {"aztec", "Aztec"},         {"bunker", "Bunker 1"},        {"bunker2", "Bunker 2"},
    {"cavern", "Caverns"},    {"caverns", "Caverns"},     {"caves", "Caves"},            {"complex", "Complex"},
    {"control", "Control"},   {"cradle", "Cradle"},       {"dam", "Dam"},                {"depot", "Depot"},
    {"egyptian", "Egyptian"}, {"endofgamejungle", "Credits"}, {"facility", "Facility"},  {"frigate", "Frigate"},
    {"jungle", "Jungle"},     {"library", "Library"},     {"multitemple", "Temple"},     {"runway", "Runway"},
    {"silo", "Silo"},         {"statuepark", "Statue"},   {"streets", "Streets"},        {"surface", "Surface 1"},
    {"surface2", "Surface 2"}, {"temple", "Egyptian"},    {"train", "Train"}};

std::string LevelName(std::string_view file) {
  for (const auto& l : kLevels)
    if (file == l[0]) return l[1];
  return "Levels";
}

uint32_t U32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// In texels. (Rows of a picture that is not tiled are a multiple of 256 bytes.)
uint32_t Pitch(const Texture& t) {
  uint32_t step = 32;
  if (TexFormat tf; !t.tiled && tex_format(t.format, tf)) step = std::max(step, 256 / tf.bpb * tf.block);
  return (t.width + step - 1) & ~(step - 1);
}
// A small picture with smaller copies lies among them (packed_base_offset's place).
void Place(const Texture& t, uint32_t block, uint32_t& ox, uint32_t& oy) {
  const uint32_t fetch[6] = {0, 0, 0, 0, 0, t.levels > 1 ? 1u << 11 : 0u};
  packed_base_offset(fetch, t.width, t.height, block, ox, oy);
}

}  // namespace

std::vector<Package> List(const std::filesystem::path& files) {
  // In the order a picture that is in several files is filed under the first of.
  struct Kind {
    const char *folder, *name;
  };
  static constexpr Kind kKinds[] = {{"background", nullptr}, {"skydome", nullptr}, {"char", "Characters"}, {"head", "Characters"},
                                    {"gun", "Weapons"},      {"prop", "Props"},    {"bulletholes", "Effects"},
                                    {"gunflash", "Effects"}, {"sfx", "Effects"},   {"monitors", "Screens"}};
  struct Found {
    size_t look, kind;
    Package p;
  };
  std::vector<Found> found;
  std::error_code ec;
  const auto lower = [](const std::filesystem::path& p) {
    std::string s;
    for (const char8_t c : p.u8string()) s += char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return s;
  };
  std::filesystem::recursive_directory_iterator it(files, std::filesystem::directory_options::skip_permission_denied, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    std::error_code file_ec;
    if (!it->is_regular_file(file_ec)) continue;
    const std::string type = lower(it->path().extension());
    if (type != ".bin" && type != ".rba" && type != ".dt") continue;
    std::vector<std::string> parts;
    for (const auto& part : it->path().parent_path().lexically_relative(files)) parts.push_back(lower(part));
    if (parts.size() < 2) continue;
    Found f{};
    f.p.path = it->path();
    f.p.bytes = it->file_size(file_ec);
    for (const std::string& part : parts) f.p.name += (f.p.name.empty() ? "" : "/") + part;
    const bool shared = parts[0] == "texture" || parts[0] == "misc";
    f.look = parts[0] == "new" ? 0 : parts[0] == "original" ? 1 : 2;
    f.p.looks = shared ? 3 : parts[0] == "new" ? 1 : parts[0] == "original" ? 2 : 0;
    if (!f.p.looks) continue;
    const std::string& kind = parts[!shared && parts[1] == "texture" && parts.size() > 2 ? 2 : 1];
    f.kind = size_t(std::find_if(std::begin(kKinds), std::end(kKinds), [&](const Kind& k) { return kind == k.folder; }) -
                    std::begin(kKinds));
    f.p.folder = f.kind == std::size(kKinds) ? "Menus" : kKinds[f.kind].name ? kKinds[f.kind].name : LevelName(parts.back());
    found.push_back(std::move(f));
  }
  // texture\X is Classic's only where new\texture\X is Remastered's.
  std::map<std::string, bool> newer;
  for (const Found& f : found)
    if (f.p.name.starts_with("new/texture/")) newer[f.p.name.substr(4)] = true;
  for (Found& f : found)
    if (newer.count(f.p.name)) f.p.looks = 2;
  std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
    return a.kind != b.kind ? a.kind < b.kind : a.look != b.look ? a.look < b.look : a.p.name < b.p.name;
  });
  std::vector<Package> out;
  for (Found& f : found) out.push_back(std::move(f.p));
  return out;
}

bool Read(const std::vector<uint8_t>& file, std::vector<Texture>& out, int& unread) {
  out.clear();
  const uint8_t* const b = file.data();
  const size_t size = file.size();
  if (size < 0x78 || std::memcmp(b, "CAFF07.08.06.0036", 17) != 0) return false;
  const uint32_t header = U32(b + 0x14), names = U32(b + 0x1C), parts = U32(b + 0x20), sections = b[0x49],
                 section_names = U32(b + 0x4C), tables = U32(b + 0x50), more_tables = U32(b + 0x64);
  // (The sizes are there twice: packed and unpacked. None of the game's files is packed.)
  if (tables != U32(b + 0x60) || more_tables != U32(b + 0x74) || names > 0xFFFF || parts > 0xFFFF) return false;
  const uint64_t data_start = uint64_t{header} + tables + more_tables;
  if (data_start > size) return false;
  // Everything up to data_start is there to read; `room` says whether n more bytes are.
  uint64_t at = header;
  const auto room = [&](uint64_t n) { return at + n <= data_start; };
  if (!room(uint64_t{33} * sections + section_names + 4)) return false;
  struct Section {
    uint32_t name;
    uint64_t start, size;
  };
  std::vector<Section> section;
  uint64_t start = data_start;
  for (uint32_t i = 0; i < sections; ++i, at += 33) {
    const uint32_t bytes = U32(b + at + 9);
    if (bytes != U32(b + at + 29)) return false;
    section.push_back({U32(b + at), start, bytes});
    start += bytes;
  }
  if (start > size) return false;
  const std::string_view section_text(reinterpret_cast<const char*>(b + at), section_names);
  at += section_names;
  const auto text = [](std::string_view all, size_t from) {
    return from < all.size() ? all.substr(from, all.find('\0', from) - from) : std::string_view();
  };
  const uint32_t strings = U32(b + at);
  at += 4;
  if (!room(uint64_t{4} * names + strings + 4)) return false;
  const uint8_t* const name_at = b + at;
  at += uint64_t{4} * names;
  const std::string_view name_text(reinterpret_cast<const char*>(b + at), strings);
  at += strings;
  const uint32_t source = U32(b + at);  // one more path, in some files
  at += 4;
  if (!room(uint64_t{source} + uint64_t{14} * parts)) return false;
  at += source;
  struct Piece {
    size_t start = 0, size = 0;
  };
  std::map<uint32_t, Piece> gpu;
  std::vector<std::pair<uint32_t, Piece>> heads;
  Piece together;
  for (uint32_t i = 0; i < parts; ++i, at += 14) {
    const uint32_t id = U32(b + at), from = U32(b + at + 4), bytes = U32(b + at + 8), s = b[at + 12];
    if (!s || s > sections || uint64_t{from} + bytes > section[s - 1].size) return false;
    const Piece piece{static_cast<size_t>(section[s - 1].start + from), bytes};
    const std::string_view kind = text(section_text, section[s - 1].name);
    if (kind == ".gpu") {
      gpu[id] = piece;
      if (id && id <= names && text(name_text, U32(name_at + 4 * (id - 1))) == "texture pairs") together = piece;
    } else if (kind == ".data" && bytes >= 0x70 && std::memcmp(b + piece.start, "texture", 8) == 0) {
      heads.push_back({id, piece});
    }
  }
  for (const auto& [id, head] : heads) {
    const uint8_t* const h = b + head.start;
    const uint32_t format = U32(h + 24), sizes = U32(h + 36), from = U32(h + 40);
    // Pictures of several layers and cube maps (four of them): no pack can replace those,
    // and Dump Textures leaves them out too.
    if (const uint32_t kind = U32(h + 28); kind == 4 || kind == 5) continue;
    Texture t;
    t.width = sizes >> 16;
    t.height = sizes & 0xFFFF;
    t.levels = h[48];
    t.format = format & 0x3F;
    t.endian = format >> 6 & 3;
    t.tiled = (format >> 8 & 1) != 0;
    t.swizzle = format >> 18 & 0xFFF;
    const auto own = gpu.find(id);
    const Piece& piece = own != gpu.end() ? own->second : together;
    TexFormat known;
    if (!t.width || !t.height || t.width > 4096 || t.height > 4096 || !tex_format(t.format, known) || from >= piece.size) {
      ++unread;
      continue;
    }
    t.data = piece.start + from;
    t.size = piece.size - from;
    out.push_back(t);
  }
  return true;
}

bool Pixels(const uint8_t* file, const Texture& t, std::vector<uint8_t>& rgba) {
  TexFormat tf{};
  if (!tex_format(t.format, tf)) return false;
  uint32_t ox = 0, oy = 0;
  Place(t, tf.block, ox, oy);
  rgba.resize(size_t{t.width} * t.height * 4);
  return decode_level(file + t.data, t.size, t.format, t.endian, t.tiled, t.width, t.height, Pitch(t), t.swizzle, rgba.data(),
                      t.width * 4, ox, oy);
}

bool Key(const uint8_t* file, const Texture& t, uint64_t& key) {
  // As the renderer makes it: of the DXT blocks where the graphics card gets those
  // (prepare_bc), of the pixels elsewhere (prepare_rgba).
  constexpr uint32_t kPlain = 0x688;
  const bool pow2 = (t.width & (t.width - 1)) == 0 && (t.height & (t.height - 1)) == 0;
  if (t.format >= 18 && t.format <= 20 && t.swizzle == kPlain && t.width % 4 == 0 && t.height % 4 == 0 && (pow2 || t.tiled)) {
    const uint32_t bytes = t.format == 18 ? 8 : 16, bw = t.width / 4, bh = t.height / 4;
    uint32_t ox = 0, oy = 0;
    Place(t, 4, ox, oy);
    std::vector<uint8_t> blocks(size_t{bw} * bh * bytes);
    if (!untile_level(file + t.data, t.size, t.endian, t.tiled, bw, bh, Pitch(t) / 4, bytes, blocks.data(), bw * bytes, ox, oy))
      return false;
    key = texture_key(blocks.data(), bh, size_t{bw} * bytes, size_t{bw} * bytes, t.width, t.height);
    return true;
  }
  std::vector<uint8_t> rgba;
  if (!Pixels(file, t, rgba)) return false;
  key = texture_key(rgba.data(), t.height, size_t{t.width} * 4, size_t{t.width} * 4, t.width, t.height);
  return true;
}

}  // namespace ge::texfiles
