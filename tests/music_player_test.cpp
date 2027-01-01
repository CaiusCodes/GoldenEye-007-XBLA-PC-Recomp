// The player's own music files (src/ge_music_player.cpp): file names, WAV
// reading, loop points, the change to 48 kHz and the loudness.
#include "../src/ge_music_player.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <rex/audio/compressed_audio.h>

#include "check.h"

namespace fs = std::filesystem;
using namespace ge::music;

// The SDK's decoders are not linked into this test: WAV only.
namespace rex::audio {
bool CanDecode(CompressedFormat) { return false; }
std::unique_ptr<CompressedAudio> CompressedAudio::Open(std::vector<uint8_t>) { return nullptr; }
}  // namespace rex::audio

namespace {

void Put(std::string& s, uint32_t v, int bytes) {
  for (int i = 0; i < bytes; ++i) s += static_cast<char>(v >> (8 * i));
}
struct Loop {
  uint32_t start = 0, end = 0;
};
void WriteWav(const fs::path& file, uint32_t rate, uint32_t channels, const std::vector<float>& mono, Loop loop = {}) {
  std::string data;
  for (const float v : mono) {
    for (uint32_t c = 0; c < channels; ++c) Put(data, static_cast<uint16_t>(static_cast<int16_t>(std::lrint(v * 32767))), 2);
  }
  std::string body = "WAVEfmt ";
  Put(body, 16, 4), Put(body, 1, 2), Put(body, channels, 2), Put(body, rate, 4), Put(body, rate * channels * 2, 4);
  Put(body, channels * 2, 2), Put(body, 16, 2);
  body += "data";
  Put(body, static_cast<uint32_t>(data.size()), 4);
  body += data;
  if (loop.end) {
    body += "smpl";
    Put(body, 60, 4);
    for (int i = 0; i < 7; ++i) Put(body, 0, 4);
    Put(body, 1, 4), Put(body, 0, 4), Put(body, 0, 4), Put(body, 0, 4);
    Put(body, loop.start, 4), Put(body, loop.end, 4), Put(body, 0, 4), Put(body, 0, 4);
  }
  std::string all = "RIFF";
  Put(all, static_cast<uint32_t>(body.size()), 4);
  std::ofstream(file, std::ios::binary) << all << body;
}
std::vector<float> Sine(double hz, uint32_t rate, double seconds, double amplitude) {
  std::vector<float> v(static_cast<size_t>(rate * seconds));
  for (size_t i = 0; i < v.size(); ++i) v[i] = static_cast<float>(amplitude * std::sin(2 * 3.141592653589793 * hz * i / rate));
  return v;
}
float Swap(float v) {
  uint32_t u;
  std::memcpy(&u, &v, 4);
  u = __builtin_bswap32(u);
  std::memcpy(&v, &u, 4);
  return v;
}
// Left channel of `seconds` of output, at about ten times the real speed.
std::vector<float> Render(double seconds) {
  std::vector<float> out;
  const int frames = static_cast<int>(seconds * 48000 / 256);
  for (int i = 0; i < frames; ++i) {
    float frame[256 * 6] = {};
    Mix(frame, 256);
    for (int s = 0; s < 256; ++s) out.push_back(Swap(frame[s]));
    if (i % 2 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return out;
}
double Rms(const std::vector<float>& v, size_t from, size_t to) {
  double sum = 0;
  for (size_t i = from; i < to; ++i) sum += v[i] * v[i];
  return std::sqrt(sum / static_cast<double>(to - from));
}
// How much of v[from..to] is not the sine asked for (0 = all of it is).
double Residue(const std::vector<float>& v, size_t from, size_t to, double hz) {
  double a = 0, b = 0;
  const double w = 2 * 3.141592653589793 * hz / 48000;
  for (size_t i = from; i < to; ++i) a += v[i] * std::sin(w * i), b += v[i] * std::cos(w * i);
  a *= 2.0 / (to - from), b *= 2.0 / (to - from);
  double rest = 0;
  for (size_t i = from; i < to; ++i) {
    const double d = v[i] - a * std::sin(w * i) - b * std::cos(w * i);
    rest += d * d;
  }
  return std::sqrt(rest / (to - from)) / Rms(v, from, to);
}
void Settle() { std::this_thread::sleep_for(std::chrono::milliseconds(300)); }

}  // namespace

int main() {
  // Names.
  CHECK(TrackForName("Dam") == 19);
  CHECK(TrackForName("08Goldeneye 64 - Dam") == 19);
  CHECK(TrackForName("GoldenEye 007 - 08 - dam x") == 42);
  CHECK(TrackForName("1 Bunker 2") == 26);
  CHECK(TrackForName("007 Watch Theme") == 32);
  CHECK(TrackForName("21 007 Watch Theme") == 32);
  CHECK(TrackForName("Damn") == -1);
  CHECK(TrackForName("") == -1);
  CHECK(TrackForName("007") == -1);
  for (int i = 0; i < kTrackCount; ++i) CHECK(TrackForName(kTracks[i].name) == i);

  const fs::path dir = fs::temp_directory_path() / "ge_music_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  SetLevelFile(dir / "levels.txt");
  SetVolume(1.0f);

  // Finding files: the first name in order, other files left alone.
  std::ofstream(dir / "Dam.txt") << "no";
  CHECK(FindFile(dir, 19).empty());
  CHECK(FindFile(dir / "missing", 19).empty());

  // 44.1 kHz to 48 kHz, stereo and mono: a clean sine at the loudness asked for.
  WriteWav(dir / "Dam.wav", 44100, 2, Sine(1000, 44100, 3, 0.5));
  CHECK(FindFile(dir, 19) == dir / "Dam.wav");
  for (const uint32_t rate : {8000u, 22050u, 44100u, 48000u, 96000u}) {
    const fs::path file = dir / "Rate.wav";
    WriteWav(file, rate, rate == 22050 ? 1 : 2, Sine(1000, rate, 3, 0.5));
    const VoicePtr v = Play(file, -20.0f, false);
    CHECK(v != nullptr);
    Settle();
    const std::vector<float> out = Render(1.5);
    CHECK(std::abs(Rms(out, 24000, 60000) - 0.1) < 0.002);
    CHECK(Residue(out, 24000, 60000, 1000) < 0.003);
    Stop(v);
    Render(0.05);
  }

  // Loops: 1 s of silence, then a tone from 1 s to 1.5 s for ever.
  {
    std::vector<float> wave(48000, 0.0f);
    const std::vector<float> tone = Sine(1000, 48000, 1, 0.5);
    wave.insert(wave.end(), tone.begin(), tone.end());
    WriteWav(dir / "Loop.wav", 48000, 2, wave, {48000, 48000 + 24000 - 1});
    const VoicePtr v = Play(dir / "Loop.wav", -9.0f, false);
    Settle();
    const std::vector<float> out = Render(4);
    CHECK(Rms(out, 1000, 47000) == 0);
    CHECK(Rms(out, 49000, 190000) > 0.2);
    CHECK(Residue(out, 49000, 97000, 1000) < 0.01);  // no gap or click where it loops

    // Pause: silent, and goes on where it was.
    Pause(v, true);
    const std::vector<float> quiet = Render(0.2);
    CHECK(Rms(quiet, 300, quiet.size()) == 0);
    Pause(v, false);
    CHECK(Rms(Render(0.2), 300, 9000) > 0.2);
    Stop(v);
    Render(0.05);
    CHECK(Rms(Render(0.1), 0, 4000) == 0);
  }

  // Once: it ends.
  {
    WriteWav(dir / "Once.wav", 48000, 2, Sine(500, 48000, 0.5, 0.5));
    Play(dir / "Once.wav", -9.0f, true);
    Settle();
    const std::vector<float> out = Render(1.5);
    CHECK(Rms(out, 1000, 20000) > 0.2);
    CHECK(Rms(out, 25000, 70000) == 0);
  }

  // Broken files: refused, or silent, never a crash.
  std::ofstream(dir / "a.wav") << "RIFF";
  std::ofstream(dir / "b.wav") << std::string(5000, 'x');
  CHECK(Play(dir / "a.wav", -20, false) == nullptr);
  CHECK(Play(dir / "b.wav", -20, false) == nullptr);
  CHECK(Play(dir / "none.wav", -20, false) == nullptr);
  WriteWav(dir / "one.wav", 48000, 1, {0.5f});  // one sample, looped
  {
    const VoicePtr v = Play(dir / "one.wav", -20, false);
    Settle();
    Render(0.2);
    Stop(v);
    Render(0.05);
  }
  std::string whole;
  {
    std::ifstream in(dir / "Loop.wav", std::ios::binary);
    whole.assign(std::istreambuf_iterator<char>(in), {});
  }
  uint32_t seed = 1;
  for (int i = 0; i < 300; ++i) {  // random damage in the first 100 bytes, and cut short
    std::string bad = whole.substr(0, 60 + i * 20);
    for (int k = 0; k < 4; ++k) {
      seed = seed * 1103515245 + 12345;
      bad[(seed >> 16) % 60] = static_cast<char>(seed >> 8);
    }
    if (i % 2) std::memcpy(bad.data(), whole.data(), 12);
    std::ofstream(dir / "bad.wav", std::ios::binary) << bad;
    if (const VoicePtr v = Play(dir / "bad.wav", -20, false)) {
      Render(0.02);
      Stop(v);
      Render(0.02);
    }
  }
  return Finish("music_player_test");
}
