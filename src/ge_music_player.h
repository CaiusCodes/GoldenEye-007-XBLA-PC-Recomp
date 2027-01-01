// GoldenEye 007 XBLA PC Recomp - plays the player's own music files.
//
// The part that knows nothing of the game: finding the file for a track,
// reading it (WAV, MP3, FLAC, Ogg Vorbis), converting it to the 48 kHz stereo
// the output runs at, matching its loudness to the track it stands in for,
// looping it and adding it to the sound. ge_custom_music.cpp decides when.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace ge::music {

// One of the 56 tracks in the game's music bank, in the bank's order.
struct Track {
  const char* name;     // the file's name, without its ending
  const char* aliases;  // other names taken for it, normalised, separated by spaces
  const char* where;    // for the list in the music folder
  float level;          // how loud the original recording is (RMS, dB)
  bool once;            // the original plays once; the others loop
};
inline constexpr int kTrackCount = 56;
extern const Track kTracks[kTrackCount];

// Lower-case letters and digits only.
std::string Normalise(std::string_view name);
// The track a file name (without its ending) stands for, or -1. A track number
// in front and "GoldenEye" are ignored.
int TrackForName(std::string_view stem);
// True for the endings that can be played.
bool PlayableEnding(const std::filesystem::path& file);
// The player's file for a track, or empty.
std::filesystem::path FindFile(const std::filesystem::path& folder, int track);

class Voice;  // one playing file
using VoicePtr = std::shared_ptr<Voice>;

// Where the measured loudness of each file is kept between runs.
void SetLevelFile(const std::filesystem::path& file);
// Starts a file; null when it cannot be read. `level` is the loudness to match.
VoicePtr Play(const std::filesystem::path& file, float level, bool once);
void Stop(const VoicePtr& voice);
void Pause(const VoicePtr& voice, bool paused);
// The game's own volume for its music (linear).
void SetVolume(float volume);
// Adds the playing files to one frame: planar big-endian float, 48 kHz, the
// first two channels left and right.
void Mix(float* frame, uint32_t samples);

}  // namespace ge::music
