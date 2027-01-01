// ge_texture_packs.h
//
// Texture packs, and what Graphics 1 and Graphics 2 are.
//
// The game's Toggle Graphics switches between its two looks. Here each of the two
// is a choice: Graphics 1 is Remastered and Graphics 2 is Classic until the player
// picks an installed pack for one of them (Graphics > Texture Packs).
//
// A pack is a folder in resources\texture-packs with PNG, JPEG or DDS pictures, in
// any sub-folders. GoldenEye's textures have no names or numbers, so a picture says
// which texture it is for with a checksum of that texture's own data, the last 16
// characters of its name (512x512_0123456789abcdef.png): the names Dump Textures
// gives the game's textures. A pack covers as many or as few as it likes. It is
// drawn over the look most of its pictures were dumped from (their Remastered or
// Classic folder), or the one its pack.txt names ("look = classic").
//
// Packs made for the N64 game work too, with the names N64 emulators use
// (GOLDENEYE#0123ABCD#0#2_all.png): ge_n64_textures.inc says which Classic texture
// each checksum there is, so they are drawn over Classic.
//
// And packs of DDS pictures made for the other GoldenEye recompilation, named with
// its own 64-bit checksums (0123456789ABCDEF.dds): ge_recomp_textures.inc says which
// texture of which look each is. One pack can hold both looks; it is then drawn over
// the look its slot is for: Remastered in Graphics 1, Classic in Graphics 2.
//
// The native renderer only (ge_native_gpu.cpp draws them).
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ge::texpack {

std::filesystem::path PacksFolder();
std::filesystem::path DumpFolder();

// A picture's file. N64 packs may keep the alpha in a second one, and their pictures
// are upside down to this game's.
struct File {
  std::filesystem::path path, alpha;
  bool flip = false;
  uint8_t opacity = 255;  // the game's own is this solid where the N64 game's is all solid
  bool solid = false;  // the game's texture hides nothing: black where the picture does
};

struct Pack {
  uint32_t id = 0;  // new for every reading of the folder
  std::string name;
  int look = -1;  // 0 remastered, 1 classic, -1 not said
  std::unordered_map<uint64_t, File> pictures;
};

struct Slot {
  bool classic = false;
  std::shared_ptr<const Pack> pack;  // nullptr: the game's own textures
};
struct Slots {
  Slot slot[2];
  uint32_t serial = 0;  // new with every change
};
// Graphics 1 and 2 as chosen now. Cheap; any thread.
std::shared_ptr<const Slots> Current();
// Reads the choices (ge_graphics_1, ge_graphics_2) and their packs' folders again.
void Refresh();

// The choices for a slot: Remastered, Classic, then the installed packs.
std::vector<std::string> Choices();
std::string Chosen(int slot);  // 0 or 1
void Choose(int slot, const std::string& name);

// A texture's file name, and the checksum in a name (0: none).
std::string PictureName(uint64_t key, uint32_t w, uint32_t h);
uint64_t KeyInName(const std::string& stem);
// An N64 emulator's name: the texture's checksum, and what the file holds.
struct N64Name {
  enum Kind { kPicture, kColours, kAlpha };
  uint32_t sum = 0;
  Kind kind = kPicture;
};
bool ReadN64Name(const std::string& stem, N64Name& out);

// A picture ready for the graphics card: BC7 when large, else RGBA8, with all its
// mips; a DDS file's as they are in it. Rows are padded to 256 bytes.
struct Picture {
  struct Level {
    uint32_t w, h, rows, row_pitch;
    size_t offset;
  };
  uint32_t width = 0, height = 0;
  enum Format { kRgba8, kBc1, kBc2, kBc3, kBc7 } format = kRgba8;
  uint32_t block() const { return format == kRgba8 ? 1 : 4; }
  uint32_t block_bytes() const { return format == kRgba8 ? 4 : format == kBc1 ? 8 : 16; }
  std::vector<Level> levels;
  std::vector<uint8_t> data;
};
constexpr uint32_t kLargestSide = 4096;
// False when the file cannot be used (`problem` says why).
bool Load(const File& file, Picture& out, std::string& problem);
void Build(std::vector<uint8_t> rgba, uint32_t w, uint32_t h, Picture& out);
bool ReadDds(const std::vector<uint8_t>& file, Picture& out, std::string& problem);

// Dump Textures: while it is on, every texture drawn is saved once.
bool Dumping();
void SetDumping(bool on);
// True when this texture is not in the dump yet: the caller hands it to Dump.
bool WantDump(uint64_t key, bool classic);
void Dump(uint64_t key, bool classic, uint32_t stage, std::vector<uint8_t> rgba, uint32_t w, uint32_t h);

// Dump All Textures: every texture of the looks Graphics 1 and 2 have now, read from the
// game's files (ge_texture_files.h) and saved in the dump folder under the names Dump
// Textures gives them. On threads of its own; one that is in the folder already stays.
struct DumpAllState {
  enum What { kNever, kRunning, kStopping, kDone, kStopped, kFailed } what = kNever;
  uint32_t total = 0;  // 0 while the game's files are still being looked through
  uint32_t done = 0, saved = 0;
  uint32_t unread = 0;   // files or textures in them that could not be read
  float part = 0;        // of the whole work, 0..1
  std::string problem;   // kFailed: why, in a few words
};
DumpAllState DumpAll();
void StartDumpAll();
void StopDumpAll();

// Opens a folder in the file manager, made first when missing.
void OpenPacksFolder();
void OpenDumpFolder();

}  // namespace ge::texpack
