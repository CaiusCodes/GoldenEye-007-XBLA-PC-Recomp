// ge_custom_music.cpp
//
// Custom music (issue #55): a music file the player puts in resources\music,
// named after one of the game's tracks, plays in its place. No music comes with
// the game, and a track without a file sounds as always.
//
// The game has three places for music: 0 the level's, 1 the action track or the
// watch's, 2 a level's background sound. Every start goes through sub_82144BA8
// and every stop through sub_82144A80. The game's own recording ("cue") is still
// made for a track that has a file, so the game's bookkeeping stays right, but
// it never starts: the game starts a cue once it is ready, in its once-a-frame
// look at all sounds (sub_821445C0), and ours is out of its sight there. The file
// is added to the game's 5.1 sound before the output folds it, so Music Volume,
// the speaker settings and mute apply to it as to the rest.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

#include "ge_coop.h"  // GuestFrame
#include "ge_init.h"  // PPCContext + generated function decls
#include "ge_music_player.h"
#include "ge_open_folder.h"
#include "ge_paths.h"
#include <rex/audio/downmix.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging/api.h>

REXCVAR_DEFINE_BOOL(ge_custom_music, false, "Audio",
                    "Play the music files in the music folder in place of the game's tracks");

REXCVAR_DEFINE_STRING(ge_sound_dump, "", "Debug",
                      "Test-only: file that gets the front left and right of the game's sound (16 bits, 48 kHz)");

namespace ge::music {
namespace {

constexpr uint32_t kSlotCount = 3;
constexpr uint32_t kSlots = 0x83064DF4u;       // the sound in each place (0: none)
constexpr uint32_t kSlotIds = 0x82DEE9F0u;     // the track asked for in each place (-1: none)
constexpr uint32_t kMusicBank = 0x83064DECu;   // +12: track number -> cue, 16 bits each
constexpr uint32_t kFirstTrack = 0x83064DF0u;  // added to the track number
constexpr uint32_t kCueDestroy = 12, kCueState = 8;
constexpr uint32_t kCuePaused = 0x40;

uint32_t LD32(const uint8_t* b, uint32_t ga) {
  uint32_t v;
  std::memcpy(&v, b + ga, 4);
  return __builtin_bswap32(v);
}
void ST32(uint8_t* b, uint32_t ga, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(b + ga, &v, 4);
}

// A place where a file plays. The game's sound for it (32 bytes: the cue, then
// the place that owns it) and its cue exist but stay unplayed.
struct Taken {
  VoicePtr voice;
  uint32_t sound = 0, cue = 0;
  bool paused = false;
};
std::array<Taken, kSlotCount> g_taken;
std::array<bool, kSlotCount> g_again{};  // start again: Custom Music was turned on

std::filesystem::path Folder() { return DataRoot() / "music"; }

// Still the sound we took? The game clears the place when it ends all sounds.
bool Holds(const uint8_t* base, uint32_t slot) {
  const Taken& t = g_taken[slot];
  return t.voice && LD32(base, kSlots + slot * 4) == t.sound && LD32(base, t.sound) == t.cue;
}

void Forget(uint32_t slot) {
  Stop(g_taken[slot].voice);
  g_taken[slot] = {};
}

uint32_t CallCue(PPCContext& ctx, uint8_t* base, uint32_t cue, uint32_t method) {
  ge::coop::GuestFrame frame(ctx);
  ST32(base, frame.args, 0);
  ctx.r3.u64 = cue;
  ctx.r4.u64 = frame.args;
  ctx.ctr.u64 = LD32(base, LD32(base, cue) + method);
  REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);
  return LD32(base, frame.args);
}

// Ends the file in a place and the unplayed cue under it (as the game's own
// clean-up of a sound that ended). True when there was one.
bool Release(PPCContext& ctx, uint8_t* base, uint32_t slot) {
  if (slot >= kSlotCount || !g_taken[slot].voice) return false;
  const Taken t = g_taken[slot];
  const bool holds = Holds(base, slot);
  Forget(slot);
  if (!holds) return false;
  ST32(base, kSlots + slot * 4, 0);
  ST32(base, t.sound + 4, 0);
  CallCue(ctx, base, t.cue, kCueDestroy);
  ST32(base, t.sound, 0);
  return true;
}

// Track number -> its place in the music bank, or -1.
int BankTrack(const uint8_t* base, uint32_t id) {
  const uint32_t bank = LD32(base, kMusicBank);
  if (!bank || id > 62) return -1;
  const uint32_t at = LD32(base, bank + 12) + 2 * (LD32(base, kFirstTrack) + id);
  const int cue = base[at] << 8 | base[at + 1];
  return cue < kTrackCount ? cue : -1;
}

const char kReadme[] =
    "CUSTOM MUSIC\r\n"
    "============\r\n\r\n"
    "Put your own music files in this folder to hear them in place of the game's\r\n"
    "tracks. Name each file after the track it replaces, for example \"Dam.mp3\".\r\n"
    "Then turn on Help & Options > Audio > Custom Music in the game.\r\n"
    "A track without a file plays as always. No music comes with the game: use\r\n"
    "files you have the right to use.\r\n\r\n"
    "  - Capitals, spaces and a track number in front do not matter:\r\n"
    "    \"08 - Dam.mp3\" works too.\r\n"
    "  - A new file is used the next time its track starts.\r\n"
    "  - Each file is played as loud as the track it replaces.\r\n"
    "  - Files loop from the end to the start. Loop points saved in the file are\r\n"
    "    used@LOOPS@.\r\n"
    "\r\n"
    "Files that can be played: @TYPES@\r\n\r\n"
    "Most level and action tracks also play in multiplayer.\r\n\r\n"
    "FILE NAME                 WHERE IT PLAYS\r\n"
    "---------                 --------------\r\n";

std::string Readme() {
  std::string types = "WAV", loops = " (WAV: \"smpl\")";
  if (PlayableEnding("a.mp3")) types += ", MP3";
  if (PlayableEnding("a.flac")) types += ", FLAC";
  if (PlayableEnding("a.ogg")) {
    types += ", OGG (Vorbis)";
    loops = "\r\n    (WAV: \"smpl\"; FLAC and OGG: LOOPSTART and LOOPLENGTH)";
  }
  std::string text = kReadme;
  text.replace(text.find("@LOOPS@"), 7, loops);
  text.replace(text.find("@TYPES@"), 7, types);
  for (const Track& track : kTracks) {
    std::string line = track.name;
    line.resize(26, ' ');
    text += line + track.where + (track.once ? " (once)" : "") + "\r\n";
  }
  return text;
}

// The folder with the list of names in it, there from the first start on.
bool MakeFolder() {
  std::error_code ec;
  const std::filesystem::path folder = Folder();
  std::filesystem::create_directories(folder, ec);
  if (!std::filesystem::is_directory(folder, ec)) return false;
  const std::filesystem::path file = folder / "READ ME.txt";
  const std::string text = Readme();
  std::string have;
  if (std::ifstream in(file, std::ios::binary); in) have.assign(std::istreambuf_iterator<char>(in), {});
  if (have != text) std::ofstream(file, std::ios::binary) << text;
  return true;
}

// The files, and the test copy of what is heard.
void MixFrame(float* frame, uint32_t samples) {
  Mix(frame, samples);
  static std::ofstream dump = REXCVAR_GET(ge_sound_dump).empty()
                                  ? std::ofstream()
                                  : std::ofstream(std::filesystem::path(REXCVAR_GET(ge_sound_dump)), std::ios::binary);
  if (!dump.is_open()) return;
  std::array<int16_t, 512> out;
  for (uint32_t i = 0; i < std::min<uint32_t>(samples, 256) * 2; ++i) {
    uint32_t v;
    std::memcpy(&v, frame + (i & 1) * samples + i / 2, 4);
    out[i] = static_cast<int16_t>(std::clamp(std::bit_cast<float>(__builtin_bswap32(v)), -1.0f, 1.0f) * 32767.0f);
  }
  dump.write(reinterpret_cast<const char*>(out.data()), std::min<uint32_t>(samples, 256) * 4);
}

void Begin() {
  static std::once_flag once;
  std::call_once(once, [] {
    if (!MakeFolder()) REXKRNL_WARN("GEMUSIC the music folder could not be made");
    std::error_code ec;
    std::filesystem::create_directories(UserDataRoot(), ec);
    SetLevelFile(UserDataRoot() / "music-levels.txt");
    rex::audio::SetFrameMixer(MixFrame);
  });
}

}  // namespace

// sub_82144BA8, before and after the game's own part.
void BeforeStart(PPCContext& ctx, uint8_t* base, uint32_t slot) { Release(ctx, base, slot); }

void AfterStart(PPCContext& ctx, uint8_t* base, uint32_t slot, uint32_t id) {
  (void)ctx;
  Begin();
  if (slot >= kSlotCount) return;
  g_again[slot] = false;
  const int track = BankTrack(base, id);
  if (!REXCVAR_GET(ge_custom_music) || track < 0) return;
  const uint32_t sound = LD32(base, kSlots + slot * 4);
  const uint32_t cue = sound ? LD32(base, sound) : 0;
  if (!cue) return;
  const std::filesystem::path file = FindFile(Folder(), track);
  if (file.empty()) return;
  const std::u8string name = file.filename().u8string();
  const std::string shown(name.begin(), name.end());
  const VoicePtr voice = Play(file, kTracks[track].level, kTracks[track].once);
  if (!voice) {
    REXKRNL_WARN("GEMUSIC {}: \"{}\" cannot be read; the game's track plays", kTracks[track].name, shown);
    return;
  }
  REXKRNL_INFO("GEMUSIC {} (place {}): \"{}\"", kTracks[track].name, slot, shown);
  g_taken[slot] = {voice, sound, cue, false};
}

// The port's own pauses (the watch, an action track over the level's).
bool PauseSlot(uint32_t slot, bool pause) {
  if (slot >= kSlotCount || !g_taken[slot].voice) return false;
  g_taken[slot].paused = pause;
  Pause(g_taken[slot].voice, pause);
  return true;
}

// Around the game's look at all sounds. A taken cue is hidden from it.
void SoundsBegin(PPCContext& ctx, uint8_t* base) {
  static bool was_on = false;
  const bool on = REXCVAR_GET(ge_custom_music);
  if (on != was_on) {
    was_on = on;
    g_again.fill(on);
  }
  // Starts first, hiding after: a hidden sound's place looks free to a new one.
  for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
    if (g_taken[slot].voice && !Holds(base, slot)) Forget(slot);  // the game ended every sound
    if (g_taken[slot].voice || !g_again[slot]) continue;
    const uint32_t sound = LD32(base, kSlots + slot * 4);
    const uint32_t cue = sound ? LD32(base, sound) : 0;
    const int32_t id = static_cast<int32_t>(LD32(base, kSlotIds + slot * 4));
    if (cue && id >= 0 && (CallCue(ctx, base, cue, kCueState) & kCuePaused)) continue;  // once it goes on
    g_again[slot] = false;
    const int track = cue && id >= 0 ? BankTrack(base, static_cast<uint32_t>(id)) : -1;
    if (track < 0 || FindFile(Folder(), track).empty()) continue;
    ge::coop::GuestFrame frame(ctx);
    ctx.r3.u64 = slot;
    ctx.r4.u64 = static_cast<uint32_t>(id);
    sub_82144BA8(ctx, base);
  }
  for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
    const Taken& t = g_taken[slot];
    if (!t.voice) continue;
    // Turned off: the game's own cue starts now. (Under the watch: when it closes.)
    if (!on && !t.paused) {
      Forget(slot);
    } else {
      ST32(base, t.sound, 0);
    }
  }
}

void SoundsEnd(uint8_t* base) {
  for (const Taken& t : g_taken) {
    if (t.voice) ST32(base, t.sound, t.cue);
  }
}

// The Audio page's Music Folder row.
void OpenFolder() {
  if (MakeFolder()) ge::OpenFolder(Folder());
}

}  // namespace ge::music

// Stop the music in a place.
extern "C" REX_FUNC(sub_82144A80) {
  const uint32_t slot = ctx.r3.u32;
  if (ge::music::Release(ctx, base, slot)) {
    ge::music::ST32(base, ge::music::kSlotIds + slot * 4, 0xFFFFFFFFu);
    return;
  }
  __imp__sub_82144A80(ctx, base);
}

// End every sound (a level's end, the title).
extern "C" REX_FUNC(sub_82144880) {
  for (uint32_t slot = 0; slot < ge::music::kSlotCount; ++slot) ge::music::Forget(slot);
  __imp__sub_82144880(ctx, base);
}

// Music Volume (0 to 65535 in r3): the game's sound engine turns it into decibels
// with a curve of its own (music.xgs), over a fixed -12.1 dB on every track
// (music.xsb). A file gets the same.
extern "C" REX_FUNC(sub_82144AD0) {
  const float x = static_cast<float>(ctx.r3.u32 & 0xFFFFu) * 100.0f / 65536.0f;
  constexpr float kCurve[][2] = {{0.0f, -96.0f}, {0.6849f, -14.543f}, {3.5959f, -4.296f}, {12.671f, 0.136f}, {100.0f, 6.0f}};
  float db = kCurve[4][1];
  for (int i = 0; i < 4; ++i) {
    if (x < kCurve[i + 1][0]) {
      const float t = (x - kCurve[i][0]) / (kCurve[i + 1][0] - kCurve[i][0]);
      db = kCurve[i][1] + t * (kCurve[i + 1][1] - kCurve[i][1]);
      break;
    }
  }
  ge::music::SetVolume(x <= 0.0f ? 0.0f : std::pow(10.0f, (db - 12.1f) / 20.0f));
  __imp__sub_82144AD0(ctx, base);
}
