// ge_texture_files.h
//
// The textures in the game's own files (assets\files), for Dump All Textures. They are
// read from the player's copy each time; nothing of them comes with the port.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ge::texfiles {

// One of the game's files that can hold textures.
struct Package {
  std::filesystem::path path;
  std::string name;    // its place in files, as "new/background/dam"
  uint8_t looks = 0;   // who draws with it: 1 Remastered + 2 Classic
  std::string folder;  // the dump's sub-folder: "Dam", "Characters", ...
  uint64_t bytes = 0;
};
// All of them, always in the same order: levels first, then characters, weapons,
// props, effects, screens and menus. Empty when the files are not there.
std::vector<Package> List(const std::filesystem::path& files);

// A texture as its file holds it. `data` counts from the file's start.
struct Texture {
  uint32_t width = 0, height = 0;
  uint32_t format = 0, endian = 0, swizzle = 0;  // as in the Xbox 360's fetch constant
  bool tiled = false;
  uint32_t levels = 0;
  size_t data = 0, size = 0;  // the base level, and how much of the file follows it there
};
// False when the file is not as expected. `unread`: textures of a kind not known here.
bool Read(const std::vector<uint8_t>& file, std::vector<Texture>& out, int& unread);

// The checksum the renderer would know the texture by, and its pixels as RGBA8.
bool Key(const uint8_t* file, const Texture& t, uint64_t& key);
bool Pixels(const uint8_t* file, const Texture& t, std::vector<uint8_t>& rgba);

}  // namespace ge::texfiles
